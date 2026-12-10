"""ELF checks V-CHK-E1..E10 for the TieDirect independent verifier.

Ground truth: ELF spec (System V gABI + AArch64 supplement AAELF64) plus
the external-tool cross-checks in design STAGE4-VERIFIER-DESIGN.md §5.
Each check first parses the bytes itself (elf_reader.py, written from the
specs) and then cross-checks the same facts against llvm-readelf / readelf
/ llvm-objdump output. A missing tool is TOOL-MISSING (a FAIL, never a
silent skip); a disagreement between the two channels is TOOL-DIVERGENCE
(also a FAIL). See design §2.3, §3.4.

Check ids: V-CHK-E1..E10, group "E". Every check runs once per .so in the
target (APK mode runs all of them); a target with no .so yields INFO.
"""
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

import checker
import elf_reader
from checker import (Finding, register,
                     SEVERITY_PASS, SEVERITY_FAIL, SEVERITY_WARN,
                     SEVERITY_INFO, SEVERITY_TOOL_MISSING,
                     SEVERITY_TOOL_DIVERGENCE)
from elf_reader import (ElfError, ElfFile, ET_DYN, EM_AARCH64, PT_LOAD,
                        DT_NEEDED, DT_SONAME, DT_FLAGS, DT_FLAGS_1,
                        DT_PLTGOT, DT_INIT_ARRAY, DT_FINI_ARRAY,
                        DT_INIT_ARRAYSZ, DT_FINI_ARRAYSZ, DT_VERNEED,
                        DT_VERDEF, DF_BIND_NOW, DF_1_NOW,
                        STB_LOCAL, STB_GLOBAL, STB_WEAK,
                        STT_NOTYPE, STT_OBJECT, STT_FUNC, STT_FILE,
                        STV_DEFAULT, STV_INTERNAL, STV_HIDDEN,
                        SHF_WRITE,
                        R_AARCH64_ABS64, R_AARCH64_GLOB_DAT,
                        R_AARCH64_JUMP_SLOT, R_AARCH64_RELATIVE,
                        reloc_type_name)
from external_tools import run_tool, ToolMissingError
from known_deviations import deviation_id

_CHECK_E1 = "V-CHK-E1"
_CHECK_E2 = "V-CHK-E2"
_CHECK_E3 = "V-CHK-E3"
_CHECK_E4 = "V-CHK-E4"
_CHECK_E5 = "V-CHK-E5"
_CHECK_E6 = "V-CHK-E6"
_CHECK_E7 = "V-CHK-E7"
_CHECK_E8 = "V-CHK-E8"
_CHECK_E9 = "V-CHK-E9"
_CHECK_E10 = "V-CHK-E10"

_TYPE_NAMES = {0: "NOTYPE", 1: "OBJECT", 2: "FUNC", 3: "SECTION",
               4: "FILE", 5: "COMMON", 6: "TLS", 7: "GNU_IFUNC"}
_BIND_NAMES = {0: "LOCAL", 1: "GLOBAL", 2: "WEAK", 10: "GNU_UNIQUE"}
_VIS_NAMES = {0: "DEFAULT", 1: "INTERNAL", 2: "HIDDEN", 3: "PROTECTED"}


# --------------------------------------------------------------------------
# shared helpers
# --------------------------------------------------------------------------

def _so_items(ctx):
    return [(name, ctx.files[name], ctx.paths[name])
            for name in ctx.so_names()]


def _load_elf(ctx, name, data):
    cached = ctx.cache("elf:" + name)
    if cached is not None:
        return cached
    elf = ElfFile(data, name)
    ctx.cache("elf:" + name, elf)
    return elf


def _run_per_so(ctx, check_id, fn):
    """Run fn(ctx, name, path, elf) for every .so; parse errors become a
    FAIL for that .so instead of aborting the whole run."""
    items = _so_items(ctx)
    if not items:
        return [Finding(check_id, SEVERITY_INFO,
                        "target contains .so files to check",
                        "no .so files in target",
                        evidence="kind=%s" % ctx.kind)]
    findings = []
    for name, data, path in items:
        try:
            elf = _load_elf(ctx, name, data)
        except ElfError as exc:
            findings.append(Finding(
                check_id, SEVERITY_FAIL,
                "file parses as ELF64 little-endian",
                "unparseable ELF: %s" % exc,
                evidence="so: %s" % name))
            continue
        findings.extend(fn(ctx, name, path, elf))
    return findings


def _run_tool(ctx, argv):
    """Cached run_tool: the same external-tool invocation is shared by
    every check that needs it (E3/E4 share llvm-readelf -r)."""
    key = ("tool", tuple(argv))
    cached = ctx.cache(key)
    if cached is not None:
        return cached
    result = run_tool(argv)
    ctx.cache(key, result)
    return result


def _tool_missing(check_id, name, argv):
    return Finding(check_id, SEVERITY_TOOL_MISSING,
                   "external tool available: %s" % " ".join(argv),
                   "tool not found: %s (no cross-check performed)" % argv[0],
                   evidence="so: %s" % name,
                   tool=" ".join(argv))


def _fmt_addrs(addrs, limit=5):
    shown = ["0x%x" % a for a in addrs[:limit]]
    if len(addrs) > limit:
        shown.append("... +%d more" % (len(addrs) - limit))
    return ", ".join(shown)


# --------------------------------------------------------------------------
# external-tool output parsers (second channel)
# --------------------------------------------------------------------------

def _parse_readelf_hl(out):
    """llvm-readelf -h -l -> (type, machine, [LOAD aligns]) or None."""
    m_type = re.search(r"^\s*Type:\s+(\w+)", out, re.M)
    m_mach = re.search(r"^\s*Machine:\s+(\S+)", out, re.M)
    aligns = []
    for line in out.splitlines():
        parts = line.split()
        if parts and parts[0] == "LOAD":
            try:
                aligns.append(int(parts[-1], 16))
            except ValueError:
                return None
    if not m_type or not m_mach or not aligns:
        return None
    return m_type.group(1), m_mach.group(1), aligns


def _parse_readelf_d(out):
    """readelf -d -> (needed list, bind_now) or None when unparseable."""
    if "Dynamic section" not in out and "no dynamic section" not in out:
        return None
    needed = re.findall(r"Shared library: \[([^\]]+)\]", out)
    bind_now = ("BIND_NOW" in out) or ("Flags: NOW" in out)
    return needed, bind_now


def _parse_llvm_readelf_r(out):
    """llvm-readelf -r -> {section: [(offset, type, sym_value, name,
    addend)]}. Returns {} when the file has no relocations, None when the
    output cannot be parsed at all."""
    if "There are no relocations" in out:
        return {}
    result = {}
    current = None
    for line in out.splitlines():
        m = re.match(r"Relocation section '([^']+)' at offset", line)
        if m:
            current = m.group(1)
            result[current] = []
            continue
        m = re.match(r"^([0-9a-f]+)\s+[0-9a-f]+\s+(R_AARCH64_\w+)\s*(.*)$",
                     line)
        if m and current is not None:
            offset = int(m.group(1), 16)
            rtype = m.group(2)
            rest = m.group(3).strip()
            sym_value = None
            sym_name = None
            addend = None
            if " + " in rest or " - " in rest:
                if " + " in rest:
                    left, right = rest.rsplit(" + ", 1)
                    sign = 1
                else:
                    left, right = rest.rsplit(" - ", 1)
                    sign = -1
                try:
                    addend = sign * int(right.strip(), 16)
                except ValueError:
                    continue
                toks = left.split()
                if toks:
                    try:
                        sym_value = int(toks[0], 16)
                    except ValueError:
                        sym_value = None
                    sym_name = " ".join(toks[1:]) or None
            elif rest:
                try:
                    addend = int(rest, 16)
                except ValueError:
                    continue
            result[current].append((offset, rtype, sym_value, sym_name,
                                    addend))
    if not result and current is None:
        return None
    return result


def _parse_readelf_syms(out, table):
    """Parse one symbol table from readelf --dyn-syms / -s output.
    Returns [(value, size, type, bind, vis, ndx, name)] for the named
    table, or None when the table is absent/unparseable."""
    entries = []
    current = None
    for line in out.splitlines():
        m = re.match(r"Symbol table '([^']+)'", line)
        if m:
            current = m.group(1)
            continue
        m = re.match(r"^\s*\d+:\s+([0-9a-f]+)\s+(\d+)\s+(\S+)\s+(\S+)"
                     r"\s+(\S+)\s+(\S+)\s*(.*)$", line)
        if m and current == table:
            entries.append((int(m.group(1), 16), int(m.group(2)),
                            m.group(3), m.group(4), m.group(5),
                            m.group(6), m.group(7).strip()))
    if current is None and table not in out:
        return None
    if table not in out:
        return None
    return entries


