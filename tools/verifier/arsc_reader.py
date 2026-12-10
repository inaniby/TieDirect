"""resources.arsc parser, written from scratch per AOSP libandroidfw
``ResourceTypes.h``.

Independence (design STAGE4-VERIFIER-DESIGN.md §2.1, red lines I-1/I-2):
this parser is written from the AOSP ``ResourceTypes.h`` format description
and verified against ``aapt2 dump resources`` output on real packages. It
does not import, copy or reuse tiecc's ``src/packaging/arsc_writer.cpp`` or
any tiecc table. Every constant below cites its AOSP source in the comment
next to it.

Format summary (AOSP ``ResourceTypes.h``):

* ``ResTable_header`` (chunk type 0x0002): header + ``packageCount``.
* One ``ResStringPool`` (chunk type 0x0001) follows: the global value
  string pool. UTF-8 flag 0x100, SORTED flag 0x01.
* Then one ``ResTable_package`` per package (chunk type 0x0200): id,
  name (128 UTF-16 chars), offsets to the type-string pool and the
  key-string pool, then ``ResTable_typeSpec`` (0x0202) / ``ResTable_type``
  (0x0201) chunks.
* ``ResTable_typeSpec``: type id, entry count, then one uint32 flag per
  entry. The flag values used here are the aapt2 2.19 observed behaviour
  recorded in design §4.4 R2 and verified on
  ``~/workspace/icon-fix/out-native-custom.apk`` (mipmap entry 0x100,
  string entry 0x0): an entry that has a non-default (non-zero density)
  config carries 0x100, an entry with only the default config carries 0x0.
* ``ResTable_type``: type id, entry count, entriesStart, then a
  ``ResTable_config`` (``size`` field first; density is the uint16 at
  config offset 14: size 4 + mcc 2 + mnc 2 + language 2 + country 2 +
  orientation 1 + touchscreen 1), then entryCount uint32 offsets (from
  entriesStart; 0xFFFFFFFF = no entry), then ``ResTable_entry`` records.
* ``ResTable_entry``: uint16 size, uint16 flags (FLAG_COMPLEX 0x0001,
  FLAG_PUBLIC 0x0002), uint32 key (index into the key string pool). A
  simple entry is followed by a ``Res_value``: uint16 size, uint8 res0,
  uint8 dataType, uint32 data. A STRING value's data is an index into the
  global string pool; a REFERENCE value's data is a resource id.
* Resource id layout: 0xPPTTEEEE (package id, type id, entry index).

All reads are bounds-checked; malformed input raises :class:`ArscError`
(a ``ValueError``) instead of an ``IndexError``/``struct.error``.
"""
import struct

# Chunk types (AOSP ResourceTypes.h, ResChunk_header::type).
CHUNK_STRING_POOL = 0x0001
CHUNK_TABLE = 0x0002
CHUNK_PACKAGE = 0x0200
CHUNK_TYPE = 0x0201
CHUNK_TYPE_SPEC = 0x0202
CHUNK_LIBRARY = 0x0203

# ResStringPool_header flags (AOSP ResourceTypes.h).
POOL_FLAG_SORTED = 0x01
POOL_FLAG_UTF8 = 0x100

# ResTable_entry flags (AOSP ResourceTypes.h).
ENTRY_FLAG_COMPLEX = 0x0001
ENTRY_FLAG_PUBLIC = 0x0002
ENTRY_FLAG_WEAK = 0x0004

# ResTable_typeSpec per-entry flag, aapt2 2.19 observed behaviour (design
# §4.4 R2; verified on out-native-custom.apk: mipmap 0x100, string 0x0).
# An entry with a non-zero-density config carries this flag; an entry with
# only the default config carries 0x0.
TYPESPEC_FLAG_HAS_NON_DEFAULT_CONFIG = 0x100

