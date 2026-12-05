# D-INT-79：V8 根因定性 + android.app.Activity 载体切换方案

日期：2026-12-04。分支 `stage3-code-dex-resources`。本轮做到“机制证据 +
探针包 + 切换方案”为止，**不改载体**，等用户点头再动手。探针包
webview-demo 103,405 字节 SHA `c72bf6b4…`（见 §2 探针④）。

## 1. 证据（四份已逐份核过）

- `V8_78_8x6e.log`（webview 新包 `522dff01…`，D-INT-78）：
  `native window: 1216 x 2688 format 1`（格式已变 1，判据①达成）、
  `native window: first frame 1216 x 2688 format 1`（首帧已回），页面已加载、
  `JS桥调用 问候 世界`、探针 `宽非零/高非零/可见/已附加/已显示/窗口可见/
  装饰可见/已强制重绘` 全“好”——唯独 **`探针 无焦点`**（上一轮 V8_74 是
  `探针 有焦点`）。触摸事件已到泵（18:46:51 起多行 `input pump: motion event
  action=0/1/2`），窗口实际能收输入。
- `gfxinfo-webview_80_hqxn.txt`：**Total frames rendered: 0，仍是 0**
  （判据②未达成）；但 buffer 已是 1216x2688 **format 1**、12768 KiB
  （`VRI[TieDirectActivity]#0(BLAST Consumer)`，正好一块 RGBA_8888 buffer，
  即原生首帧用的）；ViewRootImpl visibility=0（可见），9 个 view 已附加；
  Pipeline=Skia (Vulkan)，**Contexts: 0、GPU 内存 0**，全部计数器 0
  （Missed Vsync / Slow UI thread / Frame deadline missed 均为 0）。
- `V16_81_9e7z.log`（keytouch 新包 `2d8b617a…`）：`你好 TieDirect`、
  `format 1`、首帧已回；**`触摸按下` 17 次、`按键按下` 4 次——V16 触摸确认
  仍过**（格式改动 + 首帧恢复未破坏 V16；无 BACK 退出行，只认触摸与按键）。
- 用户口述：**WebView、stockview 还是黑屏**（stockview 为 D-INT-78 包
  `57d49df8…`，无 log，以用户口述为准）。

## 2. 机制结论：RGB_565 假设已死，断点在 NativeActivity 窗口本身

**结论：格式已是 1、buffer 已是 format 1，ViewRootImpl 仍 0 帧。问题不在
像素格式，在 NativeActivity 窗口自己的 ViewRootImpl 根本不产帧。**

排除链（每一项都有真机证据，不是推测）：

| # | 假设 | 证据 | 状态 |
|---|---|---|---|
| 1 | 黑帧盖住 | D-INT-75 决定性实验：去全部首帧仍黑 | 死 |
| 2 | WebView 特有 | stockview 纯 TextView 也黑 | 死 |
| 3 | TieDirect 运行时 | stock NDK 样例（无 TieDirect 代码）也黑 | 死 |
| 4 | RGB_565 格式 | D-INT-78：格式已是 1，buffer 已是 format 1，仍 0 帧 | 死 |
| 5 | View 未附加/不可见/无 surface | 探针全“好”；gfxinfo 9 view 已附加、visibility=0、surface buffer 已分配 | 死 |
| 6 | 主 Looper 被堵/饿死 | 两条独立证据：(a) WebView `onPageFinished` 在 UI 线程被正常投递并处理（18:46:48.415，event 10 分发）；(b) stock 样例的 `ANativeActivity_onCreate` 立即返回、根本不跑任何循环，仍 0 帧 | 死 |
| 7 | vsync 全局坏掉 | **overlay-demo 的悬浮窗能显示**：`WindowManager.addView` 的 TextView（同一进程、主线程、同一个 Choreographer）在同一台手机上正常出帧。Choreographer / vsync / RenderThread / SurfaceFlinger 在此进程里都是好的 | 死 |
| 8 | surface / BufferQueue 坏掉 | 原生红帧与原生首帧都能呈现；ViewRootImpl 的 BLAST surface 已分配到 buffer | 死（surface 能呈现，View 不产帧） |

剩下的唯一解释：**NativeActivity 窗口自己的 ViewRootImpl 从不发起一次
绘制**（Contexts: 0、未发任何绘制命令、全部 gfxinfo 计数器 0——不是
“画了但失败”，是“一次都没画”）。断点在框架对 NativeActivity 窗口的
处理内部，是窗口本身的属性，不是应用原生代码能控制的东西。原生侧所有
能动的旋钮都已试过且全无效：格式、首帧、WebView 软件层、强制
invalidate/requestLayout、探针。

### 关于 `探针 无焦点`（新变化，定性为时序抖动，与 0 帧无关）

