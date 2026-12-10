// Resource pool unit tests (stage 3 W8, design §6.2): whitelist,
// R.txt + res/ correspondence (merged-pool rule), renumbering,
// conflict winner, styleable arrays, corpus对照 (43 AARs, 15,114
// R.txt rows). Direct ZIP reads only — no class parsing (BND-118 is
// a pre-existing stage-2 limitation, out of W8 scope).
// Usage: test_resources [fixture-dir]
//   fixture-dir defaults to the Tiecode public repo dependency dir.
//   Corpus absent -> SKIP (prints SKIP, exit 0); synthetic tests
//   always run.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "binding/r_table.h"
#include "binding/resource_pool.h"
#include "binding/zip_reader.h"

namespace fs = std::filesystem;
using namespace tiedirect;

static int g_checks = 0;
static int g_failures = 0;
static void Check(bool ok, const std::string& name) {
  ++g_checks;
  if (ok) {
    printf("PASS %s\n", name.c_str());
  } else {
    ++g_failures;
    printf("FAIL %s\n", name.c_str());
  }
}
static bool HasCode(const Diagnostics& d, const std::string& code) {
  for (const auto& item : d.items())
    if (item.code == code) return true;
  return false;
}
static std::vector<uint8_t> StrBytes(const std::string& s) {
  return std::vector<uint8_t>(s.begin(), s.end());
}
static RTable MakeRTable(const std::string& text, const std::string& src) {
  RTable t;
  Diagnostics d;
  if (!RTable::LoadFromBytes(StrBytes(text), src, &t, d)) {
    printf("  (RTable parse failed for %s: %s)\n", src.c_str(),
           d.items().empty() ? "?" : d.items()[0].message.c_str());
  }
  return t;
}
static AarResources MakeLib(const std::string& path,
                            const std::string& package,
                            const std::string& rtxt,
                            std::vector<ResFileEntry> res_files,
                            bool packaged = true) {
  AarResources lib;
  lib.aar_path = path;
  lib.package = package;
  lib.packaged = packaged;
  lib.rtable = MakeRTable(rtxt, path);
  lib.res_files = std::move(res_files);
  return lib;
}
static ResFileEntry ResFile(const std::string& path, const std::string& bytes) {
  return ResFileEntry{path, StrBytes(bytes)};
}

// 合成夹具 A：字符串 + 布局 + drawable 文件 + styleable 数组 +
// attr/id 声明齐全的最小一致库。
static AarResources FixtureLibA() {
  const std::string rtxt =
      "int string app_name 0x0\n"
      "int layout activity_main 0x0\n"
      "int drawable icon 0x0\n"
      "int color primary 0x0\n"
      "int attr title 0x0\n"
      "int id my_button 0x0\n"
      "int[] styleable MyView { 0x0, 0x0 }\n"
      "int styleable MyView_title 0\n"
      "int styleable MyView_android_layout_width 1\n";
  const std::string values =
      "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
      "<resources>\n"
      "    <string name=\"app_name\">Demo</string>\n"
      "    <color name=\"primary\">#FF0000</color>\n"
      "    <attr name=\"title\" format=\"string\" />\n"
      "    <item type=\"id\" name=\"my_button\" />\n"
      "    <declare-styleable name=\"MyView\">\n"
      "        <attr name=\"title\" />\n"
      "        <attr name=\"android:layout_width\" />\n"
      "    </declare-styleable>\n"
      "</resources>\n";
  const std::string layout =
      "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
      "<LinearLayout xmlns:android=\"http://schemas.android.com/apk/res/"
      "android\">\n"
      "    <TextView android:id=\"@+id/my_button\" />\n"
      "</LinearLayout>\n";
  return MakeLib("libA.aar", "com.example.liba", rtxt,
                 {ResFile("values/values.xml", values),
                  ResFile("layout/activity_main.xml", layout),
                  ResFile("drawable/icon.png", "\x89PNG....")});
}

