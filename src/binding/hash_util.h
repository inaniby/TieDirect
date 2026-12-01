// Internal hashing helpers for src/binding/ (not part of the public API).
//
// NOTE: SHA-256 lives in common/crypto.h (tiedirect::sha256_hex) and is
// used directly. Only CRC-32/IEEE stays here: common has no CRC-32 yet
// (see DEVIATIONS.md D-C4); when W1 adds it, delete this pair and switch
// zip_reader.cpp / zip_writer.cpp to the common function.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tiedirect {
namespace binding_detail {

// CRC-32/IEEE (poly 0xEDB88320), as stored in ZIP entries.
uint32_t Crc32Ieee(const uint8_t* data, size_t len);
inline uint32_t Crc32Ieee(const std::vector<uint8_t>& data) {
  return Crc32Ieee(data.data(), data.size());
}

}  // namespace binding_detail
}  // namespace tiedirect