- 探针跑在 `onPageFinished` 里，时间点是启动后约 130ms（窗口创建
  18:46:48.406–408，探针 18:46:48.415），此时窗口焦点未必已送达；
  上一轮同一探针是 `有焦点`——同一探针两轮结果不同，说明是时序，
  不是确定性状态。
- 3 秒后触摸事件已到泵，窗口实际获得了焦点与输入。
- 焦点不是首绘的前提条件：ViewRootImpl 在 resume 后即绘，与焦点无关。
  所以 `无焦点` 是噪音，不解释 0 帧。

### 为什么本轮改出探针包（对“不出探针包”判断的订正）

上一版这里写“不出探针包”，依据是 overlay 能出帧 ⇒ vsync 全局正常。
这个依据有漏洞，现订正：**overlay-demo 与 webview-demo 是两个进程，
且悬浮窗是普通 WindowManager 窗口（type 2038），不是 NativeActivity
自己的窗口。** overlay 能出帧只证明“普通窗口在这台手机上能画”，
不能证明“VSYNC 到达了 NativeActivity 窗口自己的 View/Choreographer”。
而 stockview 样例（无 TieDirect 代码、主 Looper 空闲）仍 0 帧，说明
“主 Looper 被堵”已死，但“VSYNC 未送达 NativeActivity 窗口”仍活着。
探针是区分这两者的唯一办法，故本轮改出探针包。

### 用户分析的落差：应有第一帧，实测 0 帧

用户贴的 NativeActivity / ViewRootImpl 说明（事件驱动模型）：
ViewRootImpl 本来就存在于 NativeActivity 里；invalidate /
requestLayout / 首次加 View 才会 scheduleTraversals，经 Choreographer
申请 VSYNC 后画第一帧；之后无变化就停，不持续产帧。**该模型预测
至少应有第一帧，但我们测到的是 0 帧**（两份 gfxinfo 都是
Total frames rendered: 0）。按这个落差收窄排查：

| # | 排查点 | 结论 |
|---|---|---|
| ① | DecorView 为空 | 排除（WebView 已加载内容、TextView 有字、9 个 view 已附加、有 render nodes） |
| ② | native 接管窗口 | 排除（D-INT-75 版 webview 完全不绘原生帧仍黑；stockview 不绘原生帧仍黑） |
| ③ | 没调 setContentView | 排除（演示与对照样例都调了，view 已附加） |
| ⑤ | 窗口未 relayout / Surface 无效 | 基本排除（surface 存在，gfxinfo 里 ViewRootImpl 的 BLAST buffer 已分配，格式 1） |
| ⑥ | 两条管线 | 只是背景（原生 ANativeWindow 管线与 View 管线并存，不解释 0 帧） |
| ④ | **主线程 Looper 没有正常驱动 Choreographer**（doFrame / performTraversals 无法执行） | **最可疑，探针验证** |

### D-INT-79 探针④（已出包，待真机）

探针挂在 webview-demo 的创建完毕里（loadUrl 之前，留足到网页加载
完毕的约 60ms 窗口），读数在网页加载完毕里打。新包 103,405 字节，
SHA `c72bf6b4…`，三重验证全过（构建自验通过、verify-apk PASS 12 行、
apksigner v2+v3 true；DEX 内含 `postOnAnimation` 引用）。

- `View.post(Runnable)`：只走主 Looper 消息队列。触发 ⇒ 主 Looper
  在泵消息；未触发 ⇒ 主 Looper 被堵。
- `View.postOnAnimation(Runnable)`：经 Choreographer 申请 VSYNC，
  下一帧才跑。触发 ⇒ VSYNC 到达主 Looper 的 Choreographer；未触发
  ⇒ VSYNC 未送达。
- 两者都用 @code 匿名 Runnable（code-a 已验证形态），run 里置
  #字段（`探针帧回调` / `探针主线程回调`），加载完毕里读并打
  `探针 帧回调触发/未触发`、`探针 主线程回调触发/未触发`。

判读：

| 帧回调 | 主线程回调 | 结论 |
|---|---|---|
| 触发 | 触发 | ④（全局 Looper/vsync 坏）排除；断点在 NativeActivity 窗口的 ViewRootImpl 绘制步骤（Choreographer 工作，但该窗口的 ViewRootImpl 不产帧） |
| 未触发 | 触发 | Looper 在泵、VSYNC 未送达 NativeActivity 窗口 ⇒ **④确认**（VSYNC 未送达形式） |
| 未触发 | 未触发 | 主 Looper 被堵（与 onPageFinished 已投递的证据矛盾，若出现须重新评估） |

（注：`postOnAnimation` 返回 void，`post` 返回 boolean——首版探针
曾把前者赋给 boolean 报 TD-F-302，已改裸调用；这是 @code 的一处
易错点，记在这里。）

