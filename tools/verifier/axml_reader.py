"""Binary Android XML (AXML) reader, written from scratch.

Ground truth: AOSP ``libandroidfw`` ``ResourceTypes.h`` (binary XML format).
This module shares no code or tables with tiecc (independence red lines
I-1/I-2): the parser below was written from the format description and
checked against ``aapt2 dump xmltree`` output, not against tiecc's
``src/manifest/axml.cpp``.

Format sketch (all integers little-endian):

* File header: ``ResChunk_header`` (type ``RES_XML_TYPE`` = 0x0003,
  headerSize 8, size = file size).
* Then a sequence of chunks, each starting with ``ResChunk_header``
  (u16 type, u16 headerSize, u32 size):
  - string pool (0x0001): ``ResStringPool_header`` (headerSize 28):
    stringCount, styleCount, flags, stringsStart, stylesStart, then
    stringCount u32 offsets (relative to stringsStart), then the strings.
    Flags: ``UTF8_FLAG`` = 0x100, ``SORTED_FLAG`` = 0x001.
    UTF-8 string: u8 length (UTF-16 unit count), u8 length (UTF-8 byte
    count), bytes, NUL. Each length is one byte, or two bytes when the
    high bit is set (``(b0 & 0x7f) << 8 | b1``). UTF-16 string: u16
    length (UTF-16 unit count), units, NUL; two u16s when 0x8000 set.
  - resource map (0x0180): array of u32 resource ids, indexed by string
    pool index: ``resMap[nameStringIndex]`` is the framework resource id
    of that attribute name (0x0101xxxx), if the string is an attribute
    name at all.
  - start/end namespace (0x0100/0x0101): ``ResXMLTree_node`` (16 bytes:
    chunk header + lineNumber + comment) + prefix/uri string indices.
  - start element (0x0102): node (16) + ``ResXMLTree_attrExt`` (20):
    ns/name string indices, attributeStart (20), attributeSize (20),
    attributeCount, idIndex, classIndex, styleIndex; then attributes.
  - end element (0x0103): node (16) + ns/name string indices.
  - CDATA (0x0104): node (16) + data string index + ``Res_value``.
* Attribute (20 bytes): ns, name, rawValue string indices (each -1 when
  absent) + ``Res_value`` (size u16 = 8, res0 u8 = 0, dataType u8,
  data u32). Value type codes are ``Res_value`` ``dataType`` values
  (see the ``TYPE_*`` constants below, with their ``ResourceTypes.h``
  names).

The parser is deliberately non-fatal: structural problems that do not
prevent continuing are recorded in ``AxmlDocument.problems`` so the
checks (A3/A5) can report each one instead of dying on the first.
``AxmlError`` is raised only when parsing cannot continue at all
(wrong file magic, truncation of a chunk header, ...).
"""
import struct

# ---------------------------------------------------------------------------
# Chunk types (AOSP ResourceTypes.h: ResChunk_header / ResXMLTree_*).
# ---------------------------------------------------------------------------
RES_XML_TYPE = 0x0003                    # file header
RES_STRING_POOL_TYPE = 0x0001            # string pool
RES_XML_RESOURCE_MAP_TYPE = 0x0180       # resource map
RES_XML_START_NAMESPACE_TYPE = 0x0100
RES_XML_END_NAMESPACE_TYPE = 0x0101
RES_XML_START_ELEMENT_TYPE = 0x0102
RES_XML_END_ELEMENT_TYPE = 0x0103
RES_XML_CDATA_TYPE = 0x0104

# String pool flags (ResStringPool_header).
STRING_POOL_SORTED_FLAG = 0x0001
STRING_POOL_UTF8_FLAG = 0x0100

# ---------------------------------------------------------------------------
# Res_value dataType codes (AOSP ResourceTypes.h, struct Res_value).
# ---------------------------------------------------------------------------
TYPE_NULL = 0x00
TYPE_REFERENCE = 0x01       # data is a resource id, e.g. 0x7f010000
TYPE_ATTRIBUTE = 0x02       # data is an attribute resource id
TYPE_STRING = 0x03          # data is a string-pool index
TYPE_FLOAT = 0x04
TYPE_DIMENSION = 0x05
TYPE_FRACTION = 0x06
TYPE_DYNAMIC_REFERENCE = 0x07
TYPE_DYNAMIC_ATTRIBUTE = 0x08
TYPE_INT_DEC = 0x10         # data is a signed decimal int
TYPE_INT_HEX = 0x11         # data is a hex int
TYPE_INT_BOOLEAN = 0x12     # data is 0 (false) or 1 (true)
TYPE_INT_COLOR_ARGB8 = 0x1c
TYPE_INT_COLOR_RGB8 = 0x1d
TYPE_INT_COLOR_ARGB4 = 0x1e
TYPE_INT_COLOR_RGB4 = 0x1f

