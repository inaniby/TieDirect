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

Pipeline run_pipeline_files(Builder& b, std::vector<SemaFile> files,
                            const BindingTable& bindings,
                            const std::string& path = "主.t") {
  (void)path;
  Pipeline r;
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

Pipeline run_pipeline_with_bindings(Builder& b, AstCompilationUnit* cu,
                                    const BindingTable& bindings,
                                    const std::string& path = "主.t") {
  return run_pipeline_files(b, {{cu, path}}, bindings);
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
  // Default constructor (stage-3 W4: `new IOException()` resolves
  // <init> and the IR emits the CallBinding after Alloc).
  ParsedMethod init;
  init.name = "<init>";
  init.descriptor = "()V";
  init.access_flags = 0x0001;
  add("java/lang/Throwable", "java/lang/Object", {get_message});
  add("java/lang/Exception", "java/lang/Throwable");
  add("java/io/IOException", "java/lang/Exception", {init});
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

// --- anonymous class / lambda / lifecycle (stage-3 W3) ---------------------
// Builders and bindings copied from the sema W3 tests (same table);
// IntSupplier is added here only (expression-body lambda needs a
// non-void single-method interface).

template <typename... Ps>
std::vector<Param> params_of(Ps&&... ps) {
  std::vector<Param> v;
  (v.push_back(std::move(ps)), ...);
  return v;
}

BindingTable make_java_bindings() {
  BindingTable t;
  Diagnostics d;
  BindingOptions opts;
  auto add = [&](const std::string& name, const std::string& super,
                 std::vector<ParsedMethod> methods = {},
                 uint16_t flags = 0x0021) {
    ParsedClass pc;
    pc.binary_name = name;
    pc.super_name = super;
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
  add("com/example/IntSupplier", "java/lang/Object",
      {meth("get", "()I", 0x0401)}, 0x0601);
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
  // 第二个同名内部类：点号形简单名回退遇歧义 → TD-F-301（见 sema 同款注释）。
  add("android/view/ViewGroup$LayoutParams", "java/lang/Object",
      {meth("<init>", "()V")});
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

// 第 3 段 W11：手写 B 形态 CodeStmt（parser 的 try_b_shape 产物）。
// 链式调用 `#标题.getContext().getSystemService("window")` 被误判为 B
// （接收者含 #），fragment 为 join_token_text 形态；parse_call_fragment
// 只取首个 '(' 与末个 ')' 之间作实参，尾巴被错切为局部变量名。
CodeStmt* code_stmt_chained_call(Builder& b, const std::string& field) {
  auto* s = b.mk<CodeStmt>();
  s->form = CodeForm::CallExpr;
  s->fragment.text =
      "# " + field + " . getContext ( ) . getSystemService ( \"window\" )";
  CodeRef ref;
  ref.kind = CodeRefKind::Name;
  ref.text = field;
  s->fragment.refs = {ref};
  return s;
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

// stdlib 活动.t 形态（同 sema W5/W6 测试）：@虚拟事件 创建完毕/
// 申请权限完毕/获得返回数据/获得广播 + 四个占位方法。
AstCompilationUnit* permission_lib_unit(Builder& b) {
  AstCompilationUnit* cu_lib = b.unit("结绳.安卓");
  ClassDecl* act = b.klass("活动");
  auto virt = [&](const std::string& name, std::vector<Param> params) {
    MethodDecl* m = b.method(name, std::move(params));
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
                 b.param("数据", b.tref("文本"))));
  virt("获得广播", params_of(b.param("动作", b.tref("文本"))));
  auto perm_method = [&](const std::string& name) {
    MethodDecl* m = b.method(
        name, params_of(b.param(name == "注册广播接收器" ? "动作" : "权限名",
                                 b.tref("文本"))),
        b.tref("逻辑型"));
    m->is_placeholder = true;
    act->members.push_back(m);
  };
  perm_method("请求权限");
  perm_method("权限已授予");
  perm_method("应显示权限说明");
  perm_method("注册广播接收器");
  cu_lib->classes.push_back(act);
  return cu_lib;
}

// Activity 派生类（带 标题 字段）+ 方法体 @code 块内的生命周期声明。
AstCompilationUnit* lifecycle_unit(Builder& b,
                                   std::vector<AstStmt*> method_body_stmts,
                                   AstCompilationUnit** lib_out) {
  AstCompilationUnit* cu_lib = permission_lib_unit(b);
  if (lib_out != nullptr) *lib_out = cu_lib;
  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  VarDecl* field_decl = b.var_decl("标题", b.tref("文本"));
  field_decl->is_field = true;
  c->members.push_back(field_decl);
  c->members.push_back(b.method("创建完毕", {}, nullptr,
                                b.block(std::move(method_body_stmts))));
  cu->classes.push_back(c);
  return cu;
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

// --- anonymous class / lambda / lifecycle (stage-3 W3) ---------------------

void test_java_anon_runnable_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaNewExpr* nw = java_anon_new(
      b, "Runnable",
      {java_anon_method(b, "run", {}, b.block({}))});
  AstCompilationUnit* cu =
      java_try_unit(b, {java_expr_stmt(b, nw)});
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  check(r.ok, "java_anon_runnable_hir",
        r.ok ? "" : r.diags.first_error().message);
  if (r.ok) check_golden("java_anon_runnable", r.dump);
}

void test_java_anon_onclick_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // 语料主形态：View.OnClickListener + 捕获（@code 局部 n 只读、
  // #引用点 #标题），经 view.setOnClickListener 传入。
  JavaNewExpr* nw = java_anon_new(
      b, "View.OnClickListener",
      {java_anon_method(b, "onClick", {b.param("v", b.tref("View"))},
                        b.block({java_expr_stmt(b, java_ref_name(b, "标题")),
                                 java_expr_stmt(b, b.ident("n"))}))});
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  VarDecl* field_decl = b.var_decl("标题", b.tref("文本"));
  field_decl->is_field = true;
  c->members.push_back(field_decl);
  c->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({java_var_decl(b, "int", "n", b.lit(3)),
               java_var_decl(b, "View", "view"),
               java_expr_stmt(
                   b, b.call(b.ident("view"), "setOnClickListener", {nw}))})));
  cu->classes.push_back(c);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  check(r.ok, "java_anon_onclick_hir",
        r.ok ? "" : r.diags.first_error().message);
  if (r.ok) check_golden("java_anon_onclick", r.dump);
}

void test_java_anon_two_method_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P3-3 拓宽：TwoMethod 双方法匿名类（接口基，全覆盖）应降为一个合成
  // 类含 2 个方法；黄金文件核对方法名与描述符逐个写回。
  JavaNewExpr* nw = java_anon_new(
      b, "TwoMethod",
      {java_anon_method(b, "a", {}, b.block({})),
       java_anon_method(b, "b", {}, b.block({}))});
  AstCompilationUnit* cu = java_try_unit(b, {java_expr_stmt(b, nw)});
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  check(r.ok, "java_anon_two_method_hir",
        r.ok ? "" : r.diags.first_error().message);
  if (r.ok) check_golden("java_anon_two_method", r.dump);
}

