// ir_builder.cpp -- HIR -> IR linearization.
#include "ir_builder.h"

#include <algorithm>
#include <set>

#include "common/coro_diag_codes.h"
#include "sema/ast_util.h"

namespace tiedirect {

namespace {

// Diagnostic code for HIR -> IR lowering failures.
constexpr const char* kLowerCode = "TD-I-102";

// Stage-3 W6: simple name of the JS bridge class for a Tie object
// type -- the first class up the base chain (starting at the
// argument's own class) that declares an @JavascriptInterface method.
// "" when the type is not a Tie class with JS methods: a plain Java
// object needs no wrap (it is already Java), and a Tie class without
// JS methods is not a bridge. The declaring class supplies the name
// because the DEX morph is generated per declaring class.
std::string js_bridge_simple_name(const HirModule* hir, const Type* type) {
  if (hir == nullptr || type == nullptr || type->kind != TypeKind::Class)
    return "";
  std::string qn = type->qualified_name;
  std::vector<std::string> seen;
  while (!qn.empty()) {
    if (std::find(seen.begin(), seen.end(), qn) != seen.end())
      return "";  // base cycle: fail closed
    seen.push_back(qn);
    const HirClass* hc = nullptr;
    for (const auto& c : hir->classes)
      if (c->qualified_name == qn) {
        hc = c.get();
        break;
      }
    if (hc == nullptr) return "";
    for (const auto& m : hc->methods)
      if (m->is_js_interface) {
        size_t dot = qn.rfind('.');
        return dot == std::string::npos ? qn : qn.substr(dot + 1);
      }
    qn = hc->base_name;
  }
  return "";
}

bool is_void(const IrType& t) { return t.kind == IrTypeKind::Void; }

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

IrType i32_type() {
  IrType t;
  t.kind = IrTypeKind::I32;
  return t;
}
IrType bool_type() {
  IrType t;
  t.kind = IrTypeKind::Bool;
  return t;
}
IrType ptr_type() {
  IrType t;
  t.kind = IrTypeKind::Ptr;
  return t;
}
IrType void_type() {
  IrType t;
  t.kind = IrTypeKind::Void;
  return t;
}
IrType text_type() {
  IrType t;
  t.kind = IrTypeKind::Text;
  return t;
}

// 载体触发内置名（D-INT-31）：权限/广播内置调用须记进 binding_refs_，
// build_carriers（设计 §2.1）从 IR 事件表 + binding_refs 现算需要哪些
// 载体类；只调内置不写处理块的程序，事件表里没有对应事件，全靠这条
// 通道触发，否则不出 DEX。其余内置（如 td_print）不记。
bool is_carrier_trigger_builtin(const std::string& name) {
  return name == "td_request_permission" ||
         // 第 4 阶段 C9：任务形态同样触发 Activity 载体（只调任务形态、
         // 不订阅事件的程序，事件表里没有 申请权限完毕，全靠这条通道
         // 出 onRequestPermissionsResult 转发）。
         name == "td_request_permission_task" ||
         name == "td_check_permission" ||
         name == "td_should_show_rationale" ||
         name == "td_register_receiver" ||
         // 第 3 段 W6：启动活动并等待返回也需要 Activity 载体（即使
         // 用户未订阅 获得返回数据，运行时仍须 Activity 实例发请求）。
         name == "td_start_activity_for_result" ||
         // 桥第二批 E10（S4-E10）：组合发起 + 等待同样需要 Activity
         // 载体（只调组合方法、不订阅事件的程序，事件表里没有
         // 获得返回数据，全靠这条通道出 onActivityResult 转发）。
         name == "td_bridge_next_activity_result";
}

}  // namespace

namespace {

// ---- 第 4 阶段 C4：异步方法存活分析（HIR 层，设计稿 §6.2）----
//
// 决定哪些局部变量须进帧（跨 `等待` 存活）：VarDecl 在 await k 之前
// 定义（或与 k 同处一个循环体——循环回边使下轮的定义/使用仍跨挂起）
// 且在 k 之后使用，即进帧。参数恒进帧（入口函数只接帧）。提升出
// 的 `__await#<k>` 不进帧（恢复时由登记重取）；`__hoist#<j>` 按普
// 通规则（其声明位置即提升位置，必在 await 之前）。
//
// 作用域：名字 -> VarDecl 节点；nullptr = 不可提升绑定（参数 / 循环
// 变量 / catch 变量——参数恒在帧；循环变量只在循环体内用、恢复后
// 由循环头重新求值；catch 变量在 try 内、try 内 await 被拒）。
// 循环/匹配的 IR 内部槽位（循环变量/终值/步长、match scrutinee）
// 不在本分析内，另由帧支撑槽位处理（见 register_frame_slot）。
//
// 过近似（见 DEVIATIONS.md D-49）：循环体内同名遮挡声明的 def/use
// 共享循环集合时一并提升——保守但正确（多存不多错）；保存时跳过
// 尚未分配槽位的声明（见 save_frame_entries）。

struct CoroPromoted {
  std::string field;
  IrType type;
};

struct CoroAnalysis {
  std::map<const HirStmt*, CoroPromoted> promoted;
  std::set<const HirStmt*> stmts_with_await;
  uint32_t await_count = 0;
};

struct CoroAnalyzer {
  const HirFunction& fn;
  std::vector<std::map<std::string, const HirStmt*>> scopes;
  std::vector<const HirStmt*> loops;
  uint64_t pos = 0;
  struct Event {
    uint64_t pos = 0;
    std::vector<const HirStmt*> loops;
  };
  std::map<const HirStmt*, std::vector<Event>> defs;
  std::map<const HirStmt*, std::vector<Event>> uses;
  std::vector<Event> awaits;
  std::map<const HirStmt*, std::string> decl_names;
  std::set<const HirStmt*> stmts_with_await;

  explicit CoroAnalyzer(const HirFunction& f) : fn(f) {}

  const HirStmt* resolve(const std::string& name) const {
    for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
      auto found = it->find(name);
      if (found != it->end()) return found->second;
    }
    return nullptr;
  }

  static bool shares_loop(const std::vector<const HirStmt*>& a,
                          const std::vector<const HirStmt*>& b) {
    for (const HirStmt* x : a)
      for (const HirStmt* y : b)
        if (x == y) return true;
    return false;
  }

  CoroAnalysis run() {
    scopes.push_back({});
    for (const std::string& p : fn.param_names) scopes.back()[p] = nullptr;
    walk_stmts(fn.body);
    scopes.pop_back();
    CoroAnalysis out;
    out.await_count = static_cast<uint32_t>(awaits.size());
    out.stmts_with_await = stmts_with_await;
    // 提升判定：对每个声明，任一 await k 满足（k 前定义 且 k 后使用）。
    // 字段按首次定义顺序编号 `__live_<原名>__<n>`（确定性、无随机名）。
    std::vector<std::pair<uint64_t, const HirStmt*>> order;
    for (const auto& kv : defs) order.push_back({kv.second.front().pos, kv.first});
    std::sort(order.begin(), order.end());
    uint32_t n = 0;
    for (const auto& entry : order) {
      const HirStmt* decl = entry.second;
      auto dit = defs.find(decl);
      auto uit = uses.find(decl);
      if (uit == uses.end()) continue;
      bool promoted = false;
      for (const Event& aw : awaits) {
        bool def_before = false;
        for (const Event& d : dit->second)
          if (d.pos < aw.pos || shares_loop(d.loops, aw.loops)) {
            def_before = true;
            break;
          }
        bool use_after = false;
        for (const Event& u : uit->second)
          if (u.pos > aw.pos || shares_loop(u.loops, aw.loops)) {
            use_after = true;
            break;
          }
        if (def_before && use_after) {
          promoted = true;
          break;
        }
      }
      if (!promoted) continue;
      CoroPromoted cp;
      cp.field = "__live_" + decl_names[decl] + "__" + std::to_string(n++);
      cp.type = ir_type_from(decl->declared_type);
      out.promoted[decl] = std::move(cp);
    }
    return out;
  }

  void record_def(const HirStmt* decl) {
    Event e;
    e.pos = pos++;
    e.loops = loops;
    defs[decl].push_back(e);
  }
  void record_use(const HirStmt* decl) {
    Event e;
    e.pos = pos++;
    e.loops = loops;
    uses[decl].push_back(e);
  }
  void record_await() {
    Event e;
    e.pos = pos++;
    e.loops = loops;
    awaits.push_back(e);
  }

  void walk_stmts(const std::vector<std::unique_ptr<HirStmt>>& stmts) {
    for (const auto& s : stmts)
      if (s != nullptr) walk_stmt(*s);
  }

  // 返回：子树是否含 await（供 stmts_with_await 填充）。
  bool walk_stmt(const HirStmt& s) {
    switch (s.kind) {
      case HirStmt::Kind::Block: {
        scopes.push_back({});
        bool has = false;
        for (const auto& sub : s.stmts)
          if (sub != nullptr && walk_stmt(*sub)) has = true;
        scopes.pop_back();
        return has;
      }
      case HirStmt::Kind::VarDecl: {
        bool has = false;
        if (s.init != nullptr) {
          if (s.init->kind == HirExpr::Kind::Await) {
            // 提升出的 __await#<k>：不记 def（恢复时由登记重取），
            // 也不进作用域（后续对它的引用不计入存活分析）；但操作
            // 数里的使用仍要记（在 await 之前）。
            if (s.init->object != nullptr) walk_expr(*s.init->object);
            record_await();
            has = true;
          } else {
            has = walk_expr(*s.init);
          }
        }
        if (!(s.init != nullptr &&
              s.init->kind == HirExpr::Kind::Await)) {
          scopes.back()[s.name] = &s;
          decl_names[&s] = s.name;
          record_def(&s);
        }
        return has;
      }
      case HirStmt::Kind::Assign: {
        bool has = false;
        if (s.expr != nullptr && walk_expr(*s.expr)) has = true;
        if (s.target != nullptr) {
          if (s.target->kind == HirExpr::Kind::Local) {
            const HirStmt* decl = resolve(s.target->name);
            if (decl != nullptr) record_def(decl);
          } else if (walk_expr(*s.target)) {
            has = true;
          }
        }
        return has;
      }
      case HirStmt::Kind::ExprStmt:
      case HirStmt::Kind::CallStmt:
      case HirStmt::Kind::Return:
      case HirStmt::Kind::Throw:
        return s.expr != nullptr && walk_expr(*s.expr);
      case HirStmt::Kind::FailTask: {
        bool has = false;
        if (s.expr != nullptr && walk_expr(*s.expr)) has = true;
        if (s.fail_message != nullptr && walk_expr(*s.fail_message))
          has = true;
        return has;
      }
      case HirStmt::Kind::If: {
        bool has = false;
        if (s.cond != nullptr && walk_expr(*s.cond)) has = true;
        for (const auto& ei : s.else_ifs) {
          if (ei.cond != nullptr && walk_expr(*ei.cond)) has = true;
          if (ei.block != nullptr && walk_stmt(*ei.block)) has = true;
        }
        if (s.then_block != nullptr && walk_stmt(*s.then_block)) has = true;
        if (s.else_block != nullptr && walk_stmt(*s.else_block)) has = true;
        return has;
      }
      case HirStmt::Kind::Match: {
        bool has = false;
        if (s.scrutinee != nullptr && walk_expr(*s.scrutinee)) has = true;
        for (const auto& arm : s.arms) {
          for (const auto& p : arm.patterns)
            if (p != nullptr && walk_expr(*p)) has = true;
          if (arm.block != nullptr && walk_stmt(*arm.block)) has = true;
        }
        if (has) stmts_with_await.insert(&s);
        return has;
      }
      case HirStmt::Kind::Loop: {
        bool has = false;
        // 首部表达式在循环变量作用域之外求值（IR 段：await 在首部
        // 即 TD-I-104，此处仍走一遍记事件，降法失败时分析结果无用）。
        if (s.loop_start != nullptr && walk_expr(*s.loop_start)) has = true;
        if (s.loop_end != nullptr && walk_expr(*s.loop_end)) has = true;
        if (s.loop_step != nullptr && walk_expr(*s.loop_step)) has = true;
        if (s.loop_source != nullptr && walk_expr(*s.loop_source))
          has = true;
        if (s.loop_cond != nullptr && walk_expr(*s.loop_cond)) has = true;
        loops.push_back(&s);
        scopes.push_back({});
        if (!s.loop_var.empty()) scopes.back()[s.loop_var] = nullptr;
        if (!s.loop_item.empty()) scopes.back()[s.loop_item] = nullptr;
        if (!s.loop_key.empty()) scopes.back()[s.loop_key] = nullptr;
        if (!s.loop_value.empty()) scopes.back()[s.loop_value] = nullptr;
        if (s.loop_body != nullptr && walk_stmt(*s.loop_body)) has = true;
        if (s.loop_step_stmt != nullptr && walk_stmt(*s.loop_step_stmt))
          has = true;
        scopes.pop_back();
        loops.pop_back();
        if (has) stmts_with_await.insert(&s);
        return has;
      }
      case HirStmt::Kind::Try: {
        bool has = false;
        if (s.try_block != nullptr && walk_stmt(*s.try_block)) has = true;
        for (const auto& c : s.catches) {
          scopes.push_back({});
          if (!c.var_name.empty()) scopes.back()[c.var_name] = nullptr;
          if (c.block != nullptr && walk_stmt(*c.block)) has = true;
          scopes.pop_back();
        }
        if (s.finally_block != nullptr && walk_stmt(*s.finally_block))
          has = true;
        return has;
      }
      case HirStmt::Kind::StoreField: {
        bool has = false;
        if (s.target != nullptr && walk_expr(*s.target)) has = true;
        if (s.expr != nullptr && walk_expr(*s.expr)) has = true;
        return has;
      }
      case HirStmt::Kind::StoreElem: {
        bool has = false;
        if (s.target != nullptr && walk_expr(*s.target)) has = true;
        if (s.index != nullptr && walk_expr(*s.index)) has = true;
        if (s.expr != nullptr && walk_expr(*s.expr)) has = true;
        return has;
      }
      case HirStmt::Kind::RegisterEvent:
        return s.event_target != nullptr && walk_expr(*s.event_target);
      case HirStmt::Kind::TriggerEvent: {
        bool has = false;
        for (const auto& a : s.event_args)
          if (a != nullptr && walk_expr(*a)) has = true;
        return has;
      }
      case HirStmt::Kind::CodeCall: {
        bool has = false;
        if (s.code_call != nullptr) {
          for (const auto& a : s.code_call->args)
            if (a != nullptr && walk_expr(*a)) has = true;
          if (!s.code_call->assign_target.empty()) {
            const HirStmt* decl = resolve(s.code_call->assign_target);
            if (decl != nullptr) record_def(decl);
          }
        }
        return has;
      }
      case HirStmt::Kind::CodeMethodCall: {
        bool has = false;
        if (s.code_method_call != nullptr)
          for (const auto& a : s.code_method_call->args)
            if (a != nullptr && walk_expr(*a)) has = true;
        return has;
      }
      default:
        return false;
    }
  }

  bool walk_expr(const HirExpr& e) {
    switch (e.kind) {
      case HirExpr::Kind::Local: {
        const HirStmt* decl = resolve(e.name);
        if (decl != nullptr) record_use(decl);
        return false;
      }
      case HirExpr::Kind::Await: {
        bool has = false;
        if (e.object != nullptr && walk_expr(*e.object)) has = true;
        record_await();
        (void)has;
        return true;
      }
      case HirExpr::Kind::Binary:
        return (e.object != nullptr && walk_expr(*e.object)) ||
               (e.rhs != nullptr && walk_expr(*e.rhs));
      case HirExpr::Kind::Unary:
      case HirExpr::Kind::FieldRead:
      case HirExpr::Kind::Cast:
      case HirExpr::Kind::Belongs:
        return e.object != nullptr && walk_expr(*e.object);
      case HirExpr::Kind::IndexRead:
        return (e.object != nullptr && walk_expr(*e.object)) ||
               (e.rhs != nullptr && walk_expr(*e.rhs));
      case HirExpr::Kind::Call: {
        bool has = false;
        if (e.object != nullptr && walk_expr(*e.object)) has = true;
        for (const auto& a : e.args)
          if (a != nullptr && walk_expr(*a)) has = true;
        return has;
      }
      case HirExpr::Kind::Tuple:
      case HirExpr::Kind::ArrayCtor:
      case HirExpr::Kind::Create: {
        bool has = false;
        for (const auto& el : e.elements)
          if (el != nullptr && walk_expr(*el)) has = true;
        if (e.length != nullptr && walk_expr(*e.length)) has = true;
        return has;
      }
      case HirExpr::Kind::Seq: {
        // seq_stmts 内的 await 由 walk_stmt 计入 awaits；用计数差
        // 汇总 has（否则含 await 的 Seq 在循环体内不会把循环标进
        // stmts_with_await，循环内部槽位丢帧备份）。
        size_t before = awaits.size();
        walk_stmts(e.seq_stmts);
        bool has = awaits.size() > before;
        if (e.value != nullptr && walk_expr(*e.value)) has = true;
        return has;
      }
      case HirExpr::Kind::SyntheticNew: {
        bool has = false;
        for (const auto& a : e.args)
          if (a != nullptr && walk_expr(*a)) has = true;
        return has;
      }
      default:
        return false;
    }
  }
};

CoroAnalysis analyze_coro_body(const HirFunction& fn) {
  CoroAnalyzer analyzer(fn);
  return analyzer.run();
}

}  // namespace

void IrBuilder::error(const SourceRange& range, const std::string& message) {
  failed_ = true;
  diags_.error(kLowerCode, message, range);
}

// 第 4 阶段 C4：状态机降法失败（TD-I-104，设计稿 §11）。
void IrBuilder::error_coro(const SourceRange& range,
                           const std::string& message) {
  failed_ = true;
  diags_.error(kCoroDiagLoweringFailed, message, range);
}

std::unique_ptr<IrModule> IrBuilder::build() {
  module_ = std::make_unique<IrModule>();
  module_->module_name = hir_->module_name;
  module_->files = hir_->files;
  module_->string_table = hir_->string_table;

  build_class_table();

  // Lower every method (plus each class's init function) into a function.
  for (const auto& cls : hir_->classes) {
    if (cls->init_function != nullptr)
      lower_function(*cls->init_function);
    for (const auto& fn : cls->methods) lower_function(*fn);
  }
  // Synthetic inner classes (stage-3 W3): lower each functional method
  // into the synthetic class's own methods list (not module_->functions).
  for (const auto& sc : hir_->synthetic_classes) {
    IrSyntheticClass ir_sc = build_synthetic_class(*sc);
    for (const auto& fn : sc->methods) {
      IrFunction irfn;
      lower_function(*fn, &irfn);
      if (failed_) return nullptr;
      ir_sc.methods.push_back(std::move(irfn));
    }
    module_->synthetic_classes.push_back(std::move(ir_sc));
  }
  // @code 合成方法持有类（第 3 段 W4）：每持有类的方法降入自己的
  // methods 表（不进 module_->functions——原生后端不编译持有类，
  // 它们含 Java 操作，只走 DEX 路径）。
  for (const auto& holder : hir_->code_holders) {
    IrCodeHolder ir_holder;
    ir_holder.qualified_name = holder->name;
    ir_holder.range = holder->range;
    for (const auto& fn : holder->methods) {
      IrFunction irfn;
      lower_function(*fn, &irfn);
      if (failed_) return nullptr;
      ir_holder.methods.push_back(std::move(irfn));
    }
    module_->code_holders.push_back(std::move(ir_holder));
  }
  if (failed_) return nullptr;

  // Bound Java classes named by `new` (stage-3 W2): add external stubs
  // so the verifier's Alloc check (class must be in the module table)
  // accepts them. Added here, before the final sort, so class_by_name_
  // pointers stay valid.
  for (const std::string& name : external_classes_) {
    if (class_by_name_.count(name) != 0) continue;
    IrClass stub;
    stub.qualified_name = name;
    stub.is_external = true;
    module_->classes.push_back(stub);
  }

  // 第 4 阶段 C4：状态机帧类（lower_state_machine 逐个填入；与
  // external stubs 同款理由在最终排序前并入——帧类名须进类表，
  // Alloc / LoadField / StoreField 的核对才认）。
  for (auto& frame_class : frame_classes_)
    module_->classes.push_back(std::move(frame_class));
  frame_classes_.clear();

  // JS trampoline synthesis (stage-3 W6): one native forwarder per JS
  // interface method, before the final sort (the trampolines sort with
  // the rest by qualified_name). A trampoline is a plain native
  // function -- never a DEX method, never a lifecycle override -- whose
  // JNI parameters are (JNIEnv* env, jclass clazz, jlong handle, ...).
  // Body (single block): store the incoming params into their slots
  // (calls clobber the argument registers, so params are slot-backed,
  // §3.4 rule 3), convert each Text argument from jstring via
  // td_js_arg_string, call the Tie method with the handle as `this`
  // (an i64 in x0 is the object pointer; the Call signature is built
  // from the actual operand types, like the builtin path in
  // lower_call_expr), and convert a Text result back via
  // td_js_result_string. Non-Text values pass through unchanged
  // (float/double keep their d registers; the layout is driven by the
  // trampoline signature, so the types must match the JNI ABI:
  // Text -> Ptr (jstring), everything else keeps its Tie type).
  synthesize_js_trampolines();
  if (failed_) return nullptr;

  std::sort(module_->classes.begin(), module_->classes.end(),
            [](const IrClass& a, const IrClass& b) {
              return a.qualified_name < b.qualified_name;
            });
  std::sort(module_->functions.begin(), module_->functions.end(),
            [](const IrFunction& a, const IrFunction& b) {
              return a.qualified_name < b.qualified_name;
            });
  module_->binding_refs = binding_refs_;
  // Rebuild the class lookup (sorting moved the entries).
  class_by_name_.clear();
  for (const auto& c : module_->classes) class_by_name_[c.qualified_name] = &c;
  return std::move(module_);
}

