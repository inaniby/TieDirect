// ir_verify.cpp -- verify_ir (§3.7): the seven checks. Fail = the IR is
// not delivered to the backend.
#include "ir_verify.h"

#include <algorithm>
#include <functional>
#include <map>
#include <set>

namespace tiedirect {

namespace {

constexpr const char* kVerifyCode = "TD-I-101";
constexpr const char* kTypeCode = "TD-I-103";

bool is_numeric(const IrType& t) {
  switch (t.kind) {
    case IrTypeKind::I8:
    case IrTypeKind::I16:
    case IrTypeKind::I32:
    case IrTypeKind::I64:
    case IrTypeKind::U8:
    case IrTypeKind::U16:
    case IrTypeKind::U32:
    case IrTypeKind::U64:
    case IrTypeKind::F32:
    case IrTypeKind::F64:
      return true;
    default:
      return false;
  }
}

bool is_integer(const IrType& t) {
  switch (t.kind) {
    case IrTypeKind::I8:
    case IrTypeKind::I16:
    case IrTypeKind::I32:
    case IrTypeKind::I64:
    case IrTypeKind::U8:
    case IrTypeKind::U16:
    case IrTypeKind::U32:
    case IrTypeKind::U64:
      return true;
    default:
      return false;
  }
}

bool is_reference(const IrType& t) {
  switch (t.kind) {
    case IrTypeKind::Text:
    case IrTypeKind::Object:
    case IrTypeKind::Class:
    case IrTypeKind::Array:
    case IrTypeKind::Task:
    case IrTypeKind::Ptr:
      return true;
    default:
      return false;
  }
}

bool is_void(const IrType& t) { return t.kind == IrTypeKind::Void; }

// Types match when equal, or when the value is null and the target is a
// reference / nullable type.
bool types_compatible(const IrValue& value, const IrType& target) {
  if (value.type == target) return true;
  if (value.kind == IrValue::Kind::ConstNull &&
      (is_reference(target) || target.nullable))
    return true;
  return false;
}

struct Checker {
  Checker(const IrModule& m, Diagnostics& d) : module(m), diags(d) {}
  const IrModule& module;
  Diagnostics& diags;
  bool ok = true;

  std::map<std::string, const IrClass*> classes;
  std::set<std::string> binding_refs;

  void error(const SourceRange& range, const char* code,
             const std::string& message) {
    ok = false;
    diags.error(code, message, range);
  }

  const IrClass* find_class(const std::string& name) const {
    auto it = classes.find(name);
    return it == classes.end() ? nullptr : it->second;
  }

  // Field lookup walking the base chain.
  const IrField* find_field(const std::string& class_name,
                            const std::string& field) const {
    const IrClass* cls = find_class(class_name);
    while (cls != nullptr) {
      for (const IrField& f : cls->fields)
        if (f.name == field) return &f;
      if (cls->base_name.empty()) break;
      cls = find_class(cls->base_name);
    }
    return nullptr;
  }

  // Vtable size: number of distinct non-static methods (name + params),
  // base class first, overrides keeping their slot.
  size_t vtable_size(const std::string& class_name) const {
    const IrClass* cls = find_class(class_name);
    if (cls == nullptr) return 0;
    std::vector<std::string> slots;
    if (!cls->base_name.empty()) {
      size_t base_size = vtable_size(cls->base_name);
      slots.assign(base_size, "");
    }
    for (const IrMethodInfo& m : cls->methods) {
      if (m.is_static) continue;
      std::string key = m.name + m.signature.to_string();
      bool found = false;
      for (size_t i = 0; i < slots.size(); ++i) {
        if (slots[i] == key) {
          found = true;
          break;
        }
      }
      if (!found) slots.push_back(key);
    }
    return slots.size();
  }

  void check_module() {
    for (const IrClass& c : module.classes) classes[c.qualified_name] = &c;
    for (const std::string& b : module.binding_refs) binding_refs.insert(b);
    for (const IrFunction& fn : module.functions) check_function(fn);
  }

