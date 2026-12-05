# W12 真机测试说明（第 3 段 V8–V19）

> 给真机测试用：每项写清测什么功能、怎么操作、看到什么算过。
> 包以 SHA 为准，不要只凭文件名认包（同名包有多个版本）。
> 机型：NX789J、Android 16。

## 通用做法（每次测试都一样）

1. 清 log：`adb logcat -c`
2. 安装：`adb install -r stage3/<包名>.apk`（已装过则覆盖安装）
3. 启动应用
4. 抓 log：`adb logcat -d -s TieDirect > Vxx.log`（xx 换成项号，如 `V17.log`）
5. 回传：每项把 log 文件发给我；屏幕有变化的再加截图；按项说“过了 / 没过”（没过贴关键 log 行）

## 当前各包（以此为准）

| 包 | 体积 | SHA-256（前 16 位） | Android 包名 |
|---|---|---|---|
| `webview-demo.apk` | 112,897 | `75cd70393358892e` | `com.example.webviewdemo` |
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
| `tampered-v2.apk`（V18 篡改包） | 91,309 | `541861d50c8877d5` | `com.example.webviewdemo` |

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
当前状态：未过——2026-12-04 08:40 用户确认屏幕还是黑屏（此前凭 log 行判“已过”是错的，屏幕才是判据）。探针结果（D-INT-68，V8 log 11:54）：`探针 宽非零`、`探针 高非零`、`探针 可见` 三行全有，页面已加载、JS 桥已调通——不是布局、不是可见性，是渲染/合成问题（WebView 有尺寸、可见、内容已加载，但像素没到屏幕）。D-INT-70（`49f33a8`）：双保险——运行时首帧绘制（D-INT-69，`90d475f`，去启动窗口）+ WebView 设软件渲染层（`setLayerType(1, null)`，网页内容经 CPU 画进视图层级，绕过 GPU 合成路径）；log 里新增 `WebView 软件渲染已设置` 行确认新包在跑。等新包真机复验，仍以屏幕出现两行字为准，不只看 log。2026-12-04 14:10 复验：仍黑屏（截图 14:03:33 全黑）；log 证实两项修复都在包里（`WebView 软件渲染已设置`、`native window: first frame 1216 x 2688 format 4` 共 5 行），页面已加载、JS 桥已调通、探针宽非零/高非零/可见——均未见效。D-INT-73（`4d63e47`）：根因是 D-INT-69 的首帧黑帧与 WebView 共用同一 window surface、后提交的 buffer 盖住先提交的——黑帧在窗口创建与每次 `onNativeWindowRedrawNeeded` 都绘，而 WebView 内容 14:03:15.364 已渲染完，截图 14:03:33 时最后提交的 buffer 是 14:03:31 的黑帧。修为 `onNativeWindowRedrawNeeded` 不再绘黑帧（只更新窗口指针，由框架重绘 View）；窗口创建时仍绘（View 尚未渲染进 surface，安全）。新包 99,389 字节 SHA `b9938f79…`，待真机复验，仍以屏幕出现两行字为准。2026-12-04 15:04 真机复验：仍黑屏；log 证实 D-INT-73 已生效（`native window: first frame` 只剩 1 行创建时的，redraw 黑帧没了），页面已加载、JS 桥已调通、探针宽非零/高非零/可见——仍未见效。诊断中（D-INT-75：须判定创建时那一次黑首帧是否就是盖子，或 WebView 像素根本没到 surface）。2026-12-04 15:31 诊断包已出（D-INT-75，提交 `f3585ac`）：创建与 redraw 均不再绘首帧——运行时只接管窗口（记指针）、不再向 surface 提交任何 buffer；新包 98,261 字节 SHA `24c9bd69…`。log 里将不再有任何 `native window: first frame` 行（可据此确认新包在跑；其余 log 行不变）。判据：屏幕出现两行字 → 创建时那一次黑首帧就是盖子；仍黑屏 → 黑帧无罪，下一步查 View/surface 管线。注意：keytouch-demo 未重打（仍为 `ff7d79c6…`，含首帧），V16 不受影响。2026-12-04 15:34 真机复验：仍黑屏；log 证实新包在跑（`first frame` 行 0 行），页面已加载、JS 桥已调通、探针宽非零/高非零/可见——**黑帧无罪**。诊断中（D-INT-76：查 View/surface 管线；先出最小原生对照样例——NativeActivity + 普通 TextView，看是不是所有 View 都不显示）。2026-12-04 15:41 诊断包已出（D-INT-76，提交 `8582371`）：（1）对照样例 `stockview-demo.apk`（20,925 字节，SHA `4fd0adf2…`，纯 NDK NativeActivity + JNI setContentView 普通 TextView，白底黑字“你好视图”，不绘任何原生帧；log 标签 `StockView`，约 1.5 秒后打探针行）：屏幕出现白底黑字 → View 层级能画，是 WebView 特有的；仍黑屏（但 log 有 TextView 探针行、宽高非零、可见、已附加、已显示）→ 所有 View 都不显示，断点在 View/surface 层。（2）`webview-demo` 新包 100,517 字节 SHA `942241da…`：加 View 层级状态探针（`探针 已附加/已显示/窗口可见/有焦点/装饰可见`）+ 强制 `invalidate`/`requestLayout`（打 `探针 已强制重绘`）。判据：新探针行全“好”（已附加、已显示、窗口可见、有焦点、装饰可见）但屏幕仍黑 → View 画了但像素没到 surface；若某探针行“坏”（如未附加）→ View 根本没进绘制管线。注意：keytouch-demo 未重打（仍为 `ff7d79c6…`，含首帧），V16 不受影响。2026-12-04 16:36 真机复验：**两个都是黑屏**（用户截图：对照样例黑屏；WebView 未截图，跟之前一样）。V8_73 log（webview 探针包）：新探针行全“好”（已附加/已显示/窗口可见/有焦点/装饰可见/已强制重绘），旧探针全有，页面已加载、JS 桥已调通——**任何 View 在此 NativeActivity 设置里都不显示**，View 层级自认正常但像素没到屏幕。用户给方向：NativeActivity 原生可参考 aster/asterUI，再不行直接用 `android.app.Activity` 作载体；当前先找原因。诊断中（D-INT-77：参照 Aster 运行时对比窗口/事件循环，查 ViewRootImpl 是否真画、Choreographer 是否分发、surface 是否呈现；备 dumpsys gfxinfo/SurfaceFlinger 命令经我转用户）。2026-12-04 16:37 诊断进展（D-INT-77，提交 `bdb94cf`）：Aster 对比已核——AsterUI 窗口创建时显式 `ANativeWindow_setBuffersGeometry(win, 0, 0, 1)`（RGBA_8888）并用独立泵线程持续向 ANativeWindow 提交帧（首帧无条件 present，启动窗口随之消失）；TieDirect 从不设 buffers geometry，窗口格式读数 RGB_565（=4），D-INT-75 后原生侧不再提交任何 buffer；stock 样例亦然。逻辑排除已闭合：黑帧、WebView、TieDirect 运行时均已排除（对照样例不含三者仍黑）。剩下两种可能：(1) 启动窗口永不消失——没有任何 buffer 提交到窗口 surface，ViewRootImpl 也从未画出首帧；(2) 主窗口 surface 的 buffer 从未被 SurfaceFlinger 呈现。新增诊断探针：运行时窗口创建时打 `native window: <宽> x <高> format <格式>`（D-INT-77 提交；webview 新包 101,101 字节 SHA `6dde27b2…`，三重验证全过，.so 含 `native window: %d x %d format %d`、`first frame` 0 处）。决定性对照样例 `stockred-demo.apk`（20,924 字节，SHA `eca13176…`，纯 NDK，stockview + 仅一次红色原生帧，log 标签 `StockRed`）：红屏无字 → 原生 buffer 能呈现、ViewRootImpl 从不画；红屏 + “你好视图” → ViewRootImpl 能画，唯一毛病是从未提交过 buffer；仍黑屏 → 连原生 buffer 都从未被呈现，断点在窗口/surface 层。另须跑 dumpsys（应用须在前台时跑；下面命令一键完成：启动应用、等 4 秒、抓输出存文件，发回文件）：① `adb shell "am start -n com.example.stockred/android.app.NativeActivity; sleep 4; dumpsys gfxinfo com.example.stockred" > gfxinfo-stockred.txt`（看 `Total frames rendered`：0 = ViewRootImpl 从没画；>0 = 画了但没呈现）；② `adb shell "am start -n com.example.webviewdemo/com.example.webviewdemo.TieDirectActivity; sleep 4; dumpsys gfxinfo com.example.webviewdemo" > gfxinfo-webview.txt`（同上）；③ `adb shell "am start -n com.example.stockred/android.app.NativeActivity; sleep 4; dumpsys SurfaceFlinger --list" > sf-list.txt`（看 stockred/webview 的层是否存在）。判据以 dumpsys + 红屏样例为准。用户后备方案已记：若证据表明 NativeActivity + View 根本走不通，改 `android.app.Activity` 作载体，由用户定，不擅自改。2026-12-04 17:27 真机复验：**红色屏幕出来了，webview 还是黑屏**。四份证据已核：gfxinfo-stockred：**Total frames rendered: 0**（ViewRootImpl 从没画过一帧），但 GraphicBufferAllocator 有一个 1216x2688 format 4 的 buffer（原生红帧用的）；gfxinfo-webview：**Total frames rendered: 0**，GraphicBufferAllocator **0 KB**（一个 buffer 都没分配过）；V8_74 log（webview 新包）：`native window: 1216 x 2688 format 4` 诊断行在，页面已加载、JS 桥已调通、全部探针“好”，仍黑屏。结论：**ViewRootImpl 在 NativeActivity 里一帧都没画过（两包都是 0 帧）；原生 surface 是好的（红帧能呈现）。** 窗口格式 RGB_565（format 4），而 AsterUI 显式设 RGBA_8888。诊断中（D-INT-78：首选修法是在窗口创建时调 `ANativeWindow_setBuffersGeometry(win, 0, 0, RGBA_8888)`，判据为格式行变 `format 1` + gfxinfo 帧数 > 0 + 屏幕出现字；若不生效则确认机制（Choreographer/vsync）并回报 Activity 载体切换方案，不擅自改）。2026-12-04 17:29 修复已出（D-INT-78，两份提交：`31cad38` 窗口创建时设 RGBA_8888 + `50888c8` 恢复创建时首帧——D-INT-75 实验已证黑帧无罪，纯原生活动靠首帧去启动窗口保触摸；redraw 时仍不绘）：（1）`webview-demo.apk` 新包 102,045 字节 SHA `522dff01…`，三重验证全过；（2）`stockview-demo.apk` 新包 20,925 字节 SHA `57d49df8…`（对照样例原生代码里同样加了设格式一句，log 打 `stockview: window <宽> x <高> format <旧> -> <新> (setBuffersGeometry rc=<码>)`）；（3）`keytouch-demo.apk` 新包 88,557 字节 SHA `2d8b617a…`（同一运行时，首帧已回 .so，V16 须重验触摸确认不受影响）。全量套件 **4895/4895**（基线 4866，+29 全是 runtime 新增断言：格式修复 +18、首帧恢复 +11；14 套件全 PASS，permission 5/5 是设 $TIECC 后干净重跑的结果）。判据：① webview log 里 `native window: 1216 x 2688 format 1`（原为 format 4）；② `dumpsys gfxinfo` 的 `Total frames rendered > 0`（原为 0）；③ stockview 出现“你好视图”、webview 出现两行字。仍以屏幕出现字为准，不只看 log。若仍黑屏：按 D-INT-78 方案走机制确认（Choreographer/vsync）+ Activity 载体切换回报，不擅自改。2026-12-04 18:50 真机复验：**WebView、stockview 还是黑屏**。V8_78 log：`native window: 1216 x 2688 format 1`（判据①达成）、首帧已回（format 1），页面已加载、JS 桥已调通、探针全“好”——唯独 `探针 无焦点`（上一轮是 `有焦点`）；gfxinfo-webview：**Total frames rendered: 0，仍是 0**（判据②未达成），buffer 已是 format 1、12768 KiB。结论：**RGB_565 假设已死**——格式已是 1，ViewRootImpl 仍 0 帧。**V16 重验已过**（V16_81 log：`触摸按下` 17 次、`按键按下` 4 次）。诊断中（D-INT-79：机制确认——Choreographer/vsync、渲染线程、焦点变化——+ Activity 载体切换方案回报，不擅自改）。2026-12-04 18:59 机制已定（D-INT-79，方案文档 `stage3/D-INT-79-ACTIVITY-CARRIER-PLAN.md`）：**RGB_565 假设已死，断点在 NativeActivity 窗口本身**——排除链已闭合 8 项：黑帧、WebView 特有、TieDirect 运行时、格式、View 未附加/不可见/无 surface、主 Looper 被堵（onPageFinished 在 UI 线程正常投递；stock 样例根本不跑循环）、vsync 全局坏掉（overlay 悬浮窗同一进程、同一主线程、同一 Choreographer 能出帧）、surface 坏掉（原生帧能呈现）；剩下的唯一解释是 NativeActivity 窗口自己的 ViewRootImpl 从不发起一次绘制（Contexts: 0、未发任何绘制命令）。`探针 无焦点` 定性为时序抖动（探针跑在启动后约 130ms，3 秒后触摸已到泵；焦点不是首绘前提）。本轮**不出探针包**（胜负已分，子问题不影响修法）。下一步等用户点头：载体改为 `android.app.Activity`（方案已出：载体父类、JNI 入口取代 `ANativeActivity_onCreate`、SurfaceView 替纯原生演示的原生窗口、dispatchTouchEvent/dispatchKeyEvent 替 AInputQueue、清单去 `android.app.lib_name`；先只在 webview-demo 试点，开关控制，NativeActivity 路径保留）。2026-12-04 19:18 探针包已出（D-INT-79，两份提交：`e7f1bf3` webview 探针④ + `9e92fff` 方案文档 `stage3/D-INT-79-ACTIVITY-CARRIER-PLAN.md`）：webview-demo 新包 103,405 字节 SHA `c72bf6b4…`，三重验证全过（构建自验通过、verify-apk PASS、apksigner v2+v3 true）。探针④：创建完毕里挂 `View.post`（主线程回调）与 `View.postOnAnimation`（帧回调），加载完毕里打 `探针 帧回调触发/未触发` 与 `探针 主线程回调触发/未触发`。判读：两者都触发 → ④排除，断点在 NativeActivity 窗口的 ViewRootImpl 绘制步骤；只主线程回调触发 → Looper 在泵、VSYNC 未送达，④确认；两者都未触发 → 主 Looper 被堵（与 onPageFinished 证据矛盾）。全量套件 **4895/4895**（与 D-INT-78 基线持平，零删减）。等用户测探针包回传两行探针结果，再定换不换载体。2026-12-04 19:35 真机复验：**V8 还是黑屏**。探针④结果：`探针 帧回调触发` + `探针 主线程回调触发`——**两者都触发，④排除**：主 Looper 在泵、VSYNC 已送达（Choreographer 工作）；断点在 NativeActivity 窗口的 ViewRootImpl 绘制步骤本身。gfxinfo-webview：**Total frames rendered: 0，仍是 0**。按 D-INT-79 方案，两种探针结果修法相同——换 `android.app.Activity` 载体；等用户点头。用户 2026-12-04 19:36 点“换 Activity 载体”。已立 D-INT-80 按方案实施（先只在 webview-demo 试点，开关控制，NativeActivity 路径保留）。2026-12-04 15:39 实施完成（九份提交：`4226e09` 载体种类贯通 + `--carrier` 开关、`ffd64e8` DEX 载体 Activity 模式、`6aec93c` Activity 载体运行时、`ef718d0` 后端 JNI 入口 + 链接根符号、`a404093` 清单去 `lib_name`、`829b1c2` 载体假设三处漏网收尾 + 无 DEX 时 CLI-305 fail-fast、`35157ea` 平台核对跳过 `$td` 用户体、`b33900c` 合成命名放行 `$td`、`259e201` 改名用户体去掉体内 super 调用）：载体父类改 `android/app/Activity`，`System.loadLibrary` + 新 JNI 入口 `Java_com_example_webviewdemo_TieDirectActivity_nativeOnActivityCreate` 取代 `ANativeActivity_onCreate`，`dispatchTouchEvent`/`dispatchKeyEvent` 替 AInputQueue，清单无 `android.app.lib_name`。新包 109,653 字节 SHA `5c041759…`，三重验证全过（构建自验通过、verify-apk PASS 12 行、apksigner v2+v3 true；另核：DEX 载体超类 `android/app/Activity`、`onCreate$td` 在、`.so` 导出 JNI 入口且无 `ANativeActivity_onCreate`、无裸 `td_` 未定义符号）。全量套件 **5175/5175**（基线 4895，+280：dex +123、runtime +96、native +50、manifest +7、packaging +1、cli +3，零删减）。**请重测 V8/V9**：先卸载旧包再装新包（`adb uninstall com.example.webviewdemo` 后 `adb install stage3/webview-demo.apk`，不要覆盖安装——载体类变了），启动应用，等 2–3 秒。判据仍以**屏幕出现两行字**为准（`你好 TieDirect` + JS 桥结果），再加 `dumpsys gfxinfo com.example.webviewdemo` 的 `Total frames rendered > 0`；log 里仍应有页面已加载、JS 桥已调通、探针行全“好”。注意：新包是 Activity 载体，与探针④包（SHA `c72bf6b4…`，NativeActivity 载体）不同，务必核对 SHA 再测；旧包已备份在 `~/workspace/dint79/webview-demo-dint78-522dff01.apk`（D-INT-78 版）。若仍黑屏，回传 V8 log + gfxinfo + 截图，修法按 D-INT-79 方案走下一步诊断。真机第十一轮（2026-12-05 07:27，用户测 D-INT-80 新包 SHA `5c041759…`）：**启动即崩**——`VerifyError: Verifier rejected class com.example.webviewdemo.TieDirectActivity`，`dispatchKeyEvent` 与 `dispatchTouchEvent` 都在 **[0x0] 首条指令**上报 `instance field access on object that has non-reference type Undefined`，类实例化（`Class.newInstance`）即被拒，应用完全起不来。定性：这两个 dispatch 方法只存在于 D-INT-80 的 Activity 载体 DEX（`ffd64e8`），是载体模板 dispatch 包装体的 codegen 缺陷，不是装错包、不是覆盖安装残留。已立 **D-INT-81** 派修（先反汇编定位 [0x0] 处指令与寄存器，再修根因）。2026-12-05 修复完成（两份提交：`32acabf` dispatch 寄存器错位——this 须是 v3（ins 首寄存器），结果用局部 v2；`3d54594` dispatch 寄存器结构回归测试）：根因是载体模板 `build_dispatch_method` 把 this 写成 v2——DEX 规定 ins 必须是最高的 ins_size 个寄存器（registers_size=5、ins_size=2 时 this=v3、事件=v4），v2 是入口未定义的局部寄存器，ART 在 [0x0] 首条 iget 即拒载整个类；分支语义本身是对的（if-nez：已消费跳 return、未消费走 super）。反汇编已核新包两 dispatch 方法首条为 `iget-wide v0, v3`、invoke-static `{v0,v1,v4}`、invoke-super `{v3,v4}`。新包 109,653 字节 SHA `2ad4e2fa…`，三重验证全过（构建自验通过、verify-apk PASS 12 行、apksigner v2+v3 true）。全量套件 **5199/5199**（基线 5175，+24 全是 dispatch 寄存器断言，零删减）。**请重测 V8/V9**：先卸载旧包再装新包（`adb uninstall com.example.webviewdemo` 后 `adb install stage3/webview-demo.apk`，不要覆盖安装——载体类变了），启动应用，等 2–3 秒。判据仍以**屏幕出现两行字**为准（`你好 TieDirect` + JS 桥结果），再加 `dumpsys gfxinfo com.example.webviewdemo` 的 `Total frames rendered > 0`；log 里仍应有页面已加载、JS 桥已调通、探针行全“好”。注意：新包 SHA 须核对（`2ad4e2fa…`），与崩的 D-INT-80 包（`5c041759…`）不同；旧 DEX 反汇编证据已存 `~/workspace/dint81/`。若仍黑屏，回传 V8 log + gfxinfo + 截图。真机第十二轮（2026-12-05 08:02，用户测 D-INT-81 新包 SHA `2ad4e2fa…`）：**又一新崩**——`SuperNotCalledException: Activity ... did not call through to super.onCreate()`，dispatch 的 VerifyError 已修好（类能实例化了），但 `onCreate` 没调 `super.onCreate()`。高度怀疑与 D-INT-80 的 `259e201`（改名用户体去掉体内 super 调用）有关：`ffd64e8` 包装是“用户体 `onCreate$td` **或** super”，有用户体时包装体只调 `onCreate$td`，而 `onCreate$td` 里的 super 又被 `259e201` 删了，于是谁也没调。已立 **D-INT-82** 派修（先反汇编定性，再修；同时核对 onStart/onDestroy 等其它生命周期包装体有无同款缺 super 问题）。2026-12-05 修复完成（两份提交：`de2f8a3` 模板修复 + `7417f3b` 测试）：反汇编定性——旧包 `onCreate` 包装体是 loadLibrary → `nativeOnActivityCreate` → `invoke-virtual onCreate$td` → return，全程无 invoke-super；`onCreate$td` 内也无 invoke-super（被 `259e201` 删了）。`259e201` 注释前提是错的：包装体是“用户体**或** super 二选一”，有用户体时只调用户体不调 super。修法：三包装体（onCreate/onStart/onDestroy）一律先调一次 super 再调用户体（onCreate 顺序为原生初始化在先、super 在中、用户体在后；onStart/onDestroy 为 super 在先、用户体在后、native 在后）；无用户体时码元与旧版完全一致（onCreate 12、onStart 9、onDestroy 7），有用户体时 onCreate 12→15、onStart 9→12、onDestroy 7→10；onPause/onResume 无包装体（直接同名覆写，super 调用合法且不被 strip），不受影响。新包 109,669 字节 SHA `e8ca325b…`，三重验证全过（构建自验通过、verify-apk PASS 12 行、apksigner v2+v3 true）；反汇编已核新包 `onCreate` 15 码元，[0008] `invoke-super Activity.onCreate` → [000b] `invoke-virtual onCreate$td`，super 恰好一次，`onCreate$td` 内无 invoke-super（校验项 66 合规）；`onStart`/`onDestroy` 首条均为 invoke-super。全量套件 **5235/5235**（基线 5199，+36 全是包装体 super 断言，零删减）。**请重测 V8/V9**：先卸载旧包再装新包（`adb uninstall com.example.webviewdemo` 后 `adb install stage3/webview-demo.apk`，不要覆盖安装——载体类变了），启动应用，等 2–3 秒。判据仍以**屏幕出现两行字**为准（`你好 TieDirect` + JS 桥结果），再加 `dumpsys gfxinfo com.example.webviewdemo` 的 `Total frames rendered > 0`；log 里仍应有页面已加载、JS 桥已调通、探针行全“好”。注意：新包 SHA 须核对（`e8ca325b…`），与崩的 D-INT-81 包（`2ad4e2fa…`）不同；旧 DEX 反汇编证据已存 `~/workspace/dint82/`。若仍黑屏，回传 V8 log + gfxinfo + 截图。真机第十三轮（2026-12-05 08:55，用户测 D-INT-82 新包 SHA `e8ca325b…`）：**能启动、无崩溃，D-INT-82 已确认修好；但屏幕白屏无字**（标题栏 `com.example.webviewdemo.TieDir…` 在，内容区全白、空白——是白屏不是黑屏，窗口已起来但两行字都没出）。log（`V8_84_afxn.log`，仅 35 行）三处新警告：`load app class: no activity`（两次）、`register natives for class: cannot load com.example.webviewdemo.桥接`、`js interface wrap: no activity`（NativeActivity 载体时是成功行 `js interface wrapped 桥接`）；log 在 `WebView 软件渲染已设置` 后即断，无页面已加载、无 JS 桥调用、无网页加载完毕、无探针行。注意 `activity handle set` 在 `js interface wrap: no activity` 之前，句柄已设但 wrap 仍报 no activity——高度怀疑这些路径仍在查 ANativeActivity 指针（Activity 载体下为 NULL）。已立 **D-INT-83** 派修（追踪三处警告的 activity 指针来源 + $code$0 在软件渲染后的流向）。用户 2026-12-05 08:59 补传完整 log（`05_12-08-58-36_776_86_e79q.log`，约 2.5 秒）并说“等多少秒都没有”——不是时机问题，流程是死了不是慢了。新事实：WebView 本身没问题（工厂 156.0.8078.47 加载、chromium .so 加载）；View 管线是活的（DecorView 已挂载、ViewRootImpl 已启动 traversal、窗口 1216x2688 有焦点）；TieDirect 行在 `WebView 软件渲染已设置` 后彻底断了（之后 1.6 秒再无任何 TieDirect 行），$code$0 很可能在软件渲染后中断，setContentView 与 loadUrl 都没发生——DecorView 是空的，与白屏空白对得上；三处 no activity 警告原样复现。已把新 log 与分析转给 D-INT-83 代理。D-INT-83（2026-12-05 09:00 派单，修好）：根因已定（反汇编 + 源码为准）——`td_jni_load_app_class` 与 `td_js_interface_wrap` 仍在查 `ANativeActivity* g_td_activity`（Activity 载体下恒为 NULL），正确取法是 D-INT-80 引入的 `td_activity_jobject()`。后果有三：① 桥接类注册失败（`cannot load ...桥接`，`nativeJs_问候` 未注册）；② JS 接口包装失败（wrap 返回 NULL）；③ `$code$0` 的 JNI 调用在懒加载持有类时走同一 load 路径失败，调用被跳过——**`$code$0` 一次都没跑**，故无 setLayerType/客户端/JS 开关/探针/loadUrl。另修同款权限 rationale 路径（Activity 载体下永久拒绝永为假）。反汇编订正一点：**setContentView 其实跑了**——`onCreate$td` 是 `new WebView` → 写字段 → 读字段 → `setContentView` 的直行代码，完整 log 里 WebViewFactory 于 .831 加载即证明 `new WebView` 已跑，后面的 setContentView 无异常可插队；DecorView 里有 WebView，只是它从未拿到页面——白屏是“空 WebView”不是“空 DecorView”。两份提交：`9bd8fc1` 运行时修复 + `2342bce` 回归测试（纯 Activity 态下表注册/直接注册/包装均须成功；旧代码下 11 处断言失败）。全量套件 **5252/5252**（基线 5235，+17 全是新回归测试；run_all.py 的 dex 套件 600 秒超时是已知资源问题，dex 已逐套件直跑 1973/1973，其余 13 套件 + e2e 逐项核过）。新包 109,717 字节 SHA `0993394b…`，三重验证全过（构建自验、verify-apk PASS、apksigner v2+v3 true）；DEX 与 D-INT-82 包逐字节同（本轮只改原生运行时）；.so 对照验证：旧运行时重打的包 SHA 恰为 `e8ca325b…`（与 D-INT-82 包一致，构建确定性得证），旧 .so 90,840 字节、新 .so 90,888 字节，两者不同——修复确在新 .so 里。**请重测 V8/V9**：先卸载旧包再装新包（不要覆盖安装），启动应用，等 2–3 秒。判据仍以**屏幕出现两行字**为准（`你好 TieDirect` + JS 桥结果），再加 `dumpsys gfxinfo com.example.webviewdemo` 的 `Total frames rendered > 0`；log 里此次**应当新出现**的行：`registered native nativeJs_问候`（桥接注册成功，不再有 `cannot load ...桥接`）、`js interface wrapped 桥接`（不再有 `js interface wrap: no activity`）、`网页加载进度`、`网页加载完毕`、`JS桥调用 问候 世界`、探针行全“好”（`探针 宽非零/高非零/可见/已附加/已显示/窗口可见/有焦点/装饰可见/帧回调触发/主线程回调触发/已强制重绘`）。若仍白屏，回传 V8 log + gfxinfo + 截图。真机第十四轮（2026-12-05 10:01，用户测 D-INT-83 新包 SHA `0993394b…`）：**D-INT-83 已确认修好，但屏幕仍白屏无字**。log（`V8_88_nnws.log`）里全部预期行都出现了——`registered native nativeJs_问候`、`js interface wrapped 桥接`（三处 no activity 警告全消失）、进度 10→70→100、`JS桥调用 问候 世界`、`网页加载完毕`、探针行全“好”（仅 `无焦点`，时序抖动）；截图（页面加载完毕后约 19 秒）内容区仍全白、空白、无字。断点只剩 ViewRootImpl 绘制一步。已立 **D-INT-84** 派修（首要嫌疑是 D-INT-70 的软件渲染层；以 gfxinfo 的 `Total frames rendered` 区分“在画但内容不显”与“根本不产帧”）。用户 2026-12-05 10:10 回传 gfxinfo（`gfxinfo-webview_90_nv3v.txt`）：**Total frames rendered: 21（不是 0）**——ViewRootImpl 在画帧，Activity 载体修好了绘制问题（帧数 21、50th 21ms、Contexts: 1、GPU 内存 108.99 MB、4 个 1216x2688 format 1 buffer、ViewRootImpl 可见 9 个 view；对照 NativeActivity 各轮全是 0 帧、Contexts: 0、GPU 内存 0）。断点不在 ViewRootImpl 绘制——在画，但 WebView 内容不显。已把结果转给 D-INT-84 代理，首要嫌疑仍是 D-INT-70 的软件渲染层。D-INT-84（2026-12-05 修好）：两份提交——`77bdb4b` 去掉软件渲染层 + 加绘制状态探针、`7a2d32c` e2e 加 webview-demo 构建检查（DEX 含 getContentHeight/getLayerType、无 setLayerType，旧包 DEX 含 setLayerType、guard 非空转）。改动只在演示源码：删 `wvView.setLayerType(1, null)`（D-INT-70 软件层自带上从未见效，用户贴过的分析明确警告软件层在很多机型上反而直接黑/空白；Activity 载体应走默认硬件加速路径）；新探针：网页加载完毕里读 `getContentHeight()`（内容高，>0 说明 DOM 已布局出内容）与 `getLayerType()`（0=无层、1=软件、2=硬件），打 `探针 内容高非零/为零`、`探针 层类型非软件/软件`；`WebView 软件渲染已设置`行改名 `WebView 设置完毕`（旧名已是假话）。新包 110,409 字节 SHA `10ffa619…`，三重验证全过（构建自验、verify-apk PASS、apksigner v2+v3 true）；DEX 已核：无 setLayerType、有 getContentHeight/getLayerType、$code$0/onCreate$td 在；.so 已核：有 `WebView 设置完毕`、无 `WebView 软件渲染已设置`。全量套件 **5252/5252**（与 D-INT-83 基线持平，零删减、零失败；run_all.py 在 dex 套件 600 秒处超时 abort，属已知资源问题、非失败，dex 已逐套件直跑 1973/1973，其余 13 套件 + e2e 逐项核过：native 1087、binding 164、cli 104、dex 1973、hir 48、ir 172、lexer 7、manifest 152、packaging 259、parser 9、permission 5、runtime 1074、sema 197、e2e 1；e2e 内新增的 webview-demo 构建检查仍计为 e2e 1 例，故总数持平）。**请重测 V8/V9**：先卸载旧包再装新包（不要覆盖安装），启动应用，等 2–3 秒。判据仍以**屏幕出现两行字**为准（`你好 TieDirect` + JS 桥结果）；log 里此次应当新出现 `WebView 设置完毕`、`探针 内容高非零`、`探针 层类型非软件`（软件层已去掉，应为无层 0），其余行不变（进度、JS桥调用、网页加载完毕、旧探针全“好”）。并请补 gfxinfo：`adb shell dumpsys gfxinfo com.example.webviewdemo` 看 `Total frames rendered`——若屏幕出字，不用再看；若仍白屏，帧数 > 0 = ViewRootImpl 在画、断点在 WebView 内容渲染，帧数 = 0 = ViewRootImpl 仍不产帧、断点在绘制步骤。回传 V8 log + gfxinfo + 截图。决定性证据到了（2026-12-05 10:10，用户回传 `gfxinfo-webview_90_nv3v.txt`，D-INT-83 包）：**Total frames rendered: 21（不是 0）**——ViewRootImpl 在画帧，Activity 载体修好了绘制问题。完整数据：帧数 21，Janky 11（52.38%），50th 21ms / 90th 30ms / 95th 53ms / 99th 77ms（真实帧耗时，不是 4950ms 的无帧哨兵值）；Pipeline=Skia (Vulkan)；**Contexts: 1（stopped = 0）**（D-INT-78 轮是 Contexts: 0）；GPU 内存 108.99 MB；GraphicBufferAllocator 4 个 buffer，1216x2688 format 1（RGBA_8888），`VRI[TieDirectActivity]#0(BLAST Consumer)`；ViewRootImpl visibility=0（可见），9 个 view，16.91 kB render nodes；Glyph Cache 22.69 KB（1 entry）、Glyph Count: 2。对照：NativeActivity 载体各轮 gfxinfo 全是 0 帧、Contexts: 0、GPU 内存 0；这次三项全翻过来了。**结论：断点不在 ViewRootImpl 绘制——在画，但 WebView 内容不显**（第一分支确认）。软件层是唯一剩下的首要嫌疑：WebView 以软件层渲染、内容画进位图再合成，若该层在本机上不合成，ViewRootImpl 照常产帧、WebView 照常白屏——与当前证据（帧数 21 + 内容全无）完全吻合；新包（SHA `10ffa619…`）已去掉软件层，正是这项对照实验。**重测判据更新**：屏幕出现两行字；再加 gfxinfo 帧数仍 > 0 **且**字形缓存数明显增长（内容真的画出来了）。若去掉软件层后仍白屏，下一步查 WebView 自身的绘制/合成状态，不要回头怀疑 ViewRootImpl（帧数已证它在画）。真机第十五轮（2026-12-05 11:01，用户测 D-INT-84 新包 SHA `10ffa619…`，log + gfxinfo，无截图）：**软件层已去掉、帧数 71，但新探针报“内容高为零”**。log（`V8_91_igas.log`，两次启动）确认新包在跑——`WebView 设置完毕`、`探针 层类型非软件`、进度 10→20→100、`JS桥调用 问候 世界`、`网页加载完毕`、旧探针全“好”；**关键新行（两次一致）：`探针 内容高为零`**——`getContentHeight()` 返回 0，页面无布局内容。gfxinfo（`gfxinfo-webview_92_uh8t.txt`）：帧数 **71**（上轮 21），Janky 仅 3（4.23%），50th 5ms；新增 AHardwareBuffer 1216x704（WebView 硬件合成器自己的 buffer，上轮没有）；但 Glyph Cache 仍是 22.69 KB、Glyph Count: 2，未增长。屏幕是否出字未知（用户未传截图）。已立 **D-INT-85** 派修（查清内容高为零是时序假阴性还是 DOM 真空）。用户 2026-12-05 11:03 补截图（状态栏 11:03:29，页面加载完毕后约 3 分钟）：**内容区仍全白、空白、无字**——“内容高为零”是真实的，时序假阴性已死，是 DOM 真空。已把截图结论转给 D-INT-85 代理，按 (b) 查（问候返回值、innerHTML 赋值、静态 <h1> 是否还在）。用户 2026-12-05 11:32 问（贴 main.t 截图）：“创建完毕就是 onCreate，为什么还写一个准备界面？看看结绳怎么处理？这可能就是问题根源。”我已反汇编核实：**不是根源**——D-INT-84 包 .so 里 `准备界面()` 原生函数是 36 字节空壳（只有栈帧，无 JNI 调用、无 onCreate$td 重调），@code 体已整个抬进 DEX `onCreate$td`、只随 wrapper onCreate 跑一次；`创建完毕` 调它是 no-op。结构存在的原因是 @code 既有限制（#this.setContentView 只在生命周期覆写里决议，事件 @code 里报 TD-I-102，见 main.t 文件头）。结绳里创建完毕就是 onCreate、setup 直接写里面；长期干净修法是让 #this 在事件 @code 里也能决议、演示删掉准备界面（编译器改进项，非白屏修复）。已转 D-INT-85 代理写进回报。另：代理工作树已出现 **D-INT-86**（注解段交错排布，≥2 个 @JavascriptInterface 方法时第二集不在连续走段预期位置，dexdump 报 List too large；D-INT-84 包只有 1 个标注方法故不受影响，不是白屏根源，是加报告探针时露出的潜伏 bug，正在修）。D-INT-85 诊断包已出（2026-12-05）：新包 111,509 字节 SHA `6c84baf1…`，三重验证全过（构建自验、verify-apk PASS、apksigner v2+v3 true）。诊断改动（只在演示源码 + e2e 断言）：① 问候方法返回值先存局部变量、打 `JS桥返回 <返回值>` 再返回（与返回语句同一变量，若本行空则返回必空）；② 新增 `@JavascriptInterface` 方法 `报告`（打 `JS桥报告 <内容>`，返回原内容）；③ 页内脚本末尾追加 `bridge.报告(document.body.innerHTML);`（try/catch 之后），log 即页面最终 DOM 内容。**D-INT-86 已修**（与诊断同轮交付，分开提交）：根因是 DEX 发射器按方法交错排布注解段（集、项、集、项），≥2 个标注方法时第二集不在 libdexfile/ART 连续走段的预期位置——新包未修前 dexdump 报 `List too large for annotation_set_item: 1f54+16779521*4 > 2054`（第二集落在项字节上、读出的 size 是垃圾大数 16779521），ART 会拒载；d8 接受它不算数（d8 自带读取器、不走 libdexfile 校验）。修法：布局分三遍（先全部目录、再全部集、最后全部项，各自连续），校验器 check 132 加连续走段断言（按 map 首偏移连续走 0x1003 与 0x2004，走出的偏移集合须与目录引用出的集合逐项相等），回归测试用双标注方法 IR 做 libdexfile 式走段。修后 dexdump 通过（1283 行，0x1003 2 项首偏移 0x1f48、0x2004 2 项首偏移 0x1f58，集连续、项连续），`nativeJs_报告` 与 `nativeJs_问候` trampoline 均在，.so 含 `JS桥返回`/`JS桥报告` 与新脚本（含 `bridge.报告(document.body.innerHTML);`）。**D-INT-86 不是白屏根源**：D-INT-84 包只有 1 个标注方法（问候），其 DEX 过 dexdump、ART 正常加载；它是加报告探针时露出的潜伏 bug，任何用户写第 2 个 JS 桥方法都会撞上，修好是应该的，但与白屏无关。**准备界面() 也不是根源**（用户 11:32 问）：D-INT-84 包 .so 里 `准备界面()` 原生函数是 36 字节空壳（只有栈帧，无 JNI 调用、无 onCreate$td 重调），@code 体已整个抬进 DEX `onCreate$td`、只随 wrapper onCreate 跑一次；`创建完毕` 调它是 no-op。结构存在的原因是 @code 既有限制（#this.setContentView 只在生命周期覆写里决议，事件 @code 里报 TD-I-102）；长期干净修法是让 #this 在事件 @code 里也能决议、演示删掉准备界面（编译器改进项，非白屏修复，本轮不动演示结构）。全量套件 **5289/5289**（基线 5252，+37 全是 D-INT-86 回归测试断言，零删减、零失败；run_all.py 在 dex 套件 600 秒处超时 abort，属已知资源问题，dex 已逐套件直跑 2010/2010，其余 13 套件 + e2e 逐项核过：native 1087、binding 164、cli 104、dex 2010、hir 48、ir 172、lexer 7、manifest 152、packaging 259、parser 9、permission 5、runtime 1074、sema 197、e2e 1；e2e 曾因 dex_strings 把 utf16_size 当字节数误报“DEX 缺标识 nativeJs_报告”，已修该 helper（按 NUL 终结读 MUTF-8）后重跑 PASS）。**请重测 V8/V9**：先卸载旧包再装新包（不要覆盖安装），启动应用，等 2–3 秒。判据仍以**屏幕出现两行字**为准；log 里此次应当新出现 `JS桥返回 你好 世界` 与 `JS桥报告 你好 世界|普通方法不可达`。判读：`JS桥报告` 有字 = DOM 有内容（内容高为零是探针/布局问题，不是 DOM 空）；`JS桥报告` 后为空 = DOM 真空（问候返回空或赋值未生效）；`JS桥报告` 不出现 = 脚本在报告前已中断。回传 V8 log + gfxinfo + 截图。真机第十六轮（2026-12-05 12:31，用户测 D-INT-85 诊断包 SHA `6c84baf1…`，log + gfxinfo + 截图）：**决定性结果——DOM 有内容**。log（`V8_97_ydd8.log`）：`JS桥调用 问候 世界` → `JS桥返回 你好 世界` → **`JS桥报告 你好 世界|普通方法不可达`**；按 D-INT-85 判读，DOM 有内容，“内容高为零是探针/布局问题，不是 DOM 空”——DOM 真空分支已死。但仍 `探针 内容高为零`，截图（12:31:26，加载完毕后约 3 秒）内容区仍全白、无字；gfxinfo 帧数 36、Contexts: 1、Glyph Cache 仍 22.69 KB、Glyph Count: 2 未增长。问题收窄到 WebView 自身的布局/绘制管线（DOM 有字，但不布局/不绘制）。已立 **D-INT-87** 派修（区分渲染器布局从未跑 vs 布局跑了但没画到屏幕：延时再读内容高、JS 侧读 offsetHeight/scrollHeight、静态页对照、查 onDraw）。D-INT-87 诊断包已出（提交 `1540c1b` 探针 + `e3554d2` e2e 检查）：三件探针，只改演示源码，未动编译器逻辑——① 页内脚本追加 `setTimeout(...,1000)` 调 `bridge.报告("度量体高=" + document.body.offsetHeight + " 文档高=" + document.documentElement.scrollHeight + " 窗口高=" + window.innerHeight)`，读 JS 侧布局度量；② 创建完毕里 `postDelayed` 5 秒后重读 `getContentHeight()`（三态字段 `探针延时内容高`：0=未测、1=非零、2=仍为零），再 `loadUrl` 静态对照页 `data:text/html,<h1>静态对照</h1><p>static</p>`；③ 静态页的网页加载完毕把两组读数一起打行。判读：JS 度量 > 0 = 渲染器布局跑了（断点在绘制/合成或 Java 侧内容高更新）；JS 度量全为 0 = 渲染器布局从未跑；延时内容高非零 = 布局只是晚于加载完毕；延时仍为零 = 布局从未跑；静态页出字而 JS 页白 = 布局管线通，问题在 JS 页；静态页也白且内容高为零 = 布局管线本身坏。**两段式测试**：启动后 2-3 秒先看 JS 页（应仍白，截图 1），5 秒后自动切静态对照页，再等 2 秒看静态页出不出字（截图 2）；log 里应新出现 `JS桥报告 度量体高=... 文档高=... 窗口高=...`、`探针 延时内容高非零/为零`（第二次网页加载完毕块里）与第二次 `网页加载完毕 data:text/html,<h1>静态对照</h1>`。新包 112,897 字节 SHA `75cd7039…`，三重验证全过。全量套件 **5289/5289**（与 D-INT-86 基线持平，零删减、零失败；run_all.py 在 dex 套件 600 秒处超时 abort，属已知资源问题，dex 已逐套件直跑 2010/2010，其余 13 套件 + e2e 逐项核过：native 1087、binding 164、cli 104、dex 2010（carrier_templates 553、dex_emit 826、dex_verify 170、ir_to_dalvik 106、multidex 316、resources-dex 39）、hir 48、ir 172、lexer 7、manifest 152、packaging 259、parser 9、permission 5、runtime 1074、sema 197、e2e 1；e2e 曾因 `静态对照`/`度量体高` 只以子串嵌在 DEX 字符串常量里而误报“DEX 缺标识”，已修为子串断言后重跑 PASS，见提交 `ff0fd23`）。**请重测 V8/V9**：先卸载旧包再装新包（不要覆盖安装），启动应用，按两段式看两张截图；回传 V8 log + gfxinfo + 两张截图。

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
（另：V8 的 `资源 app_name 2130771968` 已在 webview log 里出现过。）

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
