// cmd_verify_apk.cpp — tiecc verify-apk 实现（STAGE1-DESIGN.md §7.5、D 组 §6.6）。
//
// 与 build-apk 内存内自验（V-S1–V-S5）共用 verifyApkBytes：同一套检查
// 逻辑，输入一个是内存字节、一个是盘上文件。
// 本文件含自写 CRC-32 / Base64 / ZIP 中央目录解析 / AXML 最小解析器 /
// APK Signing Block v2+v3 结构解析与 content digest 重算；SHA-256 改用
// src/common/crypto.h（D-CLI-3 部分解决——CRC-32/Base64/ZIP/AXML/签名块
// 仍是 CLI 内实现，待与打包组 apk_verify 的 V-S1–V-S5 对齐后再迁移）。
// 均按公开格式规范（FIPS 180-4、APK Signature Scheme v2/v3、AXML）
// 从零写出，未复用任何第三方实现。
#include "cmd_verify_apk.h"
#include "options.h"  // closestWord（CLI-001“是否指”提示）

#include "common/crypto.h"  // sha256 / sha256_hex
#include "packaging/linker.h"  // elf_needed_libraries（D-INT-24）
#include "packaging/signer.h"  // kSigAlgRsaPkcs1Sha256 (D-INT-18)

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>

#ifdef TIECC_HAVE_ZLIB
#include <zlib.h>
#endif

namespace tiedirect {
namespace {

// SHA-256：改用 src/common/crypto.h（D-CLI-3 部分解决；本文件原来自写实现
// 已删，与 common 的逐字节一致——v1/v2/v3 摘要重算仍走同一算法）。
// tieccSha256 / tieccSha256Bytes 见文件末尾的薄适配层（供 cmd_new 回退
// 路径共用）。

// ---------------------------------------------------------------------------
// CRC-32（IEEE 802.3 多项式 0xEDB88320）
// ---------------------------------------------------------------------------
uint32_t crc32Impl(const uint8_t* data, size_t size) {
  static uint32_t table[256];
  static bool built = false;
  if (!built) {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int j = 0; j < 8; ++j) {
        c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
      }
      table[i] = c;
    }
    built = true;
  }
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < size; ++i) {
    crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
  }
  return crc ^ 0xFFFFFFFFu;
}

// ---------------------------------------------------------------------------
// Base64（RFC 4648，标准字母表）
// ---------------------------------------------------------------------------
std::string base64Encode(const uint8_t* data, size_t size) {
  static const char* alphabet =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  for (size_t i = 0; i < size; i += 3) {
    size_t rem = size - i;
    uint32_t v = static_cast<uint32_t>(data[i]) << 16;
    if (rem > 1) v |= static_cast<uint32_t>(data[i + 1]) << 8;
    if (rem > 2) v |= data[i + 2];
    out += alphabet[(v >> 18) & 0x3F];
    out += alphabet[(v >> 12) & 0x3F];
    out += rem > 1 ? alphabet[(v >> 6) & 0x3F] : '=';
    out += rem > 2 ? alphabet[v & 0x3F] : '=';
  }
  return out;
}

// ---------------------------------------------------------------------------
// 小端读数（带越界检查）
// ---------------------------------------------------------------------------
struct Reader {
  const uint8_t* p = nullptr;
  size_t n = 0;
  size_t off = 0;
  bool u8(uint8_t& v) {
    if (off + 1 > n) return false;
    v = p[off++];
    return true;
  }
  bool u16(uint16_t& v) {
    if (off + 2 > n) return false;
    v = static_cast<uint16_t>(p[off] | (p[off + 1] << 8));
    off += 2;
    return true;
  }
  bool u32(uint32_t& v) {
    if (off + 4 > n) return false;
    v = static_cast<uint32_t>(p[off]) | (static_cast<uint32_t>(p[off + 1]) << 8) |
        (static_cast<uint32_t>(p[off + 2]) << 16) |
        (static_cast<uint32_t>(p[off + 3]) << 24);
    off += 4;
    return true;
  }
  bool u64(uint64_t& v) {
    if (off + 8 > n) return false;
    v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(p[off + i]) << (i * 8);
    off += 8;
    return true;
  }
  bool bytes(size_t count, const uint8_t*& out) {
    if (off + count > n) return false;
    out = p + off;
    off += count;
    return true;
  }
  bool skip(size_t count) {
    if (off + count > n) return false;
    off += count;
    return true;
  }
};

uint16_t readU16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] | (p[1] << 8));
}
uint32_t readU32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}
uint64_t readU64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(p[i]) << (i * 8);
  return v;
}

// ---------------------------------------------------------------------------
// ZIP：中央目录解析 + 条目数据读取
// ---------------------------------------------------------------------------
struct ZipEntry {
  std::string name;
  uint16_t method = 0;
  uint16_t flags = 0;
  uint32_t crc = 0;
  uint32_t comp_size = 0;
  uint32_t uncomp_size = 0;
  uint32_t local_offset = 0;
  uint32_t data_offset = 0;
};

struct ZipFile {
  bool ok = false;
  bool not_a_zip = false;
  std::string error;
  std::vector<ZipEntry> entries;
  std::map<std::string, size_t> by_name;
  uint32_t cd_offset = 0;
};

