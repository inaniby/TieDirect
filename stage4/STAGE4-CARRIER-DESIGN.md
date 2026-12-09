# 安卓原生窗口载体修法设计稿

> **状态**：设计稿，待用户拍板。**只写设计，未动实现代码。**
> 分支 `stage4-carrier-fix`（从 main `0693d69` 建；派单时基底写的是 `5f09523`，
> 但合入代理已先把第一批合入 main，main 前进到 `0693d69`——本分支以当前 main 尖建，
> 合入时若 main 再动则 rebase）；版本号仍是 `0.0.1-dev`。
> 本轮只做原生窗口（NativeActivity）载体本身的修法设计：(a) 只释 surface、
> (b) 全套（surface + 输入队列都释 + dispatch 转发），由用户读完本稿后拍板。
> 安卓窗口（Activity）载体不动；纯原生演示的 SurfaceView 出路见 §3.6 与 S4-CF-2。

---

## §0 背景与范围

### §0.1 问题

安卓原生窗口载体上 View 一帧都不画（D-INT-79）：默认载体（`--carrier native` 是默认）
构建的 View 应用黑屏。Activity 载体已绕过（W13-N1，V8/V9 已过），但原生载体本身未修。
本轮修的是载体本身，不是再绕一次。

### §0.2 根因（已证实，不是假设）

- **NativeActivity.onCreate 的三行**（AOSP 源码已核实，与 D-INT-78 测到的 format 4 一致）：
  `getWindow().takeSurface(this)`、`getWindow().takeInputQueue(this)`、
  `getWindow().setFormat(PixelFormat.RGB_565)`。
- **`Window.takeSurface` 文档原文**：“Take ownership of this window's surface. The window's
  view hierarchy will no longer draw into the surface, though it will otherwise continue to
  operate (such as for receiving input events)…”——View 层级不再往该 surface 画，但其它照常运作。
- **`PhoneWindow.takeSurface` 本稿再核**：全文件 7,558 行，`mTakeSurfaceCallback` 只出现两处——
  L379 字段声明、`takeSurface` 内 L1027 一句赋值 `mTakeSurfaceCallback = callback`，无空检查、
  无读出点（读出在 ViewRootImpl 侧）。故 `takeSurface(null)` 可释放，且释放后 ViewRootImpl
  读到的回调是 null，不再有人接管 surface，View 自绘。——“只做赋值、无空检查”与父代理
  2026-12-08 的核实结论一致，本稿读回原文再确认。
- **D-INT-79 排除链（8 项假设全死，见 `stage3/D-INT-79-ACTIVITY-CARRIER-PLAN.md` §2）**：
  黑帧盖住、WebView 特有、TieDirect 运行时、RGB_565 格式、View 未附加/不可见/无 surface、
  主 Looper 被堵、vsync 全局坏掉、surface/BufferQueue 坏掉——每一项都有真机证据。
  探针④（`View.post` + `View.postOnAnimation` 都触发）进一步收窄：主 Looper 在泵、VSYNC 已送达，
  断点在 NativeActivity 窗口自己的 ViewRootImpl 绘制步骤。

### §0.3 对照探针（已真机通过）

- 包：`~/workspace/takesurface-probe/takesurface-probe.apk`，21,006 字节，
  SHA-256 `717064c6470be1fef41db6b107d5aef022cd68447c04d9106d62be55fce1268e`。
- 单变量：以 `~/workspace/dint76/stock-view` 为底（纯 NDK NativeActivity + JNI setContentView
  普通 TextView“你好视图”，不绘任何原生帧），只加 Java 子类
  `com.example.stockview.StockViewActivity extends NativeActivity`，onCreate 里先
  `super.onCreate(b)`、再 `getWindow().takeSurface(null)`。**没有捆 `takeInputQueue(null)`，
  没有调 `setFormat`**。`.so` 与原包逐字节同（SHA `4344174d…` 两边一致）。
- 真机结果（2026-12-08 14:15，用户截图）：**白底黑字“你好视图”清晰可见，画出来了**。
  `gfxinfo` 帧数未随截图回传——V-A1 验收时须补 `Total frames rendered > 0` 与 `Contexts ≥ 1`
  两行（探针测试说明原判据，见 `~/workspace/takesurface-probe/TEST-INSTRUCTIONS.md`）。
- **ANR 与画无关**：同一份回传另有 ANR logcat——`Input dispatching timed out`，MotionEvent
  晾了 16 秒、进程被杀。探针故意没释输入队列、stock 代码又不泵 AInputQueue，故 ANR 是输入侧的，
  不是绘制失败。**反证**：MotionEvent 能进队列并等 16 秒才超时，说明 `takeSurface(null)` 之后
  输入队列仍到达——surface 与输入队列是 NativeActivity 里两处独立登记（探针源码注释原话），
  只释 surface 不动输入泵（(a) 的前提）有真机旁证。

### §0.4 本轮做三件事（都是设计，不含实现）

| # | 事项 | 形态 | 判定 |
|---|---|---|---|
| 1 | (a) 只释 surface | DEX：原生载体新增 onCreate 覆写（super → `takeSurface(null)` → 用户体）；输入保持 native 泵 | §3、§6.1 |
| 2 | (b) 全套 | (a) 之上加 `takeInputQueue(null)` + dispatchTouchEvent/dispatchKeyEvent 转发；输入改走 View 分发 | §4、§6.2 |
| 3 | 决策清单 | 新定 S4-CF-N1–N7 + 待拍板 S4-CF-1–S4-CF-6（(a)/(b) 二选一、SurfaceView、setFormat、dispatch 契约、验证演示、Handler） | `stage4/CARRIER-DECISIONS.md` |

### §0.5 前置条件（已满足）

- main `0693d69`（第一批已合入），全量 7623/7623、0 失败（合入时代理实测，以合入报告为准）。
- 原生载体输入泵已证实工作：V16（keytouch 触摸 17 次、按键 4 次）；V-C1-native 允许轮 +
  拒绝轮已过（权限任务形态在原生载体上全流程通，取消传播靠机会排空、无 tick 行是预期）。
