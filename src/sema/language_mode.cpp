// language_mode.cpp -- Language-mode decision chain.
#include "language_mode.h"

namespace tiedirect {

namespace {
const char* kDeclKey = "tiedirect:language";

// Trim ASCII whitespace (space/tab/CR) from both ends.
std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r");
  return s.substr(a, b - a + 1);
}

// Is this line a comment / blank line (i.e. "not code")? A line is code
// when, after trimming, it is non-empty and does not start with "//".
bool is_code_line(const std::string& line) {
  std::string t = trim(line);
  if (t.empty()) return false;
  if (t.rfind("//", 0) == 0) return false;
  if (t.rfind("/*", 0) == 0) return false;
  return true;
}

// Split source text into lines (LF only; a lone CR is a lexer error and
// is not this module's business).
std::vector<std::string> split_lines(const std::string& text) {
  std::vector<std::string> lines;
  size_t start = 0;
  while (true) {
    size_t nl = text.find('\n', start);
    if (nl == std::string::npos) {
      lines.push_back(text.substr(start));
      break;
    }
    lines.push_back(text.substr(start, nl - start));
    start = nl + 1;
  }
  return lines;
}

// Parse one declaration line: `// tiedirect:language=<value>`.
// Returns the value, or nullopt when the line is not a declaration.
std::optional<std::string> parse_decl_line(const std::string& line) {
  std::string t = trim(line);
  if (t.rfind("//", 0) != 0) return std::nullopt;
  t = trim(t.substr(2));
  std::string key(kDeclKey);
  if (t.rfind(key, 0) != 0) return std::nullopt;
  t = trim(t.substr(key.size()));
  if (t.empty() || t.front() != '=') return std::nullopt;
  return trim(t.substr(1));
}

// Validate one level's value as written. Unknown -> TD-F-502,
// `en` -> TD-F-505 (stage 1 accepts zh only). Returns false on error.
bool validate_value(const std::string& value, const std::string& where,
                    SourceRange range, const std::string& file_path,
                    Diagnostics& diags) {
  if (value != "zh" && value != "en") {
    diags.error("TD-F-502",
                "语言模式：未知语言值“" + value + "”（" + where + "）",
                range, file_path);
    return false;
  }
  if (value == "en") {
    diags.error("TD-F-505", "暂不支持：英文模式（一期只接受中文）", range,
                file_path);
    return false;
  }
  return true;
}
}  // namespace

std::optional<std::string> parse_file_language_decl(
    const std::string& source_text, const std::string& file_path,
    Diagnostics& diags) {
  std::vector<std::string> lines = split_lines(source_text);
  std::optional<std::string> found;
  bool code_seen = false;
  for (size_t i = 0; i < lines.size(); ++i) {
    size_t lineno = i + 1;
    std::optional<std::string> decl = parse_decl_line(lines[i]);
    if (decl.has_value()) {
      if (lineno > 3) {
        diags.error("TD-F-503",
                    "语言模式：文件声明位置非法（须在文件前 3 行内）",
                    make_range(0, static_cast<uint32_t>(lineno), 1),
                    file_path);
        return std::nullopt;
      }
      if (code_seen) {
        diags.error("TD-F-503",
                    "语言模式：文件声明须在任何代码之前",
                    make_range(0, static_cast<uint32_t>(lineno), 1),
                    file_path);
        return std::nullopt;
      }
      if (found.has_value() && *found != *decl) {
        diags.error("TD-F-509",
                    "语言声明冲突：文件内两次声明不一致（" + *found +
                        " 与 " + *decl + "）",
                    make_range(0, static_cast<uint32_t>(lineno), 1),
                    file_path);
        return std::nullopt;
      }
      if (!found.has_value()) {
        found = decl;
      }
      continue;
    }
    if (is_code_line(lines[i])) code_seen = true;
    // Only the first 3 lines can carry a declaration; once one is found
    // we stop scanning (a later `// tiedirect:language=` line past
    // line 3 would be TD-F-503, caught above when found is still empty).
    if (lineno >= 3 && found.has_value()) break;
  }
  return found;
}

std::optional<LanguageDecision> decide_language(
    const std::string& source_text, const std::string& relative_path,
    const LanguageInputs& inputs, Diagnostics& diags) {
  std::optional<std::string> file_decl =
      parse_file_language_decl(source_text, relative_path, diags);
  if (diags.has_errors()) return std::nullopt;

  // Validate every present level's value first (unknown -> TD-F-502,
  // en -> TD-F-505), in chain order.
  auto cli = inputs.cli.language;
  auto proj_file_it = inputs.project.per_file.find(relative_path);
  std::optional<std::string> proj_file =
      proj_file_it == inputs.project.per_file.end()
          ? std::nullopt
          : std::optional<std::string>(proj_file_it->second);
  auto proj_default = inputs.project.default_language;
  auto importer = inputs.importer_language;

  SourceRange at = make_range(0, 1, 1);
  if (cli.has_value() &&
      !validate_value(*cli, "命令行 --language", at, relative_path, diags))
    return std::nullopt;
  if (file_decl.has_value() &&
      !validate_value(*file_decl, "文件声明", at, relative_path, diags))
    return std::nullopt;
  if (proj_file.has_value() &&
      !validate_value(*proj_file, "项目逐文件条目", at, relative_path,
                      diags))
    return std::nullopt;
  if (importer.has_value() &&
      !validate_value(*importer, "导入者继承", at, relative_path, diags))
    return std::nullopt;
  if (proj_default.has_value() &&
      !validate_value(*proj_default, "项目默认", at, relative_path, diags))
    return std::nullopt;

  // Conflicts are errors (never silent overrides).
  if (cli.has_value() && file_decl.has_value() && *cli != *file_decl) {
    diags.error("TD-F-509",
                "语言声明冲突：命令行 --language=" + *cli + " 与文件声明 " +
                    *file_decl + " 不一致",
                at, relative_path);
    return std::nullopt;
  }
  if (proj_file.has_value() && file_decl.has_value() &&
      *proj_file != *file_decl) {
    diags.error("TD-F-509",
                "语言声明冲突：项目逐文件条目 " + *proj_file +
                    " 与文件声明 " + *file_decl + " 不一致",
                at, relative_path);
    return std::nullopt;
  }

  // Pick the highest present level.
  if (cli.has_value())
    return LanguageDecision{LanguageMode::Zh, "cli"};
  if (file_decl.has_value())
    return LanguageDecision{LanguageMode::Zh, "file-decl"};
  if (proj_file.has_value())
    return LanguageDecision{LanguageMode::Zh, "project-file"};
  if (importer.has_value())
    return LanguageDecision{LanguageMode::Zh, "importer"};
  if (proj_default.has_value())
    return LanguageDecision{LanguageMode::Zh, "project-default"};
  return LanguageDecision{LanguageMode::Zh, "default"};
}

}  // namespace tiedirect
