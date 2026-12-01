// ir_printer.h -- .tir text dump (STAGE1-DESIGN.md §3.6).
#pragma once

#include <string>

#include "ir.h"

namespace tiedirect {

// One instruction per line: `%tN: <type> = <mnemonic> <operands>; @file:line:col`
// Call lines carry the full signature. Deterministic ordering.
std::string print_ir(const IrModule& module);

}  // namespace tiedirect
