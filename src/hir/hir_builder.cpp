// hir_builder.cpp -- Annotated AST -> HIR.
#include "hir_builder.h"

#include <algorithm>
#include <utility>

#include "sema/ast_util.h"

namespace tiedirect {

HirBuilder::HirBuilder(const std::vector<SemaFile>& files,
                       SymbolTable& table,
                       const std::vector<GenericInstantiation>&
                           generic_requests,
                       const BindingTable& bindings, Diagnostics& diags,
                       const std::string& module_name)
    : files_(files),
      table_(table),
      generic_requests_(generic_requests),
      bindings_(bindings),
      diags_(diags),
      module_name_(module_name),
      checker_(table_, table_.interner(), diags_),
      module_(std::make_unique<HirModule>()),
      desugar_(table_, table_.interner(), bindings_, *module_, diags_) {}

std::unique_ptr<HirModule> HirBuilder::build() {
  if (module_name_.empty() && !files_.empty() && files_[0].unit != nullptr &&
      files_[0].unit->package != nullptr)
    module_->module_name = files_[0].unit->package->name;
  else
    module_->module_name = module_name_;
  // file_id -> relative path, indexed by the driver-assigned file id.
  for (const SemaFile& file : files_) module_->files.push_back(file.file_path);

  for (const SemaFile& file : files_) {
    if (file.unit == nullptr) continue;
    for (ClassDecl* cls : file.unit->classes) {
      if (cls == nullptr) continue;
      if (cls->is_compiled_out || decl_symbol(cls) == nullptr) continue;
      auto hc = lower_class(*cls, *file.unit, file.file_path, "", {});
      if (hc != nullptr) module_->classes.push_back(std::move(hc));
    }
  }
  // Generic expansion: one concrete class per instantiation request.
  for (const GenericInstantiation& req : generic_requests_) {
    const ClassDecl* generic_decl =
        find_class_decl(req.generic_qualified_name);
    if (generic_decl == nullptr) continue;
    std::map<std::string, const Type*> subst;
    for (size_t i = 0; i < generic_decl->generic_params.size() &&
                       i < req.type_args.size();
         ++i)
      subst[generic_decl->generic_params[i].name] = req.type_args[i];
    // The request's source file: the file that declared the generic.
    const AstCompilationUnit* owner_unit = nullptr;
    std::string owner_path;
    for (const SemaFile& f : files_) {
      if (f.unit == nullptr) continue;
      for (ClassDecl* c : f.unit->classes) {
        if (c != nullptr && c->qualified_name == req.generic_qualified_name) {
          owner_unit = f.unit;
          owner_path = f.file_path;
        }
      }
    }
    if (owner_unit == nullptr) continue;
    auto hc = lower_class(*generic_decl, *owner_unit, owner_path,
                          req.concrete_name, subst);
    if (hc != nullptr) module_->classes.push_back(std::move(hc));
  }
  if (failed_) return nullptr;
  return std::move(module_);
}

const ClassDecl* HirBuilder::find_class_decl(
    const std::string& qualified_name) const {
  for (const SemaFile& file : files_) {
    if (file.unit == nullptr) continue;
    for (ClassDecl* c : file.unit->classes)
      if (c != nullptr && c->qualified_name == qualified_name) return c;
  }
  return nullptr;
}

bool HirBuilder::is_window_class(const Symbol* cls) const {
  if (cls == nullptr) return false;
  for (const Symbol* c = cls; c != nullptr; c = c->base_class) {
    if (c->qualified_name == "窗口" || c->qualified_name == "活动" ||
        c->name == "窗口" || c->name == "活动")
      return true;
  }
  return false;
}

bool HirBuilder::class_has_init(const std::string& qualified_name) const {
  return classes_with_init_.count(qualified_name) != 0;
}

// 收集语句树内的生命周期覆写声明（第 3 段 W3）：方法体 @code 块内
// 的声明是方法体的直接子语句（或含它的 BlockStmt 的子语句）；为稳
// 妥起见递归进复合语句（If/循环/Match/Java if/for/while/try）。
void collect_lifecycle_methods(
    const AstStmt* s, std::vector<const JavaLifecycleMethod*>* out) {
  if (s == nullptr) return;
  if (auto* lm = dynamic_cast<const JavaLifecycleMethod*>(s)) {
    out->push_back(lm);
    return;
  }
  if (auto* b = dynamic_cast<const BlockStmt*>(s)) {
    for (const AstStmt* sub : b->stmts) collect_lifecycle_methods(sub, out);
    return;
  }
  if (auto* is = dynamic_cast<const IfStmt*>(s)) {
    collect_lifecycle_methods(is->then_block, out);
    for (const auto& ei : is->else_ifs)
      collect_lifecycle_methods(ei.block, out);
    collect_lifecycle_methods(is->else_block, out);
    return;
  }
  if (auto* l = dynamic_cast<const LoopStmt*>(s)) {
    collect_lifecycle_methods(l->body, out);
    return;
  }
  if (auto* m = dynamic_cast<const MatchStmt*>(s)) {
    for (const auto& arm : m->arms)
      collect_lifecycle_methods(arm.block, out);
    collect_lifecycle_methods(m->else_block, out);
    return;
  }
  if (auto* jis = dynamic_cast<const JavaIfStmt*>(s)) {
    collect_lifecycle_methods(jis->then_block, out);
    for (const auto& ei : jis->else_ifs)
      collect_lifecycle_methods(ei.block, out);
    collect_lifecycle_methods(jis->else_block, out);
    return;
  }
  if (auto* jf = dynamic_cast<const JavaForStmt*>(s)) {
    collect_lifecycle_methods(jf->body, out);
    return;
  }
  if (auto* jw = dynamic_cast<const JavaWhileStmt*>(s)) {
    collect_lifecycle_methods(jw->body, out);
    return;
  }
  if (auto* jdw = dynamic_cast<const JavaDoWhileStmt*>(s)) {
    collect_lifecycle_methods(jdw->body, out);
    return;
  }
  if (auto* jt = dynamic_cast<const JavaTryStmt*>(s)) {
    collect_lifecycle_methods(jt->try_block, out);
    for (const auto& c : jt->catches) collect_lifecycle_methods(c.block, out);
    collect_lifecycle_methods(jt->finally_block, out);
    return;
  }
}

std::unique_ptr<HirClass> HirBuilder::lower_class(
    const ClassDecl& cls, const AstCompilationUnit& unit,
    const std::string& file_path, const std::string& concrete_name,
    const std::map<std::string, const Type*>& subst) {
  const Symbol* cls_sym = decl_symbol(&cls);
  auto hc = std::make_unique<HirClass>();
  hc->qualified_name =
      concrete_name.empty() ? cls.qualified_name : concrete_name;
  hc->base_name = cls_sym != nullptr && cls_sym->base_class != nullptr
                      ? cls_sym->base_class->qualified_name
                      : "";
  hc->is_binding = cls.is_binding;
  hc->binding_binary_name = cls.binding_binary_name;
  hc->range = cls.range;

  LowerCtx ctx;
  ctx.cls = cls_sym;
  ctx.subst = subst;
  ctx.file_path = file_path;
  ctx.unit = &unit;
  ctx.class_qualified_name = hc->qualified_name;

  // Fields (skip compiled-out: they have no symbol).
  for (AstNode* member : cls.members) {
    auto* f = dynamic_cast<VarDecl*>(member);
    if (f == nullptr) continue;
    if (cls_sym != nullptr &&
        table_.lookup_field(cls_sym, f->name) == nullptr)
      continue;
    HirField hf;
    hf.name = f->name;
    hf.range = f->range;
    if (f->type != nullptr) {
      NameContext nctx{&unit, cls_sym, nullptr, file_path};
      const Type* t = checker_.resolve_type_ref(*f->type, nctx);
      hf.type = desugar_.subst_type(t, ctx);
    } else {
      hf.type = desugar_.subst_type(decl_type(f), ctx);
    }
    if (f->init != nullptr) hf.init = lower_expr(f->init, ctx);
    hc->fields.push_back(std::move(hf));
  }
  // Definition events (numbered from 1 by Sema).
  for (AstNode* member : cls.members) {
    auto* e = dynamic_cast<DefineEventDecl*>(member);
    if (e == nullptr) continue;
    HirEvent he;
    he.name = e->name;
    he.number = e->number;
    if (decl_symbol(e) != nullptr) {
      he.signature = decl_symbol(e)->signature;
      // Substitute generic parameters for concrete clones.
      for (auto& p : he.signature.params)
        p.type = desugar_.subst_type(p.type, ctx);
      he.signature.return_type =
          desugar_.subst_type(he.signature.return_type, ctx);
    }
    hc->events.push_back(he);
  }
  // Event blocks also register an event entry on the implementing class
  // (deduped against 定义事件 above): the IR event table and the
  // backend dispatch lookup key off HirClass.events, and a handler whose
  // event lives only on a base class (@虚拟事件) would otherwise have
  // no entry on this class. The number comes from Sema (base-chain
  // lookup); the signature comes from the defining method/event.
  for (AstNode* member : cls.members) {
    auto* eb = dynamic_cast<EventBlockDecl*>(member);
    if (eb == nullptr) continue;
    bool exists = false;
    for (const HirEvent& he : hc->events)
      if (he.name == eb->event_name) exists = true;
    if (exists) continue;
    HirEvent he;
    he.name = eb->event_name;
    he.number = eb->resolved_event_number;
    // Defining symbol: the @虚拟事件 method or 定义事件 on the target
    // class (base chain included).
    const Type* target_type =
        eb->target != nullptr ? expr_type(eb->target) : nullptr;
    const Type* base =
        target_type != nullptr && target_type->nullable
            ? target_type->non_nullable(table_.interner())
            : target_type;
    if (base != nullptr && base->kind == TypeKind::Class) {
      if (const Symbol* target_cls =
              table_.lookup_class(base->qualified_name)) {
        for (const Symbol* d :
             table_.lookup_member(target_cls, eb->event_name)) {
          if (d->kind == SymbolKind::Event ||
              (d->kind == SymbolKind::Method && d->is_virtual_event)) {
            he.signature = d->signature;
            for (auto& p : he.signature.params)
              p.type = desugar_.subst_type(p.type, ctx);
            he.signature.return_type =
                desugar_.subst_type(he.signature.return_type, ctx);
            break;
          }
        }
      }
    }
    hc->events.push_back(he);
  }

  // Class init function: event registrations + @组件配置 code.
  std::vector<std::unique_ptr<HirStmt>> init_stmts;
  for (AstNode* member : cls.members) {
    auto* eb = dynamic_cast<EventBlockDecl*>(member);
    if (eb == nullptr) continue;
    auto reg = std::make_unique<HirStmt>();
    reg->kind = HirStmt::Kind::RegisterEvent;
    reg->range = eb->range;
    if (eb->target != nullptr) {
      const Symbol* target_sym = expr_symbol(eb->target);
      if (target_sym != nullptr && target_sym->kind == SymbolKind::Class) {
        // `事件 主窗口:创建完毕()` names the class itself; registration
        // in __td_init passes the instance being created (this), not
        // the class name (which has no slot as a value, D-INT-10).
        auto self = std::make_unique<HirExpr>();
        self->kind = HirExpr::Kind::Local;
        self->range = eb->target->range;
        self->name = "本对象";
        self->type = ctx.cls != nullptr ? ctx.cls->type : nullptr;
        reg->event_target = std::move(self);
      } else {
        reg->event_target = lower_expr(eb->target, ctx);
      }
    }
    reg->event_number = eb->resolved_event_number;
    reg->handler_name = eb->handler_qualified_name;
    init_stmts.push_back(std::move(reg));
  }
  for (AstNode* member : cls.members) {
    auto* f = dynamic_cast<VarDecl*>(member);
    if (f == nullptr) continue;
    const Annotation* cfg = find_annotation(f->annotations, "组件配置");
    if (cfg == nullptr) continue;
    const Symbol* comp_cls = nullptr;
    const Type* field_type = nullptr;
    for (const HirField& hf : hc->fields)
      if (hf.name == f->name) field_type = hf.type;
    if (field_type != nullptr) {
      const Type* base = field_type->nullable
                             ? field_type->non_nullable(table_.interner())
                             : field_type;
      if (base->kind == TypeKind::Class)
        comp_cls = table_.lookup_class(base->qualified_name);
    }
    // Parent layout class (from the 父布局=<field> entry, if any).
    const Symbol* parent_cls = nullptr;
    for (const std::string& arg : annotation_args_texts(*cfg)) {
      size_t eq = arg.find('=');
      if (eq == std::string::npos) continue;
      std::string key = arg.substr(0, eq);
      size_t a = key.find_first_not_of(" \t");
      size_t b = key.find_last_not_of(" \t");
      if (a == std::string::npos) continue;
      key = key.substr(a, b - a + 1);
      if (key != "父布局") continue;
      std::string parent_field = arg.substr(eq + 1);
      size_t pa = parent_field.find_first_not_of(" \t");
      size_t pb = parent_field.find_last_not_of(" \t");
      if (pa != std::string::npos)
        parent_field = parent_field.substr(pa, pb - pa + 1);
      for (const HirField& hf : hc->fields) {
        if (hf.name != parent_field || hf.type == nullptr) continue;
        const Type* pb2 = hf.type->nullable
                              ? hf.type->non_nullable(table_.interner())
                              : hf.type;
        if (pb2->kind == TypeKind::Class)
          parent_cls = table_.lookup_class(pb2->qualified_name);
      }
    }
    std::vector<std::unique_ptr<HirStmt>> cfg_stmts =
        desugar_.desugar_component_config(
            *f, field_type, comp_cls, parent_cls,
            [this](const AstExpr* e, const LowerCtx& c) {
              return lower_expr(e, c);
            },
            is_window_class(cls_sym), ctx);
    for (auto& s : cfg_stmts) init_stmts.push_back(std::move(s));
  }
  if (!init_stmts.empty()) {
    auto init_fn = std::make_unique<HirFunction>();
    init_fn->qualified_name = hc->qualified_name + ".__td_init";
    init_fn->class_name = hc->qualified_name;
    init_fn->is_init = true;
    init_fn->range = cls.range;
    init_fn->signature.name = "__td_init";
    init_fn->signature.qualified_name = init_fn->qualified_name;
    init_fn->signature.return_type = table_.interner().void_type();
    init_fn->signature.has_this = true;
    init_fn->signature.this_type =
        table_.interner().class_type(hc->qualified_name);
    init_fn->param_names.push_back("本对象");  // slot 0 is `this` (HIR rule)
    for (auto& s : init_stmts) init_fn->body.push_back(std::move(s));
    classes_with_init_.insert(hc->qualified_name);
    hc->init_function = std::move(init_fn);
  }

  // Methods, in the A2 emission order: plain methods first (declaration
  // order), then property reads, then property writes; event-block
  // handlers follow in their own pass below. The golden files pin this
  // order (property_rewrite: 读 before 取标题).
  for (AstNode* member : cls.members) {
    if (auto* m = dynamic_cast<MethodDecl*>(member)) {
      auto fn = lower_method(*m, cls_sym, unit, file_path, ctx);
      if (fn != nullptr) hc->methods.push_back(std::move(fn));
    }
  }
  for (AstNode* member : cls.members) {
    if (auto* pr = dynamic_cast<PropertyReadDecl*>(member)) {
      auto fn = lower_property_read(*pr, cls_sym, unit, file_path, ctx);
      if (fn != nullptr) hc->methods.push_back(std::move(fn));
    }
  }
  for (AstNode* member : cls.members) {
    if (auto* pw = dynamic_cast<PropertyWriteDecl*>(member)) {
      auto fn = lower_property_write(*pw, cls_sym, unit, file_path, ctx);
      if (fn != nullptr) hc->methods.push_back(std::move(fn));
    }
  }
  // Event blocks -> handler functions.
  for (AstNode* member : cls.members) {
    auto* eb = dynamic_cast<EventBlockDecl*>(member);
    if (eb == nullptr) continue;
    LowerCtx ectx = ctx;
    auto fn = desugar_.desugar_event_block(
        *eb, cls,
        [this](const AstStmt* s, const LowerCtx& c) {
          return lower_stmt(s, c);
        },
        [this](const AstExpr* e, const LowerCtx& c) {
          return lower_expr(e, c);
        },
        ectx);
    if (fn == nullptr) {
      failed_ = true;
      continue;
    }
    // Fill the handler signature from the definition event (or the
    // @虚拟事件 method when the event is declared that way).
    const Symbol* target_cls = nullptr;
    if (eb->target != nullptr && expr_type(eb->target) != nullptr) {
      const Type* bt = expr_type(eb->target)->nullable
                           ? expr_type(eb->target)->non_nullable(
                                 table_.interner())
                           : expr_type(eb->target);
      if (bt->kind == TypeKind::Class)
        target_cls = table_.lookup_class(bt->qualified_name);
    }
    if (target_cls != nullptr) {
      for (const Symbol* d : table_.lookup_member(target_cls, eb->event_name)) {
        if (d->kind != SymbolKind::Event &&
            !(d->kind == SymbolKind::Method && d->is_virtual_event))
          continue;
        fn->signature = d->signature;
        fn->signature.name = fn->qualified_name;
        fn->signature.qualified_name = fn->qualified_name;
        // param_names[0] is `本对象` (the implicit this); the event
        // parameters start at param_names[1].
        for (size_t i = 0; i < fn->signature.params.size() &&
                           i + 1 < fn->param_names.size();
             ++i)
          fn->signature.params[i].name = fn->param_names[i + 1];
        break;
      }
    }
    fn->signature.has_this = true;
    fn->signature.this_type =
        table_.interner().class_type(hc->qualified_name);
    hc->methods.push_back(std::move(fn));
  }
  // 生命周期覆写方法（第 3 段 W3）：类体 @code 块（直接的
  // JavaLifecycleMethod 成员，或含它的 BlockStmt 成员）与方法体 @code
  // 块内的声明，降为带 is_lifecycle_override 标志的同名方法（DEX 侧
  // 直接发射到 TieDirectActivity，不进合成方法）。Sema 已核对归属与
  // 签名（TD-F-511）；此处失败即 TD-I-102。
  {
    std::vector<const JavaLifecycleMethod*> lifecycle_methods;
    for (AstNode* member : cls.members) {
      if (auto* lm = dynamic_cast<JavaLifecycleMethod*>(member)) {
        lifecycle_methods.push_back(lm);
      } else if (auto* b = dynamic_cast<BlockStmt*>(member)) {
        collect_lifecycle_methods(b, &lifecycle_methods);
      } else if (auto* m = dynamic_cast<MethodDecl*>(member)) {
        collect_lifecycle_methods(m->body, &lifecycle_methods);
      } else if (auto* pr = dynamic_cast<PropertyReadDecl*>(member)) {
        collect_lifecycle_methods(pr->body, &lifecycle_methods);
      } else if (auto* pw = dynamic_cast<PropertyWriteDecl*>(member)) {
        collect_lifecycle_methods(pw->body, &lifecycle_methods);
      }
    }
    for (const JavaLifecycleMethod* lm : lifecycle_methods) {
      auto fn = desugar_.desugar_lifecycle_override(
          *lm, ctx,
          [this](const AstStmt* s, const LowerCtx& c) {
            return lower_stmt(s, c);
          });
      if (fn == nullptr) {
        failed_ = true;
        continue;
      }
      hc->methods.push_back(std::move(fn));
    }
  }
  if (failed_) return nullptr;
  return hc;
}

std::unique_ptr<HirFunction> HirBuilder::lower_method(
    const MethodDecl& m, const Symbol* cls_sym,
    const AstCompilationUnit& unit, const std::string& file_path,
    const LowerCtx& ctx) {
  (void)cls_sym;  // the owning class lives on ctx.cls
  if (decl_symbol(&m) == nullptr) return nullptr;  // compiled-out / error
  if (m.is_placeholder) return nullptr;            // `= ...`: no IR
  if (m.has_await) {
    // §2.4 #4 / §3.10: an async method must not reach IR unexpanded.
    diags_.error("TD-F-306",
                 "暂不支持：异步方法（完整协程在第 4 阶段以后；第 1 阶段"
                 "只接受标注）",
                 m.range, file_path);
    failed_ = true;
    return nullptr;
  }
  return lower_callable(decl_symbol(&m), m.params, m.return_type, m.body,
                        m.is_single_line, unit, file_path, ctx);
}

std::unique_ptr<HirFunction> HirBuilder::lower_property_read(
    const PropertyReadDecl& p, const Symbol* cls_sym,
    const AstCompilationUnit& unit, const std::string& file_path,
    const LowerCtx& ctx) {
  if (decl_symbol(&p) == nullptr) return nullptr;
  if (p.has_await) {
    diags_.error("TD-F-306",
                 "暂不支持：异步方法（完整协程在第 4 阶段以后；第 1 阶段"
                 "只接受标注）",
                 p.range, file_path);
    failed_ = true;
    return nullptr;
  }
  // Property reads lower as methods named 取<属性名>.
  auto fn = lower_callable(decl_symbol(&p), {}, p.return_type, p.body,
                           false, unit, file_path, ctx);
  if (fn != nullptr) {
    std::string base = fn->qualified_name;
    size_t dot = base.rfind('.');
    fn->qualified_name =
        (dot == std::string::npos ? base : base.substr(0, dot + 1)) +
        "取" + p.name;
    fn->signature.name = "取" + p.name;
    fn->signature.qualified_name = fn->qualified_name;
  }
  (void)cls_sym;
  return fn;
}

std::unique_ptr<HirFunction> HirBuilder::lower_property_write(
    const PropertyWriteDecl& p, const Symbol* cls_sym,
    const AstCompilationUnit& unit, const std::string& file_path,
    const LowerCtx& ctx) {
  if (decl_symbol(&p) == nullptr) return nullptr;
  if (p.has_await) {
    diags_.error("TD-F-306",
                 "暂不支持：异步方法（完整协程在第 4 阶段以后；第 1 阶段"
                 "只接受标注）",
                 p.range, file_path);
    failed_ = true;
    return nullptr;
  }
  // Property writes lower as methods named 置<属性名>.
  auto fn = lower_callable(decl_symbol(&p), {p.param}, nullptr, p.body,
                           false, unit, file_path, ctx);
  if (fn != nullptr) {
    std::string base = fn->qualified_name;
    size_t dot = base.rfind('.');
    fn->qualified_name =
        (dot == std::string::npos ? base : base.substr(0, dot + 1)) +
        "置" + p.name;
    fn->signature.name = "置" + p.name;
    fn->signature.qualified_name = fn->qualified_name;
  }
  (void)cls_sym;
  return fn;
}

std::unique_ptr<HirFunction> HirBuilder::lower_callable(
    const Symbol* sym, const std::vector<Param>& params,
    TypeRef* return_type, AstStmt* body, bool is_single_line,
    const AstCompilationUnit& unit, const std::string& file_path,
    const LowerCtx& ctx) {
  // unit/file_path are informational here: the lowered function records
  // ranges on its own nodes; diagnostics use ctx.file_path.
  (void)unit;
  (void)file_path;
  auto fn = std::make_unique<HirFunction>();
  fn->qualified_name =
      (ctx.cls != nullptr ? ctx.cls->qualified_name : std::string("")) +
      "." + sym->name;
  fn->class_name = ctx.cls != nullptr ? ctx.cls->qualified_name : "";
  fn->range = sym->range;
  fn->is_static = sym->is_static;
  fn->signature = sym->signature;
  fn->signature.name = sym->name;
  fn->signature.qualified_name = fn->qualified_name;
  for (auto& p : fn->signature.params)
    p.type = desugar_.subst_type(p.type, ctx);
  fn->signature.return_type =
      desugar_.subst_type(fn->signature.return_type, ctx);
  if (fn->signature.has_this)
    fn->signature.this_type = table_.interner().class_type(
        ctx.class_qualified_name.empty()
            ? (ctx.cls != nullptr ? ctx.cls->qualified_name
                                  : std::string(""))
            : ctx.class_qualified_name);
  for (const Param& p : params) fn->param_names.push_back(p.name);
  // HIR calling convention: instance methods carry `本对象` as
  // param_names[0] (the signature's params exclude the implicit this).
  // The IR builder relies on this (slot 0 is `this`).
  if (fn->signature.has_this)
    fn->param_names.insert(fn->param_names.begin(), "本对象");

  LowerCtx mctx = ctx;
  mctx.method = sym;
  mctx.return_type = fn->signature.return_type;
  if (is_single_line && body != nullptr) {
    auto* ret = dynamic_cast<ReturnStmt*>(body);
    AstExpr* value_expr = ret != nullptr ? ret->expr : nullptr;
    if (value_expr == nullptr) return fn;
    auto value = lower_expr(value_expr, mctx);
    if (value == nullptr) {
      failed_ = true;
      return nullptr;
    }
    value = apply_conversion(std::move(value), value_expr->conversion_step,
                             expr_converter(value_expr),
                             fn->signature.return_type, body->range);
    auto ret_stmt = std::make_unique<HirStmt>();
    ret_stmt->kind = HirStmt::Kind::Return;
    ret_stmt->range = body->range;
    ret_stmt->expr = std::move(value);
    fn->body.push_back(std::move(ret_stmt));
    return fn;
  }
  if (body == nullptr) return fn;
  auto lowered_body = lower_stmt(body, mctx);
  if (lowered_body == nullptr) {
    failed_ = true;
    return nullptr;
  }
  if (lowered_body->kind == HirStmt::Kind::Block) {
    for (auto& s : lowered_body->stmts) fn->body.push_back(std::move(s));
  } else {
    fn->body.push_back(std::move(lowered_body));
  }
  (void)return_type;
  return fn;
}

std::unique_ptr<HirExpr> HirBuilder::apply_conversion(
    std::unique_ptr<HirExpr> value, int step, const Symbol* converter,
    const Type* target_type, SourceRange range) {
  if (value == nullptr) return nullptr;
  switch (static_cast<ConversionStep>(step)) {
    case ConversionStep::None:
    case ConversionStep::Exact:
    case ConversionStep::Inherit:
      return value;  // no instruction needed
    case ConversionStep::Numeric: {
      auto cast = std::make_unique<HirExpr>();
      cast->kind = HirExpr::Kind::Cast;
      cast->range = range;
      cast->type = target_type;
      cast->target_type = target_type;
      cast->object = std::move(value);
      return cast;
    }
    case ConversionStep::UserDefined: {
      auto call = std::make_unique<HirExpr>();
      call->kind = HirExpr::Kind::Call;
      call->range = range;
      call->type = target_type;
      call->callee = converter;
      if (converter != nullptr) {
        call->signature = converter->signature;
        call->name = converter->name;
        call->is_static_call = converter->is_static;
        call->is_virtual = !converter->is_static;
        if (!converter->is_static) call->object = std::move(value);
      }
      if (converter != nullptr && converter->is_static)
        call->args.push_back(std::move(value));
      return call;
    }
    case ConversionStep::EqConstruct:
    case ConversionStep::TupleConstruct: {
      auto call = std::make_unique<HirExpr>();
      call->kind = HirExpr::Kind::Call;
      call->range = range;
      call->type = target_type;
      call->callee = converter;
      if (converter != nullptr) {
        call->signature = converter->signature;
        call->name = converter->name;
        call->is_static_call = true;
      }
      if (value != nullptr && value->kind == HirExpr::Kind::Tuple) {
        for (auto& el : value->elements)
          call->args.push_back(std::move(el));
      } else if (value != nullptr) {
        call->args.push_back(std::move(value));
      }
      return call;
    }
    case ConversionStep::ValueOutput: {
      auto call = std::make_unique<HirExpr>();
      call->kind = HirExpr::Kind::Call;
      call->range = range;
      call->type = target_type;
      call->is_builtin = true;
      call->builtin_name = "td_to_text";
      call->args.push_back(std::move(value));
      return call;
    }
  }
  return value;
}

std::unique_ptr<HirStmt> HirBuilder::lower_stmt(const AstStmt* s,
                                                const LowerCtx& ctx) {
  if (s == nullptr) return nullptr;
  if (auto* b = dynamic_cast<const BlockStmt*>(s)) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::Block;
    out->range = s->range;
    for (const AstStmt* sub : b->stmts) {
      auto l = lower_stmt(sub, ctx);
      if (l != nullptr) out->stmts.push_back(std::move(l));
    }
    return out;
  }
  if (auto* vd = dynamic_cast<const VarDecl*>(s)) {
    return lower_var_decl(*vd, ctx, false);
  }
  if (auto* cd = dynamic_cast<const ConstDecl*>(s)) {
    return lower_var_decl(*cd, ctx, true);
  }
  if (auto* es = dynamic_cast<const ExprStmt*>(s)) {
    if (es->expr == nullptr) return nullptr;
    // Assignment / property-write statements lower to Assign / Call.
    if (auto* bin = dynamic_cast<BinaryExpr*>(es->expr)) {
      if (bin->op == BinaryOp::Assign) {
        auto lowered = lower_assign_stmt(*bin, ctx);
        if (lowered == nullptr) failed_ = true;
        return lowered;
      }
    }
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::ExprStmt;
    out->range = s->range;
    out->expr = lower_expr(es->expr, ctx);
    if (out->expr == nullptr) {
      failed_ = true;
      return nullptr;
    }
    return out;
  }
  if (auto* rs = dynamic_cast<const ReturnStmt*>(s)) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::Return;
    out->range = s->range;
    if (rs->expr != nullptr) {
      auto value = lower_expr(rs->expr, ctx);
      if (value == nullptr) {
        failed_ = true;
        return nullptr;
      }
      value = apply_conversion(std::move(value), rs->expr->conversion_step,
                               expr_converter(rs->expr), ctx.return_type,
                               rs->expr->range);
      out->expr = std::move(value);
    }
    return out;
  }
  if (auto* is = dynamic_cast<const IfStmt*>(s)) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::If;
    out->range = s->range;
    if (is->cond != nullptr) out->cond = lower_expr(is->cond, ctx);
    if (is->then_block != nullptr)
      out->then_block = lower_stmt(is->then_block, ctx);
    for (const auto& ei : is->else_ifs) {
      HirStmt::ElseIf h;
      if (ei.cond != nullptr) h.cond = lower_expr(ei.cond, ctx);
      if (ei.block != nullptr) h.block = lower_stmt(ei.block, ctx);
      out->else_ifs.push_back(std::move(h));
    }
    if (is->else_block != nullptr)
      out->else_block = lower_stmt(is->else_block, ctx);
    return out;
  }
  if (auto* ms = dynamic_cast<const MatchStmt*>(s)) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::Match;
    out->range = s->range;
    if (ms->scrutinee != nullptr)
      out->scrutinee = lower_expr(ms->scrutinee, ctx);
    for (const auto& arm : ms->arms) {
      HirStmt::Arm ha;
      for (const AstExpr* p : arm.patterns)
        ha.patterns.push_back(lower_expr(p, ctx));
      if (arm.block != nullptr) ha.block = lower_stmt(arm.block, ctx);
      out->arms.push_back(std::move(ha));
    }
    if (ms->else_block != nullptr)
      out->else_block = lower_stmt(ms->else_block, ctx);
    return out;
  }
  if (auto* ls = dynamic_cast<const LoopStmt*>(s)) {
    return desugar_.desugar_loop(
        *ls,
        [this](const AstExpr* e, const LowerCtx& c) {
          return lower_expr(e, c);
        },
        [this](const AstStmt* st, const LowerCtx& c) {
          return lower_stmt(st, c);
        },
        ctx);
  }
  if (dynamic_cast<const BreakStmt*>(s) != nullptr) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::Break;
    out->range = s->range;
    return out;
  }
  if (dynamic_cast<const ContinueStmt*>(s) != nullptr) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::Continue;
    out->range = s->range;
    return out;
  }
  if (dynamic_cast<const SubscribeEventStmt*>(s) != nullptr) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::Subscribe;
    out->range = s->range;
    return out;
  }
  if (auto* cs = dynamic_cast<const CodeStmt*>(s)) {
    auto lowered = desugar_.desugar_code(*cs, ctx);
    if (lowered == nullptr) failed_ = true;
    return lowered;
  }
  // ---- @code Java 子集（第 3 段 W2）----
  // 生命周期覆写（W3）：方法体 @code 块内的声明不在此方法的 HIR 体
  // 内（它是类的一个方法）；lower_class 收集方法体与类体中的声明并
  // 降为带 is_lifecycle_override 标志的 HirFunction。此处跳过。
  if (dynamic_cast<const JavaLifecycleMethod*>(s) != nullptr) {
    return nullptr;
  }
  if (dynamic_cast<const JavaTryStmt*>(s) != nullptr ||
      dynamic_cast<const JavaThrowStmt*>(s) != nullptr ||
      dynamic_cast<const JavaVarDecl*>(s) != nullptr ||
      dynamic_cast<const JavaExprStmt*>(s) != nullptr ||
      dynamic_cast<const JavaReturnStmt*>(s) != nullptr ||
      dynamic_cast<const JavaIfStmt*>(s) != nullptr ||
      dynamic_cast<const JavaForStmt*>(s) != nullptr ||
      dynamic_cast<const JavaWhileStmt*>(s) != nullptr ||
      dynamic_cast<const JavaDoWhileStmt*>(s) != nullptr ||
      dynamic_cast<const JavaBreakStmt*>(s) != nullptr ||
      dynamic_cast<const JavaContinueStmt*>(s) != nullptr) {
    auto lowered = desugar_.desugar_java_stmt(
        s, ctx,
        [this](const AstExpr* e, const LowerCtx& c) {
          return lower_expr(e, c);
        },
        [this](const AstStmt* st, const LowerCtx& c) {
          return lower_stmt(st, c);
        });
    if (lowered == nullptr) failed_ = true;
    return lowered;
  }
  // EventBlockDecl inside a method body never reaches HIR: sema
  // reports TD-F-312 (stage-2 §4 item 2, S2-N25). The old silent-drop
  // branch is deleted; an EventBlockDecl here is a lowering failure.
  failed_ = true;
  return nullptr;
}

