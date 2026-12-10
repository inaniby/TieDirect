// 发射器单测：DEX 布局、引用计数、确定性、五种返回形态的精确 opcode
// （D-INT-30）、诊断码、debug_info、DexBackend 驱动、行号映射文件。
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "backend-dex/carrier_templates.h"
#include "backend-dex/dex_backend.h"
#include "backend-dex/dex_debug.h"
#include "backend-dex/dex_emit.h"
#include "backend-dex/dex_verify.h"
#include "binding/binding_table.h"
#include "binding/class_file.h"
#include "dex_test_reader.h"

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

static IrModule make_ir(const std::vector<std::string>& events,
                        const std::string& package = "com.example.demo") {
  IrModule ir;
  ir.module_name = package;
  ir.files = {"活动.t"};
  if (!events.empty()) {
    IrClass cls;
    cls.qualified_name = "活动";
    int n = 1;
    for (const std::string& e : events) {
      IrEventInfo info;
      info.name = e;
      info.number = n++;
      info.handler_name = "活动.窗口." + e;
      cls.events.push_back(info);
      IrFunction fn;
      fn.qualified_name = info.handler_name;
      fn.range = make_range(0, 42, 1);
      ir.functions.push_back(fn);
    }
    ir.classes.push_back(cls);
  }
  return ir;
}

static CarrierSet both_carriers() {
  Diagnostics diags;
  IrModule ir = make_ir({"申请权限完毕", "获得广播"});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  if (diags.has_errors()) {
    std::printf("both_carriers build failed: %s\n",
                diags.first_error().code.c_str());
  }
  return set;
}

// 五种返回形态的合成 CarrierSet（D-INT-30 回归）：每种返回类型各一
// 个静态方法，方法体末尾即该形态的 return 指令。
static CarrierSet five_return_forms() {
  CarrierSet set;
  set.dex_version = 38;
  auto add = [&](const std::string& binary, const std::string& name,
                 const std::string& desc, std::vector<uint16_t> code,
                 uint16_t regs) {
    CarrierClass cls;
    cls.binary_name = binary;
    cls.super_name = "java/lang/Object";
    CarrierMethod m;
    m.name = name;
    m.descriptor = desc;
    m.access_flags = 0x1 | 0x8;  // PUBLIC|STATIC
    m.code = code;
    m.registers_size = regs;
    m.ins_size = 0;
    m.outs_size = 0;
    m.debug_line = 0;  // 合成方法无行号：不发 debug_info
    cls.methods.push_back(m);
    set.classes.push_back(cls);
  };
  add("test/RetVoid", "retVoid", "()V", {0x000e}, 0);
  add("test/RetInt", "retInt", "()I", {0x0012, 0x000f}, 1);
  // 第 3 段 W4：0x16 才是 const-wide/16（2 码元）；旧值 0x17 是
  // const-wide/32（3 码元），旧测试按 2 码元写 0x17 在规范下是错的。
  add("test/RetLong", "retLong", "()J", {0x0016, 0x0000, 0x0010}, 2);
  add("test/RetDouble", "retDouble", "()D", {0x0016, 0x0000, 0x0010}, 2);
  add("test/RetObject", "retObject", "()Ljava/lang/String;", {0x0012, 0x0011}, 1);
  return set;
}

static void test_emit_both_carriers() {
  CarrierSet set = both_carriers();
  CHECK(set.classes.size() == 2);
  Diagnostics diags;
  DexEmitStats stats;
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, &stats);
  CHECK(!diags.has_errors());
  CHECK(!bytes.empty());
  CHECK(std::memcmp(bytes.data(), "dex\n038\0", 8) == 0);
  // 引用计数：方法 74、字段 36（第 4 阶段 C13：Activity 载体多一个
  // nativeOnTaskEvent 方法引用；见 NOTES.md 的推导；S4-CF-N2 (a)：
  // 原生 onCreate 包装新增 4 个方法引用——包装体自身 onCreate、
  // super NativeActivity.onCreate、Activity.getWindow、
  // Window.takeSurface；S4-CF-N4 (b)：再 +7——takeInputQueue、
  // dispatchTouchEvent/dispatchKeyEvent 自身 ×2、native 声明 ×2、
  // super NativeActivity.dispatchTouchEvent/dispatchKeyEvent ×2；
  // S4-DBG：方法 +32——7 个 debug native 声明 + 6 个 debug 方法
  // （setup/onClick/doFrame/3 surface 回调）+ 19 个平台方法引用
  // 净增（SurfaceView/SurfaceHolder/View/ViewGroup/LayoutParams/
  // Choreographer/DisplayMetrics/Window 等，减去已删的 Dialog/
  // TextView 引用）；D-INT-114：方法 +2——Resources.getIdentifier
  // 与 getDimensionPixelSize（状态栏高）；D-INT-115：方法 -1——
  // getIdentifier/getDimensionPixelSize 随状态栏读法删（-2）、
  // dispatch 探针 native 声明 +1；字段 +16——13 个 debug
  // 字段 + setup 读的 3 个 DisplayMetrics 字段
  // （density/widthPixels/heightPixels）；S4-SF：方法 +16——
  // 7 个旧 debug native 删（-7）、nativeOnDebugLog +1、2 个绘制
  // 方法 +2、Canvas/Paint/Typeface/TextUtils/TextPaint/
  // String.format/Integer 等平台方法引用净增 +20；字段 +18——
  // debug 字段 13 → 25（+12）、DisplayMetrics.scaledDensity +
  // Paint$FontMetrics.ascent/descent + Typeface.DEFAULT/
  // DEFAULT_BOLD + TextUtils$TruncateAt.END（+6）；面板圆角卡片
  // （2026-12-09）：方法 +1——drawRoundRect +1、drawColor 2 参
  // （PorterDuff$Mode）+1、1 参旧版 -1；字段 +3——
  // PorterDuff$Mode.CLEAR + ViewGroup$MarginLayoutParams
  // .rightMargin/.bottomMargin；四卡亦圆角（2026-12-10 用户定）：
  // drawRoundRect 引用数不变（面板底已引用，四卡复用同一方法引用）。
  CHECK(stats.method_ref_count == 75);
  CHECK(stats.field_ref_count == 39);
  CHECK(stats.dex_bytes == bytes.size());
  CHECK(stats.dex_version == 38);
  // 独立校验通过。
  Diagnostics vdiags;
  CHECK(verify_dex_bytes(bytes, vdiags));
  // 确定性：两次发射逐字节相同。
  Diagnostics diags2;
  std::vector<uint8_t> bytes2 = emit_dex_bytes(set, nullptr, diags2, nullptr);
  CHECK(!diags2.has_errors());
  CHECK(bytes == bytes2);
}

static void test_five_return_forms_exact_opcodes() {
  CarrierSet set = five_return_forms();
  Diagnostics diags;
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
  CHECK(!diags.has_errors());
  CHECK(!bytes.empty());
  Diagnostics vdiags;
  CHECK(verify_dex_bytes(bytes, vdiags));
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
  CHECK(methods.size() == 5);
  struct Want {
    const char* name;
    const char* ret;
    uint16_t last_opcode;
    std::vector<uint16_t> code;
  };
  const Want wants[] = {
      {"retVoid", "V", 0x000e, {0x000e}},
      {"retInt", "I", 0x000f, {0x0012, 0x000f}},
      {"retLong", "J", 0x0010, {0x0016, 0x0000, 0x0010}},
      {"retDouble", "D", 0x0010, {0x0016, 0x0000, 0x0010}},
      {"retObject", "Ljava/lang/String;", 0x0011, {0x0012, 0x0011}},
  };
  for (const Want& w : wants) {
    const dextest::TestMethod* found = nullptr;
    for (const auto& m : methods) {
      if (m.name == w.name) found = &m;
    }
    CHECK_MSG(found != nullptr, w.name);
    if (!found) continue;
    CHECK(found->ret_type == w.ret);
    CHECK(found->code == w.code);
    CHECK_MSG(!found->code.empty() && found->code.back() == w.last_opcode,
              w.name);
    // 关键断言：return-object 必须是 0x11，绝不是 0x0e（D-INT-30）。
    if (std::string(w.name) == "retObject") {
      CHECK(found->code.back() == 0x0011);
      CHECK(found->code.back() != 0x000e);
    }
    if (std::string(w.name) == "retVoid") {
      CHECK(found->code.back() == 0x000e);
    }
    // 合成方法无行号：debug_info_off 为 0。
    CHECK(found->debug_off == 0);
  }
}

static void test_carrier_debug_info_present() {
  CarrierSet set = both_carriers();
  Diagnostics diags;
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
  CHECK(!diags.has_errors());
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
  CHECK(!methods.empty());
  for (const auto& m : methods) {
    if (m.name.rfind("native", 0) == 0) {
      // native 方法无 code、无 debug_info。
      CHECK(m.code.empty());
      CHECK(m.debug_off == 0);
    } else {
      CHECK(!m.code.empty());
      CHECK_MSG(m.debug_off != 0, m.name.c_str());
    }
  }
}

static void test_emit_errors() {
  {
    Diagnostics diags;
    CarrierSet empty;
    std::vector<uint8_t> bytes = emit_dex_bytes(empty, nullptr, diags, nullptr);
    CHECK(bytes.empty());
    CHECK(diags.has_errors());
    CHECK(diags.first_error().code == "TD-D-101");
  }
  {
    Diagnostics diags;
    CarrierSet set = both_carriers();
    set.dex_version = 39;
    std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
    CHECK(bytes.empty());
    CHECK(diags.has_errors());
    CHECK(diags.first_error().code == "TD-D-108");
  }
  {
    // 参数含 void → TD-D-105。
    Diagnostics diags;
    CarrierSet set;
    CarrierClass cls;
    cls.binary_name = "test/Bad";
    cls.super_name = "java/lang/Object";
    CarrierMethod m;
    m.name = "bad";
    m.descriptor = "(V)V";
    m.access_flags = 0x9;
    m.code = {0x000e};
    cls.methods.push_back(m);
    set.classes.push_back(cls);
    std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
    CHECK(bytes.empty());
    CHECK(diags.has_errors());
    CHECK(diags.first_error().code == "TD-D-105");
  }
  {
    // 字段类型为空 → TD-D-107。
    Diagnostics diags;
    CarrierSet set;
    CarrierClass cls;
    cls.binary_name = "test/Bad";
    cls.super_name = "java/lang/Object";
    cls.fields = {{"f", "", 0x2, false, 0, {}}};
    CarrierMethod m;
    m.name = "<init>";
    m.descriptor = "()V";
    m.access_flags = 0x10001;
    m.code = {0x0170, 0x0000, 0x0000, 0x000e};
    m.registers_size = 1;
    m.ins_size = 1;
    m.outs_size = 1;
    cls.methods.push_back(m);
    set.classes.push_back(cls);
    std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
    CHECK(bytes.empty());
    CHECK(diags.has_errors());
    CHECK(diags.first_error().code == "TD-D-107");
  }
}