ZipFile parseZip(const std::vector<uint8_t>& bytes) {
  ZipFile zf;
  if (bytes.size() < 22) {
    zf.not_a_zip = true;
    zf.error = "文件过小，不是 ZIP";
    return zf;
  }
  // 找 EOCD（从尾部向前扫，注释最长 64 KiB）。
  size_t scan_start = bytes.size() > (65557 + 22) ? bytes.size() - (65557 + 22) : 0;
  size_t eocd = SIZE_MAX;
  for (size_t i = bytes.size() - 22;; --i) {
    if (readU32(bytes.data() + i) == 0x06054b50) {
      eocd = i;
      break;
    }
    if (i == scan_start) break;
  }
  if (eocd == SIZE_MAX) {
    zf.not_a_zip = true;
    zf.error = "找不到 EOCD，不是 ZIP 文件";
    return zf;
  }
  Reader r{bytes.data() + eocd, bytes.size() - eocd, 0};
  uint32_t sig = 0;
  uint16_t disk = 0, cd_disk = 0, entries_disk = 0, entries_total = 0;
  uint32_t cd_size = 0, cd_offset = 0;
  uint16_t comment_len = 0;
  if (!r.u32(sig) || !r.u16(disk) || !r.u16(cd_disk) || !r.u16(entries_disk) ||
      !r.u16(entries_total) || !r.u32(cd_size) || !r.u32(cd_offset) ||
      !r.u16(comment_len)) {
    zf.error = "EOCD 结构不完整";
    return zf;
  }
  if (disk != 0 || cd_disk != 0 || entries_disk != entries_total) {
    zf.error = "多盘 ZIP 不支持";
    return zf;
  }
  if (cd_offset + cd_size > bytes.size() ||
      cd_offset + cd_size > eocd) {
    zf.error = "中央目录超出文件范围";
    return zf;
  }
  zf.cd_offset = cd_offset;
  size_t off = cd_offset;
  for (uint32_t i = 0; i < entries_total; ++i) {
    size_t entry_start = off;
    if (off + 46 > bytes.size() || readU32(bytes.data() + off) != 0x02014b50) {
      zf.error = "中央目录第 " + std::to_string(i) + " 项签名不对";
      return zf;
    }
    Reader e{bytes.data() + off, bytes.size() - off, 0};
    ZipEntry entry;
    uint16_t ver_made = 0, ver_need = 0, name_len = 0, extra_len = 0,
             cmt_len = 0, disk_start = 0, int_attr = 0;
    uint32_t ext_attr = 0;
    uint16_t time = 0, date = 0;
    if (!e.u32(sig) || !e.u16(ver_made) || !e.u16(ver_need) ||
        !e.u16(entry.flags) || !e.u16(entry.method) || !e.u16(time) ||
        !e.u16(date) || !e.u32(entry.crc) || !e.u32(entry.comp_size) ||
        !e.u32(entry.uncomp_size) || !e.u16(name_len) || !e.u16(extra_len) ||
        !e.u16(cmt_len) || !e.u16(disk_start) || !e.u16(int_attr) ||
        !e.u32(ext_attr) || !e.u32(entry.local_offset)) {
      zf.error = "中央目录第 " + std::to_string(i) + " 项结构不完整";
      return zf;
    }
    if (disk_start != 0) {
      zf.error = "多盘 ZIP 不支持（条目 " + std::to_string(i) + "）";
      return zf;
    }
    const uint8_t* name_ptr = nullptr;
    if (!e.bytes(name_len, name_ptr)) {
      zf.error = "中央目录第 " + std::to_string(i) + " 项名字越界";
      return zf;
    }
    entry.name.assign(reinterpret_cast<const char*>(name_ptr), name_len);
    if (zf.by_name.count(entry.name) != 0) {
      zf.error = "条目重名：" + entry.name;
      return zf;
    }
    // 本地文件头 → 数据起始偏移（data descriptor 形态以中央目录为准）。
    if (entry.local_offset + 30 > bytes.size() ||
        readU32(bytes.data() + entry.local_offset) != 0x04034b50) {
      zf.error = "条目 " + entry.name + " 的本地文件头不对";
      return zf;
    }
    uint16_t lh_name = readU16(bytes.data() + entry.local_offset + 26);
    uint16_t lh_extra = readU16(bytes.data() + entry.local_offset + 28);
    entry.data_offset = entry.local_offset + 30 + lh_name + lh_extra;
    if (entry.data_offset + entry.comp_size > bytes.size()) {
      zf.error = "条目 " + entry.name + " 的数据超出文件范围";
      return zf;
    }
    zf.by_name[entry.name] = zf.entries.size();
    zf.entries.push_back(std::move(entry));
    off = entry_start + 46 + name_len + extra_len + cmt_len;
  }
  zf.ok = true;
  return zf;
}

// 读条目未压缩数据。method 0 = STORED，8 = DEFLATED（需 zlib；
// 未编入 zlib 时返回 false 并在 skip_reason 里写明）。
bool readEntryData(const std::vector<uint8_t>& bytes, const ZipEntry& entry,
                   std::vector<uint8_t>& out, std::string& skip_reason) {
  out.clear();
  const uint8_t* data = bytes.data() + entry.data_offset;
  if (entry.method == 0) {
    out.assign(data, data + entry.comp_size);
    return out.size() == entry.uncomp_size;
  }
  if (entry.method == 8) {
#ifdef TIECC_HAVE_ZLIB
    if (entry.uncomp_size == 0) return true;
    out.resize(entry.uncomp_size);
    z_stream zs{};
    zs.next_in = const_cast<Bytef*>(data);
    zs.avail_in = static_cast<uInt>(entry.comp_size);
    zs.next_out = out.data();
    zs.avail_out = static_cast<uInt>(entry.uncomp_size);
    if (inflateInit2(&zs, -15) != Z_OK) return false;
    int ret = inflate(&zs, Z_FINISH);
    bool ok = (ret == Z_STREAM_END && zs.total_out == entry.uncomp_size);
    inflateEnd(&zs);
    return ok;
#else
    skip_reason = "DEFLATED 条目 " + entry.name +
                  " 未解压（本次构建未编入 zlib）";
    return false;
#endif
  }
  skip_reason = "不支持的压缩方法 " + std::to_string(entry.method) + "（条目 " +
                entry.name + "）";
  return false;
}

const ZipEntry* findEntry(const ZipFile& zf, const std::string& name) {
  auto it = zf.by_name.find(name);
  if (it == zf.by_name.end()) return nullptr;
  return &zf.entries[it->second];
}

// ---------------------------------------------------------------------------
// AXML（二进制 XML）最小解析器：只读 Manifest 所需的节点与属性
// ---------------------------------------------------------------------------
struct AxmlInfo {
  bool ok = false;
  std::string error;
  std::string package;
  int min_sdk = -1;
  int target_sdk = -1;
  bool has_code = true;
  bool has_code_present = false;
  bool main_activity = false;
  // D-INT-23：主 Activity 是否显式声明 android:exported=true。
  // targetSdk 31+ 时带 intent-filter 的 activity 缺此声明，安装报
  // "requires that an explicit value for android:exported be defined"。
  bool main_activity_exported = false;
  // D-INT-21：主 activity 的 android:name 是否经资源图解析为
  // 0x01010003。PackageParser 按资源 ID 认属性，资源图为空时
  // activity 看似有 name，安装仍报 does not specify android:name。
  bool activity_name_resolved = false;
  std::string lib_name;
  std::vector<std::string> permissions;
};

std::string utf16UnitsToUtf8(const uint16_t* units, size_t count) {
  std::string out;
  for (size_t i = 0; i < count; ++i) {
    uint32_t cp = units[i];
    if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < count) {
      uint32_t lo = units[i + 1];
      if (lo >= 0xDC00 && lo <= 0xDFFF) {
        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
        ++i;
      }
    }
    if (cp < 0x80) {
      out += static_cast<char>(cp);
    } else if (cp < 0x800) {
      out += static_cast<char>(0xC0 | (cp >> 6));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
      out += static_cast<char>(0xE0 | (cp >> 12));
      out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
      out += static_cast<char>(0xF0 | (cp >> 18));
      out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
      out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    }
  }
  return out;
}

