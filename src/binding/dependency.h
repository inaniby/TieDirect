// `@外部依赖库` declarations (design §5.5): path resolution, directory
// expansion, 不打包, 排除. This module parses the annotation *text*
// (as collected by sema); it does not read .t source itself.
#pragma once

#include <string>
#include <vector>

#include "common/diagnostics.h"

namespace tiedirect {

// One parsed @外部依赖库 declaration.
struct DependencyDecl {
  std::string raw_path;       // as written in the annotation
  std::string resolved_path;  // resolved against the declaring file's dir
  bool packaged = true;       // false when 不打包=真
  std::vector<std::string> exclusions;  // binary names, '/' separated
  uint32_t line = 0;
  std::string declaring_file;
};

// Parse `@外部依赖库("path"[, 不打包=真][, 排除="A, B"])`.
// `annotation_text` is the full annotation including the leading '@'.
// Paths are resolved against `base_dir` (the declaring .t file's dir).
// Returns false + BND-14x on malformed input.
bool ParseDependencyDecl(const std::string& annotation_text,
                         const std::string& base_dir,
                         const std::string& declaring_file, uint32_t line,
                         DependencyDecl* out, Diagnostics& diags);

// Expand declarations into an explicit archive list (§5.5):
// directories expand to their direct .aar/.jar children in dictionary
// order; duplicate declarations are deduped (BND-196 warning) or
// rejected on conflict (BND-143); empty directories are BND-141;
// missing paths are BND-142.
// Outputs are parallel vectors: paths / packaged flags / exclusions.
bool ExpandDependencies(const std::vector<DependencyDecl>& decls,
                        std::vector<std::string>* paths,
                        std::vector<bool>* packaged_flags,
                        std::vector<std::vector<std::string>>* exclusions,
                        Diagnostics& diags);

}  // namespace tiedirect
