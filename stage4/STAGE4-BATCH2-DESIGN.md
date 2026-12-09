# 第 4 阶段设计：第二批"小修补"——销毁接线错位 + $code 任务字段描述符通用规则

> **状态**：设计稿，待用户拍板。**实现未开始**。
> 第 4 阶段第 5 件（第一批"剩余异步形态"已合入 main `0693d69` 并推送；
> 第二批即本批，两个小修补一次合入，用户 2026-12-08 定）。
> 实现在新分支 `stage4-batch2`（从 main `6c35370` 建，CF-7 合入后）；版本号仍是 `0.0.1-dev`。
> 结构仿事件 → 任务桥设计稿（`stage4/STAGE4-EVENT-BRIDGE-DESIGN.md`）：
> §0 背景与范围、§1 目标、§2 本次新定事项、§3–§4 两修补、§5 合入方式、
> §6 验证、§7 工作分解、§8 验收、§9 风险、附录 A–B。
> 待拍板清单见 `stage4/BATCH2-DECISIONS.md`（S4-B2-1–S4-B2-8），开工前由用户点选。

---

## §0 背景与范围

### 0.1 一句话方向

协程收尾时分两批（用户 2026-12-08 定"就按这两批做"），第一批已合入，
第二批是两个**已定位根因、未动手修**的小修补：销毁时桥等待者失败
传错了值（jobject 进了要 handle 的口），以及 `$code` 里读写任务字段
的 DEX 描述符只有任务组一例是修好的、通用规则还没立。

### 0.2 分批出处与基线

| # | 事项 | 状态 |
|---|---|---|
| 1 | 第一批"剩余异步形态"（通知任务形态 + 语音朗读停止事件，V-C1 搭车） | 已合入 main `0693d69` 并推送（2026-12-08）；全量 7623/7623；真机 V-N1–V-N3、V-T1–V-T3、V-C1-native 允许轮与拒绝轮均已过 |
| 2 | CF-7（载体修法 (b) + 统一 SurfaceView 缎带 + 系统字体 + D-INT-116/117） | 已合入 main `6c35370` 并推送（2026-12-09）；全量 10219/10219；真机 V-DBG-1–V-DBG-5、V-DBG-7、V-B1 滑动、V-A1、V-A4/V-B3 已过；V-DBG-6 转屏暂缓、V-B1 链接点按未证实、V-B2/V-B4 未跑（已知缺口，用户已接受） |
| 3 | 本批基线 | main `6c35370`，全量 10219/10219 |

### 0.3 两修补一句话

| # | 修补 | 一句话 | 根因定位 |
|---|---|---|---|
| 1 | 销毁接线错位 | `td_on_destroy` 把 jobject 传给 `td_bridge_fail_handle`，但桥等待者表以活动实例指针（handle）为键，销毁时等待者失败永远匹配不上，两载体皆然 | 已定位（见 §3.1）；host 单测同指针掩盖 |
| 2 | `$code` 任务字段描述符缺口 | D-INT-110 只按限定名修了 `任务组`；其它纯原生类作活动字段类型时仍得悬空描述符；`$code` 读写路径未定 | 已定位（见 §4.1）；通用缺口记 DEVIATIONS D-80 |

### 0.4 不在本设计范围内的事

- `$code` 如何向 DEX 侧交待状态的一般问题（2026-12-03 备忘，见 §4.1）：
  本批只定字段描述符规则 + `$code` 纯原生字段的 fail-closed 口径，
  不立 `$code` 状态交待的一般设计。
- 桥第二批 4 个事件（获得返回数据、悬浮窗触摸、语音合成就绪、网页加载进度）、
  超时、粘性语义：后批另立设计。
- 权限/TTS 任务在销毁时的同样理论挂起（桥设计 §6.3 已声明不在桥的范围）：
  本批只管桥表，不顺带修。
- D-INT-106 的二次进入广播验证：已有口径（二次进入后点顶栏仍收到广播），
  不属本批；但修补 1 的 V-B2-3 借用同一"二次进入"场景验销毁隔离（见 §6.2）。
- IDE 服务、增量/并行编译、标准库迁移：第 4 阶段其余件，另立项。

---

## §1 目标

用户在异步方法里 `等待 下一次按键按下()` 后按 BACK 退出应用，
挂起的等待者**以通用码 1 失败、不静默挂起**（桥设计 §6.3 承诺的行为，
今天在真机上永不发生）；以及：任何纯原生类作活动字段类型时，
编译器再也不发出悬空的 DEX 描述符——原生侧读写走 `J`、载体字段以 `J`
物化、`$code` 读写给明确的编译期诊断而不是悬空引用。

