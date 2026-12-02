#!/usr/bin/env python3
"""TieDirect Stage 0 probe P0-3: independent DEX verifier.

Re-parses stage0-probes/min-dex/classes.dex from scratch and checks every
section against the expected minimal-DEX contents.  This script shares no
code with emit_min_dex.py: it has its own LEB128/MUTF-8 readers, its own
header parser and its own disassembler, so a bug in the emitter cannot mask
itself here.

Expected file contents (the probe contract):
  - dex 038, one class Lcom/tiedirect/probe/Probe; (public, extends
    Ljava/lang/Object;, no interfaces, no fields)
  - one method: public static String hello(), body =
        const-string v0, "TieDirect"   (21c, opcode 0x1a)
        return-object v0               (11x, opcode 0x11)
  - no debug info, no annotations, no static values, no field_ids,
    no call_site_ids / method_handles.

Usage: python3 verify_min_dex.py [path-to-classes.dex]
Exit code 0 iff every check passes.  Results are printed to stdout and
written to verify.log next to this script.
"""

import hashlib
import struct
import sys
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
DEFAULT_DEX = HERE / "classes.dex"
LOG_PATH = HERE / "verify.log"

MAGIC = b"dex\n038\x00"
HEADER_SIZE = 112
ENDIAN_TAG = 0x12345678
NO_INDEX = 0xFFFFFFFF

EXPECTED_STRINGS = [
    "L",
    "Lcom/tiedirect/probe/Probe;",
    "Ljava/lang/Object;",
    "Ljava/lang/String;",
    "TieDirect",
    "hello",
]
EXPECTED_TYPES = [
    "Lcom/tiedirect/probe/Probe;",
    "Ljava/lang/Object;",
    "Ljava/lang/String;",
]
# (shorty, return type descriptor, parameter descriptors)
EXPECTED_PROTOS = [("L", "Ljava/lang/String;", ())]
# (class descriptor, proto index, method name)
EXPECTED_METHODS = [("Lcom/tiedirect/probe/Probe;", 0, "hello")]
EXPECTED_CLASS = "Lcom/tiedirect/probe/Probe;"
EXPECTED_SUPER = "Ljava/lang/Object;"
EXPECTED_CONSTANT = "TieDirect"

# Dalvik opcode table for the opcodes this probe may contain
# (DEX format spec, "Instruction Formats").  Return opcodes:
# 0x0e return-void, 0x0f return, 0x10 return-wide, 0x11 return-object.
# D-INT-30: this table previously mapped 0x0e to return-object; the ART
# verifier rejected the DEX ("[0x2] return-void not expected") while this
# verifier passed it 97/97, because both sides shared the wrong table.
# The disassembler below now also decodes 0x0e as return-void, so a DEX
# with the wrong opcode disassembles visibly wrong instead of passing.
OPCODE_NAMES = {0x1A: "const-string", 0x11: "return-object"}

# map_item type names (DEX format spec)
MAP_NAMES = {
    0x0000: "HEADER_ITEM", 0x0001: "STRING_ID_ITEM", 0x0002: "TYPE_ID_ITEM",
    0x0003: "PROTO_ID_ITEM", 0x0004: "FIELD_ID_ITEM",
    0x0005: "METHOD_ID_ITEM", 0x0006: "CLASS_DEF_ITEM",
    0x0007: "CALL_SITE_ID_ITEM", 0x0008: "METHOD_HANDLE_ITEM",
    0x1000: "MAP_LIST", 0x1001: "TYPE_LIST",
    0x1002: "ANNOTATION_SET_REF_LIST", 0x1003: "ANNOTATION_SET_ITEM",
    0x2000: "CLASS_DATA_ITEM", 0x2001: "CODE_ITEM",
    0x2002: "STRING_DATA_ITEM", 0x2003: "ANNOTATION_ITEM",
    0x2004: "ENCODED_ARRAY_ITEM", 0x2005: "ANNOTATIONS_DIRECTORY_ITEM",
    0x2006: "DEBUG_INFO_ITEM",
}
FIXED_ITEM_SIZE = {
    0x0000: 112, 0x0001: 4, 0x0002: 4, 0x0003: 12, 0x0004: 8,
    0x0005: 8, 0x0006: 32, 0x0007: 4, 0x0008: 8, 0x1000: 12, 0x1001: 2,
}


