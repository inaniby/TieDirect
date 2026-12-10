// ZIP assembly (design §6.5) + central-directory parsing.
#include "packaging/zip_writer.h"

#include <algorithm>

#ifdef TIECC_HAVE_ZLIB
#include <zlib.h>
#endif

#include "packaging/diag_util.h"
#include "packaging/hash_util.h"

namespace tiedirect {

namespace {
using namespace packaging_detail;

void Put16(std::vector<uint8_t>* out, uint16_t v) {
  out->push_back(static_cast<uint8_t>(v & 0xFF));
  out->push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}
void Put32(std::vector<uint8_t>* out, uint32_t v) {
  out->push_back(static_cast<uint8_t>(v & 0xFF));
  out->push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
  out->push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
  out->push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}
uint16_t Rd16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] | (p[1] << 8));
}
uint32_t Rd32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}
bool StartsWith(const std::string& s, const std::string& prefix) {
  return s.size() >= prefix.size() &&
         s.compare(0, prefix.size(), prefix) == 0;
}
}  // namespace

int zip_entry_order_rank(const std::string& name) {
  if (name == "AndroidManifest.xml") return 0;
  // D-INT-129（设计 §5.3）：resources.arsc 紧跟 Manifest。
  if (name == "resources.arsc") return 1;
  if (StartsWith(name, "res/")) return 2;
  if (StartsWith(name, "assets/")) return 3;
  if (StartsWith(name, "lib/")) return 4;
  if (name == "classes.dex") return 5;
  // W7 multidex: classes2.dex, classes3.dex, ... rank with the main
  // dex (5); numeric order is handled by the sort comparator below
  // (lexical order would put classes10.dex before classes2.dex).
  if (StartsWith(name, "classes") &&
      name.size() > 7 + 4 &&
      name.compare(name.size() - 4, 4, ".dex") == 0) {
    bool digits = true;
    for (size_t i = 7; i + 4 < name.size(); ++i)
      if (name[i] < '0' || name[i] > '9') digits = false;
    if (digits) return 5;
  }
  if (StartsWith(name, "META-INF/")) return 6;
  return 7;
}

// DEX 编号：classes.dex → 1，classesN.dex → N，其余 → -1。
int dex_entry_number(const std::string& name) {
  if (name == "classes.dex") return 1;
  if (!StartsWith(name, "classes") || name.size() <= 7 + 4 ||
      name.compare(name.size() - 4, 4, ".dex") != 0)
    return -1;
  int n = 0;
  for (size_t i = 7; i + 4 < name.size(); ++i) {
    if (name[i] < '0' || name[i] > '9') return -1;
    n = n * 10 + (name[i] - '0');
  }
  return n < 2 ? -1 : n;
}

std::vector<uint8_t> deflate_stored(const std::vector<uint8_t>& data) {
  std::vector<uint8_t> out;
  size_t pos = 0;
  if (data.empty()) {
    out.push_back(0x01);  // BFINAL=1, BTYPE=00
    out.push_back(0x00);
    out.push_back(0x00);
    out.push_back(0xFF);
    out.push_back(0xFF);
    return out;
  }
  while (pos < data.size()) {
    size_t chunk = std::min<size_t>(65535, data.size() - pos);
    bool final_block = (pos + chunk == data.size());
    out.push_back(final_block ? 0x01 : 0x00);
    uint16_t len = static_cast<uint16_t>(chunk);
    Put16(&out, len);
    Put16(&out, static_cast<uint16_t>(~len));
    out.insert(out.end(), data.begin() + pos, data.begin() + pos + chunk);
    pos += chunk;
  }
  return out;
}