验收形态（§6）：运行时单测（含负面对照）+ 真机 V-B2-1–V-B2-4。

---

## §2 本次新定事项

| # | 事项 | 决定（一句话） | 论证 |
|---|---|---|---|
| S4-B2-N1 | 修补 1 定性 | jobject 与 handle 是两个域：销毁传 jobject、桥表键是原生实例指针；错配是根因，不是时序/竞态 | §3.1；两边指针的值域本来就不交 |
| S4-B2-N2 | 修补 1 错误码与可见行为 | 销毁时等待者以通用码 1 失败，只管桥表；无等待者时销毁行为零变化；实施加失败日志行 | §3.1；桥设计 §6.3 / S4-E4 (a)；现行代码无销毁失败日志，真机无据可验 |
| S4-B2-N3 | 修补 2 定性 | 悬空描述符的根因是描述符点不知道类有没有 DEX 形态；D-INT-110 是针对性修法，本批立通用规则 | §4.1；D-80 原文 |
| S4-B2-N4 | `$code` 探针先行 | 实施第一步先以探针确证两件事再定修法细节：(a) `$code` 读写任务组字段的当前行为；(b) D-INT-106 指针比较在真机上是否成立 | §3.1、§4.1；两处原文表述与代码走读不一致，猜不得 |
| S4-B2-N5 | 合入方式 | 一次合入：两修补同分支、同轮真机、一次合入 main | §5；用户 2026-12-08 已定 |
| S4-B2-N6 | 诊断码原则 | 优先复用既有码；是否新增由 S4-B2-4 定 | §4.3；没有编译期误用是现有码覆盖不了的才加新码 |

**计数核对**：新定 6 条（S4-B2-N1–S4-B2-N6）。待拍板 8 条（S4-B2-1–S4-B2-8，
见 `stage4/BATCH2-DECISIONS.md`）。

---

## §3 修补 1：销毁时等待者失败接线错位

### 3.1 现状（已核对的事实，逐项有出处，见附录 A）

**两个域。** 桥等待者表的键是 handle——原生实例指针：
`td_set_activity_handle`（`src/runtime/td_runtime.c:2784`）由生成的
`__td_init` 以 `x0` = 实例指针调用
（`src/backend-aarch64/aarch64_backend.cpp:578`）；`td_runtime.h:283`
定 handle 为"the main window instance handle"；桥方法调用时编译器把
接收者（即 handle）作第一操作数传入
（`src/ir/ir_builder.cpp:3880`，E2-FIX）；`td_event_fire` 全站传
`g_td_activity_handle`。而销毁传的是 jobject——Java Activity 对象：
DEX `onDestroy` 包装调 `nativeOnDestroy(this)`
（`src/backend-dex/carrier_templates.cpp:2700–2739`，声明 `:3485`）→
`.so` 转发桩（`aarch64_backend.cpp:730–740`）→
`td_activity_destroy(env, clazz, activity)`（`td_runtime.c:3704`）→
`td_on_destroy(activity)`（`:5798`）；原生载体经
`td_on_destroy_android`（`:5830`，`activity->clazz`），安卓窗口载体经
同一 `td_activity_destroy`——**两载体同汇 `td_on_destroy`，皆然**。

**错配点。** `td_on_destroy` 在 `:5823` 调
`td_bridge_fail_handle(activity_obj)`；而 `td_bridge_fail_handle`
（`:6761`）按 `g_td_bridge_table[i].handle != handle` 比对——jobject
永远不等于 handle，**销毁时等待者失败永不触发**。host 单测
`test_bridge_cancel_destroy_e6` §D
（`tests/runtime/test_runtime.c:8996`，§D 在 `:9063`）以同一假指针
`h2` 兼作 bridge handle（`td_bridge_next_key_down(h2)`）与销毁参数
（`td_activity_destroy(NULL, NULL, h2)`），两域在测试里被捏成同一个值，
掩盖了错配。

**顺序问题。** `td_on_destroy` 在 `:5818` 先把 `g_td_activity_handle`
置 NULL（销毁的是当前活动时，D-INT-106），`:5823` 才调
`td_bridge_fail_handle`——即使改传 handle，也须在清 NULL **之前**
取值（或重排），否则传进去的仍是 NULL（`td_bridge_fail_handle`
对 NULL 无操作）。

