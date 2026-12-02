#!/usr/bin/env python3
"""Build + run the binding route unit tests (one click).

Compiles test_binding.cpp together with the binding + common sources
(direct g++ invocation; the root CMake build is the D route's job),
runs it against the real AAR fixtures, and prints the pass count.
Exit code 0 iff all checks pass.
"""
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
SRC = REPO / "src"
BUILD = HERE / "build"
FIXTURES = Path(
    "/home/hatch/workspace/tiecode-compiler-public/stdlibs/"
    "安卓基本库/依赖库/androidx"
)

COMMON = ["diagnostics.cpp", "source_table.cpp", "crypto.cpp", "utf8.cpp"]
BINDING = [
    "hash_util.cpp",
    "zip_reader.cpp",
    "descriptor.cpp",
    "class_file.cpp",
    "binding_table.cpp",
    "r_table.cpp",
    "dt_parser.cpp",
    "dt_validator.cpp",
    "dependency.cpp",
    "android_jar.cpp",
]


def main() -> int:
    BUILD.mkdir(parents=True, exist_ok=True)
    binary = BUILD / "test_binding"
    sources = [str(HERE / "test_binding.cpp")]
    sources += [str(SRC / "common" / f) for f in COMMON]
    sources += [str(SRC / "binding" / f) for f in BINDING]
    cmd = [
        "g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2",
        f"-I{SRC}", *sources, "-o", str(binary),
    ]
    print(" ".join(cmd))
    r = subprocess.run(cmd)
    if r.returncode != 0:
        print("binding tests: BUILD FAILED")
        return 1
    r = subprocess.run([str(binary), str(FIXTURES)])
    return r.returncode


if __name__ == "__main__":
    sys.exit(main())
