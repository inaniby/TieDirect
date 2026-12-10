// test_sema.cpp -- Sema unit tests (A2 route, rewritten for the real
// parser/ast.h in stage-1 integration).
// Builds ASTs by hand with an Arena (the parser route is not this lane's),
// runs Sema, and checks diagnostics / write-backs. Run via run_tests.py.
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "common/arena.h"
#include "binding/binding_table.h"
#include "binding/class_file.h"
#include "binding/descriptor.h"
#include "parser/ast.h"
#include "sema/ast_util.h"
#include "sema/code_b_resolve.h"
#include "sema/language_mode.h"
#include "sema/manifest_collect.h"
#include "sema/sema.h"

using namespace tiedirect;

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
  if (ok) {
    ++g_pass;
    std::cout << "PASS " << name << "\n";
  } else {
    ++g_fail;
    std::cout << "FAIL " << name << (detail.empty() ? "" : ": " + detail)
              << "\n";
  }
}

bool has_code(const Diagnostics& diags, const std::string& code) {
  for (const Diagnostic& d : diags.all())
    if (d.code == code) return true;
  return false;
}

std::string dump_diags(const Diagnostics& diags) {
  std::string out;
  for (const Diagnostic& d : diags.all()) {
    if (!out.empty()) out += " | ";
    out += d.code + ": " + d.message;
  }
  return out.empty() ? "(no diagnostics)" : out;
}

// --- AST builders (Arena-allocated, real parser/ast.h shapes) -------------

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

  VarDecl* var_decl(const std::string& name, TypeRef* type,
                    AstExpr* init = nullptr) {
    auto* s = mk<VarDecl>();
    s->name = name;
    s->type = type;
    s->init = init;
    return s;
  }

  ConstDecl* const_decl(const std::string& name, TypeRef* type,
                        AstExpr* init = nullptr) {
    auto* s = mk<ConstDecl>();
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
};

// Param is by value (default_expr is a raw pointer), so parameter lists
// can be built with an initializer list.
template <typename... Ps>
std::vector<Param> params_of(Ps&&... ps) {
  std::vector<Param> v;
  (v.push_back(std::move(ps)), ...);
  return v;
}

MethodDecl* method_at(AstCompilationUnit* cu, size_t class_idx,
                      size_t member_idx) {
  return dynamic_cast<MethodDecl*>(
      cu->classes[class_idx]->members[member_idx]);
}

// is_property_access lives on FieldAccessExpr, not on AstExpr.
bool is_property_access_expr(const AstExpr* e) {
  auto* fa = dynamic_cast<const FieldAccessExpr*>(e);
  return fa != nullptr && fa->is_property_access;
}

BlockStmt* body_of(MethodDecl* m) {
  return dynamic_cast<BlockStmt*>(m->body);
}

struct SemaResult {
  bool ok = false;
  Diagnostics diags;
  std::unique_ptr<Sema> sema;  // kept alive: it owns the symbol table
  AstCompilationUnit* unit = nullptr;
};

SemaResult run_sema(Builder& b, std::vector<SemaFile> files) {
  SemaResult r;
  r.unit = files.empty() ? nullptr : files[0].unit;
  BindingTable bindings;
  auto sema = std::make_unique<Sema>(files, b.arena, bindings, r.diags);
  r.ok = sema->run();
  r.sema = std::move(sema);
  return r;
}

SemaResult run_sema1(Builder& b, AstCompilationUnit* cu,
                     const std::string& path = "主.t") {
  return run_sema(b, {{cu, path}});
}

SemaResult run_sema_with_bindings(Builder& b,
                                  std::vector<SemaFile> files,
                                  const BindingTable& bindings) {
  SemaResult r;
  r.unit = files.empty() ? nullptr : files[0].unit;
  auto sema = std::make_unique<Sema>(files, b.arena, bindings, r.diags);
  r.ok = sema->run();
  r.sema = std::move(sema);
  return r;
}

// Exception bindings for the stage-3 W2 Java-try tests: a Throwable
// chain (Throwable.getMessage included: #错误<信息> needs it) plus a
// non-exception class; IOException maps to error code 2.
BindingTable make_exception_bindings() {
  BindingTable t;
  Diagnostics d;
  BindingOptions opts;
  auto add = [&](const std::string& name, const std::string& super,
                 std::vector<ParsedMethod> methods = {}) {
    ParsedClass pc;
    pc.binary_name = name;
    pc.super_name = super;
    pc.access_flags = 0x0021;
    pc.major = 52;
    pc.methods = std::move(methods);
    pc.sha256 = "test-" + name;
    SourceRef src;
    src.package_path = "test.jar";
    src.entry_path = name + ".class";
    src.major = 52;
    t.AddParsedClass(pc, src, opts, d);
  };
  ParsedMethod get_message;
  get_message.name = "getMessage";
  get_message.descriptor = "()Ljava/lang/String;";
  get_message.access_flags = 0x0001;
  JvmTypeRef str_ret;
  str_ret.kind = JvmTypeRef::Kind::Object;
  str_ret.binary_name = "java/lang/String";
  get_message.return_type = str_ret;
  add("java/lang/Throwable", "java/lang/Object", {get_message});
  add("java/lang/Exception", "java/lang/Throwable");
  add("java/io/IOException", "java/lang/Exception");
  add("java/lang/NullPointerException", "java/lang/Exception");
  add("com/example/Foo", "java/lang/Object");
  t.add_exception_mappings({{"java/io/IOException", 2}});
  return t;
}

// --- Java-try AST builders (stage-3 W2) -----------------------------------

JavaNewExpr* java_new(Builder& b, const std::string& type) {
  auto* e = b.mk<JavaNewExpr>();
  e->type = b.tref(type);
  return e;
}

JavaThrowStmt* java_throw(Builder& b, AstExpr* expr) {
  auto* s = b.mk<JavaThrowStmt>();
  s->expr = expr;
  return s;
}

JavaTryStmt::CatchClause catch_clause(
    Builder& b, std::vector<std::string> types, const std::string& var,
    BlockStmt* block) {
  JavaTryStmt::CatchClause c;
  for (const auto& t : types) c.types.push_back(b.tref(t));
  c.var_name = var;
  c.block = block;
  return c;
}

JavaTryStmt* java_try(
    Builder& b, BlockStmt* try_block,
    std::vector<JavaTryStmt::CatchClause> catches,
    BlockStmt* finally_block = nullptr) {
  auto* s = b.mk<JavaTryStmt>();
  s->try_block = try_block;
  s->catches = std::move(catches);
  s->finally_block = finally_block;
  return s;
}

JavaRefExpr* java_error_ref(Builder& b, const std::string& which) {
  auto* e = b.mk<JavaRefExpr>();
  e->ref.kind = CodeRefKind::Error;
  e->ref.text = which;
  return e;
}

JavaExprStmt* java_expr_stmt(Builder& b, AstExpr* e) {
  auto* s = b.mk<JavaExprStmt>();
  s->expr = e;
  return s;
}

JavaReturnStmt* java_return(Builder& b, AstExpr* e) {
  auto* s = b.mk<JavaReturnStmt>();
  s->expr = e;
  return s;
}

// Run sema on one method whose body holds the given Java statements.
SemaResult run_java(Builder& b, std::vector<AstStmt*> stmts,
                    BindingTable& bindings) {
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(stmts))));
  cu->classes.push_back(c);
  return run_sema_with_bindings(b, {{cu, "主.t"}}, bindings);
}

JavaTryStmt* first_try_stmt(SemaResult& r) {
  MethodDecl* m = method_at(r.unit, 0, 0);
  return dynamic_cast<JavaTryStmt*>(body_of(m)->stmts[0]);
}

// --- tests ------------------------------------------------------------------

void test_name_local_shadows_field() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("窗口");
  VarDecl* field_decl = b.var_decl("标题", b.tref("文本"));
  field_decl->is_field = true;
  c->members.push_back(field_decl);
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("标题", b.tref("文本"), b.lit_str("局部")));
  body.push_back(b.ret(b.ident("标题")));
  c->members.push_back(
      b.method("取标题", {}, b.tref("文本"), b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  MethodDecl* m = method_at(r.unit, 0, 1);
  auto* ret_stmt = dynamic_cast<ReturnStmt*>(body_of(m)->stmts[1]);
  const AstExpr* ret = ret_stmt->expr;
  check(r.ok && expr_symbol(ret) != nullptr &&
            expr_symbol(ret)->kind == SymbolKind::LocalVar,
        "name_local_shadows_field",
        r.ok ? "resolved to non-local" : dump_diags(r.diags));
}

void test_name_same_package() {
  Builder b;
  AstCompilationUnit* cu1 = b.unit("示例");
  cu1->classes.push_back(b.klass("工具"));
  AstCompilationUnit* cu2 = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  auto* create = b.mk<CreateExpr>();
  create->type = b.tref("工具");
  body.push_back(b.var_decl("t", b.tref("工具"), create));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu2->classes.push_back(c);
  SemaResult r = run_sema(b, {{cu1, "甲.t"}, {cu2, "乙.t"}});
  check(r.ok, "name_same_package",
        r.ok ? "" : r.diags.first_error().code);
}

void test_name_ambiguity_import_vs_package() {
  Builder b;
  AstCompilationUnit* cu1 = b.unit("示例");
  cu1->classes.push_back(b.klass("窗口"));
  AstCompilationUnit* cu2 = b.unit("结绳.安卓");
  cu2->classes.push_back(b.klass("窗口"));
  AstCompilationUnit* cu3 = b.unit("示例");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu3->imports.push_back(imp);
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  auto* create = b.mk<CreateExpr>();
  create->type = b.tref("窗口");
  body.push_back(b.var_decl("w", b.tref("窗口"), create));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu3->classes.push_back(c);
  SemaResult r =
      run_sema(b, {{cu1, "甲.t"}, {cu2, "乙.t"}, {cu3, "丙.t"}});
  check(!r.ok && has_code(r.diags, "TD-F-301"),
        "name_ambiguity_import_vs_package",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_conv_numeric() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("x", b.tref("长整数"), b.lit(5)));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  MethodDecl* m = method_at(r.unit, 0, 0);
  auto* vd = dynamic_cast<VarDecl*>(body_of(m)->stmts[0]);
  const AstExpr* init = vd->init;
  check(r.ok && init->conversion_step == 3, "conv_numeric_step3",
        r.ok ? ("step=" + std::to_string(init->conversion_step))
             : "sema failed");
}

void test_conv_failure() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("x", b.tref("整数"), b.lit_str("文本")));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-302"), "conv_failure_text_to_int");
}

void test_union_types() {
  // 联合 F32位（第 4 阶段 Q_rsqrt）：登记 + 字段读写 + 槽位类型
  // （并列最大取先声明者 f → 单精度）。
  auto mk_union = [](Builder& b, const std::string& name,
                     std::vector<VarDecl*> members) {
    auto* u = b.mk<UnionDecl>();
    u->name = name;
    u->members = std::move(members);
    return u;
  };
  auto mk_member = [](Builder& b, const std::string& name,
                      const std::string& type) {
    VarDecl* v = b.var_decl(name, b.tref(type));
    v->is_field = true;
    return v;
  };
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    cu->unions.push_back(mk_union(b, "F32位",
                                  {mk_member(b, "f", "单精度"),
                                   mk_member(b, "i", "整数")}));
    ClassDecl* c = b.klass("主窗口");
    std::vector<AstStmt*> body;
    body.push_back(b.var_decl("v", b.tref("F32位")));
    auto bin = [&](BinaryOp op, AstExpr* lhs, AstExpr* rhs) {
      auto* e = b.mk<BinaryExpr>();
      e->op = op;
      e->lhs = lhs;
      e->rhs = rhs;
      return e;
    };
    body.push_back(b.expr_stmt(
        bin(BinaryOp::Assign, b.field(b.ident("v"), "i"), b.lit(8))));
    body.push_back(b.var_decl("y", b.tref("单精度"),
                              b.field(b.ident("v"), "f")));
    body.push_back(b.var_decl("z", b.tref("整数"),
                              b.field(b.ident("v"), "i")));
    c->members.push_back(
        b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
    cu->classes.push_back(c);
    SemaResult r = run_sema1(b, cu);
    check(r.ok, "union_f32_ok", r.ok ? "" : dump_diags(r.diags));
    const Symbol* usym =
        r.sema->symbol_table().lookup_union("示例.F32位");
    check(usym != nullptr && usym->kind == SymbolKind::Union,
          "union_f32_registered");
    check(usym != nullptr && usym->type != nullptr &&
              usym->type->kind == TypeKind::Union,
          "union_f32_type_kind");
    check(usym != nullptr && usym->type != nullptr &&
              usym->type->union_slot_type != nullptr &&
              usym->type->union_slot_type->to_string() == "单精度",
          "union_f32_slot_first_declared_f32");
  }
  // 嵌套联合：槽位取内层槽位大小（内层 {a: 整数, b: 长整数} → 长整数，
  // 外层 {x: 内层, y: 整数} → 长整数）。
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    cu->unions.push_back(mk_union(b, "内层",
                                  {mk_member(b, "a", "整数"),
                                   mk_member(b, "b", "长整数")}));
    cu->unions.push_back(mk_union(b, "外层",
                                  {mk_member(b, "x", "内层"),
                                   mk_member(b, "y", "整数")}));
    ClassDecl* c = b.klass("主窗口");
    std::vector<AstStmt*> body;
    body.push_back(b.var_decl("v", b.tref("外层")));
    c->members.push_back(
        b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
    cu->classes.push_back(c);
    SemaResult r = run_sema1(b, cu);
    check(r.ok, "union_nested_ok", r.ok ? "" : dump_diags(r.diags));
    const Symbol* usym =
        r.sema->symbol_table().lookup_union("示例.外层");
    check(usym != nullptr && usym->type != nullptr &&
              usym->type->union_slot_type != nullptr &&
              usym->type->union_slot_type->to_string() == "长整数",
          "union_nested_slot_i64");
  }
  // 单成员联合报 TD-F-302。
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    cu->unions.push_back(
        mk_union(b, "单", {mk_member(b, "a", "整数")}));
    ClassDecl* c = b.klass("主窗口");
    c->members.push_back(
        b.method("创建完毕", {}, nullptr, b.block({})));
    cu->classes.push_back(c);
    SemaResult r = run_sema1(b, cu);
    check(!r.ok && has_code(r.diags, "TD-F-302"), "union_single_member");
  }
  // 文本成员报 TD-F-302。
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    cu->unions.push_back(mk_union(b, "坏",
                                  {mk_member(b, "a", "文本"),
                                   mk_member(b, "b", "整数")}));
    ClassDecl* c = b.klass("主窗口");
    c->members.push_back(
        b.method("创建完毕", {}, nullptr, b.block({})));
    cu->classes.push_back(c);
    SemaResult r = run_sema1(b, cu);
    check(!r.ok && has_code(r.diags, "TD-F-302"), "union_text_member");
  }
  // 自含联合报 TD-F-302（直接自含）。
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    cu->unions.push_back(mk_union(b, "自含",
                                  {mk_member(b, "a", "自含"),
                                   mk_member(b, "b", "整数")}));
    ClassDecl* c = b.klass("主窗口");
    c->members.push_back(
        b.method("创建完毕", {}, nullptr, b.block({})));
    cu->classes.push_back(c);
    SemaResult r = run_sema1(b, cu);
    check(!r.ok && has_code(r.diags, "TD-F-302"), "union_self_contained");
  }
  // 可空成员报 TD-F-302。
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    auto* u = b.mk<UnionDecl>();
    u->name = "可空";
    auto* a = b.var_decl("a", b.tref("整数", true));
    a->is_field = true;
    auto* bb = b.var_decl("b", b.tref("整数"));
    bb->is_field = true;
    u->members = {a, bb};
    cu->unions.push_back(u);
    ClassDecl* c = b.klass("主窗口");
    c->members.push_back(
        b.method("创建完毕", {}, nullptr, b.block({})));
    cu->classes.push_back(c);
    SemaResult r = run_sema1(b, cu);
    check(!r.ok && has_code(r.diags, "TD-F-302"), "union_nullable_member");
  }
  // 成员带初始值报 TD-F-302。
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    auto* u = b.mk<UnionDecl>();
    u->name = "初值";
    auto* a = b.var_decl("a", b.tref("整数"), b.lit(1));
    a->is_field = true;
    auto* bb = b.var_decl("b", b.tref("整数"));
    bb->is_field = true;
    u->members = {a, bb};
    cu->unions.push_back(u);
    ClassDecl* c = b.klass("主窗口");
    c->members.push_back(
        b.method("创建完毕", {}, nullptr, b.block({})));
    cu->classes.push_back(c);
    SemaResult r = run_sema1(b, cu);
    check(!r.ok && has_code(r.diags, "TD-F-302"), "union_member_init");
  }
  // 不存在的字段读报 TD-F-301。
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    cu->unions.push_back(mk_union(b, "F32位",
                                  {mk_member(b, "f", "单精度"),
                                   mk_member(b, "i", "整数")}));
    ClassDecl* c = b.klass("主窗口");
    std::vector<AstStmt*> body;
    body.push_back(b.var_decl("v", b.tref("F32位")));
    body.push_back(b.var_decl("z", b.tref("整数"),
                              b.field(b.ident("v"), "不存在")));
    c->members.push_back(
        b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
    cu->classes.push_back(c);
    SemaResult r = run_sema1(b, cu);
    check(!r.ok && has_code(r.diags, "TD-F-301"), "union_unknown_field");
  }
  // 重复联合名报 TD-F-301。
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    cu->unions.push_back(mk_union(b, "重",
                                  {mk_member(b, "a", "整数"),
                                   mk_member(b, "b", "整数")}));
    cu->unions.push_back(mk_union(b, "重",
                                  {mk_member(b, "a", "整数"),
                                   mk_member(b, "b", "整数")}));
    ClassDecl* c = b.klass("主窗口");
    c->members.push_back(
        b.method("创建完毕", {}, nullptr, b.block({})));
    cu->classes.push_back(c);
    SemaResult r = run_sema1(b, cu);
    check(!r.ok && has_code(r.diags, "TD-F-301"), "union_duplicate");
  }
}

void test_shift_types() {
  // 移位类型规则（第 4 阶段 Q_rsqrt，S4-Q-1/Q-2）：
  // 两侧须为整数型，结果 = 左操作数类型（与位运算取较宽不同）。
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    ClassDecl* c = b.klass("主窗口");
    std::vector<AstStmt*> body;
    auto bin = [&](BinaryOp op, AstExpr* lhs, AstExpr* rhs) {
      auto* e = b.mk<BinaryExpr>();
      e->op = op;
      e->lhs = lhs;
      e->rhs = rhs;
      return e;
    };
    auto* shl = bin(BinaryOp::Shl, b.lit(8), b.lit(1));
    auto* long_lit = b.mk<IntLiteral>();
    long_lit->value = 8;
    long_lit->is_long = true;
    auto* shr_long = bin(BinaryOp::Shr, long_lit, b.lit(1));
    auto* shl_mixed = bin(BinaryOp::Shl, b.lit(8), long_lit);
    body.push_back(b.var_decl("a", b.tref("整数"), shl));
    body.push_back(b.var_decl("b", b.tref("长整数"), shr_long));
    body.push_back(b.var_decl("c", b.tref("整数"), shl_mixed));
    c->members.push_back(
        b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
    cu->classes.push_back(c);
    SemaResult r = run_sema1(b, cu);
    check(r.ok, "shift_types_ok", r.ok ? "" : dump_diags(r.diags));
    check(expr_type(shl) != nullptr &&
              expr_type(shl)->to_string() == "整数",
          "shift_types_shl_int");
    check(expr_type(shr_long) != nullptr &&
              expr_type(shr_long)->to_string() == "长整数",
          "shift_types_shr_long_is_left_type");
    check(expr_type(shl_mixed) != nullptr &&
              expr_type(shl_mixed)->to_string() == "整数",
          "shift_types_shl_mixed_is_left_type");
  }
  // 非整数操作数报 TD-F-302：浮点左操作数、文本左/右操作数。
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    ClassDecl* c = b.klass("主窗口");
    std::vector<AstStmt*> body;
    auto bin = [&](BinaryOp op, AstExpr* lhs, AstExpr* rhs) {
      auto* e = b.mk<BinaryExpr>();
      e->op = op;
      e->lhs = lhs;
      e->rhs = rhs;
      return e;
    };
    auto* f = b.mk<FloatLiteral>();
    f->value = 1.5;
    f->is_float = true;
    body.push_back(b.var_decl(
        "a", b.tref("整数"), bin(BinaryOp::Shl, f, b.lit(1))));
    c->members.push_back(
        b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
    cu->classes.push_back(c);
    SemaResult r = run_sema1(b, cu);
    check(!r.ok && has_code(r.diags, "TD-F-302"), "shift_types_float_lhs");
  }
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    ClassDecl* c = b.klass("主窗口");
    std::vector<AstStmt*> body;
    auto bin = [&](BinaryOp op, AstExpr* lhs, AstExpr* rhs) {
      auto* e = b.mk<BinaryExpr>();
      e->op = op;
      e->lhs = lhs;
      e->rhs = rhs;
      return e;
    };
    body.push_back(b.var_decl(
        "a", b.tref("整数"),
        bin(BinaryOp::Shl, b.lit_str("文本"), b.lit(1))));
    c->members.push_back(
        b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
    cu->classes.push_back(c);
    SemaResult r = run_sema1(b, cu);
    check(!r.ok && has_code(r.diags, "TD-F-302"), "shift_types_text_lhs");
  }
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    ClassDecl* c = b.klass("主窗口");
    std::vector<AstStmt*> body;
    auto bin = [&](BinaryOp op, AstExpr* lhs, AstExpr* rhs) {
      auto* e = b.mk<BinaryExpr>();
      e->op = op;
      e->lhs = lhs;
      e->rhs = rhs;
      return e;
    };
    body.push_back(b.var_decl(
        "a", b.tref("整数"),
        bin(BinaryOp::Shr, b.lit(1), b.lit_str("文本"))));
    c->members.push_back(
        b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
    cu->classes.push_back(c);
    SemaResult r = run_sema1(b, cu);
    check(!r.ok && has_code(r.diags, "TD-F-302"), "shift_types_text_rhs");
  }
}

void test_conv_null_to_nullable() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  auto* null_lit = b.mk<NullLiteral>();
  body.push_back(b.var_decl("x", b.tref("文本", true), null_lit));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "conv_null_to_nullable", r.ok ? "" : dump_diags(r.diags));
}

void test_overload_pick() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("窗口");
  c->members.push_back(b.method(
      "设置大小", params_of(b.param("宽", b.tref("整数")))));
  c->members.push_back(b.method(
      "设置大小", params_of(b.param("宽", b.tref("整数")),
                            b.param("高", b.tref("整数")))));
  std::vector<AstStmt*> body;
  body.push_back(b.expr_stmt(
      b.call(nullptr, "设置大小", {b.lit(100), b.lit(200)})));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  MethodDecl* m = method_at(r.unit, 0, 2);
  auto* es = dynamic_cast<ExprStmt*>(body_of(m)->stmts[0]);
  const AstExpr* call_expr = es->expr;
  check(r.ok && expr_callee(call_expr) != nullptr &&
            expr_callee(call_expr)->signature.params.size() == 2,
        "overload_pick_two_args",
        r.ok ? "wrong callee" : dump_diags(r.diags));
}

void test_overload_ambiguity() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("窗口");
  c->members.push_back(b.method(
      "取数", params_of(b.param("x", b.tref("整数"))), b.tref("整数"),
      b.block1(b.ret(b.lit(1)))));
  c->members.push_back(b.method(
      "取数", params_of(b.param("x", b.tref("长整数"))), b.tref("整数"),
      b.block1(b.ret(b.lit(1)))));
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("b", b.tref("字节"), b.lit(1)));
  body.push_back(b.expr_stmt(b.call(nullptr, "取数", {b.ident("b")})));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-301"), "overload_ambiguity_byte");
}

void test_generics_request() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* g = b.klass("集合");
  GenericParam gp;
  gp.name = "T";
  g->generic_params.push_back(gp);
  cu->classes.push_back(g);
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  TypeRef* coll = b.tref("集合");
  coll->generic_args.push_back(b.tref("文本"));
  body.push_back(b.var_decl("c", coll));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  bool ok = r.ok && r.sema->generic_instantiations().size() == 1 &&
            r.sema->generic_instantiations()[0].concrete_name ==
                "示例.集合__文本";
  check(ok, "generics_request_mangle",
        r.ok ? ("requests=" +
                std::to_string(r.sema->generic_instantiations().size()) +
                (r.sema->generic_instantiations().empty()
                     ? ""
                     : " name=" +
                           r.sema->generic_instantiations()[0].concrete_name))
             : dump_diags(r.diags));
}

void test_generics_dedup() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* g = b.klass("集合");
  GenericParam gp;
  gp.name = "T";
  g->generic_params.push_back(gp);
  cu->classes.push_back(g);
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  TypeRef* coll = b.tref("集合");
  coll->generic_args.push_back(b.tref("文本"));
  body.push_back(b.var_decl("a", coll));
  body.push_back(b.var_decl("b", coll));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok && r.sema->generic_instantiations().size() == 1,
        "generics_dedup");
}

void test_property_field_first() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("窗口");
  VarDecl* field_decl = b.var_decl("标题", b.tref("文本"));
  field_decl->is_field = true;
  c->members.push_back(field_decl);
  auto* getter = b.mk<PropertyReadDecl>();
  getter->name = "标题";
  getter->return_type = b.tref("文本");
  getter->body = b.block1(b.ret(b.lit_str("x")));
  c->members.push_back(getter);
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("w", b.tref("窗口")));
  body.push_back(b.ret(b.field(b.ident("w"), "标题")));
  c->members.push_back(
      b.method("读", {}, b.tref("文本"), b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  MethodDecl* m = method_at(r.unit, 0, 2);
  auto* ret_stmt = dynamic_cast<ReturnStmt*>(body_of(m)->stmts[1]);
  const AstExpr* ret = ret_stmt->expr;
  check(r.ok && !is_property_access_expr(ret), "property_field_first",
        r.ok ? "resolved as property" : "sema failed");
}

void test_property_getter_only() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("窗口");
  auto* getter = b.mk<PropertyReadDecl>();
  getter->name = "标题";
  getter->return_type = b.tref("文本");
  getter->body = b.block1(b.ret(b.lit_str("x")));
  c->members.push_back(getter);
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("w", b.tref("窗口")));
  body.push_back(b.ret(b.field(b.ident("w"), "标题")));
  c->members.push_back(
      b.method("读", {}, b.tref("文本"), b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  MethodDecl* m = method_at(r.unit, 0, 1);
  auto* ret_stmt = dynamic_cast<ReturnStmt*>(body_of(m)->stmts[1]);
  const AstExpr* ret = ret_stmt->expr;
  check(r.ok && is_property_access_expr(ret), "property_getter_only",
        r.ok ? "not resolved as property" : "sema failed");
}

void test_default_filling() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("窗口");
  c->members.push_back(b.method(
      "设置大小", params_of(b.param("宽", b.tref("整数")),
                            b.param("高", b.tref("整数"), b.lit(300)))));
  std::vector<AstStmt*> body;
  body.push_back(b.expr_stmt(b.call(nullptr, "设置大小", {b.lit(100)})));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  MethodDecl* m = method_at(r.unit, 0, 1);
  auto* es = dynamic_cast<ExprStmt*>(body_of(m)->stmts[0]);
  const auto* call_expr = dynamic_cast<const CallExpr*>(es->expr);
  // Real AST: filled_args is one AstExpr* per formal parameter; the
  // default-filled slot holds the cloned default literal (300).
  bool ok = false;
  if (r.ok && call_expr != nullptr && call_expr->filled_args.size() == 2) {
    auto* filled = dynamic_cast<IntLiteral*>(call_expr->filled_args[1]);
    ok = filled != nullptr && filled->value == 300;
  }
  check(ok, "default_filling", r.ok ? "not filled" : dump_diags(r.diags));
}

void test_default_hole_no_default() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("窗口");
  c->members.push_back(b.method(
      "设置大小", params_of(b.param("宽", b.tref("整数")),
                            b.param("高", b.tref("整数")))));
  std::vector<AstStmt*> body;
  // nullptr arg = hole parameter (设置大小(100, ,)).
  body.push_back(b.expr_stmt(
      b.call(nullptr, "设置大小", {b.lit(100), nullptr})));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-303"), "default_hole_no_default",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_text_output_static_stdlib() {
  Builder b;
  // stdlib side (stdlib/文本.t shape): package 结绳.安卓, class 文本 with
  // a placeholder static 输出(内容: 文本).
  AstCompilationUnit* cu_lib = b.unit("结绳.安卓");
  ClassDecl* text = b.klass("文本");
  MethodDecl* out = b.method("输出", params_of(b.param("内容", b.tref("文本"))));
  out->annotations.push_back(b.annotation("静态"));
  out->is_placeholder = true;
  text->members.push_back(out);
  cu_lib->classes.push_back(text);
  // User side: import 结绳.安卓, call 文本.输出("你好").
  AstCompilationUnit* cu = b.unit("示例.问候");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.expr_stmt(
      b.call(b.ident("文本"), "输出", {b.lit_str("你好")})));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema(b, {{cu_lib, "文本.t"}, {cu, "主.t"}});
  MethodDecl* m = method_at(cu, 0, 0);
  auto* es = dynamic_cast<ExprStmt*>(body_of(m)->stmts[0]);
  const auto* call_expr = dynamic_cast<const CallExpr*>(es->expr);
  // D-INT-16: the static form must resolve to CallBuiltin td_print even
  // though the callee is the stdlib's declared (placeholder) method, not
  // the builtin stub -- otherwise the greeting .so references an undefined
  // `td_结绳.安卓.文本.输出.输出` (placeholder methods don't enter IR).
  bool ok = r.ok && call_expr != nullptr && call_expr->is_builtin_call &&
            call_expr->builtin_name == "td_print";
  check(ok, "text_output_static_stdlib",
        r.ok ? "not builtin" : dump_diags(r.diags));
}

