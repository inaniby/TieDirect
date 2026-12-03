// Binding table construction (design §5.2-§5.4).
#include "binding/diag_util.h"
#include "binding/binding_table.h"

#include <algorithm>
#include <cctype>
#include <set>

#include "binding/class_file.h"
#include "binding/r_table.h"
#include "binding/zip_reader.h"

namespace tiedirect {

namespace {
bool HasSuffixLower(const std::string& s, const std::string& suffix) {
  if (s.size() < suffix.size()) return false;
  std::string tail = s.substr(s.size() - suffix.size());
  for (char& c : tail) c = static_cast<char>(tolower(c));
  return tail == suffix;
}

std::string HexPrefix(const std::string& hex, size_t n) {
  return hex.substr(0, std::min(n, hex.size()));
}

ClassRecord ToRecord(const ParsedClass& p) {
  ClassRecord r;
  r.binary_name = p.binary_name;
  r.super_name = p.super_name;
  r.interfaces = p.interfaces;
  r.access_flags = p.access_flags;
  r.is_interface = (p.access_flags & 0x0200) != 0;
  r.is_enum = (p.access_flags & 0x4000) != 0;
  r.is_annotation = (p.access_flags & 0x2000) != 0;
  r.is_abstract = (p.access_flags & 0x0400) != 0;
  r.is_final = (p.access_flags & 0x0010) != 0;
  r.source_file = p.source_file;
  size_t slash = p.binary_name.rfind('/');
  r.package_name =
      slash == std::string::npos ? "" : p.binary_name.substr(0, slash);
  r.simple_name =
      slash == std::string::npos
          ? p.binary_name
          : p.binary_name.substr(slash + 1);
  // InnerClasses simple name wins when present for this class.
  for (const auto& ic : p.inner_classes) {
    if (ic.inner_name == p.binary_name && !ic.simple_name.empty())
      r.simple_name = ic.simple_name;
  }
  // Strip '$'-separated outer prefix for nested classes.
  size_t dollar = r.simple_name.rfind('$');
  if (dollar != std::string::npos && dollar + 1 < r.simple_name.size())
    r.simple_name = r.simple_name.substr(dollar + 1);
  for (const auto& f : p.fields) {
    FieldInfo fi;
    fi.name = f.name;
    fi.type = f.type;
    fi.descriptor = f.descriptor;
    fi.access_flags = f.access_flags;
    fi.is_static = (f.access_flags & 0x0008) != 0;
    fi.is_final = (f.access_flags & 0x0010) != 0;
    fi.is_volatile = (f.access_flags & 0x0040) != 0;
    fi.is_transient = (f.access_flags & 0x0080) != 0;
    fi.has_constant_value = f.has_constant_value;
    fi.constant_value = f.constant_value;
    fi.generic_signature = f.generic_signature;
    r.fields.push_back(std::move(fi));
  }
  for (const auto& m : p.methods) {
    MethodInfo mi;
    mi.name = m.name;
    mi.descriptor = m.descriptor;
    mi.param_types = m.param_types;
    mi.return_type = m.return_type;
    mi.access_flags = m.access_flags;
    mi.is_static = (m.access_flags & 0x0008) != 0;
    mi.is_abstract = (m.access_flags & 0x0400) != 0;
    mi.is_native = (m.access_flags & 0x0100) != 0;
    mi.is_varargs = (m.access_flags & 0x0080) != 0;
    mi.is_constructor = m.name == "<init>";
    mi.is_static_init = m.name == "<clinit>";
    mi.generic_signature = m.generic_signature;
    mi.exceptions = m.exceptions;
    r.methods.push_back(std::move(mi));
  }
  return r;
}

// Multi-release JAR selection (§5.2): pick the largest N <= 8 whose
// entry exists and whose class major <= 52; else the root entry.
// `versions` maps N -> entry name for this binary class name.
struct MrChoice {
  std::string entry_name;
  uint16_t version = 0;  // 0 = root
  bool skipped_higher = false;  // a versioned entry existed but major > 52
};

MrChoice ChooseMrEntry(const ZipReader& zip,
                       const std::string& root_entry,
                       const std::vector<uint8_t>& root_bytes,
                       const std::string& archive_path, Diagnostics& diags,
                       uint16_t max_major) {
  // Root major (already validated by ParseClassFile on the root bytes).
  (void)root_bytes;
  MrChoice best{root_entry, 0, false};
  // Design §5.2 / acceptance line: `N > 8` versioned entries are
  // never taken, and skipping one is a BND-194 warning (the probe loop
  // above only covers N <= 8, so scan for larger N explicitly).
  {
    std::string suffix = "/" + root_entry;
    for (const auto& e : zip.entries()) {
      if (e.name.rfind("META-INF/versions/", 0) != 0) continue;
      if (e.name.size() <= suffix.size() ||
          e.name.compare(e.name.size() - suffix.size(), suffix.size(),
                         suffix) != 0)
        continue;
      std::string num = e.name.substr(
          18, e.name.size() - 18 - suffix.size());
      bool all_digits = !num.empty();
      for (char c : num)
        if (c < '0' || c > '9') all_digits = false;
      if (all_digits && std::stoi(num) > 8) best.skipped_higher = true;
    }
  }
  // Probe N = 8..1: parse candidate headers cheaply (magic + major).
  for (int n = 8; n >= 1; --n) {
    std::string cand = "META-INF/versions/" + std::to_string(n) + "/" +
                       root_entry;
    const ZipEntryInfo* e = zip.Find(cand);
    if (e == nullptr) continue;
    std::vector<uint8_t> bytes;
    Diagnostics tmp;
    if (!zip.Extract(*e, &bytes, tmp)) continue;
    if (bytes.size() < 8 || bytes[0] != 0xCA || bytes[1] != 0xFE ||
        bytes[2] != 0xBA || bytes[3] != 0xBE)
      continue;
    uint16_t major =
        static_cast<uint16_t>((bytes[6] << 8) | bytes[7]);
    if (major > max_major) {
      best.skipped_higher = true;
      continue;
    }
    best.entry_name = cand;
    best.version = static_cast<uint16_t>(n);
    break;  // largest acceptable N wins; fall through to warn below
  }
  if (best.skipped_higher) {
    binding_detail::ReportWarning(diags, "BND-194",
                  "多版本 JAR 的版本化条目 major 超限，已回退根条目: " +
                      root_entry,
                  archive_path);
  }
  return best;
}

}  // namespace

std::string BindingTable::MethodKey(const std::string& cls,
                                    const std::string& name,
                                    const std::string& desc) {
  return cls + "\n" + name + "\n" + desc;
}

bool BindingTable::AddParsedClass(const ParsedClass& parsed, SourceRef source,
                                  const BindingOptions& opts,
                                  Diagnostics& diags) {
  // Member filtering (§5.4): ACC_SYNTHETIC / ACC_BRIDGE members are
  // dropped at load time (unless keep_synthetic). Private members are
  // KEPT, flagged by access_flags; visibility is sema's job (§5.4
  // "不做可见性检查"). See DEVIATIONS.md D-C1.
  ParsedClass filtered = parsed;
  if (!opts.keep_synthetic) {
    auto drop_field = [](const ParsedField& f) {
      return (f.access_flags & 0x1000) != 0;  // ACC_SYNTHETIC
    };
    auto drop_method = [](const ParsedMethod& m) {
      return (m.access_flags & 0x1000) != 0 ||  // ACC_SYNTHETIC
             (m.access_flags & 0x0040) != 0;    // ACC_BRIDGE
    };
    filtered.fields.erase(
        std::remove_if(filtered.fields.begin(), filtered.fields.end(),
                       drop_field),
        filtered.fields.end());
    filtered.methods.erase(
        std::remove_if(filtered.methods.begin(), filtered.methods.end(),
                       drop_method),
        filtered.methods.end());
  }
  const ParsedClass& use = filtered;
  (void)parsed;
  auto it = by_binary_name_.find(use.binary_name);
  if (it == by_binary_name_.end()) {
    ClassRecord rec = ToRecord(use);
    rec.sources.push_back(std::move(source));
    by_binary_name_[parsed.binary_name] = classes_.size();
    classes_.push_back(std::move(rec));
    // Incremental method-index update (W9): the old code rebuilt the
    // whole (class, method, descriptor) index after every insert, which
    // is O(n^2) in the class count — 66 classes load in 15 ms, 342 in
    // 453 ms, and the 5,981-class android.jar took 222 s. The
    // incremental form is exactly equivalent to a full rebuild:
    // method keys are prefixed by binary name (no cross-class
    // collision) and ParseClassFile rejects duplicate (name,
    // descriptor) inside one class (BND-117), so the new class's
    // entries can only be fresh keys.
    size_t ci = classes_.size() - 1;
    for (size_t mi = 0; mi < classes_[ci].methods.size(); ++mi)
      by_method_key_[MethodKey(classes_[ci].binary_name,
                               classes_[ci].methods[mi].name,
                               classes_[ci].methods[mi].descriptor)] = {ci,
                                                                        mi};
    return true;
  }
  ClassRecord& existing = classes_[it->second];
  for (const auto& s : existing.sources) {
    if (s.sha256 == source.sha256) {
      existing.sources.push_back(source);  // byte-identical: dedup (D-N2)
      return true;
    }
  }
  const SourceRef& first = existing.sources.front();
  binding_detail::ReportError(diags, "BND-131",
              "重复类内容不同: " + use.binary_name + "；已存来源 " +
                  first.package_path + "!" + first.entry_path + " (sha256 " +
                  HexPrefix(first.sha256, 16) + ")；冲突来源 " +
                  source.package_path + "!" + source.entry_path +
                  " (sha256 " + HexPrefix(source.sha256, 16) + ")",
              source.package_path);
  return false;
}

const ClassRecord* BindingTable::find_class(
    const std::string& name) const {
  auto it = by_binary_name_.find(name);
  if (it != by_binary_name_.end()) return &classes_[it->second];
  auto cn = by_chinese_class_name.find(name);
  if (cn != by_chinese_class_name.end()) return &classes_[cn->second];
  return nullptr;
}

const MethodInfo* BindingTable::find_method(const std::string& class_name,
                                            const std::string& name,
                                            const std::string& descriptor) const {
  if (!descriptor.empty()) {
    auto it = by_method_key_.find(MethodKey(class_name, name, descriptor));
    if (it == by_method_key_.end()) return nullptr;
    return &classes_[it->second.first].methods[it->second.second];
  }
  const ClassRecord* cls = find_class(class_name);
  if (cls == nullptr) return nullptr;
  for (const auto& m : cls->methods)
    if (m.name == name) return &m;
  return nullptr;
}

const MethodInfo* BindingTable::find_method(const ClassRecord& cls,
                                            const std::string& name,
                                            const std::string& descriptor) const {
  return find_method(cls.binary_name, name, descriptor);
}

std::vector<const MethodInfo*> BindingTable::find_methods_by_name(
    const std::string& class_name, const std::string& name) const {
  std::vector<const MethodInfo*> out;
  const ClassRecord* cls = find_class(class_name);
  if (cls == nullptr) return out;
  for (const auto& m : cls->methods)
    if (m.name == name) out.push_back(&m);
  return out;
}

const FieldInfo* BindingTable::find_field(const std::string& class_name,
                                          const std::string& name) const {
  const ClassRecord* cls = find_class(class_name);
  if (cls == nullptr) return nullptr;
  for (const auto& f : cls->fields)
    if (f.name == name) return &f;
  return nullptr;
}

const FieldInfo* BindingTable::find_field(const ClassRecord& cls,
                                          const std::string& name) const {
  for (const auto& f : cls.fields)
    if (f.name == name) return &f;
  return nullptr;
}

std::string BindingTable::binding_id(const ClassRecord& cls,
                                     const std::string& member_name) const {
  for (size_t i = 0; i < classes_.size(); ++i) {
    if (&classes_[i] == &cls)
      return "bind" + std::to_string(i) + ":" + member_name;
  }
  return "bind?:" + member_name;
}

// Normalise an exception name to slash-separated binary form.
static std::string exception_binary_key(const std::string& name) {
  std::string out = name;
  std::replace(out.begin(), out.end(), '.', '/');
  return out;
}

bool BindingTable::is_subtype_of(const std::string& binary_name,
                                 const std::string& ancestor_binary_name) const {
  std::string cur = exception_binary_key(binary_name);
  std::string ancestor = exception_binary_key(ancestor_binary_name);
  std::set<std::string> seen;
  while (!cur.empty() && seen.insert(cur).second) {
    if (cur == ancestor) return true;
    const ClassRecord* rec = find_class(cur);
    if (rec == nullptr) return false;  // chain breaks: cannot prove
    cur = rec->super_name;
  }
  return false;
}

bool BindingTable::is_exception_type(const std::string& binary_name) const {
  return is_subtype_of(binary_name, "java/lang/Throwable");
}

int32_t BindingTable::exception_error_code(
    const std::string& binary_name) const {
  std::string key = exception_binary_key(binary_name);
  for (const ExceptionMapping& m : exception_mappings_) {
    if (exception_binary_key(m.exception_binary_name) == key)
      return m.error_code;
  }
  return kGenericExceptionErrorCode;
}

bool BindingTable::has_exception_mapping(
    const std::string& binary_name) const {
  std::string key = exception_binary_key(binary_name);
  for (const ExceptionMapping& m : exception_mappings_) {
    if (exception_binary_key(m.exception_binary_name) == key) return true;
  }
  return false;
}

BindingTable BindingTable::load(const std::vector<std::string>& archives,
                                Diagnostics& diags) {
  return load(archives, BindingOptions{}, diags);
}

BindingTable BindingTable::load(const std::vector<std::string>& archives,
                                const BindingOptions& opts,
                                Diagnostics& diags) {
  std::vector<std::string> paths = archives;
  std::vector<bool> packaged(paths.size(), true);
  std::vector<std::vector<std::string>> exclusions(paths.size());
  return load_from_dependencies(paths, packaged, exclusions, opts, diags);
}

BindingTable BindingTable::load_from_dependencies(
    const std::vector<std::string>& archive_paths,
    const std::vector<bool>& packaged_flags,
    const std::vector<std::vector<std::string>>& exclusions,
    const BindingOptions& opts, Diagnostics& diags) {
  BindingTable table;
  for (size_t ai = 0; ai < archive_paths.size(); ++ai) {
    const std::string& path = archive_paths[ai];
    bool packaged = ai < packaged_flags.size() ? packaged_flags[ai] : true;
    const std::vector<std::string>& excl =
        ai < exclusions.size() ? exclusions[ai]
                               : std::vector<std::string>();
    auto is_excluded = [&](const std::string& binary_name) {
      for (const auto& e : excl)
        if (e == binary_name) return true;
      return false;
    };
    std::vector<uint8_t> file_bytes;
    if (!ZipReader::ReadFile(path, &file_bytes, diags)) continue;
    ZipReader zip;
    if (!ZipReader::Open(file_bytes, path, &zip, diags)) continue;
    bool is_aar = HasSuffixLower(path, ".aar");
    bool is_jar = HasSuffixLower(path, ".jar");
    if (!is_aar && !is_jar) {
      binding_detail::ReportError(diags, "BND-109", "不支持的依赖包后缀（只支持 .jar/.aar）: " + path,
                  path);
      continue;
    }
    // AAR: /classes.jar is mandatory; /AndroidManifest.xml mandatory;
    // /R.txt optional (BND-107/108).
    std::vector<uint8_t> classes_bytes;
    const ZipReader* class_zip = &zip;
    ZipReader inner;
    std::string entry_prefix;
    RTable rtable;
    if (is_aar) {
      const ZipEntryInfo* cj = zip.Find("classes.jar");
      if (cj == nullptr) {
        binding_detail::ReportError(diags, "BND-107", "AAR 缺少 classes.jar: " + path, path);
        continue;
      }
      if (!zip.Extract(*cj, &classes_bytes, diags)) continue;
      if (!ZipReader::Open(classes_bytes, path + "!classes.jar", &inner,
                           diags))
        continue;
      class_zip = &inner;
      entry_prefix = "classes.jar!";
      if (zip.Find("AndroidManifest.xml") == nullptr) {
        binding_detail::ReportError(diags, "BND-108", "AAR 缺少 AndroidManifest.xml: " + path, path);
        continue;
      }
      const ZipEntryInfo* rt = zip.Find("R.txt");
      bool has_rtable = false;
      if (rt != nullptr) {
        std::vector<uint8_t> rbytes;
        if (zip.Extract(*rt, &rbytes, diags)) {
          if (!RTable::LoadFromBytes(rbytes, path, &rtable, diags))
            continue;
          has_rtable = true;
        }
      }
      for (const auto& e : zip.entries()) {
        if (e.name.rfind("libs/", 0) == 0 && HasSuffixLower(e.name, ".jar"))
          binding_detail::ReportWarning(diags, "BND-191",
                        "AAR 内嵌套 jar 未纳入绑定（须显式声明）: " + e.name,
                        path);
        if (e.name.rfind("jni/", 0) == 0 && HasSuffixLower(e.name, ".so"))
          binding_detail::ReportWarning(diags, "BND-192",
                        "AAR 内 jni .so 第 1 阶段不处理: " + e.name, path);
      }
      // W8（设计 §6.2）：资源输入（R.txt + res/ + manifest 原字节）。
      // 包名（R 类包名）由驱动在建池前经 read_axml 从 manifest_bytes
      // 提取（binding 不直接依赖 manifest，避免循环依赖）；此处只
      // 存原字节，package 留空由建池兜底。
      AarResources ar;
      ar.aar_path = path;
      ar.packaged = packaged;
      if (has_rtable) table.rtables.push_back(rtable);
      ar.rtable = std::move(rtable);
      const ZipEntryInfo* mf_entry = zip.Find("AndroidManifest.xml");
      if (mf_entry != nullptr) {
        std::vector<uint8_t> mbytes;
        if (zip.Extract(*mf_entry, &mbytes, diags))
          ar.manifest_bytes = std::move(mbytes);
      }
      for (const auto& e : zip.entries()) {
        if (e.name.rfind("res/", 0) != 0) continue;
        if (!e.name.empty() && e.name.back() == '/') continue;  // 目录条目
        std::vector<uint8_t> bytes;
        if (!zip.Extract(e, &bytes, diags)) continue;
        ar.res_files.push_back(
            ResFileEntry{e.name.substr(4), std::move(bytes)});
      }
      table.aar_resources.push_back(std::move(ar));
    }
    // Multi-release detection.
    bool multi_release = false;
    const ZipEntryInfo* mf = class_zip->Find("META-INF/MANIFEST.MF");
    if (mf != nullptr) {
      std::vector<uint8_t> mf_bytes;
      Diagnostics tmp;
      if (class_zip->Extract(*mf, &mf_bytes, tmp)) {
        std::string text(mf_bytes.begin(), mf_bytes.end());
        // Case-insensitive "Multi-Release: true".
        std::string lower = text;
        for (char& c : lower)
          c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
        size_t pos = lower.find("multi-release:");
        if (pos != std::string::npos) {
          std::string val = lower.substr(pos + 15);
          size_t eol = val.find_first_of("\r\n");
          if (eol != std::string::npos) val = val.substr(0, eol);
          size_t b = val.find_first_not_of(" \t");
          size_t e = val.find_last_not_of(" \t");
          val = (b == std::string::npos) ? "" : val.substr(b, e - b + 1);
          multi_release = (val == "true");
        }
      }
    }
    bool any_class = false;
    bool any_entry = false;
    for (const auto& entry : class_zip->entries()) {
      any_entry = true;
      if (!HasSuffixLower(entry.name, ".class")) {
        if (entry.name.rfind("META-INF/versions/", 0) == 0 &&
            !multi_release)
          binding_detail::ReportWarning(diags, "BND-193",
                        "非多版本 JAR 出现 META-INF/versions/ 条目，已忽略: " +
                            entry.name,
                        path);
        continue;
      }
      // Versioned entries are consumed via MR selection, not directly.
      if (entry.name.rfind("META-INF/versions/", 0) == 0) continue;
      std::string binary_name =
          entry.name.substr(0, entry.name.size() - 6);  // strip ".class"
      any_class = true;  // counts even when excluded below
      if (is_excluded(binary_name)) continue;
      std::vector<uint8_t> class_bytes;
      if (!class_zip->Extract(entry, &class_bytes, diags)) continue;
      std::string use_entry = entry.name;
      uint16_t mr_version = 0;
      if (multi_release) {
        MrChoice choice = ChooseMrEntry(*class_zip, entry.name, class_bytes,
                                        path, diags, opts.max_class_major);
        if (choice.version != 0) {
          const ZipEntryInfo* ve = class_zip->Find(choice.entry_name);
          std::vector<uint8_t> vbytes;
          Diagnostics tmp;
          if (ve != nullptr && class_zip->Extract(*ve, &vbytes, tmp)) {
            class_bytes = std::move(vbytes);
            use_entry = choice.entry_name;
            mr_version = choice.version;
          }
        }
      }
      ParsedClass parsed;
      std::string origin = path + "!" + entry_prefix + use_entry;
      size_t before_errors = diags.error_count();
      if (!ParseClassFile(class_bytes, origin, &parsed, diags)) {
        // BND-121/122 etc. already recorded; keep scanning other classes
        // so all conflicts are reported in one run (§5.1).
        (void)before_errors;
        continue;
      }
      SourceRef src;
      src.package_path = path;
      src.entry_path = entry_prefix + use_entry;
      src.sha256 = parsed.sha256;
      src.major = parsed.major;
      src.minor = parsed.minor;
      src.mr_version = mr_version;
      src.packaged = packaged;
      table.AddParsedClass(parsed, std::move(src), opts, diags);
    }
    if (!any_entry) {
      binding_detail::ReportError(diags, "BND-106", "依赖包为空（无任何条目）: " + path, path);
    } else if (!any_class) {
      binding_detail::ReportError(diags, "BND-106", "依赖包内无类文件: " + path, path);
    }
  }
  return table;
}

}  // namespace tiedirect
