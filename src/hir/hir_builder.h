// hir_builder.h -- Annotated AST -> HIR driver (design §1.2.5).
//
// HirBuilder::build() runs the desugar rules (Desugar) over the annotated
// AST and produces a HirModule. Generic instantiation requests from Sema
// are expanded here into concrete classes (design §2.7.2).
//
// The builder takes ALL source files of one build (with one shared
// SymbolTable from Sema) and produces ONE HirModule for the whole
// program. Generic expansion searches all units.
#pragma once

#include <map>
#include <memory>
#include <set>
#include <string>

#include "binding/binding_table.h"
#include "parser/ast.h"
#include "sema/sema.h"
#include "sema/symbol_table.h"
#include "sema/type_checker.h"
#include "desugar.h"
#include "hir.h"

namespace tiedirect {

class HirBuilder {
 public:
  HirBuilder(const std::vector<SemaFile>& files, SymbolTable& table,
             const std::vector<GenericInstantiation>& generic_requests,
             const BindingTable& bindings, Diagnostics& diags,
             const std::string& module_name = "");

  // Desugared HIR module, or nullptr when a desugar step failed
  // (diagnostics already reported; TD-I-102 / TD-F-306).
  std::unique_ptr<HirModule> build();

 private:
  std::unique_ptr<HirClass> lower_class(const ClassDecl& cls,
                                         const AstCompilationUnit& unit,
                                         const std::string& file_path,
                                         const std::string& concrete_name,
                                         const std::map<std::string,
                                                        const Type*>& subst);
  std::unique_ptr<HirFunction> lower_method(
      const MethodDecl& m, const Symbol* cls_sym,
      const AstCompilationUnit& unit, const std::string& file_path,
      const LowerCtx& ctx);
  std::unique_ptr<HirFunction> lower_property_read(
      const PropertyReadDecl& p, const Symbol* cls_sym,
      const AstCompilationUnit& unit, const std::string& file_path,
      const LowerCtx& ctx);
  std::unique_ptr<HirFunction> lower_property_write(
      const PropertyWriteDecl& p, const Symbol* cls_sym,
      const AstCompilationUnit& unit, const std::string& file_path,
      const LowerCtx& ctx);
  // Shared body lowering for methods / property accessors.
  std::unique_ptr<HirFunction> lower_callable(
      const Symbol* sym, const std::vector<Param>& params,
      TypeRef* return_type, AstStmt* body, bool is_single_line,
      const AstCompilationUnit& unit, const std::string& file_path,
      const LowerCtx& ctx);
  std::unique_ptr<HirExpr> lower_expr(const AstExpr* e, const LowerCtx& ctx);
  std::unique_ptr<HirStmt> lower_stmt(const AstStmt* s, const LowerCtx& ctx);
  // @code 合成方法抽取（第 3 段 W4）：把结绳方法体内的 @code 块抽为
  // 持有类中的静态合成方法，返回调用它的 CodeMethodCall 语句；
  // 非 @code 块（或不抽取的形态）返回 nullptr，调用方走正常降低。
  std::unique_ptr<HirStmt> extract_code_block(const AstStmt* s,
                                              const LowerCtx& ctx);
  // Local variable / constant declaration statement (shared by VarDecl
  // and ConstDecl).
  std::unique_ptr<HirStmt> lower_var_decl(const AstStmt& s,
                                          const LowerCtx& ctx, bool is_const);
  // Assignment statement lowering (Assign exprs are statements in HIR).
  std::unique_ptr<HirStmt> lower_assign_stmt(const BinaryExpr& assign,
                                             const LowerCtx& ctx);
  // Build the assignment statement from an already-lowered (and
  // already-converted) rhs value.
  std::unique_ptr<HirStmt> build_assign_stmt(const BinaryExpr& assign,
                                             std::unique_ptr<HirExpr> value,
                                             const LowerCtx& ctx);
  // Target expression for an assignment lhs (Local / FieldRead / IndexRead).
  std::unique_ptr<HirExpr> assign_target_expr(const AstExpr* lhs,
                                              const LowerCtx& ctx);
  // Apply a recorded implicit conversion to a lowered value.
  std::unique_ptr<HirExpr> apply_conversion(std::unique_ptr<HirExpr> value,
                                            int step,
                                            const Symbol* converter,
                                            const Type* target_type,
                                            SourceRange range);
  const ClassDecl* find_class_decl(const std::string& qualified_name) const;
  bool is_window_class(const Symbol* cls) const;
  bool class_has_init(const std::string& qualified_name) const;

  std::vector<SemaFile> files_;
  SymbolTable& table_;
  const std::vector<GenericInstantiation>& generic_requests_;
  const BindingTable& bindings_;
  Diagnostics& diags_;
  std::string module_name_;  // empty: fall back to first file's package
  TypeChecker checker_;
  std::unique_ptr<HirModule> module_;
  Desugar desugar_;
  std::set<std::string> classes_with_init_;
  bool failed_ = false;
};

}  // namespace tiedirect