// W5/W6: 活动权限/广播方法决议为 CallBuiltin（设计 §3.1/§1.2.8）。
// stdlib 活动.t 形态：@虚拟事件 19 个（声明顺序即事件号 1..19，
// 设计 §7.1）+ 六个占位方法。Intent 替身：真实 stdlib 在 Intent.t
// （包 android.content）声明；本夹具只用一个包，借同名空类使意图
// 参数类型可决议。
static AstCompilationUnit* permission_lib_unit(Builder& b) {
  AstCompilationUnit* cu_lib = b.unit("结绳.安卓");
  cu_lib->classes.push_back(b.klass("Intent"));
  ClassDecl* act = b.klass("活动");
  auto virt = [&](const std::string& name, std::vector<Param> params,
                  TypeRef* ret = nullptr) {
    MethodDecl* m = b.method(name, std::move(params), ret);
    m->annotations.push_back(b.annotation("虚拟事件"));
    m->is_placeholder = true;
    act->members.push_back(m);
  };
  virt("创建完毕", {});
  virt("申请权限完毕",
       params_of(b.param("权限名", b.tref("文本")),
                 b.param("已授予", b.tref("逻辑型")),
                 b.param("永久拒绝", b.tref("逻辑型"))));
  virt("获得返回数据",
       params_of(b.param("请求码", b.tref("整数")),
                 b.param("结果码", b.tref("整数")),
                 b.param("数据", b.tref("文本")),
                 b.param("意图", b.tref("Intent"))));
  virt("获得广播",
       params_of(b.param("动作", b.tref("文本")),
                 b.param("意图", b.tref("Intent"))));
  virt("按键按下", params_of(b.param("按键码", b.tref("整数"))));
  virt("按键抬起", params_of(b.param("按键码", b.tref("整数"))));
  virt("触摸按下",
       params_of(b.param("x", b.tref("整数")),
                 b.param("y", b.tref("整数"))));
  virt("触摸移动",
       params_of(b.param("x", b.tref("整数")),
                 b.param("y", b.tref("整数"))));
  virt("触摸抬起",
       params_of(b.param("x", b.tref("整数")),
                 b.param("y", b.tref("整数"))));
  virt("网页加载完毕", params_of(b.param("网址", b.tref("文本"))));
  virt("网页加载失败",
       params_of(b.param("网址", b.tref("文本")),
                 b.param("错误码", b.tref("整数")),
                 b.param("描述", b.tref("文本"))));
  virt("网页加载进度",
       params_of(b.param("网址", b.tref("文本")),
                 b.param("进度", b.tref("整数"))));
  virt("网页脚本弹窗",
       params_of(b.param("网址", b.tref("文本")),
                 b.param("消息", b.tref("文本"))),
       b.tref("逻辑型"));
  virt("语音合成就绪", params_of(b.param("状态", b.tref("整数"))));
  virt("语音朗读开始", params_of(b.param("话语编号", b.tref("文本"))));
  virt("语音朗读完成", params_of(b.param("话语编号", b.tref("文本"))));
  virt("语音朗读失败", params_of(b.param("话语编号", b.tref("文本"))));
  virt("悬浮窗触摸",
       params_of(b.param("动作", b.tref("整数")),
                 b.param("x", b.tref("整数")),
                 b.param("y", b.tref("整数"))));
  // 第 4 阶段 B1-2：19 号事件 语音朗读停止(话语编号: 文本)
  //（S4-B1-N2；stdlib/活动.t 同形，声明顺序接在悬浮窗触摸之后）。
  virt("语音朗读停止", params_of(b.param("话语编号", b.tref("文本"))));
  auto perm_method = [&](const std::string& name) {
    MethodDecl* m = b.method(
        name,
        params_of(b.param(
            (name == "注册广播接收器" || name == "注销广播接收器" ||
             name == "发送广播")
                ? "动作"
                : "权限名",
            b.tref("文本"))),
        b.tref("逻辑型"));
    m->is_placeholder = true;
    act->members.push_back(m);
  };
  perm_method("请求权限");
  perm_method("权限已授予");
  perm_method("应显示权限说明");
  perm_method("注册广播接收器");
  perm_method("注销广播接收器");
  perm_method("发送广播");  // 第 3 件
  MethodDecl* start = b.method(
      "启动活动并等待返回",
      params_of(b.param("意图", b.tref("Intent")),
                b.param("请求码", b.tref("整数"), b.lit(-1))),
      b.tref("逻辑型"));
  start->is_placeholder = true;
  act->members.push_back(start);
  cu_lib->classes.push_back(act);
  return cu_lib;
}

void test_permission_builtins_activity() {
  Builder b;
  AstCompilationUnit* cu_lib = permission_lib_unit(b);
  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  std::vector<AstStmt*> body;
  body.push_back(b.expr_stmt(
      b.call(nullptr, "请求权限", {b.lit_str("android.permission.CAMERA")})));
  body.push_back(b.expr_stmt(
      b.call(nullptr, "权限已授予", {b.lit_str("android.permission.CAMERA")})));
  body.push_back(b.expr_stmt(b.call(
      nullptr, "应显示权限说明", {b.lit_str("android.permission.CAMERA")})));
  body.push_back(b.expr_stmt(b.call(
      nullptr, "注册广播接收器", {b.lit_str("com.example.demo.PING")})));
  body.push_back(b.expr_stmt(
      b.call(nullptr, "请求权限", {b.lit_str("android.permission.CAMERA")})));
  body.push_back(b.expr_stmt(b.call(  // 第 3 件：发送广播
      nullptr, "发送广播", {b.lit_str("com.example.demo.PING")})));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  MethodDecl* m = method_at(cu, 0, 0);
  auto call_at = [&](size_t i) {
    auto* es = dynamic_cast<ExprStmt*>(body_of(m)->stmts[i]);
    return es == nullptr ? nullptr
                         : dynamic_cast<const CallExpr*>(es->expr);
  };
  const CallExpr* c0 = call_at(0);
  const CallExpr* c1 = call_at(1);
  const CallExpr* c2 = call_at(2);
  const CallExpr* c3 = call_at(3);
  const CallExpr* c4 = call_at(4);
  const CallExpr* c5 = call_at(5);
  bool ok = r.ok && c0 != nullptr && c1 != nullptr && c2 != nullptr &&
            c3 != nullptr && c4 != nullptr && c5 != nullptr;
  // 请求权限 -> td_request_permission，事件号 2（申请权限完毕），
  // 请求码按调用点顺序 1、2。
  ok = ok && c0->is_builtin_call &&
       c0->builtin_name == "td_request_permission" &&
       c0->builtin_event_no == 2 && c0->builtin_request_code == 1;
  ok = ok && c4->is_builtin_call &&
       c4->builtin_name == "td_request_permission" &&
       c4->builtin_event_no == 2 && c4->builtin_request_code == 2;
  // 其余三个不带请求码；注册广播接收器带事件号 4（获得广播）。
  ok = ok && c1->is_builtin_call &&
       c1->builtin_name == "td_check_permission" &&
       c1->builtin_request_code == 0;
  ok = ok && c2->is_builtin_call &&
       c2->builtin_name == "td_should_show_rationale" &&
       c2->builtin_request_code == 0;
  ok = ok && c3->is_builtin_call &&
       c3->builtin_name == "td_register_receiver" &&
       c3->builtin_event_no == 4 && c3->builtin_request_code == 0;
  // 第 3 件：发送广播 -> td_broadcast_send，无事件号、无请求码。
  ok = ok && c5->is_builtin_call &&
       c5->builtin_name == "td_broadcast_send" &&
       c5->builtin_event_no == 0 && c5->builtin_request_code == 0;
  check(ok, "permission_builtins_activity",
        r.ok ? "builtin resolution wrong" : dump_diags(r.diags));
}

// W5: 接收者不是活动时不决议为内置（设计 §1.2.8）：普通类上没有这
// 四个方法，调用报 TD-F-301。
void test_permission_builtins_non_activity() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例.演示");
  ClassDecl* c = b.klass("工具");
  std::vector<AstStmt*> body;
  body.push_back(b.expr_stmt(
      b.call(nullptr, "请求权限", {b.lit_str("android.permission.CAMERA")})));
  c->members.push_back(
      b.method("执行", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-301"),
        "permission_builtins_non_activity",
        r.ok ? "no error" : dump_diags(r.diags));
}

// 第 3 段 W6：19 个事件的事件号与运行时 TdActivityEvent 常量对照
// （设计 §7.1 顺序，1..19；事件号 = 声明顺序，见 Sema
// event_number_in_chain）。
void test_w6_event_numbers() {
  Builder b;
  AstCompilationUnit* cu_lib = permission_lib_unit(b);
  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  c->members.push_back(b.method("创建完毕", {}, nullptr, b.block({})));
  cu->classes.push_back(c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  bool ok = r.ok;
  const SymbolTable& table = r.sema->symbol_table();
  const Symbol* act = table.lookup_class("结绳.安卓.活动");
  ok = ok && act != nullptr;
  static const std::pair<const char*, int> kEvents[] = {
      {"创建完毕", 1},     {"申请权限完毕", 2}, {"获得返回数据", 3},
      {"获得广播", 4},     {"按键按下", 5},     {"按键抬起", 6},
      {"触摸按下", 7},     {"触摸移动", 8},     {"触摸抬起", 9},
      {"网页加载完毕", 10}, {"网页加载失败", 11}, {"网页加载进度", 12},
      {"网页脚本弹窗", 13}, {"语音合成就绪", 14}, {"语音朗读开始", 15},
      {"语音朗读完成", 16}, {"语音朗读失败", 17}, {"悬浮窗触摸", 18},
      {"语音朗读停止", 19},
  };
  for (const auto& kv : kEvents) {
    if (!ok) break;
    int no = table.event_number_in_chain(act, kv.first);
    if (no != kv.second) {
      ok = false;
      break;
    }
  }
  // 派生类的事件号沿基链查找：主窗口继承活动，获得返回数据仍为 3。
  if (ok) {
    const Symbol* win = table.lookup_class("示例.演示.主窗口");
    ok = win != nullptr &&
         table.event_number_in_chain(win, "获得返回数据") == 3 &&
         table.event_number_in_chain(win, "悬浮窗触摸") == 18 &&
         table.event_number_in_chain(win, "语音朗读停止") == 19;
  }
  check(ok, "w6_event_numbers",
        r.ok ? "event number mismatch" : dump_diags(r.diags));
}

// 第 3 段 W6：启动活动并等待返回决议 + 请求码分配（设计 §7.2）：
// 省略（默认 -1）按调用点顺序分配 1、2；显式码原样采用（含边界
// 0 与 65535）；注销广播接收器决议且不带事件号/请求码。
void test_start_activity_for_result_builtins() {
  Builder b;
  AstCompilationUnit* cu_lib = permission_lib_unit(b);
  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  std::vector<AstStmt*> body;
  body.push_back(b.expr_stmt(
      b.call(nullptr, "启动活动并等待返回", {b.ident("意图")})));
  body.push_back(b.expr_stmt(
      b.call(nullptr, "启动活动并等待返回", {b.ident("意图")})));
  body.push_back(b.expr_stmt(b.call(nullptr, "启动活动并等待返回",
                                    {b.ident("意图"), b.lit(7)})));
  body.push_back(b.expr_stmt(b.call(nullptr, "启动活动并等待返回",
                                    {b.ident("意图"), b.lit(65535)})));
  body.push_back(b.expr_stmt(b.call(nullptr, "启动活动并等待返回",
                                    {b.ident("意图"), b.lit(0)})));
  body.push_back(b.expr_stmt(b.call(
      nullptr, "注销广播接收器", {b.lit_str("com.example.demo.PING")})));
  c->members.push_back(b.method(
      "执行", params_of(b.param("意图", b.tref("Intent"))), nullptr,
      b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  MethodDecl* m = method_at(cu, 0, 0);
  auto call_at = [&](size_t i) {
    auto* es = dynamic_cast<ExprStmt*>(body_of(m)->stmts[i]);
    return es == nullptr ? nullptr
                         : dynamic_cast<const CallExpr*>(es->expr);
  };
  const CallExpr* c0 = call_at(0);
  const CallExpr* c1 = call_at(1);
  const CallExpr* c2 = call_at(2);
  const CallExpr* c3 = call_at(3);
  const CallExpr* c4 = call_at(4);
  const CallExpr* c5 = call_at(5);
  bool ok = r.ok && c0 != nullptr && c1 != nullptr && c2 != nullptr &&
            c3 != nullptr && c4 != nullptr && c5 != nullptr;
  // 两次省略：按调用点分配 1、2；事件号 3（获得返回数据）。
  // 请求码实参已由 builtin_request_code 承载并从 filled_args 弹出，
  // 只剩意图一个实参。
  for (const CallExpr* cc : {c0, c1, c2, c3, c4}) {
    ok = ok && cc->is_builtin_call &&
         cc->builtin_name == "td_start_activity_for_result" &&
         cc->builtin_event_no == 3 && cc->filled_args.size() == 1;
  }
  ok = ok && c0->builtin_request_code == 1;
  ok = ok && c1->builtin_request_code == 2;
  ok = ok && c2->builtin_request_code == 7;
  ok = ok && c3->builtin_request_code == 65535;
  ok = ok && c4->builtin_request_code == 0;
  ok = ok && c5->is_builtin_call &&
       c5->builtin_name == "td_unregister_receiver_action" &&
       c5->builtin_event_no == 0 && c5->builtin_request_code == 0;
  check(ok, "start_activity_for_result_builtins",
        r.ok ? "builtin resolution wrong" : dump_diags(r.diags));
}

// 第 3 段 W6：启动活动并等待返回的请求码越界/非字面量报 TD-F-516。
void test_start_activity_for_result_bad_codes() {
  auto run_case = [](const std::string& name, AstExpr* code_arg,
                     const std::string& tag) {
    Builder b;
    AstCompilationUnit* cu_lib = permission_lib_unit(b);
    AstCompilationUnit* cu = b.unit("示例.演示");
    auto* imp = b.mk<ImportDecl>();
    imp->target = "结绳.安卓";
    imp->is_symbol = false;
    cu->imports.push_back(imp);
    ClassDecl* c = b.klass("主窗口");
    c->base = b.tref("活动");
    std::vector<Param> params;
    params.push_back(b.param("意图", b.tref("Intent")));
    if (name == "变量") params.push_back(b.param("码", b.tref("整数")));
    std::vector<AstStmt*> body;
    body.push_back(b.expr_stmt(b.call(nullptr, "启动活动并等待返回",
                                      {b.ident("意图"), code_arg})));
    c->members.push_back(b.method("执行", std::move(params), nullptr,
                                  b.block(std::move(body))));
    cu->classes.push_back(c);
    SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
    check(!r.ok && has_code(r.diags, "TD-F-516"), tag,
          r.ok ? "no error" : dump_diags(r.diags));
  };
  {
    Builder b;
    run_case("越界", b.lit(65536), "start_activity_code_65536");
  }
  {
    Builder b;
    run_case("负值", b.lit(-2), "start_activity_code_minus2");
  }
  {
    Builder b;
    run_case("变量", b.ident("码"), "start_activity_code_variable");
  }
}

// 第 3 段 W6：#网页脚本弹窗 事件块（返回 逻辑型）：带返回通过；
  // 缺返回报 TD-F-308（与方法同码；运行时读处理块返回值作 JsResult
  // 是否 confirm 的判定，缺返回会读到未定义值）。
void test_w6_js_alert_event_block() {
  auto build = [](bool with_return) {
    Builder b;
    AstCompilationUnit* cu_lib = permission_lib_unit(b);
    AstCompilationUnit* cu = b.unit("示例.演示");
    auto* imp = b.mk<ImportDecl>();
    imp->target = "结绳.安卓";
    imp->is_symbol = false;
    cu->imports.push_back(imp);
    ClassDecl* c = b.klass("主窗口");
    c->base = b.tref("活动");
    auto* eb = b.mk<EventBlockDecl>();
    eb->target = b.this_expr();
    eb->event_name = "网页脚本弹窗";
    eb->params = params_of(b.param("网址", b.tref("文本")),
                           b.param("消息", b.tref("文本")));
    eb->return_type = b.tref("逻辑型");
    std::vector<AstStmt*> ebody;
    if (with_return) {
      auto* t = b.mk<BoolLiteral>();
      t->value = true;
      ebody.push_back(b.ret(t));
    }
    eb->body = b.block(std::move(ebody));
    c->members.push_back(eb);
    cu->classes.push_back(c);
    return run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  };
  SemaResult ok_r = build(true);
  check(ok_r.ok, "w6_js_alert_event_block_ok",
        ok_r.ok ? "" : dump_diags(ok_r.diags));
  SemaResult bad_r = build(false);
  check(!bad_r.ok && has_code(bad_r.diags, "TD-F-308"),
        "w6_js_alert_event_block_missing_return",
        bad_r.ok ? "no error" : dump_diags(bad_r.diags));
}

// 第 3 段 W6：接收者不是活动时，启动活动并等待返回与注销广播接收器
// 均不决议为内置（普通类上没有这两个方法，报 TD-F-301）。
void test_w6_start_activity_non_activity() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例.演示");
  ClassDecl* c = b.klass("工具");
  std::vector<AstStmt*> body;
  body.push_back(b.expr_stmt(
      b.call(nullptr, "启动活动并等待返回", {b.ident("意图")})));
  body.push_back(b.expr_stmt(b.call(
      nullptr, "注销广播接收器", {b.lit_str("com.example.demo.PING")})));
  c->members.push_back(
      b.method("执行", params_of(b.param("意图", b.tref("文本"))), nullptr,
               b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-301"),
        "w6_start_activity_non_activity",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_language_en() {
  Diagnostics diags;
  LanguageInputs in;
  auto d = decide_language("// tiedirect:language=en\n", "主.t", in, diags);
  check(!d.has_value() && has_code(diags, "TD-F-505"), "language_en_rejected");
}

void test_language_unknown() {
  Diagnostics diags;
  LanguageInputs in;
  in.cli.language = "jp";
  auto d = decide_language("", "主.t", in, diags);
  check(!d.has_value() && has_code(diags, "TD-F-502"), "language_unknown_jp");
}

void test_language_cli_wins() {
  Diagnostics diags;
  LanguageInputs in;
  in.cli.language = "zh";
  auto d = decide_language("// tiedirect:language=zh\n", "主.t", in, diags);
  check(d.has_value() && d->mode == LanguageMode::Zh && d->source == "cli",
        "language_cli_wins");
}

void test_manifest_permission() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->annotations.push_back(b.annotation(
      "附加权限", {b.string_arg("android.permission.CAMERA")}));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok && r.sema->manifest_decl().has_permission(
                    "android.permission.CAMERA"),
        "manifest_permission_collected");
}

void test_manifest_bad_permission() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->annotations.push_back(
      b.annotation("附加权限", {b.string_arg("9bad..name")}));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "MFT-301"), "manifest_bad_permission");
}

void test_manifest_capability_needs_permission() {
  Diagnostics diags;
  ManifestDecl decl;
  ManifestCollector collector(decl, diags);
  SourceRange range;
  collector.add_capability("通知", range, "");
  bool ok = collector.validate();
  check(!ok && has_code(diags, "MFT-321"),
        "manifest_capability_needs_permission");
  Diagnostics diags2;
  ManifestDecl decl2;
  ManifestCollector collector2(decl2, diags2);
  decl2.add_permission("android.permission.POST_NOTIFICATIONS");
  collector2.add_capability("通知", range, "");
  check(collector2.validate(), "manifest_capability_with_permission");
}

// D-INT-72: @附加能力("语音合成") 经收集器进 decl.capabilities；
// TTS 不需权限，validate() 通过（能力本身不带权限时不报 MFT-321）。
void test_manifest_capability_collected() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("语音演示");
  c->annotations.push_back(
      b.annotation("附加能力", {b.string_arg("语音合成")}));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok && r.sema->manifest_decl().has_capability("语音合成"),
        "manifest_capability_collected");
}

void test_manifest_capability_no_arg() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("语音演示");
  c->annotations.push_back(b.annotation("附加能力", {}));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "MFT-301"),
        "manifest_capability_no_arg");
}

void test_code_unresolved_ref() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  auto* code_stmt = b.mk<CodeStmt>();
  code_stmt->form = CodeForm::CallExpr;
  code_stmt->fragment.text = "#不存在.方法()";
  CodeRef ref;
  ref.kind = CodeRefKind::Name;
  ref.text = "不存在";
  code_stmt->fragment.refs.push_back(ref);
  std::vector<AstStmt*> body;
  body.push_back(code_stmt);
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-301"), "code_unresolved_ref",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_event_unsubscribed() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("按钮");
  auto* ev = b.mk<DefineEventDecl>();
  ev->name = "点击";
  c->members.push_back(ev);
  auto* eb = b.mk<EventBlockDecl>();
  eb->target = b.this_expr();
  eb->event_name = "点击";
  eb->body = b.block({});
  c->members.push_back(eb);
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-311"), "event_unsubscribed",
        r.ok ? "no error" : r.diags.first_error().code);
}

void test_event_block_in_method_body() {
  // Stage 2 (S2-N25): an event block inside a method body is a
  // compile-time error TD-F-312, with a "move it to the class body"
  // hint — it used to be silently dropped by HIR.
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("按钮");
  auto* ev = b.mk<DefineEventDecl>();
  ev->name = "点击";
  c->members.push_back(ev);
  auto* eb = b.mk<EventBlockDecl>();
  eb->target = b.this_expr();
  eb->event_name = "点击";
  eb->body = b.block({});
  std::vector<AstStmt*> body;
  body.push_back(eb);
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  bool has_hint = false;
  for (const Diagnostic& d : r.diags.all()) {
    if (d.code == "TD-F-312" &&
        d.message.find("移到类体") != std::string::npos) {
      has_hint = true;
    }
  }
  check(!r.ok && has_code(r.diags, "TD-F-312") && has_hint,
        "event_block_in_method_body",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_await_outside_async() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(b.method("取数", {}, b.tref("整数"),
                                b.block1(b.ret(b.lit(1)))));
  std::vector<AstStmt*> body;
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = b.call(b.this_expr(), "取数");
  body.push_back(b.var_decl("x", b.tref("整数"), await_expr));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-304"), "await_outside_async");
}

void test_async_return_value() {
  // C2：TD-F-306“异步方法返回值”用点退役——`返回 值` 放行（值须为 T）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  MethodDecl* m = b.method("取数", {}, b.tref("整数"),
                           b.block1(b.ret(b.lit(1))));
  m->annotations.push_back(b.annotation("异步方法"));
  c->members.push_back(m);
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok && !has_code(r.diags, "TD-F-306"), "async_return_value",
        r.ok ? "" : dump_diags(r.diags));
}

void test_async_return_type_declared() {
  // C1：TD-F-305 退役——异步方法可声明返回类型；`: 空` 即 T = `空`。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  MethodDecl* m = b.method("取标题", {}, b.tref("空"), b.block({}));
  m->annotations.push_back(b.annotation("异步方法"));
  c->members.push_back(m);
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "async_return_type_declared",
        r.ok ? "" : dump_diags(r.diags));
}

void test_async_return_type_int_no_td_f_305() {
  // C1：声明非空返回类型也不再报 TD-F-305；C2：`返回 值` 放行，
  // 也不再报 TD-F-306。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  MethodDecl* m = b.method("取标题", {}, b.tref("文本"),
                           b.block1(b.ret(b.lit_str("标题"))));
  m->annotations.push_back(b.annotation("异步方法"));
  c->members.push_back(m);
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok && !has_code(r.diags, "TD-F-305") &&
            !has_code(r.diags, "TD-F-306"),
        "async_return_type_int_no_td_f_305", dump_diags(r.diags));
}

// --- 第 4 阶段 C2：等待 / 返回 / 失败 ------------------------------------

// `任务<T>` 的 TypeRef 形态（Builder 用）。
TypeRef* task_tref(Builder& b, const std::string& elem) {
  TypeRef* t = b.tref("任务");
  t->generic_args.push_back(b.tref(elem));
  return t;
}

FailStmt* fail_stmt(Builder& b, AstExpr* code, AstExpr* message) {
  auto* s = b.mk<FailStmt>();
  s->code = code;
  s->message = message;
  return s;
}

// `-N` 一元表达式（`失败(-1, ...)` 的错误码形态）。
UnaryExpr* neg_lit(Builder& b, int64_t v) {
  auto* u = b.mk<UnaryExpr>();
  u->op = "-";
  u->operand = b.lit(v);
  return u;
}

MethodDecl* async_method(Builder& b, const std::string& name,
                         TypeRef* ret_type, AstStmt* body) {
  MethodDecl* m = b.method(name, {}, ret_type, body);
  m->annotations.push_back(b.annotation("异步方法"));
  return m;
}

void test_await_task_variable_ok() {
  // C2 正向：`等待 任务变量` 编过；`等待` 产出 T（赋给 文本 变量）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("t", task_tref(b, "文本")));
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = b.ident("t");
  body.push_back(b.var_decl("x", b.tref("文本"), await_expr));
  c->members.push_back(
      async_method(b, "取标题", b.tref("空"), b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "await_task_variable_ok", r.ok ? "" : dump_diags(r.diags));
}

void test_await_task_field_ok() {
  // C2 正向：`等待 字段任务` 编过。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  VarDecl* field_decl = b.var_decl("远程任务", task_tref(b, "文本"));
  field_decl->is_field = true;
  c->members.push_back(field_decl);
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = b.field(b.this_expr(), "远程任务");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("x", b.tref("文本"), await_expr));
  c->members.push_back(
      async_method(b, "取标题", b.tref("空"), b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "await_task_field_ok", r.ok ? "" : dump_diags(r.diags));
}

void test_await_int_reports_518() {
  // C2 负向：`等待 整数` 报 TD-F-518。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = b.lit(1);
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("x", b.tref("整数"), await_expr));
  c->members.push_back(
      async_method(b, "取数", b.tref("空"), b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-518"), "await_int_reports_518",
        dump_diags(r.diags));
}

void test_await_async_call_reports_518() {
  // C4 改向（原 C2 边界）：异步方法调用在调用点返回 `任务<T>`（设计
  // 稿 §4.2，热启动——任务对象在调用点创建），`等待 异步调用()` 的
  // 操作数类型即 `任务<T>`，不再报 TD-F-518，编过。测试名保留 C2
  // 锁定名（改向不断链），含义已反转：现为正向断言。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(async_method(b, "取数", b.tref("整数"),
                                    b.block1(b.ret(b.lit(1)))));
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = b.call(b.this_expr(), "取数");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("x", b.tref("整数"), await_expr));
  c->members.push_back(
      async_method(b, "用数", b.tref("空"), b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "await_async_call_reports_518", dump_diags(r.diags));
}

void test_async_missing_return_519() {
  // C2 负向：T≠`空` 且可能走完无 `返回` 报 TD-F-519（不是 TD-F-308）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(
      async_method(b, "取数", b.tref("整数"), b.block({})));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-519") &&
            !has_code(r.diags, "TD-F-308"),
        "async_missing_return_519", dump_diags(r.diags));
}

void test_async_void_no_return_ok() {
  // C2 正向：T = `空` 时无 `返回` 不报错。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(async_method(b, "流程", b.tref("空"), b.block({})));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "async_void_no_return_ok", r.ok ? "" : dump_diags(r.diags));
}

void test_async_return_wrong_type_302() {
  // C2 偏离（见回报）：设计稿 §4.4/§11 写“值类型不符复用 TD-F-308”，
  // 但普通方法的同路检查（check_assignable）对值类型不符报的是
  // TD-F-302，TD-F-308 在本仓只覆盖无值/无类型/缺返回三类结构
  // 错误；异步 `返回` 沿用普通方法同路，故此处为 TD-F-302。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(async_method(b, "取数", b.tref("整数"),
                                    b.block1(b.ret(b.lit_str("x")))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-302"),
        "async_return_wrong_type_302", dump_diags(r.diags));
}

void test_async_return_no_value_308() {
  // C2：无值 `返回` 只许 T = `空`；T≠`空` 时报 TD-F-308。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(async_method(b, "取数", b.tref("整数"),
                                    b.block1(b.ret())));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-308"),
        "async_return_no_value_308", dump_diags(r.diags));
}

void test_fail_outside_async_520() {
  // C2 负向：非异步方法内 `失败` 报 TD-F-520。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(b.method(
      "流程", {}, nullptr,
      b.block1(fail_stmt(b, b.lit(1), b.lit_str("x")))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-520"), "fail_outside_async_520",
        dump_diags(r.diags));
}

