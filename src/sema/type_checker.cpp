// type_checker.cpp -- Name resolution, overloads, properties, conversions.
#include "type_checker.h"

#include <algorithm>
#include <set>

namespace tiedirect {

namespace {
// Package of a qualified name ("a.b.C" -> "a.b"; "C" -> "").
std::string short_name_of(const std::string& qualified) {
  size_t dot = qualified.rfind('.');
  return dot == std::string::npos ? qualified
                                  : qualified.substr(dot + 1);
}
bool has_dot(const std::string& s) {
  return s.find('.') != std::string::npos;
}
}  // namespace

std::vector<const Symbol*> TypeChecker::resolve_name_all(
    const std::string& name, const NameContext& ctx) {
  std::vector<const Symbol*> hits;
  auto add_unique = [&hits](const Symbol* s) {
    if (s == nullptr) return;
    if (std::find(hits.begin(), hits.end(), s) == hits.end())
      hits.push_back(s);
  };
  auto add_all_unique = [&add_unique](const std::vector<const Symbol*>& v) {
    for (const Symbol* s : v) add_unique(s);
  };

  // Step 0: lexical locals (innermost scope outward).
  if (ctx.scope != nullptr) add_unique(ctx.scope->find_local(name));
  // Step 1: current-class members (fields / methods / events).
  if (ctx.current_class != nullptr)
    add_all_unique(table_.lookup_member(ctx.current_class, name));
  if (ctx.unit == nullptr) return hits;

  // Step 2: same file (classes declared in this file).
  std::string pkg =
      ctx.unit->package != nullptr ? ctx.unit->package->name : "";
  for (const ClassDecl* c : ctx.unit->classes) {
    if (c == nullptr) continue;
    if (c->name == name) {
      // Qualified name = package + "." + name.
      std::string q = c->qualified_name.empty()
                          ? (pkg.empty() ? c->name : pkg + "." + c->name)
                          : c->qualified_name;
      add_unique(table_.lookup_class(q));
    }
  }
  // Step 3: same package.
  for (const Symbol* s : table_.classes_in_package(pkg))
    if (s->name == name) add_unique(s);
  // Step 4: explicit imports.
  for (const ImportDecl* imp : ctx.unit->imports) {
    if (imp == nullptr) continue;
    if (imp->is_symbol) {
      if (short_name_of(imp->target) == name)
        add_unique(table_.lookup_class(imp->target));
    } else {
      // Whole-package import: class <imp.target>.<name>.
      add_unique(table_.lookup_class(imp->target + "." + name));
    }
  }
  // Step 5: fully qualified name (only when the name itself is qualified).
  if (has_dot(name)) add_unique(table_.lookup_class(name));
  return hits;
}

const Symbol* TypeChecker::resolve_name(const std::string& name,
                                        const NameContext& ctx,
                                        SourceRange range) {
  // Scope steps win outright (lexical shadowing, not ambiguity):
  // step 0, lexical locals, then step 1, current-class members. Only the
  // class-name steps below (same file -> same package -> imports ->
  // qualified) participate in ambiguity reporting (design §2.7).
  if (ctx.scope != nullptr) {
    if (const Symbol* local = ctx.scope->find_local(name)) return local;
  }
  if (ctx.current_class != nullptr) {
    std::vector<const Symbol*> members =
        table_.lookup_member(ctx.current_class, name);
    if (!members.empty()) return members[0];
  }
  std::vector<const Symbol*> hits = resolve_name_all(name, ctx);
  if (hits.empty()) {
    // Fallback: a bare name that resolves uniquely in the registry
    // (mirrors Generics::resolve_type_ref). This is how the built-in
    // classes 文本 / 活动 / 文本框 -- registered in package "" by
    // SymbolTable::ensure_builtins -- are visible as values from any
    // package file (e.g. `文本.输出(...)`). Only consulted when no
    // earlier step hit, so it can never create a spurious ambiguity.
    std::vector<const Symbol*> by_short =
        table_.lookup_class_by_short_name(name);
    if (by_short.size() == 1) return by_short[0];
    if (by_short.size() > 1) {
      std::string msg = "名字“" + name + "”歧义（候选：";
      for (size_t i = 0; i < by_short.size(); ++i) {
        if (i != 0) msg += "、";
        msg += by_short[i]->qualified_name;
      }
      msg += "）";
      diags_.error("TD-F-301", msg, range, ctx.file_path);
      return nullptr;
    }
    diags_.error("TD-F-301", "未找到符号“" + name + "”", range,
                 ctx.file_path);
    return nullptr;
  }
  if (hits.size() > 1) {
    // Ambiguity only counts when DIFFERENT symbols were hit. resolve_all
    // already deduplicates identical symbols.
    std::string msg = "名字“" + name + "”歧义（候选：";
    for (size_t i = 0; i < hits.size(); ++i) {
      if (i != 0) msg += "、";
      msg += hits[i]->qualified_name;
    }
    msg += "）";
    diags_.error("TD-F-301", msg, range, ctx.file_path);
    return nullptr;
  }
  return hits[0];
}

const Symbol* TypeChecker::resolve_qualified(const std::string& qualified,
                                             const NameContext& /*ctx*/,
                                             SourceRange range) {
  // "包.类" or "包.类.成员": split off the last segment and try class
  // lookup first, then member lookup on the class prefix.
  size_t dot = qualified.rfind('.');
  if (dot == std::string::npos) return nullptr;
  std::string class_part = qualified.substr(0, dot);
  std::string member_part = qualified.substr(dot + 1);
  const Symbol* cls = table_.lookup_class(class_part);
  if (cls == nullptr) {
    diags_.error("TD-F-301", "未找到符号“" + qualified + "”", range, "");
    return nullptr;
  }
  std::vector<const Symbol*> members =
      table_.lookup_member(cls, member_part);
  if (members.empty()) {
    diags_.error("TD-F-301", "未找到符号“" + qualified + "”", range, "");
    return nullptr;
  }
  return members[0];
}

const Type* TypeChecker::resolve_type_ref(const TypeRef& ref,
                                          const NameContext& ctx) {
  if (ref.name.empty()) {
    // Array wrapper node (整数[] / 整数[10]): no name to resolve, so
    // there is nothing for the same-file/package/import search below;
    // Generics owns the element-type resolution + wrapping (D-INT-5).
    if (ref.array_element == nullptr) return nullptr;
    return generics_.resolve_type_ref(ref, ctx.file_path);
  }
  // Generic parameters of the enclosing generic class resolve first.
  if (ctx.current_class != nullptr && !ctx.current_class->is_generic) {
    if (const Type* p = generics_.resolve_generic_param(
            ref.name, ctx.current_class))
      return p;
  }
  // Built-in names and 任务<T> never need the registry.
  if (interner_.builtin_named(ref.name) != nullptr || ref.name == "任务")
    return generics_.resolve_type_ref(ref, ctx.file_path);
  // Qualified name as written.
  if (has_dot(ref.name)) return generics_.resolve_type_ref(ref, ctx.file_path);
  // Same-file class, then same-package class, then imports: collect the
  // candidates across steps; two steps hitting DIFFERENT symbols is an
  // ambiguity (TD-F-301, design §2.7) -- never take the first silently.
  const AstCompilationUnit* file = ctx.unit;
  if (file != nullptr) {
    std::vector<std::string> candidates;
    std::string pkg =
        file->package != nullptr ? file->package->name : "";
    for (const ClassDecl* c : file->classes) {
      if (c == nullptr) continue;
      if (c->name == ref.name) {
        candidates.push_back(
            c->qualified_name.empty()
                ? (pkg.empty() ? c->name : pkg + "." + c->name)
                : c->qualified_name);
      }
    }
    // 同文件联合（第 4 阶段 Q_rsqrt）：与类同款候选规则。
    for (const UnionDecl* u : file->unions) {
      if (u == nullptr) continue;
      if (u->name == ref.name) {
        candidates.push_back(
            u->qualified_name.empty()
                ? (pkg.empty() ? u->name : pkg + "." + u->name)
                : u->qualified_name);
      }
    }
    for (const Symbol* s : table_.classes_in_package(pkg)) {
      if (s->name == ref.name) candidates.push_back(s->qualified_name);
    }
    for (const Symbol* s : table_.unions_in_package(pkg)) {
      if (s->name == ref.name) candidates.push_back(s->qualified_name);
    }
    for (const ImportDecl* imp : file->imports) {
      if (imp == nullptr) continue;
      std::string candidate;
      if (imp->is_symbol) {
        if (short_name_of(imp->target) == ref.name) candidate = imp->target;
      } else {
        candidate = imp->target + "." + ref.name;
      }
      if (!candidate.empty() &&
          (table_.lookup_class(candidate) != nullptr ||
           table_.lookup_union(candidate) != nullptr))
        candidates.push_back(candidate);
    }
    std::sort(candidates.begin(), candidates.end());
    candidates.erase(std::unique(candidates.begin(), candidates.end()),
                     candidates.end());
    if (candidates.size() > 1) {
      std::string msg = "名字“" + ref.name + "”歧义（候选：";
      for (size_t i = 0; i < candidates.size(); ++i) {
        if (i != 0) msg += "、";
        msg += candidates[i];
      }
      msg += "）";
      diags_.error("TD-F-301", msg, ref.range, ctx.file_path);
      return nullptr;
    }
    if (candidates.size() == 1) {
      TypeRef q = ref;
      q.name = candidates[0];
      return generics_.resolve_type_ref(q, ctx.file_path);
    }
  }
  // Bare name that resolves uniquely in the registry (or fails TD-F-301).
  return generics_.resolve_type_ref(ref, ctx.file_path);
}

const Symbol* TypeChecker::resolve_overload(
    const std::vector<const Symbol*>& candidates,
    const std::vector<const Type*>& arg_types, SourceRange range,
    const std::string& name, const Type* expected_return,
    bool expected_task) {
  struct Scored {
    const Symbol* sym;
    int cost;
  };
  std::vector<Scored> viable;
  bool hole_without_default = false;
  bool too_many_args = false;
  for (const Symbol* c : candidates) {
    if (!c->is_method_like()) continue;
    const FunctionSignature& sig = c->signature;
    if (arg_types.size() > sig.params.size()) {
      too_many_args = true;
      continue;  // too many args
    }
    bool ok = true;
    int cost = 0;
    for (size_t i = 0; i < arg_types.size(); ++i) {
      if (arg_types[i] == nullptr) {
        // 空位 (hole): viable only when this parameter has a default.
        if (!sig.params[i].has_default) {
          ok = false;
          hole_without_default = true;
          break;
        }
        continue;
      }
      std::optional<Conversion> conv = conversions_.try_convert(
          arg_types[i], sig.params[i].type);
      if (!conv.has_value()) {
        ok = false;
        break;
      }
      cost += static_cast<int>(conv->step);
    }
    if (!ok) continue;
    // Missing tail arguments must all have defaults.
    for (size_t i = arg_types.size(); i < sig.params.size(); ++i) {
      if (!sig.params[i].has_default) {
        ok = false;
        break;
      }
      cost += 1;  // default-filled argument costs a little
    }
    if (ok) viable.push_back(Scored{c, cost});
  }
  if (viable.empty()) {
    // Parameter-shape failures are TD-F-303 (call-parameter errors);
    // only a genuine "no signature matches the argument types" is 301.
    if (hole_without_default) {
      diags_.error("TD-F-303",
                   "空位参数无默认值，不能留空位（方法“" + name + "”）",
                   range, "");
      return nullptr;
    }
    if (too_many_args) {
      diags_.error("TD-F-303",
                   "调用参数过多（方法“" + name + "”）", range, "");
      return nullptr;
    }
    diags_.error("TD-F-301",
                 "未找到方法“" + name +
                     "”的匹配重载（实参类型与任一签名均不匹配）",
                 range, "");
    return nullptr;
  }
  std::sort(viable.begin(), viable.end(),
            [](const Scored& a, const Scored& b) { return a.cost < b.cost; });
  if (viable.size() > 1 && viable[0].cost == viable[1].cost) {
    // 第 4 阶段 C9 (S4-C5 (a))：最低代价平局时，期望返回类型决胜
    // （同名同参不同返回类型的重载，如 请求权限 的 逻辑型 / 任务<
    // 权限结果> 两形态）。只看平局在最低代价上的候选：返回类型与
    // 期望类型相容、或为任务<T>（expected_task）的胜出；恰一个胜出
    // 即取之；无一胜出报“无匹配重载（期望返回类型…）”，多于一个胜
    // 出仍报歧义——两种都不静默选错（见 DEVIATIONS.md D-68）。
    if (expected_return != nullptr || expected_task) {
      std::vector<Scored> matching;
      for (const Scored& s : viable) {
        if (s.cost != viable[0].cost) break;
        const Type* ret = s.sym->signature.return_type;
        if (ret == nullptr) continue;
        const Type* base =
            ret->nullable ? ret->non_nullable(interner_) : ret;
        bool match = false;
        if (expected_task && base->kind == TypeKind::Task) match = true;
        if (!match && expected_return != nullptr) {
          const Type* exp_base =
              expected_return->nullable
                  ? expected_return->non_nullable(interner_)
                  : expected_return;
          if (base == exp_base) match = true;
          else if (std::optional<Conversion> conv =
                       conversions_.try_convert(ret, expected_return);
                   conv.has_value() &&
                   (conv->step == ConversionStep::Exact ||
                    conv->step == ConversionStep::Inherit))
            match = true;
        }
        if (match) matching.push_back(s);
      }
      if (matching.size() == 1) return matching[0].sym;
      if (matching.empty()) {
        diags_.error("TD-F-301",
                     "未找到方法“" + name + "”的匹配重载（期望返回类型" +
                         (expected_task
                              ? std::string("任务<T>")
                              : expected_return->to_string()) +
                         "，候选均不匹配）",
                     range, "");
        return nullptr;
      }
      diags_.error("TD-F-301",
                   "方法“" + name + "”调用歧义（期望返回类型" +
                       (expected_task
                            ? std::string("任务<T>")
                            : expected_return->to_string()) +
                       "，候选：" + matching[0].sym->signature.to_string() +
                       "、" + matching[1].sym->signature.to_string() + "）",
                   range, "");
      return nullptr;
    }
    diags_.error("TD-F-301",
                 "方法“" + name + "”调用歧义（候选：" +
                     viable[0].sym->signature.to_string() + "、" +
                     viable[1].sym->signature.to_string() + "）",
                 range, "");
    return nullptr;
  }
  return viable[0].sym;
}

bool TypeChecker::fill_defaults(const Symbol* callee,
                                std::vector<AstExpr*>& args,
                                std::vector<AstExpr*>& filled,
                                SourceRange range,
                                const std::string& file_path) {
  const FunctionSignature& sig = callee->signature;
  if (args.size() > sig.params.size()) {
    diags_.error("TD-F-303",
                 "调用参数过多（方法“" + callee->name + "”期望 " +
                     std::to_string(sig.params.size()) + " 个，实 " +
                     std::to_string(args.size()) + " 个）",
                 range, file_path);
    return false;
  }
  // The callee's own declaration carries the default expressions; they
  // live on the MethodDecl, not on the Symbol. Sema clones them into the
  // filled slots (nullptr here marks "needs its default").
  filled.clear();
  for (size_t i = 0; i < sig.params.size(); ++i) {
    AstExpr* slot = nullptr;
    if (i < args.size()) {
      if (args[i] == nullptr) {
        if (!sig.params[i].has_default) {
          diags_.error("TD-F-303",
                       "默认参数缺失：参数“" + sig.params[i].name +
                           "”无默认值，不能留空位",
                       range, file_path);
          return false;
        }
        // slot stays null: the caller (Sema) clones the default expr.
      } else {
        slot = args[i];
      }
    } else {
      if (!sig.params[i].has_default) {
        diags_.error("TD-F-303",
                     "调用参数过少（方法“" + callee->name + "”参数“" +
                         sig.params[i].name + "”无默认值）",
                     range, file_path);
        return false;
      }
      // slot stays null: the caller (Sema) clones the default expr.
    }
    filled.push_back(slot);
  }
  return true;
}

PropertyResolution TypeChecker::resolve_property(const Type* receiver_type,
                                                const std::string& name,
                                                bool is_write,
                                                SourceRange range) {
  PropertyResolution out;
  if (receiver_type == nullptr) return out;
  const Type* base =
      receiver_type->nullable
          ? receiver_type->non_nullable(interner_)
          : receiver_type;
  // 联合（第 4 阶段 Q_rsqrt）：字段即 union 成员（纯字节重解释）；
  // 无访问器方法，查不到即报 TD-F-301。
  if (base->kind == TypeKind::Union) {
    const Symbol* u = table_.lookup_union(base->qualified_name);
    if (u != nullptr) {
      if (const Symbol* f = table_.lookup_field(u, name)) {
        out.kind = PropertyResolution::Kind::Field;
        out.symbol = f;
        out.type = f->type;
        return out;
      }
    }
    diags_.error("TD-F-301",
                 "类型“" + base->to_string() + "”上未找到属性或字段“" +
                     name + "”",
                 range, "");
    return out;
  }
  if (base->kind != TypeKind::Class && base->kind != TypeKind::Text &&
      base->kind != TypeKind::Task) {
    diags_.error("TD-F-301",
                 "类型“" + base->to_string() + "”上未找到属性或字段“" +
                     name + "”",
                 range, "");
    return out;
  }
  // 第 4 阶段 C3：任务<T> 的属性读（是否完成/是否成功/是否取消/
  // 错误码/错误信息）在 stdlib 任务.t 的泛型类 任务<T> 上声明；同
  // check_call 的映射（成员类型不涉 T，无须代入）。
  const Symbol* cls = base->kind == TypeKind::Task
                          ? table_.lookup_task_class()
                          : table_.lookup_class(base->qualified_name);
  if (cls == nullptr) {
    // Built-in 文本 has no fields; only its methods exist.
    diags_.error("TD-F-301",
                 "类型“" + base->to_string() + "”上未找到属性或字段“" +
                     name + "”",
                 range, "");
    return out;
  }
  // 1. Same-name accessible field wins (design §2.7.2 / B-ND-18).
  if (const Symbol* f = table_.lookup_field(cls, name)) {
    out.kind = PropertyResolution::Kind::Field;
    out.symbol = f;
    out.type = f->type;
    return out;
  }
  // 2. Accessor method: 取<名> (read) / 置<名> (write), per the A2 task
  // contract; a PropertyRead/PropertyWrite declaration named exactly
  // <名> is accepted as well (design §2.3 #12-#14).
  std::string accessor_name = (is_write ? "置" : "取") + name;
  std::vector<const Symbol*> cands = table_.lookup_member(cls, accessor_name);
  if (cands.empty())
    cands = table_.lookup_member(cls, name);
  for (const Symbol* m : cands) {
    if (is_write) {
      if (m->kind == SymbolKind::PropertyWrite ||
          (m->is_method_like() && m->signature.params.size() == 1 &&
           m->signature.return_type == interner_.void_type())) {
        out.kind = PropertyResolution::Kind::Setter;
        out.symbol = m;
        out.type = m->signature.params.empty()
                       ? nullptr
                       : m->signature.params[0].type;
        return out;
      }
    } else {
      if (m->kind == SymbolKind::PropertyRead ||
          (m->is_method_like() && m->signature.params.empty() &&
           m->signature.return_type != nullptr &&
           m->signature.return_type != interner_.void_type())) {
        out.kind = PropertyResolution::Kind::Getter;
        out.symbol = m;
        // 第 4 阶段 C4：异步属性读同异步方法调用，读出的是 `任务<T>`
        //（热启动）；同步属性读仍为属性类型。
        out.type = m->is_async && m->signature.return_type != nullptr
                       ? interner_.task_of(m->signature.return_type)
                       : m->signature.return_type;
        return out;
      }
    }
  }
  diags_.error("TD-F-301",
               "未找到属性或字段“" + name + "”", range, "");
  return out;
}

std::optional<Conversion> TypeChecker::check_assignable(
    const Type* from, const Type* to, SourceRange range,
    const std::string& file_path, bool null_literal) {
  if (null_literal) {
    // `空` takes part in no conversion step, but the design (§3.2) allows
    // a null literal in a nullable-typed context: it is the zero value of
    // any nullable type. Record step None (no instruction).
    if (to != nullptr && to->nullable)
      return Conversion{ConversionStep::None, from, to, nullptr,
                        "空值赋给可空类型"};
    // Non-nullable target: fall through to try_convert, which rejects it
    // (TD-F-302 below).
  }
  std::optional<Conversion> conv =
      conversions_.try_convert(from, to, null_literal);
  if (!conv.has_value()) {
    diags_.error("TD-F-302",
                 "类型不匹配（期望 " +
                     (to != nullptr ? to->to_string() : std::string("?")) +
                     "，实际 " +
                     (from != nullptr ? from->to_string()
                                      : std::string("?")) +
                     "；已按隐式转换顺序尝试全部 7 步）",
                 range, file_path);
  }
  return conv;
}

const Type* TypeChecker::binary_result(const std::string& op,
                                       const Type* lhs, const Type* rhs,
                                       SourceRange range,
                                       const std::string& file_path) {
  if (lhs == nullptr || rhs == nullptr) return nullptr;
  const Type* l = lhs->nullable ? lhs->non_nullable(interner_) : lhs;
  const Type* r = rhs->nullable ? rhs->non_nullable(interner_) : rhs;
  if (op == "==" || op == "!=") {
    // `空` only participates in == / != (design §2.7.2).
    if (lhs->kind == TypeKind::Void || rhs->kind == TypeKind::Void)
      return interner_.bool_type();
    if (l == r || conversions_.is_inherit(l, r) ||
        conversions_.is_inherit(r, l) ||
        (l->is_numeric() && r->is_numeric()))
      return interner_.bool_type();
    diags_.error("TD-F-302",
                 "“" + op + "”两侧类型不匹配（" + lhs->to_string() + " 与 " +
                     rhs->to_string() + "）",
                 range, file_path);
    return nullptr;
  }
  if (op == "且" || op == "或" || op == "&&" || op == "||") {
    if (l->kind == TypeKind::Bool && r->kind == TypeKind::Bool)
      return interner_.bool_type();
    diags_.error("TD-F-302",
                 "逻辑运算“" + op + "”两侧须为逻辑型", range, file_path);
    return nullptr;
  }
  if (op == "<" || op == ">" || op == "<=" || op == ">=") {
    if ((l->is_numeric() && r->is_numeric()) ||
        (l->kind == TypeKind::Text && r->kind == TypeKind::Text))
      return interner_.bool_type();
    diags_.error("TD-F-302",
                 "比较运算“" + op + "”两侧类型不匹配（" + lhs->to_string() +
                     " 与 " + rhs->to_string() + "）",
                 range, file_path);
    return nullptr;
  }
  if (op == "+" || op == "-" || op == "*" || op == "/" || op == "%") {
    if (op == "+" && l->kind == TypeKind::Text &&
        r->kind == TypeKind::Text)
      return interner_.text_type();
    if (l->is_numeric() && r->is_numeric()) {
      // Result: the wider of the two numeric types.
      return numeric_rank(l) >= numeric_rank(r) ? l : r;
    }
    diags_.error("TD-F-302",
                 "算术运算“" + op + "”两侧类型不匹配（" + lhs->to_string() +
                     " 与 " + rhs->to_string() + "）",
                 range, file_path);
    return nullptr;
  }
  if (op == "|" || op == "&" || op == "^") {
    if (l->is_integral() && r->is_integral()) {
      // 位运算只对整数型有定义；结果取较宽的整数类型（同算术运算）。
      return numeric_rank(l) >= numeric_rank(r) ? l : r;
    }
    diags_.error("TD-F-302",
                 "位运算“" + op + "”两侧须为整数型（" + lhs->to_string() + " 与 " +
                     rhs->to_string() + "）",
                 range, file_path);
    return nullptr;
  }
  if (op == "<<" || op == ">>") {
    // 移位（第 4 阶段 Q_rsqrt，S4-Q-1/Q-2）：两侧须为整数型；
    // 结果 = 左操作数类型（与位运算取较宽不同）；`>>` 跟左操作数符号
    // （有符号算术右移、无符号逻辑右移，符号在后端按左操作数类型定）。
    if (l->is_integral() && r->is_integral()) return l;
    diags_.error("TD-F-302",
                 "移位运算“" + op + "”两侧须为整数型（" + lhs->to_string() + " 与 " +
                     rhs->to_string() + "）",
                 range, file_path);
    return nullptr;
  }
  if (op == "?" ) {
    // `?` is a binary operator (contains-key), overloadable; result bool.
    return interner_.bool_type();
  }
  // 类接收者上的运算符重载（如 `^`、`&`、`|`）由 check_binary 先行
  // 在重载表里决议；到此处既无整数操作数又无类重载，即为未知运算符。
  diags_.error("TD-F-302", "未知二元运算符“" + op + "”", range, file_path);
  return nullptr;
}

bool TypeChecker::check_belongs(const Type* lhs, const Type* rhs,
                                SourceRange range,
                                const std::string& file_path) {
  if (lhs == nullptr || rhs == nullptr) return false;
  const Type* l = lhs->nullable ? lhs->non_nullable(interner_) : lhs;
  const Type* r = rhs->nullable ? rhs->non_nullable(interner_) : rhs;
  bool ok = (l == r) || table_.is_derived_from(l, r) ||
            table_.is_derived_from(r, l) ||
            (l->is_numeric() && r->is_numeric());
  if (!ok) {
    diags_.error("TD-F-302", "“属于”两侧无合理的类型关系（" +
                                 lhs->to_string() + " 与 " +
                                 rhs->to_string() + "）",
                 range, file_path);
  }
  return ok;
}

}  // namespace tiedirect
