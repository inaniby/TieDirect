// Backend-aarch64 unit tests (L1/L2). Builds IR modules by hand against
// the real src/ir/ir.h (the shape ir_builder produces), runs the backend,
// and checks calling-convention layout, register allocation, instruction
// selection, ELF structure, the entry wrapper and the DEX stub
// in-process. The external checks (readelf/objdump/nm/link/qemu) live
// in run_tests.py and consume the greeting.o written here.
//
// Usage: test_backend [output-dir]   (writes greeting.o there)
#include <cstdint>
#include <cstring>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "backend-aarch64/aarch64_backend.h"
#include "backend-aarch64/calling_convention.h"
#include "backend-aarch64/dwarf.h"
#include "backend-aarch64/elf_writer.h"
#include "backend-aarch64/isel.h"
#include "backend-aarch64/jni_calls.h"
#include "backend-aarch64/regalloc.h"
#include "backend-dex/dex_backend.h"
#include "ir/ir.h"
#include "runtime/td_jni_cache.h"

namespace {

using namespace tiedirect;

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* expr, int line) {
  if (cond) {
    ++g_pass;
  } else {
    ++g_fail;
    std::cout << "FAIL line " << line << ": " << expr << "\n";
  }
}
#define CHECK(c) check((c), #c, __LINE__)

// ------------------------------------------------------------ IR helpers
IrType ty(IrTypeKind kind) { return ir_type(kind); }
IrType class_ty(const std::string& name) {
  IrType t;
  t.kind = IrTypeKind::Class;
  t.qualified_name = name;
  return t;
}
IrType array_ty(const IrType& elem) {
  IrType t;
  t.kind = IrTypeKind::Array;
  t.element = std::make_shared<IrType>(elem);
  return t;
}

SourceRange range(uint32_t file, uint32_t line, uint32_t col = 1) {
  SourceRange r;
  r.begin = SourceLoc{file, line, col};
  r.end = r.begin;
  return r;
}

IrSignature sig(IrType ret, std::vector<IrType> params, bool has_this = false,
                IrType this_ty = IrType{}) {
  IrSignature s;
  s.return_type = ret;
  s.params = params;
  s.has_this = has_this;
  s.this_type = this_ty;
  return s;
}

IrValue temp(uint32_t id, IrType type) {
  IrValue v;
  v.kind = IrValue::Kind::Temp;
  v.id = id;
  v.type = type;
  return v;
}
IrValue const_int(int64_t value, IrType type) {
  IrValue v;
  v.kind = IrValue::Kind::ConstInt;
  v.int_value = value;
  v.type = type;
  return v;
}
IrValue param_value(uint32_t id, IrType type) {
  IrValue v;
  v.kind = IrValue::Kind::Param;
  v.id = id;
  v.type = type;
  return v;
}
IrInstruction instr(IrOp op, SourceRange r = range(0, 12)) {
  IrInstruction in;
  in.op = op;
  in.range = r;
  return in;
}

IrInstruction with_result(IrInstruction in, uint32_t id, IrType type) {
  in.result = temp(id, type);
  return in;
}

IrBasicBlock block(uint32_t id, std::vector<IrInstruction> insts) {
  IrBasicBlock b;
  b.id = id;
  b.instructions = insts;
  b.range = range(0, 12);
  return b;
}

// Entry block prologue as ir_builder emits it: StoreLocal(slot, Param)
// for every parameter, in order (§3.4 #3).
std::vector<IrInstruction> entry_stores(const IrFunction& fn) {
  std::vector<IrInstruction> out;
  for (const IrParam& p : fn.params) {
    IrInstruction store = instr(IrOp::StoreLocal, fn.range);
    store.slot = p.slot;
    store.operands = {param_value(p.slot, p.type)};
    out.push_back(store);
  }
  return out;
}

void append(std::vector<IrInstruction>& v,
            std::vector<IrInstruction> more) {
  for (IrInstruction& in : more) v.push_back(std::move(in));
}

// ------------------------------------------------------------ test modules
const char* kWindow = "示例.应用.主窗口";
const char* kActivityBase = "活动";  // builtin base, not in this module

// Greeting program (design §8.1 shape): class 主窗口 : 活动 with a
// 创建完毕 handler that prints "你好 TieDirect" via CallNative
// td_string_from_utf8 + CallBuiltin td_print, plus arithmetic / field /
// float / virtual-call / array / conversion functions for coverage.
IrModule make_greeting_module() {
  IrModule mod;
  mod.module_name = "示例.应用";
  mod.files = {"主窗口.t"};
  mod.string_table = {"你好 TieDirect"};

  const IrType window_ty = class_ty(kWindow);
  const SourceRange loc = range(0, 12);

  IrClass window;
  window.qualified_name = kWindow;
  window.base_name = kActivityBase;  // missing base: empty prefix (real case)
  window.fields = {IrField{"次数", ty(IrTypeKind::I32), false},
                   IrField{"静态计数", ty(IrTypeKind::I64), true}};
  auto method = [&](const std::string& name, IrSignature signature,
                    uint32_t slot, bool is_static = false) {
    IrMethodInfo info;
    info.name = name;
    info.signature = signature;
    info.signature.name = name;
    info.signature.qualified_name = std::string(kWindow) + "." + name;
    info.vtable_slot = slot;
    info.is_static = is_static;
    return info;
  };
  window.methods = {
      method("创建完毕", sig(ty(IrTypeKind::Void), {}, true, window_ty), 0),
      method("加法", sig(ty(IrTypeKind::I32), {ty(IrTypeKind::I32), ty(IrTypeKind::I32)}, true, window_ty), 1),
      method("除法", sig(ty(IrTypeKind::I64), {ty(IrTypeKind::I64), ty(IrTypeKind::I64)}, true, window_ty), 2),
      method("计数加一", sig(ty(IrTypeKind::Void), {}, true, window_ty), 3),
      method("调用加法", sig(ty(IrTypeKind::I32), {window_ty, ty(IrTypeKind::I32), ty(IrTypeKind::I32)}, true, window_ty), 4),
      method("模", sig(ty(IrTypeKind::I32), {ty(IrTypeKind::I32), ty(IrTypeKind::I32)}, true, window_ty), 5),
  };
  window.events = {IrEventInfo{"创建完毕", 1,
                               std::string(kWindow) + ".创建完毕"}};
  mod.classes = {window};

  auto new_fn = [&](const std::string& name, IrSignature signature,
                    std::vector<IrParam> params, bool is_handler) {
    IrFunction fn;
    fn.qualified_name = name;
    fn.class_name = kWindow;
    fn.signature = signature;
    fn.params = params;
    fn.range = loc;
    fn.is_event_handler = is_handler;
    return fn;
  };
  auto param = [](const std::string& name, IrType type, uint32_t slot) {
    IrParam p;
    p.name = name;
    p.type = type;
    p.slot = slot;
    return p;
  };

  // 创建完毕 handler: td_print(td_string_from_utf8(0)).
  {
    IrFunction fn = new_fn(std::string(kWindow) + ".创建完毕",
                           sig(ty(IrTypeKind::Void), {}, true, window_ty),
                           {param("本对象", window_ty, 0)}, true);
    std::vector<IrInstruction> insts = entry_stores(fn);
    IrInstruction str = with_result(instr(IrOp::CallNative, loc), 0,
                                    ty(IrTypeKind::Text));
    str.symbol = "td_string_from_utf8";
    str.signature = sig(ty(IrTypeKind::Text), {ty(IrTypeKind::I32)});
    str.has_signature = true;
    str.operands = {const_int(0, ty(IrTypeKind::I32))};
    insts.push_back(str);
    IrInstruction call = instr(IrOp::CallBuiltin, loc);
    call.symbol = "td_print";
    call.signature = sig(ty(IrTypeKind::Void), {ty(IrTypeKind::Text)});
    call.has_signature = true;
    call.operands = {temp(0, ty(IrTypeKind::Text))};
    insts.push_back(call);
    insts.push_back(instr(IrOp::Return, loc));
    fn.blocks = {block(0, insts)};
    mod.functions.push_back(fn);
  }

  // 加法 method: return a + b (vtable slot 1).
  {
    IrFunction fn = new_fn(
        std::string(kWindow) + ".加法",
        sig(ty(IrTypeKind::I32),
            {ty(IrTypeKind::I32), ty(IrTypeKind::I32)}, true, window_ty),
        {param("本对象", window_ty, 0), param("甲", ty(IrTypeKind::I32), 1),
         param("乙", ty(IrTypeKind::I32), 2)},
        false);
    std::vector<IrInstruction> insts = entry_stores(fn);
    IrInstruction l0 = with_result(instr(IrOp::LoadLocal, loc), 0,
                                   ty(IrTypeKind::I32));
    l0.slot = 1;
    IrInstruction l1 = with_result(instr(IrOp::LoadLocal, loc), 1,
                                   ty(IrTypeKind::I32));
    l1.slot = 2;
    IrInstruction sum = with_result(instr(IrOp::Add, loc), 2,
                                    ty(IrTypeKind::I32));
    sum.operands = {temp(0, ty(IrTypeKind::I32)),
                    temp(1, ty(IrTypeKind::I32))};
    IrInstruction ret = instr(IrOp::Return, loc);
    ret.operands = {temp(2, ty(IrTypeKind::I32))};
    append(insts, {l0, l1, sum, ret});
    fn.blocks = {block(0, insts)};
    mod.functions.push_back(fn);
  }

  // 除法 method: return a / b (i64, exercises the div-zero trap).
  {
    IrFunction fn = new_fn(
        std::string(kWindow) + ".除法",
        sig(ty(IrTypeKind::I64),
            {ty(IrTypeKind::I64), ty(IrTypeKind::I64)}, true, window_ty),
        {param("本对象", window_ty, 0), param("甲", ty(IrTypeKind::I64), 1),
         param("乙", ty(IrTypeKind::I64), 2)},
        false);
    std::vector<IrInstruction> insts = entry_stores(fn);
    IrInstruction l0 = with_result(instr(IrOp::LoadLocal, loc), 0,
                                   ty(IrTypeKind::I64));
    l0.slot = 1;
    IrInstruction l1 = with_result(instr(IrOp::LoadLocal, loc), 1,
                                   ty(IrTypeKind::I64));
    l1.slot = 2;
    IrInstruction q = with_result(instr(IrOp::Div, loc), 2,
                                  ty(IrTypeKind::I64));
    q.operands = {temp(0, ty(IrTypeKind::I64)),
                  temp(1, ty(IrTypeKind::I64))};
    IrInstruction ret = instr(IrOp::Return, loc);
    ret.operands = {temp(2, ty(IrTypeKind::I64))};
    append(insts, {l0, l1, q, ret});
    fn.blocks = {block(0, insts)};
    mod.functions.push_back(fn);
  }

  // 模 method: return a % b (i32, exercises sdiv + msub).
  {
    IrFunction fn = new_fn(
        std::string(kWindow) + ".模",
        sig(ty(IrTypeKind::I32),
            {ty(IrTypeKind::I32), ty(IrTypeKind::I32)}, true, window_ty),
        {param("本对象", window_ty, 0), param("甲", ty(IrTypeKind::I32), 1),
         param("乙", ty(IrTypeKind::I32), 2)},
        false);
    std::vector<IrInstruction> insts = entry_stores(fn);
    IrInstruction l0 = with_result(instr(IrOp::LoadLocal, loc), 0,
                                   ty(IrTypeKind::I32));
    l0.slot = 1;
    IrInstruction l1 = with_result(instr(IrOp::LoadLocal, loc), 1,
                                   ty(IrTypeKind::I32));
    l1.slot = 2;
    IrInstruction m = with_result(instr(IrOp::Mod, loc), 2,
                                  ty(IrTypeKind::I32));
    m.operands = {temp(0, ty(IrTypeKind::I32)),
                  temp(1, ty(IrTypeKind::I32))};
    IrInstruction ret = instr(IrOp::Return, loc);
    ret.operands = {temp(2, ty(IrTypeKind::I32))};
    append(insts, {l0, l1, m, ret});
    fn.blocks = {block(0, insts)};
    mod.functions.push_back(fn);
  }

  // 计数加一 method: 次数 = 次数 + 1 (field load/store).
  {
    IrFunction fn = new_fn(std::string(kWindow) + ".计数加一",
                           sig(ty(IrTypeKind::Void), {}, true, window_ty),
                           {param("本对象", window_ty, 0)}, false);
    std::vector<IrInstruction> insts = entry_stores(fn);
    IrInstruction self = with_result(instr(IrOp::LoadLocal, loc), 0,
                                     window_ty);
    self.slot = 0;
    IrInstruction load = with_result(instr(IrOp::LoadField, loc), 1,
                                     ty(IrTypeKind::I32));
    load.operands = {temp(0, window_ty)};
    load.field_name = "次数";
    load.class_name = kWindow;
    IrInstruction one = with_result(instr(IrOp::ConstInt, loc), 2,
                                    ty(IrTypeKind::I32));
    one.operands = {const_int(1, ty(IrTypeKind::I32))};
    IrInstruction sum = with_result(instr(IrOp::Add, loc), 3,
                                    ty(IrTypeKind::I32));
    sum.operands = {temp(1, ty(IrTypeKind::I32)),
                    temp(2, ty(IrTypeKind::I32))};
    IrInstruction store = instr(IrOp::StoreField, loc);
    store.operands = {temp(0, window_ty), temp(3, ty(IrTypeKind::I32))};
    store.field_name = "次数";
    store.class_name = kWindow;
    IrInstruction ret = instr(IrOp::Return, loc);
    append(insts, {self, load, one, sum, store, ret});
    fn.blocks = {block(0, insts)};
    mod.functions.push_back(fn);
  }

  // 调用加法: virtual call through vtable slot 1.
  {
    IrFunction fn = new_fn(
        std::string(kWindow) + ".调用加法",
        sig(ty(IrTypeKind::I32),
            {window_ty, ty(IrTypeKind::I32), ty(IrTypeKind::I32)}, true,
            window_ty),
        {param("本对象", window_ty, 0), param("对方", window_ty, 1),
         param("甲", ty(IrTypeKind::I32), 2),
         param("乙", ty(IrTypeKind::I32), 3)},
        false);
    std::vector<IrInstruction> insts = entry_stores(fn);
    IrInstruction recv = with_result(instr(IrOp::LoadLocal, loc), 0,
                                     window_ty);
    recv.slot = 1;
    IrInstruction a = with_result(instr(IrOp::LoadLocal, loc), 1,
                                  ty(IrTypeKind::I32));
    a.slot = 2;
    IrInstruction b = with_result(instr(IrOp::LoadLocal, loc), 2,
                                  ty(IrTypeKind::I32));
    b.slot = 3;
    IrInstruction call = with_result(instr(IrOp::CallVirtual, loc), 3,
                                     ty(IrTypeKind::I32));
    call.slot = 1;
    call.symbol = "加法";
    call.signature = sig(ty(IrTypeKind::I32),
                         {ty(IrTypeKind::I32), ty(IrTypeKind::I32)}, true,
                         window_ty);
    call.has_signature = true;
    call.operands = {temp(0, window_ty), temp(1, ty(IrTypeKind::I32)),
                     temp(2, ty(IrTypeKind::I32))};
    IrInstruction ret = instr(IrOp::Return, loc);
    ret.operands = {temp(3, ty(IrTypeKind::I32))};
    append(insts, {recv, a, b, call, ret});
    fn.blocks = {block(0, insts)};
    mod.functions.push_back(fn);
  }

  // 浮点加: top-level f64 add (exercises the float temp pool).
  {
    IrFunction fn;
    fn.qualified_name = "示例.应用.浮点加";
    fn.signature = sig(ty(IrTypeKind::F64),
                       {ty(IrTypeKind::F64), ty(IrTypeKind::F64)});
    fn.params = {param("甲", ty(IrTypeKind::F64), 0),
                 param("乙", ty(IrTypeKind::F64), 1)};
    fn.range = loc;
    std::vector<IrInstruction> insts = entry_stores(fn);
    IrInstruction l0 = with_result(instr(IrOp::LoadLocal, loc), 0,
                                   ty(IrTypeKind::F64));
    l0.slot = 0;
    IrInstruction l1 = with_result(instr(IrOp::LoadLocal, loc), 1,
                                   ty(IrTypeKind::F64));
    l1.slot = 1;
    IrInstruction sum = with_result(instr(IrOp::Add, loc), 2,
                                    ty(IrTypeKind::F64));
    sum.operands = {temp(0, ty(IrTypeKind::F64)),
                    temp(1, ty(IrTypeKind::F64))};
    IrInstruction ret = instr(IrOp::Return, loc);
    ret.operands = {temp(2, ty(IrTypeKind::F64))};
    append(insts, {l0, l1, sum, ret});
    fn.blocks = {block(0, insts)};
    mod.functions.push_back(fn);
  }

  // 转换: i32 -> f64 (exercises Conv / scvtf).
  {
    IrFunction fn;
    fn.qualified_name = "示例.应用.转换";
    fn.signature = sig(ty(IrTypeKind::F64), {ty(IrTypeKind::I32)});
    fn.params = {param("甲", ty(IrTypeKind::I32), 0)};
    fn.range = loc;
    std::vector<IrInstruction> insts = entry_stores(fn);
    IrInstruction l0 = with_result(instr(IrOp::LoadLocal, loc), 0,
                                   ty(IrTypeKind::I32));
    l0.slot = 0;
    IrInstruction conv = with_result(instr(IrOp::Conv, loc), 1,
                                     ty(IrTypeKind::F64));
    conv.operands = {temp(0, ty(IrTypeKind::I32))};
    IrInstruction ret = instr(IrOp::Return, loc);
    ret.operands = {temp(1, ty(IrTypeKind::F64))};
    append(insts, {l0, conv, ret});
    fn.blocks = {block(0, insts)};
    mod.functions.push_back(fn);
  }

  // 数组首元: CheckBounds + LoadElem on an i32 array parameter.
  {
    IrFunction fn;
    fn.qualified_name = "示例.应用.数组首元";
    fn.signature = sig(ty(IrTypeKind::I32), {array_ty(ty(IrTypeKind::I32))});
    fn.params = {param("数组", array_ty(ty(IrTypeKind::I32)), 0)};
    fn.range = loc;
    std::vector<IrInstruction> insts = entry_stores(fn);
    IrInstruction arr = with_result(instr(IrOp::LoadLocal, loc), 0,
                                    array_ty(ty(IrTypeKind::I32)));
    arr.slot = 0;
    IrInstruction chk = instr(IrOp::CheckBounds, loc);
    chk.operands = {const_int(0, ty(IrTypeKind::I32)),
                    temp(0, array_ty(ty(IrTypeKind::I32)))};
    IrInstruction ld = with_result(instr(IrOp::LoadElem, loc), 1,
                                   ty(IrTypeKind::I32));
    ld.operands = {temp(0, array_ty(ty(IrTypeKind::I32))),
                   const_int(0, ty(IrTypeKind::I32))};
    IrInstruction ret = instr(IrOp::Return, loc);
    ret.operands = {temp(1, ty(IrTypeKind::I32))};
    append(insts, {arr, chk, ld, ret});
    fn.blocks = {block(0, insts)};
    mod.functions.push_back(fn);
  }

  // 新数组: NewArray + StoreElem + LoadElem.
  {
    IrFunction fn;
    fn.qualified_name = "示例.应用.新数组";
    fn.signature = sig(ty(IrTypeKind::I32), {});
    fn.range = loc;
    std::vector<IrInstruction> insts;
    IrInstruction na = with_result(instr(IrOp::NewArray, loc), 0,
                                   array_ty(ty(IrTypeKind::I32)));
    na.operands = {const_int(3, ty(IrTypeKind::I32))};
    IrInstruction se = instr(IrOp::StoreElem, loc);
    se.operands = {temp(0, array_ty(ty(IrTypeKind::I32))),
                   const_int(0, ty(IrTypeKind::I32)),
                   const_int(42, ty(IrTypeKind::I32))};
    IrInstruction ld = with_result(instr(IrOp::LoadElem, loc), 1,
                                   ty(IrTypeKind::I32));
    ld.operands = {temp(0, array_ty(ty(IrTypeKind::I32))),
                   const_int(0, ty(IrTypeKind::I32))};
    IrInstruction ret = instr(IrOp::Return, loc);
    ret.operands = {temp(1, ty(IrTypeKind::I32))};
    append(insts, {na, se, ld, ret});
    fn.blocks = {block(0, insts)};
    mod.functions.push_back(fn);
  }

  // 是否窗口: IsInstance against 主窗口 (receiver typed as Object).
  {
    IrFunction fn;
    fn.qualified_name = "示例.应用.是否窗口";
    fn.signature = sig(ty(IrTypeKind::Bool), {ty(IrTypeKind::Object)});
    fn.params = {param("对象", ty(IrTypeKind::Object), 0)};
    fn.range = loc;
    std::vector<IrInstruction> insts = entry_stores(fn);
    IrInstruction obj = with_result(instr(IrOp::LoadLocal, loc), 0,
                                    ty(IrTypeKind::Object));
    obj.slot = 0;
    IrInstruction chk = with_result(instr(IrOp::IsInstance, loc), 1,
                                    ty(IrTypeKind::Bool));
    chk.operands = {temp(0, ty(IrTypeKind::Object))};
    chk.class_name = kWindow;
    IrInstruction ret = instr(IrOp::Return, loc);
    ret.operands = {temp(1, ty(IrTypeKind::Bool))};
    append(insts, {obj, chk, ret});
    fn.blocks = {block(0, insts)};
    mod.functions.push_back(fn);
  }

  // 读静态: LoadStatic of the class's static field.
  {
    IrFunction fn;
    fn.qualified_name = "示例.应用.读静态";
    fn.signature = sig(ty(IrTypeKind::I64), {});
    fn.range = loc;
    IrInstruction ld = with_result(instr(IrOp::LoadStatic, loc), 0,
                                   ty(IrTypeKind::I64));
    ld.symbol = std::string(kWindow) + ".静态计数";
    IrInstruction ret = instr(IrOp::Return, loc);
    ret.operands = {temp(0, ty(IrTypeKind::I64))};
    fn.blocks = {block(0, {ld, ret})};
    mod.functions.push_back(fn);
  }

  IrGlobal counter;
  counter.qualified_name = "示例.应用.计数";
  counter.type = ty(IrTypeKind::I64);
  mod.globals.push_back(counter);
  IrGlobal empty_slot;
  empty_slot.qualified_name = "示例.应用.空位";
  empty_slot.type = ty(IrTypeKind::I64);
  mod.globals.push_back(empty_slot);
  return mod;
}

