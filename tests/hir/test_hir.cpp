// test_hir.cpp -- HIR desugaring tests (A2 route, rewritten for the real
// parser/ast.h in stage-1 integration).
// Builds ASTs by hand, runs Sema -> HirBuilder, and checks the HIR dump
// against golden files (tests/hir/expected/) or key substrings.
// Set TIEDIRECT_UPDATE_GOLDENS=1 to rewrite the golden files.
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "ast_builders.h"
#include "binding/binding_table.h"
#include "binding/class_file.h"
#include "binding/descriptor.h"
#include "hir/hir_builder.h"
#include "hir/hir_printer.h"
#include "sema/sema.h"

using namespace tiedirect;
using namespace tiedirect::test;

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

std::string expected_dir() {
#ifdef TEST_EXPECTED_DIR
  return TEST_EXPECTED_DIR;
#else
  return "expected";
#endif
}

bool update_goldens() {
  const char* v = std::getenv("TIEDIRECT_UPDATE_GOLDENS");
  return v != nullptr && std::string(v) == "1";
}

bool check_golden(const std::string& name, const std::string& actual) {
  std::string path = expected_dir() + "/" + name + ".txt";
  if (update_goldens()) {
    std::ofstream out(path);
    out << actual;
    std::cout << "GOLDEN " << name << " (written)\n";
    ++g_pass;
    return true;
  }
  std::ifstream in(path);
  if (!in) {
    check(false, "golden_" + name, "missing golden file: " + path);
    return false;
  }
  std::stringstream ss;
  ss << in.rdbuf();
  bool ok = ss.str() == actual;
  if (!ok) {
    std::cout << "--- actual " << name << " ---\n" << actual
              << "--- end ---\n";
  }
  check(ok, "golden_" + name);
  return ok;
}

struct Pipeline {
  bool ok = false;
  Diagnostics diags;
  std::unique_ptr<HirModule> module;
  std::string dump;
};

Pipeline run_pipeline(Builder& b, AstCompilationUnit* cu,
                      const std::string& path = "主.t") {
  Pipeline r;
  BindingTable bindings;
  std::vector<SemaFile> files{{cu, path}};
  Sema sema(files, b.arena, bindings, r.diags);
  if (!sema.run()) return r;
  HirBuilder builder(files, sema.symbol_table_mut(),
                     sema.generic_instantiations(), bindings, r.diags,
                     "测试");  // module name: the old AST carried it as
                               // AstCompilationUnit.module_name
  r.module = builder.build();
  if (r.module == nullptr) return r;
  r.dump = print_hir(*r.module);
  r.ok = true;
  return r;
}

Pipeline run_pipeline_with_bindings(Builder& b, AstCompilationUnit* cu,
                                    const BindingTable& bindings,
                                    const std::string& path = "主.t") {
  Pipeline r;
  std::vector<SemaFile> files{{cu, path}};
  Sema sema(files, b.arena, bindings, r.diags);
  if (!sema.run()) return r;
  HirBuilder builder(files, sema.symbol_table_mut(),
                     sema.generic_instantiations(), bindings, r.diags,
                     "测试");
  r.module = builder.build();
  if (r.module == nullptr) return r;
  r.dump = print_hir(*r.module);
  r.ok = true;
  return r;
}

// Exception bindings for the stage-3 W2 Java-try tests (same table as
// the sema tests: Throwable.getMessage included, IOException -> 2).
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

AstCompilationUnit* java_try_unit(Builder& b,
                                  std::vector<AstStmt*> stmts) {
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(stmts))));
  cu->classes.push_back(c);
  return cu;
}

bool contains(const std::string& hay, const std::string& needle) {
  return hay.find(needle) != std::string::npos;
}

// --- tests ------------------------------------------------------------------

void test_property_rewrite() {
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
  Pipeline r = run_pipeline(b, cu);
  if (!r.ok) {
    check(false, "golden_property_rewrite", r.diags.first_error().message);
    return;
  }
  check_golden("property_rewrite", r.dump);
}

LoopStmt* loop_count_ast(Builder& b) {
  auto* loop = b.mk<LoopStmt>();
  loop->kind = LoopKind::Count;
  loop->var_name = "i";
  loop->start = b.lit(0);
  loop->end = b.lit(10);
  loop->step = b.lit(1);
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("k", b.tref("整数"), b.ident("i")));
  loop->body = b.block(std::move(body));
  return loop;
}

