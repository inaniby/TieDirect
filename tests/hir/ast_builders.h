// ast_builders.h -- hand-built AST helpers for the HIR/IR tests.
// (Same builders as tests/sema/test_sema.cpp; duplicated so each test area
// stays self-contained and one-click runnable.)
// Rewritten for the real parser/ast.h in stage-1 integration: nodes are
// Arena-allocated, raw pointers throughout.
#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "common/arena.h"
#include "parser/ast.h"

namespace tiedirect {
namespace test {

struct Builder {
  Arena arena;

  template <typename T, typename... Args>
  T* mk(Args&&... args) {
    return arena.make<T>(std::forward<Args>(args)...);
  }

  IntLiteral* lit(int64_t v) {
    auto* e = mk<IntLiteral>();
    e->value = v;
    return e;
  }

  StringLiteral* lit_str(const std::string& s) {
    auto* e = mk<StringLiteral>();
    e->value = s;
    e->text = "\"" + s + "\"";
    return e;
  }

  BoolLiteral* lit_bool(bool v) {
    auto* e = mk<BoolLiteral>();
    e->value = v;
    return e;
  }

  IdentifierExpr* ident(const std::string& name) {
    auto* e = mk<IdentifierExpr>();
    e->name = name;
    return e;
  }

  // The parser turns 本对象 into IdentifierExpr("本对象") (parser.cpp).
  IdentifierExpr* this_expr() { return ident("本对象"); }

  FieldAccessExpr* field(AstExpr* obj, const std::string& name) {
    auto* e = mk<FieldAccessExpr>();
    e->object = obj;
    e->field = name;
    return e;
  }

  CallExpr* call(AstExpr* obj, const std::string& name,
                 std::vector<AstExpr*> args = {}) {
    // Parser call shapes (see Sema::check_call): a bare method call
    // carries the method name as an Ident in `callee`; a receiver call
    // carries a FieldAccess(receiver, method) in `callee`.
    auto* e = mk<CallExpr>();
    if (obj == nullptr) {
      e->callee = ident(name);
    } else {
      e->callee = field(obj, name);
    }
    e->args = std::move(args);
    return e;
  }

  TypeRef* tref(const std::string& name, bool nullable = false) {
    auto* t = mk<TypeRef>();
    t->name = name;
    t->nullable = nullable;
    return t;
  }

  // Array type: the parser wraps 整数[] as {name="", array_element=...}.
  TypeRef* tref_array(TypeRef* elem, bool nullable = false) {
    auto* t = mk<TypeRef>();
    t->array_element = elem;
    t->nullable = nullable;
    return t;
  }

  VarDecl* var_decl(const std::string& name, TypeRef* type,
                    AstExpr* init = nullptr) {
    auto* s = mk<VarDecl>();
    s->name = name;
    s->type = type;
    s->init = init;
    return s;
  }

  BlockStmt* block(std::vector<AstStmt*> stmts) {
    auto* s = mk<BlockStmt>();
    s->stmts = std::move(stmts);
    return s;
  }

  BlockStmt* block1(AstStmt* s) {
    auto* b = mk<BlockStmt>();
    b->stmts.push_back(s);
    return b;
  }

  ReturnStmt* ret(AstExpr* e = nullptr) {
    auto* s = mk<ReturnStmt>();
    s->expr = e;
    return s;
  }

  ExprStmt* expr_stmt(AstExpr* e) {
    auto* s = mk<ExprStmt>();
    s->expr = e;
    return s;
  }

  MethodDecl* method(const std::string& name,
                     std::vector<Param> params = {},
                     TypeRef* ret_type = nullptr, AstStmt* body = nullptr) {
    auto* m = mk<MethodDecl>();
    m->name = name;
    m->params = std::move(params);
    m->return_type = ret_type;
    m->body = body != nullptr ? body : block({});
    return m;
  }

  Param param(const std::string& name, TypeRef* type,
              AstExpr* def = nullptr) {
    Param p;
    p.name = name;
    p.type = type;
    p.default_expr = def;
    return p;
  }

  ClassDecl* klass(const std::string& name) {
    auto* c = mk<ClassDecl>();
    c->name = name;
    return c;
  }

  AstCompilationUnit* unit(const std::string& package_name) {
    auto* u = mk<AstCompilationUnit>();
    auto* p = mk<PackageDecl>();
    p->name = package_name;
    u->package = p;
    return u;
  }

  Annotation* annotation(const std::string& name,
                         std::vector<AnnotationArg> args = {}) {
    auto* a = mk<Annotation>();
    a->name = name;
    a->args = std::move(args);
    return a;
  }

  AnnotationArg string_arg(const std::string& value) {
    AnnotationArg a;
    a.value = lit_str(value);
    return a;
  }

  AnnotationArg named_arg(const std::string& name, AstExpr* value) {
    AnnotationArg a;
    a.name = name;
    a.value = value;
    return a;
  }
};

// Param is by value (default_expr is a raw pointer), so parameter lists
// can be built with an initializer list.
template <typename... Ps>
std::vector<Param> params_of(Ps&&... ps) {
  std::vector<Param> v;
  (v.push_back(std::move(ps)), ...);
  return v;
}

}  // namespace test
}  // namespace tiedirect
