#!/usr/bin/env python3
"""TieDirect Stage 0 probe P0-3: minimal DEX emitter.

Emits a dex 038 file containing exactly one class:

    public class com.tiedirect.probe.Probe extends java.lang.Object {
        public static String hello() { return "TieDirect"; }
    }

Standard library only (struct / zlib / hashlib).  The emitter performs a
built-in self-check on the assembled bytes *before* writing the file: if any
check fails it aborts without writing anything (fail-closed, per the design
doc §0.5 / §5.3).

Layout (offsets are computed, not hard-coded):

    header (112) -> string_ids -> type_ids -> proto_ids -> method_ids
    -> class_defs -> data (string_data_items, class_data_item, code_item)
    -> map_list

Sections deliberately absent (size 0 / offset 0): field_ids (no fields),
call_site_ids / method_handles (no invoke-custom / invoke-polymorphic),
annotations, static_values, debug_info (debug_info_off = 0), link_data.
The map_list only lists sections with size > 0 (plus HEADER_ITEM and
MAP_LIST itself); a zero-size section has no map entry, because its offset
would be 0 and would overlap the header.
"""

import hashlib
import struct
import sys
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
OUT_PATH = HERE / "classes.dex"
LOG_PATH = HERE / "emit.log"

# ---------------------------------------------------------------- constants
MAGIC = b"dex\n038\x00"
HEADER_SIZE = 112
ENDIAN_TAG = 0x12345678
NO_INDEX = 0xFFFFFFFF

ACC_PUBLIC = 0x1
ACC_STATIC = 0x8

# map_item type codes (DEX format spec)
MAP_HEADER_ITEM = 0x0000
MAP_STRING_ID_ITEM = 0x0001
MAP_TYPE_ID_ITEM = 0x0002
MAP_PROTO_ID_ITEM = 0x0003
MAP_FIELD_ID_ITEM = 0x0004
MAP_METHOD_ID_ITEM = 0x0005
MAP_CLASS_DEF_ITEM = 0x0006
MAP_MAP_LIST = 0x1000
MAP_TYPE_LIST = 0x1001
MAP_CLASS_DATA_ITEM = 0x2000
MAP_CODE_ITEM = 0x2001
MAP_STRING_DATA_ITEM = 0x2002

# Dalvik opcodes used by hello() (DEX format spec, "Instruction Formats").
# Return opcodes: 0x0e return-void, 0x0f return, 0x10 return-wide,
# 0x11 return-object.  D-INT-30: this table previously said 0x0e was
# return-object; ART's verifier rejected the DEX for it
# ("[0x2] return-void not expected") while the self-check and the
# independent verifier shared the same wrong table, so the bad DEX
# passed 75/75 + 97/97.
OP_CONST_STRING = 0x1A   # format 21c
OP_RETURN_VOID = 0x0E    # format 10x (not used by hello(); listed so the
                         # 0x0e value is visibly bound to the right name)
OP_RETURN_OBJECT = 0x11  # format 11x

CLASS_DESCRIPTOR = "Lcom/tiedirect/probe/Probe;"
SUPER_DESCRIPTOR = "Ljava/lang/Object;"
STRING_DESCRIPTOR = "Ljava/lang/String;"
METHOD_NAME = "hello"
CONSTANT_STRING = "TieDirect"
SHORTY = "L"  # return type String (reference) collapsed to 'L', no params

# ---------------------------------------------------------------- encoding
def uleb128(value):
    """Encode a non-negative integer as unsigned LEB128."""
    if value < 0:
        raise ValueError("uleb128 of negative value %d" % value)
    out = bytearray()
    while True:
        b = value & 0x7F
        value >>= 7
        if value:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def utf16_code_units(s):
    """Return the list of UTF-16 code units (ints) of a Python str."""
    raw = s.encode("utf-16-be")
    return [struct.unpack_from(">H", raw, i)[0] for i in range(0, len(raw), 2)]


