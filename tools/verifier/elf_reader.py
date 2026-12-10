"""ELF64 reader for the TieDirect independent verifier.

Written from scratch per the System V gABI (generic ELF) and the AArch64
ELF supplement (AAELF64). Shares no code or tables with tiecc (red lines
I-1/I-2, design STAGE4-VERIFIER-DESIGN.md §2.1): relocation type numbers
below are taken from AAELF64 and were cross-checked against the values in
the system header /usr/include/elf.h, not from any tiecc source.

Reads only final-artifact bytes. Pure Python standard library.
"""

import struct

# --- ELF header constants (System V gABI) ---------------------------------
ET_NONE = 0
ET_REL = 1
ET_EXEC = 2
ET_DYN = 3

EM_AARCH64 = 183  # AArch64 machine code (gABI e_machine)

ELFCLASS64 = 2
ELFDATA2LSB = 1

# --- Program header types (gABI) ------------------------------------------
PT_NULL = 0
PT_LOAD = 1
PT_DYNAMIC = 2
PT_INTERP = 3
PT_NOTE = 4
PT_PHDR = 6
PT_GNU_EH_FRAME = 0x6474E550
PT_GNU_RELRO = 0x6474E552

# --- Section header types (gABI) ------------------------------------------
SHT_NULL = 0
SHT_PROGBITS = 1
SHT_SYMTAB = 2
SHT_STRTAB = 3
SHT_RELA = 4
SHT_HASH = 5
SHT_DYNAMIC = 6
SHT_NOTE = 7
SHT_NOBITS = 8
SHT_DYNSYM = 11

SHF_WRITE = 0x1
SHF_ALLOC = 0x2
SHF_EXECINSTR = 0x4

SHN_UNDEF = 0
SHN_XINDEX = 0xFFFF

# --- Dynamic tags (gABI) --------------------------------------------------
DT_NULL = 0
DT_NEEDED = 1
DT_PLTRELSZ = 2
DT_PLTGOT = 3
DT_HASH = 4
DT_STRTAB = 5
DT_SYMTAB = 6
DT_RELA = 7
DT_RELASZ = 8
DT_RELAENT = 9
DT_STRSZ = 10
DT_SYMENT = 11
DT_INIT = 12
DT_FINI = 13
DT_SONAME = 14
DT_RPATH = 15
DT_SYMBOLIC = 16
DT_REL = 17
DT_RELSZ = 18
DT_RELENT = 19
DT_PLTREL = 20
DT_DEBUG = 21
DT_TEXTREL = 22
DT_JMPREL = 23
DT_BIND_NOW = 24
DT_INIT_ARRAY = 25
DT_FINI_ARRAY = 26
DT_INIT_ARRAYSZ = 27
DT_FINI_ARRAYSZ = 28
DT_RUNPATH = 29
DT_FLAGS = 30
DT_PREINIT_ARRAY = 32
DT_PREINIT_ARRAYSZ = 33
DT_FLAGS_1 = 0x6FFFFFFB
DT_VERDEF = 0x6FFFFFFC
DT_VERNEED = 0x6FFFFFFE
DT_VERNEEDNUM = 0x6FFFFFFF
DT_RELACOUNT = 0x6FFFFFF9
DT_GNU_HASH = 0x6FFFFEF5

DF_BIND_NOW = 0x8
DF_1_NOW = 0x1

# --- Symbol bindings / types / visibility (gABI) ---------------------------
STB_LOCAL = 0
STB_GLOBAL = 1
STB_WEAK = 2

STT_NOTYPE = 0
STT_OBJECT = 1
STT_FUNC = 2
STT_SECTION = 3
STT_FILE = 4

STV_DEFAULT = 0
STV_INTERNAL = 1
STV_HIDDEN = 2
STV_PROTECTED = 3

# --- AArch64 relocation types (AAELF64, "ELF for the 64-bit ARM
# Architecture"). Numbers verified against /usr/include/elf.h; they are
# NOT copied from tiecc's self_linker.cpp / so_writer.cpp.
# Static (link-time) types relevant to the ADRP+ADD pattern (E9):
#   R_AARCH64_ADR_PREL_PG_HI21 = 275  (ADRP)
#   R_AARCH64_ADD_ABS_LO12_NC  = 277  (ADD immediate completing ADRP+ADD)
# Dynamic types seen in .rela.dyn / .rela.plt (E3/E4):
R_AARCH64_NONE = 0
R_AARCH64_ABS64 = 257       # Direct 64 bit (S + A)
R_AARCH64_GLOB_DAT = 1025   # Create GOT entry (S + A)
R_AARCH64_JUMP_SLOT = 1026  # Create PLT entry (S + A)
R_AARCH64_RELATIVE = 1027   # Adjust by program base (B + A)
R_AARCH64_TLSDESC = 1031    # TLS descriptor (must not appear; see design)

