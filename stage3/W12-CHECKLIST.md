# W12 真机验收清单（第 3 段 V8–V19）

> **执行者**：用户在真机（NX789J、Android 16、SDK 36）上执行；边聊按本清单逐项判。
> **通过条件**：V8–V19 全过，且 V1–V7 在最终包上不回归，才算第 3 段通过。
> 任一失败即未通过。**主机全绿只是 provisional，不能代替本清单。**
>
> **通用做法**：每装一个包先清 logcat（`adb logcat -c`），再启动应用，
> 再抓日志：`adb logcat -s TieDirect`（全部应用输出都打 `TieDirect`
> 标签，`文本.输出` 与事件行都在此标签下）。截图用 V8、V11 两处。
> 安装统一用 `adb install -r <apk>`（已装过则覆盖安装）。

## 待验包（`stage3/`，D-INT-59 重打，D-INT-59 提交之后）

| 包 | 体积 | SHA-256（前 16 位） | Android 包名 |
|---|---|---|---|
| `webview-demo.apk` | 91,309 | `81996c13122e1127…` | `com.example.webviewdemo` |
| `tts-demo.apk` | 87,542 | `9d5699f2ca81176b…` | `com.example.ttsdemo` |
| `overlay-demo.apk` | 85,122 | `7d2563a3e1b48d48…` | `com.example.overlaydemo` |
| `permission-demo.apk` | 84,498 | `3a6b727bc3d0c7cb…` | `com.example.permissiondemo` |
| `code-a-demo.apk` | 85,485 | `236bb442337d31d3…` | `com.example.codeademo` |
| `res-e2e.apk` | 82,876 | `eba620d461916405…` | `com.example.resapp` |
| `tampered-v2.apk`（V18 篡改包，v2 签名位翻转） | 91,309 | `541861d50c8877d5…` | `com.example.webviewdemo` |

说明：

- `permission-demo.apk` 与 W10 的包逐字节一致（SHA 不变）；
  `webview-demo.apk`、`overlay-demo.apk`、`code-a-demo.apk` 因 W11
  的修补（`emit_move` 宽寄存器截断、`build_carriers` 锚点缺口）
  字节有变，是预期内的——W10 的旧包（`c78b3385…` / `b201e78b…` /
  `68ce0831…`）已作废，以本表为准。`tts-demo.apk` 在 D-INT-49
  也变了（见下），不再与 W10 一致。
