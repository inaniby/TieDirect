// 回调载体类模板（设计 §2.2）：两个类、五个方法、字段 mNativeHandle。
#include "backend-dex/carrier_templates.h"

#include <algorithm>
#include <cstring>  // D-INT-97：float 位模式（memcpy）
#include <map>
#include <set>
#include <unordered_set>

#include "backend-dex/dex_debug.h"
#include "backend-dex/synth_classes.h"
#include "binding/resource_pool.h"  // W8：R 类锚点判定用 ResourcePool
#include "common/utf8.h"

namespace tiedirect {
namespace {

// ---- Dalvik opcode 表（本文件独立拼写，对照 Dalvik 字节码规范） ----
// D-INT-30 教训：发射器与校验器不得共用同一张 opcode 表；此处是
// 第三份独立拼写（模板建码用）。三份表各自对照规范写，测试断言每种
// 返回形态的精确 opcode 字节（0x0e/0x0f/0x10/0x11）。
// 注意：0x0e 是 return-void，0x11 才是 return-object——第 0 段探针
// 文档（MIN-DEX.md §1）曾把 return-object 误写作 0x0e，W0 真机
// VerifyError 已证实那是错的；此处三份表均以规范为准。
constexpr uint16_t kOpReturnVoid = 0x0e;
constexpr uint16_t kOpReturn = 0x0f;
constexpr uint16_t kOpReturnWide = 0x10;
constexpr uint16_t kOpReturnObject = 0x11;
constexpr uint16_t kOpMove = 0x01;             // move (12x)
constexpr uint16_t kOpMoveWide = 0x04;         // move-wide (12x)
constexpr uint16_t kOpMoveObject = 0x07;       // move-object (12x)
constexpr uint16_t kOpMoveResult = 0x0a;       // move-result (11x)
constexpr uint16_t kOpMoveResultWide = 0x0b;   // move-result-wide (11x)
constexpr uint16_t kOpMoveResultObject = 0x0c;
constexpr uint16_t kOpConst4 = 0x12;           // const/4 (11n)，D-INT-95
constexpr uint16_t kOpConst16 = 0x13;          // const/16 (21s)，D-INT-95
constexpr uint16_t kOpConstHigh16 = 0x15;      // const/high16 (21h)，D-INT-95
constexpr uint16_t kOpNewInstance = 0x22;      // new-instance (22c)，D-INT-95
constexpr uint16_t kOpIput = 0x59;             // iput (22c)，D-INT-95
constexpr uint16_t kOpIputWide = 0x5a;         // iput-wide (22c)
constexpr uint16_t kOpInvokeStaticRange = 0x77;  // invoke-static/range (3rc)
constexpr uint16_t kOpIgetWide = 0x53;       // iget-wide，格式 22c
constexpr uint16_t kOpInvokeVirtual = 0x6e;  // 格式 35c
constexpr uint16_t kOpInvokeSuper = 0x6f;    // 格式 35c
constexpr uint16_t kOpInvokeDirect = 0x70;   // 格式 35c
constexpr uint16_t kOpInvokeStatic = 0x71;   // 格式 35c
constexpr uint16_t kOpInvokeInterface = 0x72;  // 格式 35c（S4-DBG：
// SurfaceHolder 是接口，addCallback/getSurface 须用 invoke-interface）
constexpr uint16_t kOpCheckCast = 0x1f;  // check-cast (21c)，S4-DBG：
// getDecorView() 返回 View，addView 须先 cast 到 ViewGroup
constexpr uint16_t kOpIfNez = 0x39;          // if-nez (21t)，D-INT-80
// D-INT-97：debug 缎带/面板合成方法新增 opcode（值对照 Dalvik 字节码
// 规范，并与 dex_verify.cpp / ir_to_dalvik.cpp 两份表交叉核对一致）。
constexpr uint16_t kOpConst = 0x14;          // const (31i)
constexpr uint16_t kOpConstWide16 = 0x16;    // const-wide/16 (21s)
constexpr uint16_t kOpCmpLong = 0x31;        // cmp-long (23x)
constexpr uint16_t kOpIget = 0x52;           // iget (22c)
constexpr uint16_t kOpIgetObject = 0x54;     // iget-object (22c)
constexpr uint16_t kOpIputObject = 0x5b;     // iput-object (22c)
constexpr uint16_t kOpNegFloat = 0x7f;       // neg-float (12x)
constexpr uint16_t kOpIntToFloat = 0x82;     // int-to-float (12x)
constexpr uint16_t kOpLongToInt = 0x84;      // long-to-int (12x)
constexpr uint16_t kOpIntToLong = 0x81;      // int-to-long (12x)，第 4 阶段 C13
constexpr uint16_t kOpFloatToInt = 0x87;     // float-to-int (12x)
constexpr uint16_t kOpAddInt = 0x90;         // add-int (23x)
constexpr uint16_t kOpSubInt = 0x91;         // sub-int (23x)
constexpr uint16_t kOpMulInt = 0x92;         // mul-int (23x)
constexpr uint16_t kOpSubLong = 0x9c;        // sub-long (23x)
constexpr uint16_t kOpAddFloat = 0xa6;       // add-float (23x)
constexpr uint16_t kOpMulFloat = 0xa8;       // mul-float (23x)
constexpr uint16_t kOpIfEq = 0x32;           // if-eq (22t)
constexpr uint16_t kOpIfGe = 0x35;           // if-ge (22t)
constexpr uint16_t kOpIfGez = 0x3b;          // if-gez (21t)
constexpr uint16_t kOpIfGtz = 0x3c;          // if-gtz (21t)，S4-SF-1
constexpr uint16_t kOpIfLtz = 0x3a;          // if-ltz (21t)
constexpr uint16_t kOpIfEqz = 0x38;          // if-eqz (21t)
constexpr uint16_t kOpOrInt = 0x96;          // or-int (23x)
constexpr uint16_t kOpGoto16 = 0x29;         // goto/16 (20t)，D-INT-97
// S4-SF-1：系统字体轮新增（取值以 dex_emit.cpp/dex_verify.cpp 两表为
// 准，与 ir_to_dalvik.cpp 交叉核对；aput-object 是 0x4d，不是 0x4b）。
constexpr uint16_t kOpMoveFrom16 = 0x02;        // move/from16 (22x)
constexpr uint16_t kOpMoveObjectFrom16 = 0x08;  // move-object/from16 (22x)
constexpr uint16_t kOpNewArray = 0x23;          // new-array (22c)
constexpr uint16_t kOpCmplFloat = 0x2d;         // cmpl-float (23x)
constexpr uint16_t kOpIfLez = 0x3d;             // if-lez (21t)
constexpr uint16_t kOpAputObject = 0x4d;        // aput-object (23x)
constexpr uint16_t kOpIgetBoolean = 0x55;       // iget-boolean (22c)
constexpr uint16_t kOpIputBoolean = 0x5c;       // iput-boolean (22c)
constexpr uint16_t kOpSgetObject = 0x62;        // sget-object (21c)
constexpr uint16_t kOpInvokeVirtualRange = 0x74;  // invoke-virtual/range (3rc)
constexpr uint16_t kOpXorInt = 0x97;            // xor-int (23x)
constexpr uint16_t kOpSubFloat = 0xa7;          // sub-float (23x)

constexpr uint32_t kAccPublic = 0x1;
constexpr uint32_t kAccPrivate = 0x2;
constexpr uint32_t kAccStatic = 0x8;
constexpr uint32_t kAccNative = 0x100;
constexpr uint32_t kAccConstructor = 0x10000;

constexpr const char* kActivitySuper = "android/app/NativeActivity";
constexpr const char* kActivityCarrierSuper = "android/app/Activity";  // D-INT-80
constexpr const char* kActivityResultSuper = "android/app/Activity";
constexpr const char* kReceiverSuper = "android/content/BroadcastReceiver";
constexpr const char* kIntentClass = "android/content/Intent";
constexpr uint16_t kOpConstString = 0x1a;  // const-string (21c)，D-INT-80

// 第 4 阶段 C13：任务事件号（与 src/runtime/td_runtime.h 的 TD_EVENT_*
// 一一对应；载体只转发事件号，不理解任务语义——数值须与运行时一致，
// 改一处须同步另一处；运行时单测按事件号断言分发行为）。
constexpr int kTaskEventPermissionResult = 2;  // TD_EVENT_PERMISSION_RESULT
constexpr int kTaskEventTtsReady = 14;         // TD_EVENT_TTS_READY
constexpr int kTaskEventTtsStart = 15;         // TD_EVENT_TTS_START
constexpr int kTaskEventTtsDone = 16;          // TD_EVENT_TTS_DONE
constexpr int kTaskEventTtsError = 17;         // TD_EVENT_TTS_ERROR
// 任务事件通用转发的 JNI 签名（handle J，event_no I，arg J；见 D-73）。
constexpr const char* kTaskEventNativeName = "nativeOnTaskEvent";
constexpr const char* kTaskEventNativeDescriptor = "(JIJ)V";

// 35c 格式（invoke-*）：3 个码元。对照 Dalvik 字节码规范：
//   unit0 = opcode | (G << 8) | (A << 12)，A = 参数寄存器数（0–5，
//   bits 12–15），G = 第 5 个参数寄存器（bits 8–11）；unit1 = 方法
//   引用索引；unit2 = C | D<<4 | E<<8 | F<<12（第 1–4 个参数寄存器）。
// D-INT-38：此处曾把 A 与 G 写反（A << 8 | G << 12），A 永远是 0，
// 参数个数被写进了 G，真机报 invalid arg count (0) in invoke-*。
uint16_t invoke_unit0(uint16_t opcode, int arg_count, int reg_g) {
  return static_cast<uint16_t>(opcode | (reg_g << 8) | (arg_count << 12));
}
uint16_t invoke_unit2(int c, int d, int e, int f) {
  return static_cast<uint16_t>(c | (d << 4) | (e << 8) | (f << 12));
}
// 12x 格式（move/move-wide/move-object）：1 个码元。
//   unit0 = opcode | (A << 8) | (B << 12)，A = 目标寄存器，B = 源寄存器。
uint16_t move12x(uint16_t opcode, int reg_a, int reg_b) {
  return static_cast<uint16_t>(opcode | (reg_a << 8) | (reg_b << 12));
}
// 3rc 格式（invoke-*/range）：3 个码元。
//   unit0 = opcode | (A << 8)，A = 参数寄存器数；unit1 = 方法引用索引；
//   unit2 = 首寄存器（参数须连续）。
uint16_t invoke_range_unit0(uint16_t opcode, int arg_count) {
  return static_cast<uint16_t>(opcode | (arg_count << 8));
}
//   unit0 = opcode | (A << 8) | (B << 12)，A = 目标寄存器，B = 对象寄存器。
uint16_t field22c_unit0(uint16_t opcode, int reg_a, int reg_b) {
  return static_cast<uint16_t>(opcode | (reg_a << 8) | (reg_b << 12));
}
// 11x 格式（move-result-* / return）：1 个码元，opcode | (A << 8)。
uint16_t reg11x(uint16_t opcode, int reg_a) {
  return static_cast<uint16_t>(opcode | (reg_a << 8));
}
// 21t 格式（if-eqz/if-nez，D-INT-80）：2 个码元，unit0 = opcode |
// (A << 8)，A = 寄存器；unit1 = 有符号 16 位偏移，相对分支指令自身
// 地址（offset = target - branch_pc，与 ir_to_dalvik 的约定一致）。
uint16_t branch21t_unit0(uint16_t opcode, int reg_a) {
  return static_cast<uint16_t>(opcode | (reg_a << 8));
}
// 11n 格式（const/4，D-INT-95）：1 个码元，unit0 = opcode | (A << 8) |
// (B << 12)，B 为 4 位有符号字面量（-8..7，负数取二进制补码低 4 位，
// 如 -2 = 0xE）。
uint16_t const4_unit0(int reg_a, int literal) {
  return static_cast<uint16_t>(kOpConst4 | (reg_a << 8) |
                               ((literal & 0xF) << 12));
}
// 21s 格式（const/16，D-INT-95）：2 个码元，unit0 = opcode | (A << 8)，
// unit1 = 16 位有符号字面量。
uint16_t const16_unit0(int reg_a) {
  return static_cast<uint16_t>(kOpConst16 | (reg_a << 8));
}
// 21h 格式（const/high16，D-INT-95）：2 个码元，unit0 = opcode |
// (A << 8)，unit1 = 32 位值的最高 16 位（低 16 位为 0；如 16.0f =
// 0x41800000 → 0x4180，0xFFFF0000 → 0xFFFF）。
uint16_t const_high16_unit0(int reg_a) {
  return static_cast<uint16_t>(kOpConstHigh16 | (reg_a << 8));
}
// 31i 格式（const，D-INT-97）：3 个码元，unit0 = opcode | (A << 8)，
// unit1 = 32 位值的低 16 位，unit2 = 高 16 位（全 32 位字面量，如
// 0xFF34269B 缎带色，const/high16 写不出低 16 位非零的值）。
uint16_t const_unit0(int reg_a) {
  return static_cast<uint16_t>(kOpConst | (reg_a << 8));
}
// 21s 格式（const-wide/16，D-INT-97）：2 个码元，unit0 = opcode |
// (A << 8)，unit1 = 16 位有符号字面量（宽寄存器对 A/A+1）。
uint16_t const_wide16_unit0(int reg_a) {
  return static_cast<uint16_t>(kOpConstWide16 | (reg_a << 8));
}
// 23x 格式（binop，D-INT-97）：2 个码元，unit0 = opcode | (AA << 8)，
// unit1 = BB | (CC << 8)。AA = dest，BB = lhs，CC = rhs；三者均为
// 8 位字段，无需 4 位 legalize。宽操作数须为偶对齐的寄存器对。
void emit23x(std::vector<uint16_t>& code, uint16_t op, int dest, int lhs,
             int rhs) {
  code.push_back(static_cast<uint16_t>(op | (dest << 8)));
  code.push_back(static_cast<uint16_t>(lhs | (rhs << 8)));
}
// 22t 格式（if-eq/if-ge 等双寄存器分支，D-INT-97）：2 个码元，
// unit0 = opcode | (A << 8) | (B << 12)，unit1 = 有符号 16 位偏移，
// 相对分支指令自身地址（offset = target - branch_pc，与 21t 一致）。
uint16_t branch22t_unit0(uint16_t opcode, int reg_a, int reg_b) {
  return static_cast<uint16_t>(opcode | (reg_a << 8) | (reg_b << 12));
}

// ---- 描述符解析 ----
// 解析单个类型描述符（s[pos..]），成功时 out 为完整描述符、pos 移到
// 下一个描述符起点。dims 统计数组维数（>255 即非法）。
bool parse_one_type(const std::string& s, size_t& pos, std::string& out,
                    bool allow_void) {
  size_t start = pos;
  int dims = 0;
  while (pos < s.size() && s[pos] == '[') {
    ++pos;
    ++dims;
    if (dims > 255) return false;
  }
  if (pos >= s.size()) return false;
  char c = s[pos];
  if (c == 'L') {
    size_t semi = s.find(';', pos);
    if (semi == std::string::npos) return false;
    pos = semi + 1;
  } else if (c == 'V' || c == 'Z' || c == 'B' || c == 'S' || c == 'C' ||
             c == 'I' || c == 'J' || c == 'F' || c == 'D') {
    if (c == 'V' && (dims > 0 || !allow_void)) return false;
    ++pos;
  } else {
    return false;
  }
  out = s.substr(start, pos - start);
  return true;
}

bool parse_method_descriptor(const std::string& d,
                             std::vector<std::string>& params, std::string& ret) {
  params.clear();
  if (d.empty() || d[0] != '(') return false;
  size_t pos = 1;
  while (pos < d.size() && d[pos] != ')') {
    std::string t;
    if (!parse_one_type(d, pos, t, /*allow_void=*/false)) return false;
    params.push_back(t);
    if (params.size() > 255) return false;
  }
  if (pos >= d.size() || d[pos] != ')') return false;
  ++pos;
  if (!parse_one_type(d, pos, ret, /*allow_void=*/true)) return false;
  return pos == d.size();
}

// shorty 字符：引用/数组坍缩为 'L'，其余取首字符。
char shorty_char(const std::string& type) {
  char c = type.empty() ? '?' : type[0];
  return (c == 'L' || c == '[') ? 'L' : c;
}

std::string make_shorty(const std::string& ret,
                        const std::vector<std::string>& params) {
  std::string s;
  s.push_back(shorty_char(ret));
  for (const std::string& p : params) s.push_back(shorty_char(p));
  return s;
}

// UTF-16 码元序列（字符串排序键）：按码点解码，> U+FFFF 编为代理对。
bool utf16_key(const std::string& s, std::vector<uint16_t>& key) {
  key.clear();
  size_t pos = 0;
  while (pos < s.size()) {
    char32_t cp = 0;
    size_t len = 0;
    if (!decode_utf8(s, pos, cp, len)) return false;
    pos += len;
    if (cp < 0x10000) {
      key.push_back(static_cast<uint16_t>(cp));
    } else {
      cp -= 0x10000;
      key.push_back(static_cast<uint16_t>(0xD800 + (cp >> 10)));
      key.push_back(static_cast<uint16_t>(0xDC00 + (cp & 0x3FF)));
    }
  }
  return true;
}

std::string class_descriptor(const std::string& binary_name) {
  return "L" + binary_name + ";";
}

std::string binary_to_package_prefix(const std::string& package_name) {
  std::string out = package_name;
  for (char& c : out) {
    if (c == '.') c = '/';
  }
  return out;
}

// 事件名 → 处理函数源码位置（行号与文件路径）。找不到返回 line 0。
struct HandlerLoc {
  uint32_t line = 0;
  std::string file;
  bool found = false;
};
HandlerLoc find_handler_loc(const IrModule& ir, const std::string& event_name) {
  HandlerLoc loc;
  for (const IrClass& cls : ir.classes) {
    for (const IrEventInfo& e : cls.events) {
      if (e.name != event_name || e.handler_name.empty()) continue;
      for (const IrFunction& fn : ir.functions) {
        if (fn.qualified_name != e.handler_name) continue;
        loc.line = fn.range.begin.line;
        uint32_t fid = fn.range.begin.file;
        if (fid < ir.files.size()) loc.file = ir.files[fid];
        loc.found = true;
        return loc;
      }
    }
  }
  return loc;
}

CarrierMethod make_native(const std::string& name, const std::string& desc) {
  CarrierMethod m;
  m.name = name;
  m.descriptor = desc;
  m.access_flags = kAccPublic | kAccStatic | kAccNative;  // 0x109
  m.debug_line = 0;  // native 方法无 code、无 debug_info
  return m;
}

// D-INT-63：super.<init> 引用走 fixup（分包后按子表重回填）。
// 此处只写占位 0，索引由 patch_carrier_refs 按给定表解析；
// 直接写全表索引会在 multidex 子 dex 里指错方法（V12 自验项 49）。
CarrierMethod make_init(const std::string& super_desc) {
  CarrierMethod m;
  m.name = "<init>";
  m.descriptor = "()V";
  m.access_flags = kAccPublic | kAccConstructor;  // 0x10001
  m.registers_size = 1;
  m.ins_size = 1;
  m.outs_size = 1;
  m.debug_line = 1;  // 模板自带行（设计 §2.7）
  // invoke-direct {v0}, super.<init>()V；return-void。
  m.code = {invoke_unit0(kOpInvokeDirect, 1, 0), 0x0000, 0x0000,
            kOpReturnVoid};
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 1,
                                     super_desc, "<init>", "()V", ""});
  return m;
}

// ---- 第 3 段 W5：固定形态转发方法体（设计 §4.2） ----
// 寄存器布局：v0-v1 = mNativeHandle（J）；任务转发寄存器 v2..v2+2
// （仅 task_forward 时）；ins（this + 入参，宽类型占 2 格）顶到末尾，
// ins_base = registers_size - ins_size。体：[invoke-super {this,
// 入参}] → iget-wide v0, v(ins_base) → invoke-static native
// {handle, 入参} → [move-result] → return。
// native 入参寄存器数 > 5 时 35c 装不下：super 与 iget-wide 之后
// this 已死，把入参前移覆盖已死的槽位（按入参顺序前移，目标恒
// 小于源，move 之间不互相覆盖），再发 invoke-static/range {v0..}。
// 返回形态按描述符的返回类型首字符定（V→return-void；J/D→
// move-result-wide + return-wide；L/[→move-result-object +
// return-object；其余→move-result + return）。move-result 复用
// ins_base（this 已死；宽返回占 ins_base-ins_base+1，首个入参同
// 样已死）。
// 寄存器布局（D-INT-101）：v0-v1 handle（J）；任务转发寄存器
// v2..v2+2（仅 task_forward 时）；ins（this + 入参）顶到末尾，
// ins_base = registers_size - ins_size。
// D-INT-63：三个引用（super 方法、mNativeHandle 字段、native 方法）
// 全走 fixup（分包后按子表重回填），此处只写占位 0。直接写全表索引
// 会在 multidex 子 dex 里指错方法/字段（V12 自验项 49 的同类问题）。
// fixup 的 code_offset 在 push 占位前按 code.size() 取。
CarrierMethod build_forward_method(const std::string& carrier_desc,
                                   const std::string& super_desc,
                                   const CarrierMethod& spec) {
  CarrierMethod m = spec;
  std::vector<std::string> params;
  std::string ret;
  if (!parse_method_descriptor(m.descriptor, params, ret)) {
    m.code.clear();  // 描述符非法由 build_ref_tables 的 TD-D-105 兜底
    return m;
  }
  auto width_of = [](const std::string& type) {
    return (type == "J" || type == "D") ? 2 : 1;
  };
  int ins = 1;  // this
  for (const std::string& p : params) ins += width_of(p);
  int native_regs = 2;  // handle (J)
  for (const std::string& p : params) native_regs += width_of(p);
  // 第 4 阶段 C13：任务事件通用转发（nativeOnTaskEvent(handle,
  // event_no, arg)，5 个参数寄存器）另占 3 个寄存器（事件号 1 +
  // arg J 2 个）；outs_size 至少 5。
  // D-INT-101：DEX 规则——ins 寄存器恒为寄存器文件末尾的 ins_size
  // 个，ins 基址 = registers_size - ins_size。任务转发的 3 个寄存
  // 器须排在 ins 之前（v2..v2+2），ins 顶到末尾。C13 原先把 3 个寄
  // 存器追加在 ins 之后（首个空闲寄存器 2+ins），寄存器数涨了、this/
  // 入参引用却仍按 v2 写死——this 实际已移到 v(registers-ins)，v2
  // 成了未定义局部，ART 在首条 iget-wide 即拒载整类（与 D-INT-81
  // 的 dispatch this 放错同款；真机 VerifyError [0x0]）。
  const bool task_forward = m.task_event_no != 0;
  const int task_extra = task_forward ? 3 : 0;
  const int ins_base = 2 + task_extra;  // == registers_size - ins
  const int task_extra_base = 2;        // 任务转发寄存器首址（v2..）
  m.registers_size =
      static_cast<uint16_t>(2 + task_extra + ins);
  m.ins_size = static_cast<uint16_t>(ins);
  m.outs_size = static_cast<uint16_t>(std::max(
      std::max(m.calls_super ? ins : 0, native_regs),
      task_forward ? 5 : 0));
  std::vector<uint16_t> code;
  // [invoke-super {v(ins_base), ...}]：只限 void 回调（boolean 回调的
  // super 返回 false 即默认行为，由 native 的返回值决定，不调 super）。
  if (m.calls_super) {
    std::vector<int> regs;
    for (int i = 0; i < ins; ++i) regs.push_back(ins_base + i);
    code.push_back(invoke_unit0(kOpInvokeSuper, ins, regs.size() > 4
                                                       ? regs[4]
                                                       : 0));
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method,
                                       static_cast<uint32_t>(code.size()),
                                       super_desc, m.name, m.descriptor,
                                       ""});
    code.push_back(0);
    code.push_back(invoke_unit2(regs.size() > 0 ? regs[0] : 0,
                                regs.size() > 1 ? regs[1] : 0,
                                regs.size() > 2 ? regs[2] : 0,
                                regs.size() > 3 ? regs[3] : 0));
  }
  // iget-wide v0, v(ins_base) (mNativeHandle；this 在 ins 基址)。
  code.push_back(field22c_unit0(kOpIgetWide, 0, ins_base));
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Field,
                                     static_cast<uint32_t>(code.size()),
                                     carrier_desc, "mNativeHandle", "J",
                                     ""});
  code.push_back(0);
  // native 入参寄存器表：v0,v1（handle）+ 入参（原位，ins 基址起）。
  std::vector<int> arg_regs;
  arg_regs.push_back(0);
  arg_regs.push_back(1);
  {
    int r = ins_base + 1;
    for (const std::string& p : params) {
      arg_regs.push_back(r);
      if (width_of(p) == 2) arg_regs.push_back(r + 1);
      r += width_of(p);
    }
  }
  if (native_regs <= 5) {
    // 35c：A = 参数寄存器数，G = 第 5 个寄存器。
    int g = arg_regs.size() > 4 ? arg_regs[4] : 0;
    code.push_back(invoke_unit0(kOpInvokeStatic, native_regs, g));
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method,
                                       static_cast<uint32_t>(code.size()),
                                       carrier_desc,
                                       m.forward_native_name,
                                       m.forward_native_descriptor, ""});
    code.push_back(0);
    code.push_back(invoke_unit2(arg_regs.size() > 0 ? arg_regs[0] : 0,
                                arg_regs.size() > 1 ? arg_regs[1] : 0,
                                arg_regs.size() > 2 ? arg_regs[2] : 0,
                                arg_regs.size() > 3 ? arg_regs[3] : 0));
  } else {
    // /range：入参前移（目标 = 源 - (ins_base - 1)），参数连续排进
    // v2..（handle 占 v0-v1）。前移须在 iget-wide 之后（this 已
    // 死）；按入参顺序前移，目标恒小于源，move 之间不互相覆盖。
    // 无任务转发时 ins_base = 2，前移一格（与旧码一致）。
    int r = ins_base + 1;
    for (const std::string& p : params) {
      int w = width_of(p);
      uint16_t op = (p[0] == 'L' || p[0] == '[') ? kOpMoveObject
                    : (w == 2 ? kOpMoveWide : kOpMove);
      code.push_back(move12x(op, r - (ins_base - 1), r));
      r += w;
    }
    code.push_back(invoke_range_unit0(kOpInvokeStaticRange, native_regs));
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method,
                                       static_cast<uint32_t>(code.size()),
                                       carrier_desc,
                                       m.forward_native_name,
                                       m.forward_native_descriptor, ""});
    code.push_back(0);
    code.push_back(0);  // 首寄存器 v0
  }
  // [move-result]（void 除外；move-result 必须紧跟 invoke，通用
  // 转发在它之后）+ [通用任务事件转发] + return。
  char ret_first = ret.empty() ? '?' : ret[0];
  if (ret_first == 'J' || ret_first == 'D') {
    code.push_back(reg11x(kOpMoveResultWide, ins_base));
  } else if (ret_first == 'L' || ret_first == '[') {
    code.push_back(reg11x(kOpMoveResultObject, ins_base));
  } else if (ret_first != 'V') {
    code.push_back(reg11x(kOpMoveResult, ins_base));
  }
  if (task_forward) {
    // 第 4 阶段 C13：既有转发之后多调 nativeOnTaskEvent(handle,
    // event_no, arg)：const/16 vE, event_no；const-wide/16 vE+1, 0
    // （arg 恒 0，见 D-73）；invoke-static {v0,v1,vE,vE+1,vE+2}。
    // v0-v1 的 handle 在既有转发后仍有效（iget-wide 的结果未被改写）；
    // vE = task_extra_base = 2（handle 之后、ins 之前，见上）。
    code.push_back(const16_unit0(task_extra_base));
    code.push_back(static_cast<uint16_t>(m.task_event_no));
    code.push_back(const_wide16_unit0(task_extra_base + 1));
    code.push_back(0);
    code.push_back(
        invoke_unit0(kOpInvokeStatic, 5, task_extra_base + 2));
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method,
                                       static_cast<uint32_t>(code.size()),
                                       carrier_desc, kTaskEventNativeName,
                                       kTaskEventNativeDescriptor, ""});
    code.push_back(0);
    code.push_back(invoke_unit2(0, 1, task_extra_base,
                                task_extra_base + 1));
  }
  if (ret_first == 'V') {
    code.push_back(kOpReturnVoid);
  } else if (ret_first == 'J' || ret_first == 'D') {
    code.push_back(reg11x(kOpReturnWide, ins_base));
  } else if (ret_first == 'L' || ret_first == '[') {
    code.push_back(reg11x(kOpReturnObject, ins_base));
  } else {
    code.push_back(reg11x(kOpReturn, ins_base));
  }
  m.code = code;
  return m;
}

