# Debug 缎带系统字体设计稿

> **状态**：设计稿，待用户拍板。**只写设计，未动实现代码。**
> 分支 `stage4-carrier-fix`（尖 `2463ec0`，未合入未推送）；基底 main `0693d69`。
> 主设计稿 `stage4/STAGE4-CARRIER-DESIGN.md`（(a)/(b) 载体修法）；
> 补充稿 `stage4/STAGE4-DBG-SURFACE-DESIGN.md`（统一 SurfaceView 缎带）；
> 本稿是其后续，**只写“文字改用系统字体”**，不改载体修法口径、不改 S4-CF-N1–N7、
> 不改 S4-DBG-N1–N3 与 S4-DBG-1–S4-DBG-11 的已定项。
> 版本号仍是 `0.0.1-dev`。

---

## §0 背景与范围

### §0.1 用户决定（已定，不再议）

- 用户 2026-12-09 09:09 确认 D-INT-115 真机有效：“现在可以了”
  （log `test-log_174`：分发通 `dbg dispatch … super=1`、点缎带三次均到 onClick
  `toggle expanded=1/0/1`、面板 surface 936×676 创建/销毁正常、
  `dbg fps=120 frame_max=17 ms` 采样正常）。
- 用户 2026-12-09 09:10 定：**缎带与面板文字改用系统字体，不用像素字体**。
  原话：“直接用系统字体就行了”。
- 本稿只换字体渲染方式，**不改已批准的视觉口径**（§1.1）与行为口径
  （点按展开/收起、穿透、FPS 采样节律）。

### §0.2 现状：内嵌手绘 ASCII 位图字体（读回代码的原文）

- 运行时 `src/runtime/td_dbg_font.h` / `td_dbg_font.c`（98 行）：手绘最小 ASCII
  位图字体表，基元 8×8 px，覆盖 A–Z、a–z、0–9、空格与 `% / - . :`
  （`td_dbg_glyph` 按字节查表，每字形 8 字节）。
- 绘制原语（`src/runtime/td_runtime.c:2141–2280`）：`td_dbg_text_scale`
  （`scale = max(1, round(sp × density / 8))`，整数倍缩放）、`td_dbg_draw_text`
  （水平文本，D-INT-114 加 `bold_row = row | (row >> 1)` 假粗体）、
  `td_dbg_draw_text_rotated`（Q16.16 整数旋转，cos45° = sin45° = 46341）。
- 像素帧函数：`td_dbg_draw_ribbon_pixels`（`:2250`，缎带中心 (43dp, 43dp)，
  D-INT-115 回正）、`td_dbg_draw_panel_pixels`（`:2303`，面板布局见 §1.1）、
  `td_dbg_draw_window`（`:2382`，`ANativeWindow_lock` → 像素函数 →
  `unlockAndPost`）。
- Native badge 状态 `TdDbgState`（`:2106`）：density、窗口宽高 px、展开标志、
  fps / frame_max_ms、两块 `ANativeWindow*` 指针；7 个 native 方法
  （`nativeOnDebugSetup` / `SurfaceCreated` / `SurfaceChanged` /
  `SurfaceDestroyed` / `Frame` / `Toggle` / `IsExpanded`，
  `kActivityNatives` 表 `:2790–2800`）；`ANativeWindow_fromSurface` /
  `ANativeWindow_release` 弱符号（`:169–171`）**只在缎带通路使用**
  （调用点 `:2432`、`:2460`、`:2464`，别处无引用）。
- DEX 侧（`src/backend-dex/carrier_templates.cpp`）：`setupDebugSurface`
  （`:1313`，建两 SurfaceView + 挂回调 + 挂 `onClick` / `doFrame`，165 码元）、
  `build_debug_on_click`（`:1479`，调 `nativeOnDebugToggle`）、
  `build_debug_do_frame`（`:1655`，1 秒窗口结束时推送
  `nativeOnDebugFrame(handle, fps, frame_max_last)`）、
  `__td_dbg_density` 字段（`DisplayMetrics.density`，`:1348`，**只读了
  `density`、没读 `scaledDensity`**）。
- 诊断日志行（`td_log`，`:2471`、`:2487`、`:2501`、`:2515`、`:2529`）：
  `dbg surface created kind=<0|1>`、`dbg surface changed kind=<0|1> <W>x<H>`、
  `dbg surface destroyed kind=<0|1>`、`dbg fps=<n> frame_max=<m> ms`、
  `dbg onclick toggle expanded=<0|1>`。**`td_log` 同时写两处**：logcat
  （tag `TieDirect`）**和**应用私有测试日志文件（`td_log_file_write`，
  `:303` 起；用户上传的 `test-log_*.txt` 就是该文件）。
  **DEX 侧今天没有任何 JNI 日志入口**（全仓 grep `src/backend-dex/`：
  无 `android/util/Log` 引用）——诊断行若改由 DEX 发出，须新开通道（见 §7）。
- 主机黄金测试（`tests/runtime/test_runtime.c`，`td_dbg_test_reset`）：
  调像素绘制函数往离屏 buffer 画缎带帧与面板帧，断言红/白像素分箱
  （D-INT-115 加五字母分箱 D/E/B/U/G = 677/588/712/600/590 全 > 0）、
  斜率、FNV 哈希；正式版绘制入口直接 return、buffer 全零。

### §0.3 附带已知缺陷：面板标题与 LIVE 重叠（09:09 截图可见）

- 现状代码（`td_dbg_draw_panel_pixels`）：标题 `TieDirect Performance`
  从 `pad + dot + gap` 起画，**不量宽、不截断**；LIVE 固定右对齐
  `lx = width - pad - text_width("LIVE")`。标题过宽即与 LIVE 重叠。
- 数量化（密度 3.244，本机实测）：面板宽 288dp = 934px；
  标题 14sp → `scale = round(14 × 3.244 / 8) = 6`，宽 = 21 字 × 8 × 6
  = **1008px**（比整块面板还宽 74px）；标题起于 91px、止于约 1099px；
  LIVE 9sp → scale 4、宽 128px，`lx` = 767px。标题尾部约 164px
  与 LIVE 重叠——截图所见即此。
- 系统字体下该缺陷**自然消失**（见 §5.3 的量算），但本稿仍须写死一条
  “量宽 + 右对齐 + 放不下时缩字/截断”的规则，使重叠在任何密度与字号下
  都不可能发生（决策 S4-SF-6）。

### §0.4 本稿做六件事（都是设计，不含实现）

| # | 事项 | 形态 | 判定 |
|---|---|---|---|
| 1 | 渲染路径选型：(a) DEX 侧 Canvas/Paint 直接画 vs (b) native 经 JNI 调 Canvas 画 | 论证 + 推荐 (a) | §3 |
| 2 | 缎带 45° 旋转文字的 Canvas 画法与居中公式 | `canvas.rotate` + `drawText` + FontMetrics | §4 |
| 3 | 面板每秒重绘的触发与范围、标题/LIVE 不重叠规则 | 全重绘 + 量宽右对齐 + 缩字/截断兜底 | §5 |
| 4 | 字号单位与字重：sp 经 `scaledDensity`、DEBUG/标题/卡值加粗 | 规则表 | §5.4、§6 |
| 5 | 诊断日志行保留（`td_log` 双写，DEX 侧无日志入口） | 保留一个 native 日志方法 | §7 |
| 6 | 主机黄金测试替代方案（主机无法光栅化系统字体） | 结构断言 + 绘制调用断言，像素断言退役 | §8 |
| — | 决策清单 | 新定 S4-SF-N1–N3（已定）+ 待拍板 S4-SF-1–S4-SF-11 | `stage4/DBG-SYSTEMFONT-DECISIONS.md` |