  void check_function(const IrFunction& fn) {
    // Check 4 (shape): >= 1 block, entry is bb0.
    if (fn.blocks.empty()) {
      error(fn.range, kVerifyCode,
            "函数 '" + fn.qualified_name + "' 无基本块");
      return;
    }
    if (fn.blocks[0].id != 0) {
      error(fn.range, kVerifyCode,
            "函数 '" + fn.qualified_name + "' 入口块不是 bb0");
    }
    std::map<uint32_t, size_t> block_index;
    for (size_t i = 0; i < fn.blocks.size(); ++i) {
      if (!block_index.emplace(fn.blocks[i].id, i).second) {
        error(fn.blocks[i].range, kVerifyCode,
              "函数 '" + fn.qualified_name + "' 基本块 id 重复: bb" +
                  std::to_string(fn.blocks[i].id));
      }
    }
    // Successors per block (from terminators).
    std::map<uint32_t, std::vector<uint32_t>> succ;
    for (const IrBasicBlock& bb : fn.blocks) {
      if (bb.instructions.empty()) {
        error(bb.range, kVerifyCode,
              "基本块 bb" + std::to_string(bb.id) + " 为空（无终结指令）");
        continue;
      }
      for (size_t i = 0; i + 1 < bb.instructions.size(); ++i) {
        if (ir_op_is_terminator(bb.instructions[i].op)) {
          error(bb.instructions[i].range, kVerifyCode,
                "基本块 bb" + std::to_string(bb.id) +
                    " 终结指令不在末尾");
        }
      }
      const IrInstruction& term = bb.instructions.back();
      if (!ir_op_is_terminator(term.op)) {
        error(term.range, kVerifyCode,
              "基本块 bb" + std::to_string(bb.id) + " 未以终结指令结尾");
        continue;
      }
      if (term.op == IrOp::Jump && term.operands.size() == 1 &&
          term.operands[0].kind == IrValue::Kind::ConstInt) {
        succ[bb.id].push_back(
            static_cast<uint32_t>(term.operands[0].int_value));
      } else if (term.op == IrOp::Branch && term.operands.size() == 3) {
        succ[bb.id].push_back(
            static_cast<uint32_t>(term.operands[1].int_value));
        succ[bb.id].push_back(
            static_cast<uint32_t>(term.operands[2].int_value));
      }
    }
    // Reachability from bb0. Handler blocks are entry points too:
    // they are entered by the exception mechanism, not by jumps, so
    // seed them as roots (otherwise every catch handler reads as
    // unreachable).
    std::set<uint32_t> reachable;
    std::vector<uint32_t> work{0};
    for (const IrTryRegion& region : fn.tries)
      for (const IrTryHandler& h : region.handlers)
        work.push_back(h.handler_bb);
    while (!work.empty()) {
      uint32_t id = work.back();
      work.pop_back();
      if (!reachable.insert(id).second) continue;
      if (block_index.count(id) == 0) {
        error(fn.range, kVerifyCode,
              "函数 '" + fn.qualified_name +
                  "' 跳转到不存在的基本块 bb" + std::to_string(id));
        continue;
      }
      for (uint32_t s : succ[id]) work.push_back(s);
    }
    for (const IrBasicBlock& bb : fn.blocks) {
      if (reachable.count(bb.id) == 0) {
        error(bb.range, kVerifyCode,
              "基本块 bb" + std::to_string(bb.id) + " 不可达");
      }
    }

    // Slot types (params + locals).
    std::map<uint32_t, IrType> slot_types;
    for (const IrParam& p : fn.params) slot_types[p.slot] = p.type;
    for (const IrLocal& l : fn.locals) slot_types[l.slot] = l.type;

    // Check 1: temp definitions (once, dominating uses, consistent types).
    // temp id -> (type, defining block, defining index).
    std::map<uint32_t, std::tuple<IrType, uint32_t, size_t>> defs;
    for (const IrBasicBlock& bb : fn.blocks) {
      for (size_t i = 0; i < bb.instructions.size(); ++i) {
        const IrInstruction& instr = bb.instructions[i];
        if (instr.result.kind == IrValue::Kind::Temp) {
          if (defs.count(instr.result.id) != 0) {
            error(instr.range, kVerifyCode,
                  "临时变量 %t" + std::to_string(instr.result.id) +
                      " 定义多次");
          } else {
            defs[instr.result.id] =
                std::make_tuple(instr.result.type, bb.id, i);
          }
        }
      }
    }
    // Dominators over reachable blocks (iterative dataflow).
    std::map<uint32_t, std::set<uint32_t>> dom;
    for (uint32_t id : reachable) {
      if (id == 0) {
        dom[id] = {0};
      } else {
        dom[id] = reachable;
      }
    }
    bool changed = true;
    while (changed) {
      changed = false;
      for (uint32_t id : reachable) {
        if (id == 0) continue;
        std::set<uint32_t> next = reachable;
        bool first = true;
        // Predecessors.
        for (const auto& kv : succ) {
          for (uint32_t s : kv.second) {
            if (s == id) {
              if (first) {
                next = dom[kv.first];
                first = false;
              } else {
                std::set<uint32_t> inter;
                std::set_intersection(next.begin(), next.end(),
                                      dom[kv.first].begin(),
                                      dom[kv.first].end(),
                                      std::inserter(inter, inter.begin()));
                next = inter;
              }
            }
          }
        }
        if (first) next.clear();  // no predecessors (unreachable in CFG)
        next.insert(id);
        if (next != dom[id]) {
          dom[id] = next;
          changed = true;
        }
      }
    }
    auto dominates = [&](uint32_t def_block, size_t def_index,
                         uint32_t use_block, size_t use_index) {
      if (def_block == use_block) return def_index < use_index;
      if (dom.count(use_block) == 0) return false;
      return dom[use_block].count(def_block) != 0;
    };

    // Per-instruction checks.
    for (const IrBasicBlock& bb : fn.blocks) {
      for (size_t i = 0; i < bb.instructions.size(); ++i) {
        const IrInstruction& instr = bb.instructions[i];
        check_instruction(fn, bb, i, instr, defs, dominates, slot_types);
      }
    }

    // Try-region checks (stage-3 W2).
    check_tries(fn, block_index);
  }