bool inflate_stored_blocks(const uint8_t* data, size_t len,
                           std::vector<uint8_t>* out) {
  out->clear();
  size_t bit_pos = 0;  // bit offset into `data`
  auto read_bits = [&](int n, uint32_t* v) -> bool {
    *v = 0;
    for (int i = 0; i < n; ++i) {
      size_t byte = bit_pos / 8;
      int bit = static_cast<int>(bit_pos % 8);
      if (byte >= len) return false;
      if ((data[byte] >> bit) & 1) *v |= (1u << i);
      ++bit_pos;
    }
    return true;
  };
  while (true) {
    uint32_t bfinal = 0, btype = 0;
    if (!read_bits(1, &bfinal) || !read_bits(2, &btype)) return false;
    if (btype != 0) return false;  // only stored blocks
    bit_pos = ((bit_pos + 7) / 8) * 8;  // align to byte
    size_t p = bit_pos / 8;
    if (p + 4 > len) return false;
    uint16_t chunk_len = Rd16(data + p);
    uint16_t nlen = Rd16(data + p + 2);
    if (static_cast<uint16_t>(~chunk_len) != nlen) return false;
    p += 4;
    if (p + chunk_len > len) return false;
    out->insert(out->end(), data + p, data + p + chunk_len);
    bit_pos = (p + chunk_len) * 8;
    if (bfinal) {
      if (bit_pos / 8 != len) return false;  // trailing garbage
      return true;
    }
  }
}

bool inflate_entry_data(const uint8_t* data, size_t len,
                        size_t expected_size, std::vector<uint8_t>* out) {
  out->clear();
#ifdef TIECC_HAVE_ZLIB
  out->resize(expected_size);
  uint8_t dummy = 0;
  z_stream zs{};
  zs.next_in = const_cast<Bytef*>(data);
  zs.avail_in = static_cast<uInt>(len);
  zs.next_out = expected_size == 0 ? &dummy : out->data();
  zs.avail_out = static_cast<uInt>(expected_size);
  if (inflateInit2(&zs, -15) != Z_OK) return false;
  int ret = inflate(&zs, Z_FINISH);
  bool ok = (ret == Z_STREAM_END && zs.total_out == expected_size);
  inflateEnd(&zs);
  if (!ok) out->clear();
  return ok;
#else
  (void)expected_size;
  return inflate_stored_blocks(data, len, out);
#endif
}

bool deflate_zlib_available() {
#ifdef TIECC_HAVE_ZLIB
  return true;
#else
  return false;
#endif
}