// Function returning a 64-bit constant (encoder coverage).
IrFunction make_const_fn() {
  IrFunction fn;
  fn.qualified_name = "示例.应用.大常量";
  fn.signature = sig(ty(IrTypeKind::I64), {});
  fn.range = range(0, 1);
  IrInstruction c = with_result(instr(IrOp::ConstInt), 0,
                                ty(IrTypeKind::I64));
  c.operands = {const_int(0x123456789ABCDEF0LL, ty(IrTypeKind::I64))};
  IrInstruction ret = instr(IrOp::Return);
  ret.operands = {temp(0, ty(IrTypeKind::I64))};
  fn.blocks = {block(0, {c, ret})};
  return fn;
}

// Function with 10 simultaneously live integer temps (spill pressure).
IrFunction make_spill_fn() {
  IrFunction fn;
  fn.qualified_name = "示例.应用.溢出";
  fn.signature = sig(ty(IrTypeKind::I32), {});
  fn.range = range(0, 1);
  std::vector<IrInstruction> insts;
  for (uint32_t i = 0; i < 10; ++i) {
    IrInstruction c = with_result(instr(IrOp::ConstInt), i,
                                  ty(IrTypeKind::I32));
    c.operands = {const_int(static_cast<int64_t>(i + 1),
                            ty(IrTypeKind::I32))};
    insts.push_back(c);
  }
  uint32_t acc = 0;
  for (uint32_t i = 1; i < 10; ++i) {
    IrInstruction sum = with_result(instr(IrOp::Add), 9 + i,
                                    ty(IrTypeKind::I32));
    sum.operands = {temp(acc, ty(IrTypeKind::I32)),
                    temp(i, ty(IrTypeKind::I32))};
    insts.push_back(sum);
    acc = 9 + i;
  }
  IrInstruction ret = instr(IrOp::Return);
  ret.operands = {temp(acc, ty(IrTypeKind::I32))};
  insts.push_back(ret);
  fn.blocks = {block(0, insts)};
  return fn;
}

// Function with a temporary live across a call (must be spilled).
IrFunction make_cross_call_fn() {
  IrFunction fn;
  fn.qualified_name = "示例.应用.跨调用";
  fn.signature = sig(ty(IrTypeKind::I32), {});
  fn.range = range(0, 1);
  IrInstruction c = with_result(instr(IrOp::ConstInt), 0,
                                ty(IrTypeKind::I32));
  c.operands = {const_int(41, ty(IrTypeKind::I32))};
  IrInstruction call = with_result(instr(IrOp::Call), 1,
                                   ty(IrTypeKind::I32));
  call.symbol = "示例.应用.大常量";
  call.signature = sig(ty(IrTypeKind::I32), {});
  call.has_signature = true;
  IrInstruction sum = with_result(instr(IrOp::Add), 2,
                                  ty(IrTypeKind::I32));
  sum.operands = {temp(0, ty(IrTypeKind::I32)),
                  temp(1, ty(IrTypeKind::I32))};
  IrInstruction ret = instr(IrOp::Return);
  ret.operands = {temp(2, ty(IrTypeKind::I32))};
  fn.blocks = {block(0, {c, call, sum, ret})};
  return fn;
}

// ------------------------------------------------------------ ELF parsing
uint16_t read_u16(const std::vector<uint8_t>& b, size_t off) {
  return static_cast<uint16_t>(b[off] | (b[off + 1] << 8));
}
uint32_t read_u32(const std::vector<uint8_t>& b, size_t off) {
  return static_cast<uint32_t>(b[off]) | (static_cast<uint32_t>(b[off + 1]) << 8) |
         (static_cast<uint32_t>(b[off + 2]) << 16) |
         (static_cast<uint32_t>(b[off + 3]) << 24);
}
uint64_t read_u64(const std::vector<uint8_t>& b, size_t off) {
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(b[off + i]) << (8 * i);
  return v;
}

struct ElfSectionInfo {
  std::string name;
  uint32_t type = 0;
  uint64_t flags = 0;
  uint64_t offset = 0;
  uint64_t size = 0;
  uint32_t link = 0;
  uint32_t info = 0;
  uint64_t align = 0;
  uint64_t entsize = 0;
};

struct ElfFile {
  std::vector<uint8_t> bytes;
  std::vector<ElfSectionInfo> sections;
  bool ok = false;

  bool parse(const std::vector<uint8_t>& b) {
    bytes = b;
    if (bytes.size() < 64) return false;
    if (!(bytes[0] == 0x7F && bytes[1] == 'E' && bytes[2] == 'L' &&
          bytes[3] == 'F')) {
      return false;
    }
    const uint64_t shoff = read_u64(bytes, 40);
    const uint16_t shentsize = read_u16(bytes, 58);
    const uint16_t shnum = read_u16(bytes, 60);
    const uint16_t shstrndx = read_u16(bytes, 62);
    if (shentsize != 64 || shnum == 0) return false;
    for (uint16_t i = 0; i < shnum; ++i) {
      const size_t off = static_cast<size_t>(shoff + i * 64);
      if (off + 64 > bytes.size()) return false;
      ElfSectionInfo s;
      s.type = read_u32(bytes, off + 4);
      s.flags = read_u64(bytes, off + 8);
      s.offset = read_u64(bytes, off + 24);
      s.size = read_u64(bytes, off + 32);
      s.link = read_u32(bytes, off + 40);
      s.info = read_u32(bytes, off + 44);
      s.align = read_u64(bytes, off + 48);
      s.entsize = read_u64(bytes, off + 56);
      sections.push_back(s);
    }
    if (shstrndx >= sections.size()) return false;
    const ElfSectionInfo& shstr = sections[shstrndx];
    for (size_t i = 0; i < sections.size(); ++i) {
      const size_t off = static_cast<size_t>(shoff + i * 64);
      const uint32_t name_off = read_u32(bytes, off);
      const size_t str_start = static_cast<size_t>(shstr.offset + name_off);
      std::string name;
      for (size_t p = str_start; p < bytes.size() && bytes[p] != 0; ++p) {
        name += static_cast<char>(bytes[p]);
      }
      sections[i].name = name;
    }
    ok = true;
    return true;
  }

  const ElfSectionInfo* find(const std::string& name) const {
    for (const ElfSectionInfo& s : sections) {
      if (s.name == name) return &s;
    }
    return nullptr;
  }
  std::vector<uint8_t> section_bytes(const ElfSectionInfo& s) const {
    if (s.type == 8 /* SHT_NOBITS */) return {};
    return std::vector<uint8_t>(bytes.begin() + s.offset,
                                bytes.begin() + s.offset + s.size);
  }
};

struct ElfSymbolInfo {
  std::string name;
  uint8_t bind = 0;
  uint8_t type = 0;
  uint16_t shndx = 0;
  uint64_t value = 0;
  uint64_t size = 0;
};

std::vector<ElfSymbolInfo> read_symbols(const ElfFile& elf) {
  std::vector<ElfSymbolInfo> out;
  const ElfSectionInfo* symtab = elf.find(".symtab");
  if (symtab == nullptr) return out;
  const ElfSectionInfo* strtab = nullptr;
  if (symtab->link < elf.sections.size()) {
    strtab = &elf.sections[symtab->link];
  }
  if (strtab == nullptr) return out;
  const size_t count = static_cast<size_t>(symtab->size / 24);
  for (size_t i = 0; i < count; ++i) {
    const size_t off = static_cast<size_t>(symtab->offset + i * 24);
    ElfSymbolInfo s;
    const uint32_t name_off = read_u32(elf.bytes, off);
    s.bind = elf.bytes[off + 4] >> 4;
    s.type = elf.bytes[off + 4] & 0xF;
    s.shndx = read_u16(elf.bytes, off + 6);
    s.value = read_u64(elf.bytes, off + 8);
    s.size = read_u64(elf.bytes, off + 16);
    if (name_off != 0) {
      const size_t p = static_cast<size_t>(strtab->offset + name_off);
      for (size_t q = p; q < elf.bytes.size() && elf.bytes[q] != 0; ++q) {
        s.name += static_cast<char>(elf.bytes[q]);
      }
    }
    out.push_back(s);
  }
  return out;
}

struct ElfReloc {
  uint64_t offset = 0;
  uint32_t type = 0;
  uint32_t sym = 0;
  int64_t addend = 0;
};

std::vector<ElfReloc> read_relocs(const ElfFile& elf,
                                  const std::string& rela_section) {
  std::vector<ElfReloc> out;
  const ElfSectionInfo* rela = elf.find(rela_section);
  if (rela == nullptr) return out;
  const size_t count = static_cast<size_t>(rela->size / 24);
  for (size_t i = 0; i < count; ++i) {
    const size_t off = static_cast<size_t>(rela->offset + i * 24);
    ElfReloc r;
    r.offset = read_u64(elf.bytes, off);
    const uint64_t info = read_u64(elf.bytes, off + 8);
    r.type = static_cast<uint32_t>(info & 0xFFFFFFFF);
    r.sym = static_cast<uint32_t>(info >> 32);
    r.addend = static_cast<int64_t>(read_u64(elf.bytes, off + 16));
    out.push_back(r);
  }
  return out;
}

bool bytes_contain(const std::vector<uint8_t>& haystack,
                   const std::string& needle) {
  if (needle.empty() || haystack.size() < needle.size()) return false;
  for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
    if (std::memcmp(haystack.data() + i, needle.data(), needle.size()) == 0) {
      return true;
    }
  }
  return false;
}

void write_file(const std::string& path, const std::vector<uint8_t>& bytes) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (f == nullptr) return;
  std::fwrite(bytes.data(), 1, bytes.size(), f);
  std::fclose(f);
}

}  // namespace

