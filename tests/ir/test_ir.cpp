// test_ir.cpp -- IR linearization + verify_ir tests (A2 route).
// The greeting program runs the full Sema -> HIR -> IR pipeline and is
// compared against a .tir golden file; verify_ir is exercised with one
// hand-built valid module (must accept) and eleven mutations (must reject).
// Set TIEDIRECT_UPDATE_GOLDENS=1 to rewrite tests/ir/expected/*.tir.
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "ast_builders.h"
#include "binding/binding_table.h"
#include "binding/class_file.h"
#include "binding/descriptor.h"
#include "hir/hir_builder.h"
#include "ir/ir_builder.h"
#include "ir/ir_printer.h"
#include "ir/ir_verify.h"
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
  std::string path = expected_dir() + "/" + name + ".tir";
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

// --- IR value helpers -------------------------------------------------------

IrType i32_type() {
  IrType t;
  t.kind = IrTypeKind::I32;
  return t;
}
IrType i64_type() {
  IrType t;
  t.kind = IrTypeKind::I64;
  return t;
}
IrType text_type() {
  IrType t;
  t.kind = IrTypeKind::Text;
  return t;
}
IrType void_type() { return IrType{}; }
IrType class_type(const std::string& name) {
  IrType t;
  t.kind = IrTypeKind::Class;
  t.qualified_name = name;
  return t;
}

IrValue temp(uint32_t id, IrType type) {
  IrValue v;
  v.kind = IrValue::Kind::Temp;
  v.id = id;
  v.type = type;
  return v;
}
IrValue const_int(int64_t n) {
  IrValue v;
  v.kind = IrValue::Kind::ConstInt;
  v.type = i32_type();
  v.int_value = n;
  return v;
}
IrValue param(uint32_t id, IrType type) {
  IrValue v;
  v.kind = IrValue::Kind::Param;
  v.id = id;
  v.type = type;
  return v;
}

IrInstruction instr(IrOp op, IrValue result = IrValue{},
                    std::vector<IrValue> operands = {}) {
  IrInstruction in;
  in.op = op;
  in.result = result;
  in.operands = std::move(operands);
  return in;
}

// --- a minimal valid module -------------------------------------------------

IrModule make_valid_module() {
  IrModule m;
  m.module_name = "测试";
  m.files.push_back("主.t");
  IrClass cls;
  cls.qualified_name = "示例.窗口";
  IrField f;
  f.name = "标题";
  f.type = text_type();
  cls.fields.push_back(f);
  IrMethodInfo mi;
  mi.name = "设置大小";
  mi.signature.return_type = void_type();
  mi.signature.params = {i32_type(), i32_type()};
  mi.signature.name = "设置大小";
  mi.signature.qualified_name = "示例.窗口.设置大小";
  mi.vtable_slot = 0;
  cls.methods.push_back(mi);
  m.classes.push_back(cls);

  IrFunction fn;
  fn.qualified_name = "示例.窗口.设置大小";
  fn.class_name = "示例.窗口";
  fn.signature = mi.signature;
  fn.signature.has_this = true;
  fn.signature.this_type = class_type("示例.窗口");
  IrParam this_p{"本对象", class_type("示例.窗口"), 0};
  IrParam w{"宽", i32_type(), 1};
  IrParam h{"高", i32_type(), 2};
  fn.params = {this_p, w, h};
  IrBasicBlock bb;
  bb.id = 0;
  bb.instructions.push_back(
      instr(IrOp::StoreLocal, IrValue{},
            {param(0, class_type("示例.窗口"))}));
  bb.instructions.back().slot = 0;
  bb.instructions.push_back(
      instr(IrOp::StoreLocal, IrValue{}, {param(1, i32_type())}));
  bb.instructions.back().slot = 1;
  bb.instructions.push_back(
      instr(IrOp::StoreLocal, IrValue{}, {param(2, i32_type())}));
  bb.instructions.back().slot = 2;
  bb.instructions.push_back(instr(IrOp::Return));
  fn.blocks.push_back(bb);
  m.functions.push_back(fn);
  return m;
}

bool verifies(const IrModule& m, std::string* first_code = nullptr) {
  Diagnostics diags;
  bool ok = verify_ir(m, diags);
  if (!ok && first_code != nullptr && !diags.first_error().code.empty())
    *first_code = diags.first_error().code;
  return ok;
}

// --- tests ------------------------------------------------------------------

void test_greeting_pipeline() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  auto* ev = b.mk<DefineEventDecl>();
  ev->name = "创建完毕";
  c->members.push_back(ev);
  auto* eb = b.mk<EventBlockDecl>();
  eb->target = b.this_expr();
  eb->event_name = "创建完毕";
  std::vector<AstStmt*> ebody;
  ebody.push_back(
      b.expr_stmt(b.call(b.ident("文本"), "输出", {b.lit_str("你好")})));
  eb->body = b.block(std::move(ebody));
  c->members.push_back(eb);
  cu->classes.push_back(c);

  Diagnostics diags;
  BindingTable bindings;
  std::vector<SemaFile> files{{cu, "主.t"}};
  Sema sema(files, b.arena, bindings, diags);
  if (!sema.run()) {
    check(false, "golden_greeting", diags.first_error().message);
    return;
  }
  HirBuilder hb(files, sema.symbol_table_mut(),
                sema.generic_instantiations(), bindings, diags, "测试");
  std::unique_ptr<HirModule> hir = hb.build();
  if (hir == nullptr) {
    check(false, "golden_greeting", diags.first_error().message);
    return;
  }
  IrBuilder ib(hir.get(), diags);
  std::unique_ptr<IrModule> ir = ib.build();
  if (ir == nullptr) {
    check(false, "golden_greeting", diags.first_error().message);
    return;
  }
  bool ok_verify = verifies(*ir);
  if (!ok_verify) {
    Diagnostics d2;
    verify_ir(*ir, d2);
    std::string detail;
    for (const Diagnostic& d : d2.all()) detail += d.code + ": " + d.message + " | ";
    check(false, "verify_greeting", detail);
  } else {
    check(true, "verify_greeting");
  }
  check_golden("greeting", print_ir(*ir));
}

// W5/W6: permission builtins lower to CallBuiltin with the hidden
// operands (receiver handle, event number, request code). Full
// pipeline: stdlib 活动.t shape + user class calling the four
// methods from its 创建完毕 event block.
void test_permission_builtin_lowering() {
  Builder b;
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

  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  auto* eb_create = b.mk<EventBlockDecl>();
  eb_create->target = b.this_expr();
  eb_create->event_name = "创建完毕";
  std::vector<AstStmt*> cbody;
  cbody.push_back(b.expr_stmt(
      b.call(nullptr, "请求权限", {b.lit_str("android.permission.CAMERA")})));
  cbody.push_back(b.expr_stmt(
      b.call(nullptr, "权限已授予", {b.lit_str("android.permission.CAMERA")})));
  cbody.push_back(b.expr_stmt(b.call(
      nullptr, "应显示权限说明", {b.lit_str("android.permission.CAMERA")})));
  cbody.push_back(b.expr_stmt(b.call(
      nullptr, "注册广播接收器", {b.lit_str("com.example.demo.PING")})));
  eb_create->body = b.block(std::move(cbody));
  c->members.push_back(eb_create);
  auto* eb_perm = b.mk<EventBlockDecl>();
  eb_perm->target = b.this_expr();
  eb_perm->event_name = "申请权限完毕";
  // 第 3 段 W6：事件块参数须与定义事件一致（TD-F-302；此前 @虚拟
  // 事件的定义符号不决议，检查被跳过，夹具漏写参数也未报错）。
  eb_perm->params = params_of(b.param("权限名", b.tref("文本")),
                              b.param("已授予", b.tref("逻辑型")),
                              b.param("永久拒绝", b.tref("逻辑型")));
  std::vector<AstStmt*> pbody;
  pbody.push_back(b.expr_stmt(
      b.call(b.ident("文本"), "输出", {b.lit_str("权限结果")})));
  eb_perm->body = b.block(std::move(pbody));
  c->members.push_back(eb_perm);
  cu->classes.push_back(c);

  Diagnostics diags;
  BindingTable bindings;
  std::vector<SemaFile> files{{cu_lib, "活动.t"}, {cu, "主.t"}};
  Sema sema(files, b.arena, bindings, diags);
  if (!sema.run()) {
    check(false, "permission_lowering_sema", diags.first_error().message);
    return;
  }
  HirBuilder hb(files, sema.symbol_table_mut(),
                sema.generic_instantiations(), bindings, diags, "测试");
  std::unique_ptr<HirModule> hir = hb.build();
  if (hir == nullptr) {
    check(false, "permission_lowering_hir", diags.first_error().message);
    return;
  }
  IrBuilder ib(hir.get(), diags);
  std::unique_ptr<IrModule> ir = ib.build();
  if (ir == nullptr) {
    check(false, "permission_lowering_ir", diags.first_error().message);
    return;
  }
  check(verifies(*ir), "permission_lowering_verify");
  // Scan for the four CallBuiltins and their hidden operands.
  int seen_request = 0, seen_check = 0, seen_rationale = 0,
      seen_register = 0;
  for (const IrFunction& fn : ir->functions) {
    for (const IrBasicBlock& bb : fn.blocks) {
      for (const IrInstruction& in : bb.instructions) {
        if (in.op != IrOp::CallBuiltin) continue;
        if (in.symbol == "td_request_permission") {
          ++seen_request;
          check(in.operands.size() == 4, "perm_request_operands",
                "got " + std::to_string(in.operands.size()));
          if (in.operands.size() == 4) {
            check(in.operands[2].kind == IrValue::Kind::ConstInt &&
                      in.operands[2].int_value == 2,
                  "perm_request_event_no");
            check(in.operands[3].kind == IrValue::Kind::ConstInt &&
                      in.operands[3].int_value == 1,
                  "perm_request_code");
            check(in.signature.params.size() == 4,
                  "perm_request_signature");
          }
        } else if (in.symbol == "td_check_permission") {
          ++seen_check;
          check(in.operands.size() == 1, "perm_check_operands");
        } else if (in.symbol == "td_should_show_rationale") {
          ++seen_rationale;
          check(in.operands.size() == 1, "perm_rationale_operands");
        } else if (in.symbol == "td_register_receiver") {
          ++seen_register;
          check(in.operands.size() == 3, "perm_register_operands",
                "got " + std::to_string(in.operands.size()));
          if (in.operands.size() == 3) {
            check(in.operands[2].kind == IrValue::Kind::ConstInt &&
                      in.operands[2].int_value == 4,
                  "perm_register_event_no");
            check(in.signature.params.size() == 3,
                  "perm_register_signature");
          }
        }
      }
    }
  }
  check(seen_request == 1, "perm_request_seen",
        "got " + std::to_string(seen_request));
  check(seen_check == 1, "perm_check_seen",
        "got " + std::to_string(seen_check));
  check(seen_rationale == 1, "perm_rationale_seen",
        "got " + std::to_string(seen_rationale));
  check(seen_register == 1, "perm_register_seen",
        "got " + std::to_string(seen_register));
}

void test_verify_accepts_valid() {
  IrModule m = make_valid_module();
  check(verifies(m), "verify_accepts_valid");
}

// 移位 lowering（第 4 阶段 Q_rsqrt）：HIR 二元名 "<<" / ">>" 落为
// IrOp::Shl / Shr；全管线 Sema -> HIR -> IR 打印含 shl / shr 且校验通过。
void test_shift_pipeline() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  auto bin = [&](BinaryOp op, AstExpr* lhs, AstExpr* rhs) {
    auto* e = b.mk<BinaryExpr>();
    e->op = op;
    e->lhs = lhs;
    e->rhs = rhs;
    return e;
  };
  c->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({b.var_decl("a", b.tref("整数"),
                          bin(BinaryOp::Shl, b.lit(8), b.lit(1))),
               b.var_decl("c", b.tref("整数"),
                          bin(BinaryOp::Shr, b.ident("a"), b.lit(1)))})));
  cu->classes.push_back(c);
  Diagnostics diags;
  BindingTable bindings;
  std::vector<SemaFile> files{{cu, "主.t"}};
  Sema sema(files, b.arena, bindings, diags);
  if (!sema.run()) {
    check(false, "shift_pipeline_sema", diags.first_error().message);
    return;
  }
  HirBuilder hb(files, sema.symbol_table_mut(),
                sema.generic_instantiations(), bindings, diags, "测试");
  std::unique_ptr<HirModule> hir = hb.build();
  if (hir == nullptr) {
    check(false, "shift_pipeline_hir", diags.first_error().message);
    return;
  }
  IrBuilder ib(hir.get(), diags);
  std::unique_ptr<IrModule> ir = ib.build();
  if (ir == nullptr) {
    check(false, "shift_pipeline_ir", diags.first_error().message);
    return;
  }
  check(verifies(*ir), "shift_pipeline_verify");
  std::string text = print_ir(*ir);
  check(text.find("shl") != std::string::npos, "shift_pipeline_has_shl",
        text);
  check(text.find("shr") != std::string::npos, "shift_pipeline_has_shr",
        text);
}

void test_verify_shift_result_type() {
  // 移位结果须为左操作数类型：i32 << i32 得 i64 即拒。
  IrModule m = make_valid_module();
  IrBasicBlock& bb = m.functions[0].blocks[0];
  bb.instructions.clear();
  bb.instructions.push_back(instr(IrOp::Shl, temp(0, i64_type()),
                                  {const_int(1), const_int(2)}));
  bb.instructions.push_back(instr(IrOp::Return));
  check(!verifies(m), "verify_rejects_shift_result_not_lhs_type");
}

// 联合字段访问 lowering（第 4 阶段 Q_rsqrt）：union 局部变量的字段
// 读写落为槽位读写 + Bitcast（槽位取先声明的最大成员 f → f32；
// 写 i（i32）时 Bitcast i32→f32，读 i 时 Bitcast f32→i32，读 f 无转换）。
void test_union_pipeline() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  auto* u = b.mk<UnionDecl>();
  u->name = "F32位";
  auto* f = b.var_decl("f", b.tref("单精度"));
  f->is_field = true;
  auto* i = b.var_decl("i", b.tref("整数"));
  i->is_field = true;
  u->members = {f, i};
  cu->unions.push_back(u);
  ClassDecl* c = b.klass("主窗口");
  auto bin = [&](BinaryOp op, AstExpr* lhs, AstExpr* rhs) {
    auto* e = b.mk<BinaryExpr>();
    e->op = op;
    e->lhs = lhs;
    e->rhs = rhs;
    return e;
  };
  c->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({b.var_decl("v", b.tref("F32位")),
               b.expr_stmt(bin(BinaryOp::Assign, b.field(b.ident("v"), "i"),
                               bin(BinaryOp::Shl, b.lit(8), b.lit(1)))),
               b.var_decl("y", b.tref("单精度"), b.field(b.ident("v"), "f")),
               b.var_decl("z", b.tref("整数"), b.field(b.ident("v"), "i"))})));
  cu->classes.push_back(c);
  Diagnostics diags;
  BindingTable bindings;
  std::vector<SemaFile> files{{cu, "主.t"}};
  Sema sema(files, b.arena, bindings, diags);
  if (!sema.run()) {
    check(false, "union_pipeline_sema", diags.first_error().message);
    return;
  }
  HirBuilder hb(files, sema.symbol_table_mut(),
                sema.generic_instantiations(), bindings, diags, "测试");
  std::unique_ptr<HirModule> hir = hb.build();
  if (hir == nullptr) {
    check(false, "union_pipeline_hir", diags.first_error().message);
    return;
  }
  IrBuilder ib(hir.get(), diags);
  std::unique_ptr<IrModule> ir = ib.build();
  if (ir == nullptr) {
    check(false, "union_pipeline_ir", diags.first_error().message);
    return;
  }
  check(verifies(*ir), "union_pipeline_verify");
  std::string text = print_ir(*ir);
  check(text.find("bitcast") != std::string::npos,
        "union_pipeline_has_bitcast", text);
  check(text.find("shl") != std::string::npos, "union_pipeline_has_shl",
        text);
}

void test_verify_bitcast_width() {
  // bitcast i32 -> f32 接受（同宽）。
  IrModule m = make_valid_module();
  IrBasicBlock& bb = m.functions[0].blocks[0];
  bb.instructions.clear();
  IrType f32;
  f32.kind = IrTypeKind::F32;
  bb.instructions.push_back(
      instr(IrOp::Bitcast, temp(0, f32), {const_int(1)}));
  bb.instructions.push_back(instr(IrOp::Return));
  check(verifies(m), "verify_accepts_bitcast_same_width");
}

void test_verify_bitcast_width_mismatch() {
  // bitcast i32 -> f64 拒（宽度不等）。
  IrModule m = make_valid_module();
  IrBasicBlock& bb = m.functions[0].blocks[0];
  bb.instructions.clear();
  IrType f64;
  f64.kind = IrTypeKind::F64;
  bb.instructions.push_back(
      instr(IrOp::Bitcast, temp(0, f64), {const_int(1)}));
  bb.instructions.push_back(instr(IrOp::Return));
  check(!verifies(m), "verify_rejects_bitcast_width_mismatch");
}

void test_verify_shift_float_operand() {
  // 移位操作数须为整数：f32 >> i32 即拒。
  IrModule m = make_valid_module();
  IrBasicBlock& bb = m.functions[0].blocks[0];
  bb.instructions.clear();
  IrType f32;
  f32.kind = IrTypeKind::F32;
  IrValue fconst;
  fconst.kind = IrValue::Kind::ConstFloat;
  fconst.type = f32;
  fconst.float_value = 1.5;
  bb.instructions.push_back(instr(IrOp::Shr, temp(0, i32_type()),
                                  {fconst, const_int(1)}));
  bb.instructions.push_back(instr(IrOp::Return));
  check(!verifies(m), "verify_rejects_shift_float_operand");
}

// D-INT-31：只调权限/广播内置、不写任何处理块的程序，IR 的
// binding_refs 必须含四个载体触发内置名（build_carriers 的第二触发
// 通道；事件表里没有对应事件时全靠它出 DEX）。非载体内置 td_print
// 不得记入。
void test_permission_builtin_binding_refs() {
  Builder b;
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

  // 用户程序：只调四个内置 + 一次 文本.输出，不写任何处理块。
  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  auto* eb_create = b.mk<EventBlockDecl>();
  eb_create->target = b.this_expr();
  eb_create->event_name = "创建完毕";
  std::vector<AstStmt*> cbody;
  cbody.push_back(b.expr_stmt(
      b.call(nullptr, "请求权限", {b.lit_str("android.permission.CAMERA")})));
  cbody.push_back(b.expr_stmt(
      b.call(nullptr, "权限已授予", {b.lit_str("android.permission.CAMERA")})));
  cbody.push_back(b.expr_stmt(b.call(
      nullptr, "应显示权限说明", {b.lit_str("android.permission.CAMERA")})));
  cbody.push_back(b.expr_stmt(b.call(
      nullptr, "注册广播接收器", {b.lit_str("com.example.demo.PING")})));
  cbody.push_back(b.expr_stmt(
      b.call(b.ident("文本"), "输出", {b.lit_str("只调内置")})));
  eb_create->body = b.block(std::move(cbody));
  c->members.push_back(eb_create);
  cu->classes.push_back(c);

  Diagnostics diags;
  BindingTable bindings;
  std::vector<SemaFile> files{{cu_lib, "活动.t"}, {cu, "主.t"}};
  Sema sema(files, b.arena, bindings, diags);
  if (!sema.run()) {
    check(false, "perm_refs_sema", diags.first_error().message);
    return;
  }
  HirBuilder hb(files, sema.symbol_table_mut(),
                sema.generic_instantiations(), bindings, diags, "测试");
  std::unique_ptr<HirModule> hir = hb.build();
  if (hir == nullptr) {
    check(false, "perm_refs_hir", diags.first_error().message);
    return;
  }
  IrBuilder ib(hir.get(), diags);
  std::unique_ptr<IrModule> ir = ib.build();
  if (ir == nullptr) {
    check(false, "perm_refs_ir", diags.first_error().message);
    return;
  }
  check(verifies(*ir), "perm_refs_verify");
  auto has_ref = [&](const std::string& name) {
    for (const std::string& r : ir->binding_refs)
      if (r == name) return true;
    return false;
  };
  check(has_ref("td_request_permission"), "perm_refs_request");
  check(has_ref("td_check_permission"), "perm_refs_check");
  check(has_ref("td_should_show_rationale"), "perm_refs_rationale");
  check(has_ref("td_register_receiver"), "perm_refs_register");
  check(!has_ref("td_print"), "perm_refs_no_td_print");
  check(ir->binding_refs.size() == 4, "perm_refs_size",
        "got " + std::to_string(ir->binding_refs.size()));
}

void test_verify_temp_used_before_def() {
  IrModule m = make_valid_module();
  IrBasicBlock& bb = m.functions[0].blocks[0];
  bb.instructions.clear();
  bb.instructions.push_back(instr(IrOp::Add, temp(1, i32_type()),
                                  {temp(0, i32_type()), const_int(1)}));
  bb.instructions.push_back(instr(IrOp::Return));
  check(!verifies(m), "verify_rejects_use_before_def");
}

void test_verify_temp_defined_twice() {
  IrModule m = make_valid_module();
  IrBasicBlock& bb = m.functions[0].blocks[0];
  bb.instructions.clear();
  bb.instructions.push_back(instr(IrOp::Add, temp(0, i32_type()),
                                  {const_int(1), const_int(2)}));
  bb.instructions.push_back(instr(IrOp::Add, temp(0, i32_type()),
                                  {const_int(3), const_int(4)}));
  bb.instructions.push_back(instr(IrOp::Return));
  check(!verifies(m), "verify_rejects_temp_defined_twice");
}

void test_verify_block_without_terminator() {
  IrModule m = make_valid_module();
  IrBasicBlock& bb = m.functions[0].blocks[0];
  bb.instructions.clear();
  bb.instructions.push_back(instr(IrOp::Add, temp(0, i32_type()),
                                  {const_int(1), const_int(2)}));
  check(!verifies(m), "verify_rejects_no_terminator");
}

void test_verify_unreachable_block() {
  IrModule m = make_valid_module();
  IrBasicBlock bb1;
  bb1.id = 1;
  bb1.instructions.push_back(instr(IrOp::Return));
  m.functions[0].blocks.push_back(bb1);
  check(!verifies(m), "verify_rejects_unreachable_block");
}

void test_verify_call_virt_slot_out_of_range() {
  IrModule m = make_valid_module();
  IrBasicBlock& bb = m.functions[0].blocks[0];
  bb.instructions.clear();
  IrInstruction call = instr(IrOp::CallVirtual, IrValue{},
                             {param(0, class_type("示例.窗口"))});
  call.symbol = "设置大小";
  call.slot = 99;
  IrSignature sig;
  sig.return_type = void_type();
  sig.params = {i32_type(), i32_type()};
  sig.has_this = true;
  sig.this_type = class_type("示例.窗口");
  sig.name = "设置大小";
  call.signature = sig;
  call.has_signature = true;
  bb.instructions.push_back(call);
  bb.instructions.push_back(instr(IrOp::Return));
  check(!verifies(m), "verify_rejects_call_virt_slot");
}

void test_verify_call_binding_unknown() {
  IrModule m = make_valid_module();
  IrBasicBlock& bb = m.functions[0].blocks[0];
  bb.instructions.clear();
  IrInstruction call =
      instr(IrOp::CallBinding, IrValue{}, {const_int(1)});
  call.symbol = "bind999:不存在";
  IrSignature sig;
  sig.return_type = void_type();
  sig.params = {i32_type()};
  sig.name = "不存在";
  call.signature = sig;
  call.has_signature = true;
  bb.instructions.push_back(call);
  bb.instructions.push_back(instr(IrOp::Return));
  check(!verifies(m), "verify_rejects_call_binding_unknown");
}

void test_verify_missing_field() {
  IrModule m = make_valid_module();
  IrBasicBlock& bb = m.functions[0].blocks[0];
  bb.instructions.clear();
  IrInstruction ld = instr(IrOp::LoadField, temp(0, text_type()),
                           {param(0, class_type("示例.窗口"))});
  ld.field_name = "不存在";
  ld.class_name = "示例.窗口";
  bb.instructions.push_back(ld);
  bb.instructions.push_back(instr(IrOp::Return));
  check(!verifies(m), "verify_rejects_missing_field");
}

void test_verify_alloc_unknown_class() {
  IrModule m = make_valid_module();
  IrBasicBlock& bb = m.functions[0].blocks[0];
  bb.instructions.clear();
  IrInstruction al =
      instr(IrOp::Alloc, temp(0, class_type("不存在.类")));
  al.class_name = "不存在.类";
  bb.instructions.push_back(al);
  bb.instructions.push_back(instr(IrOp::Return));
  check(!verifies(m), "verify_rejects_alloc_unknown_class");
}

void test_verify_branch_nonbool() {
  IrModule m = make_valid_module();
  IrBasicBlock& bb = m.functions[0].blocks[0];
  bb.instructions.clear();
  bb.instructions.push_back(instr(IrOp::Branch, IrValue{},
                                  {const_int(1), const_int(0),
                                   const_int(0)}));
  check(!verifies(m), "verify_rejects_branch_nonbool");
}

// --- Java try-catch-finally (stage-3 W2) -----------------------------------

// Exception bindings (same table as the sema/hir tests).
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

void test_java_try_pipeline() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  JavaRefExpr* err_code = java_error_ref(b, "码");
  c->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({java_try(
          b,
          b.block({java_throw(b, java_new(b, "IOException"))}),
          {catch_clause(b, {"IOException"}, "e",
                        b.block({java_expr_stmt(b, err_code)}))},
          b.block({}))})));
  cu->classes.push_back(c);
  BindingTable bindings = make_exception_bindings();
  Diagnostics diags;
  std::vector<SemaFile> files{{cu, "主.t"}};
  Sema sema(files, b.arena, bindings, diags);
  if (!sema.run()) {
    check(false, "java_try_pipeline_sema", diags.first_error().message);
    return;
  }
  HirBuilder hb(files, sema.symbol_table_mut(),
                sema.generic_instantiations(), bindings, diags, "测试");
  std::unique_ptr<HirModule> hir = hb.build();
  if (hir == nullptr) {
    check(false, "java_try_pipeline_hir", diags.first_error().message);
    return;
  }
  IrBuilder ib(hir.get(), diags);
  std::unique_ptr<IrModule> ir = ib.build();
  if (ir == nullptr) {
    check(false, "java_try_pipeline_ir", diags.first_error().message);
    return;
  }
  check(verifies(*ir), "java_try_pipeline_verify");
  if (!verifies(*ir)) {
    Diagnostics d2;
    verify_ir(*ir, d2);
    std::string detail;
    for (const Diagnostic& d : d2.all())
      detail += d.code + ": " + d.message + " | ";
    check(false, "java_try_pipeline_verify_detail", detail);
  }
  check_golden("java_try", print_ir(*ir));
}