void test_java_anon_class_base_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaNewExpr* nw = java_anon_new(
      b, "Worker",
      {java_anon_method(b, "work", {}, b.block({}))});
  AstCompilationUnit* cu = java_try_unit(b, {java_expr_stmt(b, nw)});
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  bool ok = r.ok &&
            contains(r.dump,
                     "synthetic class 示例.主窗口$1 : com.example.Worker") &&
            contains(r.dump, "合成创建 示例.主窗口$1()");
  check(ok, "java_anon_class_base_hir",
        r.ok ? r.dump : r.diags.first_error().message);
}

void test_java_lambda_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // 块体 lambda（Runnable，void）+ 表达式体 lambda（IntSupplier，
  // 返回整数）+ 带类型参数的调用实参 lambda（OnClickListener）。
  AstCompilationUnit* cu = java_try_unit(
      b,
      {java_var_decl(b, "Runnable", "r",
                     java_lambda_block(b, {}, b.block({}))),
       java_var_decl(b, "IntSupplier", "s",
                     java_lambda_expr(b, {}, b.lit(42))),
       java_var_decl(b, "View", "view"),
       java_expr_stmt(b, b.call(b.ident("view"), "setOnClickListener",
                                {java_lambda_block(
                                    b, {lambda_param(b, "v", "View")},
                                    b.block({java_expr_stmt(
                                        b, b.ident("v"))}))}))});
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  check(r.ok, "java_lambda_hir",
        r.ok ? "" : r.diags.first_error().message);
  if (r.ok) check_golden("java_lambda", r.dump);
}

