// 最小 PNG 编码器（第 4 阶段图标修法 D-INT-129）。
//
// 结构：PNG 签名 + IHDR（8-bit RGBA、非隔行）+ IDAT（zlib 流：
// 0x78 0x01 + 单个 fixed-Huffman DEFLATE 块 + Adler-32）+ IEND。
// DEFLATE 用贪心 LZ77（3 字节哈希找上一个同串，最长 258、
// 窗口 32K）；flat 色块（图标）因此压到每张 < 2KB。
// CRC32 复用 packaging_detail::Crc32Ieee（hash_util.h）。
//
// 位序注意（RFC 1951 §3.1.1）：Huffman 码按最高位先行写入流，
// 而 DEFLATE 的位流是 LSB 先行——故码须先反转再按 LSB 先行写出；
// 长度/距离的附加位是普通二进制值，直接按 LSB 先行写出。
#include "packaging/png_encode.h"

#include <array>
#include <cstring>

#include "packaging/hash_util.h"

namespace tiedirect {
namespace {

// ---- 位写器：LSB 先行装入字节流 ----
class BitWriter {
 public:
  void EmitBits(uint32_t value, int count) {
    for (int i = 0; i < count; ++i) {
      if (value & (1u << i)) cur_ |= static_cast<uint8_t>(1u << nbits_);
      if (++nbits_ == 8) {
        out_.push_back(cur_);
        cur_ = 0;
        nbits_ = 0;
      }
    }
  }
  // Huffman 码（code 的 len 位，最高位先行）→ 反转后 LSB 先行写出。
  void EmitCode(uint32_t code, int len) {
    uint32_t rev = 0;
    for (int i = 0; i < len; ++i) {
      rev = (rev << 1) | (code & 1u);
      code >>= 1;
    }
    EmitBits(rev, len);
  }
  void Flush() {
    if (nbits_ > 0) {
      out_.push_back(cur_);
      cur_ = 0;
      nbits_ = 0;
    }
  }
  std::vector<uint8_t> Take() { return std::move(out_); }