// JS 接口类的 <init>(J)V（第 3 段 W5，设计 §4.3）：invoke-direct
// super.<init>()V 后把 handle 存进 mNativeHandle；实例由运行时持
// 全局引用（见 td_runtime.c 的 td_js_interface_hold）。
// D-INT-63：super.<init> 与 mNativeHandle 引用走 fixup（分包后按
// 子表重回填），此处只写占位 0。直接写全表索引会在 multidex 子 dex
// 里指错方法/字段（V12 自验项 49 的同类问题）。
CarrierMethod make_js_init(const std::string& super_desc,
                           const std::string& carrier_desc) {
  CarrierMethod m;
  m.name = "<init>";
  m.descriptor = "(J)V";
  m.access_flags = kAccPublic | kAccConstructor;  // 0x10001
  m.registers_size = 3;  // v0=this，v1-v2=handle (J)
  m.ins_size = 3;
  m.outs_size = 1;
  m.debug_line = 1;  // 模板自带行（设计 §2.7）
  // invoke-direct {v0}, super.<init>()V；iput-wide v1, v0,
  // mNativeHandle；return-void。
  m.code = {invoke_unit0(kOpInvokeDirect, 1, 0), 0x0000, 0x0000,
            field22c_unit0(kOpIputWide, 1, 0), 0x0000, kOpReturnVoid};
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 1,
                                     super_desc, "<init>", "()V", ""});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Field, 4,
                                     carrier_desc, "mNativeHandle", "J",
                                     ""});
  return m;
}

// 模板方法定义（第 3 段 W5，设计 §4.2）：模板表是数据（加类只加表
// 行）。event_name 为 W6 的事件名（§7.1），debug_line 取该事件处理
// 函数的行（无处理函数时为模板自带行 1）。
struct TemplateMethodDef {
  const char* name;
  const char* descriptor;
  const char* native_name;
  const char* native_descriptor;
  bool calls_super;
  const char* event_name;  // "" = 无对应事件
  // 第 4 阶段 C13：任务事件通用转发（见上 kTaskEvent*）：非 0 时此
  // 回调在既有转发之外另调 nativeOnTaskEvent(handle, event_no, 0)；
  // 0 表示不转发。
  int task_event_no = 0;
};
struct TemplateClassDef {
  const char* simple_name;
  const char* super_name;
  const char* interface_name;  // "" = 无实现接口
  const TemplateMethodDef* methods;
  size_t method_count;
};

const TemplateMethodDef kWebViewClientMethods[] = {
    {"onPageFinished", "(Landroid/webkit/WebView;Ljava/lang/String;)V",
     "nativeOnPageFinished", "(JLandroid/webkit/WebView;Ljava/lang/String;)V",
     true, "网页加载完毕"},
    {"onReceivedError",
     "(Landroid/webkit/WebView;ILjava/lang/String;Ljava/lang/String;)V",
     "nativeOnReceivedError",
     "(JLandroid/webkit/WebView;ILjava/lang/String;Ljava/lang/String;)V",
     true, "网页加载失败"},
    {"shouldOverrideUrlLoading",
     "(Landroid/webkit/WebView;Ljava/lang/String;)Z",
     "nativeShouldOverrideUrlLoading",
     "(JLandroid/webkit/WebView;Ljava/lang/String;)Z", false, ""},
};
const TemplateMethodDef kWebChromeClientMethods[] = {
    {"onProgressChanged", "(Landroid/webkit/WebView;I)V",
     "nativeOnProgressChanged", "(JLandroid/webkit/WebView;I)V", true,
     "网页加载进度"},
    {"onJsAlert",
     "(Landroid/webkit/WebView;Ljava/lang/String;Ljava/lang/String;"
     "Landroid/webkit/JsResult;)Z",
     "nativeOnJsAlert",
     "(JLandroid/webkit/WebView;Ljava/lang/String;Ljava/lang/String;"
     "Landroid/webkit/JsResult;)Z",
     false, "网页脚本弹窗"},
    {"onJsConfirm",
     "(Landroid/webkit/WebView;Ljava/lang/String;Ljava/lang/String;"
     "Landroid/webkit/JsResult;)Z",
     "nativeOnJsConfirm",
     "(JLandroid/webkit/WebView;Ljava/lang/String;Ljava/lang/String;"
     "Landroid/webkit/JsResult;)Z",
     false, "网页脚本弹窗"},
};
const TemplateMethodDef kTtsInitListenerMethods[] = {
    {"onInit", "(I)V", "nativeOnTtsInit", "(JI)V", false, "语音合成就绪",
     kTaskEventTtsReady},
};
const TemplateMethodDef kTtsProgressListenerMethods[] = {
    {"onStart", "(Ljava/lang/String;)V", "nativeOnTtsStart",
     "(JLjava/lang/String;)V", false, "语音朗读开始", kTaskEventTtsStart},
    {"onDone", "(Ljava/lang/String;)V", "nativeOnTtsDone",
     "(JLjava/lang/String;)V", false, "语音朗读完成", kTaskEventTtsDone},
    {"onError", "(Ljava/lang/String;)V", "nativeOnTtsError",
     "(JLjava/lang/String;)V", false, "语音朗读失败", kTaskEventTtsError},
    // D-INT-104：话语被停止（onStop，API 26+ 具体方法，非抽象——
    // 父类有空实现，覆写只转发 native，不调 super；无对应用户事件
    // （事件名 ""），不做任务事件通用转发（task_event_no 0）。
    // Android 对已开始播放后被停止/冲掉（QUEUE_FLUSH）的话语只发
    // onStop、不发 onDone——无此覆写时该话语的任务永挂起、登记条目
    // 永泄漏，见 DEVIATIONS.md D-77。
    {"onStop", "(Ljava/lang/String;Z)V", "nativeOnTtsStop",
     "(JLjava/lang/String;Z)V", false, "", 0},
};
const TemplateMethodDef kOverlayListenerMethods[] = {
    {"onTouch", "(Landroid/view/View;Landroid/view/MotionEvent;)Z",
     "nativeOnOverlayTouch", "(JLandroid/view/View;Landroid/view/MotionEvent;)Z",
     false, "悬浮窗触摸"},
};

const TemplateClassDef kTemplateClasses[] = {
    {"TieDirectWebViewClient", "android/webkit/WebViewClient", "",
     kWebViewClientMethods,
     sizeof(kWebViewClientMethods) / sizeof(kWebViewClientMethods[0])},
    {"TieDirectWebChromeClient", "android/webkit/WebChromeClient", "",
     kWebChromeClientMethods,
     sizeof(kWebChromeClientMethods) / sizeof(kWebChromeClientMethods[0])},
    {"TieDirectTtsInitListener", "java/lang/Object",
     "android/speech/tts/TextToSpeech$OnInitListener",
     kTtsInitListenerMethods,
     sizeof(kTtsInitListenerMethods) / sizeof(kTtsInitListenerMethods[0])},
    {"TieDirectTtsProgressListener",
     "android/speech/tts/UtteranceProgressListener", "",
     kTtsProgressListenerMethods,
     sizeof(kTtsProgressListenerMethods) /
         sizeof(kTtsProgressListenerMethods[0])},
    {"TieDirectOverlayListener", "java/lang/Object",
     "android/view/View$OnTouchListener", kOverlayListenerMethods,
     sizeof(kOverlayListenerMethods) / sizeof(kOverlayListenerMethods[0])},
};

// JS 接口注解类型（第 3 段 W5，设计 §4.3）。
const char* kJsInterfaceAnnotation = "Landroid/webkit/JavascriptInterface;";

}  // namespace

// ---- DexRefTables ----

// 第 3 段 W7：哈希索引。键用 '\0' 连接各分量（描述符/类名/方法名
// 均不含 '\0'，故无歧义）。proto 键 = 返回类型 + '\0' + 各参数
// （各以 '\0' 分隔）；描述符→proto 索引另行缓存（比较器高频调用）。
void DexRefTables::ensure_index() const {
  // 向量在 build_ref_tables 排序中途会被逐个赋值：首次查找发生在
  // types 排序时（此时 types/protos/methods/fields 仍为空），若只
  // 建一次索引，后续赋值会让索引过期（空表）。故按各向量规模校验：
  // 任一规模与建表时不同即全量重建。规模相等即内容一致——向量只
  // 在 build 内被整体赋值，且首次建表时未赋值的向量规模为 0、赋
  // 值后 >0（空表不可能出现在已赋值的向量里：类型/方法表恒非空，
  // 字段/proto 表为空时其索引本就是空的，正确）。
  if (index_built_ && string_index_.size() == strings.size() &&
      type_index_.size() == types.size() &&
      proto_index_.size() == protos.size() &&
      method_index_.size() == methods.size() &&
      field_index_.size() == fields.size())
    return;
  string_index_.clear();
  type_index_.clear();
  proto_index_.clear();
  method_index_.clear();
  field_index_.clear();
  proto_desc_index_.clear();
  for (size_t i = 0; i < strings.size(); ++i)
    string_index_.emplace(strings[i], static_cast<int>(i));
  for (size_t i = 0; i < types.size(); ++i)
    type_index_.emplace(types[i], static_cast<int>(i));
  for (size_t i = 0; i < protos.size(); ++i) {
    std::string key = protos[i].return_type;
    key.push_back('\0');
    for (const std::string& p : protos[i].params) {
      key += p;
      key.push_back('\0');
    }
    proto_index_.emplace(std::move(key), static_cast<int>(i));
  }
  for (size_t i = 0; i < methods.size(); ++i) {
    std::string key = methods[i].class_desc;
    key.push_back('\0');
    key += methods[i].name;
    key.push_back('\0');
    key += methods[i].proto;
    method_index_.emplace(std::move(key), static_cast<int>(i));
  }
  for (size_t i = 0; i < fields.size(); ++i) {
    std::string key = fields[i].class_desc;
    key.push_back('\0');
    key += fields[i].name;
    key.push_back('\0');
    key += fields[i].type;
    field_index_.emplace(std::move(key), static_cast<int>(i));
  }
  index_built_ = true;
}

int DexRefTables::string_index(const std::string& s) const {
  ensure_index();
  auto it = string_index_.find(s);
  return it == string_index_.end() ? -1 : it->second;
}
int DexRefTables::type_index(const std::string& t) const {
  ensure_index();
  auto it = type_index_.find(t);
  return it == type_index_.end() ? -1 : it->second;
}
int DexRefTables::proto_index(const std::string& return_type,
                              const std::vector<std::string>& params) const {
  ensure_index();
  std::string key = return_type;
  key.push_back('\0');
  for (const std::string& p : params) {
    key += p;
    key.push_back('\0');
  }
  auto it = proto_index_.find(key);
  return it == proto_index_.end() ? -1 : it->second;
}
int DexRefTables::proto_index_for_descriptor(const std::string& descriptor) const {
  ensure_index();
  auto it = proto_desc_index_.find(descriptor);
  if (it != proto_desc_index_.end()) return it->second;
  std::vector<std::string> params;
  std::string ret;
  if (!parse_method_descriptor(descriptor, params, ret)) {
    proto_desc_index_.emplace(descriptor, -1);
    return -1;
  }
  int idx = proto_index(ret, params);
  proto_desc_index_.emplace(descriptor, idx);
  return idx;
}
int DexRefTables::method_index(const std::string& class_desc,
                               const std::string& name,
                               const std::string& proto) const {
  ensure_index();
  std::string key = class_desc;
  key.push_back('\0');
  key += name;
  key.push_back('\0');
  key += proto;
  auto it = method_index_.find(key);
  return it == method_index_.end() ? -1 : it->second;
}
int DexRefTables::field_index(const std::string& class_desc,
                              const std::string& name,
                              const std::string& type) const {
  ensure_index();
  std::string key = class_desc;
  key.push_back('\0');
  key += name;
  key.push_back('\0');
  key += type;
  auto it = field_index_.find(key);
  return it == field_index_.end() ? -1 : it->second;
}

// 回填编译器产物（功能方法、生命周期覆写、$code 方法、<init>、模板
// 方法）的引用索引（第 3 段 W4；D-INT-63：<init> 与模板方法亦走
// fixup，不再跳过——直接写全表索引会在 multidex 子 dex 里指错）。
// <init> 体由 fill_synthetic_methods / make_init / make_js_init 手写，
// 其 fixup 的 code_offset 须指向引用所在的码元（见各 fill 处）。
bool patch_carrier_refs(CarrierSet& skeleton, const DexRefTables& tables,
                        Diagnostics& diags) {
  for (CarrierClass& cls : skeleton.classes) {
    for (CarrierMethod& m : cls.methods) {
      if (m.ref_fixups.empty()) continue;
      CompiledMethod compiled;
      compiled.code = m.code;
      compiled.ref_fixups = m.ref_fixups;
      SourceRange range;
      range.begin.line = m.debug_line;
      range.end.line = m.debug_line;
      if (!patch_compiled_refs(compiled, tables, diags, range)) return false;
      m.code = compiled.code;
    }
  }
  return true;
}

DexRefTables build_ref_tables(const CarrierSet& carriers, Diagnostics& diags) {
  DexRefTables tables;
  std::set<std::string> string_set;
  std::set<std::string> type_set;
  std::map<std::pair<std::string, std::vector<std::string>>, DexRefTables::Proto>
      proto_map;

  auto add_type = [&](const std::string& t) { type_set.insert(t); };
  auto add_string = [&](const std::string& s) { string_set.insert(s); };

  // 收集全部方法/字段引用（含隐含引用）与类型。
  // 第 3 段 W7：去重走哈希集（旧实现每次线性扫描全部已有引用，
  // 65k 规模下约 21 亿次比较）。键与 DexRefTables::ensure_index
  // 的键同一形态（'\0' 连接），排序结果不变。
  std::vector<DexRefTables::MethodRef> all_methods;
  std::vector<DexRefTables::FieldRef> all_fields;
  std::unordered_set<std::string> method_seen;
  std::unordered_set<std::string> field_seen;
  auto add_method = [&](const std::string& cls, const std::string& name,
                        const std::string& proto) {
    std::string dedup_key = cls;
    dedup_key.push_back('\0');
    dedup_key += name;
    dedup_key.push_back('\0');
    dedup_key += proto;
    if (!method_seen.insert(dedup_key).second) return;
    DexRefTables::MethodRef r{cls, name, proto};
    all_methods.push_back(r);
    std::vector<std::string> params;
    std::string ret;
    if (!parse_method_descriptor(proto, params, ret)) {
      diags.error("TD-D-105", "方法描述符非法：" + cls + "." + name + proto,
                  SourceRange{});
      return;
    }
    add_type(cls);
    add_string(name);
    add_type(ret);
    for (const std::string& p : params) add_type(p);
    auto key = std::make_pair(ret, params);
    if (proto_map.find(key) == proto_map.end()) {
      DexRefTables::Proto pr;
      pr.return_type = ret;
      pr.params = params;
      pr.shorty = make_shorty(ret, params);
      proto_map[key] = pr;
      add_string(pr.shorty);
    }
  };
  auto add_field = [&](const std::string& cls, const std::string& name,
                       const std::string& type) {
    std::string dedup_key = cls;
    dedup_key.push_back('\0');
    dedup_key += name;
    dedup_key.push_back('\0');
    dedup_key += type;
    if (!field_seen.insert(dedup_key).second) return;
    DexRefTables::FieldRef r{cls, name, type};
    all_fields.push_back(r);
    add_type(cls);
    add_string(name);
    add_type(type);
  };

  for (const CarrierClass& cls : carriers.classes) {
    std::string desc = class_descriptor(cls.binary_name);
    std::string super_desc = class_descriptor(cls.super_name);
    add_type(desc);
    add_type(super_desc);
    add_string(desc);
    add_string(super_desc);
    for (const std::string& iface : cls.interfaces) {
      add_type(class_descriptor(iface));
      add_string(class_descriptor(iface));
    }
    for (const CarrierField& f : cls.fields) {
      if (f.type.empty()) {
        diags.error("TD-D-107", "类型描述符非法：字段 " + cls.binary_name + "." +
                                    f.name + " 类型为空",
                    SourceRange{});
        continue;
      }
      add_field(desc, f.name, f.type);
    }
    for (const CarrierMethod& m : cls.methods) {
      add_method(desc, m.name, m.descriptor);
      // 方法上的运行期注解类型须进类型表（第 3 段 W5，E-1）。
      for (const CarrierAnnotation& a : m.annotations) {
        if (!a.type_desc.empty()) add_type(a.type_desc);
      }
      // try 的 catch 类型须进类型表（第 3 段 W2）。
      for (const DexTryItem& t : m.tries)
        for (const DexTryHandler& h : t.handlers)
          if (!h.type_desc.empty()) add_type(h.type_desc);
      // IR→Dalvik 编译器（第 3 段 W4）的引用占位：方法体内尚未回
      // 填的引用须进表，否则 patch_compiled_refs 找不到索引。
      for (const DexRefFixup& f : m.ref_fixups) {
        switch (f.kind) {
          case DexRefFixup::Kind::Method:
            add_method(f.class_desc, f.name, f.proto);
            break;
          case DexRefFixup::Kind::Field:
            add_field(f.class_desc, f.name, f.proto);
            break;
          case DexRefFixup::Kind::Type: add_type(f.value); break;
          case DexRefFixup::Kind::String: add_string(f.value); break;
        }
      }
    }
    // 隐含引用（模板代码用，见头文件注释）。
    for (const CarrierMethod& m : cls.methods) {
      if (m.name == "<init>") {
        // 合成类 <init> 的父类构造描述符由 attach 记在 ref_fixups
        // 里（带参时非 "()V"）；已从 fixup 收集，跳过默认 "()V"。
        bool has_super_fixup = false;
        for (const DexRefFixup& f : m.ref_fixups)
          if (f.kind == DexRefFixup::Kind::Method && f.name == "<init>")
            has_super_fixup = true;
        if (!has_super_fixup) add_method(super_desc, "<init>", "()V");
      } else if (m.name == "onRequestPermissionsResult") {
        add_method(super_desc, m.name, m.descriptor);
      } else if (m.name == "onActivityResult") {
        add_method(class_descriptor(kActivityResultSuper), m.name, m.descriptor);
      } else if (m.name == "onReceive") {
        add_method(class_descriptor(kIntentClass), "getAction",
                   "()Ljava/lang/String;");
      }
      // 第 3 段 W5：转发方法体调 super 同名方法（calls_super）。
      if (m.calls_super && m.name != "<init>") {
        add_method(super_desc, m.name, m.descriptor);
      }
    }
  }
  if (diags.has_errors()) return DexRefTables{};

  // 字符串：按 UTF-16 码元排序。类型描述符本身也是字符串。
  for (const std::string& t : type_set) string_set.insert(t);
  std::vector<std::string> strings(string_set.begin(), string_set.end());
  {
    std::map<std::string, std::vector<uint16_t>> keys;
    for (const std::string& s : strings) {
      std::vector<uint16_t> k;
      if (!utf16_key(s, k)) {
        diags.error("TD-D-106", "字符串非法（UTF-8 解码失败）", SourceRange{});
        return DexRefTables{};
      }
      keys[s] = k;
    }
    std::sort(strings.begin(), strings.end(), [&](const std::string& a,
                                                  const std::string& b) {
      return keys[a] < keys[b];
    });
  }
  tables.strings = strings;

  // 类型：按字符串索引排序。
  std::vector<std::string> types(type_set.begin(), type_set.end());
  std::sort(types.begin(), types.end(), [&](const std::string& a,
                                           const std::string& b) {
    return tables.string_index(a) < tables.string_index(b);
  });
  tables.types = types;

  // proto：先按返回类型、再按参数表字典序（均按类型索引比较）。
  std::vector<DexRefTables::Proto> protos;
  for (const auto& kv : proto_map) protos.push_back(kv.second);
  std::sort(protos.begin(), protos.end(),
            [&](const DexRefTables::Proto& a, const DexRefTables::Proto& b) {
              int ra = tables.type_index(a.return_type);
              int rb = tables.type_index(b.return_type);
              if (ra != rb) return ra < rb;
              size_t n = std::min(a.params.size(), b.params.size());
              for (size_t i = 0; i < n; ++i) {
                int pa = tables.type_index(a.params[i]);
                int pb = tables.type_index(b.params[i]);
                if (pa != pb) return pa < pb;
              }
              return a.params.size() < b.params.size();
            });
  tables.protos = protos;

  // 方法：按（定义类、方法名、proto）排序。
  std::sort(all_methods.begin(), all_methods.end(),
            [&](const DexRefTables::MethodRef& a,
                const DexRefTables::MethodRef& b) {
              int ca = tables.type_index(a.class_desc);
              int cb = tables.type_index(b.class_desc);
              if (ca != cb) return ca < cb;
              int na = tables.string_index(a.name);
              int nb = tables.string_index(b.name);
              if (na != nb) return na < nb;
              return tables.proto_index_for_descriptor(a.proto) <
                     tables.proto_index_for_descriptor(b.proto);
            });
  tables.methods = all_methods;

  // 字段：按（定义类、字段名、类型）排序。
  std::sort(all_fields.begin(), all_fields.end(),
            [&](const DexRefTables::FieldRef& a, const DexRefTables::FieldRef& b) {
              int ca = tables.type_index(a.class_desc);
              int cb = tables.type_index(b.class_desc);
              if (ca != cb) return ca < cb;
              int na = tables.string_index(a.name);
              int nb = tables.string_index(b.name);
              if (na != nb) return na < nb;
              return tables.type_index(a.type) < tables.type_index(b.type);
            });
  tables.fields = all_fields;
  return tables;
}

// ---- 载体类构造 ----

namespace {

// 寄存器布局（设计 §2.2.2/§2.2.3；ins 含 this 在末尾寄存器）：
//   onRequestPermissionsResult / onActivityResult：
//     v0-v1 = mNativeHandle (J)，p0=this=v2，p1=v3，p2=v4，p3=v5；
//     registers=6，ins=4，outs=5。
//   onReceive：
//     v0-v1 = handle (J)，v2 = action，p0=this=v3，p1=v4，p2=v5；
//     registers=6，ins=3，outs=3。
// D-INT-63：三个引用（super 方法、mNativeHandle 字段、native 方法）
// 全走 fixup（分包后按子表重回填），此处只写占位 0。码元布局固定：
// super 引用在 code[1]、字段引用在 code[4]、native 引用在 code[6]
// （code[7] 是 invoke-static 的 unit2，不是引用——数错一位会把
// unit2 覆写掉，D-INT-63 回归时即因此错）。
// 第 4 阶段 C13：通用任务事件转发引用在 code[11]（见下）。
CarrierMethod build_perm_method(const std::string& activity_desc,
                                const std::string& super_desc,
                                const std::string& native_desc,
                                uint32_t debug_line) {
  CarrierMethod m;
  m.name = "onRequestPermissionsResult";
  m.descriptor = "(I[Ljava/lang/String;[I)V";
  m.access_flags = kAccPublic;
  m.registers_size = 6;
  m.ins_size = 4;
  m.outs_size = 5;
  m.debug_line = debug_line;
  // invoke-super {v2,v3,v4,v5}；iget-wide v0, v2；invoke-static
  // {v0,v1,v3,v4,v5}；return-void。
  // 第 4 阶段 C13：在既有转发之后多调 nativeOnTaskEvent(handle,
  // event_no, arg)：int-to-long v4, v3（requestCode 作登记句柄；
  // v4/v5 的权限名数组与授权结果数组在既有转发后已死）→ const/4
  // v2, 2（事件号 TD_EVENT_PERMISSION_RESULT；this 已死）→
  // invoke-static {v0,v1,v2,v4,v5}；return-void。顺序：既有转发先
  // （事件触发 + 任务分发）、通用转发后（见 D-73）。registers_size
  // 与 outs_size 不变（通用调用同样 5 个参数寄存器；int-to-long 的
  // 目的寄存器 v4-v5 与 const/4 的 v2 均为已死槽位）。
  m.code = {invoke_unit0(kOpInvokeSuper, 4, 0), 0x0000,
            invoke_unit2(2, 3, 4, 5),
            field22c_unit0(kOpIgetWide, 0, 2), 0x0000,
            // D-INT-38：F=v4（String[]）、G=v5（int[]），须与描述符
            // "(JI[Ljava/lang/String;[I)V" 的顺序一致；此处曾写反。
            invoke_unit0(kOpInvokeStatic, 5, 5), 0x0000,
            invoke_unit2(0, 1, 3, 4),
            move12x(kOpIntToLong, 4, 3), const4_unit0(2, 2),
            invoke_unit0(kOpInvokeStatic, 5, 5), 0x0000,
            invoke_unit2(0, 1, 2, 4), kOpReturnVoid};
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 1,
                                     super_desc, m.name, m.descriptor,
                                     ""});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Field, 4,
                                     activity_desc, "mNativeHandle", "J",
                                     ""});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 6,
                                     native_desc, "nativeOnPermissionResult",
                                     "(JI[Ljava/lang/String;[I)V", ""});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 11,
                                     native_desc, kTaskEventNativeName,
                                     kTaskEventNativeDescriptor, ""});
  return m;
}

// D-INT-63：三个引用全走 fixup（布局同 build_perm_method）。
CarrierMethod build_activity_result_method(
    const std::string& activity_desc, uint32_t debug_line) {
  CarrierMethod m;
  m.name = "onActivityResult";
  m.descriptor = "(IILandroid/content/Intent;)V";
  m.access_flags = kAccPublic;
  m.registers_size = 6;
  m.ins_size = 4;
  m.outs_size = 5;
  m.debug_line = debug_line;
  std::string super_desc = class_descriptor(kActivityResultSuper);
  m.code = {invoke_unit0(kOpInvokeSuper, 4, 0), 0x0000,
            invoke_unit2(2, 3, 4, 5),
            field22c_unit0(kOpIgetWide, 0, 2), 0x0000,
            // D-INT-38：F=v4（int）、G=v5（Intent），须与描述符
            // "(JIILandroid/content/Intent;)V" 的顺序一致；此处曾写反。
            invoke_unit0(kOpInvokeStatic, 5, 5), 0x0000,
            invoke_unit2(0, 1, 3, 4), kOpReturnVoid};
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 1,
                                     super_desc, m.name, m.descriptor,
                                     ""});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Field, 4,
                                     activity_desc, "mNativeHandle", "J",
                                     ""});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 6,
                                     activity_desc, "nativeOnActivityResult",
                                     "(JIILandroid/content/Intent;)V", ""});
  return m;
}

