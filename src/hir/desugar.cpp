// desugar.cpp -- Desugaring rules.
#include "desugar.h"

#include <algorithm>
#include <cctype>
#include <unordered_set>
#include <utility>

#include "common/lifecycle_table.h"
#include "sema/ast_util.h"

namespace tiedirect {

namespace {
std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}
// Split a comma-separated argument list at depth 0 (no nested calls in
// the B subset beyond one level of parens).
std::vector<std::string> split_args(const std::string& s) {
  std::vector<std::string> out;
  std::string cur;
  int depth = 0;
  for (char c : s) {
    if (c == '(') ++depth;
    if (c == ')') --depth;
    if (c == ',' && depth == 0) {
      out.push_back(trim(cur));
      cur.clear();
    } else {
      cur += c;
    }
  }
  if (!trim(cur).empty() || !out.empty()) out.push_back(trim(cur));
  return out;
}
}  // namespace

const Type* Desugar::subst_type(const Type* t, const LowerCtx& ctx) const {
  if (t == nullptr) return nullptr;
  if (ctx.subst.empty()) return t;
  if (t->kind == TypeKind::Class && t->generic_args.empty()) {
    auto it = ctx.subst.find(t->qualified_name);
    if (it != ctx.subst.end()) {
      const Type* arg = it->second;
      return t->nullable ? interner_.nullable_of(arg) : arg;
    }
    return t;
  }
  if (t->kind == TypeKind::Class && !t->generic_args.empty()) {
    std::vector<const Type*> args;
    for (const Type* a : t->generic_args) args.push_back(subst_type(a, ctx));
    return interner_.generic_instance(t->generic_name, args,
                                      t->qualified_name);
  }
  if (t->kind == TypeKind::Array)
    return interner_.array_of(subst_type(t->element, ctx));
  if (t->kind == TypeKind::Task)
    return interner_.task_of(subst_type(t->element, ctx));
  if (t->nullable) {
    const Type* base = subst_type(t->non_nullable(interner_), ctx);
    if (base == t->non_nullable(interner_)) return t;
    return interner_.nullable_of(base);
  }
  return t;
}

std::string Desugar::getter_name(const Symbol* accessor) {
  if (accessor == nullptr) return "";
  if (accessor->kind == SymbolKind::PropertyRead) return "取" + accessor->name;
  return accessor->name;  // @属性读 method already named 取<属性名>
}

std::string Desugar::setter_name(const Symbol* accessor) {
  if (accessor == nullptr) return "";
  if (accessor->kind == SymbolKind::PropertyWrite)
    return "置" + accessor->name;
  return accessor->name;  // @属性写 method already named 置<属性名>
}

std::unique_ptr<HirExpr> Desugar::property_read(
    const FieldAccessExpr& ast_expr, std::unique_ptr<HirExpr> object,
    const LowerCtx& ctx) {
  auto call = std::make_unique<HirExpr>();
  call->kind = HirExpr::Kind::Call;
  call->range = ast_expr.range;
  call->type = expr_type(&ast_expr);
  const Symbol* accessor = field_accessor(&ast_expr);
  call->name = getter_name(accessor);
  call->object = std::move(object);
  call->callee = accessor;
  if (accessor != nullptr) {
    call->signature = accessor->signature;
    call->is_virtual = !accessor->is_static;
    call->is_static_call = accessor->is_static;
  }
  (void)ctx;
  return call;
}

std::unique_ptr<HirStmt> Desugar::property_write(
    const FieldAccessExpr& ast_expr, std::unique_ptr<HirExpr> object,
    std::unique_ptr<HirExpr> value, const LowerCtx& ctx) {
  auto call = std::make_unique<HirExpr>();
  call->kind = HirExpr::Kind::Call;
  call->range = ast_expr.range;
  call->type = interner_.void_type();
  const Symbol* accessor = field_accessor(&ast_expr);
  call->name = setter_name(accessor);
  call->object = std::move(object);
  call->callee = accessor;
  if (accessor != nullptr) {
    call->signature = accessor->signature;
    call->is_virtual = !accessor->is_static;
    call->is_static_call = accessor->is_static;
  }
  call->args.push_back(std::move(value));
  auto stmt = std::make_unique<HirStmt>();
  stmt->kind = HirStmt::Kind::ExprStmt;
  stmt->range = ast_expr.range;
  stmt->expr = std::move(call);
  (void)ctx;
  return stmt;
}

std::unique_ptr<HirStmt> Desugar::desugar_loop(
    const LoopStmt& loop, const LowerExprFn& lower_expr,
    const LowerStmtFn& lower_stmt, const LowerCtx& ctx) {
  auto out = std::make_unique<HirStmt>();
  out->kind = HirStmt::Kind::Loop;
  out->range = loop.range;
  switch (loop.kind) {
    case LoopKind::Count: {
      out->loop_kind = HirStmt::LoopKind::Count;
      out->loop_var = loop.var_name;
      if (loop.start != nullptr)
        out->loop_start = lower_expr(loop.start, ctx);
      else {
        auto zero = std::make_unique<HirExpr>();
        zero->kind = HirExpr::Kind::IntLit;
        zero->int_value = 0;
        zero->type = interner_.int32_type();
        zero->range = loop.range;
        out->loop_start = std::move(zero);
      }
      if (loop.end != nullptr)
        out->loop_end = lower_expr(loop.end, ctx);
      if (loop.step != nullptr)
        out->loop_step = lower_expr(loop.step, ctx);
      else {
        auto one = std::make_unique<HirExpr>();
        one->kind = HirExpr::Kind::IntLit;
        one->int_value = 1;
        one->type = interner_.int32_type();
        one->range = loop.range;
        out->loop_step = std::move(one);
      }
      break;
    }
    case LoopKind::Iter: {
      out->loop_kind = HirStmt::LoopKind::Iter;
      if (loop.source != nullptr)
        out->loop_source = lower_expr(loop.source, ctx);
      out->loop_item = loop.item_name;
      break;
    }
    case LoopKind::KeyValue: {
      // KeyValue rides on Iter with key/value extraction (§3.8 #4):
      // the IR builder lowers it to the iterator protocol
      // (迭代器() / 有下一个() / 下一个()).
      out->loop_kind = HirStmt::LoopKind::Iter;
      out->loop_is_key_value = true;
      if (loop.source != nullptr) {
        out->loop_source = lower_expr(loop.source, ctx);
        // Key/value types come from the map's generic arguments.
        const Type* src_type = expr_type(loop.source);
        if (src_type != nullptr && src_type->generic_args.size() >= 2) {
          out->loop_key_type = src_type->generic_args[0];
          out->loop_value_type = src_type->generic_args[1];
        }
      }
      out->loop_key = loop.key_name;
      out->loop_value = loop.value_name;
      break;
    }
    case LoopKind::Cond: {
      out->loop_kind = HirStmt::LoopKind::Cond;
      if (loop.cond != nullptr)
        out->loop_cond = lower_expr(loop.cond, ctx);
      break;
    }
  }
  if (loop.body != nullptr)
    out->loop_body = lower_stmt(loop.body, ctx);
  return out;
}

std::unique_ptr<HirExpr> Desugar::desugar_create(
    const CreateExpr& create_expr, const Symbol* class_sym,
    const std::vector<const VarDecl*>& field_decls,
    const LowerExprFn& lower_expr, const LowerCtx& ctx) {
  // Seq{ alloc; field-init stores...; [__td_init call] }.
  auto seq = std::make_unique<HirExpr>();
  seq->kind = HirExpr::Kind::Seq;
  seq->range = create_expr.range;
  seq->type = expr_type(&create_expr);

  // The allocated object lives in a synthetic local `__obj` (unique per
  // create site by range; the IR builder renames it to a fresh slot).
  auto alloc = std::make_unique<HirExpr>();
  alloc->kind = HirExpr::Kind::Create;
  alloc->range = create_expr.range;
  alloc->type = expr_type(&create_expr);
  alloc->target_type = expr_type(&create_expr);

  auto obj_ref = std::make_unique<HirExpr>();
  obj_ref->kind = HirExpr::Kind::Local;
  obj_ref->name = "__obj";
  obj_ref->range = create_expr.range;
  obj_ref->type = expr_type(&create_expr);

  // First statement: __obj = alloc.
  auto alloc_stmt = std::make_unique<HirStmt>();
  alloc_stmt->kind = HirStmt::Kind::VarDecl;
  alloc_stmt->range = create_expr.range;
  alloc_stmt->name = "__obj";
  alloc_stmt->declared_type = expr_type(&create_expr);
  alloc_stmt->init = std::move(alloc);
  seq->seq_stmts.push_back(std::move(alloc_stmt));

  // Field initialisers, in declaration order (§3.8 #5).
  for (const VarDecl* f : field_decls) {
    if (f == nullptr || f->init == nullptr)
      continue;  // zero value: no instruction
    auto store = std::make_unique<HirStmt>();
    store->kind = HirStmt::Kind::StoreField;
    store->range = f->init->range;
    auto obj = std::make_unique<HirExpr>();
    obj->kind = HirExpr::Kind::Local;
    obj->name = "__obj";
    obj->range = f->init->range;
    obj->type = expr_type(&create_expr);
    store->target = std::move(obj);
    store->name = f->name;
    store->expr = lower_expr(f->init, ctx);
    seq->seq_stmts.push_back(std::move(store));
  }
  (void)class_sym;

  // The sequence yields the object.
  seq->value = std::move(obj_ref);
  return seq;
}

std::unique_ptr<HirFunction> Desugar::desugar_event_block(
    const EventBlockDecl& eb, const ClassDecl& cls,
    const LowerStmtFn& lower_stmt, const LowerExprFn& lower_expr,
    const LowerCtx& ctx) {
  auto fn = std::make_unique<HirFunction>();
  fn->qualified_name = eb.handler_qualified_name.empty()
                           ? cls.qualified_name + "." + eb.event_name
                           : eb.handler_qualified_name;
  fn->class_name = cls.qualified_name;
  fn->is_event_handler = true;
  fn->range = eb.range;
  // Handlers are instance methods: `本对象` is param_names[0] (the
  // signature's params are the event's own parameters; HirBuilder sets
  // has_this just after this returns).
  fn->param_names.push_back("本对象");
  // Parameters: the event parameters, in order.
  for (const Param& p : eb.params) {
    fn->param_names.push_back(p.name);
    ParamSig ps;
    ps.name = p.name;
    // Type is filled by HirBuilder from the definition-event signature.
    ps.type = nullptr;
    fn->signature.params.push_back(ps);
  }
  // First parameter is the event target object (the `this` of the
  // subscriber is implicit in the handler's own class context).
  (void)lower_expr;
  if (eb.body != nullptr) {
    LowerCtx body_ctx = ctx;
    auto body = lower_stmt(eb.body, body_ctx);
    if (body != nullptr) {
      if (body->kind == HirStmt::Kind::Block) {
        for (auto& s : body->stmts) fn->body.push_back(std::move(s));
      } else {
        fn->body.push_back(std::move(body));
      }
    }
  }
  return fn;
}

