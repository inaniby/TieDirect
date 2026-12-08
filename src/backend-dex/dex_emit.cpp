// DEX 文件布局发射（设计 §2.4）+ 写盘前自验（§2.5，TD-D-114）。
#include "backend-dex/dex_emit.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>

#include "backend-dex/dex_debug.h"
#include "binding/binding_table.h"
#include "binding/resource_pool.h"  // W8：自验项 64 的 R$<类型> 形态
#include "common/crypto.h"
#include "common/leb128.h"
#include "common/utf8.h"

namespace tiedirect {
namespace {

// ---- Dalvik opcode 表（本文件独立拼写，对照 Dalvik 字节码规范） ----
// D-INT-30 教训：发射器自验用的 opcode 表与校验器（dex_verify.*）
// 的表、载体模板（carrier_templates.*）的表三份各自独立拼写，不得
// 共用。返回形态（规范值，探针文档曾误写）：
//   0x0e return-void / 0x0f return / 0x10 return-wide / 0x11 return-object
// 指令长度以 16 位码元计；-1 表示本发射器不接受该 opcode。
int emit_opcode_units(uint8_t opcode) {
  switch (opcode) {
    case 0x00: return 1;  // nop
    case 0x01: return 1;  // move (12x; 第 3 段 W4)
    case 0x02: return 2;  // move/from16 (22x; 第 3 段 W11)
    case 0x04: return 1;  // move-wide (12x; 第 3 段 W4)
    case 0x05: return 2;  // move-wide/from16 (22x; 第 3 段 W11)
    case 0x07: return 1;  // move-object (12x; 第 3 段 W4)
    case 0x08: return 2;  // move-object/from16 (22x; 第 3 段 W11)
    case 0x0a: return 1;  // move-result (11x; 第 3 段 W4)
    case 0x0b: return 1;  // move-result-wide (11x; 第 3 段 W4)
    case 0x0c: return 1;  // move-result-object
    case 0x0d: return 1;  // move-exception（第 3 段 W2）
    case 0x0e: return 1;  // return-void
    case 0x0f: return 1;  // return
    case 0x10: return 1;  // return-wide
    case 0x11: return 1;  // return-object
    case 0x12: return 1;  // const/4
    case 0x13: return 2;  // const/16 (21s; 第 3 段 W4)
    case 0x14: return 3;  // const (31i; 第 3 段 W4)
    case 0x15: return 2;  // const/high16 (21h; 第 3 段 W4)
    case 0x16: return 2;  // const-wide/16 (21s; 第 3 段 W4：0x16
                          // 才是 const-wide/16，0x17 是 const-wide/32)
    case 0x17: return 3;  // const-wide/32 (31i; 旧表误标为
                          // const-wide/16，W3 桩体亦随之错写 0x17，W4
                          // 一并修正为 0x16)
    case 0x18: return 5;  // const-wide (51l; 第 3 段 W4)
    case 0x19: return 2;  // const-wide/high16 (21h; 第 3 段 W4)
    case 0x1a: return 2;  // const-string
    case 0x1b: return 3;  // const-string/jumbo (31c; 第 3 段 W4)
    case 0x1c: return 2;  // const-class (21c; 第 3 段 W4)
    case 0x1f: return 2;  // check-cast (21c; 第 3 段 W4)
    case 0x20: return 2;  // instance-of (22c; 第 3 段 W4)
    case 0x21: return 1;  // array-length (12x; 第 3 段 W4)
    case 0x22: return 2;  // new-instance（第 3 段 W2）
    case 0x23: return 2;  // new-array (22c; 第 3 段 W4)
    case 0x27: return 1;  // throw（第 3 段 W2）
    case 0x28: return 1;  // goto（第 3 段 W2）
    case 0x29: return 2;  // goto/16（第 3 段 W2）
    case 0x2a: return 3;  // goto/32（第 3 段 W2）
    case 0x2d:           // cmpl-float (23x; 第 3 段 W4)
    case 0x2e:           // cmpg-float
    case 0x2f:           // cmpl-double
    case 0x30:           // cmpg-double
    case 0x31: return 2;  // cmp-long
    case 0x32:           // if-eq (22t; 第 3 段 W4)
    case 0x33:           // if-ne
    case 0x34:           // if-lt
    case 0x35:           // if-ge
    case 0x36:           // if-gt
    case 0x37: return 2;  // if-le
    case 0x38:           // if-eqz (21t; 第 3 段 W4)
    case 0x39:           // if-nez
    case 0x3a:           // if-ltz
    case 0x3b:           // if-gez
    case 0x3c:           // if-gtz
    case 0x3d: return 2;  // if-lez
    case 0x44:           // aget (23x; 第 3 段 W4)
    case 0x45:           // aget-wide
    case 0x46:           // aget-object
    case 0x47:           // aget-boolean
    case 0x48:           // aget-byte
    case 0x49:           // aget-char
    case 0x4a: return 2;  // aget-short
    case 0x4b:           // aput (23x; 第 3 段 W4)
    case 0x4c:           // aput-wide
    case 0x4d:           // aput-object
    case 0x4e:           // aput-boolean
    case 0x4f:           // aput-byte
    case 0x50:           // aput-char
    case 0x51: return 2;  // aput-short
    case 0x52: return 2;  // iget (22c; 第 3 段 W4)
    case 0x53: return 2;  // iget-wide
    case 0x54: return 2;  // iget-object (22c; 第 3 段 W4)
    case 0x55: return 2;  // iget-boolean (22c; 第 3 段 W4)
    case 0x56: return 2;  // iget-byte (22c; 第 3 段 W4)
    case 0x57: return 2;  // iget-char (22c; 第 3 段 W4)
    case 0x58: return 2;  // iget-short (22c; 第 3 段 W4)
    case 0x59:           // iput（第 3 段 W3：合成 <init> 存捕获字段）
    case 0x5a:           // iput-wide
    case 0x5b:           // iput-object
    case 0x5c:           // iput-boolean
    case 0x5d:           // iput-byte
    case 0x5e:           // iput-char
    case 0x5f: return 2;  // iput-short（22c；AOSP Dalvik 表 52..5f 行）
    case 0x60:           // sget (21c; 第 3 段 W4)
    case 0x61:           // sget-wide
    case 0x62:           // sget-object
    case 0x63:           // sget-boolean
    case 0x64:           // sget-byte
    case 0x65:           // sget-char
    case 0x66: return 2;  // sget-short
    case 0x67:           // sput (21c; 第 3 段 W4)
    case 0x68:           // sput-wide
    case 0x69:           // sput-object
    case 0x6a:           // sput-boolean
    case 0x6b:           // sput-byte
    case 0x6c:           // sput-char
    case 0x6d: return 2;  // sput-short
    case 0x6e: return 3;  // invoke-virtual
    case 0x6f: return 3;  // invoke-super
    case 0x70: return 3;  // invoke-direct
    case 0x71: return 3;  // invoke-static
    case 0x72: return 3;  // invoke-interface
    case 0x74:           // invoke-virtual/range
    case 0x75:           // invoke-super/range
    case 0x76:           // invoke-direct/range
    case 0x77:           // invoke-static/range
    case 0x78: return 3;  // invoke-interface/range
    case 0x7b:           // neg-int (12x; 第 3 段 W4)
    case 0x7c:           // not-int
    case 0x7d:           // neg-long
    case 0x7e:           // not-long
    case 0x7f:           // neg-float
    case 0x80: return 1;  // neg-double
    case 0x81:           // int-to-long (12x; 第 3 段 W4)
    case 0x82:           // int-to-float
    case 0x83:           // int-to-double
    case 0x84:           // long-to-int
    case 0x85:           // long-to-float
    case 0x86:           // long-to-double
    case 0x87:           // float-to-int
    case 0x88:           // float-to-long
    case 0x89:           // float-to-double
    case 0x8a:           // double-to-int
    case 0x8b:           // double-to-long
    case 0x8c:           // double-to-float
    case 0x8d:           // int-to-byte
    case 0x8e:           // int-to-char
    case 0x8f: return 1;  // int-to-short
    case 0x90:           // add-int (23x; 第 3 段 W4)
    case 0x91:           // sub-int
    case 0x92:           // mul-int
    case 0x93:           // div-int
    case 0x94:           // rem-int
    case 0x95:           // and-int
    case 0x96:           // or-int
    case 0x97:           // xor-int
    case 0x98:           // shl-int
    case 0x99:           // shr-int
    case 0x9a:           // ushr-int
    case 0x9b:           // add-long
    case 0x9c:           // sub-long
    case 0x9d:           // mul-long
    case 0x9e:           // div-long
    case 0x9f:           // rem-long
    case 0xa0:           // and-long
    case 0xa1:           // or-long
    case 0xa2:           // xor-long
    case 0xa3:           // shl-long
    case 0xa4:           // shr-long
    case 0xa5:           // ushr-long
    case 0xa6:           // add-float
    case 0xa7:           // sub-float
    case 0xa8:           // mul-float
    case 0xa9:           // div-float
    case 0xaa:           // rem-float
    case 0xab:           // add-double
    case 0xac:           // sub-double
    case 0xad:           // mul-double
    case 0xae:           // div-double
    case 0xaf: return 2;  // rem-double
    default: return -1;
  }
}
bool emit_is_return(uint8_t opcode) {
  return opcode >= 0x0e && opcode <= 0x11;
}
bool emit_is_invoke(uint8_t opcode) {
  return opcode >= 0x6e && opcode <= 0x72;
}
bool emit_is_invoke_range(uint8_t opcode) {
  return opcode >= 0x74 && opcode <= 0x78;
}

// 期望的 return opcode（按 proto 返回类型首字符）。
uint8_t expected_return_opcode(char ret_first) {
  switch (ret_first) {
    case 'V': return 0x0e;
    case 'J':
    case 'D': return 0x10;
    case 'L':
    case '[': return 0x11;
    default: return 0x0f;
  }
}

// ---- code_item 的 try 段编码（第 3 段 W2，DEX 规范） ----
// catch-all 不用 NO_INDEX 编码：encoded_catch_handler 的 size 字段是
// sleb128，非正数表示其后跟一个 catch_all_addr（规范原文 "If
// non-positive"；纯 catch-all 时 size 为 0。设计 §4.1 E-3 写
// type_idx = NO_INDEX 是错的，规范里没有这个槽位；按规范实现）。
// handler_off 是相对 encoded_catch_handler_list 首字节的偏移
// （规范原文 "offset in bytes from the start of the associated
// encoded_catch_handler_list"；D-INT-53：旧码写成相对 code_item
// 首字节，ART 读成 "Bogus handler offset"）。
// 编码 encoded_catch_handler_list，返回字节；handler_offs[i] 为第 i
// 条 try 的处理项在列表内的字节偏移（相对列表首字节）。每条 try 独
// 占一项（不共享；规范允许多条 try 指向同一项，但不共享也合法）。
std::vector<uint8_t> encode_catch_handlers(const CarrierMethod& m,
                                           const DexRefTables& tables,
                                           std::vector<uint32_t>& handler_offs) {
  std::vector<uint8_t> out;
  handler_offs.clear();
  append_uleb128(out, m.tries.size());
  for (const DexTryItem& t : m.tries) {
    handler_offs.push_back(static_cast<uint32_t>(out.size()));
    int typed = 0;
    bool has_catch_all = false;
    for (const DexTryHandler& h : t.handlers) {
      if (h.type_desc.empty()) has_catch_all = true;
      else ++typed;
    }
    int64_t size = has_catch_all ? -typed : typed;
    append_sleb128(out, size);
    for (const DexTryHandler& h : t.handlers) {
      if (h.type_desc.empty()) continue;
      append_uleb128(out,
                     static_cast<uint64_t>(tables.type_index(h.type_desc)));
      append_uleb128(out, h.handler_addr);
    }
    if (has_catch_all) {
      for (const DexTryHandler& h : t.handlers)
        if (h.type_desc.empty()) append_uleb128(out, h.handler_addr);
    }
  }
  return out;
}

// code_item 总字节数（含 try 段）。insns_size 为奇数时 try_items 前
// 补 2 字节填充（规范：try_items 须 4 字节对齐，code_item 首字节已
// 4 字节对齐，16 字节头 + 奇数个码元后需填充）。
size_t code_item_size(const CarrierMethod& m, const DexRefTables& tables) {
  size_t size = 16 + m.code.size() * 2;
  if (m.tries.empty()) return size;
  if (m.code.size() % 2 != 0) size += 2;
  size += m.tries.size() * 8;
  std::vector<uint32_t> offs;
  size += encode_catch_handlers(m, tables, offs).size();
  return size;
}

// 描述符 "(params)ret" 要求的参数寄存器数：J/D 各占 2 个，其余 1 个；
// 非静态方法另加 1 个 this。解析失败返回 -1。
int proto_arg_regs(const std::string& descriptor, bool is_static) {
  size_t open = descriptor.find('(');
  size_t close = descriptor.find(')', open);
  if (open == std::string::npos || close == std::string::npos) return -1;
  int n = is_static ? 0 : 1;
  for (size_t i = open + 1; i < close;) {
    char c = descriptor[i];
    if (c == 'L') {
      size_t semi = descriptor.find(';', i);
      if (semi == std::string::npos || semi > close) return -1;
      i = semi + 1;
      n += 1;
    } else if (c == '[') {
      while (i < close && descriptor[i] == '[') ++i;
      if (i >= close) return -1;
      if (descriptor[i] == 'L') {
        size_t semi = descriptor.find(';', i);
        if (semi == std::string::npos || semi > close) return -1;
        i = semi + 1;
      } else {
        ++i;
      }
      n += 1;
    } else if (c == 'J' || c == 'D') {
      ++i;
      n += 2;
    } else if (c == 'V' || c == 'Z' || c == 'B' || c == 'S' || c == 'C' ||
               c == 'I' || c == 'F') {
      ++i;
      n += 1;
    } else {
      return -1;
    }
  }
  return n;
}

constexpr uint32_t kHeaderSize = 112;
constexpr uint32_t kEndianTag = 0x12345678;
constexpr uint32_t kNoIndex = 0xFFFFFFFF;
constexpr uint32_t kMaxRefCount = 65536;

// map_item 类型（DEX 规范，逐项核对过：0x2003 是 DEBUG_INFO_ITEM，
// 0x2006 是 ANNOTATIONS_DIRECTORY_ITEM——第 2 段的 kMapDebugInfo 曾
// 误写成 0x2006，把 debug_info 段登记成注解目录，真机报 Bad index
// for field annotation（D-INT-36）。类型码表与 D-INT-30 的 opcode 表
// 一样，不得与校验器共用，各持一份、各自对照规范拼写。
constexpr uint16_t kMapHeader = 0x0000;
constexpr uint16_t kMapStringId = 0x0001;
constexpr uint16_t kMapTypeId = 0x0002;
constexpr uint16_t kMapProtoId = 0x0003;
constexpr uint16_t kMapFieldId = 0x0004;
constexpr uint16_t kMapMethodId = 0x0005;
constexpr uint16_t kMapClassDef = 0x0006;
constexpr uint16_t kMapList = 0x1000;
constexpr uint16_t kMapTypeList = 0x1001;
constexpr uint16_t kMapClassData = 0x2000;
constexpr uint16_t kMapCode = 0x2001;
constexpr uint16_t kMapStringData = 0x2002;
constexpr uint16_t kMapDebugInfo = 0x2003;
constexpr uint16_t kMapAnnotationItem = 0x2004;
constexpr uint16_t kMapEncodedArray = 0x2005;  // W8：static_values
constexpr uint16_t kMapAnnotationsDirectory = 0x2006;
// D-INT-48：annotation_set_item 是 0x1003，不是 0x2007（0x2007 在
// DEX 规范里根本不存在；0x2005 是 encoded_array，已被 static_values
// 占用）。旧值 0x2007 来自 W5 的一次错误“订正”（见 STAGE3-REPORT.md
// W5 一节第 5 条），校验器用同一张错表故主机全绿、ART 拒载整个 dex。
// 独立证据：真实 d8 DEX（~/workspace/apk-analysis/work/dex/classes.dex，
// 9,223,648 字节）的 map 有 0x1003（12,253 项）与 0x2005（991 项，
// encoded_array），无 0x2007。
constexpr uint16_t kMapAnnotationSetItem = 0x1003;

uint32_t align4(uint32_t v) { return (v + 3) & ~3u; }

// MUTF-8 编码（DEX 规范）：U+0000 → C0 80；BMP 内按 UTF-8 编；
// > U+FFFF 编为代理对，各 3 字节。返回 utf16 码元数（-1 表示非法）。
int encode_mutf8(const std::string& s, std::vector<uint8_t>& out) {
  out.clear();
  size_t pos = 0;
  int utf16_size = 0;
  auto put3 = [&out](uint32_t cp) {
    out.push_back(static_cast<uint8_t>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<uint8_t>(0x80 | (cp & 0x3F)));
  };
  while (pos < s.size()) {
    char32_t cp = 0;
    size_t len = 0;
    if (!decode_utf8(s, pos, cp, len)) return -1;
    pos += len;
    if (cp == 0) {
      out.push_back(0xC0);
      out.push_back(0x80);
      utf16_size += 1;
    } else if (cp < 0x80) {
      out.push_back(static_cast<uint8_t>(cp));
      utf16_size += 1;
    } else if (cp < 0x800) {
      out.push_back(static_cast<uint8_t>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<uint8_t>(0x80 | (cp & 0x3F)));
      utf16_size += 1;
    } else if (cp < 0x10000) {
      put3(static_cast<uint32_t>(cp));
      utf16_size += 1;
    } else {
      uint32_t v = static_cast<uint32_t>(cp) - 0x10000;
      put3(0xD800 + (v >> 10));
      put3(0xDC00 + (v & 0x3FF));
      utf16_size += 2;
    }
  }
  return utf16_size;
}

void put_u16_at(std::vector<uint8_t>& out, size_t off, uint16_t v) {
  out[off] = static_cast<uint8_t>(v & 0xFF);
  out[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}
void put_u32_at(std::vector<uint8_t>& out, size_t off, uint32_t v) {
  out[off] = static_cast<uint8_t>(v & 0xFF);
  out[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
  out[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
  out[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

uint16_t read_u16(const std::vector<uint8_t>& b, size_t off) {
  return static_cast<uint16_t>(b[off] | (b[off + 1] << 8));
}
uint32_t read_u32(const std::vector<uint8_t>& b, size_t off) {
  return static_cast<uint32_t>(b[off]) | (static_cast<uint32_t>(b[off + 1]) << 8) |
         (static_cast<uint32_t>(b[off + 2]) << 16) |
         (static_cast<uint32_t>(b[off + 3]) << 24);
}

// 单个类型描述符合法性（TD-D-107）：V/Z/B/S/C/I/J/F/D、L...;、[...。
bool valid_type_descriptor(const std::string& t) {
  size_t i = 0;
  int dims = 0;
  while (i < t.size() && t[i] == '[') {
    ++i;
    ++dims;
    if (dims > 255) return false;
  }
  if (i >= t.size()) return false;
  char c = t[i];
  if (c == 'L') {
    if (t.size() < 3 || t.back() != ';') return false;
    return t.find(';', i + 1) == t.size() - 1;
  }
  if (dims > 0) return c == 'Z' || c == 'B' || c == 'S' || c == 'C' ||
                        c == 'I' || c == 'J' || c == 'F' || c == 'D' ||
                        c == 'L';
  return c == 'V' || c == 'Z' || c == 'B' || c == 'S' || c == 'C' ||
         c == 'I' || c == 'J' || c == 'F' || c == 'D';
}

struct SelfCheckFailure {
  int item = 0;
  std::string detail;
};

// 发射器自验（写盘前）：逐项核对刚生成的字节。失败返回 false。
bool self_check(const std::vector<uint8_t>& bytes, const CarrierSet& carriers,
                const DexRefTables& tables, SelfCheckFailure& fail) {
  auto bad = [&fail](int item, const std::string& detail) {
    fail.item = item;
    fail.detail = detail;
    return false;
  };
  if (bytes.size() < kHeaderSize) return bad(1, "文件小于 header");
  if (std::memcmp(bytes.data(), "dex\n038\0", 8) != 0) {
    return bad(2, "magic 不是 dex\\n038\\0");
  }
  uint32_t file_size = read_u32(bytes, 32);
  if (file_size != bytes.size()) return bad(3, "file_size 与实际大小不一致");
  if (read_u32(bytes, 36) != kHeaderSize) return bad(4, "header_size 不是 112");
  if (read_u32(bytes, 40) != kEndianTag) return bad(5, "endian_tag 错误");
  if (read_u32(bytes, 44) != 0 || read_u32(bytes, 48) != 0) {
    return bad(6, "link_size/link_off 非零");
  }
  uint32_t map_off = read_u32(bytes, 52);
  if (map_off == 0 || map_off >= bytes.size()) return bad(7, "map_off 非法");
  if (map_off % 4 != 0) return bad(46, "map_off 未 4 字节对齐（D-INT-32）");
  // checksum 与 signature 与内容一致。
  uint32_t stored_checksum = read_u32(bytes, 8);
  if (stored_checksum != adler32(bytes.data() + 12, bytes.size() - 12)) {
    return bad(8, "checksum 与内容不一致");
  }
  std::array<uint8_t, 20> sig = sha1(bytes.data() + 32, bytes.size() - 32);
  if (std::memcmp(bytes.data() + 12, sig.data(), 20) != 0) {
    return bad(9, "signature 与内容不一致");
  }
  // 各 id 表大小与表头一致。
  auto check_size_off = [&](int item, uint32_t size_off, uint32_t off_off,
                            uint32_t expect_size) {
    if (read_u32(bytes, size_off) != expect_size) {
      return bad(item, "表大小与模型不一致");
    }
    uint32_t off = read_u32(bytes, off_off);
    if (expect_size == 0) {
      if (off != 0) return bad(item, "空表偏移非零");
    } else if (off == 0 || off >= bytes.size()) {
      return bad(item, "表偏移非法");
    }
    return true;
  };
  if (!check_size_off(10, 56, 60, static_cast<uint32_t>(tables.strings.size()))) {
    return false;
  }
  if (!check_size_off(11, 64, 68, static_cast<uint32_t>(tables.types.size()))) {
    return false;
  }
  if (!check_size_off(12, 72, 76, static_cast<uint32_t>(tables.protos.size()))) {
    return false;
  }
  if (!check_size_off(13, 80, 84, static_cast<uint32_t>(tables.fields.size()))) {
    return false;
  }
  if (!check_size_off(14, 88, 92, static_cast<uint32_t>(tables.methods.size()))) {
    return false;
  }
  if (!check_size_off(15, 96, 100, static_cast<uint32_t>(carriers.classes.size()))) {
    return false;
  }
  uint32_t data_off = read_u32(bytes, 108);
  uint32_t data_size = read_u32(bytes, 104);
  if (data_off == 0 || data_off + data_size != bytes.size()) {
    return bad(16, "data_off/data_size 与文件尾不一致");
  }
  // string_ids：每条指向的 string_data 与模型一致（utf16_size + 内容）。
  uint32_t string_ids_off = read_u32(bytes, 60);
  for (size_t i = 0; i < tables.strings.size(); ++i) {
    uint32_t sdo = read_u32(bytes, string_ids_off + i * 4);
    if (sdo == 0 || sdo >= bytes.size()) return bad(17, "string_data_off 非法");
    uint64_t utf16_size = 0;
    size_t n = 0;
    if (!decode_uleb128(bytes.data() + sdo, bytes.size() - sdo, utf16_size, n)) {
      return bad(18, "string_data 的 utf16_size 解码失败");
    }
    std::vector<uint8_t> mutf8;
    int got = encode_mutf8(tables.strings[i], mutf8);
    if (got < 0 || static_cast<uint64_t>(got) != utf16_size) {
      return bad(19, "string_data 的 utf16_size 与模型不一致");
    }
    if (sdo + n + mutf8.size() >= bytes.size() ||
        std::memcmp(bytes.data() + sdo + n, mutf8.data(), mutf8.size()) != 0 ||
        bytes[sdo + n + mutf8.size()] != 0) {
      return bad(20, "string_data 内容与模型不一致");
    }
  }
  // type_ids / proto_ids / field_ids / method_ids 内容与模型一致。
  uint32_t type_ids_off = read_u32(bytes, 68);
  for (size_t i = 0; i < tables.types.size(); ++i) {
    int sidx = tables.string_index(tables.types[i]);
    if (read_u32(bytes, type_ids_off + i * 4) != static_cast<uint32_t>(sidx)) {
      return bad(21, "type_ids 内容与模型不一致");
    }
  }
  uint32_t proto_ids_off = read_u32(bytes, 76);
  for (size_t i = 0; i < tables.protos.size(); ++i) {
    const auto& p = tables.protos[i];
    size_t base = proto_ids_off + i * 12;
    if (read_u32(bytes, base) !=
            static_cast<uint32_t>(tables.string_index(p.shorty)) ||
        read_u32(bytes, base + 4) !=
            static_cast<uint32_t>(tables.type_index(p.return_type))) {
      return bad(22, "proto_ids 内容与模型不一致");
    }
  }
  uint32_t field_ids_off = read_u32(bytes, 84);
  for (size_t i = 0; i < tables.fields.size(); ++i) {
    const auto& f = tables.fields[i];
    size_t base = field_ids_off + i * 8;
    if (read_u16(bytes, base) !=
            static_cast<uint16_t>(tables.type_index(f.class_desc)) ||
        read_u16(bytes, base + 2) !=
            static_cast<uint16_t>(tables.type_index(f.type)) ||
        read_u32(bytes, base + 4) !=
            static_cast<uint32_t>(tables.string_index(f.name))) {
      return bad(23, "field_ids 内容与模型不一致");
    }
  }
  uint32_t method_ids_off = read_u32(bytes, 92);
  for (size_t i = 0; i < tables.methods.size(); ++i) {
    const auto& m = tables.methods[i];
    size_t base = method_ids_off + i * 8;
    if (read_u16(bytes, base) !=
            static_cast<uint16_t>(tables.type_index(m.class_desc)) ||
        read_u16(bytes, base + 2) != static_cast<uint16_t>(
                                         tables.proto_index_for_descriptor(m.proto)) ||
        read_u32(bytes, base + 4) !=
            static_cast<uint32_t>(tables.string_index(m.name))) {
      return bad(24, "method_ids 内容与模型不一致");
    }
  }
  // class_defs：无同名重复、父类索引合法、class_data_off 非零、按
  // class_idx 升序。
  uint32_t class_defs_off = read_u32(bytes, 100);
  std::set<std::string> seen_classes;
  uint32_t prev_class_idx = 0;
  for (size_t i = 0; i < carriers.classes.size(); ++i) {
    size_t base = class_defs_off + i * 32;
    uint32_t class_idx = read_u32(bytes, base);
    if (class_idx >= tables.types.size()) return bad(25, "class_idx 越界");
    if (i > 0 && class_idx < prev_class_idx) {
      return bad(45, "class_defs 未按 class_idx 排序");
    }
    prev_class_idx = class_idx;
    std::string desc = tables.types[class_idx];
    if (!seen_classes.insert(desc).second) return bad(26, "class_defs 同名重复");
    uint32_t super_idx = read_u32(bytes, base + 8);
    if (super_idx != kNoIndex && super_idx >= tables.types.size()) {
      return bad(27, "superclass_idx 越界");
    }
    if (read_u32(bytes, base + 24) == 0) return bad(28, "class_data_off 为零");
  }
  // code_item：逐方法走指令，核对 return opcode 与 proto 返回类型、
  // move-result 紧跟 invoke、引用索引在范围内、寄存器数。
  for (const CarrierClass& cls : carriers.classes) {
    for (const CarrierMethod& m : cls.methods) {
      if (m.code.empty()) continue;  // native 方法无 code
      std::string ret;
      // 描述符已在排表时校验；此处只取返回类型首字符。
      size_t close = m.descriptor.find(')');
      ret = m.descriptor.substr(close + 1);
      uint8_t want_ret = expected_return_opcode(ret.empty() ? '?' : ret[0]);
      // try 记录自验（第 3 段 W2，自验项 50+）。
      std::set<size_t> handler_entries;
      for (const DexTryItem& t : m.tries)
        for (const DexTryHandler& h : t.handlers)
          handler_entries.insert(h.handler_addr);
      for (size_t i = 0; i < m.tries.size(); ++i) {
        const DexTryItem& t = m.tries[i];
        if (i > 0 && t.start_addr < m.tries[i - 1].start_addr)
          return bad(50, "try_items 未按 start_addr 排序");
        if (t.insn_count == 0 ||
            static_cast<size_t>(t.start_addr) + t.insn_count >
                m.code.size())
          return bad(51, "try 范围为空或超出 insns");
        if (t.handlers.empty()) return bad(52, "try 无处理块");
        bool seen_catch_all = false;
        for (size_t j = 0; j < t.handlers.size(); ++j) {
          const DexTryHandler& h = t.handlers[j];
          if (h.handler_addr >= m.code.size())
            return bad(53, "处理块入口超出 insns");
          if (h.type_desc.empty()) {
            if (seen_catch_all) return bad(54, "try 有多个 catch-all");
            if (j + 1 != t.handlers.size())
              return bad(54, "catch-all 须为最后一个处理块");
            seen_catch_all = true;
          } else if (tables.type_index(h.type_desc) < 0) {
            return bad(55, "catch 类型不在类型表");
          }
        }
        // 范围只许包含（嵌套）、不许部分重叠：真实 Java 的嵌套 try
        // 天然重叠，ART 按 innermost-first 解析；自验不得比 ART
        // 更严（D-INT-34）。
        for (size_t j = 0; j < m.tries.size(); ++j) {
          if (j == i) continue;
          const DexTryItem& o = m.tries[j];
          bool overlap =
              t.start_addr < o.start_addr + o.insn_count &&
              o.start_addr < t.start_addr + t.insn_count;
          if (!overlap) continue;
          bool contains =
              t.start_addr <= o.start_addr &&
              o.start_addr + o.insn_count <=
                  t.start_addr + t.insn_count;
          bool contained =
              o.start_addr <= t.start_addr &&
              t.start_addr + t.insn_count <=
                  o.start_addr + o.insn_count;
          if (!contains && !contained)
            return bad(56, "try 范围部分重叠（只许包含、不许交叉）");
        }
      }
      size_t pc = 0;
      bool prev_invoke = false;
      bool saw_return = false;
      while (pc < m.code.size()) {
        uint8_t op = static_cast<uint8_t>(m.code[pc] & 0xFF);
        int units = emit_opcode_units(op);
        if (units < 0) return bad(29, "code 含未知 opcode");
        if (pc + static_cast<size_t>(units) > m.code.size()) {
          return bad(30, "指令超出 code 长度");
        }
        if (op == 0x0c && !prev_invoke) {
          return bad(31, "move-result* 未紧跟 invoke-kind");
        }
        if (op == 0x0d && handler_entries.count(pc) == 0) {
          return bad(57, "move-exception 不在处理块入口");
        }
        if (op == 0x22) {  // new-instance
          uint16_t ref = m.code[pc + 1];
          if (ref >= tables.types.size())
            return bad(58, "new-instance 类型引用越界");
        }
        if (op == 0x27) {  // throw：须被 try 覆盖，或位于处理块内
          // （处理块内的 throw 是重抛，沿调用链/ JNI 边界外传）。
          // 模型约定：处理块代码排在正常代码之后，故“处理块内”等
          // 价于 pc 不小于首个处理块入口。
          bool covered = false;
          for (const DexTryItem& t : m.tries) {
            if (pc >= t.start_addr &&
                pc < static_cast<size_t>(t.start_addr) + t.insn_count)
              covered = true;
          }
          bool in_handler = !handler_entries.empty() &&
                            pc >= *handler_entries.begin();
          if (!covered && !in_handler)
            return bad(59, "throw 未被 try 覆盖（载体方法异常不得漏出境）");
        }
        if (op == 0x28 || op == 0x29 || op == 0x2a) {  // goto 系列
          int32_t off = 0;
          if (op == 0x28) {
            off = static_cast<int8_t>((m.code[pc] >> 8) & 0xFF);
          } else if (op == 0x29) {
            off = static_cast<int16_t>(m.code[pc + 1]);
          } else {
            off = static_cast<int32_t>(
                static_cast<uint32_t>(m.code[pc + 1]) |
                (static_cast<uint32_t>(m.code[pc + 2]) << 16));
          }
          int64_t target = static_cast<int64_t>(pc) + off;
          if (target < 0 || target >= static_cast<int64_t>(m.code.size()))
            return bad(60, "goto 目标超出 insns");
        }
        if (emit_is_return(op)) {
          // 处理块入口处的 return 是合法出口（非唯一出口）：
          // 正常代码的 return 后紧跟处理块代码。
          if (pc + static_cast<size_t>(units) != m.code.size() &&
              handler_entries.count(pc + static_cast<size_t>(units)) == 0) {
            return bad(32, "return 之后仍有指令（非唯一出口）");
          }
          if (op != want_ret) return bad(33, "return opcode 与 proto 返回类型不一致");
          saw_return = true;
        }
        if (emit_is_invoke(op) || emit_is_invoke_range(op)) {
          uint16_t ref = m.code[pc + 1];
          if (ref >= tables.methods.size()) return bad(34, "invoke 方法引用越界");
          // 35c/3rc 参数个数须与被调方法原型一致（D-INT-38）。
          const std::string& proto = tables.methods[ref].proto;
          if (emit_is_invoke(op)) {  // 35c：A 在 bits 12–15，G 在 bits 8–11
            int want = proto_arg_regs(proto, op == 0x71);
            int arg_count = (m.code[pc] >> 12) & 0xF;
            if (want < 0 || arg_count != want || arg_count > 5) {
              return bad(48, "invoke(35c) 参数个数与 proto 不符 (D-INT-38)");
            }
            // D-INT-61: invoke 的传出参数个数不得超过方法 outs_size
            //（ART 验的就是这一项；旧自验只核对与 proto 一致，不管
            // outs_size，code-a-demo $code$1 的 outs=1/实参 2 即漏网）。
            if (arg_count > m.outs_size) {
              return bad(65, "invoke(35c) 参数个数超出 outs_size (D-INT-61)");
            }
            uint16_t unit2 = m.code[pc + 2];
            uint16_t regs35[5] = {
                static_cast<uint16_t>(unit2 & 0xF),
                static_cast<uint16_t>((unit2 >> 4) & 0xF),
                static_cast<uint16_t>((unit2 >> 8) & 0xF),
                static_cast<uint16_t>((unit2 >> 12) & 0xF),
                static_cast<uint16_t>((m.code[pc] >> 8) & 0xF)};
            for (int i = 0; i < arg_count; ++i) {
              if (regs35[i] >= m.registers_size) {
                return bad(48,
                           "invoke(35c) 参数寄存器超出 registers_size (D-INT-38)");
              }
            }
          } else {  // 3rc：个数在 bits 8–15，首寄存器在 word2
            int want = proto_arg_regs(proto, op == 0x77);
            int arg_count = (m.code[pc] >> 8) & 0xFF;
            if (want < 0 || arg_count != want) {
              return bad(49, "invoke/range 参数个数与 proto 不符 (D-INT-38)");
            }
            // D-INT-61: 同上，/range 的传出参数个数也不得超过 outs_size。
            if (arg_count > m.outs_size) {
              return bad(65,
                         "invoke/range 参数个数超出 outs_size (D-INT-61)");
            }
            uint16_t first_reg = m.code[pc + 2];
            if (arg_count > 0 &&
                static_cast<uint32_t>(first_reg) +
                        static_cast<uint32_t>(arg_count) >
                    m.registers_size) {
              return bad(49,
                         "invoke/range 首寄存器超出 registers_size (D-INT-38)");
            }
          }
        }
        if (op == 0x53) {  // iget-wide
          uint16_t ref = m.code[pc + 1];
          if (ref >= tables.fields.size()) return bad(35, "iget 字段引用越界");
        }
        if (op >= 0x59 && op <= 0x5f) {  // iput*（第 3 段 W3）
          uint16_t ref = m.code[pc + 1];
          if (ref >= tables.fields.size()) return bad(61, "iput 字段引用越界");
        }
        if (op == 0x1a) {  // const-string
          uint16_t ref = m.code[pc + 1];
          if (ref >= tables.strings.size()) return bad(36, "const-string 引用越界");
        }
        // 寄存器操作数不得超出 registers_size（只核 11x/22c 的 A/B 槽）。
        if (op == 0x0c || op == 0x0d || op == 0x27 || emit_is_return(op)) {
          int reg = (m.code[pc] >> 8) & 0xF;
          if (op != 0x0e && reg >= m.registers_size) {
            return bad(37, "寄存器超出 registers_size");
          }
        }
        prev_invoke = emit_is_invoke(op) || emit_is_invoke_range(op);
        pc += static_cast<size_t>(units);
      }
      if (!saw_return) return bad(38, "方法无 return 出口");
    }
  }
  // map_list：按偏移排序、类型唯一、覆盖 [0, file_size)。
  {
    size_t base = map_off;
    if (map_off + 4 > bytes.size()) return bad(39, "map_list 截断");
    uint32_t count = read_u32(bytes, base);
    if (count == 0) return bad(40, "map_list 为空");
    uint32_t prev_off = 0;
    std::set<uint16_t> seen_types;
    for (uint32_t i = 0; i < count; ++i) {
      size_t e = base + 4 + i * 12;
      if (e + 12 > bytes.size()) return bad(41, "map_list 条目截断");
      uint16_t type = read_u16(bytes, e);
      uint32_t size = read_u32(bytes, e + 4);
      uint32_t off = read_u32(bytes, e + 8);
      if (!seen_types.insert(type).second) return bad(42, "map_list 类型重复");
      if (off < prev_off) return bad(43, "map_list 未按偏移排序");
      if (off % 4 != 0) {
        return bad(47, "map_list 条目偏移未 4 字节对齐（D-INT-32）");
      }
      if (off >= bytes.size() || (size > 0 && off + 1 > bytes.size())) {
        return bad(44, "map_list 条目偏移非法");
      }
      prev_off = off;
    }
  }
  // 自验项 62（第 3 段 W5，E-1）：注解目录/集/项交叉一致。走字节
  // 读目录：类级注解恒无（CarrierClass 无类级注解数据），字段与
  // 参数注解恒无；method_idx 合法；集大小 > 0；项的可见性字节
  // ∈ {0,1,2}、type_idx 合法、encoded_annotation 大小为 0（本段
  // 只发零元注解）。
  {
    uint32_t class_defs_off = read_u32(bytes, 100);
    for (size_t ci = 0; ci < carriers.classes.size(); ++ci) {
      size_t base = class_defs_off + ci * 32;
      uint32_t ann_off = read_u32(bytes, base + 20);
      if (ann_off == 0) continue;
      if (ann_off + 16 > bytes.size()) return bad(62, "注解目录截断");
      if (read_u32(bytes, ann_off) != 0) return bad(62, "类级注解非空");
      if (read_u32(bytes, ann_off + 4) != 0)
        return bad(62, "字段注解非空");
      uint32_t methods_size = read_u32(bytes, ann_off + 8);
      if (read_u32(bytes, ann_off + 12) != 0)
        return bad(62, "参数注解非空");
      if (methods_size == 0) return bad(62, "注解目录方法数为 0");
      if (ann_off + 16 + methods_size * 8 > bytes.size())
        return bad(62, "注解目录方法条目截断");
      for (uint32_t k = 0; k < methods_size; ++k) {
        uint32_t method_idx = read_u32(bytes, ann_off + 16 + k * 8);
        if (method_idx >= tables.methods.size())
          return bad(62, "注解 method_idx 越界");
        uint32_t set_off = read_u32(bytes, ann_off + 16 + k * 8 + 4);
        if (set_off == 0 || set_off + 4 > bytes.size())
          return bad(62, "注解集偏移非法");
        uint32_t set_size = read_u32(bytes, set_off);
        if (set_size == 0) return bad(62, "注解集为空");
        if (set_off + 4 + set_size * 4 > bytes.size())
          return bad(62, "注解集截断");
        for (uint32_t j = 0; j < set_size; ++j) {
          uint32_t item_off = read_u32(bytes, set_off + 4 + j * 4);
          if (item_off == 0 || item_off >= bytes.size())
            return bad(62, "注解项偏移非法");
          uint8_t vis = bytes[item_off];
          if (vis > 2) return bad(62, "注解可见性字节非法");
          uint64_t type_idx = 0;
          size_t read = 0;
          if (!decode_uleb128(bytes.data() + item_off + 1,
                              bytes.size() - item_off - 1, type_idx, read))
            return bad(62, "注解 type_idx 解码失败");
          if (type_idx >= tables.types.size())
            return bad(62, "注解 type_idx 越界");
          uint64_t ann_size = 0;
          size_t read2 = 0;
          if (!decode_uleb128(bytes.data() + item_off + 1 + read,
                              bytes.size() - item_off - 1 - read, ann_size,
                              read2))
            return bad(62, "注解大小解码失败");
          if (ann_size != 0) return bad(62, "注解含元素（本段只发零元注解）");
        }
      }
    }
  }
  // 自验项 63（第 3 段 W5，E-2）：接口 type_list 无重复、不是类自
  // 身、不是父类。
  {
    uint32_t class_defs_off = read_u32(bytes, 100);
    for (size_t ci = 0; ci < carriers.classes.size(); ++ci) {
      size_t base = class_defs_off + ci * 32;
      uint32_t class_idx = read_u32(bytes, base);
      uint32_t super_idx = read_u32(bytes, base + 8);
      uint32_t ifaces_off = read_u32(bytes, base + 12);
      if (ifaces_off == 0) continue;
      if (ifaces_off + 4 > bytes.size()) return bad(63, "接口列表截断");
      uint32_t count = read_u32(bytes, ifaces_off);
      if (ifaces_off + 4 + count * 2 > bytes.size())
        return bad(63, "接口列表截断");
      std::set<uint16_t> seen;
      for (uint32_t k = 0; k < count; ++k) {
        uint16_t idx = read_u16(bytes, ifaces_off + 4 + k * 2);
        if (!seen.insert(idx).second) return bad(63, "接口重复");
        if (idx >= tables.types.size()) return bad(63, "接口 type_idx 越界");
        if (idx == class_idx) return bad(63, "接口是类自身");
        if (idx == super_idx) return bad(63, "接口是父类");
      }
    }
  }
  // 自验项 64（第 3 段 W5，E-7）：合成命名形态。含 '$' 的类名末段
  // 须为 "$Code"（持有类）或 "$<数字>"（合成内部类）；含 '$' 的
  // 方法名须为 "$code$<数字>"。第 3 段 W8：R$<白名单类型>（R 类
  // 内部类形态）亦合法。
  {
    auto is_digits = [](const std::string& s) {
      if (s.empty()) return false;
      for (char c : s)
        if (c < '0' || c > '9') return false;
      return true;
    };
    for (const CarrierClass& cls : carriers.classes) {
      std::string last = cls.binary_name;
      size_t slash = last.rfind('/');
      if (slash != std::string::npos) last = last.substr(slash + 1);
      size_t dollar = last.rfind('$');
      if (dollar != std::string::npos) {
        std::string tail = last.substr(dollar + 1);
        if (tail != "Code" && !is_digits(tail)) {
          std::string head = last.substr(0, dollar);
          if (head != "R" || !IsResourceType(tail))
            return bad(64, "类名含 $ 但不是 $Code/$<数字>/R$<资源类型> 形态：" +
                               cls.binary_name);
        }
      }
      for (const CarrierMethod& m : cls.methods) {
        if (m.name.find('$') == std::string::npos) continue;
        // D-INT-80: "<名>$td" 亦合法——Activity 模式下改名让位的
        // 用户体（attach_synthetic_classes），不是 $code 合成方法。
        bool is_code = m.name.rfind("$code$", 0) == 0 &&
                       is_digits(m.name.substr(6));
        bool is_td = m.name.size() > 3 &&
                     m.name.compare(m.name.size() - 3, 3, "$td") == 0;
        if (!is_code && !is_td)
          return bad(64, "方法名含 $ 但不是 $code$<数字>/$td 形态：" + m.name);
      }
    }
  }
  return true;
}

}  // namespace

std::vector<uint8_t> emit_dex_bytes(const CarrierSet& carriers,
                                    const BindingTable* bindings,
                                    Diagnostics& diags, DexEmitStats* stats) {
  auto fail_empty = [] { return std::vector<uint8_t>{}; };
  if (carriers.classes.empty()) {
    diags.error("TD-D-101", "DEX 发射输入非法：CarrierSet 为空", SourceRange{});
    return fail_empty();
  }
  if (carriers.dex_version != 38) {
    diags.error("TD-D-108", "DEX 版本不受目标设备支持：只发 038",
                SourceRange{});
    return fail_empty();
  }
  DexRefTables tables = build_ref_tables(carriers, diags);
  if (diags.has_errors()) return fail_empty();
  // class_defs 须按 class_idx 排序（DEX 规范）：把类按 type_index
  // 排好序再布局；后续一律用 sorted（自验亦然）。
  CarrierSet sorted = carriers;
  std::sort(sorted.classes.begin(), sorted.classes.end(),
            [&](const CarrierClass& a, const CarrierClass& b) {
              return tables.type_index("L" + a.binary_name + ";") <
                     tables.type_index("L" + b.binary_name + ";");
            });
  if (tables.methods.size() > kMaxRefCount) {
    diags.error("TD-D-102",
                "方法引用数超 65,536（来源：载体类模板；multidex 第 3 段）",
                SourceRange{});
    return fail_empty();
  }
  if (tables.fields.size() > kMaxRefCount) {
    diags.error("TD-D-103",
                "字段引用数超 65,536（来源：载体类模板；multidex 第 3 段）",
                SourceRange{});
    return fail_empty();
  }
  // 描述符合法性（TD-D-107）：字段类型与类描述符。
  for (const CarrierClass& cls : sorted.classes) {
    std::string desc = "L" + cls.binary_name + ";";
    if (!valid_type_descriptor(desc) || !valid_type_descriptor("L" + cls.super_name + ";")) {
      diags.error("TD-D-107", "类型描述符非法：类 " + cls.binary_name,
                  SourceRange{});
      return fail_empty();
    }
    for (const CarrierField& f : cls.fields) {
      if (!valid_type_descriptor(f.type)) {
        diags.error("TD-D-107",
                    "类型描述符非法：字段 " + cls.binary_name + "." + f.name,
                    SourceRange{});
        return fail_empty();
      }
    }
    for (const std::string& iface : cls.interfaces) {
      if (!valid_type_descriptor("L" + iface + ";")) {
        diags.error("TD-D-107", "类型描述符非法：接口 " + iface, SourceRange{});
        return fail_empty();
      }
    }
    // try 的 catch 类型描述符（第 3 段 W2）。
    for (const CarrierMethod& m : cls.methods) {
      for (const DexTryItem& t : m.tries) {
        for (const DexTryHandler& h : t.handlers) {
          if (!h.type_desc.empty() && !valid_type_descriptor(h.type_desc)) {
            diags.error("TD-D-107",
                        "类型描述符非法：catch 类型 " + h.type_desc,
                        SourceRange{});
            return fail_empty();
          }
        }
      }
    }
  }

  // ---- string_data 与 type_list（大小固定，先算好） ----
  std::vector<std::vector<uint8_t>> string_data_items;
  for (const std::string& s : tables.strings) {
    std::vector<uint8_t> mutf8;
    int utf16_size = encode_mutf8(s, mutf8);
    if (utf16_size < 0) {
      diags.error("TD-D-106", "字符串非法（MUTF-8 编码失败）", SourceRange{});
      return fail_empty();
    }
    std::vector<uint8_t> item;
    append_uleb128(item, static_cast<uint64_t>(utf16_size));
    item.insert(item.end(), mutf8.begin(), mutf8.end());
    item.push_back(0);
    string_data_items.push_back(item);
  }
  // type_list：proto 参数表 + 类接口表，按内容去重，先用顺序固定。
  std::map<std::vector<uint16_t>, size_t> type_list_index;
  std::vector<std::vector<uint16_t>> type_lists;
  auto intern_type_list = [&](const std::vector<std::string>& types) {
    std::vector<uint16_t> idxs;
    for (const std::string& t : types) {
      idxs.push_back(static_cast<uint16_t>(tables.type_index(t)));
    }
    auto it = type_list_index.find(idxs);
    if (it != type_list_index.end()) return it->second;
    size_t n = type_lists.size();
    type_list_index[idxs] = n;
    type_lists.push_back(idxs);
    return n;
  };
  std::vector<int> proto_type_list;  // 每 proto 的 type_list 序号，-1 = 无
  for (const auto& p : tables.protos) {
    if (p.params.empty()) {
      proto_type_list.push_back(-1);
    } else {
      proto_type_list.push_back(
          static_cast<int>(intern_type_list(p.params)));
    }
  }
  std::vector<int> class_interfaces_list;
  for (const CarrierClass& cls : sorted.classes) {
    if (cls.interfaces.empty()) {
      class_interfaces_list.push_back(-1);
    } else {
      std::vector<std::string> descs;
      for (const std::string& i : cls.interfaces) descs.push_back("L" + i + ";");
      class_interfaces_list.push_back(
          static_cast<int>(intern_type_list(descs)));
    }
  }

  // ---- debug_info（大小固定） ----
  std::vector<std::vector<uint8_t>> debug_infos;  // 每方法一条，native 为空
  for (const CarrierClass& cls : sorted.classes) {
    for (const CarrierMethod& m : cls.methods) {
      if (m.code.empty() || m.debug_line == 0) {
        debug_infos.push_back({});  // native 方法 / 无行号：无 debug_info
        continue;
      }
      std::vector<DebugPosition> positions;
      // 第 3 段 W4：编译器产物带多点行号映射（debug_positions，按
      // 地址升序）；无此表时沿用 debug_line 的单点形态（地址 0）。
      // emit_debug_info 要求行号不后退：过滤行号小于运行最大值的点。
      if (!m.debug_positions.empty()) {
        uint32_t running_max = 0;
        for (const auto& p : m.debug_positions) {
          uint32_t line = p.second;
          if (line < running_max) continue;
          positions.push_back(
              {p.first, static_cast<int32_t>(line)});
          running_max = line;
        }
      }
      if (positions.empty() && m.debug_line > 0)
        positions.push_back({0, static_cast<int32_t>(m.debug_line)});
      uint32_t line_start =
          positions.empty() ? 1
                            : static_cast<uint32_t>(positions.front().line);
      std::vector<uint8_t> dbg = emit_debug_info(line_start, positions, diags);
      if (diags.has_errors()) return fail_empty();
      debug_infos.push_back(dbg);
    }
  }

  // ---- 注解（第 3 段 W5，E-1）：预计算每类的注解布局。大小只依赖
  // 表（不依赖偏移），故在不动点循环外算好；布局在循环里与
  // debug_info 同段完成（directory 对齐、集与项紧密排列）。
  // 注解类型须在绑定表里可查（设计 §4.1 E-1），描述符非法或类型
  // 不在绑定表时报 TD-D-116（注解发射失败）。
  struct AnnMethod {
    size_t flat = 0;
    std::vector<uint32_t> type_idxs;   // 每注解一个 type_idx
    std::vector<uint8_t> visibilities;
    std::vector<uint32_t> ann_offs;
    uint32_t set_off = 0;
  };
  struct AnnClass {
    size_t class_index = 0;
    std::vector<AnnMethod> methods;
    uint32_t dir_off = 0;
  };
  std::vector<AnnClass> ann_classes;
  {
    size_t flat = 0;
    for (size_t ci = 0; ci < sorted.classes.size(); ++ci) {
      const CarrierClass& cls = sorted.classes[ci];
      AnnClass ac;
      ac.class_index = ci;
      for (const CarrierMethod& m : cls.methods) {
        if (!m.annotations.empty()) {
          AnnMethod am;
          am.flat = flat;
          am.ann_offs.assign(m.annotations.size(), 0);
          for (const CarrierAnnotation& a : m.annotations) {
            if (!valid_type_descriptor(a.type_desc)) {
              diags.error("TD-D-116",
                          "注解类型描述符非法：" + a.type_desc, SourceRange{});
              return fail_empty();
            }
            if (bindings != nullptr) {
              std::string bin =
                  a.type_desc.substr(1, a.type_desc.size() - 2);
              if (bindings->find_class(bin) == nullptr) {
                diags.error("TD-D-116",
                            "注解类型不在绑定表：" + a.type_desc,
                            SourceRange{});
                return fail_empty();
              }
            }
            int tidx = tables.type_index(a.type_desc);
            if (tidx < 0) {
              diags.error("TD-D-116",
                          "注解类型未进类型表：" + a.type_desc, SourceRange{});
              return fail_empty();
            }
            am.type_idxs.push_back(static_cast<uint32_t>(tidx));
            am.visibilities.push_back(a.visibility);
          }
          ac.methods.push_back(am);
        }
        ++flat;
      }
      if (!ac.methods.empty()) ann_classes.push_back(ac);
    }
  }

  // ---- 不动点迭代：class_data 含 code_off（uleb128），code 偏移又依赖
  // class_data 长度；迭代至 class_data 字节稳定（第 0 段探针同法）。----
  size_t method_flat = 0;
  for (const CarrierClass& cls : sorted.classes) method_flat += cls.methods.size();
  std::vector<uint32_t> code_offs(method_flat, 0);
  std::vector<std::vector<uint8_t>> class_datas;
  std::vector<uint32_t> code_item_offsets;
  uint32_t map_off = 0;
  uint32_t file_size = 0;
  std::vector<uint32_t> string_data_offs(tables.strings.size(), 0);
  std::vector<uint32_t> type_list_offs(type_lists.size(), 0);
  std::vector<uint32_t> class_data_offs(sorted.classes.size(), 0);
  std::vector<uint32_t> debug_info_offs(method_flat, 0);
  // class_def.annotations_off：第 2 段恒为 0（无注解）；第 3 段 W5
  // 起，有注解的类在布局里填目录偏移（E-1）；map 里只在有非 0
  // 时登记 0x2006 条目（D-INT-36）。向量化是为了让“某
  // class_def 有注解才登记”这个条件真实可算，而不是写死在 map
  // 组装处。
  std::vector<uint32_t> class_annotations_offs(sorted.classes.size(), 0);

  // W7 性能修复：方法/字段在 class_data 内的顺序只由 method_idx /
  // field_idx 决定，与定点迭代中的 code_off 无关。故每类只排一次，
  // 循环内复用；旧实现每轮迭代都重排（65k 方法时 uleb 长度爬升使
  // 迭代跑多轮，每轮一次 65k 排序 ≈ 230 万次哈希查找），是发射
  // 慢点的大头。排序结果与逐轮重排逐字节一致。
  struct SortedClassBody {
    std::vector<const CarrierMethod*> direct;  // 已按 method_idx 升序
    std::vector<const CarrierMethod*> virt;    // 已按 method_idx 升序
    std::vector<const CarrierField*> fields;   // 已按 field_idx 升序
    // 每个方法的 method_idx（与 direct/virt 向量内顺序一一对应，
    // 循环内直接取，不再调 method_index）。
    std::vector<uint32_t> direct_idx;
    std::vector<uint32_t> virt_idx;
    std::vector<uint32_t> field_idx;
  };
  std::vector<SortedClassBody> sorted_bodies;
  for (const CarrierClass& cls : sorted.classes) {
    SortedClassBody sb;
    const std::string class_desc = "L" + cls.binary_name + ";";
    auto method_idx_of = [&](const CarrierMethod* m) {
      return static_cast<uint32_t>(
          tables.method_index(class_desc, m->name, m->descriptor));
    };
    auto field_idx_of = [&](const CarrierField& f) {
      return static_cast<uint32_t>(
          tables.field_index(class_desc, f.name, f.type));
    };
    // D-INT-95：direct 方法 = 构造器、静态方法、私有方法（DEX 格式
    // 规范）。旧实现只认 <init> 与静态（0x8），把私有实例方法错放
    // 进 virtual 表；libdexfile 校验拒绝（dexdump：Direct/virtual
    // method ... not in expected list）。setupDebugSurface 是首个私有
    // 实例载体方法，故此前未暴露；本机校验器亦未查分类（见
    // dex_verify.cpp 校验项 141），故构建自验与 verify-apk 均放行。
    for (const CarrierMethod& m : cls.methods) {
      if (m.name == "<init>" || (m.access_flags & 0x8) != 0 ||
          (m.access_flags & 0x2) != 0)
        sb.direct.push_back(&m);
      else
        sb.virt.push_back(&m);
    }
    std::sort(sb.direct.begin(), sb.direct.end(),
              [&](const CarrierMethod* a, const CarrierMethod* b) {
                return method_idx_of(a) < method_idx_of(b);
              });
    std::sort(sb.virt.begin(), sb.virt.end(),
              [&](const CarrierMethod* a, const CarrierMethod* b) {
                return method_idx_of(a) < method_idx_of(b);
              });
    for (const CarrierMethod* m : sb.direct) sb.direct_idx.push_back(method_idx_of(m));
    for (const CarrierMethod* m : sb.virt) sb.virt_idx.push_back(method_idx_of(m));
    for (const CarrierField& f : cls.fields) sb.fields.push_back(&f);
    std::sort(sb.fields.begin(), sb.fields.end(),
              [&](const CarrierField* a, const CarrierField* b) {
                return field_idx_of(*a) < field_idx_of(*b);
              });
    for (const CarrierField* f : sb.fields) sb.field_idx.push_back(field_idx_of(*f));
    sorted_bodies.push_back(std::move(sb));
  }

  // ---- static_values（第 3 段 W8，encoded_array）：每类一项，条目
  // 按 class_data 内 static 字段的 field_idx 顺序；数组型静态字段与
  // 无常量初值的引用/数组型字段取 VALUE_NULL（0x1e，AOSP
  // encoded_value）；无常量初值的 primitive 字段取该类型的零值
  // （ART 不接受 null 作 primitive 字段初值，见 D-INT-52）。
  // 无 static 字段的类无此项。纯值字节，与 code_off 无关，不参与
  // 定点迭代。----
  std::vector<std::vector<uint8_t>> static_values_items(sorted.classes.size());
  uint32_t static_values_count = 0;
  {
    auto append_encoded_int = [](std::vector<uint8_t>& out, int32_t v) {
      int n = 1;
      for (; n < 4; ++n) {
        int64_t lo = -(1LL << (8 * n - 1));
        int64_t hi = (1LL << (8 * n - 1)) - 1;
        if (v >= lo && v <= hi) break;
      }
      out.push_back(static_cast<uint8_t>(0x04 | ((n - 1) << 5)));
      for (int i = 0; i < n; ++i)
        out.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xff));
    };
    // 无常量初值的 static 字段：按类型写零值（D-INT-52：D-INT-50 的
    // 0x11 是 double，不是 null；且 ART 的 CheckStaticFieldTypes
    // 不接受 null 作 primitive 字段初值——null 只许用于引用/数组型
    // 字段；primitive 写零值与 JVM 默认初值等价）。
    auto append_encoded_zero = [](std::vector<uint8_t>& out,
                                  const std::string& type) {
      char c = type.empty() ? '\0' : type[0];
      switch (c) {
        case 'Z': out.push_back(0x1f); break;  // VALUE_BOOLEAN false
        case 'B': out.push_back(0x00); out.push_back(0x00); break;
        case 'S': out.push_back(0x02); out.push_back(0x00); break;
        case 'C': out.push_back(0x03); out.push_back(0x00); break;
        case 'I': out.push_back(0x04); out.push_back(0x00); break;
        case 'J': out.push_back(0x06); out.push_back(0x00); break;
        case 'F': out.push_back(0x10); out.push_back(0x00); break;
        case 'D': out.push_back(0x11); out.push_back(0x00); break;
        default: out.push_back(0x1e); break;  // VALUE_NULL（L… / […）
      }
    };
    for (size_t ci = 0; ci < sorted.classes.size(); ++ci) {
      const SortedClassBody& sb = sorted_bodies[ci];
      size_t static_count = 0;
      for (const CarrierField* f : sb.fields)
        if ((f->access_flags & 0x0008) != 0) ++static_count;
      if (static_count == 0) continue;
      std::vector<uint8_t> sv;
      append_uleb128(sv, static_cast<uint32_t>(static_count));
      for (const CarrierField* f : sb.fields) {
        if ((f->access_flags & 0x0008) == 0) continue;
        if (!f->has_constant_value) {
          append_encoded_zero(sv, f->type);
          continue;
        }
        if (!f->type.empty() && f->type[0] == '[') {
          // 数组型静态字段：ART 的 CheckStaticFieldTypes 没有 kArray
          // 分支，静态初值取数组一律拒载（d8 对 [I 字段写 null，数组
          // 在 <clinit> 里构造）。故写 VALUE_NULL 0x1e（AOSP），不写
          // 数组字面量（D-INT-52：D-INT-50 的 0x0f 仍是幻影表之值；
          // 0x1c 虽是合法的数组类型码，但 ART 不接受它作静态初值）。
          sv.push_back(0x1e);  // VALUE_NULL
          continue;
        }
        append_encoded_int(sv, static_cast<int32_t>(f->constant_value));
      }
      static_values_items[ci] = std::move(sv);
      ++static_values_count;
    }
  }
  std::vector<uint32_t> static_values_offs(sorted.classes.size(), 0);

  auto build_class_data = [&](const std::vector<uint32_t>& offs) {
    std::vector<std::vector<uint8_t>> out;
    size_t flat = 0;
    for (size_t ci = 0; ci < sorted.classes.size(); ++ci) {
      const CarrierClass& cls = sorted.classes[ci];
      const SortedClassBody& sb = sorted_bodies[ci];
      // W7 性能修复：旧实现在 emit_methods 内对每方法用指针线性扫
      // 定位其在类内的序号（within，65k²/2 次比较）与类序号（fidx），
      // 单类 65k 方法时即占发射大头。现每类预算一次指针→序号映射
      // 与类基址（flat），均为 O(1) 查找；输出字节不变（同一 offs
      // 下标，只换定位方式）。
      std::unordered_map<const CarrierMethod*, size_t> within_of;
      for (size_t i = 0; i < cls.methods.size(); ++i)
        within_of[&cls.methods[i]] = i;
      const size_t class_base = flat;
      std::vector<uint8_t> cd;
      // static_fields 与 instance_fields 分节（第 3 段 W8：R 类字段
      // 全为 static；旧实现 static 数恒写 0，因既有载体类无静态字段）。
      size_t static_count = 0;
      for (const CarrierField* f : sb.fields)
        if ((f->access_flags & 0x0008) != 0) ++static_count;
      append_uleb128(cd, static_count);
      append_uleb128(cd, cls.fields.size() - static_count);
      append_uleb128(cd, sb.direct.size());
      append_uleb128(cd, sb.virt.size());
      // 字段：static 节在前、instance 节在后，各节内按 field_idx
      // 升序，idx_diff 在节内累进（节首从 0 起）。
      auto emit_fields = [&](bool want_static) {
        uint32_t prev_field = 0;
        for (size_t k = 0; k < sb.fields.size(); ++k) {
          const CarrierField* f = sb.fields[k];
          bool is_static = (f->access_flags & 0x0008) != 0;
          if (is_static != want_static) continue;
          uint32_t idx = sb.field_idx[k];
          append_uleb128(cd, idx - prev_field);
          append_uleb128(cd, f->access_flags);
          prev_field = idx;
        }
      };
      emit_fields(true);
      emit_fields(false);
      auto emit_methods = [&](const std::vector<const CarrierMethod*>& ms,
                              const std::vector<uint32_t>& idxs) {
        uint32_t prev = 0;
        for (size_t k = 0; k < ms.size(); ++k) {
          const CarrierMethod* m = ms[k];
          uint32_t idx = idxs[k];
          append_uleb128(cd, idx - prev);
          append_uleb128(cd, m->access_flags);
          // code_off：native 方法为 0；其余取迭代中的偏移。
          // flat 序号 = 类基址 + 类内序号（见 build_class_data 头注）。
          uint32_t coff = 0;
          if (!m->code.empty()) {
            coff = offs[class_base + within_of[m]];
          }
          append_uleb128(cd, coff);
          prev = idx;
        }
      };
      emit_methods(sb.direct, sb.direct_idx);
      emit_methods(sb.virt, sb.virt_idx);
      out.push_back(cd);
      flat += cls.methods.size();
    }
    (void)flat;
    return out;
  };

  for (int iter = 0; iter < 10; ++iter) {
    class_datas = build_class_data(code_offs);
    // 布局：header + id 表（各表偏移在组装时重算，此处只需推进 off）。
    uint32_t off = kHeaderSize;
    off += static_cast<uint32_t>(tables.strings.size() * 4);
    off += static_cast<uint32_t>(tables.types.size() * 4);
    off += static_cast<uint32_t>(tables.protos.size() * 12);
    off += static_cast<uint32_t>(tables.fields.size() * 8);
    off += static_cast<uint32_t>(tables.methods.size() * 8);
    off += static_cast<uint32_t>(sorted.classes.size() * 32);
    // data：string_data（D-INT-35：变长项必须紧密排列，项间不留
    // 填充——ART 按顺序逐项走 string_data 段，项间 0x00 会被当成
    // 长度 0 的字符串头而报 "String longer than indicated size 0"。
    // 4 字节对齐只做在段边界：下一段（type_list）写前再 align4）。
    for (size_t i = 0; i < string_data_items.size(); ++i) {
      string_data_offs[i] = off;
      off += static_cast<uint32_t>(string_data_items[i].size());
    }
    // data：type_list（D-INT-32：演示 DEX 曾落 1053，%4=1，ART 拒包；
    // D-INT-37 核对：逐项 4 字节对齐须保留——d8 实测 classes.dex 的
    // 9454 项全 %4==0、6 字节项后补 2 字节填充；ART 按偏移访问
    // type_list（不顺序走），106/107 亦要求被引用的 type_list 对齐。
    // 与 string_data/class_data/debug_info 的紧密排列不同，不要改）。
    for (size_t i = 0; i < type_lists.size(); ++i) {
      off = align4(off);
      type_list_offs[i] = off;
      off += 4 + static_cast<uint32_t>(type_lists[i].size() * 2);
    }
    // data：class_data（D-INT-32：演示 DEX 曾落 1113，%4=1；
    // D-INT-37：变长项必须紧密排列——ART 顺序走 class_data 段算段尾，
    // 项间填充会把解析带偏；d8 实测 7625 项间隙全为 0。4 字节对齐
    // 只做在段首）。
    if (!class_datas.empty()) off = align4(off);
    for (size_t i = 0; i < class_datas.size(); ++i) {
      class_data_offs[i] = off;
      off += static_cast<uint32_t>(class_datas[i].size());
    }
    // data：code_item（4 字节对齐；含 try 段时按 code_item_size 计，
    // 第 3 段 W2）。
    std::vector<uint32_t> new_code_offs(method_flat, 0);
    {
      size_t flat = 0;
      for (const CarrierClass& cls : sorted.classes) {
        for (const CarrierMethod& m : cls.methods) {
          if (!m.code.empty()) {
            off = align4(off);
            new_code_offs[flat] = off;
            off += static_cast<uint32_t>(code_item_size(m, tables));
          }
          ++flat;
        }
      }
    }
    // data：debug_info（D-INT-37：变长项必须紧密排列——D-INT-34 的逐项
    // align4 在项间塞 0x00 填充，ART 按顺序逐项解析 debug_info 段算段
    // 尾时被填充带偏，走偏后段尾 1375 超过 map_list 开头 1364 而报
    // "Section overlap or out-of-order map: 55f, 554"；d8 实测 4287 项
    // 间隙全为 0。4 字节对齐只做在段首）。
    {
      bool any_debug_info = false;
      for (const auto& d : debug_infos) {
        if (!d.empty()) any_debug_info = true;
      }
      if (any_debug_info) off = align4(off);
      size_t flat = 0;
      for (const CarrierClass& cls : sorted.classes) {
        for (const CarrierMethod& m : cls.methods) {
          if (!m.code.empty() && !debug_infos[flat].empty()) {
            debug_info_offs[flat] = off;
            off += static_cast<uint32_t>(debug_infos[flat].size());
          } else {
            debug_info_offs[flat] = 0;
          }
          ++flat;
        }
      }
    }
    // data：annotations（第 3 段 W5，E-1）。annotations_directory_item
    // 4 字节对齐（九类对齐段之一，C-9）；annotation_set_item 与
    // annotation_item 紧密排列（无对齐要求）；目录 16 + 8×方法，
    // 集 4 + 4×注解，项 1 + uleb(type_idx) + 1（size=0 的零元注解）。
    // D-INT-86：三段必须各自连续。map_list 只登记每段的首偏移
    // 与项数，libdexfile/ART 按“首偏移 + 项数”连续走段；旧实现
    // 按方法交错排布（集、项、集、项），≥2 个 @JavascriptInterface
    // 方法时第二集不在连续走段的预期位置，dexdump 报
    // "List too large for annotation_set_item"，ART 会拒载
    // （D-INT-48 同款：主机自验按引用走、只认目录→集→项，
    // 认不出交错）。故分三遍：先全部目录，再全部集，最后全部项。
    // 目录尺寸 16 + 8×方法恒为 8 的倍数，故各目录间无对齐空隙；
    // 集尺寸 4 + 4×注解恒为 4 的倍数；项紧密排列。
    {
      auto uleb_len = [](uint32_t v) {
        std::vector<uint8_t> tmp;
        append_uleb128(tmp, v);
        return static_cast<uint32_t>(tmp.size());
      };
      for (AnnClass& ac : ann_classes) {
        off = align4(off);
        ac.dir_off = off;
        class_annotations_offs[ac.class_index] = off;
        off += 16 + 8 * static_cast<uint32_t>(ac.methods.size());
      }
      for (AnnClass& ac : ann_classes) {
        for (AnnMethod& am : ac.methods) {
          am.set_off = off;
          off += 4 + 4 * static_cast<uint32_t>(am.type_idxs.size());
        }
      }
      for (AnnClass& ac : ann_classes) {
        for (AnnMethod& am : ac.methods) {
          for (size_t k = 0; k < am.type_idxs.size(); ++k) {
            am.ann_offs[k] = off;
            off += 1 + uleb_len(am.type_idxs[k]) + 1;
          }
        }
      }
    }
    // data：static_values（第 3 段 W8，encoded_array，变长项紧密排列，
    // 段首 4 字节对齐；与 class_data/debug_info 同款）。
    {
      if (static_values_count > 0) off = align4(off);
      for (size_t i = 0; i < static_values_items.size(); ++i) {
        if (static_values_items[i].empty()) {
          static_values_offs[i] = 0;
          continue;
        }
        static_values_offs[i] = off;
        off += static_cast<uint32_t>(static_values_items[i].size());
      }
    }
    // map_list（4 字节对齐）。
    off = align4(off);
    map_off = off;
    uint32_t map_count = 1;  // header
    if (!tables.strings.empty()) ++map_count;
    if (!tables.types.empty()) ++map_count;
    if (!tables.protos.empty()) ++map_count;
    if (!tables.fields.empty()) ++map_count;
    if (!tables.methods.empty()) ++map_count;
    if (!sorted.classes.empty()) ++map_count;
    if (!type_lists.empty()) ++map_count;
    if (!class_datas.empty()) ++map_count;
    if (method_flat > 0) ++map_count;  // code：至少一个有 code 的方法
    if (!string_data_items.empty()) ++map_count;
    bool any_debug = false;
    for (uint32_t d : debug_info_offs) {
      if (d != 0) any_debug = true;
    }
    if (any_debug) ++map_count;
    // annotations_directory：只有 class_def.annotations_off 非 0 时
    // 才登记（D-INT-36）。第 2 段恒为 0，故恒不登记。
    uint32_t annotations_count = 0;
    for (uint32_t a : class_annotations_offs) {
      if (a != 0) ++annotations_count;
    }
    if (annotations_count > 0) ++map_count;
    // annotation_item / annotation_set_item：有注解才各登记一项
    // （第 3 段 W5，E-1）。
    uint32_t ann_item_count = 0;
    uint32_t ann_set_count = 0;
    for (const AnnClass& ac : ann_classes) {
      ann_set_count += static_cast<uint32_t>(ac.methods.size());
      for (const AnnMethod& am : ac.methods)
        ann_item_count += static_cast<uint32_t>(am.type_idxs.size());
    }
    if (ann_item_count > 0) ++map_count;
    if (ann_set_count > 0) ++map_count;
    // static_values（encoded_array，第 3 段 W8）：有 static 字段的类
    // 才登记一项（size = 有 static_values 的类数）。
    if (static_values_count > 0) ++map_count;
    ++map_count;  // MAP_LIST 自身条目
    off += 4 + map_count * 12;
    file_size = off;
    if (new_code_offs == code_offs) {
      code_item_offsets = new_code_offs;
      break;
    }
    code_offs = new_code_offs;
    code_item_offsets = new_code_offs;
    if (iter == 9) {
      diags.error("TD-D-114", "DEX 自验失败（自验项 0：布局不动点未收敛）",
                  SourceRange{});
      return fail_empty();
    }
  }

  // ---- 组装文件 ----
  std::vector<uint8_t> bytes(file_size, 0);
  // header（checksum/signature 稍后填）。
  std::memcpy(bytes.data(), "dex\n038\0", 8);
  put_u32_at(bytes, 32, file_size);
  put_u32_at(bytes, 36, kHeaderSize);
  put_u32_at(bytes, 40, kEndianTag);
  put_u32_at(bytes, 44, 0);
  put_u32_at(bytes, 48, 0);
  put_u32_at(bytes, 52, map_off);
  put_u32_at(bytes, 56, static_cast<uint32_t>(tables.strings.size()));
  put_u32_at(bytes, 60, static_cast<uint32_t>(tables.strings.empty() ? 0 : kHeaderSize));
  uint32_t off = kHeaderSize;
  uint32_t string_ids_off = off;
  off += static_cast<uint32_t>(tables.strings.size() * 4);
  put_u32_at(bytes, 64, static_cast<uint32_t>(tables.types.size()));
  put_u32_at(bytes, 68, static_cast<uint32_t>(tables.types.empty() ? 0 : off));
  uint32_t type_ids_off = off;
  off += static_cast<uint32_t>(tables.types.size() * 4);
  put_u32_at(bytes, 72, static_cast<uint32_t>(tables.protos.size()));
  put_u32_at(bytes, 76, static_cast<uint32_t>(tables.protos.empty() ? 0 : off));
  uint32_t proto_ids_off = off;
  off += static_cast<uint32_t>(tables.protos.size() * 12);
  put_u32_at(bytes, 80, static_cast<uint32_t>(tables.fields.size()));
  put_u32_at(bytes, 84, static_cast<uint32_t>(tables.fields.empty() ? 0 : off));
  uint32_t field_ids_off = off;
  off += static_cast<uint32_t>(tables.fields.size() * 8);
  put_u32_at(bytes, 88, static_cast<uint32_t>(tables.methods.size()));
  put_u32_at(bytes, 92, static_cast<uint32_t>(tables.methods.empty() ? 0 : off));
  uint32_t method_ids_off = off;
  off += static_cast<uint32_t>(tables.methods.size() * 8);
  put_u32_at(bytes, 96, static_cast<uint32_t>(sorted.classes.size()));
  put_u32_at(bytes, 100, static_cast<uint32_t>(sorted.classes.empty() ? 0 : off));
  uint32_t class_defs_off = off;
  off += static_cast<uint32_t>(sorted.classes.size() * 32);
  put_u32_at(bytes, 104, file_size - off);
  put_u32_at(bytes, 108, off);
  // string_ids。
  for (size_t i = 0; i < tables.strings.size(); ++i) {
    put_u32_at(bytes, string_ids_off + i * 4, string_data_offs[i]);
  }
  // type_ids。
  for (size_t i = 0; i < tables.types.size(); ++i) {
    put_u32_at(bytes, type_ids_off + i * 4,
               static_cast<uint32_t>(tables.string_index(tables.types[i])));
  }
  // proto_ids。
  for (size_t i = 0; i < tables.protos.size(); ++i) {
    const auto& p = tables.protos[i];
    size_t base = proto_ids_off + i * 12;
    put_u32_at(bytes, base, static_cast<uint32_t>(tables.string_index(p.shorty)));
    put_u32_at(bytes, base + 4,
               static_cast<uint32_t>(tables.type_index(p.return_type)));
    put_u32_at(bytes, base + 8,
               proto_type_list[i] < 0
                   ? 0
                   : type_list_offs[static_cast<size_t>(proto_type_list[i])]);
  }
  // field_ids。
  for (size_t i = 0; i < tables.fields.size(); ++i) {
    const auto& f = tables.fields[i];
    size_t base = field_ids_off + i * 8;
    put_u16_at(bytes, base,
               static_cast<uint16_t>(tables.type_index(f.class_desc)));
    put_u16_at(bytes, base + 2, static_cast<uint16_t>(tables.type_index(f.type)));
    put_u32_at(bytes, base + 4,
               static_cast<uint32_t>(tables.string_index(f.name)));
  }
  // method_ids。
  for (size_t i = 0; i < tables.methods.size(); ++i) {
    const auto& m = tables.methods[i];
    size_t base = method_ids_off + i * 8;
    put_u16_at(bytes, base,
               static_cast<uint16_t>(tables.type_index(m.class_desc)));
    put_u16_at(bytes, base + 2, static_cast<uint16_t>(
                                    tables.proto_index_for_descriptor(m.proto)));
    put_u32_at(bytes, base + 4,
               static_cast<uint32_t>(tables.string_index(m.name)));
  }
  // class_defs。
  for (size_t i = 0; i < sorted.classes.size(); ++i) {
    const CarrierClass& cls = sorted.classes[i];
    size_t base = class_defs_off + i * 32;
    put_u32_at(bytes, base, static_cast<uint32_t>(
                               tables.type_index("L" + cls.binary_name + ";")));
    put_u32_at(bytes, base + 4, 0x1);  // ACC_PUBLIC
    put_u32_at(bytes, base + 8, static_cast<uint32_t>(
                                   tables.type_index("L" + cls.super_name + ";")));
    put_u32_at(bytes, base + 12,
               class_interfaces_list[i] < 0
                   ? 0
                   : type_list_offs[static_cast<size_t>(class_interfaces_list[i])]);
    put_u32_at(bytes, base + 16, kNoIndex);  // source_file_idx
    put_u32_at(bytes, base + 20, class_annotations_offs[i]);
    put_u32_at(bytes, base + 24, class_data_offs[i]);
    put_u32_at(bytes, base + 28, static_values_offs[i]);
  }
  // data：string_data。
  for (size_t i = 0; i < string_data_items.size(); ++i) {
    std::memcpy(bytes.data() + string_data_offs[i], string_data_items[i].data(),
                string_data_items[i].size());
  }
  // data：type_list。
  for (size_t i = 0; i < type_lists.size(); ++i) {
    size_t base = type_list_offs[i];
    put_u32_at(bytes, base, static_cast<uint32_t>(type_lists[i].size()));
    for (size_t j = 0; j < type_lists[i].size(); ++j) {
      put_u16_at(bytes, base + 4 + j * 2, type_lists[i][j]);
    }
  }
  // data：class_data。
  for (size_t i = 0; i < class_datas.size(); ++i) {
    std::memcpy(bytes.data() + class_data_offs[i], class_datas[i].data(),
                class_datas[i].size());
  }
  // data：static_values（第 3 段 W8，encoded_array）。
  for (size_t i = 0; i < static_values_items.size(); ++i) {
    if (static_values_items[i].empty()) continue;
    std::memcpy(bytes.data() + static_values_offs[i],
                static_values_items[i].data(),
                static_values_items[i].size());
  }
  // data：code_item。
  {
    size_t flat = 0;
    for (const CarrierClass& cls : sorted.classes) {
      for (const CarrierMethod& m : cls.methods) {
        if (!m.code.empty()) {
          size_t base = code_item_offsets[flat];
          put_u16_at(bytes, base, m.registers_size);
          put_u16_at(bytes, base + 2, m.ins_size);
          put_u16_at(bytes, base + 4, m.outs_size);
          put_u16_at(bytes, base + 6,
                     static_cast<uint16_t>(m.tries.size()));
          put_u32_at(bytes, base + 8, debug_info_offs[flat]);
          put_u32_at(bytes, base + 12, static_cast<uint32_t>(m.code.size()));
          for (size_t j = 0; j < m.code.size(); ++j) {
            put_u16_at(bytes, base + 16 + j * 2, m.code[j]);
          }
          // try 段（第 3 段 W2）：填充（insns 奇数时）+ try_items +
          // encoded_catch_handler_list。handler_off 相对 handlers
          // 列表首字节（D-INT-53）；列表起始偏移由头 + insns +
          // 填充 + 8*tries_size 推出（code_item 头内无 handlers_off
          // 字段）。
          if (!m.tries.empty()) {
            size_t try_base = base + 16 + m.code.size() * 2;
            if (m.code.size() % 2 != 0) try_base += 2;
            size_t list_base = try_base + m.tries.size() * 8;
            std::vector<uint32_t> handler_offs;
            std::vector<uint8_t> handlers =
                encode_catch_handlers(m, tables, handler_offs);
            for (size_t i = 0; i < m.tries.size(); ++i) {
              size_t tb = try_base + i * 8;
              // try_item 布局（规范，D-INT-53）：start_addr 是 uint
              // （4 字节），不是 ushort——旧码写 u16，ART 把
              // start|count<<16 读成 start_addr 0x80002 而拒载；
              // handler_off 相对 handlers 列表首字节（handler_offs[i]
              // 即列表内偏移），不是相对 code_item 首字节。
              put_u32_at(bytes, tb, m.tries[i].start_addr);
              put_u16_at(bytes, tb + 4, m.tries[i].insn_count);
              put_u16_at(bytes, tb + 6,
                         static_cast<uint16_t>(handler_offs[i]));
            }
            std::memcpy(bytes.data() + list_base, handlers.data(),
                        handlers.size());
          }
        }
        ++flat;
      }
    }
  }
  // data：debug_info。
  {
    size_t flat = 0;
    for (const CarrierClass& cls : sorted.classes) {
      for (const CarrierMethod& m : cls.methods) {
        if (!m.code.empty() && debug_info_offs[flat] != 0) {
          std::memcpy(bytes.data() + debug_info_offs[flat],
                      debug_infos[flat].data(), debug_infos[flat].size());
        }
        ++flat;
      }
    }
  }
  // data：annotations（第 3 段 W5，E-1）。目录的 method_idx 按
  // method_ids 表算（与 class_data 的 method_idx_of 同法）；目录内
  // 方法条目按 methods 向量顺序，即 method_idx 升序（排表时同类方法
  // 按向量顺序进表，见 build_ref_tables）。
  {
    std::vector<uint32_t> method_idx_of_flat(method_flat, 0);
    size_t flat = 0;
    for (const CarrierClass& cls : sorted.classes) {
      std::string desc = "L" + cls.binary_name + ";";
      for (const CarrierMethod& m : cls.methods) {
        method_idx_of_flat[flat++] = static_cast<uint32_t>(
            tables.method_index(desc, m.name, m.descriptor));
      }
    }
    for (const AnnClass& ac : ann_classes) {
      size_t base = ac.dir_off;
      put_u32_at(bytes, base, 0);      // class_annotations_off（无类级注解）
      put_u32_at(bytes, base + 4, 0);  // fields_size
      put_u32_at(bytes, base + 8,
                 static_cast<uint32_t>(ac.methods.size()));
      put_u32_at(bytes, base + 12, 0);  // parameters_size
      for (size_t k = 0; k < ac.methods.size(); ++k) {
        const AnnMethod& am = ac.methods[k];
        put_u32_at(bytes, base + 16 + k * 8, method_idx_of_flat[am.flat]);
        put_u32_at(bytes, base + 16 + k * 8 + 4, am.set_off);
      }
      for (const AnnMethod& am : ac.methods) {
        put_u32_at(bytes, am.set_off,
                   static_cast<uint32_t>(am.type_idxs.size()));
        for (size_t k = 0; k < am.type_idxs.size(); ++k)
          put_u32_at(bytes, am.set_off + 4 + k * 4, am.ann_offs[k]);
        for (size_t k = 0; k < am.type_idxs.size(); ++k) {
          size_t ab = am.ann_offs[k];
          bytes[ab] = am.visibilities[k];  // VISIBILITY_RUNTIME = 1
          std::vector<uint8_t> t;
          append_uleb128(t, am.type_idxs[k]);
          std::memcpy(bytes.data() + ab + 1, t.data(), t.size());
          bytes[ab + 1 + t.size()] = 0;  // encoded_annotation size = 0
        }
      }
    }
  }
  // map_list。
  {
    struct MapEntry {
      uint16_t type;
      uint32_t size;
      uint32_t off;
    };
    std::vector<MapEntry> entries;
    entries.push_back({kMapHeader, 1, 0});
    if (!tables.strings.empty()) {
      entries.push_back({kMapStringId,
                         static_cast<uint32_t>(tables.strings.size()),
                         static_cast<uint32_t>(string_ids_off)});
    }
    if (!tables.types.empty()) {
      entries.push_back({kMapTypeId, static_cast<uint32_t>(tables.types.size()),
                         static_cast<uint32_t>(type_ids_off)});
    }
    if (!tables.protos.empty()) {
      entries.push_back({kMapProtoId, static_cast<uint32_t>(tables.protos.size()),
                         static_cast<uint32_t>(proto_ids_off)});
    }
    if (!tables.fields.empty()) {
      entries.push_back({kMapFieldId, static_cast<uint32_t>(tables.fields.size()),
                         static_cast<uint32_t>(field_ids_off)});
    }
    if (!tables.methods.empty()) {
      entries.push_back({kMapMethodId,
                         static_cast<uint32_t>(tables.methods.size()),
                         static_cast<uint32_t>(method_ids_off)});
    }
    if (!sorted.classes.empty()) {
      entries.push_back({kMapClassDef,
                         static_cast<uint32_t>(sorted.classes.size()),
                         static_cast<uint32_t>(class_defs_off)});
    }
    if (!type_lists.empty()) {
      entries.push_back({kMapTypeList, static_cast<uint32_t>(type_lists.size()),
                         type_list_offs[0]});
    }
    if (!class_datas.empty()) {
      entries.push_back({kMapClassData,
                         static_cast<uint32_t>(class_datas.size()),
                         class_data_offs[0]});
    }
    // code：统计有 code 的方法数，偏移取首个 code_item。
    uint32_t code_count = 0;
    uint32_t first_code = 0;
    for (size_t f = 0; f < method_flat; ++f) {
      if (code_item_offsets[f] != 0) {
        if (code_count == 0) first_code = code_item_offsets[f];
        ++code_count;
      }
    }
    if (code_count > 0) {
      entries.push_back({kMapCode, code_count, first_code});
    }
    if (!string_data_items.empty()) {
      entries.push_back({kMapStringData,
                         static_cast<uint32_t>(string_data_items.size()),
                         string_data_offs[0]});
    }
    uint32_t debug_count = 0;
    uint32_t first_debug = 0;
    for (size_t f = 0; f < method_flat; ++f) {
      if (debug_info_offs[f] != 0) {
        if (debug_count == 0) first_debug = debug_info_offs[f];
        ++debug_count;
      }
    }
    if (debug_count > 0) {
      entries.push_back({kMapDebugInfo, debug_count, first_debug});
    }
    // annotation_item / annotation_set_item（第 3 段 W5，E-1）：首
    // 偏移取布局的首项（set 与 item 各自首个）；map 要求 type 升序，
    // 最终统一排序，插入顺序不影响。
    uint32_t ann_item_count = 0;
    uint32_t first_ann_item = 0;
    uint32_t ann_set_count = 0;
    uint32_t first_ann_set = 0;
    for (const AnnClass& ac : ann_classes) {
      for (const AnnMethod& am : ac.methods) {
        if (ann_set_count == 0) first_ann_set = am.set_off;
        ++ann_set_count;
        for (uint32_t ao : am.ann_offs) {
          if (ann_item_count == 0) first_ann_item = ao;
          ++ann_item_count;
        }
      }
    }
    if (ann_item_count > 0) {
      entries.push_back(
          {kMapAnnotationItem, ann_item_count, first_ann_item});
    }
    if (ann_set_count > 0) {
      entries.push_back(
          {kMapAnnotationSetItem, ann_set_count, first_ann_set});
    }
    // annotations_directory：只在有 class_def 写了 annotations_off
    // 时登记（D-INT-36）；第 2 段恒无，恒不登记。
    uint32_t annotations_count = 0;
    uint32_t first_annotations = 0;
    for (uint32_t a : class_annotations_offs) {
      if (a != 0) {
        if (annotations_count == 0) first_annotations = a;
        ++annotations_count;
      }
    }
    if (annotations_count > 0) {
      entries.push_back(
          {kMapAnnotationsDirectory, annotations_count, first_annotations});
    }
    // static_values（encoded_array，第 3 段 W8）：首偏移取首个
    // static_values 项；map 要求 type 升序，最终统一排序。
    if (static_values_count > 0) {
      uint32_t first_sv = 0;
      for (uint32_t o : static_values_offs) {
        if (o != 0) {
          first_sv = o;
          break;
        }
      }
      entries.push_back({kMapEncodedArray, static_values_count, first_sv});
    }
    entries.push_back({kMapList, 1, map_off});
    std::sort(entries.begin(), entries.end(),
              [](const MapEntry& a, const MapEntry& b) { return a.off < b.off; });
    put_u32_at(bytes, map_off, static_cast<uint32_t>(entries.size()));
    for (size_t i = 0; i < entries.size(); ++i) {
      size_t base = map_off + 4 + i * 12;
      put_u16_at(bytes, base, entries[i].type);
      put_u16_at(bytes, base + 2, 0);
      put_u32_at(bytes, base + 4, entries[i].size);
      put_u32_at(bytes, base + 8, entries[i].off);
    }
  }

  // signature 先算（覆盖 bytes[32:]，含 checksum 字段为零的状态无关；
  // 规范：signature 覆盖除 magic/checksum/本字段外其余内容，即 [32:]）。
  std::array<uint8_t, 20> sig = sha1(bytes.data() + 32, bytes.size() - 32);
  std::memcpy(bytes.data() + 12, sig.data(), 20);
  // checksum 后算（覆盖 bytes[12:]，含 signature）。
  put_u32_at(bytes, 8, adler32(bytes.data() + 12, bytes.size() - 12));

  // 写盘前自验。
  SelfCheckFailure fail;
  if (!self_check(bytes, sorted, tables, fail)) {
    diags.error("TD-D-114",
                "DEX 自验失败（自验项 " + std::to_string(fail.item) + "：" +
                    fail.detail + ")",
                SourceRange{});
    return fail_empty();
  }
  if (stats != nullptr) {
    stats->method_ref_count = static_cast<uint32_t>(tables.methods.size());
    stats->field_ref_count = static_cast<uint32_t>(tables.fields.size());
    stats->dex_bytes = static_cast<uint32_t>(bytes.size());
    stats->dex_version = sorted.dex_version;
  }
  return bytes;
}

// 多 dex 发射（第 3 段 W7，设计 §5）。未超限时与单 dex 等价；超限
// 时分包逐 dex 发射；--no-multidex 时仍走单 dex 既有路径（其
// TD-D-102/103 报错不变）。每 dex 发射后仍跑 emit_dex_bytes 的
// 写盘前自验；独立校验（verify_dex_bytes）由调用方逐 dex 跑。
std::vector<std::vector<uint8_t>> emit_dex_files(
    const CarrierSet& carriers, const BindingTable* bindings,
    const MultidexOptions& opts, DexCache* cache, Diagnostics& diags,
    std::vector<DexEmitStats>* stats) {
  auto fail_empty = [] { return std::vector<std::vector<uint8_t>>{}; };
  if (carriers.classes.empty()) {
    diags.error("TD-D-101", "DEX 发射输入非法：CarrierSet 为空",
                SourceRange{});
    return fail_empty();
  }
  Diagnostics probe;
  DexRefTables tables = build_ref_tables(carriers, probe);
  if (probe.has_errors()) {
    for (const Diagnostic& d : probe.items()) diags.report(d);
    return fail_empty();
  }
  // 未超限：单 dex（与第 2 段行为一致；--verbose 行由调用方按单 dex 打）。
  if (tables.methods.size() <= kMultidexLimit &&
      tables.fields.size() <= kMultidexLimit) {
    DexEmitStats one;
    // W10（CLI 收尾补齐）：单 dex 也走类级增量缓存。W7 只在下
    // 面的分包循环里接了缓存，单 dex 路径直接返回，缓存从不落盘，
    // --verbose 的 `dex-cache:` 行对正常工程永远打不出来。指纹取
    // 全表（单 dex 的表即全表）；命中语义与分包循环一致（lookup 内
    // 逐字节核对，不一致按 miss）。
    CarrierSet emit_set = carriers;
    if (cache != nullptr && cache->enabled()) {
      std::string fp = DexCache::tables_fingerprint(tables);
      for (CarrierClass& cls : emit_set.classes) {
        auto cached = cache->lookup(cls, fp, diags);
        if (cached.has_value()) {
          for (size_t i = 0; i < cls.methods.size(); ++i)
            cls.methods[i].code = (*cached)[i];
        } else {
          cache->store(cls, fp);
        }
      }
    }
    std::vector<uint8_t> bytes =
        emit_dex_bytes(emit_set, bindings, diags, &one);
    if (diags.has_errors() || bytes.empty()) return fail_empty();
    if (stats != nullptr) stats->push_back(one);
    return {std::move(bytes)};
  }
  // 超限且逃生口开：不分包，单 dex 既有路径报 TD-D-102/103。
  if (opts.no_multidex) {
    DexEmitStats one;
    std::vector<uint8_t> bytes =
        emit_dex_bytes(carriers, bindings, diags, &one);
    (void)bytes;
    return fail_empty();
  }
  DexPartition part = partition_carriers(carriers, opts, diags);
  if (diags.has_errors() || part.dexes.empty()) return fail_empty();
  std::vector<std::vector<uint8_t>> out;
  for (const CarrierSet& sub : part.dexes) {
    CarrierSet emit_set = sub;  // 缓存命中时把码元写回本份（见下）。
    // D-INT-63：每 dex 的子表（按（类、名、proto）排序的保序子集，
    // 索引与全表不同）。提到循环顶层：指纹与下面的再回填共用。
    Diagnostics sub_probe;
    DexRefTables sub_tables = build_ref_tables(sub, sub_probe);
    if (sub_probe.has_errors()) {
      for (const Diagnostic& d : sub_probe.items()) diags.report(d);
      return fail_empty();
    }
    if (cache != nullptr && cache->enabled()) {
      std::string fp = DexCache::tables_fingerprint(sub_tables);
      for (CarrierClass& cls : emit_set.classes) {
        auto cached = cache->lookup(cls, fp, diags);
        if (cached.has_value()) {
          // 命中：缓存码元与当前码元已在 lookup 内逐字节核对一致，
          // 写回即复用（字节输出与无缓存时一致）。
          for (size_t i = 0; i < cls.methods.size(); ++i)
            cls.methods[i].code = (*cached)[i];
        } else {
          cache->store(cls, fp);
        }
      }
    }
    // D-INT-63：按子表再回填一次。build_carriers 已按全表回填过，
    // 但分包后每 dex 用自己的子表（索引不同），码元里的引用须重
    // 映射；否则子 dex 的 invoke/iget 会指错方法/字段（V12 自验项
    // 49）。须在缓存处理之后（缓存存的是全表索引的码元，写回后再
    // 重映射）、emit_dex_bytes 之前。patch_carrier_refs 可重入
    // （只按 fixup 查表，不读当前码元值）。
    if (!patch_carrier_refs(emit_set, sub_tables, diags))
      return fail_empty();
    DexEmitStats one;
    std::vector<uint8_t> bytes =
        emit_dex_bytes(emit_set, bindings, diags, &one);
    if (diags.has_errors() || bytes.empty()) return fail_empty();
    if (stats != nullptr) stats->push_back(one);
    out.push_back(std::move(bytes));
  }
  return out;
}

}  // namespace tiedirect
