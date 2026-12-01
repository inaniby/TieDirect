// Binding route unit tests (C route): ZIP enumeration on real AARs,
// class parsing, descriptors, duplicate-class rule, R.txt, .d.t
// validation, multi-release JARs, dependency expansion.
// Usage: test_binding [fixture-dir]
//   fixture-dir defaults to the Tiecode public repo dependency dir.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "binding/binding_table.h"
#include "binding/class_file.h"
#include "binding/dependency.h"
#include "binding/descriptor.h"
#include "binding/dt_parser.h"
#include "binding/dt_validator.h"
#include "binding/r_table.h"
#include "binding/zip_reader.h"
#include "common/crypto.h"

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
static bool ReadFileBytes(const std::string& path,
                          std::vector<uint8_t>* out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  *out = std::vector<uint8_t>(std::istreambuf_iterator<char>(f),
                              std::istreambuf_iterator<char>());
  return true;
}
static void WriteFileBytes(const std::string& path,
                           const std::vector<uint8_t>& data) {
  std::ofstream f(path, std::ios::binary);
  f.write(reinterpret_cast<const char*>(data.data()), data.size());
}

// CRC-32/IEEE (test-local; the ZIP writer must carry real CRCs or
// extraction rejects the entry with BND-104).
static uint32_t TestCrc32(const std::vector<uint8_t>& data) {
  static uint32_t table[256];
  static bool init = false;
  if (!init) {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k)
        c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
      table[i] = c;
    }
    init = true;
  }
  uint32_t crc = 0xFFFFFFFFu;
  for (uint8_t b : data) crc = table[(crc ^ b) & 0xFF] ^ (crc >> 8);
  return crc ^ 0xFFFFFFFFu;
}

// --- minimal ZIP writer (STORED entries only, for synthetic jars) ---
static void Put16(std::vector<uint8_t>* out, uint16_t v) {
  out->push_back(static_cast<uint8_t>(v & 0xFF));
  out->push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}
static void Put32(std::vector<uint8_t>* out, uint32_t v) {
  for (int i = 0; i < 4; ++i)
    out->push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}
static std::vector<uint8_t> MakeZip(
    const std::vector<std::pair<std::string, std::vector<uint8_t>>>&
        entries) {
  std::vector<uint8_t> buf;
  struct Off {
    uint32_t local;
  };
  std::vector<Off> offs;
  for (const auto& e : entries) {
    offs.push_back(Off{static_cast<uint32_t>(buf.size())});
    Put32(&buf, 0x04034b50u);
    Put16(&buf, 10);
    Put16(&buf, 0);
    Put16(&buf, 0);
    Put16(&buf, 0);
    Put16(&buf, 0);
    Put32(&buf, TestCrc32(e.second));
    Put32(&buf, static_cast<uint32_t>(e.second.size()));
    Put32(&buf, static_cast<uint32_t>(e.second.size()));
    Put16(&buf, static_cast<uint16_t>(e.first.size()));
    Put16(&buf, 0);
    buf.insert(buf.end(), e.first.begin(), e.first.end());
    buf.insert(buf.end(), e.second.begin(), e.second.end());
  }
  uint32_t cd_off = static_cast<uint32_t>(buf.size());
  for (size_t i = 0; i < entries.size(); ++i) {
    const auto& e = entries[i];
    Put32(&buf, 0x02014b50u);
    Put16(&buf, 20);
    Put16(&buf, 10);
    Put16(&buf, 0);
    Put16(&buf, 0);
    Put16(&buf, 0);
    Put16(&buf, 0);
    Put32(&buf, TestCrc32(e.second));
    Put32(&buf, static_cast<uint32_t>(e.second.size()));
    Put32(&buf, static_cast<uint32_t>(e.second.size()));
    Put16(&buf, static_cast<uint16_t>(e.first.size()));
    Put16(&buf, 0);
    Put16(&buf, 0);
    Put16(&buf, 0);
    Put16(&buf, 0);
    Put32(&buf, 0);
    Put32(&buf, offs[i].local);
    buf.insert(buf.end(), e.first.begin(), e.first.end());
  }
  uint32_t cd_size = static_cast<uint32_t>(buf.size()) - cd_off;
  Put32(&buf, 0x06054b50u);
  Put16(&buf, 0);
  Put16(&buf, 0);
  Put16(&buf, static_cast<uint16_t>(entries.size()));
  Put16(&buf, static_cast<uint16_t>(entries.size()));
  Put32(&buf, cd_size);
  Put32(&buf, cd_off);
  Put16(&buf, 0);
  return buf;
}