static void test_debug_info_encoder() {
  {
    Diagnostics diags;
    std::vector<uint8_t> dbg =
        emit_debug_info(42, {{0, 42}}, diags);
    CHECK(!diags.has_errors());
    // line_start=42 (uleb 0x2a)，params=0，SET_PROLOGUE_END 0x06，
    // 特殊操作码 0x0e（addr+0，line+0），SET_EPILOGUE_BEGIN 0x07，
    // END_SEQUENCE 0x00。
    std::vector<uint8_t> want = {0x2a, 0x00, 0x06, 0x0e, 0x07, 0x00};
    CHECK(dbg == want);
  }
  {
    // 行号倒退 → TD-D-112。
    Diagnostics diags;
    std::vector<uint8_t> dbg = emit_debug_info(42, {{0, 42}, {1, 41}}, diags);
    CHECK(dbg.empty());
    CHECK(diags.has_errors());
    CHECK(diags.first_error().code == "TD-D-112");
  }
  {
    // 地址倒退 → TD-D-112。
    Diagnostics diags;
    std::vector<uint8_t> dbg = emit_debug_info(42, {{5, 42}, {2, 43}}, diags);
    CHECK(dbg.empty());
    CHECK(diags.has_errors());
    CHECK(diags.first_error().code == "TD-D-112");
  }
}

// D-INT-35：string_data 各项紧密排列——下一项偏移恰为上一项末尾
// （uleb128 长度 + 内容 + NUL）。不要求逐项 %4==0（项间填充 0x00
// 会被 ART 当成长度 0 的字符串头）。
static void check_string_data_tight(const std::vector<uint8_t>& bytes) {
  uint32_t string_ids_off = dextest::rd32(bytes, 60);
  uint32_t n = dextest::rd32(bytes, 56);
  uint32_t prev_end = 0;
  for (uint32_t i = 0; i < n; ++i) {
    uint32_t sdo = dextest::rd32(bytes, string_ids_off + i * 4);
    if (i > 0) CHECK_MSG(sdo == prev_end, "string_data 项不连续");
    size_t pos = sdo;
    uint64_t utf16_size = 0;
    CHECK(dextest::read_uleb(bytes, pos, utf16_size));
    while (pos < bytes.size() && bytes[pos] != 0) ++pos;
    CHECK(pos < bytes.size());
    prev_end = static_cast<uint32_t>(pos + 1);
  }
}

// D-INT-37：按 Dalvik 规范解析一个 debug_info 项（测试侧独立拼写操作
// 码表，与生产代码的表互不共用）。返回项末尾偏移，失败返回 0。
// 注意规范值：0x06 DBG_RESTART_LOCAL 带 1 个 uleb 操作数，0x07
// SET_PROLOGUE_END、0x08 SET_EPILOGUE_BEGIN 无操作数，0x09 SET_FILE
// 带 1 个 uleb 操作数，0x0a..0xff 为特殊操作码。
static size_t parse_debug_info_item_test(const std::vector<uint8_t>& bytes,
                                         size_t pos) {
  auto read_sleb = [](const std::vector<uint8_t>& b, size_t& p,
                      int64_t& v) {
    v = 0;
    unsigned shift = 0;
    while (p < b.size()) {
      uint8_t byte = b[p++];
      v |= static_cast<int64_t>(byte & 0x7F) << shift;
      shift += 7;
      if ((byte & 0x80) == 0) {
        if (shift < 64 && (byte & 0x40) != 0) {
          v |= static_cast<int64_t>(~static_cast<uint64_t>(0) << shift);
        }
        return true;
      }
      if (shift >= 70) return false;
    }
    return false;
  };
  uint64_t line_start = 0, params_size = 0;
  if (!dextest::read_uleb(bytes, pos, line_start) ||
      !dextest::read_uleb(bytes, pos, params_size)) {
    return 0;
  }
  for (uint64_t i = 0; i < params_size; ++i) {
    uint64_t t = 0;
    if (!dextest::read_uleb(bytes, pos, t)) return 0;
  }
  while (pos < bytes.size()) {
    uint8_t op = bytes[pos++];
    if (op == 0x00) return pos;  // DBG_END_SEQUENCE
    if (op == 0x01) {
      uint64_t v = 0;
      if (!dextest::read_uleb(bytes, pos, v)) return 0;
    } else if (op == 0x02) {
      int64_t v = 0;
      if (!read_sleb(bytes, pos, v)) return 0;
    } else if (op == 0x03) {
      uint64_t a = 0, c = 0, d = 0;
      if (!dextest::read_uleb(bytes, pos, a) ||
          !dextest::read_uleb(bytes, pos, c) ||
          !dextest::read_uleb(bytes, pos, d)) {
        return 0;
      }
    } else if (op == 0x04) {
      uint64_t a = 0, c = 0, d = 0, e = 0;
      if (!dextest::read_uleb(bytes, pos, a) ||
          !dextest::read_uleb(bytes, pos, c) ||
          !dextest::read_uleb(bytes, pos, d) ||
          !dextest::read_uleb(bytes, pos, e)) {
        return 0;
      }
    } else if (op == 0x05 || op == 0x06) {
      uint64_t a = 0;
      if (!dextest::read_uleb(bytes, pos, a)) return 0;
    } else if (op == 0x07 || op == 0x08) {
      // 无操作数。
    } else if (op == 0x09) {
      uint64_t a = 0;
      if (!dextest::read_uleb(bytes, pos, a)) return 0;
    } else {
      // 特殊操作码 0x0a..0xff：无操作数。
    }
  }
  return 0;
}

// D-INT-37：debug_info 各项紧密排列——下一项偏移恰为上一项
// DBG_END_SEQUENCE 之后；段尾（加段边界填充后）等于 map_list 偏移。
// 不要求逐项 %4==0（D-INT-34 的逐项 align4 在项间塞 0x00 填充，ART
// 顺序解析时被带偏而报 "Section overlap or out-of-order map"）。
static void check_debug_info_tight(const std::vector<uint8_t>& bytes) {
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
  std::set<uint32_t> offs_set;
  for (const auto& m : methods) {
    if (m.debug_off != 0) offs_set.insert(m.debug_off);
  }
  if (offs_set.empty()) return;
  std::vector<uint32_t> offs(offs_set.begin(), offs_set.end());
  uint32_t map_off = dextest::rd32(bytes, 52);
  size_t pos = offs[0];
  for (size_t k = 0; k < offs.size(); ++k) {
    CHECK_MSG(pos == offs[k], "debug_info 项不连续");
    size_t end = parse_debug_info_item_test(bytes, pos);
    CHECK_MSG(end != 0, "debug_info 项解析失败");
    if (end == 0) return;
    pos = end;
  }
  CHECK_MSG(pos <= map_off, "debug_info 段尾超过 map_list");
  CHECK_MSG((pos + 3) / 4 * 4 == map_off, "debug_info 段尾与 map_list 不衔接");
  for (size_t i = pos; i < map_off; ++i) {
    CHECK_MSG(bytes[i] == 0, "debug_info 段边界填充非零");
  }
}

static void test_section_alignment() {
  // D-INT-32 回归：各段起始偏移一律 4 字节对齐。ART 校验 dex 时要求
  // map_list 登记的每个段偏移 %4==0；演示 DEX 曾因 TYPE_LIST 落在
  // 1053（%4=1）、CLASS_DATA 落在 1113（%4=1）被整包拒，启动闪退。
  // 注意：string_data 只要求段首对齐，项间须紧密排列（D-INT-35），
  // 不要求逐项 %4==0；debug_info 同理（D-INT-37）。
  auto check_aligned = [&](const std::vector<uint8_t>& bytes) {
    // map_list：每条 off %4==0。
    uint32_t map_off = dextest::rd32(bytes, 52);
    CHECK(map_off % 4 == 0);
    uint32_t count = dextest::rd32(bytes, map_off);
    CHECK(count > 0);
    for (uint32_t i = 0; i < count; ++i) {
      size_t e = map_off + 4 + i * 12;
      uint32_t off = dextest::rd32(bytes, e + 8);
      CHECK_MSG(off % 4 == 0, "map_list 条目偏移未对齐");
    }
    // 每个 code_item 偏移 %4==0（G14）；debug_info 只要求段首对齐，
    // 逐项须紧密排列（D-INT-37），不要求逐项 %4==0。
    for (const auto& m : dextest::parse_methods(bytes)) {
      CHECK(m.code_off % 4 == 0);
    }
    // debug_info：各项紧密排列、段尾与 map_list 衔接。
    check_debug_info_tight(bytes);
    // string_data：段首对齐已由 map_list 条目覆盖；各项紧密排列。
    check_string_data_tight(bytes);
  };
  // 演示工程同规模：双载体类（含权限 + 广播事件）。
  {
    CarrierSet set = both_carriers();
    Diagnostics diags;
    std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
    CHECK(!diags.has_errors());
    check_aligned(bytes);
    Diagnostics vdiags;
    CHECK(verify_dex_bytes(bytes, vdiags));
  }
  // 边界：类名长度 1..8 轮换，string_data 段尾余数全覆盖——无论前置
  // 变长段结尾落在哪，type_list / class_data 仍须对齐。带参方法
  // "(I)V" 强制出 type_list，行号 42 强制出 debug_info。
  for (int len = 1; len <= 8; ++len) {
    CarrierSet set;
    set.dex_version = 38;
    CarrierClass cls;
    cls.binary_name = "t/" + std::string(static_cast<size_t>(len), 'A');
    cls.super_name = "java/lang/Object";
    CarrierMethod m;
    m.name = "run";
    m.descriptor = "(I)V";
    m.access_flags = 0x1 | 0x8;  // PUBLIC|STATIC
    m.code = {0x0012, 0x000e};   // const/4 v0, 0; return-void
    m.registers_size = 1;
    m.ins_size = 1;
    m.outs_size = 0;
    m.debug_line = 42;
    cls.methods.push_back(m);
    set.classes.push_back(cls);
    Diagnostics diags;
    std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
    CHECK_MSG(!diags.has_errors(), "边界合成集发射失败");
    if (diags.has_errors()) continue;
    check_aligned(bytes);
    Diagnostics vdiags;
    CHECK(verify_dex_bytes(bytes, vdiags));
  }
}

static void test_string_data_tightly_packed() {
  // D-INT-35：多个 1 字符短字符串（每项 3 字节：uleb128 长度 1 +
  // 内容 1 + NUL 1）——D-INT-34 的逐项 align4 会在它们之间塞 0x00
  // 填充，ART 按顺序走 string_data 段时会把填充当成长度 0 的字符
  // 串头而报 "String longer than indicated size 0"。断言各项紧密
  // 排列，且独立校验器通过。
  CarrierSet set;
  set.dex_version = 38;
  CarrierClass cls;
  cls.binary_name = "t/S";
  cls.super_name = "java/lang/Object";
  for (char c = 'a'; c <= 'e'; ++c) {
    CarrierMethod m;
    m.name = std::string(1, c);
    m.descriptor = "()V";
    m.access_flags = 0x1 | 0x8;  // PUBLIC|STATIC
    m.code = {0x000e};           // return-void
    m.registers_size = 0;
    m.ins_size = 0;
    m.outs_size = 0;
    m.debug_line = 0;
    cls.methods.push_back(m);
  }
  set.classes.push_back(cls);
  Diagnostics diags;
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
  CHECK_MSG(!diags.has_errors(), "短串合成集发射失败");
  if (diags.has_errors()) return;
  check_string_data_tight(bytes);
  // 确认用例确实命中错法形状：至少 3 个 1 字符短串（3 字节项）。
  uint32_t string_ids_off = dextest::rd32(bytes, 60);
  uint32_t n = dextest::rd32(bytes, 56);
  int short_items = 0;
  for (uint32_t i = 0; i < n; ++i) {
    uint32_t sdo = dextest::rd32(bytes, string_ids_off + i * 4);
    size_t pos = sdo;
    uint64_t sz = 0;
    CHECK(dextest::read_uleb(bytes, pos, sz));
    size_t start = pos;
    while (pos < bytes.size() && bytes[pos] != 0) ++pos;
    if (pos - start == 1) ++short_items;
  }
  CHECK_MSG(short_items >= 3, "短串用例须含至少 3 个 1 字符短串");
  Diagnostics vdiags;
  CHECK(verify_dex_bytes(bytes, vdiags));
}

