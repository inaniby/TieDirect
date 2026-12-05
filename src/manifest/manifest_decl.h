// ManifestDecl — the canonical manifest declaration table (design
// §1.2.10, §6.1). This is the ONE definition.
//
// INTEGRATION NOTE: src/sema/manifest_collect.h currently carries a
// provisional copy of ManifestDecl/ManifestFragment with the comment
// "when manifest_decl.h lands, this struct moves there (same field
// names)". That header must be switched to `#include
// "manifest/manifest_decl.h"` and its local copies deleted; until then
// do NOT include both headers in one translation unit. The fields
// `permissions`, `fragments`, `capabilities`, `uses_features` and the
// three helper methods below are kept name-for-name compatible with
// the sema provisional copy so the switch is mechanical.
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "common/carrier_kind.h"  // D-INT-80：CarrierKind
#include "common/source_table.h"

namespace tiedirect {

// One `@附加清单("...", 节点="...")` fragment, parsed into a structured
// node at sema time (design §6.2: NOT passed through as a raw string).
struct ManifestFragment {
  std::string node;     // 节点="..." value, e.g. "activity"
  std::string content;  // the XML fragment text (single root element)
  SourceRange range;
  std::string file_path;
};

// One <queries> entry (design §6.1): intent queries carry `action`,
// package queries carry `name`, provider queries carry `name` (authority).
struct QueryDecl {
  std::string kind;    // "intent" | "package" | "provider"
  std::string name;    // package name / provider authority ("" for intent)
  std::string action;  // intent action ("" for package/provider)
};

// One application component (design §6.1 layer 3).
struct ManifestComponent {
  std::string kind;  // "activity" | "service" | "receiver" | "provider"
  std::string name;  // android:name, e.g. "android.app.NativeActivity"
  std::vector<std::pair<std::string, std::string>> attributes;
  // Stage 2 (W7, §6.3): true when the source declaration carried an
  // <intent-filter> child. The child itself is not preserved (only the
  // flag, for the MFT-343 exported rule); full intent-filter merging
  // from AARs is future work.
  bool has_intent_filter = false;
};

// One structured raw node from @附加清单 (task shape: `raw_nodes`).
struct ManifestNode {
  std::string name;   // element name, e.g. "uses-permission"
  std::string mount;  // "manifest" | "application" | "activity" | "queries"
  std::vector<std::pair<std::string, std::string>> attributes;
  std::vector<ManifestNode> children;
};

struct ManifestDecl {
  // --- Layer 1: source declarations (sema collects these) ---
  std::vector<std::string> permissions;  // deduped, source order
  std::vector<ManifestFragment> fragments;
  std::vector<std::string> capabilities;  // capability names, source order
  std::vector<std::string> uses_features;  // reserved for §6.1 layer 2

  // --- Layer 3 / merged results ---
  std::vector<ManifestComponent> components;  // stage 1: main Activity only
  std::vector<ManifestNode> raw_nodes;        // parsed @附加清单 nodes
  std::vector<QueryDecl> queries;             // merged queries

  // --- Project configuration ---
  int min_sdk = 26;
  int target_sdk = 35;
  std::string package_name;
  std::string label;              // empty = fall back to package last segment
  std::string version_name = "1.0";
  int version_code = 1;
  // .so base name for android.app.lib_name (without `lib` prefix / `.so`
  // suffix). The driver sets this explicitly via deriveAsciiSoName
  // (D-INT-40): the package name's last segment, ASCII-cleaned; the
  // raw project name must NOT be used (a Chinese name would make the
  // .so entry non-ASCII and the Android 16 installer skips such
  // entries entirely). Empty = fall back to the package name's last
  // segment (S1 rule, see DEVIATIONS.md D-C6).
  std::string so_name;

  // Stage 2: true when a classes.dex is emitted (driver sets it from
  // DexFile emptiness before manifest generation); false = no DEX.
  bool has_code = false;

  // D-INT-80：载体种类（驱动层从 --carrier 设定；默认 native）。
  // Activity 模式下清单不写 android.app.lib_name（无 NativeActivity
  // 会读它；.so 由生成的 onCreate 经 System.loadLibrary 加载）。
  CarrierKind carrier_kind = CarrierKind::kNative;

  // Stage 2 (§6.1, W7): carrier class binary names (slash form, e.g.
  // "com/example/app/TieDirectActivity"), filled by the driver from
  // build_carriers()/DexBackend::carriers() before manifest generation.
  // Read by ManifestGen (main Activity name) and manifest_check C4.
  // INTEGRATION: the driver does not fill this yet (see stage2/w7-NOTES.md);
  // until it does, C4 skips for lack of a DEX class list.
  std::vector<std::string> carrier_classes;
  // Stage 2 (§6.1, W7): true once the AAR manifest merge pass ran
  // (merge_aar_manifests sets it), so --verbose can print one line.
  bool aar_components_merged = false;
  // Stage 2 (§6.3 item 4, W7): application icon/theme. Empty = the
  // built-in defaults (see manifest_gen.cpp); an AAR merge fills them
  // only when the app leaves them empty.
  std::string icon;
  std::string theme;

  bool has_permission(const std::string& name) const {
    for (const auto& p : permissions)
      if (p == name) return true;
    return false;
  }
  void add_permission(const std::string& name) {
    if (!has_permission(name)) permissions.push_back(name);
  }
  bool has_capability(const std::string& name) const {
    for (const auto& c : capabilities)
      if (c == name) return true;
    return false;
  }
  // Effective .so base name for android.app.lib_name.
  std::string effective_so_name() const {
    if (!so_name.empty()) return so_name;
    size_t dot = package_name.rfind('.');
    if (dot != std::string::npos && dot + 1 < package_name.size())
      return package_name.substr(dot + 1);
    return package_name.empty() ? std::string("app") : package_name;
  }
  std::string effective_label() const {
    if (!label.empty()) return label;
    return effective_so_name();
  }
};

}  // namespace tiedirect
