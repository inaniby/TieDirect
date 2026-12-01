// hir_printer.h -- HIR text dump (tests / debugging).
// Format (stable, deterministic):
//   ; module <name>
//   ; file <id> = <path>
//   ; string <id> = "<utf8>"
//   class <qualified> [: <base>] {
//     field <name>: <type>
//     event <name> #<n> (<params>) -> <ret>
//     func <qualified>(<params>) -> <ret> [; @f:l:c]
//       <stmt> ...
//   }
#pragma once

#include <string>

#include "hir.h"

namespace tiedirect {

std::string print_hir(const HirModule& module);

}  // namespace tiedirect
