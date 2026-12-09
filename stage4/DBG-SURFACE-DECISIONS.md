# 统一 SurfaceView debug 标识决策清单

> **状态**：待用户拍板。对应设计稿 `stage4/STAGE4-DBG-SURFACE-DESIGN.md`。
> 分支 `stage4-carrier-fix`（尖 `91d0bb0`，未合入未推送）；基底 main `0693d69`。
> **只写设计文档，不动代码、不跑套件、不打新包、不合入、不推送。**
> 版本号仍是 `0.0.1-dev`。

---

## 第一部分：已定事项（S4-DBG-N1–N3，用户决定）

| # | 事项 | 决定 | 来源 |
|---|---|---|---|
| S4-DBG-N1 | 路线 | **SurfaceView、统一实现**：两边（安卓原生窗口载体与安卓窗口载体）共用一份实现；activity 侧现有的 Dialog 窗缎带由 SurfaceView 取代、须重验 | 用户 2026-12-08 19:20 定 |
| S4-DBG-N2 | 渲染形态 | **原生渲染**：缎带由 native 代码画进独立 surface 的帧里，跟 AsterUI/HuxerUI 一样（框架自己画、不走 View 的 TextView） | 用户 2026-12-08 19:06 定 |
| S4-DBG-N3 | 排期 | **CF-4 (b) 与缎带一起做**：同一分支、同一轮真机验（实施顺序见设计稿 §9；S4-DBG-10） | 用户 2026-12-08 19:06 定 |

---

## 第二部分：待拍板事项（S4-DBG-1–S4-DBG-11）

> 每项格式：**现状** → **选项** → **推荐** → **理由** → **影响面** → **已定**。
> “已定”栏空着，等用户批。

### S4-DBG-1：SurfaceView 数量与尺寸

- **现状**：Dialog 版是两扇窗（缎带窗 86×86dp + 面板窗 288×208dp）；SurfaceView 路线
  尚未实现；运行时无 SurfaceView 相关代码。
- **选项**：
  - (a) 两块小的：缎带 86×86dp + 面板 288×208dp（与 Dialog 版一一对应）；
  - (b) 一块全屏的：全屏透明 SurfaceView，缎带与面板都画在里面。
- **推荐**：**(a) 两块小的**。
- **理由**：(b) 的全屏透明 surface 即使只画缎带也要占一整块 1216×2688 的 buffer
  （约 13 MB RGBA_8888）并每帧参与合成；(a) 两块合计不足 0.3 MB，且面板收起时
  只有缎带一块 surface 在合成。点按穿透在 (a) 下自动成立（小 View 不命中即不经过），
  (b) 须手写命中测试。缎带静态、面板 1 秒一画，两块 surface 的重画节律互不干扰。
- **影响面**：DEX setup 方法建两个 SurfaceView；运行时存两个 `ANativeWindow*` 指针；
  测试：V-DBG-1/V-DBG-2 的截图口径不变（缎带红 > 100 px、面板暗 > 20000 px）。
- **已定**：

### S4-DBG-2：Z-order 与格式

- **现状**：无 SurfaceView；Dialog 版靠 Dialog 窗的 z-order 盖在标题栏之上。
- **选项**：
  - (a) `setZOrderOnTop(true)` + `PixelFormat.TRANSLUCENT`；
  - (b) `setZOrderMediaOverlay(true)` + `PixelFormat.TRANSLUCENT`；
  - (c) 不调 Z-order（surface 在窗口内容之下）。
- **推荐**：**(a) `setZOrderOnTop(true)` + `TRANSLUCENT`**。
- **理由**：缎带必须在窗口内容之上（盖在标题栏区域，与 Dialog 版同款位置：
  状态栏下方、标题栏之上）；(c) 直接错（缎带被 WebView 盖住）；(b) 的层级语义是
  “在窗口之上、但在其它窗口之下”的媒体层，相对窗口的确定性不如 onTop。
  `TRANSLUCENT` 是必须的：缎带容器四角与面板以外的像素须透明，否则一块不透明矩形
  会盖住底下的 WebView。
