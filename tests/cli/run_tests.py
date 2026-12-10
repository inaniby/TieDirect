#!/usr/bin/env python3
# tests/cli/run_tests.py — CLI 用例（L2 模块级）。
#
# 用法：python3 tests/cli/run_tests.py <tiecc 可执行文件> [工作目录]
# 工作目录缺省为新建的临时目录；全部工程、夹具都在该目录下生成，
# 不写仓库（除 tiecc 本身外不产生任何持久产物）。
# 输出每例 PASS/FAIL/SKIP 与末尾 TOTAL 行；有 FAIL 时退出码 1。
#
# 说明：
# - build/build-apk/diagnose 的端到端用例在第 1 阶段集成后是真实构建
#   断言（原 INTERIM CLI-090 用例已随管线落盘替换，见 STAGE1-REPORT.md
#   D 段）。构建须找到标准库与运行时 C 文件：run() 经环境变量指向
#   仓库内的 stdlib/ 与 src/runtime/td_runtime.c（与真实安装时可执行
#   文件旁的布局等价）。
# - verify-apk 用例的 APK 夹具由同目录 make_fixtures.py 现场生成，
#   不提交二进制夹具。

import io
import json
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
GREETING = os.path.join(REPO, "examples", "greeting")

TIECC = sys.argv[1] if len(sys.argv) > 1 else "tiecc"
WORK = sys.argv[2] if len(sys.argv) > 2 else None

passed = failed = skipped = 0
failures = []


def check(name, cond, detail=""):
    global passed, failed
    if cond:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        failures.append(name)
        print(f"FAIL {name}" + (f" —— {detail}" if detail else ""))


def skip(name, reason):
    global skipped
    skipped += 1
    print(f"SKIP {name} —— {reason}")


def run(args, cwd=None):
    # 构建类命令须找到标准库与运行时 C 文件（见文件头说明）。
    env = dict(os.environ)
    env["TIECC_STDLIB"] = os.path.join(REPO, "stdlib")
    env["TIEDIRECT_RUNTIME_C"] = os.path.join(
        REPO, "src", "runtime", "td_runtime.c")
    p = subprocess.run([TIECC] + args, cwd=cwd,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120, env=env)
    return p.returncode, p.stdout, p.stderr


def has(cmd):
    return shutil.which(cmd) is not None


def _png_pixels(data):
    # 最小 PNG 解码（D-INT-129，I-5 自定义图标对照）：只支持 8-bit、
    # 非隔行、色型 6（RGBA），滤波器 0-4。返回 (w, h, rgba)。
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    pos = 8
    idat = b""
    w = h = None
    while pos < len(data):
        ln = struct.unpack(">I", data[pos:pos + 4])[0]
        typ = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + ln]
        if typ == b"IHDR":
            w, h, bd, ct, _, _, ic = struct.unpack(">IIBBBBB", chunk)
            assert bd == 8 and ct == 6 and ic == 0
        elif typ == b"IDAT":
            idat += chunk
        pos += 12 + ln
    raw = zlib.decompress(idat)
    stride = w * 4
    out = bytearray()
    prev = bytearray(stride)
    for y in range(h):
        f = raw[y * (1 + stride)]
        row = bytearray(raw[y * (1 + stride) + 1:(y + 1) * (1 + stride)])
        for i in range(len(row)):
            a = row[i - 4] if i >= 4 else 0
            b = prev[i]
            c = prev[i - 4] if i >= 4 else 0
            if f == 1:
                pred = a
            elif f == 2:
                pred = b
            elif f == 3:
                pred = (a + b) // 2
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
            else:
                pred = 0
            row[i] = (row[i] + pred) & 0xFF
        out += row
        prev = row
    return (w, h, bytes(out))


def _axml_icon_ref(apk_bytes):
    # 最小 AXML 读数（D-INT-129，I-6 合并接线对照）：从 APK 的
    # AndroidManifest.xml 读 application 的 icon 属性，返回
    # (is_reference, ref_id)。串池按 flags 分支：UTF-8（0x100，
    # aapt2 同款双长度前缀）与旧 UTF-16 都认。
    import zipfile as _zf
    with _zf.ZipFile(io.BytesIO(apk_bytes)) as z:
        axml = z.read("AndroidManifest.xml")
    assert axml[:2] == struct.pack("<H", 0x0003)
    pos = 8
    strings = []
    while pos + 8 <= len(axml):
        typ, hsz, size = struct.unpack_from("<HHI", axml, pos)
        if size < 8 or pos + size > len(axml):
            break
        chunk = axml[pos:pos + size]
        if typ == 0x0001:
            count, _, flags, sstart = struct.unpack_from("<IIII", chunk, 8)
            utf8 = bool(flags & 0x100)
            for i in range(count):
                off = struct.unpack_from("<I", chunk, 28 + 4 * i)[0]
                sp = sstart + off
                if utf8:
                    # UTF-8 串：[UTF-16 长度][UTF-8 长度] + 字节 + NUL；
                    # 每个长度 <0x80 时 1 字节，否则 2 字节（首字节高位置位）。
                    p = sp
                    u8len = 0
                    for which in range(2):
                        b0 = chunk[p]
                        if b0 & 0x80:
                            ln = ((b0 & 0x7F) << 8) | chunk[p + 1]
                            p += 2
                        else:
                            ln = b0
                            p += 1
                        if which == 1:
                            u8len = ln
                    strings.append(chunk[p:p + u8len].decode(
                        "utf-8", errors="replace"))
                    continue
                ln = struct.unpack_from("<H", chunk, sp)[0]
                p = sp + 2
                if ln & 0x8000:
                    ln = ((ln & 0x7FFF) << 16) | struct.unpack_from(
                        "<H", chunk, p)[0]
                    p += 2
                units = struct.unpack_from("<%dH" % ln, chunk, p)
                strings.append(bytes().join(
                    c.to_bytes(2, "little") for c in units).decode(
                        "utf-16-le", errors="replace"))
        elif typ == 0x0102:
            ns_idx, name_idx = struct.unpack_from("<II", chunk, 16)
            if strings[name_idx] != "application":
                pos += size
                continue
            astart, asize, acount = struct.unpack_from("<HHH", chunk, 24)
            for i in range(acount):
                ap = 16 + astart + i * 20
                a_ns, a_name, _raw, _sz, _r0, dtype, data = \
                    struct.unpack_from("<IIIHBBI", chunk, ap)
                if strings[a_name] == "icon":
                    return (dtype == 0x01, data)
            return (False, 0)
        pos += size
    return (False, 0)