def mutf8_encode(s):
    """Encode a str as Modified UTF-8 (DEX string_data_item payload).

    Differences from UTF-8: U+0000 is encoded as 0xC0 0x80, and code points
    above U+FFFF are encoded as a UTF-16 surrogate pair, each half as a
    3-byte sequence.  All strings in this probe are ASCII, so this is the
    same as UTF-8 here, but the encoder is written generally.
    """
    out = bytearray()
    for ch in s:
        cp = ord(ch)
        if cp == 0:
            out += b"\xc0\x80"
        elif cp < 0x80:
            out.append(cp)
        elif cp < 0x800:
            out.append(0xC0 | (cp >> 6))
            out.append(0x80 | (cp & 0x3F))
        elif cp < 0x10000:
            out.append(0xE0 | (cp >> 12))
            out.append(0x80 | ((cp >> 6) & 0x3F))
            out.append(0x80 | (cp & 0x3F))
        else:
            cp -= 0x10000
            for half in (0xD800 | (cp >> 10), 0xDC00 | (cp & 0x3FF)):
                out.append(0xE0 | (half >> 12))
                out.append(0x80 | ((half >> 6) & 0x3F))
                out.append(0x80 | (half & 0x3F))
    return bytes(out)


def align4(n):
    return (n + 3) & ~3

# ------------------------------------------------------------------- model
def build_model():
    """Assemble the logical DEX model (ids, proto, method, class, code)."""
    # --- string_ids: sorted by UTF-16 code point value, no duplicates.
    strings = sorted(
        {SHORTY, CLASS_DESCRIPTOR, SUPER_DESCRIPTOR, STRING_DESCRIPTOR,
         CONSTANT_STRING, METHOD_NAME},
        key=utf16_code_units,
    )
    string_idx = {s: i for i, s in enumerate(strings)}

    # --- type_ids: sorted by string_id index, no duplicates.
    type_descriptors = sorted(
        {CLASS_DESCRIPTOR, SUPER_DESCRIPTOR, STRING_DESCRIPTOR},
        key=lambda d: string_idx[d],
    )
    type_idx = {d: i for i, d in enumerate(type_descriptors)}

    # --- proto_ids: one proto, ()Ljava/lang/String;, shorty "L".
    # Sorted by return type_idx, then parameter list lexicographically.
    protos = [(string_idx[SHORTY], type_idx[STRING_DESCRIPTOR], ())]
    protos.sort(key=lambda p: (p[1], p[2]))

    # --- method_ids: sorted by class_idx, name_idx, proto_idx.
    methods = [(type_idx[CLASS_DESCRIPTOR], 0, string_idx[METHOD_NAME])]
    methods.sort(key=lambda m: (m[0], m[2], m[1]))

    # --- class def: public Probe extends Object, no interfaces, no fields,
    # one direct (static) method hello(), no source file, no annotations,
    # no static values.
    class_def = {
        "class_idx": type_idx[CLASS_DESCRIPTOR],
        "access_flags": ACC_PUBLIC,
        "superclass_idx": type_idx[SUPER_DESCRIPTOR],
        "interfaces_off": 0,
        "source_file_idx": NO_INDEX,
        "annotations_off": 0,
        "static_values_off": 0,
    }

    # --- code_item for hello(): const-string v0, "TieDirect"; return-object v0
    # format 21c: [opcode | AA] [BBBB]  (AA = register, BBBB = string idx)
    # format 11x: [opcode | AA]
    insns = [
        (OP_CONST_STRING << 0) | (0 << 8),   # unit 0: opcode 0x1a, v0
        string_idx[CONSTANT_STRING],          # unit 1: string idx
        (OP_RETURN_OBJECT << 0) | (0 << 8),  # unit 2: opcode 0x11, v0
    ]
    code = {
        "registers_size": 1,   # v0 holds the returned reference
        "ins_size": 0,         # static method, no parameters, no 'this'
        "outs_size": 0,        # no outgoing calls
        "tries_size": 0,
        "debug_info_off": 0,   # no debug info in this probe
        "insns": insns,
    }
    return {
        "strings": strings,
        "string_idx": string_idx,
        "types": type_descriptors,
        "type_idx": type_idx,
        "protos": protos,
        "methods": methods,
        "class_def": class_def,
        "code": code,
    }

