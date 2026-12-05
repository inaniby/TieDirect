// Binary XML writer + reader (Android AXML format, self-written).
#include "manifest/axml.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <unordered_map>

#include "manifest/diag_util.h"

namespace tiedirect {

const AxmlAttribute* AxmlElement::find_attr(const std::string& name) const {
  for (const auto& a : attrs)
    if (a.name == name) return &a;
  return nullptr;
}

const AxmlAttribute* AxmlElement::find_attr(const std::string& ns,
                                           const std::string& name) const {
  for (const auto& a : attrs)
    if (a.ns_uri == ns && a.name == name) return &a;
  return nullptr;
}

std::string AxmlElement::attr_value(const std::string& ns,
                                    const std::string& name,
                                    const std::string& fallback) const {
  const AxmlAttribute* a = find_attr(ns, name);
  return a == nullptr ? fallback : a->value;
}

bool utf8_to_utf16(const std::string& utf8, std::vector<uint16_t>* out) {
  out->clear();
  size_t i = 0;
  while (i < utf8.size()) {
    uint8_t b = static_cast<uint8_t>(utf8[i]);
    uint32_t cp = 0;
    int n = 0;
    if (b < 0x80) {
      cp = b;
      n = 1;
    } else if ((b & 0xE0) == 0xC0) {
      cp = b & 0x1F;
      n = 2;
    } else if ((b & 0xF0) == 0xE0) {
      cp = b & 0x0F;
      n = 3;
    } else if ((b & 0xF8) == 0xF0) {
      cp = b & 0x07;
      n = 4;
    } else {
      return false;
    }
    if (i + n > utf8.size()) return false;
    for (int k = 1; k < n; ++k) {
      uint8_t c = static_cast<uint8_t>(utf8[i + k]);
      if ((c & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (c & 0x3F);
    }
    i += n;
    if (cp >= 0x10000) {
      cp -= 0x10000;
      out->push_back(static_cast<uint16_t>(0xD800 + (cp >> 10)));
      out->push_back(static_cast<uint16_t>(0xDC00 + (cp & 0x3FF)));
    } else {
      out->push_back(static_cast<uint16_t>(cp));
    }
  }
  return true;
}

std::string utf16_to_utf8(const uint16_t* units, size_t count) {
  std::string out;
  auto push = [&](uint32_t cp) {
    if (cp < 0x80) {
      out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  };
  for (size_t i = 0; i < count; ++i) {
    uint16_t u = units[i];
    if (u >= 0xD800 && u <= 0xDBFF && i + 1 < count) {
      uint16_t lo = units[i + 1];
      if (lo >= 0xDC00 && lo <= 0xDFFF) {
        push(0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00));
        ++i;
        continue;
      }
    }
    push(u);
  }
  return out;
}

namespace {
void Put16(std::vector<uint8_t>* out, uint16_t v) {
  out->push_back(static_cast<uint8_t>(v & 0xFF));
  out->push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}
void Put32(std::vector<uint8_t>* out, uint32_t v) {
  out->push_back(static_cast<uint8_t>(v & 0xFF));
  out->push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
  out->push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
  out->push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}
void Put32At(std::vector<uint8_t>* out, size_t pos, uint32_t v) {
  (*out)[pos] = static_cast<uint8_t>(v & 0xFF);
  (*out)[pos + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
  (*out)[pos + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
  (*out)[pos + 3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}
void Pad4(std::vector<uint8_t>* out) {
  while (out->size() % 4 != 0) out->push_back(0);
}
uint16_t Rd16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] | (p[1] << 8));
}
uint32_t Rd32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

// Compare two strings by UTF-16 code unit order (design §6.3).
bool Utf16Less(const std::string& a, const std::string& b) {
  std::vector<uint16_t> au, bu;
  utf8_to_utf16(a, &au);
  utf8_to_utf16(b, &bu);
  size_t n = std::min(au.size(), bu.size());
  for (size_t i = 0; i < n; ++i) {
    if (au[i] != bu[i]) return au[i] < bu[i];
  }
  return au.size() < bu.size();
}

void CollectStrings(const AxmlElement& el, std::vector<std::string>* all) {
  all->push_back(el.name);
  for (const auto& a : el.attrs) {
    if (!a.ns_uri.empty()) all->push_back(a.ns_uri);
    all->push_back(a.name);
    if (a.kind == AxmlAttribute::Kind::String) all->push_back(a.value);
  }
  for (const auto& child : el.children) CollectStrings(child, all);
}

uint32_t Idx(const std::unordered_map<std::string, uint32_t>& index,
             const std::string& s) {
  auto it = index.find(s);
  return it == index.end() ? 0xFFFFFFFFu : it->second;
}

// Framework resource IDs for android: attribute names, used for the
// resource map (type 0x0180). Verified against AOSP
// core/res/res/values/public.xml and the resource maps of real
// aapt-built APKs (Tiecode host APK, 41 entries; Gallery v2.7.4).
// Only verified entries are listed; unknown names map to 0, which
// PackageParser treats as "not this attribute" (same as before).
uint32_t AndroidAttrResId(const std::string& name) {
  static const std::pair<const char*, uint32_t> kTable[] = {
      {"theme", 0x01010000},
      {"label", 0x01010001},
      {"icon", 0x01010002},
      {"name", 0x01010003},
      {"manageSpaceActivity", 0x01010004},
      {"permission", 0x01010006},
      {"protectionLevel", 0x01010009},
      {"permissionGroup", 0x0101000a},
      {"sharedUserId", 0x0101000b},
      {"hasCode", 0x0101000c},
      {"persistent", 0x0101000d},
      {"enabled", 0x0101000e},
      {"debuggable", 0x0101000f},
      {"exported", 0x01010010},
      {"process", 0x01010011},
      {"taskAffinity", 0x01010012},
      {"multiprocess", 0x01010013},
      {"authorities", 0x01010018},
      {"grantUriPermissions", 0x0101001b},
      {"launchMode", 0x0101001d},
      {"screenOrientation", 0x0101001e},
      {"configChanges", 0x0101001f},
      {"description", 0x01010020},
      {"value", 0x01010024},
      {"resource", 0x01010025},
      {"mimeType", 0x01010026},
      {"scheme", 0x01010027},
      {"host", 0x01010028},
      {"pathPattern", 0x0101002c},
      {"glEsVersion", 0x01010281},
      {"targetActivity", 0x01010202},
      {"minSdkVersion", 0x0101020c},
      {"versionCode", 0x0101021b},
      {"versionName", 0x0101021c},
      {"windowSoftInputMode", 0x0101022b},
      {"targetSdkVersion", 0x01010270},
      {"allowBackup", 0x01010280},
      {"largeHeap", 0x0101035a},
      {"supportsRtl", 0x010103af},
      {"extractNativeLibs", 0x010104ea},
      {"usesCleartextTraffic", 0x010104ec},
      {"resizeableActivity", 0x010104f6},
      {"directBootAware", 0x01010505},
      {"compileSdkVersion", 0x01010572},
      {"compileSdkVersionCodename", 0x01010573},
      {"appComponentFactory", 0x0101057a},
      {"requestLegacyExternalStorage", 0x01010603},
  };
  for (const auto& kv : kTable)
    if (name == kv.first) return kv.second;
  return 0;
}
}  // namespace

// D-INT-88: framework style resource ids (android.R.style). Verified
// against API 35 android.jar (javap -constants android.R$style);
// Theme.NoTitleBar.Fullscreen cross-checked against aapt2 output
// (0x01030007). Only app-theme-plausible styles are listed (no dialog /
// panel / input-method variants); unknown names/ids are not in the table
// and callers fall back to the string form (previous behaviour).
const std::pair<const char*, int32_t> kFrameworkStyles[] = {
    {"Theme", 0x01030005},
    {"Theme.NoTitleBar", 0x01030006},
    {"Theme.NoTitleBar.Fullscreen", 0x01030007},
    {"Theme.Black", 0x01030008},
    {"Theme.Black.NoTitleBar", 0x01030009},
    {"Theme.Black.NoTitleBar.Fullscreen", 0x0103000a},
    {"Theme.Light", 0x0103000c},
    {"Theme.Light.NoTitleBar", 0x0103000d},
    {"Theme.Light.NoTitleBar.Fullscreen", 0x0103000e},
    {"Theme.Holo", 0x0103006b},
    {"Theme.Holo.NoActionBar", 0x0103006c},
    {"Theme.Holo.NoActionBar.Fullscreen", 0x0103006d},
    {"Theme.Holo.Light", 0x0103006e},
    {"Theme.Holo.Light.NoActionBar", 0x010300f0},
    {"Theme.Holo.Light.NoActionBar.Fullscreen", 0x010300f1},
    {"Theme.DeviceDefault", 0x01030128},
    {"Theme.DeviceDefault.NoActionBar", 0x01030129},
    {"Theme.DeviceDefault.NoActionBar.Fullscreen", 0x0103012a},
    {"Theme.DeviceDefault.Light", 0x0103012b},
    {"Theme.DeviceDefault.Light.NoActionBar", 0x0103012c},
    {"Theme.DeviceDefault.Light.NoActionBar.Fullscreen", 0x0103012d},
    {"Theme.Material", 0x01030224},
    {"Theme.Material.NoActionBar", 0x0103022e},
    {"Theme.Material.NoActionBar.Fullscreen", 0x0103022f},
    {"Theme.Material.Light", 0x01030237},
    {"Theme.Material.Light.NoActionBar", 0x01030241},
    {"Theme.Material.Light.NoActionBar.Fullscreen", 0x01030242},
};

bool FrameworkStyleId(const std::string& style_name, int32_t* out_id) {
  for (const auto& kv : kFrameworkStyles) {
    if (style_name == kv.first) {
      *out_id = kv.second;
      return true;
    }
  }
  return false;
}

bool FrameworkStyleName(int32_t res_id, std::string* out_canonical) {
  for (const auto& kv : kFrameworkStyles) {
    if (res_id == kv.second) {
      *out_canonical = std::string("@android:style/") + kv.first;
      return true;
    }
  }
  return false;
}

bool write_axml(const AxmlElement& root, std::vector<uint8_t>* out,
                Diagnostics& diags) {
  if (root.name.empty()) {
    manifest_detail::ReportError(diags, "MFT-312", "AXML 根元素名为空");
    return false;
  }
  std::vector<std::string> all;
  all.push_back(kAndroidNamespace);
  all.push_back("android");
  CollectStrings(root, &all);
  std::sort(all.begin(), all.end(), Utf16Less);
  all.erase(std::unique(all.begin(), all.end()), all.end());
  std::unordered_map<std::string, uint32_t> index;
  for (uint32_t i = 0; i < all.size(); ++i) index[all[i]] = i;

  std::vector<uint8_t> buf;
  // File header (type 0x0003, headerSize 8); size patched at the end.
  Put16(&buf, 0x0003);
  Put16(&buf, 8);
  Put32(&buf, 0);
  // String pool (type 0x0001).
  size_t pool_start = buf.size();
  Put16(&buf, 0x0001);
  Put16(&buf, 28);
  Put32(&buf, 0);  // size, patched below
  Put32(&buf, static_cast<uint32_t>(all.size()));
  Put32(&buf, 0);  // styleCount
  Put32(&buf, 0);  // flags: UTF-16
  Put32(&buf, 28 + 4 * static_cast<uint32_t>(all.size()));  // stringsStart
  Put32(&buf, 0);                                          // stylesStart
  std::vector<size_t> offset_slots;
  for (size_t i = 0; i < all.size(); ++i) {
    offset_slots.push_back(buf.size());
    Put32(&buf, 0);
  }
  for (size_t i = 0; i < all.size(); ++i) {
    size_t string_start = buf.size() - (pool_start + 28 +
                                        4 * static_cast<uint32_t>(all.size()));
    Put32At(&buf, offset_slots[i], static_cast<uint32_t>(string_start));
    std::vector<uint16_t> units;
    if (!utf8_to_utf16(all[i], &units)) {
      manifest_detail::ReportError(diags, "MFT-312",
                                   "AXML 字符串含非法 UTF-8: " + all[i]);
      return false;
    }
    if (units.size() < 0x8000) {
      Put16(&buf, static_cast<uint16_t>(units.size()));
    } else {
      Put16(&buf, static_cast<uint16_t>(0x8000 | (units.size() >> 16)));
      Put16(&buf, static_cast<uint16_t>(units.size() & 0xFFFF));
    }
    for (uint16_t u : units) Put16(&buf, u);
    Put16(&buf, 0);  // NUL terminator
  }
  Pad4(&buf);
  Put32At(&buf, pool_start + 4,
          static_cast<uint32_t>(buf.size() - pool_start));
  // Resource map (type 0x0180): one u32 per string-pool entry, indexed
  // by pool index (D-INT-21). Android's PackageParser resolves every
  // android: attribute by its framework resource ID through this map
  // (ResXMLTree::getResourceID); with an empty map every attribute
  // resolves to 0, so <activity> "does not specify android:name" and
  // dump tools show elements with no attribute values at all.
  Put16(&buf, 0x0180);
  Put16(&buf, 8);
  Put32(&buf, 8 + 4 * static_cast<uint32_t>(all.size()));
  for (const std::string& s : all) Put32(&buf, AndroidAttrResId(s));
  // Start namespace: prefix "android" -> android URI.
  auto chunk_ns = [&](uint16_t type) {
    Put16(&buf, type);
    Put16(&buf, 16);
    Put32(&buf, 24);
    Put32(&buf, 1);           // lineNumber
    Put32(&buf, 0xFFFFFFFFu);  // comment
    Put32(&buf, Idx(index, "android"));
    Put32(&buf, Idx(index, kAndroidNamespace));
  };
  chunk_ns(0x0100);
  // Element tree.
  std::function<void(const AxmlElement&)> write_el =
      [&](const AxmlElement& el) {
        size_t start = buf.size();
        Put16(&buf, 0x0102);
        // D-INT-20 (ground truth: real aapt APKs, e.g. Gallery
        // v2.7.4 and the Tiecode host APK): START_ELEM headerSize is
        // 16 (ResXMLTree_node only) and attributeStart is 20, i.e.
        // relative to the end of the 16-byte node header, not to the
        // chunk start. apksig slices chunk contents at
        // chunk_start + headerSize and treats attributeStart as an
        // offset into those contents; writing 36/36 made it read
        // the attribute metadata out of the first attribute's bytes
        // ("Attributes end/start offset out of bounds").
        Put16(&buf, 16);
        Put32(&buf, 0);  // size, patched below
        Put32(&buf, 1);  // lineNumber
        Put32(&buf, 0xFFFFFFFFu);
        Put32(&buf, 0xFFFFFFFFu);  // ns
        Put32(&buf, Idx(index, el.name));
        Put16(&buf, 20);  // attributeStart: 20, relative to the end
                           // of the 16-byte node header (aapt writes
                           // 20, not 36; see D-INT-20 above).
        Put16(&buf, 20);  // attributeSize
        Put16(&buf, static_cast<uint16_t>(el.attrs.size()));
        Put16(&buf, 0);  // idIndex
        Put16(&buf, 0);  // classIndex
        Put16(&buf, 0);  // styleIndex
        for (const auto& a : el.attrs) {
          Put32(&buf, a.ns_uri.empty() ? 0xFFFFFFFFu : Idx(index, a.ns_uri));
          Put32(&buf, Idx(index, a.name));
          Put32(&buf, a.kind == AxmlAttribute::Kind::String
                          ? Idx(index, a.value)
                          : 0xFFFFFFFFu);
          Put16(&buf, 8);  // value size
          buf.push_back(0);  // res0
          uint8_t dtype = 0x03;
          uint32_t data = 0;
          if (a.kind == AxmlAttribute::Kind::String) {
            dtype = 0x03;
            data = Idx(index, a.value);
          } else if (a.kind == AxmlAttribute::Kind::Reference) {
            // D-INT-88: TYPE_REFERENCE (0x01); raw value is absent
            // (0xFFFFFFFF), like aapt2. The value string is NOT in
            // the pool (only Kind::String values are pooled above).
            dtype = 0x01;
            data = static_cast<uint32_t>(a.ref_value);
          } else if (a.kind == AxmlAttribute::Kind::IntDec) {
            dtype = 0x10;
            data = static_cast<uint32_t>(a.int_value);
          } else {
            dtype = 0x12;
            data = static_cast<uint32_t>(a.int_value);
          }
          buf.push_back(dtype);
          Put32(&buf, data);
        }
        Put32At(&buf, start + 4,
                static_cast<uint32_t>(buf.size() - start));
        for (const auto& child : el.children) write_el(child);
        Put16(&buf, 0x0103);
        Put16(&buf, 16);
        Put32(&buf, 24);
        Put32(&buf, 1);
        Put32(&buf, 0xFFFFFFFFu);
        Put32(&buf, 0xFFFFFFFFu);
        Put32(&buf, Idx(index, el.name));
      };
  write_el(root);
  chunk_ns(0x0101);
  Put32At(&buf, 4, static_cast<uint32_t>(buf.size()));
  *out = std::move(buf);
  return true;
}

namespace {
struct Pool {
  std::vector<std::string> strings;
  std::string get(uint32_t idx) const {
    if (idx == 0xFFFFFFFFu || idx >= strings.size()) return "";
    return strings[idx];
  }
};
}  // namespace

bool read_axml(const std::vector<uint8_t>& bytes, AxmlElement* root,
               Diagnostics& diags) {
  auto fail = [&](const std::string& msg) {
    manifest_detail::ReportError(diags, "MFT-312", "AXML 解析失败: " + msg);
    return false;
  };
  if (bytes.size() < 8 || Rd16(bytes.data()) != 0x0003)
    return fail("不是 AXML 文件（魔数不符）");
  uint32_t file_size = Rd32(bytes.data() + 4);
  if (file_size != bytes.size())
    return fail("AXML 头部 size 与实际长度不符");
  Pool pool;
  std::vector<AxmlElement> stack;
  AxmlElement doc;
  bool have_root = false;
  size_t pos = 8;
  while (pos + 8 <= bytes.size()) {
    uint16_t type = Rd16(bytes.data() + pos);
    uint16_t header_size = Rd16(bytes.data() + pos + 2);
    uint32_t size = Rd32(bytes.data() + pos + 4);
    if (size < 8 || pos + size > bytes.size() || header_size < 8)
      return fail("块头部非法");
    const uint8_t* chunk = bytes.data() + pos;
    if (type == 0x0001) {
      // String pool.
      if (size < 28) return fail("字符串池过小");
      uint32_t count = Rd32(chunk + 8);
      uint32_t flags = Rd32(chunk + 16);
      uint32_t strings_start = Rd32(chunk + 20);
      bool utf8 = (flags & 0x100) != 0;
      if (utf8) return fail("UTF-8 字符串池暂不支持");
      pool.strings.clear();
      for (uint32_t i = 0; i < count; ++i) {
        if (28 + 4 * (i + 1) > size) return fail("字符串池偏移表越界");
        uint32_t off = Rd32(chunk + 28 + 4 * i);
        size_t sp = strings_start + off;
        if (sp + 2 > size) return fail("字符串偏移越界");
        uint32_t len = Rd16(chunk + sp);
        size_t p = sp + 2;
        if (len & 0x8000) {
          if (p + 2 > size) return fail("字符串长度越界");
          len = ((len & 0x7FFF) << 16) | Rd16(chunk + p);
          p += 2;
        }
        if (p + 2 * len + 2 > size) return fail("字符串数据越界");
        std::vector<uint16_t> units(len);
        for (uint32_t k = 0; k < len; ++k)
          units[k] = Rd16(chunk + p + 2 * k);
        pool.strings.push_back(utf16_to_utf8(units.data(), units.size()));
      }
    } else if (type == 0x0100 || type == 0x0101) {
      // Namespace start/end: nothing to record for the tree.
    } else if (type == 0x0102) {
      if (size < 36) return fail("起始元素块过小");
      uint32_t ns_idx = Rd32(chunk + 16);
      uint32_t name_idx = Rd32(chunk + 20);
      uint16_t attr_start = Rd16(chunk + 24);
      uint16_t attr_size = Rd16(chunk + 26);
      uint16_t attr_count = Rd16(chunk + 28);
      (void)ns_idx;
      if (attr_size != 0 && attr_size != 20) return fail("属性大小非法");
      AxmlElement el;
      el.name = pool.get(name_idx);
      if (el.name.empty()) return fail("元素名解析失败");
      for (uint16_t i = 0; i < attr_count; ++i) {
        // D-INT-20: attributeStart is relative to the end of the
        // 16-byte node header, so attributes live at chunk + 16 +
        // attr_start (aapt writes 20 -> chunk + 36).
        size_t ap = 16 + attr_start + static_cast<size_t>(i) * 20;
        if (ap + 20 > size) return fail("属性越界");
        const uint8_t* a = chunk + ap;
        uint32_t a_ns = Rd32(a);
        uint32_t a_name = Rd32(a + 4);
        uint16_t v_size = Rd16(a + 12);
        uint8_t v_type = a[15];
        uint32_t v_data = Rd32(a + 16);
        if (v_size != 8) return fail("属性值大小非法");
        AxmlAttribute attr;
        attr.ns_uri = pool.get(a_ns);
        attr.name = pool.get(a_name);
        if (v_type == 0x03) {
          attr.kind = AxmlAttribute::Kind::String;
          attr.value = pool.get(v_data);
        } else if (v_type == 0x01) {
          // D-INT-88: TYPE_REFERENCE. Keep the id; recover the
          // canonical "@android:style/<Name>" when it is a known
          // framework style, else render "@0x........" (aapt2 form).
          attr.kind = AxmlAttribute::Kind::Reference;
          attr.ref_value = static_cast<int32_t>(v_data);
          std::string nm;
          if (FrameworkStyleName(attr.ref_value, &nm)) {
            attr.value = nm;
          } else {
            char tmp[16];
            snprintf(tmp, sizeof(tmp), "@0x%08x", v_data);
            attr.value = tmp;
          }
        } else if (v_type == 0x10) {
          attr.kind = AxmlAttribute::Kind::IntDec;
          attr.int_value = static_cast<int32_t>(v_data);
          attr.value = std::to_string(attr.int_value);
        } else if (v_type == 0x12) {
          attr.kind = AxmlAttribute::Kind::Bool;
          attr.int_value = v_data ? 1 : 0;
          attr.value = v_data ? "true" : "false";
        } else if (v_type == 0x11) {
          attr.kind = AxmlAttribute::Kind::IntDec;
          attr.int_value = static_cast<int32_t>(v_data);
          char tmp[16];
          snprintf(tmp, sizeof(tmp), "0x%x", v_data);
          attr.value = tmp;
        } else {
          // Other typed values: keep the raw hex rendering.
          attr.kind = AxmlAttribute::Kind::String;
          char tmp[16];
          snprintf(tmp, sizeof(tmp), "0x%x", v_data);
          attr.value = tmp;
        }
        el.attrs.push_back(std::move(attr));
      }
      stack.push_back(std::move(el));
    } else if (type == 0x0103) {
      if (stack.empty()) return fail("结束元素无匹配起始");
      AxmlElement done = std::move(stack.back());
      stack.pop_back();
      if (stack.empty()) {
        if (have_root) return fail("多个根元素");
        doc = std::move(done);
        have_root = true;
      } else {
        stack.back().children.push_back(std::move(done));
      }
    } else if (type == 0x0180 || type == 0x0104) {
      // Resource map / CDATA: skipped.
    } else {
      return fail("未知块类型 0x" + std::to_string(type));
    }
    pos += size;
  }
  if (!stack.empty()) return fail("元素未闭合");
  if (!have_root) return fail("无根元素");
  *root = std::move(doc);
  return true;
}

}  // namespace tiedirect
