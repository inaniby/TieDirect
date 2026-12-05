// Linear-scan register allocation (§4.2, C-N35).
#include "backend-aarch64/regalloc.h"

#include <algorithm>

#include "backend-aarch64/calling_convention.h"

namespace tiedirect {

namespace {

bool is_call_op(IrOp op) {
  return op == IrOp::Call || op == IrOp::CallVirtual ||
         op == IrOp::CallBuiltin || op == IrOp::CallNative ||
         op == IrOp::CallBinding ||
         // D-INT-49: CallCode / LoadClass / NewArray / Alloc lower
         // to BLs (see aarch64_backend.cpp); a live temp must not
         // survive them in a caller-saved register.
         op == IrOp::CallCode || op == IrOp::LoadClass ||
         op == IrOp::NewArray || op == IrOp::Alloc;
}

// Linearized view of one function: (instruction, global index).
struct LinearInst {
  const IrInstruction* inst = nullptr;
  uint32_t index = 0;
};

std::vector<LinearInst> linearize(const IrFunction& fn) {
  std::vector<LinearInst> out;
  uint32_t index = 0;
  for (const IrBasicBlock& block : fn.blocks) {
    for (const IrInstruction& inst : block.instructions) {
      out.push_back(LinearInst{&inst, index++});
    }
  }
  return out;
}

}  // namespace

std::vector<LiveInterval> compute_intervals(const IrFunction& fn) {
  const std::vector<LinearInst> linear = linearize(fn);
  uint32_t num_temps = 0;
  for (const LinearInst& li : linear) {
    if (li.inst->result.kind == IrValue::Kind::Temp) {
      num_temps = std::max(num_temps, li.inst->result.id + 1);
    }
    for (const IrValue& operand : li.inst->operands) {
      if (operand.kind == IrValue::Kind::Temp) {
        num_temps = std::max(num_temps, operand.id + 1);
      }
    }
  }
  std::vector<LiveInterval> intervals(num_temps);
  for (uint32_t i = 0; i < num_temps; ++i) {
    intervals[i].temp_id = i;
    intervals[i].start = 0;
    intervals[i].end = 0;
  }
  std::vector<bool> defined(num_temps, false);
  std::vector<bool> is_float(num_temps, false);
  std::vector<uint32_t> call_positions;
  for (const LinearInst& li : linear) {
    if (is_call_op(li.inst->op)) {
      call_positions.push_back(li.index);
    }
  }
  for (const LinearInst& li : linear) {
    const IrInstruction& inst = *li.inst;
    if (inst.result.kind == IrValue::Kind::Temp) {
      defined[inst.result.id] = true;
      intervals[inst.result.id].start = li.index;
      intervals[inst.result.id].end = li.index;
      is_float[inst.result.id] = is_float_type(inst.result.type);
    }
    for (const IrValue& operand : inst.operands) {
      if (operand.kind == IrValue::Kind::Temp) {
        intervals[operand.id].end =
            std::max(intervals[operand.id].end, li.index);
        is_float[operand.id] = is_float_type(operand.type);
      }
    }
  }
  for (uint32_t i = 0; i < num_temps; ++i) {
    if (!defined[i]) {
      // A use without a definition cannot happen in verified IR; treat
      // the interval as empty so allocation never crashes on it.
      intervals[i].start = 0;
      intervals[i].end = 0;
    }
    intervals[i].is_float = is_float[i];
    // Crosses a call when some call instruction lies strictly between
    // the definition and the last use.
    for (uint32_t call_pos : call_positions) {
      if (call_pos > intervals[i].start && call_pos < intervals[i].end) {
        intervals[i].crosses_call = true;
        break;
      }
    }
  }
  return intervals;
}

RegAllocResult allocate_registers(const IrFunction& fn) {
  const std::vector<LiveInterval> intervals = compute_intervals(fn);
  RegAllocResult result;
  result.num_temps = static_cast<uint32_t>(intervals.size());
  result.temp_locs.assign(result.num_temps, TempLoc{});
  if (intervals.empty()) {
    return result;
  }

  uint32_t next_spill_slot = 0;
  auto spill = [&](uint32_t temp_id) {
    result.temp_locs[temp_id].in_reg = false;
    result.temp_locs[temp_id].spill_slot = next_spill_slot++;
  };

  // Intervals that span a call are force-spilled (§4.2: the call is the
  // interval's truncation point). They never enter the scan.
  std::vector<const LiveInterval*> scan;
  scan.reserve(intervals.size());
  for (const LiveInterval& interval : intervals) {
    if (interval.crosses_call) {
      spill(interval.temp_id);
    } else {
      scan.push_back(&interval);
    }
  }

  // Linear scan per register bank, in start order.
  for (bool float_bank : {false, true}) {
    std::vector<const LiveInterval*> bank;
    for (const LiveInterval* interval : scan) {
      if (interval->is_float == float_bank) {
        bank.push_back(interval);
      }
    }
    std::sort(bank.begin(), bank.end(),
              [](const LiveInterval* a, const LiveInterval* b) {
                if (a->start != b->start) return a->start < b->start;
                return a->temp_id < b->temp_id;
              });
    const uint8_t pool_base =
        float_bank ? kFloatTempRegBase : kTempRegBase;
    const uint8_t pool_count =
        float_bank ? kFloatTempRegCount : kTempRegCount;
    // Active intervals, kept sorted by end (ascending). Each entry is
    // (end, temp_id, reg).
    struct Active {
      uint32_t end;
      uint32_t temp_id;
      uint8_t reg;
    };
    std::vector<Active> active;
    std::vector<bool> reg_free(pool_count, true);
    for (const LiveInterval* interval : bank) {
      // Expire intervals that ended before this one starts. An interval
      // ending at instruction i is dead at i+1; a new interval starting
      // at i may reuse its register when the old one ends before i.
      // (end < start is the expiry test; end == start means the old
      // value is still needed by this instruction, so it stays live.)
      std::vector<Active> kept;
      kept.reserve(active.size());
      for (const Active& a : active) {
        if (a.end < interval->start) {
          reg_free[a.reg - pool_base] = true;
        } else {
          kept.push_back(a);
        }
      }
      active.swap(kept);
      // Find a free register.
      int free_reg = -1;
      for (uint8_t r = 0; r < pool_count; ++r) {
        if (reg_free[r]) {
          free_reg = r;
          break;
        }
      }
      if (free_reg >= 0) {
        reg_free[free_reg] = false;
        result.temp_locs[interval->temp_id].in_reg = true;
        result.temp_locs[interval->temp_id].reg =
            static_cast<uint8_t>(pool_base + free_reg);
        active.push_back(Active{interval->end, interval->temp_id,
                                static_cast<uint8_t>(pool_base + free_reg)});
        std::sort(active.begin(), active.end(),
                  [](const Active& a, const Active& b) {
                    return a.end < b.end;
                  });
        continue;
      }
      // No free register: spill the interval ending latest (the new one
      // or an active one). Spilling the latest-ending interval is the
      // standard linear-scan policy.
      uint32_t latest_end = interval->end;
      size_t latest_pos = active.size();  // == active.size() means "the new one"
      for (size_t i = 0; i < active.size(); ++i) {
        if (active[i].end > latest_end) {
          latest_end = active[i].end;
          latest_pos = i;
        }
      }
      if (latest_pos == active.size()) {
        spill(interval->temp_id);
      } else {
        const Active victim = active[latest_pos];
        active.erase(active.begin() + static_cast<long>(latest_pos));
        reg_free[victim.reg - pool_base] = true;
        spill(victim.temp_id);
        result.temp_locs[interval->temp_id].in_reg = true;
        result.temp_locs[interval->temp_id].reg = victim.reg;
        active.push_back(Active{interval->end, interval->temp_id, victim.reg});
        std::sort(active.begin(), active.end(),
                  [](const Active& a, const Active& b) {
                    return a.end < b.end;
                  });
      }
    }
  }

  result.spill_slot_count = next_spill_slot;
  return result;
}

}  // namespace tiedirect
