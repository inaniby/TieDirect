// ZIP central-directory reader + RFC 1951 inflate (self-written).
#include "binding/zip_reader.h"

#include <cstdio>

#include "binding/diag_util.h"
#include "binding/hash_util.h"

namespace tiedirect {

namespace {
uint16_t Rd16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] | (p[1] << 8));
}
uint32_t Rd32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

bool BadName(const std::string& name) {
  if (name.empty() || name[0] == '/' || name[0] == '\\') return true;
  if (name.find('\\') != std::string::npos) return true;
  // Reject any ".." path segment.
  size_t pos = 0;
  while (pos <= name.size()) {
    size_t slash = name.find('/', pos);
    std::string seg = name.substr(
        pos, slash == std::string::npos ? std::string::npos : slash - pos);
    if (seg == "..") return true;
    if (slash == std::string::npos) break;
    pos = slash + 1;
  }
  return false;
}

// ---- RFC 1951 inflate ----
struct BitReader {
  const uint8_t* data;
  size_t len;
  size_t pos = 0;      // byte position
  uint32_t bitbuf = 0; // pending bits, LSB-first
  int bitcnt = 0;
  bool Fill(int need) {
    while (bitcnt < need) {
      if (pos >= len) return false;
      bitbuf |= static_cast<uint32_t>(data[pos++]) << bitcnt;
      bitcnt += 8;
    }
    return true;
  }
  // Returns -1 on underflow.
  int Bits(int n) {
    if (n == 0) return 0;
    if (!Fill(n)) return -1;
    int v = static_cast<int>(bitbuf & ((n == 32) ? 0xFFFFFFFFu : ((1u << n) - 1)));
    bitbuf >>= n;
    bitcnt -= n;
    return v;
  }
  bool AlignByte() {
    bitbuf = 0;
    bitcnt = 0;
    return true;
  }
};

struct Huffman {
  // Canonical Huffman decode table built from code lengths.
  // counts[n] = number of codes of length n; symbols sorted by code.
  uint16_t counts[16] = {};
  uint16_t symbols[288] = {};
  bool Build(const uint8_t* lengths, int n) {
    for (int i = 0; i < 16; ++i) counts[i] = 0;
    for (int i = 0; i < n; ++i) {
      if (lengths[i] > 15) return false;
      counts[lengths[i]]++;
    }
    counts[0] = 0;
    uint16_t offs[16] = {};
    for (int i = 1; i < 16; ++i) offs[i] = offs[i - 1] + counts[i - 1];
    for (int i = 0; i < n; ++i) {
      if (lengths[i] != 0) symbols[offs[lengths[i]]++] = static_cast<uint16_t>(i);
    }
    return true;
  }
  int Decode(BitReader* br) const {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; ++len) {
      int bit = br->Bits(1);
      if (bit < 0) return -1;
      code |= bit;
      int count = counts[len];
      if (code - first < count) return symbols[index + (code - first)];
      index += count;
      first = (first + count) << 1;
      code <<= 1;
    }
    return -1;
  }
};