static void TestWhitelist() {
  const char* k17[] = {"anim",    "animator", "attr",   "bool",
                       "color",   "dimen",    "drawable", "id",
                       "integer", "interpolator", "layout", "mipmap",
                       "plurals", "string",    "style", "styleable", "xml"};
  Check(kResourceTypeWhitelistCount == 17, "whitelist: 17 types");
  bool all = true;
  for (const char* t : k17) all = all && IsResourceType(t);
  Check(all, "whitelist: all 17 listed types accepted");
  // D-INT-129：mipmap 入白名单；raw/font 仍在外（已知缺口）。
  Check(IsResourceType("mipmap") && !IsResourceType("raw") &&
            !IsResourceType("font") && !IsResourceType("unknown") &&
            !IsResourceType(""),
        "whitelist: mipmap accepted, raw/font/unknown rejected");
}

static void TestSyntheticPositive() {
  AarResources lib = FixtureLibA();
  ResourcePool pool;
  Diagnostics d;
  Check(pool.Build({lib}, d) && !d.has_errors(),
        "synthetic: consistent lib builds clean");
  const FinalResource* s = pool.Find("string", "app_name");
  Check(s != nullptr && (s->final_id & 0xff000000u) == 0x7f000000u,
        "synthetic: app_name gets 0x7f-prefixed final id");
  // 同一类型内 entry_index 从 0 起、按 R.txt 出现顺序；string 只有
  // 一个标量，故 app_name 的 entry_index 为 0。
  Check(s != nullptr && (s->final_id & 0xffffu) == 0,
        "synthetic: first scalar of a type gets entry_index 0");
  const FinalResource* lay = pool.Find("layout", "activity_main");
  Check(lay != nullptr && lay->final_id != 0 &&
            lay->final_id != s->final_id,
        "synthetic: layout gets a distinct final id");
  // styleable int 行是索引（不变），int[] 行是成员 ID 数组。
  const FinalResource* idx = pool.Find("styleable", "MyView_title");
  Check(idx != nullptr && idx->is_styleable_index && idx->final_id == 0,
        "synthetic: styleable int row keeps its small index value");
  const FinalResource* arr = pool.Find("styleable", "MyView");
  Check(arr != nullptr && arr->is_array && arr->array_values.size() == 2,
        "synthetic: styleable int[] row keeps 2 members");
  const FinalResource* attr = pool.Find("attr", "title");
  Check(arr != nullptr && attr != nullptr &&
            arr->array_values[0] == attr->final_id,
        "synthetic: int[] member 0 resolves to the attr final id");
  Check(arr != nullptr && arr->array_values[1] == 0,
        "synthetic: android_ int[] member resolves to 0 (framework "
        "attr ids have no source; known gap)");
  // 每库 R 类字段：本库全部行，值取优胜者最终 ID。
  std::vector<FinalResource> syms = pool.LibrarySymbols(0);
  Check(syms.size() == 9, "synthetic: LibrarySymbols covers all 9 R.txt rows");
  // 打包清单：仅已打包库、按路径字典序。
  std::vector<ResFileEntry> packed = pool.PackagedResFiles();
  Check(packed.size() == 3 && packed[0].path == "drawable/icon.png" &&
            packed[1].path == "layout/activity_main.xml" &&
            packed[2].path == "values/values.xml",
        "synthetic: PackagedResFiles sorted by res/ path");
  // 包名兜底：空 package 建池后取 tiedirect.res.lib<N>。
  AarResources no_pkg = FixtureLibA();
  no_pkg.package = "";
  ResourcePool pool2;
  Diagnostics d2;
  Check(pool2.Build({no_pkg}, d2) && pool2.libraries()[0].package ==
                                          "tiedirect.res.lib0",
        "synthetic: empty package falls back to tiedirect.res.lib0");
}