- Activity 载体的 dispatch 转发与 Handler 唤醒已合入（D-INT-80、D-75），(b) 复用其 builder 与
  运行时入口，不新发明机制。
- debug 标识（D-INT-95/97/99）只在安卓窗口载体上存在；原生载体 debug 构建今天无标识，
  (a)/(b) 不改此现状（见 §11）。

---

## §1 目标

用户写完本轮后，`--carrier native`（默认）构建的 View 应用：

- (a) 之后：**能显示**（WebView/文本正常画出来，gfxinfo 帧数 > 0）；点按仍走 native 泵，
  演示轮换照常；View 本身收不到触摸（WebView 不能滚、点不了链接）——这是 (a) 的已知边界。
- (b) 之后：(a) 的全部 + **能触摸**（View 收到触摸/按键，.t 事件与 View 触摸共存，
  分发语义与安卓窗口载体一致，见 §4.3）。
- 纯原生演示（keytouch、greeting）无画面回归（§3.5 的举证：它们今天就不经 ANativeWindow 绘图）；
  将来有原生绘制需求时走 SurfaceView（另立项，不在本轮）。

---

## §2 新定事项（S4-CF-N1–S4-CF-N7，摘要；完整论证见 §3–§9）

| # | 事项 | 决定（一句话） |
|---|---|---|
| S4-CF-N1 | 根因定性 | 唯一根因是 `takeSurface(this)` 接管 surface（§0.2）；格式/Looper/vsync 均已死（D-INT-79 排除链）；探针单变量已证 `takeSurface(null)` 恢复绘制 |
| S4-CF-N2 | (a) 的 DEX 形态 | 原生载体新增 onCreate 覆写：super.onCreate → `takeSurface(null)` → 用户体 `onCreate$td`（若有）；寄存器与指令序列见 §3.2；新方法引用 `Window.takeSurface(SurfaceHolder$Callback2;)V`（D-INT-111 订正：初版误写 `Window$Callback2`，真机启动即 `NoSuchMethodError`） |
| S4-CF-N3 | 用户 onCreate 改名范围扩展 | 原生模式下**仅 onCreate** 改名 `onCreate$td` + 去 super 调用（validator 66 同款）；onStart/onDestroy 在原生模式下不动（无包装体，改名即丢用户体） |
| S4-CF-N4 | (a) 下输入与窗口 | 输入保持 native 泵（不释输入队列；V16 + 探针 ANR 反证）；`td_on_native_window_created` 不跑（窗口不到），首帧黑绘与 setBuffersGeometry 随之停用，启动窗口改由 View 首帧消除；`g_td_native_window` 恒 NULL，但生产代码无读出点（§3.5） |
| S4-CF-N5 | (b) 的形态 | (a) 之上加 `takeInputQueue(null)` + dispatchTouchEvent/dispatchKeyEvent 转发（复用 `build_dispatch_method` 与 `td_on_touch_event`/`td_on_key_event`；注册表“声明才注册”契约，运行时零改动）；分发语义继承 D-INT-107（0 → 跳过 super，非零 → 调 super） |
| S4-CF-N6 | setFormat 不在本轮 | 分开试（§5）；D-INT-78 已证格式不是 0 帧原因；探针截图在 RGB_565 下显示正常 |
| S4-CF-N7 | 工作分解 | CF-1–CF-7 共 7 项（§9）；CF-2（SurfaceView）推荐不做；没有一项依赖第二批小修补，也没有一项依赖桥第二批 |

**计数核对**：新定 7 条（S4-CF-N1–S4-CF-N7）。

---

## §3 (a) 只释 surface——详细设计

### §3.1 DEX 改动点（`src/backend-dex/carrier_templates.cpp`）

现状：原生载体类 `TieDirectActivity extends android/app/NativeActivity` **没有 onCreate 覆写**
（骨架 `kActivitySuper = "android/app/NativeActivity"`，`:81`；onCreate 占位只在 `is_activity`
分支加，`:2881–2889`；fill 循环的 onCreate 分支只在 `super == kActivityCarrierSuper` 时进，
`:3147–3152`）。NativeActivity.onCreate 原样跑：注册 surface + 输入队列、设 RGB_565、
`setContentView(mNativeContentView)`、经清单 `android.app.lib_name` 加载 .so。

改动（只动原生模式；安卓窗口载体不动）：

1. **骨架**：`is_activity` 为假时同样加一个 onCreate 占位（同名同描述符
   `(Landroid/os/Bundle;)V`，public），供 fill 循环填体。
2. **fill 循环**：加分支——`m.name == "onCreate" && cls.super_name == kActivitySuper` 时
   用新 builder `build_native_on_create(desc, super_desc, has_renamed("onCreate"), debug_line)`
   填体（与 `:3147` 的 Activity 分支并列，互斥）。
3. **新 builder**（仿 `build_activity_on_create`，`:2004` 的体 + fixup 模式）：
   寄存器 `registers_size=4`、`ins_size=2`、`outs_size=2`（比 Activity 包装多一个寄存器，
   用来放 null 常量；Activity 包装是 3 个寄存器，v0 复用为库名字符串临时量）。
   `v0 = Window`（move-result-object）、`v1 = this`（p0）、`v2 = Bundle`（p1）、`v3 = null`。

   无用户体时的指令序列：

   ```
   invoke-super {v1, v2}, Landroid/app/NativeActivity;.onCreate(Landroid/os/Bundle;)V
   invoke-virtual {v1}, Landroid/app/Activity;.getWindow()Landroid/view/Window;
   move-result-object v0
   const/4 v3, 0x0
   invoke-virtual {v0, v3}, Landroid/view/Window;.takeSurface(Landroid/view/SurfaceHolder$Callback2;)V
   return-void
   ```

   有用户体时，在 `return-void` 之前加一行：

   ```
   invoke-virtual {v1, v2}, <activity>.onCreate$td(Landroid/os/Bundle;)V
   ```

   ref fixups（`DexRefFixup`，Method 种，与 `build_activity_on_create` 的 `:2050–2062` 同款）：
   super onCreate（`android/app/NativeActivity`）、`getWindow`（`android/app/Activity`）、
   `takeSurface`（`android/view/Window`，描述符含 `Landroid/view/SurfaceHolder$Callback2;`）、
   `onCreate$td`（载体类自身，有用户体时）。排表须在填体之后（D-INT-80 的既有规矩，`:3201`），
   新方法引用随 fixup 进表，无须另改排表逻辑。
