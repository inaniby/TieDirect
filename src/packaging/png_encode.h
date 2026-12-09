// 最小 PNG 编码器（第 4 阶段图标修法 D-INT-121）：8-bit RGBA、
// 非隔行、滤波器 None、fixed-Huffman DEFLATE（贪心 LZ77）+ Adler-32。
// 不依赖 zlib；输出须能被标准 PNG 解码器逐像素还原（自验：Python
// zlib.decompress 解 IDAT、逐像素比对，见测试说明）。
#pragma once

#include <cstdint>
#include <vector>

namespace tiedirect {

// 把 width×height 的 RGBA（行优先、每像素 4 字节）编成完整 PNG
// 字节流。width/height 须 > 0；空输入返回空向量。
std::vector<uint8_t> EncodePngRgba(const uint8_t* rgba, int width,
                                   int height);

}  // namespace tiedirect
