// ir_to_dalvik.cpp -- IR -> Dalvik compiler (stage-3 W4).
#include "backend-dex/ir_to_dalvik.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>

#include "backend-dex/dex_debug.h"
#include "backend-dex/carrier_templates.h"  // DexRefTables 全定义
                                             // （patch_compiled_refs 用）

namespace tiedirect {
namespace {

// ---- Dalvik opcodes (independent spelling, D-INT-30) ----
// Formats used by the compiler; the emit/verify tables must accept
// every opcode emitted here (a cross-check test asserts this).
constexpr uint16_t kOpNop = 0x00;
constexpr uint16_t kOpMove = 0x01;
constexpr uint16_t kOpMoveFrom16 = 0x02;
constexpr uint16_t kOpMoveWide = 0x04;
constexpr uint16_t kOpMoveWideFrom16 = 0x05;
constexpr uint16_t kOpMoveObject = 0x07;
constexpr uint16_t kOpMoveObjectFrom16 = 0x08;
constexpr uint16_t kOpMoveResult = 0x0a;
constexpr uint16_t kOpMoveResultWide = 0x0b;
constexpr uint16_t kOpMoveResultObject = 0x0c;
constexpr uint16_t kOpMoveException = 0x0d;
constexpr uint16_t kOpReturnVoid = 0x0e;
constexpr uint16_t kOpReturn = 0x0f;
constexpr uint16_t kOpReturnWide = 0x10;
constexpr uint16_t kOpReturnObject = 0x11;
constexpr uint16_t kOpConst4 = 0x12;
constexpr uint16_t kOpConst16 = 0x13;
constexpr uint16_t kOpConst = 0x14;
constexpr uint16_t kOpConstHigh16 = 0x15;
constexpr uint16_t kOpConstWide16 = 0x16;
constexpr uint16_t kOpConstWide32 = 0x17;
constexpr uint16_t kOpConstWide = 0x18;
constexpr uint16_t kOpConstWideHigh16 = 0x19;
constexpr uint16_t kOpConstString = 0x1a;
constexpr uint16_t kOpConstStringJumbo = 0x1b;
constexpr uint16_t kOpConstClass = 0x1c;
constexpr uint16_t kOpCheckCast = 0x1f;
constexpr uint16_t kOpInstanceOf = 0x20;
constexpr uint16_t kOpArrayLength = 0x21;
constexpr uint16_t kOpNewInstance = 0x22;
constexpr uint16_t kOpNewArray = 0x23;
constexpr uint16_t kOpThrow = 0x27;
constexpr uint16_t kOpGoto = 0x28;
constexpr uint16_t kOpGoto16 = 0x29;
constexpr uint16_t kOpGoto32 = 0x2a;
constexpr uint16_t kOpCmplFloat = 0x2d;
constexpr uint16_t kOpCmpgFloat = 0x2e;
constexpr uint16_t kOpCmplDouble = 0x2f;
constexpr uint16_t kOpCmpgDouble = 0x30;
constexpr uint16_t kOpCmpLong = 0x31;
constexpr uint16_t kOpIfEq = 0x32;
constexpr uint16_t kOpIfNe = 0x33;
constexpr uint16_t kOpIfLt = 0x34;
constexpr uint16_t kOpIfGe = 0x35;
constexpr uint16_t kOpIfGt = 0x36;
constexpr uint16_t kOpIfLe = 0x37;
constexpr uint16_t kOpIfEqz = 0x38;
constexpr uint16_t kOpIfNez = 0x39;
constexpr uint16_t kOpIfLtz = 0x3a;
constexpr uint16_t kOpIfGez = 0x3b;
constexpr uint16_t kOpIfGtz = 0x3c;
constexpr uint16_t kOpIfLez = 0x3d;
constexpr uint16_t kOpAget = 0x44;
constexpr uint16_t kOpAgetWide = 0x45;
constexpr uint16_t kOpAgetObject = 0x46;
constexpr uint16_t kOpAgetBoolean = 0x47;
constexpr uint16_t kOpAgetByte = 0x48;
constexpr uint16_t kOpAgetChar = 0x49;
constexpr uint16_t kOpAgetShort = 0x4a;
constexpr uint16_t kOpAput = 0x4b;
constexpr uint16_t kOpAputWide = 0x4c;
constexpr uint16_t kOpAputObject = 0x4d;
constexpr uint16_t kOpAputBoolean = 0x4e;
constexpr uint16_t kOpAputByte = 0x4f;
constexpr uint16_t kOpAputChar = 0x50;
constexpr uint16_t kOpAputShort = 0x51;
constexpr uint16_t kOpIget = 0x52;
constexpr uint16_t kOpIgetWide = 0x53;
constexpr uint16_t kOpIgetObject = 0x54;
constexpr uint16_t kOpIgetBoolean = 0x55;
constexpr uint16_t kOpIgetByte = 0x56;
constexpr uint16_t kOpIgetChar = 0x57;
constexpr uint16_t kOpIgetShort = 0x58;
constexpr uint16_t kOpIput = 0x59;
constexpr uint16_t kOpIputWide = 0x5a;
constexpr uint16_t kOpIputObject = 0x5b;
constexpr uint16_t kOpIputBoolean = 0x5c;
constexpr uint16_t kOpIputByte = 0x5d;
constexpr uint16_t kOpIputChar = 0x5e;
constexpr uint16_t kOpIputShort = 0x5f;
constexpr uint16_t kOpSget = 0x60;
constexpr uint16_t kOpSgetWide = 0x61;
constexpr uint16_t kOpSgetObject = 0x62;
constexpr uint16_t kOpSgetBoolean = 0x63;
constexpr uint16_t kOpSgetByte = 0x64;
constexpr uint16_t kOpSgetChar = 0x65;
constexpr uint16_t kOpSgetShort = 0x66;
constexpr uint16_t kOpSput = 0x67;
constexpr uint16_t kOpSputWide = 0x68;
constexpr uint16_t kOpSputObject = 0x69;
constexpr uint16_t kOpSputBoolean = 0x6a;
constexpr uint16_t kOpSputByte = 0x6b;
constexpr uint16_t kOpSputChar = 0x6c;
constexpr uint16_t kOpSputShort = 0x6d;
constexpr uint16_t kOpInvokeVirtual = 0x6e;
constexpr uint16_t kOpInvokeSuper = 0x6f;
constexpr uint16_t kOpInvokeDirect = 0x70;
constexpr uint16_t kOpInvokeStatic = 0x71;
constexpr uint16_t kOpInvokeInterface = 0x72;
constexpr uint16_t kOpInvokeVirtualRange = 0x74;
constexpr uint16_t kOpInvokeSuperRange = 0x75;
constexpr uint16_t kOpInvokeDirectRange = 0x76;
constexpr uint16_t kOpInvokeStaticRange = 0x77;
constexpr uint16_t kOpInvokeInterfaceRange = 0x78;
constexpr uint16_t kOpNegInt = 0x7b;
constexpr uint16_t kOpNotInt = 0x7c;
constexpr uint16_t kOpNegLong = 0x7d;
constexpr uint16_t kOpNotLong = 0x7e;
constexpr uint16_t kOpNegFloat = 0x7f;
constexpr uint16_t kOpNegDouble = 0x80;
constexpr uint16_t kOpIntToLong = 0x81;
constexpr uint16_t kOpIntToFloat = 0x82;
constexpr uint16_t kOpIntToDouble = 0x83;
constexpr uint16_t kOpLongToInt = 0x84;
constexpr uint16_t kOpLongToFloat = 0x85;
constexpr uint16_t kOpLongToDouble = 0x86;
constexpr uint16_t kOpFloatToInt = 0x87;
constexpr uint16_t kOpFloatToLong = 0x88;
constexpr uint16_t kOpFloatToDouble = 0x89;
constexpr uint16_t kOpDoubleToInt = 0x8a;
constexpr uint16_t kOpDoubleToLong = 0x8b;
constexpr uint16_t kOpDoubleToFloat = 0x8c;
constexpr uint16_t kOpIntToByte = 0x8d;
constexpr uint16_t kOpIntToChar = 0x8e;
constexpr uint16_t kOpIntToShort = 0x8f;
constexpr uint16_t kOpAddInt = 0x90;
constexpr uint16_t kOpSubInt = 0x91;
constexpr uint16_t kOpMulInt = 0x92;
constexpr uint16_t kOpDivInt = 0x93;
constexpr uint16_t kOpRemInt = 0x94;
constexpr uint16_t kOpAndInt = 0x95;
constexpr uint16_t kOpOrInt = 0x96;
constexpr uint16_t kOpXorInt = 0x97;
constexpr uint16_t kOpShlInt = 0x98;
constexpr uint16_t kOpShrInt = 0x99;
constexpr uint16_t kOpUshrInt = 0x9a;
constexpr uint16_t kOpAddLong = 0x9b;
constexpr uint16_t kOpSubLong = 0x9c;
constexpr uint16_t kOpMulLong = 0x9d;
constexpr uint16_t kOpDivLong = 0x9e;
constexpr uint16_t kOpRemLong = 0x9f;
constexpr uint16_t kOpAndLong = 0xa0;
constexpr uint16_t kOpOrLong = 0xa1;
constexpr uint16_t kOpXorLong = 0xa2;
constexpr uint16_t kOpShlLong = 0xa3;
constexpr uint16_t kOpShrLong = 0xa4;
constexpr uint16_t kOpUshrLong = 0xa5;
constexpr uint16_t kOpAddFloat = 0xa6;
constexpr uint16_t kOpSubFloat = 0xa7;
constexpr uint16_t kOpMulFloat = 0xa8;
constexpr uint16_t kOpDivFloat = 0xa9;
constexpr uint16_t kOpRemFloat = 0xaa;
constexpr uint16_t kOpAddDouble = 0xab;
constexpr uint16_t kOpSubDouble = 0xac;
constexpr uint16_t kOpMulDouble = 0xad;
constexpr uint16_t kOpDivDouble = 0xae;
constexpr uint16_t kOpRemDouble = 0xaf;

// Scratch registers (instruction lowering temporaries).
constexpr uint16_t kScratch0 = 0;
constexpr uint16_t kScratch1 = 1;
constexpr uint16_t kScratch2 = 2;
// Value registers start here.
constexpr uint16_t kValueBase = 3;

bool is_wide(const IrType& t) {
  return t.kind == IrTypeKind::I64 || t.kind == IrTypeKind::U64 ||
         t.kind == IrTypeKind::F64;
}
// 无符号整数型（第 4 阶段 Q_rsqrt）：`>>` 的 DEX 形态按结果类型
// （即左操作数类型）定 shr / ushr。
bool is_unsigned_result(const IrType& t) {
  return t.kind == IrTypeKind::U8 || t.kind == IrTypeKind::U16 ||
         t.kind == IrTypeKind::U32 || t.kind == IrTypeKind::U64;
}
bool is_float_type(const IrType& t) {
  return t.kind == IrTypeKind::F32 || t.kind == IrTypeKind::F64;
}
bool is_reference(const IrType& t) {
  return t.kind == IrTypeKind::Text || t.kind == IrTypeKind::Object ||
         t.kind == IrTypeKind::Class || t.kind == IrTypeKind::Array;
}
std::string dotted_to_binary(const std::string& dotted) {
  std::string out = dotted;
  std::replace(out.begin(), out.end(), '.', '/');
  return out;
}
std::string class_descriptor(const std::string& binary_name) {
  return "L" + binary_name + ";";
}

// 11n format: opcode | (A << 8) | (B << 12). const/4.
uint16_t unit11n(uint16_t op, int a, int b) {
  return static_cast<uint16_t>(op | (a << 8) | (b << 12));
}
// 11x format: opcode | (A << 8). move-result / return.
uint16_t unit11x(uint16_t op, int a) {
  return static_cast<uint16_t>(op | (a << 8));
}
// 12x format: opcode | (A << 8) | (B << 12). move / arithmetic 23x.
uint16_t unit12x(uint16_t op, int a, int b) {
  return static_cast<uint16_t>(op | (a << 8) | (b << 12));
}
// 22x format: opcode | (A << 8), + 16-bit B. move/from16.
// unit0 carries the (8-bit) dest, unit1 carries the (16-bit) source.
uint16_t unit22x(uint16_t op, int a) {
  return static_cast<uint16_t>(op | (a << 8));
}
// 21c format: opcode | (A << 8), + ref index. const-string / const-class.
uint16_t unit21c(uint16_t op, int a) {
  return static_cast<uint16_t>(op | (a << 8));
}
// 21h format: opcode | (A << 8), + 16-bit literal. const/high16.
uint16_t unit21h(uint16_t op, int a) {
  return static_cast<uint16_t>(op | (a << 8));
}
// 21s format: opcode | (A << 8), + 16-bit literal. const/16.
uint16_t unit21s(uint16_t op, int a) {
  return static_cast<uint16_t>(op | (a << 8));
}
// 22c format: opcode | (A << 8) | (B << 12), + ref index. iget/iput.
uint16_t unit22c(uint16_t op, int a, int b) {
  return static_cast<uint16_t>(op | (a << 8) | (b << 12));
}
// 22t format: opcode | (A << 8) | (B << 12), + 16-bit branch offset.
uint16_t unit22t(uint16_t op, int a, int b) {
  return static_cast<uint16_t>(op | (a << 8) | (b << 12));
}
// 23x format: opcode | (A << 8) | (B << 12), + C (low 4) | D (high 4)... 
// Actually 23x: unit0 = opcode | (AA << 8), unit1 = BB | (CC << 8).
// (Two units; the second holds the two source registers.)
uint16_t unit23x_b(uint16_t op, int a) {
  return static_cast<uint16_t>(op | (a << 8));
}
// 31i format: opcode | (A << 8), + 32-bit literal (2 units).
uint16_t unit31i(uint16_t op, int a) {
  return static_cast<uint16_t>(op | (a << 8));
}
// 31t format: opcode | (A << 8), + 32-bit branch offset (2 units).
uint16_t unit31t(uint16_t op, int a) {
  return static_cast<uint16_t>(op | (a << 8));
}
// 35c format: unit0 = opcode | (G << 8) | (A << 12), unit1 = ref,
// unit2 = C | D<<4 | E<<8 | F<<12.
uint16_t unit35c(uint16_t op, int arg_count, int reg_g) {
  return static_cast<uint16_t>(op | (reg_g << 8) | (arg_count << 12));
}
uint16_t unit35c_regs(int c, int d, int e, int f) {
  return static_cast<uint16_t>(c | (d << 4) | (e << 8) | (f << 12));
}
// 3rc format: unit0 = opcode | (AA << 8), unit1 = ref, unit2 = first reg.
uint16_t unit3rc(uint16_t op, int arg_count) {
  return static_cast<uint16_t>(op | (arg_count << 8));
}

}  // namespace


bool patch_compiled_refs(CompiledMethod& compiled,
                         const DexRefTables& tables, Diagnostics& diags,
                         const SourceRange& range) {
  for (const DexRefFixup& f : compiled.ref_fixups) {
    int idx = -1;
    switch (f.kind) {
      case DexRefFixup::Kind::Method:
        idx = tables.method_index(f.class_desc, f.name, f.proto);
        break;
      case DexRefFixup::Kind::Field:
        idx = tables.field_index(f.class_desc, f.name, f.proto);
        break;
      case DexRefFixup::Kind::Type:
        idx = tables.type_index(f.value);
        break;
      case DexRefFixup::Kind::String:
        idx = tables.string_index(f.value);
        break;
    }
    if (idx < 0 || f.code_offset >= compiled.code.size()) {
      diags.error("TD-D-109",
                  "编译方法引用缺失（引用表未登记）", range);
      return false;
    }
    compiled.code[f.code_offset] = static_cast<uint16_t>(idx);
  }
  return true;
}


namespace {

// One IR function compiled to Dalvik.
class Compiler {
 public:
  Compiler(const IrFunction& fn, const IrModule& module,
           const BindingTable* bindings, Diagnostics& diags,
           const DexCodeContext* context = nullptr)
      : fn_(fn),
        module_(module),
        bindings_(bindings),
        diags_(diags),
        context_(context) {}

