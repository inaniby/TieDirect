// Manifest route unit tests (C route): capability table, AXML
// round-trip, manifest generation (golden), fragment whitelist,
// constant substitution, checks C1-C9.
// Usage: test_manifest [--regen-golden]
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <fstream>
#include <string>
#include <vector>

#include "binding/binding_table.h"
#include "binding/resource_pool.h"
#include "manifest/axml.h"
#include "manifest/capabilities.h"
#include "manifest/manifest_check.h"
#include "manifest/manifest_decl.h"
#include "manifest/manifest_gen.h"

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
static bool ReadTextFile(const std::string& path, std::string* out) {
  std::ifstream f(path);
  if (!f) return false;
  *out = std::string(std::istreambuf_iterator<char>(f),
                     std::istreambuf_iterator<char>());
  return true;
}
static void WriteTextFile(const std::string& path, const std::string& text) {
  std::ofstream f(path);
  f << text;
}

// D-INT-21: decode the AXML string pool to find a string's pool index,
// and read the resource-map (0x0180) entry at that index.
// The map is indexed by pool index; framework IDs come from AOSP
// public.xml (name 0x01010003, hasCode 0x0101000c, configChanges
// 0x0101001f); non-attribute strings map to 0.
// D-INT-128 第 3 项：映射是短映射，只覆盖池首的属性名；
// TestResMapEntry 按 Android 语义，超出映射的池下标也返回 0。
// Pool encoding follows the flags (writer emits UTF-8, flags 0x100,
// since the icon-fix follow-up; old UTF-16 pools still decode):
// UTF-8 strings are [UTF-16 length][UTF-8 length] + bytes + NUL;
// UTF-16 strings are [u16 length] + units + NUL.
static uint16_t TestRd16(const std::vector<uint8_t>& b, size_t off) {
  return static_cast<uint16_t>(b[off] | (b[off + 1] << 8));
}
static uint32_t TestRd32(const std::vector<uint8_t>& b, size_t off) {
  return static_cast<uint32_t>(b[off]) | (static_cast<uint32_t>(b[off + 1]) << 8) |
         (static_cast<uint32_t>(b[off + 2]) << 16) |
         (static_cast<uint32_t>(b[off + 3]) << 24);
}
static bool TestUtf8Len(const std::vector<uint8_t>& b, size_t p,
                        uint32_t* len, size_t* adv) {
  if (p + 1 > b.size()) return false;
  uint8_t b0 = b[p];
  if ((b0 & 0x80) != 0) {
    if (p + 2 > b.size()) return false;
    *len = ((static_cast<uint32_t>(b0 & 0x7F) << 8) | b[p + 1]);
    *adv = 2;
  } else {
    *len = b0;
    *adv = 1;
  }
  return true;
}
static int TestPoolIndex(const std::vector<uint8_t>& b,
                         const std::string& want) {
  if (b.size() < 36 || TestRd16(b, 8) != 0x0001) return -1;
  uint32_t count = TestRd32(b, 16);
  uint32_t flags = TestRd32(b, 24);
  uint32_t strings_start = TestRd32(b, 28);
  bool utf8 = (flags & 0x100) != 0;
  for (uint32_t i = 0; i < count; ++i) {
    uint32_t off = TestRd32(b, 36 + 4 * i);
    size_t p = 8 + strings_start + off;
    if (p + 2 > b.size()) return -1;
    std::string s;
    if (utf8) {
      uint32_t u8len = 0;
      size_t adv = 0;
      // First length (UTF-16 length) is consumed, not used.
      if (!TestUtf8Len(b, p, &u8len, &adv)) return -1;
      p += adv;
      if (!TestUtf8Len(b, p, &u8len, &adv)) return -1;
      p += adv;
      if (p + u8len + 1 > b.size()) return -1;
      s.assign(reinterpret_cast<const char*>(b.data() + p), u8len);
    } else {
      uint32_t len = TestRd16(b, p);
      size_t hdr = 2;
      if ((len & 0x8000) != 0) {
        len = ((len & 0x7FFF) << 16) | TestRd16(b, p + 2);
        hdr = 4;
      }
      for (uint32_t k = 0; k < len; ++k) {
        uint16_t u = TestRd16(b, p + hdr + 2 * k);
        if (u < 0x80) {
          s += static_cast<char>(u);
        } else if (u < 0x800) {
          s += static_cast<char>(0xC0 | (u >> 6));
          s += static_cast<char>(0x80 | (u & 0x3F));
        } else {
          s += static_cast<char>(0xE0 | (u >> 12));
          s += static_cast<char>(0x80 | ((u >> 6) & 0x3F));
          s += static_cast<char>(0x80 | (u & 0x3F));
        }
      }
    }
    if (s == want) return static_cast<int>(i);
  }
  return -1;
}
static bool TestResMapEntry(const std::vector<uint8_t>& b, int idx,
                            uint32_t* entry) {
  size_t pos = 8;
  while (pos + 8 <= b.size()) {
    uint16_t type = TestRd16(b, pos);
    uint16_t hdr = TestRd16(b, pos + 2);
    uint32_t sz = TestRd32(b, pos + 4);
    if (sz < 8 || pos + sz > b.size()) return false;
    if (type == 0x0180) {
      uint32_t n = (sz - hdr) / 4;
      // D-INT-128 第 3 项：短映射只覆盖属性名；Android 的
      // ResXMLTree::getResourceID 对超出映射的池下标返回 0，
      // 故非属性串的映射值就是 0（不再有全长映射里的显式 0 条目）。
      if (idx < 0) return false;
      if (static_cast<uint32_t>(idx) >= n) {
        *entry = 0;
        return true;
      }
      *entry = TestRd32(b, pos + hdr + 4 * idx);
      return true;
    }
    pos += sz;
  }
  return false;
}

// D-INT-128 第 3 项：0x0180 资源映射的条目数（短映射只覆盖属性名）。
static int TestResMapCount(const std::vector<uint8_t>& b) {
  size_t pos = 8;
  while (pos + 8 <= b.size()) {
    uint16_t type = TestRd16(b, pos);
    uint16_t hdr = TestRd16(b, pos + 2);
    uint32_t sz = TestRd32(b, pos + 4);
    if (sz < 8 || pos + sz > b.size()) return -1;
    if (type == 0x0180) return static_cast<int>((sz - hdr) / 4);
    pos += sz;
  }
  return -1;
}

// Recursive tree dump for the golden comparison.
static void DumpTree(const AxmlElement& e, int depth, std::string* out) {
  for (int i = 0; i < depth; ++i) *out += "  ";
  *out += e.name;
  for (const auto& a : e.attrs) {
    *out += " ";
    if (!a.ns_uri.empty()) *out += "android:";
    *out += a.name + "=" + a.value;
    // D-INT-121: 引用属性附 ref id（golden 须分清字符串与引用；
    // 只印规范串时二者无差别——theme 早已是引用，golden 里仍只见串）。
    if (a.kind == AxmlAttribute::Kind::Reference) {
      char buf[20];
      snprintf(buf, sizeof(buf), "[ref:0x%08x]",
               static_cast<uint32_t>(a.ref_value));
      *out += buf;
    }
  }
  *out += "\n";
  for (const auto& c : e.children) DumpTree(c, depth + 1, out);
}

// D-INT-121: 图标池（三个测试图标）。插入顺序定 ID：
// ic_launcher=0x7f010000、lib_icon=0x7f010001、custom=0x7f010002。
static std::shared_ptr<ResourcePool> MakeIconPool() {
  auto pool = std::make_shared<ResourcePool>();
  auto one = [](const std::string& path) {
    return ResFileEntry{path, std::vector<uint8_t>{0x89}};
  };
  pool->AddAppResource("mipmap", "ic_launcher",
                       {one("res/mipmap-hdpi/ic_launcher.png")});
  pool->AddAppResource("mipmap", "lib_icon",
                       {one("res/mipmap-hdpi/lib_icon.png")});
  pool->AddAppResource("mipmap", "custom",
                       {one("res/mipmap-hdpi/custom.png")});
  Diagnostics d;
  if (!pool->Build({}, d)) {
    printf("FATAL icon pool build failed\n");
    std::exit(2);
  }
  return pool;
}

// D-INT-121: 带图标池的绑定表（清单生成须解析 icon 引用；
// manifest_gen 只调 Find，不解析 PNG，故 1 字节 dummy 文件足够）。
static const BindingTable& IconBindings() {
  static BindingTable t = [] {
    BindingTable b;
    b.set_resource_pool(MakeIconPool());
    return b;
  }();
  return t;
}

static ManifestDecl BasicDecl() {
  ManifestDecl decl;
  decl.package_name = "com.example.test";
  decl.label = "测试";
  decl.min_sdk = 26;
  decl.target_sdk = 35;
  decl.capabilities = {"notify"};
  decl.permissions = {"android.permission.INTERNET"};
  return decl;
}