static void test_debug_info_tightly_packed() {
  // D-INT-37：debug_info 项长度非 4 倍数（6/7 字节）时，D-INT-34 的
  // 逐项 align4 会在项间塞 0x00 填充，ART 顺序解析 debug_info 段算段
  // 尾时被带偏，走偏后段尾 1375 超过 map_list 开头 1364 而报
  // "Section overlap or out-of-order map: 55f, 554"。断言各项紧密
  // 排列、段尾与 map_list 衔接，且独立校验器通过。
  // 行号 1/42/200：line_start 分别占 1/1/2 字节 uleb，项长 6/6/7
  // 字节，覆盖 %4 余数 2 与 3。
  CarrierSet set;
  set.dex_version = 38;
  CarrierClass cls;
  cls.binary_name = "t/D";
  cls.super_name = "java/lang/Object";
  const uint32_t kLines[] = {1, 42, 200};
  const char* kNames[] = {"m1", "m2", "m3"};
  for (int i = 0; i < 3; ++i) {
    CarrierMethod m;
    m.name = kNames[i];
    m.descriptor = "()V";
    m.access_flags = 0x1 | 0x8;  // PUBLIC|STATIC
    m.code = {0x000e};           // return-void
    m.registers_size = 0;
    m.ins_size = 0;
    m.outs_size = 0;
    m.debug_line = kLines[i];
    cls.methods.push_back(m);
  }
  set.classes.push_back(cls);
  Diagnostics diags;
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
  CHECK_MSG(!diags.has_errors(), "变长 debug_info 合成集发射失败");
  if (diags.has_errors()) return;
  check_debug_info_tight(bytes);
  // 确认用例确实命中错法形状：至少一项长度 %4 != 0。
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
  std::set<uint32_t> offs_set;
  for (const auto& m : methods) {
    if (m.debug_off != 0) offs_set.insert(m.debug_off);
  }
  CHECK_MSG(offs_set.size() == 3, "须有 3 项 debug_info");
  bool has_odd_len = false;
  {
    std::vector<uint32_t> offs(offs_set.begin(), offs_set.end());
    for (size_t k = 0; k < offs.size(); ++k) {
      size_t end = parse_debug_info_item_test(bytes, offs[k]);
      CHECK_MSG(end != 0, "debug_info 项解析失败");
      if (end == 0) return;
      if ((end - offs[k]) % 4 != 0) has_odd_len = true;
    }
  }
  CHECK_MSG(has_odd_len, "须至少一项 debug_info 长度非 4 倍数");
  Diagnostics vdiags;
  CHECK(verify_dex_bytes(bytes, vdiags));
}

static void test_map_debug_info_type_code() {
  // D-INT-36：debug_info 段在 map 里必须登记为 0x2003
  // （TYPE_DEBUG_INFO_ITEM），绝不能登记成 0x2006
  // （TYPE_ANNOTATIONS_DIRECTORY_ITEM）。上一轮发射器把 debug_info
  // 登记成 0x2006，ART 按注解目录解析 debug_info 字节，读出
  // field_idx 0x0e060001（field_ids 只有 2 个）而报
  // "Bad index for field annotation: e060001 >= 2"，整包被拒。
  // 本轮同时核对 map 其余 12 条的类型码与段内容逐一相符。
  CarrierSet set = both_carriers();
  Diagnostics diags;
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
  CHECK_MSG(!diags.has_errors(), "双载体合成集发射失败");
  if (diags.has_errors()) return;
  uint32_t map_off = dextest::rd32(bytes, 52);
  uint32_t count = dextest::rd32(bytes, map_off);
  std::set<uint16_t> types;
  uint32_t debug_entry_off = 0;
  bool has_debug = false;
  for (uint32_t i = 0; i < count; ++i) {
    size_t e = map_off + 4 + i * 12;
    uint16_t type = dextest::rd16(bytes, e);
    uint32_t off = dextest::rd32(bytes, e + 8);
    CHECK_MSG(types.insert(type).second, "map 类型重复");
    if (type == 0x2003) {
      has_debug = true;
      debug_entry_off = off;
    }
    CHECK_MSG(type != 0x2006,
              "map 里不得出现 0x2006（本 DEX 无注解目录）");
  }
  CHECK_MSG(has_debug, "含 debug_info 的 DEX 须在 map 里登记 0x2003");
  // 其余 12 条的类型码逐一核对：13 条不多不少。
  static const uint16_t kExpected[] = {0x0000, 0x0001, 0x0002, 0x0003,
                                       0x0004, 0x0005, 0x0006, 0x1000,
                                       0x1001, 0x2000, 0x2001, 0x2002,
                                       0x2003};
  CHECK_MSG(count == sizeof(kExpected) / sizeof(kExpected[0]),
            "map 条目数须为 13");
  for (uint16_t t : kExpected) {
    CHECK_MSG(types.count(t) == 1, "map 类型集与预期不符");
  }
  // 0x2003 条目的偏移须是首个 code_item 的 debug_info_off。
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
  uint32_t first_debug = 0;
  for (const auto& m : methods) {
    if (m.debug_off != 0) {
      first_debug = m.debug_off;
      break;
    }
  }
  CHECK(first_debug != 0);
  CHECK_MSG(debug_entry_off == first_debug,
            "0x2003 条目偏移须等于首个 debug_info_off");
  Diagnostics vdiags;
  CHECK(verify_dex_bytes(bytes, vdiags));
}

static void test_dex_backend_driver() {
  {
    // 需要载体类的工程：产出非空 DexFile，计数与发射器一致。
    Diagnostics diags;
    IrModule ir = make_ir({"申请权限完毕"});
    DexBackend backend(ir, nullptr, diags);
    DexFile dex = backend.emit_dex();
    CHECK(!diags.has_errors());
    CHECK(!dex.bytes.empty());
    // Activity 类：6 + 超类 3
    // （第 4 阶段 C13：+ nativeOnTaskEvent；S4-CF-N2 (a)：+ 4，
    // 原生 onCreate 包装——自身 onCreate、super NativeActivity
    // .onCreate、Activity.getWindow、Window.takeSurface；
    // S4-CF-N4 (b)：+ 7——takeInputQueue、dispatch ×2 自身、
    // native 声明 ×2、super NativeActivity.dispatch ×2；
    // S4-DBG：+ 32——7 个 debug native 声明 + 6 个 debug 方法 +
    // 19 个平台方法引用净增；D-INT-114：+ 2——Resources.
    // getIdentifier 与 getDimensionPixelSize（状态栏高）；D-INT-115：
    // -1——getIdentifier/getDimensionPixelSize 随状态栏读法删（-2）、
    // dispatch 探针 native 声明 +1；字段
    // +16——13 个 debug 字段 + 3 个 DisplayMetrics 字段，见
    // test_emit_both_carriers；S4-SF：方法 +16、字段 +18（同上）；
    // 面板圆角卡片：方法 +1、字段 +3（同上）。
    CHECK(dex.method_ref_count == 70);
    CHECK(dex.field_ref_count == 38);
    Diagnostics vdiags;
    CHECK(verify_dex_bytes(dex.bytes, vdiags));
  }
  {
    // 问候程序形态：无事件 → 空 DexFile，无错误。
    Diagnostics diags;
    IrModule ir = make_ir({});
    DexBackend backend(ir, nullptr, diags);
    DexFile dex = backend.emit_dex();
    CHECK(!diags.has_errors());
    CHECK(dex.bytes.empty());
    CHECK(dex.method_ref_count == 0);
    CHECK(dex.field_ref_count == 0);
  }
}

static void test_write_line_map() {
  Diagnostics diags;
  IrModule ir = make_ir({"申请权限完毕", "获得广播"});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  std::vector<LineMapEntry> entries = carrier_line_map(ir, set);
  std::string path = "/tmp/tiedirect-s2-dex-line-map.txt";
  Diagnostics wdiags;
  CHECK(write_line_map(path, entries, wdiags));
  std::ifstream in(path);
  CHECK(in.good());
  std::string content((std::istreambuf_iterator<char>(in)),
                      std::istreambuf_iterator<char>());
  CHECK(content.find("TieDirectActivity.onRequestPermissionsResult 42 -> "
                     "活动.t:42") != std::string::npos);
  CHECK(content.find("TieDirectReceiver.onReceive 42 -> 活动.t:42") !=
        std::string::npos);
  CHECK(content.find("-> template") != std::string::npos);
  // 写到不存在的目录 → TD-D-113。
  Diagnostics bdiags;
  CHECK(!write_line_map("/nonexistent-dir-xyz/line-map.txt", entries, bdiags));
  CHECK(bdiags.has_errors());
  CHECK(bdiags.first_error().code == "TD-D-113");
}

// 第 4 阶段 C14：状态机行号映射（设计稿 §6.7 / §12 C14 行）。
// 手工 IR（与 tests/ir 的带行号探针程序同款形态）：
//   示例.主窗口.取标题，2 段（段 0 -> 主.t:10，段 1 -> 主.t:13），
//   帧 10 字段（7 固定前缀 + __live_本对象 + __live_问候__0 +
//   __await_task_0）。
static IrModule make_coro_ir() {
  IrModule ir;
  ir.module_name = "示例";
  ir.files = {"主.t"};
  auto i32 = [] {
    IrType t;
    t.kind = IrTypeKind::I32;
    return t;
  };
  auto text = [] {
    IrType t;
    t.kind = IrTypeKind::Text;
    return t;
  };
  IrClass frame;
  frame.qualified_name = "示例.主窗口.取标题$Frame";
  auto add_field = [&](const std::string& name, const IrType& type) {
    IrField f;
    f.name = name;
    f.type = type;
    frame.fields.push_back(f);
  };
  add_field("__state", i32());
  IrType ptr;
  ptr.kind = IrTypeKind::Ptr;
  add_field("__task", ptr);
  add_field("__err_code", i32());
  add_field("__err_msg", text());
  IrType boolean;
  boolean.kind = IrTypeKind::Bool;
  add_field("__cancelled", boolean);
  add_field("__home_sched", i32());
  add_field("__result", ptr);
  add_field("__live_本对象", text());
  add_field("__live_问候__0", text());
  IrType task;
  task.kind = IrTypeKind::Task;
  task.element = std::make_shared<IrType>(text());
  add_field("__await_task_0", task);
  ir.classes.push_back(frame);
  IrFunction fn;
  fn.qualified_name = "示例.主窗口.取标题";
  fn.is_state_machine = true;
  fn.state_machine_segments = 2;
  fn.state_machine_segment_lines = {
      StateMachineSegmentLine{0, make_range(0, 10, 1)},
      StateMachineSegmentLine{1, make_range(0, 13, 1)},
  };
  auto add_debug = [&](const std::string& field, const std::string& source,
                       uint32_t line) {
    StateMachineFrameField ff;
    ff.field = field;
    ff.source = source;
    ff.range = make_range(0, line, 1);
    fn.state_machine_frame_fields.push_back(ff);
  };
  add_debug("__state", "__state", 9);
  add_debug("__task", "__task", 9);
  add_debug("__err_code", "__err_code", 9);
  add_debug("__err_msg", "__err_msg", 9);
  add_debug("__cancelled", "__cancelled", 9);
  add_debug("__home_sched", "__home_sched", 9);
  add_debug("__result", "__result", 9);
  add_debug("__live_本对象", "本对象", 9);
  add_debug("__live_问候__0", "问候", 10);
  add_debug("__await_task_0", "t", 12);
  ir.functions.push_back(fn);
  return ir;
}

