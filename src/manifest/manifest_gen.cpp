// Manifest generation: three-layer merge + fragment checks + AXML.
#include "manifest/manifest_gen.h"

#include <algorithm>
#include <cctype>
#include <set>

#include "binding/resource_pool.h"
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
  // Stage 3 (W9): fragment attributes are plain text, but Android reads
  // boolean attributes through TypedArray.getBoolean, which only honors
  // TYPE_INT_BOOLEAN (0x12) — a TYPE_STRING "true"/"false" is coerced
  // via Integer.decode and falls back to the default, so a fragment
  // `android:exported="true"` would silently read as false on device
  // (developer.android.com, TypedArray.getBoolean). Emit the boolean
  // type for the known boolean android: attributes when the value is
  // literally "true"/"false" (any other value stays a string; the
  // fragment validator rejects non-boolean `exported` with MFT-348).
  // The main activity already uses Boolean (D-INT-23); this makes
  // fragment-declared components behave the same.
  if (ns == kAndroidNamespace) {
    static const char* kBoolAttrs[] = {
        "exported", "enabled", "debuggable", "hasCode", "persistent",
        "multiprocess", "grantUriPermissions", "allowBackup", "largeHeap",
        "supportsRtl", "extractNativeLibs", "usesCleartextTraffic",
        "resizeableActivity", "directBootAware",
        "requestLegacyExternalStorage", "required",
    };
    for (const char* b : kBoolAttrs) {
      if (bare == b) {
        if (kv.second == "true")
          return AxmlAttribute::Boolean(ns, bare, true);
        if (kv.second == "false")
          return AxmlAttribute::Boolean(ns, bare, false);
        break;
      }
    }
  }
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
                       const std::string& main_activity,
                       const std::string& package_name) {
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
  // Stage 3 (W9): android:exported is install-critical (Android 12+
  // rule) and is emitted as a real boolean (see ToAxmlAttr), so a
  // non-boolean value is a compile-time error, not a silent default.
  if (node.name == "activity" || node.name == "service" ||
      node.name == "receiver" || node.name == "provider") {
    const auto* exported = FindAttr(node, "android:exported");
    if (exported != nullptr && exported->second != "true" &&
        exported->second != "false")
      return err("MFT-348", node.name +
                                " 的 android:exported 只许 \"true\"/\"false\"，出现 " +
                                exported->second);
  }
  // Stage 3 (W9): a <provider> without authorities is unusable —
  // the platform has no default and requires at least one authority
  // (developer.android.com, <provider> element docs).
  if (node.name == "provider") {
    const auto* authorities = FindAttr(node, "android:authorities");
    if (authorities == nullptr || authorities->second.empty())
      return err("MFT-347", "provider 须带 android:authorities 属性（至少一个 authority）");
  }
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
  // Stage 3 (W9, §7.3, S3-N22): static <receiver> is delivered —
  // the stage-2 MFT-301 "第 3 阶段交付" refusal is retired (the code
  // MFT-301 itself is kept, C-18: old codes are never reused or
  // deleted; it still covers the other shape errors above and below).
  // A static receiver must declare android:exported AND carry an
  // intent-filter (either missing is MFT-345), and its class must be
  // the compiler-generated TieDirectReceiver (MFT-346 otherwise — a
  // user-written receiver class is stage-4 stdlib-migration work, not
  // stage 3; no compiler-generated subclass exists yet, so the check
  // is exact-name, relative ".TieDirectReceiver" included).
  // onReceive goes through the same dispatch as dynamic registration
  // (#获得广播, stage-2 §3.1 mapping unchanged): the carrier
  // TieDirectReceiver.onReceive forwards to nativeOnBroadcast, and
  // td_on_broadcast fires by action lookup — so a static receiver and
  // a dynamic registration for the same action BOTH receive the
  // broadcast (Android semantics, no dedup).
  if (node.name == "receiver" && mount == "application") {
    const auto* name_attr = FindAttr(node, "android:name");
    bool has_exported = FindAttr(node, "android:exported") != nullptr;
    bool has_filter = false;
    for (const auto& child : node.children)
      if (child.name == "intent-filter") has_filter = true;
    if (!has_exported || !has_filter) {
      std::string missing;
      if (!has_exported) missing = "android:exported";
      if (!has_filter) {
        if (!missing.empty()) missing += " 与 ";
        missing += "intent-filter";
      }
      return err("MFT-345", "静态 receiver 缺 " + missing +
                                "（两者必填）");
    }
    if (name_attr != nullptr) {
      std::string resolved =
          resolve_component_name(name_attr->second, package_name);
      if (resolved != package_name + ".TieDirectReceiver")
        return err("MFT-346",
                   "静态 receiver 的类须为编译器生成的 TieDirectReceiver（" +
                       package_name +
                       ".TieDirectReceiver），用户自写接收器类第 4 段再支持： " +
                       name_attr->second);
    }
  }
  // Stage 2 (§1.2.4, W7): a component with an intent-filter must
  // explicitly declare android:exported (Android 12+ install rule;
  // stage 1 only enforced it for the main Activity, D-INT-23).
  // Stage 3 (W9): provider joins the rule (it was missing — a
  // provider with an intent-filter and no exported failed install the
  // same way); receiver is covered by the stricter MFT-345 above.
  if ((node.name == "activity" || node.name == "service" ||
       node.name == "provider") &&
      FindAttr(node, "android:exported") == nullptr) {
    for (const auto& child : node.children) {
      if (child.name == "intent-filter")
        return err("MFT-343", node.name +
                                  " 带 intent-filter 但缺 android:exported");
    }
  }
  // An intent-filter only carries action/category/data, and an
  // action/category without android:name matches nothing. Used both
  // for a root intent-filter (activity mount) and for one nested
  // inside a component (the recursion below).
  auto check_intent_filter = [&](const ManifestNode& filter) {
    for (const auto& child : filter.children) {
      if (child.name != "action" && child.name != "category" &&
          child.name != "data")
        return err("MFT-301", "intent-filter 的子元素只许 action/category/data，出现 " +
                                  child.name);
      // Stage 3 (W9): an action/category without android:name is a
      // no-op entry (the platform matches on the name); reject it
      // with the same "must carry android:name" code as components.
      if ((child.name == "action" || child.name == "category") &&
          FindAttr(child, "android:name") == nullptr)
        return err("MFT-306",
                   "intent-filter 的 " + child.name +
                       " 须带 android:name 属性");
    }
    return true;
  };
  if (node.name == "intent-filter") {
    if (!check_intent_filter(node)) return false;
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
  // Recurse: children of application-mounted component fragments.
  // Stage 3 (W9): provider was missing here — any child passed
  // unchecked. Its allowed set is the platform's (<provider> docs):
  // meta-data, intent-filter, grant-uri-permission, path-permission,
  // property. A nested intent-filter gets the same validation as a
  // root one (action/category/data + android:name).
  for (const auto& child : node.children) {
    if (node.name == "activity" || node.name == "service" ||
        node.name == "receiver") {
      if (child.name != "meta-data" && child.name != "intent-filter")
        return err("MFT-301", node.name + " 的子元素只许 meta-data/intent-filter，出现 " +
                                 child.name);
    } else if (node.name == "provider") {
      if (child.name != "meta-data" && child.name != "intent-filter" &&
          child.name != "grant-uri-permission" &&
          child.name != "path-permission" && child.name != "property")
        return err("MFT-301",
                   "provider 的子元素只许 meta-data/intent-filter/"
                   "grant-uri-permission/path-permission/property，出现 " +
                       child.name);
    }
    if (child.name == "intent-filter" &&
        !check_intent_filter(child))
      return false;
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

std::string resolve_component_name(const std::string& name,
                                   const std::string& package_name) {
  if (!name.empty() && name[0] == '.') return package_name + name;
  return name;
}

std::vector<StaticReceiverInfo> collect_static_receivers(
    const ManifestDecl& decl, const std::string& package_name) {
  std::vector<StaticReceiverInfo> out;
  std::string generated = package_name + ".TieDirectReceiver";
  auto collect_node = [&](const ManifestNode& node,
                          const std::string& mount) {
    if (mount != "application" || node.name != "receiver") return;
    const auto* name_attr = FindAttr(node, "android:name");
    if (name_attr == nullptr) return;
    if (resolve_component_name(name_attr->second, package_name) !=
        generated)
      return;
    StaticReceiverInfo info;
    info.name = generated;
    const auto* exported = FindAttr(node, "android:exported");
    if (exported != nullptr) info.exported = exported->second;
    for (const auto& child : node.children) {
      if (child.name != "intent-filter") continue;
      for (const auto& item : child.children) {
        if (item.name != "action") continue;
        const auto* action = FindAttr(item, "android:name");
        if (action != nullptr) info.actions.push_back(action->second);
      }
    }
    out.push_back(std::move(info));
  };
  for (const auto& frag : decl.fragments) {
    std::string mount = frag.node.empty() ? "application" : frag.node;
    ManifestNode node;
    Diagnostics tmp;  // Best-effort: generation reports bad fragments.
    if (!parse_manifest_fragment(frag.content, mount, &node, tmp,
                                 frag.file_path))
      continue;
    collect_node(node, mount);
  }
  for (const auto& node : decl.raw_nodes)
    collect_node(node, node.mount);
  return out;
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

// D-INT-129：把 decl.icon 的引用描述串解析为资源 ID（设计 §3.1）。
//   @mipmap/<名> / @drawable/<名> → 池 Find(type, name)
//   @android:mipmap/<名> / @android:drawable/<名> → 框架表
//   @0x<hex> → 框架 ID（0x01 包头，经框架表核对）或靠各 AAR 的 R.txt
//               反向还原 (type, name) 再池查
//   其它 → 非法
// 失败时记 MFT-351 并返回 false（调用方返回空，不出清单；
// 查不到不回退字符串——fail-closed）。
bool ResolveIconReference(const std::string& ref,
                          const BindingTable& bindings, int32_t* out_id,
                          Diagnostics& diags) {
  auto fail = [&](const std::string& msg) {
    ReportError(diags, "MFT-351",
                "启动器图标引用解析失败: " + ref + "（" + msg + "）");
    return false;
  };
  const ResourcePool* pool = bindings.resource_pool();
  // @0x……：旧 ID 形态。
  if (ref.rfind("@0x", 0) == 0 || ref.rfind("@0X", 0) == 0) {
    std::string hex = ref.substr(3);
    if (hex.empty() || hex.size() > 8) return fail("@0x 后不是合法十六进制");
    uint32_t old_id = 0;
    for (char c : hex) {
      if (!std::isxdigit(static_cast<unsigned char>(c)))
        return fail("@0x 后不是合法十六进制");
      old_id = old_id * 16 +
               static_cast<uint32_t>(std::isdigit(
                                         static_cast<unsigned char>(c))
                                         ? c - '0'
                                         : std::tolower(
                                               static_cast<unsigned char>(c)) -
                                               'a' + 10);
    }
    // 框架 ID（0x01 包头）：经框架表核对是已知图标即直接用。
    if ((old_id >> 24) == 0x01) {
      std::string name;
      if (FrameworkMipmapName(static_cast<int32_t>(old_id), &name) ||
          FrameworkDrawableName(static_cast<int32_t>(old_id), &name)) {
        *out_id = static_cast<int32_t>(old_id);
        return true;
      }
      return fail("框架表中无该图标 ID");
    }
    // 库 ID：靠各 AAR 的 R.txt 反向还原 (type, name)，再池查最终 ID。
    for (const RTable& table : bindings.rtables) {
      for (const ResourceEntry& e : table.entries) {
        if (e.kind != "int" || e.values.size() != 1 ||
            e.values[0] != old_id)
          continue;
        if (e.type != "mipmap" && e.type != "drawable")
          return fail("还原出的类型不是 mipmap/drawable（来自 " +
                      e.source_aar + "）");
        if (pool == nullptr) return fail("资源池未挂载，无法解析");
        const FinalResource* f = pool->Find(e.type, e.name);
        if (f == nullptr)
          return fail("池中无该资源（来自 " + e.source_aar + "，编译器 bug "
                                                     "形态）");
        *out_id = static_cast<int32_t>(f->final_id);
        return true;
      }
    }
    return fail("R.txt 中无该旧 ID，无法还原");
  }
  // @android:<type>/<名>：框架表。
  if (ref.rfind("@android:", 0) == 0) {
    std::string rest = ref.substr(9);
    size_t slash = rest.find('/');
    if (slash == std::string::npos) return fail("框架引用缺 / 分隔");
    std::string type = rest.substr(0, slash);
    std::string name = rest.substr(slash + 1);
    int32_t id = 0;
    if (type == "mipmap" && FrameworkMipmapId(name, &id)) {
      *out_id = id;
      return true;
    }
    if (type == "drawable" && FrameworkDrawableId(name, &id)) {
      *out_id = id;
      return true;
    }
    return fail("框架表中无该资源");
  }
  // @<type>/<名>：池查。
  if (ref.rfind("@", 0) == 0) {
    std::string rest = ref.substr(1);
    size_t slash = rest.find('/');
    if (slash == std::string::npos) return fail("引用缺 / 分隔");
    std::string type = rest.substr(0, slash);
    std::string name = rest.substr(slash + 1);
    if (type != "mipmap" && type != "drawable")
      return fail("图标只支持 mipmap/drawable 类型");
    if (pool == nullptr) return fail("资源池未挂载，无法解析");
    const FinalResource* f = pool->Find(type, name);
    if (f == nullptr) return fail("池中无该资源");
    *out_id = static_cast<int32_t>(f->final_id);
    return true;
  }
  return fail("不是 @ 引用形态");
}

std::vector<uint8_t> generate_manifest_axml(
    const ManifestDecl& decl, const BindingTable& bindings,
    const std::map<std::string, std::string>& constant_params,
    Diagnostics& diags) {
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
    // Stage 3 (W9): Android relative component names (a leading '.')
    // expand with the package; normalize before validation so the
    // MFT-345/346/347 checks and the C5 class lookup all see the
    // absolute form, and the emitted AXML carries it too.
    if (node.name == "activity" || node.name == "service" ||
        node.name == "receiver" || node.name == "provider") {
      for (auto& kv : node.attributes) {
        if (kv.first == "android:name")
          kv.second = resolve_component_name(kv.second, decl.package_name);
      }
    }
    if (!CheckFragmentNode(node, mount, diags, frag.file_path,
                           main_activity, decl.package_name))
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
  for (const auto& raw : decl.raw_nodes) {
    // raw_nodes are already-structured; validate + sort by mount.
    // Stage 3 (W9): relative component names expand with the package
    // (same normalization as fragments, above).
    ManifestNode node = raw;
    if (node.name == "activity" || node.name == "service" ||
        node.name == "receiver" || node.name == "provider") {
      for (auto& kv : node.attributes) {
        if (kv.first == "android:name")
          kv.second = resolve_component_name(kv.second, decl.package_name);
      }
    }
    if (!CheckFragmentNode(node, node.mount, diags, "", main_activity,
                           decl.package_name))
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
  // D-INT-129: icon 必须是 TYPE_REFERENCE（PackageParser 用
  // getResourceId 读，字符串返回 0 即被忽略——旧 bug）；查不到记
  // MFT-351，不回退字符串（fail-closed）。
  std::string icon_str =
      decl.icon.empty() ? "@mipmap/ic_launcher" : decl.icon;
  int32_t icon_id = 0;
  if (!ResolveIconReference(icon_str, bindings, &icon_id, diags))
    return {};
  application.attrs.push_back(AxmlAttribute::Reference(
      kAndroidNamespace, "icon", icon_str, icon_id));
  // D-INT-88: the theme must be a TYPE_REFERENCE, not a string.
  // PackageParser reads the theme with getResourceId, which returns 0
  // for a TYPE_STRING value, so a string "@android:style/..." is
  // ignored and the system falls back to its default theme — whose
  // title bar covered the WebView content (V8). Framework styles go
  // out as references (ids from axml's table, verified against API 35
  // android.jar + aapt2); app styles ("@style/...") and unknown
  // framework names keep the previous string form (no resource table
  // exists to resolve them to ids).
  std::string theme_str =
      decl.theme.empty() ? "@android:style/Theme.NoTitleBar.Fullscreen"
                         : decl.theme;
  int32_t theme_id = 0;
  if (theme_str.rfind("@android:style/", 0) == 0 &&
      FrameworkStyleId(theme_str.substr(15), &theme_id)) {
    application.attrs.push_back(AxmlAttribute::Reference(
        kAndroidNamespace, "theme", theme_str, theme_id));
  } else {
    application.attrs.push_back(
        AxmlAttribute::String(kAndroidNamespace, "theme", theme_str));
  }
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
  // D-INT-128（图标修法后续，2026-12-10）：activity 补 label，值与
  // 应用 label 相同（与 Aster 的 activity 一致；aapt2 对照包的
  // activity 无 label——本项是与 Aster 对齐，不是 aapt2 口径）。
  activity.attrs.push_back(AxmlAttribute::String(
      kAndroidNamespace, "label", decl.effective_label()));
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
  // D-INT-80: Activity mode writes no android.app.lib_name meta-data
  // — no NativeActivity reads it, and the .so is loaded by the
  // generated onCreate through System.loadLibrary. Native mode keeps
  // it (NativeActivity.loadNativeCode reads it to find the .so).
  if (decl.carrier_kind == CarrierKind::kNative) {
    AxmlElement lib_name;
    lib_name.name = "meta-data";
    lib_name.attrs.push_back(AxmlAttribute::String(kAndroidNamespace, "name",
                                                   "android.app.lib_name"));
    lib_name.attrs.push_back(AxmlAttribute::String(
        kAndroidNamespace, "value", decl.effective_so_name()));
    activity.children.push_back(std::move(lib_name));
  }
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
    // Stage 3 (W9): merged providers need authorities too (MFT-347);
    // the fragment path checks this in CheckFragmentNode.
    if (comp.kind == "provider") {
      bool has_authorities = false;
      for (const auto& kv : comp.attributes)
        if (kv.first == "android:authorities" && !kv.second.empty())
          has_authorities = true;
      if (!has_authorities) {
        ReportError(diags, "MFT-347",
                    "provider 须带 android:authorities 属性（至少一个 authority）: " +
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