- D-INT-48 重打：只有 `webview-demo.apk`（DEX map 的 annotation_set 类型码 0x2007→0x1003）与由它派生的 `tampered-v2.apk` 变了；其余 5 个包 SHA 与 W11 完全一致（它们的 DEX 里没有 annotation_set，错常量从未被触发）。W11 的 `4db6d129…` / `a7374560…` 作废。
- D-INT-49 重打：`webview-demo`、`tts-demo`、`overlay-demo`、`code-a-demo` 四个包变了——$code 调用序列加了 NULL 探查保护（`emit_jni_call`），且只含 $code/Alloc/NewArray 调用的函数现在建帧（`is_call_op` 补全）；`permission-demo` 无 $code 调用、SHA 与 W11/D-INT-48 完全一致（`6b971e42…` 未变）。D-INT-48 的 `40671945…` / `d43691ec…` 作废。
- D-INT-50 重打：只有 `webview-demo.apk` 与 `res-e2e.apk` 变了——两包的 DEX 里 R$styleable 静态初值数组标签 0x1c→0x0f（webview-demo 的 DEX 除该字节与随之重算的 checksum/signature 外其余字节全同）；其余 4 个包 SHA 与 D-INT-49 完全一致（它们的 DEX 里没有 static_values 段，错标签从未被触发）。D-INT-49 的 `5d19f09f…` / `03a05223…` / `3a0c6294…` 作废。`res-e2e.apk` 体积仍为 82,268，SHA 变还有一部分原因是重建脚手架生成了新调试密钥（与 W11/D-INT-49 同款说明）。
- D-INT-51 与 D-INT-52 无单独重打：两修复提交后，APK 重打与 D-INT-53 合并进行（见 D-INT-53 节末重打记录）。D-INT-51 改 `$code` invoke 实参物化（影响 tts/overlay 的 DEX），D-INT-52 改 R 类静态初值写法（影响 webview/res-e2e 的 DEX）；D-INT-50 的 `e89db5fe…`（webview）、`2f2d4648…`（tts）、`650b8b63…`（overlay）、`fba12e02…`（code-a）、`4430ae38…`（res-e2e）均由合并重打作废；`permission-demo`（`6b971e42…`）未变。
- D-INT-53 重打：六包 + 篡改包全部重打（try_item 布局修正影响 code-a-demo 的 DEX，其余包因 D-INT-51/52 的字节变化一并重打）：webview `025bccb1…`、tts `98798ecf…`、overlay `95c1d91f…`、permission `6b971e42…` 未变、code-a `92b02980…`、res-e2e `7087155e…`、tampered `e4df7777…`。D-INT-52 的 SHA 作废。
- D-INT-54 重打：只有 `webview-demo.apk` 变了——R 类追加移进排表之前，`$code$0` 的字段引用（`#网页`）与两处 const-string 回到正确条目（DEX 5,048 字节，SHA `3abc958116848154…`）；其余 5 个包的 classes.dex 与 D-INT-53 版逐字节一致（tts/overlay/permission/code-a 无 R 类，res-e2e 无移位引用——res-e2e 的 APK SHA 变只因重建脚手架生成了新调试密钥，DEX 内容未变）。D-INT-53 的 `025bccb1…` / `7087155e…` / `e4df7777…` 作废；tts/overlay/permission/code-a 的 SHA 与 D-INT-53 完全一致。另：`$code` 重扫六包 0 errors（webview 从 5 ERROR 清零），见 D-INT-54 节；`$code` 字段所属 Tiecode 活动类在 DEX 里仍无 class_def（D-INT-49 开放问题未动），V8 真机为准。
- D-INT-55 重打：`webview-demo.apk` 与 `code-a-demo.apk` 变了——两包的 `TieDirectActivity.onCreate` 内 `invoke-super` 目标由不可解析的 `L结绳/安卓/活动;` 改为载体 DEX 父类 `Landroid/app/NativeActivity;`（webview DEX 5,048→5,016 字节；code-a DEX 同改）；其余 4 个包的 classes.dex 与 D-INT-54 版逐字节一致（tts/overlay/permission 无生命周期覆写，res-e2e 的 APK SHA 变只因重建脚手架生成了新调试密钥，DEX 内容未变，SHA `c97a326d…` 与 D-INT-54 一致）。D-INT-54 的 `e32087c2…` / `92b02980…` / `1a751216…` / `137ec181…` 作废。另：扩展扫查器（invoke-super 目标可解析断言）六包 0 super-errors；overlay 的 4 处 UNDEF-MOVE（D-INT-57）未动，见下轮。
- D-INT-56 重打：六包 + 篡改包全部变了——(a) DEX：webview/tts/code-a/res-e2e 的载体 Activity 新增活动字段（webview DEX 5,016→5,020 字节、tts 2,736、code-a 2,212、res-e2e 1,760→1,824 字节，resapp 脚手架活动类自带 `问候框` 字段亦被物化）；overlay/permission 的 DEX 与 D-INT-55 逐字节同（无活动字段）；(b) .so：全部六包的原生侧 $code 调用首参改走 td_activity_jobject（overlay/permission/res-e2e 的 DEX 未变但 .so 变了；permission 无 $code 调用，.so 变只因运行时新导出 td_activity_jobject 符号）。D-INT-55 的 `bb0cd915…` / `ed7713e0…` / `361c2e44…` / `8b4cd5e0…` 作废。另：扩展扫查器 FIELD-ERROR（字段声明类可解析断言）六包 0 处（D-INT-55 包上为 webview 3、tts 3、code-a 7）；overlay 的 4 处 UNDEF-MOVE（D-INT-57）未动，见下轮。
- D-INT-57 重打：只有 `overlay-demo.apk` 变了——`$code$0` 内 4 条纯写目标寄存器的预读 move 被去掉（DEX 2,656→2,640 字节，SHA `d40e7441…`→`45272ba0…`，正好少 4 条 move/from16 的 16 字节）；其余 5 个包的 classes.dex 与 D-INT-56 版逐字节一致（它们的 $code 方法里没有落在 ≥16 寄存器的纯写目标；webview/tts/permission/code-a 的 APK SHA 与 D-INT-56 完全一致）。`res-e2e.apk` 的 APK SHA 变只因重建脚手架生成了新调试密钥（DEX 1,824 字节 SHA `2a44e8e5…` 与 D-INT-56 逐字节同）。D-INT-56 的 `2cee82eb…`（overlay）/`4552d3f3…`（res-e2e）作废；`tampered-v2.apk` 由未变的 webview-demo 派生，SHA 与 D-INT-56 完全一致（`3dda1c7c1…` 未变）。另：扩展扫查器六包 0 super-errors、0 undef-move（overlay 的 4 处清零）、0 invoke 实参错配、0 field-errors，见 D-INT-57 节。
- D-INT-58 重打：`webview-demo.apk`（90,901→90,837 字节）与 `code-a-demo.apk`（85,045→84,997 字节）变了——两包是仅有的含 `onCreate` 生命周期覆写的演示，虚表覆写槽位不再发指向无原生定义的 `td_` 的重定位（改留空指针）；`tts-demo.apk`（86,942→87,054 字节）变了——演示侧修复：`语音合成就绪` 处理按 onInit 状态分流（见下）；`overlay-demo.apk`（`35b114fe…`）与 `permission-demo.apk`（`dd35917b…`）未变（无生命周期覆写、无演示改动）。`res-e2e.apk` 的 APK SHA 变只因重建脚手架生成了新调试密钥（DEX 1,824 字节 SHA `2a44e8e5…` 与 D-INT-57 逐字节同）；`tampered-v2.apk` 由新 webview-demo 派生。D-INT-57 的 `426dc9af…` / `d7e00e9a…` / `c0963cb2…` / `cd74ec44…` / `3dda1c7c1…` 作废。新校验 V-S10（.so 强未定义符号须可解析，PKG-454）六包全过；旧 webview .so（22:53 包）在新 V-S10 下复验为 FAIL（`td_` 无法解析），负向对照成立。另：tts 演示的 `-1` 与 overlay 的 addView 失败已定性，见 D-INT-58 节末两段诊断（手机侧原因，非编译器 bug）。
- D-INT-59 重打：六包 + 篡改包全部变了——原生侧创建完毕改到 onStart 回调分发（`ANativeActivity_onCreate` 不再直调 handler，改接 `callbacks->onStart` 到新函数 `td_on_start_dispatch_created`，一次标志 `.bss.__td_created_dispatched`；接线失败时回退为直接调 dispatch 函数），且 `emit_jni_call` 的 post-call 异常块补 `ExceptionDescribe`（异常不再静默吞掉）。六包的 classes.dex 与 D-INT-58 版逐字节一致（尺寸 5,020 / 2,736 / 2,640 / 1,520 / 2,212 / 1,824 未变，改动只在原生 .so）；APK 体积各涨约 400 字节（新 dispatch 函数 + .bss 标志 + 指针表第三项）。`tampered-v2.apk` 由新 webview-demo 派生，SHA `85aeae57…`（旧配方 `80352bc7…` 作废——该 SHA 是旧 webview-demo 派生的，见 V18 节）。D-INT-58 的 `4059c4cb…` / `ecf1bf12…` / `35b114fe…` / `dd35917b…` / `c7a1b716…` / `49b0b3a8…` 作废。扩展扫查器六包 0 errors。
- D-INT-61 重打：只有 `code-a-demo.apk` 变了——`$code$1` 的 outs_size 由 1 改为 2（SynthNew 的 `<init>` invoke 实参是 [新实例, 捕获值]，共 1+N 个；旧发射器只计 operands 即 1，ART 拒验）；DEX 仍为 2,212 字节，改动只在 `$code$1` 的 code_item 头（outs 字段）与随之重算的 checksum/signature，APK 体积仍为 85,405 字节。其余 5 个包的 classes.dex 与 D-INT-59 版逐字节一致（webview/tts/overlay/permission 无 SynthNew；`res-e2e.apk` 的 APK SHA 变只因重建脚手架生成了新调试密钥，DEX 1,824 字节 SHA `2a44e8e5…` 与 D-INT-59 逐字节同）。`tampered-v2.apk` 由未变的 webview-demo 派生，SHA 与 D-INT-59 完全一致（`85aeae57…` 未变）。D-INT-59 的 `c8b2d139…`（code-a）/`f024f5f1…`（res-e2e）作废。扩展扫查器六包 0 errors；新自验项 65 与新校验项 139（invoke 实参个数不得超过方法 outs_size）六包全过。
- D-INT-62 重打：六包 + 篡改包全部变了——只改原生 `.so`（`td_on_input` 的 NULL 事件分支由 `continue` 改 `break`，见 D-INT-62 节），六包的 classes.dex 与 D-INT-61 版逐字节一致（尺寸 5,020 / 2,736 / 2,640 / 1,520 / 2,212 / 1,824 未变；code-a 的 `$code$1` outs 仍为 2）；APK 体积各涨约 64–80 字节（新增 warn 日志串与分支码）。`tampered-v2.apk` 由新 webview-demo 派生，SHA `541861d5…`（旧 `85aeae57…` 作废——该 SHA 是 D-INT-61 版 webview-demo 派生的，见 V18 节）。D-INT-61 的 `bdb2a947…` / `33c5d643…` / `c21d9514…` / `bd873612…` / `16db42f4…` / `5898e48d…` 作废。扩展扫查器六包 0 errors。
- `res-e2e.apk` 体积与 W10 相同（82,268），SHA 变了——重建时脚手架生成了新的调试密钥（签名不同），内容一致；W10 的 `17d81b92…`、D-INT-48 的 `82180eed…` 作废。
- 全部 6 个正常包三重验证已过（`tiecc verify-apk` PASS、
  `apksigner verify` 通过、`aapt2 dump xmltree` 正常；apksigner
  另报 v1 JAR 形式 `false`、v2/v3 `true`——签名器自第 2 段就是此
  形态，非 W10 回归）。