TYPE_NAMES = {
    TYPE_NULL: "NULL",
    TYPE_REFERENCE: "REFERENCE",
    TYPE_ATTRIBUTE: "ATTRIBUTE",
    TYPE_STRING: "STRING",
    TYPE_FLOAT: "FLOAT",
    TYPE_DIMENSION: "DIMENSION",
    TYPE_FRACTION: "FRACTION",
    TYPE_DYNAMIC_REFERENCE: "DYNAMIC_REFERENCE",
    TYPE_DYNAMIC_ATTRIBUTE: "DYNAMIC_ATTRIBUTE",
    TYPE_INT_DEC: "INT_DEC",
    TYPE_INT_HEX: "INT_HEX",
    TYPE_INT_BOOLEAN: "INT_BOOLEAN",
    TYPE_INT_COLOR_ARGB8: "INT_COLOR_ARGB8",
    TYPE_INT_COLOR_RGB8: "INT_COLOR_RGB8",
    TYPE_INT_COLOR_ARGB4: "INT_COLOR_ARGB4",
    TYPE_INT_COLOR_RGB4: "INT_COLOR_RGB4",
}

ANDROID_NS_URI = "http://schemas.android.com/apk/res/android"

# Expected structural constants (A5's ground truth, same source).
FILE_HEADER_SIZE = 8
STRING_POOL_HEADER_SIZE = 28
RESOURCE_MAP_HEADER_SIZE = 8
NODE_SIZE = 16              # ResXMLTree_node: chunk header + line + comment
NAMESPACE_CHUNK_SIZE = 24   # node + prefix + uri
END_ELEMENT_CHUNK_SIZE = 24  # node + ns + name
ATTR_EXT_SIZE = 20          # ResXMLTree_attrExt
ATTRIBUTE_SIZE = 20         # ResXMLTree_attribute (ns/name/raw + Res_value)
RES_VALUE_SIZE = 8


class AxmlError(Exception):
    """Raised when the bytes cannot be parsed as AXML at all."""


def _read_len8(data, pos, end):
    """Read an AXML UTF-8 length prefix (1 or 2 bytes). Returns (value, pos)."""
    if pos >= end:
        raise AxmlError("string length prefix past end of pool at %d" % pos)
    b0 = data[pos]
    if b0 & 0x80:
        if pos + 1 >= end:
            raise AxmlError("truncated 2-byte string length at %d" % pos)
        return ((b0 & 0x7F) << 8) | data[pos + 1], pos + 2
    return b0, pos + 1


def _read_len16(data, pos, end):
    """Read an AXML UTF-16 length prefix (1 or 2 u16s). Returns (value, pos)."""
    if pos + 2 > end:
        raise AxmlError("string length prefix past end of pool at %d" % pos)
    (v,) = struct.unpack_from("<H", data, pos)
    if v & 0x8000:
        if pos + 4 > end:
            raise AxmlError("truncated 2-u16 string length at %d" % pos)
        (v2,) = struct.unpack_from("<H", data, pos + 2)
        return ((v & 0x7FFF) << 16) | v2, pos + 4
    return v, pos + 2


class ResValue(object):
    """One Res_value: (size, res0, dataType, data)."""

    __slots__ = ("size", "res0", "data_type", "data")

    def __init__(self, size, res0, data_type, data):
        self.size = size
        self.res0 = res0
        self.data_type = data_type
        self.data = data

    @property
    def type_name(self):
        return TYPE_NAMES.get(self.data_type,
                              "UNKNOWN(0x%02x)" % self.data_type)

    def describe(self, pool):
        """Human-readable value, as aapt2 would show it."""
        if self.data_type == TYPE_STRING:
            text = pool.get(self.data) if pool is not None else None
            return '"%s"' % (text if text is not None else "?str%d" % self.data)
        if self.data_type == TYPE_REFERENCE:
            return "@0x%08x" % self.data
        if self.data_type == TYPE_INT_BOOLEAN:
            return "true" if self.data else "false"
        if self.data_type == TYPE_INT_DEC:
            return str(struct.unpack("<i", struct.pack("<I", self.data))[0])
        if self.data_type == TYPE_INT_HEX:
            return "0x%x" % self.data
        if self.data_type == TYPE_FLOAT:
            return repr(struct.unpack("<f", struct.pack("<I", self.data))[0])
        return "0x%08x" % self.data

    def __repr__(self):
        return "ResValue(%s, 0x%08x)" % (self.type_name, self.data)


