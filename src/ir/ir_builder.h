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
    // 第 3 段 W4：DEX 方法（合成类方法 / $code 持有类方法 /
    // 生命周期覆写）内的字符串字面量是 java.lang.String（DEX
    // const-string），不是结绳 Text（CallNative td_string_from_utf8）。
    bool is_dex = false;
    uint32_t temp_counter = 0;
    uint32_t next_slot = 0;
    uint32_t next_block = 0;
    uint32_t current_block = 0;
    // Scope stack: source name -> slot.
    std::vector<std::map<std::string, uint32_t>> scopes;
    // Loop stack: {exit block, step block}.
    std::vector<std::pair<uint32_t, uint32_t>> loops;
    // Try stack (stage-3 W2): one entry per enclosing try statement
    // being lowered. `loop_depth` is st.loops.size() at try entry (a
    // break/continue only runs the finallys of entries inside the
    // target loop).
    struct TryEntry {
      const HirStmt* finally_stmt = nullptr;  // null = no finally
      size_t loop_depth = 0;
      uint32_t return_slot = 0;
      uint32_t pending_exc_slot = 0;  // catch-all handler: pending exception
    };
    std::vector<TryEntry> tries;
    // Finally blocks currently being inlined for an exit (stage-3 W2):
    // an exit inside such a finally must not re-run the same finally
    // (it still runs the outer ones). Keyed by the finally HirStmt*
    // (each try has its own). A set, not a flag on TryEntry: lowering
    // a finally may push/pop try entries (nested trys), which must not
    // disturb the guard.
    std::set<const HirStmt*> finallys_inlining;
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
  // Bound Java classes named by `new` during lowering (stage-3 W2):
  // recorded here, added as external stubs at the end of build()
  // (adding to module_->classes mid-lowering would invalidate the
  // class_by_name_ pointers).
  std::set<std::string> external_classes_;
  // @code 合成方法调用站号（第 3 段 W4）：CallCode 的 symbol 编
  // "code<N>:$code$<M>"，N 为模块内顺序号（0 起）；原生 isel 侧加
  // 基址 kJniCodeSiteBase（10000）得 .bss 缓存槽，与 bind<N> 的槽
  // （TD_JNI_CACHE_COUNT + N）不重合。
  uint32_t next_code_site_ = 0;

  void error(const SourceRange& range, const std::string& message);

  // Module-level passes.
  void build_class_table();
  IrClass build_class(const HirClass& cls);
  // Vtable slot of a method; -1 when the method is not in the class.
  int vtable_slot_for(const std::string& class_name,
                      const std::string& method_name,
                      const FunctionSignature& sig);
  const IrClass* find_class(const std::string& qualified_name) const;
  // D-INT-56: true when the class's base chain reaches 结绳.安卓.活动
  // (or 活动) -- i.e. the class is an Activity whose instances live
  // natively as Tiecode structs, not as Java objects. A $code call
  // inside such a class must not hand the native `this` to DEX.
  bool class_is_activity(const std::string& qualified_name) const;
  // D-INT-66: true when an Activity `this` field access in the
  // current function must be redirected to the carrier (the canonical
  // store for Activity fields). Only native functions (not DEX
  // methods, where iget/iput already target the carrier) whose class
  // is an Activity qualify; float/double fields are excluded (no
  // bitcast op yet to move their raw bits through an i64).
  bool activity_field_redirectable(const FuncState& st,
                                   const IrType& field_type) const;
  // D-INT-66: emit a carrier field read (CallNative
  // td_activity_field_get[_text]) for `field_name` of `field_type`.
  // The caller has established activity_field_redirectable.
  IrValue emit_carrier_field_get(FuncState& st,
                                 const std::string& field_name,
                                 const IrType& field_type,
                                 const SourceRange& range);
  // D-INT-66: emit a carrier field write (CallNative
  // td_activity_field_set[_text]). `value` is the field value (of the
  // field's IR type); integers are widened to i64 first so the helper
  // reads a clean 64-bit value.
  void emit_carrier_field_set(FuncState& st, const std::string& field_name,
                              const IrType& field_type, IrValue value,
                              const SourceRange& range);
  int event_number_for(const std::string& class_name,
                       const std::string& event_name);

  // Function lowering.
  // `out` (when non-null) receives the lowered function instead of
  // module_->functions — used for synthetic-class methods (stage-3 W3).
  void lower_function(const HirFunction& fn, IrFunction* out = nullptr);
  // JS trampoline synthesis (stage-3 W6): one native forwarder per JS
  // interface method; called from build() before the final sort.
  void synthesize_js_trampolines();
  IrSyntheticClass build_synthetic_class(const HirSyntheticClass& sc);
  void lower_stmt_list(const std::vector<std::unique_ptr<HirStmt>>& stmts,
                       FuncState& st);
  void lower_stmt(const HirStmt& stmt, FuncState& st);
  void lower_block(const HirStmt& block, FuncState& st);
  IrValue lower_expr(const HirExpr& e, FuncState& st);
  IrValue lower_call_expr(const HirExpr& e, FuncState& st);
  IrValue lower_code_call(const HirStmt& stmt, FuncState& st);
  // @code 合成方法调用（第 3 段 W4）：CodeMethodCall -> CallCode
  // （JNI 调用；站号取 next_code_site_ 顺序号）。
  void lower_code_method_call(const HirStmt& stmt, FuncState& st);
  // Try-catch-finally lowering (stage-3 W2): records IrTryRegions on
  // the function and inlines the finally block at each exit (normal
  // fall-through, catch-body exit, return/break/continue via the try
  // stack, and the catch-all handler for the exception path).
  void lower_try_stmt(const HirStmt& stmt, FuncState& st);
  // Run the finally blocks of enclosing try entries (innermost first)
  // before an exit. `loop_depth` selects the entries: -1 runs all of
  // them (return), otherwise only entries entered inside the target
  // loop (break/continue, loop_depth == st.loops.size()).
  void run_finallys_for_exit(FuncState& st, const SourceRange& range,
                             int loop_depth);
  // The innermost try entry's pending-return slot, allocated on demand
  // (0 when the stack is empty or the function returns void).
  uint32_t return_slot_for(FuncState& st, const SourceRange& range);
  // JVM descriptor ("Ljava/io/IOException;", "[I", "I", ...) -> IrType.
  IrType ir_type_from_descriptor(const std::string& desc);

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
