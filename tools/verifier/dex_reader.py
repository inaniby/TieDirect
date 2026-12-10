"""DEX reader for the TieDirect independent verifier.

Written from scratch against the DEX format specification (Android source:
``libdexfile/dex_format.h`` and the published "Dalvik Executable format"
document). Own LEB128 / MUTF-8 decoding; own opcode table taken from the
spec's opcode definitions.

Independence (design §2.1, red lines I-1/I-2): no tiecc code is imported,
linked or called, and no table is copied from tiecc (in particular nothing
from ``src/backend-dex/dex_verify.cpp``). The check *criteria* of D1-D6 may
match ``dex_verify.cpp``'s TD-D-115口径 (design §4.3, §8) -- the code and
tables here are independent re-implementations.

Spec notes recorded while probing the real artifact (V-0):
- ``class_data_item`` index deltas (``field_idx_diff`` / ``method_idx_diff``)
  restart from 0 at the start of *each* of the four lists
  (static_fields / instance_fields / direct_methods / virtual_methods).
  Verified against ``dexdump`` on the V-0 probe DEX: virtual method #0 of
  ``TieDirectActivity`` is method 79 (``dispatchKeyEvent``); carrying the
  direct-method running index over would give 96+79=175, past
  ``method_ids_size`` (134), so the lists cannot share a running index.
- MUTF-8 string length (``utf16_size``) counts UTF-16 code units, not
  bytes; the byte length is found by scanning for the NUL terminator.
  U+0000 is encoded as ``0xC0 0x80``; supplementary characters are encoded
  as a UTF-16 surrogate pair, each surrogate as a 3-byte sequence (CESU-8).
"""
import hashlib
import struct
import zlib

# ---------------------------------------------------------------------------
# Constants from the DEX format specification.
# ---------------------------------------------------------------------------

DEX_MAGIC_PREFIX = b"dex\n"
# Known DEX versions (dex_format.h: kDexMagicVersion). tiecc emits 038.
DEX_VERSIONS = (b"035", b"036", b"037", b"038")
HEADER_SIZE = 112
ENDIAN_TAG = 0x12345678
NO_INDEX = 0xFFFFFFFF

# map_list item types (dex_format.h, kDexType*).
MAP_TYPE_HEADER_ITEM = 0x0000
MAP_TYPE_STRING_ID_ITEM = 0x0001
MAP_TYPE_TYPE_ID_ITEM = 0x0002
MAP_TYPE_PROTO_ID_ITEM = 0x0003
MAP_TYPE_FIELD_ID_ITEM = 0x0004
MAP_TYPE_METHOD_ID_ITEM = 0x0005
MAP_TYPE_CLASS_DEF_ITEM = 0x0006
MAP_TYPE_CALL_SITE_ID_ITEM = 0x0007
MAP_TYPE_METHOD_HANDLE_ITEM = 0x0008
MAP_TYPE_MAP_LIST = 0x1000
MAP_TYPE_TYPE_LIST = 0x1001
MAP_TYPE_ANNOTATION_SET_REF_LIST = 0x1002
MAP_TYPE_ANNOTATION_SET_ITEM = 0x1003
MAP_TYPE_CLASS_DATA_ITEM = 0x2000
MAP_TYPE_CODE_ITEM = 0x2001
MAP_TYPE_STRING_DATA_ITEM = 0x2002
MAP_TYPE_DEBUG_INFO_ITEM = 0x2003
MAP_TYPE_ANNOTATION_ITEM = 0x2004
MAP_TYPE_ENCODED_ARRAY_ITEM = 0x2005
MAP_TYPE_ANNOTATIONS_DIRECTORY_ITEM = 0x2006

MAP_TYPE_NAMES = {
    MAP_TYPE_HEADER_ITEM: "header",
    MAP_TYPE_STRING_ID_ITEM: "string_ids",
    MAP_TYPE_TYPE_ID_ITEM: "type_ids",
    MAP_TYPE_PROTO_ID_ITEM: "proto_ids",
    MAP_TYPE_FIELD_ID_ITEM: "field_ids",
    MAP_TYPE_METHOD_ID_ITEM: "method_ids",
    MAP_TYPE_CLASS_DEF_ITEM: "class_defs",
    MAP_TYPE_CALL_SITE_ID_ITEM: "call_site_ids",
    MAP_TYPE_METHOD_HANDLE_ITEM: "method_handles",
    MAP_TYPE_MAP_LIST: "map_list",
    MAP_TYPE_TYPE_LIST: "type_list",
    MAP_TYPE_ANNOTATION_SET_REF_LIST: "annotation_set_ref_list",
    MAP_TYPE_ANNOTATION_SET_ITEM: "annotation_set",
    MAP_TYPE_CLASS_DATA_ITEM: "class_data",
    MAP_TYPE_CODE_ITEM: "code",
    MAP_TYPE_STRING_DATA_ITEM: "string_data",
    MAP_TYPE_DEBUG_INFO_ITEM: "debug_info",
    MAP_TYPE_ANNOTATION_ITEM: "annotation",
    MAP_TYPE_ENCODED_ARRAY_ITEM: "encoded_array",
    MAP_TYPE_ANNOTATIONS_DIRECTORY_ITEM: "annotations_directory",
}

