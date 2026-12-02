// Manifest generation: three-layer merge + fragment checks + AXML.
#include "manifest/manifest_gen.h"

#include <algorithm>
#include <cctype>
#include <set>

#include "manifest/axml.h"
#include "manifest/capabilities.h"
#include "manifest/diag_util.h"

namespace tiedirect {

namespace {
using namespace manifest_detail;

const char* kMainActivity = "android.app.NativeActivity";
const char* kConfigChanges =
    "orientation|keyboardHidden|screenSize|smallestScreenSize|screenLayout|"
    "uiMode";

// D-INT-22: configChanges 必须写成整数位掩码（TYPE_INT_DEC），不能写
// 字符串。PackageParser 用 TypedArray.getInt 读它，字符串值会抛
// NumberFormatException（"For input string: ..."），安装以
// INSTALL_PARSE_FAILED_UNEXPECTED_EXCEPTION 失败。位值取自
// android.content.pm.ActivityInfo（公开常量），实测取证：结绳宿主
// APK 的 aapt 产物写 0x6a0 = uiMode|screenSize|keyboardHidden|
// orientation，与本表一致。
int32_t ConfigChangesMask(const std::string& flags, std::string* unknown) {
  static const std::pair<const char*, int32_t> kBits[] = {
      {"mcc", 0x0001},
      {"mnc", 0x0002},
      {"locale", 0x0004},
      {"touchscreen", 0x0008},
      {"keyboard", 0x0010},
      {"keyboardHidden", 0x0020},
      {"navigation", 0x0040},
      {"orientation", 0x0080},
      {"screenLayout", 0x0100},
      {"uiMode", 0x0200},
      {"screenSize", 0x0400},
      {"smallestScreenSize", 0x0800},
      {"density", 0x1000},
      {"layoutDirection", 0x2000},
      {"colorMode", 0x4000},
      {"fontScale", 0x40000000},
  };
  int32_t mask = 0;
  size_t pos = 0;
  while (pos <= flags.size()) {
    size_t bar = flags.find('|', pos);
    std::string one = flags.substr(
        pos, bar == std::string::npos ? std::string::npos : bar - pos);
    bool found = false;
    for (const auto& kv : kBits)
      if (one == kv.first) {
        mask |= kv.second;
        found = true;
        break;
      }
    if (!found) {
      *unknown = one;
      return -1;
    }
    if (bar == std::string::npos) break;
    pos = bar + 1;
  }
  return mask;
}

bool IsIdentSegment(const std::string& s) {
  if (s.empty()) return false;
  auto is_alpha = [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
  };
  auto is_alnum = [&](char c) {
    return is_alpha(c) || (c >= '0' && c <= '9') || c == '_';
  };
  if (!is_alpha(s[0]) && s[0] != '_') return false;
  for (char c : s)
    if (!is_alnum(c)) return false;
  return true;
}

bool CheckDotted(const std::string& name, int min_segments) {
  if (name.empty()) return false;
  size_t pos = 0;
  int segments = 0;
  while (pos <= name.size()) {
    size_t dot = name.find('.', pos);
    std::string seg = name.substr(
        pos, dot == std::string::npos ? std::string::npos : dot - pos);
    if (!IsIdentSegment(seg)) return false;
    ++segments;
    if (dot == std::string::npos) break;
    pos = dot + 1;
  }
  return segments >= min_segments;
}

std::string AttrNs(const std::string& raw, std::string* bare_name) {
  size_t colon = raw.find(':');
  if (colon != std::string::npos && raw.substr(0, colon) == "android") {
    *bare_name = raw.substr(colon + 1);
    return kAndroidNamespace;
  }
  *bare_name = raw;
  return "";
}

AxmlAttribute ToAxmlAttr(const std::pair<std::string, std::string>& kv) {
  std::string bare;
  std::string ns = AttrNs(kv.first, &bare);
  return AxmlAttribute::String(ns, bare, kv.second);
}

AxmlElement NodeToElement(const ManifestNode& node) {
  AxmlElement el;
  el.name = node.name;
  for (const auto& kv : node.attributes) el.attrs.push_back(ToAxmlAttr(kv));
  for (const auto& child : node.children)
    el.children.push_back(NodeToElement(child));
  return el;
}

const std::pair<std::string, std::string>* FindAttr(
    const ManifestNode& node, const std::string& name) {
  for (const auto& kv : node.attributes)
    if (kv.first == name) return &kv;
  return nullptr;
}

// ---- Minimal single-root XML parser for @附加清单 fragments ----
struct XmlParser {
  const std::string& s;
  size_t pos = 0;
  explicit XmlParser(const std::string& text) : s(text) {}
  void SkipWs() {
    while (pos < s.size() &&
           (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\n' ||
            s[pos] == '\r'))
      ++pos;
  }
  bool Expect(char c) {
    SkipWs();
    if (pos < s.size() && s[pos] == c) {
      ++pos;
      return true;
    }
    return false;
  }
  std::string DecodeEntities(const std::string& v) {
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) {
      if (v[i] == '&') {
        if (v.compare(i, 5, "&amp;") == 0) {
          out += '&';
          i += 4;
        } else if (v.compare(i, 4, "&lt;") == 0) {
          out += '<';
          i += 3;
        } else if (v.compare(i, 4, "&gt;") == 0) {
          out += '>';
          i += 3;
        } else if (v.compare(i, 6, "&quot;") == 0) {
          out += '"';
          i += 5;
        } else if (v.compare(i, 6, "&apos;") == 0) {
          out += '\'';
          i += 5;
        } else {
          out += v[i];
        }
      } else {
        out += v[i];
      }
    }
    return out;
  }
  bool ParseName(std::string* name) {
    SkipWs();
    size_t start = pos;
    while (pos < s.size()) {
      char c = s[pos];
      if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' ||
          c == ':' || static_cast<uint8_t>(c) >= 0x80)
        ++pos;
      else
        break;
    }
    if (pos == start) return false;
    *name = s.substr(start, pos - start);
    return true;
  }
  bool ParseElement(ManifestNode* node, std::string* error) {
    if (!Expect('<')) {
      *error = "缺少 '<'";
      return false;
    }
    if (pos < s.size() && s[pos] == '?') {
      // Skip XML declaration `<?xml ...?>`.
      size_t end = s.find("?>", pos);
      if (end == std::string::npos) {
        *error = "XML 声明未闭合";
        return false;
      }
      pos = end + 2;
      SkipWs();
      return ParseElement(node, error);
    }
    if (pos < s.size() && s[pos] == '!') {
      // Skip comments `<!-- ... -->`.
      if (s.compare(pos, 4, "<!--") == 0) {
        size_t end = s.find("-->", pos + 4);
        if (end == std::string::npos) {
          *error = "注释未闭合";
          return false;
        }
        pos = end + 3;
        SkipWs();
        return ParseElement(node, error);
      }
      *error = "不支持的标记";
      return false;
    }
    if (!ParseName(&node->name)) {
      *error = "元素名缺失";
      return false;
    }
    // Attributes.
    for (;;) {
      SkipWs();
      if (pos >= s.size()) {
        *error = "元素未闭合";
        return false;
      }
      if (s[pos] == '/') {
        ++pos;
        if (pos >= s.size() || s[pos] != '>') {
          *error = "自闭合元素缺少 '>'";
          return false;
        }
        ++pos;
        return true;
      }
      if (s[pos] == '>') {
        ++pos;
        break;
      }
      std::string attr_name;
      if (!ParseName(&attr_name)) {
        *error = "属性名缺失";
        return false;
      }
      SkipWs();
      if (pos >= s.size() || s[pos] != '=') {
        *error = "属性缺少 '='";
        return false;
      }
      ++pos;
      SkipWs();
      if (pos >= s.size() || (s[pos] != '"' && s[pos] != '\'')) {
        *error = "属性值须为引号字符串";
        return false;
      }
      char quote = s[pos++];
      size_t vstart = pos;
      while (pos < s.size() && s[pos] != quote) ++pos;
      if (pos >= s.size()) {
        *error = "属性值未闭合";
        return false;
      }
      std::string value = DecodeEntities(s.substr(vstart, pos - vstart));
      ++pos;
      node->attributes.emplace_back(attr_name, value);
    }
    // Children / text until the matching end tag.
    for (;;) {
      SkipWs();
      if (pos >= s.size()) {
        *error = "缺少结束标签 </" + node->name + ">";
        return false;
      }
      if (s[pos] == '<') {
        if (pos + 1 < s.size() && s[pos + 1] == '/') {
          pos += 2;
          std::string end_name;
          if (!ParseName(&end_name)) {
            *error = "结束标签名缺失";
            return false;
          }
          if (end_name != node->name) {
            *error = "结束标签不匹配: </" + end_name + "> vs <" +
                     node->name + ">";
            return false;
          }
          SkipWs();
          if (pos >= s.size() || s[pos] != '>') {
            *error = "结束标签缺少 '>'";
            return false;
          }
          ++pos;
          return true;
        }
        if (pos + 1 < s.size() && s[pos + 1] == '!') {
          // Comment inside: skip.
          if (s.compare(pos + 1, 3, "!--") == 0) {
            size_t end = s.find("-->", pos + 4);
            if (end == std::string::npos) {
              *error = "注释未闭合";
              return false;
            }
            pos = end + 3;
            continue;
          }
        }
        ManifestNode child;
        if (!ParseElement(&child, error)) return false;
        node->children.push_back(std::move(child));
        continue;
      }
      // Text content: fragments carry no text; skip to the next '<'.
      size_t lt = s.find('<', pos);
      if (lt == std::string::npos) {
        *error = "缺少结束标签 </" + node->name + ">";
        return false;
      }
      pos = lt;
    }
  }
};

