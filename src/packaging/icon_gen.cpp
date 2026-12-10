// 默认启动器图标生成（第 4 阶段图标修法 D-INT-129）。
//
// 图案：透明底 + 深红圆角方块（缎带红 RGB(155,38,52)，边距 size/12、
// 圆角半径边长/6）+ 白色 “TD”（5x7 点阵，单元边长 side/14，
// 居中；不引任何字体，纯整数绘制，同输入必同输出）。
// 五密度：mdpi 48 / hdpi 72 / xhdpi 96 / xxhdpi 144 / xxxhdpi 192。
#include "packaging/icon_gen.h"

#include "packaging/diag_util.h"
#include "packaging/png_decode.h"
#include "packaging/png_encode.h"

namespace tiedirect {
namespace {

constexpr uint8_t kRedR = 155, kRedG = 38, kRedB = 52;

// 5x7 点阵（行 = 5 位，最高位在左）：T 全顶行 + 中竖；D 半框。
const uint8_t kGlyphT[7] = {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04};
const uint8_t kGlyphD[7] = {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E};

void SetPixel(std::vector<uint8_t>* rgba, int size, int x, int y, uint8_t r,
              uint8_t g, uint8_t b, uint8_t a) {
  size_t i = (static_cast<size_t>(y) * size + x) * 4;
  (*rgba)[i] = r;
  (*rgba)[i + 1] = g;
  (*rgba)[i + 2] = b;
  (*rgba)[i + 3] = a;
}

// 圆角矩形判定：方块跨 [m, m+s)；角区按圆心 (m+r, m+r) 等四角、
// 半径 r 的四分之一圆判定，中带恒在内。
bool InRoundedRect(int x, int y, int m, int s, int r) {
  if (x < m || x >= m + s || y < m || y >= m + s) return false;
  int dx = 0;
  if (x < m + r) dx = x - (m + r);
  else if (x >= m + s - r) dx = x - (m + s - r - 1);
  int dy = 0;
  if (y < m + r) dy = y - (m + r);
  else if (y >= m + s - r) dy = y - (m + s - r - 1);
  return dx * dx + dy * dy <= r * r;
}

std::vector<uint8_t> DrawIcon(int size) {
  std::vector<uint8_t> rgba(static_cast<size_t>(size) * size * 4, 0);
  int m = size / 12;         // 边距
  int s = size - 2 * m;      // 方块边长
  int r = s / 6;             // 圆角半径
  for (int y = 0; y < size; ++y)
    for (int x = 0; x < size; ++x)
      if (InRoundedRect(x, y, m, s, r))
        SetPixel(&rgba, size, x, y, kRedR, kRedG, kRedB, 0xFF);
  // “TD”：两字 5 列 + 1 列间隙 = 11 单元宽、7 单元高，居中。
  int u = s / 14;
  int ox = m + (s - 11 * u) / 2;
  int oy = m + (s - 7 * u) / 2;
  const uint8_t* glyphs[2] = {kGlyphT, kGlyphD};
  for (int g = 0; g < 2; ++g) {
    int gx = ox + g * 6 * u;
    for (int row = 0; row < 7; ++row) {
      for (int col = 0; col < 5; ++col) {
        if ((glyphs[g][row] & (0x10u >> col)) == 0) continue;
        for (int dy = 0; dy < u; ++dy)
          for (int dx = 0; dx < u; ++dx)
            SetPixel(&rgba, size, gx + col * u + dx, oy + row * u + dy,
                     0xFF, 0xFF, 0xFF, 0xFF);
      }
    }
  }
  return rgba;
}

}  // namespace

std::vector<IconFile> GenerateDefaultIcon() {
  struct Density {
    int size;
    const char* name;
  };
  const Density kDensities[5] = {{48, "mdpi"}, {72, "hdpi"}, {96, "xhdpi"},
                                 {144, "xxhdpi"}, {192, "xxxhdpi"}};
  std::vector<IconFile> out;
  for (const Density& d : kDensities) {
    std::vector<uint8_t> rgba = DrawIcon(d.size);
    IconFile f;
    f.path = std::string("mipmap-") + d.name + "/ic_launcher.png";
    f.png = EncodePngRgba(rgba.data(), d.size, d.size);
    out.push_back(std::move(f));
  }
  return out;
}

namespace {

// 直通 alpha 双线性下采样（设计 §7.2）：R/G/B/A 各自插值，不预乘。
// 母版带半透明边缘时，直通与预乘的差别只在半透明像素的 RGB 上；
// 直通是 PNG 重采样的常规做法（与图像工具一致），且 flat 图无差。
std::vector<uint8_t> DownsampleBilinear(const uint8_t* src, int src_size,
                                        int dst_size) {
  std::vector<uint8_t> dst(static_cast<size_t>(dst_size) * dst_size * 4);
  double scale = static_cast<double>(src_size) / dst_size;
  for (int y = 0; y < dst_size; ++y) {
    double sy = (y + 0.5) * scale - 0.5;
    int y0 = static_cast<int>(sy);
    if (y0 < 0) y0 = 0;
    if (y0 > src_size - 2) y0 = src_size - 2;
    double fy = sy - y0;
    if (fy < 0) fy = 0;
    if (fy > 1) fy = 1;
    for (int x = 0; x < dst_size; ++x) {
      double sx = (x + 0.5) * scale - 0.5;
      int x0 = static_cast<int>(sx);
      if (x0 < 0) x0 = 0;
      if (x0 > src_size - 2) x0 = src_size - 2;
      double fx = sx - x0;
      if (fx < 0) fx = 0;
      if (fx > 1) fx = 1;
      for (int c = 0; c < 4; ++c) {
        auto px = [&](int xx, int yy) {
          return static_cast<double>(
              src[(static_cast<size_t>(yy) * src_size + xx) * 4 + c]);
        };
        double v = px(x0, y0) * (1 - fx) * (1 - fy) +
                   px(x0 + 1, y0) * fx * (1 - fy) +
                   px(x0, y0 + 1) * (1 - fx) * fy +
                   px(x0 + 1, y0 + 1) * fx * fy;
        dst[(static_cast<size_t>(y) * dst_size + x) * 4 + c] =
            static_cast<uint8_t>(v + 0.5);
      }
    }
  }
  return dst;
}

}  // namespace

std::vector<IconFile> GenerateCustomIcon(
    const std::vector<uint8_t>& master_png, Diagnostics& diags) {
  auto fail = [&](const std::string& msg) {
    packaging_detail::ReportError(diags, "MFT-352",
                                  "自定义图标母版非法: " + msg);
    return std::vector<IconFile>{};
  };
  DecodedPng master;
  std::string err;
  if (!DecodePngRgba(master_png.data(), master_png.size(), &master, &err))
    return fail(err);
  if (master.width != master.height)
    return fail("不是正方形（" + std::to_string(master.width) + "x" +
                std::to_string(master.height) + "）");
  if (master.width < 192)
    return fail("边长 < 192（" + std::to_string(master.width) + "）");
  struct Density {
    int size;
    const char* name;
  };
  const Density kDensities[5] = {{48, "mdpi"}, {72, "hdpi"}, {96, "xhdpi"},
                                 {144, "xxhdpi"}, {192, "xxxhdpi"}};
  std::vector<IconFile> out;
  for (const Density& d : kDensities) {
    std::vector<uint8_t> rgba;
    if (d.size == master.width) {
      rgba = master.rgba;  // xxxhdpi 即母版像素（不重采样）
    } else {
      rgba = DownsampleBilinear(master.rgba.data(), master.width, d.size);
    }
    IconFile f;
    f.path = std::string("mipmap-") + d.name + "/ic_launcher.png";
    f.png = EncodePngRgba(rgba.data(), d.size, d.size);
    if (f.png.empty()) return fail("编码失败");
    out.push_back(std::move(f));
  }
  return out;
}

}  // namespace tiedirect