class StringPool(object):
    """A ResStringPool: decoded strings plus the raw layout facts."""

    def __init__(self):
        self.strings = []       # decoded strings, in pool order
        self.offsets = []       # raw u32 offsets, in pool order
        self.flags = 0
        self.count = 0
        self.style_count = 0
        self.strings_start = 0  # chunk-relative offset of string data
        self.styles_start = 0
        self.chunk_offset = 0
        self.chunk_size = 0

    @property
    def is_utf8(self):
        return bool(self.flags & STRING_POOL_UTF8_FLAG)

    @property
    def is_sorted(self):
        return bool(self.flags & STRING_POOL_SORTED_FLAG)

    def get(self, index):
        if 0 <= index < len(self.strings):
            return self.strings[index]
        return None


class Attribute(object):
    """One ResXMLTree_attribute: ns/name/rawValue + typed value."""

    __slots__ = ("ns_idx", "name_idx", "raw_idx", "value", "ns", "name",
                 "raw", "res_id")

    def __init__(self, ns_idx, name_idx, raw_idx, value):
        self.ns_idx = ns_idx
        self.name_idx = name_idx
        self.raw_idx = raw_idx
        self.value = value
        self.ns = None        # resolved namespace URI string (None = no ns)
        self.name = None      # resolved attribute name
        self.raw = None       # resolved rawValue string (None = absent)
        self.res_id = None    # resource-map id for name_idx (None = unknown)

    @property
    def is_android_ns(self):
        return self.ns == ANDROID_NS_URI

    def qualified_name(self):
        return ("android:" + self.name) if self.is_android_ns else self.name

    def __repr__(self):
        return "Attribute(%s=%s)" % (
            self.qualified_name(),
            self.value.describe(None) if self.value else "?")


class Element(object):
    """One START_ELEMENT node with its attributes and children."""

    def __init__(self, name, name_idx, ns, ns_idx, line):
        self.name = name
        self.name_idx = name_idx
        self.ns = ns
        self.ns_idx = ns_idx
        self.line = line
        self.attrs = []       # list[Attribute], in file order
        self.children = []    # list[Element]
        self.parent = None
        # Raw ResXMLTree_attrExt fields (A5 checks them via the document).
        self.attr_start = None
        self.attr_size = None
        self.attr_count = None
        self.id_index = None
        self.class_index = None
        self.style_index = None

    @property
    def path(self):
        parts = []
        node = self
        while node is not None:
            parts.append(node.name)
            node = node.parent
        return "/".join(reversed(parts))

    def attr(self, name, ns=ANDROID_NS_URI):
        """First attribute with this name (and namespace), or None."""
        for a in self.attrs:
            if a.name == name and (ns is None or a.ns == ns):
                return a
        return None

    def attrs_named(self, name):
        return [a for a in self.attrs if a.name == name]

    def attr_names(self):
        return [a.qualified_name() for a in self.attrs]

    def __repr__(self):
        return "Element(%s, %d attrs)" % (self.path, len(self.attrs))


class ChunkInfo(object):
    """One chunk header as found in the file (A5 walks these)."""

    __slots__ = ("offset", "type", "header_size", "size")

    def __init__(self, offset, ctype, header_size, size):
        self.offset = offset
        self.type = ctype
        self.header_size = header_size
        self.size = size

    def __repr__(self):
        return ("Chunk(@%d type=0x%04x hs=%d size=%d)"
                % (self.offset, self.type, self.header_size, self.size))


class AxmlDocument(object):
    """A parsed AXML file: string pool, resource map, element tree."""

    def __init__(self, data):
        self.data = data
        self.string_pool = StringPool()
        self.resource_map = []  # list[int], indexed by string-pool index
        self.root = None
        self.elements = []      # flat list, document order
        self.namespaces = []    # list[(prefix, uri)] in file order
        self.chunks = []        # list[ChunkInfo], file order
        self.problems = []      # non-fatal structural problems (A3/A5)

    # -- queries ---------------------------------------------------------
    def find_elements(self, name):
        return [e for e in self.elements if e.name == name]

    def find_element(self, path):
        for e in self.elements:
            if e.path == path:
                return e
        return None

    def attr_res_id(self, attr):
        """Framework resource id of an attribute via the resource map."""
        if 0 <= attr.name_idx < len(self.resource_map):
            return self.resource_map[attr.name_idx]
        return None


