// 独立校验器单测：好 DEX 通过、坏 DEX（篡改 magic/checksum/return
// opcode/string 排序/debug_info/map_list/截断）一律报 TD-D-115。
// 其中 return-opcode 篡改用例是 D-INT-30 的负向对照：只改 opcode
// 字节并重算 checksum/signature，校验器仍须抓住。
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <tuple>
#include <vector>

#include "backend-dex/carrier_templates.h"
#include "backend-dex/dex_backend.h"
#include "backend-dex/dex_emit.h"
#include "backend-dex/dex_verify.h"
#include "backend-dex/ir_to_dalvik.h"
#include "binding/binding_table.h"
#include "binding/class_file.h"
#include "common/crypto.h"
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

// 重算 signature（SHA-1 over [32:]）再重算 checksum（Adler-32 over [12:]）。
static void refix(std::vector<uint8_t>& b) {
  std::fill(b.begin() + 12, b.begin() + 32, 0);
  std::array<uint8_t, 20> sig = sha1(b.data() + 32, b.size() - 32);
  std::memcpy(b.data() + 12, sig.data(), 20);
  dextest::wr32(b, 8, adler32(b.data() + 12, b.size() - 12));
}

static bool verify_fails(const std::vector<uint8_t>& bytes) {
  Diagnostics diags;
  bool ok = verify_dex_bytes(bytes, diags);
  if (ok) return false;
  if (!diags.has_errors()) return false;
  return diags.first_error().code == "TD-D-115";
}

static std::vector<uint8_t> good_carrier_dex() {
  Diagnostics diags;
  IrModule ir;
  ir.module_name = "com.example.demo";
  ir.files = {"活动.t"};
  IrClass cls;
  cls.qualified_name = "活动";
  IrEventInfo info;
  info.name = "申请权限完毕";
  info.number = 1;
  info.handler_name = "活动.窗口.申请权限完毕";
  cls.events.push_back(info);
  IrFunction fn;
  fn.qualified_name = info.handler_name;
  fn.range = make_range(0, 42, 1);
  ir.functions.push_back(fn);
  ir.classes.push_back(cls);
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
  return bytes;
}

// 双载体夹具（Activity + Receiver，2 个类）：class_data 负向用例须
// 至少 2 项 class_data 才能在项间插填充。
static std::vector<uint8_t> good_two_carrier_dex() {
  Diagnostics diags;
  IrModule ir;
  ir.module_name = "com.example.demo";
  ir.files = {"活动.t"};
  IrClass cls;
  cls.qualified_name = "活动";
  int n = 1;
  for (const char* e : {"申请权限完毕", "获得广播"}) {
    IrEventInfo info;
    info.name = e;
    info.number = n++;
    info.handler_name = "活动.窗口." + info.name;
    cls.events.push_back(info);
    IrFunction fn;
    fn.qualified_name = info.handler_name;
    fn.range = make_range(0, 42, 1);
    ir.functions.push_back(fn);
  }
  ir.classes.push_back(cls);
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
  return bytes;
}

// 五种返回形态的合成 DEX（与 test_dex_emit.cpp 相同的夹具）。
static std::vector<uint8_t> good_five_forms_dex() {
  Diagnostics diags;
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
    m.access_flags = 0x1 | 0x8;
    m.code = code;
    m.registers_size = regs;
    m.ins_size = 0;
    m.outs_size = 0;
    m.debug_line = 0;
    cls.methods.push_back(m);
    set.classes.push_back(cls);
  };
  add("test/RetVoid", "retVoid", "()V", {0x000e}, 0);
  add("test/RetInt", "retInt", "()I", {0x0012, 0x000f}, 1);
  add("test/RetLong", "retLong", "()J", {0x0016, 0x0000, 0x0010}, 2);
  add("test/RetDouble", "retDouble", "()D", {0x0016, 0x0000, 0x0010}, 2);
  add("test/RetObject", "retObject", "()Ljava/lang/String;", {0x0012, 0x0011}, 1);
  return emit_dex_bytes(set, nullptr, diags, nullptr);
}

static void test_good_dex_passes() {
  {
    std::vector<uint8_t> bytes = good_carrier_dex();
    CHECK(!bytes.empty());
    Diagnostics diags;
    CHECK(verify_dex_bytes(bytes, diags));
    CHECK(!diags.has_errors());
  }
  {
    std::vector<uint8_t> bytes = good_five_forms_dex();
    CHECK(!bytes.empty());
    Diagnostics diags;
    CHECK(verify_dex_bytes(bytes, diags));
  }
}

// 第 3 段 W11：move/from16 三形态的发射 + 独立校验往返（W11 修
// emit_move 后新增的 0x02/0x05/0x08 长度表项——发射器与校验器两表
// 须一致，否则必有一方失败）。手写码元：
//   move/from16 v1, v0（0x02，22x：unit0 = 0x0102，unit1 = src v0）
//   move-wide/from16 v2, v0（0x05，unit0 = 0x0205，unit1 = 0）
//   move-object/from16 v1, v0（0x08，unit0 = 0x0108，unit1 = 0）
static void test_move_from16_round_trip() {
  Diagnostics diags;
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
    m.access_flags = 0x1 | 0x8;
    m.code = code;
    m.registers_size = regs;
    m.ins_size = 0;
    m.outs_size = 0;
    m.debug_line = 0;
    cls.methods.push_back(m);
    set.classes.push_back(cls);
  };
  // const/4 v0, 0; move/from16 v1, v0; return v1.
  add("test/MoveFrom16", "moveInt", "()I",
      {0x0012, 0x0102, 0x0000, 0x010f}, 2);
  // const-wide/16 v0, 0; move-wide/from16 v2, v0; return-wide v2.
  add("test/MoveWideFrom16", "moveLong", "()J",
      {0x0016, 0x0000, 0x0205, 0x0000, 0x0210}, 4);
  // const-string v0, "x"; move-object/from16 v1, v0; return-object v1.
  // （用 const-string 而非 const/4，使 v1 的寄存器类型确为引用，
  // 与 ()Ljava/lang/String; 返回类型一致。）
  add("test/MoveObjectFrom16", "moveObj", "()Ljava/lang/String;",
      {0x001a, 0x0000, 0x0108, 0x0000, 0x0111}, 2);
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
  CHECK(!diags.has_errors());
  CHECK(!bytes.empty());
  if (bytes.empty()) return;
  Diagnostics vdiags;
  CHECK_MSG(verify_dex_bytes(bytes, vdiags),
            "move/from16 forms must pass the independent verifier");
}

static void test_bad_magic() {
  std::vector<uint8_t> bytes = good_carrier_dex();
  bytes[0] = 'x';
  CHECK(verify_fails(bytes));
}

static void test_bad_checksum() {
  std::vector<uint8_t> bytes = good_carrier_dex();
  bytes[150] ^= 0xFF;  // 改一个数据字节，不重算 checksum
  CHECK(verify_fails(bytes));
}

static void test_truncated() {
  std::vector<uint8_t> bytes = good_carrier_dex();
  bytes.resize(bytes.size() - 10);
  CHECK(verify_fails(bytes));
  std::vector<uint8_t> empty;
  CHECK(verify_fails(empty));
}

static void test_return_opcode_trap() {
  // D-INT-30 负向对照：把 return-object（0x11）改成 return-void
  // （0x0e），并重算 checksum/signature 使文件“自洽”——校验器仍须
  // 抓住（校验项 64：return opcode 与 proto 返回类型不一致）。
  std::vector<uint8_t> bytes = good_five_forms_dex();
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
  const dextest::TestMethod* obj = nullptr;
  const dextest::TestMethod* intm = nullptr;
  for (const auto& m : methods) {
    if (m.name == "retObject") obj = &m;
    if (m.name == "retInt") intm = &m;
  }
  CHECK(obj != nullptr && intm != nullptr);
  if (!obj || !intm) return;
  CHECK(obj->code.back() == 0x0011);
  {
    std::vector<uint8_t> bad = bytes;
    size_t off = obj->code_off + 16 + (obj->code.size() - 1) * 2;
    bad[off] = 0x0e;  // 0x0011 → 0x000e：W0 的错法
    bad[off + 1] = 0x00;
    refix(bad);
    CHECK_MSG(verify_fails(bad), "return-object 被写成 return-void 须被抓住");
  }
  {
    // 反向：把 return（0x0f）改成 return-object（0x11）同样须被抓住。
    std::vector<uint8_t> bad = bytes;
    size_t off = intm->code_off + 16 + (intm->code.size() - 1) * 2;
    bad[off] = 0x11;
    bad[off + 1] = 0x00;
    refix(bad);
    CHECK_MSG(verify_fails(bad), "return 被写成 return-object 须被抓住");
  }
  {
    // 正向对照：只重算 checksum/signature，不改 opcode，仍须通过。
    std::vector<uint8_t> same = bytes;
    refix(same);
    Diagnostics diags;
    CHECK(verify_dex_bytes(same, diags));
  }
}

static void test_string_order_swapped() {
  std::vector<uint8_t> bytes = good_carrier_dex();
  uint32_t string_ids_off = dextest::rd32(bytes, 60);
  uint32_t n = dextest::rd32(bytes, 56);
  CHECK(n >= 2);
  // 交换前两条 string_id，并重算 checksum/signature。
  uint32_t a = dextest::rd32(bytes, string_ids_off);
  uint32_t b0 = dextest::rd32(bytes, string_ids_off + 4);
  dextest::wr32(bytes, string_ids_off, b0);
  dextest::wr32(bytes, string_ids_off + 4, a);
  refix(bytes);
  CHECK_MSG(verify_fails(bytes), "string_ids 乱序须被抓住");
}

static void test_debug_info_corrupted() {
  std::vector<uint8_t> bytes = good_carrier_dex();
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
  uint32_t debug_off = 0;
  for (const auto& m : methods) {
    if (m.debug_off != 0) {
      debug_off = m.debug_off;
      break;
    }
  }
  CHECK(debug_off != 0);
  if (debug_off == 0) return;
  // 把 line_start 改成 0（非法），重算校验和。
  std::vector<uint8_t> bad = bytes;
  bad[debug_off] = 0x00;
  refix(bad);
  CHECK_MSG(verify_fails(bad), "debug_info line_start 为 0 须被抓住");
}

static void test_misaligned_sections() {
  // D-INT-34 负向/正向对照：只改 map_list 里某一条的偏移 +1（其余字节
  // 不动、重算 checksum/signature；map 条目偏移不参与别处解析）。
  // G14 九类（id 表六类、TYPE_LIST、CODE、ANNOTATIONS_DIRECTORY）须
  // 4 字节对齐，未对齐须被抓住；string_data、class_data、debug_info
  // 不在 G14 内，未对齐须放过（W0 最小 DEX 的 class_data 在 290、
  // string_data 单项在 203/283，真机照样 PASS）。
  std::vector<uint8_t> bytes = good_carrier_dex();
  uint32_t map_off = dextest::rd32(bytes, 52);
  uint32_t count = dextest::rd32(bytes, map_off);
  auto find_entry = [&](uint16_t want) -> size_t {
    for (uint32_t i = 0; i < count; ++i) {
      size_t e = map_off + 4 + i * 12;
      if (dextest::rd16(bytes, e) == want) return e;
    }
    return 0;
  };
  auto bumped = [&](size_t entry) {
    std::vector<uint8_t> bad = bytes;
    uint32_t off = dextest::rd32(bad, entry + 8);
    dextest::wr32(bad, entry + 8, off + 1);
    refix(bad);
    return bad;
  };
  size_t type_list_entry = find_entry(0x1001);
  size_t code_entry = find_entry(0x2001);
  size_t string_id_entry = find_entry(0x0001);
  size_t class_data_entry = find_entry(0x2000);
  size_t string_data_entry = find_entry(0x2002);
  CHECK(type_list_entry != 0 && code_entry != 0 && string_id_entry != 0);
  CHECK(class_data_entry != 0 && string_data_entry != 0);
  if (type_list_entry == 0 || code_entry == 0 || string_id_entry == 0 ||
      class_data_entry == 0 || string_data_entry == 0) {
    return;
  }
  // 负向：G14 三类各一例，演示 DEX 的错法（TYPE_LIST 落 1053）。
  CHECK_MSG(verify_fails(bumped(type_list_entry)),
            "TYPE_LIST 偏移未对齐须被抓住");
  CHECK_MSG(verify_fails(bumped(code_entry)), "CODE 偏移未对齐须被抓住");
  CHECK_MSG(verify_fails(bumped(string_id_entry)),
            "STRING_ID 偏移未对齐须被抓住");
  // 正向：非 G14 两类，未对齐须放过。
  {
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(bumped(class_data_entry), diags),
              "CLASS_DATA 未对齐须放过（W0 实测）");
  }
  {
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(bumped(string_data_entry), diags),
              "STRING_DATA 未对齐须放过（W0 实测）");
  }
}

static void test_string_data_contiguity() {
  // D-INT-35：正向——好 DEX 的 string_data 各项紧密排列，须通过。
  {
    std::vector<uint8_t> bytes = good_carrier_dex();
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(bytes, diags), "好 DEX 的 string_data 须连续通过");
  }
  // 负向——在 string_data 项 0 与项 1 之间插 0x00 填充（D-INT-34 修
  // 过头的错法），string_ids[1..]、map_off、data_size、file_size
  // 相应修正、重算 checksum/signature：须由校验项 105（string_data
  // 项不连续）抓住。
  // 注意：插 4 个 0 字节而不是 1 个——插 1 个会把 map_off 移歪 1
  // 字节而先触发 98（map_off 未对齐），掩盖了待测的 105；插 4 个
  // 保持 map_off 对齐，失败唯一归因于 105。错法本质相同（项间出现
  // 0x00 填充，ART 会把它当成长度 0 的字符串头）。
  {
    std::vector<uint8_t> bytes = good_carrier_dex();
    uint32_t string_ids_off = dextest::rd32(bytes, 60);
    uint32_t n = dextest::rd32(bytes, 56);
    CHECK(n >= 2);
    if (n < 2) return;
    // 项 0 的末尾（NUL 之后）即插入点。
    size_t pos = dextest::rd32(bytes, string_ids_off);
    uint64_t utf16_size = 0;
    CHECK(dextest::read_uleb(bytes, pos, utf16_size));
    while (pos < bytes.size() && bytes[pos] != 0) ++pos;
    CHECK(pos < bytes.size());
    size_t ins = pos + 1;
    std::vector<uint8_t> bad = bytes;
    bad.insert(bad.begin() + static_cast<long>(ins), 4, 0x00);
    for (uint32_t i = 1; i < n; ++i) {
      uint32_t sdo = dextest::rd32(bad, string_ids_off + i * 4);
      dextest::wr32(bad, string_ids_off + i * 4, sdo + 4);
    }
    dextest::wr32(bad, 52, dextest::rd32(bad, 52) + 4);   // map_off
    dextest::wr32(bad, 104, dextest::rd32(bad, 104) + 4); // data_size
    dextest::wr32(bad, 32, dextest::rd32(bad, 32) + 4);   // file_size
    refix(bad);
    Diagnostics diags;
    CHECK_MSG(!verify_dex_bytes(bad, diags), "string_data 项间插 0 字节须被抓住");
    CHECK_MSG(diags.has_errors() &&
                  diags.first_error().message.find("string_data 项不连续") !=
                      std::string::npos,
              "须由校验项 105（string_data 不连续）抓住");
  }
}