// D-INT-63：三个引用全走 fixup。布局固定：字段引用在 code[1]、
// getAction 引用在 code[3]、native 引用在 code[7]（code[4] 是
// invoke-virtual 的 unit2、code[8] 是 invoke-static 的 unit2，
// 不是引用——数错一位会把 unit2 覆写掉）。
CarrierMethod build_on_receive_method(const std::string& receiver_desc,
                                      uint32_t debug_line) {
  CarrierMethod m;
  m.name = "onReceive";
  m.descriptor = "(Landroid/content/Context;Landroid/content/Intent;)V";
  m.access_flags = kAccPublic;
  m.registers_size = 6;
  m.ins_size = 3;
  m.outs_size = 4;  // 第 3 段 W6：invoke-static 4 参（+ Intent）
  m.debug_line = debug_line;
  // iget-wide v0, v3；invoke-virtual {v5} getAction；
  // move-result-object v2；invoke-static {v0,v1,v2,v5}；return-void。
  // 第 3 段 W6：nativeOnBroadcast 加第 4 参 Intent（Extras 入事件
  // 包末槽），v5 即 onReceive 的 Intent 入参；outs_size 3→4。
  // 注意：不调 super（BroadcastReceiver.onReceive 是抽象方法，设计 §2.2.3）。
  m.code = {field22c_unit0(kOpIgetWide, 0, 3), 0x0000,
            invoke_unit0(kOpInvokeVirtual, 1, 0), 0x0000, 0x0005,
            reg11x(kOpMoveResultObject, 2),
            invoke_unit0(kOpInvokeStatic, 4, 0), 0x0000,
            invoke_unit2(0, 1, 2, 5), kOpReturnVoid};
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Field, 1,
                                     receiver_desc, "mNativeHandle", "J",
                                     ""});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 3,
                                     class_descriptor(kIntentClass),
                                     "getAction", "()Ljava/lang/String;",
                                     ""});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 7,
                                     receiver_desc, "nativeOnBroadcast",
                                     "(JLjava/lang/String;Landroid/content/Intent;)V",
                                     ""});
  return m;
}

// ---- D-INT-95/97：debug 标识合成方法体 ----
// D-INT-95 的旧形态（普通红字 TextView "debug"）已由 D-INT-97 重做
// 为斜向红缎带 + 点按展开指标面板；D-INT-99 改走 Dialog 窗；S4-DBG
// 再改走两块小 SurfaceView（见下 build_debug_setup_surface 的注释）。
// setup 方法为 private——不是平台覆写，
// verify_carrier_platform 另有 D-INT-95 豁免（见该函数）；否则平台
// 核对会因 Activity 上无此方法而报 BND-134、整类被擦除。
// ---- D-INT-97：debug 缎带/面板合成方法的 Dalvik 发射辅助 ----
// 只把一条指令 + 对应 fixup 写进 CarrierMethod.code；寄存器分配由
// 调用方按固定布局管理（this 在最高位，低位为临时与持久引用）。
// fixup 位置恒为引用占位（0x0000）所在的码元下标（与 D-INT-95 旧体
// 的约定一致）：先推指令首码元，再以当前 code.size() 为占位下标记
// fixup，最后推 0x0000。分支占位由调用方在体完成事后按
// target - branch_pc 回填 16 位有符号偏移（branch_pc = 偏移码元
// 下标 - 1）。
struct DbgEmitter {
  CarrierMethod& m;
  std::vector<uint16_t>& code;
  explicit DbgEmitter(CarrierMethod& method) : m(method), code(method.code) {}

  void new_instance(int reg, const std::string& type) {
    code.push_back(field22c_unit0(kOpNewInstance, reg, 0));
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Type,
                                       static_cast<uint32_t>(code.size()),
                                       "", "", "", type});
    code.push_back(0x0000);
  }
  void const_string(int reg, const std::string& s) {
    code.push_back(reg11x(kOpConstString, reg));
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::String,
                                       static_cast<uint32_t>(code.size()),
                                       "", "", "", s});
    code.push_back(0x0000);
  }
  // int 字面量：[-8,7] 用 const/4，[-32768,32767] 用 const/16，
  // 其余用 const（31i，全 32 位）。D-INT-117：const/4 的目标寄存
  // 器是 11n 的 4 位位域（A<<8），≥16 的寄存器会被静默截断成低
  // 4 位，且高位会漏进字面量位域（脚注 idx_reg=24 曾被写成 v8、
  // 字面量 0 被改成 1，aput 下标读到 float v24，ART 在 0x297/
  // 0x29e 拒载）；故 reg≥16 时不用 const/4，改走 const/16（21s，
  // 寄存器 8 位位域，值域已覆盖 [-8,7]）。脚注已改用 idx_reg=8
  // （v8 在脚注处已死），本分支现为防后患：调用方再传 ≥16 的寄存
  // 器也不会静默产坏 DEX。
  void const_int(int reg, int32_t v) {
    if (v >= -8 && v <= 7 && reg < 16) {
      code.push_back(const4_unit0(reg, v));
    } else if (v >= -32768 && v <= 32767) {
      code.push_back(const16_unit0(reg));
      code.push_back(static_cast<uint16_t>(v & 0xFFFF));
    } else {
      code.push_back(const_unit0(reg));
      code.push_back(static_cast<uint16_t>(v & 0xFFFF));
      code.push_back(static_cast<uint16_t>((v >> 16) & 0xFFFF));
    }
  }
  // float 字面量：低 16 位为 0 用 const/high16，否则用 const（31i）。
  void const_float(int reg, float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    if ((bits & 0xFFFFu) == 0) {
      code.push_back(const_high16_unit0(reg));
      code.push_back(static_cast<uint16_t>((bits >> 16) & 0xFFFF));
    } else {
      code.push_back(const_unit0(reg));
      code.push_back(static_cast<uint16_t>(bits & 0xFFFF));
      code.push_back(static_cast<uint16_t>((bits >> 16) & 0xFFFF));
    }
  }
  void const_wide16(int reg, int16_t v) {
    code.push_back(const_wide16_unit0(reg));
    code.push_back(static_cast<uint16_t>(v));
  }
  // invoke-*（35c）：regs 为参数寄存器列表（含 this 在内，0–5 个）。
  // 5 个参数时第 5 个寄存器进 unit0 的 G 位（bits 8–11）。
  void invoke(uint16_t op, const std::string& cls, const std::string& name,
              const std::string& proto, std::vector<int> regs) {
    int n = static_cast<int>(regs.size());
    int g = (n == 5) ? regs[4] : 0;
    code.push_back(invoke_unit0(op, n, g));
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method,
                                       static_cast<uint32_t>(code.size()),
                                       cls, name, proto, ""});
    code.push_back(0x0000);
    int c = n > 0 ? regs[0] : 0;
    int d = n > 1 ? regs[1] : 0;
    int e = n > 2 ? regs[2] : 0;
    int f = n > 3 ? regs[3] : 0;
    code.push_back(invoke_unit2(c, d, e, f));
  }
  // invoke-*/range（3rc）：参数寄存器须连续，首寄存器 first_reg，
  // 个数 count（Canvas.drawRect 等 6 参调用的唯一合法形式——35c
  // 最多 5 个寄存器且须在 v0–v15 内）。S4-SF-1。
  void invoke_range(uint16_t op, const std::string& cls,
                    const std::string& name, const std::string& proto,
                    int first_reg, int count) {
    code.push_back(invoke_range_unit0(op, count));
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method,
                                       static_cast<uint32_t>(code.size()),
                                       cls, name, proto, ""});
    code.push_back(0x0000);
    code.push_back(static_cast<uint16_t>(first_reg & 0xFFFF));
  }
  // new-array（22c）：dst = new type[size_reg]。类型索引须是数组
  // 类型。dst 与 size_reg 可为同一寄存器（指令先读尺寸再写目标）。
  // S4-SF-1。
  void new_array(int dst, int size_reg, const std::string& type) {
    code.push_back(field22c_unit0(kOpNewArray, dst, size_reg));
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Type,
                                       static_cast<uint32_t>(code.size()),
                                       "", "", "", type});
    code.push_back(0x0000);
  }
  // aput-object（23x）：array_reg[index_reg] = value_reg。S4-SF-1。
  void aput_object(int value_reg, int array_reg, int index_reg) {
    emit23x(code, kOpAputObject, value_reg, array_reg, index_reg);
  }
  // sget-object（21c）：dst = cls.name（静态对象字段，如
  // Typeface.DEFAULT / TruncateAt.END）。S4-SF-1。
  void sget_object(int dst, const std::string& cls, const std::string& name,
                   const std::string& type) {
    code.push_back(static_cast<uint16_t>(kOpSgetObject | (dst << 8)));
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Field,
                                       static_cast<uint32_t>(code.size()),
                                       cls, name, type, ""});
    code.push_back(0x0000);
  }
  // move（12x，寄存器均 < 16）或 move/from16（22x，任一寄存器 ≥ 16）：
  // is_object 为真时用 move-object / move-object/from16。S4-SF-1。
  void move_reg(int dst, int src, bool is_object) {
    if (dst < 16 && src < 16) {
      code.push_back(move12x(is_object ? kOpMoveObject : kOpMove, dst, src));
    } else {
      uint16_t op = is_object ? kOpMoveObjectFrom16 : kOpMoveFrom16;
      code.push_back(static_cast<uint16_t>(op | (dst << 8)));
      code.push_back(static_cast<uint16_t>(src & 0xFFFF));
    }
  }
  // String.format：result = String.format(fmt, args…)，结果进
  // res_reg。args 为待装箱的 int 寄存器列表（逐项 Integer.valueOf
  // 装箱后 aput-object 进 Object[]）。临时寄存器由调用方指定
  // （fmt_reg、arr_reg、box_reg、idx_reg 均须与 args 中的寄存器不同，
  // 且四者互不相同；res_reg 可与 args 之一相同——读在写前）。
  // S4-SF-1。
  void format_string(const std::string& fmt, const std::vector<int>& args,
                     int fmt_reg, int arr_reg, int box_reg, int idx_reg,
                     int res_reg) {
    const_string(fmt_reg, fmt);
    const_int(arr_reg, static_cast<int>(args.size()));
    new_array(arr_reg, arr_reg, "[Ljava/lang/Object;");
    for (size_t i = 0; i < args.size(); ++i) {
      // D-INT-117：35c 的参数寄存器是 4 位位域，≥16 的寄存器会被
      // 静默截断成低 4 位——FRAME 卡的 valueOf({31}) 曾被发成 v15
      //（float 临时寄存器），ART 拒载；单参 valueOf 用 /range 形式
      //（首寄存器 16 位位域），与 35c 同为 3 码元，码元数不变。
      if (args[i] >= 16)
        invoke_range(kOpInvokeStaticRange, "Ljava/lang/Integer;",
                     "valueOf", "(I)Ljava/lang/Integer;", args[i], 1);
      else
        invoke(kOpInvokeStatic, "Ljava/lang/Integer;", "valueOf",
               "(I)Ljava/lang/Integer;", {args[i]});
      move_result(kOpMoveResultObject, box_reg);
      const_int(idx_reg, static_cast<int>(i));
      aput_object(box_reg, arr_reg, idx_reg);
    }
    invoke(kOpInvokeStatic, "Ljava/lang/String;", "format",
           "(Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/String;",
           {fmt_reg, arr_reg});
    move_result(kOpMoveResultObject, res_reg);
  }
  // 诊断行：result = String.format(fmt, args…)，再调
  // activity_desc.nativeOnDebugLog(String)。格式串与 tag 须与原
  // td_dbg_* 诊断行逐字一致（设计稿 §3.2）。S4-SF-1。
  void log_format(const std::string& fmt, const std::vector<int>& args,
                  const std::string& activity_desc, int fmt_reg, int arr_reg,
                  int box_reg, int idx_reg, int res_reg) {
    format_string(fmt, args, fmt_reg, arr_reg, box_reg, idx_reg, res_reg);
    invoke(kOpInvokeStatic, activity_desc, "nativeOnDebugLog",
           "(Ljava/lang/String;)V", {res_reg});
  }
  void field_get(uint16_t op, int dst, int obj, const std::string& cls,
                 const std::string& name, const std::string& type) {
    code.push_back(field22c_unit0(op, dst, obj));
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Field,
                                       static_cast<uint32_t>(code.size()),
                                       cls, name, type, ""});
    code.push_back(0x0000);
  }
  void field_put(uint16_t op, int src, int obj, const std::string& cls,
                 const std::string& name, const std::string& type) {
    code.push_back(field22c_unit0(op, src, obj));
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Field,
                                       static_cast<uint32_t>(code.size()),
                                       cls, name, type, ""});
    code.push_back(0x0000);
  }
  void move_result(uint16_t op, int reg) {
    code.push_back(reg11x(op, reg));
  }
  // check-cast (21c)：unit0 = opcode | (A << 8)，其后为类型引用占位。
  void check_cast(int reg, const std::string& type) {
    code.push_back(static_cast<uint16_t>(kOpCheckCast | (reg << 8)));
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Type,
                                       static_cast<uint32_t>(code.size()),
                                       "", "", "", type});
    code.push_back(0x0000);
  }
  void binop(uint16_t op, int dest, int lhs, int rhs) {
    emit23x(code, op, dest, lhs, rhs);
  }
  void convert(uint16_t op, int dst, int src) {
    code.push_back(move12x(op, dst, src));
  }
  // 21t 分支占位：返回偏移码元下标（调用方事后回填）。
  uint32_t branch21t(uint16_t op, int reg) {
    code.push_back(branch21t_unit0(op, reg));
    uint32_t off_idx = static_cast<uint32_t>(code.size());
    code.push_back(0x0000);
    return off_idx;
  }
  // 22t 分支占位：同上（双寄存器）。
  uint32_t branch22t(uint16_t op, int a, int b) {
    code.push_back(branch22t_unit0(op, a, b));
    uint32_t off_idx = static_cast<uint32_t>(code.size());
    code.push_back(0x0000);
    return off_idx;
  }
  // goto/16 占位：返回偏移码元下标（调用方事后回填；单出口方法用
  // 它跳到共享的 return，校验项 63 禁 return 之后仍有指令）。
  uint32_t goto16() {
    code.push_back(kOpGoto16);
    uint32_t off_idx = static_cast<uint32_t>(code.size());
    code.push_back(0x0000);
    return off_idx;
  }
  // 回填分支偏移：offset = target_pc - branch_pc，
  // branch_pc = 偏移码元下标 - 1（分支指令首码元）。
  void patch_branch(uint32_t off_idx, uint32_t target_pc) {
    uint32_t branch_pc = off_idx - 1;
    int32_t off = static_cast<int32_t>(target_pc) -
                  static_cast<int32_t>(branch_pc);
    code[off_idx] = static_cast<uint16_t>(off & 0xFFFF);
  }
};

// ---- S4-DBG-8：debug 缎带/面板改走两块小 SurfaceView（统一实现） ----
// S4-DBG-1–S4-DBG-3：缎带 SurfaceView 86×86dp + 面板 SurfaceView
// 288×208dp，加进 decor view（不是 content view——content view 是用户
// 体的地盘，演示可能换掉它；decor view 是窗口自身的根，缎带不随用户
// 内容换页而丢）；setZOrderOnTop(true) + PixelFormat.TRANSLUCENT（-3，
// 逐像素 alpha，透明处露出底下的窗口内容）；载体自身即
// SurfaceHolder.Callback（getHolder().addCallback(this)）。
// 对照 AsterUI/HuxerUI 的 DebugRibbon + DebugPanel（见
// ~/workspace/projects/AsterUI/tests/debug_overlay_test.ast）：缎带
// 104×16 dp、色 (155,38,52)（RGBA_8888 缓冲值 0xFF34269B，
// D-INT-114：旧 AARRGGBB 字面量 0xFF9B2634 在小端缓冲里 R/B 互换）、
// +45° 顺时针、白字 DEBUG 14sp（D-INT-114：11sp → 14sp）、
// 中心 (W-30dp, 30dp)；面板 288×208 dp、右下 16dp 边距、暗底
// #11161F、头（绿点 + TieDirect Performance + LIVE）+ 2×2 指标卡
// （FPS/FRAME/BLIT/CMDS）+ 脚注——几何与文字由 native 侧画进各自的
// surface（见 td_runtime.c 的 badge 节），DEX 侧只建 View、挂回调、
// 传 density 与窗口尺寸（nativeOnDebugSetup）与展开初态
// （nativeOnDebugIsExpanded）。缎带 SurfaceView 86×86dp，框子以
// (W-30dp, 30dp) 为中心（D-INT-115）：布局 TOP|RIGHT 得框
// [W-86, W]×[0, 86]，translation (+13dp, -13dp) 移到
// [W-73, W+13]×[-13, 73]；native 在框内正中 (43dp, 43dp) 画带子与
// 文字（见 td_dbg_draw_ribbon_pixels）。D-INT-114 的状态栏高 +
// 34.4dp 写法已废：它只移动整个框子，框内中心仍在 (34dp, 8dp)，
// 带顶与文字 "DE" 照样画出 surface 外被裁。带子顶端 -12.4dp 由
// 屏幕角裁（与 HuxerUI 一致），文字 y 3.8–56.2dp 全文在屏内可认；
// 不要 insets 下移。缎带/面板 View 存 __td_dbg_ribbon_sv /
// __td_dbg_panel_sv 字段（D-INT-115：之前只声明未写，onClick 读
// panel_sv 得 null、首次点缎带即 NPE；探针读 ribbon_sv）。
// 面板初始 GONE（无 surface、无 buffer、不占合成），只在展开时
// VISIBLE；点缎带展开/收起走 onClick（调 nativeOnDebugToggle 取
// 返回值设显隐）。
// 寄存器布局：v15=this；v0=当前对象/句柄低半部；v1=句柄高半部；
// v2=临时 int；v3=decor view（check-cast 到 ViewGroup 后）；
// v4=DisplayMetrics；v5=density（float）；v6=面板 SurfaceView；
// v9=缎带 SurfaceView；v10=宽 px；v11=高 px；v12=临时 float/int
// （dp→px）；v13/v14=LayoutParams 宽/高 px。outs_size=5
// （nativeOnDebugSetup 为 5 参）。
CarrierMethod build_debug_setup_surface(const std::string& activity_desc,
                                        uint32_t debug_line) {
  CarrierMethod m;
  m.name = "setupDebugSurface";
  m.descriptor = "()V";
  m.access_flags = kAccPrivate;
  m.registers_size = 16;
  m.ins_size = 1;
  m.outs_size = 5;
  m.debug_line = debug_line;
  DbgEmitter e(m);
  const std::string& ad = activity_desc;
  // dp→px（int）：v12 = dp * density；dst = (int)v12。
  auto dp_px = [&](int dst, float dp) {
    e.const_float(12, dp);
    e.binop(kOpMulFloat, 12, 12, 5);
    e.convert(kOpFloatToInt, dst, 12);
  };
  // 新建 FrameLayout$LayoutParams（v1）：(w_reg, h_reg, gravity)。
  auto new_fl_lp = [&](int w_reg, int h_reg, int gravity) {
    e.new_instance(1, "Landroid/widget/FrameLayout$LayoutParams;");
    e.const_int(2, gravity);
    e.invoke(kOpInvokeDirect, "Landroid/widget/FrameLayout$LayoutParams;",
             "<init>", "(III)V", {1, w_reg, h_reg, 2});
  };
  // addView(parent, child, v1)。
  auto add_view = [&](int parent, int child) {
    e.invoke(kOpInvokeVirtual, "Landroid/view/ViewGroup;", "addView",
             "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V",
             {parent, child, 1});
  };
  // ---- 密度与视口 ----
  e.invoke(kOpInvokeVirtual, "Landroid/content/Context;", "getResources",
           "()Landroid/content/res/Resources;", {15});
  e.move_result(kOpMoveResultObject, 4);
  e.invoke(kOpInvokeVirtual, "Landroid/content/res/Resources;",
           "getDisplayMetrics", "()Landroid/util/DisplayMetrics;", {4});
  e.move_result(kOpMoveResultObject, 4);
  e.field_get(kOpIget, 5, 4, "Landroid/util/DisplayMetrics;", "density",
              "F");
  e.field_get(kOpIget, 10, 4, "Landroid/util/DisplayMetrics;", "widthPixels",
              "I");
  e.field_get(kOpIget, 11, 4, "Landroid/util/DisplayMetrics;", "heightPixels",
              "I");
  e.field_put(kOpIput, 5, 15, ad, "__td_dbg_density", "F");
  // S4-SF-1：文字 sp 经 scaledDensity、几何 dp 经 density；窗口像素
  // 宽高供面板脚注 "Blit --% / <W> x <H>"（v4 仍为 DisplayMetrics）。
  e.field_get(kOpIget, 12, 4, "Landroid/util/DisplayMetrics;",
              "scaledDensity", "F");
  e.field_put(kOpIput, 12, 15, ad, "__td_dbg_scaled_density", "F");
  e.field_put(kOpIput, 10, 15, ad, "__td_dbg_win_w", "I");
  e.field_put(kOpIput, 11, 15, ad, "__td_dbg_win_h", "I");
  // ---- decor view：getWindow().getDecorView()，cast 到 ViewGroup ----
  // getDecorView() 的声明返回类型是 View；addView 是 ViewGroup 的
  // 方法，对 View 静态类型直接调会拒载（ART 校验：对象类型须是方
  // 法声明类的子类型），故先 check-cast（运行时 DecorView 是
  // FrameLayout，必过）。
  e.invoke(kOpInvokeVirtual, "Landroid/app/Activity;", "getWindow",
           "()Landroid/view/Window;", {15});
  e.move_result(kOpMoveResultObject, 0);
  e.invoke(kOpInvokeVirtual, "Landroid/view/Window;", "getDecorView",
           "()Landroid/view/View;", {0});
  e.move_result(kOpMoveResultObject, 3);
  e.check_cast(3, "Landroid/view/ViewGroup;");
  // ---- 缎带 SurfaceView (v9)：86×86dp ----
  e.new_instance(9, "Landroid/view/SurfaceView;");
  e.invoke(kOpInvokeDirect, "Landroid/view/SurfaceView;", "<init>",
           "(Landroid/content/Context;)V", {9, 15});
  e.const_int(2, 1);
  e.invoke(kOpInvokeVirtual, "Landroid/view/SurfaceView;",
           "setZOrderOnTop", "(Z)V", {9, 2});
  // D-INT-113：setFormat 是 SurfaceHolder 的方法（SurfaceView 无此
  // 方法），须先 getHolder、再对 holder 调（invoke-interface，接口方法）。
  e.invoke(kOpInvokeVirtual, "Landroid/view/SurfaceView;", "getHolder",
           "()Landroid/view/SurfaceHolder;", {9});
  e.move_result(kOpMoveResultObject, 0);
  e.const_int(2, -3);  // PixelFormat.TRANSLUCENT
  e.invoke(kOpInvokeInterface, "Landroid/view/SurfaceHolder;", "setFormat",
           "(I)V", {0, 2});
  e.invoke(kOpInvokeInterface, "Landroid/view/SurfaceHolder;",
           "addCallback",
           "(Landroid/view/SurfaceHolder$Callback;)V", {0, 15});
  e.field_put(kOpIputObject, 0, 15, ad, "__td_dbg_ribbon_holder",
              "Landroid/view/SurfaceHolder;");
  e.invoke(kOpInvokeVirtual, "Landroid/view/View;", "setOnClickListener",
           "(Landroid/view/View$OnClickListener;)V", {9, 15});
  // D-INT-115：框中心对准 (W-30dp, 30dp)——translation (+13dp, -13dp)；
  // 取代 D-INT-114 的状态栏高 + 34.4dp 写法（只移框子、不改框内裁切）。
  e.const_float(12, 13.0f);
  e.binop(kOpMulFloat, 12, 12, 5);
  e.invoke(kOpInvokeVirtual, "Landroid/view/View;", "setTranslationX",
           "(F)V", {9, 12});
  e.const_float(12, -13.0f);
  e.binop(kOpMulFloat, 12, 12, 5);
  e.invoke(kOpInvokeVirtual, "Landroid/view/View;", "setTranslationY",
           "(F)V", {9, 12});
  dp_px(13, 86.0f);
  dp_px(14, 86.0f);
  new_fl_lp(13, 14, 0x35);  // TOP|RIGHT
  add_view(3, 9);
  // D-INT-115：缎带 View 存字段（之前只声明未写；探针读它，onClick
  // 间接触发时亦须它非空——见面板字段注释）。
  e.field_put(kOpIputObject, 9, 15, ad, "__td_dbg_ribbon_sv",
              "Landroid/view/SurfaceView;");
  // ---- 面板 SurfaceView (v6)：288×208dp，初始 GONE ----
  e.new_instance(6, "Landroid/view/SurfaceView;");
  e.invoke(kOpInvokeDirect, "Landroid/view/SurfaceView;", "<init>",
           "(Landroid/content/Context;)V", {6, 15});
  e.const_int(2, 1);
  e.invoke(kOpInvokeVirtual, "Landroid/view/SurfaceView;",
           "setZOrderOnTop", "(Z)V", {6, 2});
  // D-INT-113：同缎带——setFormat 在 SurfaceHolder 上，先 getHolder。
  e.invoke(kOpInvokeVirtual, "Landroid/view/SurfaceView;", "getHolder",
           "()Landroid/view/SurfaceHolder;", {6});
  e.move_result(kOpMoveResultObject, 0);
  e.const_int(2, -3);  // PixelFormat.TRANSLUCENT
  e.invoke(kOpInvokeInterface, "Landroid/view/SurfaceHolder;", "setFormat",
           "(I)V", {0, 2});
  e.invoke(kOpInvokeInterface, "Landroid/view/SurfaceHolder;",
           "addCallback",
           "(Landroid/view/SurfaceHolder$Callback;)V", {0, 15});
  e.field_put(kOpIputObject, 0, 15, ad, "__td_dbg_panel_holder",
              "Landroid/view/SurfaceHolder;");
  // 面板置 clickable、无操作：落在面板区内的点按被面板吞掉，不穿
  // 透（与 Dialog 版一致）；缎带/面板之外的点按本来就到不了这两块
  // 小 View，分发只按 hit rect 走，穿透是自动的。
  e.const_int(2, 1);
  e.invoke(kOpInvokeVirtual, "Landroid/view/View;", "setClickable",
           "(Z)V", {6, 2});
  e.const_int(2, 8);  // GONE：收起态不建 surface、不占合成
  e.invoke(kOpInvokeVirtual, "Landroid/view/View;", "setVisibility",
           "(I)V", {6, 2});
  dp_px(13, 288.0f);
  dp_px(14, 208.0f);
  new_fl_lp(13, 14, 0x55);  // BOTTOM|RIGHT
  // 面板右、下各留 16dp 边距（设计稿 §1.1 几何表 + AsterUI
  // DebugPanel 参照：右下角 16dp 边距；之前 LayoutParams 的
  // margin 全 0，面板贴右、下边缘）。
  dp_px(2, 16.0f);  // v2 = 16 * density（int）
  e.field_put(kOpIput, 2, 1, "Landroid/view/ViewGroup$MarginLayoutParams;",
              "rightMargin", "I");
  e.field_put(kOpIput, 2, 1, "Landroid/view/ViewGroup$MarginLayoutParams;",
              "bottomMargin", "I");
  add_view(3, 6);
  // D-INT-115：面板 View 存字段——之前只声明未写，onClick 读
  // __td_dbg_panel_sv 得 null、首次点缎带即 NPE（dexdump 实证：
  // 旧包 setupDebugSurface 里无此字段的 iput，onClick 两处 iget）。
  e.field_put(kOpIputObject, 6, 15, ad, "__td_dbg_panel_sv",
              "Landroid/view/SurfaceView;");
  // ---- 8 支 Paint：setup 时建出并存字段（S4-SF-1） ----
  // 颜色为 AARRGGBB（Canvas 用，与旧 native 小端 RGBA 缓冲字节序
  // 不同，勿直接照搬旧数值）。文字 sp 经 scaledDensity（v12）换
  // 算为 px；几何 dp 经 density。卡标签颜色按卡片在绘制时设定，
  // 此处不给定色（color 传 0 表示不设色）。
  e.field_get(kOpIget, 12, 15, ad, "__td_dbg_scaled_density", "F");
  auto make_paint = [&](const char* field, int32_t color, float text_sp,
                        bool bold, bool has_text) {
    e.new_instance(0, "Landroid/graphics/Paint;");
    e.invoke(kOpInvokeDirect, "Landroid/graphics/Paint;", "<init>", "()V",
             {0});
    e.const_int(2, 1);
    e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;", "setAntiAlias",
             "(Z)V", {0, 2});
    if (has_text) {
      e.sget_object(2, "Landroid/graphics/Typeface;",
                    bold ? "DEFAULT_BOLD" : "DEFAULT",
                    "Landroid/graphics/Typeface;");
      // setTypeface 返 Typeface（非 void），须接 move-result-object
      // （结果即原 Paint，丢弃进 v2）。
      e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;",
               "setTypeface",
               "(Landroid/graphics/Typeface;)Landroid/graphics/Typeface;",
               {0, 2});
      e.move_result(kOpMoveResultObject, 2);
      e.const_float(13, text_sp);
      e.binop(kOpMulFloat, 13, 13, 12);  // v13 = sp * scaledDensity
      e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;", "setTextSize",
               "(F)V", {0, 13});
    }
    if (color != 0) {
      e.const_int(2, color);
      e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;", "setColor",
               "(I)V", {0, 2});
    }
    e.field_put(kOpIputObject, 0, 15, ad, field,
                "Landroid/graphics/Paint;");
  };
  make_paint("__td_dbg_paint_ribbon_text",
             static_cast<int32_t>(0xFFFFFFFFu), 14.0f, true, true);
  make_paint("__td_dbg_paint_ribbon_rect",
             static_cast<int32_t>(0xFF9B2634u), 0.0f, false, false);
  make_paint("__td_dbg_paint_title", static_cast<int32_t>(0xFFFFFFFFu),
             14.0f, true, true);
  make_paint("__td_dbg_paint_live", static_cast<int32_t>(0xFF43D17Du),
             9.0f, true, true);
  make_paint("__td_dbg_paint_card_label", 0, 10.0f, false, true);
  make_paint("__td_dbg_paint_card_value", static_cast<int32_t>(0xFFFFFFFFu),
             18.0f, true, true);
  make_paint("__td_dbg_paint_card_detail",
             static_cast<int32_t>(0xFFA4AEBEu), 10.0f, false, true);
  make_paint("__td_dbg_paint_footer", static_cast<int32_t>(0xFFA4AEBEu),
             10.0f, false, true);
  // S4-SF-1：展开标志回 DEX 字段，初态收起（面板已在上面置 GONE；
  // 旋转后 activity 重建、面板收起，回 Dialog 版原行为）。
  // 采样启动：Choreographer.getInstance().postFrameCallback(this)
  e.invoke(kOpInvokeStatic, "Landroid/view/Choreographer;", "getInstance",
           "()Landroid/view/Choreographer;", {});
  e.move_result(kOpMoveResultObject, 2);
  e.invoke(kOpInvokeVirtual, "Landroid/view/Choreographer;",
           "postFrameCallback",
           "(Landroid/view/Choreographer$FrameCallback;)V", {2, 15});
  e.code.push_back(kOpReturnVoid);
  return m;
}

