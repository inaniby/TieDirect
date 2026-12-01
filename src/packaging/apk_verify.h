// In-memory APK self-verification (design §6.5, V-S1..V-S5). Runs
// before the APK is written to disk; any failure is a diagnostic and
// the build stops (PKG-441..PKG-445). Shared with `cmd_verify_apk`
// (verify an APK file on disk) via verify_apk_file().
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/diagnostics.h"

namespace tiedirect {

struct VerifyItem {
  std::string id;  // "V-S1" .. "V-S5"
  bool passed = false;
  std::string detail;
};

struct VerifyResult {
  bool ok = false;
  std::vector<VerifyItem> items;
};

VerifyResult verify_apk_bytes(const std::vector<uint8_t>& apk,
                              Diagnostics& diags);

// Verify an APK file on disk (same checks as verify_apk_bytes).
bool verify_apk_file(const std::string& path, Diagnostics& diags);

}  // namespace tiedirect
