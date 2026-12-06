#pragma once

// 第 4 阶段协程诊断码占位（C0）：只登记、不接线。
//
// 登记方式沿用仓库既有做法：码的含义与来源见设计稿
// stage4/STAGE4-CORO-DESIGN.md §11（诊断码总表）；此处以具名常量
// 占位，供后续 C 项在各自用点引用（sema 用 TD-F-518/519/520/521，
// IR 用 TD-I-104）。C0 不在任何发射点引用这些常量，不产生诊断。
//
// 全仓核对（C0，2026-12-06）：TD-F-5xx 在 src/ 已用到 517，
// TD-I-1xx 已用到 103；TD-F-518/519/520/521、TD-I-104 在 stage4
// 设计稿之外全仓无命中，无冲突。TD-F-305/306 的退役留给 C1/C2，
// 不在本项动。
//
// C1（2026-12-06）：TD-F-305 的异步方法声明返回类型用点已退役
//（sema.cpp 删）；TD-F-306 的异步用点退役留给 C2。新增 TD-F-522
//（`@异步方法` 参数非法），全仓核对空闲，见上。
//
// C2（2026-12-06）：TD-F-518/519/520 已接线（sema.cpp：`等待` 操作数
// 非任务、异步方法缺返回、`失败` 误用）；TD-F-306 的 sema 异步用点
// （“异步方法返回值”）已退役，码保留；HIR 的三处 TD-F-306（`await`
// 到达 HIR 时拒绝）仍在，待 C4 降法接管。TD-F-521 与 TD-I-104 仍
// 为占位（C3/C4 接线）。
//
// C3（2026-12-06）：TD-F-521 已接线（sema.cpp：用户直接 `创建 任务<…>()`、
// `任务组.启动` 的操作数不是异步方法调用）。TD-I-104 仍为占位（C4 接线）。
//
// C4（2026-12-06）：TD-I-104 已接线（ir_builder.cpp 的 error_coro：
// Suspend 位置/操作数非法、帧字段缺失、不支持的等待位置；ir_verify.cpp
// 的 Suspend 与帧类形态核对）。TD-F-306 的 HIR 三处异步用点已退役
// （hir_builder.cpp：含等待的方法照常下沉到 IR，码保留供族内其它
// “暂不支持”用）。`test_await_async_call_reports_518` 改向：异步调用
// 在调用点返回 `任务<T>`，`等待 异步调用()` 编过（正向断言，名保留）。

namespace tiedirect {

// TD-F-518：`等待` 的操作数不是 `任务<T>`（sema + parser；C2 接线）。
inline constexpr const char* kCoroDiagAwaitNotTask = "TD-F-518";
// TD-F-519：异步方法（T≠`空`）可能走完而无 `返回`（sema；C2 接线）。
inline constexpr const char* kCoroDiagAsyncMissingReturn = "TD-F-519";
// TD-F-520：`失败` 在非异步方法内，或错误码 < 0（sema；C2 接线）。
inline constexpr const char* kCoroDiagFailMisuse = "TD-F-520";
// TD-F-521：用户直接创建 `任务<T>`、或 `任务组.启动` 的操作数不是
// 异步方法调用（sema；C3 接线）。
inline constexpr const char* kCoroDiagTaskMisuse = "TD-F-521";
// TD-I-104：状态机降法失败（`Suspend` 位置/操作数非法、帧字段缺失）
//（ir_verify / ir_builder；C4 接线）。
inline constexpr const char* kCoroDiagLoweringFailed = "TD-I-104";
// TD-F-522：`@异步方法(...)` 的参数非法——未知参数名、位置参数、重复
// 参数、或 `独立线程` 的值不是 `真`/`假`（sema；C1 接线）。
// 全仓核对（C1，2026-12-06）：TD-F-522 在设计稿与全仓无命中，空闲。
inline constexpr const char* kCoroDiagAsyncAnnotationArg = "TD-F-522";

}  // namespace tiedirect