// ---- S4-SF-1：点缎带切换面板展开/收起（View.OnClickListener） ----
// 展开标志回 DEX 字段 __td_dbg_expanded（Z）：读 → 异或 1 翻转 →
// 写回；再拼诊断行 "dbg onclick toggle expanded=%d" 走
// nativeOnDebugLog；据新值置面板 SurfaceView 的显隐（VISIBLE/GONE；
// surface 的创建/销毁由框架随显隐走，释放由 surfaceDestroyed 兜底，
// 不在 toggle 里直接 release）。寄存器：v7=this，v8=被点 View
// （未用）；v0=展开新值、v1–v5=日志临时、v6=面板 View 临时。单出口
// （校验项 63）：show 路 goto 到共享 return，hide 路落入同一 return。
CarrierMethod build_debug_on_click(const std::string& activity_desc,
                                   uint32_t debug_line) {
  CarrierMethod m;
  m.name = "onClick";
  m.descriptor = "(Landroid/view/View;)V";
  m.access_flags = kAccPublic;
  m.registers_size = 9;
  m.ins_size = 2;
  m.outs_size = 2;
  m.debug_line = debug_line;
  DbgEmitter e(m);
  const std::string& ad = activity_desc;
  e.field_get(kOpIgetBoolean, 0, 7, ad, "__td_dbg_expanded", "Z");
  e.const_int(1, 1);
  e.binop(kOpXorInt, 0, 0, 1);  // v0 = !old
  e.field_put(kOpIputBoolean, 0, 7, ad, "__td_dbg_expanded", "Z");
  e.log_format("dbg onclick toggle expanded=%d", {0}, ad, 1, 2, 3, 4, 5);
  uint32_t hide_off = e.branch21t(kOpIfEqz, 0);  // 新值 0 → 收起
  // 展开：面板 VISIBLE
  e.field_get(kOpIgetObject, 6, 7, ad, "__td_dbg_panel_sv",
              "Landroid/view/SurfaceView;");
  e.const_int(1, 0);  // VISIBLE
  e.invoke(kOpInvokeVirtual, "Landroid/view/View;", "setVisibility",
           "(I)V", {6, 1});
  uint32_t end_off = e.goto16();  // 跳过收起路，到共享 return
  // 收起：面板 GONE
  uint32_t hide_pc = static_cast<uint32_t>(e.code.size());
  e.field_get(kOpIgetObject, 6, 7, ad, "__td_dbg_panel_sv",
              "Landroid/view/SurfaceView;");
  e.const_int(1, 8);  // GONE
  e.invoke(kOpInvokeVirtual, "Landroid/view/View;", "setVisibility",
           "(I)V", {6, 1});
  // 共享出口
  uint32_t end_pc = static_cast<uint32_t>(e.code.size());
  e.code.push_back(kOpReturnVoid);
  e.patch_branch(hide_off, hide_pc);
  e.patch_branch(end_off, end_pc);
  return m;
}

// ---- S4-SF-1：SurfaceHolder.Callback（载体类直实现） ----
// 三个回调不再转发 native：holder 以引用相等区分 kind（0=缎带、
// 1=面板）；未知 holder 直接到共享 return（绝不抛、不画）；created/
// changed 先拼诊断行走 nativeOnDebugLog，再 DEX 侧直接画（缎带画
// drawDebugRibbon；面板只在展开时画 drawDebugPanel）；destroyed
// 只拼诊断行。单出口（校验项 63）：各路 goto 到同一 return。
CarrierMethod build_debug_surface_created(const std::string& activity_desc,
                                          uint32_t debug_line) {
  CarrierMethod m;
  m.name = "surfaceCreated";
  m.descriptor = "(Landroid/view/SurfaceHolder;)V";
  m.access_flags = kAccPublic;
  m.registers_size = 8;
  m.ins_size = 2;
  m.outs_size = 4;
  m.debug_line = debug_line;
  DbgEmitter e(m);
  const std::string& ad = activity_desc;
  // v6=this，v7=holder；v0=kind，v1=holder 比较临时、v1–v5=日志临时
  // （日志不改 v0）。
  e.field_get(kOpIgetObject, 1, 6, ad, "__td_dbg_ribbon_holder",
              "Landroid/view/SurfaceHolder;");
  uint32_t ribbon_off = e.branch22t(kOpIfEq, 1, 7);
  e.field_get(kOpIgetObject, 1, 6, ad, "__td_dbg_panel_holder",
              "Landroid/view/SurfaceHolder;");
  uint32_t panel_off = e.branch22t(kOpIfEq, 1, 7);
  uint32_t end_off = e.goto16();  // 未知 holder → 共享 return
  uint32_t ribbon_pc = static_cast<uint32_t>(e.code.size());
  e.const_int(0, 0);  // kind 0 = 缎带
  uint32_t to_common_off = e.goto16();
  uint32_t panel_pc = static_cast<uint32_t>(e.code.size());
  e.const_int(0, 1);  // kind 1 = 面板
  uint32_t common_pc = static_cast<uint32_t>(e.code.size());
  e.log_format("dbg surface created kind=%d", {0}, ad, 1, 2, 3, 4, 5);
  uint32_t ribbon_draw_off = e.branch21t(kOpIfEqz, 0);  // kind 0 → 缎带
  // kind 1 = 面板：只在展开时画
  e.field_get(kOpIgetBoolean, 1, 6, ad, "__td_dbg_expanded", "Z");
  uint32_t skip_panel_off = e.branch21t(kOpIfEqz, 1);
  e.field_get(kOpIget, 1, 6, ad, "__td_dbg_fps", "I");
  e.field_get(kOpIget, 2, 6, ad, "__td_dbg_frame_max_last", "I");
  e.invoke(kOpInvokeDirect, ad, "drawDebugPanel", "(II)V", {6, 1, 2});
  uint32_t panel_done_off = e.goto16();
  uint32_t ribbon_draw_pc = static_cast<uint32_t>(e.code.size());
  e.invoke(kOpInvokeDirect, ad, "drawDebugRibbon", "()V", {6});
  uint32_t end_pc = static_cast<uint32_t>(e.code.size());
  e.code.push_back(kOpReturnVoid);
  e.patch_branch(ribbon_off, ribbon_pc);
  e.patch_branch(panel_off, panel_pc);
  e.patch_branch(end_off, end_pc);
  e.patch_branch(to_common_off, common_pc);
  e.patch_branch(ribbon_draw_off, ribbon_draw_pc);
  e.patch_branch(skip_panel_off, end_pc);
  e.patch_branch(panel_done_off, end_pc);
  return m;
}

CarrierMethod build_debug_surface_changed(const std::string& activity_desc,
                                          uint32_t debug_line) {
  CarrierMethod m;
  m.name = "surfaceChanged";
  m.descriptor = "(Landroid/view/SurfaceHolder;III)V";
  m.access_flags = kAccPublic;
  m.registers_size = 12;
  m.ins_size = 5;
  m.outs_size = 5;
  m.debug_line = debug_line;
  DbgEmitter e(m);
  const std::string& ad = activity_desc;
  // v7=this，v8=holder，v9=format（未用），v10=width，v11=height；
  // v0=kind，v1=holder 比较临时、v1–v5=日志临时（日志不改 v0/v10/v11）。
  e.field_get(kOpIgetObject, 1, 7, ad, "__td_dbg_ribbon_holder",
              "Landroid/view/SurfaceHolder;");
  uint32_t ribbon_off = e.branch22t(kOpIfEq, 1, 8);
  e.field_get(kOpIgetObject, 1, 7, ad, "__td_dbg_panel_holder",
              "Landroid/view/SurfaceHolder;");
  uint32_t panel_off = e.branch22t(kOpIfEq, 1, 8);
  uint32_t end_off = e.goto16();  // 未知 holder → 共享 return
  uint32_t ribbon_pc = static_cast<uint32_t>(e.code.size());
  e.const_int(0, 0);  // kind 0 = 缎带
  uint32_t to_common_off = e.goto16();
  uint32_t panel_pc = static_cast<uint32_t>(e.code.size());
  e.const_int(0, 1);  // kind 1 = 面板
  uint32_t common_pc = static_cast<uint32_t>(e.code.size());
  e.log_format("dbg surface changed kind=%d %dx%d", {0, 10, 11}, ad, 1, 2,
               3, 4, 5);
  uint32_t ribbon_draw_off = e.branch21t(kOpIfEqz, 0);  // kind 0 → 缎带
  // kind 1 = 面板：只在展开时画
  e.field_get(kOpIgetBoolean, 1, 7, ad, "__td_dbg_expanded", "Z");
  uint32_t skip_panel_off = e.branch21t(kOpIfEqz, 1);
  e.field_get(kOpIget, 1, 7, ad, "__td_dbg_fps", "I");
  e.field_get(kOpIget, 2, 7, ad, "__td_dbg_frame_max_last", "I");
  e.invoke(kOpInvokeDirect, ad, "drawDebugPanel", "(II)V", {7, 1, 2});
  uint32_t panel_done_off = e.goto16();
  uint32_t ribbon_draw_pc = static_cast<uint32_t>(e.code.size());
  e.invoke(kOpInvokeDirect, ad, "drawDebugRibbon", "()V", {7});
  uint32_t end_pc = static_cast<uint32_t>(e.code.size());
  e.code.push_back(kOpReturnVoid);
  e.patch_branch(ribbon_off, ribbon_pc);
  e.patch_branch(panel_off, panel_pc);
  e.patch_branch(end_off, end_pc);
  e.patch_branch(to_common_off, common_pc);
  e.patch_branch(ribbon_draw_off, ribbon_draw_pc);
  e.patch_branch(skip_panel_off, end_pc);
  e.patch_branch(panel_done_off, end_pc);
  return m;
}

CarrierMethod build_debug_surface_destroyed(const std::string& activity_desc,
                                            uint32_t debug_line) {
  CarrierMethod m;
  m.name = "surfaceDestroyed";
  m.descriptor = "(Landroid/view/SurfaceHolder;)V";
  m.access_flags = kAccPublic;
  m.registers_size = 8;
  m.ins_size = 2;
  m.outs_size = 4;
  m.debug_line = debug_line;
  DbgEmitter e(m);
  const std::string& ad = activity_desc;
  // v6=this，v7=holder；v0=kind，v1=holder 比较临时、v1–v5=日志临时
  // （日志不改 v0）。只拼诊断行，不画（surface 已释放）。
  e.field_get(kOpIgetObject, 1, 6, ad, "__td_dbg_ribbon_holder",
              "Landroid/view/SurfaceHolder;");
  uint32_t ribbon_off = e.branch22t(kOpIfEq, 1, 7);
  e.field_get(kOpIgetObject, 1, 6, ad, "__td_dbg_panel_holder",
              "Landroid/view/SurfaceHolder;");
  uint32_t panel_off = e.branch22t(kOpIfEq, 1, 7);
  uint32_t end_off = e.goto16();  // 未知 holder → 共享 return
  uint32_t ribbon_pc = static_cast<uint32_t>(e.code.size());
  e.const_int(0, 0);  // kind 0 = 缎带
  uint32_t to_common_off = e.goto16();
  uint32_t panel_pc = static_cast<uint32_t>(e.code.size());
  e.const_int(0, 1);  // kind 1 = 面板
  uint32_t common_pc = static_cast<uint32_t>(e.code.size());
  e.log_format("dbg surface destroyed kind=%d", {0}, ad, 1, 2, 3, 4, 5);
  uint32_t end_pc = static_cast<uint32_t>(e.code.size());
  e.code.push_back(kOpReturnVoid);
  e.patch_branch(ribbon_off, ribbon_pc);
  e.patch_branch(panel_off, panel_pc);
  e.patch_branch(end_off, end_pc);
  e.patch_branch(to_common_off, common_pc);
  return m;
}

// ---- S4-SF-1：DEX 侧 Canvas/Paint 画缎带（系统字体） ----
// 取 ribbon holder → lockCanvas（null 即 return）→ 读 density/
// scaledDensity → 文字大小复位 14sp（幂等：上一轮可能缩到 12sp）
// → measureText("DEBUG")，若宽于带子长（104dp）则缩到 12sp 并重
// 量 → save → rotate(45, cx, cy) → drawRect（带子，红）→
// drawText（"DEBUG"，基线 = cy - (ascent+descent)/2）→ restore →
// unlockCanvasAndPost。中心 (43dp, 43dp)（D-INT-115 几何）；
// drawText 的 y 是基线不是左上角。寄存器：v15=this；v0=holder、
// v1=canvas、v2=density、v3=scaledDensity、v4=临时 float、v5=临时
// float、v6=临时 float、v7="DEBUG"/左、v8=带长/下、v9=cmpl 结果、
// v10=中心、v11=矩形 Paint、v12=save 计数、v13=文字 Paint、
// v14=文字宽。drawRect 为 6 参 invoke-virtual/range（v1–v6 连续）。
// 单出口（校验项 63）：lockCanvas null 路 goto 到共享 return。
CarrierMethod build_debug_draw_ribbon(const std::string& activity_desc,
                                      uint32_t debug_line) {
  CarrierMethod m;
  m.name = "drawDebugRibbon";
  m.descriptor = "()V";
  m.access_flags = kAccPrivate;
  m.registers_size = 16;
  m.ins_size = 1;
  m.outs_size = 6;
  m.debug_line = debug_line;
  DbgEmitter e(m);
  const std::string& ad = activity_desc;
  e.field_get(kOpIgetObject, 0, 15, ad, "__td_dbg_ribbon_holder",
              "Landroid/view/SurfaceHolder;");
  e.invoke(kOpInvokeInterface, "Landroid/view/SurfaceHolder;",
           "lockCanvas", "()Landroid/graphics/Canvas;", {0});
  e.move_result(kOpMoveResultObject, 1);
  uint32_t null_off = e.branch21t(kOpIfEqz, 1);  // canvas 为空 → return
  e.field_get(kOpIget, 2, 15, ad, "__td_dbg_density", "F");
  e.field_get(kOpIget, 3, 15, ad, "__td_dbg_scaled_density", "F");
  // 文字大小复位 14sp（幂等）
  e.field_get(kOpIgetObject, 13, 15, ad, "__td_dbg_paint_ribbon_text",
              "Landroid/graphics/Paint;");
  e.const_float(4, 14.0f);
  e.binop(kOpMulFloat, 4, 4, 3);  // v4 = 14 * scaledDensity
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;", "setTextSize",
           "(F)V", {13, 4});
  // 量 "DEBUG" 宽
  e.const_string(7, "DEBUG");
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;", "measureText",
           "(Ljava/lang/String;)F", {13, 7});
  e.move_result(kOpMoveResult, 14);
  // 带子长 = 104 * density；宽于带子 → 缩到 12sp 并重量
  e.const_float(8, 104.0f);
  e.binop(kOpMulFloat, 8, 8, 2);
  e.binop(kOpCmplFloat, 9, 14, 8);  // v9 = cmp(宽, 带长)
  uint32_t fit_off = e.branch21t(kOpIfLez, 9);  // 宽 <= 带长 → 跳过缩字
  e.const_float(4, 12.0f);
  e.binop(kOpMulFloat, 4, 4, 3);  // v4 = 12 * scaledDensity
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;", "setTextSize",
           "(F)V", {13, 4});
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;", "measureText",
           "(Ljava/lang/String;)F", {13, 7});
  e.move_result(kOpMoveResult, 14);
  uint32_t fit_pc = static_cast<uint32_t>(e.code.size());
  e.patch_branch(fit_off, fit_pc);
  // 中心 = 43 * density（cx = cy）
  e.const_float(10, 43.0f);
  e.binop(kOpMulFloat, 10, 10, 2);
  // save + rotate(45, cx, cy)
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Canvas;", "save", "()I",
           {1});
  e.move_result(kOpMoveResult, 12);
  e.const_float(4, 45.0f);
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Canvas;", "rotate",
           "(FFF)V", {1, 4, 10, 10});
  // 带子矩形：左 = cx - 52*density，右 = cx + 52*density，
  // 上 = cy - 8*density，下 = cy + 8*density
  e.const_float(4, 52.0f);
  e.binop(kOpMulFloat, 4, 4, 2);  // v4 = 52 * density
  e.binop(kOpSubFloat, 7, 10, 4);  // v7 = 左
  e.binop(kOpAddFloat, 4, 10, 4);  // v4 = 右
  e.const_float(8, 8.0f);
  e.binop(kOpMulFloat, 8, 8, 2);  // v8 = 8 * density
  e.binop(kOpSubFloat, 5, 10, 8);  // v5 = 上
  e.binop(kOpAddFloat, 8, 10, 8);  // v8 = 下
  e.field_get(kOpIgetObject, 11, 15, ad, "__td_dbg_paint_ribbon_rect",
              "Landroid/graphics/Paint;");
  // drawRect 须 6 参连续：v1=canvas、v2=左、v3=上、v4=右、v5=下、
  // v6=Paint（density/scaledDensity 已死，可覆盖 v2/v3）。
  e.move_reg(2, 7, false);
  e.move_reg(3, 5, false);
  e.move_reg(5, 8, false);
  e.move_reg(6, 11, true);
  e.invoke_range(kOpInvokeVirtualRange, "Landroid/graphics/Canvas;",
                 "drawRect", "(FFFFLandroid/graphics/Paint;)V", 1, 6);
  // 文字：x = cx - 宽/2；基线 y = cy - (ascent+descent)/2
  e.const_float(2, 0.5f);
  e.binop(kOpMulFloat, 2, 14, 2);  // v2 = 宽/2
  e.binop(kOpSubFloat, 2, 10, 2);  // v2 = x
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;",
           "getFontMetrics",
           "()Landroid/graphics/Paint$FontMetrics;", {13});
  e.move_result(kOpMoveResultObject, 5);
  e.field_get(kOpIget, 3, 5, "Landroid/graphics/Paint$FontMetrics;",
              "ascent", "F");
  e.field_get(kOpIget, 4, 5, "Landroid/graphics/Paint$FontMetrics;",
              "descent", "F");
  e.binop(kOpAddFloat, 3, 3, 4);  // v3 = ascent + descent
  e.const_float(6, 0.5f);
  e.binop(kOpMulFloat, 3, 3, 6);  // v3 = (ascent+descent)/2
  e.binop(kOpSubFloat, 3, 10, 3);  // v3 = 基线 y
  e.const_string(7, "DEBUG");
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Canvas;", "drawText",
           "(Ljava/lang/String;FFLandroid/graphics/Paint;)V",
           {1, 7, 2, 3, 13});
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Canvas;", "restore",
           "()V", {1});
  e.invoke(kOpInvokeInterface, "Landroid/view/SurfaceHolder;",
           "unlockCanvasAndPost", "(Landroid/graphics/Canvas;)V", {0, 1});
  uint32_t end_pc = static_cast<uint32_t>(e.code.size());
  e.code.push_back(kOpReturnVoid);
  e.patch_branch(null_off, end_pc);
  return m;
}