---

## §1 目标

用户读完本稿、批了决策清单后，`--carrier native` 与 `--carrier activity`
（默认 debug 构建）构建的演示：

- **视觉口径不变**（§1.1）：缎带 86×86dp、+45°、RGB (155,38,52)、白字 DEBUG；
  面板 288×208dp、标题 `TieDirect Performance` + `LIVE`、FPS/FRAME/BLIT/CMDS
  四卡、脚注 `Blit --% / <W> x <H>`；点缎带展开/收起、穿透、FPS 采样节律全不变。
- **文字是系统字体**：缎带 DEBUG 与面板全部文字由 Android 系统字体
  （`Typeface.DEFAULT`，Roboto）光栅化，带抗锯齿；不再有位图字体的方块笔画；
  **标题与 LIVE 不重叠**（§5.3 的规则保证，截图判据见 §12）。
- **一份实现，两边共用**：与 SurfaceView 缎带同款——一个 DEX setup 方法、
  同一套回调方法、同一个 FPS 采样器、同一份绘制代码；两载体差异仍只剩接线点。
- **零影响 (a)/(b) 与 D-INT-115**：V-A1–V-A4、V-B1–V-B4、V-DBG-1–V-DBG-10
  在同一批包上仍过（§12）；分发契约（`if-eqz`）不动、探针不动、演示源码不动。
- **正式版无标识**：`--release` 构建的 DEX 不含 `"debug"` / `"DEBUG"` 字符串、
  不含缎带方法与字段、屏幕无缎带（§9 的 V-DBG-8）。

### §1.1 视觉口径（与 SurfaceView 缎带逐项对齐，不改数值）

| 元素 | 口径（来源：补充稿 §1.1 + D-INT-114/115 的实测修正） |
|---|---|
| 缎带 | 带子 104×16 dp，色 `0xFF9B2634`（RGB 155,38,52），+45° 顺时针，白字 `DEBUG` **14sp**，中心 surface 正中 (43dp, 43dp)（D-INT-115 回正）；容器 86×86 dp，框子 translation (+13dp, -13dp)，缎带中心落在窗口 (W-30dp, 30dp)，带顶由屏幕角裁 |
| 面板 | 288×208 dp，右下 16dp 边距（设计稿原有口径，实装曾漏 margin、2026-12-09 补齐），暗底 `0xF711161F`（#11161F），内边距 12dp，外框圆角 12dp（圆角卡片；内侧四卡仍直角） |
| 面板头 | 绿点 8×8 dp（`0xFF43D17D`）+ 标题 `TieDirect Performance` 14sp 白 + `LIVE` 9sp 绿（**本稿修重叠**：标题量宽、LIVE 右对齐、放不下缩字/截断，见 §5.3） |
| 卡片 | 2×2：FPS（绿 `0xFF43D17D`，初值 `Idle`，说明 `Painted frames/s`）、FRAME（蓝 `0xFF5C9EFF`，初值 `--`，说明 `No painted frames` / `Max N ms`）、BLIT（橙 `0xFFFFB74D`，`--`，`blit frames`）、CMDS（紫 `0xFFBA84FF`，`--`，`draw commands`）；卡值 18sp 白、卡说明 10sp 次色 `0xFFA4AEBE`；行间距 8dp、列间距 8dp；卡内边距 6dp |
| 脚注 | `Blit --% / <W> x <H>`，10sp 次色（`<W> x <H>` 为窗口像素尺寸） |
| 几何基准 | 窗口尺寸，不含内容区 inset：缎带中心 (W-30dp, 30dp)，面板 y = H-16-208；密度 dp × `DisplayMetrics.density`（160dpi 基准，不写死像素）；**文字字号 sp × `scaledDensity`**（§6） |

---

## §2 新定事项（S4-SF-N1–N3 已定；S4-SF-1–S4-SF-11 待批）

| # | 事项 | 决定（一句话） |
|---|---|---|
| S4-SF-N1 | 用户决定 | 改用系统字体，不用像素字体（用户 2026-12-09 09:10 定） |
| S4-SF-N2 | 视觉口径 | 只换字体渲染方式，缎带/面板的尺寸、颜色、角度、文案、布局数值全不变（§1.1） |
| S4-SF-N3 | 附带缺陷 | 面板标题与 LIVE 重叠一并修（§0.3、§5.3） |
| S4-SF-1 | 渲染路径 | (a) DEX 侧 Canvas/Paint 直接画（§3；待批） |
| S4-SF-2 | 字体与字重 | `Typeface.DEFAULT`；DEBUG / 标题 / LIVE / 卡值加粗（`DEFAULT_BOLD`），其余常规；全部抗锯齿（§5.4；待批） |
| S4-SF-3 | 字号单位 | 文字 sp 经 `scaledDensity`，几何 dp 经 `density`；setup 同读两值（§6；待批） |
| S4-SF-4 | 缎带旋转文字 | `canvas.rotate(45, cx, cy)` 后 `drawText`，FontMetrics 居中（§4；待批） |
| S4-SF-5 | 面板重绘范围 | 每秒推送到时全重绘面板，不做文字层增量（§5.1；待批） |
| S4-SF-6 | 标题/LIVE 不重叠 | `measureText` 量宽 + LIVE 右对齐 + 放不下缩字/截断（§5.3；待批） |
| S4-SF-7 | 展开标志归属 | 由 native badge 状态回 DEX 字段 `__td_dbg_expanded`（§10；待批） |
| S4-SF-8 | 诊断日志行 | 保留一个 native 日志方法转发 `td_log`，格式串与 tag 原样（§7；待批） |
| S4-SF-9 | 主机黄金测试 | 像素分箱与 FNV 退役；改结构断言 + 绘制调用断言；字形真机截图判定（§8；待批） |
| S4-SF-10 | 删除范围 | 位图字形表 + 像素绘制函数 + badge 状态 + 7 个 native 方法 + ANativeWindow 缎带引用全删（§11；待批） |
| S4-SF-11 | 实施顺序与验证 | SF-1 → SF-2 → SF-3 → SF-4（与 CF-5 同轮真机验）→ SF-5 合入（§13；待批） |

**计数核对**：已定 3 条（S4-SF-N1–N3）+ 待批 11 条（S4-SF-1–S4-SF-11）。

---

## §3 渲染路径：(a) DEX 侧 Canvas/Paint vs (b) native 经 JNI 调 Canvas

### §3.1 前提（两者共有）

- **Native 运行时无字体光栅化能力**：`td_runtime.c` 没有 FreeType、没有
  `AFont`、没有系统字体文件访问；像素写缓冲是它唯一的绘制手段。
  系统字体文字**必须**走 Android 框架的 `Canvas` / `Paint`
  （`Typeface.DEFAULT`，Roboto 光栅化 + 抗锯齿）。