void IrBuilder::synthesize_js_trampolines() {
  // Collect first: synthesis appends to module_->functions, which
  // would invalidate the iteration.
  std::vector<const IrFunction*> js_methods;
  for (const IrFunction& fn : module_->functions)
    if (fn.is_js_interface) js_methods.push_back(&fn);
  if (js_methods.empty()) return;

  IrType ptr_type;
  ptr_type.kind = IrTypeKind::Ptr;
  IrType i64_type;
  i64_type.kind = IrTypeKind::I64;
  IrType text_type;
  text_type.kind = IrTypeKind::Text;

  for (const IrFunction* fn : js_methods) {
    // Sema (TD-D-116) already proved every JS parameter / return is a
    // Java primitive, String, or void; ir_type_descriptor returns ""
    // for anything else (Ptr/Task), which must never reach here.
    std::string jni_sig = "(J";
    for (const IrType& p : fn->signature.params) {
      std::string d = ir_type_descriptor(p);
      if (d.empty()) {
        error(fn->range, "内部错误：JS 接口方法参数无 JNI 描述符（应由 "
                         "TD-D-116 拦截）");
        return;
      }
      jni_sig += d;
    }
    jni_sig += ")";
    std::string ret_desc = ir_type_descriptor(fn->signature.return_type);
    if (ret_desc.empty()) {
      error(fn->range,
            "内部错误：JS 接口方法返回值无 JNI 描述符（应由 TD-D-116 "
            "拦截）");
      return;
    }
    jni_sig += ret_desc;

    IrFunction tramp;
    tramp.qualified_name =
        fn->class_name + ".__td_js_trampoline_" + fn->signature.name;
    tramp.class_name = fn->class_name;
    tramp.range = fn->range;
    tramp.is_js_trampoline = true;
    tramp.js_method_name = fn->signature.name;
    tramp.js_jni_signature = jni_sig;

    // Trampoline signature: (env, clazz, handle, mapped args...).
    IrSignature sig;
    sig.name = tramp.qualified_name;
    sig.has_this = false;
    sig.return_type = fn->signature.return_type.kind == IrTypeKind::Text
                          ? ptr_type
                          : fn->signature.return_type;
    sig.params.push_back(ptr_type);  // JNIEnv*
    sig.params.push_back(ptr_type);  // jclass
    sig.params.push_back(i64_type);  // handle
    for (const IrType& p : fn->signature.params)
      sig.params.push_back(p.kind == IrTypeKind::Text ? ptr_type : p);
    tramp.signature = sig;

    // Params mirror the signature, slots 0..N (env 0, clazz 1, handle
    // 2, mapped args 3+). Names after the handle come from the Tie
    // method (its params[0] is `this`, so declared param i is at
    // params[i+1]).
    IrParam env_p;
    env_p.name = "env";
    env_p.type = ptr_type;
    env_p.slot = 0;
    tramp.params.push_back(env_p);
    IrParam clazz_p;
    clazz_p.name = "clazz";
    clazz_p.type = ptr_type;
    clazz_p.slot = 1;
    tramp.params.push_back(clazz_p);
    IrParam handle_p;
    handle_p.name = "handle";
    handle_p.type = i64_type;
    handle_p.slot = 2;
    tramp.params.push_back(handle_p);
    for (size_t i = 1; i < fn->params.size(); ++i) {
      IrParam p;
      p.name = fn->params[i].name;
      p.type = fn->params[i].type.kind == IrTypeKind::Text
                   ? ptr_type
                   : fn->params[i].type;
      p.slot = static_cast<uint32_t>(i + 2);
      tramp.params.push_back(p);
    }

    uint32_t next_temp = 0;
    auto new_temp = [&]() { return next_temp++; };
    auto temp_value = [](uint32_t id, const IrType& ty) {
      IrValue v;
      v.kind = IrValue::Kind::Temp;
      v.id = id;
      v.type = ty;
      return v;
    };
    auto param_value = [](uint32_t slot, const IrType& ty) {
      IrValue v;
      v.kind = IrValue::Kind::Param;
      v.id = slot;
      v.type = ty;
      return v;
    };
    auto load_local = [&](uint32_t slot, const IrType& ty) {
      IrInstruction ld;
      ld.op = IrOp::LoadLocal;
      ld.slot = slot;
      ld.result = temp_value(new_temp(), ty);
      ld.range = fn->range;
      return ld;
    };

    IrBasicBlock bb;
    bb.id = 0;
    bb.range = fn->range;
    // Entry: copy incoming parameters into their slots.
    for (const IrParam& p : tramp.params) {
      IrInstruction st;
      st.op = IrOp::StoreLocal;
      st.slot = p.slot;
      st.operands.push_back(param_value(p.slot, p.type));
      st.range = fn->range;
      bb.instructions.push_back(st);
    }
    // env is used by every conversion call: load it once (the temp
    // stays live across the calls; the register allocator spills or
    // keeps it in a callee-saved register).
    IrInstruction env_ld = load_local(0, ptr_type);
    IrValue env = env_ld.result;
    bb.instructions.push_back(env_ld);
    // handle is the receiver of the Tie call.
    IrInstruction handle_ld = load_local(2, i64_type);
    IrValue handle = handle_ld.result;
    bb.instructions.push_back(handle_ld);

    // Convert the arguments. Trampoline param slot for declared Tie
    // param i (0-based) is 3 + i.
    std::vector<IrValue> call_args;
    call_args.push_back(handle);
    std::vector<IrType> call_param_types;
    call_param_types.push_back(i64_type);
    for (size_t i = 0; i < fn->signature.params.size(); ++i) {
      const IrType& tie_ty = fn->signature.params[i];
      uint32_t slot = static_cast<uint32_t>(3 + i);
      if (tie_ty.kind == IrTypeKind::Text) {
        // jstring (Ptr) -> TdString* (Text).
        IrInstruction jstr_ld = load_local(slot, ptr_type);
        IrValue jstr = jstr_ld.result;
        bb.instructions.push_back(jstr_ld);
        IrInstruction conv;
        conv.op = IrOp::CallNative;
        conv.symbol = "td_js_arg_string";
        IrSignature csig;
        csig.name = "td_js_arg_string";
        csig.return_type = text_type;
        csig.params.push_back(ptr_type);
        csig.params.push_back(ptr_type);
        conv.signature = csig;
        conv.has_signature = true;
        conv.result = temp_value(new_temp(), text_type);
        conv.operands.push_back(env);
        conv.operands.push_back(jstr);
        conv.range = fn->range;
        call_args.push_back(conv.result);
        call_param_types.push_back(text_type);
        bb.instructions.push_back(conv);
      } else {
        IrInstruction ld = load_local(slot, tie_ty);
        call_args.push_back(ld.result);
        call_param_types.push_back(tie_ty);
        bb.instructions.push_back(ld);
      }
    }

    // Call the Tie method (direct Call; the handle is `this`).
    IrInstruction call;
    call.op = IrOp::Call;
    call.symbol = fn->qualified_name;
    IrSignature call_sig;
    call_sig.name = fn->qualified_name;
    call_sig.return_type = fn->signature.return_type;
    call_sig.params = call_param_types;
    call.signature = call_sig;
    call.has_signature = true;
    call.operands = call_args;
    call.range = fn->range;
    const bool is_void_ret =
        fn->signature.return_type.kind == IrTypeKind::Void;
    IrValue call_result;
    if (!is_void_ret) {
      call.result = temp_value(new_temp(), fn->signature.return_type);
      call_result = call.result;
    }
    bb.instructions.push_back(call);

    // Return: convert a Text result back to jstring; anything else
    // passes through (float/double keep their d registers).
    IrInstruction ret;
    ret.op = IrOp::Return;
    ret.range = fn->range;
    if (fn->signature.return_type.kind == IrTypeKind::Text) {
      IrInstruction conv;
      conv.op = IrOp::CallNative;
      conv.symbol = "td_js_result_string";
      IrSignature csig;
      csig.name = "td_js_result_string";
      csig.return_type = ptr_type;
      csig.params.push_back(ptr_type);
      csig.params.push_back(text_type);
      conv.signature = csig;
      conv.has_signature = true;
      conv.result = temp_value(new_temp(), ptr_type);
      conv.operands.push_back(env);
      conv.operands.push_back(call_result);
      conv.range = fn->range;
      ret.operands.push_back(conv.result);
      bb.instructions.push_back(conv);
    } else if (!is_void_ret) {
      ret.operands.push_back(call_result);
    }
    bb.instructions.push_back(ret);

    tramp.blocks.push_back(std::move(bb));
    module_->functions.push_back(std::move(tramp));
  }
}

// ---------------------------------------------------------------------------
// Class table (incl. vtable slots)
// ---------------------------------------------------------------------------

const IrClass* IrBuilder::find_class(const std::string& qualified_name) const {
  auto it = class_by_name_.find(qualified_name);
  return it == class_by_name_.end() ? nullptr : it->second;
}

// D-INT-56: walk the base chain; true when it reaches the Tiecode
// Activity base (结绳.安卓.活动 or 活动). The cycle guard is
// defensive (Sema rejects cyclic bases, but the IR builder must not
// loop forever on a malformed module).
bool IrBuilder::class_is_activity(const std::string& qualified_name) const {
  std::set<std::string> seen;
  const IrClass* cls = find_class(qualified_name);
  while (cls != nullptr) {
    if (cls->base_name == "结绳.安卓.活动" || cls->base_name == "活动")
      return true;
    if (!seen.insert(cls->qualified_name).second) return false;
    cls = find_class(cls->base_name);
  }
  return false;
}

// D-INT-66: an Activity `this` field access in a native function must
// go to the carrier (the canonical store for Activity fields), not
// the native object's stale copy. Only native functions whose class
// is an Activity qualify; DEX methods already target the carrier
// (iget/iput), and float/double fields are excluded (no bitcast op
// yet to move their raw bits through an i64).
bool IrBuilder::activity_field_redirectable(
    const FuncState& st, const IrType& field_type) const {
  if (st.is_dex) return false;
  if (st.fn == nullptr) return false;
  if (!class_is_activity(st.fn->class_name)) return false;
  if (field_type.kind == IrTypeKind::F32 ||
      field_type.kind == IrTypeKind::F64) {
    return false;
  }
  return true;
}

IrValue IrBuilder::emit_carrier_field_get(FuncState& st,
                                          const std::string& field_name,
                                          const IrType& field_type,
                                          const SourceRange& range) {
  uint32_t name_id = intern_string(field_name);
  // D-INT-102: 载体字段描述符走 ir_carrier_field_descriptor——任务<…>
  // 以 J（原生句柄）存放；ir_type_descriptor(Task) 返 ""，用它会使
  // 运行时报 bad name/sig id、get 返 0（V-C3 崩溃根因）。
  std::string sig = ir_carrier_field_descriptor(field_type);
  uint32_t sig_id = intern_string(sig);
  bool is_text = field_type.kind == IrTypeKind::Text;
  std::string helper =
      is_text ? "td_activity_field_get_text" : "td_activity_field_get";
  IrInstruction call;
  call.op = IrOp::CallNative;
  call.symbol = helper;
  call.result = new_temp(st, field_type, range);
  IrValue name_v;
  name_v.kind = IrValue::Kind::ConstInt;
  name_v.type = i32_type();
  name_v.int_value = static_cast<int64_t>(name_id);
  IrValue sig_v;
  sig_v.kind = IrValue::Kind::ConstInt;
  sig_v.type = i32_type();
  sig_v.int_value = static_cast<int64_t>(sig_id);
  call.operands.push_back(name_v);
  call.operands.push_back(sig_v);
  IrSignature csig;
  csig.name = helper;
  csig.return_type = field_type;
  csig.params.push_back(i32_type());
  csig.params.push_back(i32_type());
  call.signature = csig;
  call.has_signature = true;
  call.range = range;
  IrValue out = call.result;
  emit(st, call);
  return out;
}

void IrBuilder::emit_carrier_field_set(FuncState& st,
                                       const std::string& field_name,
                                       const IrType& field_type, IrValue value,
                                       const SourceRange& range) {
  uint32_t name_id = intern_string(field_name);
  // D-INT-102：同 emit_carrier_field_get，任务<…> 以 J 存放。
  std::string sig = ir_carrier_field_descriptor(field_type);
  uint32_t sig_id = intern_string(sig);
  bool is_text = field_type.kind == IrTypeKind::Text;
  std::string helper =
      is_text ? "td_activity_field_set_text" : "td_activity_field_set";
  // Widen integers to i64 so the helper (which takes an int64_t)
  // reads a clean 64-bit value: a bare i32 in a w register leaves
  // the upper half of x2 unspecified (AAPCS64). Pointers and i64
  // already fill the register.
  IrValue wide = value;
  if (field_type.kind == IrTypeKind::Bool ||
      field_type.kind == IrTypeKind::I8 ||
      field_type.kind == IrTypeKind::U8 ||
      field_type.kind == IrTypeKind::I16 ||
      field_type.kind == IrTypeKind::U16 ||
      field_type.kind == IrTypeKind::I32 ||
      field_type.kind == IrTypeKind::U32) {
    IrType i64;
    i64.kind = IrTypeKind::I64;
    IrInstruction conv;
    conv.op = IrOp::Conv;
    conv.result = new_temp(st, i64, range);
    conv.operands.push_back(value);
    conv.range = range;
    wide = conv.result;
    emit(st, conv);
  }
  IrInstruction call;
  call.op = IrOp::CallNative;
  call.symbol = helper;
  IrValue name_v;
  name_v.kind = IrValue::Kind::ConstInt;
  name_v.type = i32_type();
  name_v.int_value = static_cast<int64_t>(name_id);
  IrValue sig_v;
  sig_v.kind = IrValue::Kind::ConstInt;
  sig_v.type = i32_type();
  sig_v.int_value = static_cast<int64_t>(sig_id);
  call.operands.push_back(name_v);
  call.operands.push_back(sig_v);
  call.operands.push_back(wide);
  IrSignature csig;
  csig.name = helper;
  csig.return_type.kind = IrTypeKind::Void;
  csig.params.push_back(i32_type());
  csig.params.push_back(i32_type());
  csig.params.push_back(wide.type);
  call.signature = csig;
  call.has_signature = true;
  call.range = range;
  emit(st, call);
}

void IrBuilder::build_class_table() {
  for (const auto& cls : hir_->classes)
    module_->classes.push_back(build_class(*cls));
  for (const auto& c : module_->classes) class_by_name_[c.qualified_name] = &c;
}

IrClass IrBuilder::build_class(const HirClass& cls) {
  IrClass out;
  out.qualified_name = cls.qualified_name;
  out.base_name = cls.base_name;
  for (const HirField& f : cls.fields) {
    IrField nf;
    nf.name = f.name;
    nf.type = ir_type_from(f.type);
    nf.is_static = f.is_static;
    out.fields.push_back(nf);
  }
  // Vtable: base-class methods first (in base order), then this class's
  // own methods; an override keeps the base slot.
  std::vector<IrMethodInfo> vtable;
  if (!cls.base_name.empty()) {
    // The base may be a class from another module (e.g. a builtin with no
    // methods in this module); missing base means an empty vtable prefix.
    auto base_it = std::find_if(
        hir_->classes.begin(), hir_->classes.end(),
        [&](const std::unique_ptr<HirClass>& c) {
          return c->qualified_name == cls.base_name;
        });
    if (base_it != hir_->classes.end()) {
      IrClass base = build_class(**base_it);
      vtable = base.methods;
    }
  }
  for (const auto& fn : cls.methods) {
    IrMethodInfo info;
    info.name = fn->signature.name;
    info.signature = ir_signature_from(fn->signature);
    info.is_static = fn->is_static;
    if (info.is_static) {
      info.vtable_slot = 0;
      out.methods.push_back(info);
      continue;
    }
    // Override? Same name + same parameter types.
    uint32_t slot = static_cast<uint32_t>(vtable.size());
    for (size_t i = 0; i < vtable.size(); ++i) {
      const IrMethodInfo& cand = vtable[i];
      if (cand.name != info.name) continue;
      if (cand.signature.params.size() != info.signature.params.size())
        continue;
      bool same = true;
      for (size_t j = 0; j < cand.signature.params.size(); ++j) {
        if (cand.signature.params[j] != info.signature.params[j]) {
          same = false;
          break;
        }
      }
      if (same) {
        slot = static_cast<uint32_t>(i);
        break;
      }
    }
    info.vtable_slot = slot;
    if (slot == vtable.size()) vtable.push_back(info);
    else vtable[slot] = info;
    out.methods.push_back(info);
  }
  for (const HirEvent& e : cls.events) {
    IrEventInfo info;
    info.name = e.name;
    info.number = e.number;
    // The handler function is named "<Class>.<object>.<event>"; find it
    // among the class's event-handler methods (HirEvent carries no
    // handler name of its own).
    for (const auto& fn : cls.methods) {
      if (!fn->is_event_handler) continue;
      const std::string& q = fn->qualified_name;
      if (q.size() > e.name.size() + 1 &&
          q.compare(q.size() - e.name.size(), e.name.size(), e.name) == 0 &&
          q[q.size() - e.name.size() - 1] == '.') {
        info.handler_name = q;
        break;
      }
    }
    out.events.push_back(info);
  }
  return out;
}

int IrBuilder::vtable_slot_for(const std::string& class_name,
                               const std::string& method_name,
                               const FunctionSignature& sig) {
  // Returns -1 when the method is not in the class's vtable (caller
  // reports TD-I-102); slot 0 is a valid slot, so it cannot mean failure.
  const IrClass* cls = find_class(class_name);
  if (cls == nullptr) return -1;
  IrSignature want = ir_signature_from(sig);
  for (const IrMethodInfo& m : cls->methods) {
    if (m.is_static || m.name != method_name) continue;
    if (m.signature.params.size() != want.params.size()) continue;
    bool same = true;
    for (size_t i = 0; i < m.signature.params.size(); ++i) {
      if (m.signature.params[i] != want.params[i]) {
        same = false;
        break;
      }
    }
    if (same) return static_cast<int>(m.vtable_slot);
  }
  return -1;
}

int IrBuilder::event_number_for(const std::string& class_name,
                                const std::string& event_name) {
  const IrClass* cls = find_class(class_name);
  if (cls == nullptr) return -1;
  for (const IrEventInfo& e : cls->events)
    if (e.name == event_name) return e.number;
  return -1;
}

// ---------------------------------------------------------------------------
// Block / temp / slot helpers
// ---------------------------------------------------------------------------

uint32_t IrBuilder::new_block(FuncState& st, const SourceRange& range) {
  IrBasicBlock bb;
  bb.id = st.next_block++;
  bb.range = range;
  st.ir->blocks.push_back(bb);
  return bb.id;
}

IrBasicBlock& IrBuilder::block(FuncState& st, uint32_t id) {
  for (auto& b : st.ir->blocks)
    if (b.id == id) return b;
  // Should never happen: blocks are created via new_block only.
  return st.ir->blocks.back();
}

void IrBuilder::emit(FuncState& st, IrInstruction instr) {
  block(st, st.current_block).instructions.push_back(std::move(instr));
}

bool IrBuilder::current_closed(const FuncState& st) const {
  const IrBasicBlock* bb = nullptr;
  for (const auto& b : st.ir->blocks)
    if (b.id == st.current_block) {
      bb = &b;
      break;
    }
  if (bb == nullptr || bb->instructions.empty()) return false;
  return ir_op_is_terminator(bb->instructions.back().op);
}

void IrBuilder::jump_to(FuncState& st, uint32_t target,
                        const SourceRange& range) {
  IrInstruction j;
  j.op = IrOp::Jump;
  IrValue tgt;
  tgt.kind = IrValue::Kind::ConstInt;
  tgt.type = i32_type();
  tgt.int_value = static_cast<int64_t>(target);
  j.operands.push_back(tgt);
  j.range = range;
  emit(st, j);
}

void IrBuilder::fallthrough_to(FuncState& st, uint32_t target,
                               const SourceRange& range) {
  if (!current_closed(st)) jump_to(st, target, range);
}

IrValue IrBuilder::new_temp(FuncState& st, const IrType& type,
                            const SourceRange& range) {
  (void)range;
  IrValue v;
  v.kind = IrValue::Kind::Temp;
  v.type = type;
  v.id = st.temp_counter++;
  return v;
}

IrValue IrBuilder::zero_value(const IrType& type, const SourceRange& range) {
  (void)range;
  IrValue v;
  v.type = type;
  switch (type.kind) {
    case IrTypeKind::Bool:
      v.kind = IrValue::Kind::ConstBool;
      v.bool_value = false;
      break;
    case IrTypeKind::F32:
    case IrTypeKind::F64:
      v.kind = IrValue::Kind::ConstFloat;
      v.float_value = 0.0;
      break;
    default:
      if (is_reference(type)) {
        v.kind = IrValue::Kind::ConstNull;
      } else {
        v.kind = IrValue::Kind::ConstInt;
        v.int_value = 0;
      }
      break;
  }
  return v;
}

IrValue IrBuilder::const_int(int64_t v, const IrType& type,
                             const SourceRange& range) {
  (void)range;
  IrValue out;
  out.kind = IrValue::Kind::ConstInt;
  out.type = type;
  out.int_value = v;
  return out;
}

IrValue IrBuilder::const_bool(bool v, const SourceRange& range) {
  (void)range;
  IrValue out;
  out.kind = IrValue::Kind::ConstBool;
  out.type = bool_type();
  out.bool_value = v;
  return out;
}

IrValue IrBuilder::load_local(FuncState& st, uint32_t slot, const IrType& type,
                              const SourceRange& range) {
  IrInstruction instr;
  instr.op = IrOp::LoadLocal;
  instr.result = new_temp(st, type, range);
  instr.slot = slot;
  instr.range = range;
  IrValue out = instr.result;
  emit(st, instr);
  return out;
}

IrValue IrBuilder::bitcast_if_needed(FuncState& st, IrValue value,
                                     const IrType& target,
                                     const SourceRange& range) {
  if (value.type == target) return value;
  IrInstruction bc;
  bc.op = IrOp::Bitcast;
  bc.result = new_temp(st, target, range);
  bc.operands.push_back(value);
  bc.range = range;
  IrValue out = bc.result;
  emit(st, bc);
  return out;
}

void IrBuilder::store_local(FuncState& st, uint32_t slot, IrValue value,
                            const SourceRange& range) {
  IrInstruction instr;
  instr.op = IrOp::StoreLocal;
  instr.slot = slot;
  instr.operands.push_back(value);
  instr.range = range;
  emit(st, instr);
}

uint32_t IrBuilder::alloc_slot(FuncState& st, const std::string& name,
                               const IrType& type) {
  uint32_t slot = st.next_slot++;
  st.slot_by_name[name] = slot;
  IrLocal local;
  local.name = name;
  local.type = type;
  local.slot = slot;
  st.ir->locals.push_back(local);
  return slot;
}

uint32_t IrBuilder::lookup_slot(FuncState& st, const std::string& name,
                                const SourceRange& range) {
  for (auto it = st.scopes.rbegin(); it != st.scopes.rend(); ++it) {
    auto found = it->find(name);
    if (found != it->end()) return found->second;
  }
  error(range, "内部错误：局部变量 '" + name + "' 无槽位（HIR 不一致）");
  return 0;
}

IrValue IrBuilder::this_value(FuncState& st, const SourceRange& range) {
  uint32_t slot = lookup_slot(st, "本对象", range);
  if (failed_) return IrValue{};
  IrType type;
  // 槽位类型为准（第 3 段 W4）：$code 合成方法的接收者参数是包围类
  // 类型，而函数所属类是持有类；用 fn->class_name 会与槽位类型不符
  // （校验器 load_local 检查要求结果类型 == 槽位类型）。普通方法
  // 两者相同，无变化；槽位非参数时（被 Java 局部遮挡，极罕见）退回
  // 旧行为。
  type.kind = IrTypeKind::Class;
  type.qualified_name = st.fn->class_name;
  // B2-3: the fallback class is a .t class (no DEX form); a $code
  // synthetic method's receiver is a param, handled below.
  type.has_dex_form = false;
  if (st.ir != nullptr) {
    for (const IrParam& p : st.ir->params) {
      if (p.slot == slot) {
        type = p.type;
        break;
      }
    }
  }
  return load_local(st, slot, type, range);
}

uint32_t IrBuilder::intern_string(const std::string& text) {
  for (size_t i = 0; i < module_->string_table.size(); ++i)
    if (module_->string_table[i] == text) return static_cast<uint32_t>(i);
  module_->string_table.push_back(text);
  return static_cast<uint32_t>(module_->string_table.size() - 1);
}

IrValue IrBuilder::string_value(FuncState& st, uint32_t string_id,
                                const SourceRange& range) {
  if (st.is_dex) {
    // 第 3 段 W4：DEX 方法内的字符串字面量是 java.lang.String，
    // 降为 IrValue StringLit（DEX 编译器发 const-string）；不是
    // 结绳 Text，不走 CallNative td_string_from_utf8。
    IrValue v;
    v.kind = IrValue::Kind::StringLit;
    v.id = string_id;
    v.type.kind = IrTypeKind::Class;
    v.type.qualified_name = "java.lang.String";
    // B2-3: java.lang.String is a real DEX class.
    v.type.has_dex_form = true;
    return v;
  }
  // String literals are materialised by the runtime helper
  // td_string_from_utf8(table_id) (§4.7).
  IrInstruction call;
  call.op = IrOp::CallNative;
  call.symbol = "td_string_from_utf8";
  IrType text;
  text.kind = IrTypeKind::Text;
  call.result = new_temp(st, text, range);
  IrValue id;
  id.kind = IrValue::Kind::ConstInt;
  id.type = i32_type();
  id.int_value = static_cast<int64_t>(string_id);
  call.operands.push_back(id);
  IrSignature sig;
  sig.return_type = text;
  sig.params.push_back(i32_type());
  sig.name = "td_string_from_utf8";
  call.signature = sig;
  call.has_signature = true;
  call.range = range;
  IrValue out = call.result;
  emit(st, call);
  return out;
}

void IrBuilder::check_null(FuncState& st, const IrValue& value,
                           const SourceRange& range) {
  IrInstruction instr;
  instr.op = IrOp::CheckNull;
  instr.operands.push_back(value);
  instr.range = range;
  emit(st, instr);
}

// ---------------------------------------------------------------------------
// Function lowering
// ---------------------------------------------------------------------------

IrSyntheticClass IrBuilder::build_synthetic_class(
    const HirSyntheticClass& sc) {
  IrSyntheticClass out;
  out.qualified_name = sc.name;
  out.super_name = sc.super_name;
  out.interfaces = sc.interfaces;
  for (const HirSyntheticClass::CapturedField& f : sc.captured_fields) {
    IrField nf;
    nf.name = f.name;
    nf.type = ir_type_from(f.type);
    nf.is_static = false;
    out.captured_fields.push_back(nf);
  }
  out.super_ctor_arg_count = sc.super_ctor_arg_count;
  for (const Type* t : sc.super_ctor_arg_types)
    out.super_ctor_arg_types.push_back(ir_type_from(t));
  out.range = sc.range;
  return out;
}