bool InflateBlock(BitReader* br, const Huffman& lit, const Huffman& dist,
                  std::vector<uint8_t>* out, size_t expected_len) {
  static const uint16_t kLenBase[29] = {
      3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
      35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
  static const uint8_t kLenExtra[29] = {
      0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
      3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
  static const uint16_t kDistBase[30] = {
      1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
      257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
      8193, 12289, 16385, 24577};
  static const uint8_t kDistExtra[30] = {
      0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
      7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
  for (;;) {
    int sym = lit.Decode(br);
    if (sym < 0) return false;
    if (sym < 256) {
      out->push_back(static_cast<uint8_t>(sym));
      if (out->size() > expected_len) return false;
    } else if (sym == 256) {
      return true;
    } else {
      sym -= 257;
      if (sym >= 29) return false;
      int len = kLenBase[sym];
      int extra = br->Bits(kLenExtra[sym]);
      if (extra < 0) return false;
      len += extra;
      int dsym = dist.Decode(br);
      if (dsym < 0 || dsym >= 30) return false;
      int d = kDistBase[dsym];
      extra = br->Bits(kDistExtra[dsym]);
      if (extra < 0) return false;
      d += extra;
      if (static_cast<size_t>(d) > out->size()) return false;
      if (out->size() + static_cast<size_t>(len) > expected_len) return false;
      size_t from = out->size() - static_cast<size_t>(d);
      for (int i = 0; i < len; ++i) out->push_back((*out)[from + i]);
    }
  }
}
}  // namespace

bool ZipReader::Inflate(const uint8_t* data, size_t len, size_t expected_len,
                        std::vector<uint8_t>* out) {
  out->clear();
  out->reserve(expected_len);
  BitReader br{data, len, 0, 0, 0};
  for (;;) {
    int bfinal = br.Bits(1);
    if (bfinal < 0) return false;
    int btype = br.Bits(2);
    if (btype < 0) return false;
    if (btype == 0) {
      // Stored block.
      br.AlignByte();
      if (br.pos + 4 > len) return false;
      uint16_t nlen = Rd16(data + br.pos);
      uint16_t nlen_complement = Rd16(data + br.pos + 2);
      if (static_cast<uint16_t>(~nlen) != nlen_complement) return false;
      br.pos += 4;
      if (br.pos + nlen > len) return false;
      if (out->size() + nlen > expected_len) return false;
      out->insert(out->end(), data + br.pos, data + br.pos + nlen);
      br.pos += nlen;
    } else if (btype == 1 || btype == 2) {
      Huffman lit, dist;
      if (btype == 1) {
        uint8_t lit_len[288];
        for (int i = 0; i < 288; ++i)
          lit_len[i] = (i < 144) ? 8 : (i < 256) ? 9 : (i < 280) ? 7 : 8;
        uint8_t dist_len[32];
        for (int i = 0; i < 32; ++i) dist_len[i] = 5;
        if (!lit.Build(lit_len, 288) || !dist.Build(dist_len, 32))
          return false;
      } else {
        int hlit = br.Bits(5);
        int hdist = br.Bits(5);
        int hclen = br.Bits(4);
        if (hlit < 0 || hdist < 0 || hclen < 0) return false;
        hlit += 257;
        hdist += 1;
        hclen += 4;
        static const uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6,
                                           10, 5, 11, 4, 12, 3, 13, 2,
                                           14, 1, 15};
        uint8_t code_len[19] = {};
        for (int i = 0; i < hclen; ++i) {
          int v = br.Bits(3);
          if (v < 0) return false;
          code_len[kOrder[i]] = static_cast<uint8_t>(v);
        }
        Huffman code_huff;
        if (!code_huff.Build(code_len, 19)) return false;
        uint8_t lengths[288 + 32] = {};
        int total = hlit + hdist;
        int i = 0;
        while (i < total) {
          int sym = code_huff.Decode(&br);
          if (sym < 0) return false;
          if (sym < 16) {
            lengths[i++] = static_cast<uint8_t>(sym);
          } else if (sym == 16) {
            if (i == 0) return false;
            int rep = br.Bits(2);
            if (rep < 0) return false;
            rep += 3;
            if (i + rep > total) return false;
            for (int k = 0; k < rep; ++k) { lengths[i] = lengths[i - 1]; ++i; }
          } else if (sym == 17) {
            int rep = br.Bits(3);
            if (rep < 0) return false;
            rep += 3;
            if (i + rep > total) return false;
            for (int k = 0; k < rep; ++k) lengths[i++] = 0;
          } else if (sym == 18) {
            int rep = br.Bits(7);
            if (rep < 0) return false;
            rep += 11;
            if (i + rep > total) return false;
            for (int k = 0; k < rep; ++k) lengths[i++] = 0;
          } else {
            return false;
          }
        }
        if (!lit.Build(lengths, hlit) || !dist.Build(lengths + hlit, hdist))
          return false;
      }
      if (!InflateBlock(&br, lit, dist, out, expected_len)) return false;
    } else {
      return false;  // btype == 3: reserved
    }
    if (bfinal) break;
  }
  return out->size() == expected_len;
}

bool ZipReader::Open(const std::vector<uint8_t>& data,
                     const std::string& archive_path, ZipReader* out,
                     Diagnostics& diags) {
  // Find EOCD: signature 0x06054b50, search the last 64 KiB + 22 bytes.
  const size_t kEocdSize = 22;
  if (data.size() < kEocdSize) {
    binding_detail::ReportError(diags, "BND-102", "ZIP 中央目录缺失（文件过小）: " + archive_path,
                archive_path);
    return false;
  }
  size_t search_start =
      data.size() > (65536 + kEocdSize) ? data.size() - (65536 + kEocdSize) : 0;
  size_t eocd = SIZE_MAX;
  for (size_t i = data.size() - kEocdSize;; --i) {
    if (Rd32(data.data() + i) == 0x06054b50u) {
      // Comment length must make this the true end.
      uint16_t comment_len = Rd16(data.data() + i + 20);
      if (i + kEocdSize + comment_len == data.size()) {
        eocd = i;
        break;
      }
    }
    if (i == search_start) break;
  }
  if (eocd == SIZE_MAX) {
    binding_detail::ReportError(diags, "BND-102", "ZIP 中央目录缺失（未找到 EOCD）: " + archive_path,
                archive_path);
    return false;
  }
  uint16_t disk = Rd16(data.data() + eocd + 4);
  uint16_t cd_disk = Rd16(data.data() + eocd + 6);
  uint16_t count_disk = Rd16(data.data() + eocd + 8);
  uint16_t count_total = Rd16(data.data() + eocd + 10);
  uint32_t cd_size = Rd32(data.data() + eocd + 12);
  uint32_t cd_offset = Rd32(data.data() + eocd + 16);
  if (disk != 0 || cd_disk != 0 || count_disk != count_total) {
    binding_detail::ReportError(diags, "BND-102", "不支持多盘 ZIP: " + archive_path, archive_path);
    return false;
  }
  if (count_total == 0xFFFFu || cd_size == 0xFFFFFFFFu ||
      cd_offset == 0xFFFFFFFFu) {
    binding_detail::ReportError(diags, "BND-102", "不支持 ZIP64: " + archive_path, archive_path);
    return false;
  }
  if (static_cast<uint64_t>(cd_offset) + cd_size > data.size()) {
    binding_detail::ReportError(diags, "BND-102", "ZIP 中央目录超出文件范围: " + archive_path,
                archive_path);
    return false;
  }
  out->data_ = &data;
  out->archive_path_ = archive_path;
  out->entries_.clear();
  size_t p = cd_offset;
  for (uint16_t i = 0; i < count_total; ++i) {
    if (p + 46 > data.size() || Rd32(data.data() + p) != 0x02014b50u) {
      binding_detail::ReportError(diags, "BND-102",
                  "ZIP 中央目录损坏（条目 " + std::to_string(i) + "）: " +
                      archive_path,
                  archive_path);
      return false;
    }
    ZipEntryInfo e;
    e.flags = Rd16(data.data() + p + 8);
    e.method = Rd16(data.data() + p + 10);
    e.crc32 = Rd32(data.data() + p + 16);
    e.compressed_size = Rd32(data.data() + p + 20);
    e.uncompressed_size = Rd32(data.data() + p + 24);
    uint16_t name_len = Rd16(data.data() + p + 28);
    uint16_t extra_len = Rd16(data.data() + p + 30);
    uint16_t comment_len = Rd16(data.data() + p + 32);
    e.local_header_offset = Rd32(data.data() + p + 42);
    if (p + 46 + name_len + extra_len + comment_len > data.size()) {
      binding_detail::ReportError(diags, "BND-102",
                  "ZIP 中央目录损坏（条目名越界）: " + archive_path,
                  archive_path);
      return false;
    }
    e.name.assign(reinterpret_cast<const char*>(data.data() + p + 46),
                  name_len);
    if (BadName(e.name)) {
      binding_detail::ReportError(diags, "BND-105", "ZIP 条目名非法（含 .. 或反斜杠）: " + e.name,
                  archive_path);
      return false;
    }
    if (e.flags & 0x0001) {
      binding_detail::ReportError(diags, "BND-102",
                  "不支持加密 ZIP 条目: " + e.name, archive_path);
      return false;
    }
    out->entries_.push_back(std::move(e));
    p += 46 + name_len + extra_len + comment_len;
  }
  return true;
}

const ZipEntryInfo* ZipReader::Find(const std::string& name) const {
  for (const auto& e : entries_)
    if (e.name == name) return &e;
  return nullptr;
}

bool ZipReader::Extract(const std::string& name, std::vector<uint8_t>* out,
                        Diagnostics& diags) const {
  const ZipEntryInfo* e = Find(name);
  if (e == nullptr) {
    binding_detail::ReportError(diags, "BND-102", "ZIP 条目不存在: " + name, archive_path_);
    return false;
  }
  return Extract(*e, out, diags);
}

bool ZipReader::Extract(const ZipEntryInfo& entry, std::vector<uint8_t>* out,
                        Diagnostics& diags) const {
  const std::vector<uint8_t>& data = *data_;
  // Local header: sig(4) ver(2) flags(2) method(2) time(2) date(2)
  // crc(4) csize(4) usize(4) name_len(2) extra_len(2).
  size_t lh = entry.local_header_offset;
  if (lh + 30 > data.size() || Rd32(data.data() + lh) != 0x04034b50u) {
    binding_detail::ReportError(diags, "BND-102",
                "ZIP 本地文件头损坏: " + entry.name, archive_path_);
    return false;
  }
  uint16_t name_len = Rd16(data.data() + lh + 26);
  uint16_t extra_len = Rd16(data.data() + lh + 28);
  size_t payload = lh + 30 + name_len + extra_len;
  if (payload + entry.compressed_size > data.size()) {
    binding_detail::ReportError(diags, "BND-102",
                "ZIP 条目数据超出文件范围: " + entry.name, archive_path_);
    return false;
  }
  const uint8_t* src = data.data() + payload;
  if (entry.method == 0) {
    out->assign(src, src + entry.compressed_size);
  } else if (entry.method == 8) {
    if (!Inflate(src, entry.compressed_size, entry.uncompressed_size, out)) {
      binding_detail::ReportError(diags, "BND-104",
                  "ZIP 条目解压失败: " + entry.name, archive_path_);
      return false;
    }
  } else {
    binding_detail::ReportError(diags, "BND-103",
                "不支持的 ZIP 压缩方法 " + std::to_string(entry.method) +
                    ": " + entry.name,
                archive_path_);
    return false;
  }
  if (out->size() != entry.uncompressed_size) {
    binding_detail::ReportError(diags, "BND-104",
                "ZIP 条目解压后长度不符: " + entry.name, archive_path_);
    return false;
  }
  if (binding_detail::Crc32Ieee(*out) != entry.crc32) {
    binding_detail::ReportError(diags, "BND-104",
                "ZIP 条目 CRC-32 不符: " + entry.name, archive_path_);
    return false;
  }
  return true;
}

bool ZipReader::ReadFile(const std::string& path, std::vector<uint8_t>* out,
                         Diagnostics& diags) {
  FILE* f = fopen(path.c_str(), "rb");
  if (f == nullptr) {
    binding_detail::ReportError(diags, "BND-142", "依赖文件不存在或不可读: " + path, path);
    return false;
  }
  out->clear();
  uint8_t buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
    out->insert(out->end(), buf, buf + n);
  bool ok = ferror(f) == 0;
  fclose(f);
  if (!ok) {
    binding_detail::ReportError(diags, "BND-102", "依赖文件读取失败: " + path, path);
    return false;
  }
  return true;
}

}  // namespace tiedirect