// D-INT-37：测试侧的项解析辅助（操作码表按 Dalvik 规范独立拼写，
// 与生产代码的表互不共用）。返回项末尾偏移，失败返回 0。
static size_t debug_info_item_end_test(const std::vector<uint8_t>& bytes,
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
    if (op == 0x00) return pos;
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
    } else if (op == 0x09) {
      uint64_t a = 0;
      if (!dextest::read_uleb(bytes, pos, a)) return 0;
    } else {
    }
  }
  return 0;
}

static size_t class_data_item_end_test(const std::vector<uint8_t>& bytes,
                                       size_t pos) {
  uint64_t sf = 0, inf = 0, dm = 0, vm = 0;
  if (!dextest::read_uleb(bytes, pos, sf) ||
      !dextest::read_uleb(bytes, pos, inf) ||
      !dextest::read_uleb(bytes, pos, dm) ||
      !dextest::read_uleb(bytes, pos, vm)) {
    return 0;
  }
  for (uint64_t i = 0; i < sf + inf; ++i) {
    uint64_t a = 0, c = 0;
    if (!dextest::read_uleb(bytes, pos, a) ||
        !dextest::read_uleb(bytes, pos, c)) {
      return 0;
    }
  }
  for (uint64_t i = 0; i < dm + vm; ++i) {
    uint64_t a = 0, c = 0, d = 0;
    if (!dextest::read_uleb(bytes, pos, a) ||
        !dextest::read_uleb(bytes, pos, c) ||
        !dextest::read_uleb(bytes, pos, d)) {
      return 0;
    }
  }
  return pos;
}

static void test_debug_info_contiguity() {
  // D-INT-37：正向——好 DEX 的 debug_info 各项紧密排列，须通过。
  {
    std::vector<uint8_t> bytes = good_carrier_dex();
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(bytes, diags), "好 DEX 的 debug_info 须连续通过");
  }
  // 负向——在 debug_info 项 0..n-2 之后各插 4 个 0x00 填充（D-INT-34
  // 的逐项 align4 错法，间隙由 2 字节改为 4 字节，见下 S4-CF-N2 (a)
  // 注释），后续 debug_info_off、map_off、data_size、file_size
  // 相应修正、重算 checksum/signature：逐项解析走偏，段尾超过
  // map_list，须由校验项 115 以 ART 的 overlap 文案抓住
  // （"Section overlap or out-of-order map"）。
  {
    std::vector<uint8_t> bytes = good_carrier_dex();
    std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
    // （debug_off, code_off）配对，按 debug_off 排序即文件顺序——
    // parse_methods 返回的是 class_data 顺序（直接方法按索引、虚方法
    // 在后），与 debug_info 段内顺序不一定一致，不可直接当文件顺序用。
    std::vector<std::pair<uint32_t, uint32_t>> dbg;
    for (const auto& m : methods) {
      if (m.debug_off != 0) dbg.push_back({m.debug_off, m.code_off});
    }
    std::sort(dbg.begin(), dbg.end());
    std::vector<uint32_t> dbg_offs;
    std::vector<uint32_t> code_offs;
    for (const auto& p : dbg) {
      dbg_offs.push_back(p.first);
      code_offs.push_back(p.second);
    }
    CHECK(dbg_offs.size() >= 2);
    if (dbg_offs.size() < 2) return;
    for (size_t k = 1; k < dbg_offs.size(); ++k) {
      CHECK_MSG(dbg_offs[k] > dbg_offs[k - 1], "debug_info 偏移须递增");
    }
    std::vector<size_t> ends;
    for (uint32_t o : dbg_offs) {
      size_t e = debug_info_item_end_test(bytes, o);
      CHECK_MSG(e != 0, "好 DEX 的 debug_info 项须可解析");
      if (e == 0) return;
      ends.push_back(e);
    }
    // 从后往前插（前面的偏移保持有效）：在项 0..n-2 末尾各插 4 字节。
    // S4-CF-N2 (a)：插 4 字节而非 D-INT-34 原样的 2 字节——总位移
    // 4*(n-1) 恒为 4 的倍数，map_off 保持 4 字节对齐；插 2 字节时
    // 总位移 2*(n-1)，n 为偶数（CF-1 的 onCreate 包装使 debug_info
    // 项数由 3 变 4）即失对齐、校验项 98 先报、掩盖待测的 115。
    // 4 字节间隙同样破坏 debug_info 紧密排列，待测行为不变。
    std::vector<uint8_t> bad = bytes;
    size_t n = dbg_offs.size();
    for (size_t k = n - 1; k-- > 0;) {
      bad.insert(bad.begin() + static_cast<long>(ends[k]), 4, 0x00);
    }
    uint32_t shift = static_cast<uint32_t>(4 * (n - 1));
    // 项 j 的 debug_info_off += 4j（code_item 在插入点之前，位置不动）。
    for (size_t j = 1; j < n; ++j) {
      dextest::wr32(bad, code_offs[j] + 8, dbg_offs[j] + 4 * static_cast<uint32_t>(j));
    }
    dextest::wr32(bad, 52, dextest::rd32(bad, 52) + shift);   // map_off
    dextest::wr32(bad, 104, dextest::rd32(bad, 104) + shift); // data_size
    dextest::wr32(bad, 32, dextest::rd32(bad, 32) + shift);   // file_size
    // map 条目 MAP_LIST 自指：其 off 须等于新 map_off（否则先报 92，
    // 掩盖待测的 115）。
    {
      uint32_t mo = dextest::rd32(bad, 52);
      uint32_t count = dextest::rd32(bad, mo);
      for (uint32_t i = 0; i < count; ++i) {
        size_t e = mo + 4 + i * 12;
        if (dextest::rd16(bad, e) == 0x1000) {
          dextest::wr32(bad, e + 8, dextest::rd32(bad, e + 8) + shift);
        }
      }
    }
    refix(bad);
    Diagnostics diags;
    CHECK_MSG(!verify_dex_bytes(bad, diags), "debug_info 项间插填充须被抓住");
    // S4-DBG：只断言码 TD-D-115，不再断言具体分支文案——项间插 0
    // 后顺序解析被带偏，pos 落点取决于项数/内容（S4-DBG 加 6 个
    // debug 方法，项数变了），可能走 "Section overlap" 分支也
    // 可能走“段尾非零字节”分支（D-INT-37），两分支同属校验项 115。
    CHECK_MSG(diags.has_errors() &&
                  diags.first_error().code == "TD-D-115",
              "须由校验项 115 抓住 debug_info 项间插填充");
  }
}

// 解析一个 class_data 项，返回其中 code_off 各 uleb 的（文件偏移，
// 值，编码字节数）。供 class_data 负向用例修正偏移用。
static std::vector<std::tuple<size_t, uint64_t, size_t>>
class_data_code_offs(const std::vector<uint8_t>& bytes, size_t cd_off) {
  std::vector<std::tuple<size_t, uint64_t, size_t>> out;
  size_t pos = cd_off;
  uint64_t sf = 0, inf = 0, dm = 0, vm = 0;
  if (!dextest::read_uleb(bytes, pos, sf) ||
      !dextest::read_uleb(bytes, pos, inf) ||
      !dextest::read_uleb(bytes, pos, dm) ||
      !dextest::read_uleb(bytes, pos, vm)) {
    return {};
  }
  for (uint64_t i = 0; i < sf + inf; ++i) {
    uint64_t a = 0, c = 0;
    if (!dextest::read_uleb(bytes, pos, a) ||
        !dextest::read_uleb(bytes, pos, c)) {
      return {};
    }
  }
  for (uint64_t i = 0; i < dm + vm; ++i) {
    uint64_t a = 0, c = 0, co = 0;
    if (!dextest::read_uleb(bytes, pos, a) ||
        !dextest::read_uleb(bytes, pos, c)) {
      return {};
    }
    size_t co_pos = pos;
    if (!dextest::read_uleb(bytes, pos, co)) return {};
    if (co != 0) out.push_back({co_pos, co, pos - co_pos});
  }
  return out;
}

static void test_class_data_contiguity() {
  // D-INT-37：正向——好 DEX 的 class_data 各项紧密排列，须通过。
  {
    std::vector<uint8_t> bytes = good_two_carrier_dex();
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(bytes, diags), "好 DEX 的 class_data 须连续通过");
  }
  // 负向——在 class_data 项 0 末尾插 4 个 0x00 填充（D-INT-34 的逐项
  // align4 错法），后续 class_data_off、code_off、debug_info_off、
  // map 条目、data_size、file_size 相应修正、重算 checksum/signature：
  // 逐项解析时项 1 的起点对不上项 0 的末尾（走偏后段尾与下一段之间
  // 残留非零字节），须由校验项 116 抓住。
  // 须至少 2 项 class_data 才能在项间插填充。
  {
    std::vector<uint8_t> bytes = good_two_carrier_dex();
    uint32_t class_defs_off = dextest::rd32(bytes, 100);
    uint32_t class_defs_size = dextest::rd32(bytes, 96);
    CHECK(class_defs_size >= 2);
    if (class_defs_size < 2) return;
    uint32_t cd0 = dextest::rd32(bytes, class_defs_off + 24);
    uint32_t cd1 = dextest::rd32(bytes, class_defs_off + 32 + 24);
    size_t end0 = class_data_item_end_test(bytes, cd0);
    CHECK_MSG(end0 != 0, "好 DEX 的 class_data 项 0 须可解析");
    if (end0 == 0) return;
    CHECK_MSG(end0 == cd1, "好 DEX 的 class_data 各项须紧密排列");
    // 收集全部 code_off 的 uleb 位置（修正用）。
    std::vector<std::tuple<size_t, uint64_t, size_t>> co_positions;
    for (uint32_t k = 0; k < class_defs_size; ++k) {
      uint32_t cd = dextest::rd32(bytes, class_defs_off + k * 32 + 24);
      std::vector<std::tuple<size_t, uint64_t, size_t>> part =
          class_data_code_offs(bytes, cd);
      CHECK_MSG(!part.empty() || cd == 0, "class_data 须可解析");
      co_positions.insert(co_positions.end(), part.begin(), part.end());
    }
    std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
    std::vector<uint8_t> bad = bytes;
    bad.insert(bad.begin() + static_cast<long>(end0), 4, 0x00);
    // class_def[1].class_data_off += 4。
    dextest::wr32(bad, class_defs_off + 32 + 24, cd1 + 4);
    // 全部 code_off += 4（uleb 原地重写，编码长度须不变）。
    for (const auto& [cpos, cval, clen] : co_positions) {
      size_t new_pos = cpos < end0 ? cpos : cpos + 4;
      uint64_t nv = cval + 4;
      std::vector<uint8_t> enc;
      uint64_t t = nv;
      do {
        uint8_t byte = static_cast<uint8_t>(t & 0x7F);
        t >>= 7;
        if (t != 0) byte |= 0x80;
        enc.push_back(byte);
      } while (t != 0);
      CHECK_MSG(enc.size() == clen, "code_off 重编码长度须不变");
      if (enc.size() != clen) return;
      std::memcpy(bad.data() + new_pos, enc.data(), enc.size());
    }
    // 全部 debug_info_off += 4（code_item 在插入点之后，位置 +4）。
    for (const auto& m : methods) {
      if (m.debug_off != 0) {
        dextest::wr32(bad, m.code_off + 4 + 8, m.debug_off + 4);
      }
    }
    // map 条目：code / debug_info / map_list 自指的偏移 += 4（class_data /
    // type_list / string_data 条目在插入点之前，不动）。注意 map 本身
    // 已后移 4 字节，须按新 map_off 读条目（否则先报 92，掩盖待测的
    // 116）。
    uint32_t map_off = dextest::rd32(bytes, 52);
    dextest::wr32(bad, 52, map_off + 4);
    {
      uint32_t mo = dextest::rd32(bad, 52);
      uint32_t count = dextest::rd32(bad, mo);
      for (uint32_t i = 0; i < count; ++i) {
        size_t e = mo + 4 + i * 12;
        uint16_t type = dextest::rd16(bad, e);
        if (type == 0x2001 || type == 0x2003 || type == 0x1000) {
          dextest::wr32(bad, e + 8, dextest::rd32(bad, e + 8) + 4);
        }
      }
    }
    dextest::wr32(bad, 104, dextest::rd32(bad, 104) + 4);
    dextest::wr32(bad, 32, dextest::rd32(bad, 32) + 4);
    refix(bad);
    Diagnostics diags;
    CHECK_MSG(!verify_dex_bytes(bad, diags), "class_data 项间插填充须被抓住");
    CHECK_MSG(diags.has_errors() &&
                  diags.first_error().message.find("校验项 116") !=
                      std::string::npos,
              "须由校验项 116（class_data 连续）抓住");
  }
}

