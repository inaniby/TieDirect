// Manifest route unit tests (C route): capability table, AXML
// round-trip, manifest generation (golden), fragment whitelist,
// constant substitution, checks C1-C9.
// Usage: test_manifest [--regen-golden]
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <fstream>
#include <string>
#include <vector>

#include "binding/binding_table.h"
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

// D-INT-21: decode the AXML string pool (UTF-16) to find a string's
// pool index, and read the resource-map (0x0180) entry at that index.
// The map is indexed by pool index; framework IDs come from AOSP
// public.xml (name 0x01010003, hasCode 0x0101000c, configChanges
// 0x0101001f); non-attribute strings map to 0.
static uint16_t TestRd16(const std::vector<uint8_t>& b, size_t off) {
  return static_cast<uint16_t>(b[off] | (b[off + 1] << 8));
}
static uint32_t TestRd32(const std::vector<uint8_t>& b, size_t off) {
  return static_cast<uint32_t>(b[off]) | (static_cast<uint32_t>(b[off + 1]) << 8) |
         (static_cast<uint32_t>(b[off + 2]) << 16) |
         (static_cast<uint32_t>(b[off + 3]) << 24);
}
static int TestPoolIndex(const std::vector<uint8_t>& b,
                         const std::string& want) {
  if (b.size() < 36 || TestRd16(b, 8) != 0x0001) return -1;
  uint32_t count = TestRd32(b, 16);
  uint32_t strings_start = TestRd32(b, 28);
  for (uint32_t i = 0; i < count; ++i) {
    uint32_t off = TestRd32(b, 36 + 4 * i);
    size_t p = 8 + strings_start + off;
    if (p + 2 > b.size()) return -1;
    uint32_t len = TestRd16(b, p);
    size_t hdr = 2;
    if ((len & 0x8000) != 0) {
      len = ((len & 0x7FFF) << 16) | TestRd16(b, p + 2);
      hdr = 4;
    }
    std::string s;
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
      if (idx < 0 || static_cast<uint32_t>(idx) >= n) return false;
      *entry = TestRd32(b, pos + hdr + 4 * idx);
      return true;
    }
    pos += sz;
  }
  return false;
}

// Recursive tree dump for the golden comparison.
static void DumpTree(const AxmlElement& e, int depth, std::string* out) {
  for (int i = 0; i < depth; ++i) *out += "  ";
  *out += e.name;
  for (const auto& a : e.attrs) {
    *out += " ";
    if (!a.ns_uri.empty()) *out += "android:";
    *out += a.name + "=" + a.value;
  }
  *out += "\n";
  for (const auto& c : e.children) DumpTree(c, depth + 1, out);
}

// An empty binding table (load of an empty archive list).
static const BindingTable& EmptyBindings() {
  static Diagnostics d;
  static BindingTable t = BindingTable::load({}, d);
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

  // 3. Manifest generation golden (node/attribute dump).
  {
    Diagnostics d;
    std::vector<uint8_t> axml = generate_manifest_axml(BasicDecl(), EmptyBindings(), d);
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
          generate_manifest_axml(decl, EmptyBindings(), d);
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
          generate_manifest_axml(decl, EmptyBindings(), d);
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
          generate_manifest_axml(decl, EmptyBindings(), d);
      Check(axml.empty() && HasCode(d, "MFT-307"),
            "carrier: fragment redeclaring carrier main -> MFT-307");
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
    std::vector<uint8_t> axml = generate_manifest_axml(decl, EmptyBindings(), d);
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
    Check(generate_manifest_axml(decl, EmptyBindings(), d).empty() &&
              HasCode(d, "MFT-301"),
          "frag: activity at manifest mount -> MFT-301");
    ManifestDecl decl2 = BasicDecl();
    ManifestFragment frag2;
    frag2.node = "application";
    frag2.content = "<activity android:name=\"com.example.Second\" />";
    decl2.fragments.push_back(frag2);
    Diagnostics d2;
    std::vector<uint8_t> axml = generate_manifest_axml(decl2, EmptyBindings(), d2);
    Check(!axml.empty() && !d2.has_errors(),
          "frag: activity at application mount accepted");
  }

  // 6. Unknown capability -> CLI-011.
  {
    ManifestDecl decl = BasicDecl();
    decl.capabilities = {"fly-to-the-moon"};
    Diagnostics d;
    Check(generate_manifest_axml(decl, EmptyBindings(), d).empty() &&
              HasCode(d, "CLI-011"),
          "gen: unknown capability -> CLI-011");
  }

  // 7. minSdk > targetSdk -> MFT-311.
  {
    ManifestDecl decl = BasicDecl();
    decl.min_sdk = 30;
    decl.target_sdk = 26;
    Diagnostics d;
    Check(generate_manifest_axml(decl, EmptyBindings(), d).empty() &&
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
        generate_manifest_axml(decl, EmptyBindings(), params, d);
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
    Check(generate_manifest_axml(decl, EmptyBindings(), d3).empty() &&
              HasCode(d3, "MFT-305"),
          "gen: unknown ${...} -> MFT-305");
  }

  // 9. Checks C1-C9 on the generated manifest.
  {
    Diagnostics d;
    std::vector<uint8_t> axml =
        generate_manifest_axml(BasicDecl(), EmptyBindings(), d);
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

  printf("manifest: %d/%d passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
