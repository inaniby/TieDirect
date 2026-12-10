// ELF64 little-endian AArch64 relocatable-object reader (S4-L-1).
// See elf_reader.h for the contract.
#include "packaging/elf_reader.h"

#include <cstring>

namespace tiedirect {
namespace elf_reader {
namespace {

constexpr uint16_t kMachineAarch64 = 183;
constexpr uint32_t kShtNull = 0;
constexpr uint32_t kShtProgbits = 1;
constexpr uint32_t kShtSymtab = 2;
constexpr uint32_t kShtStrtab = 3;
constexpr uint32_t kShtRela = 4;
constexpr uint32_t kShtNobits = 8;
constexpr uint32_t kShtRel = 9;
constexpr uint16_t kShnUndef = 0;
constexpr uint16_t kShnLoReserve = 0xff00;
constexpr uint16_t kShnAbs = 0xfff1;
constexpr uint16_t kShnCommon = 0xfff2;
constexpr uint16_t kShnXindex = 0xffff;
constexpr uint32_t kSymEntSize = 24;
constexpr uint32_t kRelaEntSize = 24;
constexpr uint32_t kShdrSize = 64;

// Overflow-safe [off, off+size) bounds check against `total`.
bool InBounds(uint64_t off, uint64_t size, uint64_t total) {
  return off <= total && size <= total - off;
}

bool IsPowerOfTwo(uint64_t v) { return v != 0 && (v & (v - 1)) == 0; }

}  // namespace

ElfSections ParseElfHeader(const std::vector<uint8_t>& bytes) {
  ElfSections h;
  if (bytes.size() < 64) return h;
  if (bytes[0] != 0x7F || bytes[1] != 'E' || bytes[2] != 'L' ||
      bytes[3] != 'F')
    return h;
  if (bytes[4] != 2 || bytes[5] != 1) return h;  // ELF64, little-endian
  h.shoff = Rd64(bytes.data() + 0x28);
  h.shentsize = Rd16(bytes.data() + 0x3A);
  h.shnum = Rd16(bytes.data() + 0x3C);
  h.shstrndx = Rd16(bytes.data() + 0x3E);
  h.ok = true;
  return h;
}

bool ForEachSection(const std::vector<uint8_t>& bytes,
                    const ElfSections& h,
                    const std::function<bool(size_t, uint32_t, uint32_t,
                                            uint64_t, uint64_t, uint64_t)>& fn) {
  if (h.shentsize < 64) return false;
  for (uint16_t i = 0; i < h.shnum; ++i) {
    size_t off = static_cast<size_t>(h.shoff) + i * h.shentsize;
    if (off + 64 > bytes.size()) return false;
    const uint8_t* s = bytes.data() + off;
    uint32_t type = Rd32(s + 4);
    uint64_t offset = Rd64(s + 0x18);
    uint64_t size = Rd64(s + 0x20);
    uint32_t link = Rd32(s + 0x28);
    uint64_t entsize = Rd64(s + 0x38);
    if (!fn(i, type, link, offset, size, entsize)) break;
  }
  return true;
}

const ObjSection* ParsedObject::FindSection(const std::string& name) const {
  for (const ObjSection& s : sections)
    if (s.name == name) return &s;
  return nullptr;
}

const ObjSymbol* ParsedObject::FindSymbol(const std::string& name) const {
  for (const ObjSymbol& s : symbols)
    if (s.name == name) return &s;
  return nullptr;
}

const uint8_t* ParsedObject::SectionData(const ObjSection& s,
                                        uint64_t* size_out) const {
  if (size_out != nullptr) *size_out = s.size;
  if (s.type == kShtNobits) return nullptr;
  if (s.size == 0) return bytes.data();  // empty section: no bytes to read
  return bytes.data() + s.offset;
}

bool ParseObject(const std::vector<uint8_t>& bytes, ParsedObject* out,
                 std::string* error) {
  auto fail = [&](const std::string& detail) {
    if (error != nullptr) *error = "PKG-431: " + detail;
    return false;
  };
  if (out == nullptr) return fail("null output");
  out->bytes.clear();
  out->sections.clear();
  out->symbols.clear();
  out->relas.clear();

  // Header (Aster parseObject discipline: every field checked).
  if (bytes.size() < 64) return fail("input too small to be an ELF header");
  if (bytes[0] != 0x7F || bytes[1] != 'E' || bytes[2] != 'L' ||
      bytes[3] != 'F')
    return fail("input must be ELF");
  if (bytes[4] != 2) return fail("input must be ELF64");
  if (bytes[5] != 1) return fail("input must be little-endian");
  if (bytes[6] != 1) return fail("input must be ELF version 1");
  if (Rd16(bytes.data() + 0x10) != 1)
    return fail("input must be an ET_REL relocatable object");
  if (Rd16(bytes.data() + 0x12) != kMachineAarch64)
    return fail("input architecture must be AArch64");
  if (Rd16(bytes.data() + 0x34) != 64)
    return fail("unsupported ELF header size");
  uint64_t shoff = Rd64(bytes.data() + 0x28);
  uint16_t shentsize = Rd16(bytes.data() + 0x3A);
  uint16_t shnum = Rd16(bytes.data() + 0x3C);
  uint16_t shstrndx = Rd16(bytes.data() + 0x3E);
  if (shentsize != 64) return fail("unsupported section-header entry size");
  if (shnum == 0)
    return fail("malformed object: no section headers (extended numbering "
                "unsupported)");
  if (shstrndx >= shnum)
    return fail("malformed object: invalid section-name table index");
  if (!InBounds(shoff, static_cast<uint64_t>(shnum) * kShdrSize,
                bytes.size()))
    return fail("section-header table out of bounds");

  // Section headers.
  std::vector<ObjSection> sections(shnum);
  for (uint16_t i = 0; i < shnum; ++i) {
    const uint8_t* s = bytes.data() + shoff + i * kShdrSize;
    ObjSection& sec = sections[i];
    sec.index = i;
    sec.name_off = Rd32(s + 0x00);
    sec.type = Rd32(s + 0x04);
    sec.flags = Rd64(s + 0x08);
    sec.addr = Rd64(s + 0x10);
    sec.offset = Rd64(s + 0x18);
    sec.size = Rd64(s + 0x20);
    sec.link = Rd32(s + 0x28);
    sec.info = Rd32(s + 0x2C);
    sec.align = Rd64(s + 0x30);
    sec.entsize = Rd64(s + 0x38);
    if (sec.align != 0 && !IsPowerOfTwo(sec.align))
      return fail("section alignment is not a power of two: section " +
                  std::to_string(i));
    if (sec.type != kShtNobits &&
        !InBounds(sec.offset, sec.size, bytes.size()))
      return fail("section data out of bounds: section " +
                  std::to_string(i));
  }

  // Section names (via .shstrtab).
  const ObjSection& shstr = sections[shstrndx];
  if (shstr.type != kShtStrtab)
    return fail("section-name table must be a string table");
  auto strtab_string = [&](const ObjSection& str, uint32_t off,
                           std::string* name_out) {
    if (off >= str.size) return false;
    const uint8_t* base = bytes.data() + str.offset + off;
    size_t max_len = static_cast<size_t>(str.size - off);
    size_t len = 0;
    while (len < max_len && base[len] != '\0') ++len;
    if (len == max_len) return false;  // unterminated within the table
    *name_out = std::string(reinterpret_cast<const char*>(base), len);
    return true;
  };
  for (ObjSection& sec : sections) {
    if (sec.index == 0) {
      sec.name = "";
      continue;
    }
    if (!strtab_string(shstr, sec.name_off, &sec.name))
      return fail("section name out of bounds: section " +
                  std::to_string(sec.index));
  }

  // SHT_REL is not an AArch64 form (RELA only).
  for (const ObjSection& sec : sections)
    if (sec.type == kShtRel)
      return fail("SHT_REL section unsupported (AArch64 uses RELA): " +
                  sec.name);

  // Symbol table (exactly one; the link has nothing to resolve without it).
  int symtab_idx = -1;
  for (const ObjSection& sec : sections) {
    if (sec.type != kShtSymtab) continue;
    if (symtab_idx >= 0) return fail("duplicate .symtab section");
    symtab_idx = static_cast<int>(sec.index);
  }
  if (symtab_idx < 0) return fail("object must contain a .symtab section");
  const ObjSection& symtab = sections[static_cast<size_t>(symtab_idx)];
  if (symtab.entsize != kSymEntSize || symtab.size % kSymEntSize != 0)
    return fail("malformed symbol table (entry size)");
  if (symtab.link >= shnum)
    return fail("malformed symbol table (bad linked string table)");
  const ObjSection& strtab = sections[symtab.link];
  if (strtab.type != kShtStrtab)
    return fail(".strtab must be a string table");
  uint32_t sym_count =
      static_cast<uint32_t>(symtab.size / kSymEntSize);
  if (symtab.info > sym_count)
    return fail("malformed symbol table (sh_info out of range)");

  std::vector<ObjSymbol> symbols(sym_count);
  for (uint32_t i = 0; i < sym_count; ++i) {
    const uint8_t* s = bytes.data() + symtab.offset + i * kSymEntSize;
    ObjSymbol& sym = symbols[i];
    sym.index = i;
    sym.name_off = Rd32(s + 0x00);
    uint8_t info = s[4];
    sym.bind = static_cast<uint8_t>(info >> 4);
    sym.type = static_cast<uint8_t>(info & 0x0f);
    sym.other = s[5];
    sym.shndx = Rd16(s + 0x06);
    sym.value = Rd64(s + 0x08);
    sym.size = Rd64(s + 0x10);
    if (sym.name_off == 0) {
      sym.name = "";
    } else if (!strtab_string(strtab, sym.name_off, &sym.name)) {
      return fail("symbol name out of bounds: symbol " +
                  std::to_string(i));
    }
    // Defined symbols must name a real section (or ABS/COMMON) and stay
    // inside it; undefined symbols (SHN_UNDEF) need no section.
    if (sym.shndx != kShnUndef) {
      if (sym.shndx == kShnAbs || sym.shndx == kShnCommon) {
        // Absolute / common: no section bounds to check.
      } else if (sym.shndx >= kShnLoReserve) {
        return fail("unsupported reserved section index for symbol '" +
                    sym.name + "'");
      } else if (sym.shndx >= shnum) {
        return fail("symbol section index out of range: '" + sym.name +
                    "'");
      } else {
        const ObjSection& target = sections[sym.shndx];
        if (sym.value > target.size ||
            sym.size > target.size - sym.value)
          return fail("symbol out of bounds in its section: '" + sym.name +
                      "'");
      }
    }
  }

  // RELA tables: every `.rela.*` belongs to a target section and to the
  // symbol table; every entry names a symbol that exists.
  for (const ObjSection& sec : sections) {
    if (sec.type != kShtRela) continue;
    if (sec.entsize != kRelaEntSize || sec.size % kRelaEntSize != 0)
      return fail("malformed RELA section (entry size): " + sec.name);
    if (sec.link != static_cast<uint32_t>(symtab_idx))
      return fail("RELA section does not link to the symbol table: " +
                  sec.name);
    if (sec.info >= shnum)
      return fail("RELA section has an invalid target section: " +
                  sec.name);
    const ObjSection& target = sections[sec.info];
    uint32_t count = static_cast<uint32_t>(sec.size / kRelaEntSize);
    std::vector<ObjReloc> relocs;
    relocs.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
      const uint8_t* r = bytes.data() + sec.offset + i * kRelaEntSize;
      ObjReloc rel;
      rel.offset = Rd64(r + 0x00);
      uint64_t info = Rd64(r + 0x08);
      rel.sym = static_cast<uint32_t>(info >> 32);
      rel.type = static_cast<uint32_t>(info & 0xffffffffu);
      rel.addend = static_cast<int64_t>(Rd64(r + 0x10));
      if (rel.sym >= sym_count)
        return fail("relocation symbol index out of range in " + sec.name);
      if (target.size > 0 && rel.offset >= target.size)
        return fail("relocation offset out of range in " + sec.name);
      relocs.push_back(rel);
    }
    out->relas[sec.info] = std::move(relocs);
  }

  out->bytes = bytes;
  out->sections = std::move(sections);
  out->symbols = std::move(symbols);
  return true;
}

}  // namespace elf_reader
}  // namespace tiedirect