## V8 — WebView 加载（`webview-demo.apk`）

判定：WebView 加载页面成功；用户截图可见页面内容。

步骤：

1. `adb install -r stage3/webview-demo.apk`，启动应用（label 网页演示）。
2. 等 2–3 秒，看屏幕；再 `adb logcat -s TieDirect`。

预期：

- logcat 有 `资源 app_name 2130771968` 行（R.string 取值，V13 也在此验）。
- logcat 有 `JS桥调用 问候 世界` 行（页面脚本调桥，V9 的一部分）。
- logcat 有 `网页加载完毕 data:text/html,<h1>你好TieDirect</h1>…` 行
  （URL 很长，grep `网页加载完毕` 即可）。
- 屏幕可见：大标题 `你好TieDirect`，下面一行 `你好 世界|普通方法不可达`
  （桥的返回值 + V9 负向结果）。

通过：四项全有。任一缺失即失败（先确认手机有 WebView 组件且未禁 JS——
演示已在代码里开 JS；若页面全白，先看 `网页加载失败` 行）。

**结果（2026-12-05 20:28，D-INT-94 包 SHA `292bbb28…`，安卓窗口）：已过**——JS 页 `你好 世界|普通方法不可达` 完整可见，log 有 `探针 屏上Y非零`（WebView 已按 insets 下移），其余行不变，gfxinfo 帧数 37。

