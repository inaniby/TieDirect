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

## 当前各包（D-INT-64/65/66/67/68 重打，以此为准；其余包仍为 D-INT-62 版）

| 包 | 体积 | SHA-256（前 16 位） | Android 包名 |
|---|---|---|---|
| `webview-demo.apk` | 97,429 | `e8c70867214a06a5` | `com.example.webviewdemo` |
| `tts-demo.apk` | 87,542 | `9d5699f2ca81176b` | `com.example.ttsdemo` |
| `overlay-demo.apk` | 85,122 | `7d2563a3e1b48d48` | `com.example.overlaydemo` |
| `permission-demo.apk` | 88,706 | `eca7f0d91e1d6b9` | `com.example.permissiondemo` |
| `code-a-demo.apk` | 89,889 | `a914ba40fdc01e0d` | `com.example.codeademo` |
| `res-e2e.apk` | 82,876 | `eba620d461916405` | `com.example.resapp` |
| `multidex-demo.apk` | 34,581,058 | `1fd5b24e680bbde3` | `com.example.multidexapp` |
| `recvapp.apk` | 82,715 | `1636476810feaf9a` | `com.example.recvapp` |
| `actresult-demo.apk` | 88,588 | `49b66126d00d290a` | `com.example.actresultapp` |
| `keytouch-demo.apk` | 86,405 | `b56104be3ca530cc` | `com.example.keytouch` |
| `tampered-v2.apk`（V18 篡改包） | 91,309 | `541861d50c8877d5` | `com.example.webviewdemo` |

## 已完成的（不用重测）

- **V10 TTS 负向**：机上无引擎 → `tts init status -1` → `语音合成失败`，无崩溃。已过。
- **V11 悬浮窗**：adb 授权后浮层显示；触摸浮层，log 多行 `悬浮窗触摸`（按下/移动/抬起全有）。已过。
- **V13 资源**：log 有 `你好 TieDirect`，无崩溃。已过（2026-12-04 01:42）。

## 暂缓（不要测）

- **V10 TTS 正常路径**：这台手机无 TTS 引擎，改天换其他手机再测。

## 现在能测的

### V8/V9 — WebView + JS 桥（`webview-demo.apk`）【待测，探针新包】

测什么：WebView 显示 data: URL 页面、JS 桥调通。

1. `adb install -r stage3/webview-demo.apk`，启动应用（网页演示），等 2–3 秒。
2. 抓 log：`adb logcat -d -s TieDirect > V8.log`。
3. 屏幕应有大标题 `你好TieDirect`，下面 `你好 世界|普通方法不可达`；log 里找 `网页加载完毕` 与 `JS桥调用 问候 世界`。

过：屏幕两行字都有、log 两行都有、无崩溃。
当前状态：未过——2026-12-04 08:40 用户确认新包屏幕还是黑屏。此前凭 log 行判“已过”是错的：log 里 `JS桥调用 问候 世界` + `网页加载完毕`（progress 10→100）只能证明加载与桥接，屏幕才是 V8 的判定标准。WebView 已创建、setContentView 已调（源码可验）、页面已加载，黑屏是显示/层叠问题。已加诊断探针（D-INT-68）：新包 webview-demo SHA `e8c70867…`（97,429 字节），load 完成后打四行探针——`探针 宽非零/宽为零`、`探针 高非零/高为零`、`探针 可见/不可见`。重测时把这四行与屏幕情况一起回传：若宽/高为零是布局问题，若不可见是可见性问题，若宽高非零且可见但屏幕仍黑是渲染/合成问题。仍以屏幕出现两行字为准，不只看 log。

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

### V15 — 启动活动并等待返回（`actresult-demo.apk`）【待测，修复新包】

测什么：调系统选择器（PICK），选一项返回或按返回键取消，应用收到返回数据。

1. `adb install -r stage3/actresult-demo.apk`，启动应用（actresultapp）。
2. 系统选择器出现 → 选一项返回（或按返回键取消）。
3. 抓 log：`adb logcat -d -s TieDirect > V15.log`。
4. log 里找 `返回数据`。

过：有 `返回数据`、无崩溃。

当前状态：已修复待复验——D-INT-66：根因是原生对象与 DEX 载体持有两份互不同步的活动字段，@code 写载体字段、native 读原生对象内存（恒 null），`启动活动并等待返回` 在入口因 intent 为 null 提前返回、选择器根本没调。修为 native 活动字段读写走载体（经 JNI）。新包 actresult-demo SHA `49b66126…`（88,588 字节），按上面步骤重测。

### V16 — 按键/触摸分发（`keytouch-demo.apk`）【待测，探针新包】

测什么：音量键与点屏分发到事件，BACK 键退出。

1. `adb install -r stage3/keytouch-demo.apk`，启动应用（按键触摸）。
2. 按音量+、音量− 各一次；点屏幕一次；按 BACK 退出。
3. 抓 log：`adb logcat -d -s TieDirect > V16.log`。
4. log 里找 `按键按下` 与 `触摸按下`。

过：音量键每次一行 `按键按下`、每次点按一行 `触摸按下`、BACK 退出，无崩溃。

当前状态：未过——2026-12-04 08:40 用户确认点了屏幕、没反应、应用没崩溃。主机已核对订阅、事件号映射、MOTION 分支、队列挂接、清单均无误，motion 根本没到泵。已加诊断探针（D-INT-67）：新包 keytouch-demo SHA `b56104be…`（86,405 字节），点屏后泵里打 `input pump: motion event action=0`（DOWN）行、被 preDispatch 吃掉则打 `consumed by preDispatch` 行。重测时把点屏前后的 log 全发来：若无 action 行是窗口/分发层问题，若有 consumed 行是 preDispatch 消费，届时按实测定真修。