static void test_map_debug_info_type_code() {
  // D-INT-36：正向——好 DEX 的 debug_info 段在 map 里登记为 0x2003，
  // 无 0x2006 条目，须通过；负向——把 0x2003 条目类型码改回 0x2006
  // （上一轮发射器的错法），须由校验项 112（annotations_directory
  // 条目未被 class_def.annotations_off 引用）抓住。
  {
    std::vector<uint8_t> bytes = good_carrier_dex();
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(bytes, diags), "好 DEX 须通过");
    uint32_t map_off = dextest::rd32(bytes, 52);
    uint32_t count = dextest::rd32(bytes, map_off);
    bool has_2003 = false, has_2006 = false;
    for (uint32_t i = 0; i < count; ++i) {
      uint16_t t = dextest::rd16(bytes, map_off + 4 + i * 12);
      if (t == 0x2003) has_2003 = true;
      if (t == 0x2006) has_2006 = true;
    }
    CHECK_MSG(has_2003, "好 DEX 的 map 里须有 0x2003 条目");
    CHECK_MSG(!has_2006, "好 DEX 的 map 里须无 0x2006 条目");
  }
  {
    std::vector<uint8_t> bytes = good_carrier_dex();
    uint32_t map_off = dextest::rd32(bytes, 52);
    uint32_t count = dextest::rd32(bytes, map_off);
    size_t entry = 0;
    for (uint32_t i = 0; i < count; ++i) {
      size_t e = map_off + 4 + i * 12;
      if (dextest::rd16(bytes, e) == 0x2003) entry = e;
    }
    CHECK_MSG(entry != 0, "好 DEX 须有 0x2003 条目可改");
    if (entry == 0) return;
    std::vector<uint8_t> bad = bytes;
    bad[entry] = 0x06;  // 0x2003 → 0x2006：D-INT-36 的错法
    bad[entry + 1] = 0x20;
    refix(bad);
    Diagnostics diags;
    CHECK_MSG(!verify_dex_bytes(bad, diags),
              "0x2003 被改成 0x2006 须被抓住");
    CHECK_MSG(diags.has_errors() &&
                  diags.first_error().message.find("校验项 112") !=
                      std::string::npos,
              "须由校验项 112（annotations_directory 未被引用）抓住");
  }
}

// 拼一个带真实 annotations_directory 的 DEX（发射器第 2 段不产生
// 注解目录，只能手工拼）：在 map_list 末尾追加一条 0x2006 条目，
// 在文件尾追加注解目录字节，class_def[0].annotations_off 指向它，
// file_size/data_size 相应修正、重算 checksum/signature。
static std::vector<uint8_t> craft_ann_dir_dex(uint32_t field_idx,
                                              uint32_t method_idx) {
  std::vector<uint8_t> bytes = good_carrier_dex();
  uint32_t class_defs_off = dextest::rd32(bytes, 100);
  uint32_t map_off = dextest::rd32(bytes, 52);
  uint32_t count = dextest::rd32(bytes, map_off);
  // map_list 须在文件尾，否则无法原地追加条目。
  CHECK(map_off + 4 + count * 12 == bytes.size());
  if (map_off + 4 + count * 12 != bytes.size()) return {};
  uint32_t old_size = static_cast<uint32_t>(bytes.size());
  // 注解目录：头 16 字节 + 1 个字段项 + 1 个方法项。
  std::vector<uint8_t> dir;
  auto put32 = [&](uint32_t v) {
    dir.push_back(static_cast<uint8_t>(v & 0xFF));
    dir.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    dir.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    dir.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
  };
  put32(0);           // class_annotations_off
  put32(1);           // fields_size
  put32(1);           // annotated_methods_size
  put32(0);           // annotated_parameters_size
  put32(field_idx);   // field_annotations[0].field_idx
  put32(0);           // field_annotations[0].annotations_off
  put32(method_idx);  // method_annotations[0].method_idx
  put32(0);           // method_annotations[0].annotations_off
  uint32_t dir_off = old_size + 12;  // 新 map 条目占 12 字节
  bytes.resize(old_size + 12 + dir.size(), 0);
  // 新 map 条目（排最后：偏移最大）。
  size_t e = map_off + 4 + count * 12;
  bytes[e] = 0x06;      // type 0x2006
  bytes[e + 1] = 0x20;  // （小端 u16）
  bytes[e + 2] = 0;     // unused
  bytes[e + 3] = 0;
  dextest::wr32(bytes, e + 4, 1);        // size
  dextest::wr32(bytes, e + 8, dir_off);  // off
  std::memcpy(bytes.data() + dir_off, dir.data(), dir.size());
  dextest::wr32(bytes, map_off, count + 1);  // map 条目数
  // class_def[0].annotations_off 指向注解目录。
  dextest::wr32(bytes, class_defs_off + 20, dir_off);
  dextest::wr32(bytes, 104,
                dextest::rd32(bytes, 104) + 12 + dir.size());  // data_size
  dextest::wr32(bytes, 32, old_size + 12 + dir.size());        // file_size
  refix(bytes);
  return bytes;
}

static void test_annotations_directory_indices() {
  // D-INT-36：校验项 114——注解目录的 field_idx/method_idx 对照
  // field_ids/method_ids 数量断言合法（ART 的同名检查，真机报错
  // "Bad index for field annotation: e060001 >= 2" 就是它）。
  std::vector<uint8_t> good = good_carrier_dex();
  uint32_t field_ids_size = dextest::rd32(good, 80);
  uint32_t method_ids_size = dextest::rd32(good, 88);
  CHECK(field_ids_size >= 1 && method_ids_size >= 1);
  {
    // 正向：field_idx=0、method_idx=0 均合法，须通过。
    std::vector<uint8_t> bytes = craft_ann_dir_dex(0, 0);
    CHECK(!bytes.empty());
    if (!bytes.empty()) {
      Diagnostics diags;
      CHECK_MSG(verify_dex_bytes(bytes, diags),
                "合法注解目录的 DEX 须通过");
    }
  }
  {
    // 负向：field_idx 越界（== field_ids_size），须由 114 抓住，
    // 报错文案与 ART 一致。
    std::vector<uint8_t> bad = craft_ann_dir_dex(field_ids_size, 0);
    CHECK(!bad.empty());
    if (!bad.empty()) {
      Diagnostics diags;
      CHECK_MSG(!verify_dex_bytes(bad, diags), "field_idx 越界须被抓住");
      CHECK_MSG(diags.has_errors() &&
                    diags.first_error().message.find(
                        "Bad index for field annotation") !=
                        std::string::npos,
                "须由校验项 114 报 Bad index for field annotation");
    }
  }
  {
    // 负向：method_idx 越界，同样须由 114 抓住。
    std::vector<uint8_t> bad = craft_ann_dir_dex(0, method_ids_size);
    CHECK(!bad.empty());
    if (!bad.empty()) {
      Diagnostics diags;
      CHECK_MSG(!verify_dex_bytes(bad, diags), "method_idx 越界须被抓住");
      CHECK_MSG(diags.has_errors() &&
                    diags.first_error().message.find(
                        "Bad index for method annotation") !=
                        std::string::npos,
                "须由校验项 114 报 Bad index for method annotation");
    }
  }
}

static void test_map_list_count_decremented() {
  std::vector<uint8_t> bytes = good_carrier_dex();
  uint32_t map_off = dextest::rd32(bytes, 52);
  uint32_t count = dextest::rd32(bytes, map_off);
  CHECK(count > 1);
  std::vector<uint8_t> bad = bytes;
  dextest::wr32(bad, map_off, count - 1);  // 丢掉最后一条（MAP_LIST 自身）
  refix(bad);
  CHECK_MSG(verify_fails(bad), "map_list 缺自身条目须被抓住");
}

static void test_invoke_arg_count_trap() {
  // D-INT-38：35c 的 A（bits 12–15）是参数个数，G（bits 8–11）是
  // 第 5 个参数寄存器；发射器曾把两者写反，A 永远是 0，真机报
  // invalid arg count (0) in invoke-*。以下用篡改后的 DEX 负向对照。
  std::vector<uint8_t> bytes = good_two_carrier_dex();
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
  const dextest::TestMethod* init = nullptr;
  const dextest::TestMethod* perm = nullptr;
  const dextest::TestMethod* on_recv = nullptr;
  for (const auto& m : methods) {
    if (m.name == "<init>" &&
        m.class_desc.find("TieDirectActivity") != std::string::npos) {
      init = &m;
    }
    if (m.name == "onRequestPermissionsResult") perm = &m;
    if (m.name == "onReceive") on_recv = &m;
  }
  CHECK(init != nullptr && perm != nullptr && on_recv != nullptr);
  if (!init || !perm || !on_recv) return;
  // 逐形态断言 word0 精确字节（D-INT-30 的教训：编码表须逐项核对）。
  CHECK(init->code.size() >= 1 && init->code[0] == 0x1070);
  CHECK(perm->code.size() >= 6 && perm->code[0] == 0x406f);
  CHECK(perm->code[5] == 0x5571);
  CHECK(perm->code[7] == 0x4310);
  CHECK(on_recv->code.size() >= 3 && on_recv->code[2] == 0x106e);
  auto put16 = [](std::vector<uint8_t>& b, size_t off, uint16_t v) {
    b[off] = static_cast<uint8_t>(v & 0xFF);
    b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
  };
  {
    // 35c A 被写成 0（D-INT-38 的旧错法原样复现）：<init> 的
    // invoke-direct 0x1070 → 0x0170。
    std::vector<uint8_t> bad = bytes;
    put16(bad, init->code_off + 16, 0x0170);
    refix(bad);
    CHECK_MSG(verify_fails(bad), "invoke-direct A=0 须被校验项 118 抓住");
  }
  {
    // 同上：invoke-super 0x406f → 0x046f（A=4 被写成 0）。
    std::vector<uint8_t> bad = bytes;
    put16(bad, perm->code_off + 16, 0x046f);
    refix(bad);
    CHECK_MSG(verify_fails(bad), "invoke-super A=0 须被校验项 118 抓住");
  }
  {
    // 35c 参数寄存器越界：invoke-super 的 F 从 v5 改成 v6（registers=6）。
    std::vector<uint8_t> bad = bytes;
    put16(bad, perm->code_off + 16 + 2 * 2, 0x6432);
    refix(bad);
    CHECK_MSG(verify_fails(bad), "invoke 参数寄存器越界须被校验项 119 抓住");
  }
  {
    // invoke-interface 正向：invoke-virtual 0x106e → 0x1072，A=1 不变。
    std::vector<uint8_t> ok = bytes;
    put16(ok, on_recv->code_off + 16 + 2 * 2, 0x1072);
    refix(ok);
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(ok, diags), "invoke-interface A=1 须通过");
  }
  {
    // invoke-interface 负向：A=0。
    std::vector<uint8_t> bad = bytes;
    put16(bad, on_recv->code_off + 16 + 2 * 2, 0x0072);
    refix(bad);
    CHECK_MSG(verify_fails(bad), "invoke-interface A=0 须被校验项 118 抓住");
  }
  {
    // range 正向：invoke-super 0x406f → 0x0475（count=4），unit2 改
    // 成首寄存器 v2（v2..v5 连续 4 个）。
    std::vector<uint8_t> ok = bytes;
    put16(ok, perm->code_off + 16, 0x0475);
    put16(ok, perm->code_off + 16 + 2 * 2, 0x0002);
    refix(ok);
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(ok, diags), "invoke-super/range count=4 须通过");
  }
  {
    // range 负向：count=3（应为 4）。
    std::vector<uint8_t> bad = bytes;
    put16(bad, perm->code_off + 16, 0x0375);
    put16(bad, perm->code_off + 16 + 2 * 2, 0x0002);
    refix(bad);
    CHECK_MSG(verify_fails(bad), "invoke-super/range count=3 须被校验项 120 抓住");
  }
  {
    // range 负向：首寄存器 v4，4 个参数占到 v7，超出 registers=6。
    std::vector<uint8_t> bad = bytes;
    put16(bad, perm->code_off + 16, 0x0475);
    put16(bad, perm->code_off + 16 + 2 * 2, 0x0004);
    refix(bad);
    CHECK_MSG(verify_fails(bad), "invoke/range 首寄存器越界须被校验项 121 抓住");
  }
  {
    // 正向对照：只重算 checksum/signature，不改指令，仍须通过。
    std::vector<uint8_t> same = bytes;
    refix(same);
    Diagnostics diags;
    CHECK(verify_dex_bytes(same, diags));
  }
}

static bool verify_fails_item(const std::vector<uint8_t>& bytes,
                              int item) {
  Diagnostics diags;
  bool ok = verify_dex_bytes(bytes, diags);
  if (ok || !diags.has_errors()) return false;
  if (diags.first_error().code != "TD-D-115") return false;
  return diags.first_error().message.find("校验项 " +
                                          std::to_string(item)) !=
         std::string::npos;
}

// D-INT-61: 方法 outs_size（code_item 头 +4）被改小到 invoke 实参个数
// 以下，须被校验项 139 抓住。code-a-demo $code$1 即此形态（outs=1、
// invoke-direct 实参 2）。用 test_invoke_arg_count_trap 同一份两载体
// DEX：perm 方法首指令即 invoke-super（A=4），outs 改成 0 必超。
static void test_dint61_outs_size_trap() {
  std::vector<uint8_t> bytes = good_two_carrier_dex();
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
  const dextest::TestMethod* perm = nullptr;
  for (const auto& m : methods) {
    if (m.name == "onRequestPermissionsResult") perm = &m;
  }
  CHECK(perm != nullptr);
  CHECK(perm->code.size() >= 6 && perm->code[0] == 0x406f);
  {
    std::vector<uint8_t> bad = bytes;
    dextest::wr16(bad, perm->code_off + 4, 0);  // outs_size: 4 -> 0
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 139),
              "invoke 实参个数超出 outs_size 须被校验项 139 抓住");
  }
  {
    // 正向对照：outs 改回原值（>=4），仍须通过。
    std::vector<uint8_t> same = bytes;
    refix(same);
    Diagnostics diags;
    CHECK(verify_dex_bytes(same, diags));
  }
}

// --- try-catch-finally (stage-3 W2) -----------------------------------------
// Same four-method fixture as test_dex_emit.cpp (duplicated: the two
// test binaries share no code, like the five-return-forms fixture).
static std::vector<uint8_t> good_try_dex() {
  Diagnostics diags;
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
    m.access_flags = 0x1 | 0x8;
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
  // fixtures: 0x000e = return-void): throw v0 is 0x0027,
  // move-exception v0 is 0x000d.
  add("demoTyped", {0x0027, 0x000e, 0x000d, 0x000e},
      {item(0, 1, {handler("Ljava/io/IOException;", 2)})});
  add("demoCatchAll", {0x0027, 0x000e, 0x000d, 0x0027},
      {item(0, 1, {handler("", 2)})});
  add("demoOdd", {0x0027, 0x000d, 0x000e},
      {item(0, 1, {handler("Ljava/io/IOException;", 1)})});
  add("demoTwo", {0x0027, 0x000e, 0x000d, 0x000e, 0x000d, 0x000e},
      {item(0, 3, {handler("Ljava/io/IOException;", 2)}),
       item(1, 2, {handler("Ljava/lang/Exception;", 4)})});
  set.classes.push_back(cls);
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags, nullptr);
  if (diags.has_errors()) {
    std::printf("good_try_dex emit failed: %s\n",
                diags.first_error().message.c_str());
  }
  return bytes;
}