// --- anonymous class / lambda / lifecycle (stage-3 W3) ---------------------
// Builders and bindings copied from the sema/hir W3 tests (same table);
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
                 uint16_t flags = 0x0021,
                 std::vector<ParsedField> fields = {}) {
    ParsedClass pc;
    pc.binary_name = name;
    pc.super_name = super;
    pc.access_flags = flags;
    pc.major = 52;
    pc.methods = std::move(methods);
    pc.fields = std::move(fields);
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
  auto field = [&](const std::string& name, const std::string& desc,
                   uint16_t flags = 0x0001) {
    ParsedField f;
    f.name = name;
    f.descriptor = desc;
    f.access_flags = flags;
    std::string err;
    if (!ParseFieldDescriptor(desc, &f.type, &err)) {
      std::cerr << "bad test field descriptor " << desc << "\n";
      std::abort();
    }
    return f;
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
  add("android/webkit/WebView", "java/lang/Object",
      {meth("addJavascriptInterface",
            "(Ljava/lang/Object;Ljava/lang/String;)V"),
       meth("loadUrl", "(Ljava/lang/String;)V")});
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
  // D-INT-94 追加（须在表尾：binding_id 是类表序号，前插会改写
  // 既有黄金文件的 bind<N>）。WindowInsets/Insets 是 webview-demo
  // 的 insets 监听器所用类型。
  add("android/graphics/Insets", "java/lang/Object",
      {meth("of", "(IIII)Landroid/graphics/Insets;", 0x0009)}, 0x0031,
      {field("top", "I", 0x0011)});
  add("android/view/WindowInsets$Type", "java/lang/Object",
      {meth("statusBars", "()I", 0x0009),
       meth("captionBar", "()I", 0x0009)},
      0x0031);
  add("android/view/WindowInsets", "java/lang/Object",
      {meth("getInsets", "(I)Landroid/graphics/Insets;")});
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

BinaryExpr* java_binary(Builder& b, BinaryOp op, AstExpr* lhs, AstExpr* rhs) {
  auto* e = b.mk<BinaryExpr>();
  e->op = op;
  e->lhs = lhs;
  e->rhs = rhs;
  return e;
}

// D-INT-94：点号类名链作接收者的静态方法调用
//（`android.view.WindowInsets.Type.statusBars()`）。
AstExpr* java_dotted_class(Builder& b, const std::string& dotted) {
  AstExpr* cur = nullptr;
  size_t start = 0;
  while (true) {
    size_t dot = dotted.find('.', start);
    std::string seg = dotted.substr(
        start, dot == std::string::npos ? std::string::npos : dot - start);
    if (cur == nullptr) {
      cur = b.ident(seg);
    } else {
      cur = b.field(cur, seg);
    }
    if (dot == std::string::npos) break;
    start = dot + 1;
  }
  return cur;
}

CallExpr* java_static_call(Builder& b, const std::string& dotted_class,
                           const std::string& method,
                           std::vector<AstExpr*> args = {}) {
  auto* call = b.mk<CallExpr>();
  call->callee = b.field(java_dotted_class(b, dotted_class), method);
  call->args = std::move(args);
  return call;
}

JavaIfStmt* java_if(Builder& b, AstExpr* cond, BlockStmt* then_block) {
  auto* s = b.mk<JavaIfStmt>();
  s->cond = cond;
  s->then_block = then_block;
  return s;
}

// 第 3 段 W11：手写 B 形态 CodeStmt（与 hir 套件 code_stmt_chained_call
// 同形；见该处注释）。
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

// stdlib 活动.t 形态（同 sema/hir W3 测试）。
// W5/W6 共享夹具：与 tests/sema/test_sema.cpp 的 permission_lib_unit
// 同形——stdlib 活动.t 的 18 个 @虚拟事件（声明顺序即事件号 1..18，
// 设计 §7.1）+ 六个占位方法；Intent 替身见 sema 夹具注释。
AstCompilationUnit* permission_lib_unit(Builder& b) {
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
  auto perm_method = [&](const std::string& name) {
    MethodDecl* m = b.method(
        name,
        params_of(b.param(
            (name == "注册广播接收器" || name == "注销广播接收器")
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

// Full pipeline Sema -> HIR -> IR (+ verify). Returns the IR dump.
struct IrPipeline {
  bool ok = false;
  bool verified = false;
  std::string dump;
  std::string detail;
  std::unique_ptr<IrModule> module;
};

IrPipeline run_ir_pipeline(Builder& b, std::vector<SemaFile> files,
                           const BindingTable& bindings) {
  IrPipeline r;
  Diagnostics diags;
  Sema sema(files, b.arena, bindings, diags);
  if (!sema.run()) {
    r.detail = "sema: " + diags.first_error().message;
    return r;
  }
  HirBuilder hb(files, sema.symbol_table_mut(),
                sema.generic_instantiations(), bindings, diags, "测试");
  std::unique_ptr<HirModule> hir = hb.build();
  if (hir == nullptr) {
    r.detail = "hir: " + diags.first_error().message;
    return r;
  }
  IrBuilder ib(hir.get(), diags);
  std::unique_ptr<IrModule> ir = ib.build();
  if (ir == nullptr) {
    r.detail = "ir: " + diags.first_error().message;
    return r;
  }
  Diagnostics d2;
  // D-INT-94：与驱动一致（driver.cpp:471），把绑定表传给 verify_ir，
  // 否则绑定类字段（如 Insets.top）的回退查表无表可查。
  r.verified = verify_ir(*ir, d2, &bindings);
  if (!r.verified) {
    for (const Diagnostic& d : d2.all())
      r.detail += d.code + ": " + d.message + " | ";
  }
  r.dump = print_ir(*ir);
  r.module = std::move(ir);
  r.ok = true;
  return r;
}

void test_java_anon_runnable_ir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  JavaNewExpr* nw = java_anon_new(
      b, "Runnable",
      {java_anon_method(b, "run", {}, b.block({}))});
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block({java_expr_stmt(b, nw)})));
  cu->classes.push_back(c);
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok, "java_anon_runnable_ir", r.detail);
  if (r.ok) {
    check(r.verified, "java_anon_runnable_ir_verify", r.detail);
    check_golden("java_anon_runnable", r.dump);
  }
}

void test_java_anon_two_method_ir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P3-3 拓宽：TwoMethod 双方法匿名类应进 IR 为一个合成类含 2 个方法；
  // 黄金文件核对 IR 层方法表与 DEX 侧循环处理。
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  JavaNewExpr* nw = java_anon_new(
      b, "TwoMethod",
      {java_anon_method(b, "a", {}, b.block({})),
       java_anon_method(b, "b", {}, b.block({}))});
  c->members.push_back(
      b.method("创建完毕", {}, nullptr, b.block({java_expr_stmt(b, nw)})));
  cu->classes.push_back(c);
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok, "java_anon_two_method_ir", r.detail);
  if (r.ok) {
    check(r.verified, "java_anon_two_method_ir_verify", r.detail);
    check_golden("java_anon_two_method", r.dump);
  }
}

void test_java_anon_onclick_ir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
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
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok, "java_anon_onclick_ir", r.detail);
  if (r.ok) {
    check(r.verified, "java_anon_onclick_ir_verify", r.detail);
    check_golden("java_anon_onclick", r.dump);
  }
}

void test_java_lambda_ir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({java_var_decl(b, "Runnable", "r",
                             java_lambda_block(b, {}, b.block({}))),
               java_var_decl(b, "IntSupplier", "s",
                             java_lambda_expr(b, {}, b.lit(42))),
               java_var_decl(b, "View", "view"),
               java_expr_stmt(b, b.call(b.ident("view"), "setOnClickListener",
                                        {java_lambda_block(
                                            b, {lambda_param(b, "v", "View")},
                                            b.block({java_expr_stmt(
                                                b, b.ident("v"))}))}))})));
  cu->classes.push_back(c);
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok, "java_lambda_ir", r.detail);
  if (r.ok) {
    check(r.verified, "java_lambda_ir_verify", r.detail);
    check_golden("java_lambda", r.dump);
  }
}

void test_java_lifecycle_ir() {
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
  c->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({java_lifecycle(
          b, "onCreate", {b.param("savedInstanceState", b.tref("Bundle"))},
          b.block({java_expr_stmt(
                       b, b.call(b.ident("super"), "onCreate",
                                 {b.ident("savedInstanceState")})),
                   java_expr_stmt(b, java_ref_name(b, "标题"))}))})));
  cu->classes.push_back(c);
  IrPipeline r =
      run_ir_pipeline(b, {{cu_lib, "活动.t"}, {cu, "主.t"}}, bindings);
  check(r.ok, "java_lifecycle_ir", r.detail);
  if (r.ok) {
    check(r.verified, "java_lifecycle_ir_verify", r.detail);
    check_golden("java_lifecycle", r.dump);
  }
}

// --- try-region verifier mutations (stage-3 W2) ----------------------------

// bb0 Jump bb1, bb1 Jump bb2, bb2 Return, bb3 MoveException + Return.
// bb3 is only reachable as a try handler (a root for the verifier).
IrModule make_try_module() {
  IrModule m;
  m.module_name = "测试";
  m.files.push_back("主.t");
  IrFunction fn;
  fn.qualified_name = "示例.窗口.方法";
  fn.class_name = "示例.窗口";
  fn.signature.return_type = void_type();
  fn.signature.has_this = true;
  fn.signature.this_type = class_type("示例.窗口");
  IrParam this_p{"本对象", class_type("示例.窗口"), 0};
  fn.params = {this_p};
  auto jump_to = [](uint32_t target) {
    IrInstruction in;
    in.op = IrOp::Jump;
    IrValue v;
    v.kind = IrValue::Kind::ConstInt;
    v.type = i32_type();
    v.int_value = target;
    in.operands = {v};
    return in;
  };
  IrBasicBlock bb0;
  bb0.id = 0;
  bb0.instructions.push_back(jump_to(1));
  IrBasicBlock bb1;
  bb1.id = 1;
  bb1.instructions.push_back(jump_to(2));
  IrBasicBlock bb2;
  bb2.id = 2;
  bb2.instructions.push_back(instr(IrOp::Return));
  IrBasicBlock bb3;
  bb3.id = 3;
  bb3.instructions.push_back(instr(
      IrOp::MoveException, temp(0, class_type("java/lang/Throwable"))));
  bb3.instructions.push_back(instr(IrOp::Return));
  fn.blocks = {bb0, bb1, bb2, bb3};
  m.functions.push_back(fn);
  return m;
}

IrTryRegion try_region(uint32_t start, uint32_t end,
                       std::vector<IrTryHandler> handlers) {
  IrTryRegion r;
  r.start_bb = start;
  r.end_bb = end;
  r.handlers = std::move(handlers);
  return r;
}

void test_verify_try_valid() {
  IrModule m = make_try_module();
  m.functions[0].tries.push_back(try_region(
      0, 2, {{"Ljava/io/IOException;", 3}}));
  check(verifies(m), "verify_accepts_try_region");
}

void test_verify_try_nested_contained() {
  IrModule m = make_try_module();
  m.functions[0].tries.push_back(
      try_region(0, 2, {{"Ljava/io/IOException;", 3}}));
  m.functions[0].tries.push_back(
      try_region(1, 2, {{"Ljava/lang/Exception;", 3}}));
  check(verifies(m), "verify_accepts_nested_try_regions");
}

void test_verify_try_partial_overlap() {
  IrModule m = make_try_module();
  m.functions[0].tries.push_back(
      try_region(0, 2, {{"Ljava/io/IOException;", 3}}));
  m.functions[0].tries.push_back(
      try_region(1, 3, {{"Ljava/lang/Exception;", 3}}));
  check(!verifies(m), "verify_rejects_try_partial_overlap");
}

void test_verify_try_no_handlers() {
  IrModule m = make_try_module();
  m.functions[0].tries.push_back(try_region(0, 2, {}));
  check(!verifies(m), "verify_rejects_try_without_handlers");
}

void test_verify_try_bad_range() {
  IrModule m = make_try_module();
  m.functions[0].tries.push_back(
      try_region(2, 1, {{"Ljava/io/IOException;", 3}}));
  check(!verifies(m), "verify_rejects_try_bad_range");
}

void test_verify_try_handler_missing_move_exception() {
  IrModule m = make_try_module();
  // Handler block without a leading MoveException.
  m.functions[0].blocks[3].instructions.erase(
      m.functions[0].blocks[3].instructions.begin());
  m.functions[0].tries.push_back(
      try_region(0, 2, {{"Ljava/io/IOException;", 3}}));
  check(!verifies(m), "verify_rejects_handler_without_move_exception");
}

void test_verify_try_move_exception_outside_handler() {
  IrModule m = make_try_module();
  m.functions[0].blocks[0].instructions.insert(
      m.functions[0].blocks[0].instructions.begin(),
      instr(IrOp::MoveException, temp(1, class_type("java/lang/Throwable"))));
  m.functions[0].tries.push_back(
      try_region(0, 2, {{"Ljava/io/IOException;", 3}}));
  check(!verifies(m), "verify_rejects_move_exception_outside_handler");
}

void test_verify_try_catch_all_not_last() {
  IrModule m = make_try_module();
  m.functions[0].tries.push_back(try_region(
      0, 2, {{"", 3}, {"Ljava/io/IOException;", 3}}));
  check(!verifies(m), "verify_rejects_catch_all_not_last");
}

void test_verify_try_missing_handler_block() {
  IrModule m = make_try_module();
  m.functions[0].tries.push_back(
      try_region(0, 2, {{"Ljava/io/IOException;", 99}}));
  check(!verifies(m), "verify_rejects_try_missing_handler_block");
}

void test_verify_try_throw_needs_ref() {
  IrModule m = make_try_module();
  IrBasicBlock& bb = m.functions[0].blocks[0];
  bb.instructions.clear();
  bb.instructions.push_back(
      instr(IrOp::Throw, IrValue{}, {const_int(1)}));
  m.functions[0].tries.push_back(
      try_region(0, 2, {{"Ljava/io/IOException;", 3}}));
  check(!verifies(m), "verify_rejects_throw_non_reference");
}

void test_verify_return_type_mismatch() {
  IrModule m = make_valid_module();
  IrBasicBlock& bb = m.functions[0].blocks[0];
  bb.instructions.clear();
  bb.instructions.push_back(instr(IrOp::Return, IrValue{}, {const_int(1)}));
  check(!verifies(m), "verify_rejects_return_type_mismatch");
}

void test_verify_bad_file_id() {
  IrModule m = make_valid_module();
  IrBasicBlock& bb = m.functions[0].blocks[0];
  bb.instructions[0].range.begin.file = 7;  // only file 0 exists
  check(!verifies(m), "verify_rejects_bad_file_id");
}

// 第 3 段 W5：@JavascriptInterface 的方法在 IR 打印里带 [JS 接口]
// 标记；未标注的方法不带（标记恰出现一次）。
void test_js_interface_ir_marker() {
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
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  bool ok = r.ok && r.dump.find("func 示例.桥接.JsBridge.问候(") !=
                        std::string::npos &&
            r.dump.find("[JS 接口]") != std::string::npos;
  size_t count = 0, pos = 0;
  while ((pos = r.dump.find("[JS 接口]", pos)) != std::string::npos) {
    ++count;
    pos += 8;
  }
  check(ok && count == 1, "js_interface_ir_marker", r.detail);
}

// 第 3 段 W6：每个 @JavascriptInterface 方法合成一个 JS 跳板原生函数
// （__td_js_trampoline_<方法>）：JNI 参数 (env, clazz, handle, ...)；
// Text 参数经 td_js_arg_string 转换、Text 返回值经 td_js_result_string
// 转换，其余类型直通；跳板须通过 ir_verify（Call 签名按实际操作数
// 类型现拼，handle 作 i64 接收者）；未标注的方法不合成跳板。
void test_js_trampoline_synthesis() {
  Builder b;
  BindingTable bindings;
  AstCompilationUnit* cu = b.unit("示例.桥接");
  ClassDecl* c = b.klass("JsBridge");
  // 问候(内容: 文本): 文本 -- Text 双向转换。
  std::vector<AstStmt*> greet_body;
  greet_body.push_back(b.ret(b.ident("内容")));
  MethodDecl* greet = b.method(
      "问候", params_of(b.param("内容", b.tref("文本"))), b.tref("文本"),
      b.block(std::move(greet_body)));
  greet->annotations.push_back(b.annotation("JavascriptInterface"));
  c->members.push_back(greet);
  // 加法(甲: 整数, 乙: 整数): 整数 -- 直通，无转换。
  std::vector<AstStmt*> add_body;
  add_body.push_back(b.ret(b.lit(42)));
  MethodDecl* add = b.method(
      "加法",
      params_of(b.param("甲", b.tref("整数")),
                b.param("乙", b.tref("整数"))),
      b.tref("整数"), b.block(std::move(add_body)));
  add->annotations.push_back(b.annotation("JavascriptInterface"));
  c->members.push_back(add);
  c->members.push_back(b.method("内部", {}, nullptr, b.block({})));
  cu->classes.push_back(c);
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok && r.verified, "js_trampoline_pipeline_ok", r.detail);
  if (!r.ok || r.module == nullptr) return;

  auto find_fn = [&](const std::string& qn) -> const IrFunction* {
    for (const IrFunction& fn : r.module->functions)
      if (fn.qualified_name == qn) return &fn;
    return nullptr;
  };
  const IrFunction* greet_tramp = find_fn(
      "示例.桥接.JsBridge.__td_js_trampoline_问候");
  const IrFunction* add_tramp =
      find_fn("示例.桥接.JsBridge.__td_js_trampoline_加法");
  check(greet_tramp != nullptr, "js_trampoline_greet_exists");
  check(add_tramp != nullptr, "js_trampoline_add_exists");
  check(find_fn("示例.桥接.JsBridge.__td_js_trampoline_内部") == nullptr,
        "js_trampoline_none_for_plain");
  if (greet_tramp == nullptr || add_tramp == nullptr) return;

  // JNI 描述符：句柄 J + 结绳参数描述符；返回值同理。
  check(greet_tramp->is_js_trampoline, "js_trampoline_greet_flag");
  check(greet_tramp->js_method_name == "问候", "js_trampoline_greet_name");
  check(greet_tramp->js_jni_signature ==
            "(JLjava/lang/String;)Ljava/lang/String;",
        "js_trampoline_greet_jni_sig",
        greet_tramp->js_jni_signature);
  check(add_tramp->js_jni_signature == "(JII)I",
        "js_trampoline_add_jni_sig", add_tramp->js_jni_signature);

  // 跳板签名：(env:Ptr, clazz:Ptr, handle:I64, 映射参数...)；
  // Text 参数/返回值在跳板侧是 Ptr（jstring）。
  auto check_sig = [&](const IrFunction* fn,
                       const std::vector<IrTypeKind>& param_kinds,
                       IrTypeKind ret_kind, const char* label) {
    bool ok = fn->signature.params.size() == param_kinds.size() &&
              fn->signature.return_type.kind == ret_kind &&
              fn->params.size() == param_kinds.size() &&
              !fn->signature.has_this;
    for (size_t i = 0; ok && i < param_kinds.size(); ++i)
      ok = fn->signature.params[i].kind == param_kinds[i] &&
           fn->params[i].type.kind == param_kinds[i] &&
           fn->params[i].slot == i;
    check(ok, label);
  };
  check_sig(greet_tramp,
            {IrTypeKind::Ptr, IrTypeKind::Ptr, IrTypeKind::I64,
             IrTypeKind::Ptr},
            IrTypeKind::Ptr, "js_trampoline_greet_sig");
  check_sig(add_tramp,
            {IrTypeKind::Ptr, IrTypeKind::Ptr, IrTypeKind::I64,
             IrTypeKind::I32, IrTypeKind::I32},
            IrTypeKind::I32, "js_trampoline_add_sig");

  // 跳板体：单块；问候：4 存参 + 3 取参 + arg 转换 + Tie 调用 +
  // result 转换 + 返回；加法：5 存参 + 4 取参 + Tie 调用 + 返回，
  // 无转换调用。
  auto count_op = [&](const IrFunction* fn, IrOp op,
                      const std::string& symbol = "") {
    int n = 0;
    for (const IrBasicBlock& bb : fn->blocks)
      for (const IrInstruction& in : bb.instructions)
        if (in.op == op && (symbol.empty() || in.symbol == symbol)) ++n;
    return n;
  };
  auto find_call = [&](const IrFunction* fn, IrOp op,
                       const std::string& symbol) -> const IrInstruction* {
    for (const IrBasicBlock& bb : fn->blocks)
      for (const IrInstruction& in : bb.instructions)
        if (in.op == op && in.symbol == symbol) return &in;
    return nullptr;
  };
  check(greet_tramp->blocks.size() == 1, "js_trampoline_greet_one_block");
  check(count_op(greet_tramp, IrOp::StoreLocal) == 4,
        "js_trampoline_greet_stores");
  check(count_op(greet_tramp, IrOp::LoadLocal) == 3,
        "js_trampoline_greet_loads");
  check(count_op(greet_tramp, IrOp::CallNative, "td_js_arg_string") == 1,
        "js_trampoline_greet_arg_conv");
  check(count_op(greet_tramp, IrOp::CallNative, "td_js_result_string") ==
            1,
        "js_trampoline_greet_result_conv");
  check(add_tramp->blocks.size() == 1, "js_trampoline_add_one_block");
  check(count_op(add_tramp, IrOp::StoreLocal) == 5,
        "js_trampoline_add_stores");
  check(count_op(add_tramp, IrOp::LoadLocal) == 4,
        "js_trampoline_add_loads");
  check(count_op(add_tramp, IrOp::CallNative) == 0,
        "js_trampoline_add_no_conv");
  const IrInstruction* greet_call =
      find_call(greet_tramp, IrOp::Call, "示例.桥接.JsBridge.问候");
  check(greet_call != nullptr, "js_trampoline_greet_tie_call");
  if (greet_call != nullptr) {
    check(greet_call->operands.size() == 2 &&
              greet_call->operands[0].type.kind == IrTypeKind::I64 &&
              greet_call->operands[1].type.kind == IrTypeKind::Text &&
              greet_call->signature.params.size() == 2 &&
              greet_call->signature.return_type.kind == IrTypeKind::Text,
          "js_trampoline_greet_call_shape");
  }
  const IrInstruction* add_call =
      find_call(add_tramp, IrOp::Call, "示例.桥接.JsBridge.加法");
  check(add_call != nullptr, "js_trampoline_add_tie_call");
  if (add_call != nullptr) {
    check(add_call->operands.size() == 3 &&
              add_call->operands[0].type.kind == IrTypeKind::I64 &&
              add_call->signature.params.size() == 3 &&
              add_call->signature.return_type.kind == IrTypeKind::I32,
          "js_trampoline_add_call_shape");
  }
  // 打印标记：每跳板一行，含方法名与 JNI 描述符；未标注的方法无行。
  size_t greet_marks = 0, add_marks = 0, pos = 0;
  const std::string gm =
      "[JS 跳板 问候 (JLjava/lang/String;)Ljava/lang/String;]";
  const std::string am = "[JS 跳板 加法 (JII)I]";
  while ((pos = r.dump.find(gm, pos)) != std::string::npos) {
    ++greet_marks;
    pos += gm.size();
  }
  pos = 0;
  while ((pos = r.dump.find(am, pos)) != std::string::npos) {
    ++add_marks;
    pos += am.size();
  }
  check(greet_marks == 1 && add_marks == 1, "js_trampoline_dump_marks");
  check(r.dump.find("__td_js_trampoline_内部") == std::string::npos,
        "js_trampoline_dump_no_plain");
}