std::vector<std::unique_ptr<HirStmt>> Desugar::desugar_component_config(
    const VarDecl& field, const Type* field_type, const Symbol* comp_class,
    const Symbol* parent_class, const LowerExprFn& lower_expr,
    bool is_window_class, const LowerCtx& ctx) {
  (void)ctx;  // component config needs no lowering context beyond the
              // field type / class symbols passed in.
  std::vector<std::unique_ptr<HirStmt>> out;
  const Annotation* cfg = find_annotation(field.annotations, "组件配置");
  if (cfg == nullptr) return out;

  auto range = field.range;
  // 1. Create the component and store it into the field.
  auto create = std::make_unique<HirExpr>();
  create->kind = HirExpr::Kind::Create;
  create->range = range;
  create->type = field_type;
  create->target_type = field_type;
  // The field assignment `this.<field> = <create>` is emitted as a
  // VarDecl-style store: HIR uses Assign with a FieldRead target.
  auto field_target = std::make_unique<HirExpr>();
  field_target->kind = HirExpr::Kind::FieldRead;
  field_target->name = field.name;
  field_target->range = range;
  auto this_ref = std::make_unique<HirExpr>();
  this_ref->kind = HirExpr::Kind::Local;
  this_ref->name = "本对象";
  this_ref->range = range;
  field_target->object = std::move(this_ref);

  auto assign = std::make_unique<HirStmt>();
  assign->kind = HirStmt::Kind::Assign;
  assign->range = range;
  assign->target = std::move(field_target);
  assign->expr = std::move(create);
  out.push_back(std::move(assign));

  // 2. Config entries, in source order (§3.8 #3).
  std::string parent_field;
  for (const std::string& arg : annotation_args_texts(*cfg)) {
    size_t eq = arg.find('=');
    std::string key = trim(eq == std::string::npos ? arg : arg.substr(0, eq));
    if (key == "父布局") {
      parent_field = eq == std::string::npos ? "" : trim(arg.substr(eq + 1));
      continue;
    }
    std::string value_text =
        eq == std::string::npos ? "" : trim(arg.substr(eq + 1));
    // Value: integer literal, string literal, or identifier.
    std::unique_ptr<HirExpr> value;
    if (value_text.size() >= 2 && value_text.front() == '"' &&
        value_text.back() == '"') {
      value = std::make_unique<HirExpr>();
      value->kind = HirExpr::Kind::StringLit;
      value->string_value = value_text.substr(1, value_text.size() - 2);
      value->string_id = module_.intern_string(value->string_value);
      value->type = interner_.text_type();
      value->range = range;
    } else if (!value_text.empty() &&
               (std::isdigit(static_cast<unsigned char>(value_text[0])) ||
                value_text[0] == '-')) {
      value = std::make_unique<HirExpr>();
      value->kind = HirExpr::Kind::IntLit;
      value->int_value = std::stoll(value_text);
      value->type = interner_.int32_type();
      value->range = range;
    } else {
      value = std::make_unique<HirExpr>();
      value->kind = HirExpr::Kind::Local;
      value->name = value_text;
      value->range = range;
    }
    auto comp_ref = std::make_unique<HirExpr>();
    comp_ref->kind = HirExpr::Kind::FieldRead;
    comp_ref->name = field.name;
    comp_ref->range = range;
    auto this2 = std::make_unique<HirExpr>();
    this2->kind = HirExpr::Kind::Local;
    this2->name = "本对象";
    this2->range = range;
    comp_ref->object = std::move(this2);

    if (!key.empty() && key.front() == '$') {
      // Parent-layout attribute: call 置<attr> on the parent layout.
      std::string attr = key.substr(1);
      auto call = std::make_unique<HirExpr>();
      call->kind = HirExpr::Kind::Call;
      call->range = range;
      call->name = "置" + attr;
      call->type = interner_.void_type();
      auto parent_ref = std::make_unique<HirExpr>();
      parent_ref->kind = HirExpr::Kind::FieldRead;
      parent_ref->name = parent_field;
      parent_ref->range = range;
      auto this3 = std::make_unique<HirExpr>();
      this3->kind = HirExpr::Kind::Local;
      this3->name = "本对象";
      this3->range = range;
      parent_ref->object = std::move(this3);
      call->object = std::move(parent_ref);
      call->is_virtual = true;
      call->args.push_back(std::move(value));
      auto stmt = std::make_unique<HirStmt>();
      stmt->kind = HirStmt::Kind::ExprStmt;
      stmt->range = range;
      stmt->expr = std::move(call);
      out.push_back(std::move(stmt));
      continue;
    }
    // Plain key: field store when the component has the field, else a
    // 置<key> setter call (validated by Sema).
    bool is_field = false;
    if (comp_class != nullptr)
      is_field = table_.lookup_field(comp_class, key) != nullptr;
    if (is_field) {
      auto store = std::make_unique<HirStmt>();
      store->kind = HirStmt::Kind::StoreField;
      store->range = range;
      store->target = std::move(comp_ref);
      store->name = key;
      store->expr = std::move(value);
      out.push_back(std::move(store));
    } else {
      auto call = std::make_unique<HirExpr>();
      call->kind = HirExpr::Kind::Call;
      call->range = range;
      call->name = "置" + key;
      call->type = interner_.void_type();
      call->object = std::move(comp_ref);
      call->is_virtual = true;
      call->args.push_back(std::move(value));
      auto stmt = std::make_unique<HirStmt>();
      stmt->kind = HirStmt::Kind::ExprStmt;
      stmt->range = range;
      stmt->expr = std::move(call);
      out.push_back(std::move(stmt));
    }
  }
  (void)parent_class;
  (void)lower_expr;

  // 3. Attach to the parent layout, or to the window as root layout.
  if (!parent_field.empty()) {
    auto call = std::make_unique<HirExpr>();
    call->kind = HirExpr::Kind::Call;
    call->range = range;
    call->name = "添加子组件";
    call->type = interner_.void_type();
    auto parent_ref = std::make_unique<HirExpr>();
    parent_ref->kind = HirExpr::Kind::FieldRead;
    parent_ref->name = parent_field;
    parent_ref->range = range;
    auto this4 = std::make_unique<HirExpr>();
    this4->kind = HirExpr::Kind::Local;
    this4->name = "本对象";
    this4->range = range;
    parent_ref->object = std::move(this4);
    call->object = std::move(parent_ref);
    call->is_virtual = true;
    auto comp_arg = std::make_unique<HirExpr>();
    comp_arg->kind = HirExpr::Kind::FieldRead;
    comp_arg->name = field.name;
    comp_arg->range = range;
    auto this5 = std::make_unique<HirExpr>();
    this5->kind = HirExpr::Kind::Local;
    this5->name = "本对象";
    this5->range = range;
    comp_arg->object = std::move(this5);
    call->args.push_back(std::move(comp_arg));
    auto stmt = std::make_unique<HirStmt>();
    stmt->kind = HirStmt::Kind::ExprStmt;
    stmt->range = range;
    stmt->expr = std::move(call);
    out.push_back(std::move(stmt));
  } else if (is_window_class) {
    // Root layout: window.置窗口布局(component) (§3.8 #3).
    auto call = std::make_unique<HirExpr>();
    call->kind = HirExpr::Kind::Call;
    call->range = range;
    call->name = "置窗口布局";
    call->type = interner_.void_type();
    auto this_ref = std::make_unique<HirExpr>();
    this_ref->kind = HirExpr::Kind::Local;
    this_ref->name = "本对象";
    this_ref->range = range;
    call->object = std::move(this_ref);
    call->is_virtual = true;
    auto comp_arg = std::make_unique<HirExpr>();
    comp_arg->kind = HirExpr::Kind::FieldRead;
    comp_arg->name = field.name;
    comp_arg->range = range;
    auto this5 = std::make_unique<HirExpr>();
    this5->kind = HirExpr::Kind::Local;
    this5->name = "本对象";
    this5->range = range;
    comp_arg->object = std::move(this5);
    call->args.push_back(std::move(comp_arg));
    auto stmt = std::make_unique<HirStmt>();
    stmt->kind = HirStmt::Kind::ExprStmt;
    stmt->range = range;
    stmt->expr = std::move(call);
    out.push_back(std::move(stmt));
  }
  // Otherwise the component stays unparented (no attach call).
  return out;
}

std::unique_ptr<HirExpr> Desugar::desugar_string(const StringLiteral& e) {
  auto out = std::make_unique<HirExpr>();
  out->kind = HirExpr::Kind::StringLit;
  out->range = e.range;
  out->string_value = e.value;
  out->string_id = module_.intern_string(e.value);
  out->type = interner_.text_type();
  return out;
}

std::unique_ptr<HirExpr> Desugar::desugar_array(
    const ArrayLiteralExpr& e,
    const std::vector<const Type*>& /*elem_types*/) {
  auto out = std::make_unique<HirExpr>();
  out->kind = HirExpr::Kind::ArrayCtor;
  out->range = e.range;
  out->type = expr_type(&e);
  return out;
}

bool Desugar::parse_call_fragment(const std::string& text,
                                  std::string& receiver, std::string& method,
                                  std::vector<std::string>& arg_texts) {
  std::string t = trim(text);
  // Strip a trailing ';'.
  if (!t.empty() && t.back() == ';') t = trim(t.substr(0, t.size() - 1));
  size_t open = t.find('(');
  size_t close = t.rfind(')');
  if (open == std::string::npos || close == std::string::npos ||
      close < open)
    return false;
  std::string head = trim(t.substr(0, open));
  std::string arg_str = t.substr(open + 1, close - open - 1);
  arg_texts = split_args(arg_str);
  size_t dot = head.rfind('.');
  if (dot == std::string::npos) {
    receiver = "";
    method = head;
  } else {
    receiver = trim(head.substr(0, dot));
    method = trim(head.substr(dot + 1));
  }
  if (method.empty()) return false;
  return true;
}

std::unique_ptr<HirExpr> Desugar::desugar_code_ref(const CodeRef& ref,
                                                   const LowerCtx& ctx) {
  return lower_code_ref(ref, ctx);
}

std::unique_ptr<HirExpr> Desugar::lower_code_ref(const CodeRef& ref,
                                                 const LowerCtx& ctx) {
  auto out = std::make_unique<HirExpr>();
  out->range = ref.range;
  out->type = code_ref_type(ref);
  out->code_ref = &ref;
  // @code 合成方法参数（第 3 段 W4）：抽取期已把该引用点编为参数，
  // 体内读参数（同时覆盖匿名类捕获在创建点求值的路径——捕获值经此
  // 折为参数读）。#cls/#ncls 参数的类型是 java.lang.Class（类对象），
  // 不是目标类本身。
  auto param_it = ctx.code_param_for_ref.find(&ref);
  if (param_it != ctx.code_param_for_ref.end()) {
    out->kind = HirExpr::Kind::Local;
    out->name = param_it->second;
    if (ref.kind == CodeRefKind::Class ||
        ref.kind == CodeRefKind::NativeClass) {
      // B2-3: java.lang.Class is a real DEX class.
      out->type = interner_.class_type("java.lang.Class", true);
    }
    return out;
  }
  if (ref.kind == CodeRefKind::Sys) {
    // #sys<...> folded to a constant.
    if (code_ref_type(ref) == interner_.int32_type()) {
      out->kind = HirExpr::Kind::IntLit;
      out->int_value = std::stoll(ref.const_value);
    } else {
      out->kind = HirExpr::Kind::StringLit;
      out->string_value = ref.const_value;
      out->string_id = module_.intern_string(ref.const_value);
    }
    return out;
  }
  if (ref.kind == CodeRefKind::Error) {
    // #错误<码>: folded to the mapped error code constant by Sema
    // (const_value). #错误<信息>: a binding call to
    // Throwable.getMessage() on the catch variable (LowerCtx carries
    // the catch variable name + type; set while lowering catch blocks).
    if (!ref.const_value.empty()) {
      out->kind = HirExpr::Kind::IntLit;
      out->int_value = std::stoll(ref.const_value);
      out->type = interner_.int32_type();
      return out;
    }
    if (!ref.binding_id.empty() && !ctx.java_catch_var.empty()) {
      auto recv = std::make_unique<HirExpr>();
      recv->kind = HirExpr::Kind::Local;
      recv->name = ctx.java_catch_var;
      recv->range = ref.range;
      recv->type = ctx.java_catch_type;
      out->kind = HirExpr::Kind::Call;
      out->name = "getMessage";
      out->is_binding = true;
      out->binding_id = ref.binding_id;
      out->object = std::move(recv);
      out->type = interner_.text_type();
      FunctionSignature sig;
      sig.name = "getMessage";
      sig.return_type = interner_.text_type();
      out->signature = sig;
      return out;
    }
    diags_.error("TD-I-102",
                 "#错误 脱糖失败（须在 catch 块内使用，Sema 应已报错）",
                 ref.range, ctx.file_path);
    return nullptr;
  }
  if (ref.kind == CodeRefKind::This) {
    out->kind = HirExpr::Kind::Local;
    out->name = "本对象";
    return out;
  }
  if (ref.kind == CodeRefKind::Name) {
    const Symbol* s = code_ref_symbol(ref);
    if (s != nullptr &&
        (s->kind == SymbolKind::LocalVar || s->kind == SymbolKind::Param)) {
      out->kind = HirExpr::Kind::Local;
      out->name = s->name;
      return out;
    }
    if (s != nullptr && s->kind == SymbolKind::Field) {
      out->kind = HirExpr::Kind::FieldRead;
      out->name = s->name;
      auto this_ref = std::make_unique<HirExpr>();
      this_ref->kind = HirExpr::Kind::Local;
      this_ref->name = "本对象";
      this_ref->range = ref.range;
      this_ref->type =
          ctx.cls != nullptr ? ctx.cls->type : nullptr;
      out->object = std::move(this_ref);
      return out;
    }
    if (s != nullptr && s->kind == SymbolKind::Class) {
      out->kind = HirExpr::Kind::Local;
      out->name = s->qualified_name;  // class reference marker
      return out;
    }
  }
  // Class / Member / Expr / Get / Set: keep as a CodeRefValue; the IR
  // builder maps it from the resolved symbol / binding id.
  out->kind = HirExpr::Kind::CodeRefValue;
  return out;
}

