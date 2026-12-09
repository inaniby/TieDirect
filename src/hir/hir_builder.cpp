// hir_builder.cpp -- Annotated AST -> HIR.
#include "hir_builder.h"

#include <algorithm>
#include <set>
#include <utility>

#include "sema/ast_util.h"

namespace tiedirect {

namespace {

// 第 4 阶段 C4：异步标记 + await 提升（定义见文件末尾）。
// mark_async 把 sema 的 @异步方法 / has_await 写回记到 HirFunction
// 上；含等待的异步方法随后由 hoist_awaits 归一（A-normal form）。
void hoist_awaits(HirFunction& fn);
inline void mark_async(HirFunction& fn, const Symbol* sym, bool has_await) {
  fn.is_async = sym->is_async;
  fn.has_await = has_await;
  if (fn.is_async && fn.has_await) hoist_awaits(fn);
}

}  // namespace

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
      } else if (auto* eb = dynamic_cast<EventBlockDecl*>(member)) {
        // 事件块内的生命周期声明（第 3 段 W4）：W3 漏扫，声明被静默丢
        // 弃；此处补扫，与方法体/属性体同口径。
        collect_lifecycle_methods(eb->body, &lifecycle_methods);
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
  const Symbol* sym = decl_symbol(&m);
  if (sym == nullptr) return nullptr;  // compiled-out / error
  if (m.is_placeholder) return nullptr;            // `= ...`: no IR
  auto fn = lower_callable(sym, m.params, m.return_type, m.body,
                           m.is_single_line, unit, file_path, ctx);
  if (fn != nullptr) mark_async(*fn, sym, m.has_await);
  return fn;
}

