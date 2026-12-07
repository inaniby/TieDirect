# 第 4 阶段设计：D-75——安卓窗口载体 UI 恢复唤醒

> **状态**：设计稿，待用户拍板。**实现未开始**。
> 第 4 阶段协程的收尾件：修 D-75（Activity 载体无 ALooper，工作池完成 → UI 恢复只入队不唤醒）。
> 分支 `stage4-d75`（从 main `cc41a14` 建，事件→任务桥刚合入）；版本号仍是 `0.0.1-dev`。
> 结构仿第 4 阶段协程设计稿（`stage4/STAGE4-CORO-DESIGN.md`，525 行）与桥设计稿
> （`stage4/STAGE4-EVENT-BRIDGE-DESIGN.md`，549 行）：§0 背景与范围、§1 目标、
> §2 本次新定事项、§3 根因精确机制、§4 候选修法比较、§5 约束与不变量、§6 推荐方案、
> §7 线程模型、§8 演示与真机验证、§9 主机套件、§10 工作分解、§11 验收、§12 风险、附录。
> 待拍板清单见 `stage4/D75-DECISIONS.md`（S4-D75-1–S4-D75-8），开工前由用户点选。

---

## §0 背景与范围

### 0.1 一句话方向

D-75 修的是第 4 阶段协程留下的已知最大局限：安卓窗口（Activity）载体主线程没有
预备的 native ALooper，工作池完成、恢复投递到 UI 归属的任务只入队、不唤醒——
恢复段须等下一次 UI 线程分发来排空。本设计给 Activity 载体补一条真正的唤醒通道，
让 UI 恢复在入队后立即（毫秒级）执行，不再等下一次点按或回调。

### 0.2 总纲与既有设计定语（只写交付物与验证，不写时间表）

| 出处 | 定语 |
|---|---|
| 总纲 §7.4 | 调度器：工作线程池（大小 = 在线 CPU 数）+ 归属调度器规则；UI 线程创建的任务恢复在 UI 线程 |
| 协程设计 §7.3、S4-C15 (a) | UI 恢复投递机制：**复用 ALooper + 新增恢复队列 + eventfd 唤醒**（恢复队列挂同一 looper，`td_task_resume` 入队后写 eventfd 唤醒 looper） |
| 协程设计 §13.2 | V-C3 取消、V-C5 UI 恢复、V-C6 TTS 朗读完成（真机已过，但 V-C3 的取消传播须等一次排空，V-C6 的到达时机不定——见 §3） |
| DEVIATIONS.md D-75 | Activity 载体无 ALooper 的缺口核查结论（V-C3/V-C5/V-C6 真机恢复路径）；排空点只有三处（见 §3.3） |
| DEVIATIONS.md D-60 | C6 运行时契约细化：UI 恢复的 Activity 载体缺口（恢复只入队不唤醒，须显式排空或由 C9/C13 经 JNI post 到 UI 线程；C13 订正：post 机制不在 C13 范围，未做） |
| DEVIATIONS.md D-70 | Activity 载体 UI looper 方案：取方案 (ii) 条件排空（分发器内调用线程是 UI 线程时同步排空） |
| 桥设计 §5.6 | 第一批事件全在 UI 线程分发，桥不依赖 D-75 修法；工作池完成 → UI 恢复的跨线程路径仍无唤醒（D-75 原样），桥不碰它 |

### 0.3 S4-C15 (a) 的承诺与现实落差（本设计要回答的第一件事）

S4-C15 (a) 定的是“复用 ALooper”——前提是 UI 线程**已有**一个 ALooper 可复用。
这个前提在安卓原生窗口（NativeActivity）路径上成立（输入队列挂主 looper，
`td_on_input_queue_created` 里 `ALooper_prepare` + 挂接，见 §3.2），
但在安卓窗口（Activity）路径上不成立：Activity 主线程跑的是 Java `Looper.loop()`，
Java Looper 不产生 ALooper；`td_task_ui_attach_looper` 从未被调到，
`td_task_ui_wake` 在无 eventfd 时 `ALooper_forThread()` 取 NULL 即无操作
（DEVIATIONS.md D-75 原文）。所以 S4-C15 (a) 在 Activity 载体上不是“实现不完整”，
而是**机制本身缺一个前提**：光准备一个 native looper 没有用，还得有人 pump 它，
而 Activity 主线程的 Java 循环永远不会 pump native looper（证明见 §4.1）。
本设计不改 S4-C15 (a) 对 NativeActivity 路径的结论（那条路已通，不动），
只给 Activity 路径补一条走 Java 主循环的唤醒通道。

### 0.4 本设计的输入（现状核查结论，逐项有出处）

| # | 现状 | 出处 | 本设计落点 |
|---|---|---|---|
| 1 | `td_task_resume` 按 `home_sched` 分发：UI 归属 → `td_task_ui_enqueue`（入队 + `td_task_ui_wake`）；池归属 → `td_task_pool_enqueue`（condvar 唤醒 worker）；独立线程 → `td_task_dedicated_enqueue`（condvar） | `src/runtime/td_runtime.c:5584–5612` | §3.1：入队侧已通，三路只有 UI 路缺唤醒 |
| 2 | UI 恢复队列 + eventfd + `td_task_ui_resume_cb`（读空 eventfd 再排空）+ `td_task_ui_attach_looper`（`ALooper_addFd` 挂 looper）已全部实现；但只在 NativeActivity 路径上挂接 | `td_runtime.c:6765–6900`（队列/回调/挂接/唤醒/入队）；挂接调用点 `:2293–2302`（仅 `td_on_input_queue_created`） | §3.2、§4.1：机制本体无错，缺的是 Activity 路径上的挂接点与 pump |
| 3 | `td_task_ui_wake` 的回退：无 eventfd 时试 `ALooper_forThread()`（当前线程）；池线程与 Activity UI 线程上均为 NULL → 无操作 | `td_runtime.c:6856–6880` | §3.2：两条路都走不通的精确位置 |
| 4 | 排空点现为 5 处调用点：4 个任务分发器内的 D-70 (ii) 条件排空（权限 `:3742`、TTS 完成 `:3859`、TTS 失败 `:3872`、TTS 停止 `:3890`）+ 桥在 `td_event_fire` 内的条件排空（`:597–599`，有完成且 UI 线程时）；另有 eventfd 回调（Activity 上不存在）与显式 `td_task_drain_ui_resumes()` 调用（宿主/测试） | `td_runtime.c` 全文 grep（`td_task_drain_ui_resumes` 共 8 处出现：定义 + 头声明 + 5 处调用 + 1 处注释） | §3.3：排空点清单；D-75 原文的“三处”是 D-INT-104 加 TTS 停止分发器之前的计数，本设计按 5 处写 |
| 5 | `td_event_fire`（不含桥完成时）不排空；桥完成时才条件排空（完成分两段：先全部完成、再排空，见桥设计 §5.4） | `td_runtime.c:596–599`；桥设计 §5.4 | §5：桥语义不变；Handler tick 排空与桥排空互不干扰 |
| 6 | UI 线程身份：`td_activity_init`（Activity 路径，`:2283`）与 `td_input_init`（NativeActivity 路径，`:2159`）均在主线程上调 `td_task_record_ui_thread()`；`td_task_on_ui_thread()` 比对 `pthread_t` | `td_runtime.c:2254–2286`、`5780–5786` | §6：Handler 创建点与 UI 线程身份同一位置 |
| 7 | 载体 DEX 已有“载体类实现 Java 接口、方法体由后端发射”的先例：debug 标识（D-INT-97/99）给 Activity 类加 `View$OnClickListener` + `Choreographer$FrameCallback` 两个接口并实现方法；native 方法注册走 `td_register_carrier_natives`（现 20 项，D-73 由 17 → 20） | `src/backend-dex/carrier_templates.cpp:1727–1733`（帧回调）、`:2918–2930`（接口）；`td_runtime.c:1965` 起注册表注释 | §6.2：推荐方案的 DEX 改动面与先例一一对应 |
| 8 | JNI 环境是线程局部的（`g_td_env` 为 `_Thread_local`）；`td_jni_env()` 在未 attach 的线程上按需 attach（名 "TieDirect"）；方法 id 缓存走 `td_jni_init_cache` 的槽位表（失败即 panic，D-INT-42） | `td_runtime.c:252`、`1469–1531`、`td_jni_init_cache` 本体 | §6.4：唤醒路径在池/Binder 线程调 JNI 的合法性与缓存形态 |
| 9 | 取消语义：`td_task_cancel` 只置标志且**立即**把任务转为已取消态（D-60）；等待者经 `td_resume_list` → `td_task_resume` 入 UI 队列（不排空）；等待者以已取消完成须等一次排空 | DEVIATIONS.md D-60、D-62；`td_runtime.c:5216–5226` | §3.4：V-C3 等排空的精确链条 |
| 10 | coro-demo V-C3/V-C6 的现有口径是“如实记录”：取消后复查行出现即可（无论已取消/仍挂起）；V-C6 的“朗读完成”到达时机列为观察项、不预断 | `examples/coro-demo/src/main.t:20–32`（V-C3 页头注释）、`:108–111`（V-C6 注释）；`stage3/W12-TEST-INSTRUCTIONS.md` V-C3/V-C6 节 | §8：D-75 修完后这两处口径必须收紧，否则修没修测不出来 |
| 11 | 诊断码现状：TD-F 最高 523、TD-I 最高 106（TD-F-523+ / TD-I-106+ 预留给桥后批）；D-75 不新增诊断码 | 全仓 grep（2026-12-07）；桥设计 §9 | §5：无新诊断码；运行期失败用日志 + 通用码 1（C9 先例） |
| 12 | 偏差登记现状：DEVIATIONS.md 的 D- 偏差最高 D-78（D-INT-105 触摸布局契约）；D-75 本身即本项 | `src/sema/DEVIATIONS.md` | §6.6、§10：实施时更新 D-75、新增 D-79（Handler 唤醒契约） |