static bool line_map_has(const std::vector<LineMapEntry>& entries,
                         const std::string& formatted) {
  for (const LineMapEntry& e : entries)
    if (format_line_map_entry(e) == formatted) return true;
  return false;
}

static void test_state_machine_line_map() {
  IrModule ir = make_coro_ir();
  std::vector<LineMapEntry> entries = state_machine_line_map(ir);
  // 2 段 + 10 帧字段 = 12 条，覆盖全部段与全部帧字段。
  CHECK(entries.size() == 12);
  CHECK(line_map_has(entries,
                     "示例.主窗口.取标题$StateMachine 0 -> 主.t:10"));
  CHECK(line_map_has(entries,
                     "示例.主窗口.取标题$StateMachine 1 -> 主.t:13"));
  CHECK(line_map_has(entries,
                     "示例.主窗口.取标题$Frame.__state 0 -> 主.t:9"));
  CHECK(line_map_has(entries,
                     "示例.主窗口.取标题$Frame.__live_本对象 7 -> 主.t:9"));
  CHECK(line_map_has(entries,
                     "示例.主窗口.取标题$Frame.__live_问候__0 8 -> 主.t:10"));
  CHECK(line_map_has(entries,
                     "示例.主窗口.取标题$Frame.__await_task_0 9 -> 主.t:12"));
  for (const LineMapEntry& e : entries) {
    if (e.dex_name.find("$StateMachine") != std::string::npos)
      CHECK(e.source == "state_machine");
    if (e.dex_name.find("$Frame.") != std::string::npos)
      CHECK(e.source == "frame_field");
  }
  // 写盘 → 读回 → 查表（段号 -> 行正确；帧字段按名+序号可查）。
  std::string path = "/tmp/tiedirect-c14-line-map.txt";
  Diagnostics wdiags;
  CHECK(write_line_map(path, entries, wdiags));
  std::vector<LineMapEntry> back;
  std::string error;
  CHECK(parse_line_map(path, &back, &error));
  CHECK(back.size() == entries.size());
  std::string file;
  uint32_t line = 0;
  CHECK(lookup_line_map(back, "示例.主窗口.取标题$StateMachine", 1, &file,
                        &line));
  CHECK(file == "主.t");
  CHECK(line == 13);
  CHECK(lookup_line_map(back, "示例.主窗口.取标题$StateMachine", 0, &file,
                        &line));
  CHECK(line == 10);
  CHECK(lookup_line_map(back, "示例.主窗口.取标题$Frame.__live_问候__0",
                        8, &file, &line));
  CHECK(file == "主.t");
  CHECK(line == 10);
  CHECK(!lookup_line_map(back, "示例.主窗口.取标题$StateMachine", 2, &file,
                         &line));
  CHECK(!lookup_line_map(back, "示例.主窗口.不存在$StateMachine", 0, &file,
                         &line));
  // 读不到 / 格式错误 → false。
  CHECK(!parse_line_map("/nonexistent-dir-xyz/line-map.txt", &back, &error));
  CHECK(!error.empty());
  {
    std::string bad_path = "/tmp/tiedirect-c14-line-map-bad.txt";
    std::ofstream bad(bad_path, std::ios::binary | std::ios::trunc);
    bad << "示例.主窗口.取标题$StateMachine 0 -> 主.t:10\n";
    bad << "这一行没有箭头\n";
    bad.close();
    CHECK(!parse_line_map(bad_path, &back, &error));
    CHECK(!error.empty());
  }
}

// --- try-catch-finally (stage-3 W2) -----------------------------------------
// Synthetic CarrierSet with three try methods (no type-index dependent
// opcodes in the bodies: throw / move-exception / goto / return only,
// so the tests never hardcode a type index):
//   demoTyped     throw v0; return; move-exception v0; return
//                 try [0,1) -> IOException @2
//   demoCatchAll  throw v0; return; move-exception v0; throw v0
//                 try [0,1) -> catch-all @2 (finally rethrow)
//   demoOdd       throw v0; move-exception v0; return (3 code units)
//                 try [0,1) -> IOException @1 (odd insns: 2-byte pad)
//   demoTwo       throw v0; return; move-exception v0; return;
//                 move-exception v0; return (6 code units)
//                 try [0,3) -> IOException @2, try [1,2) -> Exception @4
//                 (nested: containment, not partial overlap)
static CarrierSet try_carriers() {
  CarrierSet set;
  set.dex_version = 38;
  CarrierClass cls;
  cls.binary_name = "test/TryDemo";
  cls.super_name = "java/lang/Object";
  auto add = [&](const std::string& name, std::vector<uint16_t> code,
                 std::vector<DexTryItem> tries) {
    CarrierMethod m;
    m.name = name;
    m.descriptor = "()V";
    m.access_flags = 0x1 | 0x8;  // PUBLIC|STATIC
    m.code = code;
    m.registers_size = 1;
    m.ins_size = 0;
    m.outs_size = 0;
    m.debug_line = 0;
    m.tries = std::move(tries);
    cls.methods.push_back(m);
  };
  auto handler = [](const std::string& type, uint16_t addr) {
    DexTryHandler h;
    h.type_desc = type;
    h.handler_addr = addr;
    return h;
  };
  auto item = [](uint16_t start, uint16_t count,
                 std::vector<DexTryHandler> hs) {
    DexTryItem t;
    t.start_addr = start;
    t.insn_count = count;
    t.handlers = std::move(hs);
    return t;
  };
  // Code units carry the opcode in the LOW byte (as in the existing
  // fixtures: 0x000e = return-void, 0x0170 = invoke-direct): throw v0
  // is 0x0027, move-exception v0 is 0x000d.
  add("demoTyped", {0x0027, 0x000e, 0x000d, 0x000e},
      {item(0, 1, {handler("Ljava/io/IOException;", 2)})});
  add("demoCatchAll", {0x0027, 0x000e, 0x000d, 0x0027},
      {item(0, 1, {handler("", 2)})});
  add("demoOdd", {0x0027, 0x000d, 0x000e},
      {item(0, 1, {handler("Ljava/io/IOException;", 1)})});
  add("demoTwo", {0x0027, 0x000e, 0x000d, 0x000e, 0x000d, 0x000e},
      {item(0, 3,
            {handler("Ljava/io/IOException;", 2)}),
       item(1, 2,
            {handler("Ljava/lang/Exception;", 4)})});
  set.classes.push_back(cls);
  return set;
}

static std::vector<uint8_t> try_dex() {
  CarrierSet set = try_carriers();
  Diagnostics diags;
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
  if (diags.has_errors()) {
    std::printf("try_dex emit failed: %s\n",
                diags.first_error().message.c_str());
  }
  return bytes;
}

// Resolve a type index to its descriptor string.
static std::string type_desc_at(const std::vector<uint8_t>& b,
                                uint32_t idx) {
  uint32_t type_ids_off = dextest::rd32(b, 68);
  uint32_t string_ids_off = dextest::rd32(b, 60);
  uint32_t sidx = dextest::rd32(b, type_ids_off + idx * 4);
  uint32_t sdo = dextest::rd32(b, string_ids_off + sidx * 4);
  size_t pos = sdo;
  uint64_t n = 0;
  dextest::read_uleb(b, pos, n);
  std::string s;
  while (pos < b.size() && b[pos] != 0)
    s.push_back(static_cast<char>(b[pos++]));
  return s;
}

static uint32_t type_ids_size_of(const std::vector<uint8_t>& b) {
  return dextest::rd32(b, 64);
}

static const dextest::TestMethod* find_method(
    const std::vector<dextest::TestMethod>& methods, const char* name) {
  for (const auto& m : methods)
    if (m.name == name) return &m;
  return nullptr;
}

