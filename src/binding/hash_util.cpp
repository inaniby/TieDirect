// SHA-256 (FIPS 180-4) and CRC-32/IEEE, written from the standards.
// No external crypto library (design A-N24).
#include "binding/hash_util.h"

#include <array>

namespace tiedirect {
namespace binding_detail {

uint32_t Crc32Ieee(const uint8_t* data, size_t len) {
  static const std::array<uint32_t, 256> kTable = [] {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k)
        c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
      t[i] = c;
    }
    return t;
  }();
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; ++i)
    crc = kTable[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
  return crc ^ 0xFFFFFFFFu;
}

}  // namespace binding_detail
}  // namespace tiedirect