static void TestSyntheticNegative() {
  // 正向缺失：R.txt 行无对应声明/条目。
  {
    AarResources lib = FixtureLibA();
    lib.rtable = MakeRTable(
        "int string app_name 0x0\nint string missing_name 0x0\n",
        "libF.aar");
    ResourcePool pool;
    Diagnostics d;
    Check(!pool.Build({lib}, d) && HasCode(d, "PKG-451"),
          "negative: R.txt row without a declaration -> PKG-451");
    Check(pool.ComputeMisses().forward.size() == 1,
          "negative: exactly one forward miss reported");
  }
  // 反向缺失：res/ 条目无对应 R.txt 行。
  {
    AarResources lib = FixtureLibA();
    lib.res_files.push_back(
        ResFile("layout/orphan.xml", "<?xml version=\"1.0\"?><View/>"));
    ResourcePool pool;
    Diagnostics d;
    Check(!pool.Build({lib}, d) && HasCode(d, "PKG-451"),
          "negative: res/ file without an R.txt row -> PKG-451");
    Check(pool.ComputeMisses().reverse.size() == 1,
          "negative: exactly one reverse miss reported");
  }
  // D-INT-129：mipmap 行进 1:1 检查（旧“白名单外跳过”已废）。
  // 行 + 文件齐全 → 通过；行无文件 → PKG-451 正向缺失；
  // 文件无行 → PKG-451 反向缺失。
  {
    AarResources lib = MakeLib(
        "libM.aar", "com.example.libm",
        "int mipmap ic_launcher 0x0\n",
        {ResFile("mipmap-hdpi/ic_launcher.png", "\x89PNG....")});
    ResourcePool pool;
    Diagnostics d;
    const FinalResource* f = nullptr;
    Check(pool.Build({lib}, d) && !d.has_errors() &&
              (f = pool.Find("mipmap", "ic_launcher")) != nullptr &&
              (f->final_id & 0xff000000u) == 0x7f000000u,
          "mipmap: row + file builds clean and gets a 0x7f final id");
  }
  {
    AarResources lib = MakeLib("libM.aar", "com.example.libm",
                               "int mipmap ic_launcher 0x0\n", {});
    ResourcePool pool;
    Diagnostics d;
    Check(!pool.Build({lib}, d) && HasCode(d, "PKG-451"),
          "mipmap: R.txt row without a res/ file -> PKG-451");
  }
  {
    AarResources lib = MakeLib(
        "libM.aar", "com.example.libm", "",
        {ResFile("mipmap-hdpi/ic_launcher.png", "\x89PNG....")});
    ResourcePool pool;
    Diagnostics d;
    Check(!pool.Build({lib}, d) && HasCode(d, "PKG-451"),
          "mipmap: res/ file without an R.txt row -> PKG-451");
  }
}

