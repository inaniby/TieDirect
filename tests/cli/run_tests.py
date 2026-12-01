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
          rc == 2 and "CLI-011" in err, f"rc={rc} err={err!r}")
    rc, out, err = run(["build-apk", "--release"], cwd=proj)
    check("build-apk-release-no-keystore",
          rc == 1 and "PKG-421" in err, f"rc={rc} err={err!r}")
    rc, out, err = run(["build-apk", "--page-size", "8192"], cwd=proj)
    check("build-apk-bad-page-size",
          rc == 2 and "CLI-001" in err, f"rc={rc} err={err!r}")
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
        skip("verify-apk 全部（7 例）", "无 openssl，无法生成签名夹具")
    else:
        p = subprocess.run(
            [sys.executable, os.path.join(HERE, "make_fixtures.py"), fx],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
            timeout=180)
        if p.returncode != 0:
            skip("verify-apk 全部（7 例）",
                 f"夹具生成失败：{p.stderr[-300:]}")
        else:
            cases = [
                ("verify-good", "good.apk", 0,
                 ["verify-apk: PASS", "[verify] Manifest：ok"]),
                ("verify-tampered", "tampered.apk", 1,
                 ["[verify] v1 签名：FAIL", "[verify] v2 签名：FAIL",
                  "[verify] v3 签名：FAIL", "[verify] zip 结构：FAIL"]),
                ("verify-no-signature", "no_signature.apk", 1,
                 ["[verify] v1 签名：FAIL", "[verify] v2 签名：FAIL",
                  "[verify] v3 签名：FAIL"]),
                ("verify-with-dex", "with_dex.apk", 1,
                 ["[verify] dex 与 hasCode：FAIL"]),
                ("verify-misaligned", "misaligned.apk", 1,
                 ["[verify] .so 对齐：FAIL"]),
                ("verify-bad-libname", "bad_libname.apk", 1,
                 ["[verify] Manifest：FAIL"]),
            ]
            for name, apk, want_rc, wants in cases:
                rc, out, err = run(["verify-apk", os.path.join(fx, apk)])
                ok = rc == want_rc and all(w in out for w in wants)
                check(name, ok,
                      f"rc={rc}（期望 {want_rc}）out={out!r}")
            rc, out, err = run(["verify-apk", os.path.join(fx, "good.apk"),
                                "--verbose"])
            check("verify-good-verbose",
                  rc == 0 and "package=com.example.greeting" in out
                  and "hasCode=false" in out,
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