static void test_try_dex_passes() {
  std::vector<uint8_t> bytes = good_try_dex();
  CHECK(!bytes.empty());
  Diagnostics diags;
  CHECK_MSG(verify_dex_bytes(bytes, diags),
            "try DEX (typed + catch-all + odd + nested) must verify");
}

static void test_try_assertions() {
  std::vector<uint8_t> bytes = good_try_dex();
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
  const dextest::TestMethod* typed = nullptr;
  const dextest::TestMethod* two = nullptr;
  for (const auto& m : methods) {
    if (m.name == "demoTyped") typed = &m;
    if (m.name == "demoTwo") two = &m;
  }
  CHECK(typed != nullptr && two != nullptr);
  if (!typed || !two) return;
  auto put16 = [](std::vector<uint8_t>& b, size_t off, uint16_t v) {
    b[off] = static_cast<uint8_t>(v & 0xFF);
    b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
  };
  auto put32 = [](std::vector<uint8_t>& b, size_t off, uint32_t v) {
    b[off] = static_cast<uint8_t>(v & 0xFF);
    b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    b[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    b[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFF);
  };
  auto put8 = [](std::vector<uint8_t>& b, size_t off, uint8_t v) {
    b[off] = v;
  };
  // demoTyped: 4 insns, try_base = code_off + 16 + 8；handlers 列表在
  // try_base + 8（1 try_item × 8 字节）。try_item 布局（规范，
  // D-INT-53）：start_addr uint 在 +0、insn_count 在 +4、handler_off
  // 在 +6（相对 handlers 列表首字节）。
  size_t typed_try = typed->code_off + 16 + 4 * 2;
  size_t typed_list = typed_try + 8;
  // demoTwo: 6 insns, try_base = code_off + 16 + 12.
  size_t two_try = two->code_off + 16 + 6 * 2;
  {
    // 122: try_items 未按 start_addr 排序（交换两条 try 的 start）。
    std::vector<uint8_t> bad = bytes;
    put32(bad, two_try, 1);
    put32(bad, two_try + 8, 0);
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 122), "unsorted try_items -> 122");
  }
  {
    // 123: try 范围超出 insns（count 1 -> 99）。
    std::vector<uint8_t> bad = bytes;
    put16(bad, typed_try + 4, 99);
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 123), "try range overflow -> 123");
  }
  {
    // 124: try 范围部分重叠（第二条 [1,3) 改成 [2,4)，与 [0,3) 交叉）。
    std::vector<uint8_t> bad = bytes;
    put32(bad, two_try + 8, 2);
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 124), "partial overlap -> 124");
  }
  {
    // 125: handler_off 未指向 handler 列表项（改成 16）。
    std::vector<uint8_t> bad = bytes;
    put16(bad, typed_try + 6, 16);
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 125), "bad handler_off -> 125");
  }
  {
    // 126: catch 类型索引越界（type_idx 改成 127）。
    std::vector<uint8_t> bad = bytes;
    uint16_t hoff = dextest::rd16(bytes, typed_try + 6);
    put8(bad, typed_list + hoff + 1, 0x7F);
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 126), "catch type oob -> 126");
  }
  {
    // 127: move-exception 不在处理块入口（pc0 的 throw 改成
    // move-exception v0 = 0x000d）。
    std::vector<uint8_t> bad = bytes;
    put16(bad, typed->code_off + 16, 0x000d);
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 127), "stray move-exception -> 127");
  }
  {
    // 128: throw 未被 try 覆盖（try start 0 -> 1，pc0 的 throw 落到
    // 范围外）。
    std::vector<uint8_t> bad = bytes;
    put32(bad, typed_try, 1);
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 128), "uncovered throw -> 128");
  }
  {
    // D-INT-53 (a)：旧布局 try_item（start u16 在 +0、count u16 在
    // +2、handler_off u16 在 +4）——新布局读成 start 0x00010000、
    // count 33，范围溢出 → 123。
    std::vector<uint8_t> bad = bytes;
    put16(bad, typed_try, 0);
    put16(bad, typed_try + 2, 1);
    put16(bad, typed_try + 4, 33);
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 123), "old-layout try_item -> 123");
  }
  {
    // D-INT-53 (b)：旧的 code_item 相对 handler_off（列表基址 32 +
    // 1 = 33）——新布局要求列表相对偏移（应为 1），33 不在 handler
    // 列表项偏移里 → 125。
    std::vector<uint8_t> bad = bytes;
    put16(bad, typed_try + 6, 33);
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 125),
              "code_item-relative handler_off -> 125");
  }
  {
    // 129: goto 目标超出 insns（pc1 的 return-void 改成 goto +127）。
    std::vector<uint8_t> bad = bytes;
    put16(bad, typed->code_off + 16 + 2, 0x7f28);
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 129), "goto oob -> 129");
  }
  {
    // 130: new-instance 类型引用越界（pc1 改成 new-instance v0 =
    // 0x0022，类型索引取自 pc2 的指令字，改成 0x7fff）。
    std::vector<uint8_t> bad = bytes;
    put16(bad, typed->code_off + 16 + 2, 0x0022);
    put16(bad, typed->code_off + 16 + 4, 0x7fff);
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 130), "new-instance oob -> 130");
  }
}

// --- synthetic inner classes (stage-3 W3) -----------------------------------
// Same IR shape as the emit tests (duplicated fixture): synthetic class
// 示例.主窗口$1 (Runnable, int + text captures) + onCreate override.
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

static std::vector<uint8_t> good_synth_dex() {
  Diagnostics diags;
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
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  if (diags.has_errors()) return {};
  return emit_dex_bytes(set, nullptr, diags, nullptr);
}

static void test_synth_dex_passes() {
  std::vector<uint8_t> bytes = good_synth_dex();
  CHECK(!bytes.empty());
  Diagnostics diags;
  CHECK_MSG(verify_dex_bytes(bytes, diags),
            "synthetic DEX must pass the independent verifier");
}

static void test_synth_iput_assertions() {
  std::vector<uint8_t> bytes = good_synth_dex();
  CHECK(!bytes.empty());
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
  const dextest::TestMethod* init = nullptr;
  for (const auto& m : methods)
    if (m.class_desc == "L示例/主窗口$1;" && m.name == "<init>") init = &m;
  CHECK(init != nullptr);
  if (init == nullptr) return;
  CHECK(init->code.size() == 8);
  // <init> code: invoke-direct, iput, iput-object, return-void.
  // The first iput's field index sits at code_off + 16 + 4*2.
  size_t iput_ref = init->code_off + 16 + 4 * 2;
  {
    // 131: iput 字段引用越界（改成 0xFFFF）。
    std::vector<uint8_t> bad = bytes;
    bad[iput_ref] = 0xFF;
    bad[iput_ref + 1] = 0xFF;
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 131), "iput bad field ref -> 131");
  }
  {
    // 60: iput 被改成未知 opcode（0x5f -> 0x3e 未用区）须被抓住。
    std::vector<uint8_t> bad = bytes;
    bad[init->code_off + 16 + 3 * 2] = 0x3e;
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 60), "iput unknown opcode -> 60");
  }
}

// ---- D-INT-54：校验项 137/138 —— 字段访问 opcode 须与字段类型一致 ----
// good_synth_dex() 的 $1.<init> 码：invoke-direct（码元 0–2）、iput
// （码元 3–4，int 字段 __cap_n）、iput-object（码元 5–6，text 字段
// __capref_0）、return-void（码元 7）。互换两处字段引用即造出类型
// 错配；旧校验器只查引用越界，对此全绿——webview $code$0 的 #网页
// （WebView）读成 R$attr.title（int）即此形态，真机报 VerifyError。
static void test_field_opcode_type_assertions() {
  std::vector<uint8_t> bytes = good_synth_dex();
  CHECK(!bytes.empty());
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(bytes);
  const dextest::TestMethod* init = nullptr;
  for (const auto& m : methods)
    if (m.class_desc == "L示例/主窗口$1;" && m.name == "<init>") init = &m;
  CHECK(init != nullptr);
  if (init == nullptr) return;
  CHECK(init->code.size() == 8);
  size_t iput_op = init->code_off + 16 + 3 * 2;       // opcode 0x59
  size_t iput_ref = init->code_off + 16 + 4 * 2;      // int 字段
  size_t iput_obj_op = init->code_off + 16 + 5 * 2;   // opcode 0x5b
  size_t iput_obj_ref = init->code_off + 16 + 6 * 2;  // text 字段
  CHECK(bytes[iput_op] == 0x59);
  CHECK(bytes[iput_obj_op] == 0x5b);
  {
    // 138: iput-object 的引用改指 int 字段。
    std::vector<uint8_t> bad = bytes;
    bad[iput_obj_ref] = bytes[iput_ref];
    bad[iput_obj_ref + 1] = bytes[iput_ref + 1];
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 138),
              "iput-object on int field -> 138");
  }
  {
    // 138: iput 的引用改指 text 字段。
    std::vector<uint8_t> bad = bytes;
    bad[iput_ref] = bytes[iput_obj_ref];
    bad[iput_ref + 1] = bytes[iput_obj_ref + 1];
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 138), "iput on ref field -> 138");
  }
  {
    // 138: iget-object（0x5b 改 0x54）读 int 字段。
    std::vector<uint8_t> bad = bytes;
    bad[iput_obj_op] = 0x54;
    bad[iput_obj_ref] = bytes[iput_ref];
    bad[iput_obj_ref + 1] = bytes[iput_ref + 1];
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 138),
              "iget-object on int field -> 138");
  }
  {
    // 137: sget-object（0x5b 改 0x62）引用越界（0xFFFF）。
    std::vector<uint8_t> bad = bytes;
    bad[iput_obj_op] = 0x62;
    bad[iput_obj_ref] = 0xFF;
    bad[iput_obj_ref + 1] = 0xFF;
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 137),
              "sget-object bad field ref -> 137");
  }
  {
    // 正向对照：iput 改 iget（0x59 改 0x52），仍指 int 字段——须通过。
    std::vector<uint8_t> good = bytes;
    good[iput_op] = 0x52;
    refix(good);
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(good, diags),
              "iget on int field must pass");
  }
  {
    // 正向对照：iput-object 改 sget-object（0x5b 改 0x62），仍指
    // text 字段——须通过。
    std::vector<uint8_t> good = bytes;
    good[iput_obj_op] = 0x62;
    refix(good);
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(good, diags),
              "sget-object on ref field must pass");
  }
}

// ---- 第 3 段 W5：校验项 132–135 否定测试 ----

// 含 JavascriptInterface 注解的 DEX（JS 类一个方法），供 132 用。
static std::vector<uint8_t> good_js_dex() {
  Diagnostics diags;
  IrModule ir;
  ir.module_name = "com.example.demo";
  ir.files = {"桥.t"};
  IrFunction greet;
  greet.qualified_name = "示例.桥接.JsBridge.问候";
  greet.class_name = "示例.桥接.JsBridge";
  greet.is_js_interface = true;
  greet.signature.name = "问候";
  greet.signature.qualified_name = greet.qualified_name;
  IrType text;
  text.kind = IrTypeKind::Text;
  greet.signature.return_type = text;
  greet.signature.has_this = true;
  IrType cls_t;
  cls_t.kind = IrTypeKind::Class;
  cls_t.qualified_name = "示例.桥接.JsBridge";
  greet.signature.this_type = cls_t;
  greet.signature.params = {text};
  greet.params = {IrParam{"本对象", cls_t, 0}, IrParam{"参数0", text, 1}};
  greet.range = make_range(0, 30, 1);
  ir.functions.push_back(greet);
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  if (diags.has_errors()) return {};
  BindingTable bindings;
  {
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
    bindings.AddParsedClass(pc, src, opts, d);
  }
  return emit_dex_bytes(set, &bindings, diags, nullptr);
}

// 在字符串区等长替换一段字符串内容（长度须相等）。
static bool patch_string_content(std::vector<uint8_t>& bytes,
                                 const std::string& from,
                                 const std::string& to) {
  if (from.size() != to.size()) return false;
  uint32_t n = dextest::rd32(bytes, 56);
  uint32_t off = dextest::rd32(bytes, 60);
  for (uint32_t i = 0; i < n; ++i) {
    uint32_t sdo = dextest::rd32(bytes, off + i * 4);
    size_t pos = sdo;
    uint64_t len = 0;
    if (!dextest::read_uleb(bytes, pos, len)) return false;
    size_t content = pos;
    std::string s;
    while (pos < bytes.size() && bytes[pos] != 0)
      s.push_back(static_cast<char>(bytes[pos++]));
    if (s == from) {
      std::memcpy(bytes.data() + content, to.data(), to.size());
      return true;
    }
  }
  return false;
}

// map_list 里找某类型条目的偏移（-1 表示无）。
static int32_t map_entry_off(const std::vector<uint8_t>& bytes,
                             uint16_t want) {
  uint32_t map_off = dextest::rd32(bytes, 52);
  uint32_t count = dextest::rd32(bytes, map_off);
  for (uint32_t i = 0; i < count; ++i) {
    uint16_t type = dextest::rd16(bytes, map_off + 4 + i * 12);
    if (type == want)
      return static_cast<int32_t>(
          dextest::rd32(bytes, map_off + 4 + i * 12 + 8));
  }
  return -1;
}

// 132：注解可见性字节非法、注解 type_idx 越界。
static void test_annotation_item_assertions() {
  std::vector<uint8_t> good = good_js_dex();
  CHECK(!good.empty());
  if (good.empty()) return;
  {
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(good, diags), "注解 DEX 正向须通过");
  }
  int32_t item_off = map_entry_off(good, 0x2004);
  CHECK(item_off > 0);
  if (item_off <= 0) return;
  {
    // 可见性字节非法（0x01 → 0x03）。
    std::vector<uint8_t> bad = good;
    CHECK(bad[item_off] == 0x01);
    bad[item_off] = 0x03;
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 132), "注解可见性非法 -> 132");
  }
  {
    // type_idx 越界（单字节 uleb 改为 0x7F，类型表远小于 127 项）。
    std::vector<uint8_t> bad = good;
    bad[item_off + 1] = 0x7F;
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 132), "注解 type_idx 越界 -> 132");
  }
}