static void test_emit_try() {
  std::vector<uint8_t> bytes = try_dex();
  CHECK(!bytes.empty());
  Diagnostics vdiags;
  CHECK_MSG(verify_dex_bytes(bytes, vdiags),
            "try DEX must pass the independent verifier");
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
  const dextest::TestMethod* typed = find_method(methods, "demoTyped");
  const dextest::TestMethod* call = find_method(methods, "demoCatchAll");
  const dextest::TestMethod* odd = find_method(methods, "demoOdd");
  const dextest::TestMethod* two = find_method(methods, "demoTwo");
  CHECK(typed != nullptr && call != nullptr && odd != nullptr &&
        two != nullptr);
  if (!typed || !call || !odd || !two) return;

  // demoTyped: tries_size 1, try_item, handler list with the typed
  // catch. code_off is 4-aligned; insns 4 (even) so no padding.
  // try_item 布局（规范，D-INT-53）：start_addr 是 uint（4 字节）、
  // insn_count 在 +4、handler_off 在 +6（相对 handlers 列表首字节）。
  {
    size_t base = typed->code_off;
    CHECK(dextest::rd16(bytes, base + 6) == 1);  // tries_size
    uint32_t insns = dextest::rd32(bytes, base + 12);
    CHECK(insns == 4);
    size_t try_base = base + 16 + insns * 2;
    CHECK(dextest::rd32(bytes, try_base) == 0);      // start_addr (uint)
    CHECK(dextest::rd16(bytes, try_base + 4) == 1);  // insn_count
    uint16_t hoff = dextest::rd16(bytes, try_base + 6);
    // handler_off 相对 handlers 列表首字节（D-INT-53），第一项在
    // 列表+1（size uleb 占 1 字节）。
    CHECK(hoff == 1);
    size_t list = try_base + 8;  // 1 try_item × 8 字节
    CHECK(bytes[list] == 0x01);      // handler list count
    CHECK(bytes[list + hoff] == 0x01);  // size: 1 typed handler
    uint8_t type_idx = bytes[list + hoff + 1];
    CHECK(type_idx < type_ids_size_of(bytes));
    CHECK(type_desc_at(bytes, type_idx) == "Ljava/io/IOException;");
    CHECK(bytes[list + hoff + 2] == 0x02);  // handler addr
  }
  // demoCatchAll: pure catch-all encodes as size 0 (spec: non-positive
  // means a catch-all follows; -0 == 0), then the catch-all address.
  {
    size_t base = call->code_off;
    CHECK(dextest::rd16(bytes, base + 6) == 1);
    uint32_t insns = dextest::rd32(bytes, base + 12);
    size_t try_base = base + 16 + insns * 2;
    uint16_t hoff = dextest::rd16(bytes, try_base + 6);
    CHECK(hoff == 1);
    size_t list = try_base + 8;
    CHECK(bytes[list] == 0x01);  // handler list count
    CHECK(bytes[list + hoff] == 0x00);      // size 0 = pure catch-all
    CHECK(bytes[list + hoff + 1] == 0x02);  // catch-all addr
  }
  // demoOdd: 3 insns (odd) -> 2 bytes of zero padding before the
  // try_items, which must land 4-aligned.
  {
    size_t base = odd->code_off;
    CHECK(dextest::rd16(bytes, base + 6) == 1);
    uint32_t insns = dextest::rd32(bytes, base + 12);
    CHECK(insns == 3);
    CHECK(bytes[base + 16 + 6] == 0x00);
    CHECK(bytes[base + 16 + 7] == 0x00);
    size_t try_base = base + 16 + insns * 2 + 2;
    CHECK((try_base % 4) == 0);
    CHECK(dextest::rd32(bytes, try_base) == 0);
    CHECK(dextest::rd16(bytes, try_base + 4) == 1);
    uint16_t hoff = dextest::rd16(bytes, try_base + 6);
    CHECK(hoff == 1);
    size_t list = try_base + 8;
    CHECK(bytes[list] == 0x01);  // handler list count
    CHECK(bytes[list + hoff] == 0x01);  // size: 1 typed handler
    CHECK(type_desc_at(bytes, bytes[list + hoff + 1]) ==
          "Ljava/io/IOException;");
    CHECK(bytes[list + hoff + 2] == 0x01);  // handler addr
  }
  // demoTwo: two try_items, nested (containment), two handler entries.
  {
    size_t base = two->code_off;
    CHECK(dextest::rd16(bytes, base + 6) == 2);
    uint32_t insns = dextest::rd32(bytes, base + 12);
    size_t try_base = base + 16 + insns * 2;
    CHECK(dextest::rd32(bytes, try_base) == 0);
    CHECK(dextest::rd16(bytes, try_base + 4) == 3);
    CHECK(dextest::rd32(bytes, try_base + 8) == 1);
    CHECK(dextest::rd16(bytes, try_base + 12) == 2);
    uint16_t hoff0 = dextest::rd16(bytes, try_base + 6);
    uint16_t hoff1 = dextest::rd16(bytes, try_base + 14);
    CHECK(hoff0 == 1);
    // 第二项在第一项之后：第一项 3 字节（size + type + addr），
    // 故 hoff1 == 1 + 3 == 4。
    CHECK(hoff1 == 4);
    size_t list = try_base + 16;  // 2 try_items × 8 字节
    size_t list0 = list + hoff0;
    size_t list1 = list + hoff1;
    CHECK(bytes[list] == 0x02);  // handler list count
    CHECK(bytes[list0] == 0x01);      // size: 1 typed handler
    CHECK(type_desc_at(bytes, bytes[list0 + 1]) ==
          "Ljava/io/IOException;");
    CHECK(bytes[list0 + 2] == 0x02);  // handler addr
    CHECK(bytes[list1] == 0x01);
    CHECK(type_desc_at(bytes, bytes[list1 + 1]) ==
          "Ljava/lang/Exception;");
    CHECK(bytes[list1 + 2] == 0x04);
  }
  // Determinism: a second emission is byte-identical.
  Diagnostics diags2;
  std::vector<uint8_t> bytes2 =
      emit_dex_bytes(try_carriers(), nullptr, diags2, nullptr);
  CHECK(!diags2.has_errors());
  CHECK(bytes == bytes2);
}

static void test_emit_try_self_check() {
  // Partially overlapping try ranges are rejected by the emitter
  // self-check (item 56), not silently emitted.
  CarrierSet set;
  set.dex_version = 38;
  CarrierClass cls;
  cls.binary_name = "test/TryBad";
  cls.super_name = "java/lang/Object";
  CarrierMethod m;
  m.name = "demo";
  m.descriptor = "()V";
  m.access_flags = 0x1 | 0x8;
  m.code = {0x0027, 0x000e, 0x000d, 0x000e, 0x000d, 0x000e};
  m.registers_size = 1;
  DexTryItem t0;
  t0.start_addr = 0;
  t0.insn_count = 3;
  DexTryHandler h0;
  h0.type_desc = "Ljava/io/IOException;";
  h0.handler_addr = 2;
  t0.handlers = {h0};
  DexTryItem t1;
  t1.start_addr = 2;
  t1.insn_count = 3;
  DexTryHandler h1;
  h1.type_desc = "Ljava/lang/Exception;";
  h1.handler_addr = 4;
  t1.handlers = {h1};
  m.tries = {t0, t1};
  cls.methods.push_back(m);
  set.classes.push_back(cls);
  Diagnostics diags;
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
  CHECK(bytes.empty());
  CHECK(diags.has_errors());
  CHECK(diags.first_error().code == "TD-D-114");
  CHECK(diags.first_error().message.find("自验项 56") !=
        std::string::npos);
}

// --- synthetic inner classes / lifecycle overrides (stage-3 W3) ---------
// Hand-built IR mirroring the pipeline output (same shape as the
// carrier-template tests): synthetic class 示例.主窗口$1 (Runnable,
// int + text captures) + onCreate lifecycle override.
static IrType w3_i32_type() {
  IrType t;
  t.kind = IrTypeKind::I32;
  return t;
}
static IrType w3_text_type() {
  IrType t;
  t.kind = IrTypeKind::Text;
  return t;
}
static IrType w3_void_type() { return IrType{}; }
static IrType w3_class_type(const std::string& name) {
  IrType t;
  t.kind = IrTypeKind::Class;
  t.qualified_name = name;
  return t;
}

static IrModule make_synth_ir() {
  IrModule ir;
  ir.module_name = "com.example.demo";
  ir.files = {"主.t"};
  IrSyntheticClass sc;
  sc.qualified_name = "示例.主窗口$1";
  sc.super_name = "java.lang.Object";
  sc.interfaces = {"java.lang.Runnable"};
  IrField cap_n;
  cap_n.name = "__cap_n";
  cap_n.type = w3_i32_type();
  IrField cap_t;
  cap_t.name = "__capref_0";
  cap_t.type = w3_text_type();
  sc.captured_fields = {cap_n, cap_t};
  IrFunction run;
  run.qualified_name = "示例.主窗口$1.run";
  run.class_name = "示例.主窗口$1";
  run.signature.return_type = w3_void_type();
  run.signature.has_this = true;
  run.signature.this_type = w3_class_type("示例.主窗口$1");
  run.signature.name = "run";
  run.signature.qualified_name = "示例.主窗口$1.run";
  run.params = {IrParam{"本对象", w3_class_type("示例.主窗口$1"), 0}};
  run.range = make_range(0, 10, 1);
  sc.methods.push_back(run);
  ir.synthetic_classes.push_back(sc);
  IrFunction on_create;
  on_create.qualified_name = "示例.演示.主窗口.onCreate";
  on_create.class_name = "示例.演示.主窗口";
  on_create.is_lifecycle_override = true;
  on_create.signature.return_type = w3_void_type();
  on_create.signature.has_this = true;
  on_create.signature.this_type = w3_class_type("示例.演示.主窗口");
  on_create.signature.params = {w3_class_type("android/os/Bundle")};
  on_create.signature.name = "onCreate";
  on_create.signature.qualified_name = "示例.演示.主窗口.onCreate";
  on_create.params = {
      IrParam{"本对象", w3_class_type("示例.演示.主窗口"), 0},
      IrParam{"savedInstanceState", w3_class_type("android/os/Bundle"), 1}};
  on_create.range = make_range(0, 20, 1);
  ir.functions.push_back(on_create);
  return ir;
}

static const dextest::TestMethod* find_class_method(
    const std::vector<dextest::TestMethod>& methods,
    const std::string& class_desc, const std::string& name) {
  for (const auto& m : methods)
    if (m.class_desc == class_desc && m.name == name) return &m;
  return nullptr;
}

static std::vector<uint8_t> synth_dex() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();
  DexBackend backend(ir, nullptr, diags);
  DexFile dex = backend.emit_dex();
  if (diags.has_errors()) {
    std::printf("synth_dex build failed: %s\n",
                diags.first_error().message.c_str());
    return {};
  }
  return dex.bytes;
}

static void test_emit_synthetic_classes() {
  std::vector<uint8_t> bytes = synth_dex();
  CHECK(!bytes.empty());
  Diagnostics vdiags;
  CHECK_MSG(verify_dex_bytes(bytes, vdiags),
            "synthetic DEX must pass the independent verifier");
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
  const dextest::TestMethod* init = find_class_method(
      methods, "L示例/主窗口$1;", "<init>");
  const dextest::TestMethod* run =
      find_class_method(methods, "L示例/主窗口$1;", "run");
  const dextest::TestMethod* on_create = find_class_method(
      methods, "Lcom/example/demo/TieDirectActivity;", "onCreate$td");
  CHECK(init != nullptr && run != nullptr && on_create != nullptr);
  if (!init || !run || !on_create) return;
  CHECK(init->descriptor == "(ILjava/lang/String;)V");
  CHECK(init->registers == 3);
  CHECK(init->code.size() == 8);
  if (init->code.size() == 8) {
    CHECK(init->code[0] == 0x1070);  // invoke-direct {v0}, 1 arg
    CHECK((init->code[3] & 0xFF) == 0x59);  // iput v1, v0
    CHECK((init->code[5] & 0xFF) == 0x5b);  // iput-object v2, v0
    CHECK(init->code[7] == 0x000e);         // return-void
  }
  CHECK(run->descriptor == "()V");
  CHECK(run->code == std::vector<uint16_t>{0x000e});  // 空体编译为 return-void
  CHECK(on_create->descriptor == "(Landroid/os/Bundle;)V");
  // 第 3 段 W4：编译体寄存器布局 = scratch v0-v2 + ins（this + 1 参）
  // = 5；W3 桩体只计 ins（2）。S4-CF-N3：原生模式下用户体已改名
  // onCreate$td（同名 onCreate 是 CF-1a 的包装体），故查 $td。
  CHECK(on_create->registers == 5);
  CHECK(on_create->code == std::vector<uint16_t>{0x000e});  // 空体编译为 return-void
  // Determinism: emit twice, byte-identical.
  std::vector<uint8_t> bytes2 = synth_dex();
  CHECK(bytes == bytes2);
}