// 第 3 段 W6：WebView.addJavascriptInterface(桥对象, 名字) 在绑定调用
// 处拦截：Tie JS 桥对象（其类含 @JavascriptInterface 方法）的实参被
// td_js_interface_wrap(句柄, 类简名) 替换；普通 Java 对象直通。
void test_js_wrap_interception() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  AstCompilationUnit* cu = b.unit("示例.桥接");
  ClassDecl* bridge = b.klass("JsBridge");
  std::vector<AstStmt*> greet_body;
  greet_body.push_back(b.ret(b.ident("内容")));
  MethodDecl* greet = b.method(
      "问候", params_of(b.param("内容", b.tref("文本"))), b.tref("文本"),
      b.block(std::move(greet_body)));
  greet->annotations.push_back(b.annotation("JavascriptInterface"));
  bridge->members.push_back(greet);
  cu->classes.push_back(bridge);
  ClassDecl* window = b.klass("主窗口");
  // 安装桥接(桥: JsBridge)：先以桥对象调，再以一个普通 Java 对象调
  // 同一方法。包装串取类简名 "JsBridge"，而非 JS 名 "bridge"。注意：
  // Java 语句（JavaExprStmt）在原生方法内抽为 $code 合成方法（W4），
  // 所以包装发生在 HIR 抽取处（见 hir_builder.cpp extract_code_block）：
  // $code 方法的桥参数改型为 Object，调用点实参为包装调用；普通
  // 结绳调用语句调不到绑定 Java 方法（sema TD-F-301）。
  window->members.push_back(b.method(
      "安装桥接", params_of(b.param("桥", b.tref("JsBridge"))), nullptr,
      b.block({java_var_decl(b, "WebView", "webview"),
               java_var_decl(b, "Object", "plain"),
               java_expr_stmt(
                   b, b.call(b.ident("webview"), "addJavascriptInterface",
                             {b.ident("桥"), b.lit_str("bridge")})),
               java_expr_stmt(
                   b, b.call(b.ident("webview"), "addJavascriptInterface",
                             {b.ident("plain"), b.lit_str("plain")}))})));
  cu->classes.push_back(window);
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok && r.verified, "js_wrap_pipeline_ok", r.detail);
  if (!r.ok || r.module == nullptr) return;
  const IrFunction* installer = nullptr;
  for (const IrFunction& fn : r.module->functions)
    if (fn.qualified_name == "示例.桥接.主窗口.安装桥接") installer = &fn;
  check(installer != nullptr, "js_wrap_installer_exists");
  if (installer == nullptr) return;
  // 原生方法内：恰一次包装调用；其串实参是类简名 "JsBridge"。
  // 整个方法体块（含两条 Java 语句）抽为一个 $code 方法，所以
  // 原生方法内只有一次 CallCode（一次调用，桥实参为包装结果）；
  // 绑定调用在 $code 方法体内。
  const IrInstruction* wrap = nullptr;
  int wrap_count = 0;
  std::vector<const IrInstruction*> code_calls;
  int binding_in_installer = 0;
  for (const IrBasicBlock& bb : installer->blocks)
    for (const IrInstruction& in : bb.instructions) {
      if (in.op == IrOp::CallBuiltin &&
          in.symbol == "td_js_interface_wrap") {
        ++wrap_count;
        wrap = &in;
      }
      if (in.op == IrOp::CallCode) code_calls.push_back(&in);
      if (in.op == IrOp::CallBinding) ++binding_in_installer;
    }
  check(wrap_count == 1, "js_wrap_once");
  check(code_calls.size() == 1, "js_wrap_one_code_call");
  check(binding_in_installer == 0, "js_wrap_no_binding_in_installer");
  if (wrap == nullptr || code_calls.size() != 1) return;
  // 包装实参：[桥句柄, "JsBridge" 串]；串经 td_string_from_utf8
  // 取自模块串表。包装结果为 Class java.lang.Object（非 Object
  // 种——见 hir_builder.cpp 抽取处的注释）。
  check(wrap->operands.size() == 2 &&
            wrap->operands[0].type.kind == IrTypeKind::Class &&
            wrap->operands[0].type.qualified_name ==
                "示例.桥接.JsBridge" &&
            wrap->operands[1].type.kind == IrTypeKind::Text,
        "js_wrap_operands");
  check(wrap->result.has_value() &&
            wrap->result.type.kind == IrTypeKind::Class &&
            wrap->result.type.qualified_name == "java.lang.Object",
        "js_wrap_result_object_class");
  const IrInstruction* str_call = nullptr;
  for (const IrBasicBlock& bb : installer->blocks)
    for (const IrInstruction& in : bb.instructions)
      if (in.op == IrOp::CallNative &&
          in.symbol == "td_string_from_utf8" && in.result.has_value() &&
          in.result.id == wrap->operands[1].id)
        str_call = &in;
  check(str_call != nullptr, "js_wrap_string_call");
  if (str_call != nullptr) {
    check(str_call->operands.size() == 1 &&
              str_call->operands[0].kind == IrValue::Kind::ConstInt &&
              str_call->operands[0].int_value >= 0 &&
              static_cast<size_t>(str_call->operands[0].int_value) <
                  r.module->string_table.size() &&
              r.module->string_table[static_cast<size_t>(
                  str_call->operands[0].int_value)] == "JsBridge",
          "js_wrap_string_is_class_name");
  }
  // CallCode 的唯一实参是包装结果；其签名槽位为 Class
  // java.lang.Object（桥参数在 HIR 抽取时已改型）。
  const IrInstruction* code_call = code_calls[0];
  check(code_call->operands.size() == 1 &&
            code_call->operands[0].kind == IrValue::Kind::Temp &&
            wrap->result.has_value() &&
            code_call->operands[0].id == wrap->result.id,
        "js_wrap_code_call_uses_wrap");
  check(code_call->signature.params.size() == 1 &&
            code_call->signature.params[0].kind == IrTypeKind::Class &&
            code_call->signature.params[0].qualified_name ==
                "java.lang.Object",
        "js_wrap_code_call_sig_object_class");
  // $code 合成方法：只有一个参数（桥，改型为 Class
  // java.lang.Object）；webview 与 plain 是 $code 方法内的局部量，
  // 不是参数。体内两次绑定调用的实参 1 均为 Class
  // java.lang.Object（桥参数读 / plain 局部量读）；实参 2 为 DEX
  // 串字面量（Class java.lang.String，W6 校验器接受为 Text）。
  const IrFunction* code0 = nullptr;
  for (const IrCodeHolder& holder : r.module->code_holders)
    for (const IrFunction& fn : holder.methods)
      if (fn.qualified_name == "示例.桥接.主窗口$Code.$code$0") code0 = &fn;
  check(code0 != nullptr, "js_wrap_code0_exists");
  if (code0 != nullptr) {
    check(code0->signature.params.size() == 1 &&
              code0->signature.params[0].kind == IrTypeKind::Class &&
              code0->signature.params[0].qualified_name ==
                  "java.lang.Object",
          "js_wrap_code0_params_object_class");
    std::vector<const IrInstruction*> binds;
    for (const IrBasicBlock& bb : code0->blocks)
      for (const IrInstruction& in : bb.instructions)
        if (in.op == IrOp::CallBinding) binds.push_back(&in);
    check(binds.size() == 2, "js_wrap_code0_two_bindings");
    if (binds.size() == 2) {
      for (size_t i = 0; i < binds.size(); ++i) {
        check(binds[i]->operands.size() == 3 &&
                  binds[i]->operands[1].type.kind == IrTypeKind::Class &&
                  binds[i]->operands[1].type.qualified_name ==
                      "java.lang.Object",
              "js_wrap_code0_binding_operand_object_class");
        check(binds[i]->operands[2].kind == IrValue::Kind::StringLit &&
                  binds[i]->operands[2].type.kind == IrTypeKind::Class &&
                  binds[i]->operands[2].type.qualified_name ==
                      "java.lang.String",
              "js_wrap_code0_binding_operand_string_class");
        check(binds[i]->signature.params.size() == 3 &&
                  binds[i]->signature.params[1].kind ==
                      IrTypeKind::Class &&
                  binds[i]->signature.params[1].qualified_name ==
                      "java.lang.Object",
              "js_wrap_code0_binding_sig_object_class");
      }
    }
  }
  // $code 方法的 DEX 描述符为真实的 (Ljava/lang/Object;)V。
  check(r.dump.find("(Ljava/lang/Object;)V") != std::string::npos,
        "js_wrap_code_descriptor_real_object");
  size_t wrap_marks = 0;
  size_t pos = 0;
  while ((pos = r.dump.find("td_js_interface_wrap", pos)) !=
         std::string::npos) {
    ++wrap_marks;
    pos += 20;
  }
  check(wrap_marks == 1, "js_wrap_dump_once");
}

// 第 3 段 W6：同一拦截在 DEX 方法（生命周期覆写）内无形态，须报
// TD-I-102（§4.3 已记录的边界）。
void test_js_wrap_dex_boundary() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  AstCompilationUnit* cu_lib = permission_lib_unit(b);
  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* bridge = b.klass("JsBridge");
  std::vector<AstStmt*> greet_body;
  greet_body.push_back(b.ret(b.ident("内容")));
  MethodDecl* greet = b.method(
      "问候", params_of(b.param("内容", b.tref("文本"))), b.tref("文本"),
      b.block(std::move(greet_body)));
  greet->annotations.push_back(b.annotation("JavascriptInterface"));
  bridge->members.push_back(greet);
  cu->classes.push_back(bridge);
  ClassDecl* window = b.klass("主窗口");
  window->base = b.tref("活动");
  VarDecl* bridge_field = b.var_decl("桥", b.tref("JsBridge"));
  bridge_field->is_field = true;
  window->members.push_back(bridge_field);
  window->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({java_lifecycle(
          b, "onCreate", {b.param("savedInstanceState", b.tref("Bundle"))},
          b.block({java_var_decl(b, "WebView", "webview"),
                   java_expr_stmt(
                       b, b.call(b.ident("webview"),
                                 "addJavascriptInterface",
                                 {java_ref_name(b, "桥"),
                                  b.lit_str("bridge")}))}))})));
  cu->classes.push_back(window);
  IrPipeline r =
      run_ir_pipeline(b, {{cu_lib, "活动.t"}, {cu, "主.t"}}, bindings);
  check(!r.ok && r.detail.find("无 DEX 形态") != std::string::npos,
        "js_wrap_dex_boundary", r.detail);
}

// --- 第 3 段 W11：W10 Cast/Belongs + CheckCast、@code 限制（IR 层）--------
// run_ir_pipeline 在校验失败时仍置 r.ok=true——TD-I-103 类用例断言
// !r.verified 且 r.detail 含码；构建期失败（TD-I-102）断言 !r.ok。

bool contains(const std::string& hay, const std::string& needle) {
  return hay.find(needle) != std::string::npos;
}

AstCompilationUnit* ir_code_unit(Builder& b,
                                 std::vector<AstStmt*> java_stmts) {
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(b.method("创建完毕", {}, nullptr,
                                b.block(std::move(java_stmts))));
  cu->classes.push_back(c);
  return cu;
}

// D-INT-56: $code call inside an Activity method: the Receiver
// argument (Local 本对象) must lower to a CallBuiltin
// td_activity_jobject, not to a LoadLocal of the native `this` (a
// Tiecode struct pointer, not a Java object -- feeding it to a
// framework constructor as Context segfaults, tts-demo). Negative
// control: the same call in a non-activity class keeps the LoadLocal
// (substituting the Activity there would be a type error).
void test_code_call_activity_receiver() {
  TypeInterner interner;
  const Type* activity_type =
      interner.class_type("示例.语音演示.语音演示");
  const Type* void_type = interner.void_type();
  auto build_module = [&](const std::string& base_name) {
    auto hir = std::make_unique<HirModule>();
    hir->module_name = "测试";
    hir->files = {"主.t"};
    auto cls = std::make_unique<HirClass>();
    cls->qualified_name = "示例.语音演示.语音演示";
    cls->base_name = base_name;
    auto fn = std::make_unique<HirFunction>();
    fn->qualified_name = "示例.语音演示.语音演示.创建完毕";
    fn->class_name = "示例.语音演示.语音演示";
    fn->signature.name = "创建完毕";
    fn->signature.qualified_name = fn->qualified_name;
    fn->signature.has_this = true;
    fn->signature.this_type = activity_type;
    fn->signature.return_type = void_type;
    fn->param_names = {"本对象"};
    auto call = std::make_unique<HirStmt>();
    call->kind = HirStmt::Kind::CodeMethodCall;
    auto data = std::make_unique<HirStmt::CodeMethodCallData>();
    data->holder_name = "示例.语音演示.语音演示$Code";
    data->method_name = "$code$0";
    data->signature.name = "$code$0";
    data->signature.qualified_name =
        "示例.语音演示.语音演示$Code.$code$0";
    data->signature.is_static = true;
    data->signature.return_type = void_type;
    ParamSig recv;
    recv.name = "接收者";
    recv.type = activity_type;
    data->signature.params.push_back(recv);
    auto arg = std::make_unique<HirExpr>();
    arg->kind = HirExpr::Kind::Local;
    arg->name = "本对象";
    arg->type = activity_type;
    data->args.push_back(std::move(arg));
    call->code_method_call = std::move(data);
    fn->body.push_back(std::move(call));
    cls->methods.push_back(std::move(fn));
    hir->classes.push_back(std::move(cls));
    return hir;
  };
  auto find_code_call = [](const IrModule& ir) {
    for (const IrFunction& fn : ir.functions)
      for (const IrBasicBlock& bb : fn.blocks)
        for (const IrInstruction& in : bb.instructions)
          if (in.op == IrOp::CallCode) return &in;
    return static_cast<const IrInstruction*>(nullptr);
  };
  auto find_builtin = [](const IrModule& ir, const std::string& symbol) {
    for (const IrFunction& fn : ir.functions)
      for (const IrBasicBlock& bb : fn.blocks)
        for (const IrInstruction& in : bb.instructions)
          if (in.op == IrOp::CallBuiltin && in.symbol == symbol) return &in;
    return static_cast<const IrInstruction*>(nullptr);
  };
  // Positive: activity base -> the CallCode receiver is the
  // td_activity_jobject result temp (not a LoadLocal of 本对象).
  {
    std::unique_ptr<HirModule> hir = build_module("结绳.安卓.活动");
    Diagnostics diags;
    IrBuilder ib(hir.get(), diags);
    std::unique_ptr<IrModule> ir = ib.build();
    check(ir != nullptr, "code_call_activity_ir_ok",
          diags.has_errors() ? diags.first_error().message : "");
    if (ir == nullptr) return;
    Diagnostics d2;
    check(verify_ir(*ir, d2), "code_call_activity_ir_verify");
    const IrInstruction* code_call = find_code_call(*ir);
    check(code_call != nullptr, "code_call_activity_call_exists");
    const IrInstruction* builtin =
        find_builtin(*ir, "td_activity_jobject");
    check(builtin != nullptr, "code_call_activity_builtin_emitted");
    if (code_call != nullptr && builtin != nullptr) {
      check(code_call->operands.size() == 1 &&
                code_call->operands[0].kind == IrValue::Kind::Temp &&
                code_call->operands[0].id == builtin->result.id &&
                code_call->operands[0].type.kind == IrTypeKind::Class &&
                code_call->operands[0].type.qualified_name ==
                    "示例.语音演示.语音演示",
            "code_call_activity_receiver_is_jobject");
      check(builtin->operands.empty() &&
                builtin->result.type.kind == IrTypeKind::Class,
            "code_call_activity_builtin_shape");
    }
    int loads = 0;
    for (const IrFunction& fn : ir->functions)
      for (const IrBasicBlock& bb : fn.blocks)
        for (const IrInstruction& in : bb.instructions)
          if (in.op == IrOp::LoadLocal) ++loads;
    check(loads == 0, "code_call_activity_no_load_local");
  }
  // Negative control: non-activity base -> the receiver stays a
  // LoadLocal of 本对象, no td_activity_jobject call.
  {
    std::unique_ptr<HirModule> hir = build_module("对象");
    Diagnostics diags;
    IrBuilder ib(hir.get(), diags);
    std::unique_ptr<IrModule> ir = ib.build();
    check(ir != nullptr, "code_call_plain_ir_ok",
          diags.has_errors() ? diags.first_error().message : "");
    if (ir == nullptr) return;
    const IrInstruction* code_call = find_code_call(*ir);
    check(code_call != nullptr, "code_call_plain_call_exists");
    check(find_builtin(*ir, "td_activity_jobject") == nullptr,
          "code_call_plain_no_builtin");
    int loads = 0;
    for (const IrFunction& fn : ir->functions)
      for (const IrBasicBlock& bb : fn.blocks)
        for (const IrInstruction& in : bb.instructions)
          if (in.op == IrOp::LoadLocal) ++loads;
    check(loads == 1, "code_call_plain_receiver_is_load_local");
    if (code_call != nullptr) {
      check(code_call->operands.size() == 1 &&
                code_call->operands[0].kind == IrValue::Kind::Temp,
            "code_call_plain_receiver_is_temp");
    }
  }
}

void test_java_cast_to_unnewed_binding_class_stub() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // W10 修 2：Cast/Belongs 目标进 external_classes_ stubs。
  // WindowManager 从未 new 过，仍须进类表（is_external），否则后端
  // DEX 校验报未知类。强转后调 getSystemService（继承法也断言在此）。
  auto* cast = b.mk<CastExpr>();
  cast->expr = b.ident("ctx");
  cast->target = b.tref("Context");
  AstCompilationUnit* cu = ir_code_unit(
      b,
      {java_var_decl(b, "Object", "ctx"),
       java_var_decl(b, "Context", "c2", cast),
       java_expr_stmt(b, b.call(b.ident("c2"), "getSystemService",
                                {b.lit_str("window")}))});
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  bool ok = r.ok && r.verified;
  if (ok) {
    // 目标类进类表（is_external）且未当作合成类。IrClass 的
    // qualified_name 是点号形（android.content.Context）。
    bool has_stub = false;
    for (const IrClass& ic : r.module->classes)
      if (ic.qualified_name == "android.content.Context" && ic.is_external)
        has_stub = true;
    // String 实参在 IR 签名里打印为 文本（Java String 映为 Tie 文本）。
    ok = has_stub && contains(r.dump, "(this: android.content.Context, "
                                       "android.content.Context, 文本)");
  }
  check(ok, "java_cast_to_unnewed_binding_class_stub", r.detail);
}

void test_java_belongs_to_unnewed_binding_class_stub() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // 同上，Belongs 目标（Context）也进 stubs。
  auto* bel = b.mk<BelongsExpr>();
  bel->expr = b.ident("ctx");
  bel->target = b.tref("Context");
  AstCompilationUnit* cu = ir_code_unit(
      b,
      {java_var_decl(b, "Object", "ctx"),
       java_expr_stmt(b, bel)});
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  bool ok = r.ok && r.verified;
  if (ok) {
    bool has_stub = false;
    for (const IrClass& ic : r.module->classes)
      if (ic.qualified_name == "android.content.Context" && ic.is_external)
        has_stub = true;
    ok = has_stub;
  }
  check(ok, "java_belongs_to_unnewed_binding_class_stub", r.detail);
}

void test_java_check_cast_result_temp_distinct() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // W10 修 2：CheckCast 占一个结果临时变量（与操作数临时变量不同），
  // 否则 aarch64/DEX 后端误读操作数。断言结果临时变量 ≠ 操作数。
  auto* cast = b.mk<CastExpr>();
  cast->expr = b.ident("ctx");
  cast->target = b.tref("Context");
  AstCompilationUnit* cu = ir_code_unit(
      b,
      {java_var_decl(b, "Object", "ctx"),
       java_var_decl(b, "Context", "c2", cast)});
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  bool ok = r.ok && r.verified;
  if (ok) {
    // CheckCast 指令须存在且结果临时变量 ≠ 操作数临时变量。
    // @code 语句在 $code$ 合成方法里（module->code_holders），不在
    // module->functions 中——两处都要扫。
    bool found = false;
    auto scan = [&ok, &found](const IrFunction& fn) {
      for (const IrBasicBlock& blk : fn.blocks) {
        for (const IrInstruction& ins : blk.instructions) {
          if (ins.op == IrOp::CheckCast) {
            found = true;
            ok = ok && ins.result.kind == IrValue::Kind::Temp &&
                 ins.operands[0].kind == IrValue::Kind::Temp &&
                 ins.result.id != ins.operands[0].id;
          }
        }
      }
    };
    for (const IrFunction& fn : r.module->functions) scan(fn);
    for (const IrCodeHolder& holder : r.module->code_holders)
      for (const IrFunction& fn : holder.methods) scan(fn);
    ok = ok && found;
  }
  check(ok, "java_check_cast_result_temp_distinct", r.detail);
}

void test_java_desugar_exact_match_ir_signature() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // W10 修 1（IR 层）：String 实参必须命中 (String) 重载而非 (Class)；
  // IR 打印带完整签名，可区分重载（HIR 层 binding_id 不能）。
  AstCompilationUnit* cu = ir_code_unit(
      b,
      {java_var_decl(b, "Context", "ctx"),
       java_expr_stmt(b, b.call(b.ident("ctx"), "getSystemService",
                                {b.lit_str("window")}))});
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  bool ok = r.ok && r.verified &&
            contains(r.dump, "(this: android.content.Context, "
                             "android.content.Context, 文本)") &&
            !contains(r.dump, "java.lang.Class)");
  check(ok, "java_desugar_exact_match_ir_signature", r.detail);
}

void test_java_static_field_td_i_102() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P1：静态字段访问不在子集内。TextToSpeech.QUEUE_FLUSH 是字段访问
  // （对象为类名标识符），desugar 把类名当局部读 → TD-I-102“无槽位”
  // （W10 报告误记 TD-F-301，见 W11 报告）。TextToSpeech 须在 CU 内
  // 有同名 Tie 类（探针里是 stdlib 的 TextToSpeech.t），否则 sema 先
  // 报 TD-F-301“未找到符号”。
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(b.klass("TextToSpeech"));
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({java_var_decl(b, "int", "mode",
                             b.field(b.ident("TextToSpeech"),
                                     "QUEUE_FLUSH"))})));
  cu->classes.push_back(c);
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(!r.ok && r.detail.find("无槽位") != std::string::npos,
        "java_static_field_td_i_102", r.detail);
}

void test_java_string_plus_int_td_i_103() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P2c：String + int 不在子集内 → TD-I-103（IR 校验，实参类型不一致）。
  AstCompilationUnit* cu = ir_code_unit(
      b,
      {java_var_decl(b, "String", "s",
                     java_binary(b, BinaryOp::Add, b.lit_str("n="),
                                 b.lit(1)))});
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(!r.verified && r.detail.find("TD-I-103") != std::string::npos,
        "java_string_plus_int_td_i_103", r.detail);
}

void test_java_string_plus_hash_ref_td_i_103() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P10b：String + #引用（文本框包装类字段）同样 TD-I-103。注意：
  // #引用若为文本字段则串联合法（P2），须用非文本类字段才触发。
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
      b.block({java_var_decl(
          b, "String", "s",
          java_binary(b, BinaryOp::Add, b.lit_str("a"),
                      java_ref_name(b, "问候框")))})));
  cu->classes.push_back(c);
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(!r.verified && r.detail.find("TD-I-103") != std::string::npos,
        "java_string_plus_hash_ref_td_i_103", r.detail);
}

void test_java_bare_field_td_i_102() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P15（W4 遗留）：方法体内裸字段名须写 本对象.字段；裸写 计数 =
  // 计数 + 1 时右侧读不到局部 → TD-I-102“无槽位”。
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  VarDecl* field_decl = b.var_decl("计数", b.tref("整数"));
  field_decl->is_field = true;
  c->members.push_back(field_decl);
  auto* assign = b.mk<BinaryExpr>();
  assign->op = BinaryOp::Assign;
  assign->lhs = b.ident("计数");
  assign->rhs = java_binary(b, BinaryOp::Add, b.ident("计数"), b.lit(1));
  c->members.push_back(b.method("加一", {}, nullptr,
                                b.block({b.expr_stmt(assign)})));
  cu->classes.push_back(c);
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(!r.ok && r.detail.find("无槽位") != std::string::npos,
        "java_bare_field_td_i_102", r.detail);
}

// D-INT-66: an Activity `this` field access in a native function is
// lowered to a carrier field call (CallNative td_activity_field_get/
// set[_text]), not a plain LoadField/StoreField on the native object
// (whose copy is stale whenever @code wrote the field -- V15: the
// @code Intent never reached the native read; V17: the native count
// never saw the $code updates).
void test_activity_this_field_carrier_ir() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // Minimal 活动.t library so the base resolves (sema) and the base
  // chain reaches 活动 (class_is_activity).
  AstCompilationUnit* cu_lib = b.unit("结绳.安卓");
  ClassDecl* act = b.klass("活动");
  cu_lib->classes.push_back(act);
  AstCompilationUnit* cu = b.unit("示例");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  VarDecl* count_decl = b.var_decl("计数", b.tref("整数"));
  count_decl->is_field = true;
  c->members.push_back(count_decl);
  VarDecl* title_decl = b.var_decl("标题", b.tref("文本"));
  title_decl->is_field = true;
  c->members.push_back(title_decl);
  // Native method: 本对象.计数 = 本对象.计数 + 1; 本对象.标题 = "演示";
  auto* inc = b.mk<BinaryExpr>();
  inc->op = BinaryOp::Assign;
  inc->lhs = b.field(b.this_expr(), "计数");
  inc->rhs = java_binary(b, BinaryOp::Add,
                         b.field(b.this_expr(), "计数"), b.lit(1));
  auto* set_title = b.mk<BinaryExpr>();
  set_title->op = BinaryOp::Assign;
  set_title->lhs = b.field(b.this_expr(), "标题");
  set_title->rhs = b.lit_str("演示");
  c->members.push_back(b.method(
      "加一", {}, nullptr,
      b.block({b.expr_stmt(inc), b.expr_stmt(set_title)})));
  cu->classes.push_back(c);
  IrPipeline r = run_ir_pipeline(
      b, {{cu_lib, "活动.t"}, {cu, "主.t"}}, bindings);
  check(r.ok, "activity_this_field_carrier_ir", r.detail);
  if (r.ok) {
    check(r.verified, "activity_this_field_carrier_ir_verify", r.detail);
    // The native method must call the carrier helpers, not load/store
    // the native object's fields.
    check(r.dump.find("td_activity_field_get") != std::string::npos,
          "activity_this_field_carrier_ir_get", r.detail);
    check(r.dump.find("td_activity_field_set") != std::string::npos,
          "activity_this_field_carrier_ir_set", r.detail);
    check(r.dump.find("td_activity_field_set_text") != std::string::npos,
          "activity_this_field_carrier_ir_set_text", r.detail);
    // No plain field access on 计数/标题 may remain in the native
    // method (the carrier is the only store now).
    check(r.dump.find("LoadField") == std::string::npos &&
              r.dump.find("StoreField") == std::string::npos,
          "activity_this_field_carrier_ir_no_plain_field", r.detail);
  }
}

// D-INT-102（TD-I-105）：载体字段重定向的 (name_id, sig_id) 为空串
// 时 IR 校验器须拒收。手写模块：td_activity_field_get 的签名操作数
// 指向字符串表里的空串（旧行为下任务<…> 字段即 intern 此形态）。
void test_activity_field_empty_sig_td_i_105() {
  IrModule m;
  m.module_name = "test";
  m.files = {"主.t"};
  m.string_table.push_back("长任务外");
  m.string_table.push_back("");  // 空签名：旧行为的任务字段形态
  IrFunction fn;
  fn.qualified_name = "示例.主窗口.开始长任务";
  fn.signature.return_type = void_type();
  fn.signature.name = "开始长任务";
  fn.signature.qualified_name = fn.qualified_name;
  IrBasicBlock bb;
  bb.id = 0;
  IrInstruction call;
  call.op = IrOp::CallNative;
  call.symbol = "td_activity_field_get";
  IrValue name_v = const_int(0);
  IrValue sig_v = const_int(1);
  call.operands.push_back(name_v);
  call.operands.push_back(sig_v);
  IrSignature csig;
  csig.name = "td_activity_field_get";
  csig.return_type.kind = IrTypeKind::I64;
  csig.params.push_back(i32_type());
  csig.params.push_back(i32_type());
  call.signature = csig;
  call.has_signature = true;
  call.result = temp(0, i64_type());
  call.range = make_range(0, 1, 1);
  bb.instructions.push_back(call);
  IrInstruction ret;
  ret.op = IrOp::Return;
  ret.range = make_range(0, 2, 1);
  bb.instructions.push_back(ret);
  fn.blocks.push_back(bb);
  m.functions.push_back(fn);
  Diagnostics diags;
  bool ok = verify_ir(m, diags, nullptr);
  check(!ok, "activity_field_empty_sig_td_i_105_rejected", "");
  check(diags.first_error().code == "TD-I-105",
        "activity_field_empty_sig_td_i_105_code",
        diags.has_errors() ? diags.first_error().code : "(no error)");
  // 正面对照：签名改为 "J" 后须通过。
  m.string_table[1] = "J";
  Diagnostics diags2;
  check(verify_ir(m, diags2, nullptr),
        "activity_field_valid_sig_td_i_105_passes",
        diags2.has_errors() ? diags2.first_error().message : "");
}

