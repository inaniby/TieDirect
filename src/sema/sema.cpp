// sema.cpp -- Semantic analysis: Enter (registration) + Attribute
// (annotation / checking), in place on the same AST.
#include "sema.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <utility>

#include "ast_util.h"

namespace tiedirect {

namespace {
// Chinese keywords that may not be used as identifiers (design §2.1/§2.2).
bool is_reserved_word(const std::string& name) {
  static const char* kWords[] = {
      "类", "方法", "变量", "常量", "如果", "否则", "假如", "循环",
      "返回", "创建", "结束", "包名", "导入", "定义事件", "事件",
      "订阅事件", "属性读", "属性写", "退出循环", "跳过循环", "本对象",
      "父对象", "真", "假", "空", "属于", "等待", "继承", "为", "属性",
      "则", "是", "代码", "接口"};
  for (const char* w : kWords)
    if (name == w) return true;
  return false;
}
// Strip one pair of surrounding double quotes.
std::string unquote(const std::string& s) {
  if (s.size() >= 2 && s.front() == '"' && s.back() == '"')
    return s.substr(1, s.size() - 2);
  return s;
}
std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r");
  return s.substr(a, b - a + 1);
}
// Does a statement tree contain a `返回` anywhere (weak check: any
// branch counts; design §2.7.2 missing-return check)?
bool stmt_has_return(const AstStmt& s) {
  if (dynamic_cast<const ReturnStmt*>(&s) != nullptr) return true;
  if (const auto* b = dynamic_cast<const BlockStmt*>(&s)) {
    for (const AstStmt* sub : b->stmts)
      if (sub != nullptr && stmt_has_return(*sub)) return true;
    return false;
  }
  if (const auto* i = dynamic_cast<const IfStmt*>(&s)) {
    if (i->then_block != nullptr && stmt_has_return(*i->then_block))
      return true;
    for (const auto& ei : i->else_ifs)
      if (ei.block != nullptr && stmt_has_return(*ei.block)) return true;
    if (i->else_block != nullptr && stmt_has_return(*i->else_block))
      return true;
    return false;
  }
  if (const auto* l = dynamic_cast<const LoopStmt*>(&s)) {
    return l->body != nullptr && stmt_has_return(*l->body);
  }
  if (const auto* m = dynamic_cast<const MatchStmt*>(&s)) {
    for (const auto& arm : m->arms)
      if (arm.block != nullptr && stmt_has_return(*arm.block)) return true;
    return m->else_block != nullptr && stmt_has_return(*m->else_block);
  }
  return false;
}
// Does a statement tree contain an explicit `订阅事件()` statement?
bool stmt_has_subscribe(const AstStmt& s) {
  if (dynamic_cast<const SubscribeEventStmt*>(&s) != nullptr) return true;
  if (const auto* b = dynamic_cast<const BlockStmt*>(&s)) {
    for (const AstStmt* sub : b->stmts)
      if (sub != nullptr && stmt_has_subscribe(*sub)) return true;
    return false;
  }
  if (const auto* i = dynamic_cast<const IfStmt*>(&s)) {
    if (i->then_block != nullptr && stmt_has_subscribe(*i->then_block))
      return true;
    for (const auto& ei : i->else_ifs)
      if (ei.block != nullptr && stmt_has_subscribe(*ei.block)) return true;
    return i->else_block != nullptr && stmt_has_subscribe(*i->else_block);
  }
  if (const auto* l = dynamic_cast<const LoopStmt*>(&s)) {
    return l->body != nullptr && stmt_has_subscribe(*l->body);
  }
  if (const auto* m = dynamic_cast<const MatchStmt*>(&s)) {
    for (const auto& arm : m->arms)
      if (arm.block != nullptr && stmt_has_subscribe(*arm.block))
        return true;
    return m->else_block != nullptr && stmt_has_subscribe(*m->else_block);
  }
  return false;
}
}  // namespace

void Sema::set_debug_build(bool debug_build) {
  debug_build_ = debug_build;
  defines_["调试版"] = debug_build;
  defines_["正式版"] = !debug_build;
}

bool Sema::run() {
  // Main package for #sys<main_pkg>: first file's package, else "".
  if (!files_.empty() && files_[0].unit != nullptr &&
      files_[0].unit->package != nullptr)
    main_package_ = files_[0].unit->package->name;
  else
    main_package_ = "";
  enter();
  if (diags_.has_errors()) return false;
  attribute();
  manifest_.validate();
  if (diags_.has_errors()) return false;
  return true;
}

// ---------------------------------------------------------------------------
// Enter pass
// ---------------------------------------------------------------------------
void Sema::enter() {
  // Pass 1: register every class in every file (so bases and cross-file
  // references resolve regardless of file order).
  for (SemaFile& file : files_) {
    if (file.unit == nullptr) continue;
    std::string package =
        file.unit->package != nullptr ? file.unit->package->name : "";
    for (ClassDecl* cls : file.unit->classes) {
      if (cls == nullptr) continue;
      bool skip = false;
      for (const Annotation* ann : cls->annotations) {
        if (ann != nullptr && ann->name == "编译条件") {
          bool result = true;
          if (!eval_compile_condition(*ann, cls->range, file.file_path,
                                      result))
            skip = true;  // error already reported
          else if (!result) {
            cls->is_compiled_out = true;
            skip = true;
          }
          break;
        }
      }
      if (skip) continue;
      std::string qualified =
          package.empty() ? cls->name : package + "." + cls->name;
      cls->qualified_name = qualified;
      if (is_keyword_name(cls->name)) {
        diags_.error("TD-F-301",
                     "关键字不可用作标识符“" + cls->name + "”", cls->range,
                     file.file_path);
        continue;
      }
      Symbol* sym = table_.add_class(qualified, cls->name, cls->range,
                                     diags_, file.file_path);
      if (sym == nullptr) continue;  // duplicate already reported
      set_decl_symbol(cls, sym);
      for (const GenericParam& gp : cls->generic_params)
        sym->generic_params.push_back(
            GenericParamInfo{gp.name, gp.default_type});
      sym->is_generic = !cls->generic_params.empty();
    }
  }
  table_.ensure_builtins();
  // Pass 2: members, bases, annotations.
  for (SemaFile& file : files_) enter_file(file);
}

void Sema::enter_file(SemaFile& file) {
  if (file.unit == nullptr) return;
  for (ClassDecl* cls_ptr : file.unit->classes) {
    if (cls_ptr == nullptr) continue;
    ClassDecl& cls = *cls_ptr;
    if (cls.is_compiled_out || decl_symbol(&cls) == nullptr) continue;
    Symbol* sym = const_cast<Symbol*>(decl_symbol(&cls));  // Enter owns it
    // Class-level annotations (flags + Manifest-relevant ones are
    // collected in the Attribute pass).
    for (const Annotation* ann : cls.annotations) {
      if (ann == nullptr) continue;
      if (ann->name == "禁止创建对象") sym->no_create = true;
      if (ann->name == "指代类") {
        sym->kind = SymbolKind::BindingClass;
        sym->binding_binary_name = unquote(annotation_string_arg(*ann, 0));
      }
    }
    dispatch_annotations(cls.annotations, sym, cls.range, file.file_path,
                         true);
    // Base class: resolve through the checker (same-file -> same-package
    // -> imports -> unique bare name, design §2.7). A hand-rolled
    // lookup_class(base_name) would hit the unqualified builtin stub
    // ("活动", ensure_builtins) before the user's or stdlib's class
    // (D-INT-4); the greeting's 主窗口 : 活动 (stdlib 结绳.安卓.活动)
    // only resolves through the checker.
    if (cls.base != nullptr) {
      NameContext nctx{file.unit, sym, nullptr, file.file_path};
      const Type* base_type = checker_.resolve_type_ref(*cls.base, nctx);
      if (base_type != nullptr && base_type->kind == TypeKind::Class) {
        const Symbol* base =
            table_.lookup_class(base_type->qualified_name);
        if (base != nullptr) {
          sym->base_class = base;
          sym->base_name = base->qualified_name;
        }
      } else if (base_type != nullptr) {
        diags_.error("TD-F-301",
                     "未找到父类“" + cls.base->name + "”（须为类类型）",
                     cls.base->range, file.file_path);
      }
      // base_type == nullptr: resolve_type_ref already reported TD-F-301.
    }
    // Members, in declaration order (so event numbering follows source
    // order when @虚拟事件 methods and 定义事件 coexist).
    for (AstNode* member : cls.members) {
      if (member == nullptr) continue;
      if (auto* f = dynamic_cast<VarDecl*>(member))
        enter_field(sym, *f, file);
      else if (auto* c = dynamic_cast<ConstDecl*>(member))
        enter_field(sym, *c, file);
      else if (auto* m = dynamic_cast<MethodDecl*>(member))
        enter_method(sym, *m, SymbolKind::Method, file);
      else if (auto* pr = dynamic_cast<PropertyReadDecl*>(member))
        enter_property_read(sym, *pr, file);
      else if (auto* pw = dynamic_cast<PropertyWriteDecl*>(member))
        enter_property_write(sym, *pw, file);
      else if (auto* e = dynamic_cast<DefineEventDecl*>(member))
        enter_event(sym, *e, file);
      // EventBlockDecl / CodeStmt: handled in the Attribute pass.
    }
  }
}

void Sema::enter_field(Symbol* owner, AstStmt& field, SemaFile& file) {
  const std::string& file_path = file.file_path;
  std::string name;
  TypeRef* declared_type = nullptr;
  std::vector<Annotation*> anns;
  bool is_const = false;
  if (auto* v = dynamic_cast<VarDecl*>(&field)) {
    name = v->name;
    declared_type = v->type;
    anns = v->annotations;
  } else if (auto* c = dynamic_cast<ConstDecl*>(&field)) {
    name = c->name;
    declared_type = c->type;
    anns = c->annotations;
    is_const = true;
  } else {
    return;
  }
  for (const Annotation* ann : anns) {
    if (ann != nullptr && ann->name == "编译条件") {
      bool result = true;
      if (!eval_compile_condition(*ann, field.range, file_path, result))
        return;
      if (!result) {
        compiled_out_fields_.insert(&field);
        return;
      }
      break;
    }
  }
  if (is_keyword_name(name)) {
    diags_.error("TD-F-301",
                 "关键字不可用作标识符“" + name + "”", field.range,
                 file_path);
    return;
  }
  SymbolKind kind = is_const ? SymbolKind::Const : SymbolKind::Field;
  Symbol* sym = table_.add_member(owner, name, kind, field.range, diags_,
                                  file_path);
  if (sym == nullptr) return;
  sym->is_const = is_const;
  // Type is resolved in the Attribute pass; the field's declared type is
  // resolved here already so property lookup can use it early.
  if (declared_type != nullptr) {
    NameContext ctx;
    ctx.unit = file.unit;
    ctx.current_class = owner;
    ctx.file_path = file_path;
    if (const Type* t = checker_.resolve_type_ref(*declared_type, ctx))
      sym->type = t;
  }
}

