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

    // 第 4 阶段 C4：状态机降法上下文（只在异步方法内有效；见
    // lower_state_machine / lower_await_stmt / lower_async_call）。
    struct StateMachine {
      bool active = false;
      // 异步方法声明的结果类型 T（空 = void）；帧 __result 字段即此类型。
      const Type* result_type = nullptr;
      bool result_is_void = false;
      // 帧类（字段在降法中逐步补齐；lower_state_machine 末尾由
      // IrBuilder::frame_classes_ 并入模块类表）。
      std::string frame_class_name;
      IrType frame_type;  // Class(frame_class_name)
      IrClass frame_class;
      uint32_t frame_slot = 0;  // 帧参槽位（入口函数唯一参数的槽位）
      // 提升的局部：VarDecl 节点 -> {帧字段名, 类型}（HIR 存活分析
      // 结果；字段名 `__live_<原名>__<n>`，带原变量名后缀，禁止随机名）。
      struct PromotedLocal {
        std::string field;
        IrType type;
      };
      std::map<const HirStmt*, PromotedLocal> promoted;
      // VarDecl 节点 -> 已分配的 IR 槽位（lower_stmt VarDecl 处登记；
      // 挂起保存/恢复时按节点查槽位，不受同名遮挡影响）。
      std::map<const HirStmt*, uint32_t> decl_slots;
      // 参数槽位 -> {帧字段名, 类型}（字段名 `__live_<参数名>`；调用
      // 方热启动按同名写入，入口函数按同名读出）。
      std::map<uint32_t, PromotedLocal> params;
      // 含 await 的语句子树（HIR 分析结果）：循环/匹配降法据此决定
      // 其内部槽位是否进帧。
      std::set<const HirStmt*> stmts_with_await;
      // 帧支撑槽位（循环/匹配内部槽，如循环变量/终值/步长、match 的
      // scrutinee）：{槽位, 字段名, 类型}，在降法中随分配逐步登记。
      struct FrameSlot {
        uint32_t slot = 0;
        std::string field;
        IrType type;
      };
      std::vector<FrameSlot> frame_slots;
      // await 点：序号 -> 恢复块 id（段 k+1 的入口）。
      std::vector<uint32_t> resume_blocks;
      uint32_t next_await = 0;
      // 第 4 阶段 C14：段入口块（[0] = 段 0 的首块，[k+1] = 第 k 个
      // 等待点的续行块）与等待点语句位置（[k] = 第 k 个等待点的语句
      // range，段 k+1 无用户指令时回退用）；帧字段溯源记录（见
      // IrFunction::state_machine_frame_fields），lower_state_machine
      // 末尾随段首行一起写入入口函数。
      std::vector<uint32_t> segment_entry_blocks;
      std::vector<SourceRange> await_ranges;
      std::vector<StateMachineFrameField> frame_field_debug;
    };
    std::unique_ptr<StateMachine> sm;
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
  // 第 4 阶段 C4：异步方法的状态机帧类（由 lower_state_machine 逐个
  // 填入，与 external_classes_ 同款理由在 build() 末尾并入模块类表）。
  std::vector<IrClass> frame_classes_;
  // @code 合成方法调用站号（第 3 段 W4）：CallCode 的 symbol 编
  // "code<N>:$code$<M>"，N 为模块内顺序号（0 起）；原生 isel 侧加
  // 基址 kJniCodeSiteBase（10000）得 .bss 缓存槽，与 bind<N> 的槽
  // （TD_JNI_CACHE_COUNT + N）不重合。
  uint32_t next_code_site_ = 0;

  void error(const SourceRange& range, const std::string& message);
  // 第 4 阶段 C4：状态机降法失败报 TD-I-104（与 error 的 TD-I-102
  // 区分：TD-I-102 是通用降法失败，TD-I-104 专指状态机降法失败——
  // Suspend 位置/操作数非法、帧字段缺失、不支持的等待位置）。
  void error_coro(const SourceRange& range, const std::string& message);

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
  // 第 4 阶段 C4：状态机降法（设计稿 §6）。
  // lower_state_machine：异步方法 -> 帧类型 + 入口函数（单函数 +
  // 状态标号分发）；lower_await_stmt：语句级等待点的段切分与挂起
  // 协议；lower_async_call：异步方法调用点的热启动。
  void lower_state_machine(const HirFunction& fn, IrFunction* out);
  void lower_await_stmt(const HirStmt& stmt, FuncState& st);
  IrValue lower_async_call(const HirExpr& e, FuncState& st);
  // 第 4 阶段 C7：任务<T> API（取消/是否完成/是否成功/是否取消/
  // 错误码/错误信息）接到运行时观测接口。接收者为 Task 类型且方法名
  // 在六名之内时返回降法结果（其它调用返回空值、走通用路径）。
  // 方法调用（t.取消()）与属性读（t.是否完成）到 HIR 均为 callee 为
  // 占位方法的 Call（见 D-44），故一处拦截兼顾两种形态；占位方法不
  // 进 IR，通用虚调用路径会在此报“不在虚表中”（C7 前实测 TD-I-102）。
  IrValue lower_task_api_call(const HirExpr& e, FuncState& st);
  // 第 4 阶段 C8：任务组 API（启动/全部完成/取消全部）接到运行时
  // 组接口（设计稿 §3.3；决策 S4-C4/S4-C12）。接收者为 任务组 类
  // 且方法名在三名之内时返回真（*out 为降法结果；启动/取消全部
  // 返回 空，故 *out 为无值 IrValue——C7 的“空值 = 未命中”协议
  // 在此不适用，见 D-67），其它调用返回假、走通用路径。
  // 启动 的实参在 sema 已做形态检查（TD-F-521，见 D-45），此处
  // 只降实参（异步调用经 lower_expr 走热启动、得任务对象）；实参
  // 不是异步调用时返回假、落回通用路径大声失败。
  bool lower_task_group_call(const HirExpr& e, FuncState& st,
                             IrValue* out);
  // 状态机帧访问（frame_value 为帧对象值；字段名须在帧类中存在）。
  // load/store_frame_field 用当前函数的帧类（st.sm）；_as 变体用
  // 显式帧类名——热启动写被调方法的帧时须用被调方法的帧类名
  // （两者字段布局不同，class_name 错即后端按错偏移读写）。
  IrValue load_frame(FuncState& st, const SourceRange& range);
  IrValue load_frame_field(FuncState& st, IrValue frame_value,
                           const std::string& field, const IrType& type,
                           const SourceRange& range);
  void store_frame_field(FuncState& st, IrValue frame_value,
                         const std::string& field, IrValue value,
                         const SourceRange& range);
  IrValue load_frame_field_as(FuncState& st, IrValue frame_value,
                              const std::string& frame_class,
                              const std::string& field, const IrType& type,
                              const SourceRange& range);
  void store_frame_field_as(FuncState& st, IrValue frame_value,
                            const std::string& frame_class,
                            const std::string& field, IrValue value,
                            const SourceRange& range);
  // 运行时任务 helper 调用（CallNative，helper 本体由 C6 实现）：
  // td_task_new / td_task_complete / td_task_fail /
  // td_task_await_register / td_task_is_done。
  IrValue emit_task_call(FuncState& st, const std::string& symbol,
                         const IrType& result_type,
                         const std::vector<IrValue>& args,
                         const SourceRange& range);
  void emit_branch_to(FuncState& st, IrValue cond, uint32_t then_bb,
                      uint32_t else_bb, const SourceRange& range);
  // 二元比较/逻辑运算（结果恒为逻辑型；Eq/Ne 用于状态分发与错误检查）。
  IrValue emit_binary(FuncState& st, IrOp op, IrValue lhs, IrValue rhs,
                      const SourceRange& range);
  void emit_void_return(FuncState& st, const SourceRange& range);
  // 恢复点检查（设计稿 §6.5）：帧已取消 / 已失败时直接返回（任务
  // 已由运行时置为终态，无须再执行本段）。
  void emit_return_if_frame_cancelled(FuncState& st,
                                      const SourceRange& range);
  void emit_return_if_frame_failed(FuncState& st, const SourceRange& range);
  // 挂起前保存 / 恢复时还原的帧条目快照（参数 + 已提升局部 +
  // 已登记的帧支撑槽位；保存时跳过尚未分配槽位的声明——其值在挂起
  // 点尚不存在，恢复后首次使用前必由声明初始化）。
  std::vector<FuncState::StateMachine::FrameSlot> snapshot_frame_entries(
      FuncState& st);
  void save_frame_entries(FuncState& st,
                          const std::vector<FuncState::StateMachine::FrameSlot>& entries,
                          const SourceRange& range);
  void restore_frame_entries(FuncState& st,
                             const std::vector<FuncState::StateMachine::FrameSlot>& entries,
                             const SourceRange& range);
  // 帧类加字段（重名须同类型，否则 TD-I-104）。
  void add_frame_field(FuncState& st, const std::string& field,
                       const IrType& type, const SourceRange& range);
  // 循环/匹配内部槽位进帧（子树含 await 时）：登记支撑槽位并加帧字段。
  void register_frame_slot(FuncState& st, uint32_t slot,
                           const std::string& field, const IrType& type,
                           const SourceRange& range);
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
  // 位重解释（第 4 阶段 Q_rsqrt）：值已是目标类型时原样返回，否则发
  // 一条 Bitcast（源与目标须同宽，由调用方保证——union 槽位与字段
  // 同为该 union 的成员类型，宽度由布局保证）。
  IrValue bitcast_if_needed(FuncState& st, IrValue value,
                            const IrType& target,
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