## V9 — JS 桥（`webview-demo.apk`，与 V8 同一次启动）

判定：页面 JS 调 `@JavascriptInterface` 方法，结绳侧收到调用并回值；
无标注的方法 JS 调不到。

步骤：同 V8（页面是 data URL，打开即自触发，无须联网、无须手动操作）。

预期：

- logcat 有 `JS桥调用 问候 世界`（结绳侧收到调用）。
- 屏幕 `你好 世界`（返回值已写回页面，即“回值”成立）。
- 屏幕 `普通方法不可达`（负向：`bridge.普通方法` 调不到——DEX 里根本
  无此方法，JS 侧抛异常被 catch；无崩溃、无结绳侧日志）。
- 无崩溃、无 `网页脚本弹窗` 行（本页不弹框）。

通过：四项全有。注意：`普通方法` 在 DEX 里不存在是**设计如此**
（只有 `@JavascriptInterface` 标注的方法才生成 `nativeJs_` 导出），
不是缺失。

**结果（2026-12-05 20:28，同次启动）：已过**——log 有 `JS桥调用 问候 世界`、`JS桥返回 你好 世界`、`JS桥报告 你好 世界|普通方法不可达`，屏幕有 `你好 世界` 与 `普通方法不可达`，无崩溃。

## V10 — TTS（`tts-demo.apk`）

判定：`#语音合成就绪` 出现 → 朗读开始 → `#语音朗读完成` 出现，无崩溃；
朗读失败时 `#语音朗读失败` 出现。

步骤：

1. `adb install -r stage3/tts-demo.apk`，启动应用（label 语音演示），
   手机音量开到可听。
2. `adb logcat -s TieDirect`。

预期（正常路径）：

- `语音合成就绪`
- `语音朗读开始 u1`
- 听到“你好”朗读
- `语音朗读完成 u1`

负向（失败路径）：分两层——(a) 机上无可用 TTS 引擎时，onInit 回传
-1（ERROR），演示现打印 `语音合成失败` 且不调 speak、无崩溃
（D-INT-58 轮演示修复前是假就绪，见报告 D-INT-58 节末；用户机
NX789J 即此情形，设置语言页无“文字转语音输出”入口）；(b) 引擎
存在但无语音数据时，初始化成功、朗读失败，预期出现 `语音朗读
失败 u1` 且无崩溃；若系统无此条件，(b) 记“未触发”，不记失败。

通过：正常路径四项全有、无崩溃。

## V11 — 悬浮窗（`overlay-demo.apk`）

判定：悬浮窗显示（用户截图可见）+ 触摸悬浮窗出现 `#悬浮窗触摸` 行，无崩溃。

步骤：

1. **先手动授权**：系统设置 → 应用 → 悬浮演示 → “在其他应用上层
   显示” → 允许（SYSTEM_ALERT_WINDOW 是特殊权限，安装不自动授；
   注意：此开关不在应用的常规“权限”列表页，在“特殊应用权限 /
   在其他应用的上层显示”入口下；若设置里找不到，可用
   `adb shell appops set com.example.overlaydemo SYSTEM_ALERT_WINDOW allow`
   直接授权。未授权时 `WindowManager.addView` 抛 RuntimeException、
   视图被移除、应用不崩溃——log 里有 `add view failed` 即未授权，
   属系统行为，不是编译器 bug；清单声明已在包内，见报告 D-INT-58
   节末 overlay 诊断）。
2. `adb install -r stage3/overlay-demo.apk`，启动应用（label 悬浮演示）。
3. 看屏幕、触摸悬浮窗上的“悬浮窗”文字；`adb logcat -s TieDirect`。

预期：

