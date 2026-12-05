// code_b_resolve.h -- @code scheme B '#' reference-point resolution
// (design §2.5.1). Runs in the Attribute pass, on the same symbol table
// as ordinary name resolution. Each reference point is written back with
// three items (resolved_symbol / resolved_type / const_value or
// binding_id); a missing item means "unresolved" and IR must reject it.
//
// Resolution is to IR call references: a resolved call becomes
// CallBinding (platform call, native side via JNI) or a normal
// call/call_virt when the reference names a Tiecode-side symbol.
#pragma once

#include <string>

#include "parser/ast.h"
#include "binding/binding_table.h"
#include "symbol_table.h"
#include "types.h"

namespace tiedirect {

// Context for resolving one @code statement: enclosing class/method and
// the file it came from.
struct CodeBContext {
  const Symbol* current_class = nullptr;
  const Symbol* current_method = nullptr;  // null outside a method
  bool in_static_method = false;
  std::string file_path;
  std::string main_package;    // "" when the project declares no main pkg
  std::string source_path;     // project-relative path of this file
  std::string compile_time;    // fixed per compilation (for #sys<time>)
  // Enclosing catch block (stage-3 W2, for #错误 resolution): the caught
  // exception's binary name ("" when not inside a catch block) and the
  // catch variable's name. catch_is_multi: a multi-catch `A | B e` --
  // #错误<码> cannot fold to one constant there (each type may map to
  // a different code).
  std::string catch_exception_binary;
  std::string catch_var_name;
  bool catch_is_multi = false;
  // Java 上下文（第 3 段 W4，A 形态 JavaRefExpr 用；B 形态 CodeStmt
  // 留空）：当前词法作用域（#名称 可解析到包围方法的局部变量/参数，
  // Java 遮挡规则：局部优先于成员）与生命周期体作用域（非空 = 在
  // 生命周期体内，包围局部不可引用，报 TD-F-511）。in_anon_body：
  // 在匿名类/lambda 体内（引用走捕获，不触发生命周期限制）。
  // java_context：真 = A 形态（Java 遮挡规则 + 局部查找）；假 =
  // B 形态（沿用成员优先的既有顺序）。
  const Scope* scope = nullptr;
  const Scope* lifecycle_scope = nullptr;
  bool in_anon_body = false;
  bool java_context = false;
};

class CodeBResolver {
 public:
  CodeBResolver(SymbolTable& table, TypeInterner& interner,
                const BindingTable& bindings, Diagnostics& diags)
      : table_(table),
        interner_(interner),
        bindings_(bindings),
        diags_(diags) {}

  // Resolve every '#' point in one CodeStmt. Returns false when any point
  // failed (diagnostics already reported). Also validates the statement
  // form: a tagged `@code(header)` -> TD-F-403; a fragment containing a
  // beyond-subset shape (local declaration, if/loop, try/catch, anonymous
  // class, lambda, method declaration, unbalanced '{') -> TD-F-504 for
  // the WHOLE block (design §2.5).
  bool resolve(CodeStmt& stmt, const CodeBContext& ctx);

  // Resolve a single reference point (used by tests).
  bool resolve_ref(CodeRef& ref, const CodeBContext& ctx);

 private:
  bool resolve_this(CodeRef& ref, const CodeBContext& ctx);
  bool resolve_name(CodeRef& ref, const CodeBContext& ctx);
  bool resolve_class(CodeRef& ref, const CodeBContext& ctx);
  bool resolve_member(CodeRef& ref, const CodeBContext& ctx);
  bool resolve_expr(CodeRef& ref, const CodeBContext& ctx);
  bool resolve_get_set(CodeRef& ref, const CodeBContext& ctx);
  bool resolve_sys(CodeRef& ref, const CodeBContext& ctx);
  // #错误<码|信息> (stage-3 W2): only inside a catch block; <码> folds
  // to the mapped error code (generic 1 when unmapped), <信息> resolves
  // to the java/lang/Throwable.getMessage binding.
  bool resolve_error(CodeRef& ref, const CodeBContext& ctx);
  // Heuristic subset check on the raw Java fragment text.
  bool fragment_is_subset(const std::string& text, SourceRange range,
                          const std::string& file_path);

  SymbolTable& table_;
  TypeInterner& interner_;
  const BindingTable& bindings_;
  Diagnostics& diags_;
};

}  // namespace tiedirect
