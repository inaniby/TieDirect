// multidex 分包 + DEX 类级增量缓存单测（第 3 段 W7，设计 §5）。
// 构造合成 CarrierSet（每类 N 个静态 ()V 方法 + M 个 int 字段），
// 覆盖：方法/字段超限分包、TD-D-118/119、--no-multidex、keep 文件
// 两路、缓存命中/失效/损坏、两次构建逐字节一致、>65,536 规模性能。
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include "backend-dex/dex_cache.h"
#include "backend-dex/dex_emit.h"
#include "backend-dex/dex_verify.h"
#include "backend-dex/multidex.h"

using namespace tiedirect;
namespace fs = std::filesystem;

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

static std::string pad_num(int n, int width) {
  std::string s = std::to_string(n);
  while (static_cast<int>(s.size()) < width) s = "0" + s;
  return s;
}

// 一类：methods 个静态 ()V 方法（return-void）+ fields 个 int 字段。
static CarrierClass make_class(const std::string& binary, int methods,
                               int fields,
                               const std::string& super_name =
                                   "java/lang/Object") {
  CarrierClass cls;
  cls.binary_name = binary;
  cls.super_name = super_name;
  for (int i = 0; i < fields; ++i) {
    CarrierField f;
    f.name = "f" + pad_num(i, 5);
    f.type = "I";
    f.access_flags = 0x1;
    cls.fields.push_back(f);
  }
  for (int i = 0; i < methods; ++i) {
    CarrierMethod m;
    m.name = "m" + pad_num(i, 5);
    m.descriptor = "()V";
    m.access_flags = 0x1 | 0x8;  // PUBLIC|STATIC
    m.code = {0x000e};
    m.registers_size = 0;
    m.ins_size = 0;
    m.outs_size = 0;
    m.debug_line = 0;
    cls.methods.push_back(m);
  }
  return cls;
}

// N 类 × 每类 M 方法（另 Activity 一类，用于主 dex 判定）。
static CarrierSet many_classes(int nclasses, int methods_per_class,
                               int fields_per_class = 0) {
  CarrierSet set;
  set.dex_version = 38;
  set.classes.push_back(
      make_class("com/example/demo/TieDirectActivity", 2, 1));
  for (int i = 0; i < nclasses; ++i)
    set.classes.push_back(make_class("com/example/demo/Cls" + pad_num(i, 4),
                                     methods_per_class, fields_per_class));
  return set;
}

static bool has_code(const Diagnostics& d, const std::string& code) {
  for (const Diagnostic& item : d.items())
    if (item.code == code) return true;
  return false;
}

static std::vector<std::string> dex_class_names(
    const std::vector<CarrierSet>& dexes) {
  std::vector<std::string> names;
  for (const auto& dex : dexes)
    for (const auto& cls : dex.classes) names.push_back(cls.binary_name);
  return names;
}

static void test_partition_method_overflow() {
  // 200 类 × 350 方法 ≈ 70,000 方法引用 → 分包 ≥2 dex。
  CarrierSet set = many_classes(200, 350);
  Diagnostics diags;
  MultidexOptions opts;
  DexPartition part = partition_carriers(set, opts, diags);
  CHECK(!diags.has_errors());
  CHECK(part.dexes.size() >= 2);
  for (const DexPartStats& st : part.stats) {
    CHECK(st.method_ref_count < 65536);
    CHECK(st.field_ref_count < 65536);
  }
  // 主 dex 含启动类。
  bool activity_in_main = false;
  for (const std::string& c : part.main_dex_classes)
    if (c == "com/example/demo/TieDirectActivity") activity_in_main = true;
  CHECK(activity_in_main);
  // 无类跨 dex 重复。
  std::vector<std::string> names = dex_class_names(part.dexes);
  std::set<std::string> uniq(names.begin(), names.end());
  CHECK(uniq.size() == names.size());
  CHECK(names.size() == set.classes.size());
  // 确定性：两次分包同一分配。
  Diagnostics diags2;
  DexPartition part2 = partition_carriers(set, opts, diags2);
  CHECK(!diags2.has_errors());
  CHECK(part2.dexes.size() == part.dexes.size());
  for (size_t i = 0; i < part.dexes.size(); ++i) {
    CHECK(part2.dexes[i].classes.size() == part.dexes[i].classes.size());
    for (size_t j = 0; j < part.dexes[i].classes.size(); ++j)
      CHECK(part2.dexes[i].classes[j].binary_name ==
            part.dexes[i].classes[j].binary_name);
  }
}

