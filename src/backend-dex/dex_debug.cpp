// debug_info_item 状态机发射与行号映射文件（设计 §2.7）。
#include "backend-dex/dex_debug.h"

#include <fstream>

#include "common/leb128.h"

namespace tiedirect {
namespace {

// DBG 操作码（Dalvik 规范，与 dex_verify.* 的解码表各自独立拼写，
// D-INT-30：检查与发射不得共用同一张表）。
constexpr uint8_t kDbgEndSequence = 0x00;
constexpr uint8_t kDbgAdvancePc = 0x01;
constexpr uint8_t kDbgAdvanceLine = 0x02;
constexpr uint8_t kDbgSetPrologueEnd = 0x06;
constexpr uint8_t kDbgSetEpilogueBegin = 0x07;
constexpr uint8_t kDbgFirstSpecial = 0x0a;
// 特殊操作码：opcode = 0x0a + address_delta * 15 + (line_delta + 4)，
// 其中 address_delta ∈ [0, 14]，line_delta ∈ [-4, +10]。
constexpr int kSpecialLineRange = 15;  // 每地址步 15 个行差槽位
constexpr int kSpecialLineBias = 4;

}  // namespace

std::vector<uint8_t> emit_debug_info(uint32_t line_start,
                                     const std::vector<DebugPosition>& positions,
                                     Diagnostics& diags) {
  auto fail = [&diags](const std::string& msg) {
    diags.error("TD-D-112", msg, SourceRange{});
    return std::vector<uint8_t>{};
  };
  if (line_start == 0) return fail("debug_info 生成失败：line_start 为 0");
  std::vector<uint8_t> out;
  append_uleb128(out, line_start);
  append_uleb128(out, 0);  // parameters_size：第 2 段不记参数名
  out.push_back(kDbgSetPrologueEnd);

  uint32_t address = 0;
  int32_t line = static_cast<int32_t>(line_start);
  for (const DebugPosition& p : positions) {
    if (p.address < address) {
      return fail("debug_info 生成失败：映射点地址倒退");
    }
    if (p.line < line) {
      return fail("debug_info 生成失败：行号倒退");
    }
    uint32_t addr_delta = p.address - address;
    int32_t line_delta = p.line - line;
    // 行差/地址差超出特殊操作码表示范围时，先发 advance 操作码。
    if (line_delta < -4 || line_delta > 10 || addr_delta >= 15) {
      if (addr_delta != 0) {
        out.push_back(kDbgAdvancePc);
        append_uleb128(out, addr_delta);
      }
      if (line_delta != 0) {
        out.push_back(kDbgAdvanceLine);
        append_sleb128(out, line_delta);
      }
      addr_delta = 0;
      line_delta = 0;
    }
    uint8_t special = static_cast<uint8_t>(
        kDbgFirstSpecial +
        static_cast<int>(addr_delta) * kSpecialLineRange +
        static_cast<int>(line_delta + kSpecialLineBias));
    out.push_back(special);
    address = p.address;
    line = p.line;
  }
  out.push_back(kDbgSetEpilogueBegin);
  out.push_back(kDbgEndSequence);
  return out;
}

std::string format_line_map_entry(const LineMapEntry& e) {
  std::string s = e.dex_name + " " + std::to_string(e.dex_line) + " -> ";
  if (e.source == "template") {
    s += "template";
  } else {
    s += e.file + ":" + std::to_string(e.line);
  }
  return s;
}

bool write_line_map(const std::string& path,
                    const std::vector<LineMapEntry>& entries, Diagnostics& diags) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) {
    diags.error("TD-D-113", "行号映射文件写失败：" + path, SourceRange{});
    return false;
  }
  for (const LineMapEntry& e : entries) out << format_line_map_entry(e) << "\n";
  out.flush();
  if (!out) {
    diags.error("TD-D-113", "行号映射文件写失败：" + path, SourceRange{});
    return false;
  }
  return true;
}