4. **新方法引用**：`Window.takeSurface` 在 `src/` 与 `tests/` 里今天出现 0 次（已核），
   须新加。`$` 类型（`SurfaceHolder$Callback2`）在引用表里的处理，实施时须确认——
   全仓另有“Java 类名 `$` 试解逻辑重复”的已知缺口，(a) 不修它，只要求新引用能进表；
   负面对照：修前 DEX 无此引用（`dexdump` 核对）。
5. **校验**：`verify_carrier_platform` 须放行——新 onCreate 是 public 覆写（框架方法，
   非私有，无 invoke-direct 要求）；新方法引用是框架方法（非载体私有方法，不须豁免）。
   实施验收：旧 DEX 跑新检查须失败（无 takeSurface 引用）、新 DEX 须通过（D-INT-105 同款
   “新增检查须旧工件失败、新工件通过”规则）。

   **D-INT-111（2026-12-08，真机启动即崩）**：初版把参数类型写成 `Window$Callback2`，
   webview-demo 与 coro-demo 两包在 `TieDirectActivity.onCreate` 报
   `NoSuchMethodError: No virtual method takeSurface(Landroid/view/Window$Callback2;)V`。
   正确是 `SurfaceHolder$Callback2`——探针 DEX（javac 产出、真机已证）即此形态，
   AOSP `PhoneWindow.java` 亦然（`import android.view.SurfaceHolder.Callback2;`，
   `public void takeSurface(Callback2 callback)`）。`javap android.jar` 查不到
   takeSurface（@hide 方法不在公开 android.jar 里），主机校验拦不住；今后手写的方法
   引用须以探针 DEX 为准。设计稿本节签名已按此订正；寄存器编号仍按 D-84（见 DEVIATIONS.md）。

### §3.2 时序（为什么 super 之后、addView 之前这个点是对的）

1. `super.onCreate`（NativeActivity.onCreate）：注册 surface + 输入队列、设 RGB_565、
   `setContentView(mNativeContentView)`、加载 .so → `ANativeActivity_onCreate` →
   `td_input_init` 装回调（`src/runtime/td_runtime.c:2295`，含 `onInputQueueCreated` /
   `onNativeWindowCreated` / `onDestroy` 三组）。此时窗口尚未 addView（窗口 addView 在
   `handleResumeActivity`，onCreate 返回之后），ViewRootImpl 尚未读 surface 回调。
2. `takeSurface(null)`：清 `mTakeSurfaceCallback`（PhoneWindow 只做赋值，无空检查）。
   探针子类就是这个顺序（`StockViewActivity.java` 注释原话：“still before the window is
   added (ViewRootImpl.setView has not read the callback yet)”），真机已证。
3. 用户体 `onCreate$td`（若有）：code-a-demo 的体是 `setTitle`，不碰 surface；一般用户体
   在 super 之后跑，与今天顺序一致（§3.3）。
4. onCreate 返回 → `handleResumeActivity` → `wm.addView` → ViewRootImpl 读回调是 null →
   不再有人接管 surface，View 自绘。——与探针的时序完全一致，DEX 版只是把子类的两行
   换成模板生成。

### §3.3 用户 onCreate 改名范围扩展（`src/backend-dex/synth_classes.cpp:323–336`）

现状：改名（`onCreate → onCreate$td`）+ 体内 super 调用剥离，只在
`carrier_kind == kActivity && (onCreate|onStart|onDestroy)` 时做。剥离的理由是校验项 66：
invoke-super 要求调用方与目标同名同 proto，`onCreate$td` 并不覆写 `onCreate`，留着 super
调用会产出 ART 拒载的 DEX；包装体已在用户体之前恰好调一次 super，故去掉是语义保持的
（`carrier_templates.cpp:1985–2000` 的 D-INT-80/82 注释）。

原生模式今天：用户 onCreate 原样实码覆写（fill 循环 `:3147` 的注释原话），体内 super 调用保留，
跑一次 NativeActivity.onCreate。

改动（只扩 onCreate，不扩 onStart/onDestroy）：

- 改名条件改为“Activity 三者 + 原生仅 onCreate”，即
  `renamed = (carrier_kind == kActivity && (onCreate|onStart|onDestroy)) || (carrier_kind == kNative && name == "onCreate")`。
  剥离规则不变（只删 `symbol == onCreate` 的 void CallSuper，其余 super 调用保留）。
- **为什么 onStart/onDestroy 不扩**：原生模式下没有它们的包装体；改名后用户体叫
  `onStart$td`/`onDestroy$td`，没人调它，用户体直接丢失——是回归。只扩有包装体的 onCreate。
- **为什么必须剥 super**：包装体已调一次 super.onCreate；用户体若再调，第二次
  NativeActivity.onCreate 会重注册 `takeSurface(this)`，把修复抵消回去（§10 风险 4）。
  剥离后 code-a-demo 的体只剩 `setTitle`，顺序与今天一致（super 先、体后），语义保持。
- 实施验收：code-a-demo 的 DEX 里 `onCreate$td` 不含 invoke-super；负面对照：修前形态
  （改名不剥）须被新检查命中。

### §3.4 输入保持 native 泵（不释输入队列）

- `takeInputQueue` 不动：`td_on_input_queue_created`（`td_runtime.c:2501`）照常跑——
  取队列、挂 looper（`ALooper_forThread()`，无则 `ALooper_prepare(1)`）、
  `AInputQueue_attachLooper(queue, looper, 1, td_on_input, NULL)`、
  `td_task_ui_attach_looper(looper)`（UI 恢复队列的 eventfd 挂同一 looper，S4-C15 (a)）。
  事件分发（`td_on_input`，`:2530`；事件 5/6/7/8/9）与 UI 恢复路径（5 处同步排空点 +
  eventfd 回调）**全部不变**。
- 依据：V16（keytouch 触摸 17 次、按键 4 次，原生载体泵工作）；探针 ANR 反证（§0.3）——
  只释 surface 后 MotionEvent 仍进队列，说明输入队列的到达不依赖 surface 回调。