// D-INT-74: 匿名类捕获包围活动实例（__capref_<N>）时，捕获字段类型、
// 构造器形参与 <init> 描述符里的活动链类必须改写为载体二进制名，
// 否则 ART 校验 run() 时无法对无 class_def 的 Tiecode 活动类证
// assignability，+10 落不到计数字段（V17 探针 2 = 0）。
static IrModule make_synth_ir_activity_capture() {
  IrModule ir;
  ir.module_name = "com.example.demo";
  ir.files = {"主.t"};
  // 活动类（在活动链内）：示例.代码演示.代码演示 : 结绳.安卓.活动。
  IrClass activity;
  activity.qualified_name = "示例.代码演示.代码演示";
  activity.base_name = "结绳.安卓.活动";
  ir.classes.push_back(activity);
  IrSyntheticClass sc;
  sc.qualified_name = "示例.代码演示.代码演示$1";
  sc.super_name = "java.lang.Object";
  sc.interfaces = {"java.lang.Runnable"};
  IrField capref;
  capref.name = "__capref_0";
  capref.type = w3_class_type("示例.代码演示.代码演示");
  sc.captured_fields = {capref};
  IrFunction run;
  run.qualified_name = "示例.代码演示.代码演示$1.run";
  run.class_name = "示例.代码演示.代码演示$1";
  run.signature.return_type = w3_void_type();
  run.signature.has_this = true;
  run.signature.this_type = w3_class_type("示例.代码演示.代码演示$1");
  run.signature.name = "run";
  run.signature.qualified_name = "示例.代码演示.代码演示$1.run";
  run.params = {
      IrParam{"本对象", w3_class_type("示例.代码演示.代码演示$1"), 0}};
  run.range = make_range(0, 10, 1);
  sc.methods.push_back(run);
  ir.synthetic_classes.push_back(sc);
  return ir;
}

static void test_dint74_activity_capture_carrier() {
  Diagnostics diags;
  IrModule ir = make_synth_ir_activity_capture();
  DexBackend backend(ir, nullptr, diags);
  DexFile dex = backend.emit_dex();
  CHECK(!diags.has_errors());
  if (diags.has_errors()) return;
  CHECK(!dex.bytes.empty());
  Diagnostics vdiags;
  CHECK_MSG(verify_dex_bytes(dex.bytes, vdiags),
            "D-INT-74 DEX must pass the independent verifier");
  std::vector<dextest::TestMethod> methods =
      dextest::parse_methods(dex.bytes);
  const dextest::TestMethod* init = find_class_method(
      methods, "L示例/代码演示/代码演示$1;", "<init>");
  CHECK(init != nullptr);
  if (init == nullptr) return;
  // 捕获字段类型与构造器形参均为载体（非 Tiecode 源码类）。
  CHECK_MSG(init->descriptor ==
                "(Lcom/example/demo/TieDirectActivity;)V",
            "D-INT-74: __capref_0 / <init> param must be the carrier");
}

static void test_emit_iput_self_check() {
  // <init> 的 iput 字段索引越界 → 发射器自验项 61（TD-D-114）。
  Diagnostics diags;
  IrModule ir = make_synth_ir();
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  for (CarrierClass& cls : set.classes) {
    if (cls.binary_name != "示例/主窗口$1") continue;
    for (CarrierMethod& m : cls.methods) {
      if (m.name == "<init>" && m.code.size() == 8) m.code[4] = 9999;
    }
  }
  Diagnostics ediags;
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, ediags, nullptr);
  CHECK(bytes.empty());
  CHECK(ediags.has_errors());
  CHECK(ediags.first_error().code == "TD-D-114");
  CHECK(ediags.first_error().message.find("自验项 61") !=
        std::string::npos);
}

// ---- 第 3 段 W5：E-1–E-7 查漏补缺测试 ----

// E-4：多点 debug_info 编码（ADVANCE_PC / ADVANCE_LINE 跳变）。
// line_start=10，映射点 (0,10) (3,12) (20,12) (21,50)：
//   p0：delta (0,0) → 特殊 0x0e；
//   p1：delta (3,2) → 特殊 0x0a+3*15+6 = 0x3d；
//   p2：addr delta 17 ≥ 15 → ADVANCE_PC 0x01 + 0x11，再特殊 0x0e；
//   p3：line delta 38 > 10 → ADVANCE_PC 0x01 + 0x01、ADVANCE_LINE
//        0x02 + sleb(38)=0x26，再特殊 0x0e。
static void test_debug_info_encoder_multi_point() {
  Diagnostics diags;
  std::vector<uint8_t> dbg =
      emit_debug_info(10, {{0, 10}, {3, 12}, {20, 12}, {21, 50}}, diags);
  CHECK(!diags.has_errors());
  std::vector<uint8_t> want = {0x0a, 0x00, 0x06, 0x0e, 0x3d, 0x01, 0x11,
                               0x0e, 0x01, 0x01, 0x02, 0x26, 0x0e, 0x07,
                               0x00};
  CHECK(dbg == want);
}

// E-3 查漏补缺（W2 编码已落地，此处只贯通 IR→code_item 链路）：带 try
// 的方法 + 多点 debug_positions → 发射 → 独立校验；catch-all 仍编为
// handler size 0x00（AOSP 规范；设计 §4.1 E-3 的 NO_INDEX 写法是错的）。
static void test_emit_try_with_debug_positions() {
  CarrierSet set;
  set.dex_version = 38;
  CarrierClass cls;
  cls.binary_name = "test/TryDebug";
  cls.super_name = "java/lang/Object";
  CarrierMethod m;
  m.name = "demo";
  m.descriptor = "()V";
  m.access_flags = 0x1 | 0x8;  // PUBLIC|STATIC
  m.code = {0x0027, 0x000e, 0x000d, 0x0027};  // throw, ret, move-ex, throw
  m.registers_size = 1;
  m.ins_size = 0;
  m.outs_size = 0;
  m.debug_line = 10;
  m.debug_positions = {{0, 10}, {2, 12}};
  DexTryItem t;
  t.start_addr = 0;
  t.insn_count = 1;
  DexTryHandler h;  // 空 type_desc = catch-all
  h.handler_addr = 2;
  t.handlers = {h};
  m.tries = {t};
  cls.methods.push_back(m);
  set.classes.push_back(cls);
  Diagnostics diags;
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
  CHECK(!diags.has_errors());
  CHECK(!bytes.empty());
  Diagnostics vdiags;
  CHECK_MSG(verify_dex_bytes(bytes, vdiags), "try+debug DEX 须通过独立校验");
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
  CHECK(methods.size() == 1);
  if (methods.empty()) return;
  // catch-all 的 handler size 字节为 0x00。try_item 布局（规范，
  // D-INT-53）：handler_off 在 +6（相对 handlers 列表首字节）。
  {
    size_t base = methods[0].code_off;
    CHECK(dextest::rd16(bytes, base + 6) == 1);  // tries_size
    uint32_t insns = dextest::rd32(bytes, base + 12);
    CHECK(insns == 4);
    size_t try_base = base + 16 + insns * 2;
    uint16_t hoff = dextest::rd16(bytes, try_base + 6);
    CHECK(hoff == 1);
    size_t list = try_base + 8;  // 1 try_item × 8 字节
    CHECK(bytes[list] == 0x01);  // handler list count
    CHECK(bytes[list + hoff] == 0x00);      // size 0 = pure catch-all
    CHECK(bytes[list + hoff + 1] == 0x02);  // catch-all addr
  }
  // debug_info 为多点编码：{0x0a,0x00,0x06,0x0e,0x2e,0x07,0x00}
  // （p1：addr delta 2、line delta 2 → 特殊 0x0a+2*15+6 = 0x2e）。
  {
    CHECK(methods[0].debug_off != 0);
    size_t off = methods[0].debug_off;
    std::vector<uint8_t> want = {0x0a, 0x00, 0x06, 0x0e, 0x2e, 0x07, 0x00};
    CHECK(off + want.size() <= bytes.size());
    if (off + want.size() <= bytes.size()) {
      CHECK(std::vector<uint8_t>(bytes.begin() + off,
                                 bytes.begin() + off + want.size()) == want);
    }
  }
}

// E-5：7 类同发（Activity + 模板 5 类 + JS 类）→ class_defs 按 class_idx
// 排序、方法引用去重、两次发射逐字节确定。
static IrType w5_text_type() {
  IrType t;
  t.kind = IrTypeKind::Text;
  return t;
}
static IrType w5_class_type(const std::string& name) {
  IrType t;
  t.kind = IrTypeKind::Class;
  t.qualified_name = name;
  return t;
}
static IrModule make_all_templates_ir() {
  IrModule ir = make_ir({"网页加载完毕", "网页加载失败", "网页加载进度",
                         "网页脚本弹窗", "语音合成就绪", "语音朗读开始",
                         "语音朗读完成", "语音朗读失败", "悬浮窗触摸"});
  IrFunction greet;
  greet.qualified_name = "示例.桥接.JsBridge.问候";
  greet.class_name = "示例.桥接.JsBridge";
  greet.is_js_interface = true;
  greet.signature.name = "问候";
  greet.signature.qualified_name = greet.qualified_name;
  greet.signature.return_type = w5_text_type();
  greet.signature.has_this = true;
  greet.signature.this_type = w5_class_type("示例.桥接.JsBridge");
  greet.signature.params = {w5_text_type()};
  greet.params = {IrParam{"本对象", w5_class_type("示例.桥接.JsBridge"), 0},
                  IrParam{"参数0", w5_text_type(), 1}};
  greet.range = make_range(0, 30, 1);
  ir.functions.push_back(greet);
  return ir;
}
static void test_emit_many_classes_sorted_and_dedup() {
  Diagnostics diags;
  IrModule ir = make_all_templates_ir();
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 7);  // Activity + 模板 5 类 + JS 类
  if (set.classes.size() != 7) return;
  DexEmitStats stats;
  std::vector<uint8_t> bytes =
      emit_dex_bytes(set, nullptr, diags, &stats);
  CHECK(!diags.has_errors());
  CHECK(!bytes.empty());
  Diagnostics vdiags;
  CHECK_MSG(verify_dex_bytes(bytes, vdiags), "7 类 DEX 须通过独立校验");
  // class_defs 在文件里按 class_idx 递增，且名字顺序与描述符排序一致。
  {
    uint32_t n = dextest::rd32(bytes, 96);
    uint32_t off = dextest::rd32(bytes, 100);
    CHECK(n == 7);
    std::vector<std::string> descs;
    uint32_t prev = 0;
    for (uint32_t i = 0; i < n; ++i) {
      uint32_t idx = dextest::rd32(bytes, off + i * 32);
      if (i > 0) CHECK(prev <= idx);
      prev = idx;
      descs.push_back(type_desc_at(bytes, idx));
    }
    std::vector<std::string> want = {
        "Lcom/example/demo/JsBridge;",
        "Lcom/example/demo/TieDirectActivity;",
        "Lcom/example/demo/TieDirectOverlayListener;",
        "Lcom/example/demo/TieDirectTtsInitListener;",
        "Lcom/example/demo/TieDirectTtsProgressListener;",
        "Lcom/example/demo/TieDirectWebChromeClient;",
        "Lcom/example/demo/TieDirectWebViewClient;",
    };
    CHECK(descs == want);
  }
  // 方法引用去重：Object.<init> 只出现一次；stats 计数与排表一致。
  {
    Diagnostics d2;
    DexRefTables tables = build_ref_tables(set, d2);
    CHECK(!d2.has_errors());
    CHECK(stats.method_ref_count == tables.methods.size());
    CHECK(stats.field_ref_count == tables.fields.size());
    size_t obj_init = 0;
    for (const auto& mr : tables.methods) {
      if (mr.class_desc == "Ljava/lang/Object;" && mr.name == "<init>" &&
          mr.proto == "()V")
        ++obj_init;
    }
    CHECK(obj_init == 1);
  }
  // 确定性：两次发射逐字节相同。
  {
    Diagnostics d3;
    std::vector<uint8_t> bytes2 =
        emit_dex_bytes(set, nullptr, d3, nullptr);
    CHECK(!d3.has_errors());
    CHECK(bytes == bytes2);
  }
}