// Local variable / constant declaration statement (shared by VarDecl
// and ConstDecl).
std::unique_ptr<HirStmt> HirBuilder::lower_var_decl(const AstStmt& s,
                                                    const LowerCtx& ctx,
                                                    bool /*is_const*/) {
  const VarDecl* vd = dynamic_cast<const VarDecl*>(&s);
  const ConstDecl* cd = dynamic_cast<const ConstDecl*>(&s);
  const std::string name = vd != nullptr ? vd->name : cd->name;
  const TypeRef* declared_ref =
      vd != nullptr ? vd->type : (cd != nullptr ? cd->type : nullptr);
  AstExpr* init = vd != nullptr ? vd->init : (cd != nullptr ? cd->init : nullptr);
  const Type* inferred =
      vd != nullptr ? decl_type(vd) : (cd != nullptr ? decl_type(cd) : nullptr);
  auto out = std::make_unique<HirStmt>();
  out->kind = HirStmt::Kind::VarDecl;
  out->range = s.range;
  out->name = name;
  const Type* var_type = nullptr;
  if (declared_ref != nullptr) {
    // Type already resolved by Sema; recover it from the declared
    // TypeRef via the checker (file context for short names).
    NameContext nctx{ctx.unit, ctx.cls, nullptr, ctx.file_path};
    var_type = checker_.resolve_type_ref(*declared_ref, nctx);
  } else {
    var_type = inferred;
  }
  var_type = desugar_.subst_type(var_type, ctx);
  out->declared_type = var_type;
  if (init != nullptr) {
    auto value = lower_expr(init, ctx);
    if (value == nullptr) {
      failed_ = true;
      return nullptr;
    }
    value = apply_conversion(std::move(value), init->conversion_step,
                             expr_converter(init), var_type, init->range);
    out->init = std::move(value);
  } else if (var_type != nullptr) {
    // Auto-create (DECISIONS.md #10): a non-nullable class-typed
    // local with no initialiser is created before its first read;
    // lowering inserts the creation at the declaration point.
    // Suppressed by nullable '?' or @禁止创建对象 (§3.8 #5).
    const Type* base = var_type->nullable
                           ? var_type->non_nullable(table_.interner())
                           : var_type;
    if (!var_type->nullable && base->kind == TypeKind::Class) {
      const Symbol* cls = table_.lookup_class(base->qualified_name);
      if (cls != nullptr && !cls->no_create) {
        // Synthetic CreateExpr (lower_expr(Create) keys off
        // resolved_type, so no TypeRef is needed here).
        CreateExpr synth_create;
        synth_create.range = s.range;
        set_expr_type(&synth_create, var_type);
        LowerCtx cctx = ctx;
        auto lowered = lower_expr(&synth_create, cctx);
        if (lowered == nullptr) {
          failed_ = true;
          return nullptr;
        }
        out->init = std::move(lowered);
        out->auto_created = true;
      }
    }
  }
  return out;
}

