// IR -> Dalvik 编译器单测（第 3 段 W4）：直接编译手写 IR 函数，
// 并走 DexBackend 全链路（attach → 排表 → 回填 → 发射 → 独立校验）。
// opcode 表是发射器/校验器各自文件内的独立拼写（D-INT-30），测试
// 无法直接调两表做逐码元比对；改为编译覆盖多类 opcode 的方法并让
// 生成的 DEX 同时通过发射器自验与独立校验器——两表任一处对某
// opcode 的长度认定不一致，必有一方失败。
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "backend-dex/dex_backend.h"
#include "backend-dex/dex_emit.h"
#include "backend-dex/dex_verify.h"
#include "backend-dex/ir_to_dalvik.h"
#include "common/source_table.h"
#include "dex_test_reader.h"
#include "ir/ir.h"

using namespace tiedirect;

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                     \
  do {                                                                  \
    ++g_checks;                                                         \
    if (!(cond)) {                                                      \
      ++g_failures;                                                     \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
    }                                                                   \
  } while (0)

#define CHECK_MSG(cond, msg)                                            \
  do {                                                                  \
    ++g_checks;                                                         \
    if (!(cond)) {                                                      \
      ++g_failures;                                                     \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg);         \
    }                                                                   \
  } while (0)

static IrType i32_type() {
  IrType t;
  t.kind = IrTypeKind::I32;
  return t;
}
static IrType void_type() { return IrType{}; }
static IrType class_type(const std::string& name) {
  IrType t;
  t.kind = IrTypeKind::Class;
  t.qualified_name = name;
  return t;
}

static IrValue param_val(uint32_t id, const IrType& t) {
  IrValue v;
  v.kind = IrValue::Kind::Param;
  v.id = id;
  v.type = t;
  return v;
}
static IrValue temp_val(uint32_t id, const IrType& t) {
  IrValue v;
  v.kind = IrValue::Kind::Temp;
  v.id = id;
  v.type = t;
  return v;
}
static IrValue const_int(int64_t n) {
  IrValue v;
  v.kind = IrValue::Kind::ConstInt;
  v.int_value = n;
  v.type = i32_type();
  return v;
}

static IrInstruction insn(IrOp op, IrValue result,
                          std::vector<IrValue> operands) {
  IrInstruction in;
  in.op = op;
  in.result = result;
  in.operands = std::move(operands);
  in.range = make_range(0, 10, 1);
  return in;
}

// 静态方法 add(a: i32, b: i32): i32 { return a + b; }
static IrFunction make_add_fn() {
  IrFunction fn;
  fn.qualified_name = "测试.add";
  fn.class_name = "测试";
  fn.signature.return_type = i32_type();
  fn.signature.params = {i32_type(), i32_type()};
  fn.signature.is_static = true;
  fn.signature.name = "add";
  fn.signature.qualified_name = "测试.add";
  fn.params = {IrParam{"a", i32_type(), 0}, IrParam{"b", i32_type(), 1}};
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  bb.instructions.push_back(
      insn(IrOp::Add, temp_val(0, i32_type()),
           {param_val(0, i32_type()), param_val(1, i32_type())}));
  bb.instructions.push_back(
      insn(IrOp::Return, IrValue{}, {temp_val(0, i32_type())}));
  fn.blocks.push_back(bb);
  return fn;
}

static void test_compile_add() {
  IrModule module;
  module.module_name = "com.example.demo";
  Diagnostics diags;
  CompiledMethod c = compile_ir_to_dalvik(make_add_fn(), module, nullptr, diags);
  CHECK(c.ok);
  CHECK(!diags.has_errors());
  CHECK(!c.code.empty());
  // 末条必为 return（0x0f，单出口 epilogue）。
  CHECK(!c.code.empty() && (c.code.back() & 0xFF) == 0x0f);
  // 含 add-int（0x90）。
  bool has_add = false;
  for (uint16_t u : c.code)
    if ((u & 0xFF) == 0x90) has_add = true;
  CHECK(has_add);
  CHECK(c.ins_size == 2);       // 两参，无 this
  CHECK(c.registers_size >= 3);  // scratch v0-v2 + ins
  CHECK(c.ref_fixups.empty());
  CHECK(c.tries.empty());
}

