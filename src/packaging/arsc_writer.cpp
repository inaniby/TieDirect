// 最小 resources.arsc writer（第 4 阶段图标修法 D-INT-129）。
#include "packaging/arsc_writer.h"

#include <algorithm>
#include <map>
#include <set>

#include "binding/resource_pool.h"
#include "common/diagnostics.h"
#include "packaging/diag_util.h"

namespace tiedirect {
namespace {

// ---- 小端写 ----
void AppendU16(std::vector<uint8_t>* out, uint16_t v) {
  out->push_back(static_cast<uint8_t>(v));
  out->push_back(static_cast<uint8_t>(v >> 8));
}
void AppendU32(std::vector<uint8_t>* out, uint32_t v) {
  out->push_back(static_cast<uint8_t>(v));
  out->push_back(static_cast<uint8_t>(v >> 8));
  out->push_back(static_cast<uint8_t>(v >> 16));
  out->push_back(static_cast<uint8_t>(v >> 24));
}
void AppendU32At(std::vector<uint8_t>* out, size_t pos, uint32_t v) {
  (*out)[pos] = static_cast<uint8_t>(v);
  (*out)[pos + 1] = static_cast<uint8_t>(v >> 8);
  (*out)[pos + 2] = static_cast<uint8_t>(v >> 16);
  (*out)[pos + 3] = static_cast<uint8_t>(v >> 24);
}
uint16_t Rd16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] | (p[1] << 8));
}
uint32_t Rd32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}
void PadTo4(std::vector<uint8_t>* out) {
  while (out->size() % 4 != 0) out->push_back(0);
}

// UTF-8 → UTF-16（代理对展开；非法字节以 U+FFFD 计）。
std::vector<uint16_t> Utf8ToUtf16(const std::string& s) {
  std::vector<uint16_t> out;
  size_t i = 0;
  while (i < s.size()) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    uint32_t cp = 0xFFFDu;
    size_t n = 1;
    if (c < 0x80) {
      cp = c;
    } else if ((c & 0xE0) == 0xC0 && i + 1 < s.size() &&
               (static_cast<unsigned char>(s[i + 1]) & 0xC0) == 0x80) {
      cp = ((c & 0x1F) << 6) |
           (static_cast<unsigned char>(s[i + 1]) & 0x3F);
      n = 2;
    } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size() &&
               (static_cast<unsigned char>(s[i + 1]) & 0xC0) == 0x80 &&
               (static_cast<unsigned char>(s[i + 2]) & 0xC0) == 0x80) {
      cp = ((c & 0x0F) << 12) |
           ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
           (static_cast<unsigned char>(s[i + 2]) & 0x3F);
      n = 3;
    } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size() &&
               (static_cast<unsigned char>(s[i + 1]) & 0xC0) == 0x80 &&
               (static_cast<unsigned char>(s[i + 2]) & 0xC0) == 0x80 &&
               (static_cast<unsigned char>(s[i + 3]) & 0xC0) == 0x80) {
      cp = ((c & 0x07) << 18) |
           ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12) |
           ((static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6) |
           (static_cast<unsigned char>(s[i + 3]) & 0x3F);
      n = 4;
    }
    i += n;
    if (cp > 0xFFFF) {
      cp -= 0x10000;
      out.push_back(static_cast<uint16_t>(0xD800 + (cp >> 10)));
      out.push_back(static_cast<uint16_t>(0xDC00 + (cp & 0x3FF)));
    } else {
      out.push_back(static_cast<uint16_t>(cp));
    }
  }
  return out;
}