std::unique_ptr<HirStmt> Desugar::desugar_code(const CodeStmt& code,
                                               const LowerCtx& ctx) {
  std::string text = code.fragment.text;
  if (code.form == CodeForm::ReturnCall) {
    size_t pos = text.find_first_not_of(" \t");
    if (pos != std::string::npos && text.compare(pos, 6, "return") == 0)
      text = text.substr(pos + 6);
  }
  std::string receiver, method;
  std::vector<std::string> arg_texts;
  std::string form_text = text;
  std::string assign_target;
  if (code.form == CodeForm::Assign) {
    // `lhs = rhs`: the rhs must be a single call; keep the lhs so the IR
    // builder can store the call result there.
    size_t eq = form_text.find('=');
    if (eq == std::string::npos) {
      diags_.error("TD-I-102", "@code 赋值形态缺少 =（脱糖失败）",
                   code.range, ctx.file_path);
      return nullptr;
    }
    assign_target = trim(form_text.substr(0, eq));
    form_text = trim(form_text.substr(eq + 1));
  }
  if (!parse_call_fragment(form_text, receiver, method, arg_texts)) {
    diags_.error("TD-I-102",
                 "@code 片段不是单个调用表达式（脱糖失败）", code.range,
                 ctx.file_path);
    return nullptr;
  }
  // 第 3 段 W4：join_token_text 在 token 间插空格，#引用点文本成
  // `# this` / `# 标题`，而 ref 的 key 无空格（`#this` / `#标题`）；
  // 比对前须去掉 `#` 后紧跟的空格。只处理 #引用文本（字符串字面量
  // 实参不动，避免改字面量内容）。
  auto dehash_space = [](const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
      if (s[i] == '#' && i + 1 < s.size() &&
          (s[i + 1] == ' ' || s[i + 1] == '\t')) {
        out.push_back('#');
        ++i;
        while (i + 1 < s.size() &&
               (s[i + 1] == ' ' || s[i + 1] == '\t'))
          ++i;
        continue;
      }
      out.push_back(s[i]);
    }
    return out;
  };
  receiver = dehash_space(receiver);
  assign_target = dehash_space(assign_target);
  auto data = std::make_unique<HirStmt::CodeCallData>();
  data->form = code.form;
  data->method_name = method;
  data->receiver_text = receiver;
  data->assign_target = assign_target;
  // Receiver: match the fragment's receiver text against the refs.
  for (const CodeRef& ref : code.fragment.refs) {
    if ((ref.kind == CodeRefKind::This && receiver == "#this") ||
        (ref.kind == CodeRefKind::Name && receiver == "#" + ref.text)) {
      data->receiver_symbol = code_ref_symbol(ref);
      if (!ref.binding_id.empty()) data->binding_id = ref.binding_id;
    }
  }
  // Arguments: each arg text is either a #ref or a literal.
  for (const std::string& a_raw : arg_texts) {
    std::string a = a_raw;
    if (a.empty()) continue;
    if (a.front() == '#') {
      a = dehash_space(a);
      bool matched = false;
      for (const CodeRef& ref : code.fragment.refs) {
        std::string key = "#" + ref.text;
        if (ref.kind == CodeRefKind::This) key = "#this";
        if (a == key || a.rfind(key, 0) == 0) {
          data->args.push_back(lower_code_ref(ref, ctx));
          matched = true;
          break;
        }
      }
      if (!matched) {
        diags_.error("TD-I-102",
                     "@code 参数“" + a + "”无对应的 # 引用点", code.range,
                     ctx.file_path);
        return nullptr;
      }
    } else if (a.size() >= 2 && a.front() == '"' && a.back() == '"') {
      auto lit = std::make_unique<HirExpr>();
      lit->kind = HirExpr::Kind::StringLit;
      lit->string_value = a.substr(1, a.size() - 2);
      lit->string_id = module_.intern_string(lit->string_value);
      lit->type = interner_.text_type();
      lit->range = code.range;
      data->args.push_back(std::move(lit));
    } else {
      // Numeric literal or bare name.
      auto lit = std::make_unique<HirExpr>();
      bool numeric = !a.empty() &&
                     (std::isdigit(static_cast<unsigned char>(a[0])) ||
                      a[0] == '-');
      if (numeric) {
        lit->kind = HirExpr::Kind::IntLit;
        lit->int_value = std::stoll(a);
        lit->type = interner_.int32_type();
      } else {
        lit->kind = HirExpr::Kind::Local;
        lit->name = a;
      }
      lit->range = code.range;
      data->args.push_back(std::move(lit));
    }
  }
  // Binding lookup for the call itself: walk the superclass chain from
  // the receiver class (a Tiecode class may inherit the method from a
  // Java superclass, e.g. 代码演示 extends Activity, setTitle on Activity).
  if (data->binding_id.empty() && data->receiver_symbol != nullptr) {
    const Symbol* recv_cls = data->receiver_symbol;
    if (recv_cls->kind == SymbolKind::Class) {
      data->binding_id = find_binding_method_on_chain(recv_cls, method);
    }
  }
  if (data->binding_id.empty() && ctx.cls != nullptr) {
    // #this receiver: the enclosing class may inherit the method from a
    // Java superclass.
    data->binding_id = find_binding_method_on_chain(ctx.cls, method);
  }
  auto stmt = std::make_unique<HirStmt>();
  stmt->kind = HirStmt::Kind::CodeCall;
  stmt->range = code.range;
  stmt->code_call = std::move(data);
  return stmt;
}

// ---------------------------------------------------------------------------
// @code Java 子集脱糖（第 3 段 W2）
// ---------------------------------------------------------------------------

namespace {
// Java primitive type name -> Tiecode type (mirrors sema's mapping:
// byte/short/char have no dedicated Tiecode form; byte takes u8,
// short/char take i32; String takes text).
const Type* java_primitive_type(const std::string& name,
                                TypeInterner& interner) {
  if (name == "boolean") return interner.bool_type();
  if (name == "byte") return interner.uint8_type();
  if (name == "short" || name == "char" || name == "int")
    return interner.int32_type();
  if (name == "long") return interner.int64_type();
  if (name == "float") return interner.float32_type();
  if (name == "double") return interner.float64_type();
  if (name == "void") return interner.void_type();
  if (name == "String") return interner.text_type();
  return nullptr;
}
// Unique synthetic local name per source site (ternary / do-while temps):
// nested sites get different names, so the IR's per-declaration fresh
// slot never collides (unlike the fixed "__obj" of desugar_create).
std::string synth_name(const char* base, const SourceRange& range) {
  return std::string("__") + base + "_" +
         std::to_string(range.begin.line) + "_" +
         std::to_string(range.begin.column);
}
}  // namespace

const Type* Desugar::java_type_from_name(const std::string& name) {
  if (const Type* prim = java_primitive_type(name, interner_)) return prim;
  if (const ClassRecord* rec = resolve_java_class(name)) {
    std::string dotted = rec->binary_name;
    std::replace(dotted.begin(), dotted.end(), '/', '.');
    // B2-3: a class resolved through the binding table is a real Java
    // class with a DEX class_def.
    return interner_.class_type(dotted, true);
  }
  if (const Symbol* cls = table_.lookup_class(name)) return cls->type;
  return nullptr;
}

const Type* Desugar::java_type_from_ref(const TypeRef* ref) {
  if (ref == nullptr) return nullptr;
  if (ref->array_element != nullptr) {
    const Type* elem = java_type_from_ref(ref->array_element);
    if (elem == nullptr) return nullptr;
    return interner_.array_of(elem);
  }
  if (ref->is_empty) return interner_.void_type();
  return java_type_from_name(ref->name);
}

const ClassRecord* Desugar::resolve_java_class(const std::string& name) {
  std::string slashed = name;
  std::replace(slashed.begin(), slashed.end(), '.', '/');
  if (const ClassRecord* rec = bindings_.find_class(slashed)) return rec;
  // D-INT-94：嵌套类点号拼写（`android.view.View.OnApplyWindowInsets
  // Listener` → `android/view/View$OnApplyWindowInsetsListener`）。
  // 逐段试 `$`：末段、末两段……首个命中的即取（与 Sema 的类名链
  // 试解同款，避免短名扫描在重名时误取）。
  std::vector<size_t> dots;
  for (size_t i = 0; i < name.size(); ++i)
    if (name[i] == '.') dots.push_back(i);
  for (size_t k = 1; k <= dots.size(); ++k) {
    std::string cand = name;
    for (size_t j = 0; j < dots.size(); ++j)
      cand[dots[j]] = (j >= dots.size() - k) ? '$' : '/';
    if (const ClassRecord* rec = bindings_.find_class(cand)) return rec;
  }
  // Simple name: scan by last segment; java/lang/* wins on ties.
  // （与 Sema::resolve_java_type_name 一致：嵌套类的 simple_name
  // 已去 `$` 前缀，须同时比对，否则 `View$OnApplyWindowInsetsListener`
  // 的 last 段 `View$OnApplyWindowInsetsListener` 永远对不上短名。）
  std::string simple = name;
  size_t slash = simple.rfind('/');
  if (slash != std::string::npos) simple = simple.substr(slash + 1);
  size_t dot = simple.rfind('.');
  if (dot != std::string::npos) simple = simple.substr(dot + 1);
  const ClassRecord* found = nullptr;
  bool found_java_lang = false;
  int count = 0;
  for (const ClassRecord& rec : bindings_.classes()) {
    std::string last = rec.binary_name;
    size_t s = last.rfind('/');
    if (s != std::string::npos) last = last.substr(s + 1);
    if (last != simple && rec.simple_name != simple) continue;
    ++count;
    bool is_java_lang = rec.binary_name.rfind("java/lang/", 0) == 0;
    if (found == nullptr || (is_java_lang && !found_java_lang)) {
      found = &rec;
      found_java_lang = is_java_lang;
    }
  }
  if (count == 0) return nullptr;
  if (count > 1 && !found_java_lang) return nullptr;  // ambiguous
  return found;
}