  CompiledMethod run() {
    CompiledMethod out;
    if (!allocate_registers()) {
      out.ok = false;
      return out;
    }
    if (!layout_and_emit()) {
      out.ok = false;
      return out;
    }
    out.code = code_;
    out.registers_size = registers_size_;
    out.ins_size = ins_size_;
    out.outs_size = outs_size_;
    out.tries = tries_;
    out.ref_fixups = ref_fixups_;
    out.debug_positions = debug_positions_;
    out.ok = true;
    return out;
  }

 private:
  const IrFunction& fn_;
  const IrModule& module_;
  const BindingTable* bindings_;
  Diagnostics& diags_;
  const DexCodeContext* context_ = nullptr;  // D-INT-55: carrier info

  // D-INT-56: the DEX declaring class for a field access whose IR
  // owner is an activity-chain class (dotted). The activity's fields
  // are materialized on the carrier Activity, so the reference must
  // name the carrier, not the Tiecode class (no class_def in the
  // DEX). Empty = no rewrite (no activity context).
  std::string field_declaring_class(const std::string& dotted) const {
    if (context_ == nullptr || context_->carrier_binary.empty())
      return class_descriptor(dotted_to_binary(dotted));
    for (const std::string& a : context_->activity_classes)
      if (a == dotted) return "L" + context_->carrier_binary + ";";
    return class_descriptor(dotted_to_binary(dotted));
  }

  // D-INT-74: the DEX type descriptor for a field access's value
  // type. A captured enclosing instance (__capref_<N>) is a carrier
  // Activity object at runtime, but the IR type is the Tiecode
  // activity class (no class_def); the field reference's type must
  // name the carrier, matching the field definition emitted by
  // attach_synthetic_classes (same remap). Non-activity types are
  // unchanged; no context = no rewrite (fail-closed).
  // B2-4 (S4-B2-4 (a)): a pure-native Class (no DEX form — the
  // IrType flag is false) returns "" (fail-closed): $code cannot
  // hand a native object to the DEX side (no class_def, no method
  // table — the 2026-12-03 memo), so the emitter reports "字段类型无
  // DEX 描述符" (TD-I-102) instead of passing a dangling L reference
  // through to ART. A binding Class (flag true) keeps its L
  // descriptor. An unresolved flag (nullopt) also fails closed.
  std::string field_type_descriptor(const IrType& t) const {
    if (context_ != nullptr && t.kind == IrTypeKind::Class &&
        !context_->carrier_binary.empty()) {
      for (const std::string& a : context_->activity_classes)
        if (a == t.qualified_name)
          return "L" + context_->carrier_binary + ";";
    }
    if (t.kind == IrTypeKind::Class && t.has_dex_form != true)
      return "";
    return ir_type_descriptor(t);
  }

  // ---- register allocation ----
  std::map<uint32_t, uint16_t> slot_reg_;
  std::map<uint32_t, uint16_t> temp_reg_;
  std::map<uint32_t, uint16_t> param_reg_;
  uint16_t next_value_reg_ = kValueBase;
  uint16_t invoke_area_base_ = 0;
  uint16_t invoke_area_size_ = 0;
  uint16_t ins_base_ = 0;
  uint16_t registers_size_ = 0;
  uint16_t ins_size_ = 0;
  uint16_t outs_size_ = 0;
  uint16_t return_reg_ = 0;
  bool has_return_reg_ = false;

  // ---- code ----
  std::vector<uint16_t> code_;
  std::map<uint32_t, uint32_t> block_addr_;
  std::set<uint32_t> handler_blocks_;
  struct BranchFixup {
    uint32_t offset = 0;
    uint32_t target_bb = 0;
    uint16_t op = 0;
  };
  std::vector<BranchFixup> branch_fixups_;
  std::vector<DexTryItem> tries_;
  std::vector<DexRefFixup> ref_fixups_;
  std::vector<std::pair<uint32_t, uint32_t>> debug_positions_;
  uint32_t max_debug_line_ = 0;
  bool needs_implicit_catch_all_ = false;
  uint32_t epilogue_addr_ = 0;
  uint32_t implicit_handler_addr_ = 0;
  uint32_t normal_end_ = 0;
  bool failed_ = false;

  void error(const SourceRange& range, const std::string& message) {
    if (failed_) return;
    failed_ = true;
    diags_.error("TD-I-102", message, range);
  }

  uint16_t alloc_value_reg(const IrType& type) {
    uint16_t r = next_value_reg_;
    if (is_wide(type)) {
      if ((r & 1) != 0) ++r;
      next_value_reg_ = static_cast<uint16_t>(r + 2);
    } else {
      next_value_reg_ = static_cast<uint16_t>(r + 1);
    }
    return r;
  }

  bool allocate_registers() {
    // D-INT-61: outs_size is the max over all invokes of the outgoing
    // argument REGISTER count (Dalvik: J/D occupy 2 slots; a
    // non-static invoke adds 1 for `this`). The old code counted
    // operands.size() (argument count), which undercounts two ways:
    // (a) SynthNew's <init> invoke prepends the new instance as
    // receiver (1 + operands), so a SynthNew capturing 1 int needs
    // outs_size 2, not 1 — code-a-demo $code$1 was emitted with
    // outs=1 and ART rejected it ("invalid argument count (2)
    // exceeds outsSize (1)"); (b) a wide (J/D) operand occupies 2
    // slots, not 1. Both are fixed here by counting slots.
    auto invoke_out_slots = [&](const IrInstruction& inst) -> uint32_t {
      uint32_t n = 0;
      for (const IrValue& v : inst.operands)
        n += is_wide(v.type) ? 2 : 1;
      return n;
    };
    uint32_t max_invoke_args = 0;
    for (const IrBasicBlock& bb : fn_.blocks) {
      for (const IrInstruction& inst : bb.instructions) {
        switch (inst.op) {
          case IrOp::Call:
          case IrOp::CallVirtual:
          case IrOp::CallBinding:
          case IrOp::CallSuper:
            if (invoke_out_slots(inst) > max_invoke_args)
              max_invoke_args = invoke_out_slots(inst);
            break;
          case IrOp::SynthNew:
            // <init> invoke: receiver (the new instance, 1 slot) +
            // the operands (emit_synth_new prepends inst.result).
            if (1 + invoke_out_slots(inst) > max_invoke_args)
              max_invoke_args = 1 + invoke_out_slots(inst);
            break;
          default:
            break;
        }
      }
    }
    if (max_invoke_args > 255) {
      error(fn_.range, "方法调用实参过多（>255），无法编译为 DEX");
      return false;
    }
    outs_size_ = static_cast<uint16_t>(max_invoke_args);
    invoke_area_size_ = outs_size_;

    for (const IrLocal& local : fn_.locals) {
      if (slot_reg_.count(local.slot) != 0) continue;
      slot_reg_[local.slot] = alloc_value_reg(local.type);
    }
    std::map<uint32_t, IrType> temp_types;
    for (const IrBasicBlock& bb : fn_.blocks) {
      for (const IrInstruction& inst : bb.instructions) {
        if (inst.result.kind == IrValue::Kind::Temp)
          temp_types[inst.result.id] = inst.result.type;
      }
    }
    for (const auto& kv : temp_types) {
      if (temp_reg_.count(kv.first) != 0) continue;
      temp_reg_[kv.first] = alloc_value_reg(kv.second);
    }
    for (const IrBasicBlock& bb : fn_.blocks) {
      for (const IrInstruction& inst : bb.instructions) {
        for (const IrValue& v : inst.operands) {
          if (v.kind == IrValue::Kind::Temp &&
              temp_reg_.count(v.id) == 0) {
            temp_reg_[v.id] = alloc_value_reg(v.type);
          }
        }
      }
    }
    if (fn_.signature.return_type.kind != IrTypeKind::Void) {
      return_reg_ = alloc_value_reg(fn_.signature.return_type);
      has_return_reg_ = true;
    }

    invoke_area_base_ = next_value_reg_;
    ins_base_ = static_cast<uint16_t>(next_value_reg_ + invoke_area_size_);
    int ins = ins_base_;
    for (size_t i = 0; i < fn_.params.size(); ++i) {
      const IrParam& p = fn_.params[i];
      if (is_wide(p.type) && (ins & 1) != 0) ++ins;
      param_reg_[static_cast<uint32_t>(i)] = static_cast<uint16_t>(ins);
      slot_reg_[p.slot] = static_cast<uint16_t>(ins);
      ins += (is_wide(p.type) ? 2 : 1);
    }
    if (ins > 65535) {
      error(fn_.range, "方法寄存器数超过 DEX 上限（65535）");
      return false;
    }
    ins_size_ = static_cast<uint16_t>(ins - ins_base_);
    registers_size_ = static_cast<uint16_t>(ins);
    if (registers_size_ == 0) registers_size_ = 1;
    return true;
  }