**D-INT-106 前例与未证实点。** 同一函数 `:5818` 用
`activity_obj == td_activity_jobject()` 判当前实例。jobject 是 JNI
引用：销毁参数是 fresh local ref（安卓窗口载体 `this`）或
`ANativeActivity->clazz`（原生载体）；`td_activity_jobject()`
（`:3723`）返 `td_activity_init`（`:2620`）里 `NewGlobalRef` 建的
全局引用。JNI 规范下，不同引用指同一对象须用 `IsSameObject` 判，
指针相等不保证成立；全仓无 `IsSameObject` 助手；host 假 JNI 的
`NewGlobalRef` 行为未经核对——**D-INT-106 的比较在真机上是否成立，
至今无单独真机证据**（与 D-INT-106 二次进入验证缺口同款）。
本批实施前须探针确证（B2-0，见 S4-B2-N4）。

**多实例洞。** `g_td_activity_handle` / `g_td_activity_jobject`
只跟踪当前实例；后台实例被系统销毁时，其 handle 已不在当前状态里，
无法从 jobject 映射——其桥等待者将既不失败也不触发（挂起泄漏）。
D-INT-106 对接收器取同款口径（后台销毁不动当前句柄）；桥等待者
是否接受同款缺口，见 S4-B2-1（选项 (b) 是全覆盖备选）。

**可见行为（已定 S4-B2-N2）。** 销毁时等待者以通用码 1 失败
（桥设计 §6.3 / S4-E4 (a)；C9"永不静默挂起"——销毁也不例外）；
只管桥表（权限/TTS 任务在销毁时的同样理论挂起不在本项范围）；
等待者（`等待` 的调用方）按任务失败传播；事件块不受影响；
无等待者时销毁行为零变化。**现行代码无销毁失败日志行**
（`td_bridge_fail_handle` 内无 `td_log`）——实施须加一行
（失败等待者数 + 码），否则真机无据可验。

### 3.2 选项（详见决策清单 S4-B2-1、S4-B2-2）

| 选项 | 做法（一句话） | 代价 |
|---|---|---|
| (a) IsSameObject 判当前实例 + 传当前 handle（推荐） | `td_activity_destroy`（有 env）或 `td_on_destroy`（经 `td_jni_env()`）内以 `IsSameObject` 判销毁的 jobject 是否当前实例；是则取清 NULL 前的 `g_td_activity_handle` 传给 `td_bridge_fail_handle` | 一处 JNI 调用（销毁冷路径）；只覆盖当前实例（多实例洞见 §3.1） |
| (b) 桥条目存 jobject 全局引用 | 登记时（`td_bridge_next_register`）另存一份 jobject 全局引用进 `TdBridgeEntry`；销毁时 `IsSameObject` 逐条匹配 | 全实例覆盖；须全局引用生命周期（登记建、全部删除路径删）+ `td_jni_env()`；漏删即泄漏 |
| (c) DEX 侧传 mNativeHandle | `nativeOnDestroy` 改签为传 `J`（`mNativeHandle` 字段，`td_set_activity_handle` 已 best-effort 写入）；桥失败直接拿 handle，jobject 只留给接收器注销 | 改 native 方法签名 + 转发桩 + 载体模板 + 校验；写入 best-effort、缺失时无 handle 可传 |
| (d) 最小改：沿用指针比较、销毁前取 handle | `td_on_destroy` 内沿用 `activity_obj == td_activity_jobject()`，成立时在清 NULL 前取 `g_td_activity_handle` 传给 `td_bridge_fail_handle` | 改动最小；正确性系于未经证实的指针比较——B2-0 探针若证伪即不可用 |
| (e) 桥表键改 jobject | 桥表、事件分发、桥登记全改以 jobject 为键 | 否决级：牵连 `td_event_fire` / `td_bridge_complete` / `td_bridge_next_*` 全站，且 jobject 引用身份本身就不稳定 |

### 3.3 推荐 (a) 的理由与影响面

- `IsSameObject` 是 JNI 规范的同一对象判定，不依赖引用指针相等——
  host 假 JNI 的指针行为正是掩盖本 bug 的同类陷阱，(d) 是把命运
  交给同一个陷阱。
- 只动 `td_on_destroy` 一处 + `td_bridge_fail_handle` 调用点，
  两载体同走（两载体皆汇 `td_on_destroy`），改动面最小且覆盖面完整
  （相对 (c) 的签名改动与 (e) 的全站改键）。
- (b) 留作全覆盖备选：只有用户要求后台实例等待者也失败时才启用，
  代价是全局引用生命周期与全部删除路径的核对。
- 影响面：`td_runtime.c`（`td_on_destroy`、`td_bridge_fail_handle`
  调用点，+ 新增 `IsSameObject` 助手或复用 `td_jni_env()`）、
  `td_runtime.h`（注释）；host 单测 §D 重写（S4-B2-2）；
  真机 V-B2-1–V-B2-3。