static void test_partition_field_overflow() {
  // 200 类 × 350 字段 ≈ 70,000 字段引用 → 分包。
  CarrierSet set = many_classes(200, 1, 350);
  Diagnostics diags;
  DexPartition part = partition_carriers(set, MultidexOptions{}, diags);
  CHECK(!diags.has_errors());
  CHECK(part.dexes.size() >= 2);
  for (const DexPartStats& st : part.stats)
    CHECK(st.field_ref_count < 65536);
}

static void test_partition_under_limit_single() {
  CarrierSet set = many_classes(10, 10);
  Diagnostics diags;
  DexPartition part = partition_carriers(set, MultidexOptions{}, diags);
  CHECK(!diags.has_errors());
  CHECK(part.dexes.size() == 1);
  CHECK(part.dexes[0].classes.size() == set.classes.size());
}

// 第 3 段 W11：分包边界（分包器用 kMultidexLimit - 1 = 65535 作单
// dex 保守上限，与发射器 65536 的硬上限不同——此处钉分包器的口径）。
// 恰 65535 个方法引用（Activity 2 + 一类 65533）→ 单 dex。
static void test_partition_exact_65535_single() {
  CarrierSet set = many_classes(1, 65533);
  Diagnostics diags;
  DexPartition part = partition_carriers(set, MultidexOptions{}, diags);
  CHECK(!diags.has_errors());
  CHECK(part.dexes.size() == 1);
  CHECK(part.stats.size() == 1);
  if (!part.stats.empty())
    CHECK(part.stats[0].method_ref_count == 65535);
}

// 恰 65536 个方法引用（Activity 2 + 一类 65534）→ 分 2 dex。
static void test_partition_exact_65536_splits() {
  CarrierSet set = many_classes(1, 65534);
  Diagnostics diags;
  DexPartition part = partition_carriers(set, MultidexOptions{}, diags);
  CHECK(!diags.has_errors());
  CHECK(part.dexes.size() == 2);
  for (const DexPartStats& st : part.stats)
    CHECK(st.method_ref_count <= 65535);
}

// 第 3 段 W11：字段侧分包边界（与方法侧对照；分包器对字段引用
// 同样用 kMultidexLimit - 1 = 65535 作单 dex 保守上限）。
// 恰 65535 个字段引用（Activity 1 + 一类 65534）→ 单 dex。
static void test_partition_field_exact_65535_single() {
  CarrierSet set = many_classes(1, 0, 65534);
  Diagnostics diags;
  DexPartition part = partition_carriers(set, MultidexOptions{}, diags);
  CHECK(!diags.has_errors());
  CHECK(part.dexes.size() == 1);
  CHECK(part.stats.size() == 1);
  if (!part.stats.empty())
    CHECK(part.stats[0].field_ref_count == 65535);
}

// 恰 65536 个字段引用（Activity 1 + 一类 65535）→ 分 2 dex。
static void test_partition_field_exact_65536_splits() {
  CarrierSet set = many_classes(1, 0, 65535);
  Diagnostics diags;
  DexPartition part = partition_carriers(set, MultidexOptions{}, diags);
  CHECK(!diags.has_errors());
  CHECK(part.dexes.size() == 2);
  for (const DexPartStats& st : part.stats)
    CHECK(st.field_ref_count <= 65535);
}