static void TestAppResources() {
  // D-INT-129：app 自有资源（图标）进池。无库时 (mipmap, ic_launcher)
  // 是唯一类型 → type_id 1、entry 0 → 0x7f010000。
  {
    ResourcePool pool;
    pool.AddAppResource("mipmap", "ic_launcher",
                        {ResFile("mipmap-mdpi/ic_launcher.png",
                                 "\x89PNG...."),
                         ResFile("mipmap-hdpi/ic_launcher.png",
                                 "\x89PNG...."),
                         ResFile("mipmap-xhdpi/ic_launcher.png",
                                 "\x89PNG...."),
                         ResFile("mipmap-xxhdpi/ic_launcher.png",
                                 "\x89PNG...."),
                         ResFile("mipmap-xxxhdpi/ic_launcher.png",
                                 "\x89PNG....")});
    Diagnostics d;
    const FinalResource* f = nullptr;
    Check(pool.Build({}, d) && !d.has_errors() &&
              (f = pool.Find("mipmap", "ic_launcher")) != nullptr &&
              f->final_id == 0x7f010000u && f->is_app,
          "app: icon gets 0x7f010000 with no libraries");
    std::vector<ResFileEntry> packed = pool.PackagedResFiles();
    Check(packed.size() == 5 &&
              packed[0].path == "mipmap-hdpi/ic_launcher.png" &&
              packed[1].path == "mipmap-mdpi/ic_launcher.png" &&
              packed[2].path == "mipmap-xhdpi/ic_launcher.png" &&
              packed[3].path == "mipmap-xxhdpi/ic_launcher.png" &&
              packed[4].path == "mipmap-xxxhdpi/ic_launcher.png",
          "app: PackagedResFiles carries the 5 icon files, sorted");
    Check(!pool.empty(), "app: pool with only app resources is not empty");
  }
  // app 优先：库也有同名 mipmap 行与文件时，app 胜出。
  {
    AarResources lib = MakeLib(
        "libM.aar", "com.example.libm",
        "int mipmap ic_launcher 0x0\n",
        {ResFile("mipmap-hdpi/ic_launcher.png", "LIBPNG")});
    ResourcePool pool;
    pool.AddAppResource(
        "mipmap", "ic_launcher",
        {ResFile("mipmap-hdpi/ic_launcher.png", "\x89PNG....")});
    Diagnostics d;
    const FinalResource* f = nullptr;
    Check(pool.Build({lib}, d) && !d.has_errors() &&
              (f = pool.Find("mipmap", "ic_launcher")) != nullptr &&
              f->is_app,
          "app: app icon wins over a library row with the same name");
    std::vector<ResFileEntry> packed = pool.PackagedResFiles();
    Check(packed.size() == 1 && packed[0].bytes.size() == 8 &&
              packed[0].bytes[0] == 0x89,
          "app: PackagedResFiles keeps the app file on a path clash");
  }
  // 同 (type, name) 后调覆盖先调（不并存）。
  {
    ResourcePool pool;
    pool.AddAppResource("mipmap", "ic_launcher",
                        {ResFile("mipmap-hdpi/ic_launcher.png", "OLD")});
    pool.AddAppResource("mipmap", "ic_launcher",
                        {ResFile("mipmap-hdpi/ic_launcher.png", "NEW")});
    Diagnostics d;
    Check(pool.Build({}, d) && pool.app_resources().size() == 1 &&
              pool.app_resources()[0].files.size() == 1 &&
              pool.app_resources()[0].files[0].bytes.size() == 3,
          "app: second AddAppResource replaces the first");
  }
  // 非白名单 app 类型跳过（与 R.txt 行同款口径），构建仍通过。
  {
    ResourcePool pool;
    pool.AddAppResource("raw", "data", {ResFile("raw/data.bin", "xx")});
    Diagnostics d;
    Check(pool.Build({}, d) && !d.has_errors() &&
              pool.Find("raw", "data") == nullptr,
          "app: non-whitelist app type is skipped, build still passes");
  }
  // FilesForResource：app 条目取回文件；库条目取胜出库中声明出
  // 该 (type, name) 的文件；不存在的条目返回空。
  {
    ResourcePool pool;
    pool.AddAppResource("mipmap", "ic_launcher",
                        {ResFile("mipmap-hdpi/ic_launcher.png", "PNG")});
    Diagnostics d;
    Check(pool.Build({}, d) &&
              pool.FilesForResource("mipmap", "ic_launcher").size() == 1 &&
              pool.FilesForResource("mipmap", "missing").empty() &&
              pool.FilesForResource("drawable", "ic_launcher").empty(),
          "app: FilesForResource returns app files, empty for missing");
  }
  {
    AarResources lib = MakeLib(
        "libM.aar", "com.example.libm",
        "int mipmap ic_launcher 0x0\n",
        {ResFile("mipmap-hdpi/ic_launcher.png", "LIB")});
    ResourcePool pool;
    Diagnostics d;
    Check(pool.Build({lib}, d) &&
              pool.FilesForResource("mipmap", "ic_launcher").size() == 1 &&
              pool.FilesForResource("mipmap", "ic_launcher")[0].bytes.size() ==
                  3,
          "app: FilesForResource returns the winning library file");
  }
}