---

## §4 修补 2：`$code` 任务字段描述符通用规则

### 4.1 现状（已核对的事实，逐项有出处，见附录 A）

**三处一致点（原生路径已通）。** `ir_carrier_field_descriptor`
（`src/ir/ir.cpp:276`）→ `emit_carrier_field_get/set`
（`src/ir/ir_builder.cpp:866/907`）→ 载体字段物化
（`src/backend-dex/carrier_templates.cpp:3451`）；运行时
`td_activity_field_resolve`（`td_runtime.c:3549`）按描述符
`GetLongField` / `SetLongField`。`任务组` 经此路已通
（D-INT-110，V-G3 真机）。

**D-INT-110 的边界。** 只按限定名 `"结绳.安卓.任务组"` 返 `J`
（提交 `bdd4bd7`，同 D-INT-102 的 `任务<T>` 先例）；`Task` 种
（`IrTypeKind::Task`）另有种分支。其它纯原生类仍落到
`ir_type_descriptor` 得悬空 `L`（DEVIATIONS D-80，`:922`）。

**纯原生类清单（无 DEX class_def、无 binding）。**
`任务组`（`stdlib/任务.t:45`）、`权限结果`（`stdlib/权限.t:16`）、
`触摸结果` / `广播结果`（`stdlib/桥接.t:27/32`）；**用户自定类亦然**
（DEX 里只有载体类与合成类，用户类无 `class_def`）。
有 DEX 形态的类：绑定类（`Intent`，`stdlib/Intent.t`，包名
`android.content`；sema 决议时记 `binding_binary_name`，
`sema.cpp:351`）。

**知识不在描述符点。** `IrType` 只有 kind / nullable /
qualified_name / element（`src/ir/ir.h`），无 DEX 形态标志；
`binding_binary_name` 只在 sema 符号里。D-80 原文：
"通用规则须在描述符点区分'有 DEX 形态的类'（绑定类须保持 L，
合成类捕获须保持活动类重映射）与'纯原生类'，
`ir_carrier_field_descriptor` 现只取 `IrType`、无模块上下文，
改签名牵连三处调用点与校验器"。

**`$code` 路径与 D-80 表述不一致（须探针先行，S4-B2-N4）。**
`emit_field_access`（`src/backend-dex/ir_to_dalvik.cpp:1270`）经
`field_type_descriptor`（`:363`）；`任务组` 得**非空**的悬空 L
描述符，`:1289` 的空检查（"字段类型无 DEX 描述符"）拦不住；
TD-D-107（`dex_emit.cpp:966`）只验描述符良构、不验引用与定义
的类型一致；`dex_verify` 只验 `field_ids` 排序与范围
（`dex_verify.cpp:565`）。D-80 记为 fail-closed
（"字段类型无 DEX 描述符"），该表述只对 `Task` 种成立
（D-76：`Task` 描述符为空 → `:1289` 报错）；`任务组` 的实际行为
须探针确证——可能是在编译期直通悬空引用、ART 加载时拒，
或另有拦截。**实施第一步（B2-0）先以探针程序确证，再定修法细节，
不硬套 D-80。**

**2026-12-03 备忘（另立决策，本批不碰）。**
"`$code` 方法体里的 `iget-object` 也无法在 ART 里执行——它访问
原生 Tiecode 对象的字段，而该类在 DEX 里没有 class_def，
`$code` 如何向 DEX 侧交待状态须另立决策。"
本批只定字段描述符规则 + `$code` 纯原生字段的 fail-closed 口径，
不立 `$code` 状态交待的一般设计。

### 4.2 通用规则到底是什么

规则（一句话）：**类类型有 DEX 形态 → `L` 描述符；
纯原生类 → `J`（原生指针，8 字节）；`Task` 种 → `J`
（既有种分支，不动）。**

判定条件写在哪一层，见 S4-B2-3（推荐：`IrType` 携 DEX 形态标志，
sema 决议类符号时写入；标志随类型走，三处描述符点 + 校验器
同源判定，不改 `ir_carrier_field_descriptor` 签名）。

区分表（规则的边界，实施时逐项断言）：

