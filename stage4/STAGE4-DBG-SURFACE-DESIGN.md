# 统一 SurfaceView debug 标识设计补充稿

> **状态**：设计补充稿，待用户拍板。**只写设计，未动实现代码。**
> 分支 `stage4-carrier-fix`（尖 `91d0bb0`，未合入未推送）；基底 main `0693d69`。
> 主设计稿 `stage4/STAGE4-CARRIER-DESIGN.md`（(a)/(b) 载体修法）；
> 本稿是其补充，**只写缎带部分**，不改 (a)/(b) 的设计口径、不改 S4-CF-N1–N7、
> 不改 S4-CF-1–S4-CF-6 的已定项。
> 版本号仍是 `0.0.1-dev`。

---

## §0 背景与范围

### §0.1 用户决定（已定，不再议）

- 用户 2026-12-08 19:06 定：CF-4 (b) 与原生缎带**一起做**。
- 用户 2026-12-08 19:06 定：缎带**走原生渲染**，跟 AsterUI/HuxerUI 一样。
- 用户 2026-12-08 19:20 定：路线为 **SurfaceView、统一实现**——两边（安卓原生窗口载体
  与安卓窗口载体）共用一份实现；activity 侧现有的 Dialog 窗缎带由 SurfaceView 取代、**须重验**。
- 用户 2026-12-08 19:17 问、主代理已答：单独 surface 的话两边通用（机制通用；
  差异见 §0.3 与 §8）。

### §0.2 为什么不能直接画进窗口 surface（已证实，不是假设）

- (a) 之后画画的是 **View 树**：`takeSurface(null)` 把窗口 surface 还给 ViewRootImpl，
  ViewRootImpl（Skia/Vulkan）往窗口的 BufferQueue 交帧（V-A1 真机：179 帧、Contexts 2）。
- runtime 若直接往同一 `ANativeWindow` 画，就是**第二生产者抢一个 BufferQueue**——
  D-INT-73 黑帧同款教训（后提交的 buffer 盖先提交的）：缎带会被 View 的下一帧盖掉/闪烁，
  还抢 View 的 buffer。D-INT-73 的实验结论是：运行时只在创建时绘一帧首帧是安全的，
  持续绘（每帧/每秒）与 View 抢队列必冲突。
- AsterUI/HuxerUI 没这个问题，是因为它们的界面**全是框架自己一笔一笔画的**
  （`~/workspace/projects/AsterUI/tests/debug_overlay_test.ast`：缎带红是画进帧里的，
  单一生产者）；TieDirect 原生载体 (a) 后没有自己的绘制循环可以挂缎带——
  View 树是唯一的生产者。
- 结论：缎带须走**独立 surface**（本稿的 SurfaceView 路线）。独立 surface 有自己的
  BufferQueue，由 SurfaceFlinger 与窗口内容合成，不抢 View 的队列。

### §0.3 为什么 SurfaceView 两边通用（机制）

- 两边都有 **View 树**：activity 载体一直有；原生载体 (a) 之后也有（V-A1 已证 View 画出来）。
- SurfaceView 在哪边都是同一个机制：View 树里的一个 View，自带一个独立 Surface
  （独立 BufferQueue）；`setZOrderOnTop(true)` 后它的 surface 由 SurfaceFlinger
  叠在窗口内容上面；`setFormat(PixelFormat.TRANSLUCENT)` 后 surface 按逐像素 alpha 合成，
  透明处露出底下的窗口内容。
- runtime 用同一份 native 代码往两个 surface 里画（`ANativeWindow_lock` /
  `unlockAndPost`，与 `td_draw_first_frame` 同款调用形态）；DEX 侧两边共用同一个
  setup 方法、同一套回调方法、同一个 FPS 采样器。
- 差异只有两处（写死，见 §8、§9）：① 点按展开在原生侧须 (b) 后才通（(a) 下触摸还在
  native 泵里、到不了 View）；② activity 侧已有 Dialog 缎带，换 SurfaceView 是替换
  一个已验证的东西，须重验（§12 的 V-DBG-10）。

### §0.4 现状：Dialog 缎带只在 activity 侧（读回代码的原文）

- `src/backend-dex/carrier_templates.cpp` 的 D-INT-95/97/99 实现：
  `build_debug_badge_method`（`:1298`，`addDebugBadge`，private，registers_size=16）、
  `build_debug_on_click`（`:1744`，`onClick`）、`build_debug_do_frame`（`:1830`，
  `doFrame`，Choreographer.FrameCallback）、`build_debug_dismiss_dialogs`（`:1788`，
  `dismissDebugDialogs`，private）。
- 类合成（`:3008–3088`）：debug 方法/字段/接口只在 `is_activity` 分支、`if (debug_build)`
  内加；注释原话：“原生窗口载体不加——其 ViewRootImpl 不产帧，View 形态的标识出不来”。
  字段 17 个（15 个 D-INT-97 字段 + 2 个 Dialog 字段 `__td_dbg_ribbon_dlg` /
  `__td_dbg_panel_dlg`）；接口 2 个（`View$OnClickListener`、
  `Choreographer$FrameCallback`）。
- onCreate 包装（`build_activity_on_create`，`:2004`，`debug_build` 参数默认 true）：
  用户体之后调 `addDebugBadge`（invoke-direct，D-INT-96）；onDestroy 包装
  （`build_activity_on_destroy`，`:2180`）：debug 构建时先调 `dismissDebugDialogs`、
  再调 super（防 `WindowLeaked`）。
- `verify_carrier_platform`（`:2629–2634`）：`addDebugBadge` / `dismissDebugDialogs`
  按名豁免（合成 private 方法，不是平台覆写）；`onClick` / `doFrame` 按接口查到，不须豁免。
- fill 循环（`:3219` 的父类条件、`:3233` 的 `addDebugBadge` 分支）：`addDebugBadge` / `onClick` / `doFrame` /
  `dismissDebugDialogs` 的填体分支都带 `cls.super_name == kActivityCarrierSuper` 条件；
  原生分支只调 `build_native_on_create`（无 `debug_build` 参数、不调缎带）。
- 原生载体今天无标识（D-INT-95 的有意排除；其前提“ViewRootImpl 不产帧”已被 (a) 的
  179 帧证伪，但排除的代码仍在）。
- debug 构建门控：默认 debug 构建；`--release` 即正式版（`src/cli/driver.cpp:474`、
  `:588`：`set_debug_build(!bo.release)`）；正式版 DEX 不含 `"debug"` / `"DEBUG"` 字符串。

### §0.5 本稿做五件事（都是设计，不含实现）

| # | 事项 | 形态 | 判定 |
|---|---|---|---|
| 1 | SurfaceView 放置与 Z-order | DEX：setup 方法建两个 SurfaceView（缎带 86×86dp、面板 288×208dp），加进 decor view；`setZOrderOnTop(true)` + `TRANSLUCENT` | §3 |
| 2 | SurfaceHolder.Callback → native 接线 | DEX：载体类实现 `SurfaceHolder.Callback`；新 native 方法 7 个（`kActivityNatives` 表，“声明才注册”契约） | §4、§11 |
| 3 | Native 侧绘制与字体 | 运行时：badge 状态 + 绘制函数 + 内嵌最小 ASCII 位图字体；FPS 采样复用 DEX `doFrame`，只换推送口 | §6、§7 |
| 4 | Dialog 缎带处置 | Activity 侧删除 Dialog 构建 + `dismissDebugDialogs` + 2 个 Dialog 字段；`onClick` / `doFrame` 换口保留；`addDebugBadge` 改名 | §10 |
| 5 | 决策清单 | 新定 S4-DBG-N1–N3（已定）+ 待拍板 S4-DBG-1–S4-DBG-11 | `stage4/DBG-SURFACE-DECISIONS.md` |

---

## §1 目标

用户读完本稿、批了决策清单后，`--carrier native` 与 `--carrier activity`
（默认 debug 构建）构建的演示：