  void emit(uint16_t unit) { code_.push_back(unit); }
  void emit2(uint16_t u0, uint16_t u1) {
    code_.push_back(u0);
    code_.push_back(u1);
  }
  void emit3(uint16_t u0, uint16_t u1, uint16_t u2) {
    code_.push_back(u0);
    code_.push_back(u1);
    code_.push_back(u2);
  }
  uint32_t pc() const { return static_cast<uint32_t>(code_.size()); }

  void note_position(const SourceRange& range) {
    uint32_t line = range.begin.line == 0 ? 1 : range.begin.line;
    if (line < max_debug_line_) return;
    max_debug_line_ = line;
    debug_positions_.push_back({pc(), line});
  }

  uint16_t reg_for_value(const IrValue& v, uint16_t scratch) {
    switch (v.kind) {
      case IrValue::Kind::Temp: {
        auto it = temp_reg_.find(v.id);
        if (it == temp_reg_.end()) {
          error(fn_.range, "内部错误：临时值无寄存器");
          return scratch;
        }
        return it->second;
      }
      case IrValue::Kind::Param: {
        auto it = param_reg_.find(v.id);
        if (it == param_reg_.end()) {
          error(fn_.range, "内部错误：参数无寄存器");
          return scratch;
        }
        return it->second;
      }
      case IrValue::Kind::Slot: {
        auto it = slot_reg_.find(v.id);
        if (it == slot_reg_.end()) {
          error(fn_.range, "内部错误：局部槽位无寄存器");
          return scratch;
        }
        return it->second;
      }
      case IrValue::Kind::ConstInt:
      case IrValue::Kind::ConstBool:
      case IrValue::Kind::ConstNull: {
        int64_t val = 0;
        if (v.kind == IrValue::Kind::ConstInt) val = v.int_value;
        if (v.kind == IrValue::Kind::ConstBool) val = v.bool_value ? 1 : 0;
        emit_const(val, v.type, scratch);
        return scratch;
      }
      case IrValue::Kind::ConstFloat: {
        emit_const_float(v.float_value, v.type, scratch);
        return scratch;
      }
      case IrValue::Kind::StringLit: {
        uint32_t off = pc();
        emit(unit21c(kOpConstString, scratch));
        emit(0);
        ref_fixups_.push_back(DexRefFixup{
            DexRefFixup::Kind::String, off + 1, "", "", "",
            module_.string_table.size() > v.id
                ? module_.string_table[v.id]
                : ""});
        return scratch;
      }
      default:
        error(fn_.range, "内部错误：不支持的 IR 值形态");
        return scratch;
    }
  }

  void emit_const(int64_t val, const IrType& type, uint16_t dest) {
    if (is_wide(type)) {
      emit_const_wide(val, dest);
      return;
    }
    if (val >= -8 && val <= 7) {
      emit(unit11n(kOpConst4, dest, static_cast<int>(val & 0xF)));
    } else if (val >= -32768 && val <= 32767) {
      emit2(unit21s(kOpConst16, dest),
            static_cast<uint16_t>(val & 0xFFFF));
    } else {
      emit3(unit31i(kOpConst, dest),
            static_cast<uint16_t>(val & 0xFFFF),
            static_cast<uint16_t>((val >> 16) & 0xFFFF));
    }
  }
  void emit_const_wide(int64_t val, uint16_t dest) {
    if (val >= -32768 && val <= 32767) {
      emit2(unit21s(kOpConstWide16, dest),
            static_cast<uint16_t>(val & 0xFFFF));
    } else if (val >= -2147483648LL && val <= 2147483647LL) {
      emit3(unit31i(kOpConstWide32, dest),
            static_cast<uint16_t>(val & 0xFFFF),
            static_cast<uint16_t>((val >> 16) & 0xFFFF));
    } else {
      uint64_t u = static_cast<uint64_t>(val);
      emit(unit31i(kOpConstWide, dest));
      emit(static_cast<uint16_t>(u & 0xFFFF));
      emit(static_cast<uint16_t>((u >> 16) & 0xFFFF));
      emit(static_cast<uint16_t>((u >> 32) & 0xFFFF));
      emit(static_cast<uint16_t>((u >> 48) & 0xFFFF));
    }
  }
  void emit_const_float(double value, const IrType& type, uint16_t dest) {
    if (type.kind == IrTypeKind::F64) {
      uint64_t bits = 0;
      std::memcpy(&bits, &value, 8);
      if ((bits & 0xFFFFFFFFFFFFULL) == 0) {
        emit2(unit21h(kOpConstWideHigh16, dest),
              static_cast<uint16_t>((bits >> 48) & 0xFFFF));
      } else {
        emit(unit31i(kOpConstWide, dest));
        emit(static_cast<uint16_t>(bits & 0xFFFF));
        emit(static_cast<uint16_t>((bits >> 16) & 0xFFFF));
        emit(static_cast<uint16_t>((bits >> 32) & 0xFFFF));
        emit(static_cast<uint16_t>((bits >> 48) & 0xFFFF));
      }
      return;
    }
    float f = static_cast<float>(value);
    uint32_t bits = 0;
    std::memcpy(&bits, &f, 4);
    if ((bits & 0xFFFF) == 0) {
      emit2(unit21h(kOpConstHigh16, dest),
            static_cast<uint16_t>((bits >> 16) & 0xFFFF));
    } else {
      emit3(unit31i(kOpConst, dest),
            static_cast<uint16_t>(bits & 0xFFFF),
            static_cast<uint16_t>((bits >> 16) & 0xFFFF));
    }
  }

  void emit_move(uint16_t dest, uint16_t src, const IrType& type) {
    if (dest == src) return;
    uint16_t op12 = kOpMove;
    uint16_t op22 = kOpMoveFrom16;
    if (is_wide(type)) {
      op12 = kOpMoveWide;
      op22 = kOpMoveWideFrom16;
    } else if (is_reference(type)) {
      op12 = kOpMoveObject;
      op22 = kOpMoveObjectFrom16;
    }
    // 第 3 段 W11：12x 只容 4 位寄存器；任一端 ≥ 16 时须用
    // move/from16（22x，目标 8 位、源 16 位）。修前一律 12x，
    // ≥ 16 的寄存器被静默截断（接收者合法化、W10 暂存移动与返回
    // 移动全错；W11 测试暴露）。
    if (dest < 16 && src < 16) {
      emit(unit12x(op12, dest, src));
    } else if (dest < 256) {
      emit2(unit22x(op22, dest), src);
    } else {
      // dest ≥ 256 仍无宽形态（/16 32x 布局未经仓内源核实，不猜测；
      // 与 const/return 的 8 位上限同类既有局限）——fail-closed。
      error(fn_.range, "移动目标寄存器过大（>=256），无法编译为 DEX");
    }
  }
  uint16_t legalize4(uint16_t reg, const IrType& type, uint16_t scratch) {
    if (reg < 16) return reg;
    emit_move(scratch, reg, type);
    return scratch;
  }

  // D-INT-57: pure-write destination legalization. legalize4 emits a
  // pre-read move (scratch <- reg) when reg >= 16, which is correct
  // for read operands but reads an UNDEFINED register when the
  // destination is written for the first time (Alloc / LoadField /
  // unary / ...): ART rejects the method ("copy-reference v0<-v19
  // type=Undefined", overlay $code$0 @0x37). This helper never emits
  // the pre-read; the instruction writes the scratch and the existing
  // post-move (d -> dest) still runs. Same shape as the move-result
  // path in emit_invoke (W10), which already does this. Read
  // operands keep legalize4 (their value must be materialized).
  uint16_t legalize_dest(uint16_t reg, uint16_t scratch) {
    return reg < 16 ? reg : scratch;
  }

  // ---- layout + emission ----
  // Identify handler blocks (targets of try handlers) and uncovered
  // throws, then lay out: normal blocks (IR order), epilogue, handler
  // blocks, implicit catch-all handler. Branch offsets are patched
  // after layout (two-pass).
  bool layout_and_emit() {
    for (const IrTryRegion& region : fn_.tries) {
      for (const IrTryHandler& h : region.handlers)
        handler_blocks_.insert(h.handler_bb);
    }
    // Uncovered Throw: a Throw in a normal block not covered by any
    // try range needs the implicit catch-all rethrow try.
    for (const IrBasicBlock& bb : fn_.blocks) {
      if (handler_blocks_.count(bb.id) != 0) continue;
      for (const IrInstruction& inst : bb.instructions) {
        if (inst.op != IrOp::Throw) continue;
        bool covered = false;
        for (const IrTryRegion& region : fn_.tries) {
          if (bb.id >= region.start_bb && bb.id < region.end_bb) {
            covered = true;
            break;
          }
        }
        if (!covered) needs_implicit_catch_all_ = true;
      }
    }

    // Normal blocks first (IR order, skipping handler blocks).
    for (const IrBasicBlock& bb : fn_.blocks) {
      if (handler_blocks_.count(bb.id) != 0) continue;
      block_addr_[bb.id] = pc();
      emit_block(bb);
      if (failed_) return false;
    }
    normal_end_ = pc();
    // Epilogue (single return).
    epilogue_addr_ = pc();
    emit_epilogue();
    if (failed_) return false;
    // Handler blocks (IR order).
    for (const IrBasicBlock& bb : fn_.blocks) {
      if (handler_blocks_.count(bb.id) == 0) continue;
      block_addr_[bb.id] = pc();
      emit_block(bb);
      if (failed_) return false;
    }
    // Implicit catch-all rethrow handler: move-exception + throw.
    if (needs_implicit_catch_all_) {
      implicit_handler_addr_ = pc();
      note_position(fn_.range);
      emit(unit11x(kOpMoveException, kScratch0));
      emit(unit11x(kOpThrow, kScratch0));
    }
    // Patch branch fixups (offset = target - branch_pc).
    for (const BranchFixup& fix : branch_fixups_) {
      uint32_t target = 0;
      if (fix.target_bb == kEpilogueBlock) {
        target = epilogue_addr_;
      } else {
        auto it = block_addr_.find(fix.target_bb);
        if (it == block_addr_.end()) {
          error(fn_.range, "内部错误：分支目标块不存在");
          return false;
        }
        target = it->second;
      }
      int32_t here = static_cast<int32_t>(fix.offset);
      int32_t off = static_cast<int32_t>(target) - here;
      switch (fix.op) {
        case kOpGoto: {
          if (off < -128 || off > 127) {
            error(fn_.range, "内部错误：goto 偏移超出 8 位（须用 goto/16）");
            return false;
          }
          code_[fix.offset] = static_cast<uint16_t>(
              (code_[fix.offset] & 0x00FF) |
              (static_cast<uint16_t>(off & 0xFF) << 8));
          break;
        }
        case kOpGoto16: {
          if (off < -32768 || off > 32767) {
            error(fn_.range, "内部错误：goto/16 偏移超出 16 位");
            return false;
          }
          code_[fix.offset + 1] = static_cast<uint16_t>(off & 0xFFFF);
          break;
        }
        case kOpGoto32: {
          code_[fix.offset + 1] =
              static_cast<uint16_t>(off & 0xFFFF);
          code_[fix.offset + 2] =
              static_cast<uint16_t>((off >> 16) & 0xFFFF);
          break;
        }
        default: {  // if-* (22t): 16-bit offset in unit1.
          if (off < -32768 || off > 32767) {
            error(fn_.range, "内部错误：if 分支偏移超出 16 位");
            return false;
          }
          code_[fix.offset + 1] = static_cast<uint16_t>(off & 0xFFFF);
          break;
        }
      }
    }
    build_tries();
    return !failed_;
  }

  void emit_epilogue() {
    note_position(fn_.range);
    const IrType& ret = fn_.signature.return_type;
    switch (ret.kind) {
      case IrTypeKind::Void:
        emit(unit11x(kOpReturnVoid, 0));
        break;
      case IrTypeKind::I64:
      case IrTypeKind::U64:
      case IrTypeKind::F64:
        emit(unit11x(kOpReturnWide, return_reg_));
        break;
      default:
        if (is_reference(ret)) {
          emit(unit11x(kOpReturnObject, return_reg_));
        } else {
          emit(unit11x(kOpReturn, return_reg_));
        }
        break;
    }
  }