### V17 — @code A（`code-a-demo.apk`）【待测，修复新包】

测什么：含 try-catch、匿名类、生命周期覆写的 @code 程序在真机上跑通。

1. `adb install -r stage3/code-a-demo.apk`，启动应用（代码演示）。
2. 抓 log：`adb logcat -d -s TieDirect > V17.log`。
3. log 里找 `计数 11`。

过：有 `计数 11`、无崩溃。

当前状态：已修复待复验——D-INT-65 + D-INT-66 两项：D-INT-65 是 Runnable 捕获 `#计数` 时拷了值副本、run 里写副本不写原始字段，修为 #引用点捕获传包围实例、体内读写直达原始字段；D-INT-66 是 native 代码读 `本对象.计数` 读的是原生对象副本（0→1），修为 native 活动字段读写走载体。两项都到位才可能打出 `计数 11`。新包 code-a-demo SHA `a914ba40…`（89,889 字节），按上面步骤重测。

### V18 — v2/v3 验签（`tampered-v2.apk`）【此机不可测，关闭】

测什么：篡改过的包（改一字节后没重签）装不上。

1. 先卸载手机上现有的 webview-demo：`adb uninstall com.example.webviewdemo`。
2. 用 adb 装（**不要用文件管理器点“直接安装”——那是旁路，会绕过系统验签**）：`adb install -r stage3/tampered-v2.apk`。
3. 看安装结果。

过：**安装失败**（安装器验 v2/v3 不通过，拒绝安装）。

注意：旧篡改包（SHA `b228c3b8…`）作废——它只改了 v2 签名块本身，内容一个字节没动，v3 完好，Android 16 用 v3 校验就通过了，所以装上了；那次安装成功不算过。新包改的是 classes.dex 里的一个字节，v2 与 v3 同时失效（apksigner 已验：v3 摘要不匹配；verify-apk 已验：v2/v3 签名 FAIL）。即使绕过安装器装上，启动也会崩（ART 发现 dex 校验和不对，拒载整个 dex，篡改代码一行跑不起来）——那是第二道防线，不是 V18 的判定标准。2026-12-04 01:57 用户用 `adb install` 装 SHA 已确认的新包也成功了——文件管理器旁路、系统安装器、adb 三路全放行，手机验签确定被禁用（疑 Core Patch 模块），“安装被拒”项此机不可测。用户 01:58 确认手机上有核心破解类模块，同意此项不用测了。当前篡改包为 D-INT-62 重打版，SHA `541861d5…`（91,309 字节），配方与验法不变。主机侧证据已齐：apksigner 验不过、verify-apk 报 v2/v3 签名 FAIL、文件管理器红字“校验不通过”、ART 拒载 dex（启动即崩，篡改代码一行跑不起来）。这个包和 webview-demo 同包名；测完 V18 如需再测 V8/V9，须重装 webview-demo。

### V19 — 回归（`permission-demo.apk`）【待测，修复新包】

测什么：第 2 段的 V1–V7 在最终包上还过不过，重点是权限路径与接收器路径。

1. `adb install -r stage3/permission-demo.apk`，启动应用（权限演示）。
2. **V3（权限弹窗）**：启动后弹出 CAMERA 权限申请 → 点“允许” → log 应有 `权限结果 android.permission.CAMERA 真 假`。
3. **V4（拒绝路径）**：清应用数据（`adb shell pm clear com.example.permissiondemo`），再启动 → 点“拒绝” → log 应有 `权限结果 android.permission.CAMERA 假 假`；再拒绝一次，勾“不再询问”（如系统提供）→ log 应有 `权限结果 android.permission.CAMERA 假 真`。
4. **V6（返回键退出）**：在应用内按 BACK → 应用退出。
5. **V7（广播）**：应用运行中执行 `adb shell am broadcast -a com.example.permissiondemo.PING` → log 应有 `广播 com.example.permissiondemo.PING`；再按 BACK 退出，log 里无接收器泄漏告警。
6. 抓 log：`adb logcat -d -s TieDirect > V19.log`。

过：V3/V4/V6/V7 四项全有（V1/V2/V5 随上述步骤附带过：能装、能启动、弹窗出现即过）。

当前状态：已修复待复验——D-INT-64：根因是同一进程内 activity 第二次实例化时运行时没为新实例重建状态（三症状同一根：`g_td_finished` 在第一次 BACK 后恒为 1 挡掉新实例 BACK、`__td_created_dispatched` once-flag 使新实例不重跑创建完毕、receiver 注册在第一实例 Context 上、第二实例销毁时注销抛异常）。修为每新实例必经的 `ANativeActivity_onCreate` 单点复位（`g_td_finished=0`、once-flag 清零、receiver 归属实例才注销）。新包 permission-demo SHA `eca7f0d9…`（88,706 字节）。重测口径仍为“广播→返回键退出全程无 ANR”，但注意：触发条件不只 `am start` 重进——返回键退出后点图标重进也会触发；重测时须先杀进程再走全流程，并加测“退出后点图标重进再按 BACK 应正常退出、创建完毕重跑”。（V19-1 重测里 V3/V4/V7 已过：权限 `真 假`、`假 假`、`假 真`、广播 `广播 ...PING`，只剩二次进入后按 BACK 这一项。）

## 正在构造

（无——V12/V14/V15/V16 的构造包均已就绪，见上。）

## 回传给我什么

每项：log 文件（`Vxx.log`）+ 屏幕截图（有画面变化的项）；一句话：过了 / 没过（没过贴关键 log 行）。