void IrBuilder::lower_function(const HirFunction& fn, IrFunction* out) {
  // 第 4 阶段 C4：异步方法不走普通降法，改走状态机降法（设计稿 §6）：
  // 帧类型 + 入口函数（单函数 + 状态标号分发）。异步方法不进 DEX
  // 合成类/$code 持有类（out 非空时 is_async 不应为真——见
  // lower_state_machine 的 TD-I-104 护栏）。
  if (fn.is_async) {
    lower_state_machine(fn, out);
    return;
  }
  FuncState st;
  st.fn = &fn;
  // 第 3 段 W4：DEX 方法 = 合成类/$code 持有类方法（out 非空）或
  // 生命周期覆写（is_lifecycle_override）；其余为原生结绳方法。
  st.is_dex = (out != nullptr) || fn.is_lifecycle_override;
  IrFunction irfn;
  irfn.qualified_name = fn.qualified_name;
  irfn.class_name = fn.class_name;
  irfn.signature = ir_signature_from(fn.signature);
  irfn.range = fn.range;
  irfn.is_event_handler = fn.is_event_handler;
  irfn.is_init = fn.is_init;
  irfn.is_lifecycle_override = fn.is_lifecycle_override;
  irfn.is_js_interface = fn.is_js_interface;  // 第 3 段 W5
  // Slots: parameters first. HIR convention: for instance methods
  // (signature.has_this) param_names[0] is `本对象` and the signature's
  // params list excludes it, so the i-th real parameter is
  // signature.params[i-1] at slot i.
  if (fn.signature.has_this) {
    IrParam this_p;
    this_p.name = "本对象";
    this_p.type = ir_type_from(fn.signature.this_type);
    this_p.slot = 0;
    irfn.params.push_back(this_p);
    for (size_t i = 1; i < fn.param_names.size(); ++i) {
      IrParam p;
      p.name = fn.param_names[i];
      p.type = (i - 1) < fn.signature.params.size()
                   ? ir_type_from(fn.signature.params[i - 1].type)
                   : IrType{};
      p.slot = static_cast<uint32_t>(i);
      irfn.params.push_back(p);
    }
  } else {
    for (size_t i = 0; i < fn.param_names.size(); ++i) {
      IrParam p;
      p.name = fn.param_names[i];
      p.type = i < fn.signature.params.size()
                   ? ir_type_from(fn.signature.params[i].type)
                   : IrType{};
      p.slot = static_cast<uint32_t>(i);
      irfn.params.push_back(p);
    }
  }
  st.next_slot = static_cast<uint32_t>(fn.param_names.size());
  st.ir = &irfn;
  st.scopes.push_back({});
  for (const IrParam& p : irfn.params) st.scopes.back()[p.name] = p.slot;

  uint32_t entry = new_block(st, fn.range);
  st.current_block = entry;
  // Entry: copy incoming parameters into their slots (§3.4 #3).
  for (const IrParam& p : irfn.params) {
    IrValue in;
    in.kind = IrValue::Kind::Param;
    in.type = p.type;
    in.id = p.slot;
    in.name = p.name;
    store_local(st, p.slot, in, fn.range);
  }

  lower_stmt_list(fn.body, st);

  // Falling off the end: void methods get an implicit return; non-void
  // methods were already reported by Sema (TD-F-308), so close with
  // Unreachable to fail closed.
  if (!current_closed(st)) {
    if (is_void(irfn.signature.return_type)) {
      IrInstruction ret;
      ret.op = IrOp::Return;
      ret.range = fn.range;
      emit(st, ret);
    } else {
      IrInstruction un;
      un.op = IrOp::Unreachable;
      un.range = fn.range;
      emit(st, un);
    }
  }
  if (failed_) return;
  if (out != nullptr)
    *out = std::move(irfn);
  else
    module_->functions.push_back(std::move(irfn));
}

// ---- 第 4 阶段 C4：状态机降法（设计稿 §6）----
//
// 异步方法 -> 帧类型 + 入口函数：
//   帧 `<方法限定名>$Frame`（堆上结构体）：固定前缀（__state / __task /
//   __err_code / __err_msg / __cancelled / __home_sched / __result，
//   见 D-58 的顺序）+ 参数（`__live_<参数名>`，含 本对象）+ 跨段存活局部
//   （`__live_<原名>__<n>`）+ 每 await 一点一个 `__await_task_<k>` +
//   含 await 的循环/匹配的内部槽位（`__live_<槽位名>`）。
//   入口函数签名 `(帧) -> 空`（单参数为帧对象）；blocks[0] 为状态
//   分发块（按帧 __state 分发到各段入口：0 -> 段 0，k+1 -> 第 k 个
//   等待点的恢复块，-1/其它 -> 返回）；段数 = 等待点数 + 1。
//   段尾三选一：挂起（登记依赖 + 置段号 + Suspend）、完成（填结果槽
//   + td_task_complete + 返回）、落入下一段（直接跳，无 Suspend）。
//   快速路径（S4-C10）：段尾 td_task_is_done 检查，被等任务已完成
//   时直接取值、不登记依赖、不发 Suspend（同一段内执行）；已失败/
//   已取消同样快速传播（登记时运行时把错误/取消写进本任务帧，
//   随后检查即返回，不挂起）。
//   helper 契约（C6 实现本体，见 DEVIATIONS.md D-48/D-58–D-61）：
//   td_task_new(frame, entry) -> Ptr（建任务、绑帧、置帧 __task 与
//   固定前缀初值）；td_task_new_dedicated(frame, entry)（独立线程=真
//   的调用点）；td_task_complete(task)（结果已在帧 __result）；
//   td_task_fail(task, code, msg)；td_task_await_register(awaited,
//   waiter) -> T（被等任务已成功时直接回值且不登记；已失败/已取消
//   时把同一错误/取消写进等待者帧并回占位值；未决时登记并回占位值；
//   浮点 T 按宽度分符号，见 await_register_symbol / DEVIATIONS.md
//   D-53）；td_task_is_done(task) -> Bool（是否已终态）；
//   td_task_resume(task)（恢复投递到归属调度器）；td_task_finish(task)
//   （热启动调用点在同步执行第 0 段之后调，终态则释放帧）。

void IrBuilder::add_frame_field(FuncState& st, const std::string& field,
                                const IrType& type,
                                const SourceRange& range) {
  FuncState::StateMachine& sm = *st.sm;
  for (const IrField& f : sm.frame_class.fields) {
    if (f.name != field) continue;
    if (f.type != type) {
      error_coro(range, "内部错误：帧字段 '" + field + "' 类型冲突（HIR 不一致）");
      return;
    }
    return;  // 已存在且同类型：幂等。
  }
  IrField f;
  f.name = field;
  f.type = type;
  sm.frame_class.fields.push_back(f);
}

void IrBuilder::register_frame_slot(FuncState& st, uint32_t slot,
                                    const std::string& field,
                                    const IrType& type,
                                    const SourceRange& range) {
  FuncState::StateMachine& sm = *st.sm;
  add_frame_field(st, field, type, range);
  if (failed_) return;
  // 第 4 阶段 C14：帧字段溯源。内部槽位名恒为 `__live_<X>`，X 即槽位
  // 自身名：循环条目时 X 为源码变量名（如 `__live_条目`），循环/匹配
  // 内部槽位时 X 为确定性内部名（如 `__loop#0_var`、`__match#0`）。
  // 两类均可溯源（源码变量名或固定前缀），无随机名。
  std::string source = field;
  // "__live_" 7 字符。
  if (field.rfind("__live_", 0) == 0) source = field.substr(7);
  bool noted = false;
  for (const auto& f : sm.frame_field_debug)
    if (f.field == field) noted = true;
  if (!noted) {
    StateMachineFrameField ff;
    ff.field = field;
    ff.source = source;
    ff.range = range;
    sm.frame_field_debug.push_back(ff);
  }
  for (const auto& fs : sm.frame_slots)
    if (fs.slot == slot) return;  // 已登记：幂等。
  FuncState::StateMachine::FrameSlot entry;
  entry.slot = slot;
  entry.field = field;
  entry.type = type;
  sm.frame_slots.push_back(entry);
}

IrValue IrBuilder::load_frame(FuncState& st, const SourceRange& range) {
  FuncState::StateMachine& sm = *st.sm;
  return load_local(st, sm.frame_slot, sm.frame_type, range);
}

IrValue IrBuilder::load_frame_field(FuncState& st, IrValue frame_value,
                                    const std::string& field,
                                    const IrType& type,
                                    const SourceRange& range) {
  return load_frame_field_as(st, frame_value, st.sm->frame_class_name,
                             field, type, range);
}

IrValue IrBuilder::load_frame_field_as(FuncState& st, IrValue frame_value,
                                       const std::string& frame_class,
                                       const std::string& field,
                                       const IrType& type,
                                       const SourceRange& range) {
  IrInstruction instr;
  instr.op = IrOp::LoadField;
  instr.result = new_temp(st, type, range);
  instr.field_name = field;
  instr.class_name = frame_class;
  instr.operands.push_back(frame_value);
  instr.range = range;
  IrValue out = instr.result;
  emit(st, instr);
  return out;
}

void IrBuilder::store_frame_field(FuncState& st, IrValue frame_value,
                                  const std::string& field, IrValue value,
                                  const SourceRange& range) {
  store_frame_field_as(st, frame_value, st.sm->frame_class_name, field,
                       value, range);
}

void IrBuilder::store_frame_field_as(FuncState& st, IrValue frame_value,
                                     const std::string& frame_class,
                                     const std::string& field, IrValue value,
                                     const SourceRange& range) {
  IrInstruction instr;
  instr.op = IrOp::StoreField;
  instr.field_name = field;
  instr.class_name = frame_class;
  instr.operands.push_back(frame_value);
  instr.operands.push_back(value);
  instr.range = range;
  emit(st, instr);
}

namespace {

// 第 4 阶段 C5（D-53 定案）：`td_task_await_register` 返回 T 的调用
// 约定。T 走 AAPCS64 的自然返回寄存器：非浮点（整数/指针/引用/
// 逻辑型）在 x0；f32 在 s0、f64 在 d0。C 语言一个符号只能有一种返回
// 类型，故浮点 T 用按宽度分出的符号（C6 实现三个入口，本体共享）：
//   td_task_await_register     — 非浮点 T（x0）
//   td_task_await_register_f32 — T = f32（s0）
//   td_task_await_register_f64 — T = f64（d0）
// 后端的通用 CallNative 路径已按返回类型取 x0/s0/d0（layout_ret），
// 故三个符号都不用后端特判。注意：await_type 为空（`等待` 不产值）
// 时走非浮点符号（返回类型即 void，无寄存器可言）。
std::string await_register_symbol(const IrType& await_type) {
  if (await_type.kind == IrTypeKind::F32) {
    return "td_task_await_register_f32";
  }
  if (await_type.kind == IrTypeKind::F64) {
    return "td_task_await_register_f64";
  }
  return "td_task_await_register";
}

}  // namespace

IrValue IrBuilder::emit_task_call(FuncState& st, const std::string& symbol,
                                  const IrType& result_type,
                                  const std::vector<IrValue>& args,
                                  const SourceRange& range) {
  IrInstruction call;
  call.op = IrOp::CallNative;
  call.symbol = symbol;
  call.has_signature = true;
  call.signature.return_type = result_type;
  for (const IrValue& a : args) call.signature.params.push_back(a.type);
  call.range = range;
  if (!is_void(result_type)) call.result = new_temp(st, result_type, range);
  call.operands = args;
  IrValue out = call.result;
  emit(st, call);
  return out;
}

void IrBuilder::emit_branch_to(FuncState& st, IrValue cond, uint32_t then_bb,
                               uint32_t else_bb, const SourceRange& range) {
  // Branch 的目标块以 ConstInt 操作数编码（与 If/Match 降法同款）：
  // operands = [条件, then 块号, else 块号]。
  IrInstruction br;
  br.op = IrOp::Branch;
  br.operands.push_back(cond);
  IrValue then_v;
  then_v.kind = IrValue::Kind::ConstInt;
  then_v.type = i32_type();
  then_v.int_value = static_cast<int64_t>(then_bb);
  IrValue else_v = then_v;
  else_v.int_value = static_cast<int64_t>(else_bb);
  br.operands.push_back(then_v);
  br.operands.push_back(else_v);
  br.range = range;
  emit(st, br);
}

IrValue IrBuilder::emit_binary(FuncState& st, IrOp op, IrValue lhs,
                               IrValue rhs, const SourceRange& range) {
  IrInstruction instr;
  instr.op = op;
  instr.result = new_temp(st, bool_type(), range);
  instr.operands.push_back(lhs);
  instr.operands.push_back(rhs);
  instr.range = range;
  IrValue out = instr.result;
  emit(st, instr);
  return out;
}

void IrBuilder::emit_void_return(FuncState& st, const SourceRange& range) {
  IrInstruction ret;
  ret.op = IrOp::Return;
  ret.range = range;
  emit(st, ret);
}

void IrBuilder::emit_return_if_frame_cancelled(FuncState& st,
                                               const SourceRange& range) {
  IrValue frame = load_frame(st, range);
  IrValue cancelled =
      load_frame_field(st, frame, "__cancelled", bool_type(), range);
  uint32_t ret_bb = new_block(st, range);
  uint32_t next_bb = new_block(st, range);
  emit_branch_to(st, cancelled, ret_bb, next_bb, range);
  st.current_block = ret_bb;
  emit_void_return(st, range);
  st.current_block = next_bb;
}

void IrBuilder::emit_return_if_frame_failed(FuncState& st,
                                            const SourceRange& range) {
  IrValue frame = load_frame(st, range);
  IrValue err = load_frame_field(st, frame, "__err_code", i32_type(), range);
  IrValue nonzero = emit_binary(st, IrOp::Ne, err,
                                const_int(0, i32_type(), range), range);
  uint32_t ret_bb = new_block(st, range);
  uint32_t next_bb = new_block(st, range);
  emit_branch_to(st, nonzero, ret_bb, next_bb, range);
  st.current_block = ret_bb;
  emit_void_return(st, range);
  st.current_block = next_bb;
}

std::vector<IrBuilder::FuncState::StateMachine::FrameSlot>
IrBuilder::snapshot_frame_entries(FuncState& st) {
  FuncState::StateMachine& sm = *st.sm;
  std::vector<FuncState::StateMachine::FrameSlot> entries;
  // 参数：槽位在入口函数建帧时已分配（见 lower_state_machine）。
  for (const auto& kv : sm.params) {
    FuncState::StateMachine::FrameSlot entry;
    entry.slot = kv.first;
    entry.field = kv.second.field;
    entry.type = kv.second.type;
    entries.push_back(entry);
  }
  // 已提升局部：只含已分配槽位的声明（见 save_frame_entries 注释）。
  for (const auto& kv : sm.promoted) {
    auto slot_it = sm.decl_slots.find(kv.first);
    if (slot_it == sm.decl_slots.end()) continue;
    FuncState::StateMachine::FrameSlot entry;
    entry.slot = slot_it->second;
    entry.field = kv.second.field;
    entry.type = kv.second.type;
    entries.push_back(entry);
  }
  // 已登记的帧支撑槽位（循环/匹配内部槽）。
  for (const auto& fs : sm.frame_slots) entries.push_back(fs);
  return entries;
}

void IrBuilder::save_frame_entries(
    FuncState& st,
    const std::vector<FuncState::StateMachine::FrameSlot>& entries,
    const SourceRange& range) {
  IrValue frame = load_frame(st, range);
  for (const auto& entry : entries) {
    IrValue v = load_local(st, entry.slot, entry.type, range);
    store_frame_field(st, frame, entry.field, v, range);
  }
}

void IrBuilder::restore_frame_entries(
    FuncState& st,
    const std::vector<FuncState::StateMachine::FrameSlot>& entries,
    const SourceRange& range) {
  IrValue frame = load_frame(st, range);
  for (const auto& entry : entries) {
    IrValue v = load_frame_field(st, frame, entry.field, entry.type, range);
    store_local(st, entry.slot, v, range);
  }
}

namespace {

// 第 4 阶段 C14：一段的段首行解析（设计稿 §6.7“每段首指令映射到
// 源码行”）。段首指令 = 段入口块的第一条指令：行号取其 range；开头
// range 为空（行 0）或与方法 range 全等的指令是编译器生成的收尾
// （无用户指令的段只剩完成序列、空方法体），跳过；整块无可用指令
// 时回退到 fallback——段 0 用方法 range，第 k+1 段用第 k 个等待点
// 的语句 range（该段无用户指令——等待即方法末尾，恢复点即等待点
// 本身）。
SourceRange state_machine_segment_range(const IrFunction& irfn,
                                        const SourceRange& fn_range,
                                        uint32_t entry_bb,
                                        const SourceRange& fallback) {
  for (const IrBasicBlock& bb : irfn.blocks) {
    if (bb.id != entry_bb) continue;
    for (const IrInstruction& in : bb.instructions) {
      if (in.range.begin.line == 0) continue;
      if (in.range == fn_range) continue;
      return in.range;
    }
    break;
  }
  return fallback;
}

}  // namespace

void IrBuilder::lower_state_machine(const HirFunction& fn, IrFunction* out) {
  // 护栏：异步方法只许走模块函数路径（DEX 合成类 / $code 持有类方
  // 法不应为异步——sema 也不接受那里的 @异步方法；此处 fail-closed）。
  if (out != nullptr) {
    error_coro(fn.range, "内部错误：异步方法进入 DEX 合成路径（HIR 不一致）");
    return;
  }
  FuncState st;
  st.fn = &fn;
  st.is_dex = false;
  st.sm = std::make_unique<FuncState::StateMachine>();
  FuncState::StateMachine& sm = *st.sm;
  sm.active = true;

  // 1. 存活分析（HIR 层，见 analyze_coro_body）。
  CoroAnalysis analysis = analyze_coro_body(fn);
  sm.stmts_with_await = analysis.stmts_with_await;
  sm.promoted.clear();
  for (const auto& kv : analysis.promoted) {
    FuncState::StateMachine::PromotedLocal pl;
    pl.field = kv.second.field;
    pl.type = kv.second.type;
    sm.promoted[kv.first] = pl;
  }

  // 2. 结果类型与帧类（固定前缀按 D-58 顺序：__state / __task /
  //    __err_code / __err_msg / __cancelled / __home_sched / __result——
  //    __result 在固定前缀之后，且 void T 也占一个 8 字节槽位，见下）。
  const Type* result_type = fn.signature.return_type;
  sm.result_type = result_type;
  sm.result_is_void =
      result_type == nullptr || is_void(ir_type_from(result_type));
  sm.frame_class_name = fn.qualified_name + "$Frame";
  sm.frame_type.kind = IrTypeKind::Class;
  sm.frame_type.qualified_name = sm.frame_class_name;
  // B2-3: a $Frame class is a Tiecode class with no DEX class_def
  // (the frame lives natively; cf. CallVirtual on Tiecode classes).
  sm.frame_type.has_dex_form = false;
  sm.frame_class.qualified_name = sm.frame_class_name;
  auto add_fixed = [&](const std::string& name, const IrType& type) {
    IrField f;
    f.name = name;
    f.type = type;
    sm.frame_class.fields.push_back(f);
    // 第 4 阶段 C14：固定前缀字段溯源——源码即字段名本身，位置为
    // 方法声明行。
    StateMachineFrameField ff;
    ff.field = name;
    ff.source = name;
    ff.range = fn.range;
    sm.frame_field_debug.push_back(ff);
  };
  add_fixed("__state", i32_type());
  add_fixed("__task", ptr_type());
  add_fixed("__err_code", i32_type());
  add_fixed("__err_msg", text_type());
  add_fixed("__cancelled", bool_type());
  add_fixed("__home_sched", i32_type());
  // D-58：__result 恒在固定前缀之后（类型为声明结果类型；void T 时
  // 以指针占一个 8 字节哑槽位）。运行时按常量偏移读写前缀与 __result，
  // 帧上无类型信息，故 __result 若插在前缀中间会使 __err_code 等偏移
  // 随 T 的大小类变化（空 24 / 整数 28 / 文本 32），D-48 的“固定前缀
  // 布局编译期已知”即不成立；void T 无 __result 时 complete/登记读
  // __result 还会越过 48 字节帧尾。恒占槽位后前缀偏移恒为
  // __state@8、__task@16、__err_code@24、__err_msg@32、__cancelled@40、
  // __home_sched@44、__result@48，与 T 无关。
  add_fixed("__result", sm.result_is_void ? ptr_type()
                                           : ir_type_from(result_type));

  // 3. 入口函数：签名 (帧) -> 空；唯一参数 __frame 占槽位 0。
  IrFunction irfn;
  irfn.qualified_name = fn.qualified_name;
  irfn.class_name = fn.class_name;
  irfn.signature.return_type = void_type();
  irfn.signature.params.push_back(sm.frame_type);
  irfn.signature.name = fn.signature.name;
  irfn.signature.qualified_name = fn.qualified_name;
  irfn.range = fn.range;
  irfn.is_event_handler = fn.is_event_handler;
  irfn.is_init = fn.is_init;
  irfn.is_lifecycle_override = fn.is_lifecycle_override;
  irfn.is_js_interface = fn.is_js_interface;
  irfn.is_state_machine = true;
  IrParam frame_p;
  frame_p.name = "__frame";
  frame_p.type = sm.frame_type;
  frame_p.slot = 0;
  irfn.params.push_back(frame_p);
  st.ir = &irfn;
  st.next_slot = 1;
  sm.frame_slot = 0;
  st.scopes.push_back({});
  st.scopes.back()["__frame"] = 0;

  // 4. 参数槽位（局部槽位，非入口参数）：bb0 每次进入时从帧读出；
  //    挂起保存 / 恢复还原时与提升局部同款处理。
  for (size_t i = 0; i < fn.param_names.size(); ++i) {
    IrType type;
    if (fn.signature.has_this) {
      type = i == 0 ? ir_type_from(fn.signature.this_type)
                    : (i - 1) < fn.signature.params.size()
                          ? ir_type_from(fn.signature.params[i - 1].type)
                          : IrType{};
    } else {
      type = i < fn.signature.params.size()
                 ? ir_type_from(fn.signature.params[i].type)
                 : IrType{};
    }
    if (is_void(type)) {
      error_coro(fn.range, "内部错误：异步方法参数类型为空（HIR 不一致）");
      return;
    }
    std::string field = "__live_" + fn.param_names[i];
    IrField f;
    f.name = field;
    f.type = type;
    sm.frame_class.fields.push_back(f);
    // 第 4 阶段 C14：参数溯源——源码变量名即参数名，位置为方法声明行
    // （HIR 不记逐参数位置）。
    StateMachineFrameField ff;
    ff.field = field;
    ff.source = fn.param_names[i];
    ff.range = fn.range;
    sm.frame_field_debug.push_back(ff);
    uint32_t slot = alloc_slot(st, fn.param_names[i], type);
    FuncState::StateMachine::PromotedLocal pl;
    pl.field = field;
    pl.type = type;
    sm.params[slot] = pl;
    st.scopes.back()[fn.param_names[i]] = slot;
  }
  // 提升局部的帧字段（分析已定字段名与类型）。
  for (const auto& kv : sm.promoted) {
    IrField f;
    f.name = kv.second.field;
    f.type = kv.second.type;
    sm.frame_class.fields.push_back(f);
    // 第 4 阶段 C14：提升局部溯源——键即 VarDecl 节点，源码变量名
    // 与声明行直接取自该节点（字段名 `__live_<原名>__<n>` 已带原名）。
    StateMachineFrameField ff;
    ff.field = kv.second.field;
    ff.source = kv.first->name;
    ff.range = kv.first->range;
    sm.frame_field_debug.push_back(ff);
  }

  // 5. 体降法：bb0 留空（分发在体降完后填——恢复块 id 须先知道），
  //    段 0 为第一体块；帧参数先存槽（bb0 的分发与参数读出在第 7 步
  //    与分发一起填）。
  uint32_t dispatch_bb = new_block(st, fn.range);
  uint32_t seg0_bb = new_block(st, fn.range);
  // 第 4 阶段 C14：段 0 的入口块（段首行在体降完后解析，见末尾）。
  sm.segment_entry_blocks.push_back(seg0_bb);
  st.current_block = seg0_bb;
  lower_stmt_list(fn.body, st);
  if (failed_) return;

  // 6. 落尾：空结果的方法以完成态收尾（填结果槽无、标记完成、返回）；
  //    非空结果落尾是 sema 已报的缺失返回（TD-F-519），此处
  //    Unreachable 兜底（与普通降法同款）。
  if (!current_closed(st)) {
    if (sm.result_is_void) {
      IrValue frame = load_frame(st, fn.range);
      IrValue self =
          load_frame_field(st, frame, "__task", ptr_type(), fn.range);
      emit_task_call(st, "td_task_complete", void_type(), {self}, fn.range);
      emit_void_return(st, fn.range);
    } else {
      IrInstruction un;
      un.op = IrOp::Unreachable;
      un.range = fn.range;
      emit(st, un);
    }
  }
  if (failed_) return;

  // 7. 填 bb0：帧参数存槽 -> 参数读出 -> 状态分发（0 -> 段 0，
  //    k+1 -> 第 k 个等待点的恢复块，-1/其它 -> 返回）。
  irfn.state_machine_segments = sm.next_await + 1;
  st.current_block = dispatch_bb;
  {
    IrValue in;
    in.kind = IrValue::Kind::Param;
    in.type = sm.frame_type;
    in.id = 0;
    in.name = "__frame";
    store_local(st, 0, in, fn.range);
    IrValue frame = load_frame(st, fn.range);
    for (const auto& kv : sm.params) {
      IrValue v =
          load_frame_field(st, frame, kv.second.field, kv.second.type, fn.range);
      store_local(st, kv.first, v, fn.range);
    }
    for (uint32_t k = 0; k < sm.next_await; ++k) {
      IrValue state =
          load_frame_field(st, frame, "__state", i32_type(), fn.range);
      IrValue is_k = emit_binary(st, IrOp::Eq, state,
                                 const_int(static_cast<int64_t>(k) + 1,
                                           i32_type(), fn.range),
                                 fn.range);
      uint32_t else_bb = new_block(st, fn.range);
      emit_branch_to(st, is_k, sm.resume_blocks[k], else_bb, fn.range);
      st.current_block = else_bb;
    }
    // 段 0 的分发：state == 0 -> 段 0，否则（-1 完成态或未知）返回。
    IrValue state =
        load_frame_field(st, frame, "__state", i32_type(), fn.range);
    IrValue is_0 = emit_binary(st, IrOp::Eq, state,
                               const_int(0, i32_type(), fn.range), fn.range);
    uint32_t ret_bb = new_block(st, fn.range);
    emit_branch_to(st, is_0, seg0_bb, ret_bb, fn.range);
    st.current_block = ret_bb;
    emit_void_return(st, fn.range);
  }
  if (failed_) return;
  // 第 4 阶段 C14：段首行 + 帧字段溯源写入入口函数（体降完、分发填
  // 完后解析——续行块的指令此时才完整，落尾的完成序列亦已填入）。
  for (size_t s = 0; s < sm.segment_entry_blocks.size(); ++s) {
    SourceRange fallback = fn.range;
    if (s > 0 && s - 1 < sm.await_ranges.size())
      fallback = sm.await_ranges[s - 1];
    StateMachineSegmentLine sl;
    sl.segment = static_cast<uint32_t>(s);
    sl.range = state_machine_segment_range(irfn, fn.range,
                                           sm.segment_entry_blocks[s],
                                           fallback);
    irfn.state_machine_segment_lines.push_back(sl);
  }
  irfn.state_machine_frame_fields = sm.frame_field_debug;
  frame_classes_.push_back(std::move(sm.frame_class));
  module_->functions.push_back(std::move(irfn));
}

