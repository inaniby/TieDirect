// 最小 PNG 解码器（D-INT-129，I-5）。见 png_decode.h。
#include "packaging/png_decode.h"

#include <cstring>

#include "binding/zip_reader.h"
#include "packaging/hash_util.h"

namespace tiedirect {
namespace {

uint32_t Rd32Be(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) |
         (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

uint32_t Adler32(const uint8_t* data, size_t len) {
  uint32_t a = 1, b = 0;
  for (size_t i = 0; i < len; ++i) {
    a = (a + data[i]) % 65521;
    b = (b + a) % 65521;
  }
  return (b << 16) | a;
}

bool ChunkIs(const uint8_t* type, const char* name) {
  return std::memcmp(type, name, 4) == 0;
}

// Paeth 预测器（PNG 滤波器 4）。
int Paeth(int a, int b, int c) {
  int p = a + b - c;
  int pa = p > a ? p - a : a - p;
  int pb = p > b ? p - b : b - p;
  int pc = p > c ? p - c : c - p;
  if (pa <= pb && pa <= pc) return a;
  if (pb <= pc) return b;
  return c;
}

}  // namespace

bool DecodePngRgba(const uint8_t* png, size_t len, DecodedPng* out,
                   std::string* error) {
  auto fail = [&](const std::string& msg) {
    if (error != nullptr) *error = msg;
    return false;
  };
  static const uint8_t kSig[8] = {0x89, 0x50, 0x4E, 0x47,
                                  0x0D, 0x0A, 0x1A, 0x0A};
  if (len < 8 || std::memcmp(png, kSig, 8) != 0)
    return fail("不是 PNG（签名不符）");
  size_t pos = 8;
  // IHDR（首块，13 字节）。
  uint32_t width = 0, height = 0;
  int bit_depth = 0, color_type = 0;
  bool have_ihdr = false;
  std::vector<uint8_t> palette;   // 色型 3：N×3
  std::vector<uint8_t> trns;      // 色型 3：N；色型 0：2 字节；色型 2：6 字节
  std::vector<uint8_t> idat;      // 拼接的 zlib 流
  bool have_iend = false;
  while (pos + 12 <= len) {
    uint32_t clen = Rd32Be(png + pos);
    const uint8_t* type = png + pos + 4;
    if (clen > len - pos - 12) return fail("块长度越界");
    const uint8_t* data = png + pos + 8;
    uint32_t crc = Rd32Be(png + pos + 8 + clen);
    // CRC 覆盖 type + data。
    std::vector<uint8_t> crc_input(type, type + 4 + clen);
    if (packaging_detail::Crc32Ieee(crc_input.data(), crc_input.size()) !=
        crc)
      return fail("块 CRC 不符");
    if (ChunkIs(type, "IHDR")) {
      if (have_ihdr || clen != 13) return fail("IHDR 非法");
      have_ihdr = true;
      width = Rd32Be(data);
      height = Rd32Be(data + 4);
      bit_depth = data[8];
      color_type = data[9];
      if (data[10] != 0) return fail("压缩方法非 0");
      if (data[11] != 0) return fail("滤波方法非 0");
      if (data[12] != 0) return fail("隔行 Adam7 不支持");
      if (width == 0 || height == 0) return fail("宽/高为 0");
      if (width > 100000 || height > 100000) return fail("宽/高过大");
      if (bit_depth != 8) return fail("只支持 8-bit");
      if (color_type != 0 && color_type != 2 && color_type != 3 &&
          color_type != 4 && color_type != 6)
        return fail("不支持的色型");
    } else if (ChunkIs(type, "PLTE")) {
      if (!have_ihdr || clen == 0 || clen % 3 != 0 || clen > 768)
        return fail("PLTE 非法");
      palette.assign(data, data + clen);
    } else if (ChunkIs(type, "tRNS")) {
      if (!have_ihdr) return fail("tRNS 在 IHDR 之前");
      trns.assign(data, data + clen);
    } else if (ChunkIs(type, "IDAT")) {
      if (!have_ihdr) return fail("IDAT 在 IHDR 之前");
      idat.insert(idat.end(), data, data + clen);
    } else if (ChunkIs(type, "IEND")) {
      if (clen != 0) return fail("IEND 非法");
      have_iend = true;
      pos += 12 + clen;
      break;
    }
    // 其它辅助块跳过（CRC 已验）。
    pos += 12 + clen;
  }
  if (!have_ihdr) return fail("缺 IHDR");
  if (!have_iend) return fail("缺 IEND");
  if (color_type == 3 && palette.empty()) return fail("色型 3 缺 PLTE");
  if (idat.empty()) return fail("缺 IDAT");
  // zlib 流：2 字节头 + raw DEFLATE + 4 字节 Adler-32。
  if (idat.size() < 6) return fail("IDAT 过短");
  uint8_t cmf = idat[0], flg = idat[1];
  if ((cmf & 0x0F) != 8) return fail("zlib 压缩方法非 DEFLATE");
  if (((static_cast<uint32_t>(cmf) << 8 | flg) % 31) != 0)
    return fail("zlib 头校验不符");
  if ((flg & 0x20) != 0) return fail("zlib 预置字典不支持");
  int bpp = 0;  // 滤波用每像素字节数
  switch (color_type) {
    case 0: bpp = 1; break;
    case 2: bpp = 3; break;
    case 3: bpp = 1; break;
    case 4: bpp = 2; break;
    default: bpp = 4; break;
  }
  size_t stride = static_cast<size_t>(width) * bpp;
  size_t expected =
      static_cast<size_t>(height) * (1 + stride);
  std::vector<uint8_t> raw;
  if (!ZipReader::Inflate(idat.data() + 2, idat.size() - 6, expected,
                          &raw))
    return fail("DEFLATE 解压失败");
  if (raw.size() != expected) return fail("解压后长度与 IHDR 不符");
  if (Rd32Be(idat.data() + idat.size() - 4) != Adler32(raw.data(), raw.size()))
    return fail("Adler-32 不符");
  // 反滤波。
  std::vector<uint8_t> pixels(static_cast<size_t>(height) * stride);
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* row = raw.data() + static_cast<size_t>(y) * (1 + stride);
    uint8_t filter = row[0];
    if (filter > 4) return fail("未知滤波器");
    uint8_t* out_row = pixels.data() + static_cast<size_t>(y) * stride;
    const uint8_t* cur = row + 1;
    const uint8_t* prev =
        y == 0 ? nullptr : pixels.data() + static_cast<size_t>(y - 1) * stride;
    for (size_t i = 0; i < stride; ++i) {
      int a = i >= static_cast<size_t>(bpp) ? out_row[i - bpp] : 0;
      int b = prev != nullptr ? prev[i] : 0;
      int c = (prev != nullptr && i >= static_cast<size_t>(bpp))
                  ? prev[i - bpp]
                  : 0;
      int v = cur[i];
      switch (filter) {
        case 0: break;
        case 1: v += a; break;
        case 2: v += b; break;
        case 3: v += (a + b) / 2; break;
        case 4: v += Paeth(a, b, c); break;
      }
      out_row[i] = static_cast<uint8_t>(v & 0xFF);
    }
  }
  // 转 RGBA。
  out->width = static_cast<int>(width);
  out->height = static_cast<int>(height);
  out->rgba.resize(static_cast<size_t>(width) * height * 4);
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* row = pixels.data() + static_cast<size_t>(y) * stride;
    for (uint32_t x = 0; x < width; ++x) {
      size_t si = static_cast<size_t>(x) * bpp;
      size_t di = (static_cast<size_t>(y) * width + x) * 4;
      uint8_t r = 0, g = 0, b = 0, a = 0xFF;
      switch (color_type) {
        case 0: {
          r = g = b = row[si];
          if (trns.size() == 2) {
            uint16_t tv = (static_cast<uint16_t>(trns[0]) << 8) | trns[1];
            if (row[si] == tv) a = 0;
          }
          break;
        }
        case 2: {
          r = row[si];
          g = row[si + 1];
          b = row[si + 2];
          if (trns.size() == 6) {
            uint16_t tr = (static_cast<uint16_t>(trns[0]) << 8) | trns[1];
            uint16_t tg = (static_cast<uint16_t>(trns[2]) << 8) | trns[3];
            uint16_t tb = (static_cast<uint16_t>(trns[4]) << 8) | trns[5];
            if (r == tr && g == tg && b == tb) a = 0;
          }
          break;
        }
        case 3: {
          uint8_t idx = row[si];
          if (static_cast<size_t>(idx) * 3 + 2 >= palette.size())
            return fail("调色板索引越界");
          r = palette[idx * 3];
          g = palette[idx * 3 + 1];
          b = palette[idx * 3 + 2];
          if (idx < trns.size()) a = trns[idx];
          break;
        }
        case 4: {
          r = g = b = row[si];
          a = row[si + 1];
          break;
        }
        default: {
          r = row[si];
          g = row[si + 1];
          b = row[si + 2];
          a = row[si + 3];
          break;
        }
      }
      out->rgba[di] = r;
      out->rgba[di + 1] = g;
      out->rgba[di + 2] = b;
      out->rgba[di + 3] = a;
    }
  }
  return true;
}

}  // namespace tiedirect
