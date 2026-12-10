// In-memory APK self-verification V-S1..V-S11 (design §6.5).
// V-S8 (.so names + lib_name must be ASCII) is new in stage 2
// (D-INT-40).
// V-S6 (.so dynamic deps) moved here from the CLI in stage 2 (W8,
// D-CLI-3); V-S7 (DEX) is new in stage 2. The CLI (cmd_verify_apk)
// is a thin wrapper that prints the 9 rows mapped from these 7 items.
#include "packaging/apk_verify.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <unordered_set>

#include "backend-dex/dex_verify.h"
#include "binding/resource_pool.h"  // W8: V-S9 的 res/ 声明抽取
#include "common/crypto.h"
#include "manifest/axml.h"
#include "packaging/arsc_writer.h"  // D-INT-129: V-S11 的 arsc 解析
#include "packaging/diag_util.h"
#include "packaging/hash_util.h"
#include "packaging/linker.h"
#include "packaging/signer.h"
#include "packaging/zip_writer.h"

namespace tiedirect {
namespace {
using namespace packaging_detail;

std::vector<uint8_t> Sha256Of(const std::vector<uint8_t>& data) {
  auto d = sha256(data.data(), data.size());
  return std::vector<uint8_t>(d.begin(), d.end());
}

// Read a ZIP entry's uncompressed bytes. `skipped` is set true when
// the entry is DEFLATED and this build has no zlib, so the bytes
// could not be inflated at all (old CLI wording: "DEFLATED 条目未解压，
// 本次构建未编入 zlib"). Callers treat a skipped entry as "not
// checked", never as a failure.
bool ZipEntryRawData(const std::vector<uint8_t>& zip,
                     const ZipCentralEntry& e, std::vector<uint8_t>* out,
                     bool* skipped = nullptr) {
  if (skipped != nullptr) *skipped = false;
  if (e.data_offset + e.compressed_size > zip.size()) return false;
  const uint8_t* p = zip.data() + e.data_offset;
  if (e.method == 0) {
    out->assign(p, p + e.compressed_size);
    return out->size() == e.uncompressed_size;
  }
  if (e.method == 8) {
    if (!inflate_entry_data(p, e.compressed_size, e.uncompressed_size,
                            out)) {
      if (skipped != nullptr) *skipped = !deflate_zlib_available();
      return false;
    }
    return true;
  }
  return false;
}

const ZipCentralEntry* FindEntry(const ZipCentralDirectory& cd,
                                 const std::string& name) {
  for (const auto& e : cd.entries)
    if (e.name == name) return &e;
  return nullptr;
}

// EOCD scan (same rule as the old CLI's parseZip): the file is not a
// ZIP at all when it is too small or has no EOCD record in the tail.
bool HasEocd(const std::vector<uint8_t>& bytes) {
  if (bytes.size() < 22) return false;
  size_t scan_start =
      bytes.size() > (65557 + 22) ? bytes.size() - (65557 + 22) : 0;
  for (size_t i = bytes.size() - 22;; --i) {
    uint32_t sig = static_cast<uint32_t>(bytes[i]) |
                   (static_cast<uint32_t>(bytes[i + 1]) << 8) |
                   (static_cast<uint32_t>(bytes[i + 2]) << 16) |
                   (static_cast<uint32_t>(bytes[i + 3]) << 24);
    if (sig == 0x06054b50) return true;
    if (i == scan_start) break;
  }
  return false;
}

// --- length-prefixed field reader (APK Signing Block) ---
struct LpReader {
  const uint8_t* p;
  size_t len;
  size_t pos = 0;
  bool ReadU32(uint32_t* v) {
    if (pos + 4 > len) return false;
    *v = static_cast<uint32_t>(p[pos]) |
         (static_cast<uint32_t>(p[pos + 1]) << 8) |
         (static_cast<uint32_t>(p[pos + 2]) << 16) |
         (static_cast<uint32_t>(p[pos + 3]) << 24);
    pos += 4;
    return true;
  }
  // Read a length-prefixed slice; returns pointer + length.
  bool ReadLp(const uint8_t** out, size_t* out_len) {
    uint32_t n = 0;
    if (!ReadU32(&n)) return false;
    if (pos + n > len) return false;
    *out = p + pos;
    *out_len = n;
    pos += n;
    return true;
  }
};

// Parse a manifest-style file (MANIFEST.MF / .SF) into entries:
// "Name: X" sections with attribute lines; continuation lines start
// with a space. Returns map section-name -> {key -> value} plus the
// main-section attributes under "".
bool ParseManifestText(
    const std::string& text,
    std::vector<std::pair<std::string,
                          std::vector<std::pair<std::string, std::string>>>>*
        sections) {
  sections->clear();
  std::string cur_name;
  std::vector<std::pair<std::string, std::string>> cur_attrs;
  std::string cur_key;
  auto flush = [&]() {
    sections->emplace_back(cur_name, cur_attrs);
    cur_attrs.clear();
    cur_name.clear();
    cur_key.clear();
  };
  size_t pos = 0;
  auto next_line = [&]() -> std::string {
    if (pos >= text.size()) return {};
    size_t eol = text.find("\r\n", pos);
    if (eol == std::string::npos) {
      std::string line = text.substr(pos);
      pos = text.size();
      return line;
    }
    std::string line = text.substr(pos, eol - pos);
    pos = eol + 2;
    return line;
  };
  while (pos < text.size()) {
    std::string line = next_line();
    if (line.empty()) {
      flush();
      continue;
    }
    if (line[0] == ' ' && !cur_key.empty()) {
      cur_attrs.back().second += line.substr(1);
      continue;
    }
    size_t colon = line.find(':');
    if (colon == std::string::npos) return false;
    std::string key = line.substr(0, colon);
    std::string value = line.substr(colon + 1);
    if (!value.empty() && value[0] == ' ') value.erase(0, 1);
    if (key == "Name") {
      // A Name line starts a new section (after the main section).
      if (!cur_attrs.empty() || !cur_name.empty()) flush();
      cur_name = value;
    }
    cur_attrs.emplace_back(key, value);
    cur_key = key;
  }
  if (!cur_attrs.empty() || !cur_name.empty()) flush();
  return true;
}

const std::string* FindAttr(
    const std::vector<std::pair<std::string, std::string>>& attrs,
    const std::string& key) {
  for (const auto& kv : attrs)
    if (kv.first == key) return &kv.second;
  return nullptr;
}

bool StartsWith(const std::string& s, const std::string& prefix) {
  return s.size() >= prefix.size() &&
         s.compare(0, prefix.size(), prefix) == 0;
}
bool EndsWith(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() &&
         s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// D-INT-39: ZIP entry names are UTF-8 bytes here; any byte >= 0x80
// means the name is non-ASCII, and general-purpose bit 11 (UTF-8,
// kZipFlagUtf8) must then be set in both the local header and the
// central directory. Without it the installer decodes the name as
// CP437 and the installed file lands under a different name.
bool HasNonAsciiBytes(const std::string& name) {
  for (unsigned char c : name)
    if (c >= 0x80) return true;
  return false;
}

// Parse one signer from a v2/v3 block value.
// `is_v3`: signer layout carries min/max SDK.
struct SignerParsed {
  std::vector<uint8_t> signed_data;  // content (without length prefix)
  std::vector<uint8_t> digest;       // first SHA-256 digest record
  std::vector<uint8_t> cert_der;     // first certificate
  std::vector<uint8_t> signature;    // first signature record
  uint32_t min_sdk = 0;
  uint32_t max_sdk = 0;
  bool ok = false;
};

bool ParseSigner(const uint8_t* data, size_t len, bool is_v3,
                 SignerParsed* out) {
  LpReader r{data, len, 0};
  const uint8_t* sd = nullptr;
  size_t sd_len = 0;
  if (!r.ReadLp(&sd, &sd_len)) return false;
  out->signed_data.assign(sd, sd + sd_len);
  if (is_v3) {
    if (!r.ReadU32(&out->min_sdk) || !r.ReadU32(&out->max_sdk)) return false;
  }
  const uint8_t* sigs = nullptr;
  size_t sigs_len = 0;
  if (!r.ReadLp(&sigs, &sigs_len)) return false;
  {
    LpReader sr{sigs, sigs_len, 0};
    const uint8_t* rec = nullptr;
    size_t rec_len = 0;
    if (!sr.ReadLp(&rec, &rec_len)) return false;
    LpReader rr{rec, rec_len, 0};
    uint32_t algo = 0;
    if (!rr.ReadU32(&algo) || algo != kSigAlgRsaPkcs1Sha256) return false;
    const uint8_t* sig = nullptr;
    size_t sig_len = 0;
    if (!rr.ReadLp(&sig, &sig_len)) return false;
    out->signature.assign(sig, sig + sig_len);
  }
  const uint8_t* pub = nullptr;
  size_t pub_len = 0;
  if (!r.ReadLp(&pub, &pub_len)) return false;
  // signed_data: digests, certs, [min, max,] attrs.
  LpReader sdr{sd, sd_len, 0};
  const uint8_t* digests = nullptr;
  size_t digests_len = 0;
  if (!sdr.ReadLp(&digests, &digests_len)) return false;
  {
    LpReader dr{digests, digests_len, 0};
    const uint8_t* rec = nullptr;
    size_t rec_len = 0;
    if (!dr.ReadLp(&rec, &rec_len)) return false;
    LpReader rr{rec, rec_len, 0};
    uint32_t algo = 0;
    if (!rr.ReadU32(&algo) || algo != kSigAlgRsaPkcs1Sha256) return false;
    const uint8_t* d = nullptr;
    size_t d_len = 0;
    if (!rr.ReadLp(&d, &d_len)) return false;
    out->digest.assign(d, d + d_len);
  }
  const uint8_t* certs = nullptr;
  size_t certs_len = 0;
  if (!sdr.ReadLp(&certs, &certs_len)) return false;
  {
    LpReader cr{certs, certs_len, 0};
    const uint8_t* c = nullptr;
    size_t c_len = 0;
    if (!cr.ReadLp(&c, &c_len)) return false;
    out->cert_der.assign(c, c + c_len);
  }
  if (is_v3) {
    uint32_t sd_min = 0, sd_max = 0;
    if (!sdr.ReadU32(&sd_min) || !sdr.ReadU32(&sd_max)) return false;
    if (sd_min != out->min_sdk || sd_max != out->max_sdk) return false;
  }
  // Additional attributes: a length-prefixed sequence, which must consume
  // exactly the rest of signed_data (D-INT-17: an empty sequence is one
  // u32 zero, not a 4-byte zero word).
  const uint8_t* attrs = nullptr;
  size_t attrs_len = 0;
  if (!sdr.ReadLp(&attrs, &attrs_len)) return false;
  if (sdr.pos != sd_len) return false;
  // The public-key field must be the certificate's SubjectPublicKeyInfo
  // (D-INT-17: previously compared against the whole certificate).
  packaging_detail::BigUint n, e;
  if (!parse_cert_pubkey(out->cert_der, &n, &e)) return false;
  std::vector<uint8_t> spki = build_spki_der(n, e);
  if (pub_len != spki.size() ||
      memcmp(pub, spki.data(), pub_len) != 0)
    return false;
  out->ok = true;
  return true;
}

// --- Minimal DEX metadata reader (V-S7) ---
// Reads only header tables + class_data method lists: class binary
// names, native methods (class + name), method/field reference
// counts. It decodes NO instructions and holds NO opcode table
// (D-INT-30: nothing here can share the emitter's wrong-table fate).
// All reads are bounds-checked; any overrun returns ok=false.
struct DexInfo {
  bool ok = false;
  std::vector<std::string> class_names;  // binary names, "a/b/C"
  // D-INT-80: superclass per class_def (binary name -> super binary
  // name; absent = no superclass, e.g. java/lang/Object). V-S5 uses
  // it to tell the Activity carrier (super android/app/Activity)
  // from the NativeActivity carrier without a lib_name.
  std::map<std::string, std::string> class_supers;
  // (binary class name, method name) for ACC_NATIVE methods.
  std::vector<std::pair<std::string, std::string>> native_methods;
  uint32_t method_ref_count = 0;
  uint32_t field_ref_count = 0;
  // W8 (V-S9): static fields with their static_values, if readable.
  // static_fields_ok=false means the static section could not be
  // parsed (V-S9 skips instead of failing; V-S7 is unaffected).
  struct StaticFieldValue {
    std::string cls;   // binary class name
    std::string name;  // field name
    std::string type;  // "I" or "[I" (other types are skipped)
    bool has_value = false;  // static_values provided a value
    uint32_t value = 0;      // scalar int value
    std::vector<uint32_t> array_values;  // [I values
  };
  bool static_fields_ok = true;
  std::vector<StaticFieldValue> static_fields;
};

uint16_t DexU16(const std::vector<uint8_t>& b, size_t off) {
  return static_cast<uint16_t>(b[off] | (b[off + 1] << 8));
}

// Stage 3 (W9, §7.3): one <receiver> node as seen in the built
// manifest, for the V-S7 static-receiver check. `name` is the raw
// android:name (a leading '.' is package-relative, resolved by the
// caller); `exported` is true when the attribute is present at all
// (the value kind is already boolean for compiler-built APKs, see
// manifest_gen ToAxmlAttr).
struct ManifestReceiver {
  std::string name;
  bool exported = false;
  bool has_intent_filter = false;
};

uint32_t DexU32(const std::vector<uint8_t>& b, size_t off) {
  return static_cast<uint32_t>(b[off]) |
         (static_cast<uint32_t>(b[off + 1]) << 8) |
         (static_cast<uint32_t>(b[off + 2]) << 16) |
         (static_cast<uint32_t>(b[off + 3]) << 24);
}

// MUTF-8 -> UTF-8 (DEX string_data_item payload, after the uleb128
// length). NUL is encoded as 0xC0 0x80; surrogate pairs decode to one
// code point. Invalid sequences fail the whole read.
bool DexMutf8ToUtf8(const uint8_t* p, size_t n, std::string* out) {
  out->clear();
  size_t i = 0;
  while (i < n) {
    uint8_t c = p[i];
    if (c == 0) return false;  // NUL must be 0xC0 0x80 in MUTF-8
    if (c < 0x80) {
      out->push_back(static_cast<char>(c));
      ++i;
      continue;
    }
    uint32_t cp = 0;
    size_t extra = 0;
    if ((c & 0xE0) == 0xC0) {
      cp = c & 0x1F;
      extra = 1;
    } else if ((c & 0xF0) == 0xE0) {
      cp = c & 0x0F;
      extra = 2;
    } else {
      return false;
    }
    if (i + extra >= n) return false;
    for (size_t k = 1; k <= extra; ++k) {
      uint8_t cc = p[i + k];
      if ((cc & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (cc & 0x3F);
    }
    i += extra + 1;
    if (cp >= 0xD800 && cp <= 0xDBFF) {
      // High surrogate (CESU-8): the next 3-byte unit must be a low
      // surrogate; together they form one code point.
      if (i + 2 >= n || p[i] != 0xED) return false;
      uint32_t lo = ((static_cast<uint32_t>(p[i]) & 0x0F) << 12) |
                    ((static_cast<uint32_t>(p[i + 1]) & 0x3F) << 6) |
                    (static_cast<uint32_t>(p[i + 2]) & 0x3F);
      if ((p[i + 1] & 0xC0) != 0x80 || (p[i + 2] & 0xC0) != 0x80)
        return false;
      if (lo < 0xDC00 || lo > 0xDFFF) return false;
      cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
      i += 3;
    }
    if (cp < 0x80) {
      out->push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
      out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
      out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  }
  return true;
}

bool DexReadUleb128(const std::vector<uint8_t>& b, size_t* pos,
                    uint32_t* out) {
  uint32_t result = 0;
  int shift = 0;
  while (*pos < b.size()) {
    uint8_t byte = b[(*pos)++];
    if (shift >= 32) return false;
    result |= static_cast<uint32_t>(byte & 0x7F) << shift;
    if ((byte & 0x80) == 0) {
      *out = result;
      return true;
    }
    shift += 7;
  }
  return false;
}

bool DexReadUleb128(const std::vector<uint8_t>& b, size_t* pos,
                    uint32_t* out);

// W8 (V-S9): encoded_value reader for static_values. Only int
// (VALUE_INT 0x04), int[] (VALUE_ARRAY 0x0f) and null (VALUE_NULL
// 0x11) are accepted; anything else fails the read (the caller treats
// it as "static section unreadable", not as a V-S9 failure).
// AOSP libdexfile 编码值（D-INT-50：旧码 0x1c/0x1e 是错表——0x1c 是
// const-class 指令操作码、0x1e 不存在；发射器改 0x0f/0x11 后此处须
// 同步，否则 V-S9 读不到数组初值）。
bool DexReadEncodedValue(const std::vector<uint8_t>& b, size_t* pos,
                         uint32_t* int_value, bool* is_array,
                         std::vector<uint32_t>* array_values) {
  if (*pos >= b.size()) return false;
  uint8_t byte = b[(*pos)++];
  uint8_t value_type = byte & 0x1f;
  uint8_t value_arg = (byte >> 5) & 0x7;
  if (value_type == 0x1e) {  // VALUE_NULL（真实 AOSP 表；D-INT-52
    // 订正 D-INT-50 的 0x11——0x11 是 double）
    *int_value = 0;
    *is_array = false;
    return true;
  }
  if (value_type == 0x04) {  // VALUE_INT: value_arg+1 bytes, LE, signed
    size_t n = static_cast<size_t>(value_arg) + 1;
    if (*pos + n > b.size()) return false;
    int32_t v = 0;
    for (size_t i = 0; i < n; ++i)
      v |= static_cast<int32_t>(b[*pos + i]) << (8 * i);
    if (n < 4 && (b[*pos + n - 1] & 0x80) != 0)
      v |= static_cast<int32_t>(~0u << (8 * n));  // sign-extend
    *pos += n;
    *int_value = static_cast<uint32_t>(v);
    *is_array = false;
    return true;
  }
  if (value_type == 0x1c) {  // VALUE_ARRAY: uleb128 size + elements
    // （真实 AOSP 表；D-INT-52 订正 D-INT-50 的 0x0f——0x0f 不存在）
    if (value_arg != 0) return false;
    uint32_t count = 0;
    if (!DexReadUleb128(b, pos, &count)) return false;
    *is_array = true;
    array_values->clear();
    for (uint32_t i = 0; i < count; ++i) {
      uint32_t v = 0;
      bool a = false;
      std::vector<uint32_t> sub;
      if (!DexReadEncodedValue(b, pos, &v, &a, &sub)) return false;
      if (a) return false;  // nested arrays not expected in R fields
      array_values->push_back(v);
    }
    return true;
  }
  return false;
}

DexInfo ReadDexInfo(const std::vector<uint8_t>& dex) {
  DexInfo info;
  if (dex.size() < 112 || memcmp(dex.data(), "dex\n", 4) != 0) return info;
  auto u32at = [&dex](size_t off, uint32_t* v) {
    if (off + 4 > dex.size()) return false;
    *v = DexU32(dex, off);
    return true;
  };
  uint32_t string_ids_size = 0, string_ids_off = 0, type_ids_size = 0,
           type_ids_off = 0, field_ids_size = 0, field_ids_off = 0,
           method_ids_size = 0, method_ids_off = 0, class_defs_size = 0,
           class_defs_off = 0;
  if (!u32at(56, &string_ids_size) || !u32at(60, &string_ids_off) ||
      !u32at(64, &type_ids_size) || !u32at(68, &type_ids_off) ||
      !u32at(80, &field_ids_size) || !u32at(84, &field_ids_off) ||
      !u32at(88, &method_ids_size) || !u32at(92, &method_ids_off) ||
      !u32at(96, &class_defs_size) || !u32at(100, &class_defs_off))
    return info;
  info.method_ref_count = method_ids_size;
  info.field_ref_count = field_ids_size;
  if (string_ids_off + static_cast<size_t>(string_ids_size) * 4 >
          dex.size() ||
      type_ids_off + static_cast<size_t>(type_ids_size) * 4 > dex.size() ||
      field_ids_off + static_cast<size_t>(field_ids_size) * 8 >
          dex.size() ||
      method_ids_off + static_cast<size_t>(method_ids_size) * 8 >
          dex.size() ||
      class_defs_off + static_cast<size_t>(class_defs_size) * 32 >
          dex.size())
    return info;
  // string_ids -> decoded strings.
  std::vector<std::string> strings(string_ids_size);
  for (uint32_t i = 0; i < string_ids_size; ++i) {
    uint32_t data_off = DexU32(dex, string_ids_off + i * 4);
    if (data_off >= dex.size()) return info;
    size_t pos = data_off;
    uint32_t utf16_len = 0;
    if (!DexReadUleb128(dex, &pos, &utf16_len)) return info;
    size_t end = pos;
    while (end < dex.size() && dex[end] != 0) ++end;
    if (end >= dex.size()) return info;
    if (!DexMutf8ToUtf8(dex.data() + pos, end - pos, &strings[i]))
      return info;
  }
  std::vector<std::string> types(type_ids_size);
  for (uint32_t i = 0; i < type_ids_size; ++i) {
    uint32_t sidx = DexU32(dex, type_ids_off + i * 4);
    if (sidx >= strings.size()) return info;
    types[i] = strings[sidx];
  }
  struct MethodId {
    uint32_t class_idx;
    uint32_t name_idx;
  };
  std::vector<MethodId> methods(method_ids_size);
  for (uint32_t i = 0; i < method_ids_size; ++i) {
    size_t off = method_ids_off + i * 8;
    uint32_t class_idx = DexU16(dex, off);
    uint32_t name_idx = DexU32(dex, off + 4);
    if (class_idx >= types.size() || name_idx >= strings.size())
      return info;
    methods[i] = MethodId{class_idx, name_idx};
  }
  // W8 (V-S9): field_ids（class_idx u16、type_idx u16、name_idx u32）。
  struct FieldId {
    uint32_t class_idx;
    uint32_t type_idx;
    uint32_t name_idx;
  };
  std::vector<FieldId> field_ids(field_ids_size);
  for (uint32_t i = 0; i < field_ids_size; ++i) {
    size_t foff = field_ids_off + i * 8;
    uint32_t class_idx = DexU16(dex, foff);
    uint32_t type_idx = DexU16(dex, foff + 2);
    uint32_t name_idx = DexU32(dex, foff + 4);
    if (class_idx >= types.size() || type_idx >= types.size() ||
        name_idx >= strings.size())
      return info;
    field_ids[i] = FieldId{class_idx, type_idx, name_idx};
  }
  auto descriptor_to_binary = [](const std::string& desc,
                                 std::string* out) {
    if (desc.size() < 3 || desc.front() != 'L' || desc.back() != ';')
      return false;
    *out = desc.substr(1, desc.size() - 2);
    return true;
  };
  for (uint32_t i = 0; i < class_defs_size; ++i) {
    size_t off = class_defs_off + i * 32;
    uint32_t class_idx = DexU32(dex, off);
    uint32_t class_data_off = DexU32(dex, off + 24);
    if (class_idx >= types.size()) return info;
    std::string binary;
    if (!descriptor_to_binary(types[class_idx], &binary)) return info;
    info.class_names.push_back(binary);
    // D-INT-80: superclass_idx is class_def+8 (0xFFFFFFFF = none).
    uint32_t super_idx = DexU32(dex, off + 8);
    if (super_idx != 0xFFFFFFFFu && super_idx < types.size()) {
      std::string super_binary;
      if (descriptor_to_binary(types[super_idx], &super_binary))
        info.class_supers[binary] = super_binary;
    }
    if (class_data_off == 0) continue;
    if (class_data_off >= dex.size()) return info;
    size_t pos = class_data_off;
    uint32_t static_fields = 0, instance_fields = 0, direct_methods = 0,
             virtual_methods = 0;
    if (!DexReadUleb128(dex, &pos, &static_fields) ||
        !DexReadUleb128(dex, &pos, &instance_fields) ||
        !DexReadUleb128(dex, &pos, &direct_methods) ||
        !DexReadUleb128(dex, &pos, &virtual_methods))
      return info;
    // W8 (V-S9): static 字段索引（节内 diff 累进，static 节与
    // instance 节各从 0 起）+ static_values 解析。解析失败只置
    // static_fields_ok=false（V-S9 跳过），不影响 info.ok（V-S7）。
    std::vector<uint32_t> static_field_idxs;
    {
      uint32_t idx = 0;
      bool fields_ok = true;
      for (uint32_t k = 0; k < static_fields; ++k) {
        uint32_t diff = 0, access = 0;
        if (!DexReadUleb128(dex, &pos, &diff) ||
            !DexReadUleb128(dex, &pos, &access)) {
          fields_ok = false;
          break;
        }
        idx += diff;
        static_field_idxs.push_back(idx);
      }
      if (fields_ok) {
        uint32_t idx2 = 0;
        for (uint32_t k = 0; k < instance_fields; ++k) {
          uint32_t diff = 0, access = 0;
          if (!DexReadUleb128(dex, &pos, &diff) ||
              !DexReadUleb128(dex, &pos, &access)) {
            fields_ok = false;
            break;
          }
          idx2 += diff;
        }
      }
      if (!fields_ok) return info;
    }
    uint32_t static_values_off = DexU32(dex, off + 28);
    auto record_static = [&](uint32_t fidx, bool has_value, uint32_t value,
                             std::vector<uint32_t> array_values) {
      if (fidx >= field_ids.size()) {
        info.static_fields_ok = false;
        return;
      }
      DexInfo::StaticFieldValue sf;
      sf.cls = binary;
      sf.name = strings[field_ids[fidx].name_idx];
      sf.type = types[field_ids[fidx].type_idx];
      sf.has_value = has_value;
      sf.value = value;
      sf.array_values = std::move(array_values);
      info.static_fields.push_back(std::move(sf));
    };
    if (static_values_off != 0) {
      size_t spos = static_values_off;
      uint32_t sv_count = 0;
      if (!DexReadUleb128(dex, &spos, &sv_count) ||
          sv_count != static_fields) {
        info.static_fields_ok = false;
      } else {
        for (uint32_t k = 0; k < sv_count; ++k) {
          uint32_t v = 0;
          bool is_array = false;
          std::vector<uint32_t> arr;
          if (!DexReadEncodedValue(dex, &spos, &v, &is_array, &arr)) {
            info.static_fields_ok = false;
            break;
          }
          if (k >= static_field_idxs.size()) {
            info.static_fields_ok = false;
            break;
          }
          record_static(static_field_idxs[k], true, v, std::move(arr));
          if (!info.static_fields_ok) break;
        }
      }
    } else {
      // 无 static_values：static 字段记为无值（R 类恒有值；只影响
      // V-S9 的“字段存在”判断，不影响 V-S7）。
      for (uint32_t fidx : static_field_idxs) {
        record_static(fidx, false, 0, {});
        if (!info.static_fields_ok) break;
      }
    }
    auto read_methods = [&](uint32_t count) {
      uint32_t idx = 0;
      for (uint32_t k = 0; k < count; ++k) {
        uint32_t diff = 0, access = 0, code_off = 0;
        if (!DexReadUleb128(dex, &pos, &diff) ||
            !DexReadUleb128(dex, &pos, &access) ||
            !DexReadUleb128(dex, &pos, &code_off))
          return false;
        idx += diff;
        if (idx >= methods.size()) return false;
        if ((access & 0x0100) != 0) {  // ACC_NATIVE
          info.native_methods.emplace_back(
              binary, strings[methods[idx].name_idx]);
        }
      }
      return true;
    };
    if (!read_methods(direct_methods)) return info;
    if (!read_methods(virtual_methods)) return info;
  }
  info.ok = true;
  return info;
}

// JNI export name for a DEX binary class/method name (design §4.6):
// '_' -> "_1" and '/' or '.' -> '_', in ONE pass over the original
// name. Converting '/' first and then escaping turns the separator
// underscores into "_1" as well (D-INT-33: the V-S7 PKG-448 check
// then looks for Java_com_1example_1... and never matches the real
// export). Same single-pass rule as carrier_templates::jni_export_name.
std::string JniExportName(const std::string& binary_class,
                          const std::string& method) {
  std::string out = "Java_";
  auto append_mangled = [&out](const std::string& s) {
    for (char c : s) {
      if (c == '_') {
        out += "_1";
      } else if (c == '/' || c == '.') {
        out += '_';
      } else {
        out += c;
      }
    }
  };
  append_mangled(binary_class);
  out += '_';
  append_mangled(method);
  return out;
}

}  // namespace

VerifyResult verify_apk_bytes(const std::vector<uint8_t>& apk,
                              Diagnostics& diags) {
  VerifyResult result;
  result.ok = true;
  auto add = [&](const std::string& id, bool passed, bool skipped,
                 const std::string& detail) {
    VerifyItem item;
    item.id = id;
    item.passed = passed;
    item.first_passed = passed;
    item.skipped = skipped;
    item.detail = detail;
    item.fail_detail = detail;
    result.items.push_back(std::move(item));
    if (!passed && !skipped) result.ok = false;
  };
  auto add2 = [&](const std::string& id, bool first_pass, bool skipped,
                  const std::string& detail, bool second_passed,
                  bool second_skipped, const std::string& detail2,
                  const std::string& fail_detail,
                  const std::string& fail_code) {
    VerifyItem item;
    item.id = id;
    item.first_passed = first_pass;
    item.passed = first_pass && (second_passed || second_skipped);
    item.skipped = skipped;
    item.detail = detail;
    item.second_passed = second_passed;
    item.second_skipped = second_skipped;
    item.detail2 = detail2;
    item.fail_detail = fail_detail;
    item.fail_code = fail_code;
    result.items.push_back(std::move(item));
    if (!item.passed && !skipped) result.ok = false;
  };

  // Not a ZIP at all: a single zip row, like the old CLI (exit code 2
  // is decided by the caller from result.not_a_zip).
  if (apk.size() < 22 || !HasEocd(apk)) {
    result.not_a_zip = true;
    result.zip_error = apk.size() < 22 ? "文件过小，不是 ZIP"
                                       : "找不到 EOCD，不是 ZIP 文件";
    add("V-S4", false, false, result.zip_error);
    ReportError(diags, "PKG-444", "V-S4 自验失败: " + result.zip_error);
    result.ok = false;
    return result;
  }
  ZipCentralDirectory cd;
  Diagnostics local_diags;
  if (!parse_zip_central(apk, &cd, local_diags)) {
    result.zip_error = local_diags.has_errors()
                           ? local_diags.first_error().message
                           : "ZIP 中央目录解析失败";
    add("V-S4", false, false, result.zip_error);
    ReportError(diags, "PKG-444", "V-S4 自验失败: " + result.zip_error);
    result.ok = false;
    return result;
  }

  // ---- Shared inputs ----
  // Signing material present? An APK with neither v1 files nor a
  // signing block is unsigned (S2-N29): V-S1..V-S3 skip, not FAIL.
  bool has_v1_files = false;
  for (const auto& e : cd.entries) {
    if (StartsWith(e.name, "META-INF/") &&
        (EndsWith(e.name, ".SF") || EndsWith(e.name, ".RSA")))
      has_v1_files = true;
  }
  size_t signing_block_size = 0;
  std::vector<std::pair<uint32_t, std::vector<uint8_t>>> signing_pairs;
  bool has_signing_block =
      find_apk_signing_block(apk, &signing_block_size, &signing_pairs);
  bool unsigned_apk = !has_v1_files && !has_signing_block;

  // ---- V-S1: v1 JAR signatures (+ RSA verify, S2-N31) ----
  {
    bool pass = false;
    bool skipped = false;
    std::string detail;
    std::string fail_code = "PKG-441";
    if (unsigned_apk) {
      skipped = true;
      detail = "未签名";
    } else {
      const ZipCentralEntry* mf = FindEntry(cd, "META-INF/MANIFEST.MF");
      const ZipCentralEntry* sf = nullptr;
      const ZipCentralEntry* rsa = nullptr;
      for (const auto& e : cd.entries) {
        if (StartsWith(e.name, "META-INF/") && EndsWith(e.name, ".SF"))
          sf = &e;
        if (StartsWith(e.name, "META-INF/") && EndsWith(e.name, ".RSA"))
          rsa = &e;
      }
      if (mf == nullptr) {
        detail = "缺 META-INF/MANIFEST.MF";
      } else if (sf == nullptr) {
        detail = "缺 META-INF/*.SF";
      } else if (rsa == nullptr) {
        detail = "缺 META-INF/*.RSA（签名块缺失）";
      } else {
        std::vector<uint8_t> mf_bytes, sf_bytes, rsa_bytes;
        bool mf_read = ZipEntryRawData(apk, *mf, &mf_bytes);
        bool sf_read = mf_read && ZipEntryRawData(apk, *sf, &sf_bytes);
        bool rsa_read = sf_read && ZipEntryRawData(apk, *rsa, &rsa_bytes);
        if (!mf_read) {
          detail = "MANIFEST.MF 解压失败";
        } else if (!sf_read) {
          detail = sf->name + " 解压失败";
        } else if (!rsa_read) {
          detail = rsa->name + " 解压失败";
        } else {
          std::vector<std::pair<
              std::string,
              std::vector<std::pair<std::string, std::string>>>>
              sections;
          std::string mf_text(mf_bytes.begin(), mf_bytes.end());
          std::string sf_text(sf_bytes.begin(), sf_bytes.end());
          bool mf_ok = ParseManifestText(mf_text, &sections);
          std::vector<std::pair<
              std::string,
              std::vector<std::pair<std::string, std::string>>>>
              sf_sections;
          bool sf_ok = ParseManifestText(sf_text, &sf_sections);
          if (!mf_ok || !sf_ok) {
            detail = "MANIFEST.MF/.SF 解析失败";
          } else {
            // SF must carry SHA-256-Digest-Manifest of the MF bytes.
            const std::string* sf_digest = nullptr;
            for (const auto& sec : sf_sections) {
              if (sec.first.empty())
                sf_digest = FindAttr(sec.second, "SHA-256-Digest-Manifest");
            }
            std::string expect_b64 = to_base64(Sha256Of(mf_bytes));
            if (sf_digest == nullptr) {
              detail = sf->name + " 缺 SHA-256-Digest-Manifest";
            } else if (*sf_digest != expect_b64) {
              detail = sf->name + " 的 MANIFEST.MF 摘要不一致";
            } else {
              // Every non-META-INF entry's digest must match the MF.
              // Digest presence is checked before the bytes are read
              // (old CLI order): a missing digest wins over a read
              // failure.
              bool all_match = true;
              std::string bad;
              bool bad_read = false;
              bool bad_missing = false;
              for (const auto& e : cd.entries) {
                if (StartsWith(e.name, "META-INF/")) continue;
                bool found = false;
                std::string want;
                for (const auto& sec : sections) {
                  if (sec.first != e.name) continue;
                  const std::string* d =
                      FindAttr(sec.second, "SHA-256-Digest");
                  if (d != nullptr) {
                    found = true;
                    want = *d;
                  }
                }
                if (!found) {
                  all_match = false;
                  bad = e.name;
                  bad_missing = true;
                  break;
                }
                std::vector<uint8_t> raw;
                bool entry_skip = false;
                if (!ZipEntryRawData(apk, e, &raw, &entry_skip)) {
                  if (entry_skip) continue;  // DEFLATED, no zlib: skip
                  all_match = false;
                  bad = e.name;
                  bad_read = true;
                  break;
                }
                if (to_base64(Sha256Of(raw)) != want) {
                  all_match = false;
                  bad = e.name;
                  break;
                }
              }
              if (!all_match) {
                detail = bad_missing
                             ? "MANIFEST.MF 缺条目 " + bad + " 的摘要"
                             : (bad_read
                                    ? "条目 " + bad + " 解压失败"
                                    : "条目 " + bad +
                                          " 的 SHA-256 摘要与 MANIFEST.MF "
                                          "不一致");
              } else if (rsa_bytes.empty() || rsa_bytes[0] != 0x30) {
                // .RSA is not a DER SEQUENCE at all: a certificate
                // problem, not a digest problem (PKG-449, §6.7).
                detail = "v1 证书解析失败（非 RSA 公钥或 DER 结构错）";
                fail_code = "PKG-449";
              } else {
                // PKCS#7: content == SF, messageDigest == SHA256(SF),
                // RSA signature verifies with the embedded cert.
                Pkcs7Parsed pkcs7;
                if (!parse_pkcs7_signed_data(rsa_bytes, &pkcs7)) {
                  // PKCS#7 结构错，或内容未内嵌（detached，openssl cms
                  // 默认出此形态；tiecc 只认内嵌形态）。
                  detail = "v1 .RSA 解析失败（PKCS#7 结构错或内容未内嵌）";
                  fail_code = "PKG-449";
                } else if (pkcs7.content != sf_bytes) {
                  detail = ".RSA 封装内容与 .SF 不符";
                  fail_code = "PKG-449";
                } else if (pkcs7.message_digest != Sha256Of(sf_bytes)) {
                  detail = ".RSA 的 messageDigest 与 .SF 不符";
                  fail_code = "PKG-449";
                } else {
                  packaging_detail::BigUint n, e;
                  if (!parse_cert_pubkey(pkcs7.cert_der, &n, &e)) {
                    detail = "v1 证书解析失败（非 RSA 公钥或 DER 结构错）";
                    fail_code = "PKG-449";
                  } else {
                    std::vector<uint8_t> attrs_digest =
                        Sha256Of(pkcs7.auth_attrs_set);
                    if (!rsa_verify_pkcs1_sha256(n, e, attrs_digest,
                                                 pkcs7.signature)) {
                      detail = "v1 RSA 验签失败（签名与证书公钥不符）";
                      fail_code = "PKG-449";
                    } else {
                      pass = true;
                    }
                  }
                }
              }
            }
          }
        }
      }
    }
    if (pass) {
      detail = "全部条目摘要与 MANIFEST.MF 一致，.SF 摘要一致，.RSA "
               "结构正常，RSA 签名验证通过";
    }
    VerifyItem item;
    item.id = "V-S1";
    item.passed = pass;
    item.first_passed = pass;
    item.skipped = skipped;
    item.detail = detail;
    item.fail_detail = detail;
    item.fail_code = fail_code;
    result.items.push_back(std::move(item));
    if (!pass && !skipped) result.ok = false;
  }

  // ---- V-S2: v2 block ----
  std::vector<uint8_t> v2_digest;
  std::vector<uint8_t> recomputed;  // content digest (v3对照用)
  {
    bool pass = false;
    bool skipped = false;
    std::string detail;
    // 第 3 段 W10：RSA 阶段（证书公钥解析 / 签名验证）失败用新码
    // PKG-453——设计 §7.4 写 PKG-447，但该码第 2 段 D-INT-40 已
    // 占用（非 ASCII .so 名，V-S8），C-18 禁复用；全仓核对
    // PKG-453 空闲（见 STAGE3-REPORT.md W10 一节）。结构/摘要
    // 失败仍报 PKG-442（V-S1 的 PKG-441/PKG-449 分段前例）。
    std::string fail_code = "PKG-442";
    if (unsigned_apk) {
      skipped = true;
      detail = "未签名";
    } else if (!has_signing_block) {
      detail = "缺 APK Signing Block";
    } else {
      const std::vector<uint8_t>* v2 = nullptr;
      for (const auto& p : signing_pairs)
        if (p.first == 0x7109871a) v2 = &p.second;
      if (v2 == nullptr) {
        detail = "APK Signing Block 里无 v2 块（id 0x7109871a）";
      } else {
        SignerParsed signer;
        // Block value = Lp(sequence of signers) (D-INT-17); then one
        // Lp(signer) inside the sequence.
        LpReader vr{v2->data(), v2->size(), 0};
        const uint8_t* seq = nullptr;
        size_t seq_len = 0;
        const uint8_t* sdata = nullptr;
        size_t sdata_len = 0;
        bool seq_ok = vr.ReadLp(&seq, &seq_len);
        LpReader sr{seq, seq_len, 0};
        if (!seq_ok || !sr.ReadLp(&sdata, &sdata_len) ||
            !ParseSigner(sdata, sdata_len, false, &signer)) {
          detail = "v2 块结构解析失败";
        } else {
          std::vector<uint8_t> expect =
              apk_content_digest_sha256(apk, signing_block_size);
          recomputed = expect;
          if (expect.empty()) {
            detail = "v2 内容摘要计算失败";
          } else if (signer.digest != expect) {
            detail = "content digest 与 v2 块内摘要不一致";
          } else {
            packaging_detail::BigUint n, e;
            if (!parse_cert_pubkey(signer.cert_der, &n, &e)) {
              detail = "v2 证书公钥解析失败";
              fail_code = "PKG-453";
            } else if (!rsa_verify_pkcs1_sha256(
                           n, e, Sha256Of(signer.signed_data),
                           signer.signature)) {
              detail = "v2 签名验证失败";
              fail_code = "PKG-453";
            } else {
              pass = true;
              v2_digest = signer.digest;
              detail = "content digest 一致（SHA-256）；签名者证书指纹前 "
                       "16 位：" +
                       sha256_hex(signer.cert_der.data(),
                                  signer.cert_der.size())
                           .substr(0, 16);
            }
          }
        }
      }
    }
    VerifyItem item;
    item.id = "V-S2";
    item.passed = pass;
    item.first_passed = pass;
    item.skipped = skipped;
    item.detail = detail;
    item.fail_detail = detail;
    item.fail_code = fail_code;
    result.items.push_back(std::move(item));
    if (!pass && !skipped) result.ok = false;
  }

  // ---- V-S3: v3 block ----
  {
    bool pass = false;
    bool skipped = false;
    std::string detail;
    // 第 3 段 W10：同 V-S2，RSA 阶段失败报 PKG-453（设计 §7.4 的
    // PKG-447 已被 V-S8 占用，见上）；结构/摘要失败仍报 PKG-443。
    std::string fail_code = "PKG-443";
    if (unsigned_apk) {
      skipped = true;
      detail = "未签名";
    } else if (!has_signing_block) {
      detail = "缺 APK Signing Block";
    } else {
      const std::vector<uint8_t>* v3 = nullptr;
      for (const auto& p : signing_pairs)
        if (p.first == 0xf05368c0) v3 = &p.second;
      if (v3 == nullptr) {
        detail = "APK Signing Block 里无 v3 块（id 0xf05368c0）";
      } else {
        SignerParsed signer;
        LpReader vr{v3->data(), v3->size(), 0};
        const uint8_t* seq = nullptr;
        size_t seq_len = 0;
        const uint8_t* sdata = nullptr;
        size_t sdata_len = 0;
        bool seq_ok = vr.ReadLp(&seq, &seq_len);
        LpReader sr{seq, seq_len, 0};
        if (!seq_ok || !sr.ReadLp(&sdata, &sdata_len) ||
            !ParseSigner(sdata, sdata_len, true, &signer)) {
          detail = "v3 块结构解析失败";
        } else if (signer.min_sdk != 26 || signer.max_sdk != 0x7fffffff) {
          detail = "v3 min/max SDK 不符（须为 26 / 0x7fffffff）";
        } else if (!v2_digest.empty() && signer.digest != v2_digest) {
          detail = "v3 摘要与 v2 摘要不一致";
        } else if (!recomputed.empty() && signer.digest != recomputed) {
          // 只对照 v2 存储摘要不够：内容被改后 v2/v3 存储摘要仍彼此
          // 一致，须同时对照重算值，否则篡改包的 v3 会误报 ok。
          detail = "v3 摘要与内容重算摘要不一致";
        } else {
          packaging_detail::BigUint n, e;
          if (!parse_cert_pubkey(signer.cert_der, &n, &e)) {
            detail = "v3 证书公钥解析失败";
            fail_code = "PKG-453";
          } else if (!rsa_verify_pkcs1_sha256(
                         n, e, Sha256Of(signer.signed_data),
                         signer.signature)) {
            detail = "v3 签名验证失败";
            fail_code = "PKG-453";
          } else {
            pass = true;
            detail = "摘要与 v2 一致且与内容重算一致";
          }
        }
      }
    }
    VerifyItem item;
    item.id = "V-S3";
    item.passed = pass;
    item.first_passed = pass;
    item.skipped = skipped;
    item.detail = detail;
    item.fail_detail = detail;
    item.fail_code = fail_code;
    result.items.push_back(std::move(item));
    if (!pass && !skipped) result.ok = false;
  }

  // ---- V-S4: ZIP structure + .so alignment (two printed rows) ----
  {
    bool zip_ok = true;
    std::string zip_detail;
    size_t checked = 0, skipped = 0;
    std::string fail_detail;
    for (size_t i = 0; i < cd.entries.size() && zip_ok; ++i) {
      for (size_t j = i + 1; j < cd.entries.size(); ++j) {
        if (cd.entries[i].name == cd.entries[j].name) {
          fail_detail = "条目重名：" + cd.entries[i].name;
          zip_ok = false;
          break;
        }
      }
    }
    for (const auto& e : cd.entries) {
      if (!zip_ok) break;
      if (e.method != 0 && e.method != 8) {
        // Old CLI wording: unsupported methods were skipped, not
        // failed (their CRC cannot be checked without a decoder).
        ++skipped;
        continue;
      }
      // D-INT-39: a non-ASCII entry name must carry the UTF-8 flag
      // (bit 11) in BOTH the local header and the central directory.
      // The name bytes alone cannot tell the installer the encoding.
      // D-INT-40 correction: the CP437-misread mechanism once written
      // here is falsified (device `ls` showed no lib/ dir at all —
      // the installer skips non-ASCII .so entries entirely, it does
      // not install them under a mangled name). The flag is still
      // required by the ZIP spec (APPNOTE §4.4.5) and stays checked.
      if (HasNonAsciiBytes(e.name)) {
        bool cd_utf8 = (e.flags & kZipFlagUtf8) != 0;
        bool lh_utf8 = (e.local_flags & kZipFlagUtf8) != 0;
        if (!cd_utf8 || !lh_utf8) {
          std::string missing;
          if (!lh_utf8) missing = "本地文件头";
          if (!cd_utf8) {
            if (!missing.empty()) missing += "、";
            missing += "中央目录";
          }
          fail_detail = "条目 " + e.name + " 含非 ASCII 文件名但 " +
                        missing +
                        " 未置 UTF-8 标志（bit 11，ZIP 规范要求非 ASCII "
                        "文件名置该标志）";
          zip_ok = false;
          break;
        }
      }
      std::vector<uint8_t> raw;
      bool entry_skip = false;
      if (!ZipEntryRawData(apk, e, &raw, &entry_skip)) {
        if (entry_skip) {
          ++skipped;
          continue;
        }
        fail_detail = "条目 " + e.name + " 解压失败";
        zip_ok = false;
        break;
      }
      if (Crc32Ieee(raw) != e.crc32) {
        fail_detail = "条目 " + e.name + " CRC 不一致";
        zip_ok = false;
        break;
      }
      ++checked;
    }
    if (zip_ok) {
      if (skipped > 0) {
        zip_detail = std::to_string(cd.entries.size()) + " 个条目，CRC 已验 " +
                     std::to_string(checked) + " 个，跳过 " +
                     std::to_string(skipped) +
                     " 个（DEFLATED 条目未解压，本次构建未编入 zlib）";
      } else {
        zip_detail = std::to_string(cd.entries.size()) +
                     " 个条目，CRC 全过，无重名";
      }
    } else {
      zip_detail = fail_detail;
    }
    bool so_ok = true;
    std::string so_detail;
    size_t so_count = 0;
    std::string so_list;
    for (const auto& e : cd.entries) {
      if (e.name.size() < 3 ||
          e.name.compare(e.name.size() - 3, 3, ".so") != 0)
        continue;
      ++so_count;
      if (!so_list.empty()) so_list += "、";
      so_list += e.name;
      if (e.method != 0) {
        so_ok = false;
        so_detail = ".so 条目须为 STORED：" + e.name;
        break;
      }
      if (e.data_offset % 4096 != 0) {
        so_ok = false;
        so_detail = ".so 数据偏移未按 4096 对齐：" + e.name + "（偏移 " +
                    std::to_string(e.data_offset) + "）";
        break;
      }
    }
    if (so_ok) {
      if (so_count == 0) {
        so_ok = false;
        so_detail = "包内无 .so";
      } else {
        so_detail = std::to_string(so_count) +
                    " 个 .so，数据偏移均按 4096 对齐（" + so_list + "）";
      }
    }
    add2("V-S4", zip_ok, false, zip_detail, so_ok, false, so_detail,
         zip_ok ? so_detail : zip_detail, "PKG-444");
  }

  // ---- V-S5: Manifest semantics ----
  // Parsed once here; package / hasCode / main activity / lib_name are
  // reused by V-S7 below.
  std::string manifest_package;
  bool manifest_has_code = true;
  std::string main_activity_name;
  std::string manifest_lib_name;
  // D-INT-129 (V-S11 用)：application 的 icon 属性。无 icon 时
  // manifest_icon_is_ref 为 false 且 manifest_icon 为空；有 icon 时
  // manifest_icon 是规范串（如 "@mipmap/ic_launcher"），
  // manifest_icon_id 是引用 ID（字符串形态时为 0）。
  std::string manifest_icon;
  int32_t manifest_icon_id = 0;
  bool manifest_icon_is_ref = false;
  // Stage 3 (W9, §7.3): static receivers, collected in V-S5 and
  // checked against the DEX in V-S7 (row 9).
  std::vector<ManifestReceiver> manifest_receivers;
  {
    bool pass = false;
    std::string detail;
    const ZipCentralEntry* mf = FindEntry(cd, "AndroidManifest.xml");
    if (mf == nullptr) {
      detail = "缺 AndroidManifest.xml";
    } else {
      std::vector<uint8_t> axml_bytes;
      bool axml_skip = false;
      if (!ZipEntryRawData(apk, *mf, &axml_bytes, &axml_skip)) {
        detail = "AndroidManifest.xml 解压失败";
      } else {
        AxmlElement root;
        Diagnostics axml_diags;
        if (!read_axml(axml_bytes, &root, axml_diags)) {
          detail = "AXML 解析失败：" +
                   (axml_diags.has_errors()
                        ? axml_diags.first_error().message
                        : "结构不对");
        } else if (root.name != "manifest") {
          detail = "AndroidManifest.xml 根节点不是 manifest";
        } else {
          manifest_package = root.attr_value("", "package");
          if (manifest_package.empty()) {
            detail = "package 为空";
          } else {
            const AxmlElement* app = nullptr;
            for (const auto& c : root.children)
              if (c.name == "application") app = &c;
            if (app == nullptr) {
              detail = "manifest 缺少 application 节点";
            } else {
              // hasCode (absent = Android default true) + the
              // MAIN/LAUNCHER activity's name (any shape; V-S5's
              // shape check is separate) + lib_name.
              const AxmlAttribute* hc =
                  app->find_attr(kAndroidNamespace, "hasCode");
              if (hc != nullptr) manifest_has_code = hc->int_value != 0;
              // D-INT-129 (V-S11 用)：读 application 的 icon 属性。
              if (const AxmlAttribute* ic =
                      app->find_attr(kAndroidNamespace, "icon")) {
                manifest_icon = ic->value;
                manifest_icon_is_ref =
                    ic->kind == AxmlAttribute::Kind::Reference;
                manifest_icon_id =
                    manifest_icon_is_ref ? ic->ref_value : 0;
              }
              // Stage 3 (W9, §7.3): collect <receiver> nodes for the
              // V-S7 check (exported + intent-filter + class in DEX).
              for (const auto& comp : app->children) {
                if (comp.name != "receiver") continue;
                ManifestReceiver recv;
                recv.name = comp.attr_value(kAndroidNamespace, "name");
                recv.exported =
                    comp.find_attr(kAndroidNamespace, "exported") !=
                    nullptr;
                for (const auto& child : comp.children)
                  if (child.name == "intent-filter")
                    recv.has_intent_filter = true;
                manifest_receivers.push_back(std::move(recv));
              }
              bool has_main = false;
              for (const auto& act : app->children) {
                if (act.name != "activity") continue;
                std::string act_name =
                    act.attr_value(kAndroidNamespace, "name");
                bool main_action = false, launcher = false;
                for (const auto& child : act.children) {
                  if (child.name == "intent-filter") {
                    for (const auto& f : child.children) {
                      if (f.name == "action" &&
                          f.attr_value(kAndroidNamespace, "name") ==
                              "android.intent.action.MAIN")
                        main_action = true;
                      if (f.name == "category" &&
                          f.attr_value(kAndroidNamespace, "name") ==
                              "android.intent.category.LAUNCHER")
                        launcher = true;
                    }
                  }
                  if (child.name == "meta-data" &&
                      child.attr_value(kAndroidNamespace, "name") ==
                          "android.app.lib_name")
                    manifest_lib_name = child.attr_value(kAndroidNamespace,
                                                         "value");
                }
                if (main_action && launcher) {
                  main_activity_name = act_name;
                  // The main activity is android.app.NativeActivity
                  // when the APK has no DEX, and the compiler-generated
                  // carrier subclass <package>.TieDirectActivity when
                  // it does (W5, P2-3). Any other activity name is not
                  // the main activity.
                  if (act_name == "android.app.NativeActivity" ||
                      act_name == manifest_package + ".TieDirectActivity")
                    has_main = true;
                }
              }
              if (!has_main) {
                detail = "主 Activity 缺失（无 MAIN + LAUNCHER 的 activity）";
              } else {
                // The .so linkage check follows the carrier (D-INT-80).
                // Native mode needs android.app.lib_name pointing at
                // an in-package .so; Activity mode writes no lib_name
                // (the .so is loaded by the generated onCreate through
                // System.loadLibrary) and is coherent iff classes.dex
                // holds the carrier class whose superclass is
                // android/app/Activity, plus at least one .so under
                // lib/arm64-v8a/.
                std::string link_detail;
                bool activity_carrier = false;
                if (manifest_lib_name.empty()) {
                  std::string carrier_binary = manifest_package;
                  for (char& c : carrier_binary)
                    if (c == '.') c = '/';
                  carrier_binary += "/TieDirectActivity";
                  const ZipCentralEntry* dex_entry =
                      FindEntry(cd, "classes.dex");
                  std::vector<uint8_t> dex_bytes;
                  bool dex_skip = false;
                  if (dex_entry == nullptr ||
                      !ZipEntryRawData(apk, *dex_entry, &dex_bytes,
                                       &dex_skip)) {
                    link_detail =
                        "缺 android.app.lib_name（且无 classes.dex 可核对载体）";
                  } else {
                    DexInfo dex_info = ReadDexInfo(dex_bytes);
                    auto sup = dex_info.ok
                                   ? dex_info.class_supers.find(
                                         carrier_binary)
                                   : dex_info.class_supers.end();
                    if (!dex_info.ok ||
                        sup == dex_info.class_supers.end()) {
                      link_detail = "缺 android.app.lib_name（且 "
                                    "classes.dex 里无载体类 " +
                                    carrier_binary + "）";
                    } else if (sup->second != "android/app/Activity") {
                      link_detail = "缺 android.app.lib_name（载体超类为 " +
                                    sup->second +
                                    "，不是 android/app/Activity）";
                    } else {
                      bool has_so = false;
                      for (const auto& e : cd.entries) {
                        if (e.name.rfind("lib/arm64-v8a/", 0) == 0 &&
                            e.name.size() > 4 &&
                            e.name.compare(e.name.size() - 3, 3,
                                           ".so") == 0) {
                          has_so = true;
                          break;
                        }
                      }
                      if (!has_so) {
                        link_detail =
                            "Activity 载体但包内无 lib/arm64-v8a/*.so";
                      } else {
                        activity_carrier = true;
                      }
                    }
                  }
                } else {
                  std::string so_path =
                      "lib/arm64-v8a/lib" + manifest_lib_name + ".so";
                  const ZipCentralEntry* so_entry = FindEntry(cd, so_path);
                  if (so_entry == nullptr) {
                    link_detail =
                        "android.app.lib_name 指向的 .so 不在包内：" +
                        so_path;
                  } else if (HasNonAsciiBytes(manifest_lib_name) &&
                             ((so_entry->flags & kZipFlagUtf8) == 0 ||
                              (so_entry->local_flags & kZipFlagUtf8) == 0)) {
                    // D-INT-39: the entry bytes match lib_name, but a
                    // non-ASCII name needs bit 11 per the ZIP spec.
                    // D-INT-40 correction: the CP437-misread mechanism
                    // once written here is falsified — the installer
                    // skips non-ASCII .so entries entirely (device `ls`
                    // showed no lib/ dir at all), so a non-ASCII
                    // lib_name can never load. V-S8 now fails any
                    // non-ASCII lib_name outright; this branch stays as
                    // defense-in-depth for foreign APKs.
                    link_detail = "lib_name 为 " + manifest_lib_name +
                                  "（非 ASCII），但 .so 条目 " + so_path +
                                  " 未置 UTF-8 标志（bit 11，ZIP 规范要求）；"
                                  "且安装器会跳过非 ASCII 的 .so 条目，"
                                  "loadLibrary 找不到库";
                  }
                }
                if (!link_detail.empty()) {
                  detail = link_detail;
                } else {
                  pass = true;
                  detail = "package=" + manifest_package;
                  const AxmlElement* uses_sdk = nullptr;
                  std::vector<std::string> permissions;
                  for (const auto& c : root.children) {
                    if (c.name == "uses-sdk") uses_sdk = &c;
                    if (c.name == "uses-permission") {
                      std::string p = c.attr_value(kAndroidNamespace,
                                                   "name");
                      if (!p.empty()) permissions.push_back(p);
                    }
                  }
                  if (uses_sdk != nullptr) {
                    const AxmlAttribute* min_attr =
                        uses_sdk->find_attr(kAndroidNamespace,
                                            "minSdkVersion");
                    if (min_attr != nullptr) {
                      detail += "，minSdk=" +
                                std::to_string(min_attr->int_value);
                    }
                    const AxmlAttribute* tgt_attr =
                        uses_sdk->find_attr(kAndroidNamespace,
                                            "targetSdkVersion");
                    if (tgt_attr != nullptr) {
                      detail += "，targetSdk=" +
                                std::to_string(tgt_attr->int_value);
                    }
                  }
                  detail += "，主 Activity 存在，";
                  if (activity_carrier)
                    detail += "Activity 载体（无 lib_name）";
                  else
                    detail += "lib_name=" + manifest_lib_name;
                  if (!permissions.empty()) {
                    detail += "，权限：";
                    for (size_t i = 0; i < permissions.size(); ++i) {
                      if (i != 0) detail += "、";
                      detail += permissions[i];
                    }
                  }
                }
              }
            }
          }
        }
      }
    }
    VerifyItem item;
    item.id = "V-S5";
    item.passed = pass;
    item.first_passed = pass;
    item.detail = detail;
    item.fail_detail = detail;
    item.fail_code = "PKG-445";
    result.items.push_back(std::move(item));
    if (!pass) result.ok = false;
  }

  // ---- V-S6: .so dynamic dependencies (moved down from the CLI,
  // D-INT-24) ----
  {
    bool pass = true;
    std::string detail;
    std::string checked;
    for (const auto& entry : cd.entries) {
      if (entry.name.size() < 3 ||
          entry.name.compare(entry.name.size() - 3, 3, ".so") != 0)
        continue;
      std::vector<uint8_t> so_bytes;
      bool so_skip = false;
      if (!ZipEntryRawData(apk, entry, &so_bytes, &so_skip)) continue;
      if (elf_machine(so_bytes) != 183) continue;
      for (const std::string& lib : elf_needed_libraries(so_bytes)) {
        if (lib == "libc.so.6") {
          detail = ".so " + entry.name +
                   " 依赖宿主 glibc（DT_NEEDED libc.so.6），真机 bionic "
                   "无法加载，须用 NDK clang 重链";
          pass = false;
          break;
        }
      }
      if (!pass) break;
      for (const std::string& name : elf_verneed_names(so_bytes)) {
        if (name == "libc.so.6" || StartsWith(name, "GLIBC_")) {
          detail = ".so " + entry.name + " 含宿主 glibc 版本引用（" + name +
                   "），真机 bionic 没有符号版本机制，须用 NDK clang 重链";
          pass = false;
          break;
        }
      }
      if (!pass) break;
      if (!checked.empty()) checked += "、";
      checked += entry.name;
    }
    if (pass) {
      detail = checked.empty()
                   ? "无动态依赖需要检查"
                   : "无 libc.so.6 / GLIBC_* 引用（" + checked + "）";
    }
    VerifyItem item;
    item.id = "V-S6";
    item.passed = pass;
    item.first_passed = pass;
    item.detail = detail;
    item.fail_detail = detail;
    item.fail_code = "PKG-450";  // W8: design assigned no code to V-S6
    result.items.push_back(std::move(item));
    if (!pass) result.ok = false;
  }

  // ---- V-S7: DEX (two printed rows: dex 与 hasCode / DEX 载体类) ----
  // W7 multidex（设计 §5、§8.2）：循环处理 classes.dex、classes2.dex……
  //   - 顺序：从 dex 编号须连续（classes.dex → classes2.dex → ……），
  //     缺失/跳号报 PKG-452（设计附录 A 写 PKG-450，但 PKG-450 已被
  //     V-S6（.so 动态依赖）占用，见 apk_verify.h；C-18 不改旧码，
  //     故 multidex 顺序错用新码 PKG-452）。
  //   - 每 dex 各自结构自验 + 引用计数 < 65,536 + 4 字节对齐（PKG-446
  //     口径扩展到全部 dex 条目）。
  //   - 无类跨 dex 重复（同一类出现在两个 dex → TD-D-120）。
  //   - 主 dex 含启动类：任一 dex 含 TieDirectActivity 时它必须在
  //     classes.dex 内，否则 TD-D-118。
  {
    // 收集 dex 条目（按编号顺序）。
    std::vector<std::pair<std::string, const ZipCentralEntry*>> dex_entries;
    for (int n = 1;; ++n) {
      std::string name =
          n == 1 ? "classes.dex" : "classes" + std::to_string(n) + ".dex";
      const ZipCentralEntry* e = FindEntry(cd, name);
      if (e == nullptr) break;
      dex_entries.push_back({name, e});
    }
    // 顺序错：ZIP 内出现 classes3.dex 却无 classes2.dex（FindEntry
    // 循环在首个缺失处停下，后续条目须逐一核对，不得静默漏过）。
    bool seq_ok = true;
    std::string seq_bad;
    for (const auto& e : cd.entries) {
      if (e.name == "classes.dex" || e.name == "classes2.dex") continue;
      if (e.name.rfind("classes", 0) == 0 && e.name.size() > 4 &&
          e.name.compare(e.name.size() - 4, 4, ".dex") == 0) {
        bool found = false;
        for (const auto& d : dex_entries)
          if (d.first == e.name) found = true;
        if (!found) {
          seq_ok = false;
          seq_bad = e.name;
          break;
        }
      }
    }
    bool row8_pass = true;
    std::string row8_detail;
    std::string row8_code;
    bool row9_pass = true;
    bool row9_skip = false;
    std::string row9_detail;
    std::string row9_code;
    std::vector<std::string> all_classes;  // 全部 dex 的类名并集
    std::vector<std::pair<std::string, std::string>> all_natives;
    std::string main_dex_classes_detail;
    if (!seq_ok) {
      row8_pass = false;
      row8_detail = "multidex 从 dex 顺序错：包内有 " + seq_bad +
                    " 但前面的 dex 缺失（编号须连续）";
      row8_code = "PKG-452";
      row9_skip = true;
      row9_detail = "从 dex 顺序错，载体类未核对";
    } else if (dex_entries.empty()) {
      if (!manifest_has_code) {
        row8_detail = "hasCode=false，包内无 classes.dex";
      } else {
        row8_pass = false;
        row8_detail = "hasCode=true 但包内无 classes.dex";
        row8_code = "MFT-342";
      }
      row9_skip = true;
      row9_detail = "包内无 classes.dex，无载体类检查";
    } else if (!manifest_has_code) {
      row8_pass = false;
      row8_detail = "hasCode=false 但包内有 classes.dex";
      row8_code = "MFT-342";
      row9_skip = true;
      row9_detail = "hasCode=false，载体类未核对";
    } else {
      // 逐 dex 核对。
      std::vector<std::string> per_dex_counts;
      std::vector<std::string> main_classes;
      std::set<std::string> seen_classes;
      bool dup_found = false;
      std::string dup_name;
      bool activity_outside_main = false;
      for (size_t di = 0; di < dex_entries.size() && row8_pass; ++di) {
        const std::string& dex_name = dex_entries[di].first;
        const ZipCentralEntry* dex_entry = dex_entries[di].second;
        if (dex_entry->data_offset % 4 != 0) {
          row8_pass = false;
          row8_detail = dex_name + " 数据偏移未按 4 字节对齐（偏移 " +
                        std::to_string(dex_entry->data_offset) + "）";
          row8_code = "PKG-446";
          row9_skip = true;
          row9_detail = dex_name + " 未对齐，载体类未核对";
          break;
        }
        std::vector<uint8_t> dex_bytes;
        bool dex_skip = false;
        bool dex_read = ZipEntryRawData(apk, *dex_entry, &dex_bytes, &dex_skip);
        if (!dex_read) {
          row8_pass = false;
          row8_detail = dex_name + " 解压失败";
          row8_code = "PKG-444";
          row9_skip = true;
          row9_detail = dex_name + " 读不到，载体类未核对";
          break;
        }
        Diagnostics dex_diags;
        if (!verify_dex_bytes(dex_bytes, dex_diags)) {
          row8_pass = false;
          row8_detail = dex_name + " DEX 结构自验失败：" +
                        (dex_diags.has_errors()
                             ? dex_diags.first_error().message
                             : "结构不对");
          row8_code = dex_diags.has_errors() ? dex_diags.first_error().code
                                              : "TD-D-115";
          row9_skip = true;
          row9_detail = dex_name + " DEX 结构自验失败，载体类未核对";
          break;
        }
        DexInfo dex_info = ReadDexInfo(dex_bytes);
        if (!dex_info.ok) {
          row8_pass = false;
          row8_detail = dex_name + " DEX 结构自验失败：元数据读不到";
          row8_code = "TD-D-115";
          row9_skip = true;
          row9_detail = dex_name + " DEX 结构自验失败，载体类未核对";
          break;
        }
        if (dex_info.method_ref_count > 65535 ||
            dex_info.field_ref_count > 65535) {
          row8_pass = false;
          row8_detail = dex_name + " DEX 引用计数超限：方法 " +
                        std::to_string(dex_info.method_ref_count) +
                        "/65536，字段 " +
                        std::to_string(dex_info.field_ref_count) + "/65536";
          row8_code = dex_info.method_ref_count > 65535 ? "TD-D-102"
                                                        : "TD-D-103";
          row9_skip = true;
          row9_detail = dex_name + " DEX 引用计数超限，载体类未核对";
          break;
        }
        per_dex_counts.push_back(
            dex_name + " 方法 " +
            std::to_string(dex_info.method_ref_count) + "/65536，字段 " +
            std::to_string(dex_info.field_ref_count) + "/65536");
        for (const std::string& cls : dex_info.class_names) {
          if (!seen_classes.insert(cls).second && !dup_found) {
            dup_found = true;
            dup_name = cls;
          }
          all_classes.push_back(cls);
          if (di == 0) main_classes.push_back(cls);
          if (di != 0 && EndsWith(cls, "/TieDirectActivity"))
            activity_outside_main = true;
        }
        for (const auto& nm : dex_info.native_methods)
          all_natives.push_back(nm);
      }
      if (row8_pass && dup_found) {
        row8_pass = false;
        row8_detail = "同一类出现在两个 dex： " + dup_name;
        row8_code = "TD-D-120";
        row9_skip = true;
        row9_detail = "类跨 dex 重复，载体类未核对";
      } else if (row8_pass && activity_outside_main) {
        row8_pass = false;
        row8_detail = "主 dex 缺启动类：TieDirectActivity 在从 dex 内";
        row8_code = "TD-D-118";
        row9_skip = true;
        row9_detail = "启动类不在主 dex，载体类未核对";
      } else if (row8_pass) {
        std::string counts;
        for (size_t i = 0; i < per_dex_counts.size(); ++i) {
          if (i != 0) counts += "；";
          counts += per_dex_counts[i];
        }
        row8_detail = "hasCode=true，包内有 " +
                      std::to_string(dex_entries.size()) +
                      " 个 dex；DEX 结构自验通过；" + counts;
        // Carrier row: the carrier Activity class must be in the
        // DEX when the manifest's main activity names it.
        std::string want_carrier;
        if (main_activity_name ==
            manifest_package + ".TieDirectActivity") {
          want_carrier = manifest_package + ".TieDirectActivity";
          std::string want_binary = want_carrier;
          for (char& c : want_binary)
            if (c == '.') c = '/';
          bool found = false;
          for (const auto& cls : main_classes)
            if (cls == want_binary) found = true;
          if (!found) {
            row9_pass = false;
            row9_detail = "DEX 载体类缺失：主 dex 内无 " + want_binary;
            row9_code = "MFT-341";
          }
        }
        if (row9_pass) {
          // Stage 3 (W9, §7.3): a static receiver naming the
          // compiler-generated class must carry android:exported +
          // an intent-filter (MFT-345, the same rule as generation)
          // and the class must exist in the DEX (MFT-341). Receivers
          // naming any other class are library components, not this
          // check's business (their class existence is a C5
          // build-time matter, not a verify-apk one).
          std::string want_receiver =
              manifest_package + ".TieDirectReceiver";
          std::string want_receiver_binary = want_receiver;
          for (char& c : want_receiver_binary)
            if (c == '.') c = '/';
          for (const auto& recv : manifest_receivers) {
            std::string resolved = recv.name;
            if (!resolved.empty() && resolved[0] == '.')
              resolved = manifest_package + resolved;
            if (resolved != want_receiver) continue;
            if (!recv.exported || !recv.has_intent_filter) {
              std::string missing;
              if (!recv.exported) missing = "android:exported";
              if (!recv.has_intent_filter) {
                if (!missing.empty()) missing += " 与 ";
                missing += "intent-filter";
              }
              row9_pass = false;
              row9_detail = "静态 receiver 缺 " + missing + "： " + resolved;
              row9_code = "MFT-345";
              break;
            }
            bool found = false;
            for (const auto& cls : all_classes)
              if (cls == want_receiver_binary) found = true;
            if (!found) {
              row9_pass = false;
              row9_detail =
                  "静态 receiver 的类在 DEX 里缺失： " + want_receiver_binary;
              row9_code = "MFT-341";
              break;
            }
          }
        }
        if (row9_pass) {
          // List the carrier classes actually present.
          std::string carriers;
          for (const auto& cls : all_classes) {
            if (EndsWith(cls, "/TieDirectActivity") ||
                EndsWith(cls, "/TieDirectReceiver")) {
              if (!carriers.empty()) carriers += "、";
              carriers += cls;
            }
          }
          row9_detail =
              carriers.empty()
                  ? "DEX 内无载体类（主 Activity 为 " +
                        main_activity_name + "）"
                  : "载体类：" + carriers;
        }
        if (row9_pass) {
          // PKG-448: every native method the DEX references must
          // have its JNI export in the APK's main .so.
          std::string so_path = "lib/arm64-v8a/lib" +
                                manifest_lib_name + ".so";
          const ZipCentralEntry* so_entry = FindEntry(cd, so_path);
          if (so_entry != nullptr && !manifest_lib_name.empty()) {
            std::vector<uint8_t> so_bytes;
            bool so_skip = false;
            if (ZipEntryRawData(apk, *so_entry, &so_bytes, &so_skip)) {
              for (const auto& nm : all_natives) {
                std::string sym =
                    JniExportName(nm.first, nm.second);
                if (!elf_has_symbol(so_bytes, sym)) {
                  row9_pass = false;
                  row9_detail =
                      "DEX 引用的 native 方法在 .so 中缺失：" + sym;
                  row9_code = "PKG-448";
                  break;
                }
              }
            }
          }
        }
      }
    }
    std::string fail_code = !row8_pass ? row8_code : row9_code;
    std::string fail_detail =
        !row8_pass ? row8_detail : (row9_pass ? row8_detail : row9_detail);
    add2("V-S7", row8_pass, false, row8_detail, row9_pass, row9_skip,
         row9_detail, fail_detail, fail_code);
  }

  // ---- V-S8: .so entry names and lib_name must be ASCII (D-INT-40) ----
  // The Android 16 installer skips non-ASCII .so entries entirely:
  // on the device the app directory contained only base.apk + oat,
  // no lib/ dir at all, so a non-ASCII lib_name can never be found
  // by System.loadLibrary. (D-INT-39's CP437-misread mechanism is
  // falsified by that `ls` — the file is never installed, not
  // installed under a mangled name.) The driver derives the .so base
  // name from the package's last segment (deriveAsciiSoName), so a
  // well-formed build never trips this; the check guards hand-built
  // or foreign APKs.
  {
    bool pass = true;
    std::string detail;
    for (const auto& e : cd.entries) {
      if (e.name.size() < 3 ||
          e.name.compare(e.name.size() - 3, 3, ".so") != 0)
        continue;
      if (HasNonAsciiBytes(e.name)) {
        pass = false;
        detail = ".so 条目名含非 ASCII：" + e.name +
                 "（Android 安装器会跳过该条目，.so 不落盘，"
                 "loadLibrary 找不到库）";
        break;
      }
    }
    if (pass && !manifest_lib_name.empty() &&
        HasNonAsciiBytes(manifest_lib_name)) {
      pass = false;
      detail = "android.app.lib_name 含非 ASCII：" + manifest_lib_name +
               "（Android 安装器会跳过该名字的 .so 条目，"
               "loadLibrary 找不到库）";
    }
    if (pass) {
      detail = "全部 .so 条目名与 lib_name 均为 ASCII（lib_name=" +
               manifest_lib_name + "）";
    }
    VerifyItem item;
    item.id = "V-S8";
    item.passed = pass;
    item.first_passed = pass;
    item.detail = detail;
    item.fail_detail = detail;
    item.fail_code = "PKG-447";
    result.items.push_back(std::move(item));
    if (!pass) result.ok = false;
  }

  // ---- V-S9: resources (W8, design §6.2/§8.2) ----
  // Only from APK bytes (no R.txt): res/ entries <-> R class fields
  // (both directions), final IDs unique, R class fields exist.
  // Failure code PKG-451. No res/ and no R classes -> skip; DEX
  // metadata unreadable -> skip (V-S7 owns structural failures).
  {
    auto hex_u32 = [](uint32_t v) {
      char buf[16];
      snprintf(buf, sizeof(buf), "%08x", v);
      return std::string(buf);
    };
    bool pass = true;
    bool skip = false;
    std::string detail;
    // res/ declarations (merged across entries; same extraction rules
    // as the pool's 1:1 check).
    std::set<std::pair<std::string, std::string>> declared;
    std::set<std::string> attrs;
    std::set<std::string> ids;
    size_t res_count = 0;
    for (const auto& e : cd.entries) {
      if (e.name.rfind("res/", 0) != 0) continue;
      std::vector<uint8_t> bytes;
      bool entry_skip = false;
      if (!ZipEntryRawData(apk, e, &bytes, &entry_skip)) continue;
      ++res_count;
      ResourceDeclarations d =
          ExtractResourceDeclarations(e.name.substr(4), bytes);
      for (const auto& kv : d.declared) declared.insert(kv);
      for (const std::string& a : d.attrs) attrs.insert(a);
      for (const std::string& id : d.ids) ids.insert(id);
    }
    // R class fields from all dexes.
    std::map<std::pair<std::string, std::string>, uint32_t> r_fields;
    std::set<std::pair<std::string, std::string>> r_arrays;
    std::set<std::string> r_styleable_suffixes;
    bool any_r_class = false;
    bool dex_unreadable = false;
    std::vector<DexInfo::StaticFieldValue> all_static;
    for (int n = 1;; ++n) {
      std::string name =
          n == 1 ? "classes.dex" : "classes" + std::to_string(n) + ".dex";
      const ZipCentralEntry* e = FindEntry(cd, name);
      if (e == nullptr) break;
      std::vector<uint8_t> dex_bytes;
      bool dex_skip = false;
      if (!ZipEntryRawData(apk, *e, &dex_bytes, &dex_skip)) {
        dex_unreadable = true;
        break;
      }
      DexInfo info = ReadDexInfo(dex_bytes);
      if (!info.ok || !info.static_fields_ok) {
        dex_unreadable = true;
        break;
      }
      for (const auto& f : info.static_fields) all_static.push_back(f);
    }
    // Classify R fields (two passes: arrays first, so styleable int
    // field names can be split by longest styleable prefix).
    std::vector<std::string> styleable_names;
    for (const auto& f : all_static) {
      std::string last = f.cls;
      size_t slash = last.rfind('/');
      if (slash != std::string::npos) last = last.substr(slash + 1);
      if (last.rfind("R$", 0) != 0) continue;
      any_r_class = true;
      if (last == "R$styleable" && f.type == "[I")
        styleable_names.push_back(f.name);
    }
    for (const auto& f : all_static) {
      std::string last = f.cls;
      size_t slash = last.rfind('/');
      if (slash != std::string::npos) last = last.substr(slash + 1);
      if (last.rfind("R$", 0) != 0) continue;
      std::string type = last.substr(2);
      if (type == "styleable") {
        if (f.type == "[I") {
          r_arrays.insert({type, f.name});
        } else if (f.type == "I" && f.has_value) {
          std::string styleable;
          for (const std::string& s : styleable_names) {
            if (f.name.compare(0, s.size(), s) == 0 &&
                f.name.size() > s.size() && f.name[s.size()] == '_') {
              if (s.size() > styleable.size()) styleable = s;
            }
          }
          std::string suffix;
          if (!styleable.empty())
            suffix = f.name.substr(styleable.size() + 1);
          else {
            size_t us = f.name.find('_');
            suffix = us == std::string::npos ? f.name
                                             : f.name.substr(us + 1);
          }
          r_styleable_suffixes.insert(suffix);
        }
      } else if (f.type == "I" && f.has_value) {
        r_fields[{type, f.name}] = f.value;
      }
    }
    auto has_r_decl = [&](const std::string& type, const std::string& name) {
      if (r_fields.count({type, name}) != 0 ||
          r_arrays.count({type, name}) != 0)
        return true;
      if (type == "anim")
        return r_fields.count({"animator", name}) != 0 ||
               r_arrays.count({"animator", name}) != 0;
      if (type == "animator")
        return r_fields.count({"anim", name}) != 0 ||
               r_arrays.count({"anim", name}) != 0;
      return false;
    };
    if (dex_unreadable) {
      skip = true;
      detail = "DEX 元数据读不到，资源检查跳过";
    } else if (declared.empty() && attrs.empty() && ids.empty() &&
               !any_r_class) {
      skip = true;
      detail = "无 res/ 且无 R 类";
    } else {
      // Check 1: res/ declarations -> R fields.
      for (const auto& kv : declared) {
        // D-INT-129（设计 §11）：mipmap 不生成 R 类字段（app 图标
        // 只走 arsc，不走 R 类），故 V-S9 跳过 mipmap 声明。
        if (kv.first == "mipmap") continue;
        if (kv.first == "styleable") {
          if (r_arrays.count(kv) == 0) {
            pass = false;
            detail = "res/ 声明 styleable " + kv.second +
                     " 在 R 类中无对应 int[] 字段";
            break;
          }
          continue;
        }
        if (!has_r_decl(kv.first, kv.second)) {
          pass = false;
          detail = "res/ 声明 " + kv.first + " " + kv.second +
                   " 在 R 类中无对应字段";
          break;
        }
      }
      if (pass) {
        for (const std::string& a : attrs) {
          if (r_fields.count({"attr", a}) == 0 &&
              r_styleable_suffixes.count(a) == 0) {
            pass = false;
            detail = "values 声明 attr " + a + " 在 R 类中无对应字段";
            break;
          }
        }
      }
      if (pass) {
        for (const std::string& id : ids) {
          if (r_fields.count({"id", id}) == 0) {
            pass = false;
            detail = "声明 id " + id + " 在 R 类中无对应字段";
            break;
          }
        }
      }
      // Check 2: R fields -> res/ declarations.
      if (pass) {
        for (const auto& kv : r_fields) {
          if (declared.count(kv.first) != 0) continue;
          // attr 字段可由 <attr name> 声明支撑（attrs 集，不在
          // declared 内）；id 字段可由 @+id 声明支撑（ids 集）。
          if (kv.first.first == "attr" &&
              attrs.count(kv.first.second) != 0)
            continue;
          if (kv.first.first == "id" && ids.count(kv.first.second) != 0)
            continue;
          if (kv.first.first == "anim" &&
              declared.count({"animator", kv.first.second}) != 0)
            continue;
          if (kv.first.first == "animator" &&
              declared.count({"anim", kv.first.second}) != 0)
            continue;
          pass = false;
          detail = "R 类字段 R." + kv.first.first + "." + kv.first.second +
                   " 在 res/ 中无对应条目或声明";
          break;
        }
      }
      if (pass) {
        for (const auto& kv : r_arrays) {
          if (declared.count(kv) == 0) {
            pass = false;
            detail = "R 类字段 R.styleable." + kv.second +
                     " 在 res/ 中无对应 <declare-styleable>";
            break;
          }
        }
      }
      if (pass) {
        for (const std::string& s : r_styleable_suffixes) {
          if (s.rfind("android_", 0) == 0) continue;
          if (attrs.count(s) == 0) {
            pass = false;
            detail = "R$styleable 字段的 attr " + s +
                     " 未在任何库 values 中声明";
            break;
          }
        }
      }
      // Check 3: final IDs unique across distinct (type, name).
      // (Styleable indices are per-styleable and excluded.)
      if (pass) {
        std::map<uint32_t, std::pair<std::string, std::string>> by_value;
        for (const auto& kv : r_fields) {
          auto it = by_value.find(kv.second);
          if (it != by_value.end()) {
            pass = false;
            detail = "最终 ID 冲突：R." + kv.first.first + "." +
                     kv.first.second + " 与 R." + it->second.first + "." +
                     it->second.second + " 同为 0x" + hex_u32(kv.second);
            break;
          }
          by_value[kv.second] = kv.first;
        }
      }
      if (pass) {
        detail = "res/ 条目与 R 类字段一一对应；最终 ID 无冲突（R 字段 " +
                 std::to_string(r_fields.size() + r_arrays.size() +
                                r_styleable_suffixes.size()) +
                 " 个，res/ 条目 " + std::to_string(res_count) + " 个）";
      }
    }
    VerifyItem item;
    item.id = "V-S9";
    item.passed = pass;
    item.first_passed = pass;
    item.skipped = skip;
    item.detail = detail;
    item.fail_detail = detail;
    item.fail_code = "PKG-451";
    result.items.push_back(std::move(item));
    if (!pass) result.ok = false;
  }

  // ---- V-S10: .so 强未定义符号必须可解析 (D-INT-58) ----
  // 每个 .so 条目的强未定义符号（DYNSYM、SHN_UNDEF、非弱）必须能在
  // 本 .so、APK 内同名 DT_NEEDED .so 或随编译器附带的系统库符号清单
  // （src/runtime/system_symbols.txt，L-6，S4-L-5 (a)）里的 DT_NEEDED
  // 库里解析到；否则真机 dlopen 失败（D-INT-58 的光秃秃 "td_" 即
  // 此类：虚表槽位目标无原生定义，后端曾照发未定义重定位）。弱未
  // 定义（STB_WEAK，如 __td_js_method_count）在加载时解为 0，
  // 不拦 dlopen。清单缺失/损坏/哈希不符时本项直接失败（PKG-438），
  // 不再像旧 NDK sysroot 那样跳过；某 DT_NEEDED 库在清单与 APK 内
  // 都找不到时，该 .so 跳过并注明。
  {
    bool pass = true;
    std::string detail;
    std::string checked;
    std::string skipped_note;
    // 本 APK 内 .so 条目（按 basename 索引），供 DT_NEEDED 指向
    // 应用内库时解析。
    std::map<std::string, const ZipCentralEntry*> apk_sos;
    for (const auto& entry : cd.entries) {
      if (entry.name.size() >= 3 &&
          entry.name.compare(entry.name.size() - 3, 3, ".so") == 0) {
        std::string base = entry.name;
        size_t slash = base.rfind('/');
        if (slash != std::string::npos) base = base.substr(slash + 1);
        apk_sos[base] = &entry;
      }
    }
    // L-6: the shipped system library symbol list (shared with the
    // self-linker, §5.2 step 3) replaces the NDK sysroot. A
    // missing/unreadable/mismatched list is a hard failure, not a
    // skip: the list ships with tiecc, so its absence means a broken
    // installation.
    self_linker::SystemSymbolList sys_list;
    bool list_ok = false;
    std::string list_error;
    {
      Diagnostics dl;
      list_ok = LoadSystemSymbolList(&sys_list, dl);
      if (!list_ok && !dl.items().empty()) list_error = dl.items()[0].message;
    }
    // Per-library symbol sets from the shipped list (V-S10 checks
    // membership per DT_NEEDED library).
    auto sys_symbols_for = [&](const std::string& lib)
        -> const std::unordered_set<std::string>* {
      auto it = sys_list.by_library.find(lib);
      return it == sys_list.by_library.end() ? nullptr : &it->second;
    };
    if (list_ok) {
      for (const auto& entry : cd.entries) {
        if (entry.name.size() < 3 ||
            entry.name.compare(entry.name.size() - 3, 3, ".so") != 0)
          continue;
        std::vector<uint8_t> so_bytes;
        bool so_skip = false;
        if (!ZipEntryRawData(apk, entry, &so_bytes, &so_skip)) continue;
        if (elf_machine(so_bytes) != 183) continue;
        std::vector<std::string> undef =
            elf_undefined_strong_symbols(so_bytes);
        if (undef.empty()) {
          if (!checked.empty()) checked += "、";
          checked += entry.name + "（无强未定义符号）";
          continue;
        }
        std::unordered_set<std::string> defined =
            elf_defined_symbols(so_bytes);
        std::vector<std::string> needed =
            elf_needed_libraries(so_bytes);
        // 先确认全部 DT_NEEDED 库都能找到：任一库缺失时本 .so 的
        // 检查无定论（缺失库里的符号无法判定），跳过该 .so 而非
        // 误报失败。
        bool lib_missing = false;
        for (const std::string& lib : needed) {
          if (apk_sos.count(lib) != 0) continue;
          if (sys_symbols_for(lib) == nullptr) lib_missing = true;
        }
        if (lib_missing) {
          if (!skipped_note.empty()) skipped_note += "、";
          skipped_note += entry.name + "（DT_NEEDED 库未在系统库符号清单"
                                       "中找到，跳过）";
          continue;
        }
        std::vector<std::string> unresolved;
        for (const std::string& sym : undef) {
          if (defined.count(sym) != 0) continue;
          bool resolved = false;
          for (const std::string& lib : needed) {
            auto apk_it = apk_sos.find(lib);
            if (apk_it != apk_sos.end()) {
              std::vector<uint8_t> other_bytes;
              bool other_skip = false;
              if (ZipEntryRawData(apk, *apk_it->second, &other_bytes,
                                  &other_skip) &&
                  elf_defined_symbols(other_bytes).count(sym) != 0) {
                resolved = true;
                break;
              }
              continue;
            }
            const std::unordered_set<std::string>* lib_syms =
                sys_symbols_for(lib);
            if (lib_syms != nullptr && lib_syms->count(sym) != 0) {
              resolved = true;
              break;
            }
          }
          if (!resolved) unresolved.push_back(sym);
        }
        if (!unresolved.empty()) {
          pass = false;
          detail = ".so " + entry.name + " 有无法解析的强未定义符号：";
          for (size_t i = 0; i < unresolved.size() && i < 5; ++i) {
            if (i != 0) detail += "、";
            detail += unresolved[i];
          }
          if (unresolved.size() > 5)
            detail += " 等 " + std::to_string(unresolved.size()) + " 个";
          break;
        }
        if (!checked.empty()) checked += "、";
        checked += entry.name + "（" +
                   std::to_string(undef.size()) + " 个强未定义符号均可解析）";
      }
      if (pass) {
        detail = checked.empty()
                     ? "无 .so 需要检查"
                     : checked + (skipped_note.empty()
                                      ? ""
                                      : "；跳过：" + skipped_note);
      }
    }
    VerifyItem item;
    item.id = "V-S10";
    if (!list_ok) {
      // The shipped list itself could not be loaded: the check cannot
      // run, and this is a tiecc installation defect, not an APK one.
      item.passed = false;
      item.first_passed = false;
      item.skipped = false;
      item.detail = list_error;
      item.fail_detail = list_error;
      item.fail_code = "PKG-438";
    } else {
      item.passed = pass;
      item.first_passed = pass;
      item.skipped = false;
      item.detail = detail;
      item.fail_detail = detail;
      item.fail_code = "PKG-454";  // D-INT-58：新码，PKG-453 已被占用
    }
    result.items.push_back(std::move(item));
    if (!item.passed) result.ok = false;
  }

  // ---- V-S11: 启动器图标 (D-INT-129) ----
  // 清单无 icon → skip；框架图标（0x01 包头）→ skip（由系统解析）；
  // app 引用 → 查 arsc（须存在、含该 entry id、值指向的 res/ 文件
  // 须在包内），缺一即 FAIL；字符串 icon → FAIL（V-I-2 要求旧包失败）。
  // 失败码 PKG-455（PKG-441–454 全被占）。
  {
    bool pass = true;
    bool skip = false;
    std::string detail;
    if (manifest_icon.empty()) {
      skip = true;
      detail = "清单无 icon";
    } else if (!manifest_icon_is_ref) {
      pass = false;
      detail = "icon 是字符串（须为引用）: " + manifest_icon;
    } else if ((static_cast<uint32_t>(manifest_icon_id) >> 24) == 0x01) {
      skip = true;
      detail = "框架图标 " + manifest_icon;
    } else {
      const ZipCentralEntry* arsc_e = FindEntry(cd, "resources.arsc");
      if (arsc_e == nullptr) {
        pass = false;
        detail = "缺 resources.arsc（icon=" + manifest_icon + "）";
      } else {
        std::vector<uint8_t> arsc_bytes;
        bool arsc_skip = false;
        if (!ZipEntryRawData(apk, *arsc_e, &arsc_bytes, &arsc_skip)) {
          pass = false;
          detail = "resources.arsc 解压失败";
        } else {
          std::string arsc_pkg;
          std::vector<ArscEntry> entries;
          if (!ParseResourcesArsc(arsc_bytes, &arsc_pkg, &entries)) {
            pass = false;
            detail = "resources.arsc 解析失败";
          } else {
            bool found = false;
            for (const ArscEntry& e : entries) {
              if (e.id != static_cast<uint32_t>(manifest_icon_id) ||
                  e.file.empty())
                continue;
              if (FindEntry(cd, e.file) == nullptr) {
                pass = false;
                detail = "arsc 指向的文件不在包内: " + e.file;
                break;
              }
              found = true;
            }
            if (pass && !found) {
              pass = false;
              char buf[16];
              snprintf(buf, sizeof(buf), "0x%08x",
                       static_cast<uint32_t>(manifest_icon_id));
              detail = std::string("arsc 中无该 entry id: ") + buf;
            } else if (pass) {
              detail = "icon=" + manifest_icon + "，arsc 含该 entry 且文件在包内";
            }
          }
        }
      }
    }
    VerifyItem item;
    item.id = "V-S11";
    item.passed = pass;
    item.first_passed = pass;
    item.skipped = skip;
    item.detail = detail;
    item.fail_detail = detail;
    item.fail_code = "PKG-455";
    result.items.push_back(std::move(item));
    if (!pass) result.ok = false;
  }

  // Diagnostics: one error per failed item (first-error priority is
  // the caller's job; the item order here is V-S1..V-S11).
  result.ok = true;
  for (const auto& item : result.items) {
    if (!item.passed && !item.skipped) result.ok = false;
  }
  if (!result.ok) {
    for (const auto& item : result.items) {
      if (item.passed || item.skipped) continue;
      std::string code = item.fail_code;
      if (code.empty()) {
        // Legacy V-S1..V-S5 mapping (PKG-441..PKG-445).
        code = "PKG-44" + item.id.substr(3, 1);
      }
      ReportError(diags, code, item.id + " 自验失败: " + item.fail_detail);
    }
  }
  return result;
}

bool verify_apk_file(const std::string& path, Diagnostics& diags) {
  return verify_apk_file_result(path, diags).ok;
}

VerifyResult verify_apk_file_result(const std::string& path,
                                    Diagnostics& diags) {
  FILE* f = fopen(path.c_str(), "rb");
  if (f == nullptr) {
    ReportError(diags, "PKG-444", "APK 文件不存在或不可读: " + path);
    VerifyResult result;
    result.not_a_zip = true;
    result.zip_error = "APK 文件不存在或不可读";
    VerifyItem item;
    item.id = "V-S4";
    item.first_passed = false;
    item.detail = result.zip_error;
    item.fail_detail = result.zip_error;
    result.items.push_back(std::move(item));
    return result;
  }
  std::vector<uint8_t> bytes;
  uint8_t buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
    bytes.insert(bytes.end(), buf, buf + n);
  fclose(f);
  return verify_apk_bytes(bytes, diags);
}

}  // namespace tiedirect
