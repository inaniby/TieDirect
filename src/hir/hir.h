// hir.h -- HIR nodes: still tree-shaped, still typed, but with no
// syntactic-sugar nodes left (design §1.2.5 / §1.5).
//
// Desugared away before HIR: property access (getter/setter calls),
// event blocks (handler functions + registration + dispatch table),
// `循环` four forms (count / iterate / condition), `创建`
// (allocation + field-init sequence), @组件配置 (layout construction),
// string/array literals (construction calls). What HIR still keeps:
// if / match (match becomes a condition chain only at IR level),
// loops in their three desugared kinds, and @code B calls as CodeCall.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "parser/ast.h"
#include "sema/symbol_table.h"
#include "sema/types.h"

namespace tiedirect {

struct HirExpr {
  enum class Kind {
    IntLit, FloatLit, BoolLit, NullLit,
    StringLit,   // interned in HirModule::string_table (id in string_id)
    ArrayCtor,   // new array + element stores, lowered by IrBuilder
    Local,       // local variable / parameter, by name
    FieldRead,   // object.field (plain field only; properties are Calls)
    Call,        // method call (incl. property getter/setter calls)
    Create,      // lowered by Desugar into Seq{alloc + field inits}
    Seq,         // statement sequence yielding a value (create lowering)
    Cast,        // explicit conversion (IR: conv / check_cast)
    Belongs,     // type test, yields bool (IR: check_cast + cmp)
    Binary, Unary,
    IndexRead,   // array element read (IR: load_elem); [] overloads are Calls
    Tuple,       // tuple value (only as a call/assign argument)
    CodeRefValue, // a resolved #... reference point as a value
    Await,       // 第 4 阶段 C4：`等待 <任务>`（操作数在 object，类型为
                 // 被等任务的元素类型 T）。HIR 侧只承载，降法在 IR 段：
                 // HirBuilder 的 await 提升（A-normal form）先把它归一
                 // 为语句级 `__await#<k> = 等待 <任务>`，IR 段在该位置
                 // 切分段并挂起。其它位置的 Await 到 IR 即 TD-I-104。
    SyntheticNew // `new` 匿名类 / lambda 降成的合成内部类构造调用（W3）：
    // name = 合成类限定名（点分隔，如 "示例.主窗口$1"）；args = 捕获值
    // （按合成字段顺序；匿名类时构造实参在前、捕获值在后，见
    // Desugar::lower_java_anon）
  };
  Kind kind = Kind::NullLit;
  SourceRange range;
  const Type* type = nullptr;

  int64_t int_value = 0;
  double float_value = 0.0;
  bool bool_value = false;
  std::string string_value;
  int string_id = -1;

  std::string name;  // Local name / field name / operator / method name
  std::unique_ptr<HirExpr> object;  // receiver / lhs / operand
  std::unique_ptr<HirExpr> rhs;     // binary rhs / index
  std::vector<std::unique_ptr<HirExpr>> elements;  // tuple / array elements
  std::vector<std::unique_ptr<HirExpr>> args;      // call arguments
  // ArrayCtor payload: `new T[n]` 的长度表达式（null = 字面量形态，
  // 长度即 elements 数量；第 3 段 W4）。
  std::unique_ptr<HirExpr> length;

  // Call payload.
  const Symbol* callee = nullptr;
  FunctionSignature signature;  // full signature, carried (design §3.1 #3)
  bool is_virtual = false;      // call_virt (instance method)
  bool is_static_call = false;
  bool is_super_call = false;   // super.<方法>(...)（W3 生命周期体内）：
  // 接收者为本对象，IR 降为 CallSuper（invoke-super），非虚调用
  bool is_builtin = false;      // CallBuiltin, e.g. td_print
  std::string builtin_name;
  // 权限/广播内置调用的隐藏参数（W5/W6）：sema 在 CallExpr 上填好后
  // 经此透传到 IR（事件号、请求码；其余内置调用为 0）。
  int builtin_event_no = 0;
  int builtin_request_code = 0;
  bool is_binding = false;      // CallBinding (platform call via JNI)
  std::string binding_id;

