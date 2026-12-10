// APK assembly (design §6.5, §1.2.11): .so + Manifest -> ZIP -> sign
// (v1+v2+v3) -> in-memory self-verify -> ApkFile. Stage 2 writes
// classes.dex only when set_dex_bytes() was given non-empty bytes
// (and never writes an empty classes.dex).
//
// Signing configuration is set via setters before build_apk():
//   - debug key: auto-generated on first use, reused from
//     <project_dir>/.tie/debug.keystore (mode 0600). Never auto-made
//     for release builds.
//   - release: set_keystore(path, alias, password_file or env
//     TIECC_KEYSTORE_PASSWORD); missing keystore -> PKG-421.
//   - key password is read from a file (<=0600, else PKG-491 warning)
//     or the TIECC_KEYSTORE_PASSWORD environment variable, never from
//     a plaintext CLI flag (the CLI owns that rule; this class only
//     receives the resolved password).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "binding/binding_table.h"
#include "binding/resource_pool.h"  // D-INT-121: set_resource_pool
#include "common/diagnostics.h"
#include "manifest/manifest_decl.h"
#include "packaging/artifact.h"

namespace tiedirect {

struct SigningConfig {
  bool release = false;       // false = debug key
  bool sign = true;           // false = --no-sign: skip v1+v2+v3 (S2-N29)
  std::string keystore_path;  // release only
  std::string key_alias;      // release only
  std::string password;       // resolved by the caller (see header)
  std::string project_dir;    // debug keystore lives here under .tie/
  int key_bits = 2048;
};

class Packaging {
 public:
  Packaging(const SharedLibrary& so, const ManifestDecl& decl,
            const std::vector<uint8_t>& manifest_axml, Diagnostics& diags);

  void set_signing_config(const SigningConfig& config) {
    signing_ = config;
  }
  void set_abi(const std::string& abi) { abi_ = abi; }
  void set_page_size(size_t page_size) { page_size_ = page_size; }
  // Stage 2: DEX bytes for classes.dex (STORED, 4-byte aligned).
  // Empty (the default) means no classes.dex entry at all.
  // W7: multidex — set_dex_files writes classes.dex, classes2.dex,
  // ... in order, each STORED + 4-byte aligned like the main dex
  // (design §5.4 says DEFLATED level 6, but the shipped stage-1/2
  // implementation is STORED for classes.dex; W7 keeps STORED for
  // all dex files so the main dex bytes do not change — see report).
  void set_dex_bytes(std::vector<uint8_t> dex_bytes) {
    dex_files_.clear();
    if (!dex_bytes.empty()) dex_files_.push_back(std::move(dex_bytes));
  }
  void set_dex_files(std::vector<std::vector<uint8_t>> dex_files) {
    dex_files_ = std::move(dex_files);
  }
  // 第 4 阶段图标修法（D-INT-121）：resources.arsc 字节（STORED，
  // 排在 Manifest 之后）。未设置（空）时不写 arsc 条目（旧行为，
  // 供不走图标管线的单测；驱动在 I-4 接线后恒设置）。
  void set_resources_arsc(std::vector<uint8_t> arsc) {
    resources_arsc_ = std::move(arsc);
  }
  // Stage 2 (W7 integration): inputs for manifest self-checks C4/C5.
  // dex_classes are the binary names (slash form) actually present in
  // classes.dex class_defs; the list is authoritative (it comes from
  // the same CarrierSet the DEX was built from), so setting it also
  // marks the list known and C4 runs instead of skipping. An empty
  // list means the DEX authoritatively holds no carrier classes.
  // project_classes are the app's own class names (dotted or slash;
  // C5 normalizes). bindings is borrowed: the caller must keep it
  // alive through build_apk() (C5 skips when null).
  // D-INT-121: the res/ file source is a SEPARATE input from the C5
  // bindings — set_resource_pool wires the pool whose PackagedResFiles
  // are written (app icon + library res/), while set_bindings wires
  // the C5 class table. They are usually the same pool (the driver
  // sets both from one BindingTable), but a caller that only needs
  // res/ files (e.g. a test that exercises the C4/C5 skip contract)
  // must be able to set the pool WITHOUT enabling C5: setting
  // bindings alone would make C5 run against a class table that was
  // never wired and fail with false MFT-341s.
  void set_resource_pool(std::shared_ptr<ResourcePool> pool) {
    resource_pool_ = std::move(pool);
  }
  void set_dex_classes(std::vector<std::string> dex_classes) {
    dex_classes_ = std::move(dex_classes);
    dex_classes_known_ = true;
  }
  void set_project_classes(std::vector<std::string> project_classes) {
    project_classes_ = std::move(project_classes);
  }
  void set_bindings(const BindingTable* bindings) { bindings_ = bindings; }
  // D-INT-80: the .so root symbol the PKG-432 check looks for follows
  // the carrier — "ANativeActivity_onCreate" in native mode, the JNI
  // entry (Java_<pkg>_TieDirectActivity_nativeOnActivityCreate) in
  // Activity mode. Default is the native name.
  void set_entry_symbol(std::string entry_symbol) {
    entry_symbol_ = std::move(entry_symbol);
  }

  // Full pipeline. Returns an empty ApkFile (bytes empty) + diagnostic
  // on any failure; nothing is written to disk by this class.
  ApkFile build_apk();

 private:
  SharedLibrary so_;
  ManifestDecl decl_;
  std::vector<uint8_t> manifest_axml_;
  Diagnostics& diags_;
  SigningConfig signing_;
  std::string abi_ = "arm64-v8a";
  // D-INT-128（2026-12-10）：默认 16384，.so/dex 的 ZIP 内偏移做
  // 16K 对齐（zipalign -f 16384 口径）。--page-size 可显式选 4096。
  size_t page_size_ = 16384;
  // W7: dex files in ZIP order (dex_files_[0] = classes.dex).
  std::vector<std::vector<uint8_t>> dex_files_;
  // D-INT-121: resources.arsc bytes (empty = no entry, legacy).
  std::vector<uint8_t> resources_arsc_;
  // Stage 2 (W7 integration): C4/C5 inputs, see the setters above.
  std::vector<std::string> dex_classes_;
  bool dex_classes_known_ = false;
  std::vector<std::string> project_classes_;
  const BindingTable* bindings_ = nullptr;
  // D-INT-121: res/ file source (see set_resource_pool). Borrowed
  // shared ownership: the caller keeps the pool alive through
  // build_apk() (the driver holds it via the BindingTable).
  std::shared_ptr<ResourcePool> resource_pool_;
  // D-INT-80: root symbol for the PKG-432 check (see set_entry_symbol).
  std::string entry_symbol_ = "ANativeActivity_onCreate";
};

}  // namespace tiedirect
