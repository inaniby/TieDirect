// DWARF debug info + .eh_frame emission (STAGE1-DESIGN.md §4.3).
//
// Stage-1 scope (C-N37): .debug_line is a real line program (one row per
// emitted instruction whose source location differs from the previous
// row; locations come only from IR nodes, §3.5); .debug_info is the
// minimal set (one compile-unit DIE + one DW_TAG_subprogram DIE per
// function, no variable/type DIEs -- those land in stage 2); .eh_frame
// is one CIE + one FDE per function with CFI describing the actual
// prologue (stp/mov/sub), so unwinders see a correct frame.
//
// Format choices, verified against aarch64-linux-gnu-gcc output:
//  * DWARF version 4 (32-bit), address size 8.
//  * DW_AT_low_pc uses R_AARCH64_ABS64 against the function's section.
//  * .debug_line DW_LNE_set_address uses R_AARCH64_ABS64 per function
//    (required because functions live in separate .text.* sections).
//  * .eh_frame CIE is version 1, augmentation "zR", code align 4, data
//    align -8, return register 30, augmentation data 0x1b
//    (DW_EH_PE_pcrel | DW_EH_PE_sdata4); FDE initial_location is 4 bytes
//    with R_AARCH64_PREL32, address_range 4 bytes.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "ir/ir.h"
#include "backend-aarch64/elf_writer.h"

namespace tiedirect {

// One line-program row (a code offset and the IR location it came from).
struct DwarfLineRow {
  uint32_t offset = 0;  // byte offset in the function's code
  SourceRange loc;      // IR source location (§3.5; line is 1-based)
};

struct DwarfFunction {
  std::string name;          // subprogram name (qualified IR name)
  std::string section_name;  // its .text.<mangled> section (reloc target)
  uint32_t code_size = 0;
  uint32_t decl_file = 0;  // DWARF file index (1-based); 0 = unknown
  uint32_t decl_line = 0;
  bool is_external = false;
  bool has_frame = false;  // true when the function has an FP/LR prologue
  uint32_t frame_size = 0;  // bytes subtracted from sp in the prologue
  std::vector<DwarfLineRow> lines;  // in emission order
};

struct DwarfInput {
  std::string module_name;
  std::string producer = "TieDirect 0.1-stage1";
  // IR file_id -> path (index 0 = first file; DWARF file index is
  // file_id + 1 because DWARF4 file numbering starts at 1).
  std::vector<std::string> files;
  std::vector<DwarfFunction> functions;
};

struct DwarfOutput {
  std::vector<uint8_t> debug_line;
  std::vector<uint8_t> debug_info;
  std::vector<uint8_t> debug_abbrev;
  std::vector<uint8_t> eh_frame;
  // Relocations, as offsets within the section they apply to.
  std::vector<Reloc> debug_line_relocs;  // DW_LNE_set_address (ABS64)
  std::vector<Reloc> debug_info_relocs;  // DW_AT_low_pc (ABS64)
  std::vector<Reloc> eh_frame_relocs;    // FDE initial_location (PREL32)
};

// Build .debug_line / .debug_info / .debug_abbrev / .eh_frame for one
// compilation unit. No relocations are applied here; the caller attaches
// the returned relocs to the matching ElfSections.
DwarfOutput build_dwarf(const DwarfInput& input);

}  // namespace tiedirect