# ------------------------------------------------------------------ layout
def build_bytes(model):
    """Lay out the sections and return the complete DEX file bytes."""
    strings = model["strings"]
    types = model["types"]
    protos = model["protos"]
    methods = model["methods"]
    class_def = model["class_def"]
    code = model["code"]

    # --- string_data_items (data section, in string_ids order)
    string_data = b"".join(
        uleb128(len(utf16_code_units(s))) + mutf8_encode(s) + b"\x00"
        for s in strings
    )

    # --- id tables (fixed-size records)
    string_ids = b"".join(struct.pack("<I", 0) for _ in strings)  # patched below
    type_ids = b"".join(struct.pack("<I", model["string_idx"][d]) for d in types)
    proto_ids = b"".join(
        struct.pack("<III", shorty, ret, 0) for shorty, ret, _params in protos
    )
    method_ids = b"".join(
        struct.pack("<HHI", cls, proto, name) for cls, proto, name in methods
    )

    # --- fixed offsets of the id tables and class_defs
    off = HEADER_SIZE
    string_ids_off = off; off += 4 * len(strings)
    type_ids_off = off; off += 4 * len(types)
    proto_ids_off = off; off += 12 * len(protos)
    field_ids_off = 0  # no fields
    method_ids_off = off; off += 8 * len(methods)
    class_defs_off = off; off += 32  # one class_def
    data_off = off

    # --- data section: string_data, then class_data, then code (4-aligned),
    # then map_list (4-aligned).  code_off appears inside class_data as a
    # uleb128, so iterate the fixed point until the layout is stable.
    code_off = 0
    for _ in range(8):
        class_data = (
            uleb128(0)  # static_fields_size
            + uleb128(0)  # instance_fields_size
            + uleb128(1)  # direct_methods_size
            + uleb128(0)  # virtual_methods_size
            + uleb128(0)  # method_idx_diff (method 0)
            + uleb128(ACC_PUBLIC | ACC_STATIC)  # access_flags 0x9
            + uleb128(code_off)  # code_off
        )
        class_data_off = data_off + len(string_data)
        new_code_off = align4(class_data_off + len(class_data))
        if new_code_off == code_off:
            break
        code_off = new_code_off
    else:
        raise RuntimeError("code_off layout did not converge")

    insns_bytes = b"".join(struct.pack("<H", u) for u in code["insns"])
    code_item = struct.pack(
        "<HHHHII",
        code["registers_size"], code["ins_size"], code["outs_size"],
        code["tries_size"], code["debug_info_off"], len(code["insns"]),
    ) + insns_bytes
    code_item_len = len(code_item)
    map_off = align4(code_off + code_item_len)

    # --- map_list: one entry per non-empty section, sorted by offset.
    map_entries = [
        (MAP_HEADER_ITEM, 1, 0),
        (MAP_STRING_ID_ITEM, len(strings), string_ids_off),
        (MAP_TYPE_ID_ITEM, len(types), type_ids_off),
        (MAP_PROTO_ID_ITEM, len(protos), proto_ids_off),
        (MAP_METHOD_ID_ITEM, len(methods), method_ids_off),
        (MAP_CLASS_DEF_ITEM, 1, class_defs_off),
        (MAP_STRING_DATA_ITEM, len(strings), data_off),
        (MAP_CLASS_DATA_ITEM, 1, class_data_off),
        (MAP_CODE_ITEM, 1, code_off),
        (MAP_MAP_LIST, 1, map_off),
    ]
    map_entries.sort(key=lambda e: e[2])
    map_list = struct.pack("<I", len(map_entries)) + b"".join(
        struct.pack("<HHII", t, 0, n, o) for t, n, o in map_entries
    )
    file_size = map_off + len(map_list)

    # --- string_ids offsets (now known: data_off + running position)
    pos = data_off
    string_data_offs = []
    for s in strings:
        string_data_offs.append(pos)
        pos += len(uleb128(len(utf16_code_units(s)))) + len(mutf8_encode(s)) + 1
    string_ids = b"".join(struct.pack("<I", o) for o in string_data_offs)

    # --- class_def (32 bytes), with class_data_off patched in
    class_def_bytes = struct.pack(
        "<IIIIIIII",
        class_def["class_idx"], class_def["access_flags"],
        class_def["superclass_idx"], class_def["interfaces_off"],
        class_def["source_file_idx"], class_def["annotations_off"],
        class_data_off, class_def["static_values_off"],
    )

    # --- assemble the file with placeholder checksum/signature
    buf = bytearray(file_size)
    buf[0:8] = MAGIC
    # checksum (4) and signature (20) left zero for now; patched below.
    struct.pack_into(
        "<IIIIIIII",
        buf, 32,
        file_size, HEADER_SIZE, ENDIAN_TAG,
        0, 0,            # link_size, link_off
        map_off,
        len(strings), string_ids_off,
    )
    struct.pack_into(
        "<IIIIIIIIIIII",
        buf, 64,
        len(types), type_ids_off,
        len(protos), proto_ids_off,
        0, field_ids_off,          # field_ids_size, field_ids_off
        len(methods), method_ids_off,
        1, class_defs_off,         # class_defs_size, class_defs_off
        file_size - data_off, data_off,  # data_size, data_off
    )
    buf[string_ids_off:string_ids_off + len(string_ids)] = string_ids
    buf[type_ids_off:type_ids_off + len(type_ids)] = type_ids
    buf[proto_ids_off:proto_ids_off + len(proto_ids)] = proto_ids
    buf[method_ids_off:method_ids_off + len(method_ids)] = method_ids
    buf[class_defs_off:class_defs_off + 32] = class_def_bytes
    buf[data_off:data_off + len(string_data)] = string_data
    buf[class_data_off:class_data_off + len(class_data)] = class_data
    buf[code_off:code_off + code_item_len] = code_item
    buf[map_off:map_off + len(map_list)] = map_list

    # --- signature: SHA-1 of everything after magic/checksum/signature.
    signature = hashlib.sha1(bytes(buf[32:])).digest()
    buf[12:32] = signature
    # --- checksum: Adler-32 of everything after magic/checksum.
    checksum = zlib.adler32(bytes(buf[12:])) & 0xFFFFFFFF
    struct.pack_into("<I", buf, 8, checksum)

    return bytes(buf), {
        "file_size": file_size,
        "map_off": map_off,
        "string_ids_off": string_ids_off,
        "type_ids_off": type_ids_off,
        "proto_ids_off": proto_ids_off,
        "method_ids_off": method_ids_off,
        "class_defs_off": class_defs_off,
        "data_off": data_off,
        "class_data_off": class_data_off,
        "code_off": code_off,
        "string_data_offs": string_data_offs,
        "map_entries": map_entries,
    }