std::unique_ptr<HirExpr> HirBuilder::assign_target_expr(const AstExpr* lhs,
                                                         const LowerCtx& ctx) {
  if (lhs == nullptr) return nullptr;
  if (auto* id = dynamic_cast<const IdentifierExpr*>(lhs)) {
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::Local;
    out->range = lhs->range;
    const Symbol* sym = expr_symbol(lhs);
    out->name = (sym != nullptr && sym->kind == SymbolKind::Class)
                    ? sym->qualified_name
                    : id->name;
    out->type = desugar_.subst_type(expr_type(lhs), ctx);
    return out;
  }
  if (auto* fa = dynamic_cast<const FieldAccessExpr*>(lhs)) {
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::FieldRead;
    out->range = lhs->range;
    out->name = fa->field;
    out->type = desugar_.subst_type(expr_type(lhs), ctx);
    if (fa->object != nullptr) out->object = lower_expr(fa->object, ctx);
    return out;
  }
  if (auto* ix = dynamic_cast<const IndexExpr*>(lhs)) {
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::IndexRead;
    out->range = lhs->range;
    out->type = desugar_.subst_type(expr_type(lhs), ctx);
    if (ix->object != nullptr) out->object = lower_expr(ix->object, ctx);
    if (ix->index != nullptr) out->rhs = lower_expr(ix->index, ctx);
    return out;
  }
  return nullptr;
}