// 语句级等待点（HIR 提升已归一为 `__await#<k> = 等待 <任务>`；其它
// 形态的 Await 到 lower_expr 即 TD-I-104）。协议（设计稿 §6.5，
// helper 契约见本文件首注释）：
//   段尾：登记依赖（td_task_await_register；被等任务已终态时直接回
//   值且不登记，已失败/已取消时错误/取消已写进本任务帧）-> 查本任务
//   已取消/已失败（快速传播，S4-C10 (b1)，直接返回）-> 查被等任务
//   已完成（快速路径，S4-C10 (a1)，同一段内取值继续，不挂起）->
//   未决：保存已提升局部进帧、置段号、Suspend（被等任务、下一段号）
//   恢复：先查取消、再查失败（设计稿 §6.5 顺序）-> 还原已提升局部
//   -> 重登记取被等任务值 -> 再查取消/失败（C7：慢速路径的传播写
//   在重登记里，登记前查不到）-> 续行。
void IrBuilder::lower_await_stmt(const HirStmt& stmt, FuncState& st) {
  FuncState::StateMachine& sm = *st.sm;
  const HirExpr& aw = *stmt.init;
  if (!st.tries.empty()) {
    error_coro(stmt.range,
               "等待 在 try 体内暂不支持（第 4 阶段 C4；finally 内联与"
               "挂起的交互未定）");
    return;
  }
  uint32_t k = sm.next_await++;
  uint32_t await_slot = lookup_slot(st, stmt.name, stmt.range);
  if (failed_) return;
  IrType await_type = ir_type_from(aw.type);
  bool await_is_void = is_void(await_type);

  // 1. 被等任务。
  IrValue task = lower_expr(*aw.object, st);
  if (failed_) return;
  IrValue frame = load_frame(st, stmt.range);
  IrValue self = load_frame_field(st, frame, "__task", ptr_type(), stmt.range);
  // 2. 先保存挂起状态（D-62）：被等任务 + 已提升局部 + 段号，一律在
  // 登记之前写进帧。登记之后，被等任务的完成方 / 取消方可随时投递
  // 恢复——恢复入口按帧 __state 分发；若保存与置段号留在登记之后，
  // 恢复可能与慢速路径尾部（保存 + 置段号）并发执行：恢复读到旧段
  // 号 0 会重跑第 0 段（用户代码重复执行），或读到保存一半的局部。
  // 保存与登记之间无用户代码，局部值不变，故提前保存与慢速路径再
  // 保存一次等价；提前置段号亦无害——__state 只在入口分发时读，
  // 快速路径续行后 __state 仍为 k+1 不影响执行（再挂起时重写、
  // 完成时置 -1）。登记之后到 Suspend 之间不再写帧（只有读标志、
  // 查 is_done 与 Suspend 返回），恢复与尾部的并发即良性（D-60）。
  std::string task_field = "__await_task_" + std::to_string(k);
  add_frame_field(st, task_field, task.type, stmt.range);
  if (failed_) return;
  // 第 4 阶段 C14：被等任务槽溯源——操作数为 plain 变量时溯源即该
  // 变量名，否则为固定前缀 `__await_task_`；位置为等待语句行。
  // 段 k+1 的入口块（续行块）与等待点位置一并登记，段首行在体降完
  // 后解析（见 lower_state_machine 末尾）。
  {
    StateMachineFrameField ff;
    ff.field = task_field;
    ff.source = "__await_task_";
    if (aw.object != nullptr && aw.object->kind == HirExpr::Kind::Local)
      ff.source = aw.object->name;
    ff.range = stmt.range;
    sm.frame_field_debug.push_back(ff);
  }
  sm.await_ranges.push_back(stmt.range);
  // 保存快照在切分时取（保存与恢复用同一快照，不一致即 TD-I-104）。
  std::vector<FuncState::StateMachine::FrameSlot> snapshot =
      snapshot_frame_entries(st);
  store_frame_field(st, frame, task_field, task, stmt.range);
  save_frame_entries(st, snapshot, stmt.range);
  store_frame_field(st, frame, "__state",
                    const_int(static_cast<int64_t>(k) + 1, i32_type(),
                              stmt.range),
                    stmt.range);
  // 3. 登记依赖 + 取值。
  IrValue v = emit_task_call(st, await_register_symbol(await_type),
                             await_type, {task, self}, stmt.range);
  // 4. 本任务已取消 / 已失败（登记时运行时快速传播）-> 直接返回。
  emit_return_if_frame_cancelled(st, stmt.range);
  emit_return_if_frame_failed(st, stmt.range);
  // 5. 快速路径：被等任务已完成 -> 同一段内取值继续，不挂起。
  IrValue done = emit_task_call(st, "td_task_is_done", bool_type(), {task},
                                stmt.range);
  uint32_t fast_bb = new_block(st, stmt.range);
  uint32_t slow_bb = new_block(st, stmt.range);
  uint32_t resume_bb = new_block(st, stmt.range);
  uint32_t cont_bb = new_block(st, stmt.range);
  sm.resume_blocks.push_back(resume_bb);
  sm.segment_entry_blocks.push_back(cont_bb);  // 第 4 阶段 C14：段 k+1 入口块
  emit_branch_to(st, done, fast_bb, slow_bb, stmt.range);
  // 快速路径：存值 -> 续行。
  st.current_block = fast_bb;
  if (!await_is_void) store_local(st, await_slot, v, stmt.range);
  jump_to(st, cont_bb, stmt.range);
  // 慢速路径：只挂起（保存与置段号已在登记前完成，见第 2 步）。
  st.current_block = slow_bb;
  IrInstruction susp;
  susp.op = IrOp::Suspend;
  susp.operands.push_back(task);
  susp.operands.push_back(
      const_int(static_cast<int64_t>(k) + 1, i32_type(), stmt.range));
  susp.range = stmt.range;
  emit(st, susp);
  // 恢复块：先查取消、再查失败 -> 还原已提升局部 -> 重登记取被等
  // 任务值 -> 再查取消/失败 -> 续行。
  // 重登记后的再查是 C7 的关键：慢速路径下，被等任务在等待者挂起后
  // 才失败/取消，恢复入口进恢复块时帧标志尚未写（写标志的是重登记
  // 本身——td_await_register_impl 把同一错误/取消写进等待者帧并转
  // 其为同一终态）；只查登记前，等待者会在已失败/已取消态下继续跑
  // `等待` 后的代码（违设计稿 §5.2“`等待` 后代码不执行”）。登记前
  // 的两查保留：恢复块执行中并发取消的等待者亦由此退出（段内不查，
  // 恢复点唯一，S4-C1 (a1)）。
  st.current_block = resume_bb;
  emit_return_if_frame_cancelled(st, stmt.range);
  emit_return_if_frame_failed(st, stmt.range);
  restore_frame_entries(st, snapshot, stmt.range);
  IrValue frame3 = load_frame(st, stmt.range);
  IrValue task2 =
      load_frame_field(st, frame3, task_field, task.type, stmt.range);
  IrValue self2 =
      load_frame_field(st, frame3, "__task", ptr_type(), stmt.range);
  IrValue v2 = emit_task_call(st, await_register_symbol(await_type),
                              await_type, {task2, self2}, stmt.range);
  emit_return_if_frame_cancelled(st, stmt.range);
  emit_return_if_frame_failed(st, stmt.range);
  if (!await_is_void) store_local(st, await_slot, v2, stmt.range);
  jump_to(st, cont_bb, stmt.range);
  // 续行块：段 k+1 的体从这里继续。
  st.current_block = cont_bb;
}

// 异步方法调用点 = 热启动（设计稿 §6.6）：创建任务对象 + 帧
// （td_task_new）、参数进帧、同步执行第 0 段直到第一个挂起点或
// 完成、返回任务对象。第 0 段失败 -> 任务直接为失败态（S4-C8 (a1)，
// 入口函数内 td_task_fail 已置终态）；第 0 段不限步（S4-C8 (b1)，
// 同步调用即跑完第 0 段全程）。
// 注意：虚调用也按静态目标热启动（帧/入口函数由静态目标决定）；
// 覆写异步方法的虚分发是 C4 的已知局限（见 DEVIATIONS.md D-51）。
IrValue IrBuilder::lower_async_call(const HirExpr& e, FuncState& st) {
  // 入口函数名：被调方法的 HIR 函数限定名（lower_method /
  // lower_property_read / lower_property_write 所定）。注意 callee->
  // qualified_name 已是方法全名（含方法名），不可再拼 e.name；同步
  // 静态调用路径曾在此把方法名拼两遍（`示例.主窗口.取数.取数`），
  // D-55 已修为与此处同款（owner_class + "." + e.name）；
  // 属性存取器（取<属性>/置<属性>）的 HIR 函数名是类名 + "." +
  // e.name（e.name 已是取/置形态），故用 owner_class 拼。
  std::string entry_name;
  if (e.callee->owner_class != nullptr) {
    entry_name = e.callee->owner_class->qualified_name + "." + e.name;
  } else {
    entry_name = e.callee->qualified_name;
  }
  std::string frame_class_name = entry_name + "$Frame";
  IrType frame_type;
  frame_type.kind = IrTypeKind::Class;
  frame_type.qualified_name = frame_class_name;
  // B2-3: same as above — a $Frame class has no DEX class_def.
  frame_type.has_dex_form = false;
  IrType task_type = ir_type_from(e.type);
  bool task_is_void = is_void(task_type);

  // 1. 帧 = Alloc(帧类)；任务 = td_task_new(帧, 入口函数)。
  //    第 4 阶段 C6（D-59）：@异步方法(独立线程=真) 的调用点改发
  //    td_task_new_dedicated（任务归属一条独立线程，每任务一线程；
  //    标志在 sema 符号 is_async_dedicated_thread 上，见 sema.cpp C1）。
  IrInstruction alloc;
  alloc.op = IrOp::Alloc;
  alloc.class_name = frame_class_name;
  alloc.result = new_temp(st, frame_type, e.range);
  alloc.range = e.range;
  IrValue frame = alloc.result;
  emit(st, alloc);
  IrValue entry_ref;
  entry_ref.kind = IrValue::Kind::GlobalRef;
  entry_ref.type = ptr_type();
  entry_ref.name = entry_name;
  const std::string task_new_symbol =
      (e.callee != nullptr && e.callee->is_async_dedicated_thread)
          ? "td_task_new_dedicated"
          : "td_task_new";
  IrValue task = emit_task_call(st, task_new_symbol,
                                task_is_void ? void_type() : task_type,
                                {frame, entry_ref}, e.range);
  // 2. 参数进帧（接收者 + 实参，按签名顺序；HIR 调用实参已带转换，
  //    类型与形参一致）。
  if (e.object != nullptr && e.signature.has_this) {
    IrValue receiver = lower_expr(*e.object, st);
    if (failed_) return IrValue{};
    check_null(st, receiver, e.range);
    // 被调方法的帧：字段的 class_name 须是被调方法的帧类（调用方
    // 帧类的布局不同，错写即后端按错偏移读写——见 store_frame_field_as）。
    store_frame_field_as(st, frame, frame_class_name, "__live_本对象",
                         receiver, e.range);
  }
  for (size_t i = 0; i < e.args.size(); ++i) {
    if (e.args[i] == nullptr) continue;
    IrValue arg = lower_expr(*e.args[i], st);
    if (failed_) return IrValue{};
    std::string field = "__live_" +
                        (i < e.signature.params.size()
                             ? e.signature.params[i].name
                             : std::to_string(i));
    store_frame_field_as(st, frame, frame_class_name, field, arg, e.range);
  }
  // 3. 同步执行第 0 段：Call(入口函数, 帧)。
  IrInstruction call;
  call.op = IrOp::Call;
  call.symbol = entry_name;
  call.has_signature = true;
  call.signature.return_type = void_type();
  call.signature.params.push_back(frame_type);
  call.signature.name = e.name;
  call.signature.qualified_name = entry_name;
  call.operands.push_back(frame);
  call.range = e.range;
  emit(st, call);
  // 第 4 阶段 C6（D-61）：第 0 段同步执行完后调 td_task_finish——任务
  // 若已终态（无等待、或首个等待即快速传播终态）则释放其帧；挂起时
  // 无操作（帧留待恢复/终态）。恢复路径的帧释放在 td_task_resume 的
  // 跑后清理；热启动路径无恢复包装，须由此补，否则首个等待即传播
  // 终态的任务会在此漏一帧。语句位（e.type 为空、任务值已丢弃）时
  // 从帧 __task 取任务指针。
  IrValue finish_arg = task;
  if (task_is_void)
    finish_arg = load_frame_field_as(st, frame, frame_class_name, "__task",
                                     ptr_type(), e.range);
  emit_task_call(st, "td_task_finish", void_type(), {finish_arg}, e.range);
  // 4. 返回任务对象（语句位丢弃时 e.type 为空，任务即丢弃——
  //    fire-and-forget，td_task_new 仍以空返回发出）。
  if (task_is_void) return IrValue{};
  return task;
}

void IrBuilder::lower_stmt_list(
    const std::vector<std::unique_ptr<HirStmt>>& stmts, FuncState& st) {
  for (const auto& s : stmts) {
    if (current_closed(st)) break;  // dead code after a terminator
    lower_stmt(*s, st);
    if (failed_) return;
  }
}

void IrBuilder::lower_block(const HirStmt& block, FuncState& st) {
  st.scopes.push_back({});
  lower_stmt_list(block.stmts, st);
  st.scopes.pop_back();
}

// ---------------------------------------------------------------------------
// Statement lowering
// ---------------------------------------------------------------------------