std::string Desugar::find_binding_method_on_chain(const Symbol* cls_sym,
                                                  const std::string& method) {
  // Walk the Tiecode base_class chain; at each step resolve the class in
  // the binding table (resolve_java_class handles dotted/binary names).
  // Once a binding class is reached, walk its super chain via
  // ClassRecord.super_name (binary name). Guard against cycles.
  // Bridge: the Tiecode builtin 活动 (qualified_name 活动 or
  // 结绳.安卓.活动) is the stand-in for android.app.Activity — it is
  // not in the binding table, so the chain walk cannot reach Activity
  // through it; when the walk meets 活动, continue from
  // android/app/Activity instead (the carrier Activity subclass's Java
  // superclass, hardcoded in carrier_templates.cpp).
  auto lookup_binding_chain = [&](const ClassRecord* start) {
    std::unordered_set<std::string> seen;
    const ClassRecord* brec = start;
    while (brec != nullptr) {
      if (!seen.insert(brec->binary_name).second) return std::string("");
      if (bindings_.find_method(*brec, method) != nullptr)
        return bindings_.binding_id(*brec, method);
      if (brec->super_name.empty()) break;
      brec = bindings_.find_class(brec->super_name);
    }
    return std::string("");
  };
  std::unordered_set<std::string> seen;
  const Symbol* cur = cls_sym;
  while (cur != nullptr) {
    if (const ClassRecord* rec = resolve_java_class(cur->qualified_name)) {
      if (std::string id = lookup_binding_chain(rec); !id.empty())
        return id;
      return "";  // reached a binding class; its chain is exhausted
    }
    if (cur->qualified_name == "活动" ||
        cur->qualified_name == "结绳.安卓.活动") {
      if (const ClassRecord* act =
              bindings_.find_class("android/app/Activity")) {
        if (std::string id = lookup_binding_chain(act); !id.empty())
          return id;
      }
      return "";
    }
    if (!seen.insert(cur->qualified_name).second) return "";
    cur = cur->base_class;
  }
  return "";
}

const Type* Desugar::descriptor_type(const std::string& desc) {
  if (desc.empty()) return nullptr;
  switch (desc[0]) {
    case 'V': return interner_.void_type();
    case 'Z': return interner_.bool_type();
    case 'B': return interner_.uint8_type();
    case 'S': case 'C': case 'I': return interner_.int32_type();
    case 'J': return interner_.int64_type();
    case 'F': return interner_.float32_type();
    case 'D': return interner_.float64_type();
    case 'L': {
      size_t semi = desc.find(';');
      if (semi == std::string::npos) return nullptr;
      std::string binary = desc.substr(1, semi - 1);
      if (binary == "java/lang/String") return interner_.text_type();
      std::string dotted = binary;
      std::replace(dotted.begin(), dotted.end(), '/', '.');
      // B2-3: a class named by a Java descriptor is a real DEX class.
      return interner_.class_type(dotted, true);
    }
    case '[': {
      const Type* elem = descriptor_type(desc.substr(1));
      return elem != nullptr ? interner_.array_of(elem) : nullptr;
    }
    default: return nullptr;
  }
}

// Parse one field type out of a method descriptor at `pos`; returns the
// type descriptor text and advances `pos` past it.
static std::string parse_one_field_type(const std::string& desc, size_t& pos) {
  if (pos >= desc.size()) return "";
  size_t start = pos;
  char c = desc[pos];
  if (c == 'L') {
    size_t semi = desc.find(';', pos);
    if (semi == std::string::npos) return "";
    pos = semi + 1;
    return desc.substr(start, pos - start);
  }
  if (c == '[') {
    ++pos;
    std::string elem = parse_one_field_type(desc, pos);
    if (elem.empty()) return "";
    return desc.substr(start, pos - start);
  }
  ++pos;
  return desc.substr(start, 1);
}

FunctionSignature Desugar::signature_from_descriptor(
    const std::string& name, const std::string& descriptor) {
  FunctionSignature sig;
  sig.name = name;
  size_t open = descriptor.find('(');
  size_t close = descriptor.find(')');
  if (open == std::string::npos || close == std::string::npos ||
      close < open) {
    sig.return_type = interner_.void_type();
    return sig;
  }
  size_t pos = open + 1;
  while (pos < close) {
    std::string one = parse_one_field_type(descriptor, pos);
    if (one.empty()) break;
    ParamSig p;
    p.type = descriptor_type(one);
    sig.params.push_back(p);
  }
  sig.return_type = descriptor_type(descriptor.substr(close + 1));
  if (sig.return_type == nullptr) sig.return_type = interner_.void_type();
  return sig;
}

std::string Desugar::type_descriptor(const Type* t) {
  if (t == nullptr) return "Ljava/lang/Object;";
  switch (t->kind) {
    case TypeKind::Bool: return "Z";
    case TypeKind::Int8: case TypeKind::UInt8: return "B";
    case TypeKind::Int16: return "S";
    case TypeKind::Int32: return "I";
    case TypeKind::Int64: return "J";
    case TypeKind::Float32: return "F";
    case TypeKind::Float64: return "D";
    case TypeKind::Text: return "Ljava/lang/String;";
    case TypeKind::Class: {
      std::string binary = t->qualified_name;
      std::replace(binary.begin(), binary.end(), '.', '/');
      return "L" + binary + ";";
    }
    case TypeKind::Array: {
      std::string elem = type_descriptor(t->element);
      return "[" + elem;
    }
    default: return "Ljava/lang/Object;";
  }
}

const MethodInfo* Desugar::resolve_java_method(
    const ClassRecord& cls, const std::string& name,
    const std::vector<AstExpr*>& args) {
  // Exact descriptor match on the argument types first. (Stage-3 W10:
  // the old form passed the params-only descriptor to
  // BindingTable::find_method, whose keys are FULL descriptors
  // (params + return type), so the exact step could never hit and
  // every call fell through to the arity fallback -- which cannot
  // tell apart same-arity overloads such as
  // Context.getSystemService(String) vs getSystemService(Class).
  // Compare the params section directly instead.)
  std::string desc = "(";
  for (const AstExpr* arg : args) desc += type_descriptor(expr_type(arg));
  desc += ")";
  const MethodInfo* exact = nullptr;
  for (const MethodInfo* m :
       bindings_.find_methods_by_name(cls.binary_name, name)) {
    if (m == nullptr) continue;
    size_t open = m->descriptor.find('(');
    size_t close = m->descriptor.find(')');
    if (open == std::string::npos || close == std::string::npos) continue;
    if (m->descriptor.substr(open, close - open + 1) != desc) continue;
    if (exact != nullptr) return nullptr;  // duplicate params: ambiguous
    exact = m;
  }
  if (exact != nullptr) return exact;
  // Fall back to a unique candidate by name + arity (covers null
  // arguments and numeric widening; full overload resolution is W4).
  std::vector<const MethodInfo*> cands =
      bindings_.find_methods_by_name(cls.binary_name, name);
  const MethodInfo* found = nullptr;
  for (const MethodInfo* m : cands) {
    if (m == nullptr) continue;
    // Count parameters from the descriptor (varargs `...` counts as one).
    size_t open = m->descriptor.find('(');
    size_t close = m->descriptor.find(')');
    if (open == std::string::npos || close == std::string::npos) continue;
    size_t pos = open + 1;
    size_t nparams = 0;
    while (pos < close) {
      if (parse_one_field_type(m->descriptor, pos).empty()) break;
      ++nparams;
    }
    if (nparams != args.size()) continue;
    if (found != nullptr) return nullptr;  // ambiguous
    found = m;
  }
  return found;
}