### 0.5 不在本设计范围内的事

- NativeActivity 载体：已有 ALooper + eventfd 唤醒，已通，不动（回归项只确认不破坏）。
- 桥第二批事件、超时、粘性语义：桥后批的事，与 D-75 的唤醒通道无关（唤醒通道是通用设施，后批事件分发到 UI 线程时自然受益，不另设计）。
- 任务组真机验证、D-55、通知任务形态、`$code` 任务字段 DEX 描述符、语音朗读停止用户事件：协程的其它遗留项，各有自己的立项，不在本设计展开。
- 工作池的动态缩容、调度器策略调整：D-75 只补唤醒，不碰调度策略（R-C6 原样）。
- 阻塞等待 API：总纲 §7.1 明言不提供，与 D-75 无关。

---

## §1 目标

用户在 Activity 载体上点“取消”后，不用再点一下屏幕才看到取消传播；工作池里跑完的
任务恢复到 UI 线程，不用等下一次点按或权限回调。具体说：

- 取消传播：取消点按的同一轮交互内（无需另一次点按），等待者以已取消完成，时延可测（§8 的 V-D75-1，≤100ms）。
- 池 → UI 恢复：工作池/独立线程完成的任务，UI 归属的等待者在空闲时也能立即恢复（§8 的 V-D75-2，≤100ms），不再等下一次 UI 事件。
- TTS 完成到达：Binder 线程到达的朗读完成，同样立即恢复（§8 的 V-D75-3，≤100ms）——D-75 原文“到达时机未定”的观察项至此有定论。
- 不回归：V-C1–V-C6 与 V-E1–V-E7 的判定口径不变（V-C3/V-C6 的口径只收紧，不放松）；全量套件只涨不掉。

验收形态（§11）：运行时单测（队列/合并协议/多线程丢唤醒）+ DEX 断言（载体接口与 native 方法）+ 真机 V-D75-1–V-D75-3 + V-C/V-E 回归。

---

## §2 本次新定事项

| # | 事项 | 决定（一句话） | 论证 |
|---|---|---|---|
| S4-D75-N1 | 根因定性 | D-75 不是“唤醒没接线”，是 S4-C15 (a) 的前提在 Activity 路径上不存在：无 ALooper 可复用，且光准备一个 native looper 也没用——Activity 主线程的 Java 循环不 pump 它（证明见 §4.1） | §3、§4.1；D-75、D-60 原文只写了“无 looper 可挂”，没写“准备了也没用”，本设计把后一半补上，否则实施会走弯路 |
| S4-D75-N2 | 唤醒通道选型 | 走 Java 主循环：`Handler`（主 looper）+ 载体 Activity 类实现 `Runnable`、`run()` 调 native 排空（§6 详述） | §4、§6；唯一同时满足“立即唤醒 + 在 UI 线程执行 + 不另起线程”的路线 |
| S4-D75-N3 | 既有排空点保留 | D-70 (ii) 的 4 处分发器条件排空、桥在 `td_event_fire` 内的条件排空、显式 drain 调用、NativeActivity 的 eventfd 回调——全部保留，不删不改；Handler 唤醒是新增路径 | §3.3、§5；旧排空点是已真机验证过的行为（V-C5 靠 D-70 (ii)），删任何一处都是回归；新增路径与旧路径都是 drain，幂等 |
| S4-D75-N4 | 语言与诊断零改动 | 不改语言（无新语法、无新 API、无新标准库声明）、不新增诊断码；运行期失败走日志 + 通用码 1（C9 先例） | §5；唤醒是运行时设施，用户代码无感知 |
| S4-D75-N5 | DEX 改动面定格 | 只改 Activity 载体（1 个接口 + 1 个方法 + 1 个 native 方法 + 1 个字段 + onCreate 里建 Handler）；NativeActivity 载体、WebViewClient、TTS 监听器、Receiver 类一律不动 | §6.2；改动面与 debug 标识（D-INT-97/99）的接口先例同款量级 |
| S4-D75-N6 | 工作分解 | H0–H7 共 8 项（§10）；主干是 H2–H4（运行时唤醒 + 载体接线 + 合并协议），H5/H6 是验证项 | §10；桥 E0–E10 的粒度先例 |

**计数核对**：新定 6 条（S4-D75-N1–S4-D75-N6）。待拍板 8 条（S4-D75-1–S4-D75-8，见 `stage4/D75-DECISIONS.md`）。

---

## §3 根因的精确机制

### 3.1 谁入队（已通，三路只有 UI 路缺唤醒）

`td_task_resume(task)`（`td_runtime.c:5584`）按任务的归属调度器 `home_sched` 分发：

| 归属 | 投递函数 | 唤醒机制 | 状态 |
|---|---|---|---|
| UI（`home == 0`） | `td_task_ui_enqueue`（`:6882`）：链入 UI 恢复队列 → `td_task_ui_wake()` | eventfd 写（有 eventfd 时）或 `ALooper_forThread()` 回退（无 eventfd 时） | **缺**：Activity 上两者皆无（§3.2） |
| 工作池（`1..N`） | `td_task_pool_enqueue`（`:6583`）：链入 worker 队列 → `pthread_cond_signal` | condvar，worker 线程阻塞在 `pthread_cond_wait` 上，信号即醒 | 已通 |
| 独立线程（`> N`） | `td_task_dedicated_enqueue`（`:6701`）：链入该任务的专属通道 → `pthread_cond_signal` | condvar，同款 | 已通 |