AxmlInfo parseAxml(const uint8_t* data, size_t size) {
  AxmlInfo info;
  if (size < 8 || readU16(data) != 0x0003 || readU16(data + 2) != 8) {
    info.error = "AXML 文件头不对";
    return info;
  }
  // 字符串池（chunk 0x0001）。
  std::vector<std::string> pool;
  size_t off = 8;
  if (off + 8 > size || readU16(data + off) != 0x0001) {
    info.error = "AXML 缺字符串池";
    return info;
  }
  uint32_t pool_size = readU32(data + off + 4);
  if (off + pool_size > size || pool_size < 28) {
    info.error = "AXML 字符串池越界";
    return info;
  }
  uint32_t string_count = readU32(data + off + 8);
  uint32_t flags = readU32(data + off + 16);
  uint32_t strings_start = readU32(data + off + 20);
  bool utf8 = (flags & 0x100) != 0;
  const uint8_t* pool_base = data + off;
  for (uint32_t i = 0; i < string_count; ++i) {
    size_t idx_off = 28 + static_cast<size_t>(i) * 4;
    if (idx_off + 4 > pool_size) {
      info.error = "AXML 字符串池索引越界";
      return info;
    }
    uint32_t str_off = readU32(pool_base + idx_off);
    size_t pos = strings_start + str_off;
    if (pos >= pool_size) {
      info.error = "AXML 字符串偏移越界";
      return info;
    }
    if (utf8) {
      uint32_t len = pool_base[pos];
      size_t hdr = 1;
      if ((len & 0x80) != 0) {
        if (pos + 1 >= pool_size) {
          info.error = "AXML 字符串长度越界";
          return info;
        }
        len = ((len & 0x7F) << 8) | pool_base[pos + 1];
        hdr = 2;
      }
      if (pos + hdr + len > pool_size) {
        info.error = "AXML 字符串内容越界";
        return info;
      }
      pool.push_back(std::string(
          reinterpret_cast<const char*>(pool_base + pos + hdr), len));
    } else {
      if (pos + 2 > pool_size) {
        info.error = "AXML 字符串长度越界";
        return info;
      }
      uint32_t len = readU16(pool_base + pos);
      size_t hdr = 2;
      if ((len & 0x8000) != 0) {
        if (pos + 4 > pool_size) {
          info.error = "AXML 字符串长度越界";
          return info;
        }
        len = ((len & 0x7FFF) << 16) | readU16(pool_base + pos + 2);
        hdr = 4;
      }
      if (pos + hdr + len * 2 > pool_size) {
        info.error = "AXML 字符串内容越界";
        return info;
      }
      pool.push_back(utf16UnitsToUtf8(
          reinterpret_cast<const uint16_t*>(pool_base + pos + hdr), len));
    }
  }
  auto poolStr = [&pool](int32_t idx, std::string& out) -> bool {
    if (idx < 0 || static_cast<size_t>(idx) >= pool.size()) return false;
    out = pool[static_cast<size_t>(idx)];
    return true;
  };

  // 元素栈：每帧记名字与“是否在 activity 内收集”的状态。
  struct Frame {
    std::string name;
    bool in_activity = false;      // 本帧是 activity 元素
    bool main_action = false;      // 该 activity 内见过 MAIN action
    bool launcher_category = false;  // 该 activity 内见过 LAUNCHER category
    bool exported = false;  // D-INT-23：该 activity 的 exported 布尔值
  };
  std::vector<Frame> stack;
  // D-INT-21：资源图（0x0180），按字符串池索引查资源 ID；
  // 出现在此循环之前（AXML 规范顺序：池、资源图、命名空间、元素）。
  std::vector<uint32_t> res_map;
  off += pool_size;
  while (off + 8 <= size) {
    uint16_t type = readU16(data + off);
    uint32_t chunk_size = readU32(data + off + 4);
    if (chunk_size < 8 || off + chunk_size > size) {
      info.error = "AXML chunk 越界（type=" + std::to_string(type) + "）";
      return info;
    }
    if (type == 0x0180) {  // resource map
      uint16_t hdr = readU16(data + off + 2);
      if (hdr >= chunk_size) {
        info.error = "AXML 资源图头越界";
        return info;
      }
      size_t n = (chunk_size - hdr) / 4;
      res_map.clear();
      for (size_t i = 0; i < n; ++i)
        res_map.push_back(readU32(data + off + hdr + 4 * i));
      off += chunk_size;
      continue;
    }
    if (type == 0x0102) {  // start element
      if (chunk_size < 36) {
        info.error = "AXML start element 过短";
        return info;
      }
      // start element 布局（chunk 相对偏移）：0 type/2 headerSize/4 size/
      // 8 lineNumber/12 comment/16 ns/20 name/24 attrStart/26 attrSize/
      // 28 attrCount/30 idIndex/32 classIndex/34 styleIndex。
      int32_t name_idx = static_cast<int32_t>(readU32(data + off + 20));
      uint16_t attr_start = readU16(data + off + 24);
      uint16_t attr_size = readU16(data + off + 26);
      uint16_t attr_count = readU16(data + off + 28);
      std::string elem_name;
      if (!poolStr(name_idx, elem_name)) {
        info.error = "AXML 元素名索引越界";
        return info;
      }
      // 属性表：attr_start 起，每项 20 字节。
      std::map<std::string, std::string> str_attrs;
      std::map<std::string, int32_t> int_attrs;
      std::map<std::string, bool> bool_attrs;
      // D-INT-21：每属性经资源图解析的框架资源 ID（名字索引查表，
      // 索引越界或无资源图时为 0）。
      std::map<std::string, uint32_t> attr_res;
      // 属性表：attr_start 起，每项 20 字节。D-INT-20：attributeStart
      // 以 16 字节节点头末尾为基准（aapt 写 20），属性在 off+16+attr_start。
      for (uint16_t a = 0; a < attr_count; ++a) {
        size_t aoff = off + 16 + attr_start + static_cast<size_t>(a) * attr_size;
        if (aoff + 20 > off + chunk_size) {
          info.error = "AXML 属性越界";
          return info;
        }
        int32_t attr_name_idx = static_cast<int32_t>(readU32(data + aoff + 4));
        uint8_t data_type = data[aoff + 15];
        uint32_t data_value = readU32(data + aoff + 16);
        std::string attr_name;
        if (!poolStr(attr_name_idx, attr_name)) continue;
        uint32_t res_id = 0;
        if (attr_name_idx >= 0 &&
            static_cast<size_t>(attr_name_idx) < res_map.size())
          res_id = res_map[static_cast<size_t>(attr_name_idx)];
        attr_res[attr_name] = res_id;
        if (data_type == 0x03) {  // string
          std::string v;
          if (poolStr(static_cast<int32_t>(data_value), v)) str_attrs[attr_name] = v;
        } else if (data_type == 0x10) {  // int
          int_attrs[attr_name] = static_cast<int32_t>(data_value);
        } else if (data_type == 0x12) {  // boolean
          bool_attrs[attr_name] = data_value != 0;
        }
      }
      // 是否在某个 activity 元素内（action/category/meta-data 是孙辈，
      // 不能只看直接父帧）。
      bool inside_activity = false;
      for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
        if (it->in_activity) {
          inside_activity = true;
          break;
        }
      }
      auto markActivity = [&](bool main_action, bool launcher) {
        for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
          if (it->in_activity) {
            if (main_action) it->main_action = true;
            if (launcher) it->launcher_category = true;
            break;
          }
        }
      };
      if (elem_name == "manifest") {
        auto it = str_attrs.find("package");
        if (it != str_attrs.end()) info.package = it->second;
      } else if (elem_name == "uses-sdk") {
        auto it = int_attrs.find("minSdkVersion");
        if (it != int_attrs.end()) info.min_sdk = it->second;
        it = int_attrs.find("targetSdkVersion");
        if (it != int_attrs.end()) info.target_sdk = it->second;
      } else if (elem_name == "uses-permission") {
        auto it = str_attrs.find("name");
        if (it != str_attrs.end()) info.permissions.push_back(it->second);
      } else if (elem_name == "application") {
        auto it = bool_attrs.find("hasCode");
        if (it != bool_attrs.end()) {
          info.has_code = it->second;
          info.has_code_present = true;
        }
      } else if (elem_name == "activity") {
        // D-INT-21：activity 的 android:name 必须经资源图解析为
        // 0x01010003，否则 PackageParser 认不出它，安装报
        // "<activity> does not specify android:name"。
        auto nit = str_attrs.find("name");
        auto rit = attr_res.find("name");
        if (nit != str_attrs.end() && rit != attr_res.end() &&
            rit->second == 0x01010003) {
          info.activity_name_resolved = true;
        }
        Frame f;
        f.name = "activity";
        f.in_activity = true;
        // D-INT-23：记下本 activity 的 exported（布尔），随帧带到
        // 结束元素处与 MAIN/LAUNCHER 一起判定。
        auto eit = bool_attrs.find("exported");
        if (eit != bool_attrs.end()) f.exported = eit->second;
        stack.push_back(f);
        off += chunk_size;
        continue;
      } else if (elem_name == "action" && inside_activity) {
        auto it = str_attrs.find("name");
        if (it != str_attrs.end() &&
            it->second == "android.intent.action.MAIN") {
          markActivity(true, false);
        }
      } else if (elem_name == "category" && inside_activity) {
        auto it = str_attrs.find("name");
        if (it != str_attrs.end() &&
            it->second == "android.intent.category.LAUNCHER") {
          markActivity(false, true);
        }
      } else if (elem_name == "meta-data" && inside_activity) {
        auto n = str_attrs.find("name");
        auto v = str_attrs.find("value");
        if (n != str_attrs.end() && v != str_attrs.end() &&
            n->second == "android.app.lib_name") {
          info.lib_name = v->second;
        }
      }
      Frame f;
      f.name = elem_name;
      stack.push_back(f);
    } else if (type == 0x0103) {  // end element
      if (!stack.empty()) {
        Frame top = stack.back();
        stack.pop_back();
        if (top.in_activity && top.main_action && top.launcher_category) {
          info.main_activity = true;
          info.main_activity_exported = top.exported;
        }
      }
    }
    // 其余 chunk（namespace、text）跳过。
    off += chunk_size;
  }
  // D-INT-21：主 Activity 按名字看齐全，但 android:name 未经资源图
  // 解析——这是 531cc5c5 包的安装失败根因，必须 FAIL，不能再放过。
  if (info.main_activity && !info.activity_name_resolved) {
    info.error = "AXML activity 的 android:name 未经资源图解析为 "
                 "0x01010003（资源图缺失或编号不对，安装时会报 "
                 "does not specify android:name）";
    return info;
  }
  // D-INT-23：主 Activity 带 intent-filter 却未显式声明
  // android:exported=true——这是 bcc484ca 包的安装失败根因。
  if (info.main_activity && !info.main_activity_exported) {
    info.error = "AXML 主 Activity 未显式声明 android:exported=true"
                 "（targetSdk 31+ 有 intent-filter 时安装会报 "
                 "requires an explicit value for android:exported）";
    return info;
  }
  info.ok = true;
  return info;
}