void test_java_lambda_capture_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  AstCompilationUnit* cu = java_try_unit(
      b,
      {java_var_decl(b, "int", "n", b.lit(3)),
       java_var_decl(b, "Runnable", "r",
                     java_lambda_block(
                         b, {},
                         b.block({java_expr_stmt(
                             b, java_binary(b, BinaryOp::Add, b.ident("n"),
                                            b.lit(1)))})))});
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  bool ok = r.ok && contains(r.dump, "field __cap_n: 整数 [final]") &&
            contains(r.dump, "合成创建 示例.主窗口$1(n)") &&
            contains(r.dump, "本对象.__cap_n");
  check(ok, "java_lambda_capture_hir",
        r.ok ? r.dump : r.diags.first_error().message);
}

void test_java_anon_this_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  JavaNewExpr* nw = java_anon_new(
      b, "Runnable",
      {java_anon_method(b, "run", {},
                        b.block({java_expr_stmt(b, b.ident("this"))}))});
  AstCompilationUnit* cu = java_try_unit(b, {java_expr_stmt(b, nw)});
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  bool ok = r.ok && contains(r.dump, "func 示例.主窗口$1.run(本对象)");
  check(ok, "java_anon_this_hir",
        r.ok ? r.dump : r.diags.first_error().message);
}

void test_java_lifecycle_oncreate_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  AstCompilationUnit* lib = nullptr;
  AstCompilationUnit* cu = lifecycle_unit(
      b,
      {java_lifecycle(b, "onCreate",
                      {b.param("savedInstanceState", b.tref("Bundle"))},
                      b.block({java_expr_stmt(
                                   b, b.call(b.ident("super"), "onCreate",
                                             {b.ident("savedInstanceState")})),
                               java_expr_stmt(b, java_ref_name(b, "标题"))}))},
      &lib);
  Pipeline r =
      run_pipeline_files(b, {{lib, "活动.t"}, {cu, "主.t"}}, bindings);
  check(r.ok, "java_lifecycle_oncreate_hir",
        r.ok ? "" : r.diags.first_error().message);
  if (r.ok) {
    check_golden("java_lifecycle", r.dump);
    // D-INT-58：生命周期覆写的签名限定名必须回填（与普通方法一致），
    // 否则 IR 虚表槽位目标是空串，后端发 "td_" 未定义重定位。
    bool found_override = false;
    bool sig_named = false;
    for (const auto& cls : r.module->classes) {
      for (const auto& fn : cls->methods) {
        if (!fn->is_lifecycle_override) continue;
        found_override = true;
        if (fn->signature.qualified_name == fn->qualified_name &&
            fn->signature.qualified_name == "示例.演示.主窗口.onCreate")
          sig_named = true;
      }
    }
    check(found_override && sig_named,
          "java_lifecycle_oncreate_sig_qualified_name",
          found_override ? "签名限定名未回填" : "未找到生命周期覆写");
  }
}

void test_java_lifecycle_class_member_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  AstCompilationUnit* cu_lib = permission_lib_unit(b);
  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  VarDecl* field_decl = b.var_decl("标题", b.tref("文本"));
  field_decl->is_field = true;
  c->members.push_back(field_decl);
  c->members.push_back(java_lifecycle(
      b, "onResume", {}, b.block({java_expr_stmt(b, java_ref_name(b, "标题"))})));
  c->members.push_back(b.method("创建完毕", {}, nullptr, b.block({})));
  cu->classes.push_back(c);
  Pipeline r =
      run_pipeline_files(b, {{cu_lib, "活动.t"}, {cu, "主.t"}}, bindings);
  // 类体 @code 形态：覆写函数须出现在类的 methods 中（带标志），体
  // 内 #引用点仍按 §3.4 求解。
  bool ok = r.ok &&
            contains(r.dump, "func 示例.演示.主窗口.onResume(本对象) -> 空 "
                             "[生命周期覆写]");
  check(ok, "java_lifecycle_class_member_hir",
        r.ok ? r.dump : r.diags.first_error().message);
}

