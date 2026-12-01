// desugar.cpp -- Desugaring rules.
#include "desugar.h"

#include <cctype>
#include <utility>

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

std::unique_ptr<HirExpr> Desugar::lower_code_ref(const CodeRef& ref,
                                                 const LowerCtx& ctx) {
  auto out = std::make_unique<HirExpr>();
  out->range = ref.range;
  out->type = code_ref_type(ref);
  out->code_ref = &ref;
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
  for (const std::string& a : arg_texts) {
    if (a.empty()) continue;
    if (a.front() == '#') {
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
  // Binding lookup for the call itself: receiver class -> binding record.
  if (data->binding_id.empty() && data->receiver_symbol != nullptr) {
    const Symbol* recv_cls = data->receiver_symbol;
    if (recv_cls->kind == SymbolKind::Class) {
      if (const ClassRecord* rec =
              bindings_.find_class(recv_cls->qualified_name)) {
        if (bindings_.find_method(*rec, method) != nullptr)
          data->binding_id = bindings_.binding_id(*rec, method);
      }
    }
  }
  if (data->binding_id.empty() && ctx.cls != nullptr) {
    // #this receiver: the enclosing class may be a binding class.
    if (const ClassRecord* rec =
            bindings_.find_class(ctx.cls->qualified_name)) {
      if (bindings_.find_method(*rec, method) != nullptr)
        data->binding_id = bindings_.binding_id(*rec, method);
    }
  }
  auto stmt = std::make_unique<HirStmt>();
  stmt->kind = HirStmt::Kind::CodeCall;
  stmt->range = code.range;
  stmt->code_call = std::move(data);
  return stmt;
}

}  // namespace tiedirect