void test_java_js_wrap_nested_td_i_102() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  AstCompilationUnit* cu_lib = permission_lib_unit(b);
  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  // 与 test_js_wrap_dex_boundary 同款 JsBridge 夹具（@JavascriptInterface
  // 方法使 桥 成为 Tie JS 桥对象，走包装拦截）。
  ClassDecl* bridge = b.klass("JsBridge");
  std::vector<AstStmt*> greet_body;
  greet_body.push_back(b.ret(b.ident("内容")));
  MethodDecl* greet = b.method(
      "问候", params_of(b.param("内容", b.tref("文本"))), b.tref("文本"),
      b.block(std::move(greet_body)));
  greet->annotations.push_back(b.annotation("JavascriptInterface"));
  bridge->members.push_back(greet);
  cu->classes.push_back(bridge);
  ClassDecl* window = b.klass("主窗口");
  window->base = b.tref("活动");
  VarDecl* field_decl = b.var_decl("桥", b.tref("JsBridge"));
  field_decl->is_field = true;
  window->members.push_back(field_decl);
  window->members.push_back(java_lifecycle(
      b, "onCreate", {b.param("savedInstanceState", b.tref("Bundle"))},
      b.block({java_var_decl(b, "WebView", "webview"),
               java_if(b, b.lit_bool(true),
                       b.block({java_expr_stmt(
                           b, b.call(b.ident("webview"),
                                     "addJavascriptInterface",
                                     {java_ref_name(b, "桥"),
                                      b.lit_str("bridge")}))}))})));
  cu->classes.push_back(window);
  IrPipeline r =
      run_ir_pipeline(b, {{cu_lib, "活动.t"}, {cu, "主.t"}}, bindings);
  check(!r.ok && r.detail.find("无 DEX 形态") != std::string::npos,
        "java_js_wrap_nested_td_i_102", r.detail);
}

// 第 3 段 W11：手写 B 形态 CodeStmt（#引用作 Java 调用接收者）。
// 探针 P3/P11 的形态：解析器把 `#问候框.getContext()` 归为 B，
// desugar 把 #引用当局部读 → IR 报 TD-I-102“无槽位”。
CodeStmt* code_stmt_hash_ref_call(Builder& b, const std::string& field,
                                 const std::string& method) {
  auto* s = b.mk<CodeStmt>();
  s->form = CodeForm::CallExpr;
  s->fragment.text = "# " + field + " . " + method + " ( )";
  CodeRef ref;
  ref.kind = CodeRefKind::Name;
  ref.text = field;
  s->fragment.refs = {ref};
  return s;
}

void test_java_chained_call_td_i_102() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // L7（IR 层落点）：链式调用错切出的局部变量名到 IR 无槽位 →
  // TD-I-102“无槽位”（HIR 层只钉错切位置，见 hir 套件）。
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  VarDecl* field_decl = b.var_decl("标题", b.tref("文本"));
  field_decl->is_field = true;
  c->members.push_back(field_decl);
  c->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({code_stmt_chained_call(b, "标题")})));
  cu->classes.push_back(c);
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(!r.ok && r.detail.find("无槽位") != std::string::npos,
        "java_chained_call_td_i_102", r.detail);
}

void test_java_char_to_string_td_i_103() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P6：字符字面量赋给 String → TD-I-103（IR 校验：store_local 值
  // 类型与槽位类型不一致；W10 报告误记 TD-F-201，见 W11 报告）。
  auto* ch = b.mk<CharLiteral>();
  ch->text = "'x'";
  ch->value = U'x';
  AstCompilationUnit* cu =
      ir_code_unit(b, {java_var_decl(b, "String", "s", ch)});
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(!r.verified && r.detail.find("TD-I-103") != std::string::npos,
        "java_char_to_string_td_i_103", r.detail);
}

void test_java_string_plus_string_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P2 正向：String + String 在子集内（走 td_string_concat），
  // 构建 + 校验通过（W10 报告“`+` 在子集外”的说法须以此修正，
  // 见 W11 报告）。
  AstCompilationUnit* cu = ir_code_unit(
      b,
      {java_var_decl(b, "String", "s",
                     java_binary(b, BinaryOp::Add, b.lit_str("a"),
                                 b.lit_str("b")))});
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok && r.verified, "java_string_plus_string_ok", r.detail);
}

// D-INT-94：位运算 `|`/`&`/`^` 在整数上合法（sema 定型 + IR 降低）。
// 旧版 sema 在 binary_result 里无此分支，报 TD-F-302“未知二元运算
// 符”；IR 降低亦无 `|`/`&`/`^` 的名字映射，报“不支持的二元运算符”。
// 演示的 insets 掩码（statusBars() | captionBar()）须用 `|`。
void test_java_bitor_int_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  AstCompilationUnit* cu = ir_code_unit(
      b,
      {java_var_decl(b, "int", "a", b.lit(8)),
       java_var_decl(b, "int", "c", b.lit(262144)),
       java_var_decl(b, "int", "m",
                     java_binary(b, BinaryOp::BitOr, b.ident("a"),
                                 b.ident("c"))),
       java_var_decl(b, "int", "n",
                     java_binary(b, BinaryOp::BitAnd, b.ident("a"),
                                 b.ident("c"))),
       java_var_decl(b, "int", "x",
                     java_binary(b, BinaryOp::BitXor, b.ident("a"),
                                 b.ident("c")))});
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok && r.verified, "java_bitor_int_ok", r.detail);
  if (!r.ok || r.module == nullptr) return;
  // @code 体落在 $code$<N> 合成方法（code holder）里，不在普通函数里。
  bool has_bitor = false, has_bitand = false, has_xor = false;
  auto scan = [&](const std::vector<IrFunction>& fns) {
    for (const IrFunction& fn : fns)
      for (const IrBasicBlock& bb : fn.blocks)
        for (const IrInstruction& in : bb.instructions) {
          if (in.op == IrOp::BitOr) has_bitor = true;
          if (in.op == IrOp::BitAnd) has_bitand = true;
          if (in.op == IrOp::Xor) has_xor = true;
        }
  };
  scan(r.module->functions);
  for (const IrCodeHolder& holder : r.module->code_holders)
    scan(holder.methods);
  check(has_bitor, "java_bitor_int_emits_bitor");
  check(has_bitand, "java_bitand_int_emits_bitand");
  check(has_xor, "java_bitxor_int_emits_xor");
}

void test_java_bitor_bool_td_f_302() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // 负向：位运算两侧须为整数型，逻辑型 | 整数报 TD-F-302。
  AstCompilationUnit* cu = ir_code_unit(
      b,
      {java_var_decl(b, "int", "m",
                     java_binary(b, BinaryOp::BitOr, b.lit_bool(true),
                                 b.lit(1)))});
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  // run_ir_pipeline 的 sema detail 只含首错消息文本（不含诊断码），
  // 故按消息文本断言（与既有“无槽位”类断言同款）。
  check(!r.ok && r.detail.find("位运算“|”两侧须为整数型") !=
                      std::string::npos,
        "java_bitor_bool_td_f_302", r.detail);
}

void test_java_nested_static_call_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // D-INT-94：嵌套类静态调用接收者。`WindowInsets.Type.statusBars()`
  // 的接收者链须解析为嵌套类 android/view/WindowInsets$Type；
  // 静态调用不求值接收者（desugar 跳过 object，见 lower_java_call）。
  // `|` 须走 BitOr（见 test_java_bitor_int_ok）。
  AstCompilationUnit* cu = ir_code_unit(
      b,
      {java_var_decl(
          b, "int", "m",
          java_binary(
              b, BinaryOp::BitOr,
              java_static_call(b, "android.view.WindowInsets.Type",
                               "statusBars"),
              java_static_call(b, "android.view.WindowInsets.Type",
                               "captionBar")))});
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok && r.verified, "java_nested_static_call_ok", r.detail);
  if (r.ok) {
    bool has_bitor = false;
    auto scan = [&](const std::vector<IrFunction>& fns) {
      for (const IrFunction& fn : fns)
        for (const IrBasicBlock& bb : fn.blocks)
          for (const IrInstruction& in : bb.instructions)
            if (in.op == IrOp::BitOr) has_bitor = true;
    };
    scan(r.module->functions);
    for (const IrCodeHolder& holder : r.module->code_holders)
      scan(holder.methods);
    check(has_bitor, "java_nested_static_call_emits_bitor", r.dump);
  }
}

void test_java_binding_field_read_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // D-INT-94：绑定类公开字段读（`Insets.top`）。IR 校验的 find_field
  // 须回退到绑定表（绑定类不在 IR 模块类表里），否则报 TD-I-101。
  AstCompilationUnit* cu = ir_code_unit(
      b,
      {java_var_decl(b, "android.graphics.Insets", "insets",
                     java_static_call(b, "android.graphics.Insets", "of",
                                      {b.lit(1), b.lit(2), b.lit(3),
                                       b.lit(4)})),
       java_var_decl(b, "int", "t",
                     b.field(b.ident("insets"), "top"))});
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok && r.verified, "java_binding_field_read_ok", r.detail);
  if (r.ok) {
    bool has_load_field = false;
    auto scan = [&](const std::vector<IrFunction>& fns) {
      for (const IrFunction& fn : fns)
        for (const IrBasicBlock& bb : fn.blocks)
          for (const IrInstruction& in : bb.instructions)
            if (in.op == IrOp::LoadField && in.field_name == "top")
              has_load_field = true;
    };
    scan(r.module->functions);
    for (const IrCodeHolder& holder : r.module->code_holders)
      scan(holder.methods);
    check(has_load_field, "java_binding_field_read_emits_load_field",
          r.dump);
  }
}

void test_java_char_literal_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P6b 正向：char c = 'x' 构建 + 校验通过。
  auto* ch = b.mk<CharLiteral>();
  ch->text = "'x'";
  ch->value = U'x';
  AstCompilationUnit* cu =
      ir_code_unit(b, {java_var_decl(b, "char", "c", ch)});
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok && r.verified, "java_char_literal_ok", r.detail);
}

void test_java_string_plus_string_var_ok() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P2b 正向：String + String 变量（非字面量）在子集内，构建 +
  // 校验通过（与 P2 字面量对照）。
  AstCompilationUnit* cu = ir_code_unit(
      b,
      {java_var_decl(b, "String", "a", b.lit_str("你好")),
       java_var_decl(b, "String", "s",
                     java_binary(b, BinaryOp::Add, b.lit_str("问候："),
                                 b.ident("a")))});
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok, "java_string_plus_string_var_ok_build", r.detail);
  check(r.verified, "java_string_plus_string_var_ok_verify", r.detail);
}

void test_java_desugar_exact_match_class_ir_signature() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // W10 修 1（IR 层，Class 侧）：Class 实参命中 (Class) 重载；签名
  // 打印含 java.lang.Class 且不含 文本（与 String 侧对照）。
  AstCompilationUnit* cu = ir_code_unit(
      b,
      {java_var_decl(b, "Context", "ctx"),
       java_var_decl(b, "Class", "clazz"),
       java_expr_stmt(b, b.call(b.ident("ctx"), "getSystemService",
                                {b.ident("clazz")}))});
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  bool ok = r.ok && r.verified &&
            contains(r.dump, "(this: android.content.Context, "
                             "android.content.Context, java.lang.Class)") &&
            !contains(r.dump, "文本)");
  check(ok, "java_desugar_exact_match_class_ir_signature", r.detail);
}

void test_java_hash_ref_receiver_td_i_102() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  // P3：#引用作 Java 调用接收者不在子集内。#问候框.getContext() 被
  // 当作局部读 → TD-I-102“无槽位”（即使是本类方法；#引用只在 B
  // 形态调用里决议，见 W10 报告）。
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* box = b.klass("文本框");
  cu->classes.push_back(box);
  ClassDecl* c = b.klass("主窗口");
  VarDecl* field_decl = b.var_decl("问候框", b.tref("文本框"));
  field_decl->is_field = true;
  c->members.push_back(field_decl);
  c->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({code_stmt_hash_ref_call(b, "问候框", "getContext")})));
  cu->classes.push_back(c);
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(!r.ok && r.detail.find("无槽位") != std::string::npos,
        "java_hash_ref_receiver_td_i_102", r.detail);
}

void test_java_hash_ref_receiver_lifecycle_td_i_102() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  AstCompilationUnit* cu_lib = permission_lib_unit(b);
  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* box = b.klass("文本框");
  cu->classes.push_back(box);
  ClassDecl* window = b.klass("主窗口");
  window->base = b.tref("活动");
  VarDecl* field_decl = b.var_decl("问候框", b.tref("文本框"));
  field_decl->is_field = true;
  window->members.push_back(field_decl);
  // P11：生命周期覆写里 #引用作接收者同样 TD-I-102（与创建完毕同）。
  window->members.push_back(java_lifecycle(
      b, "onCreate", {b.param("savedInstanceState", b.tref("Bundle"))},
      b.block({code_stmt_hash_ref_call(b, "问候框", "setText")})));
  cu->classes.push_back(window);
  IrPipeline r =
      run_ir_pipeline(b, {{cu_lib, "活动.t"}, {cu, "主.t"}}, bindings);
  check(!r.ok && r.detail.find("无槽位") != std::string::npos,
        "java_hash_ref_receiver_lifecycle_td_i_102", r.detail);
}

void test_java_js_wrap_a_form_td_i_102() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  AstCompilationUnit* cu_lib = permission_lib_unit(b);
  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  // 与 test_js_wrap_dex_boundary 同款 JsBridge 夹具。
  ClassDecl* bridge = b.klass("JsBridge");
  std::vector<AstStmt*> greet_body;
  greet_body.push_back(b.ret(b.ident("内容")));
  MethodDecl* greet = b.method(
      "问候", params_of(b.param("内容", b.tref("文本"))), b.tref("文本"),
      b.block(std::move(greet_body)));
  greet->annotations.push_back(b.annotation("JavascriptInterface"));
  bridge->members.push_back(greet);
  cu->classes.push_back(bridge);
  ClassDecl* window = b.klass("主窗口");
  window->base = b.tref("活动");
  VarDecl* field_decl = b.var_decl("桥", b.tref("JsBridge"));
  field_decl->is_field = true;
  window->members.push_back(field_decl);
  // W6 遗留：A 形态 @code（创建完毕，非生命周期）在方法体内调
  // addJavascriptInterface，字段桥对象同样不包装 → TD-I-102
  // “无 DEX 形态”（与生命周期内的 test_js_wrap_dex_boundary 对照）。
  window->members.push_back(b.method(
      "创建完毕", {}, nullptr,
      b.block({java_var_decl(b, "WebView", "webview"),
               java_expr_stmt(
                   b, b.call(b.ident("webview"), "addJavascriptInterface",
                             {java_ref_name(b, "桥"), b.lit_str("bridge")}))})));
  cu->classes.push_back(window);
  IrPipeline r =
      run_ir_pipeline(b, {{cu_lib, "活动.t"}, {cu, "主.t"}}, bindings);
  check(!r.ok && r.detail.find("无 DEX 形态") != std::string::npos,
        "java_js_wrap_a_form_td_i_102", r.detail);
}

}  // namespace

// --- synthetic class / super-call verifier mutations (stage-3 W3) --------

// Module with a synthetic class 示例.主窗口$1 (Runnable, one captured
// int field __cap_n) whose run() reads the captured field, plus an
// enclosing function that instantiates it with SynthNew.
IrModule make_synth_module() {
  IrModule m;
  m.module_name = "测试";
  m.files.push_back("主.t");
  IrSyntheticClass sc;
  sc.qualified_name = "示例.主窗口$1";
  sc.super_name = "java.lang.Object";
  sc.interfaces = {"java.lang.Runnable"};
  IrField cap;
  cap.name = "__cap_n";
  cap.type = i32_type();
  sc.captured_fields.push_back(cap);
  IrFunction run;
  run.qualified_name = "示例.主窗口$1.run";
  run.class_name = "示例.主窗口$1";
  run.signature.return_type = void_type();
  run.signature.has_this = true;
  run.signature.this_type = class_type("示例.主窗口$1");
  run.params = {IrParam{"本对象", class_type("示例.主窗口$1"), 0}};
  IrBasicBlock run_bb;
  run_bb.id = 0;
  IrInstruction ld_local =
      instr(IrOp::LoadLocal, temp(0, class_type("示例.主窗口$1")));
  ld_local.slot = 0;
  run_bb.instructions.push_back(ld_local);
  IrInstruction ld_field =
      instr(IrOp::LoadField, temp(1, i32_type()), {temp(0, class_type("示例.主窗口$1"))});
  ld_field.field_name = "__cap_n";
  ld_field.class_name = "示例.主窗口$1";
  run_bb.instructions.push_back(ld_field);
  run_bb.instructions.push_back(instr(IrOp::Return));
  run.blocks.push_back(run_bb);
  sc.methods.push_back(run);
  m.synthetic_classes.push_back(sc);

  IrFunction fn;
  fn.qualified_name = "示例.主窗口.创建完毕";
  fn.class_name = "示例.主窗口";
  fn.signature.return_type = void_type();
  fn.signature.has_this = true;
  fn.signature.this_type = class_type("示例.主窗口");
  fn.params = {IrParam{"本对象", class_type("示例.主窗口"), 0}};
  IrBasicBlock bb;
  bb.id = 0;
  IrInstruction nw =
      instr(IrOp::SynthNew, temp(0, class_type("示例.主窗口$1")),
            {const_int(3)});
  nw.class_name = "示例.主窗口$1";
  bb.instructions.push_back(nw);
  bb.instructions.push_back(instr(IrOp::Return));
  fn.blocks.push_back(bb);
  m.functions.push_back(fn);
  return m;
}

void test_verify_synth_new_valid() {
  check(verifies(make_synth_module()), "verify_accepts_synth_new");
}

void test_verify_synth_new_unknown_class() {
  IrModule m = make_synth_module();
  for (IrInstruction& in : m.functions[0].blocks[0].instructions)
    if (in.op == IrOp::SynthNew) in.class_name = "示例.主窗口$9";
  std::string code;
  check(!verifies(m, &code) && code == "TD-I-101",
        "verify_rejects_synth_new_unknown_class", code);
}

void test_verify_synth_new_wrong_arity() {
  IrModule m = make_synth_module();
  for (IrInstruction& in : m.functions[0].blocks[0].instructions)
    if (in.op == IrOp::SynthNew) in.operands.clear();
  std::string code;
  check(!verifies(m, &code) && code == "TD-I-103",
        "verify_rejects_synth_new_wrong_arity", code);
}

void test_verify_synth_new_wrong_capture_type() {
  IrModule m = make_synth_module();
  IrValue bool_val;
  bool_val.kind = IrValue::Kind::ConstBool;
  bool_val.type.kind = IrTypeKind::Bool;
  bool_val.bool_value = true;
  for (IrInstruction& in : m.functions[0].blocks[0].instructions)
    if (in.op == IrOp::SynthNew) in.operands[0] = bool_val;
  std::string code;
  check(!verifies(m, &code) && code == "TD-I-103",
        "verify_rejects_synth_new_wrong_capture_type", code);
}

void test_verify_synth_load_field_unknown() {
  IrModule m = make_synth_module();
  for (IrInstruction& in : m.synthetic_classes[0].methods[0].blocks[0]
                               .instructions)
    if (in.op == IrOp::LoadField) in.field_name = "__cap_x";
  std::string code;
  check(!verifies(m, &code) && code == "TD-I-101",
        "verify_rejects_synth_load_field_unknown", code);
}

// A lifecycle override body calling super.onCreate(savedInstanceState).
IrModule make_super_call_module() {
  IrModule m;
  m.module_name = "测试";
  m.files.push_back("主.t");
  IrFunction fn;
  fn.qualified_name = "示例.演示.主窗口.onCreate";
  fn.class_name = "示例.演示.主窗口";
  fn.is_lifecycle_override = true;
  fn.signature.return_type = void_type();
  fn.signature.has_this = true;
  fn.signature.this_type = class_type("示例.演示.主窗口");
  fn.signature.params = {class_type("android/os/Bundle")};
  fn.params = {IrParam{"本对象", class_type("示例.演示.主窗口"), 0},
               IrParam{"savedInstanceState", class_type("android/os/Bundle"),
                       1}};
  IrBasicBlock bb;
  bb.id = 0;
  IrInstruction call;
  call.op = IrOp::CallSuper;
  call.symbol = "onCreate";
  call.has_signature = true;
  call.signature.return_type = void_type();
  call.signature.params = {class_type("android/os/Bundle")};
  call.signature.name = "onCreate";
  call.operands = {param(0, class_type("示例.演示.主窗口")),
                   param(1, class_type("android/os/Bundle"))};
  bb.instructions.push_back(call);
  bb.instructions.push_back(instr(IrOp::Return));
  fn.blocks.push_back(bb);
  m.functions.push_back(fn);
  return m;
}

void test_verify_call_super_valid() {
  check(verifies(make_super_call_module()), "verify_accepts_call_super");
}

void test_verify_call_super_wrong_receiver_class() {
  IrModule m = make_super_call_module();
  IrInstruction& call = m.functions[0].blocks[0].instructions[0];
  call.operands[0] = param(0, class_type("示例.窗口"));
  std::string code;
  check(!verifies(m, &code) && code == "TD-I-103",
        "verify_rejects_call_super_wrong_receiver", code);
}

void test_verify_call_super_no_receiver() {
  IrModule m = make_super_call_module();
  IrInstruction& call = m.functions[0].blocks[0].instructions[0];
  call.operands.clear();
  std::string code;
  check(!verifies(m, &code) && code == "TD-I-101",
        "verify_rejects_call_super_no_receiver", code);
}

void test_verify_call_super_wrong_arity() {
  IrModule m = make_super_call_module();
  IrInstruction& call = m.functions[0].blocks[0].instructions[0];
  call.operands.pop_back();
  std::string code;
  check(!verifies(m, &code) && code == "TD-I-103",
        "verify_rejects_call_super_wrong_arity", code);
}

// 第 3 段 W6：启动活动并等待返回的内置降低（设计 §7.2）：操作数
// [接收者句柄, 意图对象, 事件号 3, 请求码]；省略请求码按调用点
// 分配 1，显式码 7 原样采用；内置名记进 binding_refs（载体触发）。
void test_start_activity_builtin_lowering() {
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
  std::vector<AstStmt*> body;
  body.push_back(b.expr_stmt(
      b.call(nullptr, "启动活动并等待返回", {b.ident("意图")})));
  body.push_back(b.expr_stmt(b.call(nullptr, "启动活动并等待返回",
                                    {b.ident("意图"), b.lit(7)})));
  std::vector<Param> exec_params;
  exec_params.push_back(b.param("意图", b.tref("Intent")));
  c->members.push_back(b.method("执行", std::move(exec_params), nullptr,
                                b.block(std::move(body))));
  cu->classes.push_back(c);
  IrPipeline r = run_ir_pipeline(
      b, {{cu_lib, "活动.t"}, {cu, "主.t"}}, bindings);
  check(r.ok && r.verified, "start_activity_pipeline_ok", r.detail);
  if (!r.ok || r.module == nullptr) return;
  std::vector<const IrInstruction*> starts;
  for (const IrFunction& fn : r.module->functions)
    for (const IrBasicBlock& bb : fn.blocks)
      for (const IrInstruction& in : bb.instructions)
        if (in.op == IrOp::CallBuiltin &&
            in.symbol == "td_start_activity_for_result")
          starts.push_back(&in);
  check(starts.size() == 2, "start_activity_two_calls");
  if (starts.size() == 2) {
    for (size_t i = 0; i < starts.size(); ++i) {
      const IrInstruction* in = starts[i];
      check(in->operands.size() == 4, "start_activity_operands");
      if (in->operands.size() == 4) {
        check(in->operands[0].type.kind == IrTypeKind::Class &&
                  in->operands[0].type.qualified_name ==
                      "示例.演示.主窗口",
              "start_activity_receiver");
        check(in->operands[1].type.kind == IrTypeKind::Class &&
                  in->operands[1].type.qualified_name ==
                      "结绳.安卓.Intent",
              "start_activity_intent_operand");
        check(in->operands[2].kind == IrValue::Kind::ConstInt &&
                  in->operands[2].int_value == 3,
              "start_activity_event_no");
        check(in->operands[3].kind == IrValue::Kind::ConstInt &&
                  in->operands[3].int_value == (i == 0 ? 1 : 7),
              "start_activity_request_code");
        check(in->signature.params.size() == 4,
              "start_activity_signature");
      }
    }
  }
  bool has_ref = false;
  for (const std::string& ref : r.module->binding_refs)
    if (ref == "td_start_activity_for_result") has_ref = true;
  check(has_ref, "start_activity_binding_ref");
}

// ---- 第 4 阶段 C4：协程状态机降法（设计稿 §6 / §12 C4 行）----
//
// 断言以 IR 形态为准：段数（is_state_machine + state_machine_segments）、
// Suspend 个数、帧类字段、热启动调用点形态、快速路径分支结构、
// TD-I-104 非法位置。helper 本体（td_task_*）由 C6 实现，故不断言
// 链接，只断言 IR 形态与 verify_ir 通过。

MethodDecl* coro_async_method(Builder& b, const std::string& name,
                              TypeRef* ret_type, AstStmt* body) {
  MethodDecl* m = b.method(name, {}, ret_type, body);
  m->annotations.push_back(b.annotation("异步方法"));
  return m;
}

