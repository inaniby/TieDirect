// synth_classes.cpp -- synthetic inner classes + lifecycle overrides
// (stage-3 W3). See synth_classes.h.
//
// Opcode spellings here are this file's own copy (D-INT-30: the
// emitter, verifier and template tables are three independent
// spellings, each checked against the Dalvik bytecode spec):
//   iput 0x59, iput-wide 0x5a, iput-object 0x5b, iput-boolean 0x5c,
//   iput-byte 0x5d, iput-char 0x5e, iput-short 0x5f (all 22c);
//   const/4 0x12 (11n), const-wide/16 0x16 (21s),
//   return 0x0f, return-wide 0x10, return-object 0x11, return-void 0x0e.
// AOSP Dalvik bytecode doc, "Summary of bytecode set", row "52..5f 22c".
#include "backend-dex/synth_classes.h"

#include <algorithm>

#include "backend-dex/ir_to_dalvik.h"
#include "common/lifecycle_table.h"

namespace tiedirect {
namespace {

constexpr uint16_t kOpReturnVoid = 0x0e;
constexpr uint16_t kOpInvokeDirect = 0x70;
constexpr uint16_t kOpInvokeDirectRange = 0x76;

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
constexpr uint32_t kAccStatic = 0x8;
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

std::string dotted_to_binary(const std::string& dotted) {
  std::string out = dotted;
  std::replace(out.begin(), out.end(), '.', '/');
  return out;
}

std::string class_descriptor(const std::string& binary_name) {
  return "L" + binary_name + ";";
}

// IrType -> JVM type descriptor / method descriptor: the shared
// helpers from ir.h (stage-3 W4; the file-local copies were identical
// and are now removed).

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

  // D-INT-56: 活动类字段改写上下文（$code 方法、功能方法与生命周期
  // 覆写内，声明类为活动链的字段引用改写为载体 Activity）。链与载
  // 体二进制名只取字符串副本——skeleton.classes 的 push_back 会使
  // 指针失效（见上），字符串不受影响。无活动类或无载体时两者皆
  // 空，编译器不改写（fail-closed）。
  DexCodeContext activity_ctx;
  {
    std::vector<std::string> chain = activity_chain_classes(ir);
    if (!chain.empty()) {
      for (const CarrierClass& cls : skeleton.classes) {
        const std::string& b = cls.binary_name;
        if (b.size() >= 18 &&
            b.compare(b.size() - 18, 18, "/TieDirectActivity") == 0) {
          activity_ctx.activity_classes = chain;
          activity_ctx.carrier_binary = b;
          break;
        }
      }
    }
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
          CarrierField{f.name, desc, kAccPrivate | kAccFinal, false, 0, {}});
    }
    // <init> placeholder: descriptor = (super-ctor arg types +
    // captured field types)V; code filled by fill_synthetic_methods
    // (needs table indices). 第 3 段 W4：带参父类构造做实——描述符
    // 含父类构造实参类型，ins 寄存器 = this + 父类构造实参 + 捕获
    // 字段（顺序即参数顺序）。
    std::string super_ctor_desc = "(";
    for (const IrType& t : sc.super_ctor_arg_types)
      super_ctor_desc += ir_type_descriptor(t);
    super_ctor_desc += ")V";
    {
      std::string desc = "(";
      std::vector<IrType> all_params;
      for (const IrType& t : sc.super_ctor_arg_types) {
        desc += ir_type_descriptor(t);
        all_params.push_back(t);
      }
      for (const IrField& f : sc.captured_fields) {
        desc += ir_type_descriptor(f.type);
        all_params.push_back(f.type);
      }
      desc += ")V";
      CarrierMethod init;
      init.name = "<init>";
      init.descriptor = desc;
      init.access_flags = kAccPublic | kAccConstructor;
      init.registers_size =
          static_cast<uint16_t>(ins_size_for(all_params));
      init.ins_size = init.registers_size;
      init.outs_size = 1;  // invoke-direct super <init> takes {this}
      init.debug_line = 1;  // 模板自带行（设计 §2.7）
      // 父类 <init> 引用（收集用：build_ref_tables 据此进表；<init>
      // 体由 fill_synthetic_methods 手写，不经 patch_compiled_refs，
      // 故 code_offset 无用，记 0）。
      init.ref_fixups.push_back(DexRefFixup{
          DexRefFixup::Kind::Method, 0,
          class_descriptor(dotted_to_binary(sc.super_name)), "<init>",
          super_ctor_desc, ""});
      cls.methods.push_back(init);
    }
    // Functional method(s): compiled from the IR body (第 3 段 W4;
    // W3 桩体已替换为真 Dalvik 码）。
    for (const IrFunction& fn : sc.methods) {
      std::string desc = ir_signature_descriptor(fn.signature);
      if (desc.empty()) {
        diags.error("TD-D-107",
                    "合成方法签名无 DEX 描述符：" + fn.qualified_name,
                    fn.range);
        return false;
      }
      CompiledMethod compiled =
          compile_ir_to_dalvik(fn, ir, bindings, diags, &activity_ctx);
      if (!compiled.ok) return false;
      CarrierMethod m;
      m.name = fn.signature.name;
      m.descriptor = desc;
      // Interface implementations are public; a class-base override
      // may widen visibility, so public is always legal here (W3).
      m.access_flags = kAccPublic;
      m.registers_size = compiled.registers_size;
      m.ins_size = compiled.ins_size;
      m.outs_size = compiled.outs_size;
      m.debug_line = fn.range.begin.line == 0 ? 1 : fn.range.begin.line;
      m.code = compiled.code;
      m.tries = compiled.tries;
      m.ref_fixups = compiled.ref_fixups;
      m.debug_positions = compiled.debug_positions;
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
    // 第 3 段 W4：生命周期覆写方法体直接编译为载体 Activity 子类
    // 的方法体（不进合成方法；W3 的 return-void 桩体已替换）。
    // D-INT-56：字段改写上下文同 activity_ctx（活动链字段落载体
    // 上），再叠加 D-INT-55 的 super 目标。
    DexCodeContext ctx = activity_ctx;
    ctx.lifecycle_super_binary = activity->super_name;
    CompiledMethod compiled =
        compile_ir_to_dalvik(fn, ir, bindings, diags, &ctx);
    if (!compiled.ok) return false;
    CarrierMethod m;
    m.name = name;
    m.descriptor = lc->descriptor;
    m.access_flags = lc->access == LifecycleAccess::kPublic ? kAccPublic
                                                            : kAccProtected;
    m.registers_size = compiled.registers_size;
    m.ins_size = compiled.ins_size;
    m.outs_size = compiled.outs_size;
    m.debug_line = fn.range.begin.line == 0 ? 1 : fn.range.begin.line;
    m.code = compiled.code;
    m.tries = compiled.tries;
    m.ref_fixups = compiled.ref_fixups;
    m.debug_positions = compiled.debug_positions;
    activity->methods.push_back(m);
  }

