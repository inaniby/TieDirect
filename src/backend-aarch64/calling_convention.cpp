// AAPCS64 calling convention, single point of definition (§4.1).
#include "backend-aarch64/calling_convention.h"

#include <cstdio>

namespace tiedirect {

namespace {

uint32_t align_up(uint32_t value, uint32_t alignment) {
  return (value + alignment - 1) / alignment * alignment;
}

// The real IrType (src/ir/ir.h) carries no size/alignment helpers
// (those were assumed by the pre-landing shim); the backend defines them
// from the kind, per design §4.4.
bool is_float_kind(IrTypeKind kind) {
  return kind == IrTypeKind::F32 || kind == IrTypeKind::F64;
}

}  // namespace

ArgLayout layout_args(const IrSignature& sig) {
  ArgLayout layout;
  uint8_t int_reg = 0;    // next free x register
  uint8_t float_reg = 0;  // next free d register
  uint32_t stack_offset = 0;

  auto place = [&](const IrType& ty) {
    ParamLoc loc;
    loc.is_float = is_float_kind(ty.kind);
    if (loc.is_float) {
      if (float_reg < kFloatArgRegCount) {
        loc.in_reg = true;
        loc.reg = float_reg++;
      } else {
        loc.in_reg = false;
        loc.stack_offset = stack_offset;
        stack_offset += 8;
      }
    } else {
      if (int_reg < kIntArgRegCount) {
        loc.in_reg = true;
        loc.reg = int_reg++;
      } else {
        loc.in_reg = false;
        loc.stack_offset = stack_offset;
        stack_offset += 8;
      }
    }
    layout.params.push_back(loc);
  };

  // Implicit `this` is parameter 0, fixed in x0 (§4.1).
  if (sig.has_this) {
    place(sig.this_type);
  }
  for (const IrType& param : sig.params) {
    place(param);
  }
  layout.stack_args_size = stack_offset;
  return layout;
}

RetLoc layout_ret(const IrType& ret_ty) {
  RetLoc loc;
  if (ret_ty.kind == IrTypeKind::Void) {
    loc.kind = RetLoc::Kind::Void;
    return loc;
  }
  if (is_float_kind(ret_ty.kind)) {
    loc.kind = RetLoc::Kind::FloatReg;
    loc.reg = 0;  // d0 (s0 for f32)
    return loc;
  }
  // Integer / pointer / reference / bool: x0. Stage-1 IR has no aggregate
  // return type larger than 16 bytes, so the x8 indirect form is unused.
  loc.kind = RetLoc::Kind::IntReg;
  loc.reg = 0;
  return loc;
}

uint32_t stack_args_size(const IrSignature& sig) {
  return layout_args(sig).stack_args_size;
}

FrameLayout compute_frame_layout(uint32_t num_local_slots,
                                 uint32_t spill_slots,
                                 uint32_t outgoing_size, bool is_leaf) {
  FrameLayout layout;
  layout.num_local_slots = num_local_slots;
  layout.spill_slots = spill_slots;
  layout.outgoing_size = outgoing_size;
  layout.frame_size =
      align_up((num_local_slots + spill_slots) * 8 + outgoing_size,
               kStackAlignment);
  // A frame is needed when there is anything to store, or when the
  // function calls someone (LR must be saved).
  layout.needs_frame = layout.frame_size > 0 || !is_leaf;
  return layout;
}

uint32_t type_size_bytes(const IrType& ty) {
  switch (ty.kind) {
    case IrTypeKind::Void:
      return 0;
    case IrTypeKind::Bool:
    case IrTypeKind::I8:
    case IrTypeKind::U8:
      return 1;
    case IrTypeKind::I16:
    case IrTypeKind::U16:
      return 2;
    case IrTypeKind::I32:
    case IrTypeKind::U32:
    case IrTypeKind::F32:
      return 4;
    case IrTypeKind::I64:
    case IrTypeKind::U64:
    case IrTypeKind::F64:
      return 8;
    default:  // Text / Object / Class / Array / Task / Ptr: one pointer.
      return 8;
  }
}

uint32_t type_alignment(const IrType& ty) {
  if (is_reference_type(ty)) return 8;
  return type_size_bytes(ty);
}

std::string mangle_name(const std::string& qualified_name) {
  static const char kHex[] = "0123456789ABCDEF";
  std::string out = "td_";
  for (unsigned char c : qualified_name) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '_') {
      out += static_cast<char>(c);
    } else if (c == '.') {
      out += "__";
    } else {
      out += '_';
      out += kHex[(c >> 4) & 0xF];
      out += kHex[c & 0xF];
    }
  }
  return out;
}

}  // namespace tiedirect