// 含 $ 合成名的 DEX（类 test/Foo$12 + 方法 $code$12），供 133 用。
static std::vector<uint8_t> good_dollar_dex() {
  Diagnostics diags;
  CarrierSet set;
  set.dex_version = 38;
  CarrierClass cls;
  cls.binary_name = "test/Foo$12";
  cls.super_name = "java/lang/Object";
  CarrierMethod m;
  m.name = "$code$12";
  m.descriptor = "()V";
  m.access_flags = 0x1 | 0x8 | 0x100;  // PUBLIC|STATIC|NATIVE
  cls.methods.push_back(m);
  set.classes.push_back(cls);
  return emit_dex_bytes(set, nullptr, diags, nullptr);
}

// 133：定义方法名含 $ 但不是 $code$<数字>；定义类名含 $ 但尾不是
// Code/数字。等长补丁不改变字符串/类型/方法三张表的排序（均按索引
// 比较），只触发 133。
static void test_synthetic_naming_assertions() {
  std::vector<uint8_t> good = good_dollar_dex();
  CHECK(!good.empty());
  if (good.empty()) return;
  {
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(good, diags), "$ 命名 DEX 正向须通过");
  }
  {
    std::vector<uint8_t> bad = good;
    CHECK(patch_string_content(bad, "$code$12", "$code$AB"));
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 133), "方法名 $code$AB -> 133");
  }
  {
    std::vector<uint8_t> bad = good;
    CHECK(patch_string_content(bad, "Ltest/Foo$12;", "Ltest/Foo$Ba;"));
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 133), "类名 Foo$Ba -> 133");
  }
  // 注：$td 尾缀的项 133 放行不走等长补丁——$code$12（$ 排最前）改
  // 成 onCre$td（o）会打乱 string_ids 的 UTF-16 排序、先撞项 24。
  // 真实 onCreate$td 的项 64 + 项 133 覆盖在
  // test_activity_carrier_td_dex_verifies（carrier_templates）。
}

// 134：debug_info 行号倒退（首个特殊操作码 0x0e → 0x0d，
// line_delta -1）。
static void test_debug_info_line_regression() {
  std::vector<uint8_t> good = good_carrier_dex();
  CHECK(!good.empty());
  if (good.empty()) return;
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(good);
  const dextest::TestMethod* m = nullptr;
  for (const auto& tm : methods) {
    if (tm.debug_off != 0) {
      m = &tm;
      break;
    }
  }
  CHECK(m != nullptr);
  if (m == nullptr) return;
  size_t pos = m->debug_off;
  uint64_t line_start = 0, params = 0;
  CHECK(dextest::read_uleb(good, pos, line_start));
  CHECK(dextest::read_uleb(good, pos, params));
  CHECK(pos < good.size() && good[pos] == 0x06);  // SET_PROLOGUE_END
  size_t special_off = pos + 1;
  CHECK(special_off < good.size() && good[special_off] == 0x0e);
  if (special_off >= good.size() || good[special_off] != 0x0e) return;
  std::vector<uint8_t> bad = good;
  bad[special_off] = 0x0d;  // line_delta -1：行号倒退
  refix(bad);
  CHECK_MSG(verify_fails_item(bad, 134), "debug_info 行号倒退 -> 134");
}

// 双接口 DEX，供 135 用。
static std::vector<uint8_t> good_iface_dex() {
  Diagnostics diags;
  CarrierSet set;
  set.dex_version = 38;
  CarrierClass cls;
  cls.binary_name = "test/DupIface";
  cls.super_name = "java/lang/Object";
  // interfaces 存二进制名（无 L...; 包裹，与模板表同形）。
  cls.interfaces = {"android/speech/tts/TextToSpeech$OnInitListener",
                    "android/view/View$OnTouchListener"};
  CarrierMethod m;
  m.name = "m";
  m.descriptor = "()V";
  m.access_flags = 0x1 | 0x8 | 0x100;  // PUBLIC|STATIC|NATIVE
  cls.methods.push_back(m);
  set.classes.push_back(cls);
  return emit_dex_bytes(set, nullptr, diags, nullptr);
}

// 按描述符找类型索引（-1 表示无）。
static int32_t find_type_idx(const std::vector<uint8_t>& b,
                             const std::string& want) {
  uint32_t n = dextest::rd32(b, 64);
  uint32_t off = dextest::rd32(b, 68);
  uint32_t soff = dextest::rd32(b, 60);
  for (uint32_t i = 0; i < n; ++i) {
    uint32_t sidx = dextest::rd32(b, off + i * 4);
    uint32_t sdo = dextest::rd32(b, soff + sidx * 4);
    size_t pos = sdo;
    uint64_t len = 0;
    dextest::read_uleb(b, pos, len);
    std::string s;
    while (pos < b.size() && b[pos] != 0)
      s.push_back(static_cast<char>(b[pos++]));
    if (s == want) return static_cast<int32_t>(i);
  }
  return -1;
}

// 135：接口重复、接口是类自身、接口是父类。校验器不查 type_list
// 排序（只查对齐与合法性），三处补丁直达 135。
static void test_interface_assertions() {
  std::vector<uint8_t> good = good_iface_dex();
  CHECK(!good.empty());
  if (good.empty()) return;
  {
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(good, diags), "双接口 DEX 正向须通过");
  }
  uint32_t class_defs_off = dextest::rd32(good, 100);
  // class_def：class_idx +0、access +4、superclass +8、interfaces_off +12。
  uint32_t ifaces_off = dextest::rd32(good, class_defs_off + 12);
  CHECK(ifaces_off != 0);
  if (ifaces_off == 0) return;
  // type_list：u32 大小（规范如此，非 uleb；D-INT-37 的 d8 实测
  // “6 字节项后补 2 字节”即 4 字节 size + 1 项）+ u16 条目。
  CHECK(dextest::rd32(good, ifaces_off) == 0x02);
  size_t e0 = ifaces_off + 4;
  size_t e1 = ifaces_off + 6;
  uint16_t t0 = dextest::rd16(good, e0);
  uint16_t t1 = dextest::rd16(good, e1);
  CHECK(t0 != t1);
  uint32_t class_idx = dextest::rd32(good, class_defs_off);
  int32_t super_idx = find_type_idx(good, "Ljava/lang/Object;");
  CHECK(super_idx >= 0);
  auto put16 = [](std::vector<uint8_t>& b, size_t off, uint16_t v) {
    b[off] = static_cast<uint8_t>(v & 0xFF);
    b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
  };
  {
    std::vector<uint8_t> bad = good;
    put16(bad, e1, t0);  // 第二项改为第一项：重复
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 135), "接口重复 -> 135");
  }
  {
    std::vector<uint8_t> bad = good;
    put16(bad, e0, static_cast<uint16_t>(class_idx));  // 接口是类自身
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 135), "接口是类自身 -> 135");
  }
  {
    std::vector<uint8_t> bad = good;
    put16(bad, e0, static_cast<uint16_t>(super_idx));  // 接口是父类
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 135), "接口是父类 -> 135");
  }
}

// D-INT-50 立项、D-INT-52 订正：static_values 深层有效性（校验项 136）。
// 手工载体类含三种静态字段：int 常量、int[] 常量、无常量 int。按真实
// AOSP 表与 ART 的 CheckStaticFieldTypes，好 DEX 应为：int 7、[I 字段
// 取 null（0x1e，数组不可作静态初值）、无常量 int 取 int 0（null 不许
// 用于 primitive 字段）。测试内用硬编码真实表（array=0x1c、null=0x1e）
// 定位各值标签字节——不共用发射器/校验器的表；逐个把标签改成错值并重算
// checksum/signature，校验器须报校验项 136。
static void test_static_values_assertions() {
  CarrierSet set;
  CarrierClass cls;
  cls.binary_name = "com/example/test/Statics";
  cls.super_name = "java/lang/Object";
  CarrierField fi;
  fi.name = "plain";
  fi.type = "I";
  fi.access_flags = 0x0019;
  fi.has_constant_value = true;
  fi.constant_value = 7;
  CarrierField fa;
  fa.name = "arr";
  fa.type = "[I";
  fa.access_flags = 0x0019;
  fa.has_constant_value = true;
  fa.constant_array = {0x7f030000, 0};
  CarrierField fn;
  fn.name = "nocst";
  fn.type = "I";
  fn.access_flags = 0x0019;
  // has_constant_value=false → 该类型零值（int 0，不是 null；D-INT-52）
  cls.fields = {fi, fa, fn};
  set.classes = {cls};
  Diagnostics diags;
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(!bytes.empty());
  if (bytes.empty()) return;
  {
    Diagnostics vdiags;
    CHECK_MSG(verify_dex_bytes(bytes, vdiags), "static_values: good dex passes");
  }
  // 测试内 AOSP encoded_value 解码器（硬编码常量表，不共用生产代码）：
  // 0x04 int、0x1c array、0x1e null；其余类型一律拒绝。
  struct TestStaticValue {
    size_t tag_off = 0;
    bool is_array = false;
    bool is_null = false;
    int32_t scalar = 0;
    std::vector<int32_t> array;
  };
  std::function<bool(const std::vector<uint8_t>&, size_t&, TestStaticValue*)>
      decode_value = [&](const std::vector<uint8_t>& b, size_t& pos,
                         TestStaticValue* out) -> bool {
    if (pos >= b.size()) return false;
    out->tag_off = pos;
    uint8_t head = b[pos++];
    uint8_t type = head & 0x1F;
    uint8_t arg = head >> 5;
    if (type == 0x04) {  // VALUE_INT
      uint32_t v = 0;
      for (uint8_t i = 0; i <= arg && pos < b.size(); ++i)
        v |= static_cast<uint32_t>(b[pos++]) << (8 * i);
      if (arg < 3 && (v & (1u << (8 * (arg + 1) - 1))) != 0)
        v |= static_cast<uint32_t>(~0u << (8 * (arg + 1)));
      out->scalar = static_cast<int32_t>(v);
      return true;
    }
    if (type == 0x1c) {  // VALUE_ARRAY
      uint64_t n = 0;
      if (!dextest::read_uleb(b, pos, n)) return false;
      out->is_array = true;
      for (uint64_t i = 0; i < n; ++i) {
        TestStaticValue elem;
        if (!decode_value(b, pos, &elem) || elem.is_array || elem.is_null)
          return false;
        out->array.push_back(elem.scalar);
      }
      return true;
    }
    if (type == 0x1e) {  // VALUE_NULL
      out->is_null = true;
      return arg == 0;
    }
    return false;
  };
  uint32_t class_defs_off = dextest::rd32(bytes, 100);
  uint32_t static_values_off = dextest::rd32(bytes, class_defs_off + 28);
  CHECK(static_values_off != 0);
  if (static_values_off == 0) return;
  size_t pos = static_values_off;
  uint64_t count = 0;
  CHECK(dextest::read_uleb(bytes, pos, count) && count == 3);
  if (count != 3) return;
  // 值按 field_idx 顺序（arr、nocst、plain），按内容定位，不依赖顺序。
  size_t int7_tag = 0, int0_tag = 0, null_tag = 0;
  bool has_int7 = false, has_int0 = false, has_null = false;
  for (uint64_t i = 0; i < count; ++i) {
    TestStaticValue v;
    CHECK(decode_value(bytes, pos, &v));
    if (v.is_array) {
      CHECK_MSG(false, "static_values: array value must not be emitted");
    } else if (v.is_null) {
      has_null = true;
      null_tag = v.tag_off;
    } else if (v.scalar == 7) {
      has_int7 = true;
      int7_tag = v.tag_off;
    } else if (v.scalar == 0) {
      has_int0 = true;
      int0_tag = v.tag_off;
    } else {
      CHECK_MSG(false, "static_values: unexpected scalar");
    }
  }
  CHECK(has_int7 && has_int0 && has_null);
  if (!has_int7 || !has_int0 || !has_null) return;
  // 原始字节断言（不经解码器，D-INT-50 的教训）：数组型字段的标签字节
  // 须是 VALUE_NULL 0x1e（不是幻影 null 0x11），无常量 int 字段的标
  // 签字节须是 VALUE_INT 0x04。
  CHECK_MSG(bytes[null_tag] == 0x1e,
            "static_values: array field tag byte is 0x1e null");
  CHECK_MSG(bytes[int0_tag] == 0x04,
            "static_values: no-constant int tag byte is 0x04");
  {
    // (a) 数组型字段的 null 改成合法的空数组编码（标签 0x1c + size 0，
    // 占其后一字节）：值本身合法，但 ART 的字段类型核对须拒（数组不可
    // 作静态初值）→ 136。
    std::vector<uint8_t> bad = bytes;
    bad[null_tag] = 0x1c;
    bad[null_tag + 1] = 0x00;  // array size 0（原为下一值的标签字节）
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 136), "array value for [I -> 136");
  }
  {
    // (b) 幻影表标签 0x0f（D-INT-50 的数组码，真实表里不存在）→ 136。
    std::vector<uint8_t> bad = bytes;
    bad[null_tag] = 0x0f;
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 136), "phantom tag 0x0f -> 136");
  }
  {
    // (c) int 标签改成 0x11（double 码；D-INT-50 的幻影 null 码）：
    // 跳过器读成 1 字节 double 合法，但字段类型核对须拒（double 值
    // 用于 int 字段）→ 136。
    std::vector<uint8_t> bad = bytes;
    bad[int7_tag] = 0x11;
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 136), "double tag for int field -> 136");
  }
  {
    // (d) 无常量 int 字段的 int 0 标签改成 null 0x1e：跳过器合法，
    // 但字段类型核对须拒（null 不许用于 primitive 字段）→ 136。
    std::vector<uint8_t> bad = bytes;
    bad[int0_tag] = 0x1e;
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 136), "null tag for int field -> 136");
  }
}

// D-INT-92 用夹具：合成类含一个静态方法，体内 new int[2]（结果丢
// 弃）后 return 0。返回类型 int 使 `I` 进类型表，供负向篡改取用。
static IrType v_i32() {
  IrType t;
  t.kind = IrTypeKind::I32;
  return t;
}
static IrType v_array_of(const IrType& e) {
  IrType t;
  t.kind = IrTypeKind::Array;
  t.element = std::make_shared<IrType>(e);
  return t;
}
static IrValue v_temp(uint32_t id, const IrType& t) {
  IrValue v;
  v.kind = IrValue::Kind::Temp;
  v.id = id;
  v.type = t;
  return v;
}
static IrValue v_const_int(int64_t n) {
  IrValue v;
  v.kind = IrValue::Kind::ConstInt;
  v.int_value = n;
  v.type = v_i32();
  return v;
}
static IrInstruction v_insn(IrOp op, IrValue result,
                            std::vector<IrValue> operands) {
  IrInstruction in;
  in.op = op;
  in.result = result;
  in.operands = std::move(operands);
  in.range = make_range(0, 10, 1);
  return in;
}

