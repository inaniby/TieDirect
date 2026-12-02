// In-memory APK self-verification V-S1..V-S5 (design §6.5).
#include "packaging/apk_verify.h"

#include <cstdio>
#include <cstring>

#include "common/crypto.h"
#include "manifest/axml.h"
#include "packaging/diag_util.h"
#include "packaging/hash_util.h"
#include "packaging/signer.h"
#include "packaging/zip_writer.h"

namespace tiedirect {
namespace {
using namespace packaging_detail;

std::vector<uint8_t> Sha256Of(const std::vector<uint8_t>& data) {
  auto d = sha256(data.data(), data.size());
  return std::vector<uint8_t>(d.begin(), d.end());
}

bool ZipEntryRawData(const std::vector<uint8_t>& zip,
                     const ZipCentralEntry& e, std::vector<uint8_t>* out) {
  if (e.data_offset + e.compressed_size > zip.size()) return false;
  const uint8_t* p = zip.data() + e.data_offset;
  if (e.method == 0) {
    out->assign(p, p + e.compressed_size);
    return true;
  }
  if (e.method == 8) return inflate_stored_blocks(p, e.compressed_size, out);
  return false;
}

const ZipCentralEntry* FindEntry(const ZipCentralDirectory& cd,
                                 const std::string& name) {
  for (const auto& e : cd.entries)
    if (e.name == name) return &e;
  return nullptr;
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

}  // namespace

VerifyResult verify_apk_bytes(const std::vector<uint8_t>& apk,
                              Diagnostics& diags) {
  VerifyResult result;
  auto add = [&](const std::string& id, bool passed,
                 const std::string& detail) {
    result.items.push_back(VerifyItem{id, passed, detail});
    if (!passed) result.ok = false;
  };
  result.ok = true;

  // Shared: parse the central directory once.
  ZipCentralDirectory cd;
  Diagnostics local_diags;
  bool cd_ok = parse_zip_central(apk, &cd, local_diags);

  // ---- V-S1: v1 JAR signatures ----
  {
    bool pass = false;
    std::string detail;
    if (!cd_ok) {
      detail = "ZIP 中央目录解析失败";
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
      if (mf == nullptr || sf == nullptr || rsa == nullptr) {
        detail = "缺少 v1 签名文件（MANIFEST.MF/.SF/.RSA）";
      } else {
        std::vector<uint8_t> mf_bytes, sf_bytes, rsa_bytes;
        bool read_ok = ZipEntryRawData(apk, *mf, &mf_bytes) &&
                       ZipEntryRawData(apk, *sf, &sf_bytes) &&
                       ZipEntryRawData(apk, *rsa, &rsa_bytes);
        if (!read_ok) {
          detail = "v1 签名文件读取失败";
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
            if (sf_digest == nullptr || *sf_digest != expect_b64) {
              detail = ".SF 的 SHA-256-Digest-Manifest 与 MANIFEST.MF 不符";
            } else {
              // Every non-META-INF entry's digest must match the MF.
              bool all_match = true;
              std::string bad;
              for (const auto& e : cd.entries) {
                if (StartsWith(e.name, "META-INF/")) continue;
                std::vector<uint8_t> raw;
                if (!ZipEntryRawData(apk, e, &raw)) {
                  all_match = false;
                  bad = e.name;
                  break;
                }
                std::string want = to_base64(Sha256Of(raw));
                bool found = false;
                for (const auto& sec : sections) {
                  if (sec.first != e.name) continue;
                  const std::string* d =
                      FindAttr(sec.second, "SHA-256-Digest");
                  if (d != nullptr && *d == want) found = true;
                }
                if (!found) {
                  all_match = false;
                  bad = e.name;
                  break;
                }
              }
              if (!all_match) {
                detail = "MANIFEST.MF 摘要与条目不符: " + bad;
              } else {
                // PKCS#7: content == SF, messageDigest == SHA256(SF),
                // RSA signature verifies with the embedded cert.
                Pkcs7Parsed pkcs7;
                if (!parse_pkcs7_signed_data(rsa_bytes, &pkcs7)) {
                  detail = ".RSA 的 PKCS#7 解析失败";
                } else if (pkcs7.content != sf_bytes) {
                  detail = ".RSA 封装内容与 .SF 不符";
                } else if (pkcs7.message_digest != Sha256Of(sf_bytes)) {
                  detail = ".RSA 的 messageDigest 与 .SF 不符";
                } else {
                  packaging_detail::BigUint n, e;
                  if (!parse_cert_pubkey(pkcs7.cert_der, &n, &e)) {
                    detail = ".RSA 证书公钥解析失败";
                  } else {
                    std::vector<uint8_t> attrs_digest =
                        Sha256Of(pkcs7.auth_attrs_set);
                    if (!rsa_verify_pkcs1_sha256(n, e, attrs_digest,
                                                 pkcs7.signature)) {
                      detail = ".RSA 签名验证失败";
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
    add("V-S1", pass, pass ? "v1 JAR 签名验证通过" : detail);
  }

  // ---- V-S2: v2 block ----
  std::vector<uint8_t> v2_digest;
  {
    bool pass = false;
    std::string detail;
    size_t block_size = 0;
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> pairs;
    if (!find_apk_signing_block(apk, &block_size, &pairs)) {
      detail = "未找到 APK Signing Block";
    } else {
      const std::vector<uint8_t>* v2 = nullptr;
      for (const auto& p : pairs)
        if (p.first == 0x7109871a) v2 = &p.second;
      if (v2 == nullptr) {
        detail = "缺少 v2 签名块（0x7109871a）";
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
          detail = "v2 签名者结构解析失败";
        } else {
          std::vector<uint8_t> expect =
              apk_content_digest_sha256(apk, block_size);
          if (expect.empty()) {
            detail = "v2 内容摘要计算失败";
          } else if (signer.digest != expect) {
            detail = "v2 内容摘要不符";
          } else {
            packaging_detail::BigUint n, e;
            if (!parse_cert_pubkey(signer.cert_der, &n, &e)) {
              detail = "v2 证书公钥解析失败";
            } else if (!rsa_verify_pkcs1_sha256(
                           n, e, Sha256Of(signer.signed_data),
                           signer.signature)) {
              detail = "v2 签名验证失败";
            } else {
              pass = true;
              v2_digest = signer.digest;
            }
          }
        }
      }
    }
    add("V-S2", pass, pass ? "v2 签名验证通过" : detail);
  }

  // ---- V-S3: v3 block ----
  {
    bool pass = false;
    std::string detail;
    size_t block_size = 0;
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> pairs;
    if (!find_apk_signing_block(apk, &block_size, &pairs)) {
      detail = "未找到 APK Signing Block";
    } else {
      const std::vector<uint8_t>* v3 = nullptr;
      for (const auto& p : pairs)
        if (p.first == 0xf05368c0) v3 = &p.second;
      if (v3 == nullptr) {
        detail = "缺少 v3 签名块（0xf05368c0）";
      } else {
        SignerParsed signer;
        // Block value = Lp(sequence of signers) (D-INT-17); then one
        // Lp(signer) inside the sequence.
        LpReader vr{v3->data(), v3->size(), 0};
        const uint8_t* seq = nullptr;
        size_t seq_len = 0;
        const uint8_t* sdata = nullptr;
        size_t sdata_len = 0;
        bool seq_ok = vr.ReadLp(&seq, &seq_len);
        LpReader sr{seq, seq_len, 0};
        if (!seq_ok || !sr.ReadLp(&sdata, &sdata_len) ||
            !ParseSigner(sdata, sdata_len, true, &signer)) {
          detail = "v3 签名者结构解析失败";
        } else if (signer.min_sdk != 26 || signer.max_sdk != 0x7fffffff) {
          detail = "v3 min/max SDK 不符（须为 26 / 0x7fffffff）";
        } else if (!v2_digest.empty() && signer.digest != v2_digest) {
          detail = "v3 内容摘要与 v2 不符";
        } else {
          packaging_detail::BigUint n, e;
          if (!parse_cert_pubkey(signer.cert_der, &n, &e)) {
            detail = "v3 证书公钥解析失败";
          } else if (!rsa_verify_pkcs1_sha256(
                         n, e, Sha256Of(signer.signed_data),
                         signer.signature)) {
            detail = "v3 签名验证失败";
          } else {
            pass = true;
          }
        }
      }
    }
    add("V-S3", pass, pass ? "v3 签名验证通过" : detail);
  }

  // ---- V-S4: ZIP structure + .so alignment ----
  {
    bool pass = false;
    std::string detail;
    if (!cd_ok) {
      detail = "ZIP 中央目录解析失败";
    } else {
      bool ok = true;
      for (size_t i = 0; i < cd.entries.size() && ok; ++i) {
        for (size_t j = i + 1; j < cd.entries.size(); ++j) {
          if (cd.entries[i].name == cd.entries[j].name) {
            detail = "ZIP 条目重名: " + cd.entries[i].name;
            ok = false;
            break;
          }
        }
      }
      for (const auto& e : cd.entries) {
        if (!ok) break;
        if (e.method != 0 && e.method != 8) {
          detail = "ZIP 条目压缩方法不支持: " + e.name;
          ok = false;
          break;
        }
        std::vector<uint8_t> raw;
        if (!ZipEntryRawData(apk, e, &raw)) {
          detail = "ZIP 条目解包失败: " + e.name;
          ok = false;
          break;
        }
        if (Crc32Ieee(raw) != e.crc32) {
          detail = "ZIP 条目 CRC 不符: " + e.name;
          ok = false;
          break;
        }
        if (StartsWith(e.name, "lib/") && EndsWith(e.name, ".so")) {
          if (e.method != 0) {
            detail = ".so 条目须为 STORED: " + e.name;
            ok = false;
            break;
          }
          if (e.data_offset % 4096 != 0) {
            detail = ".so 未按 4096 页对齐: " + e.name;
            ok = false;
            break;
          }
        }
      }
      if (ok) pass = true;
    }
    add("V-S4", pass, pass ? "ZIP 结构与 .so 对齐通过" : detail);
  }

  // ---- V-S5: Manifest 语义 ----
  {
    bool pass = false;
    std::string detail;
    if (!cd_ok) {
      detail = "ZIP 中央目录解析失败";
    } else {
      const ZipCentralEntry* mf = FindEntry(cd, "AndroidManifest.xml");
      if (mf == nullptr) {
        detail = "缺少 AndroidManifest.xml";
      } else {
        std::vector<uint8_t> axml_bytes;
        if (!ZipEntryRawData(apk, *mf, &axml_bytes)) {
          detail = "AndroidManifest.xml 读取失败";
        } else {
          AxmlElement root;
          Diagnostics axml_diags;
          if (!read_axml(axml_bytes, &root, axml_diags)) {
            detail = "AndroidManifest.xml 解析失败";
          } else if (root.name != "manifest") {
            detail = "AndroidManifest.xml 根节点不是 manifest";
          } else {
            std::string package = root.attr_value("", "package");
            if (package.empty()) {
              detail = "manifest 缺少 package 属性";
            } else {
              // Find the main activity + lib_name meta-data. The main
              // activity is android.app.NativeActivity when the APK
              // has no DEX, and the compiler-generated carrier
              // subclass <package>.TieDirectActivity when it does
              // (W5, P2-3); both shapes carry the MAIN/LAUNCHER
              // intent-filter and the lib_name meta-data. Any other
              // activity name is not the main activity.
              const AxmlElement* app = nullptr;
              for (const auto& c : root.children)
                if (c.name == "application") app = &c;
              std::string lib_name;
              bool has_main = false;
              if (app != nullptr) {
                for (const auto& act : app->children) {
                  if (act.name != "activity") continue;
                  std::string act_name = act.attr_value(
                      kAndroidNamespace, "name");
                  if (act_name != "android.app.NativeActivity" &&
                      act_name != package + ".TieDirectActivity")
                    continue;
                  for (const auto& child : act.children) {
                    if (child.name == "intent-filter") {
                      bool main_action = false, launcher = false;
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
                      if (main_action && launcher) has_main = true;
                    }
                    if (child.name == "meta-data" &&
                        child.attr_value(kAndroidNamespace, "name") ==
                            "android.app.lib_name")
                      lib_name = child.attr_value(kAndroidNamespace,
                                                  "value");
                  }
                }
              }
              if (app == nullptr) {
                detail = "manifest 缺少 application 节点";
              } else if (!has_main) {
                detail = "缺少 MAIN/LAUNCHER 的主 Activity";
              } else if (lib_name.empty()) {
                detail = "主 Activity 缺少 android.app.lib_name";
              } else {
                std::string so_path = "lib/arm64-v8a/lib" + lib_name + ".so";
                if (FindEntry(cd, so_path) == nullptr) {
                  detail = "lib_name 指向的 .so 不在 APK 内: " + so_path;
                } else {
                  pass = true;
                }
              }
            }
          }
        }
      }
    }
    add("V-S5", pass, pass ? "Manifest 语义通过" : detail);
  }

  result.ok = true;
  for (const auto& item : result.items) {
    if (!item.passed) result.ok = false;
  }
  if (!result.ok) {
    for (const auto& item : result.items) {
      if (!item.passed) {
        std::string code = "PKG-44" + item.id.substr(3, 1);
        ReportError(diags, code, item.id + " 自验失败: " + item.detail);
      }
    }
  }
  return result;
}

bool verify_apk_file(const std::string& path, Diagnostics& diags) {
  FILE* f = fopen(path.c_str(), "rb");
  if (f == nullptr) {
    ReportError(diags, "PKG-444", "APK 文件不存在或不可读: " + path);
    return false;
  }
  std::vector<uint8_t> bytes;
  uint8_t buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
    bytes.insert(bytes.end(), buf, buf + n);
  fclose(f);
  return verify_apk_bytes(bytes, diags).ok;
}

}  // namespace tiedirect
