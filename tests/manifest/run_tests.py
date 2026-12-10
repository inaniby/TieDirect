#!/usr/bin/env python3
"""Build + run the manifest route unit tests (one click).

Generates capabilities_data.h from capabilities.def (the same step
the manifest CMakeLists does), compiles test_manifest.cpp with the
manifest + binding + common sources, runs it, and prints the pass
count. Exit code 0 iff all checks pass.

Regenerate the golden file with: python3 run_tests.py --regen-golden
"""
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
SRC = REPO / "src"
BUILD = HERE / "build"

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
    "resource_pool.cpp",  # D-INT-121: 清单测试的图标池
]
MANIFEST = ["capabilities.cpp", "axml.cpp", "manifest_gen.cpp",
            "manifest_check.cpp"]
# 清单串池 UTF-8：axml.cpp 调用 arsc_writer 的 EncodeUtf8String
#（共用编码），须链入 arsc_writer.cpp（其依赖 resource_pool 已在
# BINDING 中，diag_util 为纯头文件）。
PACKAGING_AXML = ["arsc_writer.cpp"]


def gen_capabilities_data() -> Path:
    """capabilities.def -> build/capabilities_data.h (C++ string literal)."""
    text = (SRC / "manifest" / "capabilities.def").read_text(encoding="utf-8")
    lines = ["static const char kCapabilitiesDefText[] ="]
    for line in text.splitlines():
        escaped = line.replace("\\", "\\\\").replace('"', '\\"')
        lines.append(f'"{escaped}\\n"')
    lines[-1] += ";"
    out = BUILD / "capabilities_data.h"
    out.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return out


def main() -> int:
    BUILD.mkdir(parents=True, exist_ok=True)
    gen_capabilities_data()
    binary = BUILD / "test_manifest"
    sources = [str(HERE / "test_manifest.cpp")]
    sources += [str(SRC / "common" / f) for f in COMMON]
    sources += [str(SRC / "binding" / f) for f in BINDING]
    sources += [str(SRC / "manifest" / f) for f in MANIFEST]
    sources += [str(SRC / "packaging" / f) for f in PACKAGING_AXML]
    cmd = [
        "g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2",
        f"-I{SRC}", f"-I{BUILD}", *sources, "-o", str(binary),
    ]
    print(" ".join(cmd))
    r = subprocess.run(cmd)
    if r.returncode != 0:
        print("manifest tests: BUILD FAILED")
        return 1
    args = [str(binary)]
    if "--regen-golden" in sys.argv:
        args.append("--regen-golden")
    r = subprocess.run(args)
    return r.returncode


if __name__ == "__main__":
    sys.exit(main())
