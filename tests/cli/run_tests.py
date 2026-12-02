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

import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile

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
            # 三处有意的变更：(a) 新增第 9 行 DEX 载体类；(b)
            # no_signature 的 v1/v2/v3 由 FAIL 改为 skip（S2-N29），
            # 总体由 FAIL 改为 PASS；(c) D-INT-40 新增第 7 行
            # .so 名字 ASCII（V-S8）。
            def rows(status):
                # status: 10 个状态，顺序 zip/v1/v2/v3/.so 对齐/.so 动态
                # 依赖/.so 名字 ASCII/Manifest/dex 与 hasCode/DEX 载体类。
                names = ["zip 结构", "v1 签名", "v2 签名", "v3 签名",
                         ".so 对齐", ".so 动态依赖", ".so 名字 ASCII",
                         "Manifest", "dex 与 hasCode", "DEX 载体类"]
                return "".join("[verify] %s：%s\n" % (n, s)
                               for n, s in zip(names, status))

            ok10 = ["ok"] * 10
            cases = [
                ("verify-good", "good.apk", 0,
                 rows(["ok"] * 9 + ["skip"]) + "verify-apk: PASS\n"),
                ("verify-tampered", "tampered.apk", 1,
                 rows(["FAIL"] * 4 + ["ok"] * 5 + ["skip"])
                 + "verify-apk: FAIL\n"),
                ("verify-no-signature", "no_signature.apk", 0,
                 rows(["ok", "skip", "skip", "skip", "ok", "ok", "ok",
                       "ok", "ok", "skip"]) + "verify-apk: PASS\n"),
                ("verify-with-dex", "with_dex.apk", 1,
                 rows(["ok"] * 8 + ["FAIL", "skip"])
                 + "verify-apk: FAIL\n"),
                ("verify-misaligned", "misaligned.apk", 1,
                 rows(["ok"] * 4 + ["FAIL", "ok", "ok", "ok", "ok",
                       "skip"])
                 + "verify-apk: FAIL\n"),
                ("verify-bad-libname", "bad_libname.apk", 1,
                 rows(["ok"] * 7 + ["FAIL", "ok", "skip"])
                 + "verify-apk: FAIL\n"),
                ("verify-with-dex-good", "with_dex_good.apk", 0,
                 rows(ok10) + "verify-apk: PASS\n"),
                ("verify-with-dex-no-carrier", "with_dex_no_carrier.apk",
                 1, rows(["ok"] * 9 + ["FAIL"]) + "verify-apk: FAIL\n"),
                ("verify-with-dex-bad-opcode", "with_dex_bad_opcode.apk",
                 1, rows(["ok"] * 8 + ["FAIL", "skip"])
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
