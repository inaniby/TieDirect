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
    "resource_pool.cpp",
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
    "elf_reader.cpp",
    "self_linker.cpp",
    "so_writer.cpp",
    "gc.cpp",
    "apk_verify.cpp",
    "packaging.cpp",
    "png_encode.cpp",
    "png_decode.cpp",  # D-INT-121 I-5: 自定义图标母版解码
    "icon_gen.cpp",
    "arsc_writer.cpp",
]
# S4-L-1: the round-trip test builds a backend-shaped .o with the
# backend's own ELF writer (self-contained: elf_writer.cpp + header).
BACKEND_AARCH64 = ["elf_writer.cpp"]
# V-S7 needs the DEX emitter + independent verifier (W8). The emitter
# reads carrier templates, which reference IrModule (build_carriers),
# so ir.cpp comes along; leb128 is header-only. 第 3 段 W4:
# synth_classes.cpp calls compile_ir_to_dalvik, so ir_to_dalvik.cpp
# comes along too.
DEX = ["dex_emit.cpp", "dex_verify.cpp", "dex_debug.cpp",
       "carrier_templates.cpp", "synth_classes.cpp", "ir_to_dalvik.cpp",
       "multidex.cpp", "dex_cache.cpp"]
IR = ["ir.cpp"]
# D-INT-40 §23c: deriveAsciiSoName lives in cli/options.cpp (it only
# needs the project-config helpers; capabilities.cpp is already in
# MANIFEST, and TIECC_GIT_HASH has a fallback define in options.cpp).
CLI = ["options.cpp"]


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


def have_zlib() -> bool:
    # Probe: zlib headers + -lz link. Without zlib the build still
    # works (stored-block DEFLATE fallback); compressed entries are
    # then skipped, not failed (W8).
    probe = BUILD / "zlib_probe.cpp"
    probe.write_text('#include <zlib.h>\n'
                     'int main() { return (int)inflateInit(0); }\n',
                     encoding="utf-8")
    r = subprocess.run(["g++", "-std=c++17", str(probe), "-lz", "-o",
                        str(BUILD / "zlib_probe")],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return r.returncode == 0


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
    sources += [str(SRC / "backend-aarch64" / f) for f in BACKEND_AARCH64]
    sources += [str(SRC / "backend-dex" / f) for f in DEX]
    sources += [str(SRC / "ir" / f) for f in IR]
    sources += [str(SRC / "cli" / f) for f in CLI]
    cmd = [
        "g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2",
        f"-I{SRC}", f"-I{BUILD}", *sources, "-o", str(binary),
    ]
    if have_zlib():
        # Mirror the tiecc build (packaging/CMakeLists.txt): zlib when
        # present, so DEFLATED entries are really checked.
        cmd += ["-DTIECC_HAVE_ZLIB", "-lz"]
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