# ------------------------------------------------------------ self-check
class CheckFailure(Exception):
    pass


def self_check(data, model, layout):
    """Verify the assembled bytes in memory.  Returns a list of (name, ok, detail)."""
    results = []

    def check(name, ok, detail=""):
        results.append((name, bool(ok), detail))
        if not ok:
            raise CheckFailure("%s: %s" % (name, detail))

    # --- header
    check("magic == dex\\n038\\0", data[0:8] == MAGIC, repr(data[0:8]))
    (file_size, header_size, endian_tag, link_size, link_off, map_off,
     string_ids_size, string_ids_off, type_ids_size, type_ids_off,
     proto_ids_size, proto_ids_off, field_ids_size, field_ids_off,
     method_ids_size, method_ids_off, class_defs_size, class_defs_off,
     data_size, data_off) = struct.unpack_from("<20I", data, 32)
    check("file_size matches len(data)", file_size == len(data),
          "%d vs %d" % (file_size, len(data)))
    check("header_size == 112", header_size == 112, str(header_size))
    check("endian_tag == 0x12345678", endian_tag == ENDIAN_TAG, hex(endian_tag))
    check("link_size == 0 and link_off == 0", link_size == 0 and link_off == 0)
    check("map_off != 0", map_off != 0, str(map_off))

    # --- checksum / signature
    stored_checksum, = struct.unpack_from("<I", data, 8)
    check("checksum == Adler-32(data[12:])",
          stored_checksum == (zlib.adler32(data[12:]) & 0xFFFFFFFF),
          "stored=%08x computed=%08x" % (
              stored_checksum, zlib.adler32(data[12:]) & 0xFFFFFFFF))
    stored_sig = data[12:32]
    check("signature == SHA-1(data[32:])",
          stored_sig == hashlib.sha1(data[32:]).digest(),
          "stored=%s computed=%s" % (
              stored_sig.hex(), hashlib.sha1(data[32:]).hexdigest()))

    # --- string_ids: sorted by UTF-16 code points, no duplicates
    def read_uleb128(buf, pos):
        result = 0
        shift = 0
        while True:
            b = buf[pos]; pos += 1
            result |= (b & 0x7F) << shift
            if not (b & 0x80):
                return result, pos
            shift += 7

    strings = []
    prev_units = None
    for i in range(string_ids_size):
        off, = struct.unpack_from("<I", data, string_ids_off + 4 * i)
        check("string_data_off[%d] inside file" % i, data_off <= off < len(data))
        utf16_size, p = read_uleb128(data, off)
        end = data.index(b"\x00", p)
        raw = data[p:end]
        s = raw.decode("utf-8")  # probe strings are ASCII; MUTF-8 == UTF-8 here
        check("string_data utf16_size matches[%d]" % i,
              len(utf16_code_units(s)) == utf16_size, s)
        units = utf16_code_units(s)
        if prev_units is not None:
            check("string_ids sorted, no duplicates [%d]" % i, prev_units < units,
                  "%r vs %r" % (strings[-1], s))
        prev_units = units
        strings.append(s)
    check("string_ids contents as expected", strings == model["strings"],
          repr(strings))

    # --- type_ids: sorted by string_id index, no duplicates
    type_string_idxs = [struct.unpack_from("<I", data, type_ids_off + 4 * i)[0]
                        for i in range(type_ids_size)]
    check("type_ids sorted by string idx, no duplicates",
          type_string_idxs == sorted(type_string_idxs)
          and len(set(type_string_idxs)) == len(type_string_idxs),
          repr(type_string_idxs))
    check("type_ids descriptors as expected",
          [strings[i] for i in type_string_idxs] == model["types"])

    # --- proto_ids: sorted by return type, then parameter list
    protos = []
    for i in range(proto_ids_size):
        shorty_idx, ret_idx, params_off = struct.unpack_from(
            "<III", data, proto_ids_off + 12 * i)
        protos.append((shorty_idx, ret_idx, params_off))
    check("proto_ids sorted (return type, params)",
          protos == sorted(protos, key=lambda p: (p[1], p[2])),
          repr(protos))
    check("proto_ids as expected",
          [(s, r) for s, r, _ in protos] ==
          [(p[0], p[1]) for p in model["protos"]])
    check("proto shorty == 'L'",
          strings[protos[0][0]] == SHORTY, strings[protos[0][0]])
    check("proto parameters_off == 0 (no params)", protos[0][2] == 0)
    check("proto return type is Ljava/lang/String;",
          strings[type_string_idxs[protos[0][1]]] == STRING_DESCRIPTOR)

    # --- field_ids: none in this probe
    check("field_ids_size == 0", field_ids_size == 0)

    # --- method_ids: sorted by class, name, proto; no duplicates
    methods = []
    for i in range(method_ids_size):
        cls, proto, name = struct.unpack_from("<HHI", data, method_ids_off + 8 * i)
        methods.append((cls, proto, name))
    check("method_ids sorted (class, name, proto), no duplicates",
          methods == sorted(methods, key=lambda m: (m[0], m[2], m[1]))
          and len(set(methods)) == len(methods), repr(methods))
    check("method_ids as expected",
          methods == [(m[0], m[1], m[2]) for m in model["methods"]],
          repr(methods))
    check("method name == 'hello'",
          strings[methods[0][2]] == METHOD_NAME)
    check("method class == Probe",
          strings[type_string_idxs[methods[0][0]]] == CLASS_DESCRIPTOR)

    # --- class_defs: superclass before subclass, no duplicate class names
    defs = []
    for i in range(class_defs_size):
        vals = struct.unpack_from("<8I", data, class_defs_off + 32 * i)
        defs.append(vals)
    class_names = [strings[type_string_idxs[d[0]]] for d in defs]
    check("class_defs: no duplicate class names",
          len(set(class_names)) == len(class_names), repr(class_names))
    order = {name: i for i, name in enumerate(class_names)}
    for d in defs:
        if d[2] != NO_INDEX:  # superclass_idx
            super_name = strings[type_string_idxs[d[2]]]
            if super_name in order:
                check("class_defs: superclass before subclass",
                      order[super_name] < order[strings[type_string_idxs[d[0]]]],
                      "%s before %s" % (super_name, strings[type_string_idxs[d[0]]]))
    check("class_def access_flags == PUBLIC",
          defs[0][1] == ACC_PUBLIC, hex(defs[0][1]))
    check("class_def superclass == Ljava/lang/Object;",
          strings[type_string_idxs[defs[0][2]]] == SUPER_DESCRIPTOR)
    check("class_def source_file_idx == NO_INDEX", defs[0][4] == NO_INDEX)
    check("class_def annotations_off == 0", defs[0][5] == 0)
    check("class_def static_values_off == 0", defs[0][7] == 0)
    check("class_def class_data_off == layout",
          defs[0][6] == layout["class_data_off"])

    # --- class_data: 1 direct method, access 0x9, code_off points at code_item
    cdo = defs[0][6]
    p = cdo
    sf, p = read_uleb128(data, p)
    inf, p = read_uleb128(data, p)
    dm, p = read_uleb128(data, p)
    vm, p = read_uleb128(data, p)
    check("class_data counts (0 static, 0 instance, 1 direct, 0 virtual)",
          (sf, inf, dm, vm) == (0, 0, 1, 0), str((sf, inf, dm, vm)))
    midx_diff, p = read_uleb128(data, p)
    mflags, p = read_uleb128(data, p)
    mcode_off, p = read_uleb128(data, p)
    check("direct method idx diff == 0", midx_diff == 0)
    check("direct method access == PUBLIC|STATIC (0x9)",
          mflags == (ACC_PUBLIC | ACC_STATIC), hex(mflags))
    check("class_data code_off == layout code_off",
          mcode_off == layout["code_off"], str(mcode_off))

    # --- code_item: register counts and instruction encoding self-consistent
    co = mcode_off
    regs, ins, outs, tries, dbg, insns_size = struct.unpack_from("<HHHHII", data, co)
    check("code_item registers_size == 1", regs == 1, str(regs))
    check("code_item ins_size == 0 (static, no params)", ins == 0, str(ins))
    check("code_item outs_size == 0", outs == 0, str(outs))
    check("code_item tries_size == 0", tries == 0, str(tries))
    check("code_item debug_info_off == 0", dbg == 0, str(dbg))
    check("code_item insns_size == 3 (const-string takes 2 units, "
          "return-object 1)", insns_size == 3, str(insns_size))
    check("code_item 4-byte aligned", co % 4 == 0, str(co))
    u0, u1, u2 = struct.unpack_from("<HHH", data, co + 16)
    check("insn[0] const-string v0 (21c, opcode 0x1a, reg 0)",
          (u0 & 0xFF) == OP_CONST_STRING and (u0 >> 8) == 0, hex(u0))
    check("insn[1] const-string string idx == 'TieDirect'",
          u1 == model["string_idx"][CONSTANT_STRING]
          and strings[u1] == CONSTANT_STRING, str(u1))
    check("insn[2] return-object v0 (11x, opcode 0x11, reg 0)",
          (u2 & 0xFF) == OP_RETURN_OBJECT and (u2 >> 8) == 0, hex(u2))
    check("all opcodes in the code stream are the Dalvik spec values for "
          "this probe (0x1a const-string, 0x11 return-object)",
          {(u0 & 0xFF), (u2 & 0xFF)} == {OP_CONST_STRING, OP_RETURN_OBJECT},
          "got {0x%02x, 0x%02x}" % (u0 & 0xFF, u2 & 0xFF))
    check("code_item ends inside file", co + 16 + 2 * insns_size <= len(data))

    # --- map_list: non-zero off, entries sorted by offset, non-overlapping,
    # each type at most once.  Variable-size sections (string_data,
    # class_data, code) have no fixed item size, so their extents are taken
    # from the header/layout (next section start), not from size * item_size.
    check("map_off matches header", map_off == layout["map_off"], str(map_off))
    map_size, = struct.unpack_from("<I", data, map_off)
    entries = []
    for i in range(map_size):
        t, _unused, size, off = struct.unpack_from("<HHII", data, map_off + 4 + 12 * i)
        entries.append((t, size, off))
    check("map_list entries sorted by offset",
          [e[2] for e in entries] == sorted(e[2] for e in entries),
          repr(entries))
    check("map_list: each type at most once",
          len({e[0] for e in entries}) == len(entries), repr(entries))
    # Expected sections: (type, size, off, end).  Ends abut the next section
    # (padding bytes between class_data/code are counted in the earlier span).
    expected_spans = [
        (MAP_HEADER_ITEM, 1, 0, HEADER_SIZE),
        (MAP_STRING_ID_ITEM, string_ids_size, string_ids_off,
         string_ids_off + 4 * string_ids_size),
        (MAP_TYPE_ID_ITEM, type_ids_size, type_ids_off,
         type_ids_off + 4 * type_ids_size),
        (MAP_PROTO_ID_ITEM, proto_ids_size, proto_ids_off,
         proto_ids_off + 12 * proto_ids_size),
        (MAP_METHOD_ID_ITEM, method_ids_size, method_ids_off,
         method_ids_off + 8 * method_ids_size),
        (MAP_CLASS_DEF_ITEM, class_defs_size, class_defs_off,
         class_defs_off + 32 * class_defs_size),
        (MAP_STRING_DATA_ITEM, string_ids_size, data_off,
         layout["class_data_off"]),
        (MAP_CLASS_DATA_ITEM, 1, layout["class_data_off"], layout["code_off"]),
        (MAP_CODE_ITEM, 1, layout["code_off"], map_off),
        (MAP_MAP_LIST, 1, map_off, len(data)),
    ]
    check("map_list entries match expected sections (type/size/off)",
          sorted((t, n, o) for t, n, o, _e in expected_spans)
          == sorted(entries),
          "expected=%r actual=%r" % (sorted(expected_spans), sorted(entries)))
    spans = sorted((o, e) for _t, _n, o, e in expected_spans)
    for (s1, e1), (s2, e2) in zip(spans, spans[1:]):
        check("map_list: sections do not overlap", e1 <= s2,
              "%r vs %r" % ((s1, e1), (s2, e2)))
    check("map_list covers the whole file (first off 0, last end == file_size)",
          spans[0][0] == 0 and spans[-1][1] == len(data),
          repr(spans))
    check("map_list entry count as expected", map_size == len(layout["map_entries"]),
          str(map_size))
    return results