入队本身三路都通：UI 队列的入队（`g_td_ui_queue_lock` 保护的链表）与池/独立通道的入队是同一形态。
D-75 的缺口只在 UI 路的**唤醒**一步，不在入队。

### 3.2 谁唤醒（Activity 上两条路都走不通）

`td_task_ui_wake()`（`td_runtime.c:6856`）的逻辑分两档：

1. **有 eventfd**（`g_td_ui_eventfd >= 0`）：写 eventfd 唤醒挂在其上的 looper。eventfd 只在
   `td_task_ui_attach_looper(looper)` 里创建并 `ALooper_addFd` 挂接（`:6807`）。
   挂接的唯一调用点是 `td_on_input_queue_created`（`:2293–2302`）——NativeActivity
   输入队列创建时：`ALooper_forThread()`，无则 `ALooper_prepare(1)`，再把输入队列与
   恢复队列的 eventfd 一起挂到这个 looper 上。Activity 载体没有 NativeActivity 输入队列，
   `td_on_input_queue_created` 永远不跑，`g_td_ui_eventfd` 恒为 -1，第一档永不触发。
2. **无 eventfd**：试当前线程的 looper——`ALooper_forThread()`。在**工作池线程**上调用时，
   池线程从未准备过 looper，取 NULL；在 **Activity UI 线程**上调用时，Java Looper 不产生
   ALooper，同样取 NULL。两档都落空，`td_task_ui_wake()` 静默返回（无日志、无操作），
   恢复只入队、不唤醒。——这就是 D-75 的全部机制：入队成功、唤醒静默失败、队列等人来排空。

### 3.3 谁排空（现为 5 处调用点 + 1 个不存在的回调 + 显式调用）

UI 恢复队列的排空（`td_task_drain_ui_resumes()`，`:6768`：循环取节点、在调用线程上执行
各任务的入口函数）只在以下位置发生：

| # | 排空点 | 触发条件 | 线程 |
|---|---|---|---|
| 1 | `td_task_dispatch_permission_result` 内（`:3742`） | 调用线程是已记录的 UI 线程（D-70 (ii)） | 权限回调线程（Android 在 UI 线程投递） |
| 2 | `td_task_dispatch_tts_done` 内（`:3859`） | 同上 | TTS 回调线程（D-72：Binder 线程 → 通常不触发） |
| 3 | `td_task_dispatch_tts_error` 内（`:3872`） | 同上 | 同上 |
| 4 | `td_task_dispatch_tts_stop` 内（`:3890`，D-INT-104 加） | 同上 | 同上 |
| 5 | `td_event_fire` 尾（`:597–599`，桥 E4） | 本次完成了 ≥1 个桥等待者 **且** 调用线程是 UI 线程 | 事件分发线程（第一批事件全在 UI 线程） |
| — | `td_task_ui_resume_cb`（eventfd 回调，`:6796`） | eventfd 被写 | looper 线程（UI 线程）——**Activity 上不存在**（无 looper 可挂） |
| — | 显式 `td_task_drain_ui_resumes()` 调用 | 宿主/测试代码显式调 | 调用方线程 |

注：D-75 原文写的“三处排空点”（显式调用、eventfd 回调、三个分发器的 D-70 (ii)）
是 D-INT-104 之前的计数——当时只有权限/TTS 完成/TTS 失败三个分发器；
D-INT-104 加了 TTS 停止分发器，桥 E4 又加了 `td_event_fire` 内的一处。
本设计按现状 5 处调用点写，D-75 的更新（§10 H7）同步订正该计数。
`td_event_fire`（不含桥完成时）**不排空**——触摸按下等事件分发本身不触发排空。

### 3.4 为什么 V-C5 能过而 V-C3 要等排空（同一机制的两面）

- **V-C5 能过**：UI 恢复流程等的是权限任务。`onRequestPermissionsResult` 由 Android 在主（UI）
  线程投递（D-70 的前提）→ 分发器内 `td_task_on_ui_thread()` 为真 → 同步排空 →
  恢复段在 UI 线程上执行。排空点恰好就是完成点，时延为零。前提是权限未授予、真挂起：
  已授予时走快速路径、不挂起、不测恢复（测试说明要求先撤销录音权限重测）。
- **V-C3 要等排空**：取消点按在 UI 线程上调 `td_task_cancel`——被取消的内层任务立即终态，
  等待者经 `td_resume_list` → `td_task_resume` 入 UI 队列（§3.1），然后**没有人排空**：
  取消点按本身的事件分发（`td_event_fire`）不排空（无桥等待者完成时，第 5 处不触发），
  取消也不经过任何任务分发器（第 1–4 处不触发）。等待者以已取消完成，须等下一次 UI 线程
  分发（下一次点按、权限回调等）来排空。coro-demo 的 V-C3 注释与测试说明如实记录了这一点：
  取消后“等待者仍挂起 恢复队列待排空”，复查行“无论已取消/仍挂起，如实记录”
  （`examples/coro-demo/src/main.t:24–32`；`stage3/W12-TEST-INSTRUCTIONS.md` V-C3 节）。
- **V-C6 到达时机不定**：TTS 回调按 D-72 走 Binder 线程 → 分发器内 `td_task_on_ui_thread()`
  为假 → 不排空 → 恢复只入队，须等下一次 UI 线程分发。D-INT-101 那轮“主线程同时间戳即出”
  是该机该轮的实际线程恰好落在 UI 线程（或恰好有排空），不是机制保证——代码注释称
  Binder 线程，真机上未核实。D-75 修完后，到达时机应由唤醒通道保证，不再依赖回调线程。

---

## §4 候选修法比较

### 4.1 候选 A：UI 线程上 `ALooper_prepare` + eventfd（S4-C15 (a) 的字面延续）——**否决**

- **做法**：在 `td_activity_init` 里（UI 线程）调 `ALooper_prepare(1)` 建一个 native looper，
  再 `td_task_ui_attach_looper(looper)` 把已有的 eventfd 挂上去；`td_task_ui_wake` 的现有
  两档逻辑不动。
- **为什么不行（证明）**：`ALooper_prepare` 只创建 looper 对象，不 pump 它。looper 的回调
  （`td_task_ui_resume_cb`）只在有人调 `ALooper_pollOnce`/`ALooper_pollAll` 时才执行。
  NativeActivity 路径上 pump 的人是框架：输入队列挂 looper 后，NativeActivity 的线程循环
  调 `ALooper_pollOnce` 驱动输入泵，顺带驱动 eventfd 回调。Activity 主线程的循环是
  Java `Looper.loop()`，它只处理 Java `MessageQueue` 里的消息，**永远不会调
  `ALooper_pollOnce`**——Java Looper 与 ALooper 是两个独立的循环（Java 的是
  `NativeMessageQueue` 的 epoll，native 的是 `ALooper` 的 epoll，无桥接 API）。
  所以准备出来的 looper 永远等不到 pump，eventfd 写了也没人读，回调永不执行。
  现有代码就是这一点的旁证：`td_task_ui_wake` 的回退档在 UI 线程上调
  `ALooper_forThread()` 取 NULL——因为从来没人 `ALooper_prepare` 过；就算现在补上
  prepare，取到的 looper 依然没人 pump。
- **补救的代价**：要让它工作，必须再加一个 pump——要么在 UI 线程上找一个已有的 pump 点
  周期性调 `ALooper_pollOnce(0)`（那就是候选 F，被 E 支配，见 §4.5），要么另起一条泵线程
  跑 `ALooper_pollOnce`（回调跑在泵线程上，违反 R-C7“恢复段须在 UI 线程执行”，见 §4.4）。
  所以 A 不是“差一点”，是**在 Activity 路径上缺前提**，补前提的代价比换路线更大。
- 改动面：运行时小（`td_activity_init` 加两行）；代价：无唤醒效果（修了等于没修）；
  风险：给人“已修”的假象，V-D75-1 仍不过。