void Sema::enter_method(Symbol* owner, MethodDecl& m, SymbolKind kind,
                        SemaFile& file) {
  const std::string& file_path = file.file_path;
  for (const Annotation* ann : m.annotations) {
    if (ann != nullptr && ann->name == "编译条件") {
      bool result = true;
      if (!eval_compile_condition(*ann, m.range, file_path, result)) return;
      if (!result) {
        compiled_out_.insert(&m);
        return;
      }
      break;
    }
  }
  if (is_keyword_name(m.name)) {
    diags_.error("TD-F-301", "关键字不可用作标识符“" + m.name + "”",
                 m.range, file_path);
    return;
  }
  // @异步方法 with a declared return type -> TD-F-305 (§2.4 #4a).
  bool is_async = false;
  for (const Annotation* ann : m.annotations)
    if (ann != nullptr && ann->name == "异步方法") is_async = true;
  if (is_async && m.return_type != nullptr) {
    diags_.error("TD-F-305",
                 "异步方法不能声明返回类型（第 1 阶段只接受标注；完整协"
                 "程在第 4 阶段以后）",
                 m.range, file_path);
    return;
  }
  Symbol* sym =
      table_.add_member(owner, m.name, kind, m.range, diags_, file_path);
  if (sym == nullptr) return;
  dispatch_annotations(m.annotations, sym, m.range, file_path, false);
  // Signature skeleton (parameter names / type names / return type name).
  NameContext ctx;
  ctx.unit = file.unit;
  ctx.current_class = owner;
  ctx.file_path = file_path;
  sym->signature.name = m.name;
  sym->signature.qualified_name = owner->qualified_name + "." + m.name;
  sym->signature.is_static = sym->is_static;
  sym->signature.has_this = !sym->is_static;
  sym->signature.this_type = owner->type;
  for (const Param& p : m.params) {
    if (is_keyword_name(p.name)) {
      diags_.error("TD-F-301",
                   "关键字不可用作标识符“" + p.name + "”", p.range,
                   file_path);
      continue;
    }
    const Type* t = p.type != nullptr
                        ? checker_.resolve_type_ref(*p.type, ctx)
                        : nullptr;
    sym->signature.params.push_back(
        ParamSig{p.name, t, p.default_expr != nullptr});
  }
  if (m.return_type != nullptr) {
    sym->signature.return_type =
        checker_.resolve_type_ref(*m.return_type, ctx);
  } else {
    sym->signature.return_type = interner_.void_type();
  }
  sym->type = interner_.function_type(
      std::make_shared<FunctionSignature>(sym->signature));
  // Same-name same-shape method = duplicate (overloads differ by shape).
  for (const Symbol* other : owner->members) {
    if (other == sym || other->name != m.name) continue;
    if (!other->is_method_like()) continue;
    if (other->signature.same_shape_as(sym->signature)) {
      diags_.error("TD-F-301",
                   "重复定义方法“" + m.name + "”（与第 " +
                       std::to_string(other->range.begin.line) +
                       " 行的同名同签名方法重复）",
                   m.range, file_path);
      return;
    }
  }
  set_decl_symbol(&m, sym);
  method_decls_[sym] = &m;
  // @虚拟事件 methods are registered into the class event table too
  // (design §3.8 #11): subclasses see base @虚拟事件 events through
  // the base-chain event lookup, e.g. 主窗口 sees 活动.创建完毕.
  if (sym->is_virtual_event) {
    if (std::find(owner->event_names.begin(), owner->event_names.end(),
                  m.name) == owner->event_names.end()) {
      owner->event_names.push_back(m.name);
      int number = static_cast<int>(owner->event_names.size());
      events_.push_back(EventInfo{owner->qualified_name, m.name, number,
                                  sym->signature, m.range});
    }
  }
}

// Property read/write declarations share the method skeleton shape:
// no parameters (read) / exactly one parameter (write).
void Sema::enter_property_read(Symbol* owner, PropertyReadDecl& p,
                               SemaFile& file) {
  const std::string& file_path = file.file_path;
  for (const Annotation* ann : p.annotations) {
    if (ann != nullptr && ann->name == "编译条件") {
      bool result = true;
      if (!eval_compile_condition(*ann, p.range, file_path, result)) return;
      if (!result) {
        compiled_out_reads_.insert(&p);
        return;
      }
      break;
    }
  }
  if (is_keyword_name(p.name)) {
    diags_.error("TD-F-301", "关键字不可用作标识符“" + p.name + "”",
                 p.range, file_path);
    return;
  }
  Symbol* sym = table_.add_member(owner, p.name, SymbolKind::PropertyRead,
                                  p.range, diags_, file_path);
  if (sym == nullptr) return;
  dispatch_annotations(p.annotations, sym, p.range, file_path, false);
  NameContext ctx;
  ctx.unit = file.unit;
  ctx.current_class = owner;
  ctx.file_path = file_path;
  sym->signature.name = p.name;
  sym->signature.qualified_name = owner->qualified_name + "." + p.name;
  sym->signature.is_static = sym->is_static;
  sym->signature.has_this = !sym->is_static;
  sym->signature.this_type = owner->type;
  sym->signature.return_type =
      p.return_type != nullptr
          ? checker_.resolve_type_ref(*p.return_type, ctx)
          : interner_.void_type();
  sym->type = interner_.function_type(
      std::make_shared<FunctionSignature>(sym->signature));
  set_decl_symbol(&p, sym);
}

void Sema::enter_property_write(Symbol* owner, PropertyWriteDecl& p,
                                SemaFile& file) {
  const std::string& file_path = file.file_path;
  for (const Annotation* ann : p.annotations) {
    if (ann != nullptr && ann->name == "编译条件") {
      bool result = true;
      if (!eval_compile_condition(*ann, p.range, file_path, result)) return;
      if (!result) {
        compiled_out_writes_.insert(&p);
        return;
      }
      break;
    }
  }
  if (is_keyword_name(p.name)) {
    diags_.error("TD-F-301", "关键字不可用作标识符“" + p.name + "”",
                 p.range, file_path);
    return;
  }
  Symbol* sym = table_.add_member(owner, p.name, SymbolKind::PropertyWrite,
                                  p.range, diags_, file_path);
  if (sym == nullptr) return;
  dispatch_annotations(p.annotations, sym, p.range, file_path, false);
  NameContext ctx;
  ctx.unit = file.unit;
  ctx.current_class = owner;
  ctx.file_path = file_path;
  sym->signature.name = p.name;
  sym->signature.qualified_name = owner->qualified_name + "." + p.name;
  sym->signature.is_static = sym->is_static;
  sym->signature.has_this = !sym->is_static;
  sym->signature.this_type = owner->type;
  if (is_keyword_name(p.param.name)) {
    diags_.error("TD-F-301",
                 "关键字不可用作标识符“" + p.param.name + "”",
                 p.param.range, file_path);
  } else {
    const Type* t = p.param.type != nullptr
                        ? checker_.resolve_type_ref(*p.param.type, ctx)
                        : nullptr;
    sym->signature.params.push_back(
        ParamSig{p.param.name, t, p.param.default_expr != nullptr});
  }
  sym->signature.return_type = interner_.void_type();
  sym->type = interner_.function_type(
      std::make_shared<FunctionSignature>(sym->signature));
  set_decl_symbol(&p, sym);
}

void Sema::enter_event(Symbol* owner, DefineEventDecl& e,
                       SemaFile& file) {
  const std::string& file_path = file.file_path;
  if (is_keyword_name(e.name)) {
    diags_.error("TD-F-301", "关键字不可用作标识符“" + e.name + "”",
                 e.range, file_path);
    return;
  }
  Symbol* sym =
      table_.add_member(owner, e.name, SymbolKind::Event, e.range, diags_,
                        file_path);
  if (sym == nullptr) return;
  NameContext ctx;
  ctx.unit = file.unit;
  ctx.current_class = owner;
  ctx.file_path = file_path;
  sym->signature.name = e.name;
  sym->signature.qualified_name = owner->qualified_name + "." + e.name;
  sym->signature.is_event = true;
  sym->signature.has_this = true;
  sym->signature.this_type = owner->type;
  for (const Param& p : e.params) {
    const Type* t = p.type != nullptr
                        ? checker_.resolve_type_ref(*p.type, ctx)
                        : nullptr;
    sym->signature.params.push_back(
        ParamSig{p.name, t, p.default_expr != nullptr});
  }
  sym->signature.return_type =
      e.return_type != nullptr
          ? checker_.resolve_type_ref(*e.return_type, ctx)
          : interner_.void_type();
  sym->type = interner_.function_type(
      std::make_shared<FunctionSignature>(sym->signature));
  owner->event_names.push_back(e.name);
  e.number = static_cast<int>(owner->event_names.size());
  set_decl_symbol(&e, sym);
  events_.push_back(EventInfo{owner->qualified_name, e.name, e.number,
                              sym->signature, e.range});
}

bool Sema::is_known_annotation(const std::string& name) const {
  static const char* kKnown[] = {
      "静态", "隐藏", "禁止创建对象", "输出名", "强制输出", "禁止输出",
      "虚拟方法", "虚拟事件", "属性读", "属性写", "运算符重载",
      "隐式操作", "异步方法", "编译条件", "组件配置", "布局属性",
      "指代类", "导入Java", "外部依赖库", "外部动态库", "附加权限",
      "附加清单", "废弃使用", "禁止继承", "属性需求"};
  for (const char* k : kKnown)
    if (name == k) return true;
  return false;
}

bool Sema::dispatch_annotations(const std::vector<Annotation*>& anns,
                                Symbol* sym, SourceRange range,
                                const std::string& file_path,
                                bool is_class_level) {
  bool ok = true;
  for (const Annotation* ann_ptr : anns) {
    if (ann_ptr == nullptr) continue;
    const Annotation& ann = *ann_ptr;
    if (ann.name == "编译条件") continue;  // evaluated by the caller
    if (ann.name == "外部Java文件") {
      diags_.error("TD-F-507",
                   "已放弃：@外部Java文件 不再支持，外部 Java 代码请以 "
                   "jar/aar 形态经 @外部依赖库 提供（新编译器不编译 Java "
                   "源码）",
                   range, file_path);
      ok = false;
      continue;
    }
    static const char* kUnsupported[] = {
        "前缀代码", "后缀代码", "嵌入式代码", "外部JS文件", "导入JS模块",
        "附加元数据", "外部源文件", "导入头文件"};
    bool unsupported = false;
    for (const char* u : kUnsupported)
      if (ann.name == u) unsupported = true;
    if (unsupported) {
      diags_.error("TD-F-508",
                   "暂不支持：注解“@" + ann.name +
                       "”（第 1 阶段不接受；@前缀代码/@后缀代码 为透传类"
                       "注解，无转译目标故不接受；HTML/C++ 平台注解不在 "
                       "Android 目标内；@嵌入式代码 随第 3 阶段方案 A 再议）",
                   range, file_path);
      ok = false;
      continue;
    }
    if (!is_known_annotation(ann.name)) {
      diags_.error("TD-F-303", "未知注解“@" + ann.name + "”", range,
                   file_path);
      ok = false;
      continue;
    }
    if (ann.name == "静态") sym->is_static = true;
    if (ann.name == "隐藏") sym->is_hidden = true;
    if (ann.name == "禁止创建对象") sym->no_create = true;
    if (ann.name == "虚拟方法") sym->is_virtual = true;
    if (ann.name == "虚拟事件") sym->is_virtual_event = true;
    if (ann.name == "属性读") sym->is_property_read = true;
    if (ann.name == "属性写") sym->is_property_write = true;
    if (ann.name == "运算符重载") sym->is_operator = true;
    if (ann.name == "异步方法") sym->is_async = true;
    if (ann.name == "隐式操作") {
      sym->annotations.push_back("隐式操作(\"cast\")");
    }
    if (ann.name == "输出名") {
      sym->annotations.push_back("输出名");
    }
    (void)is_class_level;
  }
  return ok;
}

bool Sema::is_keyword_name(const std::string& name) const {
  return is_reserved_word(name);
}

