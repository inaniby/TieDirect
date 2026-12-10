// ir_verify.cpp -- verify_ir (§3.7): the seven checks. Fail = the IR is
// not delivered to the backend.
#include "ir_verify.h"

#include <algorithm>
#include <functional>
#include <map>
#include <set>

#include "common/coro_diag_codes.h"

namespace tiedirect {

namespace {

constexpr const char* kVerifyCode = "TD-I-101";
constexpr const char* kTypeCode = "TD-I-103";
// 第 4 阶段 C4：状态机降法失败（TD-I-104）——Suspend 位置/操作数非法、
// 帧类字段缺失（设计稿 §11）。
constexpr const char* kCoroCode = kCoroDiagLoweringFailed;
// D-INT-102：载体字段重定向签名非法（TD-I-105）——td_activity_field_
// get/set[_text] 的 (name_id, sig_id) 须指向字符串表里的非空串；
// 空签名（任务<…> 字段曾因描述符返 "" 而 intern 空串）使运行时报
// "activity field: bad name/sig id"、get 返 0 / set 空操作，调用点
// 随后空引用 panic（V-C3）。
constexpr const char* kFieldSigCode = "TD-I-105";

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

// 位宽（字节）：Bitcast 同宽核对用（第 4 阶段 Q_rsqrt）。
size_t type_width_bytes(const IrType& t) {
  switch (t.kind) {
    case IrTypeKind::Bool:
    case IrTypeKind::I8:
    case IrTypeKind::U8:
      return 1;
    case IrTypeKind::I16:
    case IrTypeKind::U16:
      return 2;
    case IrTypeKind::I32:
    case IrTypeKind::U32:
    case IrTypeKind::F32:
      return 4;
    case IrTypeKind::I64:
    case IrTypeKind::U64:
    case IrTypeKind::F64:
    case IrTypeKind::Text:
    case IrTypeKind::Object:
    case IrTypeKind::Class:
    case IrTypeKind::Array:
    case IrTypeKind::Task:
    case IrTypeKind::Ptr:
      return 8;
    default:
      return 0;
  }
}

// D-INT-94：JVM 字段描述符 → IrType（与 IrBuilder::
// ir_type_from_descriptor 同款映射，供 find_field 的绑定类回退用）。
IrType ir_type_from_descriptor(const std::string& desc) {
  IrType t;
  if (desc.empty()) return t;
  switch (desc[0]) {
    case 'V': t.kind = IrTypeKind::Void; return t;
    case 'Z': t.kind = IrTypeKind::Bool; return t;
    case 'B': t.kind = IrTypeKind::I8; return t;
    case 'S': t.kind = IrTypeKind::I16; return t;
    case 'C': t.kind = IrTypeKind::U16; return t;
    case 'I': t.kind = IrTypeKind::I32; return t;
    case 'J': t.kind = IrTypeKind::I64; return t;
    case 'F': t.kind = IrTypeKind::F32; return t;
    case 'D': t.kind = IrTypeKind::F64; return t;
    case 'L': {
      size_t semi = desc.find(';');
      if (semi == std::string::npos) return t;
      std::string binary = desc.substr(1, semi - 1);
      if (binary == "java/lang/String") {
        t.kind = IrTypeKind::Text;
        return t;
      }
      t.kind = IrTypeKind::Class;
      std::replace(binary.begin(), binary.end(), '/', '.');
      t.qualified_name = binary;
      // B2-3: a class named by a DEX descriptor has a DEX form.
      t.has_dex_form = true;
      return t;
    }
    case '[': {
      t.kind = IrTypeKind::Array;
      t.element = std::make_shared<IrType>(
          ir_type_from_descriptor(desc.substr(1)));
      return t;
    }
    default: return t;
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
  // Stage-3 W6 (latent W4 gap): in DEX methods a string literal is a
  // java.lang.String Class value, while binding signatures (built from
  // the Java descriptor) declare the parameter as Tie Text. Both are
  // the same runtime value -- a Java String object -- so accept the
  // Class form where Text is expected. Without this, any $code binding
  // call with a string argument (including every real
  // addJavascriptInterface call) fails TD-I-103.
  if (value.type.kind == IrTypeKind::Class &&
      value.type.qualified_name == "java.lang.String" &&
      target.kind == IrTypeKind::Text)
    return true;
  return false;
}

struct Checker {
  Checker(const IrModule& m, Diagnostics& d, const BindingTable* b = nullptr)
      : module(m), diags(d), bindings(b) {}
  const IrModule& module;
  Diagnostics& diags;
  // Optional binding table (stage-3 W4): lets is_subtype_of walk Java
  // super chains and interfaces transitively (W3 deviation 8). Null
  // (tests) = the old direct-match behaviour.
  const BindingTable* bindings = nullptr;
  bool ok = true;

  std::map<std::string, const IrClass*> classes;
  std::set<std::string> binding_refs;
  // D-INT-94：find_field 为绑定类合成的 IrField 的持有者（见下）。
  // find_field 是 const 方法，故为 mutable。
  mutable std::vector<IrField> binding_fields_;
  // Synthetic inner classes (stage-3 W3): lookup by dotted name, plus
  // IrClass views (captured fields as fields) so find_field /
  // vtable_size work for capture reads on synthetic instances. Views
  // are built once in check_module (reserved first: `classes` holds
  // pointers into this vector).
  std::map<std::string, const IrSyntheticClass*> synthetic_classes;
  std::vector<IrClass> synthetic_views_;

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
    // D-INT-94：绑定类字段（如 android.graphics.Insets.top）。绑定
    // 类不在 IR 模块的类表里，须走绑定表（超类链经 ClassRecord 的
    // super_name）。合成的 IrField 由 binding_fields_ 持有，指针
    // 在 Checker 生命周期内有效。无绑定表时沿用旧行为（拒收）。
    if (bindings != nullptr) {
      std::string binary = class_name;
      std::replace(binary.begin(), binary.end(), '.', '/');
      const ClassRecord* rec = bindings->find_class(binary);
      while (rec != nullptr) {
        if (const FieldInfo* f = bindings->find_field(*rec, field)) {
          IrField synth;
          synth.name = f->name;
          synth.type = ir_type_from_descriptor(f->descriptor);
          synth.is_static = f->is_static;
          binding_fields_.push_back(synth);
          return &binding_fields_.back();
        }
        if (rec->super_name.empty()) break;
        rec = bindings->find_class(rec->super_name);
      }
    }
    return nullptr;
  }

  // Subtype check for value flow (stage-3 W3): a synthetic-class value
  // is a valid instance of every interface it implements and of its
  // super class; a regular-class value is valid for its base chain.
  // Stage-3 W4 (W3 deviation 8): when a binding table is present, a
  // Java class value is also a valid instance of every ancestor in its
  // super chain and of every interface (transitively, via the binding
  // table's ClassRecords); a chain that breaks early (a parent missing
  // from the table) proves nothing. Without a binding table the old
  // direct-match behaviour applies.
  bool is_subtype_of(const IrType& value, const IrType& target) const {
    if (value == target) return true;
    if (value.kind != IrTypeKind::Class ||
        target.kind != IrTypeKind::Class)
      return false;
    auto sit = synthetic_classes.find(value.qualified_name);
    if (sit != synthetic_classes.end()) {
      const IrSyntheticClass& sc = *sit->second;
      for (const std::string& iface : sc.interfaces)
        if (iface == target.qualified_name) return true;
      return sc.super_name == target.qualified_name;
    }
    if (bindings != nullptr) {
      // IrType qualified names are dotted; binding records are binary
      // (slash-separated).
      std::string value_binary = value.qualified_name;
      std::replace(value_binary.begin(), value_binary.end(), '.', '/');
      std::string target_binary = target.qualified_name;
      std::replace(target_binary.begin(), target_binary.end(), '.', '/');
      if (value_binary == target_binary) return true;
      std::set<std::string> visited;
      std::vector<std::string> work{value_binary};
      while (!work.empty()) {
        std::string cur = work.back();
        work.pop_back();
        if (!visited.insert(cur).second) continue;
        const ClassRecord* rec = bindings->find_class(cur);
        if (rec == nullptr) continue;
        if (rec->super_name == target_binary) return true;
        for (const std::string& iface : rec->interfaces)
          if (iface == target_binary) return true;
        if (!rec->super_name.empty()) work.push_back(rec->super_name);
        for (const std::string& iface : rec->interfaces)
          work.push_back(iface);
      }
      return false;
    }
    const IrClass* cls = find_class(value.qualified_name);
    while (cls != nullptr && !cls->base_name.empty()) {
      if (cls->base_name == target.qualified_name) return true;
      cls = find_class(cls->base_name);
    }
    return false;
  }

  // A value may flow into a slot / argument / return / field of the
  // target type when the types match, when it is null, or when its
  // class is a subtype of the target class.
  bool value_compatible(const IrValue& value, const IrType& target) const {
    if (types_compatible(value, target)) return true;
    return is_subtype_of(value.type, target);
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
    // Synthetic classes (stage-3 W3): register the views first (all
    // views built before any pointer is taken — vector reallocation
    // would invalidate them), then check their methods as functions.
    synthetic_views_.reserve(module.synthetic_classes.size());
    for (const IrSyntheticClass& sc : module.synthetic_classes) {
      IrClass view;
      view.qualified_name = sc.qualified_name;
      view.base_name = sc.super_name;
      view.fields = sc.captured_fields;
      synthetic_views_.push_back(view);
    }
    for (size_t i = 0; i < module.synthetic_classes.size(); ++i) {
      const IrSyntheticClass& sc = module.synthetic_classes[i];
      synthetic_classes[sc.qualified_name] = &sc;
      classes[sc.qualified_name] = &synthetic_views_[i];
    }
    // B2-3 (S4-B2-3 (a), R-B2-3): a Class-typed field whose DEX-form
    // flag is unresolved (nullopt — built directly, bypassing
    // ir_type_from) fails closed here. The descriptor points cannot
    // decide L vs J for it, and the carrier materialization silently
    // skips empty descriptors (the D-INT-102/D-110 crash pattern) —
    // so the verifier must catch it before the backend runs. Reuses
    // TD-I-105 (carrier-field descriptor family, S4-B2-N6: prefer
    // reusing existing codes).
    auto check_field_dex_form = [&](const std::string& class_name,
                                    const IrField& f) {
      if (f.type.kind == IrTypeKind::Class &&
          !f.type.has_dex_form.has_value())
        error(SourceRange{}, kFieldSigCode,
              "类类型字段 " + class_name + "." + f.name +
                  " 未决议 DEX 形态（描述符点无法判定 L/J）");
    };
    for (const IrClass& c : module.classes)
      for (const IrField& f : c.fields) check_field_dex_form(c.qualified_name, f);
    for (const IrSyntheticClass& sc : module.synthetic_classes)
      for (const IrField& f : sc.captured_fields)
        check_field_dex_form(sc.qualified_name, f);
    for (const IrFunction& fn : module.functions) check_function(fn);
    for (const IrSyntheticClass& sc : module.synthetic_classes)
      for (const IrFunction& fn : sc.methods) check_function(fn);
    // $code holder methods (stage-3 W4): the bodies are ordinary
    // functions (static, receiver = enclosing class); their class_name
    // is the holder, which is not in `classes` — only the method bodies
    // are checked (no super/field lookups on the holder itself).
    for (const IrCodeHolder& holder : module.code_holders)
      for (const IrFunction& fn : holder.methods) check_function(fn);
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
    // 第 4 阶段 C4/C6：状态机入口函数的形态核对（设计稿 §6.3–§6.4）：
    // 签名 (帧) -> 空（单参数为帧类），帧类 `<方法限定名>$Frame` 在
    // 类表中且含固定前缀字段（D-58：__result 恒有——void T 时为指针
    // 哑槽位，类型不核对，只核对存在；其余字段由 LoadField/StoreField
    // 的既有核对覆盖）。
    if (fn.is_state_machine) {
      std::string frame_name = fn.qualified_name + "$Frame";
      if (fn.signature.params.size() != 1 ||
          fn.signature.params[0].kind != IrTypeKind::Class ||
          fn.signature.params[0].qualified_name != frame_name) {
        error(fn.range, kCoroCode,
              "状态机入口函数 '" + fn.qualified_name +
                  "' 签名须为 (帧) -> 空（单参数为帧类 " + frame_name + ")");
      } else if (fn.state_machine_segments == 0) {
        error(fn.range, kCoroCode,
              "状态机入口函数 '" + fn.qualified_name + "' 段数为 0");
      }
      const IrClass* frame_cls = find_class(frame_name);
      if (frame_cls == nullptr) {
        error(fn.range, kCoroCode,
              "状态机帧类不在类表中: " + frame_name);
      } else {
        static const std::pair<const char*, IrTypeKind> kFixedFields[] = {
            {"__state", IrTypeKind::I32},
            {"__task", IrTypeKind::Ptr},
            {"__err_code", IrTypeKind::I32},
            {"__err_msg", IrTypeKind::Text},
            {"__cancelled", IrTypeKind::Bool},
            {"__home_sched", IrTypeKind::I32},
        };
        for (const auto& fixed : kFixedFields) {
          const IrField* f = find_field(frame_name, fixed.first);
          if (f == nullptr) {
            error(fn.range, kCoroCode,
                  "状态机帧类 '" + frame_name + "' 缺字段 '" +
                      fixed.first + "'");
          } else if (f->type.kind != fixed.second) {
            error(fn.range, kCoroCode,
                  "状态机帧类 '" + frame_name + "' 字段 '" + fixed.first +
                      "' 类型错误");
          }
        }
        // D-58：__result 恒有（void T 时为指针哑槽位），只核对存在。
        if (find_field(frame_name, "__result") == nullptr) {
          error(fn.range, kCoroCode,
                "状态机帧类 '" + frame_name + "' 缺字段 '__result'");
        }
        // 第 4 阶段 C14：段首行与帧字段溯源须覆盖全部段与全部帧字段
        // （设计稿 §6.7；行号映射文件据此出条目，缺失即 TD-I-104）。
        // 段首行：条数 == 段数，段号 0..段数-1 各恰一条，行号有效。
        {
          bool bad = fn.state_machine_segment_lines.size() !=
                     fn.state_machine_segments;
          std::vector<bool> seen(fn.state_machine_segments, false);
          for (const auto& sl : fn.state_machine_segment_lines) {
            if (sl.segment >= fn.state_machine_segments ||
                seen[sl.segment] || sl.range.begin.line == 0 ||
                sl.range.begin.file >= module.files.size()) {
              bad = true;
            } else {
              seen[sl.segment] = true;
            }
          }
          if (bad) {
            error(fn.range, kCoroCode,
                  "状态机 '" + fn.qualified_name +
                      "' 段首行须覆盖 0..段数-1 各一段且行号有效");
          }
        }
        // 帧字段溯源：条数 == 帧字段数，帧类每字段各恰一条，溯源名与
        // 行号有效。
        {
          bool bad = fn.state_machine_frame_fields.size() !=
                     frame_cls->fields.size();
          for (const IrField& f : frame_cls->fields) {
            size_t n = 0;
            for (const auto& ff : fn.state_machine_frame_fields) {
              if (ff.field != f.name) continue;
              ++n;
              if (ff.source.empty() || ff.range.begin.line == 0 ||
                  ff.range.begin.file >= module.files.size())
                bad = true;
            }
            if (n != 1) bad = true;
          }
          if (bad) {
            error(fn.range, kCoroCode,
                  "状态机 '" + fn.qualified_name +
                      "' 帧字段溯源须覆盖帧类全部字段且各恰一条");
          }
        }
      }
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
        if (instr.operands.size() == 2) {
          if (!is_integer(instr.operands[0].type) ||
              !is_integer(instr.operands[1].type))
            error(instr.range, kTypeCode, "位运算的操作数须为整数类型");
        }
        break;
      case IrOp::Shl:
      case IrOp::Shr:
      case IrOp::ShrU:
        // 移位（第 4 阶段 Q_rsqrt）：两侧整数，结果须为整数且等于
        // 左操作数类型（sema 规则：结果 = 左操作数类型）。
        if (instr.operands.size() == 2) {
          if (!is_integer(instr.operands[0].type) ||
              !is_integer(instr.operands[1].type))
            error(instr.range, kTypeCode, "位运算的操作数须为整数类型");
          if (instr.result.has_value() &&
              !(instr.result.type == instr.operands[0].type))
            error(instr.range, kTypeCode, "移位运算结果须为左操作数类型");
        }
        break;
      case IrOp::BitAnd:
      case IrOp::BitOr:
        if (instr.operands.size() == 2) {
          if (!is_integer(instr.operands[0].type) ||
              !is_integer(instr.operands[1].type))
            error(instr.range, kTypeCode, "位运算的操作数须为整数类型");
          if (instr.result.has_value() &&
              !is_integer(instr.result.type))
            error(instr.range, kTypeCode, "位运算结果须为整数类型");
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
      case IrOp::Bitcast:
        // 位重解释（第 4 阶段 Q_rsqrt）：1 个操作数，源与目标同宽。
        if (instr.operands.size() == 1 && instr.result.has_value()) {
          if (type_width_bytes(instr.operands[0].type) !=
              type_width_bytes(instr.result.type))
            error(instr.range, kTypeCode, "bitcast 源与目标宽度不等");
        }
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
          else if (!value_compatible(instr.operands[1], f->type))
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
                 !value_compatible(instr.operands[0], it->second))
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
      case IrOp::CallSuper:
      case IrOp::CallCode:  // stage-3 W4: same call shape as CallBinding
                            // (operands == params, receiver included)
        check_call(fn, instr);
        break;
      case IrOp::LoadClass: {  // stage-3 W4: #cls<…> class object
        if (instr.class_name.empty())
          error(instr.range, kVerifyCode, "load_class 无目标类名");
        if (instr.result.has_value() &&
            instr.result.type.qualified_name != "java.lang.Class")
          error(instr.range, kTypeCode,
                "load_class 结果须为 java.lang.Class");
        break;
      }
      case IrOp::SynthNew: {
        auto it = synthetic_classes.find(instr.class_name);
        if (it == synthetic_classes.end()) {
          error(instr.range, kVerifyCode,
                "synth_new 目标合成类不在模块中: " + instr.class_name);
        } else {
          const IrSyntheticClass& sc = *it->second;
          if (instr.result.has_value() &&
              instr.result.type.qualified_name != instr.class_name)
            error(instr.range, kTypeCode,
                  "synth_new 结果类型与合成类名不一致");
          size_t expected = static_cast<size_t>(sc.super_ctor_arg_count) +
                            sc.captured_fields.size();
          if (instr.operands.size() != expected) {
            error(instr.range, kTypeCode,
                  "synth_new 实参数量与构造器不一致：期望 " +
                      std::to_string(expected) + "，实际 " +
                      std::to_string(instr.operands.size()));
          } else {
            // 捕获值（父类构造实参之后）须与合成字段类型逐项一致；
            // 父类构造实参的类型在 W3 不核对（构造器决议是 W4 的）。
            for (size_t i = 0; i < sc.captured_fields.size(); ++i) {
              size_t oi =
                  static_cast<size_t>(sc.super_ctor_arg_count) + i;
              if (!types_compatible(instr.operands[oi],
                                    sc.captured_fields[i].type))
                error(instr.range, kTypeCode,
                      "synth_new 捕获值类型与合成字段 '" +
                          sc.captured_fields[i].name + "' 不一致");
            }
          }
        }
        break;
      }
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
        } else if (!value_compatible(instr.operands[0],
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
      case IrOp::Suspend: {
        // 第 4 阶段 C4：Suspend 只许在状态机入口函数内（设计稿 §6.5）；
        // 操作数 [0] = 被等任务（Task 类型），[1] = 下一段标号
        // （ConstInt，取值 1..段数）；无 result。否则 TD-I-104。
        if (!fn.is_state_machine) {
          error(instr.range, kCoroCode,
                "suspend 只许在异步方法的状态机入口函数内");
          break;
        }
        if (instr.result.has_value()) {
          error(instr.range, kCoroCode, "suspend 不得有结果值");
        }
        if (instr.operands.size() != 2) {
          error(instr.range, kCoroCode,
                "suspend 须带两个操作数（被等任务、下一段标号）");
          break;
        }
        if (instr.operands[0].type.kind != IrTypeKind::Task) {
          error(instr.range, kCoroCode, "suspend 的被等任务须为任务类型");
        }
        if (instr.operands[1].kind != IrValue::Kind::ConstInt) {
          error(instr.range, kCoroCode, "suspend 的下一段标号须为常量");
        } else if (instr.operands[1].int_value < 1 ||
                   static_cast<uint32_t>(instr.operands[1].int_value) >
                       fn.state_machine_segments) {
          error(instr.range, kCoroCode,
                "suspend 的下一段标号超出段数范围");
        }
        break;
      }
    }
  }

  void check_call(const IrFunction& fn, const IrInstruction& instr) {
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
    if (instr.op == IrOp::CallSuper) {
      // invoke-super (stage-3 W3): non-virtual, no vtable slot. The
      // receiver must be the function's own class (a lifecycle
      // override body calls super on its own instance); the builder
      // already validated the method itself (sema TD-F-511).
      if (instr.operands.empty()) {
        error(instr.range, kVerifyCode, "call_super 无接收者");
        return;
      }
      const IrType& recv = instr.operands[0].type;
      if (recv.kind != IrTypeKind::Class && recv.kind != IrTypeKind::Object) {
        error(instr.range, kTypeCode, "call_super 接收者须为类类型");
        return;
      }
      if (recv.qualified_name != fn.class_name) {
        error(instr.range, kTypeCode,
              "call_super 接收者须为本函数所属类 '" + fn.class_name +
                  "'，实际 '" + recv.qualified_name + "'");
        return;
      }
      expected += 1;
      first_arg = 1;
    }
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
      if (!value_compatible(instr.operands[first_arg + i],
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
    // D-INT-102 (TD-I-105): 载体字段重定向的 (name_id, sig_id) 须指向
    // 字符串表里的非空串。空签名在运行时只报 warning、get 返 0 /
    // set 空操作，调用点随后空引用 panic；此处在编译期拦截。
    if (instr.op == IrOp::CallNative &&
        (instr.symbol == "td_activity_field_get" ||
         instr.symbol == "td_activity_field_set" ||
         instr.symbol == "td_activity_field_get_text" ||
         instr.symbol == "td_activity_field_set_text")) {
      for (size_t i = 0; i < 2; ++i) {
        if (i >= instr.operands.size() ||
            instr.operands[i].kind != IrValue::Kind::ConstInt) {
          error(instr.range, kFieldSigCode,
                "载体字段重定向第 " + std::to_string(i + 1) +
                    " 个实参须为字符串表 id 常量");
          continue;
        }
        int64_t id = instr.operands[i].int_value;
        if (id < 0 ||
            id >= static_cast<int64_t>(module.string_table.size()) ||
            module.string_table[static_cast<size_t>(id)].empty()) {
          error(instr.range, kFieldSigCode,
                std::string("载体字段重定向") +
                    (i == 0 ? "字段名" : "签名") +
                    "为空或越界（D-INT-102：空签名致运行时 bad name/sig id）");
        }
      }
    }
  }
};

}  // namespace

bool verify_ir(const IrModule& module, Diagnostics& diags,
               const BindingTable* bindings) {
  Checker checker{module, diags, bindings};
  checker.check_module();
  return checker.ok;
}

}  // namespace tiedirect