- **影响面**：DEX setup 方法的两处调用；若真机截图见缎带被标题栏盖住，回退项是 (b)，
  再不行回退 Dialog（设计稿 §13 风险 3）。
- **已定**：

### S4-DBG-3：SurfaceHolder.Callback 接线形态

- **现状**：载体类已实现 `View$OnClickListener` 与 `Choreographer$FrameCallback`
  （`onClick` / `doFrame`，按接口查到，不须豁免）；无 SurfaceHolder 回调。
- **选项**：
  - (a) 载体类直接实现 `SurfaceHolder.Callback`（surfaceCreated/Changed/Destroyed
    三方法在载体类内，holder 以引用相等区分缎带/面板）；
  - (b) 另立合成回调类（一个类、两个实例，各带 kind 字段；或两个类）。
- **推荐**：**(a) 载体类直接实现**。
- **理由**：回调只做转发（取 Surface → 调 native），不访问其它对象；(b) 的嵌套类形态
  是 TTS 监听器 / WebViewClient 那种“回调要访问其它对象”时才用的，这里是多余的。
  (a) 最少新类、最少新方法，且与 `onClick` / `doFrame` 的形态一致；接口方法按接口查到，
  不须 `verify_carrier_platform` 豁免。
- **影响面**：类合成加第 3 个接口；新增 3 个 public 方法；新增 2 个 holder 字段
  （`__td_dbg_ribbon_holder` / `__td_dbg_panel_holder`，供回调分支）。
- **已定**：

### S4-DBG-4：Native 方法（新增 7 个）

- **现状**：`kActivityNatives` 表（`td_runtime.c:2128`）已有 permission / touch / key /
  task / ui-resume 等 native 方法，走“声明才注册”契约；无 debug 相关 native 方法。
- **选项**：
  - (a) 新增 7 个 native 方法（`nativeOnDebugSetup`、`nativeOnDebugSurfaceCreated`、
    `nativeOnDebugSurfaceChanged`、`nativeOnDebugSurfaceDestroyed`、`nativeOnDebugFrame`、
    `nativeOnDebugToggle`、`nativeOnDebugIsExpanded`；签名见设计稿 §4.2）；
  - (b) 复用既有 native 通道（如把 surface 事件塞进 `nativeOnTaskEvent` 的事件号里）。
- **推荐**：**(a) 新增 7 个**。
- **理由**：(b) 是借道——`nativeOnTaskEvent` 是任务事件通道，surface 生命周期与它
  语义无关，塞进去是假复用；且 surface 事件要带 `android/view/Surface` 对象参数，
  既有通道的签名接不住。(a) 的每个方法语义单一、签名自描述，与既有表的新增方式一致
  （D-INT-101–104 同款：新通道就新方法）。
- **影响面**：DEX 声明 7 个 static native 方法；运行时 `kActivityNatives` 表加 7 项；
  新弱符号 2 个（`ANativeWindow_fromSurface` / `ANativeWindow_release`）。
- **已定**：

### S4-DBG-5：Native 侧文字渲染方案

- **现状**：运行时今天**没有任何字体/字形/文字绘制能力**（全仓 grep `src/runtime/`：
  无 font/glyph/draw_text 代码；无 FreeType、无 AFont、无 JNI 文字绘制）；
  需要画的文字全是 ASCII（`DEBUG`、`TieDirect Performance`、`LIVE`、
  `FPS`/`FRAME`/`BLIT`/`CMDS`、卡说明、数字、`Blit --% / <W> x <H>`）。
- **选项**：
  - (a) 内嵌最小 ASCII 位图字体（手绘，约 70 字形、8×8 基元、整数倍缩放）；
  - (b) JNI + `android.graphics.Canvas` / `Paint`（系统字体光栅化）；
  - (c) stb_truetype + 系统字体文件。