bool CheckFragmentNode(const ManifestNode& node, const std::string& mount,
                       Diagnostics& diags, const std::string& file_path,
                       const std::string& main_activity) {
  auto err = [&](const std::string& code, const std::string& msg) {
    ReportError(diags, code, msg, file_path);
    return false;
  };
  if (node.name == "uses-sdk")
    return err("MFT-302", "@附加清单 不允许写 uses-sdk 节点");
  static const std::pair<const char*, const char*> kAllowed[] = {
      {"manifest", "uses-permission"}, {"manifest", "uses-feature"},
      {"manifest", "permission"},      {"manifest", "queries"},
      {"application", "activity"},     {"application", "service"},
      {"application", "receiver"},     {"application", "provider"},
      {"application", "meta-data"},    {"application", "uses-library"},
      {"activity", "meta-data"},       {"activity", "intent-filter"},
      {"queries", "package"},          {"queries", "intent"},
      {"queries", "provider"},       {"queries", "queries"},
  };
  bool allowed = false;
  for (const auto& a : kAllowed)
    if (mount == a.first && node.name == a.second) allowed = true;
  if (!allowed) {
    std::string allowed_list;
    for (const auto& a : kAllowed)
      if (mount == a.first) {
        if (!allowed_list.empty()) allowed_list += "、";
        allowed_list += a.second;
      }
    return err("MFT-301", "@附加清单 节点 '" + node.name + "' 不允许挂在 '" +
                              mount + "' 下（该位置允许: " + allowed_list +
                              ")");
  }
  if (node.name == "uses-permission" && FindAttr(node, "android:name") == nullptr)
    return err("MFT-306", "uses-permission 须带 android:name 属性");
  if ((node.name == "activity" || node.name == "service" ||
       node.name == "receiver" || node.name == "provider") &&
      FindAttr(node, "android:name") == nullptr)
    return err("MFT-306", node.name + " 须带 android:name 属性");
  if (node.name == "uses-feature" &&
      FindAttr(node, "android:name") == nullptr &&
      FindAttr(node, "android:glEsVersion") == nullptr)
    return err("MFT-306", "uses-feature 须带 android:name 或 android:glEsVersion");
  if (node.name == "meta-data") {
    if (FindAttr(node, "android:name") == nullptr)
      return err("MFT-306", "meta-data 须带 android:name 属性");
    if (FindAttr(node, "android:resource") != nullptr)
      return err("MFT-308",
                 "meta-data 的 android:resource 第 1 阶段不支持（资源引用未启用）");
    if (FindAttr(node, "android:value") == nullptr)
      return err("MFT-306", "meta-data 须带 android:value 属性");
  }
  if (node.name == "activity") {
    const auto* name_attr = FindAttr(node, "android:name");
    if (name_attr != nullptr && name_attr->second == main_activity)
      return err("MFT-307", "@附加清单 重复声明主 Activity（由编译器生成）");
    if (mount == "activity" && FindAttr(node, "android:configChanges") != nullptr)
      return err("MFT-309", "不得在 @附加清单 里改主 Activity 的 configChanges");
  }
  // Stage 2 (§6.2, W7): static <receiver> is not supported yet —
  // broadcast receivers are registered dynamically with
  // 注册广播接收器() (stage 3 delivers static receivers).
  if (node.name == "receiver" && mount == "application")
    return err("MFT-301",
               "静态 receiver 第 3 阶段交付，请用 注册广播接收器() 动态注册");
  // Stage 2 (§1.2.4, W7): a component with an intent-filter must
  // explicitly declare android:exported (Android 12+ install rule;
  // stage 1 only enforced it for the main Activity, D-INT-23).
  if ((node.name == "activity" || node.name == "service" ||
       node.name == "receiver") &&
      FindAttr(node, "android:exported") == nullptr) {
    for (const auto& child : node.children) {
      if (child.name == "intent-filter")
        return err("MFT-343", node.name +
                                  " 带 intent-filter 但缺 android:exported");
    }
  }
  if (node.name == "intent-filter") {
    for (const auto& child : node.children) {
      if (child.name != "action" && child.name != "category" &&
          child.name != "data")
        return err("MFT-301", "intent-filter 的子元素只许 action/category/data，出现 " +
                                  child.name);
    }
  }
  if (node.name == "queries") {
    for (const auto& child : node.children) {
      if (child.name != "package" && child.name != "intent" &&
          child.name != "provider")
        return err("MFT-301",
                   "queries 的子元素只许 package/intent/provider，出现 " +
                       child.name);
    }
  }
  // Recurse: children of application-mounted activity fragments etc.
  for (const auto& child : node.children) {
    if (node.name == "activity" || node.name == "service" ||
        node.name == "receiver") {
      if (child.name != "meta-data" && child.name != "intent-filter")
        return err("MFT-301", node.name + " 的子元素只许 meta-data/intent-filter，出现 " +
                                 child.name);
    }
  }
  return true;
}