static CarrierSet make_many_methods_set(size_t n) {
  CarrierSet set;
  set.dex_version = 38;
  CarrierClass cls;
  cls.binary_name = "test/Big";
  cls.super_name = "java/lang/Object";
  for (size_t i = 0; i < n; ++i) {
    CarrierMethod m;
    m.name = "m" + std::to_string(i);
    m.descriptor = "()V";
    m.access_flags = 0x1 | 0x8 | 0x100;  // PUBLIC|STATIC|NATIVE
    m.registers_size = 0;
    m.ins_size = 0;
    m.outs_size = 0;
    cls.methods.push_back(m);
  }
  set.classes.push_back(cls);
  return set;
}

// E-6：方法引用数上限 65,536（TD-D-102）。65537 个方法引用 →
// TD-D-102，返回空。
static void test_emit_method_ref_limit() {
  // 65537 个方法引用 → TD-D-102，返回空。
  CarrierSet set = make_many_methods_set(65537);
  Diagnostics diags;
  std::vector<uint8_t> bytes =
      emit_dex_bytes(set, nullptr, diags, nullptr);
  CHECK(bytes.empty());
  CHECK(diags.has_errors());
  CHECK(diags.first_error().code == "TD-D-102");
}

// 第 3 段 W11：E-6 恰 65,536 个方法引用的单 dex 成功发射（W5 注释
// 称此规模未覆盖；W7 的性能修复后建表 ~620ms、发射 ~1.3s，现已
// 可行）。本集无 <init> 方法（全为静态 native 方法），故 65536 个
// m 方法即恰 65536 个引用。注意：65536 个不同方法名会使字符串表
// 本身超 65536（方法名亦为字符串），故用 32768 个名 × ()V/(I)V
// 两个重载拼出 65536 个引用，字符串表约 32775 条。
static void test_emit_method_ref_exact_limit() {
  CarrierSet set;
  set.dex_version = 38;
  CarrierClass cls;
  cls.binary_name = "test/Big";
  cls.super_name = "java/lang/Object";
  for (size_t i = 0; i < 32768; ++i) {
    for (const char* desc : {"()V", "(I)V"}) {
      CarrierMethod m;
      m.name = "m" + std::to_string(i);
      m.descriptor = desc;
      m.access_flags = 0x1 | 0x8 | 0x100;  // PUBLIC|STATIC|NATIVE
      m.registers_size = 0;
      m.ins_size = 0;
      m.outs_size = 0;
      cls.methods.push_back(m);
    }
  }
  set.classes.push_back(cls);
  Diagnostics diags;
  DexEmitStats stats;
  std::vector<uint8_t> bytes =
      emit_dex_bytes(set, nullptr, diags, &stats);
  CHECK(!diags.has_errors());
  CHECK(!bytes.empty());
  CHECK(stats.method_ref_count == 65536);
  if (bytes.empty()) return;
  Diagnostics vdiags;
  CHECK_MSG(verify_dex_bytes(bytes, vdiags),
            "exactly-65536 method refs must pass the verifier");
}

// 第 3 段 W11：E-6 字段引用侧的同款边界——恰 65,536 个字段引用
// 的单 dex 成功发射。单类 65536 个不同字段名同样会使字符串表超限，
// 故用 256 个类 × 256 个同名字段（f0..f255 跨类共享）拼出 65536 个
// 引用，字符串表约 515 条。
static void test_emit_field_ref_exact_limit() {
  CarrierSet set;
  set.dex_version = 38;
  for (size_t c = 0; c < 256; ++c) {
    CarrierClass cls;
    cls.binary_name = "test/BigFields" + std::to_string(c);
    cls.super_name = "java/lang/Object";
    for (size_t i = 0; i < 256; ++i) {
      CarrierField f;
      f.name = "f" + std::to_string(i);
      f.type = "I";
      f.access_flags = 0x2;  // PRIVATE
      cls.fields.push_back(f);
    }
    set.classes.push_back(cls);
  }
  Diagnostics diags;
  DexEmitStats stats;
  std::vector<uint8_t> bytes =
      emit_dex_bytes(set, nullptr, diags, &stats);
  CHECK(!diags.has_errors());
  CHECK(!bytes.empty());
  CHECK(stats.field_ref_count == 65536);
  if (bytes.empty()) return;
  Diagnostics vdiags;
  CHECK_MSG(verify_dex_bytes(bytes, vdiags),
            "exactly-65536 field refs must pass the verifier");
}

// E-7：合成名含 $（$code$12、Foo$12）与 $ 类型描述符的发射与校验。
static void test_emit_dollar_names() {
  CarrierSet set;
  set.dex_version = 38;
  CarrierClass inner;
  inner.binary_name = "test/Foo$12";
  inner.super_name = "java/lang/Object";
  CarrierMethod code;
  code.name = "$code$12";
  code.descriptor = "()V";
  code.access_flags = 0x1 | 0x8 | 0x100;  // PUBLIC|STATIC|NATIVE
  inner.methods.push_back(code);
  set.classes.push_back(inner);
  CarrierClass holder;
  holder.binary_name = "test/Holder";
  holder.super_name = "java/lang/Object";
  CarrierField f;
  f.name = "bar";
  f.type = "Ltest/Foo$12;";
  f.access_flags = 0x1;  // PUBLIC
  holder.fields.push_back(f);
  set.classes.push_back(holder);
  Diagnostics diags;
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
  CHECK(!diags.has_errors());
  CHECK(!bytes.empty());
  Diagnostics vdiags;
  CHECK_MSG(verify_dex_bytes(bytes, vdiags), "$ 命名 DEX 须通过独立校验");
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
  bool found = false;
  for (const auto& m : methods)
    if (m.name == "$code$12") found = true;
  CHECK(found);
  // 类型描述符 "Ltest/Foo$12;" 以 MUTF-8 原样出现在字符串区（$ 是
  // 普通 ASCII，不转义）。
  {
    const std::string needle = "Ltest/Foo$12;";
    bool present = false;
    for (size_t i = 0; i + needle.size() <= bytes.size(); ++i) {
      if (std::memcmp(bytes.data() + i, needle.data(), needle.size()) == 0) {
        present = true;
        break;
      }
    }
    CHECK(present);
  }
}

// E-1：注解发射往返。绑定表含 JavascriptInterface → 通过且 map 有
// 0x2004/0x1003；绑定表缺该类 → TD-D-116。
// （D-INT-48：旧断言 0x2007 是错值，annotation_set_item 是 0x1003。）
static BindingTable make_js_annotation_bindings(bool with_annotation) {
  BindingTable t;
  if (with_annotation) {
    Diagnostics d;
    BindingOptions opts;
    ParsedClass pc;
    pc.binary_name = "android/webkit/JavascriptInterface";
    pc.super_name = "java/lang/Object";
    pc.access_flags = 0x0021;
    pc.major = 52;
    pc.sha256 = "test-platform-android/webkit/JavascriptInterface";
    SourceRef src;
    src.package_path = "test.jar";
    src.entry_path = "android/webkit/JavascriptInterface.class";
    src.major = 52;
    t.AddParsedClass(pc, src, opts, d);
  }
  return t;
}
static bool map_has_type(const std::vector<uint8_t>& bytes, uint16_t want) {
  uint32_t map_off = dextest::rd32(bytes, 52);
  uint32_t count = dextest::rd32(bytes, map_off);
  for (uint32_t i = 0; i < count; ++i) {
    uint16_t type = dextest::rd16(bytes, map_off + 4 + i * 12);
    if (type == want) return true;
  }
  return false;
}
// E-1 测试用的最小 JS IR（与 test_carrier_templates.cpp 的 make_js_ir
// 同构，独立拼写）：一个带 @JavascriptInterface 的方法。
static IrModule make_w5_js_ir() {
  IrModule ir;
  ir.module_name = "com.example.demo";
  ir.files = {"桥.t"};
  IrFunction greet;
  greet.qualified_name = "示例.桥接.JsBridge.问候";
  greet.class_name = "示例.桥接.JsBridge";
  greet.is_js_interface = true;
  greet.signature.name = "问候";
  greet.signature.qualified_name = greet.qualified_name;
  greet.signature.return_type = w5_text_type();
  greet.signature.has_this = true;
  greet.signature.this_type = w5_class_type("示例.桥接.JsBridge");
  greet.signature.params = {w5_text_type()};
  greet.params = {IrParam{"本对象", w5_class_type("示例.桥接.JsBridge"), 0},
                  IrParam{"参数0", w5_text_type(), 1}};
  greet.range = make_range(0, 30, 1);
  ir.functions.push_back(greet);
  return ir;
}
static void test_emit_annotation_round_trip() {
  Diagnostics diags;
  IrModule ir = make_w5_js_ir();
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  // 第 3 段 W11：JS 类隐含 Activity 锚点（见 test_js_interface_class_shape
  // 的注释），故为 2 类；旧断言“仅 JS 类”已随 build_carriers 修复而失效。
  CHECK(set.classes.size() == 2);
  if (set.classes.size() != 2) return;
  {
    // 正向：绑定表含 JavascriptInterface → 发射 + 独立校验通过，
    // map 登记 0x2004（annotation_item）与 0x1003（annotation_set_item）。
    BindingTable bindings = make_js_annotation_bindings(true);
    Diagnostics d2;
    std::vector<uint8_t> bytes =
        emit_dex_bytes(set, &bindings, d2, nullptr);
    CHECK(!d2.has_errors());
    CHECK(!bytes.empty());
    Diagnostics vdiags;
    CHECK_MSG(verify_dex_bytes(bytes, vdiags),
              "注解 DEX 须通过独立校验");
    CHECK(map_has_type(bytes, 0x2004));
    CHECK(map_has_type(bytes, 0x1003));
  }
  {
    // 负向：绑定表缺 JavascriptInterface → TD-D-116，返回空。
    BindingTable bindings = make_js_annotation_bindings(false);
    Diagnostics d2;
    std::vector<uint8_t> bytes =
        emit_dex_bytes(set, &bindings, d2, nullptr);
    CHECK(bytes.empty());
    CHECK(d2.has_errors());
    CHECK(d2.first_error().code == "TD-D-116");
  }
}