// 串池一个串的编码（aapt2 同款）：UTF-8 串 = [UTF-16 长度][UTF-8
// 长度] + 字节 + NUL（长度 <128 时各 1 字节，否则 2 字节、高位置位）；
// UTF-16 串 = [u16 长度] + 单元 + NUL。
void AppendUtf8Length(std::vector<uint8_t>* out, size_t len) {
  if (len < 0x80) {
    out->push_back(static_cast<uint8_t>(len));
  } else {
    out->push_back(static_cast<uint8_t>(0x80 | (len >> 8)));
    out->push_back(static_cast<uint8_t>(len));
  }
}
std::vector<uint8_t> EncodeUtf16String(const std::string& s) {
  std::vector<uint16_t> u16 = Utf8ToUtf16(s);
  std::vector<uint8_t> out;
  if (u16.size() < 0x8000) {
    AppendU16(&out, static_cast<uint16_t>(u16.size()));
  } else {
    AppendU16(&out, static_cast<uint16_t>(0x8000 | (u16.size() >> 16)));
    AppendU16(&out, static_cast<uint16_t>(u16.size()));
  }
  for (uint16_t u : u16) AppendU16(&out, u);
  AppendU16(&out, 0);
  return out;
}

// 串池 chunk（type 0x0001）：header 28 + 偏移表 + 串，4 字节对齐。
// utf8 为真时串按 UTF-8 编（flags 0x100），否则按 UTF-16 编（flags 0）。
std::vector<uint8_t> BuildStringPool(const std::vector<std::string>& strings,
                                     bool utf8) {
  std::vector<std::vector<uint8_t>> encoded;
  for (const std::string& s : strings)
    encoded.push_back(utf8 ? EncodeUtf8String(s) : EncodeUtf16String(s));
  size_t strings_start = 28 + 4 * strings.size();
  std::vector<uint8_t> out;
  AppendU16(&out, 0x0001);
  AppendU16(&out, 28);
  AppendU32(&out, 0);  // size 回填
  AppendU32(&out, static_cast<uint32_t>(strings.size()));
  AppendU32(&out, 0);  // styleCount
  AppendU32(&out, utf8 ? 0x100u : 0u);
  AppendU32(&out, static_cast<uint32_t>(strings_start));
  AppendU32(&out, 0);  // stylesStart
  size_t off = 0;
  for (const auto& e : encoded) {
    AppendU32(&out, static_cast<uint32_t>(off));
    off += e.size();
  }
  for (const auto& e : encoded) out.insert(out.end(), e.begin(), e.end());
  PadTo4(&out);
  AppendU32At(&out, 4, static_cast<uint32_t>(out.size()));
  return out;
}

// ResTable_config（64 字节，aapt2 同款大小）：只填 density（+14）
// 与 sdkVersion（+24，写 0：res/ 路径无 -v4 后缀），其余为 0。
std::vector<uint8_t> BuildConfig(uint16_t density) {
  std::vector<uint8_t> cfg(64, 0);
  cfg[0] = 64;
  cfg[14] = static_cast<uint8_t>(density);
  cfg[15] = static_cast<uint8_t>(density >> 8);
  return cfg;
}

// res/ 路径的密度：mipmap-<qualifier>/... 取首个 qualifier 词；
// mdpi 160 / hdpi 240 / xhdpi 320 / xxhdpi 480 / xxxhdpi 640；
// 无 qualifier、nodpi 或未知 qualifier 一律 0（默认 config）。
uint16_t DensityForPath(const std::string& path) {
  size_t slash = path.find('/');
  if (slash == std::string::npos) return 0;
  std::string dir = path.substr(0, slash);
  const std::string prefix = "mipmap-";
  if (dir.rfind(prefix, 0) != 0) return 0;
  std::string qual = dir.substr(prefix.size());
  size_t dash = qual.find('-');
  if (dash != std::string::npos) qual = qual.substr(0, dash);
  if (qual == "mdpi") return 160;
  if (qual == "hdpi") return 240;
  if (qual == "xhdpi") return 320;
  if (qual == "xxhdpi") return 480;
  if (qual == "xxxhdpi") return 640;
  return 0;
}

}  // namespace

