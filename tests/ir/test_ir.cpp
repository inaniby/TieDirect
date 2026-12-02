// test_ir.cpp -- IR linearization + verify_ir tests (A2 route).
// The greeting program runs the full Sema -> HIR -> IR pipeline and is
// compared against a .tir golden file; verify_ir is exercised with one
// hand-built valid module (must accept) and eleven mutations (must reject).
// Set TIEDIRECT_UPDATE_GOLDENS=1 to rewrite tests/ir/expected/*.tir.
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "ast_builders.h"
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

}  // namespace

int main() {
  test_greeting_pipeline();
  test_permission_builtin_lowering();
  test_permission_builtin_binding_refs();
  test_verify_accepts_valid();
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
  std::cout << "ir: " << g_pass << "/" << (g_pass + g_fail) << " passed\n";
  return g_fail == 0 ? 0 : 1;
}