static void test_td_d_119_single_class() {
  CarrierSet set;
  set.dex_version = 38;
  set.classes.push_back(make_class("com/example/demo/Huge", 65600, 0));
  Diagnostics diags;
  DexPartition part = partition_carriers(set, MultidexOptions{}, diags);
  CHECK(part.dexes.empty());
  CHECK(has_code(diags, "TD-D-119"));
}

static void test_td_d_118_main_dex_overflow() {
  // Activity 40,000 方法 + Receiver 40,000 方法：各自 < 65,536，
  // 但强制集（两载体类）合计 > 65,535 → TD-D-118。
  CarrierSet set;
  set.dex_version = 38;
  set.classes.push_back(
      make_class("com/example/demo/TieDirectActivity", 40000, 0));
  set.classes.push_back(
      make_class("com/example/demo/TieDirectReceiver", 40000, 0));
  Diagnostics diags;
  DexPartition part = partition_carriers(set, MultidexOptions{}, diags);
  CHECK(part.dexes.empty());
  CHECK(has_code(diags, "TD-D-118"));
}

static void test_no_multidex_escape() {
  CarrierSet set = many_classes(200, 350);
  Diagnostics diags;
  MultidexOptions opts;
  opts.no_multidex = true;
  std::vector<DexEmitStats> stats;
  std::vector<std::vector<uint8_t>> files =
      emit_dex_files(set, nullptr, opts, nullptr, diags, &stats);
  CHECK(files.empty());
  CHECK(has_code(diags, "TD-D-102"));
}

static void test_keep_file_auto_and_user() {
  // 用户 keep：与 Activity 无引用的类仍强制进主 dex。
  CarrierSet set = many_classes(200, 350);
  set.classes.push_back(make_class("com/example/demo/KeepMe", 5, 0));
  std::string keep_path =
      (fs::temp_directory_path() / "tiedirect-keep-test.txt").string();
  {
    std::ofstream out(keep_path);
    out << "# 注释行\n\n-keep class com.example.demo.KeepMe\n";
  }
  Diagnostics diags;
  std::vector<std::string> keep;
  CHECK(parse_multidex_keep_file(keep_path, &keep, diags));
  CHECK(!diags.has_errors());
  CHECK(keep.size() == 1);
  CHECK(keep[0] == "com/example/demo/KeepMe");
  MultidexOptions opts;
  opts.keep_classes = keep;
  DexPartition part = partition_carriers(set, opts, diags);
  CHECK(!diags.has_errors());
  CHECK(part.dexes.size() >= 2);
  bool keep_in_main = false;
  for (const std::string& c : part.main_dex_classes)
    if (c == "com/example/demo/KeepMe") keep_in_main = true;
  CHECK(keep_in_main);
  fs::remove(keep_path);
  // 自动 keep：全部 TieDirect* 模板类进主 dex（Receiver 无引用亦然）。
  CarrierSet set2;
  set2.dex_version = 38;
  set2.classes.push_back(
      make_class("com/example/demo/TieDirectActivity", 2, 0));
  set2.classes.push_back(
      make_class("com/example/demo/TieDirectReceiver", 2, 0));
  for (int i = 0; i < 200; ++i)
    set2.classes.push_back(make_class("com/example/demo/Cls" + pad_num(i, 4),
                                      350, 0));
  Diagnostics d2;
  DexPartition part2 = partition_carriers(set2, MultidexOptions{}, d2);
  CHECK(!d2.has_errors());
  CHECK(part2.dexes.size() >= 2);
  std::set<std::string> main_set(part2.main_dex_classes.begin(),
                                 part2.main_dex_classes.end());
  CHECK(main_set.count("com/example/demo/TieDirectActivity") == 1);
  CHECK(main_set.count("com/example/demo/TieDirectReceiver") == 1);
}

