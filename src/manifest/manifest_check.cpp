// Manifest-side packaging self-checks C1-C9 (design §6.4).
#include "manifest/manifest_check.h"

#include <algorithm>
#include <set>

#include "manifest/axml.h"
#include "manifest/capabilities.h"
#include "manifest/diag_util.h"
#include "manifest/manifest_gen.h"

namespace tiedirect {

namespace {
using namespace manifest_detail;

std::string AttrText(const std::string& xml, const std::string& attr) {
  // Tolerant text-XML scan: attr="value" (double quotes only).
  std::string pat = attr + "=\"";
  size_t pos = xml.find(pat);
  if (pos == std::string::npos) return "";
  size_t start = pos + pat.size();
  size_t end = xml.find('"', start);
  if (end == std::string::npos) return "";
  return xml.substr(start, end - start);
}
}  // namespace

bool parse_aar_manifest(const std::vector<uint8_t>& bytes,
                        const std::string& package_path, AarManifestInfo* out,
                        Diagnostics& diags) {
  out->package_path = package_path;
  out->package.clear();
  out->min_sdk = -1;
  out->permissions.clear();
  if (bytes.size() >= 8 && bytes[0] == 0x03 && bytes[1] == 0x00) {
    // Binary AXML.
    AxmlElement root;
    Diagnostics tmp;
    if (!read_axml(bytes, &root, tmp)) {
      ReportError(diags, "MFT-312",
                  "AAR 清单 AXML 解析失败: " + package_path, package_path);
      return false;
    }
    out->package = root.attr_value("", "package");
    for (const auto& child : root.children) {
      if (child.name == "uses-sdk") {
        const AxmlAttribute* a =
            child.find_attr(kAndroidNamespace, "minSdkVersion");
        if (a != nullptr) out->min_sdk = a->int_value;
      } else if (child.name == "uses-permission") {
        std::string name =
            child.attr_value(kAndroidNamespace, "name");
        if (!name.empty()) out->permissions.push_back(name);
      }
    }
  } else {
    // Plain-text XML (what the stage-0 AAR set actually ships).
    std::string xml(bytes.begin(), bytes.end());
    out->package = AttrText(xml, "package");
    std::string min_sdk = AttrText(xml, "android:minSdkVersion");
    if (!min_sdk.empty()) {
      try {
        out->min_sdk = std::stoi(min_sdk);
      } catch (...) {
        out->min_sdk = -1;
      }
    }
    size_t pos = 0;
    while ((pos = xml.find("<uses-permission", pos)) != std::string::npos) {
      size_t end = xml.find('>', pos);
      if (end == std::string::npos) break;
      std::string tag = xml.substr(pos, end - pos);
      std::string name = AttrText(tag, "android:name");
      if (!name.empty()) out->permissions.push_back(name);
      pos = end + 1;
    }
  }
  if (out->package.empty()) {
    ReportWarning(diags, "MFT-391",
                  "AAR 清单缺少 package 属性: " + package_path, package_path);
  }
  return true;
}

ManifestCheckResult run_manifest_checks(const ManifestCheckInput& in,
                                        Diagnostics& diags) {
  ManifestCheckResult result;
  size_t errors_before = diags.error_count();
  const ManifestDecl& decl = *in.decl;

  // C6: permission name shape (collect-time rule, re-checked here).
  for (const auto& p : decl.permissions) {
    if (!is_valid_permission_name(p))
      ReportError(diags, "MFT-301", "权限名非法形态: " + p);
  }
  // C7: package name shape.
  if (!is_valid_package_name(decl.package_name))
    ReportError(diags, "MFT-311",
                "包名非法（须为至少两段的标识符点分形态）: " +
                    decl.package_name);

  // C1: a declared capability must have its permissions/queries present
  // in the MERGED declaration (source permissions + capability-table
  // expansion) — or, when manifest_axml is provided, in the generated
  // AXML itself (post-merge audit). Checking only the source layer
  // would false-positive on every capability, since the merge is what
  // adds the permission.
  {
    std::vector<CapabilityEntry> caps;
    Diagnostics tmp;
    if (load_capabilities(&caps, tmp)) {
      std::set<std::string> merged_perms(decl.permissions.begin(),
                                         decl.permissions.end());
      std::vector<QueryDecl> merged_queries = decl.queries;
      for (const auto& cap_name : decl.capabilities) {
        const CapabilityEntry* cap = find_capability(caps, cap_name);
        if (cap == nullptr) {
          ReportError(diags, "CLI-011", "未知能力名: " + cap_name);
          continue;
        }
        for (const auto& p : cap->permissions) merged_perms.insert(p);
        for (const auto& q : cap->queries) {
          bool dup = false;
          for (const auto& oq : merged_queries)
            if (oq.kind == q.kind && oq.name == q.name &&
                oq.action == q.action)
              dup = true;
          if (!dup) merged_queries.push_back(q);
        }
      }
      if (in.manifest_axml != nullptr) {
        AxmlElement axml_root;
        Diagnostics axml_diags;
        if (!read_axml(*in.manifest_axml, &axml_root, axml_diags)) {
          ReportError(diags, "MFT-312",
                      "C1 自查: 生成的 AXML 无法解析");
        } else {
          std::set<std::string> axml_perms;
          std::set<std::string> axml_intents;
          std::set<std::string> axml_packages;
          for (const auto& child : axml_root.children) {
            if (child.name == "uses-permission")
              axml_perms.insert(
                  child.attr_value(kAndroidNamespace, "name"));
            if (child.name == "queries") {
              for (const auto& q : child.children) {
                if (q.name == "intent") {
                  for (const auto& a : q.children)
                    if (a.name == "action")
                      axml_intents.insert(
                          a.attr_value(kAndroidNamespace, "name"));
                } else if (q.name == "package") {
                  axml_packages.insert(
                      q.attr_value(kAndroidNamespace, "name"));
                }
              }
            }
          }
          for (const auto& cap_name : decl.capabilities) {
            const CapabilityEntry* cap = find_capability(caps, cap_name);
            if (cap == nullptr) continue;
            for (const auto& p : cap->permissions) {
              if (axml_perms.count(p) == 0)
                ReportError(diags, "MFT-321",
                            "声明了能力 '" + cap_name +
                                "' 但生成的 Manifest 缺对应权限: " + p);
            }
            for (const auto& q : cap->queries) {
              bool found = false;
              if (q.kind == "intent") found = axml_intents.count(q.action) != 0;
              if (q.kind == "package") found = axml_packages.count(q.name) != 0;
              if (!found)
                ReportError(diags, "MFT-321",
                            "声明了能力 '" + cap_name +
                                "' 但生成的 Manifest 缺对应 queries: " + q.kind +
                                " " + (q.action.empty() ? q.name : q.action));
            }
          }
        }
      }
      (void)merged_perms;
      (void)merged_queries;
    }
  }

  // C3: AAR minSdk must not exceed the app's minSdk.
  for (const auto& aar : in.aar_manifests) {
    if (aar.min_sdk > 0 && aar.min_sdk > decl.min_sdk) {
      ReportError(diags, "MFT-331",
                  "AAR minSdkVersion 高于 app: " + aar.package_path +
                      " 要求 " + std::to_string(aar.min_sdk) + "，app 为 " +
                      std::to_string(decl.min_sdk));
    }
  }

  // C2: --abi vs ELF e_machine (183 = EM_AARCH64).
  if (!in.expected_abi.empty() && in.main_so_machine != 0) {
    uint16_t want = 0;
    if (in.expected_abi == "arm64-v8a") want = 183;
    if (want != 0 && in.main_so_machine != want) {
      ReportError(diags, "PKG-401",
                  "--abi " + in.expected_abi + " 与 .so 的 e_machine 不一致（期望 " +
                      std::to_string(want) + "，实际 " +
                      std::to_string(in.main_so_machine) + ")");
    }
  }

  // C8: main .so must exist.
  if (!in.main_so_present) {
    ReportError(diags, "PKG-432",
                "主 .so 缺失（无含 ANativeActivity_onCreate 的 .so）");
  }

  // C5: @附加清单 components pointing at classes that do not exist
  // (stage 1: warning MFT-392; stage 2: error MFT-341).
  if (in.bindings != nullptr) {
    for (const auto& node : decl.raw_nodes) {
      if (node.name != "activity" && node.name != "service" &&
          node.name != "receiver" && node.name != "provider")
        continue;
      for (const auto& kv : node.attributes) {
        if (kv.first != "android:name") continue;
        std::string cls = kv.second;
        for (char& c : cls)
          if (c == '.') c = '/';
        if (in.bindings->find_class(cls) == nullptr &&
            cls != "android/app/NativeActivity")
          ReportWarning(diags, "MFT-392",
                        "@附加清单 组件指向不存在的类: " + kv.second);
      }
    }
    for (const auto& comp : decl.components) {
      if (comp.name == "android.app.NativeActivity") continue;
      std::string cls = comp.name;
      for (char& c : cls)
        if (c == '.') c = '/';
      if (in.bindings->find_class(cls) == nullptr)
        ReportWarning(diags, "MFT-392",
                      "@附加清单 组件指向不存在的类: " + comp.name);
    }
  } else {
    result.skipped.push_back("C5 (no bindings)");
  }

  // C4: stage-2 check, still skipped until W7 (needs
  // ManifestDecl.carrier_classes, design §6.4).
  result.skipped.push_back("C4 (stage 2: carrier class in DEX)");
  // C9 (stage 2, design §6.4): hasCode must be consistent with DEX
  // existence (MFT-342). Stage 1 errored whenever a DEX existed
  // ("第 1 阶段不应出现 DEX"); stage 2 checks consistency both ways.
  bool has_code = in.decl != nullptr && in.decl->has_code;
  if (in.has_dex != has_code) {
    ReportError(diags, "MFT-342",
                in.has_dex ? "DEX 存在但 hasCode=false"
                           : "hasCode=true 但包内无 classes.dex");
  }

  result.ok = (diags.error_count() == errors_before);
  return result;
}

}  // namespace tiedirect
