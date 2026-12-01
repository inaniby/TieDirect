// `.d.t` validation (design §5.6, rules R1-R10): every class, method
// and field declared in a .d.t file is checked item-by-item against the
// binding table by (class name, member name, descriptor). Mismatch is a
// compile-time DT-21x error. On success the Chinese names are entered
// into the binding table's reverse indexes.
#pragma once

#include <string>

#include "binding/binding_table.h"
#include "binding/dt_parser.h"
#include "common/diagnostics.h"

namespace tiedirect {

// Validate one .d.t file against `bindings`. Returns false when any
// DT-21x error was recorded. On success the file's Chinese names are
// added to `bindings` reverse indexes (per-file isolation: a failing
// file contributes no names, §5.6).
// snake_case is primary (driver seam); CamelCase forwards to it.
bool validate_dt_file(const std::string& dt_path, BindingTable& bindings,
                      Diagnostics& diags);
bool validate_dt_text(const std::string& text, const std::string& path,
                      BindingTable& bindings, Diagnostics& diags);
inline bool ValidateDtFile(const std::string& dt_path, BindingTable& bindings,
                           Diagnostics& diags) {
  return validate_dt_file(dt_path, bindings, diags);
}
inline bool ValidateDtText(const std::string& text, const std::string& path,
                           BindingTable& bindings, Diagnostics& diags) {
  return validate_dt_text(text, path, bindings, diags);
}

// Stage-1 stand-in for sema's "Tiecode type -> descriptor" mapping
// table (§5.6: the real table is sema's; the validator only needs the
// descriptor-level comparison). Returns false + sets `error` on an
// unknown type name.
bool DtTypeToDescriptor(const std::string& type_name, std::string* descriptor,
                        std::string* error);

// Parse an @TiecodeMethod signature string
// `方法名(参数类型, …): 返回类型` (D-N5). Types are Java binary names
// ('/' or '.' separated) or base letters. Returns false + DT-225
// diagnostic on malformed input.
bool ParseTiecodeMethodSignature(const std::string& sig, std::string* name,
                                 std::string* descriptor, Diagnostics& diags,
                                 const std::string& dt_path, uint32_t line);

}  // namespace tiedirect