void test_loop_count() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(loop_count_ast(b));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  Pipeline r = run_pipeline(b, cu);
  if (!r.ok) {
    check(false, "golden_loop_count", r.diags.first_error().message);
    return;
  }
  check_golden("loop_count", r.dump);
}

void test_loop_iter() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  auto* arr_lit = b.mk<ArrayLiteralExpr>();
  arr_lit->elements.push_back(b.lit(1));
  arr_lit->elements.push_back(b.lit(2));
  body.push_back(
      b.var_decl("列表", b.tref_array(b.tref("整数")), arr_lit));
  auto* loop = b.mk<LoopStmt>();
  loop->kind = LoopKind::Iter;
  loop->source = b.ident("列表");
  loop->item_name = "项";
  std::vector<AstStmt*> lbody;
  lbody.push_back(b.var_decl("k", b.tref("整数"), b.ident("项")));
  loop->body = b.block(std::move(lbody));
  body.push_back(loop);
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  Pipeline r = run_pipeline(b, cu);
  check(r.ok && contains(r.dump, "循环(列表 -> 项)"), "loop_iter_desugar",
        r.ok ? r.dump : "pipeline failed");
}

void test_loop_kv() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* g = b.klass("映射");
  GenericParam gp1;
  gp1.name = "K";
  GenericParam gp2;
  gp2.name = "V";
  g->generic_params.push_back(gp1);
  g->generic_params.push_back(gp2);
  cu->classes.push_back(g);
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  TypeRef* map = b.tref("映射");
  map->generic_args.push_back(b.tref("文本"));
  map->generic_args.push_back(b.tref("整数"));
  body.push_back(b.var_decl("表", map));
  auto* loop = b.mk<LoopStmt>();
  loop->kind = LoopKind::KeyValue;
  loop->source = b.ident("表");
  loop->key_name = "键";
  loop->value_name = "值";
  std::vector<AstStmt*> lbody;
  lbody.push_back(b.var_decl("k", b.tref("文本"), b.ident("键")));
  lbody.push_back(b.var_decl("v", b.tref("整数"), b.ident("值")));
  loop->body = b.block(std::move(lbody));
  body.push_back(loop);
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  Pipeline r = run_pipeline(b, cu);
  check(r.ok && contains(r.dump, "循环(映射 -> 键, 值)"), "loop_kv_desugar",
        r.ok ? r.dump : "pipeline failed");
}

void test_loop_cond() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("运行", b.tref("逻辑型"), b.lit_bool(true)));
  auto* loop = b.mk<LoopStmt>();
  loop->kind = LoopKind::Cond;
  loop->cond = b.ident("运行");
  std::vector<AstStmt*> lbody;
  lbody.push_back(b.var_decl("k", b.tref("整数"), b.lit(1)));
  loop->body = b.block(std::move(lbody));
  body.push_back(loop);
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  Pipeline r = run_pipeline(b, cu);
  check(r.ok && contains(r.dump, "循环(条件)"), "loop_cond_desugar",
        r.ok ? r.dump : "pipeline failed");
}

void test_create_sequence() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("窗口");
  VarDecl* field_decl = b.var_decl("标题", b.tref("文本"), b.lit_str("你好"));
  field_decl->is_field = true;
  c->members.push_back(field_decl);
  std::vector<AstStmt*> body;
  auto* create = b.mk<CreateExpr>();
  create->type = b.tref("窗口");
  body.push_back(b.var_decl("w", b.tref("窗口"), create));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  Pipeline r = run_pipeline(b, cu);
  if (!r.ok) {
    check(false, "golden_create_sequence", r.diags.first_error().message);
    return;
  }
  check_golden("create_sequence", r.dump);
}

void test_auto_create() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(b.klass("窗口"));
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("w", b.tref("窗口")));
  body.push_back(b.var_decl("w2", b.tref("窗口", true)));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  Pipeline r = run_pipeline(b, cu);
  bool ok = r.ok && contains(r.dump, "变量 w: 示例.窗口 [自动创建]") &&
            !contains(r.dump, "变量 w2: 示例.窗口? [自动创建]");
  check(ok, "auto_create_suppression",
        r.ok ? r.dump : "pipeline failed");
}

