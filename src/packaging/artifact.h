// Product shapes (design §1.2.11 + task spec). This header is the
// canonical home of ObjectFile (design §1.2.7's shape, kept here so the
// backend and packaging agree on one type; the backend route should
// include this header rather than redefining ObjectFile).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tiedirect {

struct ObjectFile {
  std::vector<uint8_t> bytes;
  std::vector<std::string> exported_symbols;
};

struct SharedLibrary {
  std::vector<uint8_t> bytes;
};

struct DexFile {
  std::vector<uint8_t> bytes;
  uint32_t method_ref_count = 0;
  uint32_t field_ref_count = 0;
};

struct ApkFile {
  std::vector<uint8_t> bytes;
  std::string sha256;  // hex of bytes
};

}  // namespace tiedirect
