// DEX R 类生成单测（第 3 段 W8，设计 §6.2）：合成资源池 →
// DexBackend::emit_dex() → 读回 class_defs / field_ids /
// static_values，核对 R 类形态、字段值、field_ids 计数、两次构建
// 逐字节一致、不打包依赖不生成 R 类。static_values 解码用本文件
// 的迷你读取器（与生产代码无关）。
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "backend-dex/dex_backend.h"
#include "backend-dex/dex_emit.h"
#include "backend-dex/dex_verify.h"
#include "binding/binding_table.h"
#include "binding/r_table.h"
#include "binding/resource_pool.h"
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

// --- 迷你 DEX 读取器：类描述符 + 静态字段初值 -------------------------
static uint32_t rd32(const std::vector<uint8_t>& b, size_t off) {
  return static_cast<uint32_t>(b[off]) |
         (static_cast<uint32_t>(b[off + 1]) << 8) |
         (static_cast<uint32_t>(b[off + 2]) << 16) |
         (static_cast<uint32_t>(b[off + 3]) << 24);
}
static bool read_uleb(const std::vector<uint8_t>& b, size_t& pos,
                      uint64_t& v) {
  v = 0;
  unsigned shift = 0;
  while (pos < b.size()) {
    uint8_t byte = b[pos++];
    v |= static_cast<uint64_t>(byte & 0x7F) << shift;
    if ((byte & 0x80) == 0) return true;
    shift += 7;
    if (shift >= 70) return false;
  }
  return false;
}

struct StaticValue {
  bool is_array = false;
  bool is_null = false;
  int32_t scalar = 0;
  std::vector<int32_t> array;
};

// 解码一个 encoded_value；返回 false 表示类型不在
// {VALUE_INT, VALUE_ARRAY, VALUE_NULL} 内。类型码按 AOSP
// dex-format 真实表：array=0x1c、null=0x1e；D-INT-50 的 0x0f/0x11
// 是幻影表（0x0f 不存在、0x11 是 double），D-INT-52 订正。
static bool read_encoded_value(const std::vector<uint8_t>& b, size_t& pos,
                               StaticValue* out) {
  if (pos >= b.size()) return false;
  uint8_t head = b[pos++];
  // DEX encoded_value 首字节：type 在低 5 位、arg 在高 3 位
  //（(arg << 5) | type；如 4 字节 VALUE_INT 首字节为 0x64）。
  uint8_t type = static_cast<uint8_t>(head & 0x1F);
  uint8_t arg = static_cast<uint8_t>(head >> 5);
  if (type == 0x04) {  // VALUE_INT
    uint32_t v = 0;
    for (uint8_t i = 0; i <= arg && pos < b.size(); ++i)
      v |= static_cast<uint32_t>(b[pos++]) << (8 * i);
    if (arg < 3 && (v & (1u << (8 * (arg + 1) - 1))) != 0)
      v |= static_cast<uint32_t>(~0u << (8 * (arg + 1)));
    out->is_array = false;
    out->scalar = static_cast<int32_t>(v);
    return true;
  }
  if (type == 0x1c) {  // VALUE_ARRAY
    uint64_t n = 0;
    if (!read_uleb(b, pos, n)) return false;
    out->is_array = true;
    for (uint64_t i = 0; i < n; ++i) {
      StaticValue elem;
      if (!read_encoded_value(b, pos, &elem) || elem.is_array) return false;
      out->array.push_back(elem.scalar);
    }
    return true;
  }
  if (type == 0x1e) {  // VALUE_NULL（数组型静态字段取 null，D-INT-52）
    out->is_array = false;
    out->is_null = true;
    out->scalar = 0;
    return true;
  }
  return false;
}

struct DexRClasses {
  std::vector<std::string> classes;  // 全部类描述符
  // 类描述符 → 字段名 → 静态初值。
  std::map<std::string, std::map<std::string, StaticValue>> static_fields;
  // 类描述符 → static_values 段偏移（0 表示无；D-INT-50 原始字节断言用）。
  std::map<std::string, uint32_t> static_values_off;
  uint32_t field_ids_size = 0;
  bool ok = false;
};