// Deep-copy a lowered HIR expression (lets one lowered value feed
// both an assignment statement and the assignment expression's value).
static std::unique_ptr<HirExpr> clone_hir_expr(const HirExpr& e) {
  auto out = std::make_unique<HirExpr>();
  out->kind = e.kind;
  out->range = e.range;
  out->type = e.type;
  out->int_value = e.int_value;
  out->float_value = e.float_value;
  out->bool_value = e.bool_value;
  out->string_value = e.string_value;
  out->string_id = e.string_id;
  out->name = e.name;
  out->callee = e.callee;
  out->signature = e.signature;
  out->is_virtual = e.is_virtual;
  out->is_static_call = e.is_static_call;
  out->is_builtin = e.is_builtin;
  out->builtin_name = e.builtin_name;
  out->is_binding = e.is_binding;
  out->binding_id = e.binding_id;
  out->target_type = e.target_type;
  out->code_ref = e.code_ref;
  if (e.object != nullptr) out->object = clone_hir_expr(*e.object);
  if (e.rhs != nullptr) out->rhs = clone_hir_expr(*e.rhs);
  for (const auto& el : e.elements)
    out->elements.push_back(clone_hir_expr(*el));
  for (const auto& a : e.args) out->args.push_back(clone_hir_expr(*a));
  for (const auto& st : e.seq_stmts) {
    // Seq statements are not cloned (assignments never nest a Seq as a
    // value in stage 1); a Seq value here is a lowering error.
    (void)st;
  }
  if (e.value != nullptr) out->value = clone_hir_expr(*e.value);
  return out;
}