  // Create / Cast / Belongs payload.
  const Type* target_type = nullptr;
  // Seq payload: statements executed for effect, then `value`.
  std::vector<std::unique_ptr<struct HirStmt>> seq_stmts;
  std::unique_ptr<HirExpr> value;

  // CodeRefValue payload: which # reference this stands for.
  const CodeRef* code_ref = nullptr;
};

struct HirStmt {
  enum class Kind {
    Block, VarDecl, Assign, ExprStmt, Return, If, Match, Loop, Break,
    Continue, Subscribe, RegisterEvent, TriggerEvent, CodeCall,
    StoreField,  // object.field = value (used by create lowering)
    StoreElem,   // object[index] = value (array element store)
    CallStmt,    // a call executed for effect (init sequences)
    Try,         // try-catch-finally (stage-3 W2, @code Java subset)
    Throw,       // throw <exception expr> (stage-3 W2; uses `expr`)
    CodeMethodCall,  // @code 块降成的合成方法调用（第 3 段 W4）：原生侧
    // 一次 JNI 调用到持有类的 $code$<N> 静态方法（语句位，返回值丢弃）。
    FailTask,       // 第 4 阶段 C4：`失败(错误码, 信息)`（C2 的 FailStmt
                    // 的 HIR 形态；expr = 错误码，fail_message = 信息）。
                    // 只许在异步方法内（sema TD-F-520 已核对）；IR 段
                    // 降为 td_task_fail + 返回（终结形态同 返回）。
  };
  Kind kind = Kind::Block;
  SourceRange range;

  std::vector<std::unique_ptr<HirStmt>> stmts;  // Block

  // VarDecl.
  std::string name;
  const Type* declared_type = nullptr;
  std::unique_ptr<HirExpr> init;
  bool auto_created = false;

  // Assign / ExprStmt / Return / CallStmt.
  std::unique_ptr<HirExpr> expr;   // value (Assign rhs / ExprStmt / Return)
  std::unique_ptr<HirExpr> target;  // Assign lhs / StoreField object
  // StoreElem: index expression (target = array object).
  std::unique_ptr<HirExpr> index;

  // If.
  std::unique_ptr<HirExpr> cond;
  std::unique_ptr<HirStmt> then_block;
  struct ElseIf {
    std::unique_ptr<HirExpr> cond;
    std::unique_ptr<HirStmt> block;
  };
  std::vector<ElseIf> else_ifs;
  std::unique_ptr<HirStmt> else_block;

  // Match (kept in HIR; IR lowers it to a cmp/cond_br chain, §3.8 #7).
  std::unique_ptr<HirExpr> scrutinee;
  struct Arm {
    std::vector<std::unique_ptr<HirExpr>> patterns;
    std::unique_ptr<HirStmt> block;
  };
  std::vector<Arm> arms;

  // Loop: three desugared kinds (design §3.8 #4).
  enum class LoopKind { Count, Iter, Cond };
  LoopKind loop_kind = LoopKind::Cond;
  std::string loop_var;                    // Count: counter name
  std::unique_ptr<HirExpr> loop_start;     // Count: start (default 0)
  std::unique_ptr<HirExpr> loop_end;       // Count: end (exclusive)
  std::unique_ptr<HirExpr> loop_step;      // Count: step (default 1)
  std::unique_ptr<HirExpr> loop_source;    // Iter: collection / iterator
  std::string loop_item;                   // Iter: item name
  std::string loop_key, loop_value;        // Iter over a map: key/value
  const Type* loop_key_type = nullptr;     // map key type (generic arg 0)
  const Type* loop_value_type = nullptr;   // map value type (generic arg 1)
  bool loop_is_key_value = false;
  std::unique_ptr<HirExpr> loop_cond;      // Cond: condition
  // Classic-for updates as a statement (stage-3 W4): lowered once,
  // run in the IR step block. Continue jumps there (correct across
  // Try: finallys run inline first, then updates, then the condition
  // -- Java order). Replaces the W2 text rewrite (which skipped Try
  // blocks and ran updates before finallys). Null for other loops.
  std::unique_ptr<HirStmt> loop_step_stmt;
  std::unique_ptr<HirStmt> loop_body;

