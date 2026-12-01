// AAPCS64 calling convention, single point of definition
// (STAGE1-DESIGN.md §4.1, C-N33). Every other module -- frontend, IR
// builder, native backend, runtime, link driver -- must use this header
// and must not define its own parameter/return layout.
//
// Rules implemented here:
//  * integer/pointer/reference params: x0-x7 (w view for <= 32-bit),
//    then stack, 8-byte slots, in declaration order from sp+0.
//  * floating params: d0-d7 (s view for f32), then stack.
//  * implicit `this` is parameter 0, fixed in x0.
//  * bool: w register, 0/1; 8-byte stack slot.
//  * return <= 16 bytes: x0 (integer/pointer/reference) or d0/s0 (float).
//  * caller-saved: x0-x7 (args/results), x9-x15 (temporaries), x18 is the
//    platform register and is NEVER allocated or used by this compiler.
//  * callee-saved: x19-x28, x29 (FP), x30 (LR); d8-d15 (low 64 bits).
//  * sp is 16-byte aligned at every public interface.
//  * frame layout (from the top, §4.1): caller stack args, saved FP/LR,
//    saved callee-saved regs (only ones actually used; stage 1 uses none
//    besides FP/LR), local slots, spill slots, outgoing args at sp+0.
#pragma once

#include <cstdint>
#include <vector>

#include "ir/ir.h"

namespace tiedirect {

// --- register numbers (single source of truth) ---------------------------
inline constexpr uint8_t kIntArgRegCount = 8;    // x0-x7
inline constexpr uint8_t kFloatArgRegCount = 8;  // d0-d7
inline constexpr uint8_t kTempRegBase = 9;       // integer temp pool x9-x15
inline constexpr uint8_t kTempRegCount = 7;
inline constexpr uint8_t kFloatTempRegBase = 16;  // float temp pool v16-v23
inline constexpr uint8_t kFloatTempRegCount = 8;
inline constexpr uint8_t kScratchReg0 = 16;  // x16: spill-reload scratch
inline constexpr uint8_t kScratchReg1 = 17;  // x17: spill-reload scratch
inline constexpr uint8_t kPlatformReg = 18;  // x18: never allocated/used
inline constexpr uint8_t kFramePointerReg = 29;
inline constexpr uint8_t kLinkReg = 30;
inline constexpr uint8_t kStackPointerReg = 31;
inline constexpr uint32_t kStackAlignment = 16;

// One parameter's location.
struct ParamLoc {
  bool in_reg = true;         // false => stack parameter
  bool is_float = false;      // float params use d/s regs
  uint8_t reg = 0;            // xN or dN when in_reg
  uint32_t stack_offset = 0;  // byte offset from sp when on the stack
};

// Full argument layout for one call (callee side and caller side agree).
struct ArgLayout {
  std::vector<ParamLoc> params;  // in declaration order; params[0] is `this`
  uint32_t stack_args_size = 0;  // bytes of outgoing stack args (0 if none)
};

// Return-value location.
struct RetLoc {
  enum class Kind { Void, IntReg, FloatReg, Indirect };
  Kind kind = Kind::Void;
  uint8_t reg = 0;  // x0 or d0 when a register return
};

// Unique parameter layout function (§4.1): signature -> per-param locations.
ArgLayout layout_args(const IrSignature& sig);

// Unique return layout function (§4.1).
RetLoc layout_ret(const IrType& ret_ty);

// Byte size of the stack area a call needs for its stack arguments.
uint32_t stack_args_size(const IrSignature& sig);

// Frame layout for one function. Locals and spill slots are uniformly
// 8-byte slots below the frame pointer; outgoing stack arguments sit at
// the bottom of the frame (sp+0 at the call site).
struct FrameLayout {
  uint32_t num_local_slots = 0;  // params + locals, one 8-byte slot each
  uint32_t spill_slots = 0;
  uint32_t outgoing_size = 0;  // bytes reserved for outgoing stack args
  uint32_t frame_size = 0;     // total `sub sp, sp, #frame_size`, 16-aligned
  bool needs_frame = false;    // false only for a frameless leaf function

  // Negative offset from x29 (e.g. slot 0 is at [x29, #-8]).
  int32_t local_offset(uint32_t slot_index) const {
    return -8 - 8 * static_cast<int32_t>(slot_index);
  }
  int32_t spill_offset(uint32_t spill_index) const {
    return -8 - 8 * static_cast<int32_t>(num_local_slots + spill_index);
  }
  // Positive offset from sp for outgoing stack argument j (8-byte slot).
  uint32_t outgoing_offset(uint32_t arg_index) const {
    return frame_size - outgoing_size + 8 * arg_index;
  }
};

// Compute a frame layout. `is_leaf` is true when the function makes no
// calls. A leaf function with no frame content needs no frame at all;
// every other function gets a full FP/LR frame (stage 1 does not use the
// "leaf omits FP/LR but keeps locals" variant; see DEVIATIONS.md D-BE-4).
FrameLayout compute_frame_layout(uint32_t num_local_slots,
                                 uint32_t spill_slots,
                                 uint32_t outgoing_size, bool is_leaf);

// Natural size/alignment of an IR type on AArch64. Defined here: the
// real IrType (src/ir/ir.h) carries no size/alignment helpers.
uint32_t type_size_bytes(const IrType& ty);
uint32_t type_alignment(const IrType& ty);

// Type-kind predicates (also defined here, for the same reason).
inline IrType ir_type(IrTypeKind kind) {
  IrType t;
  t.kind = kind;
  return t;
}
inline bool is_float_type(const IrType& ty) {
  return ty.kind == IrTypeKind::F32 || ty.kind == IrTypeKind::F64;
}
inline bool is_integer_type(const IrType& ty) {
  return ty.kind == IrTypeKind::I8 || ty.kind == IrTypeKind::I16 ||
         ty.kind == IrTypeKind::I32 || ty.kind == IrTypeKind::I64 ||
         ty.kind == IrTypeKind::U8 || ty.kind == IrTypeKind::U16 ||
         ty.kind == IrTypeKind::U32 || ty.kind == IrTypeKind::U64 ||
         ty.kind == IrTypeKind::Bool;
}
inline bool is_signed_integer_type(const IrType& ty) {
  return ty.kind == IrTypeKind::I8 || ty.kind == IrTypeKind::I16 ||
         ty.kind == IrTypeKind::I32 || ty.kind == IrTypeKind::I64;
}
inline bool is_reference_type(const IrType& ty) {
  return ty.kind == IrTypeKind::Text || ty.kind == IrTypeKind::Object ||
         ty.kind == IrTypeKind::Class || ty.kind == IrTypeKind::Array ||
         ty.kind == IrTypeKind::Task || ty.kind == IrTypeKind::Ptr;
}

// Mangle a qualified IR name ("示例.应用.主窗口.创建完毕") to a
// deterministic ASCII ELF symbol: "td_" prefix; [A-Za-z0-9_] kept;
// '.' becomes "__"; every other byte becomes "_XX" (uppercase hex of the
// UTF-8 byte). Chinese method names never enter the symbol table raw
// (design §4.6).
std::string mangle_name(const std::string& qualified_name);

}  // namespace tiedirect