std::unique_ptr<HirStmt> HirBuilder::lower_assign_stmt(const BinaryExpr& e,
                                                       const LowerCtx& ctx) {
  auto value = lower_expr(e.rhs, ctx);
  if (value == nullptr) {
    failed_ = true;
    return nullptr;
  }
  value = apply_conversion(std::move(value), e.conversion_step,
                           expr_converter(&e), expr_type(&e),
                           e.rhs != nullptr ? e.rhs->range : e.range);
  return build_assign_stmt(e, std::move(value), ctx);
}

std::unique_ptr<HirStmt> HirBuilder::build_assign_stmt(
    const BinaryExpr& e, std::unique_ptr<HirExpr> value,
    const LowerCtx& ctx) {
  // Property write: `obj.标题 = v` -> Call to 置标题(v).
  if (auto* fa = dynamic_cast<FieldAccessExpr*>(e.lhs)) {
    if (fa->is_property_access) {
      auto object = lower_expr(fa->object, ctx);
      if (object == nullptr) {
        failed_ = true;
        return nullptr;
      }
      return desugar_.property_write(*fa, std::move(object),
                                     std::move(value), ctx);
    }
  }
  // []= overload: `a[i] = v` -> Call to []=.
  if (auto* ix = dynamic_cast<IndexExpr*>(e.lhs)) {
    if (expr_callee(e.lhs) != nullptr) {
      auto call = std::make_unique<HirExpr>();
      call->kind = HirExpr::Kind::Call;
      call->range = e.range;
      call->type = table_.interner().void_type();
      call->callee = expr_callee(e.lhs);
      call->name = expr_callee(e.lhs)->name;
      call->is_virtual = true;
      call->object = lower_expr(ix->object, ctx);
      if (ix->index != nullptr)
        call->args.push_back(lower_expr(ix->index, ctx));
      call->args.push_back(std::move(value));
      auto stmt = std::make_unique<HirStmt>();
      stmt->kind = HirStmt::Kind::ExprStmt;
      stmt->range = e.range;
      stmt->expr = std::move(call);
      return stmt;
    }
    // Array element store: `a[i] = v` -> StoreElem.
    auto stmt = std::make_unique<HirStmt>();
    stmt->kind = HirStmt::Kind::StoreElem;
    stmt->range = e.range;
    stmt->target = lower_expr(ix->object, ctx);
    stmt->index = lower_expr(ix->index, ctx);
    stmt->expr = std::move(value);
    return stmt;
  }
  // Plain assignment: target = value (conversion already applied).
  auto stmt = std::make_unique<HirStmt>();
  stmt->kind = HirStmt::Kind::Assign;
  stmt->range = e.range;
  stmt->target = assign_target_expr(e.lhs, ctx);
  stmt->expr = std::move(value);
  return stmt;
}

