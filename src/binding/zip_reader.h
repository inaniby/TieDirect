// ZIP reader (design §5.2): central-directory enumeration + in-memory
// extraction, never written to disk. Only STORED (0) and DEFLATED (8)
// are supported; anything else is BND-103. CRC-32 and uncompressed
// length are verified on extraction (BND-104).
//
// The DEFLATE decoder (RFC 1951) is self-written; no zlib dependency.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/diagnostics.h"

namespace tiedirect {

struct ZipEntryInfo {
  std::string name;
  uint16_t method = 0;              // 0 = STORED, 8 = DEFLATED
  uint32_t crc32 = 0;
  uint32_t compressed_size = 0;
  uint32_t uncompressed_size = 0;
  uint32_t local_header_offset = 0;
  uint16_t flags = 0;
};

// A parsed ZIP archive held fully in memory. `data` must outlive the
// reader (the reader keeps a pointer to it, never a copy).
class ZipReader {
 public:
  // Parse the central directory of `data`. On failure returns false and
  // records a BND-10x diagnostic (archive_path is used in messages).
  static bool Open(const std::vector<uint8_t>& data,
                   const std::string& archive_path, ZipReader* out,
                   Diagnostics& diags);

  const std::vector<ZipEntryInfo>& entries() const { return entries_; }
  const ZipEntryInfo* Find(const std::string& name) const;

  // Extract one entry by name into `out` (STORED copy or DEFLATE decode).
  // Verifies length + CRC-32. Returns false + BND-104/BND-103 on failure.
  bool Extract(const std::string& name, std::vector<uint8_t>* out,
               Diagnostics& diags) const;
  bool Extract(const ZipEntryInfo& entry, std::vector<uint8_t>* out,
               Diagnostics& diags) const;

  // Read a whole file from disk into memory. Returns false + BND-102-ish
  // diagnostic (file missing/unreadable) on failure.
  static bool ReadFile(const std::string& path, std::vector<uint8_t>* out,
                       Diagnostics& diags);

  // RFC 1951 inflate of raw DEFLATE data. Exposed for tests.
  // Returns false when the stream is malformed or overruns `expected_len`.
  static bool Inflate(const uint8_t* data, size_t len, size_t expected_len,
                      std::vector<uint8_t>* out);

 private:
  const std::vector<uint8_t>* data_ = nullptr;
  std::string archive_path_;
  std::vector<ZipEntryInfo> entries_;
};

}  // namespace tiedirect