- **一帧只许一次 lock**：同一 surface 上 `ANativeWindow_lock`（裸像素）与
  `SurfaceHolder.lockCanvas()`（Canvas）不可在同一帧内混用——先 lock 哪边、
  `unlockAndPost` 即提交一次 buffer；两 lock 各提交一次会闪（中间帧上屏）。
  因此无论选 (a) 还是 (b)，**整帧绘制（底色矩形 + 文字）必须走同一条路**，
  不存在“矩形继续 native 画、文字走 Canvas”的混合帧。
- **绘制触发点不变**：缎带只在 surface 创建/尺寸变化时画一次；面板只在展开且
  1 秒 FPS 推送到时重画（§5.1）；两 surface 各自独立 BufferQueue（补充稿 §3.1）。

### §3.2 选项 (a)：DEX 侧 Canvas/Paint 直接画（推荐）

- **形态**：载体模板新增两个合成 private 方法（`drawDebugRibbon` /
  `drawDebugPanel`，命名实施时定）+ Paint 字段；在 `surfaceCreated` /
  `surfaceChanged` 里调缎带绘制、在 `doFrame` 的 1 秒窗口结束时调面板绘制；
  绘制全程是 DEX 指令：`SurfaceHolder.lockCanvas()` 取 `Canvas` →
  `Paint` 设色/字号/字重 → `drawRect` / `drawText` → `unlockCanvasAndPost`。
- **Paint 的归属**：setup 时一次建好、存字段、复用（8 支：缎带文字、标题、
  LIVE、卡标签、卡值、卡说明、脚注、矩形各一支；矩形支每处 `setColor` 后复用）。
  创建点在 `setupDebugSurface` 内（surface 回调到达之前已建好，不存在先画后建）。
- **数据流向**：FPS 值本来就在 DEX（`doFrame` 算出 fps / frame_max_last），
  面板绘制直接取用，**不再经过一次 native 往返**；展开标志回 DEX 字段
  （S4-SF-7）；窗口宽高（脚注用）由 setup 存两个 int 字段（§10）。
- **Native 侧变化**：缎带绘制通路整段删除（§11：字形表、像素绘制函数、badge
  状态、7 个 native 方法、ANativeWindow 缎带引用、`td_on_destroy` 的缎带兜底）；
  只保留一个日志转发方法（§7）与无关的 dispatch 探针
  （`nativeOnDebugDispatchProbe`，触摸分发诊断，不动）。
- **主机测试**：模板结构断言（§8）；绘制逻辑在 emitted DEX 里，主机只能断言
  指令结构，不能跑绘制（§8.3 的诚实说明）。
- **新增代码量估计**：约 300–500 码元（Paint 创建约 40、缎带绘制约 40–60、
  面板绘制约 200–350 含布局算术与 fit 规则分支、日志调用数处）；
  另新增方法引用约 20 个（`Canvas` / `Paint` / `Typeface` / `SurfaceHolder` /
  `String.format` / `Integer.toString` / `android.util.Log`，见 §10）。

### §3.3 选项 (b)：native 经 JNI 调 Canvas 画（不推荐）

- **形态**：native 保留绘制编排与 badge 状态；每个绘制入口改用 JNIEnv：
  `Surface.lockCanvas(Rect)`（`android/view/Surface`，public API）
  → `Canvas.drawRect` / `drawText` / `rotate` → `unlockCanvasAndPost`。
  布局算术仍在 C（与现在同款位置），光栅化改由框架的 Canvas（Skia）做。
- **JNI 资产**：须持有 Surface 的全局引用（`NewGlobalRef`，surface 销毁时
  `DeleteGlobalRef`；或每次从 holder 现取——holder 字段仍在 DEX，需一次
  JNI 取回）；Paint 对象经 JNI `NewObject` 建好后以全局引用缓存
  （建 8 支，与 (a) 同款数量）；每次绘制约 15–25 次 JNI 调用
  （缎带约 7 次、面板约 18 次），**每次调用后须查异常**（本仓铁律：
  JNI 失败先 `ExceptionDescribe` 再 `clear`，见 D-INT-45/46/47 的教训）。
- **JNIEnv 的来源**：绘制入口全在 UI 线程被 Java 调起（surface 回调、
  `doFrame` 推送），JNI 入口的 `JNIEnv*` 参数直接可用；绘制函数须改签名
  接 `JNIEnv*`（现在只接 `ANativeWindow*`）。
- **唯一优势**：布局算术留在 C，主机可用桩 metrics 跑布局单测（§8.4）；
  DEX 模板几乎不动（7 个 native 方法保留，签名不变）。
- **代价**：native 代码不减反增（JNI 生命周期 + 异常检查 + 全局引用管理）；
  每次绘制都是一串 JNI 调用，任一环节漏查异常即静默失败（画不出字、无 log、
  与“主机绿、真机崩”同款盲区）；D-INT-45/46/47 的假 JNI 表教训正是 JNI
  调用层最容易藏错假设的地方。

### §3.4 推荐 (a)，理由

1. **用平台 API 的正路**：`lockCanvas` / `Paint` / `drawText` 本来就是
   Java 侧的 API；在 Java 侧调它不需要任何桥接，(b) 只是把同一串调用
   搬到 native 再经 JNI 发回去——多一层转发、零收益。
2. **删除最多 native 复杂度**：(a) 删掉字形表、像素绘制、badge 状态、
   7 个 native 方法、ANativeWindow 缎带引用；(b) 全部保留并追加 JNI 生命周期。
   缎带绘制的长期归属应是 DEX（它是 View 层的东西），不是 .so。
3. **数据本来就在 DEX**：fps、frame_max、窗口尺寸、展开标志——绘制所需的
   全部输入都在 Java 侧产生；(a) 不产生跨层往返，(b) 每秒仍要把 fps 推过 JNI。
4. **验证路径已建立**：模板结构断言 + dexdump 核对 + 真机截图是 D-INT-111/
   112/113/115 走通的路；(b) 的 JNI 层没有同等成熟的验证路径（host 的 JNI
   是假表，D-INT-45/46/47 的教训）。
5. (b) 的唯一优势（主机可跑布局单测）是**假优势**：桩 metrics 不是 Roboto，
   测的是算法、不是真机字宽；字形正确性的真正判据在两种路线下都是真机截图
   （§8.3）。为一个假优势保留一整套 JNI 生命周期不值得。

### §3.5 两条路都不做的事（共有）

- 不引 FreeType / stb_truetype、不读字体文件、不带字体资源进 APK
  （用户立规矩：字体自研、不带许可——系统字体是设备自带，不进包）。
- 不把缎带改成 TextView 叠加层（SurfaceView + Canvas 结构不变，只换
  光栅化器；见 §15）。
- 不动分发契约（`if-eqz`）、不动 dispatch 探针、不动演示源码、不动 FPS
  采样数学（`doFrame` 的 1 秒窗口算法原样保留，只换推送口的目标）。

---

## §4 缎带 45° 旋转文字的 Canvas 画法（S4-SF-4）

- **调用序列**（`drawDebugRibbon(Canvas, int w, int h)` 内，w/h 为 surface 像素尺寸）：
  `canvas.save()` → `canvas.rotate(45, cx, cy)` → `drawRect(带子)` →
  `drawText("DEBUG", …)` → `canvas.restore()`。旋转中心 (cx, cy) =
  surface 正中 (43dp, 43dp) × density（D-INT-115 回正后的几何，**不变**）。