// D-INT-48：map 类型码的独立断言——本测试硬编码 AOSP 常量表
// （DEX 格式文档 / libdexfile，与发射器 dex_emit.cpp 的常量表
// 无关），不共用发射器表；下次发射器常量写错时本测试必须变红。
// 独立证据：真实 d8 DEX（apk-analysis/work/dex/classes.dex，
// 9,223,648 字节）的 map 有 0x1003 ANNOTATION_SET_ITEM（12,253 项）、
// 0x1002 ANNOTATION_SET_REF_LIST（391 项）、0x2005 ENCODED_ARRAY
// （991 项）、0x2006 ANNOTATIONS_DIRECTORY（6,073 项），无 0x2007。
// 负向对照：把发射器 kMapAnnotationSetItem 改回 0x2007，本测试
// 的 0x1003 断言与“无 0x2007”断言均变红（已验证，见报告）。
static void test_emit_map_aosp_annotation_types() {
  Diagnostics diags;
  IrModule ir = make_w5_js_ir();
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 2);
  if (set.classes.size() != 2) return;
  BindingTable bindings = make_js_annotation_bindings(true);
  Diagnostics d2;
  std::vector<uint8_t> bytes = emit_dex_bytes(set, &bindings, d2, nullptr);
  CHECK(!d2.has_errors());
  CHECK(!bytes.empty());
  if (bytes.empty()) return;
  // AOSP map 类型码（硬编码，不读发射器常量）。
  const uint16_t kAospAnnotationItem = 0x2004;
  const uint16_t kAospAnnotationSetItem = 0x1003;
  const uint16_t kAospAnnotationsDirectory = 0x2006;
  const uint16_t kAospEncodedArray = 0x2005;
  const uint16_t kAospNonexistent = 0x2007;
  uint32_t map_off = dextest::rd32(bytes, 52);
  uint32_t count = dextest::rd32(bytes, map_off);
  bool has_item = false, has_set = false, has_dir = false,
       has_encoded_array = false, has_nonexistent = false;
  uint32_t set_off = 0, set_size = 0;
  for (uint32_t i = 0; i < count; ++i) {
    uint16_t type = dextest::rd16(bytes, map_off + 4 + i * 12);
    uint32_t size = dextest::rd32(bytes, map_off + 4 + i * 12 + 4);
    uint32_t off = dextest::rd32(bytes, map_off + 4 + i * 12 + 8);
    if (type == kAospAnnotationItem) has_item = true;
    if (type == kAospAnnotationSetItem) {
      has_set = true;
      set_off = off;
      set_size = size;
    }
    if (type == kAospAnnotationsDirectory) has_dir = true;
    if (type == kAospEncodedArray) has_encoded_array = true;
    if (type == kAospNonexistent) has_nonexistent = true;
  }
  CHECK(has_item);
  CHECK(has_set);
  CHECK(has_dir);
  CHECK(!has_nonexistent);
  // 本 DEX 无 static_values，故 0x2005（encoded_array）不应出现——
  // 钉死 0x1003 与 0x2005 的区分：两者不可互换。
  CHECK(!has_encoded_array);
  // 结构核对：0x1003 条目指向的 annotation_set_item 须格式良好
  // （size + size 个 annotation_off，各指向一个 annotation_item，
  // 首字节可见性 ∈ {0,1,2}）。
  CHECK(set_size > 0);
  CHECK(set_off + 4 + 4 * set_size <= bytes.size());
  if (set_size > 0 && set_off + 4 + 4 * set_size <= bytes.size()) {
    uint32_t n = dextest::rd32(bytes, set_off);
    CHECK(n == set_size);
    for (uint32_t i = 0; i < n; ++i) {
      uint32_t ao = dextest::rd32(bytes, set_off + 4 + i * 4);
      CHECK(ao < bytes.size());
      if (ao < bytes.size()) CHECK(bytes[ao] <= 2);
    }
  }
}

// D-INT-86：两个 @JavascriptInterface 方法（问候 + 报告）同属一类。
// 旧发射器按方法交错排布集与项，DEX 过不了 dexdump/libdexfile
// 的连续走段校验（"List too large for annotation_set_item"）。
static IrModule make_w5_js_ir_two_methods() {
  IrModule ir = make_w5_js_ir();
  IrFunction report;
  report.qualified_name = "示例.桥接.JsBridge.报告";
  report.class_name = "示例.桥接.JsBridge";
  report.is_js_interface = true;
  report.signature.name = "报告";
  report.signature.qualified_name = report.qualified_name;
  report.signature.return_type = w5_text_type();
  report.signature.has_this = true;
  report.signature.this_type = w5_class_type("示例.桥接.JsBridge");
  report.signature.params = {w5_text_type()};
  report.params = {IrParam{"本对象", w5_class_type("示例.桥接.JsBridge"), 0},
                   IrParam{"参数0", w5_text_type(), 1}};
  report.range = make_range(30, 60, 1);
  ir.functions.push_back(report);
  return ir;
}

// D-INT-86：注解段连续性回归。libdexfile/ART 按 map 首偏移 +
// 项数连续走 0x1003（annotation_set_item）与 0x2004
// （annotation_item）两段；走出的偏移集合须与目录引用出的
// 集合逐项相等。本测试硬编码 AOSP 走段逻辑，不共用发射器
// 的布局假设；交错排布时第二集落在项字节上，读出的 size
// 是垃圾大数（实测 16779521），走段即越界变红。
static void test_dint86_annotation_sections_contiguous() {
  Diagnostics diags;
  IrModule ir = make_w5_js_ir_two_methods();
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 2);
  if (set.classes.size() != 2) return;
  BindingTable bindings = make_js_annotation_bindings(true);
  Diagnostics d2;
  std::vector<uint8_t> bytes = emit_dex_bytes(set, &bindings, d2, nullptr);
  CHECK(!d2.has_errors());
  CHECK(!bytes.empty());
  if (bytes.empty()) return;
  Diagnostics vdiags;
  CHECK_MSG(verify_dex_bytes(bytes, vdiags), "双注解 DEX 须通过独立校验");
  // 读 map：0x1003（集）与 0x2004（项）的首偏移与项数。
  const uint16_t kSet = 0x1003, kItem = 0x2004, kDir = 0x2006;
  uint32_t map_off = dextest::rd32(bytes, 52);
  uint32_t map_count = dextest::rd32(bytes, map_off);
  uint32_t set_off = 0, set_count = 0, item_off = 0, item_count = 0,
           dir_off = 0;
  for (uint32_t i = 0; i < map_count; ++i) {
    uint16_t type = dextest::rd16(bytes, map_off + 4 + i * 12);
    uint32_t size = dextest::rd32(bytes, map_off + 4 + i * 12 + 4);
    uint32_t off = dextest::rd32(bytes, map_off + 4 + i * 12 + 8);
    if (type == kSet) {
      set_off = off;
      set_count = size;
    }
    if (type == kItem) {
      item_off = off;
      item_count = size;
    }
    if (type == kDir) dir_off = off;
  }
  CHECK(set_count == 2);
  CHECK(item_count == 2);
  CHECK(set_off != 0);
  CHECK(item_off != 0);
  CHECK(dir_off != 0);
  if (set_count != 2 || item_count != 2 || set_off == 0 || item_off == 0 ||
      dir_off == 0)
    return;
  // 连续走 0x1003：每集 4 + size×4 字节；size 须合理（每方法
  // 仅 1 注解），各 entry 须指向可见性字节 ∈ {0,1,2} 的项。
  std::vector<uint32_t> walked_sets;
  std::vector<uint32_t> ref_items;
  size_t pos = set_off;
  for (uint32_t i = 0; i < set_count; ++i) {
    CHECK(pos + 4 <= bytes.size());
    if (pos + 4 > bytes.size()) return;
    uint32_t n = dextest::rd32(bytes, pos);
    CHECK(n == 1);  // 每方法仅 1 个 @JavascriptInterface
    CHECK(pos + 4 + n * 4 <= bytes.size());
    if (n != 1 || pos + 4 + n * 4 > bytes.size()) return;
    walked_sets.push_back(static_cast<uint32_t>(pos));
    for (uint32_t j = 0; j < n; ++j) {
      uint32_t ao = dextest::rd32(bytes, pos + 4 + j * 4);
      CHECK(ao < bytes.size());
      if (ao < bytes.size()) CHECK(bytes[ao] <= 2);
      ref_items.push_back(ao);
    }
    pos += 4 + n * 4;
  }
  // 连续走 0x2004：每项 1（可见性）+ uleb(type_idx) + uleb(size)
  // + 元素（本段零元注解，无元素）。
  std::vector<uint32_t> walked_items;
  pos = item_off;
  for (uint32_t i = 0; i < item_count; ++i) {
    CHECK(pos + 1 <= bytes.size());
    if (pos + 1 > bytes.size()) return;
    CHECK(bytes[pos] <= 2);
    size_t p = pos + 1;
    uint64_t type_idx = 0, ann_size = 0;
    CHECK(dextest::read_uleb(bytes, p, type_idx));
    CHECK(dextest::read_uleb(bytes, p, ann_size));
    CHECK(ann_size == 0);
    walked_items.push_back(static_cast<uint32_t>(pos));
    pos = p;
  }
  // 目录引用出的集偏移须与连续走出的集偏移逐项相等。
  uint32_t fields_size = dextest::rd32(bytes, dir_off + 4);
  uint32_t methods_size = dextest::rd32(bytes, dir_off + 8);
  CHECK(methods_size == 2);
  size_t method_base = dir_off + 16 + fields_size * 8;
  std::vector<uint32_t> ref_sets;
  for (uint32_t k = 0; k < methods_size; ++k) {
    uint32_t so = dextest::rd32(bytes, method_base + k * 8 + 4);
    ref_sets.push_back(so);
  }
  CHECK(ref_sets.size() == walked_sets.size());
  if (ref_sets.size() == walked_sets.size()) {
    std::sort(ref_sets.begin(), ref_sets.end());
    std::sort(walked_sets.begin(), walked_sets.end());
    for (size_t i = 0; i < ref_sets.size(); ++i)
      CHECK(ref_sets[i] == walked_sets[i]);
  }
  // 集 entry 指向的项偏移须与连续走出的项偏移逐项相等。
  CHECK(ref_items.size() == walked_items.size());
  if (ref_items.size() == walked_items.size()) {
    std::sort(ref_items.begin(), ref_items.end());
    std::sort(walked_items.begin(), walked_items.end());
    for (size_t i = 0; i < ref_items.size(); ++i)
      CHECK(ref_items[i] == walked_items[i]);
  }
}

int main() {
  test_emit_both_carriers();
  test_five_return_forms_exact_opcodes();
  test_carrier_debug_info_present();
  test_section_alignment();
  test_string_data_tightly_packed();
  test_debug_info_tightly_packed();
  test_map_debug_info_type_code();
  test_emit_errors();
  test_debug_info_encoder();
  test_dex_backend_driver();
  test_write_line_map();
  test_state_machine_line_map();  // 第 4 阶段 C14：状态机行号映射
  test_emit_try();
  test_emit_try_self_check();
  test_emit_synthetic_classes();
  test_dint74_activity_capture_carrier();  // D-INT-74：捕获字段改载体
  test_emit_iput_self_check();
  // 第 3 段 W5：E-1–E-7 查漏补缺。
  test_debug_info_encoder_multi_point();
  test_emit_try_with_debug_positions();
  test_emit_many_classes_sorted_and_dedup();
  test_emit_method_ref_limit();
  test_emit_method_ref_exact_limit();  // 第 3 段 W11
  test_emit_field_ref_exact_limit();  // 第 3 段 W11
  test_emit_dollar_names();
  test_emit_annotation_round_trip();
  test_emit_map_aosp_annotation_types();  // D-INT-48：独立 AOSP 断言
  test_dint86_annotation_sections_contiguous();  // D-INT-86：注解段连续
  std::printf("dex_emit: %d/%d passed\n", g_checks - g_failures, g_checks);
  std::printf("TOTAL: %d passed, %d failed, 0 skipped\n",
              g_checks - g_failures, g_failures);
  return g_failures == 0 ? 0 : 1;
}
