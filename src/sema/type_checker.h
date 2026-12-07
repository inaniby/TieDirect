// type_checker.h -- Name resolution (design §2.7.2 order), overload
// resolution, property resolution, and the shared assignability check.
//
// Name resolution order (frozen by design §1.3):
//   lexical locals -> current-class members -> same file -> same package
//   -> explicitly imported package / symbol -> fully qualified name.
// Hits in two or more DIFFERENT steps naming DIFFERENT symbols are
// ambiguous -> TD-F-301 (never take the first, never guess). The same
// symbol reached through several paths is deduplicated, not ambiguous.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "parser/ast.h"
#include "conversions.h"
#include "generics.h"
#include "symbol_table.h"
#include "types.h"

namespace tiedirect {

// Context for one name lookup: the file being checked, the enclosing
// class (if any) and the innermost lexical scope (if any).
struct NameContext {
  const AstCompilationUnit* unit = nullptr;  // owning file (package/imports)
  const Symbol* current_class = nullptr;  // enclosing class, if any
  const Scope* scope = nullptr;           // innermost lexical scope
  std::string file_path;                  // diagnostics path
};

// Property access resolution result (design §2.7.2: field wins over
// accessor; the actual getter/setter call rewrite happens in HIR).
struct PropertyResolution {
  enum class Kind { NotFound, Field, Getter, Setter };
  Kind kind = Kind::NotFound;
  const Symbol* symbol = nullptr;  // field, or 取<名>/置<名> method
  const Type* type = nullptr;      // property value type
};

class TypeChecker {
 public:
  TypeChecker(SymbolTable& table, TypeInterner& interner, Diagnostics& diags)
      : table_(table),
        interner_(interner),
        diags_(diags),
        conversions_(table, interner),
        generics_(table, interner, diags) {}

  SymbolTable& table() { return table_; }
  TypeInterner& interner() { return interner_; }
  Diagnostics& diags() { return diags_; }
  Conversions& conversions() { return conversions_; }
  Generics& generics() { return generics_; }
  const Generics& generics() const { return generics_; }

  // -- names ---------------------------------------------------------------
  // Resolve an identifier (variable / member / type name) in context.
  // Returns nullptr + TD-F-301 on "not found" or "ambiguous".
  const Symbol* resolve_name(const std::string& name,
                             const NameContext& ctx, SourceRange range);
  // All distinct symbols the name resolves to, in resolution order
  // (used by tests and by the ambiguity diagnostic).
  std::vector<const Symbol*> resolve_name_all(const std::string& name,
                                              const NameContext& ctx);
  // Resolve a type reference in context (locals do not apply to types).
  const Type* resolve_type_ref(const TypeRef& ref, const NameContext& ctx);
  // Resolve a qualified name "包.类" / "包.类.成员" directly.
  const Symbol* resolve_qualified(const std::string& qualified,
                                  const NameContext& ctx, SourceRange range);

  // -- members ---------------------------------------------------------------
  // Overload resolution (DECISIONS.md #4): same name, different params.
  // Picks the viable overload with the lowest total conversion cost
  // (exact = 0, then conversion step number); a tie is ambiguous.
  // `arg_types` are the explicit argument types; candidates whose tail
  // parameters lack defaults and exceed the argument count are not viable.
  // Returns nullptr + TD-F-301 on no-viable / ambiguous.
  // 第 4 阶段 C9 (S4-C5 (a)): `expected_return` / `expected_task`
  // 只在最低代价出现平局时作决胜——返回类型与期望类型相容（或为
  // 任务<T>，当 expected_task 为真）的候选胜出；恰一个胜出即取之，
  // 无一胜出或多于一个胜出仍报 TD-F-301（不静默选错；见 DEVIATIONS.md
  // D-68）。无平局时期望类型不起作用（类型不符由用点的 TD-F-302 报）。
  const Symbol* resolve_overload(const std::vector<const Symbol*>& candidates,
                                 const std::vector<const Type*>& arg_types,
                                 SourceRange range,
                                 const std::string& name,
                                 const Type* expected_return = nullptr,
                                 bool expected_task = false);
  // Fill default parameters for a chosen overload: returns false +
  // TD-F-303 when a hole sits on a parameter without a default, or when
  // there are too many arguments. On success `filled` has one entry per
  // formal parameter: the explicit argument (same pointer as in `args`)
  // or a fresh arena clone of the parameter's default expression.
  // Conversion info for explicit arguments is recorded on the filled
  // nodes themselves (conversion_step / converter_symbol); an entry is
  // explicit iff i < args.size() && args[i] != nullptr.
  bool fill_defaults(const Symbol* callee,
                     std::vector<AstExpr*>& args,
                     std::vector<AstExpr*>& filled,
                     SourceRange range, const std::string& file_path);
  // Property access: field first, then accessor (取<名> / 置<名>).
  PropertyResolution resolve_property(const Type* receiver_type,
                                      const std::string& name, bool is_write,
                                      SourceRange range);
  // Is `sub` assignable to `super` (inheritance / 对象 root)?
  bool is_subtype(const Type* sub, const Type* super) const {
    return table_.is_derived_from(sub, super);
  }
  // Shared assignability check (assignment / argument / return):
  // returns the conversion applied, or reports TD-F-302.
  std::optional<Conversion> check_assignable(const Type* from,
                                             const Type* to, SourceRange range,
                                             const std::string& file_path,
                                             bool null_literal = false);
  // Result type of a binary operator, or nullptr + TD-F-302.
  const Type* binary_result(const std::string& op, const Type* lhs,
                            const Type* rhs, SourceRange range,
                            const std::string& file_path);
  // `属于` check: the two sides must stand in a plausible type relation.
  bool check_belongs(const Type* lhs, const Type* rhs, SourceRange range,
                     const std::string& file_path);

 private:
  SymbolTable& table_;
  TypeInterner& interner_;
  Diagnostics& diags_;
  Conversions conversions_;
  Generics generics_;
};

}  // namespace tiedirect