def _decode_pool_string(data, start, end, is_utf8, index, problems):
    """Decode one string-pool entry at absolute offset ``start``.

    Returns (text, next_offset). On any defect records a problem and
    returns ("", start) so the caller can continue with the next string.
    """
    try:
        pos = start
        if is_utf8:
            _char_len, pos = _read_len8(data, pos, end)
            byte_len, pos = _read_len8(data, pos, end)
            if pos + byte_len > end:
                raise AxmlError("UTF-8 string %d overruns pool" % index)
            raw = data[pos:pos + byte_len]
            if pos + byte_len >= end or data[pos + byte_len] != 0:
                raise AxmlError("UTF-8 string %d missing NUL terminator"
                                % index)
            text = raw.decode("utf-8")  # strict: bad bytes are a defect
            if text.encode("utf-8") != raw:
                raise AxmlError("UTF-8 string %d does not round-trip"
                                % index)
            return text, pos + byte_len + 1
        char_len, pos = _read_len16(data, pos, end)
        if pos + char_len * 2 > end:
            raise AxmlError("UTF-16 string %d overruns pool" % index)
        raw = data[pos:pos + char_len * 2]
        if pos + char_len * 2 + 2 > end or \
                struct.unpack_from("<H", data, pos + char_len * 2)[0] != 0:
            raise AxmlError("UTF-16 string %d missing NUL terminator" % index)
        text = raw.decode("utf-16-le")
        if text.encode("utf-16-le") != raw:
            raise AxmlError("UTF-16 string %d does not round-trip" % index)
        return text, pos + char_len * 2 + 2
    except (AxmlError, UnicodeDecodeError, struct.error) as exc:
        problems.append("string pool: string %d undecodable (%s)" % (index, exc))
        return "", start


def _parse_string_pool(doc, data, off, size, header_size):
    pool = doc.string_pool
    pool.chunk_offset = off
    pool.chunk_size = size
    if header_size != STRING_POOL_HEADER_SIZE:
        doc.problems.append(
            "string pool @%d: headerSize %d != %d"
            % (off, header_size, STRING_POOL_HEADER_SIZE))
    if size < STRING_POOL_HEADER_SIZE:
        raise AxmlError("string pool chunk @%d too small (%d)" % (off, size))
    (count, style_count, flags, strings_start, styles_start) = \
        struct.unpack_from("<IIIII", data, off + 8)
    pool.count = count
    pool.style_count = style_count
    pool.flags = flags
    pool.strings_start = strings_start
    pool.styles_start = styles_start
    end = off + size
    if strings_start < STRING_POOL_HEADER_SIZE + 4 * count + 4 * style_count:
        doc.problems.append(
            "string pool @%d: stringsStart %d overlaps offsets array "
            "(%d strings, %d styles)" % (off, strings_start, count, style_count))
    if strings_start >= size:
        doc.problems.append(
            "string pool @%d: stringsStart %d outside chunk (size %d)"
            % (off, strings_start, size))
    if style_count == 0 and styles_start != 0:
        doc.problems.append(
            "string pool @%d: stylesStart %d with styleCount 0"
            % (off, styles_start))
    if style_count > 0 and (styles_start == 0 or styles_start >= size):
        doc.problems.append(
            "string pool @%d: stylesStart %d outside chunk (size %d)"
            % (off, styles_start, size))
    offsets_off = off + STRING_POOL_HEADER_SIZE
    if offsets_off + 4 * count > len(data):
        raise AxmlError("string pool offsets array overruns file")
    pool.offsets = list(struct.unpack_from("<%dI" % count, data, offsets_off)) \
        if count else []
    strings_base = off + strings_start
    for i, rel in enumerate(pool.offsets):
        if rel >= size - strings_start:
            doc.problems.append(
                "string pool: string %d offset %d outside string data "
                "(chunk size %d, stringsStart %d)" % (i, rel, size, strings_start))
            pool.strings.append("")
            continue
        text, _ = _decode_pool_string(data, strings_base + rel, end,
                                      pool.is_utf8, i, doc.problems)
        pool.strings.append(text)
    if pool.is_sorted and pool.strings != sorted(pool.strings):
        doc.problems.append(
            "string pool: SORTED flag set but strings are not sorted")


