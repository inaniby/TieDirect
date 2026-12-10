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
  // is_java_capture / java_capture_field / java_capture_type（第 3 段
  // W3）：本节点引用的是匿名类/lambda 体外的捕获变量（标识符）或
  // #引用点时为真；HIR 将其改写为对合成实例字段的读（字段名与类型见
  // 此）。字段名取最内层匿名体的合成字段（"__cap_<名>" /
  // "__capref_<N>"）；类型为 const Type*（void* 存放，与 resolved_type
  // 同例）。
  bool is_java_capture = false;
  std::string java_capture_field;
  const void* java_capture_type = nullptr;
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
  Error,        // #错误<码|信息>（第 3 段 W2：只许在 catch 块内）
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
  JavaExpr,    // 行内 code 值位置的任意 Java 表达式（第 3 阶段 W1；
               // 解析接受，降法待 W2/W3；sema 现按既有口径报 TD-F-504）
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
struct UnionDecl;
struct VarDecl;
struct AstCompilationUnit : AstNode {
  PackageDecl* package = nullptr;
  std::vector<ImportDecl*> imports;
  std::vector<ClassDecl*> classes;
  std::vector<UnionDecl*> unions;  // 第 4 阶段 Q_rsqrt：联合 声明
};
// 联合声明（第 4 阶段 Q_rsqrt，S4-Q-3(a)）：纯字节重解释，无
// active-member 跟踪；成员只许 `变量`（值类型字段），≥2 个；
// 不许方法、继承、基类、泛型。所有成员偏移 0，大小 = 最大成员。
struct UnionDecl : AstNode {
  std::string name;
  std::vector<VarDecl*> members;  // 只许变量成员
  std::vector<Annotation*> annotations;
  bool is_compiled_out = false;  // @编译条件为假（与类同款）
  // sema 写回：限定名与解析到的符号（const Symbol*）。
  std::string qualified_name;            // 标注字段
  const void* resolved_symbol = nullptr;  // 标注字段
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

// 失败 内置语句（第 4 阶段 C2，设计稿 §4.5 / S4-N5）：
// 失败(错误码: 整数, 信息: 文本)，使当前任务以失败完成；
// 只许在异步方法内，终结形态同 返回。
struct FailStmt : AstStmt {
  AstExpr* code = nullptr;     // 错误码（须 ≥ 0，否则 TD-F-520）
  AstExpr* message = nullptr;  // 错误信息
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
  // W8 资源引用注解（sema 写、HIR 读）：R.<类型>.<名> 决议为编译期
  // 常量。标量：is_resource_ref + resource_id = 最终 ID；数组形态
  // R.<类型>.<名>[下标]：is_resource_array + resource_array_values =
  // 成员最终 ID，下标由外层 IndexExpr 的 IntLiteral 给出。
  bool is_resource_ref = false;
  bool is_resource_array = false;
  uint32_t resource_id = 0;
  std::vector<uint32_t> resource_array_values;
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
  Shl,      // <<（原生优先级 65；@code Java 子集优先级 8）
  Shr,      // >>（原生优先级 65；@code Java 子集优先级 8）
  ShrU,     // >>>（Java 子集）
  // ---- Java 子集复合赋值（优先级 10，右结合；只列 §3.2 的 8 种）----
  AddAssign,     // +=
  SubAssign,     // -=
  MulAssign,     // *=
  DivAssign,     // /=
  ModAssign,     // %=
  BitAndAssign,  // &=
  BitOrAssign,   // |=
  BitXorAssign,  // ^=
};

struct BinaryExpr : AstExpr {
  BinaryOp op = BinaryOp::Add;
  AstExpr* lhs = nullptr;
  AstExpr* rhs = nullptr;
};

struct UnaryExpr : AstExpr {
  std::string op;  // 前缀 + / - / ! / ~ / ++ / --；后缀 ++ / -- 时 is_postfix 为真
  AstExpr* operand = nullptr;
  bool is_postfix = false;  // Java 子集后缀 ++ / -- 用；主语言恒为 false
};

struct TupleExpr : AstExpr {
  std::vector<AstExpr*> elements;  // (宽度, 高度)
};

struct ArrayLiteralExpr : AstExpr {
  std::vector<AstExpr*> elements;  // {1, 2, 3}
};

struct AwaitExpr : AstExpr {
  // 第 4 阶段 C2：操作数是任意表达式，只限定类型为 任务<T>
  //（设计稿 §4.3 / S4-N2；第 1 阶段只接受方法调用）。
  AstExpr* operand = nullptr;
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

// ---------------- @code 方案 A：Java 子集（第 3 阶段 W1，设计 §3.2）----------------
// 形态说明：Java 子集节点一律以 Java 前缀与结绳节点区分——sema/hir
// 在 W1 不认识这些类型（check_stmt / lower_stmt 的缺省分支直接跳过
// 或报降低失败），降法由 W2/W3 接管；复用的表达式节点（字面量、
// IdentifierExpr、FieldAccessExpr、CallExpr、IndexExpr、CastExpr、
// BelongsExpr、BinaryExpr、UnaryExpr、ArrayLiteralExpr）只作为 Java
// 节点的子节点出现，sema/hir 不会单独下降到它们。
// 表达式复用节点里 Java 才有的形态：BinaryOp 的 Shl/Shr/ShrU 与
// 8 种复合赋值、UnaryExpr 的后缀 ++/--（is_postfix）。

// # 引用点作 Java 表达式（#this / #名称 / #cls<…> 等，
// 语义与 TD-F-402 口径沿用 B 的 extract_refs，不重写）。
struct JavaRefExpr : AstExpr {
  CodeRef ref;
};

// 三元条件表达式 cond ? then_expr : else_expr。
struct JavaTernaryExpr : AstExpr {
  AstExpr* cond = nullptr;
  AstExpr* then_expr = nullptr;
  AstExpr* else_expr = nullptr;
};

// 匿名类/lambda 方法声明（只许覆写；签名一致性由 W3 的 TD-F-510 检查）。
struct JavaAnonMethod : AstNode {
  std::vector<std::string> modifiers;  // public/private/protected/static/final/abstract
  TypeRef* return_type = nullptr;      // 恒非空：void 也记为 TypeRef{"void"}
  std::string name;
  std::vector<Param> params;
  BlockStmt* body = nullptr;  // Java 语句块
};

// 匿名类/lambda 捕获的一项（第 3 段 W3，sema 写回、HIR 消费）：
// 捕获的变量提升为合成内部类的合成字段（final 语义；标识符捕获在
// 创建点拷贝值，#引用点捕获在创建点传包围实例——D-INT-65 Direction B，
// 体内读/写经捕获的实例直达原始字段）。field_name 为合成字段名
// （标识符捕获 "__cap_<名>"、#引用点捕获 "__capref_<N>"——第 6 字符
// 为 'r'，与标识符捕获的 "__cap_<名>"（第 6 字符为 '_'）永不重合）；
// type 为合成字段的语义类型（const Type*，void* 存放，与
// AstExpr::resolved_type 同例）：标识符捕获取变量类型，#引用点捕获
// 取包围类类型；is_ref 为真时 ref 指向体内引用点的 CodeRef（即
// JavaRefExpr::ref，供 HIR 在创建点求值与在体内改写为字段读）。
// captures 按首次引用源码顺序排列（确定性字段顺序）。
struct JavaCapture {
  std::string name;          // 标识符捕获：变量名；#引用点捕获：空
  const void* type = nullptr;  // 捕获值的语义类型（const Type*）
  bool is_ref = false;
  const CodeRef* ref = nullptr;  // is_ref 时有效
  std::string field_name;
};

// new 表达式：对象创建 / 数组创建 / 匿名类。
struct JavaNewExpr : AstExpr {
  TypeRef* type = nullptr;
  std::vector<AstExpr*> args;  // 对象创建的构造参数；数组创建时为空
  bool is_array = false;
  std::vector<AstExpr*> array_sizes;  // new T[n][m] 的各维尺寸；空项为 [] 空维
  AstExpr* array_init = nullptr;  // new T[] {…} 的 ArrayLiteralExpr，可空
  bool is_anonymous = false;
  std::vector<JavaAnonMethod*> anon_methods;  // 匿名类体方法（解析期允许多个；个数边界由 sema 按基类型判定，见 P3-3 拓宽）
  // ---- W3 sema 写回（匿名类边界检查通过后填；HIR 据此建合成内部类）----
  std::string anon_base_binary;        // 匿名类基类型（二进制名，斜杠分隔）
  std::string anon_method_name;        // 覆写的方法名（首个方法；多方法时见 anon_method_targets）
  std::string anon_method_descriptor;  // 覆写的方法描述符（如 "()V"；首个方法）
  // 逐方法覆写目标（与 anon_methods 一一对应；sema 写回，HIR 建合成方法用）。
  std::vector<std::pair<std::string, std::string>> anon_method_targets;
  std::vector<JavaCapture> anon_captures;  // 捕获（首次引用顺序）
};

// lambda 表达式：(参数) -> 表达式 或 (参数) -> { 语句 }。
struct JavaLambdaExpr : AstExpr {
  struct LambdaParam {
    std::string name;
    TypeRef* type = nullptr;  // 可空：无类型标注时由 W2 推断
    SourceRange range;
  };
  std::vector<LambdaParam> params;
  AstExpr* body_expr = nullptr;     // 单表达式体；与 body_block 二选一
  BlockStmt* body_block = nullptr;  // 单块体
  // ---- W3 sema 写回（目标接口推断与边界检查通过后填）----
  std::string lambda_target_binary;      // 目标函数式接口（二进制名）
  std::string lambda_method_name;        // 接口唯一抽象方法名
  std::string lambda_method_descriptor;  // 接口唯一抽象方法描述符
  std::vector<JavaCapture> lambda_captures;  // 捕获（首次引用顺序）
};

// Java 局部变量声明：[final] Type name [= init] (, name2 [= init2])*
// 每声明项一个节点；var 形态 is_var 为真且 type 为空。
struct JavaVarDecl : AstStmt {
  bool is_final = false;
  bool is_var = false;
  TypeRef* type = nullptr;  // is_var 时为空
  std::string name;
  AstExpr* init = nullptr;  // 可空；is_var 时缺失报 TD-F-512
};

// Java 表达式语句（含赋值：BinaryExpr 的 Assign 家族作顶层表达式）。
struct JavaExprStmt : AstStmt {
  AstExpr* expr = nullptr;
};

struct JavaReturnStmt : AstStmt {
  AstExpr* expr = nullptr;  // 可空：return;
};

struct JavaIfStmt : AstStmt {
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

struct JavaForStmt : AstStmt {
  bool is_enhanced = false;
  std::vector<AstStmt*> inits;  // 传统：JavaVarDecl / JavaExprStmt 列表，可空
  AstExpr* cond = nullptr;      // 传统：可空（恒真）
  std::vector<AstStmt*> updates;  // 传统：JavaExprStmt 列表（赋值/自增等）
  JavaVarDecl* enhanced_var = nullptr;  // 增强：for (Type v : expr)
  AstExpr* iterable = nullptr;          // 增强：被遍历表达式
  BlockStmt* body = nullptr;
};

struct JavaWhileStmt : AstStmt {
  AstExpr* cond = nullptr;
  BlockStmt* body = nullptr;
};

struct JavaDoWhileStmt : AstStmt {
  BlockStmt* body = nullptr;
  AstExpr* cond = nullptr;
};

struct JavaBreakStmt : AstStmt {};
struct JavaContinueStmt : AstStmt {};

// try-catch-finally（finally 可空；try-with-resources 不接受，报 TD-F-504）。
struct JavaTryStmt : AstStmt {
  struct CatchClause {
    std::vector<TypeRef*> types;  // 多 catch（A | B e）时多个；恒非空
    // Sema 填：与 types 一一对应的已解析二进制名（"java/io/..."），
    // HIR 段据此写 catch 类型描述符；解析失败时对应项为空。
    std::vector<std::string> type_binaries;
    std::string var_name;
    BlockStmt* block = nullptr;
    SourceRange range;
  };
  BlockStmt* try_block = nullptr;
  std::vector<CatchClause> catches;
  BlockStmt* finally_block = nullptr;  // 可空
};

// throw 语句：只许 throw new <已绑定异常>(…)。
struct JavaThrowStmt : AstStmt {
  AstExpr* expr = nullptr;  // 恒为 JavaNewExpr
};

// 生命周期覆写方法声明（@code 块内唯一允许的方法声明；
// 签名/重复/归属检查由 W3 的 TD-F-511 做，解析层只做形态接受）。
// 继承 AstStmt（与 EventBlockDecl 同例）：@code 块以 BlockStmt 承载，
// 声明须能放进语句序列。
struct JavaLifecycleMethod : AstStmt {
  std::vector<std::string> modifiers;
  TypeRef* return_type = nullptr;  // 可空：缺失时 W2 报签名不一致
  std::string name;
  std::vector<Param> params;
  BlockStmt* body = nullptr;  // Java 语句块
};


}  // namespace tiedirect
