// ir_verify.h -- verify_ir (STAGE1-DESIGN.md §3.7).
#pragma once

#include "binding/binding_table.h"  // BindingTable (optional, stage-3 W4)
#include "common/diagnostics.h"  // Diagnostics
#include "ir.h"

namespace tiedirect {

// Runs the seven §3.7 checks. Returns false (with TD-I-101 / TD-I-103
// diagnostics) when the IR must not be delivered to the backend.
//
// Stage-3 W4: an optional binding table lets the subtype check walk
// Java super chains and interfaces transitively (W3 deviation 8);
// without it (tests) the verifier keeps the old direct-match behaviour.
bool verify_ir(const IrModule& module, Diagnostics& diags,
               const BindingTable* bindings = nullptr);

}  // namespace tiedirect
