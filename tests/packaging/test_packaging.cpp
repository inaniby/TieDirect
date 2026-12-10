// Packaging route unit tests (C route): CRC-32, bignum, RSA/PKCS#7,
// keystore, ZIP assembly, linking (cross-gcc subprocess), full APK
// build + in-memory self-verify, tamper detection.
// Usage: test_packaging [fixtures-dir]
//   fixtures-dir defaults to tests/packaging/fixtures (next to this file).
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <sys/stat.h>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "backend-aarch64/elf_writer.h"
#include "backend-dex/carrier_templates.h"
#include "backend-dex/dex_emit.h"
#include "binding/binding_table.h"
#include "binding/r_table.h"
#include "binding/resource_pool.h"
#include "cli/options.h"  // deriveAsciiSoName unit cases (§23c, D-INT-40)
#include "common/crypto.h"
#include "manifest/axml.h"
#include "manifest/manifest_decl.h"
#include "manifest/manifest_gen.h"
#include "packaging/apk_verify.h"
#include "packaging/artifact.h"
#include "packaging/bignum.h"
#include "packaging/arsc_writer.h"
#include "packaging/elf_reader.h"
#include "packaging/gc.h"
#include "packaging/hash_util.h"
#include "packaging/icon_gen.h"
#include "packaging/self_linker.h"
#include "packaging/so_writer.h"
#include "packaging/linker.h"
#include "packaging/packaging.h"
#include "packaging/png_encode.h"
#include "packaging/png_decode.h"
#include "packaging/signer.h"
#include "packaging/zip_writer.h"

namespace fs = std::filesystem;
using namespace tiedirect;
using namespace packaging_detail;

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
  fflush(stdout);  // never lose the trail on a later crash
}
static bool HasCode(const Diagnostics& d, const std::string& code) {
  for (const auto& item : d.items())
    if (item.code == code) return true;
  return false;
}

// D-INT-129: 图标池 + arsc（供全部 build_apk 辅助复用）。清单引用发射
// 须池中有 icon；build_apk 内自验 V-S11 须 arsc 与池同源。
// 池只含默认图标（mipmap/ic_launcher → 0x7f010000）。
static std::shared_ptr<ResourcePool> IconPool() {
  static std::shared_ptr<ResourcePool> pool = [] {
    auto pp = std::make_shared<ResourcePool>();
    std::vector<ResFileEntry> files;
    for (const IconFile& f : GenerateDefaultIcon())
      files.push_back(ResFileEntry{f.path, f.png});
    pp->AddAppResource("mipmap", "ic_launcher", files);
    Diagnostics d;
    if (!pp->Build({}, d)) return std::shared_ptr<ResourcePool>();
    return pp;
  }();
  return pool;
}
static const std::vector<uint8_t>& IconArsc() {
  static std::vector<uint8_t> arsc = [] {
    Diagnostics d;
    return BuildResourcesArsc("com.example.test", *IconPool(), "测试", d);
  }();
  return arsc;
}
static BindingTable IconBindings() {
  BindingTable b;
  b.set_resource_pool(IconPool());
  return b;
}
static bool ReadFileBytes(const std::string& path,
                          std::vector<uint8_t>* out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  *out = std::vector<uint8_t>(std::istreambuf_iterator<char>(f),
                              std::istreambuf_iterator<char>());
  return true;
}
static bool WriteFileBytes(const std::string& path,
                           const std::vector<uint8_t>& bytes) {
  std::ofstream f(path, std::ios::binary);
  if (!f) return false;
  f.write(reinterpret_cast<const char*>(bytes.data()),
          static_cast<std::streamsize>(bytes.size()));
  return static_cast<bool>(f);
}

// Real DEX for V-S7 tests (W8): one carrier class with a single
// method. native_name empty -> static ()V hello with a return-void
// body; non-empty -> an ACC_NATIVE method of that name (no code), for
// the PKG-448 check. A fake 448-zero-byte DEX no longer passes V-S7,
// so these tests must emit a real one.
static std::vector<uint8_t> MakeTestDex(const std::string& binary_class,
                                        const std::string& native_name) {
  CarrierSet carriers;
  CarrierClass cls;
  cls.binary_name = binary_class;
  cls.super_name = "android/app/NativeActivity";
  CarrierMethod m;
  if (native_name.empty()) {
    m.name = "hello";
    m.descriptor = "()V";
    m.access_flags = 0x0009;  // ACC_PUBLIC | ACC_STATIC
    m.code = {0x000e};        // return-void
    m.registers_size = 0;
    m.ins_size = 0;
    m.outs_size = 0;
  } else {
    m.name = native_name;
    m.descriptor = "()V";
    m.access_flags = 0x0109;  // ACC_PUBLIC | ACC_STATIC | ACC_NATIVE
  }
  cls.methods = {m};
  carriers.classes = {cls};
  Diagnostics d;
  std::vector<uint8_t> dex = emit_dex_bytes(carriers, nullptr, d);
  if (dex.empty()) {
    for (const auto& item : d.items())
      printf("  dex emit %s: %s\n", item.code.c_str(),
             item.message.c_str());
  }
  return dex;
}

static bool SystemOk(const std::string& cmd) {
  return std::system(cmd.c_str()) == 0;
}

// Compile a .c fixture to a relocatable AArch64 .o with the cross gcc.
static bool CompileFixture(const std::string& c_path,
                           const std::string& o_path,
                           const std::string& extra_flags = "") {
  std::string cmd = "aarch64-linux-gnu-gcc -c -fPIC -O2 " + extra_flags +
                    " \"" + c_path + "\" -o \"" + o_path + "\" 2>/dev/null";
  return SystemOk(cmd);
}

// Stage-3 W10 (PKG-453): locate the first RSA signature byte of the
// first signer of a v2/v3 block inside a signed APK, for tamper tests.
// Layout (mirrors find_apk_signing_block in signer.cpp): EOCD ->
// central-directory offset -> signing-block footer [u64 size][magic
// "APK Sig Block 42"]; block_start = cd_offset - (size + 8); pairs
// are u64 len + u32 id + value. A v2/v3 pair value is Lp(sequence of
// signers); a signer is Lp(signed_data) [v3: u32 min, u32 max]
// Lp(signatures) Lp(public_key); the signatures Lp holds Lp(record)
// with record = u32 algo (0x0103) + Lp(signature bytes). Returns the
// file offset of the first signature byte, or SIZE_MAX when not found.
static size_t FindFirstSignatureOffset(const std::vector<uint8_t>& apk,
                                       uint32_t want_id, bool is_v3) {
  auto rd32 = [&](size_t off) -> uint32_t {
    if (off + 4 > apk.size()) return 0;
    return (uint32_t)apk[off] | ((uint32_t)apk[off + 1] << 8) |
           ((uint32_t)apk[off + 2] << 16) | ((uint32_t)apk[off + 3] << 24);
  };
  auto rd64 = [&](size_t off) -> uint64_t {
    if (off + 8 > apk.size()) return 0;
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= (uint64_t)apk[off + i] << (8 * i);
    return v;
  };
  if (apk.size() < 22) return SIZE_MAX;
  long eocd = -1;
  for (long i = (long)apk.size() - 22; i >= 0; --i) {
    if (apk[(size_t)i] == 0x50 && apk[(size_t)i + 1] == 0x4b &&
        apk[(size_t)i + 2] == 0x05 && apk[(size_t)i + 3] == 0x06) {
      eocd = i;
      break;
    }
  }
  if (eocd < 0) return SIZE_MAX;
  uint32_t cd_off = rd32((size_t)eocd + 16);
  if (cd_off < 24 || cd_off > apk.size()) return SIZE_MAX;
  static const char kMagic[] = "APK Sig Block 42";
  if (memcmp(apk.data() + cd_off - 16, kMagic, 16) != 0) return SIZE_MAX;
  uint64_t size_field = rd64(cd_off - 24);
  if (size_field < 24 || size_field + 8 > cd_off) return SIZE_MAX;
  size_t block_start = (size_t)(cd_off - (size_field + 8));
  size_t pairs_end = block_start + 8 + (size_t)size_field - 24;
  auto read_lp = [&](size_t at, size_t limit, size_t* data_off,
                     size_t* data_len) -> bool {
    if (at + 4 > limit) return false;
    uint32_t len = rd32(at);
    if (at + 4 + len > limit) return false;
    *data_off = at + 4;
    *data_len = len;
    return true;
  };
  size_t p = block_start + 8;
  while (p < pairs_end) {
    if (p + 8 > pairs_end) return SIZE_MAX;
    uint64_t pair_len = rd64(p);
    if (pair_len < 4 || p + 8 + pair_len > pairs_end) return SIZE_MAX;
    uint32_t id = rd32(p + 8);
    size_t value_off = p + 12;
    if (id == want_id) {
      size_t seq_off, seq_len, signer_off, signer_len;
      if (!read_lp(value_off, pairs_end, &seq_off, &seq_len))
        return SIZE_MAX;
      if (!read_lp(seq_off, pairs_end, &signer_off, &signer_len))
        return SIZE_MAX;
      size_t q = signer_off;
      size_t sd_off, sd_len;
      if (!read_lp(q, pairs_end, &sd_off, &sd_len)) return SIZE_MAX;
      q = sd_off + sd_len;
      if (is_v3) q += 8;  // min/max SDK
      size_t sigs_off, sigs_len;
      if (!read_lp(q, pairs_end, &sigs_off, &sigs_len)) return SIZE_MAX;
      size_t rec_off, rec_len;
      if (!read_lp(sigs_off, pairs_end, &rec_off, &rec_len))
        return SIZE_MAX;
      if (rec_len < 8 || rd32(rec_off) != 0x0103) return SIZE_MAX;
      uint32_t sig_len = rd32(rec_off + 4);
      if (sig_len == 0 || rec_off + 8 + sig_len > pairs_end)
        return SIZE_MAX;
      return rec_off + 8;
    }
    p += 8 + (size_t)pair_len;
  }
  return SIZE_MAX;
}

// Find the raw data offset of a STORED entry by walking local file
// headers from the start of the ZIP (for content-tamper tests).
static size_t FindStoredEntryData(const std::vector<uint8_t>& apk,
                                  const std::string& name) {
  size_t pos = 0;
  while (pos + 30 <= apk.size()) {
    if (!(apk[pos] == 0x50 && apk[pos + 1] == 0x4b &&
          apk[pos + 2] == 0x03 && apk[pos + 3] == 0x04))
      return SIZE_MAX;
    uint16_t method = apk[pos + 8] | (apk[pos + 9] << 8);
    uint32_t csize = (uint32_t)apk[pos + 18] |
                     ((uint32_t)apk[pos + 19] << 8) |
                     ((uint32_t)apk[pos + 20] << 16) |
                     ((uint32_t)apk[pos + 21] << 24);
    uint16_t nlen = apk[pos + 26] | (apk[pos + 27] << 8);
    uint16_t elen = apk[pos + 28] | (apk[pos + 29] << 8);
    std::string ename(reinterpret_cast<const char*>(&apk[pos + 30]), nlen);
    size_t data = pos + 30 + nlen + elen;
    if (ename == name && method == 0) return data;
    pos = data + csize;
  }
  return SIZE_MAX;
}

int main(int argc, char** argv) {
  fs::path fixtures = argc > 1
                          ? fs::path(argv[1])
                          : fs::path(__FILE__).parent_path() / "fixtures";
  fs::path tmp = fs::temp_directory_path() / "tiedirect-test-packaging";
  fs::remove_all(tmp);
  fs::create_directories(tmp);
  fs::current_path(tmp);  // linker seam must not find src/runtime/ here

  // L-6: V-S10 now loads the shipped system symbol list. This test
  // binary runs from a temp CWD and its exe-adjacent paths do not
  // carry the list, so default TIEDIRECT_SYSTEM_SYMBOLS to the repo
  // copy (overwrite=0: an explicit setting wins, and §30's loader
  // tests unset/re-set it as needed).
  {
    fs::path repo = fixtures.parent_path().parent_path().parent_path();
    setenv("TIEDIRECT_SYSTEM_SYMBOLS",
           (repo / "src/runtime/system_symbols.txt").string().c_str(), 0);
  }

  // 1. CRC-32 known vector.
  {
    std::string s = "123456789";
    Check(Crc32Ieee(reinterpret_cast<const uint8_t*>(s.data()), s.size()) ==
              0xCBF43926u,
          "crc32: 123456789 -> 0xCBF43926");
    Check(Crc32Ieee(nullptr, 0) == 0, "crc32: empty -> 0");
  }

  // 2. BigUint arithmetic.
  {
    BigUint two(2), thousand(1000), mod_pow = two.ModPow(BigUint(10), thousand);
    Check(mod_pow == BigUint(24), "bignum: 2^10 mod 1000 == 24");
    BigUint inv;
    Check(BigUint::ModInverse(BigUint(3), BigUint(11), &inv) && inv == BigUint(4),
          "bignum: 3^-1 mod 11 == 4");
    BigUint q, r;
    BigUint(100).DivMod(BigUint(7), &q, &r);
    Check(q == BigUint(14) && r == BigUint(2), "bignum: 100 / 7 == 14 r 2");
    BigUint p = GeneratePrime(64);
    Check(p.BitLength() == 64 && IsProbablePrime(p, 20),
          "bignum: 64-bit probable prime");
  }

  // 3. RSA 1024-bit keygen + sign/verify + tamper.
  RsaKeyPair key1024;
  {
    Diagnostics d;
    Check(generate_rsa_key(1024, "tie-debug", "CN=TieDirect Debug, O=TieDirect",
                           &key1024, d),
          "rsa: generate 1024-bit key");
    std::vector<uint8_t> digest(32, 0xAB);
    std::vector<uint8_t> sig = rsa_sign_pkcs1_sha256(key1024, digest);
    Check(!sig.empty() && sig.size() == 128,
          "rsa: signature is 128 bytes for 1024-bit key");
    Check(rsa_verify_pkcs1_sha256(key1024.n, key1024.e, digest, sig),
          "rsa: verify passes");
    std::vector<uint8_t> bad_sig = sig;
    bad_sig[10] ^= 0xFF;
    Check(!rsa_verify_pkcs1_sha256(key1024.n, key1024.e, digest, bad_sig),
          "rsa: tampered signature fails");
    std::vector<uint8_t> bad_digest = digest;
    bad_digest[0] ^= 0x01;
    Check(!rsa_verify_pkcs1_sha256(key1024.n, key1024.e, bad_digest, sig),
          "rsa: wrong digest fails");
  }

  // 4. PKCS#7 build/parse round-trip.
  {
    Diagnostics d;
    std::vector<uint8_t> content = {'h', 'e', 'l', 'l', 'o'};
    std::vector<uint8_t> der = build_pkcs7_signed_data(content, key1024, d);
    Check(!der.empty(), "pkcs7: build");
    Pkcs7Parsed parsed;
    Check(parse_pkcs7_signed_data(der, &parsed) && parsed.ok,
          "pkcs7: parse");
    Check(parsed.content == content, "pkcs7: content round-trips");
    auto want_digest = sha256(content.data(), content.size());
    Check(parsed.message_digest ==
              std::vector<uint8_t>(want_digest.begin(), want_digest.end()),
          "pkcs7: messageDigest == SHA-256(content)");
    BigUint n, e;
    Check(parse_cert_pubkey(parsed.cert_der, &n, &e) &&
              n.Compare(key1024.n) == 0,
          "pkcs7: cert public key matches");
    auto attrs_digest = sha256(parsed.auth_attrs_set.data(),
                               parsed.auth_attrs_set.size());
    Check(rsa_verify_pkcs1_sha256(
              n, e,
              std::vector<uint8_t>(attrs_digest.begin(), attrs_digest.end()),
              parsed.signature),
          "pkcs7: signature verifies");
  }

  // 5. Keystore save/load round-trip.
  {
    Diagnostics d;
    std::string ks_path = (tmp / "debug.keystore").string();
    Check(save_keystore(ks_path, key1024, "pw123", d),
          "keystore: save");
    struct stat st {};
    Check(stat(ks_path.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600,
          "keystore: mode 0600");
    RsaKeyPair loaded;
    Diagnostics d2;
    Check(load_keystore(ks_path, "pw123", &loaded, d2) &&
              loaded.n.Compare(key1024.n) == 0 &&
              loaded.d.Compare(key1024.d) == 0,
          "keystore: load round-trips key");
    RsaKeyPair wrong;
    Diagnostics d3;
    Check(!load_keystore(ks_path, "wrong", &wrong, d3) &&
              HasCode(d3, "PKG-423"),
          "keystore: wrong password -> PKG-423");
    Check(key_fingerprint_hex(key1024).size() == 64,
          "keystore: fingerprint is 64 hex chars");
  }

  // 6. DEFLATE stored-block round-trip.
  {
    std::vector<uint8_t> empty;
    std::vector<uint8_t> one = {0x42};
    std::vector<uint8_t> big(70000);
    for (size_t i = 0; i < big.size(); ++i)
      big[i] = static_cast<uint8_t>(i * 7);
    auto rt = [](const std::vector<uint8_t>& in) {
      std::vector<uint8_t> enc = deflate_stored(in);
      std::vector<uint8_t> out;
      return inflate_stored_blocks(enc.data(), enc.size(), &out) &&
             out == in;
    };
    Check(rt(empty) && rt(one) && rt(big),
          "deflate: stored round-trip (0/1/70000 bytes)");
    std::vector<uint8_t> bad = {0x03, 0x00};  // BTYPE=01 (fixed Huffman)
    std::vector<uint8_t> out;
    Check(!inflate_stored_blocks(bad.data(), bad.size(), &out),
          "deflate: compressed block rejected");
  }

  // 7. ZIP assembly: order, fixed timestamp, .so alignment, parse-back.
  {
    Diagnostics d;
    std::vector<uint8_t> so_data(5000, 0x7F);
    std::vector<ZipEntrySpec> entries = {
        {"META-INF/MANIFEST.MF", {'x'}, 8, 1},
        {"lib/arm64-v8a/libapp.so", so_data, 0, 4096},
        {"AndroidManifest.xml", {'<', 'm', '/' , '>'}, 8, 1},
        {"res/drawable/icon.png", {'p', 'n', 'g'}, 8, 1},
    };
    std::vector<uint8_t> zip;
    Check(assemble_zip(entries, &zip, d), "zip: assemble");
    ZipCentralDirectory cd;
    Diagnostics d2;
    Check(parse_zip_central(zip, &cd, d2), "zip: parse back");
    Check(cd.entries.size() == 4 &&
              cd.entries[0].name == "AndroidManifest.xml" &&
              cd.entries[1].name == "res/drawable/icon.png" &&
              cd.entries[2].name == "lib/arm64-v8a/libapp.so" &&
              cd.entries[3].name == "META-INF/MANIFEST.MF",
          "zip: fixed §6.5 entry order");
    // Fixed DOS timestamp in every local header.
    bool fixed = true;
    for (const auto& e : cd.entries) {
      size_t lh = e.local_header_offset;
      uint16_t t = static_cast<uint16_t>(zip[lh + 10] |
                                         (zip[lh + 11] << 8));
      uint16_t dt = static_cast<uint16_t>(zip[lh + 12] |
                                          (zip[lh + 13] << 8));
      if (t != 0x0000 || dt != 0x0021) fixed = false;
    }
    Check(fixed, "zip: fixed 1980-01-01 timestamps");
    Check(cd.entries[2].data_offset % 4096 == 0,
          "zip: .so data offset page-aligned");
    // Duplicate names -> PKG-403.
    Diagnostics d3;
    std::vector<uint8_t> out2;
    std::vector<ZipEntrySpec> dup = {{"a.txt", {'1'}, 8, 1},
                                     {"a.txt", {'2'}, 8, 1}};
    Check(!assemble_zip(dup, &out2, d3) && HasCode(d3, "PKG-403"),
          "zip: duplicate name -> PKG-403");
  }

  // 8-10. Linking (needs the cross gcc driver).
  std::vector<uint8_t> app_so;
  std::vector<uint8_t> app_obj;  // hoisted: §20 re-links it with a JNI stub
  std::vector<uint8_t> seam_so;  // hoisted: §11/§17/§17b/§18/§20 need the
                                 // NDK-linked .so (V-S6 rejects host-gcc)
  {
    std::string app_c = (fixtures / "app.c").string();
    std::string rt_c = (fixtures / "td_runtime.c").string();
    std::string app_o = (tmp / "app.o").string();
    Check(CompileFixture(app_c, app_o), "link: compile app fixture");
    Check(ReadFileBytes(app_o, &app_obj), "link: read app .o");
    Check(elf_machine(app_obj) == 183, "link: app .o is AArch64");
    Check(elf_has_symbol(app_obj, "ANativeActivity_onCreate"),
          "link: app .o has root symbol");
    LinkerConfig cfg;
    cfg.runtime_c_path = rt_c;
    LinkOptions opts;
    Diagnostics d;
    app_so = link_objects({app_obj}, cfg, opts, d);
    Check(!app_so.empty() && !d.has_errors(), "link: .o -> .so");
    Check(elf_machine(app_so) == 183 &&
              elf_has_symbol(app_so, "ANativeActivity_onCreate"),
          "link: .so machine + root symbol");
    // Missing runtime path -> PKG-433.
    LinkerConfig bad_cfg;
    Diagnostics d2;
    Check(link_objects({app_obj}, bad_cfg, opts, d2).empty() &&
              HasCode(d2, "PKG-433"),
          "link: missing runtime -> PKG-433");
    // Driver seam with env runtime.
    setenv("TIEDIRECT_RUNTIME_C", rt_c.c_str(), 1);
    Diagnostics d3;
    seam_so = linkObjectsToSharedLibrary({app_obj}, opts, d3);
    Check(!seam_so.empty() && !d3.has_errors(),
          "link: driver seam links via env runtime");
    // D-INT-24：seam 链 APK .so 必须走 NDK clang（bionic）。断言
    // DT_NEEDED 只有 bionic 库名、无 libc.so.6，VERNEED 无 GLIBC_*。
    {
      std::vector<std::string> needed = elf_needed_libraries(seam_so);
      bool has_libc = false, has_glibc_so = false;
      for (const std::string& lib : needed) {
        if (lib == "libc.so") has_libc = true;
        if (lib == "libc.so.6") has_glibc_so = true;
      }
      Check(has_libc && !has_glibc_so,
            "link: NDK .so DT_NEEDED is bionic (libc.so, no libc.so.6)");
      bool has_glibc_ver = false;
      for (const std::string& name : elf_verneed_names(seam_so)) {
        if (name.rfind("GLIBC_", 0) == 0 || name == "libc.so.6")
          has_glibc_ver = true;
      }
      Check(!has_glibc_ver, "link: NDK .so has no GLIBC_* verneed");
    }
    // D-INT-24：同一批检测器必须能认出宿主 gcc 链出的 glibc .so
    //（本节上方的 app_so 即宿主 gcc 产物），否则检查是摆设。
    {
      std::vector<std::string> needed = elf_needed_libraries(app_so);
      bool has_glibc_so = false;
      for (const std::string& lib : needed)
        if (lib == "libc.so.6") has_glibc_so = true;
      Check(has_glibc_so,
            "link: detectors flag host-gcc .so (DT_NEEDED libc.so.6)");
      bool has_glibc_ver = false;
      for (const std::string& name : elf_verneed_names(app_so))
        if (name.rfind("GLIBC_", 0) == 0) has_glibc_ver = true;
      Check(has_glibc_ver,
            "link: detectors flag host-gcc .so (GLIBC_* verneed)");
    }
    // Seam without a runtime but with td_* undefined symbols -> PKG-433.
    unsetenv("TIEDIRECT_RUNTIME_C");
    Diagnostics d4;
    // (Run from a cwd without src/runtime/td_runtime.c.)
    Check(linkObjectsToSharedLibrary({app_obj}, opts, d4).empty() &&
              HasCode(d4, "PKG-433"),
          "link: seam without runtime -> PKG-433");
  }

  // 11. Full APK build + self-verify.
  std::vector<uint8_t> apk_bytes;
  {
    Check(!app_so.empty(), "apk: .so available from link step");
    ManifestDecl decl;
    decl.package_name = "com.example.test";
    decl.label = "测试";
    decl.min_sdk = 26;
    decl.target_sdk = 35;
    decl.capabilities = {"notify"};
    decl.so_name = "app";
    Diagnostics db;
    BindingTable icon_bindings = IconBindings();
    std::vector<uint8_t> axml = generate_manifest_axml(decl, icon_bindings, db);
    Check(!axml.empty() && !db.has_errors(), "apk: manifest generates");
    {
      // 清单串池改 UTF-8（图标修法后续）：生成清单的池 flags 须为
      // 0x100；随后 verify-apk 读此清单（read_axml 的 UTF-8 分支），
      // V-S1..V-S11 须过——这就是 UTF-8 池的 verify-apk 测试。
      uint32_t pool_flags =
          static_cast<uint32_t>(axml[24]) |
          (static_cast<uint32_t>(axml[25]) << 8) |
          (static_cast<uint32_t>(axml[26]) << 16) |
          (static_cast<uint32_t>(axml[27]) << 24);
      Check(axml.size() >= 28 && axml[8] == 0x01 && axml[9] == 0x00 &&
                pool_flags == 0x100,
            "apk: manifest string pool flags are 0x100 (UTF-8)");
    }
    SharedLibrary so;
    so.bytes = seam_so;  // W8: V-S6 rejects the host-gcc app_so (glibc)
    Diagnostics dp;
    Packaging packaging(so, decl, axml, dp);
    packaging.set_resources_arsc(IconArsc());  // D-INT-129
    packaging.set_resource_pool(IconPool());  // D-INT-129: res/ 图标文件源（C5 绑定表另走 set_bindings）
    SigningConfig signing;
    signing.project_dir = tmp.string();
    signing.key_bits = 1024;  // fast debug key for tests
    packaging.set_signing_config(signing);
    ApkFile apk = packaging.build_apk();
    for (const auto& item : dp.items())
      printf("  build diag %s: %s\n", item.code.c_str(),
             item.message.c_str());
    Check(!apk.bytes.empty() && !dp.has_errors(), "apk: build_apk succeeds");
    Check(apk.sha256 == sha256_hex(apk.bytes.data(), apk.bytes.size()),
          "apk: sha256 matches recomputation");
    {
      // Golden: the built APK's entry list (names in §6.5 order).
      Diagnostics dg;
      ZipCentralDirectory cdg;
      Check(parse_zip_central(apk.bytes, &cdg, dg),
            "apk: golden zip parses");
      std::string listing;
      for (const auto& e : cdg.entries) listing += e.name + "\n";
      std::ifstream gf(fs::path(__FILE__).parent_path() / "expected" /
                       "apk-entries.txt");
      std::string want((std::istreambuf_iterator<char>(gf)),
                       std::istreambuf_iterator<char>());
      Check(!want.empty() && listing == want,
            "apk: golden entry list matches");
    }
    Check(fs::exists(tmp / ".tie" / "debug.keystore"),
          "apk: debug keystore auto-created and reused");
    Diagnostics dv;
    VerifyResult vr = verify_apk_bytes(apk.bytes, dv);
    Check(vr.ok && vr.items.size() == 11, "apk: self-verify V-S1..V-S11 pass");
    apk_bytes = apk.bytes;
    // Rebuild: the debug key is reused, so the APK must be identical.
    Diagnostics dp2;
    Packaging packaging2(so, decl, axml, dp2);
    packaging2.set_resources_arsc(IconArsc());  // D-INT-129
    packaging2.set_resource_pool(IconPool());  // D-INT-129: 与首建一致
    packaging2.set_signing_config(signing);
    ApkFile apk2 = packaging2.build_apk();
    Check(apk2.bytes == apk.bytes, "apk: rebuild with reused key is identical");
    // D-INT-80: the PKG-432 root-symbol check follows the carrier.
    // The same .so (which has ANativeActivity_onCreate but no JNI
    // entry) must fail when the expected root is the Activity JNI
    // entry symbol.
    {
      Diagnostics dp3;
      Packaging packaging3(so, decl, axml, dp3);
      packaging3.set_signing_config(signing);
      packaging3.set_entry_symbol(
          "Java_com_example_myapp_TieDirectActivity_"
          "nativeOnActivityCreate");
      ApkFile apk3 = packaging3.build_apk();
      Check(apk3.bytes.empty() && HasCode(dp3, "PKG-432"),
            "apk: activity entry symbol missing -> PKG-432");
    }
  }

  // 11b. V-S10 (D-INT-58): .so 强未定义符号必须可解析。
  {
    // 坏 .so：引用一个不存在的强符号 td_（复现 D-INT-58 前的
    // webview/code-a 形态：虚表槽位目标无原生定义）。
    std::string undef_c = (fixtures / "app_undef.c").string();
    std::string undef_o = (tmp / "app_undef.o").string();
    Check(CompileFixture(undef_c, undef_o), "vs10: compile undef fixture");
    std::vector<uint8_t> undef_obj;
    Check(ReadFileBytes(undef_o, &undef_obj), "vs10: read undef .o");
    std::string rt_c = (fixtures / "td_runtime.c").string();
    LinkOptions undef_opts;
    setenv("TIEDIRECT_RUNTIME_C", rt_c.c_str(), 1);
    Diagnostics du;
    std::vector<uint8_t> bad_so =
        linkObjectsToSharedLibrary({undef_obj}, undef_opts, du);
    unsetenv("TIEDIRECT_RUNTIME_C");
    Check(!bad_so.empty() && !du.has_errors(), "vs10: link bad .so");
    // 强未定义符号检测器必须认出 td_，且不把弱未定义
    // (__td_js_method_count 等) 当作强符号。
    {
      std::vector<std::string> strong =
          elf_undefined_strong_symbols(bad_so);
      bool has_td = false, has_weak = false;
      for (const auto& s : strong) {
        if (s == "td_") has_td = true;
        if (s == "__td_js_method_count" || s == "__td_js_methods")
          has_weak = true;
      }
      Check(has_td && !has_weak,
            "vs10: strong-undef detector finds td_, skips weak undefs");
    }
    // 好 .so（seam_so）的强未定义符号不含 td_。
    {
      std::vector<std::string> strong =
          elf_undefined_strong_symbols(seam_so);
      bool has_td = false;
      for (const auto& s : strong)
        if (s == "td_") has_td = true;
      Check(!has_td, "vs10: good .so has no td_ strong undef");
    }
    auto build_apk_with_so = [&](const std::vector<uint8_t>& so_bytes,
                                 ApkFile* out, Diagnostics* d_out) {
      ManifestDecl decl;
      decl.package_name = "com.example.test";
      decl.label = "测试";
      decl.min_sdk = 26;
      decl.target_sdk = 35;
      decl.capabilities = {"notify"};
      decl.so_name = "app";
      Diagnostics db;
      BindingTable icon_bindings = IconBindings();
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, icon_bindings, db);
      if (axml.empty() || db.has_errors()) return false;
      SharedLibrary so;
      so.bytes = so_bytes;
      Diagnostics dp;
      Packaging packaging(so, decl, axml, dp);
      packaging.set_resources_arsc(IconArsc());  // D-INT-129
      packaging.set_resource_pool(IconPool());  // D-INT-129: res/ 图标文件源（C5 绑定表另走 set_bindings）
      SigningConfig signing;
      signing.project_dir = tmp.string();
      signing.key_bits = 1024;
      packaging.set_signing_config(signing);
      *out = packaging.build_apk();
      *d_out = dp;
      return !out->bytes.empty() && !dp.has_errors();
    };
    // 负向：坏 .so 的 APK 在自验 V-S10 处被拦下（PKG-454），build 失败。
    {
      ApkFile bad_apk;
      Diagnostics dpb;
      bool built = build_apk_with_so(bad_so, &bad_apk, &dpb);
      Check(!built && HasCode(dpb, "PKG-454"),
            "vs10: bad .so apk fails self-verify with PKG-454");
    }
    // 正向：第 11 节的好 APK 自验里 V-S10 通过且非跳过。
    {
      Diagnostics dv;
      VerifyResult vr = verify_apk_bytes(apk_bytes, dv);
      bool vs10_ok = false;
      for (const auto& item : vr.items)
        if (item.id == "V-S10" && item.passed && !item.skipped)
          vs10_ok = true;
      Check(vr.ok && vs10_ok, "vs10: good apk V-S10 passes (not skipped)");
    }
  }

  // 12. Tamper with the .so payload -> self-verify fails.
  {
    Check(!apk_bytes.empty(), "tamper: apk available");
    if (apk_bytes.empty()) {
      printf("packaging: %d/%d passed (aborted: no APK)\n",
             g_checks - g_failures, g_checks);
      return 1;
    }
    // Find the .so payload via the central directory and flip a byte.
    Diagnostics d;
    ZipCentralDirectory cd;
    Check(parse_zip_central(apk_bytes, &cd, d), "tamper: parse apk zip");
    const ZipCentralEntry* so_entry = nullptr;
    for (const auto& e : cd.entries)
      if (e.name == "lib/arm64-v8a/libapp.so") so_entry = &e;
    Check(so_entry != nullptr, "tamper: .so entry found");
    if (so_entry != nullptr) {
      std::vector<uint8_t> bad = apk_bytes;
      bad[so_entry->data_offset + 100] ^= 0xFF;
      Diagnostics dv;
      VerifyResult vr = verify_apk_bytes(bad, dv);
      Check(!vr.ok, "tamper: flipped .so byte fails self-verify");
      bool v1_failed = false;
      for (const auto& item : vr.items)
        if (item.id == "V-S1" && !item.passed) v1_failed = true;
      Check(v1_failed, "tamper: flipped .so byte fails V-S1");
    }
  }

  // 13. Tamper with the v2 signing block -> V-S2 fails.
  {
    size_t block_size = 0;
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> pairs;
    Check(find_apk_signing_block(apk_bytes, &block_size, &pairs),
          "tamper: signing block found");
    // Locate the v2 pair value inside the block and flip a byte in it.
    size_t eocd = 0;
    {
      // Recompute the block start from the EOCD.
      Diagnostics d;
      ZipCentralDirectory cd;
      parse_zip_central(apk_bytes, &cd, d);
      eocd = cd.eocd_offset;
    }
    uint32_t cd_offset = static_cast<uint32_t>(apk_bytes[eocd + 16]) |
                         (static_cast<uint32_t>(apk_bytes[eocd + 17]) << 8) |
                         (static_cast<uint32_t>(apk_bytes[eocd + 18]) << 16) |
                         (static_cast<uint32_t>(apk_bytes[eocd + 19]) << 24);
    size_t block_start = cd_offset - block_size;
    size_t v2_value_off = block_start + 8 + 8 + 4;  // size + pair len + id
    std::vector<uint8_t> bad = apk_bytes;
    bad[v2_value_off + 40] ^= 0xFF;
    Diagnostics dv;
    VerifyResult vr = verify_apk_bytes(bad, dv);
    bool v2_failed = false;
    for (const auto& item : vr.items)
      if (item.id == "V-S2" && !item.passed) v2_failed = true;
    Check(!vr.ok && v2_failed, "tamper: flipped v2 byte fails V-S2");
  }

  // 14. sign_apk determinism: same key + same input -> identical bytes.
  {
    ManifestDecl decl;
    decl.package_name = "com.example.test";
    decl.label = "测试";
    decl.min_sdk = 26;
    decl.target_sdk = 35;
    decl.capabilities = {"notify"};
    decl.so_name = "app";
    Diagnostics db;
    BindingTable icon_bindings = IconBindings();
    std::vector<uint8_t> axml = generate_manifest_axml(decl, icon_bindings, db);
    Check(!axml.empty(), "sign: manifest generates for determinism test");
    Diagnostics d;
    std::vector<ZipEntrySpec> entries = {
        {"AndroidManifest.xml", axml, 8, 1},
        {"resources.arsc", IconArsc(), 0, 1},
        {"lib/arm64-v8a/libapp.so", seam_so, 0, 4096},
    };
    // D-INT-129: 图标 PNG（V-S11 须它们在包内；STORED）。
    for (const IconFile& f : GenerateDefaultIcon())
      entries.push_back(ZipEntrySpec{"res/" + f.path, f.png, 0, 1});
    std::vector<uint8_t> unsigned_zip;
    Check(assemble_zip(entries, &unsigned_zip, d), "sign: assemble unsigned");
    Diagnostics d2;
    std::vector<uint8_t> signed1 = sign_apk(unsigned_zip, key1024, d2);
    Diagnostics d3;
    std::vector<uint8_t> signed2 = sign_apk(unsigned_zip, key1024, d3);
    Check(!signed1.empty() && signed1 == signed2,
          "sign: same key signs deterministically");
    Diagnostics dv;
    Check(verify_apk_bytes(signed1, dv).ok,
          "sign: deterministically signed apk verifies");
  }

  // 15. v2/v3 block values: Lp(signers sequence) + SPKI public key
  // (D-INT-17). Guards the layout Android requires: the old writer
  // emitted just Lp(signer) with the certificate as the public key,
  // which verify-apk wrongly accepted and Android rejects at install.
  {
    size_t block_size = 0;
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> pairs;
    Check(find_apk_signing_block(apk_bytes, &block_size, &pairs),
          "v23: signing block found");
    auto rd32 = [](const std::vector<uint8_t>& b, size_t off) {
      return static_cast<uint32_t>(b[off]) |
             (static_cast<uint32_t>(b[off + 1]) << 8) |
             (static_cast<uint32_t>(b[off + 2]) << 16) |
             (static_cast<uint32_t>(b[off + 3]) << 24);
    };
    for (uint32_t want_id : {0x7109871au, 0xf05368c0u}) {
      const std::vector<uint8_t>* value = nullptr;
      for (const auto& p : pairs)
        if (p.first == want_id) value = &p.second;
      Check(value != nullptr, "v23: block value present");
      if (value == nullptr) continue;
      bool is_v3 = want_id == 0xf05368c0u;
      // Outer Lp must cover exactly the whole value.
      uint32_t seq_len = rd32(*value, 0);
      Check(seq_len + 4 == value->size(), "v23: outer Lp covers value");
      // Inside: exactly one Lp(signer) covering exactly the sequence.
      uint32_t signer_len = rd32(*value, 4);
      Check(signer_len + 4 == seq_len, "v23: one signer fills sequence");
      size_t o = 8;  // signer content starts here
      uint32_t sd_len = rd32(*value, o);
      o += 4;
      size_t sd_start = o;
      o += sd_len;
      if (is_v3) {
        Check(rd32(*value, o) == 26, "v23: v3 minSdk 26");
        o += 4;
        Check(rd32(*value, o) == 0x7fffffffu, "v23: v3 maxSdk 0x7fffffff");
        o += 4;
      }
      uint32_t sigs_len = rd32(*value, o);
      // D-INT-18: the signature algorithm ID must be 0x0103 (PKCS#1 v1.5
      // + SHA-256); 0x0101 is RSASSA-PSS, which made Android verify the
      // PKCS#1 bytes as PSS and reject the APK.
      uint32_t sig_alg = rd32(*value, o + 8);
      Check(sig_alg == 0x0103, "v23: sig algorithm is PKCS#1-SHA256");
      o += 4 + sigs_len;
      uint32_t pub_len = rd32(*value, o);
      o += 4;
      Check(o + pub_len == 8 + signer_len, "v23: signer ends at pubkey");
      std::vector<uint8_t> pub(value->begin() + static_cast<long>(o),
                               value->begin() + static_cast<long>(o + pub_len));
      // The public key must be the cert's SPKI, not the certificate.
      uint32_t dg_len = rd32(*value, sd_start);
      // D-INT-18: the digest record's algorithm ID is the signature
      // algorithm ID, 0x0103 (PKCS#1 v1.5 + SHA-256), not 0x0101 (PSS).
      // signed_data: [digests_len][rec_len][algo][Lp digest]... so the
      // algo sits at sd_start + 8.
      Check(rd32(*value, sd_start + 8) == 0x0103,
            "v23: digest algorithm is PKCS#1-SHA256");
      size_t doff = sd_start + 4;
      uint32_t certs_len = rd32(*value, doff + dg_len);
      size_t coff = doff + dg_len + 4;
      (void)certs_len;
      uint32_t cert_len = rd32(*value, coff);
      std::vector<uint8_t> cert(
          value->begin() + static_cast<long>(coff + 4),
          value->begin() + static_cast<long>(coff + 4 + cert_len));
      packaging_detail::BigUint n, e;
      Check(parse_cert_pubkey(cert, &n, &e), "v23: cert pubkey parses");
      std::vector<uint8_t> spki = build_spki_der(n, e);
      Check(pub == spki, "v23: public key is the cert SPKI");
    }
  }

  // 16. sign_apk preserves classes.dex 4-byte alignment (D-INT-27).
  // The v1 rebuild used to restore alignment only for lib/ entries,
  // so the first APK with a DEX lost its alignment (PKG-446: classes.dex
  // must be 4-byte aligned). The unsigned ZIP has the dex aligned;
  // the signed APK must keep it, and the .so must stay page-aligned.
  {
    ManifestDecl decl;
    decl.package_name = "com.example.test";
    decl.label = "测试";
    decl.min_sdk = 26;
    decl.target_sdk = 35;
    decl.capabilities = {"notify"};
    decl.so_name = "app";
    Diagnostics db;
    BindingTable icon_bindings = IconBindings();
    std::vector<uint8_t> axml = generate_manifest_axml(decl, icon_bindings, db);
    Check(!axml.empty(), "dexalign: manifest generates");
    std::vector<uint8_t> dex(448, 0);  // size only; content irrelevant here
    Diagnostics d;
    std::vector<ZipEntrySpec> entries = {
        {"AndroidManifest.xml", axml, 8, 1},
        {"lib/arm64-v8a/libapp.so", app_so, 0, 4096},
        {"classes.dex", dex, 0, 4},
    };
    std::vector<uint8_t> unsigned_zip;
    Check(assemble_zip(entries, &unsigned_zip, d), "dexalign: assemble unsigned");
    Diagnostics dv0;
    ZipCentralDirectory cdu;
    Check(parse_zip_central(unsigned_zip, &cdu, dv0),
          "dexalign: unsigned parses");
    size_t dex_off_u = 0;
    for (const auto& e : cdu.entries)
      if (e.name == "classes.dex") dex_off_u = e.data_offset;
    Check(dex_off_u % 4 == 0, "dexalign: unsigned dex is 4-aligned");
    Diagnostics d2;
    std::vector<uint8_t> signed_apk = sign_apk(unsigned_zip, key1024, d2);
    Check(!signed_apk.empty(), "dexalign: sign succeeds");
    Diagnostics dv;
    ZipCentralDirectory cd;
    Check(parse_zip_central(signed_apk, &cd, dv), "dexalign: signed parses");
    size_t dex_off = 0, so_off = 0;
    for (const auto& e : cd.entries) {
      if (e.name == "classes.dex") dex_off = e.data_offset;
      if (e.name == "lib/arm64-v8a/libapp.so") so_off = e.data_offset;
    }
    Check(dex_off != 0 && dex_off % 4 == 0,
          "dexalign: signed dex stays 4-aligned");
    Check(so_off != 0 && so_off % 4096 == 0,
          "dexalign: signed .so stays page-aligned");
  }

  // 17. Packaging with DEX bytes (stage-2 integration): set_dex_bytes
  // writes classes.dex (STORED, 4-byte aligned) and the C9 check
  // (MFT-342) requires hasCode/DEX consistency both ways. The DEX is
  // real (emitted from a hand-built CarrierSet, W8): the 448-zero-byte
  // fake no longer passes V-S7 structural verification.
  {
    std::vector<uint8_t> dex =
        MakeTestDex("com/example/test/TieDirectActivity", "");
    Check(!dex.empty(), "dexapk: real DEX emits");
    auto build_with_dex = [&](bool has_code, bool give_dex,
                              Diagnostics* out_diags) {
      ManifestDecl decl;
      decl.package_name = "com.example.test";
      decl.label = "测试";
      decl.min_sdk = 26;
      decl.target_sdk = 35;
      decl.capabilities = {"notify"};
      decl.so_name = "app";
      decl.has_code = has_code;
      Diagnostics db;
      BindingTable icon_bindings = IconBindings();
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, icon_bindings, db);
      if (axml.empty() || db.has_errors()) return ApkFile{};
      SharedLibrary so;
      so.bytes = seam_so;  // W8: V-S6 rejects the host-gcc app_so
      Packaging packaging(so, decl, axml, *out_diags);
      packaging.set_resources_arsc(IconArsc());  // D-INT-129
      packaging.set_resource_pool(IconPool());  // D-INT-129: res/ 图标文件源（C5 绑定表另走 set_bindings）
      SigningConfig signing;
      signing.project_dir = tmp.string();
      signing.key_bits = 1024;  // fast debug key for tests
      packaging.set_signing_config(signing);
      if (give_dex) packaging.set_dex_bytes(dex);
      return packaging.build_apk();
    };
    Diagnostics dp;
    ApkFile dex_apk = build_with_dex(true, true, &dp);
    Check(!dex_apk.bytes.empty() && !dp.has_errors(),
          "dexapk: build with dex + hasCode=true succeeds");
    if (!dex_apk.bytes.empty()) {
      Diagnostics dv;
      ZipCentralDirectory cd;
      Check(parse_zip_central(dex_apk.bytes, &cd, dv),
            "dexapk: apk parses");
      const ZipCentralEntry* dex_entry = nullptr;
      for (const auto& e : cd.entries)
        if (e.name == "classes.dex") dex_entry = &e;
      Check(dex_entry != nullptr, "dexapk: classes.dex present");
      if (dex_entry != nullptr) {
        Check(dex_entry->method == 0, "dexapk: classes.dex is STORED");
        Check(dex_entry->data_offset % 4 == 0,
              "dexapk: classes.dex is 4-aligned");
        Check(dex_entry->uncompressed_size == dex.size(),
              "dexapk: classes.dex size matches");
      }
      Diagnostics dv2;
      VerifyResult vr = verify_apk_bytes(dex_apk.bytes, dv2);
      Check(vr.ok && vr.items.size() == 11,
            "dexapk: self-verify V-S1..V-S11 pass");
      Diagnostics dp2;
      ApkFile dex_apk2 = build_with_dex(true, true, &dp2);
      Check(dex_apk2.bytes == dex_apk.bytes,
            "dexapk: rebuild with dex is identical");
    }
    // C9 negative controls (MFT-342 both ways).
    Diagnostics dp3;
    ApkFile bad1 = build_with_dex(false, true, &dp3);
    Check(bad1.bytes.empty() && HasCode(dp3, "MFT-342"),
          "dexapk: dex + hasCode=false -> MFT-342");
    Diagnostics dp4;
    ApkFile bad2 = build_with_dex(true, false, &dp4);
    Check(bad2.bytes.empty() && HasCode(dp4, "MFT-342"),
          "dexapk: hasCode=true + no dex -> MFT-342");

    // 17b. V-S5 accepts only the two main-activity shapes (W5, P2-3):
    // rename the carrier activity to an arbitrary class and the APK
    // must fail V-S5 — and only V-S5, because the signatures are
    // computed over the renamed manifest (signing happens after the
    // rename), so V-S1..V-S4 still pass.
    {
      ManifestDecl decl;
      decl.package_name = "com.example.test";
      decl.label = "测试";
      decl.min_sdk = 26;
      decl.target_sdk = 35;
      decl.capabilities = {"notify"};
      decl.so_name = "app";
      decl.has_code = true;
      Diagnostics db;
      BindingTable icon_bindings = IconBindings();
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, icon_bindings, db);
      Check(!axml.empty() && !db.has_errors(),
            "v-s5: carrier manifest generates");
      AxmlElement root;
      Diagnostics dr;
      Check(read_axml(axml, &root, dr), "v-s5: carrier manifest parses");
      bool renamed = false;
      for (auto& app : root.children) {
        if (app.name != "application") continue;
        for (auto& act : app.children) {
          if (act.name != "activity") continue;
          for (auto& attr : act.attrs) {
            if (attr.ns_uri == kAndroidNamespace && attr.name == "name") {
              attr.value = "com.example.test.OtherActivity";
              renamed = true;
            }
          }
        }
      }
      Check(renamed, "v-s5: carrier activity renamed");
      std::vector<uint8_t> tampered;
      Diagnostics dw;
      Check(write_axml(root, &tampered, dw),
            "v-s5: renamed manifest serializes");
      if (!tampered.empty()) {
        Diagnostics d;
        std::vector<ZipEntrySpec> entries = {
            {"AndroidManifest.xml", tampered, 8, 1},
            {"lib/arm64-v8a/libapp.so", seam_so, 0, 4096},
            {"classes.dex", dex, 0, 4},
        };
        std::vector<uint8_t> unsigned_zip;
        Check(assemble_zip(entries, &unsigned_zip, d),
              "v-s5: assemble renamed apk");
        Diagnostics d2;
        std::vector<uint8_t> signed_apk = sign_apk(unsigned_zip, key1024, d2);
        Check(!signed_apk.empty(), "v-s5: sign renamed apk");
        if (!signed_apk.empty()) {
          Diagnostics dv;
          VerifyResult vr = verify_apk_bytes(signed_apk, dv);
          bool v5_failed = false;
          std::string v5_detail;
          for (const auto& item : vr.items)
            if (item.id == "V-S5" && !item.passed) {
              v5_failed = true;
              v5_detail = item.detail;
            }
          Check(!vr.ok && v5_failed,
                "v-s5: arbitrary main activity fails V-S5");
          // Wording is the migrated CLI's (old cmd_verify_apk.cpp),
          // not the stage-1 packaging text ("缺少 MAIN/LAUNCHER…").
          Check(v5_detail == "主 Activity 缺失（无 MAIN + LAUNCHER 的 activity）",
                "v-s5: failure reason is the missing main activity");
        }
      }
    }
  }

  // 18. --no-sign (W8, S2-N29): SigningConfig.sign=false skips
  // v1+v2+v3, creates no key material, and the self-verify skips
  // V-S1..V-S3 while the other items still pass.
  {
    fs::path ns_dir = tmp / "nosign";
    fs::create_directories(ns_dir);
    ManifestDecl decl;
    decl.package_name = "com.example.test";
    decl.label = "测试";
    decl.min_sdk = 26;
    decl.target_sdk = 35;
    decl.capabilities = {"notify"};
    decl.so_name = "app";
    Diagnostics db;
    BindingTable icon_bindings = IconBindings();
    std::vector<uint8_t> axml =
        generate_manifest_axml(decl, icon_bindings, db);
    Check(!axml.empty() && !db.has_errors(), "nosign: manifest generates");
    SharedLibrary so;
    so.bytes = seam_so;
    Diagnostics dp;
    Packaging packaging(so, decl, axml, dp);
    packaging.set_resources_arsc(IconArsc());  // D-INT-129
    packaging.set_resource_pool(IconPool());  // D-INT-129: res/ 图标文件源（C5 绑定表另走 set_bindings）
    SigningConfig signing;
    signing.project_dir = ns_dir.string();
    signing.sign = false;
    packaging.set_signing_config(signing);
    ApkFile apk = packaging.build_apk();
    Check(!apk.bytes.empty() && !dp.has_errors(),
          "nosign: unsigned build succeeds");
    Check(!fs::exists(ns_dir / ".tie" / "debug.keystore"),
          "nosign: no debug keystore created");
    if (!apk.bytes.empty()) {
      Diagnostics dg;
      ZipCentralDirectory cd;
      Check(parse_zip_central(apk.bytes, &cd, dg), "nosign: apk parses");
      bool has_meta = false;
      for (const auto& e : cd.entries)
        if (e.name.rfind("META-INF/", 0) == 0) has_meta = true;
      size_t block_size = 0;
      std::vector<std::pair<uint32_t, std::vector<uint8_t>>> pairs;
      bool has_block =
          find_apk_signing_block(apk.bytes, &block_size, &pairs);
      Check(!has_meta, "nosign: no META-INF entries");
      Check(!has_block, "nosign: no APK Signing Block");
      Diagnostics dv;
      VerifyResult vr = verify_apk_bytes(apk.bytes, dv);
      bool skips = vr.ok && vr.items.size() == 11;
      for (const auto& item : vr.items) {
        if (item.id == "V-S1" || item.id == "V-S2" || item.id == "V-S3")
          skips = skips && item.skipped;
      }
      Check(skips, "nosign: self-verify skips V-S1..V-S3, rest pass");
    }
  }

  // 19. v1 RSA verification (W8, S2-N31 / PKG-449): flipping a byte
  // late in the .RSA payload breaks the RSA signature (PKG-449);
  // flipping a byte inside the .SF's stored manifest digest breaks
  // the digest stage (PKG-441, not 449).
  {
    Check(!apk_bytes.empty(), "rsa449: apk available");
    if (!apk_bytes.empty()) {
      Diagnostics d;
      ZipCentralDirectory cd;
      Check(parse_zip_central(apk_bytes, &cd, d), "rsa449: parse apk zip");
      const ZipCentralEntry* rsa_entry = nullptr;
      const ZipCentralEntry* sf_entry = nullptr;
      for (const auto& e : cd.entries) {
        // Names come from the key alias (JarAlias: "tie-debug" ->
        // "TIE-DEBUG"), so match by suffix, not by a fixed name.
        auto has_suffix = [&e](const char* suf) {
          size_t n = std::strlen(suf);
          return e.name.size() >= n &&
                 e.name.compare(e.name.size() - n, n, suf) == 0;
        };
        if (e.name.rfind("META-INF/", 0) == 0 && has_suffix(".RSA"))
          rsa_entry = &e;
        if (e.name.rfind("META-INF/", 0) == 0 && has_suffix(".SF"))
          sf_entry = &e;
      }
      Check(rsa_entry != nullptr, "rsa449: .RSA entry found");
      Check(sf_entry != nullptr, "rsa449: .SF entry found");
      if (rsa_entry != nullptr) {
        // Last byte of the .RSA DER = tail of the signature OCTET
        // STRING: structure stays valid, the RSA check must fail.
        std::vector<uint8_t> bad = apk_bytes;
        bad[rsa_entry->data_offset + rsa_entry->uncompressed_size - 1] ^=
            0xFF;
        Diagnostics dv;
        VerifyResult vr = verify_apk_bytes(bad, dv);
        bool v1_449 = false;
        for (const auto& item : vr.items)
          if (item.id == "V-S1" && !item.passed &&
              item.fail_code == "PKG-449")
            v1_449 = true;
        Check(!vr.ok && v1_449,
              "rsa449: flipped .RSA tail fails V-S1/PKG-449");
        Check(HasCode(dv, "PKG-449"), "rsa449: diagnostic is PKG-449");
      }
      if (sf_entry != nullptr) {
        // Flip a byte inside the .SF's stored SHA-256-Digest-Manifest
        // value: the digest stage must fail with PKG-441.
        std::vector<uint8_t> bad = apk_bytes;
        const std::string marker = "SHA-256-Digest-Manifest: ";
        size_t at = 0;
        bool found = false;
        size_t sf_end = sf_entry->data_offset + sf_entry->uncompressed_size;
        for (size_t i = sf_entry->data_offset;
             i + marker.size() + 4 < sf_end; ++i) {
          if (std::memcmp(bad.data() + i, marker.data(), marker.size()) ==
              0) {
            at = i + marker.size() + 4;  // inside the base64 value
            found = true;
            break;
          }
        }
        Check(found, "rsa449: .SF manifest digest located");
        if (found) {
          bad[at] ^= 0xFF;
          Diagnostics dv;
          VerifyResult vr = verify_apk_bytes(bad, dv);
          bool v1_441 = false;
          for (const auto& item : vr.items)
            if (item.id == "V-S1" && !item.passed &&
                item.fail_code == "PKG-441")
              v1_441 = true;
          Check(!vr.ok && v1_441,
                "rsa449: flipped .SF digest fails V-S1/PKG-441");
        }
      }
    }
  }

  // 20. V-S7 PKG-448 (W8, §2.3): a DEX native method without its JNI
  // export in the main .so fails the build; with the export it passes.
  {
    std::vector<uint8_t> dex =
        MakeTestDex("com/example/test/TieDirectActivity", "nativeHello");
    Check(!dex.empty(), "pkg448: native DEX emits");
    auto build_with_native_dex = [&](const std::vector<uint8_t>& so_bytes,
                                     Diagnostics* out_diags) {
      ManifestDecl decl;
      decl.package_name = "com.example.test";
      decl.label = "测试";
      decl.min_sdk = 26;
      decl.target_sdk = 35;
      decl.capabilities = {"notify"};
      decl.so_name = "app";
      decl.has_code = true;
      Diagnostics db;
      BindingTable icon_bindings = IconBindings();
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, icon_bindings, db);
      if (axml.empty() || db.has_errors()) return ApkFile{};
      SharedLibrary so;
      so.bytes = so_bytes;
      Packaging packaging(so, decl, axml, *out_diags);
      packaging.set_resources_arsc(IconArsc());  // D-INT-129
      packaging.set_resource_pool(IconPool());  // D-INT-129: res/ 图标文件源（C5 绑定表另走 set_bindings）
      SigningConfig signing;
      signing.project_dir = tmp.string();
      signing.key_bits = 1024;  // fast debug key for tests
      packaging.set_signing_config(signing);
      packaging.set_dex_bytes(dex);
      return packaging.build_apk();
    };
    Diagnostics dp;
    ApkFile bad = build_with_native_dex(seam_so, &dp);
    Check(bad.bytes.empty() && HasCode(dp, "PKG-448"),
          "pkg448: native method without JNI export -> PKG-448");
    // Positive control: link a .o defining the JNI export through
    // the NDK seam, then the same DEX builds fine.
    std::string jni_c = (tmp / "jni.c").string();
    {
      std::ofstream f(jni_c);
      f << "void Java_com_example_test_TieDirectActivity_nativeHello(void) "
           "{}\n";
    }
    std::string jni_o = (tmp / "jni.o").string();
    Check(CompileFixture(jni_c, jni_o), "pkg448: compile JNI stub");
    std::vector<uint8_t> jni_obj;
    Check(ReadFileBytes(jni_o, &jni_obj), "pkg448: read JNI .o");
    setenv("TIEDIRECT_RUNTIME_C",
           (fixtures / "td_runtime.c").string().c_str(), 1);
    Diagnostics d3;
    LinkOptions opts;
    std::vector<uint8_t> jni_so =
        linkObjectsToSharedLibrary({app_obj, jni_obj}, opts, d3);
    unsetenv("TIEDIRECT_RUNTIME_C");
    Check(!jni_so.empty() && !d3.has_errors(),
          "pkg448: NDK .so with JNI export links");
    Check(elf_has_symbol(
              jni_so,
              "Java_com_example_test_TieDirectActivity_nativeHello"),
          "pkg448: .so exports the JNI symbol");
    Diagnostics dp2;
    ApkFile good = build_with_native_dex(jni_so, &dp2);
    Check(!good.bytes.empty() && !dp2.has_errors(),
          "pkg448: native method with JNI export builds");
  }

  // 21. C4/C5 wiring through Packaging setters (stage-2 integration,
  // W7): the driver passes carrier binary names (dex_classes), project
  // class names, and the bindings table; C4/C5 then run instead of
  // skipping. Unset inputs keep the skip contract (never a silent pass).
  {
    std::vector<uint8_t> dex =
        MakeTestDex("com/example/test/TieDirectActivity", "");
    Check(!dex.empty(), "c45: real DEX emits");
    auto build_with_c45 = [&](std::vector<std::string> carrier_classes,
                              std::vector<std::string> dex_classes,
                              std::vector<std::string> project_classes,
                              std::vector<ManifestComponent> components,
                              bool wire_c45, Diagnostics* out_diags) {
      ManifestDecl decl;
      decl.package_name = "com.example.test";
      decl.label = "测试";
      decl.min_sdk = 26;
      decl.target_sdk = 35;
      decl.capabilities = {"notify"};
      decl.so_name = "app";
      decl.has_code = true;
      decl.carrier_classes = std::move(carrier_classes);
      decl.components = std::move(components);
      Diagnostics db;
      BindingTable icon_bindings = IconBindings();
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, icon_bindings, db);
      if (axml.empty() || db.has_errors()) return ApkFile{};
      SharedLibrary so;
      so.bytes = seam_so;
      Packaging packaging(so, decl, axml, *out_diags);
      packaging.set_resources_arsc(IconArsc());  // D-INT-129
      packaging.set_resource_pool(IconPool());  // D-INT-129: res/ 图标文件源
      SigningConfig signing;
      signing.project_dir = tmp.string();
      signing.key_bits = 1024;
      packaging.set_signing_config(signing);
      packaging.set_dex_bytes(dex);
      if (wire_c45) {
        packaging.set_dex_classes(std::move(dex_classes));
        packaging.set_project_classes(std::move(project_classes));
        // D-INT-129: C5 绑定表只在 C4/C5 输入接通时挂（skip 契约）；
        // res/ 池在上面已无条件挂。
        packaging.set_bindings(&icon_bindings);
      }
      return packaging.build_apk();
    };
    ManifestComponent window_comp;
    window_comp.kind = "activity";
    window_comp.name = "com.example.test.主窗口";
    // C4 + C5 pass: carrier in DEX, component points at a project class.
    {
      Diagnostics dp;
      ApkFile apk = build_with_c45(
          {"com/example/test/TieDirectActivity"},
          {"com/example/test/TieDirectActivity"},
          {"com.example.test.主窗口"}, {window_comp}, true, &dp);
      Check(!apk.bytes.empty() && !dp.has_errors(),
            "c45: carrier in dex + component at project class builds");
    }
    // C4 fails: carrier declared but the DEX class list is empty.
    {
      Diagnostics dp;
      ApkFile apk = build_with_c45(
          {"com/example/test/TieDirectActivity"}, {},
          {"com.example.test.主窗口"}, {window_comp}, true, &dp);
      Check(apk.bytes.empty() && HasCode(dp, "MFT-341"),
            "c45: carrier missing from dex -> MFT-341");
    }
    // C5 fails: component points at a class in no table.
    {
      ManifestComponent dangling;
      dangling.kind = "activity";
      dangling.name = "com.example.test.不存在";
      Diagnostics dp;
      ApkFile apk = build_with_c45(
          {"com/example/test/TieDirectActivity"},
          {"com/example/test/TieDirectActivity"},
          {"com.example.test.主窗口"}, {dangling}, true, &dp);
      Check(apk.bytes.empty() && HasCode(dp, "MFT-341"),
            "c45: component at unknown class -> MFT-341");
    }
    // Skip contract: without the setters C4/C5 record skips and the
    // build still succeeds (never a silent pass, never a false error).
    {
      Diagnostics dp;
      ApkFile apk = build_with_c45(
          {"com/example/test/TieDirectActivity"},
          {"com/example/test/TieDirectActivity"},
          {"com.example.test.主窗口"}, {window_comp}, false, &dp);
      Check(!apk.bytes.empty() && !dp.has_errors(),
            "c45: unwired inputs skip C4/C5 and build");
    }
  }

  // 22. ZIP UTF-8 flag for non-ASCII entry names (D-INT-39): the
  // permission-demo .so was lib权限演示.so; the flag (bit 11) is
  // required by the ZIP spec for non-ASCII names. D-INT-40
  // correction: the CP437-misread mechanism once written here is
  // falsified (device `ls` showed no lib/ dir at all — the installer
  // skips non-ASCII .so entries entirely); the flag check stays as
  // spec-correct defense, and the .so name itself must be ASCII
  // (V-S8, §23).
  std::vector<uint8_t> cn_apk;
  {
    // 22a. assemble_zip sets bit 11 in the local header and the
    // central directory of every entry (ASCII names decode the same
    // either way, so all entries carry it).
    std::vector<uint8_t> so_data(5000, 0x7F);
    std::vector<ZipEntrySpec> entries = {
        {"AndroidManifest.xml", {'<', 'm', '/', '>'}, 8, 1},
        {"lib/arm64-v8a/lib权限演示.so", so_data, 0, 4096},
        {"classes.dex", {'d', 'e', 'x'}, 0, 4},
    };
    std::vector<uint8_t> zip;
    Diagnostics d;
    Check(assemble_zip(entries, &zip, d), "utf8flag: assemble");
    ZipCentralDirectory cd;
    Diagnostics d2;
    Check(parse_zip_central(zip, &cd, d2), "utf8flag: parse back");
    bool all_utf8 = true;
    bool name_ok = false;
    for (const auto& e : cd.entries) {
      if ((e.flags & 0x0800) == 0 || (e.local_flags & 0x0800) == 0)
        all_utf8 = false;
      if (e.name == "lib/arm64-v8a/lib权限演示.so") name_ok = true;
    }
    Check(all_utf8,
          "utf8flag: bit 11 set in local + central of every entry");
    Check(name_ok, "utf8flag: Chinese .so name bytes round-trip");
    // Local-header flags read straight off the bytes (not via the
    // parser): the writer and the parser must not share one misread.
    bool lh_raw_ok = true;
    for (const auto& e : cd.entries) {
      size_t lh = e.local_header_offset;
      uint16_t f =
          static_cast<uint16_t>(zip[lh + 6] | (zip[lh + 7] << 8));
      if (f != 0x0800) lh_raw_ok = false;
    }
    Check(lh_raw_ok, "utf8flag: local header flags are 0x0800 on disk");
  }
  {
    // 22b. Fixture APK with a Chinese so_name, built BELOW the
    // Packaging self-verify gate (assemble_zip + sign_apk directly):
    // manifest lib_name is 权限演示, the .so entry is
    // lib权限演示.so, flags set in both headers. D-INT-40: the
    // self-verify must now FAIL on the new V-S8 (the installer skips
    // non-ASCII .so entries entirely), while V-S4/V-S5 still pass
    // (the flags are set). Packaging::build_apk would refuse this
    // input outright (see §23b); the fixture exists so §22c can still
    // tamper-test the flag checks.
    ManifestDecl decl;
    decl.package_name = "com.example.test";
    decl.label = "权限演示";
    decl.min_sdk = 26;
    decl.target_sdk = 35;
    decl.capabilities = {"notify"};
    decl.so_name = "权限演示";
    Diagnostics db;
    BindingTable icon_bindings = IconBindings();
    std::vector<uint8_t> axml =
        generate_manifest_axml(decl, icon_bindings, db);
    Check(!axml.empty() && !db.has_errors(),
          "utf8flag: manifest generates");
    std::vector<ZipEntrySpec> entries = {
        {"AndroidManifest.xml", axml, 8, 1},
        {"lib/arm64-v8a/lib权限演示.so", seam_so, 0, 4096},
    };
    std::vector<uint8_t> unsigned_zip;
    Diagnostics dz;
    Check(assemble_zip(entries, &unsigned_zip, dz),
          "utf8flag: fixture assembles");
    RsaKeyPair fixture_key;
    Diagnostics dk;
    Check(generate_rsa_key(1024, "tie-debug",
                           "CN=TieDirect Debug, O=TieDirect", &fixture_key,
                           dk),
          "utf8flag: fixture key generates");
    Diagnostics ds;
    std::vector<uint8_t> signed_apk =
        sign_apk(unsigned_zip, fixture_key, ds);
    Check(!signed_apk.empty() && !ds.has_errors(),
          "utf8flag: fixture signs");
    if (!signed_apk.empty()) {
      cn_apk = signed_apk;
      Diagnostics dv;
      VerifyResult vr = verify_apk_bytes(signed_apk, dv);
      Check(vr.items.size() == 11, "utf8flag: self-verify has 11 items");
      bool vs8_failed = false, vs4_ok = false, vs5_ok = false;
      for (const auto& item : vr.items) {
        if (item.id == "V-S8" && !item.passed) vs8_failed = true;
        if (item.id == "V-S4" && item.passed) vs4_ok = true;
        if (item.id == "V-S5" && item.passed) vs5_ok = true;
      }
      Check(!vr.ok && vs8_failed,
            "utf8flag: Chinese .so name fails V-S8 (D-INT-40)");
      Check(vs4_ok, "utf8flag: flags set, V-S4 still passes");
      Check(vs5_ok, "utf8flag: flags set, V-S5 still passes");
      Diagnostics dg;
      ZipCentralDirectory cdg;
      Check(parse_zip_central(signed_apk, &cdg, dg),
            "utf8flag: apk parses");
      const ZipCentralEntry* so_entry = nullptr;
      for (const auto& e : cdg.entries)
        if (e.name == "lib/arm64-v8a/lib权限演示.so") so_entry = &e;
      Check(so_entry != nullptr, "utf8flag: Chinese .so entry present");
      if (so_entry != nullptr)
        Check((so_entry->flags & 0x0800) != 0 &&
                  (so_entry->local_flags & 0x0800) != 0,
              "utf8flag: built .so entry has bit 11 in both headers");
    }
  }
  {
    // 22c. Clearing bit 11 must fail self-verify: both headers, and
    // each header alone (the verifier requires both).
    Check(!cn_apk.empty(), "utf8flag: apk available for tamper");
    auto cd_record_offset = [&](const std::vector<uint8_t>& bytes,
                                const std::string& name) {
      Diagnostics dg;
      ZipCentralDirectory cdg;
      if (!parse_zip_central(bytes, &cdg, dg))
        return static_cast<size_t>(-1);
      size_t p = cdg.cd_offset;
      for (const auto& e : cdg.entries) {
        if (e.name == name) return p;
        uint16_t nl = static_cast<uint16_t>(bytes[p + 28] |
                                            (bytes[p + 29] << 8));
        uint16_t xl = static_cast<uint16_t>(bytes[p + 30] |
                                            (bytes[p + 31] << 8));
        uint16_t cl = static_cast<uint16_t>(bytes[p + 32] |
                                            (bytes[p + 33] << 8));
        p += 46 + nl + xl + cl;
      }
      return static_cast<size_t>(-1);
    };
    // Clear bit 11 (0x0800: high flag byte &= 0xF7) in the chosen
    // header(s) of the Chinese .so entry; returns a copy.
    auto clear_utf8 = [&](std::vector<uint8_t> bytes, bool local,
                          bool central) {
      Diagnostics dg;
      ZipCentralDirectory cdg;
      if (!parse_zip_central(bytes, &cdg, dg)) return bytes;
      for (const auto& e : cdg.entries) {
        if (e.name != "lib/arm64-v8a/lib权限演示.so") continue;
        if (local) bytes[e.local_header_offset + 7] &= 0xF7;
        if (central) {
          size_t rec = cd_record_offset(bytes, e.name);
          if (rec != static_cast<size_t>(-1)) bytes[rec + 9] &= 0xF7;
        }
      }
      return bytes;
    };
    auto item_failed = [&](const VerifyResult& vr,
                           const std::string& id) {
      for (const auto& item : vr.items)
        if (item.id == id && !item.passed) return true;
      return false;
    };
    if (!cn_apk.empty()) {
      // Both headers cleared -> V-S4 and V-S5 fail.
      {
        std::vector<uint8_t> bad = clear_utf8(cn_apk, true, true);
        Diagnostics dv;
        VerifyResult vr = verify_apk_bytes(bad, dv);
        Check(!vr.ok, "utf8flag: both flags cleared fails self-verify");
        Check(item_failed(vr, "V-S4"),
              "utf8flag: both cleared fails V-S4");
        Check(item_failed(vr, "V-S5"),
              "utf8flag: both cleared fails V-S5");
      }
      // Local header only -> V-S4 fails (central alone is not enough).
      {
        std::vector<uint8_t> bad = clear_utf8(cn_apk, true, false);
        Diagnostics dv;
        VerifyResult vr = verify_apk_bytes(bad, dv);
        Check(!vr.ok && item_failed(vr, "V-S4"),
              "utf8flag: local flag cleared fails V-S4");
      }
      // Central directory only -> V-S4 fails (local alone is not enough).
      {
        std::vector<uint8_t> bad = clear_utf8(cn_apk, false, true);
        Diagnostics dv;
        VerifyResult vr = verify_apk_bytes(bad, dv);
        Check(!vr.ok && item_failed(vr, "V-S4"),
              "utf8flag: central flag cleared fails V-S4");
      }
    }
  }

  // 23. ASCII .so base name (D-INT-40): a Chinese label must not leak
  // into the .so entry name or lib_name — the Android 16 installer
  // skips non-ASCII .so entries entirely (device `ls`: no lib/ dir).
  {
    // 23a. Full APK, package com.example.permissiondemo, label
    // 权限演示, so_name permissiondemo (what deriveAsciiSoName
    // returns for this package): builds, self-verify passes with
    // 8 items, .so entry is lib/arm64-v8a/libpermissiondemo.so,
    // AXML lib_name is permissiondemo, label stays 权限演示.
    ManifestDecl decl;
    decl.package_name = "com.example.permissiondemo";
    decl.label = "权限演示";
    decl.min_sdk = 26;
    decl.target_sdk = 35;
    decl.capabilities = {"notify"};
    decl.so_name = "permissiondemo";
    Diagnostics db;
    BindingTable icon_bindings = IconBindings();
    std::vector<uint8_t> axml =
        generate_manifest_axml(decl, icon_bindings, db);
    Check(!axml.empty() && !db.has_errors(),
          "asciiso: manifest generates");
    // AXML round-trip on the exact bytes that go into the APK:
    // lib_name is permissiondemo, label stays 权限演示 (only the
    // internal library name is ASCII).
    {
      AxmlElement root;
      Diagnostics da;
      Check(read_axml(axml, &root, da), "asciiso: AXML parses");
      const AxmlElement* app = nullptr;
      for (const auto& c : root.children)
        if (c.name == "application") app = &c;
      Check(app != nullptr, "asciiso: application node present");
      if (app != nullptr) {
        Check(app->attr_value(kAndroidNamespace, "label") == "权限演示",
              "asciiso: label stays 权限演示");
        std::string lib_name;
        for (const auto& act : app->children) {
          if (act.name != "activity") continue;
          for (const auto& ch : act.children)
            if (ch.name == "meta-data" &&
                ch.attr_value(kAndroidNamespace, "name") ==
                    "android.app.lib_name")
              lib_name = ch.attr_value(kAndroidNamespace, "value");
        }
        Check(lib_name == "permissiondemo",
              "asciiso: AXML lib_name is permissiondemo");
      }
    }
    SharedLibrary so;
    so.bytes = seam_so;
    Diagnostics dp;
    Packaging packaging(so, decl, axml, dp);
    packaging.set_resources_arsc(IconArsc());  // D-INT-129
    packaging.set_resource_pool(IconPool());  // D-INT-129: res/ 图标文件源（C5 绑定表另走 set_bindings）
    SigningConfig signing;
    signing.project_dir = tmp.string();
    signing.key_bits = 1024;
    packaging.set_signing_config(signing);
    ApkFile apk = packaging.build_apk();
    Check(!apk.bytes.empty() && !dp.has_errors(),
          "asciiso: apk builds");
    if (!apk.bytes.empty()) {
      Diagnostics dv;
      VerifyResult vr = verify_apk_bytes(apk.bytes, dv);
      Check(vr.ok && vr.items.size() == 11,
            "asciiso: self-verify passes with 9 items");
      bool vs8_ok = false;
      std::string vs5_detail;
      for (const auto& item : vr.items) {
        if (item.id == "V-S8" && item.passed) vs8_ok = true;
        if (item.id == "V-S5") vs5_detail = item.detail;
      }
      Check(vs8_ok, "asciiso: V-S8 passes");
      Check(vs5_detail.find("lib_name=permissiondemo") !=
                std::string::npos,
            "asciiso: V-S5 reports lib_name=permissiondemo");
      Diagnostics dg;
      ZipCentralDirectory cdg;
      Check(parse_zip_central(apk.bytes, &cdg, dg),
            "asciiso: apk parses");
      bool so_ok = false, so_cn_absent = true;
      for (const auto& e : cdg.entries) {
        if (e.name == "lib/arm64-v8a/libpermissiondemo.so") so_ok = true;
        if (e.name == "lib/arm64-v8a/lib权限演示.so")
          so_cn_absent = false;
      }
      Check(so_ok, "asciiso: .so entry is libpermissiondemo.so");
      Check(so_cn_absent, "asciiso: no Chinese .so entry");
    }
  }
  {
    // 23b. Packaging refuses a Chinese so_name outright: build_apk
    // returns empty and reports PKG-447 (V-S8).
    ManifestDecl decl;
    decl.package_name = "com.example.test";
    decl.label = "权限演示";
    decl.min_sdk = 26;
    decl.target_sdk = 35;
    decl.capabilities = {"notify"};
    decl.so_name = "权限演示";
    Diagnostics db;
    BindingTable icon_bindings = IconBindings();
    std::vector<uint8_t> axml =
        generate_manifest_axml(decl, icon_bindings, db);
    Check(!axml.empty() && !db.has_errors(),
          "asciiso: refuse manifest generates");
    SharedLibrary so;
    so.bytes = seam_so;
    Diagnostics dp;
    Packaging packaging(so, decl, axml, dp);
    packaging.set_resources_arsc(IconArsc());  // D-INT-129
    packaging.set_resource_pool(IconPool());  // D-INT-129: res/ 图标文件源（C5 绑定表另走 set_bindings）
    SigningConfig signing;
    signing.project_dir = tmp.string();
    signing.key_bits = 1024;
    packaging.set_signing_config(signing);
    ApkFile apk = packaging.build_apk();
    Check(apk.bytes.empty() && dp.has_errors() &&
              HasCode(dp, "PKG-447"),
          "asciiso: Chinese so_name refused with PKG-447");
  }
  {
    // 23c. deriveAsciiSoName unit cases (cli/options.cpp, linked into
    // this binary — see run_tests.py).
    Check(deriveAsciiSoName("com.example.permissiondemo", "权限演示") ==
              "permissiondemo",
          "asciiso: package last segment wins");
    Check(deriveAsciiSoName("com.example.greeting", "问候") == "greeting",
          "asciiso: greeting stays greeting");
    Check(deriveAsciiSoName("com.example.permission_demo", "mydemo") ==
              "permission_demo",
          "asciiso: underscore segment kept as-is");
    Check(deriveAsciiSoName("", "权限演示") == "app",
          "asciiso: empty package falls back to cleansed name");
    Check(deriveAsciiSoName("", "MyApp") == "myapp",
          "asciiso: ASCII fallback lowercased by segment rule");
    Check(deriveAsciiSoName("com.example.权限演示", "fallback") == "app",
          "asciiso: non-ASCII last segment cleansed");
    Check(deriveAsciiSoName("com.example.9lives", "fallback") == "lives",
          "asciiso: digit-leading segment stripped to letters");
  }

  // 24. Multidex 打包（第 3 段 W7，设计 §5.4/§8.2）：set_dex_files 写
  // classes.dex + classes2.dex（STORED、4 字节对齐、紧跟主 dex），
  // ZIP 顺序 Manifest → lib → dex → META-INF；V-S7 扩展：每 dex 各
  // 自计数 + 主 dex 含启动类 + 无类跨 dex 重复 + 从 dex 顺序连续。
  {
    std::vector<uint8_t> dex_main =
        MakeTestDex("com/example/test/TieDirectActivity", "");
    std::vector<uint8_t> dex_second =
        MakeTestDex("com/example/test/Extra", "");
    Check(!dex_main.empty() && !dex_second.empty(),
          "multidex: two test dexes emit");
    auto build_multidex = [&](std::vector<std::vector<uint8_t>> dexes,
                              Diagnostics* out_diags) {
      ManifestDecl decl;
      decl.package_name = "com.example.test";
      decl.label = "测试";
      decl.min_sdk = 26;
      decl.target_sdk = 35;
      decl.capabilities = {"notify"};
      decl.so_name = "app";
      decl.has_code = true;
      Diagnostics db;
      BindingTable icon_bindings = IconBindings();
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, icon_bindings, db);
      if (axml.empty() || db.has_errors()) return ApkFile{};
      SharedLibrary so;
      so.bytes = seam_so;
      Packaging packaging(so, decl, axml, *out_diags);
      packaging.set_resources_arsc(IconArsc());  // D-INT-129
      packaging.set_resource_pool(IconPool());  // D-INT-129: res/ 图标文件源（C5 绑定表另走 set_bindings）
      SigningConfig signing;
      signing.project_dir = tmp.string();
      signing.key_bits = 1024;
      packaging.set_signing_config(signing);
      packaging.set_dex_files(std::move(dexes));
      return packaging.build_apk();
    };
    Diagnostics dp;
    ApkFile apk = build_multidex({dex_main, dex_second}, &dp);
    Check(!apk.bytes.empty() && !dp.has_errors(),
          "multidex: build with two dexes succeeds");
    if (!apk.bytes.empty()) {
      Diagnostics dv;
      ZipCentralDirectory cd;
      Check(parse_zip_central(apk.bytes, &cd, dv),
            "multidex: apk parses");
      std::vector<std::string> names;
      for (const auto& e : cd.entries) names.push_back(e.name);
      // ZIP 顺序：Manifest → lib → classes.dex → classes2.dex → META-INF。
      auto pos = [&](const std::string& n) {
        for (size_t i = 0; i < names.size(); ++i)
          if (names[i] == n) return static_cast<int>(i);
        return -1;
      };
      Check(pos("AndroidManifest.xml") == 0, "multidex: manifest first");
      int lib_pos = pos("lib/arm64-v8a/libapp.so");
      int dex1_pos = pos("classes.dex");
      int dex2_pos = pos("classes2.dex");
      Check(lib_pos > 0 && dex1_pos == lib_pos + 1,
            "multidex: classes.dex follows .so");
      Check(dex2_pos == dex1_pos + 1,
            "multidex: classes2.dex follows classes.dex");
      bool meta_after = true;
      for (size_t i = 0; i < names.size(); ++i)
        if (names[i].rfind("META-INF/", 0) == 0 &&
            static_cast<int>(i) < dex2_pos)
          meta_after = false;
      Check(meta_after, "multidex: META-INF after dexes");
      for (const auto& e : cd.entries) {
        if (e.name == "classes.dex" || e.name == "classes2.dex") {
          Check(e.method == 0, "multidex: dex entries are STORED");
          Check(e.data_offset % 4 == 0, "multidex: dex entries 4-aligned");
        }
      }
      Diagnostics dv2;
      VerifyResult vr = verify_apk_bytes(apk.bytes, dv2);
      Check(vr.ok && vr.items.size() == 11,
            "multidex: self-verify V-S1..V-S11 pass");
    }
    // 负向 1：同一类出现在两个 dex → TD-D-120（自验在 build 内失败）。
    Diagnostics dp2;
    ApkFile dup = build_multidex({dex_main, dex_main}, &dp2);
    Check(dup.bytes.empty() && HasCode(dp2, "TD-D-120"),
          "multidex: same class in two dexes -> TD-D-120");
    // 负向 2：启动类只在从 dex 内 → TD-D-118。
    Diagnostics dp3;
    ApkFile no_main = build_multidex({dex_second, dex_main}, &dp3);
    Check(no_main.bytes.empty() && HasCode(dp3, "TD-D-118"),
          "multidex: activity only in secondary dex -> TD-D-118");
    // 负向 3：从 dex 编号跳号（classes.dex + classes3.dex）→ PKG-452。
    // 直接用 assemble_zip 拼无签名包（V-S1..V-S3 跳过未签名包），
    // 再调 verify_apk_bytes 核对 V-S7 行。
    {
      ManifestDecl decl;
      decl.package_name = "com.example.test";
      decl.label = "测试";
      decl.min_sdk = 26;
      decl.target_sdk = 35;
      decl.capabilities = {"notify"};
      decl.so_name = "app";
      decl.has_code = true;
      Diagnostics db;
      BindingTable icon_bindings = IconBindings();
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, icon_bindings, db);
      Check(!axml.empty() && !db.has_errors(),
            "multidex: gap test manifest builds");
      std::vector<ZipEntrySpec> entries;
      entries.push_back(ZipEntrySpec{"AndroidManifest.xml", axml, 8, 1});
      entries.push_back(ZipEntrySpec{"lib/arm64-v8a/libapp.so", seam_so, 0,
                                     4096});
      entries.push_back(ZipEntrySpec{"classes.dex", dex_main, 0, 4});
      entries.push_back(ZipEntrySpec{"classes3.dex", dex_second, 0, 4});
      Diagnostics dz;
      std::vector<uint8_t> zip;
      Check(assemble_zip(entries, &zip, dz), "multidex: gap zip assembles");
      Diagnostics dv;
      VerifyResult vr = verify_apk_bytes(zip, dv);
      Check(!vr.ok, "multidex: gap zip fails verify");
      std::string code;
      for (const auto& item : vr.items)
        if (item.id == "V-S7") code = item.fail_code;
      Check(code == "PKG-452", "multidex: dex sequence gap -> PKG-452");
    }
  }

  // 25. 资源/R 管线（第 3 段 W8，设计 §6.2/§6.3/§8.2）：res/ 条目
  // 打包顺序 + DEFLATED + verify-apk V-S9 正/负向。合成夹具与
  // binding/sema/dex 套件同一口径：string app_name/hello、layout
  // main、styleable MyView 数组 + attr title（仅标量行占 type_id：
  // string=1、layout=2、attr=3）。
  {
    auto res_field = [](const std::string& name, uint32_t value) {
      CarrierField f;
      f.name = name;
      f.type = "I";
      f.access_flags = 0x0019;  // ACC_PUBLIC | ACC_STATIC | ACC_FINAL
      f.has_constant_value = true;
      f.constant_value = value;
      return f;
    };
    auto make_res_dex = [&](bool include_layout, bool conflict,
                            bool extra_field) {
      CarrierSet carriers;
      CarrierClass act;
      act.binary_name = "com/example/test/TieDirectActivity";
      act.super_name = "android/app/NativeActivity";
      CarrierMethod m;
      m.name = "hello";
      m.descriptor = "()V";
      m.access_flags = 0x0009;
      m.code = {0x000e};
      m.registers_size = 0;
      m.ins_size = 0;
      m.outs_size = 0;
      act.methods = {m};
      carriers.classes.push_back(act);
      CarrierClass outer;
      outer.binary_name = "com/example/test/R";
      outer.super_name = "java/lang/Object";
      carriers.classes.push_back(outer);
      CarrierClass rs;
      rs.binary_name = "com/example/test/R$string";
      rs.super_name = "java/lang/Object";
      rs.fields = {res_field("app_name",
                             conflict ? 0x7f010001u : 0x7f010000u),
                   res_field("hello", 0x7f010001u)};
      if (extra_field) rs.fields.push_back(res_field("extra", 0x7f010002u));
      carriers.classes.push_back(rs);
      if (include_layout) {
        CarrierClass rl;
        rl.binary_name = "com/example/test/R$layout";
        rl.super_name = "java/lang/Object";
        rl.fields = {res_field("main", 0x7f020000u)};
        carriers.classes.push_back(rl);
      }
      CarrierClass rst;
      rst.binary_name = "com/example/test/R$styleable";
      rst.super_name = "java/lang/Object";
      CarrierField arr;
      arr.name = "MyView";
      arr.type = "[I";
      arr.access_flags = 0x0019;
      arr.has_constant_value = true;
      arr.constant_array = {0x7f030000u, 0};
      // 字段按名排序（MyView < MyView_android_layout_width <
      // MyView_title）。
      rst.fields = {arr, res_field("MyView_android_layout_width", 1),
                    res_field("MyView_title", 0)};
      carriers.classes.push_back(rst);
      CarrierClass ra;
      ra.binary_name = "com/example/test/R$attr";
      ra.super_name = "java/lang/Object";
      ra.fields = {res_field("title", 0x7f030000u)};
      carriers.classes.push_back(ra);
      // R$id：my_button 只由布局里的 @+id 声明（V-S9 检查 2 的 ids
      // 分支；标量类型顺序 string=1、layout=2、attr=3、id=4）。
      CarrierClass rid;
      rid.binary_name = "com/example/test/R$id";
      rid.super_name = "java/lang/Object";
      rid.fields = {res_field("my_button", 0x7f040000u)};
      carriers.classes.push_back(rid);
      Diagnostics d;
      std::vector<uint8_t> dex = emit_dex_bytes(carriers, nullptr, d);
      if (dex.empty()) {
        for (const auto& item : d.items())
          printf("  res dex emit %s: %s\n", item.code.c_str(),
                 item.message.c_str());
      }
      return dex;
    };
    auto make_res_pool = [](const std::string& rtxt,
                            std::vector<ResFileEntry> res_files,
                            bool check_correspondence) {
      auto pool = std::make_shared<ResourcePool>();
      AarResources lib;
      lib.aar_path = "test.aar";
      lib.package = "com.example.test";
      Diagnostics d;
      std::vector<uint8_t> rb(rtxt.begin(), rtxt.end());
      if (!RTable::LoadFromBytes(rb, "test.aar", &lib.rtable, d))
        return std::shared_ptr<ResourcePool>();
      lib.res_files = std::move(res_files);
      // D-INT-129: 默认图标进 app 资源（与库资源同池；清单 icon 引用
      // 与 arsc 都由此池出，build_res_apk 不再另起空绑定表）。
      std::vector<ResFileEntry> icon_files;
      for (const IconFile& f : GenerateDefaultIcon())
        icon_files.push_back(ResFileEntry{f.path, f.png});
      pool->AddAppResource("mipmap", "ic_launcher", icon_files);
      Diagnostics bd;
      bool ok = check_correspondence
                    ? pool->Build({lib}, bd)
                    : pool->BuildTables({lib}, bd);
      if (!ok) return std::shared_ptr<ResourcePool>();
      return pool;
    };
    const std::string kResRtxt =
        "int string app_name 0x0\n"
        "int string hello 0x0\n"
        "int layout main 0x0\n"
        "int[] styleable MyView { 0x0, 0x0 }\n"
        "int styleable MyView_title 0\n"
        "int styleable MyView_android_layout_width 1\n"
        "int attr title 0x0\n"
        "int id my_button 0x0\n";
    auto res_bytes = [](const std::string& s) {
      return std::vector<uint8_t>(s.begin(), s.end());
    };
    const std::string kValuesXml =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<resources>\n"
        "    <string name=\"app_name\">Demo</string>\n"
        "    <string name=\"hello\">Hi</string>\n"
        "    <attr name=\"title\" format=\"string\" />\n"
        "    <declare-styleable name=\"MyView\">\n"
        "        <attr name=\"title\" />\n"
        "        <attr name=\"android:layout_width\" />\n"
        "    </declare-styleable>\n"
        "</resources>\n";
    const std::string kLayoutXml =
        "<?xml version=\"1.0\"?>\n"
        "<LinearLayout xmlns:android=\"http://schemas.android.com/apk/"
        "res/android\">\n"
        "    <TextView android:id=\"@+id/my_button\" />\n"
        "</LinearLayout>\n";
    std::vector<ResFileEntry> kResFiles = {
        {"values/values.xml", res_bytes(kValuesXml)},
        {"layout/main.xml", res_bytes(kLayoutXml)},
    };
    auto build_res_apk = [&](const std::vector<uint8_t>& dex,
                             const BindingTable& bindings,
                             Diagnostics* out_diags) {
      ManifestDecl decl;
      decl.package_name = "com.example.test";
      decl.label = "测试";
      decl.min_sdk = 26;
      decl.target_sdk = 35;
      decl.capabilities = {"notify"};
      decl.so_name = "app";
      decl.has_code = true;
      Diagnostics db;
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, bindings, db);
      if (axml.empty() || db.has_errors()) return ApkFile{};
      SharedLibrary so;
      so.bytes = seam_so;
      Packaging packaging(so, decl, axml, *out_diags);
      SigningConfig signing;
      signing.project_dir = tmp.string();
      signing.key_bits = 1024;
      packaging.set_signing_config(signing);
      packaging.set_dex_bytes(dex);
      packaging.set_resource_pool(bindings.resource_pool_shared());
      // D-INT-129: arsc 与清单 icon 同源（res 池）。
      if (bindings.resource_pool() != nullptr) {
        Diagnostics ad;
        std::vector<uint8_t> arsc = BuildResourcesArsc(
            decl.package_name, *bindings.resource_pool(),
            decl.effective_label(), ad);
        if (!arsc.empty()) packaging.set_resources_arsc(std::move(arsc));
      }
      return packaging.build_apk();
    };
    auto find_item = [](const VerifyResult& vr, const std::string& id) {
      for (const auto& item : vr.items)
        if (item.id == id) return &item;
      return static_cast<const VerifyItem*>(nullptr);
    };
    auto only_vs9_fails = [&](const VerifyResult& vr) {
      if (vr.ok) return false;
      for (const auto& item : vr.items) {
        if (item.id == "V-S9") {
          if (item.passed || item.fail_code != "PKG-451") return false;
        } else if (!item.passed && !item.skipped) {
          return false;
        }
      }
      return true;
    };

    std::shared_ptr<ResourcePool> pool =
        make_res_pool(kResRtxt, kResFiles, true);
    Check(pool != nullptr, "resapk: synthetic pool builds");
    BindingTable res_bindings;
    if (pool) res_bindings.set_resource_pool(pool);
    std::vector<uint8_t> res_dex = make_res_dex(true, false, false);
    Check(!res_dex.empty(), "resapk: R-class dex emits");
    Diagnostics dp;
    ApkFile apk = build_res_apk(res_dex, res_bindings, &dp);
    Check(!apk.bytes.empty() && !dp.has_errors(),
          "resapk: build with res/ + R classes succeeds");
    if (!apk.bytes.empty()) {
      Diagnostics dv;
      ZipCentralDirectory cd;
      Check(parse_zip_central(apk.bytes, &cd, dv), "resapk: apk parses");
      std::vector<std::string> names;
      for (const auto& e : cd.entries) names.push_back(e.name);
      auto pos = [&](const std::string& n) {
        for (size_t i = 0; i < names.size(); ++i)
          if (names[i] == n) return static_cast<int>(i);
        return -1;
      };
      Check(pos("AndroidManifest.xml") == 0, "resapk: manifest first");
      Check(pos("resources.arsc") == 1, "resapk: arsc second");
      int layout_pos = pos("res/layout/main.xml");
      int values_pos = pos("res/values/values.xml");
      int lib_pos = pos("lib/arm64-v8a/libapp.so");
      int dex_pos = pos("classes.dex");
      // D-INT-129: res/ 内按路径字典序（layout < mipmap×5 < values），
      // 故 layout=2、values=8、lib=9、dex=10。
      Check(layout_pos == 2 && values_pos == 8,
            "resapk: res/ entries follow manifest in path order");
      Check(lib_pos == 9 && dex_pos == 10,
            "resapk: .so and dex follow res/");
      for (const auto& e : cd.entries) {
        if (e.name.rfind("res/", 0) == 0) {
          if (e.name.rfind("res/mipmap-", 0) == 0) {
            // D-INT-129: 图标 PNG 为 STORED（I-3 打包规则）。
            Check(e.method == 0, "resapk: icon PNGs are STORED");
          } else {
            Check(e.method == 8, "resapk: res/ entries are DEFLATED");
          }
        }
      }
      Diagnostics dv2;
      VerifyResult vr = verify_apk_bytes(apk.bytes, dv2);
      Check(vr.ok && vr.items.size() == 11,
            "resapk: self-verify V-S1..V-S11 pass");
      const VerifyItem* vs9 = find_item(vr, "V-S9");
      Check(vs9 != nullptr && vs9->passed && !vs9->skipped,
            "resapk: V-S9 passes (not skipped)");
    }
    // 负向 1–3 走 assemble_zip 无签名包（V-S1..V-S3 跳过）：build_apk
    // 内含 V-S9 自验，坏资源根本打不出包，故 verify 级负向须绕过打包。
    auto assemble_res_apk = [&](const std::vector<uint8_t>& dex) {
      ManifestDecl decl;
      decl.package_name = "com.example.test";
      decl.label = "测试";
      decl.min_sdk = 26;
      decl.target_sdk = 35;
      decl.capabilities = {"notify"};
      decl.so_name = "app";
      decl.has_code = true;
      Diagnostics db;
      BindingTable icon_bindings = IconBindings();
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, icon_bindings, db);
      if (axml.empty() || db.has_errors()) return std::vector<uint8_t>{};
      std::vector<ZipEntrySpec> entries;
      entries.push_back(ZipEntrySpec{"AndroidManifest.xml", axml, 8, 1});
      // D-INT-129: arsc + 图标 PNG（V-S11 须它们在包内；只走 V-S9 的
      // 负向仍只坏 V-S9）。
      entries.push_back(ZipEntrySpec{"resources.arsc", IconArsc(), 0, 1});
      for (const IconFile& f : GenerateDefaultIcon())
        entries.push_back(ZipEntrySpec{"res/" + f.path, f.png, 0, 1});
      for (const auto& f : kResFiles)
        entries.push_back(ZipEntrySpec{"res/" + f.path, f.bytes, 8, 1});
      entries.push_back(
          ZipEntrySpec{"lib/arm64-v8a/libapp.so", seam_so, 0, 4096});
      entries.push_back(ZipEntrySpec{"classes.dex", dex, 0, 4});
      Diagnostics dz;
      std::vector<uint8_t> zip;
      if (!assemble_zip(entries, &zip, dz)) return std::vector<uint8_t>{};
      return zip;
    };
    // 负向 1：最终 ID 冲突（app_name 与 hello 同值）→ 仅 V-S9 失败。
    {
      std::vector<uint8_t> bad_dex = make_res_dex(true, true, false);
      Check(!bad_dex.empty(), "resapk: conflict dex emits");
      std::vector<uint8_t> bad_zip = assemble_res_apk(bad_dex);
      Check(!bad_zip.empty(), "resapk: conflict zip assembles");
      if (!bad_zip.empty()) {
        Diagnostics dv;
        VerifyResult vr = verify_apk_bytes(bad_zip, dv);
        Check(only_vs9_fails(vr),
              "resapk: duplicate final id fails only V-S9 (PKG-451)");
      }
      // 且 build_apk 的自验同样拦住它（坏资源打不出包）。
      Diagnostics dp2;
      ApkFile bad = build_res_apk(bad_dex, res_bindings, &dp2);
      Check(bad.bytes.empty() && HasCode(dp2, "PKG-451"),
            "resapk: conflict apk blocked at pack time (PKG-451)");
    }
    // 负向 2：res/ 有 layout 条目、DEX 缺 R$layout → V-S9 失败。
    {
      std::vector<uint8_t> no_layout_dex = make_res_dex(false, false, false);
      Check(!no_layout_dex.empty(), "resapk: no-layout dex emits");
      std::vector<uint8_t> bad_zip = assemble_res_apk(no_layout_dex);
      Check(!bad_zip.empty(), "resapk: no-layout zip assembles");
      if (!bad_zip.empty()) {
        Diagnostics dv;
        VerifyResult vr = verify_apk_bytes(bad_zip, dv);
        Check(only_vs9_fails(vr),
              "resapk: res/ entry without R field fails only V-S9");
      }
    }
    // 负向 3：R 类多一个无 res/ 声明的字段 → V-S9 失败。
    {
      std::vector<uint8_t> extra_dex = make_res_dex(true, false, true);
      Check(!extra_dex.empty(), "resapk: extra-field dex emits");
      std::vector<uint8_t> bad_zip = assemble_res_apk(extra_dex);
      Check(!bad_zip.empty(), "resapk: extra-field zip assembles");
      if (!bad_zip.empty()) {
        Diagnostics dv;
        VerifyResult vr = verify_apk_bytes(bad_zip, dv);
        Check(only_vs9_fails(vr),
              "resapk: R field without res/ entry fails only V-S9");
      }
    }
    // 负向 4：res/ 含形态不符的 .xml（既非二进制 AXML 也非源码
    // 文本 XML）→ 打包期 PKG-451。
    {
      std::vector<ResFileEntry> bad_files = kResFiles;
      bad_files.push_back(
          {"layout/bad.xml", res_bytes("this is not xml at all")});
      std::shared_ptr<ResourcePool> bad_pool = make_res_pool(
          kResRtxt + "int layout bad 0x0\n", bad_files, true);
      Check(bad_pool != nullptr,
            "resapk: bad-xml pool builds (1:1 does not check morphology)");
      BindingTable bad_bindings;
      if (bad_pool) bad_bindings.set_resource_pool(bad_pool);
      Diagnostics dp2;
      ApkFile bad = build_res_apk(res_dex, bad_bindings, &dp2);
      Check(bad.bytes.empty() && HasCode(dp2, "PKG-451"),
            "resapk: malformed res XML -> PKG-451 at pack time");
    }
    // 负向 5：非 ASCII 资源文件名 → 打包期 PKG-451（经 BuildTables
    // 绕过 1:1 检查，只测打包侧的形态校验）。
    {
      std::vector<ResFileEntry> non_ascii_files = kResFiles;
      non_ascii_files.push_back(
          {"layout/中文.xml", res_bytes(kLayoutXml)});
      std::shared_ptr<ResourcePool> na_pool =
          make_res_pool(kResRtxt, non_ascii_files, false);
      Check(na_pool != nullptr, "resapk: non-ascii pool builds (tables only)");
      BindingTable na_bindings;
      if (na_pool) na_bindings.set_resource_pool(na_pool);
      Diagnostics dp2;
      ApkFile bad = build_res_apk(res_dex, na_bindings, &dp2);
      Check(bad.bytes.empty() && HasCode(dp2, "PKG-451"),
            "resapk: non-ASCII res filename -> PKG-451 at pack time");
    }
  }

  // 26. 静态 <receiver> 的 verify-apk 检查（第 3 段 W9，设计 §7.3）：
  // V-S7 row9：命名编译器生成类（<包>.TieDirectReceiver）的 receiver
  // 须带 android:exported + intent-filter（缺一即 MFT-345），且类须
  // 在 DEX 里（缺失即 MFT-341）。坏清单无法经 generate_manifest_axml
  // 产出（生成期已拒），故负向用例按 17b 的手法：先生成好清单，再
  // 改树、重序列化、重组包重签名（签名覆盖改后清单，V-S1..V-S4 仍过）。
  {
    auto make_receiver_dex = [&](bool include_receiver) {
      CarrierSet carriers;
      auto hello = []() {
        CarrierMethod m;
        m.name = "hello";
        m.descriptor = "()V";
        m.access_flags = 0x0009;  // ACC_PUBLIC | ACC_STATIC
        m.code = {0x000e};        // return-void
        m.registers_size = 0;
        m.ins_size = 0;
        m.outs_size = 0;
        return m;
      };
      CarrierClass act;
      act.binary_name = "com/example/test/TieDirectActivity";
      act.super_name = "android/app/NativeActivity";
      act.methods = {hello()};
      carriers.classes.push_back(act);
      if (include_receiver) {
        CarrierClass recv;
        recv.binary_name = "com/example/test/TieDirectReceiver";
        recv.super_name = "android/content/BroadcastReceiver";
        recv.methods = {hello()};
        carriers.classes.push_back(recv);
      }
      Diagnostics d;
      return emit_dex_bytes(carriers, nullptr, d);
    };
    auto recv_decl = []() {
      ManifestDecl decl;
      decl.package_name = "com.example.test";
      decl.label = "测试";
      decl.min_sdk = 26;
      decl.target_sdk = 35;
      decl.capabilities = {"notify"};
      decl.so_name = "app";
      decl.has_code = true;
      ManifestFragment frag;
      frag.node = "application";
      frag.content =
          "<receiver android:name=\"com.example.test.TieDirectReceiver\" "
          "android:exported=\"true\">"
          "<intent-filter><action "
          "android:name=\"com.example.test.PING\" />"
          "</intent-filter></receiver>";
      decl.fragments.push_back(frag);
      return decl;
    };
    auto assemble_signed = [&](const std::vector<uint8_t>& axml,
                               const std::vector<uint8_t>& dex) {
      Diagnostics d;
      std::vector<ZipEntrySpec> entries = {
          {"AndroidManifest.xml", axml, 8, 1},
          {"lib/arm64-v8a/libapp.so", seam_so, 0, 4096},
          {"classes.dex", dex, 0, 4},
      };
      std::vector<uint8_t> unsigned_zip;
      if (!assemble_zip(entries, &unsigned_zip, d))
        return std::vector<uint8_t>{};
      Diagnostics d2;
      return sign_apk(unsigned_zip, key1024, d2);
    };
    auto vs7_fail_code = [](const std::vector<uint8_t>& apk) {
      Diagnostics dv;
      VerifyResult vr = verify_apk_bytes(apk, dv);
      for (const auto& item : vr.items)
        if (item.id == "V-S7") return item.fail_code;
      return std::string("");
    };
    auto vs7_passed = [](const std::vector<uint8_t>& apk) {
      Diagnostics dv;
      VerifyResult vr = verify_apk_bytes(apk, dv);
      for (const auto& item : vr.items)
        if (item.id == "V-S7") return item.passed;
      return false;
    };
    std::vector<uint8_t> both_dex = make_receiver_dex(true);
    Check(!both_dex.empty(), "vs7recv: activity+receiver DEX emits");
    std::vector<uint8_t> act_only_dex = make_receiver_dex(false);
    Check(!act_only_dex.empty(), "vs7recv: activity-only DEX emits");
    // Positive: good manifest + DEX with the receiver -> V-S7 passes
    // (and the whole self-verify passes).
    {
      Diagnostics db;
      BindingTable icon_bindings = IconBindings();
      std::vector<uint8_t> axml =
          generate_manifest_axml(recv_decl(), icon_bindings, db);
      Check(!axml.empty() && !db.has_errors(),
            "vs7recv: static receiver manifest generates");
      Diagnostics dp;
      SharedLibrary so;
      so.bytes = seam_so;
      Packaging packaging(so, recv_decl(), axml, dp);
      packaging.set_resources_arsc(IconArsc());  // D-INT-129
      packaging.set_resource_pool(IconPool());  // D-INT-129: res/ 图标文件源（C5 绑定表另走 set_bindings）
      SigningConfig signing;
      signing.project_dir = tmp.string();
      signing.key_bits = 1024;
      packaging.set_signing_config(signing);
      packaging.set_dex_bytes(both_dex);
      ApkFile apk = packaging.build_apk();
      Check(!apk.bytes.empty() && !dp.has_errors(),
            "vs7recv: static receiver APK builds");
      if (!apk.bytes.empty()) {
        Diagnostics dv;
        VerifyResult vr = verify_apk_bytes(apk.bytes, dv);
        Check(vr.ok && vs7_passed(apk.bytes),
              "vs7recv: static receiver APK self-verifies (V-S7 pass)");
      }
    }
    // Negative 1/2/3: tamper the manifest (drop exported / drop the
    // intent-filter) or the DEX (drop the receiver class) and V-S7
    // must fail with the matching code.
    auto tampered_apk = [&](bool drop_exported, bool drop_filter,
                           bool drop_receiver_class) {
      Diagnostics db;
      BindingTable icon_bindings = IconBindings();
      std::vector<uint8_t> axml =
          generate_manifest_axml(recv_decl(), icon_bindings, db);
      if (axml.empty()) return std::vector<uint8_t>{};
      AxmlElement root;
      Diagnostics dr;
      if (!read_axml(axml, &root, dr)) return std::vector<uint8_t>{};
      for (auto& app : root.children) {
        if (app.name != "application") continue;
        for (auto& recv : app.children) {
          if (recv.name != "receiver") continue;
          if (drop_exported) {
            recv.attrs.erase(
                std::remove_if(recv.attrs.begin(), recv.attrs.end(),
                               [](const AxmlAttribute& a) {
                                 return a.name == "exported";
                               }),
                recv.attrs.end());
          }
          if (drop_filter) {
            recv.children.erase(
                std::remove_if(recv.children.begin(), recv.children.end(),
                               [](const AxmlElement& c) {
                                 return c.name == "intent-filter";
                               }),
                recv.children.end());
          }
        }
      }
      std::vector<uint8_t> tampered;
      Diagnostics dw;
      if (!write_axml(root, &tampered, dw)) return std::vector<uint8_t>{};
      return assemble_signed(
          tampered, drop_receiver_class ? act_only_dex : both_dex);
    };
    {
      std::vector<uint8_t> bad = tampered_apk(true, false, false);
      Check(!bad.empty(), "vs7recv: no-exported apk assembles");
      if (!bad.empty())
        Check(vs7_fail_code(bad) == "MFT-345",
              "vs7recv: receiver no exported -> V-S7 MFT-345");
    }
    {
      std::vector<uint8_t> bad = tampered_apk(false, true, false);
      Check(!bad.empty(), "vs7recv: no-filter apk assembles");
      if (!bad.empty())
        Check(vs7_fail_code(bad) == "MFT-345",
              "vs7recv: receiver no intent-filter -> V-S7 MFT-345");
    }
    {
      std::vector<uint8_t> bad = tampered_apk(false, false, true);
      Check(!bad.empty(), "vs7recv: no-receiver-class apk assembles");
      if (!bad.empty())
        Check(vs7_fail_code(bad) == "MFT-341",
              "vs7recv: receiver class not in DEX -> V-S7 MFT-341");
    }
  }

  // §24. v2/v3 RSA-stage failure code PKG-453 (stage-3 W10).
  // Design §7.4 says PKG-447, but D-INT-40 already took it (V-S8
  // non-ASCII .so name); C-18 forbids reuse, so the RSA stage gets
  // the fresh code PKG-453 (full-repo check: PKG-453 unused before
  // this change). The structure/digest stage keeps PKG-442 (v2) /
  // PKG-443 (v3). A content-byte tamper fails the digest comparison
  // first (PKG-442/443); only a signature-byte tamper -- digests
  // intact, RSA broken -- reports PKG-453.
  {
    ManifestDecl decl;
    decl.package_name = "com.example.test";
    decl.label = "测试";
    decl.min_sdk = 26;
    decl.target_sdk = 35;
    decl.capabilities = {"notify"};
    decl.so_name = "app";
    Diagnostics db;
    BindingTable icon_bindings = IconBindings();
    std::vector<uint8_t> axml =
        generate_manifest_axml(decl, icon_bindings, db);
    Check(!axml.empty(), "v23: manifest generates");
    std::vector<ZipEntrySpec> entries = {
        {"AndroidManifest.xml", axml, 8, 1},
        {"resources.arsc", IconArsc(), 0, 1},
        {"lib/arm64-v8a/libapp.so", seam_so, 0, 4096},
    };
    // D-INT-129: 图标 PNG（V-S11 须它们在包内；STORED）。
    for (const IconFile& f : GenerateDefaultIcon())
      entries.push_back(ZipEntrySpec{"res/" + f.path, f.png, 0, 1});
    std::vector<uint8_t> unsigned_zip;
    Diagnostics dz;
    Check(assemble_zip(entries, &unsigned_zip, dz),
          "v23: assemble unsigned");
    Diagnostics ds;
    std::vector<uint8_t> good = sign_apk(unsigned_zip, key1024, ds);
    Check(!good.empty() && !ds.has_errors(), "v23: signs");
    auto item_of = [](const std::vector<uint8_t>& apk,
                      const std::string& id) {
      Diagnostics dv;
      VerifyResult vr = verify_apk_bytes(apk, dv);
      for (const auto& item : vr.items)
        if (item.id == id) return item;
      return VerifyItem{};
    };
    if (!good.empty()) {
      // Positive: good package passes v2/v3.
      Check(item_of(good, "V-S2").passed, "v23: good package V-S2 passes");
      Check(item_of(good, "V-S3").passed, "v23: good package V-S3 passes");
      {
        Diagnostics dv;
        VerifyResult vr = verify_apk_bytes(good, dv);
        Check(vr.ok, "v23: good package verifies");
      }
      // Signature-byte tamper (v2): digests intact, RSA fails.
      size_t v2sig = FindFirstSignatureOffset(good, 0x7109871a, false);
      Check(v2sig != SIZE_MAX, "v23: v2 signature offset found");
      if (v2sig != SIZE_MAX) {
        std::vector<uint8_t> bad = good;
        bad[v2sig] ^= 0xff;
        VerifyItem s2 = item_of(bad, "V-S2");
        Check(!s2.passed && s2.fail_code == "PKG-453",
              "v23: v2 signature tamper -> V-S2 PKG-453");
        Check(item_of(bad, "V-S3").passed,
              "v23: v2 signature tamper leaves V-S3 passing");
        Diagnostics dv;
        Check(!verify_apk_bytes(bad, dv).ok && HasCode(dv, "PKG-453"),
              "v23: v2 signature tamper reports PKG-453, fail-closed");
      }
      // Signature-byte tamper (v3).
      size_t v3sig = FindFirstSignatureOffset(good, 0xf05368c0, true);
      Check(v3sig != SIZE_MAX, "v23: v3 signature offset found");
      if (v3sig != SIZE_MAX) {
        std::vector<uint8_t> bad = good;
        bad[v3sig] ^= 0xff;
        VerifyItem s3 = item_of(bad, "V-S3");
        Check(!s3.passed && s3.fail_code == "PKG-453",
              "v23: v3 signature tamper -> V-S3 PKG-453");
        Check(item_of(bad, "V-S2").passed,
              "v23: v3 signature tamper leaves V-S2 passing");
      }
      // Content-byte tamper: digests fail first, still PKG-442/443.
      size_t so_data =
          FindStoredEntryData(good, "lib/arm64-v8a/libapp.so");
      Check(so_data != SIZE_MAX, "v23: .so data offset found");
      if (so_data != SIZE_MAX) {
        std::vector<uint8_t> bad = good;
        bad[so_data + 16] ^= 0xff;
        VerifyItem s2 = item_of(bad, "V-S2");
        Check(!s2.passed && s2.fail_code == "PKG-442",
              "v23: content tamper -> V-S2 PKG-442 (digest stage)");
        VerifyItem s3 = item_of(bad, "V-S3");
        Check(!s3.passed && s3.fail_code == "PKG-443",
              "v23: content tamper -> V-S3 PKG-443 (digest stage)");
        Diagnostics dv;
        verify_apk_bytes(bad, dv);
        Check(!HasCode(dv, "PKG-453"),
              "v23: content tamper does not report PKG-453");
      }
      // --no-sign: V-S1..V-S3 skipped.
      {
        Diagnostics dv;
        VerifyResult vr = verify_apk_bytes(unsigned_zip, dv);
        bool all_skip = true;
        for (const char* id : {"V-S1", "V-S2", "V-S3"}) {
          bool found = false;
          for (const auto& item : vr.items)
            if (item.id == id) {
              found = true;
              if (!item.skipped) all_skip = false;
            }
          if (!found) all_skip = false;
        }
        Check(all_skip, "v23: unsigned package V-S1..V-S3 skipped");
      }
    }
  }

  // §25. L-1: ELF input parsing for the self-linker (elf_reader).
  {
    using namespace elf_reader;
    // (a) gcc-compiled fixture app.o parses: AArch64 ET_REL, root symbol
    // defined, td_print undefined, .rela.text has a JUMP26 to td_print
    // (`return td_print(...)` is a tail call, so gcc emits B, not BL).
    {
      ParsedObject obj;
      std::string err;
      Check(ParseObject(app_obj, &obj, &err), "elf-reader: app.o parses");
      Check(err.empty(), "elf-reader: app.o parses without error");
      const ObjSection* text = obj.FindSection(".text");
      Check(text != nullptr && text->type == kShtProgbits &&
                text->flags == (kShfAlloc | kShfExecinstr),
            "elf-reader: app.o .text present (PROGBITS, AX)");
      const ObjSymbol* root = obj.FindSymbol("ANativeActivity_onCreate");
      Check(root != nullptr && root->bind == kStbGlobal &&
                root->type == kSttFunc && root->shndx != 0,
            "elf-reader: app.o root symbol defined (GLOBAL FUNC)");
      const ObjSymbol* td = obj.FindSymbol("td_print");
      Check(td != nullptr && td->bind == kStbGlobal && td->shndx == 0,
            "elf-reader: app.o td_print undefined (GLOBAL UND)");
      bool saw_jump26 = false;
      for (const auto& kv : obj.relas) {
        const ObjSection& tgt = obj.sections[kv.first];
        if (tgt.name != ".text") continue;
        for (const ObjReloc& r : kv.second) {
          if (r.type == kRelocJump26 && r.sym < obj.symbols.size() &&
              obj.symbols[r.sym].name == "td_print")
            saw_jump26 = true;
        }
      }
      Check(saw_jump26, "elf-reader: app.o .rela.text JUMP26 -> td_print");
    }
    // (b) td_runtime.o fixture: td_print defined, strlen undefined.
    {
      std::string rt_o = (tmp / "td_runtime.o").string();
      Check(CompileFixture((fixtures / "td_runtime.c").string(), rt_o),
            "elf-reader: compile td_runtime fixture");
      std::vector<uint8_t> rt_bytes;
      Check(ReadFileBytes(rt_o, &rt_bytes), "elf-reader: read td_runtime .o");
      ParsedObject obj;
      std::string err;
      Check(ParseObject(rt_bytes, &obj, &err),
            "elf-reader: td_runtime.o parses");
      const ObjSymbol* td = obj.FindSymbol("td_print");
      Check(td != nullptr && td->shndx != 0,
            "elf-reader: td_runtime.o td_print defined");
      const ObjSymbol* sl = obj.FindSymbol("strlen");
      Check(sl != nullptr && sl->shndx == 0,
            "elf-reader: td_runtime.o strlen undefined");
    }
    // (c) Backend-shaped .o round-trip via the backend's own writer.
    {
      std::vector<ElfSection> secs;
      ElfSection text;
      text.name = ".text.foo";
      text.type = kShtProgbits;
      text.flags = kShfAlloc | kShfExecinstr;
      text.align = 4;
      text.data = {0xC0, 0x03, 0x5F, 0xD6, 0x00, 0x00, 0x00, 0x94};
      text.relocs = {{4, kRelocCall26, "td_print", "", 0},
                     {0, kRelocJump26, "helper", "", 0}};
      secs.push_back(text);
      ElfSection vtab;
      vtab.name = ".data.rel.ro.bar.vtable";
      vtab.type = kShtProgbits;
      vtab.flags = kShfAlloc | kShfWrite;
      vtab.align = 8;
      vtab.data = std::vector<uint8_t>(16, 0);
      vtab.relocs = {{0, kRelocAbs64, "", ".text.foo", 0},
                     {8, kRelocAbs64, "helper", "", 0}};
      secs.push_back(vtab);
      ElfSection ro;
      ro.name = ".rodata.str";
      ro.type = kShtProgbits;
      ro.flags = kShfAlloc;
      ro.align = 1;
      ro.data = {'a', 'b', '\0', '\0'};
      secs.push_back(ro);
      ElfSection bss;
      bss.name = ".bss.x";
      bss.type = kShtNobits;
      bss.flags = kShfAlloc | kShfWrite;
      bss.align = 8;
      bss.is_nobits = true;
      bss.nobits_size = 16;
      secs.push_back(bss);
      ElfSection line;
      line.name = ".debug_line";
      line.type = kShtProgbits;
      line.flags = 0;
      line.align = 1;
      line.data = std::vector<uint8_t>(8, 0);
      line.relocs = {{0, kRelocPrel32, "", ".text.foo", 0}};
      secs.push_back(line);
      ElfSection eh;
      eh.name = ".eh_frame";
      eh.type = kShtProgbits;
      eh.flags = kShfAlloc;
      eh.align = 8;
      eh.data = std::vector<uint8_t>(16, 0);
      eh.relocs = {{8, kRelocPrel64, "", ".text.foo", 0}};
      secs.push_back(eh);
      ElfSection comment;
      comment.name = ".comment";
      comment.type = kShtProgbits;
      comment.flags = 0;
      comment.align = 1;
      comment.data = {'T', 'i', 'e', 'D', 'i', 'r', 'e', 'c', 't'};
      secs.push_back(comment);
      std::vector<ElfSymbol> syms;
      syms.push_back(
          ElfSymbol{"helper", kStbGlobal, kSttFunc, ".text.foo", 0, 8});
      syms.push_back(ElfSymbol{"gvar", kStbGlobal, kSttObject,
                               ".data.rel.ro.bar.vtable", 0, 16});
      syms.push_back(
          ElfSymbol{"td_print", kStbGlobal, kSttNotype, "", 0, 0});
      std::vector<uint8_t> obj_bytes = write_elf_object(secs, syms);
      Check(!obj_bytes.empty(), "elf-reader: writer emits backend-shaped .o");
      ParsedObject obj;
      std::string err;
      Check(ParseObject(obj_bytes, &obj, &err),
            "elf-reader: backend-shaped .o parses");
      // Sections round-trip (names, types, flags, sizes).
      auto has_section = [&](const std::string& n, uint32_t t, uint64_t f,
                             uint64_t sz) {
        const ObjSection* s = obj.FindSection(n);
        return s != nullptr && s->type == t && s->flags == f && s->size == sz;
      };
      Check(has_section(".text.foo", kShtProgbits,
                        kShfAlloc | kShfExecinstr, 8) &&
                has_section(".data.rel.ro.bar.vtable", kShtProgbits,
                            kShfAlloc | kShfWrite, 16) &&
                has_section(".rodata.str", kShtProgbits, kShfAlloc, 4) &&
                has_section(".bss.x", kShtNobits, kShfAlloc | kShfWrite,
                            16) &&
                has_section(".debug_line", kShtProgbits, 0, 8) &&
                has_section(".eh_frame", kShtProgbits, kShfAlloc, 16) &&
                has_section(".comment", kShtProgbits, 0, 9),
            "elf-reader: sections round-trip (type/flags/size)");
      // NOBITS has no file bytes; PROGBITS data is readable.
      {
        const ObjSection* b = obj.FindSection(".bss.x");
        uint64_t sz = 0;
        Check(b != nullptr && obj.SectionData(*b, &sz) == nullptr && sz == 16,
              "elf-reader: .bss.x NOBITS has no file bytes (size 16)");
        const ObjSection* r = obj.FindSection(".rodata.str");
        uint64_t rsz = 0;
        const uint8_t* rd =
            r != nullptr ? obj.SectionData(*r, &rsz) : nullptr;
        Check(rd != nullptr && rsz == 4 && rd[0] == 'a' && rd[1] == 'b',
              "elf-reader: .rodata.str bytes readable");
      }
      // Symbols round-trip.
      const ObjSymbol* helper = obj.FindSymbol("helper");
      const ObjSymbol* gvar = obj.FindSymbol("gvar");
      const ObjSymbol* und = obj.FindSymbol("td_print");
      Check(helper != nullptr && helper->bind == kStbGlobal &&
                helper->type == kSttFunc && helper->value == 0 &&
                helper->size == 8 &&
                obj.sections[helper->shndx].name == ".text.foo" &&
                gvar != nullptr && gvar->bind == kStbGlobal &&
                gvar->type == kSttObject && gvar->size == 16 &&
                obj.sections[gvar->shndx].name ==
                    ".data.rel.ro.bar.vtable" &&
                und != nullptr && und->shndx == 0,
            "elf-reader: symbols round-trip (bind/type/shndx/value/size)");
      // Relocations round-trip: per-target-section, types + addends +
      // section-symbol targets resolve to the right section.
      auto reloc_ok = [&](const std::string& target, uint32_t type,
                          const std::string& sym_name, int64_t addend) {
        for (const auto& kv : obj.relas) {
          if (obj.sections[kv.first].name != target) continue;
          for (const ObjReloc& r : kv.second) {
            if (r.type != type || r.addend != addend) continue;
            const ObjSymbol& s = obj.symbols[r.sym];
            if (s.type == kSttSection) {
              if (obj.sections[s.shndx].name == sym_name) return true;
            } else if (s.name == sym_name) {
              return true;
            }
          }
        }
        return false;
      };
      Check(reloc_ok(".text.foo", kRelocCall26, "td_print", 0) &&
                reloc_ok(".text.foo", kRelocJump26, "helper", 0) &&
                reloc_ok(".data.rel.ro.bar.vtable", kRelocAbs64, ".text.foo",
                         0) &&
                reloc_ok(".data.rel.ro.bar.vtable", kRelocAbs64, "helper",
                         0) &&
                reloc_ok(".debug_line", kRelocPrel32, ".text.foo", 0) &&
                reloc_ok(".eh_frame", kRelocPrel64, ".text.foo", 0),
            "elf-reader: relocations round-trip (7 types incl. section "
            "targets)");
      // (d) Negative controls: each must fail with PKG-431.
      auto expect_pkg431 = [&](const std::vector<uint8_t>& bad) {
        ParsedObject o;
        std::string e;
        return !ParseObject(bad, &o, &e) && e.rfind("PKG-431:", 0) == 0;
      };
      Check(expect_pkg431({}), "elf-reader: empty input -> PKG-431");
      Check(expect_pkg431(std::vector<uint8_t>(obj_bytes.begin(),
                                               obj_bytes.begin() + 32)),
            "elf-reader: truncated header -> PKG-431");
      {
        std::vector<uint8_t> bad = obj_bytes;
        bad[1] = 'X';  // bad magic
        Check(expect_pkg431(bad), "elf-reader: bad magic -> PKG-431");
      }
      {
        std::vector<uint8_t> bad = obj_bytes;
        bad[4] = 1;  // ELF32
        Check(expect_pkg431(bad), "elf-reader: ELF32 -> PKG-431");
      }
      {
        std::vector<uint8_t> bad = obj_bytes;
        bad[0x10] = 2;
        bad[0x11] = 0;  // ET_DYN
        Check(expect_pkg431(bad), "elf-reader: ET_DYN -> PKG-431");
      }
      {
        std::vector<uint8_t> bad = obj_bytes;
        bad[0x12] = 62;
        bad[0x13] = 0;  // x86-64
        Check(expect_pkg431(bad), "elf-reader: x86-64 -> PKG-431");
      }
      {
        std::vector<uint8_t> bad = obj_bytes;
        // e_shoff (0x28) -> far past the end.
        for (int i = 0; i < 8; ++i) bad[0x28 + i] = 0xFF;
        Check(expect_pkg431(bad), "elf-reader: shoff OOB -> PKG-431");
      }
      {
        std::vector<uint8_t> bad = obj_bytes;
        bad[0x3E] = 0xFF;
        bad[0x3F] = 0xFF;  // shstrndx huge
        Check(expect_pkg431(bad), "elf-reader: shstrndx OOB -> PKG-431");
      }
      {
        // Corrupt the symtab's sh_link (points past the section table).
        std::vector<uint8_t> bad = obj_bytes;
        ParsedObject good;
        std::string e;
        Check(ParseObject(obj_bytes, &good, &e),
              "elf-reader: negative setup parses");
        uint64_t shoff = Rd64(obj_bytes.data() + 0x28);
        bool patched = false;
        for (const ObjSection& s : good.sections) {
          if (s.type == kShtSymtab) {
            size_t off = static_cast<size_t>(shoff) + s.index * 64 + 0x28;
            bad[off] = 99;
            bad[off + 1] = 0;
            bad[off + 2] = 0;
            bad[off + 3] = 0;
            patched = true;
          }
        }
        Check(patched && expect_pkg431(bad),
              "elf-reader: symtab bad link -> PKG-431");
      }
      {
        // Corrupt a RELA entry's symbol index (points past the symtab).
        std::vector<uint8_t> bad = obj_bytes;
        ParsedObject good;
        std::string e;
        Check(ParseObject(obj_bytes, &good, &e),
              "elf-reader: negative setup parses (rela)");
        uint64_t shoff = Rd64(obj_bytes.data() + 0x28);
        bool patched = false;
        for (const ObjSection& s : good.sections) {
          if (s.type == kShtRela && s.size >= 24) {
            size_t off = static_cast<size_t>(shoff) + s.index * 64;
            uint64_t rela_off = Rd64(obj_bytes.data() + off + 0x18);
            // r_info is at rela_off + 8; the symbol index is its high
            // 32 bits (little-endian: bytes rela_off + 12..15).
            size_t info_off = static_cast<size_t>(rela_off) + 8 + 4;
            bad[info_off] = 0xFF;
            bad[info_off + 1] = 0xFF;
            bad[info_off + 2] = 0xFF;
            bad[info_off + 3] = 0x7F;
            patched = true;
            break;
          }
        }
        Check(patched && expect_pkg431(bad),
              "elf-reader: rela bad symbol index -> PKG-431");
      }
      {
        // Corrupt a PROGBITS section's sh_size (past the end of file).
        std::vector<uint8_t> bad = obj_bytes;
        ParsedObject good;
        std::string e;
        Check(ParseObject(obj_bytes, &good, &e),
              "elf-reader: negative setup parses (size)");
        uint64_t shoff = Rd64(obj_bytes.data() + 0x28);
        bool patched = false;
        for (const ObjSection& s : good.sections) {
          if (s.name == ".text.foo") {
            size_t off = static_cast<size_t>(shoff) + s.index * 64 + 0x20;
            for (int i = 0; i < 8; ++i) bad[off + i] = 0xFF;
            patched = true;
            break;
          }
        }
        Check(patched && expect_pkg431(bad),
              "elf-reader: section data OOB -> PKG-431");
      }
    }
  }

  // §26. L-2: self-linker symbol resolution + relocation resolution.
  {
    using namespace self_linker;
    // Helpers: build a synthetic ET_REL with the backend's writer; link it.
    auto make_obj = [](std::vector<ElfSection> secs,
                       std::vector<ElfSymbol> syms) {
      return write_elf_object(secs, syms);
    };
    auto text_sec = [](const std::string& name) {
      ElfSection s;
      s.name = name;
      s.type = kShtProgbits;
      s.flags = kShfAlloc | kShfExecinstr;
      s.align = 4;
      s.data = {0xC0, 0x03, 0x5F, 0xD6, 0x00, 0x00, 0x00, 0x94};
      return s;
    };
    auto func_sym = [](const std::string& name, const std::string& sec,
                       uint8_t bind = kStbGlobal) {
      return ElfSymbol{name, bind, kSttFunc, sec, 0, 8};
    };
    auto diag_has = [](const Diagnostics& d, const std::string& code,
                       const std::string& fragment) {
      for (const auto& item : d.items())
        if (item.code == code &&
            item.message.find(fragment) != std::string::npos)
          return true;
      return false;
    };
    // (a) Duplicate strong definition -> PKG-434, Aster's wording.
    {
      ElfSection ta = text_sec(".text.a");
      ElfSection tb = text_sec(".text.b");
      LinkInput in;
      in.objects = {make_obj({ta}, {func_sym("dup_fn", ".text.a")}),
                    make_obj({tb}, {func_sym("dup_fn", ".text.b")})};
      LinkResult out;
      Diagnostics d;
      Check(!LinkObjects(in, &out, &d) &&
                diag_has(d, "PKG-434",
                         "duplicate global symbol 'dup_fn' across input "
                         "objects"),
            "self-link: duplicate strong definition -> PKG-434");
    }
    // (b) Strong + weak definition -> strong wins, no error.
    // (c) Weak + weak definition -> first wins.
    {
      LinkInput in;
      in.objects = {
          make_obj({text_sec(".text.a")}, {func_sym("w_fn", ".text.a")}),
          make_obj({text_sec(".text.b")},
                   {func_sym("w_fn", ".text.b", 2)})};
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "self-link: strong + weak definition -> strong wins");
      auto it = out.symbols.find("w_fn");
      Check(it != out.symbols.end() &&
                it->second.kind == ResolvedSymbol::Kind::Defined &&
                out.sections[it->second.section].name == ".text.a",
            "self-link: strong + weak resolves to the strong section");
    }
    {
      LinkInput in;
      in.objects = {
          make_obj({text_sec(".text.a")},
                   {func_sym("w_fn", ".text.a", 2)}),
          make_obj({text_sec(".text.b")},
                   {func_sym("w_fn", ".text.b", 2)})};
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "self-link: weak + weak definition -> first wins");
      auto it = out.symbols.find("w_fn");
      Check(it != out.symbols.end() &&
                out.sections[it->second.section].name == ".text.a",
            "self-link: weak + weak resolves to the first section");
    }
    // (d) Undefined function with a provider -> PLT import + NEEDED.
    // (e) Undefined object with a provider -> GOT import + NEEDED.
    // (f) Undefined strong, no provider -> PKG-435 naming the symbol.
    {
      ElfSection caller = text_sec(".text.main");
      caller.relocs = {{4, kRelocCall26, "td_print", "", 0}};
      LinkInput in;
      in.objects = {make_obj(
          {caller},
          {func_sym("main", ".text.main"),
           ElfSymbol{"td_print", kStbGlobal, kSttNotype, "", 0, 0}})};
      in.sys_syms.symbols = {{"td_print", "libc.so"}};
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "self-link: undefined function with provider links");
      Check(out.import_functions ==
                std::vector<std::string>{"td_print"} &&
                out.needed == std::vector<std::string>{"libc.so"},
            "self-link: function import -> PLT set + NEEDED libc.so");
      bool plt = false;
      for (const PendingReloc& p : out.pending)
        if (p.type == kRelocCall26 &&
            p.address_kind == PendingReloc::AddressKind::Plt &&
            p.symbol_name == "td_print")
          plt = true;
      Check(plt, "self-link: CALL26 to import resolves to PLT");
    }
    {
      ElfSection tab;
      tab.name = ".data.rel.ro.tab";
      tab.type = kShtProgbits;
      tab.flags = kShfAlloc | kShfWrite;
      tab.align = 8;
      tab.data = std::vector<uint8_t>(8, 0);
      tab.relocs = {{0, kRelocAbs64, "g_obj", "", 0}};
      LinkInput in;
      in.objects = {make_obj(
          {tab},
          {ElfSymbol{"g_obj", kStbGlobal, kSttObject, "", 0, 0}})};
      in.sys_syms.symbols = {{"g_obj", "libandroid.so"}};
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "self-link: undefined object with provider links");
      Check(out.import_objects == std::vector<std::string>{"g_obj"} &&
                out.needed == std::vector<std::string>{"libandroid.so"},
            "self-link: object import -> GOT set + NEEDED libandroid.so");
      bool globdat = false;
      for (const PendingReloc& p : out.pending)
        if (p.type == kRelocAbs64 &&
            p.dynamic_kind == PendingReloc::DynamicKind::GlobDat &&
            p.symbol_name == "g_obj")
          globdat = true;
      Check(globdat, "self-link: ABS64 to import resolves to GLOB_DAT");
    }
    {
      ElfSection caller = text_sec(".text.main");
      caller.relocs = {{4, kRelocCall26, "nope", "", 0}};
      LinkInput in;
      in.objects = {make_obj(
          {caller},
          {func_sym("main", ".text.main"),
           ElfSymbol{"nope", kStbGlobal, kSttNotype, "", 0, 0}})};
      LinkResult out;
      Diagnostics d;
      Check(!LinkObjects(in, &out, &d) &&
                diag_has(d, "PKG-435", "undefined reference to 'nope'"),
            "self-link: undefined strong, no provider -> PKG-435");
    }
    // (g) Weak undefined function, no provider -> PLT import, no NEEDED.
    // (h) Weak undefined object, no provider -> GOT import, no NEEDED.
    {
      ElfSection caller = text_sec(".text.main");
      caller.relocs = {{4, kRelocCall26, "wcall", "", 0}};
      LinkInput in;
      in.objects = {make_obj(
          {caller},
          {func_sym("main", ".text.main"),
           ElfSymbol{"wcall", 2, kSttNotype, "", 0, 0}})};
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "self-link: weak undefined function links (no provider)");
      Check(out.import_functions == std::vector<std::string>{"wcall"} &&
                out.needed.empty(),
            "self-link: weak function import has no NEEDED");
    }
    {
      ElfSection tab;
      tab.name = ".data.rel.ro.tab";
      tab.type = kShtProgbits;
      tab.flags = kShfAlloc | kShfWrite;
      tab.align = 8;
      tab.data = std::vector<uint8_t>(8, 0);
      tab.relocs = {{0, kRelocAbs64, "wdata", "", 0}};
      LinkInput in;
      in.objects = {make_obj(
          {tab}, {ElfSymbol{"wdata", 2, kSttObject, "", 0, 0}})};
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "self-link: weak undefined object links (no provider)");
      Check(out.import_objects == std::vector<std::string>{"wdata"} &&
                out.needed.empty(),
            "self-link: weak object import has no NEEDED");
    }
    // (i) Relocation resolution details (all seven types + section targets).
    {
      ElfSection text = text_sec(".text.main");
      text.relocs = {
          {4, kRelocCall26, "helper", "", 0},
          {0, kRelocJump26, "helper", "", 0},
      };
      ElfSection ro;
      ro.name = ".rodata.str";
      ro.type = kShtProgbits;
      ro.flags = kShfAlloc;
      ro.align = 1;
      ro.data = {'a', 'b', '\0', '\0'};
      ElfSection vtab;
      vtab.name = ".data.rel.ro.vtab";
      vtab.type = kShtProgbits;
      vtab.flags = kShfAlloc | kShfWrite;
      vtab.align = 8;
      vtab.data = std::vector<uint8_t>(16, 0);
      vtab.relocs = {{0, kRelocAbs64, "helper", "", 0},
                     {8, kRelocAbs64, "", ".rodata.str", 0}};
      ElfSection code2 = text_sec(".text.addr");
      code2.relocs = {{0, kRelocAdrPrelPgHi21, "", ".rodata.str", 0},
                      {4, kRelocAddAbsLo12Nc, "", ".rodata.str", 0},
                      {0, kRelocAdrPrelPgHi21, "helper", "", 0},
                      {4, kRelocAddAbsLo12Nc, "helper", "", 0}};
      ElfSection eh;
      eh.name = ".eh_frame";
      eh.type = kShtProgbits;
      eh.flags = kShfAlloc;
      eh.align = 8;
      eh.data = std::vector<uint8_t>(16, 0);
      eh.relocs = {{8, kRelocPrel64, "", ".text.main", 0}};
      ElfSection dbg;
      dbg.name = ".debug_info";
      dbg.type = kShtProgbits;
      dbg.flags = 0;
      dbg.align = 1;
      dbg.data = std::vector<uint8_t>(8, 0);
      dbg.relocs = {{0, kRelocPrel32, "helper", "", 0}};
      ElfSection helper = text_sec(".text.helper");
      LinkInput in;
      in.objects = {make_obj({text, ro, vtab, code2, eh, dbg, helper},
                             {func_sym("main", ".text.main"),
                              func_sym("addr", ".text.addr"),
                              func_sym("helper", ".text.helper")})};
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "self-link: seven-type object links");
      auto find_pending = [&](uint32_t type, const std::string& sec) {
        for (const PendingReloc& p : out.pending)
          if (p.type == type &&
              out.sections[p.section].name == sec)
            return &p;
        return static_cast<const PendingReloc*>(nullptr);
      };
      auto helper_sec = [&] {
        for (size_t i = 0; i < out.sections.size(); ++i)
          if (out.sections[i].name == ".text.helper") return i;
        return SIZE_MAX;
      }();
      const PendingReloc* call26 = find_pending(kRelocCall26, ".text.main");
      const PendingReloc* jump26 = find_pending(kRelocJump26, ".text.main");
      Check(call26 != nullptr &&
                call26->address_kind ==
                    PendingReloc::AddressKind::Defined &&
                call26->target_section == helper_sec &&
                call26->target_offset == 0,
            "self-link: CALL26 to defined resolves direct");
      Check(jump26 != nullptr &&
                jump26->address_kind ==
                    PendingReloc::AddressKind::Defined &&
                jump26->target_section == helper_sec,
            "self-link: JUMP26 to defined resolves direct");
      const PendingReloc* adrp_sec =
          find_pending(kRelocAdrPrelPgHi21, ".text.addr");
      Check(adrp_sec != nullptr &&
                adrp_sec->address_kind ==
                    PendingReloc::AddressKind::Defined &&
                out.sections[adrp_sec->target_section].name ==
                    ".rodata.str",
            "self-link: ADRP to section symbol resolves direct");
      // The second ADRP in .text.addr targets the named global -> GOT.
      bool adrp_got = false;
      for (const PendingReloc& p : out.pending)
        if (p.type == kRelocAdrPrelPgHi21 &&
            out.sections[p.section].name == ".text.addr" &&
            p.address_kind == PendingReloc::AddressKind::Got &&
            p.symbol_name == "helper")
          adrp_got = true;
      Check(adrp_got,
            "self-link: ADRP to named defined global resolves to GOT");
      bool abs64_dyn = false, abs64_rel = false;
      for (const PendingReloc& p : out.pending)
        if (p.type == kRelocAbs64 &&
            out.sections[p.section].name == ".data.rel.ro.vtab") {
          if (p.dynamic_kind == PendingReloc::DynamicKind::Abs64 &&
              p.symbol_name == "helper")
            abs64_dyn = true;
          if (p.dynamic_kind == PendingReloc::DynamicKind::Relative)
            abs64_rel = true;
        }
      Check(abs64_dyn,
            "self-link: ABS64 to defined named resolves to dynamic ABS64");
      Check(abs64_rel,
            "self-link: ABS64 to section symbol resolves to RELATIVE");
      const PendingReloc* prel64 = find_pending(kRelocPrel64, ".eh_frame");
      const PendingReloc* prel32 = find_pending(kRelocPrel32, ".debug_info");
      Check(prel64 != nullptr &&
                prel64->address_kind ==
                    PendingReloc::AddressKind::Defined,
            "self-link: PREL64 to defined resolves direct");
      Check(prel32 != nullptr &&
                prel32->address_kind ==
                    PendingReloc::AddressKind::Defined,
            "self-link: PREL32 to defined resolves direct");
    }
    // (i2) Negative relocation cases.
    {
      // CALL26 to a defined OBJECT -> PKG-437.
      ElfSection caller = text_sec(".text.main");
      caller.relocs = {{4, kRelocCall26, "gvar", "", 0}};
      ElfSection data;
      data.name = ".data.rel.ro.g";
      data.type = kShtProgbits;
      data.flags = kShfAlloc | kShfWrite;
      data.align = 8;
      data.data = std::vector<uint8_t>(8, 0);
      LinkInput in;
      in.objects = {make_obj(
          {caller, data},
          {func_sym("main", ".text.main"),
           ElfSymbol{"gvar", kStbGlobal, kSttObject, ".data.rel.ro.g", 0,
                     8}})};
      LinkResult out;
      Diagnostics d;
      Check(!LinkObjects(in, &out, &d) && HasCode(d, "PKG-437"),
            "self-link: CALL26 to defined object -> PKG-437");
    }
    {
      // PREL64 to an import -> PKG-437.
      ElfSection eh;
      eh.name = ".eh_frame";
      eh.type = kShtProgbits;
      eh.flags = kShfAlloc;
      eh.align = 8;
      eh.data = std::vector<uint8_t>(16, 0);
      eh.relocs = {{8, kRelocPrel64, "ext_fn", "", 0}};
      LinkInput in;
      in.objects = {make_obj(
          {eh},
          {ElfSymbol{"ext_fn", kStbGlobal, kSttNotype, "", 0, 0}})};
      in.sys_syms.symbols = {{"ext_fn", "libc.so"}};
      LinkResult out;
      Diagnostics d;
      Check(!LinkObjects(in, &out, &d) && HasCode(d, "PKG-437"),
            "self-link: PREL64 to import -> PKG-437");
    }
    {
      // Unknown relocation type -> PKG-436.
      ElfSection text = text_sec(".text.main");
      text.relocs = {{0, 1027, "helper", "", 0}};  // R_AARCH64_RELATIVE
      LinkInput in;
      in.objects = {make_obj(
          {text},
          {func_sym("main", ".text.main"),
           func_sym("helper", ".text.main")})};
      LinkResult out;
      Diagnostics d;
      Check(!LinkObjects(in, &out, &d) && HasCode(d, "PKG-436"),
            "self-link: unknown relocation type -> PKG-436");
    }
    // (j) Archive: only the member providing a needed symbol is pulled.
    {
      auto make_archive = [](const std::vector<std::pair<std::string,
                                                          std::vector<uint8_t>>>&
                                  members) {
        std::vector<uint8_t> ar = {'!', '<', 'a', 'r', 'c', 'h', '>', '\n'};
        auto append = [&](const std::string& name,
                          const std::vector<uint8_t>& bytes) {
          std::string header = name + "/";
          header.resize(16, ' ');
          std::string h = header + "0           " + "0     " + "0     " +
                          "100644  " + std::to_string(bytes.size());
          h.resize(58, ' ');
          h += "`\n";
          ar.insert(ar.end(), h.begin(), h.end());
          ar.insert(ar.end(), bytes.begin(), bytes.end());
          if (bytes.size() % 2 == 1) ar.push_back('\n');
        };
        for (const auto& m : members) append(m.first, m.second);
        return ar;
      };
      ElfSection helper = text_sec(".text.helper");
      ElfSection unused = text_sec(".text.unused");
      std::vector<uint8_t> helper_o =
          make_obj({helper}, {func_sym("helper_func", ".text.helper")});
      std::vector<uint8_t> unused_o =
          make_obj({unused}, {func_sym("unused_func", ".text.unused")});
      ElfSection caller = text_sec(".text.main");
      caller.relocs = {{4, kRelocCall26, "helper_func", "", 0}};
      LinkInput in;
      in.objects = {make_obj(
          {caller},
          {func_sym("main", ".text.main"),
           ElfSymbol{"helper_func", kStbGlobal, kSttNotype, "", 0, 0}})};
      in.archives = {make_archive(
          {{"helper.o", helper_o}, {"unused.o", unused_o}})};
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "self-link: archive pull links");
      Check(out.pulled_archive_members ==
                std::vector<std::string>{"helper.o"},
            "self-link: only the needed archive member is pulled");
      bool has_helper = false, has_unused = false;
      for (const MergedSection& s : out.sections) {
        if (s.name == ".text.helper") has_helper = true;
        if (s.name == ".text.unused") has_unused = true;
      }
      Check(has_helper && !has_unused,
            "self-link: pulled member's sections merged, other member's not");
    }
    // (k) Archive member with the wrong machine -> PKG-431.
    {
      ElfSection helper = text_sec(".text.helper");
      std::vector<uint8_t> helper_o =
          make_obj({helper}, {func_sym("helper_func", ".text.helper")});
      helper_o[0x12] = 62;  // e_machine = x86-64
      helper_o[0x13] = 0;
      std::vector<uint8_t> ar = {'!', '<', 'a', 'r', 'c', 'h', '>', '\n'};
      std::string header = "helper.o/";
      header.resize(16, ' ');
      std::string h = header + "0           " + "0     " + "0     " +
                      "100644  " + std::to_string(helper_o.size());
      h.resize(58, ' ');
      h += "`\n";
      ar.insert(ar.end(), h.begin(), h.end());
      ar.insert(ar.end(), helper_o.begin(), helper_o.end());
      LinkInput in;
      in.objects = {make_obj({text_sec(".text.main")},
                             {func_sym("main", ".text.main")})};
      in.archives = {ar};
      LinkResult out;
      Diagnostics d;
      Check(!LinkObjects(in, &out, &d) && HasCode(d, "PKG-431"),
            "self-link: archive member with wrong machine -> PKG-431");
    }
    // (l) COMMON symbol: allocated in the synthetic `.bss.common`.
    {
      std::string common_o = (tmp / "common.o").string();
      Check(CompileFixture((fixtures / "common.c").string(), common_o,
                           "-fcommon"),
            "self-link: compile common fixture");
      std::vector<uint8_t> common_bytes;
      Check(ReadFileBytes(common_o, &common_bytes),
            "self-link: read common .o");
      LinkInput in;
      in.objects = {common_bytes};
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "self-link: COMMON object links");
      auto it = out.symbols.find("shared_counter");
      bool in_common = false;
      if (it != out.symbols.end() &&
          it->second.kind == ResolvedSymbol::Kind::Defined)
        in_common =
            out.sections[it->second.section].name == ".bss.common";
      Check(in_common,
            "self-link: COMMON symbol allocated in .bss.common");
    }
    // (l2) L-3 correction: ABS64 in .init_array/.fini_array to a named
    // defined function resolves to RELATIVE, not symbolic ABS64
    // (lld ground truth, §2.2 E-11: init/fini entries are filled by
    // R_AARCH64_RELATIVE).
    {
      ElfSection init;
      init.name = ".init_array";
      init.type = 14;  // SHT_INIT_ARRAY
      init.flags = kShfAlloc | kShfWrite;
      init.align = 8;
      init.data = std::vector<uint8_t>(8, 0);
      init.relocs = {{0, kRelocAbs64, "init_fn", "", 0}};
      ElfSection text = text_sec(".text.init");
      LinkInput in;
      in.objects = {make_obj({init, text},
                             {func_sym("init_fn", ".text.init")})};
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "self-link: .init_array object links");
      bool relative = false;
      for (const PendingReloc& p : out.pending)
        if (p.type == kRelocAbs64 &&
            out.sections[p.section].name == ".init_array" &&
            p.dynamic_kind == PendingReloc::DynamicKind::Relative)
          relative = true;
      Check(relative,
            "self-link: ABS64 in .init_array resolves to RELATIVE");
    }
    // (m) Merge order: R, RE, RW (NOBITS last), non-alloc.
    {
      ElfSection t = text_sec(".text.a");
      ElfSection bss;
      bss.name = ".bss.y";
      bss.type = kShtNobits;
      bss.flags = kShfAlloc | kShfWrite;
      bss.align = 8;
      bss.is_nobits = true;
      bss.nobits_size = 8;
      ElfSection ro;
      ro.name = ".rodata.str";
      ro.type = kShtProgbits;
      ro.flags = kShfAlloc;
      ro.align = 1;
      ro.data = {'x', '\0'};
      ElfSection rw;
      rw.name = ".data.rel.ro.x";
      rw.type = kShtProgbits;
      rw.flags = kShfAlloc | kShfWrite;
      rw.align = 8;
      rw.data = std::vector<uint8_t>(8, 0);
      ElfSection dbg;
      dbg.name = ".debug_line";
      dbg.type = kShtProgbits;
      dbg.flags = 0;
      dbg.align = 1;
      dbg.data = std::vector<uint8_t>(4, 0);
      ElfSection comment;
      comment.name = ".comment";
      comment.type = kShtProgbits;
      comment.flags = 0;
      comment.align = 1;
      comment.data = {'T', 'D'};
      LinkInput in;
      in.objects = {make_obj({t, bss, ro, rw, dbg, comment},
                             {func_sym("a", ".text.a")})};
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "self-link: merge-order object links");
      std::vector<std::string> names;
      for (const MergedSection& s : out.sections) names.push_back(s.name);
      Check(names == std::vector<std::string>{".rodata.str", ".text.a",
                                              ".data.rel.ro.x", ".bss.y",
                                              ".debug_line", ".comment"},
            "self-link: merged sections in R/RE/RW/non-alloc order");
    }
    // (n) Prebuilt `.so`: exports resolve; stripped (empty) does not.
    {
      ElfSection caller = text_sec(".text.main");
      caller.relocs = {{4, kRelocCall26, "ext_fn", "", 0}};
      LinkInput in;
      in.objects = {make_obj(
          {caller},
          {func_sym("main", ".text.main"),
           ElfSymbol{"ext_fn", kStbGlobal, kSttNotype, "", 0, 0}})};
      in.prebuilt_sos = {PrebuiltSharedLib{"libfoo.so", {"ext_fn"}}};
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "self-link: prebuilt .so export resolves");
      Check(out.needed == std::vector<std::string>{"libfoo.so"},
            "self-link: prebuilt .so contributes DT_NEEDED");
    }
    {
      ElfSection caller = text_sec(".text.main");
      caller.relocs = {{4, kRelocCall26, "ext_fn", "", 0}};
      LinkInput in;
      in.objects = {make_obj(
          {caller},
          {func_sym("main", ".text.main"),
           ElfSymbol{"ext_fn", kStbGlobal, kSttNotype, "", 0, 0}})};
      in.prebuilt_sos = {PrebuiltSharedLib{"libfoo.so", {}}};
      in.sys_syms.symbols = {{"ext_fn", "libc.so"}};
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "self-link: stripped prebuilt .so falls through to sys list");
      Check(out.needed == std::vector<std::string>{"libc.so"},
            "self-link: stripped prebuilt .so does not shadow sys lookup");
    }
  }

  // §27. L-3: `.so` write-out.
  {
    using namespace self_linker;
    auto u16 = [](const std::vector<uint8_t>& b, size_t off) {
      return static_cast<uint16_t>(b[off] | (b[off + 1] << 8));
    };
    auto u32 = [](const std::vector<uint8_t>& b, size_t off) {
      uint32_t v = 0;
      for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(b[off + i]) << (i * 8);
      return v;
    };
    auto u64 = [](const std::vector<uint8_t>& b, size_t off) {
      uint64_t v = 0;
      for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(b[off + i]) << (i * 8);
      return v;
    };
    auto readelf_text = [&](const std::string& path,
                            const std::string& args) {
      std::string out_path = (tmp / "l3-readelf.txt").string();
      SystemOk("aarch64-linux-gnu-readelf " + args + " \"" + path +
               "\" > \"" + out_path + "\" 2>&1");
      std::vector<uint8_t> bytes;
      if (!ReadFileBytes(out_path, &bytes)) return std::string();
      return std::string(bytes.begin(), bytes.end());
    };
    auto readelf_has = [&](const std::string& path,
                           const std::string& args,
                           const std::string& needle) {
      return readelf_text(path, args).find(needle) != std::string::npos;
    };
    // Object A: main (calls helper + ext_fn, takes .rodata.str's
    // address), .rodata.str, vtable with ABS64s, .eh_frame with one
    // FDE, .debug_info, helper, a .bss global.
    ElfSection text_main;
    text_main.name = ".text.main";
    text_main.type = kShtProgbits;
    text_main.flags = kShfAlloc | kShfExecinstr;
    text_main.align = 4;
    text_main.data = {0x00, 0x00, 0x00, 0x94,  // BL (CALL26 helper)
                      0x00, 0x00, 0x00, 0x94,  // BL (CALL26 ext_fn)
                      0x00, 0x00, 0x00, 0x90,  // ADRP (.rodata.str)
                      0x00, 0x00, 0x00, 0x91};  // ADD (.rodata.str)
    text_main.relocs = {{0, kRelocCall26, "helper", "", 0},
                        {4, kRelocCall26, "ext_fn", "", 0},
                        {8, kRelocAdrPrelPgHi21, "", ".rodata.str", 0},
                        {12, kRelocAddAbsLo12Nc, "", ".rodata.str", 0}};
    ElfSection ro;
    ro.name = ".rodata.str";
    ro.type = kShtProgbits;
    ro.flags = kShfAlloc;
    ro.align = 1;
    ro.data = {'h', 'e', 'l', 'l', 'o', '\0'};
    ElfSection vtab;
    vtab.name = ".data.rel.ro.vtab";
    vtab.type = kShtProgbits;
    vtab.flags = kShfAlloc | kShfWrite;
    vtab.align = 8;
    vtab.data = std::vector<uint8_t>(16, 0);
    vtab.relocs = {{0, kRelocAbs64, "helper", "", 0},
                   {8, kRelocAbs64, "", ".rodata.str", 0}};
    // Minimal .eh_frame: one CIE (FDE encoding pcrel+sdata8) + one FDE
    // covering .text.main (PREL64 initial_location).
    ElfSection eh;
    eh.name = ".eh_frame";
    eh.type = kShtProgbits;
    eh.flags = kShfAlloc;
    eh.align = 8;
    eh.data = {
        0x10, 0x00, 0x00, 0x00,  // CIE length 16
        0x00, 0x00, 0x00, 0x00,  // CIE_id 0
        0x01,                    // version 1
        0x7a, 0x52, 0x00,        // augmentation "zR\0"
        0x01,                    // code_align 1
        0x78,                    // data_align -8
        0x1e,                    // return_address_register 30
        0x01,                    // augmentation length 1
        0x1c,                    // FDE encoding: pcrel + sdata8
        0x0c, 0x1f, 0x00,        // DW_CFA_def_cfa r31, 0
        0x15, 0x00, 0x00, 0x00,  // FDE length 21
        0x14, 0x00, 0x00, 0x00,  // CIE_pointer 20
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // initial_location
        0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // address_range 16
        0x00};                   // DW_CFA_nop
    eh.relocs = {{28, kRelocPrel64, "", ".text.main", 0}};
    ElfSection dbg;
    dbg.name = ".debug_info";
    dbg.type = kShtProgbits;
    dbg.flags = 0;
    dbg.align = 1;
    dbg.data = std::vector<uint8_t>(8, 0);
    dbg.relocs = {{0, kRelocPrel32, "helper", "", 0}};
    ElfSection text_helper;
    text_helper.name = ".text.helper";
    text_helper.type = kShtProgbits;
    text_helper.flags = kShfAlloc | kShfExecinstr;
    text_helper.align = 4;
    text_helper.data = {0xC0, 0x03, 0x5F, 0xD6,  // ret
                        0x1F, 0x20, 0x03, 0xD5};  // nop (size 8 = symbol size)
    ElfSection bss_g;
    bss_g.name = ".bss.g";
    bss_g.type = kShtNobits;
    bss_g.flags = kShfAlloc | kShfWrite;
    bss_g.align = 8;
    bss_g.is_nobits = true;
    bss_g.nobits_size = 8;
    // Object B: tail-calls helper (cross-object, defined -> PLT),
    // takes an import object's address (GLOB_DAT) and its own string.
    ElfSection text_main2;
    text_main2.name = ".text.main2";
    text_main2.type = kShtProgbits;
    text_main2.flags = kShfAlloc | kShfExecinstr;
    text_main2.align = 4;
    text_main2.data = {0x00, 0x00, 0x00, 0x14,  // B (JUMP26 helper)
                       0xC0, 0x03, 0x5F, 0xD6};  // ret
    text_main2.relocs = {{0, kRelocJump26, "helper", "", 0}};
    ElfSection ro2;
    ro2.name = ".rodata.str2";
    ro2.type = kShtProgbits;
    ro2.flags = kShfAlloc;
    ro2.align = 1;
    ro2.data = {'b', 'y', 'e', '\0'};
    ElfSection tab;
    tab.name = ".data.rel.ro.tab";
    tab.type = kShtProgbits;
    tab.flags = kShfAlloc | kShfWrite;
    tab.align = 8;
    tab.data = std::vector<uint8_t>(16, 0);
    tab.relocs = {{0, kRelocAbs64, "g_obj", "", 0},
                  {8, kRelocAbs64, "", ".rodata.str2", 0}};
    auto func_sym = [](const std::string& name, const std::string& sec) {
      return ElfSymbol{name, kStbGlobal, kSttFunc, sec, 0, 8};
    };
    LinkInput in;
    in.objects = {
        write_elf_object({text_main, ro, vtab, eh, dbg, text_helper, bss_g},
                         {func_sym("main", ".text.main"),
                          func_sym("helper", ".text.helper"),
                          ElfSymbol{"gvar", kStbGlobal, kSttObject, ".bss.g",
                                   0, 8},
                          ElfSymbol{"ext_fn", kStbGlobal, kSttNotype, "", 0,
                                   0}}),
        write_elf_object({text_main2, ro2, tab},
                         {func_sym("main2", ".text.main2"),
                          ElfSymbol{"helper", kStbGlobal, kSttNotype, "", 0,
                                   0},  // UND: cross-object call target
                          ElfSymbol{"g_obj", kStbGlobal, kSttObject, "", 0,
                                   0}})};
    in.sys_syms.symbols = {{"ext_fn", "libc.so"},
                           {"g_obj", "libandroid.so"}};
    LinkResult lr;
    Diagnostics ld;
    Check(LinkObjects(in, &lr, &ld) && !ld.has_errors(),
          "so-write: link inputs for L-3");
    WrittenSo so;
    Diagnostics d;
    SoWriterOptions opts;
    Check(WriteSharedObject(lr, opts, &so, &d) && !d.has_errors(),
          "so-write: WriteSharedObject succeeds");
    Check(so.plt_stubs == 2 && so.got_slots == 1 &&
              so.rela_dyn_count == 5 && so.relacount == 3 &&
              so.rela_plt_count == 2 && so.dynsym_count == 7 &&
              so.fde_count == 1,
          "so-write: counts (2 PLT stubs, 1 GOT slot, 5 .rela.dyn, "
          "RELACOUNT 3, 2 .rela.plt, 7 .dynsym, 1 FDE — the 5th "
          ".rela.dyn / 3rd RELATIVE is the __dso_handle slot, D-INT-127)");
    std::string so_path = (tmp / "l3.so").string();
    Check(WriteFileBytes(so_path, so.bytes), "so-write: write l3.so");
    // ELF header: ET_DYN, AArch64, entry 0, 9 program headers.
    Check(so.bytes.size() > 64 && so.bytes[0] == 0x7f &&
              so.bytes[1] == 'E' && so.bytes[2] == 'L' &&
              so.bytes[3] == 'F' && u16(so.bytes, 16) == 3 &&
              u16(so.bytes, 18) == 183 && u64(so.bytes, 24) == 0 &&
              u16(so.bytes, 56) == 9,
          "so-write: ELF header (ET_DYN, AArch64, entry 0, 9 phdrs)");
    // Dynamic segment (readelf): NEEDED order, BIND_NOW, RELACOUNT,
    // no SONAME, no VERNEED/VERSYM (first round omits them).
    Check(readelf_has(so_path, "-d", "libandroid.so") &&
              readelf_has(so_path, "-d", "libc.so") &&
              readelf_has(so_path, "-d", "BIND_NOW") &&
              readelf_has(so_path, "-d", "RELACOUNT") &&
              !readelf_has(so_path, "-d", "SONAME") &&
              !readelf_has(so_path, "-d", "VERNEED") &&
              !readelf_has(so_path, "-d", "VERSYM"),
          "so-write: dynamic segment (NEEDED, BIND_NOW, RELACOUNT, no "
          "SONAME/VERNEED)");
    // Program headers: DYNAMIC, GNU_RELRO, GNU_EH_FRAME; no NOTE.
    // LOAD alignment is 16KB.
    Check(readelf_has(so_path, "-l", "GNU_RELRO") &&
              readelf_has(so_path, "-l", "GNU_EH_FRAME") &&
              readelf_has(so_path, "-l", "DYNAMIC") &&
              readelf_has(so_path, "-l", "0x4000") &&
              !readelf_has(so_path, "-l", "NOTE"),
          "so-write: program headers (RELRO/EH_FRAME/DYNAMIC, 16KB "
          "align, no NOTE)");
    // Relocations: all four dynamic types present (wide output: plain
    // readelf truncates the long type names).
    Check(readelf_has(so_path, "-rW", "R_AARCH64_JUMP_SLOT") &&
              readelf_has(so_path, "-rW", "R_AARCH64_GLOB_DAT") &&
              readelf_has(so_path, "-rW", "R_AARCH64_RELATIVE") &&
              readelf_has(so_path, "-rW", "R_AARCH64_ABS64"),
          "so-write: .rela.dyn/.rela.plt carry all four types");
    // .dynsym: defined + imports, weak/strong as resolved.
    Check(readelf_has(so_path, "--dyn-syms", "helper") &&
              readelf_has(so_path, "--dyn-syms", "ext_fn") &&
              readelf_has(so_path, "--dyn-syms", "g_obj") &&
              readelf_has(so_path, "--dyn-syms", "main2"),
          "so-write: .dynsym holds defined + imported symbols");
    // PLT0 first word + stub immediates (lld form, verified against
    // the real bridge2 .so dump).
    {
      uint64_t plt_off = so.section_offsets[".plt"];
      uint64_t got_plt = so.got_plt_addr;
      uint64_t plt = so.plt_addr;
      Check(u32(so.bytes, plt_off + 0) == 0xa9bf7bf0,
            "so-write: PLT0 starts with stp x16, x30, [sp, #-16]!");
      // Stub 0 is ext_fn (first import): adrp/ldr/add/br with the
      // slot's low 12 bits in both LDR and ADD immediates.
      uint64_t stub0 = plt + 32;
      uint64_t slot0 = got_plt + 24;
      uint32_t adrp = u32(so.bytes, plt_off + 32);
      uint32_t ldr = u32(so.bytes, plt_off + 36);
      uint32_t add = u32(so.bytes, plt_off + 40);
      uint32_t br = u32(so.bytes, plt_off + 44);
      uint32_t lo12 = static_cast<uint32_t>(slot0 & 0xfff);
      Check((adrp & 0x9f000000u) == 0x90000000u &&
                (ldr & 0xfffffc00u) ==
                    (0xf9400000u | ((lo12 / 8) << 10)) &&
                (ldr & 0x3ffu) == ((16 << 5) | 17) &&
                (add & 0xffc00000u) == 0x91000000u &&
                ((add >> 10) & 0xfff) == lo12 &&
                (add & 0x3ffu) == ((16 << 5) | 16) &&
                br == 0xd61f0220,
            "so-write: PLT stub is adrp/ldr/add/br with GOT-slot "
            "immediates");
      // The BL in .text.main+4 targets the ext_fn stub; the BL at +0
      // targets the helper stub (plt+48).
      uint64_t text_off = so.section_offsets[".text"];
      uint64_t text_addr = so.section_addrs[".text"];
      auto bl_target = [&](size_t at) {
        uint32_t insn = u32(so.bytes, text_off + at);
        int32_t imm26 = static_cast<int32_t>(insn & 0x3ffffffu);
        if ((imm26 & 0x2000000) != 0) imm26 -= 0x4000000;
        return text_addr + at +
               (static_cast<uint64_t>(imm26) << 2);
      };
      Check(bl_target(4) == stub0,
            "so-write: CALL26 to import patched to its PLT stub");
      Check(bl_target(0) == plt + 48,
            "so-write: CALL26 to defined function patched to its PLT "
            "stub");
      // The ADRP+ADD at .text.main+8/+12 target .rodata.str directly.
      uint32_t adrp_insn = u32(so.bytes, text_off + 8);
      uint32_t immlo = (adrp_insn >> 29) & 0x3;
      uint32_t immhi = (adrp_insn >> 5) & 0x7ffff;
      int32_t raw_delta =
          static_cast<int32_t>((immhi << 2) | immlo);
      if ((raw_delta & 0x100000) != 0) raw_delta -= 0x200000;
      int64_t page_delta = raw_delta;
      uint64_t rodata_page = so.section_addrs[".rodata"] & ~0xfffULL;
      uint64_t patch_page = (text_addr + 8) & ~0xfffULL;
      Check(patch_page + (static_cast<uint64_t>(page_delta) << 12) ==
                rodata_page,
            "so-write: ADRP to section symbol patched to .rodata page");
      uint32_t add_insn = u32(so.bytes, text_off + 12);
      Check(((add_insn >> 10) & 0xfff) ==
                (so.section_addrs[".rodata"] & 0xfff),
            "so-write: ADD lo12 patched to .rodata offset");
    }
    // .eh_frame_hdr: version/encodings/count + the FDE entry points
    // inside .eh_frame.
    {
      uint64_t hdr_off = so.section_offsets[".eh_frame_hdr"];
      uint64_t hdr_addr = so.section_addrs[".eh_frame_hdr"];
      uint64_t eh_addr = so.section_addrs[".eh_frame"];
      uint64_t eh_size = 0;
      {
        // .eh_frame size from the section list: the merged .eh_frame
        // holds one CIE (20) + one FDE (25) = 45 bytes.
        eh_size = 45;
      }
      Check(so.bytes[hdr_off + 0] == 1 && so.bytes[hdr_off + 1] == 0x1b &&
                so.bytes[hdr_off + 2] == 0x03 &&
                so.bytes[hdr_off + 3] == 0x3b &&
                u32(so.bytes, hdr_off + 8) == 1,
            "so-write: .eh_frame_hdr header (v1, 1b/03/3b, 1 FDE)");
      int32_t loc = static_cast<int32_t>(u32(so.bytes, hdr_off + 12));
      int32_t fde = static_cast<int32_t>(u32(so.bytes, hdr_off + 16));
      uint64_t loc_addr = hdr_addr + static_cast<uint64_t>(loc);
      uint64_t fde_addr = hdr_addr + static_cast<uint64_t>(fde);
      Check(loc_addr == so.section_addrs[".text"] &&
                fde_addr >= eh_addr && fde_addr < eh_addr + eh_size,
            "so-write: .eh_frame_hdr entry (initial_location = "
            ".text.main, FDE inside .eh_frame)");
    }
    // .symtab present unless stripped; debug sections follow the flag.
    Check(readelf_has(so_path, "-S", ".symtab") &&
              readelf_has(so_path, "-S", ".debug_info"),
          "so-write: .symtab + .debug_info kept by default (S4-L-8)");
    {
      WrittenSo so_stripped;
      Diagnostics d2;
      SoWriterOptions strip_opts;
      strip_opts.strip = true;
      Check(WriteSharedObject(lr, strip_opts, &so_stripped, &d2) &&
                !d2.has_errors(),
            "so-write: stripped WriteSharedObject succeeds");
      std::string stripped_path = (tmp / "l3-stripped.so").string();
      Check(WriteFileBytes(stripped_path, so_stripped.bytes),
            "so-write: write stripped l3.so");
      Check(!readelf_has(stripped_path, "-S", ".symtab") &&
                !readelf_has(stripped_path, "-S", ".debug_info"),
            "so-write: strip omits .symtab + .debug_info");
    }
    // .init_array: emitted with INIT_ARRAY tags + a RELATIVE reloc.
    {
      ElfSection init;
      init.name = ".init_array";
      init.type = 14;  // SHT_INIT_ARRAY
      init.flags = kShfAlloc | kShfWrite;
      init.align = 8;
      init.data = std::vector<uint8_t>(8, 0);
      init.relocs = {{0, kRelocAbs64, "init_fn", "", 0}};
      ElfSection text_init;
      text_init.name = ".text.init";
      text_init.type = kShtProgbits;
      text_init.flags = kShfAlloc | kShfExecinstr;
      text_init.align = 4;
      text_init.data = {0xC0, 0x03, 0x5F, 0xD6,  // ret
                        0x1F, 0x20, 0x03, 0xD5};  // nop (size 8 = symbol size)
      LinkInput in2;
      in2.objects = {write_elf_object(
          {init, text_init}, {func_sym("init_fn", ".text.init")})};
      LinkResult lr2;
      Diagnostics ld2;
      Check(LinkObjects(in2, &lr2, &ld2) && !ld2.has_errors(),
            "so-write: .init_array link inputs");
      WrittenSo so2;
      Diagnostics d3;
      Check(WriteSharedObject(lr2, opts, &so2, &d3) && !d3.has_errors(),
            "so-write: .init_array WriteSharedObject succeeds");
      std::string init_path = (tmp / "l3-init.so").string();
      Check(WriteFileBytes(init_path, so2.bytes),
            "so-write: write l3-init.so");
      Check(readelf_has(init_path, "-d", "INIT_ARRAY") &&
                readelf_has(init_path, "-rW", "R_AARCH64_RELATIVE"),
            "so-write: .init_array emits INIT_ARRAY tags + RELATIVE");
    }
  }

  // §28. L-4: section GC (mark/sweep, §6).
  {
    using namespace self_linker;
    auto func_sym = [](const std::string& name, const std::string& sec,
                       uint64_t size = 8) {
      return ElfSymbol{name, kStbGlobal, kSttFunc, sec, 0, size};
    };
    auto text_sec = [](const std::string& name, uint8_t byte0 = 0x00) {
      ElfSection s;
      s.name = name;
      s.type = kShtProgbits;
      s.flags = kShfAlloc | kShfExecinstr;
      s.align = 4;
      s.data = {byte0, 0x00, 0x00, 0x94, 0xC0, 0x03, 0x5F, 0xD6};
      return s;
    };
    // Object A: main (entry) calls used_fn + ext_fn, takes .rodata.str
    // and the vtable's address; dead_fn/dead_helper/dead2 are
    // unreferenced but exported GLOBALs, so they are roots under §6.3
    // (lld rule) and survive; dead_ext is imported only by dead_fn,
    // so it survives with it.
    ElfSection text_main = text_sec(".text.main");
    text_main.data = {0x00, 0x00, 0x00, 0x94,  // BL used_fn
                      0x00, 0x00, 0x00, 0x94,  // BL ext_fn
                      0x00, 0x00, 0x00, 0x90,  // ADRP .rodata.str
                      0x00, 0x00, 0x00, 0x91,  // ADD .rodata.str
                      0x00, 0x00, 0x00, 0x90,  // ADRP .data.rel.ro.vtab
                      0x00, 0x00, 0x00, 0x91,  // ADD .data.rel.ro.vtab
                      0xC0, 0x03, 0x5F, 0xD6, 0x1F, 0x20, 0x03, 0xD5};
    text_main.relocs = {{0, kRelocCall26, "used_fn", "", 0},
                        {4, kRelocCall26, "ext_fn", "", 0},
                        {8, kRelocAdrPrelPgHi21, "", ".rodata.str", 0},
                        {12, kRelocAddAbsLo12Nc, "", ".rodata.str", 0},
                        {16, kRelocAdrPrelPgHi21, "", ".data.rel.ro.vtab",
                         0},
                        {20, kRelocAddAbsLo12Nc, "", ".data.rel.ro.vtab",
                         0}};
    ElfSection text_used = text_sec(".text.used_fn");
    ElfSection text_dead = text_sec(".text.dead_fn");
    // Both words are BL: the writer patches CALL26 sites and fails
    // closed when the word is not a branch (the old 8-byte body had a
    // RET at offset 4, which never reached the writer while dead_fn
    // was swept).
    text_dead.data = {0x00, 0x00, 0x00, 0x94,  // BL dead_helper
                      0x00, 0x00, 0x00, 0x94,  // BL dead_ext
                      0xC0, 0x03, 0x5F, 0xD6};
    text_dead.relocs = {{0, kRelocCall26, "dead_helper", "", 0},
                        {4, kRelocCall26, "dead_ext", "", 0}};
    ElfSection text_dead_helper = text_sec(".text.dead_helper");
    ElfSection ro;
    ro.name = ".rodata.str";
    ro.type = kShtProgbits;
    ro.flags = kShfAlloc;
    ro.align = 1;
    ro.data = {'h', 'e', 'l', 'l', 'o', '\0'};
    ElfSection ro_dead;
    ro_dead.name = ".rodata.dead_str";
    ro_dead.type = kShtProgbits;
    ro_dead.flags = kShfAlloc;
    ro_dead.align = 1;
    ro_dead.data = {'d', 'e', 'a', 'd', '\0'};
    ElfSection vtab;
    vtab.name = ".data.rel.ro.vtab";
    vtab.type = kShtProgbits;
    vtab.flags = kShfAlloc | kShfWrite;
    vtab.align = 8;
    vtab.data = std::vector<uint8_t>(16, 0);
    vtab.relocs = {{0, kRelocAbs64, "used_fn", "", 0},
                   {8, kRelocAbs64, "", ".rodata.str", 0}};
    ElfSection dead_tab;
    dead_tab.name = ".data.rel.ro.dead_tab";
    dead_tab.type = kShtProgbits;
    dead_tab.flags = kShfAlloc | kShfWrite;
    dead_tab.align = 8;
    dead_tab.data = std::vector<uint8_t>(8, 0);
    dead_tab.relocs = {{0, kRelocAbs64, "dead_fn", "", 0}};
    // .eh_frame: CIE + FDE(dead_fn) first + FDE(main). Neither FDE
    // is dropped: dead_fn is an exported global root (§6.3), so the
    // section survives whole at 70 bytes with both CIE_pointers
    // (24, 49 — true DWARF convention: field address minus CIE start)
    // and PREL64 patch offsets (28, 53) unchanged.
    ElfSection eh;
    eh.name = ".eh_frame";
    eh.type = kShtProgbits;
    eh.flags = kShfAlloc;
    eh.align = 8;
    eh.data = {
        0x10, 0x00, 0x00, 0x00,  // CIE length 16
        0x00, 0x00, 0x00, 0x00,  // CIE_id 0
        0x01, 0x7a, 0x52, 0x00, 0x01, 0x78, 0x1e, 0x01, 0x1c, 0x0c, 0x1f,
        0x00,                    // version/aug/align/reg/enc/insns
        0x15, 0x00, 0x00, 0x00,  // FDE(dead_fn) length 21
        0x18, 0x00, 0x00, 0x00,  // CIE_pointer 24
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // initial_location
        0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // range 8
        0x00,                    // DW_CFA_nop
        0x15, 0x00, 0x00, 0x00,  // FDE(main) length 21
        0x31, 0x00, 0x00, 0x00,  // CIE_pointer 49
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // initial_location
        0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // range 16
        0x00};                   // DW_CFA_nop
    eh.relocs = {{28, kRelocPrel64, "", ".text.dead_fn", 0},
                 {53, kRelocPrel64, "", ".text.main", 0}};
    ElfSection dbg;
    dbg.name = ".debug_info";
    dbg.type = kShtProgbits;
    dbg.flags = 0;
    dbg.align = 1;
    dbg.data = std::vector<uint8_t>(8, 0);
    dbg.relocs = {{0, kRelocPrel32, "used_fn", "", 0},
                  {4, kRelocPrel32, "dead_fn", "", 0}};
    ElfSection comment;
    comment.name = ".comment";
    comment.type = kShtProgbits;
    comment.flags = 0x30;  // SHF_MERGE | SHF_STRINGS
    comment.align = 1;
    comment.data = {'t', 'e', 's', 't', '\0'};
    // Object B: main2 + a Java forwarder (both kept via gc_keep),
    // dead2 (swept).
    ElfSection text_main2 = text_sec(".text.main2");
    text_main2.relocs = {{0, kRelocCall26, "ext_fn", "", 0}};
    ElfSection text_java = text_sec(".text.Java_Foo_bar");
    ElfSection text_dead2 = text_sec(".text.dead2");
    LinkInput in;
    in.objects = {
        write_elf_object(
            {text_main, text_used, text_dead, text_dead_helper, ro,
             ro_dead, vtab, dead_tab, eh, dbg, comment},
            {func_sym("main", ".text.main", 32),
             func_sym("used_fn", ".text.used_fn"),
             func_sym("dead_fn", ".text.dead_fn", 12),
             func_sym("dead_helper", ".text.dead_helper"),
             ElfSymbol{"ext_fn", kStbGlobal, kSttNotype, "", 0, 0},
             ElfSymbol{"dead_ext", kStbGlobal, kSttNotype, "", 0, 0}}),
        write_elf_object({text_main2, text_java, text_dead2},
                         {func_sym("main2", ".text.main2"),
                          func_sym("Java_Foo_bar", ".text.Java_Foo_bar"),
                          func_sym("dead2", ".text.dead2"),
                          ElfSymbol{"ext_fn", kStbGlobal, kSttNotype, "", 0,
                                   0}})};
    in.sys_syms.symbols = {{"ext_fn", "libc.so"},
                           {"dead_ext", "liblog.so"}};
    LinkResult lr;
    Diagnostics ld;
    Check(LinkObjects(in, &lr, &ld) && !ld.has_errors(),
          "gc: link inputs for L-4");
    Check(lr.sections.size() == 14, "gc: 14 merged sections before GC");
    GcOptions gc_opts;
    gc_opts.entry_symbol = "main";
    gc_opts.gc_keep = {"main2", "Java_Foo_bar"};
    LinkResult gc;
    Diagnostics gd;
    Check(GarbageCollectSections(lr, gc_opts, &gc, &gd) && !gd.has_errors(),
          "gc: GarbageCollectSections succeeds");
    auto has_section = [&](const LinkResult& r, const std::string& name) {
      for (const MergedSection& s : r.sections)
        if (s.name == name) return true;
      return false;
    };
    Check(gc.sections.size() == 12 &&
              has_section(gc, ".text.main") &&
              has_section(gc, ".text.used_fn") &&
              has_section(gc, ".text.dead_fn") &&
              has_section(gc, ".text.dead_helper") &&
              has_section(gc, ".rodata.str") &&
              has_section(gc, ".data.rel.ro.vtab") &&
              has_section(gc, ".eh_frame") &&
              has_section(gc, ".debug_info") &&
              has_section(gc, ".comment") &&
              has_section(gc, ".text.main2") &&
              has_section(gc, ".text.Java_Foo_bar") &&
              has_section(gc, ".text.dead2"),
          "gc: 12 live sections kept (entry + keep + reachable + "
          "exported roots)");
    Check(!has_section(gc, ".rodata.dead_str") &&
              !has_section(gc, ".data.rel.ro.dead_tab"),
          "gc: 2 dead sections swept (no symbol, no referrer)");
    // dead_fn/dead_helper/dead2 are unreferenced but exported
    // GLOBAL/DEFAULT, so the new root rule (§6.3) keeps them — the old
    // expectation that they are swept was wrong.
    Check(gc.symbols.count("dead_fn") != 0 &&
              gc.symbols.count("dead_helper") != 0 &&
              gc.symbols.count("dead2") != 0 &&
              gc.symbols.count("main") != 0 &&
              gc.symbols.count("used_fn") != 0 &&
              gc.symbols.count("Java_Foo_bar") != 0,
          "gc: exported dead symbols kept as roots, live symbols kept");
    Check(gc.import_functions ==
                  std::vector<std::string>{"ext_fn", "dead_ext"} &&
              gc.needed ==
                  std::vector<std::string>{"liblog.so", "libc.so"},
          "gc: import referenced by a kept exported root survives "
          "(dead_ext + liblog.so stay with dead_fn; needed is in "
          "canonical liblog-first order)");
    // .eh_frame untouched: 70 bytes, both FDEs (dead_fn is an exported
    // global root now), CIE_pointers and PREL64 patch offsets
    // unchanged (24/49 at offsets 24/49, patches at 28/53).
    {
      const MergedSection* eh_sec = nullptr;
      for (const MergedSection& s : gc.sections)
        if (s.name == ".eh_frame") eh_sec = &s;
      Check(eh_sec != nullptr && eh_sec->size == 70,
            "gc: .eh_frame kept whole at 70 bytes (exported dead FDE "
            "kept)");
      bool cie_ptr_ok = false;
      if (eh_sec != nullptr && eh_sec->bytes.size() == 70) {
        // FDE(dead_fn) at 20, its CIE_pointer at 24; FDE(main) at 45,
        // its CIE_pointer at 49.
        uint32_t cie0 = 0, cie1 = 0;
        for (int i = 0; i < 4; ++i) {
          cie0 |= static_cast<uint32_t>(eh_sec->bytes[24 + i])
                  << (i * 8);
          cie1 |= static_cast<uint32_t>(eh_sec->bytes[49 + i])
                  << (i * 8);
        }
        cie_ptr_ok = cie0 == 24 && cie1 == 49;
      }
      size_t prel_count = 0;
      bool prel28 = false, prel53 = false;
      for (const PendingReloc& p : gc.pending)
        if (p.type == kRelocPrel64 &&
            gc.sections[p.section].name == ".eh_frame") {
          ++prel_count;
          if (p.offset == 28) prel28 = true;
          if (p.offset == 53) prel53 = true;
        }
      Check(cie_ptr_ok, "gc: .eh_frame CIE_pointers unchanged (24, 49)");
      Check(prel_count == 2 && prel28 && prel53,
            "gc: both PREL64 patches kept at 28 and 53");
    }
    // The GC'd link writes out cleanly; the .so keeps the exported
    // dead symbols in .dynsym and its .eh_frame_hdr covers two FDEs.
    {
      WrittenSo so;
      Diagnostics d;
      SoWriterOptions opts;
      Check(WriteSharedObject(gc, opts, &so, &d) && !d.has_errors(),
            "gc: GC'd link writes out");
      Check(so.fde_count == 2, "gc: written .so has 2 FDEs");
      std::string gc_path = (tmp / "l4.so").string();
      Check(WriteFileBytes(gc_path, so.bytes), "gc: write l4.so");
      auto readelf_text = [&](const std::string& args) {
        std::string out_path = (tmp / "l4-readelf.txt").string();
        SystemOk("aarch64-linux-gnu-readelf " + args + " \"" + gc_path +
                 "\" > \"" + out_path + "\" 2>&1");
        std::vector<uint8_t> bytes;
        if (!ReadFileBytes(out_path, &bytes)) return std::string();
        return std::string(bytes.begin(), bytes.end());
      };
      Check(readelf_text("--dyn-syms").find("dead_fn") !=
                std::string::npos &&
                readelf_text("--dyn-syms").find("dead2") !=
                    std::string::npos &&
                readelf_text("--dyn-syms").find("main") !=
                    std::string::npos,
            "gc: written .so .dynsym keeps exported dead symbols");
      Diagnostics rd;
      Check(CheckRootSymbolPresent(so.bytes, "main", &rd),
            "gc: PKG-432 post-check passes for the entry root");
      Diagnostics rd2;
      Check(CheckRootSymbolPresent(so.bytes, "dead_fn", &rd2),
            "gc: PKG-432 post-check passes for a kept exported root");
    }
    // PREL32 .eh_frame (L-7): the real inputs — the backend object
    // and the NDK-compiled runtime — both emit FDE initial_location
    // as PREL32/sdata4 (design §4 says PREL64, which no input
    // emits). GC used to recognise PREL64 only, so it saw no live
    // FDE and swept every .eh_frame wholesale. Same shape as the
    // PREL64 case above, with the sdata4 FDE encoding; dead_fn32 is
    // an exported GLOBAL, so under §6.3 it is a root and both FDEs
    // survive.
    {
      ElfSection text_main32 = text_sec(".text.main32");
      text_main32.relocs = {{0, kRelocCall26, "used_fn32", "", 0}};
      ElfSection text_used32 = text_sec(".text.used_fn32");
      ElfSection text_dead32 = text_sec(".text.dead_fn32");
      ElfSection eh32;
      eh32.name = ".eh_frame";
      eh32.type = kShtProgbits;
      eh32.flags = kShfAlloc;
      eh32.align = 8;
      eh32.data = {
          0x10, 0x00, 0x00, 0x00,  // CIE length 16
          0x00, 0x00, 0x00, 0x00,  // CIE_id 0
          0x01, 0x7a, 0x52, 0x00, 0x01, 0x78, 0x1e, 0x01, 0x1b, 0x0c,
          0x1f, 0x00,              // FDE encoding 0x1b (pcrel+sdata4)
          0x0d, 0x00, 0x00, 0x00,  // FDE(dead_fn32) length 13
          0x18, 0x00, 0x00, 0x00,  // CIE_pointer 24
          0x00, 0x00, 0x00, 0x00,  // initial_location (PREL32)
          0x08, 0x00, 0x00, 0x00,  // range 8
          0x00,                    // DW_CFA_nop
          0x0d, 0x00, 0x00, 0x00,  // FDE(used_fn32) length 13
          0x29, 0x00, 0x00, 0x00,  // CIE_pointer 41
          0x00, 0x00, 0x00, 0x00,  // initial_location (PREL32)
          0x10, 0x00, 0x00, 0x00,  // range 16
          0x00};                   // DW_CFA_nop
      eh32.relocs = {{28, kRelocPrel32, "", ".text.dead_fn32", 0},
                     {45, kRelocPrel32, "", ".text.used_fn32", 0}};
      LinkInput in32;
      in32.objects = {write_elf_object(
          {text_main32, text_used32, text_dead32, eh32},
          {func_sym("main32", ".text.main32"),
           func_sym("used_fn32", ".text.used_fn32"),
           func_sym("dead_fn32", ".text.dead_fn32")})};
      LinkResult lr32;
      Diagnostics ld32;
      Check(LinkObjects(in32, &lr32, &ld32) && !ld32.has_errors(),
            "gc: PREL32 eh_frame link inputs");
      GcOptions gc32_opts;
      gc32_opts.entry_symbol = "main32";
      LinkResult gc32;
      Diagnostics gd32;
      Check(GarbageCollectSections(lr32, gc32_opts, &gc32, &gd32) &&
                !gd32.has_errors(),
            "gc: PREL32 eh_frame GC succeeds");
      const MergedSection* eh32_sec = nullptr;
      for (const MergedSection& s : gc32.sections)
        if (s.name == ".eh_frame") eh32_sec = &s;
      Check(eh32_sec != nullptr && eh32_sec->size == 54,
            "gc: PREL32 .eh_frame kept whole at 54 bytes (exported "
            "dead FDE kept)");
      bool cie32_ok = false;
      if (eh32_sec != nullptr && eh32_sec->bytes.size() == 54) {
        // FDE(dead_fn32) at 20, its CIE_pointer at 24;
        // FDE(used_fn32) at 37, its CIE_pointer at 41.
        uint32_t cie0 = 0, cie1 = 0;
        for (int i = 0; i < 4; ++i) {
          cie0 |= static_cast<uint32_t>(eh32_sec->bytes[24 + i])
                  << (i * 8);
          cie1 |= static_cast<uint32_t>(eh32_sec->bytes[41 + i])
                  << (i * 8);
        }
        cie32_ok = cie0 == 24 && cie1 == 41;
      }
      size_t prel32_count = 0;
      bool prel32_28 = false, prel32_45 = false;
      for (const PendingReloc& p : gc32.pending)
        if (p.type == kRelocPrel32 &&
            gc32.sections[p.section].name == ".eh_frame") {
          ++prel32_count;
          if (p.offset == 28) prel32_28 = true;
          if (p.offset == 45) prel32_45 = true;
        }
      Check(cie32_ok, "gc: PREL32 .eh_frame CIE_pointers unchanged "
                      "(24, 41)");
      Check(prel32_count == 2 && prel32_28 && prel32_45,
            "gc: PREL32 both patches kept at 28 and 45");
      Check(gc32.symbols.count("dead_fn32") != 0 &&
                gc32.symbols.count("used_fn32") != 0,
            "gc: PREL32 exported dead symbol kept as root, live "
            "symbol kept");
      WrittenSo so32;
      Diagnostics d32;
      Check(WriteSharedObject(gc32, SoWriterOptions(), &so32, &d32) &&
                !d32.has_errors() && so32.fde_count == 2,
            "gc: PREL32 GC'd link writes out with 2 FDEs");
    }
    // STB_LOCAL dead function (L-8): under the new root rule this is
    // the only case where an FDE is still dropped — locals are not
    // preemptible, so an unreferenced local function dies with its
    // FDE. This covers the .eh_frame rewrite path, including the
    // CIE_pointer fix: input pointers use the true DWARF convention
    // (field address minus CIE start: 24 and 49); after the drop the
    // surviving FDE's pointer is recomputed 49 -> 24 and its PREL64
    // patch offset 53 -> 28.
    {
      ElfSection text_mainL = text_sec(".text.mainL");
      text_mainL.relocs = {{0, kRelocCall26, "used_fnL", "", 0}};
      ElfSection text_usedL = text_sec(".text.used_fnL");
      ElfSection text_deadL = text_sec(".text.dead_local");
      ElfSection ehL;
      ehL.name = ".eh_frame";
      ehL.type = kShtProgbits;
      ehL.flags = kShfAlloc;
      ehL.align = 8;
      ehL.data = {
          0x10, 0x00, 0x00, 0x00,  // CIE length 16
          0x00, 0x00, 0x00, 0x00,  // CIE_id 0
          0x01, 0x7a, 0x52, 0x00, 0x01, 0x78, 0x1e, 0x01, 0x1c, 0x0c, 0x1f,
          0x00,                    // version/aug/align/reg/enc/insns
          0x15, 0x00, 0x00, 0x00,  // FDE(dead_local) length 21
          0x18, 0x00, 0x00, 0x00,  // CIE_pointer 24
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // initial_location
          0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // range 8
          0x00,                    // DW_CFA_nop
          0x15, 0x00, 0x00, 0x00,  // FDE(used_fnL) length 21
          0x31, 0x00, 0x00, 0x00,  // CIE_pointer 49
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // initial_location
          0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // range 16
          0x00};                   // DW_CFA_nop
      ehL.relocs = {{28, kRelocPrel64, "", ".text.dead_local", 0},
                    {53, kRelocPrel64, "", ".text.used_fnL", 0}};
      LinkInput inL;
      inL.objects = {write_elf_object(
          {text_mainL, text_usedL, text_deadL, ehL},
          {func_sym("mainL", ".text.mainL"),
           func_sym("used_fnL", ".text.used_fnL"),
           ElfSymbol{"dead_local", kStbLocal, kSttFunc, ".text.dead_local",
                     0, 8}})};
      LinkResult lrL;
      Diagnostics ldL;
      Check(LinkObjects(inL, &lrL, &ldL) && !ldL.has_errors(),
            "gc: STB_LOCAL eh_frame link inputs");
      GcOptions gcL_opts;
      gcL_opts.entry_symbol = "mainL";
      LinkResult gcL;
      Diagnostics gdL;
      Check(GarbageCollectSections(lrL, gcL_opts, &gcL, &gdL) &&
                !gdL.has_errors(),
            "gc: STB_LOCAL eh_frame GC succeeds");
      Check(gcL.sections.size() == 3 &&
                has_section(gcL, ".text.mainL") &&
                has_section(gcL, ".text.used_fnL") &&
                has_section(gcL, ".eh_frame") &&
                !has_section(gcL, ".text.dead_local"),
            "gc: STB_LOCAL dead function swept, live kept (3 sections)");
      const MergedSection* ehL_sec = nullptr;
      for (const MergedSection& s : gcL.sections)
        if (s.name == ".eh_frame") ehL_sec = &s;
      Check(ehL_sec != nullptr && ehL_sec->size == 45,
            "gc: STB_LOCAL .eh_frame rewritten 70 -> 45 bytes (dead "
            "FDE out)");
      bool cieL_ok = false;
      if (ehL_sec != nullptr && ehL_sec->bytes.size() == 45) {
        // Surviving FDE now at offset 20; its CIE_pointer is at 24.
        uint32_t cie_ptr = 0;
        for (int i = 0; i < 4; ++i)
          cie_ptr |= static_cast<uint32_t>(ehL_sec->bytes[24 + i])
                     << (i * 8);
        cieL_ok = cie_ptr == 24;
      }
      size_t prelL_count = 0;
      bool prelL_ok = false;
      for (const PendingReloc& p : gcL.pending)
        if (p.type == kRelocPrel64 &&
            gcL.sections[p.section].name == ".eh_frame") {
          ++prelL_count;
          prelL_ok = p.offset == 28;
        }
      Check(cieL_ok,
            "gc: STB_LOCAL surviving FDE CIE_pointer fixed 49 -> 24");
      Check(prelL_ok && prelL_count == 1,
            "gc: STB_LOCAL surviving patch offset fixed 53 -> 28, dead "
            "FDE's PREL64 dropped");
      WrittenSo soL;
      Diagnostics dL;
      Check(WriteSharedObject(gcL, SoWriterOptions(), &soL, &dL) &&
                !dL.has_errors() && soL.fde_count == 1,
            "gc: STB_LOCAL GC'd link writes out with 1 FDE");
      // readelf must parse the rewritten .eh_frame cleanly: no
      // cie=invalid (the old off-by-4 CIE_pointer left stale values).
      {
        std::string soL_path = (tmp / "l4-local.so").string();
        Check(WriteFileBytes(soL_path, soL.bytes), "gc: write l4-local.so");
        std::string frames_path = (tmp / "l4-local-frames.txt").string();
        SystemOk("aarch64-linux-gnu-readelf --debug-dump=frames \"" +
                 soL_path + "\" > \"" + frames_path + "\" 2>&1");
        std::vector<uint8_t> frames_bytes;
        Check(ReadFileBytes(frames_path, &frames_bytes) &&
                  std::string(frames_bytes.begin(), frames_bytes.end())
                          .find("invalid") == std::string::npos,
              "gc: STB_LOCAL written .so .eh_frame has no cie=invalid");
      }
      Diagnostics rdL;
      Check(!CheckRootSymbolPresent(soL.bytes, "dead_local", &rdL) &&
                HasCode(rdL, "PKG-432"),
            "gc: PKG-432 post-check fails for a swept local symbol");
    }
    // Missing roots are build errors (PKG-432, -u semantics).
    {
      GcOptions bad_entry;
      bad_entry.entry_symbol = "nope";
      LinkResult out;
      Diagnostics d;
      Check(!GarbageCollectSections(lr, bad_entry, &out, &d) &&
                HasCode(d, "PKG-432"),
            "gc: missing entry symbol -> PKG-432");
    }
    {
      GcOptions bad_keep;
      bad_keep.entry_symbol = "main";
      bad_keep.gc_keep = {"nope"};
      LinkResult out;
      Diagnostics d;
      Check(!GarbageCollectSections(lr, bad_keep, &out, &d) &&
                HasCode(d, "PKG-432"),
            "gc: missing gc_keep symbol -> PKG-432");
    }
    // GC off: everything kept (roots still validated).
    {
      GcOptions off;
      off.entry_symbol = "main";
      off.gc_keep = {"main2", "Java_Foo_bar"};
      off.gc_sections = false;
      LinkResult out;
      Diagnostics d;
      Check(GarbageCollectSections(lr, off, &out, &d) && !d.has_errors() &&
                out.sections.size() == 14,
            "gc: gc_sections=false keeps all 14 sections");
    }
  }

  // §29. L-5: the six new relocation types + prebuilt td_runtime.o.
  {
    using namespace self_linker;
    auto make_obj = [](std::vector<ElfSection> secs,
                       std::vector<ElfSymbol> syms) {
      return write_elf_object(secs, syms);
    };
    auto func_sym = [](const std::string& name, const std::string& sec,
                       uint8_t bind = kStbGlobal) {
      return ElfSymbol{name, bind, kSttFunc, sec, 0, 8};
    };
    auto obj_sym = [](const std::string& name, const std::string& sec,
                      uint64_t off = 0, uint8_t bind = kStbGlobal) {
      return ElfSymbol{name, bind, kSttObject, sec, off, 8};
    };
    auto diag_has = [](const Diagnostics& d, const std::string& code,
                       const std::string& fragment) {
      for (const auto& item : d.items())
        if (item.code == code &&
            item.message.find(fragment) != std::string::npos)
          return true;
      return false;
    };
    auto readelf_text = [&](const std::string& path,
                            const std::string& args) {
      std::string out_path = (tmp / "l5-readelf.txt").string();
      SystemOk("aarch64-linux-gnu-readelf " + args + " \"" + path +
               "\" > \"" + out_path + "\" 2>&1");
      std::vector<uint8_t> bytes;
      if (!ReadFileBytes(out_path, &bytes)) return std::string();
      return std::string(bytes.begin(), bytes.end());
    };
    auto readelf_has = [&](const std::string& path,
                           const std::string& args,
                           const std::string& needle) {
      return readelf_text(path, args).find(needle) != std::string::npos;
    };
    // Find a section's (address, file offset, size) in a written .so
    // by name (manual section-header walk; elf_reader::ParseObject
    // only takes ET_REL inputs).
    auto so_section = [&](const std::vector<uint8_t>& so_bytes,
                          const std::string& name, uint64_t* addr,
                          uint64_t* offset, uint64_t* size) {
      if (so_bytes.size() < 64) return false;
      const uint8_t* b = so_bytes.data();
      auto rd16 = [&](size_t o) {
        return static_cast<uint16_t>(b[o] | (b[o + 1] << 8));
      };
      auto rd32 = [&](size_t o) {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i)
          v |= static_cast<uint32_t>(b[o + i]) << (i * 8);
        return v;
      };
      auto rd64 = [&](size_t o) {
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i)
          v |= static_cast<uint64_t>(b[o + i]) << (i * 8);
        return v;
      };
      if (rd16(16) != 3) return false;  // ET_DYN
      uint64_t shoff = rd64(40);
      uint16_t shentsize = rd16(58);
      uint16_t shnum = rd16(60);
      uint16_t shstrndx = rd16(62);
      if (shentsize < 64 || shnum == 0 || shoff == 0 ||
          shoff + static_cast<uint64_t>(shentsize) * shnum >
              so_bytes.size())
        return false;
      uint64_t strtab = shoff + static_cast<uint64_t>(shstrndx) * shentsize;
      uint64_t str_off = rd64(strtab + 24);
      for (uint16_t i = 0; i < shnum; ++i) {
        size_t o = static_cast<size_t>(shoff) + i * shentsize;
        uint32_t name_off = rd32(o);
        const char* sname =
            reinterpret_cast<const char*>(b + str_off + name_off);
        if (name != sname) continue;
        *addr = rd64(o + 16);
        *offset = rd64(o + 24);
        *size = rd64(o + 32);
        return true;
      }
      return false;
    };
    // .rela.dyn entries of a written .so, parsed directly: (offset,
    // type). R_AARCH64_GLOB_DAT = 1025, R_AARCH64_RELATIVE = 1027
    // (so_writer.cpp's kRelaGlobDat/kRelaRelative; readelf below
    // cross-checks the names independently).
    auto rela_dyn = [&](const std::vector<uint8_t>& so_bytes) {
      std::vector<std::pair<uint64_t, uint32_t>> out;
      uint64_t addr = 0, off = 0, size = 0;
      if (!so_section(so_bytes, ".rela.dyn", &addr, &off, &size))
        return out;
      auto rd64 = [&](size_t o) {
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i)
          v |= static_cast<uint64_t>(so_bytes[o + i]) << (i * 8);
        return v;
      };
      for (size_t i = 0; i + 24 <= size; i += 24)
        out.emplace_back(rd64(off + i),
                         static_cast<uint32_t>(rd64(off + i + 8) &
                                               0xffffffffu));
      return out;
    };
    auto insn32 = [&](const std::vector<uint8_t>& so_bytes, size_t off) {
      uint32_t v = 0;
      for (int i = 0; i < 4; ++i)
        v |= static_cast<uint32_t>(so_bytes[off + i]) << (i * 8);
      return v;
    };
    // A symbol's value from a written .so's .symtab (the .dynsym does
    // not hold hidden symbols, so a hidden symbol's address must come
    // from .symtab).
    auto so_sym_value = [&](const std::vector<uint8_t>& so_bytes,
                            const std::string& name, uint64_t* value) {
      if (so_bytes.size() < 64) return false;
      const uint8_t* b = so_bytes.data();
      auto rd16 = [&](size_t o) {
        return static_cast<uint16_t>(b[o] | (b[o + 1] << 8));
      };
      auto rd32 = [&](size_t o) {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i)
          v |= static_cast<uint32_t>(b[o + i]) << (i * 8);
        return v;
      };
      auto rd64 = [&](size_t o) {
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i)
          v |= static_cast<uint64_t>(b[o + i]) << (i * 8);
        return v;
      };
      uint64_t shoff = rd64(40);
      uint16_t shentsize = rd16(58);
      uint16_t shnum = rd16(60);
      uint16_t shstrndx = rd16(62);
      if (shentsize < 64 || shnum == 0 || shoff == 0 ||
          shoff + static_cast<uint64_t>(shentsize) * shnum >
              so_bytes.size())
        return false;
      uint64_t strtab = shoff + static_cast<uint64_t>(shstrndx) * shentsize;
      uint64_t shstr_off = rd64(strtab + 24);
      auto sec_name = [&](uint16_t i) {
        size_t o = static_cast<size_t>(shoff) + i * shentsize;
        return std::string(reinterpret_cast<const char*>(b + shstr_off +
                                                         rd32(o)));
      };
      uint64_t sym_off = 0, sym_size = 0, str_off = 0;
      for (uint16_t i = 0; i < shnum; ++i) {
        if (sec_name(i) != ".symtab") continue;
        size_t o = static_cast<size_t>(shoff) + i * shentsize;
        sym_off = rd64(o + 24);
        sym_size = rd64(o + 32);
        uint32_t link = rd32(o + 40);
        if (link >= shnum) return false;
        size_t lo = static_cast<size_t>(shoff) + link * shentsize;
        str_off = rd64(lo + 24);
        break;
      }
      if (sym_off == 0) return false;
      for (size_t i = 0; i + 24 <= sym_size; i += 24) {
        size_t o = static_cast<size_t>(sym_off) + i;
        uint32_t name_off = rd32(o);
        const char* sname =
            reinterpret_cast<const char*>(b + str_off + name_off);
        if (name != sname) continue;
        *value = rd64(o + 8);
        return true;
      }
      return false;
    };
    // Decode the first ADRP + following load/store in a function and
    // return the effective address it computes (false when the shape
    // is absent). The load's immediate is scaled by the access size
    // (8 for LDST64, 4 for LDST32, 1 for LDST8).
    auto adrp_ldr_target = [&](const std::vector<uint8_t>& so_bytes,
                               uint64_t func_addr, uint64_t* target) {
      uint64_t taddr = 0, toff = 0, tsize = 0;
      if (!so_section(so_bytes, ".text", &taddr, &toff, &tsize))
        return false;
      if (func_addr < taddr) return false;
      uint64_t foff = func_addr - taddr;
      if (foff + 8 > tsize) return false;  // need one ADRP + one load
      size_t base = static_cast<size_t>(toff + foff);
      size_t avail = static_cast<size_t>(tsize - foff);
      for (size_t i = 0; i + 8 <= 16 && i + 8 <= avail; i += 4) {
        uint32_t a = insn32(so_bytes, base + i);
        if ((a & 0x9f000000u) != 0x90000000u) continue;  // ADRP
        uint32_t l = insn32(so_bytes, base + i + 4);
        uint32_t scale = 0;
        if ((l & 0xffc00000u) == 0xf9400000u) {
          scale = 8;  // LDR/STR x
        } else if ((l & 0xffc00000u) == 0xb9400000u) {
          scale = 4;  // LDR/STR w
        } else if ((l & 0xffc00000u) == 0x39400000u) {
          scale = 1;  // LDRB/STRB
        } else {
          continue;
        }
        uint32_t immhi = (a >> 5) & 0x7ffffu;
        uint32_t immlo = (a >> 29) & 0x3u;
        int64_t imm = static_cast<int64_t>((immhi << 2) | immlo);
        if (imm & (1LL << 20)) imm -= (1LL << 21);
        uint64_t pc = func_addr + i;
        uint64_t page =
            (pc & ~0xfffULL) + static_cast<uint64_t>(imm << 12);
        *target = page + ((l >> 10) & 0xfffu) * scale;
        return true;
      }
      return false;
    };
    // (type, bind, vis, DEF/UND) per symbol name from one readelf table
    // ('.dynsym' or '.symtab'); `readelf -sW` prints both tables, so
    // the table is selected by its header line. Version suffixes
    // (`name@LIBC`, `name@@LIBC`) are stripped: the self-linker emits
    // no VERNEED, lld does.
    auto sym_entries = [&](const std::string& path,
                           const std::string& table) {
      std::map<std::string, std::string> out;
      std::string text = readelf_text(path, "-sW");
      std::string cur;
      size_t pos = 0;
      while (pos <= text.size()) {
        size_t eol = text.find('\n', pos);
        std::string line = eol == std::string::npos
                               ? text.substr(pos)
                               : text.substr(pos, eol - pos);
        pos = eol == std::string::npos ? text.size() + 1 : eol + 1;
        if (line.find("Symbol table '") != std::string::npos) {
          size_t q1 = line.find('\'');
          size_t q2 = line.find('\'', q1 + 1);
          cur = q1 == std::string::npos || q2 == std::string::npos
                    ? std::string()
                    : line.substr(q1 + 1, q2 - q1 - 1);
          continue;
        }
        if (cur != table) continue;
        std::istringstream iss(line);
        std::vector<std::string> tok;
        std::string t;
        while (iss >> t) tok.push_back(t);
        if (tok.size() < 8 || tok[0].back() != ':') continue;
        std::string name = tok[7];
        size_t at = name.find('@');
        if (at != std::string::npos) name = name.substr(0, at);
        if (name.empty()) continue;
        out[name] = tok[3] + " " + tok[4] + " " + tok[5] + " " +
                    (tok[6] == "UND" ? "UND" : "DEF");
      }
      return out;
    };
    // (a) GOT pair (311/312) against a defined global -> Got, one GOT
    // slot, one RELATIVE; the ADRP page and LDR immediate point at the
    // slot (decoded from the written .so, not from the resolver).
    {
      ElfSection text;
      text.name = ".text.main";
      text.type = kShtProgbits;
      text.flags = kShfAlloc | kShfExecinstr;
      text.align = 4;
      text.data = {0x00, 0x00, 0x00, 0x90,  // ADRP x0
                   0x00, 0x00, 0x00, 0xF9,  // LDR x0, [x0]
                   0xC0, 0x03, 0x5F, 0xD6};  // ret
      text.relocs = {{0, kRelocAdrGotPage, "gvar", "", 0},
                     {4, kRelocLd64GotLo12Nc, "gvar", "", 0}};
      ElfSection data;
      data.name = ".data.gvar";
      data.type = kShtProgbits;
      data.flags = kShfAlloc | kShfWrite;
      data.align = 8;
      data.data = std::vector<uint8_t>(8, 0);
      LinkInput in;
      in.objects = {make_obj({text},
                             {func_sym("main", ".text.main"),
                              ElfSymbol{"gvar", kStbGlobal, kSttObject, "",
                                       0, 0}}),
                    make_obj({data}, {obj_sym("gvar", ".data.gvar")})};
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "l5: GOT pair to defined global links");
      bool got311 = false, got312 = false;
      for (const PendingReloc& p : out.pending) {
        if (p.type == kRelocAdrGotPage &&
            p.address_kind == PendingReloc::AddressKind::Got &&
            p.symbol_name == "gvar")
          got311 = true;
        if (p.type == kRelocLd64GotLo12Nc &&
            p.address_kind == PendingReloc::AddressKind::Got &&
            p.symbol_name == "gvar")
          got312 = true;
      }
      Check(got311, "l5: ADR_GOT_PAGE to defined resolves to GOT");
      Check(got312, "l5: LD64_GOT_LO12_NC to defined resolves to GOT");
      Check(out.import_objects.empty(),
            "l5: GOT pair to defined adds no import object");
      WrittenSo so;
      Diagnostics sd;
      SoWriterOptions opts;
      Check(WriteSharedObject(out, opts, &so, &sd) && !sd.has_errors(),
            "l5: GOT pair .so writes out");
      Check(so.got_slots == 1 && so.rela_dyn_count == 2 &&
                so.relacount == 2,
            "l5: GOT pair .so has 1 GOT slot, 2 RELATIVE (GOT slot + "
            "__dso_handle, relacount 2)");
      std::string so_path = (tmp / "l5-got.so").string();
      Check(WriteFileBytes(so_path, so.bytes), "l5: write l5-got.so");
      Check(readelf_has(so_path, "-r -W", "R_AARCH64_RELATIVE"),
            "l5: readelf sees RELATIVE for the GOT slot");
      uint64_t text_addr = 0, text_off = 0, text_size = 0;
      uint64_t got_addr = 0, got_off = 0, got_size = 0;
      Check(so_section(so.bytes, ".text", &text_addr, &text_off,
                       &text_size) &&
                so_section(so.bytes, ".got", &got_addr, &got_off,
                           &got_size),
            "l5: .text + .got found in l5-got.so");
      bool pair_ok = false;
      if (text_size >= 8 && got_size == 8) {
        uint32_t adrp = insn32(so.bytes, text_off);
        uint32_t ldr = insn32(so.bytes, text_off + 4);
        int64_t imm = static_cast<int64_t>(
            (((adrp >> 5) & 0x7ffff) << 2) | ((adrp >> 29) & 0x3));
        if (imm & (1LL << 20)) imm -= (1LL << 21);
        uint64_t page = (text_addr & ~0xfffULL) +
                        static_cast<uint64_t>(imm << 12);
        pair_ok = (adrp & 0x9f000000u) == 0x90000000u &&
                  (ldr & 0xfd000000u) == 0xf9000000u &&
                  (adrp & 0x1f) == ((ldr >> 5) & 0x1f) &&
                  page == (got_addr & ~0xfffULL) &&
                  (((ldr >> 10) & 0xfff) * 8) == (got_addr & 0xfff);
      }
      Check(pair_ok,
            "l5: ADRP page + LDR imm point at the GOT slot (same reg)");
      auto rd = rela_dyn(so.bytes);
      Check(rd.size() == 2 && rd[0].second == 1027 &&
                rd[0].first == so.section_addrs[".data.rel.ro"] &&
                rd[1].first == got_addr && rd[1].second == 1027,
            "l5: .rela.dyn RELATIVEs are the dso slot + the GOT slot "
            "address");
    }
    // (b) GOT pair against an import -> Got + GLOB_DAT at the GOT slot
    // (the L-3 gap: without it the loader never fills the slot).
    {
      ElfSection text;
      text.name = ".text.main";
      text.type = kShtProgbits;
      text.flags = kShfAlloc | kShfExecinstr;
      text.align = 4;
      text.data = {0x00, 0x00, 0x00, 0x90, 0x00, 0x00, 0x00, 0xF9,
                   0xC0, 0x03, 0x5F, 0xD6};
      text.relocs = {{0, kRelocAdrGotPage, "imp_obj", "", 0},
                     {4, kRelocLd64GotLo12Nc, "imp_obj", "", 0}};
      LinkInput in;
      in.objects = {make_obj({text},
                             {func_sym("main", ".text.main"),
                              ElfSymbol{"imp_obj", kStbGlobal, kSttObject,
                                       "", 0, 0}})};
      in.sys_syms.symbols = {{"imp_obj", "libandroid.so"}};
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "l5: GOT pair to import links");
      Check(out.import_objects == std::vector<std::string>{"imp_obj"} &&
                out.needed == std::vector<std::string>{"libandroid.so"},
            "l5: GOT pair to import -> GOT set + NEEDED libandroid.so");
      WrittenSo so;
      Diagnostics sd;
      SoWriterOptions opts;
      Check(WriteSharedObject(out, opts, &so, &sd) && !sd.has_errors(),
            "l5: GOT-pair import .so writes out");
      Check(so.got_slots == 1 && so.rela_dyn_count == 2 &&
                so.relacount == 1,
            "l5: GOT-pair import .so has 1 GOT slot, 1 GLOB_DAT + "
            "__dso_handle RELATIVE (relacount 1)");
      std::string so_path = (tmp / "l5-got-imp.so").string();
      Check(WriteFileBytes(so_path, so.bytes),
            "l5: write l5-got-imp.so");
      Check(readelf_has(so_path, "-r -W", "R_AARCH64_GLOB_DAT"),
            "l5: readelf sees GLOB_DAT for the import GOT slot");
      uint64_t got_addr = 0, got_off = 0, got_size = 0;
      Check(so_section(so.bytes, ".got", &got_addr, &got_off, &got_size),
            "l5: .got found in l5-got-imp.so");
      auto rd = rela_dyn(so.bytes);
      Check(rd.size() == 2 && rd[0].second == 1027 &&
                rd[0].first == so.section_addrs[".data.rel.ro"] &&
                rd[1].first == got_addr && rd[1].second == 1025,
            "l5: .rela.dyn GLOB_DAT offset is the GOT slot address "
            "(dso RELATIVE first)");
    }
    // (c) LDST (284/285/286/299) against a section symbol -> Defined,
    // immediates are the target's low 12 bits scaled by access size.
    {
      ElfSection text;
      text.name = ".text.main";
      text.type = kShtProgbits;
      text.flags = kShfAlloc | kShfExecinstr;
      text.align = 4;
      text.data = {0x00, 0x00, 0x00, 0x90,  // ADRP x0
                   0x01, 0x00, 0x40, 0x39,  // LDRB w1, [x0]
                   0x01, 0x00, 0x40, 0xB9,  // LDR w1, [x0]
                   0x01, 0x00, 0x40, 0xF9,  // LDR x1, [x0]
                   0x00, 0x01, 0xC0, 0x3D,  // LDR q0, [x0]
                   0xC0, 0x03, 0x5F, 0xD6};  // ret
      text.relocs = {{0, kRelocAdrPrelPgHi21, "", ".rodata.str", 0},
                     {4, kRelocLdst8AbsLo12Nc, "", ".rodata.str", 0},
                     {8, kRelocLdst32AbsLo12Nc, "", ".rodata.str", 0},
                     {12, kRelocLdst64AbsLo12Nc, "", ".rodata.str", 0},
                     {16, kRelocLdst128AbsLo12Nc, "", ".rodata.str", 0}};
      ElfSection ro;
      ro.name = ".rodata.str";
      ro.type = kShtProgbits;
      ro.flags = kShfAlloc;
      ro.align = 16;  // LDST128 needs a 16-aligned target
      ro.data = {'h', 'e', 'l', 'l', 'o', '\0'};
      LinkInput in;
      in.objects = {make_obj({text, ro}, {func_sym("main", ".text.main")})};
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "l5: LDST quartet to section symbol links");
      bool all_defined = true;
      for (uint32_t t : {kRelocLdst8AbsLo12Nc, kRelocLdst32AbsLo12Nc,
                         kRelocLdst64AbsLo12Nc, kRelocLdst128AbsLo12Nc}) {
        bool found = false;
        for (const PendingReloc& p : out.pending)
          if (p.type == t &&
              p.address_kind == PendingReloc::AddressKind::Defined &&
              out.sections[p.target_section].name == ".rodata.str")
            found = true;
        if (!found) all_defined = false;
      }
      Check(all_defined, "l5: all four LDST resolve direct to .rodata");
      WrittenSo so;
      Diagnostics sd;
      SoWriterOptions opts;
      Check(WriteSharedObject(out, opts, &so, &sd) && !sd.has_errors(),
            "l5: LDST quartet .so writes out");
      uint64_t text_addr = 0, text_off = 0, text_size = 0;
      uint64_t ro_addr = 0, ro_off = 0, ro_size = 0;
      Check(so_section(so.bytes, ".text", &text_addr, &text_off,
                       &text_size) &&
                so_section(so.bytes, ".rodata", &ro_addr, &ro_off,
                           &ro_size),
            "l5: .text + .rodata found in LDST .so");
      bool imm_ok = false;
      if (text_size >= 20 && (ro_addr & 0xf) == 0) {
        uint32_t lo12 = static_cast<uint32_t>(ro_addr) & 0xfff;
        imm_ok = ((insn32(so.bytes, text_off + 4) >> 10) & 0xfff) ==
                     (lo12 >> 0) &&
                 ((insn32(so.bytes, text_off + 8) >> 10) & 0xfff) ==
                     (lo12 >> 2) &&
                 ((insn32(so.bytes, text_off + 12) >> 10) & 0xfff) ==
                     (lo12 >> 3) &&
                 ((insn32(so.bytes, text_off + 16) >> 10) & 0xfff) ==
                     (lo12 >> 4);
      }
      Check(imm_ok,
            "l5: LDST immediates are the target low-12 scaled "
            "(0/2/3/4)");
    }
    // (d) LDST against an import -> PKG-437 (the storage lives in
    // another .so; the compiler reaches it through the GOT pair).
    {
      ElfSection text;
      text.name = ".text.main";
      text.type = kShtProgbits;
      text.flags = kShfAlloc | kShfExecinstr;
      text.align = 4;
      text.data = {0x00, 0x00, 0x00, 0x90, 0x01, 0x00, 0x40, 0x39,
                   0xC0, 0x03, 0x5F, 0xD6};
      text.relocs = {{0, kRelocAdrPrelPgHi21, "", ".rodata.str", 0},
                     {4, kRelocLdst8AbsLo12Nc, "imp", "", 0}};
      ElfSection ro;
      ro.name = ".rodata.str";
      ro.type = kShtProgbits;
      ro.flags = kShfAlloc;
      ro.align = 1;
      ro.data = {'h', '\0'};
      LinkInput in;
      in.objects = {make_obj({text, ro},
                             {func_sym("main", ".text.main"),
                              ElfSymbol{"imp", kStbGlobal, kSttObject, "",
                                       0, 0}})};
      in.sys_syms.symbols = {{"imp", "libc.so"}};
      LinkResult out;
      Diagnostics d;
      Check(!LinkObjects(in, &out, &d) &&
                diag_has(d, "PKG-437",
                         "load/store relocation against imported symbol "
                         "'imp'"),
            "l5: LDST to import -> PKG-437");
    }
    // (e) GOT pair against a section symbol -> PKG-437 (the GOT map is
    // keyed by name; a section symbol has no slot).
    {
      ElfSection text;
      text.name = ".text.main";
      text.type = kShtProgbits;
      text.flags = kShfAlloc | kShfExecinstr;
      text.align = 4;
      text.data = {0x00, 0x00, 0x00, 0x90, 0x00, 0x00, 0x00, 0xF9,
                   0xC0, 0x03, 0x5F, 0xD6};
      text.relocs = {{0, kRelocAdrGotPage, "", ".rodata.str", 0}};
      ElfSection ro;
      ro.name = ".rodata.str";
      ro.type = kShtProgbits;
      ro.flags = kShfAlloc;
      ro.align = 1;
      ro.data = {'h', '\0'};
      LinkInput in;
      in.objects = {make_obj({text, ro}, {func_sym("main", ".text.main")})};
      LinkResult out;
      Diagnostics d;
      Check(!LinkObjects(in, &out, &d) &&
                diag_has(d, "PKG-437",
                         "GOT relocation against a section symbol"),
            "l5: GOT pair to section symbol -> PKG-437");
    }
    // (f) TLSDESC (562) is out of scope -> PKG-436 (the host-gcc
    // runtime build is caught here, never shipped).
    {
      ElfSection text;
      text.name = ".text.main";
      text.type = kShtProgbits;
      text.flags = kShfAlloc | kShfExecinstr;
      text.align = 4;
      text.data = {0x00, 0x00, 0x00, 0x90, 0xC0, 0x03, 0x5F, 0xD6};
      text.relocs = {{0, 562, "tls_var", "", 0}};  // R_AARCH64_TLSDESC
      LinkInput in;
      in.objects = {make_obj({text},
                             {func_sym("main", ".text.main"),
                              ElfSymbol{"tls_var", kStbGlobal, kSttObject,
                                       "", 0, 0}})};
      LinkResult out;
      Diagnostics d;
      Check(!LinkObjects(in, &out, &d) && HasCode(d, "PKG-436"),
            "l5: TLSDESC (562) -> PKG-436");
    }
    // (g) Real link: backend-shaped object + the shipped prebuilt
    // td_runtime.o + the shipped compiler-rt archive, through
    // LinkObjects + WriteSharedObject. Proves the 6 new types link a
    // real NDK object (436 of its 4523 relocs are the new types).
    {
      fs::path repo = fixtures.parent_path().parent_path().parent_path();
      std::vector<uint8_t> rt_o, rt_a;
      Check(ReadFileBytes((repo / "src/runtime/td_runtime.o").string(),
                          &rt_o),
            "l5: read shipped td_runtime.o");
      Check(ReadFileBytes(
                (repo / "src/runtime/libtd_rt_builtins.a").string(),
                &rt_a),
            "l5: read shipped libtd_rt_builtins.a");
      // Backend-shaped object: ANativeActivity_onCreate calls td_print
      // and defines the 30 __td_* data symbols td_runtime.o needs
      // (26 strong __td_jni_*, 4 weak __td_js_*/__td_string_*).
      ElfSection text_main;
      text_main.name = ".text.main";
      text_main.type = kShtProgbits;
      text_main.flags = kShfAlloc | kShfExecinstr;
      text_main.align = 4;
      text_main.data = {0x00, 0x00, 0x00, 0x94,  // BL td_print
                        0xC0, 0x03, 0x5F, 0xD6};  // ret
      text_main.relocs = {{0, kRelocCall26, "td_print", "", 0}};
      ElfSection data_td;
      data_td.name = ".data.td";
      data_td.type = kShtProgbits;
      data_td.flags = kShfAlloc | kShfWrite;
      data_td.align = 8;
      data_td.data = std::vector<uint8_t>(30 * 8, 0);
      std::vector<std::string> td_names;
      for (int i = 0; i < 13; ++i)
        td_names.push_back("__td_jni_class_" + std::to_string(i));
      for (int i = 0; i < 13; ++i)
        td_names.push_back("__td_jni_method_" + std::to_string(i));
      td_names.push_back("__td_js_method_count");
      td_names.push_back("__td_js_methods");
      td_names.push_back("__td_string_table");
      td_names.push_back("__td_string_table_count");
      std::vector<ElfSymbol> syms;
      syms.push_back(func_sym("ANativeActivity_onCreate", ".text.main"));
      // The CALL26 above needs td_print declared (undefined here,
      // defined in td_runtime.o); without it the writer emits sym 0.
      syms.push_back(
          ElfSymbol{"td_print", kStbGlobal, kSttNotype, "", 0, 0});
      for (size_t i = 0; i < td_names.size(); ++i)
        syms.push_back(obj_sym(td_names[i], ".data.td", i * 8));
      LinkInput in;
      in.objects = {make_obj({text_main, data_td}, syms), rt_o};
      in.archives = {rt_a};
      // The libc/libandroid/liblog symbols the link needs: the 59
      // td_runtime.o needs directly (llvm-readelf --symbols, GLOBAL
      // UND minus the 26 __td_jni_* and the 2 archive symbols), plus
      // the 10 the pulled archive members need transitively (6 from
      // emutls.c.o, getauxval/__system_property_get/strncmp/memfd_create
      // from aarch64.c.o).
      auto add_sys = [&](const std::vector<std::string>& names,
                         const std::string& lib) {
        for (const auto& n : names) in.sys_syms.symbols[n] = lib;
      };
      add_sys({"AInputEvent_getType", "AInputQueue_attachLooper",
               "AInputQueue_detachLooper", "AInputQueue_finishEvent",
               "AInputQueue_getEvent", "AInputQueue_preDispatchEvent",
               "AKeyEvent_getAction", "AKeyEvent_getKeyCode",
               "ALooper_addFd", "ALooper_forThread", "ALooper_prepare",
               "ALooper_removeFd", "AMotionEvent_getAction",
               "AMotionEvent_getX", "AMotionEvent_getY",
               "ANativeActivity_finish", "ANativeWindow_getFormat",
               "ANativeWindow_getHeight", "ANativeWindow_getWidth",
               "ANativeWindow_lock", "ANativeWindow_setBuffersGeometry",
               "ANativeWindow_unlockAndPost"},
              "libandroid.so");
      add_sys({"__android_log_print"}, "liblog.so");
      add_sys({"__errno", "abort", "calloc", "clock_gettime", "eventfd",
               "fclose", "fflush", "fopen", "fprintf", "free",
               "getauxval", "localtime_r", "malloc", "memcmp", "memcpy",
               "memfd_create", "memset", "pthread_cond_broadcast",
               "pthread_cond_destroy", "pthread_cond_init",
               "pthread_cond_signal", "pthread_cond_wait",
               "pthread_cond_timedwait", "pthread_condattr_destroy",
               "pthread_condattr_init", "pthread_condattr_setclock",
               "pthread_create", "pthread_detach", "pthread_equal",
               "pthread_getspecific", "pthread_join",
               "pthread_key_create", "pthread_key_delete",
               "pthread_mutex_destroy", "pthread_mutex_init",
               "pthread_mutex_lock", "pthread_mutex_unlock",
               "pthread_once", "pthread_self", "pthread_setspecific",
               "read", "realloc", "snprintf", "strcmp", "strlen",
               "strncmp", "sysconf", "vsnprintf", "write",
               "__system_property_get"},
              "libc.so");
      LinkResult out;
      Diagnostics d;
      Check(LinkObjects(in, &out, &d) && !d.has_errors(),
            "l5: real td_runtime.o links (backend object + archive)");
      // Exactly the three archive members the runtime needs are pulled:
      // emutls for __emutls_get_address, the ldadd4 relax variant, and
      // aarch64.c.o (pulled transitively: ldadd4_1 needs
      // __aarch64_have_lse_atomics, which only aarch64.c.o defines).
      // The other ldadd4 variants stay out.
      {
        std::vector<std::string> pulled = out.pulled_archive_members;
        std::sort(pulled.begin(), pulled.end());
        Check(pulled == std::vector<std::string>{
                            "aarch64.c.o", "emutls.c.o",
                            "outline_atomic_ldadd4_1.S.o"},
              "l5: archive pull is exactly aarch64 + emutls + ldadd4_1");
      }
      // New-type pendings: 436 (td_runtime.o) + 8 (emutls.c.o) + 1
      // (outline_atomic_ldadd4_1.S.o) + 109 (aarch64.c.o) = 554
      // (td_runtime.o 420 -> 436 with the B2-E6 timer code, d4).
      size_t new_type = 0;
      for (const PendingReloc& p : out.pending)
        if (p.type == kRelocLdst8AbsLo12Nc ||
            p.type == kRelocLdst32AbsLo12Nc ||
            p.type == kRelocLdst64AbsLo12Nc ||
            p.type == kRelocLdst128AbsLo12Nc ||
            p.type == kRelocAdrGotPage || p.type == kRelocLd64GotLo12Nc)
          ++new_type;
      Check(new_type == 554,
            "l5: 554 new-type pendings in the real link "
            "(436 + 8 + 1 + 109)");
      WrittenSo so;
      Diagnostics sd;
      SoWriterOptions opts;
      Check(WriteSharedObject(out, opts, &so, &sd) && !sd.has_errors(),
            "l5: real td_runtime.o writes out");
      // 32 distinct GOT slots: 31 defined targets + 1 import.
      // Defined: 30 __td_* from the backend object + td_on_input from
      // td_runtime.o itself (all via the 311/312 GOT pair). Import:
      // memfd_create (via aarch64.c.o's GOT pair), the only entry of
      // import_objects. L-8: the 2 aarch64.c.o ADRP slots are gone —
      // __aarch64_cpu_features and __aarch64_have_lse_atomics are
      // HIDDEN, so their ADRP+LDST pairs now resolve directly
      // (Defined) instead of through a GOT slot.
      Check(so.got_slots == 32,
            "l5: real .so has 32 GOT slots (31 defined + memfd_create)");
      std::string so_path = (tmp / "l5-real.so").string();
      Check(WriteFileBytes(so_path, so.bytes), "l5: write l5-real.so");
      Check(readelf_has(so_path, "-h", "Type:") &&
                readelf_has(so_path, "-h", "DYN"),
            "l5: real .so is ET_DYN");
      Check(!readelf_has(so_path, "-r -W", "TLSDESC"),
            "l5: real .so has no TLSDESC dynamic reloc (readelf)");
      Check(readelf_has(so_path, "-r -W", "R_AARCH64_RELATIVE") &&
                readelf_has(so_path, "-d", "libc.so") &&
                readelf_has(so_path, "-d", "libandroid.so") &&
                readelf_has(so_path, "-d", "liblog.so"),
            "l5: real .so has RELATIVE + NEEDED libc/libandroid/liblog");
      Diagnostics rd;
      Check(CheckRootSymbolPresent(so.bytes, "ANativeActivity_onCreate",
                                   &rd),
            "l5: real .so PKG-432 post-check passes for the entry root");
      // L-8 visibility (the 6 HIDDEN definitions of the real link):
      // ① none of them is in .dynsym; ② all 6 are in .symtab as
      // LOCAL/HIDDEN; ③ the WEAK definition __emutls_get_address
      // stays WEAK in .dynsym (no promotion to GLOBAL).
      {
        const std::vector<std::string> hidden = {
            "__aarch64_cpu_features", "__aarch64_have_lse_atomics",
            "__init_cpu_features", "__init_cpu_features_resolver",
            "__aarch64_ldadd4_relax", "__emutls_unregister_key"};
        auto dyn = sym_entries(so_path, ".dynsym");
        bool none_in_dyn = true;
        for (const std::string& n : hidden)
          if (dyn.count(n) != 0) none_in_dyn = false;
        Check(none_in_dyn,
              "l5: real .so .dynsym holds none of the 6 HIDDEN symbols");
        auto sym = sym_entries(so_path, ".symtab");
        bool all_local_hidden = true;
        for (const std::string& n : hidden) {
          auto it = sym.find(n);
          if (it == sym.end() ||
              (it->second != "FUNC LOCAL HIDDEN DEF" &&
               it->second != "OBJECT LOCAL HIDDEN DEF"))
            all_local_hidden = false;
        }
        Check(all_local_hidden,
              "l5: real .so .symtab holds the 6 HIDDEN symbols as "
              "LOCAL/HIDDEN");
        auto eit = dyn.find("__emutls_get_address");
        Check(eit != dyn.end() &&
                  eit->second == "FUNC WEAK DEFAULT DEF",
              "l5: __emutls_get_address stays WEAK in .dynsym");
        // ⑤ __init_cpu_features's ADRP+LDR pair computes the
        // symbol address itself now (was GOT-slot page + symbol
        // lo12 = garbage 0x268a8 in the old product).
        uint64_t fval = 0, cval = 0, target = 0;
        Check(so_sym_value(so.bytes, "__init_cpu_features", &fval) &&
                  so_sym_value(so.bytes, "__aarch64_cpu_features",
                               &cval),
              "l5: .symtab yields __init_cpu_features + "
              "__aarch64_cpu_features");
        Check(adrp_ldr_target(so.bytes, fval, &target) && target == cval,
              "l5: __init_cpu_features ADRP+LDR effective address == "
              "__aarch64_cpu_features");
      }
      // L-8 (V-L-1 (c)): .note.GNU-stack (empty marker present in
      // every input .o) is dropped from the product — lld drops it
      // too. The writer drops it (so_writer skip_sec) on top of the
      // merge-layer skip, so no path can carry it through.
      {
        uint64_t a = 0, o = 0, sz = 0;
        Check(!so_section(so.bytes, ".note.GNU-stack", &a, &o, &sz),
              "l5: real .so drops .note.GNU-stack (lld drops it)");
      }
      // .eh_frame_hdr content: every entry's initial_location must
      // land inside .text and increase monotonically. The NDK
      // object's FDEs are PREL32 (sdata4); reading them as PREL64
      // would silently write garbage locations here.
      {
        const std::vector<uint8_t>& b = so.bytes;
        auto u16 = [&](size_t o) {
          return static_cast<uint16_t>(b[o]) |
                 (static_cast<uint16_t>(b[o + 1]) << 8);
        };
        auto u32 = [&](size_t o) {
          return static_cast<uint32_t>(b[o]) |
                 (static_cast<uint32_t>(b[o + 1]) << 8) |
                 (static_cast<uint32_t>(b[o + 2]) << 16) |
                 (static_cast<uint32_t>(b[o + 3]) << 24);
        };
        auto u64 = [&](size_t o) {
          uint64_t v = 0;
          for (int i = 0; i < 8; ++i)
            v |= static_cast<uint64_t>(b[o + i]) << (8 * i);
          return v;
        };
        bool ok = b.size() > 64 && u32(0) == 0x464c457fu;
        uint64_t shoff = ok ? u64(40) : 0;
        uint16_t shentsize = ok ? u16(58) : 0;
        uint16_t shnum = ok ? u16(60) : 0;
        uint16_t shstrndx = ok ? u16(62) : 0;
        uint64_t hdr_addr = 0, hdr_off = 0, hdr_size = 0;
        uint64_t text_addr = 0, text_size = 0;
        uint64_t eh_addr = 0, eh_size = 0;
        if (ok && shoff > 0 && shentsize >= 64 && shnum > 0 &&
            shstrndx < shnum) {
          uint64_t str_off = shoff + shstrndx * shentsize;
          uint64_t str_addr = u64(str_off + 24);
          uint64_t str_size = u64(str_off + 32);
          auto sec_name = [&](uint64_t s) {
            uint32_t n = u32(s);
            std::string name;
            while (str_addr + n < str_addr + str_size && b[str_addr + n])
              name.push_back(static_cast<char>(b[str_addr + n++]));
            return name;
          };
          for (uint16_t i = 0; i < shnum; ++i) {
            uint64_t s = shoff + i * shentsize;
            std::string name = sec_name(s);
            if (name == ".eh_frame_hdr") {
              hdr_addr = u64(s + 16);
              hdr_off = u64(s + 24);
              hdr_size = u64(s + 32);
            } else if (name == ".text") {
              text_addr = u64(s + 16);
              text_size = u64(s + 32);
            } else if (name == ".eh_frame") {
              eh_addr = u64(s + 16);
              eh_size = u64(s + 32);
            }
          }
        }
        bool hdr_ok = hdr_addr != 0 && hdr_size >= 12 &&
                      text_addr != 0 && text_size > 0 &&
                      eh_addr != 0 && eh_size > 0 &&
                      hdr_off + hdr_size <= b.size() &&
                      b[hdr_off] == 1 && b[hdr_off + 1] == 0x1b &&
                      b[hdr_off + 2] == 0x03 && b[hdr_off + 3] == 0x3b;
        uint32_t count = hdr_ok ? u32(hdr_off + 8) : 0;
        hdr_ok = hdr_ok && count > 0 && count == so.fde_count &&
                 hdr_off + 12 + 8ull * count <= b.size();
        uint64_t prev = 0;
        for (uint32_t i = 0; hdr_ok && i < count; ++i) {
          size_t e = hdr_off + 12 + 8 * i;
          uint64_t loc = hdr_addr + static_cast<uint64_t>(
                                       static_cast<int32_t>(u32(e)));
          uint64_t fde = hdr_addr + static_cast<uint64_t>(
                                       static_cast<int32_t>(u32(e + 4)));
          if (loc < text_addr || loc >= text_addr + text_size ||
              fde < eh_addr || fde >= eh_addr + eh_size ||
              (i > 0 && loc <= prev))
            hdr_ok = false;
          prev = loc;
        }
        Check(hdr_ok,
              "l5: real .so .eh_frame_hdr entries land in .text, "
              "monotonic, and count matches fde_count");
      }
    }
    // (i) L-8 negative controls: ADRP+LDST / LDST-only / CALL26 /
    // ABS64 against a named defined symbol, DEFAULT vs HIDDEN.
    // DEFAULT + ADRP+LDST (and LDST alone) is un-linkable (PKG-437,
    // like GNU ld / lld); HIDDEN links and resolves directly. A call
    // to a HIDDEN defined function gets no PLT stub; an ABS64 against
    // a HIDDEN definition becomes R_AARCH64_RELATIVE.
    {
      auto vis_sym = [](const std::string& name, const std::string& sec,
                        uint8_t bind, uint8_t type, uint8_t vis,
                        uint64_t size = 8) {
        ElfSymbol s;
        s.name = name;
        s.bind = bind;
        s.type = type;
        s.section = sec;
        s.value = 0;
        s.size = size;
        s.other = vis;
        return s;
      };
      auto data_sec = [](const std::string& name) {
        ElfSection s;
        s.name = name;
        s.type = kShtProgbits;
        s.flags = kShfAlloc | kShfWrite;
        s.align = 8;
        s.data = std::vector<uint8_t>(8, 0);
        return s;
      };
      auto text_adrp_ldst = [] {
        ElfSection s;
        s.name = ".text.user";
        s.type = kShtProgbits;
        s.flags = kShfAlloc | kShfExecinstr;
        s.align = 4;
        s.data = {0x00, 0x00, 0x00, 0x90,  // ADRP x0
                  0x00, 0x00, 0x40, 0xF9,  // LDR x0, [x0]
                  0xC0, 0x03, 0x5F, 0xD6};  // ret
        s.relocs = {{0, kRelocAdrPrelPgHi21, "hid_var", "", 0},
                    {4, kRelocLdst64AbsLo12Nc, "hid_var", "", 0}};
        return s;
      };
      auto text_ldst_only = [] {
        ElfSection s;
        s.name = ".text.user";
        s.type = kShtProgbits;
        s.flags = kShfAlloc | kShfExecinstr;
        s.align = 4;
        s.data = {0x00, 0x00, 0x40, 0xF9,  // LDR x0, [x0]
                  0xC0, 0x03, 0x5F, 0xD6};  // ret
        s.relocs = {{0, kRelocLdst64AbsLo12Nc, "hid_var", "", 0}};
        return s;
      };
      // ADRP+LDST against DEFAULT -> PKG-437.
      {
        LinkInput in;
        in.objects = {
            make_obj({text_adrp_ldst()},
                     {func_sym("user_fn", ".text.user"),
                      ElfSymbol{"hid_var", kStbGlobal, kSttObject, "", 0, 0}}),
            make_obj({data_sec(".data.hid")},
                     {vis_sym("hid_var", ".data.hid", kStbGlobal,
                              kSttObject, 0)})};
        LinkResult out;
        Diagnostics d;
        Check(!LinkObjects(in, &out, &d) &&
                  diag_has(d, "PKG-437", "preemptible"),
              "l5: ADRP+LDST against DEFAULT defined -> PKG-437");
      }
      // ADRP+LDST against HIDDEN -> direct, and the written pair
      // computes the variable's address.
      {
        LinkInput in;
        in.objects = {
            make_obj({text_adrp_ldst()},
                     {func_sym("user_fn", ".text.user"),
                      ElfSymbol{"hid_var", kStbGlobal, kSttObject, "", 0, 0}}),
            make_obj({data_sec(".data.hid")},
                     {vis_sym("hid_var", ".data.hid", kStbGlobal,
                              kSttObject, 2)})};
        LinkResult out;
        Diagnostics d;
        Check(LinkObjects(in, &out, &d) && !d.has_errors(),
              "l5: ADRP+LDST against HIDDEN defined links");
        bool adrp_direct = false, ldst_direct = false;
        for (const PendingReloc& p : out.pending) {
          if (p.type == kRelocAdrPrelPgHi21 &&
              p.address_kind == PendingReloc::AddressKind::Defined)
            adrp_direct = true;
          if (p.type == kRelocLdst64AbsLo12Nc &&
              p.address_kind == PendingReloc::AddressKind::Defined)
            ldst_direct = true;
        }
        Check(adrp_direct && ldst_direct,
              "l5: ADRP+LDST against HIDDEN resolve Defined, not GOT");
        WrittenSo so;
        Diagnostics sd;
        Check(WriteSharedObject(out, SoWriterOptions(), &so, &sd) &&
                  !sd.has_errors(),
              "l5: ADRP+LDST against HIDDEN writes out");
        uint64_t fval = 0, vval = 0, target = 0;
        Check(so_sym_value(so.bytes, "user_fn", &fval) &&
                  so_sym_value(so.bytes, "hid_var", &vval),
              "l5: HIDDEN pair .symtab yields user_fn + hid_var");
        Check(adrp_ldr_target(so.bytes, fval, &target) && target == vval,
              "l5: HIDDEN ADRP+LDR effective address == hid_var");
        std::string hp = (tmp / "l5-hidden.so").string();
        Check(WriteFileBytes(hp, so.bytes),
              "l5: write HIDDEN pair .so for .dynsym check");
        Check(sym_entries(hp, ".dynsym").count("hid_var") == 0,
              "l5: HIDDEN hid_var not in .dynsym");
      }
      // LDST-only against DEFAULT -> PKG-437; against HIDDEN -> direct.
      {
        LinkInput in;
        in.objects = {
            make_obj({text_ldst_only()},
                     {func_sym("user_fn", ".text.user"),
                      ElfSymbol{"hid_var", kStbGlobal, kSttObject, "", 0, 0}}),
            make_obj({data_sec(".data.hid")},
                     {vis_sym("hid_var", ".data.hid", kStbGlobal,
                              kSttObject, 0)})};
        LinkResult out;
        Diagnostics d;
        Check(!LinkObjects(in, &out, &d) &&
                  diag_has(d, "PKG-437", "preemptible"),
              "l5: LDST-only against DEFAULT defined -> PKG-437");
      }
      {
        LinkInput in;
        in.objects = {
            make_obj({text_ldst_only()},
                     {func_sym("user_fn", ".text.user"),
                      ElfSymbol{"hid_var", kStbGlobal, kSttObject, "", 0, 0}}),
            make_obj({data_sec(".data.hid")},
                     {vis_sym("hid_var", ".data.hid", kStbGlobal,
                              kSttObject, 2)})};
        LinkResult out;
        Diagnostics d;
        Check(LinkObjects(in, &out, &d) && !d.has_errors() &&
                  out.pending.size() == 1 &&
                  out.pending[0].address_kind ==
                      PendingReloc::AddressKind::Defined,
              "l5: LDST-only against HIDDEN resolves Defined");
      }
      // CALL26 to a HIDDEN defined function: no PLT stub, no
      // JUMP_SLOT; to a DEFAULT one: one stub (unchanged behavior).
      {
        auto caller = [] {
          ElfSection s;
          s.name = ".text.caller";
          s.type = kShtProgbits;
          s.flags = kShfAlloc | kShfExecinstr;
          s.align = 4;
          s.data = {0x00, 0x00, 0x00, 0x94,  // BL callee
                    0xC0, 0x03, 0x5F, 0xD6};  // ret
          s.relocs = {{0, kRelocCall26, "callee", "", 0}};
          return s;
        };
        auto callee = [] {
          ElfSection s;
          s.name = ".text.callee";
          s.type = kShtProgbits;
          s.flags = kShfAlloc | kShfExecinstr;
          s.align = 4;
          s.data = {0xC0, 0x03, 0x5F, 0xD6};  // ret
          return s;
        };
        for (uint8_t vis : {2, 0}) {
          LinkInput in;
          in.objects = {
              make_obj({caller()}, {func_sym("caller", ".text.caller"),
                                    func_sym("callee", "")}),
              make_obj({callee()},
                       {vis_sym("callee", ".text.callee", kStbGlobal,
                                kSttFunc, vis, 4)})};
          LinkResult out;
          Diagnostics d;
          Check(LinkObjects(in, &out, &d) && !d.has_errors(),
                vis == 2 ? "l5: CALL26 to HIDDEN links"
                         : "l5: CALL26 to DEFAULT links");
          WrittenSo so;
          Diagnostics sd;
          Check(WriteSharedObject(out, SoWriterOptions(), &so, &sd) &&
                    !sd.has_errors(),
                vis == 2 ? "l5: CALL26 to HIDDEN writes out"
                         : "l5: CALL26 to DEFAULT writes out");
          std::string p =
              (tmp / (vis == 2 ? "l5-call-hidden.so" : "l5-call-def.so"))
                  .string();
          Check(WriteFileBytes(p, so.bytes),
                vis == 2 ? "l5: write CALL26/HIDDEN .so"
                         : "l5: write CALL26/DEFAULT .so");
          Check(so.plt_stubs == (vis == 2 ? 0u : 1u) &&
                    readelf_has(p, "-rW", "R_AARCH64_JUMP_SLOT") ==
                        (vis != 2),
                vis == 2 ? "l5: CALL26 to HIDDEN builds no PLT stub"
                         : "l5: CALL26 to DEFAULT builds one PLT stub");
        }
      }
      // ABS64 against a HIDDEN defined object becomes RELATIVE (it
      // has no .dynsym entry for a symbolic ABS64).
      {
        ElfSection tab;
        tab.name = ".data.rel.ro.tab";
        tab.type = kShtProgbits;
        tab.flags = kShfAlloc | kShfWrite;
        tab.align = 8;
        tab.data = std::vector<uint8_t>(8, 0);
        tab.relocs = {{0, kRelocAbs64, "hid_var", "", 0}};
        LinkInput in;
        in.objects = {
            make_obj({tab},
                     {obj_sym("tab", ".data.rel.ro.tab"),
                      ElfSymbol{"hid_var", kStbGlobal, kSttObject, "", 0, 0}}),
            make_obj({data_sec(".data.hid")},
                     {vis_sym("hid_var", ".data.hid", kStbGlobal,
                              kSttObject, 2)})};
        LinkResult out;
        Diagnostics d;
        Check(LinkObjects(in, &out, &d) && !d.has_errors() &&
                  out.pending.size() == 1 &&
                  out.pending[0].dynamic_kind ==
                      PendingReloc::DynamicKind::Relative,
              "l5: ABS64 against HIDDEN becomes RELATIVE");
      }
    }
    // (j) L-8 NDK double-link: the same inputs (backend-shaped object
    // + shipped td_runtime.o + shipped compiler-rt archive) through
    // the self-linker and through NDK clang -shared (lld). The
    // drivers differ on purpose, so the comparison is by set, not by
    // byte: `-nostartfiles` drops the driver's implicit crtbegin
    // (__cxa_atexit/__cxa_finalize UNDs + 2 JUMP_SLOTs) and `-llog
    // -landroid` are passed explicitly (the old driver passed them;
    // the bare clang driver does not).
    {
      std::string ndk = FindAndroidNdk();
      if (ndk.empty()) {
        Check(true, "l5: NDK double-link skipped (no NDK found)");
      } else {
        fs::path repo = fixtures.parent_path().parent_path().parent_path();
        std::vector<uint8_t> rt_o, rt_a;
        Check(ReadFileBytes((repo / "src/runtime/td_runtime.o").string(),
                            &rt_o),
              "l5: read shipped td_runtime.o (double-link)");
        Check(ReadFileBytes(
                  (repo / "src/runtime/libtd_rt_builtins.a").string(),
                  &rt_a),
              "l5: read shipped builtins archive (double-link)");
        // Backend-shaped object, same as (g): ANativeActivity_onCreate
        // calls td_print; 26 strong __td_jni_* + 4 weak __td_js_* /
        // __td_string_* data symbols.
        ElfSection text_main;
        text_main.name = ".text.main";
        text_main.type = kShtProgbits;
        text_main.flags = kShfAlloc | kShfExecinstr;
        text_main.align = 4;
        text_main.data = {0x00, 0x00, 0x00, 0x94,  // BL td_print
                          0xC0, 0x03, 0x5F, 0xD6};  // ret
        text_main.relocs = {{0, kRelocCall26, "td_print", "", 0}};
        ElfSection data_td;
        data_td.name = ".data.td";
        data_td.type = kShtProgbits;
        data_td.flags = kShfAlloc | kShfWrite;
        data_td.align = 8;
        data_td.data = std::vector<uint8_t>(30 * 8, 0);
        std::vector<std::string> td_names;
        for (int i = 0; i < 13; ++i)
          td_names.push_back("__td_jni_class_" + std::to_string(i));
        for (int i = 0; i < 13; ++i)
          td_names.push_back("__td_jni_method_" + std::to_string(i));
        td_names.push_back("__td_js_method_count");
        td_names.push_back("__td_js_methods");
        td_names.push_back("__td_string_table");
        td_names.push_back("__td_string_table_count");
        std::vector<ElfSymbol> syms;
        syms.push_back(func_sym("ANativeActivity_onCreate", ".text.main"));
        syms.push_back(
            ElfSymbol{"td_print", kStbGlobal, kSttNotype, "", 0, 0});
        for (size_t i = 0; i < td_names.size(); ++i) {
          uint8_t bind = i < 26 ? kStbGlobal : 2;  // last 4 are weak
          syms.push_back(obj_sym(td_names[i], ".data.td", i * 8, bind));
        }
        std::vector<uint8_t> backend = make_obj({text_main, data_td}, syms);
        std::string backend_path = (tmp / "l5-backend.o").string();
        Check(WriteFileBytes(backend_path, backend),
              "l5: write backend object (double-link)");
        // Self-link.
        LinkInput in;
        in.objects = {backend, rt_o};
        in.archives = {rt_a};
        auto add_sys = [&](const std::vector<std::string>& names,
                           const std::string& lib) {
          for (const auto& n : names) in.sys_syms.symbols[n] = lib;
        };
        add_sys({"AInputEvent_getType", "AInputQueue_attachLooper",
                 "AInputQueue_detachLooper", "AInputQueue_finishEvent",
                 "AInputQueue_getEvent", "AInputQueue_preDispatchEvent",
                 "AKeyEvent_getAction", "AKeyEvent_getKeyCode",
                 "ALooper_addFd", "ALooper_forThread", "ALooper_prepare",
                 "ALooper_removeFd", "AMotionEvent_getAction",
                 "AMotionEvent_getX", "AMotionEvent_getY",
                 "ANativeActivity_finish", "ANativeWindow_getFormat",
                 "ANativeWindow_getHeight", "ANativeWindow_getWidth",
                 "ANativeWindow_lock", "ANativeWindow_setBuffersGeometry",
                 "ANativeWindow_unlockAndPost"},
                "libandroid.so");
        add_sys({"__android_log_print"}, "liblog.so");
        add_sys({"__errno", "abort", "calloc", "clock_gettime", "eventfd",
                 "fclose", "fflush", "fopen", "fprintf", "free", "getauxval",
                 "localtime_r", "malloc", "memcmp", "memcpy", "memfd_create",
                 "memset", "pthread_cond_broadcast", "pthread_cond_destroy",
                 "pthread_cond_init", "pthread_cond_signal",
                 "pthread_cond_wait", "pthread_cond_timedwait",
                 "pthread_condattr_destroy", "pthread_condattr_init",
                 "pthread_condattr_setclock", "pthread_create",
                 "pthread_detach",
                 "pthread_equal", "pthread_getspecific", "pthread_join",
                 "pthread_key_create", "pthread_key_delete",
                 "pthread_mutex_destroy", "pthread_mutex_init",
                 "pthread_mutex_lock", "pthread_mutex_unlock", "pthread_once",
                 "pthread_self", "pthread_setspecific", "read", "realloc",
                 "snprintf", "strcmp", "strlen", "strncmp", "sysconf",
                 "vsnprintf", "write", "__system_property_get"},
                "libc.so");
        LinkResult out;
        Diagnostics d;
        Check(LinkObjects(in, &out, &d) && !d.has_errors(),
              "l5: double-link self-linker links");
        WrittenSo so;
        Diagnostics sd;
        Check(WriteSharedObject(out, SoWriterOptions(), &so, &sd) &&
                  !sd.has_errors(),
              "l5: double-link self-linker writes out");
        std::string self_path = (tmp / "l5-self.so").string();
        Check(WriteFileBytes(self_path, so.bytes),
              "l5: write self-linked .so (double-link)");
        // NDK link of the same inputs.
        std::string lld_path = (tmp / "l5-lld.so").string();
        std::string clang =
            (fs::path(ndk) / "toolchains/llvm/prebuilt/linux-x86_64/bin" /
             "aarch64-linux-android21-clang")
                .string();
        std::string rt_path =
            (repo / "src/runtime/td_runtime.o").string();
        std::string ar_path =
            (repo / "src/runtime/libtd_rt_builtins.a").string();
        Check(SystemOk("\"" + clang + "\" -shared -nostartfiles -llog "
                       "-landroid -o \"" +
                       lld_path + "\" \"" + backend_path + "\" \"" + rt_path +
                       "\" \"" + ar_path + "\""),
              "l5: double-link NDK clang links the same inputs");
        std::vector<uint8_t> lld_bytes;
        Check(ReadFileBytes(lld_path, &lld_bytes),
              "l5: read NDK-linked .so (double-link)");
        // .dynsym: same name set, same bind/vis, same DEF/UND split;
        // the single type difference is memfd_create: the self-linker
        // infers OBJECT from the GOT-pair use, lld keeps NOTYPE
        // (the API-21 stub has no memfd_create definition to copy
        // the type from).
        auto self_dyn = sym_entries(self_path, ".dynsym");
        auto lld_dyn = sym_entries(lld_path, ".dynsym");
        bool dyn_names = self_dyn.size() == lld_dyn.size();
        for (const auto& kv : self_dyn)
          if (lld_dyn.count(kv.first) == 0) dyn_names = false;
        Check(dyn_names,
              "l5: double-link .dynsym name sets match (self vs lld)");
        bool dyn_attrs = true;
        for (const auto& kv : self_dyn) {
          auto it = lld_dyn.find(kv.first);
          if (it == lld_dyn.end()) continue;
          if (kv.first == "memfd_create") {
            if (kv.second != "OBJECT WEAK DEFAULT UND" ||
                it->second != "NOTYPE WEAK DEFAULT UND")
              dyn_attrs = false;
          } else if (kv.second != it->second) {
            dyn_attrs = false;
          }
        }
        Check(dyn_attrs,
              "l5: double-link .dynsym attrs match (memfd_create "
              "OBJECT-vs-NOTYPE only)");
        // .got: same slot count (32). .rela.dyn: same total and same
        // ABS64/JUMP_SLOT counts; the GLOB_DAT/RELATIVE split differs
        // by exactly the defined-GOT slots (31 = got_slots - 1
        // memfd_create): lld fills a defined global's GOT slot with
        // GLOB_DAT, the self-linker with RELATIVE (design §4.3).
        auto count_type = [&](const std::string& path,
                              const std::string& type) {
          std::string t = readelf_text(path, "-rW");
          size_t n = 0, p = 0;
          while ((p = t.find(type, p)) != std::string::npos) {
            ++n;
            p += type.size();
          }
          return n;
        };
        uint64_t lld_got_off = 0, lld_got_addr = 0, lld_got_size = 0;
        Check(so_section(lld_bytes, ".got", &lld_got_addr, &lld_got_off,
                         &lld_got_size) &&
                  lld_got_size / 8 == so.got_slots,
              "l5: double-link .got slot counts match (self vs lld)");
        size_t self_abs =
            count_type(self_path, "R_AARCH64_ABS64");
        size_t lld_abs = count_type(lld_path, "R_AARCH64_ABS64");
        size_t self_jump =
            count_type(self_path, "R_AARCH64_JUMP_SLOT");
        size_t lld_jump = count_type(lld_path, "R_AARCH64_JUMP_SLOT");
        size_t self_glob = count_type(self_path, "R_AARCH64_GLOB_DAT");
        size_t lld_glob = count_type(lld_path, "R_AARCH64_GLOB_DAT");
        size_t self_rel = count_type(self_path, "R_AARCH64_RELATIVE");
        size_t lld_rel = count_type(lld_path, "R_AARCH64_RELATIVE");
        Check(self_abs == lld_abs && self_jump == lld_jump &&
                  self_abs + self_jump + self_glob + self_rel ==
                      lld_abs + lld_jump + lld_glob + lld_rel + 1,
              "l5: double-link .rela.dyn totals + ABS64/JUMP_SLOT match "
              "(+1: the __dso_handle RELATIVE the self-linker "
              "synthesizes as the crtbegin equivalent; the "
              "-nostartfiles lld link has no crtbegin)");
        Check(lld_glob == self_glob + (so.got_slots - 1) &&
                  lld_rel == self_rel - so.got_slots,
              "l5: double-link GLOB_DAT/RELATIVE split differs only by "
              "the defined-GOT slots (lld GLOB_DAT vs §4.3 RELATIVE) "
              "plus the dso RELATIVE");
        // NEEDED: lld also records libdl (the clang driver default);
        // the self-linker omits it by reference (L-0 ②).
        Check(readelf_has(lld_path, "-d", "libdl.so") &&
                  !readelf_has(self_path, "-d", "libdl.so") &&
                  readelf_has(self_path, "-d", "liblog.so") &&
                  readelf_has(self_path, "-d", "libandroid.so") &&
                  readelf_has(self_path, "-d", "libc.so"),
              "l5: double-link NEEDED differs only by driver libdl");
      }
    }
    // (h) FindPrebuiltRuntime: lookup order + SHA-256 binding.
    {
      fs::path repo = fixtures.parent_path().parent_path().parent_path();
      std::string shipped =
          (repo / "src/runtime/td_runtime.o").string();
      std::vector<uint8_t> rt_bytes;
      Check(ReadFileBytes(shipped, &rt_bytes),
            "l5: read shipped td_runtime.o (lookup)");
      // The shipped object's hash is the code constant and the
      // manifest's first 64-hex token (PREBUILT.md).
      std::string manifest;
      {
        std::vector<uint8_t> mb;
        Check(ReadFileBytes(
                  (repo / "src/runtime/PREBUILT.md").string(), &mb),
              "l5: read PREBUILT.md");
        manifest.assign(mb.begin(), mb.end());
      }
      std::string manifest_hash;
      for (size_t i = 0; i + 64 <= manifest.size(); ++i) {
        bool hex = true;
        for (size_t j = 0; j < 64; ++j) {
          char c = manifest[i + j];
          bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
          if (!ok) { hex = false; break; }
        }
        if (hex) { manifest_hash = manifest.substr(i, 64); break; }
      }
      Check(!manifest_hash.empty() &&
                manifest_hash == kPrebuiltRuntimeSha256,
            "l5: PREBUILT.md hash matches the code constant");
      Check(sha256_hex(rt_bytes.data(), rt_bytes.size()) ==
                kPrebuiltRuntimeSha256,
            "l5: shipped td_runtime.o hash matches the constant");
      // Explicit .o path finds it.
      setenv("TIEDIRECT_RUNTIME_O", shipped.c_str(), 1);
      unsetenv("TIEDIRECT_RUNTIME_DIR");
      {
        Diagnostics d;
        Check(FindPrebuiltRuntime(d) == shipped && !d.has_errors(),
              "l5: TIEDIRECT_RUNTIME_O finds the shipped object");
      }
      // Explicit dir finds it.
      unsetenv("TIEDIRECT_RUNTIME_O");
      setenv("TIEDIRECT_RUNTIME_DIR",
             (repo / "src/runtime").string().c_str(), 1);
      {
        Diagnostics d;
        Check(FindPrebuiltRuntime(d) == shipped && !d.has_errors(),
              "l5: TIEDIRECT_RUNTIME_DIR finds the shipped object");
      }
      // A tampered copy is PKG-433, never silently used.
      std::string tampered = (tmp / "l5-tampered.o").string();
      std::vector<uint8_t> bad = rt_bytes;
      bad[bad.size() / 2] ^= 0xff;
      Check(WriteFileBytes(tampered, bad), "l5: write tampered .o");
      unsetenv("TIEDIRECT_RUNTIME_DIR");
      setenv("TIEDIRECT_RUNTIME_O", tampered.c_str(), 1);
      {
        Diagnostics d;
        Check(FindPrebuiltRuntime(d).empty() && HasCode(d, "PKG-433"),
              "l5: tampered prebuilt .o -> PKG-433");
      }
      // Nothing set and nothing findable from this cwd -> "".
      unsetenv("TIEDIRECT_RUNTIME_O");
      unsetenv("TIEDIRECT_RUNTIME_DIR");
      {
        Diagnostics d;
        Check(FindPrebuiltRuntime(d).empty() && !d.has_errors(),
              "l5: no runtime env and no CWD copy -> not found");
      }
    }
  }

  // §30. L-6: the shipped system library symbol list (S4-L-5 (a)) —
  // parse, load, share with the linker, and V-S10 without NDK.
  {
    using namespace self_linker;
    fs::path repo = fixtures.parent_path().parent_path().parent_path();
    fs::path shipped = repo / "src/runtime/system_symbols.txt";
    std::vector<uint8_t> list_bytes;
    Check(ReadFileBytes(shipped.string(), &list_bytes),
          "l6: read shipped list");

    // (a) The shipped list parses: 4 libraries, spot checks, the
    // provider map agrees, the file is sorted with no duplicates, and
    // the bytes hash to the shipped constant (version binding, same
    // discipline as the prebuilt .o in §29).
    SystemSymbolList list;
    {
      std::string error;
      Check(ParseSystemSymbolList(list_bytes, &list, &error) && error.empty(),
            "l6: shipped list parses");
      Check(sha256_hex(list_bytes.data(), list_bytes.size()) ==
                kSystemSymbolsSha256,
            "l6: shipped list hash matches the constant");
      Check(list.by_library.size() == 4,
            "l6: shipped list has 4 libraries");
      auto has = [&](const std::string& lib, const std::string& sym) {
        auto it = list.by_library.find(lib);
        return it != list.by_library.end() && it->second.count(sym) != 0;
      };
      Check(has("libc.so", "calloc") && has("libc.so", "memfd_create"),
            "l6: spot check libc.so");
      Check(has("liblog.so", "__android_log_print"),
            "l6: spot check liblog.so");
      Check(has("libandroid.so", "ANativeActivity_finish"),
            "l6: spot check libandroid.so");
      Check(has("libdl.so", "dlopen") && has("libdl.so", "dlsym"),
            "l6: spot check libdl.so");
      const std::string* calloc_lib = list.provider.Lookup("calloc");
      Check(calloc_lib != nullptr && *calloc_lib == "libc.so",
            "l6: provider resolves calloc -> libc.so");
      const std::string* dlopen_lib = list.provider.Lookup("dlopen");
      Check(dlopen_lib != nullptr && *dlopen_lib == "libdl.so",
            "l6: provider resolves dlopen -> libdl.so");
      Check(list.provider.Lookup("td_no_such_symbol") == nullptr,
            "l6: provider misses unknown symbol");
      // The file is sorted by (library, symbol) with no duplicates.
      std::string text(list_bytes.begin(), list_bytes.end());
      std::vector<std::pair<std::string, std::string>> pairs;
      size_t pos = 0;
      bool well_formed = true;
      while (pos <= text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        if (line.empty() || line[0] == '#') continue;
        size_t tab = line.find('\t');
        if (tab == std::string::npos) {
          well_formed = false;
          break;
        }
        pairs.emplace_back(line.substr(0, tab), line.substr(tab + 1));
      }
      Check(well_formed && std::is_sorted(pairs.begin(), pairs.end()) &&
                std::adjacent_find(pairs.begin(), pairs.end()) ==
                    pairs.end(),
            "l6: shipped list is sorted, no duplicates");
      size_t total = 0;
      for (const auto& kv : list.by_library) total += kv.second.size();
      Check(total == pairs.size() && total > 1000,
            "l6: parsed entry count matches file lines");
    }

    // (b) Loader errors are PKG-438, never silent. A tampered or
    // missing list fails; malformed content is rejected by the parser
    // directly (the loader checks the hash before parsing, so a bad
    // line can only reach the parser with a matching hash in a test).
    {
      std::string tampered = (tmp / "l6-tampered.txt").string();
      std::vector<uint8_t> bad = list_bytes;
      bad[bad.size() / 2] ^= 0xff;
      Check(WriteFileBytes(tampered, bad), "l6: write tampered list");
      setenv("TIEDIRECT_SYSTEM_SYMBOLS", tampered.c_str(), 1);
      {
        Diagnostics d;
        SystemSymbolList out;
        Check(!LoadSystemSymbolList(&out, d) && HasCode(d, "PKG-438"),
              "l6: tampered list -> PKG-438");
      }
      setenv("TIEDIRECT_SYSTEM_SYMBOLS",
             (tmp / "l6-no-such.txt").string().c_str(), 1);
      {
        Diagnostics d;
        SystemSymbolList out;
        Check(!LoadSystemSymbolList(&out, d) && HasCode(d, "PKG-438"),
              "l6: missing list -> PKG-438");
      }
      {
        std::string error;
        SystemSymbolList out;
        std::vector<uint8_t> bad_line = {'l', 'i', 'b', 'c', '.', 's',
                                         'o', ' ', 'f', 'o', 'o', '\n'};
        Check(!ParseSystemSymbolList(bad_line, &out, &error) &&
                  !error.empty(),
              "l6: malformed line rejected by parser");
        std::vector<uint8_t> dup = {'l', 'i', 'b', 'c', '.', 's', 'o',
                                    '\t', 'f', 'o', 'o', '\n', 'l', 'i',
                                    'b', 'c', '.', 's', 'o', '\t', 'f',
                                    'o', 'o', '\n'};
        Check(!ParseSystemSymbolList(dup, &out, &error),
              "l6: duplicate pair rejected by parser");
        std::vector<uint8_t> unknown_lib = {'l', 'i', 'b', 'X', '.',
                                            's', 'o', '\t', 'f', 'o',
                                            'o', '\n'};
        Check(!ParseSystemSymbolList(unknown_lib, &out, &error),
              "l6: unknown library rejected by parser");
      }
      // Restore the default for the rest of the suite.
      setenv("TIEDIRECT_SYSTEM_SYMBOLS", shipped.string().c_str(), 1);
    }

    // (c) The self-linker resolves through the loaded list (§5.2
    // step 3): the loaded provider is plugged in as-is, one libc +
    // one liblog call link with the right DT_NEEDED entries, an
    // unknown symbol still fails with PKG-435, and every §29
    // hand-built symbol is present in the loaded list with the same
    // library.
    {
      Diagnostics d;
      SystemSymbolList loaded;
      Check(LoadSystemSymbolList(&loaded, d) && !d.has_errors(),
            "l6: loader loads the shipped list");
      // §29's hand-built table (the 59 td_runtime.o needs + the 10
      // archive members need transitively).
      static const std::pair<const char*, const char*> kL5SysSyms[] = {
          {"AInputEvent_getType", "libandroid.so"},
          {"AInputQueue_attachLooper", "libandroid.so"},
          {"AInputQueue_detachLooper", "libandroid.so"},
          {"AInputQueue_finishEvent", "libandroid.so"},
          {"AInputQueue_getEvent", "libandroid.so"},
          {"AInputQueue_preDispatchEvent", "libandroid.so"},
          {"AKeyEvent_getAction", "libandroid.so"},
          {"AKeyEvent_getKeyCode", "libandroid.so"},
          {"ALooper_addFd", "libandroid.so"},
          {"ALooper_forThread", "libandroid.so"},
          {"ALooper_prepare", "libandroid.so"},
          {"ALooper_removeFd", "libandroid.so"},
          {"AMotionEvent_getAction", "libandroid.so"},
          {"AMotionEvent_getX", "libandroid.so"},
          {"AMotionEvent_getY", "libandroid.so"},
          {"ANativeActivity_finish", "libandroid.so"},
          {"ANativeWindow_getFormat", "libandroid.so"},
          {"ANativeWindow_getHeight", "libandroid.so"},
          {"ANativeWindow_getWidth", "libandroid.so"},
          {"ANativeWindow_lock", "libandroid.so"},
          {"ANativeWindow_setBuffersGeometry", "libandroid.so"},
          {"ANativeWindow_unlockAndPost", "libandroid.so"},
          {"__android_log_print", "liblog.so"},
          {"__errno", "libc.so"},
          {"abort", "libc.so"},
          {"calloc", "libc.so"},
          {"clock_gettime", "libc.so"},
          {"eventfd", "libc.so"},
          {"fclose", "libc.so"},
          {"fflush", "libc.so"},
          {"fopen", "libc.so"},
          {"fprintf", "libc.so"},
          {"free", "libc.so"},
          {"getauxval", "libc.so"},
          {"localtime_r", "libc.so"},
          {"malloc", "libc.so"},
          {"memcmp", "libc.so"},
          {"memcpy", "libc.so"},
          {"memfd_create", "libc.so"},
          {"memset", "libc.so"},
          {"pthread_cond_broadcast", "libc.so"},
          {"pthread_cond_destroy", "libc.so"},
          {"pthread_cond_init", "libc.so"},
          {"pthread_cond_signal", "libc.so"},
          {"pthread_cond_wait", "libc.so"},
          {"pthread_create", "libc.so"},
          {"pthread_detach", "libc.so"},
          {"pthread_equal", "libc.so"},
          {"pthread_getspecific", "libc.so"},
          {"pthread_join", "libc.so"},
          {"pthread_key_create", "libc.so"},
          {"pthread_key_delete", "libc.so"},
          {"pthread_mutex_destroy", "libc.so"},
          {"pthread_mutex_init", "libc.so"},
          {"pthread_mutex_lock", "libc.so"},
          {"pthread_mutex_unlock", "libc.so"},
          {"pthread_once", "libc.so"},
          {"pthread_self", "libc.so"},
          {"pthread_setspecific", "libc.so"},
          {"read", "libc.so"},
          {"realloc", "libc.so"},
          {"snprintf", "libc.so"},
          {"strcmp", "libc.so"},
          {"strlen", "libc.so"},
          {"strncmp", "libc.so"},
          {"sysconf", "libc.so"},
          {"vsnprintf", "libc.so"},
          {"write", "libc.so"},
          {"__system_property_get", "libc.so"},
      };
      std::string first_bad;
      for (const auto& kv : kL5SysSyms) {
        const std::string* got = loaded.provider.Lookup(kv.first);
        if (got == nullptr || *got != kv.second) {
          first_bad = std::string(kv.first) + " -> " +
                      (got == nullptr ? "(missing)" : *got);
          break;
        }
      }
      Check(first_bad.empty(),
            "l6: §29 hand-built symbols covered by shipped list" +
                (first_bad.empty()
                     ? std::string()
                     : " (first mismatch: " + first_bad + ")"));
      auto make_obj = [](std::vector<ElfSection> secs,
                         std::vector<ElfSymbol> syms) {
        return write_elf_object(secs, syms);
      };
      auto func_sym = [](const std::string& name, const std::string& sec) {
        return ElfSymbol{name, kStbGlobal, kSttFunc, sec, 0, 8};
      };
      auto caller_sec = [](std::vector<std::string> calls) {
        ElfSection s;
        s.name = ".text.main";
        s.type = kShtProgbits;
        s.flags = kShfAlloc | kShfExecinstr;
        s.align = 4;
        s.data = {0xC0, 0x03, 0x5F, 0xD6};  // ret
        for (const auto& callee : calls) {
          s.data.insert(s.data.end(), {0x00, 0x00, 0x00, 0x94});  // BL
          s.relocs.push_back({static_cast<uint32_t>(s.data.size() - 4),
                              kRelocCall26, callee, "", 0});
        }
        return s;
      };
      {
        LinkInput in;
        in.objects = {make_obj(
            {caller_sec({"calloc", "__android_log_print"})},
            {func_sym("main", ".text.main"),
             ElfSymbol{"calloc", kStbGlobal, kSttNotype, "", 0, 0},
             ElfSymbol{"__android_log_print", kStbGlobal, kSttNotype, "",
                       0, 0}})};
        in.sys_syms = loaded.provider;  // the loaded list, as-is
        LinkResult out;
        Diagnostics d2;
        Check(LinkObjects(in, &out, &d2) && !d2.has_errors(),
              "l6: link through loaded list");
        Check(out.import_functions ==
                  std::vector<std::string>{"calloc",
                                           "__android_log_print"} &&
                  // DT_NEEDED is in canonical order (liblog,
                  // libandroid, libdl, libc — the order lld emits),
                  // not first-use order.
                  out.needed ==
                      std::vector<std::string>{"liblog.so", "libc.so"},
              "l6: loaded list resolves calloc->libc.so, log->liblog.so");
      }
      {
        LinkInput in;
        in.objects = {make_obj(
            {caller_sec({"calloc", "__android_log_print", "td_nope"})},
            {func_sym("main", ".text.main"),
             ElfSymbol{"calloc", kStbGlobal, kSttNotype, "", 0, 0},
             ElfSymbol{"__android_log_print", kStbGlobal, kSttNotype, "",
                       0, 0},
             ElfSymbol{"td_nope", kStbGlobal, kSttNotype, "", 0, 0}})};
        in.sys_syms = loaded.provider;
        LinkResult out;
        Diagnostics d2;
        Check(!LinkObjects(in, &out, &d2) &&
                  HasCode(d2, "PKG-435"),
              "l6: unknown symbol through loaded list -> PKG-435");
      }
    }

    // (d) V-S10 with the NDK hidden: the good APK still passes V-S10
    // (not skipped) and the bad .so APK is still caught with PKG-454.
    // Under the old sysroot code both would have been skipped.
    {
      // Build the bad .so while the NDK is still visible (the link
      // driver needs it); the verify steps below do not.
      std::string undef_c = (fixtures / "app_undef.c").string();
      std::string undef_o = (tmp / "l6-app_undef.o").string();
      Check(CompileFixture(undef_c, undef_o), "l6: compile undef fixture");
      std::vector<uint8_t> undef_obj;
      Check(ReadFileBytes(undef_o, &undef_obj), "l6: read undef .o");
      std::string rt_c = (fixtures / "td_runtime.c").string();
      LinkOptions undef_opts;
      setenv("TIEDIRECT_RUNTIME_C", rt_c.c_str(), 1);
      Diagnostics du;
      std::vector<uint8_t> bad_so =
          linkObjectsToSharedLibrary({undef_obj}, undef_opts, du);
      unsetenv("TIEDIRECT_RUNTIME_C");
      Check(!bad_so.empty() && !du.has_errors(), "l6: link bad .so");
      auto build_apk_with_so = [&](const std::vector<uint8_t>& so_bytes,
                                   ApkFile* out, Diagnostics* d_out) {
        ManifestDecl decl;
        decl.package_name = "com.example.test";
        decl.label = "测试";
        decl.min_sdk = 26;
        decl.target_sdk = 35;
        decl.capabilities = {"notify"};
        decl.so_name = "app";
        Diagnostics db;
        // D-INT-129：清单 icon 须解析为引用（fail-closed），须挂
        // IconBindings/池，否则默认 @mipmap/ic_launcher 查不到、
        // 清单生成直接失败（与 vs10 节的 helper 一致）。
        BindingTable icon_bindings = IconBindings();
        std::vector<uint8_t> axml =
            generate_manifest_axml(decl, icon_bindings, db);
        if (axml.empty() || db.has_errors()) return false;
        SharedLibrary so;
        so.bytes = so_bytes;
        Diagnostics dp;
        Packaging packaging(so, decl, axml, dp);
        packaging.set_resources_arsc(IconArsc());  // D-INT-129
        packaging.set_resource_pool(IconPool());  // D-INT-129
        SigningConfig signing;
        signing.project_dir = tmp.string();
        signing.key_bits = 1024;
        packaging.set_signing_config(signing);
        *out = packaging.build_apk();
        *d_out = dp;
        return !out->bytes.empty() && !dp.has_errors();
      };
      // Hide the NDK completely: both env vars point nowhere, and
      // HOME (FindAndroidNdk's default candidate) points at tmp.
      std::string save_ndk_home =
          getenv("ANDROID_NDK_HOME") == nullptr
              ? std::string()
              : getenv("ANDROID_NDK_HOME");
      std::string save_tiecc_ndk =
          getenv("TIECC_NDK") == nullptr ? std::string()
                                         : getenv("TIECC_NDK");
      std::string save_home =
          getenv("HOME") == nullptr ? std::string() : getenv("HOME");
      std::string no_ndk = (tmp / "l6-no-ndk").string();
      setenv("ANDROID_NDK_HOME", no_ndk.c_str(), 1);
      setenv("TIECC_NDK", no_ndk.c_str(), 1);
      setenv("HOME", tmp.string().c_str(), 1);
      Check(FindAndroidNdk().empty(), "l6: NDK hidden for V-S10 check");
      {
        Diagnostics dv;
        VerifyResult vr = verify_apk_bytes(apk_bytes, dv);
        bool vs10_ok = false;
        for (const auto& item : vr.items)
          if (item.id == "V-S10" && item.passed && !item.skipped)
            vs10_ok = true;
        Check(vr.ok && vs10_ok,
              "l6: good apk V-S10 passes without NDK (not skipped)");
      }
      {
        ApkFile bad_apk;
        Diagnostics dpb;
        bool built = build_apk_with_so(bad_so, &bad_apk, &dpb);
        Check(!built && HasCode(dpb, "PKG-454"),
              "l6: bad .so apk fails with PKG-454 without NDK");
      }
      if (save_ndk_home.empty())
        unsetenv("ANDROID_NDK_HOME");
      else
        setenv("ANDROID_NDK_HOME", save_ndk_home.c_str(), 1);
      if (save_tiecc_ndk.empty())
        unsetenv("TIECC_NDK");
      else
        setenv("TIECC_NDK", save_tiecc_ndk.c_str(), 1);
      if (save_home.empty())
        unsetenv("HOME");
      else
        setenv("HOME", save_home.c_str(), 1);
    }
  }

  // §31. L-7: driver seam switch — the APK .so default path goes
  // through the self-linker (no NDK, no subprocess). The old NDK
  // driver survives only behind the explicit TIEDIRECT_RUNTIME_C
  // escape hatch (seam tests d3/vs10/pkg448/l6(d) above still use
  // it); everything below runs the seam with no .c runtime.
  {
    using namespace self_linker;
    auto make_obj = [](std::vector<ElfSection> secs,
                       std::vector<ElfSymbol> syms) {
      return write_elf_object(secs, syms);
    };
    auto func_sym = [](const std::string& name, const std::string& sec,
                       uint8_t bind = kStbGlobal) {
      return ElfSymbol{name, bind, kSttFunc, sec, 0, 8};
    };
    auto obj_sym = [](const std::string& name, const std::string& sec,
                      uint64_t off = 0, uint8_t bind = kStbGlobal) {
      return ElfSymbol{name, bind, kSttObject, sec, off, 8};
    };
    auto diag_has = [](const Diagnostics& d, const std::string& code,
                       const std::string& fragment) {
      for (const auto& item : d.items())
        if (item.code == code &&
            item.message.find(fragment) != std::string::npos)
          return true;
      return false;
    };
    auto readelf_text = [&](const std::string& path,
                            const std::string& args) {
      std::string out_path = (tmp / "l7-readelf.txt").string();
      SystemOk("aarch64-linux-gnu-readelf " + args + " \"" + path +
               "\" > \"" + out_path + "\" 2>&1");
      std::vector<uint8_t> bytes;
      if (!ReadFileBytes(out_path, &bytes)) return std::string();
      return std::string(bytes.begin(), bytes.end());
    };
    auto readelf_has = [&](const std::string& path,
                           const std::string& args,
                           const std::string& needle) {
      return readelf_text(path, args).find(needle) != std::string::npos;
    };
    // Backend-shaped object (mirror §29 (g)): the entry calls one
    // runtime helper and defines the 30 __td_* data symbols the
    // shipped td_runtime.o needs (26 strong __td_jni_*, 4 weak
    // __td_js_*/__td_string_*). The callee is a parameter so the
    // negative check below can call an unresolvable symbol instead.
    auto td_app_obj = [&](const std::string& callee,
                        bool with_debug = false) {
      ElfSection text_main;
      text_main.name = ".text.main";
      text_main.type = kShtProgbits;
      text_main.flags = kShfAlloc | kShfExecinstr;
      text_main.align = 4;
      text_main.data = {0x00, 0x00, 0x00, 0x94,  // BL callee
                        0xC0, 0x03, 0x5F, 0xD6};  // ret
      text_main.relocs = {{0, kRelocCall26, callee, "", 0}};
      ElfSection data_td;
      data_td.name = ".data.td";
      data_td.type = kShtProgbits;
      data_td.flags = kShfAlloc | kShfWrite;
      data_td.align = 8;
      data_td.data = std::vector<uint8_t>(30 * 8, 0);
      std::vector<std::string> td_names;
      for (int i = 0; i < 13; ++i)
        td_names.push_back("__td_jni_class_" + std::to_string(i));
      for (int i = 0; i < 13; ++i)
        td_names.push_back("__td_jni_method_" + std::to_string(i));
      td_names.push_back("__td_js_method_count");
      td_names.push_back("__td_js_methods");
      td_names.push_back("__td_string_table");
      td_names.push_back("__td_string_table_count");
      std::vector<ElfSymbol> syms;
      syms.push_back(func_sym("ANativeActivity_onCreate", ".text.main"));
      syms.push_back(
          ElfSymbol{callee, kStbGlobal, kSttNotype, "", 0, 0});
      for (size_t i = 0; i < td_names.size(); ++i)
        syms.push_back(obj_sym(td_names[i], ".data.td", i * 8));
      std::vector<ElfSection> secs{text_main, data_td};
      if (with_debug) {
        // Non-alloc debug info, as the real backend emits: stripped
        // builds must drop it, not copy it over the ELF header.
        ElfSection dbg;
        dbg.name = ".debug_line";
        dbg.type = kShtProgbits;
        dbg.flags = 0;
        dbg.align = 1;
        dbg.data = {0x01, 0x11, 0x01, 0x25, 0x08, 0x13, 0x05, 0x03,
                    0x08, 0x00, 0x00, 0x02, 0x2e, 0x00, 0x03, 0x08};
        secs.push_back(dbg);
      }
      return make_obj(secs, syms);
    };
    auto build_apk_with_so = [&](const std::vector<uint8_t>& so_bytes,
                                 ApkFile* out, Diagnostics* d_out) {
      ManifestDecl decl;
      decl.package_name = "com.example.test";
      decl.label = "测试";
      decl.min_sdk = 26;
      decl.target_sdk = 35;
      decl.capabilities = {"notify"};
      decl.so_name = "app";
      Diagnostics db;
      // D-INT-129：清单 icon 须解析为引用（fail-closed），须挂
      // IconBindings/池，否则默认 @mipmap/ic_launcher 查不到、
      // 清单生成直接失败（与 vs10 节的 helper 一致）。
      BindingTable icon_bindings = IconBindings();
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, icon_bindings, db);
      if (axml.empty() || db.has_errors()) return false;
      SharedLibrary so;
      so.bytes = so_bytes;
      Diagnostics dp;
      Packaging packaging(so, decl, axml, dp);
      packaging.set_resources_arsc(IconArsc());  // D-INT-129
      packaging.set_resource_pool(IconPool());  // D-INT-129
      SigningConfig signing;
      signing.project_dir = tmp.string();
      signing.key_bits = 1024;
      packaging.set_signing_config(signing);
      *out = packaging.build_apk();
      *d_out = dp;
      return !out->bytes.empty() && !dp.has_errors();
    };
    fs::path repo = fixtures.parent_path().parent_path().parent_path();
    fs::path rt_dir = repo / "src/runtime";
    // Save the env this section touches, restore at the end.
    auto save_var = [](const char* name) {
      const char* v = getenv(name);
      return v == nullptr ? std::string("\x01") : std::string(v);
    };
    auto restore_var = [](const char* name, const std::string& saved) {
      if (saved == "\x01")
        unsetenv(name);
      else
        setenv(name, saved.c_str(), 1);
    };
    std::string save_rt_dir = save_var("TIEDIRECT_RUNTIME_DIR");
    std::string save_rt_o = save_var("TIEDIRECT_RUNTIME_O");
    std::string save_rt_a = save_var("TIEDIRECT_RT_BUILTINS_A");
    std::string save_rt_c = save_var("TIEDIRECT_RUNTIME_C");
    std::string save_ndk_home = save_var("ANDROID_NDK_HOME");
    std::string save_tiecc_ndk = save_var("TIECC_NDK");
    std::string save_home = save_var("HOME");
    // The shipped prebuilt files are found through
    // TIEDIRECT_RUNTIME_DIR (one var covers the .o and the .a).
    setenv("TIEDIRECT_RUNTIME_DIR", rt_dir.string().c_str(), 1);
    unsetenv("TIEDIRECT_RUNTIME_O");
    unsetenv("TIEDIRECT_RT_BUILTINS_A");
    unsetenv("TIEDIRECT_RUNTIME_C");
    std::vector<uint8_t> app_obj = td_app_obj("td_print");
    // (a) NDK hidden: the seam still links — the default path uses
    // no NDK at all (a leftover FindAndroidNdk call would fail here
    // with PKG-433, so this check is sensitive to it).
    std::vector<uint8_t> seam_so;
    {
      std::string no_ndk = (tmp / "l7-no-ndk").string();
      setenv("ANDROID_NDK_HOME", no_ndk.c_str(), 1);
      setenv("TIECC_NDK", no_ndk.c_str(), 1);
      setenv("HOME", tmp.string().c_str(), 1);
      Check(FindAndroidNdk().empty(), "l7: NDK hidden for seam check");
      Diagnostics d;
      LinkOptions opts;
      seam_so = linkObjectsToSharedLibrary({app_obj}, opts, d);
      Check(!seam_so.empty() && !d.has_errors(),
            "l7: seam links with NDK hidden");
      restore_var("ANDROID_NDK_HOME", save_ndk_home);
      restore_var("TIECC_NDK", save_tiecc_ndk);
      restore_var("HOME", save_home);
    }
    // (b) Structural fingerprints of the self-linker on the seam .so
    // (design §2.2: E-2/E-4/E-5/E-9/E-10).
    {
      std::string so_path = (tmp / "l7-seam.so").string();
      Check(WriteFileBytes(so_path, seam_so), "l7: write l7-seam.so");
      Check(elf_machine(seam_so) == 183 &&
                elf_has_symbol(seam_so, "ANativeActivity_onCreate") &&
                elf_has_symbol(seam_so, "td_print"),
            "l7: seam .so machine + root + td_print");
      Check(elf_needed_libraries(seam_so) ==
                std::vector<std::string>{"liblog.so", "libandroid.so",
                                         "libc.so"},
            "l7: seam .so NEEDED is reference-driven (log/android/"
            "libc, no libdl)");
      Check(elf_verneed_names(seam_so).empty(),
            "l7: seam .so has no VERNEED");
      Check(!readelf_has(so_path, "-S", ".note.android.ident"),
            "l7: seam .so has no .note.android.ident");
      Check(readelf_has(so_path, "-l", "0x4000"),
            "l7: seam .so LOAD segments 16KB-aligned");
      Check(readelf_has(so_path, "-r -W", "R_AARCH64_RELATIVE"),
            "l7: seam .so has RELATIVE relocs");
      Check(readelf_has(so_path, "-d", "BIND_NOW") &&
                !readelf_has(so_path, "-d", "SONAME"),
            "l7: seam .so BIND_NOW, no SONAME");
      Diagnostics rd;
      Check(CheckRootSymbolPresent(seam_so, "ANativeActivity_onCreate",
                                   &rd),
            "l7: seam .so PKG-432 post-check passes");
    }
    // (c) GC on (the driver default for APK, cmd_build.cpp:439):
    // the seam still links and the entry + its callee survive.
    {
      Diagnostics d;
      LinkOptions opts;
      opts.gc_sections = true;
      std::vector<uint8_t> gc_so =
          linkObjectsToSharedLibrary({app_obj}, opts, d);
      Check(!gc_so.empty() && !d.has_errors(),
            "l7: seam links with gc_sections=true");
      Check(elf_has_symbol(gc_so, "ANativeActivity_onCreate") &&
                elf_has_symbol(gc_so, "td_print"),
            "l7: GC keeps entry + td_print");
      std::vector<std::string> needed = elf_needed_libraries(gc_so);
      bool has_libc = false, has_glibc_so = false, has_libdl = false;
      for (const std::string& lib : needed) {
        if (lib == "libc.so") has_libc = true;
        if (lib == "libc.so.6") has_glibc_so = true;
        if (lib == "libdl.so") has_libdl = true;
      }
      Check(has_libc && !has_glibc_so && !has_libdl,
            "l7: GC'd .so NEEDED still bionic (libc, no libc.so.6, "
            "no libdl)");
    }
    // (d) APK end-to-end with the seam .so: self-verify passes,
    // V-S10 included and not skipped.
    {
      ApkFile apk;
      Diagnostics dp;
      Check(build_apk_with_so(seam_so, &apk, &dp),
            "l7: seam .so apk builds");
      Diagnostics dv;
      VerifyResult vr = verify_apk_bytes(apk.bytes, dv);
      bool vs10_ok = false;
      for (const auto& item : vr.items)
        if (item.id == "V-S10" && item.passed && !item.skipped)
          vs10_ok = true;
      Check(vr.ok && vs10_ok,
            "l7: seam .so apk self-verifies (V-S10 not skipped)");
    }
    // (e) Negative: an unresolvable strong undefined symbol fails
    // closed at link time (S4-L-7 (a)) instead of producing a bad
    // .so for verify-apk to catch.
    {
      std::vector<uint8_t> undef_obj = td_app_obj("td_");
      Diagnostics du;
      LinkOptions undef_opts;
      std::vector<uint8_t> bad =
          linkObjectsToSharedLibrary({undef_obj}, undef_opts, du);
      Check(bad.empty() && HasCode(du, "PKG-435") &&
                diag_has(du, "PKG-435", "undefined reference to 'td_'"),
            "l7: seam with unresolvable strong undef -> PKG-435");
    }
    // (f) Archive version binding: a tampered archive and a missing
    // archive both fail with PKG-433 (same binding as the .o).
    {
      std::vector<uint8_t> a_bytes;
      Check(ReadFileBytes((rt_dir / "libtd_rt_builtins.a").string(),
                          &a_bytes),
            "l7: read shipped builtins archive");
      if (!a_bytes.empty()) {
        a_bytes[100] ^= 0xFF;
        Check(WriteFileBytes((tmp / "l7-tampered.a").string(), a_bytes),
              "l7: write tampered archive");
        setenv("TIEDIRECT_RT_BUILTINS_A",
               (tmp / "l7-tampered.a").string().c_str(), 1);
        Diagnostics d;
        LinkOptions opts;
        Check(linkObjectsToSharedLibrary({app_obj}, opts, d).empty() &&
                  HasCode(d, "PKG-433"),
              "l7: tampered builtins archive -> PKG-433");
        unsetenv("TIEDIRECT_RT_BUILTINS_A");
      }
      fs::path only_o = tmp / "l7-only-o";
      fs::create_directories(only_o);
      std::vector<uint8_t> o_bytes;
      Check(ReadFileBytes((rt_dir / "td_runtime.o").string(), &o_bytes),
            "l7: read shipped runtime .o");
      Check(WriteFileBytes((only_o / "td_runtime.o").string(), o_bytes),
            "l7: copy runtime .o to archive-less dir");
      setenv("TIEDIRECT_RUNTIME_DIR", only_o.string().c_str(), 1);
      Diagnostics d2;
      LinkOptions opts2;
      Check(linkObjectsToSharedLibrary({app_obj}, opts2, d2).empty() &&
                HasCode(d2, "PKG-433"),
            "l7: missing builtins archive -> PKG-433");
      setenv("TIEDIRECT_RUNTIME_DIR", rt_dir.string().c_str(), 1);
    }
    // (g) No-runtime seam: an object with no td_* reference links
    // with no prebuilt files around (the "__none__" path, now
    // subprocess-free: no empty .c is compiled).
    {
      unsetenv("TIEDIRECT_RUNTIME_DIR");
      unsetenv("TIEDIRECT_RUNTIME_O");
      unsetenv("TIEDIRECT_RT_BUILTINS_A");
      ElfSection t;
      t.name = ".text.main";
      t.type = kShtProgbits;
      t.flags = kShfAlloc | kShfExecinstr;
      t.align = 4;
      // Two rets: the entry symbol is 8 bytes (func_sym), so the
      // section must be at least that long (the input parser rejects
      // out-of-bounds symbols with PKG-431).
      t.data = {0xC0, 0x03, 0x5F, 0xD6,  // ret
                0xC0, 0x03, 0x5F, 0xD6};  // ret
      std::vector<uint8_t> trivial =
          make_obj({t}, {func_sym("ANativeActivity_onCreate",
                                  ".text.main")});
      Diagnostics d;
      LinkOptions opts;
      std::vector<uint8_t> so =
          linkObjectsToSharedLibrary({trivial}, opts, d);
      Check(!so.empty() && !d.has_errors(),
            "l7: seam links without a runtime object");
      Check(elf_machine(so) == 183 &&
                elf_has_symbol(so, "ANativeActivity_onCreate"),
            "l7: no-runtime .so machine + root");
    }
    // (h) strip=true (the driver sets it for every APK build):
    // a .debug_line section must be dropped, not copied over the
    // ELF header. Regression: before the so_writer fix the stripped
    // .so started with debug bytes, readelf rejected it, and the
    // post-check reported PKG-432 on a real greeting build.
    // Note: (g) above leaves the runtime env unset; restore it here
    // (the object calls td_print, which only the runtime provides).
    {
      setenv("TIEDIRECT_RUNTIME_DIR", rt_dir.string().c_str(), 1);
      std::vector<uint8_t> dbg_obj = td_app_obj("td_print", true);
      Diagnostics d;
      LinkOptions opts;
      opts.strip = true;
      std::vector<uint8_t> so =
          linkObjectsToSharedLibrary({dbg_obj}, opts, d);
      Check(!so.empty() && !d.has_errors(),
            "l7: seam links with strip=true");
      Check(elf_machine(so) == 183 &&
                elf_has_symbol(so, "ANativeActivity_onCreate"),
            "l7: stripped .so machine + root");
      std::string stripped_path = (tmp / "l7-stripped.so").string();
      Check(!so.empty() && WriteFileBytes(stripped_path, so),
            "l7: write l7-stripped.so");
      Check(!so.empty() &&
                !readelf_has(stripped_path, "-S", ".debug_line"),
            "l7: stripped .so has no .debug_line");
      Check(!so.empty() && !readelf_has(stripped_path, "-S", ".symtab"),
            "l7: stripped .so has no .symtab");
    }
    restore_var("TIEDIRECT_RUNTIME_DIR", save_rt_dir);
    restore_var("TIEDIRECT_RUNTIME_O", save_rt_o);
    restore_var("TIEDIRECT_RT_BUILTINS_A", save_rt_a);
    restore_var("TIEDIRECT_RUNTIME_C", save_rt_c);
    restore_var("ANDROID_NDK_HOME", save_ndk_home);
    restore_var("TIECC_NDK", save_tiecc_ndk);
    restore_var("HOME", save_home);
  }

  // §32. L-8: V-L-1 / V-L-2 — host dual-link对照 (design §10.2, §2.2).
  // Tight对照: the SAME two .o inputs (gcc fixture app.o + td_runtime.o)
  // go through both linkers — NDK via link_objects (runtime .c + NDK
  // clang driver, the pre-L-7 production route) and self via the direct
  // LinkObjects + WriteSharedObject API — and the §2.2 equivalence list
  // E-1..E-14 is checked item by item with `readelf -a` views.
  // Differences are classified in the comments + the printed table:
  //   (a) equivalence-list-allowed differences (driver defaults vs the
  //       decided self-linker口径: libdl, note, VERNEED, 4KB vs 16KB,
  //       crtbegin fini/init, empty .data/.bss, .note.GNU-stack);
  //   (b) known pending deviations — HIDDEN symbols in .dynsym, WEAK
  //       promotion/dups, GOT slot counts, GC-dropped functions/FDEs —
  //       recorded in (c)/(d) only, NEVER asserted either way (the two
  //       rulings were pending when this test was written; see (c)/(d));
  //   (c) must-fix deviations: none is expected; any new difference
  //       outside (a)/(b) fails the对照 and must be triaged, not
  //       absorbed into the allowed sets below.
  // GC is OFF for the tight对照 (both linkers keep everything), so the
  // pending GC ruling cannot move any number here. §31 owns the seam
  // path; this section owns the对照 table.
  {
    using namespace self_linker;
    auto save_var = [](const char* name) {
      const char* v = getenv(name);
      return v == nullptr ? std::string("\x01") : std::string(v);
    };
    auto restore_var = [](const char* name, const std::string& saved) {
      if (saved == "\x01")
        unsetenv(name);
      else
        setenv(name, saved.c_str(), 1);
    };
    auto readelf_text = [&](const std::string& path,
                            const std::string& args) {
      std::string out_path = (tmp / "l32-readelf.txt").string();
      SystemOk("aarch64-linux-gnu-readelf " + args + " \"" + path +
               "\" > \"" + out_path + "\" 2>&1");
      std::vector<uint8_t> bytes;
      if (!ReadFileBytes(out_path, &bytes)) return std::string();
      return std::string(bytes.begin(), bytes.end());
    };
    auto readelf_has = [&](const std::string& path,
                           const std::string& args,
                           const std::string& needle) {
      return readelf_text(path, args).find(needle) != std::string::npos;
    };
    auto split_ws = [](const std::string& s) {
      std::vector<std::string> out;
      std::string cur;
      for (char c : s) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
          if (!cur.empty()) { out.push_back(cur); cur.clear(); }
        } else {
          cur.push_back(c);
        }
      }
      if (!cur.empty()) out.push_back(cur);
      return out;
    };
    auto split_lines = [](const std::string& s) {
      std::vector<std::string> out;
      std::string cur;
      for (char c : s) {
        if (c == '\n') { out.push_back(cur); cur.clear(); } else cur.push_back(c);
      }
      if (!cur.empty()) out.push_back(cur);
      return out;
    };
    auto sorted_unique = [](std::vector<std::string> v) {
      std::sort(v.begin(), v.end());
      v.erase(std::unique(v.begin(), v.end()), v.end());
      return v;
    };
    auto vec_subset = [](const std::vector<std::string>& a,
                         const std::vector<std::string>& b) {
      for (const auto& x : a)
        if (std::find(b.begin(), b.end(), x) == b.end()) return false;
      return true;
    };
    auto vec_minus = [](const std::vector<std::string>& a,
                        const std::vector<std::string>& b) {
      std::vector<std::string> out;
      for (const auto& x : a)
        if (std::find(b.begin(), b.end(), x) == b.end()) out.push_back(x);
      return out;
    };
    auto join_names = [](const std::vector<std::string>& v, size_t cap) {
      std::string out;
      size_t n = 0;
      for (const auto& x : v) {
        if (n >= cap) { out += ", ..."; break; }
        if (n != 0) out += ", ";
        out += x;
        ++n;
      }
      if (v.empty()) out = "(none)";
      return out;
    };
    struct VlPhdr { std::string type; std::string flags; std::string align; };
    struct VlSection { std::string name; std::string type; uint64_t size = 0; };
    struct VlDynSym {
      std::string name; std::string base; int bind = 0;
      std::string vis; std::string ndx;
    };
    struct VlReloc { std::string type; std::string name; };
    struct VlObs {
      std::vector<VlPhdr> phdrs;
      std::vector<std::vector<std::string>> segmap;  // by segment number
      std::vector<VlSection> sections;
      std::vector<std::pair<std::string, std::string>> dyn;  // (tag, rest)
      std::vector<std::string> needed;
      std::vector<VlDynSym> dynsym;
      std::vector<VlReloc> rela;
      size_t fdes = 0;
    };
    auto parse_phdrs = [&](const std::string& text) {
      // `readelf -l -W` prints one line per header: Type Offset
      // VirtAddr PhysAddr FileSiz MemSiz Flg Align (the NULL header has
      // no flags token, so 7 tokens, not 8).
      std::vector<VlPhdr> out;
      static const std::vector<std::string> kTypes = {
          "PHDR", "LOAD", "DYNAMIC", "GNU_RELRO", "GNU_EH_FRAME",
          "GNU_STACK", "NOTE", "NULL", "INTERP", "TLS"};
      for (const std::string& line : split_lines(text)) {
        if (line.find("Section to Segment mapping:") != std::string::npos)
          break;
        std::vector<std::string> t = split_ws(line);
        if (t.size() < 7) continue;
        bool is_type = false;
        for (const auto& k : kTypes)
          if (t[0] == k) { is_type = true; break; }
        if (!is_type) continue;
        VlPhdr p;
        p.type = t[0];
        p.align = t.back();
        std::string fl;
        for (size_t i = 6; i + 1 < t.size(); ++i) {
          if (!fl.empty()) fl += " ";
          fl += t[i];
        }
        p.flags = fl;
        out.push_back(p);
      }
      return out;
    };
    auto parse_seg_map = [&](const std::string& text) {
      std::vector<std::vector<std::string>> out;
      bool in_map = false;
      for (const std::string& line : split_lines(text)) {
        if (line.find("Section to Segment mapping:") != std::string::npos) {
          in_map = true;
          continue;
        }
        if (!in_map) continue;
        std::vector<std::string> t = split_ws(line);
        if (t.empty()) continue;
        if (t[0] == "Segment") continue;  // "Segment Sections..." header
        if (t[0].size() != 2 || t[0][0] < '0' || t[0][0] > '9' ||
            t[0][1] < '0' || t[0][1] > '9')
          break;
        size_t seg = static_cast<size_t>(std::stoi(t[0]));
        if (out.size() <= seg) out.resize(seg + 1);
        out[seg].assign(t.begin() + 1, t.end());
      }
      return out;
    };
    auto parse_dyn = [&](const std::string& text) {
      std::vector<std::pair<std::string, std::string>> out;
      for (const std::string& line : split_lines(text)) {
        size_t a = line.find('(');
        size_t b = line.find(')', a);
        if (a == std::string::npos || b == std::string::npos) continue;
        std::string tag = line.substr(a + 1, b - a - 1);
        std::string rest = line.substr(b + 1);
        size_t s = rest.find_first_not_of(" \t");
        if (s != std::string::npos) rest = rest.substr(s);
        out.push_back({tag, rest});
      }
      return out;
    };
    auto parse_dynsym = [&](const std::string& text) {
      std::vector<VlDynSym> out;
      for (const std::string& line : split_lines(text)) {
        std::vector<std::string> t = split_ws(line);
        if (t.size() < 8) continue;
        if (t[0].empty() || t[0].back() != ':') continue;
        bool num = true;
        for (size_t i = 0; i + 1 < t[0].size(); ++i)
          if (t[0][i] < '0' || t[0][i] > '9') num = false;
        if (!num) continue;
        VlDynSym e;
        e.bind = (t[4] == "GLOBAL") ? 1 : (t[4] == "WEAK") ? 2 : 0;
        e.vis = t[5];
        e.ndx = t[6];
        e.name = t[7];
        size_t at = e.name.find('@');
        e.base = (at == std::string::npos) ? e.name : e.name.substr(0, at);
        out.push_back(e);
      }
      return out;
    };
    auto parse_rela = [&](const std::string& text) {
      std::vector<VlReloc> out;
      for (const std::string& line : split_lines(text)) {
        if (line.find("R_AARCH64_") == std::string::npos) continue;
        std::vector<std::string> t = split_ws(line);
        if (t.size() < 3) continue;
        VlReloc r;
        r.type = t[2];
        r.name = t.size() > 4 ? t[4] : "";
        size_t at = r.name.find('@');
        if (at != std::string::npos) r.name = r.name.substr(0, at);
        out.push_back(r);
      }
      return out;
    };
    auto parse_sections = [&](const std::string& text) {
      std::vector<VlSection> out;
      for (const std::string& line : split_lines(text)) {
        size_t b = line.find('[');
        size_t e = line.find(']', b);
        if (b == std::string::npos || e == std::string::npos) continue;
        std::vector<std::string> t = split_ws(line.substr(e + 1));
        if (t.size() < 5) continue;
        if (t[0].empty() || t[0][0] != '.') continue;
        VlSection s;
        s.name = t[0];
        s.type = t[1];
        s.size = std::stoull(t[4], nullptr, 16);
        out.push_back(s);
      }
      return out;
    };
    auto fde_count = [&](const std::string& path) {
      std::string txt = readelf_text(path, "--debug-dump=frames-interp");
      size_t n = 0, pos = 0;
      const std::string needle = "FDE cie=";
      while ((pos = txt.find(needle, pos)) != std::string::npos) {
        ++n;
        pos += needle.size();
      }
      return n;
    };
    auto diag_has = [](const Diagnostics& d, const std::string& code,
                       const std::string& fragment) {
      for (const auto& item : d.items())
        if (item.code == code &&
            item.message.find(fragment) != std::string::npos)
          return true;
      return false;
    };

    // (a) Setup: env save, NDK discovery, inputs, system symbol list.
    std::string save_rt_dir = save_var("TIEDIRECT_RUNTIME_DIR");
    std::string save_rt_o = save_var("TIEDIRECT_RUNTIME_O");
    std::string save_rt_a = save_var("TIEDIRECT_RT_BUILTINS_A");
    std::string save_rt_c = save_var("TIEDIRECT_RUNTIME_C");
    fs::path repo = fixtures.parent_path().parent_path().parent_path();
    fs::path rt_dir = repo / "src/runtime";
    std::string ndk = FindAndroidNdk();
    bool have_ndk = !ndk.empty();
    Check(have_ndk, "vl1: NDK r27c found for dual-link对照");
    std::string clang, llvm_strip;
    if (have_ndk) {
      fs::path bin =
          fs::path(ndk) / "toolchains/llvm/prebuilt/linux-x86_64/bin";
      clang = (bin / "aarch64-linux-android26-clang").string();
      llvm_strip = (bin / "llvm-strip").string();
      Check(fs::exists(clang) && fs::exists(llvm_strip),
            "vl1: NDK clang26 + llvm-strip present");
    }
    std::string rt_c = (fixtures / "td_runtime.c").string();
    std::string rt_o_path = (tmp / "l32-rt.o").string();
    Check(CompileFixture(rt_c, rt_o_path),
          "vl1: compile fixture runtime .o");
    std::vector<uint8_t> rt_obj;
    Check(ReadFileBytes(rt_o_path, &rt_obj),
          "vl1: read fixture runtime .o");
    Check(!app_obj.empty() && elf_machine(app_obj) == 183,
          "vl1: app.o available (AArch64, §8-10)");
    SystemSymbolList sys_list;
    {
      Diagnostics dsys;
      Check(LoadSystemSymbolList(&sys_list, dsys) && !dsys.has_errors(),
            "vl1: load system symbol list");
    }
    auto in_sys_list = [&](const std::string& name) {
      return sys_list.provider.Lookup(name) != nullptr;
    };

    // The shared equivalence checker: parses every readelf view of one
    // .so and asserts §2.2 E-1..E-14 against that linker's decided
    // 口径. Returns how many E-items it asserted (V-L-2 coverage: 14).
    // kind-specific expectations are the decided ones (E-4/E-5/E-9/
    // E-10/E-11); everything else is asserted identically for both
    // products — that is the "new check" V-L-2 runs over the old NDK
    // product. FDE counts are recorded, not asserted equal (same inputs
    // should give the same FDEs, but the count is a derived number, not
    // a口径 item; the table prints both).
    enum class VlKind { kNdk, kSelf };
    auto check_equiv = [&](const std::string& path,
                           const std::vector<uint8_t>& bytes, VlKind kind,
                           VlObs* obs) {
      const std::string tag = kind == VlKind::kNdk ? "ndk" : "self";
      int checked = 0;
      std::string h_txt = readelf_text(path, "-h");
      std::string l_txt = readelf_text(path, "-l -W");
      std::string d_txt = readelf_text(path, "-d -W");
      std::string s_txt = readelf_text(path, "-S -W");
      std::string y_txt = readelf_text(path, "--dyn-syms -W");
      std::string r_txt = readelf_text(path, "-r -W");
      obs->phdrs = parse_phdrs(l_txt);
      obs->segmap = parse_seg_map(l_txt);
      obs->sections = parse_sections(s_txt);
      obs->dyn = parse_dyn(d_txt);
      obs->needed = elf_needed_libraries(bytes);
      obs->dynsym = parse_dynsym(y_txt);
      obs->rela = parse_rela(r_txt);
      obs->fdes = fde_count(path);
      auto sec_size = [&](const std::string& n) -> uint64_t {
        for (const auto& s : obs->sections)
          if (s.name == n) return s.size;
        return 0;
      };
      auto has_sec = [&](const std::string& n) {
        for (const auto& s : obs->sections)
          if (s.name == n) return true;
        return false;
      };
      auto dyn_has = [&](const std::string& t) {
        for (const auto& kv : obs->dyn)
          if (kv.first == t) return true;
        return false;
      };
      auto seg_secs = [&](size_t seg) {
        if (seg < obs->segmap.size()) return obs->segmap[seg];
        return std::vector<std::string>{};
      };
      // E-1: file type.
      {
        ++checked;
        Check(elf_machine(bytes) == 183 &&
                  h_txt.find("DYN (Shared object file)") !=
                      std::string::npos &&
                  h_txt.find("Machine:") != std::string::npos &&
                  h_txt.find("AArch64") != std::string::npos &&
                  h_txt.find("Entry point address:               0x0") !=
                      std::string::npos,
              "vl1: E-1 " + tag + " ET_DYN/AArch64/entry 0");
      }
      // E-2: program headers (fixture: 9, not the design baseline's 10 —
      // the baseline bridge2-demo has non-empty .data/.bss, i.e. a 4th
      // LOAD with content; the fixture's .data/.bss are empty).
      {
        ++checked;
        int loads = 0, nulls = 0;
        bool has_phdr = false, has_dyn = false, has_relro = false,
             has_eh = false, has_stack = false, has_note = false;
        for (const auto& p : obs->phdrs) {
          if (p.type == "LOAD") ++loads;
          if (p.type == "NULL") ++nulls;
          if (p.type == "PHDR") has_phdr = true;
          if (p.type == "DYNAMIC") has_dyn = true;
          if (p.type == "GNU_RELRO") has_relro = true;
          if (p.type == "GNU_EH_FRAME") has_eh = true;
          if (p.type == "GNU_STACK") has_stack = true;
          if (p.type == "NOTE") has_note = true;
        }
        Check(obs->phdrs.size() == 9 && loads == 3 && has_phdr && has_dyn &&
                  has_relro && has_eh && has_stack,
              "vl1: E-2 " + tag +
                  " 9 phdrs, 3 LOAD + PHDR/DYNAMIC/RELRO/EH_FRAME/STACK");
        if (kind == VlKind::kNdk)
          Check(has_note && nulls == 0,
                "vl1: E-2 ndk has NOTE, no PT_NULL");
        else
          Check(!has_note && nulls == 1,
                "vl1: E-2 self no NOTE, 4th LOAD is PT_NULL (empty "
                ".data/.bss)");
      }
      // E-3: section-to-segment grouping (common sections; extras are
      // cross-checked after both runs).
      {
        ++checked;
        Check(vec_subset(std::vector<std::string>{".text", ".plt"},
                         seg_secs(2)),
              "vl1: E-3 " + tag + " LOAD R E holds .text + .plt");
        Check(vec_subset(std::vector<std::string>{".dynamic", ".got.plt",
                                                  ".relro_padding"},
                         seg_secs(3)),
              "vl1: E-3 " + tag +
                  " LOAD RW holds .dynamic + .got.plt + .relro_padding");
        Check(vec_subset(std::vector<std::string>{
                             ".dynsym", ".gnu.hash", ".dynstr", ".rodata",
                             ".eh_frame_hdr", ".eh_frame"},
                         seg_secs(1)),
              "vl1: E-3 " + tag +
                  " LOAD R holds dynsym/hash/dynstr/rodata/eh_frame(_hdr)");
      }
      // E-4: dynamic segment tag kinds.
      {
        ++checked;
        Check(!dyn_has("SONAME"), "vl1: E-4 " + tag + " no SONAME");
        bool bind_now = false, now = false;
        for (const auto& kv : obs->dyn) {
          if (kv.first == "FLAGS" &&
              kv.second.find("BIND_NOW") != std::string::npos)
            bind_now = true;
          if (kv.first == "FLAGS_1" &&
              kv.second.find("NOW") != std::string::npos)
            now = true;
        }
        Check(bind_now && now,
              "vl1: E-4 " + tag + " BIND_NOW + FLAGS_1 NOW");
        Check(dyn_has("SYMTAB") && dyn_has("SYMENT") && dyn_has("STRTAB") &&
                  dyn_has("STRSZ") && dyn_has("GNU_HASH"),
              "vl1: E-4 " + tag + " SYMTAB/SYMENT/STRTAB/STRSZ/GNU_HASH");
        Check(dyn_has("JMPREL") && dyn_has("PLTRELSZ") &&
                  dyn_has("PLTGOT") && dyn_has("PLTREL"),
              "vl1: E-4 " + tag + " JMPREL/PLTRELSZ/PLTGOT/PLTREL");
        if (kind == VlKind::kNdk) {
          Check(dyn_has("VERSYM") && dyn_has("VERNEED") &&
                    dyn_has("VERNEEDNUM"),
                "vl1: E-4 ndk has VERSYM/VERNEED/VERNEEDNUM (lld)");
          Check(dyn_has("RELA") && dyn_has("RELASZ") &&
                    dyn_has("RELAENT") && dyn_has("RELACOUNT"),
                "vl1: E-4 ndk has RELA* (3 RELATIVE from crtbegin)");
          Check(dyn_has("FINI_ARRAY") && dyn_has("FINI_ARRAYSZ"),
                "vl1: E-4 ndk has FINI_ARRAY* (crtbegin)");
          Check(!dyn_has("INIT_ARRAY"),
                "vl1: E-4 ndk no INIT_ARRAY (fixture pulls no "
                "compiler-rt init)");
        } else {
          Check(!dyn_has("VERSYM") && !dyn_has("VERNEED") &&
                    !dyn_has("VERNEEDNUM"),
                "vl1: E-4 self no VERSYM/VERNEED (S4-L-9 omission, T2 "
                "pending)");
          Check(dyn_has("RELA") && dyn_has("RELASZ") &&
                    dyn_has("RELAENT") && dyn_has("RELACOUNT"),
                "vl1: E-4 self has RELA* (the __dso_handle RELATIVE, "
                "D-INT-127)");
          Check(!dyn_has("FINI_ARRAY") && !dyn_has("INIT_ARRAY"),
                "vl1: E-4 self no FINI*/INIT* (no crtbegin/"
                "compiler-rt, T1 pending)");
        }
      }
      // E-5: DT_NEEDED.
      {
        ++checked;
        if (kind == VlKind::kNdk)
          Check(obs->needed == std::vector<std::string>{"liblog.so",
                                                        "libandroid.so",
                                                        "libdl.so",
                                                        "libc.so"},
                "vl1: E-5 ndk NEEDED is [log, android, dl, libc] "
                "(driver defaults)");
        else
          Check(obs->needed == std::vector<std::string>{"libc.so"},
                "vl1: E-5 self NEEDED is [libc] only (reference-driven, "
                "§5.4)");
      }
      // E-6: relocation type set (counts are NOT asserted equal: the
      // NDK side carries crtbegin's 3 RELATIVE + 3 extra JUMP_SLOTs).
      {
        ++checked;
        std::vector<std::string> types;
        for (const auto& r : obs->rela) types.push_back(r.type);
        std::vector<std::string> uniq = sorted_unique(types);
        Check(vec_subset(uniq, std::vector<std::string>{
                                   "R_AARCH64_RELATIVE",
                                   "R_AARCH64_JUMP_SLOT",
                                   "R_AARCH64_ABS64", "R_AARCH64_GLOB_DAT"}),
              "vl1: E-6 " + tag +
                  " reloc types within {RELATIVE, JUMP_SLOT, ABS64, "
                  "GLOB_DAT}");
        std::vector<std::string> js;
        for (const auto& r : obs->rela)
          if (r.type == "R_AARCH64_JUMP_SLOT") js.push_back(r.name);
        if (kind == VlKind::kNdk)
          Check(sorted_unique(js) ==
                    sorted_unique(std::vector<std::string>{
                        "__cxa_finalize", "__cxa_atexit",
                        "__register_atfork", "td_print", "strlen"}),
                "vl1: E-6 ndk JUMP_SLOT set (strlen + td_print + 3 "
                "crtbegin imports)");
        else
          Check(sorted_unique(js) ==
                    sorted_unique(
                        std::vector<std::string>{"strlen", "td_print"}),
                "vl1: E-6 self JUMP_SLOT set is {strlen, td_print} "
                "(defined preemptible target gets a PLT stub, like lld)");
      }
      // E-7: undefined symbols (base names; version suffix stripped).
      {
        ++checked;
        std::vector<std::string> und, weak_und;
        for (const auto& s : obs->dynsym) {
          if (s.ndx != "UND") continue;
          und.push_back(s.base);
          if (s.bind == 2) weak_und.push_back(s.base);
        }
        if (kind == VlKind::kNdk)
          Check(sorted_unique(und) ==
                    sorted_unique(std::vector<std::string>{
                        "__cxa_finalize", "__cxa_atexit",
                        "__register_atfork", "strlen"}),
                "vl1: E-7 ndk UND set (strlen + 3 crtbegin imports)");
        else
          Check(und == std::vector<std::string>{"strlen"},
                "vl1: E-7 self UND set is {strlen} (no crtbegin)");
        bool all_resolvable = true;
        for (const auto& u : und)
          if (!in_sys_list(u)) all_resolvable = false;
        Check(all_resolvable,
              "vl1: E-7 " + tag + " every UND resolves via the system "
                                  "symbol list");
        Check(weak_und.empty(),
              "vl1: E-7 " + tag + " no weak UNDs in the fixture .so");
      }
      // E-8: exported (defined) symbols — identical inputs, GC off, so
      // the sets must be exactly equal here.
      {
        ++checked;
        std::vector<std::string> def;
        for (const auto& s : obs->dynsym)
          if (s.ndx != "UND") def.push_back(s.base);
        Check(sorted_unique(def) ==
                  sorted_unique(std::vector<std::string>{
                      "ANativeActivity_onCreate", "td_print"}),
              "vl1: E-8 " + tag +
                  " DEF set is {ANativeActivity_onCreate, td_print}");
      }
      // E-9: .note.android.ident (S4-L-9: self omits it first round).
      {
        ++checked;
        if (kind == VlKind::kNdk) {
          // `readelf -n` prints the note payload as hex bytes, so
          // "r27c" appears as "72 32 37 63", not as ASCII.
          std::string n_txt = readelf_text(path, "-n");
          Check(has_sec(".note.android.ident") &&
                    n_txt.find("NT_VERSION") != std::string::npos &&
                    n_txt.find("72 32 37 63") != std::string::npos,
                "vl1: E-9 ndk has .note.android.ident (NT_VERSION, r27c)");
        } else
          Check(!has_sec(".note.android.ident"),
                "vl1: E-9 self has no .note.android.ident (S4-L-9 "
                "omission, T2 pending)");
      }
      // E-10: LOAD segment alignment (decided: NDK default 4KB, self
      // first round 16KB, L-0 ⑤ / T3 pending for the 16KB choice).
      {
        ++checked;
        bool ok = true;
        const std::string want =
            kind == VlKind::kNdk ? "0x1000" : "0x4000";
        for (const auto& p : obs->phdrs)
          if (p.type == "LOAD" && p.align != want) ok = false;
        Check(ok, "vl1: E-10 " + tag + " all LOADs align " + want);
      }
      // E-11: .init_array / .fini_array.
      {
        ++checked;
        if (kind == VlKind::kNdk) {
          Check(has_sec(".fini_array") && sec_size(".fini_array") == 16,
                "vl1: E-11 ndk .fini_array is 16 bytes (2 entries, "
                "crtbegin)");
          Check(!has_sec(".init_array"),
                "vl1: E-11 ndk no .init_array (fixture pulls no "
                "compiler-rt init; the design baseline's 2 init entries "
                "come from aarch64.c.o)");
        } else {
          Check(!has_sec(".fini_array") && !has_sec(".init_array"),
                "vl1: E-11 self has no init/fini arrays (no crtbegin/"
                "compiler-rt, T1 pending)");
        }
      }
      // E-12: .eh_frame / .eh_frame_hdr + GNU_EH_FRAME.
      {
        ++checked;
        bool has_eh_phdr = false;
        for (const auto& p : obs->phdrs)
          if (p.type == "GNU_EH_FRAME") has_eh_phdr = true;
        Check(has_sec(".eh_frame") && has_sec(".eh_frame_hdr") &&
                  has_eh_phdr && obs->fdes > 0,
              "vl1: E-12 " + tag +
                  " .eh_frame + .eh_frame_hdr + GNU_EH_FRAME, FDEs > 0");
      }
      // E-13: .comment merged from the inputs.
      {
        ++checked;
        Check(has_sec(".comment") &&
                  readelf_text(path, "-p .comment").find("GCC") !=
                      std::string::npos,
              "vl1: E-13 " + tag + " .comment present (GCC marker merged)");
      }
      // E-14: .symtab follows the strip flag (strip=false here, so it
      // must be present; the strip=true half is checked in (f), and the
      // .debug_* half is covered by §27 + §31(h)).
      {
        ++checked;
        Check(has_sec(".symtab"),
              "vl1: E-14 " + tag + " .symtab present (strip=false)");
      }
      return checked;
    };

    // (b) Tight对照 builds: NDK driver vs self-linker, same .o inputs.
    std::vector<uint8_t> ndk_so;
    if (have_ndk && !app_obj.empty() && !rt_obj.empty()) {
      LinkerConfig cfg;
      cfg.runtime_c_path = rt_c;
      cfg.cc = clang;
      cfg.strip_cmd = llvm_strip;
      LinkOptions opts;
      Diagnostics d;
      ndk_so = link_objects({app_obj}, cfg, opts, d);
      Check(!ndk_so.empty() && !d.has_errors(),
            "vl1: NDK links fixture inputs");
      if (!ndk_so.empty())
        Check(WriteFileBytes((tmp / "l32-ndk.so").string(), ndk_so),
              "vl1: write l32-ndk.so");
    }
    std::vector<uint8_t> self_so;
    {
      LinkInput in;
      in.objects = {app_obj, rt_obj};
      in.sys_syms = sys_list.provider;
      LinkResult lr;
      Diagnostics dl;
      bool ok = !app_obj.empty() && !rt_obj.empty() &&
                LinkObjects(in, &lr, &dl) && !dl.has_errors();
      Check(ok, "vl1: self-link resolves fixture inputs");
      SoWriterOptions so_opts;
      WrittenSo wso;
      Diagnostics dw;
      ok = ok && WriteSharedObject(lr, so_opts, &wso, &dw) &&
           !dw.has_errors();
      Check(ok, "vl1: self-link writes fixture .so");
      if (ok) {
        self_so = wso.bytes;
        Check(WriteFileBytes((tmp / "l32-self.so").string(), self_so),
              "vl1: write l32-self.so");
      }
    }
    // Run the checklist over both products.
    VlObs obs_ndk, obs_self;
    int checked_ndk = 0, checked_self = 0;
    if (!ndk_so.empty())
      checked_ndk =
          check_equiv((tmp / "l32-ndk.so").string(), ndk_so, VlKind::kNdk,
                      &obs_ndk);
    else
      Check(false, "vl1: NDK .so missing, E-1..E-14 skipped for ndk");
    if (!self_so.empty())
      checked_self = check_equiv((tmp / "l32-self.so").string(), self_so,
                                 VlKind::kSelf, &obs_self);
    else
      Check(false, "vl1: self .so missing, E-1..E-14 skipped for self");
    // Cross-product differences (the (a) list): every extra section /
    // tag / reloc on either side must be inside the allowed sets.
    if (!ndk_so.empty() && !self_so.empty()) {
      auto ndk_secs = [&]() {
        std::vector<std::string> v;
        for (const auto& s : obs_ndk.sections) v.push_back(s.name);
        return v;
      };
      auto self_secs = [&]() {
        std::vector<std::string> v;
        for (const auto& s : obs_self.sections) v.push_back(s.name);
        return v;
      };
      Check(vec_subset(vec_minus(ndk_secs(), self_secs()),
                       std::vector<std::string>{
                           ".note.android.ident", ".gnu.version",
                           ".gnu.version_r", ".rela.dyn", ".fini_array",
                           ".data.rel.ro", ".data", ".bss"}),
            "vl1: ndk-only sections are the allowed set (note/version/"
            "rela.dyn/fini/data.rel.ro/empty .data/.bss)");
      Check(vec_subset(vec_minus(self_secs(), ndk_secs()),
                       std::vector<std::string>{".note.GNU-stack"}),
            "vl1: self-only sections are the allowed set "
            "(.note.GNU-stack carried through, lld drops it)");
      auto ndk_tags = [&]() {
        std::vector<std::string> v;
        for (const auto& kv : obs_ndk.dyn) v.push_back(kv.first);
        return v;
      };
      auto self_tags = [&]() {
        std::vector<std::string> v;
        for (const auto& kv : obs_self.dyn) v.push_back(kv.first);
        return v;
      };
      Check(vec_subset(vec_minus(ndk_tags(), self_tags()),
                       std::vector<std::string>{
                           "VERSYM", "VERNEED", "VERNEEDNUM", "RELA",
                           "RELASZ", "RELAENT", "RELACOUNT", "FINI_ARRAY",
                           "FINI_ARRAYSZ"}),
            "vl1: ndk-only dynamic tags are the allowed set (version/"
            "RELA*/FINI*)");
      Check(vec_minus(self_tags(), ndk_tags()).empty(),
            "vl1: self has no dynamic tag kinds beyond the NDK set");
      // Segment-group extras: LOAD R / LOAD RW differences are exactly
      // the note/version/rela.dyn and fini/data.rel.ro sections.
      auto seg1_ndk = obs_ndk.segmap.size() > 1 ? obs_ndk.segmap[1]
                                                : std::vector<std::string>{};
      auto seg1_self = obs_self.segmap.size() > 1 ? obs_self.segmap[1]
                                                  : std::vector<std::string>{};
      Check(vec_subset(vec_minus(seg1_ndk, seg1_self),
                       std::vector<std::string>{".note.android.ident",
                                                ".gnu.version",
                                                ".gnu.version_r",
                                                ".rela.dyn"}),
            "vl1: LOAD R extras (ndk) are note/version/rela.dyn only");
      Check(vec_minus(seg1_self, seg1_ndk).empty(),
            "vl1: LOAD R extras (self): none");
      auto seg3_ndk = obs_ndk.segmap.size() > 3 ? obs_ndk.segmap[3]
                                                : std::vector<std::string>{};
      auto seg3_self = obs_self.segmap.size() > 3 ? obs_self.segmap[3]
                                                  : std::vector<std::string>{};
      Check(vec_subset(vec_minus(seg3_ndk, seg3_self),
                       std::vector<std::string>{
                           ".data.rel.ro", ".fini_array", ".data", ".bss"}),
            "vl1: LOAD RW extras (ndk) are data.rel.ro/fini/data/bss "
            "only");
      Check(vec_minus(seg3_self, seg3_ndk).empty(),
            "vl1: LOAD RW extras (self): none");
      auto seg2_ndk = obs_ndk.segmap.size() > 2 ? obs_ndk.segmap[2]
                                                : std::vector<std::string>{};
      auto seg2_self = obs_self.segmap.size() > 2 ? obs_self.segmap[2]
                                                  : std::vector<std::string>{};
      Check(sorted_unique(seg2_ndk) == sorted_unique(seg2_self),
            "vl1: LOAD R E section sets are identical");
      // The对照 table (values, not verdicts — the Checks above are the
      // verdicts). Classifications: (a) the allowed sets just checked;
      // (b) HIDDEN/WEAK/GOT/GC are recorded in (c)/(d), not here;
      // (c) must-fix: none observed if every Check above passed.
      auto rela_count = [&](const VlObs& o, const std::string& t) {
        size_t n = 0;
        for (const auto& r : o.rela)
          if (r.type == t) ++n;
        return n;
      };
      printf("  vl1: table ndk/self: size %zu/%zu, phdrs %zu/%zu, LOAD "
             "align %s/%s, NEEDED %zu/%zu, dynsym %zu/%zu (def %zu/%zu, "
             "und %zu/%zu), rela %zu/%zu (RELATIVE %zu/%zu, JUMP_SLOT "
             "%zu/%zu, ABS64 %zu/%zu, GLOB_DAT %zu/%zu), FDE %zu/%zu, "
             "note %d/%d, .symtab %d/%d\n",
             ndk_so.size(), self_so.size(), obs_ndk.phdrs.size(),
             obs_self.phdrs.size(),
             obs_ndk.phdrs.size() > 1 ? obs_ndk.phdrs[1].align.c_str()
                                      : "?",
             obs_self.phdrs.size() > 1 ? obs_self.phdrs[1].align.c_str()
                                       : "?",
             obs_ndk.needed.size(), obs_self.needed.size(),
             obs_ndk.dynsym.size(), obs_self.dynsym.size(),
             [&]() {
               size_t n = 0;
               for (const auto& s : obs_ndk.dynsym)
                 if (s.ndx != "UND") ++n;
               return n;
             }(),
             [&]() {
               size_t n = 0;
               for (const auto& s : obs_self.dynsym)
                 if (s.ndx != "UND") ++n;
               return n;
             }(),
             [&]() {
               size_t n = 0;
               for (const auto& s : obs_ndk.dynsym)
                 if (s.ndx == "UND") ++n;
               return n;
             }(),
             [&]() {
               size_t n = 0;
               for (const auto& s : obs_self.dynsym)
                 if (s.ndx == "UND") ++n;
               return n;
             }(),
             obs_ndk.rela.size(), obs_self.rela.size(),
             rela_count(obs_ndk, "R_AARCH64_RELATIVE"),
             rela_count(obs_self, "R_AARCH64_RELATIVE"),
             rela_count(obs_ndk, "R_AARCH64_JUMP_SLOT"),
             rela_count(obs_self, "R_AARCH64_JUMP_SLOT"),
             rela_count(obs_ndk, "R_AARCH64_ABS64"),
             rela_count(obs_self, "R_AARCH64_ABS64"),
             rela_count(obs_ndk, "R_AARCH64_GLOB_DAT"),
             rela_count(obs_self, "R_AARCH64_GLOB_DAT"), obs_ndk.fdes,
             obs_self.fdes,
             [&]() {
               for (const auto& s : obs_ndk.sections)
                 if (s.name == ".note.android.ident") return 1;
               return 0;
             }(),
             [&]() {
               for (const auto& s : obs_self.sections)
                 if (s.name == ".note.android.ident") return 1;
               return 0;
             }(),
             [&]() {
               for (const auto& s : obs_ndk.sections)
                 if (s.name == ".symtab") return 1;
               return 0;
             }(),
             [&]() {
               for (const auto& s : obs_self.sections)
                 if (s.name == ".symtab") return 1;
               return 0;
             }());
    }
    // (c) Seam-level对照: the production paths (TIEDIRECT_RUNTIME_C
    // NDK escape hatch vs TIEDIRECT_RUNTIME_DIR prebuilt .o) over the
    // §31-shaped app object (entry + the 30 __td_* data symbols the
    // shipped runtime needs). Structural items only — the runtimes
    // differ (fixture .c vs shipped .o), so export/reloc sets are
    // compared as subset relations, never as equalities. The (b)
    // recordings live here: HIDDEN names in .dynsym, WEAK UND dups,
    // GOT sizes — printed, never asserted on the self side (the two
    // rulings were pending when this test was written).
    auto make_obj = [](std::vector<ElfSection> secs,
                       std::vector<ElfSymbol> syms) {
      return write_elf_object(secs, syms);
    };
    auto func_sym = [](const std::string& name, const std::string& sec,
                       uint8_t bind = kStbGlobal) {
      return ElfSymbol{name, bind, kSttFunc, sec, 0, 8};
    };
    auto obj_sym = [](const std::string& name, const std::string& sec,
                      uint64_t off = 0, uint8_t bind = kStbGlobal) {
      return ElfSymbol{name, bind, kSttObject, sec, off, 8};
    };
    auto td_app_obj = [&](const std::string& callee) {
      ElfSection text_main;
      text_main.name = ".text.main";
      text_main.type = kShtProgbits;
      text_main.flags = kShfAlloc | kShfExecinstr;
      text_main.align = 4;
      text_main.data = {0x00, 0x00, 0x00, 0x94,  // BL callee
                        0xC0, 0x03, 0x5F, 0xD6};  // ret
      text_main.relocs = {{0, kRelocCall26, callee, "", 0}};
      ElfSection data_td;
      data_td.name = ".data.td";
      data_td.type = kShtProgbits;
      data_td.flags = kShfAlloc | kShfWrite;
      data_td.align = 8;
      data_td.data = std::vector<uint8_t>(30 * 8, 0);
      std::vector<std::string> td_names;
      for (int i = 0; i < 13; ++i)
        td_names.push_back("__td_jni_class_" + std::to_string(i));
      for (int i = 0; i < 13; ++i)
        td_names.push_back("__td_jni_method_" + std::to_string(i));
      td_names.push_back("__td_js_method_count");
      td_names.push_back("__td_js_methods");
      td_names.push_back("__td_string_table");
      td_names.push_back("__td_string_table_count");
      std::vector<ElfSymbol> syms;
      syms.push_back(func_sym("ANativeActivity_onCreate", ".text.main"));
      syms.push_back(
          ElfSymbol{callee, kStbGlobal, kSttNotype, "", 0, 0});
      for (size_t i = 0; i < td_names.size(); ++i)
        syms.push_back(obj_sym(td_names[i], ".data.td", i * 8));
      return make_obj({text_main, data_td}, syms);
    };
    std::vector<uint8_t> td_app = td_app_obj("td_print");
    std::vector<uint8_t> ndk_seam, self_seam;
    if (have_ndk) {
      setenv("TIEDIRECT_RUNTIME_C", rt_c.c_str(), 1);
      unsetenv("TIEDIRECT_RUNTIME_DIR");
      unsetenv("TIEDIRECT_RUNTIME_O");
      unsetenv("TIEDIRECT_RT_BUILTINS_A");
      Diagnostics d;
      LinkOptions opts;
      ndk_seam = linkObjectsToSharedLibrary({td_app}, opts, d);
      Check(!ndk_seam.empty() && !d.has_errors(),
            "vl1: (c) NDK seam links §31-shaped app object");
      unsetenv("TIEDIRECT_RUNTIME_C");
      if (!ndk_seam.empty())
        Check(WriteFileBytes((tmp / "l32-ndk-seam.so").string(), ndk_seam),
              "vl1: (c) write l32-ndk-seam.so");
    }
    {
      setenv("TIEDIRECT_RUNTIME_DIR", rt_dir.string().c_str(), 1);
      unsetenv("TIEDIRECT_RUNTIME_C");
      unsetenv("TIEDIRECT_RUNTIME_O");
      unsetenv("TIEDIRECT_RT_BUILTINS_A");
      Diagnostics d;
      LinkOptions opts;
      self_seam = linkObjectsToSharedLibrary({td_app}, opts, d);
      Check(!self_seam.empty() && !d.has_errors(),
            "vl1: (c) self seam links §31-shaped app object");
      if (!self_seam.empty())
        Check(WriteFileBytes((tmp / "l32-self-seam.so").string(), self_seam),
              "vl1: (c) write l32-self-seam.so");
    }
    if (!ndk_seam.empty() && !self_seam.empty()) {
      Check(elf_machine(ndk_seam) == 183 &&
                elf_has_symbol(ndk_seam, "ANativeActivity_onCreate") &&
                elf_machine(self_seam) == 183 &&
                elf_has_symbol(self_seam, "ANativeActivity_onCreate"),
            "vl1: (c) seam .so machine + root (both linkers)");
      Check(elf_needed_libraries(ndk_seam) ==
                std::vector<std::string>{"liblog.so", "libandroid.so",
                                         "libdl.so", "libc.so"},
            "vl1: (c) NDK seam NEEDED has libdl (driver default)");
      Check(elf_needed_libraries(self_seam) ==
                std::vector<std::string>{"liblog.so", "libandroid.so",
                                         "libc.so"},
            "vl1: (c) self seam NEEDED is [log, android, libc], no libdl");
      Check(readelf_has((tmp / "l32-ndk-seam.so").string(), "-S -W",
                        ".note.android.ident") &&
                !readelf_has((tmp / "l32-self-seam.so").string(), "-S -W",
                             ".note.android.ident"),
            "vl1: (c) note present (ndk) / absent (self)");
      Check(readelf_has((tmp / "l32-ndk-seam.so").string(), "-l",
                        "0x1000") &&
                readelf_has((tmp / "l32-self-seam.so").string(), "-l",
                            "0x4000"),
            "vl1: (c) LOAD align 4KB (ndk) / 16KB (self)");
      Check(readelf_has((tmp / "l32-ndk-seam.so").string(), "-S -W",
                        ".eh_frame_hdr") &&
                readelf_has((tmp / "l32-self-seam.so").string(), "-S -W",
                            ".eh_frame_hdr"),
            "vl1: (c) .eh_frame_hdr present (both linkers)");
      Check(readelf_has((tmp / "l32-ndk-seam.so").string(), "-S -W",
                        ".comment") &&
                readelf_has((tmp / "l32-self-seam.so").string(), "-S -W",
                            ".comment"),
            "vl1: (c) .comment present (both linkers)");
      // (b) HIDDEN recording: derive the HIDDEN-defined names from the
      // inputs (shipped td_runtime.o + compiler-rt archive members),
      // then report which of them each linker's .dynsym carries. The
      // NDK side is the reference (lld hides them); the self side is
      // recorded only — no count, no presence assertion either way.
      std::vector<std::string> hidden_inputs;
      {
        std::vector<std::vector<uint8_t>> inputs;
        std::vector<uint8_t> rt_bytes;
        Check(ReadFileBytes((rt_dir / "td_runtime.o").string(), &rt_bytes),
              "vl1: (b) read shipped td_runtime.o");
        if (!rt_bytes.empty()) inputs.push_back(rt_bytes);
        std::vector<uint8_t> ar_bytes;
        Check(ReadFileBytes((rt_dir / "libtd_rt_builtins.a").string(),
                            &ar_bytes),
              "vl1: (b) read shipped builtins archive");
        std::vector<ArchiveMember> members;
        std::string aerr;
        if (!ar_bytes.empty() && ParseArchive(ar_bytes, &members, &aerr)) {
          for (const auto& m : members) {
            if (m.name == "/" || m.name == "//") continue;
            inputs.push_back(m.bytes);
          }
        } else {
          Check(false, "vl1: (b) parse shipped builtins archive");
        }
        for (const auto& bytes : inputs) {
          elf_reader::ParsedObject obj;
          std::string perr;
          if (!elf_reader::ParseObject(bytes, &obj, &perr)) continue;
          for (const auto& s : obj.symbols)
            if (s.bind == 1 && (s.other & 3) == 2 && s.shndx != 0)
              hidden_inputs.push_back(s.name);
        }
        hidden_inputs = sorted_unique(hidden_inputs);
      }
      std::vector<VlDynSym> ndk_seam_dsym = parse_dynsym(
          readelf_text((tmp / "l32-ndk-seam.so").string(), "--dyn-syms -W"));
      std::vector<VlDynSym> self_seam_dsym = parse_dynsym(
          readelf_text((tmp / "l32-self-seam.so").string(),
                       "--dyn-syms -W"));
      auto dsym_has = [](const std::vector<VlDynSym>& ds,
                         const std::string& name) {
        for (const auto& s : ds)
          if (s.base == name) return true;
        return false;
      };
      std::vector<std::string> hidden_in_self, hidden_in_ndk;
      for (const auto& n : hidden_inputs) {
        if (dsym_has(self_seam_dsym, n)) hidden_in_self.push_back(n);
        if (dsym_has(ndk_seam_dsym, n)) hidden_in_ndk.push_back(n);
      }
      printf("  vl1: (b) HIDDEN-defined inputs (%zu): %s\n",
             hidden_inputs.size(),
             join_names(hidden_inputs, 20).c_str());
      printf("  vl1: (b) HIDDEN names in self seam .dynsym (%zu): %s\n",
             hidden_in_self.size(),
             join_names(hidden_in_self, 20).c_str());
      printf("  vl1: (b) HIDDEN names in ndk seam .dynsym (%zu): %s\n",
             hidden_in_ndk.size(),
             join_names(hidden_in_ndk, 20).c_str());
      Check(hidden_in_ndk.empty(),
            "vl1: (b) NDK seam .dynsym hides HIDDEN inputs (reference)");
      // (b) WEAK recording: weak UNDs + weak-UND names that are also
      // defined (dup entries). The NDK side is the reference (0 dups);
      // the self side is recorded only.
      auto weak_info = [&](const std::vector<VlDynSym>& ds,
                           std::vector<std::string>* dups_out) {
        std::vector<std::string> weak, def;
        for (const auto& s : ds) {
          if (s.ndx == "UND") {
            if (s.bind == 2) weak.push_back(s.base);
          } else {
            def.push_back(s.base);
          }
        }
        std::vector<std::string> dups;
        for (const auto& w : weak)
          if (std::find(def.begin(), def.end(), w) != def.end())
            dups.push_back(w);
        *dups_out = sorted_unique(dups);
        return sorted_unique(weak);
      };
      std::vector<std::string> ndk_dups, self_dups;
      std::vector<std::string> ndk_weak = weak_info(ndk_seam_dsym, &ndk_dups);
      std::vector<std::string> self_weak =
          weak_info(self_seam_dsym, &self_dups);
      printf("  vl1: (b) weak UNDs ndk/self: %zu/%zu; weak-UND also "
             "defined (dup) ndk/self: %zu/%zu\n",
             ndk_weak.size(), self_weak.size(), ndk_dups.size(),
             self_dups.size());
      printf("  vl1: (b) self seam weak-UND dups: %s\n",
             join_names(self_dups, 40).c_str());
      Check(ndk_dups.empty(),
            "vl1: (b) NDK seam .dynsym has no weak-UND/DEF dups "
            "(reference)");
      // (b) GOT recording: .got/.got.plt sizes + GLOB_DAT counts.
      auto seam_secs = [&](const std::string& path) {
        return parse_sections(readelf_text(path, "-S -W"));
      };
      auto seam_sec_size = [&](const std::vector<VlSection>& secs,
                               const std::string& n) -> uint64_t {
        for (const auto& s : secs)
          if (s.name == n) return s.size;
        return 0;
      };
      std::vector<VlSection> ndk_seam_secs =
          seam_secs((tmp / "l32-ndk-seam.so").string());
      std::vector<VlSection> self_seam_secs =
          seam_secs((tmp / "l32-self-seam.so").string());
      std::vector<VlReloc> ndk_seam_rela = parse_rela(
          readelf_text((tmp / "l32-ndk-seam.so").string(), "-r -W"));
      std::vector<VlReloc> self_seam_rela = parse_rela(
          readelf_text((tmp / "l32-self-seam.so").string(), "-r -W"));
      auto count_type = [](const std::vector<VlReloc>& rs,
                           const std::string& t) {
        size_t n = 0;
        for (const auto& r : rs)
          if (r.type == t) ++n;
        return n;
      };
      printf("  vl1: (b) GOT ndk/self: .got %llu/%llu bytes, .got.plt "
             "%llu/%llu bytes, GLOB_DAT relocs %zu/%zu, .rela.dyn %zu/%zu, "
             ".rela.plt %zu/%zu\n",
             (unsigned long long)seam_sec_size(ndk_seam_secs, ".got"),
             (unsigned long long)seam_sec_size(self_seam_secs, ".got"),
             (unsigned long long)seam_sec_size(ndk_seam_secs, ".got.plt"),
             (unsigned long long)seam_sec_size(self_seam_secs, ".got.plt"),
             count_type(ndk_seam_rela, "R_AARCH64_GLOB_DAT"),
             count_type(self_seam_rela, "R_AARCH64_GLOB_DAT"),
             count_type(ndk_seam_rela, "R_AARCH64_RELATIVE"),
             count_type(self_seam_rela, "R_AARCH64_RELATIVE"),
             count_type(ndk_seam_rela, "R_AARCH64_JUMP_SLOT"),
             count_type(self_seam_rela, "R_AARCH64_JUMP_SLOT"));
    }
    // (d) GC-on recording (seam inputs, gc_sections=true on both
    // linkers): assert ONLY that the entry + its callee survive in
    // both. Kept-set sizes, DEF-set differences and FDE counts are
    // recorded, never asserted equal — the GC保根 ruling was pending
    // when this test was written.
    {
      LinkOptions gc_opts;
      gc_opts.gc_sections = true;
      std::vector<uint8_t> ndk_gc, self_gc;
      if (have_ndk) {
        setenv("TIEDIRECT_RUNTIME_C", rt_c.c_str(), 1);
        unsetenv("TIEDIRECT_RUNTIME_DIR");
        Diagnostics d;
        ndk_gc = linkObjectsToSharedLibrary({td_app}, gc_opts, d);
        Check(!ndk_gc.empty() && !d.has_errors(),
              "vl1: (d) NDK seam links with gc_sections=true");
        unsetenv("TIEDIRECT_RUNTIME_C");
        if (!ndk_gc.empty())
          Check(WriteFileBytes((tmp / "l32-ndk-gc.so").string(), ndk_gc),
                "vl1: (d) write l32-ndk-gc.so");
      }
      setenv("TIEDIRECT_RUNTIME_DIR", rt_dir.string().c_str(), 1);
      unsetenv("TIEDIRECT_RUNTIME_C");
      {
        Diagnostics d;
        self_gc = linkObjectsToSharedLibrary({td_app}, gc_opts, d);
        Check(!self_gc.empty() && !d.has_errors(),
              "vl1: (d) self seam links with gc_sections=true");
        if (!self_gc.empty())
          Check(WriteFileBytes((tmp / "l32-self-gc.so").string(), self_gc),
                "vl1: (d) write l32-self-gc.so");
      }
      if (!ndk_gc.empty() && !self_gc.empty()) {
        Check(elf_has_symbol(ndk_gc, "ANativeActivity_onCreate") &&
                  elf_has_symbol(ndk_gc, "td_print"),
              "vl1: (d) NDK GC keeps entry + td_print");
        Check(elf_has_symbol(self_gc, "ANativeActivity_onCreate") &&
                  elf_has_symbol(self_gc, "td_print"),
              "vl1: (d) self GC keeps entry + td_print");
        std::vector<VlDynSym> ndk_gc_dsym = parse_dynsym(readelf_text(
            (tmp / "l32-ndk-gc.so").string(), "--dyn-syms -W"));
        std::vector<VlDynSym> self_gc_dsym = parse_dynsym(readelf_text(
            (tmp / "l32-self-gc.so").string(), "--dyn-syms -W"));
        auto def_set = [&](const std::vector<VlDynSym>& ds) {
          std::vector<std::string> v;
          for (const auto& s : ds)
            if (s.ndx != "UND") v.push_back(s.base);
          return sorted_unique(v);
        };
        std::vector<std::string> ndk_def = def_set(ndk_gc_dsym);
        std::vector<std::string> self_def = def_set(self_gc_dsym);
        std::vector<std::string> only_ndk =
            vec_minus(ndk_def, self_def);
        std::vector<std::string> only_self =
            vec_minus(self_def, ndk_def);
        size_t ndk_fde = fde_count((tmp / "l32-ndk-gc.so").string());
        size_t self_fde = fde_count((tmp / "l32-self-gc.so").string());
        size_t ndk_secs =
            parse_sections(readelf_text((tmp / "l32-ndk-gc.so").string(),
                                        "-S -W"))
                .size();
        size_t self_secs =
            parse_sections(readelf_text((tmp / "l32-self-gc.so").string(),
                                        "-S -W"))
                .size();
        printf("  vl1: (b) GC-on ndk/self: DEF %zu/%zu, sections %zu/%zu, "
               "FDE %zu/%zu\n",
               ndk_def.size(), self_def.size(), ndk_secs, self_secs,
               ndk_fde, self_fde);
        printf("  vl1: (b) GC-on DEF only in ndk (%zu): %s\n",
               only_ndk.size(), join_names(only_ndk, 20).c_str());
        printf("  vl1: (b) GC-on DEF only in self (%zu): %s\n",
               only_self.size(), join_names(only_self, 20).c_str());
      }
    }
    // (e) V-L-1 negative对照: the self-linker must fail closed with
    // PKG-431 (bad input) / PKG-435 (missing symbol) / PKG-434
    // (duplicate definition). Seam entry (TIEDIRECT_RUNTIME_DIR set
    // from (c)/(d) above), one group per category.
    {
      setenv("TIEDIRECT_RUNTIME_DIR", rt_dir.string().c_str(), 1);
      unsetenv("TIEDIRECT_RUNTIME_C");
      unsetenv("TIEDIRECT_RUNTIME_O");
      unsetenv("TIEDIRECT_RT_BUILTINS_A");
      {
        std::vector<uint8_t> trunc(app_obj.begin(), app_obj.begin() + 32);
        Diagnostics d;
        Check(linkObjectsToSharedLibrary({trunc}, LinkOptions(), d)
                      .empty() &&
                  HasCode(d, "PKG-431"),
              "vl1: neg truncated .o -> PKG-431");
      }
      {
        std::vector<uint8_t> badm = app_obj;
        badm[1] = 'X';  // bad magic
        Diagnostics d;
        Check(linkObjectsToSharedLibrary({badm}, LinkOptions(), d).empty() &&
                  HasCode(d, "PKG-431"),
              "vl1: neg bad magic -> PKG-431");
      }
      {
        std::vector<uint8_t> x86 = app_obj;
        x86[0x12] = 62;  // e_machine x86-64
        x86[0x13] = 0;
        Diagnostics d;
        Check(linkObjectsToSharedLibrary({x86}, LinkOptions(), d).empty() &&
                  HasCode(d, "PKG-431"),
              "vl1: neg x86-64 .o -> PKG-431");
      }
      {
        std::vector<uint8_t> miss_app = td_app_obj("td_missing_xyz");
        Diagnostics d;
        Check(linkObjectsToSharedLibrary({miss_app}, LinkOptions(), d)
                      .empty() &&
                  diag_has(d, "PKG-435",
                           "undefined reference to 'td_missing_xyz'"),
              "vl1: neg unresolvable strong undef -> PKG-435");
      }
      {
        ElfSection ta;
        ta.name = ".text.a";
        ta.type = kShtProgbits;
        ta.flags = kShfAlloc | kShfExecinstr;
        ta.align = 4;
        ta.data = {0xC0, 0x03, 0x5F, 0xD6, 0xC0, 0x03, 0x5F, 0xD6};
        ElfSection td;
        td.name = ".text.dup";
        td.type = kShtProgbits;
        td.flags = kShfAlloc | kShfExecinstr;
        td.align = 4;
        td.data = {0xC0, 0x03, 0x5F, 0xD6, 0xC0, 0x03, 0x5F, 0xD6};
        ElfSection tb;
        tb.name = ".text.b";
        tb.type = kShtProgbits;
        tb.flags = kShfAlloc | kShfExecinstr;
        tb.align = 4;
        tb.data = {0xC0, 0x03, 0x5F, 0xD6, 0xC0, 0x03, 0x5F, 0xD6};
        std::vector<uint8_t> o1 =
            make_obj({ta, td}, {func_sym("ANativeActivity_onCreate",
                                         ".text.a"),
                                func_sym("dup_fn", ".text.dup")});
        std::vector<uint8_t> o2 =
            make_obj({tb}, {func_sym("dup_fn", ".text.b")});
        Diagnostics d;
        Check(linkObjectsToSharedLibrary({o1, o2}, LinkOptions(), d)
                      .empty() &&
                  diag_has(d, "PKG-434",
                           "duplicate global symbol 'dup_fn'"),
              "vl1: neg duplicate strong definition -> PKG-434");
      }
    }
    // (f) V-L-2: the old NDK product passes the new checklist (the
    // tight对照 above runs the SAME per-item assertions over it), and
    // the checklist covers every §2.2 item for both products.
    // Old-product allowances — items where the NDK product legitimately
    // differs from the new口径, stated explicitly: E-4 VERNEED/VERSYM
    // present, E-5 libdl present, E-9 note present, E-10 4KB LOAD
    // align, E-11 fini_array present. No other allowance exists.
    if (!ndk_so.empty() && !self_so.empty()) {
      Check(checked_ndk == 14 && checked_self == 14,
            "vl2: §2.2 E-1..E-14 all asserted for both products");
    } else {
      Check(false, "vl2: tight对照 incomplete, coverage not demonstrated");
    }
    printf("  vl2: old-product allowances (new口径 items where the NDK "
           "product legitimately differs): E-4 VERNEED/VERSYM present, "
           "E-5 libdl present, E-9 note present, E-10 4KB LOAD align, "
           "E-11 fini_array present; no other allowance.\n");
    // E-14 strip half: both linkers with strip=true must drop .symtab
    // and keep machine + root + .comment.
    {
      std::vector<uint8_t> ndk_stripped, self_stripped;
      if (have_ndk && !app_obj.empty()) {
        LinkerConfig cfg;
        cfg.runtime_c_path = rt_c;
        cfg.cc = clang;
        cfg.strip_cmd = llvm_strip;
        LinkOptions opts;
        opts.strip = true;
        Diagnostics d;
        ndk_stripped = link_objects({app_obj}, cfg, opts, d);
        Check(!ndk_stripped.empty() && !d.has_errors(),
              "vl2: NDK links stripped fixture inputs");
      }
      {
        LinkInput in;
        in.objects = {app_obj, rt_obj};
        in.sys_syms = sys_list.provider;
        LinkResult lr;
        Diagnostics dl;
        bool ok = !app_obj.empty() && !rt_obj.empty() &&
                  LinkObjects(in, &lr, &dl) && !dl.has_errors();
        SoWriterOptions so_opts;
        so_opts.strip = true;
        WrittenSo wso;
        Diagnostics dw;
        ok = ok && WriteSharedObject(lr, so_opts, &wso, &dw) &&
             !dw.has_errors();
        Check(ok, "vl2: self-link writes stripped fixture .so");
        if (ok) self_stripped = wso.bytes;
      }
      if (!ndk_stripped.empty() && !self_stripped.empty()) {
        Check(WriteFileBytes((tmp / "l32-ndk-stripped.so").string(),
                             ndk_stripped) &&
                  WriteFileBytes((tmp / "l32-self-stripped.so").string(),
                                 self_stripped),
              "vl2: write stripped .so files");
        Check(!readelf_has((tmp / "l32-ndk-stripped.so").string(), "-S -W",
                           ".symtab") &&
                  !readelf_has((tmp / "l32-self-stripped.so").string(),
                               "-S -W", ".symtab"),
              "vl2: E-14 stripped .so has no .symtab (either linker)");
        Check(elf_machine(ndk_stripped) == 183 &&
                  elf_has_symbol(ndk_stripped, "ANativeActivity_onCreate") &&
                  elf_machine(self_stripped) == 183 &&
                  elf_has_symbol(self_stripped, "ANativeActivity_onCreate"),
              "vl2: E-14 stripped .so keeps machine + root");
        Check(readelf_has((tmp / "l32-ndk-stripped.so").string(), "-S -W",
                          ".comment") &&
                  readelf_has((tmp / "l32-self-stripped.so").string(), "-S -W",
                              ".comment"),
              "vl2: E-13 stripped .so keeps .comment (either linker)");
      } else {
        Check(false, "vl2: stripped .so missing from a linker");
      }
    }
    restore_var("TIEDIRECT_RUNTIME_O", save_rt_o);
    restore_var("TIEDIRECT_RT_BUILTINS_A", save_rt_a);
    restore_var("TIEDIRECT_RUNTIME_C", save_rt_c);
  }

  // §33. D-INT-125 (d2): `.eh_frame_hdr` fde_count equals the real FDE
  // count when the merged `.eh_frame` holds interior zero words.
  // Two inputs, each with CIE + one FDE + a 4-byte zero terminator:
  // the merge concatenates them (second input 8-aligned, so its CIE
  // lands at merged offset 56 with zero padding between). The old §8
  // walk over the merged bytes stopped at the first zero word and
  // counted 1 FDE; the per-contributor walk counts both, and the hdr
  // table carries both entries.
  {
    using namespace self_linker;
    auto u32 = [](const std::vector<uint8_t>& b, size_t off) {
      uint32_t v = 0;
      for (int i = 0; i < 4; ++i)
        v |= static_cast<uint32_t>(b[off + i]) << (i * 8);
      return v;
    };
    auto make_text = [](const std::string& name) {
      ElfSection t;
      t.name = name;
      t.type = kShtProgbits;
      t.flags = kShfAlloc | kShfExecinstr;
      t.align = 4;
      t.data = {0xC0, 0x03, 0x5F, 0xD6,  // ret
                0x1F, 0x20, 0x03, 0xD5};  // nop
      return t;
    };
    auto make_eh = [](const std::string& text_sec) {
      ElfSection eh;
      eh.name = ".eh_frame";
      eh.type = kShtProgbits;
      eh.flags = kShfAlloc;
      eh.align = 8;
      eh.data = {
          0x10, 0x00, 0x00, 0x00,  // CIE length 16
          0x00, 0x00, 0x00, 0x00,  // CIE_id 0
          0x01,                    // version 1
          0x7a, 0x52, 0x00,        // augmentation "zR\0"
          0x01,                    // code_align 1
          0x78,                    // data_align -8
          0x1e,                    // return_address_register 30
          0x01,                    // augmentation length 1
          0x1c,                    // FDE encoding: pcrel + sdata8
          0x0c, 0x1f, 0x00,        // DW_CFA_def_cfa r31, 0
          0x15, 0x00, 0x00, 0x00,  // FDE length 21
          0x14, 0x00, 0x00, 0x00,  // CIE_pointer 20
          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // initial_location
          0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // address_range 16
          0x00,                    // DW_CFA_nop
          0x00, 0x00, 0x00, 0x00};  // zero terminator: every input ends in one
      eh.relocs = {{28, kRelocPrel64, "", text_sec, 0}};
      return eh;
    };
    LinkInput in;
    in.objects = {
        write_elf_object(
            {make_text(".text.fn_a"), make_eh(".text.fn_a")},
            {ElfSymbol{"fn_a", kStbGlobal, kSttFunc, ".text.fn_a", 0, 8}}),
        write_elf_object(
            {make_text(".text.fn_b"), make_eh(".text.fn_b")},
            {ElfSymbol{"fn_b", kStbGlobal, kSttFunc, ".text.fn_b", 0, 8}})};
    LinkResult lr;
    Diagnostics ld;
    Check(LinkObjects(in, &lr, &ld) && !ld.has_errors(),
          "d2: link inputs (two .eh_frame contributors)");
    WrittenSo so;
    Diagnostics d;
    SoWriterOptions opts;
    Check(WriteSharedObject(lr, opts, &so, &d) && !d.has_errors(),
          "d2: WriteSharedObject succeeds");
    // Merged .eh_frame is 49 + 7 pad + 49 = 105 bytes; the two FDEs
    // sit at merged offsets 20 and 76.
    Check(so.fde_count == 2,
          "d2: fde_count == 2 across the interior zero word");
    uint64_t hdr_off = so.section_offsets[".eh_frame_hdr"];
    uint64_t hdr_addr = so.section_addrs[".eh_frame_hdr"];
    uint64_t eh_addr = so.section_addrs[".eh_frame"];
    uint64_t text_addr = so.section_addrs[".text"];
    Check(u32(so.bytes, hdr_off + 8) == 2,
          "d2: .eh_frame_hdr count field == 2");
    {
      std::set<uint64_t> locs;
      bool fdes_inside = true;
      for (int i = 0; i < 2; ++i) {
        int32_t loc = static_cast<int32_t>(u32(so.bytes, hdr_off + 12 + 8 * i));
        int32_t fde =
            static_cast<int32_t>(u32(so.bytes, hdr_off + 16 + 8 * i));
        uint64_t loc_addr = hdr_addr + static_cast<uint64_t>(loc);
        uint64_t fde_addr = hdr_addr + static_cast<uint64_t>(fde);
        locs.insert(loc_addr);
        if (fde_addr < eh_addr || fde_addr >= eh_addr + 105)
          fdes_inside = false;
      }
      Check(locs.size() == 2 && locs.count(text_addr) != 0 &&
                locs.count(text_addr + 8) != 0 && fdes_inside,
            "d2: .eh_frame_hdr entries cover fn_a + fn_b, FDEs inside "
            ".eh_frame");
    }
  }

  // §34. D-INT-126 (d1): `--no-strip` `.symtab` carries the LOCAL
  // defined function names. Two inputs: main (GLOBAL) + static_helper
  // (LOCAL) + common_static (LOCAL, same name in both objects — two
  // statics of one name are two entries with different addresses).
  // GC must drop the dead locals with their sections (§34b).
  {
    using namespace self_linker;
    auto u16 = [](const std::vector<uint8_t>& b, size_t off) {
      return static_cast<uint16_t>(b[off] | (b[off + 1] << 8));
    };
    auto u32 = [](const std::vector<uint8_t>& b, size_t off) {
      uint32_t v = 0;
      for (int i = 0; i < 4; ++i)
        v |= static_cast<uint32_t>(b[off + i]) << (i * 8);
      return v;
    };
    auto u64 = [](const std::vector<uint8_t>& b, size_t off) {
      uint64_t v = 0;
      for (int i = 0; i < 8; ++i)
        v |= static_cast<uint64_t>(b[off + i]) << (i * 8);
      return v;
    };
    auto readelf_text = [&](const std::string& path,
                            const std::string& args) {
      std::string out_path = (tmp / "l34-readelf.txt").string();
      SystemOk("aarch64-linux-gnu-readelf " + args + " \"" + path +
               "\" > \"" + out_path + "\" 2>&1");
      std::vector<uint8_t> bytes;
      if (!ReadFileBytes(out_path, &bytes)) return std::string();
      return std::string(bytes.begin(), bytes.end());
    };
    // (name -> value) for every LOCAL FUNC in .symtab, via readelf.
    auto local_funcs = [&](const std::string& path) {
      std::vector<std::pair<std::string, uint64_t>> out;
      std::string text = readelf_text(path, "-sW");
      std::string cur;
      auto flush = [&]() {
        if (cur.empty()) return;
        std::vector<std::string> t;
        std::string w;
        for (char c : cur) {
          if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!w.empty()) { t.push_back(w); w.clear(); }
          } else {
            w += c;
          }
        }
        if (!w.empty()) t.push_back(w);
        // "N: value size FUNC LOCAL vis ndx name"
        if (t.size() >= 8 && t[3] == "FUNC" && t[4] == "LOCAL")
          out.push_back({t.back(),
                         std::stoull(t[1], nullptr, 16)});
        cur.clear();
      };
      for (char c : text) {
        if (c == '\n') flush();
        else cur += c;
      }
      flush();
      return out;
    };
    auto make_text = [](const std::string& name) {
      ElfSection t;
      t.name = name;
      t.type = kShtProgbits;
      t.flags = kShfAlloc | kShfExecinstr;
      t.align = 4;
      t.data = {0xC0, 0x03, 0x5F, 0xD6,  // ret
                0x1F, 0x20, 0x03, 0xD5};  // nop
      return t;
    };
    LinkInput in;
    in.objects = {
        write_elf_object(
            {make_text(".text.main"), make_text(".text.helper"),
             make_text(".text.common_a")},
            {ElfSymbol{"main", kStbGlobal, kSttFunc, ".text.main", 0, 8},
             ElfSymbol{"static_helper", kStbLocal, kSttFunc,
                       ".text.helper", 0, 8},
             ElfSymbol{"common_static", kStbLocal, kSttFunc,
                       ".text.common_a", 0, 8}}),
        write_elf_object(
            {make_text(".text.common_b")},
            {ElfSymbol{"common_static", kStbLocal, kSttFunc,
                       ".text.common_b", 0, 8}})};
    LinkResult lr;
    Diagnostics ld;
    Check(LinkObjects(in, &lr, &ld) && !ld.has_errors(),
          "d1: link inputs (LOCAL FUNCs, duplicate name)");
    Check(lr.local_funcs.size() == 3,
          "d1: LinkObjects carries 3 LOCAL defined functions");
    WrittenSo so;
    Diagnostics d;
    SoWriterOptions opts;
    Check(WriteSharedObject(lr, opts, &so, &d) && !d.has_errors(),
          "d1: WriteSharedObject succeeds");
    std::string so_path = (tmp / "l34.so").string();
    Check(WriteFileBytes(so_path, so.bytes), "d1: write l34.so");
    uint64_t text_addr = so.section_addrs[".text"];
    {
      auto lf = local_funcs(so_path);
      std::vector<uint64_t> commons;
      bool helper_ok = false;
      for (const auto& e : lf) {
        if (e.first == "static_helper" && e.second == text_addr + 8)
          helper_ok = true;
        if (e.first == "common_static") commons.push_back(e.second);
      }
      std::sort(commons.begin(), commons.end());
      Check(lf.size() == 3 && helper_ok && commons.size() == 2 &&
                commons[0] == text_addr + 16 &&
                commons[1] == text_addr + 24,
            "d1: .symtab holds all 3 LOCAL FUNCs (duplicate name kept "
            "twice, values = .text+8/+16/+24)");
    }
    {
      // .symtab sh_info = first global = null + section syms +
      // hidden (0) + locals (3) + __dso_handle (1, D-INT-127); entry
      // count adds the 1 global (main).
      uint64_t shoff = u64(so.bytes, 40);
      uint16_t shnum = u16(so.bytes, 60);
      uint16_t shstrndx = u16(so.bytes, 62);
      uint64_t shstr_off = u64(so.bytes, shoff + shstrndx * 64 + 24);
      auto sec_name = [&](size_t i) {
        uint32_t n = u32(so.bytes, shoff + i * 64 + 0);
        std::string s;
        size_t p = static_cast<size_t>(shstr_off + n);
        while (p < so.bytes.size() && so.bytes[p] != 0) {
          s += static_cast<char>(so.bytes[p]);
          ++p;
        }
        return s;
      };
      uint32_t sym_info = 0;
      uint64_t sym_count = 0;
      for (size_t i = 1; i < shnum; ++i) {
        if (sec_name(i) == ".symtab") {
          sym_info = u32(so.bytes, shoff + i * 64 + 44);
          sym_count = u64(so.bytes, shoff + i * 64 + 32) / 24;
        }
      }
      Check(sym_info == static_cast<uint32_t>(shnum) + 4 &&
                sym_count == static_cast<uint64_t>(shnum) + 5,
            "d1: .symtab sh_info/count account for the 3 locals + "
            "__dso_handle");
    }
    {
      // §34b: GC sweeps the unreferenced locals with their sections.
      GcOptions gc_opts;
      gc_opts.entry_symbol = "main";
      gc_opts.gc_sections = true;
      LinkResult kept;
      Diagnostics gd;
      Check(GarbageCollectSections(lr, gc_opts, &kept, &gd) &&
                !gd.has_errors(),
            "d1: GC succeeds");
      Check(kept.local_funcs.empty(),
            "d1: GC drops the dead LOCAL functions");
      WrittenSo so_gc;
      Diagnostics d2;
      Check(WriteSharedObject(kept, opts, &so_gc, &d2) &&
                !d2.has_errors(),
            "d1: WriteSharedObject after GC succeeds");
      std::string gc_path = (tmp / "l34-gc.so").string();
      Check(WriteFileBytes(gc_path, so_gc.bytes), "d1: write l34-gc.so");
      Check(local_funcs(gc_path).empty(),
            "d1: .symtab after GC holds no LOCAL FUNCs");
    }
  }

  // §35. D-INT-127 (d5): `__dso_handle` is synthesized like
  // crtbegin_so.o defines it — first 8-byte slot of `.data.rel.ro`
  // with a self-RELATIVE reloc, LOCAL HIDDEN OBJECT size 8 in
  // .symtab, absent from .dynsym. The slot prepends the section, so
  // contributors shift by 8 (vtab RELATIVEs land at drr+8/+16);
  // a link with no `.data.rel.ro` input still gets the section.
  {
    using namespace self_linker;
    auto u16 = [](const std::vector<uint8_t>& b, size_t off) {
      return static_cast<uint16_t>(b[off] | (b[off + 1] << 8));
    };
    auto u32 = [](const std::vector<uint8_t>& b, size_t off) {
      uint32_t v = 0;
      for (int i = 0; i < 4; ++i)
        v |= static_cast<uint32_t>(b[off + i]) << (i * 8);
      return v;
    };
    auto u64 = [](const std::vector<uint8_t>& b, size_t off) {
      uint64_t v = 0;
      for (int i = 0; i < 8; ++i)
        v |= static_cast<uint64_t>(b[off + i]) << (i * 8);
      return v;
    };
    auto readelf_text = [&](const std::string& path,
                            const std::string& args) {
      std::string out_path = (tmp / "l35-readelf.txt").string();
      SystemOk("aarch64-linux-gnu-readelf " + args + " \"" + path +
               "\" > \"" + out_path + "\" 2>&1");
      std::vector<uint8_t> bytes;
      if (!ReadFileBytes(out_path, &bytes)) return std::string();
      return std::string(bytes.begin(), bytes.end());
    };
    auto sec_size = [&](const WrittenSo& so, const std::string& name) {
      uint64_t shoff = u64(so.bytes, 40);
      uint16_t shnum = u16(so.bytes, 60);
      uint16_t shstrndx = u16(so.bytes, 62);
      uint64_t shstr_off = u64(so.bytes, shoff + shstrndx * 64 + 24);
      for (size_t i = 1; i < shnum; ++i) {
        uint32_t n = u32(so.bytes, shoff + i * 64 + 0);
        std::string s;
        size_t p = static_cast<size_t>(shstr_off + n);
        while (p < so.bytes.size() && so.bytes[p] != 0) {
          s += static_cast<char>(so.bytes[p]);
          ++p;
        }
        if (s == name) return u64(so.bytes, shoff + i * 64 + 32);
      }
      return uint64_t(0);
    };
    // (offset, addend) of every R_AARCH64_RELATIVE in .rela.dyn.
    auto relative_relocs = [&](const std::string& path) {
      std::vector<std::pair<uint64_t, uint64_t>> out;
      std::string text = readelf_text(path, "-rW");
      std::string cur;
      auto flush = [&]() {
        if (cur.empty()) return;
        std::vector<std::string> t;
        std::string w;
        for (char c : cur) {
          if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!w.empty()) { t.push_back(w); w.clear(); }
          } else {
            w += c;
          }
        }
        if (!w.empty()) t.push_back(w);
        if (t.size() >= 4 && t[2] == "R_AARCH64_RELATIVE")
          out.push_back({std::stoull(t[0], nullptr, 16),
                         std::stoull(t[3], nullptr, 16)});
        cur.clear();
      };
      for (char c : text) {
        if (c == '\n') flush();
        else cur += c;
      }
      flush();
      return out;
    };
    auto make_text = [](const std::string& name) {
      ElfSection t;
      t.name = name;
      t.type = kShtProgbits;
      t.flags = kShfAlloc | kShfExecinstr;
      t.align = 4;
      t.data = {0xC0, 0x03, 0x5F, 0xD6,  // ret
                0x1F, 0x20, 0x03, 0xD5};  // nop
      return t;
    };
    ElfSection ro;
    ro.name = ".rodata.str";
    ro.type = kShtProgbits;
    ro.flags = kShfAlloc;
    ro.align = 1;
    ro.data = {'h', 'i', '\0'};
    ElfSection vtab;
    vtab.name = ".data.rel.ro.vtab";
    vtab.type = kShtProgbits;
    vtab.flags = kShfAlloc | kShfWrite;
    vtab.align = 8;
    vtab.data = std::vector<uint8_t>(16, 0);
    vtab.relocs = {{0, kRelocAbs64, "helper", "", 0},
                   {8, kRelocAbs64, "", ".rodata.str", 0}};
    LinkInput in;
    in.objects = {write_elf_object(
        {make_text(".text.main"), ro, vtab, make_text(".text.helper")},
        {ElfSymbol{"main", kStbGlobal, kSttFunc, ".text.main", 0, 8},
         ElfSymbol{"helper", kStbGlobal, kSttFunc, ".text.helper", 0,
                   8}})};
    LinkResult lr;
    Diagnostics ld;
    Check(LinkObjects(in, &lr, &ld) && !ld.has_errors(),
          "d5: link inputs (vtab + .data.rel.ro)");
    WrittenSo so;
    Diagnostics d;
    SoWriterOptions opts;
    Check(WriteSharedObject(lr, opts, &so, &d) && !d.has_errors(),
          "d5: WriteSharedObject succeeds");
    Check(so.rela_dyn_count == 3 && so.relacount == 2,
          "d5: 3 .rela.dyn (dso RELATIVE + vtab RELATIVE + vtab "
          "ABS64), relacount 2");
    std::string so_path = (tmp / "l35.so").string();
    Check(WriteFileBytes(so_path, so.bytes), "d5: write l35.so");
    uint64_t drr = so.section_addrs[".data.rel.ro"];
    uint64_t rodata_addr = so.section_addrs[".rodata"];
    Check(drr != 0 && sec_size(so, ".data.rel.ro") == 24,
          "d5: .data.rel.ro is 24 bytes (8 slot + 16 vtab)");
    {
      // vtab slot 0 (helper, a named defined global) is a symbolic
      // ABS64; slot 1 (.rodata.str, section target) is RELATIVE.
      auto rels = relative_relocs(so_path);
      std::sort(rels.begin(), rels.end());
      Check(rels.size() == 2 && rels[0].first == drr &&
                rels[0].second == drr && rels[1].first == drr + 16 &&
                rels[1].second == rodata_addr,
            "d5: first RELATIVE is the self-referring dso slot, "
            "vtab section slot shifted +8");
      std::string rel_text = readelf_text(so_path, "-rW");
      // "offset info R_AARCH64_ABS64 value helper + 0": the ABS64
      // slot sits at drr+8.
      bool abs_ok = false;
      std::string cur;
      auto flush = [&]() {
        if (cur.empty()) return;
        std::vector<std::string> t;
        std::string w;
        for (char c : cur) {
          if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!w.empty()) { t.push_back(w); w.clear(); }
          } else {
            w += c;
          }
        }
        if (!w.empty()) t.push_back(w);
        if (t.size() >= 5 && t[2] == "R_AARCH64_ABS64" &&
            std::stoull(t[0], nullptr, 16) == drr + 8 &&
            t[4] == "helper")
          abs_ok = true;
        cur.clear();
      };
      for (char c : rel_text) {
        if (c == '\n') flush();
        else cur += c;
      }
      flush();
      Check(abs_ok, "d5: vtab named slot stays a symbolic ABS64 at "
                    "drr+8");
    }
    {
      std::string syms = readelf_text(so_path, "-sW");
      bool dso_ok = false;
      std::string cur;
      auto flush = [&]() {
        if (cur.empty()) return;
        std::vector<std::string> t;
        std::string w;
        for (char c : cur) {
          if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!w.empty()) { t.push_back(w); w.clear(); }
          } else {
            w += c;
          }
        }
        if (!w.empty()) t.push_back(w);
        // "N: value size OBJECT LOCAL HIDDEN ndx __dso_handle"
        if (t.size() >= 8 && t.back() == "__dso_handle" &&
            t[3] == "OBJECT" && t[4] == "LOCAL" && t[5] == "HIDDEN" &&
            t[2] == "8" && std::stoull(t[1], nullptr, 16) == drr)
          dso_ok = true;
        cur.clear();
      };
      for (char c : syms) {
        if (c == '\n') flush();
        else cur += c;
      }
      flush();
      Check(dso_ok,
            "d5: .symtab has __dso_handle LOCAL HIDDEN OBJECT size 8 "
            "at .data.rel.ro start");
      Check(readelf_text(so_path, "--dyn-syms").find("__dso_handle") ==
                std::string::npos,
            "d5: __dso_handle is not in .dynsym");
    }
    {
      // Stripped: the symbol goes, the slot stays.
      WrittenSo so_stripped;
      Diagnostics d2;
      SoWriterOptions strip_opts;
      strip_opts.strip = true;
      Check(WriteSharedObject(lr, strip_opts, &so_stripped, &d2) &&
                !d2.has_errors(),
            "d5: stripped WriteSharedObject succeeds");
      std::string stripped_path = (tmp / "l35-stripped.so").string();
      Check(WriteFileBytes(stripped_path, so_stripped.bytes),
            "d5: write stripped l35.so");
      auto rels = relative_relocs(stripped_path);
      std::sort(rels.begin(), rels.end());
      Check(rels.size() == 2 && rels[0].first == drr &&
                rels[0].second == drr,
            "d5: stripped .so keeps the dso RELATIVE slot");
    }
    {
      // No `.data.rel.ro` input at all: the section is still created
      // for the slot alone.
      LinkInput in2;
      in2.objects = {write_elf_object(
          {make_text(".text.main")},
          {ElfSymbol{"main", kStbGlobal, kSttFunc, ".text.main", 0,
                     8}})};
      LinkResult lr2;
      Diagnostics ld2;
      Check(LinkObjects(in2, &lr2, &ld2) && !ld2.has_errors(),
            "d5: link inputs (no .data.rel.ro)");
      WrittenSo so2;
      Diagnostics d3;
      Check(WriteSharedObject(lr2, opts, &so2, &d3) && !d3.has_errors(),
            "d5: WriteSharedObject succeeds without .data.rel.ro input");
      Check(so2.rela_dyn_count == 1 && so2.relacount == 1 &&
                sec_size(so2, ".data.rel.ro") == 8,
            "d5: .data.rel.ro created (8 bytes) with only the dso "
            "RELATIVE");
    }
  }

  // 27. 最小 PNG 编码器 + 默认图标（第 4 阶段图标修法 D-INT-129）。
  {
    auto read_be32 = [](const std::vector<uint8_t>& b, size_t off) {
      return (static_cast<uint32_t>(b[off]) << 24) |
             (static_cast<uint32_t>(b[off + 1]) << 16) |
             (static_cast<uint32_t>(b[off + 2]) << 8) |
             static_cast<uint32_t>(b[off + 3]);
    };
    // 走查全部 chunk：CRC 逐个重算，收集 IDAT，须以 IEND 收尾。
    auto walk_chunks = [&](const std::vector<uint8_t>& png,
                           std::vector<uint8_t>* idat) {
      if (png.size() < 8) return false;
      static const uint8_t kSig[8] = {0x89, 'P', 'N', 'G',
                                      0x0D, 0x0A, 0x1A, 0x0A};
      if (memcmp(png.data(), kSig, 8) != 0) return false;
      size_t pos = 8;
      bool saw_iend = false;
      while (pos + 12 <= png.size()) {
        uint32_t len = read_be32(png, pos);
        if (pos + 12 + len > png.size()) return false;
        std::string type(reinterpret_cast<const char*>(png.data() + pos + 4),
                         4);
        uint32_t crc = read_be32(png, pos + 8 + len);
        std::vector<uint8_t> crc_data(png.begin() + pos + 4,
                                      png.begin() + pos + 8 + len);
        if (Crc32Ieee(crc_data) != crc) return false;
        if (type == "IDAT")
          idat->insert(idat->end(), png.begin() + pos + 8,
                       png.begin() + pos + 8 + len);
        if (type == "IEND") saw_iend = true;
        pos += 12 + len;
      }
      return saw_iend && pos == png.size();
    };
    auto adler32 = [](const uint8_t* data, size_t len) {
      uint32_t a = 1, b = 0;
      for (size_t i = 0; i < len; ++i) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
      }
      return (b << 16) | a;
    };
    // 2x2 四色：签名 + IHDR 字段 + chunk CRC + zlib 头 + Adler-32。
    {
      uint8_t px[16] = {255, 0, 0, 255, 0, 255, 0, 255,
                        0, 0, 255, 255, 255, 255, 255, 255};
      std::vector<uint8_t> png = EncodePngRgba(px, 2, 2);
      Check(!png.empty() && png.size() > 8 + 25 + 12, "png: 2x2 encodes");
      Check(read_be32(png, 16) == 2 && read_be32(png, 20) == 2 &&
                png[24] == 8 && png[25] == 6,
            "png: IHDR 2x2 / bitdepth 8 / colortype 6");
      std::vector<uint8_t> idat;
      Check(walk_chunks(png, &idat), "png: all chunk CRCs valid, ends IEND");
      Check(idat.size() > 6 && idat[0] == 0x78 && idat[1] == 0x01,
            "png: IDAT zlib header 0x78 0x01");
      uint8_t raw[18] = {0, 255, 0, 0, 255, 0, 255, 0, 255,
                         0, 0, 0, 255, 255, 255, 255, 255, 255};
      Check(read_be32(idat, idat.size() - 4) == adler32(raw, 18),
            "png: IDAT Adler-32 matches the raw scanlines");
    }
    // 空输入 → 空输出。
    Check(EncodePngRgba(nullptr, 0, 0).empty() &&
              EncodePngRgba(nullptr, 4, 4).empty(),
          "png: empty input -> empty output");
    // flat 64x64：全字面量约 4.6KB；LZ77 生效须 < 1KB。
    {
      std::vector<uint8_t> flat(64 * 64 * 4);
      for (size_t i = 0; i < flat.size(); i += 4) {
        flat[i] = 155;
        flat[i + 1] = 38;
        flat[i + 2] = 52;
        flat[i + 3] = 255;
      }
      std::vector<uint8_t> png = EncodePngRgba(flat.data(), 64, 64);
      Check(!png.empty() && png.size() < 1024,
            "png: flat 64x64 compresses below 1KB (LZ77 works)");
    }
    // 默认图标：五密度、路径、IHDR 尺寸、合计 < 10KB、两次调用逐字节同。
    {
      std::vector<IconFile> icons = GenerateDefaultIcon();
      const char* kPaths[5] = {"mipmap-mdpi/ic_launcher.png",
                               "mipmap-hdpi/ic_launcher.png",
                               "mipmap-xhdpi/ic_launcher.png",
                               "mipmap-xxhdpi/ic_launcher.png",
                               "mipmap-xxxhdpi/ic_launcher.png"};
      const int kSizes[5] = {48, 72, 96, 144, 192};
      Check(icons.size() == 5, "icon: 5 densities generated");
      size_t total = 0;
      bool ok = icons.size() == 5;
      for (size_t i = 0; i < icons.size(); ++i) {
        total += icons[i].png.size();
        std::vector<uint8_t> idat;
        ok = ok && icons[i].path == kPaths[i] && !icons[i].png.empty() &&
             walk_chunks(icons[i].png, &idat) &&
             static_cast<int>(read_be32(icons[i].png, 16)) == kSizes[i] &&
             static_cast<int>(read_be32(icons[i].png, 20)) == kSizes[i];
      }
      Check(ok, "icon: paths + IHDR sizes match the 5 densities");
      Check(total < 10 * 1024, "icon: 5 PNGs total below 10KB");
      std::vector<IconFile> again = GenerateDefaultIcon();
      bool same = again.size() == icons.size();
      for (size_t i = 0; same && i < icons.size(); ++i)
        same = again[i].png == icons[i].png;
      Check(same, "icon: deterministic across calls");
    }
  }

  // 28. resources.arsc 最小 writer + 打包（第 4 阶段图标修法 D-INT-129）。
  {
    // 池：默认图标进 app 资源。
    auto icon_pool = std::make_shared<ResourcePool>();
    std::vector<ResFileEntry> icon_files;
    for (const IconFile& f : GenerateDefaultIcon())
      icon_files.push_back(ResFileEntry{f.path, f.png});
    icon_pool->AddAppResource("mipmap", "ic_launcher", icon_files);
    Diagnostics pd;
    Check(icon_pool->Build({}, pd) && !pd.has_errors(),
          "arsc: icon pool builds");
    const FinalResource* icon_final =
        icon_pool->Find("mipmap", "ic_launcher");
    Check(icon_final != nullptr && icon_final->final_id == 0x7f010000u,
          "arsc: icon final id is 0x7f010000");
    std::vector<ResFileEntry> back =
        icon_pool->FilesForResource("mipmap", "ic_launcher");
    Check(back.size() == 5,
          "arsc: FilesForResource returns the 5 icon files");
    // writer + 自读：1 entry id × 5 densities + string/app_name。
    Diagnostics wd;
    std::vector<uint8_t> arsc =
        BuildResourcesArsc("com.example.test", *icon_pool, "测试", wd);
    Check(!arsc.empty() && !wd.has_errors(), "arsc: writer succeeds");
    Check(arsc.size() == 1336,
          "arsc: total size 1336 bytes (5 densities + string/app_name)");
    std::string parsed_pkg;
    std::vector<ArscEntry> parsed;
    Check(ParseResourcesArsc(arsc, &parsed_pkg, &parsed) &&
              parsed_pkg == "com.example.test",
          "arsc: parses back with the right package");
    const uint16_t kDens[5] = {160, 240, 320, 480, 640};
    const char* kFiles[5] = {"res/mipmap-mdpi/ic_launcher.png",
                             "res/mipmap-hdpi/ic_launcher.png",
                             "res/mipmap-xhdpi/ic_launcher.png",
                             "res/mipmap-xxhdpi/ic_launcher.png",
                             "res/mipmap-xxxhdpi/ic_launcher.png"};
    // D-INT-128：+ string/app_name 行（id 0x7f020000，值即 label
    // 文本，默认 config，spec_flags 0x0）；mipmap 行 spec_flags 0x100。
    bool rows_ok = parsed.size() == 6;
    for (size_t i = 0; rows_ok && i < 5; ++i)
      rows_ok = parsed[i].id == 0x7f010000u && parsed[i].type == "mipmap" &&
                parsed[i].name == "ic_launcher" &&
                parsed[i].density == kDens[i] && parsed[i].file == kFiles[i] &&
                parsed[i].spec_flags == 0x100;
    if (rows_ok) {
      const ArscEntry& s = parsed[5];
      rows_ok = s.id == 0x7f020000u && s.type == "string" &&
                s.name == "app_name" && s.density == 0 &&
                s.file == "测试" && s.spec_flags == 0x0;
    }
    Check(rows_ok,
          "arsc: 1 entry id x 5 densities + string/app_name, files match");
    // 负向：空池 → MFT-353，不出 arsc。
    {
      ResourcePool empty_pool;
      Diagnostics ed;
      Check(BuildResourcesArsc("com.example.test", empty_pool, "", ed)
                    .empty() &&
                HasCode(ed, "MFT-353"),
            "arsc: empty pool -> MFT-353, no bytes");
    }
    // 打包：build_apk + set_resources_arsc，走真实路径。
    {
      ManifestDecl decl;
      decl.package_name = "com.example.test";
      decl.label = "测试";
      decl.min_sdk = 26;
      decl.target_sdk = 35;
      decl.capabilities = {"notify"};
      decl.so_name = "app";
      Diagnostics db;
      std::vector<uint8_t> axml =
          generate_manifest_axml(decl, IconBindings(), db);
      Check(!axml.empty() && !db.has_errors(), "arsc: manifest generates");
      SharedLibrary so;
      so.bytes = seam_so;
      Diagnostics dp;
      Packaging packaging(so, decl, axml, dp);
      SigningConfig signing;
      signing.project_dir = tmp.string();
      signing.key_bits = 1024;
      packaging.set_signing_config(signing);
      packaging.set_resources_arsc(arsc);
      packaging.set_resource_pool(icon_pool);
      ApkFile apk = packaging.build_apk();
      Check(!apk.bytes.empty() && !dp.has_errors(),
            "arsc: build_apk with arsc succeeds");
      if (!apk.bytes.empty()) {
        Diagnostics dg;
        ZipCentralDirectory cd;
        Check(parse_zip_central(apk.bytes, &cd, dg), "arsc: apk parses");
        std::vector<std::string> names;
        for (const auto& e : cd.entries) names.push_back(e.name);
        auto pos = [&](const std::string& n) {
          for (size_t i = 0; i < names.size(); ++i)
            if (names[i] == n) return static_cast<int>(i);
          return -1;
        };
        Check(pos("AndroidManifest.xml") == 0 &&
                  pos("resources.arsc") == 1 &&
                  pos("res/mipmap-hdpi/ic_launcher.png") == 2 &&
                  pos("res/mipmap-mdpi/ic_launcher.png") == 3 &&
                  pos("res/mipmap-xhdpi/ic_launcher.png") == 4 &&
                  pos("res/mipmap-xxhdpi/ic_launcher.png") == 5 &&
                  pos("res/mipmap-xxxhdpi/ic_launcher.png") == 6,
              "arsc: zip order manifest, arsc, res/ in path order");
        bool methods_ok = true;
        for (const auto& e : cd.entries) {
          if (e.name == "AndroidManifest.xml" && e.method != 0)
            methods_ok = false;
          if (e.name == "resources.arsc" && e.method != 0)
            methods_ok = false;
          if (e.name.rfind("res/mipmap-", 0) == 0 && e.method != 0)
            methods_ok = false;
        }
        Check(methods_ok,
              "arsc: manifest + arsc + icon PNGs are STORED");
        Diagnostics dv;
        VerifyResult vr = verify_apk_bytes(apk.bytes, dv);
        const VerifyItem* vs9 = nullptr;
        for (const auto& item : vr.items)
          if (item.id == "V-S9") vs9 = &item;
        Check(vr.ok && vr.items.size() == 11,
              "arsc: self-verify V-S1..V-S11 pass");
        Check(vs9 != nullptr && vs9->passed && !vs9->skipped,
              "arsc: V-S9 passes with mipmap-only res/ (mipmap skipped)");
      }
    }
  }

  // 29. PNG 解码 + 自定义图标（第 4 阶段图标修法 D-INT-129，I-5）。
  // 夹具见 tests/packaging/fixtures/icon/（Python 生成，zlib 动态
  // Huffman；公式图案，见生成脚本注释）。
  {
    auto read_icon = [&](const std::string& name,
                         std::vector<uint8_t>* out) {
      return ReadFileBytes((fixtures / "icon" / name).string(), out);
    };
    auto px = [](const DecodedPng& img, int x, int y) {
      size_t i = (static_cast<size_t>(y) * img.width + x) * 4;
      return std::array<uint8_t, 4>{img.rgba[i], img.rgba[i + 1],
                                    img.rgba[i + 2], img.rgba[i + 3]};
    };
    // 编码器 ↔ 解码器往返（自产 fixed-Huffman）。
    {
      std::vector<uint8_t> rgba(4 * 4 * 4);
      for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
          size_t i = (static_cast<size_t>(y) * 4 + x) * 4;
          rgba[i] = static_cast<uint8_t>(x * 60);
          rgba[i + 1] = static_cast<uint8_t>(y * 60);
          rgba[i + 2] = 128;
          rgba[i + 3] = 255;
        }
      std::vector<uint8_t> png = EncodePngRgba(rgba.data(), 4, 4);
      DecodedPng back;
      std::string err;
      Check(DecodePngRgba(png.data(), png.size(), &back, &err) &&
                back.width == 4 && back.height == 4 && back.rgba == rgba,
            "pngdec: encoder round-trip pixel-exact");
    }
    // RGBA：五种滤波器 + 动态 Huffman（zlib.compress level 9）。
    {
      std::vector<uint8_t> bytes;
      Check(read_icon("rgba_filters.png", &bytes),
            "pngdec: rgba fixture reads");
      DecodedPng img;
      std::string err;
      Check(DecodePngRgba(bytes.data(), bytes.size(), &img, &err) &&
                img.width == 16 && img.height == 16,
            "pngdec: rgba 16x16 decodes");
      Check(px(img, 0, 0) == (std::array<uint8_t, 4>{0, 0, 0, 255}) &&
                px(img, 15, 15) ==
                    (std::array<uint8_t, 4>{240, 240, 240, 255}) &&
                px(img, 3, 5) == (std::array<uint8_t, 4>{48, 80, 64, 255}),
            "pngdec: rgba pixels match formula");
    }
    // IDAT 拆三块。
    {
      std::vector<uint8_t> bytes;
      Check(read_icon("rgba_split.png", &bytes), "pngdec: split fixture");
      DecodedPng img;
      std::string err;
      Check(DecodePngRgba(bytes.data(), bytes.size(), &img, &err) &&
                img.width == 16 && img.height == 16 &&
                px(img, 15, 15) ==
                    (std::array<uint8_t, 4>{240, 240, 240, 255}),
            "pngdec: split IDAT decodes");
    }
    // 灰度 8-bit。
    {
      std::vector<uint8_t> bytes;
      Check(read_icon("gray8.png", &bytes), "pngdec: gray fixture");
      DecodedPng img;
      std::string err;
      Check(DecodePngRgba(bytes.data(), bytes.size(), &img, &err) &&
                img.width == 8 && img.height == 8 &&
                px(img, 0, 0) == (std::array<uint8_t, 4>{0, 0, 0, 255}) &&
                px(img, 7, 7) ==
                    (std::array<uint8_t, 4>{119, 119, 119, 255}),
            "pngdec: gray8 pixels match formula");
    }
    // RGB 8-bit。
    {
      std::vector<uint8_t> bytes;
      Check(read_icon("rgb8.png", &bytes), "pngdec: rgb fixture");
      DecodedPng img;
      std::string err;
      Check(DecodePngRgba(bytes.data(), bytes.size(), &img, &err) &&
                px(img, 7, 7) ==
                    (std::array<uint8_t, 4>{224, 224, 128, 255}),
            "pngdec: rgb8 pixels match formula");
    }
    // 调色板 + tRNS。
    {
      std::vector<uint8_t> bytes;
      Check(read_icon("palette8.png", &bytes), "pngdec: palette fixture");
      DecodedPng img;
      std::string err;
      Check(DecodePngRgba(bytes.data(), bytes.size(), &img, &err) &&
                px(img, 0, 0) == (std::array<uint8_t, 4>{255, 0, 0, 255}) &&
                px(img, 1, 0) == (std::array<uint8_t, 4>{0, 255, 0, 128}) &&
                px(img, 2, 0) == (std::array<uint8_t, 4>{0, 0, 255, 0}),
            "pngdec: palette + tRNS pixels match");
    }
    // 灰度 + alpha。
    {
      std::vector<uint8_t> bytes;
      Check(read_icon("grayalpha8.png", &bytes), "pngdec: grayalpha");
      DecodedPng img;
      std::string err;
      Check(DecodePngRgba(bytes.data(), bytes.size(), &img, &err) &&
                px(img, 7, 7) ==
                    (std::array<uint8_t, 4>{224, 224, 224, 224}),
            "pngdec: grayalpha pixels match formula");
    }
    // 自定义图标：192 母版 → 五密度，xxxhdpi 即母版像素。
    {
      std::vector<uint8_t> master;
      Check(read_icon("master192.png", &master), "icon: master reads");
      Diagnostics d;
      std::vector<IconFile> icons = GenerateCustomIcon(master, d);
      Check(icons.size() == 5 && !d.has_errors(),
            "icon: 192 master yields 5 densities");
      const int kSizes[5] = {48, 72, 96, 144, 192};
      const char* kNames[5] = {"mdpi", "hdpi", "xhdpi", "xxhdpi",
                               "xxxhdpi"};
      bool ok = icons.size() == 5;
      for (int i = 0; ok && i < 5; ++i) {
        ok = icons[i].path == std::string("mipmap-") + kNames[i] +
                                "/ic_launcher.png";
        DecodedPng img;
        std::string err;
        ok = ok && DecodePngRgba(icons[i].png.data(), icons[i].png.size(),
                                  &img, &err) &&
             img.width == kSizes[i] && img.height == kSizes[i];
      }
      Check(ok, "icon: 5 densities have right paths + sizes");
      // xxxhdpi 逐像素等于母版（不重采样）。
      DecodedPng master_img, xxx_img;
      std::string e1, e2;
      Check(DecodePngRgba(master.data(), master.size(), &master_img, &e1) &&
                DecodePngRgba(icons[4].png.data(), icons[4].png.size(),
                              &xxx_img, &e2) &&
                master_img.rgba == xxx_img.rgba,
            "icon: xxxhdpi pixels equal master");
      // 下采样正确性：左上象限纯色 (200,30,40) 在 48 档仍为纯色；
      // 右下象限渐变在 48 档中心附近取到中间值。
      DecodedPng mdpi;
      std::string e3;
      Check(DecodePngRgba(icons[0].png.data(), icons[0].png.size(), &mdpi,
                           &e3) &&
                px(mdpi, 0, 0) ==
                    (std::array<uint8_t, 4>{200, 30, 40, 255}) &&
                px(mdpi, 47, 47)[0] > 100 && px(mdpi, 47, 47)[0] < 200,
            "icon: downsample keeps quadrant color, gradients blend");
      // 确定性：同母版两次输出逐字节同。
      Diagnostics d2;
      std::vector<IconFile> again = GenerateCustomIcon(master, d2);
      bool same = again.size() == icons.size();
      for (size_t i = 0; same && i < icons.size(); ++i)
        same = again[i].png == icons[i].png;
      Check(same, "icon: deterministic across calls");
    }
    // MFT-352：四种非法各一例 + 隔行/位深。
    {
      std::vector<uint8_t> bad;
      Diagnostics d;
      Check(read_icon("notpng.bin", &bad) &&
                GenerateCustomIcon(bad, d).empty() && HasCode(d, "MFT-352"),
            "icon: non-PNG -> MFT-352");
      Diagnostics d2;
      Check(read_icon("nonsquare.png", &bad) &&
                GenerateCustomIcon(bad, d2).empty() &&
                HasCode(d2, "MFT-352"),
            "icon: non-square -> MFT-352");
      Diagnostics d3;
      Check(read_icon("small100.png", &bad) &&
                GenerateCustomIcon(bad, d3).empty() &&
                HasCode(d3, "MFT-352"),
            "icon: side < 192 -> MFT-352");
      Diagnostics d4;
      Check(read_icon("interlaced.png", &bad) &&
                GenerateCustomIcon(bad, d4).empty() &&
                HasCode(d4, "MFT-352"),
            "icon: interlaced Adam7 -> MFT-352");
      Diagnostics d5;
      Check(read_icon("depth16.png", &bad) &&
                GenerateCustomIcon(bad, d5).empty() &&
                HasCode(d5, "MFT-352"),
            "icon: 16-bit -> MFT-352");
    }
  }

  // 30. ZIP 交付层对齐 + arsc string/app_name（D-INT-128，图标修法
  // 后续）：清单 STORED + 4 字节对齐；arsc/PNG STORED + 4 字节对齐；
  // .so/dex STORED + 16K 对齐（默认 page_size 16384，zipalign -f
  // 16384 口径；v1 签名重组后仍保持）。真包 + 自验。
  {
    ManifestDecl decl;
    decl.package_name = "com.example.test";
    decl.label = "测试";
    decl.min_sdk = 26;
    decl.target_sdk = 35;
    decl.capabilities = {"notify"};
    decl.so_name = "app";
    decl.has_code = true;  // C9（MFT-342）：给 dex 时须 hasCode。
    Diagnostics db;
    std::vector<uint8_t> axml =
        generate_manifest_axml(decl, IconBindings(), db);
    Check(!axml.empty() && !db.has_errors(), "d122: manifest generates");
    std::vector<uint8_t> dex =
        MakeTestDex("com/example/test/TieDirectActivity", "");
    Check(!dex.empty(), "d122: test dex emits");
    SharedLibrary so;
    so.bytes = seam_so;
    Diagnostics dp;
    Packaging packaging(so, decl, axml, dp);
    SigningConfig signing;
    signing.project_dir = tmp.string();
    signing.key_bits = 1024;
    packaging.set_signing_config(signing);
    packaging.set_dex_bytes(dex);
    packaging.set_resources_arsc(IconArsc());
    packaging.set_resource_pool(IconPool());
    ApkFile apk = packaging.build_apk();
    Check(!apk.bytes.empty() && !dp.has_errors(),
          "d122: build_apk with arsc + dex succeeds");
    if (!apk.bytes.empty()) {
      Diagnostics dg;
      ZipCentralDirectory cd;
      Check(parse_zip_central(apk.bytes, &cd, dg), "d122: apk parses");
      auto find = [&](const std::string& n) -> const ZipCentralEntry* {
        for (const auto& e : cd.entries)
          if (e.name == n) return &e;
        return nullptr;
      };
      const ZipCentralEntry* mf = find("AndroidManifest.xml");
      const ZipCentralEntry* ar = find("resources.arsc");
      const ZipCentralEntry* so_e = find("lib/arm64-v8a/libapp.so");
      const ZipCentralEntry* dx = find("classes.dex");
      Check(mf != nullptr && mf->method == 0 && mf->data_offset % 4 == 0,
            "d122: manifest STORED, data offset %4==0");
      Check(ar != nullptr && ar->method == 0 && ar->data_offset % 4 == 0,
            "d122: arsc STORED, data offset %4==0");
      bool png_ok = true;
      for (const auto& e : cd.entries)
        if (e.name.rfind("res/mipmap-", 0) == 0 &&
            (e.method != 0 || e.data_offset % 4 != 0))
          png_ok = false;
      Check(png_ok, "d122: icon PNGs STORED, data offsets %4==0");
      Check(so_e != nullptr && so_e->method == 0 &&
                so_e->data_offset % 16384 == 0,
            "d122: .so STORED, data offset %16384==0 (signed APK)");
      Check(dx != nullptr && dx->method == 0 &&
                dx->data_offset % 16384 == 0,
            "d122: dex STORED, data offset %16384==0 (signed APK)");
      // 签名后包内 arsc 仍含 string/app_name 行（值即 label）。
      size_t arsc_off = FindStoredEntryData(apk.bytes, "resources.arsc");
      bool arsc_ok = false;
      if (arsc_off != SIZE_MAX && ar != nullptr) {
        std::vector<uint8_t> arsc_bytes(
            apk.bytes.begin() + arsc_off,
            apk.bytes.begin() + arsc_off + ar->uncompressed_size);
        std::string pkg;
        std::vector<ArscEntry> rows;
        if (ParseResourcesArsc(arsc_bytes, &pkg, &rows) &&
            pkg == "com.example.test" && rows.size() == 6) {
          const ArscEntry& s = rows[5];
          arsc_ok = s.id == 0x7f020000u && s.type == "string" &&
                    s.name == "app_name" && s.density == 0 &&
                    s.file == "测试" && s.spec_flags == 0x0;
        }
      }
      Check(arsc_ok, "d122: signed APK arsc has string/app_name row");
      Diagnostics dv;
      VerifyResult vr = verify_apk_bytes(apk.bytes, dv);
      Check(vr.ok && vr.items.size() == 11,
            "d122: self-verify V-S1..V-S11 pass");
    }
    // 清单往返：activity 补 label，值与应用 label 相同。
    {
      AxmlElement root;
      Diagnostics dr;
      Check(read_axml(axml, &root, dr), "d122: manifest parses back");
      // 根元素子节点含 uses-permission 与 application，用名字找
      // application，不钉死下标。
      const AxmlElement* app_p = nullptr;
      for (const auto& c : root.children)
        if (c.name == "application") app_p = &c;
      bool act_label_ok = false;
      if (app_p != nullptr && !app_p->children.empty()) {
        const AxmlElement& act = app_p->children[0];
        act_label_ok =
            act.name == "activity" &&
            act.attr_value(kAndroidNamespace, "label") == "测试" &&
            app_p->attr_value(kAndroidNamespace, "label") == "测试";
      }
      Check(act_label_ok, "d122: activity label == app label (round-trip)");
    }
  }

  printf("packaging: %d/%d passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
