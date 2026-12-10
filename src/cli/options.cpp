// options.cpp — 参数/配置/包名派生/版本文案/诊断打印的实现。
#include "options.h"

#include "manifest/capabilities.h"  // load_capabilities (W8, D-CLI-4)
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <sstream>

#if __has_include("../common/version.h")
#include "../common/version.h"
#define TIECC_HAVE_COMMON_VERSION 1
#endif

#ifndef TIECC_GIT_HASH
#define TIECC_GIT_HASH "unknown"
#endif

namespace tiedirect {

namespace {

// INI 行处理：去首尾空白；';' 注释（行首，或空白后的 ';' 起到行尾）。
std::string trim(const std::string& s) {
  size_t b = 0;
  while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  size_t e = s.size();
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

std::string stripInlineComment(const std::string& s) {
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == ';' && (i == 0 || std::isspace(static_cast<unsigned char>(s[i - 1])))) {
      return trim(s.substr(0, i));
    }
  }
  return trim(s);
}

std::string unquote(const std::string& s) {
  if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
    return s.substr(1, s.size() - 2);
  }
  return s;
}

bool parseIntStrict(const std::string& s, int& out) {
  if (s.empty()) return false;
  size_t i = 0;
  if (s[0] == '-') i = 1;
  if (i >= s.size()) return false;
  for (; i < s.size(); ++i) {
    if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
  }
  try {
    out = std::stoi(s);
  } catch (...) {
    return false;
  }
  return true;
}

}  // namespace

std::vector<std::string> splitCommaList(const std::string& s) {
  std::vector<std::string> out;
  std::stringstream ss(s);
  std::string item;
  while (std::getline(ss, item, ',')) {
    item = trim(item);
    if (!item.empty()) out.push_back(item);
  }
  return out;
}

std::string asciiLower(const std::string& s) {
  std::string out = s;
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

bool loadProjectConfig(const std::string& project_dir, ProjectConfig& out,
                       std::string& error) {
  std::string path = project_dir;
  if (!path.empty() && path.back() != '/') path += '/';
  path += "tiedirect.proj";
  std::ifstream in(path);
  if (!in) {
    error = "找不到工程配置 tiedirect.proj（当前目录不是 TieDirect 工程）";
    return false;
  }
  out = ProjectConfig();
  out.config_path = path;

  std::string section;
  std::string line;
  int lineno = 0;
  while (std::getline(in, line)) {
    ++lineno;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    std::string t = stripInlineComment(line);
    if (t.empty()) continue;
    if (t.front() == '[' && t.back() == ']') {
      section = asciiLower(trim(t.substr(1, t.size() - 2)));
      if (section == "dependencies") out.has_dependencies_section = true;
      if (section == "android") out.has_android = true;
      continue;
    }
    size_t eq = t.find('=');
    if (eq == std::string::npos) {
      error = "tiedirect.proj 第 " + std::to_string(lineno) + " 行不是 key = value 形态";
      return false;
    }
    std::string key = asciiLower(trim(t.substr(0, eq)));
    std::string value = unquote(trim(t.substr(eq + 1)));
    int num = 0;
    if (section == "project") {
      if (key == "name") out.name = value;
      else if (key == "language") out.language = value;
      else if (key == "version") out.version_name = value;
      else if (key == "version_name") out.version_name = value;
      else if (key == "version_code") {
        if (!parseIntStrict(value, num)) {
          error = "tiedirect.proj [project] version_code 不是整数";
          return false;
        }
        out.version_code = num;
      }
    } else if (section == "android") {
      if (key == "package") out.package = value;
      else if (key == "package_prefix") out.package_prefix = value;
      else if (key == "label") out.label = value;
      else if (key == "icon") out.icon = value;  // D-INT-121: 自定义图标母版
      else if (key == "abi") out.abi = value;
      else if (key == "min_sdk") {
        if (!parseIntStrict(value, num)) {
          error = "tiedirect.proj [android] min_sdk 不是整数";
          return false;
        }
        out.min_sdk = num;
      } else if (key == "target_sdk") {
        if (!parseIntStrict(value, num)) {
          error = "tiedirect.proj [android] target_sdk 不是整数";
          return false;
        }
        out.target_sdk = num;
      }
    } else if (section == "files") {
      out.files[key] = value;
    } else if (section == "language") {
      if (key == "default") out.language = value;
    }
    // [dependencies] 与未知节/未知键：第 1 阶段忽略（[dependencies] 另由
    // CLI-041 警告；未知键不报错，防新键误杀）。
  }
  if (out.label.empty()) out.label = out.name;
  if (out.package.empty() && !out.name.empty()) {
    out.package = derivePackageName(out.name, out.package_prefix);
  }
  return true;
}

std::string derivePackageSegment(const std::string& project_name) {
  // 非 ASCII 字节（UTF-8 多字节字符的每个字节）变 '_'；ASCII 字母数字保留
  //（字母小写化）；其余 ASCII 标点变 '_'。
  std::string seg;
  for (unsigned char c : project_name) {
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
      seg += static_cast<char>(c);
    } else if (c >= 'A' && c <= 'Z') {
      seg += static_cast<char>(c - 'A' + 'a');
    } else {
      seg += '_';
    }
  }
  // 段首须字母：去掉首部非字母（'_' 与数字）；数字开头补 'a'。
  size_t first_alpha = seg.find_first_of("abcdefghijklmnopqrstuvwxyz");
  if (first_alpha == std::string::npos) return "app";
  seg = seg.substr(first_alpha);
  return seg;
}

