// Direct DEX backend, stage 1: stub only (§1.2.8).
#include "backend-dex/dex_backend.h"

namespace tiedirect {

DexBackend::DexBackend(const IrModule& ir, const BindingTable* bindings,
                       Diagnostics& diags)
    : ir_(ir), bindings_(bindings), diags_(diags) {}

DexFile DexBackend::emit_dex() {
  (void)ir_;
  (void)bindings_;
  Diagnostic d;
  d.level = Diagnostic::Level::Error;
  d.code = "TD-N-401";
  d.message = "暂不支持：DEX 后端第 2 阶段交付";
  diags_.report(d);
  return DexFile{};
}

}  // namespace tiedirect
