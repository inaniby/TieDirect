// @外部依赖库 parsing + expansion (design §5.5).
#include "binding/diag_util.h"
#include "binding/dependency.h"

#include <algorithm>
#include <cctype>
#include <dirent.h>
#include <sys/stat.h>

namespace tiedirect {

namespace {
std::string Trim(const std::string& s) {
  size_t b = s.find_first_not_of(" \t\r");
  if (b == std::string::npos) return "";
  size_t e = s.find_last_not_of(" \t\r");
  return s.substr(b, e - b + 1);
}

bool IsAbsolutePath(const std::string& p) {
  return !p.empty() && p[0] == '/';
}

std::string JoinPath(const std::string& dir, const std::string& name) {
  if (dir.empty()) return name;
  if (dir.back() == '/') return dir + name;
  return dir + "/" + name;
}

bool HasSuffixLower(const std::string& s, const std::string& suffix) {
  if (s.size() < suffix.size()) return false;
  std::string tail = s.substr(s.size() - suffix.size());
  for (char& c : tail) c = static_cast<char>(tolower(c));
  return tail == suffix;
}

bool IsDir(const std::string& p) {
  struct stat st {};
  return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool Exists(const std::string& p) {
  struct stat st {};
  return stat(p.c_str(), &st) == 0;
}

void Report(Diagnostics& diags, const std::string& code,
            const std::string& message, const std::string& path) {
  binding_detail::ReportError(diags, code, message, path);
}

// Parse a `"..."` string literal starting at pos (skipping spaces).
// Returns false on failure.
bool ParseStringLit(const std::string& s, size_t* pos, std::string* out) {
  size_t p = *pos;
  while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
  if (p >= s.size() || s[p] != '"') return false;
  ++p;
  std::string v;
  while (p < s.size() && s[p] != '"') {
    if (s[p] == '\\' && p + 1 < s.size()) {
      ++p;
      v += s[p];
    } else {
      v += s[p];
    }
    ++p;
  }
  if (p >= s.size()) return false;
  ++p;
  *out = v;
  *pos = p;
  return true;
}

}  // namespace

bool ParseDependencyDecl(const std::string& annotation_text,
                         const std::string& base_dir,
                         const std::string& declaring_file, uint32_t line,
                         DependencyDecl* out, Diagnostics& diags) {
  auto fail = [&](const std::string& msg) {
    Diagnostic d;
    d.level = Diagnostic::Level::Error;
    d.code = "BND-140";
    d.message = "@外部依赖库 解析失败: " + msg;
    d.range.begin.line = line == 0 ? 1 : line;
    d.range.begin.column = 1;
    d.range.end = d.range.begin;
    d.file_path = declaring_file;
    diags.report(d);
    return false;
  };
  std::string s = Trim(annotation_text);
  if (s.rfind("@外部依赖库", 0) != 0)
    return fail("不是 @外部依赖库 声明");
  size_t p = std::string("@外部依赖库").size();
  while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
  if (p >= s.size() || s[p] != '(') return fail("缺少 '('");
  ++p;
  std::string path;
  if (!ParseStringLit(s, &p, &path)) return fail("路径须为字符串字面量");
  out->raw_path = path;
  out->packaged = true;
  out->exclusions.clear();
  out->line = line;
  out->declaring_file = declaring_file;
  while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
  while (p < s.size() && s[p] == ',') {
    ++p;
    while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
    if (s.compare(p, 9, "不打包") == 0) {  // "不打包" is 9 bytes
      p += 9;
      while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
      if (p >= s.size() || s[p] != '=') return fail("不打包 后须有 '='");
      ++p;
      while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
      if (s.compare(p, 3, "真") == 0) {
        out->packaged = false;
        p += 3;
      } else if (s.compare(p, 3, "假") == 0) {
        out->packaged = true;
        p += 3;
      } else {
        return fail("不打包 的值须为 真/假");
      }
    } else if (s.compare(p, 6, "排除") == 0) {  // "排除" is 6 bytes
      p += 6;
      while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
      if (p >= s.size() || s[p] != '=') return fail("排除 后须有 '='");
      ++p;
      std::string list;
      if (!ParseStringLit(s, &p, &list)) return fail("排除 的值须为字符串");
      size_t q = 0;
      while (q < list.size()) {
        size_t comma = list.find(',', q);
        std::string item = Trim(list.substr(
            q, comma == std::string::npos ? std::string::npos : comma - q));
        if (!item.empty()) {
          for (char& c : item)
            if (c == '.') c = '/';
          out->exclusions.push_back(item);
        }
        if (comma == std::string::npos) break;
        q = comma + 1;
      }
    } else {
      return fail("未知参数（只支持 不打包/排除）");
    }
    while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
  }
  if (p >= s.size() || s[p] != ')') return fail("缺少 ')'");
  // Resolve the path against the declaring file's directory.
  if (IsAbsolutePath(path)) {
    out->resolved_path = path;
  } else {
    out->resolved_path = JoinPath(base_dir, path);
  }
  return true;
}

bool ExpandDependencies(const std::vector<DependencyDecl>& decls,
                        std::vector<std::string>* paths,
                        std::vector<bool>* packaged_flags,
                        std::vector<std::vector<std::string>>* exclusions,
                        Diagnostics& diags) {
  paths->clear();
  packaged_flags->clear();
  exclusions->clear();
  bool ok = true;
  for (const auto& decl : decls) {
    const std::string& path = decl.resolved_path;
    if (IsDir(path)) {
      DIR* dir = opendir(path.c_str());
      if (dir == nullptr) {
        Report(diags, "BND-142", "依赖目录不可读: " + path, decl.declaring_file);
        ok = false;
        continue;
      }
      std::vector<std::string> children;
      struct dirent* ent = nullptr;
      while ((ent = readdir(dir)) != nullptr) {
        std::string name = ent->d_name;
        if (HasSuffixLower(name, ".aar") || HasSuffixLower(name, ".jar"))
          children.push_back(JoinPath(path, name));
      }
      closedir(dir);
      std::sort(children.begin(), children.end());
      if (children.empty()) {
        Report(diags, "BND-141", "依赖目录为空: " + path,
               decl.declaring_file);
        ok = false;
        continue;
      }
      for (const auto& child : children) {
        paths->push_back(child);
        packaged_flags->push_back(decl.packaged);
        exclusions->push_back(decl.exclusions);
      }
      continue;
    }
    if (!Exists(path)) {
      Report(diags, "BND-142",
             "依赖路径不存在: " + path + "（声明于 " + decl.declaring_file +
                 " 行 " + std::to_string(decl.line) + "）",
             decl.declaring_file);
      ok = false;
      continue;
    }
    // Duplicate declaration handling (§5.5).
    bool dup = false;
    for (size_t i = 0; i < paths->size(); ++i) {
      if ((*paths)[i] == path) {
        dup = true;
        if ((*packaged_flags)[i] == decl.packaged &&
            (*exclusions)[i] == decl.exclusions) {
          Diagnostic w;
          w.level = Diagnostic::Level::Warning;
          w.code = "BND-196";
          w.message = "同一依赖声明两次，已去重: " + path;
          w.file_path = decl.declaring_file;
          diags.report(w);
        } else {
          Report(diags, "BND-143", "同一依赖声明冲突（不打包/排除不一致）: " + path,
                 decl.declaring_file);
          ok = false;
        }
        break;
      }
    }
    if (dup) continue;
    paths->push_back(path);
    packaged_flags->push_back(decl.packaged);
    exclusions->push_back(decl.exclusions);
  }
  // Warn for exclusions naming classes no archive contains: that check
  // needs the built table, so it is done by the caller (see
  // BindingTable::Load + dt notes); here we only record the request.
  return ok && !diags.has_errors();
}

}  // namespace tiedirect
