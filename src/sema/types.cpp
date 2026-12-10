// types.cpp -- Type representation + interner.
#include "types.h"

#include <utility>

namespace tiedirect {

bool Type::is_numeric() const {
  switch (kind) {
    case TypeKind::Int8: case TypeKind::Int16: case TypeKind::Int32:
    case TypeKind::Int64: case TypeKind::UInt8: case TypeKind::UInt16:
    case TypeKind::UInt32: case TypeKind::UInt64: case TypeKind::Float32:
    case TypeKind::Float64:
      return true;
    default:
      return false;
  }
}

bool Type::is_integral() const {
  switch (kind) {
    case TypeKind::Int8: case TypeKind::Int16: case TypeKind::Int32:
    case TypeKind::Int64: case TypeKind::UInt8: case TypeKind::UInt16:
    case TypeKind::UInt32: case TypeKind::UInt64:
      return true;
    default:
      return false;
  }
}

bool Type::is_floating() const {
  return kind == TypeKind::Float32 || kind == TypeKind::Float64;
}

bool Type::is_reference() const {
  switch (kind) {
    case TypeKind::Text: case TypeKind::Object: case TypeKind::Class:
    case TypeKind::Array: case TypeKind::Task:
      return true;
    default:
      return false;
  }
}

std::string Type::to_string() const {
  std::string base;
  switch (kind) {
    case TypeKind::Void: base = "空"; break;
    case TypeKind::Bool: base = "逻辑型"; break;
    case TypeKind::Int8: base = "整数8"; break;
    case TypeKind::Int16: base = "整数16"; break;
    case TypeKind::Int32: base = "整数"; break;
    case TypeKind::Int64: base = "长整数"; break;
    case TypeKind::UInt8: base = "字节"; break;
    case TypeKind::UInt16: base = "无符号整数16"; break;
    case TypeKind::UInt32: base = "无符号整数32"; break;
    case TypeKind::UInt64: base = "无符号长整数"; break;
    case TypeKind::Float32: base = "单精度"; break;
    case TypeKind::Float64: base = "双精度"; break;
    case TypeKind::Text: base = "文本"; break;
    case TypeKind::Object: base = "对象"; break;
    case TypeKind::Class: base = qualified_name; break;
    case TypeKind::Union: base = qualified_name; break;
    case TypeKind::Array:
      base = (element != nullptr ? element->to_string() : std::string("?")) +
             "[]";
      break;
    case TypeKind::Task:
      base = "任务<" +
             (element != nullptr ? element->to_string() : std::string("?")) +
             ">";
      break;
    case TypeKind::Tuple: {
      base = "(";
      for (size_t i = 0; i < tuple_elems.size(); ++i) {
        if (i != 0) base += ", ";
        base += tuple_elems[i]->to_string();
      }
      base += ")";
      break;
    }
    case TypeKind::Function:
      base = function_sig != nullptr ? function_sig->to_string()
                                     : std::string("函数");
      break;
  }
  if (kind == TypeKind::Class && !generic_args.empty()) {
    base = generic_name;
    base += "<";
    for (size_t i = 0; i < generic_args.size(); ++i) {
      if (i != 0) base += ", ";
      base += generic_args[i]->to_string();
    }
    base += ">";
  }
  if (nullable) base += "?";
  return base;
}

std::string Type::ir_name() const {
  std::string base;
  switch (kind) {
    case TypeKind::Void: base = "void"; break;
    case TypeKind::Bool: base = "bool"; break;
    case TypeKind::Int8: base = "i8"; break;
    case TypeKind::Int16: base = "i16"; break;
    case TypeKind::Int32: base = "i32"; break;
    case TypeKind::Int64: base = "i64"; break;
    case TypeKind::UInt8: base = "u8"; break;
    case TypeKind::UInt16: base = "u16"; break;
    case TypeKind::UInt32: base = "u32"; break;
    case TypeKind::UInt64: base = "u64"; break;
    case TypeKind::Float32: base = "f32"; break;
    case TypeKind::Float64: base = "f64"; break;
    case TypeKind::Text: base = "text"; break;
    case TypeKind::Object: base = "object"; break;
    case TypeKind::Class: base = qualified_name; break;
    // Union has no direct IR spelling: ir_type_from maps it to the
    // slot type's IR type; this is only a fallback for diagnostics.
    case TypeKind::Union: base = qualified_name; break;
    case TypeKind::Array:
      base = "array<" +
             (element != nullptr ? element->ir_name() : std::string("?")) +
             ">";
      break;
    case TypeKind::Task:
      base = "task<" +
             (element != nullptr ? element->ir_name() : std::string("?")) +
             ">";
      break;
    case TypeKind::Tuple: {
      base = "tuple<";
      for (size_t i = 0; i < tuple_elems.size(); ++i) {
        if (i != 0) base += ",";
        base += tuple_elems[i]->ir_name();
      }
      base += ">";
      break;
    }
    case TypeKind::Function: base = "func"; break;
  }
  if (nullable) base += "?";
  return base;
}

std::string Type::key() const {
  std::string k = std::to_string(static_cast<int>(kind));
  k += nullable ? "?" : "";
  k += ":";
  k += qualified_name;
  k += ":";
  k += generic_name;
  for (const Type* a : generic_args) {
    k += "<";
    k += a->key();
    k += ">";
  }
  if (element != nullptr) {
    k += "[";
    k += element->key();
    k += "]";
  }
  for (const Type* e : tuple_elems) {
    k += "(";
    k += e->key();
    k += ")";
  }
  if (function_sig != nullptr) {
    k += "(";
    k += function_sig->to_string();
    k += ")";
  }
  return k;
}

const Type* Type::non_nullable(TypeInterner& interner) const {
  if (!nullable) return this;
  Type t = *this;
  t.nullable = false;
  // Re-intern the non-nullable twin through the public factories where
  // possible; fall back to a direct key-based lookup via class_type /
  // array_of / task_of / generic_instance. B2-3: the DEX-form flag is
  // preserved (the twin is the same class declaration).
  switch (kind) {
    case TypeKind::Class:
      if (!generic_args.empty())
        return interner.generic_instance(generic_name, generic_args,
                                         qualified_name, has_dex_form);
      return interner.class_type(qualified_name, has_dex_form);
    case TypeKind::Union:
      // 槽位类型由布局遍写回 union_type(qualified_name) 这一共享对象；
      // 可空变体经 nullable_of 派生，其 non_nullable 即该对象。
      return interner.union_type(qualified_name);
    case TypeKind::Array:
      return interner.array_of(element);
    case TypeKind::Task:
      return interner.task_of(element);
    default:
      break;
  }
  // Primitive / Text / Object: the non-nullable twin is the builtin.
  if (kind == TypeKind::Text) return interner.text_type();
  if (kind == TypeKind::Object) return interner.object_type();
  if (kind == TypeKind::Bool) return interner.bool_type();
  if (kind == TypeKind::Int32) return interner.int32_type();
  if (kind == TypeKind::Int64) return interner.int64_type();
  if (kind == TypeKind::Float32) return interner.float32_type();
  if (kind == TypeKind::Float64) return interner.float64_type();
  if (kind == TypeKind::UInt8) return interner.uint8_type();
  if (kind == TypeKind::Void) return interner.void_type();
  return this;
}

// ---------------------------------------------------------------------------
bool FunctionSignature::same_shape_as(const FunctionSignature& other) const {
  if (is_static != other.is_static) return false;
  if ((return_type == nullptr) != (other.return_type == nullptr))
    return false;
  if (return_type != nullptr && other.return_type != nullptr &&
      return_type != other.return_type)
    return false;
  if (params.size() != other.params.size()) return false;
  for (size_t i = 0; i < params.size(); ++i)
    if (params[i].type != other.params[i].type) return false;
  return true;
}

bool FunctionSignature::matches_exact(
    const std::vector<const Type*>& arg_types) const {
  if (arg_types.size() != params.size()) return false;
  for (size_t i = 0; i < params.size(); ++i)
    if (arg_types[i] != params[i].type) return false;
  return true;
}

std::string FunctionSignature::to_string() const {
  std::string out = name + "(";
  for (size_t i = 0; i < params.size(); ++i) {
    if (i != 0) out += ", ";
    out += params[i].type != nullptr ? params[i].type->to_string()
                                     : std::string("?");
  }
  out += ") -> ";
  out += return_type != nullptr ? return_type->to_string() : std::string("空");
  return out;
}

// ---------------------------------------------------------------------------
TypeInterner::TypeInterner() {
  auto mk = [this](TypeKind kind) {
    Type t;
    t.kind = kind;
    return intern(std::move(t));
  };
  void_ = mk(TypeKind::Void);
  bool_ = mk(TypeKind::Bool);
  i32_ = mk(TypeKind::Int32);
  i64_ = mk(TypeKind::Int64);
  f32_ = mk(TypeKind::Float32);
  f64_ = mk(TypeKind::Float64);
  u8_ = mk(TypeKind::UInt8);
  text_ = mk(TypeKind::Text);
  object_ = mk(TypeKind::Object);
}

const Type* TypeInterner::intern(Type t) {
  std::string k = t.key();
  auto it = owned_.find(k);
  if (it != owned_.end()) return it->second.get();
  auto owned = std::make_unique<Type>(std::move(t));
  const Type* ptr = owned.get();
  owned_[std::move(k)] = std::move(owned);
  return ptr;
}

const Type* TypeInterner::class_type(const std::string& qualified_name,
                                     bool has_dex_form) {
  Type t;
  t.kind = TypeKind::Class;
  t.qualified_name = qualified_name;
  t.has_dex_form = has_dex_form;
  const Type* out = intern(std::move(t));
  // B2-3: monotone upgrade — the flag is NOT part of key(), so a
  // re-intern of an existing class returns the shared object; a later
  // resolve that knows the class is a binding class must win over an
  // early one that did not (never downgrades: true only comes from a
  // resolved BindingClass symbol or the post-pass fixup).
  if (has_dex_form) const_cast<Type*>(out)->has_dex_form = true;
  return out;
}

void TypeInterner::mark_dex_form(const std::string& qualified_name) {
  for (auto& kv : owned_) {
    Type* t = kv.second.get();
    if (t->kind != TypeKind::Class) continue;
    if (t->qualified_name == qualified_name ||
        t->generic_name == qualified_name)
      t->has_dex_form = true;
  }
}

const Type* TypeInterner::union_type(const std::string& qualified_name) {
  Type t;
  t.kind = TypeKind::Union;
  t.qualified_name = qualified_name;
  return intern(std::move(t));
}

const Type* TypeInterner::array_of(const Type* elem) {
  Type t;
  t.kind = TypeKind::Array;
  t.element = elem;
  return intern(std::move(t));
}

const Type* TypeInterner::nullable_of(const Type* base) {
  if (base == nullptr) return nullptr;
  if (base->nullable) return base;
  if (base->kind == TypeKind::Void) return base;  // `空?` is just `空`
  Type t = *base;
  t.nullable = true;
  return intern(std::move(t));
}

const Type* TypeInterner::task_of(const Type* result) {
  Type t;
  t.kind = TypeKind::Task;
  t.element = result;
  return intern(std::move(t));
}

const Type* TypeInterner::tuple_of(const std::vector<const Type*>& elems) {
  Type t;
  t.kind = TypeKind::Tuple;
  t.tuple_elems = elems;
  return intern(std::move(t));
}

const Type* TypeInterner::generic_instance(
    const std::string& generic_name, const std::vector<const Type*>& args,
    const std::string& concrete_name, bool has_dex_form) {
  Type t;
  t.kind = TypeKind::Class;
  t.generic_name = generic_name;
  t.generic_args = args;
  t.qualified_name = concrete_name;
  t.has_dex_form = has_dex_form;
  const Type* out = intern(std::move(t));
  // B2-3: monotone upgrade, same as class_type (binding classes are
  // not generic in practice, but the def's kind is passed through).
  if (has_dex_form) const_cast<Type*>(out)->has_dex_form = true;
  return out;
}

const Type* TypeInterner::function_type(
    std::shared_ptr<FunctionSignature> sig) {
  Type t;
  t.kind = TypeKind::Function;
  t.function_sig = std::move(sig);
  return intern(std::move(t));
}

const Type* TypeInterner::builtin_named(const std::string& name) const {
  if (name == "空") return void_;
  if (name == "逻辑型") return bool_;
  if (name == "整数") return i32_;
  if (name == "长整数") return i64_;
  if (name == "单精度") return f32_;
  if (name == "双精度") return f64_;
  if (name == "字节") return u8_;
  if (name == "文本") return text_;
  if (name == "对象") return object_;
  return nullptr;
}

int numeric_rank(const Type* t) {
  if (t == nullptr) return -1;
  switch (t->kind) {
    case TypeKind::UInt8: return 0;
    case TypeKind::Int32: return 1;
    case TypeKind::Int64: return 2;
    case TypeKind::Float32: return 3;
    case TypeKind::Float64: return 4;
    default: return -1;
  }
}

bool is_numeric_conversion(const Type* from, const Type* to) {
  if (from == nullptr || to == nullptr) return false;
  return from->is_numeric() && to->is_numeric();
}

}  // namespace tiedirect