namespace {

// ------------------------------------------------------------ test cases
bool vec_contains(const std::vector<std::string>& v, const std::string& s) {
  for (const std::string& item : v) {
    if (item == s) return true;
  }
  return false;
}

void test_calling_convention() {
  // 9 int params: the 9th spills to the stack.
  IrSignature s9 = sig(ty(IrTypeKind::I32),
                       {ty(IrTypeKind::I32), ty(IrTypeKind::I32),
                        ty(IrTypeKind::I32), ty(IrTypeKind::I32),
                        ty(IrTypeKind::I32), ty(IrTypeKind::I32),
                        ty(IrTypeKind::I32), ty(IrTypeKind::I32),
                        ty(IrTypeKind::I32)});
  ArgLayout layout = layout_args(s9);
  CHECK(layout.params.size() == 9);
  CHECK(layout.params[0].reg == 0);
  CHECK(layout.params[0].in_reg);
  CHECK(layout.params[7].reg == 7);
  CHECK(!layout.params[8].in_reg);
  CHECK(layout.params[8].stack_offset == 0);

  // this + mixed types: this x0, int x1, float d0, ptr x2.
  IrSignature mixed = sig(ty(IrTypeKind::Void),
                          {ty(IrTypeKind::I32), ty(IrTypeKind::F64),
                           ty(IrTypeKind::Ptr)},
                          true, class_ty(kWindow));
  ArgLayout mixed_layout = layout_args(mixed);
  CHECK(mixed_layout.params.size() == 4);
  CHECK(mixed_layout.params[0].reg == 0);  // this
  CHECK(!mixed_layout.params[0].is_float);
  CHECK(mixed_layout.params[1].reg == 1);
  CHECK(!mixed_layout.params[1].is_float);
  CHECK(mixed_layout.params[2].reg == 0);
  CHECK(mixed_layout.params[2].is_float);
  CHECK(mixed_layout.params[3].reg == 2);

  // 9 float params: the 9th goes to the stack.
  IrSignature f9 = sig(ty(IrTypeKind::Void),
                       {ty(IrTypeKind::F64), ty(IrTypeKind::F64),
                        ty(IrTypeKind::F64), ty(IrTypeKind::F64),
                        ty(IrTypeKind::F64), ty(IrTypeKind::F64),
                        ty(IrTypeKind::F64), ty(IrTypeKind::F64),
                        ty(IrTypeKind::F64)});
  ArgLayout f_layout = layout_args(f9);
  CHECK(f_layout.params.size() == 9);
  CHECK(f_layout.params[7].reg == 7);
  CHECK(f_layout.params[7].is_float);
  CHECK(!f_layout.params[8].in_reg);
  CHECK(f_layout.params[8].stack_offset == 0);

  // Return types.
  CHECK(layout_ret(ty(IrTypeKind::I32)).kind == RetLoc::Kind::IntReg);
  CHECK(layout_ret(ty(IrTypeKind::I32)).reg == 0);
  CHECK(layout_ret(ty(IrTypeKind::F64)).kind == RetLoc::Kind::FloatReg);
  CHECK(layout_ret(ty(IrTypeKind::F64)).reg == 0);
  CHECK(layout_ret(ty(IrTypeKind::Void)).kind == RetLoc::Kind::Void);
}

void test_frame_layout() {
  FrameLayout empty = compute_frame_layout(0, 0, 0, true);
  CHECK(empty.frame_size == 0);
  CHECK(!empty.needs_frame);
  FrameLayout with_locals = compute_frame_layout(3, 0, 0, false);
  CHECK(with_locals.frame_size % 16 == 0);
  // 3 slots x 8 = 24, aligned to 32. frame_size excludes the separate
  // 16-byte FP/LR push (stp x29, x30, [sp, #-16]!).
  CHECK(with_locals.frame_size == 32);
  CHECK(with_locals.local_offset(0) == -8);
  CHECK(with_locals.local_offset(1) == -16);
  CHECK(with_locals.local_offset(2) == -24);
  FrameLayout with_outgoing = compute_frame_layout(0, 0, 16, false);
  // Outgoing args sit at the bottom of the frame: arg 0 at [sp, #0].
  CHECK(with_outgoing.outgoing_offset(0) == 0);
  FrameLayout with_spill = compute_frame_layout(1, 2, 0, false);
  CHECK(with_spill.spill_offset(0) == -16);
  CHECK(with_spill.spill_offset(1) == -24);
}

void test_regalloc() {
  // Spill pressure: 10 live i32 temps, pool x9..x15 (7). Some must spill.
  IrFunction fn = make_spill_fn();
  RegAllocResult alloc = allocate_registers(fn);
  CHECK(alloc.spill_slot_count > 0);
  bool any_spill = false;
  for (const TempLoc& loc : alloc.temp_locs) {
    if (!loc.in_reg) any_spill = true;
  }
  CHECK(any_spill);

  // Cross-call: the temp live across the Call must spill.
  IrFunction cross = make_cross_call_fn();
  RegAllocResult cross_alloc = allocate_registers(cross);
  CHECK(cross_alloc.temp_locs.size() > 0);
  CHECK(!cross_alloc.temp_locs[0].in_reg);

  // Float pool: 3 live f64 temps all in v16..v23.
  IrFunction ffn;
  ffn.qualified_name = "示例.应用.浮点三";
  ffn.signature = sig(ty(IrTypeKind::F64),
                      {ty(IrTypeKind::F64), ty(IrTypeKind::F64),
                       ty(IrTypeKind::F64)});
  ffn.range = range(0, 1);
  std::vector<IrInstruction> insts;
  for (uint32_t i = 0; i < 3; ++i) {
    IrInstruction l = with_result(instr(IrOp::LoadLocal), i,
                                  ty(IrTypeKind::F64));
    l.slot = i;
    insts.push_back(l);
  }
  IrInstruction sum = with_result(instr(IrOp::Add), 3,
                                  ty(IrTypeKind::F64));
  sum.operands = {temp(0, ty(IrTypeKind::F64)),
                  temp(1, ty(IrTypeKind::F64))};
  IrInstruction sum2 = with_result(instr(IrOp::Add), 4,
                                   ty(IrTypeKind::F64));
  sum2.operands = {temp(3, ty(IrTypeKind::F64)),
                   temp(2, ty(IrTypeKind::F64))};
  IrInstruction ret = instr(IrOp::Return);
  ret.operands = {temp(4, ty(IrTypeKind::F64))};
  insts.push_back(sum);
  insts.push_back(sum2);
  insts.push_back(ret);
  ffn.blocks = {block(0, insts)};
  RegAllocResult f_alloc = allocate_registers(ffn);
  CHECK(f_alloc.temp_locs.size() > 2);
  for (uint32_t i = 0; i < 3; ++i) {
    CHECK(f_alloc.temp_locs[i].in_reg);
    CHECK(f_alloc.temp_locs[i].reg >= 16 && f_alloc.temp_locs[i].reg <= 23);
  }
}

void test_encoders() {
  CodeBuffer buf;
  // Words verified against aarch64-linux-gnu-as (see DEVIATIONS.md).
  buf.msub(0, 1, 2, 3, true);
  buf.msub(0, 1, 2, 3, false);
  buf.mvn(0, 1, true);
  buf.mvn(0, 1, false);
  buf.sxtw(0, 1, true);
  buf.sxtb(0, 1, true);
  buf.sxtb(0, 1, false);
  buf.uxtb(0, 1, false);
  buf.sxth(0, 1, true);
  buf.sxth(0, 1, false);
  buf.uxth(0, 1, false);
  buf.and_reg(0, 1, 2, true);
  buf.and_reg(0, 1, 2, false);
  buf.orr_reg(0, 1, 2, true);
  buf.orr_reg(0, 1, 2, false);
  buf.eor_reg(0, 1, 2, true);
  buf.eor_reg(0, 1, 2, false);
  buf.scvtf(0, 1, true, true);
  buf.scvtf(0, 1, false, false);
  buf.ucvtf(0, 1, true, true);
  buf.fcvtzs(0, 1, true, true);
  buf.fcvtzs(0, 1, false, false);
  buf.fcvtzu(0, 1, true, true);
  buf.fcvt(0, 1, false);
  buf.fcvt(0, 1, true);
  buf.fneg(0, 1, true);
  buf.fneg(0, 1, false);
  buf.add_reg_lsl(0, 1, 2, 2, true);
  buf.add_reg_lsl(0, 1, 2, 3, true);
  // 移位（第 4 阶段 Q_rsqrt）：LSLV / LSRV / ASRV，w/x 形态；
  // 编码字经 aarch64-linux-gnu-as 核实（见 shift_enc.s 对照）。
  buf.lslv(0, 1, 2, true);
  buf.lslv(0, 1, 2, false);
  buf.lsrv(0, 1, 2, true);
  buf.lsrv(0, 1, 2, false);
  buf.asrv(0, 1, 2, true);
  buf.asrv(0, 1, 2, false);
  // FMOV（通用↔浮点）同宽传送（第 4 阶段 Q_rsqrt Bitcast 用）；
  // 编码字经 aarch64-linux-gnu-as 核实（见 fmov_enc.s 对照）。
  buf.fmov_gp_to_fp(0, 1, false);
  buf.fmov_gp_to_fp(0, 1, true);
  buf.fmov_fp_to_gp(0, 1, false);
  buf.fmov_fp_to_gp(0, 1, true);
  // Moves to/from SP are ADD #0, not ORR (D-BE-7): ORR with register
  // 31 reads XZR, so `mov x29, sp` via ORR silently zeroes FP.
  buf.mov_reg(29, 31, true);   // mov x29, sp
  buf.mov_reg(31, 29, true);   // mov sp, x29
  buf.mov_reg(0, 31, false);   // mov w0, wsp
  buf.mov_sp_from_fp();        // add sp, x29, #0
  const std::vector<uint32_t> expected = {
      0x9B028C20, 0x1B028C20, 0xAA2103E0, 0x2A2103E0, 0x93407C20, 0x93401C20,
      0x13001C20, 0x53001C20, 0x93403C20, 0x13003C20, 0x53003C20, 0x8A020020,
      0x0A020020, 0xAA020020, 0x2A020020, 0xCA020020, 0x4A020020, 0x9E620020,
      0x1E220020, 0x9E630020, 0x9E780020, 0x1E380020, 0x9E790020, 0x1E624020,
      0x1E22C020, 0x1E614020, 0x1E214020, 0x8B020820, 0x8B020C20,
      0x9AC22020, 0x1AC22020, 0x9AC22420, 0x1AC22420, 0x9AC22820, 0x1AC22820,
      0x1E270020, 0x9E670020, 0x1E260020, 0x9E660020,
      0x910003FD, 0x910003BF, 0x110003E0, 0x910003BF,
  };
  CHECK(buf.words().size() == expected.size());
  for (size_t i = 0; i < expected.size() && i < buf.words().size(); ++i) {
    CHECK(buf.words()[i] == expected[i]);
  }

  // Register-offset load/store, 64-bit index -> LSL form. Note: an I32
  // load is sign-extending (ldrsw x, [rn, rm]) so the full x register
  // holds a valid i32 temp: 0xB8A27820, verified against as.
  CodeBuffer buf2;
  buf2.ldr_reg(0, 1, 2, ty(IrTypeKind::I32), true);
  buf2.ldr_reg(0, 1, 2, ty(IrTypeKind::I64), true);
  buf2.str_reg(0, 1, 2, ty(IrTypeKind::I32), true);
  buf2.ldr_reg(0, 1, 2, ty(IrTypeKind::I8), false);
  CHECK(buf2.words().size() == 4);
  CHECK(buf2.words()[0] == 0xB8A27820);
  CHECK(buf2.words()[1] == 0xF8627820);
  CHECK(buf2.words()[2] == 0xB8227820);
  CHECK(buf2.words()[3] == 0x38A25820);
}

void test_const_int_large() {
  // Greeting module (for the entry wrapper) + the big-constant function.
  IrModule mod = make_greeting_module();
  IrFunction fn = make_const_fn();
  mod.functions.push_back(fn);
  Diagnostics diags;
  AArch64Backend backend(mod, nullptr, diags);
  ObjectFile obj = backend.emit_object();
  CHECK(!diags.has_errors());
  CHECK(!obj.bytes.empty());
  ElfFile elf;
  CHECK(elf.parse(obj.bytes));
  const ElfSectionInfo* text = elf.find(".text." + mangle_name(fn.qualified_name));
  CHECK(text != nullptr);
  if (text != nullptr) {
    // movz/movk sequence for 0x123456789ABCDEF0 (little-endian halves).
    std::vector<uint8_t> code = elf.section_bytes(*text);
    std::vector<uint32_t> words;
    for (size_t i = 0; i + 4 <= code.size(); i += 4) {
      words.push_back(read_u32(code, i));
    }
    // movz x9,#0xdef0 / movk #0x9abc lsl#16 / movk #0x5678 lsl#32 /
    // movk #0x1234 lsl#48 (temp 0 -> x9).
    bool saw_movz = false, saw_movk48 = false;
    for (uint32_t w : words) {
      if (w == 0xD29BDE09) saw_movz = true;
      if (w == 0xF2E24689) saw_movk48 = true;
    }
    CHECK(saw_movz);
    CHECK(saw_movk48);
  }
}

void test_shift_emit() {
  // 移位 isel（第 4 阶段 Q_rsqrt，S4-Q-2/Q-6）：<< → LSLV；
  // >> 按左操作数符号 → ASRV（有符号）/ LSRV（无符号）；
  // i32 用 w 形态、i64 用 x 形态。按掩码识别指令族（忽略 rd/rn/rm
  // 的寄存器分配），编码字已在 test_encoders 里逐字核实。
  auto shift_kind = [](uint32_t w) -> int {
    switch (w & 0xFFE0FC00u) {
      case 0x1AC02000u: return 1;  // lslv w
      case 0x9AC02000u: return 2;  // lslv x
      case 0x1AC02400u: return 3;  // lsrv w
      case 0x9AC02400u: return 4;  // lsrv x
      case 0x1AC02800u: return 5;  // asrv w
      case 0x9AC02800u: return 6;  // asrv x
      default: return 0;
    }
  };
  auto make_shift_fn = [&](const std::string& name, IrTypeKind kind) {
    IrType t = ty(kind);
    IrFunction fn;
    fn.qualified_name = name;
    fn.signature = sig(t, {t, t});
    fn.range = range(0, 1);
    IrParam pa;
    pa.name = "甲";
    pa.type = t;
    pa.slot = 0;
    IrParam pb;
    pb.name = "乙";
    pb.type = t;
    pb.slot = 1;
    fn.params = {pa, pb};
    std::vector<IrInstruction> insts = entry_stores(fn);
    IrInstruction l0 = with_result(instr(IrOp::LoadLocal), 0, t);
    l0.slot = 0;
    IrInstruction l1 = with_result(instr(IrOp::LoadLocal), 1, t);
    l1.slot = 1;
    IrInstruction shl = with_result(instr(IrOp::Shl), 2, t);
    shl.operands = {temp(0, t), temp(1, t)};
    IrInstruction shr = with_result(instr(IrOp::Shr), 3, t);
    shr.operands = {temp(0, t), temp(1, t)};
    IrInstruction sum = with_result(instr(IrOp::Add), 4, t);
    sum.operands = {temp(2, t), temp(3, t)};
    IrInstruction ret = instr(IrOp::Return);
    ret.operands = {temp(4, t)};
    append(insts, {l0, l1, shl, shr, sum, ret});
    fn.blocks = {block(0, insts)};
    return fn;
  };
  IrModule mod = make_greeting_module();
  IrFunction f32 = make_shift_fn("示例.应用.移位32", IrTypeKind::I32);
  IrFunction fu32 = make_shift_fn("示例.应用.移位无符号32", IrTypeKind::U32);
  IrFunction f64 = make_shift_fn("示例.应用.移位64", IrTypeKind::I64);
  mod.functions.push_back(f32);
  mod.functions.push_back(fu32);
  mod.functions.push_back(f64);
  Diagnostics diags;
  AArch64Backend backend(mod, nullptr, diags);
  ObjectFile obj = backend.emit_object();
  CHECK(!diags.has_errors());
  CHECK(!obj.bytes.empty());
  ElfFile elf;
  CHECK(elf.parse(obj.bytes));
  auto kinds_in = [&](const IrFunction& fn) {
    std::set<int> kinds;
    const ElfSectionInfo* text =
        elf.find(".text." + mangle_name(fn.qualified_name));
    CHECK(text != nullptr);
    if (text == nullptr) return kinds;
    std::vector<uint8_t> code = elf.section_bytes(*text);
    for (size_t i = 0; i + 4 <= code.size(); i += 4) {
      int k = shift_kind(read_u32(code, i));
      if (k != 0) kinds.insert(k);
    }
    return kinds;
  };
  std::set<int> k32 = kinds_in(f32);
  CHECK(k32.count(1) == 1);  // lslv w
  CHECK(k32.count(5) == 1);  // asrv w（有符号 >>）
  CHECK(k32.count(3) == 0);  // 无 lsrv
  std::set<int> ku32 = kinds_in(fu32);
  CHECK(ku32.count(1) == 1);  // lslv w
  CHECK(ku32.count(3) == 1);  // lsrv w（无符号 >>）
  CHECK(ku32.count(5) == 0);  // 无 asrv
  std::set<int> k64 = kinds_in(f64);
  CHECK(k64.count(2) == 1);  // lslv x
  CHECK(k64.count(6) == 1);  // asrv x（有符号 >>）
  CHECK(k64.count(4) == 0);  // 无 lsrv
}

void test_bitcast_emit() {
  // Bitcast isel（第 4 阶段 Q_rsqrt）：整数→浮点 FMOV s/d, w/x；
  // 浮点→整数 FMOV w/x, s/d（无转换，只搬位）。按掩码识别指令族
  // （忽略 rd/rn 分配），编码字已在 test_encoders 里逐字核实。
  auto fmov_kind = [](uint32_t w) -> int {
    // FMOV（通用↔浮点）无 Rm 字段（位 20-16 为操作码固定位），
    // 故掩码只去 Rd/Rn：0xFFFFFC00。
    switch (w & 0xFFFFFC00u) {
      case 0x1E270000u: return 1;  // fmov s, w
      case 0x9E670000u: return 2;  // fmov d, x
      case 0x1E260000u: return 3;  // fmov w, s
      case 0x9E660000u: return 4;  // fmov x, d
      default: return 0;
    }
  };
  auto make_bitcast_fn = [&](const std::string& name, IrTypeKind src,
                             IrTypeKind dst) {
    IrType st = ty(src);
    IrType dt = ty(dst);
    IrFunction fn;
    fn.qualified_name = name;
    fn.signature = sig(dt, {st});
    fn.range = range(0, 1);
    IrParam p;
    p.name = "值";
    p.type = st;
    p.slot = 0;
    fn.params = {p};
    std::vector<IrInstruction> insts = entry_stores(fn);
    IrInstruction l0 = with_result(instr(IrOp::LoadLocal), 0, st);
    l0.slot = 0;
    IrInstruction bc = with_result(instr(IrOp::Bitcast), 1, dt);
    bc.operands = {temp(0, st)};
    IrInstruction ret = instr(IrOp::Return);
    ret.operands = {temp(1, dt)};
    append(insts, {l0, bc, ret});
    fn.blocks = {block(0, insts)};
    return fn;
  };
  IrModule mod = make_greeting_module();
  IrFunction f32_to_i32 =
      make_bitcast_fn("示例.应用.位重解释32", IrTypeKind::F32, IrTypeKind::I32);
  IrFunction i32_to_f32 =
      make_bitcast_fn("示例.应用.位重解释32反", IrTypeKind::I32, IrTypeKind::F32);
  IrFunction f64_to_i64 =
      make_bitcast_fn("示例.应用.位重解释64", IrTypeKind::F64, IrTypeKind::I64);
  IrFunction i64_to_f64 =
      make_bitcast_fn("示例.应用.位重解释64反", IrTypeKind::I64, IrTypeKind::F64);
  mod.functions.push_back(f32_to_i32);
  mod.functions.push_back(i32_to_f32);
  mod.functions.push_back(f64_to_i64);
  mod.functions.push_back(i64_to_f64);
  Diagnostics diags;
  AArch64Backend backend(mod, nullptr, diags);
  ObjectFile obj = backend.emit_object();
  CHECK(!diags.has_errors());
  CHECK(!obj.bytes.empty());
  ElfFile elf;
  CHECK(elf.parse(obj.bytes));
  auto kinds_in = [&](const IrFunction& fn) {
    std::set<int> kinds;
    const ElfSectionInfo* text =
        elf.find(".text." + mangle_name(fn.qualified_name));
    CHECK(text != nullptr);
    if (text == nullptr) return kinds;
    std::vector<uint8_t> code = elf.section_bytes(*text);
    for (size_t i = 0; i + 4 <= code.size(); i += 4) {
      int k = fmov_kind(read_u32(code, i));
      if (k != 0) kinds.insert(k);
    }
    return kinds;
  };
  CHECK(kinds_in(f32_to_i32).count(3) == 1);  // fmov w, s
  CHECK(kinds_in(i32_to_f32).count(1) == 1);  // fmov s, w
  CHECK(kinds_in(f64_to_i64).count(4) == 1);  // fmov x, d
  CHECK(kinds_in(i64_to_f64).count(2) == 1);  // fmov d, x
}

// 第 3 段 W11：W10 `emit_check_cast` 先物化结果再检查。函数 强转
// (obj: 主窗口): 主窗口，体为 CheckCast（操作数 Param x0，结果临时
// 变量 t0 → x9）+ Return。断言 .text 词序：物化 mov（ORR）在首个 CBZ
// 之前，CBZ 在虚表 ldr 之前，且有 CALL26（283）重定位到 td_panic_cast。
// 目标类即主窗口自身（emit_vtable_chain 的 is_subclass_or_self 自反）。
// 注意：操作数经暂存 x16（operand_reg 的 kScratchReg0），故物化为
// mov x9, x16（0xAA1003E9），CBZ 与 ldr 的基址也是 x16
// （ldr x16,[x16,#0] = 0xF9400210）。
void test_call_binding_td_n_201() {
  // P5：#this.setTitle("x") 在创建完毕里 → 绑定调用（CallBinding）→
  // 原生后端第 2 阶段交付，TD-N-201“JNI 桥接未实现”。这是后端层
  // 的落点；探针在 build-apk 全链路上看到同一码（见 W11 报告）。
  IrModule mod = make_greeting_module();
  const IrType window_ty = class_ty(kWindow);
  IrFunction fn;
  fn.qualified_name = std::string(kWindow) + ".创建完毕";
  fn.class_name = kWindow;
  fn.signature = sig(ty(IrTypeKind::Void), {}, true, window_ty);
  IrInstruction cb = instr(IrOp::CallBinding, range(0, 1));
  cb.symbol = "bind<0>:活动.setTitle";
  cb.has_signature = true;
  cb.signature =
      sig(ty(IrTypeKind::Void), {ty(IrTypeKind::Text)}, true, window_ty);
  IrInstruction ret = instr(IrOp::Return);
  fn.blocks.push_back(block(0, {cb, ret}));
  mod.functions.push_back(fn);
  Diagnostics diags;
  AArch64Backend backend(mod, nullptr, diags);
  ObjectFile obj = backend.emit_object();
  CHECK(diags.has_errors());
  bool found = false;
  for (const Diagnostic& d : diags.all()) {
    if (d.code == "TD-N-201" &&
        d.message.find("JNI 桥接未实现") != std::string::npos)
      found = true;
  }
  CHECK(found);
}

void test_check_cast_materialize_first() {
  IrModule mod = make_greeting_module();
  const IrType window_ty = class_ty(kWindow);
  IrFunction fn;
  fn.qualified_name = std::string(kWindow) + ".强转";
  fn.class_name = kWindow;
  fn.signature = sig(window_ty, {window_ty});
  fn.params = {IrParam{"obj", window_ty, 0}};
  fn.range = range(0, 12);
  IrInstruction chk = instr(IrOp::CheckCast);
  chk.result = temp(0, window_ty);
  chk.operands = {param_value(0, window_ty)};
  chk.class_name = kWindow;
  IrInstruction ret = instr(IrOp::Return);
  ret.operands = {temp(0, window_ty)};
  fn.blocks.push_back(block(0, {chk, ret}));
  mod.functions.push_back(fn);
  Diagnostics diags;
  AArch64Backend backend(mod, nullptr, diags);
  ObjectFile obj = backend.emit_object();
  CHECK(!diags.has_errors());
  CHECK(!obj.bytes.empty());
  ElfFile elf;
  CHECK(elf.parse(obj.bytes));
  const ElfSectionInfo* text =
      elf.find(".text." + mangle_name(fn.qualified_name));
  CHECK(text != nullptr);
  if (text == nullptr) return;
  std::vector<uint8_t> code = elf.section_bytes(*text);
  std::vector<uint32_t> words;
  for (size_t i = 0; i + 4 <= code.size(); i += 4) {
    words.push_back(read_u32(code, i));
  }
  size_t mov_idx = words.size(), cbz_idx = words.size(),
         ldr_idx = words.size();
  for (size_t i = 0; i < words.size(); ++i) {
    if (words[i] == 0xAA1003E9 && mov_idx == words.size()) mov_idx = i;
    if ((words[i] & 0xFF000000) == 0xB4000000 && cbz_idx == words.size())
      cbz_idx = i;
    if (words[i] == 0xF9400210 && ldr_idx == words.size()) ldr_idx = i;
  }
  CHECK(mov_idx < words.size());
  CHECK(cbz_idx < words.size());
  CHECK(ldr_idx < words.size());
  CHECK(mov_idx < cbz_idx);
  CHECK(cbz_idx < ldr_idx);
  std::vector<ElfReloc> relocs = read_relocs(elf, ".rela" + text->name);
  std::vector<ElfSymbolInfo> syms = read_symbols(elf);
  bool saw_trap = false;
  for (const ElfReloc& r : relocs) {
    if (r.type == 283 && r.sym < syms.size() &&
        syms[r.sym].name == "td_panic_cast") {
      saw_trap = true;
    }
  }
  CHECK(saw_trap);
}

void test_entry_found(const std::string& out_dir) {
  IrModule mod = make_greeting_module();
  Diagnostics diags;
  AArch64Backend backend(mod, nullptr, diags);
  ObjectFile obj = backend.emit_object();
  CHECK(!diags.has_errors());
  CHECK(vec_contains(obj.exported_symbols, "ANativeActivity_onCreate"));
  ElfFile elf;
  CHECK(elf.parse(obj.bytes));
  // Entry function present as a global function symbol.
  std::vector<ElfSymbolInfo> syms = read_symbols(elf);
  bool found_entry = false;
  for (const ElfSymbolInfo& s : syms) {
    if (s.name == "ANativeActivity_onCreate") {
      found_entry = true;
      CHECK(s.bind == 1);  // STB_GLOBAL
      CHECK(s.type == 2);  // STT_FUNC
      CHECK(s.shndx != 0);
    }
  }
  CHECK(found_entry);
  // Handler .text exists and calls td_string_from_utf8 + td_print.
  const ElfSectionInfo* handler_text =
      elf.find(".text." + mangle_name(std::string(kWindow) + ".创建完毕"));
  CHECK(handler_text != nullptr);
  if (handler_text != nullptr) {
    const std::string rela_name =
        ".rela" + handler_text->name;
    std::vector<ElfReloc> relocs = read_relocs(elf, rela_name);
    bool saw_string = false, saw_print = false;
    for (const ElfReloc& r : relocs) {
      if (r.type == 283 /* R_AARCH64_CALL26 */ && r.sym < syms.size()) {
        if (syms[r.sym].name == "td_string_from_utf8") saw_string = true;
        if (syms[r.sym].name == "td_print") saw_print = true;
      }
    }
    CHECK(saw_string);
    CHECK(saw_print);
  }
  // String table section: count == 1 and the entry points at .rodata.str.
  // D-INT-24: the table holds ABS64 pointers, so it lives in
  // .data.rel.ro (SHF_WRITE) — a .rodata copy would TEXTREL the .so.
  const ElfSectionInfo* tdstrtab = elf.find(".data.rel.ro.tdstrtab");
  CHECK(tdstrtab != nullptr);
  if (tdstrtab != nullptr) {
    CHECK((tdstrtab->flags & 0x1) != 0);  // SHF_WRITE
    CHECK((tdstrtab->flags & 0x2) != 0);  // SHF_ALLOC
    std::vector<uint8_t> bytes = elf.section_bytes(*tdstrtab);
    CHECK(bytes.size() == 24);
    if (bytes.size() >= 24) {
      CHECK(read_u64(bytes, 0) == 1);      // count
      CHECK(read_u64(bytes, 16) == 16);    // len("你好 TieDirect") = 16
    }
  }
  // .rodata.str holds the greeting bytes + NUL (16 + 1 = 17).
  const ElfSectionInfo* rodata = elf.find(".rodata.str");
  CHECK(rodata != nullptr);
  if (rodata != nullptr) {
    std::vector<uint8_t> bytes = elf.section_bytes(*rodata);
    CHECK(bytes.size() == 17);
    CHECK(bytes_contain(bytes, "你好 TieDirect"));
    CHECK(bytes.back() == 0);
  }
  // 6-slot vtable: 6 ABS64 relocs to the 6 methods, in slot order.
  const ElfSectionInfo* vtab =
      elf.find(".data.rel.ro." + mangle_name(kWindow) + ".vtable");
  CHECK(vtab != nullptr);
  if (vtab != nullptr) {
    CHECK(vtab->size == 48);
    std::vector<ElfReloc> relocs = read_relocs(elf, ".rela" + vtab->name);
    CHECK(relocs.size() == 6);
    const char* method_names[6] = {"创建完毕", "加法", "除法", "计数加一",
                                   "调用加法", "模"};
    for (size_t i = 0; i < 6 && i < relocs.size(); ++i) {
      CHECK(relocs[i].type == 257);  // R_AARCH64_ABS64
      if (relocs[i].sym < syms.size()) {
        CHECK(syms[relocs[i].sym].name ==
              mangle_name(std::string(kWindow) + "." + method_names[i]));
      }
    }
  }
  // Globals are .bss (real IrGlobal has no initializer).
  CHECK(elf.find(".bss." + mangle_name("示例.应用.计数")) != nullptr);
  CHECK(elf.find(".bss." + mangle_name("示例.应用.空位")) != nullptr);
  // Static class field is a .bss global.
  CHECK(elf.find(".bss." + mangle_name(std::string(kWindow) + ".静态计数")) !=
        nullptr);
  // Div function traps on zero through td_panic_div_zero.
  const ElfSectionInfo* div_text =
      elf.find(".text." + mangle_name(std::string(kWindow) + ".除法"));
  CHECK(div_text != nullptr);
  if (div_text != nullptr) {
    std::vector<ElfReloc> relocs = read_relocs(elf, ".rela" + div_text->name);
    bool saw_trap = false;
    for (const ElfReloc& r : relocs) {
      if (r.type == 283 && r.sym < syms.size() &&
          syms[r.sym].name == "td_panic_div_zero") {
        saw_trap = true;
      }
    }
    CHECK(saw_trap);
  }
  // Write greeting.o for the external checks in run_tests.py.
  if (!out_dir.empty()) {
    write_file(out_dir + "/greeting.o", obj.bytes);
  }
}

// D-INT-58：生命周期覆写是 DEX 方法，原生侧不编译（无原生函数符号）。
// 其虚表槽位必须留空指针，不得发未定义重定位——否则 .so 带强未定义
// 符号（旧后端在此发光秃秃的 "td_"），真机 dlopen 失败。
void test_vtable_lifecycle_override_null_slot() {
  IrModule mod = make_greeting_module();
  const IrType window_ty = class_ty(kWindow);
  // 第 7 个槽位（slot 6）：生命周期覆写 onCreate（DEX 方法）。
  IrMethodInfo override_info;
  override_info.name = "onCreate";
  override_info.signature = sig(ty(IrTypeKind::Void), {}, true, window_ty);
  override_info.signature.name = "onCreate";
  override_info.signature.qualified_name =
      std::string(kWindow) + ".onCreate";
  override_info.vtable_slot = 6;
  override_info.is_static = false;
  mod.classes[0].methods.push_back(override_info);
  // 对应的 IrFunction 标为生命周期覆写：后端不发原生函数。
  IrFunction override_fn;
  override_fn.qualified_name = std::string(kWindow) + ".onCreate";
  override_fn.class_name = kWindow;
  override_fn.signature = override_info.signature;
  override_fn.is_lifecycle_override = true;
  override_fn.range = range(0, 12);
  mod.functions.push_back(override_fn);
  Diagnostics diags;
  AArch64Backend backend(mod, nullptr, diags);
  ObjectFile obj = backend.emit_object();
  CHECK(!diags.has_errors());
  CHECK(!obj.bytes.empty());
  ElfFile elf;
  CHECK(elf.parse(obj.bytes));
  const ElfSectionInfo* vtab =
      elf.find(".data.rel.ro." + mangle_name(kWindow) + ".vtable");
  CHECK(vtab != nullptr);
  if (vtab == nullptr) return;
  CHECK(vtab->size == 56);  // 7 slots
  std::vector<ElfReloc> relocs = read_relocs(elf, ".rela" + vtab->name);
  CHECK(relocs.size() == 6);  // slot 6 无重定位
  for (const ElfReloc& r : relocs) {
    CHECK(r.offset != 48);  // slot 6 的偏移
  }
  std::vector<uint8_t> bytes = elf.section_bytes(*vtab);
  CHECK(bytes.size() == 56);
  if (bytes.size() == 56) {
    CHECK(read_u64(bytes, 48) == 0);  // 空指针
  }
  // 无未定义符号指向 onCreate（负向：旧后端在此发 "td_"）。
  std::vector<ElfSymbolInfo> syms = read_symbols(elf);
  for (const ElfSymbolInfo& s : syms) {
    CHECK(!(s.shndx == 0 &&
            s.name == mangle_name(std::string(kWindow) + ".onCreate")));
    CHECK(s.name != "td_");
  }
}

void test_entry_fallback_name() {
  // No events table: the backend still finds the handler by name.
  IrModule mod = make_greeting_module();
  mod.classes[0].events.clear();
  Diagnostics diags;
  AArch64Backend backend(mod, nullptr, diags);
  ObjectFile obj = backend.emit_object();
  CHECK(!diags.has_errors());
  CHECK(vec_contains(obj.exported_symbols, "ANativeActivity_onCreate"));
}

void test_entry_missing() {
  IrModule mod = make_greeting_module();
  mod.classes[0].events.clear();
  mod.functions.erase(mod.functions.begin());  // drop 创建完毕
  mod.classes[0].methods.erase(mod.classes[0].methods.begin());
  Diagnostics diags;
  AArch64Backend backend(mod, nullptr, diags);
  ObjectFile obj = backend.emit_object();
  CHECK(diags.has_errors());
  CHECK(!diags.first_error().code.empty());
  CHECK(diags.first_error().code == "TD-N-301");
  CHECK(obj.bytes.empty());
}

void test_elf_structure() {
  IrModule mod = make_greeting_module();
  Diagnostics diags;
  AArch64Backend backend(mod, nullptr, diags);
  ObjectFile obj = backend.emit_object();
  CHECK(!diags.has_errors());
  ElfFile elf;
  CHECK(elf.parse(obj.bytes));
  const std::vector<uint8_t>& b = obj.bytes;
  CHECK(read_u16(b, 16) == 1);    // ET_REL
  CHECK(read_u16(b, 18) == 183);  // EM_AARCH64
  CHECK(b[4] == 2);               // ELFCLASS64
  CHECK(b[5] == 1);               // ELFDATA2LSB
  // Sections present (no plain .text: every function gets its own
  // .text.<mangled> section, design §4.3).
  for (const char* name :
       {".rodata.str", ".data.rel.ro.tdstrtab", ".symtab", ".strtab",
        ".shstrtab", ".debug_line", ".debug_info", ".eh_frame", ".comment"}) {
    CHECK(elf.find(name) != nullptr);
  }
  // .comment content.
  const ElfSectionInfo* comment = elf.find(".comment");
  CHECK(comment != nullptr);
  if (comment != nullptr) {
    std::vector<uint8_t> bytes = elf.section_bytes(*comment);
    CHECK(bytes_contain(bytes, "TieDirect 0.1-stage1"));
  }
  // .debug_line carries the handler's source line (12): the line program
  // advances from the initial line 1 by 11 (DW_LNS_advance_line 0x03
  // with LEB128 operand 0x0b) and then copies the row.
  const ElfSectionInfo* line = elf.find(".debug_line");
  CHECK(line != nullptr);
  if (line != nullptr) {
    std::vector<uint8_t> bytes = elf.section_bytes(*line);
    bool saw_advance = false;
    for (size_t i = 0; i + 1 < bytes.size(); ++i) {
      if (bytes[i] == 0x03 && bytes[i + 1] == 0x0b) saw_advance = true;
    }
    CHECK(saw_advance);
  }
  // Undefined symbols: td_alloc is referenced by the entry wrapper
  // (instance allocation) and td_array_new by 新数组.
  std::vector<ElfSymbolInfo> syms = read_symbols(elf);
  bool saw_td_alloc = false, saw_td_array = false;
  for (const ElfSymbolInfo& s : syms) {
    if (s.name == "td_alloc" && s.shndx == 0) saw_td_alloc = true;
    if (s.name == "td_array_new" && s.shndx == 0) saw_td_array = true;
  }
  CHECK(saw_td_alloc);
  CHECK(saw_td_array);
}

void test_dex_backend() {
  // Stage 2: the stub (TD-N-401) is gone. The greeting module needs no
  // carrier classes (its only event is 创建完毕), so emit_dex() returns
  // an empty DexFile with no error (design §2.1.2: greeting APK still
  // has no DEX).
  IrModule mod = make_greeting_module();
  Diagnostics diags;
  DexBackend backend(mod, nullptr, diags);
  DexFile dex = backend.emit_dex();
  CHECK(dex.bytes.empty());
  CHECK(!diags.has_errors());
  CHECK(dex.method_ref_count == 0);
  CHECK(dex.field_ref_count == 0);
}

void test_jni() {
  // Offsets verified against the OpenJDK jni.h function table.
  CHECK(jni_function_offset("FindClass") == 48);
  CHECK(jni_function_offset("GetMethodID") == 264);
  CHECK(jni_function_offset("NewGlobalRef") == 168);
  CHECK(jni_function_offset("ExceptionOccurred") == 120);
  CHECK(jni_function_offset("NewObjectA") == 240);
  CHECK(jni_function_offset("CallObjectMethodA") == 288);
  CHECK(jni_function_offset("CallIntMethodA") == 408);
  CHECK(jni_function_offset("CallVoidMethodA") == 504);
  CHECK(jni_function_offset("CallStaticObjectMethodA") == 928);
  CHECK(jni_function_offset("CallStaticIntMethodA") == 1048);
  CHECK(jni_function_offset("CallStaticVoidMethodA") == 1144);
  CHECK(jni_function_offset("NoSuchFunction") == 0);

  // Emit a static void call and check the CallStaticVoidMethodA table
  // slot (offset 1144, imm12 143) is loaded via an LDR unsigned-offset
  // word: 0xF9400000 base with imm12 == 143.
  CodeBuffer buf;
  JniCallSite site;
  site.method.class_binary_name = "java/lang/System";
  site.method.method_name = "gc";
  site.method.descriptor = "()V";
  site.method.is_static = true;
  site.method.return_type = ty(IrTypeKind::Void);
  emit_jni_call(buf, site, 0, 1, {}, 0, 1, 2);
  bool saw_offset = false;
  for (uint32_t w : buf.words()) {
    if ((w & 0xFFC00000) == 0xF9400000 && ((w >> 10) & 0xFFF) == 143) {
      saw_offset = true;
    }
  }
  CHECK(saw_offset);

  // D-INT-49: a NULL method probe must never reach the call. The
  // emitted sequence must (a) CBZ on x0 after the GetStaticMethodID
  // table load (LDR imm12 113 = 904/8) and before the
  // CallStaticVoidMethodA load (imm12 143 = 1144/8), and (b) load
  // ExceptionDescribe (imm12 16 = 128/8) in the probe-failure block
  // after the call. Removing either guard turns these red (the
  // negative control for this fix).
  auto find_ldr = [&buf](uint32_t imm12) -> int {
    for (size_t i = 0; i < buf.words().size(); ++i) {
      uint32_t w = buf.words()[i];
      if ((w & 0xFFC00000) == 0xF9400000 && ((w >> 10) & 0xFFF) == imm12)
        return static_cast<int>(i);
    }
    return -1;
  };
  const int probe_at = find_ldr(113);     // GetStaticMethodID
  const int call_at = find_ldr(143);      // CallStaticVoidMethodA
  const int describe_at = find_ldr(16);   // ExceptionDescribe
  CHECK(probe_at >= 0);
  CHECK(call_at > probe_at);
  CHECK(describe_at > call_at);
  bool saw_cbz_mid = false;
  for (int i = probe_at + 1; i < call_at; ++i) {
    uint32_t w = buf.words()[static_cast<size_t>(i)];
    // CBZ x0 (64-bit): 0xB4000000 | (imm19 << 5) | rt(0).
    if ((w & 0xFE00001F) == 0xB4000000) saw_cbz_mid = true;
  }
  CHECK(saw_cbz_mid);
}

void test_dint90_code_call_fail_log() {
  // D-INT-90: a $code (CallCode) JNI call that fails must log with the
  // TieDirect tag, not only via ART ExceptionDescribe (invisible in a
  // TieDirect-filtered logcat — the D-INT-89 device log showed no
  // failure at all for a $code$0 that never ran). The emitter must
  // reference td_log_code_call_fail once per fail block (method
  // lookup + call threw = 2) for an app-class (CallCode) site, and
  // never for a framework binding site.
  auto count_fail_log = [](const CodeBuffer& buf) {
    int n = 0;
    for (const Reloc& r : buf.relocs()) {
      if (r.symbol == "td_log_code_call_fail") ++n;
    }
    return n;
  };
  {
    CodeBuffer buf;
    JniCallSite site;
    site.id = 10000;
    site.use_app_class_loader = true;
    site.method.class_binary_name = "Test/Holder$Code";
    site.method.method_name = "$code$0";
    site.method.descriptor = "(LTest/Holder;)V";
    site.method.is_static = true;
    site.method.return_type = ty(IrTypeKind::Void);
    emit_jni_call(buf, site, 0, 1, {}, 0, 1, 2);
    CHECK(count_fail_log(buf) == 2);
  }
  {
    CodeBuffer buf;
    JniCallSite site;
    site.method.class_binary_name = "java/lang/System";
    site.method.method_name = "gc";
    site.method.descriptor = "()V";
    site.method.is_static = true;
    site.method.return_type = ty(IrTypeKind::Void);
    emit_jni_call(buf, site, 0, 1, {}, 0, 1, 2);
    CHECK(count_fail_log(buf) == 0);
  }
}

void test_dint91_code_call_exception_log() {
  // D-INT-91: a $code (CallCode) JNI call that fails must capture the
  // pending exception's class + message with the TieDirect tag
  // (td_log_code_call_exception) BEFORE the exception is cleared —
  // the D-INT-90 device log proved GetStaticMethodID returns NULL for
  // an existing $code$0, but the ART text that would say WHY is
  // invisible in a TieDirect-filtered logcat. The emitter must
  // reference td_log_code_call_exception once per fail block (method
  // lookup + call threw = 2) for an app-class (CallCode) site, and
  // never for a framework binding site.
  auto count_exc_log = [](const CodeBuffer& buf) {
    int n = 0;
    for (const Reloc& r : buf.relocs()) {
      if (r.symbol == "td_log_code_call_exception") ++n;
    }
    return n;
  };
  {
    CodeBuffer buf;
    JniCallSite site;
    site.id = 10000;
    site.use_app_class_loader = true;
    site.method.class_binary_name = "Test/Holder$Code";
    site.method.method_name = "$code$0";
    site.method.descriptor = "(LTest/Holder;)V";
    site.method.is_static = true;
    site.method.return_type = ty(IrTypeKind::Void);
    emit_jni_call(buf, site, 0, 1, {}, 0, 1, 2);
    CHECK(count_exc_log(buf) == 2);
  }
  {
    CodeBuffer buf;
    JniCallSite site;
    site.method.class_binary_name = "java/lang/System";
    site.method.method_name = "gc";
    site.method.descriptor = "()V";
    site.method.is_static = true;
    site.method.return_type = ty(IrTypeKind::Void);
    emit_jni_call(buf, site, 0, 1, {}, 0, 1, 2);
    CHECK(count_exc_log(buf) == 0);
  }
}

void test_jni_null_mid(const std::string& out_dir) {
  // D-INT-49: build a module with one $code call (CallCode site 0)
  // and write it as jni_null_mid.o for the qemu harness in
  // run_tests.py, which runs it against fake_jni_null_mid.c -- a
  // fake JNI whose GetStaticMethodID returns NULL (the device
  // behavior for the $code$0 probe). The harness asserts the call
  // never happens and the probe fails cleanly (describe + clear +
  // last error). In-process CHECKs here only pin the object shape.
  IrModule mod;
  mod.module_name = "TestJniNullMid";
  mod.files = {"test.t"};
  // Strings the CallCode lowering looks up by content (isel.cpp):
  // dotted holder name (loadClass), method name, descriptor.
  mod.string_table = {
      "Test.Holder$Code",
      "$code$0",
      "(LTest/Holder;)V",
  };
  const SourceRange loc = range(0, 12);
  const IrType holder_ty = class_ty("Test/Holder");

  IrClass holder;
  holder.qualified_name = "Test/Holder";
  holder.base_name = kActivityBase;
  IrMethodInfo created;
  created.name = "创建完毕";
  created.signature = sig(ty(IrTypeKind::Void), {}, true, holder_ty);
  created.signature.name = "创建完毕";
  created.signature.qualified_name = "Test/Holder.创建完毕";
  created.vtable_slot = 0;
  holder.methods = {created};
  holder.events = {IrEventInfo{"创建完毕", 1, "Test/Holder.创建完毕"}};
  mod.classes = {holder};

  // Empty 创建完毕 handler (emit_object requires one).
  {
    IrFunction fn;
    fn.qualified_name = "Test/Holder.创建完毕";
    fn.class_name = "Test/Holder";
    fn.signature = sig(ty(IrTypeKind::Void), {}, true, holder_ty);
    fn.params = {IrParam{"本对象", holder_ty, 0}};
    fn.range = loc;
    fn.is_event_handler = true;
    std::vector<IrInstruction> insts = entry_stores(fn);
    insts.push_back(instr(IrOp::Return, loc));
    fn.blocks = {block(0, insts)};
    mod.functions.push_back(fn);
  }

  // Test function: one $code$0 call, then return.
  {
    IrFunction fn;
    fn.qualified_name = "TestJniNullMid";
    fn.class_name = "Test/Holder";
    fn.signature = sig(ty(IrTypeKind::Void), {});
    fn.range = loc;
    IrInstruction call = instr(IrOp::CallCode, loc);
    call.symbol = "code<0>:$code$0";
    call.class_name = "Test/Holder$Code";
    call.signature = sig(ty(IrTypeKind::Void), {holder_ty});
    call.has_signature = true;
    call.operands = {const_int(0, ty(IrTypeKind::Ptr))};
    IrInstruction ret = instr(IrOp::Return, loc);
    fn.blocks = {block(0, {call, ret})};
    mod.functions.push_back(fn);
  }

  Diagnostics diags;
  AArch64Backend backend(mod, nullptr, diags);
  ObjectFile obj = backend.emit_object();
  CHECK(!diags.has_errors());
  CHECK(!obj.bytes.empty());
  ElfFile elf;
  CHECK(elf.parse(obj.bytes));
  std::vector<ElfSymbolInfo> syms = read_symbols(elf);
  const std::string kTestSym = mangle_name("TestJniNullMid");
  const ElfSymbolInfo* test_fn = nullptr;
  for (const ElfSymbolInfo& s : syms) {
    if (s.name == kTestSym) test_fn = &s;
  }
  CHECK(test_fn != nullptr);
  if (test_fn != nullptr) {
    CHECK(test_fn->bind == 1);  // STB_GLOBAL
    CHECK(test_fn->type == 2);  // STT_FUNC
  }
  // JNI cache slots for the $code site (10000 + 0): D-INT-60, all
  // slots share one .bss section (.bss.__td_jni_cache), addressed by
  // id (class id*16, method id*16+8; see jni_calls.h). Site 10000
  // -> class 160000, method 160008; section size 16*(10000+1).
  const ElfSectionInfo* cache = elf.find(".bss.__td_jni_cache");
  CHECK(cache != nullptr);
  if (cache != nullptr) {
    CHECK(cache->type == 8);  // SHT_NOBITS
    CHECK(cache->size == 16 * (10000 + 1));
    CHECK((cache->flags & 0x1) != 0);  // SHF_WRITE
    CHECK((cache->flags & 0x2) != 0);  // SHF_ALLOC
    CHECK(cache->align == 8);
  }
  const ElfSymbolInfo* class_slot = nullptr;
  const ElfSymbolInfo* method_slot = nullptr;
  for (const ElfSymbolInfo& s : syms) {
    if (s.name == "__td_jni_class_10000") class_slot = &s;
    if (s.name == "__td_jni_method_10000") method_slot = &s;
  }
  CHECK(class_slot != nullptr);
  CHECK(method_slot != nullptr);
  if (class_slot != nullptr && method_slot != nullptr) {
    CHECK(class_slot->bind == 1);  // STB_GLOBAL
    CHECK(class_slot->type == 1);  // STT_OBJECT
    CHECK(class_slot->size == 8);
    CHECK(method_slot->bind == 1);
    CHECK(method_slot->type == 1);
    CHECK(method_slot->size == 8);
    CHECK(class_slot->shndx == method_slot->shndx);
    CHECK(class_slot->shndx != 0);
    CHECK(class_slot->value == 16 * 10000);
    CHECK(method_slot->value == 16 * 10000 + 8);
  }
  // The test function calls the three runtime JNI helpers.
  std::vector<ElfReloc> relocs =
      read_relocs(elf, ".rela.text." + kTestSym);
  bool saw_env = false, saw_load = false, saw_err = false;
  for (const ElfReloc& r : relocs) {
    if (r.type == 283 /* R_AARCH64_CALL26 */ && r.sym < syms.size()) {
      if (syms[r.sym].name == "td_jni_env") saw_env = true;
      if (syms[r.sym].name == "td_jni_load_app_class") saw_load = true;
      if (syms[r.sym].name == "td_set_last_jni_error") saw_err = true;
    }
  }
  CHECK(saw_env);
  CHECK(saw_load);
  CHECK(saw_err);
  if (!out_dir.empty()) {
    write_file(out_dir + "/jni_null_mid.o", obj.bytes);
  }
}

void test_dint60_jni_cache_single_bss() {
  // D-INT-60 regression: 1000 distinct $code call sites must NOT
  // explode the section count. The old layout emitted one .bss
  // section per slot (2 per site), so 1000 sites meant 2000+ .bss
  // sections; V12's 70,000 sites meant > 140,000 sections and the
  // ELF writer's 16-bit e_shnum/e_shstrndx truncated (corrupt .o,
  // lld "invalid sh_type for string table section"). The merged
  // layout keeps exactly one .bss section regardless of site count.
  const int kSites = 1000;
  IrModule mod;
  mod.module_name = "TestDint60";
  mod.files = {"test.t"};
  mod.string_table = {
      "Test.Holder$Code",
      "$code$0",
      "(LTest/Holder;)V",
  };
  const SourceRange loc = range(0, 12);
  const IrType holder_ty = class_ty("Test/Holder");
  IrClass holder;
  holder.qualified_name = "Test/Holder";
  holder.base_name = kActivityBase;
  IrMethodInfo created;
  created.name = "创建完毕";
  created.signature = sig(ty(IrTypeKind::Void), {}, true, holder_ty);
  created.signature.name = "创建完毕";
  created.signature.qualified_name = "Test/Holder.创建完毕";
  created.vtable_slot = 0;
  holder.methods = {created};
  holder.events = {IrEventInfo{"创建完毕", 1, "Test/Holder.创建完毕"}};
  mod.classes = {holder};
  {
    IrFunction fn;
    fn.qualified_name = "Test/Holder.创建完毕";
    fn.class_name = "Test/Holder";
    fn.signature = sig(ty(IrTypeKind::Void), {}, true, holder_ty);
    fn.params = {IrParam{"本对象", holder_ty, 0}};
    fn.range = loc;
    fn.is_event_handler = true;
    std::vector<IrInstruction> insts = entry_stores(fn);
    insts.push_back(instr(IrOp::Return, loc));
    fn.blocks = {block(0, insts)};
    mod.functions.push_back(fn);
  }
  {
    IrFunction fn;
    fn.qualified_name = "TestDint60";
    fn.class_name = "Test/Holder";
    fn.signature = sig(ty(IrTypeKind::Void), {});
    fn.range = loc;
    std::vector<IrInstruction> insts;
    for (int i = 0; i < kSites; ++i) {
      IrInstruction call = instr(IrOp::CallCode, loc);
      call.symbol = "code<" + std::to_string(i) + ">:$code$0";
      call.class_name = "Test/Holder$Code";
      call.signature = sig(ty(IrTypeKind::Void), {holder_ty});
      call.has_signature = true;
      call.operands = {const_int(0, ty(IrTypeKind::Ptr))};
      insts.push_back(call);
    }
    insts.push_back(instr(IrOp::Return, loc));
    fn.blocks = {block(0, insts)};
    mod.functions.push_back(fn);
  }
  Diagnostics diags;
  AArch64Backend backend(mod, nullptr, diags);
  ObjectFile obj = backend.emit_object();
  CHECK(!diags.has_errors());
  CHECK(!obj.bytes.empty());
  ElfFile elf;
  CHECK(elf.parse(obj.bytes));
  // One merged .bss section, addressed by id (class id*16, method
  // id*16+8); size 16 * (max_id + 1) = 16 * 11000 for sites
  // 10000..10999. Total section count stays small (old layout: 2000+).
  const ElfSectionInfo* cache = elf.find(".bss.__td_jni_cache");
  CHECK(cache != nullptr);
  if (cache != nullptr) {
    CHECK(cache->type == 8);  // SHT_NOBITS
    CHECK(cache->size == 16 * (10000 + kSites));
  }
  CHECK(elf.sections.size() < 500);
  // No per-slot .bss section remains.
  for (const ElfSectionInfo& s : elf.sections) {
    CHECK(s.name.find(".bss.__td_jni_class_") != 0);
    CHECK(s.name.find(".bss.__td_jni_method_") != 0);
  }
  // First and last site slots land at the expected offsets.
  std::vector<ElfSymbolInfo> syms = read_symbols(elf);
  const ElfSymbolInfo* first = nullptr;
  const ElfSymbolInfo* last = nullptr;
  for (const ElfSymbolInfo& s : syms) {
    if (s.name == "__td_jni_class_10000") first = &s;
    if (s.name == "__td_jni_method_10999") last = &s;
  }
  CHECK(first != nullptr);
  CHECK(last != nullptr);
  if (first != nullptr) {
    CHECK(first->value == 16 * 10000);
  }
  if (last != nullptr) {
    CHECK(last->value == 16 * (10000 + kSites - 1) + 8);
  }
}

void test_stage2_native_wiring() {
  // collect_jni_cache_site_ids: bind<N> sites map to the slot id
  // TD_JNI_CACHE_COUNT + N, sorted and deduped; malformed symbols
  // are skipped.
  {
    IrModule mod;
    IrFunction fn;
    fn.qualified_name = "示例.应用.f";
    IrInstruction cb1 = instr(IrOp::CallBinding, range(0, 1));
    cb1.symbol = "bind<3>:活动.请求权限";
    IrInstruction cb2 = instr(IrOp::CallBinding, range(0, 1));
    cb2.symbol = "bind<1>:活动.检查权限";
    IrInstruction bad = instr(IrOp::CallBinding, range(0, 1));
    bad.symbol = "bindX:活动.坏";
    fn.blocks = {block(0, {cb1, cb2, bad})};
    mod.functions.push_back(fn);
    std::vector<uint32_t> ids = collect_jni_cache_site_ids(mod);
    CHECK(ids.size() == 2);
    if (ids.size() == 2) {
      CHECK(ids[0] == TD_JNI_CACHE_COUNT + 1);
      CHECK(ids[1] == TD_JNI_CACHE_COUNT + 3);
    }
  }

  // D-BE-12 cache slots + wrapper wiring on the greeting module
  // (no package, no __td_init function).
  IrModule mod = make_greeting_module();
  Diagnostics diags;
  AArch64Backend backend(mod, nullptr, diags);
  ObjectFile obj = backend.emit_object();
  CHECK(!diags.has_errors());
  CHECK(!obj.bytes.empty());
  ElfFile elf;
  CHECK(elf.parse(obj.bytes));
  std::vector<ElfSymbolInfo> syms = read_symbols(elf);
  // D-INT-60: one merged .bss section for all JNI cache slots
  // (fixed framework slots + collected call sites), 16 bytes per
  // slot id (class +0, method +8). No per-slot sections.
  const ElfSectionInfo* cache = elf.find(".bss.__td_jni_cache");
  CHECK(cache != nullptr);
  if (cache != nullptr) {
    CHECK(cache->type == 8);  // SHT_NOBITS
    CHECK((cache->flags & 0x1) != 0);  // SHF_WRITE
    CHECK((cache->flags & 0x2) != 0);  // SHF_ALLOC
    CHECK(cache->align == 8);
  }
  for (int32_t n = 0; n < TD_JNI_CACHE_COUNT; ++n) {
    const std::string pair[2] = {jni_class_slot_symbol(
                                     static_cast<uint32_t>(n)),
                                 jni_method_slot_symbol(
                                     static_cast<uint32_t>(n))};
    for (int k = 0; k < 2; ++k) {
      const std::string& slot = pair[k];
      bool found = false;
      for (const ElfSymbolInfo& s : syms) {
        if (s.name == slot) {
          found = true;
          CHECK(s.bind == 1);  // STB_GLOBAL
          CHECK(s.type == 1);  // STT_OBJECT
          CHECK(s.size == 8);
          CHECK(s.shndx != 0);
          if (cache != nullptr) {
            CHECK(s.shndx ==
                  static_cast<uint16_t>(cache - elf.sections.data()));
          }
          CHECK(s.value == static_cast<uint64_t>(16 * n + 8 * k));
        }
      }
      CHECK(found);
    }
  }
  // Input-pump pointer table: 24 bytes, three ABS64 relocs: the two
  // runtime queue callbacks, in order, then (D-INT-59) the onStart
  // dispatch function td_on_start_dispatch_created at offset 16.
  const ElfSectionInfo* cbs = elf.find(".data.rel.ro.tdinputcbs");
  CHECK(cbs != nullptr);
  if (cbs != nullptr) {
    CHECK(cbs->size == 24);
    std::vector<ElfReloc> relocs = read_relocs(elf, ".rela" + cbs->name);
    CHECK(relocs.size() == 3);
    if (relocs.size() == 3) {
      CHECK(relocs[0].type == 257);  // R_AARCH64_ABS64
      CHECK(relocs[0].offset == 0);
      CHECK(relocs[1].type == 257);
      CHECK(relocs[1].offset == 8);
      CHECK(relocs[2].type == 257);
      CHECK(relocs[2].offset == 16);
      if (relocs[0].sym < syms.size()) {
        CHECK(syms[relocs[0].sym].name == "td_on_input_queue_created");
      }
      if (relocs[1].sym < syms.size()) {
        CHECK(syms[relocs[1].sym].name == "td_on_input_queue_destroyed");
      }
      if (relocs[2].sym < syms.size()) {
        CHECK(syms[relocs[2].sym].name == "td_on_start_dispatch_created");
      }
    }
  }
  // Wrapper: CALL26 to td_input_init and td_set_activity_handle, an
  // adrp to the callback table, the 16-byte spill (sub/add sp,#16),
  // and (D-INT-59) a CALL26 to td_on_start_dispatch_created — the
  // fallback dispatch when onStart could not be wired (e.g. the
  // qemu harness, activity == 0). The 创建完毕 handler is NOT called
  // directly from the wrapper any more: in the normal case it runs
  // from the onStart callback (td_on_start_dispatch_created), after
  // the carrier's onCreate override body. The dispatch function
  // itself calls the handler (checked below).
  const ElfSectionInfo* wrap = elf.find(".text.ANativeActivity_onCreate");
  CHECK(wrap != nullptr);
  if (wrap != nullptr) {
    std::vector<ElfReloc> relocs =
        read_relocs(elf, ".rela.text.ANativeActivity_onCreate");
    bool saw_input_init = false, saw_set_handle = false, saw_init = false;
    bool saw_dispatch = false;
    bool saw_cb_table = false;
    // D-INT-64: the wrapper resets the 创建完毕 once-flag for the
    // new instance (adrp to .bss.__td_created_dispatched) so a
    // second entry in the same process re-runs 创建完毕.
    bool saw_flag_reset = false;
    size_t cbs_index = 0, flag_index = 0;
    for (size_t i = 0; i < elf.sections.size(); ++i) {
      if (elf.sections[i].name == ".data.rel.ro.tdinputcbs") cbs_index = i;
      if (elf.sections[i].name == ".bss.__td_created_dispatched")
        flag_index = i;
    }
    for (const ElfReloc& r : relocs) {
      if (r.type == 283 && r.sym < syms.size()) {  // CALL26
        if (syms[r.sym].name == "td_input_init") saw_input_init = true;
        if (syms[r.sym].name == "td_set_activity_handle") {
          saw_set_handle = true;
        }
        if (syms[r.sym].name ==
            mangle_name(std::string(kWindow) + ".__td_init")) {
          saw_init = true;
        }
        if (syms[r.sym].name == "td_on_start_dispatch_created") {
          saw_dispatch = true;
        }
      }
      if (r.type == 275 &&  // ADR_PREL_PG_HI21, section symbol
          r.sym < syms.size() &&
          syms[r.sym].type == 3 /* STT_SECTION */ &&
          syms[r.sym].shndx == cbs_index) {
        saw_cb_table = true;
      }
      if (r.type == 275 &&  // ADR_PREL_PG_HI21, section symbol
          r.sym < syms.size() &&
          syms[r.sym].type == 3 /* STT_SECTION */ &&
          syms[r.sym].shndx == flag_index) {
        saw_flag_reset = true;
      }
    }
    CHECK(saw_input_init);
    CHECK(saw_set_handle);
    CHECK(!saw_init);
    CHECK(saw_dispatch);
    CHECK(saw_cb_table);
    CHECK(saw_flag_reset);
    std::vector<uint8_t> code = elf.section_bytes(*wrap);
    std::vector<uint32_t> words;
    for (size_t i = 0; i + 4 <= code.size(); i += 4) {
      words.push_back(read_u32(code, i));
    }
    bool saw_sub16 = false, saw_add16 = false;
    for (uint32_t w : words) {
      if (w == 0xD10043FF) saw_sub16 = true;  // sub sp, sp, #16
      if (w == 0x910043FF) saw_add16 = true;  // add sp, sp, #16
    }
    CHECK(saw_sub16);
    CHECK(saw_add16);
  }

  // D-INT-59: the onStart dispatch function exists, calls
  // td_activity_handle and then the 创建完毕 handler (CALL26), and
  // the once-flag section .bss.__td_created_dispatched exists (8
  // bytes, STT_OBJECT, global).
  {
    const ElfSectionInfo* disp =
        elf.find(".text.td_on_start_dispatch_created");
    CHECK(disp != nullptr);
    if (disp != nullptr) {
      std::vector<ElfReloc> relocs = read_relocs(
          elf, ".rela.text.td_on_start_dispatch_created");
      bool saw_handle = false, saw_handler = false;
      for (const ElfReloc& r : relocs) {
        if (r.type == 283 && r.sym < syms.size()) {  // CALL26
          if (syms[r.sym].name == "td_activity_handle") saw_handle = true;
          if (syms[r.sym].name ==
              mangle_name(std::string(kWindow) + ".创建完毕")) {
            saw_handler = true;
          }
        }
      }
      CHECK(saw_handle);
      CHECK(saw_handler);
    }
    const ElfSectionInfo* flag = elf.find(".bss.__td_created_dispatched");
    CHECK(flag != nullptr);
    if (flag != nullptr) CHECK(flag->size == 8);
    bool found_flag_sym = false;
    for (const ElfSymbolInfo& s : syms) {
      if (s.name == "__td_created_dispatched") {
        found_flag_sym = true;
        CHECK(s.bind == 1);  // STB_GLOBAL
        CHECK(s.type == 1);  // STT_OBJECT
        CHECK(s.size == 8);
      }
    }
    CHECK(found_flag_sym);
  }

  // Wrapper with a __td_init function: the wrapper calls it.
  {
    IrModule mod2 = make_greeting_module();
    IrFunction init_fn;
    init_fn.qualified_name = std::string(kWindow) + ".__td_init";
    init_fn.class_name = kWindow;
    init_fn.signature =
        sig(ty(IrTypeKind::Void), {}, true, class_ty(kWindow));
    init_fn.range = range(0, 12);
    IrParam self;
    self.name = "本对象";
    self.type = class_ty(kWindow);
    self.slot = 0;
    init_fn.params = {self};
    std::vector<IrInstruction> insts = entry_stores(init_fn);
    insts.push_back(instr(IrOp::Return, range(0, 12)));
    init_fn.blocks = {block(0, insts)};
    mod2.functions.push_back(init_fn);
    Diagnostics d2;
    AArch64Backend b2(mod2, nullptr, d2);
    ObjectFile o2 = b2.emit_object();
    CHECK(!d2.has_errors());
    ElfFile e2;
    CHECK(e2.parse(o2.bytes));
    std::vector<ElfSymbolInfo> s2 = read_symbols(e2);
    const ElfSectionInfo* wrap2 = e2.find(".text.ANativeActivity_onCreate");
    CHECK(wrap2 != nullptr);
    if (wrap2 != nullptr) {
      std::vector<ElfReloc> relocs =
          read_relocs(e2, ".rela.text.ANativeActivity_onCreate");
      bool saw_init = false;
      for (const ElfReloc& r : relocs) {
        if (r.type == 283 && r.sym < s2.size() &&
            s2[r.sym].name ==
                mangle_name(std::string(kWindow) + ".__td_init")) {
          saw_init = true;
        }
      }
      CHECK(saw_init);
    }
  }

  // Java_* forwarders with a package: twenty-seven one-word B stubs
  // (3 stage-2 carriers + 11 stage-3 W6 template carriers + 3 stage-4
  // C13 nativeOnTaskEvent forwarders — one per task-event carrier
  // class — + 1 D-INT-104 onStop + 2 stage-4 CF-4 dispatch
  // forwarders + 7 S4-DBG debug forwarders), each with a single
  // JUMP26 reloc to its td_on_* helper, all exported.
  {
    IrModule mod3 = make_greeting_module();
    Diagnostics d3;
    AArch64Backend b3(mod3, nullptr, d3);
    b3.set_app_package("com.example.permissiondemo");
    ObjectFile o3 = b3.emit_object();
    CHECK(!d3.has_errors());
    ElfFile e3;
    CHECK(e3.parse(o3.bytes));
    std::vector<ElfSymbolInfo> s3 = read_symbols(e3);
    const char* kJava[22] = {
        "Java_com_example_permissiondemo_TieDirectActivity_"
        "nativeOnPermissionResult",
        "Java_com_example_permissiondemo_TieDirectActivity_"
        "nativeOnActivityResult",
        "Java_com_example_permissiondemo_TieDirectActivity_"
        "nativeOnTaskEvent",
        // S4-CF-N4 (b)：dispatch 转发（原生载体 (b) 起声明；
        // V-S7 PKG-448 核对依据）。
        "Java_com_example_permissiondemo_TieDirectActivity_"
        "nativeOnTouchEvent",
        "Java_com_example_permissiondemo_TieDirectActivity_"
        "nativeOnKeyEvent",
        "Java_com_example_permissiondemo_TieDirectReceiver_"
        "nativeOnBroadcast",
        "Java_com_example_permissiondemo_TieDirectWebViewClient_"
        "nativeOnPageFinished",
        "Java_com_example_permissiondemo_TieDirectWebViewClient_"
        "nativeOnReceivedError",
        "Java_com_example_permissiondemo_TieDirectWebViewClient_"
        "nativeShouldOverrideUrlLoading",
        "Java_com_example_permissiondemo_TieDirectWebChromeClient_"
        "nativeOnProgressChanged",
        "Java_com_example_permissiondemo_TieDirectWebChromeClient_"
        "nativeOnJsAlert",
        "Java_com_example_permissiondemo_TieDirectWebChromeClient_"
        "nativeOnJsConfirm",
        "Java_com_example_permissiondemo_TieDirectTtsInitListener_"
        "nativeOnTtsInit",
        "Java_com_example_permissiondemo_TieDirectTtsInitListener_"
        "nativeOnTaskEvent",
        "Java_com_example_permissiondemo_TieDirectTtsProgressListener_"
        "nativeOnTtsStart",
        "Java_com_example_permissiondemo_TieDirectTtsProgressListener_"
        "nativeOnTtsDone",
        "Java_com_example_permissiondemo_TieDirectTtsProgressListener_"
        "nativeOnTtsError",
        // D-INT-104：onStop 静态导出（与 nativeOnTtsDone 同款）。
        "Java_com_example_permissiondemo_TieDirectTtsProgressListener_"
        "nativeOnTtsStop",
        "Java_com_example_permissiondemo_TieDirectTtsProgressListener_"
        "nativeOnTaskEvent",
        "Java_com_example_permissiondemo_TieDirectOverlayListener_"
        "nativeOnOverlayTouch",
        // S4-SF-1：旧 7 个缎带 native 已删，debug 转发只留
        // nativeOnDebugLog（日志转发）与 nativeOnDebugDispatchProbe
        //（D-INT-115 探针）。setup/surfaceCreated/surfaceChanged/
        // surfaceDestroyed 4 桩随 SF-1 从 kForwarders 删除，本表
        // 同步去掉（D-INT-116 全量复跑发现旧表仍期望此 4 导出）。
        // D-INT-112 教训：DEX 声明与 .so 转发桩表须同步，否则原
        // 生模式自验报 PKG-448；均非 activity_only。
        "Java_com_example_permissiondemo_TieDirectActivity_"
        "nativeOnDebugLog",
        // D-INT-115：dispatch 探针的静态导出（DEX 声明 + .so
        // 转发桩须同步，D-INT-112 同款）。
        "Java_com_example_permissiondemo_TieDirectActivity_"
        "nativeOnDebugDispatchProbe"};
    const char* kHelpers[22] = {
        "td_on_permission_result", "td_on_activity_result",
        "td_on_task_event", "td_on_touch_event", "td_on_key_event",
        "td_on_broadcast", "td_on_page_finished",
        "td_on_received_error", "td_on_should_override_url_loading",
        "td_on_progress_changed", "td_on_js_alert", "td_on_js_confirm",
        "td_on_tts_init", "td_on_task_event", "td_on_tts_start",
        "td_on_tts_done", "td_on_tts_error", "td_on_tts_stop",
        "td_on_task_event",
        "td_on_overlay_touch",
        "td_on_debug_log", "td_on_debug_dispatch_probe"};
    for (int i = 0; i < 22; ++i) {
      CHECK(vec_contains(o3.exported_symbols, kJava[i]));
      const ElfSectionInfo* sec = e3.find(std::string(".text.") + kJava[i]);
      CHECK(sec != nullptr);
      if (sec != nullptr) {
        CHECK(sec->size == 4);
        std::vector<uint8_t> code = e3.section_bytes(*sec);
        CHECK(code.size() == 4);
        if (code.size() == 4) CHECK(read_u32(code, 0) == 0x14000000);
        std::vector<ElfReloc> relocs =
            read_relocs(e3, ".rela.text." + std::string(kJava[i]));
        CHECK(relocs.size() == 1);
        if (relocs.size() == 1) {
          CHECK(relocs[0].type == 282);  // R_AARCH64_JUMP26
          CHECK(relocs[0].offset == 0);
          if (relocs[0].sym < s3.size()) {
            CHECK(s3[relocs[0].sym].name == kHelpers[i]);
          }
        }
      }
      bool found = false;
      for (const ElfSymbolInfo& s : s3) {
        if (s.name == kJava[i]) {
          found = true;
          CHECK(s.bind == 1);  // STB_GLOBAL
          CHECK(s.type == 2);  // STT_FUNC
        }
      }
      CHECK(found);
    }
  }
  // Package with an underscore: '_' escapes to '_1' in JNI names.
  {
    IrModule mod4 = make_greeting_module();
    Diagnostics d4;
    AArch64Backend b4(mod4, nullptr, d4);
    b4.set_app_package("com.example.my_app");
    ObjectFile o4 = b4.emit_object();
    CHECK(!d4.has_errors());
    CHECK(vec_contains(
        o4.exported_symbols,
        "Java_com_example_my_1app_TieDirectActivity_nativeOnPermissionResult"));
  }
  // No package: no Java_* anywhere.
  {
    IrModule mod5 = make_greeting_module();
    Diagnostics d5;
    AArch64Backend b5(mod5, nullptr, d5);
    ObjectFile o5 = b5.emit_object();
    CHECK(!d5.has_errors());
    for (const std::string& s : o5.exported_symbols) {
      CHECK(s.rfind("Java_", 0) != 0);
    }
    ElfFile e5;
    CHECK(e5.parse(o5.bytes));
    std::vector<ElfSymbolInfo> s5 = read_symbols(e5);
    for (const ElfSymbolInfo& s : s5) {
      CHECK(s.name.rfind("Java_", 0) != 0);
    }
  }
}

// D-INT-80: Activity-carrier JNI entry. With --carrier activity the
// backend emits Java_<pkg>_TieDirectActivity_nativeOnActivityCreate
// (not ANativeActivity_onCreate), calls td_activity_init (not
// td_input_init), emits no .data.rel.ro.tdinputcbs table, and adds
// the nativeOnStart/nativeOnDestroy forwarders. The dispatch
// function td_on_start_dispatch_created is still emitted (both
// carriers dispatch 创建完毕 from onStart).
void test_activity_carrier_entry() {
  const std::string kEntry =
      "Java_com_example_demo_TieDirectActivity_nativeOnActivityCreate";
  IrModule mod = make_greeting_module();
  Diagnostics diags;
  AArch64Backend backend(mod, nullptr, diags);
  backend.set_app_package("com.example.demo");
  backend.set_carrier_kind(CarrierKind::kActivity);
  ObjectFile obj = backend.emit_object();
  CHECK(!diags.has_errors());
  CHECK(!obj.bytes.empty());
  ElfFile elf;
  CHECK(elf.parse(obj.bytes));
  std::vector<ElfSymbolInfo> syms = read_symbols(elf);

  // Entry symbol present, native wrapper absent.
  CHECK(vec_contains(obj.exported_symbols, kEntry));
  CHECK(!vec_contains(obj.exported_symbols, "ANativeActivity_onCreate"));
  const ElfSectionInfo* entry_sec = elf.find(".text." + kEntry);
  CHECK(entry_sec != nullptr);
  CHECK(elf.find(".text.ANativeActivity_onCreate") == nullptr);
  // No input-pump table on the Activity path.
  CHECK(elf.find(".data.rel.ro.tdinputcbs") == nullptr);

  // Entry body: CALL26 to td_activity_init (not td_input_init),
  // td_set_activity_handle and the onStart dispatch; the once-flag
  // reset (adrp to .bss.__td_created_dispatched) is shared with the
  // native wrapper. The plain greeting module has no __td_init.
  if (entry_sec != nullptr) {
    std::vector<ElfReloc> relocs =
        read_relocs(elf, ".rela.text." + kEntry);
    bool saw_activity_init = false, saw_input_init = false;
    bool saw_set_handle = false, saw_init = false, saw_dispatch = false;
    bool saw_flag_reset = false;
    size_t flag_index = 0;
    for (size_t i = 0; i < elf.sections.size(); ++i) {
      if (elf.sections[i].name == ".bss.__td_created_dispatched")
        flag_index = i;
    }
    for (const ElfReloc& r : relocs) {
      if (r.type == 283 && r.sym < syms.size()) {  // CALL26
        if (syms[r.sym].name == "td_activity_init")
          saw_activity_init = true;
        if (syms[r.sym].name == "td_input_init") saw_input_init = true;
        if (syms[r.sym].name == "td_set_activity_handle")
          saw_set_handle = true;
        if (syms[r.sym].name ==
            mangle_name(std::string(kWindow) + ".__td_init"))
          saw_init = true;
        if (syms[r.sym].name == "td_on_start_dispatch_created")
          saw_dispatch = true;
      }
      if (r.type == 275 &&  // ADR_PREL_PG_HI21, section symbol
          r.sym < syms.size() &&
          syms[r.sym].type == 3 /* STT_SECTION */ &&
          syms[r.sym].shndx == flag_index) {
        saw_flag_reset = true;
      }
    }
    CHECK(saw_activity_init);
    CHECK(!saw_input_init);
    CHECK(saw_set_handle);
    CHECK(!saw_init);
    CHECK(saw_dispatch);
    CHECK(saw_flag_reset);
    std::vector<uint8_t> code = elf.section_bytes(*entry_sec);
    std::vector<uint32_t> words;
    for (size_t i = 0; i + 4 <= code.size(); i += 4) {
      words.push_back(read_u32(code, i));
    }
    bool saw_sub16 = false, saw_add16 = false;
    for (uint32_t w : words) {
      if (w == 0xD10043FF) saw_sub16 = true;  // sub sp, sp, #16
      if (w == 0x910043FF) saw_add16 = true;  // add sp, sp, #16
    }
    CHECK(saw_sub16);
    CHECK(saw_add16);
  }

  // Entry with a __td_init function: the entry calls it.
  {
    IrModule mod2 = make_greeting_module();
    IrFunction init_fn;
    init_fn.qualified_name = std::string(kWindow) + ".__td_init";
    init_fn.class_name = kWindow;
    init_fn.signature =
        sig(ty(IrTypeKind::Void), {}, true, class_ty(kWindow));
    init_fn.range = range(0, 12);
    IrParam self;
    self.name = "本对象";
    self.type = class_ty(kWindow);
    self.slot = 0;
    init_fn.params = {self};
    std::vector<IrInstruction> insts = entry_stores(init_fn);
    insts.push_back(instr(IrOp::Return, range(0, 12)));
    init_fn.blocks = {block(0, insts)};
    mod2.functions.push_back(init_fn);
    Diagnostics d2;
    AArch64Backend b2(mod2, nullptr, d2);
    b2.set_app_package("com.example.demo");
    b2.set_carrier_kind(CarrierKind::kActivity);
    ObjectFile o2 = b2.emit_object();
    CHECK(!d2.has_errors());
    ElfFile e2;
    CHECK(e2.parse(o2.bytes));
    std::vector<ElfSymbolInfo> s2 = read_symbols(e2);
    const ElfSectionInfo* entry2 = e2.find(".text." + kEntry);
    CHECK(entry2 != nullptr);
    if (entry2 != nullptr) {
      std::vector<ElfReloc> relocs =
          read_relocs(e2, ".rela.text." + kEntry);
      bool saw_init = false;
      for (const ElfReloc& r : relocs) {
        if (r.type == 283 && r.sym < s2.size() &&
            s2[r.sym].name ==
                mangle_name(std::string(kWindow) + ".__td_init")) {
          saw_init = true;
        }
      }
      CHECK(saw_init);
    }
  }

  // The three Activity-only forwarders, each a one-word B stub to its
  // helper (nativeOnStart -> the backend-generated dispatch,
  // nativeOnDestroy -> the runtime helper, nativeOnUiResume -> the
  // D-75 H4 tick entry), all exported.
  {
    const char* kJava[3] = {
        "Java_com_example_demo_TieDirectActivity_nativeOnStart",
        "Java_com_example_demo_TieDirectActivity_nativeOnDestroy",
        "Java_com_example_demo_TieDirectActivity_nativeOnUiResume"};
    const char* kHelpers[3] = {"td_on_start_dispatch_created",
                               "td_activity_destroy", "td_on_ui_resume"};
    for (int i = 0; i < 3; ++i) {
      CHECK(vec_contains(obj.exported_symbols, kJava[i]));
      const ElfSectionInfo* sec = elf.find(std::string(".text.") + kJava[i]);
      CHECK(sec != nullptr);
      if (sec != nullptr) {
        CHECK(sec->size == 4);
        std::vector<uint8_t> code = elf.section_bytes(*sec);
        CHECK(code.size() == 4);
        if (code.size() == 4) CHECK(read_u32(code, 0) == 0x14000000);
        std::vector<ElfReloc> relocs =
            read_relocs(elf, ".rela.text." + std::string(kJava[i]));
        CHECK(relocs.size() == 1);
        if (relocs.size() == 1) {
          CHECK(relocs[0].type == 282);  // R_AARCH64_JUMP26
          CHECK(relocs[0].offset == 0);
          if (relocs[0].sym < syms.size()) {
            CHECK(syms[relocs[0].sym].name == kHelpers[i]);
          }
        }
      }
      bool found = false;
      for (const ElfSymbolInfo& s : syms) {
        if (s.name == kJava[i]) {
          found = true;
          CHECK(s.bind == 1);  // STB_GLOBAL
          CHECK(s.type == 2);  // STT_FUNC
        }
      }
      CHECK(found);
    }
  }

  // Empty package + Activity: hard error (no JNI name can be formed).
  {
    IrModule mod3 = make_greeting_module();
    Diagnostics d3;
    AArch64Backend b3(mod3, nullptr, d3);
    b3.set_carrier_kind(CarrierKind::kActivity);
    ObjectFile o3 = b3.emit_object();
    CHECK(d3.has_errors());
    CHECK(o3.bytes.empty());
    bool found = false;
    for (const Diagnostic& d : d3.all()) {
      if (d.code == "TD-N-301") found = true;
    }
    CHECK(found);
  }

  // activity_carrier_entry_symbol: the driver root, same bytes the
  // backend emits (underscore escapes to _1).
  CHECK(activity_carrier_entry_symbol("com.example.demo") == kEntry);
  CHECK(activity_carrier_entry_symbol("com.example.my_app") ==
        "Java_com_example_my_1app_TieDirectActivity_"
        "nativeOnActivityCreate");
  CHECK(activity_carrier_entry_symbol("").empty());
}

void test_permission_builtin_emit() {
  // W5/W6: the lowered permission builtins carry the event number
  // (and request code) as extra constant operands; the backend must
  // emit plain `bl` calls with the receiver in x0 and the constants
  // in x2/x3. Hand-built IR mirroring the IR test's lowering.
  IrModule mod = make_greeting_module();
  const IrType window_ty = class_ty(kWindow);
  const SourceRange loc = range(0, 12);
  IrMethodInfo info;
  info.name = "请求权限测试";
  info.signature = sig(ty(IrTypeKind::I32), {}, true, window_ty);
  info.signature.name = "请求权限测试";
  info.signature.qualified_name = std::string(kWindow) + ".请求权限测试";
  info.vtable_slot = 6;
  mod.classes[0].methods.push_back(info);

  IrFunction fn;
  fn.qualified_name = std::string(kWindow) + ".请求权限测试";
  fn.class_name = kWindow;
  fn.signature = info.signature;
  fn.params = {IrParam{"本对象", window_ty, 0}};
  fn.range = loc;
  fn.is_event_handler = false;
  std::vector<IrInstruction> insts = entry_stores(fn);
  IrInstruction self = with_result(instr(IrOp::LoadLocal, loc), 0, window_ty);
  self.slot = 0;
  insts.push_back(self);
  IrInstruction str = with_result(instr(IrOp::CallNative, loc), 1,
                                   ty(IrTypeKind::Text));
  str.symbol = "td_string_from_utf8";
  str.signature = sig(ty(IrTypeKind::Text), {ty(IrTypeKind::I32)});
  str.has_signature = true;
  str.operands = {const_int(0, ty(IrTypeKind::I32))};
  insts.push_back(str);
  IrInstruction req =
      with_result(instr(IrOp::CallBuiltin, loc), 2, ty(IrTypeKind::I32));
  req.symbol = "td_request_permission";
  req.signature = sig(ty(IrTypeKind::I32),
                      {window_ty, ty(IrTypeKind::Text), ty(IrTypeKind::I32),
                       ty(IrTypeKind::I32)});
  req.has_signature = true;
  req.operands = {temp(0, window_ty), temp(1, ty(IrTypeKind::Text)),
                  const_int(2, ty(IrTypeKind::I32)),
                  const_int(1, ty(IrTypeKind::I32))};
  insts.push_back(req);
  IrInstruction reg =
      with_result(instr(IrOp::CallBuiltin, loc), 3, ty(IrTypeKind::I32));
  reg.symbol = "td_register_receiver";
  reg.signature = sig(ty(IrTypeKind::I32),
                      {window_ty, ty(IrTypeKind::Text), ty(IrTypeKind::I32)});
  reg.has_signature = true;
  reg.operands = {temp(0, window_ty), temp(1, ty(IrTypeKind::Text)),
                  const_int(4, ty(IrTypeKind::I32))};
  insts.push_back(reg);
  IrInstruction ret = instr(IrOp::Return, loc);
  ret.operands = {temp(2, ty(IrTypeKind::I32))};
  insts.push_back(ret);
  fn.blocks = {block(0, insts)};
  mod.functions.push_back(fn);

  Diagnostics diags;
  AArch64Backend backend(mod, nullptr, diags);
  ObjectFile obj = backend.emit_object();
  CHECK(!diags.has_errors());
  CHECK(!obj.bytes.empty());
  ElfFile elf;
  CHECK(elf.parse(obj.bytes));
  const ElfSectionInfo* text =
      elf.find(".text." + mangle_name(fn.qualified_name));
  CHECK(text != nullptr);
  if (text != nullptr) {
    std::vector<ElfSymbolInfo> syms = read_symbols(elf);
    std::vector<ElfReloc> relocs = read_relocs(elf, ".rela" + text->name);
    bool saw_request = false, saw_register = false;
    for (const ElfReloc& r : relocs) {
      if (r.type == 283 /* R_AARCH64_CALL26 */ && r.sym < syms.size()) {
        if (syms[r.sym].name == "td_request_permission") saw_request = true;
        if (syms[r.sym].name == "td_register_receiver") saw_register = true;
      }
    }
    CHECK(saw_request);
    CHECK(saw_register);
  }
}

void test_js_trampoline_emit() {
  // W6: a JS trampoline is emitted under its explicit JNI export symbol
  // (never the mangled name) when the app package is known, and the
  // backend records it in the weak __td_js_methods table the runtime
  // walks at td_input_init. The expected export is exactly what the
  // PKG-448 verifier computes from the DEX native declaration
  // (JniExportName("com/example/demo/JsBridge", "nativeJs_问候")):
  // "Java_com_example_demo_JsBridge_nativeJs_1问候" -- the '_' inside
  // "nativeJs_问候" becomes "_1", the Chinese bytes stay verbatim.
  const std::string kBridge = "示例.桥接.JsBridge";
  const std::string kGreet = kBridge + ".问候";
  const std::string kTramp = kBridge + ".__td_js_trampoline_问候";
  const std::string kJniSym =
      "Java_com_example_demo_JsBridge_nativeJs_1问候";
  const SourceRange loc = range(0, 12);
  const IrType bridge_ty = class_ty(kBridge);

  auto make_module = [&]() {
    IrModule mod = make_greeting_module();
    // Tie method: 问候(内容: 文本): 文本 -- returns its argument.
    IrFunction greet;
    greet.qualified_name = kGreet;
    greet.class_name = kBridge;
    greet.signature = sig(ty(IrTypeKind::Text), {ty(IrTypeKind::Text)},
                          true, bridge_ty);
    greet.signature.name = "问候";
    greet.signature.qualified_name = kGreet;
    greet.params = {IrParam{"本对象", bridge_ty, 0},
                    IrParam{"内容", ty(IrTypeKind::Text), 1}};
    greet.range = loc;
    std::vector<IrInstruction> ginsts = entry_stores(greet);
    IrInstruction gld =
        with_result(instr(IrOp::LoadLocal, loc), 0, ty(IrTypeKind::Text));
    gld.slot = 1;
    ginsts.push_back(gld);
    IrInstruction gret = instr(IrOp::Return, loc);
    gret.operands = {temp(0, ty(IrTypeKind::Text))};
    ginsts.push_back(gret);
    greet.blocks = {block(0, ginsts)};
    mod.functions.push_back(greet);
    // Trampoline, mirroring ir_builder::synthesize_js_trampolines.
    IrFunction tramp;
    tramp.qualified_name = kTramp;
    tramp.class_name = kBridge;
    tramp.signature = sig(ty(IrTypeKind::Ptr),
                          {ty(IrTypeKind::Ptr), ty(IrTypeKind::Ptr),
                           ty(IrTypeKind::I64), ty(IrTypeKind::Ptr)});
    tramp.signature.name = kTramp;
    tramp.signature.qualified_name = kTramp;
    tramp.params = {IrParam{"env", ty(IrTypeKind::Ptr), 0},
                    IrParam{"clazz", ty(IrTypeKind::Ptr), 1},
                    IrParam{"handle", ty(IrTypeKind::I64), 2},
                    IrParam{"内容", ty(IrTypeKind::Ptr), 3}};
    tramp.range = loc;
    tramp.is_js_trampoline = true;
    tramp.js_method_name = "问候";
    tramp.js_jni_signature = "(JLjava/lang/String;)Ljava/lang/String;";
    std::vector<IrInstruction> tinsts = entry_stores(tramp);
    IrInstruction env_ld =
        with_result(instr(IrOp::LoadLocal, loc), 0, ty(IrTypeKind::Ptr));
    env_ld.slot = 0;
    tinsts.push_back(env_ld);
    IrInstruction h_ld =
        with_result(instr(IrOp::LoadLocal, loc), 1, ty(IrTypeKind::I64));
    h_ld.slot = 2;
    tinsts.push_back(h_ld);
    IrInstruction j_ld =
        with_result(instr(IrOp::LoadLocal, loc), 2, ty(IrTypeKind::Ptr));
    j_ld.slot = 3;
    tinsts.push_back(j_ld);
    IrInstruction arg_conv = with_result(instr(IrOp::CallNative, loc), 3,
                                         ty(IrTypeKind::Text));
    arg_conv.symbol = "td_js_arg_string";
    arg_conv.signature = sig(ty(IrTypeKind::Text),
                             {ty(IrTypeKind::Ptr), ty(IrTypeKind::Ptr)});
    arg_conv.has_signature = true;
    arg_conv.operands = {temp(0, ty(IrTypeKind::Ptr)),
                         temp(2, ty(IrTypeKind::Ptr))};
    tinsts.push_back(arg_conv);
    IrInstruction call = with_result(instr(IrOp::Call, loc), 4,
                                     ty(IrTypeKind::Text));
    call.symbol = kGreet;
    call.signature = sig(ty(IrTypeKind::Text),
                         {ty(IrTypeKind::I64), ty(IrTypeKind::Text)});
    call.has_signature = true;
    call.operands = {temp(1, ty(IrTypeKind::I64)),
                     temp(3, ty(IrTypeKind::Text))};
    tinsts.push_back(call);
    IrInstruction res_conv = with_result(instr(IrOp::CallNative, loc), 5,
                                         ty(IrTypeKind::Ptr));
    res_conv.symbol = "td_js_result_string";
    res_conv.signature = sig(ty(IrTypeKind::Ptr),
                             {ty(IrTypeKind::Ptr), ty(IrTypeKind::Text)});
    res_conv.has_signature = true;
    res_conv.operands = {temp(0, ty(IrTypeKind::Ptr)),
                         temp(4, ty(IrTypeKind::Text))};
    tinsts.push_back(res_conv);
    IrInstruction tret = instr(IrOp::Return, loc);
    tret.operands = {temp(5, ty(IrTypeKind::Ptr))};
    tinsts.push_back(tret);
    tramp.blocks = {block(0, tinsts)};
    mod.functions.push_back(tramp);
    return mod;
  };

  auto find_sym = [](const std::vector<ElfSymbolInfo>& syms,
                     const std::string& name) -> const ElfSymbolInfo* {
    for (const ElfSymbolInfo& s : syms)
      if (s.name == name) return &s;
    return nullptr;
  };
  auto str_offset = [](const std::vector<uint8_t>& hay,
                       const std::string& needle) -> int64_t {
    if (needle.empty() || hay.size() < needle.size()) return -1;
    for (size_t i = 0; i + needle.size() <= hay.size(); ++i)
      if (std::memcmp(hay.data() + i, needle.data(), needle.size()) == 0)
        return static_cast<int64_t>(i);
    return -1;
  };

  // With a package: JNI symbol + table.
  {
    IrModule mod = make_module();
    Diagnostics diags;
    AArch64Backend backend(mod, nullptr, diags);
    backend.set_app_package("com.example.demo");
    ObjectFile obj = backend.emit_object();
    CHECK(!diags.has_errors());
    CHECK(!obj.bytes.empty());
    ElfFile elf;
    CHECK(elf.parse(obj.bytes));
    std::vector<ElfSymbolInfo> syms = read_symbols(elf);
    // The trampoline is a global FUNC under the JNI name, and nowhere
    // under its mangled name.
    const ElfSymbolInfo* jni = find_sym(syms, kJniSym);
    CHECK(jni != nullptr);
    if (jni != nullptr) {
      CHECK(jni->bind == 1);  // STB_GLOBAL
      CHECK(jni->type == 2);  // STT_FUNC
    }
    CHECK(find_sym(syms, mangle_name(kTramp)) == nullptr);
    CHECK(elf.find(".text." + kJniSym) != nullptr);
    CHECK(elf.find(".text." + mangle_name(kTramp)) == nullptr);
    // Exported for --gc-sections keep-roots; no phantom mangled name.
    CHECK(vec_contains(obj.exported_symbols, kJniSym));
    CHECK(!vec_contains(obj.exported_symbols, mangle_name(kTramp)));
    // The table: count + one 32-byte entry.
    const ElfSectionInfo* tab = elf.find(".data.rel.ro.tdjsmethods");
    CHECK(tab != nullptr);
    if (tab != nullptr) {
      CHECK(tab->size == 8 + 32);
      std::vector<uint8_t> data = elf.section_bytes(*tab);
      CHECK(data.size() == 40);
      if (data.size() == 40) CHECK(read_u64(data, 0) == 1);
    }
    const ElfSymbolInfo* methods_sym = find_sym(syms, "__td_js_methods");
    const ElfSymbolInfo* count_sym =
        find_sym(syms, "__td_js_method_count");
    CHECK(methods_sym != nullptr);
    CHECK(count_sym != nullptr);
    if (methods_sym != nullptr) {
      CHECK(methods_sym->bind == 1);
      CHECK(methods_sym->type == 1);  // STT_OBJECT
      CHECK(methods_sym->size == 32);
    }
    if (count_sym != nullptr) {
      CHECK(count_sym->bind == 1);
      CHECK(count_sym->type == 1);  // STT_OBJECT
      CHECK(count_sym->size == 8);
    }
    // Table relocs: three string pointers into .rodata.str plus the
    // fn_ptr against the JNI export symbol.
    const ElfSectionInfo* rodata = elf.find(".rodata.str");
    CHECK(rodata != nullptr);
    std::vector<ElfReloc> relocs =
        read_relocs(elf, ".rela.data.rel.ro.tdjsmethods");
    CHECK(relocs.size() == 4);
    if (relocs.size() == 4 && rodata != nullptr) {
      std::vector<uint8_t> ro = elf.section_bytes(*rodata);
      // Index of .rodata.str in the section table (relocs against a
      // section point at its nameless STT_SECTION symbol, by shndx).
      size_t rodata_index = 0;
      for (size_t i = 0; i < elf.sections.size(); ++i)
        if (elf.sections[i].name == ".rodata.str") rodata_index = i;
      const char* kStrs[3] = {"com.example.demo.JsBridge",
                              "nativeJs_问候",
                              "(JLjava/lang/String;)Ljava/lang/String;"};
      for (int i = 0; i < 3; ++i) {
        CHECK(relocs[i].offset == static_cast<uint64_t>(8 + 8 * i));
        CHECK(relocs[i].type == 257);  // R_AARCH64_ABS64
        CHECK(relocs[i].sym < syms.size());
        if (relocs[i].sym < syms.size()) {
          CHECK(syms[relocs[i].sym].type == 3);  // STT_SECTION
          CHECK(syms[relocs[i].sym].shndx == rodata_index);
        }
        CHECK(relocs[i].addend == str_offset(ro, kStrs[i]));
      }
      CHECK(relocs[3].offset == 32);
      CHECK(relocs[3].type == 257);  // R_AARCH64_ABS64
      CHECK(relocs[3].sym < syms.size());
      if (relocs[3].sym < syms.size())
        CHECK(syms[relocs[3].sym].name == kJniSym);
      CHECK(relocs[3].addend == 0);
    }
    // The trampoline body calls both string converters (CALL26).
    std::vector<ElfReloc> trelocs =
        read_relocs(elf, ".rela.text." + kJniSym);
    bool saw_arg = false, saw_res = false;
    for (const ElfReloc& r : trelocs) {
      if (r.type == 283 /* R_AARCH64_CALL26 */ && r.sym < syms.size()) {
        if (syms[r.sym].name == "td_js_arg_string") saw_arg = true;
        if (syms[r.sym].name == "td_js_result_string") saw_res = true;
      }
    }
    CHECK(saw_arg);
    CHECK(saw_res);
  }

  // Without a package: mangled name, no table, no Java_ symbol.
  {
    IrModule mod = make_module();
    Diagnostics diags;
    AArch64Backend backend(mod, nullptr, diags);
    ObjectFile obj = backend.emit_object();
    CHECK(!diags.has_errors());
    CHECK(!obj.bytes.empty());
    ElfFile elf;
    CHECK(elf.parse(obj.bytes));
    std::vector<ElfSymbolInfo> syms = read_symbols(elf);
    const ElfSymbolInfo* mangled = find_sym(syms, mangle_name(kTramp));
    CHECK(mangled != nullptr);
    if (mangled != nullptr) CHECK(mangled->type == 2);  // STT_FUNC
    CHECK(find_sym(syms, kJniSym) == nullptr);
    CHECK(elf.find(".data.rel.ro.tdjsmethods") == nullptr);
    CHECK(find_sym(syms, "__td_js_methods") == nullptr);
    CHECK(find_sym(syms, "__td_js_method_count") == nullptr);
    for (const std::string& s : obj.exported_symbols) {
      CHECK(s.rfind("Java_", 0) != 0);
    }
  }
}


}  // namespace