void test_fail_negative_code_520() {
  // C2 负向：错误码 < 0 报 TD-F-520（-1 为一元负号形态）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(async_method(
      b, "流程", b.tref("空"),
      b.block1(fail_stmt(b, neg_lit(b, 1), b.lit_str("x")))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-520"), "fail_negative_code_520",
        dump_diags(r.diags));
}

void test_fail_in_async_ok() {
  // C2 正向：异步方法内 `失败(42, "演示错误")` 编过。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(async_method(
      b, "流程", b.tref("空"),
      b.block1(fail_stmt(b, b.lit(42), b.lit_str("演示错误")))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "fail_in_async_ok", r.ok ? "" : dump_diags(r.diags));
}

void test_fail_wrong_code_type_302() {
  // C2：`失败` 的错误码类型不符复用 TD-F-302。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(async_method(
      b, "流程", b.tref("空"),
      b.block1(fail_stmt(b, b.lit_str("x"), b.lit_str("y")))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-302"),
        "fail_wrong_code_type_302", dump_diags(r.diags));
}

void test_fail_only_body_no_519() {
  // C2：`失败` 与 `返回` 同为终结形态——体只有 `失败` 时不报 TD-F-519。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(async_method(
      b, "取数", b.tref("整数"),
      b.block1(fail_stmt(b, b.lit(1), b.lit_str("x")))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "fail_only_body_no_519", r.ok ? "" : dump_diags(r.diags));
}

// --- 第 4 阶段 C3：任务<T> / 任务组 标准库 -------------------------------

// stdlib/任务.t 的测试版声明（sema 单元测试不加载 stdlib，故在测试 CU
// 内复述一份：泛型类 任务<T> + 任务组，方法均为占位形态）。
ClassDecl* task_class_decl(Builder& b) {
  ClassDecl* t = b.klass("任务");
  GenericParam gp;
  gp.name = "T";
  t->generic_params.push_back(gp);
  auto add = [&](const std::string& name, std::vector<Param> params,
                 TypeRef* ret) {
    MethodDecl* m = b.method(name, std::move(params), ret, nullptr);
    m->is_placeholder = true;
    t->members.push_back(m);
  };
  add("取消", {}, b.tref("逻辑型"));
  add("是否完成", {}, b.tref("逻辑型"));
  add("是否成功", {}, b.tref("逻辑型"));
  add("是否取消", {}, b.tref("逻辑型"));
  add("错误码", {}, b.tref("整数"));
  add("错误信息", {}, b.tref("文本"));
  return t;
}

ClassDecl* task_group_class_decl(Builder& b) {
  ClassDecl* g = b.klass("任务组");
  auto add = [&](const std::string& name, std::vector<Param> params,
                 TypeRef* ret) {
    MethodDecl* m = b.method(name, std::move(params), ret, nullptr);
    m->is_placeholder = true;
    g->members.push_back(m);
  };
  add("启动", params_of(b.param("调用", b.tref("对象"))), b.tref("空"));
  add("全部完成", {}, task_tref(b, "空"));
  add("取消全部", {}, b.tref("空"));
  return g;
}

CreateExpr* create_expr(Builder& b, TypeRef* type) {
  auto* e = b.mk<CreateExpr>();
  e->type = type;
  return e;
}

void test_task_monomorphize_request() {
  // C3 正向：任务<文本> 与 任务<整数> 各单态化一个具体类（名确定性、
  // 无随机名）；同一 T 去重（两个 任务<文本> 只记一次）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(task_class_decl(b));
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("a", task_tref(b, "文本")));
  body.push_back(b.var_decl("a2", task_tref(b, "文本")));
  body.push_back(b.var_decl("n", task_tref(b, "整数")));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  std::string names;
  if (r.sema != nullptr)
    for (const auto& req : r.sema->generic_instantiations())
      names += (names.empty() ? "" : ",") + req.concrete_name;
  check(r.ok && r.sema->generic_instantiations().size() == 2 &&
            names == "示例.任务__文本,示例.任务__整数",
        "task_monomorphize_request",
        r.ok ? ("requests=" + names) : dump_diags(r.diags));
}

void test_task_void_and_nullable() {
  // C3 正向：T 省略返回类型即 空（写作 任务<空>）；可空形态 任务<T>?
  // 沿用既有可空包装。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(task_class_decl(b));
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("a", task_tref(b, "空")));
  TypeRef* nullable_task = task_tref(b, "文本");
  nullable_task->nullable = true;
  body.push_back(b.var_decl("n", nullable_task));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  std::string names;
  if (r.sema != nullptr)
    for (const auto& req : r.sema->generic_instantiations())
      names += (names.empty() ? "" : ",") + req.concrete_name;
  check(r.ok && r.sema->generic_instantiations().size() == 2 &&
            names == "示例.任务__空,示例.任务__文本",
        "task_void_and_nullable",
        r.ok ? ("requests=" + names) : dump_diags(r.diags));
}

void test_task_api_members_ok() {
  // C3 正向：任务<T> 的 API 成员决议正确（取消/是否完成/是否成功/
  // 是否取消/错误码/错误信息）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(task_class_decl(b));
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("t", task_tref(b, "文本")));
  auto* cancel_call = b.call(b.ident("t"), "取消");
  body.push_back(b.var_decl("ok", b.tref("逻辑型"), cancel_call));
  auto* done_read = b.field(b.ident("t"), "是否完成");
  body.push_back(b.var_decl("d", b.tref("逻辑型"), done_read));
  auto* success_read = b.field(b.ident("t"), "是否成功");
  body.push_back(b.var_decl("s", b.tref("逻辑型"), success_read));
  auto* cancelled_read = b.field(b.ident("t"), "是否取消");
  body.push_back(b.var_decl("x", b.tref("逻辑型"), cancelled_read));
  auto* code_read = b.field(b.ident("t"), "错误码");
  body.push_back(b.var_decl("e", b.tref("整数"), code_read));
  auto* msg_read = b.field(b.ident("t"), "错误信息");
  body.push_back(b.var_decl("m", b.tref("文本"), msg_read));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "task_api_members_ok", r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(expr_type(cancel_call) != nullptr &&
            expr_type(cancel_call)->to_string() == "逻辑型",
        "task_api_cancel_type", "not 逻辑型");
  check(is_property_access_expr(done_read), "task_api_done_is_property",
        "是否完成 not resolved as property");
  check(expr_type(code_read) != nullptr &&
            expr_type(code_read)->to_string() == "整数",
        "task_api_code_type", "not 整数");
  check(expr_type(msg_read) != nullptr &&
            expr_type(msg_read)->to_string() == "文本",
        "task_api_msg_type", "not 文本");
}

void test_task_create_reports_521() {
  // C3 负向：用户直接 创建 任务<文本>() 报 TD-F-521。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(task_class_decl(b));
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("t", task_tref(b, "文本"),
                            create_expr(b, task_tref(b, "文本"))));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-521"), "task_create_reports_521",
        dump_diags(r.diags));
}

void test_task_group_create_and_cancel_all_ok() {
  // C3 正向：创建 任务组() 与 组.取消全部() 编过。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(task_group_class_decl(b));
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("tg", b.tref("任务组"),
                            create_expr(b, b.tref("任务组"))));
  body.push_back(b.expr_stmt(b.call(b.ident("tg"), "取消全部")));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "task_group_create_and_cancel_all_ok",
        r.ok ? "" : dump_diags(r.diags));
}

void test_task_group_start_async_ok() {
  // C3 正向：组.启动(异步方法调用) 编过。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(task_group_class_decl(b));
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(async_method(b, "取数", b.tref("整数"),
                                    b.block1(b.ret(b.lit(1)))));
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("tg", b.tref("任务组"),
                            create_expr(b, b.tref("任务组"))));
  body.push_back(b.expr_stmt(
      b.call(b.ident("tg"), "启动", {b.call(nullptr, "取数")})));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "task_group_start_async_ok", r.ok ? "" : dump_diags(r.diags));
}

void test_task_group_start_task_variable_reports_521() {
  // C3 负向：组.启动(任务变量) 报 TD-F-521（不许事后加入已存在的任务）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(task_class_decl(b));
  cu->classes.push_back(task_group_class_decl(b));
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("t", task_tref(b, "文本")));
  body.push_back(b.var_decl("tg", b.tref("任务组"),
                            create_expr(b, b.tref("任务组"))));
  body.push_back(
      b.expr_stmt(b.call(b.ident("tg"), "启动", {b.ident("t")})));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-521"),
        "task_group_start_task_variable_reports_521", dump_diags(r.diags));
}

void test_task_group_start_sync_call_reports_521() {
  // C3 负向：组.启动(普通方法调用) 报 TD-F-521。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(task_group_class_decl(b));
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(
      b.method("取数", {}, b.tref("整数"), b.block1(b.ret(b.lit(1)))));
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("tg", b.tref("任务组"),
                            create_expr(b, b.tref("任务组"))));
  body.push_back(b.expr_stmt(
      b.call(b.ident("tg"), "启动", {b.call(nullptr, "取数")})));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-521"),
        "task_group_start_sync_call_reports_521", dump_diags(r.diags));
}

void test_task_group_start_no_arg_reports_301() {
  // C3 边界：组.启动() 无实参时落回普通流程，报 TD-F-301（无匹配重载）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(task_group_class_decl(b));
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("tg", b.tref("任务组"),
                            create_expr(b, b.tref("任务组"))));
  body.push_back(b.expr_stmt(b.call(b.ident("tg"), "启动")));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-301"),
        "task_group_start_no_arg_reports_301", dump_diags(r.diags));
}

void test_task_group_await_all_ok() {
  // C3 正向：等待 组.全部完成() 编过（全部完成() 返回 任务<空>）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(task_group_class_decl(b));
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("tg", b.tref("任务组"),
                            create_expr(b, b.tref("任务组"))));
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = b.call(b.ident("tg"), "全部完成");
  body.push_back(b.expr_stmt(await_expr));
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "task_group_await_all_ok", r.ok ? "" : dump_diags(r.diags));
}

void test_task_member_without_decl_reports_301() {
  // C3 边界：未声明 任务 类时（无 stdlib 的旧用例，如 C2 的测试），
  // 任务<文本> 类型仍可解析，但成员决议无处可查，报 TD-F-301
  // （不崩溃、不误报 TD-F-521）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("t", task_tref(b, "文本")));
  body.push_back(b.var_decl("ok", b.tref("逻辑型"),
                            b.call(b.ident("t"), "取消")));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-301") &&
            !has_code(r.diags, "TD-F-521"),
        "task_member_without_decl_reports_301", dump_diags(r.diags));
}

// --- 第 4 阶段 C9：权限任务形态 + 普通方法重载（S4-N10 / S4-C5 (a)）---
//
// permission_lib_unit 的活动类只含事件形态 请求权限(权限名): 逻辑型；
// 本夹具补任务形态重载 请求权限(权限名): 任务<权限结果>、结果类
// 权限结果（两逻辑型字段，声明顺序即布局顺序，见 D-69）与泛型类
// 任务<T>（task_class_decl），供重载决议测试用。
AstCompilationUnit* permission_task_lib_unit(Builder& b) {
  AstCompilationUnit* cu_lib = permission_lib_unit(b);
  ClassDecl* result = b.klass("权限结果");
  result->members.push_back(b.var_decl("已授予", b.tref("逻辑型")));
  result->members.push_back(b.var_decl("永久拒绝", b.tref("逻辑型")));
  cu_lib->classes.push_back(result);
  cu_lib->classes.push_back(task_class_decl(b));
  for (ClassDecl* cls : cu_lib->classes) {
    if (cls->name != "活动") continue;
    MethodDecl* m = b.method("请求权限",
                             params_of(b.param("权限名", b.tref("文本"))),
                             task_tref(b, "权限结果"));
    m->is_placeholder = true;
    cls->members.push_back(m);
  }
  return cu_lib;
}

// 权限任务夹具的演示类（主窗口 : 活动，导入 结绳.安卓）。
ClassDecl* permission_task_demo_class(Builder& b) {
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  return c;
}

AstCompilationUnit* permission_task_demo_unit(Builder& b, ClassDecl* c) {
  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  cu->classes.push_back(c);
  return cu;
}

void test_permission_task_await_ok() {
  // C9 正向：`等待 请求权限(...)` 取任务形态（td_request_permission_task，
  // 事件号 2、请求码 1），产出 权限结果，两字段读为逻辑型。
  Builder b;
  AstCompilationUnit* cu_lib = permission_task_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* req = b.call(nullptr, "请求权限",
                     {b.lit_str("android.permission.CAMERA")});
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = req;
  body.push_back(b.var_decl("许可", b.tref("权限结果"), await_expr));
  auto* granted_read = b.field(b.ident("许可"), "已授予");
  body.push_back(b.var_decl("g", b.tref("逻辑型"), granted_read));
  auto* permanent_read = b.field(b.ident("许可"), "永久拒绝");
  body.push_back(b.var_decl("p", b.tref("逻辑型"), permanent_read));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "permission_task_await_ok", r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(req->is_builtin_call &&
            req->builtin_name == "td_request_permission_task" &&
            req->builtin_event_no == 2 && req->builtin_request_code == 1,
        "permission_task_await_builtin", "not task builtin");
  check(expr_type(await_expr) != nullptr &&
            expr_type(await_expr)->to_string() == "结绳.安卓.权限结果",
        "permission_task_await_type", "await did not produce 权限结果");
  check(expr_type(granted_read) != nullptr &&
            expr_type(granted_read)->to_string() == "逻辑型",
        "permission_task_granted_type", "已授予 not 逻辑型");
  check(expr_type(permanent_read) != nullptr &&
            expr_type(permanent_read)->to_string() == "逻辑型",
        "permission_task_permanent_type", "永久拒绝 not 逻辑型");
  // 布局钉：权限结果 的字段须恰为 [已授予, 永久拒绝]（声明顺序即
  // 运行时布局顺序，见 D-69；改顺序须同步改运行时常量）。
  std::vector<const Symbol*> found =
      r.sema->symbol_table().lookup_class_by_short_name("权限结果");
  bool shape = found.size() == 1 && found[0]->members.size() == 2 &&
               found[0]->members[0]->name == "已授予" &&
               found[0]->members[1]->name == "永久拒绝";
  check(shape, "permission_result_field_shape", "field order changed");
}

void test_permission_task_bool_var_ok() {
  // C9 正向：逻辑型变量初值取事件形态（td_request_permission）。
  Builder b;
  AstCompilationUnit* cu_lib = permission_task_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* req = b.call(nullptr, "请求权限",
                     {b.lit_str("android.permission.CAMERA")});
  body.push_back(b.var_decl("已发", b.tref("逻辑型"), req));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "permission_task_bool_var_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(req->is_builtin_call &&
            req->builtin_name == "td_request_permission" &&
            req->builtin_event_no == 2 && req->builtin_request_code == 1,
        "permission_task_bool_var_builtin", "not event builtin");
}

void test_permission_task_typed_var_ok() {
  // C9 正向：任务<权限结果> 变量初值取任务形态；存下任务再 `等待` 它
  // 产出 权限结果（先存后等形态）。
  Builder b;
  AstCompilationUnit* cu_lib = permission_task_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* req = b.call(nullptr, "请求权限",
                     {b.lit_str("android.permission.CAMERA")});
  body.push_back(
      b.var_decl("任务", task_tref(b, "权限结果"), req));
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = b.ident("任务");
  body.push_back(b.var_decl("许可", b.tref("权限结果"), await_expr));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "permission_task_typed_var_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(req->is_builtin_call &&
            req->builtin_name == "td_request_permission_task",
        "permission_task_typed_var_builtin", "not task builtin");
  check(expr_type(await_expr) != nullptr &&
            expr_type(await_expr)->to_string() == "结绳.安卓.权限结果",
        "permission_task_typed_var_await_type",
        "await did not produce 权限结果");
}

void test_permission_task_if_condition_ok() {
  // C9 正向：如果条件期望 逻辑型，取事件形态。
  Builder b;
  AstCompilationUnit* cu_lib = permission_task_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* req = b.call(nullptr, "请求权限",
                     {b.lit_str("android.permission.CAMERA")});
  auto* if_stmt = b.mk<IfStmt>();
  if_stmt->cond = req;
  if_stmt->then_block = b.block({});
  body.push_back(if_stmt);
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "permission_task_if_condition_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(req->is_builtin_call &&
            req->builtin_name == "td_request_permission",
        "permission_task_if_condition_builtin", "not event builtin");
}

void test_permission_task_bare_statement_ambiguous_301() {
  // C9 负向：裸语句调用无期望类型，同名同参不同返回无法决议，报
  // TD-F-301（不静默选错；见 D-68）。
  Builder b;
  AstCompilationUnit* cu_lib = permission_task_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  body.push_back(b.expr_stmt(b.call(
      nullptr, "请求权限", {b.lit_str("android.permission.CAMERA")})));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(!r.ok && has_code(r.diags, "TD-F-301"),
        "permission_task_bare_statement_ambiguous_301",
        dump_diags(r.diags));
}

void test_permission_task_wrong_expected_301() {
  // C9 负向：整数变量初值期望 整数，两形态返回均不匹配，报 TD-F-301
  //（无匹配重载），不是静默取其一再报 TD-F-302。
  Builder b;
  AstCompilationUnit* cu_lib = permission_task_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl(
      "n", b.tref("整数"),
      b.call(nullptr, "请求权限", {b.lit_str("android.permission.CAMERA")})));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(!r.ok && has_code(r.diags, "TD-F-301"),
        "permission_task_wrong_expected_301", dump_diags(r.diags));
}

// --- 第 4 阶段事件 → 任务桥 E1：桥结果类与桥方法声明（S4-E1 (a) /
// S4-E2 (a)；设计稿 stage4/STAGE4-EVENT-BRIDGE-DESIGN.md §3.1/§3.2/§5.3）---
//
// bridge_lib_unit：permission_task_lib_unit（活动 + Intent 替身 +
// 任务<T> + 请求权限两形态）之上补两结果类 触摸结果/广播结果
// （stdlib/桥接.t 同形：只含字段、无方法）与 7 个桥占位方法
// （stdlib/活动.t 同形）。E1 只做声明：调用按普通占位方法决议、
// 类型为 任务<T>；决议到 CallBuiltin td_bridge_next_* 是 E2 的事，
// 由 test_bridge_next_builtin_names 断言 is_builtin_call /
// builtin_name（E2 已补）。
AstCompilationUnit* bridge_lib_unit(Builder& b) {
  AstCompilationUnit* cu_lib = permission_task_lib_unit(b);
  ClassDecl* touch = b.klass("触摸结果");
  touch->members.push_back(b.var_decl("x", b.tref("整数")));
  touch->members.push_back(b.var_decl("y", b.tref("整数")));
  cu_lib->classes.push_back(touch);
  ClassDecl* bc = b.klass("广播结果");
  bc->members.push_back(b.var_decl("动作", b.tref("文本")));
  bc->members.push_back(b.var_decl("意图", b.tref("Intent")));
  cu_lib->classes.push_back(bc);
  // 桥第二批（设计稿 stage4/STAGE4-BRIDGE-BATCH2-DESIGN.md §3.2）：
  // 3 个新结果类（stdlib/桥接.t 同形：只含字段、无方法；字段顺序即
  // 布局顺序）。
  ClassDecl* ar = b.klass("返回数据结果");
  ar->members.push_back(b.var_decl("请求码", b.tref("整数")));
  ar->members.push_back(b.var_decl("结果码", b.tref("整数")));
  ar->members.push_back(b.var_decl("数据", b.tref("文本")));
  ar->members.push_back(b.var_decl("意图", b.tref("Intent")));
  cu_lib->classes.push_back(ar);
  ClassDecl* ov = b.klass("悬浮窗触摸结果");
  ov->members.push_back(b.var_decl("动作", b.tref("整数")));
  ov->members.push_back(b.var_decl("x", b.tref("整数")));
  ov->members.push_back(b.var_decl("y", b.tref("整数")));
  cu_lib->classes.push_back(ov);
  ClassDecl* pr = b.klass("网页加载进度");
  pr->members.push_back(b.var_decl("网址", b.tref("文本")));
  pr->members.push_back(b.var_decl("进度", b.tref("整数")));
  cu_lib->classes.push_back(pr);
  for (ClassDecl* cls : cu_lib->classes) {
    if (cls->name != "活动") continue;
    auto add = [&](const std::string& name, std::vector<Param> params,
                   TypeRef* ret) {
      MethodDecl* m = b.method(name, std::move(params), ret);
      m->is_placeholder = true;
      cls->members.push_back(m);
    };
    add("下一次按键按下", {}, task_tref(b, "整数"));
    add("下一次按键抬起", {}, task_tref(b, "整数"));
    add("下一次触摸按下", {}, task_tref(b, "触摸结果"));
    add("下一次触摸抬起", {}, task_tref(b, "触摸结果"));
    add("下一次广播",
        params_of(b.param("动作", b.tref("文本"))),
        task_tref(b, "广播结果"));
    add("下一次网页加载完毕", {}, task_tref(b, "文本"));
    // 第 4 阶段 B1-3：语音朗读停止的桥方法（stdlib/活动.t 同形；
    // 单字段事件直接返话语编号文本）。
    add("下一次语音朗读停止", {}, task_tref(b, "文本"));
    // 桥第二批：4 个新桥方法（stdlib/活动.t 同形）+ 10 个超时重载
    // （4 新 + 第一批 6 个；超时形参恒为最后形参、无默认值）。
    add("下一次获得返回数据",
        params_of(b.param("意图", b.tref("Intent")),
                  b.param("请求码", b.tref("整数"), b.lit(-1))),
        task_tref(b, "返回数据结果"));
    add("下一次获得返回数据",
        params_of(b.param("意图", b.tref("Intent")),
                  b.param("请求码", b.tref("整数"), b.lit(-1)),
                  b.param("超时", b.tref("整数"))),
        task_tref(b, "返回数据结果"));
    add("下一次悬浮窗触摸", {}, task_tref(b, "悬浮窗触摸结果"));
    add("下一次悬浮窗触摸",
        params_of(b.param("超时", b.tref("整数"))),
        task_tref(b, "悬浮窗触摸结果"));
    add("下一次语音合成就绪", {}, task_tref(b, "整数"));
    add("下一次语音合成就绪",
        params_of(b.param("超时", b.tref("整数"))),
        task_tref(b, "整数"));
    add("下一次网页加载进度",
        params_of(b.param("目标进度", b.tref("整数"))),
        task_tref(b, "网页加载进度"));
    add("下一次网页加载进度",
        params_of(b.param("目标进度", b.tref("整数")),
                  b.param("超时", b.tref("整数"))),
        task_tref(b, "网页加载进度"));
    add("下一次按键按下",
        params_of(b.param("超时", b.tref("整数"))),
        task_tref(b, "整数"));
    add("下一次按键抬起",
        params_of(b.param("超时", b.tref("整数"))),
        task_tref(b, "整数"));
    add("下一次触摸按下",
        params_of(b.param("超时", b.tref("整数"))),
        task_tref(b, "触摸结果"));
    add("下一次触摸抬起",
        params_of(b.param("超时", b.tref("整数"))),
        task_tref(b, "触摸结果"));
    add("下一次广播",
        params_of(b.param("动作", b.tref("文本")),
                  b.param("超时", b.tref("整数"))),
        task_tref(b, "广播结果"));
    add("下一次网页加载完毕",
        params_of(b.param("超时", b.tref("整数"))),
        task_tref(b, "文本"));
  }
  return cu_lib;
}

void test_bridge_next_key_await_ok() {
  // E1 正向：`等待 下一次按键按下()` 取任务形态，产出 整数；
  // 调用本身类型为 任务<整数>；抬起同款。
  Builder b;
  AstCompilationUnit* cu_lib = bridge_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* down = b.call(nullptr, "下一次按键按下", {});
  auto* await_down = b.mk<AwaitExpr>();
  await_down->operand = down;
  body.push_back(b.var_decl("码", b.tref("整数"), await_down));
  auto* up = b.call(nullptr, "下一次按键抬起", {});
  auto* await_up = b.mk<AwaitExpr>();
  await_up->operand = up;
  body.push_back(b.var_decl("码二", b.tref("整数"), await_up));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "bridge_next_key_await_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(expr_type(down) != nullptr &&
            expr_type(down)->to_string() == "任务<整数>",
        "bridge_next_key_down_type", "下一次按键按下 not 任务<整数>");
  check(expr_type(await_down) != nullptr &&
            expr_type(await_down)->to_string() == "整数",
        "bridge_next_key_await_type", "await did not produce 整数");
  check(expr_type(up) != nullptr &&
            expr_type(up)->to_string() == "任务<整数>",
        "bridge_next_key_up_type", "下一次按键抬起 not 任务<整数>");
}

void test_bridge_next_touch_await_ok() {
  // E1 正向：`等待 下一次触摸按下()` 产出 触摸结果，两字段读为整数；
  // 抬起调用类型为 任务<触摸结果>。
  Builder b;
  AstCompilationUnit* cu_lib = bridge_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* down = b.call(nullptr, "下一次触摸按下", {});
  auto* await_down = b.mk<AwaitExpr>();
  await_down->operand = down;
  body.push_back(b.var_decl("点", b.tref("触摸结果"), await_down));
  auto* x_read = b.field(b.ident("点"), "x");
  body.push_back(b.var_decl("横", b.tref("整数"), x_read));
  auto* y_read = b.field(b.ident("点"), "y");
  body.push_back(b.var_decl("纵", b.tref("整数"), y_read));
  auto* up = b.call(nullptr, "下一次触摸抬起", {});
  body.push_back(b.var_decl("抬起任务", task_tref(b, "触摸结果"), up));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "bridge_next_touch_await_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(expr_type(await_down) != nullptr &&
            expr_type(await_down)->to_string() == "结绳.安卓.触摸结果",
        "bridge_next_touch_await_type", "await did not produce 触摸结果");
  check(expr_type(x_read) != nullptr &&
            expr_type(x_read)->to_string() == "整数",
        "bridge_next_touch_x_type", "触摸结果.x not 整数");
  check(expr_type(y_read) != nullptr &&
            expr_type(y_read)->to_string() == "整数",
        "bridge_next_touch_y_type", "触摸结果.y not 整数");
  check(expr_type(up) != nullptr &&
            expr_type(up)->to_string() == "任务<结绳.安卓.触摸结果>",
        "bridge_next_touch_up_type", "下一次触摸抬起 not 任务<触摸结果>");
}

void test_bridge_next_broadcast_await_ok() {
  // E1 正向：`等待 下一次广播(动作)` 产出 广播结果；动作读为文本，
  // 意图读为 Intent（动作参数按文本类型检查）。
  Builder b;
  AstCompilationUnit* cu_lib = bridge_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* call = b.call(nullptr, "下一次广播",
                      {b.lit_str("com.example.bridge.PING")});
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = call;
  body.push_back(b.var_decl("结果", b.tref("广播结果"), await_expr));
  auto* action_read = b.field(b.ident("结果"), "动作");
  body.push_back(b.var_decl("动作", b.tref("文本"), action_read));
  auto* intent_read = b.field(b.ident("结果"), "意图");
  body.push_back(b.var_decl("意图", b.tref("Intent"), intent_read));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "bridge_next_broadcast_await_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(expr_type(call) != nullptr &&
            expr_type(call)->to_string() == "任务<结绳.安卓.广播结果>",
        "bridge_next_broadcast_type", "下一次广播 not 任务<广播结果>");
  check(expr_type(await_expr) != nullptr &&
            expr_type(await_expr)->to_string() == "结绳.安卓.广播结果",
        "bridge_next_broadcast_await_type", "await did not produce 广播结果");
  check(expr_type(action_read) != nullptr &&
            expr_type(action_read)->to_string() == "文本",
        "bridge_next_broadcast_action_type", "广播结果.动作 not 文本");
  check(expr_type(intent_read) != nullptr &&
            expr_type(intent_read)->to_string() == "结绳.安卓.Intent",
        "bridge_next_broadcast_intent_type", "广播结果.意图 not Intent");
}

void test_bridge_next_page_finished_await_ok() {
  // E1 正向：`等待 下一次网页加载完毕()` 产出 文本（网址）；调用
  // 本身类型为 任务<文本>。
  Builder b;
  AstCompilationUnit* cu_lib = bridge_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* call = b.call(nullptr, "下一次网页加载完毕", {});
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = call;
  body.push_back(b.var_decl("网址", b.tref("文本"), await_expr));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "bridge_next_page_finished_await_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(expr_type(call) != nullptr &&
            expr_type(call)->to_string() == "任务<文本>",
        "bridge_next_page_finished_type",
        "下一次网页加载完毕 not 任务<文本>");
  check(expr_type(await_expr) != nullptr &&
            expr_type(await_expr)->to_string() == "文本",
        "bridge_next_page_finished_await_type", "await did not produce 文本");
}

void test_bridge_next_tts_stop_await_ok() {
  // 第 4 阶段 B1-3 正向：`等待 下一次语音朗读停止()` 产出 文本
  // （话语编号）；调用本身类型为 任务<文本>（单字段事件直接返载荷
  // 类型，设计稿 §4.1；S4-B1-2 (c)）。
  Builder b;
  AstCompilationUnit* cu_lib = bridge_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* call = b.call(nullptr, "下一次语音朗读停止", {});
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = call;
  body.push_back(b.var_decl("编号", b.tref("文本"), await_expr));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "bridge_next_tts_stop_await_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(expr_type(call) != nullptr &&
            expr_type(call)->to_string() == "任务<文本>",
        "bridge_next_tts_stop_type",
        "下一次语音朗读停止 not 任务<文本>");
  check(expr_type(await_expr) != nullptr &&
            expr_type(await_expr)->to_string() == "文本",
        "bridge_next_tts_stop_await_type", "await did not produce 文本");
}