RELOC_TYPE_NAMES = {
    0: "R_AARCH64_NONE",
    257: "R_AARCH64_ABS64",
    1025: "R_AARCH64_GLOB_DAT",
    1026: "R_AARCH64_JUMP_SLOT",
    1027: "R_AARCH64_RELATIVE",
    1031: "R_AARCH64_TLSDESC",
}


def reloc_type_name(type_no):
    return RELOC_TYPE_NAMES.get(type_no, "R_AARCH64_%d" % type_no)


class ElfError(ValueError):
    """Raised when the bytes are not a parseable ELF64 little-endian file."""


def _u16(data, off):
    if off + 2 > len(data):
        raise ElfError("truncated file at offset 0x%x" % off)
    return struct.unpack_from("<H", data, off)[0]


def _u32(data, off):
    if off + 4 > len(data):
        raise ElfError("truncated file at offset 0x%x" % off)
    return struct.unpack_from("<I", data, off)[0]


def _u64(data, off):
    if off + 8 > len(data):
        raise ElfError("truncated file at offset 0x%x" % off)
    return struct.unpack_from("<Q", data, off)[0]


def _bytes(data, off, size):
    if off < 0 or off + size > len(data):
        raise ElfError("range 0x%x+0x%x out of file (size 0x%x)"
                       % (off, size, len(data)))
    return data[off:off + size]


def _cstring(data, off):
    """NUL-terminated string at file offset off ('' if out of range)."""
    if off < 0 or off >= len(data):
        raise ElfError("string offset 0x%x out of file" % off)
    end = data.find(b"\x00", off)
    if end < 0:
        raise ElfError("unterminated string at offset 0x%x" % off)
    return data[off:end].decode("utf-8", "replace")


class ProgramHeader(object):
    __slots__ = ("p_type", "p_flags", "p_offset", "p_vaddr", "p_paddr",
                 "p_filesz", "p_memsz", "p_align", "index")

    def __init__(self, vals, index):
        (self.p_type, self.p_flags, self.p_offset, self.p_vaddr,
         self.p_paddr, self.p_filesz, self.p_memsz,
         self.p_align) = vals
        self.index = index


class Section(object):
    __slots__ = ("name", "sh_type", "sh_flags", "sh_addr", "sh_offset",
                 "sh_size", "sh_link", "sh_info", "sh_addralign",
                 "sh_entsize", "index")

    def __init__(self, vals, index, name):
        (self.sh_type, self.sh_flags, self.sh_addr, self.sh_offset,
         self.sh_size, self.sh_link, self.sh_info, self.sh_addralign,
         self.sh_entsize) = vals[1:]
        self.name = name
        self.index = index

    def is_alloc(self):
        return bool(self.sh_flags & SHF_ALLOC)

    def contains_addr(self, addr):
        """True if addr lies in this section's address range (ALLOC only,
        NOBITS counts: .bss has an address range but no file bytes)."""
        return (self.is_alloc() and self.sh_size > 0
                and self.sh_addr <= addr < self.sh_addr + self.sh_size)

    def file_bytes(self, data):
        if self.sh_type == SHT_NOBITS:
            return None
        return _bytes(data, self.sh_offset, self.sh_size)


class Symbol(object):
    __slots__ = ("name", "bind", "type", "visibility", "shndx", "value",
                 "size", "index")

    def __init__(self, name, info, other, shndx, value, size, index):
        self.name = name
        self.bind = info >> 4
        self.type = info & 0xF
        self.visibility = other & 0x3
        self.shndx = shndx
        self.value = value
        self.size = size
        self.index = index

    def is_defined(self):
        return self.shndx != SHN_UNDEF

    def is_undefined(self):
        return self.shndx == SHN_UNDEF