  void check_tries(const IrFunction& fn,
                   const std::map<uint32_t, size_t>& block_index) {
    // Handler blocks (for the MoveException-first check below).
    std::set<uint32_t> handler_blocks;
    for (const IrTryRegion& region : fn.tries)
      for (const IrTryHandler& h : region.handlers)
        handler_blocks.insert(h.handler_bb);
    for (size_t i = 0; i < fn.tries.size(); ++i) {
      const IrTryRegion& r = fn.tries[i];
      // Range bounds exist and are ordered.
      if (block_index.count(r.start_bb) == 0)
        error(fn.range, kVerifyCode,
              "try 区域起始块不存在: bb" + std::to_string(r.start_bb));
      if (block_index.count(r.end_bb) == 0)
        error(fn.range, kVerifyCode,
              "try 区域结束块不存在: bb" + std::to_string(r.end_bb));
      if (r.start_bb >= r.end_bb)
        error(fn.range, kVerifyCode,
              "try 区域为空或倒置: bb" + std::to_string(r.start_bb) +
                  "..bb" + std::to_string(r.end_bb));
      if (r.handlers.empty())
        error(fn.range, kVerifyCode, "try 区域无处理块");
      // Catch-all (empty type_desc) only as the last handler, at most
      // one; typed handlers need a class descriptor.
      bool seen_catch_all = false;
      for (size_t j = 0; j < r.handlers.size(); ++j) {
        const IrTryHandler& h = r.handlers[j];
        if (block_index.count(h.handler_bb) == 0) {
          error(fn.range, kVerifyCode,
                "try 处理块不存在: bb" + std::to_string(h.handler_bb));
          continue;
        }
        if (h.type_desc.empty()) {
          if (seen_catch_all)
            error(fn.range, kVerifyCode, "try 区域有多个 catch-all 处理块");
          if (j + 1 != r.handlers.size())
            error(fn.range, kVerifyCode, "catch-all 处理块须为最后一个");
          seen_catch_all = true;
        } else {
          if (h.type_desc.size() < 3 || h.type_desc.front() != 'L' ||
              h.type_desc.back() != ';')
            error(fn.range, kVerifyCode,
                  "catch 类型描述符非法: " + h.type_desc);
          if (seen_catch_all)
            error(fn.range, kVerifyCode, "catch-all 处理块须为最后一个");
        }
      }
      // Partial overlap is rejected; containment (nesting) is allowed
      // (ART resolves overlaps innermost-first; the verifier must not
      // be stricter than ART, D-INT-34).
      for (size_t j = 0; j < fn.tries.size(); ++j) {
        if (j == i) continue;
        const IrTryRegion& o = fn.tries[j];
        bool overlap = r.start_bb < o.end_bb && o.start_bb < r.end_bb;
        if (!overlap) continue;
        bool r_contains_o = r.start_bb <= o.start_bb &&
                            o.end_bb <= r.end_bb;
        bool o_contains_r = o.start_bb <= r.start_bb &&
                            r.end_bb <= o.end_bb;
        if (!r_contains_o && !o_contains_r)
          error(fn.range, kVerifyCode,
                "try 区域部分重叠（只许包含、不许交叉）: bb" +
                    std::to_string(r.start_bb) + "..bb" +
                    std::to_string(r.end_bb) + " 与 bb" +
                    std::to_string(o.start_bb) + "..bb" +
                    std::to_string(o.end_bb));
      }
    }
    // MoveException only as the first instruction of a handler block.
    for (const IrBasicBlock& bb : fn.blocks) {
      for (size_t i = 0; i < bb.instructions.size(); ++i) {
        if (bb.instructions[i].op != IrOp::MoveException) continue;
        if (i != 0 || handler_blocks.count(bb.id) == 0)
          error(bb.instructions[i].range, kVerifyCode,
                "move_exception 只许为处理块的第一条指令");
      }
    }
    // Every handler block starts with MoveException.
    for (uint32_t hbb : handler_blocks) {
      auto it = block_index.find(hbb);
      if (it == block_index.end()) continue;
      const IrBasicBlock& bb = fn.blocks[it->second];
      if (bb.instructions.empty() ||
          bb.instructions.front().op != IrOp::MoveException)
        error(bb.range, kVerifyCode,
              "处理块 bb" + std::to_string(hbb) +
                  " 须以 move_exception 开头");
    }
  }

