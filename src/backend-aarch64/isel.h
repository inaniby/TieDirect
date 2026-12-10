// Instruction selection: IR -> AArch64 machine code
// (STAGE1-DESIGN.md §4.2, C-N36). One function at a time; the caller
// (AArch64Backend) owns frame layout, class layout and string layout.
//
// The encoder (CodeBuffer) covers exactly the stage-1 instruction range:
// data movement (mov/movz/movk/adr/adrp+add/ldr/str/ldp/stp, sized and
// unscaled forms), arithmetic (add/sub/mul/sdiv/udiv), compare/branch
// (cmp/cbz/cbnz/b/b.cond/bl/blr/ret), float arithmetic (fadd/fsub/fmul/
// fdiv/fcmp/fmov), literal-pool float loads, and udf. Every encoding was
// verified word-for-word against aarch64-linux-gnu-as. Out-of-range IR
// (NEON, integer csel, atomics, ...) is a backend diagnostic (TD-N-201),
// never a silent equivalent sequence.
//
// Relocations recorded here use R_AARCH64_* numbers (elf.h). Branch and
// literal-pool fixups are resolved inside the function (labels), so only
// cross-section references (calls, adrp/add, vtable loads) become ELF
// relocations.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "common/diagnostics.h"  // Diagnostics (was transitively via provisional sema/ast.h; D-INT-6)
#include "ir/ir.h"
#include "backend-aarch64/calling_convention.h"
#include "backend-aarch64/elf_writer.h"
#include "backend-aarch64/regalloc.h"

namespace tiedirect {

// AArch64 condition codes (NZCV encodings, for b.cond).
enum class Cond : uint32_t {
  Eq = 0,   // equal / zero
  Ne = 1,   // not equal / non-zero
  Cs = 2,   // carry set / unsigned >=
  Cc = 3,   // carry clear / unsigned < (Lo)
  Mi = 4,   // negative
  Pl = 5,   // positive or zero
  Vs = 6,   // overflow
  Vc = 7,   // no overflow
  Hi = 8,   // unsigned >
  Ls = 9,   // unsigned <=
  Ge = 10,  // signed >=
  Lt = 11,  // signed <
  Gt = 12,  // signed >
  Le = 13,  // signed <=
  Al = 14,  // always
};

// Byte buffer of AArch64 instruction words plus relocations, branch
// fixups and a literal pool. One CodeBuffer per function.
class CodeBuffer {
 public:
  void emit32(uint32_t word);
  size_t size_bytes() const { return words_.size() * 4; }
  const std::vector<uint32_t>& words() const { return words_; }
  std::vector<uint8_t> bytes() const;  // little-endian
  void add_reloc(Reloc reloc);
  const std::vector<Reloc>& relocs() const { return relocs_; }

  // Intra-function labels (basic blocks and synthetic trap/end labels).
  void bind_label(uint32_t label_id);
  // Allocate a fresh label id (for synthetic trap/end labels). The
  // caller must first call set_next_label() past the IR block ids.
  uint32_t alloc_label();
  void set_next_label(uint32_t next);
  // Patch all recorded branch fixups now that every label is bound.
  // Returns false if a branch target is out of range.
  bool resolve_branches();

  // Load a float constant from the function's literal pool (pool is
  // appended at the function tail by resolve_pools()). `bits` is the
  // raw bit pattern (f32: low 32 bits, f64: 64 bits).
  void emit_load_float_literal(unsigned rd, uint64_t bits, bool is_double);
  // Append the literal pool and patch its loads. Returns false if a
  // literal load is out of range.
  bool resolve_pools();