- (a) 下 log 里仍应有 `input pump: motion event action=…` 行（V-A2 的判据）。

### §3.5 原生窗口不到的后果（含对任务假设的纠正）

按 PhoneWindow 只存回调 + `takeSurface` javadoc 推断：回调被清后，surfaceCreated 不再投递给
NativeActivity → `APP_CMD_INIT_WINDOW` 不到 → `td_on_native_window_created`
（`td_runtime.c:1919`）不跑。后果三件（实施须逐件核对，V-A3 验收）：

1. **首帧黑绘停用**：`td_on_native_window_created` 内的 `setBuffersGeometry(RGBA_8888)` +
   `td_draw_first_frame`（D-INT-69/75/78 的代码）在 (a) 路径上成死代码。启动窗口改由 View 首帧
   消除——标准 Activity 行为，V-A1 验收含“无启动窗口久留”。
2. **窗口格式留 RGB_565**：`setBuffersGeometry` 不跑，格式不被改成 1（见 §5 的 setFormat 旋钮）。
3. **`g_td_native_window` 恒 NULL**：已核——生产代码无读出点。`td_native_window()` 的唯一
   调用方是 `tests/runtime/test_runtime.c` 的单测（`:2381–2514`）；`src/`、`stdlib/` 内无生产
   调用方（已 grep）。故无空指针风险；实施验收仍须复核（若合入前新增了调用方，须先判空）。

**纠正（重要）**：任务派单时称“纯原生演示（keytouch、greeting）丢 surface 得另用 SurfaceView”。
读回源码后此说法不成立——两演示今天就不经 ANativeWindow 绘图：

- `examples/greeting/src/main.t`：只有 `变量 问候框: 文本框` 字段声明（从未赋值、从未
  addView）+ 创建完毕打 log `你好 TieDirect`；无 setContentView、无 ANativeWindow 调用。
- `stage3/keytouch-demo/src/main.t`：问候工程 + `按键按下`/`触摸按下` 两事件；同款，无绘图。
- 全仓无生产代码调 `td_native_window()`，无 .t 绘制 builtin 经原生窗口。

两演示今天屏幕就是黑的（首帧黑），(a) 后仍是黑的——**无画面回归**；它们的价值是 log 行与事件，
泵 intact 故照常。SurfaceView 因此不是 (a) 的前置（见 §3.6）。

### §3.6 SurfaceView 出路（D-INT-79 §3.2(3) 的既有草图，本轮不做）

- 形态（只写方向，不展开设计）：生成布局里放一个 SurfaceView → SurfaceHolder 回调取 Surface →
  `ANativeWindow_fromSurface` → 复用 `td_on_native_window_created` 路径（setBuffersGeometry +
  首帧）绘入。只在**将来有原生绘制需求**时做（游戏、自定义画布、AsterUI 式原生渲染）。
- 本轮不做（S4-CF-2 推荐）：现有演示无原生绘制（§3.5 的举证），做了无人用；且 SurfaceView 的
  holder 生命周期（surfaceCreated/Destroyed）与窗口生命周期（onNativeWindowCreated/Destroyed）
  的对应关系须另行验证，是独立的工作量。
- 若用户坚持同轮做：工作量另计（DEX 须新 SurfaceHolder 回调模板类 + 运行时
  `ANativeWindow_fromSurface` 接线 + holder 生命周期单测），且 V-A 须加原生绘制验证项。

### §3.7 (a) 的边界（写死，不含糊）

- View 能画；View **收不到触摸**：`takeInputQueue(this)` 仍注册，输入走原生队列，
  View 管线旁路——与 `takeSurface` 的 javadoc 对称（`takeInputQueue` 后 View 层级不再收输入事件）。
  后果：WebView 不能滚、点不了链接；文本框无法点按聚焦（IME 走 View）；步骤页显示正常，
  点按走原生泵轮换（D-INT-107/108 的坐标按钮形态不受影响——广播按钮靠坐标分发，不是 View 点击）。
- `td_on_native_window_created` 不跑（§3.5）；D-INT-69 的“接管窗口消启动窗口”在 (a) 路径失效，
  改由 View 首帧消启动窗口。
- debug 标识：原生载体今天无标识，(a) 不加（§11）。

---

## §4 (b) 全套——详细设计

(b) = (a) 的全部改动 + 本节两处。**验证上 (a) 先行、(b) 后行**（各带独立 V 项，见 §6），
以便定位；实现上 (b) 可以一次做完（改动面小，见 §4.1），是否分两轮提交由 S4-CF-1 拍板。

### §4.1 DEX 改动（在 (a) 之上加两处）

1. **onCreate 包装体里再加一行释放**（与 `takeSurface(null)` 同一 v0 Window、同一 v3 null，
   插在 takeSurface 之后、用户体之前）：

   ```
   invoke-virtual {v0, v3}, Landroid/view/Window;.takeInputQueue(Landroid/view/InputQueue$Callback;)V
   ```

   新方法引用 `Window.takeInputQueue(InputQueue$Callback;)V`（框架方法，同 §3.1 的 fixup 模式）。
   `takeInputQueue(null)` 后，框架不再把输入队列交给 native——`onInputQueueCreated` 永不到。
2. **dispatch 覆写**（复用，不新写 builder）：骨架里加 `dispatchTouchEvent` /
   `dispatchKeyEvent` 覆写声明（与 Activity 分支 `:2900–2920` 同款：public、registers_size=5、
   ins_size=2、outs_size=3）+ `nativeOnTouchEvent` / `nativeOnKeyEvent` 两个 native 声明
   （`0x109`，public|static|native）；fill 循环里用现成的 `build_dispatch_method`
   （`carrier_templates.cpp:2183`，参数化 name/event_desc/native_name/native_desc），
   `super_desc` 取 NativeActivity 的描述符——dispatch 解析到 `Activity` 的实现（NativeActivity
   不覆写 dispatch，二者同款）。
3. **注册表与排表**：新方法引用（2 dispatch 的 super 目标 + 2 native）随 fixup 进表；排表仍在
   填体之后（D-INT-80 规矩）。