// ---------------------------------------------------------------------------
// v1（JAR 签名）：MANIFEST.MF / .SF 摘要对照
// ---------------------------------------------------------------------------
// 解析 MF/SF 文本：按空行分节；每节 "Key: value" 行（续行以空格开头，
// 展开时去掉换行与前导空格）。返回 name → SHA-256-Digest（base64）映射，
// 以及主节的 SHA-256-Digest-Manifest（.SF 用）。
bool parseDigestFile(const std::vector<uint8_t>& bytes,
                     std::map<std::string, std::string>& digests,
                     std::string& manifest_digest) {
  std::string text(bytes.begin(), bytes.end());
  std::vector<std::string> lines;
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t eol = text.find('\n', pos);
    std::string line = eol == std::string::npos
                           ? text.substr(pos)
                           : text.substr(pos, eol - pos);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    lines.push_back(line);
    if (eol == std::string::npos) break;
    pos = eol + 1;
  }
  // 续行展开。
  std::vector<std::string> unfolded;
  for (const auto& line : lines) {
    if (!line.empty() && line[0] == ' ' && !unfolded.empty()) {
      unfolded.back() += line.substr(1);
    } else {
      unfolded.push_back(line);
    }
  }
  std::string current_name;
  for (const auto& line : unfolded) {
    if (line.empty()) {
      current_name.clear();
      continue;
    }
    size_t colon = line.find(':');
    if (colon == std::string::npos) return false;
    std::string key = line.substr(0, colon);
    std::string value = line.substr(colon + 1);
    if (!value.empty() && value[0] == ' ') value = value.substr(1);
    if (key == "Name") {
      current_name = value;
    } else if (key == "SHA-256-Digest" && !current_name.empty()) {
      digests[current_name] = value;
    } else if (key == "SHA-256-Digest-Manifest") {
      manifest_digest = value;
    }
  }
  return true;
}