class Rela(object):
    __slots__ = ("offset", "sym", "type", "addend", "index")

    def __init__(self, offset, info, addend, index):
        self.offset = offset
        self.sym = info >> 32
        self.type = info & 0xFFFFFFFF
        self.addend = addend
        self.index = index


class DynamicEntry(object):
    __slots__ = ("tag", "value")

    def __init__(self, tag, value):
        self.tag = tag
        self.value = value


class EhFrameHdr(object):
    """Parsed .eh_frame_hdr (DWARF exception header, .eh_frame_hdr format).

    Header: version u8, eh_frame_ptr_enc u8, fde_count_enc u8, table_enc u8,
    then eh_frame_ptr and fde_count in their respective encodings.
    Encodings follow DW_EH_PE_* (DWARF 4 §6.4.1 / libgcc unwind-pe.h):
    format low nibble 0x00 absptr, 0x01 uleb128, 0x02 udata2, 0x03 udata4,
    0x04 udata8, 0x08 signed (address size), 0x09 sleb128, 0x0a sdata2,
    0x0b sdata4, 0x0c sdata8; application 0x10 pcrel, 0x20 textrel,
    0x30 datarel, 0x40 funcrel, 0x50 aligned. The usual .eh_frame_hdr
    value is 0x1b (pcrel | sdata4, 4 bytes), 0x03 (udata4), 0x3b
    (datarel | sdata4).
    """
    __slots__ = ("version", "eh_frame_ptr_enc", "fde_count_enc",
                 "table_enc", "eh_frame_ptr", "fde_count")

    def __init__(self, version, eh_frame_ptr_enc, fde_count_enc, table_enc,
                 eh_frame_ptr, fde_count):
        self.version = version
        self.eh_frame_ptr_enc = eh_frame_ptr_enc
        self.fde_count_enc = fde_count_enc
        self.table_enc = table_enc
        self.eh_frame_ptr = eh_frame_ptr
        self.fde_count = fde_count


def _read_uleb128(data, pos):
    result = 0
    shift = 0
    while True:
        if pos >= len(data):
            raise ElfError("truncated uleb128 at offset 0x%x" % pos)
        byte = data[pos]
        pos += 1
        result |= (byte & 0x7F) << shift
        if not (byte & 0x80):
            return result, pos
        shift += 7
        if shift > 63:
            raise ElfError("uleb128 too long at offset 0x%x" % pos)


def _read_sleb128(data, pos):
    result = 0
    shift = 0
    while True:
        if pos >= len(data):
            raise ElfError("truncated sleb128 at offset 0x%x" % pos)
        byte = data[pos]
        pos += 1
        result |= (byte & 0x7F) << shift
        shift += 7
        if not (byte & 0x80):
            if byte & 0x40:
                result -= (1 << shift)
            return result, pos
        if shift > 63:
            raise ElfError("sleb128 too long at offset 0x%x" % pos)


def _read_encoded(data, pos, enc, base_addr, section_addr):
    """Read one DW_EH_PE-encoded value. Returns (value, new_pos).
    base_addr is the address of the field itself (for pcrel)."""
    fmt = enc & 0x0F
    app = enc & 0x70
    if fmt == 0x00:      # absptr: 8 bytes on ELF64
        value = _u64(data, pos)
        pos += 8
    elif fmt == 0x01:
        value, pos = _read_uleb128(data, pos)
    elif fmt == 0x02:
        value = _u16(data, pos)
        pos += 2
    elif fmt == 0x03:
        value = _u32(data, pos)
        pos += 4
    elif fmt == 0x04:
        value = _u64(data, pos)
        pos += 8
    elif fmt == 0x08:    # DW_EH_PE_signed: address size (8 on ELF64)
        value = struct.unpack_from("<q", data, pos)[0]
        pos += 8
    elif fmt == 0x09:
        value, pos = _read_sleb128(data, pos)
    elif fmt == 0x0A:
        value = struct.unpack_from("<h", data, pos)[0]
        pos += 2
    elif fmt == 0x0B:
        value = struct.unpack_from("<i", data, pos)[0]
        pos += 4
    elif fmt == 0x0C:
        value = struct.unpack_from("<q", data, pos)[0]
        pos += 8
    else:
        raise ElfError("unsupported DW_EH_PE format 0x%x" % fmt)
    if app == 0x10:      # pcrel: relative to the field's own address
        value += base_addr
    elif app == 0x30:    # datarel: relative to the .eh_frame_hdr base
        value += section_addr
    elif app == 0x00:
        pass
    else:
        raise ElfError("unsupported DW_EH_PE application 0x%x" % app)
    return value, pos