# Res_value dataType codes (AOSP ResourceTypes.h, Res_value::dataType).
TYPE_NULL = 0x00
TYPE_REFERENCE = 0x01
TYPE_ATTRIBUTE = 0x02
TYPE_STRING = 0x03
TYPE_FLOAT = 0x04
TYPE_DIMENSION = 0x05
TYPE_FRACTION = 0x06
TYPE_DYNAMIC_REFERENCE = 0x07
TYPE_DYNAMIC_ATTRIBUTE = 0x08
TYPE_INT_DEC = 0x10
TYPE_INT_HEX = 0x11
TYPE_INT_BOOLEAN = 0x12
TYPE_INT_COLOR_ARGB8 = 0x1c
TYPE_INT_COLOR_RGB8 = 0x1d
TYPE_INT_COLOR_ARGB4 = 0x1e
TYPE_INT_COLOR_RGB4 = 0x1f

DATA_TYPE_NAMES = {
    TYPE_NULL: "NULL", TYPE_REFERENCE: "REFERENCE", TYPE_ATTRIBUTE: "ATTRIBUTE",
    TYPE_STRING: "STRING", TYPE_FLOAT: "FLOAT", TYPE_DIMENSION: "DIMENSION",
    TYPE_FRACTION: "FRACTION", TYPE_DYNAMIC_REFERENCE: "DYNAMIC_REFERENCE",
    TYPE_DYNAMIC_ATTRIBUTE: "DYNAMIC_ATTRIBUTE", TYPE_INT_DEC: "INT_DEC",
    TYPE_INT_HEX: "INT_HEX", TYPE_INT_BOOLEAN: "INT_BOOLEAN",
    TYPE_INT_COLOR_ARGB8: "INT_COLOR_ARGB8", TYPE_INT_COLOR_RGB8: "INT_COLOR_RGB8",
    TYPE_INT_COLOR_ARGB4: "INT_COLOR_ARGB4", TYPE_INT_COLOR_RGB4: "INT_COLOR_RGB4",
}

# ResTable_config density constants (AOSP ResourceTypes.h).
DENSITY_DEFAULT = 0
DENSITY_LOW = 120
DENSITY_MEDIUM = 160
DENSITY_HIGH = 240
DENSITY_XHIGH = 320
DENSITY_XXHIGH = 480
DENSITY_XXXHIGH = 640
DENSITY_ANY = 0xFFFE
DENSITY_NONE = 0xFFFF

# Density value -> qualifier name used in res/ directory names and in
# `aapt2 dump resources` output. From AOSP density constants above.
DENSITY_NAMES = {
    DENSITY_DEFAULT: "default",
    DENSITY_LOW: "ldpi",
    DENSITY_MEDIUM: "mdpi",
    DENSITY_HIGH: "hdpi",
    DENSITY_XHIGH: "xhdpi",
    DENSITY_XXHIGH: "xxhdpi",
    DENSITY_XXXHIGH: "xxxhdpi",
    DENSITY_ANY: "anydpi",
    DENSITY_NONE: "nodpi",
}

NO_ENTRY = 0xFFFFFFFF

# ResTable_package name field: 128 UTF-16 code units (AOSP ResourceTypes.h).
_PACKAGE_NAME_CHARS = 128


class ArscError(ValueError):
    """Malformed or truncated resources.arsc bytes."""


def _need(data, off, size, what):
    if off < 0 or size < 0 or off + size > len(data):
        raise ArscError("%s out of bounds: offset %d size %d (file %d bytes)"
                        % (what, off, size, len(data)))


def _u16(data, off, what="uint16"):
    _need(data, off, 2, what)
    return struct.unpack_from("<H", data, off)[0]


def _u32(data, off, what="uint32"):
    _need(data, off, 4, what)
    return struct.unpack_from("<I", data, off)[0]


