// 独立校验器单测：好 DEX 通过、坏 DEX（篡改 magic/checksum/return
// opcode/string 排序/debug_info/map_list/截断）一律报 TD-D-115。
// 其中 return-opcode 篡改用例是 D-INT-30 的负向对照：只改 opcode
// 字节并重算 checksum/signature，校验器仍须抓住。
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "backend-dex/carrier_templates.h"
#include "backend-dex/dex_emit.h"
#include "backend-dex/dex_verify.h"
#include "common/crypto.h"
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
  add("test/RetLong", "retLong", "()J", {0x0017, 0x0000, 0x0010}, 2);
  add("test/RetDouble", "retDouble", "()D", {0x0017, 0x0000, 0x0010}, 2);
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

int main() {
  test_good_dex_passes();
  test_bad_magic();
  test_bad_checksum();
  test_truncated();
  test_return_opcode_trap();
  test_string_order_swapped();
  test_debug_info_corrupted();
  test_map_list_count_decremented();
  std::printf("dex_verify: %d/%d passed\n", g_checks - g_failures, g_checks);
  std::printf("TOTAL: %d passed, %d failed, 0 skipped\n",
              g_checks - g_failures, g_failures);
  return g_failures == 0 ? 0 : 1;
}