# Fixed item sizes (bytes) for map_list cross-checks; None = variable size.
MAP_FIXED_ITEM_SIZES = {
    MAP_TYPE_HEADER_ITEM: 112,
    MAP_TYPE_STRING_ID_ITEM: 4,
    MAP_TYPE_TYPE_ID_ITEM: 4,
    MAP_TYPE_PROTO_ID_ITEM: 12,
    MAP_TYPE_FIELD_ID_ITEM: 8,
    MAP_TYPE_METHOD_ID_ITEM: 8,
    MAP_TYPE_CLASS_DEF_ITEM: 32,
    MAP_TYPE_CALL_SITE_ID_ITEM: 4,
    MAP_TYPE_METHOD_HANDLE_ITEM: 8,
    MAP_TYPE_TYPE_LIST: None,
    MAP_TYPE_ANNOTATION_SET_REF_LIST: None,
    MAP_TYPE_ANNOTATION_SET_ITEM: None,
    MAP_TYPE_CLASS_DATA_ITEM: None,
    MAP_TYPE_CODE_ITEM: None,
    MAP_TYPE_STRING_DATA_ITEM: None,
    MAP_TYPE_DEBUG_INFO_ITEM: None,
    MAP_TYPE_ANNOTATION_ITEM: None,
    MAP_TYPE_ENCODED_ARRAY_ITEM: None,
    MAP_TYPE_ANNOTATIONS_DIRECTORY_ITEM: None,
}

# Access flags (dex_format.h, kAcc*). Only the ones the checks need.
ACC_PUBLIC = 0x0001
ACC_PRIVATE = 0x0002
ACC_STATIC = 0x0008
ACC_NATIVE = 0x0100
ACC_CONSTRUCTOR = 0x10000

# Return opcodes (dex_format.h).
OP_RETURN_VOID = 0x0E
OP_RETURN = 0x0F
OP_RETURN_WIDE = 0x10
OP_RETURN_OBJECT = 0x11
RETURN_OPCODES = frozenset((OP_RETURN_VOID, OP_RETURN, OP_RETURN_WIDE,
                             OP_RETURN_OBJECT))

# debug_info opcodes (dex_format.h, DBG_*).
DBG_END_SEQUENCE = 0x00
DBG_ADVANCE_PC = 0x01
DBG_ADVANCE_LINE = 0x02
DBG_START_LOCAL = 0x03
DBG_START_LOCAL_EXTENDED = 0x04
DBG_END_LOCAL = 0x05
DBG_RESTART_LOCAL = 0x06
DBG_SET_PROLOGUE_END = 0x07
DBG_SET_EPILOGUE_BEGIN = 0x08
DBG_SET_FILE = 0x09
DBG_FIRST_SPECIAL = 0x0A
DBG_LINE_BASE = -4
DBG_LINE_RANGE = 15

# Switch / fill-array payload idents (first 16-bit unit of the payload).
PAYLOAD_PACKED_SWITCH = 0x0100
PAYLOAD_SPARSE_SWITCH = 0x0200
PAYLOAD_FILL_ARRAY_DATA = 0x0300


class DexError(Exception):
    """Raised when DEX bytes are truncated or structurally unusable."""


# ---------------------------------------------------------------------------
# LEB128 / MUTF-8 decoding (own implementation, per the spec).
# ---------------------------------------------------------------------------

def read_uleb128(data, off):
    """Read an unsigned LEB128 at off; return (value, next_off)."""
    result = 0
    shift = 0
    while True:
        if off >= len(data):
            raise DexError("uleb128 runs past end of file at offset %#x" % off)
        byte = data[off]
        off += 1
        result |= (byte & 0x7F) << shift
        if not byte & 0x80:
            return result, off
        shift += 7
        if shift > 35:
            raise DexError("uleb128 too long at offset %#x" % (off - 1))


def read_sleb128(data, off):
    """Read a signed LEB128 at off; return (value, next_off)."""
    result = 0
    shift = 0
    while True:
        if off >= len(data):
            raise DexError("sleb128 runs past end of file at offset %#x" % off)
        byte = data[off]
        off += 1
        result |= (byte & 0x7F) << shift
        shift += 7
        if not byte & 0x80:
            if byte & 0x40:
                result -= 1 << shift
            return result, off
        if shift > 35:
            raise DexError("sleb128 too long at offset %#x" % (off - 1))


def decode_mutf8(raw):
    """Decode Modified UTF-8 bytes to str.

    Differences from UTF-8: NUL is 0xC0 0x80 (never a bare 0x00 byte), and
    characters above U+FFFF are a UTF-16 surrogate pair with each surrogate
    encoded as its own 3-byte sequence (CESU-8). Decoding with
    ``surrogatepass`` keeps the surrogates, which are then recombined.
    """
    text = raw.decode("utf-8", "surrogatepass")
    out = []
    i = 0
    while i < len(text):
        ch = text[i]
        code = ord(ch)
        if 0xD800 <= code <= 0xDBFF and i + 1 < len(text):
            nxt = ord(text[i + 1])
            if 0xDC00 <= nxt <= 0xDFFF:
                out.append(chr(0x10000 + ((code - 0xD800) << 10)
                               + (nxt - 0xDC00)))
                i += 2
                continue
        out.append(ch)
        i += 1
    return "".join(out)


def utf16_units(text):
    """The string as a sequence of UTF-16 code units (for DEX ordering).

    DEX string_ids order is by unsigned 16-bit code-unit comparison, which
    differs from code-point comparison for supplementary characters.
    """
    return text.encode("utf-16-be", "surrogatepass")


# ---------------------------------------------------------------------------
# Opcode table (DEX format spec / dex_format.h opcode definitions).
#
# opcode -> (name, format, size in 16-bit code units).
# Unused opcodes map to (name, "", 0) and are rejected by the walker.
# ---------------------------------------------------------------------------

