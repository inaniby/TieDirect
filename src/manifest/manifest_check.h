// Packaging self-checks, manifest side (design §6.4, C1-C9).
// Runs BEFORE zip assembly: any failure means no assembly, no signing,
// no write to disk. C4/C9 are stage-2 checks: the entry points exist
// and report `skip (stage 2)`; they are never silently treated as pass.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "binding/binding_table.h"
#include "common/diagnostics.h"
#include "manifest/manifest_decl.h"

namespace tiedirect {

// Minimal AAR manifest facts needed for C3 (+ permission merge, §5.7).
struct AarManifestInfo {
  std::string package_path;  // AAR path
  std::string package;       // manifest `package` attribute ("" if absent)
  int min_sdk = -1;          // -1 = not declared
  std::vector<std::string> permissions;  // uses-permission names
};

// Parse an AAR's /AndroidManifest.xml bytes. Accepts both binary AXML
// (via read_axml) and the plain-text XML that real-world AARs ship
// (tolerant scan for package / uses-sdk / uses-permission). Missing
// `package` is warning MFT-391, not an error (§5.7).
bool parse_aar_manifest(const std::vector<uint8_t>& bytes,
                        const std::string& package_path, AarManifestInfo* out,
                        Diagnostics& diags);

struct ManifestCheckInput {
  const ManifestDecl* decl = nullptr;
  const BindingTable* bindings = nullptr;  // may be null (C5 then skipped)
  std::vector<AarManifestInfo> aar_manifests;
  bool main_so_present = false;  // C8: a .so with ANativeActivity_onCreate
  std::string expected_abi;      // C2: e.g. "arm64-v8a" ("" = skip)
  uint16_t main_so_machine = 0;  // C2: ELF e_machine (0 = unknown/skip)
  bool has_dex = false;          // C9: true when a classes.dex is packaged
  // C1 audits the generated AXML when provided (post-merge audit); when
  // null it audits the merged permission/query set instead.
  const std::vector<uint8_t>* manifest_axml = nullptr;
};

struct ManifestCheckResult {
  bool ok = false;
  std::vector<std::string> skipped;  // e.g. "C4 (stage 2)", "C9 (stage 2)"
};

// Run C1-C9. Returns ok=false when any Error diagnostic was recorded.
ManifestCheckResult run_manifest_checks(const ManifestCheckInput& in,
                                        Diagnostics& diags);

}  // namespace tiedirect
