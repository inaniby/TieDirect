// 最小 PNG 解码器（第 4 阶段图标修法 D-INT-129，I-5 自定义图标
// 母版读入）：解析 IHDR/PLTE/tRNS/IDAT，zlib 解压（复用
// ZipReader::Inflate 的自研 RFC 1951 实现，不依赖 zlib），反滤波，
// 转 8-bit RGBA。只支持 8-bit、非隔行、色型 0/2/3/4/6；隔行
// （Adam7）、其它位深/色型、压缩/滤波方法非 0、坏签名/坏 CRC/
// 坏 zlib 流一律失败（调用方记 MFT-352）。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tiedirect {

struct DecodedPng {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgba;  // 行优先，每像素 4 字节
};

// 解码完整 PNG 字节流为 RGBA。失败返回 false，*error 为原因
// （调用方拼进 MFT-352 诊断）。
bool DecodePngRgba(const uint8_t* png, size_t len, DecodedPng* out,
                   std::string* error);

}  // namespace tiedirect