### 4.2 候选 B：Java `Handler`（主 looper）+ 载体 Activity 实现 `Runnable`——**推荐**

- **做法**（详见 §6）：`td_activity_init` 内以 JNI 建一个 `android/os/Handler`
  （绑 `Looper.getMainLooper()`），缓存其 `post(Runnable)` 方法 id；载体 Activity 类
  实现 `java/lang/Runnable` 接口，`run()` 方法调新增 native 方法 `nativeOnUiResume()`，
  后者调 `td_task_drain_ui_resumes()`；`td_task_ui_wake` 在 Handler 已建时改为
  `Handler.post(activity-as-Runnable)`，否则走现有 eventfd 路径（NativeActivity 与宿主不变）。
- **为什么行**：`Handler.post` 把消息放进 Java 主循环的 `MessageQueue`，主线程下一次
  `Looper.loop()` 迭代即取到并执行 `run()`——这就是 Android 应用主线程的唤醒机制本身，
  不需要另起线程、不需要 pump、回调天然在 UI 线程上执行（R-C7 满足）。
  时延：空闲主循环通常 <5ms；最坏一帧繁忙（~16ms）以内；远小于“等下一次交互”的无界时延。
- **改动面**：运行时（唤醒分发 + Handler 创建/缓存 + 合并协议，约一处函数 + 一处初始化）；
  DEX（Activity 载体：1 个接口 + 1 个方法 + 1 个 native 方法 + 1 个字段 + onCreate 建 Handler，
  与 debug 标识的接口先例同款量级，见 §6.2）；编译器/语言/诊断零改动。
  不新增权限（`Handler`/`Looper` 是框架基础 API）、不新增系统调用（`post` 是 Binder 线程
  内的 MessageQueue 操作，不走 Binder 跨进程）。
- **代价**：每次唤醒一次 JNI `CallVoidMethod`（`Handler.post`）+ 一个 `Message` 入队；
  合并协议（§6.3）把突发入队的多次唤醒合并为一次 post，正常流量下每恢复一次最多一次 post。
  耗电：无轮询、无常驻线程；只在有恢复时才 post，空闲零开销。
- **风险**：Handler 创建失败时降级为现有行为（§6.5）；`run()` 里的 drain 是重入安全的
  （与 D-70 (ii) 的同步排空同款，§6.4）；Activity 重建时 Runnable 引用须跟随新实例（§6.3）。

### 4.3 候选 C：`Choreographer.postFrameCallback`——**备选**

- **做法**：`td_activity_init` 内取 `Choreographer.getInstance()`，载体 Activity 类实现
  `Choreographer$FrameCallback`（debug 标识在 debug 构建里已经是这个接口，D-INT-97），
  唤醒时 `postFrameCallback(this)`，下一次 vsync 到时 `doFrame` 调 native 排空。
- **为什么是备选不是推荐**：时延以帧为单位——最坏一整帧（60Hz 约 16.7ms，120Hz 约 8.3ms），
  且只在 vsync 脉冲到来时才触发；无窗口焦点/息屏时回调可能推迟。同样要一个 DEX 接口 +
  一个方法，改动面与 B 相同，时延却比 B 差一个量级（B 是“下一个 loop 迭代”，C 是“下一个
  vsync”）。另：反复 post 帧回调会持续调度 vsync，让显示管线保持唤醒，耗电高于 B。
  唯一的优点是与 debug 标识的帧回调共用一套接口——但 debug 标识只在 debug 构建里存在，
  D-75 的唤醒必须在正式版里也有，不能依赖 debug 构建。
- 改动面：与 B 同款（DEX 接口 + 方法 + native）；代价：时延 ≤1 帧、息屏/无焦点时推迟；
  风险：与帧采样（D-INT-97）的回调互相干扰须核对。

### 4.4 候选 D：专职唤醒线程——**否决**

- **做法**：起一条 native 线程阻塞在 eventfd/condvar 上，UI 恢复入队时写 eventfd 唤醒它，
  它再排空队列。
- **为什么不行**：排空即执行恢复段，恢复段必须在 UI 线程上执行（R-C7；`CalledFromWrongThreadException`
  与界面更新都在此列）。唤醒线程自己不能排空——它只能再把排空 post 到 UI 线程，
  那就退化成 B 加一条线程。单独一条线程对唤醒没有任何增量收益，只有成本
  （常驻线程 + 一次跨线程交接 + 退出/detach 生命周期）。
- 改动面：运行时加线程 + 通道；代价：常驻线程、耗电；风险：线程退出时 JNI detach（`td_jni_detach_current_thread`
  已存在，但多一条生命周期要管）。**否决**。

### 4.5 候选 E：机会排空扩展（D-70 (ii) 推广到全部 UI 线程入口）——**备选（纵深，不作主路径）**

- **做法**：`td_event_fire` 在调用线程是 UI 线程时**无条件**排空（现在只在桥完成 ≥1 个等待者
  时才排空）；或再加几个载体回调入口（`dispatchKeyEvent`/`dispatchTouchEvent` 的 native 入口、
  `onResume` 等）调 drain。
- **为什么只能作纵深**：它把时延的上界从“无界”收窄到“下一次 UI 事件”，但**不消除无界**——
  用户静置手机时，池完成/Binder 到达的恢复仍然等不到任何 UI 事件。V-D75-2（空闲时池恢复）
  用 E 测不出来。另有热路径代价：每次事件分发多一次互斥锁 + 空队检查（高频触摸移动也在内），
  虽然单次约百纳秒，但改的是全应用最热的路径。还有验证上的掩蔽风险：若 E 与 B 并存，
  V-D75-1 的通过可能是 E 的同步排空而非 B 的唤醒——须靠 §6.5 的站点标记日志区分，
  否则分不清主路径是否真通。
- **定位**：若用户要点选 E，定位只能是“防御纵深 + Handler 创建失败时的降级模式”，
  不能替代 B。推荐是不做 E（§6 不写它；D-70 (ii) 与桥的 5 处条件排空已够作降级）。

### 4.6 候选 F：在 UI 线程入口点轮询 `ALooper_pollOnce(0)`——**否决（被 E 支配）**

- **做法**：`td_activity_init` 里 `ALooper_prepare`，再在每个 UI 线程 native 入口
  （`td_event_fire`、各分发器）结尾调 `ALooper_pollOnce(0, ...)` 非阻塞轮询，让 eventfd
  回调有机会跑。
- **为什么否决**：它与 E 是同一保证（“下一次 UI 事件时排空”），但多了 looper 准备、eventfd
  挂接、轮询调用三层机械——E 直接调 drain 即可，F 的 looper 是纯中介。且 `ALooper_pollOnce`
  在 UI 线程上轮询会与 Java 循环抢 fd 事件（无冲突但无意义）。**被 E 支配，否决**。

### 4.7 比较总表

| # | 路线 | 时延上界 | 执行线程 | 新线程 | DEX 改动 | 权限/系统调用 | 结论 |
|---|---|---|---|---|---|---|---|
| A | ALooper_prepare + eventfd | 无（无 pump） | — | 否 | 无 | 无 | **否决**：缺 pump 前提 |
| B | Handler + Runnable（推荐） | 下一个 loop 迭代（空闲 <5ms） | UI 线程 | 否 | 1 接口 + 1 方法 + 1 native + 1 字段 | 无 | **推荐** |
| C | Choreographer 帧回调 | ≤1 帧（~16ms），息屏推迟 | UI 线程 | 否 | 与 B 同款 | 无 | 备选：时延差一档 |
| D | 专职唤醒线程 | 取决于它 post 到 UI 的方式 | 须转 UI | 是 | 无 | 无 | **否决**：退化成 B 加线程 |
| E | 机会排空扩展 | 下一次 UI 事件（仍无界） | UI 线程 | 否 | 无 | 无 | 备选：只作纵深 |
| F | 入口轮询 ALooper | 下一次 UI 事件（仍无界） | UI 线程 | 否 | 无 | 无 | **否决**：被 E 支配 |

