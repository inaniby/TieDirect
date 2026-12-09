# Debug 缎带系统字体决策清单

> **状态**：待用户拍板。对应设计稿 `stage4/STAGE4-DBG-SYSTEMFONT-DESIGN.md`。
> 分支 `stage4-carrier-fix`（尖 `2463ec0`，未合入未推送）；基底 main `0693d69`。
> **只写设计文档，不动代码、不跑套件、不打新包、不合入、不推送。**
> 版本号仍是 `0.0.1-dev`。

---

## 第一部分：已定事项（S4-SF-N1–N3，用户决定）

| # | 事项 | 决定 | 来源 |
|---|---|---|---|
| S4-SF-N1 | 路线 | **改用系统字体，不用像素字体**：缎带与面板文字由 Android 系统字体（`Typeface.DEFAULT`）光栅化；内嵌手绘 ASCII 位图字体退役 | 用户 2026-12-09 09:10 定（“直接用系统字体就行了”） |
| S4-SF-N2 | 视觉口径 | **只换字体渲染方式**：缎带 86×86dp、+45°、RGB (155,38,52)、白字 DEBUG 14sp；面板 288×208dp、标题 `TieDirect Performance` + `LIVE`、FPS/FRAME/BLIT/CMDS 四卡、脚注 `Blit --% / <W> x <H>`——尺寸、颜色、角度、文案、布局数值全不变 | 用户 2026-12-09 09:10 定（口径不变，只换字体） |
| S4-SF-N3 | 附带缺陷 | **面板标题与 LIVE 重叠一并修**：09:09 截图可见标题压住 LIVE；换字体时以量宽 + 右对齐 + 缩字/截断规则保证不重叠 | 用户 2026-12-09 09:10 定（换字体时一并修） |

---

## 第二部分：待拍板事项（S4-SF-1–S4-SF-11）

> 每项格式：**现状** → **选项** → **推荐** → **理由** → **影响面** → **已定**。
> “已定”栏空着，等用户批。

### S4-SF-1：渲染路径

- **现状**：运行时无字体光栅化能力，文字是内嵌位图字体经 native 像素写进
  `ANativeWindow` 缓冲；FPS 值在 DEX（`doFrame`），绘制在 native，
  中间隔 7 个 native 方法。
- **选项**：
  - (a) DEX 侧 Canvas/Paint 直接画：模板新增 `drawDebugRibbon` / `drawDebugPanel`
    两个方法 + 8 支 Paint 字段；`lockCanvas` → `drawRect` / `drawText` →
    `unlockCanvasAndPost`；native 缎带通路整段删除；
  - (b) native 经 JNI 调 Canvas 画：native 保留绘制编排与状态，绘制入口内经 JNI
    调 `Surface.lockCanvas` → `Canvas.drawRect` / `drawText` →
    `unlockCanvasAndPost`；7 个 native 方法保留。
- **推荐**：**(a) DEX 侧 Canvas/Paint 直接画**。
- **理由**：`lockCanvas` / `Paint` 本来就是 Java 侧 API，在 Java 侧调它不需要
  任何桥接；(b) 只是把同一串调用搬到 native 再经 JNI 发回去，多一层转发、
  零收益。(a) 删掉字形表、像素绘制、badge 状态、7 个 native 方法、
  ANativeWindow 缎带引用；(b) 全部保留并追加 JNI 生命周期（全局引用、
  逐调用异常检查）。FPS 值本来就在 DEX，(a) 不产生跨层往返。验证路径上
  (a) 走模板结构断言 + dexdump + 真机截图（D-INT-111/112/113/115 走通的路），
  (b) 的 JNI 层没有同等成熟的验证路径（host 的 JNI 是假表，
  D-INT-45/46/47 的教训）。(b) 唯一的测试优势（主机可跑布局单测）是假优势：
  桩 metrics 不是 Roboto，字形判据在两种路线下都是真机截图。
- **影响面**：(a) DEX 新增约 300–500 码元 + 约 20 个方法引用，运行时删
  20 个函数 + 1 个状态结构 + 7 个 native 方法；(b) DEX 几乎不动，运行时
  绘制函数改写为 JNI 调用序列 + 全局引用生命周期。
- **已定**：

### S4-SF-2：字体与字重

- **现状**：位图字体全文字假粗体（D-INT-114 的 `bold_row`，全部文字同款）。
- **选项**：
  - (a) `Typeface.DEFAULT`；DEBUG / 标题 / LIVE / 卡值用 `DEFAULT_BOLD`，
    卡标签 / 卡说明 / 脚注用常规体；全部 `setAntiAlias(true)`；
  - (b) 全部常规体（`DEFAULT`），不开粗体；
  - (c) 全部粗体（`DEFAULT_BOLD`）。
