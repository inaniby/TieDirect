// multidex 分包（第 3 阶段 W7，设计 §5）。
//
// 触发：方法引用数或字段引用数任一超 65,536 即分包；未超限时仍只产
// 一个 DEX（调用方不调 partition，直接走既有 emit_dex_bytes）。
// TD-D-102/103 在此模块内只用于 --no-multidex 逃生口（由调用方
// 的 emit_dex_bytes 既有分支报出）；分包路径的失败码是 TD-D-118/
// 119/120（全仓核对空闲，C-18：此前仅设计稿与报告提到，无代码使用）。
//
// 分包算法（设计 §5.3，P3-5 (a) 引用图贪心）：
//   1. 建图：全量类为节点；边 = 类间引用（父类、接口、方法/字段描
//      述符里出现的 `L...;` 类型、ref_fixups 的类），边权为引用数。
//   2. 定主 dex：启动路径类 + 全部回调载体类 + 用户 keep 类。
//      “一跳可达”的界定（W7 定，见 kMainDexOneHop）：与主 Activity
//      类直接相邻的类——被主 Activity 直接引用，或直接引用主
//      Activity（无向一跳邻居；含父类/接口/描述符/ref_fixups 四
//      种边）。若被真机证伪（启动 NoClassDefFoundError），返工点
//      是把 kMainDexOneHop 从 1 改为“启动路径闭包”（沿引用图从主
//      Activity 出发全闭包），不改分包框架。
//      回调载体类的判定：二进制名末段以 "TieDirect" 开头（7 个模板
//      类 + Activity + Receiver，见 carrier_templates），或
//      is_js_interface_class（JS 接口类是回调载体）。
//      合成类（$Code 持有类、$N 内部类）只在启动期可达（一跳邻居）
//      时进主 dex，其余进待分包池。
//   3. 装箱：待分包池按类名排序后贪心——每次取与已装箱类引用最强
//      的类（并列取类名最小者）装入当前 dex；加入后任一引用计数将
//      超 65,535 即封箱开新 dex。计数用 build_ref_tables 对当前
//      子集精确重算（不是估算），故分包结果永不超限。
//   4. 校验：每 dex 各自计数 < 65,536；主 dex 含全部启动类（缺即
//      TD-D-118）；无类跨 dex 重复（即 TD-D-120，算法本身保证，
//      此处再验一遍）；从 dex 只含非启动类。
//   5. 输出：dexes[0] 为主 dex（classes.dex），其余按装箱顺序编
//      号为 classes2.dex、classes3.dex……。
//
// 边界口径（与设计 §5.2 的一处收紧，见报告）：verify-apk 判定
// “> 65535 即超限”，故每 dex 上限取 65,535（含）；单类自身需求
// ≥ 65,536 即 TD-D-119（任何 dex 都装不下它）；主 dex 强制集需
// 求合计 > 65,535 即 TD-D-118。设计写 TD-D-119 为“超 65,536”，
// 按 verify 口径收紧一位，否则分出的 dex 会在自验失败。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "backend-dex/carrier_templates.h"
#include "common/diagnostics.h"

namespace tiedirect {

// 每 dex 引用数上限（DEX 规范 u16 索引；verify-apk 按 > 65535 判超限）。
inline constexpr uint32_t kMultidexLimit = 65536;
// 主 dex“一跳可达”的跳数（可调常量，见文件头注释；扩大为闭包时改此处
// 的判定逻辑，不改分包框架）。
inline constexpr int kMainDexOneHop = 1;

struct MultidexOptions {
  bool no_multidex = false;  // --no-multidex：超限仍报 TD-D-102/103
  // 用户 keep 类（二进制名 slash 形，或点分形；解析时归一化）。
  std::vector<std::string> keep_classes;
};

struct DexPartStats {
  size_t class_count = 0;
  uint32_t method_ref_count = 0;
  uint32_t field_ref_count = 0;
};

struct DexPartition {
  // dexes[0] 为主 dex；其余按装箱顺序。失败时为空，诊断已记。
  std::vector<CarrierSet> dexes;
  std::vector<DexPartStats> stats;  // 与 dexes 一一对应
  std::vector<std::string> main_dex_classes;  // 主 dex 类名（二进制名）
};

// 解析 --multidex-keep 文件：只支持 `-keep class <类名>` 一行一类
// （类名点分或 slash 形，行尾注释 `#` 后忽略、空行忽略）。文件不
// 存在、或任一非空行不是该形态，报 CLI-303 并返回 false。
bool parse_multidex_keep_file(const std::string& path,
                              std::vector<std::string>* keep_classes,
                              Diagnostics& diags);

// 类名归一化：点分 → slash；`L...;` 描述符 → 去掉首尾；已是 slash
// 形则原样返回。
std::string normalize_keep_class_name(const std::string& name);

// 对 carriers 分包。未超限时调用方不应调此函数（直接单 dex 发射）；
// 本函数仍可处理：总引用 ≤ 限时返回单个 dex（主 dex = 全量类）。
// 失败（TD-D-118/119）返回空 partition，诊断已记。
DexPartition partition_carriers(const CarrierSet& carriers,
                                const MultidexOptions& opts,
                                Diagnostics& diags);

// 单类自身的方法/字段引用需求（对只含该类的 CarrierSet 建表计数；
// 含隐含引用，如 super <init>）。供 TD-D-119 判定与测试用。
DexPartStats class_ref_demand(const CarrierClass& cls, Diagnostics& diags);

// 子集精确引用计数（对子集建表）。供装箱与校验用。
DexPartStats subset_ref_counts(const std::vector<CarrierClass>& classes,
                               Diagnostics& diags);

}  // namespace tiedirect
