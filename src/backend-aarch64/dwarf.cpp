// DWARF debug info + .eh_frame emission (§4.3, C-N37).
#include "backend-aarch64/dwarf.h"

#include <cstring>

namespace tiedirect {

namespace {

// DWARF constants (subset, DWARF4).
constexpr uint16_t kDwarfVersion = 4;
constexpr uint8_t kAddrSize = 8;

constexpr uint8_t kTagCompileUnit = 0x11;
constexpr uint8_t kTagSubprogram = 0x2e;

constexpr uint8_t kAtProducer = 0x25;
constexpr uint8_t kAtLanguage = 0x13;
constexpr uint8_t kAtName = 0x03;
constexpr uint8_t kAtDeclFile = 0x3a;
constexpr uint8_t kAtDeclLine = 0x3b;
constexpr uint8_t kAtLowPc = 0x11;
constexpr uint8_t kAtHighPc = 0x12;
constexpr uint8_t kAtExternal = 0x3f;

constexpr uint8_t kFormAddr = 0x01;
constexpr uint8_t kFormData2 = 0x05;
constexpr uint8_t kFormString = 0x08;
constexpr uint8_t kFormData1 = 0x0b;
constexpr uint8_t kFormFlag = 0x0c;
constexpr uint8_t kFormUdata = 0x0f;

constexpr uint16_t kLangCPlusPlus = 0x0004;

// DWARF line program opcodes.
constexpr uint8_t kLnsCopy = 0x01;
constexpr uint8_t kLnsAdvancePc = 0x02;
constexpr uint8_t kLnsAdvanceLine = 0x03;
constexpr uint8_t kLnsSetFile = 0x04;
constexpr uint8_t kLneEndSequence = 0x01;
constexpr uint8_t kLneSetAddress = 0x02;

// CFI opcodes (DWARF .eh_frame).
constexpr uint8_t kCfaAdvanceLoc = 0x40;   // + delta (0..63)
constexpr uint8_t kCfaDefCfa = 0x0c;
constexpr uint8_t kCfaDefCfaOffset = 0x0e;
constexpr uint8_t kCfaOffset = 0x80;  // + register (0..63)
constexpr uint8_t kCfaNop = 0x00;

class ByteWriter {
 public:
  void u8(uint8_t v) { bytes_.push_back(v); }
  void u16(uint16_t v) {
    bytes_.push_back(static_cast<uint8_t>(v & 0xFF));
    bytes_.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
  }
  void u32(uint32_t v) {
    for (int i = 0; i < 4; ++i) {
      bytes_.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
    }
  }
  void u64(uint64_t v) {
    for (int i = 0; i < 8; ++i) {
      bytes_.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
    }
  }
  void uleb(uint64_t v) {
    do {
      uint8_t byte = static_cast<uint8_t>(v & 0x7F);
      v >>= 7;
      if (v != 0) byte |= 0x80;
      bytes_.push_back(byte);
    } while (v != 0);
  }
  void sleb(int64_t v) {
    bool more = true;
    while (more) {
      uint8_t byte = static_cast<uint8_t>(v & 0x7F);
      v >>= 7;
      if ((v == 0 && (byte & 0x40) == 0) ||
          (v == -1 && (byte & 0x40) != 0)) {
        more = false;
      } else {
        byte |= 0x80;
      }
      bytes_.push_back(byte);
    }
  }
  void string(const std::string& s) {
    bytes_.insert(bytes_.end(), s.begin(), s.end());
    bytes_.push_back(0);
  }
  void bytes(const uint8_t* p, size_t n) {
    bytes_.insert(bytes_.end(), p, p + n);
  }
  size_t size() const { return bytes_.size(); }
  void patch_u32(size_t off, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
      bytes_[off + i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFF);
    }
  }
  std::vector<uint8_t> take() { return std::move(bytes_); }

 private:
  std::vector<uint8_t> bytes_;
};

std::vector<uint8_t> build_abbrev() {
  ByteWriter w;
  // Abbrev 1: DW_TAG_compile_unit, children yes.
  w.uleb(1);
  w.uleb(kTagCompileUnit);
  w.u8(1);  // DW_CHILDREN_yes
  w.uleb(kAtProducer);
  w.uleb(kFormString);
  w.uleb(kAtLanguage);
  w.uleb(kFormData2);
  w.uleb(kAtName);
  w.uleb(kFormString);
  w.uleb(0);
  w.uleb(0);
  // Abbrev 2: DW_TAG_subprogram, no children.
  w.uleb(2);
  w.uleb(kTagSubprogram);
  w.u8(0);  // DW_CHILDREN_no
  w.uleb(kAtName);
  w.uleb(kFormString);
  w.uleb(kAtDeclFile);
  w.uleb(kFormData1);
  w.uleb(kAtDeclLine);
  w.uleb(kFormUdata);
  w.uleb(kAtLowPc);
  w.uleb(kFormAddr);
  w.uleb(kAtHighPc);
  w.uleb(kFormUdata);
  w.uleb(kAtExternal);
  w.uleb(kFormFlag);
  w.uleb(0);
  w.uleb(0);
  // Terminator.
  w.uleb(0);
  return w.take();
}

}  // namespace

