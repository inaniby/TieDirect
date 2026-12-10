"""ZIP container parsing, written from scratch per the ZIP APPNOTE spec.

Used both to unpack APKs (V-1) and for the Z1 ordering/alignment checks (V-6).
Parses the End Of Central Directory + central directory + local headers by
hand; decompression uses only Python's stdlib zlib (DEFLATE) and stored entries
are copied raw. This is not tiecc code and shares no tables with it (I-1/I-2).
"""
import struct
import zlib
from dataclasses import dataclass, field


@dataclass
class ZipEntry:
    name: str
    method: int            # 0 = stored, 8 = deflated
    compressed_size: int
    size: int              # uncompressed size
    local_header_offset: int
    external_attr: int = 0
    data_offset: int = 0   # offset of the entry data in the file
    data: bytes = b""      # decompressed content (filled by read_entry)


def find_eocd(data):
    """Locate the End Of Central Directory record. Returns its offset."""
    # EOCD signature PK\x05\x06, comment up to 65535 bytes; scan from the end.
    sig = b"PK\x05\x06"
    start = max(0, len(data) - 65557)
    idx = data.rfind(sig, start)
    if idx < 0:
        raise ValueError("no End Of Central Directory record found")
    return idx


def read_central_directory(data):
    """Parse the central directory. Returns a list of ZipEntry (data not read)."""
    eocd = find_eocd(data)
    (_sig, _disk, cd_disk, cd_entries_disk, cd_entries, cd_size, cd_offset,
     _comment_len) = struct.unpack_from("<IHHHHIIH", data, eocd)
    entries = []
    pos = cd_offset
    for _ in range(cd_entries):
        if data[pos:pos + 4] != b"PK\x01\x02":
            raise ValueError("bad central directory signature at offset %d" % pos)
        (ver_made, ver_need, flags, method, _mtime, _mdate, _crc,
         comp_size, size, name_len, extra_len, comment_len, _disk_start,
         _int_attr, ext_attr, local_off) = struct.unpack_from("<HHHHHHIIIHHHHHII", data, pos + 4)
        name = data[pos + 46:pos + 46 + name_len].decode("utf-8", "replace")
        entries.append(ZipEntry(name=name, method=method, compressed_size=comp_size,
                                size=size, local_header_offset=local_off,
                                external_attr=ext_attr))
        pos += 46 + name_len + extra_len + comment_len
    return entries


def read_entry(data, entry):
    """Read and decompress one entry's data. Fills entry.data and data_offset."""
    off = entry.local_header_offset
    if data[off:off + 4] != b"PK\x03\x04":
        raise ValueError("bad local header signature for %s" % entry.name)
    name_len, extra_len = struct.unpack_from("<HH", data, off + 26)
    data_off = off + 30 + name_len + extra_len
    entry.data_offset = data_off
    raw = data[data_off:data_off + entry.compressed_size]
    if entry.method == 0:
        entry.data = raw
    elif entry.method == 8:
        entry.data = zlib.decompress(raw, -15)
    else:
        raise ValueError("unsupported compression method %d for %s" % (entry.method, entry.name))
    if len(entry.data) != entry.size:
        raise ValueError("size mismatch for %s: header %d, actual %d"
                         % (entry.name, entry.size, len(entry.data)))
    return entry


def read_zip(path):
    """Read a ZIP/APK file. Returns (entries, raw_bytes)."""
    with open(path, "rb") as fh:
        data = fh.read()
    entries = read_central_directory(data)
    for entry in entries:
        read_entry(data, entry)
    return entries, data


def zip_entry_names(entries):
    return [e.name for e in entries]
