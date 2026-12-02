// synth_classes.cpp -- synthetic inner classes + lifecycle overrides
// (stage-3 W3). See synth_classes.h.
//
// Opcode spellings here are this file's own copy (D-INT-30: the
// emitter, verifier and template tables are three independent
// spellings, each checked against the Dalvik bytecode spec):
//   iput 0x59, iput-wide 0x5a, iput-object 0x5b, iput-boolean 0x5c,
//   iput-byte 0x5d, iput-char 0x5e, iput-short 0x5f (all 22c);
//   const/4 0x12 (11n), const-wide/16 0x17 (21s),
//   return 0x0f, return-wide 0x10, return-object 0x11, return-void 0x0e.
// AOSP Dalvik bytecode doc, "Summary of bytecode set", row "52..5f 22c".
#include "backend-dex/synth_classes.h"

#include <algorithm>

#include "common/lifecycle_table.h"

namespace tiedirect {
namespace {

constexpr uint16_t kOpReturnVoid = 0x0e;
constexpr uint16_t kOpReturn = 0x0f;
constexpr uint16_t kOpReturnWide = 0x10;
constexpr uint16_t kOpReturnObject = 0x11;
constexpr uint16_t kOpConst4 = 0x12;
constexpr uint16_t kOpConstWide16 = 0x17;
constexpr uint16_t kOpInvokeDirect = 0x70;

constexpr uint16_t kOpIput = 0x59;
constexpr uint16_t kOpIputWide = 0x5a;
constexpr uint16_t kOpIputObject = 0x5b;
constexpr uint16_t kOpIputBoolean = 0x5c;
constexpr uint16_t kOpIputByte = 0x5d;
constexpr uint16_t kOpIputShort = 0x5f;

constexpr uint32_t kAccPublic = 0x1;
constexpr uint32_t kAccPrivate = 0x2;
constexpr uint32_t kAccFinal = 0x10;
constexpr uint32_t kAccProtected = 0x4;
constexpr uint32_t kAccConstructor = 0x10000;

// 35c invoke: unit0 = opcode | (G << 8) | (A << 12); unit2 holds the
// first four argument registers (C-13 half-byte rule, D-INT-38).
uint16_t invoke_unit0(uint16_t opcode, int arg_count, int reg_g) {
  return static_cast<uint16_t>(opcode | (reg_g << 8) | (arg_count << 12));
}
// 22c instance field access: unit0 = opcode | (A << 8) | (B << 12),
// A = value register, B = object register.
uint16_t field22c_unit0(uint16_t opcode, int reg_a, int reg_b) {
  return static_cast<uint16_t>(opcode | (reg_a << 8) | (reg_b << 12));
}
// 11n const/4: unit0 = opcode | (A << 8) | (literal << 12).
uint16_t const4_unit(int reg_a, int literal) {
  return static_cast<uint16_t>(kOpConst4 | (reg_a << 8) | (literal << 12));
}
// 11x return with register A.
uint16_t reg11x(uint16_t opcode, int reg_a) {
  return static_cast<uint16_t>(opcode | (reg_a << 8));
}

std::string dotted_to_binary(const std::string& dotted) {
  std::string out = dotted;
  std::replace(out.begin(), out.end(), '.', '/');
  return out;
}

std::string class_descriptor(const std::string& binary_name) {
  return "L" + binary_name + ";";
}

// IrType -> JVM type descriptor. "" when the type has no DEX form
// (Task / Ptr: Tiecode-only, never a @code capture in W3).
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
    case IrTypeKind::Class:
      return class_descriptor(dotted_to_binary(t.qualified_name));
    case IrTypeKind::Array:
      if (t.element == nullptr) return "";
      return "[" + ir_type_descriptor(*t.element);
    case IrTypeKind::Task:
    case IrTypeKind::Ptr: return "";
  }
  return "";
}