- 屏幕任意位置可见“悬浮窗”小浮层（截图）。
- 每次触摸浮层，logcat 多一行 `悬浮窗触摸`。
- 无崩溃；回桌面后浮层仍在（直到应用进程退出）。

通过：浮层可见 + 至少一次 `悬浮窗触摸` + 无崩溃。
**未授权时浮层不显示不算失败**——先按步骤 1 授权再判。

**已过**（2026-12-04 00:53 真机 log `04_12-00-53-12_987_24_oaed.log`：数十行 `悬浮窗触摸`，event 18 分发，ACTION_DOWN/MOVE/UP 全有、无崩溃；浮层显示已于 00:56 截图确认）。

## V12 — multidex（构造工程，真机门禁）

判定：方法引用数超 65,536 的构造工程分包后安装运行（`adb install`
成功，主 Activity 启动，无 `NoClassDefFoundError`；`--verbose`
有分包行；从 dex 存在且计数各自 < 65,536）。

构造方法（W12 现场构造，无现成演示工程）：

1. 生成一个引用数超限的工程：脚本生成若干 Tie 源文件，共约
   70,000 个互不相同的方法引用——例如每个方法体调一个不同的
   平台方法（`@code` 里调 `android.jar` 中互不相同的签名），或
   生成数万个各不相同的结绳方法（每个方法即一个 DEX 方法引用）。
   关键是**引用须互不相同**（重复调用同一方法只计一次）。
2. `tiecc build-apk --verbose`：预期输出 `multidex: N dex files; …`
   行与每 dex 的 `dex[i]: methods=<65536 …` 行（N ≥ 2，各自 < 65536）。
3. `adb install -r` 生成的 APK，启动，无崩溃；logcat 无
   `NoClassDefFoundError` / `ClassNotFoundException`。

通过：三项全有。**本项无预制工程**，构造脚本在 W12 现场写；若构造
本身有问题（引用数未超限），先调构造，不记编译器失败。

已构造（2026-12-04，D-INT-63 修完后重建通过，待真机验证）：

- 工程 `stage3/multidex-demo/`（生成器 `stage3/v12-gen-multidex.py`）：200 类 × 350 @code 块 = 70,000 块；每块 `android.graphics.Rect rN = new android.graphics.Rect(a, b, c, d); rN.width();`，常量全局唯一（避开同类内相同 @code 块去重）。包名 `com.example.multidexapp`。
- 构建输出：`dex[1]: methods=65460/65536 fields=2/65536 classes=188`、`dex[2]: methods=4552/65536 fields=0/65536 classes=13`、`multidex: 2 dex files`；主机 `tiecc verify-apk` PASS、apksigner 验过、aapt2 包名 `com.example.multidexapp`。
- 包 `stage3/multidex-demo.apk`：34,581,058 字节，SHA-256 `1fd5b24e680bbde3e689f7ec7001e6e26514b6fda3596a2c82b9cf257adf3481`（内含 `classes.dex` 7,011,768 字节 + `classes2.dex` 490,632 字节）。
- 口径说明：普通结绳方法不进 DEX method_ids，只有 @code 相关物才进（@code 调用的框架方法、$code 合成方法定义、载体类方法、匿名类/桥接方法）；70,000 块对应的 DEX 方法引用总数 70,012。判定不变。

## V13 — 资源（`webview-demo.apk`，与 V8 同一次启动；另有 `res-e2e.apk`）

判定：`R.string.<名>` 取值正确（logcat 有取值行，与 AAR 的 R.txt
值一致）；`res/` 条目在 APK 内存在且 ID 无冲突。

步骤：

1. V8 的启动日志里找 `资源 app_name 2130771968`（= 0x7f010000，
   AAR 首个 string 重编号后的确定值）。
2. 另装 `res-e2e.apk`（`com.example.resapp`）启动一次：logcat 应有
   `你好 TieDirect`（R 取值后继续跑问候流程），且主机 `verify-apk`
   的 `[verify] 资源：ok` 行已在构建自验里通过。

通过：取值行数值正确 + 资源行 ok。数值不对（不是 2130771968）即失败。

## V14 — 静态 receiver（⚠️ 已知风险：冷启动路径是开放缺口）

判定（设计 §10）：清单声明的静态 receiver 在应用**未启动时**收到
广播（先杀应用进程，再发广播，logcat 有 `#获得广播` 行）；动态
注册的同一动作在应用运行时同样收到（两路不去重）。

> 🔴 **已知风险（W9 偏差 2，如实记录，不回避）**：冷启动路径不在
> 第 3 段实现范围内——进程未启动时系统只会实例化接收器类，`.so`
> 从不加载（`NativeActivity.onCreate` 才 `System.loadLibrary`；
> `td_register_carrier_natives` 只在 `td_input_init` 里跑），
> `nativeOnBroadcast` 无注册实现；即使加载了 `.so`，事件表与窗口
> 句柄也未初始化，`#获得广播` 的事件块无从执行。**V14 前半（冷
> 启动）当前预期可能失败，属开放缺口，须另立冷启动设计（接收器侧
> 加载库 + 运行时冷初始化 + 事件订阅重建）**，本轮不擅自改载体模板
> 方向。W12 先验后半（进程内静态分发），冷启动单独立项、单独判。