static void TestSyntheticCrossRules() {
  // anim ↔ animator 交叉核对：anim 行 + animator 文件不算缺失。
  {
    AarResources lib;
    lib.aar_path = "libX.aar";
    lib.package = "com.example.libx";
    lib.rtable = MakeRTable("int anim fade_in 0x0\n", "libX.aar");
    lib.res_files = {ResFile("animator/fade_in.xml",
                             "<?xml version=\"1.0\"?><set/>")};
    ResourcePool pool;
    Diagnostics d;
    Check(pool.Build({lib}, d), "cross: anim row + animator file matches");
  }
  // .9.png 去后缀：drawable 行 + icon.9.png 文件不算缺失。
  {
    AarResources lib;
    lib.aar_path = "libN.aar";
    lib.package = "com.example.libn";
    lib.rtable = MakeRTable("int drawable icon 0x0\n", "libN.aar");
    lib.res_files = {ResFile("drawable/icon.9.png", "\x89PNG....")};
    ResourcePool pool;
    Diagnostics d;
    Check(pool.Build({lib}, d), "cross: drawable row + icon.9.png matches");
  }
  // style 名点→下划线归一化。
  {
    AarResources lib;
    lib.aar_path = "libS.aar";
    lib.package = "com.example.libs";
    lib.rtable = MakeRTable(
        "int style AlertDialog_AppCompat 0x0\n", "libS.aar");
    lib.res_files = {ResFile("values/values.xml",
                             "<?xml version=\"1.0\"?><resources><style "
                             "name=\"AlertDialog.AppCompat\" /></resources>")};
    ResourcePool pool;
    Diagnostics d;
    Check(pool.Build({lib}, d),
          "cross: style AlertDialog.AppCompat matches "
          "AlertDialog_AppCompat row");
  }
  // enum/flag 名：正向证据（int id 行可由 enum 名支撑），反向不要求。
  {
    AarResources lib;
    lib.aar_path = "libE.aar";
    lib.package = "com.example.libe";
    lib.rtable = MakeRTable(
        "int id always 0x0\nint attr showAsAction 0x0\nint attr other "
        "0x0\n",
        "libE.aar");
    lib.res_files = {ResFile(
        "values/values.xml",
        "<?xml version=\"1.0\"?><resources><attr name=\"showAsAction\">"
        "<enum name=\"always\" value=\"2\" /></attr>"
        "<attr name=\"other\"><flag name=\"lonely\" value=\"1\" /></attr>"
        "</resources>")};
    ResourcePool pool;
    Diagnostics d;
    Check(pool.Build({lib}, d),
          "cross: enum name justifies int id row; lonely enum needs no row");
  }
  // <id name> 声明：双向都认。
  {
    AarResources lib;
    lib.aar_path = "libI.aar";
    lib.package = "com.example.libi";
    lib.rtable = MakeRTable("int id my_id 0x0\n", "libI.aar");
    lib.res_files = {ResFile("values/values.xml",
                             "<?xml version=\"1.0\"?><resources><id "
                             "name=\"my_id\" /></resources>")};
    ResourcePool pool;
    Diagnostics d;
    Check(pool.Build({lib}, d), "cross: <id name> declaration matches id row");
  }
  // 冲突：依赖列表靠前者优先；后库的 R 类字段值取优胜者最终 ID。
  {
    AarResources a = FixtureLibA();
    AarResources b = FixtureLibA();
    b.aar_path = "libB.aar";
    b.package = "com.example.libb";
    ResourcePool pool;
    Diagnostics d;
    Check(pool.Build({a, b}, d), "conflict: duplicate symbols still build");
    const FinalResource* win = pool.Find("string", "app_name");
    Check(win != nullptr && win->winner_aar == "libA.aar",
          "conflict: earlier library wins");
    std::vector<FinalResource> syms_b = pool.LibrarySymbols(1);
    const FinalResource* b_name = nullptr;
    for (const auto& s : syms_b)
      if (s.type == "string" && s.name == "app_name") b_name = &s;
    Check(b_name != nullptr && win != nullptr &&
              b_name->final_id == win->final_id,
          "conflict: later library's R field takes the winner's final id");
  }
  // 不打包库：res/ 不进打包清单。
  {
    AarResources a = FixtureLibA();
    AarResources b = FixtureLibA();
    b.aar_path = "libB.aar";
    b.package = "com.example.libb";
    b.packaged = false;
    ResourcePool pool;
    Diagnostics d;
    Check(pool.Build({a, b}, d) && pool.PackagedResFiles().size() == 3,
          "unpackaged: res files of a packaged=false lib are excluded");
  }
}