std::unique_ptr<HirFunction> HirBuilder::lower_property_read(
    const PropertyReadDecl& p, const Symbol* cls_sym,
    const AstCompilationUnit& unit, const std::string& file_path,
    const LowerCtx& ctx) {
  const Symbol* sym = decl_symbol(&p);
  if (sym == nullptr) return nullptr;
  // Property reads lower as methods named 取<属性名>.
  auto fn = lower_callable(sym, {}, p.return_type, p.body,
                           false, unit, file_path, ctx);
  if (fn != nullptr) mark_async(*fn, sym, p.has_await);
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
  const Symbol* sym = decl_symbol(&p);
  if (sym == nullptr) return nullptr;
  // Property writes lower as methods named 置<属性名>.
  auto fn = lower_callable(sym, {p.param}, nullptr, p.body,
                           false, unit, file_path, ctx);
  if (fn != nullptr) mark_async(*fn, sym, p.has_await);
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
  fn->is_js_interface = sym->is_js_interface;  // 第 3 段 W5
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
  // ---- @code 合成方法抽取（第 3 段 W4）----
  // @code 块在结绳方法体内抽为持有类静态方法（调用点留 CodeMethodCall
  // 语句）；非 @code 块或不抽取的形态返回 nullptr，走正常降低。
  if (auto extracted = extract_code_block(s, ctx)) return extracted;
  if (failed_) return nullptr;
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
  // 第 4 阶段 C4：`失败` 下沉为 HIR FailTask 节点（expr = 错误码，
  // fail_message = 信息）；IR 段降为 td_task_fail + 返回（终结形态
  // 同 返回，设计稿 §4.5）。只许在异步方法内（sema TD-F-520 已核对）。
  if (auto* fs = dynamic_cast<const FailStmt*>(s)) {
    auto out = std::make_unique<HirStmt>();
    out->kind = HirStmt::Kind::FailTask;
    out->range = s->range;
    if (fs->code != nullptr) {
      out->expr = lower_expr(fs->code, ctx);
      if (out->expr == nullptr) {
        failed_ = true;
        return nullptr;
      }
    }
    if (fs->message != nullptr) {
      out->fail_message = lower_expr(fs->message, ctx);
      if (out->fail_message == nullptr) {
        failed_ = true;
        return nullptr;
      }
    }
    return out;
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


// ---- @code 合成方法抽取（第 3 段 W4）----

// 判断一条语句是否为 @code A 形态的 Java 语句（不含生命周期方法
// JavaLifecycleMethod——它由 lower_class 另行收集为覆写方法）。
bool is_java_code_stmt(const AstStmt* s) {
  return dynamic_cast<const JavaVarDecl*>(s) != nullptr ||
         dynamic_cast<const JavaExprStmt*>(s) != nullptr ||
         dynamic_cast<const JavaReturnStmt*>(s) != nullptr ||
         dynamic_cast<const JavaIfStmt*>(s) != nullptr ||
         dynamic_cast<const JavaForStmt*>(s) != nullptr ||
         dynamic_cast<const JavaWhileStmt*>(s) != nullptr ||
         dynamic_cast<const JavaDoWhileStmt*>(s) != nullptr ||
         dynamic_cast<const JavaTryStmt*>(s) != nullptr ||
         dynamic_cast<const JavaThrowStmt*>(s) != nullptr ||
         dynamic_cast<const JavaBreakStmt*>(s) != nullptr ||
         dynamic_cast<const JavaContinueStmt*>(s) != nullptr;
}

// 判断一条语句是否为可抽取的 @code 块：单条 Java 语句，或子语句全为
// Java 语句的块。空块与含生命周期方法/非 Java 语句的块不可抽取
// （前者另行收集，后者走正常降低）。
bool is_extractable_code_block(const AstStmt* s) {
  if (is_java_code_stmt(s)) return true;
  auto* b = dynamic_cast<const BlockStmt*>(s);
  if (b == nullptr || b->stmts.empty()) return false;
  for (const AstStmt* sub : b->stmts) {
    if (!is_java_code_stmt(sub)) return false;
  }
  return true;
}

// @code 块是否含带值 return（不下探匿名类/lambda 体——那些 return
// 属于各自的方法体）。带值 return + 非 void 包围方法时不抽取
// （return 语义归包围方法，见 extract_code_block）。
bool code_block_has_valued_return(const AstStmt* s) {
  if (s == nullptr) return false;
  if (auto* rs = dynamic_cast<const JavaReturnStmt*>(s)) {
    return rs->expr != nullptr;
  }
  if (auto* b = dynamic_cast<const BlockStmt*>(s)) {
    for (const AstStmt* sub : b->stmts) {
      if (code_block_has_valued_return(sub)) return true;
    }
    return false;
  }
  if (auto* ifs = dynamic_cast<const JavaIfStmt*>(s)) {
    if (code_block_has_valued_return(ifs->then_block)) return true;
    for (const auto& ei : ifs->else_ifs) {
      if (code_block_has_valued_return(ei.block)) return true;
    }
    return code_block_has_valued_return(ifs->else_block);
  }
  if (auto* fs = dynamic_cast<const JavaForStmt*>(s)) {
    return code_block_has_valued_return(fs->body);
  }
  if (auto* ws = dynamic_cast<const JavaWhileStmt*>(s)) {
    return code_block_has_valued_return(ws->body);
  }
  if (auto* dws = dynamic_cast<const JavaDoWhileStmt*>(s)) {
    return code_block_has_valued_return(dws->body);
  }
  if (auto* ts = dynamic_cast<const JavaTryStmt*>(s)) {
    if (code_block_has_valued_return(ts->try_block)) return true;
    for (const auto& c : ts->catches) {
      if (code_block_has_valued_return(c.block)) return true;
    }
    return code_block_has_valued_return(ts->finally_block);
  }
  return false;
}

// @code 合成方法参数收集（第 3 段 W4）：源序遍历 @code 块 AST，收集
// 合成方法的参数（首次出现顺序，去重）与引用点->参数映射。参数 =
// (a) 每个 #引用点（#this 除外，它是接收者）；(b) 每个解析到包围方
// 法局部/参数的普通标识符；(c) 接收者（body 用到 plain this/本对象、
// this.xxx 字段访问或字段引用时）。#sys 折为常量、#错误 是 catch
// 局部变量，均不进参数；#名称 解析到字段时在体内经接收者读（不进
// 参数），解析到类时体内折为限定名字符串常量（不进参数）。
struct CodeParamCollector {
  const LowerCtx& ctx;
  Diagnostics& diags;
  TypeInterner& interner;

  struct Param {
    std::string name;
    const Type* type = nullptr;
    enum class Source { Ref, Ident, Receiver };
    Source source = Source::Ref;
    const CodeRef* ref = nullptr;   // Source::Ref：#引用点
    const AstExpr* expr = nullptr;  // Source::Ident：标识符节点
  };
  std::vector<Param> params;
  std::map<const CodeRef*, std::string> ref_to_param;
  bool failed = false;
  // 包围局部/参数被重绑定（赋值/++/--）时置真——参数是按值拷贝，
  // 写回包围局部会丢失，抽取须放弃、改内联降低（见报告 W4 偏差）。
  bool has_enclosing_rebind = false;

  // 去重：符号指针（局部/参数/字段/存取器）、#cls 二进制名。
  std::map<const Symbol*, size_t> by_symbol;
  std::map<std::string, size_t> by_class;
  bool has_receiver = false;
  int cls_counter = 0;
  // Java 局部作用域栈（块内声明的 Java 局部名；源序维护）。
  std::vector<std::set<std::string>> scopes;

  CodeParamCollector(const LowerCtx& c, Diagnostics& d, TypeInterner& i)
      : ctx(c), diags(d), interner(i) {}

  bool in_java_scope(const std::string& name) const {
    for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
      if (it->count(name) != 0) return true;
    }
    return false;
  }

  void ensure_receiver() {
    if (has_receiver) return;
    has_receiver = true;
    Param p;
    p.name = "本对象";
    p.type = ctx.cls != nullptr ? ctx.cls->type : nullptr;
    p.source = Param::Source::Receiver;
    params.push_back(std::move(p));
  }

  // 包围局部/参数/字段/存取器符号编为参数（按符号去重）。#mem 字段
  // 与 #get 存取器走此口（类型见调用方）。
  void add_symbol_param(const Symbol* sym, const Type* type,
                        const CodeRef* ref, const AstExpr* expr) {
    auto it = by_symbol.find(sym);
    if (it != by_symbol.end()) {
      if (ref != nullptr) ref_to_param[ref] = params[it->second].name;
      return;
    }
    size_t idx = params.size();
    Param p;
    p.name = sym->name;
    p.type = type;
    p.source = ref != nullptr ? Param::Source::Ref : Param::Source::Ident;
    p.ref = ref;
    p.expr = expr;
    params.push_back(std::move(p));
    by_symbol[sym] = idx;
    if (ref != nullptr) ref_to_param[ref] = p.name;
  }

  // #引用点编为参数（或确保接收者、或 TD-F-402，见 S3-N4 与 W4 边界）。
  void add_ref(const CodeRef& ref) {
    switch (ref.kind) {
      case CodeRefKind::This:
        ensure_receiver();
        return;
      case CodeRefKind::Sys:
      case CodeRefKind::Error:
        return;  // 编译期常量 / catch 局部变量，不进参数
      case CodeRefKind::Class:
      case CodeRefKind::NativeClass: {
        const Symbol* sym = code_ref_symbol(ref);
        std::string binary;
        if (sym != nullptr) {
          binary = sym->qualified_name;
          std::replace(binary.begin(), binary.end(), '.', '/');
        } else {
          binary = ref.text;  // 未解析（sema 已报错）；按原文去重
        }
        auto it = by_class.find(binary);
        if (it != by_class.end()) {
          ref_to_param[&ref] = params[it->second].name;
          return;
        }
        std::string name = "$cls$" + std::to_string(cls_counter++);
        size_t idx = params.size();
        Param p;
        p.name = name;
        // B2-3: java.lang.Class is a real DEX class.
        p.type = interner.class_type("java.lang.Class", true);
        p.source = Param::Source::Ref;
        p.ref = &ref;
        params.push_back(std::move(p));
        by_class[binary] = idx;
        ref_to_param[&ref] = name;
        return;
      }
      case CodeRefKind::Name: {
        const Symbol* sym = code_ref_symbol(ref);
        if (sym == nullptr) return;  // sema 已报错
        if (sym->kind == SymbolKind::LocalVar ||
            sym->kind == SymbolKind::Param) {
          if (in_java_scope(sym->name)) return;  // 块内 Java 局部
          add_symbol_param(sym, sym->type, &ref, nullptr);
          return;
        }
        if (sym->kind == SymbolKind::Field) {
          ensure_receiver();  // 体内经接收者读，不进参数
          return;
        }
        return;  // 类：体内折为限定名字符串常量，不进参数
      }
      case CodeRefKind::Member: {
        const Symbol* sym = code_ref_symbol(ref);
        if (sym != nullptr && sym->kind == SymbolKind::Field) {
          add_symbol_param(sym, sym->type, &ref, nullptr);
          return;
        }
        diags.error("TD-F-402",
                    "#mem 引用点暂只支持包围类的结绳字段（W4 边界）",
                    ref.range, ctx.file_path);
        failed = true;
        return;
      }
      case CodeRefKind::Expr: {
        const Symbol* sym = code_ref_symbol(ref);
        if (sym != nullptr &&
            (sym->kind == SymbolKind::LocalVar ||
             sym->kind == SymbolKind::Param)) {
          if (in_java_scope(sym->name)) return;
          add_symbol_param(sym, sym->type, &ref, nullptr);
          return;
        }
        if (sym != nullptr && sym->kind == SymbolKind::Field) {
          ensure_receiver();
          return;
        }
        diags.error("TD-F-402", "#expr 引用点暂只支持裸标识符（W4 边界）",
                    ref.range, ctx.file_path);
        failed = true;
        return;
      }
      case CodeRefKind::Get: {
        const Symbol* sym = code_ref_symbol(ref);
        if (sym != nullptr && sym->kind == SymbolKind::Method) {
          const Type* t = sym->signature.return_type;
          if (t == nullptr) t = sym->type;
          add_symbol_param(sym, t, &ref, nullptr);
          return;
        }
        diags.error("TD-F-402",
                    "#get 引用点暂只支持包围类的结绳存取器（W4 边界）",
                    ref.range, ctx.file_path);
        failed = true;
        return;
      }
      case CodeRefKind::Set:
        diags.error("TD-F-402",
                    "#set 引用点不能作 @code 合成方法参数（写不是值，W4 边界）",
                    ref.range, ctx.file_path);
        failed = true;
        return;
    }
  }

  // 普通标识符：包围局部/参数 -> 参数；字段 -> 接收者；类/方法名 ->
  // 不进参数；Java 局部（块内声明）-> 不进参数。
  void add_ident(const IdentifierExpr* id) {
    if (id == nullptr) return;
    if (id->name == "this" || id->name == "本对象") {
      ensure_receiver();
      return;
    }
    if (in_java_scope(id->name)) return;
    const Symbol* sym = expr_symbol(id);
    if (sym == nullptr) return;  // sema 已报错
    if (sym->kind == SymbolKind::LocalVar ||
        sym->kind == SymbolKind::Param) {
      add_symbol_param(sym, sym->type, nullptr, id);
      return;
    }
    if (sym->kind == SymbolKind::Field) {
      ensure_receiver();
      return;
    }
    // 类/方法名：不作值，不进参数。
  }

  // 匿名类/lambda 捕获（sema 写回，首次引用顺序）：包围局部/参数
  // 的捕获进参数（创建点求值）；字段捕获确保接收者；类捕获不进参数。
  void add_captures(const std::vector<JavaCapture>& caps) {
    for (const JavaCapture& cap : caps) {
      if (cap.is_ref) {
        if (cap.ref != nullptr) add_ref(*cap.ref);
        continue;
      }
      if (in_java_scope(cap.name)) continue;
      // 捕获的标识符：按名在包围方法作用域找对应局部/参数。捕获写回
      // 只记名与类型（type 即该局部/参数的类型）；调用点实参按名读包
      // 围局部——与体内 Local(名) 的槽位一致（expr 为空时按名建实参）。
      const Type* t = static_cast<const Type*>(cap.type);
      // 按名去重（同一包围局部多次捕获只一个参数）。
      bool found = false;
      for (const Param& p : params) {
        if (p.source == Param::Source::Ident && p.name == cap.name) {
          found = true;
          break;
        }
      }
      if (found) continue;
      Param p;
      p.name = cap.name;
      p.type = t;
      p.source = Param::Source::Ident;
      p.expr = nullptr;  // 调用点实参按名读包围局部
      params.push_back(std::move(p));
    }
  }

  void walk_block(const BlockStmt* b) {
    if (b == nullptr) return;
    scopes.push_back(std::set<std::string>());
    for (const AstStmt* s : b->stmts) walk_stmt(s);
    scopes.pop_back();
  }

  void walk_stmt(const AstStmt* s) {
    if (s == nullptr) return;
    if (auto* b = dynamic_cast<const BlockStmt*>(s)) {
      walk_block(b);
      return;
    }
    if (auto* vd = dynamic_cast<const JavaVarDecl*>(s)) {
      if (vd->init != nullptr) walk_expr(vd->init);
      if (!scopes.empty()) scopes.back().insert(vd->name);
      return;
    }
    if (auto* es = dynamic_cast<const JavaExprStmt*>(s)) {
      walk_expr(es->expr);
      return;
    }
    if (auto* rs = dynamic_cast<const JavaReturnStmt*>(s)) {
      walk_expr(rs->expr);
      return;
    }
    if (auto* ifs = dynamic_cast<const JavaIfStmt*>(s)) {
      walk_expr(ifs->cond);
      walk_block(ifs->then_block);
      for (const auto& ei : ifs->else_ifs) {
        walk_expr(ei.cond);
        walk_block(ei.block);
      }
      walk_block(ifs->else_block);
      return;
    }
    if (auto* fs = dynamic_cast<const JavaForStmt*>(s)) {
      scopes.push_back(std::set<std::string>());
      for (const AstStmt* init : fs->inits) walk_stmt(init);
      walk_expr(fs->cond);
      for (const AstStmt* upd : fs->updates) walk_stmt(upd);
      if (fs->enhanced_var != nullptr) {
        walk_expr(fs->iterable);
        scopes.back().insert(fs->enhanced_var->name);
      }
      walk_block(fs->body);
      scopes.pop_back();
      return;
    }
    if (auto* ws = dynamic_cast<const JavaWhileStmt*>(s)) {
      walk_expr(ws->cond);
      walk_block(ws->body);
      return;
    }
    if (auto* dws = dynamic_cast<const JavaDoWhileStmt*>(s)) {
      walk_block(dws->body);
      walk_expr(dws->cond);
      return;
    }
    if (auto* ts = dynamic_cast<const JavaTryStmt*>(s)) {
      walk_block(ts->try_block);
      for (const auto& c : ts->catches) {
        scopes.push_back(std::set<std::string>());
        scopes.back().insert(c.var_name);
        walk_block(c.block);
        scopes.pop_back();
      }
      walk_block(ts->finally_block);
      return;
    }
    if (auto* th = dynamic_cast<const JavaThrowStmt*>(s)) {
      walk_expr(th->expr);
      return;
    }
    // JavaBreak/JavaContinue/JavaLifecycleMethod：无引用点，不下探。
  }

  // 赋值族算符（含交换）：左值是包围局部/参数的重绑定（写回丢失），
  // 记 has_enclosing_rebind；字段/下标写是经引用变异，不记。
  static bool is_assign_op(BinaryOp op) {
    return op == BinaryOp::Assign || op == BinaryOp::Swap ||
           op == BinaryOp::AddAssign || op == BinaryOp::SubAssign ||
           op == BinaryOp::MulAssign || op == BinaryOp::DivAssign ||
           op == BinaryOp::ModAssign || op == BinaryOp::BitAndAssign ||
           op == BinaryOp::BitOrAssign || op == BinaryOp::BitXorAssign;
  }

  void walk_expr(const AstExpr* e) {
    if (e == nullptr) return;
    if (auto* jr = dynamic_cast<const JavaRefExpr*>(e)) {
      add_ref(jr->ref);
      return;
    }
    if (auto* id = dynamic_cast<const IdentifierExpr*>(e)) {
      add_ident(id);
      return;
    }
    if (auto* fa = dynamic_cast<const FieldAccessExpr*>(e)) {
      walk_expr(fa->object);
      return;
    }
    if (auto* call = dynamic_cast<const CallExpr*>(e)) {
      // 裸调用的 callee 是方法名（不作值）；字段访问接收者走对象。
      if (auto* fa = dynamic_cast<const FieldAccessExpr*>(call->callee)) {
        walk_expr(fa->object);
      } else if (dynamic_cast<const IdentifierExpr*>(call->callee) ==
                 nullptr) {
        walk_expr(call->callee);
      }
      for (auto* arg : call->args) walk_expr(arg);
      for (auto* arg : call->filled_args) walk_expr(arg);
      return;
    }
    if (auto* bin = dynamic_cast<const BinaryExpr*>(e)) {
      if (is_assign_op(bin->op)) {
        // 左值是包围局部/参数标识符 -> 重绑定（写回丢失，放弃抽取）。
        if (auto* lhs_id = dynamic_cast<const IdentifierExpr*>(bin->lhs)) {
          if (!in_java_scope(lhs_id->name)) {
            const Symbol* sym = expr_symbol(lhs_id);
            if (sym != nullptr &&
                (sym->kind == SymbolKind::LocalVar ||
                 sym->kind == SymbolKind::Param)) {
              has_enclosing_rebind = true;
            }
          }
        } else {
          walk_expr(bin->lhs);
        }
        walk_expr(bin->rhs);
        return;
      }
      walk_expr(bin->lhs);
      walk_expr(bin->rhs);
      return;
    }
    if (auto* un = dynamic_cast<const UnaryExpr*>(e)) {
      if (un->op == "++" || un->op == "--") {
        if (auto* op_id =
                dynamic_cast<const IdentifierExpr*>(un->operand)) {
          if (!in_java_scope(op_id->name)) {
            const Symbol* sym = expr_symbol(op_id);
            if (sym != nullptr &&
                (sym->kind == SymbolKind::LocalVar ||
                 sym->kind == SymbolKind::Param)) {
              has_enclosing_rebind = true;
            }
          }
          return;
        }
      }
      walk_expr(un->operand);
      return;
    }
    if (auto* te = dynamic_cast<const JavaTernaryExpr*>(e)) {
      walk_expr(te->cond);
      walk_expr(te->then_expr);
      walk_expr(te->else_expr);
      return;
    }
    if (auto* nw = dynamic_cast<const JavaNewExpr*>(e)) {
      for (auto* arg : nw->args) walk_expr(arg);
      for (auto* sz : nw->array_sizes) walk_expr(sz);
      walk_expr(nw->array_init);
      // 匿名类体不下探；捕获按 sema 写回进参数（创建点求值）。
      if (nw->is_anonymous) add_captures(nw->anon_captures);
      return;
    }
    if (auto* lam = dynamic_cast<const JavaLambdaExpr*>(e)) {
      // lambda 体不下探；捕获按 sema 写回进参数（创建点求值）。
      add_captures(lam->lambda_captures);
      return;
    }
    if (auto* ix = dynamic_cast<const IndexExpr*>(e)) {
      walk_expr(ix->object);
      walk_expr(ix->index);
      return;
    }
    if (auto* ce = dynamic_cast<const CastExpr*>(e)) {
      walk_expr(ce->expr);
      return;
    }
    if (auto* be = dynamic_cast<const BelongsExpr*>(e)) {
      walk_expr(be->expr);
      return;
    }
    if (auto* te = dynamic_cast<const TupleExpr*>(e)) {
      for (auto* el : te->elements) walk_expr(el);
      return;
    }
    if (auto* al = dynamic_cast<const ArrayLiteralExpr*>(e)) {
      for (auto* el : al->elements) walk_expr(el);
      return;
    }
    if (auto* aw = dynamic_cast<const AwaitExpr*>(e)) {
      walk_expr(aw->operand);
      return;
    }
    if (auto* et = dynamic_cast<const EventTriggerExpr*>(e)) {
      for (auto* arg : et->args) walk_expr(arg);
      return;
    }
    if (auto* ce = dynamic_cast<const CodeExpr*>(e)) {
      for (const CodeRef& ref : ce->fragment.refs) add_ref(ref);
      return;
    }
    // 字面量 / CreateExpr（无参数构造）等：无引用点。
  }
};

// @code 块的 return 收集（第 3 段 W4）：首个非 null return 表达式的
// 类型 + 是否只含 return null（不下探匿名体；与
// code_block_has_valued_return 同构）。
void collect_code_block_returns(const AstStmt* s, const Type** first,
                                bool* saw_null) {
  if (s == nullptr) return;
  if (auto* rs = dynamic_cast<const JavaReturnStmt*>(s)) {
    if (rs->expr == nullptr) return;  // return;（void，已由 TD-F-515 核对）
    if (dynamic_cast<const NullLiteral*>(rs->expr) != nullptr) {
      *saw_null = true;
      return;
    }
    if (*first == nullptr) *first = expr_type(rs->expr);
    return;
  }
  if (auto* b = dynamic_cast<const BlockStmt*>(s)) {
    for (const AstStmt* sub : b->stmts)
      collect_code_block_returns(sub, first, saw_null);
    return;
  }
  if (auto* ifs = dynamic_cast<const JavaIfStmt*>(s)) {
    collect_code_block_returns(ifs->then_block, first, saw_null);
    for (const auto& ei : ifs->else_ifs)
      collect_code_block_returns(ei.block, first, saw_null);
    collect_code_block_returns(ifs->else_block, first, saw_null);
    return;
  }
  if (auto* fs = dynamic_cast<const JavaForStmt*>(s)) {
    collect_code_block_returns(fs->body, first, saw_null);
    return;
  }
  if (auto* ws = dynamic_cast<const JavaWhileStmt*>(s)) {
    collect_code_block_returns(ws->body, first, saw_null);
    return;
  }
  if (auto* dws = dynamic_cast<const JavaDoWhileStmt*>(s)) {
    collect_code_block_returns(dws->body, first, saw_null);
    return;
  }
  if (auto* ts = dynamic_cast<const JavaTryStmt*>(s)) {
    collect_code_block_returns(ts->try_block, first, saw_null);
    for (const auto& c : ts->catches)
      collect_code_block_returns(c.block, first, saw_null);
    collect_code_block_returns(ts->finally_block, first, saw_null);
    return;
  }
}

// Stage-3 W6: collect the standalone `recv.addJavascriptInterface(
// bridge, name)` calls in an extractable statement (the statement
// itself, or a block of Java statements -- the whole body block is
// commonly extracted as one $code method). Only top-level Java
// expression statements are scanned; calls nested inside if/for/try
// bodies are left unwrapped (documented W6 limitation: assign the
// bridge to a local and call at the top level).
void collect_add_js_interface_calls(
    const AstStmt* s, std::vector<const CallExpr*>& out) {
  if (auto* b = dynamic_cast<const BlockStmt*>(s)) {
    for (const AstStmt* sub : b->stmts)
      collect_add_js_interface_calls(sub, out);
    return;
  }
  auto* js = dynamic_cast<const JavaExprStmt*>(s);
  if (js == nullptr || js->expr == nullptr) return;
  auto* call = dynamic_cast<const CallExpr*>(js->expr);
  if (call == nullptr) return;
  auto* fa = dynamic_cast<const FieldAccessExpr*>(call->callee);
  if (fa == nullptr || fa->field != "addJavascriptInterface") return;
  if (call->args.empty()) return;
  out.push_back(call);
}

// Simple name of the JS bridge class for a Tie object type: the first
// class up the base chain that declares an @JavascriptInterface
// method (the DEX morph is generated per declaring class). "" when
// the type is not such a class.
std::string js_bridge_simple_name(const SymbolTable& table,
                                  const Type* type) {
  if (type == nullptr || type->kind != TypeKind::Class) return "";
  const Symbol* cls = table.lookup_class(type->qualified_name);
  for (const Symbol* c = cls; c != nullptr; c = c->base_class) {
    for (const Symbol* m : c->members)
      if (m->is_js_interface) {
        size_t dot = c->qualified_name.rfind('.');
        return dot == std::string::npos
                   ? c->qualified_name
                   : c->qualified_name.substr(dot + 1);
      }
  }
  return "";
}

std::unique_ptr<HirStmt> HirBuilder::extract_code_block(const AstStmt* s,
                                                        const LowerCtx& ctx) {
  if (ctx.in_java_code) return nullptr;  // 已在合成方法/生命周期/匿名体内
  if (ctx.cls == nullptr) return nullptr;  // 不在类内（顶层函数无持有类）
  if (!is_extractable_code_block(s)) return nullptr;
  // 带值 return + 非 void 包围方法：不抽取——return 语义归包围方法
  // （W4 前行为；带值 return 的 @code 块在非 void 方法内以内联降低，
  // return 穿透到包围方法；要取 @code 块的返回值请用 B 形态）。
  const Type* enclosing_ret = ctx.return_type;
  bool enclosing_void =
      enclosing_ret == nullptr || enclosing_ret->kind == TypeKind::Void;
  if (!enclosing_void && code_block_has_valued_return(s)) return nullptr;
  // 参数收集（源序，首次出现顺序）。
  CodeParamCollector collector(ctx, diags_, table_.interner());
  collector.walk_stmt(s);
  if (collector.failed) {
    failed_ = true;
    return nullptr;
  }
  if (collector.has_enclosing_rebind) return nullptr;  // 内联降低
  // Stage-3 W6: addJavascriptInterface with a Tie JS bridge argument.
  // The bridge must cross into the $code DEX method as the real DEX
  // shadow instance (java.lang.Object), not the raw Tie handle: the
  // $code method's parameter for the bridge is retyped to Object here
  // (its DEX descriptor becomes Ljava/lang/Object;, and the body's
  // CallBinding takes a genuine Object), and the call-site argument
  // is replaced with td_js_interface_wrap(bridge, <simple class
  // name>) below. Only for a standalone call statement with a
  // local/parameter bridge (the common shape); a field bridge has no
  // call-site value to wrap (the body reads it via the receiver), so
  // it keeps the old shape -- the pre-existing W4 hole for Tie
  // objects in $code methods (see the report).
  struct JsWrapInfo {
    std::string simple;
    const Type* bridge_type = nullptr;
  };
  std::map<std::string, JsWrapInfo> js_wrap_params;  // param name -> wrap
  {
    std::vector<const CallExpr*> js_calls;
    collect_add_js_interface_calls(s, js_calls);
    for (const CallExpr* js_call : js_calls) {
      std::string simple =
          js_bridge_simple_name(table_, expr_type(js_call->args[0]));
      if (simple.empty()) continue;
      for (auto& cp : collector.params) {
        if (cp.source == CodeParamCollector::Param::Source::Ident &&
            cp.expr == js_call->args[0]) {
          // Class java.lang.Object, not object_type(): the binding
          // signature (built from the Java descriptor) declares the
          // parameter as a Class, and the IR verifier treats the
          // Object kind as a different type from that Class.
          // B2-3: java.lang.Object is a real DEX class.
          cp.type = table_.interner().class_type("java.lang.Object", true);
          js_wrap_params[cp.name] = JsWrapInfo{simple,
                                                expr_type(js_call->args[0])};
          break;
        }
      }
    }
  }
  // 返回类型：首个非 null return 表达式的类型（sema 已以 TD-F-515
  // 核对一致）；无 return 即 void；只 return null 即 Object。
  const Type* first_ret = nullptr;
  bool saw_null_ret = false;
  collect_code_block_returns(s, &first_ret, &saw_null_ret);
  const Type* ret_type =
      first_ret != nullptr
          ? desugar_.subst_type(first_ret, ctx)
          : (saw_null_ret ? table_.interner().object_type()
                          : table_.interner().void_type());
  // 持有类（每类一个，按源码顺序建；方法按 @code 块源码位置编号）。
  const std::string cls_name =
      ctx.class_qualified_name.empty() ? ctx.cls->qualified_name
                                       : ctx.class_qualified_name;
  const std::string holder_name = cls_name + "$Code";
  HirCodeHolder* holder = nullptr;
  for (auto& h : module_->code_holders) {
    if (h->name == holder_name) {
      holder = h.get();
      break;
    }
  }
  if (holder == nullptr) {
    auto h = std::make_unique<HirCodeHolder>();
    h->name = holder_name;
    h->range = ctx.cls->range;
    holder = h.get();
    module_->code_holders.push_back(std::move(h));
  }
  const std::string method_name =
      "$code$" + std::to_string(holder->methods.size());
  // 合成方法（static；参数 = 收集器顺序；返回类型见上）。
  auto fn = std::make_unique<HirFunction>();
  fn->qualified_name = holder_name + "." + method_name;
  fn->class_name = holder_name;
  fn->range = s->range;
  fn->is_static = true;
  fn->signature.name = method_name;
  fn->signature.qualified_name = fn->qualified_name;
  fn->signature.return_type = ret_type;
  fn->signature.is_static = true;
  for (const auto& p : collector.params) {
    ParamSig ps;
    ps.name = p.name;
    ps.type = desugar_.subst_type(p.type, ctx);
    fn->signature.params.push_back(ps);
    fn->param_names.push_back(p.name);
  }
  // 方法体：in_java_code 下降低（Java 语句内联，不再抽取），引用点
  // 按参数映射改写为参数读（见 LowerCtx::code_param_for_ref）。
  LowerCtx body_ctx = ctx;
  body_ctx.in_java_code = true;
  body_ctx.return_type = ret_type;
  body_ctx.code_param_for_ref = collector.ref_to_param;
  // Stage-3 W6: body identifiers take the (possibly retyped) $code
  // parameter types (see code_param_types in desugar.h).
  for (const auto& p : collector.params)
    body_ctx.code_param_types[p.name] = desugar_.subst_type(p.type, ctx);
  auto lowered = lower_stmt(s, body_ctx);
  if (lowered == nullptr) {
    failed_ = true;
    return nullptr;
  }
  if (lowered->kind == HirStmt::Kind::Block) {
    for (auto& sub : lowered->stmts) fn->body.push_back(std::move(sub));
  } else {
    fn->body.push_back(std::move(lowered));
  }
  FunctionSignature code_sig = fn->signature;
  holder->methods.push_back(std::move(fn));
  // 调用点：CodeMethodCall 语句（参数按首次出现顺序求值）。
  auto call = std::make_unique<HirStmt>();
  call->kind = HirStmt::Kind::CodeMethodCall;
  call->range = s->range;
  auto data = std::make_unique<HirStmt::CodeMethodCallData>();
  data->holder_name = holder_name;
  data->method_name = method_name;
  data->signature = code_sig;
  for (const auto& p : collector.params) {
    std::unique_ptr<HirExpr> arg;
    auto js_wrap_it = js_wrap_params.find(p.name);
    if (js_wrap_it != js_wrap_params.end() &&
        p.source == CodeParamCollector::Param::Source::Ident) {
      // Stage-3 W6 (see above): the bridge crosses as the wrapped DEX
      // shadow instance. The wrap is a builtin call lowered in the
      // enclosing native method; its result is a java.lang.Object.
      auto bridge = lower_expr(p.expr, ctx);
      if (bridge == nullptr) {
        failed_ = true;
        return nullptr;
      }
      auto name_lit = std::make_unique<HirExpr>();
      name_lit->kind = HirExpr::Kind::StringLit;
      name_lit->range = s->range;
      name_lit->string_value = js_wrap_it->second.simple;
      name_lit->string_id = module_->intern_string(js_wrap_it->second.simple);
      name_lit->type = table_.interner().text_type();
      auto wrap = std::make_unique<HirExpr>();
      wrap->kind = HirExpr::Kind::Call;
      wrap->range = s->range;
      wrap->is_builtin = true;
      wrap->builtin_name = "td_js_interface_wrap";
      // Builtin calls take all operands from args (the HIR object is
      // not an operand for CallBuiltin -- see ir_builder lower_call_expr).
      wrap->args.push_back(std::move(bridge));
      wrap->args.push_back(std::move(name_lit));
      FunctionSignature wsig;
      wsig.return_type = table_.interner().class_type("java.lang.Object", true);
      ParamSig wp0;
      wp0.type = js_wrap_it->second.bridge_type;
      ParamSig wp1;
      wp1.type = table_.interner().text_type();
      wsig.params.push_back(wp0);
      wsig.params.push_back(wp1);
      wrap->signature = wsig;
      wrap->type = table_.interner().class_type("java.lang.Object", true);
      arg = std::move(wrap);
    } else if (p.source == CodeParamCollector::Param::Source::Receiver) {
      arg = std::make_unique<HirExpr>();
      arg->kind = HirExpr::Kind::Local;
      arg->name = "本对象";
      arg->range = s->range;
      arg->type = ctx.cls != nullptr ? ctx.cls->type : nullptr;
    } else if (p.source == CodeParamCollector::Param::Source::Ref) {
      // #引用点在包围上下文求值（无参数映射；#cls 降为 CodeRefValue，
      // IR 段发 LoadClass）。
      arg = desugar_.desugar_code_ref(*p.ref, ctx);
      if (arg == nullptr) {
        failed_ = true;
        return nullptr;
      }
    } else {  // Ident
      if (p.expr != nullptr) {
        arg = lower_expr(p.expr, ctx);
      } else {
        // 匿名捕获（expr 为空）：按名读包围局部。
        arg = std::make_unique<HirExpr>();
        arg->kind = HirExpr::Kind::Local;
        arg->name = p.name;
        arg->range = s->range;
        arg->type = p.type;
      }
      if (arg == nullptr) {
        failed_ = true;
        return nullptr;
      }
    }
    data->args.push_back(std::move(arg));
  }
  call->code_method_call = std::move(data);
  return call;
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
      // B2-3: the $code synthetic class has a DEX class_def.
      recv->type = !ctx.java_synthetic_class.empty()
                       ? table_.interner().class_type(
                             ctx.java_synthetic_class, true)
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
      // 裸字段标识符（第 3 段 W4）：$code 合成方法体 / 生命周期体内，
      // 裸标识符解析到字段时读接收者字段（FieldRead on 本对象）。裸
      // Local(字段名) 在 IR 无槽位（TD-I-102）；匿名体内不改（合成实
      // 例的字段由捕获机制处理）。
      if (sym != nullptr && sym->kind == SymbolKind::Field &&
          ctx.in_java_code && ctx.java_synthetic_class.empty()) {
        out->kind = HirExpr::Kind::FieldRead;
        out->name = id->name;
        out->type = desugar_.subst_type(expr_type(e), ctx);
        auto recv = std::make_unique<HirExpr>();
        recv->kind = HirExpr::Kind::Local;
        recv->name = "本对象";
        recv->range = e->range;
        recv->type = ctx.cls != nullptr ? ctx.cls->type : nullptr;
        out->object = std::move(recv);
        return out;
      }
      out->name = (sym != nullptr && sym->kind == SymbolKind::Class)
                      ? sym->qualified_name
                      : id->name;
    }
    out->type = desugar_.subst_type(expr_type(e), ctx);
    // $code 合成方法体内：标识符若是收集器参数，取参数的改型后类型
    // （W6：JS 桥参数改型为 Object；其余参数与 AST 类型一致）。
    if (ctx.in_java_code) {
      auto pit = ctx.code_param_types.find(id->name);
      if (pit != ctx.code_param_types.end()) out->type = pit->second;
    }
    return out;
  }
  if (auto* fa = dynamic_cast<const FieldAccessExpr*>(e)) {
    // W8 资源引用：sema 已决议为编译期常量，HIR 折叠为 IntLit
    //（两后端共用；数组形态由外层 IndexExpr 折叠，此处只折标量）。
    if (fa->is_resource_ref && !fa->is_resource_array) {
      auto out = std::make_unique<HirExpr>();
      out->kind = HirExpr::Kind::IntLit;
      out->range = e->range;
      out->int_value = static_cast<int64_t>(fa->resource_id);
      out->type = desugar_.subst_type(expr_type(e), ctx);
      return out;
    }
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
    // W8 资源数组：R.<类型>.<名>[下标] 折叠为 IntLit（下标已由
    // sema 校验为常量且在范围内；此处只作防御性检查）。
    if (auto* fa = dynamic_cast<const FieldAccessExpr*>(ix->object)) {
      if (fa->is_resource_array) {
        const auto* lit = ix->index == nullptr
                              ? nullptr
                              : dynamic_cast<const IntLiteral*>(ix->index);
        if (lit == nullptr || lit->value < 0 ||
            static_cast<uint64_t>(lit->value) >=
                fa->resource_array_values.size()) {
          failed_ = true;
          return nullptr;
        }
        auto out = std::make_unique<HirExpr>();
        out->kind = HirExpr::Kind::IntLit;
        out->range = e->range;
        out->int_value = static_cast<int64_t>(
            fa->resource_array_values[static_cast<size_t>(lit->value)]);
        out->type = desugar_.subst_type(expr_type(e), ctx);
        return out;
      }
    }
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
      // 第 3 段 W11：绑定类简单名（Context / TextView）不在
      // resolve_type_ref 的搜索域内（同 Cast 分支的 java_type_from_ref
      // 先行），须回退到绑定表；否则 target_type 为空、IR 建造器在
      // Belongs 分支解引用崩溃（W11 测试暴露）。
      if (target_type == nullptr)
        target_type = desugar_.java_type_from_ref(be->target);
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
  if (auto* aw = dynamic_cast<const AwaitExpr*>(e)) {
    // 第 4 阶段 C4：AwaitExpr 下沉为 HIR Await 节点（操作数 = 任意
    // 任务表达式，类型 = 被等任务的元素类型 T）。语句级归一（提升）
    // 与段切分由后段接管：HirBuilder::mark_async 后的 hoist_awaits
    // 把它归一为 `__await#<k> = 等待 <任务>`，IrBuilder 的状态机
    // 降法在该位置切分段并挂起（设计稿 §6.4–§6.5）。
    if (aw->operand == nullptr) {
      failed_ = true;
      return nullptr;
    }
    auto operand = lower_expr(aw->operand, ctx);
    if (operand == nullptr) {
      failed_ = true;
      return nullptr;
    }
    auto out = std::make_unique<HirExpr>();
    out->kind = HirExpr::Kind::Await;
    out->range = e->range;
    out->type = desugar_.subst_type(expr_type(e), ctx);
    out->object = std::move(operand);
    return out;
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

namespace {

// ---- 第 4 阶段 C4：await 提升（A-normal form）----
//
// 目标：IR 段的状态机降法只在语句边界切分段（见 IrBuilder）；表达式
// 里的 `等待` 须先归一为语句级形态，否则挂起时会切断正在求值的表达
// 式临时变量（临时变量须支配其使用点，挂起恢复路径绕过定义点即破
// 坏该不变式）。本提升把每个 `等待` 改写为：
//
//   __await#<k> = 等待 <任务>；   // 语句级，IR 段在此切分
//   ……原表达式中 `等待 …` 换成对 __await#<k> 的引用……
//
// 并把同一表达式里位于 `等待` 之前的非 await 子表达式溢出到
// `__hoist#<j>` 临时变量（先求值、后引用），保住源码求值顺序。
// 命名用 `#`（`__await#<k>` / `__hoist#<j>`）：`#` 不是源码标识符
// 字符，不可能与用户变量重名（与 IR 段的 `__loop#<n>` 槽位同款）。
// 提升是纯 HIR→HIR 改写，不动语义；提升出的 VarDecl 标 auto_created。
//
// 不提升的位置（留给 IR 段报 TD-I-104，见 IrBuilder）：循环首部
// 表达式（条件/起止/步长/被遍历源——每轮求值，提升到循环外是错的）、
// Match 的模式（每臂按序求值，提升到 match 外是错的）、try 体内
// 的 `等待`（finally 内联与挂起的交互未定，C4 不展开）。

bool stmt_has_await(const HirStmt& s);
bool expr_has_await(const HirExpr& e) {
  if (e.kind == HirExpr::Kind::Await) return true;
  if (e.object != nullptr && expr_has_await(*e.object)) return true;
  if (e.rhs != nullptr && expr_has_await(*e.rhs)) return true;
  if (e.length != nullptr && expr_has_await(*e.length)) return true;
  if (e.value != nullptr && expr_has_await(*e.value)) return true;
  for (const auto& el : e.elements)
    if (el != nullptr && expr_has_await(*el)) return true;
  for (const auto& a : e.args)
    if (a != nullptr && expr_has_await(*a)) return true;
  for (const auto& s : e.seq_stmts)
    if (s != nullptr && stmt_has_await(*s)) return true;
  return false;
}

bool stmt_has_await(const HirStmt& s) {
  if (s.init != nullptr && expr_has_await(*s.init)) return true;
  if (s.expr != nullptr && expr_has_await(*s.expr)) return true;
  if (s.target != nullptr && expr_has_await(*s.target)) return true;
  if (s.index != nullptr && expr_has_await(*s.index)) return true;
  if (s.cond != nullptr && expr_has_await(*s.cond)) return true;
  if (s.fail_message != nullptr && expr_has_await(*s.fail_message))
    return true;
  if (s.scrutinee != nullptr && expr_has_await(*s.scrutinee)) return true;
  if (s.event_target != nullptr && expr_has_await(*s.event_target))
    return true;
  for (const auto& a : s.event_args)
    if (a != nullptr && expr_has_await(*a)) return true;
  if (s.code_call != nullptr)
    for (const auto& a : s.code_call->args)
      if (a != nullptr && expr_has_await(*a)) return true;
  if (s.code_method_call != nullptr)
    for (const auto& a : s.code_method_call->args)
      if (a != nullptr && expr_has_await(*a)) return true;
  for (const auto& sub : s.stmts)
    if (sub != nullptr && stmt_has_await(*sub)) return true;
  if (s.then_block != nullptr && stmt_has_await(*s.then_block)) return true;
  for (const auto& ei : s.else_ifs) {
    if (ei.cond != nullptr && expr_has_await(*ei.cond)) return true;
    if (ei.block != nullptr && stmt_has_await(*ei.block)) return true;
  }
  if (s.else_block != nullptr && stmt_has_await(*s.else_block)) return true;
  for (const auto& arm : s.arms) {
    for (const auto& p : arm.patterns)
      if (p != nullptr && expr_has_await(*p)) return true;
    if (arm.block != nullptr && stmt_has_await(*arm.block)) return true;
  }
  if (s.loop_start != nullptr && expr_has_await(*s.loop_start)) return true;
  if (s.loop_end != nullptr && expr_has_await(*s.loop_end)) return true;
  if (s.loop_step != nullptr && expr_has_await(*s.loop_step)) return true;
  if (s.loop_source != nullptr && expr_has_await(*s.loop_source))
    return true;
  if (s.loop_cond != nullptr && expr_has_await(*s.loop_cond)) return true;
  if (s.loop_body != nullptr && stmt_has_await(*s.loop_body)) return true;
  if (s.loop_step_stmt != nullptr && stmt_has_await(*s.loop_step_stmt))
    return true;
  if (s.try_block != nullptr && stmt_has_await(*s.try_block)) return true;
  for (const auto& c : s.catches)
    if (c.block != nullptr && stmt_has_await(*c.block)) return true;
  if (s.finally_block != nullptr && stmt_has_await(*s.finally_block))
    return true;
  return false;
}

void hoist_stmt_list(std::vector<std::unique_ptr<HirStmt>>& stmts,
                     int& await_counter, int& hoist_counter);
std::unique_ptr<HirExpr> hoist_expr(std::unique_ptr<HirExpr> e,
                                    std::vector<std::unique_ptr<HirStmt>>& out,
                                    int& await_counter, int& hoist_counter);

// 处理一个子表达式槽位：含 await 则递归提升；否则若其后仍有含 await
// 的兄弟，按求值顺序先溢出到 __hoist 临时变量再引用。
std::unique_ptr<HirExpr> hoist_child(
    std::unique_ptr<HirExpr> child, bool later_has_await,
    std::vector<std::unique_ptr<HirStmt>>& out, int& await_counter,
    int& hoist_counter) {
  if (child == nullptr) return nullptr;
  if (expr_has_await(*child))
    return hoist_expr(std::move(child), out, await_counter, hoist_counter);
  if (later_has_await) {
    auto decl = std::make_unique<HirStmt>();
    decl->kind = HirStmt::Kind::VarDecl;
    decl->range = child->range;
    decl->name = "__hoist#" + std::to_string(hoist_counter++);
    decl->declared_type = child->type;
    decl->auto_created = true;
    std::string name = decl->name;
    const Type* type = child->type;
    SourceRange range = child->range;
    decl->init = std::move(child);
    out.push_back(std::move(decl));
    auto ref = std::make_unique<HirExpr>();
    ref->kind = HirExpr::Kind::Local;
    ref->range = range;
    ref->type = type;
    ref->name = name;
    return ref;
  }
  return child;
}

std::unique_ptr<HirExpr> hoist_expr(
    std::unique_ptr<HirExpr> e, std::vector<std::unique_ptr<HirStmt>>& out,
    int& await_counter, int& hoist_counter) {
  if (e == nullptr || !expr_has_await(*e)) return e;
  if (e->kind == HirExpr::Kind::Await) {
    std::unique_ptr<HirExpr> operand = hoist_expr(
        std::move(e->object), out, await_counter, hoist_counter);
    auto decl = std::make_unique<HirStmt>();
    decl->kind = HirStmt::Kind::VarDecl;
    decl->range = e->range;
    decl->name = "__await#" + std::to_string(await_counter++);
    decl->declared_type = e->type;
    decl->auto_created = true;
    std::string name = decl->name;
    const Type* type = e->type;
    SourceRange range = e->range;
    auto aw = std::make_unique<HirExpr>();
    aw->kind = HirExpr::Kind::Await;
    aw->range = range;
    aw->type = type;
    aw->object = std::move(operand);
    decl->init = std::move(aw);
    out.push_back(std::move(decl));
    auto ref = std::make_unique<HirExpr>();
    ref->kind = HirExpr::Kind::Local;
    ref->range = range;
    ref->type = type;
    ref->name = name;
    return ref;
  }
  switch (e->kind) {
    case HirExpr::Kind::Binary: {
      bool rhs_has = e->rhs != nullptr && expr_has_await(*e->rhs);
      e->object = hoist_child(std::move(e->object), rhs_has, out,
                              await_counter, hoist_counter);
      e->rhs = hoist_child(std::move(e->rhs), false, out, await_counter,
                           hoist_counter);
      return e;
    }
    case HirExpr::Kind::Unary:
    case HirExpr::Kind::FieldRead:
    case HirExpr::Kind::Cast:
    case HirExpr::Kind::Belongs:
      e->object = hoist_expr(std::move(e->object), out, await_counter,
                             hoist_counter);
      return e;
    case HirExpr::Kind::IndexRead: {
      bool rhs_has = e->rhs != nullptr && expr_has_await(*e->rhs);
      e->object = hoist_child(std::move(e->object), rhs_has, out,
                              await_counter, hoist_counter);
      e->rhs = hoist_child(std::move(e->rhs), false, out, await_counter,
                           hoist_counter);
      return e;
    }
    case HirExpr::Kind::Call: {
      bool any_arg_has = false;
      for (const auto& a : e->args)
        if (a != nullptr && expr_has_await(*a)) any_arg_has = true;
      e->object = hoist_child(std::move(e->object), any_arg_has, out,
                              await_counter, hoist_counter);
      for (size_t i = 0; i < e->args.size(); ++i) {
        bool later_has = false;
        for (size_t j = i + 1; j < e->args.size(); ++j)
          if (e->args[j] != nullptr && expr_has_await(*e->args[j]))
            later_has = true;
        e->args[i] = hoist_child(std::move(e->args[i]), later_has, out,
                                 await_counter, hoist_counter);
      }
      return e;
    }
    case HirExpr::Kind::Tuple:
    case HirExpr::Kind::ArrayCtor:
    case HirExpr::Kind::Create: {
      for (size_t i = 0; i < e->elements.size(); ++i) {
        bool later_has = false;
        for (size_t j = i + 1; j < e->elements.size(); ++j)
          if (e->elements[j] != nullptr && expr_has_await(*e->elements[j]))
            later_has = true;
        e->elements[i] = hoist_child(std::move(e->elements[i]), later_has,
                                     out, await_counter, hoist_counter);
      }
      if (e->length != nullptr)
        e->length = hoist_expr(std::move(e->length), out, await_counter,
                               hoist_counter);
      return e;
    }
    case HirExpr::Kind::Seq:
      hoist_stmt_list(e->seq_stmts, await_counter, hoist_counter);
      if (e->value != nullptr)
        e->value = hoist_expr(std::move(e->value), out, await_counter,
                              hoist_counter);
      return e;
    case HirExpr::Kind::SyntheticNew: {
      for (size_t i = 0; i < e->args.size(); ++i) {
        bool later_has = false;
        for (size_t j = i + 1; j < e->args.size(); ++j)
          if (e->args[j] != nullptr && expr_has_await(*e->args[j]))
            later_has = true;
        e->args[i] = hoist_child(std::move(e->args[i]), later_has, out,
                                 await_counter, hoist_counter);
      }
      return e;
    }
    default:
      // 字面量 / Local / CodeRefValue 等无子表达式：expr_has_await
      // 为真只可能来自未列出的子节点形态，保守起见原样返回（IR 段
      // 遇残留 Await 即报 TD-I-104，不静默）。
      return e;
  }
}

// 提升一个子块（Block 或单条语句）：提升出的语句留在块内；单条语句
// 提升出多条时包成 Block。HIR 侧子块恒为 Block，非 Block 分支只作
// 防御（单行体在 HIR 化时已包成 Block）。
void hoist_stmt_into(std::unique_ptr<HirStmt> s,
                     std::vector<std::unique_ptr<HirStmt>>& out,
                     int& await_counter, int& hoist_counter);
void hoist_sub_block(std::unique_ptr<HirStmt>& blk, int& await_counter,
                     int& hoist_counter) {
  if (blk == nullptr) return;
  if (blk->kind == HirStmt::Kind::Block) {
    hoist_stmt_list(blk->stmts, await_counter, hoist_counter);
    return;
  }
  std::vector<std::unique_ptr<HirStmt>> tmp;
  SourceRange range = blk->range;
  hoist_stmt_into(std::move(blk), tmp, await_counter, hoist_counter);
  if (tmp.size() == 1) {
    blk = std::move(tmp[0]);
  } else if (!tmp.empty()) {
    auto b = std::make_unique<HirStmt>();
    b->kind = HirStmt::Kind::Block;
    b->range = range;
    b->stmts = std::move(tmp);
    blk = std::move(b);
  }
}

// 递归处理一条语句的嵌套语句表（块/分支/循环体/try/match 臂），不碰
// 本语句自身的表达式（那是 hoist_stmt_into 的事）。
void hoist_nested(HirStmt& s, int& await_counter, int& hoist_counter) {
  switch (s.kind) {
    case HirStmt::Kind::Block:
      hoist_stmt_list(s.stmts, await_counter, hoist_counter);
      return;
    case HirStmt::Kind::If:
      hoist_sub_block(s.then_block, await_counter, hoist_counter);
      for (auto& ei : s.else_ifs) {
        hoist_sub_block(ei.block, await_counter, hoist_counter);
      }
      hoist_sub_block(s.else_block, await_counter, hoist_counter);
      return;
    case HirStmt::Kind::Match:
      for (auto& arm : s.arms) hoist_sub_block(arm.block, await_counter, hoist_counter);
      return;
    case HirStmt::Kind::Loop:
      // 循环首部表达式不提升（见文件头注释）；只提升体与步长语句。
      hoist_sub_block(s.loop_body, await_counter, hoist_counter);
      hoist_sub_block(s.loop_step_stmt, await_counter, hoist_counter);
      return;
    case HirStmt::Kind::Try:
      hoist_sub_block(s.try_block, await_counter, hoist_counter);
      for (auto& c : s.catches) hoist_sub_block(c.block, await_counter, hoist_counter);
      hoist_sub_block(s.finally_block, await_counter, hoist_counter);
      return;
    default:
      return;
  }
}

// 提升一条语句：先递归嵌套语句表，再提升本语句自身表达式里的 await
// （提升出的语句插到本语句之前，即 out 的当前位置）。
void hoist_stmt_into(std::unique_ptr<HirStmt> s,
                     std::vector<std::unique_ptr<HirStmt>>& out,
                     int& await_counter, int& hoist_counter) {
  if (s == nullptr) return;
  hoist_nested(*s, await_counter, hoist_counter);
  switch (s->kind) {
    case HirStmt::Kind::VarDecl:
      if (s->init != nullptr)
        s->init = hoist_expr(std::move(s->init), out, await_counter,
                             hoist_counter);
      break;
    case HirStmt::Kind::Assign:
      if (s->expr != nullptr)
        s->expr = hoist_expr(std::move(s->expr), out, await_counter,
                             hoist_counter);
      if (s->target != nullptr)
        s->target = hoist_expr(std::move(s->target), out, await_counter,
                               hoist_counter);
      break;
    case HirStmt::Kind::ExprStmt:
    case HirStmt::Kind::CallStmt:
    case HirStmt::Kind::Return:
    case HirStmt::Kind::Throw:
      if (s->expr != nullptr)
        s->expr = hoist_expr(std::move(s->expr), out, await_counter,
                             hoist_counter);
      break;
    case HirStmt::Kind::FailTask:
      if (s->expr != nullptr)
        s->expr = hoist_expr(std::move(s->expr), out, await_counter,
                             hoist_counter);
      if (s->fail_message != nullptr)
        s->fail_message = hoist_expr(std::move(s->fail_message), out,
                                     await_counter, hoist_counter);
      break;
    case HirStmt::Kind::If:
      if (s->cond != nullptr)
        s->cond = hoist_expr(std::move(s->cond), out, await_counter,
                             hoist_counter);
      for (auto& ei : s->else_ifs)
        if (ei.cond != nullptr)
          ei.cond = hoist_expr(std::move(ei.cond), out, await_counter,
                               hoist_counter);
      break;
    case HirStmt::Kind::Match:
      if (s->scrutinee != nullptr)
        s->scrutinee = hoist_expr(std::move(s->scrutinee), out,
                                  await_counter, hoist_counter);
      break;
    case HirStmt::Kind::StoreField:
      if (s->target != nullptr)
        s->target = hoist_expr(std::move(s->target), out, await_counter,
                               hoist_counter);
      if (s->expr != nullptr)
        s->expr = hoist_expr(std::move(s->expr), out, await_counter,
                             hoist_counter);
      break;
    case HirStmt::Kind::StoreElem:
      if (s->target != nullptr)
        s->target = hoist_expr(std::move(s->target), out, await_counter,
                               hoist_counter);
      if (s->index != nullptr)
        s->index = hoist_expr(std::move(s->index), out, await_counter,
                              hoist_counter);
      if (s->expr != nullptr)
        s->expr = hoist_expr(std::move(s->expr), out, await_counter,
                             hoist_counter);
      break;
    case HirStmt::Kind::RegisterEvent:
      if (s->event_target != nullptr)
        s->event_target = hoist_expr(std::move(s->event_target), out,
                                     await_counter, hoist_counter);
      break;
    case HirStmt::Kind::TriggerEvent:
      for (auto& a : s->event_args)
        a = hoist_expr(std::move(a), out, await_counter, hoist_counter);
      break;
    case HirStmt::Kind::CodeCall:
      if (s->code_call != nullptr)
        for (auto& a : s->code_call->args)
          a = hoist_expr(std::move(a), out, await_counter, hoist_counter);
      break;
    case HirStmt::Kind::CodeMethodCall:
      if (s->code_method_call != nullptr)
        for (auto& a : s->code_method_call->args)
          a = hoist_expr(std::move(a), out, await_counter, hoist_counter);
      break;
    default:
      break;
  }
  out.push_back(std::move(s));
}

void hoist_stmt_list(std::vector<std::unique_ptr<HirStmt>>& stmts,
                     int& await_counter, int& hoist_counter) {
  std::vector<std::unique_ptr<HirStmt>> out;
  for (auto& s : stmts) hoist_stmt_into(std::move(s), out, await_counter, hoist_counter);
  stmts = std::move(out);
}

void hoist_awaits(HirFunction& fn) {
  int await_counter = 0;
  int hoist_counter = 0;
  hoist_stmt_list(fn.body, await_counter, hoist_counter);
}

}  // namespace

}  // namespace tiedirect