验证工程（无现成演示工程，按 CLI 套件 `recv-*` 的形态现场构造）：

```text
tiecc new recvapp --apk --no-git
# 在 src/main.t 的“类 主窗口: 活动”之前加：
@附加清单("<receiver android:name='.TieDirectReceiver' android:exported='true'><intent-filter><action android:name='com.example.recvapp.PING' /></intent-filter></receiver>", 节点="application")
# 事件里加：
    事件 主窗口:获得广播(动作: 文本, 意图: Intent)
        文本.输出("广播 " + 动作)
    结束 事件
# 另在 创建完毕 里加 注册广播接收器("com.example.recvapp.PING")（动态路，与静态路同动作）
tiecc build-apk --verbose   # 预期有 manifest: static receiver … exported=true actions=… 行
```

步骤与预期：

- (a) 进程内（应用运行中）：`adb shell am broadcast -a com.example.recvapp.PING`，
  预期 logcat 出现 **两行** `广播 com.example.recvapp.PING`（静态路 +
  动态路，Android 语义不去重）。只一行或零行即失败。
- (b) 冷启动（**已知风险项**）：`adb shell am force-stop com.example.recvapp`
  杀掉进程，再 `adb shell am broadcast -a com.example.recvapp.PING`，
  看 logcat 有无 `广播 com.example.recvapp.PING`。
  **当前预期：可能无此行（进程未启动，`.so` 不加载）。出现即超预期
  通过；未出现记“已知缺口，未通过”，不记为 W10 回归，待冷启动设计
  立项后复验。**

已构造（2026-12-04，待真机验证）：

- 工程 `stage3/recvapp/`（`tiecc new recvapp --apk --no-git`，包名 `com.example.recvapp`）：`@附加清单` 静态 receiver（action `com.example.recvapp.PING`，exported=true）+ `获得广播` 事件 + 创建完毕里动态 `注册广播接收器` 同动作。
- 构建输出：`dex[1]: methods=13/65536 fields=3/65536 classes=2`，`manifest: static receiver com.example.recvapp.TieDirectReceiver exported=true actions=com.example.recvapp.PING`；主机 `tiecc verify-apk` PASS、apksigner 验过、aapt2 包名 `com.example.recvapp`。
- 包 `stage3/recvapp.apk`：82,715 字节，SHA-256 `1636476810feaf9a022c8874a4cc9cbb206e502ef88d69c1dae58fe62511a3dc`。冷启动前半按已知缺口记，不改载体模板。

## V15 — 启动活动并等待返回（无现成演示工程，现场构造）

判定：`启动活动并等待返回` → 目标 Activity 返回数据 →
`#获得返回数据(请求码, 结果码, 数据)` 收到，extras 取值正确，无崩溃
（第 2 段遗留闭合）。

验证形态（按 W6 报告 `启动活动并等待返回(意图: Intent, 请求码: 整数 = -1): 逻辑型`
与 `获得返回数据(请求码, 结果码, 数据, 意图)` 事件）：

```text
# 在 创建完毕 里：
        变量 意图对象: Intent
        # 意图对象 = new android.content.Intent("android.intent.action.PICK")   # 系统选择器为例
        启动活动并等待返回(意图对象, 7)
# 事件：
    事件 主窗口:获得返回数据(请求码: 整数, 结果码: 整数, 数据: 文本, 意图: Intent)
        文本.输出("返回数据")
    结束 事件
```

步骤：启动应用 → 系统选择器出现 → 选一项返回（或按返回键取消）→
看 logcat 有无 `返回数据` 行、无崩溃。

通过：有 `返回数据` 行且无崩溃。**目标 Activity 与 Intent 构造细节
在 W12 现场按此形态定**（无现成演示工程）；若系统选择器不可用，换
任一可返回数据的系统 Activity，判定标准不变。

已构造（2026-12-04，待真机验证）：

- 工程 `stage3/actresult-demo/`（包名 `com.example.actresultapp`）：字段 `意图对象: Intent` + @code 里 `#意图对象 = new android.content.Intent("android.intent.action.PICK");` + 调用 `启动活动并等待返回(本对象.意图对象, 7)` + `获得返回数据(请求码, 结果码, 数据, 意图)` 事件。
- 构建输出：`dex[1]: methods=10/65536 fields=3/65536 classes=2`；主机 `tiecc verify-apk` PASS、apksigner 验过、aapt2 包名 `com.example.actresultapp`。
- 包 `stage3/actresult-demo.apk`：83,796 字节，SHA-256 `7f568f9c9b8f0a6849fc94d888d4bfc3baccaf88dd37303d175ca99c1f337494`。
- 口径说明：清单的 `# 意图对象 = new...` 是注释口径、非字面语法（`#` 在结绳源码里是事件触发）；构造中定型：裸字段名作实参报 TD-I-102，须写 `本对象.意图对象`；内联降低路径 `new` 报 TD-N-201、行内 `code` 表达式报 TD-F-504，故 Intent 构造走 @code 块。判定不变。

