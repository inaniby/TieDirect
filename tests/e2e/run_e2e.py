#!/usr/bin/env python3
# tests/e2e/run_e2e.py — 端到端：问候程序 build-apk 全链路（L3）。
#
# 用法：python3 tests/e2e/run_e2e.py <tiecc 可执行文件> [仓库根目录]
# 断言（设计 §8.2 e2e 4 例之一）：
#   1. tiecc build-apk --project examples/greeting 退出码 0；
#   2. APK 存在；
#   3. tiecc verify-apk 通过；
#   4. APK 含 lib/arm64-v8a/*.so 与 AndroidManifest.xml；
#   5. APK 不含 .dex（第 1 阶段 hasCode=false，无 DEX 后端产物）。
# 通过时打印 APK 字节数与 SHA-256。
#
# BLOCKED 形态：管线尚未齐全时 build-apk 报 CLI-090，脚本不判 FAIL，
# 而是打印结构化的 BLOCKED 报告（缺失段取自 CLI-090 诊断），退出码 2，
# 与真实断言失败（退出码 1）区分。管线落盘后同一脚本直接跑通。

import hashlib
import os
import re
import subprocess
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = sys.argv[2] if len(sys.argv) > 2 else os.path.dirname(
    os.path.dirname(HERE))
TIECC = sys.argv[1] if len(sys.argv) > 1 else "tiecc"
GREETING = os.path.join(REPO, "examples", "greeting")


def fail(msg):
    print(f"E2E FAIL：{msg}")
    return 1


def main():
    work = tempfile.mkdtemp(prefix="tiecc-e2e-")
    out_dir = os.path.join(work, "out")
    print(f"问候工程：{GREETING}")
    print(f"输出目录：{out_dir}")

    p = subprocess.run(
        [TIECC, "build-apk", "--project", GREETING, "--out", out_dir],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=300)
    print("--- build-apk stdout ---")
    print(p.stdout, end="")
    print("--- build-apk stderr ---")
    print(p.stderr, end="")
    if p.returncode != 0:
        m = re.search(r"缺：(.+)）$", p.stderr, re.M)
        if "CLI-090" in p.stderr:
            print("E2E BLOCKED：管线尚未齐全，build-apk 未能执行。")
            print(f"  缺失段：{m.group(1) if m else '（未能解析）'}")
            print("  待该段落盘后重跑本脚本，同一断言直接生效。")
            return 2
        return fail(f"build-apk 退出码 {p.returncode}（非 CLI-090）")

    apk = os.path.join(out_dir, "greeting.apk")
    if not os.path.isfile(apk):
        return fail(f"APK 不存在：{apk}")
    size = os.path.getsize(apk)
    sha = hashlib.sha256(open(apk, "rb").read()).hexdigest()
    print(f"APK：{apk}")
    print(f"APK 字节数：{size}")
    print(f"APK SHA-256：{sha}")

    p = subprocess.run([TIECC, "verify-apk", apk],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120)
    print("--- verify-apk ---")
    print(p.stdout, end="")
    if p.returncode != 0:
        return fail(f"verify-apk 退出码 {p.returncode}")

    try:
        z = zipfile.ZipFile(apk)
        names = z.namelist()
    except Exception as e:
        return fail(f"APK 不是合法 ZIP：{e}")
    so = [n for n in names if n.startswith("lib/arm64-v8a/") and
          n.endswith(".so")]
    if so != ["lib/arm64-v8a/libgreeting.so"]:
        return fail(f"问候 .so 名须为 libgreeting.so（D-INT-40：包名最后一段）：{so}")
    if "AndroidManifest.xml" not in names:
        return fail(f"APK 缺 AndroidManifest.xml：{names}")
    dex = [n for n in names if n.endswith(".dex")]
    if dex:
        return fail(f"第 1 阶段 APK 不应含 .dex：{dex}")
    print(f"APK 条目：{len(names)} 个，.so：{so}")
    print(f"E2E PASS：问候 APK 构建并自验通过（{size} 字节，SHA-256 {sha}）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