DwarfOutput build_dwarf(const DwarfInput& input) {
  DwarfOutput out;
  out.debug_abbrev = build_abbrev();

  // ---------------------------------------------------------- .debug_info
  {
    ByteWriter body;
    // CU DIE (abbrev 1).
    body.uleb(1);
    body.string(input.producer);
    body.u16(kLangCPlusPlus);
    body.string(input.module_name);
    // Subprogram DIEs (abbrev 2).
    for (const DwarfFunction& fn : input.functions) {
      // Write the DIE prefix first so the low_pc field offset is exact
      // (decl_line is a uleb whose size depends on its value).
      ByteWriter prefix;
      prefix.uleb(2);
      prefix.string(fn.name);
      prefix.u8(static_cast<uint8_t>(fn.decl_file));
      prefix.uleb(fn.decl_line);
      const std::vector<uint8_t> prefix_bytes = prefix.take();
      const size_t low_pc_off = body.size() + prefix_bytes.size();
      body.bytes(prefix_bytes.data(), prefix_bytes.size());
      body.u64(0);  // DW_AT_low_pc placeholder (ABS64 reloc below)
      body.uleb(fn.code_size);  // DW_AT_high_pc (size, DW_FORM_udata)
      body.u8(fn.is_external ? 1 : 0);  // DW_AT_external
      out.debug_info_relocs.push_back(Reloc{
          static_cast<uint32_t>(low_pc_off), kRelocAbs64, "",
          fn.section_name, 0});
    }
    body.u8(0);  // null DIE terminator
    ByteWriter info;
    const uint32_t unit_length =
        static_cast<uint32_t>(2 + 4 + 1 + body.size());
    info.u32(unit_length);
    info.u16(kDwarfVersion);
    info.u32(0);  // abbrev offset
    info.u8(kAddrSize);
    const std::vector<uint8_t> body_bytes = body.take();
    info.bytes(body_bytes.data(), body_bytes.size());
    out.debug_info = info.take();
  }

  // ---------------------------------------------------------- .debug_line
  {
    ByteWriter header;
    header.u16(kDwarfVersion);
    const size_t header_length_pos = header.size();
    header.u32(0);  // header_length placeholder
    header.u8(1);   // minimum_instruction_length
    header.u8(1);   // maximum_operations_per_instruction
    header.u8(1);   // default_is_stmt
    header.u8(static_cast<uint8_t>(-5));  // line_base
    header.u8(14);                        // line_range
    header.u8(13);                        // opcode_base
    // Standard opcode lengths (12 opcodes).
    const uint8_t kStdLengths[12] = {0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1};
    header.bytes(kStdLengths, 12);
    header.u8(0);  // include_directories: empty list
    for (const std::string& file : input.files) {
      header.string(file);
      header.uleb(0);  // directory index
      header.uleb(0);  // mtime
      header.uleb(0);  // size
    }
    header.u8(0);  // file_names terminator
    const uint32_t header_length =
        static_cast<uint32_t>(header.size() - header_length_pos - 4);
    header.patch_u32(header_length_pos, header_length);

    ByteWriter program;
    // One line program per function, anchored by DW_LNE_set_address.
    for (const DwarfFunction& fn : input.functions) {
      // DW_LNE_set_address: 0x00, length 9, opcode 0x02, 8-byte address.
      // The address field sits after the 4-byte unit_length, the header
      // and the program bytes emitted so far, plus the 3 opcode bytes.
      const uint32_t set_addr_off = static_cast<uint32_t>(
          4 + header.size() + program.size() + 3);
      program.u8(0);
      program.uleb(9);
      program.u8(kLneSetAddress);
      program.u64(0);  // placeholder, ABS64 reloc below
      out.debug_line_relocs.push_back(Reloc{
          set_addr_off, kRelocAbs64, "", fn.section_name, 0});
      uint32_t cur_file = 0;  // DWARF file index (1-based); 0 = unset
      uint32_t cur_line = 1;
      uint32_t cur_addr = 0;
      for (const DwarfLineRow& row : fn.lines) {
        const uint32_t file = row.loc.begin.file + 1;  // DWARF is 1-based
        const uint32_t line = row.loc.begin.line;
        if (file == cur_file && line == cur_line &&
            row.offset == cur_addr) {
          continue;  // duplicate row
        }
        const int64_t addr_delta =
            (static_cast<int64_t>(row.offset) - cur_addr) / 4;
        const int64_t line_delta =
            static_cast<int64_t>(line) - static_cast<int64_t>(cur_line);
        // Special opcode when it fits: opcode_base + (line - line_base)
        // + line_range * addr_delta, valid for opcode in [13, 255].
        const int64_t line_base = -5;
        const int64_t line_range = 14;
        const int64_t opcode_base = 13;
        const int64_t special =
            opcode_base + (line_delta - line_base) + line_range * addr_delta;
        if (file != cur_file) {
          program.u8(kLnsSetFile);
          program.uleb(file);
          cur_file = file;
        }
        if (special >= opcode_base && special <= 255 && addr_delta >= 0 &&
            line_delta >= line_base &&
            line_delta < line_base + line_range) {
          program.u8(static_cast<uint8_t>(special));
        } else {
          if (addr_delta != 0) {
            program.u8(kLnsAdvancePc);
            program.uleb(static_cast<uint64_t>(addr_delta));
          }
          if (line_delta != 0) {
            program.u8(kLnsAdvanceLine);
            program.sleb(line_delta);
          }
          program.u8(kLnsCopy);
        }
        cur_addr = row.offset;
        cur_line = line;
      }
      // DW_LNE_end_sequence.
      program.u8(0);
      program.uleb(1);
      program.u8(kLneEndSequence);
    }

    ByteWriter line;
    // unit_length counts everything after the 4-byte length field:
    // the header (version + header_length + body) and the program.
    const uint32_t unit_length = static_cast<uint32_t>(
        header.size() + program.size());
    line.u32(unit_length);
    const std::vector<uint8_t> header_bytes = header.take();
    line.bytes(header_bytes.data(), header_bytes.size());
    const std::vector<uint8_t> program_bytes = program.take();
    line.bytes(program_bytes.data(), program_bytes.size());
    out.debug_line = line.take();
  }

  // ------------------------------------------------------------ .eh_frame
  {
    ByteWriter eh;
    // CIE (version 1, augmentation "zR", code align 4, data align -8,
    // return register 30, augmentation data 0x1b = pcrel|sdata4).
    const size_t cie_start = eh.size();
    const size_t cie_length_pos = eh.size();
    eh.u32(0);  // length placeholder
    eh.u32(0);  // CIE_id
    eh.u8(1);   // version
    eh.string("zR");
    eh.uleb(4);    // code_alignment_factor
    eh.sleb(-8);   // data_alignment_factor
    eh.uleb(30);   // return_address_register
    eh.uleb(1);    // augmentation data length
    eh.u8(0x1b);   // DW_EH_PE_pcrel | DW_EH_PE_sdata4
    eh.u8(kCfaDefCfa);
    eh.uleb(31);  // sp
    eh.uleb(0);
    while ((eh.size() - cie_start) % 8 != 0) {
      eh.u8(kCfaNop);
    }
    const uint32_t cie_length =
        static_cast<uint32_t>(eh.size() - cie_start - 4);
    eh.patch_u32(cie_length_pos, cie_length);

    for (const DwarfFunction& fn : input.functions) {
      const size_t fde_start = eh.size();
      const size_t fde_length_pos = eh.size();
      eh.u32(0);  // length placeholder
      // CIE_pointer: offset of this field minus the CIE start (the
      // field sits 4 bytes after the FDE length word).
      eh.u32(static_cast<uint32_t>(fde_start + 4 - cie_start));
      const uint32_t initial_location_off =
          static_cast<uint32_t>(eh.size());
      eh.u32(0);  // initial_location (PREL32 reloc below)
      eh.u32(fn.code_size);  // address_range
      out.eh_frame_relocs.push_back(Reloc{
          initial_location_off, kRelocPrel32, "", fn.section_name, 0});
      if (fn.has_frame) {
        // Prologue: stp x29,x30,[sp,#-16]! / mov x29,sp [/ sub sp,#N].
        eh.u8(static_cast<uint8_t>(kCfaAdvanceLoc + 1));  // +4 bytes
        eh.u8(kCfaDefCfaOffset);
        eh.uleb(16);
        eh.u8(static_cast<uint8_t>(kCfaAdvanceLoc + 1));  // +4 bytes
        eh.u8(kCfaDefCfa);
        eh.uleb(29);  // x29
        eh.uleb(16);
        // Saved registers: x30 at CFA-8 (factored 1), x29 at CFA-16 (2).
        eh.u8(static_cast<uint8_t>(kCfaOffset + 30));
        eh.uleb(1);
        eh.u8(static_cast<uint8_t>(kCfaOffset + 29));
        eh.uleb(2);
        if (fn.frame_size > 0) {
          eh.u8(static_cast<uint8_t>(kCfaAdvanceLoc + 1));  // +4 bytes
          eh.u8(kCfaDefCfaOffset);
          eh.uleb(16 + fn.frame_size);
        }
      }
      while ((eh.size() - fde_start) % 8 != 0) {
        eh.u8(kCfaNop);
      }
      const uint32_t fde_length =
          static_cast<uint32_t>(eh.size() - fde_start - 4);
      eh.patch_u32(fde_length_pos, fde_length);
    }
    out.eh_frame = eh.take();
  }

  return out;
}

}  // namespace tiedirect
