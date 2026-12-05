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
  // @code Java catch 上下文（第 3 段 W2）：当前 catch 块的变量名与
  // 异常类型（#错误<信息> 降为对该变量的 getMessage 调用时用；空 =
  // 不在 catch 块内）。
  std::string java_catch_var;
  const Type* java_catch_type = nullptr;
  // @code Java 匿名类/lambda 体内（第 3 段 W3）：捕获改写表——体内引用
  // 捕获变量/引用点时改写为对本对象（合成实例）合成字段的读。空 =
  // 不在匿名体内。HirBuilder::lower_expr 的 IdentifierExpr 分支与
  // Desugar::desugar_java_expr 的 JavaRefExpr 分支消费此表。
  // java_synthetic_class 为体内本对象（合成实例）的类限定名（空 =
  // 不在匿名体内；FieldRead 接收者类型取此值，IR 按它找字段）。
  struct JavaCapturedField {
    std::string field_name;
    const Type* type = nullptr;
  };
  std::map<std::string, JavaCapturedField> java_captured_names;
  std::map<const CodeRef*, JavaCapturedField> java_captured_refs;
  std::string java_synthetic_class;
  // @code 合成方法体内（第 3 段 W4）：在合成方法体 / 生命周期体 /
  // 匿名类体内降低 Java 语句时为真，Java 语句照常内联降低，不再抽
  // 取为新的合成方法（抽取只在结绳方法体内发生一次）。
  bool in_java_code = false;
  // @code 合成方法参数映射（第 3 段 W4）：@code 块内引用点（按
  // CodeRef 指针）-> 合成方法参数名（包围局部用源名，#cls 用
  // "$cls$<N>"）。只在合成方法体内有效（in_java_code 为真时）；
  // lower_code_ref 查此表，把引用点改写为对参数的读（同时覆盖匿名
  // 类捕获在创建点求值的路径）。
  std::map<const CodeRef*, std::string> code_param_for_ref;
  // @code 合成方法参数类型（第 3 段 W6）：参数名 -> 改型后类型
  // （与合成方法签名一致；JS 桥参数改型为 Object）。只在合成方法
  // 体内有效；HirBuilder::lower_expr 的 IdentifierExpr 分支消费此
  // 表，使体内标识符的类型与参数类型一致。
  std::map<std::string, const Type*> code_param_types;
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

  // Java TypeRef（含数组 `T[]`）-> Tiecode 类型（绑定表感知；第 3 段
  // W11：HirBuilder 的 Belongs 分支以此回退解析绑定类目标）。
  const Type* java_type_from_ref(const TypeRef* ref);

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

  // 生命周期覆写方法（第 3 段 W3）：JavaLifecycleMethod -> 带
  // is_lifecycle_override 标志的同名 HirFunction（签名取共用生命周
  // 期表，参数名为声明名；体经 lower_stmt 降低）。Sema 已核对签名
  // （TD-F-511）；此处签名不一致时报 TD-I-102。返回 nullptr 表示失败。
  std::unique_ptr<HirFunction> desugar_lifecycle_override(
      const JavaLifecycleMethod& lm, const LowerCtx& ctx,
      const LowerStmtFn& lower_stmt);
  // @code Java 语句 -> HIR（第 3 段 W2）：try/throw/局部变量/表达式
  // 语句/返回/if/for/while/do-while/break/continue。`lower_expr` /
  // `lower_stmt` 为 HirBuilder 回调（HirBuilder 拥有遍历）。返回
  // nullptr + TD-I-102 表示形态超出 W2 边界（W4 合成方法降法接手）。
  std::unique_ptr<HirStmt> desugar_java_stmt(
      const AstStmt* s, const LowerCtx& ctx,
      const LowerExprFn& lower_expr, const LowerStmtFn& lower_stmt);
  // @code Java 表达式 -> HIR（第 3 段 W2）：JavaRefExpr / JavaTernary /
  // JavaNewExpr（对象创建；数组创建除字面量初始化外为 W4）/
  // JavaLambdaExpr（W3）与共享节点（调用/字段/转换/二元/一元/下标）。
  // Java 方法调用降为 is_binding 的 HirExpr::Call（接收者与实参照常
  // 降低；IR 的 CallBinding 分支目前只传实参，接收者操作数是 W4 项）。
  std::unique_ptr<HirExpr> desugar_java_expr(
      const AstExpr* e, const LowerCtx& ctx,
      const LowerExprFn& lower_expr, const LowerStmtFn& lower_stmt);

  // @code 引用点在给定上下文求值（第 3 段 W4：合成方法调用点实参）。
  // 直接走 lower_code_ref（不查 is_java_capture——调用点在包围上下
  // 文，不在匿名体内）；返回的 HirExpr::code_ref 指向传入的 CodeRef
  // （AST arena 持有，IR 段可读）。
  std::unique_ptr<HirExpr> desugar_code_ref(const CodeRef& ref,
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
  // Java 类型名（基本类型 / 绑定类 / Tiecode 类）-> Tiecode 类型；
  // 不可解析时返回 nullptr（调用方报 TD-I-102）。
  const Type* java_type_from_name(const std::string& name);
  // Java 类型名 -> 绑定记录的二进制名；nullptr = 未在绑定表登记。
  const ClassRecord* resolve_java_class(const std::string& name);
  // 第 3 段 W4：沿父类链找绑定方法（@code B 形态 #this 调用）。从一
  // 个结绳类符号出发，先走结绳 base_class 链，到达绑定类后走绑定
  // 超类链（ClassRecord.super_name）；首个含该名方法的类返回其
  // binding_id，否则为空。结绳类本身不在绑定表里（如 代码演示 继承
  // android.app.Activity，setTitle 在 Activity 上）。
  std::string find_binding_method_on_chain(const Symbol* cls_sym,
                                           const std::string& method);
  // JVM 描述符（字段类型 / 方法返回类型）-> Tiecode 类型。
  const Type* descriptor_type(const std::string& desc);
  // 方法描述符 -> FunctionSignature（参数 + 返回类型）。
  FunctionSignature signature_from_descriptor(
      const std::string& name, const std::string& descriptor);
  // Tiecode 类型 -> JVM 描述符（重载决议用；nullptr 类型取
  // "Ljava/lang/Object;" 作通配）。
  std::string type_descriptor(const Type* t);
  // Java 方法重载决议：先按实参类型拼描述符精确匹配，再按名+元数
  // 取唯一候选；均无则返回 nullptr（W4 做完整重载决议）。
  const MethodInfo* resolve_java_method(
      const ClassRecord& cls, const std::string& name,
      const std::vector<AstExpr*>& args);
  // Java 赋值语句（`x = v` / `obj.f = v` / `arr[i] = v` / 复合赋值）
  // -> Assign / StoreElem。
  std::unique_ptr<HirStmt> lower_assign_java(
      const BinaryExpr& bin, const LowerCtx& ctx,
      const LowerExprFn& lower_expr);
  // Java 方法调用（接收者为已绑定 Java 类）-> is_binding 的 Call。
  std::unique_ptr<HirExpr> lower_java_call(
      const CallExpr& call, const LowerCtx& ctx,
      const LowerExprFn& lower_expr);
  // `super.<方法>(...)`（第 3 段 W3，生命周期体内）-> is_super_call
  // 的 Call（接收者为本对象，IR 降为 CallSuper / invoke-super）。
  std::unique_ptr<HirExpr> lower_java_super_call(
      const CallExpr& call, const std::string& method_name,
      const LowerCtx& ctx, const LowerExprFn& lower_expr);
  // 匿名类（第 3 段 W3）：建合成内部类（挂 module_.synthetic_classes）
  // + 返回 SyntheticNew（构造实参在前、捕获值在后）。Sema 已核对
  // （TD-F-510）并写回 anon_* 字段；写回缺失时报 TD-I-102。
  std::unique_ptr<HirExpr> lower_java_anon(
      const JavaNewExpr& nw, const LowerCtx& ctx,
      const LowerExprFn& lower_expr, const LowerStmtFn& lower_stmt);
  // lambda（第 3 段 W3）：与匿名类同一合成类形态（目标接口为基接口，
  // 构造参数只含捕获值）；体为表达式时按接口方法返回类型决定降为
  // 返回语句或表达式语句。
  std::unique_ptr<HirExpr> lower_java_lambda(
      const JavaLambdaExpr& lam, const LowerCtx& ctx,
      const LowerExprFn& lower_expr, const LowerStmtFn& lower_stmt);
  // 捕获值表达式（创建点求值）：标识符捕获 -> 同名 Local；#引用点
  // 捕获 -> lower_code_ref（在创建点求值，拷贝语义）。
  std::unique_ptr<HirExpr> capture_value_expr(const JavaCapture& cap,
                                              const LowerCtx& ctx,
                                              SourceRange range);
  // 合成类名：包围类限定名 + "$" + N（N 按包围类确定性递增，从 1 起；
  // 顺序 = HIR 降低顺序，即源码顺序）。
  std::string next_synthetic_name(const std::string& enclosing);
  // 二进制名（斜杠分隔）-> 点分隔限定名。
  static std::string dotted_name(const std::string& binary_name);

  SymbolTable& table_;
  TypeInterner& interner_;
  const BindingTable& bindings_;
  HirModule& module_;
  Diagnostics& diags_;
  // 合成内部类序号（第 3 段 W3）：包围类限定名 -> 已发序号。
  std::map<std::string, int> synthetic_counters_;
};

}  // namespace tiedirect
