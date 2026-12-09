// 默认启动器图标生成（第 4 阶段图标修法 D-INT-121）。
//
// 图案：透明底 + 深红圆角方块（缎带红 RGB(155,38,52)，边距 size/12、
// 圆角半径边长/6）+ 白色 “TD”（5x7 点阵，单元边长 side/14，
// 居中；不引任何字体，纯整数绘制，同输入必同输出）。
// 五密度：mdpi 48 / hdpi 72 / xhdpi 96 / xxhdpi 144 / xxxhdpi 192。
#include "packaging/icon_gen.h"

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

}  // namespace tiedirect
