// IR -> Dalvik 编译器单测（第 3 段 W4）：直接编译手写 IR 函数，
// 并走 DexBackend 全链路（attach → 排表 → 回填 → 发射 → 独立校验）。
// opcode 表是发射器/校验器各自文件内的独立拼写（D-INT-30），测试
// 无法直接调两表做逐码元比对；改为编译覆盖多类 opcode 的方法并让
// 生成的 DEX 同时通过发射器自验与独立校验器——两表任一处对某
// opcode 的长度认定不一致，必有一方失败。
#include <cstdint>
#include <cstdio>
#include <optional>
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
static IrType class_type(const std::string& name,
                         std::optional<bool> has_dex_form = std::nullopt) {
  IrType t;
  t.kind = IrTypeKind::Class;
  t.qualified_name = name;
  // B2-3: the DEX-form flag rides the type; field-value types must
  // pass it (a Java class has a DEX form, a .t class does not).
  t.has_dex_form = has_dex_form;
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
  // D-INT-61: invoke-static 带 1 个实参，outs_size 须 >= 1（旧 fixture
  // 漏写，默认 0，新自验项 65 即报；这正是该断言要抓的漏网形态）。
  call.outs_size = 1;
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

static IrValue string_lit(uint32_t id) {
  IrValue v;
  v.kind = IrValue::Kind::StringLit;
  v.id = id;
  IrType t;
  t.kind = IrTypeKind::Text;
  v.type = t;
  return v;
}

// Find a 35c invoke with the given opcode and extract its argument
// registers (in order). 35c: unit0 = op | (count << 12) | (reg4 << 8),
// unit1 = method ref, unit2 = regs 0-3 in nibbles.
static bool find_invoke_35c(const std::vector<uint16_t>& code, uint8_t op,
                            size_t* at, std::vector<uint16_t>* regs) {
  for (size_t i = 0; i + 2 < code.size(); ++i) {
    if ((code[i] & 0xFF) != op) continue;
    uint16_t u0 = code[i];
    uint16_t u2 = code[i + 2];
    int n = (u0 >> 12) & 0xF;
    regs->clear();
    regs->push_back(u2 & 0xF);
    regs->push_back((u2 >> 4) & 0xF);
    regs->push_back((u2 >> 8) & 0xF);
    regs->push_back((u2 >> 12) & 0xF);
    if (n >= 5) regs->push_back((u0 >> 8) & 0xF);
    regs->resize(static_cast<size_t>(n));
    if (at != nullptr) *at = i;
    return true;
  }
  return false;
}

// D-INT-51 (tts $code$1): speak(CharSequence, int, Bundle, String)
// with two string literals and one int literal. The old code
// materialized every constant operand into v0, so the invoke read v0
// three times and ART rejected $code$1 at 0xD ("register v0 has type
// Reference: java.lang.String but expected Integer").
static void test_invoke_mixed_const_args() {
  IrFunction fn;
  fn.qualified_name = "测试.说话";
  fn.class_name = "测试";
  fn.signature.return_type = i32_type();
  fn.signature.is_static = true;
  fn.signature.name = "说话";
  fn.signature.qualified_name = "测试.说话";
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  IrInstruction alloc_tts;
  alloc_tts.op = IrOp::Alloc;
  alloc_tts.result = temp_val(0, class_type("android.speech.tts.TextToSpeech"));
  alloc_tts.class_name = "android.speech.tts.TextToSpeech";
  alloc_tts.range = make_range(0, 10, 1);
  bb.instructions.push_back(alloc_tts);
  IrInstruction alloc_bundle;
  alloc_bundle.op = IrOp::Alloc;
  alloc_bundle.result = temp_val(1, class_type("android.os.Bundle"));
  alloc_bundle.class_name = "android.os.Bundle";
  alloc_bundle.range = make_range(0, 10, 1);
  bb.instructions.push_back(alloc_bundle);
  IrInstruction call;
  call.op = IrOp::CallVirtual;
  call.symbol = "speak";
  call.result = temp_val(2, i32_type());
  call.operands = {temp_val(0, class_type("android.speech.tts.TextToSpeech")),
                   string_lit(0), const_int(0),
                   temp_val(1, class_type("android.os.Bundle")),
                   string_lit(1)};
  call.signature.params = {class_type("java.lang.CharSequence"), i32_type(),
                           class_type("android.os.Bundle"),
                           class_type("java.lang.String")};
  call.signature.return_type = i32_type();
  call.range = make_range(0, 10, 1);
  bb.instructions.push_back(call);
  bb.instructions.push_back(
      insn(IrOp::Return, IrValue{}, {temp_val(2, i32_type())}));
  fn.blocks.push_back(bb);
  IrModule module;
  module.module_name = "com.example.demo";
  module.string_table = {"你好", "u1"};
  Diagnostics diags;
  CompiledMethod c = compile_ir_to_dalvik(fn, module, nullptr, diags);
  CHECK(c.ok);
  CHECK(!diags.has_errors());
  if (!c.ok || c.code.empty()) return;
  // The three constants must land in three distinct scratch registers
  // (v0, v1, v2 in operand order): const-string "你好" -> v0,
  // const/4 0 -> v1, const-string "u1" -> v2.
  std::vector<uint16_t> const_dests;
  for (size_t i = 0; i < c.code.size(); ++i) {
    uint8_t op = static_cast<uint8_t>(c.code[i] & 0xFF);
    if (op == 0x1a || op == 0x12)  // const-string / const/4
      const_dests.push_back((c.code[i] >> 8) & 0xF);
  }
  CHECK_MSG(const_dests.size() == 3, "three consts emitted");
  if (const_dests.size() == 3) {
    CHECK_MSG(const_dests[0] == 0, "const-string 你好 must target v0");
    CHECK_MSG(const_dests[1] == 1, "const/4 0 must target v1");
    CHECK_MSG(const_dests[2] == 2, "const-string u1 must target v2");
  }
  // The invoke must read five pairwise distinct registers, in operand
  // order: receiver v3, v0, v1, bundle v4, v2.
  size_t inv = 0;
  std::vector<uint16_t> regs;
  CHECK_MSG(find_invoke_35c(c.code, 0x6e, &inv, &regs),
            "invoke-virtual present");
  if (regs.size() == 5) {
    CHECK_MSG(regs[0] == 3 && regs[1] == 0 && regs[2] == 1 &&
                  regs[3] == 4 && regs[4] == 2,
              "invoke args must be {v3, v0, v1, v4, v2} (D-INT-51)");
  } else {
    CHECK_MSG(false, "invoke must have 5 args");
  }
}

// D-INT-51 (overlay $code$0): getSystemService("window") where the
// receiver lives in a register >= 16. The old code legalized the
// receiver into v0, clobbering the const-string already sitting there,
// so the invoke read v0 twice and ART rejected $code$0 at 0x29
// ("register v0 has type Context but expected String").
static void test_invoke_wide_receiver_plus_const() {
  IrFunction fn;
  fn.qualified_name = "测试.取服务";
  fn.class_name = "测试";
  fn.signature.return_type = class_type("java.lang.Object");
  fn.signature.is_static = true;
  fn.signature.name = "取服务";
  fn.signature.qualified_name = "测试.取服务";
  fn.params = {IrParam{"tv", class_type("android/widget/TextView"), 0}};
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  // 13 dummy temps push the param up (same layout as
  // test_move_result_dest_wide): dummies v3-v15, getContext result
  // temp 13 in v16, getSystemService result temp 14 in v17, return
  // reg v18, invoke area v19-v20, param tv in v21.
  for (uint32_t i = 0; i < 13; ++i) {
    IrInstruction d;
    d.op = IrOp::ConstInt;
    d.result = temp_val(i, i32_type());
    d.result.int_value = static_cast<int64_t>(i);
    d.range = make_range(0, 10, 1);
    bb.instructions.push_back(d);
  }
  IrInstruction get_ctx;
  get_ctx.op = IrOp::CallVirtual;
  get_ctx.symbol = "getContext";
  get_ctx.result = temp_val(13, class_type("android/content/Context"));
  get_ctx.operands = {param_val(0, class_type("android/widget/TextView"))};
  get_ctx.signature.params = {};
  get_ctx.signature.return_type = class_type("android/content/Context");
  get_ctx.range = make_range(0, 10, 1);
  bb.instructions.push_back(get_ctx);
  IrInstruction get_svc;
  get_svc.op = IrOp::CallVirtual;
  get_svc.symbol = "getSystemService";
  get_svc.result = temp_val(14, class_type("java.lang.Object"));
  get_svc.operands = {temp_val(13, class_type("android/content/Context")),
                      string_lit(0)};
  get_svc.signature.params = {class_type("java.lang.String")};
  get_svc.signature.return_type = class_type("java.lang.Object");
  get_svc.range = make_range(0, 10, 1);
  bb.instructions.push_back(get_svc);
  bb.instructions.push_back(insn(
      IrOp::Return, IrValue{}, {temp_val(14, class_type("java.lang.Object"))}));
  fn.blocks.push_back(bb);
  IrModule module;
  module.module_name = "com.example.demo";
  module.string_table = {"window"};
  Diagnostics diags;
  CompiledMethod c = compile_ir_to_dalvik(fn, module, nullptr, diags);
  CHECK(c.ok);
  CHECK(!diags.has_errors());
  if (!c.ok || c.code.empty()) return;
  // First invoke-virtual (getContext): receiver param v21 legalized
  // into v0 (no constants in that call).
  size_t inv1 = 0;
  std::vector<uint16_t> regs1;
  CHECK_MSG(find_invoke_35c(c.code, 0x6e, &inv1, &regs1),
            "first invoke-virtual present");
  if (regs1.size() == 1)
    CHECK_MSG(regs1[0] == 0, "getContext receiver must legalize to v0");
  // The const-string "window" must target v1 (receiver takes v0).
  size_t inv2 = inv1 + 3;
  std::vector<uint16_t> regs2;
  bool found2 = false;
  for (size_t i = inv1 + 3; i + 2 < c.code.size(); ++i) {
    if ((c.code[i] & 0xFF) == 0x6e) {
      found2 = find_invoke_35c(
          std::vector<uint16_t>(c.code.begin() + static_cast<long>(i),
                                 c.code.end()),
          0x6e, nullptr, &regs2);
      inv2 = i;
      break;
    }
  }
  CHECK_MSG(found2, "second invoke-virtual present");
  if (regs2.size() == 2) {
    // Scratch regs are assigned in operand order: the receiver (v16)
    // legalizes into v0, the constant into v1 — pairwise distinct, so
    // neither clobbers the other (D-INT-51).
    CHECK_MSG(regs2[0] == 0 && regs2[1] == 1,
              "getSystemService args must be {v0, v1} (D-INT-51)");
  } else {
    CHECK_MSG(false, "second invoke must have 2 args");
  }
  // const-string "window" -> v1, before the second invoke.
  bool const_to_v0 = false;
  for (size_t i = 0; i < inv2; ++i) {
    if ((c.code[i] & 0xFF) == 0x1a) {
      CHECK_MSG(((c.code[i] >> 8) & 0xF) == 1,
                "const-string window must target v1");
      const_to_v0 = true;
    }
  }
  CHECK_MSG(const_to_v0, "const-string window present");
  // Receiver legalization: move-object/from16 v0, v16 before the
  // second invoke (unit0 = 0x08 | (0 << 8) = 0x0008, unit1 = 16).
  bool has_recv_move = false;
  for (size_t i = 0; i + 1 < inv2; ++i)
    if (c.code[i] == 0x0008 && c.code[i + 1] == 0x0010)
      has_recv_move = true;
  CHECK_MSG(has_recv_move,
            "receiver legalization must be move-object/from16 v0, v16");
}

// D-INT-51: a call with more constant operands than scratch registers
// (5 constants, 6 operands) must fall back to /range, where each
// constant is materialized and copied into the invoke area one at a
// time instead of sharing v0.
static void test_invoke_range_many_consts() {
  IrFunction fn;
  fn.qualified_name = "测试.多参";
  fn.class_name = "测试";
  fn.signature.return_type = void_type();
  fn.signature.is_static = true;
  fn.signature.name = "多参";
  fn.signature.qualified_name = "测试.多参";
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  IrInstruction alloc;
  alloc.op = IrOp::Alloc;
  alloc.result = temp_val(0, class_type("android/widget/TextView"));
  alloc.class_name = "android/widget/TextView";
  alloc.range = make_range(0, 10, 1);
  bb.instructions.push_back(alloc);
  IrInstruction call;
  call.op = IrOp::CallVirtual;
  call.symbol = "mix";
  call.result = IrValue{};
  call.operands = {temp_val(0, class_type("android/widget/TextView")),
                   string_lit(0), const_int(1), string_lit(1),
                   const_int(2), string_lit(2)};
  call.signature.params = {class_type("java.lang.String"), i32_type(),
                           class_type("java.lang.String"), i32_type(),
                           class_type("java.lang.String")};
  call.signature.return_type = void_type();
  call.range = make_range(0, 10, 1);
  bb.instructions.push_back(call);
  bb.instructions.push_back(insn(IrOp::Return, IrValue{}, {}));
  fn.blocks.push_back(bb);
  IrModule module;
  module.module_name = "com.example.demo";
  module.string_table = {"a", "b", "c"};
  Diagnostics diags;
  CompiledMethod c = compile_ir_to_dalvik(fn, module, nullptr, diags);
  CHECK(c.ok);
  CHECK(!diags.has_errors());
  if (!c.ok || c.code.empty()) return;
  // Must use invoke-virtual/range (0x74), not 35c invoke-virtual
  // (0x6e): 6 operands and 5 constants exceed the 35c budget.
  bool has_35c = false, has_range = false;
  size_t range_at = 0;
  for (size_t i = 0; i + 2 < c.code.size(); ++i) {
    uint8_t op = static_cast<uint8_t>(c.code[i] & 0xFF);
    if (op == 0x6e) has_35c = true;
    if (op == 0x74) {
      has_range = true;
      range_at = i;
    }
  }
  CHECK_MSG(!has_35c, "must not use 35c invoke with 5 constants");
  CHECK_MSG(has_range, "must fall back to invoke-virtual/range");
  if (has_range) {
    // 3rc: unit0 = op | (count << 8); unit2 = invoke area base.
    // Layout: receiver temp v3, invoke area base v4 (6 slots).
    CHECK_MSG(((c.code[range_at] >> 8) & 0xFF) == 6,
              "invoke-range arg count must be 6");
    CHECK_MSG(c.code[range_at + 2] == 4, "invoke-range base must be v4");
  }
}

// D-INT-55: lifecycle override super call must target the carrier
// Activity's DEX superclass (NativeActivity), not the source class's
// Tiecode base (结绳.安卓.活动, which has no class_def in the DEX:
// ART rejects the invoke-super at verification and the app never
// starts). webview-demo and code-a-demo both carry such an override
// (super.onCreate); tts/overlay do not.
static IrFunction make_lifecycle_oncreate_fn() {
  IrFunction fn;
  fn.qualified_name = "示例.网页演示.网页演示.onCreate";
  fn.class_name = "示例.网页演示.网页演示";
  fn.is_lifecycle_override = true;
  fn.signature.return_type = void_type();
  fn.signature.is_static = false;
  fn.signature.has_this = true;
  fn.signature.this_type = class_type("示例.网页演示.网页演示");
  fn.signature.params = {class_type("android.os.Bundle")};
  fn.signature.name = "onCreate";
  fn.signature.qualified_name = "示例.网页演示.网页演示.onCreate";
  fn.params = {IrParam{"本对象", class_type("示例.网页演示.网页演示"), 0},
               IrParam{"savedInstanceState", class_type("android.os.Bundle"),
                       1}};
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  IrInstruction call;
  call.op = IrOp::CallSuper;
  call.symbol = "onCreate";
  call.operands = {param_val(0, class_type("示例.网页演示.网页演示")),
                   param_val(1, class_type("android.os.Bundle"))};
  call.signature.return_type = void_type();
  call.signature.params = {class_type("android.os.Bundle")};
  call.has_signature = true;
  call.range = make_range(0, 10, 1);
  bb.instructions.push_back(call);
  bb.instructions.push_back(insn(IrOp::Return, IrValue{}, {}));
  fn.blocks.push_back(bb);
  return fn;
}

static IrModule make_lifecycle_module() {
  IrModule module;
  module.module_name = "com.example.webviewdemo";
  IrClass cls;
  cls.qualified_name = "示例.网页演示.网页演示";
  cls.base_name = "结绳.安卓.活动";
  module.classes.push_back(cls);
  return module;
}

static void test_lifecycle_super_targets_carrier() {
  IrModule module = make_lifecycle_module();
  Diagnostics diags;
  DexCodeContext ctx;
  ctx.lifecycle_super_binary = "android/app/NativeActivity";
  CompiledMethod c = compile_ir_to_dalvik(make_lifecycle_oncreate_fn(),
                                          module, nullptr, diags, &ctx);
  CHECK(c.ok);
  CHECK(!diags.has_errors());
  if (!c.ok) return;
  // Exactly one method ref fixup (the invoke-super); its class must
  // be the carrier's DEX superclass, not the Tiecode base.
  CHECK_MSG(c.ref_fixups.size() == 1,
            "lifecycle super must emit one method ref");
  if (c.ref_fixups.size() == 1) {
    CHECK_MSG(c.ref_fixups[0].kind == DexRefFixup::Kind::Method,
              "super fixup must be a method ref");
    CHECK_MSG(c.ref_fixups[0].class_desc == "Landroid/app/NativeActivity;",
              "super must target the carrier DEX superclass");
    CHECK_MSG(c.ref_fixups[0].name == "onCreate",
              "super method name must be onCreate");
    CHECK_MSG(c.ref_fixups[0].proto == "(Landroid/os/Bundle;)V",
              "super proto must be onCreate(Bundle)");
  }
  // The invoke-super opcode (0x6f) must be present.
  bool has_super = false;
  for (uint16_t u : c.code)
    if ((u & 0xFF) == 0x6f) has_super = true;
  CHECK_MSG(has_super, "must emit invoke-super");
}

static void test_lifecycle_super_without_context_fails() {
  IrModule module = make_lifecycle_module();
  Diagnostics diags;
  // Negative control: without the carrier context the old code
  // silently emitted an invoke-super against the Tiecode base
  // (unresolvable in the DEX); the new code fails closed (TD-I-102).
  CompiledMethod c = compile_ir_to_dalvik(make_lifecycle_oncreate_fn(),
                                          module, nullptr, diags);
  CHECK_MSG(!c.ok, "lifecycle super without carrier context must fail");
  CHECK_MSG(diags.has_errors(),
            "missing carrier context must report an error");
}

// 第 4 阶段 C13：Suspend 到 DEX 即 TD-I-102（设计稿 §9.1/§10.3；
// 状态机不进 DEX，fail-closed，不静默跳过）。与 C7 的 D-63（任务
// API 调用降为 CallNative、在 DEX 下报 TD-I-102）与 C8 的任务组
// 调用同款 fail-closed，各管一段，不重复。
static IrFunction make_suspend_fn() {
  IrFunction fn;
  fn.qualified_name = "示例.协程演示.协程演示.取数$sm";
  fn.class_name = "示例.协程演示.协程演示";
  fn.signature.return_type = void_type();
  fn.signature.is_static = false;
  fn.signature.has_this = true;
  fn.signature.this_type = class_type("示例.协程演示.协程演示");
  fn.signature.name = "取数$sm";
  fn.signature.qualified_name = fn.qualified_name;
  fn.params = {IrParam{"本对象", class_type("示例.协程演示.协程演示"), 0}};
  fn.range = make_range(0, 10, 1);
  IrType task_ty;
  task_ty.kind = IrTypeKind::Task;
  IrBasicBlock bb;
  bb.id = 0;
  IrInstruction susp;
  susp.op = IrOp::Suspend;
  susp.operands = {temp_val(0, task_ty), const_int(1)};
  susp.range = make_range(0, 10, 1);
  bb.instructions.push_back(susp);
  bb.instructions.push_back(insn(IrOp::Return, IrValue{}, {}));
  fn.blocks.push_back(bb);
  return fn;
}

static void test_suspend_to_dex_fails_closed() {
  IrModule module;
  module.module_name = "com.example.corodemo";
  Diagnostics diags;
  CompiledMethod c = compile_ir_to_dalvik(make_suspend_fn(), module,
                                          nullptr, diags);
  CHECK_MSG(!c.ok, "Suspend to DEX must fail closed");
  CHECK_MSG(diags.has_errors(), "Suspend to DEX must report an error");
  CHECK_MSG(diags.first_error().code == "TD-I-102",
            "Suspend to DEX must report TD-I-102");
}

// 第 4 阶段 Q_rsqrt（S4-Q-5 选 (c)）：DEX 做移位——shl-int/long、
// 有符号 shr、无符号 ushr、ShrU（@code `>>>`）的 ushr；
// Bitcast（union 字段访问）报 TD-I-106。
static IrFunction make_shift_fn(const std::string& name, IrOp op,
                                IrTypeKind kind) {
  IrType t;
  t.kind = kind;
  IrFunction fn;
  fn.qualified_name = name;
  fn.class_name = "测试";
  fn.signature.return_type = t;
  fn.signature.params = {t, t};
  fn.signature.is_static = true;
  fn.signature.name = name;
  fn.signature.qualified_name = name;
  fn.params = {IrParam{"a", t, 0}, IrParam{"b", t, 1}};
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  bb.instructions.push_back(
      insn(op, temp_val(0, t), {param_val(0, t), param_val(1, t)}));
  bb.instructions.push_back(insn(IrOp::Return, IrValue{}, {temp_val(0, t)}));
  fn.blocks.push_back(bb);
  return fn;
}

static bool code_has_opcode(const CompiledMethod& c, uint16_t opcode) {
  for (uint16_t u : c.code)
    if ((u & 0xFF) == opcode) return true;
  return false;
}

static void test_shift_to_dex() {
  IrModule module;
  module.module_name = "com.example.shiftdemo";
  // i32 << : shl-int 0x98。
  {
    Diagnostics diags;
    CompiledMethod c = compile_ir_to_dalvik(
        make_shift_fn("测试.shl32", IrOp::Shl, IrTypeKind::I32), module,
        nullptr, diags);
    CHECK(c.ok);
    CHECK(code_has_opcode(c, 0x98));
  }
  // i64 >>（有符号）: shr-long 0xa4。
  {
    Diagnostics diags;
    CompiledMethod c = compile_ir_to_dalvik(
        make_shift_fn("测试.shr64", IrOp::Shr, IrTypeKind::I64), module,
        nullptr, diags);
    CHECK(c.ok);
    CHECK(code_has_opcode(c, 0xa4));
  }
  // u32 >>（无符号）: ushr-int 0x9a。
  {
    Diagnostics diags;
    CompiledMethod c = compile_ir_to_dalvik(
        make_shift_fn("测试.ushr32", IrOp::Shr, IrTypeKind::U32), module,
        nullptr, diags);
    CHECK(c.ok);
    CHECK(code_has_opcode(c, 0x9a));
  }
  // i64 >>>（ShrU）: ushr-long 0xa5。
  {
    Diagnostics diags;
    CompiledMethod c = compile_ir_to_dalvik(
        make_shift_fn("测试.shru64", IrOp::ShrU, IrTypeKind::I64), module,
        nullptr, diags);
    CHECK(c.ok);
    CHECK(code_has_opcode(c, 0xa5));
  }
}

static void test_bitcast_to_dex_fails_closed() {
  IrType f32;
  f32.kind = IrTypeKind::F32;
  IrFunction fn;
  fn.qualified_name = "测试.bitcast";
  fn.class_name = "测试";
  fn.signature.return_type = i32_type();
  fn.signature.params = {f32};
  fn.signature.is_static = true;
  fn.signature.name = "bitcast";
  fn.signature.qualified_name = fn.qualified_name;
  fn.params = {IrParam{"x", f32, 0}};
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  bb.instructions.push_back(
      insn(IrOp::Bitcast, temp_val(0, i32_type()), {param_val(0, f32)}));
  bb.instructions.push_back(
      insn(IrOp::Return, IrValue{}, {temp_val(0, i32_type())}));
  fn.blocks.push_back(bb);
  IrModule module;
  module.module_name = "com.example.bitcastdemo";
  Diagnostics diags;
  CompiledMethod c = compile_ir_to_dalvik(fn, module, nullptr, diags);
  CHECK_MSG(!c.ok, "Bitcast to DEX must fail closed");
  CHECK_MSG(diags.has_errors(), "Bitcast to DEX must report an error");
  CHECK_MSG(diags.first_error().code == "TD-I-106",
            "Bitcast to DEX must report TD-I-106");
}

// D-INT-56: a field access on an activity-chain class inside a $code
// method must reference the carrier Activity (where build_carriers
// materialized the field), not the Tiecode class (no class_def in the
// DEX: ART fails the iget/iput at runtime). Shape: tts-demo's $code$1
// reading #语音 (TextToSpeech) from the activity parameter.
static IrFunction make_code_field_load_fn() {
  IrFunction fn;
  fn.qualified_name = "示例.语音演示.语音演示$Code.$code$1";
  fn.class_name = "示例.语音演示.语音演示$Code";
  fn.signature.return_type = void_type();
  fn.signature.is_static = true;
  fn.signature.has_this = false;
  fn.signature.params = {class_type("示例.语音演示.语音演示")};
  fn.signature.name = "$code$1";
  fn.signature.qualified_name = fn.qualified_name;
  fn.params = {IrParam{"接收者", class_type("示例.语音演示.语音演示"), 0}};
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  IrInstruction ld;
  ld.op = IrOp::LoadField;
  // B2-4: TextToSpeech is a real Java class (DEX form) — the flag
  // must be set, or the $code field access fails closed (TD-I-102).
  ld.result = temp_val(0, class_type("android.speech.tts.TextToSpeech",
                                     true));
  ld.operands = {param_val(0, class_type("示例.语音演示.语音演示"))};
  ld.field_name = "语音";
  ld.class_name = "示例.语音演示.语音演示";
  ld.range = make_range(0, 10, 1);
  bb.instructions.push_back(ld);
  bb.instructions.push_back(insn(IrOp::Return, IrValue{}, {}));
  fn.blocks.push_back(bb);
  return fn;
}

static void test_code_field_rewritten_to_carrier() {
  IrModule module;
  module.module_name = "com.example.ttsdemo";
  IrClass cls;
  cls.qualified_name = "示例.语音演示.语音演示";
  cls.base_name = "结绳.安卓.活动";
  module.classes.push_back(cls);
  Diagnostics diags;
  DexCodeContext ctx;
  ctx.activity_classes = {"示例.语音演示.语音演示"};
  ctx.carrier_binary = "com/example/ttsdemo/TieDirectActivity";
  CompiledMethod c = compile_ir_to_dalvik(make_code_field_load_fn(), module,
                                          nullptr, diags, &ctx);
  CHECK(c.ok);
  CHECK(!diags.has_errors());
  if (!c.ok) return;
  CHECK_MSG(c.ref_fixups.size() == 1,
            "field load must emit one field ref");
  if (c.ref_fixups.size() == 1) {
    CHECK_MSG(c.ref_fixups[0].kind == DexRefFixup::Kind::Field,
              "field fixup must be a field ref");
    CHECK_MSG(c.ref_fixups[0].class_desc ==
                  "Lcom/example/ttsdemo/TieDirectActivity;",
              "field must reference the carrier Activity");
    CHECK_MSG(c.ref_fixups[0].name == "语音",
              "field name must be the activity field");
    CHECK_MSG(c.ref_fixups[0].proto == "Landroid/speech/tts/TextToSpeech;",
              "field type must be TextToSpeech");
  }
  // The iget-object opcode (0x54) must be present.
  bool has_iget = false;
  for (uint16_t u : c.code)
    if ((u & 0xFF) == 0x54) has_iget = true;
  CHECK_MSG(has_iget, "must emit iget-object");
}

static void test_code_field_without_context_keeps_owner() {
  IrModule module;
  module.module_name = "com.example.ttsdemo";
  IrClass cls;
  cls.qualified_name = "示例.语音演示.语音演示";
  cls.base_name = "结绳.安卓.活动";
  module.classes.push_back(cls);
  Diagnostics diags;
  // Negative control: without the activity context the field ref keeps
  // the Tiecode owner (the old behavior; unresolvable in the DEX).
  // The rewrite is fail-closed only for the super call (TD-I-102);
  // the field path keeps the owner so the absence is visible in the
  // fixup, not silently redirected.
  CompiledMethod c = compile_ir_to_dalvik(make_code_field_load_fn(), module,
                                          nullptr, diags);
  CHECK(c.ok);
  CHECK(!diags.has_errors());
  if (!c.ok) return;
  CHECK_MSG(c.ref_fixups.size() == 1,
            "field load must emit one field ref");
  if (c.ref_fixups.size() == 1) {
    CHECK_MSG(c.ref_fixups[0].class_desc ==
                  "L示例/语音演示/语音演示;",
              "without context the field keeps the Tiecode owner");
  }
}

// D-INT-57: a pure-write destination in a register >= 16 must not
// be pre-read. legalize4(dest, ...) emitted `move scratch, dest`
// before the defining instruction; for a first definition the source
// register is Undefined and ART rejects the method ("copy-reference
// v0<-v19 type=Undefined", overlay $code$0 @0x37). legalize_dest
// emits no pre-read; the defining instruction writes the scratch and
// the existing post-move copies it to dest. Shape: 14 int temps
// (ids 0-13) occupy v3-v16, so the result (id 14) lands in v17.
static IrFunction make_alloc_high_reg_fn() {
  IrFunction fn;
  fn.qualified_name = "测试.alloc_high";
  fn.class_name = "测试";
  fn.signature.return_type = void_type();
  fn.signature.is_static = true;
  fn.signature.name = "alloc_high";
  fn.signature.qualified_name = fn.qualified_name;
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  for (int i = 0; i < 14; ++i) {
    IrInstruction c;
    c.op = IrOp::ConstInt;
    c.result = temp_val(static_cast<uint32_t>(i), i32_type());
    c.result.int_value = 2;
    c.range = make_range(0, 10, 1);
    bb.instructions.push_back(c);
  }
  IrInstruction alloc;
  alloc.op = IrOp::Alloc;
  alloc.result =
      temp_val(14, class_type("android.view.WindowManager$LayoutParams"));
  alloc.class_name = "android.view.WindowManager$LayoutParams";
  alloc.range = make_range(0, 10, 1);
  bb.instructions.push_back(alloc);
  bb.instructions.push_back(insn(IrOp::Return, IrValue{}, {}));
  fn.blocks.push_back(bb);
  return fn;
}

static void test_alloc_high_reg_no_preread() {
  IrModule module;
  module.module_name = "测试";
  Diagnostics diags;
  CompiledMethod c =
      compile_ir_to_dalvik(make_alloc_high_reg_fn(), module, nullptr, diags);
  CHECK(c.ok);
  CHECK(!diags.has_errors());
  if (!c.ok) return;
  // Find the new-instance (0x22): it must write scratch v0, and no
  // move (0x01/0x04/0x07/0x02/0x05/0x08) may appear before it -- the
  // old code emitted `move-object v0, v17` here (the 0x37 defect).
  size_t ni = c.code.size();
  for (size_t i = 0; i < c.code.size(); ++i)
    if ((c.code[i] & 0xFF) == 0x22) {
      ni = i;
      break;
    }
  CHECK_MSG(ni < c.code.size(), "must emit new-instance");
  if (ni >= c.code.size()) return;
  CHECK_MSG(((c.code[ni] >> 8) & 0xFF) == 0,
            "new-instance must write scratch v0");
  bool move_before = false;
  for (size_t i = 0; i < ni; ++i) {
    uint16_t op = c.code[i] & 0xFF;
    if (op == 0x01 || op == 0x02 || op == 0x04 || op == 0x05 ||
        op == 0x07 || op == 0x08)
      move_before = true;
  }
  CHECK_MSG(!move_before, "no pre-read move before new-instance");
  // Post-move: move-object/from16 v17 <- v0 must follow.
  bool post_move = false;
  for (size_t i = ni + 2; i + 1 < c.code.size(); ++i) {
    if (c.code[i] == 0x1108 && c.code[i + 1] == 0x0000) post_move = true;
  }
  CHECK_MSG(post_move, "post-move must copy scratch to v17");
}

static IrFunction make_neg_high_reg_fn() {
  IrFunction fn;
  fn.qualified_name = "测试.neg_high";
  fn.class_name = "测试";
  fn.signature.return_type = void_type();
  fn.signature.is_static = true;
  fn.signature.name = "neg_high";
  fn.signature.qualified_name = fn.qualified_name;
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  for (int i = 0; i < 14; ++i) {
    IrInstruction c;
    c.op = IrOp::ConstInt;
    c.result = temp_val(static_cast<uint32_t>(i), i32_type());
    c.result.int_value = 2;
    c.range = make_range(0, 10, 1);
    bb.instructions.push_back(c);
  }
  IrInstruction neg;
  neg.op = IrOp::Neg;
  neg.result = temp_val(14, i32_type());
  neg.operands = {temp_val(0, i32_type())};
  neg.range = make_range(0, 10, 1);
  bb.instructions.push_back(neg);
  bb.instructions.push_back(insn(IrOp::Return, IrValue{}, {}));
  fn.blocks.push_back(bb);
  return fn;
}

static void test_neg_high_reg_no_preread() {
  IrModule module;
  module.module_name = "测试";
  Diagnostics diags;
  CompiledMethod c =
      compile_ir_to_dalvik(make_neg_high_reg_fn(), module, nullptr, diags);
  CHECK(c.ok);
  CHECK(!diags.has_errors());
  if (!c.ok) return;
  // The neg-int (0x7b) must be `neg-int v1, v3` (scratch dest, real
  // source); the old code emitted `move v1, v17` before it (overlay
  // $code$0 @0x3e/0x44/0x4a, same root cause as the Alloc case).
  size_t ni = c.code.size();
  for (size_t i = 0; i < c.code.size(); ++i)
    if ((c.code[i] & 0xFF) == 0x7b) {
      ni = i;
      break;
    }
  CHECK_MSG(ni < c.code.size(), "must emit neg-int");
  if (ni >= c.code.size()) return;
  CHECK_MSG(c.code[ni] == 0x317b, "neg-int must be v1, v3");
  bool move_before = false;
  for (size_t i = 0; i < ni; ++i) {
    uint16_t op = c.code[i] & 0xFF;
    if (op == 0x01 || op == 0x02 || op == 0x04 || op == 0x05 ||
        op == 0x07 || op == 0x08)
      move_before = true;
  }
  CHECK_MSG(!move_before, "no pre-read move before neg-int");
  // Post-move: move/from16 v17 <- v1 must follow.
  bool post_move = false;
  for (size_t i = ni + 1; i + 1 < c.code.size(); ++i) {
    if (c.code[i] == 0x1102 && c.code[i + 1] == 0x0001) post_move = true;
  }
  CHECK_MSG(post_move, "post-move must copy scratch to v17");
}

// D-INT-61: SynthNew 的 <init> invoke 实参是 [新实例, ...captured]
//（共 1 + N 个），outs_size 须按此算。code-a-demo $code$1（匿名
// Runnable，捕获 #计数 1 个 int）旧 outs_size 算成 1（只计 operands），
// ART 拒验 "[0x5] invalid argument count (2) exceeds outsSize (1)"。
// 此测试只编一个 SynthNew（捕获 1 个 int）+ return，验 outs_size == 2，
// 且发出的 invoke-direct（0x70）的 A 字段确为 2。
static void test_dint61_synth_new_outs_size() {
  IrModule module;
  module.module_name = "com.example.demo";
  IrSyntheticClass sc;
  sc.qualified_name = "示例.主窗口$1";
  sc.super_name = "java.lang.Object";
  sc.interfaces = {"java.lang.Runnable"};
  IrField cap_n;
  cap_n.name = "__cap_n";
  cap_n.type = i32_type();
  sc.captured_fields = {cap_n};
  sc.super_ctor_arg_count = 0;
  sc.super_ctor_arg_types = {};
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
  sc.methods.push_back(run);
  module.synthetic_classes.push_back(sc);
  // $code$1 形态：static，1 参（持有类实例），体为 SynthNew + return。
  IrFunction fn;
  fn.qualified_name = "示例.代码演示.代码演示$Code.$code$1";
  fn.class_name = "示例.代码演示.代码演示$Code";
  fn.signature.return_type = void_type();
  fn.signature.is_static = true;
  fn.signature.name = "$code$1";
  fn.signature.qualified_name =
      "示例.代码演示.代码演示$Code.$code$1";
  fn.signature.params = {class_type("示例.代码演示.代码演示")};
  fn.params = {
      IrParam{"持有", class_type("示例.代码演示.代码演示"), 0}};
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  IrInstruction synth =
      insn(IrOp::SynthNew, temp_val(0, class_type("示例.主窗口$1")),
           {const_int(5)});
  synth.class_name = "示例.主窗口$1";
  bb.instructions.push_back(synth);
  bb.instructions.push_back(insn(IrOp::Return, IrValue{}, {}));
  fn.blocks.push_back(bb);
  Diagnostics diags;
  CompiledMethod c = compile_ir_to_dalvik(fn, module, nullptr, diags);
  CHECK(c.ok);
  CHECK(!diags.has_errors());
  CHECK_MSG(c.outs_size == 2,
            "SynthNew(1 captured int) outs_size must be 2 (receiver + 1)");
  // 发出的 invoke-direct（0x70）A 字段须为 2。
  bool saw_init = false;
  for (size_t i = 0; i < c.code.size(); ++i) {
    if ((c.code[i] & 0xFF) == 0x70) {
      saw_init = true;
      CHECK_MSG(((c.code[i] >> 12) & 0xF) == 2,
                "synth <init> invoke-direct A must be 2");
    }
  }
  CHECK_MSG(saw_init, "must emit invoke-direct <init>");
}

// D-INT-89: 比较极性回归。emit_compare / emit_cmp_compare 必须在
// 条件成立时得 1、不成立时得 0（先 const/4 dest, 1，条件成立跳过
// const/4 dest, 0）。旧版先写 0 再写 1，条件成立跳过 1 得 0，
// 整个比较取反；$code$1 的 sy==0 / vh==dh 与 $3.run 的 ch2==0
// 在真机上读数全反。断言：if-<op> 的偏移为 3（跳过 const/4 0），
// 分支后一码元是 const/4 dest, 0，分支前最近的 const/4 同 dest
// 值为 1。
static bool check_compare_polarity(const std::vector<uint16_t>& code,
                                   uint16_t if_op) {
  for (size_t i = 0; i + 2 < code.size(); ++i) {
    if ((code[i] & 0xFF) != if_op) continue;
    // 偏移（i+1）必须为 3：分支指令 2 码元 + const/4 0 一码元。
    if (code[i + 1] != 3) return false;
    // 分支后一码元：const/4 dest, 0。
    if ((code[i + 2] & 0xFF) != 0x12) return false;
    if (((code[i + 2] >> 12) & 0xF) != 0) return false;
    uint16_t dest = (code[i + 2] >> 8) & 0xF;
    // 分支前找同 dest 的 const/4：其值须为 1。cmp-long 路径在分支
    // 前还有 const/4 scratch, 0（不同 dest），须跳过它继续往前找。
    for (size_t j = i; j-- > 0;) {
      if ((code[j] & 0xFF) == 0x12 && ((code[j] >> 8) & 0xF) == dest) {
        return ((code[j] >> 12) & 0xF) == 1;
      }
    }
    return false;
  }
  return false;
}

static IrFunction make_cmp_fn(IrOp op, const IrType& t) {
  IrFunction fn;
  fn.qualified_name = "测试.cmp";
  fn.class_name = "测试";
  fn.signature.return_type = i32_type();
  fn.signature.params = {t, t};
  fn.signature.is_static = true;
  fn.signature.name = "cmp";
  fn.signature.qualified_name = "测试.cmp";
  fn.params = {IrParam{"a", t, 0}, IrParam{"b", t, 1}};
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  bb.instructions.push_back(insn(op, temp_val(0, i32_type()),
                                 {param_val(0, t), param_val(1, t)}));
  bb.instructions.push_back(
      insn(IrOp::Return, IrValue{}, {temp_val(0, i32_type())}));
  fn.blocks.push_back(bb);
  return fn;
}

static void test_dint89_compare_polarity() {
  // 六种整数比较：Eq if-eq 0x32、Ne 0x33、Lt 0x34、Ge 0x35、
  // Gt 0x36、Le 0x37。
  static const struct {
    IrOp op;
    uint16_t if_op;
  } kCases[] = {{IrOp::Eq, 0x32}, {IrOp::Ne, 0x33}, {IrOp::Lt, 0x34},
                {IrOp::Ge, 0x35}, {IrOp::Gt, 0x36}, {IrOp::Le, 0x37}};
  for (const auto& c : kCases) {
    IrModule module;
    module.module_name = "com.example.demo";
    Diagnostics diags;
    CompiledMethod m =
        compile_ir_to_dalvik(make_cmp_fn(c.op, i32_type()), module,
                             nullptr, diags);
    CHECK(m.ok);
    CHECK(!diags.has_errors());
    CHECK_MSG(check_compare_polarity(m.code, c.if_op),
              "compare polarity (int)");
  }
  // 长整型 Eq 走 emit_cmp_compare（cmp-long + if-eq）。
  IrType i64;
  i64.kind = IrTypeKind::I64;
  IrModule module;
  module.module_name = "com.example.demo";
  Diagnostics diags;
  CompiledMethod m = compile_ir_to_dalvik(make_cmp_fn(IrOp::Eq, i64),
                                          module, nullptr, diags);
  CHECK(m.ok);
  CHECK(!diags.has_errors());
  CHECK_MSG(check_compare_polarity(m.code, 0x32),
            "compare polarity (i64 Eq)");
}

// D-INT-92: new-array 的类型索引须是数组类型（`[I`），不是元素
// 类型（`I`）。旧版发 `ir_type_descriptor(*result.type.element)`
// （元素描述符），ART 校验器拒非数组类型（`can't new-array
// class 'I' (not an array)`），整类校验失败，$code$0 因此查不到
// （webview $code$1 的 `new-array v1, v0, I`）。断言：各元素类型
// 的 Type fixup 值须为数组描述符。
static IrType array_of(const IrType& elem) {
  IrType t;
  t.kind = IrTypeKind::Array;
  t.element = std::make_shared<IrType>(elem);
  return t;
}

static IrFunction make_new_array_fn(const IrType& array_type) {
  IrFunction fn;
  fn.qualified_name = "测试.newarr";
  fn.class_name = "测试";
  fn.signature.return_type = void_type();
  fn.signature.params = {};
  fn.signature.is_static = true;
  fn.signature.name = "newarr";
  fn.signature.qualified_name = "测试.newarr";
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  bb.instructions.push_back(insn(IrOp::NewArray, temp_val(0, array_type),
                                 {const_int(2)}));
  bb.instructions.push_back(insn(IrOp::Return, IrValue{}, {}));
  fn.blocks.push_back(bb);
  return fn;
}

static void test_dint92_new_array_type() {
  IrType i64;
  i64.kind = IrTypeKind::I64;
  IrType f32;
  f32.kind = IrTypeKind::F32;
  IrType obj;
  obj.kind = IrTypeKind::Object;
  IrType text;
  text.kind = IrTypeKind::Text;
  static const struct {
    IrType array_type;
    const char* want_desc;
  } kCases[] = {
      {array_of(i32_type()), "[I"},
      {array_of(i64), "[J"},
      {array_of(f32), "[F"},
      {array_of(obj), "[Ljava/lang/Object;"},
      {array_of(text), "[Ljava/lang/String;"},
      {array_of(array_of(i32_type())), "[[I"},
  };
  for (const auto& c : kCases) {
    IrModule module;
    module.module_name = "com.example.demo";
    Diagnostics diags;
    CompiledMethod m =
        compile_ir_to_dalvik(make_new_array_fn(c.array_type), module,
                             nullptr, diags);
    CHECK(m.ok);
    CHECK(!diags.has_errors());
    // 找到 new-array（0x23）码元，其后一码元（类型索引）须有 Type
    // fixup，值须为数组描述符。
    bool found = false;
    for (size_t i = 0; i + 1 < m.code.size(); ++i) {
      if ((m.code[i] & 0xFF) != 0x23) continue;
      for (const auto& f : m.ref_fixups) {
        if (f.kind == DexRefFixup::Kind::Type &&
            f.code_offset == i + 1) {
          found = true;
          CHECK_MSG(f.value == c.want_desc,
                    "new-array type fixup must be the array descriptor");
        }
      }
    }
    CHECK_MSG(found, "new-array must carry a Type fixup");
  }
}

// B2-4 (S4-B2-4 (a)): $code 读写纯原生类活动字段 fail-closed。
// 旧行为（B2-0 探针确证）：load/store 任务组编译通过、发出悬空
// L结绳/安卓/任务组; 引用（D-80 称 fail-closed 是误记）；现纯原生类
// 字段在 $code 内读写报 TD-I-102“字段类型无 DEX 描述符”，不发悬空
// 引用。绑定类（有 DEX 形态）仍直通其实 L 描述符；Task 种仍
// fail-closed（D-76 同款）；未决议标志同样 fail-closed。
static IrFunction make_code_field_fn(bool is_load,
                                     const std::string& type_name,
                                     IrTypeKind kind,
                                     std::optional<bool> has_dex_form) {
  IrFunction fn;
  fn.qualified_name = "示例.任务组演示.任务组演示$Code.$code$0";
  fn.class_name = "示例.任务组演示.任务组演示$Code";
  fn.signature.return_type = void_type();
  fn.signature.is_static = true;
  fn.signature.has_this = false;
  fn.signature.params = {
      class_type("示例.任务组演示.任务组演示", false)};
  fn.signature.name = "$code$0";
  fn.signature.qualified_name = fn.qualified_name;
  fn.params = {IrParam{"接收者",
                       class_type("示例.任务组演示.任务组演示", false), 0}};
  fn.range = make_range(0, 10, 1);
  IrType field_type;
  field_type.kind = kind;
  field_type.qualified_name = type_name;
  field_type.has_dex_form = has_dex_form;
  IrBasicBlock bb;
  bb.id = 0;
  IrInstruction fa;
  fa.op = is_load ? IrOp::LoadField : IrOp::StoreField;
  if (is_load) {
    fa.result = temp_val(0, field_type);
    fa.operands = {
        param_val(0, class_type("示例.任务组演示.任务组演示", false))};
  } else {
    fa.operands = {
        param_val(0, class_type("示例.任务组演示.任务组演示", false)),
        temp_val(1, field_type)};
  }
  fa.field_name = "当前组";
  fa.class_name = "示例.任务组演示.任务组演示";
  fa.range = make_range(0, 10, 1);
  bb.instructions.push_back(fa);
  bb.instructions.push_back(insn(IrOp::Return, IrValue{}, {}));
  fn.blocks.push_back(bb);
  return fn;
}

static void test_code_field_pure_native_fails_closed() {
  IrModule module;
  module.module_name = "com.example.taskgroupdemo";
  IrClass cls;
  cls.qualified_name = "示例.任务组演示.任务组演示";
  cls.base_name = "结绳.安卓.活动";
  module.classes.push_back(cls);
  DexCodeContext ctx;
  ctx.activity_classes = {"示例.任务组演示.任务组演示"};
  ctx.carrier_binary = "com/example/taskgroupdemo/TieDirectActivity";
  struct Case {
    const char* label;
    bool is_load;
    const char* type_name;
    IrTypeKind kind;
    std::optional<bool> has_dex_form;
    bool expect_ok;
    const char* expect_proto;  // null when no field fixup is expected
  };
  static const Case cases[] = {
      {"load 任务组", true, "结绳.安卓.任务组", IrTypeKind::Class, false,
       false, nullptr},
      {"store 任务组", false, "结绳.安卓.任务组", IrTypeKind::Class,
       false, false, nullptr},
      {"load 权限结果", true, "结绳.安卓.权限结果", IrTypeKind::Class,
       false, false, nullptr},
      {"load 用户类", true, "示例.用户数据", IrTypeKind::Class, false,
       false, nullptr},
      {"load Intent", true, "android.content.Intent", IrTypeKind::Class,
       true, true, "Landroid/content/Intent;"},
      {"load Task", true, "", IrTypeKind::Task, std::nullopt, false,
       nullptr},
      // 未决议标志（nullopt）同样 fail-closed：B2-0 探针的旧装配
      // （无标志）即此形态，旧代码下编译通过发悬空 L。
      {"load 任务组 未决议", true, "结绳.安卓.任务组", IrTypeKind::Class,
       std::nullopt, false, nullptr},
  };
  for (const Case& c : cases) {
    Diagnostics diags;
    CompiledMethod m = compile_ir_to_dalvik(
        make_code_field_fn(c.is_load, c.type_name, c.kind,
                           c.has_dex_form),
        module, nullptr, diags, &ctx);
    if (c.expect_ok) {
      CHECK_MSG(m.ok, c.label);
      CHECK_MSG(!diags.has_errors(), c.label);
      bool found_proto = false;
      for (const auto& f : m.ref_fixups) {
        if (f.kind == DexRefFixup::Kind::Field && c.expect_proto != nullptr)
          found_proto = found_proto || f.proto == c.expect_proto;
      }
      CHECK_MSG(found_proto, c.label);
    } else {
      CHECK_MSG(!m.ok, c.label);
      CHECK_MSG(diags.has_errors(), c.label);
      if (diags.has_errors()) {
        CHECK_MSG(diags.first_error().code == "TD-I-102", c.label);
        CHECK_MSG(diags.first_error().message.find(
                      "字段类型无 DEX 描述符") != std::string::npos,
                  c.label);
      }
      bool has_field_fixup = false;
      for (const auto& f : m.ref_fixups)
        if (f.kind == DexRefFixup::Kind::Field) has_field_fixup = true;
      CHECK_MSG(!has_field_fixup, c.label);
    }
  }
}

int main() {
  test_compile_add();
  test_compile_branch();
  test_compile_uncovered_throw();
  test_compile_end_to_end();
  test_invoke_static_cross_class();
  test_move_result_dest_wide();
  test_invoke_mixed_const_args();
  test_invoke_wide_receiver_plus_const();
  test_invoke_range_many_consts();
  test_lifecycle_super_targets_carrier();
  test_lifecycle_super_without_context_fails();
  test_suspend_to_dex_fails_closed();  // 第 4 阶段 C13：Suspend 即 TD-I-102
  test_shift_to_dex();  // 第 4 阶段 Q_rsqrt：DEX 移位 shl/shr/ushr
  test_bitcast_to_dex_fails_closed();  // 第 4 阶段 Q_rsqrt：Bitcast 即 TD-I-106
  test_code_field_rewritten_to_carrier();
  test_code_field_without_context_keeps_owner();
  test_alloc_high_reg_no_preread();
  test_neg_high_reg_no_preread();
  test_dint61_synth_new_outs_size();
  test_dint89_compare_polarity();
  test_dint92_new_array_type();
  test_code_field_pure_native_fails_closed();  // B2-4：$code 纯原生字段 fail-closed
  std::printf("TOTAL: %d passed, %d failed, 0 skipped\n",
              g_checks - g_failures, g_failures);
  return g_failures == 0 ? 0 : 1;
}