// max(a, b): i32 —— if/else 分支（if-le + goto/16）。
static void test_compile_branch() {
  IrFunction fn;
  fn.qualified_name = "测试.max";
  fn.class_name = "测试";
  fn.signature.return_type = i32_type();
  fn.signature.params = {i32_type(), i32_type()};
  fn.signature.is_static = true;
  fn.signature.name = "max";
  fn.signature.qualified_name = "测试.max";
  fn.params = {IrParam{"a", i32_type(), 0}, IrParam{"b", i32_type(), 1}};
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb0;
  bb0.id = 0;
  bb0.instructions.push_back(insn(
      IrOp::Gt, temp_val(0, i32_type()),
      {param_val(0, i32_type()), param_val(1, i32_type())}));
  bb0.instructions.push_back(insn(
      IrOp::Branch, IrValue{},
      {temp_val(0, i32_type()), const_int(1), const_int(2)}));
  IrBasicBlock bb1;
  bb1.id = 1;
  bb1.instructions.push_back(
      insn(IrOp::Return, IrValue{}, {param_val(0, i32_type())}));
  IrBasicBlock bb2;
  bb2.id = 2;
  bb2.instructions.push_back(
      insn(IrOp::Return, IrValue{}, {param_val(1, i32_type())}));
  fn.blocks = {bb0, bb1, bb2};
  IrModule module;
  module.module_name = "com.example.demo";
  Diagnostics diags;
  CompiledMethod c = compile_ir_to_dalvik(fn, module, nullptr, diags);
  CHECK(c.ok);
  CHECK(!diags.has_errors());
  CHECK(!c.code.empty());
  CHECK(!c.code.empty() && (c.code.back() & 0xFF) == 0x0f);
  // 含条件分支（if-le 0x37 或 if-eqz 0x38 系列）与 goto/16（0x29）。
  bool has_if = false, has_goto = false;
  for (uint16_t u : c.code) {
    uint8_t op = static_cast<uint8_t>(u & 0xFF);
    if (op >= 0x32 && op <= 0x3d) has_if = true;
    if (op == 0x29) has_goto = true;
  }
  CHECK(has_if);
  CHECK(has_goto);
}

// 裸 throw（无 try 覆盖）→ 隐式 catch-all 重抛 try。
static void test_compile_uncovered_throw() {
  IrFunction fn;
  fn.qualified_name = "测试.thrower";
  fn.class_name = "测试";
  fn.signature.return_type = void_type();
  fn.signature.is_static = true;
  fn.signature.name = "thrower";
  fn.signature.qualified_name = "测试.thrower";
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  IrInstruction alloc;
  alloc.op = IrOp::Alloc;
  alloc.result = temp_val(0, class_type("java.io.IOException"));
  alloc.class_name = "java.io.IOException";
  alloc.range = make_range(0, 10, 1);
  bb.instructions.push_back(alloc);
  bb.instructions.push_back(insn(
      IrOp::Throw, IrValue{},
      {temp_val(0, class_type("java.io.IOException"))}));
  fn.blocks.push_back(bb);
  IrModule module;
  module.module_name = "com.example.demo";
  Diagnostics diags;
  CompiledMethod c = compile_ir_to_dalvik(fn, module, nullptr, diags);
  CHECK(c.ok);
  CHECK(!diags.has_errors());
  // 隐式 catch-all try 一条（覆盖正常码区），处理块为 catch-all。
  CHECK(c.tries.size() == 1);
  if (c.tries.size() == 1) {
    CHECK(c.tries[0].handlers.size() == 1);
    if (!c.tries[0].handlers.empty())
      CHECK(c.tries[0].handlers[0].type_desc.empty());  // catch-all
  }
  // 含 new-instance（0x22）与 throw（0x27）。
  bool has_new = false, has_throw = false;
  for (uint16_t u : c.code) {
    uint8_t op = static_cast<uint8_t>(u & 0xFF);
    if (op == 0x22) has_new = true;
    if (op == 0x27) has_throw = true;
  }
  CHECK(has_new);
  CHECK(has_throw);
  // new-instance 的类型引用须进 fixup（待排表后回填）。
  CHECK(c.ref_fixups.size() == 1);
  if (c.ref_fixups.size() == 1)
    CHECK(c.ref_fixups[0].kind == DexRefFixup::Kind::Type);
}