  void check_instruction(
      const IrFunction& fn, const IrBasicBlock& bb, size_t index,
      const IrInstruction& instr,
      const std::map<uint32_t, std::tuple<IrType, uint32_t, size_t>>& defs,
      const std::function<bool(uint32_t, size_t, uint32_t, size_t)>& dominates,
      const std::map<uint32_t, IrType>& slot_types) {
    // Check 7: file id in range (file ids are unsigned; synthetic nodes
    // carry their syntactic anchor's position, so every id is real).
    if (instr.range.begin.file >= module.files.size()) {
      error(instr.range, kVerifyCode,
            "指令位置 file_id 越界: " +
                std::to_string(instr.range.begin.file));
    }
    // Check 1 (uses): every Temp operand must be defined and dominating,
    // with a matching type.
    for (const IrValue& op : instr.operands) {
      if (op.kind != IrValue::Kind::Temp) continue;
      auto it = defs.find(op.id);
      if (it == defs.end()) {
        error(instr.range, kVerifyCode,
              "临时变量 %t" + std::to_string(op.id) + " 未定义即使用");
        continue;
      }
      const auto& [def_type, def_block, def_index] = it->second;
      if (!(def_type == op.type)) {
        error(instr.range, kTypeCode,
              "临时变量 %t" + std::to_string(op.id) + " 类型不一致：定义为 " +
                  def_type.ir_name() + "，使用处为 " + op.type.ir_name());
      }
      if (!dominates(def_block, def_index, bb.id, index)) {
        error(instr.range, kVerifyCode,
              "临时变量 %t" + std::to_string(op.id) +
                  " 的定义不支配使用处");
      }
    }
    if (instr.result.kind == IrValue::Kind::Temp) {
      // A result temp must not be used before its own definition inside
      // the same instruction (self-reference).
      for (const IrValue& op : instr.operands) {
        if (op.kind == IrValue::Kind::Temp && op.id == instr.result.id) {
          error(instr.range, kVerifyCode,
                "临时变量 %t" + std::to_string(op.id) + " 自引用");
        }
      }
    }
    // Check 2: operand types match the instruction.
    switch (instr.op) {
      case IrOp::Nop:
      case IrOp::ConstInt:
      case IrOp::ConstString:
        break;
      case IrOp::Copy:
        if (instr.operands.size() == 1 &&
            instr.result.has_value() &&
            !(instr.operands[0].type == instr.result.type))
          error(instr.range, kTypeCode, "copy 类型不一致");
        break;
      case IrOp::Add:
      case IrOp::Sub:
      case IrOp::Mul:
      case IrOp::Div:
      case IrOp::Mod:
        if (instr.operands.size() == 2) {
          if (!is_numeric(instr.operands[0].type) ||
              !is_numeric(instr.operands[1].type))
            error(instr.range, kTypeCode, "算术运算的操作数须为数值类型");
          else if (!(instr.operands[0].type == instr.operands[1].type))
            error(instr.range, kTypeCode, "算术运算两操作数类型不一致");
          if (instr.result.has_value() &&
              !(instr.result.type == instr.operands[0].type))
            error(instr.range, kTypeCode, "算术运算结果类型不一致");
        }
        break;
      case IrOp::Neg:
        if (instr.operands.size() == 1 &&
            !is_numeric(instr.operands[0].type))
          error(instr.range, kTypeCode, "取负的操作数须为数值类型");
        break;
      case IrOp::Not:
        if (instr.operands.size() == 1 &&
            instr.operands[0].type.kind != IrTypeKind::Bool)
          error(instr.range, kTypeCode, "非运算的操作数须为逻辑型");
        break;
      case IrOp::And:
      case IrOp::Or:
        if (instr.operands.size() == 2) {
          if (instr.operands[0].type.kind != IrTypeKind::Bool ||
              instr.operands[1].type.kind != IrTypeKind::Bool)
            error(instr.range, kTypeCode, "逻辑运算的操作数须为逻辑型");
          if (instr.result.has_value() &&
              instr.result.type.kind != IrTypeKind::Bool)
            error(instr.range, kTypeCode, "逻辑运算结果须为逻辑型");
        }
        break;
      case IrOp::Xor:
      case IrOp::Shl:
      case IrOp::Shr:
        if (instr.operands.size() == 2) {
          if (!is_integer(instr.operands[0].type) ||
              !is_integer(instr.operands[1].type))
            error(instr.range, kTypeCode, "位运算的操作数须为整数类型");
        }
        break;
      case IrOp::Eq:
      case IrOp::Ne:
        if (instr.operands.size() == 2) {
          if (!(instr.operands[0].type == instr.operands[1].type) &&
              instr.operands[0].kind != IrValue::Kind::ConstNull &&
              instr.operands[1].kind != IrValue::Kind::ConstNull)
            error(instr.range, kTypeCode, "相等比较两操作数类型不一致");
          if (instr.result.has_value() &&
              instr.result.type.kind != IrTypeKind::Bool)
            error(instr.range, kTypeCode, "比较结果须为逻辑型");
        }
        break;
      case IrOp::Lt:
      case IrOp::Le:
      case IrOp::Gt:
      case IrOp::Ge:
        if (instr.operands.size() == 2) {
          if (!is_numeric(instr.operands[0].type) ||
              !is_numeric(instr.operands[1].type))
            error(instr.range, kTypeCode, "大小比较的操作数须为数值类型");
          if (instr.result.has_value() &&
              instr.result.type.kind != IrTypeKind::Bool)
            error(instr.range, kTypeCode, "比较结果须为逻辑型");
        }
        break;
      case IrOp::Conv:
        if (instr.operands.size() == 1 && instr.result.has_value() &&
            instr.operands[0].type == instr.result.type)
          error(instr.range, kTypeCode, "conv 源与目标类型相同（无意义）");
        break;
      case IrOp::IsInstance:
        if (instr.operands.size() == 1) {
          if (!is_reference(instr.operands[0].type))
            error(instr.range, kTypeCode, "is_instance 操作数须为引用类型");
          if (find_class(instr.class_name) == nullptr)
            error(instr.range, kVerifyCode,
                  "is_instance 目标类不在类表中: " + instr.class_name);
          if (instr.result.has_value() &&
              instr.result.type.kind != IrTypeKind::Bool)
            error(instr.range, kTypeCode, "is_instance 结果须为逻辑型");
        }
        break;
      case IrOp::LoadField: {
        if (instr.operands.size() == 1) {
          const IrType& recv = instr.operands[0].type;
          if (!is_reference(recv))
            error(instr.range, kTypeCode, "load_field 接收者须为引用类型");
          else {
            const IrField* f =
                find_field(recv.qualified_name, instr.field_name);
            if (f == nullptr)
              error(instr.range, kVerifyCode,
                    "字段 '" + instr.field_name + "' 不属于类 '" +
                        recv.qualified_name + "' 或其基类");
            else if (instr.result.has_value() && !(f->type == instr.result.type))
              error(instr.range, kTypeCode,
                    "load_field 结果类型与字段类型不一致");
          }
        }
        break;
      }
      case IrOp::StoreField: {
        if (instr.operands.size() == 2) {
          const IrType& recv = instr.operands[0].type;
          const IrField* f = find_field(recv.qualified_name, instr.field_name);
          if (f == nullptr)
            error(instr.range, kVerifyCode,
                  "字段 '" + instr.field_name + "' 不属于类 '" +
                      recv.qualified_name + "' 或其基类");
          else if (!types_compatible(instr.operands[1], f->type))
            error(instr.range, kTypeCode,
                  "store_field 值类型与字段类型不一致");
        }
        break;
      }
      case IrOp::LoadLocal: {
        auto it = slot_types.find(instr.slot);
        if (it == slot_types.end())
          error(instr.range, kVerifyCode,
                "load_local 槽位不存在: " + std::to_string(instr.slot));
        else if (instr.result.has_value() && !(it->second == instr.result.type))
          error(instr.range, kTypeCode, "load_local 结果类型与槽位类型不一致");
        break;
      }
      case IrOp::StoreLocal: {
        auto it = slot_types.find(instr.slot);
        if (it == slot_types.end())
          error(instr.range, kVerifyCode,
                "store_local 槽位不存在: " + std::to_string(instr.slot));
        else if (instr.operands.size() == 1 &&
                 !types_compatible(instr.operands[0], it->second))
          error(instr.range, kTypeCode, "store_local 值类型与槽位类型不一致");
        break;
      }
      case IrOp::LoadElem:
      case IrOp::StoreElem: {
        size_t need = instr.op == IrOp::LoadElem ? 2 : 3;
        if (instr.operands.size() == need) {
          const IrType& arr = instr.operands[0].type;
          if (arr.kind != IrTypeKind::Array || arr.element == nullptr)
            error(instr.range, kTypeCode, "元素访问的操作数须为数组");
          else {
            if (!is_integer(instr.operands[1].type))
              error(instr.range, kTypeCode, "数组下标须为整数类型");
            if (instr.op == IrOp::LoadElem && instr.result.has_value() &&
                !(instr.result.type == *arr.element))
              error(instr.range, kTypeCode,
                    "load_elem 结果类型与元素类型不一致");
            if (instr.op == IrOp::StoreElem &&
                !types_compatible(instr.operands[2], *arr.element))
              error(instr.range, kTypeCode,
                    "store_elem 值类型与元素类型不一致");
          }
        }
        break;
      }
      case IrOp::ArrayLen:
        if (instr.operands.size() == 1) {
          if (instr.operands[0].type.kind != IrTypeKind::Array)
            error(instr.range, kTypeCode, "array_len 操作数须为数组");
          if (instr.result.has_value() &&
              instr.result.type.kind != IrTypeKind::I32)
            error(instr.range, kTypeCode, "array_len 结果须为整数");
        }
        break;
      case IrOp::Alloc:
        if (find_class(instr.class_name) == nullptr)
          error(instr.range, kVerifyCode,
                "alloc 目标类不在类表中: " + instr.class_name);
        else if (instr.result.has_value() &&
                 instr.result.type.qualified_name != instr.class_name)
          error(instr.range, kTypeCode, "alloc 结果类型与类名不一致");
        break;
      case IrOp::NewArray:
        if (instr.operands.size() == 1) {
          if (!is_integer(instr.operands[0].type))
            error(instr.range, kTypeCode, "new_array 长度须为整数类型");
          if (instr.result.has_value() &&
              instr.result.type.kind != IrTypeKind::Array)
            error(instr.range, kTypeCode, "new_array 结果须为数组类型");
        }
        break;
      case IrOp::Call:
      case IrOp::CallVirtual:
      case IrOp::CallBuiltin:
      case IrOp::CallBinding:
      case IrOp::CallNative:
        check_call(fn, instr);
        break;
      case IrOp::Jump:
        if (instr.operands.size() != 1 ||
            instr.operands[0].kind != IrValue::Kind::ConstInt)
          error(instr.range, kVerifyCode, "jump 须带一个基本块目标");
        break;
      case IrOp::Branch:
        if (instr.operands.size() != 3)
          error(instr.range, kVerifyCode, "branch 须带条件与两个目标");
        else if (instr.operands[0].type.kind != IrTypeKind::Bool)
          error(instr.range, kTypeCode, "branch 条件须为逻辑型");
        break;
      case IrOp::Return:
        if (is_void(fn.signature.return_type)) {
          if (!instr.operands.empty())
            error(instr.range, kTypeCode, "空函数返回了值");
        } else if (instr.operands.size() != 1) {
          error(instr.range, kVerifyCode, "非空函数返回须带一个值");
        } else if (!types_compatible(instr.operands[0],
                                     fn.signature.return_type)) {
          error(instr.range, kTypeCode,
                "返回值类型与函数签名不一致");
        }
        break;
      case IrOp::Throw:
        if (instr.operands.size() != 1)
          error(instr.range, kVerifyCode, "throw 须带一个异常值");
        else if (!is_reference(instr.operands[0].type))
          error(instr.range, kTypeCode, "throw 的操作数须为引用类型");
        break;
      case IrOp::MoveException:
        // Must be the first instruction of a handler block; the
        // try-region pass below checks that (it needs fn.tries).
        if (!instr.result.has_value() ||
            !is_reference(instr.result.type))
          error(instr.range, kTypeCode,
                "move_exception 结果须为引用类型");
        break;
      case IrOp::Unreachable:
        break;
      case IrOp::CheckNull:
        if (instr.operands.size() == 1 &&
            !is_reference(instr.operands[0].type))
          error(instr.range, kTypeCode, "check_null 操作数须为引用类型");
        break;
      case IrOp::CheckBounds:
        if (instr.operands.size() == 2) {
          if (!is_integer(instr.operands[0].type))
            error(instr.range, kTypeCode, "check_bounds 下标须为整数类型");
          if (instr.operands[1].type.kind != IrTypeKind::Array)
            error(instr.range, kTypeCode, "check_bounds 操作数须为数组");
        }
        break;
      case IrOp::CheckCast:
        if (instr.operands.size() == 1) {
          if (!is_reference(instr.operands[0].type))
            error(instr.range, kTypeCode, "check_cast 操作数须为引用类型");
          if (find_class(instr.class_name) == nullptr)
            error(instr.range, kVerifyCode,
                  "check_cast 目标类不在类表中: " + instr.class_name);
        }
        break;
      case IrOp::LoadStatic:
      case IrOp::StoreStatic:
      case IrOp::Box:
      case IrOp::Unbox:
        break;
    }
  }

