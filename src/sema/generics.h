// generics.h -- Generic instantiation: resolution + type checking +
// request table. Class bodies are NOT copied here (design §2.7.2 /
// §0.4 S-8); HIR expands the request table into concrete classes.
//
// Concrete class names are deterministic (design §3.2):
//   容器<文本> -> 容器__文本
//   容器<容器<文本>> -> 容器__容器__文本
//   name clash -> append __2, __3, ... (no random names).
#pragma once

#include <string>
#include <vector>

#include "parser/ast.h"
#include "symbol_table.h"
#include "types.h"

namespace tiedirect {

struct GenericInstantiation {
  std::string generic_qualified_name;  // e.g. "集合"
  std::vector<const Type*> type_args;  // concrete argument types
  std::string concrete_name;           // mangled, e.g. "集合__文本"
  const Type* concrete_type = nullptr;  // interned instance type
  const Symbol* concrete_symbol = nullptr;
  SourceRange range;
};

// Deterministic concrete-name mangling (design §3.2). Nested generics
// recurse: 容器<容器<文本>> -> 容器__容器__文本. The `taken` set lets the
// caller disambiguate clashes with a __2/__3 suffix.
std::string mangle_concrete_name(const std::string& generic_name,
                                 const std::vector<const Type*>& args);

class Generics {
 public:
  Generics(SymbolTable& table, TypeInterner& interner, Diagnostics& diags)
      : table_(table), interner_(interner), diags_(diags) {}

  // Resolve a TypeRef that names a generic instantiation (or a plain type
  // reference). On success returns the (possibly generic-instance) Type
  // and records a request in the table (deduped). On failure returns
  // nullptr and reports TD-F-302 (argument count / constraint) or
  // TD-F-301 (unknown generic class).
  const Type* resolve_type_ref(const TypeRef& ref,
                               const std::string& file_path);

  // Resolve a bare generic parameter name in scope (returns the Type for
  // the parameter itself -- a Class type named after the parameter -- or
  // nullptr when the name is not a generic parameter of `generic_def`).
  const Type* resolve_generic_param(const std::string& name,
                                    const Symbol* generic_def);

  const std::vector<GenericInstantiation>& requests() const {
    return requests_;
  }

 private:
  const Type* resolve_plain(const TypeRef& ref,
                            const std::string& file_path);
  SymbolTable& table_;
  TypeInterner& interner_;
  Diagnostics& diags_;
  std::vector<GenericInstantiation> requests_;
};

}  // namespace tiedirect
