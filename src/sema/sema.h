// sema.h -- Semantic analysis driver: Enter (registration) -> Attribute
// (annotation / checking), in place on the same AST (design §2.7.2).
//
// Sema runs over ALL source files of one build with ONE shared symbol
// table (cross-file symbols, e.g. a class in the stdlib used by the
// main file, resolve through it; registry serialization is stage 4).
// Sema::run() returns false when any Error was reported (in which case
// HIR must not run). Generic instantiation only resolves + type-checks
// and records requests; class bodies are expanded by HIR
// (design §2.7.2 / §0.4 S-8).
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "binding/binding_table.h"
#include "code_b_resolve.h"
#include "common/arena.h"
#include "generics.h"
#include "manifest_collect.h"
#include "parser/ast.h"
#include "symbol_table.h"
#include "type_checker.h"
#include "types.h"

namespace tiedirect {

struct EventInfo {
  std::string class_name;
  std::string name;
  int number = 0;  // class-local, from 1
  FunctionSignature signature;
  SourceRange range;
};

struct EventBlockInfo {
  std::string class_name;
  std::string target_name;  // object expression as written (ident/field)
  std::string event_name;
  int event_number = 0;
  std::string handler_qualified_name;  // 类.对象.事件
  SourceRange range;
};

struct SubscriptionInfo {
  std::string class_name;
  SourceRange range;
  bool is_auto_inserted = false;
};

// One source file handed to Sema: its parsed unit plus the
// project-relative path used in diagnostics.
struct SemaFile {
  AstCompilationUnit* unit = nullptr;
  std::string file_path;
};

class Sema {
 public:
  Sema(const std::vector<SemaFile>& files, Arena& arena,
       const BindingTable& bindings, Diagnostics& diags)
      : files_(files),
        arena_(arena),
        bindings_(bindings),
        diags_(diags),
        table_(interner_),
        checker_(table_, interner_, diags_),
        manifest_(manifest_decl_, diags_),
        code_resolver_(table_, interner_, bindings_, diags_) {}

  // Two passes over all files; returns false on any Error.
  bool run();

  const SymbolTable& symbol_table() const { return table_; }
  // Mutable access for the HIR builder (Desugar resolves generic
  // instantiations against the table). The Sema object must outlive the
  // HirBuilder using this reference.
  SymbolTable& symbol_table_mut() { return table_; }
  const ManifestDecl& manifest_decl() const { return manifest_decl_; }
  const std::vector<GenericInstantiation>& generic_instantiations() const {
    return checker_.generics().requests();
  }
  const std::vector<EventInfo>& events() const { return events_; }
  const std::vector<EventBlockInfo>& event_blocks() const {
    return event_blocks_;
  }
  const std::vector<SubscriptionInfo>& subscriptions() const {
    return subscriptions_;
  }

  // Compile defines for @编译条件 (default: 调试版=true, 正式版=false).
  // `debug_build=false` flips them (正式版 build).
  void set_debug_build(bool debug_build);
  void add_define(const std::string& name, bool value) {
    defines_[name] = value;
  }
  // Fixed compile timestamp used for #sys<time> (one value per build).
  void set_compile_time(const std::string& t) { compile_time_ = t; }
  const std::string& compile_time() const { return compile_time_; }

 private:
  // -- Enter pass ------------------------------------------------------------
  void enter();
  void enter_file(SemaFile& file);
  void enter_class(SemaFile& file, ClassDecl& cls);
  void enter_method(Symbol* owner, MethodDecl& m, SymbolKind kind,
                    SemaFile& file);
  void enter_property_read(Symbol* owner, PropertyReadDecl& p,
                           SemaFile& file);
  void enter_property_write(Symbol* owner, PropertyWriteDecl& p,
                            SemaFile& file);
  void enter_field(Symbol* owner, AstStmt& field, SemaFile& file);
  void enter_event(Symbol* owner, DefineEventDecl& e, SemaFile& file);
  // @编译条件 evaluation (Enter): true = keep, false = cut.
  // Returns false + TD-F-307 when the expression is not constant.
  bool eval_compile_condition(const Annotation& ann, SourceRange range,
                              const std::string& file_path, bool& result);
  bool eval_condition_text(const std::string& text, bool& result);
  // Annotation dispatch for one declaration; returns false on hard error.
  // `is_class_level` selects which annotations are legal here.
  bool dispatch_annotations(const std::vector<Annotation*>& anns,
                            Symbol* sym, SourceRange range,
                            const std::string& file_path,
                            bool is_class_level);
  bool is_known_annotation(const std::string& name) const;
  bool is_keyword_name(const std::string& name) const;