class ElfHeader(object):
    __slots__ = ("e_type", "e_machine", "e_version", "e_entry", "e_phoff",
                 "e_shoff", "e_flags", "e_ehsize", "e_phentsize", "e_phnum",
                 "e_shentsize", "e_shnum", "e_shstrndx", "ei_class",
                 "ei_data")

    def __init__(self, vals, ei_class, ei_data):
        (self.e_type, self.e_machine, self.e_version, self.e_entry,
         self.e_phoff, self.e_shoff, self.e_flags, self.e_ehsize,
         self.e_phentsize, self.e_phnum, self.e_shentsize, self.e_shnum,
         self.e_shstrndx) = vals
        self.ei_class = ei_class
        self.ei_data = ei_data


class ElfFile(object):
    """Parsed ELF64 little-endian file. Raises ElfError on malformed input."""

    def __init__(self, data, name=""):
        if not isinstance(data, (bytes, bytearray)):
            raise ElfError("ELF input must be bytes")
        self.data = bytes(data)
        self.name = name
        self.header = None
        self.program_headers = []
        self.sections = []
        self._dynamic = None
        self._dynsym = None
        self._symtab = None
        self._parse()

    # -- parsing -----------------------------------------------------------
    def _parse(self):
        data = self.data
        if len(data) < 64 or data[0:4] != b"\x7fELF":
            raise ElfError("not an ELF file (bad magic)")
        ei_class = data[4]
        ei_data = data[5]
        if ei_class != ELFCLASS64:
            raise ElfError("not ELF64 (EI_CLASS=%d)" % ei_class)
        if ei_data != ELFDATA2LSB:
            raise ElfError("not little-endian (EI_DATA=%d)" % ei_data)
        vals = struct.unpack_from("<HHIQQQIHHHHHH", data, 16)
        header = ElfHeader(vals, ei_class, ei_data)
        self.header = header

        # Program headers (handle PN_XNUM extended numbering: e_phnum ==
        # 0xFFFF means the real count is sh_info of section header 0).
        phnum = header.e_phnum
        extended_phnum = (phnum == 0xFFFF)
        if extended_phnum:
            phnum = 0  # resolved after section headers are read
        if header.e_phoff:
            entsize = header.e_phentsize or 56
            for i in range(phnum):
                off = header.e_phoff + i * entsize
                pvals = struct.unpack_from("<IIQQQQQQ", data, off)
                self.program_headers.append(ProgramHeader(pvals, i))

        # Section headers.
        shoff = header.e_shoff
        shnum = header.e_shnum
        shentsize = header.e_shentsize or 64
        raw_sections = []
        if shoff:
            if shnum == 0:
                # Extended numbering: real count in shdr[0].sh_size.
                shnum = _u64(data, shoff + 32)
            for i in range(shnum):
                off = shoff + i * shentsize
                vals = struct.unpack_from("<IIQQQQIIQQ", data, off)
                raw_sections.append(vals)
            if extended_phnum and raw_sections:
                # PN_XNUM: real phdr count is sh_info of section header 0.
                real_phnum = raw_sections[0][7]
                for i in range(real_phnum):
                    off = header.e_phoff + i * (header.e_phentsize or 56)
                    pvals = struct.unpack_from("<IIQQQQQQ", data, off)
                    self.program_headers.append(ProgramHeader(pvals, i))
        shstrndx = header.e_shstrndx
        if shstrndx == SHN_XINDEX and raw_sections:
            shstrndx = raw_sections[0][6]  # sh_link of shdr 0
        shstrtab = None
        if raw_sections and 0 <= shstrndx < len(raw_sections):
            shstr = raw_sections[shstrndx]
            shstrtab = _bytes(data, shstr[4], shstr[5])
        for i, vals in enumerate(raw_sections):
            name = ""
            if shstrtab is not None and vals[0] < len(shstrtab):
                end = shstrtab.find(b"\x00", vals[0])
                if end >= 0:
                    name = shstrtab[vals[0]:end].decode("utf-8", "replace")
            self.sections.append(Section(vals, i, name))

    # -- sections ----------------------------------------------------------
    def section(self, name):
        for sec in self.sections:
            if sec.name == name:
                return sec
        return None

    def section_containing_addr(self, addr):
        """ALLOC section whose address range contains addr, else None.
        Only SHF_ALLOC sections count: non-alloc sections such as
        .comment (sh_addr 0) must never 'contain' an address."""
        for sec in self.sections:
            if sec.contains_addr(addr):
                return sec
        return None

    def u64_at_vaddr(self, addr):
        """8-byte little-endian file value at virtual address addr, or
        None when the address has no file bytes (NOBITS / unmapped)."""
        sec = self.section_containing_addr(addr)
        if sec is None or sec.sh_type == SHT_NOBITS:
            return None
        off = sec.sh_offset + (addr - sec.sh_addr)
        if off + 8 > sec.sh_offset + sec.sh_size:
            return None
        return struct.unpack_from("<Q", self.data, off)[0]

    # -- dynamic segment ---------------------------------------------------
    @property
    def dynamic_entries(self):
        if self._dynamic is None:
            entries = []
            dynsec = self.section(".dynamic")
            if dynsec is not None:
                raw = dynsec.file_bytes(self.data)
                count = len(raw) // 16
                for i in range(count):
                    tag, val = struct.unpack_from("<qQ", raw, i * 16)
                    entries.append(DynamicEntry(tag, val))
                    if tag == DT_NULL:
                        break
            else:
                for ph in self.program_headers:
                    if ph.p_type == PT_DYNAMIC:
                        raw = _bytes(self.data, ph.p_offset, ph.p_filesz)
                        count = len(raw) // 16
                        for i in range(count):
                            tag, val = struct.unpack_from("<qQ", raw, i * 16)
                            entries.append(DynamicEntry(tag, val))
                            if tag == DT_NULL:
                                break
                        break
            self._dynamic = entries
        return self._dynamic

    def dynamic_value(self, tag, default=None):
        for entry in self.dynamic_entries:
            if entry.tag == tag:
                return entry.value
        return default

    def dynamic_values(self, tag):
        return [e.value for e in self.dynamic_entries if e.tag == tag]

    def _dynstr(self):
        strtab_addr = self.dynamic_value(DT_STRTAB)
        if strtab_addr is None:
            sec = self.section(".dynstr")
            if sec is None:
                return None
            return sec.file_bytes(self.data)
        sec = self.section_containing_addr(strtab_addr)
        if sec is None:
            return None
        off = sec.sh_offset + (strtab_addr - sec.sh_addr)
        strsz = self.dynamic_value(DT_STRSZ)
        if strsz is None:
            strsz = sec.sh_size - (strtab_addr - sec.sh_addr)
        return _bytes(self.data, off, strsz)

    def needed_libraries(self):
        """DT_NEEDED library names in order."""
        dynstr = self._dynstr()
        out = []
        if dynstr is None:
            return out
        for val in self.dynamic_values(DT_NEEDED):
            if val >= len(dynstr):
                raise ElfError("DT_NEEDED string offset 0x%x out of range"
                               % val)
            end = dynstr.find(b"\x00", val)
            if end < 0:
                raise ElfError("unterminated DT_NEEDED string")
            out.append(dynstr[val:end].decode("utf-8", "replace"))
        return out

    # -- symbols -----------------------------------------------------------
    def _parse_symbols(self, section_name):
        sec = self.section(section_name)
        if sec is None:
            return []
        if sec.sh_link >= len(self.sections):
            raise ElfError("%s sh_link out of range" % section_name)
        strsec = self.sections[sec.sh_link]
        strtab = strsec.file_bytes(self.data)
        if strtab is None:
            raise ElfError("%s string table has no file bytes"
                           % section_name)
        raw = sec.file_bytes(self.data)
        if sec.sh_entsize != 24:
            raise ElfError("%s entry size %d != 24"
                           % (section_name, sec.sh_entsize))
        symbols = []
        for i in range(len(raw) // 24):
            name_off, info, other, shndx, value, size = \
                struct.unpack_from("<IBBHQQ", raw, i * 24)
            if name_off >= len(strtab):
                raise ElfError("%s symbol %d name offset out of range"
                               % (section_name, i))
            end = strtab.find(b"\x00", name_off)
            if end < 0:
                raise ElfError("%s symbol %d unterminated name"
                               % (section_name, i))
            name = strtab[name_off:end].decode("utf-8", "replace")
            symbols.append(Symbol(name, info, other, shndx, value, size, i))
        return symbols

    @property
    def dynsym_symbols(self):
        if self._dynsym is None:
            self._dynsym = self._parse_symbols(".dynsym")
        return self._dynsym

    @property
    def symtab_symbols(self):
        if self._symtab is None:
            self._symtab = self._parse_symbols(".symtab")
        return self._symtab

    def has_symtab(self):
        return self.section(".symtab") is not None

    def func_symbol_covering(self, addr):
        """Defined STT_FUNC dynsym whose [value, value+size] closed range
        contains addr (closed so that an address equal to one function's
        end — the next function's entry — still counts)."""
        for sym in self.dynsym_symbols:
            if sym.type != STT_FUNC or not sym.is_defined():
                continue
            if sym.value <= addr <= sym.value + sym.size:
                return sym
        return None

    def defined_object_at(self, addr):
        """Defined STT_OBJECT dynsym starting exactly at addr, else None."""
        for sym in self.dynsym_symbols:
            if (sym.type == STT_OBJECT and sym.is_defined()
                    and sym.value == addr):
                return sym
        return None

    def object_symbol_covering(self, addr):
        """Defined STT_OBJECT dynsym whose [value, value+size] closed
        range contains addr (a pointer into the middle of an object,
        e.g. a field address, still names a real object). Falls back
        to .symtab OBJECTs when a .symtab is present, so a pointer to
        a local (non-exported) object is not misreported."""
        for sym in self.dynsym_symbols:
            if sym.type != STT_OBJECT or not sym.is_defined():
                continue
            if sym.value <= addr <= sym.value + sym.size:
                return sym
        if self.has_symtab():
            for sym in self.symtab_symbols:
                if sym.type != STT_OBJECT or not sym.is_defined():
                    continue
                if sym.value <= addr <= sym.value + sym.size:
                    return sym
        return None

    def dynsym_by_index(self, index):
        syms = self.dynsym_symbols
        if 0 <= index < len(syms):
            return syms[index]
        return None

    # -- relocations -------------------------------------------------------
    def relocations(self, section_name):
        sec = self.section(section_name)
        if sec is None:
            return []
        if sec.sh_type != SHT_RELA:
            raise ElfError("section %s is not SHT_RELA" % section_name)
        raw = sec.file_bytes(self.data)
        if sec.sh_entsize != 24:
            raise ElfError("%s entry size %d != 24"
                           % (section_name, sec.sh_entsize))
        out = []
        for i in range(len(raw) // 24):
            offset, info, addend = struct.unpack_from("<QQq", raw, i * 24)
            out.append(Rela(offset, info, addend, i))
        return out

    @property
    def rela_dyn(self):
        return self.relocations(".rela.dyn")

    @property
    def rela_plt(self):
        return self.relocations(".rela.plt")

    def relative_relocations(self):
        return [r for r in self.rela_dyn if r.type == R_AARCH64_RELATIVE]

    # -- .eh_frame_hdr / .eh_frame -----------------------------------------
    def eh_frame_hdr(self):
        sec = self.section(".eh_frame_hdr")
        if sec is None:
            return None
        raw = sec.file_bytes(self.data)
        if len(raw) < 4:
            raise ElfError(".eh_frame_hdr shorter than 4 bytes")
        version = raw[0]
        eh_frame_ptr_enc = raw[1]
        fde_count_enc = raw[2]
        table_enc = raw[3]
        pos = 4
        if eh_frame_ptr_enc != 0:
            ptr, pos = _read_encoded(raw, pos, eh_frame_ptr_enc,
                                     sec.sh_addr + pos, sec.sh_addr)
        else:
            ptr = None
        if fde_count_enc != 0:
            count, pos = _read_encoded(raw, pos, fde_count_enc,
                                       sec.sh_addr + pos, sec.sh_addr)
        else:
            count = None
        return EhFrameHdr(version, eh_frame_ptr_enc, fde_count_enc,
                          table_enc, ptr, count)

    def eh_frame_fde_count(self):
        """Count FDE records in .eh_frame (CIE_id != 0). Zero-length
        padding records are skipped, not treated as end-of-section."""
        sec = self.section(".eh_frame")
        if sec is None:
            raise ElfError("no .eh_frame section")
        raw = sec.file_bytes(self.data)
        pos = 0
        fdes = 0
        while pos < len(raw):
            if pos + 4 > len(raw):
                raise ElfError(".eh_frame truncated record at 0x%x" % pos)
            length = struct.unpack_from("<I", raw, pos)[0]
            if length == 0xFFFFFFFF:
                if pos + 12 > len(raw):
                    raise ElfError(".eh_frame truncated extended length")
                length = struct.unpack_from("<Q", raw, pos + 4)[0]
                header = 12
            elif length == 0:
                pos += 4  # zero padding between records
                continue
            else:
                header = 4
            if pos + header + length > len(raw):
                raise ElfError(".eh_frame record overruns section")
            cie_id = struct.unpack_from("<I", raw, pos + header)[0]
            if cie_id != 0:
                fdes += 1
            pos += header + length
        return fdes

    # -- .rodata strings ---------------------------------------------------
    @staticmethod
    def _is_string_byte(byte):
        return (0x20 <= byte <= 0x7E) or byte in (0x09, 0x0A, 0x0D) \
            or byte >= 0x80

    def rodata_string_runs(self, section_name=".rodata"):
        """Maximal printable runs in the section, each terminated by NUL
        or by the end of the section. Returns [(start_addr, end_addr)]
        where end_addr is the address just past the last string byte
        (the NUL terminator itself is not part of the run). A pointer
        strictly inside a run points mid-string; a pointer at a run
        start points at a string start; a pointer at a NUL byte or at
        non-printable data is not a string pointer at all."""
        sec = self.section(section_name)
        if sec is None:
            return []
        raw = sec.file_bytes(self.data)
        if raw is None:
            return []
        runs = []
        i = 0
        n = len(raw)
        while i < n:
            if not self._is_string_byte(raw[i]):
                i += 1
                continue
            j = i
            while j < n and self._is_string_byte(raw[j]):
                j += 1
            # A run counts as a string only if NUL-terminated or it
            # reaches the end of the section.
            if j >= n or raw[j] == 0:
                runs.append((sec.sh_addr + i, sec.sh_addr + j))
            i = j + 1 if j < n else j
        return runs

    # -- .text decoding: ADRP+ADD ------------------------------------------
    def _text_words(self):
        sec = self.section(".text")
        if sec is None:
            return None, 0
        raw = sec.file_bytes(self.data)
        if raw is None:
            return None, 0
        words = [struct.unpack_from("<I", raw, 4 * i)[0]
                 for i in range(len(raw) // 4)]
        return words, sec.sh_addr

    @staticmethod
    def _adrp_target(pc, word):
        immhi = (word >> 5) & 0x7FFFF
        immlo = (word >> 29) & 0x3
        imm = (immhi << 2) | immlo
        if imm & (1 << 20):
            imm -= (1 << 21)
        return (pc & ~0xFFF) + (imm << 12)

    def adrp_add_pairs(self):
        """ADRP (R_AARCH64_ADR_PREL_PG_HI21, 275) followed within 3
        instructions by ADD immediate (R_AARCH64_ADD_ABS_LO12_NC, 277)
        with the same register as both destination and source.
        Returns [(adrp_pc, rd, target_addr)]. The scan stops at the
        next ADRP, so an ADD belonging to a later ADRP is never paired
        with an earlier one."""
        words, base = self._text_words()
        if words is None:
            return []
        pairs = []
        for i, word in enumerate(words):
            if (word & 0x9F000000) != 0x90000000:
                continue
            rd = word & 0x1F
            pc = base + 4 * i
            page = self._adrp_target(pc, word)
            for j in range(i + 1, min(i + 4, len(words))):
                nxt = words[j]
                if (nxt & 0x9F000000) == 0x90000000:
                    break
                # ADD (immediate), 64-bit: 0x91000000, Rd == Rn == rd.
                if ((nxt & 0xFF800000) == 0x91000000
                        and (nxt & 0x1F) == rd
                        and ((nxt >> 5) & 0x1F) == rd):
                    imm12 = (nxt >> 10) & 0xFFF
                    shift = (nxt >> 22) & 0x3
                    if shift == 1:
                        imm12 <<= 12
                    elif shift != 0:
                        break
                    pairs.append((pc, rd, page + imm12))
                    break
        return pairs