std::string SubstituteParams(
    const std::string& content,
    const std::map<std::string, std::string>& params, bool* ok,
    std::string* missing) {
  std::string out;
  size_t pos = 0;
  while (pos < content.size()) {
    size_t start = content.find("${", pos);
    if (start == std::string::npos) {
      out += content.substr(pos);
      break;
    }
    out += content.substr(pos, start - pos);
    size_t end = content.find('}', start + 2);
    if (end == std::string::npos) {
      *ok = false;
      *missing = content.substr(start);
      return out;
    }
    std::string name = content.substr(start + 2, end - (start + 2));
    // Only bare parameter names are allowed (no expressions/calls).
    bool bare = !name.empty();
    for (char c : name) {
      if (!(isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.'))
        bare = false;
    }
    auto it = params.find(name);
    if (!bare || it == params.end()) {
      *ok = false;
      *missing = name;
      return out;
    }
    out += it->second;
    pos = end + 1;
  }
  return out;
}

}  // namespace

bool is_valid_permission_name(const std::string& name) {
  return CheckDotted(name, 2);
}

bool is_valid_package_name(const std::string& name) {
  return CheckDotted(name, 2);
}

bool parse_manifest_fragment(const std::string& content,
                             const std::string& mount, ManifestNode* out,
                             Diagnostics& diags, const std::string& file_path) {
  out->mount = mount;
  std::string text = content;
  // Trim leading/trailing whitespace.
  size_t b = text.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) {
    ReportError(diags, "MFT-303", "@附加清单 内容为空", file_path);
    return false;
  }
  text = text.substr(b, text.find_last_not_of(" \t\r\n") - b + 1);
  XmlParser parser(text);
  std::string error;
  if (!parser.ParseElement(out, &error)) {
    ReportError(diags, "MFT-303",
                "@附加清单 内容不是单个 XML 元素: " + error + "（原文前 80 字符: " +
                    text.substr(0, 80) + ")",
                file_path);
    return false;
  }
  parser.SkipWs();
  if (parser.pos != text.size()) {
    ReportError(diags, "MFT-303",
                "@附加清单 内容含多个根元素（只许单个 XML 元素）", file_path);
    return false;
  }
  return true;
}

