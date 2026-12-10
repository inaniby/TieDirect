// Instruction selection: IR -> AArch64 machine code (§4.2, C-N36).
#include "backend-aarch64/isel.h"

#include "backend-aarch64/jni_calls.h"  // emit_jni_call (stage-3 W4)

#include <algorithm>
#include <cstring>
#include <utility>

namespace tiedirect {

namespace {

// True when an unsigned-offset load/store can encode `byte_offset` for
// a value of this type (offset must be a multiple of the access size
// and fit the 12-bit scaled immediate: 8-byte -> <= 32760, 4 -> 16380,
// 2 -> 8190, 1 -> 4095).
bool mem_imm_fits(uint32_t byte_offset, const IrType& ty) {
  const uint32_t size = type_size_bytes(ty);
  if (size == 0) return byte_offset == 0;
  if (byte_offset % size != 0) return false;
  return byte_offset / size <= 0xFFF;
}

}  // namespace

// ------------------------------------------------------------- CodeBuffer

void CodeBuffer::emit32(uint32_t word) { words_.push_back(word); }

std::vector<uint8_t> CodeBuffer::bytes() const {
  std::vector<uint8_t> out;
  out.reserve(words_.size() * 4);
  for (uint32_t w : words_) {
    out.push_back(static_cast<uint8_t>(w & 0xFF));
    out.push_back(static_cast<uint8_t>((w >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((w >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((w >> 24) & 0xFF));
  }
  return out;
}

void CodeBuffer::add_reloc(Reloc reloc) { relocs_.push_back(reloc); }

void CodeBuffer::ensure_label(uint32_t label_id) {
  if (label_id >= label_offsets_.size()) {
    label_offsets_.resize(label_id + 1, ~0u);
  }
}

void CodeBuffer::bind_label(uint32_t label_id) {
  ensure_label(label_id);
  label_offsets_[label_id] = static_cast<uint32_t>(size_bytes());
}

uint32_t CodeBuffer::alloc_label() { return next_label_id_++; }

void CodeBuffer::set_next_label(uint32_t next) { next_label_id_ = next; }

bool CodeBuffer::resolve_branches() {
  for (const Fixup& fix : fixups_) {
    if (fix.kind == FixupKind::Literal) continue;
    if (fix.label_id >= label_offsets_.size() ||
        label_offsets_[fix.label_id] == ~0u) {
      return false;  // unbound label
    }
    const int64_t pc = static_cast<int64_t>(fix.word_index) * 4;
    const int64_t target =
        static_cast<int64_t>(label_offsets_[fix.label_id]);
    const int64_t delta = (target - pc) / 4;
    uint32_t& word = words_[fix.word_index];
    switch (fix.kind) {
      case FixupKind::B: {
        if (delta < -(1LL << 25) || delta >= (1LL << 25)) return false;
        word |= static_cast<uint32_t>(delta & 0x3FFFFFF);
        break;
      }
      case FixupKind::BCond:
      case FixupKind::Cbz: {
        if (delta < -(1LL << 18) || delta >= (1LL << 18)) return false;
        word |= static_cast<uint32_t>((delta & 0x7FFFF) << 5);
        break;
      }
      case FixupKind::Literal:
        break;
    }
  }
  return true;
}

void CodeBuffer::emit_load_float_literal(unsigned rd, uint64_t bits,
                                         bool is_double) {
  uint32_t pool_id = static_cast<uint32_t>(pool_.size());
  for (size_t i = 0; i < pool_.size(); ++i) {
    if (pool_[i].bits == bits && pool_[i].is_double == is_double) {
      pool_id = static_cast<uint32_t>(i);
      break;
    }
  }
  if (pool_id == pool_.size()) {
    pool_.push_back(PoolEntry{bits, is_double, 0});
  }
  const uint32_t base = is_double ? 0x5C000000 : 0x1C000000;
  emit32(base | (rd & 0x1F));
  fixups_.push_back(
      Fixup{words_.size() - 1, pool_id, FixupKind::Literal, 0, false,
            is_double});
}

bool CodeBuffer::resolve_pools() {
  if (pool_.empty()) return true;
  // Pool starts at the next 8-byte boundary after the code; pad with
  // udf (unreachable: every block ends in a terminator).
  while (size_bytes() % 8 != 0) {
    emit32(0x00000000);
  }
  for (PoolEntry& entry : pool_) {
    entry.offset = static_cast<uint32_t>(size_bytes());
    if (entry.is_double) {
      const uint64_t bits = entry.bits;
      emit32(static_cast<uint32_t>(bits & 0xFFFFFFFFu));
      emit32(static_cast<uint32_t>((bits >> 32) & 0xFFFFFFFFu));
    } else {
      emit32(static_cast<uint32_t>(entry.bits & 0xFFFFFFFFu));
      emit32(0);
    }
  }
  for (const Fixup& fix : fixups_) {
    if (fix.kind != FixupKind::Literal) continue;
    const PoolEntry& entry = pool_[fix.label_id];
    const int64_t pc = static_cast<int64_t>(fix.word_index) * 4;
    const int64_t delta =
        (static_cast<int64_t>(entry.offset) - pc) / 4;
    if (delta < -(1LL << 18) || delta >= (1LL << 18)) return false;
    words_[fix.word_index] |=
        static_cast<uint32_t>((delta & 0x7FFFF) << 5);
  }
  return true;
}

// ---- encoders ------------------------------------------------------------

void CodeBuffer::movz(unsigned rd, uint16_t imm, unsigned shift,
                      bool is64) {
  const uint32_t base = is64 ? 0xD2800000 : 0x52800000;
  emit32(base | ((shift / 16 & 0x3) << 21) | (static_cast<uint32_t>(imm) << 5) |
         (rd & 0x1F));
}

void CodeBuffer::movk(unsigned rd, uint16_t imm, unsigned shift,
                      bool is64) {
  const uint32_t base = is64 ? 0xF2800000 : 0x72800000;
  emit32(base | ((shift / 16 & 0x3) << 21) | (static_cast<uint32_t>(imm) << 5) |
         (rd & 0x1F));
}

void CodeBuffer::mov_const64(unsigned rd, uint64_t value) {
  if (value == 0) {
    movz(rd, 0, 0, true);
    return;
  }
  bool first = true;
  for (unsigned chunk = 0; chunk < 4; ++chunk) {
    const uint16_t part =
        static_cast<uint16_t>((value >> (16 * chunk)) & 0xFFFF);
    if (part == 0) continue;
    if (first) {
      movz(rd, part, 16 * chunk, true);
      first = false;
    } else {
      movk(rd, part, 16 * chunk, true);
    }
  }
}

void CodeBuffer::mov_const32(unsigned rd, uint32_t value) {
  if (value == 0) {
    movz(rd, 0, 0, false);
    return;
  }
  const uint16_t lo = static_cast<uint16_t>(value & 0xFFFF);
  const uint16_t hi = static_cast<uint16_t>((value >> 16) & 0xFFFF);
  if (hi == 0) {
    movz(rd, lo, 0, false);
  } else if (lo == 0) {
    movz(rd, hi, 16, false);
  } else {
    movz(rd, lo, 0, false);
    movk(rd, hi, 16, false);
  }
}

void CodeBuffer::mov_reg(unsigned rd, unsigned rn, bool is64) {
  if (rn == kStackPointerReg || rd == kStackPointerReg) {
    // A move to/from SP is ADD #0, not ORR: in a data-processing
    // register instruction, register 31 reads/writes as XZR, so
    // `orr x29, xzr, sp` would silently become `mov x29, xzr` and
    // every frame-relative access would fault (D-BE-7).
    emit32((is64 ? 0x91000000u : 0x11000000u) | ((rn & 0x1F) << 5) |
           (rd & 0x1F));
    return;
  }
  emit32((is64 ? 0xAA0003E0 : 0x2A0003E0) | ((rn & 0x1F) << 16) |
         (rd & 0x1F));
}

void CodeBuffer::add_imm(unsigned rd, unsigned rn, uint32_t imm,
                         bool is64) {
  emit32((is64 ? 0x91000000 : 0x11000000) | ((imm & 0xFFF) << 10) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::sub_imm(unsigned rd, unsigned rn, uint32_t imm,
                         bool is64) {
  emit32((is64 ? 0xD1000000 : 0x51000000) | ((imm & 0xFFF) << 10) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::add_reg(unsigned rd, unsigned rn, unsigned rm, bool is64) {
  emit32((is64 ? 0x8B000000 : 0x0B000000) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::add_reg_lsl(unsigned rd, unsigned rn, unsigned rm,
                             unsigned shift, bool is64) {
  // ADD (shifted register), LSL type; the amount is imm6 at bits[15:10].
  emit32((is64 ? 0x8B000000 : 0x0B000000) | ((rm & 0x1F) << 16) |
         ((shift & 0x3F) << 10) | ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::sub_reg(unsigned rd, unsigned rn, unsigned rm, bool is64) {
  emit32((is64 ? 0xCB000000 : 0x4B000000) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::mul(unsigned rd, unsigned rn, unsigned rm, bool is64) {
  emit32((is64 ? 0x9B007C00 : 0x1B007C00) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::sdiv(unsigned rd, unsigned rn, unsigned rm, bool is64) {
  emit32((is64 ? 0x9AC00C00 : 0x1AC00C00) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::udiv(unsigned rd, unsigned rn, unsigned rm, bool is64) {
  emit32((is64 ? 0x9AC00800 : 0x1AC00800) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

// LSLV / LSRV / ASR V (register shift)：编码经 aarch64-linux-gnu-as 核实
// （0x1AC02000 / 0x9AC02000、0x1AC02400 / 0x9AC02400、
// 0x1AC02800 / 0x9AC02800；字段 rm<<16 | rn<<5 | rd）。
void CodeBuffer::lslv(unsigned rd, unsigned rn, unsigned rm, bool is64) {
  emit32((is64 ? 0x9AC02000 : 0x1AC02000) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::lsrv(unsigned rd, unsigned rn, unsigned rm, bool is64) {
  emit32((is64 ? 0x9AC02400 : 0x1AC02400) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::asrv(unsigned rd, unsigned rn, unsigned rm, bool is64) {
  emit32((is64 ? 0x9AC02800 : 0x1AC02800) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::msub(unsigned rd, unsigned rn, unsigned rm, unsigned ra,
                      bool is64) {
  emit32((is64 ? 0x9B008000 : 0x1B008000) | ((rm & 0x1F) << 16) |
         ((ra & 0x1F) << 10) | ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::and_reg(unsigned rd, unsigned rn, unsigned rm, bool is64) {
  emit32((is64 ? 0x8A000000 : 0x0A000000) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::orr_reg(unsigned rd, unsigned rn, unsigned rm, bool is64) {
  emit32((is64 ? 0xAA000000 : 0x2A000000) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::eor_reg(unsigned rd, unsigned rn, unsigned rm, bool is64) {
  emit32((is64 ? 0xCA000000 : 0x4A000000) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::mvn(unsigned rd, unsigned rm, bool is64) {
  // ORN rd, xzr, rm.
  emit32((is64 ? 0xAA2003E0 : 0x2A2003E0) | ((rm & 0x1F) << 16) |
         (rd & 0x1F));
}

void CodeBuffer::sxtw(unsigned rd, unsigned rn, bool is64) {
  if (!is64) {
    mov_reg(rd, rn, false);  // w -> w is the identity
    return;
  }
  emit32(0x93407C00 | ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::uxtw(unsigned rd, unsigned rn, bool is64) {
  (void)is64;
  mov_reg(rd, rn, false);  // a w write zero-extends into x
}

void CodeBuffer::sxtb(unsigned rd, unsigned rn, bool is64) {
  emit32((is64 ? 0x93401C00 : 0x13001C00) | ((rn & 0x1F) << 5) |
         (rd & 0x1F));
}

void CodeBuffer::uxtb(unsigned rd, unsigned rn, bool is64) {
  // The extracted field is inside the low 32 bits either way, so the
  // 32-bit UBFM form is correct for w and x sources alike (a w write
  // zero-extends into x).
  (void)is64;
  emit32(0x53001C00 | ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::sxth(unsigned rd, unsigned rn, bool is64) {
  emit32((is64 ? 0x93403C00 : 0x13003C00) | ((rn & 0x1F) << 5) |
         (rd & 0x1F));
}

void CodeBuffer::uxth(unsigned rd, unsigned rn, bool is64) {
  // Same argument as uxtb: the field is inside the low 32 bits.
  (void)is64;
  emit32(0x53003C00 | ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::cmp_reg(unsigned rn, unsigned rm, bool is64) {
  emit32((is64 ? 0xEB00001F : 0x6B00001F) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5));
}

void CodeBuffer::cmp_imm(unsigned rn, uint32_t imm, bool is64) {
  emit32((is64 ? 0xF100001F : 0x7100001F) | ((imm & 0xFFF) << 10) |
         ((rn & 0x1F) << 5));
}

void CodeBuffer::b_label(uint32_t label_id) {
  emit32(0x14000000);
  fixups_.push_back(
      Fixup{words_.size() - 1, label_id, FixupKind::B, 0, false, false});
}

void CodeBuffer::b_cond_label(Cond cond, uint32_t label_id) {
  emit32(0x54000000 | static_cast<uint32_t>(cond));
  fixups_.push_back(Fixup{words_.size() - 1, label_id, FixupKind::BCond,
                          static_cast<uint32_t>(cond), false, false});
}

void CodeBuffer::cbz_label(unsigned rt, uint32_t label_id, bool is64) {
  emit32((is64 ? 0xB4000000 : 0x34000000) | (rt & 0x1F));
  fixups_.push_back(
      Fixup{words_.size() - 1, label_id, FixupKind::Cbz, 0, is64, false});
}

void CodeBuffer::cbnz_label(unsigned rt, uint32_t label_id, bool is64) {
  emit32((is64 ? 0xB5000000 : 0x35000000) | (rt & 0x1F));
  fixups_.push_back(
      Fixup{words_.size() - 1, label_id, FixupKind::Cbz, 0, is64, false});
}

void CodeBuffer::bl_symbol(const std::string& symbol) {
  const uint32_t offset = static_cast<uint32_t>(size_bytes());
  emit32(0x94000000);
  add_reloc(Reloc{offset, kRelocCall26, symbol, "", 0});
}

void CodeBuffer::b_symbol(const std::string& symbol) {
  // Unconditional branch to a named symbol (tail call: x30 untouched,
  // so the callee returns directly to our caller). Used by the
  // Java_* forwarder stubs, which are one-instruction branches to the
  // td_on_* runtime helpers.
  const uint32_t offset = static_cast<uint32_t>(size_bytes());
  emit32(0x14000000);
  add_reloc(Reloc{offset, kRelocJump26, symbol, "", 0});
}

void CodeBuffer::blr(unsigned rn) {
  emit32(0xD63F0000 | ((rn & 0x1F) << 5));
}

void CodeBuffer::ret() { emit32(0xD65F03C0); }

void CodeBuffer::udf() { emit32(0x00000000); }

void CodeBuffer::push_fp_lr() { emit32(0xA9BF7BFD); }

void CodeBuffer::pop_fp_lr() { emit32(0xA8C17BFD); }

void CodeBuffer::mov_sp_from_fp() {
  // add sp, x29, #0 (0x910003BF, verified against as). The previous
  // word 0x910003FF was `add sp, sp, #0` (a no-op): Rn is bits[9:5],
  // and 0x3FF puts 31 (sp) there instead of 29 (D-BE-7).
  emit32(0x910003BF);
}

void CodeBuffer::adrp_add(unsigned rd, const std::string& section,
                          int64_t addend) {
  const uint32_t adrp_offset = static_cast<uint32_t>(size_bytes());
  emit32(0x90000000 | (rd & 0x1F));
  add_reloc(Reloc{adrp_offset, kRelocAdrPrelPgHi21, "", section, addend});
  emit32(0x91000000 | ((rd & 0x1F) << 5) | (rd & 0x1F));
  add_reloc(Reloc{static_cast<uint32_t>(size_bytes()) - 4,
                  kRelocAddAbsLo12Nc, "", section, addend});
}

void CodeBuffer::adrp_add_symbol(unsigned rd, const std::string& symbol) {
  const uint32_t adrp_offset = static_cast<uint32_t>(size_bytes());
  emit32(0x90000000 | (rd & 0x1F));
  add_reloc(Reloc{adrp_offset, kRelocAdrPrelPgHi21, symbol, "", 0});
  emit32(0x91000000 | ((rd & 0x1F) << 5) | (rd & 0x1F));
  add_reloc(Reloc{static_cast<uint32_t>(size_bytes()) - 4,
                  kRelocAddAbsLo12Nc, symbol, "", 0});
}

void CodeBuffer::emit_load_mem_imm(uint32_t base, unsigned rt, unsigned rn,
                                   uint32_t byte_offset, const IrType& ty) {
  const uint32_t size = type_size_bytes(ty);
  const uint32_t scaled = size == 0 ? 0 : byte_offset / size;
  emit32(base | ((scaled & 0xFFF) << 10) | ((rn & 0x1F) << 5) |
         (rt & 0x1F));
}

void CodeBuffer::emit_load_mem_unscaled(uint32_t base, unsigned rt,
                                        unsigned rn, int32_t byte_offset,
                                        const IrType& ty) {
  (void)ty;
  const uint32_t imm9 = static_cast<uint32_t>(byte_offset) & 0x1FF;
  emit32(base | (imm9 << 12) | ((rn & 0x1F) << 5) | (rt & 0x1F));
}

void CodeBuffer::ldr_imm(unsigned rt, unsigned rn, uint32_t byte_offset,
                         const IrType& ty) {
  uint32_t base = 0;
  if (is_float_type(ty)) {
    base = ty.kind == IrTypeKind::F64 ? 0xFD400000 : 0xBD400000;
  } else if (is_reference_type(ty) || ty.kind == IrTypeKind::I64 ||
             ty.kind == IrTypeKind::U64) {
    base = 0xF9400000;
  } else if (ty.kind == IrTypeKind::I32) {
    base = 0xB9800000;  // ldrsw: sign-extend into the x register
  } else if (ty.kind == IrTypeKind::U32) {
    base = 0xB9400000;
  } else if (ty.kind == IrTypeKind::I16) {
    base = 0x79800000;  // ldrsh x
  } else if (ty.kind == IrTypeKind::U16) {
    base = 0x79400000;
  } else if (ty.kind == IrTypeKind::I8) {
    base = 0x39800000;  // ldrsb x
  } else {  // U8 / Bool
    base = 0x39400000;
  }
  emit_load_mem_imm(base, rt, rn, byte_offset, ty);
}

void CodeBuffer::str_imm(unsigned rt, unsigned rn, uint32_t byte_offset,
                         const IrType& ty) {
  uint32_t base = 0;
  if (is_float_type(ty)) {
    base = ty.kind == IrTypeKind::F64 ? 0xFD000000 : 0xBD000000;
  } else if (is_reference_type(ty) || ty.kind == IrTypeKind::I64 ||
             ty.kind == IrTypeKind::U64) {
    base = 0xF9000000;
  } else if (ty.kind == IrTypeKind::I32 || ty.kind == IrTypeKind::U32) {
    base = 0xB9000000;
  } else if (ty.kind == IrTypeKind::I16 || ty.kind == IrTypeKind::U16) {
    base = 0x79000000;
  } else {  // I8 / U8 / Bool
    base = 0x39000000;
  }
  emit_load_mem_imm(base, rt, rn, byte_offset, ty);
}

void CodeBuffer::ldur(unsigned rt, unsigned rn, int32_t byte_offset,
                      const IrType& ty) {
  uint32_t base = 0;
  if (is_float_type(ty)) {
    base = ty.kind == IrTypeKind::F64 ? 0xFC400000 : 0xBC400000;
  } else if (is_reference_type(ty) || ty.kind == IrTypeKind::I64 ||
             ty.kind == IrTypeKind::U64) {
    base = 0xF8400000;
  } else if (ty.kind == IrTypeKind::I32) {
    base = 0xB8800000;  // ldursw
  } else if (ty.kind == IrTypeKind::U32) {
    base = 0xB8400000;
  } else if (ty.kind == IrTypeKind::I16) {
    base = 0x78C00000;  // ldursh x
  } else if (ty.kind == IrTypeKind::U16) {
    base = 0x78400000;
  } else if (ty.kind == IrTypeKind::I8) {
    base = 0x38C00000;  // ldursb x
  } else {  // U8 / Bool
    base = 0x38400000;
  }
  emit_load_mem_unscaled(base, rt, rn, byte_offset, ty);
}

void CodeBuffer::stur(unsigned rt, unsigned rn, int32_t byte_offset,
                      const IrType& ty) {
  uint32_t base = 0;
  if (is_float_type(ty)) {
    base = ty.kind == IrTypeKind::F64 ? 0xFC000000 : 0xBC000000;
  } else if (is_reference_type(ty) || ty.kind == IrTypeKind::I64 ||
             ty.kind == IrTypeKind::U64) {
    base = 0xF8000000;
  } else if (ty.kind == IrTypeKind::I32 || ty.kind == IrTypeKind::U32) {
    base = 0xB8000000;
  } else if (ty.kind == IrTypeKind::I16 || ty.kind == IrTypeKind::U16) {
    base = 0x78000000;
  } else {  // I8 / U8 / Bool
    base = 0x38000000;
  }
  emit_load_mem_unscaled(base, rt, rn, byte_offset, ty);
}

void CodeBuffer::fadd(unsigned rd, unsigned rn, unsigned rm,
                      bool is_double) {
  emit32((is_double ? 0x1E602800 : 0x1E202800) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::fsub(unsigned rd, unsigned rn, unsigned rm,
                      bool is_double) {
  emit32((is_double ? 0x1E603800 : 0x1E203800) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::fmul(unsigned rd, unsigned rn, unsigned rm,
                      bool is_double) {
  emit32((is_double ? 0x1E600800 : 0x1E200800) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::fdiv(unsigned rd, unsigned rn, unsigned rm,
                      bool is_double) {
  emit32((is_double ? 0x1E601800 : 0x1E201800) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::fcmp(unsigned rn, unsigned rm, bool is_double) {
  emit32((is_double ? 0x1E602000 : 0x1E202000) | ((rm & 0x1F) << 16) |
         ((rn & 0x1F) << 5));
}

void CodeBuffer::fmov(unsigned rd, unsigned rn, bool is_double) {
  emit32((is_double ? 0x1E606000 : 0x1E204000) | ((rn & 0x1F) << 5) |
         (rd & 0x1F));
}

// FMOV（通用↔浮点）同宽传送：s0,w0 0x1E270000、d0,x0 0x9E670000、
// w0,s0 0x1E260000、x0,d0 0x9E660000（经 aarch64-linux-gnu-as 核实）。
void CodeBuffer::fmov_gp_to_fp(unsigned rd, unsigned rn, bool is_double) {
  emit32((is_double ? 0x9E670000 : 0x1E270000) | ((rn & 0x1F) << 5) |
         (rd & 0x1F));
}

void CodeBuffer::fmov_fp_to_gp(unsigned rd, unsigned rn, bool is_double) {
  emit32((is_double ? 0x9E660000 : 0x1E260000) | ((rn & 0x1F) << 5) |
         (rd & 0x1F));
}

void CodeBuffer::fneg(unsigned rd, unsigned rn, bool is_double) {
  emit32((is_double ? 0x1E614000 : 0x1E214000) | ((rn & 0x1F) << 5) |
         (rd & 0x1F));
}

void CodeBuffer::scvtf(unsigned rd, unsigned rn, bool src_is64,
                       bool dst_is_double) {
  emit32(0x1E220000 | (static_cast<uint32_t>(src_is64) << 31) |
         (static_cast<uint32_t>(dst_is_double) << 22) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::ucvtf(unsigned rd, unsigned rn, bool src_is64,
                       bool dst_is_double) {
  emit32(0x1E230000 | (static_cast<uint32_t>(src_is64) << 31) |
         (static_cast<uint32_t>(dst_is_double) << 22) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::fcvtzs(unsigned rd, unsigned rn, bool dst_is64,
                        bool src_is_double) {
  emit32(0x1E380000 | (static_cast<uint32_t>(dst_is64) << 31) |
         (static_cast<uint32_t>(src_is_double) << 22) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::fcvtzu(unsigned rd, unsigned rn, bool dst_is64,
                        bool src_is_double) {
  emit32(0x1E390000 | (static_cast<uint32_t>(dst_is64) << 31) |
         (static_cast<uint32_t>(src_is_double) << 22) |
         ((rn & 0x1F) << 5) | (rd & 0x1F));
}

void CodeBuffer::fcvt(unsigned rd, unsigned rn, bool dst_is_double) {
  emit32((dst_is_double ? 0x1E22C000 : 0x1E624000) | ((rn & 0x1F) << 5) |
         (rd & 0x1F));
}

// Register-offset load/store with a scaled index: [rn, rm, LSL #log2]
// for 64-bit indices, [rn, rm, UXTW #log2] for 32-bit indices. The
// shift amount is implied by the access size (S=1), so only the type
// size matters here. Bases verified against aarch64-linux-gnu-as.
void CodeBuffer::ldr_reg(unsigned rt, unsigned rn, unsigned rm,
                         const IrType& ty, bool index_is64) {
  uint32_t size = 0;
  switch (type_size_bytes(ty)) {
    case 1: size = 0; break;
    case 2: size = 1; break;
    case 4: size = 2; break;
    default: size = 3; break;
  }
  uint32_t word = 0;
  if (is_float_type(ty)) {
    word = (ty.kind == IrTypeKind::F64 ? 0xFC600000u : 0xBC600000u);
  } else if (ty.kind == IrTypeKind::I32) {
    word = 0xB8A00000u;  // ldrsw x, [rn, rm]
  } else if (ty.kind == IrTypeKind::I16) {
    word = 0x78A00000u;  // ldrsh x, [rn, rm]
  } else if (ty.kind == IrTypeKind::I8) {
    word = 0x38A00000u;  // ldrsb x, [rn, rm]
  } else {
    word = (size << 30) | (0x70u << 23) | (1u << 22) | (1u << 21);
  }
  const uint32_t option = index_is64 ? 3 : 2;  // LSL / UXTW
  word |= ((rm & 0x1F) << 16) | ((option & 0x7) << 13) | (1u << 12) |
          (2u << 10) | ((rn & 0x1F) << 5) | (rt & 0x1F);
  emit32(word);
}

void CodeBuffer::str_reg(unsigned rt, unsigned rn, unsigned rm,
                         const IrType& ty, bool index_is64) {
  uint32_t size = 0;
  switch (type_size_bytes(ty)) {
    case 1: size = 0; break;
    case 2: size = 1; break;
    case 4: size = 2; break;
    default: size = 3; break;
  }
  uint32_t word = 0;
  if (is_float_type(ty)) {
    word = (ty.kind == IrTypeKind::F64 ? 0xFC200000u : 0xBC200000u);
  } else {
    word = (size << 30) | (0x70u << 23) | (0u << 22) | (1u << 21);
  }
  const uint32_t option = index_is64 ? 3 : 2;  // LSL / UXTW
  word |= ((rm & 0x1F) << 16) | ((option & 0x7) << 13) | (1u << 12) |
          (2u << 10) | ((rn & 0x1F) << 5) | (rt & 0x1F);
  emit32(word);
}

// ---------------------------------------------------------- ClassLayout

const FieldLayout* ClassLayout::find_field(const std::string& name) const {
  for (const FieldLayout& field : fields) {
    if (field.name == name) return &field;
  }
  return nullptr;
}

}  // namespace tiedirect

namespace tiedirect {

// ------------------------------------------------------- FunctionEmitter

namespace {

// Diagnostic codes for backend failures (domain TD-N-*, §0.5).
constexpr const char* kErrUnsupported = "TD-N-201";  // unsupported IR form
constexpr const char* kErrAllocNotClass = "TD-N-202";
constexpr const char* kErrUnknownClass = "TD-N-203";
constexpr const char* kErrUnknownField = "TD-N-204";
constexpr const char* kErrBadSlot = "TD-N-205";
constexpr const char* kErrBranchRange = "TD-N-207";

// Trap runtime symbols (design §4.7, C-N42: hidden (file_id, line) args).
constexpr const char* kTrapDivZero = "td_panic_div_zero";
constexpr const char* kTrapNull = "td_panic_null";
constexpr const char* kTrapBounds = "td_panic_bounds";
constexpr const char* kTrapCast = "td_panic_cast";

// Float scratch register used inside move_call_args: v16. It is safe
// there because no float temporary is live across a call (regalloc
// force-spills cross-call intervals), and any interval starting after
// the call has no value yet. d0/d1 must NOT be used as scratch there:
// they already hold earlier float arguments.
inline constexpr unsigned kFloatCallScratch = 16;

std::string file_path_for(const IrModule& module, const SourceRange& range) {
  if (range.begin.file < module.files.size()) {
    return module.files[range.begin.file];
  }
  return "";
}

}  // namespace

// Emits one function's code into a CodeBuffer.
class FunctionEmitter {
 public:
  FunctionEmitter(const IrFunction& fn, const RegAllocResult& alloc,
                  const FrameLayout& frame, const IselContext& ctx)
      : fn_(fn),
        alloc_(alloc),
        frame_(frame),
        ctx_(ctx),
        code_(),
        lines_(),
        arg_layout_(layout_args(fn.signature)) {}

  FunctionCode run() {
    buf().set_next_label(static_cast<uint32_t>(fn_.blocks.size()));
    emit_prologue();
    for (const IrBasicBlock& block : fn_.blocks) {
      buf().bind_label(block.id);
      for (const IrInstruction& inst : block.instructions) {
        note_loc(inst.range);
        emit_instruction(inst);
      }
    }
    if (!buf().resolve_branches()) {
      report(kErrBranchRange, "分支目标超出范围：函数过大", fn_.range);
    }
    if (!buf().resolve_pools()) {
      report(kErrBranchRange, "浮点常量池超出范围：函数过大", fn_.range);
    }
    FunctionCode out;
    out.code = std::move(code_);
    out.lines = std::move(lines_);
    return out;
  }

 private:
  const IrFunction& fn_;
  const RegAllocResult& alloc_;
  const FrameLayout& frame_;
  const IselContext& ctx_;
  CodeBuffer code_;
  std::vector<LineRow> lines_;
  ArgLayout arg_layout_;

  CodeBuffer& buf() { return code_; }

  void report(const char* code, const std::string& message,
              const SourceRange& range) {
    if (ctx_.diags == nullptr) return;
    Diagnostic d;
    d.level = Diagnostic::Level::Error;
    d.code = code;
    d.message = message;
    d.range = range;
    if (ctx_.module != nullptr) {
      d.file_path = file_path_for(*ctx_.module, range);
    }
    ctx_.diags->report(d);
  }

  void note_loc(const SourceRange& range) {
    lines_.push_back(
        LineRow{static_cast<uint32_t>(buf().size_bytes()), range});
  }

  // -- operand materialization -------------------------------------------
  const TempLoc& temp_loc(uint32_t temp_id) const {
    static const TempLoc kEmpty;
    if (temp_id < alloc_.temp_locs.size()) return alloc_.temp_locs[temp_id];
    return kEmpty;
  }

  // Register holding an integer operand (temp reg, or scratch 16/17).
  unsigned operand_reg(const IrValue& v, unsigned scratch) {
    switch (v.kind) {
      case IrValue::Kind::Temp: {
        const TempLoc& loc = temp_loc(v.id);
        if (loc.in_reg) return loc.reg;
        buf().ldur(scratch, kFramePointerReg,
                   frame_.spill_offset(loc.spill_slot), v.type);
        return scratch;
      }
      case IrValue::Kind::ConstInt: {
        if (type_size_bytes(v.type) <= 4) {
          buf().mov_const32(scratch,
                            static_cast<uint32_t>(v.int_value & 0xFFFFFFFF));
        } else {
          buf().mov_const64(scratch, static_cast<uint64_t>(v.int_value));
        }
        return scratch;
      }
      case IrValue::Kind::ConstBool: {
        buf().movz(scratch, v.bool_value ? 1 : 0, 0, false);
        return scratch;
      }
      case IrValue::Kind::ConstNull: {
        buf().movz(scratch, 0, 0, true);
        return scratch;
      }
      case IrValue::Kind::StringLit: {
        load_string_address(scratch, v.id);
        return scratch;
      }
      case IrValue::Kind::GlobalRef: {
        // A GlobalRef value IS the symbol address (e.g. a handler
        // function pointer), not a pointer to it.
        load_function_address(scratch, v.name);
        return scratch;
      }
      case IrValue::Kind::Param: {
        return param_reg(v, scratch, false);
      }
      default:
        break;
    }
    report(kErrUnsupported, "整数操作数不是整数值", fn_.range);
    buf().movz(scratch, 0, 0, true);
    return scratch;
  }

  // Register holding a float operand (v-reg, or scratch d0/d1).
  unsigned operand_freg(const IrValue& v, unsigned scratch) {
    switch (v.kind) {
      case IrValue::Kind::Temp: {
        const TempLoc& loc = temp_loc(v.id);
        if (loc.in_reg) return loc.reg;
        buf().ldur(scratch, kFramePointerReg,
                   frame_.spill_offset(loc.spill_slot), v.type);
        return scratch;
      }
      case IrValue::Kind::ConstFloat: {
        const bool is_double = v.type.kind == IrTypeKind::F64;
        uint64_t bits = 0;
        if (is_double) {
          std::memcpy(&bits, &v.float_value, 8);
        } else {
          const float f = static_cast<float>(v.float_value);
          uint32_t b32 = 0;
          std::memcpy(&b32, &f, 4);
          bits = b32;
        }
        buf().emit_load_float_literal(scratch, bits, is_double);
        return scratch;
      }
      case IrValue::Kind::Param: {
        return param_reg(v, scratch, true);
      }
      default:
        break;
    }
    report(kErrUnsupported, "浮点操作数不是浮点值", fn_.range);
    buf().emit_load_float_literal(scratch, 0,
                                  v.type.kind == IrTypeKind::F64);
    return scratch;
  }

  // Incoming parameter N, read from its AAPCS64 location (register or
  // incoming stack slot). Only valid at the function entry: the IR
  // copies parameters into slots immediately (§3.4 #3), so a Param
  // value never appears after the entry block.
  unsigned param_reg(const IrValue& v, unsigned scratch, bool is_float) {
    if (v.id >= arg_layout_.params.size()) {
      report(kErrBadSlot, "参数编号超出签名范围", fn_.range);
      buf().movz(scratch, 0, 0, true);
      return scratch;
    }
    const ParamLoc& loc = arg_layout_.params[v.id];
    if (loc.in_reg) {
      // The argument register is the value; move it only when the
      // caller needs it in the scratch register.
      if (loc.reg == scratch) return scratch;
      if (is_float) {
        buf().fmov(scratch, loc.reg, v.type.kind == IrTypeKind::F64);
      } else {
        buf().mov_reg(scratch, loc.reg, true);
      }
      return scratch;
    }
    // Incoming stack argument at [x29, #16 + stack_offset] (the caller
    // pushed it above the saved FP/LR pair).
    const uint32_t src_off = 16 + loc.stack_offset;
    load_mem(scratch, kFramePointerReg, src_off, v.type);
    return scratch;
  }

  // Materialize a value directly into `dest` (argument / return
  // register). `float_scratch` is the scratch v-register for float
  // constants / spills; callers that already hold float arguments in
  // d0-d7 pass kFloatCallScratch, everyone else passes 0.
  void materialize_into(const IrValue& v, unsigned dest, bool is_float,
                        unsigned float_scratch) {
    if (is_float) {
      const unsigned src = operand_freg(v, float_scratch);
      if (src != dest) {
        buf().fmov(dest, src, v.type.kind == IrTypeKind::F64);
      }
      return;
    }
    // Integer / reference / bool.
    switch (v.kind) {
      case IrValue::Kind::Temp: {
        const TempLoc& loc = temp_loc(v.id);
        if (loc.in_reg) {
          if (loc.reg != dest) buf().mov_reg(dest, loc.reg, true);
        } else {
          buf().ldur(dest, kFramePointerReg,
                     frame_.spill_offset(loc.spill_slot), v.type);
        }
        return;
      }
      case IrValue::Kind::ConstInt: {
        if (type_size_bytes(v.type) <= 4) {
          buf().mov_const32(dest,
                            static_cast<uint32_t>(v.int_value & 0xFFFFFFFF));
        } else {
          buf().mov_const64(dest, static_cast<uint64_t>(v.int_value));
        }
        return;
      }
      case IrValue::Kind::ConstBool:
        buf().movz(dest, v.bool_value ? 1 : 0, 0, false);
        return;
      case IrValue::Kind::ConstNull:
        buf().movz(dest, 0, 0, true);
        return;
      case IrValue::Kind::StringLit:
        load_string_address(dest, v.id);
        return;
      case IrValue::Kind::GlobalRef:
        load_function_address(dest, v.name);
        return;
      case IrValue::Kind::Param: {
        const unsigned src = param_reg(v, dest, false);
        if (src != dest) buf().mov_reg(dest, src, true);
        return;
      }
      default:
        break;
    }
    report(kErrUnsupported, "参数/返回值不是期望类型的值", fn_.range);
    buf().movz(dest, 0, 0, true);
  }

  // -- helpers ------------------------------------------------------------
  // Destination register to compute a result into: the allocated register,
  // or the scratch register when the result is spilled (caller stores it).
  unsigned result_dest(const IrInstruction& inst, bool is_float) {
    if (inst.result.kind != IrValue::Kind::Temp) {
      return is_float ? 0 : kScratchReg0;
    }
    const TempLoc& loc = temp_loc(inst.result.id);
    if (loc.in_reg) return loc.reg;
    return is_float ? 0 : kScratchReg0;
  }

  // After computing a result into `computed`, store it to its spill slot
  // when the result temp is spilled.
  void finish_result(const IrInstruction& inst, unsigned computed,
                     bool is_float) {
    if (inst.result.kind != IrValue::Kind::Temp) return;
    const TempLoc& loc = temp_loc(inst.result.id);
    if (loc.in_reg) return;
    buf().stur(computed, kFramePointerReg,
               frame_.spill_offset(loc.spill_slot), inst.result.type);
    (void)is_float;
  }

  void load_string_address(unsigned rd, uint32_t string_id) {
    uint32_t offset = 0;
    if (ctx_.string_offsets != nullptr) {
      auto it = ctx_.string_offsets->find(string_id);
      if (it != ctx_.string_offsets->end()) offset = it->second;
    }
    buf().adrp_add(rd, ".rodata.str", offset);
  }

  // Address of a function (GlobalRef): the function lives in its own
  // .text.<mangled> section in this module, so address it through the
  // section symbol. adrp against the (global, preemptible) function
  // symbol is not PIC-legal: ld rejects R_AARCH64_ADR_PREL_PG_HI21
  // against it when linking a shared object (D-BE-6). An external
  // function (another TU) has no section here; the symbol form is kept
  // for it (a GOT load is stage-2 work).
  void load_function_address(unsigned rd, const std::string& qualified_name) {
    if (ctx_.module != nullptr) {
      for (const IrFunction& f : ctx_.module->functions) {
        if (f.qualified_name == qualified_name) {
          buf().adrp_add(rd, ".text." + mangle_name(qualified_name), 0);
          return;
        }
      }
    }
    buf().adrp_add_symbol(rd, mangle_name(qualified_name));
  }

  // Address of a .bss/.data global or static field: look up its section
  // in ctx_.global_sections (filled by the backend for every global and
  // static field) and address it through the section symbol (D-BE-6).
  // Returns false (after reporting) when the symbol is unknown.
  bool load_static_address(unsigned rd, const IrInstruction& inst) {
    if (ctx_.global_sections != nullptr) {
      auto it = ctx_.global_sections->find(inst.symbol);
      if (it != ctx_.global_sections->end()) {
        buf().adrp_add(rd, it->second, 0);
        return true;
      }
    }
    report(kErrUnknownField,
           "找不到静态字段 '" + inst.symbol + "'（不在模块全局表里）",
           inst.range);
    return false;
  }

  // Load from [base_reg + byte_offset] into dest, typed. Uses the
  // unsigned-offset form when it fits, else computes the address in x17.
  void load_mem(unsigned dest, unsigned base_reg, uint32_t byte_offset,
                const IrType& ty) {
    if (mem_imm_fits(byte_offset, ty)) {
      buf().ldr_imm(dest, base_reg, byte_offset, ty);
      return;
    }
    buf().mov_const64(kScratchReg1, byte_offset);
    buf().add_reg(kScratchReg1, base_reg, kScratchReg1, true);
    buf().ldr_imm(dest, kScratchReg1, 0, ty);
  }

  void store_mem(unsigned src, unsigned base_reg, uint32_t byte_offset,
                 const IrType& ty) {
    if (mem_imm_fits(byte_offset, ty)) {
      buf().str_imm(src, base_reg, byte_offset, ty);
      return;
    }
    buf().mov_const64(kScratchReg1, byte_offset);
    buf().add_reg(kScratchReg1, base_reg, kScratchReg1, true);
    buf().str_imm(src, kScratchReg1, 0, ty);
  }

  // Load from the frame ([x29 + offset], offset negative) into dest.
  void load_frame(unsigned dest, int32_t offset, const IrType& ty) {
    if (offset >= -256 && offset <= 255) {
      buf().ldur(dest, kFramePointerReg, offset, ty);
      return;
    }
    buf().mov_const64(kScratchReg1, static_cast<uint64_t>(-offset));
    buf().sub_reg(kScratchReg1, kFramePointerReg, kScratchReg1, true);
    buf().ldr_imm(dest, kScratchReg1, 0, ty);
  }

  void store_frame(unsigned src, int32_t offset, const IrType& ty) {
    if (offset >= -256 && offset <= 255) {
      buf().stur(src, kFramePointerReg, offset, ty);
      return;
    }
    buf().mov_const64(kScratchReg1, static_cast<uint64_t>(-offset));
    buf().sub_reg(kScratchReg1, kFramePointerReg, kScratchReg1, true);
    buf().str_imm(src, kScratchReg1, 0, ty);
  }

  const ClassLayout* find_class(const std::string& qualified_name,
                                const SourceRange& range) {
    if (ctx_.class_layouts == nullptr) return nullptr;
    auto it = ctx_.class_layouts->find(qualified_name);
    if (it == ctx_.class_layouts->end()) {
      report(kErrUnknownClass,
             "找不到类 '" + qualified_name + "'（布局需要完整继承链）",
             range);
      return nullptr;
    }
    return &it->second;
  }

  const IrClass* find_ir_class(const std::string& qualified_name) const {
    if (ctx_.module == nullptr) return nullptr;
    for (const IrClass& cls : ctx_.module->classes) {
      if (cls.qualified_name == qualified_name) return &cls;
    }
    return nullptr;
  }

  // True when `candidate` is `target` or derives from it (base chain).
  bool is_subclass_or_self(const std::string& candidate,
                           const std::string& target) const {
    std::string cur = candidate;
    for (int depth = 0; depth < 64; ++depth) {
      if (cur == target) return true;
      const IrClass* cls = find_ir_class(cur);
      if (cls == nullptr || cls->base_name.empty()) return false;
      cur = cls->base_name;
    }
    return false;  // inheritance cycle; the backend rejects it elsewhere
  }

  // Section holding a class's vtable (its address is the vtable pointer).
  static std::string vtable_section(const std::string& qualified_name) {
    return ".data.rel.ro." + mangle_name(qualified_name) + ".vtable";
  }

  // Load a class's vtable address into rd (adrp + add against the
  // vtable section).
  void load_vtable_address(unsigned rd, const std::string& qualified_name) {
    buf().adrp_add(rd, vtable_section(qualified_name), 0);
  }

  // Call a trap runtime function with the hidden (file_id, line)
  // position arguments (design C-N42). x0 = file_id, x1 = line.
  void emit_trap_call(const char* symbol, const SourceRange& range) {
    buf().mov_const32(0, range.begin.file);
    buf().mov_const32(1, range.begin.line);
    buf().bl_symbol(symbol);
  }

  // -- prologue / epilogue -------------------------------------------------
  void emit_prologue() {
    if (!frame_.needs_frame) return;
    buf().push_fp_lr();
    buf().mov_reg(kFramePointerReg, kStackPointerReg, true);
    if (frame_.frame_size > 0) {
      buf().sub_imm(kStackPointerReg, kStackPointerReg, frame_.frame_size,
                    true);
    }
    // Parameters are slots (§3.4 rule 3): move incoming args into them.
    // The IR also emits explicit StoreLocal(Param) copies at entry; this
    // store is idempotent with them and keeps hand-written IR working.
    const uint32_t num_params =
        static_cast<uint32_t>(fn_.params.size());
    for (uint32_t i = 0; i < num_params; ++i) {
      const ParamLoc& loc = arg_layout_.params[i];
      const IrType& ty = fn_.params[i].type;
      const int32_t slot_off = frame_.local_offset(i);
      if (loc.in_reg) {
        // Incoming argument register -> frame slot (stur works for both
        // integer and float views: the register number is the same).
        buf().stur(loc.reg, kFramePointerReg, slot_off, ty);
      } else {
        // Incoming stack argument at [x29, #16 + stack_offset].
        const uint32_t src_off = 16 + loc.stack_offset;
        load_mem(kScratchReg0, kFramePointerReg, src_off, ty);
        buf().stur(kScratchReg0, kFramePointerReg, slot_off, ty);
      }
    }
  }

  void emit_epilogue() {
    if (!frame_.needs_frame) {
      buf().ret();
      return;
    }
    buf().mov_sp_from_fp();
    buf().pop_fp_lr();
    buf().ret();
  }

  // -- calls ----------------------------------------------------------------
  // Move call arguments into their AAPCS64 locations. `operands` aligns
  // with `layout.params` (params[0] is `this` when present).
  void move_call_args(const std::vector<IrValue>& operands,
                      const ArgLayout& layout) {
    for (size_t i = 0; i < operands.size() && i < layout.params.size();
         ++i) {
      const ParamLoc& loc = layout.params[i];
      const IrValue& value = operands[i];
      if (loc.in_reg) {
        materialize_into(value, loc.reg, loc.is_float, kFloatCallScratch);
      } else {
        const uint32_t sp_off =
            frame_.frame_size - frame_.outgoing_size + loc.stack_offset;
        if (loc.is_float) {
          const unsigned src = operand_freg(value, kFloatCallScratch);
          buf().str_imm(src, kStackPointerReg, sp_off, value.type);
        } else {
          const unsigned src = operand_reg(value, kScratchReg0);
          buf().str_imm(src, kStackPointerReg, sp_off, value.type);
        }
      }
    }
  }

  // Move the return value out of x0/d0 into the result location.
  void move_call_result(const IrInstruction& inst) {
    if (inst.result.kind != IrValue::Kind::Temp) return;
    const RetLoc ret = layout_ret(inst.signature.return_type);
    if (ret.kind == RetLoc::Kind::Void) return;
    const bool is_float = ret.kind == RetLoc::Kind::FloatReg;
    const TempLoc& loc = temp_loc(inst.result.id);
    if (loc.in_reg) {
      if (is_float) {
        if (loc.reg != 0) buf().fmov(loc.reg, 0, true);
      } else {
        if (loc.reg != 0) buf().mov_reg(loc.reg, 0, true);
      }
      return;
    }
    buf().stur(0, kFramePointerReg, frame_.spill_offset(loc.spill_slot),
               inst.result.type);
  }

  void emit_call(const IrInstruction& inst, const std::string& symbol) {
    const ArgLayout layout = layout_args(inst.signature);
    move_call_args(inst.operands, layout);
    buf().bl_symbol(symbol);
    move_call_result(inst);
  }

  void emit_call_virtual(const IrInstruction& inst) {
    if (inst.operands.empty()) {
      report(kErrUnsupported, "虚方法调用缺少接收者", inst.range);
      buf().udf();
      return;
    }
    const IrValue& receiver = inst.operands[0];
    const unsigned recv_reg = operand_reg(receiver, kScratchReg0);
    // Load the vtable entry: [recv, #0] -> vtable, [vtable, #slot*8].
    // The target stays in x17 across move_call_args: that path only
    // uses x16 as its integer scratch (and v16 for floats).
    buf().ldr_imm(kScratchReg1, recv_reg, 0, ir_type(IrTypeKind::Ptr));
    const uint32_t entry_offset = inst.slot * 8;
    if (mem_imm_fits(entry_offset, ir_type(IrTypeKind::Ptr))) {
      buf().ldr_imm(kScratchReg1, kScratchReg1, entry_offset,
                    ir_type(IrTypeKind::Ptr));
    } else {
      buf().mov_const64(kScratchReg0, entry_offset);
      buf().add_reg(kScratchReg1, kScratchReg1, kScratchReg0, true);
      buf().ldr_imm(kScratchReg1, kScratchReg1, 0, ir_type(IrTypeKind::Ptr));
    }
    // Move arguments (receiver first, into x0 as `this`).
    const ArgLayout layout = layout_args(inst.signature);
    move_call_args(inst.operands, layout);
    buf().blr(kScratchReg1);
    move_call_result(inst);
  }

  // -- $code synthetic method call (stage-3 W4) ---------------------------
  // Find a string's .rodata.str offset by content (the IR builder
  // interns the $code class/method/descriptor strings; the isel looks
  // them up by content because CallCode carries names, not ids).
  bool string_offset_by_content(const std::string& content,
                                uint32_t& offset) const {
    if (ctx_.module == nullptr || ctx_.string_offsets == nullptr)
      return false;
    for (uint32_t i = 0; i < ctx_.module->string_table.size(); ++i) {
      if (ctx_.module->string_table[i] != content) continue;
      auto it = ctx_.string_offsets->find(i);
      if (it == ctx_.string_offsets->end()) return false;
      offset = it->second;
      return true;
    }
    return false;
  }

  // Lower a CallCode (a $code synthetic-method call) to one JNI call:
  // td_jni_load_app_class (Activity class loader, C-2) -> cached
  // global class ref -> GetStaticMethodID -> CallStatic<Type>MethodA
  // (emit_jni_call's app-class variant). The arguments must survive
  // the td_jni_env call (a call clobbers caller-saved registers, and
  // the source temps may sit in them): each argument is materialized
  // into a scratch and stored to a temporary stack area first, then
  // td_jni_env is called, then the arguments are loaded back into the
  // JNI argument registers. The area is freed after emit_jni_call
  // (whose own frame is balanced inside).
  void emit_code_call(const IrInstruction& inst) {
    // Symbol form: "code<N>:$code$<M>".
    if (inst.symbol.compare(0, 5, "code<") != 0) {
      report(kErrUnsupported, "合成方法调用符号形态非法: " + inst.symbol,
             inst.range);
      buf().udf();
      return;
    }
    size_t pos = 5;
    uint32_t site_id = 0;
    bool any_digit = false;
    while (pos < inst.symbol.size() && inst.symbol[pos] >= '0' &&
           inst.symbol[pos] <= '9') {
      site_id = site_id * 10 + static_cast<uint32_t>(inst.symbol[pos] - '0');
      ++pos;
      any_digit = true;
    }
    if (!any_digit || pos + 1 >= inst.symbol.size() ||
        inst.symbol[pos] != '>' || inst.symbol[pos + 1] != ':') {
      report(kErrUnsupported, "合成方法调用符号形态非法: " + inst.symbol,
             inst.range);
      buf().udf();
      return;
    }
    const std::string method_name = inst.symbol.substr(pos + 2);
    if (!inst.has_signature) {
      report(kErrUnsupported, "合成方法调用缺少完整签名", inst.range);
      buf().udf();
      return;
    }
    const std::string descriptor = ir_signature_descriptor(inst.signature);
    if (descriptor.empty()) {
      report(kErrUnsupported, "合成方法签名无 DEX 描述符（Task/Ptr 参数）",
             inst.range);
      buf().udf();
      return;
    }
    // Dotted holder name (loadClass takes the binary name, dots).
    std::string dotted = inst.class_name;
    std::replace(dotted.begin(), dotted.end(), '/', '.');
    uint32_t class_off = 0, method_off = 0, desc_off = 0;
    if (!string_offset_by_content(dotted, class_off) ||
        !string_offset_by_content(method_name, method_off) ||
        !string_offset_by_content(descriptor, desc_off)) {
      report(kErrUnsupported, "合成方法字符串未入字符串表（IR 不一致）",
             inst.range);
      buf().udf();
      return;
    }
    // Argument registers for emit_jni_call (caller-saved, excluding
    // x0 (env) and x16/x17 (the emitter's scratch)).
    static const unsigned kIntArgRegs[] = {9, 10, 11, 12, 13, 14, 15,
                                           1, 2, 3, 4, 5, 6, 7, 8};
    static const unsigned kFloatArgRegs[] = {16, 17, 18, 19, 20, 21, 22, 23,
                                             0,  1,  2,  3,  4,  5,  6,  7,
                                             24, 25, 26, 27, 28, 29, 30, 31};
    const size_t num_args = inst.operands.size();
    size_t num_int = 0, num_float = 0;
    for (const IrValue& v : inst.operands) {
      if (is_float_type(v.type)) ++num_float; else ++num_int;
    }
    if (num_int > sizeof(kIntArgRegs) / sizeof(kIntArgRegs[0]) ||
        num_float > sizeof(kFloatArgRegs) / sizeof(kFloatArgRegs[0])) {
      report(kErrUnsupported,
             "合成方法实参过多（原生 JNI 调用上限 15 整数 / 24 浮点）",
             inst.range);
      buf().udf();
      return;
    }
    const uint32_t temp_size =
        static_cast<uint32_t>((num_args * 8 + 15) / 16 * 16);
    if (temp_size > 0)
      buf().sub_imm(kStackPointerReg, kStackPointerReg, temp_size, true);
    for (size_t i = 0; i < num_args; ++i) {
      const IrValue& v = inst.operands[i];
      const uint32_t off = static_cast<uint32_t>(i * 8);
      if (is_float_type(v.type)) {
        const unsigned src = operand_freg(v, 0);
        buf().str_imm(src, kStackPointerReg, off, v.type);
      } else {
        const unsigned src = operand_reg(v, kScratchReg0);
        buf().str_imm(src, kStackPointerReg, off, v.type);
      }
    }
    // env = td_jni_env() (x0).
    buf().bl_symbol("td_jni_env");
    std::vector<JniArg> args;
    args.reserve(num_args);
    size_t int_idx = 0, float_idx = 0;
    for (size_t i = 0; i < num_args; ++i) {
      const IrValue& v = inst.operands[i];
      const uint32_t off = static_cast<uint32_t>(i * 8);
      JniArg arg;
      if (is_float_type(v.type)) {
        arg.reg = kFloatArgRegs[float_idx++];
        arg.is_float = true;
        arg.is_64bit = v.type.kind == IrTypeKind::F64;
        buf().ldr_imm(arg.reg, kStackPointerReg, off, v.type);
      } else {
        arg.reg = kIntArgRegs[int_idx++];
        arg.is_float = false;
        arg.is_64bit = type_size_bytes(v.type) > 4 ||
                       is_reference_type(v.type);
        buf().ldr_imm(arg.reg, kStackPointerReg, off, v.type);
      }
      args.push_back(arg);
    }
    JniCallSite site;
    site.id = kJniCodeSiteBase + site_id;
    site.method.class_binary_name = inst.class_name;
    site.method.method_name = method_name;
    site.method.descriptor = descriptor;
    site.method.is_static = true;
    site.method.return_type = inst.signature.return_type;
    site.use_app_class_loader = true;
    emit_jni_call(buf(), site, 0, 0, args, class_off, method_off, desc_off);
    if (temp_size > 0)
      buf().add_imm(kStackPointerReg, kStackPointerReg, temp_size, true);
    move_call_result(inst);
  }

  // Lower a LoadClass (#cls<…> class object) to a runtime call:
  // td_jni_load_app_class(dotted_name) returns a local ref, valid in
  // the current JNI frame (the Class object is consumed immediately
  // as a CallCode argument). A NULL load (class missing) leaves a
  // NULL result; the helper already described + cleared the
  // exception and set the last error.
  void emit_load_class(const IrInstruction& inst) {
    std::string dotted = inst.class_name;
    std::replace(dotted.begin(), dotted.end(), '/', '.');
    uint32_t name_off = 0;
    if (!string_offset_by_content(dotted, name_off)) {
      report(kErrUnsupported, "类名字符串未入字符串表（IR 不一致）",
             inst.range);
      buf().udf();
      return;
    }
    buf().adrp_add(0, ".rodata.str", name_off);
    buf().bl_symbol("td_jni_load_app_class");
    const unsigned dest = result_dest(inst, false);
    if (dest != 0) buf().mov_reg(dest, 0, true);
    finish_result(inst, dest, false);
  }

  // -- one instruction ------------------------------------------------------
  void emit_instruction(const IrInstruction& inst) {
    switch (inst.op) {
      case IrOp::Nop:
        return;
      case IrOp::Unreachable:
        buf().udf();
        return;
      case IrOp::ConstInt: {
        // Immediate in operands[0] when present (the .tir reading),
        // else in the result value.
        int64_t value = 0;
        bool found = false;
        if (!inst.operands.empty() &&
            inst.operands[0].kind == IrValue::Kind::ConstInt) {
          value = inst.operands[0].int_value;
          found = true;
        } else if (inst.result.kind == IrValue::Kind::Temp &&
                   inst.result.int_value != 0) {
          value = inst.result.int_value;
          found = true;
        } else if (inst.result.kind == IrValue::Kind::Temp) {
          value = 0;  // a zero constant carries no immediate anywhere
          found = true;
        }
        if (!found) {
          report(kErrUnsupported, "整数常量缺少常量值", inst.range);
          buf().udf();
          return;
        }
        const unsigned dest = result_dest(inst, false);
        if (type_size_bytes(inst.result.type) <= 4) {
          buf().mov_const32(dest,
                            static_cast<uint32_t>(value & 0xFFFFFFFF));
        } else {
          buf().mov_const64(dest, static_cast<uint64_t>(value));
        }
        finish_result(inst, dest, false);
        return;
      }
      case IrOp::ConstString: {
        // String table id in operands[0] when present, else result.id.
        uint32_t string_id = 0;
        bool found = false;
        if (!inst.operands.empty() &&
            inst.operands[0].kind == IrValue::Kind::StringLit) {
          string_id = inst.operands[0].id;
          found = true;
        } else if (inst.result.kind == IrValue::Kind::Temp) {
          string_id = inst.result.id;
          found = true;
        }
        if (!found) {
          report(kErrUnsupported, "字符串常量缺少字符串表引用",
                 inst.range);
          buf().udf();
          return;
        }
        const unsigned dest = result_dest(inst, false);
        load_string_address(dest, string_id);
        finish_result(inst, dest, false);
        return;
      }
      case IrOp::Copy: {
        if (inst.operands.empty()) {
          report(kErrUnsupported, "复制缺少操作数", inst.range);
          buf().udf();
          return;
        }
        const IrValue& src = inst.operands[0];
        const bool is_float = is_float_type(inst.result.type);
        const unsigned dest = result_dest(inst, is_float);
        if (is_float) {
          const unsigned s = operand_freg(src, 0);
          if (s != dest) {
            buf().fmov(dest, s, inst.result.type.kind == IrTypeKind::F64);
          }
        } else {
          const unsigned s = operand_reg(src, kScratchReg0);
          if (s != dest) buf().mov_reg(dest, s, true);
        }
        finish_result(inst, dest, is_float);
        return;
      }
      case IrOp::Add:
      case IrOp::Sub:
      case IrOp::Mul:
      case IrOp::Div:
      case IrOp::Mod:
      case IrOp::And:
      case IrOp::Or:
      case IrOp::BitAnd:
      case IrOp::BitOr:
      case IrOp::Shl:
      case IrOp::Shr:
      case IrOp::ShrU:
        emit_arith(inst);
        return;
      case IrOp::Neg:
      case IrOp::Not:
        emit_unary(inst);
        return;
      case IrOp::Eq:
      case IrOp::Ne:
      case IrOp::Lt:
      case IrOp::Le:
      case IrOp::Gt:
      case IrOp::Ge:
        emit_compare(inst);
        return;
      case IrOp::Conv:
        emit_conv(inst);
        return;
      case IrOp::Bitcast:
        emit_bitcast(inst);
        return;
      case IrOp::IsInstance:
        emit_is_instance(inst);
        return;
      case IrOp::CheckNull: {
        if (inst.operands.empty()) {
          report(kErrUnsupported, "空检查缺少操作数", inst.range);
          buf().udf();
          return;
        }
        const unsigned reg = operand_reg(inst.operands[0], kScratchReg0);
        const uint32_t ok_label = buf().alloc_label();
        buf().cbnz_label(reg, ok_label, true);
        emit_trap_call(kTrapNull, inst.range);
        buf().bind_label(ok_label);
        return;
      }
      case IrOp::CheckBounds:
        emit_check_bounds(inst);
        return;
      case IrOp::CheckCast:
        emit_check_cast(inst);
        return;
      case IrOp::LoadField:
        emit_load_field(inst);
        return;
      case IrOp::StoreField:
        emit_store_field(inst);
        return;
      case IrOp::LoadStatic:
        emit_load_static(inst);
        return;
      case IrOp::StoreStatic:
        emit_store_static(inst);
        return;
      case IrOp::LoadLocal: {
        const bool is_float = is_float_type(inst.result.type);
        const unsigned dest = result_dest(inst, is_float);
        load_frame(dest, frame_.local_offset(inst.slot), inst.result.type);
        finish_result(inst, dest, is_float);
        return;
      }
      case IrOp::StoreLocal: {
        if (inst.operands.empty()) {
          report(kErrUnsupported, "局部变量写缺少值", inst.range);
          buf().udf();
          return;
        }
        const IrValue& value = inst.operands[0];
        const int32_t off = frame_.local_offset(inst.slot);
        if (is_float_type(value.type)) {
          const unsigned src = operand_freg(value, 0);
          store_frame(src, off, value.type);
        } else {
          const unsigned src = operand_reg(value, kScratchReg0);
          store_frame(src, off, value.type);
        }
        return;
      }
      case IrOp::LoadElem:
        emit_load_elem(inst);
        return;
      case IrOp::StoreElem:
        emit_store_elem(inst);
        return;
      case IrOp::ArrayLen:
        emit_array_len(inst);
        return;
      case IrOp::NewArray:
        emit_new_array(inst);
        return;
      case IrOp::Alloc:
        emit_alloc(inst);
        return;
      case IrOp::Call: {
        if (!inst.has_signature) {
          report(kErrUnsupported, "调用缺少完整签名", inst.range);
          buf().udf();
          return;
        }
        emit_call(inst, mangle_name(inst.symbol));
        return;
      }
      case IrOp::CallVirtual: {
        if (!inst.has_signature) {
          report(kErrUnsupported, "虚方法调用缺少完整签名", inst.range);
          buf().udf();
          return;
        }
        emit_call_virtual(inst);
        return;
      }
      case IrOp::CallBuiltin:
      case IrOp::CallNative: {
        if (!inst.has_signature) {
          report(kErrUnsupported, "运行时调用缺少完整签名", inst.range);
          buf().udf();
          return;
        }
        emit_call(inst, inst.symbol);
        return;
      }
      case IrOp::CallBinding:
        report(kErrUnsupported,
               "绑定调用（CallBinding）第 2 阶段交付：JNI 桥接未实现",
               inst.range);
        buf().udf();
        return;
      case IrOp::CallCode:  // stage-3 W4: $code 合成方法 -> JNI 调用
        emit_code_call(inst);
        return;
      case IrOp::LoadClass:  // stage-3 W4: #cls<…> -> 类加载器取类对象
        emit_load_class(inst);
        return;
      case IrOp::CallSuper:
      case IrOp::SynthNew:
        // No native lowering (stage-3 W3): super calls and synthetic
        // instantiation belong to synthetic DEX methods / the carrier
        // Activity (W4 wires them; W3 only lowers them to IR + DEX
        // templates).
        report(kErrUnsupported,
               "super 调用 / 合成类实例化（call_super / synth_new）第 3 段 "
               "W4 交付：原生侧无对应形态，须进合成 DEX 方法",
               inst.range);
        buf().udf();
        return;
      case IrOp::Throw:
      case IrOp::MoveException:
        // No native exception unwinding (stage-3 W2): `throw` /
        // try-catch belong to synthetic DEX methods (W4). A @code
        // block with try/throw inside a native method cannot execute
        // until W4 extracts it.
        report(kErrUnsupported,
               "异常指令（throw / move_exception）第 3 段 W4 交付：原生侧"
               "无异常展开，须进合成 DEX 方法",
               inst.range);
        buf().udf();
        return;
      case IrOp::Xor:
      case IrOp::Box:
      case IrOp::Unbox:
        report(kErrUnsupported, "不支持的 IR 指令", inst.range);
        buf().udf();
        return;
      case IrOp::Jump: {
        if (inst.operands.empty() ||
            inst.operands[0].kind != IrValue::Kind::ConstInt) {
          report(kErrUnsupported, "无条件跳转缺少目标块", inst.range);
          buf().udf();
          return;
        }
        buf().b_label(static_cast<uint32_t>(inst.operands[0].int_value));
        return;
      }
      case IrOp::Branch: {
        emit_branch(inst);
        return;
      }
      case IrOp::Return: {
        emit_return(inst);
        return;
      }
      case IrOp::Suspend:
        // 第 4 阶段 C5：Suspend 是状态机挂起点终结符。C4 的降法已在
        // Suspend 之前把已提升的局部变量与下一段号存进帧
        // （StoreField 到帧字段），故原生展开只剩返回序列：恢复调用方
        // 栈帧并返回调度器（热启动的同步 Call，或 td_task_resume 的
        // 恢复调用）。操作数 [0]（被等任务）/[1]（下一段标号）只作
        // ir_verify 的核对之用（TD-I-104），原生侧不再读取；恢复时
        // 入口函数按帧 __state 重新分发（见 dispatch 块）。
        emit_suspend(inst);
        return;
    }
    report(kErrUnsupported, "不支持的 IR 指令", inst.range);
    buf().udf();
  }

  // -- per-op emission ------------------------------------------------------
  void emit_arith(const IrInstruction& inst) {
    if (inst.operands.size() < 2) {
      report(kErrUnsupported, "二元运算缺少操作数", inst.range);
      buf().udf();
      return;
    }
    const bool is_float = is_float_type(inst.result.type);
    const bool is64 = type_size_bytes(inst.result.type) > 4 || is_float ||
                      is_reference_type(inst.result.type);
    const IrValue& lhs = inst.operands[0];
    const IrValue& rhs = inst.operands[1];
    if (is_float) {
      if (inst.op != IrOp::Add && inst.op != IrOp::Sub &&
          inst.op != IrOp::Mul && inst.op != IrOp::Div) {
        report(kErrUnsupported, "浮点运算不支持该运算符", inst.range);
        buf().udf();
        return;
      }
      const bool is_double = inst.result.type.kind == IrTypeKind::F64;
      const unsigned rn = operand_freg(lhs, 0);
      const unsigned rm = operand_freg(rhs, 1);
      const unsigned dest = result_dest(inst, true);
      switch (inst.op) {
        case IrOp::Add: buf().fadd(dest, rn, rm, is_double); break;
        case IrOp::Sub: buf().fsub(dest, rn, rm, is_double); break;
        case IrOp::Mul: buf().fmul(dest, rn, rm, is_double); break;
        case IrOp::Div: buf().fdiv(dest, rn, rm, is_double); break;
        default: break;
      }
      finish_result(inst, dest, true);
      return;
    }
    const unsigned dest = result_dest(inst, false);
    if (inst.op == IrOp::Div) {
      emit_div(inst, dest, is64);
      return;
    }
    if (inst.op == IrOp::Mod) {
      emit_mod(inst, dest, is64);
      return;
    }
    if (inst.op == IrOp::And || inst.op == IrOp::Or ||
        inst.op == IrOp::BitAnd || inst.op == IrOp::BitOr) {
      const unsigned rn = operand_reg(lhs, kScratchReg0);
      const unsigned rm = operand_reg(rhs, kScratchReg1);
      if (inst.op == IrOp::And || inst.op == IrOp::BitAnd) {
        buf().and_reg(dest, rn, rm, is64);
      } else {
        buf().orr_reg(dest, rn, rm, is64);
      }
      finish_result(inst, dest, false);
      return;
    }
    // 移位（第 4 阶段 Q_rsqrt，S4-Q-2/Q-6）：<< 用 LSLV；>> 按左操作数
    // 符号用 ASRV（有符号）/ LSRV（无符号）；>>>（ShrU）恒用 LSRV；
    // i32 用 w 形态、i64 用 x 形态；移位量取 rhs 寄存器，硬件取低 6 位
    // 掩码（不检查、不 trap）。
    if (inst.op == IrOp::Shl || inst.op == IrOp::Shr ||
        inst.op == IrOp::ShrU) {
      const unsigned rn = operand_reg(lhs, kScratchReg0);
      const unsigned rm = operand_reg(rhs, kScratchReg1);
      if (inst.op == IrOp::Shl) {
        buf().lslv(dest, rn, rm, is64);
      } else if (inst.op == IrOp::ShrU) {
        buf().lsrv(dest, rn, rm, is64);
      } else if (is_signed_integer_type(lhs.type)) {
        buf().asrv(dest, rn, rm, is64);
      } else {
        buf().lsrv(dest, rn, rm, is64);
      }
      finish_result(inst, dest, false);
      return;
    }
    // Add/Sub with a small constant second operand use the immediate form.
    if ((inst.op == IrOp::Add || inst.op == IrOp::Sub) &&
        rhs.kind == IrValue::Kind::ConstInt && rhs.int_value >= 0 &&
        rhs.int_value <= 4095) {
      const unsigned rn = operand_reg(lhs, kScratchReg0);
      if (inst.op == IrOp::Add) {
        buf().add_imm(dest, rn, static_cast<uint32_t>(rhs.int_value), is64);
      } else {
        buf().sub_imm(dest, rn, static_cast<uint32_t>(rhs.int_value), is64);
      }
      finish_result(inst, dest, false);
      return;
    }
    const unsigned rn = operand_reg(lhs, kScratchReg0);
    const unsigned rm = operand_reg(rhs, kScratchReg1);
    switch (inst.op) {
      case IrOp::Add: buf().add_reg(dest, rn, rm, is64); break;
      case IrOp::Sub: buf().sub_reg(dest, rn, rm, is64); break;
      case IrOp::Mul: buf().mul(dest, rn, rm, is64); break;
      default: break;
    }
    finish_result(inst, dest, false);
  }

  void emit_div(const IrInstruction& inst, unsigned dest, bool is64) {
    const IrValue& lhs = inst.operands[0];
    const IrValue& rhs = inst.operands[1];
    const unsigned rn = operand_reg(lhs, kScratchReg0);
    const unsigned rm = operand_reg(rhs, kScratchReg1);
    // Integer division by zero is a runtime trap (C-N6): check the
    // divisor, call td_panic_div_zero with the hidden (file_id, line)
    // position arguments (C-N42) when it is zero.
    const uint32_t trap_label = buf().alloc_label();
    const uint32_t end_label = buf().alloc_label();
    buf().cbz_label(rm, trap_label, is64);
    if (is_signed_integer_type(inst.result.type)) {
      buf().sdiv(dest, rn, rm, is64);
    } else {
      buf().udiv(dest, rn, rm, is64);
    }
    buf().b_label(end_label);
    buf().bind_label(trap_label);
    emit_trap_call(kTrapDivZero, inst.range);
    buf().bind_label(end_label);
    finish_result(inst, dest, false);
  }

  void emit_mod(const IrInstruction& inst, unsigned dest, bool is64) {
    const IrValue& lhs = inst.operands[0];
    const IrValue& rhs = inst.operands[1];
    const unsigned rn = operand_reg(lhs, kScratchReg0);
    const unsigned rm = operand_reg(rhs, kScratchReg1);
    // a % b == a - (a / b) * b; the zero-divisor trap is the same as Div.
    const uint32_t trap_label = buf().alloc_label();
    const uint32_t end_label = buf().alloc_label();
    buf().cbz_label(rm, trap_label, is64);
    // The quotient needs a holder that is neither operand register.
    // `dest` is a result temp register (distinct from rn/rm) when the
    // result is in a register; when the result is spilled, dest == x16
    // and the holder depends on which operands were spilled into x16/x17.
    const bool dest_in_reg =
        inst.result.kind == IrValue::Kind::Temp &&
        temp_loc(inst.result.id).in_reg;
    auto div_op = [&](unsigned q, unsigned a, unsigned b) {
      if (is_signed_integer_type(inst.result.type)) {
        buf().sdiv(q, a, b, is64);
      } else {
        buf().udiv(q, a, b, is64);
      }
    };
    if (dest_in_reg) {
      div_op(dest, rn, rm);
      buf().msub(dest, dest, rm, rn, is64);
    } else if (rn != kScratchReg0 && rm != kScratchReg1) {
      // Both operands in temp registers: x16 (dest) is a free holder.
      div_op(kScratchReg0, rn, rm);
      buf().msub(kScratchReg0, kScratchReg0, rm, rn, is64);
    } else if (rn == kScratchReg0 && rm != kScratchReg1) {
      // lhs spilled into x16, rhs in a temp register: quotient in x17.
      div_op(kScratchReg1, rn, rm);
      buf().msub(kScratchReg0, kScratchReg1, rm, rn, is64);
    } else if (rn != kScratchReg0 && rm == kScratchReg1) {
      // lhs in a temp register, rhs spilled into x17: quotient in x16.
      div_op(kScratchReg0, rn, rm);
      buf().msub(kScratchReg0, kScratchReg0, rm, rn, is64);
    } else {
      // Both operands spilled (rn == x16 is lhs, rm == x17 is rhs):
      // park lhs in the (not yet written) result spill slot, then
      // q = lhs / rhs, q*rhs, lhs - q*rhs.
      const TempLoc& loc = temp_loc(inst.result.id);
      buf().stur(kScratchReg0, kFramePointerReg,
                 frame_.spill_offset(loc.spill_slot), inst.result.type);
      div_op(kScratchReg0, rn, rm);
      buf().mul(kScratchReg0, kScratchReg0, rm, is64);
      buf().ldur(kScratchReg1, kFramePointerReg,
                 frame_.spill_offset(loc.spill_slot), inst.result.type);
      buf().sub_reg(kScratchReg0, kScratchReg1, kScratchReg0, is64);
    }
    buf().b_label(end_label);
    buf().bind_label(trap_label);
    emit_trap_call(kTrapDivZero, inst.range);
    buf().bind_label(end_label);
    finish_result(inst, dest, false);
  }

  void emit_unary(const IrInstruction& inst) {
    if (inst.operands.empty()) {
      report(kErrUnsupported, "一元运算缺少操作数", inst.range);
      buf().udf();
      return;
    }
    const IrValue& src = inst.operands[0];
    const bool is_float = is_float_type(inst.result.type);
    const unsigned dest = result_dest(inst, is_float);
    if (inst.op == IrOp::Neg) {
      if (is_float) {
        const unsigned s = operand_freg(src, 0);
        buf().fneg(dest, s, inst.result.type.kind == IrTypeKind::F64);
      } else {
        const unsigned s = operand_reg(src, kScratchReg0);
        // neg == sub rd, xzr, rm.
        buf().sub_reg(dest, kStackPointerReg, s,
                      type_size_bytes(inst.result.type) > 4);
      }
      finish_result(inst, dest, is_float);
      return;
    }
    // Not: bool is a logical not (0 <-> 1); integers are a bitwise not.
    if (src.type.kind == IrTypeKind::Bool) {
      const unsigned s = operand_reg(src, kScratchReg0);
      const uint32_t true_label = buf().alloc_label();
      const uint32_t end_label = buf().alloc_label();
      buf().cbnz_label(s, true_label, false);
      buf().movz(dest, 1, 0, false);
      buf().b_label(end_label);
      buf().bind_label(true_label);
      buf().movz(dest, 0, 0, false);
      buf().bind_label(end_label);
      finish_result(inst, dest, false);
      return;
    }
    if (is_float) {
      report(kErrUnsupported, "浮点数不支持逻辑非", inst.range);
      buf().udf();
      return;
    }
    const unsigned s = operand_reg(src, kScratchReg0);
    buf().mvn(dest, s, type_size_bytes(inst.result.type) > 4);
    finish_result(inst, dest, false);
  }

  void emit_compare(const IrInstruction& inst) {
    if (inst.operands.size() < 2) {
      report(kErrUnsupported, "比较缺少操作数", inst.range);
      buf().udf();
      return;
    }
    const IrValue& lhs = inst.operands[0];
    const IrValue& rhs = inst.operands[1];
    const bool is_float = is_float_type(lhs.type);
    if (is_float) {
      const bool is_double = lhs.type.kind == IrTypeKind::F64;
      const unsigned rn = operand_freg(lhs, 0);
      const unsigned rm = operand_freg(rhs, 1);
      buf().fcmp(rn, rm, is_double);
    } else {
      const bool is64 = type_size_bytes(lhs.type) > 4 ||
                        is_reference_type(lhs.type);
      if (rhs.kind == IrValue::Kind::ConstInt && rhs.int_value >= 0 &&
          rhs.int_value <= 4095) {
        const unsigned rn = operand_reg(lhs, kScratchReg0);
        buf().cmp_imm(rn, static_cast<uint32_t>(rhs.int_value), is64);
      } else {
        const unsigned rn = operand_reg(lhs, kScratchReg0);
        const unsigned rm = operand_reg(rhs, kScratchReg1);
        buf().cmp_reg(rn, rm, is64);
      }
    }
    // Integer csel/cset is excluded in stage 1 (§4.2): the boolean
    // result is produced with branches.
    const bool is_signed = is_signed_integer_type(lhs.type) ||
                           lhs.type.kind == IrTypeKind::Bool;
    Cond cond = Cond::Eq;
    switch (inst.op) {
      case IrOp::Eq: cond = Cond::Eq; break;
      case IrOp::Ne: cond = Cond::Ne; break;
      case IrOp::Lt: cond = is_signed ? Cond::Lt : Cond::Cc; break;
      case IrOp::Le: cond = is_signed ? Cond::Le : Cond::Ls; break;
      case IrOp::Gt: cond = is_signed ? Cond::Gt : Cond::Hi; break;
      case IrOp::Ge: cond = is_signed ? Cond::Ge : Cond::Cs; break;
      default: break;
    }
    const unsigned dest = result_dest(inst, false);
    const uint32_t true_label = buf().alloc_label();
    const uint32_t end_label = buf().alloc_label();
    buf().b_cond_label(cond, true_label);
    buf().movz(dest, 0, 0, false);
    buf().b_label(end_label);
    buf().bind_label(true_label);
    buf().movz(dest, 1, 0, false);
    buf().bind_label(end_label);
    finish_result(inst, dest, false);
  }

  // 位重解释（第 4 阶段 Q_rsqrt）：Bitcast 用 FMOV 同宽传送，无
  // 转换——整数→浮点 FMOV s/d, w/x；浮点→整数 FMOV w/x, s/d；
  // 同侧（i32→u32 等）为普通 mov / fmov。源与目标同宽已由
  // ir_verify 核对；此处不再检查宽度。
  void emit_bitcast(const IrInstruction& inst) {
    if (inst.operands.empty()) {
      report(kErrUnsupported, "位重解释缺少操作数", inst.range);
      buf().udf();
      return;
    }
    const IrValue& src = inst.operands[0];
    const IrType& src_ty = src.type;
    const IrType& dst_ty = inst.result.type;
    const bool src_float = is_float_type(src_ty);
    const bool dst_float = is_float_type(dst_ty);
    const bool is_double = src_ty.kind == IrTypeKind::F64 ||
                           dst_ty.kind == IrTypeKind::F64;
    if (src_float == dst_float) {
      const unsigned dest = result_dest(inst, dst_float);
      if (dst_float) {
        const unsigned s = operand_freg(src, 0);
        if (s != dest) buf().fmov(dest, s, is_double);
      } else {
        const unsigned s = operand_reg(src, kScratchReg0);
        if (s != dest) buf().mov_reg(dest, s, true);
      }
      finish_result(inst, dest, dst_float);
      return;
    }
    if (dst_float) {
      const unsigned s = operand_reg(src, kScratchReg0);
      const unsigned dest = result_dest(inst, true);
      buf().fmov_gp_to_fp(dest, s, is_double);
      finish_result(inst, dest, true);
      return;
    }
    const unsigned s = operand_freg(src, 0);
    const unsigned dest = result_dest(inst, false);
    buf().fmov_fp_to_gp(dest, s, is_double);
    finish_result(inst, dest, false);
  }

  void emit_conv(const IrInstruction& inst) {
    if (inst.operands.empty()) {
      report(kErrUnsupported, "转换缺少操作数", inst.range);
      buf().udf();
      return;
    }
    const IrValue& src = inst.operands[0];
    const IrType& src_ty = src.type;
    const IrType& dst_ty = inst.result.type;
    const unsigned dest = result_dest(inst, is_float_type(dst_ty));
    const uint32_t src_size = type_size_bytes(src_ty);
    const uint32_t dst_size = type_size_bytes(dst_ty);

    // Identity (same kind and width): plain move.
    if (src_ty.kind == dst_ty.kind) {
      if (is_float_type(dst_ty)) {
        const unsigned s = operand_freg(src, 0);
        if (s != dest) {
          buf().fmov(dest, s, dst_ty.kind == IrTypeKind::F64);
        }
      } else {
        const unsigned s = operand_reg(src, kScratchReg0);
        if (s != dest) buf().mov_reg(dest, s, true);
      }
      finish_result(inst, dest, is_float_type(dst_ty));
      return;
    }

    // Conversion to bool: zero test.
    if (dst_ty.kind == IrTypeKind::Bool) {
      const uint32_t true_label = buf().alloc_label();
      const uint32_t end_label = buf().alloc_label();
      if (is_float_type(src_ty)) {
        const unsigned s = operand_freg(src, 0);
        buf().emit_load_float_literal(1, 0,
                                      src_ty.kind == IrTypeKind::F64);
        buf().fcmp(s, 1, src_ty.kind == IrTypeKind::F64);
        buf().b_cond_label(Cond::Ne, true_label);
      } else {
        const unsigned s = operand_reg(src, kScratchReg0);
        buf().cbnz_label(s, true_label, src_size > 4);
      }
      buf().movz(dest, 0, 0, false);
      buf().b_label(end_label);
      buf().bind_label(true_label);
      buf().movz(dest, 1, 0, false);
      buf().bind_label(end_label);
      finish_result(inst, dest, false);
      return;
    }

    // Bool -> numeric: 0/1 is already the value.
    if (src_ty.kind == IrTypeKind::Bool) {
      if (is_float_type(dst_ty)) {
        const unsigned s = operand_reg(src, kScratchReg0);
        buf().scvtf(dest, s, false, dst_ty.kind == IrTypeKind::F64);
        finish_result(inst, dest, true);
      } else {
        const unsigned s = operand_reg(src, kScratchReg0);
        if (s != dest) buf().mov_reg(dest, s, true);
        finish_result(inst, dest, false);
      }
      return;
    }

    // Integer <-> integer.
    if (is_integer_type(src_ty) && is_integer_type(dst_ty)) {
      const unsigned s = operand_reg(src, kScratchReg0);
      const bool dst_is64 = dst_size > 4;
      if (dst_size > src_size) {
        // Widening: sign- or zero-extend from the source width.
        if (is_signed_integer_type(src_ty)) {
          if (src_size == 1) {
            buf().sxtb(dest, s, dst_is64);
          } else if (src_size == 2) {
            buf().sxth(dest, s, dst_is64);
          } else {
            buf().sxtw(dest, s, dst_is64);
          }
        } else {
          if (src_size == 1) {
            buf().uxtb(dest, s, dst_is64);
          } else if (src_size == 2) {
            buf().uxth(dest, s, dst_is64);
          } else {
            buf().uxtw(dest, s, dst_is64);
          }
        }
      } else if (dst_size < src_size) {
        // Narrowing: keep the low bits, extended to the destination
        // width's semantics (sign-extend for signed, zero-extend for
        // unsigned).
        if (is_signed_integer_type(dst_ty)) {
          if (dst_size == 1) {
            buf().sxtb(dest, s, dst_is64);
          } else if (dst_size == 2) {
            buf().sxth(dest, s, dst_is64);
          } else {
            buf().mov_reg(dest, s, false);
          }
        } else {
          if (dst_size == 1) {
            buf().uxtb(dest, s, dst_is64);
          } else if (dst_size == 2) {
            buf().uxth(dest, s, dst_is64);
          } else {
            buf().mov_reg(dest, s, false);
          }
        }
      } else {
        if (s != dest) buf().mov_reg(dest, s, true);
      }
      finish_result(inst, dest, false);
      return;
    }

    // Integer -> float.
    if (is_integer_type(src_ty) && is_float_type(dst_ty)) {
      const unsigned s = operand_reg(src, kScratchReg0);
      if (is_signed_integer_type(src_ty)) {
        buf().scvtf(dest, s, src_size > 4,
                    dst_ty.kind == IrTypeKind::F64);
      } else {
        buf().ucvtf(dest, s, src_size > 4,
                    dst_ty.kind == IrTypeKind::F64);
      }
      finish_result(inst, dest, true);
      return;
    }

    // Float -> integer.
    if (is_float_type(src_ty) && is_integer_type(dst_ty)) {
      const unsigned s = operand_freg(src, 0);
      if (is_signed_integer_type(dst_ty)) {
        buf().fcvtzs(dest, s, dst_size > 4,
                     src_ty.kind == IrTypeKind::F64);
      } else {
        buf().fcvtzu(dest, s, dst_size > 4,
                     src_ty.kind == IrTypeKind::F64);
      }
      finish_result(inst, dest, false);
      return;
    }

    // Float <-> float (f32 <-> f64).
    if (is_float_type(src_ty) && is_float_type(dst_ty)) {
      const unsigned s = operand_freg(src, 0);
      buf().fcvt(dest, s, dst_ty.kind == IrTypeKind::F64);
      finish_result(inst, dest, true);
      return;
    }

    report(kErrUnsupported, "不支持的类型转换", inst.range);
    buf().udf();
  }

  // Emit the vtable-pointer comparison chain for IsInstance/CheckCast.
  // On entry x16 holds the object's vtable pointer. For each candidate
  // class (target + in-module subclasses) the chain compares and jumps
  // to `match_label` on equality. Falls through when nothing matched.
  void emit_vtable_chain(const std::string& target_class,
                         uint32_t match_label, const SourceRange& range) {
    if (ctx_.module == nullptr) {
      report(kErrUnknownClass, "缺少模块信息：无法做类型检查", range);
      return;
    }
    bool any = false;
    for (const IrClass& candidate : ctx_.module->classes) {
      if (!is_subclass_or_self(candidate.qualified_name, target_class)) {
        continue;
      }
      any = true;
      load_vtable_address(kScratchReg1, candidate.qualified_name);
      buf().cmp_reg(kScratchReg0, kScratchReg1, true);
      buf().b_cond_label(Cond::Eq, match_label);
    }
    if (!any) {
      report(kErrUnknownClass, "找不到类 '" + target_class + "'", range);
    }
  }

  void emit_is_instance(const IrInstruction& inst) {
    if (inst.operands.empty() || inst.class_name.empty()) {
      report(kErrUnsupported, "类型检查缺少操作数或目标类", inst.range);
      buf().udf();
      return;
    }
    const unsigned obj_reg = operand_reg(inst.operands[0], kScratchReg0);
    const unsigned dest = result_dest(inst, false);
    const uint32_t true_label = buf().alloc_label();
    const uint32_t end_label = buf().alloc_label();
    // null is not an instance of anything.
    buf().cbz_label(obj_reg, end_label, true);
    buf().ldr_imm(kScratchReg0, obj_reg, 0, ir_type(IrTypeKind::Ptr));
    emit_vtable_chain(inst.class_name, true_label, inst.range);
    buf().movz(dest, 0, 0, false);
    buf().b_label(end_label);
    buf().bind_label(true_label);
    buf().movz(dest, 1, 0, false);
    buf().bind_label(end_label);
    finish_result(inst, dest, false);
  }

  void emit_check_bounds(const IrInstruction& inst) {
    // Operands: [index, array] (ir_builder order). Array layout (§4.4):
    // offset 0 vtable, offset 8 len (i64), offset 16 elements.
    if (inst.operands.size() < 2) {
      report(kErrUnsupported, "边界检查缺少索引或数组", inst.range);
      buf().udf();
      return;
    }
    const IrValue& index = inst.operands[0];
    const IrValue& array = inst.operands[1];
    const unsigned arr_reg = operand_reg(array, kScratchReg0);
    buf().ldr_imm(kScratchReg1, arr_reg, 8, ir_type(IrTypeKind::I64));
    const unsigned idx_reg = operand_reg(index, kScratchReg0);
    // Unsigned compare: a negative i32 index zero-extends to a huge
    // u64 and traps, which is the correct bound semantics.
    buf().cmp_reg(idx_reg, kScratchReg1, true);
    const uint32_t ok_label = buf().alloc_label();
    buf().b_cond_label(Cond::Cc, ok_label);  // unsigned lower: in bounds
    emit_trap_call(kTrapBounds, inst.range);
    buf().bind_label(ok_label);
  }

  void emit_check_cast(const IrInstruction& inst) {
    if (inst.operands.empty() || inst.class_name.empty()) {
      report(kErrUnsupported, "类型转换检查缺少操作数或目标类",
             inst.range);
      buf().udf();
      return;
    }
    const unsigned obj_reg = operand_reg(inst.operands[0], kScratchReg0);
    // Stage-3 W10: CheckCast now carries a result temp (ir_builder).
    // Materialize it BEFORE the check: the vtable load below writes
    // kScratchReg0, which destroys a spilled operand (and a spilled
    // result's dest IS kScratchReg0). Moving/storing first keeps the
    // object pointer intact on every path; the trap path never returns.
    if (inst.result.kind == IrValue::Kind::Temp) {
      const unsigned dest = result_dest(inst, false);
      if (dest != obj_reg) buf().mov_reg(dest, obj_reg, true);
      finish_result(inst, dest, false);
    }
    const uint32_t ok_label = buf().alloc_label();
    // Casting null is allowed (null is an instance of every class).
    buf().cbz_label(obj_reg, ok_label, true);
    buf().ldr_imm(kScratchReg0, obj_reg, 0, ir_type(IrTypeKind::Ptr));
    emit_vtable_chain(inst.class_name, ok_label, inst.range);
    emit_trap_call(kTrapCast, inst.range);
    buf().bind_label(ok_label);
  }

  // Resolve the class layout for a field access: the receiver's static
  // type first, the instruction's class_name (the declaring class) as
  // a fallback for receivers typed as Object.
  const ClassLayout* field_layout(const IrInstruction& inst,
                                  const IrValue& obj) {
    if (obj.type.kind == IrTypeKind::Class &&
        !obj.type.qualified_name.empty()) {
      return find_class(obj.type.qualified_name, inst.range);
    }
    if (!inst.class_name.empty()) {
      return find_class(inst.class_name, inst.range);
    }
    report(kErrUnknownClass, "字段访问缺少接收者类信息", inst.range);
    return nullptr;
  }

  void emit_load_field(const IrInstruction& inst) {
    if (inst.operands.empty()) {
      report(kErrUnsupported, "字段读缺少对象", inst.range);
      buf().udf();
      return;
    }
    const IrValue& obj = inst.operands[0];
    const ClassLayout* layout = field_layout(inst, obj);
    if (layout == nullptr) {
      buf().udf();
      return;
    }
    const FieldLayout* field = layout->find_field(inst.field_name);
    if (field == nullptr) {
      report(kErrUnknownField,
             "类 '" + layout->qualified_name + "' 没有字段 '" +
                 inst.field_name + "'",
             inst.range);
      buf().udf();
      return;
    }
    const unsigned base = operand_reg(obj, kScratchReg0);
    const bool is_float = is_float_type(inst.result.type);
    const unsigned dest = result_dest(inst, is_float);
    load_mem(dest, base, field->offset, field->type);
    finish_result(inst, dest, is_float);
  }

  void emit_store_field(const IrInstruction& inst) {
    if (inst.operands.size() < 2) {
      report(kErrUnsupported, "字段写缺少对象或值", inst.range);
      buf().udf();
      return;
    }
    const IrValue& obj = inst.operands[0];
    const IrValue& value = inst.operands[1];
    const ClassLayout* layout = field_layout(inst, obj);
    if (layout == nullptr) {
      buf().udf();
      return;
    }
    const FieldLayout* field = layout->find_field(inst.field_name);
    if (field == nullptr) {
      report(kErrUnknownField,
             "类 '" + layout->qualified_name + "' 没有字段 '" +
                 inst.field_name + "'",
             inst.range);
      buf().udf();
      return;
    }
    const unsigned base = operand_reg(obj, kScratchReg0);
    if (is_float_type(value.type)) {
      const unsigned src = operand_freg(value, 1);
      store_mem(src, base, field->offset, field->type);
    } else {
      const unsigned src = operand_reg(value, kScratchReg1);
      store_mem(src, base, field->offset, field->type);
    }
  }

  void emit_load_static(const IrInstruction& inst) {
    // Static fields are emitted by the backend as .bss globals named
    // "<class>.<field>" (see aarch64_backend.cpp); the address is the
    // value, reached through the field's section (D-BE-6).
    if (!load_static_address(kScratchReg0, inst)) {
      buf().udf();
      return;
    }
    const bool is_float = is_float_type(inst.result.type);
    const unsigned dest = result_dest(inst, is_float);
    buf().ldr_imm(dest, kScratchReg0, 0, inst.result.type);
    finish_result(inst, dest, is_float);
  }

  void emit_store_static(const IrInstruction& inst) {
    if (inst.operands.empty()) {
      report(kErrUnsupported, "静态字段写缺少值", inst.range);
      buf().udf();
      return;
    }
    if (!load_static_address(kScratchReg0, inst)) {
      buf().udf();
      return;
    }
    const IrValue& value = inst.operands[0];
    if (is_float_type(value.type)) {
      const unsigned src = operand_freg(value, 1);
      buf().str_imm(src, kScratchReg0, 0, value.type);
    } else {
      const unsigned src = operand_reg(value, kScratchReg1);
      buf().str_imm(src, kScratchReg0, 0, value.type);
    }
  }

  // Element address: base = object + 16 (elements are inline, §4.4),
  // then + index * elem_size via add-with-shift (element sizes in
  // stage 1 are 1/2/4/8, all powers of two).
  bool elem_address(const IrInstruction& inst, const IrValue& array,
                    const IrValue& index, uint32_t elem_size,
                    unsigned base_reg) {
    if (elem_size != 1 && elem_size != 2 && elem_size != 4 &&
        elem_size != 8) {
      report(kErrUnsupported, "数组元素大小不是 2 的幂", inst.range);
      return false;
    }
    uint32_t shift = 0;
    if (elem_size == 2) {
      shift = 1;
    } else if (elem_size == 4) {
      shift = 2;
    } else if (elem_size == 8) {
      shift = 3;
    }
    const unsigned arr_reg = operand_reg(array, kScratchReg0);
    const unsigned idx_reg = operand_reg(index, kScratchReg1);
    // base = arr + 16 (arr is dead after this).
    buf().add_imm(base_reg, arr_reg, 16, true);
    // base += idx << shift (idx is dead after this).
    buf().add_reg_lsl(base_reg, base_reg, idx_reg, shift, true);
    return true;
  }

  void emit_load_elem(const IrInstruction& inst) {
    if (inst.operands.size() < 2) {
      report(kErrUnsupported, "数组读缺少数组或索引", inst.range);
      buf().udf();
      return;
    }
    const uint32_t elem_size = type_size_bytes(inst.result.type);
    if (!elem_address(inst, inst.operands[0], inst.operands[1], elem_size,
                      kScratchReg0)) {
      buf().udf();
      return;
    }
    const bool is_float = is_float_type(inst.result.type);
    const unsigned dest = result_dest(inst, is_float);
    buf().ldr_imm(dest, kScratchReg0, 0, inst.result.type);
    finish_result(inst, dest, is_float);
  }

  void emit_store_elem(const IrInstruction& inst) {
    if (inst.operands.size() < 3) {
      report(kErrUnsupported, "数组写缺少数组、索引或值", inst.range);
      buf().udf();
      return;
    }
    const IrValue& value = inst.operands[2];
    const uint32_t elem_size = type_size_bytes(value.type);
    if (!elem_address(inst, inst.operands[0], inst.operands[1], elem_size,
                      kScratchReg0)) {
      buf().udf();
      return;
    }
    // The address is in x16 and both index/array are dead, so x17 is
    // a free scratch for the value.
    if (is_float_type(value.type)) {
      const unsigned src = operand_freg(value, 1);
      buf().str_imm(src, kScratchReg0, 0, value.type);
    } else {
      const unsigned src = operand_reg(value, kScratchReg1);
      buf().str_imm(src, kScratchReg0, 0, value.type);
    }
  }

  void emit_array_len(const IrInstruction& inst) {
    if (inst.operands.empty()) {
      report(kErrUnsupported, "数组长度缺少数组", inst.range);
      buf().udf();
      return;
    }
    const unsigned arr_reg = operand_reg(inst.operands[0], kScratchReg0);
    const bool is_float = is_float_type(inst.result.type);
    const unsigned dest = result_dest(inst, is_float);
    // len is i64 at offset 8; the result is i32 (low half of the load).
    buf().ldr_imm(dest, arr_reg, 8, ir_type(IrTypeKind::I64));
    finish_result(inst, dest, is_float);
  }

  void emit_new_array(const IrInstruction& inst) {
    if (inst.operands.empty()) {
      report(kErrUnsupported, "数组分配缺少长度", inst.range);
      buf().udf();
      return;
    }
    if (inst.result.type.element == nullptr) {
      report(kErrUnsupported, "数组分配缺少元素类型", inst.range);
      buf().udf();
      return;
    }
    const uint32_t elem_size = type_size_bytes(*inst.result.type.element);
    const IrValue& len = inst.operands[0];
    // td_array_new(elem_size: i64, len: i64) -> ptr (§4.7).
    buf().mov_const64(0, elem_size);
    materialize_into(len, 1, false, 0);
    buf().bl_symbol("td_array_new");
    if (inst.result.kind == IrValue::Kind::Temp) {
      const TempLoc& loc = temp_loc(inst.result.id);
      if (loc.in_reg) {
        if (loc.reg != 0) buf().mov_reg(loc.reg, 0, true);
      } else {
        buf().stur(0, kFramePointerReg,
                   frame_.spill_offset(loc.spill_slot), inst.result.type);
      }
    }
  }

  void emit_alloc(const IrInstruction& inst) {
    if (inst.result.kind != IrValue::Kind::Temp) {
      report(kErrUnsupported, "Alloc 缺少结果", inst.range);
      buf().udf();
      return;
    }
    std::string class_name = inst.class_name;
    if (class_name.empty()) class_name = inst.result.type.qualified_name;
    if (inst.result.type.kind != IrTypeKind::Class || class_name.empty()) {
      report(kErrAllocNotClass, "Alloc 的结果类型不是类", inst.range);
      buf().udf();
      return;
    }
    const ClassLayout* layout = find_class(class_name, inst.range);
    if (layout == nullptr) {
      buf().udf();
      return;
    }
    // td_alloc(size) -> ptr in x0 (integration contract: Alloc maps to
    // td_alloc; failure returns null, no check is inserted here).
    buf().mov_const64(0, layout->object_size);
    buf().bl_symbol("td_alloc");
    // Store the vtable pointer at offset 0 (§4.4 object header).
    load_vtable_address(kScratchReg0, class_name);
    buf().str_imm(kScratchReg0, 0, 0, ir_type(IrTypeKind::Ptr));
    // Move x0 into the result location.
    const TempLoc& loc = temp_loc(inst.result.id);
    if (loc.in_reg) {
      if (loc.reg != 0) buf().mov_reg(loc.reg, 0, true);
    } else {
      buf().stur(0, kFramePointerReg,
                 frame_.spill_offset(loc.spill_slot), inst.result.type);
    }
  }

  void emit_branch(const IrInstruction& inst) {
    if (inst.operands.size() < 3) {
      report(kErrUnsupported, "条件跳转缺少条件或目标", inst.range);
      buf().udf();
      return;
    }
    const IrValue& cond = inst.operands[0];
    const uint32_t then_bb =
        static_cast<uint32_t>(inst.operands[1].int_value);
    const uint32_t else_bb =
        static_cast<uint32_t>(inst.operands[2].int_value);
    if (cond.kind == IrValue::Kind::ConstBool) {
      buf().b_label(cond.bool_value ? then_bb : else_bb);
      return;
    }
    const unsigned reg = operand_reg(cond, kScratchReg0);
    // Bool lives in the w view (0/1); cbz on the 32-bit form.
    buf().cbz_label(reg, else_bb, false);
    buf().b_label(then_bb);
  }

  void emit_return(const IrInstruction& inst) {
    const RetLoc ret = layout_ret(fn_.signature.return_type);
    if (ret.kind != RetLoc::Kind::Void && !inst.operands.empty()) {
      const IrValue& value = inst.operands[0];
      if (ret.kind == RetLoc::Kind::FloatReg) {
        materialize_into(value, 0, true, 0);
      } else {
        materialize_into(value, 0, false, 0);
      }
    }
    emit_epilogue();
  }

  // Suspend: the state machine's suspend terminator (stage-4 C5).
  // The frame saves already happened in IR (StoreField before the
  // Suspend), so the expansion is only the return sequence: restore
  // the caller's frame and return to the scheduler. The operands
  // ([0] awaited task, [1] next segment) are verified by ir_verify
  // (TD-I-104) and are not read here; a malformed Suspend reaching
  // isel directly (without verify_ir) is a backend diagnostic, never
  // silently skipped.
  void emit_suspend(const IrInstruction& inst) {
    if (inst.operands.size() != 2) {
      report(kErrUnsupported, "挂起点缺少操作数（被等任务、下一段标号）",
             inst.range);
      buf().udf();
      return;
    }
    emit_epilogue();
  }
};

FunctionCode select_function(const IrFunction& fn, const RegAllocResult& alloc,
                             const FrameLayout& frame, const IselContext& ctx) {
  FunctionEmitter emitter(fn, alloc, frame, ctx);
  return emitter.run();
}

}  // namespace tiedirect