- **推荐**：**(a) 内嵌最小 ASCII 位图字体**。
- **理由**：(a) 最符合用户立规矩“字体自研、不带许可”（不抄、不引第三方字库表）；
  绘制是纯内存写、无 JNI、无分配、无文件 I/O，最小 blast radius；验收口径是
  截图 + 像素数阈值（不是与 Dialog 版逐像素相等），整数倍缩放的近似可接受。
  (b) 是混合层（每处文字更新走 JNI + Bitmap 管理），破“原生渲染”口径；
  (c) 要引第三方单头文件、要定位字体文件（AFont API 29+ 或硬编码路径），工作量最大。
- **影响面**：运行时新文件 `src/runtime/td_dbg_font.h` / `td_dbg_font.c`
  （约 70 字形、8×8 基元，每字形 8 字节）；字号换算按最近整数倍（11sp 以下 1x、
  14–18sp 2x）；主机黄金测试钉住缎带帧与面板帧的哈希。
- **已定**：

### S4-DBG-6：FPS 采样（复用 DEX `doFrame`）

- **现状**：`build_debug_do_frame` 的采样数学已验证（`SystemClock.uptimeMillis`、
  1 秒窗口、fps = win_frames、frame_max_last；末尾重挂回调）；推送口是两处
  `TextView.setText`（FPS 值每窗口、FRAME 值每帧）。
- **选项**：
  - (a) 复用 DEX `doFrame`，只把推送口换成一次 native 调用
    `nativeOnDebugFrame(handle, fps, frame_max_last)`（1 秒窗口结束时调一次）；
  - (b) AChoreographer 全 native 采样（运行时新机制，DEX 不再挂 `doFrame`）。
- **推荐**：**(a) 复用 DEX `doFrame`**。
- **理由**：`doFrame` 是已验证的采样器（D-INT-99 的包在真机上跑过）；(b) 是重复造
  采样器，还要新处理 UI 线程 looper。1 秒一次推送的语义变化写死：FRAME 卡的值由
  “每帧的 frame_last”改为“1 秒窗口的 frame_max_last”（与 detail 文本同值）——
  人眼读的面板 1 秒一变足够，60 次/秒的 JNI 推送 + 面板重画是浪费。
  BLIT / CMDS 仍是 `"--"`（无可测等价物，与 Dialog 版一致）。
- **影响面**：`doFrame` 的两处 `setText` 换成一次 native 调用；`nativeOnDebugFrame`
  在面板展开时打一行 `dbg fps=<n> frame_max=<m> ms`（V-DBG-4 的判据）。
- **已定**：

### S4-DBG-7：展开状态归属（Native badge 状态是唯一事实来源）

- **现状**：Dialog 版的展开标志是 DEX 实例字段 `__td_dbg_expanded`（`onClick` 翻转、
  面板显隐据此）；activity 重建后归零、面板收起。
- **选项**：
  - (a) 展开标志放 native badge 状态（进程级；DEX 删 `__td_dbg_expanded` 字段，
    `onClick` 调 `nativeOnDebugToggle` 取返回值、setup 调 `nativeOnDebugIsExpanded`
    设初始显隐）；
  - (b) 展开标志仍放 DEX 字段，native 侧镜像一份。
- **推荐**：**(a) Native badge 状态是唯一事实来源**。
- **理由**：(b) 是两份事实来源，迟早 diverge（旋转重建时 DEX 字段归零、native 侧不归零，
  两边打架）；(a) 单一来源，旋转后 activity 重建、面板仍是展开态（调试工具记住
  展开态是期望的）。行为变化与 Dialog 版不同（重建即收起 → 重建仍展开），已在
  设计稿 §5.1 写死为有意行为。
- **影响面**：DEX 删 `__td_dbg_expanded` 字段；运行时 badge 状态加展开标志；
  新增 `nativeOnDebugToggle` / `nativeOnDebugIsExpanded`（已含在 S4-DBG-4 的 7 个里）。