static std::vector<uint8_t> new_array_dex() {
  IrModule ir;
  ir.module_name = "com.example.demo";
  ir.files = {"主.t"};
  IrSyntheticClass sc;
  sc.qualified_name = "示例.新数组";
  sc.super_name = "java.lang.Object";
  IrFunction fn;
  fn.qualified_name = "示例.新数组.建";
  fn.class_name = "示例.新数组";
  fn.signature.return_type = v_i32();
  fn.signature.is_static = true;
  fn.signature.name = "建";
  fn.signature.qualified_name = "示例.新数组.建";
  fn.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  bb.instructions.push_back(v_insn(
      IrOp::NewArray, v_temp(0, v_array_of(v_i32())), {v_const_int(2)}));
  bb.instructions.push_back(v_insn(IrOp::Return, IrValue{}, {v_const_int(0)}));
  fn.blocks.push_back(bb);
  sc.methods.push_back(fn);
  ir.synthetic_classes.push_back(sc);
  Diagnostics diags;
  DexBackend backend(ir, nullptr, diags);
  DexFile dex = backend.emit_dex();
  if (diags.has_errors() || dex.bytes.empty()) return {};
  return dex.bytes;
}

// 在 DEX 类型表中找描述符为 want 的类型索引，无则返回 -1。
static int find_type_index(const std::vector<uint8_t>& b,
                           const std::string& want) {
  if (b.size() < 112) return -1;
  uint32_t type_ids_size = dextest::rd32(b, 64);
  uint32_t type_ids_off = dextest::rd32(b, 68);
  uint32_t string_ids_off = dextest::rd32(b, 60);
  for (uint32_t i = 0; i < type_ids_size; ++i) {
    uint32_t sidx = dextest::rd32(b, type_ids_off + i * 4);
    uint32_t sdo = dextest::rd32(b, string_ids_off + sidx * 4);
    size_t pos = sdo;
    uint64_t n = 0;
    if (!dextest::read_uleb(b, pos, n)) continue;
    std::string s;
    while (pos < b.size() && b[pos] != 0)
      s.push_back(static_cast<char>(b[pos++]));
    if (s == want) return static_cast<int>(i);
  }
  return -1;
}

// 定位方法体内 new-array 指令的类型索引码元在文件中的偏移，无则 0。
static size_t find_new_array_type_off(const std::vector<uint8_t>& b,
                                      const std::string& method_name) {
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(b);
  for (const auto& m : methods) {
    if (m.name != method_name) continue;
    for (size_t i = 0; i + 1 < m.code.size(); ++i) {
      if ((m.code[i] & 0xFF) == 0x23) {
        return m.code_off + 16 + (i + 1) * 2;
      }
    }
  }
  return 0;
}

static void test_dint92_new_array_type_assertions() {
  // D-INT-92：校验项 140——new-array 的类型索引须是数组类型。
  // 正向：发射器修后 new int[2] 发 `[I`，DEX 须通过。
  std::vector<uint8_t> good = new_array_dex();
  CHECK(!good.empty());
  if (good.empty()) return;
  {
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(good, diags), "new-array `[I` 的 DEX 须通过");
  }
  size_t off = find_new_array_type_off(good, "建");
  CHECK_MSG(off != 0, "须定位到 new-array 指令");
  if (off == 0) return;
  // 负向 1：把类型索引改成 `I`（旧发射器的输出），须由 140 抓住。
  int i_idx = find_type_index(good, "I");
  CHECK_MSG(i_idx >= 0, "类型表须含 I（返回类型）");
  if (i_idx >= 0) {
    std::vector<uint8_t> bad = good;
    dextest::wr16(bad, off, static_cast<uint16_t>(i_idx));
    refix(bad);
    CHECK_MSG(verify_fails(bad), "new-array 配 `I` 须被校验项 140 抓住");
    Diagnostics diags;
    verify_dex_bytes(bad, diags);
    CHECK_MSG(diags.has_errors() &&
                  diags.first_error().message.find("new-array") !=
                      std::string::npos,
              "须由校验项 140 报 new-array 类型不是数组类型");
  }
  // 负向 2：把类型索引改成类类型 `Ljava/lang/Object;`，同样须抓住。
  int obj_idx = find_type_index(good, "Ljava/lang/Object;");
  CHECK_MSG(obj_idx >= 0, "类型表须含 Ljava/lang/Object;");
  if (obj_idx >= 0) {
    std::vector<uint8_t> bad = good;
    dextest::wr16(bad, off, static_cast<uint16_t>(obj_idx));
    refix(bad);
    CHECK_MSG(verify_fails(bad), "new-array 配类类型须被校验项 140 抓住");
  }
}

// 定位某类首个 direct/virtual 方法的 access_flags uleb 在文件中的
// 偏移，无则 0。D-INT-95 校验项 141 负向用例用。
static size_t find_method_access_off(const std::vector<uint8_t>& b,
                                     bool want_direct) {
  if (b.size() < 112) return 0;
  uint32_t class_defs_size = dextest::rd32(b, 96);
  uint32_t class_defs_off = dextest::rd32(b, 100);
  for (uint32_t ci = 0; ci < class_defs_size; ++ci) {
    size_t base = class_defs_off + ci * 32;
    size_t pos = dextest::rd32(b, base + 24);
    if (pos == 0) continue;
    uint64_t nsf = 0, nif = 0, ndm = 0, nvm = 0;
    if (!dextest::read_uleb(b, pos, nsf) ||
        !dextest::read_uleb(b, pos, nif) ||
        !dextest::read_uleb(b, pos, ndm) ||
        !dextest::read_uleb(b, pos, nvm))
      return 0;
    auto skip_fields = [&](uint64_t count) {
      for (uint64_t j = 0; j < count; ++j) {
        uint64_t d = 0, a = 0;
        dextest::read_uleb(b, pos, d);
        dextest::read_uleb(b, pos, a);
      }
    };
    skip_fields(nsf);
    skip_fields(nif);
    auto skip_methods = [&](uint64_t count) {
      for (uint64_t j = 0; j < count; ++j) {
        uint64_t d = 0, a = 0, c = 0;
        dextest::read_uleb(b, pos, d);
        dextest::read_uleb(b, pos, a);
        dextest::read_uleb(b, pos, c);
      }
    };
    if (want_direct) {
      // direct 表首项常是 <init>（构造器，多字节 uleb），负向用例要
      // 的是首个静态方法，跳过构造器项与私有方法项（S4-SF：
      // drawDebugRibbon/drawDebugPanel 为私有方法，method_idx 排在
      // 首个静态 native 之前；私有方法本就在 direct 表里合法，
      // 去静态位是空操作，抓不住）。
      for (uint64_t j = 0; j < ndm; ++j) {
        uint64_t d = 0;
        dextest::read_uleb(b, pos, d);
        size_t aoff = pos;
        uint64_t a = 0;
        dextest::read_uleb(b, pos, a);
        uint64_t c = 0;
        dextest::read_uleb(b, pos, c);
        if ((a & 0x10000) == 0 && (a & 0x8) != 0) return aoff;
      }
      continue;  // 本类 direct 无静态方法，试下一类
    }
    skip_methods(ndm);
    if (nvm == 0) continue;
    uint64_t d = 0;
    dextest::read_uleb(b, pos, d);
    return pos;
  }
  return 0;
}

static void test_dint95_direct_virtual_classification() {
  // D-INT-95：校验项 141——direct 只含构造器/静态/私有方法，
  // virtual 不含这三类。
  // 正向：好 DEX 通过。
  std::vector<uint8_t> good = good_carrier_dex();
  CHECK(!good.empty());
  if (good.empty()) return;
  {
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(good, diags), "好 DEX 须通过");
  }
  // 负向 1：virtual 方法的 access 置私有位，须由 141 抓住。
  size_t voff = find_method_access_off(good, false);
  CHECK_MSG(voff != 0, "须定位到首个 virtual 方法的 access");
  if (voff != 0) {
    CHECK_MSG((good[voff] & 0x2) == 0 && (good[voff] & 0x8) == 0,
              "首个 virtual 方法须既非私有也非静态");
    std::vector<uint8_t> bad = good;
    bad[voff] = static_cast<uint8_t>(bad[voff] | 0x02);
    refix(bad);
    CHECK_MSG(verify_fails(bad), "virtual 表里的私有方法须被校验项 141 抓住");
    Diagnostics diags;
    verify_dex_bytes(bad, diags);
    CHECK_MSG(diags.has_errors() &&
                  diags.first_error().message.find("141") !=
                      std::string::npos,
              "须由校验项 141 报 direct/virtual 分类非法");
  }
  // 负向 2：direct 静态方法的 access 去掉静态位，须由 141 抓住。
  std::vector<uint8_t> sdex = new_array_dex();
  CHECK(!sdex.empty());
  if (!sdex.empty()) {
    size_t doff = find_method_access_off(sdex, true);
    CHECK_MSG(doff != 0, "须定位到首个 direct 方法的 access");
    if (doff != 0) {
      CHECK_MSG((sdex[doff] & 0x8) != 0, "首个 direct 方法须为静态");
      std::vector<uint8_t> bad = sdex;
      bad[doff] = static_cast<uint8_t>(bad[doff] & ~0x08);
      refix(bad);
      CHECK_MSG(verify_fails(bad),
                "direct 表里的非静态非私有方法须被校验项 141 抓住");
      Diagnostics diags;
      verify_dex_bytes(bad, diags);
      CHECK_MSG(diags.has_errors() &&
                    diags.first_error().message.find("141") !=
                        std::string::npos,
                "须由校验项 141 报 direct/virtual 分类非法");
    }
  }
  // 正向 2（发射器端到端）：Activity 载体 DEX 含私有实例方法
  // setupDebugSurface（S4-DBG：旧名 addDebugBadge），修后须落在
  // direct 表、通过独立校验。旧发射器
  // 把它放进 virtual 表，emit_dex 内的独立校验即报 141、返回空。
  {
    Diagnostics diags;
    IrModule ir;
    ir.module_name = "com.example.demo";
    ir.files = {"活动.t"};
    IrClass cls;
    cls.qualified_name = "活动";
    IrEventInfo info;
    info.name = "申请权限完毕";
    info.number = 1;
    info.handler_name = "活动.窗口.申请权限完毕";
    cls.events.push_back(info);
    IrFunction fn;
    fn.qualified_name = info.handler_name;
    fn.range = make_range(0, 42, 1);
    ir.functions.push_back(fn);
    ir.classes.push_back(cls);
    DexBackend backend(ir, nullptr, diags);
    backend.set_package("com.example.demo");
    backend.set_carrier_kind(CarrierKind::kActivity);
    backend.set_so_name("demo");
    DexFile dex = backend.emit_dex();
    CHECK_MSG(!diags.has_errors(), "Activity 载体 DEX 发射须无错");
    CHECK_MSG(!dex.bytes.empty(), "Activity 载体 DEX 须非空");
    if (!dex.bytes.empty()) {
      Diagnostics vdiags;
      CHECK_MSG(verify_dex_bytes(dex.bytes, vdiags),
                "Activity 载体 DEX（含 setupDebugSurface）须通过独立校验");
    }
  }
}

// Activity 载体 DEX（含生命周期 onCreate 覆写 → onCreate$td，
// debug 构建默认含 setupDebugSurface）。D-INT-96 校验项 142 用。
// 夹具照搬 tests/dex/test_carrier_templates.cpp 的 make_synth_ir
//（空体 onCreate 覆写 + 一个 Runnable 合成类）。
static std::vector<uint8_t> good_activity_synth_dex() {
  Diagnostics diags;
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
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags,
                                  false, CarrierKind::kActivity, "demo");
  if (diags.has_errors()) return {};
  return emit_dex_bytes(set, nullptr, diags, nullptr);
}

static void test_dint96_invoke_call_site_assertions() {
  // D-INT-96：校验项 142——调用点 opcode 须与目标访问标志一致：
  // invoke-virtual/super 不得调私有方法，invoke-direct 不得调虚方法。
  std::vector<uint8_t> good = good_activity_synth_dex();
  CHECK(!good.empty());
  if (good.empty()) return;
  // 正向：修后 DEX 通过；且 onCreate 包装体须是 18 码元——[8]
  // invoke-super、[11] invoke-virtual（onCreate$td，公开虚方法）、
  // [14] invoke-direct（setupDebugSurface，私有方法）、[17] return。
  {
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(good, diags), "修后 Activity 载体 DEX 须通过");
  }
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(good);
  const dextest::TestMethod* on_create = nullptr;
  for (const auto& m : methods) {
    if (m.name == "onCreate" &&
        m.class_desc.find("TieDirectActivity") != std::string::npos) {
      on_create = &m;
    }
  }
  CHECK_MSG(on_create != nullptr, "须定位到 TieDirectActivity.onCreate");
  if (on_create == nullptr) return;
  CHECK_MSG(on_create->code.size() == 18, "onCreate 包装体须为 18 码元");
  if (on_create->code.size() != 18) return;
  CHECK_MSG(on_create->code[8] == 0x206f, "onCreate[8] 须为 invoke-super");
  CHECK_MSG(on_create->code[11] == 0x206e,
            "onCreate[11] 须为 invoke-virtual（onCreate$td）");
  CHECK_MSG(on_create->code[14] == 0x1070,
            "onCreate[14] 须为 invoke-direct（setupDebugSurface，D-INT-96 修复）");
  CHECK_MSG(on_create->code[17] == 0x000e, "onCreate[17] 须为 return-void");
  auto put16 = [](std::vector<uint8_t>& b, size_t off, uint16_t v) {
    b[off] = static_cast<uint8_t>(v & 0xFF);
    b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
  };
  // 负向 1：把 setupDebugSurface 的 invoke-direct 改回 invoke-virtual
  //（D-INT-95 旧包的原样形态），须由 142 抓住。
  {
    std::vector<uint8_t> bad = good;
    put16(bad, on_create->code_off + 16 + 14 * 2, 0x106e);
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 142),
              "invoke-virtual 调私有方法 setupDebugSurface 须被校验项 142 抓住");
  }
  // 负向 2：把 onCreate$td 的 invoke-virtual 改成 invoke-direct
  //（虚方法不得用 invoke-direct），须由 142 抓住。
  {
    std::vector<uint8_t> bad = good;
    put16(bad, on_create->code_off + 16 + 11 * 2, 0x2070);
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 142),
              "invoke-direct 调虚方法 onCreate$td 须被校验项 142 抓住");
  }
  // 正向对照：只重算 checksum/signature，不改指令，仍须通过。
  {
    std::vector<uint8_t> same = good;
    refix(same);
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(same, diags), "只重算校验和的 DEX 须通过");
  }
}