TypeRef* coro_task_tref(Builder& b, const std::string& elem) {
  TypeRef* t = b.tref("任务");
  t->generic_args.push_back(b.tref(elem));
  return t;
}

AwaitExpr* coro_await(Builder& b, AstExpr* operand) {
  auto* e = b.mk<AwaitExpr>();
  e->operand = operand;
  return e;
}

const IrFunction* coro_find_fn(const IrModule& m, const std::string& name) {
  for (const IrFunction& fn : m.functions)
    if (fn.qualified_name == name) return &fn;
  return nullptr;
}

const IrClass* coro_find_class(const IrModule& m, const std::string& name) {
  for (const IrClass& c : m.classes)
    if (c.qualified_name == name) return &c;
  return nullptr;
}

size_t coro_count_op_in_block(const IrBasicBlock& bb, IrOp op) {
  size_t n = 0;
  for (const IrInstruction& in : bb.instructions)
    if (in.op == op) ++n;
  return n;
}

size_t coro_count_op(const IrFunction& fn, IrOp op) {
  size_t n = 0;
  for (const IrBasicBlock& bb : fn.blocks) n += coro_count_op_in_block(bb, op);
  return n;
}

bool coro_has_native(const IrFunction& fn, const std::string& symbol) {
  for (const IrBasicBlock& bb : fn.blocks)
    for (const IrInstruction& in : bb.instructions)
      if (in.op == IrOp::CallNative && in.symbol == symbol) return true;
  return false;
}

bool coro_has_call(const IrFunction& fn, const std::string& symbol) {
  for (const IrBasicBlock& bb : fn.blocks)
    for (const IrInstruction& in : bb.instructions)
      if (in.op == IrOp::Call && in.symbol == symbol) return true;
  return false;
}

bool coro_frame_has_field(const IrClass& cls, const std::string& prefix) {
  for (const IrField& f : cls.fields)
    if (f.name.rfind(prefix, 0) == 0) return true;
  return false;
}

// 单 `等待` 的异步方法：取标题（返回 空）。
//   变量 问候: 文本 = "你好"（跨段使用 -> 进帧）
//   变量 t: 任务<文本>
//   变量 x: 文本 = 等待 t
//   文本.输出(问候)
//   返回
IrPipeline coro_single_await_program(Builder& b) {
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("问候", b.tref("文本"), b.lit_str("你好")));
  body.push_back(b.var_decl("t", coro_task_tref(b, "文本")));
  body.push_back(
      b.var_decl("x", b.tref("文本"), coro_await(b, b.ident("t"))));
  body.push_back(
      b.expr_stmt(b.call(b.ident("文本"), "输出", {b.ident("问候")})));
  body.push_back(b.ret());
  c->members.push_back(
      coro_async_method(b, "取标题", b.tref("空"), b.block(std::move(body))));
  cu->classes.push_back(c);
  BindingTable bindings;
  return run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
}

void test_coro_single_await_two_segments() {
  Builder b;
  IrPipeline r = coro_single_await_program(b);
  check(r.ok && r.verified, "coro_single_await_pipeline", r.detail);
  if (!r.ok) return;
  const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.取标题");
  check(fn != nullptr, "coro_single_await_fn_exists", r.dump);
  if (fn == nullptr) return;
  check(fn->is_state_machine, "coro_single_await_is_state_machine", r.dump);
  check(fn->state_machine_segments == 2, "coro_single_await_two_segments",
        "segments=" + std::to_string(fn->state_machine_segments));
  check(coro_count_op(*fn, IrOp::Suspend) == 1,
        "coro_single_await_one_suspend", r.dump);
  const IrClass* frame =
      coro_find_class(*r.module, "示例.主窗口.取标题$Frame");
  check(frame != nullptr, "coro_single_await_frame_exists", r.dump);
  if (frame == nullptr) return;
  check(coro_frame_has_field(*frame, "__live_问候"),
        "coro_single_await_frame_has_cross_segment_var", r.dump);
  check(coro_frame_has_field(*frame, "__await_task_0"),
        "coro_single_await_frame_has_await_task", r.dump);
  check(coro_frame_has_field(*frame, "__state") &&
            coro_frame_has_field(*frame, "__task") &&
            coro_frame_has_field(*frame, "__err_code") &&
            coro_frame_has_field(*frame, "__err_msg") &&
            coro_frame_has_field(*frame, "__cancelled") &&
            coro_frame_has_field(*frame, "__home_sched"),
        "coro_single_await_frame_has_fixed_prefix", r.dump);
}

void test_coro_double_await_three_segments() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("t1", coro_task_tref(b, "文本")));
  body.push_back(b.var_decl("t2", coro_task_tref(b, "文本")));
  body.push_back(b.var_decl("x", b.tref("文本"),
                            coro_await(b, b.ident("t1"))));
  body.push_back(b.var_decl("y", b.tref("文本"),
                            coro_await(b, b.ident("t2"))));
  body.push_back(b.ret());
  c->members.push_back(coro_async_method(b, "取两标题", b.tref("空"),
                                         b.block(std::move(body))));
  cu->classes.push_back(c);
  BindingTable bindings;
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok && r.verified, "coro_double_await_pipeline", r.detail);
  if (!r.ok) return;
  const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.取两标题");
  check(fn != nullptr, "coro_double_await_fn_exists", r.dump);
  if (fn == nullptr) return;
  check(fn->state_machine_segments == 3, "coro_double_await_three_segments",
        "segments=" + std::to_string(fn->state_machine_segments));
  check(coro_count_op(*fn, IrOp::Suspend) == 2,
        "coro_double_await_two_suspends", r.dump);
  const IrClass* frame =
      coro_find_class(*r.module, "示例.主窗口.取两标题$Frame");
  check(frame != nullptr, "coro_double_await_frame_exists", r.dump);
  if (frame == nullptr) return;
  check(coro_frame_has_field(*frame, "__await_task_0") &&
            coro_frame_has_field(*frame, "__await_task_1"),
        "coro_double_await_frame_has_await_tasks", r.dump);
}

void test_coro_await_in_count_loop() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> loop_body;
  loop_body.push_back(b.var_decl("x", b.tref("文本"),
                                 coro_await(b, b.ident("t"))));
  loop_body.push_back(
      b.expr_stmt(b.call(b.ident("文本"), "输出", {b.ident("x")})));
  auto* loop = b.mk<LoopStmt>();
  loop->kind = LoopKind::Count;
  loop->var_name = "i";
  loop->start = b.lit(0);
  loop->end = b.lit(3);
  loop->step = b.lit(1);
  loop->body = b.block(std::move(loop_body));
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("t", coro_task_tref(b, "文本")));
  body.push_back(loop);
  body.push_back(b.ret());
  c->members.push_back(coro_async_method(b, "循环取标题", b.tref("空"),
                                         b.block(std::move(body))));
  cu->classes.push_back(c);
  BindingTable bindings;
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok && r.verified, "coro_await_in_loop_pipeline", r.detail);
  if (!r.ok) return;
  const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.循环取标题");
  check(fn != nullptr, "coro_await_in_loop_fn_exists", r.dump);
  if (fn == nullptr) return;
  check(fn->state_machine_segments == 2, "coro_await_in_loop_two_segments",
        "segments=" + std::to_string(fn->state_machine_segments));
  check(coro_count_op(*fn, IrOp::Suspend) == 1,
        "coro_await_in_loop_one_suspend", r.dump);
  const IrClass* frame =
      coro_find_class(*r.module, "示例.主窗口.循环取标题$Frame");
  check(frame != nullptr, "coro_await_in_loop_frame_exists", r.dump);
  if (frame == nullptr) return;
  // 循环内部槽位（循环变量/终值/步长）进帧：字段名 `__live___loop#<n>_var` 等。
  check(coro_frame_has_field(*frame, "__live___loop#"),
        "coro_await_in_loop_frame_has_loop_slots", r.dump);
}

void test_coro_suspend_illegal_position() {
  // (a) 非状态机函数内的 Suspend -> TD-I-104。
  IrModule m = make_valid_module();
  IrInstruction susp;
  susp.op = IrOp::Suspend;
  IrValue task;
  task.kind = IrValue::Kind::ConstNull;
  task.type.kind = IrTypeKind::Task;
  task.type.element = std::make_shared<IrType>(text_type());
  susp.operands.push_back(task);
  susp.operands.push_back(const_int(1));
  m.functions[0].blocks[0].instructions.back() = susp;
  std::string code;
  check(!verifies(m, &code) && code == "TD-I-104",
        "coro_suspend_outside_state_machine_reports_104", code);
}

void test_coro_suspend_wrong_operand_type_reports_104() {
  // (b) 状态机函数内 Suspend 的被等任务非任务类型 -> TD-I-104
  //（对已降法的单等待程序做变异：只改操作数类型）。
  Builder b;
  IrPipeline r = coro_single_await_program(b);
  check(r.ok, "coro_suspend_operand_mutation_pipeline", r.detail);
  if (!r.ok || r.module == nullptr) return;
  bool mutated = false;
  for (IrFunction& fn : r.module->functions) {
    if (fn.qualified_name != "示例.主窗口.取标题") continue;
    for (IrBasicBlock& bb : fn.blocks)
      for (IrInstruction& in : bb.instructions)
        if (in.op == IrOp::Suspend && in.operands.size() == 2) {
          in.operands[0] = const_int(0);
          mutated = true;
        }
  }
  check(mutated, "coro_suspend_operand_mutation_found", r.dump);
  if (!mutated) return;
  std::string code;
  check(!verifies(*r.module, &code) && code == "TD-I-104",
        "coro_suspend_wrong_operand_type_reports_104", code);
}

void test_coro_suspend_bad_segment_reports_104() {
  // (c) 状态机函数内 Suspend 的下一段标号超出段数 -> TD-I-104。
  Builder b;
  IrPipeline r = coro_single_await_program(b);
  check(r.ok, "coro_suspend_segment_mutation_pipeline", r.detail);
  if (!r.ok || r.module == nullptr) return;
  bool mutated = false;
  for (IrFunction& fn : r.module->functions) {
    if (fn.qualified_name != "示例.主窗口.取标题") continue;
    for (IrBasicBlock& bb : fn.blocks)
      for (IrInstruction& in : bb.instructions)
        if (in.op == IrOp::Suspend && in.operands.size() == 2) {
          in.operands[1] = const_int(99);
          mutated = true;
        }
  }
  check(mutated, "coro_suspend_segment_mutation_found", r.dump);
  if (!mutated) return;
  std::string code;
  check(!verifies(*r.module, &code) && code == "TD-I-104",
        "coro_suspend_bad_segment_reports_104", code);
}

void test_coro_fast_path_branch_structure() {
  // 快速路径（S4-C10 (a1)）：段尾 td_task_is_done 检查；已完成分支
  // （Branch then 后继）内无 Suspend、直接续行，未决分支（else 后继）
  // 以 Suspend 结尾。
  Builder b;
  IrPipeline r = coro_single_await_program(b);
  check(r.ok && r.verified, "coro_fast_path_pipeline", r.detail);
  if (!r.ok) return;
  const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.取标题");
  check(fn != nullptr, "coro_fast_path_fn_exists", r.dump);
  if (fn == nullptr) return;
  bool found = false;
  bool fast_ok = false;
  bool slow_ok = false;
  for (const IrBasicBlock& bb : fn->blocks) {
    bool has_done = false;
    for (const IrInstruction& in : bb.instructions)
      if (in.op == IrOp::CallNative && in.symbol == "td_task_is_done")
        has_done = true;
    if (!has_done || bb.instructions.empty()) continue;
    const IrInstruction& term = bb.instructions.back();
    if (term.op != IrOp::Branch || term.operands.size() != 3) continue;
    found = true;
    uint32_t fast_bb = static_cast<uint32_t>(term.operands[1].int_value);
    uint32_t slow_bb = static_cast<uint32_t>(term.operands[2].int_value);
    for (const IrBasicBlock& b2 : fn->blocks) {
      if (b2.id == fast_bb)
        fast_ok = coro_count_op_in_block(b2, IrOp::Suspend) == 0;
      if (b2.id == slow_bb) {
        slow_ok = !b2.instructions.empty() &&
                  b2.instructions.back().op == IrOp::Suspend;
      }
    }
  }
  check(found, "coro_fast_path_branch_found", r.dump);
  check(fast_ok, "coro_fast_path_done_branch_has_no_suspend", r.dump);
  check(slow_ok, "coro_fast_path_pending_branch_ends_with_suspend", r.dump);
}

// ---- 第 4 阶段 C15：标号分发（设计稿 §6.3 / §6.5）----
//
// 入口函数按帧 __state 分发到各段：每段 k+1 一个 Eq(__state, k+1) +
// Branch（真 -> 第 k 个等待点的恢复块），最后 Eq(__state, 0) +
// Branch（真 -> 段 0，假 -> 返回，-1 完成态落此）。段数已由
// test_coro_single/double_await_* 断言；此处断言分发链形态：
// __state 的读恰为段数次（每分发一次读一次），含 __state 读的块恰
// 为段数个、每块以 Branch 结尾，Eq 的立即数集合恰为 {0..段数-1}。
// Eq 的收集只限含 __state 读的分发块（恢复块的失败检查用 Ne，
// 不进此集合；见 emit_return_if_frame_failed）。
void test_coro_state_dispatch_for(const IrFunction& fn, uint32_t segments,
                                  const std::string& tag) {
  size_t state_loads = 0;
  size_t dispatch_blocks = 0;
  std::vector<int64_t> eq_consts;
  for (const IrBasicBlock& bb : fn.blocks) {
    bool has_state_load = false;
    for (const IrInstruction& in : bb.instructions) {
      if (in.op == IrOp::LoadField && in.field_name == "__state") {
        ++state_loads;
        has_state_load = true;
      }
    }
    if (!has_state_load) continue;
    ++dispatch_blocks;
    check(!bb.instructions.empty() &&
              bb.instructions.back().op == IrOp::Branch,
          tag + "_dispatch_block_ends_with_branch", "");
    for (const IrInstruction& in : bb.instructions) {
      if (in.op != IrOp::Eq || in.operands.size() != 2) continue;
      for (const IrValue& op : in.operands)
        if (op.kind == IrValue::Kind::ConstInt)
          eq_consts.push_back(op.int_value);
    }
  }
  check(state_loads == segments, tag + "_state_loads_eq_segments", "");
  check(dispatch_blocks == segments, tag + "_dispatch_blocks_eq_segments",
        "");
  bool present[4] = {false, false, false, false};
  for (int64_t c : eq_consts)
    if (c >= 0 && c < 4) present[c] = true;
  bool consts_ok = eq_consts.size() == segments;
  for (uint32_t i = 0; i < segments && consts_ok; ++i)
    consts_ok = present[i];
  check(consts_ok, tag + "_dispatch_eq_consts_0_to_segments", "");
}

void test_coro_state_dispatch() {
  {
    Builder b;
    IrPipeline r = coro_single_await_program(b);
    check(r.ok && r.verified, "coro_dispatch_single_pipeline", r.detail);
    if (!r.ok) return;
    const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.取标题");
    check(fn != nullptr, "coro_dispatch_single_fn_exists", r.dump);
    if (fn == nullptr) return;
    test_coro_state_dispatch_for(*fn, 2, "coro_dispatch_single");
  }
  {
    Builder b;
    // 双等待探针：取两标题（3 段），复用 double_await 的体结构——
    // 此处直接复用 coro_double_await 的程序构造（见
    // test_coro_double_await_three_segments 的体）。
    std::vector<AstStmt*> body;
    body.push_back(b.var_decl("t1", coro_task_tref(b, "文本")));
    body.push_back(b.var_decl("t2", coro_task_tref(b, "文本")));
    body.push_back(b.var_decl(
        "x", b.tref("文本"), coro_await(b, b.ident("t1"))));
    body.push_back(b.var_decl(
        "y", b.tref("文本"), coro_await(b, b.ident("t2"))));
    body.push_back(b.ret());
    AstCompilationUnit* cu = b.unit("示例");
    ClassDecl* c = b.klass("主窗口");
    c->members.push_back(
        coro_async_method(b, "取两标题", b.tref("空"), b.block(std::move(body))));
    cu->classes.push_back(c);
    BindingTable bindings;
    IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
    check(r.ok && r.verified, "coro_dispatch_double_pipeline", r.detail);
    if (!r.ok) return;
    const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.取两标题");
    check(fn != nullptr, "coro_dispatch_double_fn_exists", r.dump);
    if (fn == nullptr) return;
    test_coro_state_dispatch_for(*fn, 3, "coro_dispatch_double");
  }
}

// ---- 第 4 阶段 C14：调试与行号映射（设计稿 §6.7 / §12 C14 行）----
//
// 段首行：段 0 -> 方法体首语句行，段 k+1 -> 第 k 个等待点的恢复段首
// 指令行。注意段 1 的首指令是等待结果的赋值（`x = __await#0`，HIR
// 提升的改写），属等待语句本身，故段 1 -> 等待行（12），而非下一语
// 句行（13）；这与 DWARF 行程序一致——恢复块指令同样带等待语句的
// range，调试器在恢复点先落在等待行，再单步到下一语句。
// 帧字段溯源：每字段记源码变量名（或固定前缀）与声明行。以下探针
// 程序行号显式设定（文件 "主.t"）：
//   行 9：方法 取标题 声明（fn.range，固定前缀字段与 本对象 的行）
//   行 10：变量 问候: 文本 = "你好"（跨段使用 -> 进帧）
//   行 11：变量 t: 任务<文本>
//   行 12：变量 x: 文本 = 等待 t
//   行 13：文本.输出(问候)
//   行 14：返回
// 段首行期望：段 0 -> 10，段 1 -> 12。
void set_range(AstNode* n, uint32_t line) {
  n->range = make_range(0, line, 1);
}

IrPipeline coro_ranged_single_await_program(Builder& b) {
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  AstExpr* greet_lit = b.lit_str("你好");
  set_range(greet_lit, 10);
  AstStmt* greet = b.var_decl("问候", b.tref("文本"), greet_lit);
  set_range(greet, 10);
  body.push_back(greet);
  AstStmt* t = b.var_decl("t", coro_task_tref(b, "文本"));
  set_range(t, 11);
  body.push_back(t);
  AstExpr* t_use = b.ident("t");
  set_range(t_use, 12);
  AstExpr* await_expr = coro_await(b, t_use);
  set_range(await_expr, 12);
  AstStmt* x = b.var_decl("x", b.tref("文本"), await_expr);
  set_range(x, 12);
  body.push_back(x);
  AstExpr* recv = b.ident("文本");
  set_range(recv, 13);
  AstExpr* greet_use = b.ident("问候");
  set_range(greet_use, 13);
  AstExpr* out_call = b.call(recv, "输出", {greet_use});
  set_range(out_call, 13);
  AstStmt* out = b.expr_stmt(out_call);
  set_range(out, 13);
  body.push_back(out);
  AstStmt* ret = b.ret();
  set_range(ret, 14);
  body.push_back(ret);
  MethodDecl* m =
      coro_async_method(b, "取标题", b.tref("空"), b.block(std::move(body)));
  SourceRange method_range;
  method_range.begin = SourceLoc{0, 9, 1, 0};
  method_range.end = SourceLoc{0, 15, 1, 0};
  m->range = method_range;
  c->members.push_back(m);
  cu->classes.push_back(c);
  BindingTable bindings;
  return run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
}

const StateMachineSegmentLine* coro_segment_line(const IrFunction& fn,
                                                 uint32_t segment) {
  for (const auto& sl : fn.state_machine_segment_lines)
    if (sl.segment == segment) return &sl;
  return nullptr;
}

const StateMachineFrameField* coro_frame_field_debug(const IrFunction& fn,
                                                     const std::string& field) {
  for (const auto& ff : fn.state_machine_frame_fields)
    if (ff.field == field) return &ff;
  return nullptr;
}

void test_coro_segment_lines() {
  Builder b;
  IrPipeline r = coro_ranged_single_await_program(b);
  check(r.ok && r.verified, "coro_segment_lines_pipeline", r.detail);
  if (!r.ok) return;
  const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.取标题");
  check(fn != nullptr, "coro_segment_lines_fn_exists", r.dump);
  if (fn == nullptr) return;
  check(fn->state_machine_segments == 2, "coro_segment_lines_two_segments",
        "segments=" + std::to_string(fn->state_machine_segments));
  check(fn->state_machine_segment_lines.size() == 2,
        "coro_segment_lines_count",
        "lines=" +
            std::to_string(fn->state_machine_segment_lines.size()));
  const StateMachineSegmentLine* seg0 = coro_segment_line(*fn, 0);
  const StateMachineSegmentLine* seg1 = coro_segment_line(*fn, 1);
  check(seg0 != nullptr, "coro_segment_lines_seg0_present", r.dump);
  check(seg1 != nullptr, "coro_segment_lines_seg1_present", r.dump);
  if (seg0 != nullptr)
    check(seg0->range.begin.line == 10, "coro_segment_lines_seg0_is_first_stmt",
          "line=" + std::to_string(seg0->range.begin.line));
  if (seg1 != nullptr)
    check(seg1->range.begin.line == 12,
          "coro_segment_lines_seg1_is_resume_point",
          "line=" + std::to_string(seg1->range.begin.line));
  // 帧字段溯源覆盖全部帧字段（与帧类字段一一对应）。
  const IrClass* frame =
      coro_find_class(*r.module, "示例.主窗口.取标题$Frame");
  check(frame != nullptr, "coro_segment_lines_frame_exists", r.dump);
  if (frame == nullptr) return;
  check(fn->state_machine_frame_fields.size() == frame->fields.size(),
        "coro_segment_lines_frame_fields_cover_all",
        "debug=" +
            std::to_string(fn->state_machine_frame_fields.size()) +
            " fields=" + std::to_string(frame->fields.size()));
  for (const IrField& f : frame->fields)
    check(coro_frame_field_debug(*fn, f.name) != nullptr,
          "coro_segment_lines_frame_field_covered_" + f.name, r.dump);
  // 逐字段溯源：固定前缀字段与 本对象 取方法声明行（9）；提升局部
  // 问候 取声明行（10）；被等任务槽取等待语句行（12）与被等变量名。
  const StateMachineFrameField* state =
      coro_frame_field_debug(*fn, "__state");
  check(state != nullptr && state->source == "__state" &&
            state->range.begin.line == 9,
        "coro_segment_lines_fixed_field_source", r.dump);
  const StateMachineFrameField* self =
      coro_frame_field_debug(*fn, "__live_本对象");
  check(self != nullptr && self->source == "本对象" &&
            self->range.begin.line == 9,
        "coro_segment_lines_param_source", r.dump);
  const StateMachineFrameField* greet =
      coro_frame_field_debug(*fn, "__live_问候__0");
  check(greet != nullptr && greet->source == "问候" &&
            greet->range.begin.line == 10,
        "coro_segment_lines_promoted_source", r.dump);
  const StateMachineFrameField* task =
      coro_frame_field_debug(*fn, "__await_task_0");
  check(task != nullptr && task->source == "t" &&
            task->range.begin.line == 12,
        "coro_segment_lines_await_task_source", r.dump);
}

// 帧字段名溯源判定（设计稿 §6.7：字段名须带原变量名后缀，禁止随机
// 名）。合法形态：固定前缀字段、__live_<源码名>（提升局部带 __<n>
// 去重后缀、参数、循环条目）、__live___loop#<n>_<角色> /
// __live___match#<n>（循环/匹配内部槽位，确定性内部名）、
// __await_task_<k>（被等任务槽）。其余形态（含随机后缀）即不可溯源。
bool coro_frame_field_traceable(const std::string& name) {
  static const char* kFixed[] = {"__state", "__task", "__err_code",
                                 "__err_msg", "__cancelled", "__home_sched",
                                 "__result"};
  for (const char* f : kFixed)
    if (name == f) return true;
  if (name.rfind("__await_task_", 0) == 0) {
    if (name.size() == 13) return false;
    for (size_t i = 13; i < name.size(); ++i)
      if (name[i] < '0' || name[i] > '9') return false;
    return true;
  }
  if (name.rfind("__live_", 0) != 0) return false;
  std::string rest = name.substr(7);
  if (rest.empty()) return false;
  // 内部槽位：__loop#<n>_<角色> / __match#<n>。
  if (rest.rfind("__loop#", 0) == 0 || rest.rfind("__match#", 0) == 0) {
    size_t hash = rest.find('#');
    size_t i = hash + 1;
    if (i >= rest.size()) return false;
    size_t digits = 0;
    while (i < rest.size() && rest[i] >= '0' && rest[i] <= '9') {
      ++i;
      ++digits;
    }
    if (digits == 0) return false;
    for (; i < rest.size(); ++i) {
      unsigned char c = static_cast<unsigned char>(rest[i]);
      if (!(c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c >= 0x80))
        return false;
    }
    return true;
  }
  // 源码变量名：可选末尾 __<n> 去重后缀；余下每字节须为字母/数字/_
  // 或非 ASCII（中文名按 UTF-8 字节计）。
  size_t end = rest.size();
  size_t us = rest.rfind("__");
  if (us != std::string::npos && us + 2 < rest.size()) {
    bool all_digits = true;
    for (size_t i = us + 2; i < rest.size(); ++i)
      if (rest[i] < '0' || rest[i] > '9') all_digits = false;
    if (all_digits) end = us;
  }
  if (end == 0) return false;
  for (size_t i = 0; i < end; ++i) {
    unsigned char c = static_cast<unsigned char>(rest[i]);
    if (!(c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c >= 0x80))
      return false;
  }
  return true;
}

