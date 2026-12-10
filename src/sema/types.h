// types.h -- Type representation: primitive types, class types, nullable
// '?', generic instantiation, function signatures carried with the symbol.
//
// Design refs: STAGE1-DESIGN.md §1.2.4 (types.h), §2.7.2 (signature
// carried with the symbol), §3.2 (source-type -> IR-type mapping table:
// 整数->i32, 长整数->i64, 单精度->f32, 双精度->f64, 逻辑型->bool,
// 文本->text, 字节->u8, 空-as-type->void, 空-as-value->null).
// Source type names are Chinese only in stage 1 (language mode zh).
#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace tiedirect {

enum class TypeKind : uint8_t {
  Void,     // `空` as a type
  Bool,     // 逻辑型
  Int8,     // (reserved; no source spelling in stage 1)
  Int16,    // (reserved; no source spelling in stage 1)
  Int32,    // 整数
  Int64,    // 长整数
  UInt8,    // 字节
  UInt16,   // (reserved)
  UInt32,   // (reserved)
  UInt64,   // (reserved)
  Float32,  // 单精度
  Float64,  // 双精度
  Text,     // 文本
  Object,   // 对象 (root of the class hierarchy)
  Class,    // class reference by qualified name
  Array,    // `T[]`, element in `element`
  Task,     // 任务<T>: formal generic class (stage 4 C3); the type is a
             // heap task object, lowered as IrTypeKind::Task (pointer)
  Tuple,    // (A, B, ...) multi-expression; elements in `tuple_elems`
  Function,  // function value (signature carried; stage 1: methods only)
  Union      // 联合（第 4 阶段 Q_rsqrt）：纯字节重解释的值类型；
             // 槽位类型见 union_slot_type（最大成员的 IR 类型）
};

struct FunctionSignature;
class TypeInterner;

// A type value. Types are interned (see TypeInterner): equal types share
// one pointer, so pointer equality is type equality. `nullable` is part
// of the type, not a separate node (design §3.2).
struct Type {
  TypeKind kind = TypeKind::Void;
  bool nullable = false;
  // B2-3 (S4-B2-3 (a)): DEX form — true iff this class has a DEX
  // class_def, i.e. it is a @指代类 binding class (a real Java class).
  // Pure-native classes (.t classes: stdlib 任务组/权限结果/触摸结果/
  // 广播结果, user classes, activity classes, $Frame classes) are
  // false: the DEX backend never emits a class_def for them, so a
  // carrier field of such a type holds the native pointer as J, and a
  // $code field access on one fails closed. The flag is a property of
  // the class DECLARATION (like binding_binary_name on the Symbol),
  // not of type identity, so it is NOT part of key(): one class = one
  // declaration = one interned Type per (name, nullability). Written
  // when sema resolves a class symbol (Generics::resolve_type_ref)
  // and fixed up after the annotation pass (Sema::enter) for types
  // built before their class's @指代类 was processed; class_type /
  // generic_instance upgrade monotonically (false -> true only).
  // Only meaningful when kind == Class.
  bool has_dex_form = false;
  // Union: slot type (the largest member's type; ties go to the first
  // declared member), written by Sema::enter in the union layout pass
  // (第 4 阶段 Q_rsqrt). Like has_dex_form it is NOT part of key():
  // one union = one declaration = one interned Type per (name,
  // nullability). Written once the layout is computed; nullptr until
  // then (IR lowering must not see a union before this pass). Only
  // meaningful when kind == Union.
  const Type* union_slot_type = nullptr;
  // Class: qualified name, e.g. "示例.应用.主窗口". Generic instantiation:
  // generic_name + generic_args; qualified_name is the mangled concrete
  // name (e.g. "集合__文本", design §3.2).
  std::string qualified_name;
  std::string generic_name;
  std::vector<const Type*> generic_args;
  // Array / Task element (or result) type.
  const Type* element = nullptr;
  // Tuple elements (only when kind == Tuple).
  std::vector<const Type*> tuple_elems;
  // Function: signature (only when kind == Function).
  std::shared_ptr<FunctionSignature> function_sig;

  bool is_numeric() const;
  bool is_integral() const;
  bool is_floating() const;
  bool is_reference() const;  // Text / Object / Class / Array / Task
  bool is_class_like() const { return is_reference(); }
  // Non-nullable view of this type (drops '?').
  const Type* non_nullable(TypeInterner& interner) const;
  std::string to_string() const;  // source spelling, e.g. "整数", "文本?",
                                  // "集合<文本>", "整数[]"
  std::string ir_name() const;    // IR spelling, e.g. "i32", "text", "void"
  std::string key() const;        // interning key (structural)
};

