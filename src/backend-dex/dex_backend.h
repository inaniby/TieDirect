// Direct DEX backend, stage 2: real implementation
// (STAGE2-DESIGN.md §1.2.1). `DexBackend::emit_dex()` builds the carrier
// classes from the IR event table, emits one dex 038 file (with a
// pre-write self-check), and runs the independent verifier over the
// bytes before returning them. No carrier classes (e.g. the greeting
// program) yields an empty DexFile, not an error. The stage-1 stub
// (dex_stub.cpp, TD-N-401) is gone.
#pragma once

#include <cstdint>
#include <vector>

#include "common/carrier_kind.h"   // D-INT-80：CarrierKind
#include "common/diagnostics.h"  // Diagnostics (was transitively via provisional sema/ast.h; D-INT-6)
#include "backend-dex/carrier_templates.h"  // CarrierSet (carriers() accessor)
#include "backend-dex/dex_cache.h"         // DexCacheStats (cache_stats())
#include "backend-dex/multidex.h"          // MultidexOptions, DexPartition
#include "ir/ir.h"
#include "packaging/artifact.h"  // canonical DexFile (D-INT-8, same as ObjectFile)

namespace tiedirect {

class BindingTable;  // forward-declared (see aarch64_backend.h, D-BE-5)

class DexBackend {
 public:
  DexBackend(const IrModule& ir, const BindingTable* bindings,
             Diagnostics& diags);
  // S2: single dex 038 + reference counters (over 65,536 is an error);
  // empty DexFile when the program needs no carrier classes.
  DexFile emit_dex();

  // W7 (multidex, 设计 §5): emit one DexFile per dex partition.
  // Under the limit this is exactly emit_dex() (one file); over the
  // limit it splits (unless no_multidex, which keeps the TD-D-102/103
  // error). Empty vector on error; empty DexFile per dex is impossible
  // (a dex with no classes is never emitted). Each file is
  // independently verified (verify_dex_bytes) before return.
  std::vector<DexFile> emit_dexes();
  // Multidex options (default: split on overflow, no keep file).
  void set_multidex_options(const MultidexOptions& opts) {
    multidex_opts_ = opts;
  }
  // DEX class-level cache dir (default empty = disabled). The driver
  // passes <project>/.tie/dex-cache; tests pass a temp dir.
  void set_cache_dir(const std::string& dir) { cache_dir_ = dir; }

  // App package for carrier classes (stage 2, §2.2): the APK package.
  // The driver passes the project-config package (cfg.package), the
  // single source; when unset, emit_dex() falls back to
  // IrModule.module_name (first file's package).
  void set_package(const std::string& package) { package_ = package; }
  // Stage 3 (W9, §7.3): a statically-declared receiver (see
  // collect_static_receivers in manifest_gen.h) needs TieDirectReceiver
  // in the DEX even when the IR never asks for it. The driver sets
  // this before emit_dex()/emit_dexes(); default false.
  void set_static_receiver(bool v) { static_receiver_ = v; }
  // D-INT-80：载体种类与 .so 名（驱动层在 emit_dex 前设定）。种类
  // 决定载体父类与 onCreate 形态；.so 名是 System.loadLibrary 要的
  // ASCII 名（与清单 lib_name 的值相同），Activity 模式下由生成的
  // onCreate 用 const-string 载入。默认 native / 空。
  void set_carrier_kind(CarrierKind kind) { carrier_kind_ = kind; }
  void set_so_name(const std::string& so_name) { so_name_ = so_name; }
  // D-INT-95：debug 构建（默认 true，与 CLI 默认一致）。false = 正式版
  // 构建（--release）：不生成 debug 标识（Activity 载体的
  // setupDebugSurface 方法与 onCreate 里的调用均不生成，DEX 里不含
  // "debug" 字符串）。驱动层在 emit_dex 前设定。
  void set_debug_build(bool debug_build) { debug_build_ = debug_build; }
  // CarrierSet built by the last emit_dex() call (empty before it).
  const CarrierSet& carriers() const { return carriers_; }
  // Last multidex partition (empty before emit_dexes(), single entry
  // after a single-dex emit_dexes()). Exposed for driver verbose lines.
  const DexPartition& partition() const { return partition_; }
  // Last DEX cache stats (emit_dexes() only; zero when cache disabled).
  const DexCacheStats& cache_stats() const { return cache_stats_; }

 private:
  const IrModule& ir_;
  const BindingTable* bindings_;
  Diagnostics& diags_;
  std::string package_;
  bool static_receiver_ = false;  // stage 3 (W9): static <receiver>
  CarrierKind carrier_kind_ = CarrierKind::kNative;  // D-INT-80
  std::string so_name_;                             // D-INT-80
  bool debug_build_ = true;  // D-INT-95：debug 构建（默认 true）
  CarrierSet carriers_;
  MultidexOptions multidex_opts_;
  std::string cache_dir_;
  DexPartition partition_;
  DexCacheStats cache_stats_;
};

}  // namespace tiedirect