static void test_keep_file_errors() {
  Diagnostics diags;
  std::vector<std::string> keep;
  CHECK(!parse_multidex_keep_file("/nonexistent-dir/keep.txt", &keep, diags));
  CHECK(has_code(diags, "CLI-303"));
  std::string bad_path =
      (fs::temp_directory_path() / "tiedirect-keep-bad.txt").string();
  {
    std::ofstream out(bad_path);
    out << "-keep class com.example.Foo\n-keepclass com.example.Bar\n";
  }
  Diagnostics d2;
  CHECK(!parse_multidex_keep_file(bad_path, &keep, d2));
  CHECK(has_code(d2, "CLI-303"));
  fs::remove(bad_path);
  // keep 的类不在类表中 → CLI-303。
  CarrierSet set = many_classes(5, 5);
  MultidexOptions opts;
  opts.keep_classes = {"com/example/demo/NoSuch"};
  Diagnostics d3;
  DexPartition part = partition_carriers(set, opts, d3);
  CHECK(part.dexes.empty());
  CHECK(has_code(d3, "CLI-303"));
}

static void test_emit_multidex_files() {
  CarrierSet set = many_classes(200, 350);
  Diagnostics diags;
  std::vector<DexEmitStats> stats;
  std::vector<std::vector<uint8_t>> files =
      emit_dex_files(set, nullptr, MultidexOptions{}, nullptr, diags, &stats);
  CHECK(!diags.has_errors());
  CHECK(files.size() >= 2);
  CHECK(stats.size() == files.size());
  for (size_t i = 0; i < files.size(); ++i) {
    CHECK(!files[i].empty());
    CHECK(std::memcmp(files[i].data(), "dex\n038\0", 8) == 0);
    CHECK(stats[i].method_ref_count < 65536);
    Diagnostics vdiags;
    CHECK_MSG(verify_dex_bytes(files[i], vdiags),
              "secondary dex must verify");
  }
  // 确定性：两次构建逐字节一致。
  Diagnostics diags2;
  std::vector<std::vector<uint8_t>> files2 =
      emit_dex_files(set, nullptr, MultidexOptions{}, nullptr, diags2, nullptr);
  CHECK(!diags2.has_errors());
  CHECK(files2.size() == files.size());
  for (size_t i = 0; i < files.size(); ++i) CHECK(files[i] == files2[i]);
  // 未超限仍单 dex。
  CarrierSet small = many_classes(10, 10);
  Diagnostics d3;
  std::vector<std::vector<uint8_t>> one =
      emit_dex_files(small, nullptr, MultidexOptions{}, nullptr, d3, nullptr);
  CHECK(!d3.has_errors());
  CHECK(one.size() == 1);
}

