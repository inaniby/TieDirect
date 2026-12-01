#!/usr/bin/env python3
"""Build + run the packaging route unit tests (one click).

Generates capabilities_data.h from capabilities.def, compiles
test_packaging.cpp with the packaging + manifest + binding + common
sources, runs it (link tests need aarch64-linux-gnu-gcc), and prints
the pass count. Exit code 0 iff all checks pass.
"""
import shutil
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
]
MANIFEST = ["capabilities.cpp", "axml.cpp", "manifest_gen.cpp",
            "manifest_check.cpp"]
PACKAGING = [
    "hash_util.cpp",
    "bignum.cpp",
    "signer.cpp",
    "zip_writer.cpp",
    "linker.cpp",
    "apk_verify.cpp",
    "packaging.cpp",
]


def gen_capabilities_data() -> Path:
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
    if shutil.which("aarch64-linux-gnu-gcc") is None:
        print("packaging tests: aarch64-linux-gnu-gcc not found on PATH")
        return 1
    BUILD.mkdir(parents=True, exist_ok=True)
    gen_capabilities_data()
    binary = BUILD / "test_packaging"
    sources = [str(HERE / "test_packaging.cpp")]
    sources += [str(SRC / "common" / f) for f in COMMON]
    sources += [str(SRC / "binding" / f) for f in BINDING]
    sources += [str(SRC / "manifest" / f) for f in MANIFEST]
    sources += [str(SRC / "packaging" / f) for f in PACKAGING]
    cmd = [
        "g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2",
        f"-I{SRC}", f"-I{BUILD}", *sources, "-o", str(binary),
    ]
    print(" ".join(cmd))
    r = subprocess.run(cmd)
    if r.returncode != 0:
        print("packaging tests: BUILD FAILED")
        return 1
    r = subprocess.run([str(binary), str(HERE / "fixtures")],
                       cwd=str(REPO))
    return r.returncode


if __name__ == "__main__":
    sys.exit(main())