void test_coro_frame_field_names_traceable() {
  // 正向：单等待、双等待、循环内等待三程序的全部帧字段均可溯源。
  {
    Builder b;
    IrPipeline r = coro_single_await_program(b);
    check(r.ok && r.verified, "coro_traceable_single_pipeline", r.detail);
    if (r.ok) {
      const IrClass* frame =
          coro_find_class(*r.module, "示例.主窗口.取标题$Frame");
      check(frame != nullptr, "coro_traceable_single_frame_exists", r.dump);
      if (frame != nullptr)
        for (const IrField& f : frame->fields)
          check(coro_frame_field_traceable(f.name),
                "coro_traceable_single_field_" + f.name, r.dump);
    }
  }
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    ClassDecl* c = b.klass("主窗口");
    std::vector<AstStmt*> body;
    body.push_back(b.var_decl("t1", coro_task_tref(b, "文本")));
    body.push_back(b.var_decl("t2", coro_task_tref(b, "文本")));
    body.push_back(b.var_decl("x", b.tref("文本"),
                              coro_await(b, b.ident("t1"))));
    body.push_back(b.var_decl("y", b.tref("文本"),
                              coro_await(b, b.ident("t2"))));
    body.push_back(b.ret());
    c->members.push_back(coro_async_method(b, "取两标题", b.tref("空"),
                                           b.block(std::move(body))));
    cu->classes.push_back(c);
    BindingTable bindings;
    IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
    check(r.ok && r.verified, "coro_traceable_double_pipeline", r.detail);
    if (r.ok) {
      const IrClass* frame =
          coro_find_class(*r.module, "示例.主窗口.取两标题$Frame");
      check(frame != nullptr, "coro_traceable_double_frame_exists", r.dump);
      if (frame != nullptr)
        for (const IrField& f : frame->fields)
          check(coro_frame_field_traceable(f.name),
                "coro_traceable_double_field_" + f.name, r.dump);
    }
  }
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    ClassDecl* c = b.klass("主窗口");
    std::vector<AstStmt*> loop_body;
    loop_body.push_back(b.var_decl("x", b.tref("文本"),
                                   coro_await(b, b.ident("t"))));
    loop_body.push_back(
        b.expr_stmt(b.call(b.ident("文本"), "输出", {b.ident("x")})));
    auto* loop = b.mk<LoopStmt>();
    loop->kind = LoopKind::Count;
    loop->var_name = "i";
    loop->start = b.lit(0);
    loop->end = b.lit(3);
    loop->step = b.lit(1);
    loop->body = b.block(std::move(loop_body));
    std::vector<AstStmt*> body;
    body.push_back(b.var_decl("t", coro_task_tref(b, "文本")));
    body.push_back(loop);
    body.push_back(b.ret());
    c->members.push_back(coro_async_method(b, "循环取标题", b.tref("空"),
                                           b.block(std::move(body))));
    cu->classes.push_back(c);
    BindingTable bindings;
    IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
    check(r.ok && r.verified, "coro_traceable_loop_pipeline", r.detail);
    if (r.ok) {
      const IrClass* frame =
          coro_find_class(*r.module, "示例.主窗口.循环取标题$Frame");
      check(frame != nullptr, "coro_traceable_loop_frame_exists", r.dump);
      if (frame != nullptr)
        for (const IrField& f : frame->fields)
          check(coro_frame_field_traceable(f.name),
                "coro_traceable_loop_field_" + f.name, r.dump);
    }
  }
  // 负向：含源码标识符不可能含的字符（#、$、- 等）或未知前缀、空名
  // 的形态均不可溯源。注意 `__live_问候__a1b2c3` 与
  // `__live_问候_1700000000` 不在此列——它们可解析为源码变量名
  // `问候__a1b2c3` / `问候_1700000000`（合法标识符），故可溯源。
  check(!coro_frame_field_traceable("__live_问候#1"),
        "coro_traceable_rejects_hash");
  check(!coro_frame_field_traceable("__live_问候$0"),
        "coro_traceable_rejects_dollar");
  check(!coro_frame_field_traceable("__live_foo-bar"),
        "coro_traceable_rejects_dash");
  check(!coro_frame_field_traceable("__tmp_0"),
        "coro_traceable_rejects_unknown_prefix");
  check(!coro_frame_field_traceable("__await_task_x"),
        "coro_traceable_rejects_nonnumeric_await");
  check(!coro_frame_field_traceable("__live_"),
        "coro_traceable_rejects_empty_live");
}

void test_coro_hot_start_emits_task_new() {
  // 热启动（设计稿 §6.6）：调用点发 td_task_new + 同步 Call 入口函数；
  // 被调的异步方法本身也是状态机（单段，无等待）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(
      coro_async_method(b, "取数", b.tref("整数"),
                        b.block1(b.ret(b.lit(1)))));
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("x", b.tref("整数"),
                            coro_await(b, b.call(b.this_expr(), "取数"))));
  body.push_back(b.ret());
  c->members.push_back(
      coro_async_method(b, "用数", b.tref("空"), b.block(std::move(body))));
  cu->classes.push_back(c);
  BindingTable bindings;
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok && r.verified, "coro_hot_start_pipeline", r.detail);
  if (!r.ok) return;
  const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.用数");
  check(fn != nullptr, "coro_hot_start_fn_exists", r.dump);
  if (fn == nullptr) return;
  check(coro_has_native(*fn, "td_task_new"), "coro_hot_start_emits_task_new",
        r.dump);
  check(coro_has_call(*fn, "示例.主窗口.取数"),
        "coro_hot_start_calls_entry_sync", r.dump);
  // 参数进帧的 StoreField 须标被调方法的帧类（调用方帧类布局不同，
  // class_name 错即后端按错偏移读写）。
  bool frame_class_ok = false;
  for (const IrBasicBlock& bb : fn->blocks)
    for (const IrInstruction& in : bb.instructions)
      if (in.op == IrOp::StoreField &&
          in.field_name == "__live_本对象" &&
          in.class_name == "示例.主窗口.取数$Frame")
        frame_class_ok = true;
  check(frame_class_ok, "coro_hot_start_param_store_frame_class", r.dump);
  const IrFunction* callee = coro_find_fn(*r.module, "示例.主窗口.取数");
  check(callee != nullptr && callee->is_state_machine &&
            callee->state_machine_segments == 1,
        "coro_hot_start_callee_is_single_segment_state_machine", r.dump);
}

// D-55：同步静态调用的 IR 符号名只拼一次。`主窗口.取数()` 须降为
// `call 示例.主窗口.取数`，不得出现 `示例.主窗口.取数.取数`；与热启动
// 路径（lower_async_call）同款符号。对照：同一方法（取数）的热启动
// 调用符号不变。
void test_static_call_symbol_single_name_d55() {
  // 1. 同步静态调用。
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    ClassDecl* c = b.klass("主窗口");
    MethodDecl* get = b.method("取数", {}, b.tref("整数"),
                               b.block1(b.ret(b.lit(42))));
    get->annotations.push_back(b.annotation("静态"));
    c->members.push_back(get);
    std::vector<AstStmt*> body;
    body.push_back(b.var_decl("x", b.tref("整数"),
                              b.call(b.ident("主窗口"), "取数")));
    body.push_back(b.ret(b.ident("x")));
    c->members.push_back(b.method("用数", {}, b.tref("整数"),
                                  b.block(std::move(body))));
    cu->classes.push_back(c);
    BindingTable bindings;
    IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
    check(r.ok && r.verified, "d55_static_call_pipeline", r.detail);
    if (!r.ok) return;
    const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.用数");
    check(fn != nullptr, "d55_static_call_fn_exists", r.dump);
    if (fn == nullptr) return;
    check(coro_has_call(*fn, "示例.主窗口.取数"),
          "d55_static_call_symbol_single", r.dump);
    // 全模块不得出现拼两遍的符号。
    bool doubled = false;
    for (const IrFunction& f : r.module->functions)
      for (const IrBasicBlock& bb : f.blocks)
        for (const IrInstruction& in : bb.instructions)
          if (in.symbol == "示例.主窗口.取数.取数") doubled = true;
    check(!doubled, "d55_static_call_no_doubled_symbol", r.dump);
  }
  // 2. 对照：同一方法（取数）的热启动调用符号不变。
  {
    Builder b;
    AstCompilationUnit* cu = b.unit("示例");
    ClassDecl* c = b.klass("主窗口");
    c->members.push_back(
        coro_async_method(b, "取数", b.tref("整数"),
                          b.block1(b.ret(b.lit(1)))));
    std::vector<AstStmt*> body;
    body.push_back(b.var_decl("x", b.tref("整数"),
                              coro_await(b, b.call(b.this_expr(), "取数"))));
    body.push_back(b.ret());
    c->members.push_back(
        coro_async_method(b, "用数", b.tref("空"), b.block(std::move(body))));
    cu->classes.push_back(c);
    BindingTable bindings;
    IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
    check(r.ok && r.verified, "d55_hot_start_control_pipeline", r.detail);
    if (!r.ok) return;
    const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.用数");
    check(fn != nullptr, "d55_hot_start_control_fn_exists", r.dump);
    if (fn == nullptr) return;
    check(coro_has_call(*fn, "示例.主窗口.取数"),
          "d55_hot_start_control_symbol_unchanged", r.dump);
  }
}

// D-53 定案（第 4 阶段 C5）：`td_task_await_register` 返回 T 的调用
// 约定——非浮点 T 用 `td_task_await_register`（x0）；f32 用
// `td_task_await_register_f32`（s0）；f64 用
// `td_task_await_register_f64`（d0）。每种 T 一个程序：单 `等待` 的
// 异步方法，断言两处登记点（段尾 + 恢复块）的符号一致，且无其它
// await_register 符号。
IrPipeline coro_await_typed_program(Builder& b, const std::string& elem) {
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("t", coro_task_tref(b, elem)));
  body.push_back(
      b.var_decl("x", b.tref(elem.c_str()), coro_await(b, b.ident("t"))));
  body.push_back(b.ret());
  c->members.push_back(
      coro_async_method(b, "取数", b.tref("空"), b.block(std::move(body))));
  cu->classes.push_back(c);
  BindingTable bindings;
  return run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
}

void test_coro_await_register_symbol_by_result_type() {
  struct Case {
    const char* elem;
    const char* symbol;
  };
  const Case cases[] = {
      {"文本", "td_task_await_register"},
      {"整数", "td_task_await_register"},
      {"单精度", "td_task_await_register_f32"},
      {"双精度", "td_task_await_register_f64"},
  };
  for (const Case& c : cases) {
    Builder b;
    IrPipeline r = coro_await_typed_program(b, c.elem);
    check(r.ok && r.verified, "coro_await_register_symbol_pipeline",
          r.detail);
    if (!r.ok) continue;
    const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.取数");
    check(fn != nullptr, "coro_await_register_symbol_fn_exists", r.dump);
    if (fn == nullptr) continue;
    size_t n = 0;
    bool other = false;
    for (const IrBasicBlock& bb : fn->blocks)
      for (const IrInstruction& in : bb.instructions)
        if (in.op == IrOp::CallNative &&
            in.symbol.rfind("td_task_await_register", 0) == 0) {
          if (in.symbol == c.symbol) {
            ++n;
          } else {
            other = true;
          }
        }
    check(n == 2, "coro_await_register_symbol_two_sites", r.dump);
    check(!other, "coro_await_register_symbol_no_other", r.dump);
  }
}

// D-58/D-62（第 4 阶段 C6）：帧 `__result` 在固定前缀之后；
// `等待` 的保存（被等任务 + 已提升局部）与置段号在登记之前；
// 慢速路径只剩 Suspend，不再写帧。
void test_coro_await_save_before_register() {
  Builder b;
  IrPipeline r = coro_single_await_program(b);
  check(r.ok && r.verified, "coro_await_save_before_register_pipeline",
        r.detail);
  if (!r.ok) return;
  const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.取标题");
  check(fn != nullptr, "coro_await_save_before_register_fn_exists", r.dump);
  if (fn == nullptr) return;
  // 按块顺序线性扫描：第一个 td_task_await_register 之前须已出现
  // __state 与 __await_task_0 的 StoreField。
  bool saw_state = false, saw_await_task = false, saw_register = false;
  bool order_ok = false;
  for (const IrBasicBlock& bb : fn->blocks) {
    for (const IrInstruction& in : bb.instructions) {
      if (in.op == IrOp::StoreField && in.field_name == "__state")
        saw_state = true;
      if (in.op == IrOp::StoreField && in.field_name == "__await_task_0")
        saw_await_task = true;
      if (in.op == IrOp::CallNative &&
          in.symbol.rfind("td_task_await_register", 0) == 0) {
        saw_register = true;
        order_ok = saw_state && saw_await_task;
        break;
      }
    }
    if (saw_register) break;
  }
  check(saw_register, "coro_await_save_before_register_found", r.dump);
  check(order_ok, "coro_await_save_before_register_order", r.dump);
  // 慢速路径（以 Suspend 结尾的块）不再写帧：只有 Suspend。
  bool slow_ok = false;
  for (const IrBasicBlock& bb : fn->blocks) {
    if (!bb.instructions.empty() &&
        bb.instructions.back().op == IrOp::Suspend) {
      slow_ok = coro_count_op_in_block(bb, IrOp::StoreField) == 0;
    }
  }
  check(slow_ok, "coro_await_slow_path_no_frame_store", r.dump);
  // D-58：__result 在 __home_sched 之后；void T（取标题返回 空）
  // 也占一个哑槽位（字段存在）。
  const IrClass* frame =
      coro_find_class(*r.module, "示例.主窗口.取标题$Frame");
  check(frame != nullptr, "coro_await_save_before_register_frame_exists",
        r.dump);
  if (frame == nullptr) return;
  int home_idx = -1, result_idx = -1;
  for (size_t i = 0; i < frame->fields.size(); ++i) {
    if (frame->fields[i].name == "__home_sched") home_idx = (int)i;
    if (frame->fields[i].name == "__result") result_idx = (int)i;
  }
  check(result_idx > home_idx && home_idx >= 0,
        "coro_frame_result_after_prefix", r.dump);
}

// D-59/D-61（第 4 阶段 C6）：@异步方法(独立线程=真) 的调用点发
// td_task_new_dedicated（不是 td_task_new）；热启动调用点发
// td_task_finish（终态则释放帧）。
void test_coro_hot_start_dedicated_and_finish() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  // 独立线程的异步方法。
  MethodDecl* ded = b.method("取数", {}, b.tref("整数"),
                             b.block1(b.ret(b.lit(1))));
  {
    AnnotationArg arg;
    arg.name = "独立线程";
    auto* lit = b.mk<BoolLiteral>();
    lit->value = true;
    arg.value = lit;
    ded->annotations.push_back(b.annotation("异步方法", {arg}));
  }
  c->members.push_back(ded);
  // 普通异步方法。
  c->members.push_back(coro_async_method(b, "取常数", b.tref("整数"),
                                        b.block1(b.ret(b.lit(2)))));
  std::vector<AstStmt*> body1;
  body1.push_back(b.var_decl("x", b.tref("整数"),
                             coro_await(b, b.call(b.this_expr(), "取数"))));
  body1.push_back(b.ret());
  c->members.push_back(
      coro_async_method(b, "用数", b.tref("空"), b.block(std::move(body1))));
  std::vector<AstStmt*> body2;
  body2.push_back(b.var_decl("y", b.tref("整数"),
                             coro_await(b, b.call(b.this_expr(), "取常数"))));
  body2.push_back(b.ret());
  c->members.push_back(
      coro_async_method(b, "用数二", b.tref("空"), b.block(std::move(body2))));
  cu->classes.push_back(c);
  BindingTable bindings;
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok && r.verified, "coro_hot_start_dedicated_pipeline", r.detail);
  if (!r.ok) return;
  const IrFunction* ded_caller = coro_find_fn(*r.module, "示例.主窗口.用数");
  check(ded_caller != nullptr, "coro_hot_start_dedicated_fn_exists",
        r.dump);
  if (ded_caller != nullptr) {
    check(coro_has_native(*ded_caller, "td_task_new_dedicated"),
          "coro_hot_start_dedicated_emits_new_dedicated", r.dump);
    check(!coro_has_native(*ded_caller, "td_task_new"),
          "coro_hot_start_dedicated_no_plain_new", r.dump);
    check(coro_has_native(*ded_caller, "td_task_finish"),
          "coro_hot_start_dedicated_emits_finish", r.dump);
  }
  const IrFunction* plain_caller =
      coro_find_fn(*r.module, "示例.主窗口.用数二");
  check(plain_caller != nullptr, "coro_hot_start_plain_fn_exists", r.dump);
  if (plain_caller != nullptr) {
    check(coro_has_native(*plain_caller, "td_task_new"),
          "coro_hot_start_plain_emits_new", r.dump);
    check(!coro_has_native(*plain_caller, "td_task_new_dedicated"),
          "coro_hot_start_plain_no_dedicated_new", r.dump);
    check(coro_has_native(*plain_caller, "td_task_finish"),
          "coro_hot_start_plain_emits_finish", r.dump);
  }
}

// 第 4 阶段 C7：任务<T> API 接线 + 恢复块重登记后检查。
// stdlib/任务.t 的测试版声明（IR 单元测试不加载 stdlib；与
// tests/sema/test_sema.cpp 的 task_class_decl 同款，方法均为占位形态）。
ClassDecl* coro_task_class_decl(Builder& b) {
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

// D-INT-102：任务<…> 类型活动字段在 native 方法里读写时，载体字段
// 重定向的签名须为 "J"（原生句柄），且 IR 校验器（TD-I-105）须放行。
// 旧行为：ir_type_descriptor(Task) 返 ""，重定向 intern 空签名、
// 载体跳过该字段，运行时 GetFieldID 查不到（bad name/sig id）、
// get 返 0，调用点随后空引用 panic（V-C3：开始长任务 main.t:182
// `如果 本对象.长任务外.是否完成 则`）。
void test_activity_task_field_carrier_sig_j() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  AstCompilationUnit* cu_lib = b.unit("结绳.安卓");
  ClassDecl* act = b.klass("活动");
  cu_lib->classes.push_back(act);
  AstCompilationUnit* cu = b.unit("示例");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  cu->classes.push_back(coro_task_class_decl(b));
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  VarDecl* task_decl = b.var_decl("长任务外", coro_task_tref(b, "空"));
  task_decl->is_field = true;
  c->members.push_back(task_decl);
  // 异步方法：长任务等待者(): 空（体为空返回；调用点返回任务<空>）。
  c->members.push_back(coro_async_method(
      b, "长任务等待者", b.tref("空"), b.block1(b.ret())));
  // 同步方法：本对象.长任务外 = 长任务等待者();
  //           变量 完成 = 本对象.长任务外.是否完成;
  auto* call_task = b.call(b.this_expr(), "长任务等待者");
  auto* assign = b.mk<BinaryExpr>();
  assign->op = BinaryOp::Assign;
  assign->lhs = b.field(b.this_expr(), "长任务外");
  assign->rhs = call_task;
  auto* read_done = b.var_decl(
      "完成", b.tref("逻辑型"),
      b.field(b.field(b.this_expr(), "长任务外"), "是否完成"));
  c->members.push_back(b.method(
      "开始长任务", {}, nullptr,
      b.block({b.expr_stmt(assign), read_done})));
  cu->classes.push_back(c);
  IrPipeline r = run_ir_pipeline(
      b, {{cu_lib, "活动.t"}, {cu, "主.t"}}, bindings);
  check(r.ok, "activity_task_field_carrier_sig_j", r.detail);
  if (!r.ok) return;
  check(r.verified, "activity_task_field_carrier_sig_j_verify", r.detail);
  check(r.dump.find("td_activity_field_get") != std::string::npos,
        "activity_task_field_carrier_sig_j_get", r.detail);
  check(r.dump.find("td_activity_field_set") != std::string::npos,
        "activity_task_field_carrier_sig_j_set", r.detail);
  // 两处重定向的签名操作数（字符串表 id）须解析为 "J"。
  bool saw_get = false, saw_set = false;
  for (const IrFunction& fn : r.module->functions) {
    for (const IrBasicBlock& bb : fn.blocks) {
      for (const IrInstruction& in : bb.instructions) {
        if (in.op != IrOp::CallNative) continue;
        if (in.symbol != "td_activity_field_get" &&
            in.symbol != "td_activity_field_set")
          continue;
        if (in.operands.size() < 2 ||
            in.operands[1].kind != IrValue::Kind::ConstInt)
          continue;
        int64_t id = in.operands[1].int_value;
        if (id < 0 ||
            id >= static_cast<int64_t>(r.module->string_table.size()))
          continue;
        if (r.module->string_table[static_cast<size_t>(id)] == "J") {
          if (in.symbol == "td_activity_field_get") saw_get = true;
          if (in.symbol == "td_activity_field_set") saw_set = true;
        }
      }
    }
  }
  check(saw_get, "activity_task_field_carrier_sig_j_get_sig", r.detail);
  check(saw_set, "activity_task_field_carrier_sig_j_set_sig", r.detail);
}

// 前置声明：定义在下方 C8 一节（coro_task_group_class_decl /
// coro_create）；D-INT-102 的测试只用 coro_task_class_decl（已定义
// 在上），故此处只补这两枚。
ClassDecl* coro_task_group_class_decl(Builder& b);
CreateExpr* coro_create(Builder& b, const std::string& name);

// B2-3/B2-6 (S4-B2-3 (a), S4-B2-6 (a))：载体字段描述符通用规则——
// D-INT-110 的限定名分支（"结绳.安卓.任务组" -> J）由 IrType 的 DEX
// 形态标志取代：有 DEX 形态的类（@指代类绑定类）保持 L 描述符，纯
// 原生类（stdlib 纯原生类、用户自定类）以 J 存放原生对象指针；任务<T>
// 种分支不动。本测试断言四种字段（读、写各一处，重定向签名按字段名
// 取）：
//   当前组 : 任务组（stdlib 纯原生）-> J（D-INT-110 原断言；
//     旧行为：ir_carrier_field_descriptor 对 Class 型落到
//     ir_type_descriptor，得悬空的 "L结绳/安卓/任务组;"，运行时
//     GetFieldID 查不到、get 返 0，第 273 行读到空接收者调 .启动 即
//     CheckNull trap → td_panic_null → SIGABRT，V-G3）；
//   数据 : 用户数据（用户自定类）-> J；
//   权限 : 权限结果（stdlib 纯原生）-> J；
//   意图 : Intent（@指代类绑定类）-> "Landroid/content/Intent;"。
// 旧行为：除任务组外，纯原生类得悬空 L 描述符（DEVIATIONS D-80）。
void test_activity_task_group_field_carrier_sig_j() {
  Builder b;
  BindingTable bindings = make_java_bindings();
  AstCompilationUnit* cu_lib = b.unit("结绳.安卓");
  ClassDecl* act = b.klass("活动");
  cu_lib->classes.push_back(act);
  cu_lib->classes.push_back(coro_task_class_decl(b));
  cu_lib->classes.push_back(coro_task_group_class_decl(b));
  cu_lib->classes.push_back(b.klass("权限结果"));
  // @指代类绑定类（tests/sema 的 WebView 形态）：包名 android.content
  // + 类 Intent + @指代类("android.content.Intent")。
  AstCompilationUnit* cu_intent = b.unit("android.content");
  ClassDecl* intent_cls = b.klass("Intent");
  AnnotationArg intent_arg;
  intent_arg.value = b.lit_str("android.content.Intent");
  intent_cls->annotations.push_back(b.annotation("指代类", {intent_arg}));
  cu_intent->classes.push_back(intent_cls);
  AstCompilationUnit* cu = b.unit("示例");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  auto* imp2 = b.mk<ImportDecl>();
  imp2->target = "android.content";
  imp2->is_symbol = false;
  cu->imports.push_back(imp2);
  ClassDecl* user_data = b.klass("用户数据");
  cu->classes.push_back(user_data);
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  VarDecl* group_decl = b.var_decl("当前组", b.tref("任务组"));
  group_decl->is_field = true;
  c->members.push_back(group_decl);
  VarDecl* data_decl = b.var_decl("数据", b.tref("用户数据"));
  data_decl->is_field = true;
  c->members.push_back(data_decl);
  VarDecl* perm_decl = b.var_decl("权限", b.tref("权限结果"));
  perm_decl->is_field = true;
  c->members.push_back(perm_decl);
  VarDecl* intent_decl = b.var_decl("意图", b.tref("Intent"));
  intent_decl->is_field = true;
  c->members.push_back(intent_decl);
  // 同步方法：本对象.当前组 = 创建 任务组();
  //           本对象.当前组.取消全部();
  auto* create_group = coro_create(b, "任务组");
  auto* assign = b.mk<BinaryExpr>();
  assign->op = BinaryOp::Assign;
  assign->lhs = b.field(b.this_expr(), "当前组");
  assign->rhs = create_group;
  auto* cancel = b.expr_stmt(
      b.call(b.field(b.this_expr(), "当前组"), "取消全部"));
  c->members.push_back(b.method(
      "组取消演示开始", {}, nullptr,
      b.block({b.expr_stmt(assign), cancel})));
  // 同步方法：设字段(数: 用户数据, 权: 权限结果, 意: Intent)——
  // 三字段各写一次、各读一次（读进同类型局部变量）。
  auto assign_field = [&](const std::string& field, const char* param) {
    auto* a = b.mk<BinaryExpr>();
    a->op = BinaryOp::Assign;
    a->lhs = b.field(b.this_expr(), field);
    a->rhs = b.ident(param);
    return b.expr_stmt(a);
  };
  std::vector<Param> set_params;
  set_params.push_back(b.param("数", b.tref("用户数据")));
  set_params.push_back(b.param("权", b.tref("权限结果")));
  set_params.push_back(b.param("意", b.tref("Intent")));
  c->members.push_back(b.method(
      "设字段", std::move(set_params), nullptr,
      b.block({assign_field("数据", "数"), assign_field("权限", "权"),
               assign_field("意图", "意"),
               b.var_decl("读数", b.tref("用户数据"),
                          b.field(b.this_expr(), "数据")),
               b.var_decl("读权", b.tref("权限结果"),
                          b.field(b.this_expr(), "权限")),
               b.var_decl("读意", b.tref("Intent"),
                          b.field(b.this_expr(), "意图"))})));
  cu->classes.push_back(c);
  IrPipeline r = run_ir_pipeline(
      b, {{cu_lib, "活动.t"}, {cu_intent, "Intent.t"}, {cu, "主.t"}},
      bindings);
  check(r.ok, "activity_task_group_field_carrier_sig_j", r.detail);
  if (!r.ok) return;
  check(r.verified, "activity_task_group_field_carrier_sig_j_verify",
        r.detail);
  check(r.dump.find("td_activity_field_get") != std::string::npos,
        "activity_task_group_field_carrier_sig_j_get", r.detail);
  check(r.dump.find("td_activity_field_set") != std::string::npos,
        "activity_task_group_field_carrier_sig_j_set", r.detail);
  // 重定向的签名操作数（字符串表 id）按字段名取：操作数 0 是字段名、
  // 操作数 1 是签名。纯原生类须为 "J"，绑定类须为其实 L 描述符。
  std::map<std::string, std::string> get_sig, set_sig;
  for (const IrFunction& fn : r.module->functions) {
    for (const IrBasicBlock& bb : fn.blocks) {
      for (const IrInstruction& in : bb.instructions) {
        if (in.op != IrOp::CallNative) continue;
        if (in.symbol != "td_activity_field_get" &&
            in.symbol != "td_activity_field_set")
          continue;
        if (in.operands.size() < 2 ||
            in.operands[0].kind != IrValue::Kind::ConstInt ||
            in.operands[1].kind != IrValue::Kind::ConstInt)
          continue;
        int64_t nid = in.operands[0].int_value;
        int64_t sid = in.operands[1].int_value;
        if (nid < 0 || sid < 0 ||
            nid >= static_cast<int64_t>(r.module->string_table.size()) ||
            sid >= static_cast<int64_t>(r.module->string_table.size()))
          continue;
        (in.symbol == "td_activity_field_get" ? get_sig : set_sig)
            [r.module->string_table[static_cast<size_t>(nid)]] =
                r.module->string_table[static_cast<size_t>(sid)];
      }
    }
  }
  check(get_sig["当前组"] == "J",
        "activity_task_group_field_carrier_sig_j_get_任务组", r.detail);
  check(set_sig["当前组"] == "J",
        "activity_task_group_field_carrier_sig_j_set_任务组", r.detail);
  check(get_sig["数据"] == "J", "carrier_sig_general_get_用户类",
        r.detail);
  check(set_sig["数据"] == "J", "carrier_sig_general_set_用户类",
        r.detail);
  check(get_sig["权限"] == "J", "carrier_sig_general_get_权限结果",
        r.detail);
  check(set_sig["权限"] == "J", "carrier_sig_general_set_权限结果",
        r.detail);
  check(get_sig["意图"] == "Landroid/content/Intent;",
        "carrier_sig_general_get_绑定类", r.detail);
  check(set_sig["意图"] == "Landroid/content/Intent;",
        "carrier_sig_general_set_绑定类", r.detail);
}