- **视觉口径与 Dialog 缎带一致**（§1.1）：缎带 104×16 dp、色 RGB (155,38,52)、
  +45° 顺时针、白字 DEBUG 11sp、中心 (W-30dp, 30dp)；面板 288×208 dp、右下 16dp 边距、
  暗底 #11161F、头（绿点 + `TieDirect Performance` + LIVE）+ 2×2 指标卡
  （FPS/FRAME/BLIT/CMDS）+ 脚注 `Blit --% / <W> x <H>`；点缎带展开/收起、
  缎带与面板之外的点按穿透到底层（AsterUI `debug_overlay_test.ast` 的 A–H 口径，
  见 §1.2）。
- **一份实现，两边共用**：一个 DEX setup 方法、同一套回调方法、同一个 FPS 采样器、
  同一份 native 绘制代码；载体差异只剩两处接线点（onCreate 包装体的 setup 调用、
  类合成的 debug 块），且两处都是同一份代码、两个调用方（§10）。
- **零影响 (a)/(b)**：V-A1–V-A4、V-B1–V-B4 在同一批包上仍过（§12 的 V-DBG-9）；
  activity 载体除缎带实现本身外行为零变化（§12 的 V-DBG-10）。
- **正式版无标识**：`--release` 构建的 DEX 不含 `"debug"` / `"DEBUG"` 字符串、
  不含缎带方法与字段、屏幕无缎带（§12 的 V-DBG-8）。

### §1.1 视觉口径（与 Dialog 缎带逐项对齐，不改数值）

| 元素 | 口径（来源：`carrier_templates.cpp` D-INT-99 注释 + `debug_overlay_test.ast`） |
|---|---|
| 缎带 | 104×16 dp，色 `0xFF9B2634`（RGB 155,38,52），+45° 顺时针，白字 `DEBUG` 11sp，中心 (W-30dp, 30dp)；容器 86×86 dp（旋转后外接正方形 (104+16)/√2 ≈ 84.9dp，取 86 留 1dp 余量），缎带在容器内按 TOP\|RIGHT + translation (22dp, 22dp) 放，超出部分由屏幕顶端与右端裁掉 |
| 面板 | 288×208 dp，右下 16dp 边距，暗底 `0xF711161F`（#11161F），内边距 12dp |
| 面板头 | 绿点 8×8 dp（`0xFF43D17D`）+ 标题 `TieDirect Performance` 14sp 白 + `LIVE` 9sp 绿（标题 weight 1，把 LIVE 推到右端） |
| 卡片 | 2×2：FPS（绿 `0xFF43D17D`，初值 `Idle`，说明 `Painted frames/s`）、FRAME（蓝 `0xFF5C9EFF`，初值 `--`，说明 `No painted frames`）、BLIT（橙 `0xFFFFB74D`，`--`，`blit frames`）、CMDS（紫 `0xFFBA84FF`，`--`，`draw commands`）；卡值 18sp 白、卡说明 10sp 次色 `0xFFA4AEBE`；行间距 8dp、列间距 8dp |
| 脚注 | `Blit --% / <W> x <H>`，10sp 次色（`<W> x <H>` 为窗口像素尺寸） |
| 几何基准 | 窗口尺寸，不含内容区 inset：缎带中心 cy=30（不是 30 + safe_top），面板 y = H-16-208（AsterUI 测试 F 项：safe_top 为 24dp 时仍按窗口尺寸算） |
| 密度 | dp 值 × DisplayMetrics.density（160dpi 基准，不写死像素） |

### §1.2 行为口径（AsterUI `debug_overlay_test.ast` 的 A–H，逐项照搬）

- A：默认关（`aui_debug_overlay_on() == 0` 时帧里无缎带红）——对应 TieDirect：正式版
  不生成（§12 的 V-DBG-8）；debug 构建默认开（`debug_build` 默认 true）。
- B：开关开后缎带几何与缎带红 > 100 px——对应 TieDirect：V-DBG-1/V-DBG-2 的截图判据
  （缎带红像素数阈值见 §12）。