// Register width of a value (wide types occupy a register pair).
int ir_type_width(const IrType& t) {
  switch (t.kind) {
    case IrTypeKind::I64:
    case IrTypeKind::U64:
    case IrTypeKind::F64: return 2;
    default: return 1;
  }
}

// ins_size (incl. this) for a method whose parameter types are params.
int ins_size_for(const std::vector<IrType>& params) {
  int n = 1;  // this
  for (const IrType& p : params) n += ir_type_width(p);
  return n;
}

// JVM method descriptor from an IR signature (params exclude this).
// "" when any type has no DEX form.
std::string signature_descriptor(const IrSignature& sig) {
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

// iput opcode for a field type (Dalvik spec, 52..5f row).
uint16_t iput_opcode(const IrType& t) {
  switch (t.kind) {
    case IrTypeKind::I64:
    case IrTypeKind::U64:
    case IrTypeKind::F64: return kOpIputWide;
    case IrTypeKind::Text:
    case IrTypeKind::Object:
    case IrTypeKind::Class:
    case IrTypeKind::Array:
    case IrTypeKind::Task:
    case IrTypeKind::Ptr: return kOpIputObject;
    case IrTypeKind::Bool: return kOpIputBoolean;
    case IrTypeKind::I8:
    case IrTypeKind::U8: return kOpIputByte;
    case IrTypeKind::I16:
    case IrTypeKind::U16: return kOpIputShort;
    default: return kOpIput;  // I32 / U32 / F32 (int-sized)
  }
}

// Stub body minimum registers: a wide return (const-wide/16) needs a
// register pair; otherwise v0 (this) suffices.
int stub_min_registers(const IrType& ret) {
  switch (ret.kind) {
    case IrTypeKind::I64:
    case IrTypeKind::U64:
    case IrTypeKind::F64: return 2;
    default: return 1;
  }
}

// Stub return code for a return type: a valid zero/null return.
// Wide returns need a register pair (const-wide/16 v0 + return-wide).
std::vector<uint16_t> stub_return_code(const IrType& ret) {
  switch (ret.kind) {
    case IrTypeKind::Void:
      return {kOpReturnVoid};
    case IrTypeKind::I64:
    case IrTypeKind::U64:
    case IrTypeKind::F64:
      return {static_cast<uint16_t>(kOpConstWide16 | (0 << 8)), 0x0000,
              reg11x(kOpReturnWide, 0)};
    case IrTypeKind::Text:
    case IrTypeKind::Object:
    case IrTypeKind::Class:
    case IrTypeKind::Array:
    case IrTypeKind::Task:
    case IrTypeKind::Ptr:
      return {const4_unit(0, 0), reg11x(kOpReturnObject, 0)};
    default:
      return {const4_unit(0, 0), reg11x(kOpReturn, 0)};
  }
}

const IrSyntheticClass* find_synthetic(const IrModule& ir,
                                       const std::string& binary_name) {
  for (const IrSyntheticClass& sc : ir.synthetic_classes)
    if (synthetic_binary_name(sc.qualified_name) == binary_name) return &sc;
  return nullptr;
}

}  // namespace

std::string synthetic_binary_name(const std::string& qualified_name) {
  return dotted_to_binary(qualified_name);
}