// --- minimal class file emitter: public class test/Foo, SourceFile ---
// Class files are big-endian (unlike ZIP, which is little-endian).
static void Put16Be(std::vector<uint8_t>* out, uint16_t v) {
  out->push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
  out->push_back(static_cast<uint8_t>(v & 0xFF));
}
static void Put32Be(std::vector<uint8_t>* out, uint32_t v) {
  for (int i = 3; i >= 0; --i)
    out->push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}
static std::vector<uint8_t> MakeMinimalClass(uint16_t major,
                                             const std::string& source_file) {
  std::vector<uint8_t> b;
  auto u16 = [&](uint16_t v) { Put16Be(&b, v); };
  auto u32 = [&](uint32_t v) { Put32Be(&b, v); };
  auto utf8 = [&](const std::string& s) {
    b.push_back(1);
    u16(static_cast<uint16_t>(s.size()));
    b.insert(b.end(), s.begin(), s.end());
  };
  u32(0xCAFEBABEu);
  u16(0);      // minor
  u16(major);  // major
  u16(8);      // constant_pool_count (7 entries)
  utf8("test/Foo");           // #1
  b.push_back(7);
  u16(1);  // #2 Class -> #1
  utf8("java/lang/Object");   // #3
  b.push_back(7);
  u16(3);  // #4 Class -> #3
  utf8("SourceFile");         // #5
  utf8(source_file);          // #6
  b.push_back(1);
  u16(2);  // #7 CONSTANT_Utf8 "??" -- unused, keeps pool shape stable
  b.push_back('?');
  b.push_back('?');
  u16(0x0021);  // access flags: public + super
  u16(2);       // this_class
  u16(4);       // super_class
  u16(0);       // interfaces
  u16(0);       // fields
  u16(0);       // methods
  u16(1);       // attributes
  u16(5);       // attribute_name_index (SourceFile)
  u32(2);       // attribute_length
  u16(6);       // sourcefile_index
  return b;
}

