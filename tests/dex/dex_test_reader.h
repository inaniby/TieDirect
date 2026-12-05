// 测试用迷你 DEX 读取器（仅 tests/dex 用，与生产代码无关）。
// 解析 string/method/proto/class_defs/class_data/code_item，供断言
// opcode 字节、debug_info_off 与 proto 返回类型。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace dextest {

inline uint16_t rd16(const std::vector<uint8_t>& b, size_t off) {
  return static_cast<uint16_t>(b[off] | (b[off + 1] << 8));
}
inline uint32_t rd32(const std::vector<uint8_t>& b, size_t off) {
  return static_cast<uint32_t>(b[off]) | (static_cast<uint32_t>(b[off + 1]) << 8) |
         (static_cast<uint32_t>(b[off + 2]) << 16) |
         (static_cast<uint32_t>(b[off + 3]) << 24);
}
inline void wr32(std::vector<uint8_t>& b, size_t off, uint32_t v) {
  b[off] = static_cast<uint8_t>(v & 0xFF);
  b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
  b[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
  b[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}
inline void wr16(std::vector<uint8_t>& b, size_t off, uint16_t v) {
  b[off] = static_cast<uint8_t>(v & 0xFF);
  b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}
inline bool read_uleb(const std::vector<uint8_t>& b, size_t& pos, uint64_t& v) {
  v = 0;
  unsigned shift = 0;
  while (pos < b.size()) {
    uint8_t byte = b[pos++];
    v |= static_cast<uint64_t>(byte & 0x7F) << shift;
    if ((byte & 0x80) == 0) return true;
    shift += 7;
    if (shift >= 70) return false;
  }
  return false;
}

struct TestMethod {
  std::string class_desc;
  std::string name;
  std::string descriptor;  // "(params)ret"
  std::string ret_type;
  std::vector<uint16_t> code;
  uint32_t code_off = 0;
  uint32_t debug_off = 0;
  uint16_t registers = 0;
};

// 解析 DEX，返回全部有 code 与无 code 的方法（按 class_data 顺序）。
inline std::vector<TestMethod> parse_methods(const std::vector<uint8_t>& b) {
  std::vector<TestMethod> out;
  if (b.size() < 112) return out;
  uint32_t string_ids_size = rd32(b, 56);
  uint32_t string_ids_off = rd32(b, 60);
  uint32_t type_ids_size = rd32(b, 64);
  uint32_t type_ids_off = rd32(b, 68);
  uint32_t proto_ids_size = rd32(b, 72);
  uint32_t proto_ids_off = rd32(b, 76);
  uint32_t method_ids_size = rd32(b, 88);
  uint32_t method_ids_off = rd32(b, 92);
  uint32_t class_defs_size = rd32(b, 96);
  uint32_t class_defs_off = rd32(b, 100);
  auto str = [&](uint32_t idx) {
    uint32_t sdo = rd32(b, string_ids_off + idx * 4);
    size_t pos = sdo;
    uint64_t n = 0;
    read_uleb(b, pos, n);
    std::string s;
    while (pos < b.size() && b[pos] != 0) s.push_back(static_cast<char>(b[pos++]));
    return s;
  };
  auto type_desc = [&](uint32_t idx) {
    uint32_t sidx = rd32(b, type_ids_off + idx * 4);
    return str(sidx);
  };
  struct ProtoInfo {
    std::string ret;
    std::vector<std::string> params;
  };
  std::vector<ProtoInfo> protos(proto_ids_size);
  for (uint32_t i = 0; i < proto_ids_size; ++i) {
    size_t base = proto_ids_off + i * 12;
    protos[i].ret = type_desc(rd32(b, base + 4));
    uint32_t poff = rd32(b, base + 8);
    if (poff != 0) {
      uint32_t n = rd32(b, poff);
      for (uint32_t j = 0; j < n; ++j) {
        protos[i].params.push_back(type_desc(rd16(b, poff + 4 + j * 2)));
      }
    }
  }
  auto proto_desc = [&](uint32_t idx) {
    std::string d = "(";
    for (const auto& p : protos[idx].params) d += p;
    d += ")";
    d += protos[idx].ret;
    return d;
  };
  (void)string_ids_size;
  (void)type_ids_size;
  for (uint32_t ci = 0; ci < class_defs_size; ++ci) {
    size_t base = class_defs_off + ci * 32;
    uint32_t class_idx = rd32(b, base);
    std::string class_desc = type_desc(class_idx);
    size_t pos = rd32(b, base + 24);
    uint64_t nsf = 0, nif = 0, ndm = 0, nvm = 0;
    read_uleb(b, pos, nsf);
    read_uleb(b, pos, nif);
    read_uleb(b, pos, ndm);
    read_uleb(b, pos, nvm);
    auto skip_fields = [&](uint64_t count) {
      for (uint64_t j = 0; j < count; ++j) {
        uint64_t d = 0, a = 0;
        read_uleb(b, pos, d);
        read_uleb(b, pos, a);
      }
    };
    skip_fields(nsf);
    skip_fields(nif);
    auto read_methods = [&](uint64_t count) {
      uint64_t prev = 0;
      for (uint64_t j = 0; j < count; ++j) {
        uint64_t diff = 0, access = 0, code_off = 0;
        read_uleb(b, pos, diff);
        read_uleb(b, pos, access);
        read_uleb(b, pos, code_off);
        prev += diff;
        (void)access;
        size_t mbase = method_ids_off + prev * 8;
        uint16_t mcls = rd16(b, mbase);
        uint16_t mproto = rd16(b, mbase + 2);
        uint32_t mname = rd32(b, mbase + 4);
        TestMethod tm;
        tm.class_desc = type_desc(mcls);
        tm.name = str(mname);
        tm.descriptor = proto_desc(mproto);
        tm.ret_type = protos[mproto].ret;
        tm.code_off = static_cast<uint32_t>(code_off);
        if (code_off != 0) {
          size_t cbase = code_off;
          tm.registers = rd16(b, cbase);
          tm.debug_off = rd32(b, cbase + 8);
          uint32_t n = rd32(b, cbase + 12);
          for (uint32_t k = 0; k < n; ++k) {
            tm.code.push_back(rd16(b, cbase + 16 + k * 2));
          }
        }
        out.push_back(tm);
      }
    };
    read_methods(ndm);
    read_methods(nvm);
  }
  (void)method_ids_size;
  return out;
}

}  // namespace dextest