std::unique_ptr<HirStmt> Desugar::desugar_java_stmt(
    const AstStmt* s, const LowerCtx& ctx,
    const LowerExprFn& lower_expr, const LowerStmtFn& lower_stmt) {
  if (s == nullptr) return nullptr;
  if (auto* jt = dynamic_cast<const JavaTryStmt*>(s)) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::Try;
    out->range = s->range;
    if (jt->try_block != nullptr)
      out->try_block = lower_stmt(jt->try_block, ctx);
    for (const auto& clause : jt->catches) {
      HirStmt::TryCatch hc;
      // Type descriptors from Sema's resolved binary names (parallel
      // to clause.types); fall back to name resolution when Sema did
      // not run (defensive; the pipeline always runs Sema first).
      for (size_t i = 0; i < clause.types.size(); ++i) {
        std::string binary;
        if (i < clause.type_binaries.size() &&
            !clause.type_binaries[i].empty()) {
          binary = clause.type_binaries[i];
        } else if (clause.types[i] != nullptr) {
          if (const ClassRecord* rec =
                  resolve_java_class(clause.types[i]->name))
            binary = rec->binary_name;
        }
        if (binary.empty()) {
          diags_.error("TD-I-102",
                       "catch 类型无法解析（Sema 应已报错）", s->range,
                       ctx.file_path);
          return nullptr;
        }
        hc.type_descs.push_back("L" + binary + ";");
      }
      hc.var_name = clause.var_name;
      LowerCtx catch_ctx = ctx;
      catch_ctx.java_catch_var = clause.var_name;
      if (!hc.type_descs.empty()) {
        // The catch variable's static type is the first catch type
        // (multi-catch: the common supertype is not computed in W2;
        // getMessage is on Throwable, so the first type suffices).
        std::string binary = hc.type_descs[0].substr(
            1, hc.type_descs[0].size() - 2);
        std::string dotted = binary;
        std::replace(dotted.begin(), dotted.end(), '/', '.');
        // B2-3: a Java catch type is a real DEX class.
        catch_ctx.java_catch_type = interner_.class_type(dotted, true);
      }
      if (clause.block != nullptr)
        hc.block = lower_stmt(clause.block, catch_ctx);
      out->catches.push_back(std::move(hc));
    }
    if (jt->finally_block != nullptr)
      out->finally_block = lower_stmt(jt->finally_block, ctx);
    return out;
  }
  if (auto* jth = dynamic_cast<const JavaThrowStmt*>(s)) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::Throw;
    out->range = s->range;
    if (jth->expr != nullptr) {
      out->expr = lower_expr(jth->expr, ctx);
      if (out->expr == nullptr) return nullptr;
    }
    return out;
  }
  if (auto* jvd = dynamic_cast<const JavaVarDecl*>(s)) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::VarDecl;
    out->range = s->range;
    out->name = jvd->name;
    const Type* var_type = nullptr;
    if (jvd->is_var) {
      // `var`: Sema inferred the type from the initializer.
      if (jvd->init != nullptr) var_type = expr_type(jvd->init);
    } else if (jvd->type != nullptr) {
      var_type = java_type_from_ref(jvd->type);
    }
    if (var_type == nullptr) {
      diags_.error("TD-I-102",
                   "Java 局部变量“" + jvd->name + "”类型无法解析（Sema "
                   "应已报错）",
                   s->range, ctx.file_path);
      return nullptr;
    }
    out->declared_type = subst_type(var_type, ctx);
    if (jvd->init != nullptr) {
      out->init = lower_expr(jvd->init, ctx);
      if (out->init == nullptr) return nullptr;
    }
    return out;
  }
  if (auto* jes = dynamic_cast<const JavaExprStmt*>(s)) {
    if (jes->expr == nullptr) return nullptr;
    // Assignment / compound-assignment statements lower to Assign /
    // StoreElem (like the Tiecode path, via lower_assign_java).
    if (auto* bin = dynamic_cast<BinaryExpr*>(jes->expr)) {
      if (bin->op == BinaryOp::Assign || bin->op == BinaryOp::AddAssign ||
          bin->op == BinaryOp::SubAssign ||
          bin->op == BinaryOp::MulAssign ||
          bin->op == BinaryOp::DivAssign ||
          bin->op == BinaryOp::ModAssign ||
          bin->op == BinaryOp::BitAndAssign ||
          bin->op == BinaryOp::BitOrAssign ||
          bin->op == BinaryOp::BitXorAssign) {
        auto lowered = lower_assign_java(*bin, ctx, lower_expr);
        if (lowered == nullptr) return nullptr;
        return lowered;
      }
    }
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::ExprStmt;
    out->range = s->range;
    out->expr = lower_expr(jes->expr, ctx);
    if (out->expr == nullptr) return nullptr;
    return out;
  }
  if (auto* jrs = dynamic_cast<const JavaReturnStmt*>(s)) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::Return;
    out->range = s->range;
    if (jrs->expr != nullptr) {
      out->expr = lower_expr(jrs->expr, ctx);
      if (out->expr == nullptr) return nullptr;
    }
    return out;
  }
  if (auto* jis = dynamic_cast<const JavaIfStmt*>(s)) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::If;
    out->range = s->range;
    if (jis->cond != nullptr) out->cond = lower_expr(jis->cond, ctx);
    if (jis->then_block != nullptr)
      out->then_block = lower_stmt(jis->then_block, ctx);
    for (const auto& ei : jis->else_ifs) {
      HirStmt::ElseIf h;
      if (ei.cond != nullptr) h.cond = lower_expr(ei.cond, ctx);
      if (ei.block != nullptr) h.block = lower_stmt(ei.block, ctx);
      out->else_ifs.push_back(std::move(h));
    }
    if (jis->else_block != nullptr)
      out->else_block = lower_stmt(jis->else_block, ctx);
    return out;
  }
  if (auto* jfs = dynamic_cast<const JavaForStmt*>(s)) {
    if (jfs->is_enhanced) {
      // Enhanced for over a Java array -> Iter (the IR's Iter kind
      // handles arrays via ArrayLen). Over a Java Iterable the IR
      // would call the Tiecode 长度() protocol -- W4.
      const Type* src_type =
          jfs->iterable != nullptr ? expr_type(jfs->iterable) : nullptr;
      const Type* base =
          src_type != nullptr && src_type->nullable
              ? src_type->non_nullable(interner_)
              : src_type;
      if (base == nullptr || base->kind != TypeKind::Array) {
        diags_.error("TD-I-102",
                     "增强 for 目前只支持 Java 数组（Iterable 遍历是 W4）",
                     s->range, ctx.file_path);
        return nullptr;
      }
      auto out = std::make_unique<HirStmt>();
      out->kind = HirStmt::Kind::Loop;
      out->loop_kind = HirStmt::LoopKind::Iter;
      out->range = s->range;
      if (jfs->iterable != nullptr)
        out->loop_source = lower_expr(jfs->iterable, ctx);
      if (jfs->enhanced_var != nullptr)
        out->loop_item = jfs->enhanced_var->name;
      if (jfs->body != nullptr)
        out->loop_body = lower_stmt(jfs->body, ctx);
      return out;
    }
    // Classic for: Block{ inits..., Loop{Cond, cond, body=Block{
    // body..., updates... }} } with continues rewritten to run the
    // updates first (see lower_for_body_with_continue_rewrite).
    auto block = std::make_unique<HirStmt>();
    block->kind = HirStmt::Kind::Block;
    block->range = s->range;
    for (const AstStmt* init : jfs->inits) {
      if (init == nullptr) continue;
      auto l = lower_stmt(init, ctx);
      if (l != nullptr) block->stmts.push_back(std::move(l));
    }
    auto loop = std::make_unique<HirStmt>();
    loop->kind = HirStmt::Kind::Loop;
    loop->loop_kind = HirStmt::LoopKind::Cond;
    loop->range = s->range;
    if (jfs->cond != nullptr) {
      loop->loop_cond = lower_expr(jfs->cond, ctx);
    } else {
      auto t = std::make_unique<HirExpr>();
      t->kind = HirExpr::Kind::BoolLit;
      t->bool_value = true;
      t->range = s->range;
      t->type = interner_.bool_type();
      loop->loop_cond = std::move(t);
    }
    auto body_block = std::make_unique<HirStmt>();
    body_block->kind = HirStmt::Kind::Block;
    body_block->range = s->range;
    if (jfs->body != nullptr) {
      auto lowered_body = lower_stmt(jfs->body, ctx);
      if (lowered_body != nullptr) {
        if (lowered_body->kind == HirStmt::Kind::Block) {
          for (auto& st : lowered_body->stmts)
            body_block->stmts.push_back(std::move(st));
        } else {
          body_block->stmts.push_back(std::move(lowered_body));
        }
      }
    }
    loop->loop_body = std::move(body_block);
    // Classic-for updates live in loop_step_stmt (W4): the IR lowers
    // them once into a step block; Continue jumps there (finallys run
    // inline first, then updates, then the condition -- Java order).
    // The W2 text rewrite (which skipped Try blocks) is gone.
    if (!jfs->updates.empty()) {
      auto step_block = std::make_unique<HirStmt>();
      step_block->kind = HirStmt::Kind::Block;
      step_block->range = s->range;
      for (const AstStmt* upd : jfs->updates) {
        if (upd == nullptr) continue;
        auto l = lower_stmt(upd, ctx);
        if (l != nullptr) step_block->stmts.push_back(std::move(l));
      }
      loop->loop_step_stmt = std::move(step_block);
    }
    block->stmts.push_back(std::move(loop));
    return block;
  }
  if (auto* jws = dynamic_cast<const JavaWhileStmt*>(s)) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::Loop;
    out->loop_kind = HirStmt::LoopKind::Cond;
    out->range = s->range;
    if (jws->cond != nullptr) out->loop_cond = lower_expr(jws->cond, ctx);
    if (jws->body != nullptr)
      out->loop_body = lower_stmt(jws->body, ctx);
    return out;
  }
  if (auto* jdws = dynamic_cast<const JavaDoWhileStmt*>(s)) {
    // do-while: the body runs once before the first condition check.
    // Block{ __first = true; Loop{Cond, (__first || cond),
    // body = Block{ __first = false; body... }} }. Continue jumps to
    // the condition (correct); break exits (correct).
    std::string first_name = synth_name("do_first", s->range);
    auto block = std::make_unique<HirStmt>();
    block->kind = HirStmt::Kind::Block;
    block->range = s->range;
    auto decl = std::make_unique<HirStmt>();
    decl->kind = HirStmt::Kind::VarDecl;
    decl->range = s->range;
    decl->name = first_name;
    decl->declared_type = interner_.bool_type();
    auto true_lit = std::make_unique<HirExpr>();
    true_lit->kind = HirExpr::Kind::BoolLit;
    true_lit->bool_value = true;
    true_lit->range = s->range;
    true_lit->type = interner_.bool_type();
    decl->init = std::move(true_lit);
    block->stmts.push_back(std::move(decl));
    auto loop = std::make_unique<HirStmt>();
    loop->kind = HirStmt::Kind::Loop;
    loop->loop_kind = HirStmt::LoopKind::Cond;
    loop->range = s->range;
    auto first_ref = std::make_unique<HirExpr>();
    first_ref->kind = HirExpr::Kind::Local;
    first_ref->name = first_name;
    first_ref->range = s->range;
    first_ref->type = interner_.bool_type();
    if (jdws->cond != nullptr) {
      auto cond = lower_expr(jdws->cond, ctx);
      auto or_expr = std::make_unique<HirExpr>();
      or_expr->kind = HirExpr::Kind::Binary;
      or_expr->name = "||";
      or_expr->range = s->range;
      or_expr->object = std::move(first_ref);
      or_expr->rhs = std::move(cond);
      or_expr->type = interner_.bool_type();
      loop->loop_cond = std::move(or_expr);
    } else {
      loop->loop_cond = std::move(first_ref);
    }
    auto body_block = std::make_unique<HirStmt>();
    body_block->kind = HirStmt::Kind::Block;
    body_block->range = s->range;
    auto clear = std::make_unique<HirStmt>();
    clear->kind = HirStmt::Kind::Assign;
    clear->range = s->range;
    auto target = std::make_unique<HirExpr>();
    target->kind = HirExpr::Kind::Local;
    target->name = first_name;
    target->range = s->range;
    target->type = interner_.bool_type();
    clear->target = std::move(target);
    auto false_lit = std::make_unique<HirExpr>();
    false_lit->kind = HirExpr::Kind::BoolLit;
    false_lit->bool_value = false;
    false_lit->range = s->range;
    false_lit->type = interner_.bool_type();
    clear->expr = std::move(false_lit);
    body_block->stmts.push_back(std::move(clear));
    if (jdws->body != nullptr) {
      auto lowered = lower_stmt(jdws->body, ctx);
      if (lowered != nullptr) {
        if (lowered->kind == HirStmt::Kind::Block) {
          for (auto& st : lowered->stmts)
            body_block->stmts.push_back(std::move(st));
        } else {
          body_block->stmts.push_back(std::move(lowered));
        }
      }
    }
    loop->loop_body = std::move(body_block);
    block->stmts.push_back(std::move(loop));
    return block;
  }
  if (dynamic_cast<const JavaBreakStmt*>(s) != nullptr) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::Break;
    out->range = s->range;
    return out;
  }
  if (dynamic_cast<const JavaContinueStmt*>(s) != nullptr) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::Continue;
    out->range = s->range;
    return out;
  }
  if (dynamic_cast<const JavaLifecycleMethod*>(s) != nullptr) {
    // Lifecycle overrides are W3 (TD-F-511); W2 skips them.
    return nullptr;
  }
  return nullptr;
}

std::unique_ptr<HirStmt> Desugar::lower_assign_java(
    const BinaryExpr& bin, const LowerCtx& ctx,
    const LowerExprFn& lower_expr) {
  // Compound assignment `x op= v` desugars to `x = x op v` (the lhs is
  // lowered twice; lower_expr is pure over the AST).
  std::unique_ptr<HirExpr> value;
  if (bin.op == BinaryOp::Assign) {
    if (bin.rhs == nullptr) return nullptr;
    value = lower_expr(bin.rhs, ctx);
  } else {
    // op= : build the binary operation from the lhs (read) + rhs.
    std::string op;
    switch (bin.op) {
      case BinaryOp::AddAssign: op = "+"; break;
      case BinaryOp::SubAssign: op = "-"; break;
      case BinaryOp::MulAssign: op = "*"; break;
      case BinaryOp::DivAssign: op = "/"; break;
      case BinaryOp::ModAssign: op = "%"; break;
      case BinaryOp::BitAndAssign: op = "&"; break;
      case BinaryOp::BitOrAssign: op = "|"; break;
      case BinaryOp::BitXorAssign: op = "^"; break;
      default: return nullptr;
    }
    auto lhs_read = lower_expr(bin.lhs, ctx);
    auto rhs = bin.rhs != nullptr ? lower_expr(bin.rhs, ctx) : nullptr;
    if (lhs_read == nullptr || rhs == nullptr) return nullptr;
    auto b = std::make_unique<HirExpr>();
    b->kind = HirExpr::Kind::Binary;
    b->name = op;
    b->range = bin.range;
    b->object = std::move(lhs_read);
    b->rhs = std::move(rhs);
    b->type = expr_type(bin.lhs);
    value = std::move(b);
  }
  if (value == nullptr) return nullptr;
  if (bin.lhs == nullptr) return nullptr;
  // Array element store: `arr[i] = v` -> StoreElem.
  if (auto* ix = dynamic_cast<const IndexExpr*>(bin.lhs)) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::StoreElem;
    out->range = bin.range;
    if (ix->object != nullptr)
      out->target = lower_expr(ix->object, ctx);
    if (ix->index != nullptr)
      out->index = lower_expr(ix->index, ctx);
    out->expr = std::move(value);
    if (out->target == nullptr || out->index == nullptr) return nullptr;
    return out;
  }
  auto out = std::make_unique<HirStmt>();
  out->kind = HirStmt::Kind::Assign;
  out->range = bin.range;
  out->target = lower_expr(bin.lhs, ctx);
  out->expr = std::move(value);
  if (out->target == nullptr) return nullptr;
  return out;
}