// 第 4 阶段 C5：协程 Suspend 的原生展开 + 帧访问 + 热启动调用点。
//
// 手写 IR，形态与 ir_builder 对下列程序的降法一致（见
// tests/ir/test_ir.cpp 的 coro_single_await_program）：
//   @异步方法 方法 取标题(): 空
//       变量 问候: 文本 = "你好"（跨段使用 -> 进帧）
//       变量 t: 任务<文本>（无初值 -> 空任务）
//       变量 x: 文本 = 等待 t
//       文本.输出(问候)
//       返回
// 入口函数 (帧) -> 空，blocks[0] 为状态分发；段 0 含登记依赖、取消/
// 失败快查、快速路径分支与慢速路径（存 __await_task_0、置
// __state=1、Suspend）；恢复块重登记后续行；落尾 td_task_complete +
// 返回。另含一同步调用方（热启动：Alloc 帧 + td_task_new + 参数进
// 帧 + 同步 Call 入口函数，返回任务）与一浮点登记调用方（D-53：
// td_task_await_register_f32，返回 单精度）。
//
// 帧布局（D-58 顺序，ClassLayout 规则：虚表 @0、字段自 8 起按自然
// 对齐）：__state@8、__task@16、__err_code@24、__err_msg@32、
// __cancelled@40、__home_sched@44、__result@48（void T 的指针哑槽位）、
// __live_本对象@56、__live_问候@64、__await_task_0@72；对象大小 80。
const char* kCoroEntry = "示例.应用.主窗口.取标题";
const char* kCoroFrame = "示例.应用.主窗口.取标题$Frame";
const char* kCoroCaller = "示例.应用.主窗口.启动取标题";
const char* kCoroFloat = "示例.应用.主窗口.取浮点";

