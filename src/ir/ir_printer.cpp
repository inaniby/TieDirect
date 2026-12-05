// ir_printer.cpp -- .tir text dump (§3.6).
#include "ir_printer.h"

namespace tiedirect {

namespace {

std::string at(const SourceRange& r) {
  // SourceLoc::file is unsigned; synthetic nodes carry their syntactic
  // anchor's position (§3.5), so every position is a real file id.
  return "; @" + std::to_string(r.begin.file) + ":" +
         std::to_string(r.begin.line) + ":" +
         std::to_string(r.begin.column);
}

std::string value_str(const IrValue& v, const IrFunction& fn) {
  switch (v.kind) {
    case IrValue::Kind::Slot: {
      std::string name;
      for (const IrParam& p : fn.params)
        if (p.slot == v.id) name = p.name;
      for (const IrLocal& l : fn.locals)
        if (l.slot == v.id) name = l.name;
      return "slot" + std::to_string(v.id) +
             (name.empty() ? "" : ":" + name);
    }
    default:
      return v.to_string();
  }
}

std::string operands_str(const IrInstruction& instr, const IrFunction& fn) {
  std::string out;
  for (size_t i = 0; i < instr.operands.size(); ++i) {
    if (i != 0) out += ", ";
    out += value_str(instr.operands[i], fn);
  }
  return out;
}

void print_instruction(std::string& out, const IrInstruction& instr,
                       const IrFunction& fn) {
  out += "  ";
  // Calls carry the full signature on the line.
  bool is_call = instr.op == IrOp::Call || instr.op == IrOp::CallVirtual ||
                 instr.op == IrOp::CallBuiltin ||
                 instr.op == IrOp::CallBinding ||
                 instr.op == IrOp::CallNative ||
                 instr.op == IrOp::CallSuper;
  if (instr.result.has_value()) {
    out += instr.result.to_string() + ": " + instr.result.type.ir_name() +
           " = ";
  }
  out += ir_op_name(instr.op);
  switch (instr.op) {
    case IrOp::LoadLocal:
    case IrOp::StoreLocal: {
      std::string slot_name;
      for (const IrParam& p : fn.params)
        if (p.slot == instr.slot) slot_name = p.name;
      for (const IrLocal& l : fn.locals)
        if (l.slot == instr.slot) slot_name = l.name;
      out += " slot" + std::to_string(instr.slot) +
             (slot_name.empty() ? "" : ":" + slot_name);
      if (!instr.operands.empty()) out += " = " + operands_str(instr, fn);
      break;
    }
    case IrOp::LoadField:
    case IrOp::StoreField:
      if (!instr.operands.empty()) out += " " + operands_str(instr, fn);
      out += " ." + instr.field_name;
      if (!instr.class_name.empty()) out += " ; " + instr.class_name;
      break;
    case IrOp::Alloc:
    case IrOp::SynthNew:
      out += " " + instr.class_name;
      if (!instr.operands.empty()) out += " " + operands_str(instr, fn);
      break;
    case IrOp::NewArray:
      out += " " + instr.result.type.ir_name();
      if (!instr.operands.empty()) out += " " + operands_str(instr, fn);
      break;
    case IrOp::CheckCast:
    case IrOp::IsInstance:
      if (!instr.operands.empty()) out += " " + operands_str(instr, fn);
      out += " : " + instr.class_name;
      break;
    case IrOp::CallVirtual:
      out += " #" + std::to_string(instr.slot) + " " + instr.symbol;
      if (!instr.operands.empty()) out += " " + operands_str(instr, fn);
      break;
    case IrOp::Call:
    case IrOp::CallBuiltin:
    case IrOp::CallBinding:
    case IrOp::CallNative:
    case IrOp::CallSuper:
    case IrOp::CallCode:  // stage-3 W4
      out += " " + instr.symbol;
      if (!instr.operands.empty()) out += " " + operands_str(instr, fn);
      break;
    case IrOp::Jump:
      if (!instr.operands.empty())
        out += " bb" +
               std::to_string(instr.operands[0].int_value);
      break;
    case IrOp::Branch:
      if (instr.operands.size() >= 3) {
        out += " " + value_str(instr.operands[0], fn) + " bb" +
               std::to_string(instr.operands[1].int_value) + " bb" +
               std::to_string(instr.operands[2].int_value);
      }
      break;
    default:
      if (!instr.operands.empty()) out += " " + operands_str(instr, fn);
      break;
  }
  if (is_call && instr.has_signature) {
    out += " " + instr.signature.to_string();
  }
  out += " " + at(instr.range) + "\n";
}

}  // namespace

std::string print_ir(const IrModule& module) {
  std::string out;
  out += "; module " + module.module_name + "\n";
  out += "; ir_version " + std::to_string(module.version) + "\n";
  for (size_t i = 0; i < module.files.size(); ++i)
    out += "; file " + std::to_string(i) + " = " + module.files[i] + "\n";
  for (size_t i = 0; i < module.string_table.size(); ++i)
    out += "; string " + std::to_string(i) + " = \"" + module.string_table[i] +
           "\"\n";
  for (const IrClass& cls : module.classes) {
    out += "class " + cls.qualified_name;
    if (!cls.base_name.empty()) out += " : " + cls.base_name;
    if (cls.is_external) out += " [外部]";
    out += " {\n";
    for (const IrField& f : cls.fields)
      out += "  field " + f.name + ": " + f.type.ir_name() +
             (f.is_static ? " [静态]" : "") + "\n";
    for (const IrMethodInfo& m : cls.methods)
      out += "  method " + m.name + " " + m.signature.to_string() +
             (m.is_static ? " [静态]" : " [vtable " +
                                            std::to_string(m.vtable_slot) +
                                            "]") +
             "\n";
    for (const IrEventInfo& e : cls.events)
      out += "  event " + e.name + " #" + std::to_string(e.number) + " -> " +
             e.handler_name + "\n";
    out += "}\n";
  }
  for (const IrFunction& fn : module.functions) {
    out += "func " + fn.qualified_name + "(";
    for (size_t i = 0; i < fn.params.size(); ++i) {
      if (i != 0) out += ", ";
      out += fn.params[i].name + ": " + fn.params[i].type.ir_name();
    }
    out += ") -> " + fn.signature.return_type.ir_name();
    if (fn.is_event_handler) out += " [事件处理]";
    if (fn.is_lifecycle_override) out += " [生命周期覆写]";
    if (fn.is_js_interface) out += " [JS 接口]";
    if (fn.is_js_trampoline)
      out += " [JS 跳板 " + fn.js_method_name + " " + fn.js_jni_signature +
             "]";
    if (fn.is_init) out += " [init]";
    out += " " + at(fn.range) + "\n";
    for (const IrTryRegion& region : fn.tries) {
      out += "try bb" + std::to_string(region.start_bb) + "..bb" +
             std::to_string(region.end_bb) + ":";
      for (const IrTryHandler& h : region.handlers) {
        out += " ";
        out += h.type_desc.empty() ? "catch-all" : h.type_desc;
        out += " -> bb" + std::to_string(h.handler_bb);
      }
      out += "\n";
    }
    for (const IrBasicBlock& bb : fn.blocks) {
      out += "bb" + std::to_string(bb.id) + ": " + at(bb.range) + "\n";
      for (const IrInstruction& instr : bb.instructions)
        print_instruction(out, instr, fn);
    }
  }
  // Synthetic inner classes (stage-3 W3).
  for (const IrSyntheticClass& sc : module.synthetic_classes) {
    out += "synthetic class " + sc.qualified_name;
    if (!sc.super_name.empty()) out += " : " + sc.super_name;
    for (const std::string& iface : sc.interfaces)
      out += " implements " + iface;
    out += " {\n";
    for (const IrField& f : sc.captured_fields)
      out += "  field " + f.name + ": " + f.type.ir_name() + " [final]\n";
    out += "  ; super_ctor_args " + std::to_string(sc.super_ctor_arg_count) +
           "\n";
    out += "}\n";
    for (const IrFunction& fn : sc.methods) {
      out += "func " + fn.qualified_name + "(";
      for (size_t i = 0; i < fn.params.size(); ++i) {
        if (i != 0) out += ", ";
        out += fn.params[i].name + ": " + fn.params[i].type.ir_name();
      }
      out += ") -> " + fn.signature.return_type.ir_name();
      out += " " + at(fn.range) + "\n";
      for (const IrBasicBlock& bb : fn.blocks) {
        out += "bb" + std::to_string(bb.id) + ": " + at(bb.range) + "\n";
        for (const IrInstruction& instr : bb.instructions)
          print_instruction(out, instr, fn);
      }
    }
  }
  // $code holder classes (stage-3 W4): static synthetic methods only.
  for (const IrCodeHolder& holder : module.code_holders) {
    out += "code holder " + holder.qualified_name + " {\n";
    for (const IrFunction& fn : holder.methods) {
      out += "func " + fn.qualified_name + "(";
      for (size_t i = 0; i < fn.params.size(); ++i) {
        if (i != 0) out += ", ";
        out += fn.params[i].name + ": " + fn.params[i].type.ir_name();
      }
      out += ") -> " + fn.signature.return_type.ir_name();
      out += " " + at(fn.range) + "\n";
      for (const IrBasicBlock& bb : fn.blocks) {
        out += "bb" + std::to_string(bb.id) + ": " + at(bb.range) + "\n";
        for (const IrInstruction& instr : bb.instructions)
          print_instruction(out, instr, fn);
      }
    }
    out += "}\n";
  }
  return out;
}

}  // namespace tiedirect
