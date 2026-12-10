// Self-written RSA / X.509 / PKCS#7 / keystore (design §6.5).
#include "packaging/signer.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <ctime>

#include "common/crypto.h"
#include "packaging/diag_util.h"
#include "packaging/zip_writer.h"

namespace tiedirect {
namespace {
using namespace packaging_detail;
using Big = BigUint;

// ---------- DER writing ----------
void PutLen(std::vector<uint8_t>* out, size_t len) {
  if (len < 128) {
    out->push_back(static_cast<uint8_t>(len));
  } else {
    std::vector<uint8_t> tmp;
    size_t v = len;
    while (v) {
      tmp.push_back(static_cast<uint8_t>(v & 0xFF));
      v >>= 8;
    }
    out->push_back(static_cast<uint8_t>(0x80 | tmp.size()));
    for (size_t i = tmp.size(); i-- > 0;) out->push_back(tmp[i]);
  }
}
void PutTlv(std::vector<uint8_t>* out, uint8_t tag,
            const std::vector<uint8_t>& content) {
  out->push_back(tag);
  PutLen(out, content.size());
  out->insert(out->end(), content.begin(), content.end());
}
void PutTlv(std::vector<uint8_t>* out, uint8_t tag, const uint8_t* data,
            size_t len) {
  out->push_back(tag);
  PutLen(out, len);
  out->insert(out->end(), data, data + len);
}
std::vector<uint8_t> Seq(std::vector<uint8_t> content) {
  std::vector<uint8_t> out;
  PutTlv(&out, 0x30, content);
  return out;
}
std::vector<uint8_t> Set(std::vector<uint8_t> content) {
  std::vector<uint8_t> out;
  PutTlv(&out, 0x31, content);
  return out;
}
// INTEGER from big-endian bytes (adds a 0x00 prefix when the high bit
// is set, per DER).
std::vector<uint8_t> DerInteger(const std::vector<uint8_t>& bytes) {
  std::vector<uint8_t> content = bytes;
  while (content.size() > 1 && content[0] == 0) content.erase(content.begin());
  if (content.empty()) content.push_back(0);
  if (content[0] & 0x80) content.insert(content.begin(), 0);
  std::vector<uint8_t> out;
  PutTlv(&out, 0x02, content);
  return out;
}
std::vector<uint8_t> DerInteger(uint64_t v) {
  std::vector<uint8_t> b;
  if (v == 0) b.push_back(0);
  while (v) {
    b.insert(b.begin(), static_cast<uint8_t>(v & 0xFF));
    v >>= 8;
  }
  return DerInteger(b);
}
std::vector<uint8_t> DerOid(std::initializer_list<uint32_t> arcs) {
  std::vector<uint8_t> content;
  auto it = arcs.begin();
  uint32_t first = *it++;
  uint32_t second = *it++;
  auto put_base128 = [&](uint32_t v) {
    std::vector<uint8_t> tmp;
    if (v == 0) tmp.push_back(0);
    while (v) {
      tmp.push_back(static_cast<uint8_t>(v & 0x7F));
      v >>= 7;
    }
    for (size_t i = tmp.size(); i-- > 0;) {
      uint8_t byte = tmp[i];
      if (i != 0) byte |= 0x80;
      content.push_back(byte);
    }
  };
  put_base128(first * 40 + second);
  for (; it != arcs.end(); ++it) put_base128(*it);
  std::vector<uint8_t> out;
  PutTlv(&out, 0x06, content);
  return out;
}
std::vector<uint8_t> DerNull() { return {0x05, 0x00}; }
std::vector<uint8_t> DerOctetString(const std::vector<uint8_t>& data) {
  std::vector<uint8_t> out;
  PutTlv(&out, 0x04, data);
  return out;
}
std::vector<uint8_t> DerUtf8(const std::string& s) {
  std::vector<uint8_t> out;
  PutTlv(&out, 0x0C, reinterpret_cast<const uint8_t*>(s.data()), s.size());
  return out;
}
std::vector<uint8_t> DerPrintable(const std::string& s) {
  std::vector<uint8_t> out;
  PutTlv(&out, 0x13, reinterpret_cast<const uint8_t*>(s.data()), s.size());
  return out;
}
std::vector<uint8_t> DerBitString(const std::vector<uint8_t>& data) {
  std::vector<uint8_t> content;
  content.push_back(0);  // unused bits
  content.insert(content.end(), data.begin(), data.end());
  std::vector<uint8_t> out;
  PutTlv(&out, 0x03, content);
  return out;
}
std::vector<uint8_t> DerTime(bool generalized, const std::string& text) {
  std::vector<uint8_t> out;
  PutTlv(&out, generalized ? 0x18 : 0x17,
         reinterpret_cast<const uint8_t*>(text.data()), text.size());
  return out;
}
void Append(std::vector<uint8_t>* out, const std::vector<uint8_t>& in) {
  out->insert(out->end(), in.begin(), in.end());
}
std::vector<uint8_t> Concat(std::vector<uint8_t> a,
                            const std::vector<uint8_t>& b) {
  Append(&a, b);
  return a;
}

std::vector<uint8_t> AlgIdSha256Rsa() {
  // sha256WithRSAEncryption 1.2.840.113549.1.1.11 + NULL
  return Seq(Concat(DerOid({1, 2, 840, 113549, 1, 1, 11}), DerNull()));
}
std::vector<uint8_t> AlgIdRsaEncryption() {
  return Seq(Concat(DerOid({1, 2, 840, 113549, 1, 1, 1}), DerNull()));
}
std::vector<uint8_t> AlgIdSha256() {
  return Seq(Concat(DerOid({2, 16, 840, 1, 101, 3, 4, 2, 1}), DerNull()));
}

// SubjectPublicKeyInfo (DER) for an RSA key: SEQUENCE { algId, BIT STRING
// RSAPublicKey }. This is what the v2/v3 signer "public key" field must
// carry (spec); the X.509 certificate itself must NOT be used there
// (D-INT-17: the v1 signer previously wrote cert_der as the public key,
// which Android rejects when it parses the field as SubjectPublicKeyInfo).
std::vector<uint8_t> BuildSpkiDer(const packaging_detail::BigUint& n,
                                  const packaging_detail::BigUint& e) {
  // RSAPublicKey ::= SEQUENCE { n, e }.
  std::vector<uint8_t> rsa_pub =
      Seq(Concat(DerInteger(n.ToBytes()), DerInteger(e.ToBytes())));
  return Seq(Concat(AlgIdRsaEncryption(), DerBitString(rsa_pub)));
}

// DN "CN=X, O=Y" -> Name (SEQUENCE OF SET OF SEQUENCE { OID, value }).
bool BuildName(const std::string& dn, std::vector<uint8_t>* out,
               Diagnostics& diags) {
  std::vector<uint8_t> content;
  size_t pos = 0;
  auto trim = [](const std::string& s) {
    size_t b = s.find_first_not_of(" \t");
    if (b == std::string::npos) return std::string();
    size_t e = s.find_last_not_of(" \t");
    return s.substr(b, e - b + 1);
  };
  while (pos < dn.size()) {
    size_t comma = dn.find(',', pos);
    std::string part = trim(dn.substr(
        pos, comma == std::string::npos ? std::string::npos : comma - pos));
    size_t eq = part.find('=');
    if (eq == std::string::npos) {
      packaging_detail::ReportError(diags, "PKG-423",
                                    "DN 格式非法（须为 K=V, K=V）: " + dn);
      return false;
    }
    std::string key = trim(part.substr(0, eq));
    std::string value = trim(part.substr(eq + 1));
    std::vector<uint8_t> oid;
    std::vector<uint8_t> val;
    if (key == "CN") {
      oid = DerOid({2, 5, 4, 3});
      val = DerUtf8(value);
    } else if (key == "O") {
      oid = DerOid({2, 5, 4, 10});
      val = DerUtf8(value);
    } else if (key == "OU") {
      oid = DerOid({2, 5, 4, 11});
      val = DerUtf8(value);
    } else if (key == "C") {
      oid = DerOid({2, 5, 4, 6});
      val = DerPrintable(value);
    } else if (key == "L") {
      oid = DerOid({2, 5, 4, 7});
      val = DerUtf8(value);
    } else if (key == "ST") {
      oid = DerOid({2, 5, 4, 8});
      val = DerUtf8(value);
    } else {
      packaging_detail::ReportError(diags, "PKG-423",
                                    "DN 属性不支持: " + key);
      return false;
    }
    Append(&content, Set(Seq(Concat(oid, val))));
    if (comma == std::string::npos) break;
    pos = comma + 1;
  }
  *out = Seq(content);
  return true;
}

std::string FormatTime(std::time_t t, bool* generalized) {
  std::tm tmv{};
  gmtime_r(&t, &tmv);
  int year = tmv.tm_year + 1900;
  *generalized = year >= 2050;
  char buf[32];
  if (*generalized) {
    snprintf(buf, sizeof(buf), "%04d%02d%02d%02d%02d%02dZ", year,
             tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min,
             tmv.tm_sec);
  } else {
    snprintf(buf, sizeof(buf), "%02d%02d%02d%02d%02d%02dZ", year % 100,
             tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min,
             tmv.tm_sec);
  }
  return buf;
}

std::vector<uint8_t> Sha256Bytes(const uint8_t* data, size_t len) {
  auto digest = sha256(data, len);
  return std::vector<uint8_t>(digest.begin(), digest.end());
}

// DigestInfo for SHA-256 (PKCS#1 v1.5).
std::vector<uint8_t> DigestInfoSha256(
    const std::vector<uint8_t>& digest) {
  std::vector<uint8_t> alg = AlgIdSha256();
  Append(&alg, DerOctetString(digest));
  return Seq(alg);
}

// ---------- DER reading ----------
struct DerReader {
  const uint8_t* p;
  size_t len;
  size_t pos = 0;
  bool ReadByte(uint8_t* v) {
    if (pos >= len) return false;
    *v = p[pos++];
    return true;
  }
  bool ReadLen(size_t* out) {
    uint8_t b = 0;
    if (!ReadByte(&b)) return false;
    if ((b & 0x80) == 0) {
      *out = b;
      return true;
    }
    int n = b & 0x7F;
    if (n == 0 || n > 4 || pos + n > len) return false;
    size_t v = 0;
    for (int i = 0; i < n; ++i) v = (v << 8) | p[pos++];
    *out = v;
    return true;
  }
  // Read one TLV; `content` points into the buffer.
  bool ReadTlv(uint8_t* tag, const uint8_t** content, size_t* content_len) {
    size_t start = pos;
    if (!ReadByte(tag)) return false;
    // Multi-byte tags are not used in our structures.
    if ((*tag & 0x1F) == 0x1F) return false;
    size_t n = 0;
    if (!ReadLen(&n)) return false;
    if (pos + n > len) return false;
    *content = p + pos;
    *content_len = n;
    pos += n;
    (void)start;
    return true;
  }
  // Read a TLV and return its full encoding (tag+len+content).
  bool ReadRawTlv(std::vector<uint8_t>* raw) {
    size_t start = pos;
    uint8_t tag = 0;
    const uint8_t* c = nullptr;
    size_t n = 0;
    if (!ReadTlv(&tag, &c, &n)) return false;
    raw->assign(p + start, p + pos);
    return true;
  }
};

bool DerExpectSeq(DerReader* r, const uint8_t** content, size_t* len) {
  uint8_t tag = 0;
  if (!r->ReadTlv(&tag, content, len)) return false;
  return tag == 0x30;
}
// TBSCertificate 的 version 是 [0] EXPLICIT INTEGER：v3 证书
// （openssl/keytool 产物）有，tiecc 自签的 v1 证书没有。读序列号前
// 有则跳过、无则原样读；否则 v3 证书的公钥解析必败（W8 修，见
// D-INT-32：CLI 夹具用 openssl 证书时 V-S1/V-S2/V-S3 全败于此）。
bool SkipTbsVersion(DerReader* r) {
  size_t saved = r->pos;
  uint8_t tag = 0;
  const uint8_t* c = nullptr;
  size_t len = 0;
  if (!r->ReadTlv(&tag, &c, &len)) return false;
  if (tag == 0xA0) return true;
  r->pos = saved;
  return true;
}

bool DerExpectInt(DerReader* r, Big* out) {
  uint8_t tag = 0;
  const uint8_t* c = nullptr;
  size_t n = 0;
  if (!r->ReadTlv(&tag, &c, &n)) return false;
  if (tag != 0x02) return false;
  *out = Big::FromBytes(c, n);
  return true;
}

// ---------- random bytes ----------
bool RandomBytes(size_t n, std::vector<uint8_t>* out) {
  out->assign(n, 0);
  int fd = open("/dev/urandom", O_RDONLY);
  if (fd < 0) return false;
  size_t got = 0;
  while (got < n) {
    ssize_t r = read(fd, out->data() + got, n - got);
    if (r <= 0) break;
    got += static_cast<size_t>(r);
  }
  close(fd);
  return got == n;
}

void Put64Le(std::vector<uint8_t>* out, uint64_t v) {
  for (int i = 0; i < 8; ++i)
    out->push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}
void Put32Le(std::vector<uint8_t>* out, uint32_t v) {
  out->push_back(static_cast<uint8_t>(v & 0xFF));
  out->push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
  out->push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
  out->push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}
uint32_t Rd32Le(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

}  // namespace

std::vector<uint8_t> rsa_sign_pkcs1_sha256(
    const RsaKeyPair& key, const std::vector<uint8_t>& sha256_digest) {
  std::vector<uint8_t> digest_info = DigestInfoSha256(sha256_digest);
  size_t k = (key.n.BitLength() + 7) / 8;
  std::vector<uint8_t> em(k, 0);
  em[0] = 0x00;
  em[1] = 0x01;
  size_t ps_len = k - digest_info.size() - 3;
  for (size_t i = 0; i < ps_len; ++i) em[2 + i] = 0xFF;
  em[2 + ps_len] = 0x00;
  std::copy(digest_info.begin(), digest_info.end(),
            em.begin() + 3 + ps_len);
  Big m = Big::FromBytes(em.data(), em.size());
  Big s = m.ModPow(key.d, key.n);
  return s.ToBytesFixed(k);
}

bool rsa_verify_pkcs1_sha256(const BigUint& n, const BigUint& e,
                             const std::vector<uint8_t>& sha256_digest,
                             const std::vector<uint8_t>& signature) {
  size_t k = (n.BitLength() + 7) / 8;
  if (signature.size() != k) return false;
  Big s = Big::FromBytes(signature.data(), signature.size());
  if (s.Compare(n) >= 0) return false;
  Big m = s.ModPow(e, n);
  std::vector<uint8_t> em = m.ToBytesFixed(k);
  std::vector<uint8_t> digest_info = DigestInfoSha256(sha256_digest);
  if (k < digest_info.size() + 11) return false;
  if (em[0] != 0x00 || em[1] != 0x01) return false;
  size_t i = 2;
  while (i < em.size() && em[i] == 0xFF) ++i;
  if (i < 10 || i >= em.size() || em[i] != 0x00) return false;
  ++i;
  if (em.size() - i != digest_info.size()) return false;
  for (size_t j = 0; j < digest_info.size(); ++j)
    if (em[i + j] != digest_info[j]) return false;
  return true;
}

bool generate_rsa_key(int bits, const std::string& alias,
                      const std::string& dn, RsaKeyPair* out,
                      Diagnostics& diags) {
  if (bits < 1024 || bits % 2 != 0) {
    packaging_detail::ReportError(diags, "PKG-422",
                                  "RSA 密钥长度须 >= 1024 且为偶数");
    return false;
  }
  int half = bits / 2;
  Big p = GeneratePrime(half);
  Big q;
  do {
    q = GeneratePrime(half);
  } while (q == p);
  Big n = p.Mul(q);
  Big e(65537);
  Big pm1 = p.Sub(Big(1));
  Big qm1 = q.Sub(Big(1));
  // lambda = lcm(p-1, q-1) = (p-1)(q-1)/gcd(p-1, q-1).
  Big gcd_a = pm1, gcd_b = qm1;
  while (!gcd_b.IsZero()) {
    Big r = gcd_a.Mod(gcd_b);
    gcd_a = gcd_b;
    gcd_b = r;
  }
  Big lambda = pm1.Mul(qm1);
  {
    Big qq, rr;
    lambda.DivMod(gcd_a, &qq, &rr);
    lambda = qq;
  }
  Big d;
  if (!Big::ModInverse(e, lambda, &d)) {
    packaging_detail::ReportError(diags, "PKG-422",
                                  "RSA 密钥生成失败（求逆元失败）");
    return false;
  }
  out->n = n;
  out->e = e;
  out->d = d;
  out->p = p;
  out->q = q;
  out->alias = alias;
  out->dn = dn;
  out->bits = bits;
  // Self-signed X.509 v1 certificate.
  std::vector<uint8_t> name;
  if (!BuildName(dn, &name, diags)) return false;
  std::vector<uint8_t> serial_bytes;
  if (!RandomBytes(8, &serial_bytes)) {
    packaging_detail::ReportError(diags, "PKG-422", "随机数读取失败");
    return false;
  }
  serial_bytes[0] &= 0x7F;  // keep the serial positive
  if (serial_bytes[0] == 0) serial_bytes[0] = 1;
  std::time_t now = std::time(nullptr);
  bool gen_before = false, gen_after = false;
  std::string not_before = FormatTime(now, &gen_before);
  std::string not_after =
      FormatTime(now + 30L * 365 * 24 * 3600, &gen_after);
  std::vector<uint8_t> validity =
      Seq(Concat(DerTime(gen_before, not_before),
                 DerTime(gen_after, not_after)));
  std::vector<uint8_t> spki = BuildSpkiDer(n, e);
  std::vector<uint8_t> tbs;
  Append(&tbs, DerInteger(serial_bytes));
  Append(&tbs, AlgIdSha256Rsa());
  Append(&tbs, name);  // issuer
  Append(&tbs, validity);
  Append(&tbs, name);  // subject
  Append(&tbs, spki);
  std::vector<uint8_t> tbs_seq = Seq(tbs);
  std::vector<uint8_t> tbs_digest = Sha256Bytes(tbs_seq.data(), tbs_seq.size());
  std::vector<uint8_t> sig = rsa_sign_pkcs1_sha256(*out, tbs_digest);
  std::vector<uint8_t> cert;
  Append(&cert, tbs_seq);
  Append(&cert, AlgIdSha256Rsa());
  Append(&cert, DerBitString(sig));
  out->cert_der = Seq(cert);
  return true;
}

std::vector<uint8_t> build_pkcs7_signed_data(
    const std::vector<uint8_t>& content, const RsaKeyPair& key,
    Diagnostics& diags) {
  // Issuer + serial from the certificate.
  std::vector<uint8_t> issuer_der;
  Big serial;
  {
    DerReader r{key.cert_der.data(), key.cert_der.size(), 0};
    const uint8_t* cert_body = nullptr;
    size_t cert_len = 0;
    if (!DerExpectSeq(&r, &cert_body, &cert_len)) {
      packaging_detail::ReportError(diags, "PKG-441", "证书解析失败");
      return {};
    }
    DerReader tbs{cert_body, cert_len, 0};
    const uint8_t* tbs_body = nullptr;
    size_t tbs_len = 0;
    if (!DerExpectSeq(&tbs, &tbs_body, &tbs_len)) {
      packaging_detail::ReportError(diags, "PKG-441", "证书解析失败");
      return {};
    }
    DerReader fields{tbs_body, tbs_len, 0};
    if (!SkipTbsVersion(&fields)) {
      packaging_detail::ReportError(diags, "PKG-441", "证书解析失败");
      return {};
    }
    if (!DerExpectInt(&fields, &serial)) {
      packaging_detail::ReportError(diags, "PKG-441", "证书序列号解析失败");
      return {};
    }
    // Next: signature algorithm (skip), then issuer (raw TLV).
    uint8_t tag = 0;
    const uint8_t* c = nullptr;
    size_t n = 0;
    if (!fields.ReadTlv(&tag, &c, &n)) {
      packaging_detail::ReportError(diags, "PKG-441", "证书解析失败");
      return {};
    }
    if (!fields.ReadRawTlv(&issuer_der)) {
      packaging_detail::ReportError(diags, "PKG-441", "证书解析失败");
      return {};
    }
  }
  std::vector<uint8_t> content_digest = Sha256Bytes(content.data(), content.size());
  // Authenticated attributes (SET OF, DER order: contentType,
  // messageDigest, signingTime — sorted by DER encoding; the OIDs sort
  // as 1.2.840.113549.1.9.3 < 1.2.840.113549.1.9.4 < 1.2.840.113549.1.9.5
  // by their encoded bytes, which is also the order written here).
  auto attr = [](std::initializer_list<uint32_t> oid,
                 std::vector<uint8_t> value_set_content) {
    std::vector<uint8_t> a;
    Append(&a, DerOid(oid));
    Append(&a, Set(value_set_content));
    return Seq(a);
  };
  std::vector<uint8_t> attrs_content;
  Append(&attrs_content,
         attr({1, 2, 840, 113549, 1, 9, 3},
              DerOid({1, 2, 840, 113549, 1, 7, 1})));
  Append(&attrs_content,
         attr({1, 2, 840, 113549, 1, 9, 4},
              DerOctetString(content_digest)));
  Append(&attrs_content,
         attr({1, 2, 840, 113549, 1, 9, 5},
              DerTime(false, "800101000000Z")));
  std::vector<uint8_t> attrs_set = Set(attrs_content);
  // Signature over the SET encoding (tag 0x31) of the attributes.
  std::vector<uint8_t> attrs_digest = Sha256Bytes(attrs_set.data(), attrs_set.size());
  std::vector<uint8_t> sig = rsa_sign_pkcs1_sha256(key, attrs_digest);
  // [0] IMPLICIT SET OF for the attributes in SignerInfo.
  std::vector<uint8_t> attrs_implicit;
  attrs_implicit.push_back(0xA0);
  PutLen(&attrs_implicit, attrs_content.size());
  attrs_implicit.insert(attrs_implicit.end(), attrs_content.begin(),
                        attrs_content.end());
  std::vector<uint8_t> issuer_and_serial =
      Seq(Concat(issuer_der, DerInteger(serial.ToBytes())));
  std::vector<uint8_t> signer_info;
  Append(&signer_info, DerInteger(1));
  Append(&signer_info, issuer_and_serial);
  Append(&signer_info, AlgIdSha256());
  Append(&signer_info, attrs_implicit);
  Append(&signer_info, AlgIdRsaEncryption());
  Append(&signer_info, DerOctetString(sig));
  signer_info = Seq(signer_info);
  // ContentInfo { data, [0] EXPLICIT OCTET STRING content }.
  std::vector<uint8_t> content_info;
  Append(&content_info, DerOid({1, 2, 840, 113549, 1, 7, 1}));
  {
    std::vector<uint8_t> explicit_content;
    explicit_content.push_back(0xA0);
    std::vector<uint8_t> octet = DerOctetString(content);
    PutLen(&explicit_content, octet.size());
    Append(&explicit_content, octet);
    Append(&content_info, explicit_content);
  }
  content_info = Seq(content_info);
  // Certificates [0] IMPLICIT SET OF.
  std::vector<uint8_t> certs;
  certs.push_back(0xA0);
  PutLen(&certs, key.cert_der.size());
  Append(&certs, key.cert_der);
  std::vector<uint8_t> signed_data;
  Append(&signed_data, DerInteger(1));
  Append(&signed_data, Set(AlgIdSha256()));
  Append(&signed_data, content_info);
  Append(&signed_data, certs);
  Append(&signed_data, Set(signer_info));
  signed_data = Seq(signed_data);
  std::vector<uint8_t> outer;
  Append(&outer, DerOid({1, 2, 840, 113549, 1, 7, 2}));
  {
    std::vector<uint8_t> explicit_sd;
    explicit_sd.push_back(0xA0);
    PutLen(&explicit_sd, signed_data.size());
    Append(&explicit_sd, signed_data);
    Append(&outer, explicit_sd);
  }
  return Seq(outer);
}

bool parse_pkcs7_signed_data(const std::vector<uint8_t>& der,
                             Pkcs7Parsed* out) {
  out->ok = false;
  DerReader r{der.data(), der.size(), 0};
  const uint8_t* outer_body = nullptr;
  size_t outer_len = 0;
  if (!DerExpectSeq(&r, &outer_body, &outer_len)) return false;
  DerReader outer{outer_body, outer_len, 0};
  // contentType OID (signedData) — read and ignore the value.
  uint8_t tag = 0;
  const uint8_t* c = nullptr;
  size_t n = 0;
  if (!outer.ReadTlv(&tag, &c, &n) || tag != 0x06) return false;
  // [0] EXPLICIT SignedData.
  if (!outer.ReadTlv(&tag, &c, &n) || tag != 0xA0) return false;
  DerReader sd{c, n, 0};
  const uint8_t* sd_body = nullptr;
  size_t sd_len = 0;
  if (!DerExpectSeq(&sd, &sd_body, &sd_len)) return false;
  DerReader f{sd_body, sd_len, 0};
  Big version;
  if (!DerExpectInt(&f, &version)) return false;
  // digestAlgorithms SET — skip.
  if (!f.ReadTlv(&tag, &c, &n) || tag != 0x31) return false;
  // contentInfo SEQUENCE.
  if (!f.ReadTlv(&tag, &c, &n) || tag != 0x30) return false;
  {
    DerReader ci{c, n, 0};
    if (!ci.ReadTlv(&tag, &c, &n) || tag != 0x06) return false;
    if (!ci.ReadTlv(&tag, &c, &n) || tag != 0xA0) return false;
    DerReader inner{c, n, 0};
    if (!inner.ReadTlv(&tag, &c, &n) || tag != 0x04) return false;
    out->content.assign(c, c + n);
  }
  // certificates [0] — first certificate.
  if (!f.ReadTlv(&tag, &c, &n) || tag != 0xA0) return false;
  {
    DerReader certs{c, n, 0};
    if (!certs.ReadRawTlv(&out->cert_der)) return false;
  }
  // signerInfos SET — first SignerInfo.
  if (!f.ReadTlv(&tag, &c, &n) || tag != 0x31) return false;
  DerReader signers{c, n, 0};
  const uint8_t* si_body = nullptr;
  size_t si_len = 0;
  if (!DerExpectSeq(&signers, &si_body, &si_len)) return false;
  DerReader si{si_body, si_len, 0};
  if (!DerExpectInt(&si, &version)) return false;  // version
  // issuerAndSerialNumber — skip.
  if (!si.ReadTlv(&tag, &c, &n) || tag != 0x30) return false;
  // digestAlgorithm — skip.
  if (!si.ReadTlv(&tag, &c, &n) || tag != 0x30) return false;
  // authenticatedAttributes [0].
  if (!si.ReadTlv(&tag, &c, &n) || tag != 0xA0) return false;
  {
    // Re-encode as SET for signature verification.
    out->auth_attrs_set.push_back(0x31);
    PutLen(&out->auth_attrs_set, n);
    out->auth_attrs_set.insert(out->auth_attrs_set.end(), c, c + n);
    // Find messageDigest (OID 1.2.840.113549.1.9.4) inside.
    DerReader attrs{c, n, 0};
    while (attrs.pos < attrs.len) {
      const uint8_t* ab = nullptr;
      size_t al = 0;
      if (!DerExpectSeq(&attrs, &ab, &al)) return false;
      DerReader attr{ab, al, 0};
      if (!attr.ReadTlv(&tag, &c, &n) || tag != 0x06) return false;
      // OID bytes for 1.2.840.113549.1.9.4: 2A 86 48 86 F7 0D 01 09 04.
      static const uint8_t kMsgDigestOid[] = {0x2A, 0x86, 0x48, 0x86,
                                              0xF7, 0x0D, 0x01, 0x09, 0x04};
      if (n == sizeof(kMsgDigestOid) &&
          memcmp(c, kMsgDigestOid, n) == 0) {
        if (!attr.ReadTlv(&tag, &c, &n) || tag != 0x31) return false;
        DerReader values{c, n, 0};
        if (!values.ReadTlv(&tag, &c, &n) || tag != 0x04) return false;
        out->message_digest.assign(c, c + n);
      }
    }
  }
  // signatureAlgorithm — skip.
  if (!si.ReadTlv(&tag, &c, &n) || tag != 0x30) return false;
  // signature OCTET STRING.
  if (!si.ReadTlv(&tag, &c, &n) || tag != 0x04) return false;
  out->signature.assign(c, c + n);
  out->ok = !out->message_digest.empty() && !out->signature.empty() &&
            !out->cert_der.empty();
  return out->ok;
}

bool parse_cert_pubkey(const std::vector<uint8_t>& cert_der, Big* n, Big* e) {
  DerReader r{cert_der.data(), cert_der.size(), 0};
  const uint8_t* cert_body = nullptr;
  size_t cert_len = 0;
  if (!DerExpectSeq(&r, &cert_body, &cert_len)) return false;
  DerReader tbs{cert_body, cert_len, 0};
  const uint8_t* tbs_body = nullptr;
  size_t tbs_len = 0;
  if (!DerExpectSeq(&tbs, &tbs_body, &tbs_len)) return false;
  DerReader f{tbs_body, tbs_len, 0};
  Big serial;
  if (!SkipTbsVersion(&f)) return false;
  if (!DerExpectInt(&f, &serial)) return false;
  uint8_t tag = 0;
  const uint8_t* c = nullptr;
  size_t len = 0;
  if (!f.ReadTlv(&tag, &c, &len)) return false;  // signature alg
  if (!f.ReadTlv(&tag, &c, &len)) return false;  // issuer
  if (!f.ReadTlv(&tag, &c, &len)) return false;  // validity
  if (!f.ReadTlv(&tag, &c, &len)) return false;  // subject
  // subjectPublicKeyInfo SEQUENCE.
  if (!f.ReadTlv(&tag, &c, &len) || tag != 0x30) return false;
  DerReader spki{c, len, 0};
  if (!spki.ReadTlv(&tag, &c, &len)) return false;  // alg id
  if (!spki.ReadTlv(&tag, &c, &len) || tag != 0x03) return false;
  if (len < 1 || c[0] != 0) return false;  // unused-bits byte
  DerReader rsa{c + 1, len - 1, 0};
  const uint8_t* rsa_body = nullptr;
  size_t rsa_len = 0;
  if (!DerExpectSeq(&rsa, &rsa_body, &rsa_len)) return false;
  DerReader nums{rsa_body, rsa_len, 0};
  if (!DerExpectInt(&nums, n)) return false;
  if (!DerExpectInt(&nums, e)) return false;
  return true;
}

namespace {
// XOR mask stream: SHA-256(password || salt || uint32be(counter)).
std::vector<uint8_t> MaskStream(const std::string& password,
                                const std::vector<uint8_t>& salt,
                                size_t len) {
  std::vector<uint8_t> out;
  uint32_t counter = 0;
  while (out.size() < len) {
    std::vector<uint8_t> input(password.begin(), password.end());
    input.insert(input.end(), salt.begin(), salt.end());
    input.push_back(static_cast<uint8_t>((counter >> 24) & 0xFF));
    input.push_back(static_cast<uint8_t>((counter >> 16) & 0xFF));
    input.push_back(static_cast<uint8_t>((counter >> 8) & 0xFF));
    input.push_back(static_cast<uint8_t>(counter & 0xFF));
    auto block = sha256(input.data(), input.size());
    out.insert(out.end(), block.begin(), block.end());
    ++counter;
  }
  out.resize(len);
  return out;
}

bool ReadWholeFile(const std::string& path, std::vector<uint8_t>* out) {
  FILE* f = fopen(path.c_str(), "rb");
  if (f == nullptr) return false;
  uint8_t buf[65536];
  size_t n;
  out->clear();
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
    out->insert(out->end(), buf, buf + n);
  bool ok = ferror(f) == 0;
  fclose(f);
  return ok;
}

bool WriteWholeFile0600(const std::string& path,
                        const std::vector<uint8_t>& data) {
  int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return false;
  size_t off = 0;
  while (off < data.size()) {
    ssize_t w = write(fd, data.data() + off, data.size() - off);
    if (w <= 0) {
      close(fd);
      return false;
    }
    off += static_cast<size_t>(w);
  }
  if (fchmod(fd, 0600) != 0) {
    close(fd);
    return false;
  }
  close(fd);
  return true;
}

// RSAPrivateKey ::= SEQUENCE { version, n, e, d, p, q, dP, dQ, qInv }.
std::vector<uint8_t> EncodePrivateKey(const RsaKeyPair& key) {
  Big pm1 = key.p.Sub(Big(1));
  Big qm1 = key.q.Sub(Big(1));
  Big dp = key.d.Mod(pm1);
  Big dq = key.d.Mod(qm1);
  Big qinv;
  if (!Big::ModInverse(key.q, key.p, &qinv)) return {};
  std::vector<uint8_t> body;
  Append(&body, DerInteger(0));
  Append(&body, DerInteger(key.n.ToBytes()));
  Append(&body, DerInteger(key.e.ToBytes()));
  Append(&body, DerInteger(key.d.ToBytes()));
  Append(&body, DerInteger(key.p.ToBytes()));
  Append(&body, DerInteger(key.q.ToBytes()));
  Append(&body, DerInteger(dp.ToBytes()));
  Append(&body, DerInteger(dq.ToBytes()));
  Append(&body, DerInteger(qinv.ToBytes()));
  return Seq(body);
}

bool DecodePrivateKey(const std::vector<uint8_t>& der, RsaKeyPair* out) {
  DerReader r{der.data(), der.size(), 0};
  const uint8_t* body = nullptr;
  size_t len = 0;
  if (!DerExpectSeq(&r, &body, &len)) return false;
  DerReader f{body, len, 0};
  Big version;
  if (!DerExpectInt(&f, &version)) return false;
  if (!DerExpectInt(&f, &out->n)) return false;
  if (!DerExpectInt(&f, &out->e)) return false;
  if (!DerExpectInt(&f, &out->d)) return false;
  if (!DerExpectInt(&f, &out->p)) return false;
  if (!DerExpectInt(&f, &out->q)) return false;
  return true;
}
}  // namespace

bool save_keystore(const std::string& path, const RsaKeyPair& key,
                   const std::string& password, Diagnostics& diags) {
  std::vector<uint8_t> salt;
  if (!RandomBytes(16, &salt)) {
    packaging_detail::ReportError(diags, "PKG-423", "随机数读取失败");
    return false;
  }
  std::vector<uint8_t> priv_der = EncodePrivateKey(key);
  if (priv_der.empty()) {
    packaging_detail::ReportError(diags, "PKG-423", "私钥编码失败");
    return false;
  }
  std::vector<uint8_t> mask = MaskStream(password, salt, priv_der.size());
  for (size_t i = 0; i < priv_der.size(); ++i) priv_der[i] ^= mask[i];
  std::vector<uint8_t> file;
  const char kMagic[] = "TIEKEY1\n";
  file.insert(file.end(), kMagic, kMagic + 8);
  Put32Le(&file, static_cast<uint32_t>(salt.size()));
  file.insert(file.end(), salt.begin(), salt.end());
  Put32Le(&file, static_cast<uint32_t>(key.cert_der.size()));
  file.insert(file.end(), key.cert_der.begin(), key.cert_der.end());
  Put32Le(&file, static_cast<uint32_t>(priv_der.size()));
  file.insert(file.end(), priv_der.begin(), priv_der.end());
  if (!WriteWholeFile0600(path, file)) {
    packaging_detail::ReportError(diags, "PKG-423",
                                  "密钥库写盘失败: " + path);
    return false;
  }
  return true;
}

bool load_keystore(const std::string& path, const std::string& password,
                   RsaKeyPair* out, Diagnostics& diags) {
  std::vector<uint8_t> file;
  if (!ReadWholeFile(path, &file)) {
    packaging_detail::ReportError(diags, "PKG-423",
                                  "密钥库不存在或不可读: " + path);
    return false;
  }
  if (file.size() < 8 || memcmp(file.data(), "TIEKEY1\n", 8) != 0) {
    packaging_detail::ReportError(
        diags, "PKG-423",
        "密钥库格式不是 TIEKEY1（第 1 阶段不支持 JKS/PKCS#12）: " + path);
    return false;
  }
  size_t pos = 8;
  auto rd32 = [&](uint32_t* v) {
    if (pos + 4 > file.size()) return false;
    *v = Rd32Le(file.data() + pos);
    pos += 4;
    return true;
  };
  uint32_t salt_len = 0, cert_len = 0, key_len = 0;
  if (!rd32(&salt_len) || pos + salt_len > file.size()) {
    packaging_detail::ReportError(diags, "PKG-423", "密钥库损坏（salt）");
    return false;
  }
  std::vector<uint8_t> salt(file.begin() + pos, file.begin() + pos + salt_len);
  pos += salt_len;
  if (!rd32(&cert_len) || pos + cert_len > file.size()) {
    packaging_detail::ReportError(diags, "PKG-423", "密钥库损坏（证书）");
    return false;
  }
  out->cert_der.assign(file.begin() + pos, file.begin() + pos + cert_len);
  pos += cert_len;
  if (!rd32(&key_len) || pos + key_len > file.size()) {
    packaging_detail::ReportError(diags, "PKG-423", "密钥库损坏（私钥）");
    return false;
  }
  std::vector<uint8_t> masked(file.begin() + pos, file.begin() + pos + key_len);
  std::vector<uint8_t> mask = MaskStream(password, salt, masked.size());
  for (size_t i = 0; i < masked.size(); ++i) masked[i] ^= mask[i];
  if (!DecodePrivateKey(masked, out)) {
    packaging_detail::ReportError(diags, "PKG-423",
                                  "密钥库解密失败（密码错误或文件损坏）");
    return false;
  }
  // Cross-check the private key against the certificate's public key.
  Big cert_n, cert_e;
  if (!parse_cert_pubkey(out->cert_der, &cert_n, &cert_e) ||
      cert_n.Compare(out->n) != 0 || cert_e.Compare(out->e) != 0) {
    packaging_detail::ReportError(diags, "PKG-423",
                                  "密钥库私钥与证书公钥不匹配");
    return false;
  }
  out->bits = out->n.BitLength();
  return true;
}

std::string key_fingerprint_hex(const RsaKeyPair& key) {
  return sha256_hex(key.cert_der.data(), key.cert_der.size());
}

std::string to_base64(const uint8_t* data, size_t len) {
  static const char kB64[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  for (size_t i = 0; i < len; i += 3) {
    uint32_t v = static_cast<uint32_t>(data[i]) << 16;
    if (i + 1 < len) v |= static_cast<uint32_t>(data[i + 1]) << 8;
    if (i + 2 < len) v |= data[i + 2];
    out += kB64[(v >> 18) & 0x3F];
    out += kB64[(v >> 12) & 0x3F];
    out += (i + 1 < len) ? kB64[(v >> 6) & 0x3F] : '=';
    out += (i + 2 < len) ? kB64[v & 0x3F] : '=';
  }
  return out;
}

std::string to_base64(const std::vector<uint8_t>& data) {
  return to_base64(data.data(), data.size());
}

bool from_base64(const std::string& text, std::vector<uint8_t>* out) {
  auto val = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  out->clear();
  std::string clean;
  for (char c : text)
    if (c != '\r' && c != '\n' && c != ' ') clean += c;
  if (clean.size() % 4 != 0) return false;
  for (size_t i = 0; i < clean.size(); i += 4) {
    int v0 = val(clean[i]);
    int v1 = val(clean[i + 1]);
    int v2 = clean[i + 2] == '=' ? 0 : val(clean[i + 2]);
    int v3 = clean[i + 3] == '=' ? 0 : val(clean[i + 3]);
    if (v0 < 0 || v1 < 0 || v2 < 0 || v3 < 0) return false;
    uint32_t v = (static_cast<uint32_t>(v0) << 18) |
                 (static_cast<uint32_t>(v1) << 12) |
                 (static_cast<uint32_t>(v2) << 6) |
                 static_cast<uint32_t>(v3);
    out->push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    if (clean[i + 2] != '=') out->push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    if (clean[i + 3] != '=') out->push_back(static_cast<uint8_t>(v & 0xFF));
  }
  return true;
}


// ---------------------------------------------------------------------------
// APK signing (v1 + v2 + v3)
// ---------------------------------------------------------------------------

namespace {
// Length-prefixed (u32 LE) field.
std::vector<uint8_t> Lp(const std::vector<uint8_t>& data) {
  std::vector<uint8_t> out;
  Put32Le(&out, static_cast<uint32_t>(data.size()));
  out.insert(out.end(), data.begin(), data.end());
  return out;
}
void AppendLp(std::vector<uint8_t>* out, const std::vector<uint8_t>& data) {
  std::vector<uint8_t> lp = Lp(data);
  out->insert(out->end(), lp.begin(), lp.end());
}
void AppendU32(std::vector<uint8_t>* out, uint32_t v) { Put32Le(out, v); }

std::string JarAlias(const std::string& alias) {
  std::string out;
  for (char c : alias) {
    char u = c;
    if (u >= 'a' && u <= 'z') u = static_cast<char>(u - 'a' + 'A');
    if ((u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_' ||
        u == '-') {
      out += u;
    } else {
      out += '_';
    }
  }
  if (out.empty()) out = "TIEDEBUG";
  return out;
}

// Wrap a manifest line at 70 chars with "\r\n " continuations.
void AppendWrapped(std::string* out, const std::string& line) {
  size_t pos = 0;
  bool first = true;
  while (pos < line.size()) {
    size_t take = std::min<size_t>(first ? 70 : 69, line.size() - pos);
    if (!first) *out += ' ';
    out->append(line, pos, take);
    *out += "\r\n";
    pos += take;
    first = false;
  }
}

// Raw entry bytes of a ZIP entry (STORED verbatim, DEFLATED via
// stored-block inflate). False on unsupported method / bad data.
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

// Chunked content digest (v2/v3): 1 MiB chunks over the concatenated
// sections, SHA256(0xA5 || len || chunk) each, final
// SHA256(0x5A || count || digests...).
std::vector<uint8_t> ChunkedContentDigest(
    const std::vector<std::pair<const uint8_t*, size_t>>& sections) {
  constexpr size_t kChunk = 1024 * 1024;
  std::vector<std::vector<uint8_t>> digests;
  for (const auto& sec : sections) {
    // D-INT-19: each section is chunked separately (1 MiB pieces per
    // section); chunking must NOT span section boundaries. Android counts
    // one chunk per section here (3 chunks for a small APK), not one
    // chunk over the concatenation. Chunking the concatenation produced
    // a digest Android rejects ("CHUNKED_SHA256 digest mismatch").
    size_t off = 0;
    while (off < sec.second) {
      size_t take = std::min(kChunk, sec.second - off);
      std::vector<uint8_t> in;
      in.push_back(0xA5);
      Put32Le(&in, static_cast<uint32_t>(take));
      in.insert(in.end(), sec.first + off, sec.first + off + take);
      digests.push_back(Sha256Bytes(in.data(), in.size()));
      off += take;
    }
    // Empty sections produce no chunks (per the v2 spec).
  }
  std::vector<uint8_t> fin;
  fin.push_back(0x5A);
  Put32Le(&fin, static_cast<uint32_t>(digests.size()));
  for (const auto& d : digests) fin.insert(fin.end(), d.begin(), d.end());
  return Sha256Bytes(fin.data(), fin.size());
}

// Build one length-prefixed v2 signer. The v2 block value is
// Lp(sequence of signers), i.e. one more Lp around this result (D-INT-17:
// previously the block value was just this Lp(signer), missing the outer
// length-prefixed signers sequence, which Android rejects).
std::vector<uint8_t> BuildV2Signer(const std::vector<uint8_t>& digest,
                                   const RsaKeyPair& key) {
  // digest record: algo 0x0103 (PKCS#1 v1.5 + SHA-256, D-INT-18) + length-prefixed digest.
  std::vector<uint8_t> digest_record;
  AppendU32(&digest_record, kSigAlgRsaPkcs1Sha256);
  AppendLp(&digest_record, digest);
  std::vector<uint8_t> digests;
  AppendLp(&digests, digest_record);
  std::vector<uint8_t> certs;
  AppendLp(&certs, key.cert_der);
  std::vector<uint8_t> attrs;  // empty sequence: Lp length 0 (D-INT-17:
  // previously a 4-byte zero word, parsed by Android as one zero-length
  // attribute and rejected when its ID is read).
  std::vector<uint8_t> signed_data;
  AppendLp(&signed_data, digests);
  AppendLp(&signed_data, certs);
  AppendLp(&signed_data, attrs);
  std::vector<uint8_t> sig = rsa_sign_pkcs1_sha256(key, Sha256Bytes(
      signed_data.data(), signed_data.size()));
  std::vector<uint8_t> sig_record;
  AppendU32(&sig_record, kSigAlgRsaPkcs1Sha256);
  AppendLp(&sig_record, sig);
  std::vector<uint8_t> sigs;
  AppendLp(&sigs, sig_record);
  std::vector<uint8_t> signer;
  AppendLp(&signer, signed_data);
  AppendLp(&signer, sigs);
  // Public key: SubjectPublicKeyInfo, NOT the certificate (D-INT-17).
  AppendLp(&signer, BuildSpkiDer(key.n, key.e));
  return Lp(signer);
}

// Build one length-prefixed v3 signer. The v3 block value is
// Lp(sequence of signers), i.e. one more Lp around this result (D-INT-17,
// same missing-outer-Lp bug as v2).
std::vector<uint8_t> BuildV3Signer(const std::vector<uint8_t>& digest,
                                   const RsaKeyPair& key, uint32_t min_sdk,
                                   uint32_t max_sdk) {
  std::vector<uint8_t> digest_record;
  AppendU32(&digest_record, kSigAlgRsaPkcs1Sha256);
  AppendLp(&digest_record, digest);
  std::vector<uint8_t> digests;
  AppendLp(&digests, digest_record);
  std::vector<uint8_t> certs;
  AppendLp(&certs, key.cert_der);
  std::vector<uint8_t> attrs;  // empty sequence: Lp length 0 (D-INT-17).
  std::vector<uint8_t> signed_data;
  AppendLp(&signed_data, digests);
  AppendLp(&signed_data, certs);
  AppendU32(&signed_data, min_sdk);
  AppendU32(&signed_data, max_sdk);
  AppendLp(&signed_data, attrs);
  std::vector<uint8_t> sig = rsa_sign_pkcs1_sha256(key, Sha256Bytes(
      signed_data.data(), signed_data.size()));
  std::vector<uint8_t> sig_record;
  AppendU32(&sig_record, kSigAlgRsaPkcs1Sha256);
  AppendLp(&sig_record, sig);
  std::vector<uint8_t> sigs;
  AppendLp(&sigs, sig_record);
  std::vector<uint8_t> signer;
  AppendLp(&signer, signed_data);
  AppendU32(&signer, min_sdk);
  AppendU32(&signer, max_sdk);
  AppendLp(&signer, sigs);
  // Public key: SubjectPublicKeyInfo, NOT the certificate (D-INT-17).
  AppendLp(&signer, BuildSpkiDer(key.n, key.e));
  return Lp(signer);
}

bool FindEocd(const std::vector<uint8_t>& bytes, size_t* eocd_out) {
  const size_t kEocdSize = 22;
  if (bytes.size() < kEocdSize) return false;
  size_t start = bytes.size() > (65536 + kEocdSize)
                     ? bytes.size() - (65536 + kEocdSize)
                     : 0;
  for (size_t i = bytes.size() - kEocdSize;; --i) {
    if (Rd32Le(bytes.data() + i) == 0x06054b50u) {
      uint16_t comment_len =
          static_cast<uint16_t>(bytes[i + 20] | (bytes[i + 21] << 8));
      if (i + kEocdSize + comment_len == bytes.size()) {
        *eocd_out = i;
        return true;
      }
    }
    if (i == start) break;
  }
  return false;
}
}  // namespace

std::vector<uint8_t> apk_content_digest_sha256(
    const std::vector<uint8_t>& signed_apk, size_t signing_block_size) {
  size_t eocd = 0;
  if (!FindEocd(signed_apk, &eocd)) return {};
  uint32_t cd_offset = Rd32Le(signed_apk.data() + eocd + 16);
  if (signing_block_size > cd_offset || eocd < cd_offset) return {};
  size_t entries_end = cd_offset - signing_block_size;
  // D-INT-19: the digest is computed with the EOCD's cd_offset field set
  // to the signing-block offset (entries_end), per the v2 spec / AOSP
  // (computeContentDigestsPer1MbChunk). Hashing the EOCD as-is (with the
  // final CD offset) made self-verify pass while Android reported a
  // CHUNKED_SHA256 digest mismatch.
  std::vector<uint8_t> eocd_adj(signed_apk.begin() + eocd,
                                signed_apk.end());
  eocd_adj[16] = static_cast<uint8_t>(entries_end & 0xFF);
  eocd_adj[17] = static_cast<uint8_t>((entries_end >> 8) & 0xFF);
  eocd_adj[18] = static_cast<uint8_t>((entries_end >> 16) & 0xFF);
  eocd_adj[19] = static_cast<uint8_t>((entries_end >> 24) & 0xFF);
  std::vector<std::pair<const uint8_t*, size_t>> sections;
  sections.emplace_back(signed_apk.data(), entries_end);
  sections.emplace_back(signed_apk.data() + cd_offset, eocd - cd_offset);
  sections.emplace_back(eocd_adj.data(), eocd_adj.size());
  return ChunkedContentDigest(sections);
}

bool find_apk_signing_block(
    const std::vector<uint8_t>& apk, size_t* block_size,
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>>* pairs) {
  pairs->clear();
  size_t eocd = 0;
  if (!FindEocd(apk, &eocd)) return false;
  uint32_t cd_offset = Rd32Le(apk.data() + eocd + 16);
  if (cd_offset < 24) return false;
  size_t footer = cd_offset - 24;
  // Footer: [size:8][magic:16] "APK Sig Block 42".
  static const char kMagic[] = "APK Sig Block 42";
  if (memcmp(apk.data() + footer + 8, kMagic, 16) != 0) return false;
  uint64_t size_field = 0;
  for (int i = 0; i < 8; ++i)
    size_field |= static_cast<uint64_t>(apk[footer + i]) << (8 * i);
  if (size_field < 24 || size_field + 8 > cd_offset) return false;
  size_t block_start = cd_offset - (size_field + 8);
  uint64_t leading = 0;
  for (int i = 0; i < 8; ++i)
    leading |= static_cast<uint64_t>(apk[block_start + i]) << (8 * i);
  if (leading != size_field) return false;
  *block_size = static_cast<size_t>(size_field + 8);
  size_t p = block_start + 8;
  size_t pairs_end = block_start + 8 + size_field - 24;
  while (p < pairs_end) {
    if (p + 8 > pairs_end) return false;
    uint64_t pair_len = 0;
    for (int i = 0; i < 8; ++i)
      pair_len |= static_cast<uint64_t>(apk[p + i]) << (8 * i);
    if (pair_len < 4 || p + 8 + pair_len > pairs_end) return false;
    uint32_t id = Rd32Le(apk.data() + p + 8);
    std::vector<uint8_t> value(apk.begin() + p + 12,
                               apk.begin() + p + 8 + pair_len);
    pairs->emplace_back(id, std::move(value));
    p += 8 + static_cast<size_t>(pair_len);
  }
  return p == pairs_end;
}

std::vector<uint8_t> build_spki_der(const packaging_detail::BigUint& n,
                                    const packaging_detail::BigUint& e) {
  return BuildSpkiDer(n, e);
}

std::vector<uint8_t> sign_apk(const std::vector<uint8_t>& unsigned_zip,
                              const RsaKeyPair& key, Diagnostics& diags) {
  // ---- v1: build MANIFEST.MF / .SF / .RSA, rebuild the ZIP ----
  ZipCentralDirectory cd;
  if (!parse_zip_central(unsigned_zip, &cd, diags)) return {};
  std::string manifest;
  manifest += "Manifest-Version: 1.0\r\n";
  manifest += "Created-By: TieDirect 1.0\r\n";
  manifest += "\r\n";
  for (const auto& e : cd.entries) {
    std::vector<uint8_t> raw;
    if (!ZipEntryRawData(unsigned_zip, e, &raw)) {
      packaging_detail::ReportError(diags, "PKG-441",
                                    "v1 签名无法读取条目: " + e.name);
      return {};
    }
    std::string digest_b64 =
        to_base64(Sha256Bytes(raw.data(), raw.size()));
    AppendWrapped(&manifest, "Name: " + e.name);
    AppendWrapped(&manifest, "SHA-256-Digest: " + digest_b64);
    manifest += "\r\n";
  }
  std::vector<uint8_t> manifest_bytes(manifest.begin(), manifest.end());
  std::string sf;
  sf += "Signature-Version: 1.0\r\n";
  sf += "Created-By: TieDirect 1.0\r\n";
  AppendWrapped(&sf, "SHA-256-Digest-Manifest: " +
                         to_base64(Sha256Bytes(manifest_bytes.data(),
                                               manifest_bytes.size())));
  sf += "\r\n";
  std::vector<uint8_t> sf_bytes(sf.begin(), sf.end());
  std::vector<uint8_t> rsa_bytes = build_pkcs7_signed_data(sf_bytes, key, diags);
  if (rsa_bytes.empty()) return {};
  std::string alias = JarAlias(key.alias);
  std::vector<ZipEntrySpec> specs;
  for (const auto& e : cd.entries) {
    std::vector<uint8_t> raw;
    if (!ZipEntryRawData(unsigned_zip, e, &raw)) {
      packaging_detail::ReportError(diags, "PKG-441",
                                    "v1 签名无法读取条目: " + e.name);
      return {};
    }
    ZipEntrySpec spec;
    spec.name = e.name;
    spec.data = std::move(raw);
    spec.method = e.method;
    // D-INT-27: the v1 rebuild must preserve the alignment the entry
    // already had in the unsigned ZIP (assemble_zip computed it from
    // the spec). The old code only restored 4096 for lib/ entries, so
    // the first APK with a classes.dex (W0) lost its 4-byte alignment
    // (PKG-446). Infer from the payload offset: a 4096-aligned offset
    // is also 4-aligned, so check 4096 first. D-INT-128: 16K first —
    // entries built with page_size 16384 (.so/dex) must keep
    // %16384==0 after signing; a 16K-aligned offset is also
    // 4096-aligned, so check 16384 first.
    if (e.method == 0) {
      if (e.data_offset % 16384 == 0) {
        spec.alignment = 16384;
      } else if (e.data_offset % 4096 == 0) {
        spec.alignment = 4096;
      } else if (e.data_offset % 4 == 0) {
        spec.alignment = 4;
      }
    }
    specs.push_back(std::move(spec));
  }
  auto add_meta = [&](const std::string& name,
                      const std::vector<uint8_t>& data) {
    ZipEntrySpec spec;
    spec.name = name;
    spec.data = data;
    spec.method = 8;
    specs.push_back(std::move(spec));
  };
  add_meta("META-INF/MANIFEST.MF", manifest_bytes);
  add_meta("META-INF/" + alias + ".SF", sf_bytes);
  add_meta("META-INF/" + alias + ".RSA", rsa_bytes);
  std::vector<uint8_t> zip;
  if (!assemble_zip(specs, &zip, diags)) return {};

  // ---- v2/v3: compute the block size first, then the digest ----
  ZipCentralDirectory cd2;
  if (!parse_zip_central(zip, &cd2, diags)) return {};
  uint32_t cd_offset = cd2.cd_offset;
  size_t eocd = cd2.eocd_offset;
  // The digest is 32 bytes and the signature length is the modulus
  // length, so the block size is known before the digest value.
  std::vector<uint8_t> zero_digest(32, 0);
  // Block value = Lp(sequence of signers): one outer Lp around the
  // length-prefixed signer (D-INT-17; Android reads the signers sequence
  // with getLengthPrefixedSlice first).
  std::vector<uint8_t> v2_value = Lp(BuildV2Signer(zero_digest, key));
  std::vector<uint8_t> v3_value =
      Lp(BuildV3Signer(zero_digest, key, 26, 0x7fffffff));
  uint64_t block_size = 8 + (8 + 4 + v2_value.size()) +
                        (8 + 4 + v3_value.size()) + 8 + 16;
  // EOCD with the adjusted central-directory offset.
  // D-INT-19: for the CONTENT DIGEST the EOCD's cd_offset field must be
  // the offset of the APK Signing Block (cd_offset, where the block is
  // inserted), NOT the final central-directory offset (cd_offset +
  // block_size). Android recomputes the digest with the block offset, so
  // hashing the final offset made the stored digest mismatch (apksigner:
  // "CHUNKED_SHA256 digest mismatch").
  std::vector<uint8_t> eocd_adj(zip.begin() + eocd, zip.end());
  uint32_t adj_offset = cd_offset;
  eocd_adj[16] = static_cast<uint8_t>(adj_offset & 0xFF);
  eocd_adj[17] = static_cast<uint8_t>((adj_offset >> 8) & 0xFF);
  eocd_adj[18] = static_cast<uint8_t>((adj_offset >> 16) & 0xFF);
  eocd_adj[19] = static_cast<uint8_t>((adj_offset >> 24) & 0xFF);
  std::vector<std::pair<const uint8_t*, size_t>> sections;
  sections.emplace_back(zip.data(), cd_offset);
  sections.emplace_back(zip.data() + cd_offset, eocd - cd_offset);
  sections.emplace_back(eocd_adj.data(), eocd_adj.size());
  std::vector<uint8_t> digest = ChunkedContentDigest(sections);
  // Rebuild the block with the real digest.
  v2_value = Lp(BuildV2Signer(digest, key));
  v3_value = Lp(BuildV3Signer(digest, key, 26, 0x7fffffff));
  uint64_t block_size2 = 8 + (8 + 4 + v2_value.size()) +
                         (8 + 4 + v3_value.size()) + 8 + 16;
  if (block_size2 != block_size) {
    packaging_detail::ReportError(diags, "PKG-442",
                                  "v2/v3 签名块大小不一致（内部错误）");
    return {};
  }
  std::vector<uint8_t> block;
  {
    std::vector<uint8_t> pairs;
    auto add_pair = [&](uint32_t id, const std::vector<uint8_t>& value) {
      std::vector<uint8_t> pair;
      Put64Le(&pair, static_cast<uint64_t>(4 + value.size()));
      Put32Le(&pair, id);
      pair.insert(pair.end(), value.begin(), value.end());
      pairs.insert(pairs.end(), pair.begin(), pair.end());
    };
    add_pair(0x7109871a, v2_value);
    add_pair(0xf05368c0, v3_value);
    uint64_t size_field = pairs.size() + 24;
    Put64Le(&block, size_field);
    block.insert(block.end(), pairs.begin(), pairs.end());
    Put64Le(&block, size_field);
    static const char kMagic[] = "APK Sig Block 42";
    block.insert(block.end(), kMagic, kMagic + 16);
  }
  std::vector<uint8_t> out;
  out.insert(out.end(), zip.begin(), zip.begin() + cd_offset);
  out.insert(out.end(), block.begin(), block.end());
  out.insert(out.end(), zip.begin() + cd_offset, zip.end());
  // Patch the EOCD offset in the output: the final central-directory
  // offset (cd_offset + block_size). This is the real CD offset in the
  // finished file and differs from the digest EOCD's block offset above.
  size_t out_eocd = out.size() - eocd_adj.size();
  uint32_t final_cd_offset =
      cd_offset + static_cast<uint32_t>(block_size);
  out[out_eocd + 16] = static_cast<uint8_t>(final_cd_offset & 0xFF);
  out[out_eocd + 17] = static_cast<uint8_t>((final_cd_offset >> 8) & 0xFF);
  out[out_eocd + 18] = static_cast<uint8_t>((final_cd_offset >> 16) & 0xFF);
  out[out_eocd + 19] = static_cast<uint8_t>((final_cd_offset >> 24) & 0xFF);
  return out;
}

}  // namespace tiedirect