void test_bridge_next_typed_var_ok() {
  // E1 正向：任务<触摸结果> 变量初值取桥方法；存下任务再 `等待` 它
  // 产出 触摸结果（先存后等形态，与 请求权限 任务形态同款）。
  Builder b;
  AstCompilationUnit* cu_lib = bridge_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* call = b.call(nullptr, "下一次触摸按下", {});
  body.push_back(b.var_decl("任务", task_tref(b, "触摸结果"), call));
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = b.ident("任务");
  body.push_back(b.var_decl("点", b.tref("触摸结果"), await_expr));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "bridge_next_typed_var_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(expr_type(await_expr) != nullptr &&
            expr_type(await_expr)->to_string() == "结绳.安卓.触摸结果",
        "bridge_next_typed_var_await_type",
        "await did not produce 触摸结果");
}

void test_bridge_result_field_shape() {
  // 布局钉：触摸结果 的字段须恰为 [x, y]、广播结果 恰为 [动作, 意图]
  // （声明顺序即运行时布局顺序，见设计稿 §5.3；改顺序须同步改 E5
  // 写进 td_runtime.h 的布局常量）。
  Builder b;
  AstCompilationUnit* cu_lib = bridge_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block({})));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "bridge_result_field_shape_setup",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  std::vector<const Symbol*> touch =
      r.sema->symbol_table().lookup_class_by_short_name("触摸结果");
  bool touch_shape = touch.size() == 1 && touch[0]->members.size() == 2 &&
                     touch[0]->members[0]->name == "x" &&
                     touch[0]->members[1]->name == "y";
  check(touch_shape, "bridge_touch_result_field_shape",
        "field order changed");
  std::vector<const Symbol*> bc =
      r.sema->symbol_table().lookup_class_by_short_name("广播结果");
  bool bc_shape = bc.size() == 1 && bc[0]->members.size() == 2 &&
                  bc[0]->members[0]->name == "动作" &&
                  bc[0]->members[1]->name == "意图";
  check(bc_shape, "bridge_broadcast_result_field_shape",
        "field order changed");
}

void test_bridge_next_non_activity_301() {
  // E1 负向：桥方法只在活动子类上可用；非活动对象上调报 TD-F-301
  //（方法未找到；设计稿 §3.1，不新增诊断码）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例.演示");
  ClassDecl* c = b.klass("工具");
  std::vector<AstStmt*> body;
  body.push_back(b.expr_stmt(b.call(nullptr, "下一次按键按下", {})));
  c->members.push_back(
      b.method("执行", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-301"),
        "bridge_next_non_activity_301",
        r.ok ? "no error" : dump_diags(r.diags));
}

// --- 第 4 阶段事件 → 任务桥 E2：桥方法决议为 CallBuiltin
// td_bridge_next_*（设计稿 §3.3；sema.cpp kBridgeBuiltins 表，
// 与 td_request_permission_task / td_tts_speak_task 同款）。---

void test_bridge_next_builtin_names() {
  // E2 正向：7 个桥方法调用决议为 CallBuiltin，is_builtin_call 为真
  // 且 builtin_name 各为 td_bridge_next_*；调用类型仍为 任务<T>
  //（E1 的类型断言仍覆盖，此处只钉内置名）。
  Builder b;
  AstCompilationUnit* cu_lib = bridge_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* key_down = b.call(nullptr, "下一次按键按下", {});
  body.push_back(b.var_decl("t1", task_tref(b, "整数"), key_down));
  auto* key_up = b.call(nullptr, "下一次按键抬起", {});
  body.push_back(b.var_decl("t2", task_tref(b, "整数"), key_up));
  auto* touch_down = b.call(nullptr, "下一次触摸按下", {});
  body.push_back(b.var_decl("t3", task_tref(b, "触摸结果"), touch_down));
  auto* touch_up = b.call(nullptr, "下一次触摸抬起", {});
  body.push_back(b.var_decl("t4", task_tref(b, "触摸结果"), touch_up));
  auto* broadcast = b.call(nullptr, "下一次广播",
                           {b.lit_str("com.example.bridge.PING")});
  body.push_back(b.var_decl("t5", task_tref(b, "广播结果"), broadcast));
  auto* page = b.call(nullptr, "下一次网页加载完毕", {});
  body.push_back(b.var_decl("t6", task_tref(b, "文本"), page));
  // 第 4 阶段 B1-3：语音朗读停止的桥方法决议为 CallBuiltin
  // td_bridge_next_tts_stop，类型为 任务<文本>。
  auto* tts_stop = b.call(nullptr, "下一次语音朗读停止", {});
  body.push_back(b.var_decl("t7", task_tref(b, "文本"), tts_stop));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "bridge_next_builtin_names_setup",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(key_down->is_builtin_call &&
            key_down->builtin_name == "td_bridge_next_key_down",
        "bridge_next_key_down_builtin", "not td_bridge_next_key_down");
  check(key_up->is_builtin_call &&
            key_up->builtin_name == "td_bridge_next_key_up",
        "bridge_next_key_up_builtin", "not td_bridge_next_key_up");
  check(touch_down->is_builtin_call &&
            touch_down->builtin_name == "td_bridge_next_touch_down",
        "bridge_next_touch_down_builtin", "not td_bridge_next_touch_down");
  check(touch_up->is_builtin_call &&
            touch_up->builtin_name == "td_bridge_next_touch_up",
        "bridge_next_touch_up_builtin", "not td_bridge_next_touch_up");
  check(broadcast->is_builtin_call &&
            broadcast->builtin_name == "td_bridge_next_broadcast",
        "bridge_next_broadcast_builtin", "not td_bridge_next_broadcast");
  check(page->is_builtin_call &&
            page->builtin_name == "td_bridge_next_page_finished",
        "bridge_next_page_finished_builtin",
        "not td_bridge_next_page_finished");
  check(tts_stop->is_builtin_call &&
            tts_stop->builtin_name == "td_bridge_next_tts_stop",
        "bridge_next_tts_stop_builtin", "not td_bridge_next_tts_stop");
}

// --- 桥第二批 E2：4 个新桥方法 + 10 个超时重载决议为 CallBuiltin
// td_bridge_next_*（设计稿 stage4/STAGE4-BRIDGE-BATCH2-DESIGN.md
// §3.1/§3.3；sema.cpp kBridgeBuiltins 表）。---

void test_bridge_batch2_builtin_names() {
  // E2 正向：4 个新桥方法与 10 个超时重载调用决议为 CallBuiltin，
  // is_builtin_call 为真且 builtin_name 各为 td_bridge_next_*；调用
  // 类型仍为 任务<T>。组合方法 下一次获得返回数据 的请求码：省略
  // （默认 -1）按调用点分配 1，显式码原样采用；请求码不 pop，
  // filled_args 仍为 [意图, 请求码字面量]（IR 段作显式实参传）。
  Builder b;
  AstCompilationUnit* cu_lib = bridge_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("意图", b.tref("Intent")));
  auto* ar0 = b.call(nullptr, "下一次获得返回数据", {b.ident("意图")});
  body.push_back(b.var_decl("r0", task_tref(b, "返回数据结果"), ar0));
  auto* ar1 = b.call(nullptr, "下一次获得返回数据",
                     {b.ident("意图"), b.lit(7)});
  body.push_back(b.var_decl("r1", task_tref(b, "返回数据结果"), ar1));
  auto* ar2 = b.call(nullptr, "下一次获得返回数据",
                     {b.ident("意图"), b.lit(7), b.lit(5000)});
  body.push_back(b.var_decl("r2", task_tref(b, "返回数据结果"), ar2));
  auto* ov0 = b.call(nullptr, "下一次悬浮窗触摸", {});
  body.push_back(b.var_decl("o0", task_tref(b, "悬浮窗触摸结果"), ov0));
  auto* ov1 = b.call(nullptr, "下一次悬浮窗触摸", {b.lit(5000)});
  body.push_back(b.var_decl("o1", task_tref(b, "悬浮窗触摸结果"), ov1));
  auto* tt0 = b.call(nullptr, "下一次语音合成就绪", {});
  body.push_back(b.var_decl("s0", task_tref(b, "整数"), tt0));
  auto* tt1 = b.call(nullptr, "下一次语音合成就绪", {b.lit(5000)});
  body.push_back(b.var_decl("s1", task_tref(b, "整数"), tt1));
  auto* pr0 = b.call(nullptr, "下一次网页加载进度", {b.lit(50)});
  body.push_back(b.var_decl("p0", task_tref(b, "网页加载进度"), pr0));
  auto* pr1 = b.call(nullptr, "下一次网页加载进度",
                     {b.lit(50), b.lit(5000)});
  body.push_back(b.var_decl("p1", task_tref(b, "网页加载进度"), pr1));
  auto* kd = b.call(nullptr, "下一次按键按下", {b.lit(5000)});
  body.push_back(b.var_decl("k1", task_tref(b, "整数"), kd));
  auto* ku = b.call(nullptr, "下一次按键抬起", {b.lit(5000)});
  body.push_back(b.var_decl("k2", task_tref(b, "整数"), ku));
  auto* td = b.call(nullptr, "下一次触摸按下", {b.lit(5000)});
  body.push_back(b.var_decl("t3", task_tref(b, "触摸结果"), td));
  auto* tu = b.call(nullptr, "下一次触摸抬起", {b.lit(5000)});
  body.push_back(b.var_decl("t4", task_tref(b, "触摸结果"), tu));
  auto* bc = b.call(nullptr, "下一次广播",
                    {b.lit_str("com.example.bridge.PING"), b.lit(5000)});
  body.push_back(b.var_decl("t5", task_tref(b, "广播结果"), bc));
  auto* pg = b.call(nullptr, "下一次网页加载完毕", {b.lit(5000)});
  body.push_back(b.var_decl("t6", task_tref(b, "文本"), pg));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "bridge_batch2_builtin_names_setup",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  auto is_builtin = [](const CallExpr* e, const char* name) {
    return e != nullptr && e->is_builtin_call &&
           e->builtin_name == name;
  };
  check(is_builtin(ar0, "td_bridge_next_activity_result"),
        "bridge_batch2_activity_result_builtin",
        "not td_bridge_next_activity_result");
  check(is_builtin(ar1, "td_bridge_next_activity_result"),
        "bridge_batch2_activity_result_explicit_builtin",
        "not td_bridge_next_activity_result");
  check(is_builtin(ar2, "td_bridge_next_activity_result"),
        "bridge_batch2_activity_result_timeout_builtin",
        "not td_bridge_next_activity_result");
  check(ar0->builtin_event_no == 3, "bridge_batch2_activity_event_no",
        "event no is not 3");
  check(ar0->builtin_request_code == 1,
        "bridge_batch2_activity_code_alloc",
        "default request code not allocated as 1");
  check(ar0->filled_args.size() == 2,
        "bridge_batch2_activity_filled_args",
        "request code was popped from filled_args");
  const auto* ar0_code =
      dynamic_cast<const IntLiteral*>(ar0->filled_args[1]);
  check(ar0_code != nullptr && ar0_code->value == 1,
        "bridge_batch2_activity_code_literal",
        "filled_args[1] is not the allocated code literal 1");
  check(ar1->builtin_request_code == 7,
        "bridge_batch2_activity_code_explicit",
        "explicit request code not kept as 7");
  const auto* ar1_code =
      dynamic_cast<const IntLiteral*>(ar1->filled_args[1]);
  check(ar1_code != nullptr && ar1_code->value == 7,
        "bridge_batch2_activity_code_literal_explicit",
        "filled_args[1] is not the explicit code literal 7");
  check(ar2->builtin_request_code == 7 &&
            ar2->filled_args.size() == 3,
        "bridge_batch2_activity_timeout_filled_args",
        "timeout form filled_args is not [intent, code, timeout]");
  check(is_builtin(ov0, "td_bridge_next_overlay_touch"),
        "bridge_batch2_overlay_touch_builtin",
        "not td_bridge_next_overlay_touch");
  check(is_builtin(ov1, "td_bridge_next_overlay_touch"),
        "bridge_batch2_overlay_touch_timeout_builtin",
        "not td_bridge_next_overlay_touch");
  check(is_builtin(tt0, "td_bridge_next_tts_ready"),
        "bridge_batch2_tts_ready_builtin", "not td_bridge_next_tts_ready");
  check(is_builtin(tt1, "td_bridge_next_tts_ready"),
        "bridge_batch2_tts_ready_timeout_builtin",
        "not td_bridge_next_tts_ready");
  check(is_builtin(pr0, "td_bridge_next_page_progress"),
        "bridge_batch2_page_progress_builtin",
        "not td_bridge_next_page_progress");
  check(is_builtin(pr1, "td_bridge_next_page_progress"),
        "bridge_batch2_page_progress_timeout_builtin",
        "not td_bridge_next_page_progress");
  check(is_builtin(kd, "td_bridge_next_key_down"),
        "bridge_batch2_key_down_timeout_builtin",
        "not td_bridge_next_key_down");
  check(is_builtin(ku, "td_bridge_next_key_up"),
        "bridge_batch2_key_up_timeout_builtin",
        "not td_bridge_next_key_up");
  check(is_builtin(td, "td_bridge_next_touch_down"),
        "bridge_batch2_touch_down_timeout_builtin",
        "not td_bridge_next_touch_down");
  check(is_builtin(tu, "td_bridge_next_touch_up"),
        "bridge_batch2_touch_up_timeout_builtin",
        "not td_bridge_next_touch_up");
  check(is_builtin(bc, "td_bridge_next_broadcast"),
        "bridge_batch2_broadcast_timeout_builtin",
        "not td_bridge_next_broadcast");
  check(is_builtin(pg, "td_bridge_next_page_finished"),
        "bridge_batch2_page_finished_timeout_builtin",
        "not td_bridge_next_page_finished");
  check(expr_type(ar0) != nullptr &&
            expr_type(ar0)->to_string() == "任务<结绳.安卓.返回数据结果>",
        "bridge_batch2_activity_result_type",
        "下一次获得返回数据 not 任务<返回数据结果>");
  check(expr_type(ov0) != nullptr &&
            expr_type(ov0)->to_string() == "任务<结绳.安卓.悬浮窗触摸结果>",
        "bridge_batch2_overlay_touch_type",
        "下一次悬浮窗触摸 not 任务<悬浮窗触摸结果>");
  check(expr_type(tt0) != nullptr &&
            expr_type(tt0)->to_string() == "任务<整数>",
        "bridge_batch2_tts_ready_type",
        "下一次语音合成就绪 not 任务<整数>");
  check(expr_type(pr0) != nullptr &&
            expr_type(pr0)->to_string() == "任务<结绳.安卓.网页加载进度>",
        "bridge_batch2_page_progress_type",
        "下一次网页加载进度 not 任务<网页加载进度>");
}

void test_bridge_batch2_bad_codes() {
  // E2 负向：组合方法的请求码越界/非字面量报 TD-F-516（与
  // 启动活动并等待返回 同款规则，设计 §5）。
  auto run_case = [](const std::string& name, AstExpr* code_arg,
                     const std::string& tag) {
    Builder b;
    AstCompilationUnit* cu_lib = bridge_lib_unit(b);
    ClassDecl* c = permission_task_demo_class(b);
    std::vector<AstStmt*> body;
    body.push_back(b.expr_stmt(b.call(nullptr, "下一次获得返回数据",
                                      {b.ident("意图"), code_arg})));
    std::vector<Param> params;
    params.push_back(b.param("意图", b.tref("Intent")));
    if (name == "变量")
      params.push_back(b.param("码", b.tref("整数")));
    c->members.push_back(
        b.method("执行", std::move(params), nullptr,
                 b.block(std::move(body))));
    AstCompilationUnit* cu = permission_task_demo_unit(b, c);
    SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
    check(!r.ok && has_code(r.diags, "TD-F-516"),
          "bridge_batch2_bad_code_" + tag,
          r.ok ? "no error" : dump_diags(r.diags));
  };
  {
    Builder b;
    run_case("越界", b.lit(70000), "overflow");
  }
  {
    Builder b;
    run_case("负越界", b.lit(-2), "negative");
  }
  {
    Builder b;
    run_case("变量", b.ident("码"), "variable");
  }
}

void test_bridge_batch2_default_code_unary_minus() {
  // B2-E10 回归：声明里的默认 -1 解析为 UnaryExpr("-", 1)，不是
  // IntLiteral(-1)——请求码校验（TD-F-516）只认 IntLiteral 时，
  // 省略请求码的调用（默认 -1）会误报。修法：sema 以
  // int_literal_value 读值（字面量 -1 或 UnaryExpr("-", 1) 均认
  // 作 -1）。本测试把库声明的默认改写为解析器的真实形态（一元减
  // 号），再以省略形态调两方法：组合方法与第 2 段的
  // 启动活动并等待返回 都须按调用点分配请求码 1。
  // 负面对照：把 int_literal_value 临时改回只认 IntLiteral，本测
  // 试的 setup 断言即失败（两路省略调用均报 TD-F-516）。
  Builder b;
  AstCompilationUnit* cu_lib = bridge_lib_unit(b);
  auto* neg_one = b.mk<UnaryExpr>();
  neg_one->op = "-";
  neg_one->operand = b.lit(1);
  neg_one->is_postfix = false;
  for (ClassDecl* cls : cu_lib->classes) {
    if (cls->name != "活动") continue;
    for (AstNode* m : cls->members) {
      auto* md = dynamic_cast<MethodDecl*>(m);
      if (md == nullptr) continue;
      if (md->name != "启动活动并等待返回" &&
          md->name != "下一次获得返回数据")
        continue;
      // 两方法各有重载（组合方法另有 3 参超时形态）：只改第 2 形参
      // 名为“请求码”的那一项（默认 -1 的位置）。
      if (md->params.size() < 2 || md->params[1].name != "请求码")
        continue;
      md->params[1].default_expr = neg_one;
    }
  }
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("意图", b.tref("Intent")));
  auto* start = b.call(nullptr, "启动活动并等待返回", {b.ident("意图")});
  body.push_back(b.expr_stmt(start));
  auto* ar0 = b.call(nullptr, "下一次获得返回数据", {b.ident("意图")});
  body.push_back(b.var_decl("r0", task_tref(b, "返回数据结果"), ar0));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "bridge_batch2_unary_default_setup",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  // 两路省略调用按调用点顺序分配：启动方法先调取 1，组合方法取 2
  //（next_activity_request_code_ 为两方法共用计数器）。
  check(start->is_builtin_call &&
            start->builtin_name == "td_start_activity_for_result" &&
            start->builtin_request_code == 1 &&
            start->filled_args.size() == 1,
        "bridge_batch2_unary_default_start",
        "start_activity default -1 not allocated as 1");
  check(ar0->is_builtin_call &&
            ar0->builtin_name == "td_bridge_next_activity_result" &&
            ar0->builtin_request_code == 2 && ar0->filled_args.size() == 2,
        "bridge_batch2_unary_default_combo",
        "combo default -1 not allocated as 2");
  const auto* ar0_code =
      dynamic_cast<const IntLiteral*>(ar0->filled_args[1]);
  check(ar0_code != nullptr && ar0_code->value == 2,
        "bridge_batch2_unary_default_code_literal",
        "filled_args[1] is not the allocated code literal 2");
}