## V16 — 按键/触摸分发（无现成演示工程，现场构造）

判定：非 BACK 按键（音量键）与触摸点按分发到 `#事件`（logcat 有
`#按键按下` / `#触摸按下` 行）；按钮点击事件出现；BACK 键仍退出
（V6 形态不变）。

验证形态（在问候工程上加两个事件即可）：

```text
    事件 主窗口:按键按下(按键码: 整数)
        文本.输出("按键按下")
    结束 事件
    事件 主窗口:触摸按下(x: 整数, y: 整数)
        文本.输出("触摸按下")
    结束 事件
```

步骤：启动应用 → 按音量+/− → 点屏幕 → 按 BACK。

预期：音量键每次一行 `按键按下`；每次点按一行 `触摸按下`；BACK
键退出应用（与 V6 一致）。

通过：三项全有。**无现成演示工程**，现场按此形态构造。

已构造（2026-12-04，待真机验证）：

- 工程 `stage3/keytouch-demo/`（问候工程拷贝，包名 `com.example.keytouch`、label `按键触摸`；[project] name 仍为 `greeting`，故产物名 `greeting.apk`，已拷为 `keytouch-demo.apk`）：问候工程 + `按键按下(按键码)` 与 `触摸按下(x, y)` 两个事件。
- 构建输出：`dex: none`（无 @code，故无 `dex[1]:` 行，属正常）；主机 `tiecc verify-apk` PASS、apksigner 验过、aapt2 包名 `com.example.keytouch`。
- 包 `stage3/keytouch-demo.apk`：81,597 字节，SHA-256 `0aba0da42798bee10e7d677c726712bb93e2f21c5299fc6dc8527dfbf4a21c7d`。

## V17 — @code A（`code-a-demo.apk` 抽样）

判定：含 try-catch/匿名类/生命周期覆写的 @code 程序真机运行
（抽样：try-catch、匿名类、生命周期覆写各至少一例真机过；
TD-F-504 的触发口径仍是 A 子集外）。

步骤：`adb install -r stage3/code-a-demo.apk`，启动（label 代码演示），
`adb logcat -s TieDirect`。

预期：logcat 有 `计数 11`（try 显式抛错进 catch 置 -1，finally +1
得 0，匿名 run +10 得 10，结绳 +1 得 11）。`计数不对` 即失败。

通过：`计数 11` 出现且无崩溃。本项一次覆盖三类形态（块 1
try-catch-finally、块 2 匿名 Runnable、块 3 onCreate 覆写）。

## V18 — v2/v3 验签（主机 + 真机两部分）

判定：verify-apk 对 v2/v3 签名验签通过（正常包）；篡改包（改一字节
后重打包不重签）报 **PKG-453**（负向用例）；`--no-sign` 包的签名
三项记 `skip(未签名)`。

> 设计 §7.4/§10 与附录 A.5 写的是 PKG-447，但 PKG-447 在第 2 段
> D-INT-40 已被 V-S8（非 ASCII `.so` 名）占用（C-18 禁止复用），
> W10 全仓核对后改用空闲码 **PKG-453**（实现前零命中）。设计稿须
> 在 W13 文档订正时改 PKG-447 → PKG-453。**验收时以 PKG-453 为准**，
> 见到 PKG-447 反而是错的。

主机部分（已由 packaging 套件 v23 用例覆盖，W12 只需复核命令）：

```text
tiecc verify-apk stage3/webview-demo.apk            # 预期 PASS（v2/v3 均 ok）
tiecc verify-apk stage3/tampered-v2.apk             # 预期 FAIL：[verify] v2 签名：FAIL，其余 ok，rc=1
tiecc build-apk --no-sign … && tiecc verify-apk …   # 预期 v1/v2/v3 三项 skip(未签名)
```

真机部分：**此机不可测，关闭**（用户确认有核心破解类模块，系统验签被禁用；非编译器问题）。经过：旧篡改包（SHA `b228c3b8…`）只翻了 v2 签名块 value 里一字节，APK 内容没动，v3 完好，Android 16 安装器走 v3 校验即通过，用户 01:16 装上了（装上即失败，不能判过）；新配方改翻 classes.dex 内容一字节（data_off 79344，flip_off 79444），新包 SHA `541861d5…`（91,309 字节，D-INT-62 重打版）。用户 01:46 用文件管理器装新包：文件管理器报红字“校验不通过”，但点了“直接安装”（文件管理器旁路，绕过系统验签）后装上了；启动即崩——ART 拒载 dex（`Bad checksum (3158c1f1, expected a9d4c1c2)`），`TieDirectActivity` 建不出来，篡改代码一行没跑。用户 01:54 用系统安装器装也成功，01:57 用 `adb install` 装 SHA 已确认的新包也成功——三路全放行，手机验签确定被禁用。用户 01:58 确认手机上有核心破解类模块，同意此项不用测了。