## 3. 切换方案：载体改为 `android.app.Activity`

### 3.1 目标态

载体类 `TieDirectActivity` 的父类由 `android/app/NativeActivity` 改为
`android/app/Activity`。应用代码（Tiecode 源码、@code、事件、JS 桥、权限、
广播、TTS、悬浮窗、WebView 客户端）一律不动；动的只是载体与运行时如何
拿到窗口、输入与生命周期。

### 3.2 改动清单（按部位）

**（1）DEX 载体（`src/backend-dex/carrier_templates.cpp`）**

- `kActivitySuper`（:48，`"android/app/NativeActivity"`）改为
  `"android/app/Activity"`，置于每项目/每载体的开关之后（见 3.3），
  默认仍为 NativeActivity，直到 Activity 路径通过 W12。
- 生成的 `TieDirectActivity.onCreate` 须显式做两件事（现由
  NativeActivity 代劳）：`System.loadLibrary(<lib 名>)`，再调新增 native
  入口（如 `nativeOnActivityCreate(J)V`）。注意：走 `System.loadLibrary`
  时 **JNI_OnLoad 会被调用**（NativeActivity 的 `android_dlopen_ext`
  路径下从不调用，见 D-INT-41）；运行时已有 `JNI_OnLoad`
  （`td_runtime.c:1152`，只存 VM），显式初始化路径须与其保持幂等
  （D-INT-41 的注释已预见此情形）。
- 生成的生命周期覆写：onStart / onResume / onPause / onDestroy 转发
  给 native（新增 native 方法，如 `nativeOnStart` / `nativeOnDestroy`），
  取代现在的 ANativeActivity 回调。onCreate 里的 `super.onCreate` 今后
  解析到 `Activity.onCreate`——D-INT-55 的 `lifecycle_super_binary`
  （取载体实际 DEX 父类）须跟随新父类。
- 不变：onRequestPermissionsResult / onActivityResult 的转发（本就是
  Activity API）、JS 桥、WebView/TTS/悬浮窗客户端、广播接收器载体类。

**（2）后端（`src/backend-aarch64/aarch64_backend.cpp`）**

- `ANativeActivity_onCreate` 包装器（:415，导出符号）不再是入口。
  改为一个 JNI 入口（如 `Java_<包>_TieDirectActivity_nativeOnActivityCreate`
  或 RegisterNatives 注册的 `nativeOnCreate`），做相同的事：
  复位 `__td_created_dispatched` once-flag（D-INT-64，改为每生成
  onCreate 一次 = 每实例一次，保证不变）、分配首类实例、调 `__td_init`、
  创建完毕仍延迟到 onStart 分发（D-INT-59：onCreate 覆写体的字段写入
  须先于创建完毕可见；改为由生成的 Activity.onStart 转发触发，时序
  保证与现在相同）。
- `.data.rel.ro.tdinputcbs` 回调表（ANativeActivityCallbacks 接线）
  在 Activity 路径下废弃。

**（3）运行时（`src/runtime/td_runtime.c/h`）**

- 新增入口 `td_activity_init(jobject activity, JavaVM* vm)`（或
  `td_input_init` 的变体）：取 VM、填 JNI 缓存、RegisterNatives 注册
  载体 natives——**不再取 ANativeActivity\***（无 callbacks 结构、无
  +8 的 vm、无窗口、无输入队列）。`td_input_init` 保留给 NativeActivity
  路径，直到切换完成再删。
- 窗口：无原生窗口。`td_on_native_window_created` / 首帧绘制 /
  `setBuffersGeometry` 在 Activity 路径下成为死代码。纯原生演示
  （keytouch、greeting）靠 ANativeWindow 画像素，须换表面：生成的
  Activity 布局里放一个 SurfaceView，运行时经 `SurfaceHolder` 回调取
  Surface、`ANativeWindow_fromSurface` 后绘入。这是改动里最大的一块，
  也是主要风险，放到第二步做（见 3.3）。
- 输入：无 AInputQueue。输入改走 View 系统：生成的 Activity 覆写
  `dispatchTouchEvent` / `dispatchKeyEvent`（或内容 View 的监听器），
  转发给 native（新增 native 方法，复用 `td_on_input` 的分发逻辑，
  改喂 Java 的 MotionEvent/KeyEvent 对象而非 AInputEvent）。事件号
  （5 按键按下 / 6 按键抬起 / 7 触摸按下 / 8 触摸移动 / 9 触摸抬起）
  与分发表一律保留。BACK 处理（D-INT-64 的 `g_td_finished` +
  `ANativeActivity_finish`）改为经 JNI 调 `Activity.finish()`。
