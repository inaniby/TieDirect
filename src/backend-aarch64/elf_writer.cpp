// ELF64 little-endian AArch64 relocatable object writer (§4.3).
#include "backend-aarch64/elf_writer.h"

#include <cstring>

namespace tiedirect {

namespace {

// ELF64 header (64 bytes) and section header (64 bytes), written field
// by field in little-endian order.
void put_u16(std::vector<uint8_t>& out, size_t off, uint16_t v) {
  out[off] = static_cast<uint8_t>(v & 0xFF);
  out[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}
void put_u32(std::vector<uint8_t>& out, size_t off, uint32_t v) {
  for (int i = 0; i < 4; ++i) {
    out[off + i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFF);
  }
}
void put_u64(std::vector<uint8_t>& out, size_t off, uint64_t v) {
  for (int i = 0; i < 8; ++i) {
    out[off + i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFF);
  }
}
uint64_t align_up(uint64_t value, uint64_t alignment) {
  if (alignment <= 1) return value;
  return (value + alignment - 1) / alignment * alignment;
}

struct StringTable {
  std::vector<uint8_t> bytes{0};  // starts with the empty string
  uint32_t add(const std::string& s) {
    uint32_t off = static_cast<uint32_t>(bytes.size());
    bytes.insert(bytes.end(), s.begin(), s.end());
    bytes.push_back(0);
    return off;
  }
};

}  // namespace

std::vector<uint8_t> write_elf_object(const std::vector<ElfSection>& sections,
                                      const std::vector<ElfSymbol>& symbols) {
  // Section list: [0] null, then the caller's sections in order, then
  // .rela.* (one per section that has relocations), .symtab, .strtab,
  // .shstrtab.
  struct OutSection {
    std::string name;
    uint32_t type = kShtNull;
    uint64_t flags = 0;
    uint64_t offset = 0;
    uint64_t size = 0;
    uint32_t link = 0;
    uint32_t info = 0;
    uint64_t align = 1;
    uint64_t entsize = 0;
    std::vector<uint8_t> data;         // file bytes (empty for NOBITS)
    std::vector<Reloc> relocs;         // only for .rela.* bookkeeping
    int target_section = -1;           // for .rela.*: index of its target
    bool is_rela = false;
  };
  std::vector<OutSection> out;
  out.push_back(OutSection{});  // index 0: SHT_NULL
  for (const ElfSection& s : sections) {
    OutSection o;
    o.name = s.name;
    o.type = s.is_nobits ? kShtNobits : s.type;
    o.flags = s.flags;
    o.align = s.align == 0 ? 1 : s.align;
    o.data = s.data;
    o.size = s.is_nobits ? s.nobits_size : s.data.size();
    o.relocs = s.relocs;
    out.push_back(o);
  }
  const uint32_t num_user_sections = static_cast<uint32_t>(out.size()) - 1;

  // Symbol table: index 0 null; then section symbols (one per user
  // section, local); then the caller's local symbols; then globals.
  // The writer creates section symbols automatically.
  StringTable strtab;
  struct OutSymbol {
    uint32_t name_off = 0;
    uint8_t info = 0;
    uint8_t other = 0;
    uint16_t shndx = 0;
    uint64_t value = 0;
    uint64_t size = 0;
  };
  std::vector<OutSymbol> symtab;
  symtab.push_back(OutSymbol{});  // index 0: null symbol

  auto section_index_by_name = [&](const std::string& name) -> uint32_t {
    for (uint32_t i = 1; i <= num_user_sections; ++i) {
      if (out[i].name == name) return i;
    }
    return 0;
  };

  // Section symbols first (STB_LOCAL, STT_SECTION, value 0).
  std::vector<uint32_t> section_symbol_index(num_user_sections + 1, 0);
  for (uint32_t i = 1; i <= num_user_sections; ++i) {
    OutSymbol sym;
    sym.info = static_cast<uint8_t>((kStbLocal << 4) | kSttSection);
    sym.shndx = static_cast<uint16_t>(i);
    section_symbol_index[i] = static_cast<uint32_t>(symtab.size());
    symtab.push_back(sym);
  }

  // Caller symbols: locals first, then globals (ELF requirement).
  // first_global is the index of the first global symbol in the final
  // table: null + section symbols + caller locals.
  std::vector<const ElfSymbol*> ordered;
  for (const ElfSymbol& s : symbols) {
    if (s.bind == kStbLocal) ordered.push_back(&s);
  }
  const uint32_t first_global_index =
      static_cast<uint32_t>(symtab.size()) +
      static_cast<uint32_t>(ordered.size());
  for (const ElfSymbol& s : symbols) {
    if (s.bind != kStbLocal) ordered.push_back(&s);
  }
  for (const ElfSymbol* s : ordered) {
    OutSymbol sym;
    sym.name_off = strtab.add(s->name);
    sym.info = static_cast<uint8_t>((s->bind << 4) | (s->type & 0xF));
    sym.other = s->other;
    sym.shndx = s->section.empty()
                    ? 0
                    : static_cast<uint16_t>(section_index_by_name(s->section));
    sym.value = s->value;
    sym.size = s->size;
    symtab.push_back(sym);
  }

  // Symbol lookup for relocations: by name (caller symbols), or the
  // section symbol when the reloc names a section.
  auto symbol_index_for_reloc = [&](const Reloc& r) -> uint32_t {
    if (!r.symbol.empty()) {
      for (size_t i = 1; i < symtab.size(); ++i) {
        // Match by name: rebuild from strtab bytes.
        const uint32_t off = symtab[i].name_off;
        if (off == 0) continue;
        const char* stored =
            reinterpret_cast<const char*>(strtab.bytes.data() + off);
        if (r.symbol == stored) return static_cast<uint32_t>(i);
      }
      return 0;  // unknown symbol: cannot happen for well-formed input;
                 // the caller guarantees every reloc symbol exists.
    }
    const uint32_t sec = section_index_by_name(r.section);
    if (sec == 0) return 0;
    return section_symbol_index[sec];
  };

  // .rela.* sections, one per user section with relocations.
  std::vector<uint32_t> rela_section_index(num_user_sections + 1, 0);
  for (uint32_t i = 1; i <= num_user_sections; ++i) {
    if (out[i].relocs.empty()) continue;
    OutSection rela;
    rela.name = ".rela" + out[i].name;
    rela.type = kShtRela;
    rela.flags = 0;
    rela.align = 8;
    rela.entsize = 24;
    rela.target_section = static_cast<int>(i);
    rela.is_rela = true;
    rela_section_index[i] = static_cast<uint32_t>(out.size());
    out.push_back(rela);
  }

  const uint32_t symtab_index = static_cast<uint32_t>(out.size());
  {
    OutSection sym;
    sym.name = ".symtab";
    sym.type = kShtSymtab;
    sym.align = 8;
    sym.entsize = 24;
    out.push_back(sym);
  }
  const uint32_t strtab_index = static_cast<uint32_t>(out.size());
  {
    OutSection str;
    str.name = ".strtab";
    str.type = kShtStrtab;
    str.align = 1;
    out.push_back(str);
  }
  const uint32_t shstrtab_index = static_cast<uint32_t>(out.size());
  {
    OutSection shstr;
    shstr.name = ".shstrtab";
    shstr.type = kShtStrtab;
    shstr.align = 1;
    out.push_back(shstr);
  }

  // Fill .rela.* contents and .symtab/.strtab links.
  for (uint32_t i = 1; i < out.size(); ++i) {
    if (!out[i].is_rela) continue;
    const uint32_t target = static_cast<uint32_t>(out[i].target_section);
    std::vector<uint8_t> data;
    data.resize(out[target].relocs.size() * 24);
    for (size_t j = 0; j < out[target].relocs.size(); ++j) {
      const Reloc& r = out[target].relocs[j];
      const uint32_t sym = symbol_index_for_reloc(r);
      put_u64(data, j * 24 + 0, r.offset);
      put_u64(data, j * 24 + 8,
              (static_cast<uint64_t>(sym) << 32) | r.type);
      put_u64(data, j * 24 + 16, static_cast<uint64_t>(r.addend));
    }
    out[i].data = data;
    out[i].size = data.size();
    out[i].link = symtab_index;
    out[i].info = target;
  }
  out[symtab_index].link = strtab_index;
  out[symtab_index].info = first_global_index;
  out[symtab_index].size = symtab.size() * 24;
  {
    std::vector<uint8_t> data;
    data.resize(symtab.size() * 24);
    for (size_t i = 0; i < symtab.size(); ++i) {
      put_u32(data, i * 24 + 0, symtab[i].name_off);
      data[i * 24 + 4] = symtab[i].info;
      data[i * 24 + 5] = symtab[i].other;
      put_u16(data, i * 24 + 6, symtab[i].shndx);
      put_u64(data, i * 24 + 8, symtab[i].value);
      put_u64(data, i * 24 + 16, symtab[i].size);
    }
    out[symtab_index].data = data;
  }
  out[strtab_index].data = strtab.bytes;
  out[strtab_index].size = strtab.bytes.size();

  // Section-name string table.
  StringTable shstrtab;
  std::vector<uint32_t> name_offsets(out.size(), 0);
  for (size_t i = 0; i < out.size(); ++i) {
    name_offsets[i] = shstrtab.add(out[i].name);
  }
  out[shstrtab_index].data = shstrtab.bytes;
  out[shstrtab_index].size = shstrtab.bytes.size();

  // Lay out file contents: ELF header, then each section's bytes at its
  // alignment, then the section header table.
  const uint64_t kEhdrSize = 64;
  uint64_t offset = kEhdrSize;
  for (size_t i = 1; i < out.size(); ++i) {
    offset = align_up(offset, out[i].align);
    out[i].offset = offset;  // NOBITS: conceptual placement, no file bytes
    if (out[i].type != kShtNobits) {
      offset += out[i].size;
    }
  }
  const uint64_t shoff = align_up(offset, 8);
  const uint64_t file_size = shoff + out.size() * 64;
  std::vector<uint8_t> file(static_cast<size_t>(file_size), 0);

  // ELF header.
  file[0] = 0x7F;
  file[1] = 'E';
  file[2] = 'L';
  file[3] = 'F';
  file[4] = 2;  // ELFCLASS64
  file[5] = 1;  // ELFDATA2LSB
  file[6] = 1;  // EV_CURRENT
  file[7] = 0;  // ELFOSABI_NONE
  put_u16(file, 16, 1);    // e_type = ET_REL
  put_u16(file, 18, 183);  // e_machine = EM_AARCH64
  put_u32(file, 20, 1);    // e_version
  put_u64(file, 24, 0);    // e_entry
  put_u64(file, 32, 0);    // e_phoff
  put_u64(file, 40, shoff);
  put_u32(file, 48, 0);  // e_flags
  put_u16(file, 52, 64);  // e_ehsize
  put_u16(file, 54, 0);   // e_phentsize
  put_u16(file, 56, 0);   // e_phnum
  put_u16(file, 58, 64);  // e_shentsize
  put_u16(file, 60, static_cast<uint16_t>(out.size()));  // e_shnum
  put_u16(file, 62, static_cast<uint16_t>(shstrtab_index));  // e_shstrndx

  for (size_t i = 1; i < out.size(); ++i) {
    if (out[i].type != kShtNobits && !out[i].data.empty()) {
      std::memcpy(file.data() + out[i].offset, out[i].data.data(),
                  out[i].data.size());
    }
  }
  for (size_t i = 0; i < out.size(); ++i) {
    const size_t off = static_cast<size_t>(shoff + i * 64);
    put_u32(file, off + 0, name_offsets[i]);
    put_u32(file, off + 4, out[i].type);
    put_u64(file, off + 8, out[i].flags);
    put_u64(file, off + 16, 0);  // sh_addr (ET_REL)
    put_u64(file, off + 24, out[i].offset);
    put_u64(file, off + 32, out[i].size);
    put_u32(file, off + 40, out[i].link);
    put_u32(file, off + 44, out[i].info);
    put_u64(file, off + 48, out[i].align);
    put_u64(file, off + 56, out[i].entsize);
  }
  return file;
}

}  // namespace tiedirect