bool Sema::eval_condition_text(const std::string& text, bool& result) {
  std::string t = trim(text);
  // Left-associative chains of 且 / 或 over single terms.
  auto eval_term = [this](const std::string& term, bool& out) {
    std::string s = trim(term);
    if (s == "真") {
      out = true;
      return true;
    }
    if (s == "假") {
      out = false;
      return true;
    }
    if (s.rfind("已定义(", 0) == 0 && s.back() == ')') {
      std::string name = trim(s.substr(5, s.size() - 6));
      auto it = defines_.find(name);
      out = it != defines_.end() && it->second;
      return true;
    }
    if (s.rfind("未定义(", 0) == 0 && s.back() == ')') {
      std::string name = trim(s.substr(5, s.size() - 6));
      auto it = defines_.find(name);
      out = !(it != defines_.end() && it->second);
      return true;
    }
    return false;  // not a constant expression
  };
  // Split on top-level 且 / 或 (no parentheses in stage 1).
  std::vector<std::string> terms;
  std::vector<std::string> ops;
  std::string rest = t;
  while (true) {
    size_t and_pos = rest.find("且");
    size_t or_pos = rest.find("或");
    size_t pos = std::string::npos;
    std::string op;
    if (and_pos != std::string::npos &&
        (or_pos == std::string::npos || and_pos < or_pos)) {
      pos = and_pos;
      op = "且";
    } else if (or_pos != std::string::npos) {
      pos = or_pos;
      op = "或";
    }
    if (pos == std::string::npos) {
      terms.push_back(rest);
      break;
    }
    terms.push_back(rest.substr(0, pos));
    ops.push_back(op);
    rest = rest.substr(pos + op.size());
  }
  bool acc = false;
  if (!eval_term(terms[0], acc)) return false;
  for (size_t i = 0; i < ops.size(); ++i) {
    bool v = false;
    if (!eval_term(terms[i + 1], v)) return false;
    acc = ops[i] == "且" ? (acc && v) : (acc || v);
  }
  result = acc;
  return true;
}

