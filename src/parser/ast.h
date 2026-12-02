#pragma once

// 全部 AST 节点（设计 §1.2.3 / §2.3 / §2.7）。
// 每个节点带 SourceRange（首 Token 起始到末 Token 结束）；
// 节点全部由 Arena 分配（见 common/arena.h）。
// 语义分析不改 AST 形状，只写回标注字段（本文件内以“标注字段”
// 标出、解析期为空的字段由 sema 在 Attribute 遍写回，W4）。

#include <cstdint>
#include <string>
#include <vector>

#include "common/source_table.h"

namespace tiedirect {

struct AstNode {
  SourceRange range;
  virtual ~AstNode() = default;
};
struct AstStmt : AstNode {};
struct AstExpr : AstNode {
  // ---- 语义分析写回（sema 阶段填；解析器不填）----
  // resolved_type：推断出的语义类型（const Type*，sema 内部以 void*
  // 存放以避免 parser 依赖 sema；见 src/sema/ast_util.h 的存取函数）。
  const void* resolved_type = nullptr;
  // resolved_symbol：解析到的符号（const Symbol*，同上）；对标识符/
  // 字段访问，resolved_type 为符号类型时 resolved_symbol 同时指向符号。
  const void* resolved_symbol = nullptr;
  // resolved_callee：调用目标方法符号（const Symbol*，仅 CallExpr 用）。
  const void* resolved_callee = nullptr;
  // conversion_step / converter_symbol：该节点需经的隐式转换步数与
  // 转换器方法符号（const Symbol*；0 步即无需转换）。
  int conversion_step = 0;
  const void* converter_symbol = nullptr;
  // is_property_call：调用的是属性读/写（而非普通方法）。
  bool is_property_call = false;
  // is_builtin_call / builtin_name：调用内置函数（文本.输出等）。
  bool is_builtin_call = false;
  std::string builtin_name;
  // builtin_event_no / builtin_request_code：权限/广播内置调用的隐藏
  // 参数（W5/W6，设计 §3.2/S2-N22）。事件号按类内声明顺序（sema 的
  // event_number_in_chain，与事件块的 resolved_event_number 同源）；
  // 请求码由编译器按调用点确定性分配（16 位，1 起，按源码顺序递增，
  // 超 65535 后绕回 1；同一调用点多次申请复用同一码）。
  int builtin_event_no = 0;
  int builtin_request_code = 0;
};

// ---------------- @code 方案 B（设计 §2.5 / §2.5.1）----------------

enum class CodeRefKind : uint8_t {
  This,         // #this
  Name,         // #名称
  Class,        // #cls<类型>
  NativeClass,  // #ncls<类型>
  Member,       // #mem<表达式>
  Expr,         // #expr<表达式>
  Get,          // #get<属性>
  Set,          // #set<属性>
  Sys,          // #sys<line|source|main_pkg|time>
};

// 一个 # 引用点。resolved_symbol / resolved_type 由语义分析
// Attribute 遍写回（设计 §2.5.1 要求三项齐全才算求解；
// Symbol/Type 类型在 sema 段定义，解析期以 void* 占位，W4 换型）。
struct CodeRef {
  CodeRefKind kind = CodeRefKind::Name;
  std::string text;  // 原文（# 之后、尖括号之内）
  SourceRange range;
  const void* resolved_symbol = nullptr;  // 标注字段
  const void* resolved_type = nullptr;    // 标注字段
  // sema 写回：常量求值结果（供 __line__ 等常量代码段）与绑定 id。
  std::string const_value;
  std::string binding_id;
  // sema 写回：引用嵌套深度（@code 内再引用成员的层数）与括号需求。
  int mem_nesting = 0;
  bool needs_parens = false;
};

// @code 文本段 + 引用点（tiec Code* 树形态；设计 §2.5.1）。
struct CodeFragment {
  std::string text;  // 原生文本原文（不含 # 引用点，Token 以空格拼接）
  std::vector<CodeRef> refs;
};

enum class CodeForm : uint8_t {
  CallExpr,    // 单个调用表达式
  Assign,      // 赋值
  ReturnCall,  // return 调用/表达式
};

// ---------------- 类型 ----------------

struct TypeRef : AstNode {
  std::string name;  // 限定名，如 结绳.安卓.窗口；数组包装节点时为空
  std::vector<TypeRef*> generic_args;
  bool nullable = false;  // 类型后缀 ?
  bool is_empty = false;  // 名字为 空（作类型即 void）
  TypeRef* array_element = nullptr;  // 非空：array_of（整数[] / 整数[10]）
  AstExpr* capacity = nullptr;       // [N] 的容量表达式；空为 []
};

struct GenericParam : AstNode {
  std::string name;
  TypeRef* default_type = nullptr;
};

struct Param : AstNode {
  std::string name;
  TypeRef* type = nullptr;
  AstExpr* default_expr = nullptr;
};

// ---------------- 注解 ----------------

struct AnnotationArg {
  std::string name;  // 为空表示位置参数；非空为 名字=值 形态
  AstExpr* value = nullptr;
  SourceRange range;
};

struct Annotation : AstNode {
  std::string name;  // 可含 '.' 的完整名称，如 外部依赖库
  std::vector<AnnotationArg> args;
};

// ---------------- 顶级 ----------------

struct PackageDecl : AstNode {
  std::string name;  // 限定名
};

struct ImportDecl : AstNode {
  std::string target;     // 限定名
  bool is_symbol = false;  // 解析期恒为 false：整包导入与单符号导入
                           // 须查符号表才能区分，由 sema 判定（见偏差登记）
};

struct ClassDecl;
struct AstCompilationUnit : AstNode {
  PackageDecl* package = nullptr;
  std::vector<ImportDecl*> imports;
  std::vector<ClassDecl*> classes;
};

// ---------------- 声明 ----------------

// 变量声明：类成员（is_field）与局部通用（设计 §2.3 #29）。
struct VarDecl : AstStmt {
  std::string name;
  TypeRef* type = nullptr;  // 可空：由初始化表达式推断（sema 写 inferred_type）
  AstExpr* init = nullptr;
  bool is_field = false;
  TypeRef* inferred_type = nullptr;  // 标注字段
  // sema 写回：解析后的语义类型（const Type*）与注解、自动创建标记。
  const void* resolved_type = nullptr;  // 标注字段
  std::vector<Annotation*> annotations;
  bool auto_created = false;  // 标注字段：由属性/事件自动生成的成员
};

struct ConstDecl : AstStmt {
  std::string name;
  TypeRef* type = nullptr;
  AstExpr* init = nullptr;
  bool is_field = false;
  // sema 写回：解析后的语义类型（const Type*）与注解。
  const void* resolved_type = nullptr;  // 标注字段
  std::vector<Annotation*> annotations;
};

struct MethodDecl : AstNode {
  std::string name;  // 普通方法名；运算符重载时 op_text 生效
  bool is_operator = false;
  std::string op_text;  // 如 ==、+、?（运算符重载名）
  bool is_index_read = false;   // [] 读重载
  bool is_index_write = false;  // []= 写重载
  std::vector<Param> params;
  TypeRef* return_type = nullptr;  // 可空：无返回值可省略
  // body：BlockStmt（普通方法体）；单行方法为 ReturnStmt；
  // 占位方法（= ...）为空且 is_placeholder 为真。
  AstStmt* body = nullptr;
  bool is_single_line = false;
  bool is_placeholder = false;
  std::vector<Annotation*> annotations;
  // sema 写回：解析到的符号（const Symbol*）与体含等待标记。
  const void* resolved_symbol = nullptr;  // 标注字段
  bool has_await = false;                 // 标注字段
};

struct PropertyReadDecl : AstNode {
  std::string name;
  TypeRef* return_type = nullptr;
  AstStmt* body = nullptr;  // BlockStmt
  std::vector<Annotation*> annotations;
  // sema 写回：解析到的符号（const Symbol*）与体含等待标记。
  const void* resolved_symbol = nullptr;  // 标注字段
  bool has_await = false;                 // 标注字段
};

struct PropertyWriteDecl : AstNode {
  std::string name;
  Param param;  // 恰一个参数
  AstStmt* body = nullptr;  // BlockStmt
  std::vector<Annotation*> annotations;
  // sema 写回：解析到的符号（const Symbol*）与体含等待标记。
  const void* resolved_symbol = nullptr;  // 标注字段
  bool has_await = false;                 // 标注字段
};

struct DefineEventDecl : AstNode {
  std::string name;
  std::vector<Param> params;
  TypeRef* return_type = nullptr;  // 可省略
  std::vector<Annotation*> annotations;
  // sema 写回：类内事件编号（从 1 起）与解析到的符号（const Symbol*）。
  int number = 0;                       // 标注字段
  const void* resolved_symbol = nullptr;  // 标注字段
};

// 事件处理块：可出现在类成员或方法体语句块中，故为 AstStmt。
struct EventBlockDecl : AstStmt {
  AstExpr* target = nullptr;  // 事件对象（变量 / 字段访问 / 类名）
  std::string event_name;
  std::vector<Param> params;
  TypeRef* return_type = nullptr;
  AstStmt* body = nullptr;  // BlockStmt
  std::vector<Annotation*> annotations;
  // sema 写回：解析到的事件编号、处理函数限定名与符号（const Symbol*）。
  int resolved_event_number = 0;              // 标注字段
  std::string handler_qualified_name;         // 标注字段
  const void* resolved_symbol = nullptr;      // 标注字段
};

struct ClassDecl : AstNode {
  std::string name;
  std::vector<GenericParam> generic_params;
  TypeRef* base = nullptr;  // 单继承（: 父类）；无继承为空
  // 成员：VarDecl / ConstDecl / MethodDecl / PropertyReadDecl /
  // PropertyWriteDecl / DefineEventDecl / EventBlockDecl / CodeStmt。
  std::vector<AstNode*> members;
  std::vector<Annotation*> annotations;
  // sema 写回：限定名、绑定标记与解析到的符号（const Symbol*）。
  std::string qualified_name;                 // 标注字段
  bool is_binding = false;                    // 标注字段：绑定类
  std::string binding_binary_name;            // 标注字段
  bool no_create = false;                     // 标注字段：@不允许创建
  bool is_compiled_out = false;               // 标注字段：编译条件为假
  const void* resolved_symbol = nullptr;      // 标注字段
};

// ---------------- 语句 ----------------

struct BlockStmt : AstStmt {
  std::vector<AstStmt*> stmts;
};

struct IfStmt : AstStmt {
  AstExpr* cond = nullptr;
  BlockStmt* then_block = nullptr;
  struct ElseIf {
    AstExpr* cond = nullptr;
    BlockStmt* block = nullptr;
    SourceRange range;
  };
  std::vector<ElseIf> else_ifs;
  BlockStmt* else_block = nullptr;
};

struct MatchArm {
  std::vector<AstExpr*> patterns;  // 一分支可多个匹配表达式
  BlockStmt* block = nullptr;
  SourceRange range;
};

struct MatchStmt : AstStmt {
  AstExpr* scrutinee = nullptr;
  std::vector<MatchArm> arms;
  BlockStmt* else_block = nullptr;  // 否则 分支，可空
};

enum class LoopKind : uint8_t {
  Count,     // 循环(i, 0, 10)：计次，结束值不含在内
  Iter,      // 循环(列表 -> 项)：遍历
  KeyValue,  // 循环(映射 -> 键, 值)：键值遍历
  Cond,      // 循环(继续运行)：条件循环
};

struct LoopStmt : AstStmt {
  LoopKind kind = LoopKind::Cond;
  std::string var_name;      // 计次：循环变量
  AstExpr* start = nullptr;  // 计次：起始（可空，默认 0）
  AstExpr* end = nullptr;    // 计次：结束（不含在内）
  AstExpr* step = nullptr;   // 计次：步长（可空，默认 1）
  AstExpr* source = nullptr;  // 遍历/键值：被遍历表达式
  std::string item_name;      // 遍历：项名
  std::string key_name;       // 键值：键名
  std::string value_name;     // 键值：值名
  AstExpr* cond = nullptr;    // 条件循环：条件
  BlockStmt* body = nullptr;
};

struct ReturnStmt : AstStmt {
  AstExpr* expr = nullptr;  // 可空：无值返回
};

struct BreakStmt : AstStmt {};
struct ContinueStmt : AstStmt {};

// 订阅事件语句：只接受空参数形态（设计 §2.3 #19）。
struct SubscribeEventStmt : AstStmt {
  bool is_auto_inserted = false;  // 标注字段：语义分析期自动插入
};

struct ExprStmt : AstStmt {
  AstExpr* expr = nullptr;
};

// @code 方案 B 的一条语句（三类形态之一；设计 §2.5）。
struct CodeStmt : AstStmt {
  CodeForm form = CodeForm::CallExpr;
  CodeFragment fragment;
  bool has_marker = false;  // 标注字段：片段含 # 引用点
};

// ---------------- 表达式 ----------------

struct IntLiteral : AstExpr {
  std::string text;  // 原文（含 0x / 前导 0 / L 后缀）
  int64_t value = 0;
  bool is_long = false;  // 123L
};

struct FloatLiteral : AstExpr {
  std::string text;
  double value = 0;
  bool is_float = false;  // 1.0F；否则为双精度
};

struct CharLiteral : AstExpr {
  std::string text;  // 原文，含单引号
  char32_t value = 0;
};

struct StringLiteral : AstExpr {
  std::string text;   // 原文，含双引号
  std::string value;  // 解码后的值（\" \\ \n \t \uXXXX 已展开）
};

struct LongStringLiteral : AstExpr {
  std::string text;   // 原文，含 [[ ]]
  std::string value;  // 原样保留，不转义
};

struct BoolLiteral : AstExpr {
  bool value = false;
};

struct NullLiteral : AstExpr {};  // 空 作值

struct IdentifierExpr : AstExpr {
  std::string name;
};

// 注解参数中的 $属性名（设计 §2.1：只在 @组件配置 的属性表内）。
struct PropertyRefExpr : AstExpr {
  std::string name;
};

struct FieldAccessExpr : AstExpr {
  AstExpr* object = nullptr;
  std::string field;
  // 标注字段（sema 决议写回，HIR 段才改写为 getter/setter 调用）：
  bool is_property_access = false;
  const void* accessor_symbol = nullptr;
};

struct CallExpr : AstExpr {
  AstExpr* callee = nullptr;
  // 实参表；nullptr 表空位参数（设置大小(, 300)），sema 填充后
  // 写回 filled_args（标注字段）。
  std::vector<AstExpr*> args;
  std::vector<AstExpr*> filled_args;  // 标注字段
};

struct IndexExpr : AstExpr {
  AstExpr* object = nullptr;
  AstExpr* index = nullptr;
};

struct CreateExpr : AstExpr {
  TypeRef* type = nullptr;  // 只支持空括号；括号内有参数报 TD-F-203
};

struct CastExpr : AstExpr {
  AstExpr* expr = nullptr;
  TypeRef* target = nullptr;
};

struct BelongsExpr : AstExpr {
  AstExpr* expr = nullptr;
  TypeRef* target = nullptr;
};

enum class BinaryOp : uint8_t {
  Assign,   // =（优先级 10，右结合）
  Swap,     // <=>（优先级 10，右结合）
  Or,       // 或 / ||（20）
  And,      // 且 / &&（30）
  BitOr,    // |（40）
  BitAnd,   // &（40）
  BitXor,   // ^（40，按位异或）
  Eq,       // ==（50）
  Ne,       // !=（50）
  Lt,       // <（60）
  Gt,       // >（60）
  Le,       // <=（60）
  Ge,       // >=（60）
  Question, // ? 二元运算符，可重载（60）
  Add,      // +（70）
  Sub,      // -（70）
  Mul,      // *（80）
  Div,      // /（80）
  Mod,      // %（80）
};

struct BinaryExpr : AstExpr {
  BinaryOp op = BinaryOp::Add;
  AstExpr* lhs = nullptr;
  AstExpr* rhs = nullptr;
};

struct UnaryExpr : AstExpr {
  std::string op;  // 前缀 + / -
  AstExpr* operand = nullptr;
};

struct TupleExpr : AstExpr {
  std::vector<AstExpr*> elements;  // (宽度, 高度)
};

struct ArrayLiteralExpr : AstExpr {
  std::vector<AstExpr*> elements;  // {1, 2, 3}
};

struct AwaitExpr : AstExpr {
  AstExpr* call = nullptr;  // 第 1 阶段只接受方法调用
};

// 结绳代码侧触发事件：#事件名(参数)。
struct EventTriggerExpr : AstExpr {
  std::string name;
  std::vector<AstExpr*> args;
};

// = code … 值位置（变量初始化、单行方法体）的 @code 表达式，
// 与 CodeStmt 共用 CodeFragment / CodeForm。
struct CodeExpr : AstExpr {
  CodeForm form = CodeForm::CallExpr;
  CodeFragment fragment;
  bool has_marker = false;  // 标注字段：片段含 # 引用点
};

}  // namespace tiedirect
