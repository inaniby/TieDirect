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
  Function  // function value (signature carried; stage 1: methods only)
};

struct FunctionSignature;
class TypeInterner;

// A type value. Types are interned (see TypeInterner): equal types share
// one pointer, so pointer equality is type equality. `nullable` is part
// of the type, not a separate node (design §3.2).
struct Type {
  TypeKind kind = TypeKind::Void;
  bool nullable = false;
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

  const Type* class_type(const std::string& qualified_name);
  const Type* array_of(const Type* elem);
  const Type* nullable_of(const Type* base);
  const Type* task_of(const Type* result);
  const Type* tuple_of(const std::vector<const Type*>& elems);
  const Type* generic_instance(const std::string& generic_name,
                               const std::vector<const Type*>& args,
                               const std::string& concrete_name);
  const Type* function_type(std::shared_ptr<FunctionSignature> sig);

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