// 全链路：合成类功能方法（add 体）→ DexBackend → 发射 → 独立校验。
static void test_compile_end_to_end() {
  IrModule ir;
  ir.module_name = "com.example.demo";
  ir.files = {"主.t"};
  IrSyntheticClass sc;
  sc.qualified_name = "示例.主窗口$1";
  sc.super_name = "java.lang.Object";
  sc.interfaces = {"java.lang.Runnable"};
  IrFunction run;
  run.qualified_name = "示例.主窗口$1.run";
  run.class_name = "示例.主窗口$1";
  run.signature.return_type = void_type();
  run.signature.has_this = true;
  run.signature.this_type = class_type("示例.主窗口$1");
  run.signature.name = "run";
  run.signature.qualified_name = "示例.主窗口$1.run";
  run.params = {IrParam{"本对象", class_type("示例.主窗口$1"), 0}};
  run.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  // t0 = 1 + 2（const/4 + add-int），结果丢弃，return-void。
  bb.instructions.push_back(
      insn(IrOp::Add, temp_val(0, i32_type()), {const_int(1), const_int(2)}));
  bb.instructions.push_back(insn(IrOp::Return, IrValue{}, {}));
  run.blocks.push_back(bb);
  sc.methods.push_back(run);
  ir.synthetic_classes.push_back(sc);
  Diagnostics diags;
  DexBackend backend(ir, nullptr, diags);
  DexFile dex = backend.emit_dex();
  CHECK(!diags.has_errors());
  CHECK(!dex.bytes.empty());
  if (dex.bytes.empty()) return;
  Diagnostics vdiags;
  CHECK_MSG(verify_dex_bytes(dex.bytes, vdiags),
            "compiled synthetic DEX must pass the independent verifier");
  // 编译后的方法体不再是 W3 桩体（{0x000e}）：含 add-int。
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(dex.bytes);
  const dextest::TestMethod* run_m = nullptr;
  for (const auto& m : methods)
    if (m.name == "run") run_m = &m;
  CHECK(run_m != nullptr);
  if (!run_m) return;
  CHECK(run_m->code.size() > 1);
  bool has_add = false;
  for (uint16_t u : run_m->code)
    if ((u & 0xFF) == 0x90) has_add = true;
  CHECK(has_add);
}

// 校验项 67 放宽（第 3 段 W4）：跨类 invoke-static 须通过独立校验。
// 旧规则（invoke-static 须同类）下此例应被拒；ART 允许跨类静态调用。
static void test_invoke_static_cross_class() {
  Diagnostics diags;
  CarrierSet set;
  set.dex_version = 38;
  // test/Other.helper(I)V（静态，被调方）。
  CarrierClass other;
  other.binary_name = "test/Other";
  other.super_name = "java/lang/Object";
  CarrierMethod helper;
  helper.name = "helper";
  helper.descriptor = "(I)V";
  helper.access_flags = 0x1 | 0x8;  // PUBLIC|STATIC
  helper.code = {0x000e};           // return-void
  helper.registers_size = 1;
  helper.ins_size = 1;
  helper.debug_line = 0;
  other.methods.push_back(helper);
  set.classes.push_back(other);
  // test/Caller.call()V（调用方，跨类调 Other.helper）。
  CarrierClass caller;
  caller.binary_name = "test/Caller";
  caller.super_name = "java/lang/Object";
  CarrierMethod call;
  call.name = "call";
  call.descriptor = "()V";
  call.access_flags = 0x1 | 0x8;
  call.registers_size = 1;
  call.ins_size = 0;
  call.debug_line = 0;
  caller.methods.push_back(call);
  set.classes.push_back(caller);
  // 先排表取 helper 索引（发射器再排表时顺序确定，索引一致）。
  DexRefTables tables = build_ref_tables(set, diags);
  CHECK(!diags.has_errors());
  int idx = tables.method_index("Ltest/Other;", "helper", "(I)V");
  CHECK(idx >= 0);
  if (idx < 0) return;
  // const/4 v0, 0; invoke-static {v0}, Other.helper(I)V; return-void.
  set.classes[1].methods[0].code = {
      0x0012, static_cast<uint16_t>(0x71 | (1 << 12)),
      static_cast<uint16_t>(idx), 0x0000, 0x000e};
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
  CHECK(!diags.has_errors());
  CHECK(!bytes.empty());
  if (bytes.empty()) return;
  Diagnostics vdiags;
  CHECK_MSG(verify_dex_bytes(bytes, vdiags),
            "cross-class invoke-static must pass the verifier (item 67)");
}

