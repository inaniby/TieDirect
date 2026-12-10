// ZIP assembly for APKs (design §6.5): fixed entry order, fixed
// 1980-01-01 timestamps, manifest STORED + 4-byte aligned (D-INT-128,
// aapt2 + zipalign 口径）, .so STORED + page-aligned, arsc + PNG
// STORED + 4-byte aligned, dex STORED + page-aligned, everything else
// DEFLATED. The DEFLATE encoder emits stored blocks (valid DEFLATE,
// deterministic; see DEVIATIONS.md D-C8 on the level-6 note).
// Also carries the central-directory parser the in-memory verifier
// (apk_verify.cpp) uses — packaging-local, not shared with binding's
// zip_reader (different dependency layer).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/diagnostics.h"

namespace tiedirect {

// DOS date/time for 1980-01-01 00:00:00 UTC (reproducible builds).
inline constexpr uint16_t kZipFixedDosDate = 0x0021;
inline constexpr uint16_t kZipFixedDosTime = 0x0000;

// General-purpose bit 11: entry names are UTF-8 (APPNOTE §4.4.5).
// D-INT-39: every entry carries it (ASCII names decode identically
// either way). D-INT-40 correction: the CP437-misread mechanism once
// written here is falsified — the Android 16 installer skips
// non-ASCII .so entries entirely (device `ls`: no lib/ dir at all),
// it does not install them under a mangled name. The flag is still
// required by the ZIP spec for any non-ASCII entry name, and the
// .so name itself must be ASCII (V-S8).
inline constexpr uint16_t kZipFlagUtf8 = 0x0800;

struct ZipEntrySpec {
  std::string name;
  std::vector<uint8_t> data;
  uint16_t method = 8;      // 0 = STORED, 8 = DEFLATED
  size_t alignment = 1;     // data-start alignment (page size for .so)
};

// Fixed §6.5 order rank (lower first). Ties break by name.
int zip_entry_order_rank(const std::string& name);

// Assemble entries into ZIP bytes. Reorders per §6.5, errors PKG-403
// on duplicate names. Returns false + diagnostic on failure.
bool assemble_zip(const std::vector<ZipEntrySpec>& entries,
                  std::vector<uint8_t>* out, Diagnostics& diags);

// Raw DEFLATE encoding with stored blocks (method 8 payload).
std::vector<uint8_t> deflate_stored(const std::vector<uint8_t>& data);

// Decode a DEFLATE stream containing only stored blocks (the only
// form assemble_zip emits). False on compressed blocks or bad data.
bool inflate_stored_blocks(const uint8_t* data, size_t len,
                           std::vector<uint8_t>* out);

// Decode any raw DEFLATE stream (method 8 payload). With zlib linked
// (TIECC_HAVE_ZLIB, see src/packaging/CMakeLists.txt) this inflates
// real compressed streams too, so verify-apk keeps the old CLI's
// ability to check APKs that were not built by tiecc; without zlib
// it falls back to inflate_stored_blocks. `expected_size` is the
// entry's uncompressed size from the central directory.
bool inflate_entry_data(const uint8_t* data, size_t len,
                        size_t expected_size, std::vector<uint8_t>* out);

// True when this build linked zlib (inflate_entry_data handles real
// compressed DEFLATE). Callers use it to tell "cannot inflate" apart
// from "corrupt entry" and report the former as skipped, not FAIL.
bool deflate_zlib_available();

struct ZipCentralEntry {
  std::string name;
  uint16_t method = 0;
  uint32_t crc32 = 0;
  uint32_t compressed_size = 0;
  uint32_t uncompressed_size = 0;
  uint32_t local_header_offset = 0;
  uint32_t data_offset = 0;  // offset of the entry payload
  uint16_t flags = 0;        // central-directory general-purpose flags
  uint16_t local_flags = 0;  // local-header general-purpose flags
                             // (D-INT-39: the verifier checks both;
                             // the two must agree on the UTF-8 bit)
};

// Parse the central directory of ZIP bytes. Also returns the EOCD
// fields the signing code needs. False + PKG-444 on structural errors.
struct ZipCentralDirectory {
  std::vector<ZipCentralEntry> entries;
  uint32_t cd_offset = 0;
  uint32_t cd_size = 0;
  uint32_t eocd_offset = 0;
};
bool parse_zip_central(const std::vector<uint8_t>& bytes,
                       ZipCentralDirectory* out, Diagnostics& diags);

}  // namespace tiedirect