void IrBuilder::lower_stmt(const HirStmt& stmt, FuncState& st) {
  switch (stmt.kind) {
    case HirStmt::Kind::Block:
      lower_block(stmt, st);
      return;
    case HirStmt::Kind::VarDecl: {
      if (stmt.declared_type == nullptr) {
        error(stmt.range, "内部错误：变量声明无类型（HIR 不一致）");
        return;
      }
      IrType type = ir_type_from(stmt.declared_type);
      // Fresh slot per declaration (shadowing gets a new slot).
      std::string slot_name = stmt.name + "#" +
                              std::to_string(st.ir->locals.size());
      uint32_t slot = alloc_slot(st, slot_name, type);
      st.scopes.back()[stmt.name] = slot;
      // 第 4 阶段 C4：登记声明 -> 槽位（挂起保存/恢复按节点查槽位，
      // 不受同名遮挡影响；见 snapshot_frame_entries）。
      if (st.sm != nullptr) st.sm->decl_slots[&stmt] = slot;
      if (stmt.init != nullptr &&
          stmt.init->kind == HirExpr::Kind::Await) {
        // 语句级等待点（HIR 提升已归一）：状态机切分（见
        // lower_await_stmt）；非状态机上下文遇 Await 即 TD-I-104
        //（同步函数内不应有 Await——sema TD-F-304 已拦截，此处
        // fail-closed）。
        if (st.sm == nullptr || !st.sm->active) {
          error_coro(stmt.range,
                     "等待 只许在异步方法内（HIR 不一致）");
          return;
        }
        lower_await_stmt(stmt, st);
        return;
      }
      if (stmt.init != nullptr) {
        IrValue value = lower_expr(*stmt.init, st);
        if (failed_) return;
        store_local(st, slot, value, stmt.range);
      } else {
        store_local(st, slot, zero_value(type, stmt.range), stmt.range);
      }
      return;
    }
    case HirStmt::Kind::Assign: {
      IrValue value = lower_expr(*stmt.expr, st);
      if (failed_) return;
      if (stmt.target == nullptr) {
        error(stmt.range, "内部错误：赋值无目标（HIR 不一致）");
        return;
      }
      if (stmt.target->kind == HirExpr::Kind::Local) {
        uint32_t slot = lookup_slot(st, stmt.target->name, stmt.range);
        if (failed_) return;
        store_local(st, slot, value, stmt.range);
        return;
      }
      if (stmt.target->kind == HirExpr::Kind::FieldRead) {
        // D-INT-66: an Activity `this` field write in a native
        // function goes to the carrier, not the native object's
        // stale copy (V15/V17). The carrier helper needs no object
        // value, so skip the object lowering + null check here.
        // The field's type comes from the assigned value: the
        // target's own type is Void (an assignment has no value),
        // so ir_type_from(stmt.target->type) would give "V".
        if (stmt.target->object != nullptr &&
            stmt.target->object->kind == HirExpr::Kind::Local &&
            stmt.target->object->name == "本对象" &&
            activity_field_redirectable(st, value.type)) {
          emit_carrier_field_set(st, stmt.target->name, value.type, value,
                                 stmt.range);
          return;
        }
        // 联合字段写（第 4 阶段 Q_rsqrt）：值 Bitcast 到槽位类型后
        // 写回整个槽位——局部变量写槽位，类字段写包含对象上的 union
        // 字段（其 IR 类型即槽位类型，故 StoreField 值类型一致）。
        if (stmt.target->object != nullptr &&
            stmt.target->object->type != nullptr &&
            stmt.target->object->type->kind == TypeKind::Union) {
          IrType slot_ty = ir_type_from(stmt.target->object->type);
          IrValue slot_val =
              bitcast_if_needed(st, value, slot_ty, stmt.range);
          if (failed_) return;
          if (stmt.target->object->kind == HirExpr::Kind::Local) {
            uint32_t slot =
                lookup_slot(st, stmt.target->object->name, stmt.range);
            if (failed_) return;
            store_local(st, slot, slot_val, stmt.range);
            return;
          }
          if (stmt.target->object->kind == HirExpr::Kind::FieldRead &&
              stmt.target->object->object != nullptr) {
            IrValue container =
                lower_expr(*stmt.target->object->object, st);
            if (failed_) return;
            check_null(st, container, stmt.range);
            IrInstruction instr;
            instr.op = IrOp::StoreField;
            instr.operands.push_back(container);
            instr.operands.push_back(slot_val);
            instr.field_name = stmt.target->object->name;
            instr.class_name =
                stmt.target->object->object->type->qualified_name;
            instr.range = stmt.range;
            emit(st, instr);
            return;
          }
          error(stmt.range,
                "内部错误：联合字段写目标不是局部变量或字段（HIR 不一致）");
          return;
        }
        IrValue object = lower_expr(*stmt.target->object, st);
        if (failed_) return;
        check_null(st, object, stmt.range);
        IrInstruction instr;
        instr.op = IrOp::StoreField;
        instr.operands.push_back(object);
        instr.operands.push_back(value);
        instr.field_name = stmt.target->name;
        instr.class_name = stmt.target->object->type->qualified_name;
        instr.range = stmt.range;
        emit(st, instr);
        return;
      }
      error(stmt.range, "内部错误：不支持的赋值目标（HIR 不一致）");
      return;
    }
    case HirStmt::Kind::ExprStmt:
    case HirStmt::Kind::CallStmt: {
      if (stmt.expr != nullptr) lower_expr(*stmt.expr, st);
      return;
    }
    case HirStmt::Kind::Return: {
      // Evaluate the return value first, then run the finally blocks
      // of enclosing try entries (innermost first) before returning
      // (Java semantics). The value is parked in the innermost try's
      // pending-return slot so the finally code cannot clobber it; a
      // return inside a finally overwrites the same slot (finally's
      // return wins) and closes the block, so the outer return below
      // is skipped via current_closed.
      IrValue ret_value;
      bool has_value = false;
      if (stmt.expr != nullptr) {
        IrValue value = lower_expr(*stmt.expr, st);
        if (failed_) return;
        if (!st.tries.empty()) {
          uint32_t slot = return_slot_for(st, stmt.range);
          if (failed_) return;
          if (slot != 0) {
            store_local(st, slot, value, stmt.range);
            run_finallys_for_exit(st, stmt.range, -1);
            if (current_closed(st)) return;
            ret_value = load_local(st, slot, value.type, stmt.range);
            has_value = true;
          }
        }
        if (!has_value) {
          ret_value = value;
          has_value = true;
        }
      } else if (!st.tries.empty()) {
        run_finallys_for_exit(st, stmt.range, -1);
        if (current_closed(st)) return;
      }
      if (st.sm != nullptr && st.sm->active) {
        // 第 4 阶段 C4：异步方法内 `返回 值` 使任务以值完成（设计稿
        // §4.4）：值进帧 __result，再调 td_task_complete，最后空返回
        // （入口函数签名为 (帧) -> 空）。
        IrValue frame = load_frame(st, stmt.range);
        if (has_value && !st.sm->result_is_void)
          store_frame_field(st, frame, "__result", ret_value, stmt.range);
        IrValue self =
            load_frame_field(st, frame, "__task", ptr_type(), stmt.range);
        if (failed_) return;
        emit_task_call(st, "td_task_complete", void_type(), {self},
                       stmt.range);
        emit_void_return(st, stmt.range);
        return;
      }
      IrInstruction ret;
      ret.op = IrOp::Return;
      ret.range = stmt.range;
      if (has_value) ret.operands.push_back(ret_value);
      emit(st, ret);
      return;
    }
    case HirStmt::Kind::FailTask: {
      // 第 4 阶段 C4：`失败(错误码, 信息)` 使当前任务以失败完成
      // （设计稿 §4.5）；只许在异步方法内（sema TD-F-520 已核对，
      // 此处遇非状态机上下文即 TD-I-104）。
      if (st.sm == nullptr || !st.sm->active) {
        error_coro(stmt.range, "失败 只许在异步方法内（HIR 不一致）");
        return;
      }
      if (stmt.expr == nullptr || stmt.fail_message == nullptr) {
        error_coro(stmt.range,
                   "内部错误：失败 缺错误码或信息（HIR 不一致）");
        return;
      }
      IrValue code = lower_expr(*stmt.expr, st);
      if (failed_) return;
      IrValue msg = lower_expr(*stmt.fail_message, st);
      if (failed_) return;
      IrValue frame = load_frame(st, stmt.range);
      IrValue self =
          load_frame_field(st, frame, "__task", ptr_type(), stmt.range);
      if (failed_) return;
      emit_task_call(st, "td_task_fail", void_type(), {self, code, msg},
                     stmt.range);
      emit_void_return(st, stmt.range);
      return;
    }
    case HirStmt::Kind::If: {
      IrValue cond = lower_expr(*stmt.cond, st);
      if (failed_) return;
      uint32_t then_bb = new_block(st, stmt.range);
      uint32_t else_bb = new_block(st, stmt.range);
      uint32_t join_bb = new_block(st, stmt.range);
      IrInstruction br;
      br.op = IrOp::Branch;
      br.operands.push_back(cond);
      IrValue then_v;
      then_v.kind = IrValue::Kind::ConstInt;
      then_v.type = i32_type();
      then_v.int_value = static_cast<int64_t>(then_bb);
      IrValue else_v = then_v;
      else_v.int_value = static_cast<int64_t>(else_bb);
      br.operands.push_back(then_v);
      br.operands.push_back(else_v);
      br.range = stmt.range;
      emit(st, br);
      // Then branch.
      st.current_block = then_bb;
      if (stmt.then_block != nullptr) lower_block(*stmt.then_block, st);
      fallthrough_to(st, join_bb, stmt.range);
      // Else-ifs / else chain.
      st.current_block = else_bb;
      bool has_else = false;
      for (const auto& ei : stmt.else_ifs) {
        IrValue econd = lower_expr(*ei.cond, st);
        if (failed_) return;
        uint32_t e_then = new_block(st, stmt.range);
        uint32_t e_next = new_block(st, stmt.range);
        IrInstruction ebr;
        ebr.op = IrOp::Branch;
        ebr.operands.push_back(econd);
        IrValue t = then_v;
        t.int_value = static_cast<int64_t>(e_then);
        IrValue n = then_v;
        n.int_value = static_cast<int64_t>(e_next);
        ebr.operands.push_back(t);
        ebr.operands.push_back(n);
        ebr.range = stmt.range;
        emit(st, ebr);
        st.current_block = e_then;
        if (ei.block != nullptr) lower_block(*ei.block, st);
        fallthrough_to(st, join_bb, stmt.range);
        st.current_block = e_next;
      }
      if (stmt.else_block != nullptr) {
        has_else = true;
        lower_block(*stmt.else_block, st);
      }
      (void)has_else;
      fallthrough_to(st, join_bb, stmt.range);
      st.current_block = join_bb;
      return;
    }
    case HirStmt::Kind::Match: {
      IrValue scrut = lower_expr(*stmt.scrutinee, st);
      if (failed_) return;
      // The scrutinee is evaluated once and kept in a slot: temporaries
      // may not cross blocks.
      IrType scrut_type = scrut.type;
      std::string scrut_name =
          "__match#" + std::to_string(st.ir->locals.size());
      uint32_t scrut_slot = alloc_slot(st, scrut_name, scrut_type);
      store_local(st, scrut_slot, scrut, stmt.range);
      // 第 4 阶段 C4：臂体内含 await 时 scrutinee 槽位进帧（臂体挂起
      // 后恢复须重读同一 scrutinee 值）。
      if (st.sm != nullptr && st.sm->active &&
          st.sm->stmts_with_await.count(&stmt) != 0) {
        register_frame_slot(st, scrut_slot, "__live_" + scrut_name,
                            scrut_type, stmt.range);
        if (failed_) return;
      }
      uint32_t join_bb = new_block(st, stmt.range);
      for (const auto& arm : stmt.arms) {
        if (arm.patterns.empty()) {
          // Else arm: the current (chain) block is its body.
          if (arm.block != nullptr) lower_block(*arm.block, st);
          fallthrough_to(st, join_bb, stmt.range);
          st.current_block = join_bb;
          return;  // an else arm is always last
        }
        uint32_t body_bb = new_block(st, stmt.range);
        uint32_t chain_bb = st.current_block;
        for (size_t i = 0; i < arm.patterns.size(); ++i) {
          uint32_t next_bb = new_block(st, stmt.range);
          st.current_block = chain_bb;
          IrValue scrut_v = load_local(st, scrut_slot, scrut_type,
                                       stmt.range);
          IrValue pat = lower_expr(*arm.patterns[i], st);
          if (failed_) return;
          IrInstruction cmp;
          cmp.op = IrOp::Eq;
          cmp.result = new_temp(st, bool_type(), stmt.range);
          cmp.operands.push_back(scrut_v);
          cmp.operands.push_back(pat);
          cmp.range = stmt.range;
          IrValue cond = cmp.result;
          emit(st, cmp);
          IrInstruction br;
          br.op = IrOp::Branch;
          br.operands.push_back(cond);
          IrValue t;
          t.kind = IrValue::Kind::ConstInt;
          t.type = i32_type();
          t.int_value = static_cast<int64_t>(body_bb);
          IrValue n = t;
          n.int_value = static_cast<int64_t>(next_bb);
          br.operands.push_back(t);
          br.operands.push_back(n);
          br.range = stmt.range;
          emit(st, br);
          chain_bb = next_bb;
        }
        st.current_block = body_bb;
        if (arm.block != nullptr) lower_block(*arm.block, st);
        fallthrough_to(st, join_bb, stmt.range);
        st.current_block = chain_bb;
      }
      // No else arm: fall through from the last chain block.
      fallthrough_to(st, join_bb, stmt.range);
      st.current_block = join_bb;
      return;
    }
    case HirStmt::Kind::Loop: {
      // 第 4 阶段 C4：子树含 await 时，循环内部槽位（循环变量/终值/
      // 步长、被遍历源/下标/长度/迭代器、每轮条目）进帧——挂起后恢
      // 复须回到同一轮次（见 register_frame_slot）。
      bool loop_has_await =
          st.sm != nullptr && st.sm->active &&
          st.sm->stmts_with_await.count(&stmt) != 0;
      uint32_t exit_bb = new_block(st, stmt.range);
      uint32_t step_bb = 0;
      uint32_t cond_bb = 0;
      switch (stmt.loop_kind) {
        case HirStmt::LoopKind::Count: {
          IrValue start_v = lower_expr(*stmt.loop_start, st);
          IrValue end_v = lower_expr(*stmt.loop_end, st);
          IrValue step_v = lower_expr(*stmt.loop_step, st);
          if (failed_) return;
          IrType elem_type = ir_type_from(stmt.loop_start->type);
          std::string base = "__loop#" + std::to_string(st.ir->locals.size());
          uint32_t var_slot = alloc_slot(st, base + "_var", elem_type);
          uint32_t end_slot = alloc_slot(st, base + "_end", elem_type);
          uint32_t step_slot = alloc_slot(st, base + "_step", elem_type);
          store_local(st, var_slot, start_v, stmt.range);
          store_local(st, end_slot, end_v, stmt.range);
          store_local(st, step_slot, step_v, stmt.range);
          if (loop_has_await) {
            register_frame_slot(st, var_slot, "__live_" + base + "_var",
                                elem_type, stmt.range);
            register_frame_slot(st, end_slot, "__live_" + base + "_end",
                                elem_type, stmt.range);
            register_frame_slot(st, step_slot, "__live_" + base + "_step",
                                elem_type, stmt.range);
            if (failed_) return;
          }
          cond_bb = new_block(st, stmt.range);
          uint32_t body_bb = new_block(st, stmt.range);
          step_bb = new_block(st, stmt.range);
          jump_to(st, cond_bb, stmt.range);
          st.current_block = cond_bb;
          IrValue var_v = load_local(st, var_slot, elem_type, stmt.range);
          IrValue end_loaded = load_local(st, end_slot, elem_type,
                                          stmt.range);
          IrInstruction cmp;
          // Negative literal step counts down (exclusive end).
          bool down = stmt.loop_step->kind == HirExpr::Kind::IntLit &&
                      stmt.loop_step->int_value < 0;
          cmp.op = down ? IrOp::Gt : IrOp::Lt;
          cmp.result = new_temp(st, bool_type(), stmt.range);
          cmp.operands.push_back(var_v);
          cmp.operands.push_back(end_loaded);
          cmp.range = stmt.range;
          IrValue cond = cmp.result;
          emit(st, cmp);
          IrInstruction br;
          br.op = IrOp::Branch;
          br.operands.push_back(cond);
          IrValue t;
          t.kind = IrValue::Kind::ConstInt;
          t.type = i32_type();
          t.int_value = static_cast<int64_t>(body_bb);
          IrValue n = t;
          n.int_value = static_cast<int64_t>(exit_bb);
          br.operands.push_back(t);
          br.operands.push_back(n);
          br.range = stmt.range;
          emit(st, br);
          st.current_block = body_bb;
          st.scopes.push_back({});
          st.scopes.back()[stmt.loop_var] = var_slot;
          st.loops.push_back({exit_bb, step_bb});
          if (stmt.loop_body != nullptr) lower_block(*stmt.loop_body, st);
          st.loops.pop_back();
          st.scopes.pop_back();
          fallthrough_to(st, step_bb, stmt.range);
          st.current_block = step_bb;
          IrValue cur = load_local(st, var_slot, elem_type, stmt.range);
          IrValue step_loaded = load_local(st, step_slot, elem_type,
                                           stmt.range);
          IrInstruction add;
          add.op = IrOp::Add;
          add.result = new_temp(st, elem_type, stmt.range);
          add.operands.push_back(cur);
          add.operands.push_back(step_loaded);
          add.range = stmt.range;
          IrValue next = add.result;
          emit(st, add);
          store_local(st, var_slot, next, stmt.range);
          jump_to(st, cond_bb, stmt.range);
          break;
        }
        case HirStmt::LoopKind::Iter: {
          IrValue src = lower_expr(*stmt.loop_source, st);
          if (failed_) return;
          IrType src_type = src.type;
          std::string base = "__loop#" + std::to_string(st.ir->locals.size());
          uint32_t src_slot = alloc_slot(st, base + "_src", src_type);
          store_local(st, src_slot, src, stmt.range);
          if (loop_has_await) {
            register_frame_slot(st, src_slot, "__live_" + base + "_src",
                                src_type, stmt.range);
            if (failed_) return;
          }
          cond_bb = new_block(st, stmt.range);
          uint32_t body_bb = new_block(st, stmt.range);
          step_bb = new_block(st, stmt.range);
          bool is_kv = stmt.loop_is_key_value;
          uint32_t it_slot = 0;
          uint32_t idx_slot = 0;
          uint32_t len_slot = 0;
          if (!is_kv) {
            idx_slot = alloc_slot(st, base + "_idx", i32_type());
            store_local(st, idx_slot, const_int(0, i32_type(), stmt.range),
                        stmt.range);
            if (loop_has_await) {
              register_frame_slot(st, idx_slot, "__live_" + base + "_idx",
                                  i32_type(), stmt.range);
              if (failed_) return;
            }
            if (src_type.kind == IrTypeKind::Array) {
              IrValue src_v = load_local(st, src_slot, src_type, stmt.range);
              IrInstruction alen;
              alen.op = IrOp::ArrayLen;
              alen.result = new_temp(st, i32_type(), stmt.range);
              alen.operands.push_back(src_v);
              alen.range = stmt.range;
              IrValue len = alen.result;
              emit(st, alen);
              len_slot = alloc_slot(st, base + "_len", i32_type());
              store_local(st, len_slot, len, stmt.range);
              if (loop_has_await) {
                register_frame_slot(st, len_slot, "__live_" + base + "_len",
                                    i32_type(), stmt.range);
                if (failed_) return;
              }
            }
          } else {
            // Iterator protocol: 迭代器() / 有下一个() / 下一个().
            IrValue src_v = load_local(st, src_slot, src_type, stmt.range);
            check_null(st, src_v, stmt.range);
            IrType it_type;
            it_type.kind = IrTypeKind::Class;
            it_type.qualified_name = src_type.qualified_name;
            // B2-3: the iterator is the collection's class — same flag.
            it_type.has_dex_form = src_type.has_dex_form;
            IrInstruction call;
            call.op = IrOp::CallVirtual;
            call.result = new_temp(st, it_type, stmt.range);
            call.symbol = "迭代器";
            int iter_slot = vtable_slot_for(
                src_type.qualified_name, "迭代器", FunctionSignature{});
            if (iter_slot < 0) {
              error(stmt.range, "迭代协议方法 '迭代器' 不在类 '" +
                                    src_type.qualified_name + "' 的虚表中");
              return;
            }
            call.slot = static_cast<uint32_t>(iter_slot);
            call.operands.push_back(src_v);
            call.range = stmt.range;
            IrValue it = call.result;
            emit(st, call);
            it_slot = alloc_slot(st, base + "_it", it_type);
            store_local(st, it_slot, it, stmt.range);
            if (loop_has_await) {
              register_frame_slot(st, it_slot, "__live_" + base + "_it",
                                  it_type, stmt.range);
              if (failed_) return;
            }
          }
          jump_to(st, cond_bb, stmt.range);
          st.current_block = cond_bb;
          if (!is_kv) {
            IrValue idx = load_local(st, idx_slot, i32_type(), stmt.range);
            IrValue len;
            if (src_type.kind == IrTypeKind::Array) {
              len = load_local(st, len_slot, i32_type(), stmt.range);
            } else {
              // Class with 长度() method.
              IrValue src_v = load_local(st, src_slot, src_type, stmt.range);
              check_null(st, src_v, stmt.range);
              IrInstruction call;
              call.op = IrOp::CallVirtual;
              call.result = new_temp(st, i32_type(), stmt.range);
              call.symbol = "长度";
              int len_slot2 = vtable_slot_for(
                  src_type.qualified_name, "长度", FunctionSignature{});
              if (len_slot2 < 0) {
                error(stmt.range, "迭代协议方法 '长度' 不在类 '" +
                                      src_type.qualified_name + "' 的虚表中");
                return;
              }
              call.slot = static_cast<uint32_t>(len_slot2);
              call.operands.push_back(src_v);
              call.range = stmt.range;
              len = call.result;
              emit(st, call);
            }
            IrInstruction cmp;
            cmp.op = IrOp::Lt;
            cmp.result = new_temp(st, bool_type(), stmt.range);
            cmp.operands.push_back(idx);
            cmp.operands.push_back(len);
            cmp.range = stmt.range;
            IrValue cond = cmp.result;
            emit(st, cmp);
            IrInstruction br;
            br.op = IrOp::Branch;
            br.operands.push_back(cond);
            IrValue t;
            t.kind = IrValue::Kind::ConstInt;
            t.type = i32_type();
            t.int_value = static_cast<int64_t>(body_bb);
            IrValue n = t;
            n.int_value = static_cast<int64_t>(exit_bb);
            br.operands.push_back(t);
            br.operands.push_back(n);
            br.range = stmt.range;
            emit(st, br);
          } else {
            IrValue it_v = load_local(st, it_slot,
                                      IrType{IrTypeKind::Class, false,
                                             src_type.qualified_name, nullptr,
                                             // B2-3: same class as src_type.
                                             src_type.has_dex_form},
                                      stmt.range);
            check_null(st, it_v, stmt.range);
            IrInstruction call;
            call.op = IrOp::CallVirtual;
            call.result = new_temp(st, bool_type(), stmt.range);
            call.symbol = "有下一个";
            int has_next_slot = vtable_slot_for(
                src_type.qualified_name, "有下一个", FunctionSignature{});
            if (has_next_slot < 0) {
              error(stmt.range, "迭代协议方法 '有下一个' 不在类 '" +
                                    src_type.qualified_name + "' 的虚表中");
              return;
            }
            call.slot = static_cast<uint32_t>(has_next_slot);
            call.operands.push_back(it_v);
            call.range = stmt.range;
            IrValue cond = call.result;
            emit(st, call);
            IrInstruction br;
            br.op = IrOp::Branch;
            br.operands.push_back(cond);
            IrValue t;
            t.kind = IrValue::Kind::ConstInt;
            t.type = i32_type();
            t.int_value = static_cast<int64_t>(body_bb);
            IrValue n = t;
            n.int_value = static_cast<int64_t>(exit_bb);
            br.operands.push_back(t);
            br.operands.push_back(n);
            br.range = stmt.range;
            emit(st, br);
          }
          st.current_block = body_bb;
          st.scopes.push_back({});
          st.loops.push_back({exit_bb, is_kv ? cond_bb : step_bb});
          if (!is_kv) {
            IrValue src_v = load_local(st, src_slot, src_type, stmt.range);
            IrValue idx = load_local(st, idx_slot, i32_type(), stmt.range);
            check_null(st, src_v, stmt.range);
            IrInstruction chk;
            chk.op = IrOp::CheckBounds;
            chk.operands.push_back(idx);
            chk.operands.push_back(src_v);
            chk.range = stmt.range;
            emit(st, chk);
            IrInstruction ld;
            ld.op = IrOp::LoadElem;
            IrType elem = src_type.element != nullptr
                              ? *src_type.element
                              : IrType{};
            ld.result = new_temp(st, elem, stmt.range);
            ld.operands.push_back(src_v);
            ld.operands.push_back(idx);
            ld.range = stmt.range;
            IrValue item = ld.result;
            emit(st, ld);
            std::string item_name =
                "__item#" + std::to_string(st.ir->locals.size());
            uint32_t item_slot = alloc_slot(st, item_name, elem);
            store_local(st, item_slot, item, stmt.range);
            if (loop_has_await) {
              register_frame_slot(st, item_slot, "__live_" + item_name, elem,
                                  stmt.range);
              if (failed_) return;
            }
            st.scopes.back()[stmt.loop_item] = item_slot;
          } else {
            IrValue it_v = load_local(st, it_slot,
                                      IrType{IrTypeKind::Class, false,
                                             src_type.qualified_name, nullptr,
                                             // B2-3: same class as src_type.
                                             src_type.has_dex_form},
                                      stmt.range);
            check_null(st, it_v, stmt.range);
            IrType pair_type;
            pair_type.kind = IrTypeKind::Class;
            pair_type.qualified_name = src_type.qualified_name;
            // B2-3: the pair is the iterator's class — same flag.
            pair_type.has_dex_form = src_type.has_dex_form;
            IrInstruction call;
            call.op = IrOp::CallVirtual;
            call.result = new_temp(st, pair_type, stmt.range);
            call.symbol = "下一个";
            int next_it_slot = vtable_slot_for(
                src_type.qualified_name, "下一个", FunctionSignature{});
            if (next_it_slot < 0) {
              error(stmt.range, "迭代协议方法 '下一个' 不在类 '" +
                                    src_type.qualified_name + "' 的虚表中");
              return;
            }
            call.slot = static_cast<uint32_t>(next_it_slot);
            call.operands.push_back(it_v);
            call.range = stmt.range;
            IrValue pair = call.result;
            emit(st, call);
            check_null(st, pair, stmt.range);
            IrType key_type = stmt.loop_key_type != nullptr
                                ? ir_type_from(stmt.loop_key_type)
                                : IrType{IrTypeKind::Object, false, "", nullptr};
            IrType val_type = stmt.loop_value_type != nullptr
                                  ? ir_type_from(stmt.loop_value_type)
                                  : IrType{IrTypeKind::Object, false, "", nullptr};
            IrInstruction lk;
            lk.op = IrOp::LoadField;
            lk.result = new_temp(st, key_type, stmt.range);
            lk.operands.push_back(pair);
            lk.field_name = "键";
            lk.class_name = pair_type.qualified_name;
            lk.range = stmt.range;
            IrValue key = lk.result;
            emit(st, lk);
            IrInstruction lv;
            lv.op = IrOp::LoadField;
            lv.result = new_temp(st, val_type, stmt.range);
            lv.operands.push_back(pair);
            lv.field_name = "值";
            lv.class_name = pair_type.qualified_name;
            lv.range = stmt.range;
            IrValue val = lv.result;
            emit(st, lv);
            std::string base2 = "__kv#" + std::to_string(st.ir->locals.size());
            uint32_t key_slot = alloc_slot(st, base2 + "_k", key_type);
            uint32_t val_slot = alloc_slot(st, base2 + "_v", val_type);
            store_local(st, key_slot, key, stmt.range);
            store_local(st, val_slot, val, stmt.range);
            if (loop_has_await) {
              register_frame_slot(st, key_slot, "__live_" + base2 + "_k",
                                  key_type, stmt.range);
              register_frame_slot(st, val_slot, "__live_" + base2 + "_v",
                                  val_type, stmt.range);
              if (failed_) return;
            }
            st.scopes.back()[stmt.loop_key] = key_slot;
            st.scopes.back()[stmt.loop_value] = val_slot;
          }
          if (stmt.loop_body != nullptr) lower_block(*stmt.loop_body, st);
          st.loops.pop_back();
          st.scopes.pop_back();
          if (!is_kv) {
            fallthrough_to(st, step_bb, stmt.range);
            st.current_block = step_bb;
            IrType elem_type = i32_type();
            IrValue cur = load_local(st, idx_slot, elem_type, stmt.range);
            IrInstruction add;
            add.op = IrOp::Add;
            add.result = new_temp(st, elem_type, stmt.range);
            add.operands.push_back(cur);
            add.operands.push_back(const_int(1, elem_type, stmt.range));
            add.range = stmt.range;
            IrValue next = add.result;
            emit(st, add);
            store_local(st, idx_slot, next, stmt.range);
            jump_to(st, cond_bb, stmt.range);
          } else {
            fallthrough_to(st, cond_bb, stmt.range);
          }
          break;
        }
        case HirStmt::LoopKind::Cond: {
          cond_bb = new_block(st, stmt.range);
          uint32_t body_bb = new_block(st, stmt.range);
          // Classic-for updates (stage-3 W4): a real step block;
          // Continue jumps there (finallys run inline first, then
          // updates, then the condition -- Java order). No step
          // statement: the step block is the condition block, as before.
          bool has_step = stmt.loop_step_stmt != nullptr;
          if (has_step) {
            step_bb = new_block(st, stmt.range);
          } else {
            step_bb = cond_bb;  // continue goes back to the condition
          }
          jump_to(st, cond_bb, stmt.range);
          st.current_block = cond_bb;
          IrValue cond = lower_expr(*stmt.loop_cond, st);
          if (failed_) return;
          IrInstruction br;
          br.op = IrOp::Branch;
          br.operands.push_back(cond);
          IrValue t;
          t.kind = IrValue::Kind::ConstInt;
          t.type = i32_type();
          t.int_value = static_cast<int64_t>(body_bb);
          IrValue n = t;
          n.int_value = static_cast<int64_t>(exit_bb);
          br.operands.push_back(t);
          br.operands.push_back(n);
          br.range = stmt.range;
          emit(st, br);
          st.current_block = body_bb;
          st.scopes.push_back({});
          st.loops.push_back({exit_bb, step_bb});
          if (stmt.loop_body != nullptr) lower_block(*stmt.loop_body, st);
          st.loops.pop_back();
          st.scopes.pop_back();
          fallthrough_to(st, step_bb, stmt.range);
          if (has_step) {
            st.current_block = step_bb;
            lower_block(*stmt.loop_step_stmt, st);
            fallthrough_to(st, cond_bb, stmt.range);
          }
          break;
        }
      }
      st.current_block = exit_bb;
      return;
    }
    case HirStmt::Kind::Break: {
      if (st.loops.empty()) {
        error(stmt.range, "内部错误：循环外出现退出循环（Sema 应已报错）");
        return;
      }
      uint32_t target = st.loops.back().first;
      // A break only runs the finallys of try entries entered inside
      // the target loop (loop_depth == current loop depth); a try
      // outside the loop is not exited by the break.
      run_finallys_for_exit(st, stmt.range,
                            static_cast<int>(st.loops.size()));
      if (current_closed(st)) return;
      jump_to(st, target, stmt.range);
      return;
    }
    case HirStmt::Kind::Continue: {
      if (st.loops.empty()) {
        error(stmt.range, "内部错误：循环外出现跳过循环（Sema 应已报错）");
        return;
      }
      uint32_t target = st.loops.back().second;
      run_finallys_for_exit(st, stmt.range,
                            static_cast<int>(st.loops.size()));
      if (current_closed(st)) return;
      jump_to(st, target, stmt.range);
      return;
    }
    case HirStmt::Kind::Try:
      lower_try_stmt(stmt, st);
      return;
    case HirStmt::Kind::Throw: {
      // `throw <expr>`: the exception value is thrown as-is. The
      // enclosing try regions (recorded by lower_try_stmt) route it to
      // the matching catch handler; the finally is run by the DEX
      // catch-all handler, not inlined here. `throw null` throws a
      // null reference (Java semantics: the runtime turns it into a
      // NullPointerException at the throw site).
      IrValue value;
      if (stmt.expr != nullptr) {
        value = lower_expr(*stmt.expr, st);
        if (failed_) return;
      } else {
        // `throw` with no expression (should not happen after Sema;
        // `throw null` lowers its NullLit normally): a null object ref.
        IrType obj;
        obj.kind = IrTypeKind::Object;
        value = zero_value(obj, stmt.range);
      }
      IrInstruction th;
      th.op = IrOp::Throw;
      th.range = stmt.range;
      th.operands.push_back(value);
      emit(st, th);
      return;
    }
    case HirStmt::Kind::Subscribe: {
      // Subscription is centralised in the class init function
      // (__td_init registers every event block); an explicit
      // 订阅事件() call has nothing left to do at IR level.
      IrInstruction nop;
      nop.op = IrOp::Nop;
      nop.range = stmt.range;
      emit(st, nop);
      return;
    }
    case HirStmt::Kind::RegisterEvent: {
      IrValue target = lower_expr(*stmt.event_target, st);
      if (failed_) return;
      check_null(st, target, stmt.range);
      // The class name is passed as a text value (td_string_from_utf8).
      IrValue class_text =
          string_value(st, intern_string(st.fn->class_name), stmt.range);
      IrInstruction call;
      call.op = IrOp::CallNative;
      call.symbol = "td_event_register";
      IrType i64;
      i64.kind = IrTypeKind::I64;
      IrType text;
      text.kind = IrTypeKind::Text;
      call.operands.push_back(target);
      call.operands.push_back(class_text);
      call.operands.push_back(
          const_int(stmt.event_number, i32_type(), stmt.range));
      IrValue fn_ptr;
      fn_ptr.kind = IrValue::Kind::GlobalRef;
      fn_ptr.type = ptr_type();
      fn_ptr.name = stmt.handler_name;
      call.operands.push_back(fn_ptr);
      IrSignature sig;
      sig.return_type = IrType{};
      sig.params = {i64, text, i32_type(), ptr_type()};
      sig.name = "td_event_register";
      call.signature = sig;
      call.has_signature = true;
      call.range = stmt.range;
      emit(st, call);
      return;
    }
    case HirStmt::Kind::TriggerEvent: {
      int number = event_number_for(st.fn->class_name, stmt.event_name);
      if (number < 0) {
        error(stmt.range, "内部错误：事件 '" + stmt.event_name +
                              "' 在类中无编号（HIR 不一致）");
        return;
      }
      IrValue handle = this_value(st, stmt.range);
      if (failed_) return;
      IrValue args_pack;
      if (stmt.event_args.empty()) {
        args_pack = IrValue{};
        args_pack.kind = IrValue::Kind::ConstNull;
        args_pack.type = ptr_type();
      } else {
        IrType obj;
        obj.kind = IrTypeKind::Object;
        IrInstruction na;
        na.op = IrOp::NewArray;
        na.result = new_temp(st, IrType{IrTypeKind::Array, false, "",
                                        std::make_shared<IrType>(obj)},
                             stmt.range);
        na.operands.push_back(const_int(
            static_cast<int64_t>(stmt.event_args.size()), i32_type(),
            stmt.range));
        na.range = stmt.range;
        IrValue arr = na.result;
        emit(st, na);
        for (size_t i = 0; i < stmt.event_args.size(); ++i) {
          IrValue arg = lower_expr(*stmt.event_args[i], st);
          if (failed_) return;
          IrInstruction se;
          se.op = IrOp::StoreElem;
          se.operands.push_back(arr);
          se.operands.push_back(
              const_int(static_cast<int64_t>(i), i32_type(), stmt.range));
          se.operands.push_back(arg);
          se.range = stmt.range;
          emit(st, se);
        }
        args_pack = arr;
      }
      IrInstruction call;
      call.op = IrOp::CallNative;
      call.symbol = "td_event_fire";
      IrType i64;
      i64.kind = IrTypeKind::I64;
      call.result = new_temp(st, i64, stmt.range);
      call.operands.push_back(handle);
      call.operands.push_back(const_int(number, i32_type(), stmt.range));
      call.operands.push_back(args_pack);
      IrSignature sig;
      sig.return_type = i64;
      sig.params = {i64, i32_type(), ptr_type()};
      sig.name = "td_event_fire";
      call.signature = sig;
      call.has_signature = true;
      call.range = stmt.range;
      emit(st, call);
      return;
    }
    case HirStmt::Kind::CodeCall:
      lower_code_call(stmt, st);
      return;
    case HirStmt::Kind::CodeMethodCall:
      lower_code_method_call(stmt, st);
      return;
    case HirStmt::Kind::StoreField: {
      IrValue object = lower_expr(*stmt.target, st);
      IrValue value = lower_expr(*stmt.expr, st);
      if (failed_) return;
      check_null(st, object, stmt.range);
      IrInstruction instr;
      instr.op = IrOp::StoreField;
      instr.operands.push_back(object);
      instr.operands.push_back(value);
      instr.field_name = stmt.name;
      instr.class_name = stmt.target->type->qualified_name;
      instr.range = stmt.range;
      emit(st, instr);
      return;
    }
    case HirStmt::Kind::StoreElem: {
      IrValue object = lower_expr(*stmt.target, st);
      IrValue index = lower_expr(*stmt.index, st);
      IrValue value = lower_expr(*stmt.expr, st);
      if (failed_) return;
      check_null(st, object, stmt.range);
      IrInstruction chk;
      chk.op = IrOp::CheckBounds;
      chk.operands.push_back(index);
      chk.operands.push_back(object);
      chk.range = stmt.range;
      emit(st, chk);
      IrInstruction instr;
      instr.op = IrOp::StoreElem;
      instr.operands.push_back(object);
      instr.operands.push_back(index);
      instr.operands.push_back(value);
      instr.range = stmt.range;
      emit(st, instr);
      return;
    }
  }
}