bool assemble_zip(const std::vector<ZipEntrySpec>& entries,
                  std::vector<uint8_t>* out, Diagnostics& diags) {
  std::vector<ZipEntrySpec> sorted = entries;
  std::sort(sorted.begin(), sorted.end(),
            [](const ZipEntrySpec& a, const ZipEntrySpec& b) {
              int ra = zip_entry_order_rank(a.name);
              int rb = zip_entry_order_rank(b.name);
              if (ra != rb) return ra < rb;
              // W7: dex entries order numerically (classes.dex,
              // classes2.dex, ..., classes10.dex), not lexically.
              int da = dex_entry_number(a.name);
              int db = dex_entry_number(b.name);
              if (da >= 0 && db >= 0 && da != db) return da < db;
              return a.name < b.name;
            });
  for (size_t i = 1; i < sorted.size(); ++i) {
    if (sorted[i].name == sorted[i - 1].name) {
      ReportError(diags, "PKG-403",
                  "ZIP 条目重名: " + sorted[i].name);
      return false;
    }
  }
  struct Written {
    ZipEntrySpec spec;
    std::vector<uint8_t> payload;
    uint32_t crc = 0;
    uint32_t local_offset = 0;
    uint16_t extra_len = 0;
  };
  std::vector<Written> written;
  std::vector<uint8_t> buf;
  for (const auto& e : sorted) {
    Written w;
    w.spec = e;
    w.crc = Crc32Ieee(e.data);
    if (e.method == 0) {
      w.payload = e.data;
    } else if (e.method == 8) {
      w.payload = deflate_stored(e.data);
    } else {
      ReportError(diags, "PKG-403",
                  "不支持的 ZIP 压缩方法: " + std::to_string(e.method));
      return false;
    }
    if (e.data.size() > 0xFFFFFFFFull || w.payload.size() > 0xFFFFFFFFull) {
      ReportError(diags, "PKG-402", "ZIP 条目超过 4 GiB: " + e.name);
      return false;
    }
    // Alignment: pad the local header's extra field so the payload
    // starts at a multiple of `alignment`. Extra field ID 0xD935 is
    // the Android zipalign alignment marker.
    uint16_t extra_len = 0;
    if (e.alignment > 1) {
      size_t header_size = 30 + e.name.size();
      size_t data_start = buf.size() + header_size + 4;  // + extra header
      size_t pad = (e.alignment - (data_start % e.alignment)) % e.alignment;
      extra_len = static_cast<uint16_t>(4 + pad);
      w.extra_len = extra_len;
      if (buf.size() + header_size + extra_len + w.payload.size() >
          0xFFFFFFFFull) {
        ReportError(diags, "PKG-403", "ZIP 对齐失败: " + e.name);
        return false;
      }
    }
    w.local_offset = static_cast<uint32_t>(buf.size());
    Put32(&buf, 0x04034b50u);  // local file header
    Put16(&buf, e.method == 8 ? 20 : 10);  // version needed
    Put16(&buf, kZipFlagUtf8);  // flags: UTF-8 entry names (D-INT-39)
    Put16(&buf, e.method);
    Put16(&buf, kZipFixedDosTime);
    Put16(&buf, kZipFixedDosDate);
    Put32(&buf, w.crc);
    Put32(&buf, static_cast<uint32_t>(w.payload.size()));
    Put32(&buf, static_cast<uint32_t>(e.data.size()));
    Put16(&buf, static_cast<uint16_t>(e.name.size()));
    Put16(&buf, w.extra_len);
    buf.insert(buf.end(), e.name.begin(), e.name.end());
    if (w.extra_len > 0) {
      Put16(&buf, 0xD935);  // zipalign alignment extra field
      Put16(&buf, static_cast<uint16_t>(w.extra_len - 4));
      for (uint16_t i = 0; i < w.extra_len - 4; ++i) buf.push_back(0);
    }
    buf.insert(buf.end(), w.payload.begin(), w.payload.end());
    written.push_back(std::move(w));
  }
  uint32_t cd_offset = static_cast<uint32_t>(buf.size());
  for (const auto& w : written) {
    Put32(&buf, 0x02014b50u);  // central directory header
    Put16(&buf, 20);          // version made by
    Put16(&buf, w.spec.method == 8 ? 20 : 10);
    Put16(&buf, kZipFlagUtf8);  // flags: UTF-8 entry names (D-INT-39)
    Put16(&buf, w.spec.method);
    Put16(&buf, kZipFixedDosTime);
    Put16(&buf, kZipFixedDosDate);
    Put32(&buf, w.crc);
    Put32(&buf, static_cast<uint32_t>(w.payload.size()));
    Put32(&buf, static_cast<uint32_t>(w.spec.data.size()));
    Put16(&buf, static_cast<uint16_t>(w.spec.name.size()));
    Put16(&buf, w.extra_len);
    Put16(&buf, 0);  // comment
    Put16(&buf, 0);  // disk
    Put16(&buf, 0);  // internal attrs
    Put32(&buf, 0);  // external attrs
    Put32(&buf, w.local_offset);
    buf.insert(buf.end(), w.spec.name.begin(), w.spec.name.end());
    if (w.extra_len > 0) {
      Put16(&buf, 0xD935);
      Put16(&buf, static_cast<uint16_t>(w.extra_len - 4));
      for (uint16_t i = 0; i < w.extra_len - 4; ++i) buf.push_back(0);
    }
  }
  uint32_t cd_size = static_cast<uint32_t>(buf.size()) - cd_offset;
  Put32(&buf, 0x06054b50u);  // EOCD
  Put16(&buf, 0);
  Put16(&buf, 0);
  Put16(&buf, static_cast<uint16_t>(written.size()));
  Put16(&buf, static_cast<uint16_t>(written.size()));
  Put32(&buf, cd_size);
  Put32(&buf, cd_offset);
  Put16(&buf, 0);  // comment
  *out = std::move(buf);
  return true;
}