void test_component_config() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* tb = b.klass("文本框");
  VarDecl* text_field = b.var_decl("文本", b.tref("文本"));
  text_field->is_field = true;
  tb->members.push_back(text_field);
  cu->classes.push_back(tb);
  ClassDecl* c = b.klass("主窗口");
  VarDecl* field_decl = b.var_decl("输入框", b.tref("文本框"));
  field_decl->is_field = true;
  field_decl->annotations.push_back(b.annotation(
      "组件配置", {b.named_arg("文本", b.lit_str("你好"))}));
  c->members.push_back(field_decl);
  c->members.push_back(b.method("创建完毕"));
  cu->classes.push_back(c);
  Pipeline r = run_pipeline(b, cu);
  bool ok = r.ok && contains(r.dump, "创建 示例.文本框") &&
            contains(r.dump, ".文本 = ");
  check(ok, "component_config",
        r.ok ? r.dump : r.diags.first_error().message);
}

void test_string_array() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("a", b.tref("文本"), b.lit_str("你好")));
  body.push_back(b.var_decl("b", b.tref("文本"), b.lit_str("你好")));
  auto* arr_lit = b.mk<ArrayLiteralExpr>();
  arr_lit->elements.push_back(b.lit(1));
  arr_lit->elements.push_back(b.lit(2));
  arr_lit->elements.push_back(b.lit(3));
  body.push_back(
      b.var_decl("arr", b.tref_array(b.tref("整数")), arr_lit));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  Pipeline r = run_pipeline(b, cu);
  bool ok = r.ok && r.module->string_table.size() == 1 &&
            r.module->string_table[0] == "你好" &&
            contains(r.dump, "数组{1, 2, 3}");
  check(ok, "string_dedup_array_ctor",
        r.ok ? r.dump : "pipeline failed");
}

void test_event_handler() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  // Base class declares the virtual event (the real greeting path:
  // @虚拟事件 on 活动, event block on the subclass 主窗口).
  ClassDecl* activity = b.klass("活动");
  MethodDecl* ev_method = b.method("创建完毕", {}, nullptr, b.block({}));
  ev_method->annotations.push_back(b.annotation("虚拟事件"));
  activity->members.push_back(ev_method);
  cu->classes.push_back(activity);
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  auto* eb = b.mk<EventBlockDecl>();
  eb->target = b.this_expr();
  eb->event_name = "创建完毕";
  std::vector<AstStmt*> ebody;
  ebody.push_back(
      b.expr_stmt(b.call(b.ident("文本"), "输出", {b.lit_str("你好")})));
  eb->body = b.block(std::move(ebody));
  c->members.push_back(eb);
  cu->classes.push_back(c);
  Pipeline r = run_pipeline(b, cu);
  bool ok = r.ok && contains(r.dump, "注册事件") &&
            contains(r.dump, "[事件处理]") &&
            contains(r.dump, "builtin td_print");
  check(ok, "event_handler_registration",
        r.ok ? r.dump : r.diags.first_error().message);
}

// --- Java try-catch-finally (stage-3 W2) -----------------------------------

void test_java_try_hir() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  JavaRefExpr* err_code = java_error_ref(b, "码");
  AstCompilationUnit* cu = java_try_unit(
      b,
      {java_try(b,
                b.block({java_throw(b, java_new(b, "IOException"))}),
                {catch_clause(b, {"IOException"}, "e",
                              b.block({java_expr_stmt(b, err_code)}))},
                b.block({}))});
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  check(r.ok, "java_try_hir",
        r.ok ? "" : r.diags.first_error().message);
  if (r.ok) check_golden("java_try", r.dump);
}

void test_java_try_multi_catch_hir() {
  Builder b;
  BindingTable bindings = make_exception_bindings();
  AstCompilationUnit* cu = java_try_unit(
      b,
      {java_try(b, b.block({}),
                {catch_clause(b, {"IOException", "NullPointerException"},
                              "e", b.block({}))})});
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  bool ok = r.ok &&
            contains(r.dump,
                     "catch (Ljava/io/IOException; | "
                     "Ljava/lang/NullPointerException; e)");
  check(ok, "java_try_multi_catch_hir",
        r.ok ? r.dump : r.diags.first_error().message);
}

}  // namespace

int main() {
  test_property_rewrite();
  test_loop_count();
  test_loop_iter();
  test_loop_kv();
  test_loop_cond();
  test_create_sequence();
  test_auto_create();
  test_component_config();
  test_string_array();
  test_event_handler();
  test_java_try_hir();
  test_java_try_multi_catch_hir();
  std::cout << "hir: " << g_pass << "/" << (g_pass + g_fail) << " passed\n";
  return g_fail == 0 ? 0 : 1;
}