---

## §5 约束与不变量

| # | 约束 | 落点 |
|---|---|---|
| 1 | 不改语言 | 无新语法、无新关键字、无新标准库声明、无新 API；用户代码无感知；sema/parser/ir 不动 |
| 2 | 不新增诊断码 | TD-F 最高 523、TD-I 最高 106（预留给桥后批）；唤醒失败只记日志，不报编译期码；运行期失败码沿用通用码 1（C9 先例） |
| 3 | DEX 改动最小且只限 Activity 载体 | §6.2 的清单是上限：1 个接口（`Runnable`）+ 1 个方法（`run()V`）+ 1 个 native 方法（`nativeOnUiResume()V`）+ 1 个字段（Handler）+ onCreate 建 Handler；NativeActivity 载体、WebViewClient、TTS 监听器、Receiver 类不动；状态机仍不进 DEX（`Suspend` 到 DEX 仍报 TD-I-102） |
| 4 | 桥语义不变 | 桥的 §5.4（完成分两段、条件排空、事件块先行）原样保留；Handler tick 排空与桥的条件排空都是 `td_task_drain_ui_resumes()`，幂等——同一恢复只执行一次（`td_task_run_entry` 的终态分支是安全网，见 D-62）；桥第一批事件的判定口径（V-E1–V-E7）不变 |
| 5 | 恢复段仍在 UI 线程执行 | R-C7：分发器只查表 + 投递，不直接执行段；Handler tick 的 drain 在 UI 线程上执行（`run()` 由主循环调回）；工作池/Binder 线程永远不直接跑 UI 归属的段 |
| 6 | 取消语义不变 | S4-C1 (a1)：取消只置标志、检查点只在恢复点；`td_task_cancel` 的立即终态与等待者链表摘除（D-60/D-62）不动；唤醒只改变“恢复段何时执行”，不改变“取消何时生效” |
| 7 | NativeActivity 路径不动 | 该路径的 eventfd 唤醒已通；`td_task_ui_wake` 优先用 Handler（已建时）、否则走现有 eventfd 路径——NativeActivity 上 Handler 不建（`td_input_init` 不建），故行为零变化 |
| 8 | 宿主（无 JVM）路径不动 | 无 JVM 时 Handler 与 eventfd 皆无，`td_task_ui_wake` 仍是无操作，测试显式排空（现有行为） |
| 9 | 不新增权限、不新增常驻线程、不轮询 | Handler.post 是进程内 MessageQueue 操作；无 `SYSTEM_ALERT_WINDOW`、无前台服务、无轮询循环 |
| 10 | V-C1–V-C6 与 V-E1–V-E7 不回归 | 口径只收紧（V-C3/V-C6 的“如实记录”改为时延断言，见 §8），不放松；全量套件只涨不掉 |

---

## §6 推荐方案详细设计（候选 B）

### 6.1 接线图（时序）

```
工作池线程 / Binder 线程 / UI 线程（完成方）
  └─ td_task_complete / td_task_fail / td_task_cancel
       └─ td_resume_list ──► td_task_resume(waiter)          # 锁外，逐个
            └─ home == UI ──► td_task_ui_enqueue(waiter)     # 链入 UI 队列
                 └─ 队列由空变非空？ ──是──► td_task_ui_wake()
                 │                              └─ Handler 已建？
                 │                                   ├─ 是 ──► Handler.post(activity-as-Runnable)
                 │                                   └─ 否 ──► 现有 eventfd 路径（NativeActivity/宿主）
                 └─ 否 ──► 不 post（已有待唤醒，见 §6.3 合并协议）
Java 主循环（UI 线程，下一个 loop 迭代）
  └─ 取到 Message ──► TieDirectActivity.run()
       └─ nativeOnUiResume() ──► td_task_drain_ui_resumes()   # 在 UI 线程上执行各恢复段
            └─ 打站点日志行（n>0 时，见 §6.5）
```

关键点：完成方只入队 + post（不执行段）；执行方永远是 UI 线程上的 drain。
与 D-70 (ii) 的区别：D-70 (ii) 是“完成方恰好在 UI 线程时顺手排空”，B 是“完成方在任何
线程时都能唤醒 UI 线程来排空”——B 覆盖 D-70 (ii) 覆盖不到的全部跨线程到达。

### 6.2 DEX 侧改动（Activity 载体，清单即上限）

| # | 改动 | 形态 | 先例 |
|---|---|---|---|
| 1 | 载体 Activity 类实现 `java/lang/Runnable` | `cls.interfaces` 加一项（`TieDirectActivity` 的接口表） | debug 标识加 `View$OnClickListener` + `Choreographer$FrameCallback`（`carrier_templates.cpp:2918–2930`） |
| 2 | `run()V` 方法 | public 方法，体为调 `nativeOnUiResume()` 后 return；`registers_size`/`outs_size` 按最小形态 | 同 debug 的 `onClick`/`doFrame` 方法发射形态（`build_debug_on_click` 等） |
| 3 | native 方法 `nativeOnUiResume()V` | `make_native` 声明（`carrier_templates.cpp:297`）；运行时 `td_register_carrier_natives` 加一项，`.so` 加 `Java_*` 转发桩 | D-73 的 `nativeOnTaskEvent`（注册总数 20 → 21；注释里的 20 项枚举同步更新） |
| 4 | Handler 字段 | private 字段 `__td_ui_handler`，类型 `Landroid/os/Handler;` | debug 标识的 15 个实例字段同款（`__td_dbg_*`） |
| 5 | onCreate 里建 Handler | `nativeOnActivityCreate` 之后的用户体之前，或 `td_activity_init` 内以 JNI 建——二选一，见 S4-D75-5；建好后存字段（全局引用，见 §6.3） | `td_activity_init` 已在主线程上跑（`:2283` 的 UI 线程记录同位置） |

`verify_carrier_platform`：native 方法走既有的 0x100 跳过规则（D-73 已核实不需另补豁免）；
`run()` 是 public 接口方法，由 `verify_carrier_platform` 按接口查到，不须豁免
（与 D-INT-97 的接口方法同款）。`Suspend` 到 DEX 仍报 TD-I-102，不变。
NativeActivity 载体不加接口、不加方法、不加字段（回归断言见 §9）。

### 6.3 Handler 生命周期与合并协议（规范性规则）

**创建**：`td_activity_init` 内（UI 线程，已有 `JNIEnv*`）以 JNI 建 Handler：
`Looper.getMainLooper()`（静态方法）→ `new Handler(looper)` → 存全局引用。
类与方法 id 走 `td_jni_init_cache` 的槽位表（`android/os/Handler`、
`<init>(Landroid/os/Looper;)V`、`post(Ljava/lang/Runnable;)Z`；
`android/os/Looper`、`getMainLooper()Landroid/os/Looper;`）。
建失败（任一步返回 NULL 或抛异常）时：记一条 error 日志，Handler 置空，继续降级运行
（§6.5），**不 panic**——唤醒失败不是启动失败，应用仍可用既有排空点工作。
（`td_jni_init_cache` 本身的失败 panic 政策只针对缓存槽位本身；Handler 对象的创建
是运行期对象创建，不适用 panic 政策。）