IrType task_ty(const IrType& elem) {
  IrType t;
  t.kind = IrTypeKind::Task;
  t.element = std::make_shared<IrType>(elem);
  return t;
}

IrValue const_null(IrType type) {
  IrValue v;
  v.kind = IrValue::Kind::ConstNull;
  v.type = type;
  return v;
}

IrValue global_ref(const std::string& name) {
  IrValue v;
  v.kind = IrValue::Kind::GlobalRef;
  v.type = ty(IrTypeKind::Ptr);
  v.name = name;
  return v;
}

IrInstruction jump_to(uint32_t target, SourceRange loc) {
  IrInstruction j = instr(IrOp::Jump, loc);
  j.operands = {const_int(target, ty(IrTypeKind::I32))};
  return j;
}

IrInstruction branch_to(IrValue cond, uint32_t then_bb, uint32_t else_bb,
                        SourceRange loc) {
  IrInstruction b = instr(IrOp::Branch, loc);
  b.operands = {cond, const_int(then_bb, ty(IrTypeKind::I32)),
                const_int(else_bb, ty(IrTypeKind::I32))};
  return b;
}

// True when `words` contains an unsigned-offset load/store with the
// given opcode top bits (bits [31:22]) and scaled immediate.
bool has_mem_imm(const std::vector<uint32_t>& words, uint32_t opcode,
                 uint32_t scaled_imm) {
  for (uint32_t w : words) {
    if ((w & 0xFFC00000) == opcode && ((w >> 10) & 0xFFF) == scaled_imm) {
      return true;
    }
  }
  return false;
}