static void TestExtractDeclarations() {
  // 二进制 AXML（魔数 03 00 08 00）只记文件型，不解析字符串池。
  {
    std::vector<uint8_t> axml = {0x03, 0x00, 0x08, 0x00, 0x00, 0x00};
    ResourceDeclarations d =
        ExtractResourceDeclarations("layout/main.xml", axml);
    Check(d.declared.size() == 1 && d.declared[0].first == "layout" &&
              d.declared[0].second == "main",
          "extract: binary AXML yields only the file-type entry");
  }
  // 非 XML 文件只记文件型。
  {
    ResourceDeclarations d =
        ExtractResourceDeclarations("drawable/icon.png", StrBytes("PNG"));
    Check(d.declared.size() == 1 && d.declared[0].first == "drawable",
          "extract: PNG yields only the file-type entry");
  }
  // 文本 XML 里的 @+id 与 enum 名。
  {
    const std::string xml =
        "<?xml version=\"1.0\"?><LinearLayout><TextView android:id=\"@+id/"
        "ok\" /><attr name=\"mode\"><enum name=\"fast\" value=\"1\" /></attr>"
        "</LinearLayout>";
    ResourceDeclarations d =
        ExtractResourceDeclarations("layout/x.xml", StrBytes(xml));
    Check(std::find(d.ids.begin(), d.ids.end(), "ok") != d.ids.end(),
          "extract: @+id found in layout XML");
    Check(std::find(d.enum_names.begin(), d.enum_names.end(), "fast") !=
              d.enum_names.end(),
          "extract: enum name kept separate from ids");
  }
}