  // $Code holders (第 3 段 W4，设计 §3.4): one DEX class per
  // Tiecode class containing @code, named <包>/<类>$Code; each
  // $code$<N> method is static and compiled from the IR body. The
  // holder has no fields and no app logic. Name clash with a
  // binding-table class or a skeleton class is TD-D-121 (same rule
  // as synthetic inner classes; never a silent rename).
  for (const IrCodeHolder& holder : ir.code_holders) {
    std::string binary = synthetic_binary_name(holder.qualified_name);
    if (bindings != nullptr && bindings->find_class(binary) != nullptr) {
      diags.error("TD-D-121",
                  "合成持有类与用户自有类重名：" + binary + "（不静默改名）",
                  holder.range);
      return false;
    }
    for (const CarrierClass& cls : skeleton.classes) {
      if (cls.binary_name == binary) {
        diags.error("TD-D-121",
                    "合成持有类与载体类重名：" + binary + "（不静默改名）",
                    holder.range);
        return false;
      }
    }
    CarrierClass cls;
    cls.binary_name = binary;
    cls.super_name = "java/lang/Object";
    for (const IrFunction& fn : holder.methods) {
      std::string desc = ir_signature_descriptor(fn.signature);
      if (desc.empty()) {
        diags.error("TD-D-107",
                    "合成方法签名无 DEX 描述符：" + fn.qualified_name,
                    fn.range);
        return false;
      }
      CompiledMethod compiled =
          compile_ir_to_dalvik(fn, ir, bindings, diags, &activity_ctx);
      if (!compiled.ok) return false;
      CarrierMethod m;
      m.name = fn.signature.name;
      m.descriptor = desc;
      m.access_flags = kAccPublic | kAccStatic;
      m.registers_size = compiled.registers_size;
      m.ins_size = compiled.ins_size;
      m.outs_size = compiled.outs_size;
      m.debug_line = fn.range.begin.line == 0 ? 1 : fn.range.begin.line;
      m.code = compiled.code;
      m.tries = compiled.tries;
      m.ref_fixups = compiled.ref_fixups;
      m.debug_positions = compiled.debug_positions;
      cls.methods.push_back(m);
    }
    skeleton.classes.push_back(cls);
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
    // 第 3 段 W4：带参父类构造做实（W3 的 TD-D-109 限制已解除）。
    // super <init> 描述符 = (父类构造实参类型)V；<init> 参数顺序
    // 为 [父类构造实参..., 捕获字段...]，寄存器：v0 = this，父类
    // 构造实参自 v1 起（wide 占两格），捕获字段随后。
    // super_ctor_arg_count 与 super_ctor_arg_types 须一致（后者是
    // 描述符/宽度的依据）；不一致是 IR 不一致，报 TD-D-109（不得
    // 按 count 下标空 types 向量——曾段错误）。
    if (sc->super_ctor_arg_count != sc->super_ctor_arg_types.size()) {
      diags.error("TD-D-109",
                  "合成类父类构造实参数量与类型不一致：" +
                      sc->qualified_name,
                  sc->range);
      return false;
    }
    std::string super_ctor_desc = "(";
    for (const IrType& t : sc->super_ctor_arg_types)
      super_ctor_desc += ir_type_descriptor(t);
    super_ctor_desc += ")V";
    std::string super_desc =
        class_descriptor(dotted_to_binary(sc->super_name));
    int super_idx =
        tables.method_index(super_desc, "<init>", super_ctor_desc);
    check_idx(super_idx, super_desc + ".<init>" + super_ctor_desc,
              sc->range);
    if (!ok) return false;
    for (CarrierMethod& m : cls.methods) {
      if (m.name != "<init>") continue;
      std::vector<uint16_t> code;
      // invoke-direct super.<init>(super-ctor args...).
      // 实参寄存器：v0 = this，父类构造实参自 v1 起（wide 占两格），
      // 连续排列。≤5 个实参用 35c（unit2 列前 4 个寄存器，第 5 个
      // 进 unit0 的 G 半字节）；多于 5 个用 invoke-direct/range
      // （unit0 的 A = 实参寄存器总数，unit2 = 首寄存器 v0）。
      std::vector<int> arg_regs;
      arg_regs.push_back(0);  // this
      int reg = 1;
      for (size_t i = 0; i < sc->super_ctor_arg_count; ++i) {
        arg_regs.push_back(reg);
        reg += ir_type_width(sc->super_ctor_arg_types[i]);
      }
      int arg_reg_count = reg;  // v0 起的实参寄存器总数
      size_t total_args = arg_regs.size();
      if (total_args <= 5) {
        int reg_g = total_args == 5 ? arg_regs[4] : 0;
        code.push_back(invoke_unit0(kOpInvokeDirect,
                                    static_cast<int>(total_args), reg_g));
        code.push_back(static_cast<uint16_t>(super_idx));
        uint16_t unit2 = 0;
        if (total_args > 0)
          unit2 = static_cast<uint16_t>(unit2 | (arg_regs[0] & 0xF));
        if (total_args > 1)
          unit2 = static_cast<uint16_t>(unit2 | ((arg_regs[1] & 0xF) << 4));
        if (total_args > 2)
          unit2 = static_cast<uint16_t>(unit2 | ((arg_regs[2] & 0xF) << 8));
        if (total_args > 3)
          unit2 = static_cast<uint16_t>(unit2 | ((arg_regs[3] & 0xF) << 12));
        code.push_back(unit2);
      } else {
        // invoke-direct/range (0x76, 3rc).
        code.push_back(static_cast<uint16_t>(
            kOpInvokeDirectRange | (arg_reg_count << 8)));
        code.push_back(static_cast<uint16_t>(super_idx));
        code.push_back(0x0000);  // 首寄存器 v0
      }
      // iput per captured field, in ctor-param order (registers:
      // v0 = this, super-ctor args then captured params, wide params
      // take two).
      reg = 1;
      for (size_t i = 0; i < sc->super_ctor_arg_count; ++i)
        reg += ir_type_width(sc->super_ctor_arg_types[i]);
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