// ---- S4-SF-1：DEX 侧 Canvas/Paint 画面板（系统字体） ----
// 取 panel holder → lockCanvas（null 即 return）→ 读 density/
// scaledDensity → 标题字号复位 14sp（幂等）→ 算布局（pad/gap/
// panel_w/card_w/card_x2/row1_y/row2_y/footer_y/card_pad/row_gap/
// headerCenterY/dot）→ 取三支卡画笔的 FontMetrics（ascent 与行高）
// → drawColor（面板底）→ 头部（绿点 + 标题 + LIVE，量宽 + 右对齐
// + 缩字/截断硬规则）→ 四卡（FPS/FRAME/BLIT/CMDS）→ 脚注。
// 布局数值与旧 native 版一致（设计稿 §5.2）：边距 12、间距 8、
// 头高 20、卡高 60、脚注高 14、卡内边距 6、行距 2、绿点 8、
// 面板 288×208dp。卡内三行基线用 FontMetrics 公式。
// 寄存器：v29=this，v30=fps，v31=frame_max_last；v0=holder、
// v1=canvas、v2–v6=调用窗口、v7=pad、v8=scaledDensity、v9=gap、
// v10=card_w、v11=card_x2、v12=row1_y、v13=row2_y、v14=footer_y、
// v15=labelA、v16=valueA、v17=detailA、v18=labelH、v19=valueH、
// v20=panel_w、v21=值串、v22=说明串、v23=card_pad、v24=row_gap、
// v25=headerCenterY、v26=dot、v27=titleX、v28=liveX。
// 单出口（校验项 63）：lockCanvas null 路 goto 到共享 return。
CarrierMethod build_debug_draw_panel(const std::string& activity_desc,
                                     uint32_t debug_line) {
  CarrierMethod m;
  m.name = "drawDebugPanel";
  m.descriptor = "(II)V";
  m.access_flags = kAccPrivate;
  m.registers_size = 32;
  m.ins_size = 3;
  m.outs_size = 8;  // drawRoundRect 为 8 参 range 调用（面板底圆角卡片）
  m.debug_line = debug_line;
  DbgEmitter e(m);
  const std::string& ad = activity_desc;
  // ---- 画一张卡（x_reg/y_reg 为卡片左/上持久寄存器） ----
  // kind：0=FPS、1=FRAME、2=BLIT、3=CMDS。值/说明串算进 v21/v22；
  // 卡内临时用 v2–v6；v4 兼作“当前行顶”。卡底复用 card_detail 画
  // 笔（先置底色，画完置回次色）；标签色按卡片设定。
  auto draw_card = [&](int x_reg, int y_reg, const char* label,
                       int32_t color, int kind) {
    // ---- 值/说明串（v21/v22）----
    if (kind == 0) {  // FPS：fps<=0 → "Idle"，否则十进制
      uint32_t idle_off = e.branch21t(kOpIfLez, 30);  // fps=v30
      // D-INT-117：35c 的参数寄存器是 4 位位域，{30} 会被静默截断
      // 成 v14（float 临时寄存器），ART 在 0x116 拒载（真机
      // VerifyError，dint116 包启动即崩）；单参 toString 用 /range
      // 形式（首寄存器 16 位位域），与 35c 同为 3 码元，码元数不变。
      e.invoke_range(kOpInvokeStaticRange, "Ljava/lang/Integer;",
                     "toString", "(I)Ljava/lang/String;", 30, 1);
      e.move_result(kOpMoveResultObject, 21);
      uint32_t fps_done_off = e.goto16();
      uint32_t idle_pc = static_cast<uint32_t>(e.code.size());
      e.const_string(21, "Idle");
      uint32_t fps_done_pc = static_cast<uint32_t>(e.code.size());
      e.patch_branch(idle_off, idle_pc);
      e.patch_branch(fps_done_off, fps_done_pc);
      e.const_string(22, "Frames/s");
    } else if (kind == 1) {  // FRAME
      // fps>0 或 frame_max>0 → 有帧；否则 "--"/"No painted frames"
      uint32_t has_off = e.branch21t(kOpIfGtz, 30);
      uint32_t has2_off = e.branch21t(kOpIfGtz, 31);
      e.const_string(21, "--");
      e.const_string(22, "No painted frames");
      uint32_t frame_done_off = e.goto16();
      uint32_t has_pc = static_cast<uint32_t>(e.code.size());
      e.format_string("%d ms", {31}, 2, 3, 4, 5, 21);
      e.format_string("Max %d ms", {31}, 2, 3, 4, 5, 22);
      uint32_t frame_done_pc = static_cast<uint32_t>(e.code.size());
      e.patch_branch(has_off, has_pc);
      e.patch_branch(has2_off, has_pc);
      e.patch_branch(frame_done_off, frame_done_pc);
    } else if (kind == 2) {  // BLIT：恒 "--"
      e.const_string(21, "--");
      e.const_string(22, "Blit ops");
    } else {  // CMDS：恒 "--"
      e.const_string(21, "--");
      e.const_string(22, "Draw calls");
    }
    // ---- 卡底：圆角卡片（2026-12-10 用户定：四张小卡也圆角）----
    // drawRoundRect 须 8 参连续：v1=canvas、v2=左、v3=上、v4=右、
    // v5=下、v6=rx、v7=ry、v8=Paint。半径 12dp = pad（与外框一致；
    // 用户只说“也圆角”未指定半径，取与外框相同）。v7=pad、v8=
    // scaledDensity 是持久值，先溢到 v25/v26（头部已画完，v25=
    // headerCenterY、v26=dot 皆死；draw_card 内不用 v25/v26），
    // 画完恢复（v7 脚注还要用）。卡高 60dp = 5*pad。
    e.field_get(kOpIgetObject, 6, 0, ad, "__td_dbg_paint_card_detail",
                "Landroid/graphics/Paint;");
    e.const_int(2, static_cast<int32_t>(0xF721262Eu));
    e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;", "setColor",
             "(I)V", {6, 2});
    e.move_reg(2, x_reg, false);
    e.move_reg(3, y_reg, false);
    e.binop(kOpAddFloat, 4, x_reg, 10);  // v4 = 右 = x + card_w
    e.const_float(5, 5.0f);
    e.binop(kOpMulFloat, 5, 7, 5);       // v5 = 5 * pad（卡高；用 v7 须在溢出前）
    e.binop(kOpAddFloat, 5, y_reg, 5);   // v5 = 下 = y + 卡高
    e.move_reg(25, 7, false);   // 溢出 pad
    e.move_reg(26, 8, false);   // 溢出 scaledDensity
    e.move_reg(8, 6, true);     // v8 = 卡底画笔
    e.move_reg(6, 25, false);   // v6 = rx = pad（12dp）
    e.move_reg(7, 6, false);    // v7 = ry = rx
    e.invoke_range(kOpInvokeVirtualRange, "Landroid/graphics/Canvas;",
                   "drawRoundRect", "(FFFFFFLandroid/graphics/Paint;)V", 1, 8);
    e.move_reg(7, 25, false);   // 恢复 pad
    e.move_reg(8, 26, false);   // 恢复 scaledDensity
    // ---- 标签行 ----
    e.field_get(kOpIgetObject, 2, 0, ad, "__td_dbg_paint_card_label",
                "Landroid/graphics/Paint;");
    e.const_int(3, color);
    e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;", "setColor",
             "(I)V", {2, 3});
    e.binop(kOpAddFloat, 3, x_reg, 23);  // v3 = 标签 x = x + card_pad
    e.binop(kOpAddFloat, 4, y_reg, 23);  // v4 = 标签顶 = y + card_pad
    e.binop(kOpSubFloat, 5, 4, 15);      // v5 = 基线 = 顶 - labelA
    e.const_string(2, label);
    e.field_get(kOpIgetObject, 6, 0, ad, "__td_dbg_paint_card_label",
                "Landroid/graphics/Paint;");
    e.invoke(kOpInvokeVirtual, "Landroid/graphics/Canvas;", "drawText",
             "(Ljava/lang/String;FFLandroid/graphics/Paint;)V",
             {1, 2, 3, 5, 6});
    // ---- 值行：顶 = 标签顶 + labelH + row_gap ----
    e.binop(kOpAddFloat, 4, 4, 18);   // v4 = 标签顶 + labelH
    e.binop(kOpAddFloat, 4, 4, 24);   // v4 = 值顶
    e.binop(kOpSubFloat, 5, 4, 16);   // v5 = 基线 = 顶 - valueA
    e.binop(kOpAddFloat, 3, x_reg, 23);  // v3 = 值 x
    e.field_get(kOpIgetObject, 6, 0, ad, "__td_dbg_paint_card_value",
                "Landroid/graphics/Paint;");
    e.move_reg(2, 21, true);  // 值串（v21 ≥ 16，须先搬进调用窗口）
    e.invoke(kOpInvokeVirtual, "Landroid/graphics/Canvas;", "drawText",
             "(Ljava/lang/String;FFLandroid/graphics/Paint;)V",
             {1, 2, 3, 5, 6});
    // ---- 说明行：顶 = 值顶 + valueH + row_gap；画笔颜色复位次色 ----
    e.binop(kOpAddFloat, 4, 4, 19);   // v4 = 值顶 + valueH
    e.binop(kOpAddFloat, 4, 4, 24);   // v4 = 说明顶
    e.binop(kOpSubFloat, 5, 4, 17);   // v5 = 基线 = 顶 - detailA
    e.binop(kOpAddFloat, 3, x_reg, 23);  // v3 = 说明 x
    e.field_get(kOpIgetObject, 6, 0, ad, "__td_dbg_paint_card_detail",
                "Landroid/graphics/Paint;");
    e.const_int(4, static_cast<int32_t>(0xFFA4AEBEu));
    e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;", "setColor",
             "(I)V", {6, 4});
    e.move_reg(2, 22, true);  // 说明串（v22 ≥ 16，须先搬进调用窗口）
    e.invoke(kOpInvokeVirtual, "Landroid/graphics/Canvas;", "drawText",
             "(Ljava/lang/String;FFLandroid/graphics/Paint;)V",
             {1, 2, 3, 5, 6});
  };
  // ---- 主体 ----
  // D-INT-101：字段访问（22c）的对象与目标寄存器位域均为 4 位
  // （v0–v15），this=v29 不能直接作对象寄存器——先搬进 v0，
  // 全方法字段访问一律以 v0 为对象。holder 不常驻，首尾各读一次。
  e.move_reg(0, 29, true);  // v0 = this
  e.field_get(kOpIgetObject, 2, 0, ad, "__td_dbg_panel_holder",
              "Landroid/view/SurfaceHolder;");
  e.invoke(kOpInvokeInterface, "Landroid/view/SurfaceHolder;",
           "lockCanvas", "()Landroid/graphics/Canvas;", {2});
  e.move_result(kOpMoveResultObject, 1);
  uint32_t null_off = e.branch21t(kOpIfEqz, 1);  // canvas 为空 → return
  e.field_get(kOpIget, 2, 0, ad, "__td_dbg_density", "F");
  e.field_get(kOpIget, 3, 0, ad, "__td_dbg_scaled_density", "F");
  e.move_reg(8, 3, false);  // scaledDensity → v8（持久；density 仍在 v2）
  // 标题字号复位 14sp（幂等：上一轮 fit 规则可能缩到 12sp）
  e.field_get(kOpIgetObject, 3, 0, ad, "__td_dbg_paint_title",
              "Landroid/graphics/Paint;");
  e.const_float(4, 14.0f);
  e.binop(kOpMulFloat, 4, 4, 8);  // v4 = 14 * scaledDensity
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;", "setTextSize",
           "(F)V", {3, 4});
  // ---- 布局（density 在 v2，全算完才死）----
  e.const_float(7, 12.0f);
  e.binop(kOpMulFloat, 7, 7, 2);   // pad = 12 * density
  e.const_float(9, 8.0f);
  e.binop(kOpMulFloat, 9, 9, 2);   // gap = 8 * density
  e.const_float(20, 288.0f);
  e.binop(kOpMulFloat, 20, 20, 2);  // panel_w = 288 * density
  // card_w = (panel_w - 2*pad - gap) / 2
  e.const_float(3, 2.0f);
  e.binop(kOpMulFloat, 3, 7, 3);    // v3 = 2 * pad
  e.binop(kOpSubFloat, 10, 20, 3);  // panel_w - 2*pad
  e.binop(kOpSubFloat, 10, 10, 9);  // 再减 gap
  e.const_float(3, 0.5f);
  e.binop(kOpMulFloat, 10, 10, 3);  // card_w
  // card_x2 = pad + card_w + gap
  e.binop(kOpAddFloat, 11, 7, 10);
  e.binop(kOpAddFloat, 11, 11, 9);
  // row1_y = pad + 20*density + gap
  e.const_float(3, 20.0f);
  e.binop(kOpMulFloat, 3, 3, 2);    // v3 = 20 * density
  e.binop(kOpAddFloat, 12, 7, 3);
  e.binop(kOpAddFloat, 12, 12, 9);
  // row2_y = row1_y + 60*density + gap
  e.const_float(3, 60.0f);
  e.binop(kOpMulFloat, 3, 3, 2);    // v3 = 60 * density
  e.binop(kOpAddFloat, 13, 12, 3);
  e.binop(kOpAddFloat, 13, 13, 9);
  // footer_y = row2_y + 60*density + gap
  e.binop(kOpAddFloat, 14, 13, 3);
  e.binop(kOpAddFloat, 14, 14, 9);
  // card_pad = 6*density；row_gap = 2*density
  e.const_float(3, 6.0f);
  e.binop(kOpMulFloat, 23, 3, 2);
  e.const_float(3, 2.0f);
  e.binop(kOpMulFloat, 24, 3, 2);
  // headerCenterY = pad + 10*density；dot = 8*density
  e.const_float(3, 10.0f);
  e.binop(kOpMulFloat, 3, 3, 2);
  e.binop(kOpAddFloat, 25, 7, 3);
  e.const_float(3, 8.0f);
  e.binop(kOpMulFloat, 26, 3, 2);
  // ---- 三支卡画笔的 FontMetrics（ascent 与行高）----
  // 标签：ascent → v15，行高 → v18
  e.field_get(kOpIgetObject, 2, 0, ad, "__td_dbg_paint_card_label",
              "Landroid/graphics/Paint;");
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;",
           "getFontMetrics",
           "()Landroid/graphics/Paint$FontMetrics;", {2});
  e.move_result(kOpMoveResultObject, 3);
  e.field_get(kOpIget, 4, 3, "Landroid/graphics/Paint$FontMetrics;",
              "ascent", "F");
  e.field_get(kOpIget, 5, 3, "Landroid/graphics/Paint$FontMetrics;",
              "descent", "F");
  e.move_reg(15, 4, false);
  e.binop(kOpSubFloat, 18, 5, 4);  // labelH = descent - ascent
  // 值：ascent → v16，行高 → v19
  e.field_get(kOpIgetObject, 2, 0, ad, "__td_dbg_paint_card_value",
              "Landroid/graphics/Paint;");
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;",
           "getFontMetrics",
           "()Landroid/graphics/Paint$FontMetrics;", {2});
  e.move_result(kOpMoveResultObject, 3);
  e.field_get(kOpIget, 4, 3, "Landroid/graphics/Paint$FontMetrics;",
              "ascent", "F");
  e.field_get(kOpIget, 5, 3, "Landroid/graphics/Paint$FontMetrics;",
              "descent", "F");
  e.move_reg(16, 4, false);
  e.binop(kOpSubFloat, 19, 5, 4);  // valueH = descent - ascent
  // 说明：ascent → v17（行高无后续行，不取）
  e.field_get(kOpIgetObject, 2, 0, ad, "__td_dbg_paint_card_detail",
              "Landroid/graphics/Paint;");
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;",
           "getFontMetrics",
           "()Landroid/graphics/Paint$FontMetrics;", {2});
  e.move_result(kOpMoveResultObject, 3);
  e.field_get(kOpIget, 4, 3, "Landroid/graphics/Paint$FontMetrics;",
              "ascent", "F");
  e.move_reg(17, 4, false);
  // ---- 面板底：圆角卡片 ----
  // 先整画布清透明（TRANSLUCENT surface；不清则旧帧直角底残留在
  // 四角，圆角出不来），再画圆角矩形。半径 12dp（= 内边距 12dp：
  // 内容起于距边 12dp 内，圆角曲线永不裁文字；AsterUI/HuxerUI 的
  // debug 面板本身是直角，无参照值）。底色 0xF711161F 不变。
  // drawColor(int, PorterDuff$Mode)：v2=0（透明），v3=CLEAR。
  e.const_int(2, 0);
  e.sget_object(3, "Landroid/graphics/PorterDuff$Mode;", "CLEAR",
                "Landroid/graphics/PorterDuff$Mode;");
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Canvas;", "drawColor",
           "(ILandroid/graphics/PorterDuff$Mode;)V", {1, 2, 3});
  // 圆角矩形调用窗口 v1..v8 须连续：v7=pad、v8=scaledDensity 是持久
  // 值，先溢到 v21/v22（draw_card 之前未用），画完恢复。画笔复用
  // card_detail（每次用前都 setColor，复用安全；抗锯齿已开）。
  e.move_reg(21, 7, false);   // 溢出 pad
  e.move_reg(22, 8, false);   // 溢出 scaledDensity
  e.field_get(kOpIget, 2, 0, ad, "__td_dbg_density", "F");  // v2=密度
  e.const_float(5, 208.0f);
  e.binop(kOpMulFloat, 5, 5, 2);   // v5 = 下 = 208 * density
  e.const_float(6, 12.0f);
  e.binop(kOpMulFloat, 6, 6, 2);   // v6 = rx = 12 * density
  e.field_get(kOpIgetObject, 3, 0, ad, "__td_dbg_paint_card_detail",
              "Landroid/graphics/Paint;");
  e.const_int(4, static_cast<int32_t>(0xF711161Fu));
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;", "setColor",
           "(I)V", {3, 4});
  e.move_reg(8, 3, true);    // v8 = 面板底画笔
  e.const_float(2, 0.0f);     // v2 = 左
  e.const_float(3, 0.0f);     // v3 = 上
  e.move_reg(4, 20, false);   // v4 = 右 = panel_w
  e.move_reg(7, 6, false);    // v7 = ry = rx
  e.invoke_range(kOpInvokeVirtualRange, "Landroid/graphics/Canvas;",
                 "drawRoundRect", "(FFFFFFLandroid/graphics/Paint;)V", 1, 8);
  e.move_reg(7, 21, false);   // 恢复 pad
  e.move_reg(8, 22, false);   // 恢复 scaledDensity
  // ---- 头部：绿点 ----
  // dot rect：左=pad，上=centerY-dot/2，右=pad+dot，下=centerY+dot/2；
  // 画笔复用 LIVE 画笔（同为绿色 0xFF43D17D）。
  e.const_float(2, 0.5f);
  e.binop(kOpMulFloat, 2, 26, 2);  // v2 = dot/2
  e.binop(kOpSubFloat, 3, 25, 2);  // v3 = 上
  e.binop(kOpAddFloat, 5, 25, 2);  // v5 = 下
  e.binop(kOpAddFloat, 4, 7, 26);  // v4 = 右 = pad + dot
  e.move_reg(2, 7, false);         // v2 = 左 = pad
  e.field_get(kOpIgetObject, 6, 0, ad, "__td_dbg_paint_live",
              "Landroid/graphics/Paint;");
  e.invoke_range(kOpInvokeVirtualRange, "Landroid/graphics/Canvas;",
                 "drawRect", "(FFFFLandroid/graphics/Paint;)V", 1, 6);
  // ---- 头部：标题 + LIVE（量宽 + 右对齐 + 缩字/截断硬规则） ----
  // titleX = pad + dot + gap → v27；标题串常驻 v3：v3 在到达
  // drawText 的全部路径上恒为 String（D-INT-116：旧写法用 v3 算
  // sum（float），fit 路在合并点带 float、截断路带 String，v3 成
  // Conflict，ART 在 drawText 处报 VerifyError）。sum、缩字临时
  // 与 pad+dot 临时一律走 v4（v4 在此处已死；截断路的 avail 也是
  // float，两路合并不冲突）。
  e.binop(kOpAddFloat, 4, 7, 26);   // pad + dot
  e.binop(kOpAddFloat, 27, 4, 9);   // titleX
  // liveW = measureText(LIVE 画笔, "LIVE") → v4
  e.field_get(kOpIgetObject, 2, 0, ad, "__td_dbg_paint_live",
              "Landroid/graphics/Paint;");
  e.const_string(3, "LIVE");
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;", "measureText",
           "(Ljava/lang/String;)F", {2, 3});
  e.move_result(kOpMoveResult, 4);
  // liveX = panel_w - pad - liveW → v28
  e.binop(kOpSubFloat, 28, 20, 7);
  e.binop(kOpSubFloat, 28, 28, 4);
  // titleW = measureText(标题画笔, "TieDirect Performance") → v6
  e.field_get(kOpIgetObject, 2, 0, ad, "__td_dbg_paint_title",
              "Landroid/graphics/Paint;");
  e.const_string(3, "TieDirect Performance");
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;", "measureText",
           "(Ljava/lang/String;)F", {2, 3});
  e.move_result(kOpMoveResult, 6);
  // sum = titleX + titleW + gap；sum <= liveX → 画标题（14sp）
  // D-INT-116：sum 走 v4（见上，v3 恒为标题串）。
  e.binop(kOpAddFloat, 4, 27, 6);
  e.binop(kOpAddFloat, 4, 4, 9);
  e.binop(kOpCmplFloat, 2, 4, 28);  // v2 = cmp(sum, liveX)
  uint32_t title_fit_off = e.branch21t(kOpIfLez, 2);
  // 缩字到 12sp，重测
  e.field_get(kOpIgetObject, 2, 0, ad, "__td_dbg_paint_title",
              "Landroid/graphics/Paint;");
  e.const_float(4, 12.0f);
  e.binop(kOpMulFloat, 4, 4, 8);  // 12 * scaledDensity
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;", "setTextSize",
           "(F)V", {2, 4});
  e.const_string(3, "TieDirect Performance");
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;", "measureText",
           "(Ljava/lang/String;)F", {2, 3});
  e.move_result(kOpMoveResult, 6);
  e.binop(kOpAddFloat, 4, 27, 6);
  e.binop(kOpAddFloat, 4, 4, 9);
  e.binop(kOpCmplFloat, 2, 4, 28);
  uint32_t title_fit2_off = e.branch21t(kOpIfLez, 2);
  // 仍放不下：截断标题（ellipsize，avail = liveX - gap - titleX）
  e.binop(kOpSubFloat, 4, 28, 9);   // liveX - gap
  e.binop(kOpSubFloat, 4, 4, 27);   // avail → v4
  e.new_instance(2, "Landroid/text/TextPaint;");
  e.field_get(kOpIgetObject, 5, 0, ad, "__td_dbg_paint_title",
              "Landroid/graphics/Paint;");
  e.invoke(kOpInvokeDirect, "Landroid/text/TextPaint;", "<init>",
           "(Landroid/graphics/Paint;)V", {2, 5});
  e.sget_object(5, "Landroid/text/TextUtils$TruncateAt;", "END",
                "Landroid/text/TextUtils$TruncateAt;");
  e.const_string(3, "TieDirect Performance");
  e.invoke(kOpInvokeStatic, "Landroid/text/TextUtils;", "ellipsize",
           "(Ljava/lang/CharSequence;Landroid/text/TextPaint;F"
           "Landroid/text/TextUtils$TruncateAt;)"
           "Ljava/lang/CharSequence;",
           {3, 2, 4, 5});
  e.move_result(kOpMoveResultObject, 6);
  e.invoke(kOpInvokeInterface, "Ljava/lang/CharSequence;", "toString",
           "()Ljava/lang/String;", {6});
  e.move_result(kOpMoveResultObject, 6);  // v6 = 截断后标题串
  e.move_reg(3, 6, true);  // v3 = 标题串（截断路；fit 路 v3 已是原串）
  uint32_t title_draw_pc = static_cast<uint32_t>(e.code.size());
  e.patch_branch(title_fit_off, title_draw_pc);
  e.patch_branch(title_fit2_off, title_draw_pc);
  // 画标题：基线 = headerCenterY - (ascent+descent)/2（标题画笔）
  e.field_get(kOpIgetObject, 2, 0, ad, "__td_dbg_paint_title",
              "Landroid/graphics/Paint;");
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;",
           "getFontMetrics",
           "()Landroid/graphics/Paint$FontMetrics;", {2});
  e.move_result(kOpMoveResultObject, 4);
  e.field_get(kOpIget, 5, 4, "Landroid/graphics/Paint$FontMetrics;",
              "ascent", "F");
  e.field_get(kOpIget, 6, 4, "Landroid/graphics/Paint$FontMetrics;",
              "descent", "F");
  e.binop(kOpAddFloat, 5, 5, 6);   // ascent + descent
  e.const_float(6, 0.5f);
  e.binop(kOpMulFloat, 5, 5, 6);   // (ascent+descent)/2
  e.binop(kOpSubFloat, 4, 25, 5);  // v4 = 基线
  e.move_reg(5, 27, false);        // v5 = 标题 x
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Canvas;", "drawText",
           "(Ljava/lang/String;FFLandroid/graphics/Paint;)V",
           {1, 3, 5, 4, 2});
  // 画 LIVE：右对齐，基线同款公式（LIVE 画笔）
  e.field_get(kOpIgetObject, 2, 0, ad, "__td_dbg_paint_live",
              "Landroid/graphics/Paint;");
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;",
           "getFontMetrics",
           "()Landroid/graphics/Paint$FontMetrics;", {2});
  e.move_result(kOpMoveResultObject, 3);
  e.field_get(kOpIget, 4, 3, "Landroid/graphics/Paint$FontMetrics;",
              "ascent", "F");
  e.field_get(kOpIget, 5, 3, "Landroid/graphics/Paint$FontMetrics;",
              "descent", "F");
  e.binop(kOpAddFloat, 4, 4, 5);
  e.const_float(5, 0.5f);
  e.binop(kOpMulFloat, 4, 4, 5);
  e.binop(kOpSubFloat, 5, 25, 4);  // v5 = 基线
  e.const_string(6, "LIVE");
  e.move_reg(3, 28, false);        // v3 = LIVE x
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Canvas;", "drawText",
           "(Ljava/lang/String;FFLandroid/graphics/Paint;)V",
           {1, 6, 3, 5, 2});
  // ---- 四卡 ----
  draw_card(7, 12, "FPS", static_cast<int32_t>(0xFF43D17Du), 0);
  draw_card(11, 12, "FRAME", static_cast<int32_t>(0xFF5C9EFFu), 1);
  draw_card(7, 13, "BLIT", static_cast<int32_t>(0xFFFFB74Du), 2);
  draw_card(11, 13, "CMDS", static_cast<int32_t>(0xFFBA84FFu), 3);
  // ---- 脚注："Blit --% / <W> x <H>"（窗口像素宽高）----
  // D-INT-117：idx_reg 须 < 16——const/4 的目标寄存器是 11n 的 4 位
  // 位域，≥16 会被静默截断（且高位漏进字面量位域）。旧 idx_reg=24
  // 被写成 v8、字面量 0 被改成 1，aput 下标读到 float v24，ART 在
  // 0x297/0x29e 拒载；0296 第一格索引实发 1（应为 0），footer 会是
  // "null x <H>"。现 idx_reg=8：v8=scaledDensity 在脚注处已死
  // （其后只读 v1/v2/v3/v4/v5/v6/v21），const/4 目标与字面量皆正。
  e.field_get(kOpIget, 2, 0, ad, "__td_dbg_win_w", "I");
  e.field_get(kOpIget, 3, 0, ad, "__td_dbg_win_h", "I");
  e.format_string("Blit --%% / %d x %d", {2, 3}, 4, 5, 6, 8, 21);
  // 脚注基线 = footerCenterY - (ascent+descent)/2（footer 画笔）；
  // footerCenterY = footer_y + 7*density，7*density = pad * 7/12。
  e.const_float(2, 0.58333333f);
  e.binop(kOpMulFloat, 2, 7, 2);   // v2 = 7 * density
  e.binop(kOpAddFloat, 2, 14, 2);  // v2 = footerCenterY
  e.field_get(kOpIgetObject, 3, 0, ad, "__td_dbg_paint_footer",
              "Landroid/graphics/Paint;");
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Paint;",
           "getFontMetrics",
           "()Landroid/graphics/Paint$FontMetrics;", {3});
  e.move_result(kOpMoveResultObject, 4);
  e.field_get(kOpIget, 5, 4, "Landroid/graphics/Paint$FontMetrics;",
              "ascent", "F");
  e.field_get(kOpIget, 6, 4, "Landroid/graphics/Paint$FontMetrics;",
              "descent", "F");
  e.binop(kOpAddFloat, 5, 5, 6);
  e.const_float(6, 0.5f);
  e.binop(kOpMulFloat, 5, 5, 6);
  e.binop(kOpSubFloat, 4, 2, 5);  // v4 = 基线
  e.move_reg(3, 21, true);        // v3 = 脚注串
  e.move_reg(5, 7, false);        // v5 = x = pad
  e.field_get(kOpIgetObject, 6, 0, ad, "__td_dbg_paint_footer",
              "Landroid/graphics/Paint;");
  e.invoke(kOpInvokeVirtual, "Landroid/graphics/Canvas;", "drawText",
           "(Ljava/lang/String;FFLandroid/graphics/Paint;)V",
           {1, 3, 5, 4, 6});
  // 面板不旋转、无 save，故无 restore（缎带的 save/restore 只为旋转）。
  // holder 首尾各读一次（v0=this，v2=holder 临时）。
  e.field_get(kOpIgetObject, 2, 0, ad, "__td_dbg_panel_holder",
              "Landroid/view/SurfaceHolder;");
  e.invoke(kOpInvokeInterface, "Landroid/view/SurfaceHolder;",
           "unlockCanvasAndPost", "(Landroid/graphics/Canvas;)V", {2, 1});
  uint32_t end_pc = static_cast<uint32_t>(e.code.size());
  e.code.push_back(kOpReturnVoid);
  e.patch_branch(null_off, end_pc);
  return m;
}