// 串池一个串的 UTF-8 编码（aapt2 同款，见 arsc_writer.h；清单写器
// axml.cpp 共用此函数，不得另发明码）。
std::vector<uint8_t> EncodeUtf8String(const std::string& s) {
  std::vector<uint16_t> u16 = Utf8ToUtf16(s);
  std::vector<uint8_t> out;
  AppendUtf8Length(&out, u16.size());
  AppendUtf8Length(&out, s.size());
  out.insert(out.end(), s.begin(), s.end());
  out.push_back(0);
  return out;
}

bool ParseResourcesArsc(const std::vector<uint8_t>& bytes,
                        std::string* package_name,
                        std::vector<ArscEntry>* entries) {
  if (package_name != nullptr) package_name->clear();
  if (entries != nullptr) entries->clear();
  if (bytes.size() < 12) return false;
  if (Rd16(bytes.data()) != 0x0002) return false;  // ResTable
  if (Rd16(bytes.data() + 2) < 12) return false;
  if (Rd32(bytes.data() + 4) != bytes.size()) return false;
  if (Rd32(bytes.data() + 8) < 1) return false;  // packageCount

  // 全局串池（表头后第一块）。
  size_t pos = Rd16(bytes.data() + 2);
  auto parse_pool = [&](size_t off, std::vector<std::string>* out) {
    if (off + 28 > bytes.size()) return false;
    if (Rd16(bytes.data() + off) != 0x0001) return false;
    uint32_t count = Rd32(bytes.data() + off + 8);
    uint32_t flags = Rd32(bytes.data() + off + 16);
    uint32_t strings_start = Rd32(bytes.data() + off + 20);
    bool utf8 = (flags & 0x100) != 0;
    size_t chunk_size = Rd32(bytes.data() + off + 4);
    if (off + chunk_size > bytes.size()) return false;
    for (uint32_t i = 0; i < count; ++i) {
      if (off + 28 + 4 * (i + 1) > bytes.size()) return false;
      uint32_t so = Rd32(bytes.data() + off + 28 + 4 * i);
      size_t sp = off + strings_start + so;
      if (sp >= bytes.size()) return false;
      if (utf8) {
        size_t p = sp;
        auto read_len = [&]() -> size_t {
          if (p >= bytes.size()) return 0;
          uint8_t b0 = bytes[p++];
          if (b0 & 0x80) {
            if (p >= bytes.size()) return 0;
            return ((b0 & 0x7F) << 8) | bytes[p++];
          }
          return b0;
        };
        (void)read_len();  // UTF-16 长度（校验用不到）
        size_t len8 = read_len();
        if (p + len8 > bytes.size()) return false;
        out->push_back(std::string(
            reinterpret_cast<const char*>(bytes.data() + p), len8));
      } else {
        if (sp + 2 > bytes.size()) return false;
        uint32_t len = Rd16(bytes.data() + sp);
        size_t hdr = 2;
        if (len & 0x8000) {
          if (sp + 4 > bytes.size()) return false;
          len = ((len & 0x7FFF) << 16) | Rd16(bytes.data() + sp + 2);
          hdr = 4;
        }
        if (sp + hdr + 2 * len > bytes.size()) return false;
        std::string s;
        for (uint32_t k = 0; k < len; ++k) {
          uint16_t u = Rd16(bytes.data() + sp + hdr + 2 * k);
          if (u < 0x80) {
            s.push_back(static_cast<char>(u));
          } else if (u < 0x800) {
            s.push_back(static_cast<char>(0xC0 | (u >> 6)));
            s.push_back(static_cast<char>(0x80 | (u & 0x3F)));
          } else {
            s.push_back(static_cast<char>(0xE0 | (u >> 12)));
            s.push_back(static_cast<char>(0x80 | ((u >> 6) & 0x3F)));
            s.push_back(static_cast<char>(0x80 | (u & 0x3F)));
          }
        }
        out->push_back(s);
      }
    }
    return true;
  };

  std::vector<std::string> global;
  if (!parse_pool(pos, &global)) return false;
  pos += Rd32(bytes.data() + pos + 4);

  // package chunk 逐个走（只取第一个）。
  while (pos + 8 <= bytes.size()) {
    uint16_t type = Rd16(bytes.data() + pos);
    uint32_t size = Rd32(bytes.data() + pos + 4);
    if (size < 8 || pos + size > bytes.size()) return false;
    if (type != 0x0200) {
      pos += size;
      continue;
    }
    uint16_t hsize = Rd16(bytes.data() + pos + 2);
    if (hsize < 288 || size < hsize) return false;
    uint8_t package_id = bytes[pos + 8];
    if (package_name != nullptr) {
      std::string name;
      for (int i = 0; i < 128; ++i) {
        uint16_t u = Rd16(bytes.data() + pos + 12 + 2 * i);
        if (u == 0) break;
        if (u < 0x80) {
          name.push_back(static_cast<char>(u));
        } else if (u < 0x800) {
          name.push_back(static_cast<char>(0xC0 | (u >> 6)));
          name.push_back(static_cast<char>(0x80 | (u & 0x3F)));
        } else {
          name.push_back(static_cast<char>(0xE0 | (u >> 12)));
          name.push_back(static_cast<char>(0x80 | ((u >> 6) & 0x3F)));
          name.push_back(static_cast<char>(0x80 | (u & 0x3F)));
        }
      }
      *package_name = name;
    }
    std::vector<std::string> type_strings;
    std::vector<std::string> key_strings;
    // 串池按包头的偏移字段定位（与运行时同一读法；偏移错即解析失败，
    // 自读校验因此能抓住偏移错误，不只走 chunk 步进）。
    uint32_t type_strings_off = Rd32(bytes.data() + pos + 268);
    uint32_t key_strings_off = Rd32(bytes.data() + pos + 276);
    if (type_strings_off < hsize || key_strings_off < hsize ||
        pos + type_strings_off + 28 > pos + size ||
        pos + key_strings_off + 28 > pos + size)
      return false;
    if (!parse_pool(pos + type_strings_off, &type_strings)) return false;
    if (!parse_pool(pos + key_strings_off, &key_strings)) return false;
    size_t p = pos + hsize;
    size_t end = pos + size;
    // TypeSpec flags（按 type_id + entry 索引，0x0202 chunk 里读；
    // Type chunk 在其后，供解析结果带上 spec_flags）。
    std::map<uint8_t, std::vector<uint32_t>> spec_flags_by_type;
    while (p + 8 <= end) {
      uint16_t ctype = Rd16(bytes.data() + p);
      uint32_t csize = Rd32(bytes.data() + p + 4);
      if (csize < 8 || p + csize > end) return false;
      if (ctype == 0x0202) {
        uint8_t spec_type_id = bytes[p + 8];
        uint32_t spec_count = Rd32(bytes.data() + p + 12);
        std::vector<uint32_t> flags;
        for (uint32_t i = 0; i < spec_count; ++i) {
          if (p + 16 + 4 * (i + 1) > p + csize) break;
          flags.push_back(Rd32(bytes.data() + p + 16 + 4 * i));
        }
        spec_flags_by_type[spec_type_id] = flags;
        p += csize;
        continue;
      }
      if (ctype == 0x0201) {
        if (entries == nullptr) {
          p += csize;
          continue;
        }
        uint8_t type_id = bytes[p + 8];
        uint32_t entry_count = Rd32(bytes.data() + p + 12);
        uint32_t entries_start = Rd32(bytes.data() + p + 16);
        uint32_t cfg_size = Rd32(bytes.data() + p + 20);
        if (cfg_size < 28 || 20 + cfg_size + 4 * entry_count > csize)
          return false;
        uint16_t density = Rd16(bytes.data() + p + 20 + 14);
        std::string type_name =
            (type_id >= 1 &&
             type_id <= type_strings.size())
                ? type_strings[type_id - 1]
                : "";
        for (uint32_t ei = 0; ei < entry_count; ++ei) {
          uint32_t eoff = Rd32(bytes.data() + p + 20 + cfg_size + 4 * ei);
          if (eoff == 0xFFFFFFFFu) continue;
          size_t ep = p + entries_start + eoff;
          if (ep + 16 > p + csize) return false;
          uint32_t key_idx = Rd32(bytes.data() + ep + 4);
          uint8_t vtype = bytes[ep + 11];
          uint32_t vdata = Rd32(bytes.data() + ep + 12);
          ArscEntry e;
          e.id = (static_cast<uint32_t>(package_id) << 24) |
                 (static_cast<uint32_t>(type_id) << 16) | ei;
          e.type = type_name;
          e.name = key_idx < key_strings.size() ? key_strings[key_idx] : "";
          e.density = density;
          auto sf = spec_flags_by_type.find(type_id);
          if (sf != spec_flags_by_type.end() && ei < sf->second.size())
            e.spec_flags = sf->second[ei];
          if (vtype == 0x03 && vdata < global.size()) e.file = global[vdata];
          entries->push_back(e);
        }
      }
      p += csize;
    }
    return true;  // 只读第一个 package
  }
  return false;
}