// --- @code 合成方法抽取（第 3 段 W4）----------------------------------------

// #引用点构造（kind + 原文）。
JavaRefExpr* java_ref_kind(Builder& b, CodeRefKind kind,
                           const std::string& text) {
  auto* e = b.mk<JavaRefExpr>();
  e->ref.kind = kind;
  e->ref.text = text;
  return e;
}

// 含包围局部 n（整数 = 3）的方法体 + @code 块（BlockStmt，Java 语句）。
AstCompilationUnit* code_extract_unit(Builder& b,
                                      std::vector<AstStmt*> code_stmts,
                                      bool with_local = true) {
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  if (with_local) body.push_back(b.var_decl("n", b.tref("整数"), b.lit(3)));
  body.push_back(b.block(std::move(code_stmts)));
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block(std::move(body))));
  cu->classes.push_back(c);
  return cu;
}

void test_code_extract_local_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // #n 与普通标识符 n 解析到同一包围局部 -> 一个参数（去重）。
  AstCompilationUnit* cu = code_extract_unit(b, {
      java_expr_stmt(b, java_ref_name(b, "n")),
      java_expr_stmt(b, b.ident("n"))});
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  bool ok = r.ok &&
            contains(r.dump, "code holder 示例.主窗口$Code") &&
            contains(r.dump, "func 示例.主窗口$Code.$code$0(n: 整数)") &&
            contains(r.dump, "code 示例.主窗口$Code.$code$0(n)");
  check(ok, "code_extract_local_hir",
        r.ok ? r.dump : r.diags.first_error().message);
}

void test_code_extract_receiver_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // #标题 解析到字段 -> 接收者参数（体内经本对象读字段）。
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  VarDecl* field_decl = b.var_decl("标题", b.tref("文本"));
  field_decl->is_field = true;
  c->members.push_back(field_decl);
  c->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({b.block({java_expr_stmt(b, java_ref_name(b, "标题"))})})));
  cu->classes.push_back(c);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  bool ok = r.ok &&
            contains(r.dump,
                     "func 示例.主窗口$Code.$code$0(本对象: 示例.主窗口)") &&
            contains(r.dump, "code 示例.主窗口$Code.$code$0(本对象)") &&
            contains(r.dump, "本对象.标题");
  check(ok, "code_extract_receiver_hir",
        r.ok ? r.dump : r.diags.first_error().message);
}

void test_code_extract_cls_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // #cls<java/lang/Object> -> $cls$0 参数（java.lang.Class；#cls
  // 文本按绑定表二进制名查）。
  AstCompilationUnit* cu = code_extract_unit(
      b,
      {java_expr_stmt(
          b, java_ref_kind(b, CodeRefKind::Class, "java/lang/Object"))},
      false);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  bool ok = r.ok &&
            contains(r.dump, "$cls$0: java.lang.Class") &&
            contains(r.dump, "code 示例.主窗口$Code.$code$0(");
  check(ok, "code_extract_cls_hir",
        r.ok ? r.dump : r.diags.first_error().message);
}

void test_code_extract_two_blocks_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // 同一方法内两个 @code 块 -> $code$0 与 $code$1（源码顺序编号）。
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({b.block({java_expr_stmt(b, b.lit(1))}),
               b.block({java_expr_stmt(b, b.lit(2))})})));
  cu->classes.push_back(c);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  bool ok = r.ok && contains(r.dump, "$code$0") &&
            contains(r.dump, "$code$1");
  check(ok, "code_extract_two_blocks_hir",
        r.ok ? r.dump : r.diags.first_error().message);
}

void test_code_extract_rebind_no_extract_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // 包围局部重绑定（n = 5）-> 不抽取（参数按值拷贝，写回会丢失），
  // 内联降低（无 code holder）。
  AstCompilationUnit* cu = code_extract_unit(b, {
      java_expr_stmt(
          b, java_binary(b, BinaryOp::Assign, b.ident("n"), b.lit(5)))});
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  bool ok = r.ok && !contains(r.dump, "code holder");
  check(ok, "code_extract_rebind_no_extract_hir",
        r.ok ? r.dump : r.diags.first_error().message);
}

