// 默认启动器图标生成（第 4 阶段图标修法 D-INT-121）：深红圆角方块 +
// 白 “TD”（5x7 点阵、无字体依赖），五密度 mipmap PNG。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tiedirect {

struct IconFile {
  std::string path;          // res/ 内相对路径，如 mipmap-hdpi/ic_launcher.png
  std::vector<uint8_t> png;  // 完整 PNG 字节
};

// 生成默认图标的五密度 PNG（48/72/96/144/192，合计 < 10KB）。
// 纯函数：同输入必同输出（打包可复现）。
std::vector<IconFile> GenerateDefaultIcon();

}  // namespace tiedirect