  // Statement / expression checking. `Ctx` carries the enclosing state.
  // Statement / expression checking. `Ctx` carries the enclosing state.
  struct Ctx {
    const AstCompilationUnit* unit = nullptr;
    const Symbol* cls = nullptr;
    const Symbol* method = nullptr;
    // 含 has_await 写回的声明节点（MethodDecl / PropertyReadDecl /
    // PropertyWriteDecl 之一；Await 检查时写回）。
    AstNode* method_decl = nullptr;
    const Type* return_type = nullptr;  // null = void method
    bool in_async = false;
    int loop_depth = 0;
    Scope* scope = nullptr;  // innermost lexical scope (owned by caller)
    std::string file_path;
  };

  // -- Attribute pass ---------------------------------------------------------
  void attribute();
  void attribute_file(SemaFile& file);
  void attribute_class(SemaFile& file, ClassDecl& cls);
  void attribute_method(SemaFile& file, ClassDecl& cls, MethodDecl& m);
  void attribute_property_read(SemaFile& file, ClassDecl& cls,
                               PropertyReadDecl& p);
  void attribute_property_write(SemaFile& file, ClassDecl& cls,
                                PropertyWriteDecl& p);
  // 方法/属性体检查共用核心：参数入作用域、单行体、体检查、缺返回检查。
  void attribute_callable_body(SemaFile& file, const Symbol* sym,
                               const std::vector<Param>& params,
                               TypeRef* return_type, AstStmt* body,
                               bool is_single_line,
                               const std::string& name, SourceRange range,
                               Ctx& ctx);
  void attribute_event_block(SemaFile& file, ClassDecl& cls,
                             EventBlockDecl& eb);
  // 事件块检查核心（类成员与方法体内事件块共用；ctx 由调用方建好，
  // class_qualified_name 为所属类的限定名）。
  void attribute_event_block_ctx(Ctx& ctx,
                                 const std::string& class_qualified_name,
                                 EventBlockDecl& eb);
  void attribute_field_init(SemaFile& file, ClassDecl& cls, AstStmt& field);

  void check_stmt(AstStmt& s, Ctx& ctx);
  void check_block(BlockStmt& block, Ctx& ctx);
  // Local variable / constant declaration statement (shared by VarDecl
  // and ConstDecl; is_const selects the symbol kind).
  void check_var_decl(AstStmt& s, Ctx& ctx, bool is_const);
  const Type* check_expr(AstExpr* e, Ctx& ctx);
  const Type* check_call(CallExpr& e, Ctx& ctx);
  const Type* check_field_access(FieldAccessExpr& e, Ctx& ctx);
  const Type* check_binary(BinaryExpr& e, Ctx& ctx);
  const Type* check_assign(BinaryExpr& e, Ctx& ctx);
  // Deep-copy an expression subtree into the arena (default-arg cloning).
  AstExpr* clone_expr(const AstExpr* e);
  // Find the MethodDecl behind a method Symbol (for default exprs).
  const MethodDecl* find_method_decl(const Symbol* sym);

  // -- helpers ------------------------------------------------------------------
  void check_base_cycles(const Symbol* cls, const std::string& file_path);
  void collect_subscriptions(SemaFile& file, ClassDecl& cls);
  bool class_auto_subscribes(const Symbol* cls) const;
  // @组件配置 key validation (design §3.8 #3): every key must be a field
  // or a 置<key> setter on the component class ($keys: on the parent
  // layout class, when a 父布局 entry names one).
  void validate_component_config(SemaFile& file, ClassDecl& cls);

  std::vector<SemaFile> files_;
  Arena& arena_;
  const BindingTable& bindings_;
  Diagnostics& diags_;
  TypeInterner interner_;
  SymbolTable table_;
  TypeChecker checker_;
  ManifestDecl manifest_decl_;
  ManifestCollector manifest_;
  CodeBResolver code_resolver_;

  std::vector<EventInfo> events_;
  std::vector<EventBlockInfo> event_blocks_;
  std::vector<SubscriptionInfo> subscriptions_;
  std::map<const Symbol*, const MethodDecl*> method_decls_;
  std::string main_package_;
  std::set<const MethodDecl*> compiled_out_;
  std::set<const PropertyReadDecl*> compiled_out_reads_;
  std::set<const PropertyWriteDecl*> compiled_out_writes_;
  std::set<const AstStmt*> compiled_out_fields_;
  std::map<std::string, bool> defines_{{"调试版", true}, {"正式版", false}};
  std::string compile_time_ = "2026-12-01T00:00:00+08:00";
  bool debug_build_ = true;
  // 权限请求码分配器（W5，S2-N22）：按调用点确定性分配，检查顺序即源码
  // 顺序，一次 Sema::run() 内单调递增；超 65535 后绕回 1。
  int next_permission_request_code_ = 1;
};

}  // namespace tiedirect