static void test_dint98_reg_width_assertions() {
  // D-INT-98：校验项 143——寄存器宽窄类型：宽值（J/D）的低半部不
  // 得当作窄值（int/float/引用）用，反之亦然。旧包 addDebugBadge
  // 的字段初始化段：const-wide/16 v2, 0 置 v2-v3 为长整对后，多个
  // int 字段 iput 直接复用 v2，ART 认 v2 为 Low-half Constant 而
  // 拒载整个类（真机 VerifyError [0x388]）。S4-DBG：setupDebugSurface
  // 体内已无任何 const-wide 指令（D-INT-98 的 wide 加载模式不复
  // 存在），负向 1 改为正向断言；负向 2/3 仍锚在新 doFrame 上
  // （采样数学保留，const-wide/16 v4, 1000 与 nativeOnDebugFrame
  // 推送调用仍在）。
  std::vector<uint8_t> good = good_activity_synth_dex();
  CHECK(!good.empty());
  if (good.empty()) return;
  // 正向：修后 DEX 通过。
  {
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(good, diags), "修后 Activity 载体 DEX 须通过");
  }
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(good);
  const dextest::TestMethod* setup = nullptr;
  const dextest::TestMethod* frame = nullptr;
  for (const auto& m : methods) {
    if (m.name == "setupDebugSurface") setup = &m;
    if (m.name == "doFrame") frame = &m;
  }
  CHECK_MSG(setup != nullptr, "须定位到 TieDirectActivity.setupDebugSurface");
  CHECK_MSG(frame != nullptr, "须定位到 TieDirectActivity.doFrame");
  if (setup == nullptr || frame == nullptr) return;
  auto put16 = [](std::vector<uint8_t>& b, size_t off, uint16_t v) {
    b[off] = static_cast<uint8_t>(v & 0xFF);
    b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
  };
  // 正向 1（代负向 1）：setupDebugSurface 382 码元，沿指令边界走
  // 一遍，体内无任何 const-wide 族指令（0x16 const-wide/16、
  // 0x17 const-wide/32、0x18 const-wide、0x19 const-wide/high16）
  // ——D-INT-98 的 wide 加载后复用低半部模式在新体里无从发生。
  // 注意：须按指令边界走，不能逐码元扫低字节——类型/方法引用下标
  // （如 check-cast 的 0x16）与字面量低字节会撞上 0x16–0x19。
  // D-INT-115：192 → 165（状态栏读法删 27、translation 改 -4、
  // _sv 存字段 +4）；S4-SF：165 → 373（8 支 Paint 创建 + 字段存
  // 取、scaledDensity/窗口宽高存字段、native 接线删）；面板圆角
  // 卡片：373 → 382（LayoutParams 补 16dp margin：dp_px 5 +
  // 2 × iput 4）。
  CHECK_MSG(setup->code.size() == 382, "修后 setupDebugSurface 须为 382 码元");
  {
    auto insn_len = [](uint8_t op) -> size_t {
      if (op == 0x00 || (op >= 0x0a && op <= 0x0f)) return 1;
      if (op == 0x01 || op == 0x04 || op == 0x07) return 1;
      if (op == 0x02 || op == 0x05 || op == 0x08) return 2;
      if (op == 0x03 || op == 0x06 || op == 0x09) return 3;
      if (op == 0x10 || op == 0x12) return 1;
      if (op == 0x11 || op == 0x13 || op == 0x15 || op == 0x19 ||
          op == 0x1a || op == 0x1c || op == 0x1f || op == 0x20 ||
          op == 0x22 || op == 0x23)
        return 2;
      if (op == 0x14 || op == 0x16 || op == 0x17 || op == 0x1b ||
          op == 0x24 || op == 0x25 || op == 0x26 || op == 0x2a ||
          op == 0x2b || op == 0x2c)
        return 3;
      if (op == 0x18) return 5;
      if (op == 0x1d || op == 0x1e || op == 0x21 || op == 0x27 ||
          op == 0x28)
        return 1;
      if (op == 0x29 || (op >= 0x2d && op <= 0x3d)) return 2;
      if ((op >= 0x52 && op <= 0x6d)) return 2;
      if (op >= 0x6e && op <= 0x78) return 3;
      if ((op >= 0x7b && op <= 0x8f) || (op >= 0xa0 && op <= 0xaf))
        return 1;
      if ((op >= 0x90 && op <= 0x9f) || (op >= 0xb0 && op <= 0xcf) ||
          (op >= 0xd0 && op <= 0xe2))
        return 2;
      return 0;  // 未知 opcode
    };
    size_t i = 0;
    size_t wide_hits = 0;
    bool walk_ok = true;
    while (i < setup->code.size()) {
      uint8_t op = static_cast<uint8_t>(setup->code[i] & 0xFF);
      if (op >= 0x16 && op <= 0x19) ++wide_hits;
      size_t len = insn_len(op);
      if (len == 0 || i + len > setup->code.size()) {
        walk_ok = false;
        break;
      }
      i += len;
    }
    CHECK_MSG(walk_ok && i == setup->code.size(),
              "setupDebugSurface 指令边界须恰好走满 157 码元");
    CHECK_MSG(wide_hits == 0,
              "setupDebugSurface 体内须无 const-wide 族指令（D-INT-98 模式已除）");
  }
  // 负向 2（反向）：把 doFrame 里 const-wide/16 v4, 1000 改成
  // const/16 v4, 1000，其后的 cmp-long 读到窄值当宽值，须由 143 抓住。
  {
    size_t hit = 0;
    size_t hit_idx = 0;
    for (size_t i = 0; i + 1 < frame->code.size(); ++i) {
      if (frame->code[i] == 0x0416 && frame->code[i + 1] == 0x03e8) {
        ++hit;
        hit_idx = i;
      }
    }
    CHECK_MSG(hit == 1, "doFrame 里 const-wide/16 v4, 1000 须恰出现一次");
    if (hit == 1) {
      std::vector<uint8_t> bad = good;
      put16(bad, frame->code_off + 16 + hit_idx * 2, 0x0413);
      refix(bad);
      CHECK_MSG(verify_fails_item(bad, 143),
                "cmp-long 读窄值当宽值须被校验项 143 抓住");
    }
  }
  // 负向 3（invoke 实参）：把 doFrame 里 drawDebugPanel 调用的
  // fps 实参由 v4（int）改成 v0（该点线性扫描下是 wide 低半部，
  // uptimeMillis 的 move-result-wide 结果），须由 143 抓住。
  // S4-SF：nativeOnDebugFrame 推送调用已删，改为 DEX 侧直接画
  // drawDebugPanel；新 doFrame 唯一 3 参 invoke-direct 在 [72]
  // （0x3070），unit2 在 [74]：0x0547（{v7,v4,v5}，this=v7、
  // v4=fps、v5=frame_max_last）。
  {
    size_t hit = 0;
    size_t hit_idx = 0;
    for (size_t i = 0; i + 2 < frame->code.size(); ++i) {
      if ((frame->code[i] & 0xFF) == 0x70 &&
          ((frame->code[i] >> 8) & 0xFF) == 0x30) {
        ++hit;
        hit_idx = i;
      }
    }
    CHECK_MSG(hit == 1, "doFrame 里 3 参 invoke-direct 须恰出现一次");
    if (hit == 1) {
      CHECK_MSG(frame->code[hit_idx] == 0x3070,
                "drawDebugPanel 调用须在 [72]（0x3070）");
      CHECK_MSG(frame->code[hit_idx + 2] == 0x0547,
                "drawDebugPanel 实参须为 {v7,v4,v5}（0x0547）");
      std::vector<uint8_t> bad = good;
      put16(bad, frame->code_off + 16 + (hit_idx + 2) * 2, 0x0507);
      refix(bad);
      CHECK_MSG(verify_fails_item(bad, 143),
                "invoke 实参传 wide 低半部须被校验项 143 抓住");
    }
  }
  // 正向对照：只重算 checksum/signature，不改指令，仍须通过。
  {
    std::vector<uint8_t> same = good;
    refix(same);
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(same, diags), "只重算校验和的 DEX 须通过");
  }
}

static void test_dint101_undefined_object_register() {
  // D-INT-101，校验项 144——对象寄存器须已定义。C13 的 TTS 转发方法
  // 把 this 写死在 v2，而 registers 涨到 7 后 this 实际在 v5，v2
  // 未定义，ART 在首条 iget-wide 即拒载整类（真机 VerifyError [0x0]）。
  // 正向：修后 TTS 监听器 DEX 通过；负向：把 onInit 首条 iget-wide
  // 的对象寄存器由 v5 改回 v2（旧包形态），须由 144 抓住。
  Diagnostics diags;
  IrModule ir;
  ir.module_name = "com.example.demo";
  ir.files = {"活动.t"};
  ir.binding_refs = {"TextToSpeech"};
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  std::vector<uint8_t> good = emit_dex_bytes(set, nullptr, diags, nullptr);
  CHECK(!good.empty());
  if (good.empty()) return;
  // 正向：修后 DEX 通过。
  {
    Diagnostics d2;
    CHECK_MSG(verify_dex_bytes(good, d2), "修后 TTS 监听器 DEX 须通过");
  }
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(good);
  const dextest::TestMethod* on_init = nullptr;
  for (const auto& m : methods) {
    if (m.name == "onInit") on_init = &m;
  }
  CHECK_MSG(on_init != nullptr, "须定位到 TieDirectTtsInitListener.onInit");
  if (on_init == nullptr) return;
  // 修后 onInit：registers 7（ins 2，this=v5），首条 iget-wide v0, v5。
  CHECK_MSG(on_init->registers == 7, "修后 onInit 须为 registers 7");
  CHECK_MSG(!on_init->code.empty() && on_init->code[0] == 0x5053,
            "修后 onInit[0] 须为 iget-wide v0, v5（0x5053）");
  // 负向：把首条 iget-wide 的对象寄存器由 v5 改回 v2（D-INT-101 旧包
  // 形态：this 写死在 v2，v2 未定义），须由校验项 144 抓住。
  if (!on_init->code.empty() && on_init->code[0] == 0x5053) {
    std::vector<uint8_t> bad = good;
    auto put16 = [](std::vector<uint8_t>& b, size_t off, uint16_t v) {
      b[off] = static_cast<uint8_t>(v & 0xFF);
      b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    };
    put16(bad, on_init->code_off + 16, 0x2053);  // iget-wide v0, v2
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 144),
              "iget-wide 的对象寄存器改回未定义的 v2 须被校验项 144 抓住");
  }
}

static void test_dint116_merge_type_conflict() {
  // D-INT-116，校验项 145——寄存器合并类型推导。drawDebugPanel 标题
  // 段把 float（sum/12sp 缩字临时值）与标题 String 共用 v3：fit 路
  // 到 0109 合并点时 v3 是 float，截断路到 0109 时 v3 是 String，
  // 两路合并成 Conflict，011d 的 drawText 要 String，ART 拒载整类
  // （真机 VerifyError [0xF8]，sf1 包启动即崩）。修法把 float 临
  // 时值改走 v4，v3 在到达 drawText 的全部路径上恒为 String。
  // 正向：修后载体 DEX 通过；负向：把标题段 6 处 v4 改回 v3（sf1
  // 旧包形态），须由 145 抓住。
  std::vector<uint8_t> good = good_carrier_dex();
  CHECK(!good.empty());
  if (good.empty()) return;
  // 正向：修后 DEX 通过。
  {
    Diagnostics d2;
    CHECK_MSG(verify_dex_bytes(good, d2), "修后载体 DEX 须通过");
  }
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(good);
  const dextest::TestMethod* panel = nullptr;
  for (const auto& m : methods) {
    if (m.name == "drawDebugPanel") panel = &m;
  }
  CHECK_MSG(panel != nullptr, "须定位到 drawDebugPanel");
  if (panel == nullptr) return;
  CHECK_MSG(panel->code.size() == 800, "修后 drawDebugPanel 须为 800 码元");
  // 标题段 6 处 v4 临时值（23x/21h 码元值；面板底改圆角卡片后
  // 全段 +37 码元，dexdump 实测）：
  //   00d2/00e9  add-float v4, v27, v6   (0x04a6, 0x061b) ×2
  //   00d4/00eb  add-float v4, v4, v9    (0x04a6, 0x0904) ×2
  //   00dc       const/high16 v4, 0x4140 (0x0415, 0x4140) ×1
  //   00de       mul-float v4, v4, v8    (0x04a8, 0x0804)，紧跟 00dc
  std::vector<size_t> sum1, sum2;
  size_t shrink_const = static_cast<size_t>(-1);
  for (size_t i = 0; i + 1 < panel->code.size(); ++i) {
    if (panel->code[i] == 0x04a6 && panel->code[i + 1] == 0x061b)
      sum1.push_back(i);
    if (panel->code[i] == 0x04a6 && panel->code[i + 1] == 0x0904)
      sum2.push_back(i);
    if (panel->code[i] == 0x0415 && panel->code[i + 1] == 0x4140)
      shrink_const = i;
  }
  CHECK_MSG(sum1.size() == 2, "标题段 add-float v4, v27, v6 须恰出现两次");
  CHECK_MSG(sum2.size() == 2, "标题段 add-float v4, v4, v9 须恰出现两次");
  CHECK_MSG(shrink_const != static_cast<size_t>(-1),
            "标题段 const/high16 v4, 12.0f 须恰出现一次");
  if (sum1.size() != 2 || sum2.size() != 2 ||
      shrink_const == static_cast<size_t>(-1))
    return;
  CHECK_MSG(panel->code[shrink_const + 2] == 0x04a8 &&
                panel->code[shrink_const + 3] == 0x0804,
            "缩字 mul-float v4, v4, v8 须紧跟 const/high16");
  // 负向：6 处 v4 改回 v3（sf1 旧包形态），须由校验项 145 抓住。
  {
    std::vector<uint8_t> bad = good;
    auto put16 = [](std::vector<uint8_t>& b, size_t off, uint16_t v) {
      b[off] = static_cast<uint8_t>(v & 0xFF);
      b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    };
    auto patch_at = [&](size_t idx, uint16_t u0, uint16_t u1) {
      put16(bad, panel->code_off + 16 + idx * 2, u0);
      put16(bad, panel->code_off + 16 + (idx + 1) * 2, u1);
    };
    for (size_t idx : sum1) patch_at(idx, 0x03a6, 0x061b);  // v4→v3
    for (size_t idx : sum2) patch_at(idx, 0x03a6, 0x0903);  // v4→v3
    patch_at(shrink_const, 0x0315, 0x4140);                 // v4→v3
    patch_at(shrink_const + 2, 0x03a8, 0x0803);             // v4→v3
    refix(bad);
    CHECK_MSG(verify_fails_item(bad, 145),
              "标题段 float 临时值改回 v3 须被校验项 145 抓住");
  }
  // 正向对照：只重算校验和的 DEX 须通过。
  {
    std::vector<uint8_t> same = good;
    refix(same);
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(same, diags), "只重算校验和的 DEX 须通过");
  }
}