static void TestCorpus(const std::string& fixture_dir) {
  std::vector<fs::path> aars;
  for (const auto& e : fs::recursive_directory_iterator(fixture_dir))
    if (e.path().extension() == ".aar") aars.push_back(e.path());
  std::sort(aars.begin(), aars.end());
  Check(aars.size() == 43, "corpus: 43 AARs in the fixture dir");
  if (aars.size() != 43) return;

  std::vector<AarResources> libs;
  size_t total_rows = 0;
  for (const auto& aar : aars) {
    std::vector<uint8_t> data;
    Diagnostics rd;
    if (!ZipReader::ReadFile(aar.string(), &data, rd)) {
      printf("  (cannot read %s)\n", aar.string().c_str());
      continue;
    }
    ZipReader zr;
    Diagnostics zd;
    if (!ZipReader::Open(data, aar.string(), &zr, zd)) {
      printf("  (cannot open %s)\n", aar.string().c_str());
      continue;
    }
    AarResources lib;
    lib.aar_path = aar.string();
    lib.package = "";  // 驱动层才提包名；建池兜底。
    std::vector<uint8_t> rtxt_bytes;
    Diagnostics ed;
    if (zr.Extract("R.txt", &rtxt_bytes, ed)) {
      Diagnostics pd;
      if (RTable::LoadFromBytes(rtxt_bytes, aar.string(), &lib.rtable, pd))
        total_rows += lib.rtable.entries.size();
    }
    if (zr.Find("AndroidManifest.xml")) {
      Diagnostics md;
      zr.Extract("AndroidManifest.xml", &lib.manifest_bytes, md);
    }
    for (const auto& entry : zr.entries()) {
      if (entry.name.rfind("res/", 0) != 0) continue;
      if (!entry.name.empty() && entry.name.back() == '/') continue;
      std::vector<uint8_t> bytes;
      Diagnostics xd;
      if (!zr.Extract(entry, &bytes, xd)) continue;
      lib.res_files.push_back(
          ResFileEntry{entry.name.substr(4), std::move(bytes)});
    }
    libs.push_back(std::move(lib));
  }
  Check(total_rows == 15114, "corpus: R.txt total rows == 15114");
  if (libs.size() != 43) return;

  ResourcePool pool;
  Diagnostics d;
  // 语料含版本 skew 缺失，Build（内含 1:1 检查）会报 PKG-451；此处
  // 只做 BuildTables + ComputeMisses 对照。
  Check(pool.BuildTables(libs, d) && !d.has_errors(),
        "corpus: BuildTables succeeds on all 43 AARs");
  Check(pool.finals().size() == 6397, "corpus: merged finals == 6397");
  ResourcePool::CorrespondenceMisses misses = pool.ComputeMisses();
  Check(misses.forward.size() == 98,
        "corpus: forward misses == 98 rows (version skew)");
  Check(misses.reverse.size() == 0, "corpus: reverse misses == 0");
  // 去重后的正向缺失须恰为已核实的 32 个 skew 对（定义 AAR 不在语料
  // 中，或框架资源）；出现新缺失即规则缺口。
  static const std::set<std::pair<std::string, std::string>> kSkew = {
      {"attr", "animate_relativeTo"},
      {"bool", "abc_allow_stacked_button_bar"},
      {"color", "abc_input_method_navigation_guard"},
      {"drawable", "abc_ic_star_black_16dp"},
      {"drawable", "abc_ic_star_black_36dp"},
      {"drawable", "abc_ic_star_black_48dp"},
      {"drawable", "abc_ic_star_half_black_16dp"},
      {"drawable", "abc_ic_star_half_black_36dp"},
      {"drawable", "abc_ic_star_half_black_48dp"},
      {"drawable", "abc_text_select_handle_left_mtrl_dark"},
      {"drawable", "abc_text_select_handle_left_mtrl_light"},
      {"drawable", "abc_text_select_handle_middle_mtrl_dark"},
      {"drawable", "abc_text_select_handle_middle_mtrl_light"},
      {"drawable", "abc_text_select_handle_right_mtrl_dark"},
      {"drawable", "abc_text_select_handle_right_mtrl_light"},
      {"drawable", "notification_template_icon_bg"},
      {"drawable", "notification_template_icon_low_bg"},
      {"string", "abc_font_family_body_1_material"},
      {"string", "abc_font_family_body_2_material"},
      {"string", "abc_font_family_button_material"},
      {"string", "abc_font_family_caption_material"},
      {"string", "abc_font_family_display_1_material"},
      {"string", "abc_font_family_display_2_material"},
      {"string", "abc_font_family_display_3_material"},
      {"string", "abc_font_family_display_4_material"},
      {"string", "abc_font_family_headline_material"},
      {"string", "abc_font_family_menu_material"},
      {"string", "abc_font_family_subhead_material"},
      {"string", "abc_font_family_title_material"},
      {"styleable", "Constraint_animate_relativeTo"},
      {"styleable", "ConstraintSet_animate_relativeTo"},
      {"styleable", "Motion_animate_relativeTo"},
  };
  std::set<std::pair<std::string, std::string>> distinct;
  for (const auto& m : misses.forward) {
    size_t paren = m.find("（");
    std::string head = (paren == std::string::npos) ? m : m.substr(0, paren);
    size_t sp = head.find(' ');
    if (sp == std::string::npos) continue;
    distinct.insert({head.substr(0, sp), head.substr(sp + 1)});
  }
  Check(distinct == kSkew,
        "corpus: distinct forward misses == the 32 known skew pairs");
  // 标量最终 ID 全不重复（4,390 个）。
  std::set<uint32_t> ids;
  for (const auto& f : pool.finals()) {
    if (f.is_array || f.is_styleable_index) continue;
    ids.insert(f.final_id);
  }
  Check(ids.size() == 4390, "corpus: 4390 distinct scalar final ids");
  // 每库摘要行数与建池包名兜底。
  Check(pool.summaries().size() == 43,
        "corpus: one LibraryResourceSummary per library");
  Check(pool.libraries()[0].package == "tiedirect.res.lib0",
        "corpus: empty package falls back to tiedirect.res.lib<N>");
}

int main(int argc, char** argv) {
  TestWhitelist();
  TestSyntheticPositive();
  TestSyntheticNegative();
  TestAppResources();
  TestSyntheticCrossRules();
  TestExtractDeclarations();

  std::string fixture_dir =
      argc > 1 ? argv[1]
               : "/home/hatch/workspace/tiecode-compiler-public/stdlibs/"
                 "安卓基本库/依赖库/androidx";
  if (!fs::is_directory(fixture_dir)) {
    printf("SKIP: resource corpus not found at %s\n", fixture_dir.c_str());
    printf("resources: %d/%d passed\n", g_checks - g_failures, g_checks);
    return 0;
  }
  TestCorpus(fixture_dir);

  printf("resources: %d/%d passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
