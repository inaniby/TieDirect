#!/usr/bin/env python3
"""One-click build + run for the HIR tests (A2 route).

Compiles the sema + hir library sources plus test_hir.cpp with
-std=c++17 -Wall -Wextra -Werror, runs the binary, and prints the pass
count. Exit code is non-zero when any test fails.
Set TIEDIRECT_UPDATE_GOLDENS=1 to rewrite tests/hir/expected/*.txt.
"""
import os
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SRC = os.path.join(ROOT, "src")
HERE = os.path.dirname(__file__)
BUILD = os.path.join(HERE, "build")
TEST = os.path.join(HERE, "test_hir.cpp")

LIB_SRCS = [
    # Integration: sema/hir now link the real common + binding libraries.
    "common/diagnostics.cpp",
    "common/source_table.cpp",
    "common/utf8.cpp",
    "common/crypto.cpp",
    "binding/hash_util.cpp",
    "binding/zip_reader.cpp",
    "binding/descriptor.cpp",
    "binding/class_file.cpp",
    "binding/binding_table.cpp",
    "binding/r_table.cpp",
    "binding/resource_pool.cpp",
    "binding/dt_parser.cpp",
    "binding/dt_validator.cpp",
    "binding/dependency.cpp",
    "manifest/axml.cpp",
    # axml.cpp 调用 EncodeUtf8String（清单串池 UTF-8），须链 arsc_writer。
    "packaging/arsc_writer.cpp",
    "sema/types.cpp",
    "sema/symbol_table.cpp",
    "sema/conversions.cpp",
    "sema/generics.cpp",
    "sema/type_checker.cpp",
    "sema/code_b_resolve.cpp",
    "sema/manifest_collect.cpp",
    "sema/language_mode.cpp",
    "sema/sema.cpp",
    "hir/desugar.cpp",
    "hir/hir_builder.cpp",
    "hir/hir_printer.cpp",
]


def main() -> int:
    os.makedirs(BUILD, exist_ok=True)
    binary = os.path.join(BUILD, "test_hir")
    cmd = [
        "g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
        "-I" + SRC, "-I" + HERE,
        "-DTEST_EXPECTED_DIR=" + '"' + os.path.join(HERE, "expected") + '"',
        TEST,
    ] + [os.path.join(SRC, s) for s in LIB_SRCS] + ["-o", binary]
    print(" ".join(cmd))
    r = subprocess.run(cmd)
    if r.returncode != 0:
        print("hir tests: BUILD FAILED")
        return 1
    r = subprocess.run([binary])
    return r.returncode


if __name__ == "__main__":
    sys.exit(main())