def _op_table():
    table = {}
    entries = [
        # 0x00-0x0f: misc / moves / returns
        (0x00, "nop", "10x", 1),
        (0x01, "move", "12x", 1),
        (0x02, "move/from16", "22x", 2),
        (0x03, "move/16", "32x", 3),
        (0x04, "move-wide", "12x", 1),
        (0x05, "move-wide/from16", "22x", 2),
        (0x06, "move-wide/16", "32x", 3),
        (0x07, "move-object", "12x", 1),
        (0x08, "move-object/from16", "22x", 2),
        (0x09, "move-object/16", "32x", 3),
        (0x0A, "move-result", "11x", 1),
        (0x0B, "move-result-wide", "11x", 1),
        (0x0C, "move-result-object", "11x", 1),
        (0x0D, "move-exception", "11x", 1),
        (0x0E, "return-void", "10x", 1),
        (0x0F, "return", "11x", 1),
        # 0x10-0x1f: returns / consts / monitor / casts
        (0x10, "return-wide", "11x", 1),
        (0x11, "return-object", "11x", 1),
        (0x12, "const/4", "11n", 1),
        (0x13, "const/16", "21s", 2),
        (0x14, "const", "31i", 3),
        (0x15, "const/high16", "21h", 2),
        (0x16, "const-wide/16", "21s", 2),
        (0x17, "const-wide/32", "31i", 3),
        (0x18, "const-wide", "51l", 5),
        (0x19, "const-wide/high16", "21h", 2),
        (0x1A, "const-string", "21c", 2),
        (0x1B, "const-string/jumbo", "31c", 3),
        (0x1C, "const-class", "21c", 2),
        (0x1D, "monitor-enter", "11x", 1),
        (0x1E, "monitor-exit", "11x", 1),
        (0x1F, "check-cast", "21c", 2),
        # 0x20-0x2f: arrays / branches / switches / compares
        (0x20, "instance-of", "22c", 2),
        (0x21, "array-length", "12x", 1),
        (0x22, "new-instance", "21c", 2),
        (0x23, "new-array", "22c", 2),
        (0x24, "filled-new-array", "35c", 3),
        (0x25, "filled-new-array/range", "3rc", 3),
        (0x26, "fill-array-data", "31t", 3),
        (0x27, "throw", "11x", 1),
        (0x28, "goto", "10t", 1),
        (0x29, "goto/16", "20t", 2),
        (0x2A, "goto/32", "30t", 3),
        (0x2B, "packed-switch", "31t", 3),
        (0x2C, "sparse-switch", "31t", 3),
        (0x2D, "cmpl-float", "23x", 2),
        (0x2E, "cmpg-float", "23x", 2),
        (0x2F, "cmpl-double", "23x", 2),
        # 0x30-0x3f: compares / ifs (0x3e-0x3f unused)
        (0x30, "cmpg-double", "23x", 2),
        (0x31, "cmp-long", "23x", 2),
        (0x32, "if-eq", "22t", 2),
        (0x33, "if-ne", "22t", 2),
        (0x34, "if-lt", "22t", 2),
        (0x35, "if-ge", "22t", 2),
        (0x36, "if-gt", "22t", 2),
        (0x37, "if-le", "22t", 2),
        (0x38, "if-eqz", "21t", 2),
        (0x39, "if-nez", "21t", 2),
        (0x3A, "if-ltz", "21t", 2),
        (0x3B, "if-gez", "21t", 2),
        (0x3C, "if-gtz", "21t", 2),
        (0x3D, "if-lez", "21t", 2),
        # 0x40-0x43 unused
        # 0x44-0x51: aget / aput
        (0x44, "aget", "23x", 2),
        (0x45, "aget-wide", "23x", 2),
        (0x46, "aget-object", "23x", 2),
        (0x47, "aget-boolean", "23x", 2),
        (0x48, "aget-byte", "23x", 2),
        (0x49, "aget-char", "23x", 2),
        (0x4A, "aget-short", "23x", 2),
        (0x4B, "aput", "23x", 2),
        (0x4C, "aput-wide", "23x", 2),
        (0x4D, "aput-object", "23x", 2),
        (0x4E, "aput-boolean", "23x", 2),
        (0x4F, "aput-byte", "23x", 2),
        (0x50, "aput-char", "23x", 2),
        (0x51, "aput-short", "23x", 2),
        # 0x52-0x5f: iget / iput
        (0x52, "iget", "22c", 2),
        (0x53, "iget-wide", "22c", 2),
        (0x54, "iget-object", "22c", 2),
        (0x55, "iget-boolean", "22c", 2),
        (0x56, "iget-byte", "22c", 2),
        (0x57, "iget-char", "22c", 2),
        (0x58, "iget-short", "22c", 2),
        (0x59, "iput", "22c", 2),
        (0x5A, "iput-wide", "22c", 2),
        (0x5B, "iput-object", "22c", 2),
        (0x5C, "iput-boolean", "22c", 2),
        (0x5D, "iput-byte", "22c", 2),
        (0x5E, "iput-char", "22c", 2),
        (0x5F, "iput-short", "22c", 2),
        # 0x60-0x6d: sget / sput
        (0x60, "sget", "21c", 2),
        (0x61, "sget-wide", "21c", 2),
        (0x62, "sget-object", "21c", 2),
        (0x63, "sget-boolean", "21c", 2),
        (0x64, "sget-byte", "21c", 2),
        (0x65, "sget-char", "21c", 2),
        (0x66, "sget-short", "21c", 2),
        (0x67, "sput", "21c", 2),
        (0x68, "sput-wide", "21c", 2),
        (0x69, "sput-object", "21c", 2),
        (0x6A, "sput-boolean", "21c", 2),
        (0x6B, "sput-byte", "21c", 2),
        (0x6C, "sput-char", "21c", 2),
        (0x6D, "sput-short", "21c", 2),
        # 0x6e-0x72: invoke (0x73 unused); 0x74-0x78 invoke/range
        (0x6E, "invoke-virtual", "35c", 3),
        (0x6F, "invoke-super", "35c", 3),
        (0x70, "invoke-direct", "35c", 3),
        (0x71, "invoke-static", "35c", 3),
        (0x72, "invoke-interface", "35c", 3),
        (0x74, "invoke-virtual/range", "3rc", 3),
        (0x75, "invoke-super/range", "3rc", 3),
        (0x76, "invoke-direct/range", "3rc", 3),
        (0x77, "invoke-static/range", "3rc", 3),
        (0x78, "invoke-interface/range", "3rc", 3),
        # 0x79-0x7a unused
        # 0x7b-0x8f: unop
        (0x7B, "neg-int", "12x", 1),
        (0x7C, "not-int", "12x", 1),
        (0x7D, "neg-long", "12x", 1),
        (0x7E, "not-long", "12x", 1),
        (0x7F, "neg-float", "12x", 1),
        (0x80, "neg-double", "12x", 1),
        (0x81, "int-to-long", "12x", 1),
        (0x82, "int-to-float", "12x", 1),
        (0x83, "int-to-double", "12x", 1),
        (0x84, "long-to-int", "12x", 1),
        (0x85, "long-to-float", "12x", 1),
        (0x86, "long-to-double", "12x", 1),
        (0x87, "float-to-int", "12x", 1),
        (0x88, "float-to-long", "12x", 1),
        (0x89, "float-to-double", "12x", 1),
        (0x8A, "double-to-int", "12x", 1),
        (0x8B, "double-to-long", "12x", 1),
        (0x8C, "double-to-float", "12x", 1),
        (0x8D, "int-to-byte", "12x", 1),
        (0x8E, "int-to-char", "12x", 1),
        (0x8F, "int-to-short", "12x", 1),
        # 0x90-0xaf: binop (23x, 2 units)
        (0x90, "add-int", "23x", 2),
        (0x91, "sub-int", "23x", 2),
        (0x92, "mul-int", "23x", 2),
        (0x93, "div-int", "23x", 2),
        (0x94, "rem-int", "23x", 2),
        (0x95, "and-int", "23x", 2),
        (0x96, "or-int", "23x", 2),
        (0x97, "xor-int", "23x", 2),
        (0x98, "shl-int", "23x", 2),
        (0x99, "shr-int", "23x", 2),
        (0x9A, "ushr-int", "23x", 2),
        (0x9B, "add-long", "23x", 2),
        (0x9C, "sub-long", "23x", 2),
        (0x9D, "mul-long", "23x", 2),
        (0x9E, "div-long", "23x", 2),
        (0x9F, "rem-long", "23x", 2),
        (0xA0, "and-long", "23x", 2),
        (0xA1, "or-long", "23x", 2),
        (0xA2, "xor-long", "23x", 2),
        (0xA3, "shl-long", "23x", 2),
        (0xA4, "shr-long", "23x", 2),
        (0xA5, "ushr-long", "23x", 2),
        (0xA6, "add-float", "23x", 2),
        (0xA7, "sub-float", "23x", 2),
        (0xA8, "mul-float", "23x", 2),
        (0xA9, "div-float", "23x", 2),
        (0xAA, "rem-float", "23x", 2),
        (0xAB, "add-double", "23x", 2),
        (0xAC, "sub-double", "23x", 2),
        (0xAD, "mul-double", "23x", 2),
        (0xAE, "div-double", "23x", 2),
        (0xAF, "rem-double", "23x", 2),
        # 0xb0-0xcf: binop/2addr (12x, 1 unit)
        (0xB0, "add-int/2addr", "12x", 1),
        (0xB1, "sub-int/2addr", "12x", 1),
        (0xB2, "mul-int/2addr", "12x", 1),
        (0xB3, "div-int/2addr", "12x", 1),
        (0xB4, "rem-int/2addr", "12x", 1),
        (0xB5, "and-int/2addr", "12x", 1),
        (0xB6, "or-int/2addr", "12x", 1),
        (0xB7, "xor-int/2addr", "12x", 1),
        (0xB8, "shl-int/2addr", "12x", 1),
        (0xB9, "shr-int/2addr", "12x", 1),
        (0xBA, "ushr-int/2addr", "12x", 1),
        (0xBB, "add-long/2addr", "12x", 1),
        (0xBC, "sub-long/2addr", "12x", 1),
        (0xBD, "mul-long/2addr", "12x", 1),
        (0xBE, "div-long/2addr", "12x", 1),
        (0xBF, "rem-long/2addr", "12x", 1),
        (0xC0, "and-long/2addr", "12x", 1),
        (0xC1, "or-long/2addr", "12x", 1),
        (0xC2, "xor-long/2addr", "12x", 1),
        (0xC3, "shl-long/2addr", "12x", 1),
        (0xC4, "shr-long/2addr", "12x", 1),
        (0xC5, "ushr-long/2addr", "12x", 1),
        (0xC6, "add-float/2addr", "12x", 1),
        (0xC7, "sub-float/2addr", "12x", 1),
        (0xC8, "mul-float/2addr", "12x", 1),
        (0xC9, "div-float/2addr", "12x", 1),
        (0xCA, "rem-float/2addr", "12x", 1),
        (0xCB, "add-double/2addr", "12x", 1),
        (0xCC, "sub-double/2addr", "12x", 1),
        (0xCD, "mul-double/2addr", "12x", 1),
        (0xCE, "div-double/2addr", "12x", 1),
        (0xCF, "rem-double/2addr", "12x", 1),
        # 0xd0-0xd7: binop/lit16 (22s, 2 units)
        (0xD0, "add-int/lit16", "22s", 2),
        (0xD1, "rsub-int", "22s", 2),
        (0xD2, "mul-int/lit16", "22s", 2),
        (0xD3, "div-int/lit16", "22s", 2),
        (0xD4, "rem-int/lit16", "22s", 2),
        (0xD5, "and-int/lit16", "22s", 2),
        (0xD6, "or-int/lit16", "22s", 2),
        (0xD7, "xor-int/lit16", "22s", 2),
        # 0xd8-0xe2: binop/lit8 (22b, 2 units)
        (0xD8, "add-int/lit8", "22b", 2),
        (0xD9, "rsub-int/lit8", "22b", 2),
        (0xDA, "mul-int/lit8", "22b", 2),
        (0xDB, "div-int/lit8", "22b", 2),
        (0xDC, "rem-int/lit8", "22b", 2),
        (0xDD, "and-int/lit8", "22b", 2),
        (0xDE, "or-int/lit8", "22b", 2),
        (0xDF, "xor-int/lit8", "22b", 2),
        (0xE0, "shl-int/lit8", "22b", 2),
        (0xE1, "shr-int/lit8", "22b", 2),
        (0xE2, "ushr-int/lit8", "22b", 2),
        # 0xe3-0xf9 unused
        # 0xfa-0xfe: polymorphic / custom / method-handle (0xff unused)
        (0xFA, "invoke-polymorphic", "45cc", 4),
        (0xFB, "invoke-custom", "35c", 3),
        (0xFC, "invoke-custom/range", "3rc", 3),
        (0xFD, "const-method-handle", "21c", 2),
        (0xFE, "const-method-type", "21c", 2),
    ]
    for opcode, name, fmt, size in entries:
        table[opcode] = (name, fmt, size)
    # Unused opcodes (spec: reserved, must not appear in valid code).
    for opcode in list(range(0x3E, 0x44)) + [0x73, 0x79, 0x7A] \
            + list(range(0xE3, 0xFA)) + [0xFF]:
        table[opcode] = ("(unused %#04x)" % opcode, "", 0)
    return table