std::vector<uint32_t> section_words(const ElfFile& elf,
                                    const ElfSectionInfo& sec) {
  std::vector<uint8_t> code = elf.section_bytes(sec);
  std::vector<uint32_t> words;
  for (size_t i = 0; i + 4 <= code.size(); i += 4) {
    words.push_back(read_u32(code, i));
  }
  return words;
}

IrModule make_coro_module() {
  IrModule mod = make_greeting_module();
  const IrType window_ty = class_ty(kWindow);
  const IrType frame_ty = class_ty(kCoroFrame);
  const IrType text_ty = ty(IrTypeKind::Text);
  const IrType task_text_ty = task_ty(text_ty);
  const IrType ptr_ty = ty(IrTypeKind::Ptr);
  const IrType i32_ty = ty(IrTypeKind::I32);
  const IrType bool_ty = ty(IrTypeKind::Bool);
  const IrType void_ty = ty(IrTypeKind::Void);
  const SourceRange loc = range(0, 12);

  // 帧类（D-58 顺序；__result 为 void T 的指针哑槽位 @48）。
  IrClass frame;
  frame.qualified_name = kCoroFrame;
  frame.fields = {IrField{"__state", i32_ty, false},
                  IrField{"__task", ptr_ty, false},
                  IrField{"__err_code", i32_ty, false},
                  IrField{"__err_msg", text_ty, false},
                  IrField{"__cancelled", bool_ty, false},
                  IrField{"__home_sched", i32_ty, false},
                  IrField{"__result", ptr_ty, false},
                  IrField{"__live_本对象", window_ty, false},
                  IrField{"__live_问候", text_ty, false},
                  IrField{"__await_task_0", task_text_ty, false}};
  mod.classes.push_back(frame);

  auto load_field = [&](std::vector<IrInstruction>& insts, uint32_t id,
                        IrValue obj, const std::string& field, IrType type) {
    IrInstruction ld = with_result(instr(IrOp::LoadField, loc), id, type);
    ld.field_name = field;
    ld.class_name = kCoroFrame;
    ld.operands = {obj};
    insts.push_back(ld);
  };
  auto store_field = [&](std::vector<IrInstruction>& insts, IrValue obj,
                         const std::string& field, IrValue value) {
    IrInstruction st = instr(IrOp::StoreField, loc);
    st.field_name = field;
    st.class_name = kCoroFrame;
    st.operands = {obj, value};
    insts.push_back(st);
  };
  auto load_local = [&](std::vector<IrInstruction>& insts, uint32_t id,
                        uint32_t slot, IrType type) {
    IrInstruction ld = with_result(instr(IrOp::LoadLocal, loc), id, type);
    ld.slot = slot;
    insts.push_back(ld);
  };
  auto store_local = [&](std::vector<IrInstruction>& insts, uint32_t slot,
                         IrValue value) {
    IrInstruction st = instr(IrOp::StoreLocal, loc);
    st.slot = slot;
    st.operands = {value};
    insts.push_back(st);
  };
  auto native_call = [&](std::vector<IrInstruction>& insts, uint32_t id,
                         const std::string& symbol, IrType ret,
                         std::vector<IrType> params,
                         std::vector<IrValue> operands) {
    IrInstruction c = with_result(instr(IrOp::CallNative, loc), id, ret);
    c.symbol = symbol;
    c.signature = sig(ret, params);
    c.has_signature = true;
    c.operands = operands;
    insts.push_back(c);
  };
  auto native_call_void = [&](std::vector<IrInstruction>& insts,
                              const std::string& symbol,
                              std::vector<IrType> params,
                              std::vector<IrValue> operands) {
    IrInstruction c = instr(IrOp::CallNative, loc);
    c.symbol = symbol;
    c.signature = sig(void_ty, params);
    c.has_signature = true;
    c.operands = operands;
    insts.push_back(c);
  };

  // 入口函数：(帧) -> 空；槽位 0=__frame，1=本对象，2=问候，3=t，4=x。
  IrFunction entry;
  entry.qualified_name = kCoroEntry;
  entry.class_name = kWindow;
  entry.signature = sig(void_ty, {frame_ty});
  entry.params = {IrParam{"__frame", frame_ty, 0}};
  entry.locals = {IrLocal{"本对象", window_ty, 1},
                  IrLocal{"问候", text_ty, 2},
                  IrLocal{"t", task_text_ty, 3},
                  IrLocal{"x", text_ty, 4}};
  entry.range = loc;
  entry.is_state_machine = true;
  entry.state_machine_segments = 2;
  {
    // bb0：状态分发（__state==1 -> 恢复块 bb10，否则 bb1）。
    std::vector<IrInstruction> insts = entry_stores(entry);
    load_local(insts, 0, 0, frame_ty);
    load_field(insts, 1, temp(0, frame_ty), "__live_本对象", window_ty);
    store_local(insts, 1, temp(1, window_ty));
    load_field(insts, 2, temp(0, frame_ty), "__state", i32_ty);
    IrInstruction eq = with_result(instr(IrOp::Eq, loc), 3, bool_ty);
    eq.operands = {temp(2, i32_ty), const_int(1, i32_ty)};
    insts.push_back(eq);
    insts.push_back(branch_to(temp(3, bool_ty), 10, 1, loc));
    entry.blocks.push_back(block(0, insts));
  }
  {
    // bb1：__state==0 -> 段 0（bb2），否则返回（bb15）。
    std::vector<IrInstruction> insts;
    load_local(insts, 4, 0, frame_ty);
    load_field(insts, 5, temp(4, frame_ty), "__state", i32_ty);
    IrInstruction eq = with_result(instr(IrOp::Eq, loc), 6, bool_ty);
    eq.operands = {temp(5, i32_ty), const_int(0, i32_ty)};
    insts.push_back(eq);
    insts.push_back(branch_to(temp(6, bool_ty), 2, 15, loc));
    entry.blocks.push_back(block(1, insts));
  }
  {
    // bb2：段 0——问候初值、登记依赖、取消/失败快查。
    std::vector<IrInstruction> insts;
    native_call(insts, 7, "td_string_from_utf8", text_ty, {i32_ty},
                {const_int(0, i32_ty)});
    store_local(insts, 2, temp(7, text_ty));
    store_local(insts, 3, const_null(task_text_ty));
    load_local(insts, 8, 3, task_text_ty);
    load_local(insts, 9, 0, frame_ty);
    load_field(insts, 10, temp(9, frame_ty), "__task", ptr_ty);
    native_call(insts, 11, "td_task_await_register", text_ty,
                {task_text_ty, ptr_ty}, {temp(8, task_text_ty), temp(10, ptr_ty)});
    load_local(insts, 12, 0, frame_ty);
    load_field(insts, 13, temp(12, frame_ty), "__cancelled", bool_ty);
    insts.push_back(branch_to(temp(13, bool_ty), 3, 4, loc));
    entry.blocks.push_back(block(2, insts));
  }
  entry.blocks.push_back(block(3, {instr(IrOp::Return, loc)}));
  {
    // bb4：失败快查（__err_code != 0 -> 返回 bb5，否则 bb6）。
    std::vector<IrInstruction> insts;
    load_local(insts, 14, 0, frame_ty);
    load_field(insts, 15, temp(14, frame_ty), "__err_code", i32_ty);
    IrInstruction ne = with_result(instr(IrOp::Ne, loc), 16, bool_ty);
    ne.operands = {temp(15, i32_ty), const_int(0, i32_ty)};
    insts.push_back(ne);
    insts.push_back(branch_to(temp(16, bool_ty), 5, 6, loc));
    entry.blocks.push_back(block(4, insts));
  }
  entry.blocks.push_back(block(5, {instr(IrOp::Return, loc)}));
  {
    // bb6：快速路径（td_task_is_done -> bb7 快 / bb8 慢）。
    std::vector<IrInstruction> insts;
    native_call(insts, 17, "td_task_is_done", bool_ty, {task_text_ty},
                {temp(8, task_text_ty)});
    insts.push_back(branch_to(temp(17, bool_ty), 7, 8, loc));
    entry.blocks.push_back(block(6, insts));
  }
  {
    // bb7：快速路径——存值续行（bb9）。
    std::vector<IrInstruction> insts;
    store_local(insts, 4, temp(11, text_ty));
    insts.push_back(jump_to(9, loc));
    entry.blocks.push_back(block(7, insts));
  }
  {
    // bb8：慢速路径——存被等任务 + 已提升局部、置段号、Suspend。
    std::vector<IrInstruction> insts;
    load_local(insts, 18, 0, frame_ty);
    load_local(insts, 19, 1, window_ty);
    store_field(insts, temp(18, frame_ty), "__live_本对象",
                temp(19, window_ty));
    load_local(insts, 20, 2, text_ty);
    store_field(insts, temp(18, frame_ty), "__live_问候",
                temp(20, text_ty));
    store_field(insts, temp(18, frame_ty), "__await_task_0",
                temp(8, task_text_ty));
    store_field(insts, temp(18, frame_ty), "__state",
                const_int(1, i32_ty));
    IrInstruction susp = instr(IrOp::Suspend, loc);
    susp.operands = {temp(8, task_text_ty), const_int(1, i32_ty)};
    insts.push_back(susp);
    entry.blocks.push_back(block(8, insts));
  }
  {
    // bb9：续行——输出问候、标记完成、返回。
    std::vector<IrInstruction> insts;
    load_local(insts, 21, 2, text_ty);
    IrInstruction print = instr(IrOp::CallBuiltin, loc);
    print.symbol = "td_print";
    print.signature = sig(void_ty, {text_ty});
    print.has_signature = true;
    print.operands = {temp(21, text_ty)};
    insts.push_back(print);
    load_local(insts, 22, 0, frame_ty);
    load_field(insts, 23, temp(22, frame_ty), "__task", ptr_ty);
    native_call_void(insts, "td_task_complete", {ptr_ty},
                     {temp(23, ptr_ty)});
    insts.push_back(instr(IrOp::Return, loc));
    entry.blocks.push_back(block(9, insts));
  }
  {
    // bb10：恢复块——取消快查（-> bb13 返回，否则 bb11）。
    std::vector<IrInstruction> insts;
    load_local(insts, 24, 0, frame_ty);
    load_field(insts, 25, temp(24, frame_ty), "__cancelled", bool_ty);
    insts.push_back(branch_to(temp(25, bool_ty), 13, 11, loc));
    entry.blocks.push_back(block(10, insts));
  }
  {
    // bb11：恢复块——失败快查（-> bb12 返回，否则 bb14）。
    std::vector<IrInstruction> insts;
    load_local(insts, 26, 0, frame_ty);
    load_field(insts, 27, temp(26, frame_ty), "__err_code", i32_ty);
    IrInstruction ne = with_result(instr(IrOp::Ne, loc), 28, bool_ty);
    ne.operands = {temp(27, i32_ty), const_int(0, i32_ty)};
    insts.push_back(ne);
    insts.push_back(branch_to(temp(28, bool_ty), 12, 14, loc));
    entry.blocks.push_back(block(11, insts));
  }
  entry.blocks.push_back(block(12, {instr(IrOp::Return, loc)}));
  entry.blocks.push_back(block(13, {instr(IrOp::Return, loc)}));
  {
    // bb14：恢复块——还原已提升局部、重登记取值、续行（bb9）。
    std::vector<IrInstruction> insts;
    load_local(insts, 29, 0, frame_ty);
    load_field(insts, 30, temp(29, frame_ty), "__live_本对象", window_ty);
    store_local(insts, 1, temp(30, window_ty));
    load_field(insts, 31, temp(29, frame_ty), "__live_问候", text_ty);
    store_local(insts, 2, temp(31, text_ty));
    load_field(insts, 32, temp(29, frame_ty), "__await_task_0",
               task_text_ty);
    load_field(insts, 33, temp(29, frame_ty), "__task", ptr_ty);
    native_call(insts, 34, "td_task_await_register", text_ty,
                {task_text_ty, ptr_ty},
                {temp(32, task_text_ty), temp(33, ptr_ty)});
    store_local(insts, 4, temp(34, text_ty));
    insts.push_back(jump_to(9, loc));
    entry.blocks.push_back(block(14, insts));
  }
  entry.blocks.push_back(block(15, {instr(IrOp::Return, loc)}));
  mod.functions.push_back(entry);

  // 热启动调用方：Alloc 帧 + td_task_new + 参数进帧 + 同步 Call 入口
  // 函数，返回任务对象。
  IrFunction caller;
  caller.qualified_name = kCoroCaller;
  caller.class_name = kWindow;
  caller.signature = sig(task_text_ty, {}, true, window_ty);
  caller.params = {IrParam{"本对象", window_ty, 0}};
  caller.range = loc;
  {
    std::vector<IrInstruction> insts = entry_stores(caller);
    IrInstruction alloc = with_result(instr(IrOp::Alloc, loc), 0, frame_ty);
    alloc.class_name = kCoroFrame;
    insts.push_back(alloc);
    native_call(insts, 1, "td_task_new", task_text_ty, {frame_ty, ptr_ty},
                {temp(0, frame_ty), global_ref(kCoroEntry)});
    load_local(insts, 2, 0, window_ty);
    store_field(insts, temp(0, frame_ty), "__live_本对象",
                temp(2, window_ty));
    IrInstruction call = instr(IrOp::Call, loc);
    call.symbol = kCoroEntry;
    call.signature = sig(void_ty, {frame_ty});
    call.has_signature = true;
    call.operands = {temp(0, frame_ty)};
    insts.push_back(call);
    IrInstruction ret = instr(IrOp::Return, loc);
    ret.operands = {temp(1, task_text_ty)};
    insts.push_back(ret);
    caller.blocks = {block(0, insts)};
  }
  mod.functions.push_back(caller);

  // 浮点登记调用方（D-53）：td_task_await_register_f32 返回 单精度。
  // 空任务占位（仅断言调用/返回路径，不执行）。
  IrFunction float_fn;
  float_fn.qualified_name = kCoroFloat;
  float_fn.class_name = kWindow;
  float_fn.signature = sig(ty(IrTypeKind::F32), {}, true, window_ty);
  float_fn.params = {IrParam{"本对象", window_ty, 0}};
  float_fn.range = loc;
  {
    std::vector<IrInstruction> insts = entry_stores(float_fn);
    native_call(insts, 0, "td_task_await_register_f32",
                ty(IrTypeKind::F32), {ptr_ty, ptr_ty},
                {const_null(ptr_ty), const_null(ptr_ty)});
    IrInstruction ret = instr(IrOp::Return, loc);
    ret.operands = {temp(0, ty(IrTypeKind::F32))};
    insts.push_back(ret);
    float_fn.blocks = {block(0, insts)};
  }
  mod.functions.push_back(float_fn);

  auto method = [&](const std::string& name, IrSignature signature,
                    uint32_t slot) {
    IrMethodInfo info;
    info.name = name;
    info.signature = signature;
    info.signature.name = name;
    info.signature.qualified_name = std::string(kWindow) + "." + name;
    info.vtable_slot = slot;
    return info;
  };
  mod.classes[0].methods.push_back(
      // D-52：异步方法的虚表项保持源码签名（() -> 空，实例方法），
      // 不取入口函数的 (帧) -> 空签名。
      method("取标题", sig(void_ty, {}, true, window_ty), 6));
  mod.classes[0].methods.push_back(
      method("启动取标题", sig(task_text_ty, {}, true, window_ty), 7));
  mod.classes[0].methods.push_back(
      method("取浮点", sig(ty(IrTypeKind::F32), {}, true, window_ty), 8));
  return mod;
}