**Runnable 引用**：post 的对象是载体 Activity 实例自身（`g_td_activity_jobject`，
`td_activity_init` 每次重建时更新，`:2268–2270`）。post 时取**当前**全局引用——
Activity 重建后旧实例的引用已被删、新的已建，post 永远用新的。
读引用与 `td_activity_init` 的更新须互斥：更新与读取同持 `g_td_sched_lock`
（该锁已保护 UI 线程身份与 eventfd 状态，见 `:5144` 注释），实施时核对
`td_activity_jobject()` 的读路径（现为无锁读，`:3336–3339`）并补齐。
已 post 但未执行的 Message 持有旧实例的强引用——旧实例在消息执行前不会被回收；
即使它执行时 Activity 已销毁，`run()` 也只是调 native 排空（队列是进程级的，
与活动实例无关），无害，不泄漏（消息执行后引用即释放）。

**合并协议（空→非空才 post）**：设 `g_td_ui_wake_pending` 标志，由 `g_td_ui_queue_lock`
保护（与队列同一把锁）。

- 入队（`td_task_ui_enqueue`）：持锁链入节点；若标志为 0，置 1 并记“须 post”；
  否则不 post（已有待唤醒在途）。锁外再 post——post 不在锁内做（JNI 调用不持运行时锁）。
- 排空（`td_task_drain_ui_resumes` 的收尾）：循环取节点直到队空；然后持锁复查：
  若队仍空，清标志为 0；若队非空（排空期间又有入队），不清标志、继续循环排空。
  ——该协议保证：**不丢唤醒**（标志清零只发生在持锁确认队空的那一刻；此后入队的节点
  必见标志 0 而 post）；**不泛滥**（突发入队只产生一次 post，drain 一次全取走）。
- 同步排空点（D-70 (ii) 的 4 处、桥的 1 处）同样走 `td_task_drain_ui_resumes`，
  故同样遵守该协议：同步排空把队排空后清标志，之后入队仍会 post；同步排空前已 post
  的 Message 随后执行时见队空、无操作（幂等）。
- 旧的 eventfd 路径不参与本协议：NativeActivity 上 Handler 不建，`td_task_ui_wake`
  仍走 eventfd 写（每次入队都写，沿用现有行为，不改）。

### 6.4 JNI 调用点与线程合法性

- post 的调用线程：任意线程（完成方：工作池线程、Binder 线程、UI 线程）。
  `Handler.post` 本身是线程安全的（MessageQueue 入队持锁），任意线程可调。
- `JNIEnv*` 的取得：调 `td_jni_env()`（`:1469`）。`g_td_env` 是 `_Thread_local`
  （`:252`），每线程首次调时 GetEnv 不到即 AttachCurrentThread（名 "TieDirect"，
  `:1505`），与 TTS 等路径在池线程上调 JNI 的形态一致。**JNIEnv 不得跨线程共用**
  （`td_runtime.c:236` 注释）——post 用的 env 必须是调用线程自己的，实施时
  `td_task_ui_wake` 内每次现取，不缓存。
- 方法 id：`post` 的方法 id 与 Handler 类引用走 `td_jni_init_cache` 槽位（进程级全局引用，
  跨线程可用的是 jmethodID 与全局类引用，JNIEnv 本身仍须每线程现取——两者分开，不混淆）。
- 失败处理：`post` 返回假（looper 已退出——应用退出时）或抛异常时，记一条 error 日志，
  本次唤醒丢失（队列留待下一次排空点；应用退出时队列本就不再被需要）。不 panic、不重试。

### 6.5 失败降级与可观测性

| 情况 | 行为 | 可观测性 |
|---|---|---|
| Handler 未建（创建失败或宿主无 JVM） | `td_task_ui_wake` 走现有 eventfd 路径；eventfd 也无时无操作 | 启动时一条 error 日志（只记一次）；行为与 D-75 现状一致 |
| post 返回假 / 抛异常 | 本次唤醒丢失，队列留待排空点 | 一条 error 日志（含返回值/异常描述） |
| Handler 正常 | 每次空→非空 post 一次 | `run()` 回调排空且 `n>0` 时打一条 info 日志：`task ui resume tick: drained <n>`（站点标记，见下） |

**站点标记日志（验收必需）**：`td_task_drain_ui_resumes` 的各调用点须能区分——
否则 V-D75-1 的通过分不清是 Handler tick 排空还是 D-70 (ii)/桥的同步排空。
规则：只在新路径（`nativeOnUiResume` → drain）打 `task ui resume tick: drained <n>`
（`n>0` 时打，`n==0` 不打，免得空转刷屏）；旧的 5 处同步排空点不打新行
（它们已有自己的调用点日志：权限/TTS 分发器的日志、桥的完成日志）。
时延 Δ 的读法（§8）：取消点按的 `长任务已取消` 行（时间 T）→
`task ui resume tick` 行（时间 T+Δ）→ 下一次点按的复查行读 `等待者已取消`。
Δ 从 test-log.txt 的毫秒时间戳直接相减。

### 6.6 契约登记与文件改动面

- `src/sema/DEVIATIONS.md`：更新 D-75（“已修：Handler 唤醒通道；排空点计数订正为 5 处调用点；
  ALooper_prepare 路线否决的理由”），新增 **D-79**（Handler 唤醒契约：
  创建点、Runnable 形态、合并协议、降级规则、站点日志）。
- `src/runtime/td_runtime.h`：`td_task_ui_wake` 的注释更新（Handler 优先、eventfd 回退）；
  新增 `td_on_ui_resume`（native 回调入口）声明。
- `src/runtime/td_runtime.c`：唤醒分发（Handler/eventfd 两档）、Handler 创建与缓存、
  合并协议标志、站点日志行、注册表注释的 20 → 21 项枚举。
- `src/backend-dex/carrier_templates.cpp`：Activity 载体加 `Runnable` 接口 + `run()` +
  `nativeOnUiResume` native 声明 + `__td_ui_handler` 字段 + onCreate 建 Handler；
  NativeActivity 载体不动。
- `src/backend-aarch64/`：`Java_*` 转发桩加 `nativeOnUiResume` 一项（D-73 同款核对：
  DEX 引用的 native 在 .so 中存在）。
- 不动：`src/sema/`、`src/parser/`、`src/ir/`、`stdlib/`、事件分发、DEX 发射器核心、
  打包签名、桥表与桥挂接。

---

## §7 线程模型（调用关系表）

| 线程 | 入队 | 唤醒 | 排空 | 备注 |
|---|---|---|---|---|
| UI 线程（主线程） | 可（热启动/取消/完成都在此） | `Handler.post`（自己给自己 post，消息在当前分发返回后执行，无重入） | D-70 (ii) 同步排空、桥条件排空、`run()` tick 排空 | `td_task_record_ui_thread` 在此记身份 |
| 工作池线程 | 可（池内段完成） | `Handler.post`（`td_jni_env` 按需 attach 该线程） | 不直接排空（只入队 + post） | 池线程的 env 是 attach 得来的，退出前须 detach（既有规则） |
| Binder 线程（TTS 回调） | 可（`td_task_dispatch_tts_*` 的完成） | `Handler.post`（同上） | 不直接排空 | D-72 的“非 UI 线程到达不排空”至此解除——排空改由 UI 线程的 tick 执行 |
| 独立线程 | 可 | `Handler.post`（同上） | 不直接排空 | 每任务一线程，用完回收（S4-C14 (a)） |
| NativeActivity 输入泵线程 | 可 | eventfd（现有，不变） | eventfd 回调（现有，不变） | NativeActivity 路径不建 Handler，行为零变化 |
| 宿主测试线程 | 可 | 无（无 JVM、无 looper） | 显式 `td_task_drain_ui_resumes()` | 现有行为，不变 |

不变量：**执行恢复段的线程永远是 UI 线程**（`run()` tick、D-70 (ii) 同步排空、桥条件排空
三者都在 UI 线程上）；完成方线程只入队 + post，永不直接执行 UI 归属的段
（R-C7；与 D-70 的“分发器只查表 + 投递”同款）。

---

