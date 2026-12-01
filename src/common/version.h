#pragma once

// 编译器版本与 IR 版本（设计 §1.2.1 / §1.2.6）。
// tiecc 0.0.1-dev：DECISIONS.md 第 1 条（编译器暂用名 tiecc）。
// kIrVersion = 1：改动 IR 指令集须升版并同步两后端。

namespace tiedirect {

inline constexpr const char* kTieccVersion = "0.0.1-dev";
inline constexpr int kIrVersion = 1;

}  // namespace tiedirect