std::vector<uint8_t> BuildResourcesArsc(const std::string& package_name,
                                        const ResourcePool& pool,
                                        const std::string& app_label,
                                        Diagnostics& diags) {
  std::vector<uint8_t> empty;
  auto fail = [&](const std::string& msg) {
    packaging_detail::ReportError(diags, "MFT-353",
                                  "resources.arsc 写出失败: " + msg);
    return empty;
  };
  // 收集 mipmap 条目（按 final_id 升序，确定性）。
  struct FinalInfo {
    uint32_t id;
    std::string type;
    std::string name;
    // (density → 文件)；同 density 取路径字典序首个。
    std::map<uint16_t, std::string> by_density;
  };
  std::vector<FinalInfo> finals;
  for (const FinalResource& f : pool.finals()) {
    if (f.type != "mipmap") continue;
    FinalInfo info;
    info.id = f.final_id;
    info.type = f.type;
    info.name = f.name;
    std::vector<ResFileEntry> files = pool.FilesForResource(f.type, f.name);
    if (files.empty())
      return fail("mipmap " + f.name + " 无 res/ 文件");
    std::sort(files.begin(), files.end(),
              [](const ResFileEntry& a, const ResFileEntry& b) {
                return a.path < b.path;
              });
    for (const ResFileEntry& rf : files) {
      uint16_t d = DensityForPath(rf.path);
      if (info.by_density.find(d) == info.by_density.end())
        info.by_density[d] = "res/" + rf.path;
    }
    finals.push_back(std::move(info));
  }
  if (finals.empty()) return fail("池中无 mipmap 条目，无图标可写");
  // D-INT-128：string/app_name 条目（id 0x7f020000，值即应用 label
  // 文本；aapt2 与 Aster 的 arsc 都有该类型，我方此前缺失）。label
  // 为空时跳过 string 条目不报错（清单 label 仍保持字面量不变）。
  if (!app_label.empty()) {
    FinalInfo app_name;
    app_name.id = 0x7f020000;
    app_name.type = "string";
    app_name.name = "app_name";
    app_name.by_density[0] = app_label;
    finals.push_back(std::move(app_name));
  }
  std::sort(finals.begin(), finals.end(),
            [](const FinalInfo& a, const FinalInfo& b) { return a.id < b.id; });

  // 串池内容（均按 aapt2 口径排序/编码）。
  std::set<std::string> global_set;
  for (const FinalInfo& f : finals)
    for (const auto& kv : f.by_density) global_set.insert(kv.second);
  std::vector<std::string> global(global_set.begin(), global_set.end());
  std::map<std::string, uint32_t> global_index;
  for (size_t i = 0; i < global.size(); ++i) global_index[global[i]] = i;
  // 类型按 type_id 升序（typeStrings 以 type_id-1 索引）。
  std::map<uint32_t, std::string> type_by_id;
  for (const FinalInfo& f : finals)
    type_by_id[(f.id >> 16) & 0xFF] = f.type;
  std::vector<std::string> type_names;
  for (const auto& kv : type_by_id) type_names.push_back(kv.second);
  std::set<std::string> key_set;
  for (const FinalInfo& f : finals) key_set.insert(f.name);
  std::vector<std::string> keys(key_set.begin(), key_set.end());
  std::map<std::string, uint32_t> key_index;
  for (size_t i = 0; i < keys.size(); ++i) key_index[keys[i]] = i;

  // ---- 组装 ----
  std::vector<uint8_t> out;
  AppendU16(&out, 0x0002);
  AppendU16(&out, 12);
  AppendU32(&out, 0);  // 总 size 回填
  AppendU32(&out, 1);  // packageCount
  std::vector<uint8_t> global_pool = BuildStringPool(global, true);
  out.insert(out.end(), global_pool.begin(), global_pool.end());

  // package chunk（header 288 + 两串池 + TypeSpec/Type，size 回填）。
  size_t pkg_start = out.size();
  AppendU16(&out, 0x0200);
  AppendU16(&out, 288);
  AppendU32(&out, 0);  // size 回填
  AppendU32(&out, 0x7F);  // package id
  std::vector<uint16_t> pkg_u16 = Utf8ToUtf16(package_name);
  for (int i = 0; i < 128; ++i)
    AppendU16(&out, i < static_cast<int>(pkg_u16.size()) ? pkg_u16[i] : 0);
  // typeStrings 紧跟 288 字节包头（先占位，5 个尾字段写完后再回填；
  // 268 是未含尾字段的错值——自读解析器按偏移取池，会验出来）。
  size_t type_strings_off_pos = out.size();
  AppendU32(&out, 0);  // typeStrings 回填
  AppendU32(&out, 0);  // lastPublicType（aapt2 同款 0）
  size_t key_strings_off_pos = out.size();
  AppendU32(&out, 0);  // keyStrings 回填
  AppendU32(&out, 0);  // lastPublicKey（aapt2 同款 0）
  AppendU32(&out, 0);  // typeIdOffset（aapt2 同款 0）
  AppendU32At(&out, type_strings_off_pos,
              static_cast<uint32_t>(out.size() - pkg_start));
  std::vector<uint8_t> type_pool = BuildStringPool(type_names, false);
  out.insert(out.end(), type_pool.begin(), type_pool.end());
  size_t key_strings_off = out.size() - pkg_start;
  AppendU32At(&out, key_strings_off_pos,
              static_cast<uint32_t>(key_strings_off));
  std::vector<uint8_t> key_pool = BuildStringPool(keys, true);
  out.insert(out.end(), key_pool.begin(), key_pool.end());

  // 按类型分组条目（type_id 升序）；每类型 1 个 TypeSpec，
  // 每 density 1 个 Type chunk（内含该类型全部条目）。
  std::map<uint32_t, std::vector<const FinalInfo*>> by_type;
  for (const FinalInfo& f : finals)
    by_type[(f.id >> 16) & 0xFF].push_back(&f);
  for (const auto& tp : by_type) {
    uint32_t type_id = tp.first;
    const std::vector<const FinalInfo*>& entries = tp.second;
    uint32_t entry_count = static_cast<uint32_t>(entries.size());
    // TypeSpec：flags 按条目定（aapt2 同款）：有非零密度 config 的
    // 条目 0x100（如 mipmap），只有默认 config 的条目 0x0（如
    // string；真 aapt2 2.19 实测）。
    AppendU16(&out, 0x0202);
    AppendU16(&out, 16);
    AppendU32(&out, 16 + 4 * entry_count);
    out.push_back(static_cast<uint8_t>(type_id));
    out.push_back(0);
    AppendU16(&out, 0);
    AppendU32(&out, entry_count);
    for (const FinalInfo* f : entries) {
      bool has_density = false;
      for (const auto& kv : f->by_density)
        if (kv.first != 0) has_density = true;
      AppendU32(&out, has_density ? 0x100 : 0x0);
    }
    // 各 density（升序）的 Type chunk。
    std::set<uint16_t> densities;
    for (const FinalInfo* f : entries)
      for (const auto& kv : f->by_density) densities.insert(kv.first);
    for (uint16_t density : densities) {
      std::vector<uint8_t> cfg = BuildConfig(density);
      // Type chunk 头 = 20 字节 + config；entriesStart = 头 + 偏移表；
      // size = entriesStart + 16 × 实有条目数（NO_ENTRY 的不占字节）。
      uint32_t header_size = 20 + static_cast<uint32_t>(cfg.size());
      uint32_t entries_start = header_size + 4 * entry_count;
      uint32_t present = 0;
      for (const FinalInfo* f : entries)
        if (f->by_density.find(density) != f->by_density.end()) ++present;
      AppendU16(&out, 0x0201);
      AppendU16(&out, static_cast<uint16_t>(header_size));
      AppendU32(&out, entries_start + 16 * present);
      out.push_back(static_cast<uint8_t>(type_id));
      out.push_back(0);
      AppendU16(&out, 0);
      AppendU32(&out, entry_count);
      AppendU32(&out, entries_start);
      out.insert(out.end(), cfg.begin(), cfg.end());
      // entry 偏移表（无该 density 的条目记 NO_ENTRY）。
      std::vector<uint32_t> offsets;
      size_t cursor = 0;
      for (const FinalInfo* f : entries) {
        auto it = f->by_density.find(density);
        if (it == f->by_density.end()) {
          offsets.push_back(0xFFFFFFFFu);
        } else {
          offsets.push_back(static_cast<uint32_t>(cursor));
          cursor += 16;
        }
      }
      for (uint32_t o : offsets) AppendU32(&out, o);
      // entries（16 字节/个：ResTable_entry 8 + Res_value 8）。
      for (const FinalInfo* f : entries) {
        auto it = f->by_density.find(density);
        if (it == f->by_density.end()) continue;
        AppendU16(&out, 8);  // entry size
        AppendU16(&out, 0);  // entry flags
        AppendU32(&out, key_index[f->name]);
        AppendU16(&out, 8);  // value size
        out.push_back(0);    // value res0
        out.push_back(0x03);  // dataType = TYPE_STRING
        AppendU32(&out, global_index[it->second]);
      }
    }
  }
  AppendU32At(&out, pkg_start + 4,
              static_cast<uint32_t>(out.size() - pkg_start));
  AppendU32At(&out, 4, static_cast<uint32_t>(out.size()));

  // ---- 自读校验：entry 数 = 池 mipmap 行数 + string 行，ID 与
  // (density → 文件/值) 逐项相等 ----
  std::string parsed_pkg;
  std::vector<ArscEntry> parsed;
  if (!ParseResourcesArsc(out, &parsed_pkg, &parsed))
    return fail("自读解析失败");
  if (parsed_pkg != package_name) return fail("自读包名不一致");
  std::map<uint32_t, std::map<uint16_t, std::string>> want;
  for (const FinalInfo& f : finals) want[f.id] = f.by_density;
  std::map<uint32_t, std::map<uint16_t, std::string>> got;
  for (const ArscEntry& e : parsed) got[e.id][e.density] = e.file;
  if (got != want) return fail("自读 entry 数/ID/文件与池不一致");
  return out;
}

}  // namespace tiedirect
