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
#include <memory>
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

// @code Java 匿名类/lambda 捕获跟踪器（第 3 段 W3；定义见 sema.cpp）。
// 方法体/生命周期体检查时由调用方创建，挂在 Ctx::java_captures 上。
struct JavaCaptureTracker;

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
  // D-INT-95：编译期定义查询（测试用）：set_debug_build 翻转后
  // 调试版/正式版的值；未定义的名字返回 false。
  bool define_value(const std::string& name) const {
    auto it = defines_.find(name);
    return it != defines_.end() && it->second;
  }
  void add_define(const std::string& name, bool value) {
    defines_[name] = value;
  }
  // Fixed compile timestamp used for #sys<time> (one value per build).
  void set_compile_time(const std::string& t) { compile_time_ = t; }
  const std::string& compile_time() const { return compile_time_; }

  // ---- @code Java 子集（第 3 段 W2/W3）----
  // Java 类型名（"a/b/C"、"a.b.C"、简单名 "C"、.d.t 中文名）解析为
  // 绑定记录；不可解析时返回 nullptr（`ambiguous` 置真表示简单名
  // 多义，java/lang/* 优先后仍多义）。调用方按语境报 TD-F-301/
  // TD-F-514。
  const ClassRecord* resolve_java_type_name(const std::string& name,
                                            bool* ambiguous);
  // 该 Java 类型名的静态类型（绑定类 → Class 类型；Tiecode 类名 →
  // 其类类型；不可解析 → nullptr，不报错）。
  const Type* java_type_from_name(const std::string& name);

 private:
  // -- Enter pass ------------------------------------------------------------
  void enter();
  void enter_file(SemaFile& file);
  void enter_class(SemaFile& file, ClassDecl& cls);
  // 联合（第 4 阶段 Q_rsqrt）：登记、成员进入、布局（槽位类型）三遍。
  void enter_union(SemaFile& file, UnionDecl& decl);
  void enter_union_layout();
  const Type* compute_union_slot(const Symbol* u,
                                 std::set<std::string>& visiting,
                                 const std::string& file_path);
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
  // @code 合成方法返回类型收集（第 3 段 W4，TD-F-515）：当前 @code 块
  // 内各 return 的表达式类型（null 字面量不记，不约束类型；`return;`
  // 记 void）。由 check_block / JavaReturnStmt 分支在栈上创建，挂在
  // Ctx::java_synth_returns 上；块结束时 finish 时核对一致性。
  struct JavaSynthReturns {
    // 非 null 的 return 表达式类型 + 该 return 的位置（诊断用）。
    std::vector<std::pair<const Type*, SourceRange>> returns;
    bool saw_null_return = false;  // 出现过 `return null;`
    bool saw_bare_return = false;  // 出现过 `return;`
  };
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
    // 第 4 阶段 C9：重载决议的期望类型（决策 S4-C5 (a)；规则见
    // DEVIATIONS.md D-68）。由值位置（变量声明初值 / 返回表达式 /
    // 如果-循环条件 / 等待操作数）在检查子表达式前置位、检查后恢复；
    // check_call 在入口处取走（供决议）并清掉，使实参/接收者不继承
    // 外层期望类型。expected_task 为真表期望某种 任务<T>（等待操作数）。
    const Type* expected_type = nullptr;
    bool expected_task = false;
    int loop_depth = 0;
    Scope* scope = nullptr;  // innermost lexical scope (owned by caller)
    std::string file_path;
    // @code Java 检查上下文（第 3 段 W2）：当前 catch 块的异常类型
    // （二进制名；空 = 不在 catch 块内）与 catch 变量名；多类型
    // catch 时 java_catch_multi 为真（#错误<码> 无法静态确定）。
    std::string java_catch_exception;
    std::string java_catch_var;
    bool java_catch_multi = false;
    // @code Java 匿名类/lambda 检查上下文（第 3 段 W3）。
    JavaCaptureTracker* java_captures = nullptr;  // 调用方创建；空 = 不跟踪
    int java_anon_depth = 0;  // 当前匿名类/lambda 嵌套层数（最深 2 层）
    bool in_lifecycle_body = false;  // super 调用只许在生命周期体内
    // @code 合成方法返回类型收集（第 3 段 W4，TD-F-515）：当前 @code
    // 块的收集器；空 = 不在 @code 块内（或在生命周期/匿名类体内，
    // 另行收集，不污染外层）。
    JavaSynthReturns* java_synth_returns = nullptr;
    // 生命周期体绑参数的作用域（第 3 段 W4：生命周期体引用包围方法
    // 局部变量/参数时报 TD-F-511 的判定边界；空 = 不在生命周期体内）。
    const Scope* java_lifecycle_scope = nullptr;
  };

  // @code 块 return 收集器的作用域守卫（栈上）：构造时入栈（若未在
  // 收集且不在生命周期/匿名类体内），析构时出栈并核对 TD-F-515。
  // check_block 与 check_stmt 的 Java 分支共用。
  struct SynthReturnsGuard {
    Sema* sema;
    Ctx* ctx;
    std::unique_ptr<JavaSynthReturns> owned;
    JavaSynthReturns* saved = nullptr;
    SynthReturnsGuard(Sema& s, Ctx& c);
    ~SynthReturnsGuard();
    SynthReturnsGuard(const SynthReturnsGuard&) = delete;
    SynthReturnsGuard& operator=(const SynthReturnsGuard&) = delete;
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
  // ---- 资源引用（第 3 段 W8，设计 §6.2）：R.<类型>.<名> 决议 ----
  // R.<类型>.<名> 拦截：白名单/存在性/不打包 校验，决议后写回
  // FieldAccessExpr 资源注解并返回 int32（数组形态返回 int32 数组）
  // 类型；非资源形态返回 false（调用方继续走普通字段路径）。返回
  // true 且 *out_type 为 nullptr 表示已报错。*out_type 非空时即为
  // 决议类型。不完整引用（裸 R、R.<类型>）与非常量数组下标、赋值
  // 目标均在此报 TD-F-517。
  // D-INT-94：点号拼写的 Java 类名链作静态调用接收者。
  // `android.view.WindowInsets.Type.statusBars()` 的接收者链须解析
  // 为嵌套类 android/view/WindowInsets$Type。返回该类类型，未解析
  // 到返回 nullptr（调用方走既有字段访问路径）。不报诊断。
  const Type* try_resolve_java_class_chain(const FieldAccessExpr& e,
                                           Ctx& ctx);
  bool try_check_resource_ref(FieldAccessExpr& e, Ctx& ctx,
                              const Type** out_type);
  // 资源数组下标校验：须为 IntLiteral 常量且在范围内；越界与非常量
  // 下标报 TD-F-517。成功返回下标值。
  bool check_resource_index(IndexExpr& e, const FieldAccessExpr& base,
                            Ctx& ctx, uint32_t* out_index);
  // `R` 作普通标识符定义（类/方法/参数/变量等）报 TD-F-517。
  // 返回 true 表示名字为 R（已报错，调用方须跳过该定义，与关键
  // 字路径一致）；false 表示不是 R。
  bool check_resource_namespace_name(const std::string& name,
                                     const SourceRange& range,
                                     const std::string& file_path);
  // 资源引用语法形状（不触符号表）：R.<类型>.<名> / R.<类型>。
  static bool is_resource_ref_shape(const FieldAccessExpr& e,
                                    std::string* type, std::string* name);
  static bool is_bare_r_ref(const FieldAccessExpr& e, std::string* field);
  const Type* check_binary(BinaryExpr& e, Ctx& ctx);
  const Type* check_assign(BinaryExpr& e, Ctx& ctx);
  // ---- @code Java 子集检查（第 3 段 W2：try/throw；W3：匿名类/lambda/
  // 生命周期覆写）----
  // Java 表达式检查（返回静态类型；不可确定时返回 nullptr，不报错——
  // Java 调用/运算符的完整类型检查是 W4 合成方法降法的事，W2 只做
  // 结构、#引用点与局部变量检查）。
  const Type* check_java_expr(AstExpr* e, Ctx& ctx);
  void check_java_try(JavaTryStmt& t, Ctx& ctx);
  void check_java_throw(JavaThrowStmt& t, Ctx& ctx);
  void check_java_var_decl(JavaVarDecl& d, Ctx& ctx);
  // 生命周期覆写检查（TD-F-511）：归属（主 Activity 类）、签名（参数/
  // 返回/可见性，不得缩小）、重复覆写；通过后检查方法体。
  void check_java_lifecycle(JavaLifecycleMethod& m, Ctx& ctx);
  // @code 合成方法返回类型核对（第 3 段 W4，TD-F-515）：收集器内多
  // return 分支类型不一致时报 TD-F-515（位置取第二个不同类型的
  // return）。null / `return;` 已在收集时归一，不参与比较。
  void finish_java_synth_returns(JavaSynthReturns& col,
                                 const std::string& file_path);
  // `super.<方法>(...)`（TD-F-511）：只许在生命周期体内、只许调 13
  // 个生命周期方法；返回 void 类型。
  const Type* check_java_super_call(CallExpr& call,
                                    const std::string& method_name, Ctx& ctx);
  // 匿名类边界检查（TD-F-510）：方法数、嵌套层数、基类型、覆写签名、
  // 捕获（写回/effectively-final）；通过后写回 anon_* 字段。
  // `base` 为已解析的基类型绑定记录（空 = 基类型未在绑定表登记，如
  // 结绳类；此时匿名类越界）。
  void check_java_anon(JavaNewExpr& nw, Ctx& ctx, const ClassRecord* base);
  // lambda 边界检查（TD-F-510）：目标接口推断（target 为调用方给出的
  // 目标接口类型；空 = 无目标，即报 TD-F-510）、参数与接口方法匹配、
  // 捕获；通过后写回 lambda_* 字段并返回接口类型。
  const Type* check_java_lambda(JavaLambdaExpr& lam, Ctx& ctx,
                                const Type* target_type);
  // 捕获跟踪记录（tracker 为空时均为空操作；定义见 sema.cpp）。
  // 记录时同时在引用节点上标注捕获（is_java_capture + 字段名/类型，
  // 取最内层匿名体的合成字段，HIR 改写用）。
  void java_capture_record_ident(AstExpr* node, const std::string& name,
                                 const Type* type, SourceRange range,
                                 Ctx& ctx);
  void java_capture_record_ref(AstExpr* node, const CodeRef& ref,
                               const Type* type, Ctx& ctx);
  void java_capture_record_assign(const std::string& name, SourceRange range,
                                  Ctx& ctx);
  // 匿名类/lambda 体检查结束：写回捕获 + 体内写回检查（TD-F-510）。
  void java_capture_pop_anon(AstNode* node, Ctx& ctx);
  // 方法体/生命周期体检查结束：写回全部捕获 + effectively-final 检查。
  void java_capture_finish(Ctx& ctx);
  // 为 Java 表达式构造 # 引用点的求解上下文（含当前 catch 信息）。
  CodeBContext code_ctx_for(Ctx& ctx);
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
  // 联合布局遍（第 4 阶段 Q_rsqrt）：已判定布局失败的联合限定名
  // （避免嵌套失败时重复报错）。
  std::set<std::string> union_layout_failed_;
  std::map<std::string, bool> defines_{{"调试版", true}, {"正式版", false}};
  std::string compile_time_ = "2026-12-01T00:00:00+08:00";
  bool debug_build_ = true;
  // 权限请求码分配器（W5，S2-N22）：按调用点确定性分配，检查顺序即源码
  // 顺序，一次 Sema::run() 内单调递增；超 65535 后绕回 1。
  int next_permission_request_code_ = 1;
  // 活动返回请求码分配器（第 3 段 W6，§7.2）：同款规则，专供
  // 启动活动并等待返回 的 -1（自动分配）分支；显式码不走此计数器。
  int next_activity_request_code_ = 1;
  // 生命周期覆写登记（第 3 段 W3，TD-F-511 重复覆写检查）：每类已见的
  // 生命周期方法名（类内各 @code 块累计，检查顺序即源码顺序）。
  std::map<const Symbol*, std::set<std::string>> lifecycle_seen_;
};

}  // namespace tiedirect
