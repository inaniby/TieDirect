#!/usr/bin/env python3
"""Build + run the DEX backend unit tests (one click).

Compiles test_carrier_templates.cpp, test_dex_emit.cpp and
test_dex_verify.cpp against the backend-dex + common + ir sources and
runs each binary. Prints one summed "TOTAL: N passed, M failed,
K skipped" line for tests/run_all.py aggregation. Exit code 0 iff all
checks pass.
"""
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
SRC = REPO / "src"
BUILD = HERE / "build"

COMMON = ["diagnostics.cpp", "source_table.cpp", "crypto.cpp", "utf8.cpp"]
BACKEND_DEX = ["dex_backend.cpp", "dex_emit.cpp", "dex_verify.cpp",
               "dex_debug.cpp", "carrier_templates.cpp", "synth_classes.cpp",
               "ir_to_dalvik.cpp", "multidex.cpp", "dex_cache.cpp"]
BINDING = ["binding_table.cpp", "class_file.cpp", "descriptor.cpp",
           "r_table.cpp", "resource_pool.cpp", "zip_reader.cpp",
           "hash_util.cpp",
           "dt_parser.cpp", "dt_validator.cpp", "dependency.cpp"]
MANIFEST = ["axml.cpp"]
# axml.cpp 调用 EncodeUtf8String（清单串池 UTF-8），须链 arsc_writer。
PACKAGING = ["arsc_writer.cpp"]
IR = ["ir.cpp"]

TESTS = ["test_carrier_templates", "test_dex_emit", "test_dex_verify",
         "test_ir_to_dalvik", "test_multidex", "test_resources"]


def build_one(name: str) -> Path:
    binary = BUILD / name
    sources = [str(HERE / (name + ".cpp"))]
    sources += [str(SRC / "common" / f) for f in COMMON]
    sources += [str(SRC / "backend-dex" / f) for f in BACKEND_DEX]
    sources += [str(SRC / "binding" / f) for f in BINDING]
    sources += [str(SRC / "manifest" / f) for f in MANIFEST]
    sources += [str(SRC / "packaging" / f) for f in PACKAGING]
    sources += [str(SRC / "ir" / f) for f in IR]
    cmd = [
        "g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2",
        f"-I{SRC}", f"-I{HERE}", *sources, "-o", str(binary),
    ]
    print(" ".join(cmd))
    r = subprocess.run(cmd)
    if r.returncode != 0:
        print(f"dex tests: BUILD FAILED ({name})")
        sys.exit(1)
    return binary


def main() -> int:
    BUILD.mkdir(parents=True, exist_ok=True)
    total_pass = total_fail = 0
    rc = 0
    for name in TESTS:
        binary = build_one(name)
        r = subprocess.run([str(binary)], capture_output=True, text=True)
        # 只保留各二进制的明细行；其 TOTAL 行去掉，只留最后汇总的一行，
        # 否则 run_all.py 的 re.search 只取第一行 TOTAL，会少计。
        for line in r.stdout.splitlines():
            if not line.startswith("TOTAL:"):
                print(line)
        if r.stderr:
            print(r.stderr, end="", file=sys.stderr)
        m = re.search(r"TOTAL: (\d+) passed, (\d+) failed, (\d+) skipped",
                      r.stdout)
        if m:
            total_pass += int(m.group(1))
            total_fail += int(m.group(2))
        if r.returncode != 0:
            rc = 1
    print(f"TOTAL: {total_pass} passed, {total_fail} failed, 0 skipped")
    return rc


if __name__ == "__main__":
    sys.exit(main())