void test_bridge_batch2_non_activity_301() {
  // E2 负向：新桥方法只在活动子类上可用；非活动对象上调报 TD-F-301
  //（方法未找到；设计稿 §3.1，不新增诊断码）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例.演示");
  ClassDecl* c = b.klass("工具");
  std::vector<AstStmt*> body;
  body.push_back(b.expr_stmt(b.call(nullptr, "下一次悬浮窗触摸", {})));
  c->members.push_back(
      b.method("执行", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-301"),
        "bridge_batch2_non_activity_301",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_bridge_next_broadcast_non_text_arg_302() {
  // E2 负向：`下一次广播` 的动作参数按文本类型检查；传 `空` 字面量
  // 报 TD-F-302（与 请求权限 的参数类型检查同款——实参类型不符）。
  // 注意：整数/逻辑型等值经 §2.7.2 第 7 步值输出规则可隐式转文本，
  // 故传 42 是合法调用、不报错；`空` 不是文本值、且 文本 参数不可空，
  // 才是真能走到 TD-F-302 的非文本实参。
  Builder b;
  AstCompilationUnit* cu_lib = bridge_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* call = b.call(nullptr, "下一次广播", {b.mk<NullLiteral>()});
  body.push_back(
      b.var_decl("任务", task_tref(b, "广播结果"), call));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(!r.ok && has_code(r.diags, "TD-F-302"),
        "bridge_next_broadcast_non_text_arg_302",
        r.ok ? "no error" : dump_diags(r.diags));
}

// --- 第 4 阶段 E9：诊断负向测试（设计稿 §9；S4-E7 (a)）---
//
// 不新增诊断码：桥误用仍被既有码覆盖——`等待` 在非异步方法内报
// TD-F-304（桥调用形态）、`等待` 非任务操作数报 TD-F-518、桥方法在
// 非活动对象上调报方法未找到（TD-F-301）、未注册广播动作在编译期
// 不报错（失败是运行期的，见 E3 §D）。本节只钉这四条；运行期单测
// 汇总见 tests/runtime/test_runtime.c 头注释。

void test_bridge_await_outside_async_304() {
  // E9 负向：`等待 下一次按键按下()` 写在非异步方法内报 TD-F-304
  //（桥调用形态；`等待` 的位置检查不变，设计稿 §9）。
  // 另断言无 TD-F-301：桥调用本身须先决议成功（活动子类上有此
  // 方法），否则本断言可能在调用未决议时也过、没走到 `等待` 分支。
  Builder b;
  AstCompilationUnit* cu_lib = bridge_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* call = b.call(nullptr, "下一次按键按下", {});
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = call;
  body.push_back(b.var_decl("码", b.tref("整数"), await_expr));
  c->members.push_back(
      b.method("等按键", {}, nullptr, b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(!r.ok && has_code(r.diags, "TD-F-304") &&
            !has_code(r.diags, "TD-F-301"),
        "bridge_await_outside_async_304",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_bridge_await_non_task_518() {
  // E9 负向：桥方法返回 任务<T>，TD-F-518 的分支走不到；其它非任务
  // 操作数照旧报 TD-F-518——此处以 文本 字面量为操作数（与 C2 的
  // `等待 整数` 断言互补），锚定该码未被桥改动。
  Builder b;
  AstCompilationUnit* cu_lib = bridge_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = b.lit_str("尚未");
  body.push_back(b.var_decl("文", b.tref("文本"), await_expr));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(!r.ok && has_code(r.diags, "TD-F-518"),
        "bridge_await_non_task_518",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_bridge_next_on_plain_class_field_301() {
  // E9 负向：桥方法在普通类实例上调报 TD-F-301（方法未找到）。
  // 与 E1 的 test_bridge_next_non_activity_301 形态不同：此处是活
  // 动子类持有的普通类字段（`工具箱.下一次按键按下()`），走显式
  // 接收者决议，而非隐式接收者。
  Builder b;
  AstCompilationUnit* cu_lib = bridge_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  VarDecl* tool_field = b.var_decl("工具箱", b.tref("工具"));
  tool_field->is_field = true;
  c->members.push_back(tool_field);
  std::vector<AstStmt*> body;
  auto* call = b.call(b.field(b.this_expr(), "工具箱"),
                      "下一次按键按下", {});
  body.push_back(b.expr_stmt(call));
  c->members.push_back(
      b.method("执行", {}, nullptr, b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  ClassDecl* tool = b.klass("工具");
  cu->classes.push_back(tool);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(!r.ok && has_code(r.diags, "TD-F-301"),
        "bridge_next_on_plain_class_field_301",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_bridge_broadcast_unregistered_action_sema_ok() {
  // E9 编译期对照：`等待 下一次广播("从未注册的动作")` 在 sema 层
  // 编过——动作是否注册接收器是运行期事实，编译期验不出（设计稿
  // §9）。同一形态在运行期失败：E3 §D 断言该任务立即以通用码 1
  // 失败、表里不留条目。两处对照证明该失败是运行期的、不是编译期码。
  Builder b;
  AstCompilationUnit* cu_lib = bridge_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* call = b.call(nullptr, "下一次广播",
                      {b.lit_str("com.example.bridge.NEVER_REGISTERED")});
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = call;
  body.push_back(b.var_decl("结果", b.tref("广播结果"), await_expr));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "bridge_broadcast_unregistered_action_sema_ok",
        r.ok ? "" : dump_diags(r.diags));
}

// --- 第 4 阶段 C10：TTS 任务形态（S4-N10 / §8.3；D-72）---
//
// tts_lib_unit：包 android.speech.tts 的 TextToSpeech 类，只含占位
// 方法 朗读(话语: 文本): 任务<空> + 泛型类 任务<T>（与
// stdlib/TextToSpeech.t 的声明同形）。演示类含字段 语音:
// TextToSpeech，在异步方法里 `等待 语音.朗读("你好")`。
AstCompilationUnit* tts_lib_unit(Builder& b) {
  AstCompilationUnit* cu_lib = b.unit("android.speech.tts");
  ClassDecl* tts = b.klass("TextToSpeech");
  MethodDecl* m = b.method("朗读",
                           params_of(b.param("话语", b.tref("文本"))),
                           task_tref(b, "空"));
  m->is_placeholder = true;
  tts->members.push_back(m);
  cu_lib->classes.push_back(tts);
  cu_lib->classes.push_back(task_class_decl(b));
  return cu_lib;
}

ClassDecl* tts_demo_class(Builder& b) {
  ClassDecl* c = b.klass("演示");
  c->members.push_back(b.var_decl("语音", b.tref("TextToSpeech")));
  return c;
}

AstCompilationUnit* tts_demo_unit(Builder& b, ClassDecl* c) {
  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "android.speech.tts";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  cu->classes.push_back(c);
  return cu;
}

void test_tts_speak_task_await_ok() {
  // C10 正向：`等待 语音.朗读("你好")` 取任务形态
  //（td_tts_speak_task），`等待` 产出 空。
  Builder b;
  AstCompilationUnit* cu_lib = tts_lib_unit(b);
  ClassDecl* c = tts_demo_class(b);
  std::vector<AstStmt*> body;
  auto* speak = b.call(b.field(b.this_expr(), "语音"), "朗读", {b.lit_str("你好")});
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = speak;
  body.push_back(b.expr_stmt(await_expr));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = tts_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "TextToSpeech.t"}, {cu, "主.t"}});
  check(r.ok, "tts_speak_task_await_ok", r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(speak->is_builtin_call &&
            speak->builtin_name == "td_tts_speak_task",
        "tts_speak_task_await_builtin", "not tts task builtin");
  check(expr_type(await_expr) != nullptr &&
            expr_type(await_expr)->to_string() == "空",
        "tts_speak_task_await_type", "await did not produce 空");
  check(expr_type(speak) != nullptr &&
            expr_type(speak)->to_string() == "任务<空>",
        "tts_speak_task_call_type", "call did not produce 任务<空>");
}

void test_tts_speak_task_typed_var_ok() {
  // C10 正向：任务<空> 变量初值取任务形态；存下任务再 `等待` 它
  //（先存后等形态，演示页的写法）。
  Builder b;
  AstCompilationUnit* cu_lib = tts_lib_unit(b);
  ClassDecl* c = tts_demo_class(b);
  std::vector<AstStmt*> body;
  auto* speak = b.call(b.field(b.this_expr(), "语音"), "朗读", {b.lit_str("你好")});
  body.push_back(b.var_decl("任务", task_tref(b, "空"), speak));
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = b.ident("任务");
  body.push_back(b.expr_stmt(await_expr));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = tts_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "TextToSpeech.t"}, {cu, "主.t"}});
  check(r.ok, "tts_speak_task_typed_var_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(speak->is_builtin_call &&
            speak->builtin_name == "td_tts_speak_task",
        "tts_speak_task_typed_var_builtin", "not tts task builtin");
  check(expr_type(await_expr) != nullptr &&
            expr_type(await_expr)->to_string() == "空",
        "tts_speak_task_typed_var_await_type",
        "await did not produce 空");
}

void test_tts_speak_task_wrong_receiver_301() {
  // C10 负向：朗读 只在 TextToSpeech 接收者上映射为内置；别的类上
  // 无此方法，报 TD-F-301（不静默按普通方法走——占位方法不存在）。
  Builder b;
  AstCompilationUnit* cu_lib = tts_lib_unit(b);
  ClassDecl* c = tts_demo_class(b);
  std::vector<AstStmt*> body;
  body.push_back(b.expr_stmt(
      b.call(nullptr, "朗读", {b.lit_str("你好")})));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  AstCompilationUnit* cu = tts_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "TextToSpeech.t"}, {cu, "主.t"}});
  check(!r.ok && has_code(r.diags, "TD-F-301"),
        "tts_speak_task_wrong_receiver_301", dump_diags(r.diags));
}

// --- 第 4 阶段 B1-1：通知任务形态（设计稿 §3；D-81）---
//
// notify_lib_unit：包 结绳.安卓 的 活动 类，只含占位方法
// 发送通知(标题: 文本, 正文: 文本): 任务<空> + 泛型类 任务<T>（与
// stdlib/活动.t 的声明同形）。演示类 主窗口 : 活动，在异步方法里
// `等待 发送通知("标题", "正文")`。
AstCompilationUnit* notify_lib_unit(Builder& b) {
  AstCompilationUnit* cu_lib = b.unit("结绳.安卓");
  ClassDecl* act = b.klass("活动");
  MethodDecl* m = b.method(
      "发送通知",
      params_of(b.param("标题", b.tref("文本")),
                b.param("正文", b.tref("文本"))),
      task_tref(b, "空"));
  m->is_placeholder = true;
  act->members.push_back(m);
  cu_lib->classes.push_back(act);
  cu_lib->classes.push_back(task_class_decl(b));
  return cu_lib;
}

void test_notify_task_await_ok() {
  // B1-1 正向：`等待 发送通知("标题", "正文")` 取任务形态
  //（td_notify_post_task），`等待` 产出 空。
  Builder b;
  AstCompilationUnit* cu_lib = notify_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* notify = b.call(nullptr, "发送通知",
                        {b.lit_str("标题"), b.lit_str("正文")});
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = notify;
  body.push_back(b.expr_stmt(await_expr));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "notify_task_await_ok", r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(notify->is_builtin_call &&
            notify->builtin_name == "td_notify_post_task",
        "notify_task_await_builtin", "not notify task builtin");
  check(expr_type(await_expr) != nullptr &&
            expr_type(await_expr)->to_string() == "空",
        "notify_task_await_type", "await did not produce 空");
  check(expr_type(notify) != nullptr &&
            expr_type(notify)->to_string() == "任务<空>",
        "notify_task_call_type", "call did not produce 任务<空>");
}

void test_notify_task_typed_var_ok() {
  // B1-1 正向：任务<空> 变量初值取任务形态；存下任务再 `等待` 它
  //（先存后等形态，演示页的写法）。
  Builder b;
  AstCompilationUnit* cu_lib = notify_lib_unit(b);
  ClassDecl* c = permission_task_demo_class(b);
  std::vector<AstStmt*> body;
  auto* notify = b.call(nullptr, "发送通知",
                        {b.lit_str("标题"), b.lit_str("正文")});
  body.push_back(b.var_decl("任务", task_tref(b, "空"), notify));
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = b.ident("任务");
  body.push_back(b.expr_stmt(await_expr));
  body.push_back(b.ret());
  c->members.push_back(
      async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  AstCompilationUnit* cu = permission_task_demo_unit(b, c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "notify_task_typed_var_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(notify->is_builtin_call &&
            notify->builtin_name == "td_notify_post_task",
        "notify_task_typed_var_builtin", "not notify task builtin");
  check(expr_type(await_expr) != nullptr &&
            expr_type(await_expr)->to_string() == "空",
        "notify_task_typed_var_await_type", "await did not produce 空");
}

void test_notify_task_non_activity_301() {
  // B1-1 负向：发送通知 只在 活动（及派生类）接收者上映射为内置；
  // 非活动类上无此方法，报 TD-F-301（不静默按普通方法走）。
  Builder b;
  AstCompilationUnit* cu_lib = notify_lib_unit(b);
  ClassDecl* c = b.klass("演示");
  std::vector<AstStmt*> body;
  body.push_back(b.expr_stmt(b.call(
      nullptr, "发送通知", {b.lit_str("标题"), b.lit_str("正文")})));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  AstCompilationUnit* cu = b.unit("示例.演示");
  cu->classes.push_back(c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(!r.ok && has_code(r.diags, "TD-F-301"),
        "notify_task_non_activity_301", dump_diags(r.diags));
}

// 在 Sema 结果里找类成员符号（无则返回 nullptr；供注解置位断言用）。
const Symbol* find_method_symbol(SemaResult& r, const std::string& cls_name,
                                 const std::string& method_name) {
  std::vector<const Symbol*> found =
      r.sema->symbol_table().lookup_class_by_short_name(cls_name);
  if (found.size() != 1) return nullptr;
  std::vector<const Symbol*> members =
      r.sema->symbol_table().lookup_member_local(found[0], method_name);
  return members.empty() ? nullptr : members[0];
}

// --- 第 4 阶段 V：方法返回值类型 `: 空` 可省略 -------------------------
// 设计稿 stage4/STAGE4-VOID-OMIT-DESIGN.md §7；决策 V-C1–V-C4 全按推荐。
// 省略在现有代码里已经通了（parser 可空 + sema 缺失默认 void + 调用点
// task_of），本轮测试锁定语义：省略 ≡ 显式 `: 空`，≠ 显式 `: 任务<空>`。

void test_void_omit_sync_block_ok() {
  // P-1：同步方法省略（块体）编过；签名返回类型为 void，与显式 `: 空`
  // 同一签名（同一 void_type() 单例）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(b.method("打招呼", {}, nullptr, b.block({})));
  c->members.push_back(
      b.method("打招呼二", {}, b.tref("空"), b.block({})));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "void_omit_sync_block_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  const Symbol* omitted = find_method_symbol(r, "主窗口", "打招呼");
  const Symbol* explicit_sym = find_method_symbol(r, "主窗口", "打招呼二");
  check(omitted != nullptr && explicit_sym != nullptr &&
            omitted->signature.return_type != nullptr &&
            omitted->signature.return_type ==
                explicit_sym->signature.return_type &&
            omitted->signature.return_type->to_string() == "空",
        "void_omit_sync_block_same_signature",
        "omitted/explicit return types differ");
}

void test_void_omit_sync_single_line_void_ok() {
  // P-2：同步方法省略（单行 void 表达式）编过——void 表达式不丢值。
  // （设计稿用 `文本.输出(...)` 作 void 表达式；此处用同类 void 方法
  // 调用，等价，无需 stdlib 绑定。）
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(b.method("打招呼", {}, b.tref("空"), b.block({})));
  MethodDecl* m = b.method("问候", {}, nullptr,
                           b.ret(b.call(b.this_expr(), "打招呼")));
  m->is_single_line = true;
  c->members.push_back(m);
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "void_omit_sync_single_line_void_ok",
        r.ok ? "" : dump_diags(r.diags));
}

void test_void_omit_async_call_task_void() {
  // P-3（V-C1 (a)）：异步方法省略，调用得 `任务<空>`（≡ 显式 `: 空`）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(async_method(b, "做事", nullptr, b.block({})));
  auto* call = b.call(b.this_expr(), "做事");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("t", task_tref(b, "空"), call));
  c->members.push_back(
      async_method(b, "用事", b.tref("空"), b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "void_omit_async_call_task_void",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(expr_type(call) != nullptr &&
            expr_type(call)->to_string() == "任务<空>",
        "void_omit_async_call_task_void_type",
        "call did not produce 任务<空>");
}

void test_void_omit_async_call_wrong_task_type_302() {
  // P-3 对照：异步省略的调用结果确为 `任务<空>`，赋给 `任务<整数>`
  // 报 TD-F-302（锁定调用类型，不只“编过”）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(async_method(b, "做事", nullptr, b.block({})));
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("t", task_tref(b, "整数"),
                            b.call(b.this_expr(), "做事")));
  c->members.push_back(
      async_method(b, "用事", b.tref("空"), b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-302"),
        "void_omit_async_call_wrong_task_type_302", dump_diags(r.diags));
}

void test_void_omit_async_await_ok() {
  // P-4：异步省略 + `等待`——`等待` 产出空，编过。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(async_method(b, "做事", nullptr, b.block({})));
  auto* await_expr = b.mk<AwaitExpr>();
  await_expr->operand = b.call(b.this_expr(), "做事");
  std::vector<AstStmt*> body;
  body.push_back(b.expr_stmt(await_expr));
  c->members.push_back(
      async_method(b, "用事", nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "void_omit_async_await_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  check(expr_type(await_expr) != nullptr &&
            expr_type(await_expr)->to_string() == "空",
        "void_omit_async_await_type", "await did not produce 空");
}

void test_void_omit_async_fail_ok() {
  // P-5：异步省略 + `失败(42, ...)` 编过，不触发 TD-F-519。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(async_method(
      b, "流程", nullptr,
      b.block1(fail_stmt(b, b.lit(42), b.lit_str("演示错误")))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok && !has_code(r.diags, "TD-F-519"),
        "void_omit_async_fail_ok", r.ok ? "" : dump_diags(r.diags));
}

void test_void_omit_async_cancel_call_ok() {
  // P-5（取消路径）：异步省略方法内 `任务.取消()` 调用编过。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(task_class_decl(b));
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("t", task_tref(b, "空")));
  body.push_back(b.expr_stmt(b.call(b.ident("t"), "取消")));
  c->members.push_back(
      async_method(b, "流程", nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "void_omit_async_cancel_call_ok",
        r.ok ? "" : dump_diags(r.diags));
}

void test_void_omit_event_forms_ok() {
  // P-6：定义事件 / 事件块省略返回类型已通（回归断言）；类以 活动
  // 为基（自动订阅），故不触发 TD-F-311。
  Builder b;
  AstCompilationUnit* cu_lib = permission_lib_unit(b);
  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  auto* ev = b.mk<DefineEventDecl>();
  ev->name = "点击";
  ev->return_type = nullptr;  // 省略
  c->members.push_back(ev);
  auto* eb = b.mk<EventBlockDecl>();
  eb->target = b.this_expr();
  eb->event_name = "点击";
  eb->return_type = nullptr;  // 省略
  eb->body = b.block({});
  c->members.push_back(eb);
  cu->classes.push_back(c);
  SemaResult r = run_sema(b, {{cu_lib, "活动.t"}, {cu, "主.t"}});
  check(r.ok, "void_omit_event_forms_ok",
        r.ok ? "" : dump_diags(r.diags));
}

void test_void_omit_return_value_308() {
  // N-1（同步）：省略方法内 `返回 42` 报 TD-F-308。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(
      b.method("流程", {}, nullptr, b.block1(b.ret(b.lit(42)))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-308"),
        "void_omit_return_value_308", dump_diags(r.diags));
}

void test_void_omit_async_return_value_308() {
  // N-1（异步，设计稿探针 2）：异步省略方法内 `返回 42` 报 TD-F-308。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(async_method(b, "流程", nullptr,
                                    b.block1(b.ret(b.lit(42)))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-308"),
        "void_omit_async_return_value_308", dump_diags(r.diags));
}

void test_void_omit_explicit_task_void_519_302() {
  // N-2（设计稿探针 3、§2.4 纠正）：异步方法显式写 `: 任务<空>` 不是
  // 省略的等价写法——体无 `返回` 报 TD-F-519（T≠空缺返回），调用得
  // 嵌套任务 `任务<任务<空>>`，赋给 `任务<空>` 报 TD-F-302。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(
      async_method(b, "做事", task_tref(b, "空"), b.block({})));
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("t", task_tref(b, "空"),
                            b.call(b.this_expr(), "做事")));
  c->members.push_back(
      b.method("用事", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-519") &&
            has_code(r.diags, "TD-F-302"),
        "void_omit_explicit_task_void_519_302", dump_diags(r.diags));
}

void test_void_omit_dup_def_301() {
  // N-3（设计稿探针 7）：同名同参 `: 空` vs 省略共存报 TD-F-301
  // 重复定义——两者同一签名。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(b.method("做事", {}, b.tref("空"), b.block({})));
  c->members.push_back(b.method("做事", {}, nullptr, b.block({})));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-301"),
        "void_omit_dup_def_301", dump_diags(r.diags));
}

void test_void_omit_single_line_value_308() {
  // N-4（V-C2 (a)，省略形态）：单行方法 `方法 取数() = 42` 报 TD-F-308，
  // 不再静默丢值。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  MethodDecl* m = b.method("取数", {}, nullptr, b.ret(b.lit(42)));
  m->is_single_line = true;
  c->members.push_back(m);
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-308"),
        "void_omit_single_line_value_308", dump_diags(r.diags));
}

void test_void_omit_single_line_explicit_value_308() {
  // N-4（V-C2 (a)，显式形态）：单行方法 `方法 取数(): 空 = 42`
  // 同样报 TD-F-308——既有洞与省略形态同修。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  MethodDecl* m =
      b.method("取数", {}, b.tref("空"), b.ret(b.lit(42)));
  m->is_single_line = true;
  c->members.push_back(m);
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-308"),
        "void_omit_single_line_explicit_value_308", dump_diags(r.diags));
}

// `@异步方法(独立线程=真/假)` 的 Builder 形态。
Annotation* async_annotation_with_arg(Builder& b, const std::string& arg_name,
                                      AstExpr* value) {
  AnnotationArg arg;
  arg.name = arg_name;
  arg.value = value;
  return b.annotation("异步方法", {arg});
}

BoolLiteral* bool_lit(Builder& b, bool v) {
  auto* lit = b.mk<BoolLiteral>();
  lit->value = v;
  return lit;
}

void test_async_dedicated_thread_true() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  MethodDecl* m = b.method("取数", {}, nullptr, b.block({}));
  m->annotations.push_back(
      async_annotation_with_arg(b, "独立线程", bool_lit(b, true)));
  c->members.push_back(m);
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "async_dedicated_thread_true_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  const Symbol* sym = find_method_symbol(r, "主窗口", "取数");
  check(sym != nullptr && sym->is_async &&
            sym->is_async_dedicated_thread,
        "async_dedicated_thread_true_flag",
        sym == nullptr ? "no symbol" : "flag not set");
}

void test_async_dedicated_thread_false() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  MethodDecl* m = b.method("取数", {}, nullptr, b.block({}));
  m->annotations.push_back(
      async_annotation_with_arg(b, "独立线程", bool_lit(b, false)));
  c->members.push_back(m);
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "async_dedicated_thread_false_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  const Symbol* sym = find_method_symbol(r, "主窗口", "取数");
  check(sym != nullptr && sym->is_async &&
            !sym->is_async_dedicated_thread,
        "async_dedicated_thread_false_flag",
        sym == nullptr ? "no symbol" : "flag wrongly set");
}

void test_async_dedicated_thread_default() {
  // 无参数即默认 `假`。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  MethodDecl* m = b.method("取数", {}, nullptr, b.block({}));
  m->annotations.push_back(b.annotation("异步方法"));
  c->members.push_back(m);
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "async_dedicated_thread_default_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  const Symbol* sym = find_method_symbol(r, "主窗口", "取数");
  check(sym != nullptr && sym->is_async &&
            !sym->is_async_dedicated_thread,
        "async_dedicated_thread_default_flag",
        sym == nullptr ? "no symbol" : "flag wrongly set");
}

void test_async_dedicated_thread_invalid_int() {
  // `独立线程` 的值不是逻辑值（整数）→ TD-F-522。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  MethodDecl* m = b.method("取数", {}, nullptr, b.block({}));
  m->annotations.push_back(
      async_annotation_with_arg(b, "独立线程", b.lit(1)));
  c->members.push_back(m);
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-522"),
        "async_dedicated_thread_invalid_int", dump_diags(r.diags));
}

void test_async_dedicated_thread_invalid_string() {
  // `独立线程` 的值不是逻辑值（字符串 "真" 也不算）→ TD-F-522。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  MethodDecl* m = b.method("取数", {}, nullptr, b.block({}));
  m->annotations.push_back(
      async_annotation_with_arg(b, "独立线程", b.lit_str("真")));
  c->members.push_back(m);
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-522"),
        "async_dedicated_thread_invalid_string", dump_diags(r.diags));
}

void test_async_dedicated_thread_unknown_arg() {
  // 未知参数名 → TD-F-522（不静默忽略，避免拼写错误被当成默认 `假`）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  MethodDecl* m = b.method("取数", {}, nullptr, b.block({}));
  m->annotations.push_back(
      async_annotation_with_arg(b, "未知参数", bool_lit(b, true)));
  c->members.push_back(m);
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-522"),
        "async_dedicated_thread_unknown_arg", dump_diags(r.diags));
}

}  // namespace

// --- Java try-catch-finally (stage-3 W2) -----------------------------------

void test_java_try_single_catch_ok() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  SemaResult r = run_java(
      b,
      {java_try(b, b.block({}),
                {catch_clause(b, {"IOException"}, "e", b.block({}))})},
      bindings);
  check(r.ok, "java_try_single_catch_ok",
        r.ok ? "" : dump_diags(r.diags));
  JavaTryStmt* t = first_try_stmt(r);
  check(t != nullptr && t->catches.size() == 1 &&
            t->catches[0].type_binaries.size() == 1 &&
            t->catches[0].type_binaries[0] == "java/io/IOException",
        "java_try_catch_type_binaries_filled");
}

void test_java_try_multi_catch_ok() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  SemaResult r = run_java(
      b,
      {java_try(b, b.block({}),
                {catch_clause(b, {"IOException", "NullPointerException"},
                              "e", b.block({}))})},
      bindings);
  check(r.ok, "java_try_multi_catch_ok",
        r.ok ? "" : dump_diags(r.diags));
  JavaTryStmt* t = first_try_stmt(r);
  check(t != nullptr && t->catches.size() == 1 &&
            t->catches[0].type_binaries.size() == 2 &&
            t->catches[0].type_binaries[0] == "java/io/IOException" &&
            t->catches[0].type_binaries[1] ==
                "java/lang/NullPointerException",
        "java_try_multi_catch_type_binaries_filled");
}

void test_java_try_finally_ok() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  SemaResult r = run_java(
      b,
      {java_try(b, b.block({}),
                {catch_clause(b, {"IOException"}, "e", b.block({}))},
                b.block({}))},
      bindings);
  check(r.ok, "java_try_finally_ok", r.ok ? "" : dump_diags(r.diags));
}

void test_java_try_unreachable_subtype() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  SemaResult r = run_java(
      b,
      {java_try(b, b.block({}),
                {catch_clause(b, {"Exception"}, "e", b.block({})),
                 catch_clause(b, {"IOException"}, "e", b.block({}))})},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-513"),
        "java_try_unreachable_subtype",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_try_unreachable_equal() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  SemaResult r = run_java(
      b,
      {java_try(b, b.block({}),
                {catch_clause(b, {"IOException"}, "e", b.block({})),
                 catch_clause(b, {"IOException"}, "e", b.block({}))})},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-513"),
        "java_try_unreachable_equal",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_try_multi_duplicate() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  SemaResult r = run_java(
      b,
      {java_try(b, b.block({}),
                {catch_clause(b, {"IOException", "IOException"}, "e",
                              b.block({}))})},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-513"),
        "java_try_multi_duplicate",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_try_catch_unbound() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  SemaResult r = run_java(
      b,
      {java_try(b, b.block({}),
                {catch_clause(b, {"NoSuchException"}, "e", b.block({}))})},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-514"),
        "java_try_catch_unbound",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_try_catch_non_exception() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  SemaResult r = run_java(
      b,
      {java_try(b, b.block({}),
                {catch_clause(b, {"Foo"}, "e", b.block({}))})},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-514"),
        "java_try_catch_non_exception",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_throw_ok() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  SemaResult r = run_java(
      b, {java_try(b, b.block({java_throw(b, java_new(b, "IOException"))}),
                   {catch_clause(b, {"IOException"}, "e", b.block({}))})},
      bindings);
  check(r.ok, "java_throw_ok", r.ok ? "" : dump_diags(r.diags));
}

void test_java_throw_null_ok() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  auto* null_lit = b.mk<NullLiteral>();
  SemaResult r = run_java(
      b, {java_try(b, b.block({java_throw(b, null_lit)}),
                   {catch_clause(b, {"NullPointerException"}, "e",
                                 b.block({}))})},
      bindings);
  check(r.ok, "java_throw_null_ok", r.ok ? "" : dump_diags(r.diags));
}

void test_java_throw_non_exception() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  SemaResult r = run_java(
      b, {java_try(b, b.block({java_throw(b, java_new(b, "Foo"))}),
                   {catch_clause(b, {"IOException"}, "e", b.block({}))})},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-514"),
        "java_throw_non_exception",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_throw_unbound() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  SemaResult r = run_java(
      b, {java_try(b, b.block({java_throw(b, java_new(b, "NoSuch"))}),
                   {catch_clause(b, {"IOException"}, "e", b.block({}))})},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-301") &&
            !has_code(r.diags, "TD-F-514"),
        "java_throw_unbound",
        r.ok ? "no error" : dump_diags(r.diags));
}

// #错误<码> folds to the mapped code (2); unmapped folds to generic 1.
void test_java_error_code_mapped() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  JavaRefExpr* ref = java_error_ref(b, "码");
  SemaResult r = run_java(
      b,
      {java_try(b, b.block({}),
                {catch_clause(b, {"IOException"}, "e",
                              b.block({java_expr_stmt(b, ref)}))})},
      bindings);
  check(r.ok && ref->ref.const_value == "2", "java_error_code_mapped",
        r.ok ? ("const_value=" + ref->ref.const_value)
             : dump_diags(r.diags));
}

void test_java_error_code_unmapped() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  JavaRefExpr* ref = java_error_ref(b, "码");
  SemaResult r = run_java(
      b,
      {java_try(b, b.block({}),
                {catch_clause(b, {"NullPointerException"}, "e",
                              b.block({java_expr_stmt(b, ref)}))})},
      bindings);
  check(r.ok && ref->ref.const_value == "1", "java_error_code_unmapped",
        r.ok ? ("const_value=" + ref->ref.const_value)
             : dump_diags(r.diags));
}

void test_java_error_code_multi() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  JavaRefExpr* ref = java_error_ref(b, "码");
  SemaResult r = run_java(
      b,
      {java_try(b, b.block({}),
                {catch_clause(b, {"IOException", "NullPointerException"},
                              "e", b.block({java_expr_stmt(b, ref)}))})},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-402"),
        "java_error_code_multi",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_error_info_ok() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  JavaRefExpr* ref = java_error_ref(b, "信息");
  SemaResult r = run_java(
      b,
      {java_try(b, b.block({}),
                {catch_clause(b, {"IOException"}, "e",
                              b.block({java_expr_stmt(b, ref)}))})},
      bindings);
  check(r.ok && !ref->ref.binding_id.empty(), "java_error_info_ok",
        r.ok ? ("binding_id=" + ref->ref.binding_id)
             : dump_diags(r.diags));
}

void test_java_error_outside_catch() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  JavaRefExpr* ref = java_error_ref(b, "码");
  SemaResult r = run_java(
      b,
      {java_try(b, b.block({java_expr_stmt(b, ref)}),
                {catch_clause(b, {"IOException"}, "e", b.block({}))})},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-402"),
        "java_error_outside_catch",
        r.ok ? "no error" : dump_diags(r.diags));
}

// --- Java 匿名类/lambda/生命周期覆写 (stage-3 W3) -------------------------