// D-INT-63：multidex 分包后码元引用须按子表重回填。调用点调一个
// (II)V 共享方法（与其它 ()V 方法描述符不同，错指即参数个数不符）；
// 未修时 invoke 持全表索引（70,001 截断为 uint16_t 得 4,465，指到
// 某 ()V 方法），发射器自验项 49 或独立校验项 118 报参数个数不符。
static void test_dint63_multidex_invoke_refs() {
  CarrierSet set = many_classes(200, 350);
  // 共享 helper：静态 help(II)V（定义进表，全集唯一 (II)V 方法）。
  CarrierClass helper;
  helper.binary_name = "com/example/demo/Helper";
  helper.super_name = "java/lang/Object";
  {
    CarrierMethod h;
    h.name = "help";
    h.descriptor = "(II)V";
    h.access_flags = 0x1 | 0x8;  // PUBLIC|STATIC
    h.code = {0x000e};
    h.registers_size = 2;
    h.ins_size = 2;
    h.outs_size = 0;
    h.debug_line = 0;
    helper.methods.push_back(h);
  }
  set.classes.push_back(helper);
  // 调用点：静态 callHelp()V。const/4 v0,#1；const/4 v1,#2；
  // invoke-static {v0,v1} Helper.help(II)V；return-void。
  CarrierClass caller;
  caller.binary_name = "com/example/demo/Caller";
  caller.super_name = "java/lang/Object";
  {
    CarrierMethod c;
    c.name = "callHelp";
    c.descriptor = "()V";
    c.access_flags = 0x1 | 0x8;  // PUBLIC|STATIC
    // 35c unit0：opcode 0x71 | (G=0 << 8) | (A=2 << 12) = 0x2071；
    // unit2：C=v0，D=v1 → 0x0010。方法索引在 code[3]，走 fixup。
    c.code = {0x1012, 0x2112, 0x2071, 0x0000, 0x0010, 0x000e};
    c.registers_size = 2;
    c.ins_size = 0;
    c.outs_size = 2;
    c.debug_line = 0;
    c.ref_fixups.push_back(DexRefFixup{DexRefFixup::Kind::Method, 3,
                                       "Lcom/example/demo/Helper;", "help",
                                       "(II)V", ""});
    caller.methods.push_back(c);
  }
  set.classes.push_back(caller);
  Diagnostics diags;
  std::vector<DexEmitStats> stats;
  std::vector<std::vector<uint8_t>> files =
      emit_dex_files(set, nullptr, MultidexOptions{}, nullptr, diags, &stats);
  CHECK(!diags.has_errors());
  CHECK(files.size() >= 2);
  CHECK(stats.size() == files.size());
  for (size_t i = 0; i < files.size(); ++i) {
    CHECK(!files[i].empty());
    CHECK(stats[i].method_ref_count < 65536);
    Diagnostics vdiags;
    CHECK_MSG(verify_dex_bytes(files[i], vdiags),
              "dex with invoke must verify (D-INT-63)");
  }
}

static void test_dex_cache() {
  std::string dir =
      (fs::temp_directory_path() / "tiedirect-dex-cache-test").string();
  fs::remove_all(dir);
  CarrierClass cls = make_class("com/example/demo/Cached", 3, 1);
  CarrierSet set;
  set.dex_version = 38;
  set.classes.push_back(cls);
  Diagnostics tmp;
  DexRefTables tables = build_ref_tables(set, tmp);
  CHECK(!tmp.has_errors());
  std::string fp = DexCache::tables_fingerprint(tables);
  DexCache cache(dir);
  Diagnostics diags;
  // 首查 miss，存入后再查 hit。
  CHECK(!cache.lookup(cls, fp, diags).has_value());
  CHECK(!diags.has_errors());
  cache.store(cls, fp);
  auto hit = cache.lookup(cls, fp, diags);
  CHECK(hit.has_value());
  CHECK(!diags.has_errors());
  CHECK(hit->size() == cls.methods.size());
  CHECK((*hit)[0] == cls.methods[0].code);
  CHECK(cache.stats().hits == 1);
  CHECK(cache.stats().total == 2);
  // 类内容变了 → miss（键不匹配即失效）。
  CarrierClass changed = cls;
  changed.methods[0].code = {0x000e, 0x000e};
  CHECK(!cache.lookup(changed, fp, diags).has_value());
  // 缓存损坏 → TD-D-116 警告 + miss（不报错）。
  std::string key = cache.key_for_class(cls, fp);
  std::string blob = (fs::path(dir) / (key + ".bin")).string();
  {
    std::ofstream out(blob, std::ios::binary | std::ios::trunc);
    out << "GARBAGE-NOT-A-CACHE-BLOB";
  }
  Diagnostics d2;
  CHECK(!cache.lookup(cls, fp, d2).has_value());
  CHECK(!d2.has_errors());
  CHECK(has_code(d2, "TD-D-116"));
  bool warned = false;
  for (const Diagnostic& item : d2.items())
    if (item.code == "TD-D-116" &&
        item.level == Diagnostic::Level::Warning)
      warned = true;
  CHECK(warned);
  fs::remove_all(dir);
}