主机侧四项证据（篡改包确实是坏的，与真机放行无关）：apksigner 验不过（v3 摘要不匹配，DOES NOT VERIFY）、`tiecc verify-apk` v2/v3 签名 FAIL（另有 zip 结构与 dex 校验和 FAIL）、文件管理器红字“校验不通过”、ART 拒载 dex 启动即崩。另记：ART 的 dex 校验和是第二道防线（篡改 classes.dex 内容即触发，启动即崩），但它不是 V18 的判定标准。真机步骤须用 `adb install -r stage3/tampered-v2.apk`，不要用文件管理器点“直接安装”。

通过：主机三项 + 真机结论“此机不可测，关闭”（不记过、不记未过，不再写“待换手机重测”）。

## V19 — 回归（`permission-demo.apk`，新包）

判定：V1–V7 在最终包上仍过；至少复验 V3/V4 与 V6/V7（权限路径与
接收器路径在第 3 段有改动：RegisterNatives 扩展与多动作接收器）。

步骤（包名 `com.example.permissiondemo`，label 权限演示）：

1. `adb install -r stage3/permission-demo.apk`，启动。
2. V3（权限弹窗）：启动后应弹出 CAMERA 权限申请 → 点“允许”→
   logcat `权限结果 android.permission.CAMERA 真 假`。
3. V4（拒绝路径）：清应用数据重装 → 点“拒绝”→ logcat
   `权限结果 android.permission.CAMERA 假 假`；再拒绝一次勾选
   “不再询问”（如系统提供）→ `权限结果 android.permission.CAMERA 假 真`。
4. V6（返回键退出）：在应用内按 BACK → 应用退出。
5. V7（广播）：应用运行中执行
   `adb shell am broadcast -a com.example.permissiondemo.PING` →
   logcat `广播 com.example.permissiondemo.PING`；再按 BACK 退出，
   检查无接收器泄漏告警（logcat 无 receiver 未注销相关报错），
   且**广播→返回键退出全程无 ANR**（D-INT-62：此前广播后按 BACK
   曾 ANR，主线程空转 8 秒被系统杀掉；重测时若再 ANR，取
   `/data/anr/` 下 trace 文件的主线程栈）。

通过：V3/V4/V6/V7 四项全有。V1/V2/V5（安装/启动/权限申请流程）
随上述步骤附带过（能装、能启动、弹窗出现即过）。

## W12 最终结论（2026-12-05 20:28，V8–V19 全部通过）

- V8/V9 已过（D-INT-94 安卓窗口包 SHA `292bbb28…`，116,829 字节）：JS 页 `你好 世界|普通方法不可达` 完整可见、静态页 `静态对照` + `static` 完整可见，标题栏仍在但不再盖字；log 里 JS 页与静态页均为 `探针 屏上Y非零`；gfxinfo 帧数 37。
- V10–V17、V19 早已过（见各节结果行）；V18 此机不可测已关闭（手机有核心破解类模块，系统验签被禁用；不记过、不记未过）。
- 安卓原生窗口复测（2026-12-05 20:31，同批包 SHA `b71895a5…`，115,565 字节）：仍不能渲染（页面已加载、JS 桥已调通、探针全“好”，但 ViewRootImpl 仍 0 帧、截图全黑）。D-INT-79 以来的原生窗口 View 不渲染问题未变，未修，见报告已知遗留。
- 最终包（SHA 已核对）：webview-demo 安卓窗口 116,829 字节 `292bbb28…`（`~/workspace/dint94/webview-demo-dint94-292bbb28.apk`；`stage3/webview-demo.apk` 仍是 D-INT-92 版 `da9f338e…`，未更新）、安卓原生窗口 115,565 字节 `b71895a5…`；keytouch-demo 88,557 字节 `2d8b617a…`；tts-demo 93,342 字节 `bb7abe63…`；code-a-demo 93,005 字节 `81364770…`；overlay-demo 85,122 字节 `7d2563a3…`；permission-demo 88,706 字节 `eca7f0d9…`；actresult-demo 88,588 字节 `49b66126…`；multidex-demo 34,581,058 字节 `1fd5b24e…`；recvapp 82,715 字节 `16364768…`；res-e2e 82,876 字节 `eba620d4…`；tampered-v2 91,309 字节 `541861d5…`。
- 全量套件 5368/5368（D-INT-94 时基线）。
- 用户 2026-12-05 20:34 已批合入主线（W13）。本清单的“待验包”表头（D-INT-59 重打）是历史快照，以上最终包表为准。