| 类 | 有 DEX 形态？ | 描述符 | 依据 |
|---|---|---|---|
| 绑定类（如 `Intent`） | 是（binding_binary_name） | `L`（不变） | Java 类，DEX 里有真类 |
| 活动类（活动链） | 是（载体重映射，D-INT-56/74） | 载体描述符（不变） | 字段已物化在载体上 |
| 合成类捕获（`__capref`） | 是（活动类重映射，D-INT-74） | 载体描述符（不变） | 与字段定义一致 |
| 纯原生 stdlib 类（`任务组`、`权限结果`、`触摸结果`、`广播结果`） | 否 | `J`（新） | 原生对象指针，8 字节 |
| 用户自定类 | 否 | `J`（新） | 同上，无 class_def |
| `任务<T>`（种，不是 Class） | —（种分支） | `J`（不变，D-INT-102） | 原生堆指针 |

### 4.3 `$code` 读写任务字段的完整路径

| 点 | 现状 | 本批后（S4-B2-4 (a) 推荐） |
|---|---|---|
| 载体字段定义（`carrier_templates.cpp:3451`） | 纯原生类得悬空 `L`（`任务组` 除外） | `J`（同规则） |
| 原生读写（`emit_carrier_field_get/set`） | 纯原生类得悬空 `L`（`任务组` 除外）→ 运行时 `GetFieldID` 查不到 | `J` → `GetLongField` / `SetLongField`（同规则） |
| `$code` 读写（`emit_field_access` 经 `field_type_descriptor`） | 悬空 `L` 直通（待 B2-0 探针确证） | **fail-closed + 明确诊断**：纯原生类字段在 `$code` 内读写报编译期错误，不发悬空引用 |
| 合成类捕获（`synth_classes.cpp` 的 `carrier_type_descriptor`） | `Task` 仍报 TD-D-107（D-76） | 实施时核对与本规则一致（纯原生类同款处理，不另立规则） |

为什么 `$code` 是 fail-closed 而不是 `J` opaque 路径：
`$code` 拿原生指针也调不了方法、读不了字段——无 `class_def`
就无方法表（2026-12-03 备忘）；`J` opaque 路径须 `is_wide`
与 DEX 寄存器分配联动（D-76 同款量级），是另立设计，不塞进小修补。
fail-closed 把"悬空引用直通 ART"变成"明确的编译期错误"，
是本批对 `$code` 侧的交付；`$code` 状态交待的一般问题仍开放
（附录 B，D-B2-2）。

### 4.4 选项（详见决策清单 S4-B2-3–S4-B2-6）

- 通用规则落点（S4-B2-3）：(a) `IrType` 携 DEX 形态标志（推荐）；
  (b) 描述符点查模块上下文（改签名）；(c) 纯原生类注册表；
  (d) 限定名白名单续接（保底）。
- `$code` 路径（S4-B2-4）：(a) fail-closed + 明确诊断（推荐）；
  (b) `J` opaque 句柄路径（另立设计）；(c) 维持现状（否决）。
- D-80 是否关闭（S4-B2-5）：(a) 关闭，改为已记录的明确限制（推荐）；
  (b) 保持开放。
- 与 D-INT-110 的关系（S4-B2-6）：(a) 推广，通用规则取代限定名分支
  （推荐）；(b) 并存兜底。

---

## §5 合入方式

一次合入：两修补同分支 `stage4-batch2`、同轮真机、一次合入 main
（用户 2026-12-08 已定）。合入节奏按第 1–4 阶段：设计拍板 → 实施
（逐项单独提交）→ 全量 + 真机 V-B2-1–V-B2-4 → 用户点头 → 合入 main
→ 推送（先推分支再推 main，CF-7 教训）。

---

## §6 验证

### 6.1 主机验收

- 全量套件只涨不掉（基线 main `6c35370`：10219/10219）。
- 修补 1：§D 重写——两指针分离（handle 与 jobject 不同值）；
  当前实例销毁 → 等待者失败（码 1）；非当前实例销毁 → 其它 handle
  的等待者不受影响；重复销毁无操作；NDK shim 路径
  （`td_on_destroy_android` / `td_on_destroy_host`）同覆盖。
  负面对照：旧 `td_on_destroy` 形态（jobject 直通
  `td_bridge_fail_handle`）跑新检查失败。
- 修补 2：描述符断言——四类纯原生 stdlib 类 → `J`；
  `Intent` → `L`；用户类 → `J`；活动类重映射不动；
  `Task` → `J` 不动；D-INT-110 `任务组` 测试转通用规则断言。
  `$code` 纯原生字段报明确诊断（负面对照：旧行为——悬空引用
  或旧报错——跑新检查失败）。e2e：taskgroup-demo DEX 断言
  （字段 `当前组` 为 `J`，无 `L结绳/安卓/任务组;` 引用）
  + bridge-demo 构建检查。
- 诊断负向：无新诊断码（除非 S4-B2-4 另定）。

