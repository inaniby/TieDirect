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

}  // namespace tiedirect
