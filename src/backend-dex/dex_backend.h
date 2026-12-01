// Direct DEX backend, stage 1: stub only (STAGE1-DESIGN.md §1.2.8).
// `DexBackend::emit_dex()` reports "DEX 后端第 2 阶段交付，暂不支持"
// and returns an empty DexFile. The stage-1 `build-apk` contains no
// .dex and this stub never leaves an empty-DEX placeholder behind.
// Stage 2 adds: dex_backend.* (driver), dex_emit.* (layout + self-check),
// dex_verify.* (independent verifier), dex_debug.* (debug_info_item),
// carrier_templates.* (callback carrier classes).
#pragma once

#include <cstdint>
#include <vector>

#include "common/diagnostics.h"  // Diagnostics (was transitively via provisional sema/ast.h; D-INT-6)
#include "ir/ir.h"
#include "packaging/artifact.h"  // canonical DexFile (D-INT-8, same as ObjectFile)

namespace tiedirect {

class BindingTable;  // forward-declared (see aarch64_backend.h, D-BE-5)

class DexBackend {
 public:
  DexBackend(const IrModule& ir, const BindingTable* bindings,
             Diagnostics& diags);
  // S1 stub: reports TD-N-401 and returns an empty DexFile.
  // S2: single DEX + reference counters (over 65,536 is an error).
  DexFile emit_dex();

 private:
  const IrModule& ir_;
  const BindingTable* bindings_;
  Diagnostics& diags_;
};

}  // namespace tiedirect