### §4.2 运行时零改动（复用已存在的两路）

- **分发入口已存在**：`td_on_touch_event`（`td_runtime.c:3447`）读 `MotionEvent.getAction` /
  `getX()` / `getY()`（lazy GetMethodID），映事件 7/8/9；`td_on_key_event`（`:3490`）读
  `getAction` / `getKeyCode`，映事件 5/6；返回 `td_event_fire(...) != 0 ? 1 : 0`。
  BACK DOWN 在 `td_on_key_event` 内一次 finish（`g_td_finished` 守卫，调 `td_activity_finish()`，
  与泵内 BACK 路径同款终点，D-INT-26/64）。
- **注册已存在**：`kActivityNatives` 表（`:2128`）已含 `nativeOnTouchEvent` / `nativeOnKeyEvent`
  两项（`:2141–2144`）；`td_register_carrier_natives()` 在 `td_input_init` 内调（原生窗口路径，
  BATCH1 设计 §5.1 已核）；注册契约是“**声明才注册**”（`:2067–2075`：每项先
  `GetStaticMethodID` 探针，miss 即 info 级跳过）——DEX 一声明即注册，**运行时零改动**。
  （D-INT-45/46 的教训：探针须用 `GetStaticMethodID`，载体 native 是 static 的；本轮不碰该处。）
- **D-75 Handler 不进本轮**：Handler 建在 `td_activity_init`（安卓窗口载体），原生载体走
  `td_input_init`，不建 Handler。(b) 之后 UI 恢复仍靠 5 处同步排空点（D-70 (ii) 的 4 处分发器 +
  桥的条件排空），与原生载体今天一致（V-C1-native 已证：取消传播靠下一按机会排空，无 tick 行是预期）。

### §4.3 分发语义继承（D-INT-107，已核对 builder 代码）

`build_dispatch_method`（`:2183–2200`）的体是：iget-wide mNativeHandle → invoke-static native →
move-result v2 → `if-eqz v2, +6` → invoke-super → move-result v2 → return v2。
即：**native 返回 0（无 .t 处理块）→ 跳过 super（事件丢弃，View 收不到）；非零（有处理块）→
调 super（View 也收到）**。与 D-INT-107 纠正后的机制一致（“native 返回 0 才跳过 super，
非零时调 super”；DOWN 有处理块 → 返回 1 → WebView 收到 DOWN；UP 无处理块 → 返回 0 →
super 被跳过 → WebView 收不到 UP）。
D-INT-115 订正：此前此处写的是 `if-nez v2, +6`——if-nez（0x39）在 v2 != 0 时分支，与上
述语义正好相反，shipped 代码实际是“非零跳 return、0 调 super”（D-INT-114 (c) 对代码
的读法是对的；补轮称“if-nez 的分支条件是 v2 == 0”才是错的——if-nez 在 v2 != 0 时分支，
if-eqz 才在 v2 == 0 时分支；dexdump 自解 0x39 为 if-nez、目标 000c return）。D-INT-115
把 builder 改为 `if-eqz`（0x38），代码与本节语义一致；语义本身（契约）不动。

后果（写死）：

- View 触摸只在 **.t 订阅了对应事件型**时才透传。轮换演示只订阅 `触摸按下`（7）→ DOWN 透传、
  MOVE/UP（8/9）不透传 → WebView 滚动与点击在默认演示形态下仍不通。**与安卓窗口载体今天同款**
  （D-INT-107 的步骤页按钮教训即此语义的后果；桥的广播按钮改走坐标分发正是绕过它）。
- 本轮**继承原样**（S4-CF-4 (a)），不改契约。改契约是跨载体行为变更：须重验 bridge-demo V-E3
  的按钮形态与 D-INT-107 的坐标绕法，且 `td_on_touch_event` / `td_on_key_event` 两载体共用，
  一改两边都变——另立项（见 §11）。
- V-B1 的验收须按此口径写（§6.2）：要测 WebView 滚动/点击，演示须先同时订阅 DOWN + MOVE + UP
  （空处理块放行亦可，见 S4-CF-5）。

### §4.4 输入队列释放的连锁

- `onInputQueueCreated` 永不到 → `td_on_input_queue_created`（`:2501`）不跑 → ALooper 挂接与
  `td_task_ui_attach_looper`（eventfd）都不跑 → UI 恢复无 eventfd 唤醒（见 §4.2）。
- `td_on_input`（`:2530`，泵）成死代码（队列永不创建）；`g_td_input_queue` 恒 NULL，
  `td_on_input` 的 NULL 守卫已存在（`queue == NULL` 即返 1），无崩溃风险。
- **不要走的弯路**：D-75 设计 §4.1 已否决“UI 线程上 `ALooper_prepare` + eventfd”——
  `ALooper_prepare` 只创建 looper 对象，不 pump 它；Activity 主线程跑 Java `Looper.loop()`，
  永远不会调 `ALooper_pollOnce`。本轮不补 looper、不补 pump（§11）。
- 回退：开关控制（§9 的 CF-4 验收含“关回 (a) 即回退”——(b) 的改动只在 DEX 模板层，
  构建时选 (a) 形态即回退，无须改运行时）。

### §4.5 (b) 的边界

- (a) 的边界全部解除（View 能画且能触摸），但受 §4.3 的语义限制（只订阅的事件型透传）。
- 纯原生演示：与 (a) 同款（§3.5——无画面回归；事件改走 dispatch，V-B2 验收）。
- BACK 退出：改走 `td_on_key_event` 内的一次 finish（V-B3 按 V19 口径验收：二次进入复位
  D-INT-64 在 `td_input_init` 内，(b) 不动它）。

---

## §5 setFormat 旋钮（分开试，不捆在本轮）

- 现状：NativeActivity.onCreate 设 `setFormat(RGB_565)`（format 4）；D-INT-78 已证格式**不是**
  0 帧原因（格式改成 1、buffer 已是 format 1，仍 0 帧）；探针截图在 RGB_565 下白底黑字正常。