int main(int argc, char** argv) {
  std::string fixtures =
      argc > 1 ? argv[1]
               : "/home/hatch/workspace/tiecode-compiler-public/stdlibs/"
                 "安卓基本库/依赖库/androidx";
  std::string annotation_jar = fixtures + "/annotation-1.3.0.jar";
  std::string core_jar = fixtures + "/core-common-2.1.0.jar";
  std::string appcompat_aar = fixtures + "/appcompat-1.3.1.aar";

  // 0. Golden: the annotation jar's class list (sorted binary names).
  {
    Diagnostics d;
    BindingTable t = BindingTable::load({annotation_jar}, d);
    Check(!d.has_errors(), "golden: annotation jar loads clean");
    std::vector<std::string> names;
    // Re-derive the list via find_class over the golden entries.
    std::ifstream gf(fs::path(__FILE__).parent_path() /
                     "expected" / "annotation-1.3.0.jar.classes");
    std::string line;
    bool all_found = true;
    size_t count = 0;
    while (std::getline(gf, line)) {
      if (line.empty()) continue;
      ++count;
      if (t.find_class(line) == nullptr) all_found = false;
    }
    Check(all_found && count == 66 && t.size() == 66,
          "golden: annotation class list matches (66)");
  }

  // 1. ZIP enumeration on a real JAR.
  {
    std::vector<uint8_t> bytes;
    Diagnostics d;
    Check(ReadFileBytes(annotation_jar, &bytes), "zip: read annotation jar");
    ZipReader zr;
    Check(ZipReader::Open(bytes, annotation_jar, &zr, d),
          "zip: open annotation jar");
    size_t classes = 0;
    for (const auto& e : zr.entries())
      if (e.name.size() > 6 &&
          e.name.compare(e.name.size() - 6, 6, ".class") == 0)
        ++classes;
    Check(classes == 66, "zip: annotation jar has 66 classes");
    Check(zr.Find("androidx/annotation/AnyRes.class") != nullptr,
          "zip: find AnyRes.class");
  }

  // 2. ZIP enumeration on a real AAR.
  {
    std::vector<uint8_t> bytes;
    Diagnostics d;
    Check(ReadFileBytes(appcompat_aar, &bytes), "zip: read appcompat aar");
    ZipReader zr;
    Check(ZipReader::Open(bytes, appcompat_aar, &zr, d),
          "zip: open appcompat aar");
    Check(zr.Find("classes.jar") != nullptr, "zip: aar has classes.jar");
    Check(zr.Find("AndroidManifest.xml") != nullptr,
          "zip: aar has AndroidManifest.xml");
    Check(zr.Find("R.txt") != nullptr, "zip: aar has R.txt");
    std::vector<uint8_t> manifest_bytes;
    Check(zr.Extract("AndroidManifest.xml", &manifest_bytes, d) &&
              !manifest_bytes.empty() &&
              manifest_bytes[0] == '<',
          "zip: aar manifest is plain-text XML");
  }

  // 3. Class parse: real class from the annotation jar.
  {
    std::vector<uint8_t> jar;
    Diagnostics d;
    ReadFileBytes(annotation_jar, &jar);
    ZipReader zr;
    ZipReader::Open(jar, annotation_jar, &zr, d);
    std::vector<uint8_t> cls;
    Check(zr.Extract("androidx/annotation/AnyRes.class", &cls, d),
          "class: extract AnyRes.class");
    ParsedClass parsed;
    Check(ParseClassFile(cls, "annotation!AnyRes", &parsed, d),
          "class: parse AnyRes");
    Check(parsed.binary_name == "androidx/annotation/AnyRes",
          "class: binary name AnyRes");
    Check(parsed.major == 51 || parsed.major == 52,
          "class: major 51/52 accepted");
    Check((parsed.access_flags & 0x2000) != 0,
          "class: AnyRes is an annotation (ACC_ANNOTATION)");
  }

  // 4. Class parse: bad magic -> BND-101.
  {
    Diagnostics d;
    std::vector<uint8_t> bad = {0xDE, 0xAD, 0xBE, 0xEF, 0, 0, 0, 52};
    ParsedClass parsed;
    Check(!ParseClassFile(bad, "bad", &parsed, d) && HasCode(d, "BND-101"),
          "class: bad magic -> BND-101");
  }

  // 5. Class parse: major 60 -> BND-121; major 44 -> BND-122.
  {
    Diagnostics d;
    ParsedClass parsed;
    Check(!ParseClassFile(MakeMinimalClass(60, "Foo.java"), "m60", &parsed,
                          d) &&
              HasCode(d, "BND-121"),
          "class: major 60 -> BND-121");
    Diagnostics d2;
    Check(!ParseClassFile(MakeMinimalClass(44, "Foo.java"), "m44", &parsed,
                          d2) &&
              HasCode(d2, "BND-122"),
          "class: major 44 -> BND-122");
    Diagnostics d3;
    Check(ParseClassFile(MakeMinimalClass(52, "Foo.java"), "m52", &parsed,
                         d3) &&
              parsed.binary_name == "test/Foo",
          "class: synthetic major 52 parses");
  }

  // 6. Descriptor parsing.
  {
    std::vector<JvmTypeRef> params;
    JvmTypeRef ret;
    std::string derr;
    Check(ParseMethodDescriptor(
              "(ILjava/lang/String;[I)Ljava/util/List;", &params, &ret,
              &derr),
          "descriptor: method parses");
    Check(params.size() == 3 && params[0].kind == JvmTypeRef::Kind::Int &&
              params[1].kind == JvmTypeRef::Kind::Object &&
              params[2].kind == JvmTypeRef::Kind::Array,
          "descriptor: param kinds I/Object/Array");
    Check(ret.kind == JvmTypeRef::Kind::Object, "descriptor: return Object");
    JvmTypeRef t;
    Check(!ParseFieldDescriptor("X", &t, &derr),
          "descriptor: 'X' rejected");
    Check(ParseFieldDescriptor("[[Ljava/lang/String;", &t, &derr) &&
              t.kind == JvmTypeRef::Kind::Array,
          "descriptor: array-of-object field");
    std::string erased;
    Check(EraseSignature("Ljava/util/List<Ljava/lang/String;>;", &erased,
                       &derr) &&
              erased == "Ljava/util/List;",
          "descriptor: generic signature erased");
    Check(EraseSignature("<T:Landroid/view/View;>(I)TT;", &erased, &derr) &&
              erased == "(I)Landroid/view/View;",
          "descriptor: type variable erases to its bound");
    Check(EraseSignature(
              "()Landroidx/arch/core/internal/SafeIterableMap<TK;TV;>"
              ".IteratorWithAdditions;",
              &erased, &derr) &&
              erased ==
                  "()Landroidx/arch/core/internal/SafeIterableMap$"
                  "IteratorWithAdditions;",
          "descriptor: inner-class suffix erases to $");
  }

  // 7. Duplicate class: identical bytes dedup; different bytes -> BND-131.
  {
    Diagnostics d;
    BindingTable t = BindingTable::load({annotation_jar, annotation_jar}, d);
    Check(!d.has_errors() && t.size() == 66,
          "binding: same jar twice dedups to 66 classes");
    Check(t.find_class("androidx/annotation/AnyRes") != nullptr,
          "binding: find_class AnyRes");
    // Two jars with the same class name, different bytes.
    fs::path tmp = fs::temp_directory_path() / "tiedirect-test-dup";
    fs::create_directories(tmp);
    std::string jar1 = (tmp / "a.jar").string();
    std::string jar2 = (tmp / "b.jar").string();
    WriteFileBytes(jar1, MakeZip({{"test/Foo.class",
                                   MakeMinimalClass(52, "Foo.java")}}));
    WriteFileBytes(jar2, MakeZip({{"test/Foo.class",
                                   MakeMinimalClass(52, "Bar.java")}}));
    Diagnostics d2;
    BindingTable t2 = BindingTable::load({jar1, jar2}, d2);
    Check(d2.has_errors() && HasCode(d2, "BND-131"),
          "binding: different bytes same class -> BND-131");
    fs::remove_all(tmp);
  }

  // 8. Binding load of a real AAR: classes + R.txt.
  {
    Diagnostics d;
    BindingTable t = BindingTable::load({appcompat_aar}, d);
    Check(!d.has_errors(), "binding: appcompat aar loads clean");
    Check(t.size() >= 342, "binding: appcompat has >=342 classes");
    Check(t.find_class("androidx/appcompat/app/AppCompatActivity") !=
              nullptr,
          "binding: find AppCompatActivity");
    Check(!t.rtables.empty() && t.rtables[0].entries.size() == 1682,
          "binding: appcompat R.txt has 1682 entries");
    const ResourceEntry* e = t.rtables[0].Find("anim", "abc_fade_in");
    Check(e != nullptr && e->values.size() == 1 && e->values[0] == 0,
          "binding: R.txt abc_fade_in == 0x0");
  }

  // 9. R.txt: bad line -> BND-151; bad value -> BND-152.
  {
    Diagnostics d;
    RTable rt;
    std::string bad = "int anim abc_fade_in 0x0\ngarbage line\n";
    Check(!RTable::LoadFromBytes(
              std::vector<uint8_t>(bad.begin(), bad.end()), "x.aar", &rt,
              d) &&
              HasCode(d, "BND-151"),
          "rtable: bad line -> BND-151");
    Diagnostics d2;
    std::string bad2 = "int anim abc_fade_in 0xZZ\n";
    Check(!RTable::LoadFromBytes(
              std::vector<uint8_t>(bad2.begin(), bad2.end()), "x.aar", &rt,
              d2) &&
              HasCode(d2, "BND-152"),
          "rtable: bad int value -> BND-152");
    Diagnostics d3;
    std::string ok = "int[] styleable Foo { 0x1, 0x2 }\n";
    Check(RTable::LoadFromBytes(
              std::vector<uint8_t>(ok.begin(), ok.end()), "x.aar", &rt, d3) &&
              rt.entries.size() == 1 && rt.entries[0].values.size() == 2,
          "rtable: int[] line parses");
  }

  // 10. .d.t validation: positive + negative + R5 + syntax error.
  {
    // Pick a real method from core-common for the positive case.
    Diagnostics d;
    BindingTable t = BindingTable::load({core_jar}, d);
    Check(!d.has_errors() && t.size() == 9,
          "dt: core-common loads (9 classes)");
    const ClassRecord* cls = nullptr;
    const MethodInfo* meth = nullptr;
    // Find a class with a usable public method.
    static const char* kCandidates[] = {
        "androidx/arch/core/internal/SafeIterableMap",
        "androidx/arch/core/internal/FastSafeIterableMap"};
    for (const char* name : kCandidates) {
      cls = t.find_class(name);
      if (cls == nullptr) continue;
      for (const auto& m : cls->methods) {
        if (m.is_constructor || m.is_static_init) continue;
        if ((m.access_flags & 0x0001) == 0) continue;  // public only
        meth = &m;
        break;
      }
      if (meth != nullptr) break;
    }
    Check(cls != nullptr && meth != nullptr,
          "dt: found a real method to declare");
    if (cls != nullptr && meth != nullptr) {
      // Build the @TiecodeMethod signature from the real descriptor.
      std::string desc = meth->descriptor;  // "(...)R"
      size_t rp = desc.find(')');
      std::string params = desc.substr(1, rp - 1);
      std::string ret = desc.substr(rp + 1);
      // Split params into individual descriptors.
      std::vector<std::string> parts;
      for (size_t i = 0; i < params.size();) {
        size_t j = i;
        while (j < params.size() && params[j] == '[') ++j;
        if (j < params.size() && params[j] == 'L')
          j = params.find(';', j) + 1;
        else
          ++j;
        parts.push_back(params.substr(i, j - i));
        i = j;
      }
      // Convert raw descriptor fragments to the spellings
      // DtTypeToDescriptor accepts (binary names / base letters /
      // T[] arrays).
      auto to_type_name = [](const std::string& frag) {
        std::string f = frag;
        int dims = 0;
        while (!f.empty() && f[0] == '[') {
          ++dims;
          f = f.substr(1);
        }
        std::string base;
        if (f.size() >= 2 && f[0] == 'L' && f.back() == ';')
          base = f.substr(1, f.size() - 2);
        else
          base = f;
        for (int i = 0; i < dims; ++i) base += "[]";
        return base;
      };
      std::string sig_params;
      for (size_t i = 0; i < parts.size(); ++i) {
        if (i) sig_params += ", ";
        sig_params += to_type_name(parts[i]);
      }
      std::string sig_ret = to_type_name(ret);
      std::string dt_text = "@指代类(\"" + cls->binary_name + "\")\n";
      dt_text += "类 测试类\n";
      dt_text += "  @TiecodeMethod(\"" + meth->name + "(" + sig_params +
                 "): " + sig_ret + "\")\n";
      dt_text += "  方法 测试方法()\n";
      Diagnostics dv;
      Check(validate_dt_text(dt_text, "test.d.t", t, dv) && !dv.has_errors(),
            "dt: positive case validates");
      Check(t.find_class("测试类") != nullptr,
            "dt: Chinese class name indexed");
      // Negative: wrong method name.
      std::string bad_text = dt_text;
      size_t at = bad_text.find(meth->name + "(");
      bad_text.replace(at, meth->name.size(), "不存在的方法");
      Diagnostics dv2;
      Check(!validate_dt_text(bad_text, "bad.d.t", t, dv2) &&
                HasCode(dv2, "DT-211"),
            "dt: wrong method name -> DT-211");
      // R5: constructor declaration.
      std::string ctor_text = "@指代类(\"" + cls->binary_name +
                              "\")\n类 测试类二\n  方法 创建()\n";
      Diagnostics dv3;
      Check(!validate_dt_text(ctor_text, "ctor.d.t", t, dv3) &&
                HasCode(dv3, "DT-214"),
            "dt: constructor declaration -> DT-214");
      // Syntax error.
      Diagnostics dv4;
      Check(!validate_dt_text("这不是合法的声明行\n", "syn.d.t", t, dv4) &&
                HasCode(dv4, "DT-220"),
            "dt: garbage line -> DT-220");
    }
  }

  // 11. Multi-release JAR: versioned entry wins over the root entry.
  {
    fs::path tmp = fs::temp_directory_path() / "tiedirect-test-mr";
    fs::create_directories(tmp);
    std::string mr_jar = (tmp / "mr.jar").string();
    // A real MR-JAR declares Multi-Release in its manifest; without
    // it the loader ignores versions/ entries (BND-193).
    std::vector<uint8_t> mf = {'M', 'a', 'n', 'i', 'f', 'e', 's', 't', '-',
                               'V', 'e', 'r', 's', 'i', 'o', 'n', ':', ' ',
                               '1', '.', '0', '\r', '\n', 'M', 'u', 'l',
                               't', 'i', '-', 'R', 'e', 'l', 'e', 'a', 's',
                               'e', ':', ' ', 't', 'r', 'u', 'e', '\r',
                               '\n'};
    WriteFileBytes(mr_jar, MakeZip({
                              {"META-INF/MANIFEST.MF", mf},
                              {"test/Foo.class",
                               MakeMinimalClass(51, "Foo.java")},
                              {"META-INF/versions/8/test/Foo.class",
                               MakeMinimalClass(52, "Foo.java")},
                              {"META-INF/versions/9/test/Foo.class",
                               MakeMinimalClass(52, "Foo9.java")},
                          }));
    Diagnostics d;
    BindingTable t = BindingTable::load({mr_jar}, d);
    const ClassRecord* rec = t.find_class("test/Foo");
    Check(!d.has_errors() && rec != nullptr && !rec->sources.empty() &&
              rec->sources[0].major == 52 &&
              rec->sources[0].mr_version == 8,
          "binding: MR-JAR picks largest N<=8 (versions/8, major 52)");
    Check(HasCode(d, "BND-194"),
          "binding: versions/9 entry skipped with BND-194 warning");
    fs::remove_all(tmp);
  }

  // 12. Dependency declarations: parse + directory expansion.
  {
    Diagnostics d;
    DependencyDecl decl;
    Check(ParseDependencyDecl("@外部依赖库(\"androidx\", 不打包=真)",
                              fixtures, "app.t", 1, &decl, d) &&
              decl.resolved_path == fixtures + "/androidx" &&
              !decl.packaged,
          "dep: parse annotation with 不打包");
    Diagnostics d2;
    Check(!ParseDependencyDecl("@外部依赖库(123)", fixtures, "app.t", 1,
                               &decl, d2) &&
              HasCode(d2, "BND-140"),
          "dep: malformed annotation -> BND-140");
    fs::path tmp = fs::temp_directory_path() / "tiedirect-test-deps";
    fs::create_directories(tmp);
    WriteFileBytes((tmp / "b.jar").string(), {});
    WriteFileBytes((tmp / "a.aar").string(), {});
    WriteFileBytes((tmp / "c.txt").string(), {});
    DependencyDecl dir_decl;
    dir_decl.raw_path = tmp.string();
    dir_decl.resolved_path = tmp.string();
    dir_decl.packaged = true;
    std::vector<std::string> paths;
    std::vector<bool> packaged;
    std::vector<std::vector<std::string>> exclusions;
    Diagnostics d3;
    Check(ExpandDependencies({dir_decl}, &paths, &packaged, &exclusions,
                             d3) &&
              paths.size() == 2 &&
              paths[0] == (tmp / "a.aar").string() &&
              paths[1] == (tmp / "b.jar").string(),
          "dep: directory expands in dictionary order");
    DependencyDecl missing;
    missing.raw_path = "/nonexistent-xyz";
    missing.resolved_path = "/nonexistent-xyz";
    Diagnostics d4;
    Check(!ExpandDependencies({missing}, &paths, &packaged, &exclusions,
                              d4) &&
              HasCode(d4, "BND-142"),
          "dep: missing path -> BND-142");
    fs::remove_all(tmp);
  }

  printf("binding: %d/%d passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