size_t coro_count_native_symbol(const IrFunction& fn,
                                const std::string& symbol) {
  size_t n = 0;
  for (const IrBasicBlock& bb : fn.blocks)
    for (const IrInstruction& in : bb.instructions)
      if (in.op == IrOp::CallNative && in.symbol == symbol) ++n;
  return n;
}

size_t coro_count_frame_field_load(const IrFunction& fn,
                                   const std::string& field) {
  size_t n = 0;
  for (const IrBasicBlock& bb : fn.blocks)
    for (const IrInstruction& in : bb.instructions)
      if (in.op == IrOp::LoadField && in.field_name == field) ++n;
  return n;
}

void test_coro_task_api_lowers_to_runtime() {
  // C7：六个任务 API 成员（取消/是否完成/是否成功/是否取消/错误码/
  // 错误信息）降为运行时观测接口调用，不再走通用虚调用（C7 前实测
  // 报 TD-I-102“方法 '是否完成' 不在类 '' 的虚表中”）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(coro_task_class_decl(b));
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("t", coro_task_tref(b, "文本")));
  body.push_back(b.var_decl("ok", b.tref("逻辑型"),
                            b.call(b.ident("t"), "取消")));
  body.push_back(b.var_decl("d", b.tref("逻辑型"),
                            b.field(b.ident("t"), "是否完成")));
  body.push_back(b.var_decl("s", b.tref("逻辑型"),
                            b.field(b.ident("t"), "是否成功")));
  body.push_back(b.var_decl("x", b.tref("逻辑型"),
                            b.field(b.ident("t"), "是否取消")));
  body.push_back(b.var_decl("e", b.tref("整数"),
                            b.field(b.ident("t"), "错误码")));
  body.push_back(b.var_decl("m", b.tref("文本"),
                            b.field(b.ident("t"), "错误信息")));
  body.push_back(b.ret());
  c->members.push_back(
      b.method("查任务", {}, b.tref("空"), b.block(std::move(body))));
  cu->classes.push_back(c);
  BindingTable bindings;
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok && r.verified, "coro_task_api_pipeline", r.detail);
  if (!r.ok) return;
  const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.查任务");
  check(fn != nullptr, "coro_task_api_fn_exists", r.dump);
  if (fn == nullptr) return;
  check(coro_count_native_symbol(*fn, "td_task_cancel") == 1,
        "coro_task_api_cancel_emits_native", r.dump);
  check(coro_count_native_symbol(*fn, "td_task_is_done") == 1,
        "coro_task_api_is_done_emits_native", r.dump);
  check(coro_count_native_symbol(*fn, "td_task_state") == 2,
        "coro_task_api_state_emits_native_twice", r.dump);
  check(coro_count_native_symbol(*fn, "td_task_error_code") == 1,
        "coro_task_api_error_code_emits_native", r.dump);
  check(coro_count_native_symbol(*fn, "td_task_error_message") == 1,
        "coro_task_api_error_message_emits_native", r.dump);
  check(coro_count_op(*fn, IrOp::CallVirtual) == 0,
        "coro_task_api_no_virtual_call", r.dump);
}

// D-INT-103：==/!= on 文本 is content equality (td_string_eq), not a
// pointer compare. td_string_from_utf8 allocates a fresh TdString per
// call, so two occurrences of the same literal are different pointers
// and the generic IrOp::Eq pointer compare is always false — V-C4's
// `任务.错误信息 == "演示错误"` can never pass under the old lowering
// (error code 42 propagated fine; only the message comparison failed).
void test_text_eq_string_eq() {
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  ClassDecl* c = b.klass("主窗口");
  std::vector<AstStmt*> body;
  body.push_back(b.var_decl("甲", b.tref("文本"), b.lit_str("演示错误")));
  body.push_back(b.var_decl("乙", b.tref("文本"), b.lit_str("演示错误")));
  body.push_back(b.var_decl(
      "同", b.tref("逻辑型"),
      java_binary(b, BinaryOp::Eq, b.ident("甲"), b.ident("乙"))));
  body.push_back(b.var_decl(
      "异", b.tref("逻辑型"),
      java_binary(b, BinaryOp::Ne, b.ident("甲"), b.ident("乙"))));
  body.push_back(b.ret());
  c->members.push_back(
      b.method("比较文本", {}, b.tref("空"), b.block(std::move(body))));
  cu->classes.push_back(c);
  BindingTable bindings;
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok && r.verified, "text_eq_pipeline", r.detail);
  if (!r.ok) return;
  const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.比较文本");
  check(fn != nullptr, "text_eq_fn_exists", r.dump);
  if (fn == nullptr) return;
  // Both == and != lower to td_string_eq (== direct, != negated).
  check(coro_count_native_symbol(*fn, "td_string_eq") == 2,
        "text_eq_two_string_eq_calls", r.dump);
  // No generic pointer compare remains for the Text comparisons
  // (old lowering would leave one IrOp::Eq and one IrOp::Ne here).
  check(coro_count_op(*fn, IrOp::Eq) == 0, "text_eq_no_pointer_eq",
        r.dump);
  check(coro_count_op(*fn, IrOp::Ne) == 0, "text_eq_no_pointer_ne",
        r.dump);
}

// 第 4 阶段 C8：任务组 API 接线（启动/全部完成/取消全部）+ 等待
// 组.全部完成 的降法形态。stdlib/任务.t 的测试版声明（IR 单元测试
// 不加载 stdlib；与 tests/sema/test_sema.cpp 的 task_class_decl 同款，
// 方法均为占位形态）。
ClassDecl* coro_task_group_class_decl(Builder& b) {
  ClassDecl* g = b.klass("任务组");
  auto add = [&](const std::string& name, std::vector<Param> params,
                 TypeRef* ret) {
    MethodDecl* m = b.method(name, std::move(params), ret, nullptr);
    m->is_placeholder = true;
    g->members.push_back(m);
  };
  add("启动", std::vector<Param>{b.param("调用", b.tref("对象"))},
      b.tref("空"));
  add("全部完成", {}, coro_task_tref(b, "空"));
  add("取消全部", {}, b.tref("空"));
  return g;
}

CreateExpr* coro_create(Builder& b, const std::string& name) {
  auto* e = b.mk<CreateExpr>();
  e->type = b.tref(name);
  return e;
}

void test_coro_task_group_lowers_to_runtime() {
  // C8：任务组的三个 API 成员（启动/全部完成/取消全部）降为运行时
  // 组接口调用，不再走通用虚调用（C8 前实测：占位方法不在虚表中，
  // 与 C7 的任务 API 同款 TD-I-102）。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(coro_task_class_decl(b));
  cu->classes.push_back(coro_task_group_class_decl(b));
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(coro_async_method(b, "取数", b.tref("整数"),
                                         b.block1(b.ret(b.lit(1)))));
  std::vector<AstStmt*> body;
  body.push_back(
      b.var_decl("组", b.tref("任务组"), coro_create(b, "任务组")));
  body.push_back(b.expr_stmt(b.call(
      b.ident("组"), "启动", {b.call(b.this_expr(), "取数")})));
  body.push_back(
      b.expr_stmt(b.call(b.ident("组"), "取消全部")));
  body.push_back(b.var_decl("全部", coro_task_tref(b, "空"),
                            b.call(b.ident("组"), "全部完成")));
  body.push_back(b.var_decl("d", b.tref("逻辑型"),
                            b.field(b.ident("全部"), "是否完成")));
  body.push_back(b.ret());
  c->members.push_back(
      coro_async_method(b, "流程", b.tref("空"), b.block(std::move(body))));
  cu->classes.push_back(c);
  BindingTable bindings;
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok && r.verified, "coro_task_group_pipeline", r.detail);
  if (!r.ok) return;
  const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.流程");
  check(fn != nullptr, "coro_task_group_fn_exists", r.dump);
  if (fn == nullptr) return;
  check(coro_count_native_symbol(*fn, "td_task_group_start") == 1,
        "coro_task_group_start_emits_native", r.dump);
  check(coro_count_native_symbol(*fn, "td_task_group_all_done") == 1,
        "coro_task_group_all_done_emits_native", r.dump);
  check(coro_count_native_symbol(*fn, "td_task_group_cancel_all") == 1,
        "coro_task_group_cancel_all_emits_native", r.dump);
  check(coro_count_native_symbol(*fn, "td_task_is_done") == 1,
        "coro_task_group_all_done_result_is_task", r.dump);
  check(coro_count_op(*fn, IrOp::CallVirtual) == 0,
        "coro_task_group_no_virtual_call", r.dump);
}

void test_coro_await_group_all_done() {
  // C8：`等待 组.全部完成()` 走同一挂起登记机制——段尾登记依赖 +
  // Suspend，2 段；全部完成 的调用本身降为 td_task_group_all_done。
  Builder b;
  AstCompilationUnit* cu = b.unit("示例");
  cu->classes.push_back(coro_task_class_decl(b));
  cu->classes.push_back(coro_task_group_class_decl(b));
  ClassDecl* c = b.klass("主窗口");
  c->members.push_back(coro_async_method(b, "取数", b.tref("整数"),
                                         b.block1(b.ret(b.lit(1)))));
  std::vector<AstStmt*> body;
  body.push_back(
      b.var_decl("组", b.tref("任务组"), coro_create(b, "任务组")));
  body.push_back(b.expr_stmt(b.call(
      b.ident("组"), "启动", {b.call(b.this_expr(), "取数")})));
  body.push_back(b.expr_stmt(
      coro_await(b, b.call(b.ident("组"), "全部完成"))));
  body.push_back(b.ret());
  c->members.push_back(
      coro_async_method(b, "等组", b.tref("空"), b.block(std::move(body))));
  cu->classes.push_back(c);
  BindingTable bindings;
  IrPipeline r = run_ir_pipeline(b, {{cu, "主.t"}}, bindings);
  check(r.ok && r.verified, "coro_await_group_all_done_pipeline",
        r.detail);
  if (!r.ok) return;
  const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.等组");
  check(fn != nullptr, "coro_await_group_all_done_fn_exists", r.dump);
  if (fn == nullptr) return;
  check(fn->is_state_machine, "coro_await_group_all_done_is_state_machine",
        r.dump);
  check(fn->state_machine_segments == 2,
        "coro_await_group_all_done_two_segments", r.dump);
  check(coro_count_op(*fn, IrOp::Suspend) == 1,
        "coro_await_group_all_done_one_suspend", r.dump);
  check(coro_has_native(*fn, "td_task_group_all_done"),
        "coro_await_group_all_done_emits_native", r.dump);
  check(coro_has_native(*fn, "td_task_group_start"),
        "coro_await_group_all_done_start_emits_native", r.dump);
  check(coro_has_native(*fn, "td_task_await_register"),
        "coro_await_group_all_done_registers_waiter", r.dump);
}

void test_coro_resume_block_checks_after_reregister() {
  // C7：恢复块在重登记之后再查取消/失败。慢速路径下，被等任务在
  // 等待者挂起后才失败/取消，恢复入口进恢复块时帧标志尚未写（写
  // 标志的是重登记本身）；只查登记前，等待者会在已失败/已取消态
  // 下继续跑 `等待` 后的代码。单等待程序的帧标志读数：段尾 1 次
  // + 恢复块登记前 1 次 + 恢复块登记后 1 次 = 各 3 次（C7 前为 2 次）。
  Builder b;
  IrPipeline r = coro_single_await_program(b);
  check(r.ok && r.verified, "coro_resume_post_register_pipeline",
        r.detail);
  if (!r.ok) return;
  const IrFunction* fn = coro_find_fn(*r.module, "示例.主窗口.取标题");
  check(fn != nullptr, "coro_resume_post_register_fn_exists", r.dump);
  if (fn == nullptr) return;
  check(coro_count_frame_field_load(*fn, "__cancelled") == 3,
        "coro_resume_post_register_cancelled_reads_3", r.dump);
  check(coro_count_frame_field_load(*fn, "__err_code") == 3,
        "coro_resume_post_register_err_code_reads_3", r.dump);
}

// 第 4 阶段 C9：权限任务形态降法（请求权限 的任务形态重载）。
// stdlib 活动.t 形态：申请权限完毕为 2 号事件；活动类含两形态
// 请求权限（逻辑型事件形态 + 任务<权限结果>任务形态）；结果类
// 权限结果（两逻辑型字段）与泛型类 任务<T>（coro_task_class_decl）。
// 演示类：异步方法 流程 内 `等待 请求权限(...)`（任务形态，请求码 1），
// 创建完毕事件块内 `变量 已发: 逻辑型 = 请求权限(...)`（事件形态，
// 请求码 2）——两形态同一模块共存。
void test_coro_permission_task_lowers_to_runtime() {
  Builder b;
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
       std::vector<Param>{b.param("权限名", b.tref("文本")),
                          b.param("已授予", b.tref("逻辑型")),
                          b.param("永久拒绝", b.tref("逻辑型"))});
  auto perm_bool = b.method(
      "请求权限",
      std::vector<Param>{b.param("权限名", b.tref("文本"))},
      b.tref("逻辑型"));
  perm_bool->is_placeholder = true;
  act->members.push_back(perm_bool);
  auto perm_task = b.method(
      "请求权限",
      std::vector<Param>{b.param("权限名", b.tref("文本"))},
      coro_task_tref(b, "权限结果"));
  perm_task->is_placeholder = true;
  act->members.push_back(perm_task);
  cu_lib->classes.push_back(act);
  ClassDecl* result = b.klass("权限结果");
  result->members.push_back(b.var_decl("已授予", b.tref("逻辑型")));
  result->members.push_back(b.var_decl("永久拒绝", b.tref("逻辑型")));
  cu_lib->classes.push_back(result);
  cu_lib->classes.push_back(coro_task_class_decl(b));

  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  std::vector<AstStmt*> fbody;
  auto* req = b.call(nullptr, "请求权限",
                     {b.lit_str("android.permission.CAMERA")});
  auto* await_expr = coro_await(b, req);
  fbody.push_back(b.var_decl("许可", b.tref("权限结果"), await_expr));
  fbody.push_back(b.ret());
  c->members.push_back(
      coro_async_method(b, "流程", b.tref("空"), b.block(std::move(fbody))));
  auto* eb_create = b.mk<EventBlockDecl>();
  eb_create->target = b.this_expr();
  eb_create->event_name = "创建完毕";
  std::vector<AstStmt*> cbody;
  cbody.push_back(b.var_decl(
      "已发", b.tref("逻辑型"),
      b.call(nullptr, "请求权限", {b.lit_str("android.permission.CAMERA")})));
  eb_create->body = b.block(std::move(cbody));
  c->members.push_back(eb_create);
  cu->classes.push_back(c);

  BindingTable bindings;
  IrPipeline r = run_ir_pipeline(b, {{cu_lib, "活动.t"}, {cu, "主.t"}},
                                 bindings);
  check(r.ok && r.verified, "coro_perm_task_pipeline", r.detail);
  if (!r.ok) return;
  // 两形态的 CallBuiltin：操作数均为 [接收者, 权限名, 事件号 2, 请求码]。
  int seen_task = 0, seen_event = 0;
  for (const IrFunction& fn : r.module->functions) {
    for (const IrBasicBlock& bb : fn.blocks) {
      for (const IrInstruction& in : bb.instructions) {
        if (in.op != IrOp::CallBuiltin) continue;
        if (in.symbol == "td_request_permission_task") {
          ++seen_task;
          check(in.operands.size() == 4, "coro_perm_task_operands",
                "got " + std::to_string(in.operands.size()));
          if (in.operands.size() == 4) {
            check(in.operands[2].kind == IrValue::Kind::ConstInt &&
                      in.operands[2].int_value == 2,
                  "coro_perm_task_event_no");
            check(in.operands[3].kind == IrValue::Kind::ConstInt &&
                      in.operands[3].int_value == 1,
                  "coro_perm_task_code");
            check(in.signature.params.size() == 4,
                  "coro_perm_task_signature");
          }
          check(in.result.type.kind == IrTypeKind::Task,
                "coro_perm_task_result_is_task");
        } else if (in.symbol == "td_request_permission") {
          ++seen_event;
          check(in.operands.size() == 4, "coro_perm_event_operands",
                "got " + std::to_string(in.operands.size()));
          if (in.operands.size() == 4) {
            check(in.operands[3].kind == IrValue::Kind::ConstInt &&
                      in.operands[3].int_value == 2,
                  "coro_perm_event_code");
          }
        }
      }
    }
  }
  check(seen_task == 1, "coro_perm_task_seen",
        "got " + std::to_string(seen_task));
  check(seen_event == 1, "coro_perm_event_seen",
        "got " + std::to_string(seen_event));
  // 任务形态同样触发载体（只调任务形态的程序全靠它出 DEX 转发）。
  bool has_task_ref = false;
  for (const std::string& ref : r.module->binding_refs)
    if (ref == "td_request_permission_task") has_task_ref = true;
  check(has_task_ref, "coro_perm_task_binding_ref");
  // 异步方法仍为 2 段状态机（单等待），任务形态调用不改变段数。
  const IrFunction* fn = coro_find_fn(*r.module, "示例.演示.主窗口.流程");
  check(fn != nullptr, "coro_perm_task_fn_exists", r.dump);
  if (fn != nullptr) {
    check(fn->is_state_machine, "coro_perm_task_is_state_machine", r.dump);
    check(fn->state_machine_segments == 2, "coro_perm_task_two_segments",
          r.dump);
    check(coro_count_op(*fn, IrOp::Suspend) == 1,
          "coro_perm_task_one_suspend", r.dump);
  }
}

// 第 4 阶段 C10：TTS 任务形态降法（TextToSpeech.朗读 的任务形态）。
// stdlib TextToSpeech.t 形态：TextToSpeech 类含占位方法
// 朗读(话语: 文本): 任务<空>；泛型类 任务<T>（coro_task_class_decl）。
// 演示类：字段 语音: TextToSpeech，异步方法 流程 内
// `等待 语音.朗读("你好")`——降为 CallBuiltin td_tts_speak_task，
// 操作数 [接收者, 话语]（无事件号/请求码，见 D-72）。
void test_coro_tts_speak_task_lowers_to_runtime() {
  Builder b;
  AstCompilationUnit* cu_lib = b.unit("android.speech.tts");
  ClassDecl* tts = b.klass("TextToSpeech");
  auto speak_task = b.method(
      "朗读",
      std::vector<Param>{b.param("话语", b.tref("文本"))},
      coro_task_tref(b, "空"));
  speak_task->is_placeholder = true;
  tts->members.push_back(speak_task);
  cu_lib->classes.push_back(tts);
  cu_lib->classes.push_back(coro_task_class_decl(b));

  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "android.speech.tts";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* c = b.klass("演示");
  c->members.push_back(b.var_decl("语音", b.tref("TextToSpeech")));
  std::vector<AstStmt*> fbody;
  auto* speak = b.call(b.field(b.this_expr(), "语音"), "朗读", {b.lit_str("你好")});
  fbody.push_back(b.expr_stmt(coro_await(b, speak)));
  fbody.push_back(b.ret());
  c->members.push_back(
      coro_async_method(b, "流程", b.tref("空"), b.block(std::move(fbody))));
  cu->classes.push_back(c);

  BindingTable bindings;
  IrPipeline r = run_ir_pipeline(b, {{cu_lib, "TextToSpeech.t"}, {cu, "主.t"}},
                                 bindings);
  check(r.ok && r.verified, "coro_tts_task_pipeline", r.detail);
  if (!r.ok) return;
  // CallBuiltin td_tts_speak_task：操作数恰为 [接收者, 话语]。
  int seen_task = 0;
  for (const IrFunction& fn : r.module->functions) {
    for (const IrBasicBlock& bb : fn.blocks) {
      for (const IrInstruction& in : bb.instructions) {
        if (in.op != IrOp::CallBuiltin) continue;
        if (in.symbol == "td_tts_speak_task") {
          ++seen_task;
          check(in.operands.size() == 2, "coro_tts_task_operands",
                "got " + std::to_string(in.operands.size()));
          check(in.signature.params.size() == 2,
                "coro_tts_task_signature");
          check(in.result.type.kind == IrTypeKind::Task,
                "coro_tts_task_result_is_task");
        }
      }
    }
  }
  check(seen_task == 1, "coro_tts_task_seen",
        "got " + std::to_string(seen_task));
  // 任务形态不触发载体（D-72）：binding_refs 里无此名——TTS 载体由
  // @code 的 new TextToSpeech / setOnUtteranceProgressListener 触发。
  bool has_task_ref = false;
  for (const std::string& ref : r.module->binding_refs)
    if (ref == "td_tts_speak_task") has_task_ref = true;
  check(!has_task_ref, "coro_tts_task_no_binding_ref");
  // 异步方法仍为 2 段状态机（单等待），任务形态调用不改变段数。
  const IrFunction* fn = coro_find_fn(*r.module, "示例.演示.演示.流程");
  check(fn != nullptr, "coro_tts_task_fn_exists", r.dump);
  if (fn != nullptr) {
    check(fn->is_state_machine, "coro_tts_task_is_state_machine", r.dump);
    check(fn->state_machine_segments == 2, "coro_tts_task_two_segments",
          r.dump);
    check(coro_count_op(*fn, IrOp::Suspend) == 1,
          "coro_tts_task_one_suspend", r.dump);
  }
}

// 第 4 阶段 B1-1：通知任务形态降法（活动.发送通知 的任务形态）。
// stdlib 活动.t 形态：活动类含占位方法
// 发送通知(标题: 文本, 正文: 文本): 任务<空>；泛型类 任务<T>
// （coro_task_class_decl）。演示类 主窗口 : 活动，异步方法 流程 内
// `等待 发送通知("标题", "正文")`——降为 CallBuiltin
// td_notify_post_task，操作数 [接收者, 标题, 正文]（无事件号/请求码，
// 见 D-81）。
void test_coro_notify_task_lowers_to_runtime() {
  Builder b;
  AstCompilationUnit* cu_lib = b.unit("结绳.安卓");
  ClassDecl* act = b.klass("活动");
  auto notify = b.method(
      "发送通知",
      std::vector<Param>{b.param("标题", b.tref("文本")),
                         b.param("正文", b.tref("文本"))},
      coro_task_tref(b, "空"));
  notify->is_placeholder = true;
  act->members.push_back(notify);
  cu_lib->classes.push_back(act);
  cu_lib->classes.push_back(coro_task_class_decl(b));

  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  std::vector<AstStmt*> fbody;
  auto* call = b.call(nullptr, "发送通知",
                      {b.lit_str("标题"), b.lit_str("正文")});
  fbody.push_back(b.expr_stmt(coro_await(b, call)));
  fbody.push_back(b.ret());
  c->members.push_back(
      coro_async_method(b, "流程", b.tref("空"), b.block(std::move(fbody))));
  cu->classes.push_back(c);

  BindingTable bindings;
  IrPipeline r = run_ir_pipeline(b, {{cu_lib, "活动.t"}, {cu, "主.t"}},
                                 bindings);
  check(r.ok && r.verified, "coro_notify_task_pipeline", r.detail);
  if (!r.ok) return;
  // CallBuiltin td_notify_post_task：操作数恰为 [接收者, 标题, 正文]。
  int seen_task = 0;
  for (const IrFunction& fn : r.module->functions) {
    for (const IrBasicBlock& bb : fn.blocks) {
      for (const IrInstruction& in : bb.instructions) {
        if (in.op != IrOp::CallBuiltin) continue;
        if (in.symbol == "td_notify_post_task") {
          ++seen_task;
          check(in.operands.size() == 3, "coro_notify_task_operands",
                "got " + std::to_string(in.operands.size()));
          check(in.signature.params.size() == 3,
                "coro_notify_task_signature");
          check(in.result.type.kind == IrTypeKind::Task,
                "coro_notify_task_result_is_task");
        }
      }
    }
  }
  check(seen_task == 1, "coro_notify_task_seen",
        "got " + std::to_string(seen_task));
  // 通知任务形态不触发载体（D-81）：binding_refs 里无此名——通知走
  // JNI，无新载体类/方法（DEX 零改动）。
  bool has_task_ref = false;
  for (const std::string& ref : r.module->binding_refs)
    if (ref == "td_notify_post_task") has_task_ref = true;
  check(!has_task_ref, "coro_notify_task_no_binding_ref");
  // 异步方法仍为 2 段状态机（单等待），任务形态调用不改变段数。
  const IrFunction* fn = coro_find_fn(*r.module, "示例.演示.主窗口.流程");
  check(fn != nullptr, "coro_notify_task_fn_exists", r.dump);
  if (fn != nullptr) {
    check(fn->is_state_machine, "coro_notify_task_is_state_machine",
          r.dump);
    check(fn->state_machine_segments == 2, "coro_notify_task_two_segments",
          r.dump);
    check(coro_count_op(*fn, IrOp::Suspend) == 1,
          "coro_notify_task_one_suspend", r.dump);
  }
}