- **已定**：

### S4-DBG-8：Dialog 处置与改名

- **现状**：Dialog 版有 `build_debug_badge_method`（`addDebugBadge`）、
  `build_debug_dismiss_dialogs`（`dismissDebugDialogs`）、2 个 Dialog 字段
  （`__td_dbg_ribbon_dlg` / `__td_dbg_panel_dlg`）、5 个 View/TextView 字段
  （`__td_dbg_panel` / `__td_dbg_ribbon` / `__td_dbg_tv_fps` / `__td_dbg_tv_frame` /
  `__td_dbg_tv_framed`）；
  `verify_carrier_platform` 豁免 `addDebugBadge` / `dismissDebugDialogs`；
  单测 `tests/dex/test_carrier_templates.cpp` 钉住 Dialog 版（`addDebugBadge` 1056 码元、
  Dialog 引用、`*_dlg` 字段）。
- **选项**：
  - (a) 删除 Dialog 构建 + `dismissDebugDialogs` + 2 个 Dialog 字段 + 5 个 View/TextView
    字段 + `__td_dbg_expanded`（共删 8 个字段）；`addDebugBadge` 改名
    `setupDebugSurface`（调用点与豁免同步改）；
  - (b) 同 (a) 删除，但 `addDebugBadge` 不改名（少改一处调用与豁免）。
- **推荐**：**(a) 删除 + 改名 `setupDebugSurface`**。
- **理由**：旧名 `addDebugBadge` 描述的是“建 Dialog 窗缎带”，新方法做的是“建 SurfaceView
  并挂回调”，名不副实会误导后人；改名只涉一处调用点（`build_activity_on_create` 与
  `build_native_on_create` 各一处）、一处豁免、单测断言——代价小，诚实度高。
  删除是彻底的：DEX 里须无 Dialog 缎带残留（`dexdump` 核对，V-DBG-2 验收）。
- **影响面**：方法 4 → 6（删 `dismissDebugDialogs`、改名、`+3` surface 回调）；
  字段 17 → 13（删 8、新增 4 个 SurfaceView/SurfaceHolder 字段、保留 9 个）；
  `verify_carrier_platform` 豁免改成 `setupDebugSurface`；
  `tests/dex/test_carrier_templates.cpp` 与 `tests/dex/test_dex_verify.cpp` 的
  相关断言全部改写（负面对照：旧 Dialog DEX 跑新检查失败、新 DEX 通过）。
- **已定**：

### S4-DBG-9：onDestroy 处理（不再有 debug 调用）

- **现状**：`build_activity_on_destroy` 在 debug 构建时先调 `dismissDebugDialogs`、
  再调 super（防 `WindowLeaked`）；原生载体无 onDestroy 包装。
- **选项**：
  - (a) onDestroy 包装体不再有 debug 调用（删除 debug 分支与 `debug_build` 参数；
    释放由 `surfaceDestroyed` 主路径 + `td_on_destroy` 兜底负责，两者幂等）；
  - (b) 保留一个防御性的 native 释放调用（onDestroy 时调 `nativeOnDebugRelease`）。
- **推荐**：**(a) 不再有 debug 调用**。
- **理由**：SurfaceView 没有 `WindowLeaked`（那是 Dialog 窗的病）：surface 随 View 树
  销毁，框架保证 `surfaceDestroyed` 在窗口销毁前调到；`td_on_destroy` 是第二道防线。
  (b) 的防御性调用与框架的销毁时序竞态（surface 已释放、指针已置 NULL 时再调一次，
  只是多一次空操作）——无实际防护价值，只多一个 native 方法与一处调用点。
- **影响面**：`build_activity_on_destroy` 删 debug 分支与 `debug_build` 参数；
  `td_on_destroy` 加兜底释放（仍持有的指针一律 release + 置 NULL）。
