// Packaging self-checks, manifest side (design §6.4, C1-C9).
// Runs BEFORE zip assembly: any failure means no assembly, no signing,
// no write to disk. Stage 2: C4/C5/C9 are all enabled (W7); a check
// that lacks its input still records a `skip` entry instead of
// silently passing (see ManifestCheckInput).
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "binding/binding_table.h"
#include "common/diagnostics.h"
#include "manifest/manifest_decl.h"

namespace tiedirect {

// Minimal AAR manifest facts needed for C3 (+ permission merge, §5.7)
// and the stage-2 merge (§6.3): components, uses-feature, queries and
// <application> attributes.
struct AarManifestInfo {
  std::string package_path;  // AAR path
  std::string package;       // manifest `package` attribute ("" if absent)
  int min_sdk = -1;          // -1 = not declared
  std::vector<std::string> permissions;  // uses-permission names
  // Stage 2 (§6.3, W7): merged into ManifestDecl by
  // merge_aar_manifests. `components[].name` is the dotted android:name
  // as written; `uses_features` entries are android:name values, except
  // glEsVersion-only features stored as "glEsVersion:<value>".
  // `app_label`/`app_icon`/`app_theme` are "" when the AAR declares
  // none of them.
  std::vector<ManifestComponent> components;
  std::vector<std::string> uses_features;
  std::vector<QueryDecl> queries;
  std::string app_label;
  std::string app_icon;
  std::string app_theme;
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
  // C4 (stage 2, W7): binary names (slash form) of the classes actually
  // present in classes.dex `class_defs`. `dex_classes_known` must be
  // set by the caller together with the list; when false, C4 records a
  // skip instead of erroring (the pipeline has no DEX class list yet —
  // see stage2/w7-NOTES.md). The driver/packaging side that owns the
  // DEX bytes is responsible for filling this.
  std::vector<std::string> dex_classes;
  bool dex_classes_known = false;
  // C5 (stage 2, W7): binary names (slash form) of the app's own
  // classes (the "本工程类表" of design §6.4). Filled by the driver
  // from the project's class table; empty until wired.
  std::vector<std::string> project_classes;
};

struct ManifestCheckResult {
  bool ok = false;
  std::vector<std::string> skipped;  // e.g. "C4 (no DEX class list)"
};

// Merge parsed AAR manifests into the declaration table (design §6.3,
// W7). Components / uses-feature / queries are merged with dedup; the
// app wins component conflicts (MFT-344 warning when the AAR's
// declaration differs, silent dedup when identical); <application>
// label/icon/theme fill only app-empty slots (first AAR wins on
// AAR-vs-AAR conflicts). Sets decl->aar_components_merged = true.
// Permissions are NOT merged here (that merge lives in manifest_gen);
// minSdk is checked by C3, not merged. The driver calls this after
// parse_aar_manifest and before generate_manifest_axml.
void merge_aar_manifests(ManifestDecl* decl,
                         const std::vector<AarManifestInfo>& aars,
                         Diagnostics& diags);

// Run C1-C9. Returns ok=false when any Error diagnostic was recorded.
ManifestCheckResult run_manifest_checks(const ManifestCheckInput& in,
                                        Diagnostics& diags);

}  // namespace tiedirect