## §8 演示与真机验证（V-D75-1–V-D75-3，唯一门禁）

演示分两处：coro-demo 收紧 V-C3/V-C6 的口径（不改轮换、不改包结构）；
新立小演示 `examples/d75-demo/`（包名 `com.example.d75demo`，仿桥 E10 的独立工程先例，
不改 coro-demo 的 6 次轮换）测池 → UI 空闲恢复。

| # | 验什么 | 怎么操作 | 看到什么算过 |
|---|---|---|---|
| V-D75-1 | 取消传播时延 | 装 coro-demo（D-75 修后包），点按到第 4 次开始长任务（听到长句朗读），朗读中再点按取消 | log 里 `长任务已取消`（时间 T）之后、**无需另一次点按**，即见 `task ui resume tick: drained 1`（时间 T+Δ），Δ ≤ 100ms；再点按一次，复查行读 `等待者已取消`。不过：Δ > 100ms，或复查仍 `等待者仍挂起` |
| V-D75-2 | 池 → UI 空闲恢复 | 装 d75-demo，点“池恢复演示”→ 界面出“池任务已启动”；不做任何点按，等 | 无需点按，log 里见 `池任务完成` 与 `池恢复完成`，两者时间戳差 ≤ 100ms；界面输出“池恢复完成”。不过：须点按/须等下一次事件才出现，或差 > 100ms |
| V-D75-3 | TTS 完成到达时延 | 装 coro-demo，点按到第 2 次朗读演示（有引擎手机），听完“你好” | 无需另一次点按，`语音朗读完成`（事件侧）之后 ≤ 100ms 内见任务侧 `朗读完成`（同一 log 时间戳相减）。不过：须另一次点按才出现，或差 > 100ms |
| 回归 V-C1–V-C6 | 协程六项 | 按 `stage3/W12-TEST-INSTRUCTIONS.md` 协程节重测一轮（V-C3/V-C6 按本节收紧后的口径） | 全部通过；其中 V-C3 的复查行须为 `等待者已取消`（不再接受“仍挂起，如实记录”）；V-C6 的 `朗读完成` 须满足 V-D75-3 的时延 |
| 回归 V-E1–V-E7 | 桥七项 | 按测试说明桥节重测一轮 | 全部通过；桥的 tick 排空与 Handler tick 排空互不干扰（同一恢复只执行一次，log 里无重复完成行） |

**时延阈值 100ms 的依据**（S4-D75-7 的推荐理由）：Handler.post 在空闲主循环通常 <5ms；
一帧繁忙约 16ms；100ms 留足余量，又远小于“等下一次交互”的无界时延；
test-log.txt 的时间戳是毫秒级，可直接相减，不用另接计时器。
**无引擎手机**：V-D75-1/V-D75-3 在该机上不可测（与 V-C3/V-C6 同款），跳过，只测 V-D75-2
（池恢复不依赖 TTS）。

---

## §9 主机套件（新增断言清单）

| # | 套件 | 新增断言 |
|---|---|---|
| 1 | runtime | UI 队列合并协议：空→非空 post 一次、连续入队不重复 post、排空后清标志、下一次入队再 post（post 调用走测试替身计数，见下） |
| 2 | runtime | 多线程丢唤醒：N 个线程并发入队的同时 UI 线程反复排空，最终队列空且全部任务都执行过一次（不多不少）——合并协议的竞态回归断言 |
| 3 | runtime | 降级：Handler 未建时 `td_task_ui_wake` 无操作、队列照常入队、显式排空仍能取走全部任务（旧行为复现，负面对照） |
| 4 | runtime | 恢复段执行线程：Handler tick 排空时 `td_task_on_ui_thread()` 为真（tick 在 UI 线程上跑的断言；宿主测试以主线程模拟 UI 线程） |
| 5 | e2e | Activity 载体 DEX 断言：实现 `java/lang/Runnable`、`run()V` 存在、`nativeOnUiResume()V` 存在、`__td_ui_handler` 字段存在；NativeActivity 载体 DEX 反向断言：无 `Runnable`、无 `run`、无 `nativeOnUiResume` |
| 6 | e2e | 正式版（无 debug）亦含唤醒接线（不依赖 debug 标识的接口与方法）；debug 版的帧回调与唤醒 `run()` 共存（两接口并存） |
| 7 | e2e | `nativeOnUiResume` 的注册核对：DEX 引用的 native 在 .so 的 `Java_*` 导出里存在（D-73 同款 V-S7 PKG-448 核对） |
| 8 | 全量 | 只涨不掉（基线 7063/7063，桥合入后）；新增断言覆盖 H2–H5 的验证标准 |

**测试替身说明**：宿主无 JVM，`Handler.post` 的 JNI 调用须走测试替身——
`td_task_ui_wake` 的 post 调用点后挂一个可注入的函数指针（默认指真 JNI post，
测试时指计数替身），与 ALooper 弱符号 stub 同款做法（`td_runtime.c:95–104` 的弱声明先例）。
替身只计调用次数、不真 post；drain 的执行仍由测试显式调。**独立验证规则**：
新断言须在修前形态上失败、在修后形态上通过（负面对照：关掉唤醒后 V-D75-1 的
主机模拟须复现“队列只增不减”）。

---

## §10 工作分解

> 每项交付后等用户点头再做下一项（第 1–4 阶段的节奏）；每项含交付物与验证标准；
> 真机验证项见 §8。

| # | 工作 | 交付物 | 验证标准 |
|---|---|---|---|
| H0 | 准备：基线与骨架 | d75-demo 骨架（包名、活动）；全量基线 7063/7063（桥合入后） | 骨架干净构建；全量基线一次跑通 |
| H1 | 运行时：Handler 创建与缓存 | `td_activity_init` 内建 Handler（主 looper）+ 全局引用；方法 id 进 `td_jni_init_cache` 槽位表；创建失败降级（日志 + 置空，不 panic） | 宿主单测：有 JVM 替身时建成功、无 JVM 时置空降级；真机 log 见 Handler 建成功的行（或失败行） |
| H2 | 运行时：唤醒分发 | `td_task_ui_wake` 两档：Handler 已建 → `Handler.post`；否则现有 eventfd 路径；post 用调用线程自己的 env（`td_jni_env` 现取） | 单测：UI/池/Binder 三线程调 wake 各 post 一次；NativeActivity 路径仍走 eventfd（无 Handler 时） |
| H3 | 运行时：合并协议 | `g_td_ui_wake_pending` 标志 + §6.3 的入队/排空协议；`run()` tick 的站点日志行 | 单测：§9 的 1–3 项（合并计数、多线程丢唤醒、降级） |
| H4 | DEX 侧：载体接线 | Activity 载体加 `Runnable` 接口 + `run()V` + `nativeOnUiResume` + `__td_ui_handler` 字段 + onCreate 建 Handler；`.so` 加 `Java_*` 转发桩；注册表注释 20 → 21 | e2e：§9 的 5–7 项；verify-apk PASS；DEX 不含状态机（`Suspend` 仍报 TD-I-102） |
| H5 | 演示与测试说明 | coro-demo 注释与测试说明收紧 V-C3/V-C6 口径；d75-demo 两页（池恢复、TTS 到达复核）；`stage3/W12-TEST-INSTRUCTIONS.md` 加 D-75 节（V-D75-1–V-D75-3） | 演示干净构建、三重验证；测试说明的口径与 §8 一致 |
| H6 | 真机验证 | V-D75-1–V-D75-3 + V-C1–V-C6 + V-E1–V-E7 回归（§8） | 全部通过；时延 Δ 从 test-log.txt 时间戳读出并记录 |
| H7 | 契约登记与合入 | DEVIATIONS.md 更新 D-75（计数订正为 5 处、A 路线否决、Handler 契约）+ 新增 D-79；合入 main（用户点头后） | 全量只涨不掉；合入后重打 coro-demo 与已验包逐字节一致（唤醒接线不改变已验行为时）或出新包重验 |