static void test_dint117_invoke_int_float() {
  // D-INT-117，校验项 146——invoke 实参 int/float 类型。drawDebugPanel
  // 有 5 处 4 位位域静默截断（dint116 旧 DEX，800 码元，审计全文见
  // carrier-fix-b/dint117-audit-D-INT-117.md）：
  //   0x13b  FPS 卡 Integer.toString({30}) 被发成 v14（float）——真机
  //          首崩点；修法：单参 toString 改走 /range（首寄存器 16 位
  //          位域），与 35c 同为 3 码元。
  //   0x1ae/0x1be  FRAME 卡 valueOf({31}) 两次被发成 v15（float）——
  //          （四卡亦圆角后 +12 码元：FPS 卡底 +12；0x1a2/0x1b2 旧址）
  //          修法：单参 valueOf 改走 /range。目标 int v31 已由发射器
  //          源码定：doFrame 只传 (fps, frame_max_last)，FRAME 卡的
  //          值按设计即 1 秒窗口的 frame_max_last（doFrame 注释），
  //          值与 "Max %d ms" detail 回显；每帧间隔只存
  //          __td_dbg_frame_last 字段，不作参数传入，调用点签名不动。
  //   0x2ec/0x2f3  脚注 aput 下标读 float v24——修法：format_string
  //          （四卡亦圆角后 +48 码元：四卡底各 +12；0x2bc/0x2c3 旧址）
  //          的 idx_reg 由 24 改 8（v8=scaledDensity 在脚注处已死；
  //          const/4 目标寄存器是 4 位位域，24 被截断成 v8，且高位
  //          漏进字面量位域，0296 第一格索引实发 1、应为 0；idx_reg=8
  //          后 const/4 目标与字面量皆正）。const_int 在 reg≥16 时改
  //          走 const/16，属根因加固（本次无调用方触发，防后患）。
  // 五处修法皆等码元，panel 现为 800 码元（面板底改圆角卡片 +37，
  // 审计地址全段 +37；四卡亦圆角 +48：FPS 卡后 +12、四卡后 +48）。
  // 负对照：由修后 DEX 等码元重建 dint116 旧 DEX（5 处改回旧形态），
  // 首错须为 0x13b；再逐处恢复修法，首错须依次推进 0x1ae → 0x1be →
  // 0x2ec → 0x2f3 → 通过。另断言脚注第一格索引值为 0（值错误，非
  // 类型错，146 不判，须单独钉）。
  std::vector<uint8_t> good = good_carrier_dex();
  CHECK(!good.empty());
  if (good.empty()) return;
  // 正向：修后 DEX 通过。
  {
    Diagnostics d2;
    CHECK_MSG(verify_dex_bytes(good, d2), "修后载体 DEX 须通过");
  }
  std::vector<dextest::TestMethod> methods = dextest::parse_methods(good);
  const dextest::TestMethod* panel = nullptr;
  for (const auto& m : methods) {
    if (m.name == "drawDebugPanel") panel = &m;
  }
  CHECK_MSG(panel != nullptr, "须定位到 drawDebugPanel");
  if (panel == nullptr) return;
  CHECK_MSG(panel->code.size() == 800, "修后 drawDebugPanel 须为 800 码元");
  // 定位 5 处修法点（按码元值扫描，与具体偏移解耦）：
  //   toString：invoke-static/range（0x0177）首寄存器 v30，恰 1 处；
  //   valueOf：invoke-static/range（0x0177）首寄存器 v31，恰 2 处；
  //   脚注 aput：aput-object v6, v5, v8（0x064d, 0x0805），恰 2 处；
  //   脚注第一格 const：紧邻第一处 aput 之前，须为 const/4 v8, #int 0
  //   （0x0812）。
  std::vector<size_t> tostring, valueof, footer_aput;
  for (size_t i = 0; i + 2 < panel->code.size(); ++i) {
    if (panel->code[i] == 0x0177 && panel->code[i + 2] == 30)
      tostring.push_back(i);
    if (panel->code[i] == 0x0177 && panel->code[i + 2] == 31)
      valueof.push_back(i);
    if (panel->code[i] == 0x064d && panel->code[i + 1] == 0x0805)
      footer_aput.push_back(i);
  }
  CHECK_MSG(tostring.size() == 1, "toString /range {v30} 须恰出现一次");
  CHECK_MSG(valueof.size() == 2, "valueOf /range {v31} 须恰出现两次");
  CHECK_MSG(footer_aput.size() == 2, "脚注 aput-object 下标 v8 须恰出现两次");
  if (tostring.size() != 1 || valueof.size() != 2 ||
      footer_aput.size() != 2)
    return;
  // 脚注第一格索引值须为 0（0x0812 = const/4 v8, #int 0）。
  CHECK_MSG(panel->code[footer_aput[0] - 1] == 0x0812,
            "脚注第一格索引须为 const/4 v8, #int 0");
  auto put16 = [](std::vector<uint8_t>& b, size_t off, uint16_t v) {
    b[off] = static_cast<uint8_t>(v & 0xFF);
    b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
  };
  auto first_error_msg = [](const std::vector<uint8_t>& b) {
    Diagnostics d;
    verify_dex_bytes(b, d);
    if (!d.has_errors()) return std::string();
    return d.first_error().message;
  };
  // 旧 DEX 重建：把 5 处类型修法点 + 脚注第一格索引值改回 dint116
  // 旧形态（均等码元，panel 仍 800）。35c 旧形态按发射器 invoke_unit0/
  // invoke_unit2 打包：unit0=0x1071（A=1，G=0），unit2 低 16 位为参数
  // 寄存器（toString {v14}=0x001e，valueOf {v15}=0x001f——D 槽的 1
  // 为发射器残留，ART 只读前 A 个参数，不影响）。
  std::vector<uint8_t> old = good;
  put16(old, panel->code_off + 16 + tostring[0] * 2, 0x1071);
  put16(old, panel->code_off + 16 + (tostring[0] + 2) * 2, 0x001e);
  put16(old, panel->code_off + 16 + valueof[0] * 2, 0x1071);
  put16(old, panel->code_off + 16 + (valueof[0] + 2) * 2, 0x001f);
  put16(old, panel->code_off + 16 + valueof[1] * 2, 0x1071);
  put16(old, panel->code_off + 16 + (valueof[1] + 2) * 2, 0x001f);
  put16(old, panel->code_off + 16 + (footer_aput[0] - 1) * 2, 0x1812);
  put16(old, panel->code_off + 16 + (footer_aput[0] + 1) * 2, 0x1805);
  put16(old, panel->code_off + 16 + (footer_aput[1] + 1) * 2, 0x1805);
  refix(old);
  // 旧 DEX 首错须为 0x13b（真机首崩点）。
  CHECK_MSG(verify_fails_item(old, 146),
            "dint116 旧 DEX 须被校验项 146 抓住");
  {
    std::string msg = first_error_msg(old);
    CHECK_MSG(msg.find("drawDebugPanel@315") != std::string::npos,
              "旧 DEX 首错须正指 0x13b（315）");
    CHECK_MSG(msg.find("v14") != std::string::npos,
              "旧 DEX 首错须点名 v14");
  }
  // 逐处恢复修法，首错须依次推进（每步只恢复一处，其余仍为旧形态）。
  // 恢复 toString → 首错 0x1ae。
  {
    std::vector<uint8_t> s1 = old;
    put16(s1, panel->code_off + 16 + tostring[0] * 2, 0x0177);
    put16(s1, panel->code_off + 16 + (tostring[0] + 2) * 2, 30);
    refix(s1);
    CHECK_MSG(verify_fails_item(s1, 146),
              "只修 toString 后仍须被 146 抓住");
    std::string msg = first_error_msg(s1);
    CHECK_MSG(msg.find("drawDebugPanel@430") != std::string::npos,
              "只修 toString 后首错须正指 0x1ae（430）");
    CHECK_MSG(msg.find("v15") != std::string::npos,
              "只修 toString 后首错须点名 v15");
  }
  // 再恢复第一处 valueOf → 首错 0x1be。
  {
    std::vector<uint8_t> s2 = old;
    put16(s2, panel->code_off + 16 + tostring[0] * 2, 0x0177);
    put16(s2, panel->code_off + 16 + (tostring[0] + 2) * 2, 30);
    put16(s2, panel->code_off + 16 + valueof[0] * 2, 0x0177);
    put16(s2, panel->code_off + 16 + (valueof[0] + 2) * 2, 31);
    refix(s2);
    CHECK_MSG(verify_fails_item(s2, 146),
              "修 toString+第一处 valueOf 后仍须被 146 抓住");
    std::string msg = first_error_msg(s2);
    CHECK_MSG(msg.find("drawDebugPanel@446") != std::string::npos,
              "修两处后首错须正指 0x1be（446）");
    CHECK_MSG(msg.find("v15") != std::string::npos,
              "修两处后首错须点名 v15");
  }
  // 再恢复第二处 valueOf → 首错 0x2ec（第一处脚注 aput）。
  {
    std::vector<uint8_t> s3 = old;
    put16(s3, panel->code_off + 16 + tostring[0] * 2, 0x0177);
    put16(s3, panel->code_off + 16 + (tostring[0] + 2) * 2, 30);
    put16(s3, panel->code_off + 16 + valueof[0] * 2, 0x0177);
    put16(s3, panel->code_off + 16 + (valueof[0] + 2) * 2, 31);
    put16(s3, panel->code_off + 16 + valueof[1] * 2, 0x0177);
    put16(s3, panel->code_off + 16 + (valueof[1] + 2) * 2, 31);
    refix(s3);
    CHECK_MSG(verify_fails_item(s3, 146),
              "修 toString+两处 valueOf 后仍须被 146 抓住");
    std::string msg = first_error_msg(s3);
    CHECK_MSG(msg.find("drawDebugPanel@748") != std::string::npos,
              "修三处后首错须正指 0x2ec（748）");
    CHECK_MSG(msg.find("v24") != std::string::npos,
              "修三处后首错须点名 v24");
  }
  // 再恢复第一处脚注 aput → 首错 0x2f3（第二处脚注 aput）。
  {
    std::vector<uint8_t> s4 = old;
    put16(s4, panel->code_off + 16 + tostring[0] * 2, 0x0177);
    put16(s4, panel->code_off + 16 + (tostring[0] + 2) * 2, 30);
    put16(s4, panel->code_off + 16 + valueof[0] * 2, 0x0177);
    put16(s4, panel->code_off + 16 + (valueof[0] + 2) * 2, 31);
    put16(s4, panel->code_off + 16 + valueof[1] * 2, 0x0177);
    put16(s4, panel->code_off + 16 + (valueof[1] + 2) * 2, 31);
    put16(s4, panel->code_off + 16 + (footer_aput[0] + 1) * 2, 0x0805);
    refix(s4);
    CHECK_MSG(verify_fails_item(s4, 146),
              "修四处后仍须被 146 抓住");
    std::string msg = first_error_msg(s4);
    CHECK_MSG(msg.find("drawDebugPanel@755") != std::string::npos,
              "修四处后首错须正指 0x2f3（755）");
    CHECK_MSG(msg.find("v24") != std::string::npos,
              "修四处后首错须点名 v24");
  }
  // 正向对照：只重算校验和的 DEX 须通过。
  {
    std::vector<uint8_t> same = good;
    refix(same);
    Diagnostics diags;
    CHECK_MSG(verify_dex_bytes(same, diags), "只重算校验和的 DEX 须通过");
  }
}

int main() {
  test_good_dex_passes();
  test_move_from16_round_trip();  // 第 3 段 W11：0x02/0x05/0x08
  test_bad_magic();
  test_bad_checksum();
  test_truncated();
  test_return_opcode_trap();
  test_string_order_swapped();
  test_debug_info_corrupted();
  test_misaligned_sections();
  test_string_data_contiguity();
  test_debug_info_contiguity();
  test_class_data_contiguity();
  test_map_debug_info_type_code();
  test_annotations_directory_indices();
  test_map_list_count_decremented();
  test_invoke_arg_count_trap();
  test_dint61_outs_size_trap();  // D-INT-61：校验项 139。
  test_try_dex_passes();
  test_try_assertions();
  test_synth_dex_passes();
  test_synth_iput_assertions();
  test_field_opcode_type_assertions();  // D-INT-54：校验项 137/138。
  // 第 3 段 W5：校验项 132–135。
  test_annotation_item_assertions();
  test_synthetic_naming_assertions();
  test_debug_info_line_regression();
  test_interface_assertions();
  test_static_values_assertions();  // D-INT-50：校验项 136。
  test_dint92_new_array_type_assertions();  // D-INT-92：校验项 140。
  test_dint95_direct_virtual_classification();  // D-INT-95：校验项 141。
  test_dint96_invoke_call_site_assertions();  // D-INT-96：校验项 142。
  test_dint98_reg_width_assertions();  // D-INT-98：校验项 143。
  test_dint101_undefined_object_register();  // D-INT-101：校验项 144。
  test_dint116_merge_type_conflict();  // D-INT-116：校验项 145。
  test_dint117_invoke_int_float();  // D-INT-117：校验项 146。
  std::printf("dex_verify: %d/%d passed\n", g_checks - g_failures, g_checks);
  std::printf("TOTAL: %d passed, %d failed, 0 skipped\n",
              g_checks - g_failures, g_failures);
  return g_failures == 0 ? 0 : 1;
}
