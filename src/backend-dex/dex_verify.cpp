// DEX 独立校验（设计 §2.5）。与 dex_emit.* 零共用代码：本文件自带
// LEB128 / MUTF-8 解码、header 解析与反汇编；opcode 表亦独立拼写
// （对照 Dalvik 字节码规范，D-INT-30）。
#include "backend-dex/dex_verify.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <queue>
#include <set>

#include "common/crypto.h"
#include "binding/resource_pool.h"  // W8：校验项 133 的 R$<白名单类型> 形态

namespace tiedirect {
namespace {

// ---- Dalvik opcode 表（本文件独立拼写，对照 Dalvik 字节码规范） ----
// 返回形态（规范值）：0x0e return-void / 0x0f return /
// 0x10 return-wide / 0x11 return-object。注意 0x0e 不是 return-object
// （第 0 段探针文档曾误写，W0 真机 VerifyError 已证实）。
// 长度以 16 位码元计；未知 opcode 返回 -1（校验失败）。
int verify_opcode_units(uint8_t opcode) {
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

// invoke 种类名（校验报错文案与 ART 一致：
// "invalid arg count (0) in invoke-direct"）。
const char* invoke_kind_name(uint8_t opcode) {
  switch (opcode) {
    case 0x6e: return "invoke-virtual";
    case 0x6f: return "invoke-super";
    case 0x70: return "invoke-direct";
    case 0x71: return "invoke-static";
    case 0x72: return "invoke-interface";
    case 0x74: return "invoke-virtual/range";
    case 0x75: return "invoke-super/range";
    case 0x76: return "invoke-direct/range";
    case 0x77: return "invoke-static/range";
    case 0x78: return "invoke-interface/range";
    default: return "invoke";
  }
}

uint8_t expected_return_for(char ret_first) {
  switch (ret_first) {
    case 'V': return 0x0e;
    case 'J':
    case 'D': return 0x10;
    case 'L':
    case '[': return 0x11;
    default: return 0x0f;
  }
}

// ---- 独立的底层读取器（不引用 common/leb128.h） ----
uint16_t rd16(const std::vector<uint8_t>& b, size_t off) {
  return static_cast<uint16_t>(b[off] | (b[off + 1] << 8));
}
uint32_t rd32(const std::vector<uint8_t>& b, size_t off) {
  return static_cast<uint32_t>(b[off]) | (static_cast<uint32_t>(b[off + 1]) << 8) |
         (static_cast<uint32_t>(b[off + 2]) << 16) |
         (static_cast<uint32_t>(b[off + 3]) << 24);
}
bool read_uleb(const std::vector<uint8_t>& b, size_t& pos, uint64_t& value) {
  value = 0;
  unsigned shift = 0;
  while (pos < b.size()) {
    uint8_t byte = b[pos++];
    if (shift >= 64 && (byte & 0x7F) != 0) return false;
    value |= static_cast<uint64_t>(byte & 0x7F) << shift;
    if ((byte & 0x80) == 0) return true;
    shift += 7;
    if (shift >= 70) return false;
  }
  return false;
}
bool read_sleb(const std::vector<uint8_t>& b, size_t& pos, int64_t& value) {
  value = 0;
  unsigned shift = 0;
  uint8_t byte = 0;
  while (pos < b.size()) {
    byte = b[pos++];
    value |= static_cast<int64_t>(byte & 0x7F) << shift;
    shift += 7;
    if ((byte & 0x80) == 0) {
      if (shift < 64 && (byte & 0x40) != 0) {
        value |= static_cast<int64_t>(~static_cast<uint64_t>(0) << shift);
      }
      return true;
    }
    if (shift >= 70) return false;
  }
  return false;
}

// MUTF-8 解码为 UTF-16 码元序列。裸 NUL、超长编码、孤代理均判非法。
bool mutf8_to_utf16(const uint8_t* data, size_t len,
                    std::vector<uint16_t>& out) {
  out.clear();
  size_t i = 0;
  while (i < len) {
    uint8_t b0 = data[i];
    if (b0 == 0) return false;  // MUTF-8 内不得出现裸 NUL
    if (b0 < 0x80) {
      out.push_back(b0);
      ++i;
    } else if ((b0 & 0xE0) == 0xC0) {
      if (i + 1 >= len) return false;
      uint8_t b1 = data[i + 1];
      if ((b1 & 0xC0) != 0x80) return false;
      uint32_t cp = ((b0 & 0x1F) << 6) | (b1 & 0x3F);
      // C0 80 是 U+0000 在 MUTF-8 中的唯一合法编码；其余 < 0x80 的
      // 两字节编码均为超长编码，非法。
      if (cp != 0 && cp < 0x80) return false;
      out.push_back(static_cast<uint16_t>(cp));
      i += 2;
    } else if ((b0 & 0xF0) == 0xE0) {
      if (i + 2 >= len) return false;
      uint8_t b1 = data[i + 1], b2 = data[i + 2];
      if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80) return false;
      uint32_t cp = ((b0 & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F);
      if (cp < 0x800) return false;  // 超长编码
      out.push_back(static_cast<uint16_t>(cp));
      i += 3;
    } else {
      return false;
    }
  }
  // 代理对须成对出现。
  for (size_t j = 0; j < out.size(); ++j) {
    uint16_t u = out[j];
    if (u >= 0xD800 && u <= 0xDBFF) {
      if (j + 1 >= out.size() || out[j + 1] < 0xDC00 || out[j + 1] > 0xDFFF) {
        return false;
      }
      ++j;
    } else if (u >= 0xDC00 && u <= 0xDFFF) {
      return false;  // 孤低代理
    }
  }
  return true;
}

}  // namespace

bool verify_dex_bytes(const std::vector<uint8_t>& bytes, Diagnostics& diags) {
  const std::vector<uint8_t>& b = bytes;
  auto fail = [&](int item, const std::string& detail) {
    diags.error("TD-D-115",
                "DEX 独立校验失败（校验项 " + std::to_string(item) + "：" +
                    detail + ")",
                SourceRange{});
    return false;
  };

  // -- header --
  if (b.size() < 112) return fail(1, "文件小于 112 字节");
  if (std::memcmp(b.data(), "dex\n038\0", 8) != 0) {
    return fail(2, "magic 不是 dex\\n038\\0");
  }
  if (rd32(b, 8) != adler32(b.data() + 12, b.size() - 12)) {
    return fail(3, "checksum（Adler-32）与内容不一致");
  }
  {
    std::array<uint8_t, 20> sig = sha1(b.data() + 32, b.size() - 32);
    if (std::memcmp(b.data() + 12, sig.data(), 20) != 0) {
      return fail(4, "signature（SHA-1）与内容不一致");
    }
  }
  if (rd32(b, 32) != b.size()) return fail(5, "file_size 与实际大小不一致");
  if (rd32(b, 36) != 112) return fail(6, "header_size 不是 112");
  if (rd32(b, 40) != 0x12345678) return fail(7, "endian_tag 错误");
  if (rd32(b, 44) != 0 || rd32(b, 48) != 0) {
    return fail(8, "link_size/link_off 非零");
  }
  uint32_t map_off = rd32(b, 52);
  if (map_off == 0 || map_off + 4 > b.size()) return fail(9, "map_off 非法");
  if (map_off % 4 != 0) return fail(98, "map_off 未 4 字节对齐");
  uint32_t data_off = rd32(b, 108);
  uint32_t data_size = rd32(b, 104);
  if (data_off == 0 || data_off + data_size != b.size()) {
    return fail(10, "data_off/data_size 与文件尾不一致");
  }
  uint32_t string_ids_size = rd32(b, 56);
  uint32_t string_ids_off = rd32(b, 60);
  uint32_t type_ids_size = rd32(b, 64);
  uint32_t type_ids_off = rd32(b, 68);
  uint32_t proto_ids_size = rd32(b, 72);
  uint32_t proto_ids_off = rd32(b, 76);
  uint32_t field_ids_size = rd32(b, 80);
  uint32_t field_ids_off = rd32(b, 84);
  uint32_t method_ids_size = rd32(b, 88);
  uint32_t method_ids_off = rd32(b, 92);
  uint32_t class_defs_size = rd32(b, 96);
  uint32_t class_defs_off = rd32(b, 100);
  auto table_sane = [&](uint32_t size, uint32_t off, uint32_t item_size) {
    if (size == 0) return off == 0;
    if (off == 0 || off < 112) return false;
    uint64_t end = static_cast<uint64_t>(off) + size * item_size;
    return end <= b.size();
  };
  if (!table_sane(string_ids_size, string_ids_off, 4)) {
    return fail(11, "string_ids 表越界");
  }
  if (!table_sane(type_ids_size, type_ids_off, 4)) {
    return fail(12, "type_ids 表越界");
  }
  if (!table_sane(proto_ids_size, proto_ids_off, 12)) {
    return fail(13, "proto_ids 表越界");
  }
  if (!table_sane(field_ids_size, field_ids_off, 8)) {
    return fail(14, "field_ids 表越界");
  }
  if (!table_sane(method_ids_size, method_ids_off, 8)) {
    return fail(15, "method_ids 表越界");
  }
  if (!table_sane(class_defs_size, class_defs_off, 32)) {
    return fail(16, "class_defs 表越界");
  }
  // D-INT-32→D-INT-34：ART 要求 4 字节对齐的段以 AOSP 约束 G14 为准，
  // 只有 string/type/proto/field/method/class_def 六张 id 表、type_list、
  // code_item、annotations_directory_item 九类；string_data、class_data、
  // debug_info 不在内——W0 最小 DEX 的 class_data 在 290（%4=2）、
  // string_data 单项在 203/283（%4=3），真机照样 PASS。校验器不得比
  // ART 更严，否则会把 ART 接受的合法 DEX 判死刑（D-INT-34 回归）。
  // 此处先断言 header 里的各 id 表偏移（空表偏移为 0 时跳过）。
  auto table_aligned = [&](uint32_t size, uint32_t off) {
    return size == 0 || off % 4 == 0;
  };
  if (!table_aligned(string_ids_size, string_ids_off)) {
    return fail(99, "string_ids 偏移未 4 字节对齐");
  }
  if (!table_aligned(type_ids_size, type_ids_off)) {
    return fail(100, "type_ids 偏移未 4 字节对齐");
  }
  if (!table_aligned(proto_ids_size, proto_ids_off)) {
    return fail(101, "proto_ids 偏移未 4 字节对齐");
  }
  if (!table_aligned(field_ids_size, field_ids_off)) {
    return fail(102, "field_ids 偏移未 4 字节对齐");
  }
  if (!table_aligned(method_ids_size, method_ids_off)) {
    return fail(103, "method_ids 偏移未 4 字节对齐");
  }
  if (!table_aligned(class_defs_size, class_defs_off)) {
    return fail(104, "class_defs 偏移未 4 字节对齐");
  }
  if (string_ids_size > 65536 || type_ids_size > 65536 ||
      proto_ids_size > 65536 || field_ids_size > 65536 ||
      method_ids_size > 65536) {
    return fail(17, "id 表大小超 65536");
  }

  // -- 字符串：解码 + 排序 + 去重 --
  std::vector<std::string> strings(string_ids_size);
  std::vector<std::vector<uint16_t>> string_keys(string_ids_size);
  // D-INT-35：上一项 string_data 的末尾（NUL 之后），供连续性断言用。
  uint32_t prev_string_data_end = 0;
  for (uint32_t i = 0; i < string_ids_size; ++i) {
    uint32_t sdo = rd32(b, string_ids_off + i * 4);
    if (sdo == 0 || sdo >= b.size()) return fail(18, "string_data_off 非法");
    size_t pos = sdo;
    uint64_t utf16_size = 0;
    if (!read_uleb(b, pos, utf16_size)) return fail(19, "utf16_size 解码失败");
    size_t start = pos;
    while (pos < b.size() && b[pos] != 0) ++pos;
    if (pos >= b.size()) return fail(20, "string_data 缺少终止 NUL");
    std::vector<uint16_t> key;
    if (!mutf8_to_utf16(b.data() + start, pos - start, key)) {
      return fail(21, "MUTF-8 解码失败");
    }
    if (key.size() != utf16_size) return fail(22, "utf16_size 与内容不一致");
    // 重建 UTF-8 字符串（仅用于后续描述符比对）。
    std::string s;
    for (size_t j = 0; j < key.size(); ++j) {
      uint32_t cp = key[j];
      if (cp >= 0xD800 && cp <= 0xDBFF && j + 1 < key.size()) {
        cp = 0x10000 + ((cp - 0xD800) << 10) + (key[j + 1] - 0xDC00);
        ++j;
      }
      if (cp < 0x80) {
        s.push_back(static_cast<char>(cp));
      } else if (cp < 0x800) {
        s.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
      } else if (cp < 0x10000) {
        s.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
      } else {
        s.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        s.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
      }
    }
    strings[i] = s;
    string_keys[i] = key;
    // D-INT-35：string_data 各项必须紧密排列——ART 按顺序逐项走
    // string_data 段，项间填充 0x00 会被当成长度 0 的字符串头而报
    // "String longer than indicated size 0"。下一项偏移必须恰为
    // 上一项末尾（NUL 之后）；顺序与 string_ids 一致（本循环即按
    // string_ids 顺序走）。
    if (i > 0 && sdo != prev_string_data_end) {
      return fail(105, "string_data 项不连续（D-INT-35）");
    }
    prev_string_data_end = static_cast<uint32_t>(pos + 1);
    if (i > 0) {
      if (string_keys[i - 1] == key) return fail(23, "string_ids 有重复");
      if (string_keys[i - 1] > key) return fail(24, "string_ids 未按 UTF-16 排序");
    }
  }
  auto type_desc = [&](uint32_t idx) -> std::string {
    if (idx >= type_ids_size) return "";
    uint32_t sidx = rd32(b, type_ids_off + idx * 4);
    if (sidx >= string_ids_size) return "";
    return strings[sidx];
  };
  // -- type_ids：按 string_id 索引排序、无重复 --
  for (uint32_t i = 0; i < type_ids_size; ++i) {
    uint32_t sidx = rd32(b, type_ids_off + i * 4);
    if (sidx >= string_ids_size) return fail(25, "type_ids 描述符索引越界");
    if (i > 0) {
      uint32_t prev = rd32(b, type_ids_off + (i - 1) * 4);
      if (prev == sidx) return fail(26, "type_ids 有重复");
      if (prev > sidx) return fail(27, "type_ids 未按 string_id 排序");
    }
  }
  // -- type_list 读取 --
  auto read_type_list = [&](uint32_t off, std::vector<uint16_t>& out) {
    out.clear();
    if (off == 0) return true;
    if (off + 4 > b.size()) return false;
    uint32_t n = rd32(b, off);
    if (n > 65535 || off + 4 + n * 2 > b.size()) return false;
    for (uint32_t i = 0; i < n; ++i) {
      uint16_t t = rd16(b, off + 4 + i * 2);
      if (t >= type_ids_size) return false;
      out.push_back(t);
    }
    return true;
  };
  // -- proto_ids：shorty 与返回/参数一致 --
  std::vector<std::string> proto_ret(proto_ids_size);
  std::vector<std::vector<uint16_t>> proto_params(proto_ids_size);
  for (uint32_t i = 0; i < proto_ids_size; ++i) {
    size_t base = proto_ids_off + i * 12;
    uint32_t shorty_idx = rd32(b, base);
    uint32_t ret_idx = rd32(b, base + 4);
    uint32_t params_off = rd32(b, base + 8);
    if (shorty_idx >= string_ids_size) return fail(28, "proto shorty 索引越界");
    if (ret_idx >= type_ids_size) return fail(29, "proto 返回类型索引越界");
    std::string shorty = strings[shorty_idx];
    std::string ret = type_desc(ret_idx);
    if (ret.empty()) return fail(30, "proto 返回类型描述符为空");
    std::vector<uint16_t> params;
    if (params_off != 0 && params_off % 4 != 0) {
      return fail(106, "proto 参数 type_list 偏移未 4 字节对齐");
    }
    if (!read_type_list(params_off, params)) {
      return fail(31, "proto 参数 type_list 非法");
    }
    if (params_off == 0 && !params.empty()) return fail(32, "proto 参数表矛盾");
    auto shorty_of = [](const std::string& t) {
      char c0 = t.empty() ? '?' : t[0];
      return (c0 == 'L' || c0 == '[') ? 'L' : c0;
    };
    std::string want_shorty;
    want_shorty.push_back(shorty_of(ret));
    for (uint16_t p : params) want_shorty.push_back(shorty_of(type_desc(p)));
    if (shorty != want_shorty) return fail(33, "proto shorty 与类型不一致");
    proto_ret[i] = ret;
    proto_params[i] = params;
    if (i > 0) {
      uint32_t prev_ret = rd32(b, base - 12 + 4);
      if (prev_ret > ret_idx) return fail(34, "proto_ids 未按返回类型排序");
      if (prev_ret == ret_idx) {
        // 参数表字典序：逐项比较 type_idx。
        uint32_t prev_params_off = rd32(b, base - 12 + 8);
        std::vector<uint16_t> prev_params;
        if (!read_type_list(prev_params_off, prev_params)) {
          return fail(35, "proto 参数表读取失败");
        }
        size_t n = std::min(prev_params.size(), params.size());
        bool all_equal = true;
        for (size_t j = 0; j < n; ++j) {
          if (prev_params[j] != params[j]) {
            all_equal = false;
            if (prev_params[j] > params[j]) {
              return fail(36, "proto_ids 未按参数表字典序排序");
            }
            break;
          }
        }
        if (all_equal && prev_params.size() > params.size()) {
          return fail(37, "proto_ids 参数表排序错误");
        }
      }
    }
  }
  // -- field_ids / method_ids：排序与范围 --
  for (uint32_t i = 0; i < field_ids_size; ++i) {
    size_t base = field_ids_off + i * 8;
    uint16_t cls = rd16(b, base);
    uint16_t type = rd16(b, base + 2);
    uint32_t name = rd32(b, base + 4);
    if (cls >= type_ids_size || type >= type_ids_size || name >= string_ids_size) {
      return fail(38, "field_ids 索引越界");
    }
    if (i > 0) {
      uint16_t pcls = rd16(b, base - 8);
      uint16_t ptype = rd16(b, base - 8 + 2);
      uint32_t pname = rd32(b, base - 8 + 4);
      if (pcls > cls || (pcls == cls && pname > name) ||
          (pcls == cls && pname == name && ptype > type)) {
        return fail(39, "field_ids 未排序");
      }
      if (pcls == cls && pname == name && ptype == type) {
        return fail(40, "field_ids 有重复");
      }
    }
  }
  std::vector<std::string> method_name(method_ids_size);
  std::vector<uint32_t> method_proto(method_ids_size);
  // D-INT-96，校验项 142 用：本 DEX 内定义的方法的 access_flags
  //（按 method_ids 索引；0xFFFFFFFF = 不在本 DEX 定义，如平台方法，
  // 其标志未知、调用点校验放行）。class_data 走查时回填。
  std::vector<uint32_t> method_access(method_ids_size, 0xFFFFFFFF);
  for (uint32_t i = 0; i < method_ids_size; ++i) {
    size_t base = method_ids_off + i * 8;
    uint16_t cls = rd16(b, base);
    uint16_t proto = rd16(b, base + 2);
    uint32_t name = rd32(b, base + 4);
    if (cls >= type_ids_size || proto >= proto_ids_size ||
        name >= string_ids_size) {
      return fail(41, "method_ids 索引越界");
    }
    method_name[i] = strings[name];
    method_proto[i] = proto;
    if (i > 0) {
      uint16_t pcls = rd16(b, base - 8);
      uint16_t pproto = rd16(b, base - 8 + 2);
      uint32_t pname = rd32(b, base - 8 + 4);
      if (pcls > cls || (pcls == cls && pname > name) ||
          (pcls == cls && pname == name && pproto > proto)) {
        return fail(42, "method_ids 未排序");
      }
      if (pcls == cls && pname == name && pproto == proto) {
        return fail(43, "method_ids 有重复");
      }
    }
  }
  // -- class_defs 与 class_data --
  std::set<uint32_t> seen_class_idx;
  struct ClassInfo {
    uint32_t class_idx = 0;
    uint32_t class_data_off = 0;
  };
  std::vector<ClassInfo> classes;
  std::vector<uint32_t> annotations_offs;  // D-INT-36：供 map 交叉核对。
  for (uint32_t i = 0; i < class_defs_size; ++i) {
    size_t base = class_defs_off + i * 32;
    uint32_t class_idx = rd32(b, base);
    uint32_t super_idx = rd32(b, base + 8);
    uint32_t interfaces_off = rd32(b, base + 12);
    uint32_t source_idx = rd32(b, base + 16);
    uint32_t annotations_off = rd32(b, base + 20);
    uint32_t class_data_off = rd32(b, base + 24);
    if (class_idx >= type_ids_size) return fail(44, "class_idx 越界");
    if (!seen_class_idx.insert(class_idx).second) {
      return fail(45, "class_defs 有同名重复类");
    }
    if (super_idx != 0xFFFFFFFF && super_idx >= type_ids_size) {
      return fail(46, "superclass_idx 越界");
    }
    if (source_idx != 0xFFFFFFFF && source_idx >= string_ids_size) {
      return fail(47, "source_file_idx 越界");
    }
    std::vector<uint16_t> ifaces;
    if (interfaces_off != 0 && interfaces_off % 4 != 0) {
      return fail(107, "接口 type_list 偏移未 4 字节对齐");
    }
    if (!read_type_list(interfaces_off, ifaces)) {
      return fail(48, "接口 type_list 非法");
    }
    // 第 3 段 W5，校验项 135：接口无重复、不是类自身、不是父类。
    {
      std::set<uint16_t> seen_ifaces;
      for (uint16_t t : ifaces) {
        if (!seen_ifaces.insert(t).second) {
          return fail(135, "接口 type_list 有重复");
        }
        if (t == class_idx) return fail(135, "接口是类自身");
        if (super_idx != 0xFFFFFFFF && t == super_idx) {
          return fail(135, "接口是父类");
        }
      }
    }
    if (class_data_off == 0 || class_data_off >= b.size()) {
      return fail(49, "class_data_off 非法");
    }
    classes.push_back({class_idx, class_data_off});
    annotations_offs.push_back(annotations_off);
    if (i > 0 && classes[i - 1].class_idx > class_idx) {
      return fail(50, "class_defs 未按 class_idx 排序");
    }
  }
  // code_item 与 debug_info 的收集（供后核对）。
  struct CodeInfo {
    uint32_t off = 0;
    uint16_t registers = 0;
    uint16_t ins = 0;
    uint16_t outs = 0;
    uint32_t debug_off = 0;
    uint32_t insns_size = 0;
    std::string caller_name;
    uint32_t caller_proto = 0;
    std::string caller_ret;
    bool is_static = false;  // D-INT-98，校验项 143：入参类型初始化用
  };
  std::vector<CodeInfo> codes;
  std::vector<uint32_t> debug_offs;
  // 第 3 段 W5，校验项 133 用：class_data 里定义的方法名（native
  // 与非 native 均含；只查定义方法，不查引用——平台方法名从不含
  // '$'，但引用表里的名字不是本文件的定义）。
  std::vector<std::string> defined_method_names;
  for (const ClassInfo& ci : classes) {
    size_t pos = ci.class_data_off;
    uint64_t static_fields = 0, instance_fields = 0, direct = 0, virt = 0;
    if (!read_uleb(b, pos, static_fields) ||
        !read_uleb(b, pos, instance_fields) ||
        !read_uleb(b, pos, direct) || !read_uleb(b, pos, virt)) {
      return fail(51, "class_data 头解码失败");
    }
    auto read_fields = [&](uint64_t count) {
      uint64_t prev = 0;
      for (uint64_t j = 0; j < count; ++j) {
        uint64_t diff = 0, access = 0;
        if (!read_uleb(b, pos, diff) || !read_uleb(b, pos, access)) {
          return false;
        }
        if (j > 0 && diff == 0) return false;  // 列表须严格升序
        prev += diff;
        if (prev >= field_ids_size) return false;
        (void)access;
      }
      return true;
    };
    if (!read_fields(static_fields) || !read_fields(instance_fields)) {
      return fail(52, "class_data 字段列表非法");
    }
    auto read_methods = [&](uint64_t count, bool is_direct) -> int {
      uint64_t prev = 0;
      for (uint64_t j = 0; j < count; ++j) {
        uint64_t diff = 0, access = 0, code_off = 0;
        if (!read_uleb(b, pos, diff) || !read_uleb(b, pos, access) ||
            !read_uleb(b, pos, code_off)) {
          return is_direct ? 53 : 54;
        }
        if (j > 0 && diff == 0) return is_direct ? 53 : 54;  // 列表须严格升序
        prev += diff;
        if (prev >= method_ids_size) return is_direct ? 53 : 54;
        bool is_native = (access & 0x100) != 0;
        if (is_native && code_off != 0) return is_direct ? 53 : 54;  // native 方法无 code
        if (!is_native && code_off == 0) return is_direct ? 53 : 54;  // 非 native 须有 code
        // D-INT-95，校验项 141：direct/virtual 分类须合 DEX 规范——
        // direct 只含构造器、静态方法、私有方法；virtual 不含这三
        // 类。旧实现以 (void)is_direct 忽略分类，错放的私有方法
        // （如 debug 标识 setupDebugSurface）漏网，libdexfile 拒载
        // （dexdump：Direct/virtual method ... not in expected list）。
        bool must_be_direct = method_name[prev] == "<init>" ||
                              (access & 0x8) != 0 ||
                              (access & 0x2) != 0 ||
                              (access & 0x10000) != 0;
        if (must_be_direct != is_direct) return 141;
        method_access[prev] = static_cast<uint32_t>(access);
        defined_method_names.push_back(method_name[prev]);
        if (code_off != 0) {
          if (code_off % 4 != 0 || code_off >= b.size()) return is_direct ? 53 : 54;
          codes.push_back(CodeInfo{});
          CodeInfo& info = codes.back();
          info.off = static_cast<uint32_t>(code_off);
          info.caller_name = method_name[prev];
          info.caller_proto = method_proto[prev];
          info.caller_ret = proto_ret[method_proto[prev]];
          info.is_static = (access & 0x8) != 0;  // D-INT-98，校验项 143
        }
      }
      return 0;
    };
    if (int item = read_methods(direct, true); item != 0) {
      return fail(item, item == 141
                           ? "class_data 方法 direct/virtual 分类非法 (D-INT-95)"
                           : "class_data direct 方法列表非法");
    }
    if (int item = read_methods(virt, false); item != 0) {
      return fail(item, item == 141
                           ? "class_data 方法 direct/virtual 分类非法 (D-INT-95)"
                           : "class_data virtual 方法列表非法");
    }
  }
  // 被调方法原型要求的参数寄存器数（Dalvik 规范）：J/D 各占 2 个，
  // 其余 1 个；非静态方法另加 1 个 this。35c 要求个数 <= 5。
  auto invoke_arg_regs = [&](uint32_t proto_idx, bool is_static) -> int {
    if (proto_idx >= proto_params.size()) return -1;
    int n = is_static ? 0 : 1;
    for (uint16_t p : proto_params[proto_idx]) {
      std::string d = type_desc(p);
      char c0 = d.empty() ? '?' : d[0];
      n += (c0 == 'J' || c0 == 'D') ? 2 : 1;
    }
    return n;
  };
  // D-INT-96，校验项 142：调用点 opcode 须与目标方法的访问标志
  // 一致——invoke-virtual/super（35c 0x6e/0x6f、/range 0x74/0x75）
  // 不得调私有方法，invoke-direct（0x70、/range 0x76）不得调虚方
  // 法（非构造器/静态/私有）。只核本 DEX 内定义的方法（目标不在
  // 本 DEX 时标志未知、放行，如平台方法）。旧包（onCreate 用
  // invoke-virtual 调私有方法 setupDebugSurface）即此形态，ART 在类加
  // 载时报 VerifyError、应用启动即崩；校验项 141 只管 direct/
  // virtual 分表，不管调用点 opcode，故本轮之前漏网。
  auto check_invoke_kind = [&](uint8_t op, uint16_t ref,
                               std::string& detail) -> bool {
    if (ref >= method_access.size()) return true;
    uint32_t tacc = method_access[ref];
    if (tacc == 0xFFFFFFFF) return true;  // 目标不在本 DEX 定义，放行
    bool is_private = (tacc & 0x2) != 0;
    bool is_static = (tacc & 0x8) != 0;
    bool is_ctor =
        method_name[ref] == "<init>" || (tacc & 0x10000) != 0;
    if ((op == 0x6e || op == 0x6f || op == 0x74 || op == 0x75) &&
        is_private) {
      detail = "invoke-virtual/super 目标是私有方法 (D-INT-96)";
      return false;
    }
    if ((op == 0x70 || op == 0x76) && !is_private && !is_static &&
        !is_ctor) {
      detail = "invoke-direct 目标是虚方法 (D-INT-96)";
      return false;
    }
    return true;
  };
  // -- code_item：结构与指令 --
  for (const CodeInfo& info : codes) {
    size_t base = info.off;
    if (base + 16 > b.size()) return fail(55, "code_item 头截断");
    uint16_t registers = rd16(b, base);
    uint16_t ins = rd16(b, base + 2);
    uint16_t outs = rd16(b, base + 4);
    uint16_t tries = rd16(b, base + 6);
    uint32_t debug_off = rd32(b, base + 8);
    uint32_t insns_size = rd32(b, base + 12);
    if (ins > registers) return fail(57, "ins_size 超出 registers_size");
    if (debug_off != 0) {
      if (debug_off >= b.size()) return fail(58, "debug_info_off 越界");
      debug_offs.push_back(debug_off);
    }
    if (base + 16 + insns_size * 2 > b.size()) {
      return fail(59, "code_item 指令区截断");
    }
    // D-INT-61: outs 在下面 invoke 检查里用（实参个数不得超过
    // outs_size）；此前此处写 (void)outs，白白丢掉，code-a-demo
    // $code$1 的 outs=1/实参 2 即漏网。
    // try 段（第 3 段 W2，断言 122–126）：解析 try_items 与 handler
    // 列表。try_item 布局（规范，D-INT-53）：start_addr 是 uint（4
    // 字节）、insn_count 与 handler_off 是 ushort；handler_off 相对
    // encoded_catch_handler_list 首字节（不是 code_item 首字节）；
    // 列表位于 try_items 之后；catch-all 由负的 handler 个数编码
    // （规范），不是 NO_INDEX。
    struct TryRange {
      uint32_t start = 0;
      uint16_t count = 0;
    };
    std::vector<TryRange> try_ranges;
    std::set<uint32_t> handler_entries;  // 处理块入口（码元地址）
    if (tries != 0) {
      // code_item 在本文件内的上界：下一个 code_item 或 map_list。
      uint32_t code_end = map_off;
      for (const CodeInfo& c : codes) {
        if (c.off > base && c.off < code_end) code_end = c.off;
      }
      size_t try_base = 16 + static_cast<size_t>(insns_size) * 2 +
                        (insns_size % 2 != 0 ? 2 : 0);
      uint32_t list_base =
          static_cast<uint32_t>(try_base + tries * 8);
      if (base + list_base >= code_end)
        return fail(122, "try_items/handler 列表超出 code_item");
      size_t lpos = base + list_base;
      uint64_t handler_count = 0;
      if (!read_uleb(b, lpos, handler_count))
        return fail(126, "catch handler 列表解码失败");
      if (handler_count == 0 || handler_count > tries)
        return fail(126, "catch handler 列表项数非法");
      // 先走一遍 handler 列表，算出各处理项相对列表首字节的偏移
      // （ART CheckAndGetHandlerOffsets 的做法；D-INT-53：try 的
      // handler_off 须等于其中一项，旧码按 code_item 相对偏移核对
      // 是错的）。此处只走结构（不核对类型/地址范围，仍由下面逐项
      // 核对）。
      std::set<uint32_t> handler_offs;
      {
        size_t hpos = lpos;
        for (uint64_t hi = 0; hi < handler_count; ++hi) {
          if (hpos >= b.size())
            return fail(126, "catch handler 列表截断");
          handler_offs.insert(
              static_cast<uint32_t>(hpos - (base + list_base)));
          int64_t hsize = 0;
          if (!read_sleb(b, hpos, hsize))
            return fail(126, "catch handler 列表解码失败");
          int64_t typed = hsize < 0 ? -hsize : hsize;
          for (int64_t k = 0; k < typed; ++k) {
            uint64_t t = 0, a = 0;
            if (!read_uleb(b, hpos, t) || !read_uleb(b, hpos, a))
              return fail(126, "catch handler 列表解码失败");
          }
          if (hsize <= 0) {
            uint64_t a = 0;
            if (!read_uleb(b, hpos, a))
              return fail(126, "catch handler 列表解码失败");
          }
          if (hpos > code_end)
            return fail(126, "catch handler 超出 code_item");
        }
      }
      for (uint16_t ti = 0; ti < tries; ++ti) {
        size_t tb = base + try_base + ti * 8;
        if (tb + 8 > b.size()) return fail(122, "try_item 截断");
        uint32_t tstart = rd32(b, tb);
        uint16_t tcount = rd16(b, tb + 4);
        uint16_t hoff = rd16(b, tb + 6);
        if (ti > 0 && tstart < try_ranges.back().start)
          return fail(122, "try_items 未按 start_addr 排序");
        if (tcount == 0 ||
            static_cast<uint32_t>(tstart) + tcount > insns_size)
          return fail(123, "try 范围为空或超出 insns");
        for (const TryRange& o : try_ranges) {
          bool overlap = tstart < o.start + o.count &&
                         o.start < tstart + tcount;
          if (!overlap) continue;
          bool contains = tstart <= o.start &&
                          o.start + o.count <= tstart + tcount;
          bool contained = o.start <= tstart &&
                           tstart + tcount <= o.start + o.count;
          if (!contains && !contained)
            return fail(124, "try 范围部分重叠（只许包含、不许交叉）");
        }
        try_ranges.push_back({tstart, tcount});
        if (handler_offs.count(hoff) == 0)
          return fail(125, "handler_off 未指向 catch handler 列表项");
        size_t hpos = base + list_base + hoff;
        int64_t hsize = 0;
        if (!read_sleb(b, hpos, hsize))
          return fail(126, "catch handler 解码失败");
        int64_t typed = hsize < 0 ? -hsize : hsize;
        // Spec: size is non-positive iff a catch-all follows (0 means
        // a pure catch-all: 0 typed handlers + catch-all — a finally
        // block's encoding; -0 == 0, so `< 0` would miss it).
        for (int64_t k = 0; k < typed; ++k) {
          uint64_t type_idx = 0, addr = 0;
          if (!read_uleb(b, hpos, type_idx) ||
              !read_uleb(b, hpos, addr))
            return fail(126, "catch handler 解码失败");
          if (type_idx >= type_ids_size)
            return fail(126, "catch 类型索引越界");
          if (addr >= insns_size)
            return fail(126, "处理块入口超出 insns");
          handler_entries.insert(static_cast<uint32_t>(addr));
        }
        if (hsize <= 0) {  // catch-all 地址在末尾（size 为 0 即纯 catch-all）
          uint64_t addr = 0;
          if (!read_uleb(b, hpos, addr))
            return fail(126, "catch-all 解码失败");
          if (addr >= insns_size)
            return fail(126, "处理块入口超出 insns");
          handler_entries.insert(static_cast<uint32_t>(addr));
        }
        if (hpos > code_end)
          return fail(126, "catch handler 超出 code_item");
      }
    }
    // 逐指令走：长度、move-result 紧跟 invoke、末尾 return 与 proto 一致。
    // D-INT-98，校验项 143：寄存器宽窄类型跟踪。宽值（J/D）占一对
    // 寄存器（低半部 + 高半部）；窄值（int/float/引用）占一个。要
    // 求窄值的操作数（iput、invoke 实参、return、if-*、cmp 的窄侧
    // 等）不得是 wide 值的低半部/高半部，反之宽值操作数不得是窄值。
    // 旧包 setupDebugSurface 的前身 addDebugBadge 的字段初始化段：
    // const-wide/16 v2, 0 置
    // v2-v3 为长整对后，多个 int 字段 iput 直接复用 v2，ART 认 v2
    // 为 Low-half Constant 而拒载整个类（真机 VerifyError [0x388]）。
    // 线性扫描（定义支配使用；发射器从不跨宽窄复用寄存器）；未写
    // 过的寄存器为 Unknown，只对已知类型判宽窄错配，不造假阳性。
    // D-INT-101，校验项 144：对象寄存器须已定义。ART 拒“实例字段/
    // 方法访问的对象是非引用类型 Undefined”——即对象寄存器从未写
    // 入、又非入参寄存器。C13 的 TTS 转发方法把 this 写死在 v2，
    // 而 registers 涨到 7 后 this 实际在 v5，v2 未定义，ART 在首条
    // iget-wide 即拒载整类（真机 VerifyError [0x0]）。本项只查对象
    // 操作数（iget/iput、invoke 的 this、aget/aput 的数组、check-cast、
    // instance-of、array-length；throw 除外——try/catch 夹具用
    // `throw v0` 作结构占位），值操作数仍只判宽窄（143），
    // 不扩到全部读操作——发射器只在这些位置用对象寄存器，定义跟踪
    // 完整（const/move/iget/sget/new-*/move-result* 均已建模），
    // 不造假阳性；分支合并处线性扫描取“此前任一写过即已定义”，只
    // 会漏报、不会误报。
    enum RegW { RW_U, RW_N, RW_L, RW_H };
    std::vector<RegW> reg_w(registers, RW_U);
    {
      // 入参寄存器类型初始化（proto）：非静态方法首个入参是 this
      // （引用，窄）；J/D 各占 2 格，余者 1 格。
      uint32_t r = (registers >= ins)
                       ? static_cast<uint32_t>(registers - ins)
                       : 0;
      if (!info.is_static) {
        if (r < registers) reg_w[r] = RW_N;
        ++r;
      }
      if (info.caller_proto < proto_params.size()) {
        for (uint16_t p : proto_params[info.caller_proto]) {
          std::string d = type_desc(p);
          char c0 = d.empty() ? '?' : d[0];
          if (c0 == 'J' || c0 == 'D') {
            if (r < registers) reg_w[r] = RW_L;
            if (r + 1 < registers) reg_w[r + 1] = RW_H;
            r += 2;
          } else {
            if (r < registers) reg_w[r] = RW_N;
            r += 1;
          }
        }
      }
    }
    char prev_invoke_ret = '?';  // 上一条 invoke 的返回类型首字符
    // 注意：prev_invoke 须在 reg_width_step 定义之前声明（lambda
    // 体内用到的局部变量须先声明）。
    bool prev_invoke = false;
    int rw_fail_item = 143;  // D-INT-101，校验项 144：need_defined
    // 失败时改 144（对象寄存器未定义），调用方据此选 143/144 上报；
    // reg_width_step 每次调用开始时复位为 143。
    auto rw_get = [&](uint16_t r) -> RegW {
      return r < reg_w.size() ? reg_w[r] : RW_U;
    };
    auto rw_invalidate = [&](uint16_t r, uint16_t w) {
      // 定义 [r, r+w) 之前：与之重叠的旧 wide 对失效（孤儿半部置
      // Unknown，不判错——只防假阳性）。
      if (r > 0 && rw_get(static_cast<uint16_t>(r - 1)) == RW_L)
        reg_w[r - 1] = RW_U;
      if (static_cast<size_t>(r) + w < reg_w.size() &&
          rw_get(static_cast<uint16_t>(r + w)) == RW_H)
        reg_w[r + w] = RW_U;
    };
    auto rw_def_n = [&](uint16_t r) {
      if (static_cast<size_t>(r) >= reg_w.size()) return;
      rw_invalidate(r, 1);
      reg_w[r] = RW_N;
    };
    auto rw_def_w = [&](uint16_t r) {
      if (static_cast<size_t>(r) >= reg_w.size()) return;
      rw_invalidate(r, 2);
      reg_w[r] = RW_L;
      if (static_cast<size_t>(r) + 1 < reg_w.size()) reg_w[r + 1] = RW_H;
    };
    auto rw_def_u = [&](uint16_t r) {
      if (static_cast<size_t>(r) >= reg_w.size()) return;
      rw_invalidate(r, 1);
      reg_w[r] = RW_U;
    };
    auto rw_need_n = [&](uint16_t r, const char* what) -> std::string {
      RegW t = rw_get(r);
      if (t == RW_L)
        return std::string(what) +
               "：窄值操作数用了 wide 值的低半部 (D-INT-98)";
      if (t == RW_H)
        return std::string(what) +
               "：窄值操作数用了 wide 值的高半部 (D-INT-98)";
      return "";
    };
    auto rw_need_w = [&](uint16_t r, const char* what) -> std::string {
      RegW t = rw_get(r);
      if (t == RW_N)
        return std::string(what) + "：宽值操作数用了窄值 (D-INT-98)";
      if (t == RW_H)
        return std::string(what) +
               "：宽值操作数用了 wide 值的高半部 (D-INT-98)";
      return "";
    };
    // D-INT-101，校验项 144：对象寄存器须已定义（RW_U = 从未写入、
    // 非入参）。只用于对象操作数；值操作数仍只判宽窄（143）。
    auto rw_need_defined = [&](uint16_t r, const char* what) -> std::string {
      if (rw_get(r) == RW_U) {
        rw_fail_item = 144;
        return std::string(what) + "：对象寄存器 v" + std::to_string(r) +
               " 未定义（从未写入、非入参），疑似 this/入参寄存器放错 "
               "(D-INT-101)";
      }
      return "";
    };
    auto rw_check_invoke_args = [&](const uint16_t* arg_regs, int arg_count,
                                    uint32_t proto_idx, bool is_static,
                                    std::string& detail) -> bool {
      int idx = 0;
      if (!is_static) {
        if (idx >= arg_count) return true;
        // D-INT-101，校验项 144：invoke 的 this（对象）须已定义。
        detail = rw_need_defined(arg_regs[idx], "invoke this");
        if (!detail.empty()) return false;
        detail = rw_need_n(arg_regs[idx], "invoke this");
        if (!detail.empty()) return false;
        ++idx;
      }
      if (proto_idx >= proto_params.size()) return true;
      for (uint16_t p : proto_params[proto_idx]) {
        if (idx >= arg_count) break;
        std::string pd = type_desc(p);
        char c0 = pd.empty() ? '?' : pd[0];
        if (c0 == 'J' || c0 == 'D') {
          detail = rw_need_w(arg_regs[idx], "invoke 实参");
          if (!detail.empty()) return false;
          idx += 2;
        } else {
          detail = rw_need_n(arg_regs[idx], "invoke 实参");
          if (!detail.empty()) return false;
          idx += 1;
        }
      }
      return true;
    };
    // 单步：检查本指令的操作数宽窄、更新定义。返回 false 时 detail
    // 为失败原因（校验项 143）；返回 true 时 detail 为空。
    auto reg_width_step = [&](uint8_t op, uint16_t unit, size_t pc,
                              int units, std::string& detail) -> bool {
      rw_fail_item = 143;  // D-INT-101：need_defined 失败时改 144
      uint16_t a8 = static_cast<uint16_t>((unit >> 8) & 0xFF);
      uint16_t a4 = static_cast<uint16_t>((unit >> 8) & 0xF);
      uint16_t b4 = static_cast<uint16_t>((unit >> 12) & 0xF);
      uint16_t u1 = units >= 2 ? rd16(b, base + 16 + (pc + 1) * 2) : 0;
      uint16_t u2 = units >= 3 ? rd16(b, base + 16 + (pc + 2) * 2) : 0;
      // 23x 格式（cmp/aget/aput/binop）：unit0 = op | A<<8（A 占
      // 8 位），unit1 = B | C<<8（B、C 各 8 位）。注意不是“A 4 位、
      // B 4 位、C 16 位”——那是 22c/22t 的布局；此处误写会把
      // add-int v5, v5, v6 读成 v5, v0, v1541（D-INT-98 自查）。
      uint16_t b8 = static_cast<uint16_t>(u1 & 0xFF);
      uint16_t c8 = static_cast<uint16_t>((u1 >> 8) & 0xFF);
      auto need_n = [&](uint16_t r, const char* what) -> bool {
        detail = rw_need_n(r, what);
        return detail.empty();
      };
      auto need_w = [&](uint16_t r, const char* what) -> bool {
        detail = rw_need_w(r, what);
        return detail.empty();
      };
      // D-INT-101，校验项 144：对象操作数须已定义。
      auto need_defined = [&](uint16_t r, const char* what) -> bool {
        detail = rw_need_defined(r, what);
        return detail.empty();
      };
      switch (op) {
        case 0x00: case 0x0e: case 0x28: case 0x29: case 0x2a:
          return true;  // nop / return-void / goto：无寄存器操作数
        case 0x01:  // move
          if (!need_n(b4, "move")) return false;
          if (rw_get(b4) == RW_N) rw_def_n(a4); else rw_def_u(a4);
          return true;
        case 0x02:  // move/from16
          if (!need_n(u1, "move/from16")) return false;
          if (rw_get(u1) == RW_N) rw_def_n(a8); else rw_def_u(a8);
          return true;
        case 0x04:  // move-wide
          if (!need_w(b4, "move-wide")) return false;
          rw_def_w(a4);
          return true;
        case 0x05:  // move-wide/from16
          if (!need_w(u1, "move-wide/from16")) return false;
          rw_def_w(a8);
          return true;
        case 0x07:  // move-object
          if (!need_n(b4, "move-object")) return false;
          if (rw_get(b4) == RW_N) rw_def_n(a4); else rw_def_u(a4);
          return true;
        case 0x08:  // move-object/from16
          if (!need_n(u1, "move-object/from16")) return false;
          if (rw_get(u1) == RW_N) rw_def_n(a8); else rw_def_u(a8);
          return true;
        case 0x0a:  // move-result
          if (prev_invoke &&
              (prev_invoke_ret == 'J' || prev_invoke_ret == 'D')) {
            detail = "move-result 接了宽返回值，须用 move-result-wide "
                     "(D-INT-98)";
            return false;
          }
          rw_def_n(a8);
          return true;
        case 0x0b:  // move-result-wide
          if (prev_invoke && prev_invoke_ret != '?' &&
              prev_invoke_ret != 'J' && prev_invoke_ret != 'D') {
            detail = "move-result-wide 接了窄返回值，须用 move-result "
                     "(D-INT-98)";
            return false;
          }
          rw_def_w(a8);
          return true;
        case 0x0c:  // move-result-object
          if (prev_invoke &&
              (prev_invoke_ret == 'J' || prev_invoke_ret == 'D')) {
            detail = "move-result-object 接了宽返回值 (D-INT-98)";
            return false;
          }
          rw_def_n(a8);
          return true;
        case 0x0d:  // move-exception
          rw_def_n(a8);
          return true;
        case 0x0f:  // return
          return need_n(a8, "return");
        case 0x10:  // return-wide
          return need_w(a8, "return-wide");
        case 0x11:  // return-object
          return need_n(a8, "return-object");
        case 0x12: case 0x13: case 0x14: case 0x15:  // const*
          rw_def_n(a8);
          return true;
        case 0x16: case 0x17: case 0x18: case 0x19:  // const-wide*
          rw_def_w(a8);
          return true;
        case 0x1a: case 0x1b: case 0x1c:  // const-string/jumbo/class
          rw_def_n(a8);
          return true;
        case 0x1f:  // check-cast
          if (!need_defined(a8, "check-cast")) return false;
          if (!need_n(a8, "check-cast")) return false;
          rw_def_n(a8);
          return true;
        case 0x20:  // instance-of
          if (!need_defined(b4, "instance-of")) return false;
          if (!need_n(b4, "instance-of")) return false;
          rw_def_n(a4);
          return true;
        case 0x21:  // array-length
          if (!need_defined(b4, "array-length")) return false;
          if (!need_n(b4, "array-length")) return false;
          rw_def_n(a4);
          return true;
        case 0x22:  // new-instance
          rw_def_n(a8);
          return true;
        case 0x23:  // new-array
          if (!need_n(b4, "new-array")) return false;
          rw_def_n(a4);
          return true;
        case 0x27:  // throw：不查已定义——try/catch 夹具用 `throw v0`
          // 作结构占位（v0 未定义），throw 的已定义性与本项针对的
          // 字段/方法访问 bug 类无关（D-INT-101）。
          return need_n(a8, "throw");
        case 0x2d: case 0x2e:  // cmpl/cmpg-float
          if (!need_n(b8, "cmp-float")) return false;
          if (!need_n(c8, "cmp-float")) return false;
          rw_def_n(a8);
          return true;
        case 0x2f: case 0x30:  // cmpl/cmpg-double
          if (!need_w(b8, "cmp-double")) return false;
          if (!need_w(c8, "cmp-double")) return false;
          rw_def_n(a8);
          return true;
        case 0x31:  // cmp-long
          if (!need_w(b8, "cmp-long")) return false;
          if (!need_w(c8, "cmp-long")) return false;
          rw_def_n(a8);
          return true;
        case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
          if (!need_n(a4, "if-*")) return false;
          return need_n(b4, "if-*");
        case 0x38: case 0x39: case 0x3a: case 0x3b: case 0x3c: case 0x3d:
          return need_n(a8, "if*-z");
        case 0x44:  // aget
          if (!need_defined(b8, "aget")) return false;
          if (!need_n(b8, "aget")) return false;
          if (!need_n(c8, "aget")) return false;
          rw_def_n(a8);
          return true;
        case 0x45:  // aget-wide
          if (!need_defined(b8, "aget-wide")) return false;
          if (!need_n(b8, "aget-wide")) return false;
          if (!need_n(c8, "aget-wide")) return false;
          rw_def_w(a8);
          return true;
        case 0x46:  // aget-object
          if (!need_defined(b8, "aget-object")) return false;
          if (!need_n(b8, "aget-object")) return false;
          if (!need_n(c8, "aget-object")) return false;
          rw_def_n(a8);
          return true;
        case 0x47: case 0x48: case 0x49: case 0x4a:  // aget-*
          if (!need_defined(b8, "aget")) return false;
          if (!need_n(b8, "aget")) return false;
          if (!need_n(c8, "aget")) return false;
          rw_def_n(a8);
          return true;
        case 0x4b:  // aput
          if (!need_n(a8, "aput")) return false;
          if (!need_defined(b8, "aput")) return false;
          if (!need_n(b8, "aput")) return false;
          return need_n(c8, "aput");
        case 0x4c:  // aput-wide
          if (!need_w(a8, "aput-wide")) return false;
          if (!need_defined(b8, "aput-wide")) return false;
          if (!need_n(b8, "aput-wide")) return false;
          return need_n(c8, "aput-wide");
        case 0x4d: case 0x4e: case 0x4f: case 0x50: case 0x51:  // aput-object/*
          if (!need_n(a8, "aput")) return false;
          if (!need_defined(b8, "aput")) return false;
          if (!need_n(b8, "aput")) return false;
          return need_n(c8, "aput");
        case 0x52:  // iget
          if (!need_defined(b4, "iget")) return false;
          if (!need_n(b4, "iget")) return false;
          rw_def_n(a4);
          return true;
        case 0x53:  // iget-wide
          if (!need_defined(b4, "iget-wide")) return false;
          if (!need_n(b4, "iget-wide")) return false;
          rw_def_w(a4);
          return true;
        case 0x54:  // iget-object
          if (!need_defined(b4, "iget-object")) return false;
          if (!need_n(b4, "iget-object")) return false;
          rw_def_n(a4);
          return true;
        case 0x55: case 0x56: case 0x57: case 0x58:  // iget-*
          if (!need_defined(b4, "iget")) return false;
          if (!need_n(b4, "iget")) return false;
          rw_def_n(a4);
          return true;
        case 0x59:  // iput
          if (!need_n(a4, "iput")) return false;
          if (!need_defined(b4, "iput")) return false;
          return need_n(b4, "iput");
        case 0x5a:  // iput-wide
          if (!need_w(a4, "iput-wide")) return false;
          if (!need_defined(b4, "iput-wide")) return false;
          return need_n(b4, "iput-wide");
        case 0x5b:  // iput-object
          if (!need_n(a4, "iput-object")) return false;
          if (!need_defined(b4, "iput-object")) return false;
          return need_n(b4, "iput-object");
        case 0x5c: case 0x5d: case 0x5e: case 0x5f:  // iput-*
          if (!need_n(a4, "iput")) return false;
          if (!need_defined(b4, "iput")) return false;
          return need_n(b4, "iput");
        case 0x60:  // sget
          rw_def_n(a8);
          return true;
        case 0x61:  // sget-wide
          rw_def_w(a8);
          return true;
        case 0x62:  // sget-object
          rw_def_n(a8);
          return true;
        case 0x63: case 0x64: case 0x65: case 0x66:  // sget-*
          rw_def_n(a8);
          return true;
        case 0x67:  // sput
          return need_n(a8, "sput");
        case 0x68:  // sput-wide
          return need_w(a8, "sput-wide");
        case 0x69:  // sput-object
          return need_n(a8, "sput-object");
        case 0x6a: case 0x6b: case 0x6c: case 0x6d:  // sput-*
          return need_n(a8, "sput");
        case 0x6e: case 0x6f: case 0x70: case 0x71: case 0x72: {  // invoke 35c
          if (u1 >= method_ids_size) return true;  // 引用越界另有 65 判
          int arg_count = (unit >> 12) & 0xF;
          uint16_t regs35[5] = {
              static_cast<uint16_t>(u2 & 0xF),
              static_cast<uint16_t>((u2 >> 4) & 0xF),
              static_cast<uint16_t>((u2 >> 8) & 0xF),
              static_cast<uint16_t>((u2 >> 12) & 0xF),
              static_cast<uint16_t>((unit >> 8) & 0xF)};
          if (!rw_check_invoke_args(regs35, arg_count, method_proto[u1],
                                    op == 0x71, detail))
            return false;
          std::string ret = proto_ret[method_proto[u1]];
          prev_invoke_ret = ret.empty() ? '?' : ret[0];
          return true;
        }
        case 0x74: case 0x75: case 0x76: case 0x77: case 0x78: {  // invoke /range
          if (u1 >= method_ids_size) return true;  // 引用越界另有 65 判
          int arg_count = (unit >> 8) & 0xFF;
          std::vector<uint16_t> arg_regs;
          for (int i = 0; i < arg_count; ++i)
            arg_regs.push_back(static_cast<uint16_t>(u2 + i));
          if (!rw_check_invoke_args(arg_regs.data(), arg_count,
                                    method_proto[u1], op == 0x77, detail))
            return false;
          std::string ret = proto_ret[method_proto[u1]];
          prev_invoke_ret = ret.empty() ? '?' : ret[0];
          return true;
        }
        case 0x7b: case 0x7c:  // neg-int/not-int
          if (!need_n(b4, "neg/not-int")) return false;
          rw_def_n(a4);
          return true;
        case 0x7d: case 0x7e:  // neg-long/not-long
          if (!need_w(b4, "neg/not-long")) return false;
          rw_def_w(a4);
          return true;
        case 0x7f:  // neg-float
          if (!need_n(b4, "neg-float")) return false;
          rw_def_n(a4);
          return true;
        case 0x80:  // neg-double
          if (!need_w(b4, "neg-double")) return false;
          rw_def_w(a4);
          return true;
        case 0x81:  // int-to-long
          if (!need_n(b4, "int-to-long")) return false;
          rw_def_w(a4);
          return true;
        case 0x82:  // int-to-float
          if (!need_n(b4, "int-to-float")) return false;
          rw_def_n(a4);
          return true;
        case 0x83:  // int-to-double
          if (!need_n(b4, "int-to-double")) return false;
          rw_def_w(a4);
          return true;
        case 0x84:  // long-to-int
          if (!need_w(b4, "long-to-int")) return false;
          rw_def_n(a4);
          return true;
        case 0x85:  // long-to-float
          if (!need_w(b4, "long-to-float")) return false;
          rw_def_n(a4);
          return true;
        case 0x86:  // long-to-double
          if (!need_w(b4, "long-to-double")) return false;
          rw_def_w(a4);
          return true;
        case 0x87:  // float-to-int
          if (!need_n(b4, "float-to-int")) return false;
          rw_def_n(a4);
          return true;
        case 0x88:  // float-to-long
          if (!need_n(b4, "float-to-long")) return false;
          rw_def_w(a4);
          return true;
        case 0x89:  // float-to-double
          if (!need_n(b4, "float-to-double")) return false;
          rw_def_w(a4);
          return true;
        case 0x8a:  // double-to-int
          if (!need_w(b4, "double-to-int")) return false;
          rw_def_n(a4);
          return true;
        case 0x8b:  // double-to-long
          if (!need_w(b4, "double-to-long")) return false;
          rw_def_w(a4);
          return true;
        case 0x8c:  // double-to-float
          if (!need_w(b4, "double-to-float")) return false;
          rw_def_n(a4);
          return true;
        case 0x8d: case 0x8e: case 0x8f:  // int-to-byte/char/short
          if (!need_n(b4, "int-to-*")) return false;
          rw_def_n(a4);
          return true;
        case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95:
        case 0x96: case 0x97: case 0x98: case 0x99: case 0x9a:  // *-int
          if (!need_n(b8, "binop-int")) return false;
          if (!need_n(c8, "binop-int")) return false;
          rw_def_n(a8);
          return true;
        case 0x9b: case 0x9c: case 0x9d: case 0x9e: case 0x9f: case 0xa0:
        case 0xa1: case 0xa2: case 0xa3: case 0xa4: case 0xa5:  // *-long
          if (!need_w(b8, "binop-long")) return false;
          if (!need_w(c8, "binop-long")) return false;
          rw_def_w(a8);
          return true;
        case 0xa6: case 0xa7: case 0xa8: case 0xa9: case 0xaa:  // *-float
          if (!need_n(b8, "binop-float")) return false;
          if (!need_n(c8, "binop-float")) return false;
          rw_def_n(a8);
          return true;
        case 0xab: case 0xac: case 0xad: case 0xae: case 0xaf:  // *-double
          if (!need_w(b8, "binop-double")) return false;
          if (!need_w(c8, "binop-double")) return false;
          rw_def_w(a8);
          return true;
        default:
          return true;  // 未知 opcode 另有 60 判
      }
    };
    size_t pc = 0;
    bool saw_return = false;
    while (pc < insns_size) {
      uint16_t unit = rd16(b, base + 16 + pc * 2);
      uint8_t op = static_cast<uint8_t>(unit & 0xFF);
      int units = verify_opcode_units(op);
      if (units < 0) return fail(60, "code 含未知 opcode");
      if (pc + static_cast<size_t>(units) > insns_size) {
        return fail(61, "指令超出 insns_size");
      }
      if (op == 0x0c && !prev_invoke) {
        return fail(62, "move-result* 未紧跟 invoke-kind");
      }
      if (op >= 0x0e && op <= 0x11) {
        // 处理块入口处的 return 是合法出口（第 3 段 W2）：正常代码
        // 的 return 后紧跟处理块代码。
        if (pc + static_cast<size_t>(units) != insns_size &&
            handler_entries.count(
                static_cast<uint32_t>(pc + static_cast<size_t>(units))) ==
                0) {
          return fail(63, "return 之后仍有指令（非唯一出口）");
        }
        char ret_first = info.caller_ret.empty() ? '?' : info.caller_ret[0];
        if (op != expected_return_for(ret_first)) {
          return fail(64, "return opcode 与 proto 返回类型不一致");
        }
        saw_return = true;
      }
      if (op >= 0x6e && op <= 0x72) {  // 35c：invoke-virtual/super/
        // direct/static/interface。unit0 = opcode | G<<8 | A<<12，
        // A = 参数个数（bits 12–15），G = 第 5 个参数寄存器（bits
        // 8–11）；unit2 = C | D<<4 | E<<8 | F<<12（D-INT-38：发射器
        // 曾把 A 与 G 写反，A 永远是 0，真机报 invalid arg count）。
        uint16_t ref = rd16(b, base + 16 + (pc + 1) * 2);
        if (ref >= method_ids_size) return fail(65, "invoke 方法引用越界");
        int want = invoke_arg_regs(method_proto[ref], op == 0x71);
        if (want < 0) return fail(65, "invoke 方法引用越界");
        int arg_count = (unit >> 12) & 0xF;
        if (arg_count != want || arg_count > 5) {
          return fail(118, std::string("invalid arg count (") +
                               std::to_string(arg_count) + ") in " +
                               invoke_kind_name(op) + " (D-INT-38)");
        }
        // D-INT-61: invoke 的传出参数个数不得超过方法 outs_size
        //（ART 验的就是这一项；code-a-demo $code$1 的 outs=1 而
        // invoke-direct 实参 2，旧校验只核对与 proto 一致即放过）。
        if (arg_count > outs) {
          return fail(139, std::string("invoke arg count (") +
                               std::to_string(arg_count) +
                               ") exceeds outsSize (" +
                               std::to_string(outs) + ") in " +
                               invoke_kind_name(op) + " (D-INT-61)");
        }
        uint16_t unit2 = rd16(b, base + 16 + (pc + 2) * 2);
        uint16_t regs35[5] = {
            static_cast<uint16_t>(unit2 & 0xF),
            static_cast<uint16_t>((unit2 >> 4) & 0xF),
            static_cast<uint16_t>((unit2 >> 8) & 0xF),
            static_cast<uint16_t>((unit2 >> 12) & 0xF),
            static_cast<uint16_t>((unit >> 8) & 0xF)};
        for (int i = 0; i < arg_count; ++i) {
          if (regs35[i] >= registers) {
            return fail(119, "invoke 参数寄存器超出 registers_size (D-INT-38)");
          }
        }
        if (op == 0x6f) {  // invoke-super：目标须与调用方同名同 proto
          if (method_name[ref] != info.caller_name ||
              method_proto[ref] != info.caller_proto) {
            return fail(66, "invoke-super 目标与调用方签名不符");
          }
        }
        // D-INT-96，校验项 142：调用点 opcode 与目标访问标志一致。
        {
          std::string kind_detail;
          if (!check_invoke_kind(op, ref, kind_detail)) {
            return fail(142, kind_detail);
          }
        }
        if (op == 0x71) {  // invoke-static：目标可在任意类（第 3 段
          // W4 放宽：ART 允许跨类静态调用；原“须在同一类”比 ART
          // 更严，且发射器无此检查。$code 方法调静态 Java 方法即跨类。
        }
      }
      if (op >= 0x74 && op <= 0x78) {  // 3rc：invoke-*/range。unit0 =
        // opcode | AA<<8，AA = 参数个数（bits 8–15）；unit1 = 方法引用
        // 索引；unit2 = 首寄存器 vBBBB（连续存放）。
        uint16_t ref = rd16(b, base + 16 + (pc + 1) * 2);
        if (ref >= method_ids_size) return fail(65, "invoke 方法引用越界");
        int want = invoke_arg_regs(method_proto[ref], op == 0x77);
        if (want < 0) return fail(65, "invoke 方法引用越界");
        int arg_count = (unit >> 8) & 0xFF;
        if (arg_count != want) {
          return fail(120, std::string("invalid arg count (") +
                               std::to_string(arg_count) + ") in " +
                               invoke_kind_name(op) + " (D-INT-38)");
        }
        // D-INT-61: 同上，/range 的传出参数个数也不得超过 outs_size。
        if (arg_count > outs) {
          return fail(139, std::string("invoke/range arg count (") +
                               std::to_string(arg_count) +
                               ") exceeds outsSize (" +
                               std::to_string(outs) + ") in " +
                               invoke_kind_name(op) + " (D-INT-61)");
        }
        uint16_t first_reg = rd16(b, base + 16 + (pc + 2) * 2);
        if (arg_count > 0 &&
            static_cast<uint32_t>(first_reg) +
                    static_cast<uint32_t>(arg_count) >
                registers) {
          return fail(121, "invoke/range 首寄存器超出 registers_size (D-INT-38)");
        }
        if (op == 0x75) {  // invoke-super/range：目标须与调用方同名同 proto
          if (method_name[ref] != info.caller_name ||
              method_proto[ref] != info.caller_proto) {
            return fail(66, "invoke-super 目标与调用方签名不符");
          }
        }
        // D-INT-96，校验项 142：调用点 opcode 与目标访问标志一致
        //（同 35c，/range 形态亦然）。
        {
          std::string kind_detail;
          if (!check_invoke_kind(op, ref, kind_detail)) {
            return fail(142, kind_detail);
          }
        }
        if (op == 0x77) {  // invoke-static/range：目标可在任意类
          // （第 3 段 W4 放宽，同 35c 的 item 67）。
        }
      }
      if (op >= 0x52 && op <= 0x6d) {  // iget/iput/sget/sput 全家
        // D-INT-54：字段访问的 opcode 家族须与字段类型一致（ART
        // 语义：iget/iput/sget/sput 限 I/F，*-wide 限 J/D，*-object
        // 限引用，*-boolean/byte/char/short 各限 Z/B/C/S）。修前排
        // 表移位使 iget-object 读到 int 字段（webview $code$0 的
        // #网页 变 R$attr.title），自验与独立校验只查引用越界、不查
        // 类型，故主机全绿、真机报 VerifyError；此处补独立断言。
        // 越界码沿用既有约定（iget-wide 68、iput 全家 131），其余
        // 家族用 137；类型不符用 138。
        uint16_t ref = rd16(b, base + 16 + (pc + 1) * 2);
        if (ref >= field_ids_size) {
          if (op == 0x53) return fail(68, "iget 字段引用越界");
          if (op >= 0x59 && op <= 0x5f)
            return fail(131, "iput 字段引用越界");
          return fail(137, "字段访问引用越界 (D-INT-54)");
        }
        uint16_t ftype_idx = rd16(b, field_ids_off + ref * 8 + 2);
        std::string ftype = type_desc(ftype_idx);
        char c = ftype.empty() ? '?' : ftype[0];
        bool ok = false;
        switch (op) {
          case 0x52: case 0x59: case 0x60: case 0x67:  // iget/iput/sget/sput
            ok = (c == 'I' || c == 'F'); break;
          case 0x53: case 0x5a: case 0x61: case 0x68:  // *-wide
            ok = (c == 'J' || c == 'D'); break;
          case 0x54: case 0x5b: case 0x62: case 0x69:  // *-object
            ok = (c == 'L' || c == '['); break;
          case 0x55: case 0x5c: case 0x63: case 0x6a:  // *-boolean
            ok = (c == 'Z'); break;
          case 0x56: case 0x5d: case 0x64: case 0x6b:  // *-byte
            ok = (c == 'B'); break;
          case 0x57: case 0x5e: case 0x65: case 0x6c:  // *-char
            ok = (c == 'C'); break;
          default:  // *-short (0x58/0x5f/0x66/0x6d)
            ok = (c == 'S'); break;
        }
        if (!ok)
          return fail(138, "字段访问 opcode 与字段类型不符 (D-INT-54)");
      }
      if (op == 0x1a) {  // const-string
        uint16_t ref = rd16(b, base + 16 + (pc + 1) * 2);
        if (ref >= string_ids_size) return fail(69, "const-string 引用越界");
      }
      if (op == 0x0d) {  // move-exception：只许在处理块入口
        if (handler_entries.count(static_cast<uint32_t>(pc)) == 0)
          return fail(127, "move-exception 不在处理块入口");
      }
      if (op == 0x22) {  // new-instance
        uint16_t ref = rd16(b, base + 16 + (pc + 1) * 2);
        if (ref >= type_ids_size) return fail(130, "new-instance 类型引用越界");
      }
      if (op == 0x23) {  // new-array (22c; D-INT-92)
        // new-array 的类型索引须是数组类型（描述符首字符 '['）。
        // ART 校验器拒非数组类型（`can't new-array class 'I' (not
        // an array)`），拒掉整个类；发射器曾发元素类型 `I`（webview
        // $code$1 的 `new-array v1, v0, I`），自验与独立校验只查
        // 引用越界、不查类型，故主机全绿、真机报 VerifyError——
        // 与 D-INT-48/54 同款“共用错表”教训，此处补独立断言。
        uint16_t ref = rd16(b, base + 16 + (pc + 1) * 2);
        if (ref >= type_ids_size)
          return fail(140, "new-array 类型引用越界");
        std::string d = type_desc(ref);
        if (d.empty() || d[0] != '[')
          return fail(140, "new-array 类型不是数组类型 (D-INT-92)");
      }
      if (op == 0x27) {  // throw：须被 try 覆盖，或位于处理块内
        // （处理块内的 throw 是重抛，沿调用链 / JNI 边界外传；
        // 模型约定处理块代码排在正常代码之后）。
        bool covered = false;
        for (const TryRange& t : try_ranges) {
          if (pc >= t.start && pc < t.start + t.count) covered = true;
        }
        bool in_handler = !handler_entries.empty() &&
                          pc >= *handler_entries.begin();
        if (!covered && !in_handler)
          return fail(128, "throw 未被 try 覆盖（载体方法异常不得漏出境）");
      }
      if (op == 0x28 || op == 0x29 || op == 0x2a) {  // goto 系列
        int64_t off = 0;
        if (op == 0x28) {
          off = static_cast<int8_t>((unit >> 8) & 0xFF);
        } else if (op == 0x29) {
          off = static_cast<int16_t>(rd16(b, base + 16 + (pc + 1) * 2));
        } else {
          off = static_cast<int32_t>(rd32(b, base + 16 + (pc + 1) * 2));
        }
        int64_t target = static_cast<int64_t>(pc) + off;
        if (target < 0 || target >= static_cast<int64_t>(insns_size))
          return fail(129, "goto 目标超出 insns");
      }
      // D-INT-98，校验项 143：寄存器宽窄类型；D-INT-101，校验项 144：
      // 对象寄存器须已定义（见上 reg_width_step 内 need_defined）。
      {
        std::string width_detail;
        if (!reg_width_step(op, unit, pc, units, width_detail)) {
          return fail(rw_fail_item, info.caller_name + "@" +
                                     std::to_string(pc) + ": " + width_detail);
        }
      }
      prev_invoke = (op >= 0x6e && op <= 0x72) || (op >= 0x74 && op <= 0x78);
      pc += static_cast<size_t>(units);
    }
    if (!saw_return) return fail(70, "方法无 return 出口");
    if (insns_size == 0) return fail(71, "code_item 为空");
    // D-INT-116，校验项 145：寄存器合并类型推导（ART 式数据流）。
    // 线性扫描（143/144）只按程序顺序取“最后一次写”的类型，分支
    // 合并处两种类型进同一寄存器时看不见：drawDebugPanel 的 v3 在
    // fit 路是 float（sum）、截断路是 String，两路在 00e4 合并成
    // Conflict，00f8 的 drawText 要 String，ART 拒载整类（真机
    // VerifyError [0xF8]）。本项对每条指令的入口状态做定点数据流
    // （worklist）：分支目标与 fall-through 均继承出口状态，try
    // 覆盖区内的指令另以处理块入口为后继；同一寄存器在合并点上既
    // 有原始类型又有引用类型（或宽窄不一致）即 Conflict；只有
    // Conflict（或类型错配）的寄存器被某条指令按特定类型使用时才
    // 报——合并后先覆写再读的不报（如 drawDebugPanel 合并点的
    // v5/v6），不造假阳性。Unknown（未建模/未写入）一律放过，只判
    // 已知错配。switch payload 解码失败时只留 fall-through（漏报、
    // 不误报）。invoke-polymorphic/custom（0x79/0x7a）未建模。
    {
      enum MT : uint8_t { MT_U = 0, MT_P, MT_R, MT_W, MT_H, MT_C, MT_Z };
      // MT_Z：const 0（11n/21s/31i/21h 字面量为 0）。ART 把 const 0
      // 当 null 接受（DEX 编译器以 const/4 v, 0 表 null；retObject
      // 夹具即 `const/4 v0, 0; return-object v0`），故 MT_Z 在窄值
      // 与引用两处皆可；与宽值合并则冲突。合并时 MT_Z 向另一侧
      // 退让（Z+P=P、Z+R=R），只与宽值/冲突合并成 Conflict。
      auto mt_merge = [](MT a, MT b) -> MT {
        if (a == MT_U) return b;
        if (b == MT_U) return a;
        if (a == b) return a;
        if (a == MT_Z) {
          if (b == MT_P || b == MT_R) return b;
          return MT_C;
        }
        if (b == MT_Z) {
          if (a == MT_P || a == MT_R) return a;
          return MT_C;
        }
        return MT_C;
      };
      struct MInsn {
        uint32_t pc = 0;
        uint8_t op = 0;
        int units = 0;
        uint16_t unit0 = 0, unit1 = 0, unit2 = 0;
      };
      std::vector<MInsn> mt_insns;
      std::vector<int> mt_pc_to_idx(insns_size, -1);
      {
        size_t pc = 0;
        while (pc < insns_size) {
          uint16_t unit0 = rd16(b, base + 16 + pc * 2);
          uint8_t op = static_cast<uint8_t>(unit0 & 0xFF);
          int units = verify_opcode_units(op);
          if (units < 0) break;  // 未知 opcode 已由 60 判
          if (pc + static_cast<size_t>(units) > insns_size) break;  // 已由 61 判
          MInsn in;
          in.pc = static_cast<uint32_t>(pc);
          in.op = op;
          in.units = units;
          in.unit0 = unit0;
          in.unit1 = units >= 2 ? rd16(b, base + 16 + (pc + 1) * 2) : 0;
          in.unit2 = units >= 3 ? rd16(b, base + 16 + (pc + 2) * 2) : 0;
          mt_pc_to_idx[pc] = static_cast<int>(mt_insns.size());
          mt_insns.push_back(in);
          pc += static_cast<size_t>(units);
        }
      }
      auto mt_field_char = [&](uint16_t ref) -> char {
        if (ref >= field_ids_size) return '?';
        uint16_t ftype_idx = rd16(b, field_ids_off + ref * 8 + 2);
        std::string ftype = type_desc(ftype_idx);
        return ftype.empty() ? '?' : ftype[0];
      };
      auto mt_ret_char = [&](const MInsn& in) -> char {
        if (!((in.op >= 0x6e && in.op <= 0x72) ||
              (in.op >= 0x74 && in.op <= 0x78)))
          return '?';
        if (in.unit1 >= method_ids_size) return '?';
        std::string ret = proto_ret[method_proto[in.unit1]];
        return ret.empty() ? '?' : ret[0];
      };
      auto mt_get = [&](const std::vector<MT>& st, uint16_t r) -> MT {
        return r < st.size() ? st[r] : MT_U;
      };
      auto mt_invalidate = [&](std::vector<MT>& st, uint16_t r, uint16_t w) {
        if (r > 0 && mt_get(st, static_cast<uint16_t>(r - 1)) == MT_W)
          st[r - 1] = MT_U;
        if (static_cast<size_t>(r) + w < st.size() &&
            mt_get(st, static_cast<uint16_t>(r + w)) == MT_H)
          st[r + w] = MT_U;
      };
      auto mt_def_p = [&](std::vector<MT>& st, uint16_t r) {
        if (r >= st.size()) return;
        mt_invalidate(st, r, 1);
        st[r] = MT_P;
      };
      auto mt_def_r = [&](std::vector<MT>& st, uint16_t r) {
        if (r >= st.size()) return;
        mt_invalidate(st, r, 1);
        st[r] = MT_R;
      };
      auto mt_def_w = [&](std::vector<MT>& st, uint16_t r) {
        if (r >= st.size()) return;
        mt_invalidate(st, r, 2);
        st[r] = MT_W;
        if (static_cast<size_t>(r) + 1 < st.size()) st[r + 1] = MT_H;
      };
      auto mt_def_u = [&](std::vector<MT>& st, uint16_t r) {
        if (r >= st.size()) return;
        mt_invalidate(st, r, 1);
        st[r] = MT_U;
      };
      auto mt_def_z = [&](std::vector<MT>& st, uint16_t r) {
        if (r >= st.size()) return;
        mt_invalidate(st, r, 1);
        st[r] = MT_Z;
      };
      auto mt_def_kind = [&](std::vector<MT>& st, uint16_t r, char c0) {
        if (c0 == 'J' || c0 == 'D') mt_def_w(st, r);
        else if (c0 == 'L' || c0 == '[') mt_def_r(st, r);
        else if (c0 == '?') mt_def_u(st, r);
        else mt_def_p(st, r);
      };
      auto mt_need_p = [&](const std::vector<MT>& st, uint16_t r,
                          const char* what, std::string& detail) -> bool {
        MT t = mt_get(st, r);
        if (t == MT_C) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 合并类型冲突 (D-INT-116)";
          return false;
        }
        if (t == MT_R || t == MT_W || t == MT_H) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 类型错配（须为原始类型） (D-INT-116)";
          return false;
        }
        return true;
      };
      auto mt_need_r = [&](const std::vector<MT>& st, uint16_t r,
                          const char* what, std::string& detail) -> bool {
        MT t = mt_get(st, r);
        if (t == MT_C) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 合并类型冲突 (D-INT-116)";
          return false;
        }
        if (t == MT_P || t == MT_W || t == MT_H) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 类型错配（须为引用类型） (D-INT-116)";
          return false;
        }
        return true;
      };
      auto mt_need_w = [&](const std::vector<MT>& st, uint16_t r,
                          const char* what, std::string& detail) -> bool {
        MT t = mt_get(st, r);
        if (t == MT_C) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 合并类型冲突 (D-INT-116)";
          return false;
        }
        if (t == MT_P || t == MT_R || t == MT_H || t == MT_Z) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 类型错配（须为宽值） (D-INT-116)";
          return false;
        }
        return true;
      };
      auto mt_need_narrow = [&](const std::vector<MT>& st, uint16_t r,
                                const char* what,
                                std::string& detail) -> bool {
        MT t = mt_get(st, r);
        if (t == MT_C) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 合并类型冲突 (D-INT-116)";
          return false;
        }
        if (t == MT_W || t == MT_H) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 类型错配（须为窄值） (D-INT-116)";
          return false;
        }
        return true;
      };
      auto mt_need_not_wide = [&](const std::vector<MT>& st, uint16_t r,
                                  const char* what,
                                  std::string& detail) -> bool {
        // 分支/判等：原始与引用皆可（判空、引用判等），只拒宽值与冲突。
        MT t = mt_get(st, r);
        if (t == MT_C) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 合并类型冲突 (D-INT-116)";
          return false;
        }
        if (t == MT_W || t == MT_H) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 类型错配（分支操作数须为窄值） (D-INT-116)";
          return false;
        }
        return true;
      };
      auto mt_need_field = [&](const std::vector<MT>& st, uint16_t r, char c0,
                              const char* what,
                              std::string& detail) -> bool {
        if (c0 == 'J' || c0 == 'D') return mt_need_w(st, r, what, detail);
        if (c0 == 'L' || c0 == '[') return mt_need_r(st, r, what, detail);
        if (c0 == '?') return mt_need_narrow(st, r, what, detail);
        return mt_need_p(st, r, what, detail);
      };
      auto mt_check_invoke_args = [&](const std::vector<MT>& st,
                                      const uint16_t* arg_regs, int arg_count,
                                      uint32_t proto_idx, bool is_static,
                                      std::string& detail) -> bool {
        int idx = 0;
        if (!is_static) {
          if (idx >= arg_count) return true;
          if (!mt_need_r(st, arg_regs[idx], "invoke this", detail))
            return false;
          ++idx;
        }
        if (proto_idx >= proto_params.size()) return true;
        for (uint16_t p : proto_params[proto_idx]) {
          if (idx >= arg_count) break;
          std::string pd = type_desc(p);
          char c0 = pd.empty() ? '?' : pd[0];
          if (c0 == 'J' || c0 == 'D') {
            if (!mt_need_w(st, arg_regs[idx], "invoke 实参", detail))
              return false;
            idx += 2;
          } else if (c0 == 'L' || c0 == '[') {
            if (!mt_need_r(st, arg_regs[idx], "invoke 实参", detail))
              return false;
            idx += 1;
          } else {
            if (!mt_need_p(st, arg_regs[idx], "invoke 实参", detail))
              return false;
            idx += 1;
          }
        }
        return true;
      };
      // 单步：检查本指令的操作数类型、更新定义。返回 false 时 detail
      // 为失败原因（校验项 145）。move-result 的返回值类型取其紧前
      // 的 invoke（62 已强制 move-result 紧跟 invoke）。
      auto mt_step = [&](const MInsn& in, std::vector<MT>& st,
                         std::string& detail, int idx) -> bool {
        uint8_t op = in.op;
        uint16_t unit0 = in.unit0, u1 = in.unit1, u2 = in.unit2;
        uint16_t a8 = static_cast<uint16_t>((unit0 >> 8) & 0xFF);
        uint16_t a4 = static_cast<uint16_t>((unit0 >> 8) & 0xF);
        uint16_t b4 = static_cast<uint16_t>((unit0 >> 12) & 0xF);
        uint16_t b8 = static_cast<uint16_t>(u1 & 0xFF);
        uint16_t c8 = static_cast<uint16_t>((u1 >> 8) & 0xFF);
        auto need_p = [&](uint16_t r, const char* what) -> bool {
          return mt_need_p(st, r, what, detail);
        };
        auto need_r = [&](uint16_t r, const char* what) -> bool {
          return mt_need_r(st, r, what, detail);
        };
        auto need_w = [&](uint16_t r, const char* what) -> bool {
          return mt_need_w(st, r, what, detail);
        };
        auto need_narrow = [&](uint16_t r, const char* what) -> bool {
          return mt_need_narrow(st, r, what, detail);
        };
        auto need_not_wide = [&](uint16_t r, const char* what) -> bool {
          return mt_need_not_wide(st, r, what, detail);
        };
        auto need_field = [&](uint16_t r, char c0, const char* what) -> bool {
          return mt_need_field(st, r, c0, what, detail);
        };
        auto propagate = [&](uint16_t dst, uint16_t src) {
          MT t = mt_get(st, src);
          if (t == MT_R) mt_def_r(st, dst);
          else if (t == MT_P) mt_def_p(st, dst);
          else if (t == MT_W) mt_def_w(st, dst);
          else if (t == MT_Z) mt_def_z(st, dst);
          else mt_def_u(st, dst);
        };
        switch (op) {
          case 0x00: case 0x0e: case 0x28: case 0x29: case 0x2a:
            return true;  // nop / return-void / goto
          case 0x01:  // move
            if (!need_narrow(b4, "move")) return false;
            propagate(a4, b4);
            return true;
          case 0x02:  // move/from16
            if (!need_narrow(u1, "move/from16")) return false;
            propagate(a8, u1);
            return true;
          case 0x03:  // move/16
            if (!need_narrow(u2, "move/16")) return false;
            propagate(u1, u2);
            return true;
          case 0x04:  // move-wide
            if (!need_w(b4, "move-wide")) return false;
            mt_def_w(st, a4);
            return true;
          case 0x05:  // move-wide/from16
            if (!need_w(u1, "move-wide/from16")) return false;
            mt_def_w(st, a8);
            return true;
          case 0x06:  // move-wide/16
            if (!need_w(u2, "move-wide/16")) return false;
            mt_def_w(st, u1);
            return true;
          case 0x07:  // move-object
            if (!need_r(b4, "move-object")) return false;
            propagate(a4, b4);
            return true;
          case 0x08:  // move-object/from16
            if (!need_r(u1, "move-object/from16")) return false;
            propagate(a8, u1);
            return true;
          case 0x09:  // move-object/16
            if (!need_r(u2, "move-object/16")) return false;
            propagate(u1, u2);
            return true;
          case 0x0a: {  // move-result
            char rc = '?';
            if (idx > 0) rc = mt_ret_char(mt_insns[static_cast<size_t>(idx - 1)]);
            if (rc == 'L' || rc == '[') mt_def_r(st, a8);
            else if (rc == 'J' || rc == 'D') mt_def_w(st, a8);
            else if (rc == '?') mt_def_u(st, a8);
            else mt_def_p(st, a8);
            return true;
          }
          case 0x0b:  // move-result-wide
            mt_def_w(st, a8);
            return true;
          case 0x0c:  // move-result-object
            mt_def_r(st, a8);
            return true;
          case 0x0d:  // move-exception
            mt_def_r(st, a8);
            return true;
          case 0x0f:  // return
            return need_p(a8, "return");
          case 0x10:  // return-wide
            return need_w(a8, "return-wide");
          case 0x11:  // return-object
            return need_r(a8, "return-object");
          case 0x12:  // const/4 (11n)：寄存器为低 4 位（a4），字面量
            // 为高 4 位（b4）。与 143/144 的 rw_def_n(a8) 不同：a8
            // 在此是 (字面量<<4)|寄存器，误标另一寄存器；本项取 a4。
            // 字面量 0 记 MT_Z（ART 视 const 0 为 null）。
            if (b4 == 0) mt_def_z(st, a4);
            else mt_def_p(st, a4);
            return true;
          case 0x13:  // const/16 (21s)：字面量 0 记 MT_Z
            if (u1 == 0) mt_def_z(st, a8);
            else mt_def_p(st, a8);
            return true;
          case 0x14:  // const (31i)：字面量 0 记 MT_Z
            if (u1 == 0 && u2 == 0) mt_def_z(st, a8);
            else mt_def_p(st, a8);
            return true;
          case 0x15:  // const/high16 (21h)：字面量 0 记 MT_Z
            if (u1 == 0) mt_def_z(st, a8);
            else mt_def_p(st, a8);
            return true;
          case 0x16: case 0x17: case 0x18: case 0x19:  // const-wide*
            mt_def_w(st, a8);
            return true;
          case 0x1a: case 0x1b: case 0x1c:  // const-string/jumbo/class
            mt_def_r(st, a8);
            return true;
          case 0x1d: case 0x1e:  // monitor-enter/exit
            return need_r(a8, "monitor");
          case 0x1f:  // check-cast
            if (!need_r(a8, "check-cast")) return false;
            mt_def_r(st, a8);
            return true;
          case 0x20:  // instance-of
            if (!need_r(b4, "instance-of")) return false;
            mt_def_p(st, a4);
            return true;
          case 0x21:  // array-length
            if (!need_r(b4, "array-length")) return false;
            mt_def_p(st, a4);
            return true;
          case 0x22:  // new-instance
            mt_def_r(st, a8);
            return true;
          case 0x23:  // new-array
            if (!need_p(b4, "new-array")) return false;
            mt_def_r(st, a4);
            return true;
          case 0x24: {  // filled-new-array (35c)：元素须为窄值
            int arg_count = (unit0 >> 12) & 0xF;
            uint16_t regs35[5] = {
                static_cast<uint16_t>(u2 & 0xF),
                static_cast<uint16_t>((u2 >> 4) & 0xF),
                static_cast<uint16_t>((u2 >> 8) & 0xF),
                static_cast<uint16_t>((u2 >> 12) & 0xF),
                static_cast<uint16_t>((unit0 >> 8) & 0xF)};
            for (int i = 0; i < arg_count; ++i)
              if (!need_narrow(regs35[i], "filled-new-array")) return false;
            return true;
          }
          case 0x25: {  // filled-new-array/range
            int arg_count = a8;
            for (int i = 0; i < arg_count; ++i)
              if (!need_narrow(static_cast<uint16_t>(u2 + i),
                               "filled-new-array/range"))
                return false;
            return true;
          }
          case 0x26:  // fill-array-data
            return need_r(a8, "fill-array-data");
          case 0x27:  // throw
            return need_r(a8, "throw");
          case 0x2b: case 0x2c:  // packed/sparse-switch
            return need_p(a8, "switch");
          case 0x2d: case 0x2e:  // cmpl/cmpg-float
            if (!need_p(b8, "cmp-float")) return false;
            if (!need_p(c8, "cmp-float")) return false;
            mt_def_p(st, a8);
            return true;
          case 0x2f: case 0x30:  // cmpl/cmpg-double
            if (!need_w(b8, "cmp-double")) return false;
            if (!need_w(c8, "cmp-double")) return false;
            mt_def_p(st, a8);
            return true;
          case 0x31:  // cmp-long
            if (!need_w(b8, "cmp-long")) return false;
            if (!need_w(c8, "cmp-long")) return false;
            mt_def_p(st, a8);
            return true;
          case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
            if (!need_not_wide(a4, "if-*")) return false;
            return need_not_wide(b4, "if-*");
          case 0x38: case 0x39: case 0x3a: case 0x3b: case 0x3c: case 0x3d:
            return need_not_wide(a8, "if*-z");
          case 0x44:  // aget
            if (!need_r(b8, "aget")) return false;
            if (!need_p(c8, "aget")) return false;
            mt_def_p(st, a8);
            return true;
          case 0x45:  // aget-wide
            if (!need_r(b8, "aget-wide")) return false;
            if (!need_p(c8, "aget-wide")) return false;
            mt_def_w(st, a8);
            return true;
          case 0x46:  // aget-object
            if (!need_r(b8, "aget-object")) return false;
            if (!need_p(c8, "aget-object")) return false;
            mt_def_r(st, a8);
            return true;
          case 0x47: case 0x48: case 0x49: case 0x4a:  // aget-*
            if (!need_r(b8, "aget")) return false;
            if (!need_p(c8, "aget")) return false;
            mt_def_p(st, a8);
            return true;
          case 0x4b:  // aput
            if (!need_p(a8, "aput")) return false;
            if (!need_r(b8, "aput")) return false;
            return need_p(c8, "aput");
          case 0x4c:  // aput-wide
            if (!need_w(a8, "aput-wide")) return false;
            if (!need_r(b8, "aput-wide")) return false;
            return need_p(c8, "aput-wide");
          case 0x4d:  // aput-object
            if (!need_r(a8, "aput-object")) return false;
            if (!need_r(b8, "aput-object")) return false;
            return need_p(c8, "aput-object");
          case 0x4e: case 0x4f: case 0x50: case 0x51:  // aput-*
            if (!need_p(a8, "aput")) return false;
            if (!need_r(b8, "aput")) return false;
            return need_p(c8, "aput");
          case 0x52:  // iget
            if (!need_r(b4, "iget")) return false;
            mt_def_kind(st, a4, mt_field_char(u1));
            return true;
          case 0x53:  // iget-wide
            if (!need_r(b4, "iget-wide")) return false;
            mt_def_w(st, a4);
            return true;
          case 0x54:  // iget-object
            if (!need_r(b4, "iget-object")) return false;
            mt_def_r(st, a4);
            return true;
          case 0x55: case 0x56: case 0x57: case 0x58:  // iget-*
            if (!need_r(b4, "iget")) return false;
            mt_def_p(st, a4);
            return true;
          case 0x59:  // iput
            if (!need_field(a4, mt_field_char(u1), "iput")) return false;
            return need_r(b4, "iput");
          case 0x5a:  // iput-wide
            if (!need_w(a4, "iput-wide")) return false;
            return need_r(b4, "iput-wide");
          case 0x5b:  // iput-object
            if (!need_r(a4, "iput-object")) return false;
            return need_r(b4, "iput-object");
          case 0x5c: case 0x5d: case 0x5e: case 0x5f:  // iput-*
            if (!need_p(a4, "iput")) return false;
            return need_r(b4, "iput");
          case 0x60:  // sget
            mt_def_kind(st, a8, mt_field_char(u1));
            return true;
          case 0x61:  // sget-wide
            mt_def_w(st, a8);
            return true;
          case 0x62:  // sget-object
            mt_def_r(st, a8);
            return true;
          case 0x63: case 0x64: case 0x65: case 0x66:  // sget-*
            mt_def_p(st, a8);
            return true;
          case 0x67:  // sput
            return need_field(a8, mt_field_char(u1), "sput");
          case 0x68:  // sput-wide
            return need_w(a8, "sput-wide");
          case 0x69:  // sput-object
            return need_r(a8, "sput-object");
          case 0x6a: case 0x6b: case 0x6c: case 0x6d:  // sput-*
            return need_p(a8, "sput");
          case 0x6e: case 0x6f: case 0x70: case 0x71: case 0x72: {  // invoke 35c
            if (u1 >= method_ids_size) return true;  // 引用越界另有 65 判
            int arg_count = (unit0 >> 12) & 0xF;
            uint16_t regs35[5] = {
                static_cast<uint16_t>(u2 & 0xF),
                static_cast<uint16_t>((u2 >> 4) & 0xF),
                static_cast<uint16_t>((u2 >> 8) & 0xF),
                static_cast<uint16_t>((u2 >> 12) & 0xF),
                static_cast<uint16_t>((unit0 >> 8) & 0xF)};
            if (!mt_check_invoke_args(st, regs35, arg_count,
                                      method_proto[u1], op == 0x71, detail))
              return false;
            return true;
          }
          case 0x74: case 0x75: case 0x76: case 0x77: case 0x78: {  // invoke /range
            if (u1 >= method_ids_size) return true;  // 引用越界另有 65 判
            int arg_count = a8;
            std::vector<uint16_t> arg_regs;
            for (int i = 0; i < arg_count; ++i)
              arg_regs.push_back(static_cast<uint16_t>(u2 + i));
            if (!mt_check_invoke_args(st, arg_regs.data(), arg_count,
                                      method_proto[u1], op == 0x77, detail))
              return false;
            return true;
          }
          case 0x7b: case 0x7c:  // neg-int/not-int
            if (!need_p(b4, "neg/not-int")) return false;
            mt_def_p(st, a4);
            return true;
          case 0x7d: case 0x7e:  // neg-long/not-long
            if (!need_w(b4, "neg/not-long")) return false;
            mt_def_w(st, a4);
            return true;
          case 0x7f:  // neg-float
            if (!need_p(b4, "neg-float")) return false;
            mt_def_p(st, a4);
            return true;
          case 0x80:  // neg-double
            if (!need_w(b4, "neg-double")) return false;
            mt_def_w(st, a4);
            return true;
          case 0x81:  // int-to-long
            if (!need_p(b4, "int-to-long")) return false;
            mt_def_w(st, a4);
            return true;
          case 0x82:  // int-to-float
            if (!need_p(b4, "int-to-float")) return false;
            mt_def_p(st, a4);
            return true;
          case 0x83:  // int-to-double
            if (!need_p(b4, "int-to-double")) return false;
            mt_def_w(st, a4);
            return true;
          case 0x84:  // long-to-int
            if (!need_w(b4, "long-to-int")) return false;
            mt_def_p(st, a4);
            return true;
          case 0x85:  // long-to-float
            if (!need_w(b4, "long-to-float")) return false;
            mt_def_p(st, a4);
            return true;
          case 0x86:  // long-to-double
            if (!need_w(b4, "long-to-double")) return false;
            mt_def_w(st, a4);
            return true;
          case 0x87:  // float-to-int
            if (!need_p(b4, "float-to-int")) return false;
            mt_def_p(st, a4);
            return true;
          case 0x88:  // float-to-long
            if (!need_p(b4, "float-to-long")) return false;
            mt_def_w(st, a4);
            return true;
          case 0x89:  // float-to-double
            if (!need_p(b4, "float-to-double")) return false;
            mt_def_w(st, a4);
            return true;
          case 0x8a:  // double-to-int
            if (!need_w(b4, "double-to-int")) return false;
            mt_def_p(st, a4);
            return true;
          case 0x8b:  // double-to-long
            if (!need_w(b4, "double-to-long")) return false;
            mt_def_w(st, a4);
            return true;
          case 0x8c:  // double-to-float
            if (!need_w(b4, "double-to-float")) return false;
            mt_def_p(st, a4);
            return true;
          case 0x8d: case 0x8e: case 0x8f:  // int-to-byte/char/short
            if (!need_p(b4, "int-to-*")) return false;
            mt_def_p(st, a4);
            return true;
          case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95:
          case 0x96: case 0x97: case 0x98: case 0x99: case 0x9a:  // *-int
            if (!need_p(b8, "binop-int")) return false;
            if (!need_p(c8, "binop-int")) return false;
            mt_def_p(st, a8);
            return true;
          case 0x9b: case 0x9c: case 0x9d: case 0x9e: case 0x9f: case 0xa0:
          case 0xa1: case 0xa2: case 0xa3: case 0xa4: case 0xa5:  // *-long
            if (!need_w(b8, "binop-long")) return false;
            if (!need_w(c8, "binop-long")) return false;
            mt_def_w(st, a8);
            return true;
          case 0xa6: case 0xa7: case 0xa8: case 0xa9: case 0xaa:  // *-float
            if (!need_p(b8, "binop-float")) return false;
            if (!need_p(c8, "binop-float")) return false;
            mt_def_p(st, a8);
            return true;
          case 0xab: case 0xac: case 0xad: case 0xae: case 0xaf:  // *-double
            if (!need_w(b8, "binop-double")) return false;
            if (!need_w(c8, "binop-double")) return false;
            mt_def_w(st, a8);
            return true;
          case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5:
          case 0xb6: case 0xb7: case 0xb8: case 0xb9:  // *-int/2addr
            if (!need_p(a4, "binop-int/2addr")) return false;
            if (!need_p(b4, "binop-int/2addr")) return false;
            mt_def_p(st, a4);
            return true;
          case 0xba: case 0xbb: case 0xbc: case 0xbd: case 0xbe: case 0xbf:
          case 0xc0: case 0xc1: case 0xc2: case 0xc3:  // *-long/2addr
            if (!need_w(a4, "binop-long/2addr")) return false;
            if (!need_w(b4, "binop-long/2addr")) return false;
            mt_def_w(st, a4);
            return true;
          case 0xc4: case 0xc5: case 0xc6: case 0xc7: case 0xc8:  // *-float/2addr
            if (!need_p(a4, "binop-float/2addr")) return false;
            if (!need_p(b4, "binop-float/2addr")) return false;
            mt_def_p(st, a4);
            return true;
          case 0xce: case 0xcf: case 0xd0: case 0xd1: case 0xd2:  // *-double/2addr
            if (!need_w(a4, "binop-double/2addr")) return false;
            if (!need_w(b4, "binop-double/2addr")) return false;
            mt_def_w(st, a4);
            return true;
          case 0xd3: case 0xd4: case 0xd5: case 0xd6: case 0xd7: case 0xd8:
          case 0xd9: case 0xda: case 0xdb: case 0xdc: case 0xdd: case 0xde:
          case 0xdf: case 0xe0: case 0xe1: case 0xe2:  // *-int/lit
            if (!need_p(b4, "binop-int/lit")) return false;
            mt_def_p(st, a4);
            return true;
          default:
            return true;  // 未建模（0x79/0x7a 等）：不判、不改状态
        }
      };
      auto mt_successors = [&](const MInsn& in) -> std::vector<uint32_t> {
        std::vector<uint32_t> out;
        uint32_t fall = in.pc + static_cast<uint32_t>(in.units);
        auto add_target = [&](int64_t t) {
          if (t >= 0 && t < static_cast<int64_t>(insns_size))
            out.push_back(static_cast<uint32_t>(t));
        };
        switch (in.op) {
          case 0x0e: case 0x0f: case 0x10: case 0x11:
            break;  // return：无后继
          case 0x27:
            break;  // throw：无 fall-through，只走处理块边（下）
          case 0x28: case 0x29: case 0x2a: {
            int64_t off = 0;
            if (in.op == 0x28)
              off = static_cast<int8_t>((in.unit0 >> 8) & 0xFF);
            else if (in.op == 0x29)
              off = static_cast<int16_t>(in.unit1);
            else
              off = static_cast<int32_t>(in.unit1) |
                    (static_cast<int32_t>(in.unit2) << 16);
            add_target(static_cast<int64_t>(in.pc) + off);
            break;
          }
          case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
          case 0x38: case 0x39: case 0x3a: case 0x3b: case 0x3c: case 0x3d:
            add_target(static_cast<int64_t>(in.pc) +
                       static_cast<int16_t>(in.unit1));
            if (fall < insns_size) out.push_back(fall);
            break;
          case 0x2b: case 0x2c: {
            int64_t payload_pc =
                static_cast<int64_t>(in.pc) + static_cast<int16_t>(in.unit1);
            if (payload_pc >= 0 &&
                payload_pc + 4 <= static_cast<int64_t>(insns_size)) {
              uint16_t sig = rd16(b, base + 16 +
                                         static_cast<size_t>(payload_pc) * 2);
              uint16_t size = rd16(b, base + 16 +
                                          (static_cast<size_t>(payload_pc) + 1) * 2);
              auto read_tgt = [&](size_t tp, int32_t& tgt) -> bool {
                if (tp + 2 > insns_size) return false;
                tgt = static_cast<int32_t>(rd16(b, base + 16 + tp * 2)) |
                      (static_cast<int32_t>(
                           rd16(b, base + 16 + (tp + 1) * 2))
                       << 16);
                return true;
              };
              if (in.op == 0x2b && sig == 0x0100) {  // packed
                for (uint16_t i = 0; i < size; ++i) {
                  int32_t tgt = 0;
                  if (!read_tgt(static_cast<size_t>(payload_pc) + 4 + i * 2,
                                tgt))
                    break;
                  add_target(static_cast<int64_t>(in.pc) + tgt);
                }
              } else if (in.op == 0x2c && sig == 0x0200) {  // sparse
                size_t tp0 =
                    static_cast<size_t>(payload_pc) + 2 + size * 2;
                for (uint16_t i = 0; i < size; ++i) {
                  int32_t tgt = 0;
                  if (!read_tgt(tp0 + i * 2, tgt)) break;
                  add_target(static_cast<int64_t>(in.pc) + tgt);
                }
              }
            }
            if (fall < insns_size) out.push_back(fall);
            break;
          }
          default:
            if (fall < insns_size) out.push_back(fall);
            break;
        }
        // try 覆盖区内的指令另以处理块入口为后继（ART 异常边）。
        for (const TryRange& t : try_ranges) {
          if (in.pc >= t.start && in.pc < t.start + t.count) {
            for (uint32_t h : handler_entries) out.push_back(h);
            break;
          }
        }
        return out;
      };
      // 入口状态（proto，与 143/144 的 reg_w 初始化同款）。
      std::vector<MT> mt_entry(registers, MT_U);
      {
        uint32_t r = (registers >= ins)
                         ? static_cast<uint32_t>(registers - ins)
                         : 0;
        if (!info.is_static) {
          if (r < registers) mt_entry[r] = MT_R;
          ++r;
        }
        if (info.caller_proto < proto_params.size()) {
          for (uint16_t p : proto_params[info.caller_proto]) {
            std::string d = type_desc(p);
            char c0 = d.empty() ? '?' : d[0];
            if (c0 == 'J' || c0 == 'D') {
              if (r < registers) mt_entry[r] = MT_W;
              if (r + 1 < registers) mt_entry[r + 1] = MT_H;
              r += 2;
            } else if (c0 == 'L' || c0 == '[') {
              if (r < registers) mt_entry[r] = MT_R;
              r += 1;
            } else {
              if (r < registers) mt_entry[r] = MT_P;
              r += 1;
            }
          }
        }
      }
      std::vector<std::vector<MT>> mt_in(insns_size);
      std::vector<char> mt_visited(insns_size, 0);
      std::vector<uint32_t> mt_work;
      if (!mt_insns.empty()) {
        mt_in[0] = mt_entry;
        mt_visited[0] = 1;
        mt_work.push_back(0);
      }
      while (!mt_work.empty()) {
        uint32_t pc = mt_work.back();
        mt_work.pop_back();
        int idx = mt_pc_to_idx[pc];
        if (idx < 0) continue;
        const MInsn& in = mt_insns[static_cast<size_t>(idx)];
        std::vector<MT> st = mt_in[pc];
        std::string detail;
        if (!mt_step(in, st, detail, idx)) {
          return fail(145, info.caller_name + "@" + std::to_string(pc) +
                           ": " + detail);
        }
        for (uint32_t succ : mt_successors(in)) {
          if (succ >= insns_size) continue;
          if (mt_pc_to_idx[succ] < 0) continue;
          bool changed = false;
          if (!mt_visited[succ]) {
            mt_in[succ] = st;
            mt_visited[succ] = 1;
            changed = true;
          } else {
            for (size_t r = 0; r < st.size() && r < mt_in[succ].size(); ++r) {
              MT m = mt_merge(mt_in[succ][r], st[r]);
              if (m != mt_in[succ][r]) {
                mt_in[succ][r] = m;
                changed = true;
              }
            }
          }
          if (changed) mt_work.push_back(succ);
        }
      }
    }
    // D-INT-117，校验项 146：invoke 实参 int/float 类型（ART 式数据流）。
    // 校验项 145 只分原始/引用/宽三类，不分 int 与 float：drawDebugPanel
    // 的 v14 是 float（add-float 临时值），却被当作 Integer.toString
    // 的 int 实参传入（35c 的 4 位位域把 {30} 截断成 v14），145 看不
    // 出错，ART 在 0x116 拒载整类（真机 VerifyError，dint116 包启动即
    // 崩）。同款还有 FRAME 卡 valueOf({31})→v15（float）与脚注
    // aput 下标 v24（float，const/4 把 idx_reg=24 截断成 v8）。
    // 本项沿用 145 的定点数据流，但把原始类型细分为 int（I）与
    // float（F）：int 上下文只接受 I/Z，float 上下文接受 F/I/Z
    //（ART 接受 Integer 作 float——float 常量只能经 const 装入，
    // const 的位模式无法区分 int/float；dint115 包的 const→float
    // 运算在真机上已通过即为证），引用上下文只接受 R/Z，宽值只接
    // 受 W。I 与 F 合并成 Conflict（ART 同款）。只在寄存器被按特
    // 定类型使用时才报，合并后先覆写再读的不报（145 同款策略）。
    // 检查范围：invoke 实参（含 this）与 aput/new-array/
    // array-length 的 int 操作数。未建模指令不判、不改状态
    // （漏报、不误报）。aget（0x44）兼管 int/float 数组，统一
    // 记为 I（float 数组值被记成 I 时，作 float 用仍通过，作 int
    // 用会被漏过——载体方法中无此形态）。
    {
      enum FT : uint8_t { FT_U = 0, FT_I, FT_F, FT_R, FT_W, FT_H, FT_C, FT_Z };
      auto ft_merge = [](FT a, FT b) -> FT {
        if (a == FT_U) return b;
        if (b == FT_U) return a;
        if (a == b) return a;
        if (a == FT_Z) {
          if (b == FT_I || b == FT_F || b == FT_R) return b;
          return FT_C;
        }
        if (b == FT_Z) {
          if (a == FT_I || a == FT_F || a == FT_R) return a;
          return FT_C;
        }
        return FT_C;
      };
      struct FTInsn {
        uint32_t pc = 0;
        uint8_t op = 0;
        int units = 0;
        uint16_t unit0 = 0, unit1 = 0, unit2 = 0;
      };
      std::vector<FTInsn> ft_insns;
      std::vector<int> ft_pc_to_idx(insns_size, -1);
      {
        size_t pc = 0;
        while (pc < insns_size) {
          uint16_t unit0 = rd16(b, base + 16 + pc * 2);
          uint8_t op = static_cast<uint8_t>(unit0 & 0xFF);
          int units = verify_opcode_units(op);
          if (units < 0) break;  // 未知 opcode 已由 60 判
          if (pc + static_cast<size_t>(units) > insns_size) break;  // 已由 61 判
          FTInsn in;
          in.pc = static_cast<uint32_t>(pc);
          in.op = op;
          in.units = units;
          in.unit0 = unit0;
          in.unit1 = units >= 2 ? rd16(b, base + 16 + (pc + 1) * 2) : 0;
          in.unit2 = units >= 3 ? rd16(b, base + 16 + (pc + 2) * 2) : 0;
          ft_pc_to_idx[pc] = static_cast<int>(ft_insns.size());
          ft_insns.push_back(in);
          pc += static_cast<size_t>(units);
        }
      }
      auto ft_field_char = [&](uint16_t ref) -> char {
        if (ref >= field_ids_size) return '?';
        uint16_t ftype_idx = rd16(b, field_ids_off + ref * 8 + 2);
        std::string ftype = type_desc(ftype_idx);
        return ftype.empty() ? '?' : ftype[0];
      };
      auto ft_ret_char = [&](const FTInsn& in) -> char {
        if (!((in.op >= 0x6e && in.op <= 0x72) ||
              (in.op >= 0x74 && in.op <= 0x78)))
          return '?';
        if (in.unit1 >= method_ids_size) return '?';
        std::string ret = proto_ret[method_proto[in.unit1]];
        return ret.empty() ? '?' : ret[0];
      };
      auto ft_get = [&](const std::vector<FT>& st, uint16_t r) -> FT {
        return r < st.size() ? st[r] : FT_U;
      };
      auto ft_invalidate = [&](std::vector<FT>& st, uint16_t r, uint16_t w) {
        if (r > 0 && ft_get(st, static_cast<uint16_t>(r - 1)) == FT_W)
          st[r - 1] = FT_U;
        if (static_cast<size_t>(r) + w < st.size() &&
            ft_get(st, static_cast<uint16_t>(r + w)) == FT_H)
          st[r + w] = FT_U;
      };
      auto ft_def_i = [&](std::vector<FT>& st, uint16_t r) {
        if (r >= st.size()) return;
        ft_invalidate(st, r, 1);
        st[r] = FT_I;
      };
      auto ft_def_f = [&](std::vector<FT>& st, uint16_t r) {
        if (r >= st.size()) return;
        ft_invalidate(st, r, 1);
        st[r] = FT_F;
      };
      auto ft_def_r = [&](std::vector<FT>& st, uint16_t r) {
        if (r >= st.size()) return;
        ft_invalidate(st, r, 1);
        st[r] = FT_R;
      };
      auto ft_def_w = [&](std::vector<FT>& st, uint16_t r) {
        if (r >= st.size()) return;
        ft_invalidate(st, r, 2);
        st[r] = FT_W;
        if (static_cast<size_t>(r) + 1 < st.size()) st[r + 1] = FT_H;
      };
      auto ft_def_u = [&](std::vector<FT>& st, uint16_t r) {
        if (r >= st.size()) return;
        ft_invalidate(st, r, 1);
        st[r] = FT_U;
      };
      auto ft_def_z = [&](std::vector<FT>& st, uint16_t r) {
        if (r >= st.size()) return;
        ft_invalidate(st, r, 1);
        st[r] = FT_Z;
      };
      auto ft_def_kind = [&](std::vector<FT>& st, uint16_t r, char c0) {
        if (c0 == 'J' || c0 == 'D') ft_def_w(st, r);
        else if (c0 == 'L' || c0 == '[') ft_def_r(st, r);
        else if (c0 == 'F') ft_def_f(st, r);
        else if (c0 == '?') ft_def_u(st, r);
        else ft_def_i(st, r);
      };
      auto ft_need_i = [&](const std::vector<FT>& st, uint16_t r,
                           const char* what, std::string& detail) -> bool {
        FT t = ft_get(st, r);
        if (t == FT_C) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 合并类型冲突 (D-INT-117)";
          return false;
        }
        if (t == FT_F) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 类型错配（须为 int，实为 float） (D-INT-117)";
          return false;
        }
        if (t == FT_R || t == FT_W || t == FT_H) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 类型错配（须为 int） (D-INT-117)";
          return false;
        }
        return true;
      };
      auto ft_need_f = [&](const std::vector<FT>& st, uint16_t r,
                           const char* what, std::string& detail) -> bool {
        FT t = ft_get(st, r);
        if (t == FT_C) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 合并类型冲突 (D-INT-117)";
          return false;
        }
        if (t == FT_R || t == FT_W || t == FT_H) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 类型错配（须为 float） (D-INT-117)";
          return false;
        }
        return true;
      };
      auto ft_need_r = [&](const std::vector<FT>& st, uint16_t r,
                           const char* what, std::string& detail) -> bool {
        FT t = ft_get(st, r);
        if (t == FT_C) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 合并类型冲突 (D-INT-117)";
          return false;
        }
        if (t == FT_I || t == FT_F || t == FT_W || t == FT_H) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 类型错配（须为引用类型） (D-INT-117)";
          return false;
        }
        return true;
      };
      auto ft_need_w = [&](const std::vector<FT>& st, uint16_t r,
                           const char* what, std::string& detail) -> bool {
        FT t = ft_get(st, r);
        if (t == FT_C) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 合并类型冲突 (D-INT-117)";
          return false;
        }
        if (t == FT_I || t == FT_F || t == FT_R || t == FT_H || t == FT_Z) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 类型错配（须为宽值） (D-INT-117)";
          return false;
        }
        return true;
      };
      auto ft_need_narrow = [&](const std::vector<FT>& st, uint16_t r,
                                const char* what,
                                std::string& detail) -> bool {
        FT t = ft_get(st, r);
        if (t == FT_C) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 合并类型冲突 (D-INT-117)";
          return false;
        }
        if (t == FT_W || t == FT_H) {
          detail = std::string(what) + "：寄存器 v" + std::to_string(r) +
                   " 类型错配（须为窄值） (D-INT-117)";
          return false;
        }
        return true;
      };
      auto ft_need_field = [&](const std::vector<FT>& st, uint16_t r, char c0,
                              const char* what,
                              std::string& detail) -> bool {
        if (c0 == 'J' || c0 == 'D') return ft_need_w(st, r, what, detail);
        if (c0 == 'L' || c0 == '[') return ft_need_r(st, r, what, detail);
        if (c0 == 'F') return ft_need_f(st, r, what, detail);
        if (c0 == '?') return ft_need_narrow(st, r, what, detail);
        return ft_need_i(st, r, what, detail);
      };
      auto ft_check_invoke_args = [&](const std::vector<FT>& st,
                                      const uint16_t* arg_regs, int arg_count,
                                      uint32_t proto_idx, bool is_static,
                                      std::string& detail) -> bool {
        int idx = 0;
        if (!is_static) {
          if (idx >= arg_count) return true;
          if (!ft_need_r(st, arg_regs[idx], "invoke this", detail))
            return false;
          ++idx;
        }
        if (proto_idx >= proto_params.size()) return true;
        for (uint16_t p : proto_params[proto_idx]) {
          if (idx >= arg_count) break;
          std::string pd = type_desc(p);
          char c0 = pd.empty() ? '?' : pd[0];
          if (c0 == 'J' || c0 == 'D') {
            if (!ft_need_w(st, arg_regs[idx], "invoke 实参", detail))
              return false;
            idx += 2;
          } else if (c0 == 'L' || c0 == '[') {
            if (!ft_need_r(st, arg_regs[idx], "invoke 实参", detail))
              return false;
            idx += 1;
          } else if (c0 == 'F') {
            if (!ft_need_f(st, arg_regs[idx], "invoke 实参", detail))
              return false;
            idx += 1;
          } else {
            if (!ft_need_i(st, arg_regs[idx], "invoke 实参", detail))
              return false;
            idx += 1;
          }
        }
        return true;
      };
      // 单步：检查 invoke 实参与 aput/new-array/array-length 的 int
      // 操作数、更新定义。返回 false 时 detail 为失败原因（校验项
      // 146）。move-result 的返回值类型取其紧前的 invoke。
      auto ft_step = [&](const FTInsn& in, std::vector<FT>& st,
                         std::string& detail, int idx) -> bool {
        uint8_t op = in.op;
        uint16_t unit0 = in.unit0, u1 = in.unit1, u2 = in.unit2;
        uint16_t a8 = static_cast<uint16_t>((unit0 >> 8) & 0xFF);
        uint16_t a4 = static_cast<uint16_t>((unit0 >> 8) & 0xF);
        uint16_t b4 = static_cast<uint16_t>((unit0 >> 12) & 0xF);
        uint16_t b8 = static_cast<uint16_t>(u1 & 0xFF);
        uint16_t c8 = static_cast<uint16_t>((u1 >> 8) & 0xFF);
        auto need_i = [&](uint16_t r, const char* what) -> bool {
          return ft_need_i(st, r, what, detail);
        };
        auto need_f = [&](uint16_t r, const char* what) -> bool {
          return ft_need_f(st, r, what, detail);
        };
        auto need_r = [&](uint16_t r, const char* what) -> bool {
          return ft_need_r(st, r, what, detail);
        };
        auto need_w = [&](uint16_t r, const char* what) -> bool {
          return ft_need_w(st, r, what, detail);
        };
        auto need_narrow = [&](uint16_t r, const char* what) -> bool {
          return ft_need_narrow(st, r, what, detail);
        };
        auto need_field = [&](uint16_t r, char c0, const char* what) -> bool {
          return ft_need_field(st, r, c0, what, detail);
        };
        auto propagate = [&](uint16_t dst, uint16_t src) {
          FT t = ft_get(st, src);
          if (t == FT_R) ft_def_r(st, dst);
          else if (t == FT_I) ft_def_i(st, dst);
          else if (t == FT_F) ft_def_f(st, dst);
          else if (t == FT_W) ft_def_w(st, dst);
          else if (t == FT_Z) ft_def_z(st, dst);
          else ft_def_u(st, dst);
        };
        switch (op) {
          case 0x00: case 0x0e: case 0x28: case 0x29: case 0x2a:
            return true;  // nop / return-void / goto
          case 0x01:  // move
            if (!need_narrow(b4, "move")) return false;
            propagate(a4, b4);
            return true;
          case 0x02:  // move/from16
            if (!need_narrow(u1, "move/from16")) return false;
            propagate(a8, u1);
            return true;
          case 0x03:  // move/16
            if (!need_narrow(u2, "move/16")) return false;
            propagate(u1, u2);
            return true;
          case 0x04:  // move-wide
            if (!need_w(b4, "move-wide")) return false;
            ft_def_w(st, a4);
            return true;
          case 0x05:  // move-wide/from16
            if (!need_w(u1, "move-wide/from16")) return false;
            ft_def_w(st, a8);
            return true;
          case 0x06:  // move-wide/16
            if (!need_w(u2, "move-wide/16")) return false;
            ft_def_w(st, u1);
            return true;
          case 0x07:  // move-object
            if (!need_r(b4, "move-object")) return false;
            propagate(a4, b4);
            return true;
          case 0x08:  // move-object/from16
            if (!need_r(u1, "move-object/from16")) return false;
            propagate(a8, u1);
            return true;
          case 0x09:  // move-object/16
            if (!need_r(u2, "move-object/16")) return false;
            propagate(u1, u2);
            return true;
          case 0x0a: {  // move-result
            char rc = '?';
            if (idx > 0) rc = ft_ret_char(ft_insns[static_cast<size_t>(idx - 1)]);
            if (rc == 'L' || rc == '[') ft_def_r(st, a8);
            else if (rc == 'J' || rc == 'D') ft_def_w(st, a8);
            else if (rc == 'F') ft_def_f(st, a8);
            else if (rc == '?') ft_def_u(st, a8);
            else ft_def_i(st, a8);
            return true;
          }
          case 0x0b:  // move-result-wide
            ft_def_w(st, a8);
            return true;
          case 0x0c:  // move-result-object
            ft_def_r(st, a8);
            return true;
          case 0x0d:  // move-exception
            ft_def_r(st, a8);
            return true;
          case 0x0f:  // return
            return need_narrow(a8, "return");
          case 0x10:  // return-wide
            return need_w(a8, "return-wide");
          case 0x11:  // return-object
            return need_r(a8, "return-object");
          case 0x12:  // const/4 (11n)：字面量 0 记 FT_Z
            if (b4 == 0) ft_def_z(st, a4);
            else ft_def_i(st, a4);
            return true;
          case 0x13:  // const/16 (21s)：字面量 0 记 FT_Z
            if (u1 == 0) ft_def_z(st, a8);
            else ft_def_i(st, a8);
            return true;
          case 0x14:  // const (31i)：字面量 0 记 FT_Z
            if (u1 == 0 && u2 == 0) ft_def_z(st, a8);
            else ft_def_i(st, a8);
            return true;
          case 0x15:  // const/high16 (21h)：字面量 0 记 FT_Z；const
            // 的位模式无法区分 int/float，一律记 int（ART 同款：const
            // 产 Integer，Integer 可作 float 用）。
            if (u1 == 0) ft_def_z(st, a8);
            else ft_def_i(st, a8);
            return true;
          case 0x16: case 0x17: case 0x18: case 0x19:  // const-wide*
            ft_def_w(st, a8);
            return true;
          case 0x1a: case 0x1b: case 0x1c:  // const-string/jumbo/class
            ft_def_r(st, a8);
            return true;
          case 0x1d: case 0x1e:  // monitor-enter/exit
            return need_r(a8, "monitor");
          case 0x1f:  // check-cast
            if (!need_r(a8, "check-cast")) return false;
            ft_def_r(st, a8);
            return true;
          case 0x20:  // instance-of
            if (!need_r(b4, "instance-of")) return false;
            ft_def_i(st, a4);
            return true;
          case 0x21:  // array-length（12x：目标寄存器为 4 位 A）
            if (!need_r(b4, "array-length")) return false;
            ft_def_i(st, a4);
            return true;
          case 0x22:  // new-instance
            ft_def_r(st, a8);
            return true;
          case 0x23:  // new-array
            if (!need_i(b4, "new-array")) return false;
            ft_def_r(st, a4);
            return true;
          case 0x24: {  // filled-new-array (35c)：元素须为窄值
            int arg_count = (unit0 >> 12) & 0xF;
            uint16_t regs35[5] = {
                static_cast<uint16_t>(u2 & 0xF),
                static_cast<uint16_t>((u2 >> 4) & 0xF),
                static_cast<uint16_t>((u2 >> 8) & 0xF),
                static_cast<uint16_t>((u2 >> 12) & 0xF),
                static_cast<uint16_t>((unit0 >> 8) & 0xF)};
            for (int i = 0; i < arg_count; ++i)
              if (!need_narrow(regs35[i], "filled-new-array")) return false;
            return true;
          }
          case 0x25: {  // filled-new-array/range
            int arg_count = a8;
            for (int i = 0; i < arg_count; ++i)
              if (!need_narrow(static_cast<uint16_t>(u2 + i),
                               "filled-new-array/range"))
                return false;
            return true;
          }
          case 0x26:  // fill-array-data
            return need_r(a8, "fill-array-data");
          case 0x27:  // throw
            return need_r(a8, "throw");
          case 0x2b: case 0x2c:  // packed/sparse-switch
            return need_narrow(a8, "switch");
          case 0x2d: case 0x2e:  // cmpl/cmpg-float
            if (!need_f(b8, "cmp-float")) return false;
            if (!need_f(c8, "cmp-float")) return false;
            ft_def_i(st, a8);
            return true;
          case 0x2f: case 0x30:  // cmpl/cmpg-double
            if (!need_w(b8, "cmp-double")) return false;
            if (!need_w(c8, "cmp-double")) return false;
            ft_def_i(st, a8);
            return true;
          case 0x31:  // cmp-long
            if (!need_w(b8, "cmp-long")) return false;
            if (!need_w(c8, "cmp-long")) return false;
            ft_def_i(st, a8);
            return true;
          case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
          case 0x38: case 0x39: case 0x3a: case 0x3b: case 0x3c: case 0x3d:
            return true;  // 分支操作数由 145 覆盖；本项不判
          case 0x44:  // aget（int/float 数组共用，见块首注释）
            if (!need_r(b8, "aget")) return false;
            if (!need_i(c8, "aget")) return false;
            ft_def_i(st, a8);
            return true;
          case 0x45:  // aget-wide
            if (!need_r(b8, "aget-wide")) return false;
            if (!need_i(c8, "aget-wide")) return false;
            ft_def_w(st, a8);
            return true;
          case 0x46:  // aget-object
            if (!need_r(b8, "aget-object")) return false;
            if (!need_i(c8, "aget-object")) return false;
            ft_def_r(st, a8);
            return true;
          case 0x47: case 0x48: case 0x49: case 0x4a:  // aget-*
            if (!need_r(b8, "aget")) return false;
            if (!need_i(c8, "aget")) return false;
            ft_def_i(st, a8);
            return true;
          case 0x4b:  // aput（int/float 数组共用）：值须为窄值
            if (!need_narrow(a8, "aput")) return false;
            if (!need_r(b8, "aput")) return false;
            return need_i(c8, "aput");
          case 0x4c:  // aput-wide
            if (!need_w(a8, "aput-wide")) return false;
            if (!need_r(b8, "aput-wide")) return false;
            return need_i(c8, "aput-wide");
          case 0x4d:  // aput-object
            if (!need_r(a8, "aput-object")) return false;
            if (!need_r(b8, "aput-object")) return false;
            return need_i(c8, "aput-object");
          case 0x4e: case 0x4f: case 0x50: case 0x51:  // aput-*
            if (!need_i(a8, "aput")) return false;
            if (!need_r(b8, "aput")) return false;
            return need_i(c8, "aput");
          case 0x52:  // iget（22c：目标寄存器为 4 位 A，对象为 4 位 B）
            if (!need_r(b4, "iget")) return false;
            ft_def_kind(st, a4, ft_field_char(u1));
            return true;
          case 0x53:  // iget-wide
            if (!need_r(b4, "iget-wide")) return false;
            ft_def_w(st, a4);
            return true;
          case 0x54:  // iget-object
            if (!need_r(b4, "iget-object")) return false;
            ft_def_r(st, a4);
            return true;
          case 0x55: case 0x56: case 0x57: case 0x58:  // iget-*
            if (!need_r(b4, "iget")) return false;
            ft_def_i(st, a4);
            return true;
          case 0x59:  // iput
            if (!need_field(a4, ft_field_char(u1), "iput")) return false;
            return need_r(b4, "iput");
          case 0x5a:  // iput-wide
            if (!need_w(a4, "iput-wide")) return false;
            return need_r(b4, "iput-wide");
          case 0x5b:  // iput-object
            if (!need_r(a4, "iput-object")) return false;
            return need_r(b4, "iput-object");
          case 0x5c: case 0x5d: case 0x5e: case 0x5f:  // iput-*
            if (!need_i(a4, "iput")) return false;
            return need_r(b4, "iput");
          case 0x60:  // sget
            ft_def_kind(st, a8, ft_field_char(u1));
            return true;
          case 0x61:  // sget-wide
            ft_def_w(st, a8);
            return true;
          case 0x62:  // sget-object
            ft_def_r(st, a8);
            return true;
          case 0x63: case 0x64: case 0x65: case 0x66:  // sget-*
            ft_def_i(st, a8);
            return true;
          case 0x67:  // sput
            return need_field(a8, ft_field_char(u1), "sput");
          case 0x68:  // sput-wide
            return need_w(a8, "sput-wide");
          case 0x69:  // sput-object
            return need_r(a8, "sput-object");
          case 0x6a: case 0x6b: case 0x6c: case 0x6d:  // sput-*
            return need_i(a8, "sput");
          case 0x6e: case 0x6f: case 0x70: case 0x71: case 0x72: {  // invoke 35c
            if (u1 >= method_ids_size) return true;  // 引用越界另有 65 判
            int arg_count = (unit0 >> 12) & 0xF;
            uint16_t regs35[5] = {
                static_cast<uint16_t>(u2 & 0xF),
                static_cast<uint16_t>((u2 >> 4) & 0xF),
                static_cast<uint16_t>((u2 >> 8) & 0xF),
                static_cast<uint16_t>((u2 >> 12) & 0xF),
                static_cast<uint16_t>((unit0 >> 8) & 0xF)};
            if (!ft_check_invoke_args(st, regs35, arg_count,
                                      method_proto[u1], op == 0x71, detail))
              return false;
            return true;
          }
          case 0x74: case 0x75: case 0x76: case 0x77: case 0x78: {  // invoke /range
            if (u1 >= method_ids_size) return true;  // 引用越界另有 65 判
            int arg_count = a8;
            std::vector<uint16_t> arg_regs;
            for (int i = 0; i < arg_count; ++i)
              arg_regs.push_back(static_cast<uint16_t>(u2 + i));
            if (!ft_check_invoke_args(st, arg_regs.data(), arg_count,
                                      method_proto[u1], op == 0x77, detail))
              return false;
            return true;
          }
          case 0x7b: case 0x7c:  // neg-int/not-int
            if (!need_i(b4, "neg/not-int")) return false;
            ft_def_i(st, a4);
            return true;
          case 0x7d: case 0x7e:  // neg-long/not-long
            if (!need_w(b4, "neg/not-long")) return false;
            ft_def_w(st, a4);
            return true;
          case 0x7f:  // neg-float
            if (!need_f(b4, "neg-float")) return false;
            ft_def_f(st, a4);
            return true;
          case 0x80:  // neg-double
            if (!need_w(b4, "neg-double")) return false;
            ft_def_w(st, a4);
            return true;
          case 0x81:  // int-to-long
            if (!need_i(b4, "int-to-long")) return false;
            ft_def_w(st, a4);
            return true;
          case 0x82:  // int-to-float
            if (!need_i(b4, "int-to-float")) return false;
            ft_def_f(st, a4);
            return true;
          case 0x83:  // int-to-double
            if (!need_i(b4, "int-to-double")) return false;
            ft_def_w(st, a4);
            return true;
          case 0x84:  // long-to-int
            if (!need_w(b4, "long-to-int")) return false;
            ft_def_i(st, a4);
            return true;
          case 0x85:  // long-to-float
            if (!need_w(b4, "long-to-float")) return false;
            ft_def_f(st, a4);
            return true;
          case 0x86:  // long-to-double
            if (!need_w(b4, "long-to-double")) return false;
            ft_def_w(st, a4);
            return true;
          case 0x87:  // float-to-int
            if (!need_f(b4, "float-to-int")) return false;
            ft_def_i(st, a4);
            return true;
          case 0x88:  // float-to-long
            if (!need_f(b4, "float-to-long")) return false;
            ft_def_w(st, a4);
            return true;
          case 0x89:  // float-to-double
            if (!need_f(b4, "float-to-double")) return false;
            ft_def_w(st, a4);
            return true;
          case 0x8a:  // double-to-int
            if (!need_w(b4, "double-to-int")) return false;
            ft_def_i(st, a4);
            return true;
          case 0x8b:  // double-to-long
            if (!need_w(b4, "double-to-long")) return false;
            ft_def_w(st, a4);
            return true;
          case 0x8c:  // double-to-float
            if (!need_w(b4, "double-to-float")) return false;
            ft_def_f(st, a4);
            return true;
          case 0x8d: case 0x8e: case 0x8f:  // int-to-byte/char/short
            if (!need_i(b4, "int-to-*")) return false;
            ft_def_i(st, a4);
            return true;
          case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95:
          case 0x96: case 0x97: case 0x98: case 0x99: case 0x9a:  // *-int
            if (!need_i(b8, "binop-int")) return false;
            if (!need_i(c8, "binop-int")) return false;
            ft_def_i(st, a8);
            return true;
          case 0x9b: case 0x9c: case 0x9d: case 0x9e: case 0x9f: case 0xa0:
          case 0xa1: case 0xa2: case 0xa3: case 0xa4: case 0xa5:  // *-long
            if (!need_w(b8, "binop-long")) return false;
            if (!need_w(c8, "binop-long")) return false;
            ft_def_w(st, a8);
            return true;
          case 0xa6: case 0xa7: case 0xa8: case 0xa9: case 0xaa:  // *-float
            if (!need_f(b8, "binop-float")) return false;
            if (!need_f(c8, "binop-float")) return false;
            ft_def_f(st, a8);
            return true;
          case 0xab: case 0xac: case 0xad: case 0xae: case 0xaf:  // *-double
            if (!need_w(b8, "binop-double")) return false;
            if (!need_w(c8, "binop-double")) return false;
            ft_def_w(st, a8);
            return true;
          case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5:
          case 0xb6: case 0xb7: case 0xb8: case 0xb9:  // *-int/2addr
            if (!need_i(a4, "binop-int/2addr")) return false;
            if (!need_i(b4, "binop-int/2addr")) return false;
            ft_def_i(st, a4);
            return true;
          case 0xba: case 0xbb: case 0xbc: case 0xbd: case 0xbe: case 0xbf:
          case 0xc0: case 0xc1: case 0xc2: case 0xc3:  // *-long/2addr
            if (!need_w(a4, "binop-long/2addr")) return false;
            if (!need_w(b4, "binop-long/2addr")) return false;
            ft_def_w(st, a4);
            return true;
          case 0xc4: case 0xc5: case 0xc6: case 0xc7: case 0xc8:  // *-float/2addr
            if (!need_f(a4, "binop-float/2addr")) return false;
            if (!need_f(b4, "binop-float/2addr")) return false;
            ft_def_f(st, a4);
            return true;
          case 0xce: case 0xcf: case 0xd0: case 0xd1: case 0xd2:  // *-double/2addr
            if (!need_w(a4, "binop-double/2addr")) return false;
            if (!need_w(b4, "binop-double/2addr")) return false;
            ft_def_w(st, a4);
            return true;
          case 0xd3: case 0xd4: case 0xd5: case 0xd6: case 0xd7: case 0xd8:
          case 0xd9: case 0xda: case 0xdb: case 0xdc: case 0xdd: case 0xde:
          case 0xdf: case 0xe0: case 0xe1: case 0xe2:  // *-int/lit
            if (!need_i(b4, "binop-int/lit")) return false;
            ft_def_i(st, a4);
            return true;
          default:
            return true;  // 未建模（0x79/0x7a 等）：不判、不改状态
        }
      };
      auto ft_successors = [&](const FTInsn& in) -> std::vector<uint32_t> {
        std::vector<uint32_t> out;
        uint32_t fall = in.pc + static_cast<uint32_t>(in.units);
        auto add_target = [&](int64_t t) {
          if (t >= 0 && t < static_cast<int64_t>(insns_size))
            out.push_back(static_cast<uint32_t>(t));
        };
        switch (in.op) {
          case 0x0e: case 0x0f: case 0x10: case 0x11:
            break;  // return：无后继
          case 0x27:
            break;  // throw：无 fall-through，只走处理块边（下）
          case 0x28: case 0x29: case 0x2a: {
            int64_t off = 0;
            if (in.op == 0x28)
              off = static_cast<int8_t>((in.unit0 >> 8) & 0xFF);
            else if (in.op == 0x29)
              off = static_cast<int16_t>(in.unit1);
            else
              off = static_cast<int32_t>(in.unit1) |
                    (static_cast<int32_t>(in.unit2) << 16);
            add_target(static_cast<int64_t>(in.pc) + off);
            break;
          }
          case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
          case 0x38: case 0x39: case 0x3a: case 0x3b: case 0x3c: case 0x3d:
            add_target(static_cast<int64_t>(in.pc) +
                       static_cast<int16_t>(in.unit1));
            if (fall < insns_size) out.push_back(fall);
            break;
          case 0x2b: case 0x2c: {
            int64_t payload_pc =
                static_cast<int64_t>(in.pc) + static_cast<int16_t>(in.unit1);
            if (payload_pc >= 0 &&
                payload_pc + 4 <= static_cast<int64_t>(insns_size)) {
              uint16_t sig = rd16(b, base + 16 +
                                         static_cast<size_t>(payload_pc) * 2);
              uint16_t size = rd16(b, base + 16 +
                                          (static_cast<size_t>(payload_pc) + 1) * 2);
              auto read_tgt = [&](size_t tp, int32_t& tgt) -> bool {
                if (tp + 2 > insns_size) return false;
                tgt = static_cast<int32_t>(rd16(b, base + 16 + tp * 2)) |
                      (static_cast<int32_t>(
                           rd16(b, base + 16 + (tp + 1) * 2))
                       << 16);
                return true;
              };
              if (in.op == 0x2b && sig == 0x0100) {  // packed
                for (uint16_t i = 0; i < size; ++i) {
                  int32_t tgt = 0;
                  if (!read_tgt(static_cast<size_t>(payload_pc) + 4 + i * 2,
                                tgt))
                    break;
                  add_target(static_cast<int64_t>(in.pc) + tgt);
                }
              } else if (in.op == 0x2c && sig == 0x0200) {  // sparse
                size_t tp0 =
                    static_cast<size_t>(payload_pc) + 2 + size * 2;
                for (uint16_t i = 0; i < size; ++i) {
                  int32_t tgt = 0;
                  if (!read_tgt(tp0 + i * 2, tgt)) break;
                  add_target(static_cast<int64_t>(in.pc) + tgt);
                }
              }
            }
            if (fall < insns_size) out.push_back(fall);
            break;
          }
          default:
            if (fall < insns_size) out.push_back(fall);
            break;
        }
        // try 覆盖区内的指令另以处理块入口为后继（ART 异常边）。
        for (const TryRange& t : try_ranges) {
          if (in.pc >= t.start && in.pc < t.start + t.count) {
            for (uint32_t h : handler_entries) out.push_back(h);
            break;
          }
        }
        return out;
      };
      // 入口状态（proto，与 143/144 的 reg_w 初始化同款；int/float
      // 按参数描述符细分）。
      std::vector<FT> ft_entry(registers, FT_U);
      {
        uint32_t r = (registers >= ins)
                         ? static_cast<uint32_t>(registers - ins)
                         : 0;
        if (!info.is_static) {
          if (r < registers) ft_entry[r] = FT_R;
          ++r;
        }
        if (info.caller_proto < proto_params.size()) {
          for (uint16_t p : proto_params[info.caller_proto]) {
            std::string d = type_desc(p);
            char c0 = d.empty() ? '?' : d[0];
            if (c0 == 'J' || c0 == 'D') {
              if (r < registers) ft_entry[r] = FT_W;
              if (r + 1 < registers) ft_entry[r + 1] = FT_H;
              r += 2;
            } else if (c0 == 'L' || c0 == '[') {
              if (r < registers) ft_entry[r] = FT_R;
              r += 1;
            } else if (c0 == 'F') {
              if (r < registers) ft_entry[r] = FT_F;
              r += 1;
            } else {
              if (r < registers) ft_entry[r] = FT_I;
              r += 1;
            }
          }
        }
      }
      std::vector<std::vector<FT>> ft_in(insns_size);
      std::vector<char> ft_visited(insns_size, 0);
      // D-INT-117：工作表用最小堆（按 pc 升序），而不用 145 的栈——
      // 栈是深度优先、fall-through 优先，会先探到 "--" 路直抵脚注，
      // 再回头处理分支目标里的 FRAME 卡，首错会是 0x297 而不是更早
      // 的 0x17d；最小堆保证首错即最低地址的缺陷，与审计地址顺序与
      // ART 的首错口径一致，逐处修复时首错依次推进。
      std::priority_queue<uint32_t, std::vector<uint32_t>,
                          std::greater<uint32_t>>
          ft_work;
      if (!ft_insns.empty()) {
        ft_in[0] = ft_entry;
        ft_visited[0] = 1;
        ft_work.push(0);
      }
      while (!ft_work.empty()) {
        uint32_t pc = ft_work.top();
        ft_work.pop();
        int idx = ft_pc_to_idx[pc];
        if (idx < 0) continue;
        const FTInsn& in = ft_insns[static_cast<size_t>(idx)];
        std::vector<FT> st = ft_in[pc];
        std::string detail;
        if (!ft_step(in, st, detail, idx)) {
          return fail(146, info.caller_name + "@" + std::to_string(pc) +
                           ": " + detail);
        }
        for (uint32_t succ : ft_successors(in)) {
          if (succ >= insns_size) continue;
          if (ft_pc_to_idx[succ] < 0) continue;
          bool changed = false;
          if (!ft_visited[succ]) {
            ft_in[succ] = st;
            ft_visited[succ] = 1;
            changed = true;
          } else {
            for (size_t r = 0; r < st.size() && r < ft_in[succ].size(); ++r) {
              FT m = ft_merge(ft_in[succ][r], st[r]);
              if (m != ft_in[succ][r]) {
                ft_in[succ][r] = m;
                changed = true;
              }
            }
          }
          if (changed) ft_work.push(succ);
        }
      }
    }
  }
  // -- debug_info：状态机完整解码 --
  for (uint32_t doff : debug_offs) {
    size_t pos = doff;
    uint64_t line_start = 0, params_size = 0;
    if (!read_uleb(b, pos, line_start) || !read_uleb(b, pos, params_size)) {
      return fail(72, "debug_info 头解码失败");
    }
    if (line_start == 0) return fail(73, "debug_info line_start 为 0");
    for (uint64_t i = 0; i < params_size; ++i) {
      uint64_t name_idx = 0;
      if (!read_uleb(b, pos, name_idx)) return fail(74, "debug_info 参数名解码失败");
      if (name_idx != 0 && name_idx - 1 >= string_ids_size) {
        return fail(75, "debug_info 参数名索引越界");
      }
    }
    int64_t line = static_cast<int64_t>(line_start);
    int64_t prev_line = line;  // 第 3 段 W5，校验项 134：行号单调不减。
    uint32_t address = 0;
    bool ended = false;
    while (pos < b.size()) {
      uint8_t op = b[pos++];
      if (op == 0x00) {
        ended = true;
        break;
      } else if (op == 0x01) {  // DBG_ADVANCE_PC
        uint64_t v = 0;
        if (!read_uleb(b, pos, v)) return fail(76, "DBG_ADVANCE_PC 截断");
        address += static_cast<uint32_t>(v);
      } else if (op == 0x02) {  // DBG_ADVANCE_LINE
        int64_t v = 0;
        if (!read_sleb(b, pos, v)) return fail(77, "DBG_ADVANCE_LINE 截断");
        line += v;
        if (line < 0) return fail(78, "debug_info 行号为负");
        if (line < prev_line) return fail(134, "debug_info 行号倒退");
        prev_line = line;
      } else if (op == 0x03) {  // DBG_START_LOCAL
        uint64_t reg = 0, name = 0, type = 0;
        if (!read_uleb(b, pos, reg) || !read_uleb(b, pos, name) ||
            !read_uleb(b, pos, type)) {
          return fail(79, "DBG_START_LOCAL 截断");
        }
      } else if (op == 0x04) {  // DBG_START_LOCAL_EXTENDED
        uint64_t reg = 0, name = 0, type = 0, sig = 0;
        if (!read_uleb(b, pos, reg) || !read_uleb(b, pos, name) ||
            !read_uleb(b, pos, type) || !read_uleb(b, pos, sig)) {
          return fail(80, "DBG_START_LOCAL_EXTENDED 截断");
        }
      } else if (op == 0x05) {  // DBG_END_LOCAL
        uint64_t reg = 0;
        if (!read_uleb(b, pos, reg)) return fail(81, "DBG_END_LOCAL 截断");
      } else if (op == 0x06 || op == 0x07) {
        // DBG_SET_PROLOGUE_END / DBG_SET_EPILOGUE_BEGIN：无操作数。
      } else if (op == 0x08) {  // DBG_SET_FILE
        uint64_t name = 0;
        if (!read_uleb(b, pos, name)) return fail(82, "DBG_SET_FILE 截断");
      } else if (op == 0x09) {
        return fail(83, "debug_info 含非法操作码 0x09");
      } else {  // 特殊操作码 0x0a..0xff
        int v = op - 0x0a;
        address += static_cast<uint32_t>(v / 15);
        line += (v % 15) - 4;
        if (line < 0) return fail(84, "debug_info 行号为负");
        if (line < prev_line) return fail(134, "debug_info 行号倒退");
        prev_line = line;
      }
    }
    if (!ended) return fail(85, "debug_info 缺少 DBG_END_SEQUENCE");
  }
  // -- map_list：按偏移排序、类型唯一、含自身条目、首项为 header --
  // D-INT-36 交叉核对用：map 里登记的 debug_info / 注解目录条目
  // （声明在块外，供块后的交叉核对用）。
  // D-INT-37：map 条目表亦供块后的段连续性核对（115/116/117）用。
  struct MapEntry {
    uint16_t type = 0;
    uint32_t size = 0;
    uint32_t off = 0;
  };
  std::vector<MapEntry> map_entries;
  bool has_debug_info_entry = false;
  uint32_t debug_info_entry_off = 0;
  bool has_ann_dir_entry = false;
  uint32_t ann_dir_entry_off = 0;
  {
    if (map_off + 4 > b.size()) return fail(86, "map_list 截断");
    uint32_t count = rd32(b, map_off);
    if (count == 0 || count > 64) return fail(87, "map_list 条目数非法");
    if (map_off + 4 + count * 12 > b.size()) {
      return fail(88, "map_list 超出文件");
    }
    std::set<uint16_t> seen_types;
    bool has_map_list = false;
    bool has_header = false;
    uint32_t prev_off = 0;
    uint32_t prev_end = 0;
    for (uint32_t i = 0; i < count; ++i) {
      size_t e = map_off + 4 + i * 12;
      uint16_t type = rd16(b, e);
      uint32_t size = rd32(b, e + 4);
      uint32_t off = rd32(b, e + 8);
      if (!seen_types.insert(type).second) {
        return fail(89, "map_list 类型重复");
      }
      map_entries.push_back({type, size, off});
      if (off < prev_off) return fail(90, "map_list 未按偏移排序");
      // G14 九类才须 4 字节对齐：string/type/proto/field/method/
      // class_def（0x0001–0x0006）、type_list（0x1001）、code（0x2001）、
      // annotations_directory（0x2006）。string_data（0x2002）、
      // class_data（0x2000）、debug_info（0x2003）不在内（W0 实测）。
      // 0x2004 是 annotation_item、0x1003 是 annotation_set_item，
      // 两者皆存在且亦不须对齐（D-INT-48：此处旧注释称 0x2007 是
      // annotation_set_item 是错的——W5 的一次错误“订正”把错值写进
      // 注释，发射器与校验器共用同一张错表，主机全绿、ART 拒载；
      // 0x2007 在 DEX 规范里不存在，0x2005 是 encoded_array；
      // 独立证据见 dex_emit.cpp kMapAnnotationSetItem 处注释）。
      bool needs_align =
          (type >= 0x0001 && type <= 0x0006) || type == 0x1001 ||
          type == 0x2001 || type == 0x2006;
      if (needs_align && off % 4 != 0) {
        return fail(110, "map_list 条目偏移未 4 字节对齐");
      }
      if (off >= b.size()) return fail(91, "map_list 条目偏移越界");
      if (type == 0x1000) {
        has_map_list = true;
        if (off != map_off || size != 1) return fail(92, "MAP_LIST 条目自指错误");
      }
      if (type == 0x0000) {
        has_header = true;
        if (off != 0 || size != 1) return fail(93, "HEADER 条目错误");
      }
      if (type == 0x2003) {
        has_debug_info_entry = true;
        debug_info_entry_off = off;
      }
      if (type == 0x2006) {
        has_ann_dir_entry = true;
        ann_dir_entry_off = off;
      }
      // 定长节跨度：与下一节起点比较，不重叠即可（允许对齐填充）。
      // TYPE_LIST 是变长节（4 + 2n 字节），不按定长算。
      static const std::map<uint16_t, uint32_t> kFixed = {
          {0x0000, 112}, {0x0001, 4}, {0x0002, 4}, {0x0003, 12},
          {0x0004, 8},   {0x0005, 8}, {0x0006, 32}, {0x0007, 4},
          {0x0008, 8},   {0x1000, 12},
      };
      auto it = kFixed.find(type);
      uint32_t span = 0;
      if (it != kFixed.end()) {
        span = size * it->second;
        if (off + span > b.size()) return fail(94, "map_list 定长节超出文件");
      }
      if (off < prev_end) return fail(95, "map_list 条目重叠");
      if (span > 0) prev_end = off + span;
      prev_off = off;
    }
    if (!has_map_list) return fail(96, "map_list 缺少自身条目");
    if (!has_header) return fail(97, "map_list 缺少 HEADER 条目");
  }
  // -- D-INT-36：map 条目与引用方的交叉一致性（ART 就是这么查的） --
  // debug_info 条目（0x2003）必须被某个 code_item.debug_info_off 引用；
  // 注解目录条目（0x2006）必须被某个 class_def.annotations_off 引用；
  // 反之 class_def 写了 annotations_off，map 里必须有 0x2006 条目。
  // 0x2003 与 0x2006 绝不能互换：上一轮发射器把 debug_info 登记成
  // 0x2006，ART 按注解目录解析 debug_info 字节，读出 field_idx
  // 0x0e060001（field_ids 只有 2 个）而报 Bad index for field
  // annotation，整包被拒。
  {
    std::set<uint32_t> debug_off_set(debug_offs.begin(), debug_offs.end());
    if (has_debug_info_entry &&
        debug_off_set.find(debug_info_entry_off) == debug_off_set.end()) {
      return fail(111, "map 里的 debug_info 条目未被任何 "
                       "code_item.debug_info_off 引用");
    }
    std::set<uint32_t> ann_off_set;
    for (uint32_t a : annotations_offs) {
      if (a != 0) ann_off_set.insert(a);
    }
    if (has_ann_dir_entry &&
        ann_off_set.find(ann_dir_entry_off) == ann_off_set.end()) {
      return fail(112, "map 里的 annotations_directory 条目未被任何 "
                       "class_def.annotations_off 引用");
    }
    if (!ann_off_set.empty() && !has_ann_dir_entry) {
      return fail(113, "class_def.annotations_off 非零但 map 里无 "
                       "annotations_directory 条目");
    }
    // annotations_directory 项逐项解析：field_idx/method_idx 对照
    // field_ids/method_ids 数量断言合法（ART 的同名检查）。
    auto hex_u32 = [](uint32_t v) {
      const char* digits = "0123456789abcdef";
      std::string s;
      if (v == 0) return std::string("0");
      while (v > 0) {
        s.push_back(digits[v & 0xF]);
        v >>= 4;
      }
      std::reverse(s.begin(), s.end());
      return s;
    };
    for (uint32_t dir_off : ann_off_set) {
      size_t pos = dir_off;
      auto need = [&](size_t n) { return pos + n <= b.size(); };
      if (!need(16)) return fail(114, "annotations_directory 头截断");
      uint32_t class_ann_off = rd32(b, pos);
      uint32_t fields_size = rd32(b, pos + 4);
      uint32_t methods_size = rd32(b, pos + 8);
      uint32_t params_size = rd32(b, pos + 12);
      (void)class_ann_off;
      pos += 16;
      for (uint32_t i = 0; i < fields_size; ++i) {
        if (!need(8)) return fail(114, "annotations_directory 字段表截断");
        uint32_t field_idx = rd32(b, pos);
        if (field_idx >= field_ids_size) {
          return fail(114, "Bad index for field annotation: " +
                               hex_u32(field_idx) + " >= " +
                               std::to_string(field_ids_size));
        }
        pos += 8;
      }
      for (uint32_t i = 0; i < methods_size; ++i) {
        if (!need(8)) return fail(114, "annotations_directory 方法表截断");
        uint32_t method_idx = rd32(b, pos);
        if (method_idx >= method_ids_size) {
          return fail(114, "Bad index for method annotation: " +
                               hex_u32(method_idx) + " >= " +
                               std::to_string(method_ids_size));
        }
        pos += 8;
      }
      for (uint32_t i = 0; i < params_size; ++i) {
        if (!need(8)) return fail(114, "annotations_directory 参数表截断");
        uint32_t method_idx = rd32(b, pos);
        if (method_idx >= method_ids_size) {
          return fail(114, "Bad index for parameter annotation: " +
                               hex_u32(method_idx) + " >= " +
                               std::to_string(method_ids_size));
        }
        pos += 8;
      }
    }
  }
  // encoded_value 跳过器（AOSP dex-format，D-INT-52 订正 D-INT-50
  // 的幻影表；校验项 132（注解）与 136（static_values）共用）：
  // 真实表：byte 0x00、short 0x02、char 0x03、int 0x04、long 0x06、
  // float 0x10、double 0x11、method_type 0x15、method_handle 0x16、
  // string 0x17、type 0x18、field 0x19、method 0x1a、enum 0x1b、
  // array 0x1c、annotation 0x1d、null 0x1e、boolean 0x1f。
  // value_arg = 后续 value 的字节数 - 1（array/annotation/null 除外：
  // array/annotation 的 arg 须为 0、其内容用 uleb128；null 无负载、
  // arg 须为 0；boolean 的值在 arg 里）。索引型（0x15–0x1b）的索引
  // 是 (arg+1) 字节小端整数，**不是** uleb128——实测 d8 DEX：
  // 字符串索引 34440 写成 `88 86` 两字节小端（head 0x37），uleb128
  // 会读成 `88 86 37` 三字节错值；D-INT-50 的跳过器正是把索引读成
  // uleb128。本文件独立拼写，不共用发射器的编码表（D-INT-30）。
  std::function<bool(size_t&)> skip_encoded_value =
      [&](size_t& pos) -> bool {
    if (pos >= b.size()) return false;
    uint8_t head = b[pos++];
    uint8_t type = head & 0x1F;
    uint8_t arg = (head >> 5) & 0x07;
    switch (type) {
      case 0x00: {  // byte：1 字节，arg 须为 0
        if (arg != 0) return false;
        if (pos + 1 > b.size()) return false;
        pos += 1;
        return true;
      }
      case 0x02: case 0x03: {  // short/char：1–2 字节
        if (arg > 1) return false;
        if (pos + arg + 1 > b.size()) return false;
        pos += arg + 1;
        return true;
      }
      case 0x04: case 0x10: {  // int/float：1–4 字节
        if (arg > 3) return false;
        if (pos + arg + 1 > b.size()) return false;
        pos += arg + 1;
        return true;
      }
      case 0x06: case 0x11: {  // long/double：1–8 字节
        if (arg > 7) return false;
        if (pos + arg + 1 > b.size()) return false;
        pos += arg + 1;
        return true;
      }
      case 0x15: case 0x16: case 0x17: case 0x18: case 0x19: case 0x1a:
      case 0x1b: {  // 索引型：(arg+1) 字节小端整数（不是 uleb128）
        if (arg > 3) return false;
        if (pos + arg + 1 > b.size()) return false;
        uint32_t idx = 0;
        for (uint8_t i = 0; i <= arg; ++i)
          idx |= static_cast<uint32_t>(b[pos + i]) << (8 * i);
        pos += arg + 1;
        // method_handle（0x16）的 method_handles 表无头计数，
        // 不在此核对索引范围（其余五种各核对所属表）。
        if (type == 0x15 && idx >= proto_ids_size) return false;
        if (type == 0x17 && idx >= string_ids_size) return false;
        if (type == 0x18 && idx >= type_ids_size) return false;
        if (type == 0x19 && idx >= field_ids_size) return false;
        if (type == 0x1a && idx >= method_ids_size) return false;
        if (type == 0x1b && idx >= field_ids_size) return false;
        return true;
      }
      case 0x1c: {  // array：uleb size + 元素
        if (arg != 0) return false;
        uint64_t n = 0;
        if (!read_uleb(b, pos, n)) return false;
        for (uint64_t i = 0; i < n; ++i)
          if (!skip_encoded_value(pos)) return false;
        return true;
      }
      case 0x1d: {  // annotation：type_idx + size + 元素（uleb）
        if (arg != 0) return false;
        uint64_t t = 0, n = 0;
        if (!read_uleb(b, pos, t) || !read_uleb(b, pos, n)) return false;
        if (t >= type_ids_size) return false;
        for (uint64_t i = 0; i < n; ++i) {
          uint64_t name = 0;
          if (!read_uleb(b, pos, name)) return false;
          if (name >= string_ids_size) return false;
          if (!skip_encoded_value(pos)) return false;
        }
        return true;
      }
      case 0x1e:  // null：无负载，arg 须为 0
        return arg == 0;
      case 0x1f:  // boolean：无负载，值在 arg
        return arg <= 1;
      default:
        return false;
    }
  };
  // -- 第 3 段 W5，校验项 132：注解深层有效性。114 只断言目录头与
  // 索引范围；此处沿目录 → 集 → 项 → encoded_annotation 逐层解析：
  // 可见性字节 ∈ {0,1,2}、type_idx 合法、encoded_value 按规范跳过
  // 并核对其中引用的 string/type/field/method/proto 索引；有注解
  // 时 map 里须有 0x2004（首项偏移）与 0x1003（首集偏移）条目
  // （D-INT-48：旧码 0x2007 是错值）。
  {
    // D-INT-86：连续走段断言。map 只登记每段的首偏移与项数，
    // libdexfile/ART 按“首偏移 + 项数”连续走段算段尾（D-INT-37
    // 同款谓词）；只按引用走目录→集→项认不出交错排布——
    // 旧发射器按方法交错排布集与项时，引用走法全绿、
    // dexdump 连续走段却报 "List too large for annotation_set_item"。
    // 故此处另按 map 首偏移连续走 0x1003 与 0x2004 两段，
    // 走出的偏移集合须与目录引用出的集合逐项相等。
    std::set<uint32_t> ref_set_offs, ref_item_offs;
    auto check_ann_set = [&](uint32_t set_off, uint32_t& first_item_off,
                             bool& any_item) {
      if (set_off == 0 || set_off + 4 > b.size()) return false;
      uint32_t size = rd32(b, set_off);
      if (set_off + 4 + size * 4 > b.size()) return false;
      for (uint32_t j = 0; j < size; ++j) {
        uint32_t item_off = rd32(b, set_off + 4 + j * 4);
        if (item_off == 0 || item_off >= b.size()) return false;
        if (!any_item || item_off < first_item_off) first_item_off = item_off;
        any_item = true;
        ref_item_offs.insert(item_off);
        uint8_t vis = b[item_off];
        if (vis > 2) return false;
        size_t pos = item_off + 1;
        uint64_t type_idx = 0;
        if (!read_uleb(b, pos, type_idx)) return false;
        if (type_idx >= type_ids_size) return false;
        uint64_t ann_size = 0;
        if (!read_uleb(b, pos, ann_size)) return false;
        for (uint64_t i = 0; i < ann_size; ++i) {
          uint64_t name_idx = 0;
          if (!read_uleb(b, pos, name_idx)) return false;
          if (name_idx >= string_ids_size) return false;
          if (!skip_encoded_value(pos)) return false;
        }
      }
      return true;
    };
    std::set<uint32_t> dir_set;
    for (uint32_t a : annotations_offs)
      if (a != 0) dir_set.insert(a);
    bool any_item = false, any_set = false;
    uint32_t first_item_off = 0, first_set_off = 0;
    for (uint32_t dir_off : dir_set) {
      size_t pos = dir_off;
      if (pos + 16 > b.size()) return fail(132, "annotations_directory 头截断");
      uint32_t fields_size = rd32(b, pos + 4);
      uint32_t methods_size = rd32(b, pos + 8);
      uint32_t params_size = rd32(b, pos + 12);
      pos += 16;
      auto walk = [&](uint32_t count) {
        for (uint32_t i = 0; i < count; ++i) {
          if (pos + 8 > b.size()) return false;
          pos += 4;  // 索引已由 114 断言合法
          uint32_t set_off = rd32(b, pos);
          pos += 4;
          // 集偏移为 0 即该字段/方法无注解（规范允许；旧测试的
          // craft_ann_dir_dex 正是此形态）——不校验、不计入 map 核对。
          if (set_off == 0) continue;
          if (!any_set || set_off < first_set_off) first_set_off = set_off;
          any_set = true;
          ref_set_offs.insert(set_off);
          if (!check_ann_set(set_off, first_item_off, any_item))
            return false;
        }
        return true;
      };
      if (!walk(fields_size) || !walk(methods_size) || !walk(params_size))
        return fail(132, "注解集/项解析失败");
    }
    auto find_map = [&](uint16_t want) -> const MapEntry* {
      for (const auto& e : map_entries)
        if (e.type == want) return &e;
      return nullptr;
    };
    if (any_item) {
      const MapEntry* e = find_map(0x2004);
      if (e == nullptr || e->off != first_item_off)
        return fail(132, "map 缺少 annotation_item 条目或首偏移不符");
    }
    if (any_set) {
      const MapEntry* e = find_map(0x1003);
      if (e == nullptr || e->off != first_set_off)
        return fail(132, "map 缺少 annotation_set_item 条目或首偏移不符");
    }
    // D-INT-86 连续走段：按 map 首偏移 + 项数连续走两段，
    // 走出的偏移集合须与目录引用出的集合相等；交错排布时
    // 第二集落在项字节上、读出的 size 是垃圾大数，走段即越界。
    if (any_set) {
      const MapEntry* e = find_map(0x1003);  // 已在上文断言非空
      std::set<uint32_t> walked;
      size_t pos = e->off;
      for (uint32_t i = 0; i < e->size; ++i) {
        if (pos + 4 > b.size())
          return fail(132, "annotation_set_item 段连续走段截断");
        uint32_t n = rd32(b, pos);
        if (n == 0 || n > 100000 || pos + 4 + n * 4 > b.size())
          return fail(132, "annotation_set_item 集大小非法（连续走段）");
        walked.insert(static_cast<uint32_t>(pos));
        pos += 4 + n * 4;
      }
      if (walked != ref_set_offs)
        return fail(132, "annotation_set_item 段不连续（map 走段与目录引用不一致）");
    }
    if (any_item) {
      const MapEntry* e = find_map(0x2004);  // 已在上文断言非空
      std::set<uint32_t> walked;
      size_t pos = e->off;
      for (uint32_t i = 0; i < e->size; ++i) {
        if (pos + 1 > b.size())
          return fail(132, "annotation_item 段连续走段截断");
        uint8_t vis = b[pos];
        if (vis > 2)
          return fail(132, "annotation_item 可见性非法（连续走段）");
        size_t p = pos + 1;
        uint64_t type_idx = 0;
        if (!read_uleb(b, p, type_idx) || type_idx >= type_ids_size)
          return fail(132, "annotation_item type_idx 非法（连续走段）");
        uint64_t ann_size = 0;
        if (!read_uleb(b, p, ann_size))
          return fail(132, "annotation_item 大小解码失败（连续走段）");
        for (uint64_t k = 0; k < ann_size; ++k) {
          uint64_t name_idx = 0;
          if (!read_uleb(b, p, name_idx) || name_idx >= string_ids_size)
            return fail(132, "annotation_item 元素名非法（连续走段）");
          if (!skip_encoded_value(p))
            return fail(132, "annotation_item 元素跳过失败（连续走段）");
        }
        walked.insert(static_cast<uint32_t>(pos));
        pos = p;
      }
      if (walked != ref_item_offs)
        return fail(132, "annotation_item 段不连续（map 走段与目录引用不一致）");
    }
  }
  // -- 第 3 段 W5，校验项 133：合成命名形态。定义类中含 '$' 的类名
  // 末段须为 "$Code"（持有类）或 "$<数字>"（合成内部类）；定义方法
  // 中含 '$' 的方法名须为 "$code$<数字>" 或 "<名>$td"（D-INT-80：
  // Activity 模式下改名让位的用户体）。第 3 段 W8：R$<白名单
  // 类型>（R 类内部类形态，与发射器自验项 64 同款放行）亦合法。
  // 只查定义类/定义方法：平台类型（如 TextToSpeech$OnInitListener）
  // 在类型表里同样含 '$'，但不是本文件定义的类，不得误判。
  {
    auto is_digits = [](const std::string& s) {
      if (s.empty()) return false;
      for (char c : s)
        if (c < '0' || c > '9') return false;
      return true;
    };
    for (const ClassInfo& ci : classes) {
      std::string desc = type_desc(ci.class_idx);
      if (desc.size() < 2 || desc.front() != 'L' || desc.back() != ';')
        continue;
      std::string bin = desc.substr(1, desc.size() - 2);
      size_t slash = bin.rfind('/');
      std::string last =
          slash == std::string::npos ? bin : bin.substr(slash + 1);
      size_t dollar = last.rfind('$');
      if (dollar == std::string::npos) continue;
      std::string tail = last.substr(dollar + 1);
      if (tail != "Code" && !is_digits(tail)) {
        std::string head = last.substr(0, dollar);
        if (head != "R" || !IsResourceType(tail))
          return fail(133, "类名含 $ 但不是 $Code/$<数字>/R$<资源类型> 形态：" +
                               bin);
      }
    }
    for (const std::string& n : defined_method_names) {
      if (n.find('$') == std::string::npos) continue;
      // D-INT-80: "<名>$td" 亦合法——Activity 模式下改名让位的用户体
      // （与发射器自验项 64 同款放行）。
      bool is_code = n.rfind("$code$", 0) == 0 && is_digits(n.substr(6));
      bool is_td =
          n.size() > 3 && n.compare(n.size() - 3, 3, "$td") == 0;
      if (!is_code && !is_td) {
        return fail(133, "方法名含 $ 但不是 $code$<数字>/$td 形态：" + n);
      }
    }
  }
  // -- D-INT-37：顺序走的段（debug_info / class_data / type_list） --
  // ART 的 CheckMap 按顺序逐项解析这些段算段尾（与 105 的 string_data
  // 同理）：项间填充会把解析带偏。D-INT-34 的逐项 align4 在 debug_info
  // 项间塞 0x00 填充，ART 走偏后段尾 1375 超过 map_list 开头 1364 而报
  // "Section overlap or out-of-order map: 55f, 554"（已用规范操作码表
  // 逐字节复算验证，走偏终点与 ART 报错逐字节吻合）。断言用 ART 的原
  // 谓词：逐项解析后 walked_end <= 下一段开头、且间隙全为零——d8 实
  // 测 debug_info 段尾与下一段之间有 2 字节零填充，ART 照样放过，故
  // 不做等式断言（D-INT-34 教训：校验器不得比 ART 更严）。
  // type_list 例外：d8 实测逐项 4 字节对齐（ART 按偏移访问，不顺序
  // 走），此处断言逐项对齐而非连续（与 106/107 同源）。
  {
    auto hex_u32 = [](uint32_t v) {
      const char* digits = "0123456789abcdef";
      std::string s;
      if (v == 0) return std::string("0");
      while (v > 0) {
        s.push_back(digits[v & 0xF]);
        v >>= 4;
      }
      std::reverse(s.begin(), s.end());
      return s;
    };
    auto find_entry = [&](uint16_t want) -> const MapEntry* {
      for (const auto& e : map_entries) {
        if (e.type == want) return &e;
      }
      return nullptr;
    };
    auto next_off_after = [&](uint32_t off) -> uint32_t {
      uint32_t next = static_cast<uint32_t>(b.size());
      for (const auto& e : map_entries) {
        if (e.off > off && e.off < next) next = e.off;
      }
      return next;
    };
    auto gap_all_zero = [&](size_t begin, size_t end) {
      for (size_t i = begin; i < end; ++i) {
        if (b[i] != 0) return false;
      }
      return true;
    };
    // 按 Dalvik 规范解析一个 debug_info 项（本函数独立拼写操作码表，
    // 与 dex_debug.* 的发射表、既有逐项解码的表互不共用，D-INT-30；
    // 注意规范值：0x06 DBG_RESTART_LOCAL 带 1 个 uleb 操作数，
    // 0x07 SET_PROLOGUE_END、0x08 SET_EPILOGUE_BEGIN 无操作数，
    // 0x09 SET_FILE 带 1 个 uleb 操作数，0x0a..0xff 为特殊操作码）。
    auto parse_debug_info_item = [&](size_t pos, size_t& end) {
      uint64_t line_start = 0, params_size = 0;
      if (!read_uleb(b, pos, line_start) ||
          !read_uleb(b, pos, params_size)) {
        return false;
      }
      for (uint64_t i = 0; i < params_size; ++i) {
        uint64_t t = 0;
        if (!read_uleb(b, pos, t)) return false;
      }
      while (pos < b.size()) {
        uint8_t op = b[pos++];
        if (op == 0x00) {  // DBG_END_SEQUENCE
          end = pos;
          return true;
        } else if (op == 0x01) {  // DBG_ADVANCE_PC
          uint64_t v = 0;
          if (!read_uleb(b, pos, v)) return false;
        } else if (op == 0x02) {  // DBG_ADVANCE_LINE
          int64_t v = 0;
          if (!read_sleb(b, pos, v)) return false;
        } else if (op == 0x03) {  // DBG_START_LOCAL
          uint64_t a = 0, c = 0, d = 0;
          if (!read_uleb(b, pos, a) || !read_uleb(b, pos, c) ||
              !read_uleb(b, pos, d)) {
            return false;
          }
        } else if (op == 0x04) {  // DBG_START_LOCAL_EXTENDED
          uint64_t a = 0, c = 0, d = 0, e = 0;
          if (!read_uleb(b, pos, a) || !read_uleb(b, pos, c) ||
              !read_uleb(b, pos, d) || !read_uleb(b, pos, e)) {
            return false;
          }
        } else if (op == 0x05 || op == 0x06) {  // END_LOCAL / RESTART_LOCAL
          uint64_t a = 0;
          if (!read_uleb(b, pos, a)) return false;
        } else if (op == 0x07 || op == 0x08) {  // PROLOGUE_END / EPILOGUE_BEGIN
          // 无操作数。
        } else if (op == 0x09) {  // DBG_SET_FILE
          uint64_t a = 0;
          if (!read_uleb(b, pos, a)) return false;
        } else {  // 特殊操作码 0x0a..0xff：无操作数。
        }
      }
      return false;  // 走到文件尾仍无 DBG_END_SEQUENCE。
    };
    // 解析一个 class_data 项（4 个 uleb 计数 + 字段 + 方法）。
    auto parse_class_data_item = [&](size_t pos, size_t& end) {
      uint64_t static_fields = 0, instance_fields = 0, direct = 0, virt = 0;
      if (!read_uleb(b, pos, static_fields) ||
          !read_uleb(b, pos, instance_fields) ||
          !read_uleb(b, pos, direct) || !read_uleb(b, pos, virt)) {
        return false;
      }
      uint64_t fields = static_fields + instance_fields;
      uint64_t methods = direct + virt;
      // 第 3 段 W11：单类字段/方法数上限与 id 表一致取 65536（发射器
      // kMaxRefCount）；65535 会拒发射器合法产出的 65536 字段类。
      if (fields > 65536 || methods > 65536) return false;
      for (uint64_t i = 0; i < fields; ++i) {
        uint64_t a = 0, c = 0;
        if (!read_uleb(b, pos, a) || !read_uleb(b, pos, c)) return false;
      }
      for (uint64_t i = 0; i < methods; ++i) {
        uint64_t a = 0, c = 0, d = 0;
        if (!read_uleb(b, pos, a) || !read_uleb(b, pos, c) ||
            !read_uleb(b, pos, d)) {
          return false;
        }
      }
      end = pos;
      return true;
    };
    // 115：debug_info 逐项连续——像 ART 的 CheckMap 那样从段首起逐项
    // 解析，下一项紧接上一项的 DBG_END_SEQUENCE 之后（顺序走本身就
    // 是该断言：项间填充会把解析带偏，段尾随之走偏）。段尾断言用 ART
    // 的原谓词（见本块头注释）。
    if (const MapEntry* de = find_entry(0x2003)) {
      size_t pos = de->off;
      for (uint32_t k = 0; k < de->size; ++k) {
        size_t end = 0;
        if (!parse_debug_info_item(pos, end)) {
          return fail(115, "debug_info 项解析失败（D-INT-37）");
        }
        pos = end;
      }
      uint32_t next = next_off_after(de->off);
      if (pos > next) {
        return fail(115, "Section overlap or out-of-order map: " +
                             hex_u32(static_cast<uint32_t>(pos)) + ", " +
                             hex_u32(next));
      }
      if (!gap_all_zero(pos, next)) {
        return fail(115, "debug_info 段尾与下一段之间有非零字节（D-INT-37）");
      }
    }
    // 116：class_data 逐项连续——从首个 class_def.class_data_off 起
    // 逐项解析（不用 map 登记的偏移：test_misaligned_sections 把 map
    // 里的 class_data 偏移 +1 后仍须放过，W0 实测 class_data 不在
    // G14 内）。段尾断言同 115。
    if (const MapEntry* ce = find_entry(0x2000)) {
      uint32_t start = ce->off;
      for (const auto& ci : classes) {
        if (ci.class_data_off != 0 && ci.class_data_off < start) {
          start = ci.class_data_off;
        }
      }
      size_t pos = start;
      for (uint32_t k = 0; k < ce->size; ++k) {
        size_t end = 0;
        if (!parse_class_data_item(pos, end)) {
          return fail(116, "class_data 项解析失败（D-INT-37）");
        }
        pos = end;
      }
      uint32_t next = next_off_after(ce->off);
      if (pos > next) {
        return fail(116, "Section overlap or out-of-order map: " +
                             hex_u32(static_cast<uint32_t>(pos)) + ", " +
                             hex_u32(next));
      }
      if (!gap_all_zero(pos, next)) {
        return fail(116, "class_data 段尾与下一段之间有非零字节（D-INT-37）");
      }
    }
    // 117：type_list 逐项 4 字节对齐（d8 实测；ART 按偏移访问，不顺序
    // 走，故不断言连续）。从 map 登记处起步，逐项 align4 前进。
    if (const MapEntry* te = find_entry(0x1001)) {
      size_t pos = te->off;
      for (uint32_t k = 0; k < te->size; ++k) {
        if (pos % 4 != 0) {
          return fail(117, "type_list 项偏移未 4 字节对齐（D-INT-37）");
        }
        if (pos + 4 > b.size()) return fail(117, "type_list 项截断");
        uint32_t cnt = rd32(b, pos);
        if (cnt > 65535) return fail(117, "type_list 项大小非法");
        pos += 4 + static_cast<size_t>(cnt) * 2;
        pos = (pos + 3) & ~static_cast<size_t>(3);
        if (pos > b.size()) return fail(117, "type_list 项超出文件");
      }
      uint32_t next = next_off_after(te->off);
      if (pos > next) {
        return fail(117, "Section overlap or out-of-order map: " +
                             hex_u32(static_cast<uint32_t>(pos)) + ", " +
                             hex_u32(next));
      }
      if (!gap_all_zero(pos, next)) {
        return fail(117, "type_list 段尾与下一段之间有非零字节（D-INT-37）");
      }
    }
  }
  // -- D-INT-50 立项、D-INT-52 订正，校验项 136：static_values 深层
  // 有效性。D-INT-50 的诊断（数组标签 0x1c 非法）是错的：0x1c 是合法
  // 的数组类型码，ART 拒的是静态初值取数组本身（CheckStaticFieldTypes
  // 无 kArray 分支）。逐 class_def：static_values_off（+28）非 0 时
  // 须为 encoded_array，元素数须等于该类 class_data 里的静态字段数，
  // 每个 encoded_value 须用上面与 132 共用的 skipper（真实 AOSP 表）
  // 完整跳过、其中引用的索引须在表内；另按 ART 的 CheckStaticFieldTypes
  // 逐字段核对初值类型与字段类型（首字符）：primitive 字段须取完全匹
  // 配的类型码（Z<-0x1f、B<-0x00、S<-0x02、C<-0x03、I<-0x04、J<-0x06、
  // F<-0x10、D<-0x11），引用/数组型字段只许 null/string/type
  // （0x1e/0x17/0x18），array/annotation/field/method/enum/
  // method_type/method_handle 作静态初值一律拒。
  // off == 0 不拒（规范允许：无初值，d8 在无常量时即置 0）。
  {
    for (uint32_t i = 0; i < class_defs_size; ++i) {
      size_t base = class_defs_off + i * 32;
      uint32_t class_data_off = rd32(b, base + 24);
      uint32_t static_values_off = rd32(b, base + 28);
      if (static_values_off == 0) continue;
      if (class_data_off == 0)
        return fail(136, "static_values 非空但类无 class_data");
      if (static_values_off >= b.size())
        return fail(136, "static_values 偏移超出文件");
      size_t pos = class_data_off;
      uint64_t static_fields = 0, instance_fields = 0, direct = 0, virt = 0;
      if (!read_uleb(b, pos, static_fields) ||
          !read_uleb(b, pos, instance_fields) ||
          !read_uleb(b, pos, direct) || !read_uleb(b, pos, virt))
        return fail(136, "static_values 对应 class_data 计数截断");
      // 静态字段的类型首字符（field_idx 差量累计 → field_ids →
      // type_idx → 描述符），供下面的 ART 字段类型核对用。
      std::vector<char> static_field_types;
      {
        uint32_t fidx = 0;
        for (uint64_t k = 0; k < static_fields; ++k) {
          uint64_t diff = 0, acc = 0;
          if (!read_uleb(b, pos, diff) || !read_uleb(b, pos, acc))
            return fail(136, "static_values 对应 class_data 字段截断");
          fidx += static_cast<uint32_t>(diff);
          if (fidx >= field_ids_size)
            return fail(136, "static_values 对应字段索引越界");
          uint16_t tidx = rd16(b, field_ids_off + fidx * 8 + 2);
          std::string desc = type_desc(tidx);
          static_field_types.push_back(desc.empty() ? '\0' : desc[0]);
        }
      }
      size_t spos = static_values_off;
      uint64_t count = 0;
      if (!read_uleb(b, spos, count))
        return fail(136, "static_values 元素数截断");
      if (count != static_fields)
        return fail(136, "static_values 元素数与静态字段数不符");
      for (uint64_t j = 0; j < count; ++j) {
        if (spos >= b.size())
          return fail(136, "static_values 元素截断");
        uint8_t vtype = b[spos] & 0x1F;
        if (!skip_encoded_value(spos))
          return fail(136, "static_values 含非法 encoded_value（D-INT-52："
                           "数组须为 0x1c、null 须为 0x1e）");
        char ftype = static_field_types[static_cast<size_t>(j)];
        bool type_ok = false;
        switch (vtype) {
          case 0x1f: type_ok = (ftype == 'Z'); break;
          case 0x00: type_ok = (ftype == 'B'); break;
          case 0x02: type_ok = (ftype == 'S'); break;
          case 0x03: type_ok = (ftype == 'C'); break;
          case 0x04: type_ok = (ftype == 'I'); break;
          case 0x06: type_ok = (ftype == 'J'); break;
          case 0x10: type_ok = (ftype == 'F'); break;
          case 0x11: type_ok = (ftype == 'D'); break;
          case 0x1e: case 0x17: case 0x18:
            type_ok = (ftype == 'L' || ftype == '[');
            break;
          default: type_ok = false; break;  // 0x1c/0x1d/0x19/0x1a/
                                             // 0x1b/0x15/0x16 一律拒
        }
        if (!type_ok)
          return fail(136, "static_values 初值类型与字段类型不符（ART "
                           "CheckStaticFieldTypes：数组/注解/字段/方法/"
                           "枚举/method_type/method_handle 不可作静态初值，"
                           "null 只许用于引用/数组型字段）");
      }
    }
  }
  return true;
}

}  // namespace tiedirect