// Java 匿名类/lambda/生命周期覆写绑定：Runnable 与 OnClickListener
// （单方法接口）、View（setOnClickListener）、Worker（类基：work 重载
// + final/static 方法 + 两个构造器）、TwoMethod（双方法接口，负向）、
// FinalBox（final 类，负向）、Bundle/Intent/Configuration（生命周期
// 参数类型）。
BindingTable make_java_bindings() {
  BindingTable t;
  Diagnostics d;
  BindingOptions opts;
  auto add = [&](const std::string& name, const std::string& super,
                 std::vector<ParsedMethod> methods = {},
                 uint16_t flags = 0x0021,
                 std::vector<std::string> interfaces = {}) {
    ParsedClass pc;
    pc.binary_name = name;
    pc.super_name = super;
    pc.interfaces = std::move(interfaces);
    pc.access_flags = flags;
    pc.major = 52;
    pc.methods = std::move(methods);
    pc.sha256 = "test-" + name;
    SourceRef src;
    src.package_path = "test.jar";
    src.entry_path = name + ".class";
    src.major = 52;
    t.AddParsedClass(pc, src, opts, d);
  };
  auto meth = [&](const std::string& name, const std::string& desc,
                  uint16_t flags = 0x0001) {
    ParsedMethod m;
    m.name = name;
    m.descriptor = desc;
    m.access_flags = flags;
    std::vector<JvmTypeRef> params;
    JvmTypeRef ret;
    std::string err;
    if (!ParseMethodDescriptor(desc, &params, &ret, &err)) {
      std::cerr << "bad test descriptor " << desc << "\n";
      std::abort();
    }
    m.param_types = std::move(params);
    m.return_type = ret;
    return m;
  };
  add("java/lang/Object", "");
  add("java/lang/Runnable", "java/lang/Object",
      {meth("run", "()V", 0x0401)}, 0x0601);
  add("android/view/View$OnClickListener", "java/lang/Object",
      {meth("onClick", "(Landroid/view/View;)V", 0x0401)}, 0x0601);
  add("android/view/View", "java/lang/Object",
      {meth("setOnClickListener",
            "(Landroid/view/View$OnClickListener;)V"),
       meth("getContext", "()Landroid/content/Context;")});
  add("com/example/Worker", "java/lang/Object",
      {meth("<init>", "()V"),
       meth("<init>", "(Ljava/lang/Runnable;)V"),
       meth("work", "()V"),
       meth("work", "(I)V"),
       meth("stop", "()V", 0x0011),    // public + final
       meth("helper", "()V", 0x0009),  // public + static
       meth("takeTwo", "(Lcom/example/TwoMethod;)V")});
  add("com/example/TwoMethod", "java/lang/Object",
      {meth("a", "()V", 0x0401), meth("b", "()V", 0x0401)}, 0x0601);
  add("com/example/FinalBox", "java/lang/Object", {}, 0x0031);
  add("android/os/Bundle", "java/lang/Object");
  add("android/content/Intent", "java/lang/Object");
  add("android/content/res/Configuration", "java/lang/Object");
  // 第 3 段 W11 追加（须在表尾：binding_id 是类表序号，前插会改写
  // 既有黄金文件的 bind<N>）。getContext 补在既有 View 条目上。
  add("java/lang/String", "java/lang/Object");
  add("java/lang/CharSequence", "java/lang/Object", {}, 0x0601);
  add("java/lang/Class", "java/lang/Object");
  add("android/content/Context", "java/lang/Object",
      {meth("getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;"),
       meth("getSystemService", "(Ljava/lang/Class;)Ljava/lang/Object;")});
  add("android/widget/TextView", "android/view/View",
      {meth("<init>", "()V"),
       meth("setText", "(Ljava/lang/CharSequence;)V"),
       meth("setText", "(I)V"),
       meth("append", "(Ljava/lang/CharSequence;)V")});
  add("android/view/WindowManager", "java/lang/Object");
  add("android/view/WindowManager$LayoutParams", "java/lang/Object",
      {meth("<init>", "()V"), meth("<init>", "(IIIII)V")});
  // 第二个同名内部类：真 android.jar 里 WindowManager/ViewGroup 等
  // 多个 *$LayoutParams 并存，点号形简单名回退遇歧义 → TD-F-301。
  add("android/view/ViewGroup$LayoutParams", "java/lang/Object",
      {meth("<init>", "()V")});
  // ---- P3-3 拓宽（用户 2026-12-03 定）：17 处多方法监听器接口的夹具
  // 模型（方法集按真实 Android API / 语料站点的覆写集建模；追加在表尾，
  // binding_id 是类表序号，前插会改写既有黄金文件的 bind<N>）。
  // 参数类型桩（空类/接口，仅供描述符决议）。
  add("android/text/Editable", "java/lang/Object", {}, 0x0601);
  add("java/security/cert/X509Certificate", "java/lang/Object");
  add("android/hardware/SensorEvent", "java/lang/Object");
  add("android/hardware/Sensor", "java/lang/Object");
  add("android/location/Location", "java/lang/Object");
  add("android/widget/AdapterView", "java/lang/Object");
  add("android/animation/Animator", "java/lang/Object");
  add("android/view/animation/Animation", "java/lang/Object");
  add("android/view/MotionEvent", "java/lang/Object");
  add("android/view/ScaleGestureDetector", "java/lang/Object");
  add("android/app/Activity", "java/lang/Object");
  add("android/widget/SeekBar", "java/lang/Object");
  // 回调接口（android.jar 真实方法集；LocationListener 的
  // onStatusChanged/onProviderEnabled/onProviderDisabled 在 API 35
  // 是默认方法，语料站点覆写了它们，故建模为默认方法 0x0001；
  // AnimatorListener 另有 2 个默认方法 onAnimationStart/End
  // (Animator, boolean)，站点未覆写，此处不建模）。
  add("android/text/TextWatcher", "java/lang/Object",
      {meth("beforeTextChanged", "(Ljava/lang/CharSequence;III)V", 0x0401),
       meth("onTextChanged", "(Ljava/lang/CharSequence;III)V", 0x0401),
       meth("afterTextChanged", "(Landroid/text/Editable;)V", 0x0401)},
      0x0601);
  add("javax/net/ssl/X509TrustManager", "java/lang/Object",
      {meth("checkClientTrusted",
            "([Ljava/security/cert/X509Certificate;Ljava/lang/String;)V",
            0x0401),
       meth("checkServerTrusted",
            "([Ljava/security/cert/X509Certificate;Ljava/lang/String;)V",
            0x0401),
       meth("getAcceptedIssuers",
            "()[Ljava/security/cert/X509Certificate;", 0x0401)},
      0x0601);
  add("android/hardware/SensorEventListener", "java/lang/Object",
      {meth("onSensorChanged", "(Landroid/hardware/SensorEvent;)V", 0x0401),
       meth("onAccuracyChanged", "(Landroid/hardware/Sensor;I)V", 0x0401)},
      0x0601);
  add("android/location/LocationListener", "java/lang/Object",
      {meth("onLocationChanged", "(Landroid/location/Location;)V", 0x0401),
       meth("onStatusChanged",
            "(Ljava/lang/String;ILandroid/os/Bundle;)V"),
       meth("onProviderEnabled", "(Ljava/lang/String;)V"),
       meth("onProviderDisabled", "(Ljava/lang/String;)V")},
      0x0601);
  add("android/widget/AdapterView$OnItemSelectedListener",
      "java/lang/Object",
      {meth("onItemSelected",
            "(Landroid/widget/AdapterView;Landroid/view/View;IJ)V", 0x0401),
       meth("onNothingSelected", "(Landroid/widget/AdapterView;)V", 0x0401)},
      0x0601);
  add("android/animation/Animator$AnimatorListener", "java/lang/Object",
      {meth("onAnimationStart", "(Landroid/animation/Animator;)V", 0x0401),
       meth("onAnimationEnd", "(Landroid/animation/Animator;)V", 0x0401),
       meth("onAnimationCancel", "(Landroid/animation/Animator;)V", 0x0401),
       meth("onAnimationRepeat", "(Landroid/animation/Animator;)V", 0x0401)},
      0x0601);
  add("android/view/animation/Animation$AnimationListener",
      "java/lang/Object",
      {meth("onAnimationStart", "(Landroid/view/animation/Animation;)V",
            0x0401),
       meth("onAnimationEnd", "(Landroid/view/animation/Animation;)V",
            0x0401),
       meth("onAnimationRepeat", "(Landroid/view/animation/Animation;)V",
            0x0401)},
      0x0601);
  add("android/view/GestureDetector$OnGestureListener", "java/lang/Object",
      {meth("onDown", "(Landroid/view/MotionEvent;)Z", 0x0401),
       meth("onShowPress", "(Landroid/view/MotionEvent;)V", 0x0401),
       meth("onSingleTapUp", "(Landroid/view/MotionEvent;)Z", 0x0401),
       meth("onScroll",
            "(Landroid/view/MotionEvent;Landroid/view/MotionEvent;FF)Z",
            0x0401),
       meth("onLongPress", "(Landroid/view/MotionEvent;)V", 0x0401),
       meth("onFling",
            "(Landroid/view/MotionEvent;Landroid/view/MotionEvent;FF)Z",
            0x0401)},
      0x0601);
  add("android/view/GestureDetector$OnDoubleTapListener", "java/lang/Object",
      {meth("onSingleTapConfirmed", "(Landroid/view/MotionEvent;)Z", 0x0401),
       meth("onDoubleTap", "(Landroid/view/MotionEvent;)Z", 0x0401),
       meth("onDoubleTapEvent", "(Landroid/view/MotionEvent;)Z", 0x0401)},
      0x0601);
  add("android/view/GestureDetector$OnContextClickListener",
      "java/lang/Object",
      {meth("onContextClick", "(Landroid/view/MotionEvent;)Z", 0x0401)},
      0x0601);
  add("android/view/GestureDetector$SimpleOnGestureListener",
      "java/lang/Object",
      {meth("onDown", "(Landroid/view/MotionEvent;)Z"),
       meth("onShowPress", "(Landroid/view/MotionEvent;)V"),
       meth("onSingleTapUp", "(Landroid/view/MotionEvent;)Z"),
       meth("onScroll",
            "(Landroid/view/MotionEvent;Landroid/view/MotionEvent;FF)Z"),
       meth("onLongPress", "(Landroid/view/MotionEvent;)V"),
       meth("onFling",
            "(Landroid/view/MotionEvent;Landroid/view/MotionEvent;FF)Z"),
       meth("onSingleTapConfirmed", "(Landroid/view/MotionEvent;)Z"),
       meth("onDoubleTap", "(Landroid/view/MotionEvent;)Z"),
       meth("onDoubleTapEvent", "(Landroid/view/MotionEvent;)Z"),
       meth("onContextClick", "(Landroid/view/MotionEvent;)Z")},
      0x0021,
      {"android/view/GestureDetector$OnGestureListener",
       "android/view/GestureDetector$OnDoubleTapListener",
       "android/view/GestureDetector$OnContextClickListener"});
  add("android/view/ScaleGestureDetector$OnScaleGestureListener",
      "java/lang/Object",
      {meth("onScale", "(Landroid/view/ScaleGestureDetector;)Z", 0x0401),
       meth("onScaleBegin", "(Landroid/view/ScaleGestureDetector;)Z",
            0x0401),
       meth("onScaleEnd", "(Landroid/view/ScaleGestureDetector;)V", 0x0401)},
      0x0601);
  add("android/os/CountDownTimer", "java/lang/Object",
      {meth("onTick", "(J)V", 0x0401), meth("onFinish", "()V", 0x0401)},
      0x0421);
  add("android/app/Application$ActivityLifecycleCallbacks",
      "java/lang/Object",
      {meth("onActivityCreated",
            "(Landroid/app/Activity;Landroid/os/Bundle;)V", 0x0401),
       meth("onActivityStarted", "(Landroid/app/Activity;)V", 0x0401),
       meth("onActivityResumed", "(Landroid/app/Activity;)V", 0x0401),
       meth("onActivityPaused", "(Landroid/app/Activity;)V", 0x0401),
       meth("onActivityStopped", "(Landroid/app/Activity;)V", 0x0401),
       meth("onActivitySaveInstanceState",
            "(Landroid/app/Activity;Landroid/os/Bundle;)V", 0x0401),
       meth("onActivityDestroyed", "(Landroid/app/Activity;)V", 0x0401)},
      0x0601);
  add("android/widget/SeekBar$OnSeekBarChangeListener", "java/lang/Object",
      {meth("onProgressChanged", "(Landroid/widget/SeekBar;IZ)V", 0x0401),
       meth("onStartTrackingTouch", "(Landroid/widget/SeekBar;)V", 0x0401),
       meth("onStopTrackingTouch", "(Landroid/widget/SeekBar;)V", 0x0401)},
      0x0601);
  // 语料自定义类型（不在 android.jar 内，按语料定义建模）。
  add("com/example/PageView$OnPageChangeListener", "java/lang/Object",
      {meth("onPageChange", "(Landroid/view/View;I)V", 0x0401),
       meth("onPageScrolled", "(IFI)V", 0x0401),
       meth("onPageSelected", "(I)V", 0x0401),
       meth("onPageScrollStateChanged", "(I)V", 0x0401)},
      0x0601);
  add("com/example/FPListener", "java/lang/Object",
      {meth("onAcquired", "()V", 0x0401), meth("onStart", "()V", 0x0401),
       meth("onSuccess", "()V", 0x0401), meth("onFailed", "()V", 0x0401)},
      0x0601);
  add("com/example/DrawerListener", "java/lang/Object",
      {meth("onDrawerSlide", "(Landroid/view/View;F)V", 0x0401),
       meth("onDrawerOpened", "(Landroid/view/View;)V", 0x0401),
       meth("onDrawerClosed", "(Landroid/view/View;)V", 0x0401),
       meth("onDrawerStateChanged", "(I)V", 0x0401)},
      0x0601);
  add("com/example/SimpleDrawerListener", "java/lang/Object",
      {meth("onDrawerSlide", "(Landroid/view/View;F)V"),
       meth("onDrawerOpened", "(Landroid/view/View;)V"),
       meth("onDrawerClosed", "(Landroid/view/View;)V"),
       meth("onDrawerStateChanged", "(I)V")},
      0x0421, {"com/example/DrawerListener"});
  add("com/example/OnItemTouchListener", "java/lang/Object",
      {meth("onInterceptTouchEvent",
            "(Landroid/view/View;Landroid/view/MotionEvent;)Z", 0x0401),
       meth("onTouchEvent",
            "(Landroid/view/View;Landroid/view/MotionEvent;)V", 0x0401),
       meth("onRequestDisallowInterceptTouchEvent", "(Z)V", 0x0401)},
      0x0601);
  add("com/example/SimpleOnItemTouchListener", "java/lang/Object",
      {meth("onInterceptTouchEvent",
            "(Landroid/view/View;Landroid/view/MotionEvent;)Z"),
       meth("onTouchEvent",
            "(Landroid/view/View;Landroid/view/MotionEvent;)V"),
       meth("onRequestDisallowInterceptTouchEvent", "(Z)V")},
      0x0021, {"com/example/OnItemTouchListener"});
  add("com/example/ItemClickListener",
      "com/example/SimpleOnItemTouchListener",
      {meth("onItemClick", "(Landroid/view/View;I)V"),
       meth("onItemLongClick", "(Landroid/view/View;I)V")});
  // 拒收夹具（P3-3 拓宽的边界对照）：PlainBox 为具体类、其方法不在
  // 任何回调接口内；ActionModeLike 为抽象类、含一个具体方法 c1。
  add("com/example/PlainBox", "java/lang/Object",
      {meth("draw", "()V"), meth("measure", "()V")});
  add("com/example/ActionModeLike", "java/lang/Object",
      {meth("a1", "()V", 0x0401), meth("a2", "()V", 0x0401),
       meth("c1", "()V")},
      0x0421);
  return t;
}

JavaVarDecl* java_var_decl(Builder& b, const std::string& type,
                           const std::string& name, AstExpr* init = nullptr) {
  auto* d = b.mk<JavaVarDecl>();
  d->type = b.tref(type);
  d->name = name;
  d->init = init;
  return d;
}

BinaryExpr* java_binary(Builder& b, BinaryOp op, AstExpr* lhs, AstExpr* rhs) {
  auto* e = b.mk<BinaryExpr>();
  e->op = op;
  e->lhs = lhs;
  e->rhs = rhs;
  return e;
}

JavaAnonMethod* java_anon_method(Builder& b, const std::string& name,
                                 std::vector<Param> params,
                                 BlockStmt* body,
                                 const std::string& ret = "void") {
  auto* m = b.mk<JavaAnonMethod>();
  m->modifiers = {"public"};
  m->return_type = b.tref(ret);
  m->name = name;
  m->params = std::move(params);
  m->body = body;
  return m;
}

// 数组类型引用（X509Certificate[] 等）与带 TypeRef 返回的匿名方法。
TypeRef* tref_array(Builder& b, const std::string& elem) {
  auto* t = b.mk<TypeRef>();
  t->array_element = b.tref(elem);
  return t;
}

JavaAnonMethod* java_anon_method_ret(Builder& b, const std::string& name,
                                     std::vector<Param> params,
                                     BlockStmt* body, TypeRef* ret) {
  auto* m = b.mk<JavaAnonMethod>();
  m->modifiers = {"public"};
  m->return_type = ret;
  m->name = name;
  m->params = std::move(params);
  m->body = body;
  return m;
}

JavaNewExpr* java_anon_new(Builder& b, const std::string& type,
                           std::vector<JavaAnonMethod*> methods,
                           std::vector<AstExpr*> args = {}) {
  auto* e = b.mk<JavaNewExpr>();
  e->type = b.tref(type);
  e->args = std::move(args);
  e->is_anonymous = true;
  e->anon_methods = std::move(methods);
  return e;
}

JavaLambdaExpr::LambdaParam lambda_param(Builder& b, const std::string& name,
                                        const std::string& type = "") {
  JavaLambdaExpr::LambdaParam p;
  p.name = name;
  p.type = type.empty() ? nullptr : b.tref(type);
  return p;
}

JavaLambdaExpr* java_lambda_expr(
    Builder& b, std::vector<JavaLambdaExpr::LambdaParam> params,
    AstExpr* body_expr) {
  auto* e = b.mk<JavaLambdaExpr>();
  e->params = std::move(params);
  e->body_expr = body_expr;
  return e;
}

JavaLambdaExpr* java_lambda_block(
    Builder& b, std::vector<JavaLambdaExpr::LambdaParam> params,
    BlockStmt* body_block) {
  auto* e = b.mk<JavaLambdaExpr>();
  e->params = std::move(params);
  e->body_block = body_block;
  return e;
}

JavaRefExpr* java_ref_name(Builder& b, const std::string& name) {
  auto* e = b.mk<JavaRefExpr>();
  e->ref.kind = CodeRefKind::Name;
  e->ref.text = name;
  return e;
}

JavaLifecycleMethod* java_lifecycle(
    Builder& b, const std::string& name, std::vector<Param> params,
    BlockStmt* body, std::vector<std::string> modifiers = {"protected"},
    const std::string& ret = "void") {
  auto* m = b.mk<JavaLifecycleMethod>();
  m->modifiers = std::move(modifiers);
  m->return_type = b.tref(ret);
  m->name = name;
  m->params = std::move(params);
  m->body = body;
  return m;
}

// run_java 的变体：类带一个文本字段（#引用点捕获测试用）。
SemaResult run_java_field(Builder& b, std::vector<AstStmt*> stmts,
                          BindingTable& bindings) {
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  VarDecl* field_decl = b.var_decl("标题", b.tref("文本"));
  field_decl->is_field = true;
  c->members.push_back(field_decl);
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(stmts))));
  cu->classes.push_back(c);
  return run_sema_with_bindings(b, {{cu, "主.t"}}, bindings);
}

// 在 Activity 派生类的方法体 @code 块内跑生命周期声明（方法体形态）。
SemaResult run_lifecycle_body(Builder& b, std::vector<AstStmt*> stmts,
                              BindingTable& bindings,
                              bool with_title_field = false) {
  AstCompilationUnit* cu_lib = permission_lib_unit(b);
  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  if (with_title_field) {
    VarDecl* field_decl = b.var_decl("标题", b.tref("文本"));
    field_decl->is_field = true;
    c->members.push_back(field_decl);
  }
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(stmts))));
  cu->classes.push_back(c);
  return run_sema_with_bindings(b, {{cu_lib, "活动.t"}, {cu, "主.t"}},
                                bindings);
}

// 在 Activity 派生类的类体 @code 块内跑生命周期声明（类体形态）。
SemaResult run_lifecycle_class(Builder& b, std::vector<AstStmt*> members,
                               BindingTable& bindings) {
  AstCompilationUnit* cu_lib = permission_lib_unit(b);
  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  for (AstStmt* m : members) c->members.push_back(m);
  cu->classes.push_back(c);
  return run_sema_with_bindings(b, {{cu_lib, "活动.t"}, {cu, "主.t"}},
                                bindings);
}

void test_java_anon_runnable_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaNewExpr* nw = java_anon_new(
      b, "Runnable", {java_anon_method(b, "run", {}, b.block({}))});
  SemaResult r = run_java(b, {java_expr_stmt(b, nw)}, bindings);
  check(r.ok, "java_anon_runnable_ok",
        r.ok ? "" : dump_diags(r.diags));
  check(nw->anon_base_binary == "java/lang/Runnable" &&
            nw->anon_method_name == "run" &&
            nw->anon_method_descriptor == "()V" &&
            nw->anon_captures.empty(),
        "java_anon_runnable_writeback",
        nw->anon_base_binary + "/" + nw->anon_method_name + "/" +
            nw->anon_method_descriptor);
}

void test_java_anon_onclick_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // 语料主形态：内部类用点号拼写（View.OnClickListener），须经
  // simple_name 解析（resolve_java_type_name 的 W3 修复）。
  JavaNewExpr* nw = java_anon_new(
      b, "View.OnClickListener",
      {java_anon_method(b, "onClick",
                        params_of(b.param("v", b.tref("View"))),
                        b.block({}))});
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "View", "view", java_new(b, "View")),
       java_expr_stmt(
           b, b.call(b.ident("view"), "setOnClickListener", {nw}))},
      bindings);
  check(r.ok, "java_anon_onclick_ok", r.ok ? "" : dump_diags(r.diags));
  check(nw->anon_base_binary == "android/view/View$OnClickListener" &&
            nw->anon_method_name == "onClick" &&
            nw->anon_method_descriptor == "(Landroid/view/View;)V",
        "java_anon_onclick_writeback",
        nw->anon_base_binary + "/" + nw->anon_method_name + "/" +
            nw->anon_method_descriptor);
}

void test_java_anon_multi_method_interface_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaNewExpr* nw = java_anon_new(
      b, "TwoMethod",
      {java_anon_method(b, "a", {}, b.block({})),
       java_anon_method(b, "b", {}, b.block({}))});
  SemaResult r = run_java(b, {java_expr_stmt(b, nw)}, bindings);
  check(r.ok, "java_anon_multi_method_interface_ok",
        r.ok ? "" : dump_diags(r.diags));
  check(nw->anon_method_targets.size() == 2,
        "java_anon_multi_method_interface_ok_targets",
        std::to_string(nw->anon_method_targets.size()));
}

// P3-3 拓宽辅助：跑一个匿名类 new 表达式，断言接受并核对逐方法写回。
JavaNewExpr* expect_anon_ok(Builder& b, BindingTable& bindings,
                            const std::string& type,
                            std::vector<JavaAnonMethod*> methods,
                            const std::string& test_name) {
  JavaNewExpr* nw = java_anon_new(b, type, std::move(methods));
  SemaResult r = run_java(b, {java_expr_stmt(b, nw)}, bindings);
  check(r.ok, test_name, r.ok ? "" : dump_diags(r.diags));
  check(nw->anon_method_targets.size() == nw->anon_methods.size(),
        test_name + "_targets",
        std::to_string(nw->anon_method_targets.size()) + " vs " +
            std::to_string(nw->anon_methods.size()));
  return nw;
}

void expect_anon_reject(Builder& b, BindingTable& bindings,
                        const std::string& type,
                        std::vector<JavaAnonMethod*> methods,
                        const std::string& test_name) {
  SemaResult r = run_java(
      b, {java_expr_stmt(b, java_anon_new(b, type, std::move(methods)))},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-510"), test_name,
        r.ok ? "no error" : dump_diags(r.diags));
}

// ---- P3-3 拓宽：17 处多方法监听器接口逐处接受覆盖 -------------------------
// 方法集按语料站点实际覆写集建模（见 stage3/W0-PROBE-REPORT.md §2.2）。

void test_java_anon_textwatcher_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  expect_anon_ok(
      b, bindings, "TextWatcher",
      {java_anon_method(b, "beforeTextChanged",
                        params_of(b.param("s", b.tref("CharSequence")),
                                  b.param("start", b.tref("int")),
                                  b.param("count", b.tref("int")),
                                  b.param("after", b.tref("int"))),
                        b.block({})),
       java_anon_method(b, "onTextChanged",
                        params_of(b.param("s", b.tref("CharSequence")),
                                  b.param("start", b.tref("int")),
                                  b.param("before", b.tref("int")),
                                  b.param("count", b.tref("int"))),
                        b.block({})),
       java_anon_method(b, "afterTextChanged",
                        params_of(b.param("s", b.tref("Editable"))),
                        b.block({}))},
      "java_anon_textwatcher_ok");
}

void test_java_anon_x509trustmanager_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  expect_anon_ok(
      b, bindings, "X509TrustManager",
      {java_anon_method(b, "checkClientTrusted",
                        params_of(b.param("chain",
                                          tref_array(b, "X509Certificate")),
                                  b.param("authType", b.tref("String"))),
                        b.block({})),
       java_anon_method(b, "checkServerTrusted",
                        params_of(b.param("chain",
                                          tref_array(b, "X509Certificate")),
                                  b.param("authType", b.tref("String"))),
                        b.block({})),
       java_anon_method_ret(b, "getAcceptedIssuers", {},
                            b.block({}),
                            tref_array(b, "X509Certificate"))},
      "java_anon_x509trustmanager_ok");
}

void test_java_anon_sensoreventlistener_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  expect_anon_ok(
      b, bindings, "SensorEventListener",
      {java_anon_method(b, "onSensorChanged",
                        params_of(b.param("event", b.tref("SensorEvent"))),
                        b.block({})),
       java_anon_method(b, "onAccuracyChanged",
                        params_of(b.param("sensor", b.tref("Sensor")),
                                  b.param("accuracy", b.tref("int"))),
                        b.block({}))},
      "java_anon_sensoreventlistener_ok");
}

void test_java_anon_locationlistener_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // onLocationChanged 是唯一抽象方法；其余 3 个是 API 35 默认方法，
  // 语料站点覆写了它们——接口规则须允许覆写默认方法。
  expect_anon_ok(
      b, bindings, "LocationListener",
      {java_anon_method(b, "onLocationChanged",
                        params_of(b.param("location", b.tref("Location"))),
                        b.block({})),
       java_anon_method(b, "onStatusChanged",
                        params_of(b.param("provider", b.tref("String")),
                                  b.param("status", b.tref("int")),
                                  b.param("extras", b.tref("Bundle"))),
                        b.block({})),
       java_anon_method(b, "onProviderEnabled",
                        params_of(b.param("provider", b.tref("String"))),
                        b.block({})),
       java_anon_method(b, "onProviderDisabled",
                        params_of(b.param("provider", b.tref("String"))),
                        b.block({}))},
      "java_anon_locationlistener_ok");
}

void test_java_anon_onitemselectedlistener_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  expect_anon_ok(
      b, bindings, "AdapterView.OnItemSelectedListener",
      {java_anon_method(b, "onItemSelected",
                        params_of(b.param("p1", b.tref("AdapterView")),
                                  b.param("p2", b.tref("View")),
                                  b.param("p3", b.tref("int")),
                                  b.param("p4", b.tref("long"))),
                        b.block({})),
       java_anon_method(b, "onNothingSelected",
                        params_of(b.param("p1", b.tref("AdapterView"))),
                        b.block({}))},
      "java_anon_onitemselectedlistener_ok");
}

void test_java_anon_animatorlistener_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  expect_anon_ok(
      b, bindings, "Animator.AnimatorListener",
      {java_anon_method(b, "onAnimationStart",
                        params_of(b.param("p1", b.tref("Animator"))),
                        b.block({})),
       java_anon_method(b, "onAnimationEnd",
                        params_of(b.param("p1", b.tref("Animator"))),
                        b.block({})),
       java_anon_method(b, "onAnimationCancel",
                        params_of(b.param("p1", b.tref("Animator"))),
                        b.block({})),
       java_anon_method(b, "onAnimationRepeat",
                        params_of(b.param("p1", b.tref("Animator"))),
                        b.block({}))},
      "java_anon_animatorlistener_ok");
}

void test_java_anon_animationlistener_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  expect_anon_ok(
      b, bindings, "Animation.AnimationListener",
      {java_anon_method(b, "onAnimationStart",
                        params_of(b.param("p1", b.tref("Animation"))),
                        b.block({})),
       java_anon_method(b, "onAnimationEnd",
                        params_of(b.param("p1", b.tref("Animation"))),
                        b.block({})),
       java_anon_method(b, "onAnimationRepeat",
                        params_of(b.param("p1", b.tref("Animation"))),
                        b.block({}))},
      "java_anon_animationlistener_ok");
}

void test_java_anon_simpleongesturelistener_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // 具体类基：4 个方法全是基类所实现的回调接口
  // （OnGestureListener / OnDoubleTapListener）的方法。
  expect_anon_ok(
      b, bindings, "GestureDetector.SimpleOnGestureListener",
      {java_anon_method(b, "onSingleTapConfirmed",
                        params_of(b.param("e", b.tref("MotionEvent"))),
                        b.block({}), "boolean"),
       java_anon_method(b, "onDoubleTap",
                        params_of(b.param("e", b.tref("MotionEvent"))),
                        b.block({}), "boolean"),
       java_anon_method(b, "onScroll",
                        params_of(b.param("e1", b.tref("MotionEvent")),
                                  b.param("e2", b.tref("MotionEvent")),
                                  b.param("distanceX", b.tref("float")),
                                  b.param("distanceY", b.tref("float"))),
                        b.block({}), "boolean"),
       java_anon_method(b, "onFling",
                        params_of(b.param("e1", b.tref("MotionEvent")),
                                  b.param("e2", b.tref("MotionEvent")),
                                  b.param("p3", b.tref("float")),
                                  b.param("p4", b.tref("float"))),
                        b.block({}), "boolean")},
      "java_anon_simpleongesturelistener_ok");
}

void test_java_anon_simpledrawerlistener_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // 抽象适配类基：无未实现抽象方法，2 个方法全是 DrawerListener
  // 接口方法。
  expect_anon_ok(
      b, bindings, "SimpleDrawerListener",
      {java_anon_method(b, "onDrawerOpened",
                        params_of(b.param("drawerView", b.tref("View"))),
                        b.block({})),
       java_anon_method(b, "onDrawerClosed",
                        params_of(b.param("drawerView", b.tref("View"))),
                        b.block({}))},
      "java_anon_simpledrawerlistener_ok");
}

void test_java_anon_onpagechangelistener_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  expect_anon_ok(
      b, bindings, "PageView.OnPageChangeListener",
      {java_anon_method(b, "onPageChange",
                        params_of(b.param("view", b.tref("View")),
                                  b.param("position", b.tref("int"))),
                        b.block({})),
       java_anon_method(b, "onPageScrolled",
                        params_of(b.param("position", b.tref("int")),
                                  b.param("positionOffset", b.tref("float")),
                                  b.param("positionOffsetPixels",
                                          b.tref("int"))),
                        b.block({})),
       java_anon_method(b, "onPageSelected",
                        params_of(b.param("position", b.tref("int"))),
                        b.block({})),
       java_anon_method(b, "onPageScrollStateChanged",
                        params_of(b.param("state", b.tref("int"))),
                        b.block({}))},
      "java_anon_onpagechangelistener_ok");
}

void test_java_anon_onscalegesturelistener_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  expect_anon_ok(
      b, bindings, "ScaleGestureDetector.OnScaleGestureListener",
      {java_anon_method(b, "onScale",
                        params_of(b.param("detector",
                                          b.tref("ScaleGestureDetector"))),
                        b.block({}), "boolean"),
       java_anon_method(b, "onScaleBegin",
                        params_of(b.param("detector",
                                          b.tref("ScaleGestureDetector"))),
                        b.block({}), "boolean"),
       java_anon_method(b, "onScaleEnd",
                        params_of(b.param("detector",
                                          b.tref("ScaleGestureDetector"))),
                        b.block({}))},
      "java_anon_onscalegesturelistener_ok");
}

void test_java_anon_countdowntimer_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  expect_anon_ok(
      b, bindings, "CountDownTimer",
      {java_anon_method(b, "onTick",
                        params_of(b.param("p1", b.tref("long"))),
                        b.block({})),
       java_anon_method(b, "onFinish", {}, b.block({}))},
      "java_anon_countdowntimer_ok");
}

void test_java_anon_ongesturelistener_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  expect_anon_ok(
      b, bindings, "GestureDetector.OnGestureListener",
      {java_anon_method(b, "onDown",
                        params_of(b.param("e", b.tref("MotionEvent"))),
                        b.block({}), "boolean"),
       java_anon_method(b, "onShowPress",
                        params_of(b.param("e", b.tref("MotionEvent"))),
                        b.block({})),
       java_anon_method(b, "onSingleTapUp",
                        params_of(b.param("e", b.tref("MotionEvent"))),
                        b.block({}), "boolean"),
       java_anon_method(b, "onScroll",
                        params_of(b.param("e1", b.tref("MotionEvent")),
                                  b.param("e2", b.tref("MotionEvent")),
                                  b.param("distanceX", b.tref("float")),
                                  b.param("distanceY", b.tref("float"))),
                        b.block({}), "boolean"),
       java_anon_method(b, "onLongPress",
                        params_of(b.param("e", b.tref("MotionEvent"))),
                        b.block({})),
       java_anon_method(b, "onFling",
                        params_of(b.param("e1", b.tref("MotionEvent")),
                                  b.param("e2", b.tref("MotionEvent")),
                                  b.param("velocityX", b.tref("float")),
                                  b.param("velocityY", b.tref("float"))),
                        b.block({}), "boolean")},
      "java_anon_ongesturelistener_ok");
}

void test_java_anon_fplistener_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  expect_anon_ok(
      b, bindings, "FPListener",
      {java_anon_method(b, "onAcquired", {}, b.block({})),
       java_anon_method(b, "onStart", {}, b.block({})),
       java_anon_method(b, "onSuccess", {}, b.block({})),
       java_anon_method(b, "onFailed", {}, b.block({}))},
      "java_anon_fplistener_ok");
}

void test_java_anon_activitylifecyclecallbacks_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  expect_anon_ok(
      b, bindings, "ActivityLifecycleCallbacks",
      {java_anon_method(b, "onActivityCreated",
                        params_of(b.param("activity", b.tref("Activity")),
                                  b.param("savedInstanceState",
                                          b.tref("Bundle"))),
                        b.block({})),
       java_anon_method(b, "onActivityStarted",
                        params_of(b.param("activity", b.tref("Activity"))),
                        b.block({})),
       java_anon_method(b, "onActivityResumed",
                        params_of(b.param("activity", b.tref("Activity"))),
                        b.block({})),
       java_anon_method(b, "onActivityPaused",
                        params_of(b.param("activity", b.tref("Activity"))),
                        b.block({})),
       java_anon_method(b, "onActivityStopped",
                        params_of(b.param("activity", b.tref("Activity"))),
                        b.block({})),
       java_anon_method(b, "onActivitySaveInstanceState",
                        params_of(b.param("activity", b.tref("Activity")),
                                  b.param("outState", b.tref("Bundle"))),
                        b.block({})),
       java_anon_method(b, "onActivityDestroyed",
                        params_of(b.param("activity", b.tref("Activity"))),
                        b.block({}))},
      "java_anon_activitylifecyclecallbacks_ok");
}