// 第 4 阶段 E2-FIX：桥方法 CallBuiltin 须传接收者句柄（设计稿 §3.3；
// 与 td_request_permission_task 同款特殊分支形态，见
// ir_builder.cpp；E2 只做了 sema 决议、未进特殊分支时桥调用走通用
// 路径、只传显式实参，运行时入口拿不到 handle）。
// stdlib 活动.t 形态：活动类含 7 个桥占位方法（= ...）；结果类
// 触摸结果（x, y）/ 广播结果（动作, 意图）与泛型类 任务<T>
// （coro_task_class_decl）。演示类：异步方法 流程 内 7 个桥调用各
// 存为任务变量，再 `等待` 按键按下任务——降为 7 个 CallBuiltin
// td_bridge_next_*，操作数首个即接收者句柄。
void test_bridge_next_lowering_passes_receiver() {
  Builder b;
  AstCompilationUnit* cu_lib = b.unit("结绳.安卓");
  cu_lib->classes.push_back(b.klass("Intent"));
  ClassDecl* act = b.klass("活动");
  auto virt = [&](const std::string& name, std::vector<Param> params) {
    MethodDecl* m = b.method(name, std::move(params));
    m->annotations.push_back(b.annotation("虚拟事件"));
    m->is_placeholder = true;
    act->members.push_back(m);
  };
  virt("创建完毕", {});
  virt("按键按下", std::vector<Param>{b.param("按键码", b.tref("整数"))});
  virt("按键抬起", std::vector<Param>{b.param("按键码", b.tref("整数"))});
  virt("触摸按下",
       std::vector<Param>{b.param("x", b.tref("整数")),
                          b.param("y", b.tref("整数"))});
  virt("触摸抬起",
       std::vector<Param>{b.param("x", b.tref("整数")),
                          b.param("y", b.tref("整数"))});
  virt("获得广播",
       std::vector<Param>{b.param("动作", b.tref("文本")),
                          b.param("意图", b.tref("Intent"))});
  virt("网页加载完毕", std::vector<Param>{b.param("网址", b.tref("文本"))});
  auto add_bridge = [&](const std::string& name, std::vector<Param> params,
                        TypeRef* ret) {
    MethodDecl* m = b.method(name, std::move(params), ret);
    m->is_placeholder = true;
    act->members.push_back(m);
  };
  add_bridge("下一次按键按下", {}, coro_task_tref(b, "整数"));
  add_bridge("下一次按键抬起", {}, coro_task_tref(b, "整数"));
  add_bridge("下一次触摸按下", {}, coro_task_tref(b, "触摸结果"));
  add_bridge("下一次触摸抬起", {}, coro_task_tref(b, "触摸结果"));
  add_bridge("下一次广播",
             std::vector<Param>{b.param("动作", b.tref("文本"))},
             coro_task_tref(b, "广播结果"));
  add_bridge("下一次网页加载完毕", {}, coro_task_tref(b, "文本"));
  // 第 4 阶段 B1-3：语音朗读停止的桥方法（结果即话语编号文本）。
  add_bridge("下一次语音朗读停止", {}, coro_task_tref(b, "文本"));
  // 桥第二批（设计 §3.1/§3.3）：4 个新桥方法 + 超时重载（超时形参恒
  // 为最后形参、无默认值；组合方法的请求码默认 -1）。
  add_bridge("下一次获得返回数据",
             std::vector<Param>{
                 b.param("意图", b.tref("Intent")),
                 b.param("请求码", b.tref("整数"), b.lit(-1))},
             coro_task_tref(b, "返回数据结果"));
  add_bridge("下一次获得返回数据",
             std::vector<Param>{
                 b.param("意图", b.tref("Intent")),
                 b.param("请求码", b.tref("整数"), b.lit(-1)),
                 b.param("超时", b.tref("整数"))},
             coro_task_tref(b, "返回数据结果"));
  add_bridge("下一次悬浮窗触摸", {}, coro_task_tref(b, "悬浮窗触摸结果"));
  add_bridge("下一次悬浮窗触摸",
             std::vector<Param>{b.param("超时", b.tref("整数"))},
             coro_task_tref(b, "悬浮窗触摸结果"));
  add_bridge("下一次语音合成就绪", {}, coro_task_tref(b, "整数"));
  add_bridge("下一次语音合成就绪",
             std::vector<Param>{b.param("超时", b.tref("整数"))},
             coro_task_tref(b, "整数"));
  add_bridge("下一次网页加载进度",
             std::vector<Param>{b.param("目标进度", b.tref("整数"))},
             coro_task_tref(b, "网页加载进度"));
  add_bridge("下一次网页加载进度",
             std::vector<Param>{
                 b.param("目标进度", b.tref("整数")),
                 b.param("超时", b.tref("整数"))},
             coro_task_tref(b, "网页加载进度"));
  // 旧桥方法的超时重载（同名；IR 段按签名里的“超时”形参拆 deadline）。
  add_bridge("下一次按键按下",
             std::vector<Param>{b.param("超时", b.tref("整数"))},
             coro_task_tref(b, "整数"));
  add_bridge("下一次按键抬起",
             std::vector<Param>{b.param("超时", b.tref("整数"))},
             coro_task_tref(b, "整数"));
  add_bridge("下一次触摸按下",
             std::vector<Param>{b.param("超时", b.tref("整数"))},
             coro_task_tref(b, "触摸结果"));
  add_bridge("下一次触摸抬起",
             std::vector<Param>{b.param("超时", b.tref("整数"))},
             coro_task_tref(b, "触摸结果"));
  add_bridge("下一次广播",
             std::vector<Param>{
                 b.param("动作", b.tref("文本")),
                 b.param("超时", b.tref("整数"))},
             coro_task_tref(b, "广播结果"));
  add_bridge("下一次网页加载完毕",
             std::vector<Param>{b.param("超时", b.tref("整数"))},
             coro_task_tref(b, "文本"));
  cu_lib->classes.push_back(act);
  ClassDecl* touch = b.klass("触摸结果");
  touch->members.push_back(b.var_decl("x", b.tref("整数")));
  touch->members.push_back(b.var_decl("y", b.tref("整数")));
  cu_lib->classes.push_back(touch);
  ClassDecl* bc = b.klass("广播结果");
  bc->members.push_back(b.var_decl("动作", b.tref("文本")));
  bc->members.push_back(b.var_decl("意图", b.tref("Intent")));
  cu_lib->classes.push_back(bc);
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
  cu_lib->classes.push_back(coro_task_class_decl(b));

  AstCompilationUnit* cu = b.unit("示例.演示");
  auto* imp = b.mk<ImportDecl>();
  imp->target = "结绳.安卓";
  imp->is_symbol = false;
  cu->imports.push_back(imp);
  ClassDecl* c = b.klass("主窗口");
  c->base = b.tref("活动");
  std::vector<AstStmt*> fbody;
  fbody.push_back(b.var_decl("t1", coro_task_tref(b, "整数"),
                             b.call(nullptr, "下一次按键按下", {})));
  fbody.push_back(b.var_decl("t2", coro_task_tref(b, "整数"),
                             b.call(nullptr, "下一次按键抬起", {})));
  fbody.push_back(b.var_decl("t3", coro_task_tref(b, "触摸结果"),
                             b.call(nullptr, "下一次触摸按下", {})));
  fbody.push_back(b.var_decl("t4", coro_task_tref(b, "触摸结果"),
                             b.call(nullptr, "下一次触摸抬起", {})));
  fbody.push_back(b.var_decl(
      "t5", coro_task_tref(b, "广播结果"),
      b.call(nullptr, "下一次广播",
             {b.lit_str("com.example.bridge.PING")})));
  fbody.push_back(b.var_decl("t6", coro_task_tref(b, "文本"),
                             b.call(nullptr, "下一次网页加载完毕", {})));
  fbody.push_back(b.var_decl("t7", coro_task_tref(b, "文本"),
                             b.call(nullptr, "下一次语音朗读停止", {})));
  // 桥第二批：4 个新桥方法各两种形态（无超时 / 超时重载）+ 组合方法的
  // 三种请求码形态（省略分配、显式、显式 + 超时）。新调用只存任务变量、
  // 不等待，故不改变状态机段数（仍 2 段、1 次挂起）。
  fbody.push_back(b.var_decl("意", b.tref("Intent")));
  fbody.push_back(b.var_decl("u0", coro_task_tref(b, "返回数据结果"),
                             b.call(nullptr, "下一次获得返回数据",
                                    {b.ident("意")})));
  fbody.push_back(b.var_decl("u1", coro_task_tref(b, "返回数据结果"),
                             b.call(nullptr, "下一次获得返回数据",
                                    {b.ident("意"), b.lit(7)})));
  fbody.push_back(b.var_decl("u2", coro_task_tref(b, "返回数据结果"),
                             b.call(nullptr, "下一次获得返回数据",
                                    {b.ident("意"), b.lit(7), b.lit(5000)})));
  fbody.push_back(b.var_decl("v0", coro_task_tref(b, "悬浮窗触摸结果"),
                             b.call(nullptr, "下一次悬浮窗触摸", {})));
  fbody.push_back(b.var_decl("v1", coro_task_tref(b, "悬浮窗触摸结果"),
                             b.call(nullptr, "下一次悬浮窗触摸",
                                    {b.lit(5000)})));
  fbody.push_back(b.var_decl("w0", coro_task_tref(b, "整数"),
                             b.call(nullptr, "下一次语音合成就绪", {})));
  fbody.push_back(b.var_decl("w1", coro_task_tref(b, "整数"),
                             b.call(nullptr, "下一次语音合成就绪",
                                    {b.lit(5000)})));
  fbody.push_back(b.var_decl("x0", coro_task_tref(b, "网页加载进度"),
                             b.call(nullptr, "下一次网页加载进度",
                                    {b.lit(50)})));
  fbody.push_back(b.var_decl("x1", coro_task_tref(b, "网页加载进度"),
                             b.call(nullptr, "下一次网页加载进度",
                                    {b.lit(50), b.lit(5000)})));
  fbody.push_back(b.var_decl("码", b.tref("整数"),
                             coro_await(b, b.ident("t1"))));
  fbody.push_back(b.ret());
  c->members.push_back(
      coro_async_method(b, "流程", b.tref("空"), b.block(std::move(fbody))));
  cu->classes.push_back(c);

  BindingTable bindings;
  IrPipeline r = run_ir_pipeline(b, {{cu_lib, "活动.t"}, {cu, "主.t"}},
                                 bindings);
  check(r.ok && r.verified, "bridge_next_receiver_pipeline", r.detail);
  if (!r.ok) return;
  // 7 个 CallBuiltin td_bridge_next_*：无参桥操作数恰为 [接收者,
  // deadline_ms]，广播为 [接收者, 动作, deadline_ms]（动作仍按文本传，
  // sema 已做类型检查）；末尾的 deadline_ms 是桥第二批 E2 加的操作数
  // （无超时形态为 const 0，超时重载为超时实参值；入口即知事件号，
  // 设计稿 §3.3）；首个实参须为接收者句柄（类类型值，非整型常量/
  // 空/字面量），且不带事件号/请求码隐藏实参。
  static const std::pair<const char*, size_t> kExpected[] = {
      {"td_bridge_next_key_down", 2},
      {"td_bridge_next_key_up", 2},
      {"td_bridge_next_touch_down", 2},
      {"td_bridge_next_touch_up", 2},
      {"td_bridge_next_broadcast", 3},
      {"td_bridge_next_page_finished", 2},
      {"td_bridge_next_tts_stop", 2},
  };
  int seen[7] = {0, 0, 0, 0, 0, 0, 0};
  for (const IrFunction& fn : r.module->functions) {
    for (const IrBasicBlock& bb : fn.blocks) {
      for (const IrInstruction& in : bb.instructions) {
        if (in.op != IrOp::CallBuiltin) continue;
        for (size_t i = 0; i < 7; ++i) {
          if (in.symbol != kExpected[i].first) continue;
          ++seen[i];
          check(in.operands.size() == kExpected[i].second,
                std::string("bridge_next_") + kExpected[i].first +
                    "_operands",
                "got " + std::to_string(in.operands.size()));
          if (!in.operands.empty()) {
            const IrValue& recv = in.operands[0];
            check(recv.type.kind == IrTypeKind::Class &&
                      recv.kind != IrValue::Kind::ConstInt &&
                      recv.kind != IrValue::Kind::ConstNull &&
                      recv.kind != IrValue::Kind::StringLit,
                  std::string("bridge_next_") + kExpected[i].first +
                      "_receiver_first",
                  "first operand is not a receiver handle");
          }
          check(in.signature.params.size() == kExpected[i].second,
                std::string("bridge_next_") + kExpected[i].first +
                    "_signature",
                "got " +
                    std::to_string(in.signature.params.size()));
          check(in.result.type.kind == IrTypeKind::Task,
                std::string("bridge_next_") + kExpected[i].first +
                    "_result_is_task");
          if (in.symbol == "td_bridge_next_broadcast" &&
              in.operands.size() == 3) {
            // 动作参数仍按文本透传（td_string_from_utf8 产出的文本值）。
            check(in.operands[1].type.kind == IrTypeKind::Text,
                  "bridge_next_broadcast_action_is_text");
            // 末尾 deadline_ms：无超时形态为 const 0。
            check(in.operands[2].kind == IrValue::Kind::ConstInt &&
                      in.operands[2].int_value == 0,
                  "bridge_next_broadcast_deadline_zero");
          }
        }
      }
    }
  }
  for (size_t i = 0; i < 7; ++i) {
    check(seen[i] == 1,
          std::string("bridge_next_") + kExpected[i].first + "_seen",
          "got " + std::to_string(seen[i]));
  }
  // 桥第二批：4 个新桥入口的操作数与末尾 deadline_ms 值。
  // 组合方法：[接收者, 意图, 请求码, deadline_ms]（4 个）；悬浮窗触摸
  // 与语音合成就绪：[接收者, deadline_ms]（2 个）；网页加载进度：
  // [接收者, 目标进度, deadline_ms]（3 个）。无超时形态 deadline 为
  // const 0，超时重载为超时实参值；组合的请求码：省略时按调用点分配
  // 为 1（本管线内首个组合调用），显式码原样采用。
  struct Batch2Seen {
    int count = 0;
    std::vector<int64_t> codes;      // 组合方法的请求码（其余为空）
    std::vector<int64_t> deadlines;  // 末尾 deadline_ms
    std::vector<size_t> op_counts;
  };
  std::map<std::string, Batch2Seen> b2;
  auto const_int_at = [](const IrInstruction& in, size_t i,
                         int64_t* out) {
    if (i >= in.operands.size()) return false;
    if (in.operands[i].kind != IrValue::Kind::ConstInt) return false;
    *out = in.operands[i].int_value;
    return true;
  };
  for (const IrFunction& fn : r.module->functions) {
    for (const IrBasicBlock& bb : fn.blocks) {
      for (const IrInstruction& in : bb.instructions) {
        if (in.op != IrOp::CallBuiltin) continue;
        if (in.symbol == "td_bridge_next_activity_result" ||
            in.symbol == "td_bridge_next_overlay_touch" ||
            in.symbol == "td_bridge_next_tts_ready" ||
            in.symbol == "td_bridge_next_page_progress") {
          Batch2Seen& s = b2[in.symbol];
          ++s.count;
          s.op_counts.push_back(in.operands.size());
          int64_t v = -1;
          if (in.symbol == "td_bridge_next_activity_result" &&
              const_int_at(in, 2, &v))
            s.codes.push_back(v);
          if (!in.operands.empty() &&
              const_int_at(in, in.operands.size() - 1, &v))
            s.deadlines.push_back(v);
          check(in.result.type.kind == IrTypeKind::Task,
                std::string("bridge_batch2_") + in.symbol +
                    "_result_is_task");
        }
      }
    }
  }
  const Batch2Seen& ar_seen = b2["td_bridge_next_activity_result"];
  check(ar_seen.count == 3, "bridge_batch2_activity_result_seen",
        "got " + std::to_string(ar_seen.count));
  check(ar_seen.op_counts ==
            std::vector<size_t>({4, 4, 4}),
        "bridge_batch2_activity_result_operands",
        "combo operands are not [recv, intent, code, deadline]");
  check(ar_seen.codes == std::vector<int64_t>({1, 7, 7}),
        "bridge_batch2_activity_result_codes",
        "request codes are not [1, 7, 7]");
  check(ar_seen.deadlines == std::vector<int64_t>({0, 0, 5000}),
        "bridge_batch2_activity_result_deadlines",
        "deadlines are not [0, 0, 5000]");
  const Batch2Seen& ov_seen = b2["td_bridge_next_overlay_touch"];
  check(ov_seen.count == 2, "bridge_batch2_overlay_touch_seen",
        "got " + std::to_string(ov_seen.count));
  check(ov_seen.op_counts == std::vector<size_t>({2, 2}),
        "bridge_batch2_overlay_touch_operands",
        "overlay operands are not [recv, deadline]");
  check(ov_seen.deadlines == std::vector<int64_t>({0, 5000}),
        "bridge_batch2_overlay_touch_deadlines",
        "deadlines are not [0, 5000]");
  const Batch2Seen& tt_seen = b2["td_bridge_next_tts_ready"];
  check(tt_seen.count == 2, "bridge_batch2_tts_ready_seen",
        "got " + std::to_string(tt_seen.count));
  check(tt_seen.op_counts == std::vector<size_t>({2, 2}),
        "bridge_batch2_tts_ready_operands",
        "tts_ready operands are not [recv, deadline]");
  check(tt_seen.deadlines == std::vector<int64_t>({0, 5000}),
        "bridge_batch2_tts_ready_deadlines",
        "deadlines are not [0, 5000]");
  const Batch2Seen& pr_seen = b2["td_bridge_next_page_progress"];
  check(pr_seen.count == 2, "bridge_batch2_page_progress_seen",
        "got " + std::to_string(pr_seen.count));
  check(pr_seen.op_counts == std::vector<size_t>({3, 3}),
        "bridge_batch2_page_progress_operands",
        "progress operands are not [recv, target, deadline]");
  check(pr_seen.deadlines == std::vector<int64_t>({0, 5000}),
        "bridge_batch2_page_progress_deadlines",
        "deadlines are not [0, 5000]");
  // 动作字符串确已进字符串表（透传的文本值有据可查）。
  bool has_action = false;
  for (const std::string& s : r.module->string_table)
    if (s == "com.example.bridge.PING") has_action = true;
  check(has_action, "bridge_next_broadcast_action_in_strings");
  // 异步方法仍为 2 段状态机（单等待），桥调用不改变段数。
  const IrFunction* fn = coro_find_fn(*r.module, "示例.演示.主窗口.流程");
  check(fn != nullptr, "bridge_next_receiver_fn_exists", r.dump);
  if (fn != nullptr) {
    check(fn->is_state_machine, "bridge_next_receiver_is_state_machine",
          r.dump);
    check(fn->state_machine_segments == 2,
          "bridge_next_receiver_two_segments", r.dump);
    check(coro_count_op(*fn, IrOp::Suspend) == 1,
          "bridge_next_receiver_one_suspend", r.dump);
  }
}

int main() {
  test_greeting_pipeline();
  test_permission_builtin_lowering();
  test_permission_builtin_binding_refs();
  test_java_try_pipeline();
  test_java_anon_runnable_ir();
  test_java_anon_two_method_ir();
  test_java_anon_onclick_ir();
  test_java_lambda_ir();
  test_java_lifecycle_ir();
  // 第 3 段 W5：@JavascriptInterface。
  test_js_interface_ir_marker();
  // 第 3 段 W6：JS 跳板合成。
  test_js_trampoline_synthesis();
  // 第 3 段 W6：addJavascriptInterface 桥对象包装拦截 + DEX 边界。
  test_js_wrap_interception();
  test_js_wrap_dex_boundary();
  // D-INT-56：$code 调用的活动实参改走 td_activity_jobject。
  test_code_call_activity_receiver();
  // 第 3 段 W11：W10 Cast/Belongs + CheckCast、@code 限制（IR 层）。
  test_java_cast_to_unnewed_binding_class_stub();
  test_java_belongs_to_unnewed_binding_class_stub();
  test_java_check_cast_result_temp_distinct();
  test_java_desugar_exact_match_ir_signature();
  test_java_static_field_td_i_102();
  test_java_string_plus_int_td_i_103();
  test_java_string_plus_hash_ref_td_i_103();
  test_java_bare_field_td_i_102();
  // D-INT-66：Activity 本对象字段读写走载体。
  test_activity_this_field_carrier_ir();
  test_activity_task_field_carrier_sig_j();  // D-INT-102：任务字段以 J
  test_activity_task_group_field_carrier_sig_j();  // D-INT-110：任务组字段以 J
  test_activity_field_empty_sig_td_i_105();  // D-INT-102：TD-I-105
  test_java_js_wrap_nested_td_i_102();
  test_java_chained_call_td_i_102();
  test_java_char_to_string_td_i_103();  // 第 3 段 W11：P6
  test_java_string_plus_string_ok();  // 第 3 段 W11：P2 正向
  test_java_bitor_int_ok();  // D-INT-94：位运算整数正向
  test_java_bitor_bool_td_f_302();  // D-INT-94：位运算非整数负向
  test_java_nested_static_call_ok();  // D-INT-94：嵌套类静态调用
  test_java_binding_field_read_ok();  // D-INT-94：绑定类字段读
  test_java_char_literal_ok();  // 第 3 段 W11：P6b 正向
  test_java_string_plus_string_var_ok();  // 第 3 段 W11：P2b 正向
  test_java_desugar_exact_match_class_ir_signature();  // 第 3 段 W11
  test_java_hash_ref_receiver_td_i_102();  // 第 3 段 W11：P3
  test_java_hash_ref_receiver_lifecycle_td_i_102();  // 第 3 段 W11：P11
  test_java_js_wrap_a_form_td_i_102();  // 第 3 段 W11：W6 A 形态
  test_start_activity_builtin_lowering();
  test_verify_synth_new_valid();
  test_verify_synth_new_unknown_class();
  test_verify_synth_new_wrong_arity();
  test_verify_synth_new_wrong_capture_type();
  test_verify_synth_load_field_unknown();
  test_verify_call_super_valid();
  test_verify_call_super_wrong_receiver_class();
  test_verify_call_super_no_receiver();
  test_verify_call_super_wrong_arity();
  test_verify_try_valid();
  test_verify_try_nested_contained();
  test_verify_try_partial_overlap();
  test_verify_try_no_handlers();
  test_verify_try_bad_range();
  test_verify_try_handler_missing_move_exception();
  test_verify_try_move_exception_outside_handler();
  test_verify_try_catch_all_not_last();
  test_verify_try_missing_handler_block();
  test_verify_try_throw_needs_ref();
  test_verify_accepts_valid();
  test_shift_pipeline();
  test_verify_shift_result_type();
  test_verify_shift_float_operand();
  test_union_pipeline();
  test_verify_bitcast_width();
  test_verify_bitcast_width_mismatch();
  test_verify_temp_used_before_def();
  test_verify_temp_defined_twice();
  test_verify_block_without_terminator();
  test_verify_unreachable_block();
  test_verify_call_virt_slot_out_of_range();
  test_verify_call_binding_unknown();
  test_verify_missing_field();
  test_verify_alloc_unknown_class();
  test_verify_branch_nonbool();
  test_verify_return_type_mismatch();
  test_verify_bad_file_id();
  // 第 4 阶段 C4：协程状态机降法。
  test_coro_single_await_two_segments();
  test_coro_double_await_three_segments();
  test_coro_await_in_count_loop();
  test_coro_suspend_illegal_position();
  test_coro_suspend_wrong_operand_type_reports_104();
  test_coro_suspend_bad_segment_reports_104();
  test_coro_fast_path_branch_structure();
  // 第 4 阶段 C15：标号分发（补齐 §13.1 的分发断言）。
  test_coro_state_dispatch();
  // 第 4 阶段 C14：调试与行号映射。
  test_coro_segment_lines();
  test_coro_frame_field_names_traceable();
  test_coro_hot_start_emits_task_new();
  test_static_call_symbol_single_name_d55();  // D-55：同步静态调用符号只拼一次
  // 第 4 阶段 C5：D-53 调用约定（浮点 T 按宽度分符号）。
  test_coro_await_register_symbol_by_result_type();
  // 第 4 阶段 C6：D-58/D-59/D-61/D-62。
  test_coro_await_save_before_register();
  test_coro_hot_start_dedicated_and_finish();
  // 第 4 阶段 C7：任务 API 接线 + 恢复块重登记后检查。
  test_coro_task_api_lowers_to_runtime();
  test_text_eq_string_eq();  // D-INT-103：文本 ==/!= 走 td_string_eq
  test_coro_resume_block_checks_after_reregister();
  // 第 4 阶段 C8：任务组 API 接线 + 等待组全部完成。
  test_coro_task_group_lowers_to_runtime();
  test_coro_await_group_all_done();
  // 第 4 阶段 C9：权限任务形态降法。
  test_coro_permission_task_lowers_to_runtime();
  // 第 4 阶段 C10：TTS 任务形态降法。
  test_coro_tts_speak_task_lowers_to_runtime();
  // 第 4 阶段 B1-1：通知任务形态降法。
  test_coro_notify_task_lowers_to_runtime();
  // 第 4 阶段 E2-FIX：桥 CallBuiltin 补接收者句柄。
  test_bridge_next_lowering_passes_receiver();
  std::cout << "ir: " << g_pass << "/" << (g_pass + g_fail) << " passed\n";
  return g_fail == 0 ? 0 : 1;
}