def _chunk_header(data, off):
    """Read a ResChunk_header. Returns (type, header_size, size)."""
    _need(data, off, 8, "chunk header")
    ctype, header_size, size = struct.unpack_from("<HHI", data, off)
    if size < 8 or header_size < 8 or header_size > size:
        raise ArscError("bad chunk header at offset %d: type=0x%04x "
                        "headerSize=%d size=%d" % (off, ctype, header_size, size))
    if off + size > len(data):
        raise ArscError("chunk at offset %d overruns file: size %d, file %d bytes"
                        % (off, size, len(data)))
    return ctype, header_size, size


def _read_utf8_length(data, pos):
    """One length prefix of a UTF-8 pool string. Returns (length, bytes used).
    AOSP encoding: one byte, or two bytes when the high bit is set."""
    _need(data, pos, 1, "utf8 length")
    b0 = data[pos]
    if b0 & 0x80:
        _need(data, pos, 2, "utf8 length")
        return ((b0 & 0x7F) << 8) | data[pos + 1], 2
    return b0, 1


def _read_utf16_length(data, pos):
    """One length prefix of a UTF-16 pool string. Returns (length, bytes used).
    AOSP encoding: one uint16, or two uint16s when the high bit is set."""
    length = _u16(data, pos, "utf16 length")
    if length & 0x8000:
        return _u16(data, pos + 2, "utf16 length"), 4
    return length, 2


class StringPool:
    """A ResStringPool chunk (AOSP ResourceTypes.h).

    UTF-8 pools store each string as [utf16-length][utf8-length][bytes][NUL];
    UTF-16 pools store [length][utf16-units][NUL]. Lengths use the 1-or-2
    unit encodings above.
    """

    def __init__(self, data, offset):
        self.offset = offset
        ctype, header_size, size = _chunk_header(data, offset)
        if ctype != CHUNK_STRING_POOL:
            raise ArscError("expected string pool at offset %d, got type 0x%04x"
                            % (offset, ctype))
        self.size = size
        self.string_count = _u32(data, offset + 8, "stringCount")
        self.style_count = _u32(data, offset + 12, "styleCount")
        self.flags = _u32(data, offset + 16, "string pool flags")
        self.strings_start = _u32(data, offset + 20, "stringsStart")
        self.styles_start = _u32(data, offset + 24, "stylesStart")
        self.is_utf8 = bool(self.flags & POOL_FLAG_UTF8)
        self.is_sorted = bool(self.flags & POOL_FLAG_SORTED)
        offsets_base = offset + header_size
        _need(data, offsets_base, 4 * self.string_count, "string offsets")
        self._offsets = [
            _u32(data, offsets_base + 4 * i, "string offset")
            for i in range(self.string_count)]
        self._data = data
        self._strings = [self._decode(i) for i in range(self.string_count)]

    def __len__(self):
        return self.string_count

    def get(self, index):
        """String at index, or None when out of range (caller decides)."""
        if 0 <= index < len(self._strings):
            return self._strings[index]
        return None

    def _decode(self, index):
        base = self.offset + self.strings_start + self._offsets[index]
        if self.is_utf8:
            _skip, used = _read_utf8_length(self._data, base)
            byte_len, used2 = _read_utf8_length(self._data, base + used)
            start = base + used + used2
            _need(self._data, start, byte_len, "utf8 string bytes")
            return self._data[start:start + byte_len].decode("utf-8", "replace")
        char_len, used = _read_utf16_length(self._data, base)
        start = base + used
        _need(self._data, start, 2 * char_len, "utf16 string bytes")
        return self._data[start:start + 2 * char_len].decode("utf-16-le", "replace")