def main():
    work = WORK or tempfile.mkdtemp(prefix="tiecc-cli-tests-")
    os.makedirs(work, exist_ok=True)
    print(f"工作目录：{work}")
    print(f"tiecc：{TIECC}")

    # ---- --version / --help ----
    rc, out, err = run(["--version"])
    check("version-format",
          rc == 0 and re.fullmatch(
              r"tiecc 0\.0\.1-dev \(IR v1, [0-9a-f]+\)\n?", out) is not None,
          f"rc={rc} out={out!r}")
    rc, out, err = run(["-v"])
    check("version-short", rc == 0 and out.startswith("tiecc 0.0.1-dev"),
          f"rc={rc} out={out!r}")
    rc, out, err = run(["--help"])
    check("help", rc == 0 and "用法：tiecc" in out and "build-apk" in out,
          f"rc={rc}")
    rc, out, err = run([])
    check("no-args", rc == 2, f"rc={rc}")
    for cmd in ("new", "build", "build-apk", "diagnose", "verify-apk",
                "complete"):
        rc, out, err = run([cmd, "--help"])
        check(f"help-{cmd}", rc == 0 and "用法" in out, f"rc={rc} out={out!r}")

    # ---- 未知命令 / 参数（CLI-001 +“是否指”提示，§7.1）----
    rc, out, err = run(["buid"])
    check("unknown-command-suggest",
          rc == 2 and "CLI-001" in err and "是否指 build？" in err,
          f"rc={rc} err={err!r}")
    rc, out, err = run(["zzzqqq"])
    check("unknown-command-no-suggest",
          rc == 2 and "CLI-001" in err and "是否指" not in err,
          f"rc={rc} err={err!r}")
    rc, out, err = run(["complete", "--fil"])
    check("unknown-option-suggest",
          rc == 2 and "CLI-001" in err and "是否指 --file？" in err,
          f"rc={rc} err={err!r}")
    rc, out, err = run(["verify-apk", "/tmp/x.apk", "--verbos"])
    check("unknown-option-verify-apk",
          rc == 2 and "CLI-001" in err and "是否指 --verbose？" in err,
          f"rc={rc} err={err!r}")

    # ---- new ----
    proj = os.path.join(work, "myapp")
    rc, out, err = run(["new", "myapp", "--apk"], cwd=work)
    ks = os.path.join(proj, ".tie", "debug.keystore")
    proj_file = os.path.join(proj, "tiedirect.proj")
    main_t = os.path.join(proj, "src", "main.t")
    check("new-apk-files",
          rc == 0 and os.path.isfile(proj_file) and os.path.isfile(main_t)
          and os.path.isfile(ks),
          f"rc={rc} err={err!r}")
    if os.path.isfile(ks):
        check("new-keystore-mode-0600",
              stat.S_IMODE(os.stat(ks).st_mode) == 0o600,
              f"mode={oct(stat.S_IMODE(os.stat(ks).st_mode))}")
        magic = open(ks, "rb").read(8)
        if magic == b"TIEKEY1\n":
            # 打包组冻结格式（signer.h）：TIEKEY1 + salt + 证书 + 掩码私钥。
            check("new-keystore-tiekey1-format", True)
            check("new-keystore-fingerprint-line",
                  re.search(r"\[new\] 调试密钥指纹前 16 位：[0-9a-f]{16}",
                            out) is not None,
                  f"out={out!r}")
        elif has("keytool"):
            # 回退路径（packaging 未落盘时的 JKS）：keytool 可读。
            p = subprocess.run(
                ["keytool", "-list", "-keystore", ks,
                 "-storepass", "tiecc-debug"],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                timeout=60)
            check("new-keystore-listable",
                  p.returncode == 0 and "tie-debug" in p.stdout,
                  f"rc={p.returncode} out={p.stdout!r}")
        else:
            skip("new-keystore-format", "既非 TIEKEY1 也无 keytool")
    if os.path.isfile(proj_file):
        text = open(proj_file, encoding="utf-8").read()
        check("new-apk-proj",
              "package = com.example.myapp" in text
              and "min_sdk = 26" in text and "target_sdk = 35" in text,
              f"proj={text!r}")
    if os.path.isfile(main_t):
        text = open(main_t, encoding="utf-8").read()
        check("new-apk-main-t",
              "你好 TieDirect" in text or "你好" in text,
              f"main.t={text[:200]!r}")

    rc, out, err = run(["new", "myapp", "--apk"], cwd=work)
    check("new-duplicate-dir",
          rc == 2 and "CLI-022" in err, f"rc={rc} err={err!r}")
    rc, out, err = run(["new", "a/b"], cwd=work)
    check("new-bad-name-slash",
          rc == 2 and "CLI-021" in err, f"rc={rc} err={err!r}")
    rc, out, err = run(["new", ".hidden"], cwd=work)
    check("new-bad-name-dot",
          rc == 2 and "CLI-021" in err, f"rc={rc} err={err!r}")

    rc, out, err = run(["new", "console1"], cwd=work)
    cproj = os.path.join(work, "console1")
    check("new-console-no-keystore",
          rc == 0 and not os.path.exists(os.path.join(cproj, ".tie")),
          f"rc={rc} err={err!r}")
    if os.path.isfile(os.path.join(cproj, "tiedirect.proj")):
        text = open(os.path.join(cproj, "tiedirect.proj"),
                    encoding="utf-8").read()
        check("new-console-no-android-section",
              "[android]" not in text, f"proj={text!r}")

    rc, out, err = run(["new", "我的应用", "--apk"], cwd=work)
    check("new-chinese-name-package",
          rc == 0 and os.path.isfile(
              os.path.join(work, "我的应用", "tiedirect.proj")),
          f"rc={rc} err={err!r}")
    if os.path.isfile(os.path.join(work, "我的应用", "tiedirect.proj")):
        text = open(os.path.join(work, "我的应用", "tiedirect.proj"),
                    encoding="utf-8").read()
        check("new-chinese-name-package-rule",
              "package = com.example.app" in text,
              f"proj={text!r}")

    custom = os.path.join(work, "custom-dir")
    rc, out, err = run(["new", "p1", "--path", custom], cwd=work)
    check("new-path",
          rc == 0 and os.path.isfile(os.path.join(custom, "tiedirect.proj")),
          f"rc={rc} err={err!r}")
    rc, out, err = run(["new", "g1", "--no-git"], cwd=work)
    check("new-no-git",
          rc == 0 and not os.path.exists(os.path.join(work, "g1", ".git")),
          f"rc={rc} err={err!r}")

    rc, out, err = run(["new", "enapp", "--language", "en"], cwd=work)
    check("new-language-en",
          rc == 1 and "TD-F-505" in err, f"rc={rc} err={err!r}")
    rc, out, err = run(["new", "frapp", "--language", "fr"], cwd=work)
    check("new-language-fr",
          rc == 2 and "CLI-033" in err, f"rc={rc} err={err!r}")

    # ---- new --permission-demo（W10，设计 §7.2/§8.1）----
    # 无工程名时默认 permission-demo（含 --apk 的含义）。
    rc, out, err = run(["new", "--permission-demo", "--no-git"], cwd=work)
    demo = os.path.join(work, "permission-demo")
    demo_proj = os.path.join(demo, "tiedirect.proj")
    demo_main = os.path.join(demo, "src", "main.t")
    check("new-permission-demo-default",
          rc == 0 and os.path.isfile(demo_proj) and os.path.isfile(demo_main),
          f"rc={rc} err={err!r}")
    if os.path.isfile(demo_proj) and os.path.isfile(demo_main):
        ptext = open(demo_proj, encoding="utf-8").read()
        mtext = open(demo_main, encoding="utf-8").read()
        check("new-permission-demo-content",
              "package = com.example.permission_demo" in ptext
              and "@附加权限(\"android.permission.CAMERA\")" in mtext
              and "请求权限(\"android.permission.CAMERA\")" in mtext
              and "注册广播接收器(\"com.example.permission_demo.PING\")"
              in mtext
              and "申请权限完毕" in mtext and "获得广播" in mtext
              and "权限结果 " in mtext,
              f"proj={ptext!r} main={mtext[:400]!r}")
    # 具名形态：广播动作随工程包名走；脚手架工程能编出 APK。
    rc, out, err = run(["new", "mydemo", "--permission-demo", "--apk",
                        "--no-git"], cwd=work)
    mydemo = os.path.join(work, "mydemo")
    mydemo_main = os.path.join(mydemo, "src", "main.t")
    check("new-permission-demo-named",
          rc == 0 and os.path.isfile(mydemo_main),
          f"rc={rc} err={err!r}")
    if os.path.isfile(mydemo_main):
        mtext = open(mydemo_main, encoding="utf-8").read()
        check("new-permission-demo-ping-action",
              "注册广播接收器(\"com.example.mydemo.PING\")" in mtext,
              f"main={mtext[:400]!r}")
    rc, out, err = run(["build-apk"], cwd=mydemo)
    demo_apk = os.path.join(mydemo, "out", "mydemo.apk")
    check("new-permission-demo-builds",
          rc == 0 and os.path.isfile(demo_apk)
          and os.path.getsize(demo_apk) > 0,
          f"rc={rc} err={err!r}")
    # 二次构建应命中 dex 缓存（W10 CLI 收尾：--verbose 的 dex-cache 行）。
    rc, out, err = run(["build-apk", "--verbose"], cwd=mydemo)
    check("build-apk-dex-cache-line",
          rc == 0 and "dex-cache: hit=" in out,
          f"rc={rc} out={out!r} err={err!r}")

    # ---- new --webview-demo / --tts-demo / --overlay-demo（W10）----
    # 各模板默认名 = 旗标名去 --；一次只能选一个演示模板。演示程序
    # 的 @code 平台调用须 --android-jar（无 jar 时跳过构建断言）。
    real_jar = os.path.expanduser(
        "~/workspace/aster-tiecode-plugin/tools/android.jar")
    for flag, dname, package, markers in [
        ("--webview-demo", "webview-demo", "com.example.webview_demo",
         ["@JavascriptInterface", "TieDirectWebViewClient",
          "TieDirectWebChromeClient", "addJavascriptInterface",
          "setJavaScriptEnabled", "data:text/html", "JS桥调用 问候",
          "网页加载完毕", "网页脚本弹窗"]),
        ("--tts-demo", "tts-demo", "com.example.tts_demo",
         ["TieDirectTtsInitListener", "TieDirectTtsProgressListener",
          "语音合成就绪", "语音朗读完成", "new android.os.Bundle()",
          "@附加能力(\"语音合成\")"]),
        ("--overlay-demo", "overlay-demo", "com.example.overlay_demo",
         ["SYSTEM_ALERT_WINDOW", "TieDirectOverlayListener",
          "悬浮窗触摸", "WindowManager$LayoutParams"]),
    ]:
        rc, out, err = run(["new", flag, "--no-git"], cwd=work)
        demo = os.path.join(work, dname)
        demo_main = os.path.join(demo, "src", "main.t")
        demo_proj = os.path.join(demo, "tiedirect.proj")
        check(f"new-{dname}-default",
              rc == 0 and os.path.isfile(demo_main)
              and os.path.isfile(demo_proj), f"rc={rc} err={err!r}")
        if os.path.isfile(demo_main) and os.path.isfile(demo_proj):
            mtext = open(demo_main, encoding="utf-8").read()
            ptext = open(demo_proj, encoding="utf-8").read()
            check(f"new-{dname}-content",
                  f"package = {package}" in ptext
                  and all(m in mtext for m in markers),
                  f"proj={ptext!r} main={mtext[:300]!r}")
            if os.path.isfile(real_jar):
                rc, out, err = run(["build-apk", "--android-jar", real_jar],
                                   cwd=demo)
                demo_apk = os.path.join(demo, "out", dname + ".apk")
                check(f"new-{dname}-builds",
                      rc == 0 and os.path.isfile(demo_apk)
                      and os.path.getsize(demo_apk) > 0,
                      f"rc={rc} out={out!r} err={err!r}")
                if os.path.isfile(demo_apk):
                    rc, out, err = run(["verify-apk", demo_apk])
                    check(f"new-{dname}-verify-apk",
                          rc == 0 and "verify-apk: PASS" in out,
                          f"rc={rc} out={out!r} err={err!r}")
                    # D-INT-72: tts-demo 清单须含 TTS <queries>（Android
                    # 11+ 包可见性）。AXML 字符串池现为 UTF-8，直接搜
                    # 字节（旧 UTF-16LE 形态也认）。覆盖源码 @附加能力
                    # -> driver 合并 -> 清单生成全链路（driver 曾用 CLI
                    # --capability 覆盖掉源码能力，清单缺 queries、onInit
                    # 回 -1）。
                    if dname == "tts-demo":
                        try:
                            zf = zipfile.ZipFile(demo_apk)
                            mdata = zf.read("AndroidManifest.xml")
                            has_q = (b"android.intent.action.TTS_SERVICE"
                                     in mdata
                                     or "android.intent.action.TTS_SERVICE"
                                     .encode("utf-16-le") in mdata)
                        except Exception as e:
                            has_q = False
                            err = repr(e)
                        check("new-tts-demo-manifest-queries",
                              has_q, f"err={err!r}")
            else:
                skip(f"new-{dname}-builds", "no android.jar on this machine")
    # 多模板同用 → CLI-001。
    rc, out, err = run(["new", "--webview-demo", "--tts-demo", "--no-git"],
                       cwd=work)
    check("new-two-demos-conflict",
          rc == 2 and "CLI-001" in err, f"rc={rc} err={err!r}")

    # ---- build / build-apk 参数校验（在 myapp 工程内）----
    rc, out, err = run(["build", "--jobs", "2"], cwd=proj)
    check("build-jobs-gt-1",
          rc == 2 and "CLI-036" in err, f"rc={rc} err={err!r}")
    rc, out, err = run(["build", "--abi", "x86_64"], cwd=proj)
    check("build-bad-abi",
          rc == 2 and "CLI-031" in err, f"rc={rc} err={err!r}")
    rc, out, err = run(["build", "--language", "fr"], cwd=proj)
    check("build-language-fr",
          rc == 2 and "CLI-033" in err, f"rc={rc} err={err!r}")
    rc, out, err = run(["build", "--language", "en"], cwd=proj)
    check("build-language-en",
          rc == 1 and "TD-F-505" in err, f"rc={rc} err={err!r}")
    rc, out, err = run(["build-apk", "--capability", "bogus"], cwd=proj)
    check("build-apk-bad-capability",
          rc == 2 and "CLI-301" in err and "已知能力名" in err
          and "notify" in err and "wifi-scan" in err,
          f"rc={rc} err={err!r}")
    # D-INT-80：--carrier 只接受 activity|native。
    rc, out, err = run(["build-apk", "--carrier", "bogus"], cwd=proj)
    check("build-apk-bad-carrier",
          rc == 2 and "CLI-001" in err, f"rc={rc} err={err!r}")
    rc, out, err = run(["build-apk", "--release"], cwd=proj)
    check("build-apk-release-no-keystore",
          rc == 1 and "PKG-421" in err, f"rc={rc} err={err!r}")
    rc, out, err = run(["build-apk", "--page-size", "8192"], cwd=proj)
    check("build-apk-bad-page-size",
          rc == 2 and "CLI-001" in err, f"rc={rc} err={err!r}")
    # W7 multidex CLI：--multidex-keep 与 --no-multidex 同用 → CLI-304；
    # --multidex-keep 指不存在的文件 → CLI-303（驱动层，须先进到构建）。
    rc, out, err = run(["build-apk", "--no-multidex",
                        "--multidex-keep", "keep.txt"], cwd=proj)
    check("build-apk-multidex-keep-conflict",
          rc == 2 and "CLI-304" in err, f"rc={rc} err={err!r}")
    rc, out, err = run(["build-apk", "--multidex-keep",
                        "no-such-keep.txt"], cwd=proj)
    check("build-apk-multidex-keep-missing",
          rc == 1 and "CLI-303" in err, f"rc={rc} err={err!r}")
    rc, out, err = run(["build"], cwd=work)  # 非工程目录
    check("build-not-a-project",
          rc == 2 and "CLI-002" in err, f"rc={rc} err={err!r}")

    # ---- build / build-apk / diagnose 端到端（第 1 阶段集成后为真实构建）----
    # build：问候模板是 Android 程序（无 main），控制台链接在缺 main
    # 处失败（PKG-431）；能走到链接即证明词法→解析→语义→HIR→IR→后端
    # 全程已通（CLI-090 / TD-* 前端错误均不在此列）。
    rc, out, err = run(["build"], cwd=proj)
    check("build-console-link-no-main",
          rc == 1 and "PKG-431" in err and "CLI-090" not in err,
          f"rc={rc} err={err!r}")
    rc, out, err = run(["build-apk"], cwd=proj)
    apk = os.path.join(proj, "out", "myapp.apk")
    check("build-apk",
          rc == 0 and os.path.isfile(apk) and os.path.getsize(apk) > 0,
          f"rc={rc} err={err!r}")
    # D-INT-80：--carrier activity|native 均能走完 build-apk 的前提是
    # 工程有 DEX 载体类；问候工程无 @code 内容、不发 DEX，Activity
    # 载体无载体类可继承（主 Activity 仍是 NativeActivity，而它靠
    # lib_name 找 .so，Activity 模式又不写 lib_name），故报 CLI-305
    # fail-fast；native 仍正常出包。Activity 载体的行为分支由
    # dex/runtime/backend/packaging 套件断言。
    rc, out, err = run(["build-apk", "--carrier", "activity"], cwd=proj)
    check("build-apk-carrier-activity",
          rc == 1 and "CLI-305" in err, f"rc={rc} err={err!r}")
    rc, out, err = run(["build-apk", "--carrier", "native"], cwd=proj)
    check("build-apk-carrier-native",
          rc == 0 and os.path.isfile(apk) and os.path.getsize(apk) > 0,
          f"rc={rc} err={err!r}")

    # ---- --no-sign（W8，S2-N29）与 CLI-302 ----
    proj_ns = os.path.join(work, "nosign")
    rc, out, err = run(["new", "nosign", "--apk"], cwd=work)
    ks_ns = os.path.join(proj_ns, ".tie", "debug.keystore")
    # new --apk 已预建调试密钥；删掉它，--no-sign 构建不得重建。
    if os.path.isfile(ks_ns):
        os.remove(ks_ns)
    rc, out, err = run(["build-apk", "--no-sign"], cwd=proj_ns)
    apk_ns = os.path.join(proj_ns, "out", "nosign.apk")
    check("build-apk-no-sign",
          rc == 0 and os.path.isfile(apk_ns)
          and "warning: unsigned APK cannot be installed" in err
          and not os.path.isfile(ks_ns),
          f"rc={rc} err={err!r}")
    # 未签名 APK：verify-apk 的签名三项 skip，其余照常，总体 PASS。
    rc, out, err = run(["verify-apk", apk_ns])
    check("verify-no-sign-apk",
          rc == 0 and "[verify] v1 签名：skip" in out
          and "[verify] v2 签名：skip" in out
          and "[verify] v3 签名：skip" in out
          and "verify-apk: PASS" in out, f"rc={rc} out={out!r}")
    rc, out, err = run(["build-apk", "--no-sign", "--keystore", "x.ks"],
                       cwd=proj_ns)
    check("build-apk-no-sign-keystore",
          rc == 2 and "CLI-302" in err, f"rc={rc} err={err!r}")
    rc, out, err = run(["build-apk", "--no-sign", "--key-alias", "a"],
                       cwd=proj_ns)
    check("build-apk-no-sign-key-alias",
          rc == 2 and "CLI-302" in err, f"rc={rc} err={err!r}")

    # ---- --android-jar（W9 集成，选项 B）----
    # 显式路径不存在 → 立即 BND-133，不继续往下找（D-W9-1）。
    rc, out, err = run(["build-apk", "--android-jar",
                        os.path.join(work, "no-such-android.jar")], cwd=proj)
    check("build-apk-android-jar-missing",
          rc == 1 and "BND-133" in err, f"rc={rc} err={err!r}")
    # 真实 jar → 构建成功，且问候程序产物逐字节不变（平台表加载不
    # 影响无绑定引用的程序）。
    real_jar = os.path.expanduser(
        "~/workspace/aster-tiecode-plugin/tools/android.jar")
    if os.path.isfile(real_jar):
        with open(apk, "rb") as f:
            before = f.read()
        rc, out, err = run(["build-apk", "--android-jar", real_jar], cwd=proj)
        with open(apk, "rb") as f:
            after = f.read()
        check("build-apk-android-jar-ok",
              rc == 0 and before == after, f"rc={rc} err={err!r}")
    else:
        skip("build-apk-android-jar-ok", "no android.jar on this machine")

    # ---- 资源/R 管线端到端（第 3 段 W8，设计 §6）----
    # 合成最小 AAR：classes.jar 内一个手写最小类文件（BND-106 要求
    # 至少一个类；无泛型签名，避开 BND-118）+ 文本 AndroidManifest
    # （包名读不出时建池兜底）+ R.txt + res/。工程经 @外部依赖库
    # 声明它，并在事件里用 R.string / R.layout / R.styleable[0]。
    def _dummy_class():
        def u1(b):
            return struct.pack(">B", b)
        def u2(n):
            return struct.pack(">H", n)
        def u4(n):
            return struct.pack(">I", n)
        def utf8(s):
            b = s.encode()
            return u1(1) + u2(len(b)) + b
        cp = b""
        cp += u1(7) + u2(3)
        cp += u1(7) + u2(4)
        cp += utf8("com/example/test/Dummy")
        cp += utf8("java/lang/Object")
        cp += utf8("<init>")
        cp += utf8("()V")
        cp += u1(12) + u2(5) + u2(6)
        cp += u1(10) + u2(2) + u2(7)
        cp += utf8("Code")
        code = bytes([0x2a, 0xb7, 0x00, 0x08, 0xb1])
        code_attr = (u2(9) + u4(2 + 2 + 4 + len(code) + 2 + 2)
                     + u2(1) + u2(1) + u4(len(code)) + code + u2(0) + u2(0))
        method = u2(0x0001) + u2(5) + u2(6) + u2(1) + code_attr
        return (u4(0xCAFEBABE) + u2(0) + u2(52) + u2(10) + cp
                + u2(0x0021) + u2(1) + u2(2) + u2(0) + u2(0) + u2(1)
                + method + u2(0))

    def _make_test_aar(path):
        rtxt = ("int string app_name 0x0\nint string hello 0x0\n"
                "int layout main 0x0\n"
                "int[] styleable MyView { 0x0, 0x0 }\n"
                "int styleable MyView_title 0\n"
                "int styleable MyView_android_layout_width 1\n"
                "int attr title 0x0\nint id my_button 0x0\n")
        values = ('<?xml version="1.0" encoding="utf-8"?>\n<resources>\n'
                  '    <string name="app_name">Demo</string>\n'
                  '    <string name="hello">Hi</string>\n'
                  '    <attr name="title" format="string" />\n'
                  '    <declare-styleable name="MyView">\n'
                  '        <attr name="title" />\n'
                  '        <attr name="android:layout_width" />\n'
                  '    </declare-styleable>\n</resources>\n')
        layout = ('<?xml version="1.0"?>\n<LinearLayout '
                  'xmlns:android="http://schemas.android.com/apk/res/'
                  'android">\n'
                  '    <TextView android:id="@+id/my_button" />\n'
                  '</LinearLayout>\n')
        import io
        jar = io.BytesIO()
        with zipfile.ZipFile(jar, "w") as z:
            z.writestr("com/example/test/Dummy.class", _dummy_class())
        with zipfile.ZipFile(path, "w") as z:
            z.writestr("classes.jar", jar.getvalue())
            z.writestr("AndroidManifest.xml",
                       '<manifest package="com.example.test" />\n')
            z.writestr("R.txt", rtxt)
            z.writestr("res/values/values.xml", values)
            z.writestr("res/layout/main.xml", layout)

    def _make_icon_aar(path, icon_png):
        # D-INT-129 (I-6)：声明应用图标的 AAR——文本清单含
        # <application android:icon="@mipmap/lib_icon"> + R.txt
        # mipmap 行 + res/mipmap-mdpi/lib_icon.png。
        rtxt = "int mipmap lib_icon 0x0\n"
        manifest = ('<manifest xmlns:android="http://schemas.android.com/'
                    'apk/res/android" package="com.example.lib">\n'
                    '    <application android:icon="@mipmap/lib_icon" '
                    'android:label="LibLabel"></application>\n</manifest>\n')
        jar = io.BytesIO()
        with zipfile.ZipFile(jar, "w") as z:
            z.writestr("com/example/test/Dummy.class", _dummy_class())
        with zipfile.ZipFile(path, "w") as z:
            z.writestr("classes.jar", jar.getvalue())
            z.writestr("AndroidManifest.xml", manifest)
            z.writestr("R.txt", rtxt)
            z.writestr("res/mipmap-mdpi/lib_icon.png", icon_png)

    resproj = os.path.join(work, "resapp")
    rc, out, err = run(["new", "resapp", "--apk", "--no-git"], cwd=work)
    check("res-new", rc == 0 and os.path.isfile(
        os.path.join(resproj, "src", "main.t")), f"rc={rc} err={err!r}")
    if rc == 0:
        os.makedirs(os.path.join(resproj, "deps"), exist_ok=True)
        _make_test_aar(os.path.join(resproj, "deps", "test.aar"))
        main_t = os.path.join(resproj, "src", "main.t")
        text = open(main_t, encoding="utf-8").read()
        text = text.replace(
            "类 主窗口: 活动",
            '@外部依赖库("../deps/test.aar")\n类 主窗口: 活动')
        text = text.replace(
            '        文本.输出("你好 TieDirect")',
            '        变量 标题编号: 整数 = R.string.app_name\n'
            '        变量 布局编号: 整数 = R.layout.main\n'
            '        变量 样式编号: 整数 = R.styleable.MyView[0]\n'
            '        文本.输出("你好 TieDirect")')
        open(main_t, "w", encoding="utf-8").write(text)
        rc, out, err = run(["build-apk", "--verbose"], cwd=resproj)
        res_apk = os.path.join(resproj, "out", "resapp.apk")
        check("res-build-apk",
              rc == 0 and os.path.isfile(res_apk),
              f"rc={rc} out={out!r} err={err!r}")
        check("res-verbose-line",
              "resource: test.aar R.txt rows=8 "
              "ids=0x7f020000-0x7f050000 res files=2" in out,
              f"out={out!r}")  # D-INT-129: 应用图标占首位类型号
              # （mipmap=0x7f01），库类型号顺延一位
        if os.path.isfile(res_apk):
            with zipfile.ZipFile(res_apk) as z:
                names = z.namelist()
            check("res-apk-contents",
                  "res/layout/main.xml" in names
                  and "res/values/values.xml" in names
                  and "classes.dex" in names,
                  f"names={names!r}")
            rc, out, err = run(["verify-apk", res_apk, "--verbose"])
            check("res-verify-apk",
                  rc == 0 and "verify-apk: PASS" in out
                  and "[verify] 资源：ok" in out,
                  f"rc={rc} out={out!r}")
    # D-INT-129 (I-5)：自定义图标——proj [android] icon + 母版下采样。
    iconproj = os.path.join(work, "iconapp")
    rc, out, err = run(["new", "iconapp", "--apk", "--no-git"], cwd=work)
    check("icon-new", rc == 0 and os.path.isfile(
        os.path.join(iconproj, "tiedirect.proj")), f"rc={rc} err={err!r}")
    if rc == 0:
        os.makedirs(os.path.join(iconproj, "res"), exist_ok=True)
        master_src = os.path.join(HERE, "..", "packaging", "fixtures",
                                  "icon", "master192.png")
        shutil.copyfile(master_src,
                        os.path.join(iconproj, "res", "icon.png"))
        proj_file = os.path.join(iconproj, "tiedirect.proj")
        text = open(proj_file, encoding="utf-8").read()
        text = text.replace("[android]\n", "[android]\nicon = res/icon.png\n")
        open(proj_file, "w", encoding="utf-8").write(text)
        rc, out, err = run(["build-apk"], cwd=iconproj)
        icon_apk = os.path.join(iconproj, "out", "iconapp.apk")
        check("icon-build-apk",
              rc == 0 and os.path.isfile(icon_apk),
              f"rc={rc} out={out!r} err={err!r}")
        if os.path.isfile(icon_apk):
            with zipfile.ZipFile(icon_apk) as z:
                names = z.namelist()
                xxx = z.read("res/mipmap-xxxhdpi/ic_launcher.png")
            check("icon-apk-contents",
                  "resources.arsc" in names
                  and "res/mipmap-mdpi/ic_launcher.png" in names
                  and "res/mipmap-xxxhdpi/ic_launcher.png" in names,
                  f"names={names!r}")
            # xxxhdpi 逐像素等于母版（不重采样）。
            check("icon-xxxhdpi-pixels",
                  _png_pixels(xxx) == _png_pixels(open(master_src,
                                                       "rb").read()),
                  "xxxhdpi pixels differ from master")
            rc, out, err = run(["verify-apk", icon_apk, "--verbose"])
            check("icon-verify-apk",
                  rc == 0 and "verify-apk: PASS" in out
                  and "[verify] 启动器图标：ok" in out,
                  f"rc={rc} out={out!r}")
    # 负向：icon 指的路径不存在 → MFT-352，不出包。
    iconbad = os.path.join(work, "iconbad")
    rc, out, err = run(["new", "iconbad", "--apk", "--no-git"], cwd=work)
    if rc == 0:
        proj_file = os.path.join(iconbad, "tiedirect.proj")
        text = open(proj_file, encoding="utf-8").read()
        text = text.replace("[android]\n",
                            "[android]\nicon = res/missing.png\n")
        open(proj_file, "w", encoding="utf-8").write(text)
        rc, out, err = run(["build-apk"], cwd=iconbad)
        check("icon-missing-file",
              rc != 0 and "MFT-352" in out + err
              and not os.path.isfile(
                  os.path.join(iconbad, "out", "iconbad.apk")),
              f"rc={rc} out={out!r} err={err!r}")
    # D-INT-129 (I-6)：AAR 合并接线——声明图标的 AAR 进清单；
    # proj 图标优先于 AAR 图标（§7.4）。
    mergeproj = os.path.join(work, "mergeapp")
    rc, out, err = run(["new", "mergeapp", "--apk", "--no-git"], cwd=work)
    check("merge-new", rc == 0 and os.path.isfile(
        os.path.join(mergeproj, "tiedirect.proj")), f"rc={rc} err={err!r}")
    if rc == 0:
        os.makedirs(os.path.join(mergeproj, "deps"), exist_ok=True)
        master_src = os.path.join(HERE, "..", "packaging", "fixtures",
                                  "icon", "master192.png")
        _make_icon_aar(os.path.join(mergeproj, "deps", "icon.aar"),
                       open(master_src, "rb").read())
        main_t = os.path.join(mergeproj, "src", "main.t")
        text = open(main_t, encoding="utf-8").read()
        text = text.replace(
            "类 主窗口: 活动",
            '@外部依赖库("../deps/icon.aar")\n类 主窗口: 活动')
        open(main_t, "w", encoding="utf-8").write(text)
        rc, out, err = run(["build-apk", "--verbose"], cwd=mergeproj)
        merge_apk = os.path.join(mergeproj, "out", "mergeapp.apk")
        check("merge-build-apk",
              rc == 0 and os.path.isfile(merge_apk),
              f"rc={rc} out={out!r} err={err!r}")
        if os.path.isfile(merge_apk):
            with open(merge_apk, "rb") as f:
                apk_bytes = f.read()
            is_ref, ref_id = _axml_icon_ref(apk_bytes)
            # AAR 的 lib_icon 是 mipmap 类型第 2 个 entry（应用
            # ic_launcher 占 entry 0）→ 0x7f010001。
            check("merge-aar-icon",
                  is_ref and ref_id == 0x7f010001,
                  f"is_ref={is_ref} ref_id={ref_id:#x}")
            check("merge-verbose-line",
                  "manifest: merged AAR components" in out,
                  f"out={out!r}")
            rc, out, err = run(["verify-apk", merge_apk, "--verbose"])
            check("merge-verify-apk",
                  rc == 0 and "verify-apk: PASS" in out
                  and "[verify] 启动器图标：ok" in out,
                  f"rc={rc} out={out!r}")
        # proj 图标优先：再配 cfg.icon，重打后图标须回到应用的
        # ic_launcher（0x7f010000），而非 AAR 的 lib_icon。
        os.makedirs(os.path.join(mergeproj, "res"), exist_ok=True)
        shutil.copyfile(master_src,
                        os.path.join(mergeproj, "res", "icon.png"))
        proj_file = os.path.join(mergeproj, "tiedirect.proj")
        text = open(proj_file, encoding="utf-8").read()
        text = text.replace("[android]\n", "[android]\nicon = res/icon.png\n")
        open(proj_file, "w", encoding="utf-8").write(text)
        rc, out, err = run(["build-apk"], cwd=mergeproj)
        check("merge-proj-icon-wins-build",
              rc == 0 and os.path.isfile(merge_apk),
              f"rc={rc} out={out!r} err={err!r}")
        if os.path.isfile(merge_apk):
            with open(merge_apk, "rb") as f:
                apk_bytes = f.read()
            is_ref, ref_id = _axml_icon_ref(apk_bytes)
            check("merge-proj-icon-wins",
                  is_ref and ref_id == 0x7f010000,
                  f"is_ref={is_ref} ref_id={ref_id:#x}")
    # 负向：引用不存在的资源 → TD-F-517。
    resbad = os.path.join(work, "resbad")
    rc, out, err = run(["new", "resbad", "--apk", "--no-git"], cwd=work)
    if rc == 0:
        os.makedirs(os.path.join(resbad, "deps"), exist_ok=True)
        _make_test_aar(os.path.join(resbad, "deps", "test.aar"))
        main_t = os.path.join(resbad, "src", "main.t")
        text = open(main_t, encoding="utf-8").read()
        text = text.replace(
            "类 主窗口: 活动",
            '@外部依赖库("../deps/test.aar")\n类 主窗口: 活动')
        text = text.replace(
            '        文本.输出("你好 TieDirect")',
            '        变量 标题编号: 整数 = R.string.no_such\n'
            '        文本.输出("你好 TieDirect")')
        open(main_t, "w", encoding="utf-8").write(text)
        rc, out, err = run(["build-apk"], cwd=resbad)
        check("res-missing-ref",
              rc == 1 and "TD-F-517" in err, f"rc={rc} err={err!r}")

    # ---- 静态 receiver 端到端（第 3 段 W9，设计 §7.3）----
    # 正向：只声明静态 receiver（生成类 + exported + filter），源码
    # 里既不订阅 #获得广播 也不调 注册广播接收器() —— 构建仍须成功，
    # 这才证明静态声明本身触发了 TieDirectReceiver 进 DEX（否则 C5
    # MFT-341 会让构建失败）；--verbose 有 static receiver 行；
    # verify-apk 通过（含 V-S7 的 receiver 检查）。负向：缺 exported
    # → 构建失败报 MFT-345。
    recvproj = os.path.join(work, "recvapp")
    rc, out, err = run(["new", "recvapp", "--apk", "--no-git"], cwd=work)
    check("recv-new", rc == 0 and os.path.isfile(
        os.path.join(recvproj, "src", "main.t")), f"rc={rc} err={err!r}")
    if rc == 0:
        proj_text = open(os.path.join(recvproj, "tiedirect.proj"),
                         encoding="utf-8").read()
        m = re.search(r"package = (\S+)", proj_text)
        pkg = m.group(1) if m else "com.example.recvapp"
        main_t = os.path.join(recvproj, "src", "main.t")
        text = open(main_t, encoding="utf-8").read()
        frag = ("@附加清单(\"<receiver android:name='.TieDirectReceiver' "
                "android:exported='true'><intent-filter><action "
                f"android:name='{pkg}.PING' /></intent-filter></receiver>\", "
                "节点=\"application\")\n")
        text = text.replace("类 主窗口: 活动", frag + "类 主窗口: 活动")
        open(main_t, "w", encoding="utf-8").write(text)
        rc, out, err = run(["build-apk", "--verbose"], cwd=recvproj)
        recv_apk = os.path.join(recvproj, "out", "recvapp.apk")
        check("recv-build-apk",
              rc == 0 and os.path.isfile(recv_apk),
              f"rc={rc} out={out!r} err={err!r}")
        check("recv-verbose-line",
              f"manifest: static receiver {pkg}.TieDirectReceiver "
              f"exported=true actions={pkg}.PING" in out,
              f"out={out!r}")
        if os.path.isfile(recv_apk):
            rc, out, err = run(["verify-apk", recv_apk, "--verbose"])
            check("recv-verify-apk",
                  rc == 0 and "verify-apk: PASS" in out,
                  f"rc={rc} out={out!r}")
    recvbad = os.path.join(work, "recvbad")
    rc, out, err = run(["new", "recvbad", "--apk", "--no-git"], cwd=work)
    if rc == 0:
        main_t = os.path.join(recvbad, "src", "main.t")
        text = open(main_t, encoding="utf-8").read()
        frag = ("@附加清单(\"<receiver android:name='.TieDirectReceiver'>"
                "<intent-filter><action "
                "android:name='com.example.recvbad.PING' />"
                "</intent-filter></receiver>\", 节点=\"application\")\n")
        text = text.replace("类 主窗口: 活动", frag + "类 主窗口: 活动")
        open(main_t, "w", encoding="utf-8").write(text)
        rc, out, err = run(["build-apk"], cwd=recvbad)
        check("recv-missing-exported",
              rc == 1 and "MFT-345" in err, f"rc={rc} err={err!r}")

    # ---- diagnose ----
    rc, out, err = run(["diagnose", GREETING])
    check("diagnose-greeting",
          rc == 0 and out.strip() == "ok", f"rc={rc} out={out!r} err={err!r}")
    rc, out, err = run(["diagnose", GREETING, "--json"])
    check("diagnose-greeting-json",
          rc == 0 and out.strip() == "ok", f"rc={rc} out={out!r} err={err!r}")
    bad_t = os.path.join(work, "bad.t")
    with open(bad_t, "w", encoding="utf-8") as f:
        f.write("包名 示例\n\n"
                "类 主窗口\n"
                "    方法 取数(): 整数\n"
                "        返回 不存在\n"
                "    结束 方法\n"
                "结束 类\n")
    rc, out, err = run(["diagnose", bad_t, "--json"])
    ok_json = False
    try:
        data = json.loads(out)
        ok_json = (data.get("first_error", {}).get("code") == "TD-F-301"
                   and data.get("error_count") == 1)
    except Exception:
        ok_json = False
    check("diagnose-json-first-error",
          rc == 1 and ok_json, f"rc={rc} out={out!r}")
    # ---- diagnose：C3 任务<T> / 任务组（走真实 stdlib/任务.t）----
    task_ok_t = os.path.join(work, "task_ok.t")
    with open(task_ok_t, "w", encoding="utf-8") as f:
        f.write("包名 示例\n\n"
                "导入 结绳.安卓\n\n"
                "类 主窗口\n"
                "    @异步方法\n"
                "    方法 取数(): 整数\n"
                "        返回 1\n"
                "    结束 方法\n\n"
                "    方法 演示()\n"
                "        变量 组: 任务组 = 创建 任务组()\n"
                "        组.启动(取数())\n"
                "        组.取消全部()\n"
                "    结束 方法\n\n"
                "    @异步方法\n"
                "    方法 流程(): 空\n"
                "        变量 组: 任务组 = 创建 任务组()\n"
                "        组.启动(取数())\n"
                "        等待 组.全部完成()\n"
                "        变量 t: 任务<文本>\n"
                "        变量 d: 逻辑型 = t.是否完成\n"
                "        变量 s: 逻辑型 = t.是否成功\n"
                "        变量 e: 整数 = t.错误码\n"
                "        变量 m: 文本 = t.错误信息\n"
                "        变量 ok: 逻辑型 = t.取消()\n"
                "    结束 方法\n"
                "结束 类\n")
    rc, out, err = run(["diagnose", task_ok_t])
    check("diagnose-task-api-ok",
          rc == 0 and out.strip() == "ok", f"rc={rc} out={out!r} err={err!r}")
    task_bad_t = os.path.join(work, "task_bad.t")
    with open(task_bad_t, "w", encoding="utf-8") as f:
        f.write("包名 示例\n\n"
                "导入 结绳.安卓\n\n"
                "类 主窗口\n"
                "    方法 演示()\n"
                "        变量 t: 任务<文本> = 创建 任务<文本>()\n"
                "    结束 方法\n"
                "结束 类\n")
    rc, out, err = run(["diagnose", task_bad_t, "--json"])
    ok_json = False
    try:
        data = json.loads(out)
        ok_json = (data.get("first_error", {}).get("code") == "TD-F-521"
                   and data.get("error_count") == 1)
    except Exception:
        ok_json = False
    check("diagnose-task-create-521",
          rc == 1 and ok_json, f"rc={rc} out={out!r}")
    # ---- build：C8 任务组（启动/全部完成/取消全部 + 组作用域）----
    # 问候模板是 Android 程序（无 main），控制台链接在缺 main 处失败
    # （PKG-431）；能走到链接即证明词法→解析→语义→HIR→IR→后端全程
    # 已通（含任务组三成员的 IR 接线，见 tests/ir/test_ir.cpp）。
    rc, out, err = run(["new", "groupapp", "--no-git"], cwd=work)
    gproj = os.path.join(work, "groupapp")
    gmain = os.path.join(gproj, "src", "main.t")
    check("build-task-group-new",
          rc == 0 and os.path.isfile(gmain), f"rc={rc} err={err!r}")
    if os.path.isfile(gmain):
        with open(gmain, "w", encoding="utf-8") as f:
            f.write("包名 示例\n\n"
                    "导入 结绳.安卓\n\n"
                    "类 主窗口\n"
                    "    @异步方法\n"
                    "    方法 取数(): 整数\n"
                    "        返回 1\n"
                    "    结束 方法\n\n"
                    "    @异步方法\n"
                    "    方法 取数二(): 整数\n"
                    "        返回 2\n"
                    "    结束 方法\n\n"
                    "    方法 演示()\n"
                    "        变量 组: 任务组 = 创建 任务组()\n"
                    "        组.启动(取数())\n"
                    "        组.启动(取数二())\n"
                    "        组.取消全部()\n"
                    "    结束 方法\n\n"
                    "    @异步方法\n"
                    "    方法 流程(): 空\n"
                    "        变量 组: 任务组 = 创建 任务组()\n"
                    "        组.启动(取数())\n"
                    "        变量 全部: 任务<空> = 组.全部完成()\n"
                    "        等待 全部\n"
                    "        变量 完成否: 逻辑型 = 全部.是否完成\n"
                    "    结束 方法\n\n"
                    "    方法 作用域演示()\n"
                    "        如果 真 则\n"
                    "            变量 组: 任务组 = 创建 任务组()\n"
                    "            组.启动(取数())\n"
                    "        结束 如果\n"
                    "    结束 方法\n\n"
                    "结束 类\n")
        rc, out, err = run(["build"], cwd=gproj)
        check("build-task-group",
              rc == 1 and "PKG-431" in err and "CLI-090" not in err,
              f"rc={rc} out={out!r} err={err!r}")
    # ---- build：C14 状态机行号映射（无 DEX 路径）----
    # 问候模板是 Android 程序（无 main），控制台链接在缺 main 处失败
    # （PKG-431）；但行号映射在 IR 校验后、链接前已写出（设计稿 §6.7），
    # 无 DEX 的构建同样产出 .tie/line-map.txt。探针行号：流程方法 12
    # 行、等待 13 行、取数返回 8 行。
    rc, out, err = run(["new", "mapapp", "--no-git"], cwd=work)
    mproj = os.path.join(work, "mapapp")
    mmain = os.path.join(mproj, "src", "main.t")
    check("build-line-map-new",
          rc == 0 and os.path.isfile(mmain), f"rc={rc} err={err!r}")
    if os.path.isfile(mmain):
        with open(mmain, "w", encoding="utf-8") as f:
            f.write("包名 示例\n\n"
                    "导入 结绳.安卓\n\n"
                    "类 主窗口\n"
                    "    @异步方法\n"
                    "    方法 取数(): 整数\n"
                    "        返回 7\n"
                    "    结束 方法\n\n"
                    "    @异步方法\n"
                    "    方法 流程(): 空\n"
                    "        变量 结果: 整数 = 等待 本对象.取数()\n"
                    "        文本.输出(\"ok\")\n"
                    "    结束 方法\n\n"
                    "结束 类\n")
        rc, out, err = run(["build"], cwd=mproj)
        check("build-line-map-no-dex-link-fails",
              rc == 1 and "PKG-431" in err and "CLI-090" not in err,
              f"rc={rc} out={out!r} err={err!r}")
        lm_path = os.path.join(mproj, ".tie", "line-map.txt")
        lm = ""
        if os.path.isfile(lm_path):
            lm = open(lm_path, encoding="utf-8").read()
        check("build-line-map-no-dex",
              re.search(r"取数\$StateMachine 0 -> \S+src/main\.t:8",
                        lm) is not None
              and re.search(r"流程\$StateMachine 0 -> \S+src/main\.t:13",
                            lm) is not None
              and re.search(r"流程\$StateMachine 1 -> \S+src/main\.t:13",
                            lm) is not None
              # 结果 由等待本身定义、之后未用，不进帧；帧共 9 字段。
              and re.search(r"流程\$Frame\.__await_task_0 8 -> "
                            r"\S+src/main\.t:13", lm) is not None
              and re.search(r"流程\$Frame\.__live_本对象 7 -> "
                            r"\S+src/main\.t:12", lm) is not None
              and "__live_结果__0" not in lm,
              f"line-map={lm!r}")
        rc, out, err = run(["diagnose", "--map", lm_path,
                            "--method", "示例.主窗口.流程",
                            "--segment", "1"])
        check("diagnose-map-no-dex",
              rc == 0 and "src/main.t:13" in out,
              f"rc={rc} out={out!r} err={err!r}")
    # ---- build-apk：C9/C10 coro-demo（V-C1 权限任务形态 + V-C6 TTS
    # 任务形态）----
    # 仓库示例拷到临时工作目录再构建，不写仓库；任务形态的
    # `等待 请求权限(...)` / `等待 语音.朗读(...)` 须干净出包，且 DEX
    # 载体含权限回调转发与 TTS 监听器。C10 起演示页含 @code 平台调用
    #（new TextToSpeech / setOnUtteranceProgressListener），须
    # --android-jar（无 jar 时跳过构建断言，同 W10 的 new-*-builds）。
    coro_src = os.path.join(REPO, "examples", "coro-demo")
    coro_proj = os.path.join(work, "coro-demo")
    shutil.copytree(coro_src, coro_proj, ignore=shutil.ignore_patterns("out"))
    real_jar = os.path.expanduser(
        "~/workspace/aster-tiecode-plugin/tools/android.jar")
    if os.path.isfile(real_jar):
        rc, out, err = run(["build-apk", "--android-jar", real_jar],
                           cwd=coro_proj)
        coro_apk = os.path.join(coro_proj, "out", "协程演示.apk")
        check("build-apk-coro-demo",
              rc == 0 and os.path.isfile(coro_apk)
              and os.path.getsize(coro_apk) > 0,
              f"rc={rc} err={err!r}")
        if os.path.isfile(coro_apk):
            rc, out, err = run(["verify-apk", coro_apk])
            check("build-apk-coro-demo-verify",
                  rc == 0 and "PASS" in out, f"rc={rc} out={out!r} err={err!r}")
            try:
                zf = zipfile.ZipFile(coro_apk)
                dex = zf.read("classes.dex")
                # C10：DEX 含 TTS 双监听器载体（V-C6 页的 @code 安装
                # 触发）；清单含 TTS <queries>（@附加能力("语音合成")，
                # 同 D-INT-72 的 new-tts-demo-manifest-queries）。
                has_tts = (b"TieDirectTtsProgressListener" in dex and
                           b"TieDirectTtsInitListener" in dex)
                # C13：DEX 含任务事件通用转发 nativeOnTaskEvent
                # （权限回调与 TTS 双监听器的通用转发调用）。
                has_task_event = b"nativeOnTaskEvent" in dex
                mdata = zf.read("AndroidManifest.xml")
                # 清单串池现为 UTF-8（旧 UTF-16LE 形态也认）。
                has_q = (b"android.intent.action.TTS_SERVICE" in mdata
                         or "android.intent.action.TTS_SERVICE"
                         .encode("utf-16-le") in mdata)
            except Exception as e:
                has_tts = False
                has_task_event = False
                has_q = False
                err = repr(e)
            check("build-apk-coro-demo-tts-carriers",
                  has_tts, f"err={err!r}")
            check("build-apk-coro-demo-task-event",
                  has_task_event, f"err={err!r}")
            check("build-apk-coro-demo-manifest-queries",
                  has_q, f"err={err!r}")
            # ---- C14：状态机行号映射（设计稿 §6.7 / §12 C14 行）----
            # .tie/line-map.txt 须含两异步方法的段首行与帧字段条目；
            # 段 1 首指令是等待结果赋值，属等待语句本身，故段 1 ->
            # 等待行（申请权限流程 90、朗读流程 128），与 DWARF 行程序
            # 一致。文件路径为绝对路径（sources 为绝对路径），按后缀匹配。
            lm_path = os.path.join(coro_proj, ".tie", "line-map.txt")
            lm = ""
            if os.path.isfile(lm_path):
                lm = open(lm_path, encoding="utf-8").read()
            check("build-apk-coro-demo-line-map-segments",
                  re.search(r"申请权限流程\$StateMachine 0 -> "
                            r"\S+src/main\.t:90", lm) is not None
                  and re.search(r"申请权限流程\$StateMachine 1 -> "
                                r"\S+src/main\.t:90", lm) is not None
                  and re.search(r"朗读流程\$StateMachine 0 -> "
                                r"\S+src/main\.t:116", lm) is not None
                  and re.search(r"朗读流程\$StateMachine 1 -> "
                                r"\S+src/main\.t:128", lm) is not None,
                  f"line-map={lm!r}")
            check("build-apk-coro-demo-line-map-frame-fields",
                  # 帧共 9 字段：7 个固定 + 本对象 + __await_task_0。许可/任务
                  # 不进帧——许可由等待本身定义（恢复时由任务结果赋值）、
                  # 任务被等待消耗、之后未用；跨等待存活的局部才进帧。
                  re.search(r"协程演示\.申请权限流程\$Frame\.__live_本对象 7 -> "
                            r"\S+src/main\.t:89", lm) is not None
                  and re.search(r"协程演示\.申请权限流程\$Frame\.__await_task_0 8 -> "
                                r"\S+src/main\.t:90", lm) is not None
                  and re.search(r"协程演示\.申请权限流程\$Frame\.__state 0 -> "
                                r"\S+src/main\.t:89", lm) is not None
                  and re.search(r"协程演示\.朗读流程\$Frame\.__await_task_0 8 -> "
                                r"\S+src/main\.t:128", lm) is not None
                  and re.search(r"协程演示\.朗读流程\$Frame\.__live_本对象 7 -> "
                                r"\S+src/main\.t:113", lm) is not None
                  and "__live_许可__0" not in lm
                  and "__live_任务__0" not in lm,
                  f"line-map={lm!r}")
            # ---- C15：新增演示页（V-C2 循环、V-C3 长任务、V-C4 失败、
            # V-C5 UI 恢复）的段首行与帧字段条目 ----
            # 循环演示：段 0 -> 体首行 143（计数声明），段 1 -> 等待行
            # 145；计数跨等待进帧（__live_计数__0），循环内部槽位
            # （__loop#2_var/end/step）与许可（__live_许可__1）亦进帧。
            # 会失败的方法无等待，只一段；失败等待者/UI恢复流程各两段。
            check("build-apk-coro-demo-line-map-c15",
                  re.search(r"循环演示\$StateMachine 0 -> "
                            r"\S+src/main\.t:143", lm) is not None
                  and re.search(r"循环演示\$StateMachine 1 -> "
                                r"\S+src/main\.t:145", lm) is not None
                  and re.search(r"循环演示\$Frame\.__live_计数__0 8 -> "
                                r"\S+src/main\.t:143", lm) is not None
                  and re.search(r"循环演示\$Frame\.__live_许可__1 9 -> "
                                r"\S+src/main\.t:145", lm) is not None
                  and re.search(r"循环演示\$Frame\.__live___loop#2_var 10 -> "
                                r"\S+src/main\.t:144", lm) is not None
                  and re.search(r"循环演示\$Frame\.__await_task_0 13 -> "
                                r"\S+src/main\.t:145", lm) is not None
                  and re.search(r"长任务流程\$StateMachine 0 -> "
                                r"\S+src/main\.t:172", lm) is not None
                  and re.search(r"长任务流程\$StateMachine 1 -> "
                                r"\S+src/main\.t:172", lm) is not None
                  and re.search(r"长任务等待者\$StateMachine 0 -> "
                                r"\S+src/main\.t:178", lm) is not None
                  and re.search(r"长任务等待者\$StateMachine 1 -> "
                                r"\S+src/main\.t:179", lm) is not None
                  and re.search(r"失败等待者\$StateMachine 0 -> "
                                r"\S+src/main\.t:223", lm) is not None
                  and re.search(r"失败等待者\$StateMachine 1 -> "
                                r"\S+src/main\.t:223", lm) is not None
                  and re.search(r"会失败的方法\$StateMachine 0 -> "
                                r"\S+src/main\.t:218", lm) is not None
                  and "会失败的方法$StateMachine 1" not in lm
                  and re.search(r"UI恢复流程\$StateMachine 0 -> "
                                r"\S+src/main\.t:259", lm) is not None
                  and re.search(r"UI恢复流程\$StateMachine 1 -> "
                                r"\S+src/main\.t:259", lm) is not None,
                  f"line-map={lm!r}")
            # diagnose --map：据映射文件把段号反查到源码行。方法限定名
            # 为 包.类.方法（示例.协程演示.协程演示.申请权限流程）。
            rc, out, err = run(["diagnose", "--map", lm_path,
                                "--method",
                                "示例.协程演示.协程演示.申请权限流程",
                                "--segment", "1"])
            check("diagnose-map-segment",
                  rc == 0 and "src/main.t:90" in out,
                  f"rc={rc} out={out!r} err={err!r}")
            rc, out, err = run(["diagnose", "--map", lm_path,
                                "--method",
                                "示例.协程演示.协程演示.朗读流程",
                                "--segment", "0"])
            check("diagnose-map-segment-0",
                  rc == 0 and "src/main.t:116" in out,
                  f"rc={rc} out={out!r} err={err!r}")
            rc, out, err = run(["diagnose", "--map", lm_path,
                                "--method",
                                "示例.协程演示.协程演示.循环演示",
                                "--segment", "1"])
            check("diagnose-map-segment-c15-loop",
                  rc == 0 and "src/main.t:145" in out,
                  f"rc={rc} out={out!r} err={err!r}")
            rc, out, err = run(["diagnose", "--map", lm_path,
                                "--method",
                                "示例.协程演示.协程演示.申请权限流程",
                                "--segment", "99"])
            check("diagnose-map-segment-missing",
                  rc == 1 and "CLI-001" in err,
                  f"rc={rc} out={out!r} err={err!r}")
            rc, out, err = run(["diagnose", "--map",
                                os.path.join(coro_proj, ".tie",
                                             "no-such-map.txt"),
                                "--method",
                                "示例.协程演示.协程演示.申请权限流程",
                                "--segment", "0"])
            check("diagnose-map-file-missing",
                  rc == 1 and "CLI-001" in err,
                  f"rc={rc} out={out!r} err={err!r}")
            # --verbose 构建输出即查表（coro: 段首行）。
            rc, out, err = run(["build-apk", "--verbose", "--android-jar",
                                real_jar], cwd=coro_proj)
            check("build-apk-coro-demo-line-map-verbose",
                  rc == 0 and "dex: line map " in out
                  and "coro: 示例.协程演示.协程演示.申请权限流程"
                      "$StateMachine 1 -> " in out
                  and "src/main.t:90" in out,
                  f"rc={rc} out={out!r} err={err!r}")
    else:
        skip("build-apk-coro-demo", "no android.jar on this machine")
    rc, out, err = run(["diagnose", os.path.join(work, "nope.t")])
    check("diagnose-missing-file",
          rc == 2 and "CLI-001" in err, f"rc={rc} err={err!r}")
    empty_dir = os.path.join(work, "empty")
    os.makedirs(empty_dir, exist_ok=True)
    rc, out, err = run(["diagnose", empty_dir])
    check("diagnose-empty-dir",
          rc == 2 and "CLI-001" in err, f"rc={rc} err={err!r}")

    # ---- complete 桩 ----
    rc, out, err = run(["complete"])
    check("complete-stub-exit-2",
          rc == 2 and "第 4 阶段交付" in out, f"rc={rc} out={out!r}")

    # ---- verify-apk（夹具现场生成）----
    fx = os.path.join(work, "fx")
    if not has("openssl"):
        skip("verify-apk 全部（15 例）", "无 openssl，无法生成签名夹具")
    else:
        p = subprocess.run(
            [sys.executable, os.path.join(HERE, "make_fixtures.py"), fx],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
            timeout=180)
        if p.returncode != 0:
            skip("verify-apk 全部（15 例）",
                 f"夹具生成失败：{p.stderr[-300:]}")
        else:
            # 内迁前后打印格式对照（W8，D-CLI-3）：非 verbose 输出逐字
            # 节等于旧 CLI 的黄金输出（见 stage2/w8-NOTES.md），只差
            # 五处有意的变更：(a) 新增第 9 行 DEX 载体类；(b)
            # no_signature 的 v1/v2/v3 由 FAIL 改为 skip（S2-N29），
            # 总体由 FAIL 改为 PASS；(c) D-INT-40 新增第 7 行
            # .so 名字 ASCII（V-S8）；(d) D-INT-58 新增第 8 行
            # .so 未定义符号（V-S10）；(e) D-INT-129 新增第 13 行
            # 启动器图标（V-S11）。
            def rows(status):
                # status: 13 个状态，顺序 zip/v1/v2/v3/.so 对齐/.so 动态
                # 依赖/.so 名字 ASCII/.so 未定义符号/Manifest/dex 与
                # hasCode/DEX 载体类/资源（V-S9；夹具均无 res/，故资源行
                # 恒为 skip）/启动器图标（V-S11；夹具均无 icon，故恒为
                # skip）。
                names = ["zip 结构", "v1 签名", "v2 签名", "v3 签名",
                         ".so 对齐", ".so 动态依赖", ".so 名字 ASCII",
                         ".so 未定义符号", "Manifest", "dex 与 hasCode",
                         "DEX 载体类", "资源", "启动器图标"]
                return "".join("[verify] %s：%s\n" % (n, s)
                               for n, s in zip(names, status))

            ok12 = ["ok"] * 12
            cases = [
                ("verify-good", "good.apk", 0,
                 rows(["ok"] * 10 + ["skip", "skip", "skip"]) + "verify-apk: PASS\n"),
                ("verify-tampered", "tampered.apk", 1,
                 rows(["FAIL"] * 4 + ["ok"] * 6 + ["skip", "skip", "skip"])
                 + "verify-apk: FAIL\n"),
                ("verify-no-signature", "no_signature.apk", 0,
                 rows(["ok", "skip", "skip", "skip", "ok", "ok", "ok",
                       "ok", "ok", "ok", "skip", "skip", "skip"])
                 + "verify-apk: PASS\n"),
                ("verify-with-dex", "with_dex.apk", 1,
                 rows(["ok"] * 9 + ["FAIL", "skip", "skip", "skip"])
                 + "verify-apk: FAIL\n"),
                ("verify-misaligned", "misaligned.apk", 1,
                 rows(["ok"] * 4 + ["FAIL", "ok", "ok", "ok", "ok", "ok",
                       "skip", "skip", "skip"])
                 + "verify-apk: FAIL\n"),
                ("verify-bad-libname", "bad_libname.apk", 1,
                 rows(["ok"] * 8 + ["FAIL", "ok", "skip", "skip", "skip"])
                 + "verify-apk: FAIL\n"),
                ("verify-with-dex-good", "with_dex_good.apk", 0,
                 rows(ok12[:-1] + ["skip", "skip"]) + "verify-apk: PASS\n"),
                ("verify-with-dex-no-carrier", "with_dex_no_carrier.apk",
                 1, rows(["ok"] * 10 + ["FAIL", "skip", "skip"])
                 + "verify-apk: FAIL\n"),
                ("verify-with-dex-bad-opcode", "with_dex_bad_opcode.apk",
                 1, rows(["ok"] * 9 + ["FAIL", "skip", "skip", "skip"])
                 + "verify-apk: FAIL\n"),
            ]
            for name, apk, want_rc, want_out in cases:
                rc, out, err = run(["verify-apk", os.path.join(fx, apk)])
                ok = rc == want_rc and out == want_out
                check(name, ok,
                      f"rc={rc}（期望 {want_rc}）out={out!r}")
            rc, out, err = run(["verify-apk", os.path.join(fx, "good.apk"),
                                "--verbose"])
            check("verify-good-verbose",
                  rc == 0
                  and "RSA 签名验证通过" in out
                  and "RSA 验签跳过" not in out
                  and re.search(
                      r"签名者证书指纹前 16 位：[0-9a-f]{16}", out)
                  is not None
                  and "package=com.example.greeting" in out
                  and "hasCode=false" in out,
                  f"rc={rc} out={out!r}")
            rc, out, err = run(["verify-apk",
                                os.path.join(fx, "tampered.apk"),
                                "--verbose"])
            check("verify-tampered-verbose",
                  rc == 1
                  and "条目 lib/arm64-v8a/libgreeting.so CRC 不一致" in out
                  and "的 SHA-256 摘要与 MANIFEST.MF 不一致" in out
                  and "content digest 与 v2 块内摘要不一致" in out
                  and "v3 摘要与内容重算摘要不一致" in out,
                  f"rc={rc} out={out!r}")
            rc, out, err = run(["verify-apk",
                                os.path.join(fx, "with_dex.apk"),
                                "--verbose"])
            check("verify-with-dex-verbose",
                  rc == 1
                  and "hasCode=false 但包内有 classes.dex" in out
                  and "hasCode=false，载体类未核对" in out,
                  f"rc={rc} out={out!r}")
            rc, out, err = run(["verify-apk",
                                os.path.join(fx, "with_dex_bad_opcode.apk"),
                                "--verbose"])
            check("verify-bad-opcode-verbose",
                  rc == 1
                  and "return opcode 与 proto 返回类型不一致" in out
                  and "DEX 结构自验失败，载体类未核对" in out,
                  f"rc={rc} out={out!r}")
            rc, out, err = run(["verify-apk",
                                os.path.join(fx, "not_a_zip.bin")])
            check("verify-not-a-zip",
                  rc == 2 and "verify-apk: FAIL" in out,
                  f"rc={rc} out={out!r}")
            rc, out, err = run(["verify-apk", os.path.join(fx, "nope.apk")])
            check("verify-missing-file",
                  rc == 2 and "CLI-001" in err, f"rc={rc} err={err!r}")

    print(f"TOTAL: {passed} passed, {failed} failed, {skipped} skipped")
    if failures:
        print("失败用例：" + "、".join(failures))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
