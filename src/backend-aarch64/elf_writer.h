// ELF64 little-endian AArch64 relocatable object writer
// (STAGE1-DESIGN.md §4.3). Self-contained: no libelf dependency, the
// section headers, symbol table, string tables and RELA sections are
// built by hand from the ELF64 spec.
//
// The writer takes caller-assembled sections and symbols and produces a
// complete ET_REL .o: ELF header, section contents (aligned), .rela.*
// sections, .symtab, .strtab, .shstrtab, section header table.
//
// Relocations reference symbols by name (defined or undefined) or, when
// `symbol` is empty, the section symbol of `section` (with `addend`).
// Symbol table order follows the ELF rule: all local symbols first,
// then globals; sh_info is the first global's index.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tiedirect {

// R_AARCH64_* relocation numbers (elf.h). The backend needs CALL26,
// ADR_PREL_PG_HI21 and ADD_ABS_LO12_NC per the task; ABS64 (vtable
// entries, DW_AT_low_pc, .debug_line set_address) and PREL64 (.eh_frame
// FDE initial_location) are emitted too.
//
// L-5 (S4-L-3 扩展，13 种)：预编 td_runtime.o（NDK clang）另用六种
// ADRP 配对下半段（附录 C.6）：LDST8/32/64/128_ABS_LO12_NC（ADRP 后
// LDR/STR 的低 12 位）与 ADR_GOT_PAGE / LD64_GOT_LO12_NC（取 GOT 槽
// 地址的 ADR + LDR 对）。TLSDESC 族（562–569）不在范围，仍报 PKG-436。
inline constexpr uint32_t kRelocAbs64 = 257;
inline constexpr uint32_t kRelocPrel64 = 260;
inline constexpr uint32_t kRelocPrel32 = 261;
inline constexpr uint32_t kRelocAdrPrelPgHi21 = 275;
inline constexpr uint32_t kRelocAddAbsLo12Nc = 277;
inline constexpr uint32_t kRelocJump26 = 282;  // B to a named symbol
inline constexpr uint32_t kRelocCall26 = 283;
// L-5: ADRP-pair lower halves (NDK td_runtime.o, design App. C.6).
inline constexpr uint32_t kRelocLdst8AbsLo12Nc = 278;   // LDRB/STRB
inline constexpr uint32_t kRelocLdst32AbsLo12Nc = 285;  // LDR/STR W
inline constexpr uint32_t kRelocLdst64AbsLo12Nc = 286;  // LDR/STR X
inline constexpr uint32_t kRelocLdst128AbsLo12Nc = 299;  // LDR/STR Q
inline constexpr uint32_t kRelocAdrGotPage = 311;  // ADRP to a GOT slot
inline constexpr uint32_t kRelocLd64GotLo12Nc = 312;  // LDR X from GOT

// One RELA relocation entry applying to a section's bytes.
struct Reloc {
  uint32_t offset = 0;       // byte offset within the target section
  uint32_t type = 0;         // R_AARCH64_* number
  std::string symbol;        // symbol name; empty => section symbol
  std::string section;       // target section name when symbol is empty
  int64_t addend = 0;        // explicit RELA addend
};

// ELF section type numbers (subset).
inline constexpr uint32_t kShtNull = 0;
inline constexpr uint32_t kShtProgbits = 1;
inline constexpr uint32_t kShtSymtab = 2;
inline constexpr uint32_t kShtStrtab = 3;
inline constexpr uint32_t kShtRela = 4;
inline constexpr uint32_t kShtNobits = 8;

// ELF section flag bits.
inline constexpr uint64_t kShfWrite = 0x1;
inline constexpr uint64_t kShfAlloc = 0x2;
inline constexpr uint64_t kShfExecinstr = 0x4;

// Symbol bindings / types.
inline constexpr uint8_t kStbLocal = 0;
inline constexpr uint8_t kStbGlobal = 1;
inline constexpr uint8_t kSttNotype = 0;
inline constexpr uint8_t kSttObject = 1;
inline constexpr uint8_t kSttFunc = 2;
inline constexpr uint8_t kSttSection = 3;

struct ElfSection {
  std::string name;
  uint32_t type = kShtProgbits;
  uint64_t flags = 0;
  uint64_t align = 1;
  std::vector<uint8_t> data;
  std::vector<Reloc> relocs;  // relocations applying to this section
  bool is_nobits = false;     // SHT_NOBITS: occupies no file bytes (.bss)
  uint64_t nobits_size = 0;   // section size when is_nobits (data unused)
};

struct ElfSymbol {
  std::string name;
  uint8_t bind = kStbLocal;
  uint8_t type = kSttNotype;
  // Section this symbol lives in; empty = SHN_UNDEF (undefined symbol).
  std::string section;
  uint64_t value = 0;  // offset within its section
  uint64_t size = 0;
  uint8_t other = 0;  // st_other: symbol visibility (STV_* low 2 bits);
                      // 0 = DEFAULT. L-8: the self-linker tests hand-craft
                      // HIDDEN (2) symbols with this.
};

// Assemble a complete ET_REL AArch64 .o. Section order in the output
// follows the input order; .rela.*, .symtab, .strtab and .shstrtab are
// appended by the writer. Section symbols are created automatically for
// every section (needed as relocation targets).
std::vector<uint8_t> write_elf_object(const std::vector<ElfSection>& sections,
                                      const std::vector<ElfSymbol>& symbols);

}  // namespace tiedirect