class ResConfig:
    """A ResTable_config (AOSP ResourceTypes.h).

    Only the leading fields are decoded; the raw bytes are kept so two
    configs can be compared for identity and non-density qualifiers are
    never silently dropped. Density is the uint16 at config offset 14
    (size 4 + mcc 2 + mnc 2 + language 2 + country 2 + orientation 1 +
    touchscreen 1).
    """

    def __init__(self, raw):
        if len(raw) < 4:
            raise ArscError("config too short: %d bytes" % len(raw))
        self.raw = bytes(raw)
        self.size = _u32(raw, 0, "config size")
        if self.size > len(raw):
            raise ArscError("config size %d exceeds %d bytes present"
                            % (self.size, len(raw)))
        self.mcc = _u16(raw, 4, "config mcc") if len(raw) >= 6 else 0
        self.mnc = _u16(raw, 6, "config mnc") if len(raw) >= 8 else 0
        self.language = raw[8:10].decode("latin-1").replace("\x00", "") \
            if len(raw) >= 10 else ""
        self.country = raw[10:12].decode("latin-1").replace("\x00", "") \
            if len(raw) >= 12 else ""
        self.orientation = raw[12] if len(raw) >= 13 else 0
        self.touchscreen = raw[13] if len(raw) >= 14 else 0
        self.density = _u16(raw, 14, "config density") if len(raw) >= 16 else 0

    def is_default(self):
        """True when every field after the size word is zero."""
        return len(self.raw) >= 4 and all(b == 0 for b in self.raw[4:])

    def density_name(self):
        return DENSITY_NAMES.get(self.density, "density-%d" % self.density)

    def describe(self):
        """Short qualifier text, as `aapt2 dump resources` prints it:
        '' for the default config, otherwise the density qualifier name."""
        if self.is_default():
            return ""
        parts = []
        if self.density:
            parts.append(self.density_name())
        if self.mcc or self.mnc:
            parts.append("mcc%d-mnc%d" % (self.mcc, self.mnc))
        if self.language:
            parts.append(self.language + (("-" + self.country) if self.country else ""))
        if not parts:
            return "config(%s)" % self.raw.hex()
        return "-".join(parts)


class ResValue:
    """A Res_value (AOSP ResourceTypes.h): dataType + data, with a STRING
    value resolved against the table's global string pool when possible."""

    def __init__(self, data_type, data, string=None):
        self.data_type = data_type
        self.data = data
        self.string = string  # resolved text for TYPE_STRING, else None

    @property
    def type_name(self):
        return DATA_TYPE_NAMES.get(self.data_type, "0x%02x" % self.data_type)

    def describe(self):
        if self.data_type == TYPE_STRING and self.string is not None:
            return 'STRING "%s"' % self.string
        if self.data_type == TYPE_REFERENCE:
            return "REFERENCE 0x%08x" % self.data
        return "%s 0x%08x" % (self.type_name, self.data)


class Entry:
    """One ResTable_entry: key (entry name), flags, and its value."""

    def __init__(self, index, key_index, key, flags, value, is_complex=False,
                 map_count=0):
        self.index = index
        self.key_index = key_index
        self.key = key            # entry name from the key string pool
        self.flags = flags
        self.value = value        # ResValue, or None for complex entries
        self.is_complex = is_complex
        self.map_count = map_count

    @property
    def is_public(self):
        return bool(self.flags & ENTRY_FLAG_PUBLIC)


class TypeChunk:
    """One ResTable_type chunk: all entries of one type for one config."""

    def __init__(self, type_id, config, entry_count, offsets, entries):
        self.type_id = type_id
        self.config = config
        self.entry_count = entry_count
        self.entry_offsets = offsets  # list of uint32, NO_ENTRY = absent
        self.entries = entries        # dict: entry index -> Entry


class TypeSpec:
    """One ResTable_typeSpec chunk: the per-entry flags of one type."""

    def __init__(self, type_id, entry_count, flags):
        self.type_id = type_id
        self.entry_count = entry_count
        self.flags = flags  # list of uint32, one per entry index

    def flag_for(self, entry_index):
        if 0 <= entry_index < len(self.flags):
            return self.flags[entry_index]
        return None


