#!/usr/bin/env python3
"""One-click build + run for the sema tests (A2 route).

Compiles the sema library sources plus test_sema.cpp with
-std=c++17 -Wall -Wextra -Werror, runs the binary, and prints the pass
count. Exit code is non-zero when any test fails.
"""
import os
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SRC = os.path.join(ROOT, "src")
BUILD = os.path.join(os.path.dirname(__file__), "build")
TEST = os.path.join(os.path.dirname(__file__), "test_sema.cpp")

SEMA_SRCS = [
    # Integration: sema now links the real common + binding libraries
    # (Diagnostics/SourceTable live in common; Sema queries BindingTable).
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
    "manifest/axml.cpp",
    # axml.cpp 调用 EncodeUtf8String（清单串池 UTF-8），须链 arsc_writer。
    "packaging/arsc_writer.cpp",
    "binding/dt_parser.cpp",
    "binding/dt_validator.cpp",
    "binding/dependency.cpp",
    "sema/types.cpp",
    "sema/symbol_table.cpp",
    "sema/conversions.cpp",
    "sema/generics.cpp",
    "sema/type_checker.cpp",
    "sema/code_b_resolve.cpp",
    "sema/manifest_collect.cpp",
    "sema/language_mode.cpp",
    "sema/sema.cpp",
]


def main() -> int:
    os.makedirs(BUILD, exist_ok=True)
    binary = os.path.join(BUILD, "test_sema")
    cmd = [
        "g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
        "-I" + SRC,
        TEST,
    ] + [os.path.join(SRC, s) for s in SEMA_SRCS] + ["-o", binary]
    print(" ".join(cmd))
    r = subprocess.run(cmd)
    if r.returncode != 0:
        print("sema tests: BUILD FAILED")
        return 1
    r = subprocess.run([binary])
    return r.returncode


if __name__ == "__main__":
    sys.exit(main())
