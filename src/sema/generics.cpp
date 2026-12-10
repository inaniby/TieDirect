// generics.cpp -- Generic instantiation resolution + request table.
#include "generics.h"

namespace tiedirect {

std::string mangle_concrete_name(const std::string& generic_name,
                                 const std::vector<const Type*>& args) {
  auto mangle_one = [](const Type* t) -> std::string {
    if (t->kind == TypeKind::Class && !t->generic_args.empty()) {
      // Nested instantiation: recurse with the generic name.
      return mangle_concrete_name(t->generic_name, t->generic_args);
    }
    std::string s = t->to_string();
    // Strip a trailing '?' (nullable args mangle by their base name).
    if (!s.empty() && s.back() == '?') s.pop_back();
    // Array element: "整数[]" -> "整数__数组".
    if (t->kind == TypeKind::Array) {
      std::string elem = t->element != nullptr
                             ? mangle_concrete_name("", {t->element})
                             : std::string("?");
      return elem + "__数组";
    }
    return s;
  };
  std::string out = generic_name;
  for (const Type* a : args) {
    out += "__";
    out += mangle_one(a);
  }
  return out;
}

const Type* Generics::resolve_generic_param(const std::string& name,
                                            const Symbol* generic_def) {
  if (generic_def == nullptr) return nullptr;
  for (const auto& p : generic_def->generic_params) {
    if (p.name == name) return interner_.class_type(name);
  }
  return nullptr;
}

const Type* Generics::resolve_plain(const TypeRef& ref,
                                    const std::string& file_path) {
  // Built-in names first.
  if (const Type* b = interner_.builtin_named(ref.name)) {
    if (!ref.generic_args.empty()) {
      diags_.error("TD-F-302",
                   "基本类型“" + ref.name + "”不能带泛型实参", ref.range,
                   file_path);
      return nullptr;
    }
    const Type* t = b;
    if (ref.array_element != nullptr) t = interner_.array_of(t);
    if (ref.nullable) t = interner_.nullable_of(t);
    return t;
  }
  // 任务<T>: formal generic class (stage 4 C3; design §3.1 / S4-C7 (a2)).
  // The type stays TypeKind::Task (task_of -- the await check, IR
  // mapping and calling convention all key on it); per-T
  // monomorphization goes through the existing generic-instantiation
  // mechanism with the deterministic concrete name (mangle_concrete_name,
  // e.g. 结绳.安卓.任务__文本), so each T gets one concrete class and no
  // random names appear. When the stdlib declaration is absent (sema
  // unit tests without stdlib), the type still resolves and no request
  // is recorded.
  if (ref.name == "任务") {
    if (ref.generic_args.size() != 1) {
      diags_.error("TD-F-302", "任务须恰带一个类型实参", ref.range, file_path);
      return nullptr;
    }
    const Type* arg = resolve_type_ref(*ref.generic_args[0], file_path);
    if (arg == nullptr) return nullptr;
    if (const Symbol* def = table_.lookup_task_class()) {
      std::vector<const Type*> args{arg};
      std::string concrete = mangle_concrete_name(def->qualified_name, args);
      // Clash disambiguation: deterministic __2/__3 suffix (same as
      // resolve_type_ref step 3 below).
      std::string candidate = concrete;
      int suffix = 2;
      while (table_.lookup_class(candidate) != nullptr &&
             table_.lookup_class(candidate)->generic_def != def) {
        candidate = concrete + "__" + std::to_string(suffix++);
      }
      concrete = candidate;
      // B2-3: the 任务<T> instance inherits the 任务 def's DEX form
      // (任务 is a plain .t generic class, so false in practice).
      const Type* inst = interner_.generic_instance(
          def->qualified_name, args, concrete,
          def->kind == SymbolKind::BindingClass);
      // Dedup: same (generic class + args) registers once.
      bool seen = false;
      for (const auto& r : requests_)
        if (r.concrete_name == concrete) seen = true;
      if (!seen) {
        Symbol* sym =
            table_.add_generic_instance(def, args, concrete, ref.range);
        requests_.push_back(GenericInstantiation{def->qualified_name, args,
                                                concrete, inst, sym,
                                                ref.range});
      }
    }
    const Type* t = interner_.task_of(arg);
    if (ref.nullable) t = interner_.nullable_of(t);
    return t;
  }
  return nullptr;  // not a built-in; caller tries class lookup
}

const Type* Generics::resolve_type_ref(const TypeRef& ref,
                                       const std::string& file_path) {
  // Array wrapper node (name empty, array_element set, e.g. `整数[]`):
  // resolve the element type and wrap it.
  if (ref.name.empty()) {
    if (ref.array_element == nullptr) return nullptr;
    const Type* elem = resolve_type_ref(*ref.array_element, file_path);
    if (elem == nullptr) return nullptr;
    const Type* t = interner_.array_of(elem);
    if (ref.nullable) t = interner_.nullable_of(t);
    return t;
  }
  // Nullable / array wrappers apply after the core type is resolved.
  auto wrap = [this, &ref](const Type* core) -> const Type* {
    if (core == nullptr) return nullptr;
    const Type* t = core;
    if (ref.array_element != nullptr) t = interner_.array_of(t);
    if (ref.nullable) t = interner_.nullable_of(t);
    return t;
  };

  // 1. Built-in / 任务 (no class lookup needed; 任务 monomorphizes
  // through resolve_plain, see above).
  // resolve_plain reports its own diagnostics and returns nullptr on error.
  if (interner_.builtin_named(ref.name) != nullptr || ref.name == "任务")
    return resolve_plain(ref, file_path);

  // 2. Class lookup (qualified name as written).
  const Symbol* cls = table_.lookup_class(ref.name);
  if (cls == nullptr) {
    // Short name: same-file / same-package lookup is the caller's job
    // (TypeChecker); here we only accept qualified names and bare names
    // that resolve uniquely in the registry.
    std::vector<const Symbol*> by_short =
        table_.lookup_class_by_short_name(ref.name);
    if (by_short.size() == 1) {
      cls = by_short[0];
    } else if (by_short.size() > 1) {
      diags_.error("TD-F-301",
                   "名字“" + ref.name + "”歧义（候选：" +
                       by_short[0]->qualified_name + "、" +
                       by_short[1]->qualified_name + "）",
                   ref.range, file_path);
      return nullptr;
    }
  }
  if (cls == nullptr) {
    // 2b. Union lookup（第 4 阶段 Q_rsqrt）：类查不到时试联合；
    // 联合无泛型，带泛型实参即报 TD-F-302。
    const Symbol* u = table_.lookup_union(ref.name);
    if (u == nullptr) {
      std::vector<const Symbol*> uby_short =
          table_.lookup_union_by_short_name(ref.name);
      if (uby_short.size() == 1) {
        u = uby_short[0];
      } else if (uby_short.size() > 1) {
        diags_.error("TD-F-301",
                     "名字“" + ref.name + "”歧义（候选：" +
                         uby_short[0]->qualified_name + "、" +
                         uby_short[1]->qualified_name + "）",
                     ref.range, file_path);
        return nullptr;
      }
    }
    if (u != nullptr) {
      if (!ref.generic_args.empty()) {
        diags_.error("TD-F-302",
                     "联合“" + ref.name + "”不是泛型类，不能带泛型实参",
                     ref.range, file_path);
        return nullptr;
      }
      return wrap(interner_.union_type(u->qualified_name));
    }
    diags_.error("TD-F-301", "未找到类型“" + ref.name + "”", ref.range,
                 file_path);
    return nullptr;
  }

  // 3. Generic instantiation?
  if (!ref.generic_args.empty() || !cls->generic_params.empty()) {
    if (cls->generic_params.empty()) {
      diags_.error("TD-F-302",
                   "类“" + ref.name + "”不是泛型类，不能带泛型实参",
                   ref.range, file_path);
      return nullptr;
    }
    std::vector<const Type*> args;
    for (const TypeRef* a : ref.generic_args) {
      if (a == nullptr) return nullptr;
      const Type* t = resolve_type_ref(*a, file_path);
      if (t == nullptr) return nullptr;
      args.push_back(t);
    }
    // Default type arguments fill the tail (design §2.3 #5).
    if (args.size() > cls->generic_params.size()) {
      diags_.error("TD-F-302",
                   "泛型类“" + ref.name + "”实参过多（期望 " +
                       std::to_string(cls->generic_params.size()) + " 个，实" +
                       std::to_string(args.size()) + " 个）",
                   ref.range, file_path);
      return nullptr;
    }
    for (size_t i = args.size(); i < cls->generic_params.size(); ++i) {
      const GenericParamInfo& p = cls->generic_params[i];
      if (p.default_type == nullptr) {
        diags_.error("TD-F-302",
                     "泛型类“" + ref.name + "”缺少实参“" + p.name +
                         "”（无默认类型）",
                     ref.range, file_path);
        return nullptr;
      }
      const Type* d = resolve_type_ref(*p.default_type, file_path);
      if (d == nullptr) return nullptr;
      args.push_back(d);
    }
    std::string concrete = mangle_concrete_name(cls->qualified_name, args);
    // Clash disambiguation: deterministic __2/__3 suffix.
    std::string candidate = concrete;
    int suffix = 2;
    while (table_.lookup_class(candidate) != nullptr &&
           table_.lookup_class(candidate)->generic_def != cls) {
      candidate = concrete + "__" + std::to_string(suffix++);
    }
    concrete = candidate;
    // B2-3: the generic instance inherits the def's DEX form
    // (binding classes are not generic in practice; the def's kind
    // is passed through so the rule stays symbol-based, not
    // name-based).
    const Type* inst = interner_.generic_instance(
        cls->qualified_name, args, concrete,
        cls->kind == SymbolKind::BindingClass);
    // Dedup: same (generic class + args) registers once.
    for (const auto& r : requests_) {
      if (r.concrete_name == concrete) return wrap(inst);
    }
    Symbol* sym = table_.add_generic_instance(cls, args, concrete,
                                              ref.range);
    requests_.push_back(GenericInstantiation{cls->qualified_name, args,
                                            concrete, inst, sym, ref.range});
    return wrap(inst);
  }

  // 4. Plain class reference. B2-3: the DEX-form flag is written here,
  // at the point sema resolves the class symbol — a @指代类 binding
  // class has a DEX class_def, a plain .t class does not.
  const Type* t = interner_.class_type(
      cls->qualified_name, cls->kind == SymbolKind::BindingClass);
  return wrap(t);
}

}  // namespace tiedirect
