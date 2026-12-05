// DEX 类级增量缓存（第 3 阶段 W7，设计 §5.5）。键与文件形态见头文件。
#include "backend-dex/dex_cache.h"

#include <filesystem>
#include <fstream>
#include <sstream>

#include "common/crypto.h"

namespace tiedirect {
namespace {
namespace fs = std::filesystem;

constexpr const char* kVersion = "0.0.1-dev";
constexpr const char* kDexVersion = "038";
constexpr const char* kMagic = "TDC1";

void append_u32(std::string& out, uint32_t v) {
  out.push_back(static_cast<char>(v & 0xFF));
  out.push_back(static_cast<char>((v >> 8) & 0xFF));
  out.push_back(static_cast<char>((v >> 16) & 0xFF));
  out.push_back(static_cast<char>((v >> 24) & 0xFF));
}
void append_u16(std::string& out, uint16_t v) {
  out.push_back(static_cast<char>(v & 0xFF));
  out.push_back(static_cast<char>((v >> 8) & 0xFF));
}
uint32_t read_u32(const std::string& s, size_t off) {
  return static_cast<uint32_t>(static_cast<uint8_t>(s[off])) |
         (static_cast<uint32_t>(static_cast<uint8_t>(s[off + 1])) << 8) |
         (static_cast<uint32_t>(static_cast<uint8_t>(s[off + 2])) << 16) |
         (static_cast<uint32_t>(static_cast<uint8_t>(s[off + 3])) << 24);
}
uint16_t read_u16(const std::string& s, size_t off) {
  return static_cast<uint16_t>(static_cast<uint8_t>(s[off]) |
                               (static_cast<uint8_t>(s[off + 1]) << 8));
}

bool read_file_bytes(const std::string& path, std::string* out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  std::ostringstream ss;
  ss << in.rdbuf();
  if (in.bad()) return false;
  *out = ss.str();
  return true;
}

}  // namespace

DexCache::DexCache(std::string dir) : dir_(std::move(dir)) {}

std::string DexCache::tables_fingerprint(const DexRefTables& tables) {
  std::string buf;
  for (const auto& m : tables.methods) {
    buf += m.class_desc;
    buf.push_back('\0');
    buf += m.name;
    buf.push_back('\0');
    buf += m.proto;
    buf.push_back('\0');
  }
  buf.push_back('\n');
  for (const auto& f : tables.fields) {
    buf += f.class_desc;
    buf.push_back('\0');
    buf += f.name;
    buf.push_back('\0');
    buf += f.type;
    buf.push_back('\0');
  }
  return sha256_hex(buf);
}

std::string DexCache::class_content_hash(const CarrierClass& cls) {
  std::string buf;
  buf += cls.binary_name;
  buf.push_back('\0');
  buf += cls.super_name;
  buf.push_back('\0');
  for (const std::string& iface : cls.interfaces) {
    buf += iface;
    buf.push_back('\0');
  }
  for (const CarrierField& f : cls.fields) {
    buf += f.name;
    buf.push_back('\0');
    buf += f.type;
    buf.push_back('\0');
    append_u32(buf, f.access_flags);
  }
  for (const CarrierMethod& m : cls.methods) {
    buf += m.name;
    buf.push_back('\0');
    buf += m.descriptor;
    buf.push_back('\0');
    append_u32(buf, m.access_flags);
    append_u32(buf, m.registers_size);
    append_u32(buf, m.ins_size);
    append_u32(buf, m.outs_size);
    append_u32(buf, m.debug_line);
    for (uint16_t unit : m.code) append_u16(buf, unit);
    buf.push_back('\0');
    for (const DexRefFixup& fx : m.ref_fixups) {
      append_u32(buf, static_cast<uint32_t>(fx.kind));
      buf += fx.class_desc;
      buf.push_back('\0');
      buf += fx.name;
      buf.push_back('\0');
      buf += fx.proto;
      buf.push_back('\0');
    }
  }
  return sha256_hex(buf);
}

std::string DexCache::key_for_class(
    const CarrierClass& cls, const std::string& tables_fingerprint) const {
  std::string buf = class_content_hash(cls);
  buf.push_back('\0');
  buf += tables_fingerprint;
  buf.push_back('\0');
  buf += kVersion;
  buf.push_back('\0');
  buf += kDexVersion;
  return sha256_hex(buf);
}

std::optional<std::vector<std::vector<uint16_t>>> DexCache::lookup(
    const CarrierClass& cls, const std::string& tables_fingerprint,
    Diagnostics& diags) {
  stats_.total += 1;
  if (dir_.empty()) return std::nullopt;
  std::string key = key_for_class(cls, tables_fingerprint);
  std::string path = (fs::path(dir_) / (key + ".bin")).string();
  std::string raw;
  if (!read_file_bytes(path, &raw)) return std::nullopt;  // 未命中：无文件
  // 损坏：magic / 长度 / 哈希任一不符 → 警告 + miss（不报错）。
  auto corrupt = [&](const std::string& why) {
    diags.warning("TD-D-116",
                  "DEX 类级增量缓存损坏，已回退全量发射： " + path + "（" +
                      why + "）",
                  SourceRange{});
    return std::nullopt;
  };
  if (raw.size() < 4 + 64) return corrupt("文件过短");
  if (raw.compare(0, 4, kMagic) != 0) return corrupt("magic 不符");
  std::string payload = raw.substr(4 + 64);
  if (sha256_hex(payload) != raw.substr(4, 64)) return corrupt("哈希不符");
  // 解析 payload：每方法 [名长度 u32 + 名 + 码元数 u32 + 码元…]。
  std::vector<std::vector<uint16_t>> codes;
  size_t off = 0;
  auto need = [&](size_t n) { return off + n <= payload.size(); };
  while (off < payload.size()) {
    if (!need(4)) return corrupt("payload 截断（名长度）");
    uint32_t nlen = read_u32(payload, off);
    off += 4;
    if (!need(nlen)) return corrupt("payload 截断（名）");
    std::string name = payload.substr(off, nlen);
    off += nlen;
    if (!need(4)) return corrupt("payload 截断（码元数）");
    uint32_t ncode = read_u32(payload, off);
    off += 4;
    if (!need(static_cast<size_t>(ncode) * 2))
      return corrupt("payload 截断（码元）");
    std::vector<uint16_t> code;
    for (uint32_t i = 0; i < ncode; ++i) {
      code.push_back(read_u16(payload, off));
      off += 2;
    }
    // 方法签名须与 cls.methods 逐项一致（名 + 描述符由调用方在
    // 存入时按同一顺序写；此处只核对名，描述符由键的类内容哈希覆盖）。
    size_t idx = codes.size();
    if (idx >= cls.methods.size() || cls.methods[idx].name != name)
      return corrupt("方法表与缓存不一致");
    codes.push_back(std::move(code));
  }
  if (codes.size() != cls.methods.size())
    return corrupt("方法数与缓存不一致");
  // 码元须与当前类内容逐字节一致（键已覆盖类内容，此处是第二道防线；
  // 不一致按 miss 处理，不记警告、不计命中：存疑即重编）。
  for (size_t i = 0; i < codes.size(); ++i)
    if (codes[i] != cls.methods[i].code) return std::nullopt;
  stats_.hits += 1;
  return codes;
}

void DexCache::store(const CarrierClass& cls,
                     const std::string& tables_fingerprint) {
  if (dir_.empty()) return;
  std::string payload;
  for (const CarrierMethod& m : cls.methods) {
    append_u32(payload, static_cast<uint32_t>(m.name.size()));
    payload += m.name;
    append_u32(payload, static_cast<uint32_t>(m.code.size()));
    for (uint16_t unit : m.code) append_u16(payload, unit);
  }
  std::string raw = kMagic;
  raw += sha256_hex(payload);
  raw += payload;
  std::error_code ec;
  fs::create_directories(dir_, ec);
  if (ec) return;  // 写盘失败不报错（§5.5：缓存是优化，不是正确性）
  std::string key = key_for_class(cls, tables_fingerprint);
  std::string path = (fs::path(dir_) / (key + ".bin")).string();
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (out) out.write(raw.data(), static_cast<std::streamsize>(raw.size()));
}

}  // namespace tiedirect