def _parse_resource_map(doc, data, off, size, header_size):
    if header_size != RESOURCE_MAP_HEADER_SIZE:
        doc.problems.append(
            "resource map @%d: headerSize %d != %d"
            % (off, header_size, RESOURCE_MAP_HEADER_SIZE))
    if (size - header_size) % 4 != 0:
        doc.problems.append(
            "resource map @%d: size %d leaves a partial id" % (off, size))
    count = (size - header_size) // 4
    doc.resource_map = list(struct.unpack_from("<%dI" % count, data,
                                               off + header_size)) if count else []


def _node_fields(data, off):
    """ResXMLTree_node fields after the chunk header: (line, comment)."""
    return struct.unpack_from("<Ii", data, off + 8)


def _resolve(doc, index):
    """String-pool lookup; None for -1, '?' placeholder when out of range."""
    if index in (-1, 0xFFFFFFFF):
        return None
    text = doc.string_pool.get(index)
    if text is None:
        doc.problems.append("string index %d out of range (pool has %d)"
                            % (index, len(doc.string_pool.strings)))
        return "?str%d" % index
    return text


def _parse_start_element(doc, data, off, size, header_size):
    line, _comment = _node_fields(data, off)
    if size < NODE_SIZE + ATTR_EXT_SIZE:
        raise AxmlError("START_ELEMENT chunk @%d too small (%d)" % (off, size))
    (ns_idx, name_idx, attr_start, attr_size, attr_count,
     id_index, class_index, style_index) = struct.unpack_from(
        "<iiHHHHHH", data, off + NODE_SIZE)
    elem = Element(_resolve(doc, name_idx), name_idx,
                   _resolve(doc, ns_idx), ns_idx, line)
    elem.attr_start = attr_start
    elem.attr_size = attr_size
    elem.attr_count = attr_count
    elem.id_index = id_index
    elem.class_index = class_index
    elem.style_index = style_index
    if header_size != NODE_SIZE:
        doc.problems.append(
            "START_ELEMENT @%d (%s): headerSize %d != %d"
            % (off, elem.name, header_size, NODE_SIZE))
    if attr_start != ATTR_EXT_SIZE:
        doc.problems.append(
            "START_ELEMENT @%d (%s): attributeStart %d != %d"
            % (off, elem.name, attr_start, ATTR_EXT_SIZE))
    if attr_size != ATTRIBUTE_SIZE:
        doc.problems.append(
            "START_ELEMENT @%d (%s): attributeSize %d != %d"
            % (off, elem.name, attr_size, ATTRIBUTE_SIZE))
    if size != NODE_SIZE + ATTR_EXT_SIZE + attr_count * ATTRIBUTE_SIZE:
        doc.problems.append(
            "START_ELEMENT @%d (%s): chunk size %d != 16+20+%d*20 (%d)"
            % (off, elem.name, size, attr_count,
               NODE_SIZE + ATTR_EXT_SIZE + attr_count * ATTRIBUTE_SIZE))
    attrs_base = off + NODE_SIZE + attr_start
    for i in range(attr_count):
        pos = attrs_base + i * attr_size
        if pos + ATTRIBUTE_SIZE > off + size or pos + ATTRIBUTE_SIZE > len(data):
            doc.problems.append(
                "START_ELEMENT @%d (%s): attribute %d overruns chunk"
                % (off, elem.name, i))
            break
        (a_ns, a_name, a_raw, v_size, v_res0, v_type, v_data) = \
            struct.unpack_from("<iiiHBBI", data, pos)
        value = ResValue(v_size, v_res0, v_type, v_data)
        if v_size != RES_VALUE_SIZE:
            doc.problems.append(
                "element %s attribute %d: Res_value size %d != %d"
                % (elem.path, i, v_size, RES_VALUE_SIZE))
        if v_res0 != 0:
            doc.problems.append(
                "element %s attribute %d: Res_value res0 %d != 0"
                % (elem.path, i, v_res0))
        attr = Attribute(a_ns, a_name, a_raw, value)
        attr.ns = _resolve(doc, a_ns)
        attr.name = _resolve(doc, a_name)
        attr.raw = _resolve(doc, a_raw)
        attr.res_id = doc.attr_res_id(attr)
        elem.attrs.append(attr)
    return elem