- **推荐**：**(a) 展示型文字加粗、说明文字常规**。
- **理由**：(b) 会比用户已接受的假粗体版显瘦，有“又变细了”的回退感；
  (c) 的 10sp 说明文字全粗会糊；(a) 与位图版的视觉权重对应
  （缎带/标题/主读数粗、说明文字细），且 9sp 的 LIVE 加粗保可读。
  抗锯齿是系统字体的意义所在，不开等于自废武功。
- **影响面**：8 支 Paint 的 `setTypeface` / `setAntiAlias` 参数；
  真机截图人眼确认字重（V-DBG-1/V-DBG-3）。
- **已定**：

### S4-SF-3：字号单位

- **现状**：`setupDebugSurface` 只读 `DisplayMetrics.density` 存
  `__td_dbg_density`；位图字号按 `sp × density` 取整数倍缩放。
- **选项**：
  - (a) 文字 sp 经 `scaledDensity`、几何 dp 经 `density`；setup 同读两值
    （新增 `__td_dbg_scaled_density` 字段）；
  - (b) 文字与几何全经 `density`（与现在同款，不读 `scaledDensity`）。
- **推荐**：**(a) 文字走 `scaledDensity`**。
- **理由**：sp 的正确语义就是跟随系统字号缩放（无障碍）；用户未改系统字号时
  `scaledDensity == density`，行为与现在一致，零回归；用户改大字号时
  文字放大是期望行为，且 §5.3 的 fit 规则与 §6 的缎带两步规则兜底
  （放不下缩字/截断）。(b) 在用户改大字号后文字不跟随，是 sp 用错单位。
- **影响面**：setup 多读一个字段、多一个 F 字段；绘制方法读该字段算字号。
- **已定**：

### S4-SF-4：缎带 45° 旋转文字的 Canvas 画法

- **现状**：位图文字逐像素 Q16.16 整数旋转进带子，中心 (43dp, 43dp)。
- **选项**：
  - (a) `canvas.save()` → `canvas.rotate(45, cx, cy)` → `drawRect(带子)` →
    `drawText("DEBUG", x, baselineY)` → `canvas.restore()`；x =
    `cx - measureText("DEBUG") / 2`，基线 y =
    `cy - (ascent + descent) / 2`（FontMetrics 居中）；
  - (b) 不旋转 canvas，逐字算旋转后坐标画（位图版思路的 Canvas 翻版）。
- **推荐**：**(a) 旋转 canvas 后画**。
- **理由**：(a) 是 Canvas 的标准用法，一行 `rotate` 解决方向与居中，
  带子与文字共用同一旋转帧（与位图版“共用同一个旋转变换”同款口径）；
  (b) 是手算旋转的重复劳动，且 `drawText` 的基线语义在手算坐标下更易错。
  (a) 的唯一易错点是 `drawText` 的 y 是基线不是顶——设计稿 §4 已写死公式，
  模板测试钉 `rotate` 常量 45.0f 与 `drawText` 调用。