### 6.2 真机验证（V-B2-1–V-B2-4，唯一门禁）

| # | 验什么 | 怎么操作 | 看到什么算过 |
|---|---|---|---|
| V-B2-1 | 原生载体销毁桥等待者失败 | 装 bridge-demo（原生包），点"等按键"，按 BACK 退出，重进后读 test-log | log 有销毁失败行（等待者数 ≥1、码 1）；无崩溃；重进后缎带/面板正常 |
| V-B2-2 | 安卓窗口载体销毁桥等待者失败 | 同上，安卓窗口包 | 同上 |
| V-B2-3 | 二次进入销毁隔离 | 第一实例点"等按键"挂等待者；重进应用建第二实例（也点"等按键"）；第二实例按 BACK → 读 log；第一实例再按 BACK → 读 log | 第二实例销毁只失败其等待者，第一实例等待者仍挂起（无失败行）；第一实例销毁后其失败行出现。若重进未建第二实例（直接恢复），本项记不可测（V18 同款口径） |
| V-B2-4 | taskgroup V-G1–V-G4 回归 | taskgroup-demo 按原口径重跑 | V-G1–V-G4 全过；通用规则未改 `任务组` 行为 |

- 演示：bridge-demo 加"等按键后退出"页（挂起 bridge 等待者 +
  操作提示"按 BACK 退出，重进读 log"）；taskgroup-demo 重打（不改页）。
- 测试说明更新：`stage3/W12-TEST-INSTRUCTIONS.md` 加 V-B2-1–V-B2-4。

---

## §7 工作分解

> 每项交付后等用户点头再做下一项（第 1–4 阶段的节奏）；每项含交付物与验证标准。

| # | 工作 | 交付物 | 验证标准 |
|---|---|---|---|
| B2-0 | 探针与确证（前置） | `$code` 任务组字段探针结论 + D-INT-106 指针比较探针结论（写入设计稿附录） | 两份结论明确、无"大概" |
| B2-1 | 修补 1 运行时 | `td_on_destroy` 映射 + 销毁失败日志行 | §D 新检查全过 |
| B2-2 | 修补 1 单测重写 | `test_bridge_cancel_destroy_e6` §D 重写 + 新增用例 | 负面对照失败、新行为通过 |
| B2-3 | 修补 2 编译器 | `IrType` 标志（或选定方案）+ 三处描述符点 + 校验器 + `$code` 诊断 | 描述符断言全过 |
| B2-4 | 修补 2 单测与 e2e | IR/e2e 断言 + D-INT-110 测试转通用规则 | 负面对照失败、新行为通过 |
| B2-5 | 演示与真机 | bridge-demo 销毁页 + 两演示重打 + V-B2-1–V-B2-4 + 测试说明 | 真机全过 |
| B2-6 | 合入 | 全量 + 合入 main + 推送（用户点头后） | 全量 0 失败；远端一致 |

**工作量粗估**：7 项（B2-0–B2-6）。主干是 B2-1–B2-4（运行时一处映射
+ 编译器一处规则）；B2-0 是探针（便宜的保险）；B2-5 是演示与真机；
B2-6 是合入。约当 1 个 D-INT 轮次的量级，实际以实施为准。

---

## §8 验收

- 全量套件只涨不掉（基线 10219/10219）。
- 运行时单测：§D 重写 + 新增用例全过（含负面对照）。
- 演示工程 bridge-demo / taskgroup-demo 干净构建、三重验证。
- 真机 V-B2-1–V-B2-4 全部通过，用户点头后合入 `main`。

---

## §9 风险与未定事项

| # | 风险/未定 | 说明 | 缓解 |
|---|---|---|---|
| R-B2-1 | D-INT-106 指针比较在真机上本就失效（host 假 JNI 掩盖） | 同类掩盖：host 假 JNI 的指针行为与真机不同 | B2-0 探针先行；推荐 (a) 不依赖指针相等 |
| R-B2-2 | 后台实例等待者挂起泄漏（修补 1 只覆盖当前实例） | `g_td_activity_handle` 只跟踪当前实例 | 明确记为已知局限（附录 B，D-B2-1）；S4-B2-1 (b) 是全覆盖备选 |
| R-B2-3 | `IrType` 标志漏设（某 Class 构造点未填） | 标志须在全部 Class 构造点填，漏一处即误判 | 实施审计全部 Class 构造点 + IR 校验器 fail-closed（未定标志即报错） |
| R-B2-4 | 通用规则误伤绑定类 / 活动类重映射 | 规则边界若划错，`Intent` 字段变 `J` 或活动字段重映射被绕过 | 断言覆盖 `Intent` → `L`、活动类重映射不动；负面对照 |
| R-B2-5 | `$code` 探针结论推翻 D-80 表述（悬空引用直通而非 fail-closed） | D-80 的表述只对 `Task` 种成立，`任务组` 须实测 | B2-0 先确证；修法细节随探针结论定，不硬套 D-80 |
| R-B2-6 | 桥表 filter 是借用指针——选项 (b) 若存 jobject 须定所有权 | `TdBridgeEntry.filter` 借用不持有；jobject 存法须另定 | (b) 仅作备选；选 (b) 时须列全删除路径（完成/取消/失败/销毁/表重置） |