- 本轮**不调**（S4-CF-3 (a)）：(a)/(b) 的验收只看“画出来 + 触摸到”，不管色深。
- 若 V-A1 的 WebView 截图出现色带/偏色（富内容：渐变、图片）：加一行进同一 onCreate 包装体
  （takeSurface 之后、用户体之前），二选一：`setFormat(1 /* RGBA_8888 */)` 或
  `setFormat(-3 /* TRANSLUCENT */)`——值由彼时拍板；`const/4` 可装 -3（范围 -8..7），
  寄存器仍是 v3（复用 null 槽位须先改 const/4 的值，顺序是先 setFormat 后 takeSurface，
  或另用 v0 暂存——实施时定）。调用点须在首个 traversal 之前（onCreate 内即满足）。
- setFormat 与 takeSurface 互不干扰（两个独立调用）；D-INT-78 的教训是“格式改了仍 0 帧”，
  不是“格式不能改”——不要把本节读成“格式有问题”。

---

## §6 演示与真机验证

测试说明格式照 `stage3/W12-TEST-INSTRUCTIONS.md` 现有章节：每项写清测什么、怎么操作、
看到什么算过（含“不过”的情形）。以下为设计稿的验证项定义（测试说明正文在 CF-3/CF-5 写，
包表随包更新）。**验证分两步**：(a) 先行（V-A1–V-A4），(b) 后行（V-B1–V-B4）；
若 S4-CF-1 选 (b) 一轮做完，则 V-A 与 V-B 同轮跑，但判定各自独立、定位时分开报。

### §6.1 (a) 的验证（V-A1–V-A4）

| # | 测什么 | 怎么操作 | 看到什么算过 |
|---|---|---|---|
| V-A1 | (a) 画出来 | webview-demo 换 `--carrier native` 重打（源码不动；先卸载安卓窗口包，同包名）；启动，等 2–3 秒；截图；`adb shell dumpsys gfxinfo <包名>` | 屏幕出现两行字（`你好TieDirect` + `你好 世界\|普通方法不可达`，V8 同款口径）；`Total frames rendered > 0`、Contexts ≥ 1（探针测试说明原判据，探针轮未回传 gfxinfo，本项补）；启动窗口无久留（View 首帧消启动窗口，§3.5） |
| V-A2 | (a) 输入泵仍在 | keytouch-demo 换 `--carrier native` 重打；启动，点按屏幕数次、按音量键数次；抓 `test-log.txt` | log 见 `input pump: motion event action=…` 行与 `触摸按下` / `按键按下` 行（V16 口径）；屏幕仍黑是预期（§3.5——两演示无 View、无原生绘图） |
| V-A3 | (a) 原生窗口不到（反向判据） | 同 V-A1 的包与 log | log 里**无** `native window:` 行（`td_on_native_window_created` 不跑，§3.5）；**若出现**，即机制假设错——停下复核，不得把 V-A1 的“过”当成窗口也到的证据 |
| V-A4 | (a) 回归 | coro-demo 换 `--carrier native` 重打；V-C1-native 允许轮重跑一轮（第 1 次点按 → 弹窗 → 允许 → `权限已授予`）；BACK 退出重进一次（V19 口径） | 允许轮过；二次进入后创建完毕重跑、无 ANR；log 里无 `task ui resume tick` 行是预期（原生载体无 Handler） |

### §6.2 (b) 的验证（V-B1–V-B4）

| # | 测什么 | 怎么操作 | 看到什么算过 |
|---|---|---|---|
| V-B1 | (b) View 触摸透传 | webview-demo 换 `--carrier native` 重打（(b) 形态）；演示须先同时订阅 `触摸按下` / `触摸移动` / `触摸抬起`（DOWN + MOVE + UP，空处理块放行，S4-CF-5 (a) 的口径——没有 DOWN 订阅点按进不了 View 树，§4.3 的语义会拦住未订阅的事件型）；启动，点 WebView 里的链接 / 上下滑动页面；抓 log | 链接点按有响应（页面跳转或 JS 桥行）或页面滚动可见；log 见 `dispatch touch action 0/2/1` 三种 action 都有（DOWN/MOVE/UP 全到 .t）；**若只测默认轮换形态**（只订阅 DOWN），MOVE/UP 不透传是语义内（§4.3），不算 (b) 没过——但须在测试说明里写明该口径，不得降级判定 |
| V-B2 | (b) .t 事件仍到 | keytouch-demo 换 `--carrier native` 重打（(b) 形态）；点按、按键；抓 log | log 见 `触摸按下` / `按键按下` 行（V16 口径）；`input pump` 行仍出现（每次点按一行）。**注意（D-INT-113 同轮订正，用户 2026-12-08 23:43 批）**：keytouch 包无 `classes.dex`、清单直接用 `android.app.NativeActivity`，(b) 的 dispatch 覆写（DEX 模板层）不适用，输入仍走 native 泵，`input pump` 行是正确预期、`dispatch` 行不会出现，不得以“无 dispatch 行”判本项没过；dispatch 走 Java 分发的验证由 V-B1（webview-demo 有 DEX）与 V-B4 承担 |
| V-B3 | (b) BACK 退出 | 同 V-B2 的包；按 BACK（音量键旁的返回键或手势返回）；重进一次 | 应用退出（`td_on_key_event` 内一次 finish）；重进后创建完毕重跑、无 ANR（V19 口径） |
| V-B4 | (b) 无 ANR（探针 ANR 的反向对照） | 同 V-B1/V-B2 的包；连续点按 10 次以上、每次间隔 < 1 秒；抓 log | 全程无 `Input dispatching timed out`、无 ANR 弹窗；点按每次都有 `dispatch touch` 行（输入有人消费，不再晾队列） |

### §6.3 回归口径

- 本轮合入前，V-C1–V-C6（安卓窗口）、V-E1–V-E7、V-G1–V-G4、V-N1–V-N3、V-T1–V-T3
  在新运行时上重跑一轮（bridge-demo / coro-demo / taskgroup-demo / notify-demo /
  ttsstop-demo 现有包重打，D-75 合入时的同款回归做法）。(a)/(b) 只动原生载体 DEX，
  安卓窗口载体行为应零变化——回归是证这句的。
- 全量套件须在合入前干净通过（基线以合入时 main 为准，新增断言数以实施时实测为准）。

