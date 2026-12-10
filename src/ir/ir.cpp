// ir.cpp -- IR value/type definitions and sema -> IR conversions.
#include "ir.h"

#include <algorithm>  // std::replace

namespace tiedirect {

bool IrType::operator==(const IrType& other) const {
  if (kind != other.kind || nullable != other.nullable ||
      qualified_name != other.qualified_name)
    return false;
  if (element == nullptr && other.element == nullptr) return true;
  if (element == nullptr || other.element == nullptr) return false;
  return *element == *other.element;
}

std::string IrType::to_string() const {
  std::string base;
  switch (kind) {
    case IrTypeKind::Void: base = "空"; break;
    case IrTypeKind::Bool: base = "逻辑型"; break;
    case IrTypeKind::I8: base = "i8"; break;
    case IrTypeKind::I16: base = "i16"; break;
    case IrTypeKind::I32: base = "整数"; break;
    case IrTypeKind::I64: base = "长整数"; break;
    case IrTypeKind::U8: base = "字节"; break;
    case IrTypeKind::U16: base = "u16"; break;
    case IrTypeKind::U32: base = "u32"; break;
    case IrTypeKind::U64: base = "u64"; break;
    case IrTypeKind::F32: base = "单精度"; break;
    case IrTypeKind::F64: base = "双精度"; break;
    case IrTypeKind::Text: base = "文本"; break;
    case IrTypeKind::Object: base = "对象"; break;
    case IrTypeKind::Class: base = qualified_name; break;
    case IrTypeKind::Array:
      base = element != nullptr ? element->to_string() + "[]" : "对象[]";
      break;
    case IrTypeKind::Task:
      base = element != nullptr ? "任务<" + element->to_string() + ">"
                                : "任务";
      break;
    case IrTypeKind::Ptr: base = "ptr"; break;
  }
  if (nullable) base += "?";
  return base;
}

std::string IrType::ir_name() const {
  switch (kind) {
    case IrTypeKind::Void: return "void";
    case IrTypeKind::Bool: return "bool";
    case IrTypeKind::I8: return "i8";
    case IrTypeKind::I16: return "i16";
    case IrTypeKind::I32: return "i32";
    case IrTypeKind::I64: return "i64";
    case IrTypeKind::U8: return "u8";
    case IrTypeKind::U16: return "u16";
    case IrTypeKind::U32: return "u32";
    case IrTypeKind::U64: return "u64";
    case IrTypeKind::F32: return "f32";
    case IrTypeKind::F64: return "f64";
    case IrTypeKind::Text: return "text";
    case IrTypeKind::Object: return "object";
    case IrTypeKind::Class: return qualified_name;
    case IrTypeKind::Array:
      return element != nullptr ? element->ir_name() + "[]" : "object[]";
    case IrTypeKind::Task: return "task";
    case IrTypeKind::Ptr: return "ptr";
  }
  return "void";
}

std::string IrSignature::to_string() const {
  std::string out = "(";
  if (has_this) {
    out += "this: ";
    out += this_type.to_string();
    if (!params.empty()) out += ", ";
  }
  for (size_t i = 0; i < params.size(); ++i) {
    if (i != 0) out += ", ";
    out += params[i].to_string();
  }
  out += ") -> ";
  out += return_type.to_string();
  return out;
}

std::string IrValue::to_string() const {
  switch (kind) {
    case Kind::None: return "_";
    case Kind::Temp: return "%t" + std::to_string(id);
    case Kind::ConstInt: return std::to_string(int_value);
    case Kind::ConstFloat: return std::to_string(float_value);
    case Kind::ConstBool: return bool_value ? "真" : "假";
    case Kind::ConstNull: return "空";
    case Kind::StringLit: return "\"#" + std::to_string(id) + "\"";
    case Kind::GlobalRef: return "@" + name;
    case Kind::Param: return "param" + std::to_string(id);
    case Kind::Slot: return "slot" + std::to_string(id);
  }
  return "_";
}

bool ir_op_is_terminator(IrOp op) {
  return op == IrOp::Jump || op == IrOp::Branch || op == IrOp::Return ||
         op == IrOp::Unreachable || op == IrOp::Throw || op == IrOp::Suspend;
}

const char* ir_op_name(IrOp op) {
  switch (op) {
    case IrOp::Nop: return "nop";
    case IrOp::ConstInt: return "const_int";
    case IrOp::ConstString: return "const_string";
    case IrOp::Copy: return "copy";
    case IrOp::Add: return "add";
    case IrOp::Sub: return "sub";
    case IrOp::Mul: return "mul";
    case IrOp::Div: return "div";
    case IrOp::Mod: return "mod";
    case IrOp::Neg: return "neg";
    case IrOp::Not: return "not";
    case IrOp::And: return "and";
    case IrOp::Or: return "or";
    case IrOp::Xor: return "xor";
    case IrOp::Shl: return "shl";
    case IrOp::Shr: return "shr";
    case IrOp::ShrU: return "shru";
    case IrOp::BitAnd: return "bitand";
    case IrOp::BitOr: return "bitor";
    case IrOp::Eq: return "eq";
    case IrOp::Ne: return "ne";
    case IrOp::Lt: return "lt";
    case IrOp::Le: return "le";
    case IrOp::Gt: return "gt";
    case IrOp::Ge: return "ge";
    case IrOp::Conv: return "conv";
    case IrOp::Bitcast: return "bitcast";
    case IrOp::IsInstance: return "is_instance";
    case IrOp::LoadField: return "load_field";
    case IrOp::StoreField: return "store_field";
    case IrOp::LoadLocal: return "load_local";
    case IrOp::StoreLocal: return "store_local";
    case IrOp::LoadStatic: return "load_static";
    case IrOp::StoreStatic: return "store_static";
    case IrOp::LoadElem: return "load_elem";
    case IrOp::StoreElem: return "store_elem";
    case IrOp::ArrayLen: return "array_len";
    case IrOp::Alloc: return "alloc";
    case IrOp::NewArray: return "new_array";
    case IrOp::Call: return "call";
    case IrOp::CallVirtual: return "call_virt";
    case IrOp::CallBuiltin: return "call_builtin";
    case IrOp::CallBinding: return "call_binding";
    case IrOp::CallNative: return "call_native";
    case IrOp::Jump: return "jump";
    case IrOp::Branch: return "branch";
    case IrOp::Return: return "return";
    case IrOp::Unreachable: return "unreachable";
    case IrOp::CheckNull: return "check_null";
    case IrOp::CheckBounds: return "check_bounds";
    case IrOp::CheckCast: return "check_cast";
    case IrOp::Box: return "box";
    case IrOp::Unbox: return "unbox";
    case IrOp::Throw: return "throw";
    case IrOp::MoveException: return "move_exception";
    case IrOp::CallSuper: return "call_super";
    case IrOp::SynthNew: return "synth_new";
    case IrOp::CallCode: return "call_code";
    case IrOp::LoadClass: return "load_class";
    case IrOp::Suspend: return "suspend";
  }
  return "nop";
}

IrType ir_type_from(const Type* t) {
  IrType out;
  if (t == nullptr) return out;  // void
  out.nullable = t->nullable;
  switch (t->kind) {
    case TypeKind::Void: out.kind = IrTypeKind::Void; break;
    case TypeKind::Bool: out.kind = IrTypeKind::Bool; break;
    case TypeKind::Int8: out.kind = IrTypeKind::I8; break;
    case TypeKind::Int16: out.kind = IrTypeKind::I16; break;
    case TypeKind::Int32: out.kind = IrTypeKind::I32; break;
    case TypeKind::Int64: out.kind = IrTypeKind::I64; break;
    case TypeKind::UInt8: out.kind = IrTypeKind::U8; break;
    case TypeKind::UInt16: out.kind = IrTypeKind::U16; break;
    case TypeKind::UInt32: out.kind = IrTypeKind::U32; break;
    case TypeKind::UInt64: out.kind = IrTypeKind::U64; break;
    case TypeKind::Float32: out.kind = IrTypeKind::F32; break;
    case TypeKind::Float64: out.kind = IrTypeKind::F64; break;
    case TypeKind::Text: out.kind = IrTypeKind::Text; break;
    case TypeKind::Object: out.kind = IrTypeKind::Object; break;
    case TypeKind::Class:
      out.kind = IrTypeKind::Class;
      out.qualified_name = t->qualified_name;
      // B2-3: the DEX-form flag rides the sema Type (written when
      // sema resolved the class symbol; fixed up after the annotation
      // pass). Always resolved here — never nullopt.
      out.has_dex_form = t->has_dex_form;
      break;
    case TypeKind::Union: {
      // 联合值以槽位类型（最大成员的 IR 类型）存放；槽位类型由
      // sema 布局遍写回 union_slot_type，可空性沿用联合本身。
      // 未写回（不应发生：布局遍在 HIR 之前）时退为 Object，
      // 交校验器报错而非崩溃。
      const Type* slot = t->union_slot_type;
      if (slot != nullptr) {
        IrType s = ir_type_from(slot);
        s.nullable = t->nullable;
        return s;
      }
      out.kind = IrTypeKind::Object;
      break;
    }
    case TypeKind::Array:
      out.kind = IrTypeKind::Array;
      if (t->element != nullptr)
        out.element = std::make_shared<IrType>(ir_type_from(t->element));
      break;
    case TypeKind::Task:
      out.kind = IrTypeKind::Task;
      if (t->element != nullptr)
        out.element = std::make_shared<IrType>(ir_type_from(t->element));
      break;
    case TypeKind::Tuple:
      // Tuples never reach IR (HIR consumes them); map to object so a
      // stray tuple degrades to a type error in verify_ir, not a crash.
      out.kind = IrTypeKind::Object;
      break;
    case TypeKind::Function:
      // Function values do not exist in stage 1; use an opaque pointer.
      out.kind = IrTypeKind::Ptr;
      break;
  }
  return out;
}

IrSignature ir_signature_from(const FunctionSignature& sig) {
  IrSignature out;
  out.return_type = ir_type_from(sig.return_type);
  for (const ParamSig& p : sig.params) out.params.push_back(ir_type_from(p.type));
  out.has_this = sig.has_this;
  if (sig.this_type != nullptr) out.this_type = ir_type_from(sig.this_type);
  out.is_static = sig.is_static;
  out.name = sig.name;
  out.qualified_name = sig.qualified_name;
  return out;
}

std::string ir_type_descriptor(const IrType& t) {
  switch (t.kind) {
    case IrTypeKind::Void: return "V";
    case IrTypeKind::Bool: return "Z";
    case IrTypeKind::I8:
    case IrTypeKind::U8: return "B";
    case IrTypeKind::I16:
    case IrTypeKind::U16: return "S";
    case IrTypeKind::I32:
    case IrTypeKind::U32: return "I";
    case IrTypeKind::I64:
    case IrTypeKind::U64: return "J";
    case IrTypeKind::F32: return "F";
    case IrTypeKind::F64: return "D";
    case IrTypeKind::Text: return "Ljava/lang/String;";
    case IrTypeKind::Object: return "Ljava/lang/Object;";
    case IrTypeKind::Class: {
      std::string binary = t.qualified_name;
      std::replace(binary.begin(), binary.end(), '.', '/');
      return "L" + binary + ";";
    }
    case IrTypeKind::Array:
      if (t.element == nullptr) return "";
      return "[" + ir_type_descriptor(*t.element);
    case IrTypeKind::Task:
    case IrTypeKind::Ptr: return "";
  }
  return "";
}

// D-INT-102: carrier-field descriptor (see ir.h). A 任务<…> value is a
// native handle, so its carrier field is a J; ir_type_descriptor(Task)
// stays "" (Task has no general DEX form: synthetic-class capture still
// errors TD-D-107, $code Task-field access still errors).
// B2-3 (S4-B2-3 (a)): the D-INT-110 qualified-name branch
// ("结绳.安卓.任务组" -> J) is replaced by the general rule, driven
// by the IrType DEX-form flag (written by sema when it resolved the
// class symbol): a Class with DEX form (a @指代类 binding class) keeps
// its L descriptor; a pure-native class (stdlib 任务组/权限结果/触摸
// 结果/广播结果, user classes — no DEX class_def) holds the native
// object pointer as J (8 bytes, type_size_bytes(Class) == 8; 创建
// lowers to IrOp::Alloc via td_alloc; the runtime group API takes
// void* keyed by that pointer). An unresolved flag (nullopt — the type
// was built directly, bypassing ir_type_from) returns "" (fail-closed:
// verify_ir rejects it with TD-I-105 before the backend runs, and the
// carrier materialization skips empty descriptors rather than emitting
// a dangling L).
std::string ir_carrier_field_descriptor(const IrType& t) {
  if (t.kind == IrTypeKind::Task) return "J";
  if (t.kind == IrTypeKind::Class) {
    if (!t.has_dex_form.has_value()) return "";
    if (!*t.has_dex_form) return "J";
  }
  return ir_type_descriptor(t);
}

std::string ir_signature_descriptor(const IrSignature& sig) {
  std::string out = "(";
  for (const IrType& p : sig.params) {
    std::string d = ir_type_descriptor(p);
    if (d.empty()) return "";
    out += d;
  }
  out += ")";
  std::string ret = ir_type_descriptor(sig.return_type);
  if (ret.empty()) return "";
  out += ret;
  return out;
}

}  // namespace tiedirect