// ---------------------------------------------------------------------------
// Expression lowering
// ---------------------------------------------------------------------------

IrValue IrBuilder::lower_expr(const HirExpr& e, FuncState& st) {
  switch (e.kind) {
    case HirExpr::Kind::IntLit:
      return const_int(e.int_value, ir_type_from(e.type), e.range);
    case HirExpr::Kind::FloatLit: {
      IrValue v;
      v.kind = IrValue::Kind::ConstFloat;
      v.type = ir_type_from(e.type);
      v.float_value = e.float_value;
      return v;
    }
    case HirExpr::Kind::BoolLit:
      return const_bool(e.bool_value, e.range);
    case HirExpr::Kind::NullLit: {
      IrValue v;
      v.kind = IrValue::Kind::ConstNull;
      v.type = ir_type_from(e.type);
      return v;
    }
    case HirExpr::Kind::StringLit:
      return string_value(st, e.string_id, e.range);
    case HirExpr::Kind::ArrayCtor: {
      IrType elem = e.type != nullptr && e.type->element != nullptr
                        ? ir_type_from(e.type->element)
                        : IrType{IrTypeKind::Object, false, "", nullptr};
      IrInstruction na;
      na.op = IrOp::NewArray;
      na.result = new_temp(st, ir_type_from(e.type), e.range);
      // `new T[n]`（第 3 段 W4）：长度为运行时值；字面量形态长度即
      // 元素数量。
      if (e.length != nullptr) {
        IrValue len = lower_expr(*e.length, st);
        if (failed_) return IrValue{};
        na.operands.push_back(len);
      } else {
        na.operands.push_back(
            const_int(static_cast<int64_t>(e.elements.size()), i32_type(),
                      e.range));
      }
      na.range = e.range;
      IrValue arr = na.result;
      emit(st, na);
      for (size_t i = 0; i < e.elements.size(); ++i) {
        IrValue val = lower_expr(*e.elements[i], st);
        if (failed_) return IrValue{};
        IrInstruction se;
        se.op = IrOp::StoreElem;
        se.operands.push_back(arr);
        se.operands.push_back(
            const_int(static_cast<int64_t>(i), i32_type(), e.range));
        se.operands.push_back(val);
        se.range = e.range;
        emit(st, se);
      }
      return arr;
    }
    case HirExpr::Kind::Local: {
      // `本对象`（含 Java `this`，第 3 段 W3 降为它）：按函数所属类取
      // 值（this_value）——Sema 把 Java `this` 定为包围类类型，但合
      // 成方法内运行时的接收者是合成实例（0 号槽的类型）；用槽位类
      // 型加载，校验器的 load_local 检查（结果类型 == 槽位类型）才
      // 成立。普通方法内两者相同，无变化。
      if (e.name == "本对象") return this_value(st, e.range);
      uint32_t slot = lookup_slot(st, e.name, e.range);
      if (failed_) return IrValue{};
      return load_local(st, slot, ir_type_from(e.type), e.range);
    }
    case HirExpr::Kind::FieldRead: {
      // 联合字段读（第 4 阶段 Q_rsqrt）：union 值以槽位类型存放
      // （局部槽位或类字段，皆为最大成员的 IR 类型）；读字段 =
      // 读槽位值后按需 Bitcast 到字段类型（同类型无转换）。
      // 槽位本身是值类型，无需 check_null；包含对象（类字段情形）
      // 的空检查由递归 lowering 负责。
      if (e.object != nullptr && e.object->type != nullptr &&
          e.object->type->kind == TypeKind::Union) {
        IrValue slot_val = lower_expr(*e.object, st);
        if (failed_) return IrValue{};
        return bitcast_if_needed(st, slot_val, ir_type_from(e.type),
                                 e.range);
      }
      // D-INT-66: an Activity `this` field read in a native function
      // goes to the carrier, not the native object's stale copy
      // (V15/V17). The carrier helper needs no object value, so skip
      // the object lowering + null check here.
      if (e.object != nullptr &&
          e.object->kind == HirExpr::Kind::Local &&
          e.object->name == "本对象" &&
          activity_field_redirectable(st, ir_type_from(e.type))) {
        return emit_carrier_field_get(st, e.name, ir_type_from(e.type),
                                      e.range);
      }
      IrValue object = lower_expr(*e.object, st);
      if (failed_) return IrValue{};
      check_null(st, object, e.range);
      IrInstruction ld;
      ld.op = IrOp::LoadField;
      ld.result = new_temp(st, ir_type_from(e.type), e.range);
      ld.operands.push_back(object);
      ld.field_name = e.name;
      ld.class_name = e.object->type->qualified_name;
      ld.range = e.range;
      IrValue out = ld.result;
      emit(st, ld);
      return out;
    }
    case HirExpr::Kind::Call:
      return lower_call_expr(e, st);
    case HirExpr::Kind::Create: {
      IrInstruction alloc;
      alloc.op = IrOp::Alloc;
      alloc.result = new_temp(st, ir_type_from(e.type), e.range);
      alloc.class_name = e.target_type->qualified_name;
      alloc.range = e.range;
      // A `new` of a bound Java class (stage-3 W2): the class is not a
      // Tiecode class in this module, so record it for the external
      // stub added at the end of build(). Sema already proved the
      // class exists in the binding table, so this cannot be a typo.
      if (find_class(alloc.class_name) == nullptr)
        external_classes_.insert(alloc.class_name);
      IrValue out = alloc.result;
      emit(st, alloc);
      // <init> 调用（第 3 段 W4）：HIR 已决议构造器（is_binding +
      // binding_id，Desugar 按实参类型匹配）。无参/带参皆调
      // invoke-direct <init>（DEX 侧按 binding id + 签名描述符定重
      // 载；原生侧走 JNI）。结绳类 new 无 binding（无构造器决议，
      // 沿用旧行为：只 Alloc，实参求值后丢弃）。
      std::vector<IrValue> ctor_args;
      for (const auto& arg : e.args) {
        IrValue v = lower_expr(*arg, st);
        if (failed_) return IrValue{};
        ctor_args.push_back(v);
      }
      if (e.is_binding && !e.binding_id.empty()) {
        IrInstruction init;
        init.op = IrOp::CallBinding;
        init.symbol = e.binding_id;
        if (!binding_ref_seen_.count(e.binding_id)) {
          binding_ref_seen_.insert(e.binding_id);
          binding_refs_.push_back(e.binding_id);
        }
        IrSignature sig;
        sig.return_type = IrType{};  // void
        sig.params.push_back(out.type);  // receiver (this)
        for (const IrValue& a : ctor_args) sig.params.push_back(a.type);
        sig.name = "<init>";
        init.signature = sig;
        init.has_signature = true;
        init.range = e.range;
        init.operands.push_back(out);
        for (const IrValue& a : ctor_args) init.operands.push_back(a);
        emit(st, init);
      }
      return out;
    }
    case HirExpr::Kind::SyntheticNew: {
      // Stage-3 W3: instantiation of a synthetic inner class (anon
      // class / lambda). Operands = [super ctor args..., captured
      // values...]; the DEX backend (W3) splits them by the synthetic
      // class's super_ctor_arg_count. The class is NOT in the module
      // class table (it lives in module_->synthetic_classes), so no
      // external-stub recording here — the verifier checks SynthNew
      // against synthetic_classes instead.
      IrInstruction nw;
      nw.op = IrOp::SynthNew;
      nw.result = new_temp(st, ir_type_from(e.type), e.range);
      nw.class_name = e.name;
      nw.range = e.range;
      for (const auto& arg : e.args) {
        IrValue v = lower_expr(*arg, st);
        if (failed_) return IrValue{};
        nw.operands.push_back(v);
      }
      IrValue out = nw.result;
      emit(st, nw);
      return out;
    }
    case HirExpr::Kind::Seq: {
      for (const auto& s : e.seq_stmts) {
        lower_stmt(*s, st);
        if (failed_) return IrValue{};
      }
      if (e.value == nullptr) {
        error(e.range, "内部错误：Seq 表达式无值（HIR 不一致）");
        return IrValue{};
      }
      return lower_expr(*e.value, st);
    }
    case HirExpr::Kind::Cast: {
      IrValue value = lower_expr(*e.object, st);
      if (failed_) return IrValue{};
      IrType target = ir_type_from(e.target_type);
      if (is_reference(target) && is_reference(value.type)) {
        // Stage-3 W10: cast targets join the external-class stubs
        // (same precedent as Alloc, see the stub loop after lowering):
        // the verifier requires every CheckCast target to be in the
        // module class table, and a binding class that is never
        // `new`'d (e.g. android.view.View, only ever cast to) would
        // otherwise fail with TD-I-101. Tie classes are already in
        // class_by_name_ and skipped by the stub loop.
        external_classes_.insert(target.qualified_name);
        IrInstruction chk;
        chk.op = IrOp::CheckCast;
        // Stage-3 W10: a CheckCast carries its result temp (the old
        // form retyped the operand temp in place, which the verifier
        // rejects as TD-I-103 "临时变量类型不一致" -- a temp's type is
        // fixed at definition). The DEX backend already moves the
        // value when result != operand; the native backend
        // materializes it in emit_check_cast.
        chk.result = new_temp(st, target, e.range);
        chk.operands.push_back(value);
        chk.class_name = target.qualified_name;
        chk.range = e.range;
        emit(st, chk);
        return chk.result;
      }
      IrInstruction conv;
      conv.op = IrOp::Conv;
      conv.result = new_temp(st, target, e.range);
      conv.operands.push_back(value);
      conv.range = e.range;
      IrValue out = conv.result;
      emit(st, conv);
      return out;
    }
    case HirExpr::Kind::Belongs: {
      IrValue value = lower_expr(*e.object, st);
      if (failed_) return IrValue{};
      // 第 3 段 W11：目标类型未决议时 fail-closed（TD-I-102），不得
      // 解引用空 target_type（W11 测试暴露的段错误）。
      if (e.target_type == nullptr) {
        error(e.range, "属于 目标类型未决议（HIR 不一致）");
        return IrValue{};
      }
      // Stage-3 W10: same external-stub registration as Cast above
      // (IsInstance targets are checked against the module class
      // table the same way).
      external_classes_.insert(e.target_type->qualified_name);
      IrInstruction chk;
      chk.op = IrOp::IsInstance;
      chk.result = new_temp(st, bool_type(), e.range);
      chk.operands.push_back(value);
      chk.class_name = e.target_type->qualified_name;
      chk.range = e.range;
      IrValue out = chk.result;
      emit(st, chk);
      return out;
    }
    case HirExpr::Kind::Binary: {
      // String concatenation goes through the runtime helper (§4.7).
      if (e.name == "+" && e.object->type->kind == TypeKind::Text) {
        IrValue lhs = lower_expr(*e.object, st);
        IrValue rhs = lower_expr(*e.rhs, st);
        if (failed_) return IrValue{};
        IrInstruction call;
        call.op = IrOp::CallNative;
        call.symbol = "td_string_concat";
        IrType text;
        text.kind = IrTypeKind::Text;
        call.result = new_temp(st, text, e.range);
        call.operands.push_back(lhs);
        call.operands.push_back(rhs);
        IrSignature sig;
        sig.return_type = text;
        sig.params = {text, text};
        sig.name = "td_string_concat";
        call.signature = sig;
        call.has_signature = true;
        call.range = e.range;
        IrValue out = call.result;
        emit(st, call);
        return out;
      }
      // D-INT-103: Text equality is by content. ==/!= on 文本 go
      // through td_string_eq; the generic IrOp::Eq is a 64-bit pointer
      // compare (emit_compare treats Text as a reference type) and
      // td_string_from_utf8 allocates a fresh TdString per call, so two
      // identical literals are never == by pointer. (Precedent: + on
      // Text -> td_string_concat, above.) Only Eq/Ne are rerouted;
      // ordering comparisons (<, <=, >, >=) on Text keep the generic
      // path (no ordering semantics defined for 文本; no demo uses them).
      if ((e.name == "==" || e.name == "!=") &&
          e.object->type != nullptr &&
          e.object->type->kind == TypeKind::Text && e.rhs != nullptr &&
          e.rhs->type != nullptr && e.rhs->type->kind == TypeKind::Text) {
        IrValue lhs = lower_expr(*e.object, st);
        IrValue rhs = lower_expr(*e.rhs, st);
        if (failed_) return IrValue{};
        IrValue eq = emit_task_call(st, "td_string_eq", bool_type(),
                                    {lhs, rhs}, e.range);
        if (e.name == "==") return eq;
        IrInstruction not_instr;
        not_instr.op = IrOp::Not;
        not_instr.result = new_temp(st, bool_type(), e.range);
        not_instr.operands.push_back(eq);
        not_instr.range = e.range;
        IrValue out = not_instr.result;
        emit(st, not_instr);
        return out;
      }
      IrValue lhs = lower_expr(*e.object, st);
      IrValue rhs = lower_expr(*e.rhs, st);
      if (failed_) return IrValue{};
      IrOp op = IrOp::Nop;
      IrType result_type = ir_type_from(e.type);
      if (e.name == "+") op = IrOp::Add;
      else if (e.name == "-") op = IrOp::Sub;
      else if (e.name == "*") op = IrOp::Mul;
      else if (e.name == "/") op = IrOp::Div;
      else if (e.name == "%") op = IrOp::Mod;
      else if (e.name == "==") op = IrOp::Eq;
      else if (e.name == "!=") op = IrOp::Ne;
      else if (e.name == "<") op = IrOp::Lt;
      else if (e.name == "<=") op = IrOp::Le;
      else if (e.name == ">") op = IrOp::Gt;
      else if (e.name == ">=") op = IrOp::Ge;
      else if (e.name == "且") op = IrOp::And;
      else if (e.name == "或") op = IrOp::Or;
      // 位运算（D-INT-94）：逻辑 And/Or 只走逻辑型；按位与/或走
      // BitAnd/BitOr（IR 校验器把 And/Or 认作逻辑运算），异或沿用 Xor。
      else if (e.name == "|") op = IrOp::BitOr;
      else if (e.name == "&") op = IrOp::BitAnd;
      else if (e.name == "^") op = IrOp::Xor;
      // 移位（第 4 阶段 Q_rsqrt）：sema 已保证两侧整数、结果 = 左操作数
      // 类型；`>>` 的算术/逻辑之分在后端按左操作数类型定。
      else if (e.name == "<<") op = IrOp::Shl;
      else if (e.name == ">>") op = IrOp::Shr;
      // @code `>>>`：无符号右移（Java 语义），与 `>>` 分流——原生
      // isel 恒发 LSRV、DEX 恒发 ushr，不跟左操作数符号。
      else if (e.name == ">>>") op = IrOp::ShrU;
      else {
        error(e.range, "内部错误：不支持的二元运算符 '" + e.name + "'");
        return IrValue{};
      }
      IrInstruction instr;
      instr.op = op;
      instr.result = new_temp(st, result_type, e.range);
      instr.operands.push_back(lhs);
      instr.operands.push_back(rhs);
      instr.range = e.range;
      IrValue out = instr.result;
      emit(st, instr);
      return out;
    }
    case HirExpr::Kind::Unary: {
      IrValue operand = lower_expr(*e.object, st);
      if (failed_) return IrValue{};
      if (e.name == "+") {
        IrInstruction copy;
        copy.op = IrOp::Copy;
        copy.result = new_temp(st, ir_type_from(e.type), e.range);
        copy.operands.push_back(operand);
        copy.range = e.range;
        IrValue out = copy.result;
        emit(st, copy);
        return out;
      }
      IrOp op = IrOp::Nop;
      if (e.name == "-") op = IrOp::Neg;
      else if (e.name == "非" || e.name == "!") op = IrOp::Not;
      else {
        error(e.range, "内部错误：不支持的一元运算符 '" + e.name + "'");
        return IrValue{};
      }
      IrInstruction instr;
      instr.op = op;
      instr.result = new_temp(st, ir_type_from(e.type), e.range);
      instr.operands.push_back(operand);
      instr.range = e.range;
      IrValue out = instr.result;
      emit(st, instr);
      return out;
    }
    case HirExpr::Kind::IndexRead: {
      IrValue object = lower_expr(*e.object, st);
      IrValue index = lower_expr(*e.rhs, st);
      if (failed_) return IrValue{};
      check_null(st, object, e.range);
      IrInstruction chk;
      chk.op = IrOp::CheckBounds;
      chk.operands.push_back(index);
      chk.operands.push_back(object);
      chk.range = e.range;
      emit(st, chk);
      IrInstruction ld;
      ld.op = IrOp::LoadElem;
      ld.result = new_temp(st, ir_type_from(e.type), e.range);
      ld.operands.push_back(object);
      ld.operands.push_back(index);
      ld.range = e.range;
      IrValue out = ld.result;
      emit(st, ld);
      return out;
    }
    case HirExpr::Kind::Tuple:
      error(e.range, "内部错误：元组到达 IR（应由 HIR 转换消耗）");
      return IrValue{};
    case HirExpr::Kind::CodeRefValue: {
      if (e.code_ref == nullptr) {
        error(e.range, "内部错误：# 引用无决议信息（HIR 不一致）");
        return IrValue{};
      }
      const CodeRef& ref = *e.code_ref;
      switch (ref.kind) {
        case CodeRefKind::This:
          return this_value(st, e.range);
        case CodeRefKind::Name:
        case CodeRefKind::Expr: {
          // #expr 裸标识符与 #名称 同处理（决议符号为准；复杂 #expr
          // 无符号，sema/抽取期应已报 TD-F-402，此处 fail-closed）。
          const Symbol* sym = code_ref_symbol(ref);
          if (sym == nullptr) {
            error(e.range, "内部错误：# 引用未决议（Sema 应已报错）");
            return IrValue{};
          }
          if (sym->kind == SymbolKind::LocalVar ||
              sym->kind == SymbolKind::Param) {
            uint32_t slot = lookup_slot(st, sym->name, e.range);
            if (failed_) return IrValue{};
            return load_local(st, slot, ir_type_from(e.type), e.range);
          }
          if (sym->kind == SymbolKind::Field) {
            // D-INT-66: an Activity `this` field read in a native
            // function goes to the carrier (this_value is `this`).
            if (activity_field_redirectable(st, ir_type_from(e.type))) {
              return emit_carrier_field_get(st, sym->name,
                                            ir_type_from(e.type), e.range);
            }
            IrValue object = this_value(st, e.range);
            if (failed_) return IrValue{};
            check_null(st, object, e.range);
            IrInstruction ld;
            ld.op = IrOp::LoadField;
            ld.result = new_temp(st, ir_type_from(e.type), e.range);
            ld.operands.push_back(object);
            ld.field_name = sym->name;
            ld.class_name = st.fn->class_name;
            ld.range = e.range;
            IrValue out = ld.result;
            emit(st, ld);
            return out;
          }
          if (sym->kind == SymbolKind::Class ||
              sym->kind == SymbolKind::BindingClass) {
            // A class name used as a value: the qualified name as text.
            return string_value(st, intern_string(sym->qualified_name),
                                e.range);
          }
          error(e.range, "内部错误：该 # 引用不能作为值使用");
          return IrValue{};
        }
        case CodeRefKind::Sys: {
          // Folded constant text: "真"/"假", an integer, or a string.
          const std::string& text = ref.const_value;
          if (text == "真" || text == "假")
            return const_bool(text == "真", e.range);
          bool is_int = !text.empty();
          size_t start = (!text.empty() && text[0] == '-') ? 1 : 0;
          for (size_t i = start; i < text.size(); ++i)
            if (text[i] < '0' || text[i] > '9') is_int = false;
          if (is_int) {
            int64_t value = 0;
            try {
              value = std::stoll(text);
            } catch (...) {
              error(e.range, "内部错误：#sys 整数常量超出范围");
              return IrValue{};
            }
            return const_int(value, ir_type_from(e.type), e.range);
          }
          return string_value(st, intern_string(text), e.range);
        }
        case CodeRefKind::Class:
        case CodeRefKind::NativeClass: {
          // 类对象（第 3 段 W4）：LoadClass。结果类型为
          // java.lang.Class（不是目标类——#cls 参数的类型即类对象）。
          const Type* target = code_ref_type(ref);
          std::string binary;
          if (target != nullptr) {
            binary = target->qualified_name;
          } else {
            binary = ref.text;
          }
          std::replace(binary.begin(), binary.end(), '.', '/');
          IrInstruction lc;
          lc.op = IrOp::LoadClass;
          IrType cls_type;
          cls_type.kind = IrTypeKind::Class;
          cls_type.qualified_name = "java.lang.Class";
          // B2-3: java.lang.Class is a real DEX class.
          cls_type.has_dex_form = true;
          lc.result = new_temp(st, cls_type, e.range);
          lc.class_name = binary;
          lc.range = e.range;
          // 原生 isel 降 LoadClass 为 td_jni_load_app_class 时需点式
          // 类名在 .rodata.str 中：此处 intern（isel 按内容查偏移）。
          std::string dotted = binary;
          std::replace(dotted.begin(), dotted.end(), '/', '.');
          intern_string(dotted);
          IrValue out = lc.result;
          emit(st, lc);
          return out;
        }
        case CodeRefKind::Member: {
          // #mem<包围类字段>（第 3 段 W4）：调用点求值——读包围对象字段。
          const Symbol* sym = code_ref_symbol(ref);
          if (sym == nullptr || sym->kind != SymbolKind::Field) {
            error(e.range,
                  "内部错误：#mem 引用未决议到字段（Sema 应已报错）");
            return IrValue{};
          }
          // D-INT-66: an Activity `this` field read in a native
          // function goes to the carrier (this_value is `this`).
          if (activity_field_redirectable(st, ir_type_from(e.type))) {
            return emit_carrier_field_get(st, sym->name,
                                          ir_type_from(e.type), e.range);
          }
          IrValue object = this_value(st, e.range);
          if (failed_) return IrValue{};
          check_null(st, object, e.range);
          IrInstruction ld;
          ld.op = IrOp::LoadField;
          ld.result = new_temp(st, ir_type_from(e.type), e.range);
          ld.operands.push_back(object);
          ld.field_name = sym->name;
          ld.class_name = sym->owner_class != nullptr
                              ? sym->owner_class->qualified_name
                              : st.fn->class_name;
          ld.range = e.range;
          IrValue out = ld.result;
          emit(st, ld);
          return out;
        }
        case CodeRefKind::Get: {
          // #get<包围类属性>（第 3 段 W4）：调用点求值——调包围对象
          // 的存取器（取<属性>，虚调用）。
          const Symbol* sym = code_ref_symbol(ref);
          if (sym == nullptr || sym->kind != SymbolKind::Method) {
            error(e.range,
                  "内部错误：#get 引用未决议到存取器（Sema 应已报错）");
            return IrValue{};
          }
          IrValue receiver = this_value(st, e.range);
          if (failed_) return IrValue{};
          check_null(st, receiver, e.range);
          int slot = vtable_slot_for(st.fn->class_name, sym->name,
                                     sym->signature);
          if (slot < 0) {
            error(e.range, "存取器 '" + sym->name + "' 不在类 '" +
                               st.fn->class_name + "' 的虚表中");
            return IrValue{};
          }
          IrInstruction call;
          call.op = IrOp::CallVirtual;
          call.symbol = sym->name;
          call.slot = static_cast<uint32_t>(slot);
          call.signature = ir_signature_from(sym->signature);
          call.has_signature = true;
          call.range = e.range;
          if (!is_void(call.signature.return_type))
            call.result =
                new_temp(st, call.signature.return_type, e.range);
          call.operands.push_back(receiver);
          IrValue out = call.result;
          emit(st, call);
          return out;
        }
        case CodeRefKind::Set:
        case CodeRefKind::Error:
          // #错误 应由 HIR 段的 Desugar 折叠为常量/调用，不应到达 IR。
          error(e.range,
                "内部错误：该 # 引用不能作为值使用（应由 @code 调用消耗）");
          return IrValue{};
      }
    }
    // CodeRefValue 未能决议时落到 switch 后的通用错误（与插入 Await
    // 分支之前一致——此处 break 而非 fallthrough，避免 -Werror。
    break;
    case HirExpr::Kind::Await:
      // 第 4 阶段 C4：Await 只许以语句级 `__await#<k> = 等待 …` 形态
      // 出现（HIR 提升已归一，见 lower_stmt 的 VarDecl 分支）；其它
      // 位置（循环首部、Match 模式、try 体内、合成类方法体）暂不支
      // 持，报 TD-I-104（设计稿 §6.4 与 DEVIATIONS.md D-48）。
      error_coro(e.range,
                 "等待 出现在不支持的位置（循环首部 / Match 模式 / try "
                 "体内暂不支持）");
      return IrValue{};
  }
  error(e.range, "内部错误：未知 HIR 表达式");
  return IrValue{};
}

