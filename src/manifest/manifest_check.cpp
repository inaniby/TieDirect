// Manifest-side packaging self-checks C1-C9 (design §6.4).
#include "manifest/manifest_check.h"

#include <algorithm>
#include <map>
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

// Find "<name" where the next char delimits the tag name (space, tab,
// newline, '/', '>'), so "<provider" does not match "<provider-alias"
// and "<activity" does not match "<activity-alias>".
size_t FindTag(const std::string& xml, const std::string& name,
               size_t pos) {
  std::string pat = "<" + name;
  while ((pos = xml.find(pat, pos)) != std::string::npos) {
    size_t after = pos + pat.size();
    if (after >= xml.size() || xml[after] == ' ' || xml[after] == '\t' ||
        xml[after] == '\n' || xml[after] == '\r' || xml[after] == '/' ||
        xml[after] == '>') {
      return pos;
    }
    pos = after;
  }
  return std::string::npos;
}

// Parse name="value" pairs out of one open tag (tag text without the
// surrounding '<' ... '>'). Double or single quotes.
void ParseTagAttrs(const std::string& tag,
                   std::vector<std::pair<std::string, std::string>>* out) {
  size_t pos = 0;
  while (pos < tag.size()) {
    while (pos < tag.size() &&
           (tag[pos] == ' ' || tag[pos] == '\t' || tag[pos] == '\n' ||
            tag[pos] == '\r' || tag[pos] == '/'))
      ++pos;
    if (pos >= tag.size()) break;
    size_t start = pos;
    while (pos < tag.size() && tag[pos] != '=' && tag[pos] != ' ' &&
           tag[pos] != '\t' && tag[pos] != '\n' && tag[pos] != '\r' &&
           tag[pos] != '/' && tag[pos] != '>')
      ++pos;
    std::string name = tag.substr(start, pos - start);
    if (name.empty()) break;
    while (pos < tag.size() &&
           (tag[pos] == ' ' || tag[pos] == '\t' || tag[pos] == '\n' ||
            tag[pos] == '\r'))
      ++pos;
    if (pos >= tag.size() || tag[pos] != '=') break;
    ++pos;
    while (pos < tag.size() &&
           (tag[pos] == ' ' || tag[pos] == '\t' || tag[pos] == '\n' ||
            tag[pos] == '\r'))
      ++pos;
    if (pos >= tag.size() || (tag[pos] != '"' && tag[pos] != '\'')) break;
    char quote = tag[pos++];
    size_t vstart = pos;
    while (pos < tag.size() && tag[pos] != quote) ++pos;
    out->emplace_back(name, tag.substr(vstart, pos - vstart));
    if (pos < tag.size()) ++pos;
  }
}

std::string AttrFromPairs(
    const std::vector<std::pair<std::string, std::string>>& attrs,
    const std::string& name) {
  for (const auto& kv : attrs)
    if (kv.first == name) return kv.second;
  return "";
}

bool IsComponentKind(const std::string& name) {
  return name == "activity" || name == "service" || name == "receiver" ||
         name == "provider";
}

// AXML attribute -> "android:name" pair form (as manifest_gen's
// ToAxmlAttr expects).
std::pair<std::string, std::string> AxmlAttrPair(const AxmlAttribute& a) {
  std::string name = a.name;
  if (a.ns_uri == kAndroidNamespace) name = "android:" + name;
  return {name, a.value};
}
}  // namespace