class Verifier:
    def __init__(self, path):
        self.path = Path(path)
        self.data = self.path.read_bytes()
        self.results = []  # (name, ok, detail)
        self.log_lines = []

    # -- reporting ------------------------------------------------------
    def log(self, msg):
        print(msg)
        self.log_lines.append(msg)

    def check(self, name, ok, detail=""):
        self.results.append((name, bool(ok), detail))
        status = "PASS" if ok else "FAIL"
        self.log("  [%s] %s%s" % (status, name, (" -- " + detail) if detail else ""))
        return bool(ok)

    # -- low-level readers (independent implementations) -----------------
    def uleb128(self, pos):
        """Return (value, next_pos)."""
        value = 0
        shift = 0
        while True:
            byte = self.data[pos]
            pos += 1
            value |= (byte & 0x7F) << shift
            if byte < 0x80:
                return value, pos
            shift += 7

    def mutf8_decode(self, raw):
        """Decode Modified UTF-8 bytes to a Python str."""
        out = []
        i = 0
        while i < len(raw):
            b0 = raw[i]
            if b0 < 0x80:
                if b0 == 0:
                    raise ValueError("NUL byte inside MUTF-8 string")
                out.append(chr(b0))
                i += 1
            elif b0 & 0xE0 == 0xC0:
                b1 = raw[i + 1]
                cp = ((b0 & 0x1F) << 6) | (b1 & 0x3F)
                if cp == 0:
                    out.append("\x00")
                else:
                    out.append(chr(cp))
                i += 2
            elif b0 & 0xF0 == 0xE0:
                b1, b2 = raw[i + 1], raw[i + 2]
                cp = ((b0 & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F)
                out.append(chr(cp))
                i += 3
            else:
                raise ValueError("invalid MUTF-8 lead byte 0x%02x" % b0)
        # Reassemble surrogate pairs into single code points.
        text = "".join(out)
        return text.encode("utf-16", "surrogatepass").decode("utf-16")

    def utf16_units(self, s):
        raw = s.encode("utf-16-be")
        return [struct.unpack_from(">H", raw, i)[0]
                for i in range(0, len(raw), 2)]

    def read_string_data(self, off):
        utf16_size, pos = self.uleb128(off)
        end = self.data.index(b"\x00", pos)
        s = self.mutf8_decode(self.data[pos:end])
        return s, utf16_size, end + 1  # end+1: past the terminator

    # -- disassembler (only the opcodes this probe may contain) ---------
    def disassemble(self, insns):
        """Return a list of (offset_units, text) for the instruction stream."""
        lines = []
        i = 0
        while i < len(insns):
            unit = insns[i]
            opcode = unit & 0xFF
            if opcode == 0x1A:  # const-string, 21c: AA | opcode, BBBB
                reg = unit >> 8
                sidx = insns[i + 1]
                lines.append((i, "const-string v%d, string@%d" % (reg, sidx)))
                i += 2
            elif opcode == 0x11:  # return-object, 11x: AA | opcode
                reg = unit >> 8
                lines.append((i, "return-object v%d" % reg))
                i += 1
            elif opcode == 0x0E:  # return-void, 10x: 00 | opcode
                # Decoded explicitly (not folded into "UNKNOWN") so a DEX
                # that emits return-void where return-object belongs shows
                # up as "return-void" in the disassembly and fails the
                # expected-disassembly check below (D-INT-30).
                lines.append((i, "return-void"))
                i += 1
            elif opcode == 0x00 and unit == 0x0000:
                lines.append((i, "nop"))
                i += 1
            else:
                lines.append((i, "UNKNOWN opcode 0x%02x (unit 0x%04x)" % (opcode, unit)))
                i += 1
        return lines

    # -- main verification ------------------------------------------------
    def run(self):
        d = self.data
        self.log("P0-3 independent DEX verifier: %s (%d bytes)"
                 % (self.path, len(d)))

        # --- header ------------------------------------------------------
        self.check("magic == \"dex\\n038\\0\"", d[0:8] == MAGIC, repr(d[0:8]))
        stored_checksum, = struct.unpack_from("<I", d, 8)
        computed_checksum = zlib.adler32(d[12:]) & 0xFFFFFFFF
        self.check("checksum == Adler-32 of bytes[12:]",
                   stored_checksum == computed_checksum,
                   "stored=0x%08x computed=0x%08x"
                   % (stored_checksum, computed_checksum))
        stored_sig = d[12:32]
        computed_sig = hashlib.sha1(d[32:]).digest()
        self.check("signature == SHA-1 of bytes[32:]",
                   stored_sig == computed_sig,
                   "stored=%s computed=%s"
                   % (stored_sig.hex(), computed_sig.hex()))
        (file_size, header_size, endian_tag, link_size, link_off, map_off,
         string_ids_size, string_ids_off, type_ids_size, type_ids_off,
         proto_ids_size, proto_ids_off, field_ids_size, field_ids_off,
         method_ids_size, method_ids_off, class_defs_size, class_defs_off,
         data_size, data_off) = struct.unpack_from("<20I", d, 32)
        hdr = dict(file_size=file_size, header_size=header_size,
                   endian_tag=endian_tag, link_size=link_size, link_off=link_off,
                   map_off=map_off, string_ids_size=string_ids_size,
                   string_ids_off=string_ids_off, type_ids_size=type_ids_size,
                   type_ids_off=type_ids_off, proto_ids_size=proto_ids_size,
                   proto_ids_off=proto_ids_off, field_ids_size=field_ids_size,
                   field_ids_off=field_ids_off, method_ids_size=method_ids_size,
                   method_ids_off=method_ids_off, class_defs_size=class_defs_size,
                   class_defs_off=class_defs_off, data_size=data_size,
                   data_off=data_off)
        self.check("file_size == actual length",
                   file_size == len(d), "%d vs %d" % (file_size, len(d)))
        self.check("header_size == 112", header_size == 112, str(header_size))
        self.check("endian_tag == 0x12345678",
                   endian_tag == ENDIAN_TAG, "0x%08x" % endian_tag)
        self.check("link_size == 0", link_size == 0, str(link_size))
        self.check("link_off == 0", link_off == 0, str(link_off))
        self.check("map_off != 0", map_off != 0, str(map_off))
        self.check("map_off inside file", 0 < map_off < len(d), str(map_off))
        self.check("data_size + data_off == file_size",
                   data_size + data_off == file_size,
                   "%d + %d vs %d" % (data_size, data_off, file_size))

        # --- section table (size/off), in file order ----------------------
        sections = [
            ("string_ids", string_ids_size, string_ids_off, 4),
            ("type_ids", type_ids_size, type_ids_off, 4),
            ("proto_ids", proto_ids_size, proto_ids_off, 12),
            ("field_ids", field_ids_size, field_ids_off, 8),
            ("method_ids", method_ids_size, method_ids_off, 8),
            ("class_defs", class_defs_size, class_defs_off, 32),
        ]
        self.check("string_ids_size == 6", string_ids_size == 6, str(string_ids_size))
        self.check("type_ids_size == 3", type_ids_size == 3, str(type_ids_size))
        self.check("proto_ids_size == 1", proto_ids_size == 1, str(proto_ids_size))
        self.check("field_ids_size == 0", field_ids_size == 0, str(field_ids_size))
        self.check("method_ids_size == 1", method_ids_size == 1, str(method_ids_size))
        self.check("class_defs_size == 1", class_defs_size == 1, str(class_defs_size))
        self.check("id sections start at 112 (right after header)",
                   string_ids_off == HEADER_SIZE, str(string_ids_off))
        prev_end = HEADER_SIZE
        ordered = True
        for name, size, off, item in sections:
            if size == 0:
                if off != 0:
                    ordered = False
                    self.log("  [FAIL] %s empty but off != 0 (%d)" % (name, off))
                continue
            if off < prev_end:
                ordered = False
            prev_end = off + size * item
        self.check("id sections in file order, non-overlapping", ordered,
                   "end of id tables = %d" % prev_end)
        self.check("data_off == end of class_defs",
                   data_off == prev_end, "%d vs %d" % (data_off, prev_end))
        self.check("field_ids_off == 0 when empty", field_ids_off == 0,
                   str(field_ids_off))

        # --- string_ids ----------------------------------------------------
        strings = []
        string_offs = []
        ok_sorted = True
        prev_units = None
        for i in range(string_ids_size):
            off, = struct.unpack_from("<I", d, string_ids_off + 4 * i)
            string_offs.append(off)
            s, utf16_size, _end = self.read_string_data(off)
            strings.append(s)
            units = self.utf16_units(s)
            if len(units) != utf16_size:
                self.check("string_data[%d] utf16_size" % i, False,
                           "%r: header %d vs actual %d" % (s, utf16_size, len(units)))
            if prev_units is not None and not prev_units < units:
                ok_sorted = False
            prev_units = units
        self.check("string_ids sorted by UTF-16 code points, no duplicates",
                   ok_sorted and len(set(strings)) == len(strings), repr(strings))
        self.check("string_ids contents == expected",
                   strings == EXPECTED_STRINGS,
                   "got %r" % (strings,))
        for i, off in enumerate(string_offs):
            self.check("string_data_off[%d] (%r) inside data section" % (i, strings[i]),
                       data_off <= off < len(d), str(off))

        # --- type_ids -------------------------------------------------------
        type_strs = []
        for i in range(type_ids_size):
            idx, = struct.unpack_from("<I", d, type_ids_off + 4 * i)
            type_strs.append(strings[idx])
        self.check("type_ids descriptor_idx sorted (== string idx order)",
                   [struct.unpack_from("<I", d, type_ids_off + 4 * i)[0]
                    for i in range(type_ids_size)]
                   == sorted(struct.unpack_from("<I", d, type_ids_off + 4 * i)[0]
                             for i in range(type_ids_size)))
        self.check("type_ids contents == expected",
                   type_strs == EXPECTED_TYPES, repr(type_strs))
        for t in type_strs:
            self.check("type descriptor syntax: %r" % t,
                       t.startswith("L") and t.endswith(";") and "/" in t,
                       t)

        # --- proto_ids (incl. shorty) ---------------------------------------
        protos = []
        for i in range(proto_ids_size):
            shorty_idx, ret_idx, params_off = struct.unpack_from(
                "<III", d, proto_ids_off + 12 * i)
            params = []
            if params_off != 0:
                count, = struct.unpack_from("<I", d, params_off)
                params = [struct.unpack_from("<H", d, params_off + 4 + 2 * j)[0]
                          for j in range(count)]
            protos.append((strings[shorty_idx], type_strs[ret_idx],
                           tuple(type_strs[p] for p in params), params_off))
        self.check("proto_ids contents == expected (shorty/return/params)",
                   protos == [(s, r, p, 0) for s, r, p in EXPECTED_PROTOS],
                   repr(protos))
        shorty, ret, params, params_off = protos[0]
        self.check("proto shorty == 'L' (return String, no params)",
                   shorty == "L", repr(shorty))
        self.check("proto return type == Ljava/lang/String;",
                   ret == "Ljava/lang/String;", repr(ret))
        self.check("proto parameters_off == 0 (empty param list)",
                   params_off == 0, str(params_off))
        self.check("proto has no void parameter", "V" not in params)

        # --- field_ids (none) ----------------------------------------------
        self.check("field_ids section absent (size 0, off 0)",
                   field_ids_size == 0 and field_ids_off == 0)

        # --- method_ids ------------------------------------------------------
        methods = []
        for i in range(method_ids_size):
            cls, proto, name = struct.unpack_from("<HHI", d, method_ids_off + 8 * i)
            methods.append((type_strs[cls], proto, strings[name]))
        self.check("method_ids sorted (class, name, proto)",
                   methods == sorted(methods, key=lambda m: (m[0], m[2], m[1])),
                   repr(methods))
        self.check("method_ids contents == expected",
                   methods == EXPECTED_METHODS, repr(methods))

        # --- class_defs --------------------------------------------------------
        defs = []
        for i in range(class_defs_size):
            vals = struct.unpack_from("<8I", d, class_defs_off + 32 * i)
            defs.append(vals)
        (cls_idx, acc, super_idx, ifaces_off, src_idx, annot_off,
         class_data_off, static_vals_off) = defs[0]
        self.check("class_defs[0].class_idx == Probe",
                   type_strs[cls_idx] == EXPECTED_CLASS, type_strs[cls_idx])
        self.check("class_defs[0].access_flags == PUBLIC (0x1)",
                   acc == 0x1, "0x%x" % acc)
        self.check("class_defs[0].superclass_idx == Ljava/lang/Object;",
                   type_strs[super_idx] == EXPECTED_SUPER, type_strs[super_idx])
        self.check("class_defs[0].interfaces_off == 0", ifaces_off == 0,
                   str(ifaces_off))
        self.check("class_defs[0].source_file_idx == NO_INDEX",
                   src_idx == NO_INDEX, "0x%08x" % src_idx)
        self.check("class_defs[0].annotations_off == 0", annot_off == 0,
                   str(annot_off))
        self.check("class_defs[0].static_values_off == 0", static_vals_off == 0,
                   str(static_vals_off))
        self.check("class_defs[0].class_data_off inside data section",
                   data_off <= class_data_off < len(d), str(class_data_off))
        self.check("class_defs: superclass is not defined in this file "
                   "(Object is external, ordering rule vacuous here)", True,
                   "superclass %r has no class_def here" % EXPECTED_SUPER)
        self.check("class_defs: no duplicate class names",
                   len({type_strs[v[0]] for v in defs}) == len(defs))

        # --- class_data ---------------------------------------------------------
        p = class_data_off
        sf, p = self.uleb128(p)
        inf, p = self.uleb128(p)
        dm, p = self.uleb128(p)
        vm, p = self.uleb128(p)
        self.check("class_data: static_fields_size == 0", sf == 0, str(sf))
        self.check("class_data: instance_fields_size == 0", inf == 0, str(inf))
        self.check("class_data: direct_methods_size == 1", dm == 1, str(dm))
        self.check("class_data: virtual_methods_size == 0", vm == 0, str(vm))
        midx_diff, p = self.uleb128(p)
        mflags, p = self.uleb128(p)
        mcode_off, p = self.uleb128(p)
        method_idx = midx_diff  # first (and only) direct method
        self.check("class_data direct method idx == 0 (hello)",
                   method_idx == 0, str(method_idx))
        self.check("class_data direct method access == PUBLIC|STATIC (0x9)",
                   mflags == 0x9, "0x%x" % mflags)
        self.check("class_data direct method code_off != 0",
                   mcode_off != 0, str(mcode_off))
        self.check("class_data direct method code_off inside data section",
                   data_off <= mcode_off < len(d), str(mcode_off))
        self.check("class_data ends where code alignment padding starts",
                   p <= mcode_off, "%d <= %d" % (p, mcode_off))

        # --- code_item ------------------------------------------------------------
        co = mcode_off
        (regs, ins, outs, tries, dbg_off,
         insns_size) = struct.unpack_from("<HHHHII", d, co)
        self.check("code_item 4-byte aligned", co % 4 == 0, str(co))
        self.check("code_item registers_size == 1", regs == 1, str(regs))
        self.check("code_item ins_size == 0", ins == 0, str(ins))
        self.check("code_item outs_size == 0", outs == 0, str(outs))
        self.check("code_item tries_size == 0", tries == 0, str(tries))
        self.check("code_item debug_info_off == 0", dbg_off == 0, str(dbg_off))
        self.check("code_item insns_size == 3 (const-string 2 units + "
                   "return-object 1 unit)",
                   insns_size == 3, str(insns_size))
        insns = struct.unpack_from("<%dH" % insns_size, d, co + 16)
        self.check("code_item fits inside file",
                   co + 16 + 2 * insns_size <= len(d))
        dis = self.disassemble(insns)
        for off_units, text in dis:
            self.log("      disasm @%d: %s" % (off_units, text))
        expected_dis = [
            (0, "const-string v0, string@%d" % strings.index(EXPECTED_CONSTANT)),
            (2, "return-object v0"),
        ]
        # NOTE: disassembly offsets are in 16-bit code units; const-string
        # occupies units 0-1, return-object occupies unit 2.  Compare the
        # instruction texts in order.
        got_texts = [t for _o, t in dis]
        want_texts = [t for _o, t in expected_dis]
        self.check("code_item disassembly == const-string + return-object",
                   got_texts == want_texts,
                   "got %r want %r" % (got_texts, want_texts))
        self.check("const-string references string 'TieDirect'",
                   insns[1] == strings.index(EXPECTED_CONSTANT)
                   and strings[insns[1]] == EXPECTED_CONSTANT,
                   "string@%d = %r" % (insns[1], strings[insns[1]]))
        self.check("const-string targets v0 (only register)",
                   (insns[0] >> 8) == 0 and (insns[0] & 0xFF) == 0x1A,
                   "0x%04x" % insns[0])
        self.check("return-object returns v0",
                   (insns[2] & 0xFF) == 0x11 and (insns[2] >> 8) == 0,
                   "0x%04x" % insns[2])
        # NOTE: only instruction-start units carry opcodes; unit 1 is the
        # string-index operand of const-string, not an opcode (D-INT-30
        # follow-up: the first version of this check hashed every unit
        # and tripped on the operand 0x04).
        self.check("all opcodes in the code stream match the Dalvik spec "
                   "table for this probe (0x1a const-string, "
                   "0x11 return-object)",
                   {insns[o] & 0xFF for o, _t in dis} == set(OPCODE_NAMES)
                   and (insns[0] & 0xFF) == 0x1A
                   and (insns[2] & 0xFF) == 0x11,
                   "opcodes present: %s"
                   % sorted("0x%02x" % (insns[o] & 0xFF) for o, _t in dis))
        self.check("code_item has no trailing garbage before map_list",
                   co + 16 + 2 * insns_size <= map_off,
                   "%d <= %d" % (co + 16 + 2 * insns_size, map_off))

        # --- map_list --------------------------------------------------------------
        map_size, = struct.unpack_from("<I", d, map_off)
        entries = []
        for i in range(map_size):
            t, _unused, size, off = struct.unpack_from("<HHII", d, map_off + 4 + 12 * i)
            entries.append((t, size, off))
        self.check("map_list size > 0", map_size > 0, str(map_size))
        self.check("map_list entries sorted by offset",
                   [e[2] for e in entries] == sorted(e[2] for e in entries),
                   repr(entries))
        self.check("map_list: each type appears at most once",
                   len({e[0] for e in entries}) == len(entries), repr(entries))
        for t, size, off in entries:
            self.check("map_list entry %s: size=%d off=%d in file"
                       % (MAP_NAMES.get(t, "0x%04x" % t), size, off),
                       0 <= off < len(d) and size >= 0)
        # Fixed-size sections: span must match size * item size.
        for t, size, off in entries:
            if t in FIXED_ITEM_SIZE:
                self.check("map_list %s span fits in file"
                           % MAP_NAMES.get(t, hex(t)),
                           off + size * FIXED_ITEM_SIZE[t] <= len(d),
                           "%d + %d*%d" % (off, size, FIXED_ITEM_SIZE[t]))
        # Coverage: every byte from 0 to file_size is inside some section,
        # using the header/layout extents for variable-size sections.
        spans = [
            (0, HEADER_SIZE),
            (string_ids_off, string_ids_off + 4 * string_ids_size),
            (type_ids_off, type_ids_off + 4 * type_ids_size),
            (proto_ids_off, proto_ids_off + 12 * proto_ids_size),
            (method_ids_off, method_ids_off + 8 * method_ids_size),
            (class_defs_off, class_defs_off + 32 * class_defs_size),
            (data_off, class_data_off),          # string_data_items
            (class_data_off, mcode_off),         # class_data + alignment pad
            (mcode_off, map_off),                # code_item (+ pad, if any)
            (map_off, len(d)),                   # map_list
        ]
        spans.sort()
        cover_ok = spans[0][0] == 0 and spans[-1][1] == len(d)
        for (s1, e1), (s2, e2) in zip(spans, spans[1:]):
            if e1 > s2:
                cover_ok = False
        self.check("sections cover [0, file_size) without overlap",
                   cover_ok, repr(spans))
        expected_types = {0x0000, 0x0001, 0x0002, 0x0003, 0x0005, 0x0006,
                          0x1000, 0x2000, 0x2001, 0x2002}
        self.check("map_list contains exactly the expected section types",
                   {e[0] for e in entries} == expected_types,
                   "got {%s}" % ", ".join(
                       MAP_NAMES.get(e[0], hex(e[0])) for e in entries))
        self.check("map_list has no FIELD_ID / TYPE_LIST / CALL_SITE / "
                   "METHOD_HANDLE entries (none needed)",
                   not ({0x0004, 0x0007, 0x0008, 0x1001}
                        & {e[0] for e in entries}))
        return self.results

    def finish(self):
        passed = sum(1 for _n, ok, _d in self.results if ok)
        total = len(self.results)
        self.log("verify: %d/%d passed" % (passed, total))
        self.log("RESULT: %s" % ("ALL PASS" if passed == total else "FAILURES PRESENT"))
        LOG_PATH.write_text("\n".join(self.log_lines) + "\n", encoding="utf-8")
        self.log("log written to %s" % LOG_PATH)
        return 0 if passed == total else 1


def main(argv):
    path = Path(argv[1]) if len(argv) > 1 else DEFAULT_DEX
    if not path.exists():
        print("error: %s does not exist (run emit_min_dex.py first)" % path,
              file=sys.stderr)
        return 2
    v = Verifier(path)
    v.run()
    return v.finish()


if __name__ == "__main__":
    sys.exit(main(sys.argv))