- 生命周期：onStart 转发 → `td_on_start_dispatch_created`（创建完毕，
  D-INT-59，逻辑不变）；onDestroy 转发 → 接收器注销（D-INT-47，逻辑
  不变）；二次进入复位（D-INT-64）移到新 native 入口（每生成 onCreate
  一次，保证与现在相同）。
- `td_activity_jobject()` 成为首要活动引用（现已返回载体实例；
  Activity 路径下由 JNI 入口的 jobject 设定，不再经
  ANativeActivity->clazz）。

**（4）清单（`src/manifest/manifest_gen.cpp:981-987`）**

- Activity 路径下去掉 `android.app.lib_name` meta-data（不再由
  NativeActivity 加载 .so，改由生成的 onCreate 里 `System.loadLibrary`）。
  Activity 声明（name、intent-filter、exported、configChanges）不变。
  .so 仍打进 lib/（打包不变）。

**（5）不动的部分**

- @code 的 DEX 发射、$code 方法、JS 桥、WebView/TTS/悬浮窗客户端、
  权限流（`requestPermissions` 本就是 Activity API）、广播接收器、
  multidex、资源/R、APK 签名与 `verify-apk`（V-S10 仍适用；注意
  `System.loadLibrary` 会调 `JNI_OnLoad`，.so 的 `JNI_OnLoad` 须存在
  且正确）。
- Tiecode 语言面（创建完毕等事件名与语义不变；只变分发触发点：
  由原生 onStart 回调改为生成的 Activity.onStart 转发）。

### 3.3 落地顺序（开关控制，分步走）

1. 加 `--carrier activity|native` 开关（默认 native），先只在
   webview-demo 上试点（即未过的 V8）。
2. V8 在 Activity 载体上通过 + V16（keytouch 仍走 native）与 V19
   （二次进入）在试点包上回归通过后，再迁移 View 型演示
   （tts、overlay、actresult、code-a、permission-demo）。
3. 纯原生演示（keytouch、greeting）等 SurfaceView 表面替换落地后再迁。
4. Activity 路径通过 W12 之前，NativeActivity 路径保留在树里；
   切换轮不删原生路径。

### 3.4 风险

- 纯原生演示的 SurfaceView 表面替换是最大风险，单独立项、第二步做。
- 输入路径改动（Java 分发 vs 原生队列）：事件号与分发表须保留，
  延迟须真机重验（V16）。
- 生命周期时序（Activity.onCreate → loadLibrary → native 初始化的
  顺序；D-INT-59 的 onStart 分发须真机重验）。
- 二次进入复位（D-INT-64）须在新入口上重验（V19）。
- JNI_OnLoad 今后会跑（System.loadLibrary），须与显式初始化路径幂等。
- 载体 `super.onCreate` 的解析（D-INT-55）须跟随新父类。

### 3.5 回退

开关控制；NativeActivity 载体在 Activity 载体通过 V8 + V16/V19 回归
之前仍为默认。切换轮不删原生路径，出问题改回开关即回退。

### 3.6 为什么换载体能解决④（按探针结果分两种）

正常 Activity 的主线程 Looper / Choreographer 路径是 Android 的标准
路径：Activity 的窗口经 `Activity.attach` → `WindowManager.addView`
建 ViewRootImpl，`setContentView` 触发 scheduleTraversals，
Choreographer 在主 Looper 上收 VSYNC 后驱动 doFrame /
performTraversals 产帧。这条路在这台手机上是通的——证据是 overlay
悬浮窗（普通 WindowManager 窗口）与手机上所有普通应用都能出帧。
换载体就是把应用的窗口从“NativeActivity 自己的窗口”（其
ViewRootImpl 从不产帧）换成这种标准窗口，从而回到通的路径上。

- 若探针确认④（VSYNC 未送达）：NativeActivity 窗口的 Choreographer
  回调拿不到 VSYNC；换成标准 Activity 窗口后，ViewRootImpl 走正常
  的窗口附加与 VSYNC 订阅，帧回调恢复。
- 若探针排除④（帧回调触发，Choreographer 工作）：断点在
  NativeActivity 窗口的 ViewRootImpl 绘制步骤本身；换载体同样解决，
  因为标准 Activity 窗口的 ViewRootImpl 不受该窗口属性的影响，照常
  绘制。

两种结果修法相同（换载体），区别只在根因表述：前者是“VSYNC 未送达
NativeActivity 窗口”，后者是“NativeActivity 窗口的 ViewRootImpl 不
产帧”。探针定性后，把对应的一句写进 W12 清单与本节。

### 3.7 验收

- V8 在 Activity 载体上通过（屏幕出现两行字，仍以屏幕为准）；
- V16（触摸）、V19（二次进入 + BACK）回归通过；
- 全量套件只涨不掉。