// 第 4 阶段 C7：任务<T> API 接线（设计稿 §3.2；决策 S4-C1/S4-C2）。
// 接收者为 Task 类型且方法名在六名之内时，降为运行时观测接口调用
// （CallNative；helper 本体见 C6）：
//   取消()     -> td_task_cancel(task) -> 逻辑型（S4-C1：真表本次调用
//                 成功置为取消，假表已终态/已取消；重复取消返假）
//   是否完成   -> td_task_is_done(task) -> 逻辑型
//   是否成功   -> td_task_state(task) == 1（TD_TASK_STATE_OK）
//   是否取消   -> td_task_state(task) == 3（TD_TASK_STATE_CANCELLED）
//   错误码     -> td_task_error_code(task) -> 整数（成功 0；取消 -1）
//   错误信息   -> td_task_error_message(task)，NULL 时给空串（设计稿
//                 §3.2：成功时为空串；运行时 helper 本身在无错误时
//                 回 NULL，见 D-60/C6 契约，此处在调用点转空串）。
// 其它调用返回空 IrValue（无 result），由 lower_call_expr 走通用路径。
// 空任务接收者按普通实例调用语义 CheckNull（td_task_is_done(NULL)
// 报 1 是 `等待` 的内部约定，见 D-60，不适用于显式 API 调用）。
IrValue IrBuilder::lower_task_api_call(const HirExpr& e, FuncState& st) {
  static const char* kTaskApiNames[] = {"取消",     "是否完成", "是否成功",
                                        "是否取消", "错误码",   "错误信息"};
  if (e.object == nullptr || e.object->type == nullptr ||
      e.callee == nullptr)
    return IrValue{};
  if (ir_type_from(e.object->type).kind != IrTypeKind::Task)
    return IrValue{};
  bool is_api = false;
  for (const char* n : kTaskApiNames)
    if (e.name == n) is_api = true;
  if (!is_api) return IrValue{};
  IrValue task = lower_expr(*e.object, st);
  if (failed_) return IrValue{};
  check_null(st, task, e.range);
  const SourceRange& range = e.range;
  if (e.name == "取消")
    return emit_task_call(st, "td_task_cancel", bool_type(), {task}, range);
  if (e.name == "是否完成")
    return emit_task_call(st, "td_task_is_done", bool_type(), {task}, range);
  if (e.name == "是否成功" || e.name == "是否取消") {
    IrValue state =
        emit_task_call(st, "td_task_state", i32_type(), {task}, range);
    // 状态值见 src/runtime/td_runtime.h：OK = 1、CANCELLED = 3
    //（IR 层不引运行时头文件，沿用 -1 表完成态的既有字面量做法）。
    int64_t want = (e.name == "是否成功") ? 1 : 3;
    return emit_binary(st, IrOp::Eq, state,
                       const_int(want, i32_type(), range), range);
  }
  if (e.name == "错误码")
    return emit_task_call(st, "td_task_error_code", i32_type(), {task},
                          range);
  // 错误信息：NULL -> 空串（分支合并进合成槽位；本表达式内无挂起，
  // 槽位不进帧，见 lower_await_stmt 的槽位提升规则）。
  IrValue msg = emit_task_call(st, "td_task_error_message", text_type(),
                               {task}, range);
  IrValue is_null = emit_binary(st, IrOp::Eq, msg,
                                zero_value(text_type(), range), range);
  uint32_t null_bb = new_block(st, range);
  uint32_t some_bb = new_block(st, range);
  uint32_t join_bb = new_block(st, range);
  uint32_t slot = alloc_slot(
      st, "__task_err_msg#" + std::to_string(st.next_slot), text_type());
  emit_branch_to(st, is_null, null_bb, some_bb, range);
  st.current_block = null_bb;
  store_local(st, slot, string_value(st, intern_string(""), range), range);
  jump_to(st, join_bb, range);
  st.current_block = some_bb;
  store_local(st, slot, msg, range);
  jump_to(st, join_bb, range);
  st.current_block = join_bb;
  return load_local(st, slot, text_type(), range);
}

// 第 4 阶段 C8：任务组 API 接线（设计稿 §3.3；决策 S4-C4 (a)、
// S4-C12 (a1)+(b1)；运行时本体见 td_runtime.c 的 td_task_group_*）。
// 接收者为 任务组 类且方法名在三名之内时降为运行时组接口调用
// （CallNative；占位方法不进 IR，通用虚调用路径会在此报“不在虚表中”，
// 与 C7 的任务 API 同款，见 D-63）：
//   启动(异步调用) -> td_task_group_start(组, 任务) -> 空（实参经
//                     lower_expr 走热启动、得任务对象；实参不是异步
//                     调用时不拦截、落回通用路径大声失败——sema 已
//                     报 TD-F-521，见 D-45）
//   全部完成()      -> td_task_group_all_done(组) -> 任务<空>（每次调用
//                     新建一个状态占位任务；`等待` 它走同一挂起登记
//                     机制，见 D-66）
//   取消全部()      -> td_task_group_cancel_all(组) -> 空（只置标志即
//                     返回，不等待）
// 空组接收者按普通实例调用语义 CheckNull（与 lower_task_api_call 同款）。
bool IrBuilder::lower_task_group_call(const HirExpr& e, FuncState& st,
                                      IrValue* out) {
  if (e.object == nullptr || e.object->type == nullptr ||
      e.callee == nullptr)
    return false;
  // 接收者须为 任务组 类（短名比对：真实 stdlib 为“结绳.安卓.任务组”，
  // IR 单元测试里为“示例.任务组”）。
  IrType recv = ir_type_from(e.object->type);
  if (recv.kind != IrTypeKind::Class) return false;
  const std::string& qn = recv.qualified_name;
  size_t dot = qn.find_last_of('.');
  std::string short_name = (dot == std::string::npos)
                               ? qn
                               : qn.substr(dot + 1);
  if (short_name != "任务组") return false;
  if (e.name != "启动" && e.name != "全部完成" && e.name != "取消全部")
    return false;
  if (e.name == "启动") {
    // 实参数量/形态由 sema 把关（D-45）；此处只拦截良构形态，
    // 否则落回通用路径大声失败。
    if (e.args.size() != 1 || e.args[0] == nullptr ||
        e.args[0]->callee == nullptr || !e.args[0]->callee->is_async)
      return false;
  } else if (!e.args.empty()) {
    return false;
  }
  IrValue group = lower_expr(*e.object, st);
  if (failed_) return false;
  check_null(st, group, e.range);
  const SourceRange& range = e.range;
  if (e.name == "启动") {
    IrValue task = lower_expr(*e.args[0], st);
    if (failed_) return false;
    emit_task_call(st, "td_task_group_start", void_type(), {group, task},
                   range);
    *out = IrValue{};
    return true;
  }
  if (e.name == "全部完成") {
    *out = emit_task_call(st, "td_task_group_all_done",
                          ir_type_from(e.type), {group}, range);
    return true;
  }
  emit_task_call(st, "td_task_group_cancel_all", void_type(), {group},
                 range);
  *out = IrValue{};
  return true;
}

IrValue IrBuilder::lower_call_expr(const HirExpr& e, FuncState& st) {
  // 第 4 阶段 C4：异步方法调用 = 热启动（设计稿 §6.6，见
  // lower_async_call）：创建任务对象 + 帧，同步执行第 0 段直到第一
  // 个挂起点或完成，返回任务对象。属性读/写（取<属性>/置<属性>）
  // 同款（callee 为存取器符号，name 已是取/置形态）。
  if (e.callee != nullptr && e.callee->is_async) {
    return lower_async_call(e, st);
  }
  // 第 4 阶段 C7：任务<T> API 接线（取消/是否完成/是否成功/是否取消/
  // 错误码/错误信息）。命中时降为运行时观测接口调用，不命中时返回
  // 空值、走通用调用路径（见 lower_task_api_call）。
  if (IrValue api = lower_task_api_call(e, st); api.kind != IrValue::Kind::None) {
    return api;
  }
  if (failed_) return IrValue{};
  // 第 4 阶段 C8：任务组 API 接线（启动/全部完成/取消全部）。命中时
  // 降为运行时组接口调用（见 lower_task_group_call；启动/取消全部
  // 返回 空，*out 为无值——C7 的“空值 = 未命中”协议在此不适用，
  // 故用 bool 返回值区分命中与否，见 D-67）。
  IrValue group_out;
  if (lower_task_group_call(e, st, &group_out)) return group_out;
  if (failed_) return IrValue{};
  IrInstruction call;
  IrType return_type = ir_type_from(e.type);
  bool is_void_ret = is_void(return_type);
  if (!is_void_ret) call.result = new_temp(st, return_type, e.range);
  call.signature = ir_signature_from(e.signature);
  call.has_signature = true;
  call.range = e.range;

  // 权限/广播/活动返回内置调用（W5/W6）：通用内置路径只传显式实参，但这
  // 些内置须另传接收者句柄与隐藏参数（事件号；请求权限/启动活动并等待
  // 返回另传请求码）。操作数 = [接收者, 显式实参..., 事件号(, 请求码)]；
  // 签名按实际操作数类型现拼（ir_verify 要求操作数与签名逐项一致，类型
  // 须逐项相等）。启动活动并等待返回的请求码已由 sema 决议进
  // builtin_request_code，filled_args 里的用户实参已在 sema 去掉，这里
  // 只剩意图一个显式实参。
  // 第 4 阶段 E2-FIX（设计稿 §3.3）：桥方法 td_bridge_next_* 同款进本
  // 分支、只另传接收者句柄——入口即知事件号与结果构造器，不传事件号/
  // 请求码；操作数 = [接收者, 显式实参...]（广播的动作随显式实参走，
  // 仍按文本传，sema 已做类型检查）。
  bool is_bridge_builtin =
      e.builtin_name == "td_bridge_next_key_down" ||
      e.builtin_name == "td_bridge_next_key_up" ||
      e.builtin_name == "td_bridge_next_touch_down" ||
      e.builtin_name == "td_bridge_next_touch_up" ||
      e.builtin_name == "td_bridge_next_broadcast" ||
      e.builtin_name == "td_bridge_next_page_finished" ||
      // 第 4 阶段 B1-3（D-83）：语音朗读停止的桥入口，同款进本分支。
      e.builtin_name == "td_bridge_next_tts_stop" ||
      // 桥第二批（设计 §3.1/§3.3）：4 个新桥入口，同款进本分支。
      e.builtin_name == "td_bridge_next_activity_result" ||
      e.builtin_name == "td_bridge_next_overlay_touch" ||
      e.builtin_name == "td_bridge_next_tts_ready" ||
      e.builtin_name == "td_bridge_next_page_progress";
  if (e.is_builtin &&
      (e.builtin_name == "td_request_permission" ||
       // 第 4 阶段 C9：任务形态同款操作数 [接收者, 权限名, 事件号,
       // 请求码]，返回 任务<权限结果>（CallBuiltin 形态与事件形态一致，
       // 只换运行时符号；DEX 上下文内与其它 CallBuiltin 同款 fail-closed，
       // 见 ir_to_dalvik.cpp 的 CallBuiltin 分支）。
       e.builtin_name == "td_request_permission_task" ||
       // 第 4 阶段 C10（D-72）：TTS 任务形态操作数 [接收者, 话语]，
       // 返回 任务<空>——无事件号（固定 14–17 号）、无请求码（句柄
       // 由运行时按朗读序号分配）；其余与上同款（DEX 内 fail-closed）。
       e.builtin_name == "td_tts_speak_task" ||
       // 第 4 阶段 B1-1（D-81）：通知任务形态操作数 [接收者, 标题,
       // 正文]，返回 任务<空>——无事件号/请求码（固定默认渠道与固定
       // 通知 id 1；其余与上同款，DEX 内 fail-closed；不触发载体，
       // 见 is_carrier_trigger_builtin）。
       e.builtin_name == "td_notify_post_task" ||
       e.builtin_name == "td_register_receiver" ||
       // 第 3 件：发送广播（操作数 [接收者, 动作]，无事件号/请求码；
       // 发送不需新载体类，不进 is_carrier_trigger_builtin）。
       e.builtin_name == "td_broadcast_send" ||
       e.builtin_name == "td_start_activity_for_result" ||
       is_bridge_builtin)) {
    if (e.object == nullptr) {
      error(e.range, "内部错误：权限/广播内置调用缺少接收者");
      return IrValue{};
    }
    call.op = IrOp::CallBuiltin;
    call.symbol = e.builtin_name;
    // D-INT-31：载体触发内置名记进 binding_refs_（build_carriers 的
    // 第二触发通道；是否触发由 is_carrier_trigger_builtin 按名判定，
    // 本分支内权限/广播四名与桥第二批的组合发起一名触发，
    // td_tts_speak_task 不触发——TTS
    // 载体由 @code 的 new TextToSpeech / setOnUtteranceProgressListener
    // 绑定引用触发，见 D-72）。
    if (is_carrier_trigger_builtin(e.builtin_name) &&
        !binding_ref_seen_.count(e.builtin_name)) {
      binding_ref_seen_.insert(e.builtin_name);
      binding_refs_.push_back(e.builtin_name);
    }
    IrValue receiver = lower_expr(*e.object, st);
    if (failed_) return IrValue{};
    check_null(st, receiver, e.range);
    call.operands.push_back(receiver);
    // 桥第二批（设计 §3.3 / §9）：每桥方法一个 C 入口，末尾加
    // deadline_ms（int32，0 = 无超时）。超时重载的 超时 形参恒为最后
    // 形参：在签名里找名为“超时”的形参；有则跳过该下标的显式实参、
    // 最后把它作为 deadline 操作数；无则末尾追加 const_int(0)。
    // （超时恒为最后形参，故“跳过 + 末尾追加”与原地直传等价；这里按
    // 跳过写，使 deadline 的含义在 IR 里显式。）
    int timeout_idx = -1;
    if (is_bridge_builtin) {
      for (size_t i = 0; i < e.signature.params.size(); ++i)
        if (e.signature.params[i].name == "超时")
          timeout_idx = static_cast<int>(i);
    }
    IrValue timeout_value{};
    for (size_t i = 0; i < e.args.size(); ++i) {
      if (is_bridge_builtin && timeout_idx >= 0 &&
          static_cast<int>(i) == timeout_idx) {
        timeout_value = lower_expr(*e.args[i], st);
        if (failed_) return IrValue{};
        continue;
      }
      IrValue v = lower_expr(*e.args[i], st);
      if (failed_) return IrValue{};
      call.operands.push_back(v);
    }
    // td_tts_speak_task、11 个桥方法、td_broadcast_send 与
    // td_notify_post_task 不带事件号/请求码（TTS 见上；桥方法入口即知
    // 事件号，见设计稿 §3.3；发送广播无事件可等；通知无事件可等、
    // 固定渠道与固定通知 id，见 D-81）；其余四名带事件号，其中三名
    // 另带请求码。
    if (e.builtin_name != "td_tts_speak_task" && !is_bridge_builtin &&
        e.builtin_name != "td_broadcast_send" &&
        e.builtin_name != "td_notify_post_task")
      call.operands.push_back(
          const_int(e.builtin_event_no, i32_type(), e.range));
    if (e.builtin_name == "td_request_permission" ||
        e.builtin_name == "td_request_permission_task" ||
        e.builtin_name == "td_start_activity_for_result")
      call.operands.push_back(
          const_int(e.builtin_request_code, i32_type(), e.range));
    // 桥第二批（设计 §3.3 / §9）：桥入口末尾的 deadline_ms。超时重载
    // 走 timeout_value（已 lower 的实参值）；无超时形态追加 0。
    if (is_bridge_builtin) {
      if (timeout_idx >= 0)
        call.operands.push_back(timeout_value);
      else
        call.operands.push_back(const_int(0, i32_type(), e.range));
    }
    IrSignature sig;
    sig.return_type = return_type;
    for (const IrValue& op : call.operands)
      sig.params.push_back(op.type);
    sig.name = e.builtin_name;
    call.signature = sig;
    call.has_signature = true;
    IrValue out = call.result;
    emit(st, call);
    return out;
  }

  // Stage-3 W6: WebView.addJavascriptInterface(桥对象, 名字) with a
  // Tie JS bridge object: the DEX side only holds a weak reference,
  // so the raw Tie handle must never be passed. The first argument is
  // replaced with td_js_interface_wrap(handle, <simple class name>)
  // (CallBuiltin; the wrap builds the DEX shadow instance and holds
  // it). A non-bridge first argument passes through unchanged. The
  // wrap has no DEX form: the same call from a DEX method (lifecycle
  // override / @code) fails here with TD-I-102 (the recorded §4.3
  // boundary -- the DEX backend reports the same code for a builtin
  // it cannot lower).
  std::string js_wrap_simple;
  if (e.is_binding && e.name == "addJavascriptInterface" &&
      !e.args.empty() && e.args[0] != nullptr &&
      e.args[0]->type != nullptr) {
    js_wrap_simple = js_bridge_simple_name(hir_, e.args[0]->type);
  }
  if (!js_wrap_simple.empty() && st.is_dex) {
    error(e.range, "addJavascriptInterface 的 JS 桥对象包装无 DEX 形态"
                   "（须进原生函数）");
    return IrValue{};
  }

  if (e.is_super_call) {
    // Stage-3 W3: super.<生命周期方法>(…) inside a lifecycle override
    // body -> CallSuper (invoke-super, non-virtual). Sema already
    // proved the method is one of the 13 lifecycle methods (TD-F-511);
    // the DEX backend resolves the target against the carrier's direct
    // superclass (NativeActivity -> Activity chain).
    if (e.object == nullptr) {
      error(e.range, "内部错误：super 调用缺少接收者");
      return IrValue{};
    }
    call.op = IrOp::CallSuper;
    call.symbol = e.name;
    IrValue receiver = lower_expr(*e.object, st);
    if (failed_) return IrValue{};
    check_null(st, receiver, e.range);
    call.operands.push_back(receiver);
  } else if (e.is_builtin) {
    call.op = IrOp::CallBuiltin;
    call.symbol = e.builtin_name;
    // D-INT-31：载体触发内置名记进 binding_refs_（见上）。
    if (is_carrier_trigger_builtin(e.builtin_name) &&
        !binding_ref_seen_.count(e.builtin_name)) {
      binding_ref_seen_.insert(e.builtin_name);
      binding_refs_.push_back(e.builtin_name);
    }
  } else if (e.is_binding) {
    // Stage-3 W4: a binding call keeps its receiver as operands[0]
    // (the native/DEX backends need it for the JNI / invoke call) and
    // the receiver type is prepended to the signature params (ir_verify
    // requires operands == params for CallBinding, unlike CallVirtual
    // which adds 1 for the receiver). Static binding calls have no
    // receiver (e.object == nullptr) and keep the plain form.
    call.op = IrOp::CallBinding;
    call.symbol = e.binding_id;
    if (!binding_ref_seen_.count(e.binding_id)) {
      binding_ref_seen_.insert(e.binding_id);
      binding_refs_.push_back(e.binding_id);
    }
    if (e.object != nullptr) {
      IrValue receiver = lower_expr(*e.object, st);
      if (failed_) return IrValue{};
      check_null(st, receiver, e.range);
      call.operands.push_back(receiver);
      call.signature.params.insert(call.signature.params.begin(),
                                   receiver.type);
    }
  } else if (e.is_static_call || e.callee == nullptr ||
             e.object == nullptr) {
    // Static call (or a call with no receiver, e.g. a free function).
    // D-55：callee->qualified_name 已是方法全名（含方法名），不可再
    // 拼 name（旧 `qualified_name + "." + name` 把方法名拼两遍，
    // `主窗口.取数()` 降为 `call 示例.主窗口.取数.取数`）；与热启动
    // 路径（lower_async_call）同款：owner_class + "." + e.name
    // （属性存取器的取/置形态同），无持有类时直接用 qualified_name。
    call.op = IrOp::Call;
    if (e.callee != nullptr && e.callee->owner_class != nullptr) {
      call.symbol = e.callee->owner_class->qualified_name + "." + e.name;
    } else {
      call.symbol =
          e.callee != nullptr ? e.callee->qualified_name : e.name;
    }
  } else {
    // Virtual call on a receiver.
    IrValue receiver = lower_expr(*e.object, st);
    if (failed_) return IrValue{};
    check_null(st, receiver, e.range);
    call.op = IrOp::CallVirtual;
    call.symbol = e.name;
    int slot = vtable_slot_for(e.object->type->qualified_name, e.name,
                               e.signature);
    if (slot < 0) {
      error(e.range, "方法 '" + e.name + "' 不在类 '" +
                         e.object->type->qualified_name + "' 的虚表中");
      return IrValue{};
    }
    call.slot = static_cast<uint32_t>(slot);
    call.operands.push_back(receiver);
  }
  for (size_t i = 0; i < e.args.size(); ++i) {
    IrValue v = lower_expr(*e.args[i], st);
    if (failed_) return IrValue{};
    if (i == 0 && !js_wrap_simple.empty()) {
      // Stage-3 W6 (see above): wrap the Tie bridge handle into the
      // DEX shadow instance. The binding signature's arg0 slot
      // (params[1], after the prepended receiver) now carries the
      // jobject (Ptr), not the declared Object type -- the backend
      // passes it to the JNI call as the object argument.
      IrType ptr_type;
      ptr_type.kind = IrTypeKind::Ptr;
      IrType text_type;
      text_type.kind = IrTypeKind::Text;
      IrInstruction wrap;
      wrap.op = IrOp::CallBuiltin;
      wrap.symbol = "td_js_interface_wrap";
      IrSignature wsig;
      wsig.name = "td_js_interface_wrap";
      wsig.return_type = ptr_type;
      wsig.params.push_back(v.type);
      wsig.params.push_back(text_type);
      wrap.signature = wsig;
      wrap.has_signature = true;
      wrap.result = new_temp(st, ptr_type, e.range);
      wrap.operands.push_back(v);
      wrap.operands.push_back(
          string_value(st, intern_string(js_wrap_simple), e.range));
      wrap.range = e.range;
      emit(st, wrap);
      call.operands.push_back(wrap.result);
      if (call.signature.params.size() > 1)
        call.signature.params[1] = ptr_type;
      else {
        error(e.range, "内部错误：addJavascriptInterface 绑定签名无参数"
                       "槽位（HIR 不一致）");
        return IrValue{};
      }
    } else {
      call.operands.push_back(v);
    }
  }
  IrValue out = call.result;
  emit(st, call);
  return out;
}

