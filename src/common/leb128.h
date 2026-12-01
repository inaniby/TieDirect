#pragma once

// LEB128 编解码（DEX 与 DWARF 共用，设计 §1.2.1）。纯头文件实现。
// uleb128p1：编码 value+1（-1 编为 0），用于“可为 -1 的索引”。

#include <cstddef>
#include <cstdint>
#include <vector>

namespace tiedirect {

inline void append_uleb128(std::vector<uint8_t>& out, uint64_t value) {
  do {
    uint8_t byte = static_cast<uint8_t>(value & 0x7F);
    value >>= 7;
    if (value != 0) byte = static_cast<uint8_t>(byte | 0x80);
    out.push_back(byte);
  } while (value != 0);
}

inline void append_sleb128(std::vector<uint8_t>& out, int64_t value) {
  bool more = true;
  while (more) {
    uint8_t byte = static_cast<uint8_t>(value & 0x7F);
    value >>= 7;  // 算术右移：保留符号位
    if ((value == 0 && (byte & 0x40) == 0) || (value == -1 && (byte & 0x40) != 0)) {
      more = false;
    } else {
      byte = static_cast<uint8_t>(byte | 0x80);
    }
    out.push_back(byte);
  }
}

inline void append_uleb128p1(std::vector<uint8_t>& out, int64_t value) {
  // value == -1 时编为 0；其余编为 value + 1。
  append_uleb128(out, static_cast<uint64_t>(value + 1));
}

inline bool decode_uleb128(const uint8_t* data, size_t size, uint64_t& value,
                           size_t& bytes_read) {
  value = 0;
  bytes_read = 0;
  unsigned shift = 0;
  while (bytes_read < size) {
    uint8_t byte = data[bytes_read];
    ++bytes_read;
    if (shift >= 64 && (byte & 0x7F) != 0) return false;  // 溢出
    value |= static_cast<uint64_t>(byte & 0x7F) << shift;
    if ((byte & 0x80) == 0) return true;
    shift += 7;
    if (shift >= 70) return false;  // 过长编码
  }
  return false;  // 截断
}

inline bool decode_sleb128(const uint8_t* data, size_t size, int64_t& value,
                           size_t& bytes_read) {
  value = 0;
  bytes_read = 0;
  unsigned shift = 0;
  uint8_t byte = 0;
  while (bytes_read < size) {
    byte = data[bytes_read];
    ++bytes_read;
    if (shift >= 64 && (byte & 0x7F) != 0 && (byte & 0x7F) != 0x7F) return false;
    value |= static_cast<int64_t>(byte & 0x7F) << shift;
    shift += 7;
    if ((byte & 0x80) == 0) {
      if (shift < 64 && (byte & 0x40) != 0) {
        // 符号扩展：用无符号运算构造掩码再转回有符号，避免负数左移。
        value |= static_cast<int64_t>(~static_cast<uint64_t>(0) << shift);
      }
      return true;
    }
    if (shift >= 70) return false;
  }
  return false;
}

inline bool decode_uleb128p1(const uint8_t* data, size_t size, int64_t& value,
                             size_t& bytes_read) {
  uint64_t raw = 0;
  if (!decode_uleb128(data, size, raw, bytes_read)) return false;
  value = static_cast<int64_t>(raw) - 1;
  return true;
}

}  // namespace tiedirect