- **带子矩形**（旋转帧内坐标）：`(cx - 52dp, cy - 8dp, cx + 52dp, cy + 8dp)`，
  像素值 = dp × density（与现在 `rw = 104dp`、`rh = 16dp` 同款换算）；
  颜色 `0xFF9B2634`，Paint 抗锯齿开（矩形边缘平滑，位图版是硬锯齿）。
- **文字居中**（旋转帧内坐标，关键在 `drawText` 的语义：x 是**左端**、
  y 是**基线**，不是左上角——实施时最易错的点）：
  - `float tw = textPaint.measureText("DEBUG")`；
  - `x = cx - tw / 2`；
  - 基线 `y = cy - (fm.ascent + fm.descent) / 2`，其中 `fm` 为
    `textPaint.getFontMetrics()`（ascent 为负、descent 为正；该式使字形
    光学中心落在 cy 上，与现在“文字包围盒中心 = 带子中心”的口径等价）。
  - 字号 14sp（`setTextSize(14 × scaledDensity)`，§6），字重 BOLD，白色，
    抗锯齿开。
- **量算**（密度 3.244）：DEBUG 宽约 5 字 × 0.55 × 45.4px ≈ 125px；
  带子长 104dp = 337px——文字居中后两侧各余约 100px，**不可能再被裁**
  （D-INT-115 的裁切是位图文字 200px 贴着带子中心、中心离 surface 顶
  仅 8dp 造成的；新几何中心在 surface 正中，文字半长 63px ≪ 139px 的
  半边距）。