int main(int argc, char** argv) {
  bool regen = argc > 1 && std::string(argv[1]) == "--regen-golden";
  fs::path self_dir = fs::path(__FILE__).parent_path();
  fs::path expected_dir = self_dir / "expected";

  // 1. Capability table: the four seeded rows.
  {
    Diagnostics d;
    std::vector<CapabilityEntry> table;
    Check(load_capabilities(&table, d), "caps: load embedded table");
    Check(table.size() >= 4, "caps: at least 4 rows");
    const CapabilityEntry* notify = find_capability(table, "notify");
    Check(notify != nullptr &&
              std::find(notify->permissions.begin(),
                        notify->permissions.end(),
                        "android.permission.POST_NOTIFICATIONS") !=
                  notify->permissions.end(),
          "caps: notify -> POST_NOTIFICATIONS");
    const CapabilityEntry* wifi = find_capability(table, "wifi-scan");
    Check(wifi != nullptr && wifi->permissions.size() == 3,
          "caps: wifi-scan has 3 permissions");
    const CapabilityEntry* tts = find_capability(table, "tts");
    Check(tts != nullptr && !tts->queries.empty() &&
              tts->queries[0].action == "android.intent.action.TTS_SERVICE",
          "caps: tts -> TTS_SERVICE query");
    const CapabilityEntry* webview = find_capability(table, "webview");
    Check(webview != nullptr &&
              std::find(webview->permissions.begin(),
                        webview->permissions.end(),
                        "android.permission.INTERNET") !=
                  webview->permissions.end(),
          "caps: webview -> INTERNET");
    Check(find_capability(table, "no-such-cap") == nullptr,
          "caps: unknown capability not found");
    // D-INT-72: 中文能力名 -> .def 英文键（@附加能力 写中文名）。
    const CapabilityEntry* tts_zh = find_capability(table, "语音合成");
    Check(tts_zh != nullptr && tts_zh == tts,
          "caps: 语音合成 -> tts (D-INT-72)");
    const CapabilityEntry* notify_zh = find_capability(table, "通知");
    Check(notify_zh != nullptr && notify_zh == notify,
          "caps: 通知 -> notify (D-INT-72)");
    const CapabilityEntry* wifi_zh = find_capability(table, "无线网络");
    Check(wifi_zh != nullptr && wifi_zh == wifi,
          "caps: 无线网络 -> wifi-scan (D-INT-72)");
    Check(capability_def_key("语音合成") == "tts" &&
              capability_def_key("通知") == "notify" &&
              capability_def_key("tts") == "tts",
          "caps: capability_def_key mapping (D-INT-72)");
    Diagnostics d2;
    std::vector<CapabilityEntry> bad_table;
    Check(!parse_capabilities_text("this is not a row\n", &bad_table, d2) &&
              HasCode(d2, "CLI-000"),
          "caps: malformed row -> CLI-000");
  }

  // 2. AXML write -> read round-trip.
  {
    AxmlElement root;
    root.name = "manifest";
    root.attrs.push_back(AxmlAttribute::String("", "package", "com.x.y"));
    AxmlElement app;
    app.name = "application";
    app.attrs.push_back(AxmlAttribute::Boolean(kAndroidNamespace, "hasCode",
                                               false));
    AxmlElement act;
    act.name = "activity";
    act.attrs.push_back(AxmlAttribute::String(
        kAndroidNamespace, "name", "android.app.NativeActivity"));
    act.attrs.push_back(
        AxmlAttribute::Int(kAndroidNamespace, "configChanges", 0));
    app.children.push_back(act);
    root.children.push_back(app);
    Diagnostics d;
    std::vector<uint8_t> bytes;
    Check(write_axml(root, &bytes, d), "axml: write tree");
    AxmlElement back;
    Diagnostics d2;
    Check(read_axml(bytes, &back, d2), "axml: read back");
    Check(back.name == "manifest" &&
              back.attr_value("", "package") == "com.x.y",
          "axml: root + package round-trip");
    Check(back.children.size() == 1 &&
              back.children[0].children.size() == 1 &&
              back.children[0].children[0].attr_value(
                  kAndroidNamespace, "name") == "android.app.NativeActivity",
          "axml: nested activity round-trip");
    Check(back.children[0].attr_value(kAndroidNamespace, "hasCode") ==
              "false",
          "axml: boolean attribute round-trip");
    // D-INT-21: resource map entries, indexed by string-pool index.
    uint32_t entry = 0xFFFFFFFFu;
    Check(TestPoolIndex(bytes, "name") >= 0 &&
              TestResMapEntry(bytes, TestPoolIndex(bytes, "name"),
                              &entry) &&
              entry == 0x01010003,
          "axml: resource map gives name -> 0x01010003");
    Check(TestResMapEntry(bytes, TestPoolIndex(bytes, "hasCode"),
                          &entry) &&
              entry == 0x0101000c,
          "axml: resource map gives hasCode -> 0x0101000c");
    Check(TestResMapEntry(bytes, TestPoolIndex(bytes, "configChanges"),
                          &entry) &&
              entry == 0x0101001f,
          "axml: resource map gives configChanges -> 0x0101001f");
    Check(TestResMapEntry(bytes, TestPoolIndex(bytes, "com.x.y"),
                          &entry) &&
              entry == 0,
          "axml: resource map gives non-attribute string -> 0");
  }

  // 2b. 清单串池改 UTF-8（图标修法后续）：写 UTF-8 池 → 读回，串逐一
  // 比对，含中文 label 与全部属性串；池 flags 须为 0x100。
  {
    AxmlElement root;
    root.name = "manifest";
    root.attrs.push_back(AxmlAttribute::String("", "package", "com.example.webviewdemo"));
    root.attrs.push_back(AxmlAttribute::String(kAndroidNamespace, "versionName", "1.0"));
    AxmlElement app;
    app.name = "application";
    app.attrs.push_back(AxmlAttribute::Boolean(kAndroidNamespace, "hasCode", true));
    app.attrs.push_back(AxmlAttribute::String(kAndroidNamespace, "label", "网页演示"));
    app.attrs.push_back(AxmlAttribute::Reference(
        kAndroidNamespace, "icon", "@mipmap/ic_launcher", 0x7f010000));
    app.attrs.push_back(AxmlAttribute::Reference(
        kAndroidNamespace, "theme", "@android:style/Theme.NoTitleBar.Fullscreen",
        0x01030007));
    AxmlElement act;
    act.name = "activity";
    act.attrs.push_back(AxmlAttribute::String(
        kAndroidNamespace, "name", "com.example.webviewdemo.TieDirectActivity"));
    act.attrs.push_back(AxmlAttribute::Boolean(kAndroidNamespace, "exported", true));
    app.children.push_back(act);
    root.children.push_back(app);
    Diagnostics d;
    std::vector<uint8_t> bytes;
    Check(write_axml(root, &bytes, d), "axml-utf8: write tree");
    // 池 flags 为 0x100（UTF-8）。引用属性值（icon/theme 规范串）
    // 不进池，只比对池内串：元素名、属性名、String 属性值、命名空间。
    Check(TestRd32(bytes, 24) == 0x100, "axml-utf8: pool flags are 0x100");
    const char* pool_strings[] = {
        "http://schemas.android.com/apk/res/android",
        "android",
        "manifest",
        "package",
        "com.example.webviewdemo",
        "versionName",
        "1.0",
        "application",
        "hasCode",
        "label",
        "网页演示",
        "icon",
        "theme",
        "activity",
        "name",
        "com.example.webviewdemo.TieDirectActivity",
        "exported",
    };
    bool all_found = true;
    for (const char* s : pool_strings)
      if (TestPoolIndex(bytes, s) < 0) all_found = false;
    Check(all_found, "axml-utf8: every pool string found by value");
    Check(TestRd32(bytes, 16) ==
              sizeof(pool_strings) / sizeof(pool_strings[0]),
          "axml-utf8: pool string count matches");
    // D-INT-128 第 3 项：串池属性名在前 + 资源映射短映射（与
    // aapt2/Aster 同构）。本清单 17 串中属性名 7 条（versionName、
    // hasCode、label、icon、theme、name、exported），映射恰 7 条；
    // 全部属性名的池下标都小于全部非属性串的池下标；映射条目按池
    // 序等于各属性名的框架资源 ID；非属性串查映射得 0（超映射长）。
    Check(TestResMapCount(bytes) == 7,
          "axml-122: resource map is short (7 attribute names)");
    const char* attr_names[] = {"versionName", "hasCode", "label",
                                "icon",    "theme",     "name",
                                "exported"};
    const uint32_t attr_ids[] = {0x0101021c, 0x0101000c, 0x01010001,
                                 0x01010002, 0x01010000, 0x01010003,
                                 0x01010010};
    int max_attr_idx = -1;
    bool map_ok = true;
    for (size_t i = 0; i < sizeof(attr_names) / sizeof(attr_names[0]);
         ++i) {
      int pi = TestPoolIndex(bytes, attr_names[i]);
      if (pi < 0) {
        map_ok = false;
        break;
      }
      if (pi > max_attr_idx) max_attr_idx = pi;
      uint32_t e = 0xFFFFFFFFu;
      if (!TestResMapEntry(bytes, pi, &e) || e != attr_ids[i]) {
        map_ok = false;
        break;
      }
    }
    Check(map_ok, "axml-122: map entries match attribute resource ids");
    const char* non_attr[] = {
        "http://schemas.android.com/apk/res/android",
        "android",
        "manifest",
        "package",
        "com.example.webviewdemo",
        "1.0",
        "application",
        "网页演示",
        "activity",
        "com.example.webviewdemo.TieDirectActivity",
    };
    int min_non_attr_idx = 1 << 30;
    bool order_ok = true;
    for (const char* s : non_attr) {
      int pi = TestPoolIndex(bytes, s);
      if (pi < 0) {
        order_ok = false;
        break;
      }
      if (pi < min_non_attr_idx) min_non_attr_idx = pi;
    }
    Check(order_ok && max_attr_idx >= 0 &&
              max_attr_idx < min_non_attr_idx,
          "axml-122: attribute names precede other strings in pool");
    uint32_t e0 = 0xFFFFFFFFu;
    Check(TestResMapEntry(bytes, TestPoolIndex(bytes, "网页演示"), &e0) &&
              e0 == 0,
          "axml-122: non-attribute string maps to 0 (past map end)");
    AxmlElement back;
    Diagnostics d2;
    Check(read_axml(bytes, &back, d2), "axml-utf8: read back");
    Check(back.attr_value("", "package") == "com.example.webviewdemo",
          "axml-utf8: package round-trip");
    Check(back.children.size() == 1 &&
              back.children[0].attr_value(kAndroidNamespace, "label") == "网页演示",
          "axml-utf8: Chinese label round-trip");
    Check(back.children[0].children.size() == 1 &&
              back.children[0].children[0].attr_value(kAndroidNamespace, "name") ==
                  "com.example.webviewdemo.TieDirectActivity",
          "axml-utf8: activity name round-trip");
    Check(back.children[0].attr_value(kAndroidNamespace, "hasCode") == "true",
          "axml-utf8: boolean attribute round-trip");
    Check(back.children[0].attr_value(kAndroidNamespace, "icon") == "@0x7f010000",
          "axml-utf8: icon reference round-trip");
  }

  // 2d. D-INT-128 第 4 轮：元素内属性按资源 id 升序写出（aapt2
  // 同款）。发射器输入是声明顺序（manifest_gen 的顺序：manifest
  // [package, versionCode, versionName]、application [hasCode,
  // label, icon, theme]、activity [name, label, exported,
  // configChanges, launchMode, screenOrientation]），写出后读回，
  // 属性须为升序：manifest [versionCode, versionName, package]、
  // application [theme, label, icon, hasCode]、activity [label,
  // name, exported, launchMode, screenOrientation,
  // configChanges]。旧发射器（不排序）写出即声明顺序，本测试
  // 失败；新发射器排序后通过。根因证据：S1（只改属性顺序）
  // 真机通过，我方清单失败。
  {
    auto attr_names = [](const AxmlElement& el) {
      std::vector<std::string> names;
      for (const auto& a : el.attrs) names.push_back(a.name);
      return names;
    };
    AxmlElement root;
    root.name = "manifest";
    root.attrs.push_back(AxmlAttribute::String(
        "", "package", "com.example.webviewdemo"));
    root.attrs.push_back(
        AxmlAttribute::Int(kAndroidNamespace, "versionCode", 1));
    root.attrs.push_back(AxmlAttribute::String(
        kAndroidNamespace, "versionName", "1.0"));
    AxmlElement uses_sdk;
    uses_sdk.name = "uses-sdk";
    uses_sdk.attrs.push_back(
        AxmlAttribute::Int(kAndroidNamespace, "minSdkVersion", 26));
    uses_sdk.attrs.push_back(
        AxmlAttribute::Int(kAndroidNamespace, "targetSdkVersion", 35));
    root.children.push_back(uses_sdk);
    AxmlElement app;
    app.name = "application";
    app.attrs.push_back(
        AxmlAttribute::Boolean(kAndroidNamespace, "hasCode", true));
    app.attrs.push_back(AxmlAttribute::String(
        kAndroidNamespace, "label", "网页演示"));
    app.attrs.push_back(AxmlAttribute::Reference(
        kAndroidNamespace, "icon", "@mipmap/ic_launcher", 0x7f010000));
    app.attrs.push_back(AxmlAttribute::Reference(
        kAndroidNamespace, "theme",
        "@android:style/Theme.NoTitleBar.Fullscreen", 0x01030007));
    AxmlElement act;
    act.name = "activity";
    act.attrs.push_back(AxmlAttribute::String(
        kAndroidNamespace, "name",
        "com.example.webviewdemo.TieDirectActivity"));
    act.attrs.push_back(AxmlAttribute::String(
        kAndroidNamespace, "label", "网页演示"));
    act.attrs.push_back(
        AxmlAttribute::Boolean(kAndroidNamespace, "exported", true));
    act.attrs.push_back(
        AxmlAttribute::Int(kAndroidNamespace, "configChanges", 0));
    act.attrs.push_back(
        AxmlAttribute::Int(kAndroidNamespace, "launchMode", 1));
    act.attrs.push_back(
        AxmlAttribute::Int(kAndroidNamespace, "screenOrientation", -1));
    AxmlElement meta;
    meta.name = "meta-data";
    meta.attrs.push_back(AxmlAttribute::String(
        kAndroidNamespace, "name", "android.app.lib_name"));
    meta.attrs.push_back(AxmlAttribute::String(
        kAndroidNamespace, "value", "webviewdemo"));
    act.children.push_back(meta);
    app.children.push_back(act);
    root.children.push_back(app);
    Diagnostics d;
    std::vector<uint8_t> bytes;
    Check(write_axml(root, &bytes, d), "axml-attrorder: write tree");
    AxmlElement back;
    Diagnostics d2;
    Check(read_axml(bytes, &back, d2), "axml-attrorder: read back");
    Check(attr_names(back) == std::vector<std::string>{"versionCode",
                                                       "versionName",
                                                       "package"},
          "axml-attrorder: manifest attrs sorted by res id");
    Check(attr_names(back.children[0]) ==
              std::vector<std::string>{"minSdkVersion",
                                       "targetSdkVersion"},
          "axml-attrorder: uses-sdk attrs sorted by res id");
    Check(attr_names(back.children[1]) ==
              std::vector<std::string>{"theme", "label", "icon",
                                       "hasCode"},
          "axml-attrorder: application attrs sorted by res id");
    Check(attr_names(back.children[1].children[0]) ==
              std::vector<std::string>{
                  "label", "name", "exported", "launchMode",
                  "screenOrientation", "configChanges"},
          "axml-attrorder: activity attrs sorted by res id");
    Check(attr_names(back.children[1].children[0].children[0]) ==
              std::vector<std::string>{"name", "value"},
          "axml-attrorder: meta-data attrs sorted by res id");
    // 值不随顺序变：读回的值仍与输入一致。
    Check(back.attr_value(kAndroidNamespace, "versionCode") == "1" &&
              back.attr_value(kAndroidNamespace, "versionName") ==
                  "1.0",
          "axml-attrorder: values intact after sort");
  }

  // 2c. 读器仍认旧 UTF-16 池（负面对照：写器已改 UTF-8，读器不得
  // 丢旧格式）。手造最小 UTF-16 池清单：manifest + package 属性。
  {
    std::vector<uint8_t> b;
    auto put16 = [&b](uint16_t v) {
      b.push_back(static_cast<uint8_t>(v));
      b.push_back(static_cast<uint8_t>(v >> 8));
    };
    auto put32 = [&b](uint32_t v) {
      b.push_back(static_cast<uint8_t>(v));
      b.push_back(static_cast<uint8_t>(v >> 8));
      b.push_back(static_cast<uint8_t>(v >> 16));
      b.push_back(static_cast<uint8_t>(v >> 24));
    };
    auto put_u16str = [&put16](const char* s) {
      size_t n = 0;
      while (s[n] != '\0') ++n;
      put16(static_cast<uint16_t>(n));
      for (size_t i = 0; i < n; ++i) put16(static_cast<uint16_t>(s[i]));
      put16(0);
    };
    put16(0x0003);
    put16(8);
    put32(0);  // size, patched below
    // String pool: 3 strings, UTF-16 (flags 0).
    put16(0x0001);
    put16(28);
    put32(96);
    put32(3);
    put32(0);  // styleCount
    put32(0);  // flags: UTF-16
    put32(40);  // stringsStart
    put32(0);   // stylesStart
    put32(0);
    put32(20);
    put32(38);
    put_u16str("manifest");
    put_u16str("com.x.y");
    put_u16str("package");
    // Resource map: 3 entries, all 0.
    put16(0x0180);
    put16(8);
    put32(20);
    put32(0);
    put32(0);
    put32(0);
    // StartElement manifest, 1 attribute (package = "com.x.y").
    put16(0x0102);
    put16(16);
    put32(56);
    put32(1);
    put32(0xFFFFFFFFu);
    put32(0xFFFFFFFFu);
    put32(0);  // name idx: "manifest"
    put16(20);
    put16(20);
    put16(1);
    put16(0);
    put16(0);
    put16(0);
    put32(0xFFFFFFFFu);  // attr ns: none
    put32(2);            // attr name idx: "package"
    put32(1);            // raw value idx: "com.x.y"
    put16(8);
    b.push_back(0);
    b.push_back(0x03);  // TYPE_STRING
    put32(1);           // data: pool idx 1
    // EndElement manifest.
    put16(0x0103);
    put16(16);
    put32(24);
    put32(1);
    put32(0xFFFFFFFFu);
    put32(0xFFFFFFFFu);
    put32(0);
    b[4] = static_cast<uint8_t>(b.size());
    b[5] = static_cast<uint8_t>(b.size() >> 8);
    b[6] = static_cast<uint8_t>(b.size() >> 16);
    b[7] = static_cast<uint8_t>(b.size() >> 24);
    AxmlElement back;
    Diagnostics d;
    Check(read_axml(b, &back, d), "axml-utf16: old UTF-16 pool still reads");
    Check(back.name == "manifest" &&
              back.attr_value("", "package") == "com.x.y",
          "axml-utf16: package round-trip from UTF-16 pool");
  }

  // 3. Manifest generation golden (node/attribute dump).
  {
    Diagnostics d;
    std::vector<uint8_t> axml = generate_manifest_axml(BasicDecl(), IconBindings(), d);
    Check(!axml.empty() && !d.has_errors(), "gen: basic manifest generates");
    AxmlElement root;
    Diagnostics d2;
    Check(read_axml(axml, &root, d2), "gen: generated AXML parses back");
    std::string dump;
    DumpTree(root, 0, &dump);
    fs::path golden = expected_dir / "manifest-basic.txt";
    if (regen) {
      fs::create_directories(expected_dir);
      WriteTextFile(golden.string(), dump);
      printf("INFO golden regenerated: %s\n", golden.string().c_str());
    }
    std::string want;
    Check(ReadTextFile(golden.string(), &want) && dump == want,
          "gen: golden manifest-basic.txt matches");
    if (dump != want) {
      printf("--- got ---\n%s--- want ---\n%s", dump.c_str(), want.c_str());
    }
    // Spot checks on the generated tree.
    bool has_notify = false, has_internet = false, has_main = false;
    std::function<void(const AxmlElement&)> walk = [&](const AxmlElement& e) {
      if (e.name == "uses-permission") {
        std::string n = e.attr_value(kAndroidNamespace, "name");
        if (n == "android.permission.POST_NOTIFICATIONS") has_notify = true;
        if (n == "android.permission.INTERNET") has_internet = true;
      }
      if (e.name == "activity") {
        for (const auto& c : e.children)
          if (c.name == "intent-filter") has_main = true;
      }
      for (const auto& c : e.children) walk(c);
    };
    walk(root);
    Check(has_notify && has_internet, "gen: merged permissions present");
    Check(has_main, "gen: MAIN/LAUNCHER intent-filter present");
    // D-INT-22: activity 的三个枚举属性必须是整数（PackageParser
    // 用 getInt 读，字符串会抛 NumberFormatException）。
    // D-INT-23: 主 Activity 必须显式声明 exported=true。
    int config_changes = -999, launch_mode = -999, orientation = -999;
    bool exported = false;
    std::string act_label;
    std::function<void(const AxmlElement&)> find_act =
        [&](const AxmlElement& e) {
          if (e.name == "activity") {
            for (const auto& a : e.attrs) {
              if (a.name == "configChanges") config_changes = a.int_value;
              if (a.name == "launchMode") launch_mode = a.int_value;
              if (a.name == "screenOrientation") orientation = a.int_value;
              if (a.name == "exported")
                exported = a.kind == AxmlAttribute::Kind::Bool &&
                           a.int_value == 1;
              if (a.name == "label") act_label = a.value;
            }
          }
          for (const auto& c : e.children) find_act(c);
        };
    find_act(root);
    Check(config_changes == 0x0FA0,
          "gen: configChanges is int bitmask 0x0FA0");
    Check(launch_mode == 1, "gen: launchMode is int 1 (singleTop)");
    Check(orientation == -1,
          "gen: screenOrientation is int -1 (unspecified)");
    Check(exported, "gen: exported is true");
    // D-INT-128：activity 补 label，值与应用 label 相同（BasicDecl
    // label 为“测试”）。
    Check(act_label == "测试", "gen: activity label == app label");
  }

  // 3b. Main activity name follows has_code (W5, P2-3): without a DEX
  // the main activity stays android.app.NativeActivity; with a DEX
  // (has_code) it is the generated carrier subclass in the app
  // package. A fragment redeclaring the main activity is MFT-307 in
  // both shapes.
  {
    auto main_activity_name = [](const AxmlElement& root) {
      std::string name;
      std::function<void(const AxmlElement&)> walk =
          [&](const AxmlElement& e) {
            if (e.name == "activity")
              name = e.attr_value(kAndroidNamespace, "name");
            for (const auto& c : e.children) walk(c);
          };
      walk(root);
      return name;
    };
    auto has_code_attr = [](const AxmlElement& root) {
      std::string v;
      std::function<void(const AxmlElement&)> walk =
          [&](const AxmlElement& e) {
            if (e.name == "application")
              v = e.attr_value(kAndroidNamespace, "hasCode");
            for (const auto& c : e.children) walk(c);
          };
      walk(root);
      return v;
    };
    {
      ManifestDecl decl = BasicDecl();
      decl.has_code = false;
      Diagnostics d;
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, IconBindings(), d);
      Check(!axml.empty() && !d.has_errors(), "carrier: no-DEX generates");
      AxmlElement root;
      Diagnostics d2;
      Check(read_axml(axml, &root, d2), "carrier: no-DEX AXML parses");
      Check(main_activity_name(root) == "android.app.NativeActivity",
            "carrier: no-DEX main activity is NativeActivity");
      Check(has_code_attr(root) == "false", "carrier: no-DEX hasCode false");
    }
    {
      ManifestDecl decl = BasicDecl();
      decl.has_code = true;
      Diagnostics d;
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, IconBindings(), d);
      Check(!axml.empty() && !d.has_errors(), "carrier: DEX generates");
      AxmlElement root;
      Diagnostics d2;
      Check(read_axml(axml, &root, d2), "carrier: DEX AXML parses");
      Check(main_activity_name(root) == "com.example.test.TieDirectActivity",
            "carrier: DEX main activity is TieDirectActivity");
      Check(has_code_attr(root) == "true", "carrier: DEX hasCode true");
    }
    {
      ManifestDecl decl = BasicDecl();
      decl.has_code = true;
      ManifestFragment frag;
      frag.node = "application";
      frag.content =
          "<activity android:name=\"com.example.test.TieDirectActivity\" />";
      decl.fragments.push_back(frag);
      Diagnostics d;
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, IconBindings(), d);
      Check(axml.empty() && HasCode(d, "MFT-307"),
            "carrier: fragment redeclaring carrier main -> MFT-307");
    }
  }

  // 3c. D-INT-80: android.app.lib_name follows the carrier kind.
  // Native mode writes it (NativeActivity.loadNativeCode reads it);
  // Activity mode writes none (no NativeActivity reads it; the .so
  // is loaded by the generated onCreate through System.loadLibrary).
  // The main activity name is the carrier subclass in both modes.
  {
    auto has_lib_name = [](const AxmlElement& root) {
      bool found = false;
      std::function<void(const AxmlElement&)> walk =
          [&](const AxmlElement& e) {
            if (e.name == "meta-data" &&
                e.attr_value(kAndroidNamespace, "name") ==
                    "android.app.lib_name")
              found = true;
            for (const auto& c : e.children) walk(c);
          };
      walk(root);
      return found;
    };
    auto lib_name_value = [](const AxmlElement& root) {
      std::string v;
      std::function<void(const AxmlElement&)> walk =
          [&](const AxmlElement& e) {
            if (e.name == "meta-data" &&
                e.attr_value(kAndroidNamespace, "name") ==
                    "android.app.lib_name")
              v = e.attr_value(kAndroidNamespace, "value");
            for (const auto& c : e.children) walk(c);
          };
      walk(root);
      return v;
    };
    {
      ManifestDecl decl = BasicDecl();
      decl.has_code = true;
      decl.carrier_kind = CarrierKind::kNative;
      Diagnostics d;
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, IconBindings(), d);
      Check(!axml.empty() && !d.has_errors(),
            "carrier: native lib_name generates");
      AxmlElement root;
      Diagnostics d2;
      Check(read_axml(axml, &root, d2), "carrier: native AXML parses");
      Check(has_lib_name(root), "carrier: native has lib_name");
      Check(lib_name_value(root) == decl.effective_so_name(),
            "carrier: native lib_name value is the so name");
    }
    {
      ManifestDecl decl = BasicDecl();
      decl.has_code = true;
      decl.carrier_kind = CarrierKind::kActivity;
      Diagnostics d;
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, IconBindings(), d);
      Check(!axml.empty() && !d.has_errors(),
            "carrier: activity lib_name generates");
      AxmlElement root;
      Diagnostics d2;
      Check(read_axml(axml, &root, d2), "carrier: activity AXML parses");
      Check(!has_lib_name(root), "carrier: activity has no lib_name");
    }
  }

  // 4. Fragment whitelist: uses-sdk is forbidden anywhere.
  {
    ManifestDecl decl = BasicDecl();
    ManifestFragment frag;
    frag.node = "manifest";
    frag.content = "<uses-sdk android:minSdkVersion=\"26\" />";
    decl.fragments.push_back(frag);
    Diagnostics d;
    std::vector<uint8_t> axml = generate_manifest_axml(decl, IconBindings(), d);
    Check(axml.empty() && HasCode(d, "MFT-302"),
          "frag: uses-sdk -> MFT-302");
  }

  // 5. Fragment mount: activity at manifest mount rejected, at
  // application mount accepted.
  {
    ManifestDecl decl = BasicDecl();
    ManifestFragment frag;
    frag.node = "manifest";
    frag.content =
        "<activity android:name=\"com.example.Second\" />";
    decl.fragments.push_back(frag);
    Diagnostics d;
    Check(generate_manifest_axml(decl, IconBindings(), d).empty() &&
              HasCode(d, "MFT-301"),
          "frag: activity at manifest mount -> MFT-301");
    ManifestDecl decl2 = BasicDecl();
    ManifestFragment frag2;
    frag2.node = "application";
    frag2.content = "<activity android:name=\"com.example.Second\" />";
    decl2.fragments.push_back(frag2);
    Diagnostics d2;
    std::vector<uint8_t> axml = generate_manifest_axml(decl2, IconBindings(), d2);
    Check(!axml.empty() && !d2.has_errors(),
          "frag: activity at application mount accepted");
  }

  // 6. Unknown capability -> CLI-301 (stage 2, W7: the code for an
  // unknown capability name; the CLI path still reports CLI-011 until
  // W8 moves it to load_capabilities() — see stage2/w7-NOTES.md).
  {
    ManifestDecl decl = BasicDecl();
    decl.capabilities = {"fly-to-the-moon"};
    Diagnostics d;
    Check(generate_manifest_axml(decl, IconBindings(), d).empty() &&
              HasCode(d, "CLI-301"),
          "gen: unknown capability -> CLI-301");
  }

  // 7. minSdk > targetSdk -> MFT-311.
  {
    ManifestDecl decl = BasicDecl();
    decl.min_sdk = 30;
    decl.target_sdk = 26;
    Diagnostics d;
    Check(generate_manifest_axml(decl, IconBindings(), d).empty() &&
              HasCode(d, "MFT-311"),
          "gen: minSdk > targetSdk -> MFT-311");
  }

  // 8. Constant substitution in fragments.
  {
    ManifestDecl decl = BasicDecl();
    ManifestFragment frag;
    frag.node = "application";
    frag.content =
        "<meta-data android:name=\"app_name\" android:value=\"${app_name}\" />";
    decl.fragments.push_back(frag);
    std::map<std::string, std::string> params = {{"app_name", "测试应用"}};
    Diagnostics d;
    std::vector<uint8_t> axml =
        generate_manifest_axml(decl, IconBindings(), params, d);
    Check(!axml.empty() && !d.has_errors(),
          "gen: ${app_name} substitutes");
    AxmlElement root;
    Diagnostics d2;
    Check(read_axml(axml, &root, d2), "gen: substituted AXML parses");
    std::string value;
    for (const auto& app : root.children) {
      if (app.name != "application") continue;
      for (const auto& c : app.children) {
        if (c.name == "meta-data" &&
            c.attr_value(kAndroidNamespace, "name") == "app_name")
          value = c.attr_value(kAndroidNamespace, "value");
      }
    }
    Check(value == "测试应用", "gen: substituted value lands in AXML");
    // Unknown parameter -> MFT-305.
    Diagnostics d3;
    Check(generate_manifest_axml(decl, IconBindings(), d3).empty() &&
              HasCode(d3, "MFT-305"),
          "gen: unknown ${...} -> MFT-305");
  }

  // 9. Checks C1-C9 on the generated manifest.
  {
    Diagnostics d;
    std::vector<uint8_t> axml =
        generate_manifest_axml(BasicDecl(), IconBindings(), d);
    ManifestDecl decl = BasicDecl();
    ManifestCheckInput input;
    input.decl = &decl;
    input.manifest_axml = &axml;
    input.main_so_present = true;
    input.main_so_machine = 183;
    input.expected_abi = "arm64-v8a";
    Diagnostics dc;
    ManifestCheckResult r = run_manifest_checks(input, dc);
    Check(r.ok, "checks: basic manifest passes C1-C9");
    // C3: AAR minSdk 30 > app 26 -> MFT-331.
    ManifestCheckInput input2 = input;
    AarManifestInfo aar;
    aar.package_path = "x.aar";
    aar.package = "com.example.lib";
    aar.min_sdk = 30;
    input2.aar_manifests = {aar};
    Diagnostics dc2;
    Check(!run_manifest_checks(input2, dc2).ok && HasCode(dc2, "MFT-331"),
          "checks: AAR minSdk 30 > app 26 -> MFT-331");
    // C8: missing main .so -> PKG-432.
    ManifestCheckInput input3 = input;
    input3.main_so_present = false;
    Diagnostics dc3;
    Check(!run_manifest_checks(input3, dc3).ok && HasCode(dc3, "PKG-432"),
          "checks: missing main .so -> PKG-432");
  }

  // 10. AAR manifest parsing accepts plain-text XML.
  {
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<manifest xmlns:android=\"http://schemas.android.com/apk/res/"
        "android\" package=\"com.example.lib\">\n"
        "  <uses-sdk android:minSdkVersion=\"28\" />\n"
        "  <uses-permission "
        "android:name=\"android.permission.INTERNET\" />\n"
        "</manifest>\n";
    Diagnostics d;
    AarManifestInfo info;
    Check(parse_aar_manifest(
              std::vector<uint8_t>(xml.begin(), xml.end()), "lib.aar",
              &info, d),
          "aar: plain-text manifest parses");
    Check(info.package == "com.example.lib" && info.min_sdk == 28,
          "aar: package + minSdk extracted");
    Check(info.permissions.size() == 1 &&
              info.permissions[0] == "android.permission.INTERNET",
          "aar: uses-permission extracted");
  }

  // 11. Stage 2 (W7): ManifestDecl new fields + the capability table
  // as the single source of truth (D-CLI-4 / S2-N28).
  {
    ManifestDecl decl = BasicDecl();
    Check(decl.carrier_classes.empty() && !decl.aar_components_merged &&
              decl.icon.empty() && decl.theme.empty(),
          "w7: new ManifestDecl fields default empty/false");
    Diagnostics d;
    std::vector<CapabilityEntry> table;
    Check(load_capabilities(&table, d), "w7: capability table loads");
    std::vector<std::string> names = known_capability_names(table);
    Check(names.size() == 4 && names[0] == "notify" &&
              names[1] == "wifi-scan" && names[2] == "tts" &&
              names[3] == "webview",
          "w7: known names are exactly the .def rows");
    // Every known capability generates (the manifest side reads the
    // .def, not a hardcoded list).
    for (const auto& cap : names) {
      ManifestDecl c = BasicDecl();
      c.capabilities = {cap};
      Diagnostics dc;
      Check(!generate_manifest_axml(c, IconBindings(), dc).empty() &&
                !dc.has_errors(),
            "w7: known capability generates: " + cap);
    }
    // The CLI-301 message carries the available-name list.
    ManifestDecl bad = BasicDecl();
    bad.capabilities = {"fly-to-the-moon"};
    Diagnostics db;
    Check(generate_manifest_axml(bad, IconBindings(), db).empty(),
          "w7: unknown capability fails generation");
    bool listed = false;
    for (const auto& item : db.items())
      if (item.code == "CLI-301" &&
          item.message.find("notify, wifi-scan, tts, webview") !=
              std::string::npos)
        listed = true;
    Check(listed, "w7: CLI-301 message lists known capabilities");
  }

  // D-INT-72: @附加能力("语音合成") -> 清单含 TTS <queries>（Android
  // 11+ 包可见性；缺了它 TextToSpeech 绑不上引擎、onInit 回 -1）。
  // 此前 add_capability 无调用方、.def 的 tts 行是死代码。
  {
    ManifestDecl decl = BasicDecl();
    decl.capabilities = {"语音合成"};
    Diagnostics d;
    std::vector<uint8_t> axml =
        generate_manifest_axml(decl, IconBindings(), d);
    Check(!axml.empty() && !d.has_errors(),
          "dint72: 语音合成 capability generates");
    AxmlElement root;
    Diagnostics d2;
    Check(read_axml(axml, &root, d2), "dint72: generated AXML parses back");
    bool has_tts_query = false;
    std::function<void(const AxmlElement&)> walk =
        [&](const AxmlElement& e) {
          if (e.name == "queries") {
            for (const auto& intent : e.children) {
              if (intent.name != "intent") continue;
              for (const auto& action : intent.children) {
                if (action.name == "action" &&
                    action.attr_value(kAndroidNamespace, "name") ==
                        "android.intent.action.TTS_SERVICE")
                  has_tts_query = true;
              }
            }
          }
          for (const auto& c : e.children) walk(c);
        };
    walk(root);
    Check(has_tts_query,
          "dint72: manifest has <queries> TTS_SERVICE intent");
  }

  // 12. Stage 2 (W7): AAR manifest parsing extension (§6.3) —
  // components, uses-feature, queries, <application> attributes.
  {
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<manifest xmlns:android=\"http://schemas.android.com/apk/res/"
        "android\" package=\"com.example.lib\">\n"
        "  <uses-sdk android:minSdkVersion=\"28\" />\n"
        "  <uses-permission "
        "android:name=\"android.permission.INTERNET\" />\n"
        "  <uses-feature android:name=\"android.hardware.camera\" />\n"
        "  <uses-feature android:glEsVersion=\"0x00020000\" />\n"
        "  <queries>\n"
        "    <package android:name=\"com.example.other\" />\n"
        "    <intent>\n"
        "      <action android:name=\"android.intent.action.VIEW\" />\n"
        "    </intent>\n"
        "    <provider android:name=\"com.example.lib.provider\" />\n"
        "  </queries>\n"
        "  <application android:label=\"LibLabel\" "
        "android:icon=\"@mipmap/lib_icon\" "
        "android:theme=\"@style/LibTheme\">\n"
        "    <activity android:name=\"com.example.lib.Main\" "
        "android:exported=\"true\">\n"
        "      <intent-filter>\n"
        "        <action android:name=\"android.intent.action.MAIN\" />\n"
        "      </intent-filter>\n"
        "    </activity>\n"
        "    <service android:name=\"com.example.lib.Svc\" />\n"
        "    <receiver android:name=\"com.example.lib.Recv\" />\n"
        "    <provider android:name=\"com.example.lib.Prov\" "
        "android:authorities=\"com.example.lib.prov\" />\n"
        "  </application>\n"
        "</manifest>\n";
    Diagnostics d;
    AarManifestInfo info;
    Check(parse_aar_manifest(
              std::vector<uint8_t>(xml.begin(), xml.end()), "lib.aar",
              &info, d),
          "w7: aar text manifest with components parses");
    Check(info.package == "com.example.lib" && info.min_sdk == 28 &&
              info.permissions.size() == 1,
          "w7: aar text package/minSdk/permission kept");
    Check(info.components.size() == 4, "w7: aar text 4 components");
    const ManifestComponent* act = nullptr;
    const ManifestComponent* svc = nullptr;
    for (const auto& c : info.components) {
      if (c.kind == "activity") act = &c;
      if (c.kind == "service") svc = &c;
    }
    Check(act != nullptr && act->name == "com.example.lib.Main" &&
              act->has_intent_filter,
          "w7: aar text activity has intent-filter flag");
    Check(svc != nullptr && svc->name == "com.example.lib.Svc" &&
              !svc->has_intent_filter,
          "w7: aar text service without intent-filter");
    Check(info.uses_features.size() == 2 &&
              info.uses_features[0] == "android.hardware.camera" &&
              info.uses_features[1] == "glEsVersion:0x00020000",
          "w7: aar text uses-feature (name + glEsVersion)");
    Check(info.queries.size() == 3 &&
              info.queries[0].kind == "package" &&
              info.queries[0].name == "com.example.other" &&
              info.queries[1].kind == "provider" &&
              info.queries[1].name == "com.example.lib.provider" &&
              info.queries[2].kind == "intent" &&
              info.queries[2].action == "android.intent.action.VIEW",
          "w7: aar text queries (package/provider/intent)");
    Check(info.app_label == "LibLabel" &&
              info.app_icon == "@mipmap/lib_icon" &&
              info.app_theme == "@style/LibTheme",
          "w7: aar text application label/icon/theme");
    // Missing package still warns MFT-391, not an error.
    std::string no_pkg =
        "<manifest><uses-sdk android:minSdkVersion=\"26\" /></manifest>";
    Diagnostics d391;
    AarManifestInfo info391;
    Check(parse_aar_manifest(
              std::vector<uint8_t>(no_pkg.begin(), no_pkg.end()), "x.aar",
              &info391, d391) &&
              HasCode(d391, "MFT-391"),
          "w7: aar without package -> MFT-391 warning");
    // Binary AXML form of the same facts.
    AxmlElement root;
    root.name = "manifest";
    root.attrs.push_back(AxmlAttribute::String("", "package", "com.example.lib"));
    AxmlElement feat;
    feat.name = "uses-feature";
    feat.attrs.push_back(AxmlAttribute::String(
        kAndroidNamespace, "name", "android.hardware.camera"));
    root.children.push_back(feat);
    AxmlElement queries_el;
    queries_el.name = "queries";
    AxmlElement pkg;
    pkg.name = "package";
    pkg.attrs.push_back(AxmlAttribute::String(
        kAndroidNamespace, "name", "com.example.other"));
    queries_el.children.push_back(pkg);
    root.children.push_back(queries_el);
    AxmlElement app;
    app.name = "application";
    app.attrs.push_back(AxmlAttribute::String(
        kAndroidNamespace, "label", "LibLabel"));
    AxmlElement bact;
    bact.name = "activity";
    bact.attrs.push_back(AxmlAttribute::String(
        kAndroidNamespace, "name", "com.example.lib.Main"));
    AxmlElement filter;
    filter.name = "intent-filter";
    bact.children.push_back(filter);
    app.children.push_back(bact);
    AxmlElement bsvc;
    bsvc.name = "service";
    bsvc.attrs.push_back(AxmlAttribute::String(
        kAndroidNamespace, "name", "com.example.lib.Svc"));
    app.children.push_back(bsvc);
    root.children.push_back(app);
    Diagnostics dw;
    std::vector<uint8_t> axml_bytes;
    Check(write_axml(root, &axml_bytes, dw), "w7: aar axml fixture writes");
    Diagnostics dbin;
    AarManifestInfo binfo;
    Check(parse_aar_manifest(axml_bytes, "lib.aar", &binfo, dbin),
          "w7: aar binary AXML parses");
    Check(binfo.components.size() == 2 &&
              binfo.components[0].has_intent_filter &&
              !binfo.components[1].has_intent_filter,
          "w7: aar binary components + intent-filter flag");
    Check(binfo.uses_features.size() == 1 &&
              binfo.uses_features[0] == "android.hardware.camera",
          "w7: aar binary uses-feature");
    Check(binfo.queries.size() == 1 &&
              binfo.queries[0].kind == "package",
          "w7: aar binary queries");
    Check(binfo.app_label == "LibLabel", "w7: aar binary app label");
  }

  // 13. Stage 2 (W7): AAR manifest merge (§6.3).
  {
    auto count_code = [](const Diagnostics& d, const std::string& code,
                         bool warnings) {
      int n = 0;
      for (const auto& item : d.items())
        if (item.code == code &&
            ((warnings && item.level == Diagnostic::Level::Warning) ||
             (!warnings && item.level == Diagnostic::Level::Error)))
          ++n;
      return n;
    };
    ManifestDecl decl = BasicDecl();
    decl.label = "AppLabel";
    ManifestComponent app_svc;
    app_svc.kind = "service";
    app_svc.name = "com.example.AppSvc";
    app_svc.attributes = {{"android:name", "com.example.AppSvc"},
                          {"android:exported", "true"}};
    decl.components.push_back(app_svc);
    AarManifestInfo aar1;
    aar1.package_path = "lib1.aar";
    ManifestComponent aar_svc;
    aar_svc.kind = "service";
    aar_svc.name = "com.example.AppSvc";
    aar_svc.attributes = {{"android:name", "com.example.AppSvc"},
                          {"android:exported", "false"}};
    aar1.components.push_back(aar_svc);
    ManifestComponent lib_act;
    lib_act.kind = "activity";
    lib_act.name = "com.example.LibAct";
    lib_act.attributes = {{"android:name", "com.example.LibAct"},
                          {"android:exported", "true"}};
    lib_act.has_intent_filter = true;
    aar1.components.push_back(lib_act);
    aar1.uses_features = {"android.hardware.camera"};
    aar1.queries = {QueryDecl{"package", "com.example.other", ""}};
    aar1.app_label = "LibLabel";
    aar1.app_icon = "@mipmap/lib_icon";
    aar1.app_theme = "@style/LibTheme";
    AarManifestInfo aar2;
    aar2.package_path = "lib2.aar";
    aar2.components.push_back(lib_act);  // identical: silent dedup
    aar2.uses_features = {"android.hardware.camera"};
    aar2.app_label = "SecondLabel";
    Diagnostics dm;
    merge_aar_manifests(&decl, {aar1, aar2}, dm);
    Check(!dm.has_errors(), "w7: merge reports no errors");
    Check(count_code(dm, "MFT-344", true) == 1,
          "w7: merge warns MFT-344 exactly once (conflicting service)");
    Check(decl.components.size() == 2,
          "w7: merge keeps app service + one lib activity");
    bool svc_exported_true = false;
    for (const auto& c : decl.components)
      if (c.name == "com.example.AppSvc")
        for (const auto& kv : c.attributes)
          if (kv.first == "android:exported" && kv.second == "true")
            svc_exported_true = true;
    Check(svc_exported_true, "w7: merge keeps the app service (app wins)");
    Check(decl.uses_features.size() == 1 &&
              decl.uses_features[0] == "android.hardware.camera",
          "w7: merge dedups uses-feature");
    Check(decl.queries.size() == 1 &&
              decl.queries[0].name == "com.example.other",
          "w7: merge adds AAR queries");
    Check(decl.label == "AppLabel", "w7: merge keeps app label");
    Check(decl.icon == "@mipmap/lib_icon" &&
              decl.theme == "@style/LibTheme",
          "w7: merge fills empty icon/theme from first AAR");
    Check(decl.aar_components_merged, "w7: merge sets aar_components_merged");
    // Merged declarations reach the generated AXML.
    Diagnostics dg;
    std::vector<uint8_t> axml =
        generate_manifest_axml(decl, IconBindings(), dg);
    Check(!axml.empty() && !dg.has_errors(),
          "w7: merged manifest generates");
    AxmlElement r;
    Diagnostics dr;
    Check(read_axml(axml, &r, dr), "w7: merged AXML parses back");
    bool has_lib_act = false, has_feature = false;
    AxmlAttribute icon;
    std::string theme;
    std::function<void(const AxmlElement&)> walk = [&](const AxmlElement& e) {
      if (e.name == "activity" &&
          e.attr_value(kAndroidNamespace, "name") == "com.example.LibAct")
        has_lib_act = true;
      if (e.name == "uses-feature" &&
          e.attr_value(kAndroidNamespace, "name") ==
              "android.hardware.camera")
        has_feature = true;
      if (e.name == "application") {
        // D-INT-121: icon is a reference now; the round-tripped
        // value is the aapt2 "@0x..." form (the app name is not in
        // the pool), so the kind + id are what prove the emission.
        if (const AxmlAttribute* ic =
                e.find_attr(kAndroidNamespace, "icon"))
          icon = *ic;
        theme = e.attr_value(kAndroidNamespace, "theme");
      }
      for (const auto& c : e.children) walk(c);
    };
    walk(r);
    Check(has_lib_act && has_feature,
          "w7: merged activity + uses-feature emitted");
    Check(icon.kind == AxmlAttribute::Kind::Reference &&
              icon.ref_value == 0x7f010001 &&
              icon.value == "@0x7f010001" && theme == "@style/LibTheme",
          "w7: merged icon/theme emitted");
    // AAR component with intent-filter but no exported -> MFT-343,
    // and it is not merged.
    ManifestDecl decl2 = BasicDecl();
    AarManifestInfo bad_aar;
    bad_aar.package_path = "bad.aar";
    ManifestComponent bad_recv;
    bad_recv.kind = "receiver";
    bad_recv.name = "com.example.BadRecv";
    bad_recv.attributes = {{"android:name", "com.example.BadRecv"}};
    bad_recv.has_intent_filter = true;
    bad_aar.components.push_back(bad_recv);
    Diagnostics d343;
    merge_aar_manifests(&decl2, {bad_aar}, d343);
    Check(d343.has_errors() && HasCode(d343, "MFT-343") &&
              decl2.components.empty(),
          "w7: merge rejects intent-filter without exported (MFT-343)");
  }

  // 14. Stage 2 (W7): C4 — carrier classes in DEX (design §6.4).
  {
    auto check_input = []() {
      ManifestCheckInput input;
      input.main_so_present = true;
      input.main_so_machine = 183;
      input.expected_abi = "arm64-v8a";
      input.bindings = &IconBindings();
      return input;
    };
    {
      ManifestDecl decl = BasicDecl();
      decl.has_code = true;
      decl.carrier_classes = {"com/example/test/TieDirectActivity"};
      ManifestCheckInput input = check_input();
      input.decl = &decl;
      input.has_dex = true;
      input.dex_classes_known = true;
      input.dex_classes = {"com/example/test/TieDirectActivity",
                           "com/example/test/TieDirectReceiver"};
      Diagnostics d;
      ManifestCheckResult r = run_manifest_checks(input, d);
      Check(r.ok && !HasCode(d, "MFT-341"),
            "w7: C4 carrier class present in DEX passes");
    }
    {
      ManifestDecl decl = BasicDecl();
      decl.has_code = true;
      decl.carrier_classes = {"com/example/test/TieDirectActivity",
                              "com/example/test/TieDirectReceiver"};
      ManifestCheckInput input = check_input();
      input.decl = &decl;
      input.has_dex = true;
      input.dex_classes_known = true;
      input.dex_classes = {"com/example/test/TieDirectActivity"};
      Diagnostics d;
      ManifestCheckResult r = run_manifest_checks(input, d);
      bool msg_names_class = false;
      for (const auto& item : d.items())
        if (item.code == "MFT-341" &&
            item.message.find("TieDirectReceiver") != std::string::npos)
          msg_names_class = true;
      Check(!r.ok && HasCode(d, "MFT-341") && msg_names_class,
            "w7: C4 missing carrier class -> MFT-341 naming the class");
    }
    {
      ManifestDecl decl = BasicDecl();
      decl.has_code = true;
      decl.carrier_classes = {"com/example/test/TieDirectActivity"};
      ManifestCheckInput input = check_input();
      input.decl = &decl;
      input.has_dex = true;
      // dex_classes_known stays false: no DEX class list supplied.
      Diagnostics d;
      ManifestCheckResult r = run_manifest_checks(input, d);
      bool skipped_c4 = false;
      for (const auto& s : r.skipped)
        if (s.rfind("C4", 0) == 0) skipped_c4 = true;
      Check(r.ok && skipped_c4 && !HasCode(d, "MFT-341"),
            "w7: C4 without DEX class list skips (never silent pass)");
    }
    {
      ManifestDecl decl = BasicDecl();
      decl.has_code = false;
      ManifestCheckInput input = check_input();
      input.decl = &decl;
      input.has_dex = false;
      input.dex_classes_known = true;
      input.dex_classes = {};
      Diagnostics d;
      ManifestCheckResult r = run_manifest_checks(input, d);
      Check(r.ok, "w7: C4 with no carriers passes (greeting shape)");
    }
  }

  // 15. Stage 2 (W7): C5 is now an error (MFT-341); fragment rules
  // MFT-343 (exported) and MFT-301 (static receiver).
  {
    auto check_input = [](ManifestDecl* decl) {
      ManifestCheckInput input;
      input.decl = decl;
      input.main_so_present = true;
      input.main_so_machine = 183;
      input.expected_abi = "arm64-v8a";
      input.bindings = &IconBindings();
      input.has_dex = false;
      return input;
    };
    {
      ManifestDecl decl = BasicDecl();
      ManifestNode node;
      node.name = "service";
      node.mount = "application";
      node.attributes = {{"android:name", "com.example.NoSuch"}};
      decl.raw_nodes.push_back(node);
      Diagnostics d;
      ManifestCheckResult r =
          run_manifest_checks(check_input(&decl), d);
      Check(!r.ok && HasCode(d, "MFT-341"),
            "w7: C5 unknown component class -> MFT-341 error");
    }
    {
      ManifestDecl decl = BasicDecl();
      ManifestNode node;
      node.name = "service";
      node.mount = "application";
      node.attributes = {{"android:name", "com.example.MySvc"}};
      decl.raw_nodes.push_back(node);
      ManifestCheckInput input = check_input(&decl);
      input.project_classes = {"com/example/MySvc"};
      Diagnostics d;
      Check(run_manifest_checks(input, d).ok,
            "w7: C5 class in project table passes");
    }
    {
      ManifestDecl decl = BasicDecl();
      decl.carrier_classes = {"com/example/test/TieDirectActivity"};
      ManifestNode node;
      node.name = "activity";
      node.mount = "application";
      node.attributes = {
          {"android:name", "com.example.test.TieDirectActivity"}};
      decl.raw_nodes.push_back(node);
      Diagnostics d;
      Check(run_manifest_checks(check_input(&decl), d).ok,
            "w7: C5 class in carrier_classes passes");
    }
    {
      // Framework class via the real android.jar when present
      // (optional: skipped when the jar is absent, as in the
      // binding suite's platform section).
      std::string jar =
          (std::string(std::getenv("HOME") == nullptr
                           ? ""
                           : std::getenv("HOME")) +
           "/workspace/aster-tiecode-plugin/tools/android.jar");
      if (fs::is_regular_file(jar)) {
        Diagnostics dl;
        BindingTable t = BindingTable::load({jar}, dl);
        ManifestDecl decl = BasicDecl();
        ManifestNode node;
        node.name = "activity";
        node.mount = "application";
        node.attributes = {{"android:name", "android.app.Activity"}};
        decl.raw_nodes.push_back(node);
        ManifestCheckInput input = check_input(&decl);
        input.bindings = &t;
        Diagnostics d;
        Check(run_manifest_checks(input, d).ok,
              "w7: C5 framework class found in bindings passes");
      } else {
        printf("SKIP w7: C5 framework class (android.jar absent)\n");
      }
    }
    {
      ManifestDecl decl = BasicDecl();
      ManifestFragment frag;
      frag.node = "application";
      frag.content =
          "<activity android:name=\"com.example.Second\">"
          "<intent-filter>"
          "<action android:name=\"android.intent.action.VIEW\" />"
          "</intent-filter></activity>";
      decl.fragments.push_back(frag);
      Diagnostics d;
      Check(generate_manifest_axml(decl, IconBindings(), d).empty() &&
                HasCode(d, "MFT-343"),
            "w7: fragment activity + intent-filter, no exported -> MFT-343");
    }
    {
      ManifestDecl decl = BasicDecl();
      ManifestFragment frag;
      frag.node = "application";
      frag.content =
          "<activity android:name=\"com.example.Second\" "
          "android:exported=\"false\">"
          "<intent-filter>"
          "<action android:name=\"android.intent.action.VIEW\" />"
          "</intent-filter></activity>";
      decl.fragments.push_back(frag);
      Diagnostics d;
      Check(!generate_manifest_axml(decl, IconBindings(), d).empty() &&
                !d.has_errors(),
            "w7: fragment activity + intent-filter + exported=false ok");
    }
    {
      ManifestDecl decl = BasicDecl();
      ManifestFragment frag;
      frag.node = "application";
      frag.content =
          "<service android:name=\"com.example.Svc\">"
          "<intent-filter>"
          "<action android:name=\"com.example.DO\" />"
          "</intent-filter></service>";
      decl.fragments.push_back(frag);
      Diagnostics d;
      Check(generate_manifest_axml(decl, IconBindings(), d).empty() &&
                HasCode(d, "MFT-343"),
            "w7: fragment service + intent-filter, no exported -> MFT-343");
    }
    {
      // Stage 3 (W9): the stage-2 MFT-301 "第 3 阶段交付" refusal is
      // retired — a bare receiver no longer reports it. The same
      // fragment now fails the shape rule instead (no exported, no
      // intent-filter -> MFT-345). MFT-301 itself is kept for the
      // other shape errors (C-18: old codes are never deleted).
      ManifestDecl decl = BasicDecl();
      ManifestFragment frag;
      frag.node = "application";
      frag.content =
          "<receiver android:name=\"com.example.Recv\" />";
      decl.fragments.push_back(frag);
      Diagnostics d;
      bool retired_msg = false;
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, IconBindings(), d);
      for (const auto& item : d.items())
        if (item.message.find("第 3 阶段交付") != std::string::npos)
          retired_msg = true;
      Check(axml.empty() && HasCode(d, "MFT-345") && !retired_msg,
            "w9: static receiver fragment -> MFT-345, MFT-301 retired");
    }
  }

  // 16. Stage 2 (W7): generation-time merge behaviour — uses-feature
  // emission, icon/theme, fragment-vs-merged dedup (MFT-344).
  {
    ManifestDecl decl = BasicDecl();
    decl.uses_features = {"android.hardware.bluetooth",
                          "android.hardware.camera",
                          "glEsVersion:0x00020000"};
    decl.icon = "@mipmap/custom";
    decl.theme = "@style/Custom";
    Diagnostics d;
    std::vector<uint8_t> axml =
        generate_manifest_axml(decl, IconBindings(), d);
    Check(!axml.empty() && !d.has_errors(),
          "w7: uses-feature/icon/theme manifest generates");
    AxmlElement root;
    Diagnostics d2;
    Check(read_axml(axml, &root, d2), "w7: uses-feature AXML parses");
    std::vector<std::string> feats;
    std::string gles, theme;
    AxmlAttribute icon;
    std::function<void(const AxmlElement&)> walk = [&](const AxmlElement& e) {
      if (e.name == "uses-feature") {
        std::string n = e.attr_value(kAndroidNamespace, "name");
        if (!n.empty()) feats.push_back(n);
        std::string g = e.attr_value(kAndroidNamespace, "glEsVersion");
        if (!g.empty()) gles = g;
      }
      if (e.name == "application") {
        // D-INT-121: icon is a reference now; the round-tripped
        // value is the aapt2 "@0x..." form (see the w7 merged test).
        if (const AxmlAttribute* ic =
                e.find_attr(kAndroidNamespace, "icon"))
          icon = *ic;
        theme = e.attr_value(kAndroidNamespace, "theme");
      }
      for (const auto& c : e.children) walk(c);
    };
    walk(root);
    Check(feats.size() == 2 &&
              feats[0] == "android.hardware.bluetooth" &&
              feats[1] == "android.hardware.camera",
          "w7: uses-feature entries emitted sorted");
    Check(gles == "131072", "w7: glEsVersion emitted as int 131072");
    Check(icon.kind == AxmlAttribute::Kind::Reference &&
              icon.ref_value == 0x7f010002 &&
              icon.value == "@0x7f010002" && theme == "@style/Custom",
          "w7: decl icon/theme emitted");
    // Fragment-declared component wins over a merged one.
    ManifestDecl decl2 = BasicDecl();
    ManifestComponent merged;
    merged.kind = "activity";
    merged.name = "com.example.Second";
    merged.attributes = {{"android:name", "com.example.Second"},
                         {"android:exported", "false"}};
    decl2.components.push_back(merged);
    ManifestFragment frag;
    frag.node = "application";
    frag.content =
        "<activity android:name=\"com.example.Second\" "
        "android:exported=\"true\" />";
    decl2.fragments.push_back(frag);
    Diagnostics d3;
    std::vector<uint8_t> axml2 =
        generate_manifest_axml(decl2, IconBindings(), d3);
    Check(!axml2.empty() && !d3.has_errors(),
          "w7: fragment-vs-merged component generates");
    bool warned344 = false;
    for (const auto& item : d3.items())
      if (item.code == "MFT-344" &&
          item.level == Diagnostic::Level::Warning)
        warned344 = true;
    Check(warned344, "w7: fragment-vs-merged warns MFT-344");
    AxmlElement r2;
    Diagnostics d4;
    Check(read_axml(axml2, &r2, d4), "w7: fragment-vs-merged AXML parses");
    int count_second = 0;
    bool exported_true = false;
    std::function<void(const AxmlElement&)> walk2 =
        [&](const AxmlElement& e) {
          if (e.name == "activity" &&
              e.attr_value(kAndroidNamespace, "name") ==
                  "com.example.Second") {
            ++count_second;
            exported_true =
                e.attr_value(kAndroidNamespace, "exported") == "true";
          }
          for (const auto& c : e.children) walk2(c);
        };
    walk2(r2);
    Check(count_second == 1 && exported_true,
          "w7: fragment component emitted once (app wins)");
  }

  // 17. Stage 3 (W9): static <receiver> (MFT-345/346) + component
  // model completion (MFT-343 provider, MFT-347 authorities, MFT-348
  // exported value, C5 fragment coverage) + boolean attr typing.
  {
    auto recv_frag = [](const std::string& attrs,
                        const std::string& inner) {
      ManifestFragment frag;
      frag.node = "application";
      frag.content = "<receiver " + attrs + ">" + inner + "</receiver>";
      return frag;
    };
    auto gen = [](ManifestDecl decl, Diagnostics* d) {
      return generate_manifest_axml(decl, IconBindings(), *d);
    };
    // Positive golden: full static receiver generates; the node is in
    // the AXML with an absolute name, a real boolean exported=true,
    // and the intent-filter action.
    {
      ManifestDecl decl = BasicDecl();
      decl.fragments.push_back(recv_frag(
          "android:name=\"com.example.test.TieDirectReceiver\" "
          "android:exported=\"true\"",
          "<intent-filter><action "
          "android:name=\"android.intent.action.BOOT_COMPLETED\" />"
          "</intent-filter>"));
      Diagnostics d;
      std::vector<uint8_t> axml = gen(decl, &d);
      Check(!axml.empty() && !d.has_errors(),
            "w9: static receiver golden generates");
      AxmlElement root;
      Diagnostics d2;
      Check(read_axml(axml, &root, d2), "w9: static receiver AXML parses");
      bool found = false, exported_bool_true = false, action_ok = false;
      std::function<void(const AxmlElement&)> walk =
          [&](const AxmlElement& e) {
            if (e.name == "receiver" &&
                e.attr_value(kAndroidNamespace, "name") ==
                    "com.example.test.TieDirectReceiver") {
              found = true;
              for (const auto& a : e.attrs)
                if (a.name == "exported")
                  exported_bool_true =
                      a.kind == AxmlAttribute::Kind::Bool &&
                      a.int_value == 1;
              for (const auto& c : e.children) {
                if (c.name != "intent-filter") continue;
                for (const auto& f : c.children)
                  if (f.name == "action" &&
                      f.attr_value(kAndroidNamespace, "name") ==
                          "android.intent.action.BOOT_COMPLETED")
                    action_ok = true;
              }
            }
            for (const auto& c : e.children) walk(c);
          };
      walk(root);
      Check(found && exported_bool_true && action_ok,
            "w9: static receiver node in AXML (bool exported + action)");
    }
    // Relative name ".TieDirectReceiver" resolves to the package and
    // generates; the emitted name is absolute.
    {
      ManifestDecl decl = BasicDecl();
      decl.fragments.push_back(recv_frag(
          "android:name=\".TieDirectReceiver\" "
          "android:exported=\"false\"",
          "<intent-filter><action "
          "android:name=\"com.example.test.PING\" />"
          "</intent-filter>"));
      Diagnostics d;
      std::vector<uint8_t> axml = gen(decl, &d);
      bool absolute = false;
      if (!axml.empty()) {
        AxmlElement root;
        Diagnostics d2;
        if (read_axml(axml, &root, d2)) {
          std::function<void(const AxmlElement&)> walk =
              [&](const AxmlElement& e) {
                if (e.name == "receiver" &&
                    e.attr_value(kAndroidNamespace, "name") ==
                        "com.example.test.TieDirectReceiver")
                  absolute = true;
                for (const auto& c : e.children) walk(c);
              };
          walk(root);
        }
      }
      Check(!axml.empty() && !d.has_errors() && absolute,
            "w9: relative .TieDirectReceiver resolves + generates");
    }
    // MFT-345 negative 1: intent-filter present, exported missing.
    {
      ManifestDecl decl = BasicDecl();
      decl.fragments.push_back(recv_frag(
          "android:name=\"com.example.test.TieDirectReceiver\"",
          "<intent-filter><action "
          "android:name=\"android.intent.action.BOOT_COMPLETED\" />"
          "</intent-filter>"));
      Diagnostics d;
      Check(gen(decl, &d).empty() && HasCode(d, "MFT-345"),
            "w9: static receiver no exported -> MFT-345");
    }
    // MFT-345 negative 2: exported present, intent-filter missing.
    {
      ManifestDecl decl = BasicDecl();
      decl.fragments.push_back(recv_frag(
          "android:name=\"com.example.test.TieDirectReceiver\" "
          "android:exported=\"true\"",
          ""));
      Diagnostics d;
      Check(gen(decl, &d).empty() && HasCode(d, "MFT-345"),
            "w9: static receiver no intent-filter -> MFT-345");
    }
    // MFT-346: exported + filter present, but a foreign class.
    {
      ManifestDecl decl = BasicDecl();
      decl.fragments.push_back(recv_frag(
          "android:name=\"com.example.OtherRecv\" "
          "android:exported=\"true\"",
          "<intent-filter><action "
          "android:name=\"com.example.test.PING\" />"
          "</intent-filter>"));
      Diagnostics d;
      Check(gen(decl, &d).empty() && HasCode(d, "MFT-346"),
            "w9: static receiver foreign class -> MFT-346");
    }
    // MFT-346: relative foreign class.
    {
      ManifestDecl decl = BasicDecl();
      decl.fragments.push_back(recv_frag(
          "android:name=\".OtherRecv\" android:exported=\"true\"",
          "<intent-filter><action "
          "android:name=\"com.example.test.PING\" />"
          "</intent-filter>"));
      Diagnostics d;
      Check(gen(decl, &d).empty() && HasCode(d, "MFT-346"),
            "w9: static receiver relative foreign class -> MFT-346");
    }
    // collect_static_receivers: only the generated class is collected,
    // with exported + actions; a foreign receiver is not.
    {
      ManifestDecl decl = BasicDecl();
      decl.fragments.push_back(recv_frag(
          "android:name=\"com.example.test.TieDirectReceiver\" "
          "android:exported=\"true\"",
          "<intent-filter><action "
          "android:name=\"com.example.test.PING\" /><action "
          "android:name=\"com.example.test.PONG\" />"
          "</intent-filter>"));
      decl.fragments.push_back(recv_frag(
          "android:name=\"com.example.OtherRecv\" "
          "android:exported=\"true\"",
          "<intent-filter><action "
          "android:name=\"com.example.test.PING\" />"
          "</intent-filter>"));
      std::vector<StaticReceiverInfo> recvs =
          collect_static_receivers(decl, decl.package_name);
      Check(recvs.size() == 1 &&
                recvs[0].name == "com.example.test.TieDirectReceiver" &&
                recvs[0].exported == "true" && recvs[0].actions.size() == 2 &&
                recvs[0].actions[0] == "com.example.test.PING" &&
                recvs[0].actions[1] == "com.example.test.PONG",
            "w9: collect_static_receivers (generated only, actions)");
    }
    // MFT-343 now covers provider: intent-filter without exported.
    {
      ManifestDecl decl = BasicDecl();
      ManifestFragment frag;
      frag.node = "application";
      frag.content =
          "<provider android:name=\"com.example.Prov\" "
          "android:authorities=\"com.example.prov\">"
          "<intent-filter>"
          "<action android:name=\"com.example.OPEN\" />"
          "</intent-filter></provider>";
      decl.fragments.push_back(frag);
      Diagnostics d;
      Check(gen(decl, &d).empty() && HasCode(d, "MFT-343"),
            "w9: fragment provider + intent-filter, no exported -> MFT-343");
    }
    // Provider children: grant-uri-permission is allowed; junk is not.
    {
      ManifestDecl decl = BasicDecl();
      ManifestFragment frag;
      frag.node = "application";
      frag.content =
          "<provider android:name=\"com.example.Prov\" "
          "android:authorities=\"com.example.prov\" "
          "android:exported=\"false\">"
          "<grant-uri-permission android:pathPrefix=\"/x\" />"
          "<meta-data android:name=\"k\" android:value=\"v\" />"
          "</provider>";
      decl.fragments.push_back(frag);
      Diagnostics d;
      Check(!gen(decl, &d).empty() && !d.has_errors(),
            "w9: provider grant-uri-permission + meta-data ok");
    }
    {
      ManifestDecl decl = BasicDecl();
      ManifestFragment frag;
      frag.node = "application";
      frag.content =
          "<provider android:name=\"com.example.Prov\" "
          "android:authorities=\"com.example.prov\" "
          "android:exported=\"false\">"
          "<activity android:name=\"com.example.X\" />"
          "</provider>";
      decl.fragments.push_back(frag);
      Diagnostics d;
      Check(gen(decl, &d).empty() && HasCode(d, "MFT-301"),
            "w9: provider junk child -> MFT-301");
    }
    // MFT-347: provider without authorities.
    {
      ManifestDecl decl = BasicDecl();
      ManifestFragment frag;
      frag.node = "application";
      frag.content =
          "<provider android:name=\"com.example.Prov\" "
          "android:exported=\"false\" />";
      decl.fragments.push_back(frag);
      Diagnostics d;
      Check(gen(decl, &d).empty() && HasCode(d, "MFT-347"),
            "w9: provider no authorities -> MFT-347");
    }
    // MFT-306: intent-filter action without android:name (nested
    // inside a receiver — the pre-W9 code never validated nested
    // intent-filters at all).
    {
      ManifestDecl decl = BasicDecl();
      decl.fragments.push_back(recv_frag(
          "android:name=\"com.example.test.TieDirectReceiver\" "
          "android:exported=\"true\"",
          "<intent-filter><action /></intent-filter>"));
      Diagnostics d;
      Check(gen(decl, &d).empty() && HasCode(d, "MFT-306"),
            "w9: intent-filter action without name -> MFT-306");
    }
    // MFT-348: exported with a non-boolean value.
    {
      ManifestDecl decl = BasicDecl();
      ManifestFragment frag;
      frag.node = "application";
      frag.content =
          "<service android:name=\"com.example.Svc\" "
          "android:exported=\"yes\" />";
      decl.fragments.push_back(frag);
      Diagnostics d;
      Check(gen(decl, &d).empty() && HasCode(d, "MFT-348"),
            "w9: exported=yes -> MFT-348");
    }
    // Boolean typing: a fragment activity's exported="true" is
    // emitted as a real boolean (TypedArray.getBoolean only honors
    // TYPE_INT_BOOLEAN; a string "true" would read as false).
    {
      ManifestDecl decl = BasicDecl();
      ManifestFragment frag;
      frag.node = "application";
      frag.content =
          "<activity android:name=\"com.example.Second\" "
          "android:exported=\"true\" />";
      decl.fragments.push_back(frag);
      Diagnostics d;
      std::vector<uint8_t> axml = gen(decl, &d);
      bool bool_true = false;
      if (!axml.empty()) {
        AxmlElement root;
        Diagnostics d2;
        if (read_axml(axml, &root, d2)) {
          std::function<void(const AxmlElement&)> walk =
              [&](const AxmlElement& e) {
                if (e.name == "activity")
                  for (const auto& a : e.attrs)
                    if (a.name == "exported")
                      bool_true = a.kind == AxmlAttribute::Kind::Bool &&
                                  a.int_value == 1;
                for (const auto& c : e.children) walk(c);
              };
          walk(root);
        }
      }
      Check(!axml.empty() && !d.has_errors() && bool_true,
            "w9: fragment exported=true emitted as Bool");
    }
    // C5 fragment coverage: a fragment activity naming a nonexistent
    // class is now MFT-341 (pre-W9 it escaped the check entirely);
    // a fragment receiver naming the generated class passes when the
    // class is in carrier_classes.
    {
      auto check_input = [](ManifestDecl* decl) {
        ManifestCheckInput input;
        input.decl = decl;
        input.main_so_present = true;
        input.main_so_machine = 183;
        input.expected_abi = "arm64-v8a";
        input.bindings = &IconBindings();
        input.has_dex = false;
        return input;
      };
      {
        ManifestDecl decl = BasicDecl();
        ManifestFragment frag;
        frag.node = "application";
        frag.content = "<activity android:name=\"com.example.NoSuch\" />";
        decl.fragments.push_back(frag);
        Diagnostics d;
        ManifestCheckResult r =
            run_manifest_checks(check_input(&decl), d);
        Check(!r.ok && HasCode(d, "MFT-341"),
              "w9: C5 fragment unknown class -> MFT-341");
      }
      {
        ManifestDecl decl = BasicDecl();
        decl.carrier_classes = {"com/example/test/TieDirectReceiver"};
        ManifestFragment frag;
        frag.node = "application";
        frag.content =
            "<receiver android:name=\"com.example.test.TieDirectReceiver\" "
            "android:exported=\"true\">"
            "<intent-filter><action "
            "android:name=\"com.example.test.PING\" />"
            "</intent-filter></receiver>";
        decl.fragments.push_back(frag);
        Diagnostics d;
        Check(run_manifest_checks(check_input(&decl), d).ok,
              "w9: C5 fragment receiver in carrier_classes passes");
      }
    }
  }

  // 18. Stage 3 (W11): MFT-346 子类口径钉死、MFT-394 重复组件、
  // activity-alias 白名单、单段 authority 宽容。
  {
    auto recv_frag = [](const std::string& attrs,
                        const std::string& inner) {
      ManifestFragment frag;
      frag.node = "application";
      frag.content = "<receiver " + attrs + ">" + inner + "</receiver>";
      return frag;
    };
    auto gen = [](ManifestDecl decl, Diagnostics* d) {
      return generate_manifest_axml(decl, IconBindings(), *d);
    };
    // MFT-346 子类口径：设计写“或其子类”，实现按精确名执行。形似
    // 子类的派生名 TieDirectReceiverSub 仍报 MFT-346（钉死当前口径，
    // 不要擅自放宽为前缀匹配）。
    {
      ManifestDecl decl = BasicDecl();
      decl.fragments.push_back(recv_frag(
          "android:name=\"com.example.TieDirectReceiverSub\" "
          "android:exported=\"true\"",
          "<intent-filter><action "
          "android:name=\"com.example.test.PING\" />"
          "</intent-filter>"));
      Diagnostics d;
      Check(gen(decl, &d).empty() && HasCode(d, "MFT-346"),
            "w11: static receiver subclass-like name -> MFT-346");
    }
    // 同上，相对名 .TieDirectReceiverSub 同样 MFT-346。
    {
      ManifestDecl decl = BasicDecl();
      decl.fragments.push_back(recv_frag(
          "android:name=\".TieDirectReceiverSub\" "
          "android:exported=\"true\"",
          "<intent-filter><action "
          "android:name=\"com.example.test.PING\" />"
          "</intent-filter>"));
      Diagnostics d;
      Check(gen(decl, &d).empty() && HasCode(d, "MFT-346"),
            "w11: static receiver relative subclass-like -> MFT-346");
    }
    // MFT-394：同一 activity 声明两次 → 警告（非错误，清单仍生成），
    // 且两个节点都进清单（实现只警告不去重，见 manifest_gen.cpp）。
    {
      ManifestDecl decl = BasicDecl();
      for (int i = 0; i < 2; ++i) {
        ManifestFragment frag;
        frag.node = "application";
        frag.content =
            "<activity android:name=\"com.example.Second\" "
            "android:exported=\"true\" />";
        decl.fragments.push_back(frag);
      }
      Diagnostics d;
      std::vector<uint8_t> axml = gen(decl, &d);
      Check(!axml.empty() && !d.has_errors() && HasCode(d, "MFT-394"),
            "w11: duplicate activity -> MFT-394 warning, AXML still emits");
      int count = 0;
      if (!axml.empty()) {
        AxmlElement root;
        Diagnostics d2;
        if (read_axml(axml, &root, d2)) {
          std::function<void(const AxmlElement&)> walk =
              [&](const AxmlElement& e) {
                if (e.name == "activity" &&
                    e.attr_value(kAndroidNamespace, "name") ==
                        "com.example.Second")
                  ++count;
                for (const auto& c : e.children) walk(c);
              };
          walk(root);
        }
      }
      Check(count == 2, "w11: duplicate activity both nodes in AXML");
    }
    // activity-alias 不在白名单内 → MFT-301（W9 遗留的 C5 覆盖缺口）。
    {
      ManifestDecl decl = BasicDecl();
      ManifestFragment frag;
      frag.node = "application";
      frag.content =
          "<activity-alias android:name=\"com.example.Alias\" "
          "android:targetActivity=\"com.example.Second\" "
          "android:exported=\"true\" />";
      decl.fragments.push_back(frag);
      Diagnostics d;
      Check(gen(decl, &d).empty() && HasCode(d, "MFT-301"),
            "w11: activity-alias fragment -> MFT-301");
    }
    // 单段 authority 被接受（正向，钉死当前宽容口径；MFT-347 只查
    // 缺失/空，不查段数）。
    {
      ManifestDecl decl = BasicDecl();
      ManifestFragment frag;
      frag.node = "application";
      frag.content =
          "<provider android:name=\"com.example.Prov\" "
          "android:authorities=\"prov\" "
          "android:exported=\"false\" />";
      decl.fragments.push_back(frag);
      Diagnostics d;
      Check(!gen(decl, &d).empty() && !d.has_errors(),
            "w11: provider single-segment authority accepted");
    }
    // MFT-394 只跟踪 activity：同一 service 声明两次不警告（钉死
    // 当前口径；实现里 seen_activities 只记 activity 名）。
    {
      ManifestDecl decl = BasicDecl();
      for (int i = 0; i < 2; ++i) {
        ManifestFragment frag;
        frag.node = "application";
        frag.content =
            "<service android:name=\"com.example.Svc\" "
            "android:exported=\"false\" />";
        decl.fragments.push_back(frag);
      }
      Diagnostics d;
      std::vector<uint8_t> axml = gen(decl, &d);
      Check(!axml.empty() && !d.has_errors() && !HasCode(d, "MFT-394"),
            "w11: duplicate service -> no MFT-394");
    }
    // MFT-347：authorities 属性为空串同样报错（与缺失同码）。
    {
      ManifestDecl decl = BasicDecl();
      ManifestFragment frag;
      frag.node = "application";
      frag.content =
          "<provider android:name=\"com.example.Prov\" "
          "android:authorities=\"\" "
          "android:exported=\"false\" />";
      decl.fragments.push_back(frag);
      Diagnostics d;
      Check(gen(decl, &d).empty() && HasCode(d, "MFT-347"),
            "w11: provider empty authorities -> MFT-347");
    }
    // 多 authorities（逗号分隔）被接受（正向）。
    {
      ManifestDecl decl = BasicDecl();
      ManifestFragment frag;
      frag.node = "application";
      frag.content =
          "<provider android:name=\"com.example.Prov\" "
          "android:authorities=\"com.example.prov;com.example.prov2\" "
          "android:exported=\"false\" />";
      decl.fragments.push_back(frag);
      Diagnostics d;
      Check(!gen(decl, &d).empty() && !d.has_errors(),
            "w11: provider multiple authorities accepted");
    }
    // MFT-394：同一 activity 声明三次 → 警告，且三个节点都进清单。
    {
      ManifestDecl decl = BasicDecl();
      for (int i = 0; i < 3; ++i) {
        ManifestFragment frag;
        frag.node = "application";
        frag.content =
            "<activity android:name=\"com.example.Second\" "
            "android:exported=\"true\" />";
        decl.fragments.push_back(frag);
      }
      Diagnostics d;
      std::vector<uint8_t> axml = gen(decl, &d);
      Check(!axml.empty() && !d.has_errors() && HasCode(d, "MFT-394"),
            "w11: triple activity -> MFT-394 warning, AXML still emits");
      int count = 0;
      if (!axml.empty()) {
        AxmlElement root;
        Diagnostics d2;
        if (read_axml(axml, &root, d2)) {
          std::function<void(const AxmlElement&)> walk =
              [&](const AxmlElement& e) {
                if (e.name == "activity" &&
                    e.attr_value(kAndroidNamespace, "name") ==
                        "com.example.Second")
                  ++count;
                for (const auto& c : e.children) walk(c);
              };
          walk(root);
        }
      }
      Check(count == 3, "w11: triple activity all nodes in AXML");
    }
  }

  // 19. D-INT-88: theme must be a TYPE_REFERENCE, not a string.
  // PackageParser reads the theme with getResourceId, which returns 0
  // for a TYPE_STRING value, so a string "@android:style/..." was
  // ignored and the system default theme's title bar covered the
  // WebView content (V8). Framework styles now emit as references
  // (ids verified against API 35 android.jar + aapt2); app styles and
  // unknown framework names keep the string form.
  {
    auto theme_attr = [](const AxmlElement& root) {
      const AxmlAttribute* out = nullptr;
      std::function<void(const AxmlElement&)> walk =
          [&](const AxmlElement& e) {
            if (e.name == "application") {
              for (const auto& a : e.attrs)
                if (a.name == "theme") out = &a;
            }
            for (const auto& c : e.children) walk(c);
          };
      walk(root);
      return out == nullptr ? AxmlAttribute()
                            : *out;
    };
    auto gen_theme = [&](ManifestDecl decl) {
      Diagnostics d;
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, IconBindings(), d);
      if (axml.empty() || d.has_errors()) return AxmlAttribute();
      AxmlElement root;
      Diagnostics d2;
      if (!read_axml(axml, &root, d2)) return AxmlAttribute();
      return theme_attr(root);
    };
    // Default theme (empty decl.theme) -> Reference 0x01030007.
    {
      AxmlAttribute t = gen_theme(BasicDecl());
      Check(t.kind == AxmlAttribute::Kind::Reference &&
                t.ref_value == 0x01030007 &&
                t.value == "@android:style/Theme.NoTitleBar.Fullscreen",
            "dint88: default theme is TYPE_REFERENCE 0x01030007");
    }
    // Known framework theme -> Reference with its id.
    {
      ManifestDecl decl = BasicDecl();
      decl.theme = "@android:style/Theme.Light.NoTitleBar.Fullscreen";
      AxmlAttribute t = gen_theme(decl);
      Check(t.kind == AxmlAttribute::Kind::Reference &&
                t.ref_value == 0x0103000e &&
                t.value == "@android:style/Theme.Light.NoTitleBar.Fullscreen",
            "dint88: framework theme Light.NoTitleBar.Fullscreen is "
            "TYPE_REFERENCE 0x0103000e");
    }
    // Unknown framework theme -> string fallback (no crash).
    {
      ManifestDecl decl = BasicDecl();
      decl.theme = "@android:style/Theme.Foo";
      AxmlAttribute t = gen_theme(decl);
      Check(t.kind == AxmlAttribute::Kind::String &&
                t.value == "@android:style/Theme.Foo",
            "dint88: unknown framework theme falls back to string");
    }
    // App theme -> string (no resource table to resolve it to an id).
    {
      ManifestDecl decl = BasicDecl();
      decl.theme = "@style/Custom";
      AxmlAttribute t = gen_theme(decl);
      Check(t.kind == AxmlAttribute::Kind::String &&
                t.value == "@style/Custom",
            "dint88: app theme stays string");
    }
    // Direct AXML round-trip of a Reference attribute + lookups.
    {
      int32_t id = 0;
      Check(FrameworkStyleId("Theme.NoTitleBar.Fullscreen", &id) &&
                id == 0x01030007,
            "dint88: FrameworkStyleId NoTitleBar.Fullscreen");
      std::string nm;
      Check(FrameworkStyleName(0x01030007, &nm) &&
                nm == "@android:style/Theme.NoTitleBar.Fullscreen",
            "dint88: FrameworkStyleName 0x01030007");
      Check(!FrameworkStyleId("Theme.Foo", &id),
            "dint88: FrameworkStyleId unknown name returns false");
      Check(!FrameworkStyleName(0x01039999, &nm),
            "dint88: FrameworkStyleName unknown id returns false");
      AxmlElement root;
      root.name = "manifest";
      AxmlElement app;
      app.name = "application";
      app.attrs.push_back(AxmlAttribute::Reference(
          kAndroidNamespace, "theme",
          "@android:style/Theme.NoTitleBar.Fullscreen", 0x01030007));
      root.children.push_back(app);
      std::vector<uint8_t> bytes;
      Diagnostics d;
      Check(write_axml(root, &bytes, d) && !d.has_errors(),
            "dint88: Reference AXML writes");
      AxmlElement back;
      Diagnostics d2;
      Check(read_axml(bytes, &back, d2),
            "dint88: Reference AXML parses back");
      AxmlAttribute t = theme_attr(back);
      Check(t.kind == AxmlAttribute::Kind::Reference &&
                t.ref_value == 0x01030007 &&
                t.value == "@android:style/Theme.NoTitleBar.Fullscreen",
            "dint88: Reference AXML round-trips kind/id/name");
    }
  }

  // 20. D-INT-121: icon must be a TYPE_REFERENCE, not a string.
  // PackageParser reads the icon with getResourceId, which returns 0
  // for a TYPE_STRING value, so a string "@mipmap/ic_launcher" was
  // ignored and the launcher showed no icon. App icons resolve
  // through the pool, framework icons through the android.R tables,
  // "@0x..." through the AAR R.txt reverse lookup; unresolvable
  // references fail the build with MFT-351 (fail-closed, no string
  // fallback).
  {
    auto icon_attr = [](const AxmlElement& root) {
      const AxmlAttribute* out = nullptr;
      std::function<void(const AxmlElement&)> walk =
          [&](const AxmlElement& e) {
            if (e.name == "application") {
              for (const auto& a : e.attrs)
                if (a.name == "icon") out = &a;
            }
            for (const auto& c : e.children) walk(c);
          };
      walk(root);
      return out == nullptr ? AxmlAttribute()
                            : *out;
    };
    auto gen_icon = [&](ManifestDecl decl, const BindingTable& b,
                        Diagnostics* d_out) {
      Diagnostics d;
      std::vector<uint8_t> axml = generate_manifest_axml(decl, b, d);
      if (d_out != nullptr) *d_out = d;
      if (axml.empty() || d.has_errors()) return AxmlAttribute();
      AxmlElement root;
      Diagnostics d2;
      if (!read_axml(axml, &root, d2)) return AxmlAttribute();
      return icon_attr(root);
    };
    // Default icon (empty decl.icon) -> Reference 0x7f010000.
    // (Round-tripped value is the aapt2 "@0x..." form — the app
    // name is not in the pool, so read_axml cannot name it back;
    // the kind + id are what prove the reference.)
    {
      Diagnostics d;
      AxmlAttribute ic = gen_icon(BasicDecl(), IconBindings(), &d);
      Check(ic.kind == AxmlAttribute::Kind::Reference &&
                ic.ref_value == 0x7f010000 &&
                ic.value == "@0x7f010000",
            "dint121: default icon is TYPE_REFERENCE 0x7f010000");
    }
    // App icon -> Reference with the pool id.
    {
      ManifestDecl decl = BasicDecl();
      decl.icon = "@mipmap/custom";
      Diagnostics d;
      AxmlAttribute ic = gen_icon(decl, IconBindings(), &d);
      Check(ic.kind == AxmlAttribute::Kind::Reference &&
                ic.ref_value == 0x7f010002 &&
                ic.value == "@0x7f010002",
            "dint121: app icon @mipmap/custom is TYPE_REFERENCE "
            "0x7f010002");
    }
    // Framework mipmap icon -> Reference 0x010D0000.
    {
      ManifestDecl decl = BasicDecl();
      decl.icon = "@android:mipmap/sym_def_app_icon";
      Diagnostics d;
      AxmlAttribute ic = gen_icon(decl, IconBindings(), &d);
      Check(ic.kind == AxmlAttribute::Kind::Reference &&
                ic.ref_value == 0x010D0000 &&
                ic.value == "@android:mipmap/sym_def_app_icon",
            "dint121: framework icon @android:mipmap/sym_def_app_icon "
            "is TYPE_REFERENCE 0x010D0000");
    }
    // Framework drawable icon -> Reference 0x01080093.
    {
      ManifestDecl decl = BasicDecl();
      decl.icon = "@android:drawable/sym_def_app_icon";
      Diagnostics d;
      AxmlAttribute ic = gen_icon(decl, IconBindings(), &d);
      Check(ic.kind == AxmlAttribute::Kind::Reference &&
                ic.ref_value == 0x01080093 &&
                ic.value == "@android:drawable/sym_def_app_icon",
            "dint121: framework icon @android:drawable/sym_def_app_icon "
            "is TYPE_REFERENCE 0x01080093");
    }
    // Unknown app icon -> MFT-351, no manifest.
    {
      ManifestDecl decl = BasicDecl();
      decl.icon = "@mipmap/nope";
      Diagnostics d;
      AxmlAttribute ic = gen_icon(decl, IconBindings(), &d);
      Check(ic.kind == AxmlAttribute::Kind::String && d.has_errors() &&
                HasCode(d, "MFT-351"),
            "dint121: unknown app icon fails MFT-351");
    }
    // Non-reference form -> MFT-351.
    {
      ManifestDecl decl = BasicDecl();
      decl.icon = "ic_launcher";
      Diagnostics d;
      AxmlAttribute ic = gen_icon(decl, IconBindings(), &d);
      Check(ic.kind == AxmlAttribute::Kind::String && d.has_errors() &&
                HasCode(d, "MFT-351"),
            "dint121: bare icon name fails MFT-351");
    }
    // Unknown framework icon -> MFT-351.
    {
      ManifestDecl decl = BasicDecl();
      decl.icon = "@android:mipmap/nope";
      Diagnostics d;
      AxmlAttribute ic = gen_icon(decl, IconBindings(), &d);
      Check(ic.kind == AxmlAttribute::Kind::String && d.has_errors() &&
                HasCode(d, "MFT-351"),
            "dint121: unknown framework icon fails MFT-351");
    }
    // No pool at all -> MFT-351 (fail-closed).
    {
      BindingTable bare;
      Diagnostics d;
      AxmlAttribute ic = gen_icon(BasicDecl(), bare, &d);
      Check(ic.kind == AxmlAttribute::Kind::String && d.has_errors() &&
                HasCode(d, "MFT-351"),
            "dint121: no resource pool fails MFT-351");
    }
    // @0x old id -> R.txt reverse lookup -> pool final id.
    {
      std::string rtxt = "int mipmap lib_icon 0x7f020000\n";
      RTable table;
      Diagnostics rd;
      Check(RTable::LoadFromBytes(
                std::vector<uint8_t>(rtxt.begin(), rtxt.end()),
                "lib.aar", &table, rd) &&
                !rd.has_errors(),
            "dint121: R.txt parses for reverse lookup");
      BindingTable b;
      b.rtables.push_back(table);
      b.set_resource_pool(MakeIconPool());
      ManifestDecl decl = BasicDecl();
      decl.icon = "@0x7f020000";
      Diagnostics d;
      AxmlAttribute ic = gen_icon(decl, b, &d);
      Check(ic.kind == AxmlAttribute::Kind::Reference &&
                ic.ref_value == 0x7f010001 &&
                ic.value == "@0x7f010001",
            "dint121: @0x old id reverse-looks-up to 0x7f010001");
    }
    // @0x unknown old id -> MFT-351.
    {
      ManifestDecl decl = BasicDecl();
      decl.icon = "@0x7f099999";
      Diagnostics d;
      AxmlAttribute ic = gen_icon(decl, IconBindings(), &d);
      Check(ic.kind == AxmlAttribute::Kind::String && d.has_errors() &&
                HasCode(d, "MFT-351"),
            "dint121: unknown @0x old id fails MFT-351");
    }
    // Framework table lookups.
    {
      int32_t id = 0;
      Check(FrameworkMipmapId("sym_def_app_icon", &id) &&
                id == 0x010D0000,
            "dint121: FrameworkMipmapId sym_def_app_icon");
      std::string nm;
      Check(FrameworkMipmapName(0x010D0000, &nm) &&
                nm == "@android:mipmap/sym_def_app_icon",
            "dint121: FrameworkMipmapName 0x010D0000");
      Check(FrameworkDrawableId("sym_def_app_icon", &id) &&
                id == 0x01080093,
            "dint121: FrameworkDrawableId sym_def_app_icon");
      Check(FrameworkDrawableName(0x01080093, &nm) &&
                nm == "@android:drawable/sym_def_app_icon",
            "dint121: FrameworkDrawableName 0x01080093");
      Check(!FrameworkMipmapId("nope", &id),
            "dint121: FrameworkMipmapId unknown name returns false");
      Check(!FrameworkDrawableName(0x01089999, &nm),
            "dint121: FrameworkDrawableName unknown id returns false");
    }
  }

  printf("manifest: %d/%d passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