IrValue IrBuilder::lower_code_call(const HirStmt& stmt, FuncState& st) {
  const HirStmt::CodeCallData* data = stmt.code_call.get();
  if (data == nullptr) {
    error(stmt.range, "内部错误：@code 调用无数据（HIR 不一致）");
    return IrValue{};
  }
  // Lower arguments first (evaluation order: receiver, then args).
  std::vector<IrValue> args;
  for (const auto& arg : data->args) {
    IrValue v = lower_expr(*arg, st);
    if (failed_) return IrValue{};
    args.push_back(v);
  }
  IrType return_type = ir_type_from(data->result_type);
  bool is_void_ret = is_void(return_type);
  IrInstruction call;
  if (!is_void_ret) call.result = new_temp(st, return_type, stmt.range);
  call.range = stmt.range;
  if (!data->binding_id.empty()) {
    // Java side: a binding call.
    call.op = IrOp::CallBinding;
    call.symbol = data->binding_id;
    if (!binding_ref_seen_.count(data->binding_id)) {
      binding_ref_seen_.insert(data->binding_id);
      binding_refs_.push_back(data->binding_id);
    }
    // Stage-3 W4: an instance binding call keeps its receiver as
    // operands[0] (the native/DEX backends need it for the JNI /
    // invoke call) and the receiver type is prepended to the signature
    // params (ir_verify requires operands == params for CallBinding).
    // Static calls (class receiver) have no receiver operand. (The
    // receiver is a #ref — a plain load — so lowering it after the
    // args is side-effect free here; Java's receiver-first order only
    // matters for effectful receivers, which B-form cannot express.)
    IrSignature sig;
    sig.return_type = return_type;
    IrValue receiver;
    bool has_receiver = false;
    if (data->receiver_text == "#this" || data->receiver_text == "this" ||
        data->receiver_text == "本对象") {
      receiver = this_value(st, stmt.range);
      if (failed_) return IrValue{};
      has_receiver = true;
    } else if (data->receiver_symbol != nullptr) {
      const Symbol* rs = data->receiver_symbol;
      if (rs->kind == SymbolKind::LocalVar ||
          rs->kind == SymbolKind::Param) {
        uint32_t slot = lookup_slot(st, rs->name, stmt.range);
        if (failed_) return IrValue{};
        receiver = load_local(st, slot, ir_type_from(rs->type), stmt.range);
        has_receiver = true;
      } else if (rs->kind == SymbolKind::Field) {
        // D-INT-66: an Activity `this` field read (as a call
        // receiver) in a native function goes to the carrier.
        if (activity_field_redirectable(st, ir_type_from(rs->type))) {
          receiver = emit_carrier_field_get(st, rs->name,
                                            ir_type_from(rs->type),
                                            stmt.range);
          has_receiver = true;
        } else {
          IrValue object = this_value(st, stmt.range);
          if (failed_) return IrValue{};
          check_null(st, object, stmt.range);
          IrInstruction ld;
          ld.op = IrOp::LoadField;
          ld.result = new_temp(st, ir_type_from(rs->type), stmt.range);
          ld.operands.push_back(object);
          ld.field_name = rs->name;
          ld.class_name = st.fn->class_name;
          ld.range = stmt.range;
          receiver = ld.result;
          emit(st, ld);
          has_receiver = true;
        }
      }
      // Class/BindingClass receiver = static call: no receiver operand.
    }
    if (has_receiver) {
      check_null(st, receiver, stmt.range);
      sig.params.push_back(receiver.type);
      call.operands.push_back(receiver);
    }
    for (const IrValue& a : args) sig.params.push_back(a.type);
    sig.name = data->method_name;
    call.signature = sig;
    call.has_signature = true;
    for (const IrValue& a : args) call.operands.push_back(a);
  } else if (data->receiver_symbol != nullptr &&
             data->receiver_symbol->kind == SymbolKind::Class) {
    // Tiecode-side static call: Class.method(...).
    call.op = IrOp::Call;
    call.symbol = data->receiver_symbol->qualified_name + "." +
                  data->method_name;
    IrSignature sig;
    sig.return_type = return_type;
    sig.is_static = true;
    for (const IrValue& a : args) sig.params.push_back(a.type);
    sig.name = data->method_name;
    sig.qualified_name = call.symbol;
    call.signature = sig;
    call.has_signature = true;
    call.operands = args;
  } else {
    // Tiecode-side virtual call on the receiver (this or a local).
    IrValue receiver;
    std::string receiver_class;
    if (data->receiver_text == "本对象" ||
        data->receiver_text == "this") {
      receiver = this_value(st, stmt.range);
      receiver_class = st.fn->class_name;
    } else if (data->receiver_symbol != nullptr) {
      uint32_t slot = lookup_slot(st, data->receiver_symbol->name,
                                  stmt.range);
      if (failed_) return IrValue{};
      receiver_class = data->receiver_symbol->type != nullptr
                           ? data->receiver_symbol->type->qualified_name
                           : std::string("");
      IrType rt = ir_type_from(data->receiver_symbol->type);
      receiver = load_local(st, slot, rt, stmt.range);
    } else {
      error(stmt.range, "内部错误：@code 调用无接收者（HIR 不一致）");
      return IrValue{};
    }
    if (failed_) return IrValue{};
    check_null(st, receiver, stmt.range);
    call.op = IrOp::CallVirtual;
    call.symbol = data->method_name;
    // Match by name + arity (the @code fragment has no full signature).
    const IrClass* cls = find_class(receiver_class);
    call.slot = 0;
    if (cls != nullptr) {
      for (const IrMethodInfo& m : cls->methods) {
        if (m.is_static || m.name != data->method_name) continue;
        if (m.signature.params.size() == args.size()) {
          call.slot = m.vtable_slot;
          break;
        }
      }
    }
    IrSignature sig;
    sig.return_type = return_type;
    sig.has_this = true;
    sig.this_type = receiver.type;
    for (const IrValue& a : args) sig.params.push_back(a.type);
    sig.name = data->method_name;
    call.signature = sig;
    call.has_signature = true;
    call.operands.push_back(receiver);
    for (const IrValue& a : args) call.operands.push_back(a);
  }
  IrValue out = call.result;
  emit(st, call);
  if (!data->assign_target.empty() && !is_void_ret) {
    // Assignment form: `x = #code(...)` -- store the result.
    uint32_t slot = lookup_slot(st, data->assign_target, stmt.range);
    if (failed_) return IrValue{};
    store_local(st, slot, out, stmt.range);
  }
  return out;
}

void IrBuilder::lower_code_method_call(const HirStmt& stmt, FuncState& st) {
  const HirStmt::CodeMethodCallData* data = stmt.code_method_call.get();
  if (data == nullptr) {
    error(stmt.range, "内部错误：@code 合成方法调用无数据（HIR 不一致）");
    return;
  }
  // Lower arguments in order (evaluation order = parameter order).
  std::vector<IrValue> args;
  for (const auto& arg : data->args) {
    // D-INT-56: the Receiver argument of a $code call is the enclosing
    // `本对象`. When the enclosing class is an Activity, that value is
    // a native Tiecode struct pointer -- not a Java object -- and the
    // $code method must not receive it as its activity argument (the
    // framework constructor it feeds, e.g. TextToSpeech.<init>, takes
    // a Context; the first virtual call inside segfaults on the bad
    // object, tts-demo SIGSEGV). Hand the carrier Activity instance
    // instead: td_activity_jobject() returns the running Activity's
    // clazz (a legal Java object, also a Context). The CallBuiltin
    // result carries the enclosing class type so the CallCode operand
    // matches the $code signature's first parameter. Non-activity
    // classes keep the old behavior (their `this` is whatever the
    // $code method expects; substituting the Activity there would be
    // a type error).
    if (arg->kind == HirExpr::Kind::Local && arg->name == "本对象" &&
        class_is_activity(st.fn->class_name)) {
      IrType activity_type;
      activity_type.kind = IrTypeKind::Class;
      activity_type.qualified_name = st.fn->class_name;
      // B2-3: the enclosing activity class is a .t class (no DEX
      // form); the $code path remaps activity-chain classes by name,
      // and the carrier path holds the jobject opaquely as J.
      activity_type.has_dex_form = false;
      IrInstruction builtin;
      builtin.op = IrOp::CallBuiltin;
      builtin.symbol = "td_activity_jobject";
      IrSignature bsig;
      bsig.name = "td_activity_jobject";
      bsig.return_type = activity_type;
      builtin.signature = bsig;
      builtin.has_signature = true;
      builtin.result = new_temp(st, activity_type, arg->range);
      builtin.range = arg->range;
      emit(st, builtin);
      args.push_back(builtin.result);
      continue;
    }
    IrValue v = lower_expr(*arg, st);
    if (failed_) return;
    args.push_back(v);
  }
  IrSignature sig = ir_signature_from(data->signature);
  IrInstruction call;
  call.op = IrOp::CallCode;
  // symbol = "code<站号>:$code$<M>"（站号模块内顺序，供 .bss 缓存槽）。
  call.symbol = "code<" + std::to_string(next_code_site_++) + ">:" +
                data->method_name;
  // class_name = 持有类二进制名（斜杠分隔）。
  std::string binary = data->holder_name;
  std::replace(binary.begin(), binary.end(), '.', '/');
  call.class_name = binary;
  call.signature = sig;
  call.has_signature = true;
  call.range = stmt.range;
  // 原生 isel 降 CallCode 为 JNI 调用时需三串（点式持有类名、方法名、
  // 描述符）在 .rodata.str 中：此处 intern（isel 按内容在 string_table
  // 中查 id 再取偏移）。描述符无 DEX 形态（Task/Ptr 参数）时不 intern
  // ——那种 @code 块在 HIR 已因 TD-D-107 被拒，不会到此。
  intern_string(data->holder_name);
  intern_string(data->method_name);
  std::string descriptor = ir_signature_descriptor(sig);
  if (!descriptor.empty()) intern_string(descriptor);
  // 语句位：返回值丢弃（B 形态 `return code...` / `x = code...` 仍
  // 走 CodeCall，不走此处）。非 void 返回仍须占结果位（校验器要求
  // 非空调用有结果值；结果 temp 无人用，即丢弃）。
  if (!is_void(sig.return_type))
    call.result = new_temp(st, sig.return_type, stmt.range);
  call.operands = args;
  emit(st, call);
}

// ---------------------------------------------------------------------------
// Try-catch-finally lowering (stage-3 W2)
// ---------------------------------------------------------------------------

IrType IrBuilder::ir_type_from_descriptor(const std::string& desc) {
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

uint32_t IrBuilder::return_slot_for(FuncState& st,
                                    const SourceRange& range) {
  if (st.tries.empty()) return 0;
  if (is_void(st.ir->signature.return_type)) return 0;
  FuncState::TryEntry& entry = st.tries.back();
  if (entry.return_slot == 0) {
    std::string name = "__try_ret#" +
                       std::to_string(st.ir->locals.size());
    entry.return_slot =
        alloc_slot(st, name, st.ir->signature.return_type);
  }
  (void)range;
  return entry.return_slot;
}

void IrBuilder::run_finallys_for_exit(FuncState& st,
                                      const SourceRange& range,
                                      int loop_depth) {
  (void)range;  // finally blocks carry their own ranges
  // Innermost first, by index (not iterators): lowering a finally may
  // push/pop try entries for nested trys, which would invalidate an
  // iterator; indices are stable because nested trys balance their
  // push/pop. A finally is marked in `finallys_inlining` while it is
  // inlined, so an exit inside it does not re-run the same finally
  // (it still runs the outer ones). Stop when the block closes (a
  // finally returned or threw -- the pending exit is discarded).
  for (int i = static_cast<int>(st.tries.size()) - 1; i >= 0; --i) {
    if (failed_ || current_closed(st)) return;
    if (i >= static_cast<int>(st.tries.size())) continue;
    const HirStmt* fin = st.tries[static_cast<size_t>(i)].finally_stmt;
    if (loop_depth >= 0 &&
        st.tries[static_cast<size_t>(i)].loop_depth !=
            static_cast<size_t>(loop_depth))
      continue;
    if (fin == nullptr) continue;
    if (st.finallys_inlining.count(fin) != 0) continue;
    st.finallys_inlining.insert(fin);
    lower_block(*fin, st);
    st.finallys_inlining.erase(fin);
  }
}

void IrBuilder::lower_try_stmt(const HirStmt& stmt, FuncState& st) {
  const bool has_finally = stmt.finally_block != nullptr;
  const bool has_catches = !stmt.catches.empty();
  // A try with neither catches nor finally is just its body.
  if (!has_finally && !has_catches) {
    if (stmt.try_block != nullptr) lower_block(*stmt.try_block, st);
    return;
  }
  // Fresh block for the try body: the region starts here (the current
  // block may already hold earlier statements).
  uint32_t try_bb = new_block(st, stmt.range);
  fallthrough_to(st, try_bb, stmt.range);
  st.current_block = try_bb;
  uint32_t start_bb = try_bb;

  // Push the try entry: exits inside the body/catch bodies run the
  // finally through this entry (loop_depth recorded for break/continue).
  FuncState::TryEntry entry;
  entry.finally_stmt = stmt.finally_block.get();
  entry.loop_depth = st.loops.size();
  st.tries.push_back(entry);

  // Try body.
  if (stmt.try_block != nullptr) lower_block(*stmt.try_block, st);
  if (failed_) {
    st.tries.pop_back();
    return;
  }
  // Continuation block after the try (first block outside region 1).
  uint32_t after_bb = new_block(st, stmt.range);
  // Normal exit of the try body: run the finally inline, then join.
  if (!current_closed(st)) {
    if (has_finally) lower_block(*stmt.finally_block, st);
    fallthrough_to(st, after_bb, stmt.range);
  }
  if (failed_) {
    st.tries.pop_back();
    return;
  }

  // Catch handlers (in source order). Each handler block starts with
  // MoveException; the caught exception is stored into the catch
  // variable's slot, then the catch block runs in a scope where the
  // variable is bound. The catch bodies are covered by region 2 (when
  // a finally exists) with the catch-all handler.
  std::vector<IrTryHandler> typed_handlers;
  uint32_t first_catch_bb = 0;
  for (const auto& c : stmt.catches) {
    uint32_t handler_bb = new_block(st, stmt.range);
    if (first_catch_bb == 0) first_catch_bb = handler_bb;
    st.current_block = handler_bb;
    // The catch variable's static type: the single catch type, or
    // Throwable for a multi-catch (the common supertype; the first
    // type would be wrong when a later type is not its subtype).
    IrType catch_type;
    if (c.type_descs.size() == 1) {
      catch_type = ir_type_from_descriptor(c.type_descs[0]);
    } else {
      catch_type.kind = IrTypeKind::Class;
      catch_type.qualified_name = "java.lang.Throwable";
      // B2-3: java.lang.Throwable is a real DEX class.
      catch_type.has_dex_form = true;
    }
    IrInstruction mv;
    mv.op = IrOp::MoveException;
    mv.result = new_temp(st, catch_type, stmt.range);
    mv.range = stmt.range;
    IrValue caught = mv.result;
    emit(st, mv);
    // Catch variable slot (fresh per clause).
    uint32_t var_slot = 0;
    if (!c.var_name.empty()) {
      std::string slot_name = c.var_name + "#" +
                              std::to_string(st.ir->locals.size());
      var_slot = alloc_slot(st, slot_name, catch_type);
      store_local(st, var_slot, caught, stmt.range);
    }
    st.scopes.push_back({});
    if (var_slot != 0) st.scopes.back()[c.var_name] = var_slot;
    if (c.block != nullptr) lower_block(*c.block, st);
    st.scopes.pop_back();
    if (failed_) {
      st.tries.pop_back();
      return;
    }
    // Normal exit of the catch body: run the finally inline, then join.
    if (!current_closed(st)) {
      if (has_finally) lower_block(*stmt.finally_block, st);
      fallthrough_to(st, after_bb, stmt.range);
    }
    if (failed_) {
      st.tries.pop_back();
      return;
    }
    for (const std::string& desc : c.type_descs) {
      IrTryHandler h;
      h.type_desc = desc;
      h.handler_bb = handler_bb;
      typed_handlers.push_back(h);
    }
  }
  uint32_t catch_end_bb = st.next_block;

  // Catch-all handler (finally) for the exception path, shared by
  // region 1 (try body) and region 2 (catch bodies). MoveException ->
  // pending slot -> inline finally -> rethrow the pending exception.
  // The try entry is popped first, so a return/throw inside this
  // finally does not re-trigger the same finally.
  uint32_t finally_handler_bb = 0;
  if (has_finally) {
    st.tries.pop_back();
    finally_handler_bb = new_block(st, stmt.range);
    st.current_block = finally_handler_bb;
    IrType obj;
    obj.kind = IrTypeKind::Object;
    IrInstruction mv;
    mv.op = IrOp::MoveException;
    mv.result = new_temp(st, obj, stmt.range);
    mv.range = stmt.range;
    IrValue pending = mv.result;
    emit(st, mv);
    std::string slot_name = "__try_pending#" +
                            std::to_string(st.ir->locals.size());
    uint32_t pending_slot = alloc_slot(st, slot_name, obj);
    store_local(st, pending_slot, pending, stmt.range);
    lower_block(*stmt.finally_block, st);
    if (failed_) return;
    if (!current_closed(st)) {
      IrValue rethrow = load_local(st, pending_slot, obj, stmt.range);
      IrInstruction th;
      th.op = IrOp::Throw;
      th.range = stmt.range;
      th.operands.push_back(rethrow);
      emit(st, th);
    }
  } else {
    st.tries.pop_back();
  }

  // Record the regions (sorted by start_bb; the try-body region first).
  // The join block is the region-1 end in the normal case. When every
  // exit is closed (try body and all catch bodies end in return/throw),
  // no exit jumps to the join block: it is empty and unreachable, so
  // remove it (otherwise verify_ir flags it) and end region 1 at the
  // first handler block instead. The current block is then left on a
  // closed block, so the caller's dead-code check stops lowering
  // further statements in this list (they are unreachable).
  bool join_reachable = false;
  for (const auto& b : st.ir->blocks) {
    if (b.instructions.empty()) continue;
    const IrInstruction& term = b.instructions.back();
    if (term.op == IrOp::Jump && term.operands.size() == 1 &&
        term.operands[0].kind == IrValue::Kind::ConstInt &&
        static_cast<uint32_t>(term.operands[0].int_value) == after_bb)
      join_reachable = true;
  }
  uint32_t region1_end = after_bb;
  if (!join_reachable && block(st, after_bb).instructions.empty()) {
    region1_end = has_catches ? first_catch_bb : finally_handler_bb;
    auto& blocks = st.ir->blocks;
    blocks.erase(std::remove_if(blocks.begin(), blocks.end(),
                                [&](const IrBasicBlock& b) {
                                  return b.id == after_bb;
                                }),
                 blocks.end());
    // Leave the current block on a closed block (scan from the back
    // for one ending in a terminator).
    for (auto it = blocks.rbegin(); it != blocks.rend(); ++it) {
      if (!it->instructions.empty() &&
          ir_op_is_terminator(it->instructions.back().op)) {
        st.current_block = it->id;
        break;
      }
    }
  } else {
    st.current_block = after_bb;
  }
  if (has_catches || has_finally) {
    IrTryRegion region1;
    region1.start_bb = start_bb;
    region1.end_bb = region1_end;
    region1.handlers = typed_handlers;
    if (has_finally) {
      IrTryHandler all;
      all.type_desc = "";
      all.handler_bb = finally_handler_bb;
      region1.handlers.push_back(all);
    }
    st.ir->tries.push_back(region1);
  }
  if (has_finally && has_catches) {
    IrTryRegion region2;
    region2.start_bb = first_catch_bb;
    region2.end_bb = catch_end_bb;
    IrTryHandler all;
    all.type_desc = "";
    all.handler_bb = finally_handler_bb;
    region2.handlers.push_back(all);
    st.ir->tries.push_back(region2);
  }
}

}  // namespace tiedirect