---

## §7 运行时与 DEX 改动面

| 子系统 | (a) | (b)（在 (a) 之上） |
|---|---|---|
| DEX 模板 | 原生 onCreate 包装（super + takeSurface(null) + 用户体）；改名扩展（synth_classes.cpp，仅 onCreate）；新方法引用 1 个（takeSurface） | + takeInputQueue(null) 调用（新方法引用 1 个）；dispatchTouchEvent/dispatchKeyEvent 覆写（复用 build_dispatch_method）；native 声明 2 个 |
| 运行时 | **零改动**（`td_on_native_window_created` 不跑是后果，不是改动；`g_td_native_window` 恒 NULL 但无生产读出点） | **零改动**（分发入口与注册表已存在，见 §4.2） |
| sema / IR / 语言 | 零改动（用户 onCreate 改名是 DEX 后端行为，不涉语言；`$code` 内的 onCreate 覆写走同一改名路径） | 零改动 |
| 诊断码 | 零新增（见 §8） | 零新增 |
| 清单/资源 | 零改动（载体类名、父类、lib_name 均不变） | 零改动 |
| 演示 | webview-demo / keytouch-demo / coro-demo 换 `--carrier native` 重打，源码不动（V-B1 的 MOVE/UP 订阅小改除外，见 S4-CF-5） | 同左 |
| 测试说明 | 加 V-A1–V-A4 一节与包表 | 加 V-B1–V-B4 一节与包表 |

---

## §8 诊断码

- **不新增**（S4-CF-N7 的一部分）。(a)/(b) 的误用形态（改名漏剥 super、dispatch 未注册、
  takeSurface 引用缺失）都是编译期后端错误，已有 TD-D / TD-F 覆盖；运行时无新失败模式
  （窗口不到、队列不到都是设计内的状态，不是错误）。
- 空位：TD-F-523+ / TD-I-106+ 预留给后批（BATCH1 设计 §7 的同款预留；本次已核 TD-F-522 已占、
  TD-I-105 为最高）。

---

## §9 工作分解（CF-1–CF-7）

| # | 工作 | 验收 |
|---|---|---|
| CF-1 | (a) DEX：原生 onCreate 包装（§3.1–§3.2）+ 改名扩展仅 onCreate（§3.3）+ 新方法引用进表 + verify_carrier_platform 放行 | 单测：包装体指令序列（super → getWindow → takeSurface(null) → 用户体 → return）逐项对照；改名后 onCreate$td 不含 invoke-super；负面对照：旧 DEX 跑新检查失败、新 DEX 通过；code-a-demo 重打后 DEX 核对 |
| CF-2 | SurfaceView 出路 | **不做**（S4-CF-2 推荐；§3.6）。若用户改选同轮做，另立 CF-2a（holder 回调模板类 + ANativeWindow_fromSurface + 生命周期单测） |
| CF-3 | (a) 真机验证：V-A1–V-A4（§6.1）+ 测试说明 V-A 一节与包表 | 真机 log + 截图 + gfxinfo 为判据；V-A3 反向判据（无 `native window:` 行）须写进测试说明 |
| CF-4 | (b) DEX：takeInputQueue(null) + dispatch ×2 + native 声明 ×2（§4.1） | 单测：dispatch 体与 Activity 载体逐字节同构（只换 super 目标）；takeInputQueue 引用进表；负面对照：缺 dispatch 时新检查失败 |
| CF-5 | (b) 真机验证：V-B1–V-B4（§6.2）+ 测试说明 V-B 一节与包表 | 真机 log + 屏幕操作为判据；V-B1 须按 §4.3 口径写（MOVE/UP 订阅方式见 S4-CF-5） |
| CF-6 | 回归：V-C1–V-C6、V-E1–V-E7、V-G1–V-G4、V-N1–V-N3、V-T1–V-T3 重跑（§6.3） | 现有包重打，真机 log 为判据；安卓窗口载体行为零变化 |
| CF-7 | 合入与推送（等用户点头） | 合入后全量干净；推送先分支后 main（2026-12-07 的推送顺序教训）；合入不改演示包代码时不重打三重验证 |

**实施顺序**：CF-1 → CF-3 → CF-4 → CF-5 → CF-6 → CF-7；每项单独提交（协程 C0–C15 的惯例）。
CF-1 与 CF-4 共享 onCreate 包装体，须在同一轮回归里验；CF-3 通过后方可开 CF-4（定位分界）。
若 S4-CF-1 选 (b) 一轮做完，则 CF-1 与 CF-4 合并提交、CF-3 与 CF-5 同轮跑（判定仍分开）。

---

## §10 风险与未定事项

1. **原生窗口不到是推断，不是实测**（§3.5）：PhoneWindow 只存回调是源码实核，javadoc 是原文，
   但“surfaceCreated 不再投递”是推断——V-A3 的反向判据（log 无 `native window:` 行）是唯一的
   真机确认。若 V-A3 判据反了（log 出现该行），即窗口仍到——停下复核，不得把 V-A1 的“过”
   当成窗口也到的证据；彼时 (a) 的代价评估要重写（首帧黑绘与 setBuffersGeometry 可能仍在跑）。
2. **改名漏剥 super 调用**（§3.3）：第二次 NativeActivity.onCreate 会重注册 `takeSurface(this)`，
   抵消修复。CF-1 验收含 code-a-demo 的 DEX 核对（onCreate$td 不含 invoke-super）与负面对照。
3. **改名扩错范围**（§3.3）：onStart/onDestroy 在原生模式下改名即丢用户体。CF-1 验收含
   “原生模式下 onStart/onDestroy 用户体仍实码覆写”的对照检查。
4. **(b) 的 dispatch 语义继承**（§4.3）：MOVE/UP 不透传是语义内，不是 bug；V-B1 须按此口径写。
   若用户在真机上以“WebView 滚不动”报 (b) 没过，先对口径——滚动须演示同时订阅 DOWN + MOVE + UP。
5. **启动窗口消除改由 View 首帧**（§3.5）：D-INT-69 的接管窗口逻辑在 (a) 路径失效；V-A1 验收含
   “无启动窗口久留”。若出现启动窗口久留，须另议（不是回退 (a) 的理由，先定位）。
