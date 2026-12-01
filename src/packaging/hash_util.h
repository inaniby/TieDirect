// CRC-32/IEEE for packaging (ZIP). SHA-256 comes from common/crypto.h.
// NOTE: common has no CRC-32 yet (see DEVIATIONS.md D-C4); when W1 adds
// it, delete this pair and switch zip_writer.cpp to the common function.
// (binding/hash_util.h carries an identical copy for the same reason;
// the two will merge into common together.)
#pragma once

#include <cstdint>
#include <vector>

namespace tiedirect {
namespace packaging_detail {

uint32_t Crc32Ieee(const uint8_t* data, size_t len);
inline uint32_t Crc32Ieee(const std::vector<uint8_t>& data) {
  return Crc32Ieee(data.data(), data.size());
}

}  // namespace packaging_detail
}  // namespace tiedirect
