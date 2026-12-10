#!/usr/bin/env python3
"""Generate the shipped system-library symbol list (L-6, S4-L-5 (a)).

Reads the NDK stub .so exports (libc.so / liblog.so / libandroid.so /
libdl.so) and writes src/runtime/system_symbols.txt, one line per
"<library>\\t<symbol>", sorted by (library, symbol).

Symbol predicate: DYNSYM entries with shndx != 0 and a non-empty name
(the dynamic export table — what bionic actually resolves at load).
SYMTAB is deliberately NOT read: it adds only local artifacts ($x/$d
mapping symbols, FILE symbols like stub.c) that can never be dynamic
imports, and the shipped list documents exported symbols. (V-S10's old
elf_defined_symbols read SYMTAB too, but only incidentally; no real
undefined import can name a local mapping symbol, so the sets are
equivalent for every lookup the linker and verify-apk perform.)
API coverage mirrors V-S10's old sysroot walk: for each library, the
union over every API-level stub (21..35) — API differences are another
check; here only existence is asserted.

Regeneration (NDK r27c, on upgrade re-run and commit the file):
  python3 tools/gen_system_symbols.py
The file's SHA-256 goes into src/runtime/PREBUILT.md and into the
kSystemSymbolsSha256 constant (linker.cpp); the loader rejects a
mismatched file with PKG-438.
"""
import argparse
import hashlib
import os
import struct
import sys
from pathlib import Path

LIBS = ["libc.so", "liblog.so", "libandroid.so", "libdl.so"]
API_MIN = 21
API_MAX = 35
EM_AARCH64 = 183
SHT_SYMTAB = 2
SHT_DYNSYM = 11

def find_ndk(explicit):
    if explicit:
        return Path(explicit)
    for var in ("ANDROID_NDK_HOME", "TIECC_NDK"):
        v = os.environ.get(var)
        if v:
            return Path(v)
    home = os.environ.get("HOME")
    if home:
        cand = Path(home) / "workspace/aster-tiecode-plugin/tools/ndk"
        if (cand / "toolchains/llvm/prebuilt/linux-x86_64/sysroot").is_dir():
            return cand
    return None