static DexRClasses read_r_classes(const std::vector<uint8_t>& b) {
  DexRClasses out;
  if (b.size() < 112) return out;
  uint32_t string_ids_off = rd32(b, 60);
  uint32_t type_ids_off = rd32(b, 68);
  uint32_t field_ids_size = rd32(b, 80);
  uint32_t field_ids_off = rd32(b, 84);
  uint32_t class_defs_size = rd32(b, 96);
  uint32_t class_defs_off = rd32(b, 100);
  out.field_ids_size = field_ids_size;
  auto str = [&](uint32_t idx) {
    uint32_t sdo = rd32(b, string_ids_off + idx * 4);
    size_t pos = sdo;
    uint64_t n = 0;
    read_uleb(b, pos, n);
    std::string s;
    while (pos < b.size() && b[pos] != 0)
      s.push_back(static_cast<char>(b[pos++]));
    return s;
  };
  auto type_desc = [&](uint32_t idx) {
    return str(rd32(b, type_ids_off + idx * 4));
  };
  auto field_name = [&](uint32_t field_idx) {
    size_t base = field_ids_off + field_idx * 8;
    return str(rd32(b, base + 4));
  };
  for (uint32_t ci = 0; ci < class_defs_size; ++ci) {
    size_t base = class_defs_off + ci * 32;
    std::string desc = type_desc(rd32(b, base));
    out.classes.push_back(desc);
    uint32_t class_data_off = rd32(b, base + 24);
    uint32_t static_values_off = rd32(b, base + 28);
    out.static_values_off[desc] = static_values_off;
    if (class_data_off == 0) continue;
    size_t pos = class_data_off;
    uint64_t nsf = 0, nif = 0, ndm = 0, nvm = 0;
    if (!read_uleb(b, pos, nsf) || !read_uleb(b, pos, nif) ||
        !read_uleb(b, pos, ndm) || !read_uleb(b, pos, nvm))
      return out;
    std::vector<uint32_t> static_field_idx;
    uint64_t prev = 0;
    for (uint64_t j = 0; j < nsf; ++j) {
      uint64_t diff = 0, acc = 0;
      if (!read_uleb(b, pos, diff) || !read_uleb(b, pos, acc)) return out;
      prev += diff;
      static_field_idx.push_back(static_cast<uint32_t>(prev));
    }
    if (static_values_off == 0) {
      if (!static_field_idx.empty()) return out;  // 有静态字段却无初值表
      continue;
    }
    size_t spos = static_values_off;
    uint64_t count = 0;
    if (!read_uleb(b, spos, count) || count != nsf) return out;
    for (uint64_t j = 0; j < count; ++j) {
      StaticValue v;
      if (!read_encoded_value(b, spos, &v)) return out;
      out.static_fields[desc][field_name(static_field_idx[j])] = v;
    }
  }
  out.ok = true;
  return out;
}

// --- 合成资源池（与 sema 套件同一夹具） -------------------------------
static std::shared_ptr<ResourcePool> make_pool(bool packaged = true) {
  auto pool = std::make_shared<ResourcePool>();
  AarResources lib;
  lib.aar_path = "test.aar";
  lib.package = "com.example.test";
  lib.packaged = packaged;
  Diagnostics d;
  const std::string rtxt =
      "int string app_name 0x0\n"
      "int string hello 0x0\n"
      "int layout main 0x0\n"
      "int[] styleable MyView { 0x0, 0x0 }\n"
      "int styleable MyView_title 0\n"
      "int styleable MyView_android_layout_width 1\n"
      "int attr title 0x0\n";
  std::vector<uint8_t> rbytes(rtxt.begin(), rtxt.end());
  if (!RTable::LoadFromBytes(rbytes, "test.aar", &lib.rtable, d))
    return nullptr;
  const std::string values =
      "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
      "<resources>\n"
      "    <string name=\"app_name\">Demo</string>\n"
      "    <string name=\"hello\">Hi</string>\n"
      "    <attr name=\"title\" format=\"string\" />\n"
      "    <declare-styleable name=\"MyView\">\n"
      "        <attr name=\"title\" />\n"
      "        <attr name=\"android:layout_width\" />\n"
      "    </declare-styleable>\n"
      "</resources>\n";
  lib.res_files.push_back(ResFileEntry{
      "values/values.xml",
      std::vector<uint8_t>(values.begin(), values.end())});
  const std::string layout = "<?xml version=\"1.0\"?><LinearLayout />\n";
  lib.res_files.push_back(ResFileEntry{
      "layout/main.xml",
      std::vector<uint8_t>(layout.begin(), layout.end())});
  Diagnostics bd;
  if (!pool->Build({lib}, bd)) return nullptr;
  return pool;
}

static DexFile emit_with_pool(const std::shared_ptr<ResourcePool>& pool,
                              Diagnostics& diags) {
  BindingTable bindings;
  if (pool) bindings.set_resource_pool(pool);
  IrModule ir;
  ir.module_name = "com.example.demo";
  DexBackend backend(ir, &bindings, diags);
  return backend.emit_dex();
}