  // Partition each IR try region into layout-contiguous runs (one
  // DexTryItem per run). The implicit catch-all (when needed) covers
  // the whole normal-code range [0, normal_end_).
  void build_tries() {
    for (const IrTryRegion& region : fn_.tries) {
      // The blocks of a try region are laid out in IR order (normal
      // blocks first), so the range is contiguous unless a handler
      // block intervenes (handler blocks are never inside a try
      // range in the IR). Partition into layout-contiguous runs, one
      // DexTryItem per run.
      std::vector<uint32_t> addrs;
      for (uint32_t bb = region.start_bb; bb < region.end_bb; ++bb) {
        auto it = block_addr_.find(bb);
        if (it != block_addr_.end()) addrs.push_back(it->second);
      }
      std::sort(addrs.begin(), addrs.end());
      std::vector<std::pair<uint32_t, uint32_t>> runs;  // (start, end)
      for (size_t i = 0; i < addrs.size();) {
        size_t j = i;
        uint32_t start = addrs[i];
        uint32_t end = 0;
        while (j < addrs.size()) {
          uint32_t cur = addrs[j];
          uint32_t cur_end = block_end(cur);
          if (j + 1 < addrs.size() && addrs[j + 1] == cur_end) {
            ++j;
            continue;
          }
          end = cur_end;
          break;
        }
        runs.push_back({start, end});
        i = j + 1;
      }
      for (const auto& run : runs) {
        DexTryItem item;
        item.start_addr = run.first;
        item.insn_count =
            static_cast<uint16_t>(run.second - run.first);
        for (const IrTryHandler& h : region.handlers) {
          DexTryHandler dh;
          dh.type_desc = h.type_desc;
          auto it = block_addr_.find(h.handler_bb);
          dh.handler_addr =
              it == block_addr_.end() ? 0 : it->second;
          item.handlers.push_back(dh);
        }
        tries_.push_back(item);
      }
    }
    if (needs_implicit_catch_all_) {
      DexTryItem item;
      item.start_addr = 0;
      item.insn_count = static_cast<uint16_t>(normal_end_);
      DexTryHandler dh;
      dh.type_desc = "";  // catch-all
      dh.handler_addr = implicit_handler_addr_;
      item.handlers.push_back(dh);
      tries_.push_back(item);
    }
    // Sort tries by start_addr (the emitter requires it).
    std::sort(tries_.begin(), tries_.end(),
              [](const DexTryItem& a, const DexTryItem& b) {
                return a.start_addr < b.start_addr;
              });
  }

  // End address of the laid-out block starting at `addr`: the start
  // of the next laid-out block, or the code size.
  uint32_t block_end(uint32_t addr) const {
    uint32_t best = static_cast<uint32_t>(code_.size());
    for (const auto& kv : block_addr_) {
      if (kv.second > addr && kv.second < best) best = kv.second;
    }
    if (epilogue_addr_ > addr && epilogue_addr_ < best)
      best = epilogue_addr_;
    if (implicit_handler_addr_ > addr && implicit_handler_addr_ < best)
      best = implicit_handler_addr_;
    return best;
  }

  void emit_block(const IrBasicBlock& bb) {
    for (const IrInstruction& inst : bb.instructions) {
      if (failed_) return;
      // A Return inside a block is a terminator; emit_instruction
      // handles it (copy to return slot + goto epilogue). The block
      // must not fall through after it.
      emit_instruction(inst);
    }
  }

  // Emit a branch to a block (goto / if-*). Records a fixup.
  void emit_goto(uint32_t target_bb, const SourceRange& range) {
    note_position(range);
    // Use goto/16 (2 units) when the distance is unknown; the
    // fixup patches the offset. goto (1 unit, 8-bit) is too small
    // for a forward reference, so always use goto/16 here and let
    // the emitter accept it.
    uint32_t off = pc();
    emit(unit31t(kOpGoto16, 0));
    emit(0);
    branch_fixups_.push_back(BranchFixup{off, target_bb, kOpGoto16});
  }
  void emit_goto32(uint32_t target_bb, const SourceRange& range) {
    note_position(range);
    uint32_t off = pc();
    emit(unit31t(kOpGoto32, 0));
    emit(0);
    emit(0);
    branch_fixups_.push_back(BranchFixup{off, target_bb, kOpGoto32});
  }
  // Conditional branch: `cond` is a bool value register; branch to
  // `then_bb` when true, else fall through (the caller emits the
  // else goto). Uses if-nez (0x39) on the inverted sense: if the
  // condition is false (== 0), jump to else_bb.
  void emit_branch_if_false(uint16_t cond_reg, uint32_t else_bb,
                            const SourceRange& range) {
    note_position(range);
    uint16_t r = legalize4(cond_reg, IrType{IrTypeKind::Bool, false, "", nullptr},
                           kScratch0);
    uint32_t off = pc();
    emit(unit22t(kOpIfEqz, r, 0));
    emit(0);
    branch_fixups_.push_back(BranchFixup{off, else_bb, kOpIfEqz});
  }

  void emit_instruction(const IrInstruction& inst) {
    note_position(inst.range);
    switch (inst.op) {
      case IrOp::Nop:
        emit(kOpNop);
        return;
      case IrOp::Unreachable:
        // Emit nothing; the block must not fall through (the IR
        // verifier guarantees a terminator follows, or the block is
        // dead). Emit a nop to keep the block non-empty.
        emit(kOpNop);
        return;
      case IrOp::ConstInt: {
        uint16_t dest = result_reg(inst);
        emit_const(inst.result.int_value, inst.result.type, dest);
        return;
      }
      case IrOp::ConstString: {
        uint16_t dest = result_reg(inst);
        uint32_t off = pc();
        emit(unit21c(kOpConstString, dest));
        emit(0);
        ref_fixups_.push_back(DexRefFixup{
            DexRefFixup::Kind::String, off + 1, "", "", "",
            module_.string_table.size() >
                        static_cast<size_t>(inst.result.id)
                    ? module_.string_table[inst.result.id]
                    : ""});
        return;
      }
      case IrOp::Copy: {
        if (inst.operands.empty()) return;
        uint16_t dest = result_reg(inst);
        uint16_t src = reg_for_value(inst.operands[0], kScratch0);
        emit_move(dest, src, inst.result.type);
        return;
      }
      case IrOp::LoadLocal: {
        uint16_t dest = result_reg(inst);
        // 第 3 段 W4：槽号在 inst.slot（IR 侧 load_local 设 slot，
        // result 是目标临时值）；查 result.id 是旧错。
        auto it = slot_reg_.find(inst.slot);
        if (it == slot_reg_.end()) {
          error(inst.range, "内部错误：LoadLocal 槽位无寄存器");
          return;
        }
        emit_move(dest, it->second, inst.result.type);
        return;
      }
      case IrOp::StoreLocal: {
        if (inst.operands.empty()) return;
        // 第 3 段 W4：同上，槽号在 inst.slot（StoreLocal 无 result）。
        auto it = slot_reg_.find(inst.slot);
        if (it == slot_reg_.end()) {
          error(inst.range, "内部错误：StoreLocal 槽位无寄存器");
          return;
        }
        uint16_t src = reg_for_value(inst.operands[0], kScratch0);
        emit_move(it->second, src, inst.operands[0].type);
        return;
      }
      case IrOp::LoadField:
        emit_field_access(inst, /*is_load=*/true);
        return;
      case IrOp::StoreField:
        emit_field_access(inst, /*is_load=*/false);
        return;
      case IrOp::LoadStatic:
        emit_static_access(inst, /*is_load=*/true);
        return;
      case IrOp::StoreStatic:
        emit_static_access(inst, /*is_load=*/false);
        return;
      case IrOp::LoadElem:
        emit_elem_access(inst, /*is_load=*/true);
        return;
      case IrOp::StoreElem:
        emit_elem_access(inst, /*is_load=*/false);
        return;
      case IrOp::ArrayLen: {
        if (inst.operands.empty()) return;
        uint16_t dest = result_reg(inst);
        uint16_t arr = reg_for_value(inst.operands[0], kScratch0);
        uint16_t a = legalize4(arr, inst.operands[0].type, kScratch1);
        // D-INT-57: dest 是纯写（array-length 写结果），用
        // legalize_dest——legalize4 的预读 move 会读未定义寄存器。
        uint16_t d = legalize_dest(dest, kScratch2);
        emit(unit12x(kOpArrayLength, d, a));
        if (d != dest) emit_move(dest, d, inst.result.type);
        return;
      }
      case IrOp::Alloc: {
        uint16_t dest = result_reg(inst);
        std::string desc =
            class_descriptor(dotted_to_binary(inst.class_name));
        // 第 3 段 W4：off 在 legalize 之后取。D-INT-57：dest 是纯写
        // （new-instance 写结果），用 legalize_dest（不发预读
        // move）；旧 legalize4 的预读 move 曾在 dest >= 16 时读未
        // 定义寄存器（overlay $code$0 @0x37）。
        uint16_t d = legalize_dest(dest, kScratch0);
        uint32_t off = pc();
        emit(unit21c(kOpNewInstance, d));
        emit(0);
        ref_fixups_.push_back(
            DexRefFixup{DexRefFixup::Kind::Type, off + 1, "", "", "", desc});
        if (d != dest) emit_move(dest, d, inst.result.type);
        return;
      }
      case IrOp::NewArray: {
        if (inst.operands.empty()) return;
        uint16_t dest = result_reg(inst);
        uint16_t len = reg_for_value(inst.operands[0], kScratch0);
        // D-INT-92: new-array 的类型索引须是数组类型（`[I`），不是
        // 元素类型（`I`）。ART 校验器拒非数组类型（`can't new-array
        // class 'I' (not an array)`），整类校验失败——webview $code$1
        // 的 `new-array v1, v0, I` 即此错，$code$0 因此查不到。
        // 结果类型本身就是数组类型（ir_verify 核 new_array 结果须为
        // 数组类型），直接取它的描述符；元素为空时退化为对象数组。
        std::string array_desc = ir_type_descriptor(inst.result.type);
        if (array_desc.empty()) array_desc = "[Ljava/lang/Object;";
        uint32_t off = 0;
        // D-INT-57: dest 是纯写（new-array 写结果），用 legalize_dest。
        uint16_t d = legalize_dest(dest, kScratch1);
        uint16_t l = legalize4(len, inst.operands[0].type, kScratch2);
        // 第 3 段 W4：off 在 legalize4 之后取。
        off = pc();
        emit(unit22c(kOpNewArray, d, l));
        emit(0);
        ref_fixups_.push_back(DexRefFixup{DexRefFixup::Kind::Type, off + 1,
                                          "", "", "", array_desc});
        if (d != dest) emit_move(dest, d, inst.result.type);
        return;
      }
      case IrOp::CheckCast: {
        // check-cast is 21c: unit0 = opcode | (A << 8) with A = the
        // object register (4-bit), unit1 = type index. The value
        // stays in place; move it to the result register when
        // different.
        if (inst.operands.empty()) return;
        uint16_t dest = result_reg(inst);
        uint16_t src = reg_for_value(inst.operands[0], kScratch0);
        std::string desc =
            class_descriptor(dotted_to_binary(inst.class_name));
        uint16_t s = legalize4(src, inst.operands[0].type, kScratch1);
        uint32_t off = pc();
        emit(unit21c(kOpCheckCast, s));
        emit(0);
        ref_fixups_.push_back(
            DexRefFixup{DexRefFixup::Kind::Type, off + 1, "", "", "", desc});
        if (s != dest) emit_move(dest, s, inst.result.type);
        return;
      }
      case IrOp::IsInstance: {
        if (inst.operands.empty()) return;
        uint16_t dest = result_reg(inst);
        uint16_t src = reg_for_value(inst.operands[0], kScratch0);
        std::string desc =
            class_descriptor(dotted_to_binary(inst.class_name));
        // 第 3 段 W4：off 在 legalize 之后取。D-INT-57：dest 是纯写
        // （instance-of 写结果），用 legalize_dest。
        uint16_t d = legalize_dest(dest, kScratch1);
        uint16_t s = legalize4(src, inst.operands[0].type, kScratch2);
        uint32_t off = pc();
        emit(unit22c(kOpInstanceOf, d, s));
        emit(0);
        ref_fixups_.push_back(
            DexRefFixup{DexRefFixup::Kind::Type, off + 1, "", "", "", desc});
        if (d != dest) emit_move(dest, d, inst.result.type);
        return;
      }
      case IrOp::Add:
      case IrOp::Sub:
      case IrOp::Mul:
      case IrOp::Div:
      case IrOp::Mod:
      case IrOp::And:
      case IrOp::Or:
      case IrOp::Xor:
      case IrOp::Shl:
      case IrOp::Shr:
      case IrOp::ShrU:
      case IrOp::BitAnd:
      case IrOp::BitOr:
        emit_arith(inst);
        return;
      case IrOp::Neg:
      case IrOp::Not:
        emit_unary(inst);
        return;
      case IrOp::Eq:
      case IrOp::Ne:
      case IrOp::Lt:
      case IrOp::Le:
      case IrOp::Gt:
      case IrOp::Ge:
        emit_compare(inst);
        return;
      case IrOp::Conv:
        emit_conv(inst);
        return;
      case IrOp::Call:
      case IrOp::CallVirtual:
      case IrOp::CallBinding:
      case IrOp::CallSuper:
        emit_invoke(inst);
        return;
      case IrOp::CallBuiltin:
      case IrOp::CallNative:
        error(inst.range,
              "运行时/内置调用无 DEX 形态（须进原生函数）");
        return;
      case IrOp::SynthNew:
        emit_synth_new(inst);
        return;
      case IrOp::Throw: {
        if (inst.operands.empty()) return;
        uint16_t v = reg_for_value(inst.operands[0], kScratch0);
        uint16_t r = legalize4(v, inst.operands[0].type, kScratch1);
        emit(unit11x(kOpThrow, r));
        return;
      }
      case IrOp::MoveException: {
        uint16_t dest = result_reg(inst);
        emit(unit11x(kOpMoveException, dest));
        return;
      }
      case IrOp::Jump: {
        if (inst.operands.empty() ||
            inst.operands[0].kind != IrValue::Kind::ConstInt)
          return;
        emit_goto(static_cast<uint32_t>(inst.operands[0].int_value),
                  inst.range);
        return;
      }
      case IrOp::Branch: {
        if (inst.operands.size() < 3) return;
        uint16_t cond = reg_for_value(inst.operands[0], kScratch0);
        uint32_t then_bb =
            static_cast<uint32_t>(inst.operands[1].int_value);
        uint32_t else_bb =
            static_cast<uint32_t>(inst.operands[2].int_value);
        // if-nez cond -> else_bb; fall through to then_bb.
        emit_branch_if_false(cond, else_bb, inst.range);
        emit_goto(then_bb, inst.range);
        return;
      }
      case IrOp::Return: {
        if (!inst.operands.empty() && has_return_reg_) {
          uint16_t src = reg_for_value(inst.operands[0], kScratch0);
          emit_move(return_reg_, src, inst.operands[0].type);
        }
        emit_goto_epilogue(inst.range);
        return;
      }
      case IrOp::CheckNull:
      case IrOp::CheckBounds:
        // Dalvik throws NullPointerException /
        // ArrayIndexOutOfBoundsException on the deref itself, so the
        // explicit check is redundant here (same exception type).
        return;
      case IrOp::LoadClass: {
        uint16_t dest = result_reg(inst);
        std::string desc =
            class_descriptor(dotted_to_binary(inst.class_name));
        // 第 3 段 W4：off 在 legalize 之后取。D-INT-57：dest 是纯写
        // （const-class 写结果），用 legalize_dest。
        uint16_t d = legalize_dest(dest, kScratch0);
        uint32_t off = pc();
        emit(unit21c(kOpConstClass, d));
        emit(0);
        ref_fixups_.push_back(
            DexRefFixup{DexRefFixup::Kind::Type, off + 1, "", "", "", desc});
        if (d != dest) emit_move(dest, d, inst.result.type);
        return;
      }
      case IrOp::CallCode:
        error(inst.range, "内部错误：CallCode 不应出现在 DEX 方法中");
        return;
      case IrOp::Suspend:
        // 第 4 阶段 C4/C13：Suspend 是状态机挂起点终结符，状态机不进
        // DEX（设计稿 §9.1/§10.3；与 Task 无 DEX 描述符一致）——DEX
        // 后端遇它即 TD-I-102（fail-closed，不静默跳过）。原生侧 isel
        // 把它展开为帧保存 + 返回序列（C5）。
        error(inst.range,
              "协程挂起点（Suspend）无 DEX 形态：状态机只由原生后端发射");
        return;
      case IrOp::Bitcast:
        // 第 4 阶段 Q_rsqrt（S4-Q-5 选 (c)）：DEX 只做移位，位重解释
        // （union 字段访问）先只做原生；DEX 方法内遇 Bitcast 报
        // TD-I-106（新码），不静默。error() 助手写死 TD-I-102，
        // 故直接调 diags_.error 并置 failed_。
        if (!failed_) {
          failed_ = true;
          diags_.error("TD-I-106",
                       "DEX 方法暂不支持位重解释（union 字段访问 / "
                       "bitcast）：请只在原生方法内使用联合",
                       inst.range);
        }
        return;
      case IrOp::Box:
      case IrOp::Unbox:
        error(inst.range, "装箱/拆箱无 DEX 形态（未使用）");
        return;
    }
  }