bool parse_zip_central(const std::vector<uint8_t>& bytes,
                       ZipCentralDirectory* out, Diagnostics& diags) {
  const size_t kEocdSize = 22;
  if (bytes.size() < kEocdSize) {
    ReportError(diags, "PKG-444", "ZIP 过小（无 EOCD）");
    return false;
  }
  size_t search_start = bytes.size() > (65536 + kEocdSize)
                            ? bytes.size() - (65536 + kEocdSize)
                            : 0;
  size_t eocd = SIZE_MAX;
  for (size_t i = bytes.size() - kEocdSize;; --i) {
    if (Rd32(bytes.data() + i) == 0x06054b50u) {
      uint16_t comment_len = Rd16(bytes.data() + i + 20);
      if (i + kEocdSize + comment_len == bytes.size()) {
        eocd = i;
        break;
      }
    }
    if (i == search_start) break;
  }
  if (eocd == SIZE_MAX) {
    ReportError(diags, "PKG-444", "ZIP 中央目录缺失（未找到 EOCD）");
    return false;
  }
  out->eocd_offset = static_cast<uint32_t>(eocd);
  uint16_t count = Rd16(bytes.data() + eocd + 10);
  out->cd_size = Rd32(bytes.data() + eocd + 12);
  out->cd_offset = Rd32(bytes.data() + eocd + 16);
  if (static_cast<uint64_t>(out->cd_offset) + out->cd_size > bytes.size()) {
    ReportError(diags, "PKG-444", "ZIP 中央目录超出文件范围");
    return false;
  }
  out->entries.clear();
  size_t p = out->cd_offset;
  for (uint16_t i = 0; i < count; ++i) {
    if (p + 46 > bytes.size() || Rd32(bytes.data() + p) != 0x02014b50u) {
      ReportError(diags, "PKG-444", "ZIP 中央目录损坏");
      return false;
    }
    ZipCentralEntry e;
    e.flags = Rd16(bytes.data() + p + 8);
    e.method = Rd16(bytes.data() + p + 10);
    e.crc32 = Rd32(bytes.data() + p + 16);
    e.compressed_size = Rd32(bytes.data() + p + 20);
    e.uncompressed_size = Rd32(bytes.data() + p + 24);
    uint16_t name_len = Rd16(bytes.data() + p + 28);
    uint16_t extra_len = Rd16(bytes.data() + p + 30);
    uint16_t comment_len = Rd16(bytes.data() + p + 32);
    e.local_header_offset = Rd32(bytes.data() + p + 42);
    if (p + 46 + name_len + extra_len + comment_len > bytes.size()) {
      ReportError(diags, "PKG-444", "ZIP 中央目录条目名越界");
      return false;
    }
    e.name.assign(reinterpret_cast<const char*>(bytes.data() + p + 46),
                  name_len);
    // Data offset from the local header.
    size_t lh = e.local_header_offset;
    if (lh + 30 > bytes.size() || Rd32(bytes.data() + lh) != 0x04034b50u) {
      ReportError(diags, "PKG-444", "ZIP 本地文件头损坏: " + e.name);
      return false;
    }
    uint16_t lh_name = Rd16(bytes.data() + lh + 26);
    uint16_t lh_extra = Rd16(bytes.data() + lh + 28);
    e.local_flags = Rd16(bytes.data() + lh + 6);
    e.data_offset = static_cast<uint32_t>(lh + 30 + lh_name + lh_extra);
    out->entries.push_back(std::move(e));
    p += 46 + name_len + extra_len + comment_len;
  }
  return true;
}

}  // namespace tiedirect
