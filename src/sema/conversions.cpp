// conversions.cpp -- Implicit conversion table.
#include "conversions.h"

namespace tiedirect {

bool Conversions::is_exact(const Type* from, const Type* to) const {
  if (from == nullptr || to == nullptr) return false;
  if (from == to) return true;
  // Nullable-to-non-nullable of the same base is NOT exact (it needs a
  // null check at runtime); non-nullable to nullable of the same base IS
  // step 2 (assignable), handled by is_inherit.
  return false;
}

bool Conversions::is_inherit(const Type* from, const Type* to) const {
  if (from == nullptr || to == nullptr) return false;
  if (from == to) return true;
  // Non-nullable value is assignable to the nullable form of the same type.
  if (to->nullable && !from->nullable) {
    const Type* base = to->non_nullable(interner_);
    if (from == base) return true;
  }
  // Nullable to its own non-nullable base is NOT implicit (needs a check).
  if (from->nullable && !to->nullable) {
    const Type* base = from->non_nullable(interner_);
    if (base == to) return false;
  }
  // Class inheritance / 对象 as universal reference supertype.
  if (from->is_reference() && to->is_reference())
    return table_.is_derived_from(from, to);
  // Array covariance: T[] -> U[] when T derives from U.
  if (from->kind == TypeKind::Array && to->kind == TypeKind::Array) {
    if (from->element == to->element) return true;
    return table_.is_derived_from(from->element, to->element);
  }
  return false;
}

const Symbol* Conversions::find_user_conversion(const Type* from,
                                               const Type* to) const {
  if (from == nullptr || to == nullptr) return nullptr;
  auto has_cast_annotation = [](const Symbol* m) {
    for (const auto& a : m->annotations)
      if (a == "隐式操作(\"cast\")" || a == "隐式操作") return true;
    return false;
  };
  // (a) instance method on `from`'s class, annotated, returning `to`.
  if (from->kind == TypeKind::Class) {
    const Symbol* cls = table_.lookup_class(from->qualified_name);
    if (cls != nullptr) {
      for (const Symbol* m : table_.lookup_member_local(cls, "cast")) {
        if (m->signature.params.empty() &&
            m->signature.return_type == to && has_cast_annotation(m))
          return m;
      }
      // Any method name may carry the annotation; scan members.
      for (const Symbol* m : cls->members) {
        if (!m->is_method_like() || m->is_static) continue;
        if (m->signature.params.empty() &&
            m->signature.return_type == to && has_cast_annotation(m))
          return m;
      }
    }
  }
  // (b) static method on `to`'s class taking one `from`, returning `to`.
  if (to->kind == TypeKind::Class) {
    const Symbol* cls = table_.lookup_class(to->qualified_name);
    if (cls != nullptr) {
      for (const Symbol* m : cls->members) {
        if (!m->is_method_like() || !m->is_static) continue;
        if (m->signature.params.size() == 1 &&
            m->signature.params[0].type == from &&
            m->signature.return_type == to && has_cast_annotation(m))
          return m;
      }
    }
  }
  return nullptr;
}

const Symbol* Conversions::find_eq_construct(const Type* from,
                                            const Type* to) const {
  if (from == nullptr || to == nullptr) return nullptr;
  if (to->kind != TypeKind::Class) return nullptr;
  const Symbol* cls = table_.lookup_class(to->qualified_name);
  if (cls == nullptr) return nullptr;
  for (const Symbol* m : table_.lookup_member_local(cls, "=")) {
    if (!m->is_static) continue;
    if (m->signature.params.size() == 1 &&
        m->signature.params[0].type == from &&
        m->signature.return_type == to)
      return m;
  }
  return nullptr;
}

const Symbol* Conversions::find_tuple_construct(const Type* /*from*/,
                                               const Type* to,
                                               size_t arity) const {
  if (to == nullptr || to->kind != TypeKind::Class) return nullptr;
  const Symbol* cls = table_.lookup_class(to->qualified_name);
  if (cls == nullptr) return nullptr;
  for (const Symbol* m : table_.lookup_member_local(cls, "=")) {
    if (!m->is_static) continue;
    if (m->signature.params.size() == arity &&
        m->signature.return_type == to)
      return m;
  }
  return nullptr;
}

bool Conversions::is_value_output(const Type* from, const Type* to) const {
  if (from == nullptr || to == nullptr) return false;
  if (to->kind != TypeKind::Text) return false;
  // Any value can be value-output as 文本 (design §2.7.2 step 7).
  // `空` is excluded by the caller (null_literal).
  return from->kind != TypeKind::Void;
}

std::optional<Conversion> Conversions::try_convert(
    const Type* from, const Type* to, bool null_literal) const {
  if (from == nullptr || to == nullptr) return std::nullopt;
  if (null_literal) return std::nullopt;  // 空 takes part in no step.
  // Step 1: exact match.
  if (is_exact(from, to))
    return Conversion{ConversionStep::Exact, from, to, nullptr, "完全匹配"};
  // Step 2: inheritance / assignable.
  if (is_inherit(from, to))
    return Conversion{ConversionStep::Inherit, from, to, nullptr,
                      "继承/可赋值"};
  // Step 3: numeric conversion.
  if (is_numeric(from, to))
    return Conversion{ConversionStep::Numeric, from, to, nullptr, "数字转换"};
  // Step 4: user-defined conversion.
  if (const Symbol* m = find_user_conversion(from, to))
    return Conversion{ConversionStep::UserDefined, from, to, m,
                      "用户定义转换"};
  // Step 5: `=` construction.
  if (const Symbol* m = find_eq_construct(from, to))
    return Conversion{ConversionStep::EqConstruct, from, to, m, "`=` 构造"};
  // Step 6: tuple construction (only reachable via tuple expressions;
  // try_convert itself has no arity info, so it is attempted by the
  // caller through find_tuple_construct).
  // Step 7: value-output rule.
  if (is_value_output(from, to))
    return Conversion{ConversionStep::ValueOutput, from, to, nullptr,
                      "值输出规则"};
  return std::nullopt;
}

}  // namespace tiedirect