// ---------------------------------------------------------------------------
// APK Signing Block v2/v3：结构解析 + content digest 重算
// ---------------------------------------------------------------------------
bool findSigningBlock(const std::vector<uint8_t>& bytes, uint32_t cd_offset,
                      size_t& block_start, size_t& block_size_out) {
  if (cd_offset < 24) return false;
  size_t footer = cd_offset - 24;
  uint64_t block_size = readU64(bytes.data() + footer);
  // 规范：size 字段 = 除首个 size 字段外的块长度（pairs + 尾 size + magic），
  // 块在盘上的总长 = size + 8（D-INT-13：此前把 size 当作总长，少算 8
  // 字节，导致对真实签名器产出的 APK 误报“缺 APK Signing Block”；
  // 夹具 build_signing_block 写了同样的错误约定，互相印证才未暴露）。
  if (block_size < 24 || block_size + 8 > cd_offset) return false;
  size_t start = cd_offset - static_cast<size_t>(block_size) - 8;
  if (readU64(bytes.data() + start) != block_size) return false;
  static const char kMagic[16] = {'A', 'P', 'K', ' ', 'S', 'i', 'g', ' ',
                                  'B', 'l', 'o', 'c', 'k', ' ', '4', '2'};
  if (std::memcmp(bytes.data() + cd_offset - 16, kMagic, 16) != 0) {
    return false;
  }
  block_start = start;
  block_size_out = static_cast<size_t>(block_size) + 8;
  return true;
}

// 在 signing block 内找指定 id 的值（返回其字节范围）。
bool findSigningBlockValue(const std::vector<uint8_t>& bytes,
                           size_t block_start, size_t block_size,
                           uint32_t want_id, size_t& value_off,
                           size_t& value_len) {
  size_t pos = block_start + 8;
  size_t end = block_start + block_size - 24;
  while (pos + 12 <= end) {
    uint64_t len = readU64(bytes.data() + pos);
    if (len < 4 || pos + 8 + len > end) return false;
    uint32_t id = readU32(bytes.data() + pos + 8);
    if (id == want_id) {
      value_off = pos + 12;
      value_len = static_cast<size_t>(len) - 4;
      return true;
    }
    pos += 8 + static_cast<size_t>(len);
  }
  return false;
}

// 读长度前缀字段：u32 长度 + 内容。成功返回 true 并前进。
bool readLp32(Reader& r, const uint8_t*& out, size_t& len) {
  uint32_t n = 0;
  if (!r.u32(n)) return false;
  if (r.off + n > r.n) return false;
  out = r.p + r.off;
  len = n;
  r.off += n;
  return true;
}

// 从 v2/v3 signer 的 signed_data 里提取 algo 0x0103（PKCS#1 + SHA-256，D-INT-18）的 digest，
// 以及首个证书字节（供指纹打印）。
bool extractV2Digest(const uint8_t* value, size_t value_len,
                     std::vector<uint8_t>& digest_out,
                     std::vector<uint8_t>& first_cert_out) {
  Reader r{value, value_len, 0};
  // Block value = Lp(sequence of signers) (D-INT-17): 先读外层长度前缀，
  // 再在序列内逐项读 signer。D-INT-14 的教训：此处此前直接按 signer
  // 读，与签名器同错、互相印证。
  uint32_t seq_len = 0;
  if (!r.u32(seq_len)) return false;
  if (seq_len > r.n - r.off) return false;
  Reader seq{value + r.off, static_cast<size_t>(seq_len), 0};
  while (seq.off < seq.n) {
    uint32_t signer_len = 0;
    if (!seq.u32(signer_len)) return false;
    if (signer_len > seq.n - seq.off) return false;
    Reader s{seq.p + seq.off, static_cast<size_t>(signer_len), 0};
    seq.off += static_cast<size_t>(signer_len);
    const uint8_t* signed_data = nullptr;
    size_t signed_data_len = 0;
    if (!readLp32(s, signed_data, signed_data_len)) return false;
    Reader sd{signed_data, signed_data_len, 0};
    const uint8_t* digests = nullptr;
    size_t digests_len = 0;
    if (!readLp32(sd, digests, digests_len)) return false;
    Reader d{digests, digests_len, 0};
    while (d.off < d.n) {
      const uint8_t* rec = nullptr;
      size_t rec_len = 0;
      if (!readLp32(d, rec, rec_len)) return false;
      Reader rec_r{rec, rec_len, 0};
      uint32_t algo = 0;
      const uint8_t* dg = nullptr;
      size_t dg_len = 0;
      if (!rec_r.u32(algo)) return false;
      if (!readLp32(rec_r, dg, dg_len)) return false;
      if (algo == kSigAlgRsaPkcs1Sha256) {
        digest_out.assign(dg, dg + dg_len);
      }
    }
    const uint8_t* certs = nullptr;
    size_t certs_len = 0;
    if (!readLp32(sd, certs, certs_len)) return false;
    Reader c{certs, certs_len, 0};
    if (c.off < c.n) {
      const uint8_t* cert = nullptr;
      size_t cert_len = 0;
      if (readLp32(c, cert, cert_len)) {
        first_cert_out.assign(cert, cert + cert_len);
      }
    }
    if (!digest_out.empty()) return true;
  }
  return !digest_out.empty();
}

// v3 signer：Block value = Lp(sequence of signers) (D-INT-17)；signer 内
// signed_data 后跟 minSDK/maxSDK，再是 signatures 与 public key。
bool extractV3Digest(const uint8_t* value, size_t value_len,
                     std::vector<uint8_t>& digest_out) {
  Reader r{value, value_len, 0};
  uint32_t seq_len = 0;
  if (!r.u32(seq_len)) return false;
  if (seq_len > r.n - r.off) return false;
  Reader seq{value + r.off, static_cast<size_t>(seq_len), 0};
  while (seq.off < seq.n) {
    uint32_t signer_len = 0;
    if (!seq.u32(signer_len)) return false;
    if (signer_len > seq.n - seq.off) return false;
    Reader s{seq.p + seq.off, signer_len, 0};
    seq.off += signer_len;
    const uint8_t* signed_data = nullptr;
    size_t signed_data_len = 0;
    if (!readLp32(s, signed_data, signed_data_len)) return false;
    Reader sd{signed_data, signed_data_len, 0};
    const uint8_t* digests = nullptr;
    size_t digests_len = 0;
    if (!readLp32(sd, digests, digests_len)) return false;
    Reader d{digests, digests_len, 0};
    while (d.off < d.n) {
      const uint8_t* rec = nullptr;
      size_t rec_len = 0;
      if (!readLp32(d, rec, rec_len)) return false;
      Reader rec_r{rec, rec_len, 0};
      uint32_t algo = 0;
      const uint8_t* dg = nullptr;
      size_t dg_len = 0;
      if (!rec_r.u32(algo)) return false;
      if (!readLp32(rec_r, dg, dg_len)) return false;
      if (algo == kSigAlgRsaPkcs1Sha256) {
        digest_out.assign(dg, dg + dg_len);
      }
    }
    if (!digest_out.empty()) return true;
  }
  return !digest_out.empty();
}