void test_code_extract_valued_return_inline_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // 非 void 方法内带值 return 的 @code 块 -> 不抽取（return 归包围方法）。
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  JavaReturnStmt* ret_stmt = b.mk<JavaReturnStmt>();
  ret_stmt->expr = b.lit(42);
  // 方法体：@code 块（带值 return）+ 结绳 return（sema 的返回值
  // 检查认结绳 return；@code 的 return 归包围方法、内联降低）。
  c->members.push_back(b.method(
      "取值", {}, b.tref("整数"),
      b.block({b.block({ret_stmt}), b.ret(b.lit(0))})));
  cu->classes.push_back(c);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  bool ok = r.ok && !contains(r.dump, "code holder") &&
            contains(r.dump, "返回 42");
  check(ok, "code_extract_valued_return_inline_hir",
        r.ok ? r.dump : r.diags.first_error().message);
}

void test_code_extract_set_rejected_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // #set 不能作合成方法参数（写不是值）-> TD-F-402（W4 边界）。
  AstCompilationUnit* cu = code_extract_unit(
      b,
      {java_expr_stmt(b, java_ref_kind(b, CodeRefKind::Set, "标题"))},
      false);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  bool ok = !r.ok && r.diags.first_error().code == "TD-F-402";
  check(ok, "code_extract_set_rejected_hir",
        r.ok ? r.dump : r.diags.first_error().message);
}

// 第 3 段 W5：@JavascriptInterface 的方法在 HIR 打印里带 [JS 接口]
// 标记；未标注的方法不带（标记恰出现一次）。
void test_js_interface_hir_marker() {
  Builder b;
  BindingTable bindings;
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
  Pipeline r = run_pipeline_files(b, {{cu, "主.t"}}, bindings);
  bool ok = r.ok && contains(r.dump, "func 示例.桥接.JsBridge.问候(") &&
            contains(r.dump, "[JS 接口]");
  size_t count = 0, pos = 0;
  while ((pos = r.dump.find("[JS 接口]", pos)) != std::string::npos) {
    ++count;
    pos += 8;
  }
  check(ok && count == 1, "js_interface_hir_marker",
        r.ok ? r.dump : r.diags.first_error().message);
}

// --- 第 3 段 W11：W10 四项修的单元测试（desugar 精确匹配）+ @code 限制 ---
// binding_id 只区分（类，方法名），不区分重载——HIR 层只能断言管线
// 通过（修前 TD-I-102）；哪个重载被命中由 IR 层签名断言（见 ir 套件）。

void test_java_desugar_exact_match_string_overload() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // W10 修 1：Context.getSystemService 有 (String)/(Class) 两个 1 元
  // 重载；修前精确匹配未命中、元数回退遇歧义报 TD-I-102。String 实参
  // 应精确命中 String 重载，管线通过。
  AstCompilationUnit* cu = code_extract_unit(
      b,
      {java_var_decl(b, "Context", "ctx"),
       java_expr_stmt(b, b.call(b.ident("ctx"), "getSystemService",
                                {b.lit_str("window")}))},
      false);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  check(r.ok && contains(r.dump, "getSystemService"),
        "java_desugar_exact_match_string_overload",
        r.ok ? r.dump : dump_diags(r.diags));
}

void test_java_desugar_exact_match_class_overload() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // 同上，Class 实参精确命中 Class 重载。
  AstCompilationUnit* cu = code_extract_unit(
      b,
      {java_var_decl(b, "Context", "ctx"),
       java_var_decl(b, "Class", "clazz"),
       java_expr_stmt(b, b.call(b.ident("ctx"), "getSystemService",
                                {b.ident("clazz")}))},
      false);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  check(r.ok && contains(r.dump, "getSystemService"),
        "java_desugar_exact_match_class_overload",
        r.ok ? r.dump : dump_diags(r.diags));
}

void test_java_inherited_method_td_i_102() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // L3：find_methods_by_name 只查接收者本类方法。tv.getContext()
  // （getContext 在父类 View 上）→ TD-I-102“无匹配重载”。
  AstCompilationUnit* cu = code_extract_unit(
      b,
      {java_var_decl(b, "TextView", "tv"),
       java_expr_stmt(b, b.call(b.ident("tv"), "getContext", {}))},
      false);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  check(!r.ok && has_code(r.diags, "TD-I-102") &&
            contains(dump_diags(r.diags), "无匹配重载"),
        "java_inherited_method_td_i_102",
        r.ok ? r.dump : dump_diags(r.diags));
}

