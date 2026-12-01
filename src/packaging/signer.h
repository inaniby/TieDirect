// APK signing, self-written (design §6.5): RSA PKCS#1 v1.5 + SHA-256,
// v1 JAR/PKCS#7 + v2/v3 APK Signing Block. No external crypto library.
// X.509 self-signed certificates are generated (DER) for the v2/v3
// signer blocks and the v1 .RSA file.
//
// Keystore format (S1, TIEKEY1): a private TieDirect format holding an
// RSA private key (PKCS#1 DER) + self-signed certificate. The key
// bytes are XOR-masked with a SHA-256(password || salt) stream —
// OBFUSCATION ONLY, not password-based encryption (see DEVIATIONS.md
// D-C7); the file itself is mode 0600. JKS/PKCS#12 keystores are NOT
// readable in stage 1 (PKG-423 on foreign formats).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/diagnostics.h"
#include "packaging/bignum.h"

namespace tiedirect {

// APK Signature Scheme v2/v3 signature algorithm IDs (D-INT-18):
// 0x0101 = RSASSA-PSS with SHA-256, 0x0102 = RSASSA-PSS with SHA-512,
// 0x0103 = RSASSA-PKCS1-v1_5 with SHA-256, 0x0104 = RSASSA-PKCS1-v1_5
// with SHA-512. This signer emits PKCS#1 v1.5 signatures, so the ID is
// 0x0103; writing 0x0101 (as before) makes Android verify the PKCS#1
// bytes as PSS and fail with "SHA256withRSA/PSS signature did not verify".
inline constexpr uint32_t kSigAlgRsaPkcs1Sha256 = 0x0103;

struct RsaKeyPair {
  packaging_detail::BigUint n, e, d, p, q;
  std::vector<uint8_t> cert_der;  // self-signed X.509 (DER)
  std::string alias = "tie-debug";
  std::string dn = "CN=TieDirect Debug, O=TieDirect";
  int bits = 2048;
};

// Generate an RSA key pair + self-signed certificate (validity 30y).
// Slow for 2048 bits (~15-20 s: two 1024-bit primes); debug keystores
// are generated once and reused, so this is a one-time cost.
bool generate_rsa_key(int bits, const std::string& alias,
                      const std::string& dn, RsaKeyPair* out,
                      Diagnostics& diags);

// RSA PKCS#1 v1.5 with SHA-256: sign a 32-byte SHA-256 digest.
// Returns the raw signature bytes (k = modulus length).
std::vector<uint8_t> rsa_sign_pkcs1_sha256(
    const RsaKeyPair& key, const std::vector<uint8_t>& sha256_digest);
// Verify: recompute EM from the signature and compare the digest.
bool rsa_verify_pkcs1_sha256(const packaging_detail::BigUint& n,
                             const packaging_detail::BigUint& e,
                             const std::vector<uint8_t>& sha256_digest,
                             const std::vector<uint8_t>& signature);

// PKCS#7 SignedData (DER) over `content` (the .SF bytes): content is
// encapsulated; authenticatedAttributes carry contentType / signingTime
// (fixed 1980-01-01 for reproducible builds) / messageDigest.
std::vector<uint8_t> build_pkcs7_signed_data(
    const std::vector<uint8_t>& content, const RsaKeyPair& key,
    Diagnostics& diags);

struct Pkcs7Parsed {
  std::vector<uint8_t> content;            // encapsulated .SF bytes
  std::vector<uint8_t> message_digest;     // authenticated messageDigest
  std::vector<uint8_t> signature;          // signer signature
  std::vector<uint8_t> cert_der;           // first certificate
  std::vector<uint8_t> auth_attrs_set;     // authenticatedAttributes as SET
  bool ok = false;
};
bool parse_pkcs7_signed_data(const std::vector<uint8_t>& der,
                             Pkcs7Parsed* out);

// Extract (n, e) + issuer TLV + serial from a certificate DER.
bool parse_cert_pubkey(const std::vector<uint8_t>& cert_der,
                       packaging_detail::BigUint* n,
                       packaging_detail::BigUint* e);

// SubjectPublicKeyInfo (DER) for an RSA key, as carried by the v2/v3
// signer "public key" field. The verifier rebuilds it from the
// certificate's (n, e) and compares it against that field.
std::vector<uint8_t> build_spki_der(const packaging_detail::BigUint& n,
                                    const packaging_detail::BigUint& e);

// Keystore (TIEKEY1) save/load. `password` may be empty (debug keys).
bool save_keystore(const std::string& path, const RsaKeyPair& key,
                   const std::string& password, Diagnostics& diags);
bool load_keystore(const std::string& path, const std::string& password,
                   RsaKeyPair* out, Diagnostics& diags);

// ---- APK signing (v1 + v2 + v3, design §6.5) ----
// Sign an unsigned ZIP (already assembled by assemble_zip) and return
// the fully signed APK bytes: v1 adds META-INF/MANIFEST.MF + <ALIAS>.SF
// + <ALIAS>.RSA entries, v2/v3 append one APK Signing Block before the
// central directory. Errors PKG-441 (v1) / PKG-442 (v2) / PKG-443 (v3).
// The alias is uppercased per the JAR signing convention.
std::vector<uint8_t> sign_apk(const std::vector<uint8_t>& unsigned_zip,
                              const RsaKeyPair& key, Diagnostics& diags);

// v2 content digest (SHA-256, chunked, design §6.5) over the signed
// file layout: entries + central directory + EOCD, with the EOCD's
// central-directory offset already adjusted for the signing block.
// `signing_block_size` is the total size of the APK Signing Block
// (including its leading 8-byte size field and trailing magic).
// Returns an empty vector on structural errors.
std::vector<uint8_t> apk_content_digest_sha256(
    const std::vector<uint8_t>& signed_apk, size_t signing_block_size);

// Locate the APK Signing Block in a signed APK. On success fills
// `block_size` (total, incl. leading size field + magic) and the
// id -> value pairs. False when no block is present.
bool find_apk_signing_block(
    const std::vector<uint8_t>& apk, size_t* block_size,
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>>* pairs);

// SHA-256 hex of the certificate (fingerprint; first 16 chars are
// what --verbose prints).
std::string key_fingerprint_hex(const RsaKeyPair& key);

std::string to_base64(const std::vector<uint8_t>& data);
std::string to_base64(const uint8_t* data, size_t len);
bool from_base64(const std::string& text, std::vector<uint8_t>* out);

}  // namespace tiedirect