def defined_symbols(path):
    """Defined symbol names of one stub .so (elf_defined_symbols predicate).

    Returns None when the file is not an AArch64 ELF.
    """
    data = path.read_bytes()
    if len(data) < 64 or data[:4] != b"\x7fELF" or data[4] != 2:  # ELF64
        return None
    (e_type, e_machine, _ver, _entry, _phoff, e_shoff, _flags,
     _ehsize, _phentsize, _phnum, e_shentsize, e_shnum,
     _shstrndx) = struct.unpack_from("<HHIQQQIHHHHHH", data, 16)
    if e_machine != EM_AARCH64 or e_shoff == 0 or e_shentsize < 64:
        return None
    sections = []
    if e_shnum == 0:
        # Extended section numbering: sh_size of section 0 holds shnum.
        (sh_name, sh_type, _f, _a, _o, sh_size) = struct.unpack_from(
            "<IIQQQQ", data, e_shoff)
        e_shnum = sh_size
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        (sh_name, sh_type, _flags, _addr, sh_off, sh_size, sh_link,
         _info, _align, sh_entsize) = struct.unpack_from(
            "<IIQQQQIIQQ", data, off)
        sections.append((sh_type, sh_off, sh_size, sh_link, sh_entsize))
    out = set()
    for (sh_type, sh_off, sh_size, sh_link, sh_entsize) in sections:
        if sh_type != SHT_DYNSYM:
            continue
        if sh_entsize != 24 or sh_link >= len(sections):
            continue
        (_t, str_off, _str_size, _l, _e) = sections[sh_link]
        count = sh_size // 24
        for i in range(count):
            sym_off = sh_off + i * 24
            if sym_off + 24 > len(data):
                break
            (st_name, _info, _other, st_shndx, _val,
             _sz) = struct.unpack_from("<IBBHQQ", data, sym_off)
            if st_shndx == 0 or st_name == 0:
                continue
            end = data.find(b"\x00", str_off + st_name)
            if end < 0:
                continue
            name = data[str_off + st_name:end].decode("utf-8", "surrogateescape")
            if name:
                out.add(name)
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ndk", default=None,
                        help="NDK root (default: ANDROID_NDK_HOME / "
                             "TIECC_NDK / ~/workspace/.../tools/ndk)")
    parser.add_argument("--out", default=None,
                        help="output file (default: "
                             "src/runtime/system_symbols.txt)")
    parser.add_argument("--api-min", type=int, default=API_MIN)
    parser.add_argument("--api-max", type=int, default=API_MAX)
    args = parser.parse_args()

    repo = Path(__file__).resolve().parent.parent
    ndk = find_ndk(args.ndk)
    if ndk is None:
        print("gen_system_symbols: NDK not found "
              "(set --ndk, ANDROID_NDK_HOME or TIECC_NDK)", file=sys.stderr)
        return 1
    lib_dir = (ndk / "toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib"
               / "aarch64-linux-android")
    if not lib_dir.is_dir():
        print(f"gen_system_symbols: sysroot lib dir missing: {lib_dir}",
              file=sys.stderr)
        return 1

    out_path = Path(args.out) if args.out else (
        repo / "src/runtime/system_symbols.txt")
    per_lib = {}
    files_read = {}
    for lib in LIBS:
        syms = set()
        read = []
        # Top-level stub first (V-S10's walk accepts a file named <lib>),
        # then every API-level stub.
        candidates = [lib_dir / lib] + [
            lib_dir / str(api) / lib
            for api in range(args.api_min, args.api_max + 1)]
        for cand in candidates:
            if not cand.is_file():
                continue
            got = defined_symbols(cand)
            if got is None:
                print(f"gen_system_symbols: skip non-AArch64 ELF: {cand}",
                      file=sys.stderr)
                continue
            syms |= got
            read.append(str(cand.relative_to(ndk)))
        per_lib[lib] = syms
        files_read[lib] = read

    lines = []
    # Canonical order: sorted by (library, symbol), as the header
    # documents — NOT the LIBS scan order (libc first), so the file is
    # a plain sorted list.
    for lib in sorted(per_lib):
        for sym in sorted(per_lib[lib]):
            lines.append(f"{lib}\t{sym}\n")
    header = (
        "# TieDirect system library symbol list (L-6, S4-L-5 (a)).\n"
        f"# Generated from NDK r27c stubs ({ndk}), API "
        f"{args.api_min}-{args.api_max} union + top-level stubs.\n"
        "# Generator: python3 tools/gen_system_symbols.py\n"
        "# Format: \"<library>\\t<symbol>\", one per line, "
        "sorted by (library, symbol).\n"
        "# A symbol present in several libraries appears once per library.\n"
    )
    text = header + "".join(lines)
    out_path.write_text(text, encoding="utf-8")
    digest = hashlib.sha256(text.encode("utf-8")).hexdigest()

    # Overlaps: a symbol in more than one library (the loader's provider
    # map resolves these by the canonical order libc, liblog, libandroid,
    # libdl — first wins).
    from collections import defaultdict
    owners = defaultdict(list)
    for lib in LIBS:
        for sym in per_lib[lib]:
            owners[sym].append(lib)
    overlaps = {s: ls for s, ls in owners.items() if len(ls) > 1}
    for lib in LIBS:
        print(f"{lib}: {len(per_lib[lib])} symbols "
              f"({len(files_read[lib])} stub files)")
    print(f"total lines: {len(lines)}")
    print(f"overlapping symbols ({len(overlaps)}):")
    for sym in sorted(overlaps):
        print(f"  {sym}: {', '.join(overlaps[sym])}")
    print(f"wrote {out_path}")
    print(f"SHA-256: {digest}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