  // Register for an instruction's result temp.
  uint16_t result_reg(const IrInstruction& inst) {
    if (inst.result.kind != IrValue::Kind::Temp) return kScratch0;
    auto it = temp_reg_.find(inst.result.id);
    if (it == temp_reg_.end()) return kScratch0;
    return it->second;
  }

  void emit_goto_epilogue(const SourceRange& range) {
    note_position(range);
    uint32_t off = pc();
    emit(unit31t(kOpGoto16, 0));
    emit(0);
    branch_fixups_.push_back(
        BranchFixup{off, kEpilogueBlock, kOpGoto16});
  }

  static constexpr uint32_t kEpilogueBlock = 0xFFFFFFFE;

  void emit_field_access(const IrInstruction& inst, bool is_load) {
    // LoadField: result = operand[0].field_name, class_name = owner.
    // StoreField: operand[0].field_name = operand[1].
    // D-INT-56: the declaring class is rewritten to the carrier
    // Activity when the owner is an activity-chain class (its fields
    // are materialized there; the Tiecode class has no class_def).
    const IrValue& obj = inst.operands[0];
    uint16_t obj_reg = reg_for_value(obj, kScratch0);
    std::string class_desc = field_declaring_class(inst.class_name);
    std::string field_type;
    IrType value_type;
    if (is_load) {
      value_type = inst.result.type;
    } else {
      value_type = inst.operands[1].type;
    }
    // D-INT-74: 字段类型走载体重映射（与字段定义一致；见
    // field_type_descriptor）。
    field_type = field_type_descriptor(value_type);
    if (field_type.empty()) {
      error(inst.range, "字段类型无 DEX 描述符");
      return;
    }
    uint16_t op = 0;
    if (is_load) {
      op = field_get_opcode(value_type);
    } else {
      op = field_put_opcode(value_type);
    }
    uint32_t off = 0;
    if (is_load) {
      uint16_t dest = result_reg(inst);
      // D-INT-57: dest 是纯写（iget 写结果），用 legalize_dest。
      uint16_t d = legalize_dest(dest, kScratch1);
      uint16_t o = legalize4(obj_reg, obj.type, kScratch2);
      // 第 3 段 W4：off 须在 legalize4 之后取——legalize4 会发 move
      // 推进 pc；先取 off 会使字段引用 fixup 写到指令位（自验 29）。
      off = pc();
      emit(unit22c(op, d, o));
      emit(0);
      ref_fixups_.push_back(DexRefFixup{DexRefFixup::Kind::Field, off + 1,
                                        class_desc, inst.field_name,
                                        field_type, ""});
      if (d != dest) emit_move(dest, d, value_type);
    } else {
      uint16_t val = reg_for_value(inst.operands[1], kScratch1);
      uint16_t v = legalize4(val, value_type, kScratch1);
      uint16_t o = legalize4(obj_reg, obj.type, kScratch2);
      // iput is 22c: A = value, B = object. Wide values use the
      // same 4-bit fields (the pair's low register).
      // 第 3 段 W4：同上，off 在 legalize4 之后取。
      off = pc();
      emit(unit22c(op, v, o));
      emit(0);
      ref_fixups_.push_back(DexRefFixup{DexRefFixup::Kind::Field, off + 1,
                                        class_desc, inst.field_name,
                                        field_type, ""});
    }
  }

  void emit_static_access(const IrInstruction& inst, bool is_load) {
    // LoadStatic: result = symbol (static field "Class.field").
    // StoreStatic: symbol = operand[0].
    std::string symbol = inst.symbol;
    size_t dot = symbol.rfind('.');
    if (dot == std::string::npos) {
      error(inst.range, "静态字段符号非法: " + symbol);
      return;
    }
    std::string class_desc =
        class_descriptor(dotted_to_binary(symbol.substr(0, dot)));
    std::string field_name = symbol.substr(dot + 1);
    IrType value_type =
        is_load ? inst.result.type : inst.operands[0].type;
    std::string field_type = ir_type_descriptor(value_type);
    if (field_type.empty()) {
      error(inst.range, "静态字段类型无 DEX 描述符");
      return;
    }
    uint16_t op = 0;
    if (is_load) {
      op = static_get_opcode(value_type);
    } else {
      op = static_put_opcode(value_type);
    }
    uint32_t off = 0;
    if (is_load) {
      uint16_t dest = result_reg(inst);
      // D-INT-57: dest 是纯写（sget 写结果），用 legalize_dest。
      uint16_t d = legalize_dest(dest, kScratch0);
      // 第 3 段 W4：off 须在 legalize4 之后取（同 emit_field_access）。
      off = pc();
      emit(unit21c(op, d));
      emit(0);
      ref_fixups_.push_back(DexRefFixup{DexRefFixup::Kind::Field, off + 1,
                                        class_desc, field_name, field_type,
                                        ""});
      if (d != dest) emit_move(dest, d, value_type);
    } else {
      uint16_t val = reg_for_value(inst.operands[0], kScratch0);
      uint16_t v = legalize4(val, value_type, kScratch1);
      // 第 3 段 W4：同上，off 在 legalize4 之后取。
      off = pc();
      emit(unit21c(op, v));
      emit(0);
      ref_fixups_.push_back(DexRefFixup{DexRefFixup::Kind::Field, off + 1,
                                        class_desc, field_name, field_type,
                                        ""});
    }
  }

  void emit_elem_access(const IrInstruction& inst, bool is_load) {
    // LoadElem: result = operand[0][operand[1]].
    // StoreElem: operand[0][operand[1]] = operand[2].
    uint16_t arr = reg_for_value(inst.operands[0], kScratch0);
    uint16_t idx = reg_for_value(inst.operands[1], kScratch1);
    IrType elem_type;
    if (is_load) {
      elem_type = inst.result.type;
    } else {
      elem_type = inst.operands[2].type;
    }
    uint16_t op = is_load ? elem_get_opcode(elem_type)
                          : elem_put_opcode(elem_type);
    if (is_load) {
      uint16_t dest = result_reg(inst);
      // D-INT-57: dest 是纯写（aget 写结果），用 legalize_dest。
      uint16_t d = legalize_dest(dest, kScratch2);
      uint16_t a = legalize4(arr, inst.operands[0].type, kScratch0);
      uint16_t i = legalize4(idx, inst.operands[1].type, kScratch1);
      // aget is 23x: unit0 = opcode | (AA << 8), unit1 = BB | (CC << 8).
      emit(unit23x_b(op, d));
      emit(static_cast<uint16_t>(a | (i << 8)));
      if (d != dest) emit_move(dest, d, elem_type);
    } else {
      uint16_t val = reg_for_value(inst.operands[2], kScratch2);
      uint16_t a = legalize4(arr, inst.operands[0].type, kScratch0);
      uint16_t i = legalize4(idx, inst.operands[1].type, kScratch1);
      uint16_t v = legalize4(val, elem_type, kScratch2);
      // aput is 23x: unit0 = opcode | (AA << 8), unit1 = BB | (CC << 8).
      emit(unit23x_b(op, v));
      emit(static_cast<uint16_t>(a | (i << 8)));
    }
  }

