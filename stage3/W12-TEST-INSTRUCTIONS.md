# W12 真机测试说明（第 3 段 V8–V19）

> 给真机测试用：每项写清测什么功能、怎么操作、看到什么算过。
> 包以 SHA 为准，不要只凭文件名认包（同名包有多个版本）。
> 机型：NX789J、Android 16。
>
> **W12 最终结论（2026-12-05 20:28）：V8–V19 全部通过**（V8/V9 于 D-INT-94 安卓窗口包
> SHA `292bbb28…` 上已过；V10–V17、V19 早已过；V18 此机不可测已关闭）。
> 安卓原生窗口复测（2026-12-05 20:31，同批包 SHA `b71895a5…`）仍不能渲染，
> 未修，见报告已知遗留。用户 2026-12-05 20:34 已批合入主线（W13）。
> 本文件保留为 W12 真机过程记录；下表已更新为最终包。
> D-INT-96 debug 标识崩溃修复（2026-12-05）：D-INT-95 debug 包启动即崩（VerifyError，onCreate 用
> invoke-virtual 调私有方法 addDebugBadge）；D-INT-96 已修为 invoke-direct，校验器新增校验项 142。
> D-INT-96 包（SHA `4ca7cc13…`）已不崩溃，但用户 2026-12-05 23:10 回传截图：右上角 `debug` 标识看不见
> （疑似被系统标题栏盖住，D-INT-94 只把 WebView 按 insets 下移、没动徽章）。
> D-INT-97 debug 标识重做（2026-12-05）：斜向红缎带 + 点按展开指标面板（用户 2026-12-05 22:29 定，
> 完整照搬 HuxerUI/AsterUI 的 DebugRibbon + DebugPanel）；缎带按 WindowInsets（statusBars + captionBar）
> 下移，不再被标题栏盖住。新 debug 包待真机复验，见下表与 D-INT-97 节。
> D-INT-98 debug 包启动崩溃修复（2026-12-06）：D-INT-97 debug 包启动即崩（VerifyError，addDebugBadge
> 字段初始化段 const-wide/16 置 v2-v3 为长整对后、int 字段 iput 直接复用 v2，ART 认 v2 为 wide 低半部）；
> D-INT-98 已修为 wide 加载后以 const/4 重载 v2，校验器新增校验项 143（寄存器宽窄类型跟踪）。用户
> 2026-12-06 07:52 回传截图确认：不再崩溃，斜向红缎带 + 白字 `DEBUG` 已出来，但缎带从标题栏下方
> 开始（D-INT-97 按 WindowInsets 下移了标题栏高度），跟 HuxerUI/AsterUI（缎带在屏幕最顶端）不一样。
> D-INT-98 包 SHA `2a479e2d…` 已由 D-INT-99 接手，勿再测。
> D-INT-99 debug 缎带改到最顶层（2026-12-06）：缎带与面板改走两个透明 Dialog 窗（独立 Window，
> z-order 在 Activity 窗口之上，盖在标题栏之上），不再按 WindowInsets 下移；Dialog 不需要悬浮窗权限
> （`SYSTEM_ALERT_WINDOW` 不用授权、清单不加）；Activity onDestroy 时 dismiss 两窗（防漏窗）。新 debug 包
> SHA `cb499bcd…`，见下表与 D-INT-99 节；D-INT-98 包 `2a479e2d…` 已作废，勿再测。
> D-INT-100 `@指代类` 分隔符改 `.`（2026-12-06，第 4 阶段第一件）：`@指代类("android/webkit/WebView")`
> 改为 `@指代类("android.webkit.WebView")`；`/` 形态不再接受（源码报 TD-F-313、`.d.t` 报 DT-233）。
> webview-demo 正式版重打与 D-INT-94 包逐字节同（SHA `292bbb28…`），**无真机可见变化、不用重测**。
> D-INT-113 统一 SurfaceView 缎带启动崩溃修复（2026-12-08）：(b) 轮 7 包启动即崩（`NoSuchMethodError: No virtual method setFormat(I)V in class Landroid/view/SurfaceView`——`setupDebugSurface` 把 `setFormat` 调在了 `SurfaceView` 上，`SurfaceView` 无此方法，须调 `getHolder()` 返回的 `SurfaceHolder`）；修法只改 DEX 发射，7 包已在 `~/workspace/carrier-fix-b/dint113/` 重打（新 SHA 见下表），旧 (b) 包 `1afe9d56…` / `08f686cb…` / `3f938744…` / `a3831ecb…` / `05553da4…` / `8830ef8e…` 已作废，勿再测；keytouch 包无 `classes.dex`、重打后与旧包逐字节一致（SHA 仍 `8e953a12…`），仍以 dint113 目录新包为准。V-B/V-DBG 判定口径不变，只换包。
> D-INT-114 缎带三修 + 点按路径判定 (c)（2026-12-09）：(1) 字体——渲染器侧假粗体 + 缎带 `DEBUG` 11sp → 14sp，字形表未动，真机截图字可认为准；(2) 截断——缎带 translationY 改为状态栏高 + 34.4dp，带顶恰落状态栏下沿，整条斜带 + `DEBUG` 全文落在状态栏下方可见区；(3) 颜色——`TD_DBG_RGBA` 按小端 RGBA_8888 缓冲字节序组值，缎带在真机上呈暗红 (155,38,52)，主机黄金测试改按 SurfaceFlinger 读法断言通道顺序并加互换负面对照；7 包已在 `~/workspace/carrier-fix-b/dint114/` 重打（新 SHA 见下表），dint113 包 `8ee5b6e5…` / `172af963…` / `522777cc…` / `f8573a6b…` / `24336eb3…` / `c3b69b49…` 已作废，勿再测；keytouch 包本轮 SHA 变了（`442a08b6…`，字节数同为 155,765——`td_runtime.c` 缎带改动被链接进了无 DEX 的 .so，致后续代码移位，见 DEVIATIONS D-INT-114），以 dint114 目录新包为准。(4) 点按路径——D-INT-114 轮的判定 (c) 有误，补轮已订正（见 DEVIATIONS D-INT-114 补轮订正）：修法轮把 `dispatchTouchEvent` 的 `if-nez` 分支极性读反了；主代理复核 dint113 / dint114 两包 dexdump，真实语义仍是原设计 §4.3——native 返回 0（无 .t 处理块）→ 跳过 super，非零（有处理块）→ 调 super，(c) 所称“三种点按永不进 View 树”不成立；此前 D-INT-107 摘要口径与 R7 推理本来就是对的，不用改。点缎带不展板的原因仍未决（接线与 toggle 已证无误），补轮已加诊断打点（`dbg onclick` / `dbg surface created|changed|destroyed` 行，见 V-DBG-3），一次点按即可判定是 onClick 未触发还是面板 surface 未绘制；V-B1 的“页面响应”部分与 V-DBG-3 均可达。**注意**：dispatch 行只证 .t 收到了事件，不证 View 收到了点按，不得以 dispatch 行代判页面响应（log 169/170 的“点链接切静态页”实为 D-INT-87 的 5 秒定时器，见 V-B1）。(5) 演示主页加 80 行编号行（滚动行 1–80），文档高目标 ≥ 2000px，滑动可见；度量上报行数值会变（只作信息、不作判定口径），V8/V9 判定不受影响。V-DBG-1 的“缎带红 > 100 px、方向下行”判定口径保留；V-B1 的 MOVE 仍须一次滑动才算过。
> D-INT-114 补轮（2026-12-09）：(c) 判定有误已订正（见 DEVIATIONS D-INT-114 补轮订正；真实语义仍是原设计 §4.3——native 返回 0 → 跳过 super，非零 → 调 super）；诊断打点——`td_dbg_toggle` 打 `dbg onclick toggle expanded=<0|1>` 行、面板/缎带 surface 创建/改变/销毁打 `dbg surface created|changed|destroyed kind=<0 缎带|1 面板>` 行，一次缎带区点按即可判定是 onClick 未触发还是面板 surface 未绘制（见 V-DBG-3）；7 包已在 `~/workspace/carrier-fix-b/dint114b/` 重打（新 SHA 见下表），dint114 旧包 `8cf939d5…` / `442a08b6…` / `9356952d…` / `b0e0cc62…` / `319bfa77…` / `eee0cd32…` / `4df82470…` 已作废，勿再测；全量 9393/9393、0 失败。
> D-INT-115（2026-12-09）：**订正——D-INT-114 补轮的推翻是错的，(c) 是对的**。补轮称“`if-nez` 的分支条件是 v2 == 0”，该前提为假：DEX 规则是 `if-nez`（0x39）在 v2 != 0 时分支、`if-eqz`（0x38）才在 v2 == 0 时分支；dint114b 包 dexdump 自解 `0006: if-nez v2, 000c`、目标 000c 是 return——shipped 代码真实语义是 native 返回非零（有 .t 处理块）→ 跳过 super、直接返回 1，返回 0（无处理块）→ 落下调 super，与设计稿 §4.3 / S4-CF-N5 / R7 的契约（0 → 跳过 super，非零 → 调 super）正好相反。**这就是点按不到 onClick 与滑动失效的真正原因**：webview-demo 按 R7 同时订阅 DOWN/MOVE/UP 时，三种点按全被拦在 View 树之外，缎带收不到点按、WebView 也收不到点按（log 172 的缎带点按、log 173 的滑动均属此）；设计稿 §4.3 的语义表述本来就是对的，错的是代码里的操作码。本轮修法只改代码合契约（`if-nez` → `if-eqz`），契约本身不动；设计稿 §4.3 的代码引用与 `CARRIER-DECISIONS.md` S4-CF-4 括号注随之订正（只改操作码引用）。其余修法：(1) 缎带全文被裁——带子+文字中心定在 surface 局部 (34dp, 8dp)，离顶仅 8dp，104dp 带子斜伸 37dp、“DE”上端伸至约 -14dp，超出 surface 顶被裁；修法为中心放回 surface 正中 (43dp, 43dp)、框子 translation 改为 (+13dp, -13dp) 对准既定缎带中心 (W-30dp, 30dp)，带顶 -12.4dp 由屏幕角裁（与 HuxerUI 一致）、文字全文在屏内；主机黄金测试加五字母分箱断言（D/E/B/U/G 均须 > 0，“DE”被裁即失败），新黄金数红 9422、白 3167、FNV `3b63c7a0b9675861`；(2) 潜伏 `_sv` NPE——`__td_dbg_ribbon_sv` / `__td_dbg_panel_sv` 只声明未写，onClick 读 panel_sv 得 null 即 NPE，修法为 setup 时存两字段；(3) 探针——`dispatchTouchEvent` 在 return 前调 `nativeOnDebugDispatchProbe`，只记 DOWN/UP，日志行 `dbg dispatch action=%d (%d, %d) super=%d ribbon=screen(%d,%d) %dx%d clickable=%d pressed=%d vis=%d`（见 V-DBG-3）；主页 JS 加 `滚动Y=` / `轮询滚动Y=` 上报（见 V-B1）；(4) 探针正式版泄漏补——首版打包实测正式版 DEX 漏 1 条 `nativeOnDebugDispatchProbe`（V-DBG-8 要求 0 条），修法为探针只在 debug 构建时加，正式版 dispatch 回 13 码元、strings 回 0 条。7 包已在 `~/workspace/carrier-fix-b/dint115/` 重打（新 SHA 见下表），dint114b 旧包 `2988cc04…` / `37091431…` / `ed27ce55…` / `45bd23e0…` / `8b892bfc…` / `a18ee0c3…` / `0393043c…` 已作废，勿再测；debug 5 包与首版 dint115 打包逐字节同（探针门控补只改正式版），正式版 2 包新 SHA `55d513f8…` / `72cedcd7…`；全量 9449/9449、0 失败（干净重跑，e2e pin 687/658 → 705/664）。
> S4-SF 系统字体轮（2026-12-09）：缎带与面板文字改用系统字体（Typeface.DEFAULT），不用像素（位图）字体——DEX 侧 Canvas/Paint 直接画（设计稿 `stage4/STAGE4-DBG-SYSTEMFONT-DESIGN.md`）；位图字形表、像素绘制、badge 状态、7 个旧 debug native 方法、ANativeWindow 缎带引用全删，只留一个 native 方法 `nativeOnDebugLog(String)` 转发 `td_log`（5 行诊断行格式串与 tag 逐字不变）；主机位图黄金测试退役（主机无 Roboto，像素 golden 是假 golden），改结构断言 + 绘制调用断言（H-1–H-7，含负面对照：dint115 旧 DEX 跑新检查失败）；视觉口径不变（缎带 86×86dp、+45°、RGB (155,38,52)、白字 DEBUG 14sp；面板 288×208dp、标题 + LIVE、四卡、脚注）；附带修面板标题与 LIVE 重叠（量宽 + 右对齐 + 缩字/截断硬规则，任何密度与字号下都不重叠）；展开标志回 DEX 字段 `__td_dbg_expanded`——**旋转后 activity 重建、面板收起**（回 Dialog 版原行为，V-DBG-6 判据已改）；字形正确性只由真机截图判定。7 包已在 `~/workspace/carrier-fix-b/sf1/` 重打（新 SHA 见下表），dint115 旧包 `66aced0a…` / `f34e6fca…` / `b98323bb…` / `9fbb1978…` / `e3fabef3…` / `55d513f8…` / `72cedcd7…` 已作废，勿再测；DEX 全量 4380/4380、运行时 2445/2445，0 失败；dexdump 实核：dispatch `if-eqz v2`（0x38）未动、`SurfaceHolder.setFormat` 2 处、`SurfaceView.setFormat` 0 处、正式版 DEX 含 debug 的串 0 条；H-7 负面对照：dint115 旧 DEX 有 7 个旧 native、无 draw 方法，新 DEX 有 drawDebugRibbon/drawDebugPanel + nativeOnDebugLog、无旧 native。
> D-INT-117 drawDebugPanel 寄存器错传修复（2026-12-09）：dint116 包启动仍崩（`VerifyError: drawDebugPanel [0x116] register v14 has type Float but expected Integer`——发射器把 float 临时寄存器 v14 传给了 `Integer.toString`，应传 FPS 参数 v30；与 D-INT-116 的 v3 合并类型冲突是另一类错）；全方法审计又发现 4 处潜伏点：0x17d/0x18d `Integer.valueOf(v15)`（v15 是 float，应传 v31 frame_max_last）、0x297/0x29e `aput-object` 索引 v24（float，应传 v8）、0296 脚注第一格索引值错（应为 0、实发 1）；根因是 4 位位域静默截断（≥16 的寄存器被截成低 4 位：30→v14、31→v15、24→v8），校验器新增校验项 146（invoke 实参 int/float/引用类型核对 + 最小堆工作表，首错即最低地址；负对照：dint116 旧 DEX 首错正指 0x116，逐处恢复后首错依次推进 0x17d→0x18d→0x297→0x29e→通过）；4 包已在 `~/workspace/carrier-fix-b/dint117/` 重打（新 SHA 见下表），dint116 包 `52fef484…` / `80db5b08…` / `676e355e…` / `346b8b61…` 已作废，勿再测；字节数与 dint116 包同（修法等码元，panel 仍 715 码元）；全量 10219/10219、0 失败（dex 4414/4414，e2e 已过）。

## 通用做法（每次测试都一样）

1. 清 log：`adb logcat -c`
2. 安装：`adb install -r stage3/<包名>.apk`（已装过则覆盖安装）
3. 启动应用
4. 抓 log：`adb logcat -d -s TieDirect > Vxx.log`（xx 换成项号，如 `V17.log`）
5. 回传：每项把 log 文件发给我；屏幕有变化的再加截图；按项说“过了 / 没过”（没过贴关键 log 行）

## 当前各包（以此为准）

| 包 | 体积 | SHA-256（前 16 位） | Android 包名 |
|---|---|---|---|
| `webview-demo.apk`（安卓窗口，D-INT-94 最终版；`stage3/webview-demo.apk` 仍是 D-INT-92 版 `da9f338e…`，以 `~/workspace/dint94/webview-demo-dint94-292bbb28.apk` 为准） | 116,829 | `292bbb28ac3dd8fe` | `com.example.webviewdemo` |
| `webview-demo-dint99-debug.apk`（D-INT-99 debug 构建，右上角斜向红缎带 + 白字 `DEBUG` 坐在屏幕最顶端、盖在标题栏之上，点缎带展开指标面板；D-INT-98 包 `2a479e2d…` 缎带从标题栏下方开始，已作废，勿再测；新包 `~/workspace/dint99/webview-demo-dint99-debug-cb499bcd.apk`） | 122,689 | `cb499bcd29865112` | `com.example.webviewdemo` |
| `webview-demo-dint99-release.apk`（D-INT-99 正式版构建，右上角无缎带；与 D-INT-94/D-INT-95/D-INT-96/D-INT-97/D-INT-98 正式版包逐字节同；`~/workspace/dint99/webview-demo-dint99-release-292bbb28.apk`） | 116,829 | `292bbb28ac3dd8fe` | `com.example.webviewdemo` |
| `webview-demo-native.apk`（安卓原生窗口，D-INT-94 同批复测包；`~/workspace/dint94/webview-demo-native-dint94-b71895a5.apk`） | 115,565 | `b71895a5a697038b` | `com.example.webviewdemo` |
| `stockview-demo.apk`（D-INT-76 对照样例，D-INT-78 加 RGBA_8888，见 `~/workspace/dint76/stock-view/`） | 20,925 | `57d49df8c13949ac` | `com.example.stockview` |
| `stockred-demo.apk`（D-INT-77 对照样例：stockview + 一次红色原生帧，见 `~/workspace/dint77/stock-red/`） | 20,924 | `eca131766151db4a` | `com.example.stockred` |
| `tts-demo.apk` | 93,342 | `bb7abe631473fd40` | `com.example.ttsdemo` |
| `overlay-demo.apk` | 85,122 | `7d2563a3e1b48d48` | `com.example.overlaydemo` |
| `permission-demo.apk` | 88,706 | `eca7f0d91e1d6b9` | `com.example.permissiondemo` |
| `code-a-demo.apk` | 93,005 | `813647706e5a4ffd` | `com.example.codeademo` |
| `res-e2e.apk` | 82,876 | `eba620d461916405` | `com.example.resapp` |
| `multidex-demo.apk` | 34,581,058 | `1fd5b24e680bbde3` | `com.example.multidexapp` |
| `recvapp.apk` | 82,715 | `1636476810feaf9a` | `com.example.recvapp` |
| `actresult-demo.apk` | 88,588 | `49b66126d00d290a` | `com.example.actresultapp` |
| `keytouch-demo.apk` | 88,557 | `2d8b617a7471c8f1` | `com.example.keytouch` |
| `coro-demo-dint104-95cd1a8c.apk`（第 4 阶段协程演示，D-INT-104 修后包；`~/workspace/coro-dint104/coro-demo-dint104-95cd1a8c.apk`；点按屏幕 6 次一轮：1 权限 V-C1、2 朗读 V-C6、3 循环 V-C2、4 长任务 V-C3、5 失败 V-C4、6 UI 恢复 V-C5） | 148,196 | `95cd1a8c45649a35` | `com.example.corodemo` |
| `coro-demo-voidomit-95cd1a8c.apk`（第 4 阶段 V `: 空` 可省略重打包；`~/workspace/coro-voidomit/coro-demo-voidomit-95cd1a8c.apk`；演示源码 11 处 `: 空` 全改省略形态后重打，与 D-INT-104 包**逐字节一致**，三重验证全过） | 148,196 | `95cd1a8c45649a35` | `com.example.corodemo` |
| `coro-demo-d75-4266843a.apk`（第 4 阶段协程演示，D-75 H5 重打包：V-C3/V-C6 口径收紧 + 运行时 Handler 唤醒接线；`~/workspace/coro-d75/coro-demo-d75-4266843a.apk`；与旧包 `95cd1a8c…` 不再逐字节一致，须先卸载旧包再装新包、重测 V-C3/V-C6 并回归 V-C1/V-C2/V-C4/V-C5） | 163,336 | `4266843a75e59c79` | `com.example.corodemo` |
| `d75-demo.apk`（第 4 阶段 D-75 演示，D-INT-109 修后包；`~/workspace/d75-demo-dint109/d75-demo-a0f002a7.apk`；点按屏幕 2 次一轮：1 池恢复 V-D75-2、2 TTS 到达 V-D75-3；旧包 `94109fd3…` 已作废：漏 setWebViewClient，V-D75-2 卡在“池加载”） | 163,619 | `a0f002a7a6729792` | `com.example.d75demo` |
| `coro-demo-dint103-6c9d3ff9.apk`（第 4 阶段协程演示，D-INT-103 修后包；`~/workspace/coro-dint103/coro-demo-dint103.apk/协程演示.apk`；V-C2 第 2、3 轮回归，已作废） | 146,668 | `6c9d3ff97980960b` | `com.example.corodemo` |
| `coro-demo-dint102-f876563f.apk`（第 4 阶段协程演示，D-INT-102 修后包；`~/workspace/coro-dint102/coro-demo-dint102-f876563f.apk`；V-C4 待 D-INT-103 修后复验，已作废） | 146,404 | `f876563f3e1c5b9b` | `com.example.corodemo` |
| `bridge-demo-dint105-70a5ce01.apk`（第 4 阶段事件 → 任务桥演示，D-INT-105 构建；`~/workspace/bridge-dint105/bridge-demo-dint105-70a5ce01.apk`；点按屏幕 7 次一轮：1 等按键 V-E1、2 等触摸 V-E2、3 等广播 V-E3、4 等加载 V-E4、5 取消 V-E5、6 等两次按键 V-E6、7 共存 V-E7；已作废） | 155,170 | `70a5ce01bd4d44dd` | `com.example.bridgedemo` |
| `bridge-demo-improved-a3fccb4a.apk`（第 4 阶段事件 → 任务桥演示，三件改进后包：步骤页 + 日志文件 + 广播按钮；`~/workspace/bridge-demo-improved/bridge-demo-improved-a3fccb4a.apk`；与 D-INT-105 包比：步骤页（7 步全列、当前步高亮）、日志落 `test-log.txt`、顶部蓝条点按发广播；V-E1/V-E2/V-E4/V-E5 已过、V-E3/V-E6/V-E7 待测；已作废——步骤页白屏，见 D-INT-107） | 180,146 | `a3fccb4a6a79eafb` | `com.example.bridgedemo` |
| `bridge-demo-stepsfix-225088ff.apk`（第 4 阶段事件 → 任务桥演示，D-INT-107 修后包：步骤页 data: URL 里文档部分的 # 全改 %23（末尾 #sN 锚点不动），修白屏；`~/workspace/bridge-steps-fix/bridge-demo-stepsfix-225088ff.apk`；其余同三件改进包；V-E1/V-E2/V-E4/V-E5 已过、V-E3/V-E6/V-E7 待测；已作废——蓝条被标题栏盖住致无字，见 D-INT-108） | 180,342 | `225088ffa09dded39` | `com.example.bridgedemo` |
| `bridge-demo-barfix-df54f146.apk`（第 4 阶段事件 → 任务桥演示，D-INT-108 修后包：创建完毕挂 webview-demo D-INT-94 同款 insets 监听（statusBars + captionBar → setTranslationY），WebView 下移、蓝条白字完整可见；顶栏命中区改为 顶移 <= y < 顶移 + 屏高 16%（MotionEvent y 是窗口坐标，不随下移变）；`~/workspace/bridge-barfix/bridge-demo-barfix-df54f146.apk`；其余同 D-INT-107 包；V-E1/V-E2/V-E4/V-E5 已过、V-E3/V-E6/V-E7 待测） | 181,346 | `df54f146e51c87fa` | `com.example.bridgedemo` |
| `bridge-demo-d75-1710e20f.apk`（第 4 阶段事件 → 任务桥演示，D-75 重打：源码与 D-INT-108 包一致，只换 D-75 新运行时（Handler 唤醒接线 + `task ui resume tick`）；`~/workspace/bridge-d75/bridge-demo-d75-1710e20f.apk`；供 V-E1–V-E7 在新运行时上回归；旧包 `df54f146…` 的 V-E 结论是旧运行时下的，勿再以旧包判新运行时；须先卸载旧包再装新包） | 186,018 | `1710e20fda8425d5` | `com.example.bridgedemo` |
| `bridge-demo-batch2-native-3a64bcc2.apk`（第二批小修补 bridge-demo 安卓原生窗口载体包；`~/workspace/batch2/bridge-demo-batch2-native-3a64bcc2.apk`；中文名副本 `~/workspace/batch2/bridge-native/桥接演示.apk`，字节一致；点按屏幕 8 次一轮：1–7 同 V-E1–V-E7、8 等按键后退出 V-B2-1；旧包 `1710e20f…` 的 V-E 结论是旧运行时下的，V-B2 只用本包） | 204,066 | `3a64bcc242befe18` | `com.example.bridgedemo` |
| `bridge-demo-batch2-activity-3d7b0b9e.apk`（第二批小修补 bridge-demo 安卓窗口载体包；`~/workspace/batch2/bridge-demo-batch2-activity-3d7b0b9e.apk`；中文名副本 `~/workspace/batch2/bridge-activity/桥接演示.apk`，字节一致；点按屏幕 8 次一轮：1–7 同 V-E1–V-E7、8 等按键后退出 V-B2-2；与原生包同包名，须先卸载原生包再装） | 204,994 | `3d7b0b9e507671d1` | `com.example.bridgedemo` |
| `taskgroup-demo.apk`（第 4 阶段任务组演示；`~/workspace/taskgroup-demo/任务组演示.apk`；点按屏幕 4 次一轮：1 全部完成 V-G1、2 首个失败 V-G2、3 取消全部 V-G3（两下点按：启动、再取消）、4 离开作用域 V-G4；旧包 `2751a9f5…` 已作废：V-G3 组员等网页加载，启动点按的步骤页加载会在订阅后先完成组员、取消落空，修后 V-G3 组员改等永不发送的广播；旧包 `a95fdb2b…` 已作废：D-INT-110，任务组型活动字段得悬空描述符、V-G3 启动点按 SIGABRT，修后字段类型为 J） | 177,001 | `7adf4d6f694f0c34` | `com.example.taskgroupdemo` |
| `taskgroup-demo-batch2-30e853c8.apk`（第二批小修补 taskgroup-demo 安卓窗口重打，源码不动；`~/workspace/batch2/taskgroup-demo-batch2-30e853c8.apk`；中文名副本 `~/workspace/batch2/taskgroup-activity/任务组演示.apk`，字节一致；供 V-B2-4 回归 V-G1–V-G4；旧包 `7adf4d6f…` 已由本包取代——通用规则未改任务组行为，DEX 字段 `当前组` 仍为 `J`、无 `L结绳/安卓/任务组;` 引用） | 193,901 | `30e853c817ab7469` | `com.example.taskgroupdemo` |
| `bridge-demo-dint118-native-ca8c4b38.apk`（D-INT-118 bridge-demo 安卓原生窗口重打，源码不动；`~/workspace/dint118/bridge-demo-dint118-native-ca8c4b38.apk`；中文名副本 `~/workspace/dint118/bridge-native/桥接演示.apk`，字节一致；点按 8 次一轮同 batch2 包；旧包 `3a64bcc2…` 已由本包取代——分发只看订阅，缎带点按出面板；与安卓窗口包同包名，须先卸载另一载体包再装） | 204,706 | `ca8c4b384ccd5fbd` | `com.example.bridgedemo` |
| `bridge-demo-dint118-activity-b3fc0e82.apk`（D-INT-118 bridge-demo 安卓窗口重打，源码不动；`~/workspace/dint118/bridge-demo-dint118-activity-b3fc0e82.apk`；中文名副本 `~/workspace/dint118/bridge-activity/桥接演示.apk`，字节一致；点按 8 次一轮同 batch2 包；旧包 `3d7b0b9e…` 已由本包取代——分发只看订阅，缎带点按出面板；与原生包同包名，须先卸载原生包再装） | 205,634 | `b3fc0e827b0a62c1` | `com.example.bridgedemo` |
| `taskgroup-demo-dint118-43c0d64a.apk`（D-INT-118 taskgroup-demo 安卓窗口重打，源码不动；`~/workspace/dint118/taskgroup-demo-dint118-43c0d64a.apk`；中文名副本 `~/workspace/dint118/taskgroup-activity/任务组演示.apk`，字节一致；旧包 `30e853c8…` 已由本包取代——分发只看订阅，缎带点按出面板） | 194,557 | `43c0d64a850ef841` | `com.example.taskgroupdemo` |
| `bridge-demo-dint119-native-21c3cf7e.apk`（D-INT-119 bridge-demo 安卓原生窗口重打，演示源码补 R7 触摸移动/抬起空处理块；`~/workspace/dint119/bridge-demo-dint119-native-21c3cf7e.apk`；中文名副本 `~/workspace/dint119/bridge-native/桥接演示.apk`，字节一致；点按 8 次一轮同 batch2 包；旧包 `ca8c4b38…` 已由本包取代——UP 行 super=1、缎带点按出面板；与安卓窗口包同包名，须先卸载另一载体包再装） | 205,506 | `21c3cf7e64ca22c8` | `com.example.bridgedemo` |
| `bridge-demo-dint119-activity-b7f9fac1.apk`（D-INT-119 bridge-demo 安卓窗口重打，演示源码补 R7 触摸移动/抬起空处理块；`~/workspace/dint119/bridge-demo-dint119-activity-b7f9fac1.apk`；中文名副本 `~/workspace/dint119/bridge-activity/桥接演示.apk`，字节一致；点按 8 次一轮同 batch2 包；旧包 `b3fc0e82…` 已由本包取代——UP 行 super=1、缎带点按出面板；与原生包同包名，须先卸载原生包再装） | 206,450 | `b7f9fac10a7f5978` | `com.example.bridgedemo` |
| `taskgroup-demo-dint119-b94dbafb.apk`（D-INT-119 taskgroup-demo 安卓窗口重打，演示源码补 R7 触摸移动/抬起空处理块；`~/workspace/dint119/taskgroup-demo-dint119-b94dbafb.apk`；中文名副本 `~/workspace/dint119/taskgroup-activity/任务组演示.apk`，字节一致；旧包 `43c0d64a…` 已由本包取代——UP 行 super=1、缎带点按出面板） | 195,405 | `b94dbafb5e365854` | `com.example.taskgroupdemo` |
| `coro-demo-dint119b-native-c1c49e9e.apk`（D-INT-119 补修 coro-demo 安卓原生窗口重打，演示源码补 R7 空的触摸移动/抬起处理块；`~/workspace/dint119b/coro-demo-dint119b-native-c1c49e9e.apk`；中文名副本 `~/workspace/dint119b/coro-native/协程演示.apk`，字节一致；点按 6 次一轮同 D-INT-104 包；旧包 `80ebbc59…` 已由本包取代——UP 行 super=1、缎带点按出面板；与安卓窗口包同包名，须先卸载另一载体包再装） | 180,756 | `c1c49e9e0ca57b4e` | `com.example.corodemo` |
| `coro-demo-dint119b-activity-fa7e88e8.apk`（D-INT-119 补修 coro-demo 安卓窗口重打，演示源码补 R7 空的触摸移动/抬起处理块；`~/workspace/dint119b/coro-demo-dint119b-activity-fa7e88e8.apk`；中文名副本 `~/workspace/dint119b/coro-activity/协程演示.apk`，字节一致；点按 6 次一轮同 D-INT-104 包；旧包 `02620466…` 已由本包取代——UP 行 super=1、缎带点按出面板；与原生包同包名，须先卸载另一载体包再装） | 181,672 | `fa7e88e842b64d95` | `com.example.corodemo` |
| `d75-demo-dint119b-8155c85f.apk`（D-INT-119 补修 d75-demo 安卓窗口重打，演示源码补 R7 空的触摸移动/抬起处理块；`~/workspace/dint119b/d75-demo-dint119b-8155c85f.apk`；中文名副本 `~/workspace/dint119b/d75-activity/D75演示.apk`，字节一致；点按 2 次一轮同 D-INT-109 包；旧包 `a0f002a7…` 已由本包取代——UP 行 super=1、缎带点按出面板） | 181,859 | `8155c85f2c3004d4` | `com.example.d75demo` |
| `notify-demo-dint119b-17a6eb57.apk`（D-INT-119 补修 notify-demo 安卓窗口重打，演示源码补 R7 空的触摸移动/抬起处理块；`~/workspace/dint119b/notify-demo-dint119b-17a6eb57.apk`；中文名副本 `~/workspace/dint119b/notify-activity/通知演示.apk`，字节一致；点按 3 次一轮同 B1-4 包；旧包 `701b44e3…` 已由本包取代——UP 行 super=1、缎带点按出面板） | 177,057 | `17a6eb57f4462fbb` | `com.example.notifydemo` |
| `ttsstop-demo-dint119b-ce0e2d4d.apk`（D-INT-119 补修 ttsstop-demo 安卓窗口重打，演示源码补 R7 空的触摸移动/抬起处理块；`~/workspace/dint119b/ttsstop-demo-dint119b-ce0e2d4d.apk`；中文名副本 `~/workspace/dint119b/ttsstop-activity/语音停止演示.apk`，字节一致；点按 3 次一轮同 B1-4 包；仅限有 TTS 引擎的手机；旧包 `d13b43bd…` 已由本包取代——UP 行 super=1、缎带点按出面板） | 183,615 | `ce0e2d4d5d4fc5c4` | `com.example.ttsstopdemo` |
| `code-a-demo-dint119b-531b9dd5.apk`（D-INT-119 补修 code-a-demo 安卓原生窗口重打，演示源码补 R7 三订阅（按下+移动+抬起，空处理块）；`~/workspace/dint119b/code-a-demo-dint119b-531b9dd5.apk`；中文名副本 `~/workspace/dint119b/codea-native/代码演示.apk`，字节一致；旧包 `a2f20734…`（CF-1 验收包，151,513 字节）已由本包取代——缎带点按出面板） | 166,181 | `531b9dd5454a4f34` | `com.example.codeademo` |
| `greeting-dint119b-8957b03a.apk`（D-INT-119 补修 greeting 安卓原生窗口重打，演示源码补 R7 三订阅（按下+移动+抬起，空处理块）；`~/workspace/dint119b/greeting-dint119b-8957b03a.apk`；中文名副本 `~/workspace/dint119b/greeting-native/greeting.apk`，字节一致；e2e 触摸三订阅检查现打同款包逐字节一致；本包为 greeting 首次入包表——旧形态无触摸订阅，缎带点不开） | 151,713 | `8957b03a3506e140` | `com.example.greeting` |
| `overlay-demo-dint119b-dcd7ddd7.apk`（D-INT-119 补修 overlay-demo 安卓窗口重打，演示源码补 R7 三订阅（按下+移动+抬起，空处理块；只补 View 树三订阅，与悬浮窗触摸事件 18 无关）；`~/workspace/dint119b/overlay-demo-dint119b-dcd7ddd7.apk`；中文名副本 `~/workspace/dint119b/overlay-activity/悬浮演示.apk`，字节一致；旧包 `7d2563a3…` 已由本包取代——缎带点按出面板） | 165,175 | `dcd7ddd703e1fab2` | `com.example.overlaydemo` |
| `permission-demo-dint119b-5784f76b.apk`（D-INT-119 补修 permission-demo 安卓窗口重打，演示源码补 R7 三订阅（按下+移动+抬起，空处理块）；`~/workspace/dint119b/permission-demo-dint119b-5784f76b.apk`；中文名副本 `~/workspace/dint119b/permission-activity/权限演示.apk`，字节一致；旧包 `eca7f0d9…` 已由本包取代——缎带点按出面板） | 164,741 | `5784f76bcc0636ea` | `com.example.permissiondemo` |
| `tts-demo-dint119b-e88c5fa2.apk`（D-INT-119 补修 tts-demo 安卓窗口重打，演示源码补 R7 三订阅（按下+移动+抬起，空处理块）；`~/workspace/dint119b/tts-demo-dint119b-e88c5fa2.apk`；中文名副本 `~/workspace/dint119b/tts-activity/语音演示.apk`，字节一致；旧包 `bb7abe63…` 已由本包取代——缎带点按出面板） | 167,611 | `e88c5fa281f2a287` | `com.example.ttsdemo` |
| `bridge2-demo-native-a414b74c.apk`（桥第二批 bridge2-demo 安卓原生窗口包，演示接线 B2-E10；`~/workspace/bridge2/bridge2-demo-native-a414b74c.apk`；中文名副本 `~/workspace/bridge2/bridge2-native/桥接演示二.apk`，字节一致；点按屏幕 8 次一轮 + 子步点按不计轮换：1 等返回数据 V-E8（两腿）、2 等悬浮窗触摸 V-E9、3 等语音合成就绪 V-E10、4 等网页加载进度 V-E11（三腿）、5 超时 V-E12（两腿）、6 粘性 V-E13、7 超时等待的取消 V-E14、8 等按键后退出；与安卓窗口包同包名，须先卸载安卓窗口包再装） | 225,791 | `a414b74c812ebc4b` | `com.example.bridge2demo` |
| `bridge2-demo-activity-236afb08.apk`（桥第二批 bridge2-demo 安卓窗口包，演示接线 B2-E10；`~/workspace/bridge2/bridge2-demo-activity-236afb08.apk`；中文名副本 `~/workspace/bridge2/bridge2-activity/桥接演示二.apk`，字节一致；点按轮换同原生包；与原生包同包名，须先卸载原生包再装） | 226,747 | `236afb0878a16aea` | `com.example.bridge2demo` |
| `webview-demo-dint118-native-3d66bd9b.apk`（D-INT-118 webview-demo 安卓原生窗口重打，源码不动；`~/workspace/dint118/webview-demo-dint118-native-3d66bd9b.apk`；中文名副本 `~/workspace/dint118/webview-native/网页演示.apk`，字节一致；供 V-D118-3 缎带点按与滑动回归；旧包 `e09dba87…` 已由本包取代——分发只看订阅；与安卓窗口包同包名，须先卸载安卓窗口包再装） | 182,013 | `3d66bd9b3ddd8e77` | `com.example.webviewdemo` |
| `webview-demo-dint118-activity-20b7906f.apk`（D-INT-118 webview-demo 安卓窗口重打，源码不动；`~/workspace/dint118/webview-demo-dint118-activity-20b7906f.apk`；中文名副本 `~/workspace/dint118/webview-activity/网页演示.apk`，字节一致；供 V-D118-3 缎带点按与滑动回归；旧包 `b1d99065…` 已由本包取代——分发只看订阅；与原生包同包名，须先卸载原生包再装） | 182,913 | `20b7906f16b41d72` | `com.example.webviewdemo` |
| `notify-demo-b1-701b44e3.apk`（第 4 阶段第一批 B1-4 通知演示；`~/workspace/notify-demo/notify-demo-b1-701b44e3.apk`；中文名副本 `通知演示.apk` 同目录，字节一致；点按屏幕 3 次一轮：1 无权限发送 V-N2、2 申请通知权限、3 发送通知 V-N1；V-N3 是 V-N1 通过后再发一次第 3 步） | 169,329 | `701b44e3155dd9c0` | `com.example.notifydemo` |
| `ttsstop-demo-b1-d13b43bd.apk`（第 4 阶段第一批 B1-4 语音朗读停止演示；`~/workspace/ttsstop-demo/ttsstop-demo-b1-d13b43bd.apk`；中文名副本 `语音停止演示.apk` 同目录，字节一致；点按屏幕 3 次一轮：1 事件块接停止 V-T1、2 桥等停止 V-T2、3 取消不产生停止 V-T3；仅限有 TTS 引擎的手机） | 175,775 | `d13b43bdeecb15d5` | `com.example.ttsstopdemo` |
| `coro-demo-native-cac1d793.apk`（第 4 阶段第一批 B1-4 V-C1 原生窗口搭车包；`~/workspace/coro-native/coro-demo-native-cac1d793.apk`；中文名副本 `协程演示.apk` 同目录，字节一致；coro-demo 同一份源码、`--carrier native` 重打，源码不动；与安卓窗口包同包名，须先卸载安卓窗口包再装） | 166,244 | `cac1d7933045f5f1` | `com.example.corodemo` |
| `webview-demo-native-a015f894.apk`（载体修法 (a) V-A1/V-A3 包；`~/workspace/carrier-fix-dint111/webview-demo-native-a015f894.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；旧包 `b1257ae1…` 已作废：D-INT-111，takeSurface 参数类型误写 `Window$Callback2`、启动即崩；**(a) 轮已验，D-INT-113 重打新包 `8ee5b6e5…`，见下**） | 167,112 | `a015f894c640155f` | `com.example.webviewdemo` |
| `keytouch-demo-native-12c7fd62.apk`（载体修法 (a) V-A2 包；`~/workspace/carrier-fix-a/keytouch-demo-native-12c7fd62.apk`；中文名副本 `按键触摸.apk` 同目录，字节一致；本包无 `classes.dex`，清单直接用 `android.app.NativeActivity`；D-INT-111 重打后 SHA 一致，保留旧包；**(a) 轮已验；D-INT-113 重打后 SHA 不变，见新包 `8e953a12…`（`~/workspace/carrier-fix-b/dint113/native/`），以新包为准**） | 146,229 | `12c7fd621066774a` | `com.example.keytouch` |
| `coro-demo-native-24ed35bf.apk`（载体修法 (a) V-A4 包；`~/workspace/carrier-fix-dint111/coro-demo-native-24ed35bf.apk`；中文名副本 `协程演示.apk` 同目录，字节一致；上一轮 V-C1-native 包 `cac1d793…` 已由本包取代，V-A4 只用本包；旧包 `3fe73840…` 已作废：D-INT-111，takeSurface 参数类型误写 `Window$Callback2`、启动即崩；**(a) 轮已验，D-INT-113 重打新包 `172af963…`，见下**） | 166,531 | `24ed35bfefc156ba` | `com.example.corodemo` |
| `webview-demo-native-8ee5b6e5.apk`（载体修法 (b) + 缎带 V-B1/V-B3/V-DBG-1/V-DBG-3 包，D-INT-113 重打；`~/workspace/carrier-fix-b/dint113/native/webview-demo-native-8ee5b6e5.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；webview-demo 源码 R7 改动：同时订阅 `触摸按下`/`触摸移动`/`触摸抬起`（空处理块）；与安卓窗口包同包名，须先卸载安卓窗口包再装；旧 (b) 包 `1afe9d56…` 已作废：D-INT-113，`setupDebugSurface` 的 `setFormat` 调在 `SurfaceView` 上、启动即崩 `NoSuchMethodError`，勿再测；**D-INT-114 重打新包 `8cf939d5…`，见下**） | 181,628 | `8ee5b6e58a11d161` | `com.example.webviewdemo` |
| `keytouch-demo-native-8e953a12.apk`（载体修法 (b) V-B2/V-B3/V-B4 包，D-INT-113 重打；`~/workspace/carrier-fix-b/dint113/native/keytouch-demo-native-8e953a12.apk`；中文名副本 `按键触摸.apk` 同目录，字节一致；源码不动；本包无 `classes.dex`，清单直接用 `android.app.NativeActivity`；(a) 轮旧包 `12c7fd62…` 已由本包取代——重打后与 (b) 轮旧包逐字节一致（修法只动 DEX），SHA 不变，仍以 dint113 目录新包为准；**D-INT-114 重打新包 `442a08b6…`，见下（本轮 SHA 变了，见新包行）**） | 155,765 | `8e953a12958cefe0` | `com.example.keytouch` |
| `coro-demo-native-172af963.apk`（载体修法 (b) + 缎带 V-B/V-DBG 回归包，D-INT-113 重打；`~/workspace/carrier-fix-b/dint113/native/coro-demo-native-172af963.apk`；中文名副本 `协程演示.apk` 同目录，字节一致；源码不动；与安卓窗口包同包名，须先卸载安卓窗口包再装；旧 (b) 包 `08f686cb…` 已作废：D-INT-113，`setFormat` 接收者错、启动即崩，勿再测；**D-INT-114 重打新包 `9356952d…`，见下**） | 179,975 | `172af963eb454790` | `com.example.corodemo` |
| `webview-demo-activity-522777cc.apk`（载体修法 (b) + 缎带 activity 侧 V-DBG-2/V-DBG-10 包，D-INT-113 重打；`~/workspace/carrier-fix-b/dint113/activity/webview-demo-activity-522777cc.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；webview-demo 源码 R7 改动同原生包；Dialog 缎带已换 SurfaceView，须重验，旧 Dialog 包 `cb499bcd…` 的结论不继承；旧 (b) 包 `3f938744…` 已作废：D-INT-113，`setFormat` 接收者错、启动即崩，勿再测；**D-INT-114 重打新包 `b0e0cc62…`，见下**） | 182,536 | `522777ccc95556fe` | `com.example.webviewdemo` |
| `coro-demo-activity-f8573a6b.apk`（载体修法 (b) + 缎带 activity 侧回归包，D-INT-113 重打；`~/workspace/carrier-fix-b/dint113/activity/coro-demo-activity-f8573a6b.apk`；中文名副本 `协程演示.apk` 同目录，字节一致；源码不动；旧 (b) 包 `a3831ecb…` 已作废：D-INT-113，`setFormat` 接收者错、启动即崩，勿再测；**D-INT-114 重打新包 `319bfa77…`，见下**） | 180,887 | `f8573a6b63fffb88` | `com.example.corodemo` |
| `webview-demo-native-release-24336eb3.apk`（载体修法 (b) + 缎带 V-DBG-8 正式版包（原生载体），D-INT-113 重打；`~/workspace/carrier-fix-b/dint113/release-native/webview-demo-native-release-24336eb3.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；任务外增补，仅供 V-DBG-8 用；旧 (b) 包 `05553da4…` 已作废：D-INT-113 重打，勿再测；**D-INT-114 重打新包 `eee0cd32…`，见下**） | 178,396 | `24336eb30e520449` | `com.example.webviewdemo` |
| `webview-demo-activity-release-c3b69b49.apk`（载体修法 (b) + 缎带 V-DBG-8 正式版包（安卓窗口载体），D-INT-113 重打；`~/workspace/carrier-fix-b/dint113/release-activity/webview-demo-activity-release-c3b69b49.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；任务外增补，仅供 V-DBG-8 用；旧 (b) 包 `8830ef8e…` 已作废：D-INT-113 重打，勿再测；**D-INT-114 重打新包 `4df82470…`，见下**） | 179,248 | `c3b69b49685a1f61` | `com.example.webviewdemo` |
| `webview-demo-native-8cf939d5.apk`（载体修法 (b) + 缎带 V-B1/V-B3/V-DBG-1/V-DBG-3 包，D-INT-114 重打；`~/workspace/carrier-fix-b/dint114/native/webview-demo-native-8cf939d5.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；webview-demo 源码 R7 改动同前 + 主页加 80 行编号行（滚动行 1–80），文档高 ≥ 2000px、滑动可见；与安卓窗口包同包名，须先卸载安卓窗口包再装；dint113 包 `8ee5b6e5…` 已作废：D-INT-114，字体细小、缎带被状态栏截、颜色通道互换，勿再测；**D-INT-114 补轮重打新包 `2988cc04…`，见下**） | 182,016 | `8cf939d528bdd4530` | `com.example.webviewdemo` |
| `keytouch-demo-native-442a08b6.apk`（载体修法 (b) V-B2/V-B3/V-B4 包，D-INT-114 重打；`~/workspace/carrier-fix-b/dint114/native/keytouch-demo-native-442a08b6.apk`；中文名副本 `按键触摸.apk` 同目录，字节一致；源码不动；本包无 `classes.dex`，清单直接用 `android.app.NativeActivity`；(a) 轮旧包 `12c7fd62…`、dint113 包 `8e953a12…` 已由本包取代——**本轮 SHA 变了**（`442a08b6…`，字节数同为 155,765；`td_runtime.c` 缎带改动被链接进 .so 致代码移位，见 DEVIATIONS D-INT-114），以 dint114 目录新包为准；**D-INT-114 补轮重打新包 `37091431…`，见下**） | 155,765 | `442a08b67326c978` | `com.example.keytouch` |
| `coro-demo-native-9356952d.apk`（载体修法 (b) + 缎带 V-B/V-DBG 回归包，D-INT-114 重打；`~/workspace/carrier-fix-b/dint114/native/coro-demo-native-9356952d.apk`；中文名副本 `协程演示.apk` 同目录，字节一致；源码不动；与安卓窗口包同包名，须先卸载安卓窗口包再装；dint113 包 `172af963…` 已作废：D-INT-114，缎带三修，勿再测；**D-INT-114 补轮重打新包 `ed27ce55…`，见下**） | 180,203 | `9356952d4aea1781` | `com.example.corodemo` |
| `webview-demo-activity-b0e0cc62.apk`（载体修法 (b) + 缎带 activity 侧 V-DBG-2/V-DBG-10 包，D-INT-114 重打；`~/workspace/carrier-fix-b/dint114/activity/webview-demo-activity-b0e0cc62.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；webview-demo 源码 R7 改动 + 主页加高同原生包；Dialog 缎带已换 SurfaceView，须重验，旧 Dialog 包 `cb499bcd…` 的结论不继承；dint113 包 `522777cc…` 已作废：D-INT-114，缎带三修，勿再测；**D-INT-114 补轮重打新包 `45bd23e0…`，见下**） | 182,924 | `b0e0cc6276d2ec5e` | `com.example.webviewdemo` |
| `coro-demo-activity-319bfa77.apk`（载体修法 (b) + 缎带 activity 侧回归包，D-INT-114 重打；`~/workspace/carrier-fix-b/dint114/activity/coro-demo-activity-319bfa77.apk`；中文名副本 `协程演示.apk` 同目录，字节一致；源码不动；dint113 包 `f8573a6b…` 已作废：D-INT-114，缎带三修，勿再测；**D-INT-114 补轮重打新包 `8b892bfc…`，见下**） | 181,119 | `319bfa77a95b51fb` | `com.example.corodemo` |
| `webview-demo-native-release-eee0cd32.apk`（载体修法 (b) + 缎带 V-DBG-8 正式版包（原生载体），D-INT-114 重打；`~/workspace/carrier-fix-b/dint114/release-native/webview-demo-native-release-eee0cd32.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；任务外增补，仅供 V-DBG-8 用；dint113 包 `24336eb3…` 已作废：D-INT-114 重打（演示加高内容致 SHA 变），勿再测；**D-INT-114 补轮重打新包 `a18ee0c3…`，见下**） | 178,544 | `eee0cd326d357e5b` | `com.example.webviewdemo` |
| `webview-demo-activity-release-4df82470.apk`（载体修法 (b) + 缎带 V-DBG-8 正式版包（安卓窗口载体），D-INT-114 重打；`~/workspace/carrier-fix-b/dint114/release-activity/webview-demo-activity-release-4df82470.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；任务外增补，仅供 V-DBG-8 用；dint113 包 `c3b69b49…` 已作废：D-INT-114 重打（演示加高内容致 SHA 变），勿再测；**D-INT-114 补轮重打新包 `0393043c…`，见下**） | 179,392 | `4df82470b7385f5c` | `com.example.webviewdemo` |
| `webview-demo-native-2988cc04.apk`（载体修法 (b) + 缎带 V-B1/V-B3/V-DBG-1/V-DBG-3 包，D-INT-114 补轮重打；`~/workspace/carrier-fix-b/dint114b/native/webview-demo-native-2988cc04.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；webview-demo 源码 R7 改动同前 + 主页加 80 行编号行（滚动行 1–80），文档高 ≥ 2000px、滑动可见；与安卓窗口包同包名，须先卸载安卓窗口包再装；dint114 包 `8cf939d5…` 已作废：D-INT-114 补轮（诊断打点），勿再测；**D-INT-115 重打新包 `66aced0a…`，见下**） | 182,288 | `2988cc04e38c7bd92` | `com.example.webviewdemo` |
| `keytouch-demo-native-37091431.apk`（载体修法 (b) V-B2/V-B3/V-B4 包，D-INT-114 补轮重打；`~/workspace/carrier-fix-b/dint114b/native/keytouch-demo-native-37091431.apk`；中文名副本 `按键触摸.apk` 同目录，字节一致；源码不动；本包无 `classes.dex`，清单直接用 `android.app.NativeActivity`；(a) 轮旧包 `12c7fd62…`、dint114 包 `442a08b6…` 已由本包取代——**补轮 SHA 又变了**（`37091431…`，字节数 155,765 → 156,037；`td_runtime.c` 诊断打点被链接进 .so 致代码移位，见 DEVIATIONS D-INT-114 补轮订正），以 dint114b 目录新包为准；**D-INT-115 重打新包 `f34e6fca…`，见下**） | 156,037 | `37091431c144c292` | `com.example.keytouch` |
| `coro-demo-native-ed27ce55.apk`（载体修法 (b) + 缎带 V-B/V-DBG 回归包，D-INT-114 补轮重打；`~/workspace/carrier-fix-b/dint114b/native/coro-demo-native-ed27ce55.apk`；中文名副本 `协程演示.apk` 同目录，字节一致；源码不动；与安卓窗口包同包名，须先卸载安卓窗口包再装；dint114 包 `9356952d…` 已作废：D-INT-114 补轮（诊断打点），勿再测；**D-INT-115 重打新包 `b98323bb…`，见下**） | 180,475 | `ed27ce55a0131fa0` | `com.example.corodemo` |
| `webview-demo-activity-45bd23e0.apk`（载体修法 (b) + 缎带 activity 侧 V-DBG-2/V-DBG-10 包，D-INT-114 补轮重打；`~/workspace/carrier-fix-b/dint114b/activity/webview-demo-activity-45bd23e0.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；webview-demo 源码 R7 改动 + 主页加高同原生包；Dialog 缎带已换 SurfaceView，须重验，旧 Dialog 包 `cb499bcd…` 的结论不继承；dint114 包 `b0e0cc62…` 已作废：D-INT-114 补轮（诊断打点），勿再测；**D-INT-115 重打新包 `9fbb1978…`，见下**） | 183,212 | `45bd23e09250d7cf` | `com.example.webviewdemo` |
| `coro-demo-activity-8b892bfc.apk`（载体修法 (b) + 缎带 activity 侧回归包，D-INT-114 补轮重打；`~/workspace/carrier-fix-b/dint114b/activity/coro-demo-activity-8b892bfc.apk`；中文名副本 `协程演示.apk` 同目录，字节一致；源码不动；dint114 包 `319bfa77…` 已作废：D-INT-114 补轮（诊断打点），勿再测；**D-INT-115 重打新包 `e3fabef3…`，见下**） | 181,391 | `8b892bfc66e16c9a` | `com.example.corodemo` |
| `webview-demo-native-release-a18ee0c3.apk`（载体修法 (b) + 缎带 V-DBG-8 正式版包（原生载体），D-INT-114 补轮重打；`~/workspace/carrier-fix-b/dint114b/release-native/webview-demo-native-release-a18ee0c3.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；任务外增补，仅供 V-DBG-8 用；dint114 包 `eee0cd32…` 已作废：D-INT-114 补轮（诊断打点），勿再测；**D-INT-115 重打新包 `55d513f8…`，见下**） | 178,824 | `a18ee0c3862578ec` | `com.example.webviewdemo` |
| `webview-demo-activity-release-0393043c.apk`（载体修法 (b) + 缎带 V-DBG-8 正式版包（安卓窗口载体），D-INT-114 补轮重打；`~/workspace/carrier-fix-b/dint114b/release-activity/webview-demo-activity-release-0393043c.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；任务外增补，仅供 V-DBG-8 用；dint114 包 `4df82470…` 已作废：D-INT-114 补轮（诊断打点），勿再测；**D-INT-115 重打新包 `72cedcd7…`，见下**） | 179,688 | `0393043c0c092aa5` | `com.example.webviewdemo` |
| `webview-demo-native-66aced0a.apk`（载体修法 (b) + 缎带 V-B1/V-B3/V-DBG-1/V-DBG-3 包，D-INT-115 重打；`~/workspace/carrier-fix-b/dint115/native/webview-demo-native-66aced0a.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；webview-demo 源码 R7 改动同前 + 主页加 80 行编号行（滚动行 1–80）+ JS 滚动打点（`滚动Y=` / `轮询滚动Y=`），文档高 ≥ 2000px、滑动可见；与安卓窗口包同包名，须先卸载安卓窗口包再装；dint114b 包 `2988cc04…` 已作废：D-INT-115，分发极性倒置已修（if-nez → if-eqz）+ 缎带中心回正 + 探针，勿再测；debug 包与首版 dint115 打包逐字节同） | 185,936 | `66aced0a815e1e9f` | `com.example.webviewdemo` |
| `keytouch-demo-native-f34e6fca.apk`（载体修法 (b) V-B2/V-B3/V-B4 包，D-INT-115 重打；`~/workspace/carrier-fix-b/dint115/native/keytouch-demo-native-f34e6fca.apk`；中文名副本 `按键触摸.apk` 同目录，字节一致；源码不动；本包无 `classes.dex`，清单直接用 `android.app.NativeActivity`；(a) 轮旧包 `12c7fd62…`、dint114b 包 `37091431…` 已由本包取代——**本轮 SHA 又变了**（`f34e6fca…`，字节数 156,037 → 159,477；`td_runtime.c` 缎带中心 + 探针改动被链接进 .so 致代码移位，见 DEVIATIONS D-INT-115），以 dint115 目录新包为准） | 159,477 | `f34e6fca30eacace` | `com.example.keytouch` |
| `coro-demo-native-b98323bb.apk`（载体修法 (b) + 缎带 V-B/V-DBG 回归包，D-INT-115 重打；`~/workspace/carrier-fix-b/dint115/native/coro-demo-native-b98323bb.apk`；中文名副本 `协程演示.apk` 同目录，字节一致；源码不动；与安卓窗口包同包名，须先卸载安卓窗口包再装；dint114b 包 `ed27ce55…` 已作废：D-INT-115，勿再测；debug 包与首版 dint115 打包逐字节同） | 183,783 | `b98323bb8d25eb95` | `com.example.corodemo` |
| `webview-demo-activity-9fbb1978.apk`（载体修法 (b) + 缎带 activity 侧 V-DBG-2/V-DBG-10 包，D-INT-115 重打；`~/workspace/carrier-fix-b/dint115/activity/webview-demo-activity-9fbb1978.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；webview-demo 源码 R7 改动 + 主页加高 + JS 滚动打点同原生包；Dialog 缎带已换 SurfaceView，须重验，旧 Dialog 包 `cb499bcd…` 的结论不继承；dint114b 包 `45bd23e0…` 已作废：D-INT-115，勿再测；debug 包与首版 dint115 打包逐字节同） | 186,828 | `9fbb1978720e0040` | `com.example.webviewdemo` |
| `coro-demo-activity-e3fabef3.apk`（载体修法 (b) + 缎带 activity 侧回归包，D-INT-115 重打；`~/workspace/carrier-fix-b/dint115/activity/coro-demo-activity-e3fabef3.apk`；中文名副本 `协程演示.apk` 同目录，字节一致；源码不动；dint114b 包 `8b892bfc…` 已作废：D-INT-115，勿再测；debug 包与首版 dint115 打包逐字节同） | 184,699 | `e3fabef34083ca9f` | `com.example.corodemo` |
| `webview-demo-native-release-55d513f8.apk`（载体修法 (b) + 缎带 V-DBG-8 正式版包（原生载体），D-INT-115 重打；`~/workspace/carrier-fix-b/dint115/release-native/webview-demo-native-release-55d513f8.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；任务外增补，仅供 V-DBG-8 用；dint114b 包 `a18ee0c3…` 已作废：D-INT-115，勿再测；正式版 DEX 含 debug 的串 0 条（探针 debug_build 门控补后重打）） | 182,604 | `55d513f848f7a3fa` | `com.example.webviewdemo` |
| `webview-demo-activity-release-72cedcd7.apk`（载体修法 (b) + 缎带 V-DBG-8 正式版包（安卓窗口载体），D-INT-115 重打；`~/workspace/carrier-fix-b/dint115/release-activity/webview-demo-activity-release-72cedcd7.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；任务外增补，仅供 V-DBG-8 用；dint114b 包 `0393043c…` 已作废：D-INT-115，勿再测；正式版 DEX 含 debug 的串 0 条（探针 debug_build 门控补后重打）） | 183,440 | `72cedcd750b8b4ae` | `com.example.webviewdemo` |
| `webview-demo-native-7cdc9902.apk`（S4-SF 系统字体轮 V-B1/V-B3/V-DBG-1/V-DBG-3 包，原生载体 debug；`~/workspace/carrier-fix-b/sf1/native/webview-demo-native-7cdc9902.apk`；中文名副本 `网页演示.apk` 同目录，逐字节一致；dint115 包 `66aced0a…` 已作废，勿再测） | 181,224 | `7cdc99021f71af46` | `com.example.webviewdemo` |
| `keytouch-demo-native-db130864.apk`（S4-SF 系统字体轮 V-B2/V-B3/V-B4 包，原生载体 debug；`~/workspace/carrier-fix-b/sf1/native/keytouch-demo-native-db130864.apk`；另有原名 `greeting.apk` 与中文名 `按键触摸.apk` 同目录，逐字节一致；dint115 包 `f34e6fca…` 已作废，勿再测） | 150,709 | `db13086413c9e601` | `com.example.keytouch` |
| `coro-demo-native-90ecd6e0.apk`（S4-SF 系统字体轮 V-B/V-DBG 回归包，原生载体 debug；`~/workspace/carrier-fix-b/sf1/native/coro-demo-native-90ecd6e0.apk`；中文名副本 `协程演示.apk` 同目录，逐字节一致；dint115 包 `b98323bb…` 已作废，勿再测） | 179,167 | `90ecd6e052f096b5` | `com.example.corodemo` |
| `webview-demo-activity-9c35d7f6.apk`（S4-SF 系统字体轮 activity 侧 V-DBG-2/V-DBG-10 包，安卓窗口载体 debug；`~/workspace/carrier-fix-b/sf1/activity/webview-demo-activity-9c35d7f6.apk`；中文名副本 `网页演示.apk` 同目录，逐字节一致；dint115 包 `9fbb1978…` 已作废，勿再测） | 182,124 | `9c35d7f619542231` | `com.example.webviewdemo` |
| `coro-demo-activity-f4b2a76b.apk`（S4-SF 系统字体轮 activity 侧回归包，安卓窗口载体 debug；`~/workspace/carrier-fix-b/sf1/activity/coro-demo-activity-f4b2a76b.apk`；中文名副本 `协程演示.apk` 同目录，逐字节一致；dint115 包 `e3fabef3…` 已作废，勿再测） | 180,067 | `f4b2a76beb2e9d45` | `com.example.corodemo` |
| `webview-demo-native-67b90f29.apk`（S4-SF 系统字体轮 V-DBG-8 正式版包（原生载体）；`~/workspace/carrier-fix-b/sf1/release-native/webview-demo-native-67b90f29.apk`；中文名副本 `网页演示.apk` 同目录，逐字节一致；dint115 包 `55d513f8…` 已作废，勿再测） | 173,820 | `67b90f299d8e807a` | `com.example.webviewdemo` |
| `webview-demo-activity-dc8761c7.apk`（S4-SF 系统字体轮 V-DBG-8 正式版包（安卓窗口载体）；`~/workspace/carrier-fix-b/sf1/release-activity/webview-demo-activity-dc8761c7.apk`；中文名副本 `网页演示.apk` 同目录，逐字节一致；dint115 包 `72cedcd7…` 已作废，勿再测） | 174,656 | `dc8761c777fe1723` | `com.example.webviewdemo` |
| `webview-demo-native-52fef484.apk`（D-INT-116 V-B1/V-B3/V-DBG-1/V-DBG-3 包，原生载体 debug；`~/workspace/carrier-fix-b/dint116/native/webview-demo-native-52fef484.apk`；中文名副本 `网页演示.apk` 同目录，逐字节一致；sf1 包 `7cdc9902…` 已作废：D-INT-116（启动即崩 `VerifyError [0xF8]`，drawDebugPanel v3 合并类型冲突），勿再测；字节数与 sf1 包同（181,224，修法只改寄存器号、不改指令数）；**D-INT-117 重打新包 `e09dba87…`，见下**） | 181,224 | `52fef4846e998a67` | `com.example.webviewdemo` |
| `coro-demo-native-80db5b08.apk`（D-INT-116 V-B/V-DBG 回归包，原生载体 debug；`~/workspace/carrier-fix-b/dint116/native/coro-demo-native-80db5b08.apk`；中文名副本 `协程演示.apk` 同目录，逐字节一致；sf1 包 `90ecd6e0…` 已作废：D-INT-116（同 webview 包，DEX 含 drawDebugPanel，启动即崩），勿再测；字节数与 sf1 包同（179,167）；**D-INT-117 重打新包 `80ebbc59…`，见下**） | 179,167 | `80db5b082e8db2da` | `com.example.corodemo` |
| `webview-demo-activity-676e355e.apk`（D-INT-116 activity 侧 V-DBG-2/V-DBG-10 包，安卓窗口载体 debug；`~/workspace/carrier-fix-b/dint116/activity/webview-demo-activity-676e355e.apk`；中文名副本 `网页演示.apk` 同目录，逐字节一致；sf1 包 `9c35d7f6…` 已作废：D-INT-116（启动即崩 `VerifyError [0xF8]`），勿再测；字节数与 sf1 包同（182,124）；**D-INT-117 重打新包 `b1d99065…`，见下**） | 182,124 | `676e355e00911b58` | `com.example.webviewdemo` |
| `coro-demo-activity-346b8b61.apk`（D-INT-116 activity 侧回归包，安卓窗口载体 debug；`~/workspace/carrier-fix-b/dint116/activity/coro-demo-activity-346b8b61.apk`；中文名副本 `协程演示.apk` 同目录，逐字节一致；sf1 包 `f4b2a76b…` 已作废：D-INT-116（同 webview 包，DEX 含 drawDebugPanel，启动即崩），勿再测；字节数与 sf1 包同（180,067）；**D-INT-117 重打新包 `02620466…`，见下**） | 180,067 | `346b8b611c6ed4d6` | `com.example.corodemo` |
| `webview-demo-native-e09dba87.apk`（D-INT-117 V-B1/V-B3/V-DBG-1/V-DBG-3 包，原生载体 debug；`~/workspace/carrier-fix-b/dint117/native/webview-demo-native-e09dba87.apk`；中文名副本 `网页演示.apk` 同目录，逐字节一致；dint116 包 `52fef484…` 已作废：D-INT-117（启动仍崩 `VerifyError [0x116]`，drawDebugPanel 5 处寄存器错传已修），勿再测；字节数与 dint116 包同（181,224，修法等码元、panel 仍 715 码元）） | 181,224 | `e09dba87eae56c10` | `com.example.webviewdemo` |
| `coro-demo-native-80ebbc59.apk`（D-INT-117 V-B/V-DBG 回归包，原生载体 debug；`~/workspace/carrier-fix-b/dint117/native/coro-demo-native-80ebbc59.apk`；中文名副本 `协程演示.apk` 同目录，逐字节一致；dint116 包 `80db5b08…` 已作废：D-INT-117（同 webview 包，DEX 含 drawDebugPanel，启动仍崩），勿再测；字节数与 dint116 包同（179,167）） | 179,167 | `80ebbc597413da70` | `com.example.corodemo` |
| `webview-demo-activity-b1d99065.apk`（D-INT-117 activity 侧 V-DBG-2/V-DBG-10 包，安卓窗口载体 debug；`~/workspace/carrier-fix-b/dint117/activity/webview-demo-activity-b1d99065.apk`；中文名副本 `网页演示.apk` 同目录，逐字节一致；dint116 包 `676e355e…` 已作废：D-INT-117（启动仍崩 `VerifyError [0x116]`），勿再测；字节数与 dint116 包同（182,124）） | 182,124 | `b1d99065ba725fc5` | `com.example.webviewdemo` |
| `webview-demo-panel-rounded-native-6132849d.apk`（面板圆角卡片 + 右下 16dp 边距 + 四卡亦圆角轮 V-DBG-1/V-DBG-3 包，原生载体 debug；`~/workspace/panel-rounded/webview-demo-panel-rounded-native-6132849d.apk`；中文名副本 `网页演示.apk` 在 `~/workspace/panel-rounded/webview-native/`，逐字节一致；基于 main `6c35370` + 面板改动，不含 stage4-batch2 的 D-INT-118/119 修法（未合入）；缎带点按按 main 形态工作（V-DBG-3 已在 dint117 包上过）；面板外观以本包为准；旧包 `eb10d1da…` 已作废：四卡直角） | 181,684 | `6132849d8d8ec3e9` | `com.example.webviewdemo` |
| `webview-demo-panel-rounded-activity-752f7c9b.apk`（面板圆角卡片 + 右下 16dp 边距 + 四卡亦圆角轮 V-DBG-2/V-DBG-3 包，安卓窗口载体 debug；`~/workspace/panel-rounded/webview-demo-panel-rounded-activity-752f7c9b.apk`；中文名副本 `网页演示.apk` 在 `~/workspace/panel-rounded/webview-activity/`，逐字节一致；基于 main `6c35370` + 面板改动，不含 stage4-batch2 的 D-INT-118/119 修法（未合入）；旧包 `f4de8161…` 已作废：四卡直角） | 182,584 | `752f7c9bc6940f9e` | `com.example.webviewdemo` |
| `coro-demo-activity-02620466.apk`（D-INT-117 activity 侧回归包，安卓窗口载体 debug；`~/workspace/carrier-fix-b/dint117/activity/coro-demo-activity-02620466.apk`；中文名副本 `协程演示.apk` 同目录，逐字节一致；dint116 包 `346b8b61…` 已作废：D-INT-117（同 webview 包，DEX 含 drawDebugPanel，启动仍崩），勿再测；字节数与 dint116 包同（180,067）） | 180,067 | `0262046623c8f175` | `com.example.corodemo` |
| `tampered-v2.apk`（V18 篡改包） | 91,309 | `541861d50c8877d5` | `com.example.webviewdemo` |

## D-INT-99 debug 缎带改到最顶层：Dialog 窗（待测）

测什么：D-INT-98 包缎带从标题栏下方开始（D-INT-97 按 WindowInsets 下移了标题栏高度），跟 HuxerUI/AsterUI（缎带在屏幕最顶端）不一样；D-INT-99 把缎带与面板改走两个透明 Dialog 窗（独立 Window，z-order 在 Activity 窗口之上），缎带应坐在屏幕最顶端、盖在标题栏之上。**不需要悬浮窗权限**：不用去设置里开“在其他应用的上层显示”，直接装包就测（Dialog 不需要 `SYSTEM_ALERT_WINDOW` 权限）。D-INT-98 包（SHA `2a479e2d…`）已作废，勿再测。

1. 直接装 debug 包（不用授权任何权限）：`adb install -r ~/workspace/dint99/webview-demo-dint99-debug-cb499bcd.apk`，启动应用（网页演示），等 2–3 秒。
2. 截图：应用正常启动、无崩溃；屏幕右上角应有一条斜向红缎带（右上向左下斜，白字 `DEBUG`），**缎带坐在屏幕最顶端、盖在标题栏之上**（缎带的上沿贴着屏幕顶边，标题栏的文字/图标被缎带压在下面）；两行正文 `你好 世界|普通方法不可达` 与 `静态对照` 不受挡、完整可见。
3. 点一下缎带：应展开指标面板（标题 `TieDirect Performance`，右侧 `LIVE`；四张卡 FPS / FRAME / BLIT / CMDS；脚注 `Blit --% / <宽> x <高>`），面板在右下角。
4. 再点一下缎带：面板应收起，只剩缎带。
5. 点面板/缎带之外的地方（如页面正文区）：页面应正常响应（点按穿透到底层），不要出现“点了没反应”。
6. 按 BACK 退出应用（或从多任务界面划掉）：应干净退出、无崩溃、无“应用无响应”；再重新启动，应正常进入（Dialog 窗已随 Activity 销毁，不留窗）。
7. 再装正式版包：`adb install -r ~/workspace/dint99/webview-demo-dint99-release-292bbb28.apk`，启动，等 2–3 秒。
8. 截图：屏幕右上角应无缎带，其余内容与 debug 包一致。

过：debug 包正常启动、无崩溃，右上角见斜向红缎带 + 白字 `DEBUG`、**缎带坐在屏幕最顶端、盖在标题栏之上**，点缎带展开面板、再点收起、面板外点按穿透、退出再进正常；正式版包右上角无缎带；两包均正常启动、无崩溃。
注意：标识只在安卓窗口（Activity 载体）上有；安卓原生窗口下 View 不渲染（D-INT-79 以来已知，2026-12-05 20:31 复验仍 0 帧），故原生窗口载体不做标识，不测。正式版包与 D-INT-94/D-INT-95/D-INT-96/D-INT-97/D-INT-98 正式版包逐字节同（SHA `292bbb28…`），V8/V9 在该包上已过，不用重测内容本身，只确认无缎带。兜底：若缎带仍从标题栏下方开始（Dialog 盖不住标题栏，以截图为准），再回退悬浮窗 + 权限授权，不在本轮测。

## D-INT-98 debug 包启动崩溃修复（已确认，勿再测）

测什么：D-INT-97 debug 包启动即崩（`VerifyError: [0x388] unexpected value in v2 of type Low-half Constant but expected Integer for put`，addDebugBadge 字段初始化段 wide 加载后未重载）；D-INT-98 已修，debug 包须正常启动、无崩溃，右上角见斜向红缎带 + 白字 `DEBUG`，点缎带展开指标面板。D-INT-97 包（SHA `2aa9f118…`）已作废，勿再测。

1. 先装 debug 包：`adb install -r ~/workspace/dint98/webview-demo-dint98-debug-2a479e2d.apk`，启动应用（网页演示），等 2–3 秒。
2. 截图：应用正常启动、无崩溃；屏幕右上角应有一条斜向红缎带（右上向左下斜，白字 `DEBUG`），缎带在标题栏下方、不被盖住；两行正文 `你好 世界|普通方法不可达` 与 `静态对照` 不受挡、完整可见。
3. 点一下缎带：应展开指标面板（标题 `TieDirect Performance`，右侧 `LIVE`；四张卡 FPS / FRAME / BLIT / CMDS；脚注 `Blit --% / <宽> x <高>`），面板在右下角。
4. 再点一下缎带：面板应收起，只剩缎带。
5. 点面板/缎带之外的地方（如页面正文区）：页面应正常响应（点按穿透到底层），不要出现“点了没反应”。
6. 再装正式版包：`adb install -r ~/workspace/dint97/webview-demo-dint97-release-292bbb28.apk`，启动，等 2–3 秒。
7. 截图：屏幕右上角应无缎带，其余内容与 debug 包一致。

过：debug 包正常启动、无崩溃，右上角见斜向红缎带 + 白字 `DEBUG`、点缎带展开面板、再点收起、面板外点按穿透、两行正文不受挡；正式版包右上角无缎带；两包均正常启动、无崩溃。
注意：标识只在安卓窗口（Activity 载体）上有；安卓原生窗口下 View 不渲染（D-INT-79 以来已知，2026-12-05 20:31 复验仍 0 帧），故原生窗口载体不做标识，不测。正式版包与 D-INT-94/D-INT-95/D-INT-96/D-INT-97 正式版包逐字节同（SHA `292bbb28…`），V8/V9 在该包上已过，不用重测内容本身，只确认无缎带。

## D-INT-97 debug 标识重做：斜向红缎带 + 点按展开指标面板（待测）

测什么：debug 包右上角有一条斜向红缎带（+45° 顺时针斜向，白字 `DEBUG` 大写），缎带按系统栏
下移、不被标题栏盖住；点缎带展开指标面板（`TieDirect Performance`，FPS / FRAME / BLIT / CMDS 四卡），
再点收起；缎带/面板外点按穿透到底层（页面仍能点）；正式版构建绝不能出现缎带。D-INT-96 的 debug 包
（SHA `4ca7cc13…`）已不崩溃，但标识看不见，已作废，勿再测。D-INT-95 的普通红字 TextView
（`debug` 小写、半透明黑底）已废弃，不在本轮判据内。

1. 先装 debug 包：`adb install -r ~/workspace/dint97/webview-demo-dint97-debug-2aa9f118.apk`，启动应用（网页演示），等 2–3 秒。
2. 截图：屏幕右上角应有一条斜向红缎带（右上向左下斜，白字 `DEBUG`），缎带在标题栏下方、不被盖住；两行正文 `你好 世界|普通方法不可达` 与 `静态对照` 不受挡、完整可见。
3. 点一下缎带：应展开指标面板（标题 `TieDirect Performance`，右侧 `LIVE`；四张卡 FPS / FRAME / BLIT / CMDS；脚注 `Blit --% / <宽> x <高>`），面板在右下角。
4. 再点一下缎带：面板应收起，只剩缎带。
5. 点面板/缎带之外的地方（如页面正文区）：页面应正常响应（点按穿透到底层），不要出现“点了没反应”。
6. 再装正式版包：`adb install -r ~/workspace/dint97/webview-demo-dint97-release-292bbb28.apk`，启动，等 2–3 秒。
7. 截图：屏幕右上角应无缎带，其余内容与 debug 包一致。

过：debug 包右上角见斜向红缎带 + 白字 `DEBUG`、点缎带展开面板、再点收起、面板外点按穿透、两行正文不受挡；正式版包右上角无缎带；两包均正常启动、无崩溃。
注意：标识只在安卓窗口（Activity 载体）上有；安卓原生窗口下 View 不渲染（D-INT-79 以来已知，2026-12-05 20:31 复验仍 0 帧），故原生窗口载体不做标识，不测。正式版包与 D-INT-94/D-INT-95/D-INT-96 正式版包逐字节同（SHA `292bbb28…`），V8/V9 在该包上已过，不用重测内容本身，只确认无缎带。

## 第 4 阶段协程真机验证 V-C1–V-C6（V-C1–V-C6 已过）

测什么：协程演示包（SHA `95cd1a8c…`，148,196 字节，`~/workspace/coro-dint104/coro-demo-dint104-95cd1a8c.apk`）六页演示。点按屏幕轮换，每 6 次一轮：第 1 次 V-C1 权限、第 2 次 V-C6 朗读、第 3 次 V-C2 循环、第 4 次 V-C3 开始长任务、第 5 次 V-C4 失败演示、第 6 次 V-C5 UI 恢复。V-C3 开始后，下一次点按是取消（不计轮换）；取消后第一次点按先打印一行取消传播复查，再跑当轮演示。log 抓法同通用做法：`adb logcat -d -s TieDirect > VCx.log`（x 换成项号，如 `VC1.log`）。每项先清 log（`adb logcat -c`），再装包（`adb install -r ~/workspace/coro-dint104/coro-demo-dint104-95cd1a8c.apk`）启动，等 log 见“协程演示：点按屏幕轮换演示，6 次一轮…”再开始点按。**注意**：六页共用一个点按计数器，测某一页前先数好是第几次点按；中途重装/清数据后计数从 0 开始。**D-INT-103**：旧包（SHA `f876563f…`）V-C4 失败演示 3 次均报 `失败演示异常 错误信息不对`——根因是 `==` 对 `文本` 比的是 TdString 指针、不是内容（`td_string_from_utf8` 每次调用都新建堆对象，同文本两次出现是两个不同指针，指针 `==` 恒假；错误码 42 传播本身是通的）；新包已修（`==`/`!=` 对文本改走运行时 `td_string_eq` 按内容比较）；**请先卸载旧包再装新包**，不要覆盖安装。**D-INT-104**：旧包（SHA `6c9d3ff9…`）V-C2 第 2、3 轮跑不起来——只见 `task registry: duplicate handle 2, rejected`，无权限请求、无 `循环完成 计数正确`。根因是两处：(a) 权限与 TTS 共用一张登记表、句柄都是裸序号，TTS 第 2 次朗读占了句柄 2（POST_NOTIFICATIONS 的请求码也是 2），撞号即拒登记；(b) TTS 话语被取消后、下一话语（QUEUE_FLUSH）把它冲掉时，Android 只发 `onStop` 不发 `onDone`，旧包无 onStop 分发路径，被冲话语的任务永挂起、句柄 2 的条目永泄漏。新包已修：TTS 句柄从 2^60 起（与权限请求码永不相交），且 `onStop` 使被冲话语的任务以通用码 1 失败并注销。**请先卸载旧包（SHA `6c9d3ff9…`）再装新包**，不要覆盖安装。**第 4 阶段 V（`: 空` 可省略）**：演示源码 11 处 `: 空` 已全改省略形态（8 个异步方法 + 3 个同步方法；`stdlib/任务.t` 的 2 处占位方法不动）；重打后与 D-INT-104 包**逐字节一致**（148,196 字节，SHA `95cd1a8c…`，文件在 `~/workspace/coro-voidomit/coro-demo-voidomit-95cd1a8c.apk`）——省略与 `: 空` 同一后端产物（V-N1 实证），故已装 95cd1a8c 包的手机**不用重装**；复验范围只确认启动与轮换无回归，不重测 V-C1–V-C6 全部。**D-75 H5（2026-12-07）**：coro-demo 新包 SHA `4266843a…`（163,336 字节，`~/workspace/coro-d75/coro-demo-d75-4266843a.apk`），V-C3/V-C6 口径收紧（见 V-C3/V-C6 节），须用新包复测 V-C3/V-C6 并回归 V-C1/V-C2/V-C4/V-C5 一轮；旧包 `95cd1a8c…` 的 V-C3/V-C6 结论是旧口径（“如实记录”）下的，已退役，勿再以旧包判 V-C3/V-C6。新包与旧包不再逐字节一致（运行时 Handler 唤醒接线 + 演示文案改动），请先卸载旧包再装新包。

### V-C1 — 权限申请任务形态全流程【已过】

测什么：`等待 请求权限("android.permission.CAMERA")` 返回权限结果，允许/拒绝/永久拒绝三种情况各有对应的任务侧输出，事件侧也触发一次。**已过**（2026-12-06 23:38，旧包 C15 真机：`permission request CAMERA code=1` → `granted=真`、`事件：申请权限完毕`、`权限已授予`）；新包（D-INT-101）不用重测本项，只确认启动与第 1 次点按无回归。

1. 装包启动，点按屏幕第 1 次 → 系统弹出 CAMERA 权限申请框。
2. 点“允许”→ log 见“权限已授予”，同时见事件侧“事件：申请权限完毕 android.permission.CAMERA”。
3. 重新安装（或在设置里撤回 CAMERA 权限）再点按屏幕（计数重来，第 1 次），点“拒绝”→ 见“权限已拒绝”。
4. 再重装/撤回一次，勾“不再询问”后拒绝 → 见“权限已拒绝 永久拒绝”。

过：允许/拒绝/永久拒绝三种情况各出一行对应的任务侧输出，且事件侧输出也出现一次；已授予过时无弹窗、直接出结果也算过（该次走快速路径）。

### V-C2 — 跨 `等待` 循环与局部变量恢复【已过】

测什么：循环计数跨三次 `等待` 恢复正确，无丢数/重数。**已过**（2026-12-07 06:22，D-INT-101 包真机：`循环完成 计数正确`；2026-12-07 08:18，D-INT-103 包 `6c9d3ff9` 真机：第 1 轮仍过；**2026-12-07 09:56，D-INT-104 包 `95cd1a8c` 真机：第 2 轮亦过**——第 10 次点按出 `循环完成 计数正确`，log 里无 `duplicate handle`；TTS 句柄已是 2^60 + 序号（`td-tts-1152921504606846977`…），被取消的长任务话语被下一话语冲掉时出 `tts stop … interrupted=1`（onStop 分发已通）。第 3 轮未单独点按，但与第 2 轮同路径同机制（TTS 句柄 2^60 + 序号与权限请求码 1/2/3 永不相交，撞号已无可能）。附带现象已定性：`granted=真` + `事件：申请权限完毕` 出现 3 次，是循环演示本身设计（循环跑 3 轮、每轮 `等待 请求权限("android.permission.POST_NOTIFICATIONS")`；第 1 轮弹框授权后，第 2、3 轮已授予、系统立即回结果，3 次请求与 3 次结果一一对应），不是重复事件 bug。

1. 点按屏幕到第 3 次（轮换到循环演示）→ 系统弹出通知权限申请框（首次；已授予过时无弹窗，直接出结果）。
2. 点“允许”→ log 见“循环完成 计数正确”。
3. 想测拒绝路径：重装/撤回通知权限后再点按到第 3 次，点“拒绝”→ 见“循环完成 计数 0（已拒绝）”。
4. **多轮复验（D-INT-104）**：继续点按到第 10 次（第 2 轮循环）与第 17 次（第 3 轮循环），两次均应见“循环完成 计数正确”，且 log 里不得出现 `duplicate handle`。

过：允许时出“循环完成 计数正确”，拒绝时出“循环完成 计数 0（已拒绝）”；若出“循环完成 计数错误”，说明计数跨等待丢数/重数，没过。注：首次点按后已授予，之后两次 `等待` 走快速路径（不等挂起），真正挂起恢复的是第一轮；计数仍须为 3。**多轮已过**：第 2 轮亦出“循环完成 计数正确”且无 `duplicate handle` 行（2026-12-07 09:56，D-INT-104 包真机）。

### V-C3 — 取消【已过（旧口径），D-75 H5 收紧后待复测】

测什么：长任务挂起中被取消，以已取消完成（`是否取消` 真）；取消传播到等待者；界面无卡死。**已过**（2026-12-07 07:31，D-INT-102 包 `f876563f` 真机，4 个进程：启动与第 4 次点按均无 `activity field: bad name/sig id`；`长任务开始 朗读中 再点按屏幕取消`；点按取消 → `长任务已取消` + `等待者仍挂起 恢复队列待排空`（D-75 已知局限，须等一次排空）；下一次点按复查 → `取消传播复查 等待者已取消`）。D-75 H5 起口径收紧（见下），须用新包 `4266843a…` 复测。

1. 点按屏幕到第 4 次（轮换到开始长任务）→ 听到长句朗读，log 见“长任务开始 朗读中 再点按屏幕取消”。（无 TTS 引擎时见“长任务未开始 朗读未就绪”，本页在该机上不可测，跳过。）
2. 朗读中再点按屏幕 → log 见“长任务已取消”（时间 T）；等待者当时多半仍见“等待者仍挂起 等 tick 排空”（取消点按的同步检查在 tick 之前，tick 是已 post 的消息、在本次分发返回后跑）。
3. 无需另一次点按，log 里即见“task ui resume tick: drained 1”（时间 T+Δ，Δ ≤ 100ms，test-log.txt 时间戳相减）；再点按屏幕（任意一页）→ 先见一行“取消传播复查 等待者已取消”。

过：取消后见“长任务已取消”，无需另一次点按即见 tick 行（Δ ≤ 100ms），复查行须为“等待者已取消”；界面不卡死。**不过**：Δ > 100ms，或复查仍“等待者仍挂起”。注：取消只结束任务，不中断平台朗读——语音播完是预期行为，不是没取消。旧口径“复查行出现（无论已取消/仍挂起，如实记录）”自 D-75 H5 起退役。

### V-C4 — 错误传播【已过】

测什么：被等任务 `失败(42, "演示错误")`，等待者以同一错误码 42/同一信息失败，`等待` 后代码不执行。**已过**（2026-12-07 08:18，D-INT-103 包 `6c9d3ff9` 真机：第 6 次与第 13 次点按均出 `失败演示 等待者失败 错误码 42 信息正确`，且 log 里无 `失败等待者恢复（不应出现）`）。旧包（SHA `f876563f…`）3 次均报 `失败演示异常 错误信息不对`——根因是 `==` 对 `文本` 比的是 TdString 指针、不是内容（`td_string_from_utf8` 每次调用都新建堆对象，同文本两次出现是两个不同指针，指针 `==` 恒假；错误码 42 传播本身是通的，进了 `错误码 == 42` 分支）；D-INT-103 包已修（`==`/`!=` 对文本改走运行时 `td_string_eq` 按内容比较，`!=` 再取反；`<`/`<=`/`>`/`>=` 对文本不动，无排序语义定义）。

1. 点按屏幕到第 5 次（轮换到失败演示）→ log 见“失败演示 等待者失败 错误码 42 信息正确”。
2. log 里不得出现“失败等待者恢复（不应出现）”。

过：出“错误码 42 信息正确”且无“不应出现”行；若出“失败演示异常 …”，说明传播的错误码/信息不对，没过。

### V-C5 — UI 线程恢复【已过】

测什么：UI 线程创建的任务，`等待` 后在 UI 线程恢复并更新界面，无 `CalledFromWrongThreadException`、无卡死。**已过**（2026-12-07 07:31，D-INT-102 包 `f876563f` 真机，多轮：`UI 恢复完成` + `UI 恢复 权限已授予`）。

1. 点按屏幕到第 6 次（轮换到 UI 恢复演示）→ 系统弹出录音权限申请框（首次；已授予过时无弹窗，直接出结果）。
2. 点“允许”→ log 见“UI 恢复完成”与“UI 恢复 权限已授予”（拒绝则见“UI 恢复 权限已拒绝”）。

过：点允许后“UI 恢复完成”出现、无 `CalledFromWrongThreadException`、无卡死。注：恢复走权限回调的 UI 线程同步排空（D-70 (ii)）；已授予过时本次点按走快速路径（不等挂起），须先在设置里撤销录音权限重测才算测到恢复路径。本演示无 View 可更新，“界面更新”的可观察形态是 `等待` 后的输出行出现（恢复段在 UI 线程上执行）；工作池完成 → UI 恢复的跨线程路径无唤醒机制，见 D-75，不属本页。

### V-C6 — TTS 朗读完成任务形态【已过（旧口径），D-75 H5 收紧后待复测】

测什么：`等待 语音.朗读("你好")` 在朗读完成后以任务完成，任务侧出“朗读完成”；无引擎时任务立即失败、不静默挂起。**已过**（2026-12-07 06:22，D-INT-101 包真机：启动无 VerifyError、无 `code call $code$0 failed`；`tts init status 0`、`语音合成就绪`；第 2 次点按 `tts speak td-tts-1` → Binder 线程 `tts start/done` → 主线程 `朗读完成`；D-75 的“朗读完成”到达时机本轮主线程同时间戳即出，未阻塞；D-75 H5 起按 V-D75-3 时延口径（见下）复测）。旧包崩溃根因（D-INT-101）：DEX 里 TTS 监听器 `onInit` 首条指令对未定义寄存器 `v2` 做字段访问（ART VerifyError），致创建完毕 @code 抛错、`#语音` 从未赋值；新包已修（`onInit`/`onStart`/`onDone`/`onError` 首条均为 `iget-wide v0, v5`）。

1. 先按 V-C1 的步骤点按一次处理权限（允许；已授予过时直接出结果），等 log 见“语音合成就绪”（TTS 引擎就绪时）。
2. 再点按屏幕到第 2 次（6 次一轮的第 2 次）→ 有引擎手机听到“你好”朗读，log 见“语音朗读开始 td-tts-…”与“语音朗读完成 td-tts-…”（事件侧），任务侧见“朗读完成”。无需另一次点按，事件侧“语音朗读完成”行之后 ≤ 100ms 内见任务侧“朗读完成”。
3. 无引擎手机：第 2 步点按后听不到朗读，log 见“语音合成失败”（就绪失败）与任务侧“朗读失败 语音合成未就绪”。

过：有引擎手机听到朗读且任务侧出“朗读完成”；无引擎手机任务侧出失败信息（不静默挂起、不崩溃）。**D-75 H5 收紧（V-D75-3 时延口径）**：事件侧“语音朗读完成”行（时间 T）之后 ≤ 100ms 内见任务侧“朗读完成”行（test-log.txt 时间戳相减），无需另一次点按；须另一次点按才出现即没过。旧口径“到达时机列为观察项、两种情况都如实报”自 D-75 H5 起退役。

## 第 4 阶段事件 → 任务桥真机验证 V-E1–V-E7（V-E1/V-E2/V-E4/V-E5 已过，V-E3/V-E6/V-E7 待测）

测什么：桥演示包（SHA `1710e20f…`，186,018 字节，`~/workspace/bridge-d75/bridge-demo-d75-1710e20f.apk`；**D-75 重打**：源码与 D-INT-108 包一致，只换 D-75 新运行时，供 V-E1–V-E7 在新运行时上回归；旧包 `df54f146…` 的 V-E 结论是旧运行时下的，勿再以旧包判新运行时；判定口径不变）七步轮换演示。点按屏幕轮换，每 7 次一轮：第 1 次 V-E1 等按键、第 2 次 V-E2 等触摸、第 3 次 V-E3 等广播、第 4 次 V-E4 等加载、第 5 次 V-E5 取消、第 6 次 V-E6 等两次按键、第 7 次 V-E7 共存演示。V-E5 开始后，下一次点按是取消（不计轮换）；V-E4 的失败复查行在下一次点按时先打印（仿 coro-demo 取消传播复查行），再跑当轮演示。**步骤页**：WebView 首页是步骤页（7 步全列、每步“怎么测”写清，点按轮换时自动高亮当前步；V-E4 当步暂切走、测完下一次点按切回），不用再切页面看说明。已修 data: URL 里 # 未转义致白屏（D-INT-107）。**日志文件**：测试日志除 logcat 外还写进应用私有目录 `test-log.txt`（每次启动清空重写，每行带 `HH:MM:SS.mmm` 时间戳），直接 pull：`adb pull /data/data/com.example.bridgedemo/files/test-log.txt`；adb 只用来抓崩溃日志。**顶栏**：步骤页顶部蓝色条是“发送广播”按钮（V-E3 用），白字“发送广播”须完整可见；点按屏幕轮换时**避开顶栏**——点中顶栏只发广播，不推进轮换、不跑复查、不取消。已修蓝条被标题栏盖住致无字（D-INT-108：创建完毕挂 insets 监听把 WebView 下移，蓝条移到标题栏下方；顶栏命中区同步改为 顶移 <= y < 顶移 + 屏高 16%，点蓝条任意处都发广播、不轮换，点蓝条下方仍轮换）。log 抓法同通用做法：`adb logcat -d -s TieDirect > VEx.log`（x 换成项号，如 `VE1.log`）。每项先清 log（`adb logcat -c`），再装包（`adb install -r ~/workspace/bridge-d75/bridge-demo-d75-1710e20f.apk`，先卸载旧包）启动，等 log 见“桥接演示：点按屏幕轮换演示，7 次一轮…”再开始点按。**注意**：七步共用一个点按计数器，测某一页前先数好是第几次点按；中途重装/清数据后计数从 0 开始。**整数出 log 的口径**：语言无整数转文本（见 code-a-demo 注“整数转文本无现成路，逐值判”），按键码/错误码一律逐值判后打字面行（25、24、-6、-2、-1 有名，其余打“其它键”/“错误码其它”）；触摸坐标由运行时在构造结果时打精确数值行 `bridge touch result x=.. y=..`（D-INT-105 新增），故 V-E2 的判定口径改回精确坐标（设计稿 §11.2 的“±20px 内”），四分区区名行 `桥触摸按下 <区>` 保留作交叉检查（区名须与点按所在四分之一区域一致）。

### V-E1 — 等下一次按键【已过 2026-12-07 包 70a5ce01】

测什么：`等待 下一次按键按下()` 在音量下键按下时以按键码 25 恢复，等待者恢复、界面输出按键码。

1. 装包启动，点按屏幕第 1 次 → log 见“桥等按键中 按音量下键”。
2. 按音量下键 → log 先见“事件：按键按下 25”（事件块），再见“桥按键按下 25”（桥恢复）。

过：两行都出现且顺序为事件行在前、桥行在后；系统音量界面出现（按键未被消费，V-E7 同款）。

已过：2026-12-07 16:24–16:25 两轮都对（log `___134_s6f2.log`，pid 15006）：轮 1 按音量下键 25 → “事件：按键按下 25”在前、“桥按键按下 25”在后；轮 2 按 25 同样两行。

### V-E2 — 等下一次触摸按下【已过 2026-12-07 包 70a5ce01】

测什么：`等待 下一次触摸按下()` 在下一次点按时以触摸结果恢复，log 出等待者收到的精确坐标，与点按位置一致（±20px 内）。D-INT-105 修：旧包 `结果.y` 恒为 0、三次点按全判“上区”（log ___133_7iuj.log：(187,1646) 与 (1069,2551) 均应为下区）；新包须见精确坐标行。

1. 点按屏幕到第 2 次（轮换到等触摸）→ log 见“桥等触摸中 再点按屏幕”。
2. 第 3 次点按请点屏幕**左上四分之一区域、避开顶部蓝色发送广播条**（蓝条在标题栏下方，命中区是 顶移 <= y < 顶移 + 屏高 16%，点中只发广播、不推进轮换）。本次点按既是被等的触摸、又轮换到第 3 页：事件块（轮换）先跑、桥后恢复，故先见“桥等广播中 com.example.bridge.PING”（第 3 页开始行），随后见“bridge touch result x=.. y=..”与“桥触摸按下 左上区”。

过：`bridge touch result x=.. y=..` 行的数值与点按位置一致（±20px 内；可与同时间的 `dispatch touch action 0 (x, y)` 行交叉核对）；区名行须与点按区域一致（点左上出“左上区”）；若出“未量到屏幕尺寸”，说明 WebView 尺寸未量到，没过（报 log）。想验其它区：继续轮换回第 2 页（再点 6 次，第 9 次点按），点右下四分之一区域，应出精确坐标（y 大于屏高一半）与“桥触摸按下 右下区”。

已过：2026-12-07 16:24–16:25 六次点按精确坐标全对（log `___134_s6f2.log`，pid 15006），`bridge touch result` 行与同时间 `dispatch touch action 0` 行逐字一致，分区也全对：(843,1512) 右下区、(174,1298) 左上区、(646,1497) 右下区、(1024,906) 右上区、(466,1425) 左下区、(273,2137) 左下区。D-INT-105 修法真机确认。

### V-E3 — 等下一次广播【待测】

测什么：`等待 下一次广播("com.example.bridge.PING")` 在收到该动作广播时以广播结果恢复，log 出 `收到广播 com.example.bridge.PING`。接收器在创建完毕里已注册（仿 permission-demo）；未注册时桥任务以通用码 1 立即失败、不静默挂起。

1. 点按屏幕到第 3 次（轮换到等广播；若刚测完 V-E2，第 3 次点按已轮换到本页，直接做第 2 步）→ log 见“桥等广播中 com.example.bridge.PING”。
2. 不要再点按屏幕其它位置，点页面顶部蓝色“发送广播”条 → log 见“收到广播 com.example.bridge.PING”。

过：点顶栏后见该行；发广播前（只点按到第 3 页、未点顶栏）不得提前出现。注意：桥只等订阅之后的下一次事件（不回放）——订阅前发过的广播不算，须在见“桥等广播中 …”之后再点顶栏。顶栏点按不推进轮换（点按后仍停留在第 3 步），点屏幕其它位置才进第 4 步；V-E4 当步切走页面时顶栏暂不可见（V-E3 在第 3 步，不受影响）。备用：若顶栏点按无反应，仍可用 adb 命令 `adb shell am broadcast -a com.example.bridge.PING -p com.example.bridgedemo`（备用，与按钮同款动作与包名限定）。

未测：2026-12-07 两轮都没发广播（log `___134_s6f2.log` 里无“收到广播”行）。另：该轮 log 暴露二次进入残留——16:25:26 同 pid 第二次 init 打 `broadcast receiver already registered for action com.example.bridge.PING`，接收器表仍指第一实例句柄；已修 D-INT-106（分发走当前活动句柄，销毁当前实例时清空回退），待新包验证。

### V-E4 — 等网页加载完毕 + 失败配对【已过 2026-12-07 包 70a5ce01】

测什么：`等待 下一次网页加载完毕()` 在正常页加载完时恢复、log 出网址；随后加载坏地址，任务失败、log 出事件自带的错误码（R-E7：原样透传 WebView 错误码，不映射为通用码 1；任务侧码须与事件侧码一致）。

1. 点按屏幕到第 4 次（轮换到等加载）→ log 见“桥等加载中”。
2. 随后见“桥加载成功 data:text/html,<h1>桥加载</h1>”（成功路恢复、网址正确），与“事件：网页加载失败 错误码 -6 http://127.0.0.1:9/”（失败路事件侧，坏地址为本机回环未监听端口 `http://127.0.0.1:9/`，无 DNS、无需联网，connect 即拒，预期码 -6）。
3. 等 3 秒，再点按一次屏幕（避开顶部蓝色条，点中顶栏会发广播、不跑复查也不轮换）→ 先见“桥加载失败任务 错误码 -6 与事件一致”（任务侧复查行），再跑第 5 页（见“桥取消演示 再点按屏幕取消”）。

过：成功路恢复且网址正确；失败路任务侧与事件侧错误码一致（预期同为 -6）且不为通用码 1；log 里不得出现“桥加载失败等待者恢复（不应出现）”与“错误码与事件不一致（不应出现）”。若两行码一致但不是 -6（如同为 -2），也算过（透传口径看的是两侧一致、不为 1），请如实报实际码；若第 3 步点按时未见复查行，等 3 秒再点按一次仍不见，报没过（失败未到或复查未触发）。

已过：2026-12-07 16:24–16:25 两轮都对（log `___134_s6f2.log`，pid 15006）：每轮均见加载成功行与“事件：网页加载失败 错误码 -1 http://127.0.0.1:9/”，下一次点按先见“桥加载失败任务 错误码 -1 与事件一致”。实际码为 -1（非 -6），两侧一致且不为 1，按透传口径算过。

### V-E5 — 取消【已过 2026-12-07 包 70a5ce01】

测什么：等按键中取消桥任务（直接取消桥任务本身，E6 终态摘除桥条目），取消后 log 出 `已取消`；再按键无恢复行；重复等按键仍能正常工作（表未泄漏）。

1. 点按屏幕到第 5 次（轮换到取消演示；若刚测完 V-E4，第 3 步的点按已轮换到本页，直接做第 2 步）→ log 见“桥取消演示 再点按屏幕取消”与“桥等按键中 按音量下键”。此后不要按音量键。
2. 再点按一次屏幕（取消，不计轮换）→ log 见“桥等按键已取消”。
3. 按音量下键 → log 只见“事件：按键按下 25”（事件块照常），不得见“桥按键按下 25”（无恢复行、无完成行）。
4. 继续点按屏幕轮换回第 1 页（取消后第 1 次点按是第 6 页、第 2 次是第 7 页、第 3 次回到第 1 页）→ 见“桥等按键中 按音量下键”；按音量下键 → 应再见“桥按键按下 25”。

过：第 2 步出“桥等按键已取消”；第 3 步再按键无桥恢复行；第 4 步重复等按键仍出“桥按键按下 25”。若第 2 步出“桥等按键已完成 取消无效”，说明第 1、2 步之间按过音量键（等待者已恢复），重测本项。

已过：2026-12-07 16:24–16:25 两轮（log `___134_s6f2.log`，pid 15006）：轮 1 见“桥等按键已取消”；轮 2 取消后按音量上键 24，只见“事件：按键按下 24”、无桥恢复行（补全了取消后按键的一半）；取消后继续轮换，第 6 页两次订阅正常登记。

### V-E6 — 多等待者【待测】

测什么：两个任务同等一次按键（广播语义，设计稿 §7），按一次音量下键，两个等待者都恢复、按键码相同。

1. 点按屏幕到第 6 次（轮换到等两次按键）。建议重装包、从第 1 次点按重新数到第 6 次；若从 V-E5 末尾（第 1 页）继续，须再点按 6 次才到第 6 页——其中第 5 次点按经过第 5 页的取消（不计轮换），第 6 次才到第 6 页。→ log 见“桥等两次按键 按一次音量下键”与两行“桥等按键中 按音量下键”（两次订阅）。
2. 按**一次**音量下键 → log 见两行“桥按键按下 25”。

过：只按一次键，出两行恢复行、按键码相同（同为 25）；只出一行或两行码不同，没过。

未测：2026-12-07 两轮只见两行“桥等按键中”（两次订阅已登记），没在两个等待者挂起时按音量键。

### V-E7 — 事件块共存【待测】

测什么：同一按键既有事件块又有桥等待，事件块 log 先出现、桥恢复 log 后出现；系统音量界面仍出现（桥不消费事件，设计稿 §8）。

1. 点按屏幕到第 7 次（轮换到共存演示；若刚测完 V-E6，继续点按 1 次即到第 7 页）→ log 见“桥共存演示 按音量下键”与“桥等按键中 按音量下键”。
2. 按音量下键 → log 先见“事件：按键按下 25”，再见“桥按键按下 25”；同时屏幕出现系统音量界面。

过：两行顺序为事件行在前、桥行在后，且系统音量界面出现。若桥行在事件行之前，或音量界面不出现，没过。

未测：2026-12-07 两轮第 7 步后都没按音量键。

## 第 4 阶段桥第二批真机验证 V-E8–V-E14（待测）

测什么：桥第二批（设计稿 `stage4/STAGE4-BRIDGE-BATCH2-DESIGN.md` §16.2）：4 个新桥方法（组合发起 + 等待获得返回数据、悬浮窗触摸、语音合成就绪粘性、网页加载进度阈值 + 完毕/失败配对）与 10 个桥方法的超时重载（`TD_TASK_TIMEOUT` = -3）。演示 `examples/bridge2-demo/`（包名 `com.example.bridge2demo`，不改 bridge-demo 的 8 步轮换，另起 8 步）：点按屏幕轮换，每 8 次一轮：第 1 次 V-E8 等返回数据、第 2 次 V-E9 等悬浮窗触摸、第 3 次 V-E10 等语音合成就绪、第 4 次 V-E11 等网页加载进度、第 5 次 V-E12 超时、第 6 次 V-E13 粘性、第 7 次 V-E14 超时等待的取消、第 8 次等按键后退出（销毁失败判据同 V-B2-1）。**子步点按不计轮换**：第 1 步两腿（选图成功 + 选择器 BACK 失败）、第 4 步三腿（等 50、等 100、坏地址失败）、第 5 步两腿（3 秒超时 + 2 秒内按键对照），子步点按只跑本腿、不推进轮换、不重载步骤页。两包：bridge2-demo 原生载体包（SHA `a414b74c…`，225,791 字节，`~/workspace/bridge2/bridge2-demo-native-a414b74c.apk`）、bridge2-demo 安卓窗口载体包（SHA `236afb08…`，226,747 字节，`~/workspace/bridge2/bridge2-demo-activity-236afb08.apk`）；中文名副本 `~/workspace/bridge2/bridge2-native/桥接演示二.apk` 与 `~/workspace/bridge2/bridge2-activity/桥接演示二.apk`，逐字节一致；两载体包同包名，测前须先卸载另一载体包再装。**log 抓法**：`adb pull /data/data/com.example.bridge2demo/files/test-log.txt`，每次启动清空重写，每行带 `HH:MM:SS.mmm` 时间戳。**注意**：八步共用一个点按计数器，测某一页前先数好是第几次点按；中途重装/清数据后计数从 0 开始；失败腿的复查行在下一次点按时先打印（仿 bridge-demo V-E4），再跑当轮演示。**整数出 log 的口径**：语言无整数转文本，进度值/按键码/错误码一律逐值判后打字面行；进度完成行本身即证明已达阈值（运行时按 ≥ 阈值匹配），进度数值不打印——测试说明的“完成行”判据即阈值判据。**同值不同域**：`RESULT_OK` = -1（V-E8 的结果码 -1 是“选择器成功返回”）与 `TD_TASK_CANCELLED` = -1（任务取消码）同值不同域，勿混淆；超时码是 -3，与两者都不同。

### V-E8 — 等获得返回数据【待测】

测什么：组合发起 + 等待（设计稿 §5）：`等待 下一次获得返回数据(意图)` 先发起选图器、再登记等待；选一张图回 demo，结果码 -1（RESULT_OK）且数据为所选图的 URI；再跑一次、选择器里按 BACK，任务以通用码 1 失败（结果码 ≠ RESULT_OK → 通用码 1 失败）。

1. 装包启动，点按屏幕第 1 次 → 选图器打开（系统图片选择界面），log 见“桥接演示二”步骤页第 1 步。选一张图 → 回 demo，log 见“返回数据结果码 -1 数据 content://…”（数据为所选图的 URI；若手机里一张图也没有，成功腿记不可测，继续做第 2 步的失败腿）。
2. 点按屏幕第 2 次（子步，不计轮换）→ 选图器再打开；按 BACK 退出选择器（不要选图）→ 回 demo，任务失败，本次点按无复查行（失败发生在等待中，方法已死亡）。
3. 点按屏幕第 3 次 → 先见复查行“返回数据失败 错误码 1（选择器取消）”，再轮换到第 2 步（V-E9）。

过：成功腿见“返回数据结果码 -1 数据 content://…”；失败腿下次点按先见复查行“返回数据失败 错误码 1（选择器取消）”。不过：成功腿结果码不是 -1，或失败腿复查行码不是 1，或复查行不出（等待者未失败、或失败没记 log）。注意：结果码 -1 是 RESULT_OK，不是任务取消码；任务失败时看的是复查行的“错误码 1”，不是结果码。

### V-E9 — 等悬浮窗触摸【待测】

测什么：`等待 下一次悬浮窗触摸()` 两次顺序等待表达一次点按（设计稿 §6）：先等 DOWN（动作 0），再等 UP（动作 1）；动作与坐标以 log 的 `overlay touch action %d (%d, %d)` 行为准（±20px），演示另打四分区区名交叉核对。

**前置（必做）**：先在系统设置授予“在其他应用上层显示”权限（设置 → 应用 → 桥接演示二 → 在其他应用上层显示 → 允许），再开始点按。悬浮窗在第 2 步懒建（点按进第 2 步时才建窗）；未授权限时建窗抛 SecurityException、启动即崩。未授权限记本项不可测，不要点进第 2 步。

1. 点按屏幕到第 3 次（轮换到第 2 步；若刚测完 V-E8，第 3 次点按已轮换到本页，直接做第 2 步）→ log 见“等悬浮窗触摸 点悬浮窗”，屏幕上出现“悬浮窗”小字（悬浮窗已建）。
2. 点“悬浮窗”小字（一次点按）→ log 见“悬浮窗触摸 第一次 动作 0 <区>”与“悬浮窗触摸 第二次 动作 1 <区>”，另有 `overlay touch action 0 (x, y)` 与 `overlay touch action 1 (x, y)` 两行。
3. 点按屏幕其它位置（避开悬浮窗小字）→ 轮换到第 3 步（V-E10）。

过：两次等待行动作分别为 0 与 1，区名与所点位置的四分之一区域一致；`overlay touch` 两行的坐标与所点位置一致（±20px）。不过：只出一行（DOWN 或 UP 缺失），或动作不是 0/1，或区名与所点区域不符。注意：点悬浮窗小字不推进轮换（触摸落在悬浮窗上，不到 WebView）；点按屏幕其它位置才进下一步；若第 2 步点按后悬浮窗小字未出现，先查是否已授权限，再报 log。

### V-E10 — 等语音合成就绪【待测】

测什么：`等待 下一次语音合成就绪()` 在 TTS onInit 到达时以状态值恢复（设计稿 §7）。TTS 对象在创建完毕里已建，onInit 早到正是粘性场景：已就绪时调用即立即完成。**判据是任务完成、状态值与事件行一致，不是状态必须为 0**（状态非 0 也完成，状态即结果）。

1. 点按屏幕到第 4 次（轮换到第 3 步；若刚测完 V-E9，第 3 步的点按已轮换到本页，直接做第 2 步）→ log 见“等语音合成就绪”，随后见“语音合成就绪 状态 0”（或“状态 -1”/“状态其它”，以事件行为准）。
2. 查 log 里的 `tts init status` 行（创建完毕时那行）：任务完成行的状态值须与该行一致。

过：任务完成行出现，状态值与 `tts init status` 行一致。无 TTS 引擎的手机上状态为 -1（“语音合成就绪 状态 -1”），只要与事件行一致也算过（状态即结果，不是“必须为 0”）。不过：任务不完成（无完成行），或状态值与事件行不一致。

### V-E11 — 等网页加载进度【待测】

测什么：`等待 下一次网页加载进度(目标进度)` 等一次 ≥ N（设计稿 §8）：等 50 腿订阅后加载测试页，进度 ≥50 即完成（完成行本身即证明已达阈值；另打“满格/未满”分桶：进度 == 100 时满格，区分跳值直达 100 的情形）；等 100 腿完成行进度 = 100（不论是进度事件的 100 还是完毕配对的 100）；坏地址腿订阅后加载 `http://127.0.0.1:9/`，失败事件（11）到达时任务以事件自带的错误码失败（E7 推广，R-E7 原样透传，不映射为通用码 1）。

1. 点按屏幕到第 5 次（轮换到第 4 步）→ log 见“等进度到 50”，测试页开始加载；随后见“进度到 50 完成 未满”或“进度到 50 完成 满格”（两行都算过：未满 = 中间进度 ≥50 先到，满格 = 跳值直达 100）。
2. 点按屏幕第 6 次（子步，不计轮换）→ log 见“等进度到 100”，测试页再次加载；随后见“进度到 100 完成”。
3. 点按屏幕第 7 次（子步，不计轮换）→ log 见“等进度失败 坏地址”，坏地址开始加载；随后见事件行“事件：网页加载失败 错误码 -6 http://127.0.0.1:9/”（码以实际为准，-6/-2/-1 皆可），任务失败，本次点按无复查行。
4. 点按屏幕第 8 次 → 先见复查行“进度失败任务 错误码 -6 与事件一致”（码须与第 3 步的事件行一致；若事件码是 -2/-1，复查行相应为 -2/-1；码为 1 时复查行是“进度失败任务 错误码 1 与事件一致（通用码 不应出现）”，记不过），再轮换到第 5 步（V-E12）。

过：三腿完成行/复查行齐全；失败腿任务侧与事件侧错误码一致且不为通用码 1；log 里不得出现“进度失败等待者恢复（不应出现）”与“进度失败任务 错误码与事件不一致（不应出现）”。不过：等 50/等 100 腿无完成行，或失败腿复查行码与事件码不一致、或为 1。注意：data: URL 加载也会触发完毕配对（alt success → 100），故两腿在最坏情况下仍能完成；50 腿的“满格”不是失败，是跳值直达 100 的正常情形。

### V-E12 — 超时【待测】

测什么：`等待 下一次按键按下(3000)` 在 3 秒内无按键时以 `TD_TASK_TIMEOUT` = -3 失败（设计稿 §9）；对照腿：2 秒内按音量下键 → 正常完成、不得见 -3。超时是下限保证，不断言精确毫秒（等满 3 秒以上再点按读复查行）。

1. 点按屏幕到第 8 次（轮换到第 5 步；若刚测完 V-E11，第 8 次点按已轮换到本页，直接做第 2 步）→ log 见“等按键 3 秒超时 3 秒内不按键”。**3 秒内不要按任何键**。
2. 从第 8 次点按起等满 3 秒以上，再点按屏幕第 9 次 → 先见复查行“超时 错误码 -3”，再进对照腿（子步，不计轮换），log 见“等按键超时对照 2 秒内按音量下键”。**若第 9 次点按未见 -3 行，说明点早了（旧任务仍挂起、已被对照腿的任务覆盖），超时腿本轮未验——重装从头再测 V-E12，不要继续往下测。**
3. 点按 9 后 2 秒内按音量下键 → 任务完成（无完成行直接打印，复查行在下次点按时出）。**若 3 秒内没按，对照任务也会超时失败，点按 10 会出“超时 错误码 -3”，说明对照腿失败、重测。**
4. 点按屏幕第 10 次 → 先见复查行“超时对照 已完成（按键先到，无 -3）”，再轮换到第 6 步（V-E13）。

过：超时腿复查行“超时 错误码 -3”；对照腿复查行“超时对照 已完成（按键先到，无 -3）”。不过：超时腿无 -3 行（点早了按第 2 步重测），或对照腿复查行是 -3（3 秒内没按键），或对照腿无复查行。

### V-E13 — 粘性【待测】

测什么：已就绪后再次调用 `下一次语音合成就绪()` 即立即完成（设计稿 §10 粘性总则：只给状态型事件粘性），不得见第二次 onInit。

1. 点按屏幕到第 10 次（轮换到第 6 步；若刚测完 V-E12，第 10 次点按已轮换到本页，直接做第 2 步）→ log 见“等语音合成就绪”，随后立即见“语音合成就绪 状态 0”（或与 V-E10 一致的状态值；不得等 TTS 事件、不得见新的 `tts init status` 行）。
2. 数 log 里的 `tts init status` 行：全轮（自启动起）须恰好 1 行（创建完毕时那行）。

过：第二次调用立即完成（完成行紧跟开始行，无等待），且 `tts init status` 行全轮只有 1 行。不过：第二次调用等了才完成（有新的 `tts init status` 行），或 `tts init status` 行多于 1 行。

### V-E14 — 超时等待的取消【待测】

测什么：`等待 下一次按键按下(10000)` 在 10 秒超时前点按取消（仿 bridge-demo V-E5：运行中点按即取消，不计轮换），取消后 log 出“超时等待已取消”；10 秒到时不得见 -3；重复等按键仍能正常工作（见退出步）。

1. 点按屏幕到第 11 次（轮换到第 7 步；若刚测完 V-E13，第 10 次点按已轮换到本页，再点 1 次即到第 7 步）→ log 见“等按键 10 秒超时 再点按取消”。**10 秒内不要按音量键。**
2. 点按 11 后 2 秒内再点按屏幕第 12 次（取消，不计轮换）→ log 见“超时等待已取消”。
3. 从第 11 次点按起等满 10 秒（期间 log 里不得出现超时 -3 行），再点按屏幕第 13 次 → 先见复查行“超时等待已取消 10 秒到时无 -3”，再轮换到第 8 步（等按键后退出）。**若第 13 次点按提前了（未满 10 秒），复查行不能算数——以 log 为准：满 10 秒后 log 里无 -3 行即算过。**

过：第 12 次点按出“超时等待已取消”；满 10 秒后复查行“超时等待已取消 10 秒到时无 -3”；log 里全程无 -3 行。不过：取消后仍见 -3（计时器未跳过已取消任务），或第 12 次点按出“超时等待已完成 取消无效”（第 11、12 次点按之间按过音量键，等待者已恢复，重测本项）。

### 退出步 — 等按键后退出 + 销毁失败（V-B2-1 同款判据）【待测】

测什么：挂起的桥等待者在 activity 销毁时以通用码 1 失败（V-B2-1 同款判据）；V-E14 的“重复等按键仍能正常工作”在本步验证。

1. 点按屏幕到第 13 次（轮换到第 8 步；若刚测完 V-E14，第 13 次点按已轮换到本页，直接做第 2 步）→ log 见“桥等按键后退出 按 BACK 退出，重进读 log”。
2. 按音量下键 → log 见“桥按键按下 25”（新的按键等待者在 V-E14 取消后仍能正常登记与完成——这就是 V-E14 的重复证明）。
3. 点按屏幕第 14 次 → 轮换回第 1 步，选图器打开；按 BACK 退出选择器（不要选图）。
4. 点按屏幕第 15 次 → 先见复查行“返回数据失败 错误码 1（选择器取消）”，再轮换到第 2 步（悬浮窗等待者挂起）。
5. 按 BACK 退出应用（不要按音量键——按音量键会正常完成等待者，不走销毁失败路）。
6. 重进应用，读 test-log.txt。

过：log 有“bridge waiters failed on destroy: count=1 code=1”一行（等待者数 ≥1、码 1）；第 2 步见“桥按键按下 25”；无崩溃。不过：无销毁失败行，或第 2 步无“桥按键按下 25”（取消后重订阅失效），或出现“桥按键按下”以外的完成行。注意：第 5 步 BACK 时挂起的是第 2 步的悬浮窗等待者（第 1 步的腿已在第 4 步 BACK 选择器时失败），故 count=1 是预期；若 count>1，报实际数（另有等待者未摘除，记为发现）。

### V-G 回归 + V-DBG 搭车【待测】

测什么：桥第二批未改任务组行为（V-G1–V-G4 仍全过）与 debug 标识（每包验 V-DBG-1 与 V-DBG-3；V-DBG-6 仍暂缓，旋转暂时测不了）。

1. 装 taskgroup-demo 本批包（SHA `b94dbafb…`，195,405 字节，`~/workspace/dint119/taskgroup-demo-dint119-b94dbafb.apk`；源码不动，含第二批修法与 D-INT-118/119 修法），按 V-G1–V-G4 的步骤重跑（点按屏幕 4 次一轮）。
2. 每包 bridge2-demo：启动后看右上角斜向红缎带（白字 `DEBUG` 全文、暗红、系统字体）→ 点缎带展开面板（标题 `TieDirect Performance` + `LIVE` + FPS/FRAME/BLIT/CMDS 四卡）、再点收起（判据同 V-DBG-1/V-DBG-3）。

过：V-G1–V-G4 全过；两载体包缎带均可见、点按均展开/收起。V-DBG-6 转屏收起仍暂缓，不测。

## 第 4 阶段 D-75 真机验证 V-D75-1–V-D75-3（待测）

测什么：D-75 Handler 唤醒通道（设计稿 `stage4/STAGE4-D75-DESIGN.md` §8）：Activity 载体上，取消传播、池 → UI 恢复、TTS 完成到达三项不再等下一次 UI 事件，均在 ≤ 100ms 内经 `task ui resume tick` 排空。d75-demo 包（SHA `a0f002a7…`，163,619 字节，`~/workspace/d75-demo-dint109/d75-demo-a0f002a7.apk`）两页轮换；coro-demo 新包（SHA `4266843a…`，163,336 字节，`~/workspace/coro-d75/coro-demo-d75-4266843a.apk`）供 V-D75-1/V-D75-3 与 V-C 回归。**时延读法**：test-log.txt 每行带 `HH:MM:SS.mmm` 时间戳，两行时间戳相减即 Δ（毫秒），不用另接计时器；log 抓法：`adb pull /data/data/com.example.d75demo/files/test-log.txt`（d75-demo）与 `adb pull /data/data/com.example.corodemo/files/test-log.txt`（coro-demo），每次启动清空重写。**无引擎手机**：V-D75-1/V-D75-3 在该机上不可测（与 V-C3/V-C6 同款），跳过，只测 V-D75-2（池恢复不依赖 TTS）。**注意**：d75-demo 两页共用一个点按计数器，测某一页前先数好是第几次点按；中途重装/清数据后计数从 0 开始；两页运行中再点按不推进轮换（见“池恢复进行中 请稍候”/“朗读进行中 请稍候”），等当页跑完再点按。

### V-D75-1 — 取消传播时延【待测】

测什么：取消点按的同一轮交互内（无需另一次点按），等待者以已取消完成，时延 ≤ 100ms。

1. 装 coro-demo 新包（先卸载旧包 `95cd1a8c…` 再装，不要覆盖安装），启动，等 log 见“协程演示：点按屏幕轮换演示，6 次一轮…”再开始点按。
2. 点按屏幕到第 4 次（轮换到开始长任务）→ 听到长句朗读，log 见“长任务开始 朗读中 再点按屏幕取消”。（无 TTS 引擎时见“长任务未开始 朗读未就绪”，本项在该机上不可测，跳过，只测 V-D75-2。）
3. 朗读中再点按屏幕 → log 见“长任务已取消”（时间 T）；等待者当时多半仍见“等待者仍挂起 等 tick 排空”（同步检查在 tick 之前）。
4. 不要再点按，等 → log 里即见“task ui resume tick: drained 1”（时间 T+Δ）。
5. 再点按一次屏幕（任意一页）→ 先见一行“取消传播复查 等待者已取消”。

过：无需另一次点按即见 tick 行，且 Δ ≤ 100ms；复查行须为“等待者已取消”。不过：Δ > 100ms，或复查仍“等待者仍挂起”。注：取消只结束任务，不中断平台朗读——语音播完是预期行为。

### V-D75-2 — 池 → UI 空闲恢复【待测】

测什么：后台任务完成、UI 归属等待者在空闲时恢复（无需点按、无需下一次 UI 事件），时延 ≤ 100ms。

1. 装 d75-demo 包，启动，等 log 见“D75演示：点按屏幕轮换演示，2 次一轮…”再开始点按；步骤页应列 2 步、第 1 步高亮。
2. 点按屏幕第 1 次 → log 见“池任务已启动”，界面切到触发页（“池加载”）；不要再点按屏幕，等。
3. log 里见“池任务完成”（后台完成，时间 T）与“池恢复完成”（UI 恢复，时间 T+Δ），界面切回步骤页、步骤 1 下见“池恢复完成”。

过：无需点按即见两行，且两行时间戳差 ≤ 100ms；界面见“池恢复完成”。不过：须点按/须等下一次事件才出现，或差 > 100ms。注：本页的后台完成方是 `@异步方法(独立线程=真)` 任务（语言层目前无直通共享工作池的提交 API，见 d75-demo 页头注释）；工作池恢复与独立线程恢复走同一条唤醒路（非 UI 线程完成 → Handler.post → tick 排空），故本页验证的正是“后台完成 → UI 空闲恢复”。若点按后只见“池任务已启动”、久等不见“池任务完成”，先看 test-log.txt 里有无“池加载失败”（触发页加载失败会清轮换守卫并打该行），报 log。**D-INT-109（2026-12-08）**：旧包 `94109fd3…` 的 V-D75-2 卡在“池加载”不动——d75-demo 漏了 `setWebViewClient`（WebView 默认 client 是空操作，`onPageFinished` 永不到达，桥的加载等待者永不完成）；修后包已补这一行（创建完毕，照 bridge-demo），只改 d75-demo，未动 D-75 机制；旧包已作废，请用新包 `a0f002a7…` 重测。

### V-D75-3 — TTS 完成到达时延【待测】

测什么：Binder 线程到达的朗读完成，同样立即恢复（无需另一次点按），事件侧与任务侧时延 ≤ 100ms。

1. 装 coro-demo 新包（同 V-D75-1），启动；先按 V-C1 的步骤点按一次处理权限（允许；已授予过时直接出结果），等 log 见“语音合成就绪”（TTS 引擎就绪时）。
2. 再点按屏幕到第 2 次（6 次一轮的第 2 次）→ 有引擎手机听到“你好”朗读，log 见事件侧“语音朗读开始 td-tts-…”与“语音朗读完成 td-tts-…”（时间 T）。
3. 无需另一次点按，事件侧“语音朗读完成”行之后 ≤ 100ms 内见任务侧“朗读完成”行（时间 T+Δ）。

过：听到朗读且任务侧出“朗读完成”，Δ ≤ 100ms。无引擎手机：第 2 步点按后听不到朗读，log 见“语音合成失败”与任务侧“朗读失败 语音合成未就绪”，本项在该机上不可测，跳过。**不过**：须另一次点按才出现任务侧行，或 Δ > 100ms。也可在 d75-demo 第 2 页复核同一时延（点按到第 2 次，步骤页第 2 步高亮；事件侧与任务侧行同在 `com.example.d75demo` 的 test-log.txt 里相减）。

## 第 4 阶段任务组真机验证 V-G1–V-G4（待测）

测什么：任务组（设计稿 `stage4/STAGE4-CORO-DESIGN.md` §3.3，决策 S4-C4/S4-C12；第 4 阶段 C8 已实现、主机套件已覆盖，本轮是首次真机验证）：`创建 任务组()`、`组.启动(异步调用)`、`等待 组.全部完成()`、`组.取消全部()`。taskgroup-demo 包（SHA `a95fdb2b…`，177,117 字节，`~/workspace/taskgroup-demo/任务组演示.apk`）四步轮换。**log 抓法**：`adb pull /data/data/com.example.taskgroupdemo/files/test-log.txt`，每次启动清空重写；每行带 `HH:MM:SS.mmm` 时间戳。**注意**：四步共用一个点按计数器，测某一项前先数好是第几次点按；中途重装/清数据后计数从 0 开始；V-G3 启动后下一次点按是取消（不计轮换），取消后下一次点按先印复查行、再跑当轮演示；V-G2 的复查行也在下一次点按开头先印。组员挂起原语：V-G1/V-G2/V-G4 与 d75-demo 同款（等一次网页加载，订阅在先、触发页加载在后），不依赖 TTS 引擎；V-G3 组员等一个永不发送的广播（若等网页加载，启动点按的步骤页加载会在订阅后先完成组员、取消落空），任何手机都能测。点按后界面会切到触发页（“组加载”），V-G1 完成后切回完成页，V-G2/V-G4 的触发页留到下一次点按（点按处理先切回步骤页），以 log 行为准、不用等界面。

### V-G1 — 全部完成【待测】

测什么：组内两名组员全部成功，`全部完成` 的等待者恢复。

1. 装 taskgroup-demo 包，启动，等 log 见“任务组演示：点按屏幕轮换演示，4 次一轮…”再开始点按；步骤页应列 4 步、第 1 步高亮。
2. 点按屏幕第 1 次 → 界面切到触发页（“组加载”）；不要再点按，等 log 见“成员甲 完成”“成员乙 完成”“组全部完成 成员全部成功”三行，界面切回完成页、步骤 1 下见“组全部完成 成员全部成功”。

过：三行全有，且须按“成员甲 完成”→“成员乙 完成”→“组全部完成 成员全部成功”的顺序（等待者只在全部成员终态后恢复）；界面见完成页。不过：缺任一行、顺序不对，或只见“组已启动”类行而久等无完成行（先看 test-log.txt 里有无其它错误行，报 log）。

### V-G2 — 首个失败【待测】

测什么：一个组员失败，组等待者以首个成员的失败失败（错误码 42、信息“组员失败”），且等待者等全部成员终态后才失败（不是立即失败）。

1. 点按屏幕到第 2 次 → 界面切到触发页；等 log 见“成员甲 开始 将失败”“成员乙 完成”。
2. 再点按一次屏幕（第 3 次，轮换到取消全部）→ 开头先见复查行。

过：复查行须为“组等待者失败 错误码 42 信息正确”，且该行在“成员乙 完成”行之后（复查在下一次点按开头印，天然在后；若复查行在“成员乙 完成”之前、或错误码/信息不对，即等待者没等全部成员、或首个失败记错，没过）。不过：复查行是“组等待者失败异常 …”（错误码不对 / 错误信息不对 / 等待者未完成），或 log 里出现“组失败等待者恢复（不应出现）”。

### V-G3 — 取消全部【待测】

测什么：`取消全部()` 后组员以已取消完成，等待者恢复为已取消；组员被取消后不跑剩余段。

1. 点按屏幕到第 3 次（承接 V-G2 的复查行之后）→ log 见“组已启动 成员挂起中 再点按取消”；不要触发页面加载（本步不切触发页），组员保持挂起。
2. 再点按屏幕 → log 见“已调用取消全部”。
3. 再点按一次屏幕（第 4 次，轮换到离开作用域）→ 开头先见复查行。

过：复查行须为“组等待者已取消”；且“组已启动”行与复查行之间不得出现“成员甲 完成”/“成员乙 完成”（组员被取消、剩余段不跑）。不过：复查行是“组等待者取消异常 …”，或期间出现任一成员完成行（取消落空、组员先完成了）。

### V-G4 — 组离开作用域任务继续运行【待测】

测什么：组对象离开作用域后，已启动的任务继续跑完（设计稿 §3.3 写死：不自动杀死）。

1. 点按屏幕到第 4 次（承接 V-G3 的复查行之后）→ 界面切到触发页；log 见“任务组已离开作用域 任务继续运行”，之后见“成员丙 完成”“成员丁 完成”。

过：两行成员完成行全有，且都在“任务组已离开作用域 任务继续运行”行之后。不过：缺任一行，或成员完成行在作用域行之前（组员没等作用域离开就跑完了，测的不是本项）。

## 第 4 阶段第一批真机验证 V-N1–V-N3、V-T1–V-T3、V-C1-native（待测）

测什么：通知任务形态（设计稿 `stage4/STAGE4-BATCH1-DESIGN.md` §3、§8.1；S4-B1-1/S4-B1-4/S4-B1-5/S4-B1-8 均按推荐 (a)：发送完成即完成、固定默认渠道、发送不自动申请权限、框架 drawable 小图标）+ 语音朗读停止事件（设计稿 §4、§8.2；S4-B1-2 (c) 事件块 + 桥方法、S4-B1-3 (a) 一个参数、S4-B1-6 (a) 不做显式停止 API）+ V-C1 原生窗口搭车验证（设计稿 §5、§8.3；只验不改）。三包：notify-demo 包（SHA `701b44e3…`，169,329 字节，`~/workspace/notify-demo/notify-demo-b1-701b44e3.apk`）、ttsstop-demo 包（SHA `d13b43bd…`，175,775 字节，`~/workspace/ttsstop-demo/ttsstop-demo-b1-d13b43bd.apk`）、coro-demo 原生载体包（SHA `cac1d793…`，166,244 字节，`~/workspace/coro-native/coro-demo-native-cac1d793.apk`；与 D-75 安卓窗口包同一份源码，只换 `--carrier native` 重打，源码不动）。**log 抓法**：`adb pull /data/data/<包名>/files/test-log.txt`（notify-demo 为 `com.example.notifydemo`，ttsstop-demo 为 `com.example.ttsstopdemo`，coro-demo 为 `com.example.corodemo`），每次启动清空重写；每行带 `HH:MM:SS.mmm` 时间戳。**注意**：各演示三步共用一个点按计数器，测某一项前先数好是第几次点按；中途重装/清数据后计数从 0 开始；V-N2/V-T1/V-T2 的失败复查行在下一次点按开头先印（印完再跑当轮演示）。notify-demo 的通知标题与正文写死在演示里（标题“通知标题一”/“通知标题二”、正文“通知任务形态演示正文”）；ttsstop-demo 的长文本共 74 字（“这是一段很长的朗读文字，用来演示语音朗读停止事件。请在朗读结束之前把它冲掉，这样就能看到停止事件出现。朗读还在继续，请不要着急，慢慢听它读完这段话。”），正常朗读约 15–20 秒，远大于两次点按的间隔——第 1/2 步的冲掉发生在同一点按内（长朗读刚起即被“你好”短朗读冲掉），第 3 步取消后须等约 15–20 秒才见朗读完成行。coro-demo 原生载体包与安卓窗口包同包名，测 V-C1-native 前须先卸载安卓窗口包；测完如需再测 V-C1–V-C6 安卓窗口项，须重装安卓窗口包（SHA `4266843a…`）。

### V-N1 — 通知任务形态全流程【待测】

测什么：`等待 请求权限("android.permission.POST_NOTIFICATIONS")` 允许后，`等待 发送通知(...)` 任务完成；下拉通知栏亲眼看到通知（设计稿 §10 风险 1：log 行“通知已发送”只证明 `notify()` 未抛错，不证明通知栏真的显示了——系统可能因渠道重要度、勿扰模式、厂商策略折叠通知，判定以亲眼看到为准，截图为证）。

1. 全新安装 notify-demo 包（权限未授予；已授予过时先在设置里撤销通知权限，或重装），启动，等 log 见“通知演示：点按屏幕轮换演示，3 次一轮…”再开始点按；步骤页应列 3 步、第 1 步高亮。
2. 点按屏幕到第 2 次 → 系统弹出通知权限申请框，点“允许”→ log 见“通知权限已授予”。
3. 点按屏幕到第 3 次 → log 见“通知已发送”；下拉通知栏，应可见一条通知，标题“通知标题一”、正文“通知任务形态演示正文”。

过：log 见“通知权限已授予”与“通知已发送”，且下拉通知栏可见一条通知、标题与正文与演示写的一致。不过：第 3 步 log 是“通知发送失败 …”（若第 2 步点的是“拒绝”，那是 V-N2 的口径，不是 V-N1 没过——重装再测允许路径）；或 log 行齐全但通知栏看不到通知（设计稿 §10 风险 1 的情形，报截图与机型设置，另议）。

### V-N2 — 未授权时发送任务以 -1 失败【待测】

测什么：未授予通知权限时 `发送通知` 任务立即以 -1 失败（设计稿 §3.2；发送不自动申请权限，S4-B1-5 (a)）。

1. 全新安装 notify-demo 包（权限未授予；已授予过时先在设置里撤销通知权限，或重装），启动，等 log 见启动行。
2. 直接点按屏幕第 1 次（不先申请权限就发送）→ log 见“通知发送失败 错误码 -1”；通知栏无新通知；应用不崩。

过：见“通知发送失败 错误码 -1”，通知栏无新通知，应用不崩。不过：出“通知已发送”（说明权限其实已授予，本项没测到——撤回权限重测）；或应用崩溃。

### V-N3 — 同 id 覆盖【待测】

测什么：固定通知 id 1，第二条通知覆盖第一条（设计稿 §3.3 S4-B1-N6）。

1. V-N1 通过后（通知栏已有一条标题“通知标题一”的通知），继续点按屏幕轮换回第 3 步：再点 3 次（第 4 次是第 1 步——已授予时直接发送标题一、再见一次“通知已发送”；第 5 次是第 2 步——已授予时直接出结果、无弹窗；第 6 次是第 3 步）→ 第 6 次点按后 log 再见“通知已发送”。
2. 下拉通知栏。

过：通知栏仍只有一条通知，标题为第二次的标题“通知标题二”；log 里“通知已发送”至少出现两次（轮换途中第 1 步多发一次是预期）。不过：通知栏出现两条通知（id 未固定、覆盖未生效）；或标题仍是“通知标题一”（第二次发送没盖掉第一次）。

### V-T1 — 停止事件块【待测】

测什么：长朗读被短朗读冲掉（QUEUE_FLUSH）时停止事件块跑；同时被冲话语的朗读任务以通用码 1 失败（D-77 (b) 既有行为）。**仅限有 TTS 引擎的手机**（与 V-C6 同款口径）。

1. 装 ttsstop-demo 包，启动，等 log 见“语音停止演示：点按屏幕轮换演示，3 次一轮…”与“语音合成就绪”（有引擎时；若见“语音合成失败”，本演示在该机上不可测，跳过）。
2. 点按屏幕第 1 次 → 听到长文本开头随即被“你好”冲掉（短朗读只读“你好”）；log 见“语音朗读停止 <长文本编号>”（编号形如 `td-tts-…`）。
3. 再点按一次屏幕（第 2 次，轮换到桥等停止）→ 开头先见复查行。

过：停止行出现，且其编号与随后短文本的“语音朗读完成”行编号不同（停止的是长文本、不是短文本）；复查行须为“长朗读任务失败 错误码 1”。不过：复查行是“长朗读任务失败异常 …”（错误码不对 / 任务成功 / 任务未完成）；或无停止行（冲掉发生在长朗读完成之后——同一点按内即冲掉，正常不应发生；若出现，报 log 与点按节奏）。

### V-T2 — 桥 `下一次语音朗读停止`【待测】

测什么：`等待 下一次语音朗读停止()` 在冲掉时以话语编号恢复；事件块先跑、桥后完成（桥设计 §8 的共存顺序）。**仅限有 TTS 引擎的手机**（同 V-T1）。

1. 点按屏幕到第 2 次（承接 V-T1 的复查行之后；若刚做完 V-T1，第 2 次点按已轮换到本页——注意该次点按开头先印 V-T1 的复查行，再跑本步）→ 同样冲掉长文本。
2. log 先见“语音朗读停止 <长文本编号>”（事件行），再见“桥等到停止 <长文本编号>”（桥行）；两行编号相同。
3. 下一次点按开头还会见一条“长朗读任务失败 错误码 1”（第 2 步长朗读的复查行），是预期。

过：两行都有、编号相同、事件行在前、桥行在后。不过：只有事件行、无桥行（桥等待者未登记或未完成）；桥行在事件行之前（共存顺序反了）；两行编号不同（桥等到的是另一话语的停止）。

### V-T3 — 取消不产生停止事件【待测】

测什么：取消朗读任务不产生停止事件（反向对照；设计稿 §4.3 S4-B1-N3 写死：取消只置标志，朗读继续到 onDone；停止事件只在引擎 onStop 到达时发）。**仅限有 TTS 引擎的手机**（同 V-T1）。

1. 点按屏幕到第 3 次 → 开头先见第 2 步的复查行“长朗读任务失败 错误码 1”（预期），再见“已取消长朗读任务”；不要再点按屏幕，等约 15–20 秒（长文本读完）。
2. log 见“语音朗读完成 <长文本编号>”。

过：见“已取消长朗读任务”与“语音朗读完成 <编号>”，且从点按到朗读完成全程无“语音朗读停止”行；取消后朗读仍继续是预期（协作式取消，V-C3 同款证据）。不过：出现任一“语音朗读停止”行（取消产生了停止）；或久等无完成行（朗读被卡住——先看 test-log.txt 有无“语音朗读失败”行，报 log）。注意：等朗读完成前点按屏幕不推进轮换（轮换守卫拦住、只印“朗读进行中 请稍候”），多点几次不影响判定；但不要在朗读完成前切到其它应用或杀进程。

### V-C1-native — 权限任务形态在安卓原生窗口载体上全流程【待测】

测什么：权限任务形态在安卓原生窗口（NativeActivity）载体上全流程（设计稿 §5；只验不改——coro-demo 源码与 D-75 安卓窗口包一致，只换 `--carrier native` 重打；任务形态代码上两载体都通，但从未真机跑过）。

1. 先卸载安卓窗口载体包（同包名 `com.example.corodemo`，须先卸载再装，防混淆）：`adb uninstall com.example.corodemo`；再装原生载体包：`adb install -r ~/workspace/coro-native/coro-demo-native-cac1d793.apk`（SHA 以包表为准）；启动应用。
2. 屏幕黑屏是已知问题（原生窗口 0 帧，未修），不看屏、数点按：点按屏幕第 1 次（黑屏盲点按）→ 系统弹出 CAMERA 权限申请框（系统绘制的，不受 0 帧影响）。
3. 点“允许”→ log 见任务完成行“权限已授予”与事件侧“事件：申请权限完毕 android.permission.CAMERA”（与 V-C1 安卓窗口的口径一致；运行时另有权限结果行，设计稿 §5.2 称 `权限结果 已授予真`）。log 里无 `task ui resume tick` 行是预期（原生窗口无 Handler，设计稿 §5.1），不是失败证据。
4. 再测一轮点“拒绝”：重装（卸载重装，清数据）后点按第 1 次，弹窗点“拒绝”→ log 见“权限已拒绝”（运行时行设计稿 §5.2 称 `权限结果 已授予假`）。
5. 误点恢复：黑屏盲点按，若点错步数（log 出现非预期的轮换行），回到第 1 步：BACK 退出重进，或按轮换数补点（6 次一轮，设计稿 §10 风险 4）。

过：系统权限弹窗出现；允许轮 log 见“权限已授予”（+ 事件侧行），拒绝轮见“权限已拒绝”。不过：弹窗不出现——是发现，不是“过”：记为 V-C1 原生窗口的待修项，另立项（本批不修，设计稿 §5.2）。

## 第 4 阶段第二批小修补真机验证 V-B2-1–V-B2-4（待测）

测什么：第二批小修补（设计稿 `stage4/STAGE4-BATCH2-DESIGN.md` §6.2）：修补 1——销毁时桥等待者失败接线（`td_on_destroy` 改传清 NULL 前的活动 handle、经 `IsSameObject` 判当前实例；两载体同走）；修补 2——载体字段描述符通用规则（`任务组` 等纯原生类作活动字段仍以 `J` 存句柄，`@指代类` 绑定类保持 `L`）。**命名注意**：本批 V-B2-1–V-B2-4 的“B2”是“第二批”，与载体修法 (b) 的 V-B2（`.t` 事件仍到，见下 V-B1–V-B4 一节）不同名不同项，勿混淆。三包：bridge-demo 原生载体包（SHA `3a64bcc2…`，204,066 字节，`~/workspace/batch2/bridge-demo-batch2-native-3a64bcc2.apk`）、bridge-demo 安卓窗口载体包（SHA `3d7b0b9e…`，204,994 字节，`~/workspace/batch2/bridge-demo-batch2-activity-3d7b0b9e.apk`）、taskgroup-demo 安卓窗口重打（SHA `30e853c8…`，193,901 字节，`~/workspace/batch2/taskgroup-demo-batch2-30e853c8.apk`，源码不动）。D-INT-118 重打后，三包另有新包（bridge 原生 `ca8c4b38…` 204,706 字节、bridge 安卓窗口 `b3fc0e82…` 205,634 字节、taskgroup `43c0d64a…` 194,557 字节，均在 `~/workspace/dint118/`，演示源码不动、含第二批修法与 D-INT-118 修法）：V-B2-1–V-B2-4 的销毁失败判据在新包上同样适用，缎带点按判据须用新包验（旧包缎带点按不出面板，见 D-INT-118 一节）。D-INT-119 重打后，三包另有新包（bridge 原生 `21c3cf7e…` 205,506 字节、bridge 安卓窗口 `b7f9fac1…` 206,450 字节、taskgroup `b94dbafb…` 195,405 字节，均在 `~/workspace/dint119/`，演示源码补 R7 订阅、含第二批修法与 D-INT-118/119 修法）：V-B2-1–V-B2-4 的销毁失败判据在新包上同样适用，缎带点按判据须用新包验。**log 抓法**：`adb pull /data/data/com.example.bridgedemo/files/test-log.txt`（bridge-demo）与 `adb pull /data/data/com.example.taskgroupdemo/files/test-log.txt`（taskgroup-demo），每次启动清空重写；每行带 `HH:MM:SS.mmm` 时间戳。**注意**：bridge-demo 新包点按屏幕 8 次一轮（1–7 同 V-E1–V-E7、8 等按键后退出）；V-E1–V-E7 的点按次数不变，在新包上仍按旧次数测；两载体包同包名，测前须先卸载另一载体包再装；每新实例启动都截断 test-log.txt（`td_activity_init` 重开），重进后读到的 log 只有新实例的内容。

### V-B2-1 — 原生载体销毁桥等待者失败【待测】

测什么：安卓原生窗口载体上，挂起的桥等待者在 activity 销毁时以通用码 1 失败（修补 1），log 出销毁失败行。

1. 先卸载安卓窗口包（同包名 `com.example.bridgedemo`）：`adb uninstall com.example.bridgedemo`；再装原生载体包：`adb install -r ~/workspace/batch2/bridge-demo-batch2-native-3a64bcc2.apk`（SHA 以包表为准）；启动应用。
2. 点按屏幕到第 8 次（轮换到等按键后退出；若从头数，第 8 次点按）→ 屏幕见小页“等按键后退出”，log 见“桥等按键后退出 按 BACK 退出，重进读 log”。（若小页未出现但 log 行已出，继续做第 3 步：V-E4 的加载失败等待者未决时切页被守卫拦住，小页只是提示、log 行为准。）
3. 按 BACK 退出（不要按音量键——按音量键会正常完成等待者，不走销毁失败路；BACK 不触发按键事件，两载体皆然，等待者不会被 BACK 先完成）。
4. 重进应用，读 test-log.txt。

过：log 有“bridge waiters failed on destroy: count=1 code=1”一行（等待者数 ≥1、码 1）；无崩溃；重进后点缎带展开面板、面板有 FPS 行（D-INT-118 修后，缎带点按须出面板——点缎带面板不出即不过，见 D-INT-118 一节；点缎带时会同时推进演示步进，属预期行为）。不过：无销毁失败行（等待者没失败、或失败没记 log），或重进崩溃、或出现“桥按键按下”行（等待者被 BACK 先完成了），或点缎带面板不出。

### V-B2-2 — 安卓窗口载体销毁桥等待者失败【待测】

测什么：同 V-B2-1，安卓窗口载体。

1. 先卸载原生载体包：`adb uninstall com.example.bridgedemo`；再装安卓窗口载体包：`adb install -r ~/workspace/batch2/bridge-demo-batch2-activity-3d7b0b9e.apk`（SHA 以包表为准）；启动应用。
2. 同 V-B2-1 第 2 步：点按屏幕到第 8 次 → 屏幕见小页“等按键后退出”，log 见“桥等按键后退出 按 BACK 退出，重进读 log”。
3. 同 V-B2-1 第 3 步：按 BACK 退出。
4. 重进应用，读 test-log.txt。

过：同 V-B2-1（销毁失败行、等待者数 ≥1、码 1；无崩溃；重进后缎带/面板正常）。

### V-B2-3 — 二次进入销毁隔离【待测】

测什么：第二实例销毁只失败其等待者，第一实例的等待者仍挂起（修补 1 只覆盖当前实例；后台实例等待者挂起泄漏是已知局限 D-B2-1，不在本批修）。

1. 装 bridge-demo 任一载体包（建议安卓窗口包 `3d7b0b9e…`），启动（第一实例），点按屏幕到第 8 次 → log 见“桥等按键后退出 按 BACK 退出，重进读 log”。
2. 按 HOME 键回桌面（不要按 BACK——BACK 会销毁第一实例），从启动器重进应用。
3. 若重进直接恢复到第一实例（log 无新的创建完毕、步骤页仍停在第 8 步），本项记不可测（V18 同款口径），停在这里、报不可测；若 log 见新的创建完毕（第二实例已建），继续。
4. 在第二实例上点按屏幕到第 8 次 → log 见“桥等按键后退出 按 BACK 退出，重进读 log”（注意：第二实例启动已截断 test-log.txt，第一实例的该行已不在 log 里，勿找它）。
5. 按 BACK（销毁第二实例）→ 读 test-log.txt：须恰好 1 行“bridge waiters failed on destroy: count=1 code=1”（第二实例的等待者已失败）。
6. 再按 BACK（销毁第一实例）→ 读 test-log.txt：须再多 1 行同样的失败行（共 2 行，第一实例的等待者此时才失败）。

过：第 5 步后恰好 1 行失败行，第 6 步后共 2 行；无崩溃。不过：第 5 步后已有 2 行（第二实例销毁误杀了第一实例的等待者），或第 6 步后仍只有 1 行（第一实例的等待者没失败、泄漏了）。

### V-B2-4 — taskgroup V-G1–V-G4 回归【待测】

测什么：通用规则未改 `任务组` 行为——taskgroup-demo 重打后 V-G1–V-G4 仍全过（步骤与判定见上 V-G1–V-G4 一节，包换成本批 `30e853c8…`）。

1. 装 taskgroup-demo 本批包：`adb install -r ~/workspace/batch2/taskgroup-demo-batch2-30e853c8.apk`（SHA 以包表为准）；启动应用。
2. 按 V-G1–V-G4 的步骤重跑（点按屏幕 4 次一轮：1 全部完成、2 首个失败、3 取消全部、4 离开作用域）。

过：V-G1–V-G4 全过（各复查行与 V-G 一节一致）。不过：任一 V-G 项不过（先定位是通用规则误伤 `任务组` 还是其它问题，分开报）。

## D-INT-118 真机验证：缎带点按出面板（待测）

测什么：分发决策只看“是否订阅”（设计稿 `stage4/STAGE4-CARRIER-DESIGN.md` §4.3），不看处理块的 x0。旧代码下 bridge-demo/taskgroup-demo 的触摸处理块在步进路径上末尾留 x0=0 → native 返 0 → super 被跳过 → 缎带点按到不了 onClick、面板不出（2026-12-09 用户真机报“3 个 apk 都一样点击不显示”）。修后四路分发（dispatchTouchEvent / dispatchKeyEvent / 悬浮窗触摸 / 原生输入泵）皆以“有无已登记处理块”作返回值。**命名注意**：本项编号 D-INT-118 是缺陷号，与 V-B2-1–V-B2-4 的“B2”（第二批）不同；与载体修法 (b) 的 V-B2（`.t` 事件仍到）也不同名不同项，勿混淆。五包：bridge-demo 原生（SHA `ca8c4b38…`，204,706 字节）、bridge-demo 安卓窗口（SHA `b3fc0e82…`，205,634 字节）、taskgroup-demo 安卓窗口（SHA `43c0d64a…`，194,557 字节）、webview-demo 原生（SHA `3d66bd9b…`，182,013 字节）、webview-demo 安卓窗口（SHA `20b7906f…`，182,913 字节），均在 `~/workspace/dint118/`。**log 抓法**：同 V-B2 一节（bridge-demo `com.example.bridgedemo`、taskgroup-demo `com.example.taskgroupdemo`、webview-demo `com.example.webviewdemo` 的 `test-log.txt`）。**注意**：缎带在屏幕右上角，屏上矩形约 (979,-42) 279x279（以 log 的 `dbg dispatch … ribbon=screen(...)` 行为准），点按位置约屏上 (1140, 120) 附近；点缎带时会同时推进演示步进（触摸按下事件已分发），属预期行为，不影响面板展开判定；点缎带时 log 的 `dbg dispatch … super=` 行须为 1（修后 super=1 当且仅当有订阅、super=0 当且仅当无订阅；旧包上缎带区点按 super=0 是本缺陷的特征）。D-INT-119（2026-12-09 用户真机：除 WebView 外缎带点按仍不出面板）：D-INT-118 只修了 DOWN 路；bridge/taskgroup 两演示只订阅触摸按下、未订阅触摸移动/抬起，UP 在 native 即返 0 跳过 super，点按的 DOWN+UP 到不齐、onClick 永不完成（DOWN super=1 pressed=1、UP super=0 + `no handler for event 9`、pressed 粘在 1）。修法按 R7 给两演示补空的移动/抬起处理块；V-D118-1/V-D118-2 改用新包（bridge 原生 `21c3cf7e…` 205,506 字节、bridge 安卓窗口 `b7f9fac1…` 206,450 字节、taskgroup `b94dbafb…` 195,405 字节，均在 `~/workspace/dint119/`，旧 dint118 三包作废），webview-demo 两包仍用 dint118 包（源码未动，V-D118-3 已过）。

### V-D118-1 — bridge-demo 缎带点按出面板【待测】

测什么：bridge-demo 两载体包上，点缎带展开面板、再点收起（D-INT-118 修后；V-DBG-3 的桥演示版——V-DBG-3 只在 webview-demo 上验过，从未在 bridge-demo 上验过）。

1. 装 bridge-demo 任一载体包（先卸载另一载体包，同包名），启动应用。
2. 点缎带（右上角红缎带，约屏上 (1140, 120) 附近；以缎带可见位置为准）→ 面板须展开（屏幕右下见 `TieDirect Performance` + `LIVE` + FPS/FRAME/BLIT/CMDS 四卡），log 见 `toggle expanded=1` 与 DOWN/UP 两行 `dbg dispatch … super=1`（D-INT-119：UP 行须 super=1，UP super=0 即本缺陷未修）。
3. 再点缎带 → 面板须收起，log 见 `toggle expanded=0`。
4. 两载体包各做一遍。

过：两载体包点缎带均展开面板、再点均收起；log 有 toggle 行与 DOWN/UP super=1 行；无崩溃。不过：点缎带面板不出（或 log 无 toggle 行），或 DOWN/UP 任一 super=0。

### V-D118-2 — taskgroup-demo 缎带点按出面板【待测】

测什么：同 V-D118-1，taskgroup-demo 安卓窗口包。

1. 装 taskgroup-demo 本批包，启动应用。
2. 同 V-D118-1 第 2、3 步：点缎带展开、再点收起。

过：同 V-D118-1（展开/收起、toggle 行、DOWN/UP super=1；无崩溃）。

### V-D118-3 — webview-demo 缎带点按与滑动回归【待测】

测什么：webview-demo 两载体包上，缎带点按仍出面板（V-DBG-3 回归），页面上下滑动仍通（V-B1 回归；修法只改运行时分发决策，DEX 模板未动，`if-eqz v2` 两处仍在）。

1. 装 webview-demo 任一载体包（先卸载另一载体包，同包名），启动应用。
2. 点缎带 → 面板展开、再点收起（判据同 V-D118-1）。
3. 上下滑动页面 → 页面滚动可见，log 见滚动Y 增大（判据同 V-B1）。
4. 两载体包各做一遍。

过：两载体包缎带点按均出面板且可收起、滑动均通；无崩溃。

## D-INT-119 补修真机验证：其余 9 个演示缎带点按出面板（待测）

测什么：D-INT-119 审计出的其余 9 个演示（coro-demo、d75-demo、notify-demo、ttsstop-demo 只订阅触摸按下，缺移动/抬起；code-a-demo、greeting、overlay-demo、permission-demo、tts-demo 无触摸订阅），按 R7 补齐触摸三订阅（按下+移动+抬起，空处理块）后，缎带点按出面板、再点收起。修法只改演示源码订阅，不改运行时分发、不改 DEX 模板（`if-eqz v2` 仍在）；空处理块不推进演示步进、不印复查行，演示原有步骤的点按次数不变。十包：coro-demo 原生（SHA `c1c49e9e…`，180,756 字节）、coro-demo 安卓窗口（SHA `fa7e88e8…`，181,672 字节）、d75-demo 安卓窗口（SHA `8155c85f…`，181,859 字节）、notify-demo 安卓窗口（SHA `17a6eb57…`，177,057 字节）、ttsstop-demo 安卓窗口（SHA `ce0e2d4d…`，183,615 字节）、code-a-demo 原生（SHA `531b9dd5…`，166,181 字节）、greeting 原生（SHA `8957b03a…`，151,713 字节）、overlay-demo 安卓窗口（SHA `dcd7ddd7…`，165,175 字节）、permission-demo 安卓窗口（SHA `5784f76b…`，164,741 字节）、tts-demo 安卓窗口（SHA `e88c5fa2…`，167,611 字节），均在 `~/workspace/dint119b/`。**log 抓法**：`adb pull /data/data/<包名>/files/test-log.txt`（coro-demo `com.example.corodemo`、d75-demo `com.example.d75demo`、notify-demo `com.example.notifydemo`、ttsstop-demo `com.example.ttsstopdemo`、code-a-demo `com.example.codeademo`、greeting `com.example.greeting`、overlay-demo `com.example.overlaydemo`、permission-demo `com.example.permissiondemo`、tts-demo `com.example.ttsdemo`），每次启动清空重写；每行带 `HH:MM:SS.mmm` 时间戳。**注意**：缎带在屏幕右上角，点按位置约屏上 (1140, 120) 附近（以缎带可见位置为准）；点缎带时会同时推进演示步进（触摸按下事件已分发），属预期行为，不影响面板展开判定；点缎带时 log 的 DOWN/UP 两行 `dbg dispatch … super=` 均须为 1（UP super=0 或无 UP 行即本轮修法未生效——旧形态特征）；coro-demo 两载体包同包名，测前须先卸载另一载体包再装；ttsstop-demo 仅限有 TTS 引擎的手机；overlay-demo 补的是 View 树三订阅，与悬浮窗触摸事件 18 无关（事件 18 仍走原路）。

### V-D119B-1 — coro-demo 缎带点按出面板【待测】

测什么：coro-demo 两载体包上，点缎带展开面板、再点收起。

1. 装 coro-demo 任一载体包（先卸载另一载体包，同包名），启动应用。
2. 点缎带 → 面板须展开（屏幕右下见 `TieDirect Performance` + `LIVE` + FPS/FRAME/BLIT/CMDS 四卡），log 见 `toggle expanded=1` 与 DOWN/UP 两行 `dbg dispatch … super=1`。
3. 再点缎带 → 面板须收起，log 见 `toggle expanded=0`。
4. 两载体包各做一遍。

过：两载体包点缎带均展开面板、再点均收起；log 有 toggle 行与 DOWN/UP super=1 行；无崩溃。不过：点缎带面板不出（或 log 无 toggle 行），或 DOWN/UP 任一 super=0。

### V-D119B-2 — d75-demo 缎带点按出面板【待测】

测什么：同 V-D119B-1，d75-demo 安卓窗口包。步骤与判据同 V-D119B-1（装包、点缎带展开、再点收起；toggle 行 + DOWN/UP super=1；无崩溃）。

### V-D119B-3 — notify-demo 缎带点按出面板【待测】

测什么：同 V-D119B-1，notify-demo 安卓窗口包。步骤与判据同 V-D119B-1。

### V-D119B-4 — ttsstop-demo 缎带点按出面板【待测】

测什么：同 V-D119B-1，ttsstop-demo 安卓窗口包（仅限有 TTS 引擎的手机）。步骤与判据同 V-D119B-1。

### V-D119B-5 — code-a-demo 缎带点按出面板【待测】

测什么：同 V-D119B-1，code-a-demo 原生载体包。步骤与判据同 V-D119B-1。

### V-D119B-6 — greeting 缎带点按出面板【待测】

测什么：同 V-D119B-1，greeting 原生载体包。步骤与判据同 V-D119B-1。

### V-D119B-7 — overlay-demo 缎带点按出面板【待测】

测什么：同 V-D119B-1，overlay-demo 安卓窗口包。步骤与判据同 V-D119B-1（补的是 View 树三订阅，与悬浮窗触摸事件 18 无关）。

### V-D119B-8 — permission-demo 缎带点按出面板【待测】

测什么：同 V-D119B-1，permission-demo 安卓窗口包。步骤与判据同 V-D119B-1。

### V-D119B-9 — tts-demo 缎带点按出面板【待测】

测什么：同 V-D119B-1，tts-demo 安卓窗口包。步骤与判据同 V-D119B-1。

## 第 4 阶段载体修法 (a) 真机验证 V-A1–V-A4（已过，(a) 轮）

测什么：(a) 只释 surface（设计稿 `stage4/STAGE4-CARRIER-DESIGN.md` §3、§6.1；CF-1 原生载体 onCreate 包装：super → `takeSurface(null)` → 用户体；输入保持 native 泵）。三包：webview-demo 原生载体包（SHA `a015f894…`，167,112 字节，`~/workspace/carrier-fix-dint111/webview-demo-native-a015f894.apk`）、keytouch-demo 原生载体包（SHA `12c7fd62…`，146,229 字节，`~/workspace/carrier-fix-a/keytouch-demo-native-12c7fd62.apk`）、coro-demo 原生载体包（SHA `24ed35bf…`，166,531 字节，`~/workspace/carrier-fix-dint111/coro-demo-native-24ed35bf.apk`）。三包均为同一份源码、只换 `--carrier native` 重打，源码不动；每包另有中文名副本同目录（`网页演示.apk` / `按键触摸.apk` / `协程演示.apk`，与 ASCII 名包逐字节一致）。**旧包作废**：webview-demo `b1257ae1…` 与 coro-demo `3fe73840…` 已作废（D-INT-111：takeSurface 参数类型误写 `Window$Callback2`，启动即 `NoSuchMethodError` 崩溃）；keytouch 包 D-INT-111 重打后 SHA 与旧包一致（无 DEX，不受影响），保留旧包。code-a-demo 原生载体包（上一轮 CF-1 验收包，151,513 字节，SHA `a2f20734…`）本轮不重打，V-A 不含 code-a-demo 项，只作 DEX 核对参照（主机已验：载体类父类确为 `android/app/NativeActivity`、DEX 含 `Window.takeSurface` 方法引用、onCreate 包装体反汇编为 super → getWindow → takeSurface(null) → 用户体）。**log 抓法**：`adb pull /data/data/<包名>/files/test-log.txt`（webview-demo 为 `com.example.webviewdemo`，keytouch-demo 为 `com.example.keytouch`，coro-demo 为 `com.example.corodemo`），每次启动清空重写；每行带 `HH:MM:SS.mmm` 时间戳。**注意**：三包与各自安卓窗口包同包名，测前须先卸载安卓窗口包再装原生载体包；测完如需再测安卓窗口项，须重装安卓窗口包。

### V-A1 — (a) 画出来【待测】

测什么：原生载体上 View 首帧能画出来（设计稿 §6.1；探针已证 takeSurface(null) 是解，本项是 CF-1 修法后的正式验证；启动窗口由 View 首帧消除，§3.5）。

1. 先卸载安卓窗口包（同包名 `com.example.webviewdemo`）：`adb uninstall com.example.webviewdemo`；再装原生载体包：`adb install -r ~/workspace/carrier-fix-dint111/webview-demo-native-a015f894.apk`（SHA 以包表为准）；启动应用（网页演示），等 2–3 秒。
2. 看屏幕；再跑 `adb shell dumpsys gfxinfo com.example.webviewdemo`，看 `Total frames rendered` 与 `Contexts`。

过：屏幕出现两行字（`你好TieDirect` + `你好 世界|普通方法不可达`，V8 同款口径）；`Total frames rendered > 0`、Contexts ≥ 1；启动窗口无久留（进应用后不久即消失，不是一直盖在画面上）。不过：屏幕黑屏或只有一行字（画仍未出来——(a) 未生效）；或帧数为 0（有字但无帧计数，截图与 gfxinfo 一并回传，另议）；或启动窗口久留不退（View 首帧未消启动窗口）。

### V-A2 — (a) 输入泵仍在【待测】

测什么：(a) 下 native 输入泵仍在工作，点按与按键分发到事件（设计稿 §6.1；V16 口径）。

1. 先卸载安卓窗口包（同包名 `com.example.keytouch`）：`adb uninstall com.example.keytouch`；再装原生载体包：`adb install -r ~/workspace/carrier-fix-a/keytouch-demo-native-12c7fd62.apk`；启动应用（按键触摸）。
2. 点按屏幕数次；按音量+、音量− 各数次；按 BACK 退出。
3. 抓 log：`adb pull /data/data/com.example.keytouch/files/test-log.txt`。

过：log 见 `input pump: motion event action=…` 行（每次点按一行）与 `触摸按下` / `按键按下` 行（音量键每次一行 `按键按下`）；屏幕仍黑是预期（两演示无 View、无原生绘图，设计稿 §3.5），不是没过；BACK 退出，无崩溃。不过：`input pump: motion event action=…` 行完全没有（motion 没到泵，V16 同款症状——(a) 之后泵丢了）；或只有按键行、无触摸行（点按分发断了）；或应用崩溃。注意：keytouch-demo 工程无 @code 内容、不发 DEX——本包无 `classes.dex`，清单直接用 `android.app.NativeActivity` 作载体，CF-1 的 takeSurface 包装不适用；本项只验输入泵，不以 DEX 判。

### V-A3 — (a) 原生窗口不到（反向判据）【待测】

测什么：(a) 下原生窗口不到（`td_on_native_window_created` 不跑，设计稿 §3.5、§6.1）。**这是反向判据**：V-A1 的“过”只证明 View 画出来了，不证明窗口没到——窗口到否只能凭本项判。

1. 同 V-A1 的包与 log（不用重装、不用重跑，V-A1 抓到的同一份 `test-log.txt` 即可；若 V-A1 时没抓 log，重新启动一次再抓）。
2. 在 log 里找 `native window:` 行（注意冒号后有空格）。

过：log 里**没有** `native window:` 行。不过：log 里出现任一 `native window:` 行——即机制假设错（窗口仍到，surface 仍被 NativeActivity 占着），**停下复核，不得把 V-A1 的“过”当成窗口也到的证据**，也不要继续测 V-A4（先报 log 与包 SHA，另议）。V-A1 过了、V-A3 不过时，结论是“画出来了但机制假设错”，不是“全过”。

### V-A4 — (a) 回归【待测】

测什么：(a) 下 coro-demo 权限任务形态回归（设计稿 §6.1；V-C1-native 允许轮重跑 + V19 的 BACK 退出重进）。

1. 先卸载安卓窗口包（同包名 `com.example.corodemo`）：`adb uninstall com.example.corodemo`；再装原生载体包：`adb install -r ~/workspace/carrier-fix-dint111/coro-demo-native-24ed35bf.apk`（SHA 以包表为准）；启动应用。
2. 允许轮重跑一轮：点按屏幕第 1 次 → 系统弹出 CAMERA 权限申请框 → 点“允许”→ log 见“权限已授予”（+ 事件侧“事件：申请权限完毕 android.permission.CAMERA”，V-C1-native 同款口径）。
3. BACK 退出重进一次（V19 口径）：按 BACK 退出应用，再启动一次，创建完毕重跑、无 ANR；log 见新一轮启动行。
4. 抓 log：`adb pull /data/data/com.example.corodemo/files/test-log.txt`。

过：允许轮过（弹窗出现、“权限已授予”）；二次进入后创建完毕重跑、无 ANR；log 里无 `task ui resume tick` 行是预期（原生载体无 Handler），不是失败证据。不过：弹窗不出现（V-C1-native 同款“发现”口径，记待修项另立项）；或“权限已授予”未见（任务未完成）；或二次进入 ANR / 创建完毕未重跑。

| 包 | 体积 | SHA-256（前 16 位） | Android 包名 |
|---|---|---|---|
| `webview-demo-native-a015f894.apk`（载体修法 (a) V-A1/V-A3 包；`~/workspace/carrier-fix-dint111/webview-demo-native-a015f894.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；与安卓窗口包同包名，须先卸载安卓窗口包再装；旧包 `b1257ae1…` 已作废：D-INT-111，启动即崩；**(a) 轮已验，D-INT-113 重打新包 `8ee5b6e5…`**） | 167,112 | `a015f894c640155f` | `com.example.webviewdemo` |
| `keytouch-demo-native-12c7fd62.apk`（载体修法 (a) V-A2 包；`~/workspace/carrier-fix-a/keytouch-demo-native-12c7fd62.apk`；中文名副本 `按键触摸.apk` 同目录，字节一致；本包无 `classes.dex`，清单直接用 `android.app.NativeActivity`；**(a) 轮已验；D-INT-113 重打后 SHA 不变，见新包 `8e953a12…`（`~/workspace/carrier-fix-b/dint113/native/`），以新包为准**） | 146,229 | `12c7fd621066774a` | `com.example.keytouch` |
| `coro-demo-native-24ed35bf.apk`（载体修法 (a) V-A4 包；`~/workspace/carrier-fix-dint111/coro-demo-native-24ed35bf.apk`；中文名副本 `协程演示.apk` 同目录，字节一致；上一轮 V-C1-native 包 `cac1d793…` 已由本包取代，V-A4 只用本包；旧包 `3fe73840…` 已作废：D-INT-111，启动即崩；**(a) 轮已验，D-INT-113 重打新包 `172af963…`**） | 166,531 | `24ed35bfefc156ba` | `com.example.corodemo` |
| `code-a-demo` 原生载体包（上一轮 CF-1 验收包，151,513 字节，SHA `a2f20734…`；本轮不重打，V-A 不含 code-a-demo 项，只作 DEX 核对参照） | 151,513 | `a2f20734…`（前 8 位） | `com.example.codeademo` |

## 第 4 阶段载体修法 (b) 真机验证 V-B1–V-B4（待测）

测什么：(b) 全套（设计稿 `stage4/STAGE4-CARRIER-DESIGN.md` §4、§6.2；CF-4：(a) 之上加 `takeInputQueue(null)` + dispatchTouchEvent/dispatchKeyEvent 转发；输入改走 View 分发）。三包（D-INT-115 重打，dint114b 包 `2988cc04…` / `37091431…` / `ed27ce55…` 已作废，勿再测——分发极性倒置已修，见下；keytouch 包 SHA 又变了，`f34e6fca…`，字节数 156,037 → 159,477，见包表注）：webview-demo 原生载体包（SHA `66aced0a…`，185,936 字节，`~/workspace/carrier-fix-b/dint115/native/webview-demo-native-66aced0a.apk`）、keytouch-demo 原生载体包（SHA `f34e6fca…`，159,477 字节，`~/workspace/carrier-fix-b/dint115/native/keytouch-demo-native-f34e6fca.apk`）、coro-demo 原生载体包（SHA `b98323bb…`，183,783 字节，`~/workspace/carrier-fix-b/dint115/native/coro-demo-native-b98323bb.apk`）。每包另有中文名副本同目录（`网页演示.apk` / `按键触摸.apk` / `协程演示.apk`，与 ASCII 名包逐字节一致）。**分发语义口径（设计稿 §4.3，D-INT-107 继承原样，不改契约）**：View 触摸只在 .t 订阅了对应事件型时才透传——native 返回 0（无 .t 处理块）→ 跳过 super（View 收不到），非零（有处理块）→ 调 super（View 也收到）。（D-INT-115 订正：契约表述一直是对的，错的是 shipped 代码——dint114b 及之前两包的 `dispatchTouchEvent` 用 `if-nez`（0x39），if-nez 在 v2 != 0 时分支，故实际是“非零 → 跳过 super、0 → 调 super”，与契约正好相反；D-INT-114 (c) 对代码的读法是对的（“三种点按永不进 View 树”），补轮称“if-nez 的分支条件是 v2 == 0”才是错的。本轮已把代码改成 `if-eqz`（0x38），与契约一致；设计稿 §4.3 的语义表述本来就是对的，只改了操作码引用，见 DEVIATIONS D-INT-115。dexdump 证：新包 `0006: if-eqz v2, 000c`，目标是探针/return。）**验证演示改动（R7，S4-CF-5 (a) 订正）**：webview-demo 源码已同时订阅 `触摸按下` / `触摸移动` / `触摸抬起`（DOWN + MOVE + UP，空处理块放行，不印复查行、不推进轮换、不改其它逻辑）；没有 DOWN 订阅点按进不了 View 树，WebView 的手势起不来、缎带也点不开。**注意**：dispatch 行只证 .t 收到了事件，不证 View 收到了点按，不得以 dispatch 行代判页面响应。keytouch-demo 与 coro-demo 源码不动。**log 抓法**：`adb pull /data/data/<包名>/files/test-log.txt`（webview-demo 为 `com.example.webviewdemo`，keytouch-demo 为 `com.example.keytouch`，coro-demo 为 `com.example.corodemo`），每次启动清空重写；每行带 `HH:MM:SS.mmm` 时间戳。**注意**：三包与各自安卓窗口包同包名，测前须先卸载安卓窗口包再装原生载体包；测完如需再测安卓窗口项，须重装安卓窗口包。

### V-B1 — (b) View 触摸透传【待测】

测什么：(b) 下 View 收到触摸（设计稿 §6.2；演示已同时订阅 DOWN + MOVE + UP，见上）。

1. 先卸载安卓窗口包（同包名 `com.example.webviewdemo`）：`adb uninstall com.example.webviewdemo`；再装原生载体包：`adb install -r ~/workspace/carrier-fix-b/dint115/native/webview-demo-native-66aced0a.apk`（SHA 以包表为准）；启动应用（网页演示），等 2–3 秒。
2. 点 WebView 里的链接 / 上下滑动页面（页面是 data: URL 自带页，见 V8/V9；链接点按后页面内容有变化即算响应；主页已加 80 行编号行（滚动行 1–80），文档高 ≥ 2000px，滑动应可见）。滑动后看 log 里的 `滚动Y=` / `轮询滚动Y=` 行（主页 JS 上报的 `window.scrollY`，scroll 事件即报、另每秒轮询一次）。
3. 抓 log：`adb pull /data/data/com.example.webviewdemo/files/test-log.txt`。

过：链接点按有响应（页面跳转或 JS 桥行）或页面滚动可见；log 见 `dispatch touch action 0/2/1` 三种 action 都有（DOWN/MOVE/UP 全到 .t）。不过：点按/滑动全无响应且 log 里缺 MOVE 或 UP 的 dispatch 行（(b) 转发断了）；或三种 action 全无（dispatch 未生效）。**滑动无可见滚动时的判定树（D-INT-115 探针 + 滚动打点）**：先看缎带区外一次滑动的 `dbg dispatch action=… super=<0|1>` 行（只记 DOWN/UP）与 `滚动Y=` / `轮询滚动Y=` 行——super=1 且 scrollY 变 → WebView 滚了但屏上没动（渲染/合成问题，分开报，不判 (b) 没过）；super=1 且 scrollY 恒 0 → WebView 收到点按但不滚；super=0 → View 树没消费（再按 V-DBG-3 的判定树查 dispatch 与订阅）。**口径**：若只测默认轮换形态（只订阅 DOWN），MOVE/UP 不透传是语义内（§4.3），不算 (b) 没过——但本轮演示已按 R7 同时订阅三型，故本项须三种 action 全到才算过，不得降级判定。**注意（D-INT-87 定时器）**：主页加载后约 5 秒会自动切到静态对照页（`main.t` 延时探针，`postDelayed 5000L`），这不是链接点按所致；判“链接点按有响应”须见点按后 1 秒内页面立即变化，且 log 里该点按的 dispatch 行在先——5 秒后才出现的静态页不算点按响应（log 169/170 的“切静态页”即定时器所致）。dispatch 行全到只证 .t 收到了事件，不得以此代判页面响应。

### V-B2 — (b) .t 事件仍到【待测】

测什么：(b) 下 .t 的触摸/按键事件仍到达（设计稿 §6.2；V16 口径）。

1. 先卸载安卓窗口包（同包名 `com.example.keytouch`）：`adb uninstall com.example.keytouch`；再装原生载体包：`adb install -r ~/workspace/carrier-fix-b/dint115/native/keytouch-demo-native-f34e6fca.apk`；启动应用（按键触摸）。
2. 点按屏幕数次；按音量+、音量− 各数次；按 BACK 退出。
3. 抓 log：`adb pull /data/data/com.example.keytouch/files/test-log.txt`。

过：log 见 `触摸按下` / `按键按下` 行（V16 口径）；`input pump: motion event action=…` 行仍出现（每次点按一行）。不过：`触摸按下` / `按键按下` 行全无（事件断了）；或 `input pump` 行全无（泵丢了）；或应用崩溃。**注意（与设计稿 §6.2 V-B2 原文的偏差，先报备、待确认）**：§6.2 写“`dispatch touch/key` 行出现（走 Java 分发，不是 `input pump` 行）”，但本包无 `classes.dex`、清单直接用 `android.app.NativeActivity`，(b) 的 dispatch 覆写（DEX 模板层）不适用——输入仍走 native 泵，`input pump` 行是正确预期、`dispatch` 行不会出现，不得以“无 dispatch 行”判本项没过。dispatch 走 Java 分发的验证由 V-B1（webview-demo 有 DEX）与 V-B4 承担。

### V-B3 — (b) BACK 退出【待测】

测什么：(b) 下 BACK 经 `td_on_key_event` 内一次 finish 退出（设计稿 §4.2、§6.2；V19 口径）。

1. 同 V-B2 的包（不用重装、不用重跑，V-B2 抓到的同一份 `test-log.txt` 之外另做一次：先 BACK 退出，再启动一次）。
2. 按 BACK（音量键旁的返回键或手势返回）；重进一次；抓 log。

过：应用退出；重进后创建完毕重跑、无 ANR（V19 口径）。不过：BACK 不退出（finish 未走 dispatch 路径）；或重进后 ANR / 创建完毕未重跑。

### V-B4 — (b) 无 ANR（探针 ANR 的反向对照）【待测】

测什么：(b) 下输入有人消费，不再晾队列（设计稿 §6.2；探针 ANR 的反向对照：探针故意没释输入队列、MotionEvent 晾 16 秒致 `Input dispatching timed out`）。

1. 同 V-B1 的包（webview-demo 原生载体包，有 DEX、走 dispatch）；连续点按 10 次以上、每次间隔 < 1 秒；抓 log。

过：全程无 `Input dispatching timed out`、无 ANR 弹窗；点按每次都有 `dispatch touch` 行（输入有人消费，不再晾队列）。不过：出现 `Input dispatching timed out` 或 ANR 弹窗（输入又晾队列了，(b) 未生效）；或点按后无 `dispatch touch` 行（点按没人消费）。注意：keytouch 包无 DEX、不走 dispatch，本项不以它判——keytouch 的无 ANR 口径是 V-B2 的 `input pump` 行不断 + 无 ANR 弹窗。

| 包 | 体积 | SHA-256（前 16 位） | Android 包名 |
|---|---|---|---|
| `webview-demo-native-8cf939d5.apk`（载体修法 (b) V-B1 包，D-INT-114 重打；`~/workspace/carrier-fix-b/dint114/native/webview-demo-native-8cf939d5.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；与安卓窗口包同包名，须先卸载安卓窗口包再装；webview-demo 源码 R7 改动：同时订阅 `触摸按下`/`触摸移动`/`触摸抬起`（空处理块）+ 主页加 80 行编号行（滚动行 1–80）；dint113 包 `8ee5b6e5…` 已作废：D-INT-114，缎带三修，勿再测；**D-INT-114 补轮重打新包 `2988cc04…`，见下**） | 182,016 | `8cf939d528bdd4530` | `com.example.webviewdemo` |
| `keytouch-demo-native-442a08b6.apk`（载体修法 (b) V-B2/V-B3/V-B4 包，D-INT-114 重打；`~/workspace/carrier-fix-b/dint114/native/keytouch-demo-native-442a08b6.apk`；中文名副本 `按键触摸.apk` 同目录，字节一致；本包无 `classes.dex`，清单直接用 `android.app.NativeActivity`；(a) 轮旧包 `12c7fd62…` 已由本包取代；dint113 包 `8e953a12…` 已作废：D-INT-114 重打，**本轮 SHA 变了**（字节数同为 155,765；`td_runtime.c` 缎带改动被链接进 .so 致代码移位），勿再测；**D-INT-114 补轮重打新包 `37091431…`，见下**） | 155,765 | `442a08b67326c978` | `com.example.keytouch` |
| `coro-demo-native-9356952d.apk`（载体修法 (b) V-B 回归包，D-INT-114 重打；`~/workspace/carrier-fix-b/dint114/native/coro-demo-native-9356952d.apk`；中文名副本 `协程演示.apk` 同目录，字节一致；dint113 包 `172af963…` 已作废：D-INT-114，缎带三修，勿再测；**D-INT-114 补轮重打新包 `ed27ce55…`，见下**） | 180,203 | `9356952d4aea1781` | `com.example.corodemo` |
| `webview-demo-native-2988cc04.apk`（载体修法 (b) V-B1 包，D-INT-114 补轮重打；`~/workspace/carrier-fix-b/dint114b/native/webview-demo-native-2988cc04.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；与安卓窗口包同包名，须先卸载安卓窗口包再装；webview-demo 源码 R7 改动：同时订阅 `触摸按下`/`触摸移动`/`触摸抬起`（空处理块）+ 主页加 80 行编号行（滚动行 1–80）；dint114 包 `8cf939d5…` 已作废：D-INT-114 补轮（诊断打点），勿再测；**D-INT-115 重打新包 `66aced0a…`，见下**） | 182,288 | `2988cc04e38c7bd92` | `com.example.webviewdemo` |
| `keytouch-demo-native-37091431.apk`（载体修法 (b) V-B2/V-B3/V-B4 包，D-INT-114 补轮重打；`~/workspace/carrier-fix-b/dint114b/native/keytouch-demo-native-37091431.apk`；中文名副本 `按键触摸.apk` 同目录，字节一致；本包无 `classes.dex`，清单直接用 `android.app.NativeActivity`；(a) 轮旧包 `12c7fd62…` 已由本包取代；dint114 包 `442a08b6…` 已作废：D-INT-114 补轮（诊断打点），勿再测；**D-INT-115 重打新包 `f34e6fca…`，见下**） | 156,037 | `37091431c144c292` | `com.example.keytouch` |
| `coro-demo-native-ed27ce55.apk`（载体修法 (b) V-B 回归包，D-INT-114 补轮重打；`~/workspace/carrier-fix-b/dint114b/native/coro-demo-native-ed27ce55.apk`；中文名副本 `协程演示.apk` 同目录，字节一致；dint114 包 `9356952d…` 已作废：D-INT-114 补轮（诊断打点），勿再测；**D-INT-115 重打新包 `b98323bb…`，见下**） | 180,475 | `ed27ce55a0131fa0` | `com.example.corodemo` |
| `webview-demo-native-66aced0a.apk`（载体修法 (b) V-B1 包，D-INT-115 重打；`~/workspace/carrier-fix-b/dint115/native/webview-demo-native-66aced0a.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；与安卓窗口包同包名，须先卸载安卓窗口包再装；webview-demo 源码 R7 改动：同时订阅 `触摸按下`/`触摸移动`/`触摸抬起`（空处理块）+ 主页加 80 行编号行（滚动行 1–80）+ JS 滚动打点（`滚动Y=` / `轮询滚动Y=`）；dint114b 包 `2988cc04…` 已作废：D-INT-115，分发极性倒置已修（if-nez → if-eqz），勿再测） | 185,936 | `66aced0a815e1e9f` | `com.example.webviewdemo` |
| `keytouch-demo-native-f34e6fca.apk`（载体修法 (b) V-B2/V-B3/V-B4 包，D-INT-115 重打；`~/workspace/carrier-fix-b/dint115/native/keytouch-demo-native-f34e6fca.apk`；中文名副本 `按键触摸.apk` 同目录，字节一致；本包无 `classes.dex`，清单直接用 `android.app.NativeActivity`；(a) 轮旧包 `12c7fd62…`、dint114b 包 `37091431…` 已由本包取代——**本轮 SHA 又变了**（`f34e6fca…`，字节数 156,037 → 159,477；`td_runtime.c` 缎带中心 + 探针改动被链接进 .so 致代码移位），以 dint115 目录新包为准） | 159,477 | `f34e6fca30eacace` | `com.example.keytouch` |
| `coro-demo-native-b98323bb.apk`（载体修法 (b) V-B 回归包，D-INT-115 重打；`~/workspace/carrier-fix-b/dint115/native/coro-demo-native-b98323bb.apk`；中文名副本 `协程演示.apk` 同目录，字节一致；dint114b 包 `ed27ce55…` 已作废：D-INT-115，勿再测；debug 包与首版 dint115 打包逐字节同） | 183,783 | `b98323bb8d25eb95` | `com.example.corodemo` |

## 第 4 阶段统一 SurfaceView debug 标识真机验证 V-DBG-1–V-DBG-10（待测）

测什么：debug 标识改走统一 SurfaceView（设计补充稿 `stage4/STAGE4-DBG-SURFACE-DESIGN.md` §12；DBG-1–DBG-3：两块小 SurfaceView——缎带 86×86dp + 面板 288×208dp，`setZOrderOnTop` + TRANSLUCENT；载体类实现 `SurfaceHolder.Callback`；7 个新 native 方法；S4-SF 起缎带与面板文字改走 DEX 侧 Canvas/Paint 系统字体（Typeface.DEFAULT），位图字形表已删，见 `stage4/STAGE4-DBG-SYSTEMFONT-DESIGN.md`；FPS 采样复用 DEX `doFrame`，1 秒窗口结束时推一次 native；Dialog 缎带已删——`addDebugBadge` 改名 `setupDebugSurface`，`dismissDebugDialogs` 与 2 个 Dialog 字段已删）。**判定各自独立**：V-DBG 某一项不过不拖 V-B 下水，反之亦然；定位时分开报（(b) 的问题看 dispatch log，缎带的问题看 surface log）。**截图判据**：缎带红像素 > 100 px（AsterUI B 项口径）、面板暗像素 > 20000 px（AsterUI C 项口径），方向下行 `\`（红斜率与白字斜率均为正，画反成 `/` 即错）；**缎带与面板文字须为系统字体**（Roboto，笔画清晰、无位图锯齿；`DEBUG` 全文可认、标题 `TieDirect Performance` 与绿色 `LIVE` 不重叠，见 V-DBG-1/V-DBG-3）。**log 行**：面板展开时每秒一行 `dbg fps=<n> frame_max=<m> ms`，收起时不打。**原生侧缎带点不开的排查顺序**（补充稿 §13 第 2 条）：先看 log 有无 `dispatch touch` 行（无 → (b) 问题），再看演示是否订阅 DOWN（无 → 演示问题，本轮 webview-demo 已按 R7 订阅），最后看 SurfaceView 层级（有 dispatch 行、无 onClick → 层级问题）。（D-INT-115 订正：D-INT-114 轮的 (c)（“订阅即进不了 View 树”）对代码的读法是对的，补轮称“if-nez 的分支条件是 v2 == 0”才是错的——shipped 代码用 if-nez，实际是“非零 → 跳过 super”，与契约相反；本轮已改成 if-eqz，代码与契约一致，见 DEVIATIONS D-INT-115。本排查顺序本身不变。）**诊断打点（D-INT-114 补轮 + D-INT-115，见 V-DBG-3）**：log 里新增 `dbg onclick toggle expanded=<0|1>`（onClick 已触发的证据）、`dbg surface created|changed|destroyed kind=<0 缎带|1 面板>` 行与 `dbg dispatch action=%d (%d, %d) super=%d ribbon=screen(%d,%d) %dx%d clickable=%d pressed=%d vis=%d` 行（D-INT-115 dispatch 探针，只记 DOWN/UP），一次点按即可判定是 onClick 未触发还是面板 surface 未绘制。**三包（D-INT-116 重打，sf1 包 `7cdc9902…` / `9c35d7f6…` 已作废：启动即崩 `VerifyError [0xF8]`，勿再测）**：webview-demo 原生载体 debug 包（SHA `52fef484…`，181,224 字节，`~/workspace/carrier-fix-b/dint116/native/webview-demo-native-52fef484.apk`）、webview-demo 安卓窗口载体 debug 包（SHA `676e355e…`，182,124 字节，`~/workspace/carrier-fix-b/dint116/activity/webview-demo-activity-676e355e.apk`）、正式版两包见 V-DBG-8（原生 `67b90f29…`、安卓窗口 `dc8761c7…`，未动）。每包另有中文名副本同目录（`网页演示.apk`，与 ASCII 名包逐字节一致）。**log 抓法**：`adb pull /data/data/com.example.webviewdemo/files/test-log.txt`，每次启动清空重写；每行带 `HH:MM:SS.mmm` 时间戳；截图另加 `adb shell dumpsys gfxinfo com.example.webviewdemo`。**注意**：两载体包同包名，测前须先卸载另一载体包再装；缎带在状态栏下方、标题栏之上（Dialog 版盖在标题栏之上、坐在屏幕最顶端；SurfaceView 版 `setZOrderOnTop` 的 surface 在窗口内容之上、状态栏之下，位置与 Dialog 版不完全相同，以截图为准；D-INT-115 起带子+文字中心回正（surface 正中）、带顶 -12.4dp 由屏幕角裁、`DEBUG` 全文在屏内可认，`DEBUG` 字已加粗加大；S4-SF 起文字改系统字体）。

### V-DBG-1 — 缎带在原生载体可见【待测】

测什么：原生载体 debug 包右上角见斜向红缎带 + 白字 `DEBUG`（补充稿 §12；(a) 回归：`Total frames rendered > 0`）。

1. 先卸载安卓窗口包（同包名 `com.example.webviewdemo`）：`adb uninstall com.example.webviewdemo`；再装原生载体 debug 包：`adb install -r ~/workspace/carrier-fix-b/dint116/native/webview-demo-native-52fef484.apk`（SHA 以包表为准）；启动应用（网页演示），等 2–3 秒。
2. 截图；再跑 `adb shell dumpsys gfxinfo com.example.webviewdemo`，看 `Total frames rendered` 与 `Contexts`。

过：截图右上角见斜向红缎带 + 白字 `DEBUG`（缎带红像素 > 100 px，方向下行 `\`，红斜率 > 0；缎带须呈暗红 (155,38,52)——若呈蓝色即通道互换未修好；**`DEBUG` 全文可认——五个字母 D/E/B/U/G 齐全，缺任一字母即不过**（dint114b 轮只见“BUG”，“DE”被裁；带顶可由屏幕角裁，文字须全文在屏内）；**字形为系统字体**（Roboto，笔画清晰、无位图锯齿——S4-SF 起不用像素字体，若字形仍是旧位图字（笔画方块感、锯齿）即不过）；`Total frames rendered > 0`（(a) 回归）；缎带在状态栏下方、标题栏之上。（面板圆角/边距判据见 V-DBG-3。）不过：3 秒后仍无缎带（先查 surface 回调是否到——见 §13 第 4 条；缎带比应用内容晚出现一瞬是预期，surfaceCreated 可能晚于 onCreate 返回一到两帧）；或缎带方向画反成 `/`（旋转方向错）；或帧数为 0（(a) 回归失败，先报 V-A1）。

### V-DBG-2 — 缎带在 activity 载体可见（Dialog 已换）【待测】

测什么：安卓窗口载体 debug 包右上角见斜向红缎带 + 白字 `DEBUG`（补充稿 §12；Dialog 代码已删，主机核对为主）。

1. 先卸载原生载体包（同包名 `com.example.webviewdemo`）；再装安卓窗口载体 debug 包：`adb install -r ~/workspace/carrier-fix-b/dint116/activity/webview-demo-activity-676e355e.apk`；启动应用，等 2–3 秒。
2. 截图；主机核对：DEX 无 `dismissDebugDialogs`、无 `__td_dbg_*_dlg` 字段、无 Dialog 缎带方法引用、无 7 个旧 debug native 方法（`nativeOnDebugSetup`/`SurfaceCreated`/`SurfaceChanged`/`SurfaceDestroyed`/`Frame`/`Toggle`/`IsExpanded`），有 `drawDebugRibbon`/`drawDebugPanel` 与 `nativeOnDebugLog`（主机已验，见包表注）；`dumpsys window windows` 无缎带/面板 Dialog 窗。

过：同 V-DBG-1 的截图口径（缎带红 > 100 px、方向下行 `\`、状态栏下方、标题栏之上，字形为系统字体）；主机核对三项全过。不过：截图无缎带（SurfaceView 替换失败）；或 DEX 仍含 Dialog 缎带引用（删除不彻底）；或仍有缎带/面板 Dialog 窗（旧实现残留）。

### V-DBG-3 — 点缎带展开/收起 + 穿透【待测】

测什么：点缎带展开/收起指标面板，缎带/面板之外的点按穿透到底层（补充稿 §12；AsterUI C/E 项口径）。

1. 两载体各一轮（原生包 `52fef484…`、安卓窗口包 `676e355e…`，各先卸载另一载体包再装）：启动，等 2–3 秒。
2. 点缎带斜带中段（缎带中心约 W-30dp、30dp，本机约 (1119, 97) px；D-INT-115 起缎带中心回正，D-INT-114 的下移点（状态栏下沿往下约 42dp、约 y=66dp）已作废，点那里不算数）→ 截图；再点一次 → 截图；点空白处与底层按钮各一次。
3. 抓 log：`adb pull /data/data/com.example.webviewdemo/files/test-log.txt`；找 `dbg onclick toggle expanded=<0|1>`、`dbg surface created|changed|destroyed kind=<0 缎带|1 面板>` 与 `dbg dispatch action=%d (%d, %d) super=%d ribbon=screen(%d,%d) %dx%d clickable=%d pressed=%d vis=%d` 行（D-INT-115 dispatch 探针，只记 DOWN/UP），按下「不过」段的判定树定位。

过：展开后见面板（288×208dp、暗底、头 + 4 卡 + 脚注，面板暗像素 > 20000 px）；**面板为圆角卡片**（四角为圆角、背景色与圆角外无残留色块；半径 12dp）；**里面四张小卡亦为圆角**（FPS/FRAME/BLIT/CMDS 四卡四角皆圆角、卡底色与圆角外无残留色块；半径 12dp，与外框一致）；**面板右、下各留 16dp 边距**（不贴屏幕右边缘与下边缘；本机约 52px）；**面板标题 `TieDirect Performance` 与绿色 `LIVE` 不重叠**（S4-SF 起量宽 + 右对齐 + 缩字/截断硬规则，dint115 轮截图标题压住 LIVE；标题与 LIVE 间须有空隙，任一字母压住即不过）；再点收起（缎带红仍在）；点空白处 overlay 状态不变、底层按钮仍能点到（AsterUI E 项口径）。不过：点缎带无反应——**先对口径，再判缎带**：原生侧演示须订阅 `触摸按下`（补充稿 §8.2 的依赖；未订阅则缎带点不开，不得判缎带没过——本轮 webview-demo 已按 R7 订阅三型，若仍点不开，按排查顺序定位：先看 log 有无 `dispatch touch` 行（无 → (b) 问题），再看演示是否订阅 DOWN（无 → 演示问题），最后看 SurfaceView 层级（有 dispatch 行、无 onClick → 层级问题）。**诊断打点（D-INT-114 补轮 + D-INT-115）**：点一次缎带、抓 log，对照——无 `dbg onclick` 行 → (a) 点按没到 onClick，先看 `dbg dispatch` 行：有 `dbg dispatch … super=1` 且 ribbon 矩形含点按坐标 → 点按到了 dispatch、super 消费了，但 onClick 未触发（命中框/层级问题）；有 `dbg dispatch … super=0` → View 树没消费（分发/订阅问题）；无 `dbg dispatch` 行 → 点按没到 dispatch（(b) 问题）；有 `dbg onclick`、无 `dbg surface created kind=1` → 面板 surface 未创建；有 `dbg onclick` + `kind=1` created、有 `dbg fps` 行、屏幕仍无面板 → 面板绘制内容问题；有 `dbg onclick` + `kind=1` created、无 `dbg fps` 行 → frame 回调未到。

### V-DBG-4 — FPS 更新【待测】

测什么：面板展开后 FPS 数值随帧率变化（补充稿 §12；`doFrame` 每秒推一次 native，面板 1 秒一画）。

1. 同 V-DBG-3 的包（任一载体）；面板展开，等 3 秒（期间滚动 WebView 或切页面，让帧率有变化）。
2. 抓 log + 两张截图（间隔 2 秒）。

过：log 见 `dbg fps=<n> frame_max=<m> ms` 行（每秒一行，展开时才打）；两张截图的 FPS 数值有变化（或 FPS > 0）；收起后面板不更新、log 停打。不过：展开 3 秒后 log 无 `dbg fps=` 行（推送未到）；或两张截图 FPS 数值恒定且为 `Idle`（采样未跑）；或收起后 log 仍每秒打行（收起未停推）。

### V-DBG-5 — 面板值正确【待测】

测什么：面板四卡与脚注的值与 gfxinfo 对照正确（补充稿 §12）。

1. 同 V-DBG-4 的包；面板展开；截图 + `dumpsys gfxinfo com.example.webviewdemo` 对照。

过：FPS 数值与 gfxinfo 帧率量级一致（> 0；静止页可为低值，但不得恒为 `Idle` 超过 3 秒）；FRAME 值为 1 秒窗口最大间隔（合理范围 < 1000ms，异常卡顿除外）；BLIT / CMDS 恒为 `--`；脚注为 `Blit --% / 1216 x 2688`（窗口像素尺寸，与 gfxinfo 的 1216×2688 一致）。不过：FPS 恒为 `Idle` 超过 3 秒（采样未跑）；或 FRAME 值 ≥ 1000ms 且无卡顿（窗口最大值算错）；或 BLIT/CMDS 不是 `--`（无可测等价物，不得编数）；或脚注尺寸与 gfxinfo 不一致。

### V-DBG-6 — Surface 重建【待测】

测什么：旋转/切后台再回前台后缎带重现、面板收起（S4-SF 起展开标志回 DEX 字段，旋转重建 activity 后面板收起，回 Dialog 版原行为；D-INT-115 前的“面板仍是展开态”口径已作废）。

1. 同 V-DBG-3 的包；面板展开态下旋转屏幕（或切后台再回前台）；截图。

过：缎带重现、**面板收起**（旋转后展开标志丢了，是有意行为——展开标志在 DEX 字段里，activity 重建即回初态收起；与 Dialog 版重建即收起一致）；无崩溃、无缎带丢失、无旧残影（旋转后截图缎带红仍 > 100 px）。不过：旋转后面板仍展开（状态未按设计回落）；或缎带丢失；或旧残影（上一帧内容漏出来，首画未清透明）。

### V-DBG-7 — 销毁无泄漏【待测】

测什么：退出后无漏窗、无崩溃，重进后缎带仍在、点按仍能展开/收起（补充稿 §12；SurfaceView 没有 `WindowLeaked`，那是 Dialog 窗的病）。

1. 按 BACK 退出（activity 载体）/ 切后台划掉（原生载体）；`adb logcat` 抓退出段；重进一次，点缎带。

过：logcat 无 `WindowLeaked`、无 `has leaked window`、无崩溃；重进后缎带仍在、点按仍能展开/收起（native 状态跨 activity 重建，见 §5.1）。不过：出现 `WindowLeaked` 或 `has leaked window`（释放漏了）；或重进后缎带丢失 / 点按无反应。

### V-DBG-8 — 正式版无标识【待测】

测什么：`--release` 构建的 DEX 不含 `"debug"` / `"DEBUG"` 字符串、不含缎带方法与字段、屏幕无缎带（补充稿 §12；任务外增补两包，仅供本项用）。

1. 主机核对：`strings` / `dexdump` 查两正式版包（原生 `~/workspace/carrier-fix-b/sf1/release-native/webview-demo-native-67b90f29.apk`、安卓窗口 `~/workspace/carrier-fix-b/sf1/release-activity/webview-demo-activity-dc8761c7.apk`；中文名拷 ASCII 路径再验）。
2. 各装包、启动，等 2–3 秒，截图。

过：DEX 不含 `"debug"` / `"DEBUG"` 字符串（`strings classes.dex | grep -i debug` 为空）；DEX 无缎带方法与字段；屏幕无缎带（截图右上角干净）。不过：DEX 仍含任一 `debug`/`DEBUG` 串（正式版门控漏了）；或屏幕见缎带（正式版生成了标识）。

### V-DBG-9 — (a)/(b) 回归【待测】

测什么：同一批包（带 (b) + 缎带）重跑 V-A1–V-A4 与 V-B1–V-B4，缎带不改变任一 V-A/V-B 的判定（补充稿 §12）。

1. 同一批包（原生 `52fef484…`、keytouch `db130864…`（未动，无 DEX）、coro `80db5b08…`）重跑 V-A1–V-A4 与 V-B1–V-B4（判定各自独立，见本节首）。

过：V-A 与 V-B 各自全过；缎带的存在不改变任一 V-A/V-B 的 log 行（`native window:` 行数、dispatch 行、tick 行均与无缎带轮一致）。不过：任一 V-A/V-B 项不过（先定位是 (a)/(b) 的问题还是缎带引入的回归，分开报）。

### V-DBG-10 — Activity 缎带重验【待测】

测什么：Activity 载体 debug 包（Dialog 已换 SurfaceView）重跑 V-DBG-1–V-DBG-5（补充稿 §12；用户 19:20 定的“须重验”）。

1. Activity 载体 debug 包（`~/workspace/carrier-fix-b/dint116/activity/webview-demo-activity-676e355e.apk`）重跑 V-DBG-1–V-DBG-5。

过：V-DBG-1–V-DBG-5 在 activity 侧全过。**旧 Dialog 包（SHA `cb499bcd…`）的结论不继承**——新实现须重新拿证据，不得以旧结论代新实现。不过：任一 V-DBG-1–V-DBG-5 在 activity 侧不过（Dialog 换 SurfaceView 的回归，分开报）。

| 包 | 体积 | SHA-256（前 16 位） | Android 包名 |
|---|---|---|---|
| `webview-demo-native-8cf939d5.apk`（统一 SurfaceView 缎带 V-DBG-1/V-DBG-3–V-DBG-9 包（原生载体），D-INT-114 重打；`~/workspace/carrier-fix-b/dint114/native/webview-demo-native-8cf939d5.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；与安卓窗口包同包名，须先卸载安卓窗口包再装；dint113 包 `8ee5b6e5…` 已作废：D-INT-114，缎带三修，勿再测；**D-INT-114 补轮重打新包 `2988cc04…`，见下**） | 182,016 | `8cf939d528bdd4530` | `com.example.webviewdemo` |
| `webview-demo-activity-b0e0cc62.apk`（统一 SurfaceView 缎带 V-DBG-2/V-DBG-3–V-DBG-10 包（安卓窗口载体），D-INT-114 重打；`~/workspace/carrier-fix-b/dint114/activity/webview-demo-activity-b0e0cc62.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；Dialog 缎带已换 SurfaceView，须重验，旧 Dialog 包 `cb499bcd…` 的结论不继承；dint113 包 `522777cc…` 已作废：D-INT-114，缎带三修，勿再测；**D-INT-114 补轮重打新包 `45bd23e0…`，见下**） | 182,924 | `b0e0cc6276d2ec5e` | `com.example.webviewdemo` |
| `webview-demo-native-release-eee0cd32.apk`（统一 SurfaceView 缎带 V-DBG-8 正式版包（原生载体），D-INT-114 重打；`~/workspace/carrier-fix-b/dint114/release-native/webview-demo-native-release-eee0cd32.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；任务外增补，仅供 V-DBG-8 用；dint113 包 `24336eb3…` 已作废：D-INT-114 重打（演示加高内容致 SHA 变），勿再测；**D-INT-114 补轮重打新包 `a18ee0c3…`，见下**） | 178,544 | `eee0cd326d357e5b` | `com.example.webviewdemo` |
| `webview-demo-activity-release-4df82470.apk`（统一 SurfaceView 缎带 V-DBG-8 正式版包（安卓窗口载体），D-INT-114 重打；`~/workspace/carrier-fix-b/dint114/release-activity/webview-demo-activity-release-4df82470.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；任务外增补，仅供 V-DBG-8 用；dint113 包 `c3b69b49…` 已作废：D-INT-114 重打（演示加高内容致 SHA 变），勿再测；**D-INT-114 补轮重打新包 `0393043c…`，见下**） | 179,392 | `4df82470b7385f5c` | `com.example.webviewdemo` |
| `webview-demo-native-2988cc04.apk`（统一 SurfaceView 缎带 V-DBG-1/V-DBG-3–V-DBG-9 包（原生载体），D-INT-114 补轮重打；`~/workspace/carrier-fix-b/dint114b/native/webview-demo-native-2988cc04.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；与安卓窗口包同包名，须先卸载安卓窗口包再装；dint114 包 `8cf939d5…` 已作废：D-INT-114 补轮（诊断打点），勿再测；**D-INT-115 重打新包 `66aced0a…`，见下**） | 182,288 | `2988cc04e38c7bd92` | `com.example.webviewdemo` |
| `webview-demo-activity-45bd23e0.apk`（统一 SurfaceView 缎带 V-DBG-2/V-DBG-3–V-DBG-10 包（安卓窗口载体），D-INT-114 补轮重打；`~/workspace/carrier-fix-b/dint114b/activity/webview-demo-activity-45bd23e0.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；Dialog 缎带已换 SurfaceView，须重验，旧 Dialog 包 `cb499bcd…` 的结论不继承；dint114 包 `b0e0cc62…` 已作废：D-INT-114 补轮（诊断打点），勿再测；**D-INT-115 重打新包 `9fbb1978…`，见下**） | 183,212 | `45bd23e09250d7cf` | `com.example.webviewdemo` |
| `webview-demo-native-release-a18ee0c3.apk`（统一 SurfaceView 缎带 V-DBG-8 正式版包（原生载体），D-INT-114 补轮重打；`~/workspace/carrier-fix-b/dint114b/release-native/webview-demo-native-release-a18ee0c3.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；任务外增补，仅供 V-DBG-8 用；dint114 包 `eee0cd32…` 已作废：D-INT-114 补轮（诊断打点），勿再测；**D-INT-115 重打新包 `55d513f8…`，见下**） | 178,824 | `a18ee0c3862578ec` | `com.example.webviewdemo` |
| `webview-demo-activity-release-0393043c.apk`（统一 SurfaceView 缎带 V-DBG-8 正式版包（安卓窗口载体），D-INT-114 补轮重打；`~/workspace/carrier-fix-b/dint114b/release-activity/webview-demo-activity-release-0393043c.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；任务外增补，仅供 V-DBG-8 用；dint114 包 `4df82470…` 已作废：D-INT-114 补轮（诊断打点），勿再测；**D-INT-115 重打新包 `72cedcd7…`，见下**） | 179,688 | `0393043c0c092aa5` | `com.example.webviewdemo` |
| `webview-demo-native-66aced0a.apk`（统一 SurfaceView 缎带 V-DBG-1/V-DBG-3–V-DBG-9 包（原生载体），D-INT-115 重打；`~/workspace/carrier-fix-b/dint115/native/webview-demo-native-66aced0a.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；与安卓窗口包同包名，须先卸载安卓窗口包再装；dint114b 包 `2988cc04…` 已作废：D-INT-115，分发极性倒置已修（if-nez → if-eqz）+ 缎带中心回正 + 探针，勿再测；debug 包与首版 dint115 打包逐字节同） | 185,936 | `66aced0a815e1e9f` | `com.example.webviewdemo` |
| `webview-demo-activity-9fbb1978.apk`（统一 SurfaceView 缎带 V-DBG-2/V-DBG-3–V-DBG-10 包（安卓窗口载体），D-INT-115 重打；`~/workspace/carrier-fix-b/dint115/activity/webview-demo-activity-9fbb1978.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；Dialog 缎带已换 SurfaceView，须重验，旧 Dialog 包 `cb499bcd…` 的结论不继承；dint114b 包 `45bd23e0…` 已作废：D-INT-115，勿再测；debug 包与首版 dint115 打包逐字节同） | 186,828 | `9fbb1978720e0040` | `com.example.webviewdemo` |
| `webview-demo-native-release-55d513f8.apk`（统一 SurfaceView 缎带 V-DBG-8 正式版包（原生载体），D-INT-115 重打；`~/workspace/carrier-fix-b/dint115/release-native/webview-demo-native-release-55d513f8.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；任务外增补，仅供 V-DBG-8 用；dint114b 包 `a18ee0c3…` 已作废：D-INT-115，勿再测；正式版 DEX 含 debug 的串 0 条（探针 debug_build 门控补后重打）） | 182,604 | `55d513f848f7a3fa` | `com.example.webviewdemo` |
| `webview-demo-activity-release-72cedcd7.apk`（统一 SurfaceView 缎带 V-DBG-8 正式版包（安卓窗口载体），D-INT-115 重打；`~/workspace/carrier-fix-b/dint115/release-activity/webview-demo-activity-release-72cedcd7.apk`；中文名副本 `网页演示.apk` 同目录，字节一致；任务外增补，仅供 V-DBG-8 用；dint114b 包 `0393043c…` 已作废：D-INT-115，勿再测；正式版 DEX 含 debug 的串 0 条（探针 debug_build 门控补后重打）） | 183,440 | `72cedcd750b8b4ae` | `com.example.webviewdemo` |

## 第 4 阶段启动器图标真机验证 V-I-1–V-I-5（待测，D-INT-129）

包在 `~/workspace/icon-fix/`（webview-demo，两载体 × debug/release）：
- 原生 debug：`out-native-debug/网页演示.apk`，220,622 字节，
  SHA-256 `1321dc51071b2844a3ba53a5844e921482831bebf1ef376eb3b6060ac662cdfc`
- 安卓窗口 debug：`out-activity-debug/网页演示.apk`，220,642 字节，
  SHA-256 `bf3c742c19365bf1c7627f3952220ed8ee8db79c8b4c6849d8dc4c9780fc2861`
- 原生 release：`out-native-release/网页演示.apk`，213,218 字节，
  SHA-256 `fbc0a33c0deb6d6196ed2165ada8dcd2958be43572b350949902b302464d926e`
- 安卓窗口 release：`out-activity-release/网页演示.apk`，213,174 字节，
  SHA-256 `08a887916347377ee06da0e42282bc29af74f010ac6a2551131233f54afd1d56`
- main 基线（V-I-5 对照）：`main-baseline/网页演示.apk`，186,865 字节，
  SHA-256 `67d4e0c7c5d78b98a9a9d3d85ec8f40848c4503cacd66a22f575fc60be953c84`
  （2026-12-10 用当前 main `e10f89c` 重打，与 e2aff9e 版逐字节同——
  Q_rsqrt 不影响本演示输出，属确定性构建的预期结果）
图标是显示问题，log 行证明不了，截图为准。

### V-I-1 — 引用与包结构（主机，I-7 已验，写在这里备查）

- `aapt2 dump xmltree <apk> --file AndroidManifest.xml`：
  `android:icon(0x01010002)=@0x7f010000`（无 AAR 工程里为
  `0x7f010000`），**无** `(Raw: "@mipmap/...")` 后缀（有 Raw 即仍是
  字符串，不过）。
- `unzip -l <apk>`：`res/mipmap-mdpi|hdpi|xhdpi|xxhdpi|xxxhdpi/ic_launcher.png`
  （5 个）+ `resources.arsc`（1 个）；`res/` 总数不再是 0。
- `tiecc verify-apk` PASS（含第 13 行“启动器图标”，V-S11）；
  `apksigner verify` v2/v3 均为 true；同输入重打逐字节同 SHA。
- D-INT-128 第二轮（2026-12-10，主机已验）：清单 STORED、未压缩条目
  4 字节对齐、.so/dex ZIP 内 16K 对齐、arsc 增 string/app_name
  （0x7f020000，值“网页演示”）、activity 补 label（值与应用 label
  同）；`aapt2 dump resources` 见 string/app_name 行；`zipalign -c 4`
  全过；.so/dex 数据偏移 %16384==0（直接读偏移表；`zipalign -c 16384`
  不是正确检查——它要求每个未压缩条目都 16K 对齐，见图标设计稿
  §5.3 附注）。main 基线仍 FAIL V-S11（既有：main 无图标实现，
  icon 仍是字符串“@mipmap/ic_launcher”且无 arsc）。
- D-INT-128 第三轮（2026-12-10，主机已验）：串池属性名在前（14 条
  属性名在池首，其余串仍按 UTF-16 码点序在后）+ 资源映射改短映射
  （只覆盖 14 条属性名，与 aapt2/Aster 同构；清单 1884→1800 字节）；
  其余主机核验与第二轮同。

### V-I-2 — 负对照（主机，I-7 已验）

- 旧包（main `6c35370` 打的 bridge2/webview 包）：aapt2 仍显示字符串
  + `res/` 为 0，新检查 V-S11 对旧包**失败**（检查本身须对旧形态
  敏感，不是恒通过）。
- 探针：临时删默认图生成 → 构建期报错，不出包（fail-closed 的证据；
  探针做完即撤，不留分支）。

### V-I-3 — 默认图标（真机，两载体）【待测】

1. 各装原生与安卓窗口包一次（debug 包先测，release 包再测一次）。
2. 启动器见深红圆角方块 + 白色 “TD” 图标（**截图为准**，不是 log 行）；
   点图标能启动（与旧行为一致）。
3. 辅助证据（截图为主）：`adb shell dumpsys package <包名>` 的
   `applicationInfo.icon` 非 0。

过：两载体 × debug/release 共 4 次，启动器图标可见且图案一致（深红
圆角方块 + 白 “TD”），点按能启动。

### V-I-4 — 自定义图标（真机 + 主机）【待测】

- 主机（I-7 已验）：`tiedirect.proj [android] icon = <一张 192x192 测试 PNG>`，
  重打，aapt2 仍为 `@0x7f……` 引用，arsc 仍在；换一张图重打，包 SHA 变、
  图标像素变（解包 `res/mipmap-xxxhdpi/ic_launcher.png` 与母版逐像素比对）。
- 主机负对照（I-7 已验）：`icon` 指不存在的路径 / 非 PNG / 非正方形 /
  边长 <192 → 构建期报错，不出包（四种各一例，MFT-352）。
- 真机：卸载重装后启动器见新图（**须卸载重装，不要覆盖安装**——启动器
  缓存旧图标，覆盖安装可能仍显示旧图）。自定义图标真机包（2026-12-10
  补打，母版为测试夹具 `tests/packaging/fixtures/icon/master192.png`：
  红/绿/蓝/粉绿渐变四格，与默认深红 “TD” 图一眼可辨；xxxhdpi 像素与
  母版逐像素一致，`verify-apk` PASS，apksigner v2/v3 true）：
  - 原生：`~/workspace/icon-fix/out-native-custom/网页演示.apk`，275,037 字节，
    SHA-256 `9dd6a3ac71b26773cac129dd9588edc63cc8893fe6393820b6f154bf3ea9ca59`
  - 安卓窗口：`~/workspace/icon-fix/out-activity-custom/网页演示.apk`，275,057 字节，
    SHA-256 `a40e6a58cd0e96210edf279621ebdf7607e60626c3b3b43fc5e3b0fdd07b49d0`

过：卸载重装后启动器见新图（截图为准）。

### V-I-5 — 回归（主机 + 真机）【待测】

- 主机（I-7 已验）：全量套件通过；e2e 11 演示构建通过；webview-demo 的
  aapt2 dump 除 icon 行外与合入前逐项一致（合并接通无其它清单变化）。
- 真机：任一已验证过的演示（如 bridge2-demo）重打后 V-E8–V-E14 关键行
  不变（图标改动不碰运行时，回归只须抽查一轮，不重跑全部真机项）。

## 已完成的（不用重测）

- **V10 TTS 负向**：机上无引擎 → `tts init status -1` → `语音合成失败`，无崩溃。已过。
- **V11 悬浮窗**：adb 授权后浮层显示；触摸浮层，log 多行 `悬浮窗触摸`（按下/移动/抬起全有）。已过。
- **V13 资源**：log 有 `你好 TieDirect`，无崩溃。已过（2026-12-04 01:42）。

## 暂缓（不要测）

- **V10 TTS 正常路径**：NX789J 无 TTS 引擎（负向路径已过）。用户另有一台有“文字转语音输出”的手机，但 2026-12-04 12:55 在那台上测仍是 `tts init status -1` → `语音合成失败`。根因已定（D-INT-72）：清单缺 Android 11+ 包可见性 `<queries>`（旧包 aapt2 验得 queries 出现 0 次），TextToSpeech 绑不上引擎。修复：新增 `@附加能力("语音合成")` 语法（capabilities.def 的 tts 行把 `<queries><intent><action android:name="android.intent.action.TTS_SERVICE"/></intent></queries>` 写进清单），并修 driver 用 CLI `--capability` 覆盖源码能力的 bug（源码能力曾被整个丢掉）。新包 SHA `bb7abe63…`（93,342 字节），主机已验清单含 TTS_SERVICE。**请在有 TTS 引擎的那台手机上重测**：装新包、启动、抓 log，预期 `语音合成就绪` → `语音朗读开始` → `语音朗读完成`（不再是 `tts init status -1` / `语音合成失败`）。2026-12-04 15:08 用户在有引擎的手机上测：**已过**——log：`tts init status 0` → `语音合成就绪` → `语音朗读开始 u1` → `语音朗读完成 u1`，用户听到“你好”语音播报。D-INT-72 真机确认修好。

## 现在能测的

### V8/V9 — WebView + JS 桥（`webview-demo.apk`）【待测，D-INT-80 Activity 载体新包】

测什么：WebView 显示 data: URL 页面、JS 桥调通。

1. `adb install -r stage3/webview-demo.apk`，启动应用（网页演示），等 2–3 秒。
2. 抓 log：`adb logcat -d -s TieDirect > V8.log`。
3. 屏幕应有大标题 `你好TieDirect`，下面 `你好 世界|普通方法不可达`；log 里找 `网页加载完毕` 与 `JS桥调用 问候 世界`。

过：屏幕两行字都有、log 两行都有、无崩溃。
当前状态：未过——2026-12-04 08:40 用户确认屏幕还是黑屏（此前凭 log 行判“已过”是错的，屏幕才是判据）。探针结果（D-INT-68，V8 log 11:54）：`探针 宽非零`、`探针 高非零`、`探针 可见` 三行全有，页面已加载、JS 桥已调通——不是布局、不是可见性，是渲染/合成问题（WebView 有尺寸、可见、内容已加载，但像素没到屏幕）。D-INT-70（`49f33a8`）：双保险——运行时首帧绘制（D-INT-69，`90d475f`，去启动窗口）+ WebView 设软件渲染层（`setLayerType(1, null)`，网页内容经 CPU 画进视图层级，绕过 GPU 合成路径）；log 里新增 `WebView 软件渲染已设置` 行确认新包在跑。等新包真机复验，仍以屏幕出现两行字为准，不只看 log。2026-12-04 14:10 复验：仍黑屏（截图 14:03:33 全黑）；log 证实两项修复都在包里（`WebView 软件渲染已设置`、`native window: first frame 1216 x 2688 format 4` 共 5 行），页面已加载、JS 桥已调通、探针宽非零/高非零/可见——均未见效。D-INT-73（`4d63e47`）：根因是 D-INT-69 的首帧黑帧与 WebView 共用同一 window surface、后提交的 buffer 盖住先提交的——黑帧在窗口创建与每次 `onNativeWindowRedrawNeeded` 都绘，而 WebView 内容 14:03:15.364 已渲染完，截图 14:03:33 时最后提交的 buffer 是 14:03:31 的黑帧。修为 `onNativeWindowRedrawNeeded` 不再绘黑帧（只更新窗口指针，由框架重绘 View）；窗口创建时仍绘（View 尚未渲染进 surface，安全）。新包 99,389 字节 SHA `b9938f79…`，待真机复验，仍以屏幕出现两行字为准。2026-12-04 15:04 真机复验：仍黑屏；log 证实 D-INT-73 已生效（`native window: first frame` 只剩 1 行创建时的，redraw 黑帧没了），页面已加载、JS 桥已调通、探针宽非零/高非零/可见——仍未见效。诊断中（D-INT-75：须判定创建时那一次黑首帧是否就是盖子，或 WebView 像素根本没到 surface）。2026-12-04 15:31 诊断包已出（D-INT-75，提交 `f3585ac`）：创建与 redraw 均不再绘首帧——运行时只接管窗口（记指针）、不再向 surface 提交任何 buffer；新包 98,261 字节 SHA `24c9bd69…`。log 里将不再有任何 `native window: first frame` 行（可据此确认新包在跑；其余 log 行不变）。判据：屏幕出现两行字 → 创建时那一次黑首帧就是盖子；仍黑屏 → 黑帧无罪，下一步查 View/surface 管线。注意：keytouch-demo 未重打（仍为 `ff7d79c6…`，含首帧），V16 不受影响。2026-12-04 15:34 真机复验：仍黑屏；log 证实新包在跑（`first frame` 行 0 行），页面已加载、JS 桥已调通、探针宽非零/高非零/可见——**黑帧无罪**。诊断中（D-INT-76：查 View/surface 管线；先出最小原生对照样例——NativeActivity + 普通 TextView，看是不是所有 View 都不显示）。2026-12-04 15:41 诊断包已出（D-INT-76，提交 `8582371`）：（1）对照样例 `stockview-demo.apk`（20,925 字节，SHA `4fd0adf2…`，纯 NDK NativeActivity + JNI setContentView 普通 TextView，白底黑字“你好视图”，不绘任何原生帧；log 标签 `StockView`，约 1.5 秒后打探针行）：屏幕出现白底黑字 → View 层级能画，是 WebView 特有的；仍黑屏（但 log 有 TextView 探针行、宽高非零、可见、已附加、已显示）→ 所有 View 都不显示，断点在 View/surface 层。（2）`webview-demo` 新包 100,517 字节 SHA `942241da…`：加 View 层级状态探针（`探针 已附加/已显示/窗口可见/有焦点/装饰可见`）+ 强制 `invalidate`/`requestLayout`（打 `探针 已强制重绘`）。判据：新探针行全“好”（已附加、已显示、窗口可见、有焦点、装饰可见）但屏幕仍黑 → View 画了但像素没到 surface；若某探针行“坏”（如未附加）→ View 根本没进绘制管线。注意：keytouch-demo 未重打（仍为 `ff7d79c6…`，含首帧），V16 不受影响。2026-12-04 16:36 真机复验：**两个都是黑屏**（用户截图：对照样例黑屏；WebView 未截图，跟之前一样）。V8_73 log（webview 探针包）：新探针行全“好”（已附加/已显示/窗口可见/有焦点/装饰可见/已强制重绘），旧探针全有，页面已加载、JS 桥已调通——**任何 View 在此 NativeActivity 设置里都不显示**，View 层级自认正常但像素没到屏幕。用户给方向：NativeActivity 原生可参考 aster/asterUI，再不行直接用 `android.app.Activity` 作载体；当前先找原因。诊断中（D-INT-77：参照 Aster 运行时对比窗口/事件循环，查 ViewRootImpl 是否真画、Choreographer 是否分发、surface 是否呈现；备 dumpsys gfxinfo/SurfaceFlinger 命令经我转用户）。2026-12-04 16:37 诊断进展（D-INT-77，提交 `bdb94cf`）：Aster 对比已核——AsterUI 窗口创建时显式 `ANativeWindow_setBuffersGeometry(win, 0, 0, 1)`（RGBA_8888）并用独立泵线程持续向 ANativeWindow 提交帧（首帧无条件 present，启动窗口随之消失）；TieDirect 从不设 buffers geometry，窗口格式读数 RGB_565（=4），D-INT-75 后原生侧不再提交任何 buffer；stock 样例亦然。逻辑排除已闭合：黑帧、WebView、TieDirect 运行时均已排除（对照样例不含三者仍黑）。剩下两种可能：(1) 启动窗口永不消失——没有任何 buffer 提交到窗口 surface，ViewRootImpl 也从未画出首帧；(2) 主窗口 surface 的 buffer 从未被 SurfaceFlinger 呈现。新增诊断探针：运行时窗口创建时打 `native window: <宽> x <高> format <格式>`（D-INT-77 提交；webview 新包 101,101 字节 SHA `6dde27b2…`，三重验证全过，.so 含 `native window: %d x %d format %d`、`first frame` 0 处）。决定性对照样例 `stockred-demo.apk`（20,924 字节，SHA `eca13176…`，纯 NDK，stockview + 仅一次红色原生帧，log 标签 `StockRed`）：红屏无字 → 原生 buffer 能呈现、ViewRootImpl 从不画；红屏 + “你好视图” → ViewRootImpl 能画，唯一毛病是从未提交过 buffer；仍黑屏 → 连原生 buffer 都从未被呈现，断点在窗口/surface 层。另须跑 dumpsys（应用须在前台时跑；下面命令一键完成：启动应用、等 4 秒、抓输出存文件，发回文件）：① `adb shell "am start -n com.example.stockred/android.app.NativeActivity; sleep 4; dumpsys gfxinfo com.example.stockred" > gfxinfo-stockred.txt`（看 `Total frames rendered`：0 = ViewRootImpl 从没画；>0 = 画了但没呈现）；② `adb shell "am start -n com.example.webviewdemo/com.example.webviewdemo.TieDirectActivity; sleep 4; dumpsys gfxinfo com.example.webviewdemo" > gfxinfo-webview.txt`（同上）；③ `adb shell "am start -n com.example.stockred/android.app.NativeActivity; sleep 4; dumpsys SurfaceFlinger --list" > sf-list.txt`（看 stockred/webview 的层是否存在）。判据以 dumpsys + 红屏样例为准。用户后备方案已记：若证据表明 NativeActivity + View 根本走不通，改 `android.app.Activity` 作载体，由用户定，不擅自改。2026-12-04 17:27 真机复验：**红色屏幕出来了，webview 还是黑屏**。四份证据已核：gfxinfo-stockred：**Total frames rendered: 0**（ViewRootImpl 从没画过一帧），但 GraphicBufferAllocator 有一个 1216x2688 format 4 的 buffer（原生红帧用的）；gfxinfo-webview：**Total frames rendered: 0**，GraphicBufferAllocator **0 KB**（一个 buffer 都没分配过）；V8_74 log（webview 新包）：`native window: 1216 x 2688 format 4` 诊断行在，页面已加载、JS 桥已调通、全部探针“好”，仍黑屏。结论：**ViewRootImpl 在 NativeActivity 里一帧都没画过（两包都是 0 帧）；原生 surface 是好的（红帧能呈现）。** 窗口格式 RGB_565（format 4），而 AsterUI 显式设 RGBA_8888。诊断中（D-INT-78：首选修法是在窗口创建时调 `ANativeWindow_setBuffersGeometry(win, 0, 0, RGBA_8888)`，判据为格式行变 `format 1` + gfxinfo 帧数 > 0 + 屏幕出现字；若不生效则确认机制（Choreographer/vsync）并回报 Activity 载体切换方案，不擅自改）。2026-12-04 17:29 修复已出（D-INT-78，两份提交：`31cad38` 窗口创建时设 RGBA_8888 + `50888c8` 恢复创建时首帧——D-INT-75 实验已证黑帧无罪，纯原生活动靠首帧去启动窗口保触摸；redraw 时仍不绘）：（1）`webview-demo.apk` 新包 102,045 字节 SHA `522dff01…`，三重验证全过；（2）`stockview-demo.apk` 新包 20,925 字节 SHA `57d49df8…`（对照样例原生代码里同样加了设格式一句，log 打 `stockview: window <宽> x <高> format <旧> -> <新> (setBuffersGeometry rc=<码>)`）；（3）`keytouch-demo.apk` 新包 88,557 字节 SHA `2d8b617a…`（同一运行时，首帧已回 .so，V16 须重验触摸确认不受影响）。全量套件 **4895/4895**（基线 4866，+29 全是 runtime 新增断言：格式修复 +18、首帧恢复 +11；14 套件全 PASS，permission 5/5 是设 $TIECC 后干净重跑的结果）。判据：① webview log 里 `native window: 1216 x 2688 format 1`（原为 format 4）；② `dumpsys gfxinfo` 的 `Total frames rendered > 0`（原为 0）；③ stockview 出现“你好视图”、webview 出现两行字。仍以屏幕出现字为准，不只看 log。若仍黑屏：按 D-INT-78 方案走机制确认（Choreographer/vsync）+ Activity 载体切换回报，不擅自改。2026-12-04 18:50 真机复验：**WebView、stockview 还是黑屏**。V8_78 log：`native window: 1216 x 2688 format 1`（判据①达成）、首帧已回（format 1），页面已加载、JS 桥已调通、探针全“好”——唯独 `探针 无焦点`（上一轮是 `有焦点`）；gfxinfo-webview：**Total frames rendered: 0，仍是 0**（判据②未达成），buffer 已是 format 1、12768 KiB。结论：**RGB_565 假设已死**——格式已是 1，ViewRootImpl 仍 0 帧。**V16 重验已过**（V16_81 log：`触摸按下` 17 次、`按键按下` 4 次）。诊断中（D-INT-79：机制确认——Choreographer/vsync、渲染线程、焦点变化——+ Activity 载体切换方案回报，不擅自改）。2026-12-04 18:59 机制已定（D-INT-79，方案文档 `stage3/D-INT-79-ACTIVITY-CARRIER-PLAN.md`）：**RGB_565 假设已死，断点在 NativeActivity 窗口本身**——排除链已闭合 8 项：黑帧、WebView 特有、TieDirect 运行时、格式、View 未附加/不可见/无 surface、主 Looper 被堵（onPageFinished 在 UI 线程正常投递；stock 样例根本不跑循环）、vsync 全局坏掉（overlay 悬浮窗同一进程、同一主线程、同一 Choreographer 能出帧）、surface 坏掉（原生帧能呈现）；剩下的唯一解释是 NativeActivity 窗口自己的 ViewRootImpl 从不发起一次绘制（Contexts: 0、未发任何绘制命令）。`探针 无焦点` 定性为时序抖动（探针跑在启动后约 130ms，3 秒后触摸已到泵；焦点不是首绘前提）。本轮**不出探针包**（胜负已分，子问题不影响修法）。下一步等用户点头：载体改为 `android.app.Activity`（方案已出：载体父类、JNI 入口取代 `ANativeActivity_onCreate`、SurfaceView 替纯原生演示的原生窗口、dispatchTouchEvent/dispatchKeyEvent 替 AInputQueue、清单去 `android.app.lib_name`；先只在 webview-demo 试点，开关控制，NativeActivity 路径保留）。2026-12-04 19:18 探针包已出（D-INT-79，两份提交：`e7f1bf3` webview 探针④ + `9e92fff` 方案文档 `stage3/D-INT-79-ACTIVITY-CARRIER-PLAN.md`）：webview-demo 新包 103,405 字节 SHA `c72bf6b4…`，三重验证全过（构建自验通过、verify-apk PASS、apksigner v2+v3 true）。探针④：创建完毕里挂 `View.post`（主线程回调）与 `View.postOnAnimation`（帧回调），加载完毕里打 `探针 帧回调触发/未触发` 与 `探针 主线程回调触发/未触发`。判读：两者都触发 → ④排除，断点在 NativeActivity 窗口的 ViewRootImpl 绘制步骤；只主线程回调触发 → Looper 在泵、VSYNC 未送达，④确认；两者都未触发 → 主 Looper 被堵（与 onPageFinished 证据矛盾）。全量套件 **4895/4895**（与 D-INT-78 基线持平，零删减）。等用户测探针包回传两行探针结果，再定换不换载体。2026-12-04 19:35 真机复验：**V8 还是黑屏**。探针④结果：`探针 帧回调触发` + `探针 主线程回调触发`——**两者都触发，④排除**：主 Looper 在泵、VSYNC 已送达（Choreographer 工作）；断点在 NativeActivity 窗口的 ViewRootImpl 绘制步骤本身。gfxinfo-webview：**Total frames rendered: 0，仍是 0**。按 D-INT-79 方案，两种探针结果修法相同——换 `android.app.Activity` 载体；等用户点头。用户 2026-12-04 19:36 点“换 Activity 载体”。已立 D-INT-80 按方案实施（先只在 webview-demo 试点，开关控制，NativeActivity 路径保留）。2026-12-04 15:39 实施完成（九份提交：`4226e09` 载体种类贯通 + `--carrier` 开关、`ffd64e8` DEX 载体 Activity 模式、`6aec93c` Activity 载体运行时、`ef718d0` 后端 JNI 入口 + 链接根符号、`a404093` 清单去 `lib_name`、`829b1c2` 载体假设三处漏网收尾 + 无 DEX 时 CLI-305 fail-fast、`35157ea` 平台核对跳过 `$td` 用户体、`b33900c` 合成命名放行 `$td`、`259e201` 改名用户体去掉体内 super 调用）：载体父类改 `android/app/Activity`，`System.loadLibrary` + 新 JNI 入口 `Java_com_example_webviewdemo_TieDirectActivity_nativeOnActivityCreate` 取代 `ANativeActivity_onCreate`，`dispatchTouchEvent`/`dispatchKeyEvent` 替 AInputQueue，清单无 `android.app.lib_name`。新包 109,653 字节 SHA `5c041759…`，三重验证全过（构建自验通过、verify-apk PASS 12 行、apksigner v2+v3 true；另核：DEX 载体超类 `android/app/Activity`、`onCreate$td` 在、`.so` 导出 JNI 入口且无 `ANativeActivity_onCreate`、无裸 `td_` 未定义符号）。全量套件 **5175/5175**（基线 4895，+280：dex +123、runtime +96、native +50、manifest +7、packaging +1、cli +3，零删减）。**请重测 V8/V9**：先卸载旧包再装新包（`adb uninstall com.example.webviewdemo` 后 `adb install stage3/webview-demo.apk`，不要覆盖安装——载体类变了），启动应用，等 2–3 秒。判据仍以**屏幕出现两行字**为准（`你好 TieDirect` + JS 桥结果），再加 `dumpsys gfxinfo com.example.webviewdemo` 的 `Total frames rendered > 0`；log 里仍应有页面已加载、JS 桥已调通、探针行全“好”。注意：新包是 Activity 载体，与探针④包（SHA `c72bf6b4…`，NativeActivity 载体）不同，务必核对 SHA 再测；旧包已备份在 `~/workspace/dint79/webview-demo-dint78-522dff01.apk`（D-INT-78 版）。若仍黑屏，回传 V8 log + gfxinfo + 截图，修法按 D-INT-79 方案走下一步诊断。真机第十一轮（2026-12-05 07:27，用户测 D-INT-80 新包 SHA `5c041759…`）：**启动即崩**——`VerifyError: Verifier rejected class com.example.webviewdemo.TieDirectActivity`，`dispatchKeyEvent` 与 `dispatchTouchEvent` 都在 **[0x0] 首条指令**上报 `instance field access on object that has non-reference type Undefined`，类实例化（`Class.newInstance`）即被拒，应用完全起不来。定性：这两个 dispatch 方法只存在于 D-INT-80 的 Activity 载体 DEX（`ffd64e8`），是载体模板 dispatch 包装体的 codegen 缺陷，不是装错包、不是覆盖安装残留。已立 **D-INT-81** 派修（先反汇编定位 [0x0] 处指令与寄存器，再修根因）。2026-12-05 修复完成（两份提交：`32acabf` dispatch 寄存器错位——this 须是 v3（ins 首寄存器），结果用局部 v2；`3d54594` dispatch 寄存器结构回归测试）：根因是载体模板 `build_dispatch_method` 把 this 写成 v2——DEX 规定 ins 必须是最高的 ins_size 个寄存器（registers_size=5、ins_size=2 时 this=v3、事件=v4），v2 是入口未定义的局部寄存器，ART 在 [0x0] 首条 iget 即拒载整个类；分支语义本身是对的（if-nez：已消费跳 return、未消费走 super）。反汇编已核新包两 dispatch 方法首条为 `iget-wide v0, v3`、invoke-static `{v0,v1,v4}`、invoke-super `{v3,v4}`。新包 109,653 字节 SHA `2ad4e2fa…`，三重验证全过（构建自验通过、verify-apk PASS 12 行、apksigner v2+v3 true）。全量套件 **5199/5199**（基线 5175，+24 全是 dispatch 寄存器断言，零删减）。**请重测 V8/V9**：先卸载旧包再装新包（`adb uninstall com.example.webviewdemo` 后 `adb install stage3/webview-demo.apk`，不要覆盖安装——载体类变了），启动应用，等 2–3 秒。判据仍以**屏幕出现两行字**为准（`你好 TieDirect` + JS 桥结果），再加 `dumpsys gfxinfo com.example.webviewdemo` 的 `Total frames rendered > 0`；log 里仍应有页面已加载、JS 桥已调通、探针行全“好”。注意：新包 SHA 须核对（`2ad4e2fa…`），与崩的 D-INT-80 包（`5c041759…`）不同；旧 DEX 反汇编证据已存 `~/workspace/dint81/`。若仍黑屏，回传 V8 log + gfxinfo + 截图。真机第十二轮（2026-12-05 08:02，用户测 D-INT-81 新包 SHA `2ad4e2fa…`）：**又一新崩**——`SuperNotCalledException: Activity ... did not call through to super.onCreate()`，dispatch 的 VerifyError 已修好（类能实例化了），但 `onCreate` 没调 `super.onCreate()`。高度怀疑与 D-INT-80 的 `259e201`（改名用户体去掉体内 super 调用）有关：`ffd64e8` 包装是“用户体 `onCreate$td` **或** super”，有用户体时包装体只调 `onCreate$td`，而 `onCreate$td` 里的 super 又被 `259e201` 删了，于是谁也没调。已立 **D-INT-82** 派修（先反汇编定性，再修；同时核对 onStart/onDestroy 等其它生命周期包装体有无同款缺 super 问题）。2026-12-05 修复完成（两份提交：`de2f8a3` 模板修复 + `7417f3b` 测试）：反汇编定性——旧包 `onCreate` 包装体是 loadLibrary → `nativeOnActivityCreate` → `invoke-virtual onCreate$td` → return，全程无 invoke-super；`onCreate$td` 内也无 invoke-super（被 `259e201` 删了）。`259e201` 注释前提是错的：包装体是“用户体**或** super 二选一”，有用户体时只调用户体不调 super。修法：三包装体（onCreate/onStart/onDestroy）一律先调一次 super 再调用户体（onCreate 顺序为原生初始化在先、super 在中、用户体在后；onStart/onDestroy 为 super 在先、用户体在后、native 在后）；无用户体时码元与旧版完全一致（onCreate 12、onStart 9、onDestroy 7），有用户体时 onCreate 12→15、onStart 9→12、onDestroy 7→10；onPause/onResume 无包装体（直接同名覆写，super 调用合法且不被 strip），不受影响。新包 109,669 字节 SHA `e8ca325b…`，三重验证全过（构建自验通过、verify-apk PASS 12 行、apksigner v2+v3 true）；反汇编已核新包 `onCreate` 15 码元，[0008] `invoke-super Activity.onCreate` → [000b] `invoke-virtual onCreate$td`，super 恰好一次，`onCreate$td` 内无 invoke-super（校验项 66 合规）；`onStart`/`onDestroy` 首条均为 invoke-super。全量套件 **5235/5235**（基线 5199，+36 全是包装体 super 断言，零删减）。**请重测 V8/V9**：先卸载旧包再装新包（`adb uninstall com.example.webviewdemo` 后 `adb install stage3/webview-demo.apk`，不要覆盖安装——载体类变了），启动应用，等 2–3 秒。判据仍以**屏幕出现两行字**为准（`你好 TieDirect` + JS 桥结果），再加 `dumpsys gfxinfo com.example.webviewdemo` 的 `Total frames rendered > 0`；log 里仍应有页面已加载、JS 桥已调通、探针行全“好”。注意：新包 SHA 须核对（`e8ca325b…`），与崩的 D-INT-81 包（`2ad4e2fa…`）不同；旧 DEX 反汇编证据已存 `~/workspace/dint82/`。若仍黑屏，回传 V8 log + gfxinfo + 截图。真机第十三轮（2026-12-05 08:55，用户测 D-INT-82 新包 SHA `e8ca325b…`）：**能启动、无崩溃，D-INT-82 已确认修好；但屏幕白屏无字**（标题栏 `com.example.webviewdemo.TieDir…` 在，内容区全白、空白——是白屏不是黑屏，窗口已起来但两行字都没出）。log（`V8_84_afxn.log`，仅 35 行）三处新警告：`load app class: no activity`（两次）、`register natives for class: cannot load com.example.webviewdemo.桥接`、`js interface wrap: no activity`（NativeActivity 载体时是成功行 `js interface wrapped 桥接`）；log 在 `WebView 软件渲染已设置` 后即断，无页面已加载、无 JS 桥调用、无网页加载完毕、无探针行。注意 `activity handle set` 在 `js interface wrap: no activity` 之前，句柄已设但 wrap 仍报 no activity——高度怀疑这些路径仍在查 ANativeActivity 指针（Activity 载体下为 NULL）。已立 **D-INT-83** 派修（追踪三处警告的 activity 指针来源 + $code$0 在软件渲染后的流向）。用户 2026-12-05 08:59 补传完整 log（`05_12-08-58-36_776_86_e79q.log`，约 2.5 秒）并说“等多少秒都没有”——不是时机问题，流程是死了不是慢了。新事实：WebView 本身没问题（工厂 156.0.8078.47 加载、chromium .so 加载）；View 管线是活的（DecorView 已挂载、ViewRootImpl 已启动 traversal、窗口 1216x2688 有焦点）；TieDirect 行在 `WebView 软件渲染已设置` 后彻底断了（之后 1.6 秒再无任何 TieDirect 行），$code$0 很可能在软件渲染后中断，setContentView 与 loadUrl 都没发生——DecorView 是空的，与白屏空白对得上；三处 no activity 警告原样复现。已把新 log 与分析转给 D-INT-83 代理。D-INT-83（2026-12-05 09:00 派单，修好）：根因已定（反汇编 + 源码为准）——`td_jni_load_app_class` 与 `td_js_interface_wrap` 仍在查 `ANativeActivity* g_td_activity`（Activity 载体下恒为 NULL），正确取法是 D-INT-80 引入的 `td_activity_jobject()`。后果有三：① 桥接类注册失败（`cannot load ...桥接`，`nativeJs_问候` 未注册）；② JS 接口包装失败（wrap 返回 NULL）；③ `$code$0` 的 JNI 调用在懒加载持有类时走同一 load 路径失败，调用被跳过——**`$code$0` 一次都没跑**，故无 setLayerType/客户端/JS 开关/探针/loadUrl。另修同款权限 rationale 路径（Activity 载体下永久拒绝永为假）。反汇编订正一点：**setContentView 其实跑了**——`onCreate$td` 是 `new WebView` → 写字段 → 读字段 → `setContentView` 的直行代码，完整 log 里 WebViewFactory 于 .831 加载即证明 `new WebView` 已跑，后面的 setContentView 无异常可插队；DecorView 里有 WebView，只是它从未拿到页面——白屏是“空 WebView”不是“空 DecorView”。两份提交：`9bd8fc1` 运行时修复 + `2342bce` 回归测试（纯 Activity 态下表注册/直接注册/包装均须成功；旧代码下 11 处断言失败）。全量套件 **5252/5252**（基线 5235，+17 全是新回归测试；run_all.py 的 dex 套件 600 秒超时是已知资源问题，dex 已逐套件直跑 1973/1973，其余 13 套件 + e2e 逐项核过）。新包 109,717 字节 SHA `0993394b…`，三重验证全过（构建自验、verify-apk PASS、apksigner v2+v3 true）；DEX 与 D-INT-82 包逐字节同（本轮只改原生运行时）；.so 对照验证：旧运行时重打的包 SHA 恰为 `e8ca325b…`（与 D-INT-82 包一致，构建确定性得证），旧 .so 90,840 字节、新 .so 90,888 字节，两者不同——修复确在新 .so 里。**请重测 V8/V9**：先卸载旧包再装新包（不要覆盖安装），启动应用，等 2–3 秒。判据仍以**屏幕出现两行字**为准（`你好 TieDirect` + JS 桥结果），再加 `dumpsys gfxinfo com.example.webviewdemo` 的 `Total frames rendered > 0`；log 里此次**应当新出现**的行：`registered native nativeJs_问候`（桥接注册成功，不再有 `cannot load ...桥接`）、`js interface wrapped 桥接`（不再有 `js interface wrap: no activity`）、`网页加载进度`、`网页加载完毕`、`JS桥调用 问候 世界`、探针行全“好”（`探针 宽非零/高非零/可见/已附加/已显示/窗口可见/有焦点/装饰可见/帧回调触发/主线程回调触发/已强制重绘`）。若仍白屏，回传 V8 log + gfxinfo + 截图。真机第十四轮（2026-12-05 10:01，用户测 D-INT-83 新包 SHA `0993394b…`）：**D-INT-83 已确认修好，但屏幕仍白屏无字**。log（`V8_88_nnws.log`）里全部预期行都出现了——`registered native nativeJs_问候`、`js interface wrapped 桥接`（三处 no activity 警告全消失）、进度 10→70→100、`JS桥调用 问候 世界`、`网页加载完毕`、探针行全“好”（仅 `无焦点`，时序抖动）；截图（页面加载完毕后约 19 秒）内容区仍全白、空白、无字。断点只剩 ViewRootImpl 绘制一步。已立 **D-INT-84** 派修（首要嫌疑是 D-INT-70 的软件渲染层；以 gfxinfo 的 `Total frames rendered` 区分“在画但内容不显”与“根本不产帧”）。用户 2026-12-05 10:10 回传 gfxinfo（`gfxinfo-webview_90_nv3v.txt`）：**Total frames rendered: 21（不是 0）**——ViewRootImpl 在画帧，Activity 载体修好了绘制问题（帧数 21、50th 21ms、Contexts: 1、GPU 内存 108.99 MB、4 个 1216x2688 format 1 buffer、ViewRootImpl 可见 9 个 view；对照 NativeActivity 各轮全是 0 帧、Contexts: 0、GPU 内存 0）。断点不在 ViewRootImpl 绘制——在画，但 WebView 内容不显。已把结果转给 D-INT-84 代理，首要嫌疑仍是 D-INT-70 的软件渲染层。D-INT-84（2026-12-05 修好）：两份提交——`77bdb4b` 去掉软件渲染层 + 加绘制状态探针、`7a2d32c` e2e 加 webview-demo 构建检查（DEX 含 getContentHeight/getLayerType、无 setLayerType，旧包 DEX 含 setLayerType、guard 非空转）。改动只在演示源码：删 `wvView.setLayerType(1, null)`（D-INT-70 软件层自带上从未见效，用户贴过的分析明确警告软件层在很多机型上反而直接黑/空白；Activity 载体应走默认硬件加速路径）；新探针：网页加载完毕里读 `getContentHeight()`（内容高，>0 说明 DOM 已布局出内容）与 `getLayerType()`（0=无层、1=软件、2=硬件），打 `探针 内容高非零/为零`、`探针 层类型非软件/软件`；`WebView 软件渲染已设置`行改名 `WebView 设置完毕`（旧名已是假话）。新包 110,409 字节 SHA `10ffa619…`，三重验证全过（构建自验、verify-apk PASS、apksigner v2+v3 true）；DEX 已核：无 setLayerType、有 getContentHeight/getLayerType、$code$0/onCreate$td 在；.so 已核：有 `WebView 设置完毕`、无 `WebView 软件渲染已设置`。全量套件 **5252/5252**（与 D-INT-83 基线持平，零删减、零失败；run_all.py 在 dex 套件 600 秒处超时 abort，属已知资源问题、非失败，dex 已逐套件直跑 1973/1973，其余 13 套件 + e2e 逐项核过：native 1087、binding 164、cli 104、dex 1973、hir 48、ir 172、lexer 7、manifest 152、packaging 259、parser 9、permission 5、runtime 1074、sema 197、e2e 1；e2e 内新增的 webview-demo 构建检查仍计为 e2e 1 例，故总数持平）。**请重测 V8/V9**：先卸载旧包再装新包（不要覆盖安装），启动应用，等 2–3 秒。判据仍以**屏幕出现两行字**为准（`你好 TieDirect` + JS 桥结果）；log 里此次应当新出现 `WebView 设置完毕`、`探针 内容高非零`、`探针 层类型非软件`（软件层已去掉，应为无层 0），其余行不变（进度、JS桥调用、网页加载完毕、旧探针全“好”）。并请补 gfxinfo：`adb shell dumpsys gfxinfo com.example.webviewdemo` 看 `Total frames rendered`——若屏幕出字，不用再看；若仍白屏，帧数 > 0 = ViewRootImpl 在画、断点在 WebView 内容渲染，帧数 = 0 = ViewRootImpl 仍不产帧、断点在绘制步骤。回传 V8 log + gfxinfo + 截图。决定性证据到了（2026-12-05 10:10，用户回传 `gfxinfo-webview_90_nv3v.txt`，D-INT-83 包）：**Total frames rendered: 21（不是 0）**——ViewRootImpl 在画帧，Activity 载体修好了绘制问题。完整数据：帧数 21，Janky 11（52.38%），50th 21ms / 90th 30ms / 95th 53ms / 99th 77ms（真实帧耗时，不是 4950ms 的无帧哨兵值）；Pipeline=Skia (Vulkan)；**Contexts: 1（stopped = 0）**（D-INT-78 轮是 Contexts: 0）；GPU 内存 108.99 MB；GraphicBufferAllocator 4 个 buffer，1216x2688 format 1（RGBA_8888），`VRI[TieDirectActivity]#0(BLAST Consumer)`；ViewRootImpl visibility=0（可见），9 个 view，16.91 kB render nodes；Glyph Cache 22.69 KB（1 entry）、Glyph Count: 2。对照：NativeActivity 载体各轮 gfxinfo 全是 0 帧、Contexts: 0、GPU 内存 0；这次三项全翻过来了。**结论：断点不在 ViewRootImpl 绘制——在画，但 WebView 内容不显**（第一分支确认）。软件层是唯一剩下的首要嫌疑：WebView 以软件层渲染、内容画进位图再合成，若该层在本机上不合成，ViewRootImpl 照常产帧、WebView 照常白屏——与当前证据（帧数 21 + 内容全无）完全吻合；新包（SHA `10ffa619…`）已去掉软件层，正是这项对照实验。**重测判据更新**：屏幕出现两行字；再加 gfxinfo 帧数仍 > 0 **且**字形缓存数明显增长（内容真的画出来了）。若去掉软件层后仍白屏，下一步查 WebView 自身的绘制/合成状态，不要回头怀疑 ViewRootImpl（帧数已证它在画）。真机第十五轮（2026-12-05 11:01，用户测 D-INT-84 新包 SHA `10ffa619…`，log + gfxinfo，无截图）：**软件层已去掉、帧数 71，但新探针报“内容高为零”**。log（`V8_91_igas.log`，两次启动）确认新包在跑——`WebView 设置完毕`、`探针 层类型非软件`、进度 10→20→100、`JS桥调用 问候 世界`、`网页加载完毕`、旧探针全“好”；**关键新行（两次一致）：`探针 内容高为零`**——`getContentHeight()` 返回 0，页面无布局内容。gfxinfo（`gfxinfo-webview_92_uh8t.txt`）：帧数 **71**（上轮 21），Janky 仅 3（4.23%），50th 5ms；新增 AHardwareBuffer 1216x704（WebView 硬件合成器自己的 buffer，上轮没有）；但 Glyph Cache 仍是 22.69 KB、Glyph Count: 2，未增长。屏幕是否出字未知（用户未传截图）。已立 **D-INT-85** 派修（查清内容高为零是时序假阴性还是 DOM 真空）。用户 2026-12-05 11:03 补截图（状态栏 11:03:29，页面加载完毕后约 3 分钟）：**内容区仍全白、空白、无字**——“内容高为零”是真实的，时序假阴性已死，是 DOM 真空。已把截图结论转给 D-INT-85 代理，按 (b) 查（问候返回值、innerHTML 赋值、静态 <h1> 是否还在）。用户 2026-12-05 11:32 问（贴 main.t 截图）：“创建完毕就是 onCreate，为什么还写一个准备界面？看看结绳怎么处理？这可能就是问题根源。”我已反汇编核实：**不是根源**——D-INT-84 包 .so 里 `准备界面()` 原生函数是 36 字节空壳（只有栈帧，无 JNI 调用、无 onCreate$td 重调），@code 体已整个抬进 DEX `onCreate$td`、只随 wrapper onCreate 跑一次；`创建完毕` 调它是 no-op。结构存在的原因是 @code 既有限制（#this.setContentView 只在生命周期覆写里决议，事件 @code 里报 TD-I-102，见 main.t 文件头）。结绳里创建完毕就是 onCreate、setup 直接写里面；长期干净修法是让 #this 在事件 @code 里也能决议、演示删掉准备界面（编译器改进项，非白屏修复）。已转 D-INT-85 代理写进回报。另：代理工作树已出现 **D-INT-86**（注解段交错排布，≥2 个 @JavascriptInterface 方法时第二集不在连续走段预期位置，dexdump 报 List too large；D-INT-84 包只有 1 个标注方法故不受影响，不是白屏根源，是加报告探针时露出的潜伏 bug，正在修）。D-INT-85 诊断包已出（2026-12-05）：新包 111,509 字节 SHA `6c84baf1…`，三重验证全过（构建自验、verify-apk PASS、apksigner v2+v3 true）。诊断改动（只在演示源码 + e2e 断言）：① 问候方法返回值先存局部变量、打 `JS桥返回 <返回值>` 再返回（与返回语句同一变量，若本行空则返回必空）；② 新增 `@JavascriptInterface` 方法 `报告`（打 `JS桥报告 <内容>`，返回原内容）；③ 页内脚本末尾追加 `bridge.报告(document.body.innerHTML);`（try/catch 之后），log 即页面最终 DOM 内容。**D-INT-86 已修**（与诊断同轮交付，分开提交）：根因是 DEX 发射器按方法交错排布注解段（集、项、集、项），≥2 个标注方法时第二集不在 libdexfile/ART 连续走段的预期位置——新包未修前 dexdump 报 `List too large for annotation_set_item: 1f54+16779521*4 > 2054`（第二集落在项字节上、读出的 size 是垃圾大数 16779521），ART 会拒载；d8 接受它不算数（d8 自带读取器、不走 libdexfile 校验）。修法：布局分三遍（先全部目录、再全部集、最后全部项，各自连续），校验器 check 132 加连续走段断言（按 map 首偏移连续走 0x1003 与 0x2004，走出的偏移集合须与目录引用出的集合逐项相等），回归测试用双标注方法 IR 做 libdexfile 式走段。修后 dexdump 通过（1283 行，0x1003 2 项首偏移 0x1f48、0x2004 2 项首偏移 0x1f58，集连续、项连续），`nativeJs_报告` 与 `nativeJs_问候` trampoline 均在，.so 含 `JS桥返回`/`JS桥报告` 与新脚本（含 `bridge.报告(document.body.innerHTML);`）。**D-INT-86 不是白屏根源**：D-INT-84 包只有 1 个标注方法（问候），其 DEX 过 dexdump、ART 正常加载；它是加报告探针时露出的潜伏 bug，任何用户写第 2 个 JS 桥方法都会撞上，修好是应该的，但与白屏无关。**准备界面() 也不是根源**（用户 11:32 问）：D-INT-84 包 .so 里 `准备界面()` 原生函数是 36 字节空壳（只有栈帧，无 JNI 调用、无 onCreate$td 重调），@code 体已整个抬进 DEX `onCreate$td`、只随 wrapper onCreate 跑一次；`创建完毕` 调它是 no-op。结构存在的原因是 @code 既有限制（#this.setContentView 只在生命周期覆写里决议，事件 @code 里报 TD-I-102）；长期干净修法是让 #this 在事件 @code 里也能决议、演示删掉准备界面（编译器改进项，非白屏修复，本轮不动演示结构）。全量套件 **5289/5289**（基线 5252，+37 全是 D-INT-86 回归测试断言，零删减、零失败；run_all.py 在 dex 套件 600 秒处超时 abort，属已知资源问题，dex 已逐套件直跑 2010/2010，其余 13 套件 + e2e 逐项核过：native 1087、binding 164、cli 104、dex 2010、hir 48、ir 172、lexer 7、manifest 152、packaging 259、parser 9、permission 5、runtime 1074、sema 197、e2e 1；e2e 曾因 dex_strings 把 utf16_size 当字节数误报“DEX 缺标识 nativeJs_报告”，已修该 helper（按 NUL 终结读 MUTF-8）后重跑 PASS）。**请重测 V8/V9**：先卸载旧包再装新包（不要覆盖安装），启动应用，等 2–3 秒。判据仍以**屏幕出现两行字**为准；log 里此次应当新出现 `JS桥返回 你好 世界` 与 `JS桥报告 你好 世界|普通方法不可达`。判读：`JS桥报告` 有字 = DOM 有内容（内容高为零是探针/布局问题，不是 DOM 空）；`JS桥报告` 后为空 = DOM 真空（问候返回空或赋值未生效）；`JS桥报告` 不出现 = 脚本在报告前已中断。回传 V8 log + gfxinfo + 截图。真机第十六轮（2026-12-05 12:31，用户测 D-INT-85 诊断包 SHA `6c84baf1…`，log + gfxinfo + 截图）：**决定性结果——DOM 有内容**。log（`V8_97_ydd8.log`）：`JS桥调用 问候 世界` → `JS桥返回 你好 世界` → **`JS桥报告 你好 世界|普通方法不可达`**；按 D-INT-85 判读，DOM 有内容，“内容高为零是探针/布局问题，不是 DOM 空”——DOM 真空分支已死。但仍 `探针 内容高为零`，截图（12:31:26，加载完毕后约 3 秒）内容区仍全白、无字；gfxinfo 帧数 36、Contexts: 1、Glyph Cache 仍 22.69 KB、Glyph Count: 2 未增长。问题收窄到 WebView 自身的布局/绘制管线（DOM 有字，但不布局/不绘制）。已立 **D-INT-87** 派修（区分渲染器布局从未跑 vs 布局跑了但没画到屏幕：延时再读内容高、JS 侧读 offsetHeight/scrollHeight、静态页对照、查 onDraw）。D-INT-87 诊断包已出（提交 `1540c1b` 探针 + `e3554d2` e2e 检查）：三件探针，只改演示源码，未动编译器逻辑——① 页内脚本追加 `setTimeout(...,1000)` 调 `bridge.报告("度量体高=" + document.body.offsetHeight + " 文档高=" + document.documentElement.scrollHeight + " 窗口高=" + window.innerHeight)`，读 JS 侧布局度量；② 创建完毕里 `postDelayed` 5 秒后重读 `getContentHeight()`（三态字段 `探针延时内容高`：0=未测、1=非零、2=仍为零），再 `loadUrl` 静态对照页 `data:text/html,<h1>静态对照</h1><p>static</p>`；③ 静态页的网页加载完毕把两组读数一起打行。判读：JS 度量 > 0 = 渲染器布局跑了（断点在绘制/合成或 Java 侧内容高更新）；JS 度量全为 0 = 渲染器布局从未跑；延时内容高非零 = 布局只是晚于加载完毕；延时仍为零 = 布局从未跑；静态页出字而 JS 页白 = 布局管线通，问题在 JS 页；静态页也白且内容高为零 = 布局管线本身坏。**两段式测试**：启动后 2-3 秒先看 JS 页（应仍白，截图 1），5 秒后自动切静态对照页，再等 2 秒看静态页出不出字（截图 2）；log 里应新出现 `JS桥报告 度量体高=... 文档高=... 窗口高=...`、`探针 延时内容高非零/为零`（第二次网页加载完毕块里）与第二次 `网页加载完毕 data:text/html,<h1>静态对照</h1>`。新包 112,897 字节 SHA `75cd7039…`，三重验证全过。全量套件 **5289/5289**（与 D-INT-86 基线持平，零删减、零失败；run_all.py 在 dex 套件 600 秒处超时 abort，属已知资源问题，dex 已逐套件直跑 2010/2010，其余 13 套件 + e2e 逐项核过：native 1087、binding 164、cli 104、dex 2010（carrier_templates 553、dex_emit 826、dex_verify 170、ir_to_dalvik 106、multidex 316、resources-dex 39）、hir 48、ir 172、lexer 7、manifest 152、packaging 259、parser 9、permission 5、runtime 1074、sema 197、e2e 1；e2e 曾因 `静态对照`/`度量体高` 只以子串嵌在 DEX 字符串常量里而误报“DEX 缺标识”，已修为子串断言后重跑 PASS，见提交 `ff0fd23`）。**请重测 V8/V9**：先卸载旧包再装新包（不要覆盖安装），启动应用，按两段式看两张截图；回传 V8 log + gfxinfo + 两张截图。真机第十七轮（2026-12-05 13:40，用户测 D-INT-87 诊断包 SHA `75cd7039…`，log + gfxinfo + 两张截图）：**突破——内容一直画出来了，是被标题栏盖住了**。截图 2（13:40:32，静态页）左上角露出半行字 `static`（静态对照页的 `<p>static</p>`，顶部被标题栏 `com.example.webviewdemo.TieDir…` 切掉一半）；截图 1（13:39:12，JS 页）全白，因 JS 页只有一行字、整行在标题栏后面。log：`JS桥报告 度量体高=811 文档高=827 窗口高=827`（渲染器布局跑了，分支 (a) 已死）；静态页加载完毕 `探针 内容高非零`（布局管线通）、`探针 延时内容高为零`（JS 页 5 秒后重读仍 0，次要现象，不当白屏根因追）。gfxinfo 帧数 36、Contexts: 1，字形缓存仍 2 是正常的（WebView 文字在独立渲染进程光栅化）。已立 **D-INT-88** 派修（查清单 theme / 是否覆盖式标题栏 / WebView 屏上位置，二选一：非覆盖式标题栏主题，或无标题栏主题，以两行字完整可见为准）。D-INT-88（2026-12-05 修好）：**根因已定——清单 theme 是以 TYPE_STRING（0x03）写出的字符串，系统用 getResourceId 读 theme 时返回 0、直接忽略，于是回退系统默认主题（带标题栏），标题栏盖在 WebView 内容上面**。证据：aapt2 对照包（同款清单经 aapt2 link）theme = TYPE_REFERENCE（0x01）、data = 0x01030007，我方包 theme = TYPE_STRING；aapt2 dump 我方包显示 `"@android:style/Theme.NoTitleBar.Fullscreen" (Raw:...)`，对照包显示 `@0x01030007`。修法选 **(b) 无标题栏主题，但不是改主题名——主题名本来就是无标题栏的 `Theme.NoTitleBar.Fullscreen`，修的是让它生效的编码（TYPE_STRING → TYPE_REFERENCE）**；(a) 单纯改名同样无效（字符串主题一律不生效，须先修编码）。三份提交：`5ca5276` 编译器修法（axml 加 `Reference` 类型 + 框架样式 id 表——以 API 35 android.jar `javap -constants android.R$style` 为准，aapt2 对照一致；`Theme.NoTitleBar.Fullscreen`=0x01030007；manifest_gen 里 `@android:style/` 开头且查表命中的 theme 发 Reference，否则保持字符串）+ `ec840af` manifest 回归测试（+11 断言：默认 theme 引用 0x01030007、已知框架 theme 引用、未知框架 theme 回字符串、应用 theme 保持字符串、双向查表与 AXML 往返）+ `ecbc9b3` 演示屏上位置探针 + e2e 断言。**全量套件 5300/5300**（基线 5289，+11 全是 manifest 新断言，零删减、零失败；permission 5/5 是设 `$TIECC` 后干净重跑的结果，run_all.py 里它因 `find_tiecc()` 不认 argv[1] 路径报 1 失败，属已知问题、非套件失败）。新包 **113,945 字节 SHA `23093d9a…`**，三重验证全过（构建自验、verify-apk PASS、apksigner v2+v3 true）；构建确定性：从提交代码重打与试打逐字节同 SHA。DEX 已核：有 `getLocationOnScreen` 调用、无 `setLayerType`、dexdump 干净（0x1003/0x2004 无 List too large）；.so 已核：有 `探针 屏上Y零/非零`、`探针 高满屏/不满屏`、`WebView 设置完毕`，无 `WebView 软件渲染已设置`。新探针（D-INT-88）：网页加载完毕里 `getLocationOnScreen` 读 WebView 屏上 Y + WebView 高 vs DecorView 高，打 `探针 屏上Y零/非零` 与 `探针 高满屏/不满屏`。**请重测 V8/V9**：先卸载旧包再装新包（不要覆盖安装），启动应用，等 2–3 秒看 JS 页，再等 5 秒后静态页自动切过来、再等 2 秒看静态页。**判据仍以屏幕为准**：JS 页两行字完整可见（`你好TieDirect` 大标题 + `你好 世界|普通方法不可达`，不再被标题栏切掉）、静态页两行字完整可见（`静态对照` + `static`），且**标题栏应消失**（无标题栏主题生效后 WebView 全屏）；log 里此次应当新出现 `探针 屏上Y零` + `探针 高满屏`（全屏无标题栏的几何证据），其余行不变（`JS桥报告 你好 世界|普通方法不可达`、`探针 内容高非零`（静态页）、进度、网页加载完毕、旧探针全“好”）。若屏幕仍有标题栏而探针为 `屏上Y零 + 高满屏`，标题栏是 ROM/系统绘制，再 pivots；若探针为 `屏上Y非零`，说明主题仍未生效，回传 V8 log + 截图。真机第十八轮（2026-12-05 14:29，用户测 D-INT-88 修复包 SHA `23093d9a…`，log + gfxinfo + 截图）：**回归——页面根本不加载了**。log 两次启动都在 `WebView 设置完毕` 后断了，无任何 progress/加载完毕/JS 桥/探针行（D-INT-87 轮同一位置 30ms 内就有 progress 10）；截图（14:27:56，启动后 34 秒）标题栏还在、内容区全白，连上一轮露出的半行 `static` 也没了；gfxinfo 帧数 34，但 AHardwareBuffer（WebView 合成器 surface）没了。包本身没错（我已核清单 theme 确是 `@0x01030007`）。已立 **D-INT-89** 派修（查 loadUrl 为什么不跑 + 标题栏为什么还在，根因定后修；若标题栏确为 ROM 绘制则改走内容区避开标题栏的备用方案）。对其它 Activity 载体演示的影响：theme 改动只影响清单的 application theme（所有 Activity 载体演示共用同一默认 theme），无标题栏本来就是默认值，本轮只是让它真正生效；其它演示（code-a、tts、overlay、permission、actresult）之前标题栏同样存在，但它们不依赖内容顶到屏顶，故不受影响；NativeActivity 演示不受影响（NativeActivity 不用 theme 标题栏）。附带记入的未修缺口：icon 仍是字符串（APK 无 resources.arsc、无 mipmap 资源 ID，启动器图标缺失，与 V8/V9 无关）；应用样式 `@style/...` 作 theme 时仍以字符串写出（无资源表可解析，须另立资源表设计）。D-INT-89（2026-12-05 诊断包，提交 `4f700f5`）：两件。**（一）修了一个真的编译器 bug——@code 里所有比较都取反**：`emit_compare` / `emit_cmp_compare` 先写 const/4 dest,0、条件成立时跳过 const/4 dest,1，结果 Eq 得 !=、Ne 得 ==（余类同）；D-INT-87 的 `探针 延时内容高为零`与 D-INT-88 的 `探针 屏上Y/高满屏`读数因此全反——**订正：D-INT-87 延时重读到的内容高实际是非零（布局 5 秒内已跑，与 JS 度量 811/827/827 一致）；D-INT-88 的屏上Y/高满屏探针读数不可信，须按修后新包重读**。修法：先写 1、条件成立跳过写 0；回归测试 `test_dint89_compare_polarity`（六种整数比较 + i64 Eq）。**该 bug 不影响 loadUrl**（$code$0 里无比较），故不是 D-INT-88 加载回归的根因。**（二）加载回归仍未定根因，本轮出诊断包定位**：主机已逐项排除——DEX $code$0 与 D-INT-87 包逐字节同、.so 的 CallCode 类名/方法名/描述符与 DEX 一致、d8 过 DEX、清单 theme 确是引用、无 `jni failed` 行（持有类加载成功）；唯一能区分的是 $code$0 到底跑没跑——新包加存活标记：创建完毕 @code 首行置 `#探针代码已跑`、loadUrl 前置 `#探针加载已调`，@code 返回后打 `探针 代码已跑/未跑` 与 `探针 加载已调/未调`。**判读：两者皆 0 = $code$0 从未跑（CallCode 静默失败）；代码已跑=1、加载已调=0 = $code$0 在 loadUrl 前抛异常；两者皆 1 = 走完 loadUrl，失败在 WebView/回调层**。theme 保持 TYPE_REFERENCE 0x01030007，不回退。新包 **114,597 字节 SHA `166874a2…`**，三重验证全过（构建自验、verify-apk PASS、apksigner v2+v3 true）；反汇编已核 $code$0 含两处标记 iput、$3.run 极性已正（ch2==0→延时字段 2）。全量套件 **5321/5321**（基线 5300，+21 全是新比较极性回归断言，零删减）。**请重测 V8/V9**：先卸载旧包再装新包（不要覆盖安装），启动应用，等 2–3 秒看 JS 页，再等 5 秒后静态页自动切过来、再等 2 秒看静态页。**判据仍以屏幕为准**：JS 页两行字完整可见、静态页两行字完整可见、标题栏应消失；log 里此次应当新出现 `探针 代码已跑` + `探针 加载已调`（$code$0 存活证据），再加 `探针 屏上Y零/非零` 与 `探针 高满屏/不满屏`（修后极性已正，读数可信）与 `JS桥报告 你好 世界|普通方法不可达`、进度、网页加载完毕、旧探针全“好”。若屏幕仍有标题栏而探针为 `屏上Y零 + 高满屏`，标题栏是 ROM/系统绘制，再 pivot 到内容区避开标题栏的备用方案；若探针为 `屏上Y非零`，说明主题仍未生效；若 `探针 代码未跑` 或 `探针 加载未调`，按判读回传 V8 log + 截图，根因即定。真机第十九轮（2026-12-05 15:27，用户测 D-INT-89 诊断包 SHA `166874a2…`）：“还是一样”。log（`V8_106_zm5a.log`，单次启动 pid 18364）：`js interface wrapped 桥接` 出现了，但随后 `探针 代码未跑` + `探针 加载未调`（存活探针双 0），之后无任何行（无 progress/加载完毕/JS 桥/探针）；截图（15:27:02）标题栏仍在、内容区全白；gfxinfo 帧数 34、AHardwareBuffer 1216x704 仍缺失。已立 **D-INT-90** 派修。D-INT-90 定性（源码 + 反汇编为准）：**(1) `js interface wrapped` 不证明 $code$0 跑了**——wrap 在原生事件处理器的调用点（$code$0 调用之前），不在 $code$0 里面（hir_builder.cpp:1820-1840 明言 wrap 是 enclosing native method 里的 builtin call；.so 反汇编证实 wrap 的 bl 在 CallCode 之前），故 wrap 跑了与标记为 0 不矛盾，D-INT-89 的“矛盾”前提是错的；**(2) $code$0 确实没跑**——载体字段读路径已核无误（字符串表 id 正确、比较正向、打印未互换），$code$0 首指令即置标记，字段为 0 即未进入；**(3) 持有类加载成功**（无 `jni failed` 行；td_jni_load_app_class 每条失败路都打此行），CallCode 的类名/方法名/描述符与 DEX 逐字一致、缓存槽唯一无重叠、构建确定性（重打逐字节同 SHA），唯一未被 log 排除的失败点是 GetStaticMethodID 返回 NULL 或调用抛异常——但这两处只经 ART ExceptionDescribe 打印（非 TieDirect 标签，过滤 log 里看不见），故此前 log 一片死寂；**(4) 标题栏：theme 未生效，不是 ROM 绘制**——theme 编码与 id 均正确（0x01030007 = Theme.NoTitleBar.Fullscreen，javap 核过），application 上有 theme、activity 继承；但截图里标题栏与状态栏都在，Fullscreen 部分也未生效（若主题生效状态栏应隐藏），故 theme 运行时未生效；未生效的原因未定（可能缺 resources.arsc、或 application 级 theme 未被拾取、或 AXML 细节），须另测。备用方案（内容区避开标题栏高度，让两行字完整可见）只写清取舍、不实施，等用户点头。D-INT-90 诊断包已出：编译器在 CallCode 失败路径上加 TieDirect 标签日志（新运行时函数 `td_log_code_call_fail`，只对 $code 调用点生效，框架绑定调用不受影响）：方法查找失败打 `code call $code$0 failed: method lookup failed`，调用抛异常打 `code call $code$0 failed: call threw`。新包 **114,909 字节 SHA `e953e859…`**，三重验证全过（构建自验、verify-apk PASS、apksigner v2+v3 true）；DEX 与 D-INT-89 包逐字节同（诊断只在原生侧）；.so 已核 4 处 `bl td_log_code_call_fail`（每 $code 调用点 2 处：方法查找 + 调用抛异常）；全量套件 **5324/5324**（基线 5321，+3 全是 D-INT-90 回归断言，零删减）。**请重测 V8/V9**：先卸载旧包再装新包（不要覆盖安装），启动应用，等 2–3 秒看 JS 页，再等 5 秒后静态页自动切过来、再等 2 秒看静态页。**判据仍以屏幕为准**（两行字完整可见、标题栏消失）；log 里此次应当新出现以下三者之一，即定根因：(a) `code call $code$0 failed: method lookup failed` = GetStaticMethodID 找不到方法（方法明明在 DEX 里，指向类加载器/类问题）；(b) `code call $code$0 failed: call threw` = 方法找到了、调用时抛异常（指向 $code$0 本体校验/运行问题）；(c) 两行都不出现但标记仍为 0 = CallCode 根本没走到失败路径（事件处理器在 CallCode 之前就停了）。另仍看 `探针 代码已跑/加载已调`、`探针 屏上Y零/非零`、`探针 高满屏/不满屏`。回传 V8 log + gfxinfo + 截图。真机第二十轮（2026-12-05 16:32，用户测 D-INT-90 诊断包 SHA `e953e859…`）：“还是一样啊”。log（`V8_109_qwqc.log`，pid 25117，16:31:49.980）：**诊断命中分支 (a)**——`W TieDirect: code call $code$0 failed: method lookup failed`：GetStaticMethodID 对 DEX 里明明存在的方法返回 NULL（方法 PUBLIC STATIC、描述符精确、首指令即标记 iput）；标记仍双 0、无加载行、截图标题栏仍在白屏、gfxinfo 帧数 34 且 AHardwareBuffer 仍缺失。已立 **D-INT-91** 派修（查 GetStaticMethodID 为何返回 NULL：类对象是否 $Code 持有类、方法名/描述符逐字比对、classloader 是否一致、类是否链接/校验失败；按独立验证技能用 dexdump 逐字段核）。D-INT-91（2026-12-05 诊断包）：主机侧 codegen 已全部核实正确，无不匹配可报——DEX 方法（dexdump：类 `L示例/网页演示/网页演示$Code;` PUBLIC、方法 `$code$0`、类型 `(L示例/网页演示/网页演示;Ljava/lang/Object;)V`、access 0x0009 PUBLIC STATIC、registers 47、ins 2、首指令即标记 iput field@0002）、.so 字符串（类名/方法名/描述符与 DEX 逐字一致）、发射序列（CallCode：load_app_class → NewGlobalRef → GetStaticMethodID 索引 113 → CallStaticVoidMethodA 索引 143，JNI 偏移已按 NDK jni.h 逐项核对）、类加载成功（无 `jni failed` 行）、寄存器数一致、字节码手查无明显校验错误；失败必在 ART 运行时态（类链接/校验或细微的类加载器状态），主机无法再定。**本轮仍是诊断包，不是根因修复**：新运行时函数 `td_log_code_call_exception`，在 CallCode 的两个失败块（方法查找 + 调用抛异常）里、于异常被清掉之前捕获待决异常，打出其类名 + 消息（TieDirect 标签，格式 `code call $code$0 (L示例/网页演示/网页演示;Ljava/lang/Object;)V exception: <类名>: <消息>`），另打 ART ExceptionDescribe 全文；无待决异常时打 `code call $code$0 ...: no pending exception`。另有一附带发现（未修，另立项）：`td_jni_exception_code` 里 `getName` 的查法是错的——它在异常类自身上查 `getName`（应在 `java/lang/Class` 上查，即 `GetObjectClass(异常类对象)`），又在异常对象自身上调用（应在类对象上调用），故 @异常映射 的类名决议恒失败、恒回通用码 1；D-INT-91 的新 helper 按正确查法写，主机 fake JNI 对任意名字都返回 id、验不出 ART 的严格查找，故本轮只断言接线（2 处调用点）与流程，不以此证明 ART 语义。新包 **116,005 字节 SHA `ae1b9510…`**，三重验证全过（构建自验、verify-apk PASS、apksigner v2+v3 true）；DEX 未动（改动只在原生后端与运行时，DEX 发射器未碰；dexdump 干净，$code$0/$code$1 均在，theme 仍 `@0x01030007`）；.so 已核 `td_log_code_call_exception` 有定义、4 处 `bl` 调用（2 个 $code 调用点 × 2 个失败块）与格式串 `code call %s %s exception: %s: %s`；全量套件 **5327/5327**（基线 5324，+3：2 个新 emitter 断言 + 1 个 fake 桩断言，零删减；run_all.py 一次跑通，dex 未超时）。**请重测 V8/V9**：先卸载旧包再装新包（不要覆盖安装），启动应用，等 2–3 秒看 JS 页，再等 5 秒后静态页自动切过来、再等 2 秒看静态页。**判据仍以屏幕为准**（两行字完整可见、标题栏消失）；log 里此次应当新出现 `code call $code$0 (L示例/网页演示/网页演示;Ljava/lang/Object;)V exception: <类名>: <消息>`，即定 GetStaticMethodID 失败的根因——`java.lang.NoSuchMethodError` + 含 $code$0 的消息 = 方法名/描述符在 ART 侧不匹配（与 DEX 逐字比对后仍须解释）；`java.lang.VerifyError` = $Code 类校验/链接失败致方法不可决议；`java.lang.NoClassDefFoundError` = 持有类链接失败；`no pending exception` = NewGlobalRef 路径（无异常可取，失败在类对象本身）。另仍看 `code call $code$0 failed: method lookup failed`、`探针 代码已跑/加载已调`、`探针 屏上Y零/非零`、`探针 高满屏/不满屏`。回传 V8 log + gfxinfo + 截图。真机第二十一轮（2026-12-05 17:23，用户测 D-INT-91 诊断包 SHA `ae1b9510…`）：**根因已定——DEX 发射器 NewArray 发错类型**。log：`code call $code$0 (L示例/网页演示/网页演示;Ljava/lang/Object;)V exception: java.lang.VerifyError: Verifier rejected class 示例.网页演示.网页演示$Code: void 示例.网页演示.网页演示$Code.$code$1(示例.网页演示.网页演示): [0xFFFFFFFF] can't new-array class 'I' (not an array)`。演示源码 `int[] loc = new int[2]`（D-INT-88 getLocationOnScreen 探针），DEX 却发 `new-array v1, v0, I`（元素类型，应发数组类型 `[I`）；ART 拒掉整个 $Code 类，GetStaticMethodID 查 $code$0 须先校验该类、失败返回 NULL，$code$0 从未跑，loadUrl 从未调，页面从未加载。D-INT-87 的 $code$1 无数组分配故无 VerifyError、能加载；D-INT-88 加探针即引入该 bug。D-INT-92（2026-12-05 修好，提交 `a5a5752`）：两件——① 发射器 NewArray 改发结果类型本身的描述符（`[I`/`[J`/`[F`/`[Ljava/lang/Object;`/`[[I` 等，元素类型一律不再发）；② 校验器补校验项 140（new-array 配非数组类型拒收，TD-D-115；旧包 DEX f4bfb034 被 140 拒收，新包通过）。回归测试覆盖 6 种元素类型 + 校验器正负向。**全量套件 5359/5359**（基线 5327，+32 全是 D-INT-92 回归断言，零删减；run_all.py 一次跑通）。新包 **116,005 字节 SHA `da9f338e…`**，三重验证全过（构建自验、verify-apk PASS、apksigner v2+v3 true）；dexdump 已核新 DEX：`0141: new-array v1, v0, [I`。**请重测 V8/V9**：先卸载旧包再装新包（不要覆盖安装），启动应用，等 2–3 秒看 JS 页，再等 5 秒后静态页自动切过来、再等 2 秒看静态页。**判据仍以屏幕为准**：JS 页两行字完整可见、静态页两行字完整可见；log 里此次应当恢复 `网页加载进度`、`网页加载完毕`、`JS桥调用 问候 世界`、`JS桥报告 你好 世界|普通方法不可达`，不再有 `code call $code$0 failed` 与 VerifyError。**标题栏是另一问题，未修**：theme 未生效的原因未定（可能缺 resources.arsc 或 application 级 theme 未被拾取），若本次标题栏仍在、两行字仍被切，请按原判读回传 V8 log + 截图，不要把标题栏问题算进本次加载修复的成败。2026-12-05 18:31 真机复验 D-INT-92 包（SHA da9f338e）：**加载已修好**——`探针 代码已跑` + `探针 加载已调`、进度 10→100、`JS桥调用 问候 世界`、`JS桥返回 你好 世界`、`JS桥报告 你好 世界|普通方法不可达`、`网页加载完毕`、度量 811/827/827、静态页内容高非零/延时非零，无 `code call $code$0 failed`、无 VerifyError；截图 `static` 字已画出；gfxinfo 帧数 36、AHardwareBuffer 1216x704 已回来。**只剩标题栏**：标题栏仍在、`static` 上半被切；探针 JS 页与静态页均为 `屏上Y零` + `高满屏`；状态栏仍可见。**D-INT-93 调查结论（2026-12-05 18:3x，见报告）：theme 已生效，不是 theme 未生效**——探针 Y=0 + 高满屏证明 DecorView 里无标题栏（若 theme 未生效、默认主题带标题栏，WebView 应在标题栏之下、Y>0 且高度不满）；清单 theme 为 TYPE_REFERENCE 0x01030007（application 级，activity 继承，无 activity 级覆盖）；代码未改窗口 flags/系统 UI/标题。状态栏可见是 Android 15+ 强制全面屏（targetSdk 35，内容画在状态栏之后、状态栏透明覆盖，FLAG_FULLSCREEN 对 targetSdk 35 已不隐藏状态栏，官方文档行为变更）；标题栏是系统画的窗口装饰（caption bar，自由窗口/桌面模式的窗口标题栏，画在内容之上），不在本应用 DecorView 里——标题栏显示的是组件类名（`com.example.webviewdemo.TieDir…`）而非 label（`网页演示`），也佐证它不是主题标题栏。resources.arsc 不需要（框架主题由系统框架资源解析，探针已证生效）。**备用方案（内容区避开标题栏高度）未实施，等用户点头**；D-INT-88 的 pivot（Y零+满屏+标题栏在 = ROM 绘制）成立，D-INT-90 的“theme 未生效”定性已推翻。E 诊断（2026-12-05 18:42，用户回传 dumpsys-window_117_9cn9.txt）：窗口模式是 `mWindowingMode=fullscreen`，不是自由窗口/桌面模式——D（`resizeableActivity=false` 退出自由窗口）已死（本就全屏，无自由窗口可退）；全文件无 freeform/desktop/DecorCaption 字样；可见窗口仅 4 个（两手势桩 + StatusBar + 本应用窗口），无标题栏独立窗口；本窗口 `mSystemDecorRect=[0,0][0,0]`、帧满屏、`EDGE_TO_EDGE_ENFORCED` 已置位、`mZteImeFits=false`（ZTE ROM）。标题栏不是独立窗口、也不在 DecorView 里，是系统/ROM 画在全屏窗口之上的覆盖装饰，应用侧去不掉。**只剩 A（内容按 WindowInsets 留顶部内边距）能过 V8/V9**，用户 2026-12-05 18:44 已批 A。D-INT-94（2026-12-05 实施，提交 `60b3ba6`）：演示 `创建完毕` 的 $code$0 里给 WebView 挂 `OnApplyWindowInsetsListener`——`onApplyWindowInsets` 内读 `insets.getInsets(WindowInsets.Type.statusBars() | WindowInsets.Type.captionBar())` 取 `.top`，`v.setTranslationY((float) top)`，`return insets`；随后 `wvView.setOnApplyWindowInsetsListener(insetsListener)` + `wvView.requestApplyInsets()`。**运行时读 insets，不写死像素高度**；监听器每次 insets 变化都重算为当前 top（绝对值、幂等），标题栏消失即回 0、不留空隙。选 `setTranslationY` 而不用 `setPadding`：padding 只缩内容区、不移动 View，`getLocationOnScreen` 仍读 Y=0，探针翻不过来；`setTranslationY` 移动整个 View，`getLocationOnScreen` 含 translation，Y 变非零。本轮顺带补了四个编译器缺口（演示要用的 @code 子集原本没有）：① 整数上的位运算 `|`/`&`/`^`（新 IR op `BitAnd`/`BitOr`，两后端已支持 `or-int`/`or-long`/`and-int`/`and-long` 与 AND/ORR）；② 点号拼写的嵌套类静态调用（`android.view.WindowInsets.Type.statusBars()`，类名链逐段试 `$`）；③ 静态调用不再求值接收者（点号链曾被当局部变量报 TD-I-102）；④ 绑定类公开字段读走 IR 校验的绑定表回退（`Insets.top`，否则报 TD-I-101）；另 L10a 旧口径已修订——点号拼写的嵌套类名现可解析、与 `$` 形等价（旧测试“点号形报 TD-F-301”已改为正向断言）。**全量套件 5368/5368**（基线 5359，+9 全是 IR 新断言，零删减、零失败；dex 2063、runtime 1074、native 1093、sema 197、ir 181、其余不变、e2e 1）。新包 **116,829 字节 SHA `292bbb28…`**，三重验证全过（构建自验、verify-apk PASS、apksigner v2+v3 true）；DEX 已核 `onApplyWindowInsets`/`getInsets`/`setTranslationY`/`requestApplyInsets`/`setOnApplyWindowInsetsListener`/`statusBars`/`captionBar` 全在、`or-int` 全 DEX 仅 1 处（即本轮的 `|`）。**请重测 V8/V9**：先卸载旧包再装新包（不要覆盖安装），启动应用，等 2–3 秒看 JS 页，再等 5 秒后静态页自动切过来、再等 2 秒看静态页。**判据仍以屏幕为准**：JS 页两行字完整可见（`你好TieDirect` 大标题 + `你好 世界|普通方法不可达`，不再被标题栏切掉）、静态页两行字完整可见（`静态对照` + `static`），且**标题栏不再盖字**；log 里此次应当新出现 `探针 屏上Y非零`（WebView 已按 insets 下移），其余行不变（`JS桥报告 你好 世界|普通方法不可达`、进度、网页加载完毕、旧探针全“好”）。若两行字仍被切、探针仍为 `屏上Y零`，说明 insets 监听器未生效，回传 V8 log + gfxinfo + 截图。另有一包待单独测（用户 2026-12-05 18:49 定）：**NativeActivity 版 webview-demo（`--carrier native`，115,565 字节 SHA `b71895a5…`，三重验证全过）**——NativeActivity 下 View 渲染从未修过（是绕过去的，换 Activity 载体），最后一次测（D-INT-79，12 月 4 日）ViewRootImpl 仍 0 帧；请装此包看 View 能不能渲染：判据是 `dumpsys gfxinfo com.example.webviewdemo` 的 `Total frames rendered > 0` + 截图出字（与 V8/V9 的 Activity 载体包分开测，不要混淆 SHA；此包同样含 insets 监听器代码，但 NativeActivity 下 ViewRootImpl 若仍 0 帧，监听器也无从谈起）。2026-12-05 20:28 真机复验 D-INT-94 包（SHA 292bbb28，安卓窗口）：**V8/V9 已过**——JS 页 `你好 世界|普通方法不可达` 完整可见、静态页 `静态对照` + `static` 完整可见，标题栏仍在但不再盖字；log 里 JS 页与静态页均为 `探针 屏上Y非零`（WebView 已按 insets 下移），其余行不变，无 `code call $code$0 failed`、无 VerifyError；gfxinfo 帧数 37、AHardwareBuffer 1216x704 在。2026-12-05 20:31 真机复验安卓原生窗口包（SHA b71895a5）：**仍不能渲染**——页面已加载、JS 桥已调通、探针全“好”（含 `屏上Y非零`），但 ViewRootImpl 仍 0 帧（50th 4950ms、Contexts: 0、GPU 内存 0、AHardwareBuffer 缺失）、截图全黑；D-INT-79 以来的原生窗口 View 不渲染问题未变。

### V12 — multidex（`multidex-demo.apk`）【已过】

测什么：方法引用超 65,536 的包分两个 dex 后还能装、能启动、不缺类。

1. `adb install -r stage3/multidex-demo.apk`（34 MB，安装会比别的包慢一点），启动应用（multidexapp）。
2. 抓 log：`adb logcat -d -s TieDirect > V12.log`。
3. log 里确认无 `NoClassDefFoundError` / `ClassNotFoundException`，应用正常在前台、无崩溃。

过：装得上、启动成功、无缺类报错、无崩溃。
（主机已验：`multidex: 2 dex files`，dex[1] 65,460 个方法、dex[2] 4,552 个方法，各自 < 65,536；verify-apk 与 apksigner 都过了。）
当前状态：已过（2026-12-04 08:24 真机 log：34 MB 包装上、启动、.so 加载、JNI 槽 0–9 全 ok、`你好 TieDirect`、无缺类报错、无崩溃）。

### V13 — 资源（`res-e2e.apk`）【已过，不用重测】

测什么：`R.string` 取值对不对。

1. `adb install -r stage3/res-e2e.apk`，启动应用。
2. 抓 log：`adb logcat -d -s TieDirect > V13.log`。
3. log 里找 `你好 TieDirect`。

过：有 `你好 TieDirect`、无崩溃。
（另：V8 的 `资源 app_name 已决议` 已在 webview log 里出现过；旧 `2130771968` 行是钉死编号的写法，图标修法后已改成只验非零。）

### V14 — 静态 receiver（`recvapp.apk`）【已过】

测什么：静态 receiver（清单声明）与动态注册的同一广播动作，应用运行中各收到一次。

1. `adb install -r stage3/recvapp.apk`，启动应用（recvapp）。
2. 应用运行中发广播：`adb shell am broadcast -a com.example.recvapp.PING -p com.example.recvapp`（-p 限定包，静态+动态两路都收到；不用 -p 时 Android 8+ 不给清单 receiver 送隐式广播，只有动态路收到）。
3. 抓 log：`adb logcat -d -s TieDirect > V14.log`。
4. log 里数 `广播 com.example.recvapp.PING` 的行数。

过：**两行**（静态路 + 动态路，Android 语义不去重）、无崩溃。
冷启动前半（先杀进程再发广播）是已知缺口，本轮不测、不用判——等冷启动设计立项后复验。
当前状态：已过——2026-12-04 08:40 用户用 `-p` 命令重测，log 有两行 `广播 ...PING`（同时间戳），静态+动态两路都通了。冷启动前半仍为已知缺口，不测。

### V15 — 启动活动并等待返回（`actresult-demo.apk`）【已过】

测什么：调系统选择器（PICK），选一项返回或按返回键取消，应用收到返回数据。

1. `adb install -r stage3/actresult-demo.apk`，启动应用（actresultapp）。
2. 系统选择器出现 → 选一项返回（或按返回键取消）。
3. 抓 log：`adb logcat -d -s TieDirect > V15.log`。
4. log 里找 `返回数据`。

过：有 `返回数据`、无崩溃。

当前状态：已过——2026-12-04 12:03 真机 log：选择器已调（`start activity for result code=7 sent`）、返回到达（`activity result code=7 result=0`，result=0 是用户按返回键取消）、`返回数据` 已打。12:07 更新 log（V15_58）：选一项返回的路径也通了——`activity result code=7 result=-1 data=file:///data/user/0/iiec.pyramide.python/app_HOME/.shrc`，`返回数据` 已打。取消与选择两条路全过。D-INT-66 真机确认修好。

### V16 — 按键/触摸分发（`keytouch-demo.apk`）【已过】

测什么：音量键与点屏分发到事件，BACK 键退出。

1. `adb install -r stage3/keytouch-demo.apk`，启动应用（按键触摸）。
2. 按音量+、音量− 各一次；点屏幕一次；按 BACK 退出。
3. 抓 log：`adb logcat -d -s TieDirect > V16.log`。
4. log 里找 `按键按下` 与 `触摸按下`。

过：音量键每次一行 `按键按下`、每次点按一行 `触摸按下`、BACK 退出，无崩溃。

当前状态：未过——2026-12-04 12:03 真机 log：探针结果已定性，`input pump: motion event action=...` 行完全没有、也没有 `consumed by preDispatch` 行，而按键 `按键按下` 正常分发 3 次。结论：motion 根本没到泵，不是泵的 MOTION 分支问题，也不是 preDispatch 吃掉，丢在窗口/输入通道层。D-INT-69（`90d475f`）：AOSP 源码核查——`Layer::fillInputInfo` 明确允许 layer 在首个 buffer 提交前接收输入（`canReceiveInput()` 而非 `isVisible()`）、`ViewRootImpl` 管线无条件把 motion 发进原生队列、模态窗口的可触摸区是整个显示区；故应用内管线无误，断点在设备分发器/ROM 层。修复：运行时接管原生窗口（onNativeWindowCreated/Destroyed/RedrawNeeded）并绘制首帧不透明黑（去掉最后一个异常的应用内状态：窗口此前从未被接管、从未绘制、恒处 DRAW_PENDING，启动窗口永不消失；同时该首帧也是 V8 黑屏的同一嫌疑点）。另备有标准 NDK 对照样例 `~/workspace/dint69/stock-sample/stocktouch-demo.apk`（33,214 字节，SHA `cb7e65b4…`，纯 native_app_glue，无 TieDirect 代码，同清单形态）：若此包点屏有 `stock: motion` 行而 keytouch 仍无，则断点在 TieDirect 侧；若此包也无 motion 行，则断点确认为设备/ROM 侧。2026-12-04 14:10：用户称“应该是可以了”，且传回的 keytouch-demo APK 经 SHA 核对与新包（ff7d79c6…）逐字节同，确是新包；但无 V16 log，无法确认 `触摸按下`，已请用户补发 log 再判。2026-12-04 14:12 用户补发 V16-1 log：**已过**——`input pump: motion event action=0` 到泵，`触摸按下` 共 9 次（每次点按一行），音量键 `按键按下` 4 次，BACK 退出。D-INT-69 真机确认修好（运行时接管原生窗口并绘首帧后 motion 到泵）。

### V17 — @code A（`code-a-demo.apk`）【已过】

测什么：含 try-catch、匿名类、生命周期覆写的 @code 程序在真机上跑通。

1. `adb install -r stage3/code-a-demo.apk`，启动应用（代码演示）。
2. 抓 log：`adb logcat -d -s TieDirect > V17.log`。
3. log 里找 `计数 11`。

过：有 `计数 11`、无崩溃。

当前状态：未过——2026-12-04 12:03 真机 log：仍只有 `计数不对`，没有 `计数 11`，无 VerifyError、无崩溃。D-INT-65 + D-INT-66 的主机反汇编曾称计数链 0→-1→0→10→11，但真机不同意，以真机为准。D-INT-71 已加探针（新包 SHA `d043b06a…`，92,993 字节）：演示源码在 try-catch-finally 之后打 `探针1 计数X`（应为 0）、在 Runnable run 之后打 `探针2 计数X`（应为 10）、最终检查扩展为 `计数不对 实际X`。请回传完整 log（含两行探针），按探针值定位偏离的一步：探针1≠0 → 块1（try-catch-finally）有问题；探针1=0、探针2≠10 → 块2（Runnable 捕获/run）有问题；探针2=10 但最终≠11 → 结绳 +1 或最终检查有问题。主机侧已核：DEX 的 $code$0/$code$1 逻辑正确、原生调 $code 的 JNI 调用正确无异常、原生字段读写（载体）正确、实例一致——主机反汇编不能当修好的证据，以探针真机值为准。2026-12-04 14:10 真机 log（V17-1）：探针定性——`探针1 计数0`（块1 正确，应为 0）、`探针2 计数0`（块2 错误，应为 10）、`计数不对 实际1`（最终 +1 正常，0+1=1）。结论：Runnable 的 +10 没落到计数字段上，D-INT-65 的按引用捕获修在真机上没生效。D-INT-74：根因是匿名类 `__capref_0` 捕获字段的类型写成了 DEX 里无 class_def 的 Tiecode 源码活动类（`L示例/代码演示/代码演示;`），ART 校验 run() 时无法对未解析类型证 assignability，`iget TieDirectActivity.计数` 的对象类型未解析，类/方法被拒、+10 落不到字段。修为捕获字段类型、构造器形参、`<init>` 体 fixup 与方法体内字段引用里的活动链类一律改写为载体二进制名（`Lcom/example/codeademo/TieDirectActivity;`）；$code 方法签名不改写（native JNI 描述符须与之匹配，字符串表由 IR builder 填充、不知载体；$code 传 Tiecode 类型值给载体类型构造器形参时 ART 对未解析类型无法证伪即放行、运行期实查）。主机 dexdump 已核：字段定义/引用/`<init>` 描述符均为载体，run() 读载体字段，$code$1 签名仍 Tiecode。新包 93,005 字节 SHA `81364770…`，待真机复验，预期 `探针2 计数10` + `计数 11`。2026-12-04 15:04 真机 log（V17_69）：**已过**——`探针1 计数0`、`探针2 计数10`、`计数 11` 全对。D-INT-74 真机确认修好。

### V18 — v2/v3 验签（`tampered-v2.apk`）【此机不可测，关闭】

测什么：篡改过的包（改一字节后没重签）装不上。

1. 先卸载手机上现有的 webview-demo：`adb uninstall com.example.webviewdemo`。
2. 用 adb 装（**不要用文件管理器点“直接安装”——那是旁路，会绕过系统验签**）：`adb install -r stage3/tampered-v2.apk`。
3. 看安装结果。

过：**安装失败**（安装器验 v2/v3 不通过，拒绝安装）。

注意：旧篡改包（SHA `b228c3b8…`）作废——它只改了 v2 签名块本身，内容一个字节没动，v3 完好，Android 16 用 v3 校验就通过了，所以装上了；那次安装成功不算过。新包改的是 classes.dex 里的一个字节，v2 与 v3 同时失效（apksigner 已验：v3 摘要不匹配；verify-apk 已验：v2/v3 签名 FAIL）。即使绕过安装器装上，启动也会崩（ART 发现 dex 校验和不对，拒载整个 dex，篡改代码一行跑不起来）——那是第二道防线，不是 V18 的判定标准。2026-12-04 01:57 用户用 `adb install` 装 SHA 已确认的新包也成功了——文件管理器旁路、系统安装器、adb 三路全放行，手机验签确定被禁用（疑 Core Patch 模块），“安装被拒”项此机不可测。用户 01:58 确认手机上有核心破解类模块，同意此项不用测了。当前篡改包为 D-INT-62 重打版，SHA `541861d5…`（91,309 字节），配方与验法不变。主机侧证据已齐：apksigner 验不过、verify-apk 报 v2/v3 签名 FAIL、文件管理器红字“校验不通过”、ART 拒载 dex（启动即崩，篡改代码一行跑不起来）。这个包和 webview-demo 同包名；测完 V18 如需再测 V8/V9，须重装 webview-demo。

### V19 — 回归（`permission-demo.apk`）【已过】

测什么：第 2 段的 V1–V7 在最终包上还过不过，重点是权限路径与接收器路径。

1. `adb install -r stage3/permission-demo.apk`，启动应用（权限演示）。
2. **V3（权限弹窗）**：启动后弹出 CAMERA 权限申请 → 点“允许” → log 应有 `权限结果 android.permission.CAMERA 真 假`。
3. **V4（拒绝路径）**：清应用数据（`adb shell pm clear com.example.permissiondemo`），再启动 → 点“拒绝” → log 应有 `权限结果 android.permission.CAMERA 假 假`；再拒绝一次，勾“不再询问”（如系统提供）→ log 应有 `权限结果 android.permission.CAMERA 假 真`。
4. **V6（返回键退出）**：在应用内按 BACK → 应用退出。
5. **V7（广播）**：应用运行中执行 `adb shell am broadcast -a com.example.permissiondemo.PING` → log 应有 `广播 com.example.permissiondemo.PING`；再按 BACK 退出，log 里无接收器泄漏告警。
6. 抓 log：`adb logcat -d -s TieDirect > V19.log`。

过：V3/V4/V6/V7 四项全有（V1/V2/V5 随上述步骤附带过：能装、能启动、弹窗出现即过）。

当前状态：已过——2026-12-04 12:03 真机 log（V19-2）：V3/V4 全过（权限 `真 假`、`假 假`、`假 真`）；二次进入后新实例重注册 receiver、重跑创建完毕（权限重请求）、BACK 干净退出 5 次、无 `unregisterReceiver failed` 异常、全程无 ANR。D-INT-64 真机确认修好。（广播 V7 上轮 V19-1 已过：`广播 ...PING`。）

## 正在构造

（无——V12/V14/V15/V16 的构造包均已就绪，见上。）

## 回传给我什么

每项：log 文件（`Vxx.log`）+ 屏幕截图（有画面变化的项）；一句话：过了 / 没过（没过贴关键 log 行）。

## 自写链接器真机验证 V-L-4/V-L-5（L-8，2026-12-10）

### 包（以此为准）

13 个自写链包在 `~/workspace/vl3-dual/postfix-rebased/apks/`（尖 **`ac9c55e`**，RELATIVE 加数重复修法后重打，2026-12-10；**bridge2 这次是当前版**，不再是骨架版）。verify-apk 13/13 PASS；apksigner 13/13 均为 v1 false、v2 true、v3 true。上一轮包（尖 `294b238`，bridge2 为骨架版）仍在同一目录，未覆盖，SHA 见 `SHA256SUMS.txt`。

**本次重打原因（RELATIVE 修法）**：上一轮 d3edac3 包的 webview 在真机启动 1 秒崩（SIGSEGV，`td_jni_init_cache`，故障地址含 ASCII "10"）；NDK 链同源码包正常，已定性为自写链回归。根因：`self_linker.cpp` 解析时已把加数折进 `target_offset`，`so_writer.cpp:1248` 发 RELATIVE 时又加了一次 `p.addend`，所有由输入 ABS64（加数非零）派生的 RELATIVE 都偏高，`.data.rel.ro` 130 个串指针错位。本轮只改这一行。**判据**：webview 包 TLS 崩溃应消失（能进 JS 桥页面）；log 与 JS 桥字符串应恢复正常（`你好 世界`、`静态对照` 等字面量不再错位）。

| 包 | 字节数 | SHA-256 | Android 包名 |
|---|---|---|---|
| `webview-self-d3edac3.apk` | 186289 | `3799c13c8c6393f17e0ac9a599f4991e7b42f1f349594080b004bb3b9a9c72e5` | `com.example.webviewdemo` |
| `bridge-self-d3edac3.apk` | 209969 | `2fd39fc0d1cb65dc9b2062e80e087b53581e7c4f977a7fd964c95d20d324c6e1` | `com.example.bridgedemo` |
| `bridge2-self-d3edac3.apk` | 225795 | `4821d9afa784b996d1b99d5d5ccb4fa19bea186f6e31dcffbb769d586fb94461` | `com.example.bridge2demo` |
| `taskgroup-self-d3edac3.apk` | 198893 | `fb606bec57d3a599a05241a0f7e094bd6865ac867625a8e2c77515d3d8a2d7a9` | `com.example.taskgroupdemo` |
| `coro-self-d3edac3.apk` | 184912 | `036e0bbebbef12d10ea21a86067d5a3142986762a45695ecafc31e93510ee636` | `com.example.corodemo` |
| `d75-self-d3edac3.apk` | 185382 | `68eef2fcd07d7dbc4b8360f3d8fab066f2b4f3df175b416acb8716350ae95e96` | `com.example.d75demo` |
| `notify-self-d3edac3.apk` | 180306 | `d17b2790f04e1adac0230d996b70d6c5fb4a57e12c9469e00811bfeb87172a96` | `com.example.notifydemo` |
| `ttsstop-self-d3edac3.apk` | 186863 | `5b69eb984df997673d4cd644dd9b66fe25bdff6703427165f0b6dfab6c9797e0` | `com.example.ttsstopdemo` |
| `code-a-self-d3edac3.apk` | 170372 | `10d398b3204d7200a5aecb5d261aa09cf6f538b015259a063a23c1ca7653567b` | `com.example.codeademo` |
| `greeting-self-d3edac3.apk` | 155465 | `6489675d3e74bbb01a02b93c7b0f713e8562682a3bd84507e3b70fa16555932a` | `com.example.greeting` |
| `overlay-self-d3edac3.apk` | 168407 | `f2a28015e7241acb60af2571e9ca5db3e8a50ffba79ac28975753a5095a8da25` | `com.example.overlaydemo` |
| `permission-self-d3edac3.apk` | 167977 | `ca1aca20bc878e9d41abb79852da6f9f7bbcc4973d544e0cb671473539b27a6d` | `com.example.permissiondemo` |
| `tts-self-d3edac3.apk` | 170870 | `1ca663daef3226664b51be75a1fff5564ec524e7dabd321a0ccd5746fb7ea0e0` | `com.example.ttsdemo` |

### 通用做法（V-L-4 每次测试都一样）

1. 先卸载手机上现有的同包名演示：`adb uninstall <包名>`（上表），再用 adb 装：`adb install -r <apk>`（不要用文件管理器点“直接安装”——那是旁路，会绕过系统验签）。
2. 启动应用，按各演示的步骤页走完既定步骤；抓应用私有 `test-log.txt` 与 `adb logcat -d -s TieDirect`；有画面变化的项截图。
3. **过：各演示既定验证项的行为与 NDK 链包一致**（同一屏幕、同一 log 行）。任何差异（崩溃、步骤卡住、log 缺行/多行、屏幕不对）都算没过，贴关键 log 行与截图。
4. **链接器专盯项（13 个包全适用）**：能装、能启动、无崩溃（B-1 回归主 gate——修法前旧 `.so` 在 qemu 下 dlopen 即 SIGSEGV）；log 里无 `dlopen failed` / SIGSEGV / `cannot locate symbol`；步骤正常步进、`test-log.txt` 有记录。
5. **T1 专盯（init/fini 缺省）**：自写链包 `.init_array`/`.fini_array` 各 0 条目（NDK 链 2 条目）——应用仍须正常加载运行（LSE 检测走 LL/SC 回退，无可观测差异为过；若加载慢、启动崩或功能异常即没过，贴 log）。
6. 注意：bridge2 包这次是**当前版**（594 行，含 B2-E4/E5/E6 的 10 个函数；d4 重编 `td_runtime.o` 后自写链可编），按桥第二批真机验证 V-E8–V-E14（本文件 §“第 4 阶段桥第二批真机验证 V-E8–V-E14”）验收，不再按骨架版。启动器图标/标题问题是另一条线（fix-launcher-icon），不在 V-L-4 判据内。

### V-L-4 — 逐演示【待测】

| 演示 | 跑的既定验证项（详见本文件对应节） | 关键判据（与 NDK 链包一致为过） |
|---|---|---|
| webview | V8/V9（WebView + JS 桥）+ V-D118-3（缎带点按与滑动回归） | 屏幕出现两行字（JS 页 `你好 世界\|普通方法不可达` + 静态页 `静态对照` + `static`）；JS 桥已调通；缎带点按出面板 |
| bridge | V-E1（等下一次按键）、V-E2（等下一次触摸按下）、V-E4（等网页加载完毕 + 失败配对）、V-E5（取消）+ V-D118-1（缎带点按出面板） | 四项行为与 NDK 链包一致；缎带点按出面板 |
| bridge2（当前版） | V-E8（等获得返回数据，两腿）、V-E9（等悬浮窗触摸）、V-E10（等语音合成就绪）、V-E11（等网页加载进度，三腿）、V-E12（超时，两腿）、V-E13（粘性）、V-E14（超时等待的取消） | 七项行为与 NDK 链包一致；V-E8 失败腿判据见 §V-E8（注意 D-INT-120：失败腿目前以结果码 0 完成、未以通用码 1 失败，属已知未修偏差，测时照实记录） |
| taskgroup | V-G1（全部完成）、V-G2（首个失败）、V-G3（取消全部）、V-G4（组离开作用域任务继续运行）+ V-D118-2（缎带点按出面板） | 四项行为与 NDK 链包一致；缎带点按出面板 |
| coro | 点按屏幕 6 次一轮：1 权限 V-C1、2 朗读 V-C6、3 循环 V-C2、4 长任务 V-C3、5 失败 V-C4、6 UI 恢复 V-C5 + V-D119B-1（缎带点按出面板） | 6 步全与 NDK 链包一致；缎带点按出面板 |
| d75 | 点按屏幕 2 次一轮：1 池恢复 V-D75-2、2 TTS 到达 V-D75-3 + V-D119B-2（缎带点按出面板） | 两项与 NDK 链包一致；缎带点按出面板 |
| notify | V-N1（通知任务形态全流程）、V-N2（未授权时发送任务以 -1 失败）、V-N3（同 id 覆盖）+ V-D119B-3（缎带点按出面板） | 三项与 NDK 链包一致；缎带点按出面板 |
| ttsstop | V-T1（停止事件块）、V-T2（桥 `下一次语音朗读停止`）、V-T3（取消不产生停止事件）+ V-D119B-4（缎带点按出面板） | 三项与 NDK 链包一致；缎带点按出面板 |
| code-a | V17（@code A）+ V-D119B-5（缎带点按出面板） | @code A 行为与 NDK 链包一致；缎带点按出面板 |
| greeting | 启动 + 步骤页步进 + V-D119B-6（缎带点按出面板） | 能装、能启动、无崩溃（B-1 主 gate）；步骤步进、log 行正常；缎带点按出面板 |
| overlay | V-DBG-1（缎带在原生载体可见）、V-DBG-3（点缎带展开/收起 + 穿透）、V-DBG-4（FPS 更新）、V-DBG-5（面板值正确）+ V-D119B-7（缎带点按出面板） | 缎带可见、可展开收起、FPS 跳动、面板值对 |
| permission | V19（V3 权限弹窗允许/拒绝、V4 拒绝路径、V6 返回键退出、V7 广播）+ V-D119B-8（缎带点按出面板） | 四项与 NDK 链包一致；缎带点按出面板 |
| tts | V-C6（TTS 朗读完成任务形态）+ V-D119B-9（缎带点按出面板） | 朗读完成到达；缎带点按出面板 |

### V-L-5 — 回归抽查（主机侧）

- `tiecc verify-apk`：13 个自写链包 13/13 PASS（已做；V-L-3 双链 postfix2 26/26 PASS，见 `~/workspace/vl3-dual/VL3-COMPARISON-POSTFIX.md` 附录 C）。
- `apksigner verify`：13/13 均为 v1 false、v2 true、v3 true（已做，与 NDK 链包一致）。
- 全量套件（`tests/run_all.py`）：**待 01:00 门禁跑**（L-8 白天不跑全量；跑后在此补结果）。
- packaging 套件：682/682（RELATIVE 修法后树上重跑，日志 `~/workspace/linker-rerun-relafix.log`）。

### V-L-4/V-L-5 回传给我什么

每演示：`test-log.txt` + `adb logcat -d -s TieDirect` + 屏幕截图（有画面变化的项）；一句话：过了 / 没过（没过贴关键 log 行与截图，并注明是哪个演示、哪一步、与 NDK 链包差在哪）。

## 独立校验器验证 V-V（主机侧，V-7；设计稿 stage4/STAGE4-VERIFIER-DESIGN.md §9）

校验器是主机门禁，不是真机门禁的替代品：它只证明“字节符合规范与外部工具的理解”，不证明“设备接受”。RELATIVE 修法后仍须真机 V-L-4（test-log_230），AXML 修法后仍须真机安装器截图。反过来真机通过也不免校验器。校验器不修产物、不接 tiecc 构建；`tiecc verify-apk` 的结论不作为校验器套件的输入（两者结论不一致时以校验器 + 外部工具为准，见设计稿 §8）。

### 用法

```sh
# 全量验一个 APK（默认全部检查组 E/A/D/R/Z）
python3 tools/verifier/td_verify.py <apk> [--checks E,A,D,R,Z] [--json out.json]
# 只验单个文件（回归用例只验一个文件时用）
python3 tools/verifier/td_verify.py --so <file.so> [--checks E]
python3 tools/verifier/td_verify.py --dex <file.dex> [--checks D]
python3 tools/verifier/td_verify.py --axml <file.xml> [--checks A]
```

退出码：0 = 无 FAIL（WARN/INFO 不阻塞）；1 = 有 FAIL（含 TOOL-MISSING 与 TOOL-DIVERGENCE）；2 = 输入/用法错误（文件不存在、非 APK/ELF/DEX、拒绝中间产物 `.o`/`.ir`/`.log` 输入）。报告头含校验器版本、被验包 SHA-256、检查范围、外部工具版本。一次报出全部不匹配，不在第一个 FAIL 处停。

### 回归用例跑法

```sh
python3 tools/verifier/fixtures.py            # 全回归，36 项，exit 0/1
python3 tests/verifier/run_tests.py           # V-V-1–V-V-5 套件，7 项，exit 0/1
python3 tests/run_all.py <tiecc>             # 全量聚合（含 verifier 一项）
```

回归用例登记在 `tools/verifier/fixtures.py`（`run_regression()`）：每个旧 bug 一个用例，旧包 FAIL 指定检查项、新包 PASS；包本身不入库（`*.apk` 在 `.gitignore` 内），路径 + SHA-256 + 字节数登记在案，跑前先核 SHA，包变了即报错而不是静默认包。过期规则（设计稿 §6.3）：旧包在期望之外的新检查上 FAIL，或新包在范围内 FAIL，即用例过期——重打旧包或更新期望，不得静默改期望；但旧包在“E3/A1 之外”的、修法前已存在的 bug 上 FAIL 不算过期（如 V-REG-1 旧包附带 FAIL E6/E8，那是同批 d2/d5 的旧 bug）。

### V-V-1–V-V-5 各自的通过判据

- **V-V-1 正负对照**：`fixtures.run_regression()` 36 项全 PASS。内含：V-REG-1 13 对（旧包 FAIL E3a + E3b（greeting/permission 为 E3c）+ E6 + E8，新包全 PASS）+ 全量过期审计；V-REG-2（旧包 FAIL A1，新包 PASS，S1 正向对照 PASS）+ 全量过期审计；aapt2 参考包失败集恰为已登记的惯例集（见下）；两个故意损坏的包（RELATIVE addend +1 只 FAIL E3a；application 属性对调只 FAIL A1，A6 TOOL-MISSING 是单 AXML 模式固有的，不计）。
- **V-V-2 外部工具对照**：自带解析与外部工具输出逐项一致（V-REG-2 新包上 `--checks E,A`：0 条 TOOL-DIVERGENCE，E3/A1 均有 PASS 结论含工具一致行）；人为篡改工具输出（`llvm-readelf -r` 的一个 RELATIVE addend +1，只改工具侧）时报 1 条 TOOL-DIVERGENCE（V-CHK-E3），自解析 PASS 结论仍在，不静默取一方。
- **V-V-3 全量报告**：一个三处故意损坏的包（RELATIVE 错 + 属性乱序 + 签名坏，基底 V-REG-2 新包）在一次运行里报出全部三处 FAIL：E3a + A1 + Z2，计数 3/3；Z2 须由自解析通道捕获（`signing block malformed`），不只靠 apksigner。注意该包另有 E1/E2 FAIL：其 `.so` 是 NDK 链的（V-REG-2 已登记的 `known_other` 基线），不计入 3/3。
- **V-V-4 零共用审计**：grep 证明校验器不 import tiecc 代码（全部 import 限于标准库与校验器本地模块；`sys.path` 只从校验器自身 `__file__` 派生）、不读 tiecc 的表（`AndroidAttrResId`、`system_symbols.txt`、`dex_verify.cpp` 的表、packaging 硬编码对照表只出现在“未抄”的注释/文档里，代码中无）；每张表的来源逐项登记在 `tools/verifier/V0-PROBE-REPORT.md` §7；另审计 `VerifyContext.cache` 键：各检查模块的缓存键须加模块前缀（`elf:` / `axml_` / `dex_` / `arsc_` / `zip_`，elf 的工具结果缓存用 `("tool", argv)` 元组键），键无跨模块重名（V-6 发现：A 检查与 R 检查曾共用无前缀的 `aapt2_resources` 键、形状不同，致假 TOOL-DIVERGENCE；V-7 已改名 `axml_aapt2_resources` / `arsc_aapt2_resources` 并立审计）。审计本身是套件的两项，跑全量时必跑。
- **V-V-5 接入测试套件**：`tests/verifier/run_tests.py` 被 `tests/run_all.py` 的 `tests/*/run_tests.py` 发现规则找到，`run_all.py` 的 EXPECTED 清单有 `("verifier", 7)` 一项，套件打印 `TOTAL: N passed, M failed, K skipped` 行供聚合；全量 14 套件 + verifier 套件在 01:00 门禁跑。

判定标准：V-V-1–V-V-5 全过才算校验器验证过；其中 V-V-1（旧包 FAIL / 新包 PASS）是硬门禁——旧包不 FAIL 等于用例失效，须先修用例再谈校验器通过。

### 参考包的 aapt2 惯例失败集（设计稿 §9“参考包全 PASS”口径的收窄）

`~/workspace/icon-fix/ref-aapt2-v3.apk`（aapt2 自己出的包，SHA `b292f448…`）实测失败恰为以下 6 项，不是全 PASS；这 6 项是 aapt2 的惯例、不是包缺陷，套件按此集严格核对（集外多一项即过期，集内少一项即 FAIL）：

| 检查 | 原因 |
|---|---|
| V-CHK-A4 | `android.jar` 公开 stub 缺 aapt2 加的隐藏属性 `compileSdkVersion` `0x01010572` / `compileSdkVersionCodename` `0x01010573` |
| V-CHK-A6 | aapt2 把 label 留作字面量（“网页演示”），无 `string/app_name` 资源 |
| V-CHK-E2 | NDK 链 `.so`：VERNEED 在、DT_NEEDED 有 `libdl.so` 且无 dl* 引用 |
| V-CHK-R3 | 无 `string/app_name`（与 A6 同源） |
| V-CHK-R4 | mipmap 在 `res/mipmap-*-v4/` 目录，不在无后缀目录 |
| V-CHK-Z1 | aapt2 的 ZIP 顺序是 res/ 在 resources.arsc 之前 |

另 D1/Z2 与环境有关（本机现已有 java：d8/apksigner 可跑，D1/Z2 会翻为 PASS；无 java 的机器上 D1 TOOL-DIVERGENCE、Z2 FAIL 属环境效应，不计入惯例集）。

### Z1 对齐口径（V-6 降级）

4 字节对齐是硬要求（FAIL）；4K/16K 对齐只记 INFO，不 FAIL：真机验证过的 vl3-dual 管线只 4 字节对齐 dex（`.so` 4K 对齐）且跑得通，只有 icon-fix 管线做 16K；4K/16K 是 mmap 的最佳实践，不是硬要求。`zipalign -c 4` 只复核 4 字节部分（r34 的 zipalign 无 `-P` 选项，`-p` 只对齐到 4K 不是 16K），zipalign PASS 不得读作 16K 通过。

### E1/E2 为自写链输出口径（NDK 链 `.so` 会 FAIL 属预期）

E1（LOAD 段 16KB 对齐 `0x4000`）与 E2（无 VERNEED、DT_NEEDED 由引用驱动、无无引用 `libdl.so`、BIND_NOW、无 DT_SONAME）是自写链的输出口径：NDK 链 `.so`（LOAD 对齐 `0x1000`、VERNEED 在、NEEDED 有 `libdl.so`）在这两项上 FAIL 属预期，不是包坏了。V-REG-2 的新旧包与 S1 都是 NDK 链 `.so`，其 E1/E2 FAIL 已登记在 `known_other` 里；验 NDK 链包时只看 A/D/R/Z 组，或把 E1/E2 的 FAIL 读作“链口径差异”而不是缺陷。
