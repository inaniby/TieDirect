// manifest_collect.cpp -- @附加权限 / @附加清单 collection.
#include "manifest_collect.h"

#include <cctype>

#include "ast_util.h"
#include "common/source_table.h" 

namespace tiedirect {

namespace {
// Strip one pair of surrounding double quotes, if present.
std::string unquote(const std::string& s) {
  if (s.size() >= 2 && s.front() == '"' && s.back() == '"')
    return s.substr(1, s.size() - 2);
  return s;
}
// Annotation args arrive as raw text; for @附加清单 the annotation is
// written `@附加清单("...", 节点="activity")`, i.e. args[0] is the XML
// text and one arg carries the 节点=... key.
bool split_key_value(const std::string& arg, std::string& key,
                     std::string& value) {
  size_t eq = arg.find('=');
  if (eq == std::string::npos) return false;
  key = arg.substr(0, eq);
  value = unquote(arg.substr(eq + 1));
  // Trim spaces around the key.
  size_t a = key.find_first_not_of(" \t");
  size_t b = key.find_last_not_of(" \t");
  if (a == std::string::npos) return false;
  key = key.substr(a, b - a + 1);
  return true;
}
}  // namespace

const std::vector<std::string>& capability_permissions(
    const std::string& capability) {
  static const std::vector<std::string> kEmpty;
  static const std::vector<std::string> kNotify = {
      "android.permission.POST_NOTIFICATIONS"};
  static const std::vector<std::string> kLocation = {
      "android.permission.ACCESS_FINE_LOCATION",
      "android.permission.ACCESS_COARSE_LOCATION"};
  static const std::vector<std::string> kCamera = {
      "android.permission.CAMERA"};
  static const std::vector<std::string> kWifi = {
      "android.permission.ACCESS_WIFI_STATE",
      "android.permission.CHANGE_WIFI_STATE"};
  static const std::vector<std::string> kTts = {};
  static const std::vector<std::string> kSensor = {
      "android.permission.BODY_SENSORS"};
  if (capability == "通知") return kNotify;
  if (capability == "定位") return kLocation;
  if (capability == "相机") return kCamera;
  if (capability == "Wifi" || capability == "无线网络") return kWifi;
  if (capability == "语音合成") return kTts;
  if (capability == "传感器") return kSensor;
  return kEmpty;
}

void ManifestCollector::collect_from_class(const ClassDecl& cls,
                                           const std::string& file_path) {
  for (const Annotation* ann : cls.annotations)
    if (ann != nullptr) collect_annotation(*ann, cls.range, file_path);
  for (AstNode* member : cls.members) {
    if (member == nullptr) continue;
    if (auto* m = dynamic_cast<MethodDecl*>(member)) {
      collect_from_method(*m, file_path);
    } else if (auto* pr = dynamic_cast<PropertyReadDecl*>(member)) {
      for (const Annotation* ann : pr->annotations)
        if (ann != nullptr)
          collect_annotation(*ann, pr->range, file_path);
    } else if (auto* pw = dynamic_cast<PropertyWriteDecl*>(member)) {
      for (const Annotation* ann : pw->annotations)
        if (ann != nullptr)
          collect_annotation(*ann, pw->range, file_path);
    } else if (auto* e = dynamic_cast<EventBlockDecl*>(member)) {
      for (const Annotation* ann : e->annotations)
        if (ann != nullptr)
          collect_annotation(*ann, e->range, file_path);
    }
  }
}

void ManifestCollector::collect_from_method(const MethodDecl& m,
                                            const std::string& file_path) {
  for (const Annotation* ann : m.annotations)
    if (ann != nullptr) collect_annotation(*ann, m.range, file_path);
}

void ManifestCollector::add_capability(const std::string& name,
                                       SourceRange range,
                                       const std::string& file_path) {
  (void)range;
  (void)file_path;
  if (!decl_.has_capability(name)) decl_.capabilities.push_back(name);
}

bool ManifestCollector::collect_annotation(const Annotation& ann,
                                           SourceRange range,
                                           const std::string& file_path) {
  if (ann.name == "附加权限") {
    std::vector<std::string> args = annotation_args_texts(ann);
    if (args.empty()) {
      diags_.error("MFT-301", "@附加权限须带一个权限名字符串", range,
                   file_path);
      return false;
    }
    bool ok = true;
    for (const std::string& arg : args)
      if (!collect_permission_arg(arg, range, file_path)) ok = false;
    return ok;
  }
  if (ann.name == "附加清单") return collect_fragment(ann, range, file_path);
  // D-INT-72: @附加能力("语音合成") 等——声明 capabilities.def 里的
  // 能力（中文名，见 capability_permissions 的中文键）。此前只有
  // add_capability 定义、无任何调用方，capabilities.def 的 tts 行
  // （queries TTS_SERVICE）是死代码，tts-demo 清单缺 <queries>，
  // Android 11+ 上 TextToSpeech 绑不上引擎、onInit 回 -1。
  if (ann.name == "附加能力") {
    std::vector<std::string> args = annotation_args_texts(ann);
    if (args.empty()) {
      diags_.error("MFT-301", "@附加能力须带一个能力名字符串", range,
                   file_path);
      return false;
    }
    for (const std::string& arg : args) {
      std::string name = unquote(arg);
      if (name.empty()) {
        diags_.error("MFT-301", "@附加能力能力名为空", range, file_path);
        return false;
      }
      add_capability(name, range, file_path);
    }
    return true;
  }
  return true;  // other annotations are not Manifest business
}

bool ManifestCollector::collect_permission_arg(const std::string& arg,
                                              SourceRange range,
                                              const std::string& file_path) {
  std::string name = unquote(arg);
  // Permission names: dotted identifiers (MFT-301 on illegal shape).
  bool ok = !name.empty();
  if (ok) {
    if (!(std::isalpha(static_cast<unsigned char>(name.front())) ||
          name.front() == '_'))
      ok = false;
    for (char c : name) {
      if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' ||
            c == '_')) {
        ok = false;
        break;
      }
    }
    if (name.find("..") != std::string::npos) ok = false;
  }
  if (!ok) {
    diags_.error("MFT-301", "权限名非法形态“" + name + "”", range, file_path);
    return false;
  }
  decl_.add_permission(name);
  return true;
}