std::unique_ptr<HirExpr> HirBuilder::lower_expr(const AstExpr* e,
                                                const LowerCtx& ctx) {
  if (e == nullptr) return nullptr;
  // ---- @code Java 子集（第 3 段 W2）----
  // Java 专属节点走 Desugar。`++` / `--` 只在 Java 子集出现（主语言
  // 无此算符），同样走 Desugar 的自增脱糖。Java 方法调用（接收者为
  // 已绑定 Java 类）在下面的 CallExpr 分支内拦截。
  if (dynamic_cast<const JavaRefExpr*>(e) != nullptr ||
      dynamic_cast<const JavaTernaryExpr*>(e) != nullptr ||
      dynamic_cast<const JavaNewExpr*>(e) != nullptr ||
      dynamic_cast<const JavaLambdaExpr*>(e) != nullptr) {
    auto lowered = desugar_.desugar_java_expr(
        e, ctx,
        [this](const AstExpr* ex, const LowerCtx& c) {
          return lower_expr(ex, c);
        },
        [this](const AstStmt* st, const LowerCtx& c) {
          return lower_stmt(st, c);
        });
    if (lowered == nullptr) failed_ = true;
    return lowered;
  }
  if (auto* un = dynamic_cast<const UnaryExpr*>(e)) {
    if (un->op == "++" || un->op == "--") {
      auto lowered = desugar_.desugar_java_expr(
          e, ctx,
          [this](const AstExpr* ex, const LowerCtx& c) {
            return lower_expr(ex, c);
          },
          [this](const AstStmt* st, const LowerCtx& c) {
            return lower_stmt(st, c);
          });
      if (lowered == nullptr) failed_ = true;
      return lowered;
    }
  }
  if (auto* lit = dynamic_cast<const IntLiteral*>(e)) {
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::IntLit;
    out->range = e->range;
    out->int_value = lit->value;
    out->type = expr_type(e);
    return out;
  }
  if (auto* lit = dynamic_cast<const FloatLiteral*>(e)) {
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::FloatLit;
    out->range = e->range;
    out->float_value = lit->value;
    out->type = expr_type(e);
    return out;
  }
  if (auto* lit = dynamic_cast<const CharLiteral*>(e)) {
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::IntLit;
    out->range = e->range;
    out->int_value = static_cast<int64_t>(lit->value);
    out->type = expr_type(e);
    return out;
  }
  if (auto* lit = dynamic_cast<const StringLiteral*>(e)) {
    return desugar_.desugar_string(*lit);
  }
  if (auto* lit = dynamic_cast<const LongStringLiteral*>(e)) {
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::StringLit;
    out->range = e->range;
    out->string_value = lit->value;
    out->string_id = module_->intern_string(lit->value);
    out->type = table_.interner().text_type();
    return out;
  }
  if (auto* lit = dynamic_cast<const BoolLiteral*>(e)) {
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::BoolLit;
    out->range = e->range;
    out->bool_value = lit->value;
    out->type = expr_type(e);
    return out;
  }
  if (dynamic_cast<const NullLiteral*>(e) != nullptr) {
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::NullLit;
    out->range = e->range;
    out->type = expr_type(e);
    return out;
  }
  if (auto* id = dynamic_cast<const IdentifierExpr*>(e)) {
    // 匿名体内的捕获变量（sema 已在节点上标注，节点精确——同名局部
    // 遮挡不误改）改写为对合成实例字段的读（W3）。
    if (id->is_java_capture) {
      auto out = std::make_unique<HirExpr>();
      out->kind = HirExpr::Kind::FieldRead;
      out->range = e->range;
      out->name = id->java_capture_field;
      out->type = desugar_.subst_type(
          static_cast<const Type*>(id->java_capture_type), ctx);
      auto recv = std::make_unique<HirExpr>();
      recv->kind = HirExpr::Kind::Local;
      recv->name = "本对象";
      recv->range = e->range;
      // 接收者类型取合成类（IR 按它找字段）；不在匿名体内时取包围类。
      recv->type = !ctx.java_synthetic_class.empty()
                       ? table_.interner().class_type(
                             ctx.java_synthetic_class)
                       : (ctx.cls != nullptr ? ctx.cls->type : nullptr);
      out->object = std::move(recv);
      return out;
    }
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::Local;
    out->range = e->range;
    // `this` 与 `本对象` 同为本对象（W3：Java `this` 解析为包围类类型）。
    if (id->name == "本对象" || id->name == "this") {
      out->name = "本对象";
    } else {
      const Symbol* sym = expr_symbol(e);
      out->name = (sym != nullptr && sym->kind == SymbolKind::Class)
                      ? sym->qualified_name
                      : id->name;
    }
    out->type = desugar_.subst_type(expr_type(e), ctx);
    return out;
  }
  if (auto* fa = dynamic_cast<const FieldAccessExpr*>(e)) {
    auto object = lower_expr(fa->object, ctx);
    if (object == nullptr) {
      failed_ = true;
      return nullptr;
    }
    if (fa->is_property_access)
      return desugar_.property_read(*fa, std::move(object), ctx);
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::FieldRead;
    out->range = e->range;
    out->name = fa->field;
    out->object = std::move(object);
    out->type = desugar_.subst_type(expr_type(e), ctx);
    return out;
  }
  if (auto* call_e = dynamic_cast<const CallExpr*>(e)) {
    // Java 调用：Sema 未决议为结绳调用（expr_callee 为空）且接收者为
    // 字段访问时，一律走 Desugar 的 Java 路径——绑定调用（接收者为已
    // 绑定 Java 类）、super 调用（生命周期体内）、其余未绑定接收者
    // （this./结绳类等）在 lower_java_call 内报 TD-I-102（W4 接手）。
    // 只按已绑定类拦截会把 this.foo() 漏进下面的结绳通用路径，产出
    // 无 callee 的残 Call（W3 修）。
    if (expr_callee(e) == nullptr) {
      if (dynamic_cast<const FieldAccessExpr*>(call_e->callee) != nullptr) {
        auto lowered = desugar_.desugar_java_expr(
            e, ctx,
            [this](const AstExpr* ex, const LowerCtx& c) {
              return lower_expr(ex, c);
            },
            [this](const AstStmt* st, const LowerCtx& c) {
              return lower_stmt(st, c);
            });
        if (lowered == nullptr) failed_ = true;
        return lowered;
      }
    }
    // Receiver: bare Ident = implicit this; FieldAccess = its object.
    std::unique_ptr<HirExpr> receiver;
    const Type* receiver_type = nullptr;
    if (auto* id = dynamic_cast<const IdentifierExpr*>(call_e->callee)) {
      (void)id;
      receiver = std::make_unique<HirExpr>();
      receiver->kind = HirExpr::Kind::Local;
      receiver->name = "本对象";
      receiver->range = e->range;
      receiver->type = ctx.cls != nullptr ? ctx.cls->type : nullptr;
      receiver_type = receiver->type;
    } else if (auto* fa =
                   dynamic_cast<const FieldAccessExpr*>(call_e->callee)) {
      receiver = lower_expr(fa->object, ctx);
      if (receiver == nullptr) {
        failed_ = true;
        return nullptr;
      }
      receiver_type = expr_type(fa->object);
    } else {
      diags_.error("TD-I-102", "调用接收者形态超出脱糖范围", e->range,
                   ctx.file_path);
      failed_ = true;
      return nullptr;
    }
    auto call = std::make_unique<HirExpr>();
    call->kind = HirExpr::Kind::Call;
    call->range = e->range;
    call->type = desugar_.subst_type(expr_type(e), ctx);
    call->callee = expr_callee(e);
    call->name = expr_callee(e) != nullptr ? expr_callee(e)->name : "";
    if (call_e->is_builtin_call) {
      call->is_builtin = true;
      call->builtin_name = call_e->builtin_name;
      call->builtin_event_no = call_e->builtin_event_no;
      call->builtin_request_code = call_e->builtin_request_code;
    }
    if (expr_callee(e) != nullptr) {
      FunctionSignature sig = table_.substituted_signature(
          expr_callee(e),
          receiver_type != nullptr && receiver_type->nullable
              ? receiver_type->non_nullable(table_.interner())
              : receiver_type);
      for (auto& p : sig.params)
        p.type = desugar_.subst_type(p.type, ctx);
      sig.return_type = desugar_.subst_type(sig.return_type, ctx);
      call->signature = sig;
      call->is_static_call = expr_callee(e)->is_static;
      call->is_virtual = !expr_callee(e)->is_static;
    }
    call->object = std::move(receiver);
    // Arguments: filled_args (one per formal parameter) with their
    // recorded conversions applied.
    for (size_t i = 0; i < call_e->filled_args.size(); ++i) {
      AstExpr* fa = call_e->filled_args[i];
      if (fa == nullptr) continue;
      auto arg = lower_expr(fa, ctx);
      if (arg == nullptr) {
        failed_ = true;
        return nullptr;
      }
      const Type* param_type =
          i < call->signature.params.size()
              ? call->signature.params[i].type
              : nullptr;
      arg = apply_conversion(std::move(arg), fa->conversion_step,
                             expr_converter(fa), param_type, e->range);
      call->args.push_back(std::move(arg));
    }
    return call;
  }
  if (auto* ce = dynamic_cast<const CreateExpr*>(e)) {
    const Type* t = desugar_.subst_type(expr_type(e), ctx);
    const Type* base = t != nullptr && t->nullable
                           ? t->non_nullable(table_.interner())
                           : t;
    const Symbol* cls = nullptr;
    if (base != nullptr && base->kind == TypeKind::Class)
      cls = table_.lookup_class(base->qualified_name);
    // Field declarations for the init sequence.
    std::vector<const VarDecl*> field_decls;
    if (cls != nullptr) {
      const ClassDecl* decl = find_class_decl(cls->qualified_name);
      if (decl == nullptr && cls->generic_def != nullptr)
        decl = find_class_decl(cls->generic_def->qualified_name);
      if (decl != nullptr) {
        for (AstNode* member : decl->members) {
          if (auto* v = dynamic_cast<VarDecl*>(member))
            field_decls.push_back(v);
        }
      }
    }
    auto seq = desugar_.desugar_create(*ce, cls, field_decls,
                                       [this](const AstExpr* ex,
                                              const LowerCtx& c) {
                                         return lower_expr(ex, c);
                                       },
                                       ctx);
    if (seq == nullptr) {
      failed_ = true;
      return nullptr;
    }
    // Append the __td_init call when the class has an init function.
    if (cls != nullptr && class_has_init(cls->qualified_name)) {
      auto call = std::make_unique<HirExpr>();
      call->kind = HirExpr::Kind::Call;
      call->range = e->range;
      call->name = "__td_init";
      call->type = table_.interner().void_type();
      auto obj = std::make_unique<HirExpr>();
      obj->kind = HirExpr::Kind::Local;
      obj->name = "__obj";
      obj->range = e->range;
      obj->type = t;
      call->object = std::move(obj);
      call->is_virtual = false;
      auto stmt = std::make_unique<HirStmt>();
      stmt->kind = HirStmt::Kind::ExprStmt;
      stmt->range = e->range;
      stmt->expr = std::move(call);
      seq->seq_stmts.push_back(std::move(stmt));
    }
    return seq;
  }
  if (auto* ix = dynamic_cast<const IndexExpr*>(e)) {
    if (expr_callee(e) != nullptr) {
      // [] overload -> method call.
      auto call = std::make_unique<HirExpr>();
      call->kind = HirExpr::Kind::Call;
      call->range = e->range;
      call->type = desugar_.subst_type(expr_type(e), ctx);
      call->callee = expr_callee(e);
      call->name = expr_callee(e)->name;
      call->is_virtual = true;
      call->object = lower_expr(ix->object, ctx);
      if (ix->index != nullptr)
        call->args.push_back(lower_expr(ix->index, ctx));
      return call;
    }
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::IndexRead;
    out->range = e->range;
    out->type = desugar_.subst_type(expr_type(e), ctx);
    out->object = lower_expr(ix->object, ctx);
    if (ix->index != nullptr) out->rhs = lower_expr(ix->index, ctx);
    return out;
  }
  if (auto* cast = dynamic_cast<const CastExpr*>(e)) {
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::Cast;
    out->range = e->range;
    out->type = desugar_.subst_type(expr_type(e), ctx);
    out->target_type = out->type;
    if (cast->expr != nullptr) out->object = lower_expr(cast->expr, ctx);
    return out;
  }
  if (auto* be = dynamic_cast<const BelongsExpr*>(e)) {
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::Belongs;
    out->range = e->range;
    out->type = table_.interner().bool_type();
    // The tested type comes from the target TypeRef (A2 read the
    // expression's own bool result type here, which the IR builder
    // then used as the IsInstance class name).
    const Type* target_type = nullptr;
    if (be->target != nullptr) {
      NameContext nctx{ctx.unit, ctx.cls, nullptr, ctx.file_path};
      target_type = checker_.resolve_type_ref(*be->target, nctx);
    }
    out->target_type = desugar_.subst_type(target_type, ctx);
    if (be->expr != nullptr) out->object = lower_expr(be->expr, ctx);
    return out;
  }
  if (auto* bin = dynamic_cast<const BinaryExpr*>(e)) {
    if (bin->op == BinaryOp::Assign) {
      // Assignments lower to statements; in expression position they
      // are wrapped as a Seq yielding the assigned value. The rhs is
      // lowered ONCE and shared (cloned) between statement and value.
      auto value = lower_expr(bin->rhs, ctx);
      if (value == nullptr) {
        failed_ = true;
        return nullptr;
      }
      value = apply_conversion(std::move(value), bin->conversion_step,
                               expr_converter(bin), expr_type(bin),
                               bin->rhs != nullptr ? bin->rhs->range
                                                   : bin->range);
      auto seq = std::make_unique<HirExpr>();
      seq->kind = HirExpr::Kind::Seq;
      seq->range = e->range;
      seq->type = desugar_.subst_type(expr_type(bin), ctx);
      auto stmt = build_assign_stmt(*bin, clone_hir_expr(*value), ctx);
      if (stmt == nullptr) {
        failed_ = true;
        return nullptr;
      }
      seq->seq_stmts.push_back(std::move(stmt));
      seq->value = std::move(value);
      return seq;
    }
    if (bin->op == BinaryOp::Swap) {
      // a <=> b  ->  Seq{ __t = a; a = b; b = __t } yielding null.
      auto seq = std::make_unique<HirExpr>();
      seq->kind = HirExpr::Kind::Seq;
      seq->range = e->range;
      seq->type = table_.interner().void_type();
      auto temp = std::make_unique<HirExpr>();
      temp->kind = HirExpr::Kind::Local;
      temp->name = "__swap";
      temp->range = e->range;
      auto mk_assign = [&](std::unique_ptr<HirExpr> target,
                           std::unique_ptr<HirExpr> value) {
        auto st = std::make_unique<HirStmt>();
        st->kind = HirStmt::Kind::Assign;
        st->range = e->range;
        st->target = std::move(target);
        st->expr = std::move(value);
        return st;
      };
      auto lhs1 = lower_expr(bin->lhs, ctx);
      auto rhs1 = lower_expr(bin->rhs, ctx);
      if (lhs1 == nullptr || rhs1 == nullptr) {
        failed_ = true;
        return nullptr;
      }
      // __swap = lhs (read lhs value first)
      auto lhs_read = std::make_unique<HirExpr>();
      lhs_read->kind = HirExpr::Kind::Local;
      lhs_read->name = "__swap";
      lhs_read->range = e->range;
      seq->seq_stmts.push_back(
          mk_assign(std::move(temp), std::move(lhs1)));
      seq->seq_stmts.push_back(
          mk_assign(assign_target_expr(bin->lhs, ctx), std::move(rhs1)));
      seq->seq_stmts.push_back(
          mk_assign(assign_target_expr(bin->rhs, ctx), std::move(lhs_read)));
      auto nullv = std::make_unique<HirExpr>();
      nullv->kind = HirExpr::Kind::NullLit;
      nullv->range = e->range;
      seq->value = std::move(nullv);
      return seq;
    }
    if (expr_callee(bin) != nullptr) {
      auto call = std::make_unique<HirExpr>();
      call->kind = HirExpr::Kind::Call;
      call->range = e->range;
      call->type = desugar_.subst_type(expr_type(bin), ctx);
      call->callee = expr_callee(bin);
      call->name = expr_callee(bin)->name;
      call->is_virtual = true;
      call->object = lower_expr(bin->lhs, ctx);
      if (bin->rhs != nullptr)
        call->args.push_back(lower_expr(bin->rhs, ctx));
      return call;
    }
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::Binary;
    out->range = e->range;
    out->name = binary_op_name(bin->op);
    out->type = desugar_.subst_type(expr_type(bin), ctx);
    if (bin->lhs != nullptr) out->object = lower_expr(bin->lhs, ctx);
    if (bin->rhs != nullptr) out->rhs = lower_expr(bin->rhs, ctx);
    return out;
  }
  if (auto* un = dynamic_cast<const UnaryExpr*>(e)) {
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::Unary;
    out->range = e->range;
    out->name = un->op;
    out->type = desugar_.subst_type(expr_type(e), ctx);
    if (un->operand != nullptr) out->object = lower_expr(un->operand, ctx);
    return out;
  }
  if (auto* tup = dynamic_cast<const TupleExpr*>(e)) {
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::Tuple;
    out->range = e->range;
    out->type = desugar_.subst_type(expr_type(e), ctx);
    for (AstExpr* el : tup->elements) {
      auto l = lower_expr(el, ctx);
      if (l == nullptr) {
        failed_ = true;
        return nullptr;
      }
      out->elements.push_back(std::move(l));
    }
    return out;
  }
  if (auto* arr = dynamic_cast<const ArrayLiteralExpr*>(e)) {
    auto out = desugar_.desugar_array(*arr, {});
    if (out == nullptr) {
      failed_ = true;
      return nullptr;
    }
    for (AstExpr* el : arr->elements) {
      auto l = lower_expr(el, ctx);
      if (l == nullptr) {
        failed_ = true;
        return nullptr;
      }
      out->elements.push_back(std::move(l));
    }
    return out;
  }
  if (dynamic_cast<const AwaitExpr*>(e) != nullptr) {
    diags_.error("TD-I-102", "等待 未展开即进入 HIR（脱糖失败）", e->range,
                 ctx.file_path);
    failed_ = true;
    return nullptr;
  }
  if (auto* et = dynamic_cast<const EventTriggerExpr*>(e)) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::TriggerEvent;
    out->range = e->range;
    out->event_name = et->name;
    for (AstExpr* a : et->args) {
      if (a == nullptr) continue;
      auto l = lower_expr(a, ctx);
      if (l == nullptr) {
        failed_ = true;
        return nullptr;
      }
      out->event_args.push_back(std::move(l));
    }
    // TriggerEvent is a statement; wrap it as a Seq yielding the
    // event's return value (void in stage 1 for most events).
    auto seq = std::make_unique<HirExpr>();
    seq->kind = HirExpr::Kind::Seq;
    seq->range = e->range;
    seq->type = desugar_.subst_type(expr_type(e), ctx);
    seq->seq_stmts.push_back(std::move(out));
    auto nullv = std::make_unique<HirExpr>();
    nullv->kind = HirExpr::Kind::NullLit;
    nullv->range = e->range;
    seq->value = std::move(nullv);
    return seq;
  }
  if (dynamic_cast<const CodeExpr*>(e) != nullptr) {
    diags_.error("TD-I-102", "行内 code 表达式未脱糖", e->range,
                 ctx.file_path);
    failed_ = true;
    return nullptr;
  }
  return nullptr;
}

}  // namespace tiedirect