class Package:
    """One ResTable_package: id, name, type/key string pools, and its
    TypeSpec / Type chunks."""

    def __init__(self, package_id, name, type_strings, key_strings,
                 type_specs, types):
        self.id = package_id
        self.name = name
        self.type_strings = type_strings
        self.key_strings = key_strings
        self.type_specs = type_specs  # list[TypeSpec], file order
        self.types = types            # list[TypeChunk], file order

    def type_name(self, type_id):
        """Type name from the type string pool (pool index = type id - 1)."""
        name = self.type_strings.get(type_id - 1)
        return name if name is not None else "type-%d" % type_id

    def type_id_for(self, type_name):
        for i in range(len(self.type_strings)):
            if self.type_strings.get(i) == type_name:
                return i + 1
        return None

    def spec_for(self, type_id):
        for spec in self.type_specs:
            if spec.type_id == type_id:
                return spec
        return None

    def spec_count(self, type_id):
        return sum(1 for s in self.type_specs if s.type_id == type_id)

    def types_for(self, type_id):
        return [t for t in self.types if t.type_id == type_id]

    def entry_configs(self, type_id, entry_index):
        """[(config, entry)] for one entry id across all Type chunks."""
        out = []
        for chunk in self.types_for(type_id):
            entry = chunk.entries.get(entry_index)
            if entry is not None:
                out.append((chunk.config, entry))
        return out

    def entry_index_for_key(self, type_id, key):
        spec = self.spec_for(type_id)
        if spec is None:
            return None
        for chunk in self.types_for(type_id):
            for index, entry in chunk.entries.items():
                if entry.key == key:
                    return index
        return None


def resource_id(package_id, type_id, entry_index):
    """Compose a resource id: 0xPPTTEEEE."""
    return ((package_id & 0xFF) << 24) | ((type_id & 0xFF) << 16) | (entry_index & 0xFFFF)


def split_resource_id(res_id):
    """Split a resource id into (package id, type id, entry index)."""
    return ((res_id >> 24) & 0xFF, (res_id >> 16) & 0xFF, res_id & 0xFFFF)


