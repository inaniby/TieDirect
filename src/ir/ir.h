// ir.h -- TieDirect IR (stage 1).
// Three-address code, no SSA. Every value carries a static type, every
// call carries a full signature, every instruction carries a SourceRange.
// Conventions (STAGE1-DESIGN.md §3):
//   * Temporary variables are single-assignment (%tN), and a definition
//     must dominate all of its uses (checked by verify_ir).
//   * Values only cross basic-block boundaries through local slots.
//   * Deterministic ordering: classes / functions by qualified name.
//   * kIrVersion = 1.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "common/source_table.h"  // SourceRange
#include "sema/types.h"  // Type / FunctionSignature (sema types)

namespace tiedirect {

inline constexpr int kIrVersion = 1;

// ---------------------------------------------------------------------------
// Types
// ---------------------------------------------------------------------------

enum class IrTypeKind {
  Void,
  Bool,
  I8,
  I16,
  I32,
  I64,
  U8,
  U16,
  U32,
  U64,
  F32,
  F64,
  Text,
  Object,
  Class,   // a named class type; qualified_name set
  Array,   // element type set
  Task,    // element type set
  Ptr      // raw pointer (opaque, e.g. event args pack)
};

struct IrType {
  IrTypeKind kind = IrTypeKind::Void;
  bool nullable = false;
  std::string qualified_name;  // for Class
  std::shared_ptr<IrType> element;  // Array / Task
  // B2-3 (S4-B2-3 (a)): DEX form of a Class type — true iff the class
  // has a DEX class_def (a @指代类 binding class), false for pure-
  // native classes (.t classes, activity classes, $Frame classes).
  // std::nullopt = unresolved: the type was built directly without
  // going through ir_type_from (a compiler bug if it reaches a field
  // descriptor — verify_ir fails it closed with TD-I-105, and the
  // descriptor points return "" for it). Carried from the sema Type
  // by ir_type_from; operator== deliberately ignores it (it is a
  // descriptor property, not type identity — a slot type and a sema
  // type for the same class must compare equal).
  std::optional<bool> has_dex_form = std::nullopt;

  bool operator==(const IrType& other) const;
  bool operator!=(const IrType& other) const { return !(*this == other); }
  std::string to_string() const;  // source spelling (e.g. "整数", "文本?")
  std::string ir_name() const;    // short IR spelling ("i32", "text", ...)
};

IrType ir_type_from(const Type* t);

// ---------------------------------------------------------------------------
// Signatures
// ---------------------------------------------------------------------------

struct IrSignature {
  IrType return_type;
  std::vector<IrType> params;
  bool has_this = false;
  IrType this_type;  // valid when has_this
  bool is_static = false;
  std::string name;           // method name (unqualified)
  std::string qualified_name; // "Class.method" (or "" for builtins)
  std::string to_string() const;
};

IrSignature ir_signature_from(const FunctionSignature& sig);

// ---------------------------------------------------------------------------
// Values
// ---------------------------------------------------------------------------

struct IrValue {
  enum class Kind {
    None,       // no value (void result)
    Temp,       // %tN (id = N)
    ConstInt,   // int_value (also used for i64/u8/u16/u32/u64 constants)
    ConstFloat, // float_value
    ConstBool,  // bool_value
    ConstNull,  // null literal (typed)
    StringLit,  // string table id (id)
    GlobalRef,  // a function/global symbol (name)
    Param,      // incoming parameter (id = param index)
    Slot        // local slot (id = slot number, name = source name)
  };
  Kind kind = Kind::None;
  IrType type;
  uint32_t id = 0;
  int64_t int_value = 0;
  double float_value = 0.0;
  bool bool_value = false;
  std::string name;

