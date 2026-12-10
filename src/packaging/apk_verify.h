// In-memory APK self-verification (design §6.5, V-S1..V-S11). Runs
// before the APK is written to disk; any failure is a diagnostic and
// the build stops. Shared with `cmd_verify_apk` (verify an APK file
// on disk) via verify_apk_file_result().
//
// Item model: each V-S item is ok / FAIL / skip. `skipped` items do
// not fail the build or the CLI check (unsigned APKs skip V-S1..V-S3,
// §6.6 S2-N29; a DEX-less APK skips the carrier row of V-S7).
// V-S4 and V-S7 each back TWO printed CLI rows (§6.5 mapping table):
// V-S4 -> "zip 结构" (detail) + ".so 对齐" (detail2); V-S7 ->
// "dex 与 hasCode" (detail) + "DEX 载体类" (detail2). The second row's
// status lives in `second_skipped` / `second_passed` so the wrapper
// can print it without re-deriving anything. V-S4's zip row also
// checks the UTF-8 flag on non-ASCII entry names (D-INT-39, local
// header + central directory); V-S5 also checks that the lib_name
// .so entry carries the flag when lib_name is non-ASCII; V-S8
// (D-INT-40) requires .so entry names and lib_name to be ASCII.
// V-S10 (D-INT-58) requires every strong undefined symbol of each
// .so to resolve in the .so itself, an APK-bundled DT_NEEDED .so,
// or a DT_NEEDED library in the shipped system symbol list
// (src/runtime/system_symbols.txt, L-6); a missing list fails V-S10
// with PKG-438 instead of skipping.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/diagnostics.h"

namespace tiedirect {

struct VerifyItem {
  std::string id;  // "V-S1" .. "V-S11"
  // Combined result: first row AND second row (a skipped second row
  // does not fail the item). The CLI prints the first row from
  // `first_passed`, not from `passed`: when only the second row
  // fails (misaligned .so, missing carrier class), the first row
  // must still print ok.
  bool passed = false;
  bool first_passed = true;
  bool skipped = false;  // skip: not a failure, not a pass
  std::string detail;
  // Second printed row (V-S4 ".so 对齐", V-S7 "DEX 载体类").
  // Empty detail2 + second_passed=true means "no second row".
  bool second_passed = true;
  bool second_skipped = false;
  std::string detail2;
  // Diagnostic code for this item's failure. Empty = use the legacy
  // V-S1..V-S5 mapping (PKG-441..PKG-445); V-S1 sets PKG-449 for its
  // RSA stage, V-S2/V-S3 set PKG-453 for their RSA stage (W10; design
  // §7.4's PKG-447 was already taken by V-S8, so it stays with V-S8),
  // V-S7 sets a per-reason code (PKG-446/448/452, MFT-341/342,
  // TD-D-102/103/115/118/120; PKG-450 belongs to V-S6, not V-S7 —
  // design §8.2's PKG-450 assignment for multidex sequence errors
  // conflicts with the shipped V-S6 use, so W7 uses PKG-452),
  // V-S6 sets PKG-450 (W8, see NOTES), V-S8 sets PKG-447 (D-INT-40),
  // V-S9 (W8 resources) sets PKG-451, V-S10 (D-INT-58, .so strong
  // undefined symbols) sets PKG-454, V-S11 (D-INT-129, 启动器图标)
  // sets PKG-455.
  std::string fail_code;
  // Detail of the failing row (detail when the first row fails,
  // detail2 when only the second row fails). Used for the diagnostic.
  std::string fail_detail;
};

struct VerifyResult {
  bool ok = false;
  bool not_a_zip = false;  // input is not a ZIP at all (CLI exit code 2)
  std::string zip_error;   // detail for the single zip row when the
                           // central directory cannot be parsed
  std::vector<VerifyItem> items;  // V-S1..V-S11, in order (empty when
                                  // the central directory is unparseable)
};

VerifyResult verify_apk_bytes(const std::vector<uint8_t>& apk,
                              Diagnostics& diags);

// Verify an APK file on disk (same checks as verify_apk_bytes).
bool verify_apk_file(const std::string& path, Diagnostics& diags);

// Same, but returns the per-item result for the CLI wrapper to print.
VerifyResult verify_apk_file_result(const std::string& path,
                                    Diagnostics& diags);

}  // namespace tiedirect