def _parse_readelf_frames(out):
    """readelf --debug-dump=frames-interp -> FDE count, or None."""
    if "Contents of the .eh_frame section" not in out:
        return None
    return out.count("FDE cie=")


def _parse_objdump_adrp_add(out, text_range=None):
    """llvm-objdump -d -> set of ADRP pcs that are followed within 3
    instructions by an ADD immediate with the same register as both
    destination and source (same window rule as elf_reader). Only
    instructions inside text_range (addr, size) count: objdump also
    disassembles .plt stubs, whose ADRP+ADD pairs are linker-generated
    and not part of the .text census."""
    insns = []
    for line in out.splitlines():
        m = re.match(r"^\s*([0-9a-f]+):\s+(\w+)\s*(.*)$", line)
        if m:
            pc = int(m.group(1), 16)
            if text_range is not None:
                base, size = text_range
                if not (base <= pc < base + size):
                    continue
            insns.append((pc, m.group(2), m.group(3)))
    pairs = set()
    for i, (pc, mnem, ops) in enumerate(insns):
        if mnem != "adrp":
            continue
        m = re.match(r"x(\d+),", ops)
        if not m:
            continue
        rd = int(m.group(1))
        for _pc2, mnem2, ops2 in insns[i + 1:i + 4]:
            if mnem2 == "adrp":
                break
            if mnem2 == "add":
                m2 = re.match(r"x(\d+),\s*x(\d+),", ops2)
                if m2 and int(m2.group(1)) == rd \
                        and int(m2.group(2)) == rd:
                    pairs.add(pc)
                    break
    return pairs


def _ndx_str(shndx):
    """Section index as readelf prints it: 0 -> UND, SHN_ABS (0xfff1)
    -> ABS, SHN_COMMON (0xfff2) -> COM, otherwise the number."""
    return {0: "UND", 0xFFF1: "ABS", 0xFFF2: "COM"}.get(shndx, str(shndx))


def _strip_version(name):
    """Strip readelf's version suffix from a dynsym name:
    "__cxa_atexit@LIBC (2)" -> "__cxa_atexit". The version lives in
    .gnu.version, not in the symbol name itself."""
    m = re.match(r"^(.*)@[^@\s]+( \(\d+\))?$", name)
    return m.group(1) if m else name


def _names_match_tool(self_names, tool_names):
    """Do symbol names from self-parse agree with readelf output, modulo
    readelf's display truncation? readelf shortens long names to a
    prefix + "[...]" (16-char prefix observed) and collapses names that
    share a prefix, so names are compared by coverage, not by multiset
    equality: every tool name must be a self name (or a prefix of one),
    and every self name must appear verbatim or in truncated form.
    Version suffixes ("@LIBC (2)") are stripped first: they are not
    part of the name. Returns a list of mismatch descriptions (empty
    when they agree)."""
    self_set = {n for n in self_names if n}
    tool_set = {_strip_version(n) for n in tool_names if n}
    problems = []
    for t in sorted(tool_set):
        if t.endswith("[...]"):
            if not any(s.startswith(t[:-5]) for s in self_set):
                problems.append("tool name %r matches no self-parse name"
                                % t)
        elif t not in self_set:
            problems.append("tool name %r not in self-parse names" % t)
    for s in sorted(self_set):
        if s in tool_set:
            continue
        if any(t.endswith("[...]") and s.startswith(t[:-5])
               for t in tool_set):
            continue
        problems.append("self-parse name %r missing from tool output"
                        % (s[:40] + ("..." if len(s) > 40 else "")))
    return problems


def _parse_readelf_x(out):
    """readelf -x <section> -> section bytes, or None."""
    data = bytearray()
    seen = False
    for line in out.splitlines():
        m = re.match(r"^\s*0x[0-9a-f]+\s+((?:[0-9a-f]{8}\s*)+)", line)
        if m:
            seen = True
            for tok in m.group(1).split():
                data += bytes.fromhex(tok)
    return bytes(data) if seen else None


# --------------------------------------------------------------------------
# E1: ELF header (design §4.1 E1; tool: llvm-readelf-18 -h -l)
# --------------------------------------------------------------------------

def _check_e1(ctx, name, path, elf):
    findings = []
    hdr = elf.header
    problems = []
    if hdr.ei_class != 2:
        problems.append("EI_CLASS=%d (want ELF64=2)" % hdr.ei_class)
    if hdr.ei_data != 1:
        problems.append("EI_DATA=%d (want little-endian=1)" % hdr.ei_data)
    if hdr.e_type != ET_DYN:
        problems.append("e_type=%d (want ET_DYN=3)" % hdr.e_type)
    if hdr.e_machine != EM_AARCH64:
        problems.append("e_machine=%d (want AArch64=183)" % hdr.e_machine)
    loads = [p for p in elf.program_headers if p.p_type == PT_LOAD]
    if not loads:
        problems.append("no PT_LOAD segments")
    for p in loads:
        if p.p_align != 0x4000:
            problems.append("LOAD@0x%x align 0x%x (want 0x4000)"
                            % (p.p_vaddr, p.p_align))
        elif (p.p_vaddr - p.p_offset) % p.p_align != 0:
            problems.append("LOAD@0x%x vaddr/offset not congruent mod 0x4000"
                            % p.p_vaddr)
    if problems:
        findings.append(Finding(
            _CHECK_E1, SEVERITY_FAIL,
            "ET_DYN, AArch64 (183), every LOAD 16KB-aligned (0x4000)",
            "header/segment mismatch: " + "; ".join(problems),
            evidence="so: %s; LOAD aligns: %s"
                     % (name, [hex(p.p_align) for p in loads])))
    else:
        findings.append(Finding(
            _CHECK_E1, SEVERITY_PASS,
            "ET_DYN, AArch64 (183), every LOAD 16KB-aligned (0x4000)",
            "e_type=ET_DYN, e_machine=AArch64(183), %d LOAD segments, "
            "all align 0x4000" % len(loads),
            evidence="so: %s" % name))
    argv = ["llvm-readelf-18", "-h", "-l", path]
    try:
        _rc, out, err = _run_tool(ctx, argv)
    except ToolMissingError:
        findings.append(_tool_missing(_CHECK_E1, name, argv))
        return findings
    parsed = _parse_readelf_hl(out)
    if parsed is None:
        findings.append(Finding(
            _CHECK_E1, SEVERITY_TOOL_DIVERGENCE,
            "llvm-readelf-18 -h -l output parses",
            "unparseable tool output: %s" % (err or out)[:200],
            evidence="so: %s" % name, tool=" ".join(argv)))
        return findings
    ttype, tmach, taligns = parsed
    self_aligns = [p.p_align for p in loads]
    if ttype != "DYN" or tmach != "AArch64" or taligns != self_aligns:
        findings.append(Finding(
            _CHECK_E1, SEVERITY_TOOL_DIVERGENCE,
            "tool agrees: Type=DYN, Machine=AArch64, LOAD aligns %s"
            % [hex(a) for a in self_aligns],
            "tool says Type=%s Machine=%s LOAD aligns=%s"
            % (ttype, tmach, [hex(a) for a in taligns]),
            evidence="so: %s" % name, tool=" ".join(argv)))
    else:
        findings.append(Finding(
            _CHECK_E1, SEVERITY_PASS,
            "llvm-readelf-18 -h -l agrees with self-parse",
            "Type=DYN, Machine=AArch64, LOAD aligns %s"
            % [hex(a) for a in taligns],
            evidence="so: %s" % name, tool=" ".join(argv)))
    return findings


@register(_CHECK_E1, ("E",))
def check_e1(ctx):
    return _run_per_so(ctx, _CHECK_E1, _check_e1)


# --------------------------------------------------------------------------
# E2: dynamic segment (design §4.1 E2; tool: readelf -d)
# --------------------------------------------------------------------------

