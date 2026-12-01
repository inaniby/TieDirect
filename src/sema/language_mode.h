// language_mode.h -- Language-mode decision chain (design §2.6).
//
// Chain (per file, highest first):
//   CLI --language > file declaration > project per-file entry
//   > importer inheritance (one level only) > project default > zh.
// Conflicts are ERRORS, never silent overrides (TD-F-509). Nothing is
// guessed from file content. Stage 1 accepts zh only: `en` at ANY level
// -> TD-F-505 immediately. Unknown language value -> TD-F-502.
// File declaration: `// tiedirect:language=zh`, within the first 3 lines
// and before any code; a declaration after line 3 -> TD-F-503
// (appendix A.1). One file may carry at most one declaration value;
// two differing declarations in one file -> TD-F-509.
#pragma once

#include <map>
#include <optional>
#include <string>

#include "common/diagnostics.h"
#include "parser/ast.h"

namespace tiedirect {

enum class LanguageMode : uint8_t { Zh, En };

struct LanguageDecision {
  LanguageMode mode = LanguageMode::Zh;
  // "cli" / "file-decl" / "project-file" / "importer" /
  // "project-default" / "default"
  std::string source;
};

// CLI input: --language value as written ("zh"/"en"/other), if given.
struct CliLanguageOptions {
  std::optional<std::string> language;  // as written on the command line
};

// Project config input (tiedirect.proj [language] section): project
// default + per-file entries (relative path -> language as written).
struct ProjectLanguageConfig {
  std::optional<std::string> default_language;
  std::map<std::string, std::string> per_file;
};

struct LanguageInputs {
  CliLanguageOptions cli;
  ProjectLanguageConfig project;
  // Direct importer's decided language ("zh"/"en"), when this file is
  // being compiled as an import and has no declaration of its own.
  // Only one level of inheritance (design §2.6).
  std::optional<std::string> importer_language;
};

// Scan the first 3 lines of `source_text` for a file declaration.
// Returns the declared value ("zh"/"en"/other as written), or nullopt
// when there is none. Reports TD-F-503 (declaration past line 3 or
// after code) and TD-F-509 (two differing declarations) via `diags`.
std::optional<std::string> parse_file_language_decl(
    const std::string& source_text, const std::string& file_path,
    Diagnostics& diags);

// Decide the language for ONE source file. On any conflict / unknown
// value / `en`, reports through `diags` and returns nullopt (compilation
// stops at the frontend entry; no tokens are produced).
std::optional<LanguageDecision> decide_language(
    const std::string& source_text, const std::string& relative_path,
    const LanguageInputs& inputs, Diagnostics& diags);

}  // namespace tiedirect