  void check_call(const IrFunction& fn, const IrInstruction& instr) {
    (void)fn;
    if (!instr.has_signature) {
      error(instr.range, kVerifyCode, "调用无完整签名");
      return;
    }
    if (instr.op == IrOp::CallBinding &&
        binding_refs.count(instr.symbol) == 0) {
      error(instr.range, kVerifyCode,
            "call_binding id 不在模块绑定表中: " + instr.symbol);
    }
    size_t expected = instr.signature.params.size();
    size_t first_arg = 0;
    if (instr.op == IrOp::CallVirtual) {
      // Check 5: the vtable slot must be in range.
      if (instr.operands.empty()) {
        error(instr.range, kVerifyCode, "call_virt 无接收者");
        return;
      }
      const IrType& recv = instr.operands[0].type;
      if (recv.kind != IrTypeKind::Class && recv.kind != IrTypeKind::Object) {
        error(instr.range, kTypeCode, "call_virt 接收者须为类类型");
        return;
      }
      size_t size = vtable_size(recv.qualified_name);
      if (instr.slot >= size) {
        error(instr.range, kVerifyCode,
              "call_virt 槽位 " + std::to_string(instr.slot) +
                  " 超出类 '" + recv.qualified_name + "' 的虚表范围（" +
                  std::to_string(size) + "）");
      }
      expected += 1;
      first_arg = 1;
    }
    if (instr.operands.size() != expected) {
      error(instr.range, kTypeCode,
            "调用实参数量与签名不一致：期望 " +
                std::to_string(expected) + "，实际 " +
                std::to_string(instr.operands.size()));
      return;
    }
    for (size_t i = 0; i < instr.signature.params.size(); ++i) {
      // Event natives take the handle OBJECT where the runtime signature
      // declares i64 (the backend lowers the object reference to its
      // handle); accept any reference type in that position (D-42).
      bool is_event_handle =
          instr.op == IrOp::CallNative &&
          (instr.symbol == "td_event_register" ||
           instr.symbol == "td_event_fire") &&
          i == 0;
      if (is_event_handle &&
          is_reference(instr.operands[first_arg + i].type))
        continue;
      if (!types_compatible(instr.operands[first_arg + i],
                            instr.signature.params[i])) {
        error(instr.range, kTypeCode,
              "调用第 " + std::to_string(i + 1) + " 个实参类型与签名不一致");
      }
    }
    if (is_void(instr.signature.return_type)) {
      if (instr.result.has_value())
        error(instr.range, kTypeCode, "空返回调用不应有结果值");
    } else if (!instr.result.has_value()) {
      error(instr.range, kTypeCode, "非空调用缺少结果值");
    } else if (!(instr.result.type == instr.signature.return_type)) {
      error(instr.range, kTypeCode, "调用结果类型与签名返回类型不一致");
    }
  }
};

}  // namespace

bool verify_ir(const IrModule& module, Diagnostics& diags) {
  Checker checker{module, diags};
  checker.check_module();
  return checker.ok;
}

}  // namespace tiedirect