struct ParamSig {
  std::string name;
  const Type* type = nullptr;
  bool has_default = false;
};

// A function/method/event signature, carried with the symbol (design §2.2
// "签名随身携带"). Parameter types exclude the implicit `this`.
struct FunctionSignature {
  std::string name;
  std::string qualified_name;  // e.g. "示例.应用.主窗口.设置大小"
  const Type* return_type = nullptr;  // null = void (filled by interner)
  std::vector<ParamSig> params;
  bool is_static = false;
  bool has_this = false;       // instance method: implicit this exists
  const Type* this_type = nullptr;  // valid when has_this
  bool is_varargs = false;     // binding methods: Java varargs
  bool is_event = false;

  // Exact structural equality of (param types + return type + staticness).
  bool same_shape_as(const FunctionSignature& other) const;
  // Argument types match the parameter types exactly (no conversion).
  bool matches_exact(const std::vector<const Type*>& arg_types) const;
  std::string to_string() const;  // e.g. "设置大小(整数, 整数) -> 空"
};

// Interner: owns all Type objects; factories return stable pointers.
class TypeInterner {
 public:
  TypeInterner();

  const Type* void_type() const { return void_; }
  const Type* bool_type() const { return bool_; }
  const Type* int32_type() const { return i32_; }
  const Type* int64_type() const { return i64_; }
  const Type* float32_type() const { return f32_; }
  const Type* float64_type() const { return f64_; }
  const Type* uint8_type() const { return u8_; }
  const Type* text_type() const { return text_; }
  const Type* object_type() const { return object_; }

  // B2-3: has_dex_form is written at construction when the caller
  // knows the class's declaration (Generics::resolve_type_ref passes
  // the resolved symbol's BindingClass-ness; HIR sites pass true for
  // manifest Java/synthetic classes). The flag upgrades monotonically
  // (false -> true) when the same class is re-interned with true, so
  // an early resolve before the @指代类 annotation pass never clobbers
  // the post-pass fixup (Sema::enter), and vice versa.
  const Type* class_type(const std::string& qualified_name,
                         bool has_dex_form = false);
  // Union type by qualified name (第 4 阶段 Q_rsqrt); the slot type is
  // written back later by Sema::enter (see Type::union_slot_type).
  const Type* union_type(const std::string& qualified_name);
  const Type* array_of(const Type* elem);
  const Type* nullable_of(const Type* base);
  const Type* task_of(const Type* result);
  const Type* tuple_of(const std::vector<const Type*>& elems);
  const Type* generic_instance(const std::string& generic_name,
                               const std::vector<const Type*>& args,
                               const std::string& concrete_name,
                               bool has_dex_form = false);
  const Type* function_type(std::shared_ptr<FunctionSignature> sig);

  // B2-3: post-annotation fixup — mark every interned Class Type of
  // the named class (all nullability variants; generic instances via
  // generic_name) as having DEX form. Called by Sema::enter after all
  // files' annotations are processed, for @指代类 classes whose Types
  // were built before their annotation was seen.
  void mark_dex_form(const std::string& qualified_name);

  // Source spelling -> primitive / root type. Returns nullptr when the
  // name is not a built-in type name (caller then tries class lookup).
  const Type* builtin_named(const std::string& name) const;

 private:
  const Type* intern(Type t);
  std::unordered_map<std::string, std::unique_ptr<Type>> owned_;
  const Type* void_ = nullptr;
  const Type* bool_ = nullptr;
  const Type* i32_ = nullptr;
  const Type* i64_ = nullptr;
  const Type* f32_ = nullptr;
  const Type* f64_ = nullptr;
  const Type* u8_ = nullptr;
  const Type* text_ = nullptr;
  const Type* object_ = nullptr;
};

// Numeric widening rank for the conversion table (design §2.7.2 step 3):
// 字节(u8) < 整数(i32) < 长整数(i64) < 单精度(f32) < 双精度(f64).
// Returns -1 for non-numeric types.
int numeric_rank(const Type* t);
// Widening only (rank strictly increases), or any numeric->numeric?
// Stage-1 rule: any numeric to any numeric is a step-3 conversion;
// widening is preferred only in that it is lossless, but both are
// accepted at step 3 (see DEVIATIONS.md D-05).
bool is_numeric_conversion(const Type* from, const Type* to);

}  // namespace tiedirect
