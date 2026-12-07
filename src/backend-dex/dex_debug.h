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
// 第 4 阶段 C14 增加状态机条目（同款形态，见 state_machine_line_map）：
//   <方法限定名>$StateMachine <段号> -> <文件>:<行>
//   <方法限定名>$Frame.<字段名> <字段序号> -> <文件>:<行>
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/diagnostics.h"
#include "ir/ir.h"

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

// 行号映射文件的一条记录。source 为 "event"（取自 .t 事件声明行）、
// "template"（模板自带行，无 .t 来源）、"state_machine"（第 4 阶段
// C14：状态机段首行，见 state_machine_line_map）或 "frame_field"
// （第 4 阶段 C14：帧字段溯源，见 state_machine_line_map）。
struct LineMapEntry {
  std::string dex_name;  // 如 "com/example/demo/TieDirectActivity.onRequestPermissionsResult"
  uint32_t dex_line = 0;
  std::string file;      // 工程相对路径；template 时为 ""
  uint32_t line = 0;
  std::string source;    // "event" | "template" | "state_machine" | "frame_field"
};

std::string format_line_map_entry(const LineMapEntry& e);
// 写行号映射文件；写失败报 TD-D-113 并返回 false。
bool write_line_map(const std::string& path,
                    const std::vector<LineMapEntry>& entries, Diagnostics& diags);

// 第 4 阶段 C14：状态机行号映射（设计稿 §6.7 / §12 C14 行，沿用
// §5.6 的行号回溯形态，不另立新格式）。每状态机入口函数出条目：
//   段首行：<方法限定名>$StateMachine <段号> -> <文件>:<行>
//   帧字段：<方法限定名>$Frame.<字段名> <字段序号> -> <文件>:<行>
// （字段序号为帧类字段顺序，从 0 起；行号为溯源声明行）。
// 条目按模块函数顺序、段号/字段顺序出，确定性。行号映射文件须覆盖
// 全部段与全部帧字段（ir_verify 已核对覆盖，否则 TD-I-104）。
std::vector<LineMapEntry> state_machine_line_map(const IrModule& ir);

// 读回行号映射文件（tiecc diagnose --map 的查表用）；读不到或任一
// 非空行格式错误时返回 false 并填 error（不抛诊断码——查表是 CLI
// 操作，错误由调用方按 CLI-001 报）。
bool parse_line_map(const std::string& path,
                    std::vector<LineMapEntry>* entries, std::string* error);
// 在已解析的条目中按（名，号）查表；找到且有源码位置时填 file/line
// 并返回 true，否则返回 false。
bool lookup_line_map(const std::vector<LineMapEntry>& entries,
                     const std::string& name, uint32_t number,
                     std::string* file, uint32_t* line);

}  // namespace tiedirect