  uint16_t field_get_opcode(const IrType& t) {
    if (is_wide(t)) return kOpIgetWide;
    if (is_reference(t)) return kOpIgetObject;
    switch (t.kind) {
      case IrTypeKind::Bool: return kOpIgetBoolean;
      case IrTypeKind::I8:
      case IrTypeKind::U8: return kOpIgetByte;
      case IrTypeKind::I16:
      case IrTypeKind::U16: return kOpIgetShort;
      default: return kOpIget;
    }
  }
  uint16_t field_put_opcode(const IrType& t) {
    if (is_wide(t)) return kOpIputWide;
    if (is_reference(t)) return kOpIputObject;
    switch (t.kind) {
      case IrTypeKind::Bool: return kOpIputBoolean;
      case IrTypeKind::I8:
      case IrTypeKind::U8: return kOpIputByte;
      case IrTypeKind::I16:
      case IrTypeKind::U16: return kOpIputShort;
      default: return kOpIput;
    }
  }
  uint16_t static_get_opcode(const IrType& t) {
    if (is_wide(t)) return kOpSgetWide;
    if (is_reference(t)) return kOpSgetObject;
    switch (t.kind) {
      case IrTypeKind::Bool: return kOpSgetBoolean;
      case IrTypeKind::I8:
      case IrTypeKind::U8: return kOpSgetByte;
      case IrTypeKind::I16:
      case IrTypeKind::U16: return kOpSgetShort;
      default: return kOpSget;
    }
  }
  uint16_t static_put_opcode(const IrType& t) {
    if (is_wide(t)) return kOpSputWide;
    if (is_reference(t)) return kOpSputObject;
    switch (t.kind) {
      case IrTypeKind::Bool: return kOpSputBoolean;
      case IrTypeKind::I8:
      case IrTypeKind::U8: return kOpSputByte;
      case IrTypeKind::I16:
      case IrTypeKind::U16: return kOpSputShort;
      default: return kOpSput;
    }
  }
  uint16_t elem_get_opcode(const IrType& t) {
    if (is_wide(t)) return kOpAgetWide;
    if (is_reference(t)) return kOpAgetObject;
    switch (t.kind) {
      case IrTypeKind::Bool: return kOpAgetBoolean;
      case IrTypeKind::I8:
      case IrTypeKind::U8: return kOpAgetByte;
      case IrTypeKind::I16:
      case IrTypeKind::U16: return kOpAgetShort;
      default: return kOpAget;
    }
  }
  uint16_t elem_put_opcode(const IrType& t) {
    if (is_wide(t)) return kOpAputWide;
    if (is_reference(t)) return kOpAputObject;
    switch (t.kind) {
      case IrTypeKind::Bool: return kOpAputBoolean;
      case IrTypeKind::I8:
      case IrTypeKind::U8: return kOpAputByte;
      case IrTypeKind::I16:
      case IrTypeKind::U16: return kOpAputShort;
      default: return kOpAput;
    }
  }

  void emit_arith(const IrInstruction& inst) {
    if (inst.operands.size() < 2) return;
    const IrType& rt = inst.result.type;
    uint16_t dest = result_reg(inst);
    uint16_t lhs = reg_for_value(inst.operands[0], kScratch0);
    uint16_t rhs = reg_for_value(inst.operands[1], kScratch1);
    uint16_t op = arith_opcode(inst.op, rt);
    if (op == 0) {
      error(inst.range, "不支持的算术运算");
      return;
    }
    // 23x: unit0 = opcode | (AA << 8), unit1 = BB | (CC << 8).
    // AA = dest, BB = lhs, CC = rhs. All three are 8-bit fields in
    // 23x, so no 4-bit legalization is needed.
    uint16_t d = dest;
    uint16_t l = lhs;
    uint16_t r = rhs;
    // Wide operands must be even-aligned pairs (allocator guarantees
    // it); the 23x fields hold the low register.
    emit(unit23x_b(op, d));
    emit(static_cast<uint16_t>(l | (r << 8)));
  }

  uint16_t arith_opcode(IrOp op, const IrType& rt) {
    bool is_long = rt.kind == IrTypeKind::I64 || rt.kind == IrTypeKind::U64;
    bool is_float = rt.kind == IrTypeKind::F32;
    bool is_double = rt.kind == IrTypeKind::F64;
    switch (op) {
      case IrOp::Add:
        if (is_long) return kOpAddLong;
        if (is_float) return kOpAddFloat;
        if (is_double) return kOpAddDouble;
        return kOpAddInt;
      case IrOp::Sub:
        if (is_long) return kOpSubLong;
        if (is_float) return kOpSubFloat;
        if (is_double) return kOpSubDouble;
        return kOpSubInt;
      case IrOp::Mul:
        if (is_long) return kOpMulLong;
        if (is_float) return kOpMulFloat;
        if (is_double) return kOpMulDouble;
        return kOpMulInt;
      case IrOp::Div:
        if (is_long) return kOpDivLong;
        if (is_float) return kOpDivFloat;
        if (is_double) return kOpDivDouble;
        return kOpDivInt;
      case IrOp::Mod:
        if (is_long) return kOpRemLong;
        if (is_float) return kOpRemFloat;
        if (is_double) return kOpRemDouble;
        return kOpRemInt;
      case IrOp::And:
        if (is_long) return kOpAndLong;
        return kOpAndInt;
      case IrOp::Or:
        if (is_long) return kOpOrLong;
        return kOpOrInt;
      case IrOp::BitAnd:
        if (is_long) return kOpAndLong;
        return kOpAndInt;
      case IrOp::BitOr:
        if (is_long) return kOpOrLong;
        return kOpOrInt;
      case IrOp::Xor:
        if (is_long) return kOpXorLong;
        return kOpXorInt;
      case IrOp::Shl:
        if (is_long) return kOpShlLong;
        return kOpShlInt;
      case IrOp::Shr:
        // `>>` 跟左操作数符号（S4-Q-2(a)）：结果类型即左操作数类型，
        // 无符号整数型用 ushr、有符号用 shr。
        if (is_long) {
          return is_unsigned_result(rt) ? kOpUshrLong : kOpShrLong;
        }
        return is_unsigned_result(rt) ? kOpUshrInt : kOpShrInt;
      case IrOp::ShrU:
        // @code `>>>`：恒为无符号右移（R-Q-4 补齐）。
        if (is_long) return kOpUshrLong;
        return kOpUshrInt;
      default:
        return 0;
    }
  }

  void emit_unary(const IrInstruction& inst) {
    if (inst.operands.empty()) return;
    const IrType& rt = inst.result.type;
    uint16_t dest = result_reg(inst);
    uint16_t src = reg_for_value(inst.operands[0], kScratch0);
    uint16_t op = 0;
    if (inst.op == IrOp::Neg) {
      switch (rt.kind) {
        case IrTypeKind::I64:
        case IrTypeKind::U64: op = kOpNegLong; break;
        case IrTypeKind::F32: op = kOpNegFloat; break;
        case IrTypeKind::F64: op = kOpNegDouble; break;
        default: op = kOpNegInt; break;
      }
    } else {  // Not: int -> xor with -1; long -> not-long; bool -> xor 1.
      if (rt.kind == IrTypeKind::I64 || rt.kind == IrTypeKind::U64) {
        op = kOpNotLong;
      } else {
        // not-int is `xor-int dest, src, -1` — but there is no
        // not-int for 32-bit; use xor-int with a -1 constant.
        // Emit: const/4 v2, -1; xor-int dest, src, v2.
        emit(unit11n(kOpConst4, kScratch2, 0xF));
        uint16_t d = dest;
        emit(unit23x_b(kOpXorInt, d));
        emit(static_cast<uint16_t>(src | (kScratch2 << 8)));
        return;
      }
    }
    // 12x: unit0 = opcode | (AA << 8) | (BB << 12).
    // D-INT-57: dest 是纯写（一元运算写结果），用 legalize_dest
    // （overlay $code$0 @0x3e/0x44/0x4a 的 neg-int 同款预读）。
    uint16_t d = legalize_dest(dest, kScratch1);
    uint16_t s = legalize4(src, inst.operands[0].type, kScratch2);
    emit(unit12x(op, d, s));
    if (d != dest) emit_move(dest, d, rt);
  }

  // Value-producing comparison (Eq/Ne/Lt/Le/Gt/Ge): emit the
  // comparison as branches that set the result to 1 or 0.
  //   const/4 dest, 0; <compare>; if-<cond> L1; const/4 dest, 1; L1:
  // The branch target is the instruction after the const/4 1, so
  // the offset is 2 units (the const/4 1 is 1 unit + the branch is
  // 2 units... computed via a fixup to a synthetic label).
  void emit_compare(const IrInstruction& inst) {
    if (inst.operands.size() < 2) return;
    const IrType& lt = inst.operands[0].type;
    uint16_t dest = result_reg(inst);
    // Float/double/long comparisons produce an int via cmp*.
    if (is_float_type(lt) || lt.kind == IrTypeKind::I64 ||
        lt.kind == IrTypeKind::U64) {
      emit_cmp_compare(inst);
      return;
    }
    uint16_t lhs = reg_for_value(inst.operands[0], kScratch0);
    uint16_t rhs = reg_for_value(inst.operands[1], kScratch1);
    uint16_t if_op = compare_branch_opcode(inst.op);
    // D-INT-89: 比较结果极性。先假定真（const/4 dest, 1），条件
    // 成立时分支跳过 const/4 dest, 0，dest 保持 1；条件不成立时
    // 落到 const/4 dest, 0。旧版先写 0 再写 1，条件成立时跳过
    // 1 得 0、条件不成立得 1，整个比较取反（$code$1 的 sy==0 /
    // vh==dh 与 $3.run 的 ch2==0 在真机上读数全反）。
    // const/4 dest, 1. D-INT-57: dest 是纯写（比较写结果），用
    // legalize_dest。
    uint16_t d = legalize_dest(dest, kScratch2);
    emit(unit11n(kOpConst4, d, 1));
    // if-<cond> lhs, rhs, L1 (2 units, fixup to the next pc + 1)
    uint16_t l = legalize4(lhs, lt, kScratch0);
    uint16_t r = legalize4(rhs, inst.operands[1].type, kScratch1);
    uint32_t branch_off = pc();
    emit(unit22t(if_op, l, r));
    emit(0);
    // const/4 dest, 0
    emit(unit11n(kOpConst4, d, 0));
    // Patch the branch to here (the instruction after const/4 0).
    uint32_t target = pc();
    int32_t off = static_cast<int32_t>(target) -
                  static_cast<int32_t>(branch_off);
    code_[branch_off + 1] = static_cast<uint16_t>(off & 0xFFFF);
    if (d != dest) emit_move(dest, d, inst.result.type);
    (void)branch_off;
  }

  uint16_t compare_branch_opcode(IrOp op) {
    switch (op) {
      case IrOp::Eq: return kOpIfEq;
      case IrOp::Ne: return kOpIfNe;
      case IrOp::Lt: return kOpIfLt;
      case IrOp::Ge: return kOpIfGe;
      case IrOp::Gt: return kOpIfGt;
      case IrOp::Le: return kOpIfLe;
      default: return kOpIfEq;
    }
  }

  // Long/float/double comparison: cmp* -> int, then if-nez -> 0/1.
  void emit_cmp_compare(const IrInstruction& inst) {
    const IrType& lt = inst.operands[0].type;
    uint16_t dest = result_reg(inst);
    uint16_t lhs = reg_for_value(inst.operands[0], kScratch0);
    uint16_t rhs = reg_for_value(inst.operands[1], kScratch1);
    uint16_t cmp_op = 0;
    if (lt.kind == IrTypeKind::F32) {
      cmp_op = inst.op == IrOp::Lt || inst.op == IrOp::Le ||
                       inst.op == IrOp::Ne
                   ? kOpCmplFloat
                   : kOpCmpgFloat;
    } else if (lt.kind == IrTypeKind::F64) {
      cmp_op = inst.op == IrOp::Lt || inst.op == IrOp::Le ||
                       inst.op == IrOp::Ne
                   ? kOpCmplDouble
                   : kOpCmpgDouble;
    } else {
      cmp_op = kOpCmpLong;
    }
    // cmp* is 23x: dest, lhs, rhs (8-bit fields).
    uint16_t tmp = kScratch2;
    emit(unit23x_b(cmp_op, tmp));
    emit(static_cast<uint16_t>(lhs | (rhs << 8)));
    // Now compare tmp against 0 with the integer branch.
    uint16_t if_op = compare_branch_opcode(inst.op);
    // D-INT-89: 极性同 emit_compare（先假定真写 1，条件成立跳过
    // 写 0）。旧版先写 0 再写 1，比较结果取反。
    // D-INT-57: dest 是纯写（cmp 比较写结果），用 legalize_dest。
    uint16_t d = legalize_dest(dest, kScratch1);
    emit(unit11n(kOpConst4, d, 1));
    // if-<cond> tmp, 0, L1 — but if-* compares two registers; use
    // a zero register (const/4 v0, 0 is already there... use scratch).
    emit(unit11n(kOpConst4, kScratch0, 0));
    uint32_t branch_off = pc();
    emit(unit22t(if_op, tmp, kScratch0));
    emit(0);
    emit(unit11n(kOpConst4, d, 0));
    uint32_t target = pc();
    int32_t off = static_cast<int32_t>(target) -
                  static_cast<int32_t>(branch_off);
    code_[branch_off + 1] = static_cast<uint16_t>(off & 0xFFFF);
    if (d != dest) emit_move(dest, d, inst.result.type);
  }