def parse_axml(data):
    """Parse AXML bytes into an AxmlDocument.

    Raises AxmlError only when parsing cannot continue; lesser defects
    land in ``document.problems`` for the A3/A5 checks to report.
    """
    if len(data) < FILE_HEADER_SIZE:
        raise AxmlError("file too short for an AXML header (%d bytes)"
                        % len(data))
    ctype, header_size, size = struct.unpack_from("<HHI", data, 0)
    if ctype != RES_XML_TYPE:
        raise AxmlError("not an AXML file: file type 0x%04x != 0x%04x"
                        % (ctype, RES_XML_TYPE))
    if header_size != FILE_HEADER_SIZE:
        raise AxmlError("file headerSize %d != %d" % (header_size,
                                                      FILE_HEADER_SIZE))
    if size != len(data):
        raise AxmlError("file chunk size %d != file length %d"
                        % (size, len(data)))
    doc = AxmlDocument(data)
    doc.chunks.append(ChunkInfo(0, ctype, header_size, size))
    off = FILE_HEADER_SIZE
    stack = []  # open elements, innermost last
    while off < len(data):
        if off + 8 > len(data):
            doc.problems.append("trailing %d bytes after last chunk"
                                % (len(data) - off))
            break
        ctype, header_size, size = struct.unpack_from("<HHI", data, off)
        if size < 8 or off + size > len(data):
            raise AxmlError(
                "chunk @%d type 0x%04x has impossible size %d (file %d)"
                % (off, ctype, size, len(data)))
        doc.chunks.append(ChunkInfo(off, ctype, header_size, size))
        if ctype == RES_STRING_POOL_TYPE:
            _parse_string_pool(doc, data, off, size, header_size)
        elif ctype == RES_XML_RESOURCE_MAP_TYPE:
            _parse_resource_map(doc, data, off, size, header_size)
        elif ctype == RES_XML_START_NAMESPACE_TYPE:
            if size != NAMESPACE_CHUNK_SIZE or header_size != NODE_SIZE:
                doc.problems.append(
                    "START_NAMESPACE @%d: headerSize %d / size %d "
                    "(expected 16 / 24)" % (off, header_size, size))
            _line, _comment = _node_fields(data, off)
            prefix_idx, uri_idx = struct.unpack_from("<ii", data, off + 16)
            doc.namespaces.append((_resolve(doc, prefix_idx),
                                   _resolve(doc, uri_idx)))
        elif ctype == RES_XML_END_NAMESPACE_TYPE:
            if size != NAMESPACE_CHUNK_SIZE or header_size != NODE_SIZE:
                doc.problems.append(
                    "END_NAMESPACE @%d: headerSize %d / size %d "
                    "(expected 16 / 24)" % (off, header_size, size))
        elif ctype == RES_XML_START_ELEMENT_TYPE:
            elem = _parse_start_element(doc, data, off, size, header_size)
            if stack:
                elem.parent = stack[-1]
                stack[-1].children.append(elem)
            else:
                doc.root = elem
            stack.append(elem)
            doc.elements.append(elem)
        elif ctype == RES_XML_END_ELEMENT_TYPE:
            if size != END_ELEMENT_CHUNK_SIZE or header_size != NODE_SIZE:
                doc.problems.append(
                    "END_ELEMENT @%d: headerSize %d / size %d "
                    "(expected 16 / 24)" % (off, header_size, size))
            if size >= NODE_SIZE + 8:
                ns_idx, name_idx = struct.unpack_from("<ii", data, off + 16)
                name = _resolve(doc, name_idx)
                if not stack:
                    doc.problems.append(
                        "END_ELEMENT @%d (%s) with no open element"
                        % (off, name))
                elif stack[-1].name != name:
                    doc.problems.append(
                        "END_ELEMENT @%d (%s) closes %s, not %s"
                        % (off, name, stack[-1].name, name))
                    stack.pop()
                else:
                    stack.pop()
            else:
                doc.problems.append("END_ELEMENT @%d too small" % off)
        elif ctype == RES_XML_CDATA_TYPE:
            if header_size != NODE_SIZE:
                doc.problems.append(
                    "CDATA @%d: headerSize %d != %d"
                    % (off, header_size, NODE_SIZE))
        else:
            doc.problems.append("unknown chunk type 0x%04x @%d (size %d)"
                                % (ctype, off, size))
        off += size
    if stack:
        doc.problems.append("unclosed elements at end of file: %s"
                            % ", ".join(e.path for e in stack))
    return doc


def parse_axml_file(path):
    """Parse an AXML file from disk."""
    with open(path, "rb") as fh:
        return parse_axml(fh.read())
