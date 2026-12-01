// desugar.h -- Desugaring rules (design §1.2.5, §3.8).
//
// Each rule turns one sugared AST shape into plain HIR:
//   property read  -> Call to 取<属性名>  (write -> Call to 置<属性名>)
//   event block    -> handler HirFunction + RegisterEvent + dispatch table
//   loop (4 forms) -> Count / Iter / Cond (3 kinds; KeyValue rides on
//                     Iter with key/value extraction, §3.8 #4)
//   创建           -> Seq{alloc + field-init stores} (+ __td_init call)
//   @组件配置      -> layout construction code in __td_init
//   string/array literal -> construction call (StringLit interned,
//                     ArrayCtor node)
//
// A rule that meets a shape outside the desugar list reports TD-I-102
// (HIR->IR desugar failure) -- desugar gaps fail here, never in IR.
#pragma once

#include <functional>
#include <map>
#include <string>

#include "binding/binding_table.h"
#include "parser/ast.h"
#include "sema/symbol_table.h"
#include "hir.h"

namespace tiedirect {

// Lowering context shared by HirBuilder and Desugar.
struct LowerCtx {
  const Symbol* cls = nullptr;     // enclosing class symbol
  const Symbol* method = nullptr;  // enclosing method symbol
  // Generic substitution for monomorphised clones: param name -> type.
  std::map<std::string, const Type*> subst;
  std::string file_path;
  const AstCompilationUnit* unit = nullptr;  // enclosing file (type res.)
  // Qualified name of the class being lowered (concrete name for clones).
  std::string class_qualified_name;
  const Type* return_type = nullptr;  // enclosing method return type
};

class Desugar {
 public:
  Desugar(SymbolTable& table, TypeInterner& interner,
          const BindingTable& bindings, HirModule& module, Diagnostics& diags)
      : table_(table),
        interner_(interner),
        bindings_(bindings),
        module_(module),
        diags_(diags) {}

  // Substitute generic parameters in a type using the lowering context.
  const Type* subst_type(const Type* t, const LowerCtx& ctx) const;

  // Property read `obj.标题` (already resolved by Sema: accessor_symbol
  // set) -> Call to 取标题. `object` is the lowered receiver.
  std::unique_ptr<HirExpr> property_read(const FieldAccessExpr& ast_expr,
                                         std::unique_ptr<HirExpr> object,
                                         const LowerCtx& ctx);
  // Property write `obj.标题 = v` -> Call to 置标题(v). Returns a
  // statement (calls have no value in HIR statement position).
  std::unique_ptr<HirStmt> property_write(const FieldAccessExpr& ast_expr,
                                          std::unique_ptr<HirExpr> object,
                                          std::unique_ptr<HirExpr> value,
                                          const LowerCtx& ctx);
  // Getter / setter method name for an accessor symbol. PropertyRead /
  // PropertyWrite declarations named <prop> map to 取<prop> / 置<prop>;
  // an @属性读-annotated method already named 取<prop> keeps its name.
  static std::string getter_name(const Symbol* accessor);
  static std::string setter_name(const Symbol* accessor);

  // Loop (4 AST forms) -> one HirLoop (3 kinds). `lower_expr` /
  // `lower_stmt` are HirBuilder callbacks (HirBuilder owns the walk).
  using LowerExprFn =
      std::function<std::unique_ptr<HirExpr>(const AstExpr*, const LowerCtx&)>;
  using LowerStmtFn =
      std::function<std::unique_ptr<HirStmt>(const AstStmt*, const LowerCtx&)>;
  std::unique_ptr<HirStmt> desugar_loop(const LoopStmt& loop,
                                        const LowerExprFn& lower_expr,
                                        const LowerStmtFn& lower_stmt,
                                        const LowerCtx& ctx);

  // `创建 T` -> Seq{ alloc; field-init stores...; [__td_init call] }.
  // `field_decls` are the class's field declarations (for init exprs).
  std::unique_ptr<HirExpr> desugar_create(
      const CreateExpr& create_expr, const Symbol* class_sym,
      const std::vector<const VarDecl*>& field_decls,
      const LowerExprFn& lower_expr, const LowerCtx& ctx);

  // Event block -> handler function; the RegisterEvent statement is
  // appended to the class init function by HirBuilder.
  std::unique_ptr<HirFunction> desugar_event_block(
      const EventBlockDecl& eb, const ClassDecl& cls,
      const LowerStmtFn& lower_stmt, const LowerExprFn& lower_expr,
      const LowerCtx& ctx);

  // @组件配置 on a field -> init-function statements: create the
  // component, apply the config table in source order, attach it to its
  // parent layout (or the window when it is the root layout and the
  // class is window-based).
  std::vector<std::unique_ptr<HirStmt>> desugar_component_config(
      const VarDecl& field, const Type* field_type, const Symbol* comp_class,
      const Symbol* parent_class, const LowerExprFn& lower_expr,
      bool is_window_class, const LowerCtx& ctx);

  // String literal -> interned StringLit; array literal -> ArrayCtor.
  std::unique_ptr<HirExpr> desugar_string(const StringLiteral& e);
  std::unique_ptr<HirExpr> desugar_array(const ArrayLiteralExpr& e,
                                         const std::vector<const Type*>&
                                             /*elem_types*/);

  // @code B statement -> one CodeCall (platform call or Tiecode call).
  // Returns nullptr + TD-I-102 when the fragment cannot be mapped to a
  // single call (should not happen after Sema's subset check).
  std::unique_ptr<HirStmt> desugar_code(const CodeStmt& code,
                                        const LowerCtx& ctx);

 private:
  // Parse a B-subset call fragment into receiver / method / arg texts.
  // Fragment shapes: "recv.method(a, b)", "recv.method()", "method()".
  // Returns false when the shape is not a single call.
  static bool parse_call_fragment(const std::string& text,
                                  std::string& receiver,
                                  std::string& method,
                                  std::vector<std::string>& arg_texts);
  // Lower one # reference point to a value expression.
  std::unique_ptr<HirExpr> lower_code_ref(const CodeRef& ref,
                                          const LowerCtx& ctx);

  SymbolTable& table_;
  TypeInterner& interner_;
  const BindingTable& bindings_;
  HirModule& module_;
  Diagnostics& diags_;
};

}  // namespace tiedirect