// ---- S4-DBG-6：帧采样（Choreographer.FrameCallback） ----
// 每帧：intervalMs = now - prev（SystemClock.uptimeMillis，毫秒）；
// 更新 frame_last/frame_max/total_frames/win_frames；满 1 秒窗口时
// fps = win_frames、frame_max_last = frame_max、窗口复位，展开时
// DEX 侧直接画面板（drawDebugPanel）并拼 "dbg fps=…" 行走
// nativeOnDebugLog（S4-SF-1；收起时不画、不拼行）；未满窗口时直接
// 重挂（FRAME 卡的值是 1 秒窗口的 frame_max_last，不再每帧刷新）；
// 末尾重挂回调。首帧只记时间、不算间隔。BLIT/CMDS 在 TieDirect 侧
// 无可测等价物，保持 "--"（AsterUI 自身在无帧时亦用 "--"/"Idle" 兜底）。
// 寄存器：v7=this，v8-v9=frameTimeNanos（未用）；v0-v1=nowMs（宽）；
// v2-v3=临时宽；v4/v5=临时 int；v6=临时（cmp 结果/Choreographer）。
// outs_size=4（最大 4 参：旧 nativeOnDebugFrame；现 drawDebugPanel
// 为 3 参、String.format 为 2 参，仍 ≤ 4）。
CarrierMethod build_debug_do_frame(const std::string& activity_desc,
                                   uint32_t debug_line) {
  CarrierMethod m;
  m.name = "doFrame";
  m.descriptor = "(J)V";
  m.access_flags = kAccPublic;
  m.registers_size = 10;
  m.ins_size = 3;
  m.outs_size = 4;
  m.debug_line = debug_line;
  DbgEmitter e(m);
  const std::string& ad = activity_desc;
  // nowMs = SystemClock.uptimeMillis() → v0-v1
  e.invoke(kOpInvokeStatic, "Landroid/os/SystemClock;", "uptimeMillis",
           "()J", {});
  e.move_result(kOpMoveResultWide, 0);
  // prev = this.__td_dbg_prev_ms → v2-v3；prev==0 → 首帧
  e.field_get(kOpIgetWide, 2, 7, ad, "__td_dbg_prev_ms", "J");
  e.const_wide16(4, 0);  // v4-v5 = 0
  e.binop(kOpCmpLong, 6, 2, 4);  // v6 = cmp(prev, 0)
  uint32_t first_off = e.branch21t(kOpIfEqz, 6);
  // intervalMs = (int)(now - prev)
  e.binop(kOpSubLong, 2, 0, 2);  // v2-v3 = now - prev
  e.convert(kOpLongToInt, 4, 2);  // v4 = intervalMs
  e.field_put(kOpIputWide, 0, 7, ad, "__td_dbg_prev_ms", "J");
  e.field_put(kOpIput, 4, 7, ad, "__td_dbg_frame_last", "I");
  // total_frames++
  e.field_get(kOpIget, 5, 7, ad, "__td_dbg_total_frames", "I");
  e.const_int(6, 1);
  e.binop(kOpAddInt, 5, 5, 6);
  e.field_put(kOpIput, 5, 7, ad, "__td_dbg_total_frames", "I");
  // frame_max = max(frame_max, intervalMs)
  e.field_get(kOpIget, 5, 7, ad, "__td_dbg_frame_max", "I");
  uint32_t skip_max_off = e.branch22t(kOpIfGe, 5, 4);
  e.field_put(kOpIput, 4, 7, ad, "__td_dbg_frame_max", "I");
  uint32_t skip_max_pc = static_cast<uint32_t>(e.code.size());
  e.patch_branch(skip_max_off, skip_max_pc);
  // win_frames++
  e.field_get(kOpIget, 5, 7, ad, "__td_dbg_win_frames", "I");
  e.const_int(6, 1);
  e.binop(kOpAddInt, 5, 5, 6);
  e.field_put(kOpIput, 5, 7, ad, "__td_dbg_win_frames", "I");
  // elapsed = now - win_start；若 <1000ms → 直接到共享重挂
  e.field_get(kOpIgetWide, 2, 7, ad, "__td_dbg_win_start", "J");
  e.binop(kOpSubLong, 2, 0, 2);  // v2-v3 = now - win_start
  e.const_wide16(4, 1000);       // v4-v5 = 1000
  e.binop(kOpCmpLong, 6, 2, 4);  // v6 = cmp(elapsed, 1000)
  uint32_t upd_off = e.branch21t(kOpIfLtz, 6);
  // ---- 窗口结束：fps = win_frames；frame_max_last = frame_max ----
  e.field_get(kOpIget, 4, 7, ad, "__td_dbg_win_frames", "I");
  e.field_put(kOpIput, 4, 7, ad, "__td_dbg_fps", "I");
  e.field_get(kOpIget, 4, 7, ad, "__td_dbg_frame_max", "I");
  e.field_put(kOpIput, 4, 7, ad, "__td_dbg_frame_max_last", "I");
  e.field_put(kOpIputWide, 0, 7, ad, "__td_dbg_win_start", "J");
  e.const_int(4, 0);
  e.field_put(kOpIput, 4, 7, ad, "__td_dbg_win_frames", "I");
  e.field_put(kOpIput, 4, 7, ad, "__td_dbg_frame_max", "I");
  // S4-SF-1：窗口结束且展开时 DEX 侧直接画面板（drawDebugPanel，
  // 参 fps/frame_max_last）并拼诊断行 "dbg fps=%d frame_max=%d ms"
  // 走 nativeOnDebugLog；收起时不画、不拼行。FRAME 卡的值仍是 1 秒
  // 窗口的 frame_max_last。v4=fps、v5=frame_max_last（绘制与日志
  // 参数，日志临时 v0–v3 不改 v4/v5）；v6 在此段为空闲（cmp 结果已
  // 用完，复用作日志结果临时）。
  e.field_get(kOpIget, 4, 7, ad, "__td_dbg_fps", "I");
  e.field_get(kOpIget, 5, 7, ad, "__td_dbg_frame_max_last", "I");
  e.field_get(kOpIgetBoolean, 6, 7, ad, "__td_dbg_expanded", "Z");
  uint32_t skip_draw_off = e.branch21t(kOpIfEqz, 6);
  e.invoke(kOpInvokeDirect, ad, "drawDebugPanel", "(II)V", {7, 4, 5});
  // D-INT-98：校验项 143 是线性扫描（定义支配使用），v0–v1 为宽值
  // now（首帧块的 iput-wide 仍以它为操作数），绝不能复作窄值临时。
  // 日志临时取已死的 v2/v3（elapsed 宽值已死）、v6（cmp 已死）与
  // 从未读的入参 v8–v9（frameTimeNanos）；参数 v4/v5 不动。
  e.log_format("dbg fps=%d frame_max=%d ms", {4, 5}, ad, 2, 3, 6, 8, 9);
  uint32_t skip_draw_pc = static_cast<uint32_t>(e.code.size());
  e.patch_branch(skip_draw_off, skip_draw_pc);
  // 主路跳过首帧块，到共享重挂（return 须为最后一条指令，
  // 校验项 63：首帧块不得排在 return 之后）。
  uint32_t repost_goto_off = e.goto16();
  // ---- L_first：首帧只记时间，不算间隔；落入共享重挂 ----
  uint32_t first_pc = static_cast<uint32_t>(e.code.size());
  e.patch_branch(first_off, first_pc);
  e.field_put(kOpIputWide, 0, 7, ad, "__td_dbg_prev_ms", "J");
  e.field_put(kOpIputWide, 0, 7, ad, "__td_dbg_win_start", "J");
  // ---- 共享重挂 + 出口（单出口，校验项 63）----
  uint32_t repost_pc = static_cast<uint32_t>(e.code.size());
  e.invoke(kOpInvokeStatic, "Landroid/view/Choreographer;", "getInstance",
           "()Landroid/view/Choreographer;", {});
  e.move_result(kOpMoveResultObject, 6);
  e.invoke(kOpInvokeVirtual, "Landroid/view/Choreographer;",
           "postFrameCallback",
           "(Landroid/view/Choreographer$FrameCallback;)V", {6, 7});
  e.code.push_back(kOpReturnVoid);
  e.patch_branch(repost_goto_off, repost_pc);
  e.patch_branch(upd_off, repost_pc);  // 未满窗口：直接到共享重挂
  return m;
}

// ---- D-75 H4：UI 恢复唤醒 tick（java/lang/Runnable.run） ----
// 载体 Activity 类自身实现 Runnable（S4-D75-2 (a)；debug 标识的
// 接口先例同款）；run() 体为调 nativeOnUiResume() 后 return，
// native 侧（td_on_ui_resume）排空 UI 恢复队列并打 tick 日志。
// 寄存器：v0=this（唯一寄存器）；invoke-static 0 参，故
// outs_size=0（校验项 139：invoke 实参个数不得超过 outs_size，
// 0 参即 0）。单出口：return-void 为末指令。
CarrierMethod build_d75_run(const std::string& activity_desc,
                            uint32_t debug_line) {
  CarrierMethod m;
  m.name = "run";
  m.descriptor = "()V";
  m.access_flags = kAccPublic;
  m.registers_size = 1;
  m.ins_size = 1;
  m.outs_size = 0;
  m.debug_line = debug_line;
  DbgEmitter e(m);
  e.invoke(kOpInvokeStatic, activity_desc, "nativeOnUiResume", "()V", {});
  e.code.push_back(kOpReturnVoid);
  return m;
}

// ---- D-INT-80：android.app.Activity 载体包装方法体 ----
// Activity 模式下用户定义的生命周期覆写在 attach_synthetic_classes
// 里改名（onCreate → onCreate$td 等），此处生成真正覆写同名方法的
// 包装体。引用全走 fixup（D-INT-63）。has_user_body 由 fill 循环按
// 类内是否存在 "<名>$td" 方法判定（attach 已跑完，改名后的方法已
// 在类内）。
// D-INT-82：包装体必调一次 super.<名>，再调用户体（若有）——
// Activity 的 onCreate/onStart/onDestroy 都有 mCalled 检查，漏调即
// SuperNotCalledException（真机 D-INT-82）。旧版是“用户体或 super
// 二选一”，有用户体时谁也不调 super；用户体内的 super 又被
// attach_synthetic_classes 去掉（校验项 66：invoke-super 要求调用
// 方与目标同名同 proto，<名>$td 并不覆写 <名>），故包装体是 super
// 的唯一调用处。顺序：onCreate 是原生初始化在先、super 在中、用户
// 体在后；onStart/onDestroy 是 super 在先、用户体在后、native 在后。

// onCreate 包装：const-string 库名 → System.loadLibrary →
// nativeOnActivityCreate(this) → super.onCreate → 用户体
// onCreate$td（有）→ setupDebugSurface（debug 构建时，D-INT-95）。
// 寄存器：v0 = 库名字符串（临时），v1 = this，
// v2 = Bundle；registers_size=3、ins_size=2、outs_size=2。
CarrierMethod build_activity_on_create(const std::string& activity_desc,
                                       const std::string& super_desc,
                                       const std::string& so_name,
                                       bool has_user_body,
                                       uint32_t debug_line,
                                       bool debug_build = true) {
  CarrierMethod m;
  m.name = "onCreate";
  m.descriptor = "(Landroid/os/Bundle;)V";
  m.access_flags = kAccPublic;
  m.registers_size = 3;
  m.ins_size = 2;
  m.outs_size = 2;
  m.debug_line = debug_line;
  m.code = {reg11x(kOpConstString, 0), 0x0000,
            invoke_unit0(kOpInvokeStatic, 1, 0), 0x0000,
            invoke_unit2(0, 0, 0, 0),
            invoke_unit0(kOpInvokeStatic, 1, 0), 0x0000,
            invoke_unit2(1, 0, 0, 0),
            invoke_unit0(kOpInvokeSuper, 2, 0),
            0x0000, invoke_unit2(1, 2, 0, 0)};
  if (has_user_body) {
    m.code.push_back(invoke_unit0(kOpInvokeVirtual, 2, 0));
    m.code.push_back(0x0000);
    m.code.push_back(invoke_unit2(1, 2, 0, 0));
  }
  // D-INT-95：debug 构建时在用户体之后调 setupDebugSurface（标识挂在用户
  // 内容之上；无用户体时亦然）。正式版不调，onCreate 体与旧版一致。
  // D-INT-96：setupDebugSurface 是 private 方法（build_debug_setup_surface
  // 设 kAccPrivate），须用 invoke-direct（0x70）调；D-INT-95 误发
  // invoke-virtual（0x6e），ART 在类加载时报 VerifyError（invoke-
  // virtual can't be used on private method）、应用启动即崩。
  if (debug_build) {
    m.code.push_back(invoke_unit0(kOpInvokeDirect, 1, 0));
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method,
                                       static_cast<uint32_t>(m.code.size()),
                                       activity_desc, "setupDebugSurface",
                                       "()V", ""});
    m.code.push_back(0x0000);
    m.code.push_back(invoke_unit2(1, 0, 0, 0));
  }
  m.code.push_back(kOpReturnVoid);
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::String, 1,
                                     "", "", "", so_name});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 3,
                                     "Ljava/lang/System;", "loadLibrary",
                                     "(Ljava/lang/String;)V", ""});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 6,
                                     activity_desc, "nativeOnActivityCreate",
                                     "(Landroid/app/Activity;)V", ""});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 9,
                                     super_desc, "onCreate",
                                     "(Landroid/os/Bundle;)V", ""});
  if (has_user_body) {
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 12,
                                       activity_desc, "onCreate$td",
                                       "(Landroid/os/Bundle;)V", ""});
  }
  return m;
}

// S4-CF-N2 (a)：原生窗口（NativeActivity）载体 onCreate 包装：
// super.onCreate → getWindow().takeSurface(null) → 用户体
// onCreate$td（有）。takeSurface(null) 清 PhoneWindow 的
// mTakeSurfaceCallback，View 层级恢复自绘（D-INT-79 根因，探针
// 已真机证实；设计稿 §3.1–§3.2）。
// S4-CF-N4 (b)：takeSurface 之后、用户体之前再调一次
// getWindow().takeInputQueue(null)（同一 v0 Window、同一 v1 null
// 常量槽位——设计稿 §4.1 的“v3 null”是 §3.1 旧编号，D-84 已纠正
// 为 v1，见 DEVIATIONS.md D-84）。takeInputQueue(null) 后框架不
// 再把输入队列交给 native——onInputQueueCreated 永不到，输入改走
// View 分发（dispatchTouchEvent/dispatchKeyEvent 转发，见骨架与
// fill 循环的 CF-4 分支）。签名已按探针 DEX 独立核对：
// Landroid/view/Window;.takeInputQueue:(Landroid/view/InputQueue$Callback;)V
// （javac 17 + D8 + dexdump，见 CF-4 实施报告；D-INT-111 同款教训——
// 不得凭方法名推测嵌套类归属）。
// 寄存器（D-84：DEX ins 规则——ins 是最高的 ins_size 个寄存器，
// D-INT-81 同款；设计稿 §3.1 的 v1=this/v2=Bundle 编号按此纠正，
// 见 DEVIATIONS.md D-84）：v0 = Window（move-result-object）、
// v1 = null 常量、v2 = this（p0）、v3 = Bundle（p1）；
// registers_size=4、ins_size=2、outs_size=2。用户体在 takeSurface
// 与 takeInputQueue 之后、return-void 之前调（super 已调一次，用户体内的 super 已
// 由改名剥离，设计稿 §3.3）。
CarrierMethod build_native_on_create(const std::string& activity_desc,
                                     const std::string& super_desc,
                                     bool has_user_body,
                                     uint32_t debug_line,
                                     bool debug_build = true) {
  CarrierMethod m;
  m.name = "onCreate";
  m.descriptor = "(Landroid/os/Bundle;)V";
  m.access_flags = kAccPublic;
  m.registers_size = 4;
  m.ins_size = 2;
  m.outs_size = 2;
  m.debug_line = debug_line;
  m.code = {invoke_unit0(kOpInvokeSuper, 2, 0),
            0x0000, invoke_unit2(2, 3, 0, 0),
            invoke_unit0(kOpInvokeVirtual, 1, 0),
            0x0000, invoke_unit2(2, 0, 0, 0),
            reg11x(kOpMoveResultObject, 0),
            const4_unit0(1, 0),
            invoke_unit0(kOpInvokeVirtual, 2, 0),
            0x0000, invoke_unit2(0, 1, 0, 0),
            // S4-CF-N4 (b)：takeInputQueue(null)，与 takeSurface
            // 同一 {v0, v1}（Window、null）。
            invoke_unit0(kOpInvokeVirtual, 2, 0),
            0x0000, invoke_unit2(0, 1, 0, 0)};
  if (has_user_body) {
    m.code.push_back(invoke_unit0(kOpInvokeVirtual, 2, 0));
    m.code.push_back(0x0000);
    m.code.push_back(invoke_unit2(2, 3, 0, 0));
  }
  // S4-DBG-8：debug 构建时在用户体之后调 setupDebugSurface（标识挂
  // 在用户内容之上；无用户体时亦然）。正式版不调。private 方法须用
  // invoke-direct（D-INT-96）；this 在 v2（D-84 的 ins 布局）。
  if (debug_build) {
    m.code.push_back(invoke_unit0(kOpInvokeDirect, 1, 0));
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method,
                                       static_cast<uint32_t>(m.code.size()),
                                       activity_desc, "setupDebugSurface",
                                       "()V", ""});
    m.code.push_back(0x0000);
    m.code.push_back(invoke_unit2(2, 0, 0, 0));
  }
  m.code.push_back(kOpReturnVoid);
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 1,
                                     super_desc, "onCreate",
                                     "(Landroid/os/Bundle;)V", ""});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 4,
                                     "Landroid/app/Activity;", "getWindow",
                                     "()Landroid/view/Window;", ""});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 9,
                                     "Landroid/view/Window;", "takeSurface",
                                     "(Landroid/view/SurfaceHolder$Callback2;)V",
                                     ""});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 12,
                                     "Landroid/view/Window;", "takeInputQueue",
                                     "(Landroid/view/InputQueue$Callback;)V",
                                     ""});
  if (has_user_body) {
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 15,
                                       activity_desc, "onCreate$td",
                                       "(Landroid/os/Bundle;)V", ""});
  }
  return m;
}

// onStart 包装：super.onStart → 用户体 onStart$td（有）→
// iget-wide mNativeHandle → nativeOnStart(handle)。D-INT-82：与
// onCreate 同款——旧版“用户体或 super 二选一”，有用户体时漏调
// super.onStart（mCalled 检查同款崩溃）。寄存器：v0-v1 =
// handle，v2 = this；registers_size=3、ins_size=1、outs_size=2。
CarrierMethod build_activity_on_start(const std::string& activity_desc,
                                      const std::string& super_desc,
                                      bool has_user_body,
                                      uint32_t debug_line) {
  CarrierMethod m;
  m.name = "onStart";
  m.descriptor = "()V";
  m.access_flags = kAccPublic;
  m.registers_size = 3;
  m.ins_size = 1;
  m.outs_size = 2;
  m.debug_line = debug_line;
  m.code = {invoke_unit0(kOpInvokeSuper, 1, 0),
            0x0000, invoke_unit2(2, 0, 0, 0)};
  if (has_user_body) {
    m.code.push_back(invoke_unit0(kOpInvokeVirtual, 1, 0));
    m.code.push_back(0x0000);
    m.code.push_back(invoke_unit2(2, 0, 0, 0));
  }
  m.code.push_back(field22c_unit0(kOpIgetWide, 0, 2));
  m.code.push_back(0x0000);
  m.code.push_back(invoke_unit0(kOpInvokeStatic, 2, 0));
  m.code.push_back(0x0000);
  m.code.push_back(invoke_unit2(0, 1, 0, 0));
  m.code.push_back(kOpReturnVoid);
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 1,
                                     super_desc, "onStart", "()V", ""});
  if (has_user_body) {
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 4,
                                       activity_desc, "onStart$td", "()V",
                                       ""});
  }
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Field,
                                     static_cast<uint32_t>(has_user_body ? 7
                                                                         : 4),
                                     activity_desc, "mNativeHandle", "J",
                                     ""});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method,
                                     static_cast<uint32_t>(has_user_body ? 9
                                                                         : 6),
                                     activity_desc, "nativeOnStart", "(J)V",
                                     ""});
  return m;
}

// onDestroy 包装：super.onDestroy → 用户体 onDestroy$td（有）→
// nativeOnDestroy(this)。D-INT-82：与 onCreate 同款（旧版“用户体或
// super 二选一”漏调 super.onDestroy）。
// S4-DBG-9：包装体不再有 debug 调用——SurfaceView 没有 WindowLeaked
// （那是 Dialog 窗的病）：surface 随 View 树销毁，框架保证
// surfaceDestroyed 在窗口销毁前调到；td_on_destroy 是第二道防线。
// 只用 this（v0）；registers_size=1、ins_size=1、outs_size=1。
// fixup 下标按推入顺序现算（与 DbgEmitter 的约定一致：先推指令首码
// 元，再以当前 code.size() 为占位下标）。
CarrierMethod build_activity_on_destroy(const std::string& activity_desc,
                                        const std::string& super_desc,
                                        bool has_user_body,
                                        uint32_t debug_line) {
  CarrierMethod m;
  m.name = "onDestroy";
  m.descriptor = "()V";
  m.access_flags = kAccPublic;
  m.registers_size = 1;
  m.ins_size = 1;
  m.outs_size = 1;
  m.debug_line = debug_line;
  m.code.push_back(invoke_unit0(kOpInvokeSuper, 1, 0));
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method,
                                     static_cast<uint32_t>(m.code.size()),
                                     super_desc, "onDestroy", "()V", ""});
  m.code.push_back(0x0000);
  m.code.push_back(invoke_unit2(0, 0, 0, 0));
  if (has_user_body) {
    m.code.push_back(invoke_unit0(kOpInvokeVirtual, 1, 0));
    m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method,
                                       static_cast<uint32_t>(m.code.size()),
                                       activity_desc, "onDestroy$td", "()V",
                                       ""});
    m.code.push_back(0x0000);
    m.code.push_back(invoke_unit2(0, 0, 0, 0));
  }
  m.code.push_back(invoke_unit0(kOpInvokeStatic, 1, 0));
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method,
                                     static_cast<uint32_t>(m.code.size()),
                                     activity_desc, "nativeOnDestroy",
                                     "(Landroid/app/Activity;)V", ""});
  m.code.push_back(0x0000);
  m.code.push_back(invoke_unit2(0, 0, 0, 0));
  m.code.push_back(kOpReturnVoid);
  return m;
}

// dispatchTouchEvent / dispatchKeyEvent 覆写（同形，事件类型不同）：
// iget-wide mNativeHandle → nativeOn*Event(handle, event) → 结果为 0
// （无 .t 处理块）则跳过 super 直接返回，否则调 super.dispatch*Event
// 并返回其结果。寄存器：v0-v1 = handle，v2 = 结果，v3 = this，
// v4 = 事件；registers_size=5、ins_size=2、outs_size=3。
// D-INT-81：DEX 规定 ins 必须是最高的 ins_size 个寄存器
// （this = registers_size - ins_size = v3，事件 = v4）；结果须用
// 局部寄存器 v2。旧版把 this 写成 v2（入口时未定义的局部寄存器），
// ART 在 [0x0] 首条 iget 即报 VerifyError、拒载整个类。
// 单一出口（自验项 32：return 须是末指令）：if-eqz 在 code[6]，
// native 返回 0（无 .t 处理块）时跳到 code[12] 的 return，偏移 =
// 12 - 6 = 6；非零（有处理块）时落到 code[8] 调 super。
// D-INT-115：此前此处用的是 if-nez（0x39）——if-nez 在 v2 != 0 时
// 分支，与注释所称的“0 跳 return、非零调 super”正好相反，
// shipped 代码实际是“非零跳 return、0 调 super”，与设计稿 §4.3
// / S4-CF-N5 / R7 的契约相反；D-INT-114 (c) 对代码的读法是对的，
// 补轮称“if-nez 的分支条件是 v2 == 0”才是错的（if-nez 在 v2 != 0
// 时分支，if-eqz 才在 v2 == 0 时分支）。修法：改用 if-eqz（0x38），
// 代码与契约一致，契约本身不动；见 DEVIATIONS D-INT-115。
// D-INT-115 补：dispatch 探针只在 debug 构建时加（debug_build
// 门控，与 8 个 debug native 声明同款）。正式版（debug_build =
// false）不调探针——否则 fixup 会在 DEX 方法表里建
// nativeOnDebugDispatchProbe 引用、正式版 DEX 漏 1 条 debug 串
// （V-DBG-8 要求 0 条；dint115 首版打包时实测漏出，已修）。
CarrierMethod build_dispatch_method(const std::string& activity_desc,
                                    const std::string& super_desc,
                                    const std::string& name,
                                    const std::string& event_desc,
                                    const std::string& native_name,
                                    const std::string& native_desc,
                                    uint32_t debug_line,
                                    bool debug_build = true) {
  CarrierMethod m;
  m.name = name;
  m.descriptor = "(" + event_desc + ")Z";
  m.access_flags = kAccPublic;
  m.registers_size = 5;
  m.ins_size = 2;
  m.outs_size = 3;
  m.debug_line = debug_line;
  m.code = {field22c_unit0(kOpIgetWide, 0, 3), 0x0000,
            invoke_unit0(kOpInvokeStatic, 3, 0), 0x0000,
            invoke_unit2(0, 1, 4, 0), reg11x(kOpMoveResult, 2),
            branch21t_unit0(kOpIfEqz, 2), 6,
            invoke_unit0(kOpInvokeSuper, 2, 0), 0x0000,
            invoke_unit2(3, 4, 0, 0), reg11x(kOpMoveResult, 2),
            reg11x(kOpReturn, 2)};
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Field, 1,
                                     activity_desc, "mNativeHandle", "J",
                                     ""});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 3,
                                     activity_desc, native_name, native_desc,
                                     ""});
  m.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 9,
                                     super_desc, name, m.descriptor, ""});
  if (debug_build && name == "dispatchTouchEvent") {
    // D-INT-115：dispatch 探针——return 前调
    // nativeOnDebugDispatchProbe(this, event, super 返回值)，记 super
    // 返回值与缎带 View 屏上矩形/命中态（见 td_runtime.c）。[6] 的
    // if-eqz 分支目标仍是 [12]（现为探针 invoke，两路汇合于此）；
    // 探针为 void、不改 v2，返回语义与分发契约不变；按键分发不调。
    m.code.pop_back();  // [12] return → 由探针后的 return 取代
    m.code.push_back(invoke_unit0(kOpInvokeStatic, 3, 0));  // [12]
    m.code.push_back(0x0000);                               // [13]
    m.code.push_back(invoke_unit2(3, 4, 2, 0));             // [14]
    m.code.push_back(reg11x(kOpReturn, 2));                 // [15]
    m.ref_fixups.push_back(
        DexRefFixup{DexRefFixup::Kind::Method, 13, activity_desc,
                    "nativeOnDebugDispatchProbe",
                    "(Landroid/app/Activity;Landroid/view/MotionEvent;I)V",
                    ""});
  }
  return m;
}

bool needs_activity(const IrModule& ir) {
  for (const IrClass& cls : ir.classes) {
    for (const IrEventInfo& e : cls.events) {
      if (e.name == "申请权限完毕" || e.name == "获得返回数据") return true;
    }
  }
  for (const std::string& b : ir.binding_refs) {
    if (b.find("request_permission") != std::string::npos ||
        b.find("check_permission") != std::string::npos ||
        b.find("should_show_rationale") != std::string::npos ||
        // 桥第二批 E10（S4-E10）：组合发起 + 等待同样走 Activity 载体
        // （只调组合方法、不订阅事件的程序，事件表里没有 获得返回数据，
        // 全靠这条通道出 onActivityResult 转发；与
        // td_start_activity_for_result 同款）。
        b.find("bridge_next_activity_result") != std::string::npos ||
        // 第 3 段 W6：启动活动并等待返回同样走 Activity 载体。
        b.find("start_activity_for_result") != std::string::npos) {
      return true;
    }
  }
  // Stage-3 W3: synthetic classes / lifecycle overrides imply the
  // Activity (the app entry and the class-loader host); without it a
  // program using only anon classes / lifecycle overrides would get
  // no DEX at all.
  if (!ir.synthetic_classes.empty()) return true;
  for (const IrFunction& fn : ir.functions)
    if (fn.is_lifecycle_override) return true;
  return false;
}

bool needs_receiver(const IrModule& ir) {
  for (const IrClass& cls : ir.classes) {
    for (const IrEventInfo& e : cls.events) {
      if (e.name == "获得广播") return true;
    }
  }
  for (const std::string& b : ir.binding_refs) {
    if (b.find("register_receiver") != std::string::npos) return true;
  }
  return false;
}

// ---- 第 3 段 W5：新增载体模板类的触发（设计 §4.2） ----
// 主触发是 IR 事件表（W6 的新事件名，先行接入；W6 前无事件订阅即
// 不触发）；辅触发是绑定调用（用户代码调 setWebViewClient 等即需
// 对应载体类，即使尚未订阅事件）。
// 第 3 段 W10：第三触发是 `new` 载体类本身——用户代码写
// `new <包>.TieDirectWebViewClient()`（绑定表注入合成记录后可决议，
// 见 `src/binding/carrier_classes.h`）时，DEX 里须有该类，否则
// new-instance 指向不存在的类、真机报 NoClassDefFoundError。
// 只认末段简名（包名前缀不参与比对：同名用户类误触发只多生成一
// 个模板类，无冲突——模板类总在应用包下）。
bool has_event(const IrModule& ir, const std::string& name) {
  for (const IrClass& cls : ir.classes)
    for (const IrEventInfo& e : cls.events)
      if (e.name == name) return true;
  return false;
}
bool has_binding_ref(const IrModule& ir, const std::string& sub) {
  for (const std::string& b : ir.binding_refs)
    if (b.find(sub) != std::string::npos) return true;
  return false;
}
bool has_carrier_alloc(const IrModule& ir, const std::string& simple_name) {
  auto scan_fn = [&](const IrFunction& fn) {
    for (const IrBasicBlock& bb : fn.blocks)
      for (const IrInstruction& in : bb.instructions) {
        if (in.op != IrOp::Alloc) continue;
        std::string last = in.class_name;
        size_t dot = last.rfind('.');
        if (dot != std::string::npos) last = last.substr(dot + 1);
        size_t slash = last.rfind('/');
        if (slash != std::string::npos) last = last.substr(slash + 1);
        if (last == simple_name) return true;
      }
    return false;
  };
  for (const IrFunction& fn : ir.functions)
    if (scan_fn(fn)) return true;
  for (const IrCodeHolder& holder : ir.code_holders)
    for (const IrFunction& fn : holder.methods)
      if (scan_fn(fn)) return true;
  for (const IrSyntheticClass& sc : ir.synthetic_classes)
    for (const IrFunction& fn : sc.methods)
      if (scan_fn(fn)) return true;
  return false;
}
bool needs_webview_client(const IrModule& ir) {
  return has_event(ir, "网页加载完毕") || has_event(ir, "网页加载失败") ||
         has_binding_ref(ir, "setWebViewClient") ||
         has_carrier_alloc(ir, "TieDirectWebViewClient");
}
bool needs_webchrome_client(const IrModule& ir) {
  return has_event(ir, "网页加载进度") || has_event(ir, "网页脚本弹窗") ||
         has_binding_ref(ir, "setWebChromeClient") ||
         has_carrier_alloc(ir, "TieDirectWebChromeClient");
}
bool needs_tts_init_listener(const IrModule& ir) {
  return has_event(ir, "语音合成就绪") ||
         has_binding_ref(ir, "TextToSpeech") ||
         has_carrier_alloc(ir, "TieDirectTtsInitListener");
}
bool needs_tts_progress_listener(const IrModule& ir) {
  return has_event(ir, "语音朗读开始") || has_event(ir, "语音朗读完成") ||
         has_event(ir, "语音朗读失败") ||
         has_binding_ref(ir, "setOnUtteranceProgressListener") ||
         has_carrier_alloc(ir, "TieDirectTtsProgressListener");
}
bool needs_overlay_listener(const IrModule& ir) {
  return has_event(ir, "悬浮窗触摸") ||
         has_binding_ref(ir, "OnTouchListener") ||
         has_carrier_alloc(ir, "TieDirectOverlayListener");
}
bool has_js_interface(const IrModule& ir) {
  for (const IrFunction& fn : ir.functions)
    if (fn.is_js_interface) return true;
  return false;
}