std::unique_ptr<HirExpr> Desugar::lower_java_call(
    const CallExpr& call, const LowerCtx& ctx,
    const LowerExprFn& lower_expr) {
  // Receiver + method name. Bare calls (no receiver) are W4: the
  // receiver (enclosing Activity / synthetic-method this) is not
  // determined in W2.
  std::string method_name;
  const AstExpr* receiver_ast = nullptr;
  bool is_static = false;
  if (auto* fa = dynamic_cast<const FieldAccessExpr*>(call.callee)) {
    method_name = fa->field;
    receiver_ast = fa->object;
    // Static call on a class name: `Math.max(...)`.
    if (auto* id = dynamic_cast<const IdentifierExpr*>(fa->object)) {
      if (const Symbol* sym = expr_symbol(fa->object)) {
        if (sym->kind == SymbolKind::Class) {
          is_static = true;
          (void)id;
        }
      }
    }
  } else {
    diags_.error("TD-I-102",
                 "无接收者的 Java 方法调用是 W4（须确定接收者）",
                 call.range, ctx.file_path);
    return nullptr;
  }
  if (receiver_ast == nullptr) return nullptr;
  const Type* receiver_type = expr_type(receiver_ast);
  if (receiver_type == nullptr) {
    diags_.error("TD-I-102", "Java 调用接收者类型未知（Sema 应已报错）",
                 call.range, ctx.file_path);
    return nullptr;
  }
  const Type* base =
      receiver_type->nullable
          ? receiver_type->non_nullable(interner_)
          : receiver_type;
  if (base->kind != TypeKind::Class) {
    diags_.error("TD-I-102", "Java 调用接收者不是类类型", call.range,
                 ctx.file_path);
    return nullptr;
  }
  std::string binary = base->qualified_name;
  std::replace(binary.begin(), binary.end(), '.', '/');
  const ClassRecord* rec = bindings_.find_class(binary);
  if (rec == nullptr) {
    diags_.error("TD-I-102",
                 "Java 调用接收者类“" + base->qualified_name +
                     "”未在绑定表登记",
                 call.range, ctx.file_path);
    return nullptr;
  }
  const MethodInfo* method =
      resolve_java_method(*rec, method_name, call.args);
  if (method == nullptr) {
    diags_.error("TD-I-102",
                 "Java 方法“" + method_name +
                     "”在类“" + base->qualified_name +
                     "”中无匹配重载（W4 做完整重载决议）",
                 call.range, ctx.file_path);
    return nullptr;
  }
  auto out = std::make_unique<HirExpr>();
  out->kind = HirExpr::Kind::Call;
  out->range = call.range;
  out->name = method_name;
  out->is_binding = true;
  out->binding_id = bindings_.binding_id(*rec, method_name);
  out->is_static_call = method->is_static || is_static;
  out->is_virtual = !out->is_static_call;
  FunctionSignature sig =
      signature_from_descriptor(method_name, method->descriptor);
  sig.is_static = out->is_static_call;
  sig.has_this = !out->is_static_call;
  if (sig.has_this) sig.this_type = base;
  out->signature = sig;
  out->type = sig.return_type;
  // D-INT-94：静态调用无接收者（IR 要求 e.object == nullptr；见
  // ir_builder CallBinding“Static binding calls have no receiver”）。
  // 既有代码一律求值接收者，裸类名（Math）尚能蒙混，点号类名链
  // （android.view.WindowInsets.Type）会被当作局部变量求值，报
  // “局部变量 'android' 无槽位”。静态方法不读接收者，直接跳过。
  if (out->is_static_call) {
    out->object = nullptr;
  } else {
    out->object = lower_expr(receiver_ast, ctx);
    if (out->object == nullptr) return nullptr;
  }
  for (const AstExpr* arg : call.args) {
    if (arg == nullptr) continue;
    auto a = lower_expr(arg, ctx);
    if (a == nullptr) return nullptr;
    out->args.push_back(std::move(a));
  }
  return out;
}

std::string Desugar::dotted_name(const std::string& binary_name) {
  std::string out = binary_name;
  std::replace(out.begin(), out.end(), '/', '.');
  return out;
}

std::string Desugar::next_synthetic_name(const std::string& enclosing) {
  int n = ++synthetic_counters_[enclosing];
  return enclosing + "$" + std::to_string(n);
}

std::unique_ptr<HirExpr> Desugar::capture_value_expr(const JavaCapture& cap,
                                                     const LowerCtx& ctx,
                                                     SourceRange range) {
  // 嵌套情形：创建点位于包围匿名体内，且捕获值本身是包围体的捕获——
  // 此时须读包围合成实例的同名捕获字段（LowerCtx 改写表），而非重
  // 新求值/读局部。按名查（标识符）与按引用点指针查（#引用点）。
  if (cap.is_ref) {
    auto it = ctx.java_captured_refs.find(cap.ref);
    if (it != ctx.java_captured_refs.end()) {
      auto out = std::make_unique<HirExpr>();
      out->kind = HirExpr::Kind::FieldRead;
      out->range = range;
      out->name = it->second.field_name;
      out->type = it->second.type;
      auto recv = std::make_unique<HirExpr>();
      recv->kind = HirExpr::Kind::Local;
      recv->name = "本对象";
      recv->range = range;
      // B2-3: the $code synthetic class has a DEX class_def.
      recv->type = !ctx.java_synthetic_class.empty()
                       ? interner_.class_type(ctx.java_synthetic_class, true)
                       : (ctx.cls != nullptr ? ctx.cls->type : nullptr);
      out->object = std::move(recv);
      return out;
    }
    // D-INT-65 (Direction B): #引用点捕获改为捕获包围实例（按引用）：
    // 创建点传 本对象（包围实例），而非读字段值（拷贝语义）。体内
    // 对该字段的读/写经捕获的实例直达原始字段（写通）。cap.type 在
    // sema 已是包围类类型（java_capture_record_ref），与合成字段
    // 类型一致；嵌套情形（上支）读包围合成实例的同名捕获字段，本身
    // 已是包围实例，无须改。
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::Local;
    out->name = "本对象";
    out->range = range;
    out->type = static_cast<const Type*>(cap.type);
    return out;
  }
  auto cap_it = ctx.java_captured_names.find(cap.name);
  if (cap_it != ctx.java_captured_names.end()) {
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::FieldRead;
    out->range = range;
    out->name = cap_it->second.field_name;
    out->type = cap_it->second.type;
    auto recv = std::make_unique<HirExpr>();
    recv->kind = HirExpr::Kind::Local;
    recv->name = "本对象";
    recv->range = range;
    // B2-3: the $code synthetic class has a DEX class_def.
    recv->type = !ctx.java_synthetic_class.empty()
                     ? interner_.class_type(ctx.java_synthetic_class, true)
                     : (ctx.cls != nullptr ? ctx.cls->type : nullptr);
    out->object = std::move(recv);
    return out;
  }
  auto out = std::make_unique<HirExpr>();
  out->kind = HirExpr::Kind::Local;
  out->name = cap.name;
  out->range = range;
  out->type = static_cast<const Type*>(cap.type);
  return out;
}

// 匿名体降低用的子上下文：捕获改写表（体内引用捕获变量/引用点时改
// 写为对合成实例字段的读）+ 返回类型 + 合成类名（FieldRead 接收者类型）。
LowerCtx body_ctx_with_captures(
    const LowerCtx& ctx, const std::vector<JavaCapture>& captures,
    const Type* return_type, const std::string& synthetic_class) {
  LowerCtx body_ctx = ctx;
  body_ctx.return_type = return_type;
  body_ctx.java_synthetic_class = synthetic_class;
  // 匿名类/lambda 体是 DEX 方法体（W4）：体内 Java 语句内联降低，
  // 不再抽取为合成方法。
  body_ctx.in_java_code = true;
  for (const JavaCapture& cap : captures) {
    LowerCtx::JavaCapturedField cf{cap.field_name,
                                   static_cast<const Type*>(cap.type)};
    if (cap.is_ref) {
      body_ctx.java_captured_refs[cap.ref] = cf;
    } else {
      body_ctx.java_captured_names[cap.name] = cf;
    }
  }
  return body_ctx;
}

// BlockStmt 体降入 HirFunction::body（Block 的子语句直接成为函数体）。
bool lower_block_into(const BlockStmt* body, HirFunction* fn,
                      const LowerCtx& body_ctx,
                      const Desugar::LowerStmtFn& lower_stmt) {
  if (body == nullptr) return true;
  auto lowered = lower_stmt(body, body_ctx);
  if (lowered == nullptr) return false;
  if (lowered->kind == HirStmt::Kind::Block) {
    fn->body = std::move(lowered->stmts);
  } else {
    fn->body.push_back(std::move(lowered));
  }
  return true;
}

std::unique_ptr<HirExpr> Desugar::lower_java_super_call(
    const CallExpr& call, const std::string& method_name,
    const LowerCtx& ctx, const LowerExprFn& lower_expr) {
  const LifecycleMethodInfo* lc = find_lifecycle_method(method_name);
  if (lc == nullptr) {
    // Sema 已核对（TD-F-511）；到这里即 Sema 漏报，属脱糖失败。
    diags_.error("TD-I-102",
                 "super 调用“" + method_name +
                     "”不在生命周期方法清单内（Sema 应已报错）",
                 call.range, ctx.file_path);
    return nullptr;
  }
  auto out = std::make_unique<HirExpr>();
  out->kind = HirExpr::Kind::Call;
  out->range = call.range;
  out->name = method_name;
  out->is_super_call = true;
  out->signature = signature_from_descriptor(method_name, lc->descriptor);
  out->signature.has_this = true;
  out->signature.this_type =
      ctx.cls != nullptr ? ctx.cls->type : nullptr;
  out->type = interner_.void_type();
  auto recv = std::make_unique<HirExpr>();
  recv->kind = HirExpr::Kind::Local;
  recv->name = "本对象";
  recv->range = call.range;
  recv->type = ctx.cls != nullptr ? ctx.cls->type : nullptr;
  out->object = std::move(recv);
  for (const AstExpr* arg : call.args) {
    if (arg == nullptr) continue;
    auto a = lower_expr(arg, ctx);
    if (a == nullptr) return nullptr;
    out->args.push_back(std::move(a));
  }
  return out;
}

std::unique_ptr<HirExpr> Desugar::lower_java_anon(
    const JavaNewExpr& nw, const LowerCtx& ctx,
    const LowerExprFn& lower_expr, const LowerStmtFn& lower_stmt) {
  if (nw.anon_base_binary.empty() || nw.anon_method_targets.empty() ||
      nw.anon_method_targets.size() != nw.anon_methods.size()) {
    diags_.error("TD-I-102", "匿名类 sema 写回缺失（Sema 应已报错）",
                 nw.range, ctx.file_path);
    return nullptr;
  }
  const ClassRecord* base_rec =
      bindings_.find_class(nw.anon_base_binary);
  if (base_rec == nullptr) {
    diags_.error("TD-I-102",
                 "匿名类基类型“" + nw.anon_base_binary +
                     "”未在绑定表登记（Sema 应已报错）",
                 nw.range, ctx.file_path);
    return nullptr;
  }
  std::string synth_name = next_synthetic_name(ctx.class_qualified_name);
  auto synth = std::make_unique<HirSyntheticClass>();
  synth->name = synth_name;
  synth->range = nw.range;
  // 打头的 SyntheticNew 实参是父类构造实参（个数 = new 表达式的实
  // 参数量）；其余为捕获值。DEX 侧据此拆分（W3 只接受无参父类构造）。
  synth->super_ctor_arg_count = static_cast<uint32_t>(nw.args.size());
  // 第 3 段 W4：记父类构造实参类型（<init> 描述符据此构建）。
  for (const AstExpr* arg : nw.args) {
    const Type* t = expr_type(arg);
    synth->super_ctor_arg_types.push_back(t != nullptr ? t : nullptr);
  }
  if (base_rec->is_interface) {
    synth->super_name = "java.lang.Object";
    synth->interfaces.push_back(dotted_name(nw.anon_base_binary));
  } else {
    synth->super_name = dotted_name(nw.anon_base_binary);
  }
  for (const JavaCapture& cap : nw.anon_captures) {
    HirSyntheticClass::CapturedField f;
    f.name = cap.field_name;
    f.type = static_cast<const Type*>(cap.type);
    synth->captured_fields.push_back(f);
  }
  // P3-3 拓宽：逐方法建合成函数（与 anon_methods / anon_method_targets
  // 一一对应；单方法时与旧行为一致）。
  for (size_t mi = 0; mi < nw.anon_methods.size(); ++mi) {
    const JavaAnonMethod* method = nw.anon_methods[mi];
    const std::string& method_name = nw.anon_method_targets[mi].first;
    const std::string& method_descriptor =
        nw.anon_method_targets[mi].second;
    auto fn = std::make_unique<HirFunction>();
    fn->qualified_name = synth_name + "." + method_name;
    fn->class_name = synth_name;
    fn->signature = signature_from_descriptor(method_name,
                                              method_descriptor);
    // D-INT-58：signature_from_descriptor 不填 qualified_name；hir_builder
    // 对普通方法一律回填 fn->qualified_name（见 hir_builder.cpp），合成
    // 方法也要回填，否则 IR 的签名限定名是空串，后端虚表重定位目标退
    // 化成光秃秃的 "td_"（mangle_name("")），.so 带强未定义符号，
    // 真机 dlopen 失败。
    fn->signature.qualified_name = fn->qualified_name;
    fn->signature.has_this = true;
    // B2-3: the synthetic class has a DEX class_def.
    fn->signature.this_type = interner_.class_type(synth_name, true);
    fn->param_names.push_back("本对象");
    for (const Param& p : method->params) fn->param_names.push_back(p.name);
    for (size_t i = 0; i < fn->signature.params.size() &&
                       i < method->params.size();
         ++i) {
      fn->signature.params[i].name = method->params[i].name;
    }
    fn->range = method->range;
    LowerCtx body_ctx = body_ctx_with_captures(ctx, nw.anon_captures,
                                               fn->signature.return_type,
                                               synth_name);
    if (!lower_block_into(method->body, fn.get(), body_ctx, lower_stmt))
      return nullptr;
    synth->methods.push_back(std::move(fn));
  }
  module_.synthetic_classes.push_back(std::move(synth));
  // 构造调用：super 构造实参在前、捕获值在后（与 <init> 参数顺序一致）。
  auto out = std::make_unique<HirExpr>();
  out->kind = HirExpr::Kind::SyntheticNew;
  out->range = nw.range;
  // B2-3: the synthetic class has a DEX class_def.
  out->type = interner_.class_type(synth_name, true);
  out->name = synth_name;
  for (const AstExpr* arg : nw.args) {
    if (arg == nullptr) continue;
    auto a = lower_expr(arg, ctx);
    if (a == nullptr) return nullptr;
    out->args.push_back(std::move(a));
  }
  for (const JavaCapture& cap : nw.anon_captures) {
    auto v = capture_value_expr(cap, ctx, nw.range);
    if (v == nullptr) return nullptr;
    out->args.push_back(std::move(v));
  }
  return out;
}