// v2/v3 content digest（规范）：三段 [块前内容][中央目录][EOCD]，EOCD 的
// cd_offset 字段须置为签名块偏移（block_start），分块按段切（每段各自
// 按 1 MiB 切块），终值 SHA256(0x5A || 块数 || 各块摘要直接拼接）。
// D-INT-19：此前这里把三段拼成一条流再切块、EOCD 用原样（最终 cd_offset），
// 与签名器同错互相印证；apksigner 按段切块才暴露。现直接复用
// apk_content_digest_sha256（packaging/signer.h），不再自备一份实现。
std::vector<uint8_t> v2ContentDigest(const uint8_t* bytes, size_t size,
                                     size_t block_start, uint32_t cd_offset) {
  std::vector<uint8_t> apk(bytes, bytes + size);
  return apk_content_digest_sha256(apk, cd_offset - block_start);
}

}  // namespace

std::vector<uint8_t> tieccSha256Bytes(const uint8_t* data, size_t size) {
  std::array<uint8_t, 32> d = sha256(data, size);
  return std::vector<uint8_t>(d.begin(), d.end());
}

std::string tieccSha256(const uint8_t* data, size_t size) {
  return sha256_hex(data, size);
}

VerifyResult verifyApkBytes(const std::vector<uint8_t>& bytes, bool verbose) {
  (void)verbose;  // 细节一律写进 VerifyItem.detail，由调用方决定是否打印
  VerifyResult result;
  auto addItem = [&result](const std::string& name, const std::string& status,
                           const std::string& detail) {
    VerifyItem item;
    item.name = name;
    item.status = status;
    item.detail = detail;
    result.items.push_back(item);
  };
  auto anyFail = [&result]() {
    for (const auto& it : result.items) {
      if (it.status == "FAIL") return true;
    }
    return false;
  };

  ZipFile zf = parseZip(bytes);
  if (!zf.ok) {
    addItem("zip 结构", "FAIL", zf.error);
    result.passed = false;
    result.usage_error = zf.not_a_zip;  // 不是 ZIP → 用法错误（退出码 2）
    return result;
  }
  // ---- zip 结构：条目数、CRC 重算 ----
  {
    size_t checked = 0;
    size_t skipped = 0;
    std::string fail_detail;
    for (const auto& entry : zf.entries) {
      std::vector<uint8_t> data;
      std::string skip;
      if (!readEntryData(bytes, entry, data, skip)) {
        if (!skip.empty()) {
          ++skipped;
          continue;
        }
        fail_detail = "条目 " + entry.name + " 解压失败";
        break;
      }
      if (crc32Impl(data.data(), data.size()) != entry.crc) {
        fail_detail = "条目 " + entry.name + " CRC 不一致";
        break;
      }
      ++checked;
    }
    if (!fail_detail.empty()) {
      addItem("zip 结构", "FAIL", fail_detail);
    } else if (skipped > 0) {
      addItem("zip 结构", "ok",
              std::to_string(zf.entries.size()) + " 个条目，CRC 已验 " +
                  std::to_string(checked) + " 个，跳过 " +
                  std::to_string(skipped) + " 个（" +
                  "DEFLATED 条目未解压，本次构建未编入 zlib）");
    } else {
      addItem("zip 结构", "ok",
              std::to_string(zf.entries.size()) + " 个条目，CRC 全过，无重名");
    }
  }

  // ---- v1 签名 ----
  std::vector<uint8_t> manifest_bytes;
  {
    const ZipEntry* mf = findEntry(zf, "META-INF/MANIFEST.MF");
    if (mf == nullptr) {
      addItem("v1 签名", "FAIL", "缺 META-INF/MANIFEST.MF");
    } else {
      std::string skip;
      if (!readEntryData(bytes, *mf, manifest_bytes, skip)) {
        addItem("v1 签名", "FAIL", "MANIFEST.MF 解压失败");
      } else {
        std::map<std::string, std::string> digests;
        std::string manifest_digest;
        bool parse_ok = parseDigestFile(manifest_bytes, digests, manifest_digest);
        std::string fail;
        if (!parse_ok) {
          fail = "MANIFEST.MF 解析失败";
        } else {
          // 每个非 META-INF 条目须有摘要且一致。
          for (const auto& entry : zf.entries) {
            if (entry.name.rfind("META-INF/", 0) == 0) continue;
            auto it = digests.find(entry.name);
            if (it == digests.end()) {
              fail = "MANIFEST.MF 缺条目 " + entry.name + " 的摘要";
              break;
            }
            std::vector<uint8_t> data;
            std::string sk;
            if (!readEntryData(bytes, entry, data, sk)) {
              if (!sk.empty()) continue;  // 解压跳过的条目不判 FAIL
              fail = "条目 " + entry.name + " 解压失败";
              break;
            }
            std::string actual =
                base64Encode(tieccSha256Bytes(data.data(), data.size()).data(), 32);
            if (actual != it->second) {
              fail = "条目 " + entry.name + " 的 SHA-256 摘要与 MANIFEST.MF 不一致";
              break;
            }
          }
        }
        // .SF：MANIFEST.MF 自身的摘要 + .RSA 结构检查。
        std::string sf_name, rsa_name;
        for (const auto& entry : zf.entries) {
          if (entry.name.size() > 9 &&
              entry.name.rfind("META-INF/", 0) == 0 &&
              entry.name.compare(entry.name.size() - 3, 3, ".SF") == 0) {
            sf_name = entry.name;
          }
          if (entry.name.size() > 10 &&
              entry.name.rfind("META-INF/", 0) == 0 &&
              (entry.name.compare(entry.name.size() - 4, 4, ".RSA") == 0 ||
               entry.name.compare(entry.name.size() - 4, 4, ".DSA") == 0)) {
            rsa_name = entry.name;
          }
        }
        if (fail.empty() && sf_name.empty()) {
          fail = "缺 META-INF/*.SF";
        }
        if (fail.empty()) {
          const ZipEntry* sf = findEntry(zf, sf_name);
          std::vector<uint8_t> sf_bytes;
          std::string sk;
          if (!readEntryData(bytes, *sf, sf_bytes, sk)) {
            fail = sf_name + " 解压失败";
          } else {
            std::map<std::string, std::string> sf_digests;
            std::string sf_manifest_digest;
            if (!parseDigestFile(sf_bytes, sf_digests, sf_manifest_digest)) {
              fail = sf_name + " 解析失败";
            } else if (sf_manifest_digest.empty()) {
              fail = sf_name + " 缺 SHA-256-Digest-Manifest";
            } else {
              std::string actual = base64Encode(
                  tieccSha256Bytes(manifest_bytes.data(), manifest_bytes.size())
                      .data(),
                  32);
              if (actual != sf_manifest_digest) {
                fail = sf_name + " 的 MANIFEST.MF 摘要不一致";
              }
            }
          }
        }
        if (fail.empty() && rsa_name.empty()) {
          fail = "缺 META-INF/*.RSA（签名块缺失）";
        }
        if (fail.empty()) {
          const ZipEntry* rsa = findEntry(zf, rsa_name);
          std::vector<uint8_t> rsa_bytes;
          std::string sk;
          if (!readEntryData(bytes, *rsa, rsa_bytes, sk)) {
            fail = rsa_name + " 解压失败";
          } else if (rsa_bytes.empty() || rsa_bytes[0] != 0x30) {
            fail = rsa_name + " 不是 DER SEQUENCE（PKCS#7 结构不对）";
          }
        }
        if (!fail.empty()) {
          addItem("v1 签名", "FAIL", fail);
        } else {
          addItem("v1 签名", "ok",
                  "全部条目摘要与 MANIFEST.MF 一致，.SF 摘要一致，.RSA "
                  "结构正常（RSA 验签跳过，待打包组，见 D-CLI-7）");
        }
      }
    }
  }

  // ---- v2 / v3 签名 ----
  std::vector<uint8_t> v2_digest;
  std::vector<uint8_t> recomputed;  // 内容重算的 content digest（v3 对照用）
  {
    size_t block_start = 0, block_size = 0;
    if (!findSigningBlock(bytes, zf.cd_offset, block_start, block_size)) {
      addItem("v2 签名", "FAIL", "缺 APK Signing Block");
      addItem("v3 签名", "FAIL", "缺 APK Signing Block");
    } else {
      size_t value_off = 0, value_len = 0;
      if (!findSigningBlockValue(bytes, block_start, block_size, 0x7109871a,
                                 value_off, value_len)) {
        addItem("v2 签名", "FAIL", "APK Signing Block 里无 v2 块（id 0x7109871a）");
      } else {
        std::vector<uint8_t> cert;
        if (!extractV2Digest(bytes.data() + value_off, value_len, v2_digest,
                             cert)) {
          addItem("v2 签名", "FAIL", "v2 块结构解析失败");
        } else {
          std::vector<uint8_t> expect =
              v2ContentDigest(bytes.data(), bytes.size(), block_start,
                              zf.cd_offset);
          recomputed = expect;
          if (expect != v2_digest) {
            addItem("v2 签名", "FAIL", "content digest 与 v2 块内摘要不一致");
          } else {
            std::string detail = "content digest 一致（SHA-256）";
            if (!cert.empty()) {
              detail += "；签名者证书指纹前 16 位：" +
                        tieccSha256(cert.data(), cert.size()).substr(0, 16);
            }
            detail += "（RSA 验签跳过，待打包组，见 D-CLI-7）";
            addItem("v2 签名", "ok", detail);
          }
        }
      }
      if (!findSigningBlockValue(bytes, block_start, block_size, 0xf05368c0,
                                 value_off, value_len)) {
        addItem("v3 签名", "FAIL", "APK Signing Block 里无 v3 块（id 0xf05368c0）");
      } else {
        std::vector<uint8_t> v3_digest;
        if (!extractV3Digest(bytes.data() + value_off, value_len, v3_digest)) {
          addItem("v3 签名", "FAIL", "v3 块结构解析失败");
        } else if (v2_digest.empty()) {
          addItem("v3 签名", "FAIL", "v2 摘要缺失，无法对照 v3");
        } else if (v3_digest != v2_digest) {
          addItem("v3 签名", "FAIL", "v3 摘要与 v2 摘要不一致");
        } else if (!recomputed.empty() && v3_digest != recomputed) {
          // 只对照 v2 存储摘要不够：内容被改后 v2/v3 存储摘要仍彼此一致，
          // 须同时对照重算值，否则篡改包的 v3 会误报 ok。
          addItem("v3 签名", "FAIL", "v3 摘要与内容重算摘要不一致");
        } else {
          addItem("v3 签名", "ok",
                  "摘要与 v2 一致且与内容重算一致（RSA 验签跳过，待打包组，"
                  "见 D-CLI-7）");
        }
      }
    }
  }

  // ---- .so 页对齐（默认页大小 4096） ----
  {
    size_t so_count = 0;
    std::string fail;
    std::string list;
    for (const auto& entry : zf.entries) {
      if (entry.name.size() >= 3 &&
          entry.name.compare(entry.name.size() - 3, 3, ".so") == 0) {
        ++so_count;
        if (!list.empty()) list += "、";
        list += entry.name;
        if (entry.data_offset % 4096 != 0) {
          fail = ".so 数据偏移未按 4096 对齐：" + entry.name + "（偏移 " +
                 std::to_string(entry.data_offset) + "）";
          break;
        }
      }
    }
    if (!fail.empty()) {
      addItem(".so 对齐", "FAIL", fail);
    } else if (so_count == 0) {
      addItem(".so 对齐", "FAIL", "包内无 .so");
    } else {
      addItem(".so 对齐", "ok",
              std::to_string(so_count) + " 个 .so，数据偏移均按 4096 对齐（" +
                  list + "）");
    }
  }

  // ---- .so 动态依赖（D-INT-24）：禁宿主 glibc ----
  // bionic 没有符号版本机制，也不提供 libc.so.6；宿主交叉 gcc 链
  // 出的 .so（DT_NEEDED libc.so.6、VERNEED 登记 GLIBC_*）在真机
  // dlopen 时直接失败，表现为“安装成功、打开闪退”。本项检查把这
  // 类问题拦在发包前（抄 Aster validate_apk.py [3b] 的思路）。
  // 无 .dynamic/.gnu.version_r 段的 .so（如 CLI 夹具的手工最小
  // ELF 头）不含动态依赖，跳过不判。
  {
    std::string fail;
    std::string checked;
    for (const auto& entry : zf.entries) {
      if (entry.name.size() < 3 ||
          entry.name.compare(entry.name.size() - 3, 3, ".so") != 0)
        continue;
      std::vector<uint8_t> so_bytes;
      std::string skip;
      if (!readEntryData(bytes, entry, so_bytes, skip)) continue;
      if (elf_machine(so_bytes) != 183) continue;
      for (const std::string& lib : elf_needed_libraries(so_bytes)) {
        if (lib == "libc.so.6") {
          fail = ".so " + entry.name +
                 " 依赖宿主 glibc（DT_NEEDED libc.so.6），真机 bionic "
                 "无法加载，须用 NDK clang 重链";
          break;
        }
      }
      if (!fail.empty()) break;
      for (const std::string& name : elf_verneed_names(so_bytes)) {
        if (name == "libc.so.6" ||
            name.rfind("GLIBC_", 0) == 0) {
          fail = ".so " + entry.name + " 含宿主 glibc 版本引用（" + name +
                 "），真机 bionic 没有符号版本机制，须用 NDK clang 重链";
          break;
        }
      }
      if (!fail.empty()) break;
      if (!checked.empty()) checked += "、";
      checked += entry.name;
    }
    if (!fail.empty()) {
      addItem(".so 动态依赖", "FAIL", fail);
    } else {
      addItem(".so 动态依赖", "ok",
              checked.empty() ? "无动态依赖需要检查"
                              : "无 libc.so.6 / GLIBC_* 引用（" + checked +
                                    "）");
    }
  }

  // ---- Manifest（AXML）与 dex/hasCode ----
  {
    const ZipEntry* axml = findEntry(zf, "AndroidManifest.xml");
    if (axml == nullptr) {
      addItem("Manifest", "FAIL", "缺 AndroidManifest.xml");
      addItem("dex 与 hasCode", "FAIL", "缺 AndroidManifest.xml，无法判定");
    } else {
      std::vector<uint8_t> axml_bytes;
      std::string skip;
      if (!readEntryData(bytes, *axml, axml_bytes, skip)) {
        addItem("Manifest", "FAIL", "AndroidManifest.xml 解压失败");
        addItem("dex 与 hasCode", "FAIL", "AndroidManifest.xml 解压失败");
      } else {
        AxmlInfo info = parseAxml(axml_bytes.data(), axml_bytes.size());
        if (!info.ok) {
          addItem("Manifest", "FAIL", "AXML 解析失败：" + info.error);
          addItem("dex 与 hasCode", "FAIL", "AXML 解析失败，无法判定");
        } else {
          std::string fail;
          if (info.package.empty()) {
            fail = "package 为空";
          } else if (!info.main_activity) {
            fail = "主 Activity 缺失（无 MAIN + LAUNCHER 的 activity）";
          } else if (info.lib_name.empty()) {
            fail = "缺 android.app.lib_name";
          } else {
            std::string so_path = "lib/arm64-v8a/lib" + info.lib_name + ".so";
            if (findEntry(zf, so_path) == nullptr) {
              fail = "android.app.lib_name 指向的 .so 不在包内：" + so_path;
            }
          }
          if (!fail.empty()) {
            addItem("Manifest", "FAIL", fail);
          } else {
            std::string detail = "package=" + info.package;
            if (info.min_sdk >= 0) {
              detail += "，minSdk=" + std::to_string(info.min_sdk);
            }
            if (info.target_sdk >= 0) {
              detail += "，targetSdk=" + std::to_string(info.target_sdk);
            }
            detail += "，主 Activity 存在，lib_name=" + info.lib_name;
            if (!info.permissions.empty()) {
              detail += "，权限：";
              for (size_t i = 0; i < info.permissions.size(); ++i) {
                if (i != 0) detail += "、";
                detail += info.permissions[i];
              }
            }
            addItem("Manifest", "ok", detail);
          }
          bool has_dex = findEntry(zf, "classes.dex") != nullptr;
          if (!info.has_code && !has_dex) {
            addItem("dex 与 hasCode", "ok", "hasCode=false，包内无 classes.dex");
          } else if (!info.has_code && has_dex) {
            addItem("dex 与 hasCode", "FAIL",
                    "hasCode=false 但包内有 classes.dex");
          } else if (info.has_code && has_dex) {
            addItem("dex 与 hasCode", "ok", "hasCode=true，包内有 classes.dex");
          } else {
            addItem("dex 与 hasCode", "FAIL",
                    "hasCode=true 但包内无 classes.dex");
          }
        }
      }
    }
  }

  result.passed = !anyFail();
  return result;
}