  bool has_value() const { return kind != Kind::None; }
  std::string to_string() const;
};

// ---------------------------------------------------------------------------
// Instructions
// ---------------------------------------------------------------------------

enum class IrOp : uint16_t {
  Nop,
  ConstInt,      // result = immediate int_value
  ConstString,   // result = string table id
  Copy,          // result = operand[0]
  Add, Sub, Mul, Div, Mod,
  Neg, Not,
  And, Or, Xor, Shl, Shr, ShrU,  // ShrU: >>>（@code Java 子集，无符号右移）
  // 位运算与逻辑运算分家（D-INT-94）：And/Or 是逻辑运算（且/或，
  // 操作数与结果皆为逻辑型）；BitAnd/BitOr 是按位运算（|/&，操作
  // 数与结果皆为整数型）。Xor 既是按位异或（^）也是 `非` 的实现
  //（xor-int -1），故早已在位运算一侧。
  BitAnd, BitOr,
  Eq, Ne, Lt, Le, Gt, Ge,
  Conv,          // result = operand[0] converted to result.type
  Bitcast,       // result = operand[0] reinterpreted as result.type
                 // (第 4 阶段 Q_rsqrt：位重解释，源与目标须同宽；
                 // 不是 Conv——Conv 是值转换）
  IsInstance,    // result bool = operand[0] is class_name (no trap)
  LoadField,     // result = operand[0].field_name
  StoreField,    // operand[0].field_name = operand[1]
  LoadLocal,     // result = slot (inst.slot) 的值
  StoreLocal,    // slot (inst.slot) = operand[0]
  LoadStatic,    // result = symbol (static field)
  StoreStatic,   // symbol = operand[0]
  LoadElem,      // result = operand[0][operand[1]]
  StoreElem,     // operand[0][operand[1]] = operand[2]
  ArrayLen,      // result = length of operand[0]
  Alloc,         // result = new object of class_name
  NewArray,      // result = new array of element type, operand[0] = length
  Call,          // static call; symbol = qualified name
  CallVirtual,   // slot = vtable slot; symbol = method name
  CallBuiltin,   // symbol = builtin name (e.g. "td_print")
  CallBinding,   // symbol = binding id ("bind<N>:<member>")
  CallNative,    // symbol = runtime symbol (see §4.7, e.g. td_string_from_utf8)
  Jump,          // operand[0] = target block id
  Branch,        // operand[0] = cond, operand[1] = then bb, operand[2] = else bb
  Return,        // operand[0] = value (or none for void)
  Unreachable,   // no fall-through; marks a dead end
  CheckNull,     // operand[0] must not be null (traps: td_panic_null)
  CheckBounds,   // operand[0] index in range of operand[1] array
  CheckCast,     // operand[0] must be class_name (traps: td_panic_cast)
  Box, Unbox,    // reserved (value boxing, not used in stage 1)
  Throw,         // terminator: operand[0] = exception value (object ref)
                 // (stage-3 W2; the DEX backend turns the enclosing try
                 // region into try_item + catch_handlers)
  MoveException, // result = caught exception; must be the first
                 // instruction of a handler block (stage-3 W2)
  CallSuper,     // super.<方法>(…): like CallVirtual but non-virtual
                 // (invoke-super, stage-3 W3); symbol = method name,
                 // operands = [receiver, args...], signature.params =
                 // args only (receiver excluded, as with CallVirtual)
  SynthNew,      // result = new instance of a synthetic inner class;
                 // class_name = synthetic class (dotted), operands =
                 // [super ctor args..., captured values...] (stage-3 W3)
  CallCode,      // @code 合成方法调用（第 3 段 W4）：原生侧一次 JNI 调
                 // 用到持有类的 $code$<N> 静态方法。symbol =
                 // "code<站号>:$code$<M>"（站号为模块内顺序号，供
                 // .bss 缓存槽）；class_name = 持有类二进制名（斜杠）；
                 // signature = 合成方法签名（参数含接收者）；operands
                 // = 实参（与签名参数一一对应）。DEX 侧不出现（$code
                 // 方法体另行发射，见 IrCodeHolder）。
  LoadClass,     // result = 类对象（java.lang.Class）；class_name =
                 // 目标类二进制名（斜杠）。原生侧经 Activity 类加载
                 // 器取（td_jni_load_app_class）；DEX 侧发 const-class。
  Suspend,       // 第 4 阶段 C4：显式挂起点终结符（设计稿 §6.5）。
                 // 操作数 [0] = 被等任务（Task 类型），[1] = 下一段
                 // 标号（ConstInt）；无 result。只许出现在异步方法
                 // 的状态机入口函数内（ir_verify 核对，否则 TD-I-104）；
                 // 原生 isel 把它展开为帧保存 + 返回序列（C5），DEX
                 // 侧遇它即 TD-I-102（C13 已落地，fail-closed）。
};

bool ir_op_is_terminator(IrOp op);
const char* ir_op_name(IrOp op);

// JVM type descriptor for an IR type ("" when the type has no DEX form:
// Task/Ptr). Stage-3 W4: shared by the IR builder (interning the $code
// method descriptor) and the native isel (rebuilding it for the JNI
// call); mirrors backend-dex/synth_classes.cpp's file-local copy.
std::string ir_type_descriptor(const IrType& t);
// DEX/JNI descriptor of an Activity carrier field (D-INT-102): a
// 任务<…> value is a native handle (pointer, 8 bytes), so its carrier
// field holds the handle as J (long); B2-3 (S4-B2-3 (a)): the general
// rule, driven by the IrType DEX-form flag — a Class with DEX form (a
// @指代类 binding class) keeps its L descriptor, a pure-native class
// (no DEX class_def: stdlib 任务组/权限结果/触摸结果/广播结果, user
// classes) holds the native object pointer as J. An unresolved flag
// (nullopt) returns "" (fail-closed; verify_ir rejects it with
// TD-I-105). Every other type is the same as ir_type_descriptor. Ptr
// still has no descriptor (""). Callers are the IR builder's
// carrier-field redirect (emit_carrier_field_get/set) and the DEX
// backend's carrier field materialization; both must agree or
// GetFieldID misses the field (the crash in D-INT-102, and in D-INT-110
// for 任务组, which the general rule now covers without a name branch).
std::string ir_carrier_field_descriptor(const IrType& t);
// JVM method descriptor for a signature ("(params)ret", "" when any
// type has no DEX form).
std::string ir_signature_descriptor(const IrSignature& sig);

struct IrInstruction {
  IrOp op = IrOp::Nop;
  IrValue result;                     // None for void / store / terminator
  std::vector<IrValue> operands;
  IrSignature signature;              // calls only (has_signature)
  bool has_signature = false;
  std::string symbol;                 // Call: qualified name; CallBuiltin:
                                      // builtin name; CallBinding: binding
                                      // id; CallNative: runtime symbol;
                                      // CallCode: "code<站号>:$code$<M>";
                                      // Load/StoreStatic: field name
  std::string field_name;             // Load/StoreField
  std::string class_name;             // Alloc / CheckCast / IsInstance /
                                      // Load/StoreField receiver class /
                                      // LoadClass target / CallCode holder
                                      // (binary, slashes)
  uint32_t slot = 0;                  // CallVirtual: vtable slot;
                                      // Load/StoreLocal: local slot
  SourceRange range;
};

// ---------------------------------------------------------------------------
// Functions / classes / module
// ---------------------------------------------------------------------------

struct IrParam {
  std::string name;
  IrType type;
  uint32_t slot = 0;
};

struct IrLocal {
  std::string name;
  IrType type;
  uint32_t slot = 0;
};

struct IrBasicBlock {
  uint32_t id = 0;
  std::vector<IrInstruction> instructions;
  SourceRange range;
};

struct IrField {
  std::string name;
  IrType type;
  bool is_static = false;
};

struct IrMethodInfo {
  std::string name;
  IrSignature signature;
  uint32_t vtable_slot = 0;
  bool is_static = false;
};

struct IrEventInfo {
  std::string name;
  int number = 0;
  std::string handler_name;
};

struct IrClass {
  std::string qualified_name;
  std::string base_name;
  std::vector<IrField> fields;
  std::vector<IrMethodInfo> methods;
  std::vector<IrEventInfo> events;
  // Bound Java class (stage-3 W2): named by a `new` / throw / catch
  // from @code, with no layout in this module (no fields/methods here).
  // The verifier accepts Alloc of it (sema already proved the class
  // exists in the binding table); native codegen still refuses it
  // (no layout — kErrUnknownClass), and the DEX side (W4) is where a
  // Java object is actually constructed.
  bool is_external = false;
};

struct IrGlobal {
  std::string qualified_name;
  IrType type;
};

// One handler of a try region: a typed catch (type_desc is the JVM
// descriptor, e.g. "Ljava/io/IOException;") or a catch-all (empty
// type_desc, i.e. finally).
struct IrTryHandler {
  std::string type_desc;
  uint32_t handler_bb = 0;
};

// 第 4 阶段 C14：状态机一段的段首行（设计稿 §6.7）。
struct StateMachineSegmentLine {
  uint32_t segment = 0;  // 段号（0 = 方法入口段；k+1 = 第 k 个等待点的恢复段）
  SourceRange range;     // 段首指令的源码位置
};

// 第 4 阶段 C14：状态机帧字段的一条溯源记录（设计稿 §6.7）。
struct StateMachineFrameField {
  std::string field;   // 帧字段名（如 __live_问候__0、__await_task_0）
  std::string source;  // 溯源：源码变量名（参数/提升局部/循环条目）或
                       // 固定前缀字段名本身（__state 等固定字段、
                       // __await_task_<k> 等内部槽位）
  SourceRange range;   // 声明位置（变量声明行；固定前缀字段用方法声明行）
};

struct IrTryRegion {
  uint32_t start_bb = 0;
  uint32_t end_bb = 0;  // exclusive
  std::vector<IrTryHandler> handlers;
};

struct IrFunction {
  std::string qualified_name;
  std::string class_name;
  IrSignature signature;
  std::vector<IrParam> params;  // params[0] is `this` for instance methods
  std::vector<IrLocal> locals;  // declared locals (params excluded)
  std::vector<IrBasicBlock> blocks;  // blocks[0] is bb0 (entry)
  // Try regions (stage-3 W2): a region covers the blocks of a try body
  // (or of catch bodies, for the finally catch-all) by block id range
  // [start_bb, end_bb) -- end_bb is the first block outside the range.
  // Handlers are in source order; a catch-all (finally) handler, when
  // present, is last and has an empty type_desc.
  std::vector<IrTryRegion> tries;
  SourceRange range;
  bool is_event_handler = false;
  bool is_init = false;
  // Lifecycle override (stage-3 W3): lowered from a @code lifecycle
  // method declaration; the DEX backend emits it directly into the
  // carrier Activity subclass (TieDirectActivity), not into a
  // synthetic method.
  bool is_lifecycle_override = false;
  // JS interface method (stage-3 W5): carries a @JavascriptInterface
  // annotation; the DEX backend generates a carrier morph for its
  // class, while the method body itself stays a native method.
  bool is_js_interface = false;
  // JS trampoline (stage-3 W6): a synthesized native forwarder for one
  // JS interface method. The DEX side declares the native
  // `nativeJs_<method>` on the bridge class; the native backend emits
  // this function under the explicit JNI export symbol
  // `Java_<包>_<类>_nativeJs_<方法>` (never mangle_name: the JNI name
  // keeps Chinese bytes verbatim) and records it in the weak
  // `__td_js_methods` table the runtime walks at td_input_init.
  // js_method_name is the Tie method name; js_jni_signature is the
  // full JNI descriptor, e.g. "(JLjava/lang/String;)V".
  bool is_js_trampoline = false;
  std::string js_method_name;
  std::string js_jni_signature;
  // 第 4 阶段 C4：状态机入口函数（异步方法降法产物，设计稿 §6）。
  // is_state_machine 为真时：签名为 (帧: <方法限定名>$Frame) -> 空
  // （单参数为帧对象，调用方热启动/调度器恢复均只传帧）；blocks[0]
  // 为状态分发块（按帧 __state 分发到各段入口）；state_machine_segments
  // 为段数（= 等待点数 + 1）。ir_verify 核对 Suspend 只出现于此类
  // 函数内、操作数类型正确、帧类字段完备，否则 TD-I-104。
  bool is_state_machine = false;
  uint32_t state_machine_segments = 0;
  // 第 4 阶段 C14：状态机段首行映射（设计稿 §6.7 / §12 C14 行）。
  // 每段一条：段号 -> 段首指令的源码位置（段首用户语句行；跨 `等待`
  // 单步时调试器按此落在恢复点——下一段首行）。段 0 为方法入口段，
  // 段 k+1 为第 k 个等待点的恢复段。ir_verify 核对条数 == 段数且
  // 段号 0..段数-1 各恰一条，否则 TD-I-104。
  std::vector<StateMachineSegmentLine> state_machine_segment_lines;
  // 第 4 阶段 C14：帧字段溯源（设计稿 §6.7）。每个帧字段一条：字段名
  // -> 溯源（源码变量名，或固定前缀字段名本身）与声明位置（变量声明
  // 行；固定前缀字段用方法声明行）。ir_verify 核对覆盖帧类全部字段，
  // 否则 TD-I-104。行号映射文件据此逐字段出条目（见 dex_debug.h）。
  std::vector<StateMachineFrameField> state_machine_frame_fields;
};

// Synthetic inner class (stage-3 W3): the lowering product of an
// anonymous class / lambda. Mirrors HirSyntheticClass; the DEX backend
// (W3) builds the carrier class from this, including the <init>
// template (super ctor args first, then captured values) and the
// functional-method stub body (W4 fills real codegen). No constructor
// function is stored here — W3's <init> is a template, not a lowered
// function (see the W3 report).
struct IrSyntheticClass {
  std::string qualified_name;  // dotted, e.g. "示例.主窗口$1"
  std::string super_name;      // dotted (interface base -> "java.lang.Object")
  std::vector<std::string> interfaces;  // dotted
  std::vector<IrField> captured_fields;  // final, ctor-param order
  // Leading operand count of SynthNew that are super-ctor args (the
  // rest are captured values, in captured_fields order); lambda = 0.
  uint32_t super_ctor_arg_count = 0;
  // Types of the super-ctor args (one per arg; stage-3 W4: the
  // <init> descriptor is built from these). Empty when no args.
  std::vector<IrType> super_ctor_arg_types;
  std::vector<IrFunction> methods;  // the functional method(s)
  SourceRange range;
};

// @code 合成方法持有类（第 3 段 W4）：每个含 @code 的结绳类对应一个
// 持有类 `<包>/<类>$Code`（DEX 类）；持有类内合成方法按 @code 块编号
// 命名 `$code$<N>`（N 为该类内 @code 块的确定性序号，按源码位置排序）。
// 方法为 static，体由 DEX 编译器直接发射（原生后端不编译持有类——
// 它们含 Java 操作，只走 DEX 路径）。
struct IrCodeHolder {
  std::string qualified_name;  // dotted, e.g. "示例.主窗口$Code"
  std::vector<IrFunction> methods;  // $code$<N>，static，源码顺序
  SourceRange range;
};

struct IrModule {
  int version = kIrVersion;
  std::string module_name;
  std::vector<IrClass> classes;      // sorted by qualified_name
  std::vector<IrFunction> functions; // sorted by qualified_name
  std::vector<IrGlobal> globals;
  std::vector<std::string> string_table;  // deduped by content
  std::vector<std::string> binding_refs;  // binding ids used, first-use order
  // （另含载体触发内置名：权限/广播内置调用也记于此，D-INT-31）
  std::vector<std::string> files;         // file id -> path
  // Synthetic inner classes (stage-3 W3), in HIR lowering (source)
  // order — not sorted, so the DEX backend emits them deterministically
  // in the same order.
  std::vector<IrSyntheticClass> synthetic_classes;
  // @code 合成方法持有类（第 3 段 W4），HIR 降低（源码）顺序。
  std::vector<IrCodeHolder> code_holders;
};

}  // namespace tiedirect