void test_java_inherited_method_cast_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // L3b 正向：强转接收者到声明类后可决议。
  auto* cast = b.mk<CastExpr>();
  cast->expr = b.ident("tv");
  cast->target = b.tref("android.view.View");
  AstCompilationUnit* cu = code_extract_unit(
      b,
      {java_var_decl(b, "TextView", "tv"),
       java_expr_stmt(b, b.call(cast, "getContext", {}))},
      false);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  check(r.ok && contains(r.dump, "getContext"),
        "java_inherited_method_cast_ok",
        r.ok ? r.dump : dump_diags(r.diags));
}

void test_java_settext_ambiguity_td_i_102() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // setText 有 (CharSequence)/(int) 两个 1 元重载，String 实参与
  // 两者皆不精确匹配，元数回退遇歧义 → TD-I-102（overlay-demo 同款）。
  AstCompilationUnit* cu = code_extract_unit(
      b,
      {java_var_decl(b, "TextView", "tv"),
       java_expr_stmt(
           b, b.call(b.ident("tv"), "setText", {b.lit_str("x")}))},
      false);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  check(!r.ok && has_code(r.diags, "TD-I-102"),
        "java_settext_ambiguity_td_i_102",
        r.ok ? r.dump : dump_diags(r.diags));
}

void test_java_append_unique_overload_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // append 只有 (CharSequence) 一个 1 元重载，元数回退可唯一决议。
  AstCompilationUnit* cu = code_extract_unit(
      b,
      {java_var_decl(b, "TextView", "tv"),
       java_expr_stmt(
           b, b.call(b.ident("tv"), "append", {b.lit_str("x")}))},
      false);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  check(r.ok && contains(r.dump, "append"),
        "java_append_unique_overload_ok",
        r.ok ? r.dump : dump_diags(r.diags));
}

void test_java_null_arg_no_overload_td_i_102() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // L11：null 实参无类型，重载决议无从匹配 → TD-I-102“无匹配重载”。
  auto* null_lit = b.mk<NullLiteral>();
  AstCompilationUnit* cu = code_extract_unit(
      b,
      {java_var_decl(b, "TextView", "tv"),
       java_expr_stmt(b, b.call(b.ident("tv"), "setText", {null_lit}))},
      false);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  check(!r.ok && has_code(r.diags, "TD-I-102") &&
            contains(dump_diags(r.diags), "无匹配重载"),
        "java_null_arg_no_overload_td_i_102",
        r.ok ? r.dump : dump_diags(r.diags));
}

void test_java_settext_int_overload_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // setText(int) 正向：int 实参与 (I) 重载精确匹配（与 String 实参
  // 的歧义对照，见 test_java_settext_ambiguity_td_i_102）。
  AstCompilationUnit* cu = code_extract_unit(
      b,
      {java_var_decl(b, "TextView", "tv"),
       java_expr_stmt(b, b.call(b.ident("tv"), "setText", {b.lit(42)}))},
      false);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  check(r.ok && contains(r.dump, "setText"),
        "java_settext_int_overload_ok",
        r.ok ? r.dump : dump_diags(r.diags));
}

void test_java_string_plus_string_hir_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P2 正向（HIR 层）：String + String 在子集内，desugar 不报错。
  AstCompilationUnit* cu = code_extract_unit(
      b,
      {java_var_decl(b, "String", "s",
                     java_binary(b, BinaryOp::Add, b.lit_str("a"),
                                 b.lit_str("b")))},
      false);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  check(r.ok, "java_string_plus_string_hir_ok",
        r.ok ? "" : dump_diags(r.diags));
  check(r.ok && contains(r.dump, "\"a\""),
        "java_string_plus_string_hir_ok_dump",
        r.ok ? r.dump : "");
}

void test_java_char_literal_hir_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P6b 正向（HIR 层）：char c = 'x' 通过 desugar。
  auto* ch = b.mk<CharLiteral>();
  ch->text = "'x'";
  ch->value = U'x';
  AstCompilationUnit* cu =
      code_extract_unit(b, {java_var_decl(b, "char", "c", ch)}, false);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  check(r.ok, "java_char_literal_hir_ok",
        r.ok ? "" : dump_diags(r.diags));
}