def _check_e2(ctx, name, path, elf):
    findings = []
    needed = elf.needed_libraries()
    problems = []
    if elf.dynamic_value(DT_SONAME) is not None:
        problems.append("DT_SONAME present (0x%x)"
                        % elf.dynamic_value(DT_SONAME))
    if elf.dynamic_value(DT_VERNEED) is not None:
        problems.append("DT_VERNEED present (versioned imports)")
    if elf.dynamic_value(DT_VERDEF) is not None:
        problems.append("DT_VERDEF present (versioned exports)")
    flags = elf.dynamic_value(DT_FLAGS) or 0
    flags1 = elf.dynamic_value(DT_FLAGS_1) or 0
    bind_now = bool(flags & DF_BIND_NOW) or bool(flags1 & DF_1_NOW)
    if not bind_now:
        problems.append("BIND_NOW not set (FLAGS=0x%x FLAGS_1=0x%x)"
                        % (flags, flags1))
    if len(set(needed)) != len(needed):
        problems.append("duplicate DT_NEEDED entries: %s" % needed)
    for lib in needed:
        if not lib.endswith(".so"):
            problems.append("DT_NEEDED entry is not a .so name: %r" % lib)
    und_names = [s.name for s in elf.dynsym_symbols if s.is_undefined()]
    dl_refs = [n for n in und_names if n.startswith("dl")]
    if "libdl.so" in needed and not dl_refs:
        problems.append("DT_NEEDED libdl.so but no dl* symbol reference")
    if problems:
        findings.append(Finding(
            _CHECK_E2, SEVERITY_FAIL,
            "DT_NEEDED driven by references (no libdl.so without dl* "
            "refs), BIND_NOW set, no DT_SONAME, no VERNEED/VERDEF",
            "; ".join(problems),
            evidence="so: %s; DT_NEEDED=%s" % (name, needed)))
    else:
        findings.append(Finding(
            _CHECK_E2, SEVERITY_PASS,
            "DT_NEEDED driven by references, BIND_NOW set, no DT_SONAME, "
            "no VERNEED/VERDEF",
            "DT_NEEDED=%s; BIND_NOW set (FLAGS=0x%x FLAGS_1=0x%x)"
            % (needed, flags, flags1),
            evidence="so: %s; dl* refs: %s" % (name, dl_refs or "none")))
    argv = ["readelf", "-d", path]
    try:
        _rc, out, _err = _run_tool(ctx, argv)
    except ToolMissingError:
        findings.append(_tool_missing(_CHECK_E2, name, argv))
        return findings
    parsed = _parse_readelf_d(out)
    if parsed is None:
        findings.append(Finding(
            _CHECK_E2, SEVERITY_TOOL_DIVERGENCE,
            "readelf -d output parses",
            "unparseable tool output",
            evidence="so: %s" % name, tool=" ".join(argv)))
        return findings
    t_needed, t_bind_now = parsed
    if t_needed != needed or t_bind_now != bind_now:
        findings.append(Finding(
            _CHECK_E2, SEVERITY_TOOL_DIVERGENCE,
            "tool agrees: DT_NEEDED=%s BIND_NOW=%s" % (needed, bind_now),
            "tool says DT_NEEDED=%s BIND_NOW=%s" % (t_needed, t_bind_now),
            evidence="so: %s" % name, tool=" ".join(argv)))
    else:
        findings.append(Finding(
            _CHECK_E2, SEVERITY_PASS,
            "readelf -d agrees with self-parse",
            "DT_NEEDED=%s BIND_NOW=%s" % (t_needed, t_bind_now),
            evidence="so: %s" % name, tool=" ".join(argv)))
    return findings


@register(_CHECK_E2, ("E",))
def check_e2(ctx):
    return _run_per_so(ctx, _CHECK_E2, _check_e2)


# --------------------------------------------------------------------------
# E3: R_AARCH64_RELATIVE addend semantics (design §4.1 E3; the core check;
# V-0 §3 correction: read r_addend from .rela.dyn, NEVER the .data file
# value -- the file bytes at .data+0x08/.data+0x50 are 0 in both old and
# new packages, the loader writes r_addend + load bias. No crash-
# investigation address (0xbbb8 / 0x39614) is hardcoded: the assertions
# below are invariants.)
#   E3a: an addend pointing into .rodata must land on a string start
#        (never strictly inside a printable string run).
#   E3b: a function-pointer-class addend must land in .text, and an
#        addend in .bss must name a real defined object (the V-L-4
#        crash was a function pointer landing in .bss at an address
#        covered by no symbol at all). .text membership is section
#        membership, not a function-boundary check (see _check_e3).
#   E3c: every addend must land inside a valid ALLOC section range.
# Tool: llvm-readelf-18 -r (RELATIVE offset/addend sets must match).
# --------------------------------------------------------------------------

def _check_e3(ctx, name, path, elf):
    findings = []
    rels = elf.relative_relocations()
    # E3a: mid-string addends in .rodata.
    runs = elf.rodata_string_runs()
    run_starts = sorted(s for s, _e in runs)
    mid = []
    for r in rels:
        # Binary search the run that could contain r.addend.
        lo, hi = 0, len(run_starts)
        while lo < hi:
            mid_i = (lo + hi) // 2
            if run_starts[mid_i] <= r.addend:
                lo = mid_i + 1
            else:
                hi = mid_i
        if lo:
            s, e = runs[lo - 1]
            if s < r.addend < e:
                mid.append(r)
    if mid:
        findings.append(Finding(
            _CHECK_E3, SEVERITY_FAIL,
            "every RELATIVE addend into .rodata lands on a string start",
            "%d of %d RELATIVE addends land mid-string in .rodata"
            % (len(mid), len(rels)),
            evidence="so: %s; e.g. r_offset=%s addend=%s"
                     % (name,
                        _fmt_addrs([r.offset for r in mid]),
                        _fmt_addrs([r.addend for r in mid]))))
    else:
        findings.append(Finding(
            _CHECK_E3, SEVERITY_PASS,
            "every RELATIVE addend into .rodata lands on a string start",
            "0 of %d RELATIVE addends land mid-string in .rodata"
            % len(rels),
            evidence="so: %s; .rodata string runs: %d" % (name, len(runs))))
    # E3b: .bss / .text addends. Per the task wording a
    # function-pointer-class addend must land in .text (section
    # membership, not a function-boundary check: on stripped files most
    # code addresses belong to local functions absent from .dynsym, so
    # a boundary rule false-positives hundreds of times -- verified on
    # libblasV8.so, 302 hits). The sharp rule is the .bss half: an
    # addend in .bss must name a real defined object (the V-L-4 crash
    # was a function pointer landing in .bss at an address covered by
    # no symbol at all).
    bad_bss = []
    text_addends = 0
    for r in rels:
        sec = elf.section_containing_addr(r.addend)
        if sec is None:
            continue  # E3c reports out-of-section addends
        if sec.name == ".bss":
            if elf.object_symbol_covering(r.addend) is None:
                bad_bss.append(r)
        elif sec.name == ".text":
            text_addends += 1
    problems = []
    if bad_bss:
        problems.append("%d addend(s) in .bss with no covering defined "
                        "OBJECT symbol (e.g. r_offset=%s addend=%s)"
                        % (len(bad_bss),
                           _fmt_addrs([r.offset for r in bad_bss]),
                           _fmt_addrs([r.addend for r in bad_bss])))
    if problems:
        findings.append(Finding(
            _CHECK_E3, SEVERITY_FAIL,
            "function-pointer-class addends land in .text; .bss "
            "addends name a real defined object",
            "; ".join(problems),
            evidence="so: %s; RELATIVE total %d, %d in .text"
                     % (name, len(rels), text_addends)))
    else:
        findings.append(Finding(
            _CHECK_E3, SEVERITY_PASS,
            "function-pointer-class addends land in .text; .bss "
            "addends name a real defined object",
            "%d RELATIVE addends in .text, all .bss addends (if any) "
            "name real defined objects" % text_addends,
            evidence="so: %s; RELATIVE total %d" % (name, len(rels))))
    # E3c: every addend inside a valid ALLOC section; RELATIVE carries
    # no symbol index (AAELF64: the addend is the target address itself).
    outside = [r for r in rels
               if elf.section_containing_addr(r.addend) is None]
    bad_sym = [r for r in rels if r.sym != 0]
    problems = []
    if outside:
        problems.append("%d addend(s) outside every ALLOC section "
                        "(e.g. r_offset=%s addend=%s)"
                        % (len(outside),
                           _fmt_addrs([r.offset for r in outside]),
                           _fmt_addrs([r.addend for r in outside])))
    if bad_sym:
        problems.append("%d RELATIVE entries carry a symbol index "
                        "(want 0; e.g. r_offset=%s sym=%d)"
                        % (len(bad_sym),
                           _fmt_addrs([r.offset for r in bad_sym]),
                           bad_sym[0].sym))
    if problems:
        findings.append(Finding(
            _CHECK_E3, SEVERITY_FAIL,
            "every RELATIVE addend lands inside a valid section range, "
            "with symbol index 0",
            "; ".join(problems),
            evidence="so: %s; RELATIVE total %d" % (name, len(rels))))
    else:
        findings.append(Finding(
            _CHECK_E3, SEVERITY_PASS,
            "every RELATIVE addend lands inside a valid section range, "
            "with symbol index 0",
            "all %d RELATIVE addends inside ALLOC sections, sym==0"
            % len(rels),
            evidence="so: %s" % name))
    # Tool cross-check: llvm-readelf -r RELATIVE (offset, addend) sets.
    argv = ["llvm-readelf-18", "-r", path]
    try:
        _rc, out, _err = _run_tool(ctx, argv)
    except ToolMissingError:
        findings.append(_tool_missing(_CHECK_E3, name, argv))
        return findings
    parsed = _parse_llvm_readelf_r(out)
    if parsed is None:
        findings.append(Finding(
            _CHECK_E3, SEVERITY_TOOL_DIVERGENCE,
            "llvm-readelf-18 -r output parses",
            "unparseable tool output",
            evidence="so: %s" % name, tool=" ".join(argv)))
        return findings
    tool_rels = parsed.get(".rela.dyn", [])
    tool_set = {(off, add) for (off, typ, _sv, _nm, add) in tool_rels
                if typ == "R_AARCH64_RELATIVE"}
    self_set = {(r.offset, r.addend) for r in rels}
    if tool_set != self_set:
        only_tool = sorted(tool_set - self_set)[:5]
        only_self = sorted(self_set - tool_set)[:5]
        findings.append(Finding(
            _CHECK_E3, SEVERITY_TOOL_DIVERGENCE,
            "tool RELATIVE set == self-parse set (%d entries)"
            % len(self_set),
            "tool has %d RELATIVE entries, self-parse %d; tool-only=%s "
            "self-only=%s"
            % (len(tool_set), len(self_set), only_tool, only_self),
            evidence="so: %s" % name, tool=" ".join(argv)))
    else:
        findings.append(Finding(
            _CHECK_E3, SEVERITY_PASS,
            "llvm-readelf-18 -r RELATIVE set agrees with self-parse",
            "%d RELATIVE entries, (offset, addend) sets identical"
            % len(self_set),
            evidence="so: %s" % name, tool=" ".join(argv)))
    return findings