  void emit_conv(const IrInstruction& inst) {
    if (inst.operands.empty()) return;
    const IrType& src_t = inst.operands[0].type;
    const IrType& dst_t = inst.result.type;
    uint16_t dest = result_reg(inst);
    uint16_t src = reg_for_value(inst.operands[0], kScratch0);
    uint16_t op = conv_opcode(src_t, dst_t);
    if (op == 0) {
      // Same-kind or reference conversion: a move (or no-op).
      emit_move(dest, src, dst_t);
      return;
    }
    // D-INT-57: dest 是纯写（转换写结果），用 legalize_dest。
    uint16_t d = legalize_dest(dest, kScratch1);
    uint16_t s = legalize4(src, src_t, kScratch2);
    emit(unit12x(op, d, s));
    if (d != dest) emit_move(dest, d, dst_t);
  }

  uint16_t conv_opcode(const IrType& src, const IrType& dst) {
    auto is_int = [](const IrType& t) {
      return t.kind == IrTypeKind::I32 || t.kind == IrTypeKind::U32 ||
             t.kind == IrTypeKind::I16 || t.kind == IrTypeKind::U16 ||
             t.kind == IrTypeKind::I8 || t.kind == IrTypeKind::U8 ||
             t.kind == IrTypeKind::Bool;
    };
    if (is_int(src) && dst.kind == IrTypeKind::I64) return kOpIntToLong;
    if (is_int(src) && dst.kind == IrTypeKind::F32) return kOpIntToFloat;
    if (is_int(src) && dst.kind == IrTypeKind::F64) return kOpIntToDouble;
    if (src.kind == IrTypeKind::I64 && is_int(dst)) return kOpLongToInt;
    if (src.kind == IrTypeKind::I64 && dst.kind == IrTypeKind::F32)
      return kOpLongToFloat;
    if (src.kind == IrTypeKind::I64 && dst.kind == IrTypeKind::F64)
      return kOpLongToDouble;
    if (src.kind == IrTypeKind::F32 && is_int(dst)) return kOpFloatToInt;
    if (src.kind == IrTypeKind::F32 && dst.kind == IrTypeKind::I64)
      return kOpFloatToLong;
    if (src.kind == IrTypeKind::F32 && dst.kind == IrTypeKind::F64)
      return kOpFloatToDouble;
    if (src.kind == IrTypeKind::F64 && is_int(dst)) return kOpDoubleToInt;
    if (src.kind == IrTypeKind::F64 && dst.kind == IrTypeKind::I64)
      return kOpDoubleToLong;
    if (src.kind == IrTypeKind::F64 && dst.kind == IrTypeKind::F32)
      return kOpDoubleToFloat;
    if (is_int(src) && dst.kind == IrTypeKind::I8) return kOpIntToByte;
    if (is_int(src) && dst.kind == IrTypeKind::U16) return kOpIntToChar;
    if (is_int(src) &&
        (dst.kind == IrTypeKind::I16 || dst.kind == IrTypeKind::U16))
      return kOpIntToShort;
    return 0;
  }

  void emit_invoke(const IrInstruction& inst) {
    // Resolve the method ref (class, name, descriptor) + kind.
    std::string class_desc;
    std::string method_name;
    std::string descriptor;
    uint16_t op35 = 0;
    uint16_t op_range = 0;
    bool is_static = false;
    if (!resolve_invoke(inst, class_desc, method_name, descriptor, op35,
                        op_range, is_static)) {
      return;  // error already reported
    }
    // Argument registers are assigned inside emit_invoke_call (in order;
    // operands[0] is the receiver for instance calls), because the
    // materialization must stay adjacent to the invoke: see D-INT-51.
    emit_invoke_call(inst, class_desc, method_name, descriptor, op35,
                     op_range, inst.operands);
  }

  // Resolve an invoke instruction to a method ref. Returns false on
  // error (diagnostic already reported).
  //
  // 第 3 段 W4：绑定调用的重载决议。binding_id 只含类序号+方法名，
  // 同名重载须按实参挑（new NumberFormatException("bad") 的 <init>
  // 有 ()V 与 (String)V 两个重载；按名取首个会错成 ()V，自验 48
  // 报参数个数不符）。按元数过滤（实例调用 operands 含接收者），
  // 再按类型相容打分：精确匹配最高，String→CharSequence/Object、
  // 子类→父类、数值加宽次之；无元数匹配时回退到首个同名方法。
  const MethodInfo* resolve_binding_overload(
      const ClassRecord& rec, const std::string& member,
      const IrInstruction& inst) const {
    if (bindings_ == nullptr) return nullptr;
    std::vector<const MethodInfo*> cands;
    for (const auto& m : rec.methods)
      if (m.name == member) cands.push_back(&m);
    if (cands.empty()) return nullptr;
    if (cands.size() == 1) return cands[0];
    // Arg types: operands[0] is the receiver for an instance call.
    auto arg_score = [&](const MethodInfo* m) -> int {
      size_t want_ops = m->param_types.size() + (m->is_static ? 0 : 1);
      if (inst.operands.size() != want_ops) return -1000;
      int score = 0;
      size_t base = m->is_static ? 0 : 1;
      for (size_t i = 0; i < m->param_types.size(); ++i) {
        std::string arg_desc =
            ir_type_descriptor(inst.operands[base + i].type);
        std::string param_desc = m->param_types[i].ToDescriptor();
        if (arg_desc == param_desc) {
          score += 10;
        } else if (arg_desc == "Ljava/lang/String;" &&
                   (param_desc == "Ljava/lang/CharSequence;" ||
                    param_desc == "Ljava/lang/Object;")) {
          score += 5;  // String 实现了 CharSequence；一切皆 Object
        } else if (arg_desc.size() > 1 && arg_desc[0] == 'L' &&
                   param_desc.size() > 1 && param_desc[0] == 'L') {
          std::string arg_bin =
              arg_desc.substr(1, arg_desc.size() - 2);
          std::string param_bin =
              param_desc.substr(1, param_desc.size() - 2);
          if (bindings_->is_subtype_of(arg_bin, param_bin))
            score += 5;
          else
            return -1000;
        } else if ((arg_desc == "I" &&
                    (param_desc == "J" || param_desc == "F" ||
                     param_desc == "D")) ||
                   (arg_desc == "F" && param_desc == "D")) {
          score += 3;  // 数值加宽
        } else {
          return -1000;
        }
      }
      return score;
    };
    const MethodInfo* best = nullptr;
    int best_score = -1000;
    for (const MethodInfo* m : cands) {
      int s = arg_score(m);
      if (s > best_score) {
        best_score = s;
        best = m;
      }
    }
    if (best != nullptr && best_score > -1000) return best;
    return cands[0];  // 无元数/类型匹配：回退到首个同名方法（旧行为）
  }

  bool resolve_invoke(const IrInstruction& inst, std::string& class_desc,
                      std::string& method_name, std::string& descriptor,
                      uint16_t& op35, uint16_t& op_range, bool& is_static) {
    if (inst.op == IrOp::CallBinding) {
      // symbol = "bind<N>:<member>"; resolve via the binding table.
      if (bindings_ == nullptr) {
        error(inst.range, "绑定调用须有绑定表");
        return false;
      }
      const std::string& sym = inst.symbol;
      size_t colon = sym.find(':');
      if (colon == std::string::npos) {
        error(inst.range, "绑定调用符号非法: " + sym);
        return false;
      }
      std::string member = sym.substr(colon + 1);
      // Find the class + method by binding id: scan the table.
      const BindingTable& table = *bindings_;
      const ClassRecord* found_cls = nullptr;
      const MethodInfo* found_m = nullptr;
      // 第 3 段 W4：binding_id 的 N 是类序号（bind<N>:成员），直接按
      // 序号取类。接收者类型法对结绳类接收者失效（接收者是结绳类，
      // 方法定义在 Java 父类上，如 #this.setTitle：接收者是 代码演示，
      // setTitle 在 android/app/Activity 上）；序号法不受接收者影响。
      if (sym.compare(0, 4, "bind") == 0 && colon > 4) {
        std::string num = sym.substr(4, colon - 4);
        bool all_digits = !num.empty();
        for (char c : num)
          if (c < '0' || c > '9') all_digits = false;
        if (all_digits) {
          size_t idx = static_cast<size_t>(std::stoull(num));
          if (idx < table.classes().size()) {
            const ClassRecord* rec = &table.classes()[idx];
            if (const MethodInfo* m = resolve_binding_overload(*rec, member, inst)) {
              found_cls = rec;
              found_m = m;
            }
          }
        }
      }
      if (found_m == nullptr) {
        // Fallback: the binding id's class is the receiver's class (for
        // an instance call) or the enclosing class (for a static call).
        // Resolve via the signature + receiver type instead: the
        // receiver (operands[0]) gives the class for instance calls.
        std::string recv_binary;
        if (!inst.operands.empty() &&
            (inst.operands[0].type.kind == IrTypeKind::Class ||
             inst.operands[0].type.kind == IrTypeKind::Object)) {
          recv_binary = dotted_to_binary(inst.operands[0].type.qualified_name);
        }
        if (!recv_binary.empty()) {
          if (const ClassRecord* rec = table.find_class(recv_binary)) {
            if (const MethodInfo* m = resolve_binding_overload(*rec, member, inst)) {
              found_cls = rec;
              found_m = m;
            }
          }
        }
      }
      if (found_m == nullptr) {
        // Static call (no receiver) or a class receiver: search by
        // member name across the table is ambiguous; use the
        // signature's class from the instruction's class_name when
        // present, else fail.
        if (!inst.class_name.empty()) {
          if (const ClassRecord* rec =
                  table.find_class(dotted_to_binary(inst.class_name))) {
            if (const MethodInfo* m = resolve_binding_overload(*rec, member, inst)) {
              found_cls = rec;
              found_m = m;
            }
          }
        }
      }
      if (found_m == nullptr) {
        error(inst.range, "绑定调用无法决议方法: " + sym);
        return false;
      }
      class_desc = class_descriptor(found_cls->binary_name);
      method_name = member;
      descriptor = found_m->descriptor;
      is_static = found_m->is_static;
      if (member == "<init>") {
        op35 = kOpInvokeDirect;
        op_range = kOpInvokeDirectRange;
      } else if (is_static) {
        op35 = kOpInvokeStatic;
        op_range = kOpInvokeStaticRange;
      } else if (found_cls->is_interface) {
        op35 = kOpInvokeInterface;
        op_range = kOpInvokeInterfaceRange;
      } else {
        op35 = kOpInvokeVirtual;
        op_range = kOpInvokeVirtualRange;
      }
      return true;
    }
    if (inst.op == IrOp::CallSuper) {
      // super.<方法>: the receiver is operands[0]; the class is the
      // enclosing class's super (fn.class_name's base). The method
      // name is inst.symbol; the descriptor is inst.signature.
      if (inst.operands.empty()) {
        error(inst.range, "super 调用无接收者");
        return false;
      }
      std::string super_binary;
      // D-INT-55: a lifecycle override is emitted onto the carrier
      // Activity (TieDirectActivity), whose DEX superclass is the
      // carrier's direct super (NativeActivity), NOT the source
      // class's Tiecode base (结绳.安卓.活动, which has no class_def
      // in the DEX: ART rejects the invoke-super at verification and
      // the app never starts). The caller (synth_classes) supplies
      // that super via the context; without it the compile fails
      // closed instead of silently emitting the unresolvable ref.
      if (fn_.is_lifecycle_override) {
        if (context_ == nullptr ||
            context_->lifecycle_super_binary.empty()) {
          error(inst.range,
                "生命周期覆写的 super 调用缺少载体父类上下文（D-INT-55）");
          return false;
        }
        super_binary = context_->lifecycle_super_binary;
      } else {
        // The enclosing class is fn.class_name; its super is resolved
        // via the module's class table.
        for (const IrClass& cls : module_.classes) {
          if (cls.qualified_name == fn_.class_name) {
            super_binary = dotted_to_binary(cls.base_name);
            break;
          }
        }
        if (super_binary.empty() && bindings_ != nullptr) {
          // The enclosing class may be a synthetic class (its super is
          // in the module's synthetic_classes).
          for (const IrSyntheticClass& sc : module_.synthetic_classes) {
            if (sc.qualified_name == fn_.class_name) {
              super_binary = dotted_to_binary(sc.super_name);
              break;
            }
          }
        }
      }
      if (super_binary.empty()) {
        error(inst.range, "super 调用无法确定父类");
        return false;
      }
      class_desc = class_descriptor(super_binary);
      method_name = inst.symbol;
      descriptor = ir_signature_descriptor(inst.signature);
      if (descriptor.empty()) {
        error(inst.range, "super 调用签名无 DEX 描述符");
        return false;
      }
      op35 = kOpInvokeSuper;
      op_range = kOpInvokeSuperRange;
      is_static = false;
      return true;
    }
    if (inst.op == IrOp::CallVirtual) {
      // A virtual call on a Tiecode class (vtable slot) has no DEX
      // form (the method is native); on a Java class, resolve via
      // the receiver type + symbol.
      if (inst.operands.empty()) {
        error(inst.range, "虚调用无接收者");
        return false;
      }
      const IrType& recv = inst.operands[0].type;
      if (recv.kind != IrTypeKind::Class) {
        error(inst.range, "虚调用接收者须为类类型");
        return false;
      }
      // Tiecode class (in the module) => native method, no DEX form.
      for (const IrClass& cls : module_.classes) {
        if (cls.qualified_name == recv.qualified_name) {
          error(inst.range,
                "结绳类虚方法调用无 DEX 形态（须进原生函数）");
          return false;
        }
      }
      std::string binary = dotted_to_binary(recv.qualified_name);
      class_desc = class_descriptor(binary);
      method_name = inst.symbol;
      descriptor = ir_signature_descriptor(inst.signature);
      if (descriptor.empty()) {
        error(inst.range, "虚调用签名无 DEX 描述符");
        return false;
      }
      op35 = kOpInvokeVirtual;
      op_range = kOpInvokeVirtualRange;
      is_static = false;
      return true;
    }
    // Call (a static Tiecode function): native only.
    error(inst.range, "结绳函数调用无 DEX 形态（须进原生函数）");
    return false;
  }