  // ---- encoders (all verified against aarch64-linux-gnu-as) ----
  void movz(unsigned rd, uint16_t imm, unsigned shift, bool is64);
  void movk(unsigned rd, uint16_t imm, unsigned shift, bool is64);
  void mov_const64(unsigned rd, uint64_t value);
  void mov_const32(unsigned rd, uint32_t value);
  void mov_reg(unsigned rd, unsigned rn, bool is64);  // orr rd, xzr, rn
  void add_imm(unsigned rd, unsigned rn, uint32_t imm, bool is64);
  void sub_imm(unsigned rd, unsigned rn, uint32_t imm, bool is64);
  void add_reg(unsigned rd, unsigned rn, unsigned rm, bool is64);
  void add_reg_lsl(unsigned rd, unsigned rn, unsigned rm, unsigned shift,
                   bool is64);  // add rd, rn, rm, lsl #shift
  void sub_reg(unsigned rd, unsigned rn, unsigned rm, bool is64);
  void mul(unsigned rd, unsigned rn, unsigned rm, bool is64);
  void msub(unsigned rd, unsigned rn, unsigned rm, unsigned ra, bool is64);
  void sdiv(unsigned rd, unsigned rn, unsigned rm, bool is64);
  void udiv(unsigned rd, unsigned rn, unsigned rm, bool is64);
  // Shift by register (第 4 阶段 Q_rsqrt)：LSLV / LSRV / ASRV；
  // 移位量取 rm 的低 6 位（硬件掩码，i32 取低 5 位语义由编码保证）。
  void lslv(unsigned rd, unsigned rn, unsigned rm, bool is64);
  void lsrv(unsigned rd, unsigned rn, unsigned rm, bool is64);
  void asrv(unsigned rd, unsigned rn, unsigned rm, bool is64);
  void and_reg(unsigned rd, unsigned rn, unsigned rm, bool is64);
  void orr_reg(unsigned rd, unsigned rn, unsigned rm, bool is64);
  void eor_reg(unsigned rd, unsigned rn, unsigned rm, bool is64);
  void mvn(unsigned rd, unsigned rm, bool is64);  // orn rd, xzr, rm
  void sxtw(unsigned rd, unsigned rn, bool is64);  // sign-extend w -> x/w
  void uxtw(unsigned rd, unsigned rn, bool is64);  // zero-extend w -> x/w
  void sxtb(unsigned rd, unsigned rn, bool is64);
  void uxtb(unsigned rd, unsigned rn, bool is64);
  void sxth(unsigned rd, unsigned rn, bool is64);
  void uxth(unsigned rd, unsigned rn, bool is64);
  void cmp_reg(unsigned rn, unsigned rm, bool is64);  // subs xzr, rn, rm
  void cmp_imm(unsigned rn, uint32_t imm, bool is64);
  void b_label(uint32_t label_id);
  void b_cond_label(Cond cond, uint32_t label_id);
  void cbz_label(unsigned rt, uint32_t label_id, bool is64);
  void cbnz_label(unsigned rt, uint32_t label_id, bool is64);
  void bl_symbol(const std::string& symbol);  // R_AARCH64_CALL26
  void b_symbol(const std::string& symbol);  // B to a symbol (R_AARCH64_JUMP26)
  void blr(unsigned rn);
  void ret();
  void udf();
  // stp x29, x30, [sp, #-16]! / ldp x29, x30, [sp], #16 (frame pair).
  void push_fp_lr();
  void pop_fp_lr();
  void mov_sp_from_fp();  // add sp, x29, #0
  // adrp rd, <section>+addend / add rd, rd, #lo12 ; both relocations
  // recorded against the section symbol (addend = offset in section).
  void adrp_add(unsigned rd, const std::string& section, int64_t addend);
  // Same pair, but the relocations target a named symbol (e.g. a .bss
  // cache slot) instead of a section symbol. Addend is always 0.
  void adrp_add_symbol(unsigned rd, const std::string& symbol);
  // Sized loads/stores, unsigned scaled immediate offset.
  void ldr_imm(unsigned rt, unsigned rn, uint32_t byte_offset,
               const IrType& ty);
  void str_imm(unsigned rt, unsigned rn, uint32_t byte_offset,
               const IrType& ty);
  // Sized loads/stores, unscaled signed 9-bit immediate offset.
  void ldur(unsigned rt, unsigned rn, int32_t byte_offset,
            const IrType& ty);
  void stur(unsigned rt, unsigned rn, int32_t byte_offset,
            const IrType& ty);
  // Float arithmetic (s/d by type).
  void fadd(unsigned rd, unsigned rn, unsigned rm, bool is_double);
  void fsub(unsigned rd, unsigned rn, unsigned rm, bool is_double);
  void fmul(unsigned rd, unsigned rn, unsigned rm, bool is_double);
  void fdiv(unsigned rd, unsigned rn, unsigned rm, bool is_double);
  void fcmp(unsigned rn, unsigned rm, bool is_double);
  void fmov(unsigned rd, unsigned rn, bool is_double);
  void fneg(unsigned rd, unsigned rn, bool is_double);
  // FMOV（通用↔浮点寄存器同宽传送，无转换；第 4 阶段 Q_rsqrt
  // Bitcast 用）：fmov_gp_to_fp 为 FMOV s/d, w/x；
  // fmov_fp_to_gp 为 FMOV w/x, s/d。
  void fmov_gp_to_fp(unsigned rd, unsigned rn, bool is_double);
  void fmov_fp_to_gp(unsigned rd, unsigned rn, bool is_double);
  // Integer <-> float conversions.
  void scvtf(unsigned rd, unsigned rn, bool src_is64, bool dst_is_double);
  void ucvtf(unsigned rd, unsigned rn, bool src_is64, bool dst_is_double);
  void fcvtzs(unsigned rd, unsigned rn, bool dst_is64, bool src_is_double);
  void fcvtzu(unsigned rd, unsigned rn, bool dst_is64, bool src_is_double);
  void fcvt(unsigned rd, unsigned rn, bool dst_is_double);
  // Register-offset load/store with a scaled index ([rn, rm, LSL/UXTW]).
  void ldr_reg(unsigned rt, unsigned rn, unsigned rm, const IrType& ty,
               bool index_is64);
  void str_reg(unsigned rt, unsigned rn, unsigned rm, const IrType& ty,
               bool index_is64);