---

## 附录 A 现状核查（本设计 §3–§4 的逐项出处）

- 桥表键与 handle 域：`td_runtime.c:2784–2817`
  （`td_set_activity_handle` / `td_activity_handle`）、
  `td_runtime.h:283`（"main window instance handle"）、
  `ir_builder.cpp:3880`（E2-FIX 操作数 `[接收者, ...]`）、
  `aarch64_backend.cpp:578`（`__td_init` 调 `td_set_activity_handle`，`x0`=实例）。
- 销毁路径：`carrier_templates.cpp:2700–2739`（onDestroy 包装）、
  `:3485`（`nativeOnDestroy` 声明）、`aarch64_backend.cpp:730–740`
  （转发桩 → `td_activity_destroy`）、`td_runtime.c:3704`
  （`td_activity_destroy`）、`:5798`（`td_on_destroy`）、
  `:5830` / `:5837`（android / host shim）、`:5823`
  （`td_bridge_fail_handle` 调用点）、`:5818`（清 handle）。
- 桥表与失败：`td_runtime.c:6666`（`g_td_bridge_table`）、
  `:6761`（`td_bridge_fail_handle`）、`:6980`
  （`td_bridge_next_register`）、`td_runtime.h:816–830`（桥表注释）、
  `TD_BRIDGE_TABLE_MAX` 32（`td_runtime.h:857`）。
- jobject 身份：`td_runtime.c:2620`（`td_activity_init` 建全局引用）、
  `:3723`（`td_activity_jobject`）；无 `IsSameObject` 助手
  （全仓 grep 为空）。
- host 掩盖：`tests/runtime/test_runtime.c:8996`
  （`test_bridge_cancel_destroy_e6`）、`:9063`（§D 同指针）。
- 描述符：`src/ir/ir.cpp:232`（`ir_type_descriptor`）、`:276`
  （`ir_carrier_field_descriptor`）、`src/ir/ir.h:201`（声明）、
  `src/ir/ir_builder.cpp:866/907`、`src/backend-dex/carrier_templates.cpp:3451`、
  `src/backend-dex/ir_to_dalvik.cpp:363`（`field_type_descriptor`）、
  `:1270`（`emit_field_access`）、`:1289`（"字段类型无 DEX 描述符"）、
  `src/backend-dex/dex_emit.cpp:966`（TD-D-107 良构）、
  `src/backend-dex/dex_verify.cpp:565`（`field_ids` 排序/范围）、
  `src/sema/sema.cpp:351`（`binding_binary_name`）。
- D-INT-110：提交 `bdd4bd7`（ir.cpp/ir.h）、`01c11c6`（DEVIATIONS D-80 登记）、
  `8225b2c`（e2e 断言）；DEVIATIONS D-80（`:922`）、D-76（`:754`）。
- 2026-12-03 备忘：`memory/2026-12-03.md`（`$code` iget-object
  与 DEX 状态交待须另立决策）。
- 基线：main `6c35370`，全量 10219/10219（CF-7）。

## 附录 B 偏差登记

| # | 偏差 | 出处 |
|---|---|---|
| D-B2-1 | 修补 1 只覆盖当前实例销毁；后台实例等待者挂起泄漏（已知局限，S4-B2-1 (b) 备选） | §3.1、S4-B2-1 |
| D-B2-2 | `$code` 纯原生字段 fail-closed（明确诊断），不是 `J` opaque 路径；`$code` 状态交待一般问题仍开放 | §4.3、S4-B2-4；2026-12-03 备忘 |

## 附录 C B2-0 探针结论（实施前已确证，2026-12-09）

### C.1 `$code` 读写纯原生字段的当前行为（探针 a）

方法：IR→Dalvik 级探针（`tests/dex/test_ir_to_dalvik.cpp` 临时探针
`b2_0_probe_code_field`，仿 `make_code_field_load_fn` 形态），载体
上下文齐全（activity 类 + carrier_binary）。结果（dex 套件
`test_ir_to_dalvik` 实测）：