bool ManifestCollector::is_single_element(const std::string& xml) {
  // Trim whitespace.
  size_t a = xml.find_first_not_of(" \t\r\n");
  size_t b = xml.find_last_not_of(" \t\r\n");
  if (a == std::string::npos) return false;
  std::string s = xml.substr(a, b - a + 1);
  if (s.front() != '<' || s.back() != '>') return false;
  // One root element: scan tag depth; the depth must return to 0 exactly
  // at the final '>' and never before (ignoring <?...?> / <!--...-->).
  int depth = 0;
  bool seen_root_close = false;
  for (size_t i = 0; i < s.size();) {
    if (s[i] != '<') {
      ++i;
      continue;
    }
    if (i + 1 < s.size() && s[i + 1] == '?') {
      size_t end = s.find("?>", i + 2);
      if (end == std::string::npos) return false;
      i = end + 2;
      continue;
    }
    if (i + 1 < s.size() && s[i + 1] == '!') {
      size_t end = s.find('>', i + 2);
      if (end == std::string::npos) return false;
      i = end + 1;
      continue;
    }
    bool closing = i + 1 < s.size() && s[i + 1] == '/';
    size_t end = s.find('>', i);
    if (end == std::string::npos) return false;
    bool self_close = end > i && s[end - 1] == '/';
    if (closing) {
      --depth;
      if (depth == 0) seen_root_close = true;
      if (depth < 0) return false;
    } else if (!self_close) {
      ++depth;
    } else if (depth == 0) {
      seen_root_close = true;  // a lone self-closed root element
    }
    if (seen_root_close && end != s.size() - 1) {
      // Trailing content after the root element closed.
      std::string rest = s.substr(end + 1);
      if (rest.find_first_not_of(" \t\r\n") != std::string::npos)
        return false;
    }
    i = end + 1;
  }
  return depth == 0 && seen_root_close;
}

bool ManifestCollector::collect_fragment(const Annotation& ann,
                                         SourceRange range,
                                         const std::string& file_path) {
  std::vector<std::string> args = annotation_args_texts(ann);
  if (args.empty()) {
    diags_.error("MFT-303", "@附加清单内容非单个 XML 元素", range, file_path);
    return false;
  }
  std::string content = args[0];
  std::string node;
  for (size_t i = 1; i < args.size(); ++i) {
    std::string key, value;
    if (split_key_value(args[i], key, value) && key == "节点")
      node = value;
  }
  if (node.empty()) {
    diags_.error("MFT-304", "@附加清单的 节点 参数值非法（须写节点名）",
                 range, file_path);
    return false;
  }
  if (node == "uses-sdk") {
    diags_.error("MFT-302", "@附加清单 里不允许写 uses-sdk 节点", range,
                 file_path);
    return false;
  }
  if (!is_single_element(content)) {
    diags_.error("MFT-303", "@附加清单内容非单个 XML 元素", range, file_path);
    return false;
  }
  decl_.fragments.push_back(ManifestFragment{node, content, range, file_path});
  return true;
}

bool ManifestCollector::validate() {
  bool ok = true;
  for (const std::string& cap : decl_.capabilities) {
    for (const std::string& perm : capability_permissions(cap)) {
      if (!decl_.has_permission(perm)) {
        diags_.error("MFT-321",
                     "声明了能力“" + cap + "”但缺对应权限“" + perm + "”",
                     make_range(0, 1, 1), "");
        ok = false;
      }
    }
  }
  return ok;
}

}  // namespace tiedirect