**工作量粗估**：8 项（H0–H7）。主干是 H2–H4（运行时唤醒 + 载体接线 + 合并协议）；
H1 是初始化（小）；H5/H6 是验证项。约当 1 个 D-INT 轮次的量级，实际以实施为准。

---

## §11 验收

### 11.1 主机验收

- 全量套件只涨不掉（基线 7063/7063；新增断言覆盖 H1–H4 的验证标准）。
- d75-demo 与 coro-demo 干净构建、三重验证（构建自验、verify-apk、apksigner v2+v3）。
- 运行时单测：合并协议计数、多线程丢唤醒、降级旧行为复现、tick 执行线程。
- DEX 断言：Activity 载体含唤醒接线、NativeActivity 载体不含、正式版亦含、注册核对通过。
- 诊断：无新诊断码（TD-F-523+ / TD-I-106+ 仍预留）。

### 11.2 真机验证（V-D75-1–V-D75-3，唯一门禁）

见 §8。时延 Δ 以 test-log.txt 的毫秒时间戳为准，不用另接计时器；
复查行须为 `等待者已取消`（V-C3 的“如实记录”口径至此退役）。

### 11.3 合入标准

- 全量套件 + 真机 V-D75-1–V-D75-3 + V-C/V-E 回归全部通过，用户点头后合入 `main`
  （第 1–4 阶段的合入节奏）；推送顺序：先推分支再推 main（桥合入的教训）。

---

## §12 风险与未定事项

| # | 风险/未定 | 说明 | 缓解 |
|---|---|---|---|
| R-D75-1 | Handler.post 的 JNI 调用在池/Binder 线程上取不到 env | `td_jni_env()` 按需 attach（名 "TieDirect"），但 attach 失败时本次唤醒丢失 | §6.4：attach 失败记日志、本次丢失、队列留待排空点；H2 单测覆盖三线程 post |
| R-D75-2 | 合并协议的竞态（丢唤醒/重复 post） | 标志清零与入队的时序错一位即丢唤醒（恢复永不到达）或 post 泛滥 | §6.3 写死协议（清零只在持锁确认队空时）；H3 多线程单测（N 线程并发入队 + 反复排空）是门禁断言 |
| R-D75-3 | Activity 重建时 Runnable 引用过期 | 旧实例的全局引用被删后 post 到野指针 | §6.3：post 取当前引用、读写同持 `g_td_sched_lock`；已 post 的旧实例消息执行无害（队列进程级） |
| R-D75-4 | `run()` tick 与 D-70 (ii) 同步排空的重入 | tick 排空时恢复段里再入队/再取消，drain 循环须正确处理 | drain 本身是循环取节点（已有）；恢复段内 `td_event_fire` 的重入与 D-70 (ii) 同款，已接受；H3 单测覆盖“恢复段内取消另一等待者” |
| R-D75-5 | 机会排空（候选 E）与主路径的掩蔽 | 若同时做 E，V-D75-1 的通过分不清是谁排空的 | §6.5 的站点日志区分；推荐不做 E（S4-D75-4）；若用户点选 E，验收只认 `task ui resume tick` 行 |
| R-D75-6 | V-C6 的回调线程在真机上未核实 | D-72 称 Binder 线程，但 D-INT-101 那轮同时间戳即出，实际线程未定 | V-D75-3 不依赖线程假设：无论回调在哪个线程，Handler tick 都保证时延；log 里同时记录回调线程（既有 `tts start/done` 行）与 tick 行，两相对照即核实 |
| R-D75-7 | Handler 创建失败的静默降级被误读为“已修” | 降级后行为与 D-75 现状一致，测试会以为修好了 | §6.5：创建失败记 error 日志（启动时可查）；H1 单测覆盖失败分支；真机验收先核对启动 log 里 Handler 建成功的行 |

---

## 附录 A 现状核查（本设计 §0.4 的逐项出处）

- `td_task_resume`：`src/runtime/td_runtime.c:5584–5612`（UI → `td_task_ui_enqueue` `:5599`；池 → `td_task_pool_enqueue` `:5604`；独立 → `td_task_dedicated_enqueue` `:5609`）。
- UI 队列/回调/挂接/唤醒/入队：`td_runtime.c:6765–6900`（`g_td_ui_eventfd` `:6765`；`td_task_drain_ui_resumes` `:6768`；`td_task_ui_resume_cb` `:6796`；`td_task_ui_attach_looper` `:6807`；`td_task_ui_wake` `:6856`；`td_task_ui_enqueue` `:6882`）。
- 挂接唯一调用点：`td_on_input_queue_created`（`:2288–2302`；`ALooper_prepare` `:2294`；`td_task_ui_attach_looper` `:2302`）。
- 排空 5 处调用点：权限 `:3742`、TTS 完成 `:3859`、TTS 失败 `:3872`、TTS 停止 `:3890`、桥在 `td_event_fire` 内 `:597–599`。
- `td_activity_init`：`:2254–2286`（UI 线程记录 `:2283`；`g_td_activity_jobject` 更新 `:2268–2270`）；`td_input_init` 的 UI 线程记录 `:2159`；`td_task_on_ui_thread` `:5780–5786`。
- 载体 DEX 接口先例：`src/backend-dex/carrier_templates.cpp:1727–1733`（Choreographer 帧回调）、`:2918–2930`（`OnClickListener` + `FrameCallback` 接口）；`make_native` `:297`；`nativeOnTaskEvent` 注册 `:2345`。
- native 注册：`td_runtime.c:1965` 起（20 项枚举注释）；`Java_*` 转发桩 `:3121` 注释。
- JNI：`g_td_env` 线程局部 `:252`；`td_jni_env` `:1469–1531`；`td_jni_init_cache` 槽位表（失败 panic，D-INT-42）。
- 取消链：`td_resume_list` `:5216–5226`；D-60/D-62（DEVIATIONS.md）。
- D-75/D-60/D-70/D-72/D-73：`src/sema/DEVIATIONS.md`（D-75 `:661` 起；D-60 `:266`；D-70 `:472`；D-72 `:503`；D-73 其后）。
- 桥：`stage4/STAGE4-EVENT-BRIDGE-DESIGN.md` §5.4（两段分离排空）、§5.6（第一批分发线程表）、§5.7（DEX 零改动）。
- 演示与说明：`examples/coro-demo/src/main.t:20–32`（V-C3 注释）、`:108–111`（V-C6 注释）；`stage3/W12-TEST-INSTRUCTIONS.md` 协程节（V-C1–V-C6，`:120–178`）。
- 诊断码：TD-F 最高 523、TD-I 最高 106（全仓 grep，2026-12-07）；D- 偏差最高 D-78。

## 附录 B 术语对照（本设计新增）

| 概念 | 含义 |
|---|---|
| 唤醒（wake） | 完成方通知 UI 线程“队列里有恢复待执行”的动作（Handler.post / eventfd 写）；只通知，不执行 |
| 排空（drain） | UI 线程上执行队列里全部恢复段的动作（`td_task_drain_ui_resumes()`）；只在 UI 线程上执行 |
| tick | Handler post 的消息被主循环取到、执行 `run()` 的那一次（站点日志 `task ui resume tick` 的来源） |
| 待唤醒标志 | 合并协议的标志（`g_td_ui_wake_pending`）：有未执行的 post 在途时为 1，队空且无在途时为 0 |
| 降级 | Handler 不可用时退回现有行为（只入队、靠既有排空点）；功能降级，不崩溃 |

## 合入记录（待填）

- （合入后填：合入提交、全量套件数、真机 V-D75-1–V-D75-3 结果、远端 HEAD。）
