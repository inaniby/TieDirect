#!/usr/bin/env python3
# tests/permission/run_tests.py — 权限演示端到端（L3，设计 §8.2 test-perm-*，W10）。
#
# 用法：python3 tests/permission/run_tests.py [tiecc 可执行文件] [仓库根目录]
# tiecc 定位：argv[1] > $TIECC > <仓库>/build/src/cli/tiecc >
# /tmp/tiedirect-s2/src/cli/tiecc > PATH。构建须找到标准库与运行时 C
# 文件（与 tests/cli/run_tests.py 同款环境变量）。
# 断言（设计 §8.2，4 例）：
#   1. test-perm-build-apk：演示程序 build-apk 退出码 0，APK 存在且非空；
#   2. test-perm-verify-apk-11：verify-apk 11 项全 ok，总体 PASS；
#   3. test-perm-dex-present：APK 含 classes.dex（STORED + 数据 4 字节
#      对齐），verify-apk 的 dex 与 hasCode 项 ok；
#   4. test-perm-carrier-classes：自家 DEX 读者（解析 string 表）核对
#      两个载体类描述符在 DEX 里存在。
# 打印 "TOTAL: N passed, M failed, K skipped" 供 tests/run_all.py 聚合。

import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = sys.argv[2] if len(sys.argv) > 2 else os.path.dirname(
    os.path.dirname(HERE))
DEMO = os.path.join(REPO, "examples", "permission-demo")
CARRIERS = (
    "Lcom/example/permissiondemo/TieDirectActivity;",
    "Lcom/example/permissiondemo/TieDirectReceiver;",
)

passed = failed = 0


def check(name, ok, detail=""):
    global passed, failed
    if ok:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} —— {detail}")


def find_tiecc():
    if len(sys.argv) > 1 and sys.argv[1]:
        return sys.argv[1]
    if os.environ.get("TIECC"):
        return os.environ["TIECC"]
    for cand in (os.path.join(REPO, "build", "src", "cli", "tiecc"),
                 "/tmp/tiedirect-s2/src/cli/tiecc"):
        if os.path.isfile(cand) and os.access(cand, os.X_OK):
            return cand
    return shutil.which("tiecc") or "tiecc"


def run_env():
    env = dict(os.environ)
    env["TIECC_STDLIB"] = os.path.join(REPO, "stdlib")
    env["TIEDIRECT_RUNTIME_C"] = os.path.join(
        REPO, "src", "runtime", "td_runtime.c")
    return env


def dex_strings(dex):
    """读 DEX string 表，返回字符串集合（只解 MUTF-8 的 ASCII 子集；
    载体类描述符全是 ASCII，够用）。"""
    def u32(o):
        return struct.unpack_from("<I", dex, o)[0]

    def uleb(o):
        r = 0
        s = 0
        while True:
            b = dex[o]
            o += 1
            r |= (b & 0x7F) << s
            if not b & 0x80:
                return r, o
            s += 7

    n = u32(56)
    off = u32(60)
    out = set()
    for i in range(n):
        so = u32(off + 4 * i)
        ln, p = uleb(so)
        out.add(dex[p:p + ln].decode("utf-8", "replace"))
    return out


def main():
    tiecc = find_tiecc()
    if not os.path.isfile(tiecc) or not os.access(tiecc, os.X_OK):
        print(f"permission：tiecc 不存在或不可执行：{tiecc}")
        print("TOTAL: 0 passed, 1 failed, 0 skipped")
        return 1
    work = tempfile.mkdtemp(prefix="tiecc-perm-")
    out_dir = os.path.join(work, "out")
    env = run_env()

    p = subprocess.run(
        [tiecc, "build-apk", "--project", DEMO, "--out", out_dir],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        timeout=300, env=env, cwd=REPO)
    apk = os.path.join(out_dir, "权限演示.apk")
    print("--- build-apk stdout ---")
    print(p.stdout, end="")
    print("--- build-apk stderr ---")
    print(p.stderr, end="")
    check("test-perm-build-apk",
          p.returncode == 0 and os.path.isfile(apk)
          and os.path.getsize(apk) > 0,
          f"rc={p.returncode} err={p.stderr!r}")
    if not os.path.isfile(apk):
        print(f"TOTAL: {passed} passed, {failed} failed, 0 skipped")
        return 1 if failed else 0
    print(f"演示 APK：{os.path.getsize(apk)} 字节，SHA-256 "
          f"{hashlib.sha256(open(apk, 'rb').read()).hexdigest()}")

    p2 = subprocess.run(
        [tiecc, "verify-apk", "--verbose", apk],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        timeout=120, env=env, cwd=REPO)
    ok_rows = [ln for ln in p2.stdout.splitlines()
               if ln.startswith("[verify] ") and "：ok" in ln]
    check("test-perm-verify-apk-11",
          p2.returncode == 0 and "verify-apk: PASS" in p2.stdout
          and len(ok_rows) == 11,
          f"rc={p2.returncode} ok_rows={len(ok_rows)} out={p2.stdout!r}")

    z = zipfile.ZipFile(apk)
    names = z.namelist()
    # D-INT-40: the .so name is derived from the package's last
    # segment (ASCII), never from the Chinese project label; lib_name
    # in the manifest agrees with it.
    so_names = [n for n in names if n.startswith("lib/arm64-v8a/")
                and n.endswith(".so")]
    check("test-perm-so-name-ascii",
          so_names == ["lib/arm64-v8a/libpermissiondemo.so"]
          and "lib_name=permissiondemo" in p2.stdout
          and "lib/arm64-v8a/lib权限演示.so" not in names,
          f"so={so_names} names={names}")
    dex_info = z.getinfo("classes.dex") if "classes.dex" in names else None
    dex_off = None
    if dex_info is not None:
        dex_off = (dex_info.header_offset + 30
                   + len(dex_info.filename.encode())
                   + len(dex_info.extra))
    check("test-perm-dex-present",
          dex_info is not None and dex_info.compress_type == 0
          and dex_off is not None and dex_off % 4 == 0
          and "dex 与 hasCode：ok" in p2.stdout,
          f"names={names} dex_off={dex_off}")

    strs = dex_strings(z.read("classes.dex"))
    missing = [c for c in CARRIERS if c not in strs]
    check("test-perm-carrier-classes", not missing,
          f"missing={missing}")

    print(f"TOTAL: {passed} passed, {failed} failed, 0 skipped")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