bool attach_synthetic_classes(const IrModule& ir, CarrierSet& skeleton,
                              const BindingTable* bindings,
                              Diagnostics& diags) {
  // Lifecycle overrides go to the TieDirectActivity carrier (the app
  // entry / class-loader host). A program with only synthetic classes
  // still gets the Activity (needs_activity, W3). The Activity is
  // looked up AFTER the synthetic classes are appended: push_back may
  // reallocate skeleton.classes, invalidating an earlier pointer.
  bool has_lifecycle = false;
  for (const IrFunction& fn : ir.functions)
    if (fn.is_lifecycle_override) {
      has_lifecycle = true;
      break;
    }

  for (const IrSyntheticClass& sc : ir.synthetic_classes) {
    std::string binary = synthetic_binary_name(sc.qualified_name);
    // TD-D-121: name conflict with a binding-table class (a user
    // Java-side class whose binary name contains '$') or with a class
    // already in the skeleton.
    if (bindings != nullptr && bindings->find_class(binary) != nullptr) {
      diags.error("TD-D-121",
                  "合成内部类与用户自有类重名：" + binary +
                      "（不静默改名）",
                  sc.range);
      return false;
    }
    for (const CarrierClass& cls : skeleton.classes) {
      if (cls.binary_name == binary) {
        diags.error("TD-D-121",
                    "合成内部类与载体类重名：" + binary + "（不静默改名）",
                    sc.range);
        return false;
      }
    }
    CarrierClass cls;
    cls.binary_name = binary;
    cls.super_name = dotted_to_binary(sc.super_name);
    for (const std::string& iface : sc.interfaces)
      cls.interfaces.push_back(dotted_to_binary(iface));
    for (const IrField& f : sc.captured_fields) {
      std::string desc = ir_type_descriptor(f.type);
      if (desc.empty()) {
        diags.error("TD-D-107",
                    "合成字段类型无 DEX 描述符： " + binary + "." + f.name,
                    sc.range);
        return false;
      }
      cls.fields.push_back(
          CarrierField{f.name, desc, kAccPrivate | kAccFinal});
    }
    // <init> placeholder: descriptor from captured fields, code filled
    // by fill_synthetic_methods (needs table indices).
    {
      std::string desc = "(";
      std::vector<IrType> cap_types;
      for (const IrField& f : sc.captured_fields) {
        desc += ir_type_descriptor(f.type);
        cap_types.push_back(f.type);
      }
      desc += ")V";
      CarrierMethod init;
      init.name = "<init>";
      init.descriptor = desc;
      init.access_flags = kAccPublic | kAccConstructor;
      init.registers_size =
          static_cast<uint16_t>(ins_size_for(cap_types));
      init.ins_size = init.registers_size;
      init.outs_size = 1;  // invoke-direct super <init> takes {this}
      init.debug_line = 1;  // 模板自带行（设计 §2.7）
      cls.methods.push_back(init);
    }
    // Functional method(s): complete stub (no table references).
    for (const IrFunction& fn : sc.methods) {
      std::string desc = signature_descriptor(fn.signature);
      if (desc.empty()) {
        diags.error("TD-D-107",
                    "合成方法签名无 DEX 描述符：" + fn.qualified_name,
                    fn.range);
        return false;
      }
      CarrierMethod m;
      m.name = fn.signature.name;
      m.descriptor = desc;
      // Interface implementations are public; a class-base override
      // may widen visibility, so public is always legal here (W3).
      m.access_flags = kAccPublic;
      m.registers_size = static_cast<uint16_t>(std::max(
          ins_size_for(fn.signature.params),
          stub_min_registers(fn.signature.return_type)));
      m.ins_size =
          static_cast<uint16_t>(ins_size_for(fn.signature.params));
      m.outs_size = 0;
      m.debug_line = fn.range.begin.line == 0 ? 1 : fn.range.begin.line;
      m.code = stub_return_code(fn.signature.return_type);
      cls.methods.push_back(m);
    }
    skeleton.classes.push_back(cls);
  }

  // Lifecycle overrides: same-named methods on TieDirectActivity.
  CarrierClass* activity = nullptr;
  for (CarrierClass& cls : skeleton.classes) {
    const std::string& b = cls.binary_name;
    if (b.size() >= 18 &&
        b.compare(b.size() - 18, 18, "/TieDirectActivity") == 0) {
      activity = &cls;
      break;
    }
  }
  if (has_lifecycle && activity == nullptr) {
    diags.error("TD-D-109",
                "生命周期覆写无载体 Activity（needs_activity 应已建活动类）",
                SourceRange{});
    return false;
  }
  for (const IrFunction& fn : ir.functions) {
    if (!fn.is_lifecycle_override) continue;
    // The method name is the last '.' segment of the qualified name.
    std::string name = fn.qualified_name;
    size_t dot = name.rfind('.');
    if (dot != std::string::npos) name = name.substr(dot + 1);
    const LifecycleMethodInfo* lc = find_lifecycle_method(name);
    if (lc == nullptr) {
      // Sema already proved the name is one of the 13 (TD-F-511).
      diags.error("TD-I-102",
                  "生命周期覆写不在清单内（Sema 应已报错）：" + name,
                  fn.range);
      return false;
    }
    CarrierMethod m;
    m.name = name;
    m.descriptor = lc->descriptor;
    m.access_flags = lc->access == LifecycleAccess::kPublic ? kAccPublic
                                                            : kAccProtected;
    m.registers_size =
        static_cast<uint16_t>(ins_size_for(fn.signature.params));
    m.ins_size = m.registers_size;
    m.outs_size = 0;
    m.debug_line = fn.range.begin.line == 0 ? 1 : fn.range.begin.line;
    // Stub body (return-void; the 13 lifecycle methods all return
    // void). The real body lowering is W4's synthetic-method work.
    m.code = {kOpReturnVoid};
    activity->methods.push_back(m);
  }
  return true;
}