std::vector<LineMapEntry> state_machine_line_map(const IrModule& ir) {
  std::vector<LineMapEntry> entries;
  for (const IrFunction& fn : ir.functions) {
    if (!fn.is_state_machine) continue;
    // 段首行：段号 -> 段首源码行（跨 `等待` 单步的恢复点）。
    for (const StateMachineSegmentLine& sl :
         fn.state_machine_segment_lines) {
      if (sl.range.begin.file >= ir.files.size()) continue;
      LineMapEntry e;
      e.dex_name = fn.qualified_name + "$StateMachine";
      e.dex_line = sl.segment;
      e.file = ir.files[sl.range.begin.file];
      e.line = sl.range.begin.line;
      e.source = "state_machine";
      entries.push_back(e);
    }
    // 帧字段：字段序号（帧类字段顺序）-> 溯源声明行。字段顺序即帧
    // 布局顺序；溯源记录按字段名匹配，缺失即跳过（ir_verify 已核对
    // 覆盖，正常管线到不了此处）。
    const IrClass* frame_cls = nullptr;
    for (const IrClass& c : ir.classes)
      if (c.qualified_name == fn.qualified_name + "$Frame")
        frame_cls = &c;
    if (frame_cls == nullptr) continue;
    for (size_t i = 0; i < frame_cls->fields.size(); ++i) {
      const StateMachineFrameField* ff = nullptr;
      for (const auto& f : fn.state_machine_frame_fields)
        if (f.field == frame_cls->fields[i].name) ff = &f;
      if (ff == nullptr || ff->range.begin.file >= ir.files.size())
        continue;
      LineMapEntry e;
      e.dex_name = fn.qualified_name + "$Frame." + frame_cls->fields[i].name;
      e.dex_line = static_cast<uint32_t>(i);
      e.file = ir.files[ff->range.begin.file];
      e.line = ff->range.begin.line;
      e.source = "frame_field";
      entries.push_back(e);
    }
  }
  return entries;
}

namespace {

// 行号映射文件一行的解析：`<名> <号> -> <文件>:<行>` 或
// `<名> <号> -> template`（见 format_line_map_entry）。名中无空格，
// 文件路径可含空格（按 " -> " 与最后一个 ':' 切分）。
bool parse_line_map_line(const std::string& line, LineMapEntry* e) {
  size_t arrow = line.find(" -> ");
  if (arrow == std::string::npos) return false;
  std::string lhs = line.substr(0, arrow);
  std::string rhs = line.substr(arrow + 4);
  size_t sp = lhs.rfind(' ');
  if (sp == std::string::npos) return false;
  e->dex_name = lhs.substr(0, sp);
  if (e->dex_name.empty()) return false;
  try {
    size_t used = 0;
    unsigned long n = std::stoul(lhs.substr(sp + 1), &used);
    if (used != lhs.size() - sp - 1) return false;
    e->dex_line = static_cast<uint32_t>(n);
  } catch (...) {
    return false;
  }
  if (rhs == "template") {
    e->source = "template";
    e->file = "";
    e->line = 0;
    return true;
  }
  size_t colon = rhs.rfind(':');
  if (colon == std::string::npos) return false;
  e->file = rhs.substr(0, colon);
  if (e->file.empty()) return false;
  try {
    size_t used = 0;
    unsigned long n = std::stoul(rhs.substr(colon + 1), &used);
    if (used != rhs.size() - colon - 1) return false;
    e->line = static_cast<uint32_t>(n);
  } catch (...) {
    return false;
  }
  if (e->line == 0) return false;
  // source 按名恢复（文件本身不存 kind）：状态机段与帧字段名带
  // $StateMachine / $Frame. 标记，其余为事件条目。
  if (e->dex_name.size() >= 13 &&
      e->dex_name.compare(e->dex_name.size() - 13, 13,
                          "$StateMachine") == 0) {
    e->source = "state_machine";
  } else if (e->dex_name.find("$Frame.") != std::string::npos) {
    e->source = "frame_field";
  } else {
    e->source = "event";
  }
  return true;
}

}  // namespace

bool parse_line_map(const std::string& path,
                    std::vector<LineMapEntry>* entries, std::string* error) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    if (error) *error = "无法读取行号映射文件：" + path;
    return false;
  }
  std::vector<LineMapEntry> parsed;
  std::string line;
  size_t lineno = 0;
  while (std::getline(in, line)) {
    ++lineno;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    LineMapEntry e;
    if (!parse_line_map_line(line, &e)) {
      if (error)
        *error = "行号映射文件格式错误：" + path + " 第 " +
                 std::to_string(lineno) + " 行";
      return false;
    }
    parsed.push_back(e);
  }
  if (in.bad()) {
    if (error) *error = "读取行号映射文件失败：" + path;
    return false;
  }
  *entries = std::move(parsed);
  return true;
}

bool lookup_line_map(const std::vector<LineMapEntry>& entries,
                     const std::string& name, uint32_t number,
                     std::string* file, uint32_t* line) {
  for (const LineMapEntry& e : entries) {
    if (e.dex_name == name && e.dex_line == number && e.line > 0) {
      if (file != nullptr) *file = e.file;
      if (line != nullptr) *line = e.line;
      return true;
    }
  }
  return false;
}

}  // namespace tiedirect
