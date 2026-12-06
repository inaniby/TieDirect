// Binding route unit tests (C route): ZIP enumeration on real AARs,
// class parsing, descriptors, duplicate-class rule, R.txt, .d.t
// validation, multi-release JARs, dependency expansion.
// Usage: test_binding [fixture-dir]
//   fixture-dir defaults to the Tiecode public repo dependency dir.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "binding/android_jar.h"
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

static std::vector<uint8_t> MakeMinimalClassNamed(
    const std::string& binary_name, const std::string& super_name,
    const std::string& source_file) {
  // Same pool shape as MakeMinimalClass, with parameterised this/super.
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
  u16(52);     // major
  u16(8);      // constant_pool_count (7 entries)
  utf8(binary_name);  // #1
  b.push_back(7);
  u16(1);  // #2 Class -> #1
  utf8(super_name);  // #3
  b.push_back(7);
  u16(3);  // #4 Class -> #3
  utf8("SourceFile");  // #5
  utf8(source_file);   // #6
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
    // W9: empty class bound (`::`) erases to the first interface bound
    // (JLS §4.4 leftmost bound); class-level type variables erase via
    // outer bounds. Both cases failed as BND-118 on the real
    // android.jar before the fix (38 + 27 classes).
    {
      std::string erased2, err2;
      Check(EraseSignature(
                "<T::Landroid/os/Parcelable;>(Ljava/lang/String;)TT;",
                &erased2, &err2) &&
                erased2 == "(Ljava/lang/String;)Landroid/os/Parcelable;",
            "descriptor: empty class bound erases to first interface "
            "bound");
      std::map<std::string, std::string> outer;
      outer["E"] = "Ljava/lang/Throwable;";
      Check(EraseSignatureWithOuter("(TE;)V", outer, &erased2, &err2) &&
                erased2 == "(Ljava/lang/Throwable;)V",
            "descriptor: class-level type var erases to its bound");
      std::map<std::string, std::string> bounds;
      Check(ParseTypeVarBounds(
                "<E:Ljava/lang/Throwable;>Ljava/lang/Object;", &bounds,
                &err2) &&
                bounds.size() == 1 &&
                bounds["E"] == "Ljava/lang/Throwable;",
            "descriptor: class type params parsed");
      Check(ParseTypeVarBounds(
                "<T::Landroid/os/Parcelable;>Ljava/lang/Object;", &bounds,
                &err2) &&
                bounds["T"] == "Landroid/os/Parcelable;",
            "descriptor: class type param with empty class bound");
      Check(ParseTypeVarBounds("Ljava/lang/Object;", &bounds, &err2) &&
                bounds.empty(),
            "descriptor: non-generic class signature has no type params");
    }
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
      // D-INT-100：`@指代类` 类路径分隔符从 `/` 改为 `.`。
      std::string dotted_name = cls->binary_name;
      std::replace(dotted_name.begin(), dotted_name.end(), '/', '.');
      std::string dt_text = "@指代类(\"" + dotted_name + "\")\n";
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
      std::string ctor_text = "@指代类(\"" + dotted_name +
                              "\")\n类 测试类二\n  方法 创建()\n";
      Diagnostics dv3;
      Check(!validate_dt_text(ctor_text, "ctor.d.t", t, dv3) &&
                HasCode(dv3, "DT-214"),
            "dt: constructor declaration -> DT-214");
      // D-INT-100 负向：`.d.t` 里 `@指代类` 类路径用 `/` 分隔 → DT-233。
      std::string slash_text =
          "@指代类(\"" + cls->binary_name + "\")\n类 测试类三\n";
      Diagnostics dv_slash;
      Check(!validate_dt_text(slash_text, "slash.d.t", t, dv_slash) &&
                HasCode(dv_slash, "DT-233"),
            "dt: ref-class slash form -> DT-233");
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

  // 13. Platform android.jar discovery (design §1.2.7, W9).
  // Order: --android-jar > TIECC_ANDROID_JAR > $ANDROID_HOME/platforms/
  // android-<minSdk>/android.jar > fallback. The first two are
  // authoritative (missing file -> BND-133, no fallthrough); the last
  // two are ambient (missing file -> move on).
  {
    fs::path tmp = fs::temp_directory_path() / "tiedirect-test-w9-disc";
    fs::create_directories(tmp);
    std::string explicit_jar = (tmp / "explicit.jar").string();
    std::string env_jar = (tmp / "env.jar").string();
    std::string home_jar =
        (tmp / "ahome" / "platforms" / "android-26" / "android.jar").string();
    std::string fallback_jar = (tmp / "fallback.jar").string();
    fs::create_directories(fs::path(home_jar).parent_path());
    for (const auto& p : {explicit_jar, env_jar, home_jar, fallback_jar}) {
      std::ofstream f(p, std::ios::binary);
      f << "x";
    }
    const char* old_env = std::getenv("TIECC_ANDROID_JAR");
    std::string saved_env = old_env == nullptr ? "" : old_env;
    bool had_env = old_env != nullptr;
    const char* old_home = std::getenv("ANDROID_HOME");
    std::string saved_home = old_home == nullptr ? "" : old_home;
    bool had_home = old_home != nullptr;
    auto restore_env = [&]() {
      if (had_env)
        ::setenv("TIECC_ANDROID_JAR", saved_env.c_str(), 1);
      else
        ::unsetenv("TIECC_ANDROID_JAR");
      if (had_home)
        ::setenv("ANDROID_HOME", saved_home.c_str(), 1);
      else
        ::unsetenv("ANDROID_HOME");
    };
    // (a) explicit wins over env.
    ::setenv("TIECC_ANDROID_JAR", env_jar.c_str(), 1);
    ::setenv("ANDROID_HOME", (tmp / "ahome").string().c_str(), 1);
    {
      Diagnostics d;
      AndroidJarOptions o;
      o.explicit_path = explicit_jar;
      o.fallback_path = fallback_jar;
      Check(FindAndroidJar(o, d) == explicit_jar && !d.has_errors(),
            "android-jar: explicit --android-jar wins over env");
    }
    // (b) explicit missing -> BND-133, no fallthrough to a good env jar.
    {
      Diagnostics d;
      AndroidJarOptions o;
      o.explicit_path = (tmp / "no-such.jar").string();
      o.fallback_path = fallback_jar;
      Check(FindAndroidJar(o, d).empty() && HasCode(d, "BND-133"),
            "android-jar: missing explicit path -> BND-133, no fallthrough");
    }
    // (c) env wins over ANDROID_HOME + fallback.
    {
      Diagnostics d;
      AndroidJarOptions o;
      o.fallback_path = fallback_jar;
      Check(FindAndroidJar(o, d) == env_jar && !d.has_errors(),
            "android-jar: TIECC_ANDROID_JAR wins over ANDROID_HOME");
    }
    // (d) env set but missing -> BND-133, no fallthrough to a good
    // ANDROID_HOME jar.
    ::setenv("TIECC_ANDROID_JAR", (tmp / "no-such-env.jar").string().c_str(),
             1);
    {
      Diagnostics d;
      AndroidJarOptions o;
      o.fallback_path = fallback_jar;
      Check(FindAndroidJar(o, d).empty() && HasCode(d, "BND-133"),
            "android-jar: missing TIECC_ANDROID_JAR -> BND-133, no "
            "fallthrough");
    }
    // (e) ANDROID_HOME/platforms/android-26/android.jar.
    ::unsetenv("TIECC_ANDROID_JAR");
    {
      Diagnostics d;
      AndroidJarOptions o;
      o.min_sdk = 26;
      o.fallback_path = (tmp / "no-such-fallback.jar").string();
      Check(FindAndroidJar(o, d) == home_jar && !d.has_errors(),
            "android-jar: ANDROID_HOME android-26 found");
    }
    // (f) fallback last resort.
    ::setenv("ANDROID_HOME", (tmp / "no-such-home").string().c_str(), 1);
    {
      Diagnostics d;
      AndroidJarOptions o;
      o.fallback_path = fallback_jar;
      Check(FindAndroidJar(o, d) == fallback_jar && !d.has_errors(),
            "android-jar: fallback path found");
    }
    // (g) nothing anywhere -> BND-133.
    {
      Diagnostics d;
      AndroidJarOptions o;
      o.fallback_path = (tmp / "no-such-fallback.jar").string();
      Check(FindAndroidJar(o, d).empty() && HasCode(d, "BND-133"),
            "android-jar: nothing found -> BND-133");
    }
    restore_env();
    fs::remove_all(tmp);
  }

  // 14. Platform signatures vs the real android.jar (design §3.3).
  // Default jar path: argv[2] if given, else the design fallback
  // $HOME/workspace/aster-tiecode-plugin/tools/android.jar.
  std::string android_jar =
      argc > 2 ? argv[2]
               : (std::string(std::getenv("HOME") == nullptr
                                  ? ""
                                  : std::getenv("HOME")) +
                  "/workspace/aster-tiecode-plugin/tools/android.jar");
  {
    size_t sig_count = 0;
    const PlatformSignature* sigs = platform_signatures(&sig_count);
    Check(sig_count == 9, "platform: signature table has 9 rows");
    size_t in_jar = 0;
    for (size_t i = 0; i < sig_count; ++i)
      if (sigs[i].in_platform_jar) ++in_jar;
    Check(in_jar == 8, "platform: 8 rows live in android.jar");
    Check(std::string(sigs[8].class_name) == "<app>/TieDirectReceiver" &&
              std::string(sigs[8].method_name) == "<init>" &&
              std::string(sigs[8].descriptor) == "()V" &&
              !sigs[8].in_platform_jar,
          "platform: row 9 is the carrier TieDirectReceiver.<init>()V");
    Check(fs::is_regular_file(android_jar),
          "platform: android.jar exists at " + android_jar);
  }
  if (fs::is_regular_file(android_jar)) {
    auto t0 = std::chrono::steady_clock::now();
    Diagnostics d;
    BindingTable t = BindingTable::load({android_jar}, d);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now() - t0)
                  .count();
    printf("platform: android.jar full load took %lld ms\n",
           static_cast<long long>(ms));
    Check(!d.has_errors(), "platform: android.jar loads clean");
    Check(t.size() == 5981, "platform: android.jar has 5981 classes");
    bool all_major_52 = true;
    for (const auto& c : t.classes()) {
      if (c.sources.empty() || c.sources[0].major != 52) {
        all_major_52 = false;
        break;
      }
    }
    Check(all_major_52,
          "platform: every android.jar class is major 52 (filter never "
          "trips on this jar)");
    Check(t.find_class("android/app/Activity") != nullptr &&
              t.find_class("android/content/Context") != nullptr &&
              t.find_class("android/content/Intent") != nullptr &&
              t.find_class("android/net/Uri") != nullptr &&
              t.find_class("android/content/IntentFilter") != nullptr &&
              t.find_class("android/app/NativeActivity") != nullptr,
          "platform: 6 framework classes present");
    {
      Diagnostics dv;
      PlatformSignatureCheck res;
      Check(VerifyPlatformSignatures(t, dv, &res) && !dv.has_errors() &&
                res.checked == 8 && res.matched == 8 && res.missing.empty(),
            "platform: all 8 platform signatures match android.jar");
    }
    // Negative: empty table -> one BND-134 per platform row.
    {
      Diagnostics dv;
      BindingTable empty;
      PlatformSignatureCheck res;
      Check(!VerifyPlatformSignatures(empty, dv, &res) &&
                res.matched == 0 && res.missing.size() == 8,
            "platform: empty table misses all 8 signatures");
      size_t n134 = 0;
      for (const auto& item : dv.items())
        if (item.code == "BND-134") ++n134;
      Check(n134 == 8, "platform: empty table reports 8x BND-134");
    }
  }

  // 15. DEP-1 convergence (design §4 item 7 / S2-N32): user deps +
  // platform jar in ONE BindingTable. Greeting (no deps) unchanged.
  {
    // (a) no deps -> platform only, no errors, greeting behaviour kept.
    Diagnostics d;
    AndroidJarOptions o;
    o.explicit_path = android_jar;
    BindingTable t = LoadBindingsWithPlatform({}, o, BindingOptions{}, d);
    Check(!d.has_errors() && t.find_method("android/app/Activity",
                                           "requestPermissions",
                                           "([Ljava/lang/String;I)V") !=
                                 nullptr,
          "dep1: empty deps load platform signatures (greeting unchanged)");
    const ClassRecord* act = t.find_class("android/app/Activity");
    Check(act != nullptr && !act->sources.empty() &&
              !act->sources[0].packaged,
          "dep1: platform classes recorded packaged=false (compile-only)");
    // (b) a user dep jar + platform jar converge in one table.
    fs::path tmp = fs::temp_directory_path() / "tiedirect-test-w9-dep1";
    fs::create_directories(tmp);
    std::string dep_jar = (tmp / "dep.jar").string();
    WriteFileBytes(dep_jar, MakeZip({{"test/Foo.class",
                                     MakeMinimalClass(52, "Foo.java")}}));
    DependencyDecl decl;
    decl.raw_path = dep_jar;
    decl.resolved_path = dep_jar;
    decl.packaged = true;
    Diagnostics d2;
    BindingTable t2 =
        LoadBindingsWithPlatform({decl}, o, BindingOptions{}, d2);
    const ClassRecord* foo = t2.find_class("test/Foo");
    Check(!d2.has_errors() && foo != nullptr &&
              t2.find_class("android/app/Activity") != nullptr,
          "dep1: user dep + platform jar converge in one table");
    Check(foo != nullptr && !foo->sources.empty() &&
              foo->sources[0].packaged,
          "dep1: user dep class keeps packaged=true");
    // (c) major filter applies on the dep load path too.
    std::string bad_jar = (tmp / "bad.jar").string();
    WriteFileBytes(bad_jar, MakeZip({{"test/Bar.class",
                                     MakeMinimalClass(53, "Bar.java")}}));
    DependencyDecl bad_decl;
    bad_decl.raw_path = bad_jar;
    bad_decl.resolved_path = bad_jar;
    bad_decl.packaged = true;
    Diagnostics d3;
    BindingTable t3 =
        LoadBindingsWithPlatform({bad_decl}, o, BindingOptions{}, d3);
    (void)t3;
    Check(d3.has_errors() && HasCode(d3, "BND-121"),
          "dep1: dep class major 53 -> BND-121 on the load path");
    // (d) platform jar missing -> BND-133, no silent fallback.
    Diagnostics d4;
    AndroidJarOptions missing_o;
    missing_o.explicit_path = (tmp / "no-such-android.jar").string();
    BindingTable t4 =
        LoadBindingsWithPlatform({}, missing_o, BindingOptions{}, d4);
    (void)t4;
    Check(d4.has_errors() && HasCode(d4, "BND-133"),
          "dep1: missing platform jar -> BND-133, no hand-written "
          "fallback");
    fs::remove_all(tmp);
    // (e) plain load({}) still returns an empty table without errors.
    Diagnostics d5;
    BindingTable t5 = BindingTable::load({}, d5);
    Check(!d5.has_errors() && t5.size() == 0,
          "dep1: BindingTable::load({}) unchanged (empty, no errors)");
  }

  // 13. @异常映射 (stage-3 W2): parse, validate (DT-226), lookup.
  {
    fs::path tmp = fs::temp_directory_path() / "tiedirect-test-excmap";
    fs::create_directories(tmp);
    std::string jar = (tmp / "exc.jar").string();
    WriteFileBytes(jar, MakeZip({
        {"java/lang/Exception.class",
         MakeMinimalClassNamed("java/lang/Exception", "java/lang/Throwable",
                               "Exception.java")},
        {"java/io/IOException.class",
         MakeMinimalClassNamed("java/io/IOException", "java/lang/Exception",
                               "IOException.java")},
        {"com/example/Foo.class",
         MakeMinimalClassNamed("com/example/Foo", "java/lang/Object",
                               "Foo.java")},
    }));
    Diagnostics d;
    BindingTable t = BindingTable::load({jar}, d);
    Check(!d.has_errors() && t.find_class("java/io/IOException") != nullptr,
          "excmap: synthetic exception jar loads");
    // Subtype / exception-type queries over the super chain.
    Check(t.is_subtype_of("java/io/IOException", "java/lang/Exception"),
          "excmap: IOException is subtype of Exception");
    Check(t.is_subtype_of("java/io/IOException", "java/lang/Throwable"),
          "excmap: IOException is subtype of Throwable");
    Check(!t.is_subtype_of("java/io/IOException", "java/lang/Object"),
          "excmap: IOException is not subtype of Object");
    Check(t.is_exception_type("java/io/IOException"),
          "excmap: IOException is an exception type");
    Check(t.is_exception_type("java/lang/Exception"),
          "excmap: Exception is an exception type");
    Check(!t.is_exception_type("com/example/Foo"),
          "excmap: Foo is not an exception type");
    Check(!t.is_exception_type("java/lang/NotThere"),
          "excmap: unknown class is not an exception type");
    // Unmapped -> generic code 1.
    Check(t.exception_error_code("java/io/IOException") == 1,
          "excmap: unmapped exception -> generic code 1");
    Check(!t.has_exception_mapping("java/io/IOException"),
          "excmap: no mapping before declaration");
    // Valid declaration (dotted name also accepted).
    Diagnostics dv;
    Check(validate_dt_text(
              "@异常映射(\"java.io.IOException\", 2)\n", "exc.d.t", t, dv) &&
              !dv.has_errors(),
          "excmap: valid mapping validates");
    Check(t.has_exception_mapping("java/io/IOException"),
          "excmap: mapping committed to the table");
    Check(t.exception_error_code("java/io/IOException") == 2,
          "excmap: mapped code 2 returned");
    Check(t.exception_error_code("java.io.IOException") == 2,
          "excmap: dotted lookup matches slash mapping");
    Check(t.exception_error_code("java/lang/Exception") == 1,
          "excmap: sibling exception still generic");
    // Cross-file duplicate -> DT-226.
    Diagnostics dv2;
    Check(!validate_dt_text(
               "@异常映射(\"java/io/IOException\", 5)\n", "exc2.d.t", t,
               dv2) &&
              HasCode(dv2, "DT-226"),
          "excmap: cross-file duplicate -> DT-226");
    // Same-file duplicate -> DT-226.
    Diagnostics dv3;
    Check(!validate_dt_text(
               "@异常映射(\"java/lang/Exception\", 2)\n"
               "@异常映射(\"java/lang/Exception\", 3)\n",
               "exc3.d.t", t, dv3) &&
              HasCode(dv3, "DT-226"),
          "excmap: same-file duplicate -> DT-226");
    // Unknown class -> DT-226.
    Diagnostics dv4;
    Check(!validate_dt_text(
               "@异常映射(\"java/io/NoSuchException\", 2)\n", "exc4.d.t",
               t, dv4) &&
              HasCode(dv4, "DT-226"),
          "excmap: unknown exception class -> DT-226");
    // Non-exception class -> DT-226.
    Diagnostics dv5;
    Check(!validate_dt_text(
               "@异常映射(\"com/example/Foo\", 2)\n", "exc5.d.t", t, dv5) &&
              HasCode(dv5, "DT-226"),
          "excmap: non-exception class -> DT-226");
    // Illegal binary name -> DT-226.
    Diagnostics dv6;
    Check(!validate_dt_text(
               "@异常映射(\"java/io/IOException!\", 2)\n", "exc6.d.t", t,
               dv6) &&
              HasCode(dv6, "DT-226"),
          "excmap: illegal binary name -> DT-226");
    // Missing error code -> DT-220 (parse shape).
    Diagnostics dv7;
    Check(!validate_dt_text(
               "@异常映射(\"java/lang/Exception\")\n", "exc7.d.t", t, dv7) &&
              HasCode(dv7, "DT-220"),
          "excmap: missing error code -> DT-220");
    // Mapping code 0 is allowed (only 1 is the generic default).
    Diagnostics dv8;
    Check(validate_dt_text(
              "@异常映射(\"java/lang/Exception\", 0)\n", "exc8.d.t", t,
              dv8) &&
              !dv8.has_errors() &&
              t.exception_error_code("java/lang/Exception") == 0,
          "excmap: code 0 maps (generic 1 is only the default)");
    fs::remove_all(tmp);
  }

  printf("binding: %d/%d passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