bool Sema::eval_compile_condition(const Annotation& ann, SourceRange range,
                                  const std::string& file_path,
                                  bool& result) {
  std::string arg = annotation_string_arg(ann, 0);
  if (arg.empty()) {
    diags_.error("TD-F-307", "编译条件表达式必须为常量", range, file_path);
    return false;
  }
  if (!eval_condition_text(arg, result)) {
    diags_.error("TD-F-307", "编译条件表达式必须为常量", range, file_path);
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// Attribute pass
// ---------------------------------------------------------------------------
void Sema::attribute() {
  for (SemaFile& file : files_) attribute_file(file);
}

void Sema::attribute_file(SemaFile& file) {
  if (file.unit == nullptr) return;
  for (ClassDecl* cls_ptr : file.unit->classes) {
    if (cls_ptr == nullptr) continue;
    ClassDecl& cls = *cls_ptr;
    if (cls.is_compiled_out || decl_symbol(&cls) == nullptr) continue;
    attribute_class(file, cls);
    manifest_.collect_from_class(cls, file.file_path);
  }
}

void Sema::check_base_cycles(const Symbol* cls,
                             const std::string& file_path) {
  std::set<const Symbol*> seen;
  for (const Symbol* c = cls; c != nullptr; c = c->base_class) {
    if (!seen.insert(c).second) {
      diags_.error("TD-F-301",
                   "循环继承（类“" + cls->qualified_name + "”的继承链成环）",
                   cls->range, file_path);
      return;
    }
  }
}

bool Sema::class_auto_subscribes(const Symbol* cls) const {
  // Stage-1 rule (§11 #20 proposal + DECISIONS.md #11): window,
  // component container and custom component classes auto-subscribe.
  // 活动 is the window base class of the greeting stdlib, so it counts
  // as a window here (see DEVIATIONS.md D-11).
  static const char* kAuto[] = {"窗口", "活动", "组件容器", "自定义组件"};
  for (const Symbol* c = cls; c != nullptr; c = c->base_class) {
    for (const char* a : kAuto)
      if (c->qualified_name == a || c->name == a) return true;
  }
  return false;
}

void Sema::attribute_class(SemaFile& file, ClassDecl& cls) {
  const Symbol* cls_sym = decl_symbol(&cls);
  check_base_cycles(cls_sym, file.file_path);
  // Members, in declaration order.
  for (AstNode* member : cls.members) {
    if (member == nullptr) continue;
    if (auto* f = dynamic_cast<VarDecl*>(member)) {
      if (compiled_out_fields_.count(f) != 0) continue;
      attribute_field_init(file, cls, *f);
    } else if (auto* c = dynamic_cast<ConstDecl*>(member)) {
      if (compiled_out_fields_.count(c) != 0) continue;
      attribute_field_init(file, cls, *c);
    } else if (auto* m = dynamic_cast<MethodDecl*>(member)) {
      attribute_method(file, cls, *m);
    } else if (auto* pr = dynamic_cast<PropertyReadDecl*>(member)) {
      attribute_property_read(file, cls, *pr);
    } else if (auto* pw = dynamic_cast<PropertyWriteDecl*>(member)) {
      attribute_property_write(file, cls, *pw);
    } else if (auto* eb = dynamic_cast<EventBlockDecl*>(member)) {
      attribute_event_block(file, cls, *eb);
    }
    // CodeStmt members: resolved in check paths that contain them.
  }
  validate_component_config(file, cls);
  collect_subscriptions(file, cls);
}

void Sema::validate_component_config(SemaFile& file, ClassDecl& cls) {
  for (AstNode* member : cls.members) {
    auto* f = dynamic_cast<VarDecl*>(member);
    if (f == nullptr) continue;
    const Annotation* cfg = find_annotation(f->annotations, "组件配置");
    if (cfg == nullptr) continue;
    if (f->type == nullptr) continue;
    const Type* comp_type = checker_.resolve_type_ref(
        *f->type,
        NameContext{file.unit, decl_symbol(&cls), nullptr, file.file_path});
    if (comp_type == nullptr) continue;
    const Type* base = comp_type->nullable
                           ? comp_type->non_nullable(interner_)
                           : comp_type;
    const Symbol* comp_cls =
        base->kind == TypeKind::Class
            ? table_.lookup_class(base->qualified_name)
            : nullptr;
    if (comp_cls == nullptr) {
      diags_.error("TD-F-302",
                   "@组件配置只能用于组件类型字段（字段“" + f->name +
                       "”的类型 " + comp_type->to_string() + " 不是类）",
                   f->range, file.file_path);
      continue;
    }
    // Parent layout class, when a 父布局=<field> entry names one.
    const Symbol* parent_cls = nullptr;
    for (const std::string& arg : annotation_args_texts(*cfg)) {
      size_t eq = arg.find('=');
      std::string key = trim(eq == std::string::npos ? arg
                                                      : arg.substr(0, eq));
      if (key != "父布局") continue;
      std::string parent_field =
          eq == std::string::npos ? "" : trim(arg.substr(eq + 1));
      for (AstNode* pm : cls.members) {
        auto* pf = dynamic_cast<VarDecl*>(pm);
        if (pf == nullptr || pf->name != parent_field ||
            pf->type == nullptr)
          continue;
        const Type* pt = checker_.resolve_type_ref(
            *pf->type,
            NameContext{file.unit, decl_symbol(&cls), nullptr,
                        file.file_path});
        if (pt != nullptr && pt->kind == TypeKind::Class)
          parent_cls = table_.lookup_class(pt->qualified_name);
      }
      if (parent_cls == nullptr) {
        diags_.error("TD-F-301",
                     "@组件配置的父布局字段“" + parent_field + "”未找到",
                     f->range, file.file_path);
      }
    }
    for (const std::string& arg : annotation_args_texts(*cfg)) {
      size_t eq = arg.find('=');
      std::string key = trim(eq == std::string::npos ? arg
                                                      : arg.substr(0, eq));
      if (key.empty() || key == "父布局") continue;
      if (key.front() == '$') {
        std::string attr = key.substr(1);
        if (parent_cls != nullptr &&
            table_.lookup_field(parent_cls, attr) == nullptr &&
            table_.lookup_member(parent_cls, "置" + attr).empty()) {
          diags_.error("TD-F-301",
                       "@组件配置的父布局属性“" + key +
                           "”不在父布局类上",
                       f->range, file.file_path);
        }
        continue;
      }
      if (table_.lookup_field(comp_cls, key) == nullptr &&
          table_.lookup_member(comp_cls, "置" + key).empty() &&
          table_.lookup_member(comp_cls, key).empty()) {
        diags_.error("TD-F-301",
                     "@组件配置的属性“" + key + "”不在组件类“" +
                         comp_cls->qualified_name + "”上",
                     f->range, file.file_path);
      }
    }
  }
}

void Sema::attribute_field_init(SemaFile& file, ClassDecl& cls,
                                AstStmt& field) {
  AstExpr* init = nullptr;
  TypeRef* declared_ref = nullptr;
  std::string name;
  if (auto* v = dynamic_cast<VarDecl*>(&field)) {
    init = v->init;
    declared_ref = v->type;
    name = v->name;
  } else if (auto* c = dynamic_cast<ConstDecl*>(&field)) {
    init = c->init;
    declared_ref = c->type;
    name = c->name;
  } else {
    return;
  }
  if (init == nullptr) return;
  Ctx ctx;
  ctx.unit = file.unit;
  ctx.cls = decl_symbol(&cls);
  ctx.file_path = file.file_path;
  Scope scope;
  ctx.scope = &scope;
  const Type* init_type = check_expr(init, ctx);
  if (init_type == nullptr) return;
  if (declared_ref == nullptr) {
    // Field type inference from the initialiser (design §2.3 #25).
    if (auto* v = dynamic_cast<VarDecl*>(&field))
      set_decl_type(v, init_type);
    else if (auto* c = dynamic_cast<ConstDecl*>(&field))
      set_decl_type(c, init_type);
    for (const Symbol* m : decl_symbol(&cls)->members) {
      if (m->name == name &&
          (m->kind == SymbolKind::Field || m->kind == SymbolKind::Const))
        const_cast<Symbol*>(m)->type = init_type;
    }
    return;
  }
  const Type* declared =
      checker_.resolve_type_ref(*declared_ref, NameContext{file.unit,
                                                          decl_symbol(&cls),
                                                          nullptr,
                                                          file.file_path});
  if (declared == nullptr) return;
  checker_.check_assignable(init_type, declared, init->range,
                            file.file_path,
                            dynamic_cast<const NullLiteral*>(init) !=
                                nullptr);
}

void Sema::attribute_callable_body(SemaFile& file, const Symbol* sym,
                                   const std::vector<Param>& params,
                                   TypeRef* return_type, AstStmt* body,
                                   bool is_single_line,
                                   const std::string& name, SourceRange range,
                                   Ctx& ctx) {
  // return_type is informational here: the resolved return type lives on
  // ctx.return_type (set by the caller from the symbol signature).
  (void)return_type;
  // Parameters enter the method scope.
  for (size_t i = 0; i < params.size(); ++i) {
    const Param& p = params[i];
    const Type* t = i < sym->signature.params.size()
                        ? sym->signature.params[i].type
                        : nullptr;
    Symbol* psym = table_.add_local(p.name, SymbolKind::Param, t, p.range);
    if (ctx.scope != nullptr) ctx.scope->vars[p.name] = psym;
  }
  if (is_single_line && body != nullptr) {
    auto* ret = dynamic_cast<ReturnStmt*>(body);
    AstExpr* e = ret != nullptr ? ret->expr : nullptr;
    if (e != nullptr) {
      const Type* t = check_expr(e, ctx);
      if (t != nullptr && ctx.return_type != nullptr &&
          ctx.return_type != interner_.void_type()) {
        checker_.check_assignable(t, ctx.return_type, e->range,
                                  file.file_path,
                                  dynamic_cast<const NullLiteral*>(e) !=
                                      nullptr);
      }
    }
    return;
  }
  if (body == nullptr) return;
  check_stmt(*body, ctx);
  // Missing-return check (design §2.7.2): a method with a return type
  // whose body contains no `返回` at all may fall off the end.
  if (ctx.return_type != nullptr &&
      ctx.return_type != interner_.void_type()) {
    if (!stmt_has_return(*body)) {
      diags_.error("TD-F-308",
                   "方法“" + name + "”可能无返回值", range, file.file_path);
    }
  }
}

void Sema::attribute_method(SemaFile& file, ClassDecl& cls, MethodDecl& m) {
  if (compiled_out_.count(&m) != 0) return;
  if (decl_symbol(&m) == nullptr) return;  // Enter already reported
  if (m.is_placeholder) return;            // `= ...`: no body, no IR
  const Symbol* sym = decl_symbol(&m);
  Ctx ctx;
  ctx.unit = file.unit;
  ctx.cls = decl_symbol(&cls);
  ctx.method = sym;
  ctx.method_decl = &m;
  ctx.in_async = sym->is_async;
  ctx.return_type = sym->signature.return_type;
  ctx.file_path = file.file_path;
  Scope method_scope;
  ctx.scope = &method_scope;
  attribute_callable_body(file, sym, m.params, m.return_type, m.body,
                          m.is_single_line, m.name, m.range, ctx);
}

void Sema::attribute_property_read(SemaFile& file, ClassDecl& cls,
                                   PropertyReadDecl& p) {
  if (compiled_out_reads_.count(&p) != 0) return;
  if (decl_symbol(&p) == nullptr) return;
  const Symbol* sym = decl_symbol(&p);
  Ctx ctx;
  ctx.unit = file.unit;
  ctx.cls = decl_symbol(&cls);
  ctx.method = sym;
  ctx.method_decl = &p;
  ctx.in_async = sym->is_async;
  ctx.return_type = sym->signature.return_type;
  ctx.file_path = file.file_path;
  Scope method_scope;
  ctx.scope = &method_scope;
  attribute_callable_body(file, sym, {}, p.return_type, p.body, false,
                          p.name, p.range, ctx);
}

void Sema::attribute_property_write(SemaFile& file, ClassDecl& cls,
                                    PropertyWriteDecl& p) {
  if (compiled_out_writes_.count(&p) != 0) return;
  if (decl_symbol(&p) == nullptr) return;
  const Symbol* sym = decl_symbol(&p);
  Ctx ctx;
  ctx.unit = file.unit;
  ctx.cls = decl_symbol(&cls);
  ctx.method = sym;
  ctx.method_decl = &p;
  ctx.in_async = sym->is_async;
  ctx.return_type = interner_.void_type();
  ctx.file_path = file.file_path;
  Scope method_scope;
  ctx.scope = &method_scope;
  attribute_callable_body(file, sym, {p.param}, nullptr, p.body, false,
                          p.name, p.range, ctx);
}

void Sema::attribute_event_block(SemaFile& file, ClassDecl& cls,
                                 EventBlockDecl& eb) {
  Ctx ctx;
  ctx.unit = file.unit;
  ctx.cls = decl_symbol(&cls);
  ctx.file_path = file.file_path;
  attribute_event_block_ctx(ctx, cls.qualified_name, eb);
}

void Sema::attribute_event_block_ctx(
    Ctx& ctx, const std::string& class_qualified_name, EventBlockDecl& eb) {
  Scope scope;
  scope.parent = ctx.scope;
  Scope* saved = ctx.scope;
  ctx.scope = &scope;
  // Single exit: the lambda's early returns only leave the lambda,
  // so the caller's scope is always restored below.
  auto run = [&]() {
    if (eb.target == nullptr) {
    diags_.error("TD-F-301", "事件块须写出事件对象", eb.range,
                 ctx.file_path);
    return;
  }
  const Type* target_type = check_expr(eb.target, ctx);
  if (target_type == nullptr) return;
  const Type* base = target_type->nullable
                         ? target_type->non_nullable(interner_)
                         : target_type;
  const Symbol* target_cls =
      base->kind == TypeKind::Class
          ? table_.lookup_class(base->qualified_name)
          : nullptr;
  if (target_cls == nullptr) {
    diags_.error("TD-F-301",
                 "事件对象类型“" + target_type->to_string() +
                     "”上未找到事件“" + eb.event_name + "”",
                 eb.range, ctx.file_path);
    return;
  }
  // Base-chain lookup: the event may be declared on a base class
  // (@虚拟事件 on 活动, event block on 主窗口).
  int number = table_.event_number_in_chain(target_cls, eb.event_name);
  if (number == 0) {
    diags_.error("TD-F-301",
                 "类“" + target_cls->qualified_name + "”上未定义事件“" +
                     eb.event_name + "”",
                 eb.range, ctx.file_path);
    return;
  }
  eb.resolved_event_number = number;
  // Handler name: 类.对象.事件 (design §3.8 #2).
  std::string target_name = "对象";
  if (const auto* id = dynamic_cast<const IdentifierExpr*>(eb.target)) {
    target_name = id->name == "本对象" ? "对象" : id->name;
  } else if (const auto* fa =
                 dynamic_cast<const FieldAccessExpr*>(eb.target)) {
    target_name = fa->field;
  }
  eb.handler_qualified_name =
      class_qualified_name + "." + target_name + "." + eb.event_name;
  // Parameter / return compatibility with the definition event.
  std::vector<const Symbol*> defs =
      table_.lookup_member(target_cls, eb.event_name);
  const Symbol* def = nullptr;
  for (const Symbol* d : defs)
    if (d->kind == SymbolKind::Event) def = d;
  if (def != nullptr) {
    if (eb.params.size() != def->signature.params.size()) {
      diags_.error("TD-F-302",
                   "事件块“" + eb.event_name + "”参数个数与定义事件不兼容",
                   eb.range, ctx.file_path);
      return;
    }
    const Type* def_ret = def->signature.return_type;
    const Type* eb_ret = nullptr;
    if (eb.return_type != nullptr) {
      eb_ret = checker_.resolve_type_ref(
          *eb.return_type,
          NameContext{ctx.unit, ctx.cls, nullptr, ctx.file_path});
    } else {
      eb_ret = interner_.void_type();
    }
    if (eb_ret != def_ret) {
      diags_.error("TD-F-302",
                   "事件块返回类型与定义事件不兼容（定义事件返回 " +
                       (def_ret != nullptr ? def_ret->to_string()
                                           : std::string("空")) +
                       "）",
                   eb.range, ctx.file_path);
      return;
    }
    ctx.return_type = eb_ret;
  }
  for (const Param& p : eb.params) {
    const Type* t =
        p.type != nullptr
            ? checker_.resolve_type_ref(
                  *p.type,
                  NameContext{ctx.unit, ctx.cls, nullptr, ctx.file_path})
            : nullptr;
    Symbol* psym = table_.add_local(p.name, SymbolKind::Param, t, p.range);
    scope.vars[p.name] = psym;
  }
  if (eb.body != nullptr) check_stmt(*eb.body, ctx);
  event_blocks_.push_back(EventBlockInfo{
      class_qualified_name, target_name, eb.event_name, number,
      eb.handler_qualified_name, eb.range});
  };
  run();
  ctx.scope = saved;
}

void Sema::collect_subscriptions(SemaFile& file, ClassDecl& cls) {
  bool explicit_sub = false;
  SourceRange sub_range;
  // Find the range of the first explicit 订阅事件() statement.
  std::function<void(const AstStmt&)> find_range = [&](const AstStmt& s) {
    if (explicit_sub) return;
    if (dynamic_cast<const SubscribeEventStmt*>(&s) != nullptr) {
      explicit_sub = true;
      sub_range = s.range;
      return;
    }
    if (const auto* b = dynamic_cast<const BlockStmt*>(&s)) {
      for (const AstStmt* sub : b->stmts)
        if (sub != nullptr) find_range(*sub);
      return;
    }
    if (const auto* i = dynamic_cast<const IfStmt*>(&s)) {
      if (i->then_block != nullptr) find_range(*i->then_block);
      for (const auto& ei : i->else_ifs)
        if (ei.block != nullptr) find_range(*ei.block);
      if (i->else_block != nullptr) find_range(*i->else_block);
      return;
    }
    if (const auto* l = dynamic_cast<const LoopStmt*>(&s)) {
      if (l->body != nullptr) find_range(*l->body);
      return;
    }
    if (const auto* m = dynamic_cast<const MatchStmt*>(&s)) {
      for (const auto& arm : m->arms)
        if (arm.block != nullptr) find_range(*arm.block);
      if (m->else_block != nullptr) find_range(*m->else_block);
      return;
    }
  };
  for (AstNode* member : cls.members) {
    auto* m = dynamic_cast<MethodDecl*>(member);
    if (m == nullptr || m->body == nullptr) continue;
    if (stmt_has_subscribe(*m->body)) {
      find_range(*m->body);
      break;
    }
  }
  if (explicit_sub) {
    subscriptions_.push_back(
        SubscriptionInfo{cls.qualified_name, sub_range, false});
    return;
  }
  const EventBlockDecl* first_eb = nullptr;
  for (AstNode* member : cls.members) {
    if (auto* eb = dynamic_cast<EventBlockDecl*>(member)) {
      first_eb = eb;
      break;
    }
  }
  if (first_eb == nullptr) return;
  if (class_auto_subscribes(decl_symbol(&cls))) {
    subscriptions_.push_back(
        SubscriptionInfo{cls.qualified_name, cls.range, true});
    return;
  }
  diags_.error("TD-F-311",
               "事件块未订阅（该基础类不自动订阅，请显式写“订阅事件()”）",
               first_eb->range, file.file_path);
}

// ---------------------------------------------------------------------------
// Statements
// ---------------------------------------------------------------------------
void Sema::check_block(BlockStmt& block, Ctx& ctx) {
  Scope child;
  child.parent = ctx.scope;
  Scope* saved = ctx.scope;
  ctx.scope = &child;
  for (AstStmt* s : block.stmts)
    if (s != nullptr) check_stmt(*s, ctx);
  ctx.scope = saved;
}

void Sema::check_stmt(AstStmt& s, Ctx& ctx) {
  if (auto* b = dynamic_cast<BlockStmt*>(&s)) {
    check_block(*b, ctx);
    return;
  }
  if (auto* vd = dynamic_cast<VarDecl*>(&s)) {
    check_var_decl(*vd, ctx, false);
    return;
  }
  if (auto* cd = dynamic_cast<ConstDecl*>(&s)) {
    check_var_decl(*cd, ctx, true);
    return;
  }
  if (auto* es = dynamic_cast<ExprStmt*>(&s)) {
    if (es->expr != nullptr) check_expr(es->expr, ctx);
    return;
  }
  if (auto* rs = dynamic_cast<ReturnStmt*>(&s)) {
    if (rs->expr == nullptr) {
      if (ctx.return_type != nullptr &&
          ctx.return_type != interner_.void_type()) {
        diags_.error("TD-F-308",
                     "方法须返回一个值（返回类型 " +
                         ctx.return_type->to_string() + "）",
                     s.range, ctx.file_path);
      }
      return;
    }
    if (ctx.in_async) {
      diags_.error("TD-F-306",
                   "暂不支持：异步方法返回值（完整协程在第 4 阶段以后；"
                   "第 1 阶段“返回”只能提前结束流程）",
                   s.range, ctx.file_path);
      return;
    }
    const Type* t = check_expr(rs->expr, ctx);
    if (t == nullptr) return;
    if (ctx.return_type == nullptr ||
        ctx.return_type == interner_.void_type()) {
      diags_.error("TD-F-308", "无返回类型的方法内出现带值“返回”",
                   s.range, ctx.file_path);
      return;
    }
    std::optional<Conversion> conv = checker_.check_assignable(
        t, ctx.return_type, rs->expr->range, ctx.file_path,
        dynamic_cast<const NullLiteral*>(rs->expr) != nullptr);
    if (conv.has_value()) {
      rs->expr->conversion_step = static_cast<int>(conv->step);
      set_expr_converter(rs->expr, conv->converter);
    }
    return;
  }
  if (auto* is = dynamic_cast<IfStmt*>(&s)) {
    auto check_bool = [&](AstExpr* cond, const char* what) {
      if (cond == nullptr) return;
      const Type* t = check_expr(cond, ctx);
      if (t != nullptr) {
        const Type* base = t->nullable ? t->non_nullable(interner_) : t;
        if (base->kind != TypeKind::Bool) {
          diags_.error("TD-F-302", std::string(what) + "须为逻辑型",
                       cond->range, ctx.file_path);
        }
      }
    };
    check_bool(is->cond, "如果条件");
    if (is->then_block != nullptr) check_stmt(*is->then_block, ctx);
    for (auto& ei : is->else_ifs) {
      check_bool(ei.cond, "否则条件");
      if (ei.block != nullptr) check_stmt(*ei.block, ctx);
    }
    if (is->else_block != nullptr) check_stmt(*is->else_block, ctx);
    return;
  }
  if (auto* ms = dynamic_cast<MatchStmt*>(&s)) {
    const Type* scrut = nullptr;
    if (ms->scrutinee != nullptr) scrut = check_expr(ms->scrutinee, ctx);
    for (auto& arm : ms->arms) {
      for (AstExpr* pat : arm.patterns) {
        if (pat == nullptr) continue;
        const Type* pt = check_expr(pat, ctx);
        if (scrut != nullptr && pt != nullptr) {
          checker_.binary_result("==", scrut, pt, pat->range,
                                 ctx.file_path);
        }
      }
      if (arm.block != nullptr) check_stmt(*arm.block, ctx);
    }
    if (ms->else_block != nullptr) check_stmt(*ms->else_block, ctx);
    return;
  }
  if (auto* ls = dynamic_cast<LoopStmt*>(&s)) {
    Scope loop_scope;
    loop_scope.parent = ctx.scope;
    Scope* saved = ctx.scope;
    ctx.scope = &loop_scope;
    ctx.loop_depth += 1;
    switch (ls->kind) {
      case LoopKind::Count: {
        Symbol* vsym = table_.add_local(ls->var_name, SymbolKind::LocalVar,
                                        interner_.int32_type(), s.range);
        loop_scope.vars[ls->var_name] = vsym;
        auto check_num = [&](AstExpr* e) {
          if (e == nullptr) return;
          const Type* t = check_expr(e, ctx);
          if (t != nullptr)
            checker_.check_assignable(t, interner_.int32_type(), e->range,
                                      ctx.file_path);
        };
        check_num(ls->start);
        check_num(ls->end);
        check_num(ls->step);
        break;
      }
      case LoopKind::Iter: {
        const Type* src = nullptr;
        if (ls->source != nullptr) src = check_expr(ls->source, ctx);
        const Type* item = interner_.object_type();
        if (src != nullptr) {
          const Type* base =
              src->nullable ? src->non_nullable(interner_) : src;
          if (base->kind == TypeKind::Array) {
            item = base->element;
          } else if (base->kind == TypeKind::Class) {
            // Collection class: item type from its `[]` read overload.
            const Symbol* cls = table_.lookup_class(base->qualified_name);
            if (cls != nullptr) {
              for (const Symbol* m : table_.lookup_member(cls, "[]")) {
                if (!m->signature.params.empty() &&
                    m->signature.return_type != nullptr)
                  item = m->signature.return_type;
              }
            }
            if (item == interner_.object_type()) {
              // Fall back: generic single-arg collection, e.g. 集合<T>.
              if (!base->generic_args.empty())
                item = base->generic_args[0];
            }
          } else {
            diags_.error("TD-F-302",
                         "循环遍历源须为数组或集合（实际 " +
                             src->to_string() + "）",
                         ls->source->range, ctx.file_path);
          }
        }
        Symbol* vsym = table_.add_local(ls->item_name, SymbolKind::LocalVar,
                                        item, s.range);
        loop_scope.vars[ls->item_name] = vsym;
        break;
      }
      case LoopKind::KeyValue: {
        const Type* src = nullptr;
        if (ls->source != nullptr) src = check_expr(ls->source, ctx);
        const Type* key = interner_.object_type();
        const Type* value = interner_.object_type();
        if (src != nullptr) {
          const Type* base =
              src->nullable ? src->non_nullable(interner_) : src;
          if (base->kind == TypeKind::Class &&
              base->generic_args.size() >= 2) {
            key = base->generic_args[0];
            value = base->generic_args[1];
          }
        }
        Symbol* ksym = table_.add_local(ls->key_name, SymbolKind::LocalVar,
                                        key, s.range);
        Symbol* vsym = table_.add_local(ls->value_name, SymbolKind::LocalVar,
                                        value, s.range);
        loop_scope.vars[ls->key_name] = ksym;
        loop_scope.vars[ls->value_name] = vsym;
        break;
      }
      case LoopKind::Cond: {
        if (ls->cond != nullptr) {
          const Type* t = check_expr(ls->cond, ctx);
          if (t != nullptr) {
            const Type* base =
                t->nullable ? t->non_nullable(interner_) : t;
            if (base->kind != TypeKind::Bool) {
              diags_.error("TD-F-302", "循环条件须为逻辑型",
                           ls->cond->range, ctx.file_path);
            }
          }
        }
        break;
      }
    }
    if (ls->body != nullptr) check_stmt(*ls->body, ctx);
    ctx.loop_depth -= 1;
    ctx.scope = saved;
    return;
  }
  if (dynamic_cast<BreakStmt*>(&s) != nullptr ||
      dynamic_cast<ContinueStmt*>(&s) != nullptr) {
    if (ctx.loop_depth == 0) {
      diags_.error("TD-F-309",
                   dynamic_cast<BreakStmt*>(&s) != nullptr
                       ? "“退出循环”只能在循环内使用"
                       : "“跳过循环”只能在循环内使用",
                   s.range, ctx.file_path);
    }
    return;
  }
  if (dynamic_cast<SubscribeEventStmt*>(&s) != nullptr) {
    return;  // arity is a parser concern; collection in collect_subscriptions
  }
  if (auto* cs = dynamic_cast<CodeStmt*>(&s)) {
    CodeBContext cctx;
    cctx.current_class = ctx.cls;
    cctx.current_method = ctx.method;
    cctx.in_static_method =
        ctx.method != nullptr && ctx.method->is_static;
    cctx.file_path = ctx.file_path;
    cctx.main_package = main_package_;
    cctx.source_path = ctx.file_path;
    cctx.compile_time = compile_time_;
    code_resolver_.resolve(*cs, cctx);
    return;
  }
  if (dynamic_cast<EventBlockDecl*>(&s) != nullptr) {
    // Event block inside a method body (stage-2 §4 item 2, S2-N25):
    // a compile-time error, not a silent drop. A method returns and
    // unregisters, so an asynchronously delivered event could never
    // reach a local subscription; the block belongs in the class
    // body. The HIR silent-drop branch is deleted with this.
    diags_.error("TD-F-312",
                 "事件块只许出现在类体，请把事件块移到类体",
                 s.range, ctx.file_path);
    return;
  }
}

// Local variable / constant declaration statement.
void Sema::check_var_decl(AstStmt& s, Ctx& ctx, bool is_const) {
  std::string name;
  TypeRef* declared_ref = nullptr;
  AstExpr* init = nullptr;
  if (auto* v = dynamic_cast<VarDecl*>(&s)) {
    name = v->name;
    declared_ref = v->type;
    init = v->init;
  } else if (auto* c = dynamic_cast<ConstDecl*>(&s)) {
    name = c->name;
    declared_ref = c->type;
    init = c->init;
  } else {
    return;
  }
  if (is_keyword_name(name)) {
    diags_.error("TD-F-301",
                 "关键字不可用作标识符“" + name + "”", s.range,
                 ctx.file_path);
    return;
  }
  const Type* declared = nullptr;
  if (declared_ref != nullptr) {
    NameContext nctx{ctx.unit, ctx.cls, ctx.scope, ctx.file_path};
    declared = checker_.resolve_type_ref(*declared_ref, nctx);
    if (declared == nullptr) return;
  }
  const Type* init_type = nullptr;
  if (init != nullptr) init_type = check_expr(init, ctx);
  const Type* var_type = declared;
  if (var_type == nullptr) {
    if (init_type == nullptr) {
      diags_.error("TD-F-302",
                   "变量“" + name +
                       "”无显式类型又无初始化表达式，无法推断类型",
                   s.range, ctx.file_path);
      return;
    }
    var_type = init_type;
    if (auto* v = dynamic_cast<VarDecl*>(&s)) set_decl_type(v, var_type);
    else if (auto* c = dynamic_cast<ConstDecl*>(&s))
      set_decl_type(c, var_type);
  } else if (init_type != nullptr) {
    if (dynamic_cast<const TupleExpr*>(init) != nullptr &&
        var_type->kind == TypeKind::Class) {
      // Step 6: tuple construction.
      const auto* tup = dynamic_cast<const TupleExpr*>(init);
      const Symbol* conv = checker_.conversions().find_tuple_construct(
          init_type, var_type, tup->elements.size());
      if (conv != nullptr) {
        init->conversion_step =
            static_cast<int>(ConversionStep::TupleConstruct);
        set_expr_converter(init, conv);
      } else {
        checker_.check_assignable(init_type, var_type, init->range,
                                  ctx.file_path);
      }
    } else {
      std::optional<Conversion> conv = checker_.check_assignable(
          init_type, var_type, init->range, ctx.file_path,
          dynamic_cast<const NullLiteral*>(init) != nullptr);
      if (conv.has_value()) {
        init->conversion_step = static_cast<int>(conv->step);
        set_expr_converter(init, conv->converter);
      }
    }
  }
  if (ctx.scope != nullptr) {
    if (ctx.scope->vars.count(name) != 0) {
      diags_.error("TD-F-301",
                   "重复定义“" + name + "”", s.range, ctx.file_path);
      return;
    }
    Symbol* vsym = table_.add_local(
        name, is_const ? SymbolKind::Const : SymbolKind::LocalVar,
        var_type, s.range);
    vsym->is_const = is_const;
    ctx.scope->vars[name] = vsym;
  }
}

// ---------------------------------------------------------------------------
// Expressions
// ---------------------------------------------------------------------------
const Type* Sema::check_expr(AstExpr* e, Ctx& ctx) {
  if (e == nullptr) return nullptr;
  if (auto* lit = dynamic_cast<IntLiteral*>(e)) {
    set_expr_type(e, lit->is_long ? interner_.int64_type()
                                  : interner_.int32_type());
    return expr_type(e);
  }
  if (auto* lit = dynamic_cast<FloatLiteral*>(e)) {
    set_expr_type(e, lit->is_float ? interner_.float32_type()
                                   : interner_.float64_type());
    return expr_type(e);
  }
  if (dynamic_cast<CharLiteral*>(e) != nullptr) {
    set_expr_type(e, interner_.int32_type());
    return expr_type(e);
  }
  if (dynamic_cast<StringLiteral*>(e) != nullptr ||
      dynamic_cast<LongStringLiteral*>(e) != nullptr) {
    set_expr_type(e, interner_.text_type());
    return expr_type(e);
  }
  if (dynamic_cast<BoolLiteral*>(e) != nullptr) {
    set_expr_type(e, interner_.bool_type());
    return expr_type(e);
  }
  if (dynamic_cast<NullLiteral*>(e) != nullptr) {
    set_expr_type(e, interner_.nullable_of(interner_.object_type()));
    return expr_type(e);
  }
  if (auto* id = dynamic_cast<IdentifierExpr*>(e)) {
    if (id->name == "本对象") {
      if (ctx.cls == nullptr) {
        diags_.error("TD-F-301", "本对象只能出现在类方法内", e->range,
                     ctx.file_path);
        return nullptr;
      }
      set_expr_symbol(e, ctx.cls);
      set_expr_type(e, ctx.cls->type);
      return expr_type(e);
    }
    NameContext nctx{ctx.unit, ctx.cls, ctx.scope, ctx.file_path};
    const Symbol* sym = checker_.resolve_name(id->name, nctx, e->range);
    if (sym == nullptr) return nullptr;
    set_expr_symbol(e, sym);
    if (sym->kind == SymbolKind::Class) {
      set_expr_type(e, sym->type);
      return expr_type(e);
    }
    if (sym->is_method_like()) {
      diags_.error("TD-F-301",
                   "方法“" + id->name + "”须调用，不能作值", e->range,
                   ctx.file_path);
      return nullptr;
    }
    set_expr_type(e, sym->type);
    return expr_type(e);
  }
  if (auto* fa = dynamic_cast<FieldAccessExpr*>(e)) {
    return check_field_access(*fa, ctx);
  }
  if (auto* call = dynamic_cast<CallExpr*>(e)) {
    return check_call(*call, ctx);
  }
  if (auto* ce = dynamic_cast<CreateExpr*>(e)) {
    if (ce->type == nullptr) return nullptr;
    NameContext nctx{ctx.unit, ctx.cls, ctx.scope, ctx.file_path};
    const Type* t = checker_.resolve_type_ref(*ce->type, nctx);
    if (t == nullptr) return nullptr;
    const Type* base = t->nullable ? t->non_nullable(interner_) : t;
    if (base->kind != TypeKind::Class) {
      diags_.error("TD-F-302",
                   "创建 的目标须为类类型（实际 " + t->to_string() + "）",
                   e->range, ctx.file_path);
      return nullptr;
    }
    const Symbol* cls = table_.lookup_class(base->qualified_name);
    if (cls != nullptr && cls->no_create) {
      diags_.error("TD-F-302",
                   "类“" + base->qualified_name +
                       "”标有 @禁止创建对象，不能创建",
                   e->range, ctx.file_path);
      return nullptr;
    }
    set_expr_type(e, t);
    return expr_type(e);
  }
  if (auto* ix = dynamic_cast<IndexExpr*>(e)) {
    if (ix->object == nullptr || ix->index == nullptr) return nullptr;
    const Type* obj = check_expr(ix->object, ctx);
    const Type* idx = check_expr(ix->index, ctx);
    if (obj == nullptr || idx == nullptr) return nullptr;
    checker_.check_assignable(idx, interner_.int32_type(), ix->index->range,
                              ctx.file_path);
    const Type* base = obj->nullable ? obj->non_nullable(interner_) : obj;
    if (base->kind == TypeKind::Array) {
      set_expr_type(e, base->element);
      return expr_type(e);
    }
    if (base->kind == TypeKind::Class) {
      const Symbol* cls = table_.lookup_class(base->qualified_name);
      if (cls != nullptr) {
        std::vector<const Symbol*> cands =
            table_.lookup_member(cls, "[]");
        const Symbol* m = checker_.resolve_overload(
            cands, {interner_.int32_type()}, e->range, "[]");
        if (m != nullptr) {
          set_expr_callee(e, m);
          FunctionSignature sig = table_.substituted_signature(m, base);
          set_expr_type(e, sig.return_type);
          return expr_type(e);
        }
        return nullptr;
      }
    }
    diags_.error("TD-F-302",
                 "类型“" + obj->to_string() + "”不支持索引访问", e->range,
                 ctx.file_path);
    return nullptr;
  }
  if (auto* cast = dynamic_cast<CastExpr*>(e)) {
    if (cast->expr == nullptr || cast->target == nullptr) return nullptr;
    const Type* from = check_expr(cast->expr, ctx);
    NameContext nctx{ctx.unit, ctx.cls, ctx.scope, ctx.file_path};
    const Type* to = checker_.resolve_type_ref(*cast->target, nctx);
    if (from == nullptr || to == nullptr) return nullptr;
    std::optional<Conversion> conv =
        checker_.conversions().try_convert(from, to);
    if (!conv.has_value() ||
        (conv->step != ConversionStep::Exact &&
         conv->step != ConversionStep::Inherit &&
         conv->step != ConversionStep::Numeric &&
         conv->step != ConversionStep::UserDefined)) {
      diags_.error("TD-F-302",
                   "显式转换不成立（" + from->to_string() + " -> " +
                       to->to_string() + "）",
                   e->range, ctx.file_path);
      return nullptr;
    }
    e->conversion_step = static_cast<int>(conv->step);
    set_expr_type(e, to);
    return expr_type(e);
  }
  if (auto* be = dynamic_cast<BelongsExpr*>(e)) {
    if (be->expr == nullptr || be->target == nullptr) return nullptr;
    const Type* lhs = check_expr(be->expr, ctx);
    NameContext nctx{ctx.unit, ctx.cls, ctx.scope, ctx.file_path};
    const Type* rhs = checker_.resolve_type_ref(*be->target, nctx);
    if (lhs == nullptr || rhs == nullptr) return nullptr;
    if (!checker_.check_belongs(lhs, rhs, e->range, ctx.file_path))
      return nullptr;
    set_expr_type(e, interner_.bool_type());
    return expr_type(e);
  }
  if (auto* bin = dynamic_cast<BinaryExpr*>(e)) {
    if (bin->op == BinaryOp::Assign) return check_assign(*bin, ctx);
    if (bin->op == BinaryOp::Swap) {
      if (bin->lhs == nullptr || bin->rhs == nullptr) return nullptr;
      const Type* lt = check_expr(bin->lhs, ctx);
      const Type* rt = check_expr(bin->rhs, ctx);
      if (lt == nullptr || rt == nullptr) return nullptr;
      if (lt != rt) {
        diags_.error("TD-F-302",
                     "交换两侧类型须一致（" + lt->to_string() + " 与 " +
                         rt->to_string() + "）",
                     e->range, ctx.file_path);
        return nullptr;
      }
      set_expr_type(e, interner_.void_type());
      return expr_type(e);
    }
    return check_binary(*bin, ctx);
  }
  if (auto* un = dynamic_cast<UnaryExpr*>(e)) {
    if (un->operand == nullptr) return nullptr;
    const Type* t = check_expr(un->operand, ctx);
    if (t == nullptr) return nullptr;
    if ((un->op == "+" || un->op == "-") && t->is_numeric()) {
      set_expr_type(e, t);
      return expr_type(e);
    }
    diags_.error("TD-F-302",
                 "一元运算符“" + un->op + "”不适用于类型 " +
                     t->to_string(),
                 e->range, ctx.file_path);
    return nullptr;
  }
  if (auto* tup = dynamic_cast<TupleExpr*>(e)) {
    std::vector<const Type*> elems;
    for (AstExpr* el : tup->elements) {
      const Type* t = check_expr(el, ctx);
      if (t == nullptr) return nullptr;
      elems.push_back(t);
    }
    set_expr_type(e, interner_.tuple_of(elems));
    return expr_type(e);
  }
  if (auto* arr = dynamic_cast<ArrayLiteralExpr*>(e)) {
    const Type* elem = nullptr;
    for (AstExpr* el : arr->elements) {
      if (el == nullptr) continue;
      const Type* t = check_expr(el, ctx);
      if (t == nullptr) return nullptr;
      if (elem == nullptr) {
        elem = t;
      } else if (t != elem) {
        std::optional<Conversion> conv =
            checker_.conversions().try_convert(t, elem);
        if (!conv.has_value() ||
            conv->step == ConversionStep::UserDefined) {
          diags_.error("TD-F-302",
                       "数组字面量元素类型须一致（" + elem->to_string() +
                           " 与 " + t->to_string() + "）",
                       el->range, ctx.file_path);
          return nullptr;
        }
      }
    }
    if (elem == nullptr) elem = interner_.object_type();
    set_expr_type(e, interner_.array_of(elem));
    return expr_type(e);
  }
  if (auto* aw = dynamic_cast<AwaitExpr*>(e)) {
    if (!ctx.in_async) {
      diags_.error("TD-F-304", "“等待”只能出现在异步方法内", e->range,
                   ctx.file_path);
      return nullptr;
    }
    if (aw->call == nullptr ||
        dynamic_cast<CallExpr*>(aw->call) == nullptr) {
      diags_.error("TD-F-304", "“等待”后必须是方法调用", e->range,
                   ctx.file_path);
      return nullptr;
    }
    if (check_expr(aw->call, ctx) == nullptr) return nullptr;
    if (ctx.method_decl != nullptr) {
      if (auto* md = dynamic_cast<MethodDecl*>(ctx.method_decl))
        md->has_await = true;
      else if (auto* pr =
                   dynamic_cast<PropertyReadDecl*>(ctx.method_decl))
        pr->has_await = true;
      else if (auto* pw =
                   dynamic_cast<PropertyWriteDecl*>(ctx.method_decl))
        pw->has_await = true;
    }
    set_expr_type(e, interner_.void_type());
    return expr_type(e);
  }
  if (auto* et = dynamic_cast<EventTriggerExpr*>(e)) {
    if (ctx.cls == nullptr) {
      diags_.error("TD-F-301", "事件触发只能出现在类方法内", e->range,
                   ctx.file_path);
      return nullptr;
    }
    int number = table_.event_number_in_chain(ctx.cls, et->name);
    if (number == 0) {
      diags_.error("TD-F-301",
                   "类“" + ctx.cls->qualified_name + "”上未定义事件“" +
                       et->name + "”",
                   e->range, ctx.file_path);
      return nullptr;
    }
    std::vector<const Symbol*> defs =
        table_.lookup_member(ctx.cls, et->name);
    const Symbol* def = nullptr;
    for (const Symbol* d : defs)
      if (d->kind == SymbolKind::Event) def = d;
    std::vector<const Type*> arg_types;
    for (AstExpr* a : et->args) {
      if (a == nullptr) {
        arg_types.push_back(nullptr);
        continue;
      }
      const Type* t = check_expr(a, ctx);
      if (t == nullptr) return nullptr;
      arg_types.push_back(t);
    }
    if (def != nullptr) {
      const Symbol* m = checker_.resolve_overload({def}, arg_types,
                                                  e->range, et->name);
      if (m == nullptr) return nullptr;
      set_expr_symbol(e, m);
      set_expr_type(e, m->signature.return_type);
    } else {
      set_expr_type(e, interner_.void_type());
    }
    return expr_type(e);
  }
  if (dynamic_cast<CodeExpr*>(e) != nullptr) {
    diags_.error("TD-F-504",
                 "暂不支持：行内 code 表达式（第 1 阶段只接受语句形态的 "
                 "code）",
                 e->range, ctx.file_path);
    return nullptr;
  }
  return nullptr;
}

const Type* Sema::check_binary(BinaryExpr& e, Ctx& ctx) {
  if (e.lhs == nullptr || e.rhs == nullptr) return nullptr;
  const Type* lhs = check_expr(e.lhs, ctx);
  const Type* rhs = check_expr(e.rhs, ctx);
  if (lhs == nullptr || rhs == nullptr) return nullptr;
  std::string op_name = binary_op_name(e.op);
  // `空` only takes part in == / !=.
  if (dynamic_cast<const NullLiteral*>(e.lhs) != nullptr ||
      dynamic_cast<const NullLiteral*>(e.rhs) != nullptr) {
    if (op_name == "==" || op_name == "!=") {
      set_expr_type(&e, interner_.bool_type());
      return expr_type(&e);
    }
    diags_.error("TD-F-302", "“空”只参与 == / != 比较", e.range,
                 ctx.file_path);
    return nullptr;
  }
  // Operator overload on a class receiver (e.g. `+`, `?`).
  const Type* lbase =
      lhs->nullable ? lhs->non_nullable(interner_) : lhs;
  if (lbase->kind == TypeKind::Class) {
    const Symbol* cls = table_.lookup_class(lbase->qualified_name);
    if (cls != nullptr) {
      std::vector<const Symbol*> cands =
          table_.lookup_member(cls, op_name);
      if (!cands.empty()) {
        const Symbol* m = checker_.resolve_overload(cands, {rhs}, e.range,
                                                    op_name);
        if (m != nullptr) {
          set_expr_callee(&e, m);
          FunctionSignature sig =
              table_.substituted_signature(m, lbase);
          set_expr_type(&e, sig.return_type);
          return expr_type(&e);
        }
        return nullptr;
      }
    }
  }
  const Type* result =
      checker_.binary_result(op_name, lhs, rhs, e.range, ctx.file_path);
  set_expr_type(&e, result);
  return result;
}

const Type* Sema::check_field_access(FieldAccessExpr& e, Ctx& ctx) {
  if (e.object == nullptr) return nullptr;
  const Type* obj = check_expr(e.object, ctx);
  if (obj == nullptr) return nullptr;
  // Static access through a class name: `类名.字段`. 本对象 is an
  // instance receiver, not a class name (it resolves to the class
  // symbol too, so it needs the explicit exclusion).
  const Symbol* recv_sym = expr_symbol(e.object);
  if (recv_sym != nullptr && recv_sym->kind == SymbolKind::Class &&
      !is_this_expr(e.object)) {
    const Symbol* cls = recv_sym;
    std::vector<const Symbol*> members =
        table_.lookup_member_local(cls, e.field);
    for (const Symbol* m : members) {
      if (m->kind == SymbolKind::Field && m->is_static) {
        set_expr_symbol(&e, m);
        set_expr_type(&e, m->type);
        return expr_type(&e);
      }
    }
    diags_.error("TD-F-301",
                 "类“" + cls->qualified_name + "”上未找到静态字段“" +
                     e.field + "”",
                 e.range, ctx.file_path);
    return nullptr;
  }
  PropertyResolution pr =
      checker_.resolve_property(obj, e.field, false, e.range);
  if (pr.kind == PropertyResolution::Kind::NotFound) return nullptr;
  if (pr.kind == PropertyResolution::Kind::Field) {
    set_expr_symbol(&e, pr.symbol);
    set_expr_type(&e, pr.type);
  } else {
    e.is_property_access = true;
    set_field_accessor(&e, pr.symbol);
    set_expr_type(&e, pr.type);
  }
  return expr_type(&e);
}

const Type* Sema::check_call(CallExpr& e, Ctx& ctx) {
  if (e.callee == nullptr) return nullptr;
  // Callee shapes: bare Ident (method of the current class) or
  // FieldAccess (receiver.method).
  std::string method_name;
  const Type* receiver_type = nullptr;
  const Symbol* receiver_class_sym = nullptr;
  bool receiver_is_class = false;
  bool receiver_is_this = false;
  if (auto* id = dynamic_cast<IdentifierExpr*>(e.callee)) {
    method_name = id->name;
    if (ctx.cls == nullptr) {
      diags_.error("TD-F-301",
                   "方法调用“" + method_name + "”只能出现在类方法内",
                   e.range, ctx.file_path);
      return nullptr;
    }
    receiver_type = ctx.cls->type;
    receiver_class_sym = ctx.cls;
    receiver_is_this = true;
  } else if (auto* fa = dynamic_cast<FieldAccessExpr*>(e.callee)) {
    method_name = fa->field;
    AstExpr* recv = fa->object;
    if (recv == nullptr) return nullptr;
    receiver_type = check_expr(recv, ctx);
    if (receiver_type == nullptr) return nullptr;
    const Symbol* recv_sym = expr_symbol(recv);
    if (recv_sym != nullptr && recv_sym->kind == SymbolKind::Class &&
        !is_this_expr(recv)) {
      receiver_is_class = true;
      receiver_class_sym = recv_sym;
    }
  } else {
    diags_.error("TD-F-301", "调用目标须为方法名或“对象.方法”形态",
                 e.range, ctx.file_path);
    return nullptr;
  }

  const Type* recv_base =
      receiver_type->nullable ? receiver_type->non_nullable(interner_)
                              : receiver_type;
  const Symbol* recv_cls = receiver_class_sym;
  if (recv_cls == nullptr && recv_base->kind == TypeKind::Class)
    recv_cls = table_.lookup_class(recv_base->qualified_name);
  if (recv_cls == nullptr && recv_base->kind == TypeKind::Text)
    recv_cls = table_.lookup_class("文本");  // built-in class 文本
  if (recv_cls == nullptr) {
    diags_.error("TD-F-301",
                 "类型“" + receiver_type->to_string() + "”上未找到方法“" +
                     method_name + "”",
                 e.range, ctx.file_path);
    return nullptr;
  }

  // `标题()` form: the name resolves to a property, not a method.
  // (Field first, then 取/置 accessor -- same order as reads.)
  if (table_.lookup_field(recv_cls, method_name) == nullptr) {
    std::vector<const Symbol*> acc =
        table_.lookup_member(recv_cls, "取" + method_name);
    if (acc.empty())
      acc = table_.lookup_member(recv_cls, "置" + method_name);
    if (acc.empty())
      acc = table_.lookup_member(recv_cls, method_name);
    for (const Symbol* a : acc) {
      if (a->kind == SymbolKind::PropertyRead ||
          a->kind == SymbolKind::PropertyWrite) {
        e.is_property_call = true;
        diags_.error("TD-F-204",
                     "属性访问器不可作普通方法调用（读请用“对象." +
                         method_name + "”，写请用赋值）",
                     e.range, ctx.file_path);
        return nullptr;
      }
    }
  }

  // Built-in: 文本.输出 -> CallBuiltin td_print. (Text is a TypeKind,
  // not a class name, so test the kind, not qualified_name.)
  bool is_text_output = recv_base->kind == TypeKind::Text &&
                        method_name == "输出";

  std::vector<const Symbol*> candidates =
      table_.lookup_member(recv_cls, method_name);
  std::vector<const Symbol*> method_cands;
  for (const Symbol* c : candidates)
    if (c->is_method_like() && c->kind != SymbolKind::Event)
      method_cands.push_back(c);
  if (method_cands.empty()) {
    diags_.error("TD-F-301",
                 "类型“" + receiver_type->to_string() + "”上未找到方法“" +
                     method_name + "”",
                 e.range, ctx.file_path);
    return nullptr;
  }
  // Instance method through a class name (not an object) is an error.
  if (receiver_is_class) {
    bool any_static = false;
    for (const Symbol* c : method_cands)
      if (c->is_static) any_static = true;
    if (!any_static) {
      diags_.error("TD-F-301",
                   "实例方法“" + method_name + "”须经对象调用", e.range,
                   ctx.file_path);
      return nullptr;
    }
  }
  // Argument types (holes -> nullptr; overload resolution treats a hole
  // as "must have a default" -- see TypeChecker::resolve_overload).
  std::vector<const Type*> arg_types;
  for (AstExpr* a : e.args) {
    if (a == nullptr) {
      arg_types.push_back(nullptr);
      continue;
    }
    const Type* t = check_expr(a, ctx);
    if (t == nullptr) return nullptr;
    arg_types.push_back(t);
  }
  const Symbol* callee = checker_.resolve_overload(method_cands, arg_types,
                                                    e.range, method_name);
  if (callee == nullptr) return nullptr;
  if (receiver_is_class && !callee->is_static) {
    diags_.error("TD-F-301",
                 "实例方法“" + method_name + "”须经对象调用", e.range,
                 ctx.file_path);
    return nullptr;
  }
  // Default-parameter filling (design §2.7.2): moves explicit args into
  // filled_args; default/hole slots are cloned from the declaration.
  std::vector<AstExpr*> filled;
  if (!checker_.fill_defaults(callee, e.args, filled, e.range,
                              ctx.file_path))
    return nullptr;
  const MethodDecl* decl = find_method_decl(callee);
  for (size_t i = 0; i < filled.size(); ++i) {
    if (filled[i] != nullptr) {
      // Explicit argument: type-check against its parameter.
      const Type* param_type = callee->signature.params[i].type;
      const Type* arg_type = expr_type(filled[i]);
      if (arg_type != nullptr && param_type != nullptr) {
        std::optional<Conversion> conv = checker_.check_assignable(
            arg_type, param_type, e.range, ctx.file_path,
            dynamic_cast<const NullLiteral*>(filled[i]) != nullptr);
        if (conv.has_value()) {
          filled[i]->conversion_step = static_cast<int>(conv->step);
          set_expr_converter(filled[i], conv->converter);
        }
      }
      continue;
    }
    if (decl == nullptr || i >= decl->params.size() ||
        decl->params[i].default_expr == nullptr) {
      diags_.error("TD-F-303",
                   "默认参数缺失：参数“" + callee->signature.params[i].name +
                       "”无默认值",
                   e.range, ctx.file_path);
      return nullptr;
    }
    filled[i] = clone_expr(decl->params[i].default_expr);
    const Type* dt = check_expr(filled[i], ctx);
    if (dt != nullptr) {
      std::optional<Conversion> conv = checker_.check_assignable(
          dt, callee->signature.params[i].type, e.range, ctx.file_path);
      if (conv.has_value()) {
        filled[i]->conversion_step = static_cast<int>(conv->step);
        set_expr_converter(filled[i], conv->converter);
      }
    }
  }
  e.filled_args = filled;
  set_expr_callee(&e, callee);
  // Built-in 文本.输出 -> td_print, in BOTH receiver shapes: a 文本 value
  // (`s.输出(...)`, is_text_output) and the static form (`文本.输出(...)`,
  // whose callee is the builtin method symbol registered by
  // SymbolTable::ensure_builtins). The integration contract with the B/D
  // routes requires the static form to resolve to CallBuiltin too.
  // D-INT-16: once the real class 文本 exists (stdlib, package 结绳.安卓),
  // the static form resolves to its declared (placeholder) method
  // (qualified_name "结绳.安卓.文本.输出", is_builtin false), not the
  // builtin stub -- so neither of the two tests above fires and the call
  // used to fall through to the placeholder method, whose mangled name
  // is never emitted (placeholder methods don't enter IR): the greeting
  // .so referenced an undefined `td_结绳.安卓.文本.输出.输出`. The receiver
  // class being 文本 is what makes it the builtin, whichever declaration
  // won overload resolution.
  bool recv_is_text_class =
      recv_cls != nullptr && recv_cls->name == "文本";
  if (is_text_output ||
      (receiver_is_class && recv_is_text_class &&
       method_name == "输出") ||
      (callee->is_builtin && callee->qualified_name == "文本.输出")) {
    e.is_builtin_call = true;
    e.builtin_name = "td_print";
  }
  // Built-in: 活动权限/广播方法 -> CallBuiltin td_request_permission 等
  // （设计 §3.1/§1.2.8，W5/W6）。接收者须派生自 活动；不是活动时按
  // 普通方法调用走（前面已按 TD-F-301 报错或决议到声明方法）。
  // 请求权限 / 注册广播接收器须把事件号传进运行时（W5 契约：运行时
  // 推不出事件号），请求码按调用点确定性分配（S2-N22）。
  if (!e.is_builtin_call) {
    static const std::pair<const char*, const char*> kPermissionBuiltins[] = {
        {"请求权限", "td_request_permission"},
        {"权限已授予", "td_check_permission"},
        {"应显示权限说明", "td_should_show_rationale"},
        {"注册广播接收器", "td_register_receiver"},
    };
    const char* builtin = nullptr;
    for (const auto& kv : kPermissionBuiltins)
      if (method_name == kv.first) builtin = kv.second;
    if (builtin != nullptr) {
      const Symbol* activity_sym =
          table_.lookup_class("结绳.安卓.活动");
      if (activity_sym == nullptr)
        activity_sym = table_.lookup_class("活动");
      if (activity_sym != nullptr &&
          table_.is_derived_from(recv_cls, activity_sym)) {
        e.is_builtin_call = true;
        e.builtin_name = builtin;
        if (method_name == "请求权限") {
          e.builtin_event_no =
              table_.event_number_in_chain(recv_cls, "申请权限完毕");
          e.builtin_request_code = next_permission_request_code_++;
          if (next_permission_request_code_ > 65535)
            next_permission_request_code_ = 1;
        } else if (method_name == "注册广播接收器") {
          e.builtin_event_no =
              table_.event_number_in_chain(recv_cls, "获得广播");
        }
      }
    }
  }
  FunctionSignature sig = table_.substituted_signature(callee, recv_base);
  set_expr_type(&e, sig.return_type != nullptr ? sig.return_type
                                               : interner_.void_type());
  (void)receiver_is_this;
  return expr_type(&e);
}

const Type* Sema::check_assign(BinaryExpr& e, Ctx& ctx) {
  if (e.lhs == nullptr || e.rhs == nullptr) return nullptr;
  // Right-hand side first (evaluation order: object, then value -- for
  // field writes the object is checked inside the lhs handling below;
  // plain Ident/Index lhs has no object to evaluate first).
  const Type* rhs_type = check_expr(e.rhs, ctx);
  if (rhs_type == nullptr) return nullptr;

  const Type* lhs_type = nullptr;
  bool is_null_assign = dynamic_cast<const NullLiteral*>(e.rhs) != nullptr;
  if (auto* id = dynamic_cast<IdentifierExpr*>(e.lhs)) {
    NameContext nctx{ctx.unit, ctx.cls, ctx.scope, ctx.file_path};
    const Symbol* sym = checker_.resolve_name(id->name, nctx, e.lhs->range);
    if (sym == nullptr) return nullptr;
    if (sym->is_const) {
      diags_.error("TD-F-310",
                   "不可给常量“" + id->name + "”赋值", e.lhs->range,
                   ctx.file_path);
      return nullptr;
    }
    if (sym->kind == SymbolKind::Class || sym->is_method_like()) {
      diags_.error("TD-F-301",
                   "“" + id->name + "”不是可赋值的左值", e.lhs->range,
                   ctx.file_path);
      return nullptr;
    }
    set_expr_symbol(e.lhs, sym);
    lhs_type = sym->type;
  } else if (auto* fa = dynamic_cast<FieldAccessExpr*>(e.lhs)) {
    if (fa->object == nullptr) return nullptr;
    const Type* obj = check_expr(fa->object, ctx);
    if (obj == nullptr) return nullptr;
    PropertyResolution pr =
        checker_.resolve_property(obj, fa->field, true, fa->range);
    if (pr.kind == PropertyResolution::Kind::NotFound) return nullptr;
    if (pr.kind == PropertyResolution::Kind::Field) {
      set_expr_symbol(e.lhs, pr.symbol);
      lhs_type = pr.type;
      if (pr.symbol != nullptr && pr.symbol->is_const) {
        diags_.error("TD-F-310",
                     "不可给常量“" + fa->field + "”赋值", e.lhs->range,
                     ctx.file_path);
        return nullptr;
      }
    } else {
      fa->is_property_access = true;
      set_field_accessor(fa, pr.symbol);
      lhs_type = pr.type;
    }
  } else if (auto* ix = dynamic_cast<IndexExpr*>(e.lhs)) {
    if (ix->object == nullptr || ix->index == nullptr) return nullptr;
    const Type* obj = check_expr(ix->object, ctx);
    const Type* idx = check_expr(ix->index, ctx);
    if (obj == nullptr || idx == nullptr) return nullptr;
    checker_.check_assignable(idx, interner_.int32_type(),
                              ix->index->range, ctx.file_path);
    const Type* base = obj->nullable ? obj->non_nullable(interner_) : obj;
    if (base->kind == TypeKind::Array) {
      lhs_type = base->element;
    } else if (base->kind == TypeKind::Class) {
      const Symbol* cls = table_.lookup_class(base->qualified_name);
      if (cls == nullptr) return nullptr;
      std::vector<const Symbol*> cands =
          table_.lookup_member(cls, "[]=");
      const Symbol* m = checker_.resolve_overload(
          cands, {interner_.int32_type(), rhs_type}, e.range, "[]=");
      if (m == nullptr) return nullptr;
      set_expr_callee(e.lhs, m);
      lhs_type = m->signature.params.size() >= 2
                     ? m->signature.params[1].type
                     : nullptr;
    } else {
      diags_.error("TD-F-302",
                   "类型“" + obj->to_string() + "”不支持索引赋值", e.range,
                   ctx.file_path);
      return nullptr;
    }
  } else {
    diags_.error("TD-F-301", "赋值目标不是左值", e.lhs->range,
                 ctx.file_path);
    return nullptr;
  }
  if (lhs_type == nullptr) return nullptr;
  // `空` assigns only to nullable types (and takes part in no step).
  if (is_null_assign) {
    if (!lhs_type->nullable) {
      diags_.error("TD-F-302",
                   "类型不匹配（期望 " + lhs_type->to_string() +
                       "，实际 空；空只能赋给可空类型）",
                   e.rhs->range, ctx.file_path);
      return nullptr;
    }
    e.conversion_step = static_cast<int>(ConversionStep::Inherit);
    set_expr_type(&e, lhs_type);
    return expr_type(&e);
  }
  // Step 6: tuple construction into a class type.
  if (dynamic_cast<const TupleExpr*>(e.rhs) != nullptr &&
      lhs_type->kind == TypeKind::Class) {
    const auto* tup = dynamic_cast<const TupleExpr*>(e.rhs);
    const Symbol* conv = checker_.conversions().find_tuple_construct(
        rhs_type, lhs_type, tup->elements.size());
    if (conv != nullptr) {
      e.conversion_step = static_cast<int>(ConversionStep::TupleConstruct);
      set_expr_type(&e, lhs_type);
      return expr_type(&e);
    }
  }
  std::optional<Conversion> conv = checker_.check_assignable(
      rhs_type, lhs_type, e.rhs->range, ctx.file_path, false);
  if (!conv.has_value()) return nullptr;
  e.conversion_step = static_cast<int>(conv->step);
  set_expr_converter(&e, conv->converter);
  set_expr_type(&e, lhs_type);
  return expr_type(&e);
}

const MethodDecl* Sema::find_method_decl(const Symbol* sym) {
  auto it = method_decls_.find(sym);
  return it == method_decls_.end() ? nullptr : it->second;
}

// Deep-copy an expression subtree into the arena (default-argument
// cloning). TypeRefs are shared (source nodes, immutable); resolved_*
// write-backs are NOT copied (the clone is re-checked).
AstExpr* Sema::clone_expr(const AstExpr* e) {
  if (e == nullptr) return nullptr;
  auto copy_range = [](AstExpr* out, const AstExpr* src) {
    out->range = src->range;
    return out;
  };
  if (const auto* n = dynamic_cast<const IntLiteral*>(e)) {
    auto* out = arena_.make<IntLiteral>();
    out->text = n->text;
    out->value = n->value;
    out->is_long = n->is_long;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const FloatLiteral*>(e)) {
    auto* out = arena_.make<FloatLiteral>();
    out->text = n->text;
    out->value = n->value;
    out->is_float = n->is_float;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const CharLiteral*>(e)) {
    auto* out = arena_.make<CharLiteral>();
    out->text = n->text;
    out->value = n->value;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const StringLiteral*>(e)) {
    auto* out = arena_.make<StringLiteral>();
    out->text = n->text;
    out->value = n->value;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const LongStringLiteral*>(e)) {
    auto* out = arena_.make<LongStringLiteral>();
    out->text = n->text;
    out->value = n->value;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const BoolLiteral*>(e)) {
    auto* out = arena_.make<BoolLiteral>();
    out->value = n->value;
    return copy_range(out, e);
  }
  if (dynamic_cast<const NullLiteral*>(e) != nullptr) {
    return copy_range(arena_.make<NullLiteral>(), e);
  }
  if (const auto* n = dynamic_cast<const IdentifierExpr*>(e)) {
    auto* out = arena_.make<IdentifierExpr>();
    out->name = n->name;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const PropertyRefExpr*>(e)) {
    auto* out = arena_.make<PropertyRefExpr>();
    out->name = n->name;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const FieldAccessExpr*>(e)) {
    auto* out = arena_.make<FieldAccessExpr>();
    out->object = clone_expr(n->object);
    out->field = n->field;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const CallExpr*>(e)) {
    auto* out = arena_.make<CallExpr>();
    out->callee = clone_expr(n->callee);
    for (AstExpr* a : n->args) out->args.push_back(clone_expr(a));
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const IndexExpr*>(e)) {
    auto* out = arena_.make<IndexExpr>();
    out->object = clone_expr(n->object);
    out->index = clone_expr(n->index);
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const CreateExpr*>(e)) {
    auto* out = arena_.make<CreateExpr>();
    out->type = n->type;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const CastExpr*>(e)) {
    auto* out = arena_.make<CastExpr>();
    out->expr = clone_expr(n->expr);
    out->target = n->target;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const BelongsExpr*>(e)) {
    auto* out = arena_.make<BelongsExpr>();
    out->expr = clone_expr(n->expr);
    out->target = n->target;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const BinaryExpr*>(e)) {
    auto* out = arena_.make<BinaryExpr>();
    out->op = n->op;
    out->lhs = clone_expr(n->lhs);
    out->rhs = clone_expr(n->rhs);
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const UnaryExpr*>(e)) {
    auto* out = arena_.make<UnaryExpr>();
    out->op = n->op;
    out->operand = clone_expr(n->operand);
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const TupleExpr*>(e)) {
    auto* out = arena_.make<TupleExpr>();
    for (AstExpr* el : n->elements) out->elements.push_back(clone_expr(el));
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const ArrayLiteralExpr*>(e)) {
    auto* out = arena_.make<ArrayLiteralExpr>();
    for (AstExpr* el : n->elements) out->elements.push_back(clone_expr(el));
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const AwaitExpr*>(e)) {
    auto* out = arena_.make<AwaitExpr>();
    out->call = clone_expr(n->call);
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const EventTriggerExpr*>(e)) {
    auto* out = arena_.make<EventTriggerExpr>();
    out->name = n->name;
    for (AstExpr* a : n->args) out->args.push_back(clone_expr(a));
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const CodeExpr*>(e)) {
    auto* out = arena_.make<CodeExpr>();
    out->form = n->form;
    out->fragment = n->fragment;
    return copy_range(out, e);
  }
  return nullptr;
}

}  // namespace tiedirect