- **已定**：

### S4-DBG-10：实施顺序（CF-4 先、缎带后、同一轮真机验）

- **现状**：CF-4 (b) 的设计已批、范围已定（takeInputQueue + dispatch ×2 + native 声明 ×2，
  运行时零改动）；缎带设计在本稿；两者共享 onCreate 包装体（CF-4 的插入在用户体前，
  缎带的在用户体后）与类合成（缎带独占 debug 块的上提）。
- **选项**：
  - (a) CF-4 先、缎带后、同一轮真机验 V-B + V-DBG（判定各自独立）；
  - (b) 缎带先、CF-4 后、同一轮真机验；
  - (c) 两者各做各的、分两轮真机验。
- **推荐**：**(a) CF-4 先、缎带后、同一轮真机验**。
- **理由**：CF-4 先把 onCreate 包装体的形状定下来，缎带再往上加调用，两处插入点不打架；
  缎带的 surface 回调与 (b) 的 dispatch 是两条独立通路（surface 归 SurfaceHolder、
  触摸归 dispatch），同轮验证不互相污染；共用一批包、共用一轮真机，比 (c) 省一次
  打包与一次用户真机时间——而“一起做”本就是用户 19:06 的原话。
  (b) 反了：缎带的点按展开在原生侧本来就依赖 (b)（§8.2），先做缎带、后做 (b)，
  缎带要返工一次 onCreate 包装体。
- **影响面**：工作分解 CF-4 → DBG-1 → DBG-2 → DBG-3 → DBG-4（与 CF-5 同轮）→ CF-6 → CF-7；
  DBG-1 与 DBG-2 可并行（签名以设计稿 §4.2 的表为准，先定死）；DBG-5 并入 CF-7，
  不单独立项。
- **已定**：

### S4-DBG-11：Activity 侧重验（Dialog 换 SurfaceView 后须重验）

- **现状**：Activity 缎带是 Dialog 形态，已真机验证（D-INT-99，包 SHA `cb499bcd…`）；
  换 SurfaceView 是替换一个已验证的东西。
- **选项**：
  - (a) Activity 缎带按 V-DBG-1–V-DBG-5 重验（新实现重新拿证据）；
  - (b) 不重验（以 Dialog 版的旧结论继承）。
- **推荐**：**(a) 按 V-DBG-1–V-DBG-5 重验**。
- **理由**：旧结论只证明 Dialog 形态可用，不证明 SurfaceView 形态可用（surface 层级、
  透明合成、surface 回调时序全是新机制）；用户 19:20 已定“须重验”。(b) 是拿旧证据
  贴新实现，D-INT-111 的教训（主机绿、真机崩）就是这么来的。
- **影响面**：V-DBG-10（activity 载体 debug 包重跑 V-DBG-1–V-DBG-5）；
  旧 Dialog 包（SHA `cb499bcd…`）的结论不继承。
- **已定**：

---

## 附录：已定事项与待拍板事项的对应

| 已定（用户） | 待拍板（本清单） |
|---|---|
| S4-DBG-N1：SurfaceView、统一实现 | S4-DBG-1（两块小的）、S4-DBG-2（Z-order 与格式）、S4-DBG-3（回调形态） |
| S4-DBG-N2：原生渲染 | S4-DBG-5（位图字体）、S4-DBG-6（FPS 采样复用） |
| S4-DBG-N3：CF-4 与缎带一起做 | S4-DBG-10（实施顺序）、S4-DBG-11（activity 重验） |
| —（Dialog 处置是 N1 的必然推论） | S4-DBG-4（7 个 native 方法）、S4-DBG-7（展开状态归属）、S4-DBG-8（删除 + 改名）、S4-DBG-9（onDestroy 无 debug 调用） |

**计数核对**：已定 3 条（S4-DBG-N1–N3）+ 待批 11 条（S4-DBG-1–S4-DBG-11）。