bool fill_synthetic_methods(CarrierSet& skeleton, const IrModule& ir,
                            const DexRefTables& tables, Diagnostics& diags) {
  bool ok = true;
  auto check_idx = [&](int idx, const std::string& what,
                       const SourceRange& range) {
    if (idx < 0) {
      diags.error("TD-D-109", "合成类模板生成失败：找不到引用 " + what,
                  range);
      ok = false;
    }
  };
  for (CarrierClass& cls : skeleton.classes) {
    const IrSyntheticClass* sc = find_synthetic(ir, cls.binary_name);
    if (sc == nullptr) continue;
    // 带参父类构造（W3 限制）：<init> 模板只调无参 super <init>；实
    // 参由 W4 的构造器决议接手。带参时报 TD-D-109（引用缺失：带参父
    // 类构造器在 W3 无决议）。
    if (sc->super_ctor_arg_count > 0) {
      diags.error("TD-D-109",
                  "合成内部类父类构造带参暂不支持（W4）： " + cls.binary_name,
                  sc->range);
      return false;
    }
    std::string super_desc =
        class_descriptor(dotted_to_binary(sc->super_name));
    int super_idx = tables.method_index(super_desc, "<init>", "()V");
    check_idx(super_idx, super_desc + ".<init>()V", sc->range);
    if (!ok) return false;
    for (CarrierMethod& m : cls.methods) {
      if (m.name != "<init>") continue;
      std::vector<uint16_t> code;
      // invoke-direct {v0}, super.<init>()V.
      code.push_back(invoke_unit0(kOpInvokeDirect, 1, 0));
      code.push_back(static_cast<uint16_t>(super_idx));
      code.push_back(0x0000);
      // iput per captured field, in ctor-param order (registers:
      // v0 = this, captured params follow, wide params take two).
      int reg = 1;
      for (size_t i = 0; i < sc->captured_fields.size(); ++i) {
        const IrField& f = sc->captured_fields[i];
        int field_idx = tables.field_index(
            class_descriptor(cls.binary_name), f.name,
            ir_type_descriptor(f.type));
        check_idx(field_idx,
                  class_descriptor(cls.binary_name) + "." + f.name,
                  sc->range);
        if (!ok) return false;
        code.push_back(field22c_unit0(iput_opcode(f.type), reg, 0));
        code.push_back(static_cast<uint16_t>(field_idx));
        reg += ir_type_width(f.type);
      }
      code.push_back(kOpReturnVoid);
      m.code = code;
    }
  }
  return ok;
}

}  // namespace tiedirect
