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
  if (!elf_has_symbol(so_.bytes, entry_symbol_)) {
    ReportError(diags_, "PKG-432",
                "主 .so 缺少根符号 " + entry_symbol_);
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
  // D-INT-122（图标修法后续，2026-12-10）：清单改 STORED + 4 字节对
  // 齐——与 aapt2 + zipalign 的输出形态一致（此前 DEFLATED 且未对
  // 齐；真机 label/icon 回退的交付层嫌疑之一，见诊断）。
  entries.push_back(ZipEntrySpec{"AndroidManifest.xml", manifest_axml_, 0, 4});
  // D-INT-121（设计 §5.3）：resources.arsc（STORED；ZIP 顺序
  // Manifest 之后、res/ 之前）。未设置时不写（旧行为）。
  // D-INT-122：4 字节对齐（此前 alignment 1，数据偏移 %4=2）。
  if (!resources_arsc_.empty())
    entries.push_back(
        ZipEntrySpec{"resources.arsc", resources_arsc_, 0, 4});
  // W8（设计 §6.3）：res/ 条目（仅已打包库，按 res/ 内路径字典序，
  // DEFLATED——PNG 除外，见下；zip_writer 的 DOS 时间恒为 1980-01-01；
  // 条目名须 ASCII、XML 形态须为二进制 AXML 或源码文本 XML，
  // 否则 PKG-451）。
  // ZIP 顺序由 assemble_zip 按名排（Manifest 0、arsc 1、res/ 2、
  // assets/ 3、lib/ 4、dex 5、META-INF 6），此处插入位置与最终顺序一致。
  // 注：DEFLATED 用 shipped zip 编码器（stored 块的 DEFLATE 格式，
  // 与 Manifest 一致，见 D-C8 同款偏差）。
  if (resource_pool_ != nullptr) {
    for (const ResFileEntry& f : resource_pool_->PackagedResFiles()) {
      std::string entry_name = "res/" + f.path;
      bool ascii = true;
      for (char c : entry_name)
        if (static_cast<unsigned char>(c) > 0x7f) ascii = false;
      if (!ascii) {
        ReportError(diags_, "PKG-451",
                    "资源文件名含非 ASCII 字符: " + entry_name);
        return empty;
      }
      if (f.path.size() > 4 &&
          f.path.compare(f.path.size() - 4, 4, ".xml") == 0) {
        // 二进制 AXML 魔数 03 00 08 00，或源码文本 XML（可带 UTF-8
        // BOM 与前导空白，首个非空白须为 "<?xml"）。
        bool binary_axml =
            f.bytes.size() >= 4 && f.bytes[0] == 0x03 && f.bytes[1] == 0x00 &&
            f.bytes[2] == 0x08 && f.bytes[3] == 0x00;
        size_t p = 0;
        if (f.bytes.size() >= 3 && f.bytes[0] == 0xef &&
            f.bytes[1] == 0xbb && f.bytes[2] == 0xbf)
          p = 3;
        while (p < f.bytes.size() &&
               (f.bytes[p] == ' ' || f.bytes[p] == '\t' ||
                f.bytes[p] == '\n' || f.bytes[p] == '\r'))
          ++p;
        bool text_xml = f.bytes.size() - p >= 5 &&
                        std::string(reinterpret_cast<const char*>(
                                        f.bytes.data() + p),
                                    5) == "<?xml";
        if (!binary_axml && !text_xml) {
          ReportError(diags_, "PKG-451",
                      "资源 XML 既非二进制 AXML 也非源码文本 XML: " +
                          entry_name);
          return empty;
        }
      }
      // D-INT-121（设计 §5.3）：PNG 用 STORED（已是熵编码，再
      // DEFLATE 无收益；与 aapt 对照包一致）；其余 res/ 条目沿用
      // DEFLATED 口径，不动。D-INT-122：STORED 条目 4 字节对齐
      // （此前 alignment 1，3 个 PNG 数据偏移 %4=1/2/3）；DEFLATED
      // 条目不对齐（zipalign 免检压缩条目）。
      uint16_t method = 8;
      if (f.path.size() > 4 &&
          f.path.compare(f.path.size() - 4, 4, ".png") == 0)
        method = 0;
      size_t align = (method == 0) ? 4 : 1;
      entries.push_back(ZipEntrySpec{entry_name, f.bytes, method, align});
    }
  }
  entries.push_back(ZipEntrySpec{"lib/" + abi_ + "/lib" + so_name + ".so",
                                 so_.bytes, 0, page_size_});
  // Stage 2: classes.dex (STORED, page-aligned like the .so —
  // D-INT-122: dex 也按 page_size_ 对齐，此前硬编码 4；zip_writer
  // aligns by name too). Empty dex_files_ means no entry at all.
  // W7: multidex — classes.dex, classes2.dex, ... in order, each
  // STORED + page-aligned, immediately after the .so (design §5.4
  // order; res/ entries added by W8 sit before the .so).
  for (size_t i = 0; i < dex_files_.size(); ++i) {
    if (dex_files_[i].empty()) continue;
    std::string name =
        i == 0 ? "classes.dex" : "classes" + std::to_string(i + 1) + ".dex";
    entries.push_back(ZipEntrySpec{name, dex_files_[i], 0, page_size_});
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

  // ---- In-memory self-verify (V-S1..V-S10) ----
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
