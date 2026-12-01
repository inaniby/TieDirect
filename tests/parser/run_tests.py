#!/usr/bin/env python3
"""tests/parser 一键测试：编译 test_parser.cpp，跑断言，再对 inputs/*.t
做 AST 黄金文件比对（expected/*.ast.txt）。

用法：python3 run_tests.py
退出码：全部通过为 0，否则为 1。
"""
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent  # TieDirect/
SRC = ROOT / "src"
TEST_DIR = Path(__file__).resolve().parent
BUILD = TEST_DIR / "build"
CXX = "g++"
CXXFLAGS = ["-std=c++17", "-Wall", "-Wextra", "-Werror", f"-I{SRC}"]

SOURCES = [
    SRC / "common" / "diagnostics.cpp",
    SRC / "common" / "source_table.cpp",
    SRC / "common" / "utf8.cpp",
    SRC / "common" / "crypto.cpp",
    SRC / "lexer" / "keywords.cpp",
    SRC / "lexer" / "lexer.cpp",
    SRC / "parser" / "parser.cpp",
    SRC / "parser" / "ast_printer.cpp",
    SRC / "parser" / "code_b.cpp",
    TEST_DIR / "test_parser.cpp",
]


def run(cmd, **kw):
    result = subprocess.run(cmd, capture_output=True, text=True, **kw)
    return result


def main():
    BUILD.mkdir(exist_ok=True)
    binary = BUILD / "test_parser"
    print("== build ==")
    result = run([CXX, *CXXFLAGS, *[str(s) for s in SOURCES], "-o", str(binary)])
    if result.returncode != 0:
        print(result.stdout)
        print(result.stderr)
        print("BUILD FAILED")
        return 1
    print("build ok (0 warnings)")

    print("== assertions ==")
    result = run([str(binary)])
    print(result.stdout, end="")
    if result.returncode != 0:
        print(result.stderr, end="")
        print("ASSERTIONS FAILED")
        return 1

    print("== golden files ==")
    inputs = sorted((TEST_DIR / "inputs").glob("*.t"))
    expected_dir = TEST_DIR / "expected"
    golden_pass = 0
    golden_total = 0
    for input_path in inputs:
        golden_total += 1
        expected = expected_dir / (input_path.stem + ".ast.txt")
        out_path = BUILD / (input_path.stem + ".out")
        result = run([str(binary), "--dump-ast", str(input_path)])
        out_path.write_text(result.stdout)
        if not expected.exists():
            print(f"FAIL {input_path.name}: missing expected {expected.name}")
            continue
        diff = run(["diff", "-u", str(expected), str(out_path)])
        if diff.returncode != 0:
            print(f"FAIL {input_path.name}: golden mismatch")
            print(diff.stdout, end="")
            continue
        golden_pass += 1
        print(f"PASS {input_path.name}")
    print(f"golden: {golden_pass}/{golden_total}")
    if golden_pass != golden_total:
        return 1
    print("ALL PARSER TESTS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