void printVerifyApkHelp() {
  std::cout << "用法：tiecc verify-apk <apk 路径> [--verbose]\n"
            << "  对磁盘上的 APK 做离线自验：ZIP 结构、签名 v1/v2/v3、.so 页对齐、\n"
            << "  .so 动态依赖（禁 libc.so.6 / GLIBC_*）、Manifest（AXML）、\n"
            << "  dex 与 hasCode 一致性。只验 APK 自身完整性，\n"
            << "  不验应用逻辑、不跑应用、不连真机。\n";
}

int runVerifyApk(const std::vector<std::string>& args) {
  std::string apk_path;
  bool verbose = false;
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string& a = args[i];
    if (a == "--help" || a == "-h") {
      printVerifyApkHelp();
      return 0;
    } else if (a == "--verbose") {
      verbose = true;
    } else if (a.rfind("-", 0) == 0) {
      std::string sug = closestWord(a, {"--verbose", "--help"});
      std::cerr << "tiecc: CLI-001: 未知参数 " << a << "\n";
      if (!sug.empty()) {
        std::cerr << "  提示：是否指 " << sug << "？\n";  // §7.1：提示默认可见
      }
      std::cerr << std::flush;
      return 2;
    } else if (apk_path.empty()) {
      apk_path = a;
    } else {
      std::cerr << "tiecc: CLI-001: verify-apk 只接受一个 APK 路径\n"
                << std::flush;
      return 2;
    }
  }
  if (apk_path.empty()) {
    std::cerr << "tiecc: CLI-001: verify-apk 缺 APK 路径\n"
              << "  提示：用法见 tiecc verify-apk --help\n"
              << std::flush;
    return 2;
  }
  std::error_code ec;
  if (!std::filesystem::is_regular_file(apk_path, ec)) {
    std::cerr << "tiecc: CLI-001: APK 文件不存在：" << apk_path << "\n"
              << std::flush;
    return 2;
  }
  std::ifstream in(apk_path, std::ios::binary);
  if (!in) {
    std::cerr << "tiecc: CLI-001: 无法读取 APK 文件：" << apk_path << "\n"
              << std::flush;
    return 2;
  }
  std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                             std::istreambuf_iterator<char>());
  VerifyResult result;
  try {
    result = verifyApkBytes(bytes, verbose);
  } catch (...) {
    std::cerr << "tiecc: 内部错误：verify-apk 校验时抛异常\n"
              << "请报 bug，附复现文件：" << apk_path << "\n"
              << std::flush;
    return 3;
  }
  for (const auto& item : result.items) {
    std::cout << "[verify] " << item.name << "：" << item.status;
    if (verbose && !item.detail.empty()) {
      std::cout << "（" << item.detail << "）";
    }
    std::cout << "\n";
  }
  std::cout << "verify-apk: " << (result.passed ? "PASS" : "FAIL") << "\n"
            << std::flush;
  if (result.usage_error) return 2;  // 不是 ZIP → 用法错误（§7.8）
  return result.passed ? 0 : 1;
}

}  // namespace tiedirect
