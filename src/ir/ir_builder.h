// ir_builder.h -- HIR -> IR linearization (stage 1).
// Three-address code, no SSA: temporary variables are single-assignment,
// values cross basic-block boundaries only through local slots.
#pragma once

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "hir/hir.h"
#include "ir.h"

namespace tiedirect {

class IrBuilder {
 public:
  IrBuilder(HirModule* hir, Diagnostics& diags)
      : hir_(hir), diags_(diags) {}

  // Returns nullptr when lowering fails (diagnostics carry TD-I-102).
  std::unique_ptr<IrModule> build();

 private:
  // Per-function lowering state.
  struct FuncState {
    const HirFunction* fn = nullptr;
    IrFunction* ir = nullptr;
    uint32_t temp_counter = 0;
    uint32_t next_slot = 0;
    uint32_t next_block = 0;
    uint32_t current_block = 0;
    // Scope stack: source name -> slot.
    std::vector<std::map<std::string, uint32_t>> scopes;
    // Loop stack: {exit block, step block}.
    std::vector<std::pair<uint32_t, uint32_t>> loops;
    // Name -> slot for locals already allocated in this function.
    std::map<std::string, uint32_t> slot_by_name;
  };

  HirModule* hir_;
  Diagnostics& diags_;
  bool failed_ = false;
  std::unique_ptr<IrModule> module_;
  std::map<std::string, const IrClass*> class_by_name_;
  std::vector<std::string> binding_refs_;
  std::set<std::string> binding_ref_seen_;

  void error(const SourceRange& range, const std::string& message);

  // Module-level passes.
  void build_class_table();
  IrClass build_class(const HirClass& cls);
  // Vtable slot of a method; -1 when the method is not in the class.
  int vtable_slot_for(const std::string& class_name,
                      const std::string& method_name,
                      const FunctionSignature& sig);
  const IrClass* find_class(const std::string& qualified_name) const;
  int event_number_for(const std::string& class_name,
                       const std::string& event_name);

  // Function lowering.
  void lower_function(const HirFunction& fn);
  void lower_stmt_list(const std::vector<std::unique_ptr<HirStmt>>& stmts,
                       FuncState& st);
  void lower_stmt(const HirStmt& stmt, FuncState& st);
  void lower_block(const HirStmt& block, FuncState& st);
  IrValue lower_expr(const HirExpr& e, FuncState& st);
  IrValue lower_call_expr(const HirExpr& e, FuncState& st);
  IrValue lower_code_call(const HirStmt& stmt, FuncState& st);

  // Block helpers.
  uint32_t new_block(FuncState& st, const SourceRange& range);
  IrBasicBlock& block(FuncState& st, uint32_t id);
  void emit(FuncState& st, IrInstruction instr);
  bool current_closed(const FuncState& st) const;
  void jump_to(FuncState& st, uint32_t target, const SourceRange& range);
  void fallthrough_to(FuncState& st, uint32_t target,
                      const SourceRange& range);
  IrValue new_temp(FuncState& st, const IrType& type,
                   const SourceRange& range);
  IrValue zero_value(const IrType& type, const SourceRange& range);
  IrValue const_int(int64_t v, const IrType& type,
                    const SourceRange& range);
  IrValue const_bool(bool v, const SourceRange& range);
  IrValue load_local(FuncState& st, uint32_t slot, const IrType& type,
                     const SourceRange& range);
  void store_local(FuncState& st, uint32_t slot, IrValue value,
                   const SourceRange& range);
  uint32_t alloc_slot(FuncState& st, const std::string& name,
                      const IrType& type);
  // Returns 0 and sets failed_ when the name is not in scope.
  uint32_t lookup_slot(FuncState& st, const std::string& name,
                       const SourceRange& range);
  IrValue this_value(FuncState& st, const SourceRange& range);
  IrValue string_value(FuncState& st, uint32_t string_id,
                       const SourceRange& range);
  // Deduplicated string-table insert; returns the table id.
  uint32_t intern_string(const std::string& text);
  void check_null(FuncState& st, const IrValue& value,
                  const SourceRange& range);
};

}  // namespace tiedirect