void test_coro_suspend_emit(const std::string& out_dir) {
  IrModule mod = make_coro_module();
  Diagnostics diags;
  AArch64Backend backend(mod, nullptr, diags);
  ObjectFile obj = backend.emit_object();
  // TD-N-201 已拆除：含 Suspend 的程序可进后端，不再止于“暂不支持”。
  CHECK(!diags.has_errors());
  CHECK(!obj.bytes.empty());
  ElfFile elf;
  CHECK(elf.parse(obj.bytes));
  std::vector<ElfSymbolInfo> syms = read_symbols(elf);

  // 入口函数符号存在且为全局函数。
  const std::string entry_sym = mangle_name(kCoroEntry);
  bool found_entry = false;
  for (const ElfSymbolInfo& s : syms) {
    if (s.name == entry_sym) {
      found_entry = true;
      CHECK(s.bind == 1);  // STB_GLOBAL
      CHECK(s.type == 2);  // STT_FUNC
      CHECK(s.shndx != 0);
    }
  }
  CHECK(found_entry);

  const ElfSectionInfo* entry_text = elf.find(".text." + entry_sym);
  CHECK(entry_text != nullptr);
  if (entry_text != nullptr) {
    std::vector<ElfReloc> relocs =
        read_relocs(elf, ".rela" + entry_text->name);
    bool saw_register = false, saw_done = false, saw_complete = false,
         saw_str = false;
    for (const ElfReloc& r : relocs) {
      if (r.type == 283 /* R_AARCH64_CALL26 */ && r.sym < syms.size()) {
        if (syms[r.sym].name == "td_task_await_register") {
          saw_register = true;
        }
        if (syms[r.sym].name == "td_task_is_done") saw_done = true;
        if (syms[r.sym].name == "td_task_complete") saw_complete = true;
        if (syms[r.sym].name == "td_string_from_utf8") saw_str = true;
      }
    }
    CHECK(saw_register);
    CHECK(saw_done);
    CHECK(saw_complete);
    CHECK(saw_str);
    // 帧字段偏移与 IR 布局一致（D-58 顺序）：__state@8 的读写、
    // __await_task_0@72 的读写；Suspend 展开为 ret（入口函数共 7 处
    // 返回：6 处 Return + 1 处 Suspend）。
    std::vector<uint32_t> words = section_words(elf, *entry_text);
    CHECK(has_mem_imm(words, 0xB9800000, 2));  // ldrsw __state, [x, #8]
    CHECK(has_mem_imm(words, 0xB9000000, 2));  // str __state, [x, #8]
    CHECK(has_mem_imm(words, 0xF9400000, 9));  // ldr __await_task_0, [x, #72]
    CHECK(has_mem_imm(words, 0xF9000000, 9));  // str __await_task_0, [x, #72]
    size_t rets = 0;
    for (uint32_t w : words) {
      if (w == 0xD65F03C0) ++rets;  // ret
    }
    CHECK(rets == 7);
  }

  // 帧类虚表存在（Alloc 往帧首写虚表指针，段须存在）。
  CHECK(elf.find(".data.rel.ro." + mangle_name(kCoroFrame) + ".vtable") !=
        nullptr);

  // 热启动调用方：CALL26 到 td_task_new 与入口函数；Alloc 的帧大小 80。
  const ElfSectionInfo* caller_text =
      elf.find(".text." + mangle_name(kCoroCaller));
  CHECK(caller_text != nullptr);
  if (caller_text != nullptr) {
    std::vector<ElfReloc> relocs =
        read_relocs(elf, ".rela" + caller_text->name);
    bool saw_new = false, saw_entry = false;
    for (const ElfReloc& r : relocs) {
      if (r.type == 283 /* R_AARCH64_CALL26 */ && r.sym < syms.size()) {
        if (syms[r.sym].name == "td_task_new") saw_new = true;
        if (syms[r.sym].name == entry_sym) saw_entry = true;
      }
    }
    CHECK(saw_new);
    CHECK(saw_entry);
    std::vector<uint32_t> words = section_words(elf, *caller_text);
    bool saw_alloc_size = false;
    for (uint32_t w : words) {
      if (w == 0xD2800A00) saw_alloc_size = true;  // movz x0, #80
    }
    CHECK(saw_alloc_size);
  }

  // 浮点登记调用（D-53）：td_task_await_register_f32 的 CALL26。
  const ElfSectionInfo* float_text =
      elf.find(".text." + mangle_name(kCoroFloat));
  CHECK(float_text != nullptr);
  if (float_text != nullptr) {
    std::vector<ElfReloc> relocs =
        read_relocs(elf, ".rela" + float_text->name);
    bool saw_f32 = false;
    for (const ElfReloc& r : relocs) {
      if (r.type == 283 /* R_AARCH64_CALL26 */ && r.sym < syms.size() &&
          syms[r.sym].name == "td_task_await_register_f32") {
        saw_f32 = true;
      }
    }
    CHECK(saw_f32);
  }

  // 写 coro.o：供外部反汇编抽查与 .so 链接检查（run_tests.py 外）。
  if (!out_dir.empty()) {
    write_file(out_dir + "/coro.o", obj.bytes);
  }
}