- **影响面**：`drawDebugRibbon` 方法体；主机结构断言 H-2；
  真机截图确认方向下行 `\` 与全文居中。
- **已定**：

### S4-SF-5：面板重绘范围

- **现状**：面板展开且 1 秒 FPS 推送到时，native 全重绘面板像素帧。
- **选项**：
  - (a) 每秒全重绘（背景 + 头 + 4 卡 + 脚注，整块一次画完）；
  - (b) 只重绘文字层（另建 Bitmap 图层、记脏区，只画变化的文字）。
- **推荐**：**(a) 每秒全重绘**。
- **理由**：面板约 0.6M 像素 + 约 20 次绘制调用，1 秒一次远 < 1ms；
  (b) 只省一次全画的零头，却多一层图层生命周期与脏区 bookkeeping，
  且 Canvas 没有“只重绘文字”的廉价原语（文字下是卡底色，重画文字须先
  重画底色——等于全重绘）。
- **影响面**：`drawDebugPanel` 方法体（全画）；`doFrame` 推送口目标改
  `drawDebugPanel(fps, frame_max_last)`。
- **已定**：

### S4-SF-6：标题与 LIVE 不重叠的规则

- **现状**：标题从固定 x 起画、不量宽；LIVE 固定右对齐；标题过宽即重叠
  （09:09 截图：标题 1008px 压住 767px 起的 LIVE）。
- **选项**：
  - (a) 量宽 + 右对齐 + 兜底：每次绘制 `measureText` 量标题与 LIVE；
    LIVE 右对齐不动；`titleX + titleW + gap <= liveX` 即画；否则标题
    14sp → 12sp 再量；仍放不下截断标题补 `…`；永不移动 LIVE；
  - (b) 只量宽、不兜底（放不下时仍重叠，靠“系统字体下自然 fits”赌）。
- **推荐**：**(a) 量宽 + 缩字/截断兜底**。
- **理由**：系统字体下本机量算余量约 200px（标题止约 568px、LIVE 起
  ≥ 767px），步骤 1 即通过——兜底平时不触发；但密度、系统字号、OEM 字体
  三者任一变化都可能吃掉余量，(b) 是把“不重叠”寄托在运气上。
  (a) 的规则只认实测宽度，与密度/字号/字体无关，任何设备都不重叠。
- **影响面**：`drawDebugPanel` 的头绘制段（量宽 + 比较 + 分支 + 截断）；
  主机结构断言 H-3（`measureText` 在 LIVE 的 `drawText` 之前、比较 + 分支存在）；
  V-DBG-3 判据加“标题与 LIVE 不重叠”。
- **已定**：

### S4-SF-7：展开标志归属

- **现状**：展开标志在 native badge 状态（`g_td_dbg.expanded`），DEX 侧无字段
  （补充稿 S4-DBG-7：native 是唯一事实来源，旋转后 activity 重建仍展开）。
- **选项**：
  - (a) 回 DEX 字段 `__td_dbg_expanded`（恢复该字段；`onClick` 翻转字段、
    setup 读字段设面板初态；7 个 native 方法中的 Toggle/IsExpanded 随之删除）；
  - (b) 保留 native 态（`nativeOnDebugToggle` / `nativeOnDebugIsExpanded` 不删，
    其余 5 个删除；展开态跨重建仍保持）。
- **推荐**：**(a) 回 DEX 字段**。
- **理由**：绘制全在 DEX 后，展开标志的唯一读写者只剩 `onClick` 与 setup——
  放 native 须为两个读写保留两个 native 方法，是“为状态保留通道”的
  假复用；(a) 删除最彻底。(a) 的行为变化是旋转后 activity 重建、
  面板收起（字段归零）——**回 Dialog 版的原行为**，不是新行为；
  补充稿的 native 持久态是 SurfaceView 版引入的变化，本稿随绘制搬家
  一并回退。若用户要求跨重建仍展开，setup 时调 `nativeOnDebugIsExpanded`
  读回 native 态（保留该方法，另行拍板，见设计稿 §13 风险 5）。
- **影响面**：字段恢复 1 个；`onClick` / setup 换体；V-DBG-6 的判据
  （旋转后面板收起是预期行为，须写进测试说明，不得误判）。
- **已定**：

### S4-SF-8：诊断日志行保留

- **现状**：5 行诊断行由 native `td_log` 发出，同时写 logcat（tag `TieDirect`）
  和测试日志文件（用户上传的 `test-log_*.txt`）；DEX 侧今天没有任何日志入口。
- **选项**：
  - (a) 保留一个 native 方法 `nativeOnDebugLog(String)` 转发 `td_log`，
    格式串与 tag 原样；DEX 侧在 surface 回调 / `onClick` / `doFrame` 的
    相应位置调它（字符串 DEX 侧 `String.format` 拼好再传）；
  - (b) 改走 `android.util.Log`（只进 logcat）；
  - (c) 在 DEX 侧重写文件日志（把 `td_log_file_write` 的逻辑在 emitted DEX 里
    再实现一遍）。
- **推荐**：**(a) 一个 native 日志转发方法**。
- **理由**：(b) 断测试日志文件——用户的诊断工作流（上传 test-log.txt）
  即断裂，V-DBG-3/V-DBG-4 的“抓 log”判据无从执行；(c) 是重复造轮子，
  且与 native 的文件锁竞态；(a) 只留一个转发方法（不画、不存状态），
  格式串与 tag 逐字相同，判定树零变化。
- **影响面**：`kActivityNatives` 表留 1 项；模板新增 `String.format` 调用；
  主机结构断言 H-5（格式串逐字在 DEX 里）。
- **已定**：

### S4-SF-9：主机黄金测试替代方案

- **现状**：主机黄金测试调像素绘制函数往离屏 buffer 画帧，断言红/白像素分箱
  （五字母 D/E/B/U/G）、斜率、FNV 哈希、正式版 buffer 全零。
- **选项**：
  - (a) 像素断言退役，改结构断言 + 绘制调用断言（H-1–H-7：方法/字段存在、
    绘制调用序列、fit 规则分支、旧 native 方法缺失、格式串逐字、正式版断言、
    负面对照）；字形正确性只由真机截图判定；
  - (b) 主机装第三方字体光栅化（如 DejaVu + FreeType）继续画像素 golden。
- **推荐**：**(a) 结构断言 + 真机截图**。
- **理由**：主机没有 Roboto，(b) 画出的字形与设备不同——主机 golden
  是假 golden（与“主机绿、真机错”同款盲区），且引第三方字体库违背
  “不带许可”的立规矩。(a) 诚实说明主机失去字形验证能力，补偿是结构断言
  （保证绘制代码长对样子）+ 真机截图（字形唯一判据）。
- **影响面**：`tests/runtime/` 的位图黄金测试删除；`tests/dex/` 新增结构断言；
  e2e pin 重钉；全量计数分开报（新增与退役分开）。
- **已定**：

### S4-SF-10：删除范围

- **现状**：字形表（`td_dbg_font.h` / `.c`，98 行）+ 像素绘制函数 11 个 +
  badge 状态 `TdDbgState` + 7 个 native 方法 + ANativeWindow 缎带引用
  （弱符号声明 `:169–171`）+ `td_on_destroy` 缎带兜底。
- **选项**：
  - (a) 全删（只留 `nativeOnDebugLog` 转发 + dispatch 探针 + `td_log` 本身）；
  - (b) 留着不用（删调用、留代码，防以后回退）。
- **推荐**：**(a) 全删**。
- **理由**：(b) 的死代码迟早被误用（D-INT-112 的桩表教训：声明与实现
  对不上号就是崩溃的来源）；(a) 的删除须逐项 grep 核对无残留引用
  （实施验收：字形表、`td_dbg_*`、`ANativeWindow_fromSurface` 的缎带外引用
  为零；主窗口路径用直接传入的 `ANativeWindow*`，不受影响）。
- **影响面**：删 2 个文件 + 约 20 个函数 + 1 个状态结构 + 7 个 native 方法；
  `tests/runtime/` 的黄金测试随之删除（S4-SF-9）。
- **已定**：

### S4-SF-11：实施顺序与验证

- **现状**：D-INT-115 尖 `2463ec0`（分发 `if-eqz` + 缎带中心回正 + 探针），
  全量 9449/9449；V-DBG-1–V-DBG-10 的口径在测试说明里（dint115 包）。
- **选项**：
  - (a) SF-1（DEX）→ SF-2（运行时）→ SF-3（主机测试）→ SF-4
    （真机验 V-DBG-1–V-DBG-10，与 CF-5 同轮）→ SF-5 合入（并入 CF-7，
    等用户点头）；
  - (b) 先做运行时删除、再做 DEX（顺序倒置）。
- **推荐**：**(a) DEX 先、运行时后、同轮真机验**。
- **理由**：(a) 先把新绘制长出来、旧绘制再删，中间态可编译、可测；
  (b) 先删旧绘制即断缎带，中间态无缎带可验。SF-1 与 SF-2 可并行
  （只在 `nativeOnDebugLog` 的签名处对齐，签名以设计稿 §7 为准、先定死）。
  每项单独提交（协程 C0–C15 的惯例）；SF-4 的 V-DBG-3 加“标题与 LIVE
  不重叠”判据，V-DBG-6 注明旋转后面板收起是预期行为。
- **影响面**：工作分解见设计稿 §12.2；测试说明 V-DBG 一节更新与包表换新包。
- **已定**：

---

## 附录：已定事项与待拍板事项的对应

| 已定（用户） | 待拍板（本清单） |
|---|---|
| S4-SF-N1：改用系统字体 | S4-SF-1（渲染路径）、S4-SF-2（字体与字重）、S4-SF-3（字号单位） |
| S4-SF-N2：视觉口径不变 | S4-SF-4（缎带旋转文字）、S4-SF-5（面板重绘范围）、S4-SF-11（实施顺序与验证） |
| S4-SF-N3：标题/LIVE 重叠一并修 | S4-SF-6（不重叠规则） |
| —（绘制搬家是 N1 的必然推论） | S4-SF-7（展开标志归属）、S4-SF-8（诊断日志行）、S4-SF-9（主机黄金测试）、S4-SF-10（删除范围） |

**计数核对**：已定 3 条（S4-SF-N1–N3）+ 待批 11 条（S4-SF-1–S4-SF-11）。