- B2：缎带方向（红斜率与白字斜率均为正、下行 `\`）——对应 TieDirect：主机黄金测试
  须含方向断言（§12 的 DBG-3 验收；v2.8 的教训：只凭哈希抓不住画反的方向）。
- C/D：点缎带展开/收起面板——对应 TieDirect：V-DBG-3。
- E：缎带/面板之外的点按穿透到底层——对应 TieDirect：V-DBG-3 的穿透项（点空白处
  不改 overlay 状态、底层按钮仍能点到）。
- F：忽略 SafeArea——见 §1.1 几何基准。
- G/H：旋转原语像素哈希与开关——对应 TieDirect：主机黄金测试钉住缎带帧与面板帧
  （§12 的 DBG-3 验收）。

---

## §2 新定事项（S4-DBG-N1–N3 已定；S4-DBG-1–S4-DBG-11 待批）

| # | 事项 | 决定（一句话） |
|---|---|---|
| S4-DBG-N1 | 路线 | SurfaceView、统一实现（用户 2026-12-08 19:20 定） |
| S4-DBG-N2 | 渲染形态 | 原生渲染（用户 2026-12-08 19:06 定；跟 AsterUI/HuxerUI 一样：缎带由 native 代码画进独立 surface 的帧里） |
| S4-DBG-N3 | 排期 | CF-4 (b) 与缎带一起做（用户 2026-12-08 19:06 定；实施顺序见 §9） |
| S4-DBG-1 | SurfaceView 数量与尺寸 | 两块小的（缎带 86×86dp + 面板 288×208dp），不要一块全屏的（§3；决策清单待批） |
| S4-DBG-2 | Z-order 与格式 | `setZOrderOnTop(true)` + `PixelFormat.TRANSLUCENT`（§3；待批） |
| S4-DBG-3 | 回调接线形态 | 载体类直接实现 `SurfaceHolder.Callback`（§4；待批） |
| S4-DBG-4 | Native 方法 | 新增 7 个 native 方法（§4、§11；待批） |
| S4-DBG-5 | 文字渲染 | 内嵌最小 ASCII 位图字体（§6；待批） |
| S4-DBG-6 | FPS 采样 | 复用 DEX `doFrame`，1 秒窗口结束时推送一次 native（§7；待批） |
| S4-DBG-7 | 展开状态归属 | Native badge 状态是唯一事实来源（§5、§8；待批） |
| S4-DBG-8 | Dialog 处置与改名 | 删除 Dialog 构建 + `dismissDebugDialogs` + 2 个 Dialog 字段；`addDebugBadge` 改名 `setupDebugSurface`（§10；待批） |
| S4-DBG-9 | onDestroy 处理 | onDestroy 包装体不再有 debug 调用（§5、§10；待批） |
| S4-DBG-10 | 实施顺序 | CF-4 先、缎带后、同一轮真机验 V-B + V-DBG（§9；待批） |
| S4-DBG-11 | Activity 侧重验 | Activity 缎带替换后按 V-DBG-1–V-DBG-5 重验（§12；待批） |

**计数核对**：已定 3 条（S4-DBG-N1–N3）+ 待批 11 条（S4-DBG-1–S4-DBG-11）。

---

## §3 SurfaceView 放置与 Z-order

### §3.1 两块小的，不要一块全屏（S4-DBG-1）

- **缎带 SurfaceView**：86×86 dp，始终可见（debug 构建）；内容是旋转后的缎带
  （104×16 dp、+45°、白字 DEBUG）；其余像素透明。
- **面板 SurfaceView**：288×208 dp，初始 `GONE`（无 surface、无 buffer、不占合成）；
  展开时 `VISIBLE`（surfaceCreated 后 native 画面板），收起时 `GONE`。
- 不要一块全屏 SurfaceView：全屏透明 surface 即使只画缎带也要占一整块
  1216×2688 的 buffer（约 13 MB RGBA_8888）并每帧参与合成；两块小的 buffer
  合计不足 0.3 MB（86×86 + 288×208，按密度换算后仍是小量级），且面板收起时
  只有缎带一块 surface 在合成。
- 两块 surface 各有独立 BufferQueue，互不干扰；缎带 surface 静态（只在创建/
  尺寸变化时重画），面板 surface 只在展开且 FPS 推送到时重画（§7）。

### §3.2 放置：加进 decor view，用户体之后

- setup 方法（`setupDebugSurface`，取代 `addDebugBadge`，见 §10）在 onCreate 包装体
  的**用户体之后**调（与 Dialog 版的调用点一致：标识挂在用户内容之上）。
- 两 SurfaceView 加进 `getWindow().getDecorView()`（不是 content view——content view
  是用户体的地盘，演示可能换掉它；decor view 是窗口自身的根，缎带不随用户内容换页而丢）。
- 缎带：gravity TOP\|RIGHT + translation (22dp, 22dp)，中心落在 (W-30dp, 30dp)，
  与 Dialog 版同值；超出屏幕顶端与右端的部分由屏幕裁掉（与 AsterUI 被屏幕边缘裁掉的
  形态一致，也与 Dialog 版一致）。
- 面板：gravity BOTTOM\|RIGHT，x/y 各 16dp（右下边距），与 Dialog 版同值。
- 尺寸与位移的 dp→px 换算在 DEX 侧做（复用 Dialog 版的 `dp_px`  helper 与
  `__td_dbg_density` 字段）；native 侧只按像素画（§6 的密度只用于字号换算，见 §6.3）。

### §3.3 Z-order 与格式（S4-DBG-2）

- `setZOrderOnTop(true)`：surface 在窗口内容之上——缎带盖在标题栏区域之上
  （标题栏是 activity 窗口自身的装饰，见 D-INT-99 注释；Dialog 版盖在它上面，
  SurfaceView 版须同款位置：缎带在状态栏下方、标题栏之上）。
- `setFormat(PixelFormat.TRANSLUCENT)`（-3，RGBA_8888 带逐像素 alpha）：
  缎带容器四角与面板以外的像素须透明（alpha 0），否则一块不透明的黑/白矩形会
  盖住底下的 WebView。
- native 侧每次拿到 surface 后调 `ANativeWindow_setBuffersGeometry(win, 0, 0, 1)`
  （RGBA_8888 = 1，与 `td_on_native_window_created` 的 D-INT-78 形态同款），
  再画；首画前先把整块 buffer 填透明（`0x00000000`）——`ANativeWindow_lock`
  给的 buffer 可能含旧内容，不填会漏出上一帧的残影（D-INT-73 的反向教训：
  独立 surface 不抢窗口队列，但**自己的**旧 buffer 内容仍须清掉）。
- 备选 `setZOrderMediaOverlay(true)`：不推荐（见决策清单 S4-DBG-2）——缎带必须在
  窗口内容之上且位置确定，media overlay 的层级语义是“在窗口之上、但在其它窗口
  之下”的媒体层，相对窗口的确定性不如 onTop；若 onTop 在真机上出现层级异常
  （如被状态栏或输入法盖住），再以 media overlay 为回退验证项，不在本稿展开。

---

## §4 SurfaceHolder.Callback 到 native 的接线（S4-DBG-3、S4-DBG-4）

### §4.1 载体类直接实现 `SurfaceHolder.Callback`

- 载体类（`TieDirectActivity`，两载体同款）加接口
  `android/view/SurfaceHolder$Callback`（与 `View$OnClickListener` /
  `Choreographer$FrameCallback` 同款：接口方法由 `verify_carrier_platform`
  按接口查到，不须豁免）。
- 新增 3 个 public 方法（描述符按 Android 框架原文）：
  - `surfaceCreated(Landroid/view/SurfaceHolder;)V`
  - `surfaceChanged(Landroid/view/SurfaceHolder;III)V`（holder、format、width、height）
  - `surfaceDestroyed(Landroid/view/SurfaceHolder;)V`
- 两个 SurfaceView 在 setup 时各调 `getHolder().addCallback(this)`（载体自身即回调）。
- 回调内须区分是哪个 SurfaceView 的 holder：setup 时把两个 holder 存进新字段
  `__td_dbg_ribbon_holder` / `__td_dbg_panel_holder`（`Landroid/view/SurfaceHolder;`），
  回调里以引用相等（if-eq）分支，kind 0 = 缎带、1 = 面板；未知 holder 直接 return
  （绝不抛、不画）。
- 不另立合成回调类（见决策清单 S4-DBG-3）：TTS 监听器 / WebViewClient 的嵌套类形态
  是“回调要访问其它对象”时才用的；这里回调只做转发（取 Surface → 调 native），
  载体自身实现最少新类、最少新方法，且与 `onClick` / `doFrame` 的形态一致。

### §4.2 新增 7 个 native 方法（`kActivityNatives` 表）

新 native 方法全部走既有“声明才注册”契约（`td_runtime.c` 的
`td_register_carrier_natives()`：每项先 `GetStaticMethodID` 探针，miss 即 info 级跳过；
DEX 一声明即注册，见主设计稿 §4.2）：

| # | 方法（DEX 声明，static native） | 语义 |
|---|---|---|
| 1 | `nativeOnDebugSetup(J, F, I, I)V` | (handle, density, windowWidthPx, windowHeightPx)：存进 native badge 状态（§5）；setup 时调一次 |
| 2 | `nativeOnDebugSurfaceCreated(J, I, Landroid/view/Surface;)V` | (handle, kind, surface)：`ANativeWindow_fromSurface` 取窗口、存指针、设 RGBA_8888、清透明、画当前内容（§5） |
| 3 | `nativeOnDebugSurfaceChanged(J, I, I, I)V` | (handle, kind, width, height)：尺寸变化时重设几何 + 重画 |
| 4 | `nativeOnDebugSurfaceDestroyed(J, I)V` | (handle, kind)：`ANativeWindow_release` + 指针置 NULL（幂等） |
| 5 | `nativeOnDebugFrame(J, I, I)V` | (handle, fps, frameMaxMs)：1 秒窗口结束时推送（§7）；展开且面板 surface 存在时重画面板 |
| 6 | `nativeOnDebugToggle(J)Z` | (handle)：翻转展开标志，返回新值（1 = 展开、0 = 收起）；`onClick` 据返回值设面板显隐 |
| 7 | `nativeOnDebugIsExpanded(J)Z` | (handle)：返回当前展开标志；setup 时据此设面板初始显隐（旋转后 activity 重建，状态不丢，见 §5） |

- kind 编号写死：0 = 缎带、1 = 面板；DEX 回调分支与 native 的 switch 共用这组常量。
- `ANativeWindow_fromSurface` 与 `ANativeWindow_release` 是运行时新引用的 NDK 符号，
  按既有弱符号形态声明（`__attribute__((weak))`，与 `ANativeWindow_lock` 等同款；
  host 构建无 libandroid 时为 NULL，badge 通路 fail-open：native 方法直接 return，
  不画、不崩——见 §11）。
- DEX 侧调用形态与 `nativeOnTouchEvent` 同款：iget-wide `mNativeHandle` →
  invoke-static native（`0x109` 的 static native 声明已在模板里有先例）。

---

## §5 Surface 生命周期与释放责任

### §5.1 状态归属（S4-DBG-7）

- Native badge 状态（`td_runtime.c` 新静态结构体，进程级）是**唯一事实来源**：
  density、窗口宽高 px、展开标志、最新 fps / frameMaxMs、两块 surface 的
  `ANativeWindow*` 指针（`g_td_dbg_ribbon_window` / `g_td_dbg_panel_window`）。
- DEX 侧不再存 `__td_dbg_expanded`（删除，见 §10）：`onClick` 调 `nativeOnDebugToggle`
  拿返回值设面板显隐；setup 调 `nativeOnDebugIsExpanded` 设初始显隐。
- 展开标志在进程内持久：旋转导致 activity 重建时，.so 不卸载、native 状态不丢，
  面板重建后仍是展开态——**与 Dialog 版不同**（Dialog 版的 `__td_dbg_expanded` 是
  DEX 实例字段，重建后归零、面板收起）。本稿定为有意行为：调试工具记住展开态是
  期望的；若用户要求与 Dialog 版一致（重建即收起），setup 时调一次复位（另行拍板，
  见 §13 未决点 R8）。

### §5.2 生命周期表

| 事件 | DEX | Native |
|---|---|---|
| onCreate（debug 构建） | setup 方法建两 SurfaceView、挂回调、挂 `onClick`、挂 `doFrame`、调 `nativeOnDebugSetup` | 存 density 与窗口尺寸 |
| surfaceCreated（kind） | 转发 surface 给 native | `ANativeWindow_fromSurface`（新引用，须 `ANativeWindow_release` 配对）、存指针、设 RGBA_8888、清透明、画当前内容（缎带：全画；面板：按当前展开标志与最新值画） |
| surfaceChanged（kind, w, h） | 转发尺寸 | 重设几何 + 重画（旋转/分屏导致 surface 尺寸变时） |
| surfaceDestroyed（kind） | 转发 kind | `ANativeWindow_release` + 指针置 NULL（幂等：重复调无操作） |
| 面板收起（`onClick`） | 面板 SurfaceView 置 `GONE`（surface 随之销毁 → surfaceDestroyed 兜底释放） | `nativeOnDebugToggle` 翻标志；面板 surface 释放由销毁回调负责，不在 toggle 里直接 release（避免与框架的销毁时序竞态） |
| activity 销毁 | onDestroy 包装体**无 debug 调用**（§10；S4-DBG-9） | `td_on_destroy`（既有，`td_runtime.c:5633`）作兜底：仍持有的指针一律 release + 置 NULL（幂等） |
| 进程被杀 | — | 无须清理（进程级资源随进程回收） |

### §5.3 防漏窗与防野指针

- SurfaceView 没有 `WindowLeaked`（那是 Dialog 窗的病）：surface 随 View 树销毁，
  框架保证 `surfaceDestroyed` 在窗口销毁前调到；`td_on_destroy` 是第二道防线。
- 野指针防护三件（实施验收逐件核对）：① 每次画之前判指针非 NULL；
  ② release 后立即置 NULL；③ `ANativeWindow_fromSurface` 返回 NULL 时
  （surface 已失效）直接 return、不存指针。
- 画的线程：surface 回调跑在 UI 线程（框架保证）；绘制是小量工作（§6.4），
  不另起线程、不持锁跨帧；`ANativeWindow_lock` 失败即跳过本帧（log 一行，不崩）。

---

## §6 Native 侧文字渲染（S4-DBG-5）

### §6.1 现状：运行时今天没有任何字体能力（已查，不假设）

- 全仓 grep `src/runtime/`：无 `font` / `glyph` / `draw_text` / 点阵 / `16x16`
  相关代码；无 FreeType、无 `AFont` 引用、无 JNI 文字绘制。
- AsterUI 的字体能力不在 TieDirect 仓内：AsterUI 的 16×16 点阵字库只覆盖
  `strings_zh.txt` 的 54 个汉字（集外画方框），系统字体光栅化列为 M4；
  其 TrueType 渲染器（`src/render/truetype.ast`）是 Aster 语言实现，不能直接搬进
  TieDirect 的 C 运行时。
- 结论：缎带与面板的文字须**新做**，且只须 ASCII——缎带 `DEBUG`、标题
  `TieDirect Performance`、`LIVE`、卡标签 `FPS` / `FRAME` / `BLIT` / `CMDS`、
  卡说明 `Painted frames/s` / `No painted frames` / `blit frames` /
  `draw commands`、FRAME 说明 `Max N ms`、脚注 `Blit --% / <W> x <H>`、
  数字 `0-9`——全部是 ASCII 字母、数字与 `space % / - . :`，无中文、无符号。

### §6.2 推荐：内嵌最小 ASCII 位图字体

- 运行时新文件 `src/runtime/td_dbg_font.h` / `td_dbg_font.c`（不塞进 `td_runtime.c`）：
  一张手绘最小 ASCII 位图字体表，基元 8×8 px，覆盖 A–Z、a–z、0–9、空格与
  `% / - . :`（共约 70 个字形，每字形 8 字节，表约 560 字节）。
- 字形须**手绘**（用户立规矩：字体自研、不带许可——不抄、不引第三方字库表；
  公共域位图表同样不用，以“自研”为准绳，实施时逐字形画、主机黄金测试钉住）。
- 绘制原语（新函数，`td_runtime.c` 的 badge 节）：`td_dbg_fill_rect`（实心矩形）、
  `td_dbg_draw_text_rotated`（旋转文本）、`td_dbg_draw_text`（水平文本）。
  旋转用整数数学（Q16.16，cos45° = sin45° = 46341，与 AsterUI `slope_of` 的
  逆映射同款常数）：缎带 rect 与 DEBUG 文字共用同一个旋转变换（先算 rect 四角、
  再把文字像素逐点旋进 rect），方向断言与 AsterUI 的 B2 同款（红斜率与白字斜率
  均为正、下行 `\`；画反成 `/` 即错）。
- 备选（不推荐，见决策清单 S4-DBG-5）：JNI + `android.graphics.Canvas` /
  `Paint`（系统字体、字号精确，但是混合层：每处文字更新都要走 JNI + Bitmap 管理，
  且“原生渲染”的口径就破了）；stb_truetype + 系统字体文件（最 faithful、
  但要引第三方单头文件、要定位字体文件（AFont API 29+ 或硬编码路径），工作量最大）。

### §6.3 字号换算（近似，不追求与 Dialog 版逐像素相等）

- Dialog 版字号：DEBUG 11sp、标题 14sp、LIVE 9sp、卡值 18sp、卡说明 10sp、脚注 10sp。
- 位图字体按整数倍缩放：1x 用于 ≤11sp、2x 用于 14–18sp（160dpi 下 11sp ≈ 11px、
  18sp ≈ 18px，取最近整数倍；密度由 `nativeOnDebugSetup` 传入，px = sp × density 后
  再取最近整数倍）。
- 验收口径是**截图 + 像素数阈值**（缎带红 > 100 px、面板暗像素 > 20000 px、
  文字清晰可读），不是与 Dialog 版逐像素相等（§12 的 DBG-3 验收与 AsterUI 的
  B/B2/C 口径一致）；主机黄金测试钉住缎带帧与面板帧的哈希（§12 的 DBG-3 验收）。

### §6.4 绘制量与性能

- 缎带 surface 86×86dp（按密度约 258×258 px @3.0x）：一次全画，静态，之后只在
  surface 重建时重画。
- 面板 surface 288×208dp（约 864×624 px @3.0x）：展开时每秒一画（§7 的推送节律）；
  单次绘制约 0.5 M 像素填色 + 约 200 个字形像素点，UI 线程上 < 1ms 量级（纯内存写，
  无同步、无分配——绘制不 malloc、不调 JNI、不碰文件）。
- 不画动画、不每帧画（与 Dialog 版一致：FPS 文本 1 秒一变；缎带静态）。

---

## §7 FPS 采样：复用 DEX `doFrame`，只换推送口（S4-DBG-6）

- 采样器不动：`build_debug_do_frame` 的采样数学保留（`SystemClock.uptimeMillis`
  算 intervalMs；更新 frame_last / frame_max / total_frames / win_frames；
  满 1 秒窗口时 fps = win_frames、frame_max_last = frame_max、窗口复位；
  末尾重挂 `postFrameCallback`；首帧只记时间、不算间隔）。
- 推送口换掉：原来“FPS 文本 = `Integer.toString(fps)` 写 `__td_dbg_tv_fps`”与
  “FRAME detail 文本 = `"Max " + frame_max_last + " ms"` 写 `__td_dbg_tv_framed`”
  两处 `setText`，改成**一次 native 调用** `nativeOnDebugFrame(handle, fps, frame_max_last)`，
  只在 1 秒窗口结束时调（不是每帧调）。
- 语义变化（写死）：FRAME 卡的值由“每帧的 frame_last”改为“1 秒窗口的 frame_max_last”，
  与 detail 文本同值；FPS 卡的值仍是 fps。理由：人眼读的面板 1 秒一变足够；
  60 次/秒的 JNI 推送 + 面板重画是浪费；FPS 数字本身也只 1 秒一变。
  （Dialog 版每帧刷新 FRAME 值文本的形态不再保留——见 §13 未决点 R7，若用户要求
  逐帧刷新，推送节律改回每帧，代价是 60 次/秒重画。）
- `doFrame` 的注册点不变：setup 方法内 `Choreographer.getInstance().postFrameCallback(this)`
  （Dialog 版在 `addDebugBadge` 内挂，见 `build_debug_badge_method` 末段；新 setup 同款）。
- BLIT / CMDS 仍是 `"--"`（TieDirect 侧无可测等价物，与 Dialog 版一致；AsterUI 自身在
  无帧时亦用 `"--"` / `"Idle"` 兜底）。
- 调试 log：`nativeOnDebugFrame` 在面板展开时打一行
  `dbg fps=<fps> frame_max=<n> ms`（`td_log`，每秒一行；收起时不打——
  V-DBG-4 的判据就靠这行 + 截图两行数值的变化）。

---

## §8 点按展开与穿透

### §8.1 接线：复用 `onClick`（DEX），不做 native 截获

- 缎带 SurfaceView 挂 `setOnClickListener(this)`（载体自身）；`onClick` 方法保留，
  体换成：调 `nativeOnDebugToggle` 取新值 → 新值 1 则面板 SurfaceView 置 `VISIBLE`、
  0 则置 `GONE`（面板 surface 的创建/销毁由框架随显隐走，见 §5.2）。
- 面板 SurfaceView 置 clickable、无操作（吞掉落在面板区内的点按，与 Dialog 版一致：
  面板窗内的点按不穿透；缎带/面板之外的点按本来就到不了这两块小 View——分发只按
  hit rect 走，穿透是自动的，不须 `FLAG_NOT_TOUCH_MODAL` 那样的窗口级标志）。
- 不做 native 截获（见决策清单 S4-DBG-6 的备选 (b)）：不在 `td_on_touch_event` 里
  加缎带 hit-test——那是两载体共用的热路径，改它 blast radius 是全部触摸分发；
  且 Dialog 版的 `onClick` 形态已验证，复用它最少新机制。

### §8.2 依赖（写死）

- **Activity 侧立刻能点**：触摸本来就走 View 分发，缎带 SurfaceView 在 decor view
  最上层，点按即到 `onClick`。
- **原生侧 (a) 下点不动、(b) 后才通**：(a) 下输入队列仍在 native 泵里，点按到不了
  View 树，缎带只能看、不能点（与 WebView 点不动同款边界）；(b) 之后 dispatch 转发
  把点按送进 View 树，缎带可点——**但还有一层**：(b) 的分发语义是“native 返回 0 →
  跳过 super”（主设计稿 §4.3），即点按只在演示订阅了对应事件型时才透传到 View 树。
  因此 V-DBG 在原生侧的演示**必须订阅 `触摸按下`**（空处理块放行亦可；V-B1 的演示
  为滚动须订阅 MOVE/UP，见主设计稿 S4-CF-5——本稿补一句：**带缎带的演示须同时订阅
  DOWN + MOVE + UP**，否则 DOWN 不透传、缎带点不开、WebView 的手势也起不来；
  主设计稿 S4-CF-5 (a) 只写了 MOVE/UP，DOWN 是本稿补的缺口，见 §13 未决点 R9）。
- 收起态的面板 SurfaceView 是 `GONE`，不占 hit rect、不吞点按。

---

## §9 与 CF-4 的相互作用与实施顺序（S4-DBG-10）

### §9.1 共用的改动点（三处）

| 共用点 | CF-4 (b) 的改动 | 缎带（本稿）的改动 | 关系 |
|---|---|---|---|
| `build_native_on_create` | 加 `takeInputQueue(null)` 调用（takeSurface 之后、用户体之前） | 加 `debug_build` 参数；用户体之后调 `setupDebugSurface`（debug 构建时） | 同一包装体、两处插入点，互不重叠（CF-4 的插入在用户体前，缎带的在用户体后）；先定 CF-4 的体、缎带再往上加 |
| 类合成 debug 块 | 不动（(b) 不加新方法，只加 dispatch 覆写 + native 声明） | 把 `if (debug_build)` 的 debug 块从 `is_activity` 分支内**上提为两载体共用**（只按 `debug_build` 门控，不再按父类门控）；块内方法/字段按 §10 换新 | CF-4 不动这块，缎带独占 |
| `build_activity_on_create` | 不动 | `addDebugBadge` 调用改名 `setupDebugSurface`（§10） | 一处改名 |

### §9.2 建议顺序（与“一起做”不矛盾）

1. **CF-4 先**：(b) 的设计已批、范围已定（takeInputQueue + dispatch ×2 + native 声明 ×2，
   运行时零改动）；先把它做到分支尖，单测 + 全量干净——把 onCreate 包装体的形状定下来。
2. **缎带后**：在本稿批了的前提下，在同一分支上做 DBG-1–DBG-3（§12 的工作分解）：
   DEX（setup + 回调 + 类合成上提 + 改名）→ 运行时（badge 状态 + 绘制 + 字体 + 新 native）
   → 主机测试（黄金像素 + 模板单测更新）。
3. **同一轮真机验**：V-B1–V-B4 与 V-DBG-1–V-DBG-10 同轮跑、同一批包（webview-demo /
   coro-demo 原生载体 debug 包同时带 (b) 与缎带；activity 包同款）——**判定各自独立**：
   V-B 某一项不过不拖 V-DBG 下水，反之亦然；定位时分开报（(b) 的问题看 dispatch log，
   缎带的问题看 surface log）。
4. **CF-6 回归**（V-C1–V-C6、V-E1–V-E7、V-G1–V-G4、V-N1–V-N3、V-T1–V-T3 重跑）
   + V-DBG-10（activity 缎带重验）→ **CF-7 合入与推送**（等用户点头；推送先分支后 main）。

理由：CF-4 与缎带共享 onCreate 包装体，先定形状、后加调用，两处插入点不打架；
缎带的 surface 回调与 (b) 的 dispatch 是两条独立通路（surface 归 SurfaceHolder、
触摸归 dispatch），同轮验证不互相污染；共用一批包、共用一轮真机，比分两轮省一次
打包与一次用户真机时间——而“一起做”本就是用户 19:06 的原话。

---

## §10 DEX 改动面（逐项）

| 位置 | 现状（Dialog 版） | 改动（SurfaceView 统一版） |
|---|---|---|
| 类合成 debug 块（`:3008–3088`） | 只在 `is_activity` 分支、`if (debug_build)` 内 | 上提为两载体共用：只按 `debug_build` 门控，不再按父类门控；`is_activity` / 原生分支各调同一段代码（抽公共 helper，不复制两份） |
| 字段 | 17 个：15 个 D-INT-97 字段 + `__td_dbg_ribbon_dlg` / `__td_dbg_panel_dlg`（Dialog） | 删除 8 个：`__td_dbg_panel`、`__td_dbg_ribbon`（View）、`__td_dbg_ribbon_dlg`、`__td_dbg_panel_dlg`（Dialog）、`__td_dbg_tv_fps`、`__td_dbg_tv_frame`、`__td_dbg_tv_framed`（TextView）、`__td_dbg_expanded`（展开标志归 native，见 §5.1）；新增 4 个：`__td_dbg_ribbon_sv` / `__td_dbg_panel_sv`（`Landroid/view/SurfaceView;`）、`__td_dbg_ribbon_holder` / `__td_dbg_panel_holder`（`Landroid/view/SurfaceHolder;`）；保留 9 个：`__td_dbg_density`（F）+ 8 个采样字段（`__td_dbg_win_start` J、`__td_dbg_win_frames` I、`__td_dbg_total_frames` I、`__td_dbg_frame_last` I、`__td_dbg_frame_max` I、`__td_dbg_frame_max_last` I、`__td_dbg_fps` I、`__td_dbg_prev_ms` J） |
| 接口 | `View$OnClickListener`、`Choreographer$FrameCallback` | 加 `SurfaceHolder$Callback`（第 3 个接口；按接口查到，不须豁免） |
| 方法（占位） | `addDebugBadge`、`onClick`、`doFrame`、`dismissDebugDialogs` | 删除 `dismissDebugDialogs`；`addDebugBadge` 改名 `setupDebugSurface`（S4-DBG-8）；新增 `surfaceCreated` / `surfaceChanged` / `surfaceDestroyed`；保留 `onClick`（换体）、`doFrame`（换推送口）——方法数 4 → 6 |
| `build_native_on_create` | 无 `debug_build` 参数、不调缎带 | 加 `debug_build` 参数（默认 true，与 activity 同款）；用户体之后调 `setupDebugSurface`（invoke-direct，private 方法，D-INT-96） |
| `build_activity_on_create` | 调 `addDebugBadge` | 调用改名 `setupDebugSurface`（其余不动） |
| `build_activity_on_destroy` | debug 构建时先调 `dismissDebugDialogs` | 删除 debug 分支与 `debug_build` 参数（S4-DBG-9；释放由 §5.2 的两道防线负责） |
| fill 循环 | `addDebugBadge` / `onClick` / `doFrame` / `dismissDebugDialogs` 的填体分支带 `cls.super_name == kActivityCarrierSuper` 条件 | 填体分支去掉父类条件（两载体同填）；`dismissDebugDialogs` 分支删除；新增三个 surface 回调的填体分支；`setupDebugSurface` 分支取代 `addDebugBadge` 分支 |
| `verify_carrier_platform` | 豁免 `addDebugBadge` / `dismissDebugDialogs` | 豁免改成 `setupDebugSurface`（删 `dismissDebugDialogs`）；三个 surface 回调方法按接口查到，不须豁免（与 `onClick` / `doFrame` 同款） |
| 新方法引用 | Dialog 相关（`android/app/Dialog`、`setContentView` 等） | 新增：`android/view/SurfaceView`（构造、`setZOrderOnTop`、`setFormat`、`getHolder`、`setOnClickListener`、`setVisibility`）、`android/view/SurfaceHolder`（`addCallback`）、`android/view/ViewGroup`（decor view 的 `addView`）、7 个新 native 方法（§4.2；`nativeOnDebug*`）；删除：Dialog 构建相关的引用（`android/app/Dialog` 的 `<init>` / `setContentView` / `show` / `dismiss` / `requestWindowFeature`，以及面板/缎带的 View 树构建引用——以实施时 `dexdump` 核对为准，DEX 里须无 Dialog 缎带残留） |
| 正式版 | 不生成 debug 方法/字段（`debug_build` 门控） | 同款：`--release` 时 setup/回调/采样/字段一律不生成；DEX 不含 `"debug"` / `"DEBUG"`（§12 的 V-DBG-8 验收；`setupDebugSurface` 的方法名含 `Debug`——与 `addDebugBadge` 同款，正式版不生成即不含，不改名规则） |

---

## §11 运行时改动面（逐项）

| 位置 | 改动 |
|---|---|
| 弱符号（`td_runtime.c` 的 `ANativeWindow_*` 声明区，`:152–156` 同款形态） | 新增 `ANativeWindow_fromSurface(JNIEnv*, jobject)` 与 `ANativeWindow_release(ANativeWindow*)`（`__attribute__((weak))`；host 构建无 libandroid 时为 NULL，badge 通路 fail-open） |
| 新静态状态 | `td_dbg_state`：density（float）、窗口宽高 px（int）、展开标志（int）、最新 fps / frameMaxMs（int）、`g_td_dbg_ribbon_window` / `g_td_dbg_panel_window`（`ANativeWindow*`，初始 NULL） |
| 新 native 入口（7 个，`kActivityNatives` 表，§4.2） | `td_on_debug_setup` / `td_on_debug_surface_created` / `td_on_debug_surface_changed` / `td_on_debug_surface_destroyed` / `td_on_debug_frame` / `td_dbg_toggle` / `td_dbg_is_expanded`（C 函数名按实施时定；DEX 侧方法名见 §4.2） |
| 新绘制函数 | `td_dbg_draw_ribbon(ANativeWindow*)`、`td_dbg_draw_panel(ANativeWindow*)`、`td_dbg_fill_rect`、`td_dbg_draw_text` / `td_dbg_draw_text_rotated`（§6）；绘制前判指针非 NULL、判弱符号非 NULL；`ANativeWindow_lock` 失败即跳过（log 一行） |
| 新字体文件 | `src/runtime/td_dbg_font.h` / `td_dbg_font.c`：手绘最小 ASCII 位图字体表（§6.2；约 70 字形、8×8 基元） |
| `td_on_destroy`（`:5633`） | 兜底释放：仍持有的两指针一律 `ANativeWindow_release` + 置 NULL（幂等；见 §5.2） |
| 不动 | `td_on_native_window_created` / `td_draw_first_frame`（(a) 的路径；缎带不碰窗口 surface）、输入泵与 dispatch 入口（`td_on_touch_event` / `td_on_key_event`；缎带不做 native 截获，见 §8.1）、D-75 Handler（activity 载体；原生载体不建）、sema / IR / 语言、诊断码（零新增） |

---

## §12 验证（V-DBG-1…V-DBG-10）

测试说明正文在 DBG-4 写（`stage3/W12-TEST-INSTRUCTIONS.md` 新加 V-DBG 一节与包表；
V-B 一节由 CF-5 写，两节同轮更新、包表共用同一批包）。每项写清测什么、怎么操作、
看到什么算过（含“不过”的情形）。**判定各自独立**（§9.2）：V-DBG 某一项不过不拖
V-B 下水，反之亦然。

| # | 测什么 | 怎么操作 | 看到什么算过 |
|---|---|---|---|
| V-DBG-1 | 缎带在原生载体可见 | webview-demo 原生载体 debug 包（带 (b) + 缎带）；启动，等 2–3 秒；截图；`dumpsys gfxinfo` | 截图右上角见斜向红缎带 + 白字 DEBUG（缎带红像素 > 100 px，AsterUI B 项口径；方向下行 `\`，红斜率 > 0）；`Total frames rendered > 0`（(a) 回归）；缎带在状态栏下方、标题栏之上 |
| V-DBG-2 | 缎带在 activity 载体可见（Dialog 已换） | webview-demo 安卓窗口载体 debug 包；同上操作 | 同 V-DBG-1 的截图口径；另主机核对：DEX 无 `dismissDebugDialogs`、无 `__td_dbg_*_dlg` 字段、无 Dialog 缎带方法引用（Dialog 代码已删）；`dumpsys window windows` 无缎带/面板 Dialog 窗（行为核对，主机 DEX 核对为主） |
| V-DBG-3 | 点缎带展开/收起 + 穿透 | 两载体各一轮：点缎带中心（W-30dp, 30dp）→ 截图；再点一次 → 截图；点空白处与底层按钮各一次 | 展开后见面板（288×208dp、暗底、头 + 4 卡 + 脚注，面板暗像素 > 20000 px，AsterUI C 项口径）；再点收起（缎带红仍在）；点空白处 overlay 状态不变、底层按钮仍能点到（AsterUI E 项口径）；**原生侧**：演示须订阅 `触摸按下`（§8.2 的依赖；未订阅则缎带点不开——先对口径，不得判缎带没过） |
| V-DBG-4 | FPS 更新 | 面板展开，等 3 秒（期间滚动 WebView 或切页面，让帧率有变化）；抓 log + 两张截图（间隔 2 秒） | log 见 `dbg fps=<n> frame_max=<m> ms` 行（每秒一行，展开时才打）；两张截图的 FPS 数值有变化（或 FPS > 0）；收起后面板不更新、log 停打 |
| V-DBG-5 | 面板值正确 | 同 V-DBG-4 的包；面板展开；截图 + `dumpsys gfxinfo` 对照 | FPS 数值与 gfxinfo 帧率量级一致（> 0；静止页可为低值，但不得恒为 `Idle` 超过 3 秒）；FRAME 值为 1 秒窗口最大间隔（合理范围 < 1000ms，异常卡顿除外）；BLIT / CMDS 恒为 `--`；脚注为 `Blit --% / 1216 x 2688`（窗口像素尺寸，与 gfxinfo 的 1216×2688 一致） |
| V-DBG-6 | Surface 重建 | 面板展开态下旋转屏幕（或切后台再回前台）；截图 | 缎带重现、面板仍是展开态（native 状态跨重建，见 §5.1）；无崩溃、无缎带丢失、无旧残影（旋转后截图缎带红仍 > 100 px、面板暗像素仍 > 20000 px） |
| V-DBG-7 | 销毁无泄漏 | 按 BACK 退出（activity 载体）/ 切后台划掉（原生载体）；`adb logcat` 抓退出段；重进一次，点缎带 | logcat 无 `WindowLeaked`、无 `has leaked window`、无崩溃；重进后缎带仍在、点按仍能展开/收起（native 状态跨 activity 重建，见 §5.1） |
| V-DBG-8 | 正式版无标识 | 同源码 `--release` 重打两载体包；主机 `strings` / `dexdump` 核对；装包、截图 | DEX 不含 `"debug"` / `"DEBUG"` 字符串（`strings classes.dex \| grep -i debug` 为空）；DEX 无缎带方法与字段；屏幕无缎带（截图右上角干净） |
| V-DBG-9 | (a)/(b) 回归 | 同一批包（带 (b) + 缎带）重跑 V-A1–V-A4 与 V-B1–V-B4（主设计稿 §6） | V-A 与 V-B 各自全过；缎带的存在不改变任一 V-A/V-B 的 log 行（`native window:` 行数、dispatch 行、tick 行均与无缎带轮一致） |
| V-DBG-10 | Activity 缎带重验 | Activity 载体 debug 包（Dialog 已换 SurfaceView）重跑 V-DBG-1–V-DBG-5 | V-DBG-1–V-DBG-5 在 activity 侧全过（这是用户 19:20 定的“须重验”）；旧 Dialog 包（SHA `cb499bcd…`）的结论不继承——新实现须重新拿证据 |

### §12.1 主机测试（DBG-3 验收，合入前门禁）

- **黄金像素测试**（新单测，`tests/runtime/` 或独立 harness）：调 native 绘制函数
  往离屏 buffer 画缎带帧与面板帧（AsterUI `debug_overlay_test.ast` 的 A–H 口径移植）：
  缎带红像素 > 100、面板暗像素 > 20000、红斜率与白字斜率均为正（画反即错，
  v2.8 的教训）、缎带帧与面板帧各冻一行哈希进 golden；正式版（`debug_build` 关）
  的绘制入口直接 return、buffer 全零。
- **模板单测更新**（`tests/dex/test_carrier_templates.cpp`，现约 `:1869–2106` 钉住
  Dialog 版）：`addDebugBadge` 1056 码元、Dialog 引用、`__td_dbg_*_dlg` 字段、
  `dismissDebugDialogs` 的断言全部改写——新断言：两载体类合成各含 6 个 debug 方法
  （setup + 3 回调 + onClick + doFrame）与 13 个字段；`setupDebugSurface` 体含
  SurfaceView 创建与 `setZOrderOnTop` 调用；`onClick` 体含 `nativeOnDebugToggle` 调用、
  不含 Dialog `show` / `dismiss`；`doFrame` 体含 `nativeOnDebugFrame` 调用、
  不含 `TextView.setText`；负面对照：旧 Dialog 版 DEX 跑新检查失败（有 Dialog 引用）、
  新 DEX 通过（D-INT-105 同款“新增检查须旧工件失败、新工件通过”规则）。
- **Verify 校验**（`tests/dex/test_dex_verify.cpp` 现钉住 Dialog 版豁免）：
  `setupDebugSurface` 豁免、`dismissDebugDialogs` 豁免删除、三个 surface 回调按接口查到。
- **全量套件**：合入前干净通过（基线以合入时 main 为准；CF-4 的新增断言与缎带的新增
  断言各自计数、分开报）。

### §12.2 工作分解（DBG-1–DBG-5）

| # | 工作 | 验收 |
|---|---|---|
| DBG-1 | DEX：setup 方法（两 SurfaceView + 回调挂接 + `doFrame` 挂接）+ 3 个 surface 回调方法 + `onClick` / `doFrame` 换体 + 类合成 debug 块上提共用 + `build_native_on_create` 加 `debug_build` 参数与 setup 调用 + `build_activity_on_destroy` 删 debug 分支 + `verify_carrier_platform` 豁免更新 + `addDebugBadge` 改名 | 单测：§12.1 的模板断言（方法/字段/调用逐项对照；负面对照：旧 Dialog DEX 失败、新 DEX 通过） |
| DBG-2 | 运行时：badge 状态 + 7 个新 native 入口 + 绘制函数 + 位图字体表 + 弱符号（`ANativeWindow_fromSurface` / `ANativeWindow_release`）+ `td_on_destroy` 兜底释放 | 单测：黄金像素测试（缎带红 > 100、面板暗 > 20000、斜率正、哈希钉住；正式版 buffer 全零）；`ANativeWindow_release` 配对检查（created/destroyed 各一次，无重复释放） |
| DBG-3 | 主机测试：黄金像素 + 模板单测更新 + verify 单测更新 + 全量干净 | 全量套件 0 失败（CF-4 的新增断言与缎带的新增断言分开计数） |
| DBG-4 | 真机验证：V-DBG-1–V-DBG-10 + 测试说明 V-DBG 一节与包表（与 CF-5 的 V-B 一节同轮更新） | 真机 log + 截图 + gfxinfo 为判据；V-DBG-9 与 V-B 同批包、同轮跑、判定独立 |
| DBG-5 | 合入与推送（等用户点头；并入 CF-7，不单独立项） | 合入后全量干净；推送先分支后 main（2026-12-07 的推送顺序教训）；合入不改演示包代码时不重打三重验证 |

**实施顺序**：CF-4 → DBG-1 → DBG-2 → DBG-3 → DBG-4（与 CF-5 同轮）→ CF-6 → CF-7；
每项单独提交（协程 C0–C15 的惯例）。DBG-1 与 DBG-2 可并行（DEX 与运行时互不依赖，
只在 native 方法签名处对齐——签名以 §4.2 的表为准，先定死）。

---

## §13 风险与未决点

1. **位图字体在小字号下的可读性**（§6.3）：9sp 的 LIVE 与 10sp 的卡说明在 1x 缩放下
   是 8×8 字形直接画，笔画 1px，在 1216×2688 的真机屏上偏小——与 Dialog 版的系统字体
   渲染比，清晰度下降。缓解：验收以截图可读为准（V-DBG-1/V-DBG-2 的截图须人眼确认
   LIVE 与卡说明可读）；若真机上 9sp 读不出，字号换算改 2x 起步（11sp 以下亦 2x，
   面板内边距相应放宽——改动只在 native 绘制，不动 DEX）。
2. **缎带点不开的定位陷阱**（§8.2）：原生侧缎带点不开有三个可能原因——(b) 未生效
   （dispatch 未转发）、演示未订阅 DOWN（native 返 0、super 被跳过）、SurfaceView
   未收到触摸（层级/显隐问题）。V-DBG-3 的测试说明须写清排查顺序：先看 log 有无
   `dispatch touch` 行（无 → (b) 问题），再看演示是否订阅 DOWN（无 → 演示问题），
   最后看 SurfaceView 层级（有 dispatch 行、无 onClick → 层级问题）。
3. **`setZOrderOnTop` 在真机上的层级**（§3.3）：缎带须在标题栏之上、状态栏之下；
   onTop 的 surface 在窗口之上，但状态栏是系统窗口、仍在它上面——与 Dialog 版位置一致。
   若真机截图见缎带被标题栏盖住（与 Dialog 版不同），回退项是 `setZOrderMediaOverlay`
   （§3.3），再不行回退 Dialog（§14）。
4. **Surface 创建时序**（§5.2）：surfaceCreated 可能晚于 onCreate 返回一到两帧，
   缎带比应用内容晚出现一瞬——与 Dialog 版（onCreate 内建窗即 show）比有延迟，
   但不影响验收（V-DBG-1 等 2–3 秒再截图）；若缎带 3 秒后仍未出现，先查
   surface 回调是否到（log 行见 §12 的 DBG-2 验收）。
5. **旋转后状态保持是行为变化**（§5.1）：展开态跨 activity 重建，与 Dialog 版
   （重建即收起）不同。本稿定为有意行为；若用户要求与 Dialog 版一致，setup 时调
   一次复位（实施时一句话的改动，须用户点头）。
6. **面板重画节律改 1 秒一次**（§7）：FRAME 卡的值由每帧改每窗口最大值；
   若用户要求逐帧刷新，推送节律改回每帧（代价 60 次/秒重画，面板 surface 小、
   可承受——须用户点头）。
7. **主设计稿 S4-CF-5 (a) 的缺口**（§8.2）：V-B1 的演示只订阅 MOVE/UP 是不够的——
   没有 DOWN，dispatch 不调 super，WebView 的手势起不来、缎带也点不开。
   本稿补一句“带缎带的演示须同时订阅 DOWN + MOVE + UP”；主设计稿 S4-CF-5 (a)
   的原文是否同步订正，请用户在批本稿时一并定（不改 CF-4 的实现，只改验证演示的
   订阅方式）。
8. **旧 Dialog 包的结论不继承**（§12 的 V-DBG-10）：`cb499bcd…` 的 Dialog 缎带
   真机结论（D-INT-99）只证明 Dialog 形态可用，不证明 SurfaceView 形态可用；
   activity 侧须重新拿证据，不得以旧结论代新实现。

---

## §14 不做清单（明确排除）

| 排除项 | 原因 / 去向 |
|---|---|
| 直接往窗口 ANativeWindow 画缎带 | 第二生产者抢 BufferQueue，D-INT-73 教训（§0.2）；已否决 |
| 缎带画进 WebView / 用户内容里 | 缎带是载体级调试标识，不随演示内容换页；且用户内容是 View 树，缎带须在它上面 |
| JNI + Canvas/Paint 画文字 | 混合层，破“原生渲染”口径（§6.2 的备选）；若位图字体真机不可读，再议 |
| stb_truetype + 系统字体文件 | 工作量最大、引第三方代码（§6.2 的备选）；若位图字体真机不可读，再议 |
| AChoreographer 做 FPS 采样 | 新机制、重复造采样器（§7 的备选）；DEX `doFrame` 已验证，复用它 |
| Native 截获点按（`td_on_touch_event` 内 hit-test） | 两载体共用的热路径，blast radius 是全部触摸分发（§8.1 的备选）；复用 DEX `onClick` |
| `dismissDebugDialogs` 保留作兜底 | Dialog 已删，留一个删 Dialog 的方法无意义；释放由 §5.2 的两道防线负责 |
| 正式版带缎带 | 正式版不生成标识（用户 2026-12-05 定；§12 的 V-DBG-8） |
| SurfaceView 本轮之外的用途（游戏、自定义画布） | 本稿只解决缎带；通用原生绘制需求仍按主设计稿 §3.6 另立项 |

---

## 附录：现状核查出处（本稿引用的原文位置）

- 用户决定：2026-12-08 19:06（CF-4 与缎带一起做、走原生渲染）、19:20（SurfaceView、
  统一实现）、19:17（单独 surface 两边通用吗——主代理答复：机制通用）。
- 主设计稿：`stage4/STAGE4-CARRIER-DESIGN.md` §3 (a)、§4 (b)、§6（V-A/V-B 验证项）、
  §9（CF-1–CF-7）、§11（不做清单：SurfaceView 本轮不做、debug 标识进原生载体 follow-up）；
  决策 `stage4/CARRIER-DECISIONS.md` S4-CF-N1–N7、S4-CF-1–S4-CF-6（S4-CF-2 SurfaceView
  本轮不做——本稿是该项的后续立项，用户 19:20 已改选；S4-CF-5 (a) V-B1 订阅 MOVE/UP——
  本稿 §8.2 补 DOWN）。
- Dialog 缎带代码：`src/backend-dex/carrier_templates.cpp:1122–1131`（D-INT-95/97 注释）、
  `:1260–1297`（D-INT-99 注释：几何、颜色、窗口参数、生命周期）、`:1298–1737`
  （`build_debug_badge_method` 体：缎带 104×16dp、+45°、DEBUG 11sp、容器 86×86dp、
  面板 288×208dp、头、4 卡、脚注）、`:1738–1780`（`build_debug_on_click`）、
  `:1788–1819`（`build_debug_dismiss_dialogs`）、`:1830–2000`
  （`build_debug_do_frame`：采样数学、1 秒窗口、FPS/FRAME 文本）、`:2004–2076`
  （`build_activity_on_create`，`debug_build` 参数）、`:2171`（注释）、`:2180`
  （`build_activity_on_destroy` 函数：先 dismiss 再 super）、`:2629–2634`
  （`verify_carrier_platform` 豁免）、`:3008–3088`（类合成 debug 块，只在
  `is_activity` 分支）、`:3219`（fill 循环的父类条件）、`:3233`
  （fill 循环的 `addDebugBadge` 分支；原生分支调 `build_native_on_create`，无
  `debug_build` 参数）。
- 原生载体排除注释：`carrier_templates.cpp:3008–3011` 原话——“原生窗口载体不加——
  其 ViewRootImpl 不产帧，View 形态的标识出不来，见报告”。
- 视觉口径：`~/workspace/projects/AsterUI/tests/debug_overlay_test.ast`
  （A–H：默认关、缎带几何 cx=330 cy=30 w=104 h=16、缎带红 > 100 px、方向斜率正、
  点按展开/收起、穿透、忽略 SafeArea、哈希钉住、开关）。
- 运行时现状：`src/runtime/td_runtime.c:140–156`（`ANativeWindow_*` 弱符号声明区；
  无 `ANativeWindow_fromSurface` / `ANativeWindow_release`）、`:1867–1910`
  （`td_draw_first_frame`：lock / 按格式填色 / unlockAndPost）、`:1919–1975`
  （`td_on_native_window_created`：`setBuffersGeometry` RGBA_8888 + 首帧）、
  `:2067–2200`（`kActivityNatives` 表与“声明才注册”契约）、`:5633`
  （`td_on_destroy`）；全仓 grep：`src/runtime/` 无 font/glyph/draw_text 代码，
  无 AChoreographer 引用，无 SurfaceHolder/SurfaceView 引用。
- (a) 真机结论：V-A1–V-A4 全过（2026-12-08；webview-demo `a015f894…` 179 帧、
  coro-demo `24ed35bf…`、keytouch-demo `12c7fd62…`；全量 7738/7738、0 失败；
  D-INT-111 修法提交 `8b65427` / `4b32f0a` / `e195943` / `91d0bb0`）。
- 测试说明：`stage3/W12-TEST-INSTRUCTIONS.md` V-A 一节（第 427 行起；V-A1–V-A4 口径）
  与 V-B 一节（主设计稿 §6.2 定义，CF-5 写正文；本稿 V-DBG 一节与之同轮更新）。
- DEVIATIONS：`src/sema/DEVIATIONS.md` D-84（寄存器布局纠正）、D-INT-111
  （takeSurface 签名订正；审计结论：唯一 @hide 的是 takeSurface；
  CF-4 的 `takeInputQueue(InputQueue$Callback;)V` 已按 AOSP 核对无误）。