std::unique_ptr<HirExpr> Desugar::lower_java_lambda(
    const JavaLambdaExpr& lam, const LowerCtx& ctx,
    const LowerExprFn& lower_expr, const LowerStmtFn& lower_stmt) {
  if (lam.lambda_target_binary.empty() || lam.lambda_method_name.empty()) {
    diags_.error("TD-I-102", "lambda sema 写回缺失（Sema 应已报错）",
                 lam.range, ctx.file_path);
    return nullptr;
  }
  std::string synth_name = next_synthetic_name(ctx.class_qualified_name);
  auto synth = std::make_unique<HirSyntheticClass>();
  synth->name = synth_name;
  synth->range = lam.range;
  synth->super_name = "java.lang.Object";
  synth->interfaces.push_back(dotted_name(lam.lambda_target_binary));
  for (const JavaCapture& cap : lam.lambda_captures) {
    HirSyntheticClass::CapturedField f;
    f.name = cap.field_name;
    f.type = static_cast<const Type*>(cap.type);
    synth->captured_fields.push_back(f);
  }
  auto fn = std::make_unique<HirFunction>();
  fn->qualified_name = synth_name + "." + lam.lambda_method_name;
  fn->class_name = synth_name;
  fn->signature = signature_from_descriptor(lam.lambda_method_name,
                                            lam.lambda_method_descriptor);
  // D-INT-58：同上，合成 lambda 方法的签名限定名也要回填。
  fn->signature.qualified_name = fn->qualified_name;
  fn->signature.has_this = true;
  // B2-3: the synthetic class has a DEX class_def.
    fn->signature.this_type = interner_.class_type(synth_name, true);
  fn->param_names.push_back("本对象");
  for (const auto& p : lam.params) fn->param_names.push_back(p.name);
  for (size_t i = 0; i < fn->signature.params.size() && i < lam.params.size();
       ++i) {
    fn->signature.params[i].name = lam.params[i].name;
  }
  fn->range = lam.range;
  LowerCtx body_ctx = body_ctx_with_captures(ctx, lam.lambda_captures,
                                             fn->signature.return_type,
                                             synth_name);
  if (lam.body_expr != nullptr) {
    // 单表达式体：接口方法返回非 void 时表达式即返回值；void 时为
    // 表达式语句（W3 宽松：不核对 Java 的 statement-expression 规则）。
    auto v = lower_expr(lam.body_expr, body_ctx);
    if (v == nullptr) return nullptr;
    auto stmt = std::make_unique<HirStmt>();
    stmt->range = lam.range;
    if (fn->signature.return_type == interner_.void_type()) {
      stmt->kind = HirStmt::Kind::ExprStmt;
      stmt->expr = std::move(v);
    } else {
      stmt->kind = HirStmt::Kind::Return;
      stmt->expr = std::move(v);
    }
    fn->body.push_back(std::move(stmt));
  } else if (!lower_block_into(lam.body_block, fn.get(), body_ctx,
                               lower_stmt)) {
    return nullptr;
  }
  synth->methods.push_back(std::move(fn));
  module_.synthetic_classes.push_back(std::move(synth));
  // 构造调用：参数只含捕获值。
  auto out = std::make_unique<HirExpr>();
  out->kind = HirExpr::Kind::SyntheticNew;
  out->range = lam.range;
  // B2-3: the synthetic class has a DEX class_def.
  out->type = interner_.class_type(synth_name, true);
  out->name = synth_name;
  for (const JavaCapture& cap : lam.lambda_captures) {
    auto v = capture_value_expr(cap, ctx, lam.range);
    if (v == nullptr) return nullptr;
    out->args.push_back(std::move(v));
  }
  return out;
}

std::unique_ptr<HirFunction> Desugar::desugar_lifecycle_override(
    const JavaLifecycleMethod& lm, const LowerCtx& ctx,
    const LowerStmtFn& lower_stmt) {
  const LifecycleMethodInfo* lc = find_lifecycle_method(lm.name);
  if (lc == nullptr) {
    diags_.error("TD-I-102",
                 "生命周期方法“" + lm.name +
                     "”不在 13 个方法清单内（Sema 应已报错）",
                 lm.range, ctx.file_path);
    return nullptr;
  }
  auto fn = std::make_unique<HirFunction>();
  fn->qualified_name = ctx.class_qualified_name + "." + lm.name;
  fn->class_name = ctx.class_qualified_name;
  fn->signature = signature_from_descriptor(lm.name, lc->descriptor);
  // D-INT-58：同上，生命周期覆写（DEX 方法）的签名限定名也要回填；
  // 否则其虚表槽位目标是空串，后端发 "td_" 未定义重定位。
  fn->signature.qualified_name = fn->qualified_name;
  fn->signature.has_this = true;
  fn->signature.this_type =
      interner_.class_type(ctx.class_qualified_name);
  fn->param_names.push_back("本对象");
  for (const Param& p : lm.params) fn->param_names.push_back(p.name);
  for (size_t i = 0; i < fn->signature.params.size() && i < lm.params.size();
       ++i) {
    fn->signature.params[i].name = lm.params[i].name;
  }
  fn->is_lifecycle_override = true;
  fn->range = lm.range;
  LowerCtx body_ctx = ctx;
  body_ctx.return_type = interner_.void_type();
  // 生命周期体是 DEX 方法体（W4）：体内 Java 语句内联降低，不再抽
  // 取为合成方法。
  body_ctx.in_java_code = true;
  if (!lower_block_into(lm.body, fn.get(), body_ctx, lower_stmt))
    return nullptr;
  return fn;
}

