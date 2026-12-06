#!/usr/bin/env python3
"""One-click build + run for the runtime tests (stage 2, W3+W4).

Compiles test_runtime.c + src/runtime/td_runtime.c with host gcc
-std=c17 -Wall -Wextra -Werror, runs the binary, and prints the pass
count. Exit code is non-zero when any test fails.
"""
import os
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SRC = os.path.join(ROOT, "src")
BUILD = os.path.join(os.path.dirname(__file__), "build")
TEST = os.path.join(os.path.dirname(__file__), "test_runtime.c")


def main() -> int:
    os.makedirs(BUILD, exist_ok=True)
    binary = os.path.join(BUILD, "test_runtime")
    cmd = [
        "gcc", "-std=c17", "-Wall", "-Wextra", "-Werror", "-pthread",
        "-I" + SRC,
        TEST,
        os.path.join(SRC, "runtime", "td_runtime.c"),
        "-o", binary,
    ]
    print(" ".join(cmd))
    r = subprocess.run(cmd)
    if r.returncode != 0:
        print("runtime tests: BUILD FAILED")
        return 1
    r = subprocess.run([binary])
    return r.returncode


if __name__ == "__main__":
    sys.exit(main())