// 按模板表建一个载体类骨架（方法体留空，fill 循环按
// forward_native_* 生成；native 方法由 make_native 建）。
void append_template_class(CarrierSet& skeleton, const std::string& prefix,
                           const TemplateClassDef& def, const IrModule& ir) {
  CarrierClass cls;
  cls.binary_name = prefix + "/" + def.simple_name;
  cls.super_name = def.super_name;
  if (def.interface_name[0] != '\0') cls.interfaces = {def.interface_name};
  cls.fields = {{"mNativeHandle", "J", kAccPrivate, false, 0, {}}};
  cls.methods.push_back(make_init(class_descriptor(def.super_name)));
  // 第 4 阶段 C13：任务事件通用转发 nativeOnTaskEvent(JIJ)V——每类
  // 只声明一次（各回调共用同一 native 方法，不按回调重复声明）；
  // 回调体末的转发调用由 build_forward_method 按 task_event_no 生成。
  bool has_task_forward = false;
  for (size_t i = 0; i < def.method_count; ++i)
    if (def.methods[i].task_event_no != 0) has_task_forward = true;
  for (size_t i = 0; i < def.method_count; ++i) {
    const TemplateMethodDef& d = def.methods[i];
    CarrierMethod m;
    m.name = d.name;
    m.descriptor = d.descriptor;
    m.access_flags = kAccPublic;
    m.calls_super = d.calls_super;
    m.forward_native_name = d.native_name;
    m.forward_native_descriptor = d.native_descriptor;
    m.task_event_no = d.task_event_no;
    if (d.event_name[0] != '\0') {
      HandlerLoc loc = find_handler_loc(ir, d.event_name);
      m.debug_line = loc.found ? loc.line : 1;
    } else {
      m.debug_line = 1;  // 模板自带行（设计 §2.7）
    }
    cls.methods.push_back(m);
    cls.methods.push_back(
        make_native(d.native_name, d.native_descriptor));
  }
  if (has_task_forward)
    cls.methods.push_back(
        make_native(kTaskEventNativeName, kTaskEventNativeDescriptor));
  skeleton.classes.push_back(cls);
}

// JS 接口方法允许的 Java 类型（第 3 段 W5，设计 §4.3：返回值与参数
// 只许 Java 基本类型、String、void——WebView 的 addJavascriptInterface
// 约束；对象/数组返回值报 TD-D-116）。
bool js_allowed_type(const std::string& desc, bool is_return) {
  if (desc == "V") return is_return;
  if (desc == "Z" || desc == "B" || desc == "S" || desc == "C" ||
      desc == "I" || desc == "J" || desc == "F" || desc == "D" ||
      desc == "Ljava/lang/String;") {
    return true;
  }
  return false;
}

// 按 IR 的 @JavascriptInterface 方法建 JS 接口载体类（设计 §4.3）：
// 每类一个 DEX 类（<包>/<类名>，mNativeHandle + <init>(J)V + 每个
// 标注方法一个带 RuntimeVisibleAnnotations 的转发方法）；无标注的
// 方法不进 DEX 类（不暴露给 JS）。失败记 TD-D-116/TD-D-121。
bool append_js_interface_classes(CarrierSet& skeleton, const IrModule& ir,
                                 const std::string& prefix,
                                 Diagnostics& diags) {
  // 按类分组（IR functions 已按 qualified_name 排序，分组即确定性）。
  std::map<std::string, std::vector<const IrFunction*>> by_class;
  for (const IrFunction& fn : ir.functions) {
    if (fn.is_js_interface) by_class[fn.class_name].push_back(&fn);
  }
  for (const auto& kv : by_class) {
    const std::string& class_name = kv.first;
    size_t dot = class_name.rfind('.');
    std::string simple =
        dot == std::string::npos ? class_name : class_name.substr(dot + 1);
    std::string binary = prefix + "/" + simple;
    for (const CarrierClass& c : skeleton.classes) {
      if (c.binary_name == binary) {
        diags.error("TD-D-121",
                    "JS 接口类与已有载体类重名：" + binary + "（不静默改名）",
                    SourceRange{});
        return false;
      }
    }
    CarrierClass cls;
    cls.binary_name = binary;
    cls.super_name = "java/lang/Object";
    cls.is_js_interface_class = true;
    cls.fields = {{"mNativeHandle", "J", kAccPrivate, false, 0, {}}};
    CarrierMethod init;
    init.name = "<init>";
    init.descriptor = "(J)V";
    init.access_flags = kAccPublic | kAccConstructor;
    init.debug_line = 1;
    cls.methods.push_back(init);
    for (const IrFunction* fn : kv.second) {
      // JS 接口方法须为实例方法（调在实例上；静态方法无实例可挂）。
      if (!fn->signature.has_this) {
        diags.error("TD-D-116",
                    "JS 接口方法须为实例方法：" + fn->qualified_name,
                    fn->range);
        return false;
      }
      // 描述符：跳过 params[0]（this），其余参数与返回值须为
      // Java 基本类型/String（void 只许作返回值）。
      std::string desc = "(";
      for (size_t i = 1; i < fn->params.size(); ++i) {
        std::string d = ir_type_descriptor(fn->params[i].type);
        if (!js_allowed_type(d, false)) {
          diags.error("TD-D-116",
                      "JS 接口方法参数类型不许：" + fn->qualified_name +
                          "（WebView 只接受 Java 基本类型/String 参数）",
                      fn->range);
          return false;
        }
        desc += d;
      }
      std::string ret = ir_type_descriptor(fn->signature.return_type);
      if (!js_allowed_type(ret, true)) {
        diags.error("TD-D-116",
                    "JS 接口方法返回值类型不许：" + fn->qualified_name +
                        "（WebView 只接受 Java 基本类型/String/void 返回值）",
                    fn->range);
        return false;
      }
      desc += ")";
      desc += ret;
      CarrierMethod m;
      m.name = fn->signature.name;
      m.descriptor = desc;
      m.access_flags = kAccPublic;
      m.debug_line =
          fn->range.begin.line == 0 ? 1 : fn->range.begin.line;
      m.annotations = {{kJsInterfaceAnnotation, 1}};
      m.forward_native_name = "nativeJs_" + m.name;
      m.forward_native_descriptor = "(J" + desc.substr(1);
      cls.methods.push_back(m);
      cls.methods.push_back(
          make_native(m.forward_native_name, m.forward_native_descriptor));
    }
    skeleton.classes.push_back(cls);
  }
  return true;
}

// 在绑定表里按超类链查找方法（第 3 段 W5）：先查 start_class 本身，
// 再沿 super_name 上行；接口候选另查其超接口。精确（名 + 描述符）
// 命中返回方法记录；只有名命中时置 name_found（区分 BND-134
// “方法缺失”与 TD-D-117“签名不一致”）。
const MethodInfo* find_platform_method_chain(
    const BindingTable& bindings, const std::string& start_class,
    const std::string& name, const std::string& descriptor,
    bool* name_found) {
  std::vector<std::string> work{start_class};
  std::set<std::string> seen;
  while (!work.empty()) {
    std::string cur = work.back();
    work.pop_back();
    if (!seen.insert(cur).second) continue;
    const ClassRecord* rec = bindings.find_class(cur);
    if (rec == nullptr) continue;
    for (const MethodInfo& m : rec->methods) {
      if (m.name != name) continue;
      *name_found = true;
      if (m.descriptor == descriptor) return &m;
    }
    if (!rec->super_name.empty()) work.push_back(rec->super_name);
    for (const std::string& iface : rec->interfaces)
      work.push_back(iface);
  }
  return nullptr;
}

// 载体类平台校验（第 3 段 W5，设计 §4.2 / §11 R9）：
//   TD-D-111  父类/接口不在绑定表；
//   BND-134   平台方法签名缺失（缺一行报一个）；
//   TD-D-117  平台方法在但描述符不一致（沿用 TD-D-110 的口径）。
// 任一失败即该载体类整类跳过（不静默缺类），其余类继续；返回 true
// 表示有类被跳过（调用方据此直接返回部分骨架 + 诊断，驱动层因
// has_errors 中止构建）。合成类/$Code 持有类不在此列（其父类与方法
// 由 HIR/IR 层把关）；JS 接口类只查父类存在，不查方法签名（其方法
// 是结绳方法，不是平台覆写）。
bool verify_carrier_platform(CarrierSet& skeleton, const IrModule& ir,
                             const BindingTable* bindings,
                             Diagnostics& diags) {
  if (bindings == nullptr) return false;
  // 平台校验只在加载了平台 android.jar 时适用：驱动仅在 --android-jar
  // 或声明了依赖时加载 jar；无 jar 时表里没有 java/lang/Object（第 2
  // 段行为即不做平台核对）。无平台锚点时跳过，不报 TD-D-111——否则无
  // jar 的既有构建（如 permission-demo）全被挡住（W5 全量回归曾因此
  // 失败 2 项：cli 的 new-permission-demo-builds 与 permission 的
  // test-perm-build-apk；同期另 3 项失败是 golden 未更新，见实现决策）。
  // jar 已加载但缺某类时仍正常报 TD-D-111。
  if (bindings->find_class("java/lang/Object") == nullptr) return false;
  auto is_generated = [&ir](const std::string& binary_name) {
    for (const IrSyntheticClass& sc : ir.synthetic_classes)
      if (synthetic_binary_name(sc.qualified_name) == binary_name)
        return true;
    for (const IrCodeHolder& h : ir.code_holders)
      if (synthetic_binary_name(h.qualified_name) == binary_name)
        return true;
    return false;
  };
  bool skipped = false;
  for (size_t i = 0; i < skeleton.classes.size();) {
    CarrierClass& cls = skeleton.classes[i];
    if (is_generated(cls.binary_name)) {
      ++i;
      continue;
    }
    bool bad = false;
    if (bindings->find_class(cls.super_name) == nullptr) {
      diags.error("TD-D-111",
                  "载体类 " + cls.binary_name + " 的父类 " + cls.super_name +
                      " 不在绑定表",
                  SourceRange{});
      bad = true;
    }
    for (const std::string& iface : cls.interfaces) {
      if (bindings->find_class(iface) == nullptr) {
        diags.error("TD-D-111",
                    "载体类 " + cls.binary_name + " 的接口 " + iface +
                        " 不在绑定表",
                    SourceRange{});
        bad = true;
      }
    }
    if (!bad && !cls.is_js_interface_class) {
      bool name_found = false;
      if (find_platform_method_chain(*bindings, cls.super_name, "<init>",
                                     "()V", &name_found) == nullptr) {
        diags.error("BND-134",
                    "平台方法签名缺失：" + cls.super_name + ".<init>()V",
                    SourceRange{});
        bad = true;
      }
      for (const CarrierMethod& m : cls.methods) {
        if (m.name == "<init>") continue;
        if ((m.access_flags & 0x100) != 0) continue;  // native 方法是我们自己的
        // D-INT-80: "<名>$td" 是 Activity 模式下改名让位的用户体
        // （attach_synthetic_classes），不是平台覆写——平台里本就
        // 没有该名方法，不核对。包装体（同名 onCreate/onStart/
        // onDestroy）仍正常核对。
        if (m.name.size() > 3 &&
            m.name.compare(m.name.size() - 3, 3, "$td") == 0)
          continue;
        // D-INT-95：setupDebugSurface 是编译器合成的 debug 标识方法
        // （private，只在 debug 构建的载体上生成），不是平台覆写——
        // 平台里本就没有该名方法，不核对；否则整类被擦除。
        // S4-DBG-8：dismissDebugDialogs 已删（Dialog 缎带改走
        // SurfaceView），豁免随之删除。
        // S4-SF-1：drawDebugRibbon/drawDebugPanel 同款合成 private
        // 方法，按名豁免。
        if (m.name == "setupDebugSurface" || m.name == "drawDebugRibbon" ||
            m.name == "drawDebugPanel")
          continue;
        bool ok = false;
        bool name_found_any = false;
        for (const std::string& iface : cls.interfaces) {
          bool nf = false;
          if (find_platform_method_chain(*bindings, iface, m.name,
                                         m.descriptor, &nf) != nullptr) {
            ok = true;
            break;
          }
          name_found_any = name_found_any || nf;
        }
        if (!ok) {
          bool nf = false;
          if (find_platform_method_chain(*bindings, cls.super_name, m.name,
                                         m.descriptor, &nf) != nullptr) {
            ok = true;
          } else {
            name_found_any = name_found_any || nf;
          }
        }
        if (!ok) {
          std::string what = cls.binary_name + "." + m.name + m.descriptor;
          if (name_found_any) {
            diags.error("TD-D-117", "载体方法签名与绑定表不一致：" + what,
                        SourceRange{});
          } else {
            diags.error("BND-134", "平台方法签名缺失：" + what, SourceRange{});
          }
          bad = true;
        }
      }
    }
    if (bad) {
      skeleton.classes.erase(skeleton.classes.begin() + i);
      skipped = true;
    } else {
      ++i;
    }
  }
  return skipped;
}

}  // namespace

// W8（设计 §6.2）：为每个已打包库生成 R 类（R$<类型> 内部类形态 +
// 外层 R 空类）。字段 public static final int（0x0019），值为最终
// ID；int[] 字段为数组常量（成员最终 ID）。不打包依赖不生成 R 类
//（其资源引用在 sema 已报 TD-F-517）。包名取 AAR manifest 的
// package（池内已兜底 fallback）。字段按 (类型, 名) 字典序、类按
// 包名+类型排序（确定性构建）；同名类已存在时跳过（首个胜出）。
// D-INT-54：定义原在 dex_backend.cpp，build_carriers 调它会使只链
// carrier_templates 的二进制（如 packaging 测试）缺符号——定义随
// 调用方落在同一文件。
void append_resource_carriers(CarrierSet* carriers,
                              const BindingTable* bindings) {
  if (carriers == nullptr || bindings == nullptr) return;
  const ResourcePool* pool = bindings->resource_pool();
  if (pool == nullptr || pool->empty()) return;
  auto has_class = [&](const std::string& binary_name) {
    for (const CarrierClass& c : carriers->classes)
      if (c.binary_name == binary_name) return true;
    return false;
  };
  const std::vector<AarResources>& libs = pool->libraries();
  for (size_t li = 0; li < libs.size(); ++li) {
    if (!libs[li].packaged) continue;
    std::vector<FinalResource> syms = pool->LibrarySymbols(li);
    if (syms.empty()) continue;
    std::string pkg = libs[li].package;
    std::replace(pkg.begin(), pkg.end(), '.', '/');
    std::map<std::string, std::vector<const FinalResource*>> by_type;
    for (const FinalResource& f : syms) by_type[f.type].push_back(&f);
    if (!has_class(pkg + "/R")) {
      CarrierClass outer;
      outer.binary_name = pkg + "/R";
      outer.super_name = "java/lang/Object";
      carriers->classes.push_back(std::move(outer));
    }
    for (auto& kv : by_type) {
      std::string binary = pkg + "/R$" + kv.first;
      if (has_class(binary)) continue;
      CarrierClass rc;
      rc.binary_name = binary;
      rc.super_name = "java/lang/Object";
      std::vector<const FinalResource*>& fields = kv.second;
      std::sort(fields.begin(), fields.end(),
                [](const FinalResource* a, const FinalResource* b) {
                  return a->name < b->name;
                });
      for (const FinalResource* f : fields) {
        CarrierField cf;
        cf.name = f->name;
        cf.type = f->is_array ? "[I" : "I";
        cf.access_flags = 0x0019;  // ACC_PUBLIC | ACC_STATIC | ACC_FINAL
        cf.has_constant_value = true;
        if (f->is_array)
          cf.constant_array = f->array_values;
        else
          cf.constant_value = f->final_id;
        rc.fields.push_back(std::move(cf));
      }
      carriers->classes.push_back(std::move(rc));
    }
  }
}

// D-INT-56: 活动类链。先找最派生的活动类（base 链到达 结绳.安卓.活动
// 或 活动，且不是另一活动类的基类），再沿 base_name 向上收集到
// 活动本身之前。防环（Sema 已拒环基类，此处是防御性上限）。
std::vector<std::string> activity_chain_classes(const IrModule& ir) {
  auto find_class = [&ir](const std::string& name) -> const IrClass* {
    for (const IrClass& c : ir.classes)
      if (c.qualified_name == name) return &c;
    return nullptr;
  };
  auto reaches_activity = [&find_class](const IrClass* start) {
    std::set<std::string> seen;
    const IrClass* c = start;
    while (c != nullptr) {
      if (c->base_name == "结绳.安卓.活动" || c->base_name == "活动")
        return true;
      if (!seen.insert(c->qualified_name).second) return false;
      c = find_class(c->base_name);
    }
    return false;
  };
  const IrClass* activity = nullptr;
  for (const IrClass& c : ir.classes) {
    if (!reaches_activity(&c)) continue;
    // 最派生者胜出：若已有候选是本类的基类（或本类是候选的基类），
    // 保留更派生的一方。
    if (activity == nullptr) {
      activity = &c;
      continue;
    }
    std::set<std::string> seen;
    const IrClass* walk = &c;
    bool c_is_subclass_of_activity = false;
    while (walk != nullptr) {
      if (walk->qualified_name == activity->qualified_name) {
        c_is_subclass_of_activity = true;
        break;
      }
      if (!seen.insert(walk->qualified_name).second) break;
      walk = find_class(walk->base_name);
    }
    // c 的链经过当前候选 → c 是其子类、更派生，替换；c 是其基类或
    // 无关类时链不经过候选，保留候选（无关多活动类取首个）。
    if (c_is_subclass_of_activity) activity = &c;
  }
  std::vector<std::string> chain;
  if (activity == nullptr) return chain;
  std::set<std::string> seen;
  const IrClass* c = activity;
  while (c != nullptr) {
    if (c->base_name == "结绳.安卓.活动" || c->base_name == "活动") {
      chain.push_back(c->qualified_name);
      break;
    }
    if (!seen.insert(c->qualified_name).second) break;
    chain.push_back(c->qualified_name);
    c = find_class(c->base_name);
  }
  return chain;
}