  // RegisterEvent: target object expr + event number + handler name.
  std::unique_ptr<HirExpr> event_target;
  int event_number = 0;
  std::string handler_name;

  // TriggerEvent (#事件名(...) dispatch).
  std::string event_name;
  std::vector<std::unique_ptr<HirExpr>> event_args;

  // CodeCall (@code B statement, desugared to one platform call).
  struct CodeCallData {
    CodeForm form = CodeForm::CallExpr;
    std::string method_name;   // Java method name parsed from the fragment
    std::string receiver_text; // raw receiver text ("#this", "#x", ...)
    const Symbol* receiver_symbol = nullptr;  // resolved #this / #name
    std::string binding_id;    // platform call target ("" = Tiecode side)
    std::vector<std::unique_ptr<HirExpr>> args;
    std::string assign_target;  // Assign form: lhs text ("" when none)
    const Type* result_type = nullptr;
  };
  std::unique_ptr<CodeCallData> code_call;

  // Try: try-catch-finally (stage-3 W2). Each catch keeps its type
  // descriptors (one per multi-catch type, JVM form e.g.
  // "Ljava/io/IOException;") in source order, the catch variable name,
  // and the catch block. A finally is a catch-all handler at the DEX
  // layer; the HIR keeps it as its own block.
  struct TryCatch {
    std::vector<std::string> type_descs;
    std::string var_name;
    std::unique_ptr<HirStmt> block;
  };
  std::unique_ptr<HirStmt> try_block;
  std::vector<TryCatch> catches;
  std::unique_ptr<HirStmt> finally_block;

  // FailTask：`失败` 的信息表达式（expr = 错误码）。
  std::unique_ptr<HirExpr> fail_message;