std::string derivePackageName(const std::string& project_name,
                              const std::string& prefix) {
  std::string seg = derivePackageSegment(project_name);
  std::string full = prefix.empty() ? seg : (prefix + "." + seg);
  // 上限 115 字节：超长时截断段尾（保留前缀完整）。
  if (full.size() > 115) {
    size_t keep = 115 > prefix.size() + 1 ? 115 - prefix.size() - 1 : 0;
    if (keep == 0) return prefix.substr(0, 115);
    full = prefix + "." + seg.substr(0, keep);
  }
  return full;
}

std::string deriveAsciiSoName(const std::string& package_name,
                              const std::string& fallback) {
  std::string seg;
  size_t dot = package_name.rfind('.');
  seg = (dot == std::string::npos) ? package_name
                                   : package_name.substr(dot + 1);
  if (seg.empty()) return derivePackageSegment(fallback);
  // 包名最后一段本身已是 ASCII 安全名（字母开头、仅字母数字下划线）
  // 时原样返回，保留大小写；否则按包名派生规则做 ASCII 清洗。
  bool safe = std::isalpha(static_cast<unsigned char>(seg[0]));
  for (size_t i = 0; safe && i < seg.size(); ++i) {
    unsigned char c = static_cast<unsigned char>(seg[i]);
    if (c >= 0x80 || (!std::isalnum(c) && c != '_')) safe = false;
  }
  if (safe) return seg;
  return derivePackageSegment(seg);
}

bool isValidPackageName(const std::string& package) {
  // [a-zA-Z][a-zA-Z0-9_]*(\.[a-zA-Z][a-zA-Z0-9_]*)+，至少两段（§6.3）。
  if (package.empty()) return false;
  size_t segments = 0;
  size_t i = 0;
  while (i < package.size()) {
    size_t dot = package.find('.', i);
    std::string seg = package.substr(i, dot == std::string::npos
                                            ? std::string::npos
                                            : dot - i);
    if (seg.empty()) return false;
    unsigned char c0 = static_cast<unsigned char>(seg[0]);
    if (!std::isalpha(c0)) return false;
    for (size_t j = 1; j < seg.size(); ++j) {
      unsigned char c = static_cast<unsigned char>(seg[j]);
      if (!std::isalnum(c) && c != '_') return false;
    }
    ++segments;
    if (dot == std::string::npos) break;
    i = dot + 1;
  }
  return segments >= 2;
}

std::string tieccVersionString() {
#if defined(TIECC_HAVE_COMMON_VERSION)
  return std::string("tiecc ") + tiedirect::kTieccVersion + " (IR v" +
         std::to_string(tiedirect::kIrVersion) + ", " +
         std::string(TIECC_GIT_HASH) + ")";
#else
  // common/version.h 未落盘时的冻结值（§1.2.6：kIrVersion=1）。
  return "tiecc 0.0.1-dev (IR v1, " + std::string(TIECC_GIT_HASH) + ")";
#endif
}

bool isKnownCapability(const std::string& name) {
  // W8 (D-CLI-4, S2-N28): the single source of truth is
  // capabilities.def, loaded through manifest::load_capabilities()
  // (compile-time embedded, no runtime file). No hardcoded list here.
  std::vector<CapabilityEntry> table;
  Diagnostics diags;
  if (!load_capabilities(&table, diags)) return false;
  return find_capability(table, name) != nullptr;
}

std::string knownCapabilitiesList() {
  std::vector<CapabilityEntry> table;
  Diagnostics diags;
  if (!load_capabilities(&table, diags)) return "";
  std::vector<std::string> names = known_capability_names(table);
  std::string out;
  for (size_t i = 0; i < names.size(); ++i) {
    if (i != 0) out += ", ";
    out += names[i];
  }
  return out;
}

void printDiagnostic(const Diagnostic& d, bool verbose) {
  std::string loc;
  if (!d.file_path.empty() && d.range.begin.line != 0) {
    loc = d.file_path + ":" + std::to_string(d.range.begin.line) + ":" +
          std::to_string(d.range.begin.column) + ": ";
  } else {
    loc = "tiecc: ";
  }
  std::cerr << loc << d.code << ": " << d.message << "\n";
  if (verbose && !d.hint.empty()) {
    std::cerr << "  提示：" << d.hint << "\n";
  }
  std::cerr << std::flush;
}

void printFirstError(const Diagnostics& diags, bool verbose) {
  if (!diags.has_errors()) return;
  printDiagnostic(diags.first_error(), verbose);
  size_t n = diags.error_count();
  if (n > 1) {
    std::cerr << "（共 " << n
              << " 个错误，见 tiecc diagnose --json）\n"
              << std::flush;
  }
}

void printAllErrors(const Diagnostics& diags, bool verbose) {
  for (const auto& d : diags.items()) {
    if (d.level == Diagnostic::Level::Error) printDiagnostic(d, verbose);
  }
  for (const auto& d : diags.items()) {
    if (d.level == Diagnostic::Level::Warning) printDiagnostic(d, verbose);
  }
}

std::string closestWord(const std::string& word,
                        const std::vector<std::string>& candidates) {
  // 编辑距离（Levenshtein）最小者；距离 > 3 或候选为空时不建议。
  std::string best;
  size_t best_dist = 4;
  for (const auto& cand : candidates) {
    size_t m = word.size(), n = cand.size();
    std::vector<size_t> prev(n + 1), cur(n + 1);
    for (size_t j = 0; j <= n; ++j) prev[j] = j;
    for (size_t i = 1; i <= m; ++i) {
      cur[0] = i;
      for (size_t j = 1; j <= n; ++j) {
        size_t cost = word[i - 1] == cand[j - 1] ? 0 : 1;
        cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + cost});
      }
      prev.swap(cur);
    }
    if (prev[n] < best_dist) {
      best_dist = prev[n];
      best = cand;
    }
  }
  return best;
}

}  // namespace tiedirect
