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
#include "common/carrier_kind.h"  // D-INT-80：CarrierKind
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

// D-INT-74: 活动链类 -> 载体类的类型描述符重映射。包围实例经
// __capref_<N> 捕获（D-INT-65 按引用捕获），在运行期是载体
// Activity 对象；但语义层给的类型是 Tiecode 源码活动类（DEX 里
// 无 class_def），描述符写成 L示例/...; 后，ART 校验匿名类 run()
// 时无法对未解析类型证 assignability（iget
// TieDirectActivity.计数 的对象类型未解析），类/方法被拒、+10
// 落不到计数字段（V17 探针 2 = 0）。与 D-INT-56 的字段声明类改
// 写同理：捕获字段类型与构造器形参里的活动链类一律改写为载体二
// 进制名。$code 方法签名不改写（native JNI 描述符须与之匹配，
// 字符串表由 IR builder 填充、不知载体；$code 传 Tiecode 类型
// 值给载体类型构造器形参时，ART 对未解析类型无法证伪即放行、
// 运行期实查）。非活动链类原样返回；无载体上下文时不改写
// （fail-closed）。
// B2-4 (S4-B2-4 (a))：纯原生类（IrType 标志为 false）与 Task 种
// 同款处理——返 ""，由调用点报 TD-D-107（"合成字段类型无 DEX
// 描述符"），不发悬空引用。J 在此路行不通：捕获字段由 DEX 代码
// 以对象操作码（iput-object，ir_type_width(Class) == 1）读写，
// J 描述符配对象操作码即 ART VerifyError；J opaque 路径须 is_wide
// 与寄存器分配联动（D-76 同款量级），是另立设计。捕获的纯原生值
// 本就是 $code 状态交待的开放问题（2026-12-03 备忘，D-B2-2）。
// 未决议标志（nullopt）同样 fail-closed。
std::string carrier_type_descriptor(const IrType& t,
                                    const DexCodeContext& ctx) {
  if (t.kind == IrTypeKind::Class && !ctx.carrier_binary.empty()) {
    for (const std::string& a : ctx.activity_classes)
      if (a == t.qualified_name) return "L" + ctx.carrier_binary + ";";
  }
  if (t.kind == IrTypeKind::Class && t.has_dex_form != true) return "";
  return ir_type_descriptor(t);
}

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
                              Diagnostics& diags,
                              CarrierKind carrier_kind) {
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
      // D-INT-74: 捕获字段类型走载体重映射（__capref_<N> 是载体
      // Activity 对象，不得写成无 class_def 的 Tiecode 源码类）。
      std::string desc = carrier_type_descriptor(f.type, activity_ctx);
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
      super_ctor_desc += carrier_type_descriptor(t, activity_ctx);
    super_ctor_desc += ")V";
    {
      std::string desc = "(";
      std::vector<IrType> all_params;
      for (const IrType& t : sc.super_ctor_arg_types) {
        desc += carrier_type_descriptor(t, activity_ctx);
        all_params.push_back(t);
      }
      for (const IrField& f : sc.captured_fields) {
        desc += carrier_type_descriptor(f.type, activity_ctx);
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
      // 父类 <init> 引用（收集用：build_ref_tables 据此进表；D-INT-63：
      // <init> 体亦走 fixup，fill_synthetic_methods 把 code_offset
      // 指到引用所在的码元，patch_carrier_refs 按表回填，故此处记 0）。
      init.ref_fixups.push_back(DexRefFixup{
          DexRefFixup::Kind::Method, 0,
          class_descriptor(dotted_to_binary(sc.super_name)), "<init>",
          super_ctor_desc, ""});
      cls.methods.push_back(init);
    }
    // Functional method(s): compiled from the IR body (第 3 段 W4;
    // W3 桩体已替换为真 Dalvik 码）。
    for (const IrFunction& fn : sc.methods) {
      // D-INT-74: 功能方法签名不改写（接口方法签名须与接口一致；
      // run() 本无类参数）。捕获字段与构造器形参的改写见上。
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
    // D-INT-80: Activity 模式下 onCreate/onStart/onDestroy 的用户
    // 体改名 "<名>$td"（包装体调用），体内对同名方法的 super 调用
    // 须一并去掉：invoke-super 要求调用方与目标同名同 proto（校验
    // 项 66，ART 本身亦然），而 onCreate$td 并不覆写 onCreate——
    // 留着会产出 ART 拒载的 DEX。包装体已在用户体之前恰好调一次
    // super.<名>，故去掉是语义保持的。在编译前从函数副本的 IR 里
    // 删 void CallSuper（只删 symbol == <名> 的；其余 super 调用
    // 保留；块 id 与 try 区不受影响）。
    // S4-CF-N3：原生模式下仅 onCreate 改名（设计稿 §3.3）——原生
    // onCreate 包装体（CF-1a）同样恰好调一次 super.onCreate，
    // 用户体若再调会重注册 takeSurface(this)、抵消修复，故同样
    // 剥离；onStart/onDestroy 在原生模式下不动（无包装体，改名
    // 即丢用户体，设计稿 §10 风险 3）。
    const IrFunction* fn_to_compile = &fn;
    IrFunction stripped;
    bool renamed = (carrier_kind == CarrierKind::kActivity &&
                    (name == "onCreate" || name == "onStart" ||
                     name == "onDestroy")) ||
                   (carrier_kind == CarrierKind::kNative &&
                    name == "onCreate");
    if (renamed) {
      stripped = fn;
      for (IrBasicBlock& bb : stripped.blocks) {
        bb.instructions.erase(
            std::remove_if(bb.instructions.begin(), bb.instructions.end(),
                           [&](const IrInstruction& inst) {
                             return inst.op == IrOp::CallSuper &&
                                    inst.symbol == name &&
                                    !inst.result.has_value();
                           }),
            bb.instructions.end());
      }
      fn_to_compile = &stripped;
    }
    CompiledMethod compiled =
        compile_ir_to_dalvik(*fn_to_compile, ir, bindings, diags, &ctx);
    if (!compiled.ok) return false;
    CarrierMethod m;
    // D-INT-80：Activity 模式下 onCreate/onStart/onDestroy 由
    // build_carriers 生成包装体（同名覆写），用户体须改名
    // "<名>$td" 供包装体调用；其余生命周期覆写（onResume 等）无
    // 包装体，直接同名覆写。D-INT-55 的 super 目标仍取
    // activity->super_name（Activity 模式下自动为 android/app/Activity）。
    // S4-CF-N3：原生模式下仅 onCreate 同款（包装体见
    // build_native_on_create）；onStart/onDestroy 仍直接同名覆写。
    if (renamed)
      m.name = name + "$td";
    else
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
      // D-INT-74: $code 方法签名不改写（包围形参仍为 Tiecode
      // 类）。native 侧 JNI 查表描述符由 IR 签名生成，字符串表由
      // IR builder 填充（不知载体），改写后 native 侧查不到新描
      // 述符串。$code$N 调构造器时传 Tiecode 类型值给载体类型形
      // 参——ART 校验器对未解析类型无法证伪即放行（运行期实查，
      // 实参确为载体）。捕获字段与构造器形参的改写见上。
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

// D-INT-63：super.<init> 与捕获字段引用全走 fixup（分包后按子表
// 重回填），此处只写占位 0。直接写全表索引会在 multidex 子 dex 里
// 指错方法/字段（V12 自验项 49 的同类问题）。super fixup 在 attach
// 时已建（见 synth_classes.cpp 的 <init> 占位），此处只把它的
// code_offset 指到引用所在的码元（code[1]）；捕获字段各补一个
// Field fixup。找不到引用由 patch_carrier_refs 报 TD-D-109。
bool fill_synthetic_methods(CarrierSet& skeleton, const IrModule& ir,
                            Diagnostics& diags) {
  // D-INT-74: 捕获字段的 <init> 体 fixup 须与字段定义一致——活动
  // 链类改写为载体（上下文与 attach_synthetic_classes 同理）。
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
        code.push_back(0);  // super.<init> 引用占位，fixup 在 code[1]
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
        code.push_back(0);  // super.<init> 引用占位，fixup 在 code[1]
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
        code.push_back(field22c_unit0(iput_opcode(f.type), reg, 0));
        // D-INT-74: 字段引用类型走载体重映射（与字段定义一致）。
        m.ref_fixups.push_back(DexRefFixup{
            DexRefFixup::Kind::Field,
            static_cast<uint32_t>(code.size()),
            class_descriptor(cls.binary_name), f.name,
            carrier_type_descriptor(f.type, activity_ctx), ""});
        code.push_back(0);  // 字段引用占位
        reg += ir_type_width(f.type);
      }
      code.push_back(kOpReturnVoid);
      m.code = code;
      // attach 时建的 super.<init> fixup（code_offset 原为 0、无用）
      // 指到引用所在的码元 code[1]，由 patch_carrier_refs 回填。
      for (DexRefFixup& f : m.ref_fixups) {
        if (f.kind == DexRefFixup::Kind::Method && f.name == "<init>")
          f.code_offset = 1;
      }
    }
  }
  return true;
}

}  // namespace tiedirect