# --------------------------------------------------------------------- main
def main():
    log_lines = []
    def log(msg):
        print(msg)
        log_lines.append(msg)

    log("W0 minimal DEX emitter (038, from P0-3) (dex 038)")
    log("class: %s  method: public static String hello() -> \"TieDirect\"" % CLASS_DESCRIPTOR)
    model = build_model()
    data, layout = build_bytes(model)
    log("assembled %d bytes in memory (map_off=%d, code_off=%d)"
        % (len(data), layout["map_off"], layout["code_off"]))

    try:
        results = self_check(data, model, layout)
    except CheckFailure as exc:
        log("SELF-CHECK FAILED: %s" % exc)
        LOG_PATH.write_text("\n".join(log_lines) + "\n", encoding="utf-8")
        print("self-check failed; NOT writing %s" % OUT_PATH, file=sys.stderr)
        return 1

    log("self-check: %d/%d passed" % (
        sum(1 for _n, ok, _d in results if ok), len(results)))
    for name, ok, detail in results:
        log("  [PASS] %s%s" % (name, (" -- " + detail) if detail else ""))

    OUT_PATH.write_bytes(data)
    sha = hashlib.sha256(data).hexdigest()
    log("wrote %s (%d bytes, sha256=%s)" % (OUT_PATH, len(data), sha))
    LOG_PATH.write_text("\n".join(log_lines) + "\n", encoding="utf-8")
    log("log written to %s" % LOG_PATH)
    return 0


if __name__ == "__main__":
    sys.exit(main())