static void test_cache_hit_reuse_in_emit() {
  // 缓存命中复用码元：两次 emit_dex_files（同一缓存目录）逐字节一致，
  // 且第二次命中数 > 0。
  std::string dir =
      (fs::temp_directory_path() / "tiedirect-dex-cache-emit").string();
  fs::remove_all(dir);
  CarrierSet set = many_classes(200, 350);
  DexCache cache1(dir);
  Diagnostics d1;
  std::vector<std::vector<uint8_t>> f1 =
      emit_dex_files(set, nullptr, MultidexOptions{}, &cache1, d1, nullptr);
  CHECK(!d1.has_errors());
  CHECK(!f1.empty());
  CHECK(cache1.stats().hits == 0);  // 首轮全 miss
  CHECK(cache1.stats().total > 0);
  DexCache cache2(dir);
  Diagnostics d2;
  std::vector<std::vector<uint8_t>> f2 =
      emit_dex_files(set, nullptr, MultidexOptions{}, &cache2, d2, nullptr);
  CHECK(!d2.has_errors());
  CHECK(cache2.stats().hits == cache2.stats().total);
  CHECK(cache2.stats().total > 0);
  CHECK(f1.size() == f2.size());
  for (size_t i = 0; i < f1.size(); ++i) CHECK(f1[i] == f2[i]);
  fs::remove_all(dir);
}

static void test_perf_large_ref_tables() {
  // W5 遗留性能缺口：65,536 规模建表 + 发射。旧实现建表约 35 秒、
  // 完整发射超 10 分钟；修后须在数秒内完成（断言放宽到 60 秒，
  // 只防回归，不钉机器速度）。打印实测耗时供报告用。
  CarrierSet set;
  set.dex_version = 38;
  set.classes.push_back(make_class("com/example/demo/Big", 65000, 0));
  auto t0 = std::chrono::steady_clock::now();
  Diagnostics diags;
  DexRefTables tables = build_ref_tables(set, diags);
  auto t1 = std::chrono::steady_clock::now();
  CHECK(!diags.has_errors());
  CHECK(tables.methods.size() == 65000);
  double build_ms =
      std::chrono::duration<double, std::milli>(t1 - t0).count();
  std::printf("[perf] build_ref_tables 65k refs: %.1f ms\n", build_ms);
  CHECK(build_ms < 60000.0);
  DexEmitStats stats;
  std::vector<uint8_t> bytes =
      emit_dex_bytes(set, nullptr, diags, &stats);
  auto t2 = std::chrono::steady_clock::now();
  CHECK(!diags.has_errors());
  CHECK(!bytes.empty());
  double emit_ms =
      std::chrono::duration<double, std::milli>(t2 - t1).count();
  std::printf("[perf] emit_dex_bytes 65k refs: %.1f ms (total %.1f ms)\n",
              emit_ms,
              std::chrono::duration<double, std::milli>(t2 - t0).count());
  CHECK(emit_ms < 60000.0);
}

int main() {
  test_partition_method_overflow();
  test_partition_field_overflow();
  test_partition_under_limit_single();
  test_partition_exact_65535_single();  // 第 3 段 W11
  test_partition_exact_65536_splits();  // 第 3 段 W11
  test_partition_field_exact_65535_single();  // 第 3 段 W11
  test_partition_field_exact_65536_splits();  // 第 3 段 W11
  test_td_d_119_single_class();
  test_td_d_118_main_dex_overflow();
  test_no_multidex_escape();
  test_keep_file_auto_and_user();
  test_keep_file_errors();
  test_emit_multidex_files();
  test_dint63_multidex_invoke_refs();  // D-INT-63
  test_dex_cache();
  test_cache_hit_reuse_in_emit();
  test_perf_large_ref_tables();
  std::printf("TOTAL: %d passed, %d failed, 0 skipped\n",
              g_checks - g_failures, g_failures);
  return g_failures == 0 ? 0 : 1;
}