  void emit_invoke_call(const IrInstruction& inst,
                        const std::string& class_desc,
                        const std::string& method_name,
                        const std::string& descriptor, uint16_t op35,
                        uint16_t op_range,
                        const std::vector<IrValue>& operands) {
    // D-INT-51: the invoke's argument registers must be pairwise
    // distinct at the invoke, each holding the value of its own
    // operand. The old code materialized every operand through the
    // single scratch v0 (reg_for_value(v, kScratch0)) before the
    // invoke, so two constant operands overwrote each other in v0 —
    // tts $code$1 speak("你好", 0, bundle, "u1") read v0 three times
    // (const-string, const/4, const-string) and ART rejected the
    // method at the invoke with "register v0 has type String but
    // expected Integer" — and the 35c legalization of a >= 16 receiver
    // into v0 clobbered a constant already sitting there (overlay
    // $code$0 getSystemService("window"): "register v0 has type
    // Context but expected String"). The host verifier does no
    // register type tracking, so it never caught either.
    // Only 3 scratch registers exist (v0-v2); a 35c invoke needs one
    // per constant operand plus one per operand whose own register is
    // >= 16 (35c legalization). When they do not suffice, use /range,
    // where each operand is materialized and copied into the invoke
    // area one at a time, so a single scratch register is enough.
    // Materialization stays inside this function, adjacent to the
    // invoke — never precomputed into arg_regs by the caller.
    auto needs_scratch = [](const IrValue& v) {
      switch (v.kind) {
        case IrValue::Kind::ConstInt:
        case IrValue::Kind::ConstBool:
        case IrValue::Kind::ConstNull:
        case IrValue::Kind::ConstFloat:
        case IrValue::Kind::StringLit:
          return true;
        default:
          return false;
      }
    };
    size_t n = operands.size();
    // Scratch plan for a 35c invoke: one scratch register per constant
    // operand, one per operand whose own register is >= 16 (35c
    // legalization); a wide value takes two consecutive scratch regs
    // starting at an even register. Only v0-v2 exist, so the plan is a
    // simulation over the operands in order; it fails when the cursor
    // would run past v2. scratch_for[i] is the assigned scratch reg
    // (or -1 when the operand needs none).
    std::vector<int> scratch_for(n, -1);
    bool use_35c = n <= 5;
    if (use_35c) {
      size_t cursor = 0;
      for (size_t i = 0; i < n; ++i) {
        bool wide = is_wide(operands[i].type);
        bool need = needs_scratch(operands[i]);
        if (!need) {
          uint16_t r = reg_for_value(operands[i], kScratch0);
          need = r >= 16;
        }
        if (!need) continue;
        if (wide && (cursor & 1) != 0) ++cursor;
        if (cursor + (wide ? 2 : 1) > 3) {
          use_35c = false;
          break;
        }
        scratch_for[i] = static_cast<int>(cursor);
        cursor += wide ? 2 : 1;
      }
    }
    uint32_t off = pc();
    if (use_35c) {
      // Materialize constants into their assigned scratch regs;
      // Temp/Param/Slot keep their own register; >= 16 own registers
      // are legalized into their assigned scratch regs. All scratch
      // regs are pairwise distinct by construction.
      std::vector<uint16_t> regs35;
      for (size_t i = 0; i < n; ++i) {
        uint16_t r = 0;
        if (needs_scratch(operands[i])) {
          r = reg_for_value(operands[i],
                            static_cast<uint16_t>(scratch_for[i]));
        } else {
          r = reg_for_value(operands[i], kScratch0);
        }
        if (scratch_for[i] >= 0 && !needs_scratch(operands[i])) {
          emit_move(static_cast<uint16_t>(scratch_for[i]), r,
                    operands[i].type);
          r = static_cast<uint16_t>(scratch_for[i]);
        }
        regs35.push_back(r);
      }
      // Recompute the invoke offset (the legalizing moves shifted pc).
      off = pc();
      uint16_t g = n >= 5 ? regs35[4] : 0;
      emit(unit35c(op35, static_cast<int>(n), g));
      emit(0);  // method ref, patched by the fill step
      uint16_t c = n >= 1 ? regs35[0] : 0;
      uint16_t d = n >= 2 ? regs35[1] : 0;
      uint16_t e = n >= 3 ? regs35[2] : 0;
      uint16_t f = n >= 4 ? regs35[3] : 0;
      emit(unit35c_regs(c, d, e, f));
      ref_fixups_.push_back(DexRefFixup{DexRefFixup::Kind::Method, off + 1,
                                        class_desc, method_name, descriptor,
                                        ""});
    } else {
      // /range: materialize and copy one operand at a time into the
      // invoke area (wide args occupy two consecutive registers).
      uint16_t area = invoke_area_base_;
      for (size_t i = 0; i < n; ++i) {
        uint16_t r = reg_for_value(operands[i], kScratch0);
        emit_move(area, r, operands[i].type);
        area = static_cast<uint16_t>(
            area + (is_wide(operands[i].type) ? 2 : 1));
      }
      uint16_t total = static_cast<uint16_t>(area - invoke_area_base_);
      off = pc();
      emit(unit3rc(op_range, total));
      emit(0);
      emit(invoke_area_base_);
      ref_fixups_.push_back(DexRefFixup{DexRefFixup::Kind::Method, off + 1,
                                        class_desc, method_name, descriptor,
                                        ""});
    }
    // move-result* (when the call has a non-void result).
    // Stage-3 W10: the move-result operand is a 4-bit register, so a
    // result in a register >= 16 must go through a scratch -- but the
    // move-result must IMMEDIATELY follow the invoke (dex_verify
    // item 62), so the scratch move has to come AFTER it, not
    // before: the old legalize4(dest, ...) call emitted a move
    // between the invoke and the move-result whenever dest >= 16
    // (exposed when a new CheckCast result temp shifted register
    // allocation in an overlay $code method).
    if (inst.result.kind == IrValue::Kind::Temp &&
        inst.signature.return_type.kind != IrTypeKind::Void) {
      uint16_t dest = result_reg(inst);
      const IrType& rt = inst.signature.return_type;
      uint16_t move_op = kOpMoveResult;
      if (is_wide(rt)) move_op = kOpMoveResultWide;
      if (is_reference(rt)) move_op = kOpMoveResultObject;
      uint16_t d = dest < 16 ? dest : kScratch0;
      emit(unit11x(move_op, d));
      if (d != dest) emit_move(dest, d, rt);
    }
  }

  void emit_synth_new(const IrInstruction& inst) {
    // new-instance + invoke-direct <init> for a synthetic class.
    // Operands: [super ctor args..., captured values...].
    // The <init> descriptor is (super ctor arg types + captured
    // field types) -> V. The super ctor arg types come from the
    // synthetic class's super_ctor_arg_types (W4); fall back to the
    // operand types when the record is absent.
    const IrSyntheticClass* sc = nullptr;
    for (const IrSyntheticClass& s : module_.synthetic_classes) {
      if (s.qualified_name == inst.class_name) {
        sc = &s;
        break;
      }
    }
    if (sc == nullptr) {
      error(inst.range, "合成类实例化目标不在模块中: " + inst.class_name);
      return;
    }
    std::string class_desc =
        class_descriptor(dotted_to_binary(inst.class_name));
    uint16_t dest = result_reg(inst);
    uint32_t off = pc();
    // D-INT-57: dest 是纯写（new-instance 写结果），用 legalize_dest。
    uint16_t d = legalize_dest(dest, kScratch0);
    emit(unit21c(kOpNewInstance, d));
    emit(0);
    ref_fixups_.push_back(
        DexRefFixup{DexRefFixup::Kind::Type, off + 1, "", "", "", class_desc});
    if (d != dest) emit_move(dest, d, inst.result.type);
    // <init> descriptor.
    std::string desc = "(";
    for (size_t i = 0; i < inst.operands.size(); ++i) {
      std::string td;
      if (i < sc->super_ctor_arg_types.size()) {
        // D-INT-74: 构造器描述符走载体重映射（与构造器定义一致；
        // 捕获实参是载体对象，父类构造实参亦然）。
        td = field_type_descriptor(sc->super_ctor_arg_types[i]);
      }
      // 记录类型为 void（sema 未写回，极罕见）时退回实参类型。
      if (td.empty() || td == "V") {
        td = field_type_descriptor(inst.operands[i].type);
      }
      if (td.empty()) {
        error(inst.range, "合成类构造器参数无 DEX 描述符");
        return;
      }
      desc += td;
    }
    desc += ")V";
    // The <init> call: receiver = the new instance (inst.result),
    // then the operands. Use the invoke path with an invoke-direct.
    std::vector<IrValue> init_operands;
    init_operands.push_back(inst.result);
    for (const IrValue& v : inst.operands) init_operands.push_back(v);
    IrInstruction fake = inst;
    fake.signature.return_type = IrType{IrTypeKind::Void, false, "", nullptr};
    emit_invoke_call(fake, class_desc, "<init>", desc, kOpInvokeDirect,
                     kOpInvokeDirectRange, init_operands);
  }
};

}  // namespace

CompiledMethod compile_ir_to_dalvik(const IrFunction& fn,
                                    const IrModule& module,
                                    const BindingTable* bindings,
                                    Diagnostics& diags,
                                    const DexCodeContext* context) {
  Compiler c(fn, module, bindings, diags, context);
  return c.run();
}

}  // namespace tiedirect