6. **D-75 Handler 不进本轮**（§4.2）：原生载体 UI 恢复仍机会排空（V-C1-native 已证可行）。
   若 (b) 验证中出现“取消传播须等下一按”的抱怨，那是已知行为，不是 (b) 的缺陷。
7. **(a) 后 `td_draw_first_frame` 成死代码**：只在 (a) 路径上死（安卓窗口载体不用它，
   原生载体 (a) 后不跑）。是否删除由实施时定（删是清理，不删是保留回退——回退靠构建开关，
   不是靠死代码，故推荐删，但须用户点头；见 S4-CF-6 的子项）。

---

## §11 不做清单（明确排除）

| 排除项 | 原因 / 去向 |
|---|---|
| 换 Activity / GameActivity 载体、走 EGL 画原生帧 | 已否决路线（D-INT-79 排除链；用户 2026-12-08 明确定不要再提换载体当答案） |
| setFormat 本轮调 | 分开试（§5；S4-CF-3 待拍板） |
| SurfaceView 本轮做 | 无现有演示用它（§3.5 的举证）；将来有原生绘制需求时另立项（S4-CF-2 待拍板） |
| Handler 进原生载体 | D-75 的 Handler 属安卓窗口载体；原生载体机会排空已证可行（§4.2、§4.4）；follow-up |
| dispatch 契约变更（未订阅也透传） | 跨载体行为变更，影响 bridge-demo V-E3 与 D-INT-107 坐标绕法；另立项（S4-CF-4 待拍板） |
| debug 标识进原生载体 | D-INT-95/97/99 只在安卓窗口载体；(a) 不改现状；follow-up |
| 第二批小修补（销毁接线错位、`$code` 任务字段 DEX 描述符缺口） | 另立项，本轮不含（用户 2026-12-08 08:17 定） |
| `@指代类` 普通调用直调 | 基本库完善那批一起做（用户 2026-12-08 08:14 定），本轮不含 |
| 桥第二批 4 个事件 | 桥第二批另立项，本轮不含 |

---

## 附录：现状核查出处（设计稿引用的原文位置）

- 根因与排除链：`stage3/D-INT-79-ACTIVITY-CARRIER-PLAN.md` §2（排除链 8 项；探针④两回调都触发）；
  `~/workspace/native-activity-0-frame-prompt.md` §二–§六（现象、架构、排除链、三对照实验、探针④）。
- 探针：`~/workspace/takesurface-probe/StockViewActivity.java`（单变量子类；时序注释原话）；
  `~/workspace/takesurface-probe/TEST-INSTRUCTIONS.md`（判据：截图 + gfxinfo 帧数 > 0、Contexts ≥ 1；备注：探针不测输入）；
  `~/workspace/dint76/stock-view/main.c:168–179`（stock 样例处理 ANativeWindow：getFormat/setBuffersGeometry/打 log——
  探针本可凭 log 行判窗口到否，但用户回传的 ANR 片段里无窗口行，故窗口到否未证，列为 V-A3 判据）。
- AOSP：`PhoneWindow.java`（`mTakeSurfaceCallback` 全文件只两处：L379 声明、L1027 赋值；
  `takeSurface` 只做赋值，无空检查）；`Window.takeSurface` javadoc（“will no longer draw into
  the surface, though it will otherwise continue to operate (such as for receiving input events)”）。
- DEX 载体：`src/backend-dex/carrier_templates.cpp:81–82`（两父类常量）；`:2817–2821`（父类选择）；`:2881–2889`（onCreate 占位只在 `is_activity` 分支）；`:3147–3152`（fill 循环 onCreate 分支，注释原话“原生模式的同名方法是用户覆写实码”）；`:2004–2062`（`build_activity_on_create` 体 + fixup 模式）；`:2183–2200`（`build_dispatch_method`，if-eqz +6；D-INT-115 前为 if-nez +6，见 §4.3 订正）；`:1985–2000`（D-INT-80/82 注释：改名 + 剥 super + 包装体是 super 唯一调用处）；`:3201`（排表须在填体之后）。
- 改名：`src/backend-dex/synth_classes.cpp:323–336`（改名条件 `carrier_kind == kActivity` 且
  onCreate/onStart/onDestroy；剥离只删 `symbol == <名>` 的 void CallSuper）；`:354–360`（改名命名）。
- 运行时输入泵：`src/runtime/td_runtime.c:2295`（`td_input_init`）；`:2501`（`td_on_input_queue_created`，looper 挂接 + `td_task_ui_attach_looper`）；`:2530`（`td_on_input`）；`:1919`（`td_on_native_window_created`，setBuffersGeometry + 首帧）；`:1917`（`td_native_window()`，唯一读出点在单测里）。
- Java 分发：`src/runtime/td_runtime.c:3447`（`td_on_touch_event`）；`:3490`（`td_on_key_event`，BACK 一次 finish）；`:2128`（`kActivityNatives` 表）；`:2141–2144`（两 native 已在表内）；`:2067–2075`（“声明才注册”契约：GetStaticMethodID 探针，miss 即 info 跳过）。
- D-75：`stage4/STAGE4-D75-DESIGN.md` §4.1（候选 A `ALooper_prepare` + eventfd 否决：光准备 looper
  没人 pump）；§6.5（Handler 唤醒契约；原生窗口无 Handler、eventfd 老路保留）。
- D-INT-107：分发语义纠正（native 返回 0 才跳过 super，非零时调 super；UP 无处理块 → WebView
  收不到 UP，JS 桥按钮不可用，广播按钮改走坐标分发）；`stage4/STAGE4-EVENT-BRIDGE-DESIGN.md` 相关节。
- 演示现状：`examples/greeting/src/main.t`（无绘图、无 setContentView）；`stage3/keytouch-demo/src/main.t`
  （问候 + 两事件）；`examples/code-a-demo/src/main.t:91–98`（载体 onCreate @code 覆写：
  super.onCreate + setTitle）；`stage3/W12-TEST-INSTRUCTIONS.md`（V8/V9、V16、V-C1-native 口径；
  第 351 行起第一批一节为测试说明版式范本）。
