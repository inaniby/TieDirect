// ir_verify.h -- verify_ir (STAGE1-DESIGN.md §3.7).
#pragma once

#include "common/diagnostics.h"  // Diagnostics
#include "ir.h"

namespace tiedirect {

// Runs the seven §3.7 checks. Returns false (with TD-I-101 / TD-I-103
// diagnostics) when the IR must not be delivered to the backend.
bool verify_ir(const IrModule& module, Diagnostics& diags);

}  // namespace tiedirect