```
B2-0-PROBE load 任务组: ok=1 errors=0 field_fixup proto=L结绳/安卓/任务组;
B2-0-PROBE store 任务组: ok=1 errors=0 field_fixup proto=L结绳/安卓/任务组;
B2-0-PROBE load 权限结果: ok=1 errors=0 field_fixup proto=L结绳/安卓/权限结果;
B2-0-PROBE load Task: ok=0 errors=1 first_code=TD-I-102 first_msg=字段类型无 DEX 描述符
```

结论：**D-80 的 fail-closed 表述对 `任务组` 不成立**——`$code`
读写 `任务组` 字段编译通过（load/store 皆然），发出悬空描述符
`L结绳/安卓/任务组;` 直通；同款适用于其它纯原生类（`权限结果`
已证）。只有 `Task` 种才 fail-closed（空描述符 → `:1289` 报错，
TD-I-102）。D-INT-110 的 e2e 负面对照（旧包 DEX 含该悬空字段类型）
与本探针一致：悬空引用确能到达最终 DEX。修法细节随之定：
B2-4 (a) fail-closed + 明确诊断不变；B2-5 关闭 D-80 时须把该
表述订正为“`Task` 种 fail-closed，`任务组` 等纯原生 Class 直通
悬空引用”，不是照抄原文。

### C.2 D-INT-106 指针比较与销毁接线（探针 b）

方法：运行时探针（`tests/runtime/test_runtime.c` 临时探针
`b2_0_probe_destroy_mismatch`），生产路径装配：fake JNI +
`JNI_OnLoad` 存 VM → `td_activity_init(env, FAKE_ACTIVITY_OBJ)` 装
全局引用 → `td_set_activity_handle(h_native)` 装 handle →
`td_bridge_next_key_down(h_native)` 挂等待者 →
`td_activity_destroy(NULL, NULL, FAKE_ACTIVITY_OBJ)`（fresh local
ref，安卓窗口载体 `this` 同款）。结果（运行时套件实测，
2448 passed）：

```
B2-0-PROBE stored_jobject=0x...2533 local_ref=0x...1533 same_ptr=0
B2-0-PROBE after destroy: handle_cleared=0 waiter_state=0 waiter_code=0
```

结论两条：

1. **指针比较在安卓窗口载体上不成立**。存的是 `NewGlobalRef`
   结果（fake 返输入 + 0x1000，模拟 ART 的全局引用与局部引用
   不同表、不同指针值），销毁参数是 fresh local ref；
   `activity_obj == td_activity_jobject()` 恒假，销毁后 handle
   未清（`handle_cleared=0`）。D-INT-106 的清 handle 在该载体上
   从未触发——与桥失败同款掩盖（host 旧单测 §D 以同指针兼作两域）。
2. **桥等待者销毁失败在两载体上皆不触发**。探针里等待者仍为
   PENDING（`waiter_state=0`，即 `TD_TASK_STATE_PENDING`，码 0）：
   `td_bridge_fail_handle` 收到的是 jobject，表键是 handle，两域
   永不相等。原生载体同理：销毁传 `activity->clazz`（jobject），
   与 handle 仍不在同一域；指针比较在原生载体上虽成立（存取走
   同一框架全局引用 `g_td_activity->clazz`，`td_input_init` 不设
   `g_td_activity_jobject`，`td_activity_jobject()` 回退到它），
   但那只让清 handle 成立，桥失败仍不触发。

修法细节随之定：B2-1 (a) 不变——`td_on_destroy` 内经
`td_jni_env()` 取 env、以 `IsSameObject` 判销毁的 jobject 是否
当前实例，是则取清 NULL 前的 `g_td_activity_handle` 传给
`td_bridge_fail_handle`；host 单测须在 fake JNI 补 24 号槽
`IsSameObject`（现为空），其语义须按对象身份判（全局引用与局
部引用指同一对象即真，fake 以 +0x1000 偏移建模）。

### C.3 探针顺带观察（不在本批范围，不修，只记录）

`td_on_destroy` 的接收器归属比较（`g_td_receiver_owner ==
activity_obj`，`:5807`）与 D-INT-106 同款形状：
`g_td_receiver_owner` 存的是 `td_activity_jobject()`（全局引用，
见 `:5504` 注释），销毁参数是 fresh local ref——安卓窗口载体上
该比较同样恒假，非 NULL 归属时走"跳过注销"分支。行为是保守的
（漏注销而非错注销），且 V19 第二进入场景依赖"跳过"分支正确；
是否改、怎么改须另立决策，本批不动。
