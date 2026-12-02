// 直接 DEX 后端驱动（第 2 阶段，设计 §1.2.1 / §2.1）。
//
// emit_dex()：IR 事件表 + binding_refs → build_carriers() →
// emit_dex_bytes()（写盘前自验 TD-D-114）→ verify_dex_bytes()
// （独立校验 TD-D-115）→ DexFile。任一步失败即返回空 DexFile，
// 诊断已记在 diags 里。
//
// 无载体类时（问候程序：不用权限/广播/返回数据事件）返回空 DexFile
// 且不报错——问候 APK 第 2 段仍无 DEX（设计 §2.1.2）。
// 包名取 IrModule.module_name（= 首文件包名，hir_builder 已填）；
// 驱动接线时也可改调 build_carriers(ir, ManifestDecl, …) 取
// ManifestDecl.package_name（见 carrier_templates.h）。
#include "backend-dex/dex_backend.h"

#include "backend-dex/carrier_templates.h"
#include "backend-dex/dex_cache.h"
#include "backend-dex/dex_emit.h"
#include "backend-dex/dex_verify.h"
#include "backend-dex/multidex.h"

namespace tiedirect {

DexBackend::DexBackend(const IrModule& ir, const BindingTable* bindings,
                       Diagnostics& diags)
    : ir_(ir), bindings_(bindings), diags_(diags) {}

DexFile DexBackend::emit_dex() {
  CarrierSet carriers = build_carriers(
      ir_, package_.empty() ? ir_.module_name : package_, bindings_, diags_);
  carriers_ = carriers;
  if (diags_.has_errors()) return DexFile{};
  if (carriers.classes.empty()) return DexFile{};  // 无载体类 → 无 DEX
  DexEmitStats stats;
  std::vector<uint8_t> bytes =
      emit_dex_bytes(carriers, bindings_, diags_, &stats);
  if (diags_.has_errors() || bytes.empty()) return DexFile{};
  if (!verify_dex_bytes(bytes, diags_)) return DexFile{};
  DexFile out;
  out.bytes = bytes;
  out.method_ref_count = stats.method_ref_count;
  out.field_ref_count = stats.field_ref_count;
  return out;
}

std::vector<DexFile> DexBackend::emit_dexes() {
  CarrierSet carriers = build_carriers(
      ir_, package_.empty() ? ir_.module_name : package_, bindings_, diags_);
  carriers_ = carriers;
  if (diags_.has_errors()) return {};
  if (carriers.classes.empty()) return {};  // 无载体类 → 无 DEX
  DexCache cache(cache_dir_);
  std::vector<DexEmitStats> stats;
  std::vector<std::vector<uint8_t>> files = emit_dex_files(
      carriers, bindings_, multidex_opts_, cache.enabled() ? &cache : nullptr,
      diags_, &stats);
  if (diags_.has_errors() || files.empty()) return {};
  // 独立校验逐 dex 跑；同时记分包结果（单 dex 时 partition 为一箱）。
  std::vector<DexFile> out;
  for (size_t i = 0; i < files.size(); ++i) {
    if (!verify_dex_bytes(files[i], diags_)) return {};
    DexFile f;
    f.bytes = std::move(files[i]);
    f.method_ref_count = stats[i].method_ref_count;
    f.field_ref_count = stats[i].field_ref_count;
    out.push_back(std::move(f));
  }
  if (files.size() == 1) {
    partition_.dexes = {carriers};
    partition_.stats = {{carriers.classes.size(), out[0].method_ref_count,
                         out[0].field_ref_count}};
    partition_.main_dex_classes.clear();
    for (const CarrierClass& c : carriers.classes)
      partition_.main_dex_classes.push_back(c.binary_name);
  } else {
    Diagnostics tmp;
    partition_ = partition_carriers(carriers, multidex_opts_, tmp);
    if (tmp.has_errors()) return {};  // 不应发生：emit 已成功分包
  }
  cache_stats_ = cache.stats();
  return out;
}

}  // namespace tiedirect