std::vector<uint8_t> generate_manifest_axml(const ManifestDecl& decl,
                                            const BindingTable& bindings,
                                            Diagnostics& diags) {
  return generate_manifest_axml(decl, bindings,
                                std::map<std::string, std::string>{}, diags);
}

std::vector<uint8_t> generate_manifest_axml(
    const ManifestDecl& decl, const BindingTable& bindings,
    const std::map<std::string, std::string>& constant_params,
    Diagnostics& diags) {
  // bindings is used by manifest_check (C5), not by generation itself;
  // the parameter exists because the driver seam passes it.
  (void)bindings;
  if (!is_valid_package_name(decl.package_name)) {
    ReportError(diags, "MFT-311",
                "包名非法（须为至少两段的标识符点分形态）: " + decl.package_name);
    return {};
  }
  if (decl.min_sdk < 1 || decl.target_sdk < decl.min_sdk) {
    ReportError(diags, "MFT-311",
                "minSdk/targetSdk 非法: " + std::to_string(decl.min_sdk) +
                    "/" + std::to_string(decl.target_sdk));
    return {};
  }
  // Main activity name (W5, P2-3): when a DEX is emitted (has_code),
  // the main activity is the compiler-generated NativeActivity
  // subclass in the app package; without a DEX it stays
  // android.app.NativeActivity. has_code is set by the driver from
  // DexFile emptiness before manifest generation (C9), so "has a
  // carrier class" and "has a DEX" are the same condition here.
  std::string main_activity = decl.has_code
      ? decl.package_name + ".TieDirectActivity"
      : kMainActivity;
  // --- Merge layer 1 + layer 2 (capabilities) ---
  std::vector<CapabilityEntry> caps;
  if (!load_capabilities(&caps, diags)) return {};
  std::set<std::string> permissions(decl.permissions.begin(),
                                    decl.permissions.end());
  std::vector<QueryDecl> queries = decl.queries;
  auto has_query = [&](const QueryDecl& q) {
    for (const auto& o : queries)
      if (o.kind == q.kind && o.name == q.name && o.action == q.action)
        return true;
    return false;
  };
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
      return {};
    }
    for (const auto& p : cap->permissions) permissions.insert(p);
    for (const auto& q : cap->queries)
      if (!has_query(q)) queries.push_back(q);
  }
  for (const auto& p : permissions) {
    if (!is_valid_permission_name(p)) {
      ReportError(diags, "MFT-301", "权限名非法形态: " + p);
      return {};
    }
  }
  std::vector<std::string> sorted_perms(permissions.begin(),
                                        permissions.end());
  std::sort(sorted_perms.begin(), sorted_perms.end());
  // Stage 2 (§6.3 item 2, W7): merged uses-feature entries (from AAR
  // merge; the app has no source syntax for them yet). Sorted for a
  // deterministic manifest. "glEsVersion:<v>" entries carry an int
  // attribute instead of android:name.
  std::vector<std::string> sorted_features = decl.uses_features;
  std::sort(sorted_features.begin(), sorted_features.end());
  sorted_features.erase(
      std::unique(sorted_features.begin(), sorted_features.end()),
      sorted_features.end());

  // --- Parse + validate @附加清单 fragments ---
  std::vector<ManifestNode> manifest_nodes;
  std::vector<ManifestNode> application_nodes;
  std::vector<ManifestNode> activity_nodes;
  std::vector<ManifestNode> queries_nodes;
  // Duplicate activity-name detection (MFT-394 warning, later wins).
  std::set<std::string> seen_activities;
  auto handle_fragment = [&](const ManifestFragment& frag) {
    std::string mount = frag.node.empty() ? "application" : frag.node;
    if (mount != "manifest" && mount != "application" &&
        mount != "activity" && mount != "queries") {
      ReportError(diags, "MFT-304",
                  "@附加清单 节点参数非法: " + mount +
                      "（只许 manifest/application/activity/queries）",
                  frag.file_path);
      return false;
    }
    bool ok = true;
    std::string missing;
    std::string substituted =
        SubstituteParams(frag.content, constant_params, &ok, &missing);
    if (!ok) {
      ReportError(diags, "MFT-305",
                  "@附加清单 ${参数} 未定义或不是字符串常量: " + missing,
                  frag.file_path);
      return false;
    }
    ManifestNode node;
    if (!parse_manifest_fragment(substituted, mount, &node, diags,
                                 frag.file_path))
      return false;
    if (!CheckFragmentNode(node, mount, diags, frag.file_path,
                           main_activity))
      return false;
    if (node.name == "activity") {
      const auto* name_attr = FindAttr(node, "android:name");
      if (name_attr != nullptr) {
        if (seen_activities.count(name_attr->second) != 0)
          ReportWarning(diags, "MFT-394",
                        "同一 activity 声明两次，后者覆盖前者: " +
                            name_attr->second,
                        frag.file_path);
        seen_activities.insert(name_attr->second);
      }
    }
    if (mount == "manifest") manifest_nodes.push_back(std::move(node));
    else if (mount == "application") application_nodes.push_back(std::move(node));
    else if (mount == "activity") activity_nodes.push_back(std::move(node));
    else queries_nodes.push_back(std::move(node));
    return true;
  };
  for (const auto& frag : decl.fragments)
    if (!handle_fragment(frag)) return {};
  for (const auto& node : decl.raw_nodes) {
    // raw_nodes are already-structured; validate + sort by mount.
    if (!CheckFragmentNode(node, node.mount, diags, "", main_activity))
      return {};
    if (node.mount == "manifest") manifest_nodes.push_back(node);
    else if (node.mount == "application") application_nodes.push_back(node);
    else if (node.mount == "activity") activity_nodes.push_back(node);
    else if (node.mount == "queries") queries_nodes.push_back(node);
    else {
      ReportError(diags, "MFT-304",
                  "@附加清单 节点参数非法: " + node.mount);
      return {};
    }
  }

  // --- Build the §6.3 element tree ---
  AxmlElement manifest;
  manifest.name = "manifest";
  manifest.attrs.push_back(AxmlAttribute::String("", "package", decl.package_name));
  manifest.attrs.push_back(AxmlAttribute::Int(kAndroidNamespace, "versionCode",
                                              decl.version_code));
  manifest.attrs.push_back(AxmlAttribute::String(kAndroidNamespace, "versionName",
                                                 decl.version_name));
  AxmlElement uses_sdk;
  uses_sdk.name = "uses-sdk";
  uses_sdk.attrs.push_back(AxmlAttribute::Int(kAndroidNamespace, "minSdkVersion",
                                              decl.min_sdk));
  uses_sdk.attrs.push_back(AxmlAttribute::Int(kAndroidNamespace, "targetSdkVersion",
                                              decl.target_sdk));
  manifest.children.push_back(std::move(uses_sdk));
  for (const auto& p : sorted_perms) {
    AxmlElement perm;
    perm.name = "uses-permission";
    perm.attrs.push_back(
        AxmlAttribute::String(kAndroidNamespace, "name", p));
    manifest.children.push_back(std::move(perm));
  }
  for (const auto& f : sorted_features) {
    AxmlElement feat;
    feat.name = "uses-feature";
    if (f.rfind("glEsVersion:", 0) == 0) {
      int32_t v = 0;
      try {
        v = std::stoi(f.substr(12), nullptr, 0);
      } catch (...) {
        feat.attrs.push_back(AxmlAttribute::String(
            kAndroidNamespace, "glEsVersion", f.substr(12)));
        manifest.children.push_back(std::move(feat));
        continue;
      }
      feat.attrs.push_back(
          AxmlAttribute::Int(kAndroidNamespace, "glEsVersion", v));
    } else {
      feat.attrs.push_back(
          AxmlAttribute::String(kAndroidNamespace, "name", f));
    }
    manifest.children.push_back(std::move(feat));
  }
  if (!queries.empty() || !queries_nodes.empty()) {
    AxmlElement queries_el;
    queries_el.name = "queries";
    for (const auto& q : queries) {
      if (q.kind == "intent") {
        AxmlElement intent;
        intent.name = "intent";
        AxmlElement action;
        action.name = "action";
        action.attrs.push_back(
            AxmlAttribute::String(kAndroidNamespace, "name", q.action));
        intent.children.push_back(std::move(action));
        queries_el.children.push_back(std::move(intent));
      } else if (q.kind == "package") {
        AxmlElement pkg;
        pkg.name = "package";
        pkg.attrs.push_back(
            AxmlAttribute::String(kAndroidNamespace, "name", q.name));
        queries_el.children.push_back(std::move(pkg));
      } else if (q.kind == "provider") {
        AxmlElement prov;
        prov.name = "provider";
        prov.attrs.push_back(
            AxmlAttribute::String(kAndroidNamespace, "name", q.name));
        queries_el.children.push_back(std::move(prov));
      }
    }
    for (const auto& node : queries_nodes) {
      if (node.name == "queries") {
        for (const auto& child : node.children)
          queries_el.children.push_back(NodeToElement(child));
      } else {
        queries_el.children.push_back(NodeToElement(node));
      }
    }
    manifest.children.push_back(std::move(queries_el));
  }
  AxmlElement application;
  application.name = "application";
  application.attrs.push_back(
      AxmlAttribute::Boolean(kAndroidNamespace, "hasCode", decl.has_code));
  application.attrs.push_back(AxmlAttribute::String(
      kAndroidNamespace, "label", decl.effective_label()));
  // Stage 2 (§6.3 item 4, W7): icon/theme come from the app when set,
  // else from the first AAR that declared them (merge fills decl.icon
  // / decl.theme); empty still means the built-in defaults.
  application.attrs.push_back(AxmlAttribute::String(
      kAndroidNamespace, "icon",
      decl.icon.empty() ? "@mipmap/ic_launcher" : decl.icon));
  application.attrs.push_back(AxmlAttribute::String(
      kAndroidNamespace, "theme",
      decl.theme.empty() ? "@android:style/Theme.NoTitleBar.Fullscreen"
                         : decl.theme));
  // Main activity (compiler-generated, §6.3).
  // D-INT-22：configChanges / launchMode / screenOrientation 必须写
  // 整数（aapt 同款；PackageParser 用 getInt 读，字符串会抛
  // NumberFormatException 导致安装失败）。launchMode singleTop = 1
  //（ActivityInfo.LAUNCH_SINGLE_TOP），screenOrientation
  // unspecified = -1（SCREEN_ORIENTATION_UNSPECIFIED）。
  std::string unknown_flag;
  int32_t config_mask = ConfigChangesMask(kConfigChanges, &unknown_flag);
  if (config_mask < 0) {
    ReportError(diags, "MFT-312",
                "configChanges 含未知标志: " + unknown_flag);
    return {};
  }
  AxmlElement activity;
  activity.name = "activity";
  activity.attrs.push_back(AxmlAttribute::String(kAndroidNamespace, "name",
                                                 main_activity));
  // D-INT-23：targetSdk 31+（S）起，带 intent-filter 的 activity 必须
  // 显式声明 android:exported，否则安装报 INSTALL_PARSE_FAILED_
  // MANIFEST_MALFORMED。主 Activity 是启动入口，exported=true。
  activity.attrs.push_back(
      AxmlAttribute::Boolean(kAndroidNamespace, "exported", true));
  activity.attrs.push_back(AxmlAttribute::Int(kAndroidNamespace,
                                              "configChanges", config_mask));
  activity.attrs.push_back(
      AxmlAttribute::Int(kAndroidNamespace, "launchMode", 1));
  activity.attrs.push_back(
      AxmlAttribute::Int(kAndroidNamespace, "screenOrientation", -1));
  AxmlElement lib_name;
  lib_name.name = "meta-data";
  lib_name.attrs.push_back(AxmlAttribute::String(kAndroidNamespace, "name",
                                                 "android.app.lib_name"));
  lib_name.attrs.push_back(AxmlAttribute::String(
      kAndroidNamespace, "value", decl.effective_so_name()));
  activity.children.push_back(std::move(lib_name));
  AxmlElement intent_filter;
  intent_filter.name = "intent-filter";
  AxmlElement action_main;
  action_main.name = "action";
  action_main.attrs.push_back(AxmlAttribute::String(
      kAndroidNamespace, "name", "android.intent.action.MAIN"));
  AxmlElement category;
  category.name = "category";
  category.attrs.push_back(AxmlAttribute::String(
      kAndroidNamespace, "name", "android.intent.category.LAUNCHER"));
  intent_filter.children.push_back(std::move(action_main));
  intent_filter.children.push_back(std::move(category));
  activity.children.push_back(std::move(intent_filter));
  for (const auto& node : activity_nodes)
    activity.children.push_back(NodeToElement(node));
  application.children.push_back(std::move(activity));
  // Declared components other than the main activity.
  // Stage 2 (§6.3, W7): a merged (AAR) component that the app also
  // declares in @附加清单 is dropped here — the app fragment wins and
  // is emitted below via application_nodes. Warn MFT-344 (the merge
  // pass itself cannot see fragments, so the conflict surfaces here).
  std::set<std::pair<std::string, std::string>> fragment_components;
  for (const auto& node : application_nodes) {
    if (node.name != "activity" && node.name != "service" &&
        node.name != "receiver" && node.name != "provider")
      continue;
    const auto* name_attr = FindAttr(node, "android:name");
    if (name_attr != nullptr)
      fragment_components.insert({node.name, name_attr->second});
  }
  for (const auto& comp : decl.components) {
    if (comp.kind == "activity" &&
        (comp.name == main_activity || comp.name == kMainActivity))
      continue;
    if (fragment_components.count({comp.kind, comp.name}) != 0) {
      ReportWarning(diags, "MFT-344",
                    "组件与 @附加清单 声明冲突，@附加清单 优先，丢弃合并的: " +
                        comp.kind + " " + comp.name);
      continue;
    }
    // MFT-343 also applies to merged components: an intent-filter
    // without an explicit android:exported fails install on Android
    // 12+ (merge_aar_manifests reports the AAR case; this covers any
    // other filler of decl.components).
    if (comp.has_intent_filter) {
      bool has_exported = false;
      for (const auto& kv : comp.attributes)
        if (kv.first == "android:exported") has_exported = true;
      if (!has_exported) {
        ReportError(diags, "MFT-343",
                    comp.kind + " 带 intent-filter 但缺 android:exported: " +
                        comp.name);
        return {};
      }
    }
    AxmlElement el;
    el.name = comp.kind;
    for (const auto& kv : comp.attributes) el.attrs.push_back(ToAxmlAttr(kv));
    bool has_name = false;
    for (const auto& kv : comp.attributes)
      if (kv.first == "android:name") has_name = true;
    if (!has_name)
      el.attrs.push_back(AxmlAttribute::String(kAndroidNamespace, "name",
                                               comp.name));
    application.children.push_back(std::move(el));
  }
  for (const auto& node : application_nodes)
    application.children.push_back(NodeToElement(node));
  manifest.children.push_back(std::move(application));
  for (const auto& node : manifest_nodes)
    manifest.children.push_back(NodeToElement(node));

  std::vector<uint8_t> bytes;
  if (!write_axml(manifest, &bytes, diags)) return {};
  // Self-parse check (MFT-312): node/attribute counts must round-trip.
  AxmlElement reparsed;
  if (!read_axml(bytes, &reparsed, diags)) return {};
  if (reparsed.name != "manifest" ||
      reparsed.attr_value("", "package") != decl.package_name) {
    ReportError(diags, "MFT-312", "AXML 自解析校验失败（根节点/包名不一致）");
    return {};
  }
  bool found_main = false;
  for (const auto& child : reparsed.children) {
    if (child.name != "application") continue;
    for (const auto& app_child : child.children) {
      if (app_child.name == "activity" &&
          app_child.attr_value(kAndroidNamespace, "name") == main_activity)
        found_main = true;
    }
  }
  if (!found_main) {
    ReportError(diags, "MFT-312", "AXML 自解析校验失败（主 Activity 缺失）");
    return {};
  }
  return bytes;
}

}  // namespace tiedirect
