// APK assembly pipeline (design §6.5).
#include "packaging/packaging.h"

#include <sys/stat.h>

#include <cstdio>
#include <filesystem>

#include "common/crypto.h"
#include "manifest/manifest_check.h"
#include "packaging/apk_verify.h"
#include "packaging/diag_util.h"
#include "packaging/linker.h"
#include "packaging/signer.h"
#include "packaging/zip_writer.h"

namespace tiedirect {
namespace {
using namespace packaging_detail;
namespace fs = std::filesystem;

}  // namespace

Packaging::Packaging(const SharedLibrary& so, const ManifestDecl& decl,
                     const std::vector<uint8_t>& manifest_axml,
                     Diagnostics& diags)
    : so_(so), decl_(decl), manifest_axml_(manifest_axml), diags_(diags) {}

ApkFile Packaging::build_apk() {
  ApkFile empty;
  if (page_size_ != 4096 && page_size_ != 16384) {
    ReportError(diags_, "PKG-403",
                "--page-size 只支持 4096 或 16384");
    return empty;
  }
  if (so_.bytes.empty()) {
    ReportError(diags_, "PKG-432", "缺少主 .so（未链接或链接失败）");
    return empty;
  }
  if (elf_machine(so_.bytes) != 183) {
    ReportError(diags_, "PKG-432", "主 .so 不是 AArch64 ELF");
    return empty;
  }
  if (!elf_has_symbol(so_.bytes, "ANativeActivity_onCreate")) {
    ReportError(diags_, "PKG-432",
                "主 .so 缺少根符号 ANativeActivity_onCreate");
    return empty;
  }

  // ---- Manifest checks C1..C9 (merged set + generated AXML) ----
  ManifestCheckInput input;
  input.decl = &decl_;
  input.manifest_axml = &manifest_axml_;
  input.main_so_present = true;
  input.main_so_machine = elf_machine(so_.bytes);
  input.expected_abi = abi_;
  input.has_dex = !dex_files_.empty();  // C9: consistency with hasCode
  // Stage 2 (W7 integration): C4/C5 inputs, set by the driver via the
  // setters (unset = skip, never a silent pass).
  input.bindings = bindings_;
  input.dex_classes = dex_classes_;
  input.dex_classes_known = dex_classes_known_;
  input.project_classes = project_classes_;
  ManifestCheckResult checks = run_manifest_checks(input, diags_);
  if (!checks.ok) return empty;

  // ---- ZIP assembly ----
  std::string so_name = decl_.effective_so_name();
  std::vector<ZipEntrySpec> entries;
  entries.push_back(ZipEntrySpec{"AndroidManifest.xml", manifest_axml_, 8, 1});
  entries.push_back(ZipEntrySpec{"lib/" + abi_ + "/lib" + so_name + ".so",
                                 so_.bytes, 0, page_size_});
  // Stage 2: classes.dex (STORED, 4-byte aligned; zip_writer aligns
  // by name too). Empty dex_files_ means no entry at all.
  // W7: multidex — classes.dex, classes2.dex, ... in order, each
  // STORED + 4-byte aligned, immediately after the .so (design §5.4
  // order; res/ entries, when W8 adds them, go before the .so).
  for (size_t i = 0; i < dex_files_.size(); ++i) {
    if (dex_files_[i].empty()) continue;
    std::string name =
        i == 0 ? "classes.dex" : "classes" + std::to_string(i + 1) + ".dex";
    entries.push_back(ZipEntrySpec{name, dex_files_[i], 0, 4});
  }
  std::vector<uint8_t> unsigned_zip;
  if (!assemble_zip(entries, &unsigned_zip, diags_)) return empty;

  // ---- Signing key (skipped entirely for --no-sign, S2-N29: no key
  // is loaded or generated, so an unsigned build never creates a
  // debug keystore) ----
  std::vector<uint8_t> apk;
  if (!signing_.sign) {
    apk = unsigned_zip;
  } else {
    RsaKeyPair key;
    if (signing_.release) {
      if (signing_.keystore_path.empty() || signing_.key_alias.empty()) {
        ReportError(diags_, "PKG-421",
                    "release 打包须指定 --keystore 与 --key-alias，"
                    "编译器绝不代造 release 密钥");
        return empty;
      }
      if (!load_keystore(signing_.keystore_path, signing_.password, &key,
                         diags_))
        return empty;
      key.alias = signing_.key_alias;
      if (key.bits < 1024) {
        ReportError(diags_, "PKG-422", "密钥长度不足（须 >= 1024 位）");
        return empty;
      }
    } else {
      std::string dir = signing_.project_dir.empty()
                            ? "."
                            : signing_.project_dir;
      fs::path keystore = fs::path(dir) / ".tie" / "debug.keystore";
      if (fs::exists(keystore)) {
        if (!load_keystore(keystore.string(), "", &key, diags_)) return empty;
      } else {
        if (!generate_rsa_key(signing_.key_bits, "tie-debug",
                              "CN=TieDirect Debug, O=TieDirect", &key,
                              diags_))
          return empty;
        std::error_code ec;
        fs::create_directories(keystore.parent_path(), ec);
        if (!save_keystore(keystore.string(), key, "", diags_)) return empty;
        ReportWarning(diags_, "PKG-490",
                      "已生成调试密钥: " + keystore.string() +
                          "（指纹前 16 位 " +
                          key_fingerprint_hex(key).substr(0, 16) + "）");
      }
    }

    // ---- Sign v1+v2+v3 ----
    apk = sign_apk(unsigned_zip, key, diags_);
    if (apk.empty()) return empty;
  }

  // ---- In-memory self-verify (V-S1..V-S8) ----
  // An unsigned APK skips V-S1..V-S3 (S2-N29); the other items must
  // still pass.
  VerifyResult verified = verify_apk_bytes(apk, diags_);
  if (!verified.ok) return empty;

  ApkFile out;
  out.bytes = std::move(apk);
  out.sha256 = sha256_hex(out.bytes.data(), out.bytes.size());
  return out;
}

}  // namespace tiedirect