bool parse_aar_manifest(const std::vector<uint8_t>& bytes,
                        const std::string& package_path, AarManifestInfo* out,
                        Diagnostics& diags) {
  out->package_path = package_path;
  out->package.clear();
  out->min_sdk = -1;
  out->permissions.clear();
  out->components.clear();
  out->uses_features.clear();
  out->queries.clear();
  out->app_label.clear();
  out->app_icon.clear();
  out->app_theme.clear();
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
      } else if (child.name == "uses-feature") {
        std::string name =
            child.attr_value(kAndroidNamespace, "name");
        if (!name.empty()) {
          out->uses_features.push_back(name);
        } else {
          std::string gles =
              child.attr_value(kAndroidNamespace, "glEsVersion");
          if (!gles.empty())
            out->uses_features.push_back("glEsVersion:" + gles);
        }
      } else if (child.name == "queries") {
        for (const auto& q : child.children) {
          if (q.name == "package") {
            std::string name =
                q.attr_value(kAndroidNamespace, "name");
            if (!name.empty())
              out->queries.push_back(QueryDecl{"package", name, ""});
          } else if (q.name == "provider") {
            std::string name =
                q.attr_value(kAndroidNamespace, "name");
            if (!name.empty())
              out->queries.push_back(QueryDecl{"provider", name, ""});
          } else if (q.name == "intent") {
            for (const auto& a : q.children) {
              if (a.name != "action") continue;
              std::string action =
                  a.attr_value(kAndroidNamespace, "name");
              if (!action.empty())
                out->queries.push_back(QueryDecl{"intent", "", action});
            }
          }
        }
      } else if (child.name == "application") {
        out->app_label =
            child.attr_value(kAndroidNamespace, "label");
        out->app_icon = child.attr_value(kAndroidNamespace, "icon");
        out->app_theme = child.attr_value(kAndroidNamespace, "theme");
        for (const auto& comp : child.children) {
          if (!IsComponentKind(comp.name)) continue;
          ManifestComponent mc;
          mc.kind = comp.name;
          mc.name = comp.attr_value(kAndroidNamespace, "name");
          if (mc.name.empty()) continue;
          for (const auto& a : comp.attrs)
            mc.attributes.push_back(AxmlAttrPair(a));
          for (const auto& g : comp.children)
            if (g.name == "intent-filter") mc.has_intent_filter = true;
          out->components.push_back(std::move(mc));
        }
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
    // uses-feature (manifest level).
    pos = 0;
    while ((pos = FindTag(xml, "uses-feature", pos)) != std::string::npos) {
      size_t end = xml.find('>', pos);
      if (end == std::string::npos) break;
      std::string tag = xml.substr(pos, end - pos);
      std::string name = AttrText(tag, "android:name");
      if (!name.empty()) {
        out->uses_features.push_back(name);
      } else {
        std::string gles = AttrText(tag, "android:glEsVersion");
        if (!gles.empty())
          out->uses_features.push_back("glEsVersion:" + gles);
      }
      pos = end + 1;
    }
    // <queries> region: package / intent(action) / provider.
    size_t qopen = FindTag(xml, "queries", 0);
    if (qopen != std::string::npos) {
      size_t qstart = xml.find('>', qopen);
      size_t qend = xml.find("</queries>", qopen);
      if (qstart != std::string::npos && qend != std::string::npos &&
          qend > qstart) {
        std::string region = xml.substr(qstart + 1, qend - qstart - 1);
        size_t p = 0;
        while ((p = FindTag(region, "package", p)) != std::string::npos) {
          size_t end = region.find('>', p);
          if (end == std::string::npos) break;
          std::string name =
              AttrText(region.substr(p, end - p), "android:name");
          if (!name.empty())
            out->queries.push_back(QueryDecl{"package", name, ""});
          p = end + 1;
        }
        p = 0;
        while ((p = FindTag(region, "provider", p)) != std::string::npos) {
          size_t end = region.find('>', p);
          if (end == std::string::npos) break;
          std::string name =
              AttrText(region.substr(p, end - p), "android:name");
          if (!name.empty())
            out->queries.push_back(QueryDecl{"provider", name, ""});
          p = end + 1;
        }
        p = 0;
        while ((p = FindTag(region, "action", p)) != std::string::npos) {
          size_t end = region.find('>', p);
          if (end == std::string::npos) break;
          std::string name =
              AttrText(region.substr(p, end - p), "android:name");
          if (!name.empty())
            out->queries.push_back(QueryDecl{"intent", "", name});
          p = end + 1;
        }
      }
    }
    // <application> region: attributes + components.
    size_t aopen = FindTag(xml, "application", 0);
    if (aopen != std::string::npos) {
      size_t astart = xml.find('>', aopen);
      size_t aend = xml.find("</application>", aopen);
      if (astart != std::string::npos && aend != std::string::npos &&
          aend > astart) {
        std::string open_tag = xml.substr(aopen, astart - aopen);
        out->app_label = AttrText(open_tag, "android:label");
        out->app_icon = AttrText(open_tag, "android:icon");
        out->app_theme = AttrText(open_tag, "android:theme");
        std::string region = xml.substr(astart + 1, aend - astart - 1);
        static const char* kKinds[] = {"activity", "service", "receiver",
                                       "provider"};
        for (const char* kind : kKinds) {
          size_t p = 0;
          while ((p = FindTag(region, kind, p)) != std::string::npos) {
            size_t end = region.find('>', p);
            if (end == std::string::npos) break;
            std::string tag = region.substr(p, end - p);
            std::vector<std::pair<std::string, std::string>> attrs;
            // Skip the "<kind" prefix before parsing attributes.
            size_t name_end = tag.find_first_of(" \t\r\n/>");
            ParseTagAttrs(name_end == std::string::npos
                              ? std::string()
                              : tag.substr(name_end),
                          &attrs);
            std::string name = AttrFromPairs(attrs, "android:name");
            bool self_closed = end > p && region[end - 1] == '/';
            bool has_filter = false;
            if (!self_closed) {
              std::string close = std::string("</") + kind + ">";
              size_t cend = region.find(close, end + 1);
              if (cend != std::string::npos &&
                  FindTag(region.substr(end + 1, cend - end - 1),
                          "intent-filter", 0) != std::string::npos)
                has_filter = true;
              p = cend == std::string::npos ? end + 1 : cend + close.size();
            } else {
              p = end + 1;
            }
            if (name.empty()) continue;
            ManifestComponent mc;
            mc.kind = kind;
            mc.name = name;
            mc.attributes = std::move(attrs);
            mc.has_intent_filter = has_filter;
            out->components.push_back(std::move(mc));
          }
        }
      }
    }
  }
  if (out->package.empty()) {
    ReportWarning(diags, "MFT-391",
                  "AAR 清单缺少 package 属性: " + package_path, package_path);
  }
  return true;
}