void test_java_chained_call_mangled_local_hir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // L7：链式调用的 B 形态误判在 HIR 的落点。parse_call_fragment 只取
  // 首 '(' 与末 ')' 之间作实参，尾巴被错切为局部变量名；HIR 产出
  // CodeCall（实参为该名字的 Local），到 IR 才报 TD-I-102“无槽位”
  // （IR 套件钉诊断码；此处钉错切位置）。
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  VarDecl* field_decl = b.var_decl("标题", b.tref("文本"));
  field_decl->is_field = true;
  c->members.push_back(field_decl);
  c->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({b.block({code_stmt_chained_call(b, "标题")})})));
  cu->classes.push_back(c);
  Pipeline r = run_pipeline_with_bindings(b, cu, bindings);
  check(r.ok && contains(r.dump, ") . getSystemService ( \"window\""),
        "java_chained_call_mangled_local_hir",
        r.ok ? r.dump : dump_diags(r.diags));
}

}  // namespace

// --- 第 4 阶段 C2：`失败` 的 HIR 占位 -------------------------------------
// `失败` 的 HIR 形态（FailTask 节点 + 状态机降法）由 C4 接管；
// 未展开即进入 HIR 时报 TD-I-102（与 AwaitExpr 同款），不静默丢弃。
void test_fail_stmt_hir_td_i_102() {
  // 第 4 阶段 C4：C2 锁定的“`失败` 未展开即报 TD-I-102”占位已退役——
  // `失败` 由本项接管为真降法（HirStmt::FailTask，IR 段发
  // td_task_fail）。函数名保留作锁定痕迹，断言改向为正向：管线编过，
  // HIR 含 FailTask 节点。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("演示");
  auto* fail = b.mk<FailStmt>();
  fail->code = b.lit(42);
  fail->message = b.lit_str("演示错误");
  MethodDecl* m = b.method("流程", {}, b.tref("空"), b.block1(fail));
  m->annotations.push_back(b.annotation("异步方法"));
  c->members.push_back(m);
  cu->classes.push_back(c);
  Pipeline r = run_pipeline(b, cu);
  check(r.ok && contains(r.dump, "失败(42, \"演示错误\"#0)"),
        "fail_stmt_hir_td_i_102",
        r.ok ? r.dump : dump_diags(r.diags));
}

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
  test_java_anon_runnable_hir();
  test_java_anon_onclick_hir();
  test_java_anon_two_method_hir();
  test_java_anon_class_base_hir();
  test_java_lambda_hir();
  test_java_lambda_capture_hir();
  test_java_anon_this_hir();
  test_java_lifecycle_oncreate_hir();
  test_java_lifecycle_class_member_hir();
  test_code_extract_local_hir();
  test_code_extract_receiver_hir();
  test_code_extract_cls_hir();
  test_code_extract_two_blocks_hir();
  test_code_extract_rebind_no_extract_hir();
  test_code_extract_valued_return_inline_hir();
  test_code_extract_set_rejected_hir();
  // 第 3 段 W5：@JavascriptInterface。
  test_js_interface_hir_marker();
  // 第 3 段 W11：W10 desugar 精确匹配 + @code 限制（HIR 层）。
  test_java_desugar_exact_match_string_overload();
  test_java_desugar_exact_match_class_overload();
  test_java_inherited_method_td_i_102();
  test_java_inherited_method_cast_ok();
  test_java_settext_ambiguity_td_i_102();
  test_java_append_unique_overload_ok();
  test_java_null_arg_no_overload_td_i_102();  // 第 3 段 W11：L11
  test_java_settext_int_overload_ok();  // 第 3 段 W11
  test_java_string_plus_string_hir_ok();  // 第 3 段 W11：P2 正向
  test_java_char_literal_hir_ok();  // 第 3 段 W11：P6b 正向
  test_java_chained_call_mangled_local_hir();
  test_fail_stmt_hir_td_i_102();  // 第 4 阶段 C2 锁定、C4 改向：失败真降法
  std::cout << "hir: " << g_pass << "/" << (g_pass + g_fail) << " passed\n";
  return g_fail == 0 ? 0 : 1;
}