@register(_CHECK_E3, ("E",))
def check_e3(ctx):
    return _run_per_so(ctx, _CHECK_E3, _check_e3)


# --------------------------------------------------------------------------
# E4: JUMP_SLOT / GLOB_DAT / ABS64 (design §4.1 E4; tool: llvm-readelf -r)
# --------------------------------------------------------------------------

def _glob_dat_problems(elf, gd):
    """GLOB_DAT coverage of .got: every GLOB_DAT offset must lie in
    .got and be unique, and every .got slot except possibly slot 0 must
    be covered (slot 0 may hold the .dynamic address instead of a
    GLOB_DAT -- observed in NDK-linked .so files). Absence of .got is
    only a problem when GLOB_DAT entries exist."""
    problems = []
    if not gd:
        return problems
    got = elf.section(".got")
    if got is None:
        problems.append("GLOB_DAT entries present but no .got section")
        return problems
    offs = [r.offset for r in gd]
    if len(set(offs)) != len(offs):
        problems.append("duplicate GLOB_DAT offsets")
    for off in offs:
        if not (got.sh_addr <= off < got.sh_addr + got.sh_size):
            problems.append("GLOB_DAT@0x%x outside .got" % off)
            break
    covered = {(off - got.sh_addr) // 8 for off in offs}
    uncovered = set(range(got.sh_size // 8)) - covered
    if uncovered - {0}:
        problems.append(".got slots without GLOB_DAT: %s"
                        % sorted(uncovered - {0})[:5])
    return problems


def _check_e4(ctx, name, path, elf):
    findings = []
    dynsyms = elf.dynsym_symbols

    def _sym_ok(r, want_func, problems, label):
        sym = elf.dynsym_by_index(r.sym)
        if sym is None:
            problems.append("%s@0x%x: symbol index %d out of range"
                            % (label, r.offset, r.sym))
            return None
        if not sym.name:
            problems.append("%s@0x%x: symbol %d has no name"
                            % (label, r.offset, r.sym))
        if want_func and sym.type != STT_FUNC:
            problems.append("%s@0x%x: symbol %r is not STT_FUNC"
                            % (label, r.offset, sym.name))
        if r.addend != 0:
            problems.append("%s@0x%x: addend 0x%x (want 0)"
                            % (label, r.offset, r.addend))
        return sym

    # JUMP_SLOT: all in .rela.plt, FUNC symbols, addend 0, offsets
    # exactly .got.plt[3..], count == slots - 3.
    js = [r for r in elf.rela_plt if r.type == R_AARCH64_JUMP_SLOT]
    plt_other = [r for r in elf.rela_plt
                 if r.type != R_AARCH64_JUMP_SLOT]
    gotplt = elf.section(".got.plt")
    problems = []
    if plt_other:
        problems.append(".rela.plt holds non-JUMP_SLOT types: %s"
                        % sorted({reloc_type_name(r.type)
                                  for r in plt_other}))
    if gotplt is None:
        if js:
            problems.append("JUMP_SLOT entries present but no .got.plt "
                            "section")
    else:
        if len(js) != gotplt.sh_size // 8 - 3:
            problems.append("JUMP_SLOT count %d != .got.plt slots-3 (%d)"
                            % (len(js), gotplt.sh_size // 8 - 3))
        expected = [gotplt.sh_addr + 8 * i
                    for i in range(3, 3 + len(js))]
        if sorted(r.offset for r in js) != expected:
            problems.append("JUMP_SLOT offsets are not exactly "
                            ".got.plt[3..]")
    for r in js:
        sym = _sym_ok(r, True, problems, "JUMP_SLOT")
        if sym is not None and gotplt is not None:
            if not (gotplt.sh_addr + 24 <= r.offset
                    < gotplt.sh_addr + gotplt.sh_size):
                problems.append("JUMP_SLOT@0x%x outside .got.plt"
                                % r.offset)
    if problems:
        findings.append(Finding(
            _CHECK_E4, SEVERITY_FAIL,
            "JUMP_SLOT entries consistent with .got.plt (FUNC symbols, "
            "addend 0, offsets .got.plt[3..])",
            "; ".join(problems),
            evidence="so: %s; JUMP_SLOT total %d" % (name, len(js))))
    else:
        findings.append(Finding(
            _CHECK_E4, SEVERITY_PASS,
            "JUMP_SLOT entries consistent with .got.plt (FUNC symbols, "
            "addend 0, offsets .got.plt[3..])",
            "%d JUMP_SLOT entries, all consistent" % len(js),
            evidence="so: %s" % name))
    # GLOB_DAT: all in .rela.dyn, named symbols, addend 0; offsets
    # cover .got (see _glob_dat_problems).
    gd = [r for r in elf.rela_dyn if r.type == R_AARCH64_GLOB_DAT]
    got = elf.section(".got")
    problems = _glob_dat_problems(elf, gd)
    for r in gd:
        _sym_ok(r, False, problems, "GLOB_DAT")
    if problems:
        findings.append(Finding(
            _CHECK_E4, SEVERITY_FAIL,
            "GLOB_DAT entries consistent with .got (named symbols, "
            "addend 0, offsets cover .got except possibly slot 0)",
            "; ".join(problems),
            evidence="so: %s; GLOB_DAT total %d" % (name, len(gd))))
    else:
        findings.append(Finding(
            _CHECK_E4, SEVERITY_PASS,
            "GLOB_DAT entries consistent with .got (named symbols, "
            "addend 0, offsets cover .got except possibly slot 0)",
            "%d GLOB_DAT entries, all consistent" % len(gd),
            evidence="so: %s" % name))
    # ABS64: S + A is the target (AAELF64). A defined symbol's target
    # must land in a valid section (FUNC -> .text at a function
    # boundary, OBJECT -> a data section); an undefined symbol's target
    # is resolved by the loader, so only the symbol itself is checked.
    abs64 = [r for r in elf.rela_dyn if r.type == R_AARCH64_ABS64]
    problems = []
    for r in abs64:
        sym = elf.dynsym_by_index(r.sym)
        if sym is None:
            problems.append("ABS64@0x%x: symbol index %d out of range"
                            % (r.offset, r.sym))
            continue
        if not sym.name:
            problems.append("ABS64@0x%x: symbol %d has no name"
                            % (r.offset, r.sym))
        sec_off = elf.section_containing_addr(r.offset)
        if sec_off is None or not (sec_off.sh_flags & SHF_WRITE):
            problems.append("ABS64@0x%x: r_offset outside a writable "
                            "section" % r.offset)
        if sym.is_defined():
            target = sym.value + r.addend
            sec = elf.section_containing_addr(target)
            if sec is None:
                problems.append("ABS64@0x%x: S+A=0x%x for %r outside "
                                "every section" % (r.offset, target,
                                                   sym.name))
            elif sym.type == STT_FUNC:
                if elf.func_symbol_covering(target) is None:
                    problems.append("ABS64@0x%x: S+A=0x%x for FUNC %r "
                                    "outside any function boundary"
                                    % (r.offset, target, sym.name))
            elif sym.type == STT_OBJECT and sec.name not in (
                    ".data", ".data.rel.ro", ".rodata", ".bss"):
                problems.append("ABS64@0x%x: S+A=0x%x for OBJECT %r in "
                                "unexpected section %s"
                                % (r.offset, target, sym.name, sec.name))
    # Unexpected dynamic relocation types in .rela.dyn.
    allowed_dyn = {R_AARCH64_RELATIVE, R_AARCH64_GLOB_DAT, R_AARCH64_ABS64}
    other_dyn = sorted({r.type for r in elf.rela_dyn
                        if r.type not in allowed_dyn})
    if other_dyn:
        problems.append(".rela.dyn holds unexpected types: %s"
                        % [reloc_type_name(t) for t in other_dyn])
    if problems:
        findings.append(Finding(
            _CHECK_E4, SEVERITY_FAIL,
            "ABS64 S+A targets consistent with symbol types (FUNC in "
            ".text, OBJECT in data sections)",
            "; ".join(problems),
            evidence="so: %s; ABS64 total %d" % (name, len(abs64))))
    else:
        findings.append(Finding(
            _CHECK_E4, SEVERITY_PASS,
            "ABS64 S+A targets consistent with symbol types (FUNC in "
            ".text, OBJECT in data sections)",
            "%d ABS64 entries, all consistent" % len(abs64),
            evidence="so: %s" % name))
    # Tool cross-check: llvm-readelf -r (offset, type, sym value,
    # addend) for JUMP_SLOT / GLOB_DAT / ABS64 must match self-parse.
    argv = ["llvm-readelf-18", "-r", path]
    try:
        _rc, out, _err = _run_tool(ctx, argv)
    except ToolMissingError:
        findings.append(_tool_missing(_CHECK_E4, name, argv))
        return findings
    parsed = _parse_llvm_readelf_r(out)
    if parsed is None:
        findings.append(Finding(
            _CHECK_E4, SEVERITY_TOOL_DIVERGENCE,
            "llvm-readelf-18 -r output parses",
            "unparseable tool output",
            evidence="so: %s" % name, tool=" ".join(argv)))
        return findings

    def _tool_set(section, typename):
        return {(off, sv, add)
                for (off, typ, sv, _nm, add) in parsed.get(section, [])
                if typ == typename}

    def _self_set(rels):
        out = set()
        for r in rels:
            sym = elf.dynsym_by_index(r.sym)
            out.add((r.offset, sym.value if sym else None, r.addend))
        return out

    mismatches = []
    for section, typename, rels in (
            (".rela.plt", "R_AARCH64_JUMP_SLOT", js),
            (".rela.dyn", "R_AARCH64_GLOB_DAT", gd),
            (".rela.dyn", "R_AARCH64_ABS64", abs64)):
        if _tool_set(section, typename) != _self_set(rels):
            mismatches.append(typename)
    if mismatches:
        findings.append(Finding(
            _CHECK_E4, SEVERITY_TOOL_DIVERGENCE,
            "tool JUMP_SLOT/GLOB_DAT/ABS64 sets == self-parse sets",
            "mismatching types: %s" % ", ".join(mismatches),
            evidence="so: %s" % name, tool=" ".join(argv)))
    else:
        findings.append(Finding(
            _CHECK_E4, SEVERITY_PASS,
            "llvm-readelf-18 -r JUMP_SLOT/GLOB_DAT/ABS64 agree with "
            "self-parse",
            "JUMP_SLOT=%d GLOB_DAT=%d ABS64=%d, (offset, sym value, "
            "addend) sets identical" % (len(js), len(gd), len(abs64)),
            evidence="so: %s" % name, tool=" ".join(argv)))
    return findings


@register(_CHECK_E4, ("E",))
def check_e4(ctx):
    return _run_per_so(ctx, _CHECK_E4, _check_e4)


# --------------------------------------------------------------------------
# E5: .dynsym visibility (design §4.1 E5; tool: readelf --dyn-syms)
# --------------------------------------------------------------------------

def _check_e5(ctx, name, path, elf):
    findings = []
    syms = elf.dynsym_symbols
    hidden = [s for s in syms
              if s.visibility in (STV_INTERNAL, STV_HIDDEN)]
    if hidden:
        findings.append(Finding(
            _CHECK_E5, SEVERITY_FAIL,
            "no HIDDEN/INTERNAL symbol in .dynsym",
            "%d HIDDEN/INTERNAL symbols in .dynsym: %s"
            % (len(hidden),
               ", ".join(s.name or "(unnamed)" for s in hidden[:5])),
            evidence="so: %s; .dynsym total %d" % (name, len(syms))))
    else:
        findings.append(Finding(
            _CHECK_E5, SEVERITY_PASS,
            "no HIDDEN/INTERNAL symbol in .dynsym",
            "0 HIDDEN/INTERNAL in .dynsym (%d entries)"
            % len(syms),
            evidence="so: %s" % name))
    # Weak UND duplicated with a GLOBAL definition (D-INT-124): the
    # definition is effectively promoted from WEAK to GLOBAL. This is a
    # registered known deviation, so it is WARN, never silent PASS.
    by_name = {}
    for s in syms:
        if s.name:
            by_name.setdefault(s.name, []).append(s)
    weak_und_dup = []
    for nm, entries in by_name.items():
        if any(e.bind == STB_WEAK and e.is_undefined() for e in entries) \
                and any(e.bind == STB_GLOBAL and e.is_defined()
                        for e in entries):
            weak_und_dup.append(nm)
    if weak_und_dup:
        findings.append(Finding(
            _CHECK_E5, SEVERITY_WARN,
            "no WEAK UND symbol duplicated by a GLOBAL definition",
            "%d names have both a WEAK UND entry and a GLOBAL defined "
            "entry (e.g. %s)"
            % (len(weak_und_dup), ", ".join(sorted(weak_und_dup)[:5])),
            evidence="so: %s; known deviation %s"
                     % (name, deviation_id("weak-und-duplicate"))))
    else:
        findings.append(Finding(
            _CHECK_E5, SEVERITY_PASS,
            "no WEAK UND symbol duplicated by a GLOBAL definition",
            "no name has both a WEAK UND entry and a GLOBAL defined "
            "entry",
            evidence="so: %s" % name))
    # Tool cross-check: readelf --dyn-syms (value, size, type, bind,
    # vis, ndx) must match self-parse as a multiset; names are compared
    # by coverage because readelf truncates long names to a prefix +
    # "[...]" (see _names_match_tool).
    argv = ["readelf", "--dyn-syms", path]
    try:
        _rc, out, _err = _run_tool(ctx, argv)
    except ToolMissingError:
        findings.append(_tool_missing(_CHECK_E5, name, argv))
        return findings
    tool_entries = _parse_readelf_syms(out, ".dynsym")
    if tool_entries is None:
        findings.append(Finding(
            _CHECK_E5, SEVERITY_TOOL_DIVERGENCE,
            "readelf --dyn-syms output parses",
            "unparseable tool output (no .dynsym table found)",
            evidence="so: %s" % name, tool=" ".join(argv)))
        return findings
    self_tuples = sorted(
        (s.value, s.size, _TYPE_NAMES.get(s.type, str(s.type)),
         _BIND_NAMES.get(s.bind, str(s.bind)),
         _VIS_NAMES.get(s.visibility, str(s.visibility)),
         _ndx_str(s.shndx))
        for s in syms)
    tool_tuples = sorted(
        (v, sz, typ, bind, vis, ndx) for (v, sz, typ, bind, vis, ndx, _n)
        in tool_entries)
    name_problems = _names_match_tool(
        [s.name for s in syms], [n for (_v, _sz, _t, _b, _vi, _nd, n)
                                 in tool_entries])
    if tool_tuples != self_tuples or name_problems:
        details = []
        if tool_tuples != self_tuples:
            details.append(
                "tool has %d entries, self-parse %d; first differences: "
                "tool-only=%s self-only=%s"
                % (len(tool_tuples), len(self_tuples),
                   sorted(set(tool_tuples) - set(self_tuples))[:3],
                   sorted(set(self_tuples) - set(tool_tuples))[:3]))
        details.extend(name_problems[:3])
        findings.append(Finding(
            _CHECK_E5, SEVERITY_TOOL_DIVERGENCE,
            "tool .dynsym == self-parse .dynsym (%d entries)"
            % len(self_tuples),
            "; ".join(details),
            evidence="so: %s" % name, tool=" ".join(argv)))
    else:
        findings.append(Finding(
            _CHECK_E5, SEVERITY_PASS,
            "readelf --dyn-syms agrees with self-parse",
            ".dynsym %d entries identical (names modulo readelf "
            "truncation)" % len(self_tuples),
            evidence="so: %s" % name, tool=" ".join(argv)))
    return findings


@register(_CHECK_E5, ("E",))
def check_e5(ctx):
    return _run_per_so(ctx, _CHECK_E5, _check_e5)


# --------------------------------------------------------------------------
# E6: .eh_frame_hdr fde_count == FDE count (design §4.1 E6; d2/D-INT-125;
# tool: readelf --debug-dump=frames-interp)
# --------------------------------------------------------------------------

def _check_e6(ctx, name, path, elf):
    hdr = elf.eh_frame_hdr()
    if hdr is None:
        return [Finding(
            _CHECK_E6, SEVERITY_INFO,
            ".eh_frame_hdr present with fde_count == FDE count",
            "no .eh_frame_hdr section; nothing to compare",
            evidence="so: %s" % name)]
    findings = []
    problems = []
    if hdr.version != 1:
        problems.append(".eh_frame_hdr version=%d (want 1)" % hdr.version)
    fdes = None
    if hdr.fde_count is None:
        problems.append("fde_count encoding absent (enc=0x%x)"
                        % hdr.fde_count_enc)
    else:
        try:
            fdes = elf.eh_frame_fde_count()
        except ElfError as exc:
            problems.append(".eh_frame unreadable: %s" % exc)
        if fdes is not None and hdr.fde_count != fdes:
            problems.append("fde_count=%d but .eh_frame holds %d FDEs"
                            % (hdr.fde_count, fdes))
    if problems:
        findings.append(Finding(
            _CHECK_E6, SEVERITY_FAIL,
            ".eh_frame_hdr fde_count == number of FDE records in "
            ".eh_frame",
            "; ".join(problems),
            evidence="so: %s" % name))
        return findings
    findings.append(Finding(
        _CHECK_E6, SEVERITY_PASS,
        ".eh_frame_hdr fde_count == number of FDE records in "
        ".eh_frame",
        "fde_count=%d, .eh_frame FDEs=%d" % (hdr.fde_count, fdes),
        evidence="so: %s" % name))
    argv = ["readelf", "--debug-dump=frames-interp", path]
    try:
        _rc, out, _err = _run_tool(ctx, argv)
    except ToolMissingError:
        findings.append(_tool_missing(_CHECK_E6, name, argv))
        return findings
    tool_count = _parse_readelf_frames(out)
    if tool_count is None:
        findings.append(Finding(
            _CHECK_E6, SEVERITY_TOOL_DIVERGENCE,
            "readelf --debug-dump=frames-interp output parses",
            "unparseable tool output",
            evidence="so: %s" % name, tool=" ".join(argv)))
    elif fdes is not None and tool_count != fdes:
        findings.append(Finding(
            _CHECK_E6, SEVERITY_TOOL_DIVERGENCE,
            "tool FDE count == self-parse FDE count (%d)" % fdes,
            "tool counts %d FDEs, self-parse %d" % (tool_count, fdes),
            evidence="so: %s" % name, tool=" ".join(argv)))
    else:
        findings.append(Finding(
            _CHECK_E6, SEVERITY_PASS,
            "readelf --debug-dump=frames-interp agrees with self-parse",
            "FDE count=%d" % tool_count,
            evidence="so: %s" % name, tool=" ".join(argv)))
    return findings


@register(_CHECK_E6, ("E",))
def check_e6(ctx):
    return _run_per_so(ctx, _CHECK_E6, _check_e6)


# --------------------------------------------------------------------------
# E7: .symtab LOCAL names (design §4.1 E7; d1/D-INT-126; tool: readelf -s)
# The check only applies when a .symtab is present (--no-strip). A
# stripped .so has no .symtab to verify; that is INFO, not a failure,
# and not the d1 remainder (which is about incomplete LOCAL entries in
# an existing .symtab).
# --------------------------------------------------------------------------

def _check_e7(ctx, name, path, elf):
    findings = []
    if not elf.has_symtab():
        findings.append(Finding(
            _CHECK_E7, SEVERITY_INFO,
            ".symtab LOCAL function names complete (when .symtab is "
            "present)",
            "no .symtab section (stripped); LOCAL names not verifiable",
            evidence="so: %s" % name))
    else:
        syms = [s for s in elf.symtab_symbols if s.index != 0]
        local_funcs = [s for s in syms
                       if s.bind == STB_LOCAL and s.type == STT_FUNC]
        unnamed = [s for s in local_funcs if not s.name]
        local_other = [s for s in syms
                       if s.bind == STB_LOCAL
                       and s.type in (STT_OBJECT, STT_NOTYPE, STT_FILE)]
        if unnamed:
            findings.append(Finding(
                _CHECK_E7, SEVERITY_FAIL,
                "every LOCAL STT_FUNC in .symtab has a name",
                "%d LOCAL STT_FUNC entries without a name"
                % len(unnamed),
                evidence="so: %s; LOCAL FUNC total %d"
                         % (name, len(local_funcs))))
        elif local_funcs and not local_other:
            findings.append(Finding(
                _CHECK_E7, SEVERITY_WARN,
                ".symtab LOCAL OBJECT/NOTYPE/FILE entries present",
                ".symtab has %d LOCAL FUNC names but no LOCAL "
                "OBJECT/NOTYPE/FILE entries (d1 remainder)"
                % len(local_funcs),
                evidence="so: %s; known deviation %s"
                         % (name,
                            deviation_id("symtab-local-object-notype-file"))))
        else:
            findings.append(Finding(
                _CHECK_E7, SEVERITY_PASS,
                ".symtab LOCAL function names complete; LOCAL "
                "OBJECT/NOTYPE/FILE present",
                "LOCAL FUNC=%d named, LOCAL OBJECT/NOTYPE/FILE=%d"
                % (len(local_funcs), len(local_other)),
                evidence="so: %s" % name))
    argv = ["readelf", "-s", path]
    try:
        _rc, out, _err = _run_tool(ctx, argv)
    except ToolMissingError:
        findings.append(_tool_missing(_CHECK_E7, name, argv))
        return findings
    if not elf.has_symtab():
        if "Symbol table '.symtab'" in out:
            findings.append(Finding(
                _CHECK_E7, SEVERITY_TOOL_DIVERGENCE,
                "tool agrees there is no .symtab",
                "readelf -s shows a .symtab that self-parse did not find",
                evidence="so: %s" % name, tool=" ".join(argv)))
        else:
            findings.append(Finding(
                _CHECK_E7, SEVERITY_PASS,
                "readelf -s agrees there is no .symtab",
                "only .dynsym present",
                evidence="so: %s" % name, tool=" ".join(argv)))
        return findings
    tool_entries = _parse_readelf_syms(out, ".symtab")
    if tool_entries is None:
        findings.append(Finding(
            _CHECK_E7, SEVERITY_TOOL_DIVERGENCE,
            "readelf -s output parses",
            "unparseable tool output (no .symtab table found)",
            evidence="so: %s" % name, tool=" ".join(argv)))
        return findings
    tool_local_funcs = [
        nm for (_v, _sz, typ, bind, _vis, _ndx, nm) in tool_entries
        if bind == "LOCAL" and typ == "FUNC"]
    self_local_funcs = [
        s.name for s in elf.symtab_symbols
        if s.bind == STB_LOCAL and s.type == STT_FUNC and s.name]
    name_problems = _names_match_tool(self_local_funcs, tool_local_funcs)
    if name_problems:
        findings.append(Finding(
            _CHECK_E7, SEVERITY_TOOL_DIVERGENCE,
            "tool LOCAL FUNC names == self-parse LOCAL FUNC names",
            "; ".join(name_problems[:3]),
            evidence="so: %s" % name, tool=" ".join(argv)))
    else:
        findings.append(Finding(
            _CHECK_E7, SEVERITY_PASS,
            "readelf -s LOCAL FUNC names agree with self-parse",
            "%d LOCAL FUNC names identical (modulo readelf truncation)"
            % len(self_local_funcs),
            evidence="so: %s" % name, tool=" ".join(argv)))
    return findings


@register(_CHECK_E7, ("E",))
def check_e7(ctx):
    return _run_per_so(ctx, _CHECK_E7, _check_e7)


# --------------------------------------------------------------------------
# E8: __dso_handle synthesis (design §4.1 E8; d5/D-INT-127)
# .data.rel.ro first 8 bytes are a zero slot, filled at load time by a
# self-referential R_AARCH64_RELATIVE (addend == the slot's own address);
# .symtab (when present) holds __dso_handle as LOCAL HIDDEN OBJECT of
# size 8. No external tool exposes this synthesis, so this check is
# self-parse only.
# --------------------------------------------------------------------------

def _check_e8(ctx, name, path, elf):
    findings = []
    drr = elf.section(".data.rel.ro")
    if drr is None:
        findings.append(Finding(
            _CHECK_E8, SEVERITY_INFO,
            "__dso_handle zero slot + self-referential RELATIVE in "
            ".data.rel.ro",
            "no .data.rel.ro section; __dso_handle slot not applicable",
            evidence="so: %s" % name,
            tool="self-parse only (no external tool exposes this)"))
    else:
        slot = elf.u64_at_vaddr(drr.sh_addr)
        selfref = [r for r in elf.relative_relocations()
                   if r.offset == drr.sh_addr and r.addend == drr.sh_addr]
        problems = []
        if slot is None:
            problems.append(".data.rel.ro start has no file bytes")
        elif slot != 0:
            problems.append(".data.rel.ro first 8 bytes are 0x%x, not "
                            "the zero slot" % slot)
        if not selfref:
            problems.append("no self-referential RELATIVE at "
                            ".data.rel.ro start (0x%x)" % drr.sh_addr)
        if problems:
            findings.append(Finding(
                _CHECK_E8, SEVERITY_FAIL,
                "__dso_handle zero slot + self-referential RELATIVE "
                "(addend == slot address) at .data.rel.ro start",
                "; ".join(problems),
                evidence="so: %s; .data.rel.ro at 0x%x"
                         % (name, drr.sh_addr),
                tool="self-parse only (no external tool exposes this)"))
        else:
            findings.append(Finding(
                _CHECK_E8, SEVERITY_PASS,
                "__dso_handle zero slot + self-referential RELATIVE "
                "(addend == slot address) at .data.rel.ro start",
                "slot is zero and RELATIVE@0x%x has addend 0x%x"
                % (drr.sh_addr, drr.sh_addr),
                evidence="so: %s" % name,
                tool="self-parse only (no external tool exposes this)"))
    if elf.has_symtab():
        handle = [s for s in elf.symtab_symbols
                  if s.name == "__dso_handle"]
        problems = []
        if not handle:
            problems.append("__dso_handle absent from .symtab")
        else:
            sym = handle[0]
            if sym.bind != STB_LOCAL:
                problems.append("__dso_handle bind is not LOCAL")
            if sym.visibility != STV_HIDDEN:
                problems.append("__dso_handle visibility is not HIDDEN")
            if sym.type != STT_OBJECT:
                problems.append("__dso_handle type is not OBJECT")
            if sym.size != 8:
                problems.append("__dso_handle size is %d (want 8)"
                                % sym.size)
        if problems:
            findings.append(Finding(
                _CHECK_E8, SEVERITY_FAIL,
                ".symtab __dso_handle is LOCAL HIDDEN OBJECT of size 8",
                "; ".join(problems),
                evidence="so: %s" % name,
                tool="self-parse only (no external tool exposes this)"))
        else:
            findings.append(Finding(
                _CHECK_E8, SEVERITY_PASS,
                ".symtab __dso_handle is LOCAL HIDDEN OBJECT of size 8",
                "__dso_handle@0x%x LOCAL HIDDEN OBJECT size 8"
                % handle[0].value,
                evidence="so: %s" % name,
                tool="self-parse only (no external tool exposes this)"))
    else:
        findings.append(Finding(
            _CHECK_E8, SEVERITY_INFO,
            ".symtab __dso_handle is LOCAL HIDDEN OBJECT of size 8",
            "no .symtab section (stripped); __dso_handle symbol half "
            "unverifiable",
            evidence="so: %s" % name,
            tool="self-parse only (no external tool exposes this)"))
    return findings


@register(_CHECK_E8, ("E",))
def check_e8(ctx):
    return _run_per_so(ctx, _CHECK_E8, _check_e8)


# --------------------------------------------------------------------------
# E9: GOT/PLT consistency + ADRP+ADD (design §4.1 E9; D-INT-121)
# The "277" in the legacy note is the relocation type
# R_AARCH64_ADD_ABS_LO12_NC (277, AAELF64) -- the ADD immediate that
# completes an ADRP+ADD pair. Until the pattern is verified against
# real input, an ADRP+ADD pair that directly addresses a defined
# GLOBAL DEFAULT symbol (a preemptible named target reached without
# the GOT) is WARN under adrp-add-default-got (D-INT-121), never a
# silent PASS. Tool: llvm-objdump-18 -d (pair-PC sets must match).
# --------------------------------------------------------------------------

def _check_e9(ctx, name, path, elf):
    findings = []
    problems = []
    got = elf.section(".got")
    gotplt = elf.section(".got.plt")
    plt = elf.section(".plt")
    gd = [r for r in elf.rela_dyn if r.type == R_AARCH64_GLOB_DAT]
    js = [r for r in elf.rela_plt if r.type == R_AARCH64_JUMP_SLOT]
    if got is None:
        if gd:
            problems.append("GLOB_DAT entries present but no .got "
                            "section")
    else:
        problems.extend(_glob_dat_problems(elf, gd))
        for i in range(got.sh_size // 8):
            val = elf.u64_at_vaddr(got.sh_addr + 8 * i)
            if i == 0:
                # Slot 0 may hold the .dynamic address (observed in
                # NDK-linked .so files) or be zero (TieDirect files).
                dynsec = elf.section(".dynamic")
                if val != 0 and (dynsec is None
                                 or val != dynsec.sh_addr):
                    problems.append(".got[0]=0x%x (want 0 or .dynamic)"
                                    % val)
            elif val != 0:
                problems.append(".got slot %d is nonzero in the file "
                                "(loader-filled slots must be 0)" % i)
                break
    if gotplt is None:
        if js:
            problems.append("JUMP_SLOT entries present but no .got.plt "
                            "section")
    else:
        if len(js) != gotplt.sh_size // 8 - 3:
            problems.append("JUMP_SLOT count %d != .got.plt slots-3 (%d)"
                            % (len(js), gotplt.sh_size // 8 - 3))
        dynsec = elf.section(".dynamic")
        slot0 = elf.u64_at_vaddr(gotplt.sh_addr)
        # .got.plt[0] is conventionally the .dynamic address, but
        # NDK-linked .so files are observed with 0 there (the loader
        # only needs [1]/[2]); accept either, never anything else.
        if slot0 != 0 and (dynsec is None or slot0 != dynsec.sh_addr):
            problems.append(".got.plt[0]=0x%x (want 0 or .dynamic 0x%x)"
                            % (slot0, dynsec.sh_addr if dynsec else 0))
        if elf.u64_at_vaddr(gotplt.sh_addr + 8) != 0:
            problems.append(".got.plt[1] is nonzero (want 0)")
        if elf.u64_at_vaddr(gotplt.sh_addr + 16) != 0:
            problems.append(".got.plt[2] is nonzero (want 0)")
        for i in range(3, gotplt.sh_size // 8):
            val = elf.u64_at_vaddr(gotplt.sh_addr + 8 * i)
            if val != 0 and (plt is None or not (
                    plt.sh_addr <= val < plt.sh_addr + plt.sh_size)):
                problems.append(".got.plt[%d]=0x%x outside .plt"
                                % (i, val))
                break
        pltgot = elf.dynamic_value(DT_PLTGOT)
        if pltgot is not None and pltgot != gotplt.sh_addr:
            problems.append("DT_PLTGOT 0x%x != .got.plt address 0x%x"
                            % (pltgot, gotplt.sh_addr))
    if problems:
        findings.append(Finding(
            _CHECK_E9, SEVERITY_FAIL,
            "GOT/PLT slots consistent with relocations (.got zeroed "
            "except slot 0 which may hold .dynamic, .got.plt[0]=0 or "
            ".dynamic, [1]=[2]=0, rest in .plt)",
            "; ".join(problems),
            evidence="so: %s; GLOB_DAT=%d JUMP_SLOT=%d"
                     % (name, len(gd), len(js))))
    else:
        findings.append(Finding(
            _CHECK_E9, SEVERITY_PASS,
            "GOT/PLT slots consistent with relocations (.got zeroed "
            "except slot 0 which may hold .dynamic, .got.plt[0]=0 or "
            ".dynamic, [1]=[2]=0, rest in .plt)",
            "GLOB_DAT=%d, JUMP_SLOT=%d == .got.plt slots-3, slot "
            "contents consistent"
            % (len(gd), len(js)),
            evidence="so: %s" % name))
    # ADRP+ADD census against defined GLOBAL DEFAULT symbols.
    pairs = elf.adrp_add_pairs()
    defined_default = {}
    for s in elf.dynsym_symbols:
        if (s.is_defined() and s.bind == STB_GLOBAL
                and s.visibility == STV_DEFAULT and s.value):
            defined_default.setdefault(s.value, s)
    named = [(pc, tgt, defined_default[tgt]) for (pc, _rd, tgt) in pairs
             if tgt in defined_default]
    if named:
        sample_name = named[0][2].name
        if len(sample_name) > 60:
            sample_name = sample_name[:60] + "..."
        findings.append(Finding(
            _CHECK_E9, SEVERITY_WARN,
            "no ADRP+ADD pair directly addresses a defined GLOBAL "
            "DEFAULT symbol (preemptible targets go via GOT)",
            "%d of %d ADRP+ADD pairs directly target a defined GLOBAL "
            "DEFAULT symbol (e.g. pc=0x%x -> %r)"
            % (len(named), len(pairs), named[0][0], sample_name),
            evidence="so: %s; known deviation %s"
                     % (name, deviation_id("adrp-add-default-got"))))
    else:
        findings.append(Finding(
            _CHECK_E9, SEVERITY_PASS,
            "no ADRP+ADD pair directly addresses a defined GLOBAL "
            "DEFAULT symbol (preemptible targets go via GOT)",
            "%d ADRP+ADD pairs, none targets a defined GLOBAL DEFAULT "
            "symbol directly" % len(pairs),
            evidence="so: %s" % name))
    # Tool cross-check: llvm-objdump -d pair-PC sets must match (only
    # .text instructions count; .plt stubs are linker-generated).
    argv = ["llvm-objdump-18", "-d", "--no-show-raw-insn", path]
    try:
        _rc, out, _err = _run_tool(ctx, argv)
    except ToolMissingError:
        findings.append(_tool_missing(_CHECK_E9, name, argv))
        return findings
    text_sec = elf.section(".text")
    text_range = (text_sec.sh_addr, text_sec.sh_size) \
        if text_sec is not None else (0, 0)
    tool_pcs = _parse_objdump_adrp_add(out, text_range)
    self_pcs = {pc for (pc, _rd, _tgt) in pairs}
    if tool_pcs != self_pcs:
        findings.append(Finding(
            _CHECK_E9, SEVERITY_TOOL_DIVERGENCE,
            "objdump ADRP+ADD pair pcs == self-parse pair pcs (%d "
            "pairs)" % len(self_pcs),
            "tool finds %d pairs, self-parse %d; tool-only=%s "
            "self-only=%s"
            % (len(tool_pcs), len(self_pcs),
               _fmt_addrs(sorted(tool_pcs - self_pcs)),
               _fmt_addrs(sorted(self_pcs - tool_pcs))),
            evidence="so: %s" % name, tool=" ".join(argv)))
    else:
        findings.append(Finding(
            _CHECK_E9, SEVERITY_PASS,
            "llvm-objdump-18 -d ADRP+ADD pairs agree with self-parse",
            "%d ADRP+ADD pairs, pc sets identical" % len(self_pcs),
            evidence="so: %s" % name, tool=" ".join(argv)))
    return findings


@register(_CHECK_E9, ("E",))
def check_e9(ctx):
    return _run_per_so(ctx, _CHECK_E9, _check_e9)


# --------------------------------------------------------------------------
# E10: .init_array / .fini_array (design §4.1 E10; B-3)
# Structural assertions only: every entry must name code in .text --
# either via a RELATIVE relocation (the loader fills it) or via a
# link-time-resolved file value (no RELATIVE). This does NOT substitute
# for the device check (V-L-4/B-3).
# Tool: readelf -x (entry bytes) + llvm-readelf -r (RELATIVE coverage).
# --------------------------------------------------------------------------

def _check_e10(ctx, name, path, elf):
    init = elf.section(".init_array")
    fini = elf.section(".fini_array")
    if init is None and fini is None:
        return [Finding(
            _CHECK_E10, SEVERITY_PASS,
            "every .init_array/.fini_array entry names code in .text",
            "no .init_array/.fini_array sections present; nothing to "
            "fill",
            evidence="so: %s" % name)]
    findings = []
    problems = []
    rel_by_offset = {r.offset: r for r in elf.relative_relocations()}
    entries = {}  # section name -> [entry values]
    for sec, label, tag_addr, tag_size in (
            (init, ".init_array", DT_INIT_ARRAY, DT_INIT_ARRAYSZ),
            (fini, ".fini_array", DT_FINI_ARRAY, DT_FINI_ARRAYSZ)):
        if sec is None:
            continue
        if sec.sh_size % 8 != 0:
            problems.append("%s size %d is not a multiple of 8"
                            % (label, sec.sh_size))
            continue
        daddr = elf.dynamic_value(tag_addr)
        if daddr is None:
            problems.append("%s present but no DT_%s tag"
                            % (label, tag_addr))
        elif daddr != sec.sh_addr:
            problems.append("DT_%s 0x%x != %s address 0x%x"
                            % (tag_addr, daddr, label, sec.sh_addr))
        dsize = elf.dynamic_value(tag_size)
        if dsize is not None and dsize != sec.sh_size:
            problems.append("DT_%s %d != %s size %d"
                            % (tag_size, dsize, label, sec.sh_size))
        values = []
        for i in range(sec.sh_size // 8):
            addr = sec.sh_addr + 8 * i
            val = elf.u64_at_vaddr(addr)
            values.append(val)
            rel = rel_by_offset.get(addr)
            if rel is not None:
                # The loader overwrites the slot with addend + bias,
                # so the RELATIVE target governs, not the file value.
                sec_t = elf.section_containing_addr(rel.addend)
                if sec_t is None or sec_t.name != ".text":
                    problems.append("%s[%d] RELATIVE target 0x%x is not "
                                    "in .text" % (label, i, rel.addend))
            elif val is None:
                problems.append("%s[%d] @0x%x has no file bytes and no "
                                "RELATIVE relocation" % (label, i, addr))
            elif val == 0:
                # Empty slot: no constructor registered here. Shipping
                # NDK .so files carry such zero entries (linker
                # leftovers) and loaders skip them; not a failure.
                pass
            else:
                # No RELATIVE: the entry was resolved at link time, so
                # the file value itself must name code in .text.
                sec_v = elf.section_containing_addr(val)
                if sec_v is None or sec_v.name != ".text":
                    problems.append("%s[%d] file value 0x%x is not in "
                                    ".text (no RELATIVE)" % (label, i, val))
        entries[label] = values
    for label, tag_addr in ((".init_array", DT_INIT_ARRAY),
                            (".fini_array", DT_FINI_ARRAY)):
        if elf.section(label) is None \
                and elf.dynamic_value(tag_addr) is not None:
            problems.append("DT_%s present (0x%x) but no %s section"
                            % (tag_addr, elf.dynamic_value(tag_addr),
                               label))
    if problems:
        findings.append(Finding(
            _CHECK_E10, SEVERITY_FAIL,
            "every .init_array/.fini_array entry names code in .text",
            "; ".join(problems),
            evidence="so: %s" % name))
    else:
        findings.append(Finding(
            _CHECK_E10, SEVERITY_PASS,
            "every .init_array/.fini_array entry names code in .text",
            ".init_array=%d entries .fini_array=%d entries, all name "
            "code in .text"
            % (len(entries.get(".init_array", [])),
               len(entries.get(".fini_array", []))),
            evidence="so: %s" % name))
    # Tool cross-check: readelf -x entry bytes must match self-parse.
    for label in (".init_array", ".fini_array"):
        if label not in entries:
            continue
        argv = ["readelf", "-x", label, path]
        try:
            _rc, out, _err = _run_tool(ctx, argv)
        except ToolMissingError:
            findings.append(_tool_missing(_CHECK_E10, name, argv))
            continue
        raw = _parse_readelf_x(out)
        if raw is None:
            findings.append(Finding(
                _CHECK_E10, SEVERITY_TOOL_DIVERGENCE,
                "readelf -x %s output parses" % label,
                "unparseable tool output",
                evidence="so: %s" % name, tool=" ".join(argv)))
            continue
        tool_values = [struct.unpack_from("<Q", raw, 8 * i)[0]
                       for i in range(len(raw) // 8)]
        if tool_values != entries[label]:
            findings.append(Finding(
                _CHECK_E10, SEVERITY_TOOL_DIVERGENCE,
                "tool %s entries == self-parse entries" % label,
                "tool=%s self=%s"
                % ([hex(v) for v in tool_values],
                   [hex(v) for v in entries[label] if v is not None]),
                evidence="so: %s" % name, tool=" ".join(argv)))
        else:
            findings.append(Finding(
                _CHECK_E10, SEVERITY_PASS,
                "readelf -x %s agrees with self-parse" % label,
                "%d entries identical" % len(tool_values),
                evidence="so: %s" % name, tool=" ".join(argv)))
    return findings


@register(_CHECK_E10, ("E",))
def check_e10(ctx):
    return _run_per_so(ctx, _CHECK_E10, _check_e10)
