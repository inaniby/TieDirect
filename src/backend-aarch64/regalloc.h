// Register allocation, stage 1: linear scan (STAGE1-DESIGN.md §4.2,
// C-N35). Only temporaries enter registers; local slots always live in
// the frame. Integer temporaries use the x9-x15 pool (7 caller-saved
// registers); float temporaries use v16-v23 (8 caller-saved registers).
// x16/x17 are reserved as spill-reload scratch and are never allocated.
// x18 (platform register) is never allocated or used.
//
// Correctness rules:
//  * A live interval is [definition point, last use point] over the
//    function's linearized instruction stream (blocks in layout order).
//  * An interval that spans a call is force-spilled: the call clobbers
//    every caller-saved register, so a value that must survive a call
//    cannot stay in x9-x15 / v16-v23 across it. (The call itself is the
//    interval's truncation point, §4.2.)
//  * When the pool is exhausted, the interval ending latest (among the
//    active set and the new interval) is spilled -- the standard linear
//    scan policy.
//  * Spilled temporaries live in frame spill slots; isel reloads them
//    into x16/x17 (d0/d1 for floats) at each use and stores through x16
//    (d0) at the definition.
#pragma once

#include <cstdint>
#include <vector>

#include "ir/ir.h"

namespace tiedirect {

// Where one temporary lives after allocation.
struct TempLoc {
  bool in_reg = false;
  uint8_t reg = 0;            // xN (integer) or vN (float) when in_reg
  uint32_t spill_slot = 0;    // frame spill slot index when !in_reg
};

struct RegAllocResult {
  // Indexed by temporary id; entries for ids that never appear stay
  // default-constructed (in_reg == false, spill_slot == 0) and unused.
  std::vector<TempLoc> temp_locs;
  uint32_t spill_slot_count = 0;
  uint32_t num_temps = 0;
};

// One temporary's live interval over the linearized instruction stream.
struct LiveInterval {
  uint32_t temp_id = 0;
  uint32_t start = 0;  // linearized index of the defining instruction
  uint32_t end = 0;    // linearized index of the last use (== start if unused)
  bool crosses_call = false;  // live across a call instruction
  bool is_float = false;
};

// Compute live intervals for a function. Blocks are linearized in IR
// order; instruction indices are global across the function.
std::vector<LiveInterval> compute_intervals(const IrFunction& fn);

// Linear-scan allocation for one function.
RegAllocResult allocate_registers(const IrFunction& fn);

}  // namespace tiedirect
