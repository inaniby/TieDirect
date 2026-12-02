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

#include "common/diagnostics.h"  // Diagnostics (was transitively via provisional sema/ast.h; D-INT-6)
#include "backend-dex/carrier_templates.h"  // CarrierSet (carriers() accessor)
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

  // App package for carrier classes (stage 2, §2.2): the APK package.
  // The driver passes the project-config package (cfg.package), the
  // single source; when unset, emit_dex() falls back to
  // IrModule.module_name (first file's package).
  void set_package(const std::string& package) { package_ = package; }
  // CarrierSet built by the last emit_dex() call (empty before it).
  const CarrierSet& carriers() const { return carriers_; }

 private:
  const IrModule& ir_;
  const BindingTable* bindings_;
  Diagnostics& diags_;
  std::string package_;
  CarrierSet carriers_;
};

}  // namespace tiedirect