// 第 3 段 W11：move-result 目标寄存器 ≥ 16 时的宽移动（W10 修的
// 补全）。13 个哑临时变量（id 0–12）占 v3–v15，调用结果临时变量
// id 13 落在 v16。修前 emit_move 一律用 12x 编码，≥ 16 的寄存器
// 被截断（接收者合法化、W10 暂存移动、返回移动全错）；修后
// dest < 256 时用 move-object/from16（22x，0x08）。
static void test_move_result_dest_wide() {
  IrFunction fn;
  fn.qualified_name = "测试.调用";
  fn.class_name = "测试";
  fn.signature.return_type = class_type("android/content/Context");
  fn.signature.is_static = true;
  fn.signature.name = "调用";
  fn.signature.qualified_name = "测试.调用";
  fn.params = {IrParam{"tv", class_type("android/widget/TextView"), 0}};
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  for (uint32_t i = 0; i < 13; ++i) {
    IrInstruction c;
    c.op = IrOp::ConstInt;
    c.result = temp_val(i, i32_type());
    c.result.int_value = static_cast<int64_t>(i);
    c.range = make_range(0, 10, 1);
    bb.instructions.push_back(c);
  }
  IrInstruction call;
  call.op = IrOp::CallVirtual;
  call.symbol = "getContext";
  call.result = temp_val(13, class_type("android/content/Context"));
  call.operands = {param_val(0, class_type("android/widget/TextView"))};
  call.signature.params = {};
  call.signature.return_type = class_type("android/content/Context");
  call.range = make_range(0, 10, 1);
  bb.instructions.push_back(call);
  IrInstruction ret;
  ret.op = IrOp::Return;
  ret.operands = {temp_val(13, class_type("android/content/Context"))};
  ret.range = make_range(0, 10, 1);
  bb.instructions.push_back(ret);
  fn.blocks.push_back(bb);
  IrModule module;
  module.module_name = "com.example.demo";
  Diagnostics diags;
  CompiledMethod c = compile_ir_to_dalvik(fn, module, nullptr, diags);
  CHECK(c.ok);
  CHECK(!diags.has_errors());
  CHECK(c.registers_size >= 20);
  if (!c.ok || c.code.empty()) return;
  // 定位 invoke-virtual（0x6e，3 码元）。
  size_t inv = c.code.size();
  for (size_t i = 0; i < c.code.size(); ++i)
    if ((c.code[i] & 0xFF) == 0x6e) {
      inv = i;
      break;
    }
  CHECK_MSG(inv + 5 < c.code.size(), "invoke-virtual present with tail");
  if (inv + 5 >= c.code.size()) return;
  // invoke 后紧跟 move-result-object v0（0x0c，11x，A=0）。
  CHECK_MSG(c.code[inv + 3] == 0x000c,
            "move-result-object must immediately follow invoke");
  // 再后是 W10 暂存移动：move-object/from16 v16, v0
  // （22x：unit0 = 0x08 | (16 << 8) = 0x1008，unit1 = src v0）。
  CHECK_MSG(c.code[inv + 4] == 0x1008,
            "scratch move must be move-object/from16 to v16");
  CHECK_MSG(c.code[inv + 5] == 0x0000, "scratch move source must be v0");
  // 返回移动：move-object/from16 v17, v16（unit0 = 0x1108，unit1 = 16）。
  bool has_ret_move = false;
  for (size_t i = inv + 6; i + 1 < c.code.size(); ++i)
    if (c.code[i] == 0x1108 && c.code[i + 1] == 0x0010) has_ret_move = true;
  CHECK_MSG(has_ret_move, "return move must be move-object/from16 v17, v16");
  // 接收者合法化：move-object/from16 v0, v19（unit0 = 0x0008，
  // unit1 = 19）；修前是 12x 截断的 0x3007（move-object v0, v3）。
  bool has_recv_move = false;
  for (size_t i = 0; i + 1 < inv; ++i)
    if (c.code[i] == 0x0008 && c.code[i + 1] == 0x0013) has_recv_move = true;
  CHECK_MSG(has_recv_move,
            "receiver legalization must be move-object/from16 v0, v19");
}

int main() {
  test_compile_add();
  test_compile_branch();
  test_compile_uncovered_throw();
  test_compile_end_to_end();
  test_invoke_static_cross_class();
  test_move_result_dest_wide();
  std::printf("TOTAL: %d passed, %d failed, 0 skipped\n",
              g_checks - g_failures, g_failures);
  return g_failures == 0 ? 0 : 1;
}
