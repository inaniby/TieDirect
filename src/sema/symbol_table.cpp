// symbol_table.cpp -- Symbol table implementation.
#include "symbol_table.h"

#include <utility>

namespace tiedirect {

Symbol* SymbolTable::make_symbol() {
  owned_.push_back(std::make_unique<Symbol>());
  return owned_.back().get();
}

Symbol* SymbolTable::add_class(const std::string& qualified_name,
                               const std::string& short_name,
                               SourceRange range, Diagnostics& diags,
                               const std::string& file_path) {
  auto it = classes_.find(qualified_name);
  if (it != classes_.end()) {
    diags.error("TD-F-301",
                "重复定义类“" + qualified_name + "”（首次定义于第 " +
                    std::to_string(it->second->range.begin.line) + " 行第 " +
                    std::to_string(it->second->range.begin.column) + " 列）",
                range, file_path);
    return nullptr;
  }
  Symbol* s = make_symbol();
  s->name = short_name;
  s->qualified_name = qualified_name;
  s->kind = SymbolKind::Class;
  s->range = range;
  s->type = interner_.class_type(qualified_name);
  classes_[qualified_name] = s;
  by_short_name_[short_name].push_back(s);
  // Package = qualified name minus the last segment.
  size_t dot = qualified_name.rfind('.');
  std::string package =
      dot == std::string::npos ? "" : qualified_name.substr(0, dot);
  by_package_[package].push_back(s);
  return s;
}

Symbol* SymbolTable::add_union(const std::string& qualified_name,
                               const std::string& short_name,
                               SourceRange range, Diagnostics& diags,
                               const std::string& file_path) {
  auto it = unions_.find(qualified_name);
  if (it != unions_.end()) {
    diags.error("TD-F-301",
                "重复定义联合“" + qualified_name + "”（首次定义于第 " +
                    std::to_string(it->second->range.begin.line) + " 行第 " +
                    std::to_string(it->second->range.begin.column) + " 列）",
                range, file_path);
    return nullptr;
  }
  if (lookup_class(qualified_name) != nullptr) {
    diags.error("TD-F-301",
                "联合“" + qualified_name + "”与同名类冲突", range, file_path);
    return nullptr;
  }
  Symbol* s = make_symbol();
  s->name = short_name;
  s->qualified_name = qualified_name;
  s->kind = SymbolKind::Union;
  s->range = range;
  s->type = interner_.union_type(qualified_name);
  unions_[qualified_name] = s;
  unions_by_short_name_[short_name].push_back(s);
  size_t dot = qualified_name.rfind('.');
  std::string package =
      dot == std::string::npos ? "" : qualified_name.substr(0, dot);
  unions_by_package_[package].push_back(s);
  return s;
}

Symbol* SymbolTable::add_member(Symbol* owner, std::string name,
                                SymbolKind kind, SourceRange range,
                                Diagnostics& diags,
                                const std::string& file_path) {
  // Overloads: same-name methods with a different shape coexist
  // (DECISIONS.md #4). For non-methods, any same-name member collides.
  // Same-name same-shape methods also collide.
  // NOTE: shape comparison needs the signature, which is filled in by the
  // caller right after add_member returns; the duplicate check for
  // methods is therefore done by Sema after filling the signature (see
  // Sema::enter_method). Here we only reject non-method collisions.
  if (kind != SymbolKind::Method && kind != SymbolKind::PropertyRead &&
      kind != SymbolKind::PropertyWrite) {
    for (const Symbol* m : owner->members) {
      if (m->name == name) {
        diags.error("TD-F-301",
                    "重复定义“" + name + "”（首次定义于第 " +
                        std::to_string(m->range.begin.line) + " 行第 " +
                        std::to_string(m->range.begin.column) + " 列）",
                    range, file_path);
        return nullptr;
      }
    }
  }
  Symbol* s = make_symbol();
  s->name = std::move(name);
  s->qualified_name = owner->qualified_name + "." + s->name;
  s->kind = kind;
  s->range = range;
  s->owner_class = owner;
  owner->members.push_back(s);
  return s;
}

Symbol* SymbolTable::add_local(const std::string& name, SymbolKind kind,
                               const Type* type, SourceRange range) {
  Symbol* s = make_symbol();
  s->name = name;
  s->qualified_name = name;
  s->kind = kind;
  s->type = type;
  s->range = range;
  return s;
}

Symbol* SymbolTable::add_generic_instance(
    const Symbol* generic_def, const std::vector<const Type*>& args,
    const std::string& concrete_name, SourceRange range) {
  auto it = classes_.find(concrete_name);
  if (it != classes_.end()) return it->second;
  Symbol* s = make_symbol();
  s->name = concrete_name;
  s->qualified_name = concrete_name;
  s->kind = SymbolKind::Class;
  s->range = range;
  // B2-3: the instance inherits the generic def's DEX form.
  s->type = interner_.generic_instance(generic_def->qualified_name, args,
                                       concrete_name,
                                       generic_def->kind ==
                                           SymbolKind::BindingClass);
  s->is_generic = true;
  s->generic_def = generic_def;
  s->generic_args = args;
  s->base_class = generic_def->base_class;
  s->base_name = generic_def->base_name;
  s->generic_params = generic_def->generic_params;
  // Members are NOT copied: lookup_member() on an instance consults the
  // generic definition and substitutes types on the fly.
  classes_[concrete_name] = s;
  size_t dot = concrete_name.rfind('.');
  std::string package =
      dot == std::string::npos ? "" : concrete_name.substr(0, dot);
  by_package_[package].push_back(s);
  return s;
}

void SymbolTable::ensure_builtins() {
  if (builtins_done_) return;
  builtins_done_ = true;
  auto add_class_if_absent = [this](const std::string& name) {
    if (classes_.find(name) != classes_.end()) return classes_[name];
    Symbol* s = make_symbol();
    s->name = name;
    s->qualified_name = name;
    s->kind = SymbolKind::Class;
    s->type = interner_.class_type(name);
    s->is_builtin = true;
    classes_[name] = s;
    by_short_name_[name].push_back(s);
    by_package_[""].push_back(s);
    return s;
  };
  // 文本: built-in method 输出(文本) -> 空. Sema resolves calls to it
  // as IR CallBuiltin "td_print" (integration contract with B/D routes).
  Symbol* text = add_class_if_absent("文本");
  bool has_output = false;
  for (const Symbol* m : text->members)
    if (m->name == "输出") has_output = true;
  if (!has_output) {
    Symbol* out = make_symbol();
    out->name = "输出";
    out->qualified_name = "文本.输出";
    out->kind = SymbolKind::Method;
    out->is_static = true;
    out->is_builtin = true;
    out->owner_class = text;
    out->signature.name = "输出";
    out->signature.qualified_name = "文本.输出";
    out->signature.is_static = true;
    out->signature.return_type = interner_.void_type();
    out->signature.params.push_back(
        ParamSig{"值", interner_.text_type(), false});
    out->type = interner_.function_type(
        std::make_shared<FunctionSignature>(out->signature));
    text->members.push_back(out);
  }
  // 活动 / 文本框: ordinary classes; the D route provides their minimal
  // .t declarations in stdlib/. Sema::enter registers user classes FIRST
  // and only then calls ensure_builtins(), so a user-defined 活动/文本框
  // wins and no duplicate is reported (see Sema::enter).
  add_class_if_absent("活动");
  add_class_if_absent("文本框");
}

const Symbol* SymbolTable::lookup_class(
    const std::string& qualified_name) const {
  auto it = classes_.find(qualified_name);
  return it == classes_.end() ? nullptr : it->second;
}

const Symbol* SymbolTable::lookup_union(
    const std::string& qualified_name) const {
  auto it = unions_.find(qualified_name);
  return it == unions_.end() ? nullptr : it->second;
}

std::vector<const Symbol*> SymbolTable::lookup_union_by_short_name(
    const std::string& short_name) const {
  auto it = unions_by_short_name_.find(short_name);
  if (it == unions_by_short_name_.end()) return {};
  return std::vector<const Symbol*>(it->second.begin(), it->second.end());
}

std::vector<const Symbol*> SymbolTable::unions_in_package(
    const std::string& package) const {
  auto it = unions_by_package_.find(package);
  if (it == unions_by_package_.end()) return {};
  return std::vector<const Symbol*>(it->second.begin(), it->second.end());
}

// 第 4 阶段 C3：任务<T> 的泛型类声明（stdlib/任务.t）。标准库声明优先；
// 无标准库时（sema 单元测试）退为短名唯一匹配；无声明时返回 nullptr。
const Symbol* SymbolTable::lookup_task_class() const {
  if (const Symbol* s = lookup_class("结绳.安卓.任务")) return s;
  std::vector<const Symbol*> by_short = lookup_class_by_short_name("任务");
  if (by_short.size() == 1) return by_short[0];
  return nullptr;
}

std::vector<const Symbol*> SymbolTable::lookup_class_by_short_name(
    const std::string& short_name) const {
  auto it = by_short_name_.find(short_name);
  if (it == by_short_name_.end()) return {};
  return std::vector<const Symbol*>(it->second.begin(), it->second.end());
}

std::vector<const Symbol*> SymbolTable::classes_in_package(
    const std::string& package) const {
  auto it = by_package_.find(package);
  if (it == by_package_.end()) return {};
  return std::vector<const Symbol*>(it->second.begin(), it->second.end());
}

std::vector<const Symbol*> SymbolTable::lookup_member_local(
    const Symbol* cls, const std::string& name) const {
  std::vector<const Symbol*> out;
  if (cls == nullptr) return out;
  // Generic instances delegate to their definition.
  const Symbol* def = cls->generic_def != nullptr ? cls->generic_def : cls;
  for (const Symbol* m : def->members)
    if (m->name == name) out.push_back(m);
  return out;
}

std::vector<const Symbol*> SymbolTable::lookup_member(
    const Symbol* cls, const std::string& name) const {
  std::vector<const Symbol*> out;
  for (const Symbol* c = cls; c != nullptr; c = c->base_class) {
    std::vector<const Symbol*> local = lookup_member_local(c, name);
    out.insert(out.end(), local.begin(), local.end());
  }
  return out;
}

const Symbol* SymbolTable::lookup_field(const Symbol* cls,
                                        const std::string& name) const {
  for (const Symbol* m : lookup_member(cls, name)) {
    if (m->kind == SymbolKind::Field) return m;
  }
  return nullptr;
}

int SymbolTable::event_number(const Symbol* cls,
                              const std::string& name) const {
  if (cls == nullptr) return 0;
  const Symbol* def = cls->generic_def != nullptr ? cls->generic_def : cls;
  for (size_t i = 0; i < def->event_names.size(); ++i)
    if (def->event_names[i] == name) return static_cast<int>(i) + 1;
  return 0;
}

int SymbolTable::event_number_in_chain(const Symbol* cls,
                                       const std::string& name) const {
  for (const Symbol* c = cls; c != nullptr; c = c->base_class) {
    int n = event_number(c, name);
    if (n != 0) return n;
  }
  return 0;
}

bool SymbolTable::is_derived_from(const Symbol* sub,
                                  const Symbol* super) const {
  for (const Symbol* c = sub; c != nullptr; c = c->base_class) {
    if (c == super) return true;
    // Built-in root: every class derives from 对象 (represented by the
    // null base at the top of the chain).
    if (c->base_class == nullptr && super != nullptr &&
        super->qualified_name == "对象")
      return true;
  }
  return false;
}

bool SymbolTable::is_derived_from(const Type* sub, const Type* super) const {
  if (sub == nullptr || super == nullptr) return false;
  if (sub == super) return true;
  if (super->kind == TypeKind::Object) {
    // Every reference type is assignable to 对象.
    return sub->is_reference();
  }
  if (sub->kind != TypeKind::Class || super->kind != TypeKind::Class)
    return false;
  const Symbol* sub_sym = lookup_class(sub->qualified_name);
  const Symbol* super_sym = lookup_class(super->qualified_name);
  if (sub_sym == nullptr || super_sym == nullptr) return false;
  return is_derived_from(sub_sym, super_sym);
}

const Type* SymbolTable::substitute(const Type* t, const Symbol* generic_def,
                                    const std::vector<const Type*>& args) {
  if (t == nullptr) return nullptr;
  if (t->kind == TypeKind::Class && !t->generic_args.empty()) {
    std::vector<const Type*> new_args;
    for (const Type* a : t->generic_args)
      new_args.push_back(substitute(a, generic_def, args));
    // B2-3: substitution preserves the DEX-form flag (same class).
    return interner_.generic_instance(t->generic_name, new_args,
                                      t->qualified_name, t->has_dex_form);
  }
  if (t->kind == TypeKind::Array) {
    return interner_.array_of(substitute(t->element, generic_def, args));
  }
  if (t->kind == TypeKind::Task) {
    return interner_.task_of(substitute(t->element, generic_def, args));
  }
  if (t->kind == TypeKind::Class) {
    // A bare generic parameter name resolves to the corresponding arg.
    for (size_t i = 0; i < generic_def->generic_params.size(); ++i) {
      if (generic_def->generic_params[i].name == t->qualified_name) {
        const Type* arg = i < args.size() ? args[i] : nullptr;
        if (arg == nullptr) return t;
        return t->nullable ? interner_.nullable_of(arg) : arg;
      }
    }
    return t;
  }
  if (t->nullable) {
    const Type* base = substitute(t->non_nullable(interner_), generic_def, args);
    if (base == t->non_nullable(interner_)) return t;
    return interner_.nullable_of(base);
  }
  return t;
}

FunctionSignature SymbolTable::substituted_signature(
    const Symbol* member, const Type* instance_type) {
  FunctionSignature sig = member->signature;
  if (instance_type == nullptr || instance_type->generic_args.empty() ||
      instance_type->generic_name.empty()) {
    // No substitution needed (plain class, or instance of a non-generic).
    return sig;
  }
  const Symbol* def = lookup_class(instance_type->generic_name);
  if (def == nullptr) return sig;
  sig.return_type =
      substitute(sig.return_type, def, instance_type->generic_args);
  for (auto& p : sig.params)
    p.type = substitute(p.type, def, instance_type->generic_args);
  if (sig.has_this)
    sig.this_type =
        substitute(sig.this_type, def, instance_type->generic_args);
  return sig;
}

}  // namespace tiedirect