void merge_aar_manifests(ManifestDecl* decl,
                         const std::vector<AarManifestInfo>& aars,
                         Diagnostics& diags) {
  // App-side components present at entry: the merge never drops these.
  // (Today only the app's @附加清单 raw_nodes/components feed this
  // table; fragments parsed later in manifest_gen are deduped again
  // at emission time.)
  std::map<std::pair<std::string, std::string>, ManifestComponent>
      app_components;
  for (const auto& c : decl->components)
    app_components[{c.kind, c.name}] = c;
  for (const auto& node : decl->raw_nodes) {
    if (!IsComponentKind(node.name)) continue;
    std::string name;
    for (const auto& kv : node.attributes)
      if (kv.first == "android:name") name = kv.second;
    if (name.empty()) continue;
    ManifestComponent mc;
    mc.kind = node.name;
    mc.name = name;
    mc.attributes = node.attributes;
    for (const auto& child : node.children)
      if (child.name == "intent-filter") mc.has_intent_filter = true;
    app_components[{mc.kind, mc.name}] = mc;
  }
  auto same_attrs = [](const ManifestComponent& a,
                       const ManifestComponent& b) {
    if (a.attributes.size() != b.attributes.size()) return false;
    for (size_t i = 0; i < a.attributes.size(); ++i)
      if (a.attributes[i] != b.attributes[i]) return false;
    return a.has_intent_filter == b.has_intent_filter;
  };
  std::set<std::pair<std::string, std::string>> merged_components;
  for (const auto& c : decl->components)
    merged_components.insert({c.kind, c.name});

  for (const auto& aar : aars) {
    for (const auto& comp : aar.components) {
      // MFT-343 also applies to AAR components: an intent-filter
      // without an explicit android:exported is an install-time
      // failure on Android 12+.
      if (comp.has_intent_filter &&
          AttrFromPairs(comp.attributes, "android:exported").empty()) {
        ReportError(diags, "MFT-343",
                    "AAR 组件带 intent-filter 但缺 android:exported: " +
                        aar.package_path + " " + comp.kind + " " +
                        comp.name);
        continue;
      }
      auto key = std::make_pair(comp.kind, comp.name);
      auto app_it = app_components.find(key);
      if (app_it != app_components.end()) {
        // App wins; warn only when the declarations actually differ
        // (identical duplicates are silent dedup, design §6.3/A.4).
        if (!same_attrs(app_it->second, comp)) {
          ReportWarning(diags, "MFT-344",
                        "AAR 组件与 app 声明冲突，app 优先，丢弃 AAR 的: " +
                            aar.package_path + " " + comp.kind + " " +
                            comp.name);
        }
        continue;
      }
      if (merged_components.count(key) != 0) continue;  // first AAR wins
      merged_components.insert(key);
      decl->components.push_back(comp);
    }
    for (const auto& f : aar.uses_features) {
      if (std::find(decl->uses_features.begin(), decl->uses_features.end(),
                    f) == decl->uses_features.end())
        decl->uses_features.push_back(f);
    }
    for (const auto& q : aar.queries) {
      bool dup = false;
      for (const auto& oq : decl->queries)
        if (oq.kind == q.kind && oq.name == q.name &&
            oq.action == q.action)
          dup = true;
      if (!dup) decl->queries.push_back(q);
    }
    if (decl->label.empty() && !aar.app_label.empty())
      decl->label = aar.app_label;
    if (decl->icon.empty() && !aar.app_icon.empty())
      decl->icon = aar.app_icon;
    if (decl->theme.empty() && !aar.app_theme.empty())
      decl->theme = aar.app_theme;
  }
  decl->aar_components_merged = true;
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
          std::string known;
          for (const auto& k : known_capability_names(caps)) {
            if (!known.empty()) known += ", ";
            known += k;
          }
          ReportError(diags, "CLI-301",
                      "未知能力名: " + cap_name + "（已知: " + known + ")");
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
  // (stage 1: warning MFT-392; stage 2: error MFT-341, W7). A class
  // counts as existing when it is in the binding table, in the
  // project's own class table (input.project_classes), or in the
  // carrier classes (decl.carrier_classes) — design §6.4. The
  // android.app.NativeActivity exemption stays until the platform
  // android.jar lands as a binding source (W9): the framework class
  // is not in any table yet.
  auto class_exists = [&](const std::string& dotted) {
    std::string cls = dotted;
    for (char& c : cls)
      if (c == '.') c = '/';
    if (cls == "android/app/NativeActivity") return true;
    if (in.bindings != nullptr &&
        in.bindings->find_class(cls) != nullptr)
      return true;
    for (const auto& p : in.project_classes) {
      std::string pc = p;
      for (char& c : pc)
        if (c == '.') c = '/';
      if (pc == cls) return true;
    }
    for (const auto& cc : decl.carrier_classes) {
      std::string ccb = cc;
      for (char& c : ccb)
        if (c == '.') c = '/';
      if (ccb == cls) return true;
    }
    return false;
  };
  if (in.bindings != nullptr) {
    // Stage 3 (W9): component names may be package-relative (a
    // leading '.'); resolve before the existence lookup so
    // ".TieDirectReceiver" matches the carrier class.
    auto resolve_name = [&](const std::string& name) {
      return resolve_component_name(name, decl.package_name);
    };
    for (const auto& node : decl.raw_nodes) {
      if (node.name != "activity" && node.name != "service" &&
          node.name != "receiver" && node.name != "provider")
        continue;
      for (const auto& kv : node.attributes) {
        if (kv.first != "android:name") continue;
        if (!class_exists(resolve_name(kv.second)))
          ReportError(diags, "MFT-341",
                      "@附加清单 组件指向不存在的类: " + kv.second);
      }
    }
    // Stage 3 (W9): C5 previously only saw raw_nodes/components —
    // @附加清单 fragments (the real driver path) escaped the
    // class-existence check entirely, so a fragment naming a
    // nonexistent class generated a manifest the installer rejects.
    // Parse each fragment best-effort (a malformed one is already
    // reported by generation with MFT-303; skip it here, do not
    // double-report) and check its component class the same way.
    for (const auto& frag : decl.fragments) {
      std::string mount = frag.node.empty() ? "application" : frag.node;
      ManifestNode node;
      Diagnostics tmp;
      if (!parse_manifest_fragment(frag.content, mount, &node, tmp,
                                   frag.file_path))
        continue;
      if (node.name != "activity" && node.name != "service" &&
          node.name != "receiver" && node.name != "provider")
        continue;
      for (const auto& kv : node.attributes) {
        if (kv.first != "android:name") continue;
        if (!class_exists(resolve_name(kv.second)))
          ReportError(diags, "MFT-341",
                      "@附加清单 组件指向不存在的类: " + kv.second);
      }
    }
    for (const auto& comp : decl.components) {
      if (comp.name == "android.app.NativeActivity") continue;
      if (!class_exists(resolve_name(comp.name)))
        ReportError(diags, "MFT-341",
                    "@附加清单 组件指向不存在的类: " + comp.name);
    }
  } else {
    result.skipped.push_back("C5 (no bindings)");
  }

  // C4 (stage 2, W7, design §6.4): every carrier class in
  // ManifestDecl.carrier_classes must appear in classes.dex
  // class_defs (input.dex_classes). Without a DEX class list the
  // check cannot run: record a skip, never a silent pass.
  if (!decl.carrier_classes.empty()) {
    if (!in.dex_classes_known) {
      result.skipped.push_back("C4 (no DEX class list)");
    } else {
      std::set<std::string> dex_set;
      for (const auto& c : in.dex_classes) {
        std::string n = c;
        for (char& ch : n)
          if (ch == '.') ch = '/';
        dex_set.insert(n);
      }
      std::string dex_list;
      for (const auto& c : in.dex_classes) {
        if (!dex_list.empty()) dex_list += ", ";
        dex_list += c;
      }
      for (const auto& cc : decl.carrier_classes) {
        std::string n = cc;
        for (char& ch : n)
          if (ch == '.') ch = '/';
        if (dex_set.count(n) == 0) {
          ReportError(diags, "MFT-341",
                      "载体类在 DEX 里缺失: " + cc +
                          "（DEX 内类: " +
                          (dex_list.empty() ? "（无）" : dex_list) + ")");
        }
      }
    }
  }
  // C9 (stage 2, design §6.4): hasCode must be consistent with DEX
  // existence (MFT-342). Enabled in W1–W4 integration; not redone here.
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