OPCODE_INFO = _op_table()


def opcode_name(opcode):
    """Opcode mnemonic from the spec table, or None for an unknown byte."""
    info = OPCODE_INFO.get(opcode)
    return info[0] if info else None


def opcode_size(opcode):
    """Instruction size in 16-bit code units, or 0 for unused opcodes."""
    info = OPCODE_INFO.get(opcode)
    return info[2] if info else 0


def expected_return_opcode(return_descriptor):
    """The return opcode a method with this return type must use.

    Per the DEX spec / ART verifier: void -> return-void (0x0e); boolean,
    byte, char, short, int, float -> return (0x0f); long, double ->
    return-wide (0x10); reference / array -> return-object (0x11).
    """
    first = return_descriptor[0] if return_descriptor else "?"
    if first == "V":
        return OP_RETURN_VOID
    if first in "ZBCSIF":
        return OP_RETURN
    if first in "JD":
        return OP_RETURN_WIDE
    if first in "L[":
        return OP_RETURN_OBJECT
    return None


# ---------------------------------------------------------------------------
# Parsed structures (plain tuples/dicts; the reader owns no verdicts).
# ---------------------------------------------------------------------------

class ProtoId(object):
    __slots__ = ("shorty_idx", "return_type_idx", "parameters")

    def __init__(self, shorty_idx, return_type_idx, parameters):
        self.shorty_idx = shorty_idx
        self.return_type_idx = return_type_idx
        self.parameters = parameters  # list of type_idx