CarrierSet build_carriers(const IrModule& ir, const std::string& package_name,
                          const BindingTable* bindings, Diagnostics& diags,
                          bool static_receiver, CarrierKind carrier_kind,
                          const std::string& so_name, bool debug_build) {
  // 第 3 段 W3：bindings 供 attach_synthetic_classes 作 TD-D-121 类名
  // 冲突核对；第 3 段 W5：bindings 另供 verify_carrier_platform 作
  // 父类/接口存在（TD-D-111）与平台方法签名（BND-134/TD-D-117）核对。
  CarrierSet set;
  bool want_activity = needs_activity(ir);
  bool want_receiver = needs_receiver(ir) || static_receiver;
  // 第 3 段 W5：新增模板类（设计 §4.2）。任一载体类都须 TieDirect-
  // Activity 作锚点：运行时经 Activity 运行时类名派生各载体类的
  // 点分名，再经其类加载器 loadClass（D-INT-42 的派生形态）；无
  // Activity 时派生无从谈起，native 注册不到类。接收器走同一派生
  // 路径（td_carrier_receiver_class），故只建接收器的应用同样缺
  // 锚点——W5 起统一补上（第 2 段的接收器单建形态是潜伏缺口：
  // 注册广播接收器在真机上会因派生失败而返回假，见报告）。
  bool want_templates = needs_webview_client(ir) ||
                        needs_webchrome_client(ir) ||
                        needs_tts_init_listener(ir) ||
                        needs_tts_progress_listener(ir) ||
                        needs_overlay_listener(ir);
  bool want_js = has_js_interface(ir);
  // 第 3 段 W11：$code 合成方法持有类同样须隐含 Activity 锚点（与
  // want_templates / want_receiver / want_js 同理：DEX 一旦存在，清单
  // 即声明 TieDirectActivity 为主活动，缺之打包自验 MFT-341；且
  // $Code 类本身只在 attach_synthetic_classes 里挂进 DEX——提前返回
  // 会把它一并丢掉，修前纯 @code 程序静默产出无 DEX 的 APK）。
  bool want_code = !ir.code_holders.empty();
  if (want_templates || want_receiver || want_js || want_code)
    want_activity = true;
  // W8：R 类（dex_backend 的 append_resource_carriers）只在有已打
  // 包库时产生；一旦 DEX 存在，清单便声明 <package>.TieDirectActivity
  // 为主活动（manifest_gen：has_code 即 DEX 存在性），故 DEX 须含
  // 活动锚点——否则 V-S7 MFT-341 失败、真机起不来。只认已打包库
  // （不打包依赖不产生 R 类，故不触发锚点）。
  if (!want_activity && bindings != nullptr) {
    const ResourcePool* pool = bindings->resource_pool();
    if (pool != nullptr) {
      const std::vector<AarResources>& libs = pool->libraries();
      for (size_t i = 0; i < libs.size(); ++i) {
        if (!libs[i].packaged) continue;
        if (!pool->LibrarySymbols(i).empty()) {
          want_activity = true;
          break;
        }
      }
    }
  }
  if (!want_activity && !want_receiver && !want_templates && !want_js &&
      !want_code) {
    return set;  // 无载体类 → 无 DEX
  }
  if (package_name.empty()) {
    diags.error("TD-D-101", "DEX 发射输入非法：需要载体类但包名为空",
                SourceRange{});
    return CarrierSet{};
  }

  std::string prefix = binary_to_package_prefix(package_name);
  HandlerLoc perm_loc = find_handler_loc(ir, "申请权限完毕");
  HandlerLoc result_loc = find_handler_loc(ir, "获得返回数据");
  HandlerLoc broadcast_loc = find_handler_loc(ir, "获得广播");

  // 先搭类骨架（方法体稍后填索引——索引须等排表完成）。
  CarrierSet skeleton;
  skeleton.dex_version = 38;
  if (want_activity) {
    CarrierClass cls;
    cls.binary_name = prefix + "/TieDirectActivity";
    // D-INT-80：Activity 模式下载体父类为 android/app/Activity
    // （原生模式仍为 NativeActivity）。
    const bool is_activity =
        carrier_kind == CarrierKind::kActivity;
    cls.super_name =
        is_activity ? kActivityCarrierSuper : kActivitySuper;
    cls.fields = {{"mNativeHandle", "J", kAccPrivate, false, 0, {}}};
    // D-INT-56: 活动类的 DEX 可见实例字段物化为载体 Activity 的
    // 实例字段——$code 方法与生命周期覆写在 DEX 侧读写它们，而结
    // 绳活动类在 DEX 里无 class_def，字段引用须落在载体上（字段
    // 引用改写见 ir_to_dalvik.cpp 的 field_declaring_class）。
    // public：$Code 持有类与载体不在同一包，private 不可访问。
    // 无描述符的类型（Ptr）不物化；任务<…> 以 J（原生句柄）物化
    // （D-INT-102：ir_type_descriptor(Task) 返 ""，若此处跳过则
    // 载体无此字段，运行时 GetFieldID 查不到；同名以后代（最派生）
    // 为准。原生结构体字段与此是两份存储，本轮不同步（见报告）。
    {
      std::set<std::string> seen_field;
      for (const std::string& dotted : activity_chain_classes(ir)) {
        const IrClass* ac = nullptr;
        for (const IrClass& c : ir.classes)
          if (c.qualified_name == dotted) ac = &c;
        if (ac == nullptr) continue;
        for (const IrField& f : ac->fields) {
          if (f.is_static) continue;
          if (!seen_field.insert(f.name).second) continue;
          std::string desc = ir_carrier_field_descriptor(f.type);
          if (desc.empty()) continue;
          CarrierField cf;
          cf.name = f.name;
          cf.type = desc;
          cf.access_flags = kAccPublic;
          cls.fields.push_back(std::move(cf));
        }
      }
    }
    cls.methods = {make_init(class_descriptor(cls.super_name)),
                   CarrierMethod{}, CarrierMethod{},
                   make_native("nativeOnPermissionResult",
                               "(JI[Ljava/lang/String;[I)V"),
                   make_native("nativeOnActivityResult",
                               "(JIILandroid/content/Intent;)V"),
                   // 第 4 阶段 C13：任务事件通用转发（设计稿 §9.1）：
                   // onRequestPermissionsResult 在既有转发之外另调它
                   // （nativeOnTaskEvent(handle, 2, requestCode)，
                   // 体见 build_perm_method）；TTS 双监听器各声明一
                   // 份同名方法（体见 build_forward_method 的
                   // task_event_no 分支）。声明即 native 方法
                   // （0x109），verify_carrier_platform 的 native
                   // 跳过规则已覆盖，不另补按名豁免（见 D-73）。
                   make_native(kTaskEventNativeName,
                               kTaskEventNativeDescriptor)};
    // D-INT-80：Activity 模式下加 native 声明与包装方法占位（体由
    // fill 循环生成；用户覆写在 attach_synthetic_classes 里改名，
    // 故此处同名方法即包装体，不冲突）。
    if (is_activity) {
      cls.methods.push_back(make_native(
          "nativeOnActivityCreate", "(Landroid/app/Activity;)V"));
      cls.methods.push_back(make_native("nativeOnStart", "(J)V"));
      cls.methods.push_back(make_native(
          "nativeOnDestroy", "(Landroid/app/Activity;)V"));
      cls.methods.push_back(make_native(
          "nativeOnTouchEvent", "(JLandroid/view/MotionEvent;)Z"));
      cls.methods.push_back(make_native(
          "nativeOnKeyEvent", "(JLandroid/view/KeyEvent;)Z"));
      CarrierMethod on_create;
      on_create.name = "onCreate";
      on_create.descriptor = "(Landroid/os/Bundle;)V";
      on_create.access_flags = kAccPublic;
      on_create.registers_size = 3;
      on_create.ins_size = 2;
      on_create.outs_size = 2;
      on_create.debug_line = 1;
      cls.methods.push_back(on_create);
      CarrierMethod on_start;
      on_start.name = "onStart";
      on_start.descriptor = "()V";
      on_start.access_flags = kAccPublic;
      on_start.registers_size = 3;
      on_start.ins_size = 1;
      on_start.outs_size = 2;
      on_start.debug_line = 1;
      cls.methods.push_back(on_start);
      CarrierMethod on_destroy;
      on_destroy.name = "onDestroy";
      on_destroy.descriptor = "()V";
      on_destroy.access_flags = kAccPublic;
      on_destroy.registers_size = 1;
      on_destroy.ins_size = 1;
      on_destroy.outs_size = 1;
      on_destroy.debug_line = 1;
      cls.methods.push_back(on_destroy);
      CarrierMethod dispatch_touch;
      dispatch_touch.name = "dispatchTouchEvent";
      dispatch_touch.descriptor = "(Landroid/view/MotionEvent;)Z";
      dispatch_touch.access_flags = kAccPublic;
      dispatch_touch.registers_size = 5;
      dispatch_touch.ins_size = 2;
      dispatch_touch.outs_size = 3;
      dispatch_touch.debug_line = 1;
      cls.methods.push_back(dispatch_touch);
      CarrierMethod dispatch_key;
      dispatch_key.name = "dispatchKeyEvent";
      dispatch_key.descriptor = "(Landroid/view/KeyEvent;)Z";
      dispatch_key.access_flags = kAccPublic;
      dispatch_key.registers_size = 5;
      dispatch_key.ins_size = 2;
      dispatch_key.outs_size = 3;
      dispatch_key.debug_line = 1;
      cls.methods.push_back(dispatch_key);
      // D-75 H4：UI 恢复唤醒接线（设计 §6.2 清单；S4-D75-2 (a)）：
      // 载体实现 java/lang/Runnable，run() 调 nativeOnUiResume()；
      // __td_ui_handler 字段存 H1 在 td_activity_init 内建的
      // Handler（创建已由运行时完成，DEX 侧只声明字段、不在
      // onCreate 里另建——S4-D75-5 取 (a)，onCreate 建 Handler
      // 是未选的一支）。NativeActivity 载体不动（本分支只在
      // is_activity 时进）。native 方法走既有 0x100 跳过规则，
      // run() 由 verify_carrier_platform 按接口查到，均不须豁免。
      cls.interfaces.push_back("java/lang/Runnable");
      cls.methods.push_back(make_native("nativeOnUiResume", "()V"));
      {
        CarrierField handler_field;
        handler_field.name = "__td_ui_handler";
        handler_field.type = "Landroid/os/Handler;";
        handler_field.access_flags = kAccPrivate;
        cls.fields.push_back(std::move(handler_field));
      }
      CarrierMethod run_method;
      run_method.name = "run";
      run_method.descriptor = "()V";
      run_method.access_flags = kAccPublic;
      run_method.registers_size = 1;
      run_method.ins_size = 1;
      run_method.outs_size = 0;
      run_method.debug_line = 1;
      cls.methods.push_back(run_method);
    } else {
      // S4-CF-N2 (a)：原生窗口载体同样加 onCreate 占位（public，
      // (Landroid/os/Bundle;)V），供 fill 循环以
      // build_native_on_create 填体（super → takeSurface(null) →
      // 用户体 onCreate$td）。寄存器布局见 build_native_on_create
      // 的 D-84 注释（v2=this/p0、v3=Bundle/p1）。
      CarrierMethod on_create;
      on_create.name = "onCreate";
      on_create.descriptor = "(Landroid/os/Bundle;)V";
      on_create.access_flags = kAccPublic;
      on_create.registers_size = 4;
      on_create.ins_size = 2;
      on_create.outs_size = 2;
      on_create.debug_line = 1;
      cls.methods.push_back(on_create);
      // S4-CF-N4 (b)：dispatch 覆写 + native 声明（与 Activity 分支
      // 的 dispatch 占位同款形态：public、registers_size=5、ins_size=2、
      // outs_size=3；native 声明 0x109）。分发语义继承 D-INT-107
      // 原样（native 返回 0 → 跳过 super，非零 → 调 super），不改
      // 契约。运行时零改动：kActivityNatives 已含 nativeOnTouchEvent /
      // nativeOnKeyEvent（td_runtime.c:2141–2144），“声明才注册”。
      cls.methods.push_back(make_native(
          "nativeOnTouchEvent", "(JLandroid/view/MotionEvent;)Z"));
      cls.methods.push_back(make_native(
          "nativeOnKeyEvent", "(JLandroid/view/KeyEvent;)Z"));
      CarrierMethod dispatch_touch;
      dispatch_touch.name = "dispatchTouchEvent";
      dispatch_touch.descriptor = "(Landroid/view/MotionEvent;)Z";
      dispatch_touch.access_flags = kAccPublic;
      dispatch_touch.registers_size = 5;
      dispatch_touch.ins_size = 2;
      dispatch_touch.outs_size = 3;
      dispatch_touch.debug_line = 1;
      cls.methods.push_back(dispatch_touch);
      CarrierMethod dispatch_key;
      dispatch_key.name = "dispatchKeyEvent";
      dispatch_key.descriptor = "(Landroid/view/KeyEvent;)Z";
      dispatch_key.access_flags = kAccPublic;
      dispatch_key.registers_size = 5;
      dispatch_key.ins_size = 2;
      dispatch_key.outs_size = 3;
      dispatch_key.debug_line = 1;
      cls.methods.push_back(dispatch_key);
    }
    // S4-DBG-8：debug 标识合成方法占位（体由 fill 循环生成；正式版
    // 构建不生成，DEX 里不含 "debug" 字符串）。两载体共用：只按
    // debug_build 门控，不再按父类门控（D-INT-95 的“原生窗口载体
    // 不加”已失效——(a) 的 179 帧证伪了“ViewRootImpl 不产帧”的前
    // 提；缎带走独立 surface，不依赖 View 产帧）。
    // S4-DBG-3：载体实现三接口（点按/帧回调/SurfaceHolder 回调），
    // 并加 25 个实例字段（4 个 SurfaceView/SurfaceHolder 字段 +
    // 密度 + 缩放密度 + 窗口宽高 + 展开标志 + 8 支 Paint + 8 个采样
    // 状态）。接口方法由 verify_carrier_platform 按接口查到，不须
    // 豁免（与 TTS 监听器嵌套接口同款）。
    // S4-SF-1：只留 1 个 native 方法声明 nativeOnDebugLog（static
    // native，0x109；verify 的 native 跳过规则已覆盖，不另补按名
    // 豁免）。旧 7 个缎带 native 全删（运行时 SF-2 已删对应入口；
    // .so 转发桩表 kForwarders 同步只留 nativeOnDebugLog 一项，
    // 见 aarch64_backend.cpp 的 D-INT-112 注释）。
    if (debug_build) {
      cls.interfaces.push_back("android/view/View$OnClickListener");
      cls.interfaces.push_back(
          "android/view/Choreographer$FrameCallback");
      cls.interfaces.push_back("android/view/SurfaceHolder$Callback");
      auto dbg_field = [&](const std::string& name,
                           const std::string& type) {
        CarrierField cf;
        cf.name = name;
        cf.type = type;
        cf.access_flags = kAccPrivate;
        cls.fields.push_back(std::move(cf));
      };
      dbg_field("__td_dbg_ribbon_sv", "Landroid/view/SurfaceView;");
      dbg_field("__td_dbg_panel_sv", "Landroid/view/SurfaceView;");
      dbg_field("__td_dbg_ribbon_holder", "Landroid/view/SurfaceHolder;");
      dbg_field("__td_dbg_panel_holder", "Landroid/view/SurfaceHolder;");
      dbg_field("__td_dbg_density", "F");
      // S4-SF-1：文字 sp 经 scaledDensity、几何 dp 经 density；窗口
      // 像素宽高供面板脚注；展开标志回 DEX 字段（旋转后 activity
      // 重建、面板收起，回 Dialog 版原行为）。
      dbg_field("__td_dbg_scaled_density", "F");
      dbg_field("__td_dbg_win_w", "I");
      dbg_field("__td_dbg_win_h", "I");
      dbg_field("__td_dbg_expanded", "Z");
      // S4-SF-1：8 支 Paint（缎带文字/缎带矩形/标题/LIVE/卡标签/
      // 卡值/卡说明/脚注），setup 时建出并存字段；绘制只读字段，
      // 不再每帧 new。
      dbg_field("__td_dbg_paint_ribbon_text", "Landroid/graphics/Paint;");
      dbg_field("__td_dbg_paint_ribbon_rect", "Landroid/graphics/Paint;");
      dbg_field("__td_dbg_paint_title", "Landroid/graphics/Paint;");
      dbg_field("__td_dbg_paint_live", "Landroid/graphics/Paint;");
      dbg_field("__td_dbg_paint_card_label", "Landroid/graphics/Paint;");
      dbg_field("__td_dbg_paint_card_value", "Landroid/graphics/Paint;");
      dbg_field("__td_dbg_paint_card_detail", "Landroid/graphics/Paint;");
      dbg_field("__td_dbg_paint_footer", "Landroid/graphics/Paint;");
      dbg_field("__td_dbg_win_start", "J");
      dbg_field("__td_dbg_win_frames", "I");
      dbg_field("__td_dbg_total_frames", "I");
      dbg_field("__td_dbg_frame_last", "I");
      dbg_field("__td_dbg_frame_max", "I");
      dbg_field("__td_dbg_frame_max_last", "I");
      dbg_field("__td_dbg_fps", "I");
      dbg_field("__td_dbg_prev_ms", "J");
      // S4-SF-1：唯一保留的 debug native——日志转发（见
      // td_runtime.c 的 kActivityNatives 表：td_on_debug_log）。
      cls.methods.push_back(make_native(
          "nativeOnDebugLog", "(Ljava/lang/String;)V"));
      // D-INT-115：dispatch 探针（仅 dispatchTouchEvent 调；见
      // td_runtime.c 的 kActivityNatives 表）。
      cls.methods.push_back(make_native(
          "nativeOnDebugDispatchProbe",
          "(Landroid/app/Activity;Landroid/view/MotionEvent;I)V"));
      CarrierMethod debug_setup;
      debug_setup.name = "setupDebugSurface";
      debug_setup.descriptor = "()V";
      debug_setup.access_flags = kAccPrivate;
      debug_setup.registers_size = 16;
      debug_setup.ins_size = 1;
      debug_setup.outs_size = 5;
      debug_setup.debug_line = 1;
      cls.methods.push_back(debug_setup);
      CarrierMethod debug_click;
      debug_click.name = "onClick";
      debug_click.descriptor = "(Landroid/view/View;)V";
      debug_click.access_flags = kAccPublic;
      debug_click.registers_size = 9;  // S4-SF-1：5 → 9（展开标志翻
      // 转 + String.format 日志：v0 展开值、v1–v5 日志临时、v6 面板
      // View 临时；this=v7，view=v8）。
      debug_click.ins_size = 2;
      debug_click.outs_size = 2;
      debug_click.debug_line = 1;
      cls.methods.push_back(debug_click);
      CarrierMethod debug_frame;
      debug_frame.name = "doFrame";
      debug_frame.descriptor = "(J)V";
      debug_frame.access_flags = kAccPublic;
      debug_frame.registers_size = 10;
      debug_frame.ins_size = 3;
      debug_frame.outs_size = 4;
      debug_frame.debug_line = 1;
      cls.methods.push_back(debug_frame);
      CarrierMethod debug_created;
      debug_created.name = "surfaceCreated";
      debug_created.descriptor = "(Landroid/view/SurfaceHolder;)V";
      debug_created.access_flags = kAccPublic;
      debug_created.registers_size = 8;  // S4-SF-1：6 → 8（绘制 +
      // String.format 日志：v0 种类、v1–v5 日志临时；this=v6，
      // holder=v7）。
      debug_created.ins_size = 2;
      debug_created.outs_size = 4;
      debug_created.debug_line = 1;
      cls.methods.push_back(debug_created);
      CarrierMethod debug_changed;
      debug_changed.name = "surfaceChanged";
      debug_changed.descriptor = "(Landroid/view/SurfaceHolder;III)V";
      debug_changed.access_flags = kAccPublic;
      debug_changed.registers_size = 12;  // S4-SF-1：8 → 12（绘制 +
      // 3 参日志：v0 种类、v1–v5 日志/绘制临时、v6 备用；this=v7，
      // holder=v8，format=v9，w=v10，h=v11）。
      debug_changed.ins_size = 5;
      debug_changed.outs_size = 5;
      debug_changed.debug_line = 1;
      cls.methods.push_back(debug_changed);
      CarrierMethod debug_destroyed;
      debug_destroyed.name = "surfaceDestroyed";
      debug_destroyed.descriptor = "(Landroid/view/SurfaceHolder;)V";
      debug_destroyed.access_flags = kAccPublic;
      debug_destroyed.registers_size = 8;  // S4-SF-1：5 → 8（同
      // surfaceCreated）。
      debug_destroyed.ins_size = 2;
      debug_destroyed.outs_size = 4;  // S4-SF-1：3 → 4（String.format
      // 为 2 参静态调用，nativeOnDebugLog 1 参；留 4 与 created 同款）。
      debug_destroyed.debug_line = 1;
      cls.methods.push_back(debug_destroyed);
      // S4-SF-1：两个 DEX 侧 Canvas/Paint 绘制方法（private，体由
      // fill 循环生成；verify_carrier_platform 按名豁免）。
      CarrierMethod debug_draw_ribbon;
      debug_draw_ribbon.name = "drawDebugRibbon";
      debug_draw_ribbon.descriptor = "()V";
      debug_draw_ribbon.access_flags = kAccPrivate;
      debug_draw_ribbon.registers_size = 16;
      debug_draw_ribbon.ins_size = 1;
      debug_draw_ribbon.outs_size = 6;  // drawRect 为 6 参 range 调用
      debug_draw_ribbon.debug_line = 1;
      cls.methods.push_back(debug_draw_ribbon);
      CarrierMethod debug_draw_panel;
      debug_draw_panel.name = "drawDebugPanel";
      debug_draw_panel.descriptor = "(II)V";
      debug_draw_panel.access_flags = kAccPrivate;
      debug_draw_panel.registers_size = 32;  // S4-SF-1：24 → 32（布局
      // 持久值 14 个 + 值/说明串暂存 + 卡内边距/行距 + 头部中心/点/
      // 标题 x/LIVE x；this=v29，fps=v30，frame_max=v31）。
      debug_draw_panel.ins_size = 3;
      debug_draw_panel.outs_size = 8;  // drawRoundRect 为 8 参 range 调用
      debug_draw_panel.debug_line = 1;
      cls.methods.push_back(debug_draw_panel);
    }
    cls.methods[1].name = "onRequestPermissionsResult";
    cls.methods[1].descriptor = "(I[Ljava/lang/String;[I)V";
    cls.methods[1].access_flags = kAccPublic;
    cls.methods[1].registers_size = 6;
    cls.methods[1].ins_size = 4;
    cls.methods[1].outs_size = 5;
    cls.methods[1].debug_line =
        perm_loc.found ? perm_loc.line : 1;
    cls.methods[2].name = "onActivityResult";
    cls.methods[2].descriptor = "(IILandroid/content/Intent;)V";
    cls.methods[2].access_flags = kAccPublic;
    cls.methods[2].registers_size = 6;
    cls.methods[2].ins_size = 4;
    cls.methods[2].outs_size = 5;
    cls.methods[2].debug_line =
        result_loc.found ? result_loc.line : 1;
    skeleton.classes.push_back(cls);
  }
  if (want_receiver) {
    CarrierClass cls;
    cls.binary_name = prefix + "/TieDirectReceiver";
    cls.super_name = kReceiverSuper;
    cls.fields = {{"mNativeHandle", "J", kAccPrivate, false, 0, {}}};
    cls.methods = {make_init(class_descriptor(kReceiverSuper)),
                   CarrierMethod{},
                   make_native("nativeOnBroadcast",
                               "(JLjava/lang/String;Landroid/content/Intent;)V")};
    cls.methods[1].name = "onReceive";
    cls.methods[1].descriptor =
        "(Landroid/content/Context;Landroid/content/Intent;)V";
    cls.methods[1].access_flags = kAccPublic;
    cls.methods[1].registers_size = 6;
    cls.methods[1].ins_size = 3;
    cls.methods[1].outs_size = 4;  // 第 3 段 W6：invoke-static 4 参
    cls.methods[1].debug_line =
        broadcast_loc.found ? broadcast_loc.line : 1;
    skeleton.classes.push_back(cls);
  }

  // 第 3 段 W5：新增模板 5 类（设计 §4.2）与 JS 接口类（设计 §4.3）。
  if (needs_webview_client(ir))
    append_template_class(skeleton, prefix, kTemplateClasses[0], ir);
  if (needs_webchrome_client(ir))
    append_template_class(skeleton, prefix, kTemplateClasses[1], ir);
  if (needs_tts_init_listener(ir))
    append_template_class(skeleton, prefix, kTemplateClasses[2], ir);
  if (needs_tts_progress_listener(ir))
    append_template_class(skeleton, prefix, kTemplateClasses[3], ir);
  if (needs_overlay_listener(ir))
    append_template_class(skeleton, prefix, kTemplateClasses[4], ir);
  if (want_js &&
      !append_js_interface_classes(skeleton, ir, prefix, diags))
    return CarrierSet{};

  // 第 3 段 W3：合成内部类与生命周期覆写进骨架（<init> 体留空，待排
  // 表后由 fill_synthetic_methods 填码元并挂 fixup；其余方法在 attach
  // 时已完整；D-INT-63：全部引用由 patch_carrier_refs 按表回填）。
  if (!attach_synthetic_classes(ir, skeleton, bindings, diags, carrier_kind))
    return CarrierSet{};

  // 第 3 段 W5：平台校验（TD-D-111/BND-134/TD-D-117）。失败的类整
  // 类跳过并返回部分骨架 + 诊断（驱动层因 has_errors 中止构建，
  // 不静默缺类）；通过则继续排表。
  if (verify_carrier_platform(skeleton, ir, bindings, diags))
    return skeleton;

  // 第 3 段 W8（D-INT-54）：资源 R 类须在此追加——排表与回填之前。
  // 载体集须在 build_ref_tables 之前最终确定：R 类晚追加会改字段/
  // 字符串/类型表的排序，已回填的引用索引随之失效（修前追加在
  // DexBackend::emit_dex 内、build_carriers 返回之后，$code 方法的
  // 字段与字符串引用全部错位，主机套件与自验全绿，真机才报
  // VerifyError）。无资源池/无已打包库时本调用是空操作。
  append_resource_carriers(&skeleton, bindings);

  // 填方法体：<init> 与模板方法（forward/perm/activity/onReceive）的
  // 引用全走 fixup（只写占位 0），由下面的 patch_carrier_refs 按表
  // 解析。D-INT-63：回填须在填体之后（填体产生 fixup），且 <init>
  // 不再跳过——直接写全表索引会在 multidex 子 dex 里指错方法/字段。
  // D-INT-80：排表亦须在填体之后（见下）——包装体的 fixup 引用只
  // 在填体时产生。
  auto is_synthetic_class = [&ir](const std::string& binary_name) {
    for (const IrSyntheticClass& sc : ir.synthetic_classes)
      if (synthetic_binary_name(sc.qualified_name) == binary_name)
        return true;
    return false;
  };
  if (!fill_synthetic_methods(skeleton, ir, diags))
    return CarrierSet{};
  for (CarrierClass& cls : skeleton.classes) {
    if (is_synthetic_class(cls.binary_name)) continue;
    std::string desc = class_descriptor(cls.binary_name);
    std::string super_desc = class_descriptor(cls.super_name);
    // D-INT-80：Activity 模式下用户覆写已改名 "<名>$td"（见
    // attach_synthetic_classes），类内有该名方法即包装体须调用户体。
    auto has_renamed = [&cls](const std::string& base) {
      for (const CarrierMethod& x : cls.methods)
        if (x.name == base + "$td") return true;
      return false;
    };
    for (CarrierMethod& m : cls.methods) {
      if (m.name == "<init>") {
        if (m.descriptor == "(J)V" && cls.is_js_interface_class) {
          // 第 3 段 W5：JS 接口类的 <init>(J)V（存 handle 进 mNativeHandle）。
          m = make_js_init(super_desc, desc);
        } else {
          m = make_init(super_desc);
        }
      } else if (!m.forward_native_name.empty()) {
        // 第 3 段 W5：固定形态转发方法（模板 5 类 + JS 接口类）。
        m = build_forward_method(desc, super_desc, m);
      } else if (m.name == "onRequestPermissionsResult") {
        m = build_perm_method(desc, super_desc, desc, m.debug_line);
      } else if (m.name == "onActivityResult") {
        m = build_activity_result_method(desc, m.debug_line);
      } else if (m.name == "onReceive") {
        m = build_on_receive_method(desc, m.debug_line);
      } else if (m.name == "onCreate" &&
                 cls.super_name == kActivityCarrierSuper) {
        // D-INT-80：Activity 载体 onCreate 包装（S4-CF-N2 (a) 起
        // 原生模式的同名方法也是包装体，见下一分支；父类不同，
        // 两分支互斥）。
        m = build_activity_on_create(desc, super_desc, so_name,
                                     has_renamed("onCreate"), m.debug_line,
                                     debug_build);
      } else if (m.name == "onCreate" &&
                 cls.super_name == kActivitySuper) {
        // S4-CF-N2 (a)：原生窗口载体 onCreate 包装（super →
        // takeSurface(null) → takeInputQueue(null) → 用户体
        // onCreate$td → setupDebugSurface）；与 Activity 分支并列、
        // 互斥（父类不同）。
        m = build_native_on_create(desc, super_desc,
                                   has_renamed("onCreate"), m.debug_line,
                                   debug_build);
      } else if (m.name == "setupDebugSurface") {
        // S4-DBG-8：debug 标识合成方法体（只在 debug 构建时存在占
        // 位；两载体共用，不再按父类门控）。
        m = build_debug_setup_surface(desc, m.debug_line);
      } else if (m.name == "onClick") {
        // D-INT-97：缎带点按切换面板展开/收起（View.OnClickListener）。
        m = build_debug_on_click(desc, m.debug_line);
      } else if (m.name == "doFrame") {
        // D-INT-97：帧采样（Choreographer.FrameCallback）。
        m = build_debug_do_frame(desc, m.debug_line);
      } else if (m.name == "surfaceCreated") {
        // S4-DBG-3：SurfaceHolder.Callback（载体类直实现）。
        m = build_debug_surface_created(desc, m.debug_line);
      } else if (m.name == "surfaceChanged") {
        // S4-DBG-3：同上。
        m = build_debug_surface_changed(desc, m.debug_line);
      } else if (m.name == "surfaceDestroyed") {
        // S4-DBG-3：同上。
        m = build_debug_surface_destroyed(desc, m.debug_line);
      } else if (m.name == "drawDebugRibbon") {
        // S4-SF-1：DEX 侧 Canvas/Paint 画缎带（系统字体）。
        m = build_debug_draw_ribbon(desc, m.debug_line);
      } else if (m.name == "drawDebugPanel") {
        // S4-SF-1：DEX 侧 Canvas/Paint 画面板（系统字体）。
        m = build_debug_draw_panel(desc, m.debug_line);
      } else if (m.name == "run" &&
                 cls.super_name == kActivityCarrierSuper) {
        // D-75 H4：Runnable.run()——调 nativeOnUiResume() 后 return。
        m = build_d75_run(desc, m.debug_line);
      } else if (m.name == "onStart" &&
                 cls.super_name == kActivityCarrierSuper) {
        m = build_activity_on_start(desc, super_desc,
                                    has_renamed("onStart"), m.debug_line);
      } else if (m.name == "onDestroy" &&
                 cls.super_name == kActivityCarrierSuper) {
        m = build_activity_on_destroy(desc, super_desc,
                                      has_renamed("onDestroy"), m.debug_line);
      } else if (m.name == "dispatchTouchEvent" &&
                 (cls.super_name == kActivityCarrierSuper ||
                  cls.super_name == kActivitySuper)) {
        // S4-CF-N4 (b)：原生窗口载体亦复用 build_dispatch_method
        // （super_desc 取 NativeActivity 描述符——NativeActivity
        // 不覆写 dispatch，解析到 Activity 的实现，二者同款）；
        // Activity 分支条件放宽，非原生类不受影响（dispatch 占位
        // 只在两载体骨架上存在）。
        m = build_dispatch_method(desc, super_desc, "dispatchTouchEvent",
                                  "Landroid/view/MotionEvent;",
                                  "nativeOnTouchEvent",
                                  "(JLandroid/view/MotionEvent;)Z",
                                  m.debug_line, debug_build);
      } else if (m.name == "dispatchKeyEvent" &&
                 (cls.super_name == kActivityCarrierSuper ||
                  cls.super_name == kActivitySuper)) {
        // S4-CF-N4 (b)：同上（dispatchKeyEvent）。
        m = build_dispatch_method(desc, super_desc, "dispatchKeyEvent",
                                  "Landroid/view/KeyEvent;",
                                  "nativeOnKeyEvent",
                                  "(JLandroid/view/KeyEvent;)Z",
                                  m.debug_line, debug_build);
      }
    }
  }
  if (diags.has_errors()) return CarrierSet{};
  // D-INT-80：排表须在填体之后——Activity 包装体（onCreate/onStart/
  // onDestroy/dispatch）的 fixup 引用（System.loadLibrary、super
  // 生命周期方法、.so 名字符串）只在填体时产生；先排表会使这些引用
  // 不在表里，patch_carrier_refs 报 TD-D-109。R 类追加仍在排表之前
  // （D-INT-54：排表前载体集须最终确定）。
  DexRefTables tables = build_ref_tables(skeleton, diags);
  if (diags.has_errors()) return CarrierSet{};
  // 第 3 段 W4（D-INT-63）：回填全部 fixup（功能方法、生命周期覆写、
  // $code 方法、<init>、模板方法）的引用索引。须在填体之后（填体产生
  // fixup）；找不到引用报 TD-D-109。
  if (!patch_carrier_refs(skeleton, tables, diags)) return CarrierSet{};
  set = skeleton;
  return set;
}

CarrierSet build_carriers(const IrModule& ir, const ManifestDecl& decl,
                          const BindingTable* bindings, Diagnostics& diags,
                          bool debug_build) {
  return build_carriers(ir, decl.package_name, bindings, diags, false,
                        decl.carrier_kind, decl.so_name, debug_build);
}

std::string jni_export_name(const std::string& package_name,
                            const std::string& class_simple_name,
                            const std::string& method_name) {
  std::string out = "Java_";
  auto append_mangled = [&out](const std::string& s) {
    for (char c : s) {
      if (c == '_') out += "_1";
      else if (c == '.' || c == '/') out += '_';
      else out += c;
    }
  };
  append_mangled(package_name);
  out += '_';
  append_mangled(class_simple_name);
  out += '_';
  append_mangled(method_name);
  return out;
}

std::vector<LineMapEntry> carrier_line_map(const IrModule& ir,
                                           const CarrierSet& carriers) {
  std::vector<LineMapEntry> entries;
  auto event_for_method = [](const std::string& method) {
    if (method == "onRequestPermissionsResult") return "申请权限完毕";
    if (method == "onActivityResult") return "获得返回数据";
    if (method == "onReceive") return "获得广播";
    return "";
  };
  for (const CarrierClass& cls : carriers.classes) {
    for (const CarrierMethod& m : cls.methods) {
      if (m.debug_line == 0 || m.code.empty()) continue;  // native 方法跳过
      LineMapEntry e;
      e.dex_name = cls.binary_name + "." + m.name;
      e.dex_line = m.debug_line;
      const char* event = event_for_method(m.name);
      if (m.name == "<init>" || event[0] == '\0') {
        e.source = "template";
        entries.push_back(e);
        continue;
      }
      HandlerLoc loc = find_handler_loc(ir, event);
      if (loc.found) {
        e.file = loc.file;
        e.line = loc.line;
        e.source = "event";
      } else {
        e.source = "template";
      }
      entries.push_back(e);
    }
  }
  return entries;
}

}  // namespace tiedirect
