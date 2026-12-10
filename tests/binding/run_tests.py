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
# 资源语料：全部 43 个 AAR 在依赖库/ 整目录下（androidx 41 +
# material 1 + others 1），test_resources 用父目录作语料根。
CORPUS = FIXTURES.parent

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


def build_and_run(name, test_src, extra_binding, extra_manifest=None,
                  fixture_dir=None, extra_packaging=None):
    binary = BUILD / name
    sources = [str(HERE / test_src)]
    sources += [str(SRC / "common" / f) for f in COMMON]
    sources += [str(SRC / "binding" / f) for f in BINDING + extra_binding]
    if extra_manifest:
        sources += [str(SRC / "manifest" / f) for f in extra_manifest]
    if extra_packaging:
        sources += [str(SRC / "packaging" / f) for f in extra_packaging]
    cmd = [
        "g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2",
        f"-I{SRC}", *sources, "-o", str(binary),
    ]
    print(" ".join(cmd))
    r = subprocess.run(cmd)
    if r.returncode != 0:
        print(f"binding tests ({name}): BUILD FAILED")
        return 1
    r = subprocess.run([str(binary),
                        str(fixture_dir if fixture_dir else FIXTURES)])
    return r.returncode


def main() -> int:
    BUILD.mkdir(parents=True, exist_ok=True)
    rc = build_and_run("test_binding", "test_binding.cpp", [])
    if rc != 0:
        return rc
    rc = build_and_run("test_carrier_classes", "test_carrier_classes.cpp",
                       ["carrier_classes.cpp"])
    if rc != 0:
        return rc
    return build_and_run("test_resources", "test_resources.cpp",
                         ["resource_pool.cpp"], ["axml.cpp"], CORPUS,
                         ["arsc_writer.cpp"])


if __name__ == "__main__":
    sys.exit(main())