class FieldId(object):
    __slots__ = ("class_idx", "type_idx", "name_idx")

    def __init__(self, class_idx, type_idx, name_idx):
        self.class_idx = class_idx
        self.type_idx = type_idx
        self.name_idx = name_idx


class MethodId(object):
    __slots__ = ("class_idx", "proto_idx", "name_idx")

    def __init__(self, class_idx, proto_idx, name_idx):
        self.class_idx = class_idx
        self.proto_idx = proto_idx
        self.name_idx = name_idx


class ClassDef(object):
    __slots__ = ("class_idx", "access_flags", "superclass_idx",
                 "interfaces_off", "source_file_idx", "annotations_off",
                 "class_data_off", "static_values_off")

    def __init__(self, values):
        (self.class_idx, self.access_flags, self.superclass_idx,
         self.interfaces_off, self.source_file_idx, self.annotations_off,
         self.class_data_off, self.static_values_off) = values


class EncodedField(object):
    __slots__ = ("field_idx", "access_flags")

    def __init__(self, field_idx, access_flags):
        self.field_idx = field_idx
        self.access_flags = access_flags


class EncodedMethod(object):
    __slots__ = ("method_idx", "access_flags", "code_off")

    def __init__(self, method_idx, access_flags, code_off):
        self.method_idx = method_idx
        self.access_flags = access_flags
        self.code_off = code_off


class ClassData(object):
    __slots__ = ("static_fields", "instance_fields", "direct_methods",
                 "virtual_methods")

    def __init__(self, static_fields, instance_fields, direct_methods,
                 virtual_methods):
        self.static_fields = static_fields
        self.instance_fields = instance_fields
        self.direct_methods = direct_methods
        self.virtual_methods = virtual_methods

    def all_methods(self):
        return self.direct_methods + self.virtual_methods