- **方向断言**：旋转角 +45°（顺时针下行 `\`），与补充稿 B2 同款；
  主机结构断言钉 `rotate` 的常量 45.0f（§8.2）；真机截图人眼确认方向。

---

## §5 面板绘制（S4-SF-5、S4-SF-6）

### §5.1 触发与范围：每秒全重绘

- **触发不变**：`doFrame` 的 1 秒窗口结束时调一次 `drawDebugPanel(fps, frame_max_last)`；
  未满窗口不画；面板收起时不画（surface 是 `GONE`，无 surface 可画）；
  缎带只在 `surfaceCreated` / `surfaceChanged` 时画一次，不随 FPS 推送重画。
- **范围：全重绘**（背景 + 头 + 4 卡 + 脚注，每次推送重画整块面板）：
  面板 288×208dp（约 934×676px @3.244x）单次绘制约 0.6M 像素填色 +
  约 20 次 `drawText` / `drawRect`，UI 线程上远 < 1ms 量级；1 秒一次，
  不做增量。**不做文字层增量重绘**（不另建 Bitmap 图层、不记脏区）：
  增量只省一次全画的零头，却多一层图层生命周期与脏区 bookkeeping，
  且 Canvas 没有“只重绘文字”的廉价原语（文字下是卡底色，重画文字须先
  重画底色——等于全重绘）。
- **绘制顺序**：清透明（`drawColor(0, PorterDuff.Mode.CLEAR)` 整块清；
  `lockCanvas` 给的 buffer 可能含旧内容，TRANSLUCENT surface 下四角须透
  出下层内容；不清则旧帧直角底残留，圆角出不来）→ 面板底圆角矩形
  （`drawRoundRect`，半径 12dp = 内边距，底色 `0xF711161F`）→ 头 → 卡片
  → 脚注 → `unlockCanvasAndPost`。
- **动态值文案不变**（与现在 `snprintf` 的文案逐字相同）：
  FPS：`fps <= 0` 时 `Idle`，否则十进制数；FRAME：无帧时值 `--` /
  说明 `No painted frames`，有帧时值 `N ms` / 说明 `Max N ms`；
  BLIT / CMDS 恒 `--`；脚注 `Blit --% / <W> x <H>`（窗口像素尺寸，
  取 setup 存的字段）。

### §5.2 面板布局数值（与现在逐项相同，只换绘制原语）

| 元素 | 几何（dp，× density 得 px） |
|---|---|
| 内边距 pad | 12 |
| 间距 gap | 8 |
| 头高 header_h | 20，头 y = pad |
| 绿点 | 8×8，头内垂直居中 |
| 卡高 card_h | 60；行 1 y = pad + 20 + 8；行 2 y = 行 1 + 60 + 8；卡宽 = (宽 - 2×pad - gap) / 2 |
| 脚注高 footer_h | 14，脚注 y = 行 2 + 60 + 8 |
| 卡内边距 | 6（标签/值/说明三行自上而下排布，行距由字号与 FontMetrics 定，不写死像素行距） |

- 卡内三行文字的垂直排布改用 FontMetrics 居中/基线公式（与 §4 同款），
  不再用位图版“行高 = 8 × scale”的整数倍算法；行距须保证三行不重叠
  （卡高 60dp 内：标签 10sp + 值 18sp + 说明 10sp，量算见实施验收）。

### §5.3 标题与 LIVE 不重叠的规则（S4-SF-6，必修）

- **量宽**：`float titleW = titlePaint.measureText("TieDirect Performance")`；
  `float liveW = livePaint.measureText("LIVE")`（每次绘制都量——
  `measureText` 是纯算术，不分配，1 秒一次无成本；不缓存宽度，
  以免密度/字号变化后宽度过期）。
- **定位**：标题左端 `titleX = pad + dot + gap`（与现在同款）；
  LIVE 右对齐 `liveX = width - pad - liveW`（与现在同款）。
- **判定与兜底**（按顺序，缺一不可）：
  1. 若 `titleX + titleW + gap <= liveX`，直接画（常见路径）。
  2. 否则标题字号 14sp → 12sp，重算 `titleW` 再判一次。
  3. 仍放不下时截断标题：`TextUtils.ellipsize` 或手动截到
     `liveX - gap - titleX` 宽并补 `…`（`…` 须在宽度内，量算含它）。
  4. **永不移动 LIVE、永不让标题盖 LIVE**：LIVE 的 `liveX` 只由右对齐定，
     与标题宽度无关；标题的绘制宽度硬上限为 `liveX - gap - titleX`。
- **量算**（密度 3.244，本机）：标题约 21 字 × 0.5 × 45.4px ≈ 477px，
  止于约 568px；LIVE 起于 ≥ 767px（按 9sp 系统字体约 60px 宽，
  `liveX` = 934 - 39 - 60 = 835px，取保守值 767px 计）——**余量约 200px**，
  步骤 1 即通过；步骤 2/3 是防御规则（换密度、换系统字号、OEM 换字体时兜底）。
- **主机断言**：模板结构测试须断言 fit 规则存在（`measureText` 调用在
  LIVE 的 `drawText` 之前、一次比较 + 分支，见 §8.2）；真机截图判据见 §12
  的 V-DBG-3（标题与 LIVE 之间有可见间隙）。

### §5.4 字重与抗锯齿（S4-SF-2）

| 文字 | 字重 | 理由 |
|---|---|---|
| 缎带 `DEBUG` | `Typeface.DEFAULT_BOLD` | 展示型文字；位图版 D-INT-114 已接受假粗体，系统字体下用真粗体承接，不回退到细体 |
| 面板标题 | `DEFAULT_BOLD` | 同上；标题是面板的视觉锚点 |
| `LIVE` | `DEFAULT_BOLD` | 9sp 小字，加粗保可读（位图版亦是假粗体） |
| 卡值（FPS 数 / `N ms` / `--`） | `DEFAULT_BOLD` | 数字是面板主读数，加粗与标题权重一致 |
| 卡标签 / 卡说明 / 脚注 | `DEFAULT`（常规） | 10sp 小字说明文字，常规体更干净；加粗会糊 |
| 全部文字 Paint | `setAntiAlias(true)` | 系统字体的意义就是平滑光栅化；不开抗锯齿等于自废武功 |
| 矩形 Paint | `setAntiAlias(true)` | 带子斜边与圆角（若有）平滑；无负作用 |

---

## §6 字号单位：sp 经 `scaledDensity`（S4-SF-3）

- **文字字号**：`Paint.setTextSize(sp × scaledDensity)`，
  `scaledDensity` = `DisplayMetrics.scaledDensity`（= density × 系统字号缩放）。
  用户未改系统字号时 `scaledDensity == density`（本机 3.244），行为与现在一致；
  用户改大系统字号时缎带文字随之放大——这是 sp 的正确语义（无障碍）。
- **几何尺寸**：dp × `density`，不变（带子 104×16dp、面板 288×208dp、
  内边距、卡高——全部是几何，不跟随系统字号）。
- **Setup 改动**：`setupDebugSurface` 除现读的 `density` 外，另读
  `scaledDensity` 存字段（`__td_dbg_scaled_density`，F）；
  绘制方法读该字段算字号。`__td_dbg_density` 字段保留（几何仍用它）。
- **风险**：用户把系统字号调到最大时，标题 14sp 会变宽——§5.3 的 fit 规则
  （缩字/截断）正是为此兜底；缎带 DEBUG 在超大字号下可能超带子长——
  绘制时须同样量宽：若 `measureText("DEBUG")` 超带子长（104dp），
  缎带字号 14sp → 12sp 再量（与 §5.3 同款两步规则，带子版）。

---

## §7 诊断日志行保留（S4-SF-8）

- **必须原样保留的 5 行**（测试说明的判定树依赖它们的精确文本，
  V-DBG-3 / V-DBG-4 的判据就是这些行）：
  `dbg surface created kind=<0|1>`、`dbg surface changed kind=<0|1> <W>x<H>`、
  `dbg surface destroyed kind=<0|1>`、`dbg onclick toggle expanded=<0|1>`、
  `dbg fps=<n> frame_max=<m> ms`。
  另 `dbg dispatch …` 行属 dispatch 探针（native，未动本稿范围）——**不动**。
- **难点**：`td_log` 同时写 logcat（tag `TieDirect`）和测试日志文件
  （用户上传的 `test-log_*.txt`）；DEX 侧今天没有任何日志入口。
  若诊断行改走 `android.util.Log`，只进 logcat、**不进测试日志文件**——
  用户的诊断工作流（上传 test-log.txt）即断裂，V-DBG-3/V-DBG-4 的
  “抓 log”判据无从执行。**这是 (a) 路线必须正面解决的点，不是细节**。
- **推荐**：保留**一个** native 方法 `nativeOnDebugLog(Ljava/lang/String;)V`
  （命名实施时定），体为 `td_log(0, "%s", str)`——只转发，不画、不存状态。
  DEX 侧在 surface 回调 / `onClick` / `doFrame` 的相应位置调它，
  字符串在 DEX 侧拼好（`String.format`，与 §10 同款）再传。
  格式串与 tag 与现在**逐字相同**（`td_log` 的 tag `TieDirect` 与
  `I`/`W` 级别不变，测试日志文件的写入格式不变）。
- **不推荐**：(i) 改走 `android.util.Log`（断测试日志文件，见上）；
  (ii) 在 DEX 侧重写文件日志（把 `td_log_file_write` 的打开/追加/加锁
  在 emitted DEX 里再实现一遍——重复造轮子，且与 native 的文件锁竞态）；
  (iii) 保留 7 个 native 方法作纯日志壳（3 个 surface 方法 + toggle + frame
  各只打一行 log——留 5 个方法只为打 log，比 1 个通用方法更臃肿）。
- **删除边界**：除 `nativeOnDebugLog` 与 dispatch 探针外，缎带相关的
  native 方法全删（§11）；`td_log` 本身不动（它是全仓共用的日志函数）。

---

## §8 主机黄金测试替代方案（S4-SF-9）

### §8.1 前提：主机无法光栅化系统字体（诚实说明）

- 主机（Linux VM）没有 Android 运行时、没有 Roboto；即使装一个主机字体
  （如 DejaVu），其字形与设备 Roboto 也不同——主机画出的像素**不能**作为
  设备的 golden。任何“主机画字、设备照单”的断言都是假断言。
- 因此 D-INT-115 的五字母像素分箱（D/E/B/U/G 白像素数）与 FNV 帧哈希
  **必须退役**（它们只对位图字体有意义）；缎带红像素数、面板暗像素数等
  “画了多少像素”的断言同样退役（主机不再画帧）。
- **损失与补偿**：主机从此不能验证字形正确性（字形、字宽、是否重叠、
  是否可读）；补偿是两层——① 结构断言（§8.2，保证绘制代码长对样子：
  旋转角、量宽、fit 分支、字号字重都在）；② 真机截图仍是字形唯一判据
  （§12 的 V-DBG-1/V-DBG-3，判据不变为人眼确认 + 像素阈值）。

### §8.2 新主机断言（模板结构 + 绘制调用，`tests/dex/test_carrier_templates.cpp`）

| # | 断言 | 方式 |
|---|---|---|
| H-1 | 类合成含 `drawDebugRibbon` 与 `drawDebugPanel` 两个 private 方法；`setupDebugSurface` 建 8 支 Paint 并存字段 | 模板测试：方法存在 + 字段存在 + setup 体含 `Paint.<init>` 与 `setTextSize` / `setTypeface` / `setAntiAlias` 调用 |
| H-2 | 缎带绘制含 `Canvas.save` → `Canvas.rotate`（常量 45.0f）→ `Canvas.drawRect` → `Canvas.drawText`（常量串 `"DEBUG"`）→ `Canvas.restore` 的调用序列 | 模板测试：方法体内按序扫描方法引用（含常量 45.0f 的 `const` 指令） |
| H-3 | 面板绘制在 LIVE 的 `drawText` 之前调 `Paint.measureText`；含一次比较 + 分支（fit 规则）；含 `TextUtils.ellipsize` 或等效截断调用 | 模板测试：方法引用顺序 + 分支指令存在 |
| H-4 | 7 个旧 native 方法（`nativeOnDebugSetup` / `SurfaceCreated` / `SurfaceChanged` / `SurfaceDestroyed` / `Frame` / `Toggle` / `IsExpanded`）**不在**类里；新增 `nativeOnDebugLog` 在；字形表/像素绘制的 native 符号不在 .so 动态符号表里 | 模板测试 + 运行时符号测试（`nm -D` 断言缺失） |
| H-5 | 诊断日志格式串逐字在 DEX 里（5 行的格式串常量）；`String.format` 调用存在 | 模板测试：字符串常量表扫描 |
| H-6 | 正式版（`debug_build` 关）无 debug 方法/字段、无 `"debug"` / `"DEBUG"` 串（V-DBG-8 的主机部分，口径不变） | 既有正式版断言（沿用） |
| H-7 | **负面对照**：dint115 的旧 DEX（位图字体版）跑新检查失败（无 draw 方法、有 7 个旧 native 方法）；新 DEX 通过 | D-INT-105 同款规则：新增检查须旧工件失败、新工件通过 |
| H-9 | 面板外观（圆角卡片 + 16dp 边距，2026-12-09 用户定；四卡亦圆角，2026-12-10 用户定）：面板底与内侧四卡皆为 `Canvas.drawRoundRect`（半径 12dp = 内边距；AsterUI `dbg_paint_panel` 用 `AUI_SHAPE_MEDIUM` = 12dp，四卡 AsterUI 用 SMALL 8dp，本轮用户只说“也圆角”未指定半径，取与外框一致 12dp）而非 `drawRect`；先 `drawColor(0, PorterDuff.Mode.CLEAR)` 清透明、再画圆角；面板 `LayoutParams` 右/下 margin 各 16dp（AsterUI `dbg_panel_geo` 同款，设计稿 §1.1 原有口径，实装补齐） | 模板测试：`drawRoundRect` 恰 5 次（面板底 1 + 四卡 4）+ proto + 清在圆角之前 + `CLEAR` 字段引用 + `drawColor` 只剩 2 参清透明；`drawRect` 仅剩绿点 1 次；`rightMargin`/`bottomMargin` 字段引用在 `addView` 之前；旧直角/贴边版失败（H-8 仍留给 §8.4 的 (b) 路线桩 metrics 单测） |

### §8.3 退役清单（明确写出，不留尾巴）

- 删除：`tests/runtime/` 的位图黄金测试（缎带帧/面板帧离屏绘制、
  五字母分箱、红/白像素数、斜率、FNV 哈希、正式版 buffer 全零断言）——
  其测试对象（`td_dbg_draw_ribbon_pixels` / `td_dbg_draw_panel_pixels` /
  `td_dbg_test_reset`）随实现一并删除（§11）。
- 注意：正式版“buffer 全零”断言的退役不等于正式版无检查——H-6 接管
  （DEX 无 debug 串/方法）；“绘制入口直接 return”的正式版语义改为
  “正式版不生成绘制方法”（同一约束、不同形态）。

### §8.4 选项 (b) 的测试优势（记录在案，不改推荐）

- (b) 路线下布局算术留在 C，主机可用桩 metrics（固定字宽表，仅测试用、
  不进包）跑布局单测：居中公式、fit 规则分支、标题/LIVE 坐标。
  这是 (b) 唯一的测试优势。本稿仍推荐 (a)，因为桩 metrics 不是 Roboto——
  它验证算法、不验证真机字宽；字形判据在两种路线下都是真机截图
  （§3.4 第 5 条）。若用户坚持要主机跑布局，选 (b) 时把桩 metrics
  单测写进 §8.2 的 H-8（本稿不展开）。

---

## §9 正式版约束（不变）

- `--release` 时 `debug_build` 关：setup/回调/采样/绘制方法/字段一律不生成；
  DEX 不含 `"debug"` / `"DEBUG"` 字符串（H-6）；屏幕无缎带（V-DBG-8）。
- 新方法名（`drawDebugRibbon` / `drawDebugPanel`）含 `Debug`——与
  `setupDebugSurface` 同款，正式版不生成即不含，不改命名规则。
- 诊断日志方法 `nativeOnDebugLog` 同样只在 debug 构建时声明与注册；
  正式版 .so 不含该符号（`kActivityNatives` 的“声明才注册”契约，
  正式版 DEX 无声明即不注册——与 7 个旧方法同款）。
- 正式版不生成标识、不含缎带方法字段——与补充稿 §1 的目标逐字相同。

---

## §10 DEX 改动面（逐项，选项 (a)）

| 位置 | 现状（SurfaceView 位图版，D-INT-115 尖 `2463ec0`） | 改动（系统字体版） |
|---|---|---|
| 类合成 debug 块 | 两载体共用（只按 `debug_build` 门控）；方法 6 个（setup + 3 surface 回调 + onClick + doFrame）+ 7 个 native 声明；字段 13 个 + `_sv`/`_holder` 字段（D-INT-115 补） | 方法：删 7 个 native 声明，加 `nativeOnDebugLog` 1 个、加 `drawDebugRibbon` / `drawDebugPanel` 2 个 private 方法；字段：删 7 个 native 方法无字段影响；**加 8 个 Paint 字段 + `__td_dbg_scaled_density` (F) + `__td_dbg_win_w` / `__td_dbg_win_h` (I) + `__td_dbg_expanded` (Z，恢复，见 S4-SF-7)**；`__td_dbg_density` 保留 |
| `setupDebugSurface`（165 码元） | 建两 SurfaceView + 挂回调 + 挂 `onClick`/`doFrame` + 调 `nativeOnDebugSetup` + 调 `nativeOnDebugIsExpanded` 设面板初态 | 删 `nativeOnDebugSetup` / `nativeOnDebugIsExpanded` 调用；加：读 `scaledDensity` 存字段、存窗口宽高字段、建 8 支 Paint（`setTextSize` / `setTypeface` / `setColor` / `setAntiAlias`）存字段、面板初态改读 `__td_dbg_expanded` 字段 |
| surface 回调 3 方法 | 转发 surface/kind 给 native（+ 打 `td_log` 在 native 侧） | 改为：调 `drawDebugRibbon`（缎带，created/changed）或 `drawDebugPanel`（面板，created/changed 且展开时）；调 `nativeOnDebugLog` 打对应诊断行（格式串原样） |
| `onClick` | 调 `nativeOnDebugToggle` 取新值、设面板显隐 | 改为：翻转 `__td_dbg_expanded` 字段、设面板显隐、调 `nativeOnDebugLog` 打 `dbg onclick toggle expanded=<0\|1>` 行 |
| `doFrame` | 1 秒窗口结束时推送 `nativeOnDebugFrame(handle, fps, frame_max_last)` | 改为：1 秒窗口结束时调 `drawDebugPanel(fps, frame_max_last)` + 调 `nativeOnDebugLog` 打 `dbg fps=<n> frame_max=<m> ms` 行（仅面板展开时打，与现在同款条件） |
| 新方法 `drawDebugRibbon` | 无 | `lockCanvas` → save/rotate/drawRect/drawText/restore → `unlockCanvasAndPost`（§4）；`lockCanvas` 返回 null 时直接 return（surface 已失效，不崩、不打 log——与现在 `ANativeWindow_lock` 失败跳过同款） |
| 新方法 `drawDebugPanel` | 无 | `lockCanvas` → `drawColor(0, CLEAR)` 清透明 → `drawRoundRect` 面板底（半径 12dp）→ 头/卡/脚注（§5）→ `unlockCanvasAndPost`；参数 (fps, frame_max)；窗口宽高读字段 |
| `verify_carrier_platform` | 豁免 `setupDebugSurface`；surface 回调按接口查到 | 豁免加 `drawDebugRibbon` / `drawDebugPanel`（合成 private 方法，同款豁免）；其余不变 |
| 新方法引用 | `SurfaceView` / `SurfaceHolder` / 7 个 native 方法 | 新增：`android/graphics/Canvas`（`save` / `restore` / `rotate` / `drawRect` / `drawText` / `drawColor` / `drawRoundRect`）、`android/graphics/PorterDuff$Mode`（`CLEAR`）、`android/graphics/Paint`（`<init>` / `setColor` / `setTextSize` / `setTypeface` / `setAntiAlias` / `measureText` / `getFontMetrics`）、`android/graphics/Typeface`（`DEFAULT` / `DEFAULT_BOLD`）、`android/text/TextUtils`（`ellipsize`，仅 fit 兜底用）、`android/util/DisplayMetrics`（`scaledDensity` 字段）、`java/lang/String`（`format`）、`android/view/SurfaceHolder`（`lockCanvas` / `unlockCanvasAndPost`）、`android/view/ViewGroup$MarginLayoutParams`（面板 `rightMargin` / `bottomMargin`）；删除：7 个旧 native 方法的声明 |
| 正式版 | 不生成 debug 方法/字段 | 同款：新方法/字段/字符串常量一律在 `debug_build` 门控内 |

---

## §11 运行时改动面（逐项，选项 (a)）

| 位置 | 改动 |
|---|---|
| 删除文件 | `src/runtime/td_dbg_font.h` / `td_dbg_font.c`（字形表全删；无别处引用——grep 核对实施验收） |
| 删除函数（`td_runtime.c` badge 节 `:2106–2560` 附近） | `td_dbg_text_scale`、`td_dbg_put_pixel`、`td_dbg_fill_rect`、`td_dbg_text_width`、`td_dbg_draw_text`、`td_dbg_draw_text_rotated`、`td_dbg_draw_ribbon_pixels`、`td_dbg_draw_panel_pixels`、`td_dbg_draw_card`、`td_dbg_draw_window`、`td_dbg_window_slot`、`td_dbg_have_lock_fns` / `td_dbg_have_surface_fns`、`td_dbg_test_reset`、`td_on_debug_setup`、`td_on_debug_surface_created`、`td_on_debug_surface_changed`、`td_on_debug_surface_destroyed`、`td_on_debug_frame`、`td_dbg_toggle`、`td_dbg_is_expanded` |
| 删除状态与符号 | `TdDbgState` / `g_td_dbg`；`ANativeWindow_fromSurface` / `ANativeWindow_release` 的弱符号声明（`:169–171`，只在缎带通路使用，别处无引用——实施验收 grep 核对；主窗口路径用直接传入的 `ANativeWindow*`，不受影响） |
| 新增函数 | `td_on_debug_log(void* env, void* clazz, jstring msg)`（1 个）：取 UTF-8 串 → `td_log(0, "%s", str)` → 释串；JNI 异常按本仓铁律处理（`ExceptionOccurred` 后 `ExceptionDescribe` + `ExceptionClear`，取串失败即 return） |
| `kActivityNatives` 表 | 删 7 个旧缎带项；加 `{"nativeOnDebugLog", "(Ljava/lang/String;)V", (void*)td_on_debug_log}` 1 项；dispatch 探针项不动 |
| `td_on_destroy`（`:5633`） | 删缎带兜底释放（两指针已无） |
| 不动 | `td_on_native_window_created` / `td_draw_first_frame`（(a) 路径）、输入泵与 dispatch 入口（`td_on_touch_event` / `td_on_key_event` / dispatch 探针）、D-75 Handler、sema / IR / 语言、诊断码（零新增）、`td_log` 本身 |

---

## §12 验证（V-DBG-1…V-DBG-10 的变化点）

测试说明正文在 SF-4 写（`stage3/W12-TEST-INSTRUCTIONS.md` 的 V-DBG 一节与包表；
V-B 一节不动）。判定各自独立（补充稿 §9.2）。**只有两处判据变化**，
其余 V-DBG 项的口径与 D-INT-115 轮相同：

| # | 变化 |
|---|---|
| V-DBG-1 | 缎带可见：判据加“白字 DEBUG 为系统字体（笔画平滑、无方块锯齿）”、全文可认；缎带红 > 100px、方向下行 `\` 保留 |
| V-DBG-2 | Activity 侧同 V-DBG-1；主机核对改 H-4/H-6（无 7 个旧 native 方法、无字形表符号、无 `"debug"` 串） |
| V-DBG-3 | 点缎带展开/收起 + 穿透不变；判据加“**标题 `TieDirect Performance` 与绿色 `LIVE` 不重叠**（两者之间有可见间隙，标题末端不压 LIVE 首端）”；诊断行（`dbg onclick` / `dbg surface …`）判据不变（格式串原样） |
| V-DBG-4 | FPS 更新：`dbg fps=<n> frame_max=<m> ms` 行判据不变（格式串原样，经 `nativeOnDebugLog` 转发） |
| V-DBG-5 | 面板值正确：FPS/FRAME/BLIT/CMDS/脚注判据不变（文案逐字相同） |
| V-DBG-6 | Surface 重建：不变（surface 生命周期未动；展开态改存 DEX 字段——旋转后 activity 重建、`__td_dbg_expanded` 归零、面板收起：**行为回 Dialog 版**，与补充稿 §5.1 的 native 持久态不同，见 §14 风险 5） |
| V-DBG-7 | 销毁无泄漏：不变（无 Dialog、无 WindowLeaked；Paint 字段随 activity 回收，无 native 持有） |
| V-DBG-8 | 正式版无标识：不变（H-6 主机核对 + 截图） |
| V-DBG-9 | (a)/(b) 回归：同批包重跑 V-A1–V-A4 与 V-B1–V-B4，不变 |
| V-DBG-10 | Activity 缎带重验：Activity 载体 debug 包重跑 V-DBG-1–V-DBG-5，不变 |

### §12.1 主机测试（SF-3 验收，合入前门禁）

- §8.2 的 H-1–H-7（结构断言 + 绘制调用断言 + 负面对照 + 正式版断言）。
- **全量套件**：合入前干净通过（基线以合入时 main 为准；本轮新增断言与
  退役断言各自计数、分开报）；e2e 载体模板 pin 须重钉（方法数与码元数变，
  实施时实测重钉，不在本稿预写数字）。

### §12.2 工作分解（SF-1–SF-5）

| # | 工作 | 验收 |
|---|---|---|
| SF-1 | DEX：`drawDebugRibbon` / `drawDebugPanel` + Paint 创建与字段 + setup 改动 + surface 回调 / `onClick` / `doFrame` 换体 + `__td_dbg_expanded` 恢复 + `verify_carrier_platform` 豁免更新 + `nativeOnDebugLog` 声明 | 单测：§8.2 的 H-1–H-3、H-5（方法/字段/调用/格式串逐项对照） |
| SF-2 | 运行时：删字形表 + 像素绘制 + badge 状态 + 7 个 native 方法 + ANativeWindow 缎带引用 + `td_on_destroy` 兜底；加 `nativeOnDebugLog` 转发 | 单测：H-4（符号缺失断言）；编译 0 警告；`grep ANativeWindow_fromSurface` 全仓仅剩声明删除后的零引用（实施验收） |
| SF-3 | 主机测试：退役位图黄金测试 + 新结构断言 + e2e pin 重钉 + 全量干净 | 全量套件 0 失败（新增与退役断言分开计数）；负面对照：dint115 旧 DEX 跑新检查失败、新 DEX 通过 |
| SF-4 | 真机验证：V-DBG-1–V-DBG-10 + 测试说明 V-DBG 一节更新（V-DBG-3 加重叠判据）与包表 | 真机 log + 截图 + gfxinfo 为判据；V-DBG-9 与 V-B 同批包、同轮跑、判定独立 |
| SF-5 | 合入与推送（等用户点头；并入 CF-7，不单独立项） | 合入后全量干净；推送先分支后 main（2026-12-07 的推送顺序教训）；合入不改演示包代码时不重打三重验证 |

**实施顺序**：SF-1 → SF-2 → SF-3 → SF-4（与 CF-5 同轮）→ CF-6 → CF-7；
每项单独提交（协程 C0–C15 的惯例）。SF-1 与 SF-2 可并行（DEX 与运行时
互不依赖，只在 `nativeOnDebugLog` 的签名处对齐——签名以 §7 为准，先定死）。

---

## §13 风险与未决点

1. **新 DEX 代码量大**（§3.2，约 300–500 码元）：emitter 在新方法里出错的
   概率高于小改动（寄存器分配、分支偏移、常量加载）。缓解：模板测试逐项
   断言（H-1–H-3、H-5）+ dexdump 人工核对新方法 + 真机截图；分两提交做
   （先缎带绘制、后面板绘制），每步单独验证。
2. **模板首次发 `android.util.Log`**：本稿不走该路（§7 选 native 转发），
   故无此风险——若实施时发现 `String.format` 的 emitted 形态有坑，
   回退项是 native 侧按分量格式化（`nativeOnDebugLog` 改多参签名，
   须另行拍板，不在本稿展开）。
3. **OEM 字体差异**：`Typeface.DEFAULT` 在绝大多数设备是 Roboto，
   个别 OEM 会替换默认字体；标题宽度随之变化。缓解：§5.3 的 fit 规则
   （量宽 + 缩字/截断）与密度无关，只认实测宽度；真机截图是最终判据。
4. **系统字号缩放**：用户改大系统字号时缎带与面板文字同步放大（sp 语义正确），
   但缎带 DEBUG 可能超带子长。缓解：§6 的缎带版两步规则（14sp → 12sp 再量）；
   面板由 §5.3 的 fit 规则兜底。
5. **展开态跨重建的行为变化**（§12 的 V-DBG-6）：展开标志回 DEX 字段后，
   旋转导致 activity 重建时 `__td_dbg_expanded` 归零、面板收起——
   **与补充稿 §5.1 的 native 持久态不同，回 Dialog 版的行为**。
   本稿定为可接受（调试工具的展开态不跨重建是 Dialog 版的原行为）；
   若用户要求跨重建仍展开，setup 时调 `nativeOnDebugIsExpanded` 读回
   native 态（即保留该 native 方法，须用户点头——见 §14 未决点 R5）。
6. **主机失去字形验证能力**（§8.1）：这是本轮最大的验证降级——主机从此
   不能验证“字画得对不对”，只能验证“绘制代码长对样子”。缓解：结构断言
   H-1–H-3 + fit 规则的结构保证 + 真机截图人眼确认；V-DBG-1/V-DBG-3 的
   截图判据须逐字核对（DEBUG 全文、标题/LIVE 间隙、卡值可读）。
7. **删除面大**（§11）：删文件 + 删 20 个函数 + 删状态与符号——须逐项 grep
   核对无残留引用（字形表、`td_dbg_*`、`ANativeWindow_fromSurface` 的
   缎带外引用）；误删主窗口路径的符号即启动崩溃（D-INT-111/113 同款教训：
   删前 grep、删后编译 + 全量 + dexdump 三重核对）。

---

## §14 不做清单（明确排除）

| 排除项 | 原因 / 去向 |
|---|---|
| FreeType / stb_truetype / 读字体文件 / 带字体资源进 APK | 用户立规矩：字体自研、不带许可；系统字体是设备自带，不进包（§3.5） |
| 缎带改 TextView 叠加层 | SurfaceView + Canvas 结构不变，只换光栅化器；TextView 层是另一套架构（布局、显隐、触摸全要重做），不在本轮 |
| JNI + Canvas（选项 (b)） | 混合层，多一层转发、零收益（§3.3、§3.4）；若 (a) 实施遇阻，再议 |
| AChoreographer 做 FPS 采样 | 采样器不动（补充稿 §7 的备选已否决）；`doFrame` 只换推送口 |
| Native 截获点按 | 缎带点按仍走 DEX `onClick`（D-INT-115 已通）；不碰 dispatch 热路径 |
| `String.format` 之外的日志通道 | 诊断行走 `nativeOnDebugLog` 转发 `td_log`（§7）；不走 `android.util.Log`、不在 DEX 侧重写文件日志 |
| 正式版带缎带 | 正式版不生成标识（用户 2026-12-05 定；§9） |
| 中文缎带文字 | 全部文字仍是 ASCII（DEBUG / TieDirect Performance / LIVE / 卡片文案），无中文需求 |
| 跨重建展开态持久（native 态） | 回 Dialog 版行为（§13 风险 5）；若用户要求，另行拍板（未决点 R5） |

---

## 附录：现状核查出处（本稿引用的原文位置）

- 用户决定：2026-12-09 09:09（D-INT-115 真机确认“现在可以了”）、09:10
  （改用系统字体，不用像素字体；“直接用系统字体就行了”）。
- 补充稿：`stage4/STAGE4-DBG-SURFACE-DESIGN.md` §1.1（视觉口径）、§3
  （SurfaceView 放置）、§5（生命周期与状态归属）、§6（位图字体）、§7
  （FPS 采样）、§12（V-DBG-1–V-DBG-10）；决策
  `stage4/DBG-SURFACE-DECISIONS.md` S4-DBG-N1–N3、S4-DBG-1–S4-DBG-11。
- 位图字体与绘制：`src/runtime/td_dbg_font.h` / `td_dbg_font.c`（98 行）；
  `src/runtime/td_runtime.c:2106–2560`（badge 状态、绘制函数、7 个 native 入口、
  `kActivityNatives` 表 `:2790–2800`）、`:169–171`（ANativeWindow 弱符号）、
  `:299–320`（`td_log` 双写：logcat + 测试日志文件）、`:5633`
  （`td_on_destroy` 缎带兜底）。
- DEX 模板：`src/backend-dex/carrier_templates.cpp:1313`（`setupDebugSurface`，
  165 码元）、`:1348`（`density` 字段读）、`:1479`（`build_debug_on_click`）、
  `:1655`（`build_debug_do_frame`）、`:2935–2938`（7 个 native 声明）。
- 主机测试：`tests/runtime/test_runtime.c`（位图黄金测试、`td_dbg_test_reset`）。
- 测试说明：`stage3/W12-TEST-INSTRUCTIONS.md`（V-DBG 一节、D-INT-115 注记第 35 行起；
  V-DBG-3 的诊断行判据与 V-DBG-4 的 `dbg fps` 行判据见该文件）。
- 真机证据：log `~/workspace/user/files/test-log_174_3bx0.txt`、截图
  `~/workspace/user/files/1000544109_175_sbuj.jpg`（2026-12-09 09:09，
  面板标题与 LIVE 重叠可见）。