void test_java_anon_onseekbarchangelistener_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  expect_anon_ok(
      b, bindings, "SeekBar.OnSeekBarChangeListener",
      {java_anon_method(b, "onProgressChanged",
                        params_of(b.param("p1", b.tref("SeekBar")),
                                  b.param("p2", b.tref("int")),
                                  b.param("p3", b.tref("boolean"))),
                        b.block({})),
       java_anon_method(b, "onStartTrackingTouch",
                        params_of(b.param("p1", b.tref("SeekBar"))),
                        b.block({})),
       java_anon_method(b, "onStopTrackingTouch",
                        params_of(b.param("p1", b.tref("SeekBar"))),
                        b.block({}))},
      "java_anon_onseekbarchangelistener_ok");
}

// ---- P3-3 拓宽：TD-F-510 仍有拒收覆盖（非回调匿名类）--------------------

void test_java_anon_two_methods_one_abstract() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // Runnable 只有 1 个抽象方法，匿名类写 2 个方法 → 覆盖不匹配。
  expect_anon_reject(
      b, bindings, "Runnable",
      {java_anon_method(b, "run", {}, b.block({})),
       java_anon_method(b, "extra", {}, b.block({}))},
      "java_anon_two_methods_one_abstract");
}

void test_java_anon_plainbox_multi_reject() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // 具体类基多方法：draw/measure 不在任何回调接口内 → TD-F-510
  // （View.onDraw 等同形）。
  expect_anon_reject(
      b, bindings, "PlainBox",
      {java_anon_method(b, "draw", {}, b.block({})),
       java_anon_method(b, "measure", {}, b.block({}))},
      "java_anon_plainbox_multi_reject");
}

void test_java_anon_actionmodelike_multi_reject() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // 抽象类基多方法：c1 是具体方法，不在允许集内 → TD-F-510
  // （语料 ActionMode 站点同形：12 个抽象方法 + 1 个具体方法）。
  expect_anon_reject(
      b, bindings, "ActionModeLike",
      {java_anon_method(b, "a1", {}, b.block({})),
       java_anon_method(b, "a2", {}, b.block({})),
       java_anon_method(b, "c1", {}, b.block({}))},
      "java_anon_actionmodelike_multi_reject");
}

void test_java_anon_simpleongesture_non_interface_reject() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // 具体类基多方法：foo 不在基类实现的任何回调接口内 → TD-F-510。
  expect_anon_reject(
      b, bindings, "GestureDetector.SimpleOnGestureListener",
      {java_anon_method(b, "onScroll",
                        params_of(b.param("e1", b.tref("MotionEvent")),
                                  b.param("e2", b.tref("MotionEvent")),
                                  b.param("distanceX", b.tref("float")),
                                  b.param("distanceY", b.tref("float"))),
                        b.block({}), "boolean"),
       java_anon_method(b, "foo", {}, b.block({}))},
      "java_anon_simpleongesture_non_interface_reject");
}

void test_java_anon_itemclicklistener_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // 名字白名单（用户 2026-12-03 定）：ItemClickListener 是具体自定义类，
  // onItemClick/onItemLongClick 是它自身的具体钩子方法，不在任何回调
  // 接口内；结构上与 View.onDraw 等无法区分，结构规则仍拒，白名单按
  // 简单名放行（见 sema.cpp is_anon_class_name_whitelisted）。
  expect_anon_ok(
      b, bindings, "ItemClickListener",
      {java_anon_method(b, "onItemClick",
                        params_of(b.param("v", b.tref("View")),
                                  b.param("p", b.tref("int"))),
                        b.block({})),
       java_anon_method(b, "onItemLongClick",
                        params_of(b.param("v", b.tref("View")),
                                  b.param("p", b.tref("int"))),
                        b.block({}))},
      "java_anon_itemclicklistener_ok");
}

void test_java_anon_itemclicklistener_non_chain_reject() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // 白名单只取消“须属回调接口”这一条：不在链上的方法仍报 TD-F-510
  // （白名单不会放行凭空捏造的方法）。
  expect_anon_reject(
      b, bindings, "ItemClickListener",
      {java_anon_method(b, "onItemClick",
                        params_of(b.param("v", b.tref("View")),
                                  b.param("p", b.tref("int"))),
                        b.block({})),
       java_anon_method(b, "foo", {}, b.block({}))},
      "java_anon_itemclicklistener_non_chain_reject");
}

void test_java_anon_multi_method_interface() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  SemaResult r = run_java(
      b,
      {java_expr_stmt(b, java_anon_new(
                            b, "TwoMethod",
                            {java_anon_method(b, "a", {}, b.block({}))}))},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-510"),
        "java_anon_multi_method_interface",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_anon_signature_mismatch_name() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  SemaResult r = run_java(
      b,
      {java_expr_stmt(b, java_anon_new(
                            b, "Runnable",
                            {java_anon_method(b, "execute", {},
                                             b.block({}))}))},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-510"),
        "java_anon_signature_mismatch_name",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_anon_signature_mismatch_params() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  SemaResult r = run_java(
      b,
      {java_expr_stmt(b, java_anon_new(
                            b, "Runnable",
                            {java_anon_method(
                                b, "run",
                                params_of(b.param("x", b.tref("int"))),
                                b.block({}))}))},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-510"),
        "java_anon_signature_mismatch_params",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_anon_final_base() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  SemaResult r = run_java(
      b,
      {java_expr_stmt(b, java_anon_new(
                            b, "FinalBox",
                            {java_anon_method(b, "run", {}, b.block({}))}))},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-510"),
        "java_anon_final_base",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_anon_class_base_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaNewExpr* nw = java_anon_new(
      b, "Worker", {java_anon_method(b, "work", {}, b.block({}))});
  SemaResult r = run_java(b, {java_expr_stmt(b, nw)}, bindings);
  check(r.ok, "java_anon_class_base_ok",
        r.ok ? "" : dump_diags(r.diags));
  check(nw->anon_base_binary == "com/example/Worker" &&
            nw->anon_method_name == "work" &&
            nw->anon_method_descriptor == "()V",
        "java_anon_class_base_writeback",
        nw->anon_base_binary + "/" + nw->anon_method_name + "/" +
            nw->anon_method_descriptor);
}

void test_java_anon_class_base_overload_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaNewExpr* nw = java_anon_new(
      b, "Worker",
      {java_anon_method(b, "work", params_of(b.param("x", b.tref("int"))),
                        b.block({}))});
  SemaResult r = run_java(b, {java_expr_stmt(b, nw)}, bindings);
  check(r.ok, "java_anon_class_base_overload_ok",
        r.ok ? "" : dump_diags(r.diags));
  check(nw->anon_method_name == "work" &&
            nw->anon_method_descriptor == "(I)V",
        "java_anon_class_base_overload_writeback",
        nw->anon_method_descriptor);
}

void test_java_anon_class_base_no_such_method() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  SemaResult r = run_java(
      b,
      {java_expr_stmt(b, java_anon_new(
                            b, "Worker",
                            {java_anon_method(b, "nope", {}, b.block({}))}))},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-510"),
        "java_anon_class_base_no_such_method",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_anon_class_base_final_method() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  SemaResult r = run_java(
      b,
      {java_expr_stmt(b, java_anon_new(
                            b, "Worker",
                            {java_anon_method(b, "stop", {}, b.block({}))}))},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-510"),
        "java_anon_class_base_final_method",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_anon_class_base_static_method() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  SemaResult r = run_java(
      b,
      {java_expr_stmt(b, java_anon_new(
                            b, "Worker",
                            {java_anon_method(b, "helper", {},
                                             b.block({}))}))},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-510"),
        "java_anon_class_base_static_method",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_anon_nesting_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaNewExpr* inner = java_anon_new(
      b, "Runnable", {java_anon_method(b, "run", {}, b.block({}))});
  JavaNewExpr* outer = java_anon_new(
      b, "Runnable",
      {java_anon_method(b, "run", {}, b.block({java_expr_stmt(b, inner)}))});
  SemaResult r = run_java(b, {java_expr_stmt(b, outer)}, bindings);
  check(r.ok, "java_anon_nesting_ok", r.ok ? "" : dump_diags(r.diags));
}

void test_java_anon_nesting_too_deep() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaNewExpr* inner = java_anon_new(
      b, "Runnable", {java_anon_method(b, "run", {}, b.block({}))});
  JavaNewExpr* mid = java_anon_new(
      b, "Runnable",
      {java_anon_method(b, "run", {}, b.block({java_expr_stmt(b, inner)}))});
  JavaNewExpr* outer = java_anon_new(
      b, "Runnable",
      {java_anon_method(b, "run", {}, b.block({java_expr_stmt(b, mid)}))});
  SemaResult r = run_java(b, {java_expr_stmt(b, outer)}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-510"),
        "java_anon_nesting_too_deep",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_anon_capture_readonly_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaNewExpr* nw = java_anon_new(
      b, "Runnable",
      {java_anon_method(
          b, "run", {},
          b.block({java_var_decl(b, "int", "y",
                                 java_binary(b, BinaryOp::Add, b.ident("x"),
                                             b.lit(1)))}))});
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "int", "x", b.lit(5)), java_expr_stmt(b, nw)},
      bindings);
  check(r.ok, "java_anon_capture_readonly_ok",
        r.ok ? "" : dump_diags(r.diags));
  check(nw->anon_captures.size() == 1 &&
            !nw->anon_captures[0].is_ref &&
            nw->anon_captures[0].name == "x" &&
            nw->anon_captures[0].field_name == "__cap_x",
        "java_anon_capture_readonly_writeback",
        "captures=" + std::to_string(nw->anon_captures.size()));
}

void test_java_anon_capture_none_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaNewExpr* nw = java_anon_new(
      b, "Runnable",
      {java_anon_method(
          b, "run", {}, b.block({java_var_decl(b, "int", "y", b.lit(1))}))});
  SemaResult r = run_java(b, {java_expr_stmt(b, nw)}, bindings);
  check(r.ok, "java_anon_capture_none_ok",
        r.ok ? "" : dump_diags(r.diags));
  check(nw->anon_captures.empty(), "java_anon_capture_none_writeback",
        "captures=" + std::to_string(nw->anon_captures.size()));
}

void test_java_anon_capture_ref_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaNewExpr* nw = java_anon_new(
      b, "Runnable",
      {java_anon_method(
          b, "run", {}, b.block({java_expr_stmt(b, java_ref_name(b, "标题"))}))});
  SemaResult r = run_java_field(b, {java_expr_stmt(b, nw)}, bindings);
  check(r.ok, "java_anon_capture_ref_ok",
        r.ok ? "" : dump_diags(r.diags));
  check(nw->anon_captures.size() == 1 &&
            nw->anon_captures[0].is_ref &&
            nw->anon_captures[0].field_name == "__capref_0",
        "java_anon_capture_ref_writeback",
        "captures=" + std::to_string(nw->anon_captures.size()));
  // D-INT-65 (Direction B): #引用点捕获的合成字段类型为包围类
  // （示例.主窗口），而非字段类型（文本）——创建点传包围实例。
  const Type* cap_type =
      static_cast<const Type*>(nw->anon_captures[0].type);
  check(nw->anon_captures.size() == 1 && cap_type != nullptr &&
            cap_type->qualified_name == "示例.主窗口",
        "java_anon_capture_ref_type_enclosing",
        "capture type=" + (cap_type != nullptr
                               ? cap_type->qualified_name
                               : std::string("null")));
}

void test_java_anon_capture_local_shadow() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaNewExpr* nw = java_anon_new(
      b, "Runnable",
      {java_anon_method(
          b, "run", {},
          b.block({java_var_decl(b, "int", "x", b.lit(1)),
                   java_var_decl(b, "int", "y", b.ident("x"))}))});
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "int", "x", b.lit(5)), java_expr_stmt(b, nw)},
      bindings);
  check(r.ok, "java_anon_capture_local_shadow",
        r.ok ? "" : dump_diags(r.diags));
  check(nw->anon_captures.empty(), "java_anon_capture_local_shadow_writeback",
        "captures=" + std::to_string(nw->anon_captures.size()));
}

void test_java_anon_capture_writeback() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaNewExpr* nw = java_anon_new(
      b, "Runnable",
      {java_anon_method(
          b, "run", {},
          b.block({java_expr_stmt(
              b, java_binary(b, BinaryOp::Assign, b.ident("x"), b.lit(6)))}))});
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "int", "x", b.lit(5)), java_expr_stmt(b, nw)},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-510"),
        "java_anon_capture_writeback",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_anon_capture_post_assign() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaNewExpr* nw = java_anon_new(
      b, "Runnable",
      {java_anon_method(
          b, "run", {},
          b.block({java_var_decl(b, "int", "y", b.ident("x"))}))});
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "int", "x", b.lit(5)), java_expr_stmt(b, nw),
       java_expr_stmt(
           b, java_binary(b, BinaryOp::Assign, b.ident("x"), b.lit(6)))},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-510"),
        "java_anon_capture_post_assign",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_this_in_anon_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaNewExpr* nw = java_anon_new(
      b, "Runnable",
      {java_anon_method(
          b, "run", {}, b.block({java_expr_stmt(b, b.ident("this"))}))});
  SemaResult r = run_java(b, {java_expr_stmt(b, nw)}, bindings);
  check(r.ok, "java_this_in_anon_ok", r.ok ? "" : dump_diags(r.diags));
}

void test_java_super_as_value() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  SemaResult r = run_java(
      b, {java_var_decl(b, "Object", "o", b.ident("super"))}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-301"), "java_super_as_value",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_lambda_call_arg_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLambdaExpr* lam = java_lambda_expr(
      b, {lambda_param(b, "v", "View")}, b.ident("v"));
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "View", "view", java_new(b, "View")),
       java_expr_stmt(
           b, b.call(b.ident("view"), "setOnClickListener", {lam}))},
      bindings);
  check(r.ok, "java_lambda_call_arg_ok",
        r.ok ? "" : dump_diags(r.diags));
  check(lam->lambda_target_binary == "android/view/View$OnClickListener" &&
            lam->lambda_method_name == "onClick" &&
            lam->lambda_method_descriptor == "(Landroid/view/View;)V",
        "java_lambda_call_arg_writeback",
        lam->lambda_target_binary + "/" + lam->lambda_method_name + "/" +
            lam->lambda_method_descriptor);
}

void test_java_lambda_call_arg_untyped_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  IdentifierExpr* body_ident = b.ident("v");
  JavaLambdaExpr* lam =
      java_lambda_expr(b, {lambda_param(b, "v")}, body_ident);
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "View", "view", java_new(b, "View")),
       java_expr_stmt(
           b, b.call(b.ident("view"), "setOnClickListener", {lam}))},
      bindings);
  const Symbol* sym = expr_symbol(body_ident);
  check(r.ok && sym != nullptr && sym->type != nullptr &&
            sym->type->qualified_name == "android.view.View",
        "java_lambda_call_arg_untyped_ok",
        r.ok ? "param type not inferred from interface"
             : dump_diags(r.diags));
}

void test_java_lambda_var_init_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLambdaExpr* lam = java_lambda_expr(b, {}, b.lit(1));
  SemaResult r = run_java(
      b, {java_var_decl(b, "Runnable", "r", lam)}, bindings);
  check(r.ok, "java_lambda_var_init_ok",
        r.ok ? "" : dump_diags(r.diags));
  check(lam->lambda_target_binary == "java/lang/Runnable" &&
            lam->lambda_method_name == "run" &&
            lam->lambda_method_descriptor == "()V",
        "java_lambda_var_init_writeback",
        lam->lambda_target_binary + "/" + lam->lambda_method_name);
}

void test_java_lambda_block_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLambdaExpr* lam = java_lambda_block(
      b, {}, b.block({java_var_decl(b, "int", "y", b.lit(1))}));
  SemaResult r = run_java(
      b, {java_var_decl(b, "Runnable", "r", lam)}, bindings);
  check(r.ok, "java_lambda_block_ok", r.ok ? "" : dump_diags(r.diags));
}

void test_java_lambda_unknown_target() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLambdaExpr* lam = java_lambda_expr(b, {}, b.lit(1));
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "int", "y",
                     java_binary(b, BinaryOp::Add, b.lit(1), lam))},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-510"),
        "java_lambda_unknown_target",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_lambda_param_count_mismatch() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLambdaExpr* lam = java_lambda_expr(
      b,
      {lambda_param(b, "v", "View"), lambda_param(b, "i", "int")},
      b.ident("v"));
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "View", "view", java_new(b, "View")),
       java_expr_stmt(
           b, b.call(b.ident("view"), "setOnClickListener", {lam}))},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-510"),
        "java_lambda_param_count_mismatch",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_lambda_param_type_mismatch() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLambdaExpr* lam =
      java_lambda_expr(b, {lambda_param(b, "v", "int")}, b.ident("v"));
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "View", "view", java_new(b, "View")),
       java_expr_stmt(
           b, b.call(b.ident("view"), "setOnClickListener", {lam}))},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-510"),
        "java_lambda_param_type_mismatch",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_lambda_multi_method_target() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLambdaExpr* lam = java_lambda_expr(b, {lambda_param(b, "x")}, b.ident("x"));
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "Worker", "w", java_new(b, "Worker")),
       java_expr_stmt(b, b.call(b.ident("w"), "takeTwo", {lam}))},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-510"),
        "java_lambda_multi_method_target",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_lambda_capture_readonly_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLambdaExpr* lam = java_lambda_expr(
      b, {},
      java_binary(b, BinaryOp::Add, b.ident("x"), b.lit(1)));
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "int", "x", b.lit(5)),
       java_var_decl(b, "Runnable", "r", lam)},
      bindings);
  check(r.ok, "java_lambda_capture_readonly_ok",
        r.ok ? "" : dump_diags(r.diags));
  check(lam->lambda_captures.size() == 1 &&
            !lam->lambda_captures[0].is_ref &&
            lam->lambda_captures[0].name == "x" &&
            lam->lambda_captures[0].field_name == "__cap_x",
        "java_lambda_capture_readonly_writeback",
        "captures=" + std::to_string(lam->lambda_captures.size()));
}

void test_java_lambda_capture_writeback() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLambdaExpr* lam = java_lambda_block(
      b, {},
      b.block({java_expr_stmt(
          b, java_binary(b, BinaryOp::Assign, b.ident("x"), b.lit(6)))}));
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "int", "x", b.lit(5)),
       java_var_decl(b, "Runnable", "r", lam)},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-510"),
        "java_lambda_capture_writeback",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_lambda_ctor_arg_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLambdaExpr* lam = java_lambda_expr(b, {}, b.lit(1));
  JavaNewExpr* nw = b.mk<JavaNewExpr>();
  nw->type = b.tref("Worker");
  nw->args = {lam};
  SemaResult r = run_java(b, {java_expr_stmt(b, nw)}, bindings);
  check(r.ok, "java_lambda_ctor_arg_ok",
        r.ok ? "" : dump_diags(r.diags));
  check(lam->lambda_target_binary == "java/lang/Runnable" &&
            lam->lambda_method_name == "run",
        "java_lambda_ctor_arg_writeback", lam->lambda_target_binary);
}

void test_java_lifecycle_oncreate_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLifecycleMethod* lm = java_lifecycle(
      b, "onCreate", params_of(b.param("savedInstanceState", b.tref("Bundle"))),
      b.block({}));
  SemaResult r = run_lifecycle_body(b, {lm}, bindings);
  check(r.ok, "java_lifecycle_oncreate_ok",
        r.ok ? "" : dump_diags(r.diags));
}

void test_java_lifecycle_super_call_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  CallExpr* super_call = b.call(b.ident("super"), "onCreate",
                                {b.ident("savedInstanceState")});
  JavaLifecycleMethod* lm = java_lifecycle(
      b, "onCreate", params_of(b.param("savedInstanceState", b.tref("Bundle"))),
      b.block({java_expr_stmt(b, super_call)}));
  SemaResult r = run_lifecycle_body(b, {lm}, bindings);
  check(r.ok, "java_lifecycle_super_call_ok",
        r.ok ? "" : dump_diags(r.diags));
}

void test_java_lifecycle_ref_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLifecycleMethod* lm = java_lifecycle(
      b, "onCreate", params_of(b.param("savedInstanceState", b.tref("Bundle"))),
      b.block({java_expr_stmt(b, java_ref_name(b, "标题"))}));
  SemaResult r = run_lifecycle_body(b, {lm}, bindings, true);
  check(r.ok, "java_lifecycle_ref_ok", r.ok ? "" : dump_diags(r.diags));
}

void test_java_lifecycle_class_member_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLifecycleMethod* lm = java_lifecycle(
      b, "onCreate", params_of(b.param("savedInstanceState", b.tref("Bundle"))),
      b.block({}));
  SemaResult r = run_lifecycle_class(b, {lm}, bindings);
  check(r.ok, "java_lifecycle_class_member_ok",
        r.ok ? "" : dump_diags(r.diags));
}