int main(int argc, char** argv) {
  const std::string out_dir = argc > 1 ? argv[1] : "";
  test_calling_convention();
  test_frame_layout();
  test_regalloc();
  test_encoders();
  test_const_int_large();
  test_shift_emit();  // 第 4 阶段 Q_rsqrt：移位 isel
  test_bitcast_emit();  // 第 4 阶段 Q_rsqrt：Bitcast FMOV
  test_check_cast_materialize_first();  // 第 3 段 W11
  test_call_binding_td_n_201();  // 第 3 段 W11：P5
  test_entry_found(out_dir);
  test_vtable_lifecycle_override_null_slot();  // D-INT-58
  test_entry_fallback_name();
  test_entry_missing();
  test_elf_structure();
  test_dex_backend();
  test_jni();
  test_jni_null_mid(out_dir);
  test_dint90_code_call_fail_log();  // D-INT-90
  test_dint91_code_call_exception_log();  // D-INT-91
  test_dint60_jni_cache_single_bss();  // D-INT-60
  test_stage2_native_wiring();
  test_activity_carrier_entry();  // D-INT-80: Activity 载体 JNI 入口
  test_permission_builtin_emit();
  test_js_trampoline_emit();
  test_coro_suspend_emit(out_dir);  // 第 4 阶段 C5
  std::cout << "backend-aarch64: " << g_pass << " passed, " << g_fail
            << " failed\n";
  return g_fail == 0 ? 0 : 1;
}