  // CodeMethodCall (@code 合成方法调用，第 3 段 W4)：持有类限定名
  // （点分隔，如 "示例.主窗口$Code"）、合成方法名（"$code$<N>"）、
  // 完整签名（参数 = #引用点/包围局部，按首次出现顺序；返回类型 =
  // @code 块返回类型）与调用点实参（与签名参数一一对应）。IR 降为
  // CallCode（原生侧 JNI 调用）；DEX 侧不消费（方法体另行发射）。
  struct CodeMethodCallData {
    std::string holder_name;
    std::string method_name;
    FunctionSignature signature;
    std::vector<std::unique_ptr<HirExpr>> args;
  };
  std::unique_ptr<CodeMethodCallData> code_method_call;
};

struct HirField {
  std::string name;
  const Type* type = nullptr;
  bool is_static = false;
  std::unique_ptr<HirExpr> init;  // explicit initialiser, if any
  SourceRange range;
};

struct HirEvent {
  std::string name;
  int number = 0;  // class-local, from 1
  FunctionSignature signature;
};

struct HirFunction {
  std::string qualified_name;  // e.g. "示例.应用.主窗口.创建完毕"
  std::string class_name;      // "" for top-level functions (none in S1)
  FunctionSignature signature;
  // Parameter names, in slot order. HIR calling convention: for instance
  // methods (signature.has_this) param_names[0] is `本对象`; the
  // signature's params list excludes the implicit this.
  std::vector<std::string> param_names;
  std::vector<std::unique_ptr<HirStmt>> body;
  bool is_event_handler = false;
  bool is_init = false;  // class init function <Class>.__td_init
  bool is_static = false;
  // 生命周期覆写方法（第 3 段 W3）：体降自 JavaLifecycleMethod，DEX
  // 侧直接发射到 TieDirectActivity，不进合成方法。
  bool is_lifecycle_override = false;
  // JS 接口方法（第 3 段 W5）：方法带 @JavascriptInterface 标注；
  // DEX 侧为其所在类生成载体形态（方法上发 RuntimeVisibleAnnotations），
  // 方法体本身仍为原生结绳方法（不进 is_dex）。
  bool is_js_interface = false;
  // 第 4 阶段 C4：is_async = 方法带 @异步方法 标注（sema 写回）；
  // has_await = 体内含 `等待`（sema 写回，见 MethodDecl.has_await）。
  // IR 段以 is_async 为状态机降法的触发器（无等待的异步方法亦降
  // 为单段状态机——调用点热启动仍须创建任务，返回须完成任务）。
  bool is_async = false;
  bool has_await = false;
  SourceRange range;
};

// 合成内部类（第 3 段 W3）：匿名类/lambda 降法产物。name 为合成类
// 限定名（点分隔，如 "示例.主窗口$1"）；super_name 为基类型限定名
// （接口基时为 "java.lang.Object"）；interfaces 为基接口限定名
// （接口基时一个，类基时空）；captured_fields 为捕获字段（final
// 语义，顺序 = 构造参数顺序）；methods 为合成类的方法（匿名方法或
// lambda 体方法 + 构造器占位，W4 填 <init> 体）。
struct HirSyntheticClass {
  std::string name;
  std::string super_name;
  std::vector<std::string> interfaces;
  struct CapturedField {
    std::string name;  // 合成字段名（"__cap_<名>" / "__capref_<N>"）
    const Type* type = nullptr;
  };
  std::vector<CapturedField> captured_fields;
  // SyntheticNew 实参中打头的父类构造实参数量（其余为捕获值，顺序与
  // captured_fields 一致）；lambda 为 0。DEX 侧据此拆分（W3：父类
  // 构造只接受无参形态，带参由 W4 接手）。
  uint32_t super_ctor_arg_count = 0;
  // 父类构造实参的类型（与 super_ctor_arg_count 一一对应；第 3 段
  // W4：<init> 描述符据此构建）。无参时为空。
  std::vector<const Type*> super_ctor_arg_types;
  std::vector<std::unique_ptr<HirFunction>> methods;
  SourceRange range;
};

// @code 合成方法持有类（第 3 段 W4）：每个含 @code 的结绳类对应一个
// 持有类 `<包>/<类>$Code`（DEX 类，载体类形态）；持有类内合成方法按
// @code 块编号命名 `$code$<N>`（N 为该类内 @code 块的确定性序号，按
// 源码位置排序）。持有类不含应用逻辑，只含合成方法（static）。
struct HirCodeHolder {
  std::string name;  // 持有类限定名（点分隔，如 "示例.主窗口$Code"）
  std::vector<std::unique_ptr<HirFunction>> methods;  // $code$<N>，static
  SourceRange range;
};

struct HirClass {
  std::string qualified_name;
  std::string base_name;  // "" = root 对象
  std::vector<HirField> fields;
  std::vector<HirEvent> events;  // definition events, numbered from 1
  std::vector<std::unique_ptr<HirFunction>> methods;
  std::unique_ptr<HirFunction> init_function;  // null when empty
  bool is_binding = false;
  std::string binding_binary_name;
  SourceRange range;
};

struct HirModule {
  std::string module_name;
  std::vector<std::unique_ptr<HirClass>> classes;
  // 合成内部类（第 3 段 W3）：按 HIR 降低顺序（即源码顺序）排列。
  std::vector<std::unique_ptr<HirSyntheticClass>> synthetic_classes;
  // @code 合成方法持有类（第 3 段 W4）：按 HIR 降低顺序（即源码顺序）
  // 排列；每类至多一个持有类，方法按 @code 块源码位置排序。
  std::vector<std::unique_ptr<HirCodeHolder>> code_holders;
  std::vector<std::string> string_table;  // deduped, first-use order
  std::vector<std::string> files;         // file_id -> relative path
  // Intern a string literal; returns its table id.
  int intern_string(const std::string& s) {
    for (size_t i = 0; i < string_table.size(); ++i)
      if (string_table[i] == s) return static_cast<int>(i);
    string_table.push_back(s);
    return static_cast<int>(string_table.size()) - 1;
  }
};

}  // namespace tiedirect