void test_java_lifecycle_param_type_mismatch() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLifecycleMethod* lm = java_lifecycle(
      b, "onCreate", params_of(b.param("x", b.tref("int"))), b.block({}));
  SemaResult r = run_lifecycle_body(b, {lm}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-511"),
        "java_lifecycle_param_type_mismatch",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_lifecycle_two_param() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLifecycleMethod* lm = java_lifecycle(
      b, "onCreate",
      params_of(b.param("b", b.tref("Bundle")),
                b.param("p", b.tref("PersistableBundle"))),
      b.block({}));
  SemaResult r = run_lifecycle_body(b, {lm}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-511"),
        "java_lifecycle_two_param",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_lifecycle_non_void_return() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLifecycleMethod* lm = java_lifecycle(
      b, "onCreate", params_of(b.param("b", b.tref("Bundle"))), b.block({}),
      {"protected"}, "int");
  SemaResult r = run_lifecycle_body(b, {lm}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-511"),
        "java_lifecycle_non_void_return",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_lifecycle_narrowed_visibility() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLifecycleMethod* lm = java_lifecycle(
      b, "onCreate", params_of(b.param("b", b.tref("Bundle"))), b.block({}),
      {"private"});
  SemaResult r = run_lifecycle_body(b, {lm}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-511"),
        "java_lifecycle_narrowed_visibility",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_lifecycle_public_widening_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLifecycleMethod* lm = java_lifecycle(
      b, "onCreate", params_of(b.param("b", b.tref("Bundle"))), b.block({}),
      {"public"});
  SemaResult r = run_lifecycle_body(b, {lm}, bindings);
  check(r.ok, "java_lifecycle_public_widening_ok",
        r.ok ? "" : dump_diags(r.diags));
}

void test_java_lifecycle_duplicate() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLifecycleMethod* lm1 = java_lifecycle(
      b, "onCreate", params_of(b.param("b", b.tref("Bundle"))), b.block({}));
  JavaLifecycleMethod* lm2 = java_lifecycle(
      b, "onCreate", params_of(b.param("b", b.tref("Bundle"))), b.block({}));
  SemaResult r = run_lifecycle_class(b, {b.block({lm1, lm2})}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-511"),
        "java_lifecycle_duplicate",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_lifecycle_non_activity() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLifecycleMethod* lm = java_lifecycle(
      b, "onCreate", params_of(b.param("b", b.tref("Bundle"))), b.block({}));
  SemaResult r = run_java(b, {lm}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-511"),
        "java_lifecycle_non_activity",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_lifecycle_super_outside() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  CallExpr* super_call =
      b.call(b.ident("super"), "onCreate", {b.ident("x")});
  SemaResult r = run_java(b, {java_expr_stmt(b, super_call)}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-511"),
        "java_lifecycle_super_outside",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_lifecycle_super_wrong_arity() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  CallExpr* super_call = b.call(b.ident("super"), "onCreate", {});
  JavaLifecycleMethod* lm = java_lifecycle(
      b, "onCreate", params_of(b.param("b", b.tref("Bundle"))),
      b.block({java_expr_stmt(b, super_call)}));
  SemaResult r = run_lifecycle_body(b, {lm}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-511"),
        "java_lifecycle_super_wrong_arity",
        r.ok ? "no error" : dump_diags(r.diags));
}

// ---- 第 3 段 W4：合成方法返回类型（TD-F-515）与生命周期局部引用 ----

void test_java_synth_return_mismatch() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  SemaResult r = run_java(
      b,
      {b.block({java_return(b, b.lit(1)), java_return(b, b.lit_str("甲"))})},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-515"),
        "java_synth_return_mismatch",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_synth_return_same_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  SemaResult r = run_java(
      b,
      {b.block({java_return(b, b.lit(1)), java_return(b, b.lit(2))})},
      bindings);
  check(r.ok, "java_synth_return_same_ok",
        r.ok ? "" : dump_diags(r.diags));
}

void test_java_synth_return_lone_if_mismatch() {
  // 孤立的 JavaIfStmt 作 @code 块（单条语句，非 BlockStmt）：两分支
  // return 类型不一致仍报 TD-F-515（check_stmt 守卫路径）。
  Builder b;
  BindingTable bindings = make_java_bindings();
  auto* cond_lit = b.mk<BoolLiteral>();
  cond_lit->value = true;
  auto* jis = b.mk<JavaIfStmt>();
  jis->cond = cond_lit;
  jis->then_block = b.block({java_return(b, b.lit(1))});
  jis->else_block = b.block({java_return(b, b.lit_str("甲"))});
  SemaResult r = run_java(b, {jis}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-515"),
        "java_synth_return_lone_if_mismatch",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_synth_return_null_ok() {
  // `return null;` 不约束返回类型，与文本 return 共存不报错。
  Builder b;
  BindingTable bindings = make_java_bindings();
  auto* null_lit = b.mk<NullLiteral>();
  SemaResult r = run_java(
      b,
      {b.block(
          {java_return(b, null_lit), java_return(b, b.lit_str("甲"))})},
      bindings);
  check(r.ok, "java_synth_return_null_ok",
        r.ok ? "" : dump_diags(r.diags));
}

void test_java_ref_name_local_ok() {
  // #名称 解析到包围方法的局部变量（W4：合成方法参数来源），不再
  // 报 TD-F-301；写回符号为该局部变量。
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaRefExpr* ref = java_ref_name(b, "n");
  SemaResult r = run_java(
      b,
      {b.var_decl("n", b.tref("整数"), b.lit(3)),
       java_expr_stmt(b, ref)},
      bindings);
  check(r.ok && code_ref_symbol(ref->ref) != nullptr &&
            code_ref_symbol(ref->ref)->kind == SymbolKind::LocalVar,
        "java_ref_name_local_ok",
        r.ok ? "resolved to non-local" : dump_diags(r.diags));
}

void test_java_lifecycle_local_ref() {
  // 生命周期体内引用包围方法的局部变量 → TD-F-511（无槽位，fail-closed）。
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLifecycleMethod* lm = java_lifecycle(
      b, "onResume", params_of(),
      b.block({java_expr_stmt(b, b.ident("n"))}));
  SemaResult r = run_lifecycle_body(
      b,
      {b.var_decl("n", b.tref("整数"), b.lit(3)), lm},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-511"),
        "java_lifecycle_local_ref",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_lifecycle_param_ok() {
  // 生命周期体内引用自身参数 → 通过（自身参数有槽位）。
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLifecycleMethod* lm = java_lifecycle(
      b, "onCreate", params_of(b.param("b", b.tref("Bundle"))),
      b.block({java_expr_stmt(b, b.ident("b"))}));
  SemaResult r = run_lifecycle_body(b, {lm}, bindings);
  check(r.ok, "java_lifecycle_param_ok",
        r.ok ? "" : dump_diags(r.diags));
}

void test_java_lifecycle_valued_return() {
  // 生命周期体内带值 return → TD-F-511（生命周期方法须为 void）。
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaLifecycleMethod* lm = java_lifecycle(
      b, "onResume", params_of(),
      b.block({java_return(b, b.lit(1))}));
  SemaResult r = run_lifecycle_body(b, {lm}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-511"),
        "java_lifecycle_valued_return",
        r.ok ? "no error" : dump_diags(r.diags));
}

// 第 3 段 W5：@JavascriptInterface 只在方法上置位 is_js_interface；
// 未标注的方法不置位；未知注解仍报 TD-F-303。
void test_js_interface_annotation_flag() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例.桥接");
  ClassDecl* c = b.klass("JsBridge");
  std::vector<AstStmt*> body;
  body.push_back(b.ret(b.lit_str("你好")));
  MethodDecl* greet = b.method(
      "问候", params_of(b.param("内容", b.tref("文本"))), b.tref("文本"),
      b.block(std::move(body)));
  greet->annotations.push_back(b.annotation("JavascriptInterface"));
  c->members.push_back(greet);
  c->members.push_back(b.method("内部", {}, nullptr, b.block({})));
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(r.ok, "js_interface_annotation_ok",
        r.ok ? "" : dump_diags(r.diags));
  if (!r.ok) return;
  std::vector<const Symbol*> found =
      r.sema->symbol_table().lookup_class_by_short_name("JsBridge");
  check(found.size() == 1, "js_interface_class_found",
        found.empty() ? "no JsBridge symbol" : "ambiguous JsBridge");
  if (found.size() != 1) return;
  const Symbol* cls = found[0];
  const Symbol* greet_sym = nullptr;
  const Symbol* plain_sym = nullptr;
  for (const Symbol* m :
       r.sema->symbol_table().lookup_member_local(cls, "问候"))
    greet_sym = m;
  for (const Symbol* m :
       r.sema->symbol_table().lookup_member_local(cls, "内部"))
    plain_sym = m;
  check(greet_sym != nullptr && greet_sym->is_js_interface,
        "js_interface_flag_set", greet_sym == nullptr ? "no symbol"
                                                      : "flag not set");
  check(plain_sym != nullptr && !plain_sym->is_js_interface,
        "js_interface_flag_not_set_on_plain",
        plain_sym == nullptr ? "no symbol" : "flag wrongly set");
}

void test_unknown_annotation_still_td_f_303() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("窗口");
  MethodDecl* m = b.method("问候", {}, nullptr, b.block({}));
  m->annotations.push_back(b.annotation("不存在的注解"));
  c->members.push_back(m);
  cu->classes.push_back(c);
  SemaResult r = run_sema1(b, cu);
  check(!r.ok && has_code(r.diags, "TD-F-303"),
        "unknown_annotation_td_f_303",
        r.ok ? "no error" : dump_diags(r.diags));
}

// 第 3 段 W8：资源引用 R.<类型>.<名>。合成资源池：string app_name /
// hello、layout main、styleable MyView 数组 + attr title；values
// 声明齐全。仅标量 int 行消耗 type_id：string=1、layout=2、attr=3，
// 故 app_name 最终 ID 为 0x7f010000、main 为 0x7f020000。
std::shared_ptr<ResourcePool> make_test_resource_pool(bool packaged = true) {
  auto pool = std::make_shared<ResourcePool>();
  AarResources lib;
  lib.aar_path = "test.aar";
  lib.package = "com.example.test";
  lib.packaged = packaged;
  Diagnostics d;
  const std::string rtxt =
      "int string app_name 0x0\n"
      "int string hello 0x0\n"
      "int layout main 0x0\n"
      "int[] styleable MyView { 0x0, 0x0 }\n"
      "int styleable MyView_title 0\n"
      "int styleable MyView_android_layout_width 1\n"
      "int attr title 0x0\n";
  std::vector<uint8_t> rbytes(rtxt.begin(), rtxt.end());
  if (!RTable::LoadFromBytes(rbytes, "test.aar", &lib.rtable, d))
    return nullptr;
  const std::string values =
      "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
      "<resources>\n"
      "    <string name=\"app_name\">Demo</string>\n"
      "    <string name=\"hello\">Hi</string>\n"
      "    <attr name=\"title\" format=\"string\" />\n"
      "    <declare-styleable name=\"MyView\">\n"
      "        <attr name=\"title\" />\n"
      "        <attr name=\"android:layout_width\" />\n"
      "    </declare-styleable>\n"
      "</resources>\n";
  lib.res_files.push_back(ResFileEntry{
      "values/values.xml",
      std::vector<uint8_t>(values.begin(), values.end())});
  const std::string layout =
      "<?xml version=\"1.0\"?><LinearLayout />\n";
  lib.res_files.push_back(ResFileEntry{
      "layout/main.xml",
      std::vector<uint8_t>(layout.begin(), layout.end())});
  Diagnostics bd;
  if (!pool->Build({lib}, bd)) return nullptr;
  return pool;
}

BindingTable make_resource_bindings(bool packaged = true) {
  BindingTable t;
  auto pool = make_test_resource_pool(packaged);
  if (pool) t.set_resource_pool(pool);
  return t;
}

// 含一个 `变量 x: 整数 = <init>` 的方法体，跑 sema。
SemaResult run_res_expr(Builder& b, AstExpr* init,
                        const BindingTable& bindings) {
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("x", b.tref("整数"), init));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  return run_sema_with_bindings(b, {{cu, "主.t"}}, bindings);
}

FieldAccessExpr* res_ref_of(Builder& b, const std::string& type,
                            const std::string& name) {
  return b.field(b.field(b.ident("R"), type), name);
}

void test_res_scalar_ok() {
  Builder b;
  BindingTable bindings = make_resource_bindings();
  auto* ref = res_ref_of(b, "string", "app_name");
  SemaResult r = run_res_expr(b, ref, bindings);
  const FinalResource* want = bindings.resource_pool()->Find("string", "app_name");
  check(r.ok && ref->is_resource_ref && !ref->is_resource_array &&
            want != nullptr && ref->resource_id == want->final_id &&
            ref->resource_id == 0x7f010000u,
        "res_scalar_ok", r.ok ? "annotation mismatch" : dump_diags(r.diags));
}

void test_res_layout_ok() {
  Builder b;
  BindingTable bindings = make_resource_bindings();
  auto* ref = res_ref_of(b, "layout", "main");
  SemaResult r = run_res_expr(b, ref, bindings);
  check(r.ok && ref->is_resource_ref && ref->resource_id == 0x7f020000u,
        "res_layout_ok", r.ok ? "annotation mismatch" : dump_diags(r.diags));
}

void test_res_array_index_ok() {
  Builder b;
  BindingTable bindings = make_resource_bindings();
  auto* ref = res_ref_of(b, "styleable", "MyView");
  auto* idx = b.mk<IndexExpr>();
  idx->object = ref;
  idx->index = b.lit(0);
  SemaResult r = run_res_expr(b, idx, bindings);
  const FinalResource* attr =
      bindings.resource_pool()->Find("attr", "title");
  check(r.ok && ref->is_resource_array && ref->resource_array_values.size() == 2 &&
            attr != nullptr &&
            ref->resource_array_values[0] == attr->final_id &&
            ref->resource_array_values[1] == 0,
        "res_array_index_ok",
        r.ok ? "array annotation mismatch" : dump_diags(r.diags));
}

void test_res_missing() {
  Builder b;
  BindingTable bindings = make_resource_bindings();
  SemaResult r = run_res_expr(b, res_ref_of(b, "string", "no_such"), bindings);
  check(!r.ok && has_code(r.diags, "TD-F-517"), "res_missing",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_res_no_pool() {
  Builder b;
  BindingTable bindings;  // 未挂资源池。
  SemaResult r = run_res_expr(b, res_ref_of(b, "string", "app_name"), bindings);
  check(!r.ok && has_code(r.diags, "TD-F-517"), "res_no_pool",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_res_bare_r() {
  Builder b;
  BindingTable bindings = make_resource_bindings();
  SemaResult r = run_res_expr(b, b.ident("R"), bindings);
  check(!r.ok && has_code(r.diags, "TD-F-517"), "res_bare_r",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_res_bare_type() {
  Builder b;
  BindingTable bindings = make_resource_bindings();
  SemaResult r = run_res_expr(b, b.field(b.ident("R"), "string"), bindings);
  check(!r.ok && has_code(r.diags, "TD-F-517"), "res_bare_type",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_res_bad_type() {
  Builder b;
  BindingTable bindings = make_resource_bindings();
  SemaResult r = run_res_expr(b, res_ref_of(b, "mipmap", "icon"), bindings);
  check(!r.ok && has_code(r.diags, "TD-F-517"), "res_bad_type",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_res_define_class_r() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(b.klass("R"));
  BindingTable bindings = make_resource_bindings();
  SemaResult r = run_sema_with_bindings(b, {{cu, "主.t"}}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-517"), "res_define_class_r",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_res_define_var_r() {
  Builder b;
  BindingTable bindings = make_resource_bindings();
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("R", b.tref("整数"), b.lit(1)));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema_with_bindings(b, {{cu, "主.t"}}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-517"), "res_define_var_r",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_res_unpackaged() {
  Builder b;
  BindingTable bindings = make_resource_bindings(false);
  SemaResult r = run_res_expr(b, res_ref_of(b, "string", "app_name"), bindings);
  check(!r.ok && has_code(r.diags, "TD-F-517"), "res_unpackaged",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_res_index_nonconst() {
  Builder b;
  BindingTable bindings = make_resource_bindings();
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("i", b.tref("整数"), b.lit(0)));
  auto* ref = res_ref_of(b, "styleable", "MyView");
  auto* idx = b.mk<IndexExpr>();
  idx->object = ref;
  idx->index = b.ident("i");
  body.push_back(b.var_decl("x", b.tref("整数"), idx));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema_with_bindings(b, {{cu, "主.t"}}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-517"), "res_index_nonconst",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_res_index_oob() {
  Builder b;
  BindingTable bindings = make_resource_bindings();
  auto* ref = res_ref_of(b, "styleable", "MyView");
  auto* idx = b.mk<IndexExpr>();
  idx->object = ref;
  idx->index = b.lit(2);
  SemaResult r = run_res_expr(b, idx, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-517"), "res_index_oob",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_res_assign_target() {
  Builder b;
  BindingTable bindings = make_resource_bindings();
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.expr_stmt(java_binary(
      b, BinaryOp::Assign, res_ref_of(b, "string", "app_name"), b.lit(5))));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  SemaResult r = run_sema_with_bindings(b, {{cu, "主.t"}}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-517"), "res_assign_target",
        r.ok ? "no error" : dump_diags(r.diags));
}

// --- 第 3 段 W11：@code 限制清单与 W4 遗留口径（sema 层）------------------
// 每条限制至少一个用例：负向钉死当前诊断码，正向钉死已支持的形态。
// 诊断码以 2026-12-03 真机探针实测为准（见 W11 报告偏差节）：
// W10 报告称静态字段报 TD-F-301、`+` 串联子集外，均与实测不符。

void test_java_subtype_no_implicit() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // L4：无 Java 子类型隐式转换。View v = #标题（文本字段）→ TD-F-302。
  SemaResult r = run_java_field(
      b, {java_var_decl(b, "View", "v", java_ref_name(b, "标题"))}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-302"), "java_subtype_no_implicit",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_null_no_type() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // L8：null 字面量无类型。Object o = null → TD-F-302。
  SemaResult r =
      run_java(b, {java_var_decl(b, "Object", "o", b.mk<NullLiteral>())},
               bindings);
  check(!r.ok && has_code(r.diags, "TD-F-302"), "java_null_no_type",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_bare_static_call_td_f_301() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // W4 遗留：裸 Java 静态调用 sema 未解析。Integer.parseInt("42")
  // → TD-F-301（未找到符号“Integer”）；不要擅自修语义，只钉口径。
  SemaResult r = run_java(
      b,
      {java_expr_stmt(b, b.call(b.ident("Integer"), "parseInt",
                                {b.lit_str("42")}))},
      bindings);
  check(!r.ok && has_code(r.diags, "TD-F-301"),
        "java_bare_static_call_td_f_301",
        r.ok ? "no error" : dump_diags(r.diags));
}

void test_java_inner_class_dot_form_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // L10a（D-INT-94 修订）：点号拼写的嵌套类名现可解析，与 $ 形等价。
  // 旧口径“内部类须 $ 形，点号形报 TD-F-301”已废止——演示须写
  // android.view.WindowInsets.Type.statusBars() 这类点号静态调用。
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "android.view.WindowManager$LayoutParams", "lp",
                     java_new(b, "android.view.WindowManager.LayoutParams"))},
      bindings);
  check(r.ok, "java_inner_class_dot_form_ok",
        r.ok ? "" : dump_diags(r.diags));
}

void test_java_inner_class_dollar_form_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // L10b 正向：$ 形内部类可解析。
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "android.view.WindowManager$LayoutParams", "lp",
                     java_new(b, "android.view.WindowManager$LayoutParams"))},
      bindings);
  check(r.ok, "java_inner_class_dollar_form_ok",
        r.ok ? "" : dump_diags(r.diags));
}

void test_java_call_unresolved_in_sema_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // L3（sema 层）：Java 调用在 sema 不决议（W2 既定口径）。
  // tv.getContext()（继承方法，本类无）sema 通过；到 HIR 才报 TD-I-102。
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "TextView", "tv"),
       java_expr_stmt(b, b.call(b.ident("tv"), "getContext", {}))},
      bindings);
  check(r.ok, "java_call_unresolved_in_sema_ok",
        r.ok ? "" : dump_diags(r.diags));
}

void test_java_string_plus_string_sema_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // L2 正向：字符串 + 串联 sema 接受。W10 报告称“`+` 串联子集外”是
  // 误记——探针实测 "a" + "b" 可编译（见 W11 报告偏差节）。
  SemaResult r = run_java(
      b,
      {java_var_decl(b, "String", "s",
                     java_binary(b, BinaryOp::Add, b.lit_str("a"),
                                 b.lit_str("b")))},
      bindings);
  check(r.ok, "java_string_plus_string_sema_ok",
        r.ok ? "" : dump_diags(r.diags));
}

void test_java_char_literal_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // L6 正向：单字符字面量合法。char c = 'x' 可编译（探针 P6b）。
  auto* ch = b.mk<CharLiteral>();
  ch->text = "'x'";
  ch->value = U'x';
  SemaResult r =
      run_java(b, {java_var_decl(b, "char", "c", ch)}, bindings);
  check(r.ok, "java_char_literal_ok", r.ok ? "" : dump_diags(r.diags));
}

void test_java_null_literal_no_type() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P8：null 没有类型，无法赋给 Java 变量。Object o = null → TD-F-302
  // （探针；null 只能作实参/返回值等有期望类型的位置）。
  auto* null_lit = b.mk<NullLiteral>();
  SemaResult r =
      run_java(b, {java_var_decl(b, "Object", "o", null_lit)}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-302"), "java_null_literal_no_type",
        r.ok ? "" : dump_diags(r.diags));
}

void test_java_hash_ref_subtype_no_implicit() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P12：#引用（文本框包装类）赋给 Java 变量 TextView → TD-F-302。
  // 文本框类在测试 CU 内本地定义（stdlib 同名包装类的替身）。
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* box = b.klass("文本框");
  cu->classes.push_back(box);
  ClassDecl* c = b.klass("主窗口");
  VarDecl* field_decl = b.var_decl("问候框", b.tref("文本框"));
  field_decl->is_field = true;
  c->members.push_back(field_decl);
  c->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({java_var_decl(b, "TextView", "tv",
                             java_ref_name(b, "问候框"))})));
  cu->classes.push_back(c);
  SemaResult r = run_sema_with_bindings(b, {{cu, "主.t"}}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-302"),
        "java_hash_ref_subtype_no_implicit",
        r.ok ? "" : dump_diags(r.diags));
}

void test_java_hash_ref_java_typed_field_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P12b 正向：字段以 Java 指代类声明时，#引用赋给同类型 Java 变量
  // 合法（webview-demo 的 copy-to-local 形态；类型一致，无转换）。
  // 指代类（stdlib/WebView.t 同款）：包名 android.webkit + 类 WebView
  // + @指代类("android.webkit.WebView")，使结绳限定名与 Java 限定名
  // 逐字一致；字段类型写简单名 WebView 即解析到该指代类。
  // D-INT-100：分隔符从 `/` 改为 `.`。
  AstCompilationUnit* cu_lib = b.unit("android.webkit");
  ClassDecl* proxy = b.klass("WebView");
  AnnotationArg arg;
  arg.value = b.lit_str("android.webkit.WebView");
  proxy->annotations.push_back(b.annotation("指代类", {arg}));
  cu_lib->classes.push_back(proxy);
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  VarDecl* field_decl = b.var_decl("网页", b.tref("WebView"));
  field_decl->is_field = true;
  c->members.push_back(field_decl);
  c->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({java_var_decl(b, "android.webkit.WebView", "wv",
                             java_ref_name(b, "网页"))})));
  cu->classes.push_back(c);
  SemaResult r =
      run_sema_with_bindings(b, {{cu_lib, "WebView.t"}, {cu, "主.t"}},
                             bindings);
  check(r.ok, "java_hash_ref_java_typed_field_ok",
        r.ok ? "" : dump_diags(r.diags));
}

// D-INT-100 负向：`@指代类` 类路径用 `/` 分隔 → TD-F-313（`/` 不再
// 接受，须改用 `.`，如 android.webkit.WebView）。
void test_ref_class_slash_form_rejected() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  AstCompilationUnit* cu_lib = b.unit("android.webkit");
  ClassDecl* proxy = b.klass("WebView");
  AnnotationArg arg;
  arg.value = b.lit_str("android/webkit/WebView");
  proxy->annotations.push_back(b.annotation("指代类", {arg}));
  cu_lib->classes.push_back(proxy);
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  cu->classes.push_back(c);
  SemaResult r =
      run_sema_with_bindings(b, {{cu_lib, "WebView.t"}, {cu, "主.t"}},
                             bindings);
  check(!r.ok && has_code(r.diags, "TD-F-313"),
        "ref_class_slash_form_rejected",
        r.ok ? "" : dump_diags(r.diags));
}

void test_java_hash_ref_view_no_implicit() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P4：#引用（文本框包装类）赋给 Java 父类变量 View → TD-F-302。
  // 子类型到父类也无隐式转换（与 P12 同码；W10 报告已记）。
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* box = b.klass("文本框");
  cu->classes.push_back(box);
  ClassDecl* c = b.klass("主窗口");
  VarDecl* field_decl = b.var_decl("问候框", b.tref("文本框"));
  field_decl->is_field = true;
  c->members.push_back(field_decl);
  c->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({java_var_decl(b, "View", "v",
                             java_ref_name(b, "问候框"))})));
  cu->classes.push_back(c);
  SemaResult r = run_sema_with_bindings(b, {{cu, "主.t"}}, bindings);
  check(!r.ok && has_code(r.diags, "TD-F-302"),
        "java_hash_ref_view_no_implicit",
        r.ok ? "" : dump_diags(r.diags));
}

// D-INT-95：set_debug_build 翻转编译期定义（此前从未被调，两定义恒为
// 默认值，--release 只影响签名；驱动层接通后 --release 即正式版）。
void test_debug_build_flips_defines() {
  Builder b;
  Diagnostics diags;
  BindingTable bindings;
  std::vector<SemaFile> files;
  Sema sema(files, b.arena, bindings, diags);
  check(sema.define_value("调试版") && !sema.define_value("正式版"),
        "debug_build_default_defines");
  sema.set_debug_build(false);
  check(!sema.define_value("调试版") && sema.define_value("正式版"),
        "debug_build_false_flips_defines");
  sema.set_debug_build(true);
  check(sema.define_value("调试版") && !sema.define_value("正式版"),
        "debug_build_true_restores_defines");
  check(!sema.define_value("不存在的名字"), "debug_build_unknown_define");
}

int main() {
  test_name_local_shadows_field();
  test_name_same_package();
  test_name_ambiguity_import_vs_package();
  test_conv_numeric();
  test_conv_failure();
  test_shift_types();
  test_union_types();
  test_conv_null_to_nullable();
  test_overload_pick();
  test_overload_ambiguity();
  test_generics_request();
  test_generics_dedup();
  test_property_field_first();
  test_property_getter_only();
  test_default_filling();
  test_default_hole_no_default();
  test_text_output_static_stdlib();
  test_permission_builtins_activity();
  test_permission_builtins_non_activity();
  test_w6_event_numbers();
  test_start_activity_for_result_builtins();
  test_start_activity_for_result_bad_codes();
  test_w6_start_activity_non_activity();
  test_w6_js_alert_event_block();
  test_language_en();
  test_language_unknown();
  test_language_cli_wins();
  test_debug_build_flips_defines();  // D-INT-95
  test_manifest_permission();
  test_manifest_bad_permission();
  test_manifest_capability_needs_permission();
  test_manifest_capability_collected();
  test_manifest_capability_no_arg();
  test_code_unresolved_ref();
  test_event_unsubscribed();
  test_event_block_in_method_body();
  test_await_outside_async();
  test_async_return_value();
  test_async_return_type_declared();
  test_async_return_type_int_no_td_f_305();
  test_await_task_variable_ok();
  test_await_task_field_ok();
  test_await_int_reports_518();
  test_await_async_call_reports_518();
  test_async_missing_return_519();
  test_async_void_no_return_ok();
  test_async_return_wrong_type_302();
  test_async_return_no_value_308();
  test_fail_outside_async_520();
  test_fail_negative_code_520();
  test_fail_in_async_ok();
  test_fail_wrong_code_type_302();
  test_fail_only_body_no_519();
  test_task_monomorphize_request();
  test_task_void_and_nullable();
  test_task_api_members_ok();
  test_task_create_reports_521();
  test_task_group_create_and_cancel_all_ok();
  test_task_group_start_async_ok();
  test_task_group_start_task_variable_reports_521();
  test_task_group_start_sync_call_reports_521();
  test_task_group_start_no_arg_reports_301();
  test_task_group_await_all_ok();
  test_permission_task_await_ok();
  test_permission_task_bool_var_ok();
  test_permission_task_typed_var_ok();
  test_permission_task_if_condition_ok();
  test_permission_task_bare_statement_ambiguous_301();
  test_permission_task_wrong_expected_301();
  test_bridge_next_key_await_ok();
  test_bridge_next_touch_await_ok();
  test_bridge_next_broadcast_await_ok();
  test_bridge_next_page_finished_await_ok();
  test_bridge_next_tts_stop_await_ok();  // 第 4 阶段 B1-3：语音朗读停止桥方法
  test_bridge_next_typed_var_ok();
  test_bridge_result_field_shape();
  test_bridge_next_non_activity_301();
  test_bridge_next_builtin_names();
  test_bridge_batch2_builtin_names();  // 桥第二批 E2：4 新方法 + 10 超时重载
  test_bridge_batch2_bad_codes();      // 桥第二批 E2：组合请求码 TD-F-516
  test_bridge_batch2_default_code_unary_minus();  // B2-E10：默认 -1 一元减号形态
  test_bridge_batch2_non_activity_301();  // 桥第二批 E2：非活动对象 TD-F-301
  test_bridge_next_broadcast_non_text_arg_302();
  test_bridge_await_outside_async_304();  // 第 4 阶段 E9：桥误用报 TD-F-304
  test_bridge_await_non_task_518();  // 第 4 阶段 E9：非任务操作数仍报 TD-F-518
  test_bridge_next_on_plain_class_field_301();  // 第 4 阶段 E9：普通类实例上调桥方法报 TD-F-301
  test_bridge_broadcast_unregistered_action_sema_ok();  // 第 4 阶段 E9：未注册动作编译期编过（失败是运行期的）
  test_tts_speak_task_await_ok();  // 第 4 阶段 C10：TTS 任务形态
  test_tts_speak_task_typed_var_ok();
  test_tts_speak_task_wrong_receiver_301();
  test_notify_task_await_ok();  // 第 4 阶段 B1-1：通知任务形态
  test_notify_task_typed_var_ok();
  test_notify_task_non_activity_301();
  // 第 4 阶段 V：方法返回值类型 `: 空` 可省略（V-C1–V-C4 全按推荐）。
  test_void_omit_sync_block_ok();
  test_void_omit_sync_single_line_void_ok();
  test_void_omit_async_call_task_void();
  test_void_omit_async_call_wrong_task_type_302();
  test_void_omit_async_await_ok();
  test_void_omit_async_fail_ok();
  test_void_omit_async_cancel_call_ok();
  test_void_omit_event_forms_ok();
  test_void_omit_return_value_308();
  test_void_omit_async_return_value_308();
  test_void_omit_explicit_task_void_519_302();
  test_void_omit_dup_def_301();
  test_void_omit_single_line_value_308();
  test_void_omit_single_line_explicit_value_308();
  test_task_member_without_decl_reports_301();
  test_async_dedicated_thread_true();
  test_async_dedicated_thread_false();
  test_async_dedicated_thread_default();
  test_async_dedicated_thread_invalid_int();
  test_async_dedicated_thread_invalid_string();
  test_async_dedicated_thread_unknown_arg();
  test_java_try_single_catch_ok();
  test_java_try_multi_catch_ok();
  test_java_try_finally_ok();
  test_java_try_unreachable_subtype();
  test_java_try_unreachable_equal();
  test_java_try_multi_duplicate();
  test_java_try_catch_unbound();
  test_java_try_catch_non_exception();
  test_java_throw_ok();
  test_java_throw_null_ok();
  test_java_throw_non_exception();
  test_java_throw_unbound();
  test_java_error_code_mapped();
  test_java_error_code_unmapped();
  test_java_error_code_multi();
  test_java_error_info_ok();
  test_java_error_outside_catch();
  test_java_anon_runnable_ok();
  test_java_anon_onclick_ok();
  test_java_anon_multi_method_interface_ok();
  test_java_anon_multi_method_interface();
  test_java_anon_textwatcher_ok();
  test_java_anon_x509trustmanager_ok();
  test_java_anon_sensoreventlistener_ok();
  test_java_anon_locationlistener_ok();
  test_java_anon_onitemselectedlistener_ok();
  test_java_anon_animatorlistener_ok();
  test_java_anon_animationlistener_ok();
  test_java_anon_simpleongesturelistener_ok();
  test_java_anon_simpledrawerlistener_ok();
  test_java_anon_onpagechangelistener_ok();
  test_java_anon_onscalegesturelistener_ok();
  test_java_anon_countdowntimer_ok();
  test_java_anon_ongesturelistener_ok();
  test_java_anon_fplistener_ok();
  test_java_anon_activitylifecyclecallbacks_ok();
  test_java_anon_onseekbarchangelistener_ok();
  test_java_anon_two_methods_one_abstract();
  test_java_anon_plainbox_multi_reject();
  test_java_anon_actionmodelike_multi_reject();
  test_java_anon_simpleongesture_non_interface_reject();
  test_java_anon_itemclicklistener_ok();
  test_java_anon_itemclicklistener_non_chain_reject();
  test_java_anon_signature_mismatch_name();
  test_java_anon_signature_mismatch_params();
  test_java_anon_final_base();
  test_java_anon_class_base_ok();
  test_java_anon_class_base_overload_ok();
  test_java_anon_class_base_no_such_method();
  test_java_anon_class_base_final_method();
  test_java_anon_class_base_static_method();
  test_java_anon_nesting_ok();
  test_java_anon_nesting_too_deep();
  test_java_anon_capture_readonly_ok();
  test_java_anon_capture_none_ok();
  test_java_anon_capture_ref_ok();
  test_java_anon_capture_local_shadow();
  test_java_anon_capture_writeback();
  test_java_anon_capture_post_assign();
  test_java_this_in_anon_ok();
  test_java_super_as_value();
  test_java_lambda_call_arg_ok();
  test_java_lambda_call_arg_untyped_ok();
  test_java_lambda_var_init_ok();
  test_java_lambda_block_ok();
  test_java_lambda_unknown_target();
  test_java_lambda_param_count_mismatch();
  test_java_lambda_param_type_mismatch();
  test_java_lambda_multi_method_target();
  test_java_lambda_capture_readonly_ok();
  test_java_lambda_capture_writeback();
  test_java_lambda_ctor_arg_ok();
  test_java_lifecycle_oncreate_ok();
  test_java_lifecycle_super_call_ok();
  test_java_lifecycle_ref_ok();
  test_java_lifecycle_class_member_ok();
  test_java_lifecycle_param_type_mismatch();
  test_java_lifecycle_two_param();
  test_java_lifecycle_non_void_return();
  test_java_lifecycle_narrowed_visibility();
  test_java_lifecycle_public_widening_ok();
  test_java_lifecycle_duplicate();
  test_java_lifecycle_non_activity();
  test_java_lifecycle_super_outside();
  test_java_lifecycle_super_wrong_arity();
  test_java_synth_return_mismatch();
  test_java_synth_return_same_ok();
  test_java_synth_return_lone_if_mismatch();
  test_java_synth_return_null_ok();
  test_java_ref_name_local_ok();
  test_java_lifecycle_local_ref();
  test_java_lifecycle_param_ok();
  test_java_lifecycle_valued_return();
  // 第 3 段 W5：@JavascriptInterface。
  test_js_interface_annotation_flag();
  test_unknown_annotation_still_td_f_303();
  // 第 3 段 W8：资源引用。
  test_res_scalar_ok();
  test_res_layout_ok();
  test_res_array_index_ok();
  test_res_missing();
  test_res_no_pool();
  test_res_bare_r();
  test_res_bare_type();
  test_res_bad_type();
  test_res_define_class_r();
  test_res_define_var_r();
  test_res_unpackaged();
  test_res_index_nonconst();
  test_res_index_oob();
  test_res_assign_target();
  // 第 3 段 W11：@code 限制清单与 W4 遗留口径（sema 层）。
  test_java_subtype_no_implicit();
  test_java_null_no_type();
  test_java_bare_static_call_td_f_301();
  test_java_inner_class_dot_form_ok();
  test_java_inner_class_dollar_form_ok();
  test_java_call_unresolved_in_sema_ok();
  test_java_string_plus_string_sema_ok();
  test_java_char_literal_ok();
  test_java_null_literal_no_type();  // 第 3 段 W11：P8
  test_java_hash_ref_subtype_no_implicit();  // 第 3 段 W11：P12
  test_java_hash_ref_java_typed_field_ok();  // 第 3 段 W11：P12b
  test_ref_class_slash_form_rejected();  // D-INT-100：`/` 形态 → TD-F-313
  test_java_hash_ref_view_no_implicit();  // 第 3 段 W11：P4
  std::cout << "sema: " << g_pass << "/" << (g_pass + g_fail) << " passed\n";
  return g_fail == 0 ? 0 : 1;
}
