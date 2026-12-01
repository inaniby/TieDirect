// conversions.h -- Implicit conversion table (design §2.7.2) + user-defined
// conversions (@隐式操作("cast"), design §2.3 #10 / §2.7.2 step 4).
//
// Order (shared by assignment, argument passing and return matching;
// first success wins, no further steps are tried):
//   1 exact match -> 2 inheritance / assignable -> 3 numeric conversion
//   -> 4 user-defined conversion -> 5 `=` construction -> 6 tuple
//   construction -> 7 value-output rule.
// All fail -> TD-F-302. `空` (null) takes part in NO step (only == / !=).
#pragma once

#include <optional>
#include <string>

#include "common/source_table.h"
#include "parser/ast.h"
#include "symbol_table.h"
#include "types.h"

namespace tiedirect {

enum class ConversionStep : int {
  None = 0,
  Exact = 1,          // 完全匹配
  Inherit = 2,        // 继承 / 可赋值
  Numeric = 3,        // 数字转换
  UserDefined = 4,    // @隐式操作("cast")
  EqConstruct = 5,    // `=` 构造
  TupleConstruct = 6, // 多元表达式构造
  ValueOutput = 7     // 值输出规则
};

struct Conversion {
  ConversionStep step = ConversionStep::None;
  const Type* from = nullptr;
  const Type* to = nullptr;
  // For steps 4/5/6: the method that performs the conversion (if any).
  const Symbol* converter = nullptr;
  std::string note;  // human-readable, for diagnostics / .tir comments
};

class Conversions {
 public:
  Conversions(const SymbolTable& table, TypeInterner& interner)
      : table_(table), interner_(interner) {}

  // Try the seven steps in order. Returns nullopt when nothing applies.
  // `null_literal` must be true when the source expression is the `空`
  // literal: null never converts (it only participates in == / !=).
  std::optional<Conversion> try_convert(const Type* from, const Type* to,
                                        bool null_literal = false) const;

  // Single-step predicates (also used by tests).
  bool is_exact(const Type* from, const Type* to) const;
  bool is_inherit(const Type* from, const Type* to) const;
  bool is_numeric(const Type* from, const Type* to) const {
    return is_numeric_conversion(from, to);
  }
  // Step 4: find a user-defined conversion method. A conversion from A
  // to B exists when A has an instance method annotated @隐式操作("cast")
  // returning B, or B has a static method annotated the same way taking
  // one A parameter and returning B.
  const Symbol* find_user_conversion(const Type* from, const Type* to) const;
  // Step 5: `=` construction: target class B has a static `=` overload
  // taking one parameter of type A and returning B.
  const Symbol* find_eq_construct(const Type* from, const Type* to) const;
  // Step 6: tuple construction: source is a tuple type? (Stage 1: tuples
  // are not a first-class Type; this step applies when `from` is a
  // multi-element tuple expression type -- represented by the caller as a
  // synthetic check in Sema. Here it only checks the target has a static
  // `=` overload taking the tuple arity. Kept minimal; see DEVIATIONS.)
  const Symbol* find_tuple_construct(const Type* from, const Type* to,
                                     size_t arity) const;
  // Step 7: value-output rule -- a value of type T is usable where
  // `文本` is expected when T has a `输出`... (see DEVIATIONS.md D-06:
  // stage-1 reading: any value converts to 文本 via its value-output
  // form; the backend prints the value. Only applies to target 文本.)
  bool is_value_output(const Type* from, const Type* to) const;

 private:
  const SymbolTable& table_;
  TypeInterner& interner_;
};

}  // namespace tiedirect
