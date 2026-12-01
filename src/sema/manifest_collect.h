// manifest_collect.h -- Collect @附加权限 / @附加清单 / capability
// declarations into a ManifestDecl (design §1.2.10, §2.7.2, §6.1/§6.2).
//
// ManifestDecl 的规范定义在 src/manifest/manifest_decl.h（字段名与
// 此处原先的暂存版一致）；本文件只含收集器。
// Diagnostic codes used here are the MFT codes of design appendix A.5.
#pragma once

#include <string>
#include <vector>

#include "common/diagnostics.h"
#include "manifest/manifest_decl.h"
#include "parser/ast.h"

namespace tiedirect {

// Built-in capability -> required permission(s) table (design §6.1
// layer 2 "capabilities" table; stage-1 subset). Unknown capability
// names are recorded verbatim and validated by the caller (MFT-321
// fires in validate() when a known capability lacks its permission).
const std::vector<std::string>& capability_permissions(
    const std::string& capability);

class ManifestCollector {
 public:
  ManifestCollector(ManifestDecl& decl, Diagnostics& diags)
      : decl_(decl), diags_(diags) {}

  // Walk one class (its annotations + its members' annotations).
  void collect_from_class(const ClassDecl& cls, const std::string& file_path);
  void collect_from_method(const MethodDecl& m, const std::string& file_path);

  // Declare a capability explicitly (CLI --capability / project config).
  void add_capability(const std::string& name, SourceRange range,
                      const std::string& file_path);

  // End-of-collection validation: known capability without its required
  // permission -> MFT-321 (design §6.4 self-check C1).
  bool validate();

  const ManifestDecl& decl() const { return decl_; }

 private:
  // One annotation: dispatch by name. Returns false on a hard error.
  bool collect_annotation(const Annotation& ann, SourceRange range,
                          const std::string& file_path);
  bool collect_permission_arg(const std::string& arg, SourceRange range,
                              const std::string& file_path);
  bool collect_fragment(const Annotation& ann, SourceRange range,
                        const std::string& file_path);
  // Minimal single-root-element check for @附加清单 content (§6.2).
  static bool is_single_element(const std::string& xml);

  ManifestDecl& decl_;
  Diagnostics& diags_;
};

}  // namespace tiedirect
