// ELF64 little-endian AArch64 relocatable-object reader (S4-L-1).
//
// The full input model for the self-linker (STAGE4-SELF-LINKER-DESIGN.md
// §3.2): every section (name + index — same-named sections are distinct
// by index, never merged), the whole symbol table, and every `.rela.*`
// table. The little-endian readers and the lenient header/section
// iterators are the ones `linker.cpp` used for its check helpers, moved
// here so the self-linker reuses the same decoding; the strict model
// parser (`ParseObject`) is new, following Aster `parseObject`'s
// discipline (single file `aster.cpp`, ~:13174): any out-of-bounds
// table, bad header field or dangling name/reloc reference fails the
// whole object (PKG-431) instead of being skipped.
//
// SHT_NOBITS sections carry a virtual size only (`.bss.*`); SHT_REL
// sections are rejected (AArch64 uses RELA exclusively). SHN_COMMON
// symbols are accepted by the parser and left for L-2 to allocate in
// `.bss` (their `value` is the alignment, `size` the size).
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace tiedirect {
namespace elf_reader {

// Little-endian readers (moved from linker.cpp; shared decoding).
inline uint16_t Rd16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] | (p[1] << 8));
}
inline uint32_t Rd32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}
inline uint64_t Rd64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(p[i]) << (8 * i);
  return v;
}

// Section-header table (subset of the ELF header fields the reader
// needs). `ok` is false when the file is too short or not ELF64 LE.
struct ElfSections {
  bool ok = false;
  uint64_t shoff = 0;
  uint16_t shentsize = 0;
  uint16_t shnum = 0;
  uint16_t shstrndx = 0;
};
ElfSections ParseElfHeader(const std::vector<uint8_t>& bytes);

// Iterate (index, sh_type, sh_link, sh_offset, sh_size, sh_entsize)
// over the section headers. Returns false when the header table itself
// is out of bounds; the callback returning false stops the walk.
bool ForEachSection(const std::vector<uint8_t>& bytes,
                    const ElfSections& h,
                    const std::function<bool(size_t, uint32_t, uint32_t,
                                            uint64_t, uint64_t, uint64_t)>& fn);

// One decoded section header (Elf64_Shdr, all fields).
struct ObjSection {
  uint16_t index = 0;
  std::string name;
  uint32_t name_off = 0;
  uint32_t type = 0;
  uint64_t flags = 0;
  uint64_t addr = 0;
  uint64_t offset = 0;
  uint64_t size = 0;
  uint32_t link = 0;
  uint32_t info = 0;
  uint64_t align = 0;
  uint64_t entsize = 0;
};

// One decoded symbol-table entry (Elf64_Sym, all fields + name).
struct ObjSymbol {
  uint32_t index = 0;
  std::string name;
  uint32_t name_off = 0;
  uint8_t bind = 0;   // st_info >> 4 (0 LOCAL / 1 GLOBAL / 2 WEAK)
  uint8_t type = 0;   // st_info & 0xf (0 NOTYPE / 1 OBJECT / 2 FUNC / 3 SECTION)
  uint8_t other = 0;
  uint16_t shndx = 0;  // 0 = SHN_UNDEF, 0xfff1 = SHN_ABS, 0xfff2 = SHN_COMMON
  uint64_t value = 0;
  uint64_t size = 0;
};

// One decoded RELA entry (Elf64_Rela). `sym` is the symbol-table index;
// the linker resolves it to a name or a section symbol.
struct ObjReloc {
  uint64_t offset = 0;
  uint32_t sym = 0;
  uint32_t type = 0;
  int64_t addend = 0;
};

// A parsed relocatable object. Owns a copy of the input bytes so
// `SectionData` stays valid as long as the model lives.
struct ParsedObject {
  std::vector<uint8_t> bytes;
  std::vector<ObjSection> sections;  // index-aligned; [0] is the null section
  std::vector<ObjSymbol> symbols;    // symtab entries, index-aligned
  // Relocations keyed by target section index (SHT_RELA.sh_info).
  std::map<uint32_t, std::vector<ObjReloc>> relas;

  // First section with this name, or nullptr (same-named sections are
  // distinct; use `sections` by index when that matters).
  const ObjSection* FindSection(const std::string& name) const;
  // First symbol with this name, or nullptr.
  const ObjSymbol* FindSymbol(const std::string& name) const;
  // Pointer to a section's file bytes, or nullptr for SHT_NOBITS
  // (then `*size_out` is the virtual size). Bounds were validated by
  // ParseObject, so this never runs off the end of `bytes`.
  const uint8_t* SectionData(const ObjSection& s, uint64_t* size_out) const;
};

// Strict parse of one ET_REL object (see the file header). On failure
// returns false and sets `*error` to "PKG-431: <detail>".
bool ParseObject(const std::vector<uint8_t>& bytes, ParsedObject* out,
                 std::string* error);

}  // namespace elf_reader
}  // namespace tiedirect
