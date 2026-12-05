// ast_util.h — 真实 parser AST 与 sema 语义类型的桥接工具。
//
// parser/ast.h 以 void* 存放 sema 写回（避免 parser 依赖 sema）；
// 本文件提供带类型的存取函数、注解参数文本提取与二元运算符名映射，
// 供 sema/hir 段共用。只含内联函数，无编译单元。
#pragma once

#include <string>
#include <vector>

#include "parser/ast.h"
#include "sema/symbol_table.h"
#include "sema/types.h"

namespace tiedirect {

// ---- 表达式写回字段的带类型存取（resolved_* 以 void* 存于 AST）----
inline const Type* expr_type(const AstExpr* e) {
  return static_cast<const Type*>(e->resolved_type);
}
inline void set_expr_type(AstExpr* e, const Type* t) {
  e->resolved_type = static_cast<const void*>(t);
}
inline const Symbol* expr_symbol(const AstExpr* e) {
  return static_cast<const Symbol*>(e->resolved_symbol);
}
inline void set_expr_symbol(AstExpr* e, const Symbol* s) {
  e->resolved_symbol = static_cast<const void*>(s);
}
inline const Symbol* expr_callee(const AstExpr* e) {
  return static_cast<const Symbol*>(e->resolved_callee);
}
inline void set_expr_callee(AstExpr* e, const Symbol* s) {
  e->resolved_callee = static_cast<const void*>(s);
}
inline const Symbol* expr_converter(const AstExpr* e) {
  return static_cast<const Symbol*>(e->converter_symbol);
}
inline void set_expr_converter(AstExpr* e, const Symbol* s) {
  e->converter_symbol = static_cast<const void*>(s);
}
inline const Symbol* field_accessor(const FieldAccessExpr* e) {
  return static_cast<const Symbol*>(e->accessor_symbol);
}
inline void set_field_accessor(FieldAccessExpr* e, const Symbol* s) {
  e->accessor_symbol = static_cast<const void*>(s);
}

// 声明节点的 resolved_symbol 写回（MethodDecl/ClassDecl/
// PropertyReadDecl/PropertyWriteDecl/DefineEventDecl/EventBlockDecl
// 均含该字段）。
template <typename T>
inline const Symbol* decl_symbol(const T* d) {
  return static_cast<const Symbol*>(d->resolved_symbol);
}
template <typename T>
inline void set_decl_symbol(T* d, const Symbol* s) {
  d->resolved_symbol = static_cast<const void*>(s);
}

// CodeRef 的语义类型/符号写回。
inline const Type* code_ref_type(const CodeRef& ref) {
  return static_cast<const Type*>(ref.resolved_type);
}
inline void set_code_ref_type(CodeRef& ref, const Type* t) {
  ref.resolved_type = static_cast<const void*>(t);
}
inline const Symbol* code_ref_symbol(const CodeRef& ref) {
  return static_cast<const Symbol*>(ref.resolved_symbol);
}
inline void set_code_ref_symbol(CodeRef& ref, const Symbol* s) {
  ref.resolved_symbol = static_cast<const void*>(s);
}

// VarDecl/ConstDecl 的语义类型写回。
inline const Type* decl_type(const VarDecl* d) {
  return static_cast<const Type*>(d->resolved_type);
}
inline void set_decl_type(VarDecl* d, const Type* t) {
  d->resolved_type = static_cast<const void*>(t);
}
inline const Type* decl_type(const ConstDecl* d) {
  return static_cast<const Type*>(d->resolved_type);
}
inline void set_decl_type(ConstDecl* d, const Type* t) {
  d->resolved_type = static_cast<const void*>(t);
}

// ---- 本对象判定 ----
// 解析器把 本对象 产为 IdentifierExpr("本对象")；它指实例自身，
// 在字段访问/调用时须按实例接收者处理（而非类名静态访问）。
inline bool is_this_expr(const AstExpr* e) {
  const auto* id = dynamic_cast<const IdentifierExpr*>(e);
  return id != nullptr && id->name == "本对象";
}

// ---- 注解查找 ----
inline const Annotation* find_annotation(const std::vector<Annotation*>& anns,
                                         const std::string& name) {
  for (const Annotation* a : anns) {
    if (a != nullptr && a->name == name) return a;
  }
  return nullptr;
}
inline bool has_annotation(const std::vector<Annotation*>& anns,
                           const std::string& name) {
  return find_annotation(anns, name) != nullptr;
}

// ---- 注解参数文本提取 ----
// 参数值表达式的源码形态文本：字符串取解码值（不带引号）、
// 数字取原文、真/假取中文、标识符取名字、$属性取 $+名字、
// 空 取 空。其余表达式为空串。
inline std::string annotation_arg_text(const AstExpr* value) {
  if (value == nullptr) return "";
  if (const auto* s = dynamic_cast<const StringLiteral*>(value)) {
    return s->value;
  }
  if (const auto* s = dynamic_cast<const LongStringLiteral*>(value)) {
    return s->value;
  }
  if (const auto* i = dynamic_cast<const IntLiteral*>(value)) {
    return i->text;
  }
  if (const auto* f = dynamic_cast<const FloatLiteral*>(value)) {
    return f->text;
  }
  if (const auto* b = dynamic_cast<const BoolLiteral*>(value)) {
    return b->value ? "真" : "假";
  }
  if (const auto* id = dynamic_cast<const IdentifierExpr*>(value)) {
    return id->name;
  }
  if (const auto* p = dynamic_cast<const PropertyRefExpr*>(value)) {
    return "$" + p->name;
  }
  if (dynamic_cast<const NullLiteral*>(value) != nullptr) return "空";
  return "";
}

// 注解的全部参数展平成字符串表（与旧临时 AST 的 Annotation.args
// 同形）：位置参数为值文本，名字=值 形态为 "名字=值文本"。
inline std::vector<std::string> annotation_args_texts(const Annotation& ann) {
  std::vector<std::string> out;
  for (const AnnotationArg& arg : ann.args) {
    std::string text = annotation_arg_text(arg.value);
    if (!arg.name.empty()) text = arg.name + "=" + text;
    out.push_back(text);
  }
  return out;
}

// 第 i 个位置参数的字符串值（无则为空串）。
inline std::string annotation_string_arg(const Annotation& ann, size_t i) {
  if (i >= ann.args.size()) return "";
  return annotation_arg_text(ann.args[i].value);
}

// ---- 二元运算符名 ----
// 映射到 sema/hir/ir 沿用的运算符名字符串（且/或 取中文，与
// ir_builder 的 HirExpr Binary 名一致）。
inline std::string binary_op_name(BinaryOp op) {
  switch (op) {
    case BinaryOp::Assign: return "=";
    case BinaryOp::Swap: return "<=>";
    case BinaryOp::Or: return "或";
    case BinaryOp::And: return "且";
    case BinaryOp::BitOr: return "|";
    case BinaryOp::BitAnd: return "&";
    case BinaryOp::BitXor: return "^";
    case BinaryOp::Eq: return "==";
    case BinaryOp::Ne: return "!=";
    case BinaryOp::Lt: return "<";
    case BinaryOp::Gt: return ">";
    case BinaryOp::Le: return "<=";
    case BinaryOp::Ge: return ">=";
    case BinaryOp::Question: return "?";
    case BinaryOp::Add: return "+";
    case BinaryOp::Sub: return "-";
    case BinaryOp::Mul: return "*";
    case BinaryOp::Div: return "/";
    case BinaryOp::Mod: return "%";
    case BinaryOp::Shl: return "<<";
    case BinaryOp::Shr: return ">>";
    case BinaryOp::ShrU: return ">>>";
    case BinaryOp::AddAssign: return "+=";
    case BinaryOp::SubAssign: return "-=";
    case BinaryOp::MulAssign: return "*=";
    case BinaryOp::DivAssign: return "/=";
    case BinaryOp::ModAssign: return "%=";
    case BinaryOp::BitAndAssign: return "&=";
    case BinaryOp::BitOrAssign: return "|=";
    case BinaryOp::BitXorAssign: return "^=";
  }
  return "";
}

}  // namespace tiedirect