 private:
  enum class FixupKind : uint8_t { B, BCond, Cbz, Literal };
  struct Fixup {
    size_t word_index = 0;
    uint32_t label_id = 0;  // branch target, or pool entry id for Literal
    FixupKind kind = FixupKind::B;
    uint32_t cond = 0;  // BCond condition code
    bool is64 = false;  // Cbz width
    bool is_double = false;  // Literal width
  };
  struct PoolEntry {
    uint64_t bits = 0;
    bool is_double = false;
    uint32_t offset = 0;  // byte offset in the final buffer (after resolve)
  };
  std::vector<uint32_t> words_;
  std::vector<Reloc> relocs_;
  std::vector<uint32_t> label_offsets_;  // label_id -> byte offset, ~0u unbound
  std::vector<Fixup> fixups_;
  std::vector<PoolEntry> pool_;
  uint32_t next_label_id_ = 0;

  void ensure_label(uint32_t label_id);
  uint32_t new_label_id();
  void emit_load_mem_imm(uint32_t base, unsigned rt, unsigned rn,
                         uint32_t byte_offset, const IrType& ty);
  void emit_load_mem_unscaled(uint32_t base, unsigned rt, unsigned rn,
                              int32_t byte_offset, const IrType& ty);
};

// One field's layout inside an object (STAGE1-DESIGN.md §4.4).
struct FieldLayout {
  std::string name;
  uint32_t offset = 0;
  IrType type;
};

// One class's object layout, computed by the backend from the class
// hierarchy: vtable pointer at offset 0, base-class fields first.
struct ClassLayout {
  std::string qualified_name;
  uint32_t object_size = 8;  // at least the vtable pointer
  std::vector<FieldLayout> fields;  // base-class fields first, then own
  const FieldLayout* find_field(const std::string& name) const;
};

// One emitted instruction's source location (for .debug_line).
struct LineRow {
  uint32_t offset = 0;  // byte offset in the function's code
  SourceRange loc;      // real IR range (common/source_table.h); line 1 when unset
};

struct FunctionCode {
  CodeBuffer code;
  std::vector<LineRow> lines;  // in emission order
};

// Everything isel needs that it does not compute itself.
struct IselContext {
  const IrModule* module = nullptr;
  // string_id -> byte offset of the string in .rodata.str.
  const std::unordered_map<uint32_t, uint32_t>* string_offsets = nullptr;
  // qualified class name -> object layout.
  const std::unordered_map<std::string, ClassLayout>* class_layouts = nullptr;
  // global qualified name -> its section (".data.<mangled>" or
  // ".bss.<mangled>"); the backend fills this per global.
  const std::unordered_map<std::string, std::string>* global_sections = nullptr;
  Diagnostics* diags = nullptr;
};

// Select instructions for one IR function. The returned code is complete
// (prologue, body, epilogues) and its relocations are recorded on the
// buffer. On any error a diagnostic is recorded and the offending
// instruction is emitted as `udf`; the caller must refuse to deliver the
// object when diags.has_errors().
FunctionCode select_function(const IrFunction& fn, const RegAllocResult& alloc,
                             const FrameLayout& frame, const IselContext& ctx);

}  // namespace tiedirect