 private:
  std::vector<uint8_t> out_;
  uint8_t cur_ = 0;
  int nbits_ = 0;
};

// fixed-Huffman 字面/长度码（RFC 1951 §3.2.6）：
//   0-143: 8 位，码 0x30..0xBF；144-255: 9 位，码 0x190..0x1FF；
//   256-279: 7 位，码 0..0x17；280-287: 8 位，码 0xC0..0xC7。
void EmitLiteral(BitWriter* w, uint32_t lit) {
  if (lit < 144) {
    w->EmitCode(0x30u + lit, 8);
  } else if (lit < 256) {
    w->EmitCode(0x190u + (lit - 144), 9);
  } else if (lit < 280) {
    w->EmitCode(lit - 256, 7);
  } else {
    w->EmitCode(0xC0u + (lit - 280), 8);
  }
}

// 长度码表（RFC 1951 §3.2.5，码 257..285，共 29 项；
// 258 只能用码 285，码 284 的范围是 227-257）。
struct LenCode {
  uint16_t base;
  uint8_t extra;
};
const std::array<LenCode, 29> kLenCodes = {{
    {3, 0}, {4, 0}, {5, 0}, {6, 0}, {7, 0}, {8, 0}, {9, 0}, {10, 0},
    {11, 1}, {13, 1}, {15, 1}, {17, 1},
    {19, 2}, {23, 2}, {27, 2}, {31, 2},
    {35, 3}, {43, 3}, {51, 3}, {59, 3},
    {67, 4}, {83, 4}, {99, 4}, {115, 4},
    {131, 5}, {163, 5}, {195, 5}, {227, 5},
    {258, 0},
}};

// 距离码表（RFC 1951 §3.2.5，码 0..29，共 30 项；
// 最远 24577 + 8191 = 32768）。
struct DistCode {
  uint16_t base;
  uint8_t extra;
};
const std::array<DistCode, 30> kDistCodes = {{
    {1, 0}, {2, 0}, {3, 0}, {4, 0}, {5, 1}, {7, 1}, {9, 2}, {13, 2},
    {17, 3}, {25, 3}, {33, 4}, {49, 4}, {65, 5}, {97, 5},
    {129, 6}, {193, 6}, {257, 7}, {385, 7}, {513, 8}, {769, 8},
    {1025, 9}, {1537, 9}, {2049, 10}, {3073, 10}, {4097, 11}, {6145, 11},
    {8193, 12}, {12289, 12}, {16385, 13}, {24577, 13},
}};

void EmitMatch(BitWriter* w, size_t len, size_t dist) {
  // 长度：取 base <= len 的最大项（258 恰落码 285）。
  int li = 0;
  for (int i = 0; i < 29; ++i)
    if (kLenCodes[i].base <= len) li = i;
  EmitLiteral(w, 257u + static_cast<uint32_t>(li));
  if (kLenCodes[li].extra > 0)
    w->EmitBits(static_cast<uint32_t>(len - kLenCodes[li].base),
                kLenCodes[li].extra);
  // 距离：5 位定长码 + 附加位。
  int di = 0;
  for (int i = 0; i < 30; ++i)
    if (kDistCodes[i].base <= dist) di = i;
  w->EmitCode(static_cast<uint32_t>(di), 5);
  if (kDistCodes[di].extra > 0)
    w->EmitBits(static_cast<uint32_t>(dist - kDistCodes[di].base),
                kDistCodes[di].extra);
}

// 贪心 LZ77：3 字节哈希 → 上一个同串位置；匹配不足 3 字节则出字面量。
std::vector<uint8_t> DeflateFixed(const uint8_t* data, size_t len) {
  BitWriter w;
  w.EmitBits(1, 1);   // BFINAL = 1
  w.EmitBits(1, 2);   // BTYPE = 01（fixed Huffman）
  if (len == 0) {
    EmitLiteral(&w, 256);  // 空块：只出结束码
    w.Flush();
    return w.Take();
  }
  std::array<int32_t, 32768> head;
  head.fill(-1);
  auto hash3 = [](const uint8_t* p) -> uint32_t {
    return (static_cast<uint32_t>(p[0]) << 16 ^
            static_cast<uint32_t>(p[1]) << 8 ^
            static_cast<uint32_t>(p[2])) &
           0x7FFFu;
  };
  size_t i = 0;
  while (i < len) {
    size_t best_len = 0;
    size_t best_dist = 0;
    if (i + 3 <= len) {
      int32_t cand = head[hash3(data + i)];
      head[hash3(data + i)] = static_cast<int32_t>(i);
      if (cand >= 0) {
        size_t dist = i - static_cast<size_t>(cand);
        if (dist <= 32768) {
          size_t max_len = len - i < 258 ? len - i : 258;
          size_t m = 0;
          while (m < max_len && data[cand + m] == data[i + m]) ++m;
          if (m >= 3) {
            best_len = m;
            best_dist = dist;
          }
        }
      }
    }
    if (best_len >= 3) {
      EmitMatch(&w, best_len, best_dist);
      // 跳过的中间位置不再登记（只损压缩率，不损正确性）。
      i += best_len;
    } else {
      EmitLiteral(&w, data[i]);
      ++i;
    }
  }
  EmitLiteral(&w, 256);  // 结束码
  w.Flush();
  return w.Take();
}

uint32_t Adler32(const uint8_t* data, size_t len) {
  uint32_t a = 1, b = 0;
  for (size_t i = 0; i < len; ++i) {
    a = (a + data[i]) % 65521;
    b = (b + a) % 65521;
  }
  return (b << 16) | a;
}

void AppendU32Be(std::vector<uint8_t>* out, uint32_t v) {
  out->push_back(static_cast<uint8_t>(v >> 24));
  out->push_back(static_cast<uint8_t>(v >> 16));
  out->push_back(static_cast<uint8_t>(v >> 8));
  out->push_back(static_cast<uint8_t>(v));
}

void AppendChunk(std::vector<uint8_t>* out, const char* type,
                 const uint8_t* data, size_t len) {
  AppendU32Be(out, static_cast<uint32_t>(len));
  out->insert(out->end(), type, type + 4);
  if (len > 0) out->insert(out->end(), data, data + len);
  // CRC 覆盖 type + data。
  std::vector<uint8_t> crc_data(type, type + 4);
  if (len > 0) crc_data.insert(crc_data.end(), data, data + len);
  AppendU32Be(out, packaging_detail::Crc32Ieee(crc_data));
}

}  // namespace

std::vector<uint8_t> EncodePngRgba(const uint8_t* rgba, int width,
                                   int height) {
  std::vector<uint8_t> empty;
  if (rgba == nullptr || width <= 0 || height <= 0) return empty;
  // 滤波器 None：每行前加 0x00 字节。
  size_t row_bytes = static_cast<size_t>(width) * 4;
  std::vector<uint8_t> raw;
  raw.reserve(static_cast<size_t>(height) * (row_bytes + 1));
  for (int y = 0; y < height; ++y) {
    raw.push_back(0);
    raw.insert(raw.end(), rgba + static_cast<size_t>(y) * row_bytes,
               rgba + static_cast<size_t>(y + 1) * row_bytes);
  }
  // zlib 流：0x78 0x01 + DEFLATE + Adler-32（大端）。
  std::vector<uint8_t> zlib;
  zlib.push_back(0x78);
  zlib.push_back(0x01);
  std::vector<uint8_t> deflated = DeflateFixed(raw.data(), raw.size());
  zlib.insert(zlib.end(), deflated.begin(), deflated.end());
  AppendU32Be(&zlib, Adler32(raw.data(), raw.size()));

  std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  uint8_t ihdr[13];
  ihdr[0] = static_cast<uint8_t>(width >> 24);
  ihdr[1] = static_cast<uint8_t>(width >> 16);
  ihdr[2] = static_cast<uint8_t>(width >> 8);
  ihdr[3] = static_cast<uint8_t>(width);
  ihdr[4] = static_cast<uint8_t>(height >> 24);
  ihdr[5] = static_cast<uint8_t>(height >> 16);
  ihdr[6] = static_cast<uint8_t>(height >> 8);
  ihdr[7] = static_cast<uint8_t>(height);
  ihdr[8] = 8;   // 位深 8
  ihdr[9] = 6;   // 色型 6 = RGBA
  ihdr[10] = 0;  // 压缩方法 0
  ihdr[11] = 0;  // 滤波器 0
  ihdr[12] = 0;  // 非隔行
  AppendChunk(&png, "IHDR", ihdr, 13);
  AppendChunk(&png, "IDAT", zlib.data(), zlib.size());
  AppendChunk(&png, "IEND", nullptr, 0);
  return png;
}

}  // namespace tiedirect