std::unique_ptr<HirExpr> Desugar::desugar_java_expr(
    const AstExpr* e, const LowerCtx& ctx,
    const LowerExprFn& lower_expr, const LowerStmtFn& lower_stmt) {
  if (e == nullptr) return nullptr;
  // # 引用点：匿名体内的捕获引用点（sema 已在节点上标注）改写为对
  // 合成实例字段的读（W3）；其余（#错误 等）由 lower_code_ref 处理。
  if (auto* jr = dynamic_cast<const JavaRefExpr*>(e)) {
    if (jr->is_java_capture) {
      // D-INT-65 (Direction B): #引用点捕获持有包围实例。体内引用
      // 改写为两级字段读：外层读原始字段（经捕获的包围实例），内层
      // 读合成实例的 __capref_<N>（包围实例）。外层字段名/类型取
      // 引用解析到的字段符号（回退到引用原文/解析类型）；内层类型
      // 取 java_capture_type（sema 已改存包围类类型）。读与写
      // （lower_assign_java 的左值同样走此分支）都直达原始字段。
      const Symbol* sym = code_ref_symbol(jr->ref);
      const Type* field_type = nullptr;
      std::string field_name;
      if (sym != nullptr) {
        field_name = sym->name;
        field_type = sym->type;
      }
      if (field_name.empty()) field_name = jr->ref.text;
      if (field_type == nullptr) field_type = code_ref_type(jr->ref);
      if (field_type == nullptr) field_type = expr_type(e);
      auto inner = std::make_unique<HirExpr>();
      inner->kind = HirExpr::Kind::FieldRead;
      inner->range = e->range;
      inner->name = jr->java_capture_field;
      inner->type = static_cast<const Type*>(jr->java_capture_type);
      auto recv = std::make_unique<HirExpr>();
      recv->kind = HirExpr::Kind::Local;
      recv->name = "本对象";
      recv->range = e->range;
      // 接收者类型取合成类（IR 按它找字段）；不在匿名体内时取包围类。
      // B2-3: the $code synthetic class has a DEX class_def.
      recv->type = !ctx.java_synthetic_class.empty()
                       ? interner_.class_type(ctx.java_synthetic_class, true)
                       : (ctx.cls != nullptr ? ctx.cls->type : nullptr);
      inner->object = std::move(recv);
      auto out = std::make_unique<HirExpr>();
      out->kind = HirExpr::Kind::FieldRead;
      out->range = e->range;
      out->name = field_name;
      out->type = field_type;
      out->object = std::move(inner);
      return out;
    }
    // 类名作值（第 3 段 W4）：#名称 解析到类时，值为限定名文本
    // （常量，不进参数）；旧路径的 Local(限定名) 标记在合成方法体
    // 内无槽位（TD-I-102），此处直接折为字符串常量。
    if (jr->ref.kind == CodeRefKind::Name) {
      const Symbol* sym = code_ref_symbol(jr->ref);
      if (sym != nullptr &&
          (sym->kind == SymbolKind::Class ||
           sym->kind == SymbolKind::BindingClass)) {
        auto out = std::make_unique<HirExpr>();
        out->kind = HirExpr::Kind::StringLit;
        out->string_value = sym->qualified_name;
        out->string_id = module_.intern_string(sym->qualified_name);
        out->range = e->range;
        out->type = interner_.text_type();
        return out;
      }
    }
    return lower_code_ref(jr->ref, ctx);
  }
  if (auto* tern = dynamic_cast<const JavaTernaryExpr*>(e)) {
    // Ternary -> Seq{ __tern = <then>; If{cond, __tern = then,
    // __tern = else}; __tern }. The temp name is unique per source
    // site, so nested ternaries get different slots.
    std::string tmp = synth_name("tern", e->range);
    const Type* t = expr_type(e);
    if (t == nullptr && tern->then_expr != nullptr)
      t = expr_type(tern->then_expr);
    if (t == nullptr) {
      diags_.error("TD-I-102", "三元表达式类型未知（Sema 应已报错）",
                   e->range, ctx.file_path);
      return nullptr;
    }
    auto seq = std::make_unique<HirExpr>();
    seq->kind = HirExpr::Kind::Seq;
    seq->range = e->range;
    seq->type = t;
    auto decl = std::make_unique<HirStmt>();
    decl->kind = HirStmt::Kind::VarDecl;
    decl->range = e->range;
    decl->name = tmp;
    decl->declared_type = t;
    if (tern->then_expr != nullptr) {
      decl->init = lower_expr(tern->then_expr, ctx);
      if (decl->init == nullptr) return nullptr;
    }
    seq->seq_stmts.push_back(std::move(decl));
    auto if_stmt = std::make_unique<HirStmt>();
    if_stmt->kind = HirStmt::Kind::If;
    if_stmt->range = e->range;
    if (tern->cond != nullptr) {
      if_stmt->cond = lower_expr(tern->cond, ctx);
      if (if_stmt->cond == nullptr) return nullptr;
    }
    auto then_block = std::make_unique<HirStmt>();
    then_block->kind = HirStmt::Kind::Block;
    then_block->range = e->range;
    auto then_assign = std::make_unique<HirStmt>();
    then_assign->kind = HirStmt::Kind::Assign;
    then_assign->range = e->range;
    auto then_target = std::make_unique<HirExpr>();
    then_target->kind = HirExpr::Kind::Local;
    then_target->name = tmp;
    then_target->range = e->range;
    then_target->type = t;
    then_assign->target = std::move(then_target);
    if (tern->then_expr != nullptr) {
      then_assign->expr = lower_expr(tern->then_expr, ctx);
      if (then_assign->expr == nullptr) return nullptr;
    }
    then_block->stmts.push_back(std::move(then_assign));
    if_stmt->then_block = std::move(then_block);
    auto else_block = std::make_unique<HirStmt>();
    else_block->kind = HirStmt::Kind::Block;
    else_block->range = e->range;
    auto else_assign = std::make_unique<HirStmt>();
    else_assign->kind = HirStmt::Kind::Assign;
    else_assign->range = e->range;
    auto else_target = std::make_unique<HirExpr>();
    else_target->kind = HirExpr::Kind::Local;
    else_target->name = tmp;
    else_target->range = e->range;
    else_target->type = t;
    else_assign->target = std::move(else_target);
    if (tern->else_expr != nullptr) {
      else_assign->expr = lower_expr(tern->else_expr, ctx);
      if (else_assign->expr == nullptr) return nullptr;
    }
    else_block->stmts.push_back(std::move(else_assign));
    if_stmt->else_block = std::move(else_block);
    seq->seq_stmts.push_back(std::move(if_stmt));
    auto value = std::make_unique<HirExpr>();
    value->kind = HirExpr::Kind::Local;
    value->name = tmp;
    value->range = e->range;
    value->type = t;
    seq->value = std::move(value);
    return seq;
  }
  if (auto* nw = dynamic_cast<const JavaNewExpr*>(e)) {
    if (nw->is_anonymous) {
      return lower_java_anon(*nw, ctx, lower_expr, lower_stmt);
    }
    if (nw->is_array) {
      if (nw->array_init != nullptr) {
        // `new T[] {...}`: array literal -> ArrayCtor.
        auto init = dynamic_cast<const ArrayLiteralExpr*>(nw->array_init);
        if (init == nullptr) {
          diags_.error("TD-I-102", "数组初始化形态超出脱糖范围", e->range,
                       ctx.file_path);
          return nullptr;
        }
        auto out = std::make_unique<HirExpr>();
        out->kind = HirExpr::Kind::ArrayCtor;
        out->range = e->range;
        out->type = expr_type(e);
        for (const AstExpr* el : init->elements) {
          if (el == nullptr) continue;
          auto v = lower_expr(el, ctx);
          if (v == nullptr) return nullptr;
          out->elements.push_back(std::move(v));
        }
        return out;
      }
      // `new T[n]`（第 3 段 W4）：单维长度 -> 带 length 的 ArrayCtor
      // （IR 发 NewArray，长度为运行时值）。`new T[n][]`（后维空）
      // 同为一维 NewArray（元素为 null 数组）；两维以上非空尺寸
      // （new T[n][m]）须嵌套创建，暂报 TD-I-102。
      if (nw->array_sizes.size() == 1 && nw->array_sizes[0] != nullptr) {
        auto len = lower_expr(nw->array_sizes[0], ctx);
        if (len == nullptr) return nullptr;
        auto out = std::make_unique<HirExpr>();
        out->kind = HirExpr::Kind::ArrayCtor;
        out->range = e->range;
        out->type = expr_type(e);
        out->length = std::move(len);
        return out;
      }
      if (!nw->array_sizes.empty() && nw->array_sizes[0] != nullptr) {
        bool only_first = true;
        for (size_t i = 1; i < nw->array_sizes.size(); ++i) {
          if (nw->array_sizes[i] != nullptr) {
            only_first = false;
            break;
          }
        }
        if (only_first) {
          auto len = lower_expr(nw->array_sizes[0], ctx);
          if (len == nullptr) return nullptr;
          auto out = std::make_unique<HirExpr>();
          out->kind = HirExpr::Kind::ArrayCtor;
          out->range = e->range;
          out->type = expr_type(e);
          out->length = std::move(len);
          return out;
        }
      }
      diags_.error("TD-I-102",
                   "new T[n] 数组创建：多维非空尺寸暂不支持（须嵌套创建）",
                   e->range, ctx.file_path);
      return nullptr;
    }
    // Object creation: Create (Alloc only). The <init> call is W4's
    // synthetic-method work; the constructor arguments are lowered and
    // kept on the node so W4 can consume them.
    if (nw->type == nullptr) return nullptr;
    const Type* t = java_type_from_name(nw->type->name);
    if (t == nullptr) {
      diags_.error("TD-I-102",
                   "new 的类型“" + nw->type->name + "”无法解析（Sema "
                   "应已报错）",
                   e->range, ctx.file_path);
      return nullptr;
    }
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::Create;
    out->range = e->range;
    out->type = expr_type(e) != nullptr ? expr_type(e) : t;
    out->target_type = t;
    for (const AstExpr* arg : nw->args) {
      if (arg == nullptr) continue;
      auto a = lower_expr(arg, ctx);
      if (a == nullptr) return nullptr;
      out->args.push_back(std::move(a));
    }
    // <init> 决议（第 3 段 W4）：按实参类型匹配构造器（精确描述符
    // 优先，唯一候选按名+元数兜底——见 resolve_java_method）；记
    // binding_id 供 IR 发 Alloc 后的 CallBinding（invoke-direct）。
    // 结绳类 new 无绑定记录（无构造器决议，沿用旧行为：只 Alloc）。
    // 类有 <init> 记录但无一匹配实参时报 TD-I-102（sema 只按元数
    // 核对，未核类型）；类无 <init> 记录（绑定表不完整，测试表常见）
    // 时沿用旧行为（只 Alloc，不报错）。
    if (const ClassRecord* rec = resolve_java_class(nw->type->name)) {
      auto ctors = bindings_.find_methods_by_name(rec->binary_name, "<init>");
      if (!ctors.empty()) {
        const MethodInfo* ctor =
            resolve_java_method(*rec, "<init>", nw->args);
        if (ctor == nullptr) {
          diags_.error("TD-I-102",
                       "new 的构造器无法唯一决议（实参类型无匹配的 <init>）： " +
                           nw->type->name,
                       e->range, ctx.file_path);
          return nullptr;
        }
        out->is_binding = true;
        out->binding_id = bindings_.binding_id(*rec, "<init>");
      }
    }
    return out;
  }
  if (auto* lam = dynamic_cast<const JavaLambdaExpr*>(e)) {
    return lower_java_lambda(*lam, ctx, lower_expr, lower_stmt);
  }
  if (auto* call = dynamic_cast<const CallExpr*>(e)) {
    // `super.<方法>(...)`（W3 生命周期体内）：Sema 已核对（TD-F-511），
    // 降为 is_super_call 的 Call；其余走 lower_java_call。
    if (call->callee != nullptr) {
      if (auto* fa = dynamic_cast<const FieldAccessExpr*>(call->callee)) {
        if (auto* id = dynamic_cast<const IdentifierExpr*>(fa->object)) {
          if (id->name == "super") {
            return lower_java_super_call(*call, fa->field, ctx, lower_expr);
          }
        }
      }
    }
    return lower_java_call(*call, ctx, lower_expr);
  }
  if (auto* un = dynamic_cast<const UnaryExpr*>(e)) {
    // `++` / `--` have no IR form (the IR Unary case rejects them):
    // desugar to an assignment. Prefix `++x` -> Seq{ x = x + 1; x };
    // postfix `x++` -> Seq{ __post = x; x = x + 1; __post }. The
    // operand is lowered fresh for each use (lower_expr is pure over
    // the AST). Only `++`/`--` reach here from Java code; other unary
    // operators fall through to the HirBuilder's generic path.
    if (un->op == "++" || un->op == "--") {
      if (un->operand == nullptr) return nullptr;
      std::string op = un->op == "++" ? "+" : "-";
      const Type* operand_type = expr_type(un->operand);
      if (operand_type == nullptr) {
        diags_.error("TD-I-102", "自增/自减操作数类型未知（Sema 应已报错）",
                     e->range, ctx.file_path);
        return nullptr;
      }
      auto one = std::make_unique<HirExpr>();
      one->kind = HirExpr::Kind::IntLit;
      one->int_value = 1;
      one->range = e->range;
      one->type = operand_type;
      auto new_value = std::make_unique<HirExpr>();
      new_value->kind = HirExpr::Kind::Binary;
      new_value->name = op;
      new_value->range = e->range;
      new_value->object = lower_expr(un->operand, ctx);
      new_value->rhs = std::move(one);
      new_value->type = operand_type;
      if (new_value->object == nullptr) return nullptr;
      // Store statement: Assign for locals/fields, StoreElem for
      // array elements.
      std::unique_ptr<HirStmt> store;
      if (auto* ix = dynamic_cast<const IndexExpr*>(un->operand)) {
        store = std::make_unique<HirStmt>();
        store->kind = HirStmt::Kind::StoreElem;
        store->range = e->range;
        if (ix->object != nullptr)
          store->target = lower_expr(ix->object, ctx);
        if (ix->index != nullptr)
          store->index = lower_expr(ix->index, ctx);
        store->expr = std::move(new_value);
        if (store->target == nullptr || store->index == nullptr)
          return nullptr;
      } else {
        store = std::make_unique<HirStmt>();
        store->kind = HirStmt::Kind::Assign;
        store->range = e->range;
        store->target = lower_expr(un->operand, ctx);
        store->expr = std::move(new_value);
        if (store->target == nullptr) return nullptr;
      }
      auto seq = std::make_unique<HirExpr>();
      seq->kind = HirExpr::Kind::Seq;
      seq->range = e->range;
      seq->type = operand_type;
      if (un->is_postfix) {
        std::string tmp = synth_name("post", e->range);
        auto decl = std::make_unique<HirStmt>();
        decl->kind = HirStmt::Kind::VarDecl;
        decl->range = e->range;
        decl->name = tmp;
        decl->declared_type = operand_type;
        decl->init = lower_expr(un->operand, ctx);
        if (decl->init == nullptr) return nullptr;
        seq->seq_stmts.push_back(std::move(decl));
        seq->seq_stmts.push_back(std::move(store));
        auto value = std::make_unique<HirExpr>();
        value->kind = HirExpr::Kind::Local;
        value->name = tmp;
        value->range = e->range;
        value->type = operand_type;
        seq->value = std::move(value);
      } else {
        seq->seq_stmts.push_back(std::move(store));
        seq->value = lower_expr(un->operand, ctx);
        if (seq->value == nullptr) return nullptr;
      }
      return seq;
    }
  }
  // Shared nodes (literals / identifiers / binary / unary / cast /
  // belongs / index / field access): the HirBuilder's generic path.
  // Note: lower_stmt is unused here; kept for the symmetric signature
  // (lambda bodies need it in W3).
  (void)lower_stmt;
  return lower_expr(e, ctx);
}

}  // namespace tiedirect