class CodeItem(object):
    __slots__ = ("off", "registers_size", "ins_size", "outs_size",
                 "tries_size", "debug_info_off", "insns_size", "insns_off")

    def __init__(self, off, registers_size, ins_size, outs_size, tries_size,
                 debug_info_off, insns_size, insns_off):
        self.off = off
        self.registers_size = registers_size
        self.ins_size = ins_size
        self.outs_size = outs_size
        self.tries_size = tries_size
        self.debug_info_off = debug_info_off
        self.insns_size = insns_size
        self.insns_off = insns_off


class MapItem(object):
    __slots__ = ("type", "size", "offset")

    def __init__(self, type_, size, offset):
        self.type = type_
        self.size = size
        self.offset = offset


class DebugInfo(object):
    __slots__ = ("off", "line_start", "parameters_size", "parameter_names",
                 "op_count", "end_off")

    def __init__(self, off, line_start, parameters_size, parameter_names,
                 op_count, end_off):
        self.off = off
        self.line_start = line_start
        self.parameters_size = parameters_size
        self.parameter_names = parameter_names
        self.op_count = op_count
        self.end_off = end_off


# ---------------------------------------------------------------------------
# The reader.
# ---------------------------------------------------------------------------

class DexFile(object):
    """A parsed DEX file. Header fields are data (checks judge them);
    structural truncation raises DexError on access."""

    def __init__(self, data, name=""):
        self.data = bytes(data)
        self.name = name
        if len(self.data) < HEADER_SIZE:
            raise DexError("file too short for a DEX header: %d bytes"
                           % len(self.data))
        self._parse_header()
        self._strings = None
        self._types = None
        self._protos = None
        self._fields = None
        self._methods = None
        self._class_defs = None
        self._map_list = None

    # -- header ----------------------------------------------------------

    def _parse_header(self):
        d = self.data
        self.magic = d[0:8]
        self.version = d[4:7]
        self.checksum = struct.unpack_from("<I", d, 8)[0]
        self.sha1 = d[12:32]
        (self.file_size, self.header_size, self.endian_tag,
         self.link_size, self.link_off, self.map_off,
         self.string_ids_size, self.string_ids_off,
         self.type_ids_size, self.type_ids_off,
         self.proto_ids_size, self.proto_ids_off,
         self.field_ids_size, self.field_ids_off,
         self.method_ids_size, self.method_ids_off,
         self.class_defs_size, self.class_defs_off,
         self.data_size, self.data_off) = struct.unpack_from("<20I", d, 32)

    def computed_checksum(self):
        """Adler-32 of everything except magic and the checksum field."""
        return zlib.adler32(self.data[12:]) & 0xFFFFFFFF

    def verify_checksum(self):
        return self.computed_checksum() == self.checksum

    def computed_sha1(self):
        """SHA-1 of everything except magic, checksum and signature."""
        return hashlib.sha1(self.data[32:]).digest()

    def verify_sha1(self):
        return self.computed_sha1() == self.sha1

    # -- bounds helpers ----------------------------------------------------

    def _need(self, off, size, what):
        if off < 0 or size < 0 or off + size > len(self.data):
            raise DexError("%s out of bounds: off=%#x size=%d file=%d"
                           % (what, off, size, len(self.data)))

    def _u32(self, off):
        self._need(off, 4, "u32")
        return struct.unpack_from("<I", self.data, off)[0]

    def _u16(self, off):
        self._need(off, 2, "u16")
        return struct.unpack_from("<H", self.data, off)[0]

    # -- string_ids / type_ids ----------------------------------------------

    def string_at(self, idx):
        """Decode string_ids[idx] (MUTF-8)."""
        self._need(self.string_ids_off + 4 * idx, 4, "string_id")
        data_off = self._u32(self.string_ids_off + 4 * idx)
        self._need(data_off, 1, "string_data")
        _utf16_size, pos = read_uleb128(self.data, data_off)
        end = self.data.find(b"\x00", pos)
        if end < 0:
            raise DexError("unterminated string_data at %#x" % data_off)
        return decode_mutf8(self.data[pos:end])

    @property
    def strings(self):
        if self._strings is None:
            self._need(self.string_ids_off, 4 * self.string_ids_size,
                       "string_ids")
            self._strings = [self.string_at(i)
                             for i in range(self.string_ids_size)]
        return self._strings

    def type_descriptor(self, type_idx):
        """Type descriptor string for a type_ids entry."""
        self._need(self.type_ids_off + 4 * type_idx, 4, "type_id")
        string_idx = self._u32(self.type_ids_off + 4 * type_idx)
        return self.string_at(string_idx)

    def type_string_idx(self, type_idx):
        self._need(self.type_ids_off + 4 * type_idx, 4, "type_id")
        return self._u32(self.type_ids_off + 4 * type_idx)

    @property
    def types(self):
        if self._types is None:
            self._need(self.type_ids_off, 4 * self.type_ids_size, "type_ids")
            self._types = [self.type_descriptor(i)
                           for i in range(self.type_ids_size)]
        return self._types

    # -- proto_ids / field_ids / method_ids ---------------------------------

    def _type_list(self, off):
        """Read a type_list at off; return a list of type_idx."""
        if off == 0:
            return []
        size = self._u32(off)
        self._need(off + 4, 2 * size, "type_list")
        return [self._u16(off + 4 + 2 * i) for i in range(size)]

    @property
    def protos(self):
        if self._protos is None:
            self._need(self.proto_ids_off, 12 * self.proto_ids_size,
                       "proto_ids")
            out = []
            for i in range(self.proto_ids_size):
                base = self.proto_ids_off + 12 * i
                shorty_idx, return_type_idx, params_off = \
                    struct.unpack_from("<III", self.data, base)
                out.append(ProtoId(shorty_idx, return_type_idx,
                                   self._type_list(params_off)))
            self._protos = out
        return self._protos

    @property
    def fields(self):
        if self._fields is None:
            self._need(self.field_ids_off, 8 * self.field_ids_size,
                       "field_ids")
            out = []
            for i in range(self.field_ids_size):
                base = self.field_ids_off + 8 * i
                class_idx, type_idx, name_idx = \
                    struct.unpack_from("<HHI", self.data, base)
                out.append(FieldId(class_idx, type_idx, name_idx))
            self._fields = out
        return self._fields

    @property
    def methods(self):
        if self._methods is None:
            self._need(self.method_ids_off, 8 * self.method_ids_size,
                       "method_ids")
            out = []
            for i in range(self.method_ids_size):
                base = self.method_ids_off + 8 * i
                class_idx, proto_idx, name_idx = \
                    struct.unpack_from("<HHI", self.data, base)
                out.append(MethodId(class_idx, proto_idx, name_idx))
            self._methods = out
        return self._methods

    # -- class_defs / class_data --------------------------------------------

    @property
    def class_defs(self):
        if self._class_defs is None:
            self._need(self.class_defs_off, 32 * self.class_defs_size,
                       "class_defs")
            out = []
            for i in range(self.class_defs_size):
                base = self.class_defs_off + 32 * i
                out.append(ClassDef(struct.unpack_from("<8I", self.data,
                                                       base)))
            self._class_defs = out
        return self._class_defs

    def class_data(self, class_def):
        """Parse the class_data_item for a class_def (None if absent)."""
        off = class_def.class_data_off
        if off == 0:
            return None
        self._need(off, 1, "class_data")
        pos = off
        static_size, pos = read_uleb128(self.data, pos)
        instance_size, pos = read_uleb128(self.data, pos)
        direct_size, pos = read_uleb128(self.data, pos)
        virtual_size, pos = read_uleb128(self.data, pos)

        def read_fields(count):
            idx = 0
            out = []
            p = pos
            for _ in range(count):
                diff, p = read_uleb128(self.data, p)
                idx += diff
                flags, p = read_uleb128(self.data, p)
                out.append(EncodedField(idx, flags))
            return out, p

        def read_methods(count):
            idx = 0
            out = []
            p = pos
            for _ in range(count):
                diff, p = read_uleb128(self.data, p)
                idx += diff
                flags, p = read_uleb128(self.data, p)
                code_off, p = read_uleb128(self.data, p)
                out.append(EncodedMethod(idx, flags, code_off))
            return out, p

        # Each of the four lists restarts its index delta from 0 (see the
        # module docstring: verified against dexdump on the V-0 probe DEX).
        static_fields, pos = read_fields(static_size)
        instance_fields, pos = read_fields(instance_size)
        direct_methods, pos = read_methods(direct_size)
        virtual_methods, pos = read_methods(virtual_size)
        return ClassData(static_fields, instance_fields, direct_methods,
                         virtual_methods)

    # -- code_item / instructions --------------------------------------------

    def code_item(self, off):
        """Parse a code_item at off (raises DexError when off is 0)."""
        if off == 0:
            raise DexError("code_item offset is 0")
        self._need(off, 16, "code_item")
        (registers_size, ins_size, outs_size, tries_size, debug_info_off,
         insns_size) = struct.unpack_from("<HHHHII", self.data, off)
        return CodeItem(off, registers_size, ins_size, outs_size, tries_size,
                        debug_info_off, insns_size, off + 16)

    def _payload_size_units(self, insns, target):
        """Size (in 16-bit units) of a switch/fill-array payload at target."""
        if target < 0 or target >= len(insns):
            raise DexError("payload target %#x outside insns" % target)
        ident = insns[target]
        if ident == PAYLOAD_PACKED_SWITCH:
            if target + 1 >= len(insns):
                raise DexError("truncated packed-switch payload")
            size = insns[target + 1]
            total = 4 + 2 * size
        elif ident == PAYLOAD_SPARSE_SWITCH:
            if target + 1 >= len(insns):
                raise DexError("truncated sparse-switch payload")
            size = insns[target + 1]
            total = 2 + 4 * size
        elif ident == PAYLOAD_FILL_ARRAY_DATA:
            if target + 3 >= len(insns):
                raise DexError("truncated fill-array-data payload")
            width = insns[target + 1]
            size = insns[target + 2] | (insns[target + 3] << 16)
            total = 4 + (width * size + 1) // 2
        else:
            raise DexError("bad payload ident %#06x at insn %#x"
                           % (ident, target))
        if target + total > len(insns):
            raise DexError("payload at insn %#x overruns code_item" % target)
        return total

    def iter_instructions(self, code):
        """Yield (offset_units, opcode, size_units) for a code_item.

        Switch / fill-array payloads are skipped (they are data, not code):
        a payload is recognised either at its branch target or when the
        linear walk reaches a unit whose value is a payload ident
        (0x0100/0x0200/0x0300 -- a real ``nop`` is 0x0000).
        Raises DexError on an unknown opcode, a bad payload or overrun.
        """
        self._need(code.insns_off, 2 * code.insns_size, "code insns")
        insns = struct.unpack_from("<%dH" % code.insns_size, self.data,
                                   code.insns_off)
        pc = 0
        payload_until = -1  # units [pc, payload_until) are payload data
        while pc < code.insns_size:
            if pc < payload_until:
                pc = payload_until
                continue
            unit = insns[pc]
            if unit in (PAYLOAD_PACKED_SWITCH, PAYLOAD_SPARSE_SWITCH,
                        PAYLOAD_FILL_ARRAY_DATA):
                payload_until = pc + self._payload_size_units(insns, pc)
                continue
            opcode = unit & 0xFF
            size = opcode_size(opcode)
            if size == 0:
                raise DexError(
                    "unknown/unused opcode %#04x at insn offset %#x "
                    "(code_item %#x)" % (opcode, pc, code.off))
            if pc + size > code.insns_size:
                raise DexError("instruction %#04x at insn %#x overruns "
                               "code_item %#x" % (opcode, pc, code.off))
            yield pc, opcode, size
            if opcode in (0x26, 0x2B, 0x2C):
                # 31t: signed 32-bit offset in units pc+1..pc+2. The
                # target must land on a payload inside this code_item.
                raw = insns[pc + 1] | (insns[pc + 2] << 16)
                if raw & 0x80000000:
                    raw -= 1 << 32
                target = pc + raw
                if not 0 <= target < code.insns_size:
                    raise DexError(
                        "%s at insn %#x targets %#x outside code_item %#x"
                        % (opcode_name(opcode), pc, target, code.off))
                total = self._payload_size_units(insns, target)
                if target >= pc + size:
                    # Payload lies ahead: mark it so the walk skips it.
                    if payload_until < target + total:
                        payload_until = target + total
            pc += size

    def return_opcodes(self, code):
        """All (offset_units, opcode) return instructions in a code_item."""
        return [(pc, op) for pc, op, _ in self.iter_instructions(code)
                if op in RETURN_OPCODES]

    # -- debug_info ----------------------------------------------------------

    def debug_info(self, off):
        """Walk a debug_info_item to DBG_END_SEQUENCE (design §11: the
        structure must decode completely; no truncation). Returns a
        DebugInfo; raises DexError on truncation or a bad opcode."""
        if off == 0:
            raise DexError("debug_info offset is 0")
        self._need(off, 1, "debug_info")
        pos = off
        line_start, pos = read_uleb128(self.data, pos)
        parameters_size, pos = read_uleb128(self.data, pos)
        names = []
        for _ in range(parameters_size):
            name_idx, pos = read_uleb128(self.data, pos)
            names.append(name_idx)
        op_count = 0
        while True:
            if pos >= len(self.data):
                raise DexError("debug_info at %#x truncated (no END_SEQUENCE)"
                               % off)
            opcode = self.data[pos]
            pos += 1
            op_count += 1
            if op_count > 1 << 20:
                raise DexError("debug_info at %#x: opcode runaway" % off)
            if opcode == DBG_END_SEQUENCE:
                break
            if opcode == DBG_ADVANCE_PC:
                _v, pos = read_uleb128(self.data, pos)
            elif opcode == DBG_ADVANCE_LINE:
                _v, pos = read_sleb128(self.data, pos)
            elif opcode == DBG_START_LOCAL:
                _r, pos = read_uleb128(self.data, pos)
                _n, pos = read_uleb128(self.data, pos)
                _t, pos = read_uleb128(self.data, pos)
            elif opcode == DBG_START_LOCAL_EXTENDED:
                _r, pos = read_uleb128(self.data, pos)
                _n, pos = read_uleb128(self.data, pos)
                _t, pos = read_uleb128(self.data, pos)
                _s, pos = read_uleb128(self.data, pos)
            elif opcode in (DBG_END_LOCAL, DBG_RESTART_LOCAL):
                _r, pos = read_uleb128(self.data, pos)
            elif opcode in (DBG_SET_PROLOGUE_END, DBG_SET_EPILOGUE_BEGIN):
                pass
            elif opcode == DBG_SET_FILE:
                _n, pos = read_uleb128(self.data, pos)
            elif DBG_FIRST_SPECIAL <= opcode <= 0xFF:
                pass  # special opcode: address/line encoded in the byte
            else:
                raise DexError("debug_info at %#x: bad opcode %#04x"
                               % (off, opcode))
        return DebugInfo(off, line_start, parameters_size, names, op_count,
                         pos)

    # -- map_list ------------------------------------------------------------

    @property
    def map_list(self):
        if self._map_list is None:
            off = self.map_off
            self._need(off, 4, "map_list")
            size = self._u32(off)
            self._need(off + 4, 12 * size, "map_list entries")
            out = []
            for i in range(size):
                base = off + 4 + 12 * i
                type_, _unused, item_size, item_off = \
                    struct.unpack_from("<HHII", self.data, base)
                out.append(MapItem(type_, item_size, item_off))
            self._map_list = out
        return self._map_list

    # -- convenience ----------------------------------------------------------

    def method_name(self, method_idx):
        method = self.methods[method_idx]
        return (self.type_descriptor(method.class_idx),
                self.string_at(method.name_idx),
                method.proto_idx)

    def native_methods(self):
        """All (class descriptor, method name, method_idx) with ACC_NATIVE.

        Walks every class_def's class_data; a native method has no
        code_off (code_off == 0) and access_flags & ACC_NATIVE.
        """
        out = []
        for class_def in self.class_defs:
            data = self.class_data(class_def)
            if data is None:
                continue
            for method in data.all_methods():
                if method.access_flags & ACC_NATIVE:
                    cls, name, _proto = self.method_name(method.method_idx)
                    out.append((cls, name, method.method_idx))
        return out
