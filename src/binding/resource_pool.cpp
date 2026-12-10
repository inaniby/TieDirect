// 资源池（第 3 段 W8，设计 §6.2）。实测依据与偏差见 resource_pool.h。
#include "binding/resource_pool.h"

#include <algorithm>
#include <limits>
#include <map>
#include <set>

#include "manifest/axml.h"

namespace tiedirect {

const char* kResourceTypeWhitelist[] = {
    "anim", "animator", "attr", "bool", "color", "dimen", "drawable", "id",
    "integer", "interpolator", "layout", "mipmap", "plurals", "string",
    "style", "styleable", "xml",
};
const size_t kResourceTypeWhitelistCount =
    sizeof(kResourceTypeWhitelist) / sizeof(kResourceTypeWhitelist[0]);

bool IsResourceType(const std::string& type) {
  for (size_t i = 0; i < kResourceTypeWhitelistCount; ++i)
    if (type == kResourceTypeWhitelist[i]) return true;
  return false;
}

namespace {

// ---- 小工具 ----

bool StartsWith(const std::string& s, const std::string& prefix) {
  return s.size() >= prefix.size() &&
         s.compare(0, prefix.size(), prefix) == 0;
}

std::string NormalizeStyleName(const std::string& name) {
  std::string out = name;
  for (char& c : out)
    if (c == '.') c = '_';
  return out;
}

// res/ 内路径拆为 (类型目录基名, 文件 stem, 是否 values 目录)。
// 如 "drawable-hdpi/icon.9.png" → ("drawable", "icon", false)；
// "values-v21/themes.xml" → ("values", "", true)。
bool SplitResPath(const std::string& path, std::string* type_dir,
                  std::string* stem, bool* is_values_dir) {
  size_t slash = path.find('/');
  if (slash == std::string::npos) return false;
  std::string dir = path.substr(0, slash);
  std::string file = path.substr(slash + 1);
  *is_values_dir = StartsWith(dir, "values");
  size_t dash = dir.find('-');
  *type_dir = dash == std::string::npos ? dir : dir.substr(0, dash);
  // 去扩展名：".9.png" → 去 ".9.png"；普通 ".xml"/".png" → 去后缀。
  std::string base = file;
  if (base.size() > 6 &&
      base.compare(base.size() - 6, 6, ".9.png") == 0) {
    base = base.substr(0, base.size() - 6);
  } else {
    size_t dot = base.rfind('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
  }
  *stem = base;
  return true;
}

bool IsXmlFile(const std::string& path) {
  return path.size() > 4 &&
         path.compare(path.size() - 4, 4, ".xml") == 0;
}

// ---- 声明抽取 ----

// 从全部 res/ 条目抽出的声明集合（合并池口径；值附首个声明库）。
struct DeclaredSets {
  // (类型, 名) → 首个声明库。类型含值型（string/color/dimen/style/
  // bool/integer/plurals）与文件型（layout/drawable/anim/animator/
  // interpolator/xml）与 styleable（(styleable, 名)）。
  std::map<std::pair<std::string, std::string>, std::string> declared;
  // attr 名 → 首个声明库（<attr name>，不含 android: 前缀）。
  std::map<std::string, std::string> attrs;
  // id 名 → 首个声明库（@+id、<id name> 与 <item type="id">）。
  std::map<std::string, std::string> ids;
  // enum/flag 名 → 首个声明库（只作 `int id` 行的正向证据）。
  std::map<std::string, std::string> enum_ids;
};

// 一个 XML 元素的 (标签名, 属性表) 形态，供文本与 AXML 两路共用。
struct XmlElem {
  std::string tag;
  std::map<std::string, std::string> attrs;  // 属性名 → 值
};

// 按设计 §6.2 的映射规则把一个元素记入声明集。
void RecordXmlElement(const XmlElem& e, ResourceDeclarations* out) {
  auto get = [&](const char* k) -> std::string {
    auto it = e.attrs.find(k);
    return it == e.attrs.end() ? std::string() : it->second;
  };
  // 任意属性值里的 @+id/<名> 均为 id 声明证据。
  for (const auto& kv : e.attrs) {
    const std::string& v = kv.second;
    size_t p = 0;
    while ((p = v.find("@+id/", p)) != std::string::npos) {
      size_t s = p + 5;
      size_t t = s;
      while (t < v.size() &&
             (isalnum(static_cast<unsigned char>(v[t])) || v[t] == '_' ||
              v[t] == '.'))
        ++t;
      if (t > s) out->ids.push_back(v.substr(s, t - s));
      p = t;
    }
  }
  const std::string& tag = e.tag;
  std::string name = get("name");
  if (tag == "attr") {
    if (!name.empty() && !StartsWith(name, "android:"))
      out->attrs.push_back(name);
    return;
  }
  if (tag == "declare-styleable") {
    if (!name.empty())
      out->declared.emplace_back("styleable", name);
    return;
  }
  if (tag == "enum" || tag == "flag") {
    // aapt 会为 enum/flag 名发 `int id` 行（正向证据）；反向不要求
    // enum 名有行（id 行也可只来自 @+id）。
    if (!name.empty()) out->enum_names.push_back(name);
    return;
  }
  if (tag == "id") {
    // <id name="..."/> 是 values 里的 id 声明（与 <item type="id">
    // 同效，双向都认）。
    if (!name.empty()) out->ids.push_back(name);
    return;
  }
  if (tag == "item") {
    // 只有带 type 属性的 <item type="T" name="N"> 才是声明；<style>
    // 内的 <item name="..."> 是样式赋值，跳过。
    std::string type = get("type");
    if (!type.empty() && !name.empty())
      out->declared.emplace_back(type, name);
    return;
  }
  if (tag == "string" || tag == "color" || tag == "dimen" ||
      tag == "bool" || tag == "integer" || tag == "plurals") {
    if (!name.empty()) out->declared.emplace_back(tag, name);
    return;
  }
  if (tag == "style") {
    if (!name.empty())
      out->declared.emplace_back("style", NormalizeStyleName(name));
    return;
  }
}

// 文本 XML 扫描：去注释后逐元素解析标签名与属性。
void ExtractTextXml(const std::string& text, ResourceDeclarations* out) {
  // 去 <!-- ... --> 注释。
  std::string s;
  s.reserve(text.size());
  for (size_t i = 0; i < text.size();) {
    if (text.compare(i, 4, "<!--") == 0) {
      size_t e = text.find("-->", i + 4);
      if (e == std::string::npos) break;
      i = e + 3;
    } else {
      s += text[i++];
    }
  }
  size_t i = 0;
  while (i < s.size()) {
    size_t lt = s.find('<', i);
    if (lt == std::string::npos) break;
    size_t p = lt + 1;
    if (p >= s.size()) break;
    if (s[p] == '?' || s[p] == '!') {  // prolog / DOCTYPE：跳到 '>'
      size_t gt = s.find('>', p);
      if (gt == std::string::npos) break;
      i = gt + 1;
      continue;
    }
    if (s[p] == '/') {  // 闭标签
      size_t gt = s.find('>', p);
      if (gt == std::string::npos) break;
      i = gt + 1;
      continue;
    }
    size_t t = p;
    while (t < s.size() &&
           (isalnum(static_cast<unsigned char>(s[t])) || s[t] == '_' ||
            s[t] == '-' || s[t] == '.' || s[t] == ':'))
      ++t;
    if (t == p) {
      i = p + 1;
      continue;
    }
    XmlElem elem;
    elem.tag = s.substr(p, t - p);
    // 属性：name="v" / name='v'。
    p = t;
    while (p < s.size() && s[p] != '>') {
      while (p < s.size() &&
             (s[p] == ' ' || s[p] == '\t' || s[p] == '\n' ||
              s[p] == '\r' || s[p] == '/'))
        ++p;
      if (p >= s.size() || s[p] == '>') break;
      size_t a = p;
      while (p < s.size() &&
             (isalnum(static_cast<unsigned char>(s[p])) || s[p] == '_' ||
              s[p] == '-' || s[p] == '.' || s[p] == ':'))
        ++p;
      if (p == a) break;
      std::string aname = s.substr(a, p - a);
      while (p < s.size() &&
             (s[p] == ' ' || s[p] == '\t' || s[p] == '\n' ||
              s[p] == '\r'))
        ++p;
      if (p >= s.size() || s[p] != '=') continue;
      ++p;
      while (p < s.size() &&
             (s[p] == ' ' || s[p] == '\t' || s[p] == '\n' ||
              s[p] == '\r'))
        ++p;
      if (p >= s.size() || (s[p] != '"' && s[p] != '\'')) continue;
      char q = s[p++];
      size_t vs = p;
      while (p < s.size() && s[p] != q) ++p;
      std::string aval = s.substr(vs, p - vs);
      if (p < s.size()) ++p;
      // android: 前缀的属性名记为原名即可（attr 规则里再排除）。
      elem.attrs[aname] = aval;
    }
    RecordXmlElement(elem, out);
    size_t gt = s.find('>', p);
    if (gt == std::string::npos) break;
    i = gt + 1;
  }
}

// AXML 元素树递归抽取（与文本路同一规则）。
void ExtractAxmlElement(const AxmlElement& el, ResourceDeclarations* out) {
  XmlElem e;
  e.tag = el.name;
  for (const AxmlAttribute& a : el.attrs) {
    std::string aname = a.name;
    if (!a.ns_uri.empty() && a.ns_uri == kAndroidNamespace)
      aname = "android:" + aname;
    e.attrs[aname] = a.value;
  }
  RecordXmlElement(e, out);
  for (const AxmlElement& child : el.children)
    ExtractAxmlElement(child, out);
}

bool IsAxmlMagic(const std::vector<uint8_t>& bytes) {
  return bytes.size() >= 4 && bytes[0] == 0x03 && bytes[1] == 0x00 &&
         bytes[2] == 0x08 && bytes[3] == 0x00;
}

// 一份 XML 字节（文本或 AXML）的声明抽取。
void ExtractXmlDeclarations(const std::vector<uint8_t>& bytes,
                            ResourceDeclarations* out) {
  if (IsAxmlMagic(bytes)) {
    Diagnostics tmp;
    AxmlElement root;
    if (read_axml(bytes, &root, tmp)) ExtractAxmlElement(root, out);
  } else {
    std::string text(bytes.begin(), bytes.end());
    ExtractTextXml(text, out);
  }
}

}  // namespace

ResourceDeclarations ExtractResourceDeclarations(
    const std::string& res_path, const std::vector<uint8_t>& bytes) {
  ResourceDeclarations out;
  std::string type_dir, stem;
  bool is_values = false;
  if (!SplitResPath(res_path, &type_dir, &stem, &is_values)) return out;
  if (!is_values) {
    // 文件型：(类型, stem)。color 目录下的 .xml 亦为 color 声明。
    if (type_dir == "color" && IsXmlFile(res_path)) {
      out.declared.emplace_back("color", stem);
    } else if (IsResourceType(type_dir)) {
      // 非白名单文件类型（raw/font）不进 1:1 检查（已知缺口）。
      // mipmap 于 D-INT-129 入白名单，图标 PNG 由此进声明集。
      out.declared.emplace_back(type_dir, stem);
    }
    // 非 values XML：扫 @+id / enum / flag（文本或 AXML）。
    if (IsXmlFile(res_path)) ExtractXmlDeclarations(bytes, &out);
    return out;
  }
  // values 目录下的 XML：声明抽取（文本或 AXML）。
  if (!IsXmlFile(res_path)) return out;
  ExtractXmlDeclarations(bytes, &out);
  return out;
}

namespace {

// 全部库的声明集合（合并池）。app 自有资源（D-INT-129）同样进声明集，
// 来源标为 "应用资源"（诊断用）。
DeclaredSets CollectDeclared(const std::vector<AarResources>& libs,
                             const std::vector<AppResource>& app) {
  DeclaredSets out;
  for (const AppResource& a : app) {
    for (const ResFileEntry& f : a.files) {
      ResourceDeclarations d = ExtractResourceDeclarations(f.path, f.bytes);
      for (const auto& kv : d.declared)
        if (out.declared.find(kv) == out.declared.end())
          out.declared[kv] = "应用资源";
      for (const std::string& at : d.attrs)
        if (out.attrs.find(at) == out.attrs.end()) out.attrs[at] = "应用资源";
      for (const std::string& id : d.ids)
        if (out.ids.find(id) == out.ids.end()) out.ids[id] = "应用资源";
      for (const std::string& en : d.enum_names)
        if (out.enum_ids.find(en) == out.enum_ids.end())
          out.enum_ids[en] = "应用资源";
    }
  }
  for (const AarResources& lib : libs) {
    for (const ResFileEntry& f : lib.res_files) {
      ResourceDeclarations d = ExtractResourceDeclarations(f.path, f.bytes);
      for (const auto& kv : d.declared)
        if (out.declared.find(kv) == out.declared.end())
          out.declared[kv] = lib.aar_path;
      for (const std::string& a : d.attrs)
        if (out.attrs.find(a) == out.attrs.end())
          out.attrs[a] = lib.aar_path;
      for (const std::string& id : d.ids)
        if (out.ids.find(id) == out.ids.end()) out.ids[id] = lib.aar_path;
      for (const std::string& en : d.enum_names)
        if (out.enum_ids.find(en) == out.enum_ids.end())
          out.enum_ids[en] = lib.aar_path;
    }
  }
  return out;
}

// R.txt 全部行的并集键（(类型, 名) → 首个来源库），不含 styleable
// int 行（索引行不是独立资源）。app 自有资源（D-INT-129）的 (类型, 名)
// 同样进键集（不伪造 R.txt 行，但键本身即充当 1:1 检查的行），
// 否则 app 图标文件会在反向检查里报“无对应 R.txt 行”。
std::map<std::pair<std::string, std::string>, std::string> CollectRowKeys(
    const std::vector<AarResources>& libs,
    const std::vector<AppResource>& app) {
  std::map<std::pair<std::string, std::string>, std::string> rows;
  for (const AppResource& a : app) {
    if (!IsResourceType(a.type)) continue;
    auto key = std::make_pair(a.type, a.name);
    if (rows.find(key) == rows.end()) rows[key] = "应用资源";
  }
  for (const AarResources& lib : libs) {
    for (const ResourceEntry& e : lib.rtable.entries) {
      if (!IsResourceType(e.type)) continue;
      if (e.kind == "int" && e.type == "styleable") continue;
      auto key = std::make_pair(e.type, e.name);
      if (rows.find(key) == rows.end()) rows[key] = lib.aar_path;
    }
  }
  return rows;
}

// styleable int 行按 (styleable 名) 分组：名 → (attr 后缀 → 索引)。
// styleable 名取自 int[] 行名，用最长前缀匹配拆 styleable + attr
//（如 LinearLayoutCompat_Layout_android_layout_height → styleable
// LinearLayoutCompat_Layout、attr android_layout_height）。
std::map<std::string, std::map<std::string, uint32_t>>
CollectStyleableIndexes(const std::vector<AarResources>& libs) {
  std::vector<std::string> styleables;
  for (const AarResources& lib : libs)
    for (const ResourceEntry& e : lib.rtable.entries)
      if (e.kind == "int[]" && e.type == "styleable" &&
          std::find(styleables.begin(), styleables.end(), e.name) ==
              styleables.end())
        styleables.push_back(e.name);
  std::map<std::string, std::map<std::string, uint32_t>> out;
  for (const AarResources& lib : libs) {
    for (const ResourceEntry& e : lib.rtable.entries) {
      if (e.kind != "int" || e.type != "styleable") continue;
      if (e.values.empty()) continue;
      std::string styleable;
      for (const std::string& s : styleables) {
        if (e.name.compare(0, s.size(), s) == 0 &&
            e.name.size() > s.size() && e.name[s.size()] == '_') {
          if (s.size() > styleable.size()) styleable = s;
        }
      }
      if (styleable.empty()) continue;  // 无对应 int[] 行，跳过
      std::string suffix = e.name.substr(styleable.size() + 1);
      auto& m = out[styleable];
      if (m.find(suffix) == m.end()) m[suffix] = e.values[0];
    }
  }
  return out;
}

// 某 styleable 的 (索引 → attr 后缀) 表：跨全部库按加载顺序查 int 行，
// 每索引首个命中胜出（int[] 行与 int 行通常同库，跨库作兜底）。
std::map<uint32_t, std::string> StyleableIndexMap(
    const std::vector<AarResources>& libs, const std::string& styleable) {
  std::map<uint32_t, std::string> by_index;
  std::string prefix = styleable + "_";
  for (const AarResources& lib : libs) {
    for (const ResourceEntry& e : lib.rtable.entries) {
      if (e.kind != "int" || e.type != "styleable") continue;
      if (e.name.compare(0, prefix.size(), prefix) != 0) continue;
      if (e.values.empty()) continue;
      if (by_index.find(e.values[0]) == by_index.end())
        by_index[e.values[0]] = e.name.substr(prefix.size());
    }
  }
  return by_index;
}

}  // namespace

void ResourcePool::AddAppResource(const std::string& type,
                                  const std::string& name,
                                  std::vector<ResFileEntry> files) {
  for (AppResource& a : app_resources_) {
    if (a.type == type && a.name == name) {
      a.files = std::move(files);  // 同 (type, name) 唯一，后调覆盖先调
      return;
    }
  }
  AppResource a;
  a.type = type;
  a.name = name;
  a.files = std::move(files);
  app_resources_.push_back(std::move(a));
}

std::vector<ResFileEntry> ResourcePool::FilesForResource(
    const std::string& type, const std::string& name) const {
  const FinalResource* f = Find(type, name);
  if (f == nullptr) return {};
  if (f->is_app) {
    for (const AppResource& a : app_resources_)
      if (a.type == type && a.name == name) return a.files;
    return {};
  }
  if (f->winner_library >= libs_.size()) return {};
  std::vector<ResFileEntry> out;
  for (const ResFileEntry& rf : libs_[f->winner_library].res_files) {
    ResourceDeclarations d = ExtractResourceDeclarations(rf.path, rf.bytes);
    if (std::find(d.declared.begin(), d.declared.end(),
                  std::make_pair(type, name)) != d.declared.end())
      out.push_back(rf);
  }
  return out;
}

bool ResourcePool::BuildTables(const std::vector<AarResources>& libs,
                               Diagnostics& /*diags*/) {
  libs_ = libs;
  finals_.clear();
  index_.clear();
  summaries_.clear();
  // 包名兜底：为空时取 tiedirect.res.lib<N> 形态。
  for (size_t i = 0; i < libs_.size(); ++i)
    if (libs_[i].package.empty())
      libs_[i].package = "tiedirect.res.lib" + std::to_string(i);

  // 类型首次出现顺序 → type_id（从 1 起）。
  std::map<std::string, uint32_t> type_ids;
  std::map<std::string, uint32_t> entry_index;
  // 待解析的 int[] 行（解析须等全部标量 final 就绪）。
  struct PendingArray {
    size_t final_pos;
    size_t lib_index;
    std::string styleable;
  };
  std::vector<PendingArray> pending;

  // D-INT-129：app 自有资源先播种（排首位、app 优先）。同 (type, name)
  // 的库行随后被 index_ 命中而跳过，app 于是胜出。
  for (const AppResource& app : app_resources_) {
    if (!IsResourceType(app.type)) continue;  // 白名单外跳过（与 R.txt 同款）
    std::string key = app.type + '\0' + app.name;
    if (index_.find(key) != index_.end()) continue;
    FinalResource f;
    f.type = app.type;
    f.name = app.name;
    f.is_app = true;
    f.winner_library = std::numeric_limits<size_t>::max();  // app，无对应库
    f.winner_aar = "";
    if (type_ids.find(f.type) == type_ids.end())
      type_ids[f.type] = static_cast<uint32_t>(type_ids.size()) + 1;
    uint32_t tid = type_ids[f.type];
    uint32_t idx = entry_index[f.type]++;
    f.final_id = 0x7f000000u | (tid << 16) | idx;
    index_[key] = finals_.size();
    finals_.push_back(std::move(f));
  }

  for (size_t li = 0; li < libs_.size(); ++li) {
    const AarResources& lib = libs_[li];
    for (const ResourceEntry& e : lib.rtable.entries) {
      if (!IsResourceType(e.type)) continue;  // 白名单外行跳过（已知缺口）
      std::string key = e.type + '\0' + e.name;
      if (index_.find(key) != index_.end()) continue;  // 已有优胜者
      FinalResource f;
      f.type = e.type;
      f.name = e.name;
      f.winner_library = li;
      f.winner_aar = lib.aar_path;
      if (e.kind == "int[]") {
        f.is_array = true;
        f.final_id = 0;
        pending.push_back(
            PendingArray{finals_.size(), li, e.name});
      } else if (e.type == "styleable") {
        // styleable int 行：值为索引（不变），不消耗 entry_index。
        f.is_styleable_index = true;
        f.final_id = e.values.empty() ? 0 : e.values[0];
      } else {
        if (type_ids.find(e.type) == type_ids.end())
          type_ids[e.type] = static_cast<uint32_t>(type_ids.size()) + 1;
        uint32_t tid = type_ids[e.type];
        uint32_t idx = entry_index[e.type]++;
        f.final_id = 0x7f000000u | (tid << 16) | idx;
      }
      index_[key] = finals_.size();
      finals_.push_back(std::move(f));
    }
  }

  // int[] 成员解析：成员 i = 索引为 i 的 int 行对应的 attr 最终 ID；
  // android_ 成员取 0（框架 attr ID 无来源，已知缺口）；无对应
  // int 行的位置取 0。
  for (const PendingArray& p : pending) {
    FinalResource& f = finals_[p.final_pos];
    const RTable& table = libs_[p.lib_index].rtable;
    std::map<uint32_t, std::string> by_index =
        StyleableIndexMap(libs_, p.styleable);
    // 成员数取优胜 int[] 行的 values 长度。
    size_t count = 0;
    for (const ResourceEntry& e : table.entries) {
      if (e.kind == "int[]" && e.type == "styleable" &&
          e.name == p.styleable) {
        count = e.values.size();
        break;
      }
    }
    f.array_values.assign(count, 0);
    for (size_t i = 0; i < count; ++i) {
      auto it = by_index.find(static_cast<uint32_t>(i));
      if (it == by_index.end()) continue;
      const std::string& suffix = it->second;
      if (StartsWith(suffix, "android_")) continue;  // 框架 attr → 0
      const FinalResource* attr = Find("attr", suffix);
      if (attr != nullptr) f.array_values[i] = attr->final_id;
    }
  }

  // 每库摘要。
  for (size_t li = 0; li < libs_.size(); ++li) {
    LibraryResourceSummary s;
    s.aar_path = libs_[li].aar_path;
    s.rtxt_rows = libs_[li].rtable.entries.size();
    s.res_files = libs_[li].res_files.size();
    bool any = false;
    for (const FinalResource& f : finals_) {
      if (f.winner_library != li || f.is_array || f.is_styleable_index)
        continue;
      if (!any || f.final_id < s.min_final_id) s.min_final_id = f.final_id;
      if (!any || f.final_id > s.max_final_id) s.max_final_id = f.final_id;
      any = true;
    }
    summaries_.push_back(s);
  }
  return true;
}

ResourcePool::CorrespondenceMisses ResourcePool::ComputeMisses() const {
  CorrespondenceMisses misses;
  DeclaredSets declared = CollectDeclared(libs_, app_resources_);
  std::map<std::pair<std::string, std::string>, std::string> rows =
      CollectRowKeys(libs_, app_resources_);
  std::map<std::string, std::map<std::string, uint32_t>> styleable_idx =
      CollectStyleableIndexes(libs_);

  // 正向：R.txt 行须有对应 res/ 条目或声明。
  for (const AarResources& lib : libs_) {
    for (const ResourceEntry& e : lib.rtable.entries) {
      if (!IsResourceType(e.type)) continue;
      if (e.kind == "int[]") {
        // int[] 行须有 <declare-styleable>。
        auto key = std::make_pair(std::string("styleable"), e.name);
        if (declared.declared.find(key) == declared.declared.end())
          misses.forward.push_back("styleable " + e.name + "（" +
                                   lib.aar_path + " 的 R.txt 行无对应 " +
                                   "<declare-styleable>）");
        continue;
      }
      if (e.type == "styleable") {
        // styleable int 行：后缀须为已声明 attr 或 android_ 框架属性。
        // 拆 styleable 名：取 int[] 行里同名 styleable 的最长前缀。
        std::string styleable;
        for (const auto& kv : styleable_idx) {
          // styleable 名是 int 行名的前缀且后跟 '_'。
          if (e.name.compare(0, kv.first.size(), kv.first) == 0 &&
              e.name.size() > kv.first.size() &&
              e.name[kv.first.size()] == '_') {
            if (kv.first.size() > styleable.size())
              styleable = kv.first;
          }
        }
        std::string suffix;
        if (!styleable.empty())
          suffix = e.name.substr(styleable.size() + 1);
        else {
          size_t us = e.name.find('_');
          suffix = us == std::string::npos
                       ? e.name
                       : e.name.substr(us + 1);
        }
        if (StartsWith(suffix, "android_")) continue;
        if (declared.attrs.find(suffix) == declared.attrs.end())
          misses.forward.push_back("styleable " + e.name + "（" +
                                   lib.aar_path + " 的 R.txt 行：attr " +
                                   suffix + " 未在任何库 values 中声明）");
        continue;
      }
      if (e.type == "attr") {
        // attr 行：<attr name> 声明（attrs 表）或 <item type="attr">
        // 声明（declared 表）。
        if (declared.attrs.find(e.name) == declared.attrs.end() &&
            declared.declared.find(std::make_pair(std::string("attr"),
                                                  e.name)) ==
                declared.declared.end())
          misses.forward.push_back("attr " + e.name + "（" + lib.aar_path +
                                   " 的 R.txt 行无对应 <attr> 声明）");
        continue;
      }
      if (e.type == "id") {
        // id 行：@+id/<id>/<item type="id"> 名（ids 表）或 enum/flag
        // 名（enum_ids 表，正向证据）。
        if (declared.ids.find(e.name) == declared.ids.end() &&
            declared.enum_ids.find(e.name) == declared.enum_ids.end() &&
            declared.declared.find(std::make_pair(std::string("id"),
                                                  e.name)) ==
                declared.declared.end())
          misses.forward.push_back("id " + e.name + "（" + lib.aar_path +
                                   " 的 R.txt 行无对应 @+id/enum 声明）");
        continue;
      }
      // anim ↔ animator 交叉核对。
      std::string want_type = e.type;
      auto key = std::make_pair(want_type, e.name);
      bool ok = declared.declared.find(key) != declared.declared.end();
      if (!ok && e.type == "anim")
        ok = declared.declared.find(std::make_pair(std::string("animator"),
                                                    e.name)) !=
             declared.declared.end();
      if (!ok && e.type == "animator")
        ok = declared.declared.find(std::make_pair(std::string("anim"),
                                                    e.name)) !=
             declared.declared.end();
      if (!ok)
        misses.forward.push_back(e.type + " " + e.name + "（" +
                                 lib.aar_path + " 的 R.txt 行无对应 res/ " +
                                 "条目或 values 声明）");
    }
  }

  // 反向：res/ 条目或声明须有对应 R.txt 行。
  for (const auto& kv : declared.declared) {
    const std::string& type = kv.first.first;
    const std::string& name = kv.first.second;
    if (type == "styleable") continue;  // styleable 另由 int[] 行检查
    std::string want = type;
    bool ok = rows.find(std::make_pair(want, name)) != rows.end();
    if (!ok && type == "anim")
      ok = rows.find(std::make_pair(std::string("animator"), name)) !=
           rows.end();
    if (!ok && type == "animator")
      ok = rows.find(std::make_pair(std::string("anim"), name)) !=
           rows.end();
    if (!ok)
      misses.reverse.push_back(type + " " + name + "（" + kv.second +
                               " 的 res/ 条目或 values 声明无对应 R.txt 行）");
  }
  // attr 声明：须有独立 int attr 行，或为某 styleable 的后缀。
  std::set<std::string> styleable_suffixes;
  for (const auto& kv : styleable_idx)
    for (const auto& sv : kv.second) styleable_suffixes.insert(sv.first);
  for (const auto& kv : declared.attrs) {
    const std::string& name = kv.first;
    bool ok = rows.find(std::make_pair(std::string("attr"), name)) !=
              rows.end();
    if (!ok) ok = styleable_suffixes.find(name) != styleable_suffixes.end();
    if (!ok)
      misses.reverse.push_back("attr " + name + "（" + kv.second +
                               " 的 values 声明无对应 R.txt 行）");
  }
  // id 声明：须有 int id 行。
  for (const auto& kv : declared.ids) {
    if (rows.find(std::make_pair(std::string("id"), kv.first)) ==
        rows.end())
      misses.reverse.push_back("id " + kv.first + "（" + kv.second +
                               " 的 @+id/enum 声明无对应 R.txt 行）");
  }
  // styleable 声明：须有 int[] 行。
  for (const auto& kv : declared.declared) {
    if (kv.first.first != "styleable") continue;
    const std::string& name = kv.first.second;
    if (rows.find(std::make_pair(std::string("styleable"), name)) ==
        rows.end())
      misses.reverse.push_back("styleable " + name + "（" + kv.second +
                               " 的 <declare-styleable> 无对应 R.txt int[] 行）");
  }
  return misses;
}

bool ResourcePool::CheckCorrespondence(Diagnostics& diags) {
  CorrespondenceMisses m = ComputeMisses();
  if (m.forward.empty() && m.reverse.empty()) return true;
  std::string msg = "资源与 R.txt 不对应：正向缺失 " +
                    std::to_string(m.forward.size()) + " 处、反向缺失 " +
                    std::to_string(m.reverse.size()) + " 处";
  size_t shown = 0;
  for (const std::string& s : m.forward) {
    if (shown >= 10) break;
    msg += "\n  缺失 " + s;
    ++shown;
  }
  for (const std::string& s : m.reverse) {
    if (shown >= 10) break;
    msg += "\n  缺失 " + s;
    ++shown;
  }
  if (m.forward.size() + m.reverse.size() > 10)
    msg += "\n  ……（仅列出前 10 处）";
  Diagnostic d;
  d.level = Diagnostic::Level::Error;
  d.code = "PKG-451";
  d.message = msg;
  diags.report(d);
  return false;
}

bool ResourcePool::Build(const std::vector<AarResources>& libs,
                         Diagnostics& diags) {
  if (!BuildTables(libs, diags)) return false;
  return CheckCorrespondence(diags);
}

const FinalResource* ResourcePool::Find(const std::string& type,
                                        const std::string& name) const {
  auto it = index_.find(type + '\0' + name);
  if (it == index_.end()) return nullptr;
  return &finals_[it->second];
}

std::vector<FinalResource> ResourcePool::LibrarySymbols(
    size_t library_index) const {
  std::vector<FinalResource> out;
  if (library_index >= libs_.size()) return out;
  const RTable& table = libs_[library_index].rtable;
  for (const ResourceEntry& e : table.entries) {
    if (!IsResourceType(e.type)) continue;
    if (e.kind == "int[]") {
      // 本库的 int[] 行：成员按本库 int 行解析，值取合并优胜者。
      FinalResource f;
      f.type = e.type;
      f.name = e.name;
      f.is_array = true;
      f.winner_library = library_index;
      f.winner_aar = libs_[library_index].aar_path;
      std::map<uint32_t, std::string> by_index =
          StyleableIndexMap(libs_, e.name);
      f.array_values.assign(e.values.size(), 0);
      for (size_t i = 0; i < e.values.size(); ++i) {
        auto it = by_index.find(static_cast<uint32_t>(i));
        if (it == by_index.end()) continue;
        if (StartsWith(it->second, "android_")) continue;
        const FinalResource* attr = Find("attr", it->second);
        if (attr != nullptr) f.array_values[i] = attr->final_id;
      }
      out.push_back(std::move(f));
      continue;
    }
    if (e.type == "styleable") {
      // styleable int 行：值取本库索引。
      FinalResource f;
      f.type = e.type;
      f.name = e.name;
      f.is_styleable_index = true;
      f.final_id = e.values.empty() ? 0 : e.values[0];
      f.winner_library = library_index;
      f.winner_aar = libs_[library_index].aar_path;
      out.push_back(std::move(f));
      continue;
    }
    const FinalResource* winner = Find(e.type, e.name);
    if (winner != nullptr) out.push_back(*winner);
  }
  return out;
}

std::vector<ResFileEntry> ResourcePool::PackagedResFiles() const {
  std::vector<ResFileEntry> out;
  std::set<std::string> seen;
  // D-INT-129：app 自有资源先行（同路径时 app 胜出，首个胜出）。
  for (const AppResource& app : app_resources_) {
    for (const ResFileEntry& f : app.files) {
      if (seen.find(f.path) != seen.end()) continue;
      seen.insert(f.path);
      out.push_back(f);
    }
  }
  for (const AarResources& lib : libs_) {
    if (!lib.packaged) continue;
    for (const ResFileEntry& f : lib.res_files) {
      if (seen.find(f.path) != seen.end()) continue;  // 首库胜出
      seen.insert(f.path);
      out.push_back(f);
    }
  }
  std::sort(out.begin(), out.end(), [](const ResFileEntry& a,
                                       const ResFileEntry& b) {
    return a.path < b.path;
  });
  return out;
}

}  // namespace tiedirect