int main() {
  // 1. 只有资源、无载体的程序也产 DEX；R 类形态齐全。W8 活动锚点
  //    修复：含 R 类的 DEX 须有 TieDirectActivity 作锚点（否则清单
  //    声明无法兑现，V-S7 MFT-341），故共 6 类（5 个 R 类 + 活动）。
  {
    Diagnostics diags;
    DexFile dex = emit_with_pool(make_pool(), diags);
    CHECK_MSG(!diags.has_errors(), "r-classes: emit reports no errors");
    CHECK_MSG(!dex.bytes.empty(), "r-classes: resource-only program emits a dex");
    DexRClasses rc = read_r_classes(dex.bytes);
    CHECK_MSG(rc.ok, "r-classes: static_values decode cleanly");
    CHECK(rc.classes.size() == 6);
    for (const char* want :
         {"Lcom/example/test/R;", "Lcom/example/test/R$string;",
          "Lcom/example/test/R$layout;", "Lcom/example/test/R$styleable;",
          "Lcom/example/test/R$attr;"}) {
      bool found = false;
      for (const auto& c : rc.classes)
        if (c == want) found = true;
      CHECK_MSG(found, want);
    }
    // 2. 字段值 = 最终 ID（仅标量 int 行消耗 type_id：string=1、
    //    layout=2、attr=3；styleable int 行是指索引、int[] 行无最
    //    终 ID，均不占 type_id；entry_index 按 R.txt 出现顺序）。
    auto get_field = [&](const std::string& cls, const std::string& name,
                         StaticValue* out) {
      auto it = rc.static_fields.find(cls);
      if (it == rc.static_fields.end()) return false;
      auto jt = it->second.find(name);
      if (jt == it->second.end()) return false;
      *out = jt->second;
      return true;
    };
    StaticValue v;
    CHECK(get_field("Lcom/example/test/R$string;", "app_name", &v) &&
          !v.is_array && v.scalar == 0x7f010000);
    CHECK(get_field("Lcom/example/test/R$string;", "hello", &v) &&
          !v.is_array && v.scalar == 0x7f010001);
    CHECK(get_field("Lcom/example/test/R$layout;", "main", &v) &&
          !v.is_array && v.scalar == 0x7f020000);
    CHECK(get_field("Lcom/example/test/R$attr;", "title", &v) &&
          !v.is_array && v.scalar == 0x7f030000);
    CHECK(get_field("Lcom/example/test/R$styleable;", "MyView_title", &v) &&
          !v.is_array && v.scalar == 0);
    CHECK(get_field("Lcom/example/test/R$styleable;",
                    "MyView_android_layout_width", &v) &&
          !v.is_array && v.scalar == 1);
    // D-INT-52：MyView 是 [I 数组型字段，ART 不接受数组作静态初值，
    // 发射器写 VALUE_NULL（0x1e），不再写数组字面量；D-INT-50 断言的
    // 数组 [0x7f030000, 0] 是按幻影表解析的错结论。
    CHECK(get_field("Lcom/example/test/R$styleable;", "MyView", &v) &&
          !v.is_array && v.is_null);
    // 2b. D-INT-52：数组型静态字段的首值标签字节本身须是 AOSP
    // VALUE_NULL（0x1e），不经解码器——D-INT-50 曾断言 0x0f（幻影表的
    // 数组码），与发射器共用同一张错表，主机全绿而 ART 拒载。
    // R$styleable 的 static_values 首值即 MyView（字段按名排序，MyView
    // 在首位；size=3 为 1 字节 uleb，首值标签在其后 1 字节）。
    {
      auto it = rc.static_values_off.find("Lcom/example/test/R$styleable;");
      CHECK_MSG(it != rc.static_values_off.end() && it->second != 0,
                "r-classes: styleable has static_values");
      if (it != rc.static_values_off.end() && it->second != 0) {
        CHECK_MSG(dex.bytes[it->second] == 3,
                  "r-classes: static_values size == 3");
        CHECK_MSG(dex.bytes[it->second + 1] == 0x1e,
                  "r-classes: array field tag byte is 0x1e null (D-INT-52)");
      }
    }
    // 3. R 类字段进 field_ids（7 个 R 字段 + 活动锚点的 mNativeHandle
    //    = 8，计入 §5.2 字段引用计数；活动锚点另有 8 个方法引用）。
    CHECK_MSG(rc.field_ids_size == 8, "r-classes: field_ids == 8");
    CHECK_MSG(dex.field_ref_count == 8, "r-classes: field_ref_count == 8");
    CHECK_MSG(dex.method_ref_count == 8, "r-classes: method_ref_count == 8");
    // 4. 两次构建逐字节一致（确定性）。
    Diagnostics diags2;
    DexFile dex2 = emit_with_pool(make_pool(), diags2);
    CHECK_MSG(dex2.bytes == dex.bytes, "r-classes: deterministic bytes");
  }
  // 5. 不打包依赖不生成 R 类 → 无载体类 → 无 DEX。
  {
    Diagnostics diags;
    DexFile dex = emit_with_pool(make_pool(false), diags);
    CHECK_MSG(!diags.has_errors(), "unpackaged: emit reports no errors");
    CHECK_MSG(dex.bytes.empty(), "unpackaged: no R classes, no dex");
  }
  // 6. 无资源池 → 无 R 类 → 无 DEX（问候程序行为不变）。
  {
    Diagnostics diags;
    DexFile dex = emit_with_pool(nullptr, diags);
    CHECK_MSG(!diags.has_errors(), "no-pool: emit reports no errors");
    CHECK_MSG(dex.bytes.empty(), "no-pool: no carriers, no dex");
  }

  std::printf("resources-dex: %d/%d passed\n", g_checks - g_failures,
              g_checks);
  // dex runner 只聚合 TOTAL: 行（见 run_tests.py），故另打一行汇总，
  // 否则这 24 个断言不计入 dex 总数。
  std::printf("TOTAL: %d passed, %d failed, 0 skipped\n",
              g_checks - g_failures, g_failures);
  return g_failures == 0 ? 0 : 1;
}
