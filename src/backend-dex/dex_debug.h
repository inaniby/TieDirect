// debug_info_item 状态机发射与行号映射文件（第 2 阶段，设计 §2.7）。
//
// debug_info_item 编码（Dalvik 规范）：uleb128 line_start、uleb128
// parameters_size（第 2 段恒为 0，不记参数名），随后操作码序列：
// 方法入口后 DBG_SET_PROLOGUE_END（0x06）、每映射点一个特殊操作码
// （行差 ∈ [-4, +10] 且地址差可表示时；否则先发 DBG_ADVANCE_PC 0x01 /
// DBG_ADVANCE_LINE 0x02 再发特殊操作码）、出口前 DBG_SET_EPILOGUE_BEGIN
// （0x07）、末尾 DBG_END_SEQUENCE（0x00）。
// 行号映射文件写 <工程>/.tie/line-map.txt（不进 APK），每行一条：
//   <DEX 类名>.<方法> <DEX 行> -> <文件>:<行>
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/diagnostics.h"

namespace tiedirect {

// 一个行号映射点：DEX 地址 → 源码行。
struct DebugPosition {
  uint32_t address = 0;  // 16 位码元为单位的 DEX 地址
  int32_t line = 0;      // 1-based 源码行
};

// 编码一个方法的 debug_info_item。行号倒退或溢出时报 TD-D-112 并
// 返回空向量。positions 须按 address 升序；为空时只发首尾标记。
std::vector<uint8_t> emit_debug_info(uint32_t line_start,
                                     const std::vector<DebugPosition>& positions,
                                     Diagnostics& diags);

// 行号映射文件的一条记录。source 为 "event"（取自 .t 事件声明行）或
// "template"（模板自带行，无 .t 来源）。
struct LineMapEntry {
  std::string dex_name;  // 如 "com/example/demo/TieDirectActivity.onRequestPermissionsResult"
  uint32_t dex_line = 0;
  std::string file;      // 工程相对路径；template 时为 ""
  uint32_t line = 0;
  std::string source;    // "event" | "template"
};

std::string format_line_map_entry(const LineMapEntry& e);
// 写行号映射文件；写失败报 TD-D-113 并返回 false。
bool write_line_map(const std::string& path,
                    const std::vector<LineMapEntry>& entries, Diagnostics& diags);

}  // namespace tiedirect