class ArscTable:
    """A whole resources.arsc file: global string pool + packages."""

    def __init__(self, data):
        self.data = bytes(data)
        if len(self.data) < 12:
            raise ArscError("arsc too short: %d bytes" % len(self.data))
        ctype, _hs, _size = _chunk_header(self.data, 0)
        if ctype != CHUNK_TABLE:
            raise ArscError("expected ResTable chunk (0x0002) at offset 0, "
                            "got 0x%04x" % ctype)
        self.package_count_declared = _u32(self.data, 8, "packageCount")
        self.string_pool = None
        self.packages = []
        pos = 12
        while pos < len(self.data):
            ctype, _hs, size = _chunk_header(self.data, pos)
            if ctype == CHUNK_STRING_POOL and self.string_pool is None:
                self.string_pool = StringPool(self.data, pos)
            elif ctype == CHUNK_PACKAGE:
                self.packages.append(self._parse_package(pos))
            # Other top-level chunks (e.g. library 0x0203) are skipped.
            pos += size

    def _parse_package(self, offset):
        _ctype, header_size, _size = _chunk_header(self.data, offset)
        package_id = _u32(self.data, offset + 8, "package id")
        name_raw = self.data[offset + 12:offset + 12 + 2 * _PACKAGE_NAME_CHARS]
        name = name_raw.decode("utf-16-le", "replace").split("\x00")[0]
        type_strings_off = _u32(self.data, offset + 268, "typeStrings")
        key_strings_off = _u32(self.data, offset + 276, "keyStrings")
        type_strings = StringPool(self.data, offset + type_strings_off)
        key_strings = StringPool(self.data, offset + key_strings_off)
        type_specs = []
        types = []
        pos = offset + header_size
        end = offset + _size
        while pos < end:
            ctype, chunk_hs, chunk_size = _chunk_header(self.data, pos)
            if ctype == CHUNK_TYPE_SPEC:
                type_specs.append(self._parse_type_spec(pos))
            elif ctype == CHUNK_TYPE:
                types.append(self._parse_type(pos, key_strings))
            # Anything else inside a package is skipped by size.
            pos += chunk_size
        return Package(package_id, name, type_strings, key_strings,
                       type_specs, types)

    def _parse_type_spec(self, offset):
        _ctype, _hs, _size = _chunk_header(self.data, offset)
        type_id = self.data[offset + 8]
        entry_count = _u32(self.data, offset + 12, "typeSpec entryCount")
        flags_base = offset + 16
        _need(self.data, flags_base, 4 * entry_count, "typeSpec flags")
        flags = [_u32(self.data, flags_base + 4 * i, "typeSpec flag")
                 for i in range(entry_count)]
        return TypeSpec(type_id, entry_count, flags)

    def _parse_type(self, offset, key_strings):
        _ctype, header_size, _size = _chunk_header(self.data, offset)
        type_id = self.data[offset + 8]
        entry_count = _u32(self.data, offset + 12, "type entryCount")
        entries_start = _u32(self.data, offset + 16, "type entriesStart")
        config_size = _u32(self.data, offset + 20, "config size")
        config = ResConfig(self.data[offset + 20:offset + 20 + config_size])
        offsets_base = offset + header_size
        _need(self.data, offsets_base, 4 * entry_count, "type entry offsets")
        offsets = [_u32(self.data, offsets_base + 4 * i, "type entry offset")
                   for i in range(entry_count)]
        entries = {}
        for index, entry_off in enumerate(offsets):
            if entry_off == NO_ENTRY:
                continue
            entry_pos = offset + entries_start + entry_off
            entry_size = _u16(self.data, entry_pos, "entry size")
            entry_flags = _u16(self.data, entry_pos + 2, "entry flags")
            key_index = _u32(self.data, entry_pos + 4, "entry key")
            key = key_strings.get(key_index)
            if entry_flags & ENTRY_FLAG_COMPLEX:
                # ResTable_map_entry: entry + parent Res_value + count.
                parent_pos = entry_pos + entry_size
                _need(self.data, parent_pos, 12, "map entry")
                map_count = _u32(self.data, parent_pos + 8, "map count")
                entries[index] = Entry(index, key_index, key, entry_flags,
                                      None, is_complex=True,
                                      map_count=map_count)
            else:
                value_pos = entry_pos + entry_size
                _need(self.data, value_pos, 8, "entry value")
                _vsize = _u16(self.data, value_pos, "value size")
                data_type = self.data[value_pos + 3]
                value_data = _u32(self.data, value_pos + 4, "value data")
                string = None
                if data_type == TYPE_STRING and self.string_pool is not None:
                    string = self.string_pool.get(value_data)
                entries[index] = Entry(
                    index, key_index, key, entry_flags,
                    ResValue(data_type, value_data, string))
        return TypeChunk(type_id, config, entry_count, offsets, entries)

    def lookup(self, res_id):
        """(package, type_name, entry_index, [(config, entry)]) for a
        resource id, or None when the package/type/entry does not exist."""
        package_id, type_id, entry_index = split_resource_id(res_id)
        for package in self.packages:
            if package.id != package_id:
                continue
            if package.spec_for(type_id) is None and not package.types_for(type_id):
                continue
            configs = package.entry_configs(type_id, entry_index)
            if not configs:
                return None
            return package, package.type_name(type_id), entry_index, configs
        return None

    def iter_resources(self):
        """Yield (res_id, package, type_id, type_name, entry_index, key,
        [(config, entry)]) for every entry id present in any Type chunk."""
        for package in self.packages:
            seen = set()
            for chunk in package.types:
                for index, entry in chunk.entries.items():
                    key = (chunk.type_id, index)
                    if key in seen:
                        continue
                    seen.add(key)
                    configs = package.entry_configs(chunk.type_id, index)
                    yield (resource_id(package.id, chunk.type_id, index),
                           package, chunk.type_id,
                           package.type_name(chunk.type_id), index,
                           entry.key, configs)


def parse_arsc(data):
    """Parse resources.arsc bytes. Returns an ArscTable."""
    return ArscTable(data)
