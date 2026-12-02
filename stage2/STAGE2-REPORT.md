# 第 2 阶段报告（DEX 第 1 阶段 + 权限流）

> 状态：设计已提交（`216206e`），实现进行到 W0（三次真机未过：D-INT-28 已修、
> D-INT-29 诊断包拿到异常原文，D-INT-30 已修，新包待用户重验，W1 仍挂起）。
> 分支：`stage2-dex-permissions`。工作树：W0 产物未提交（阶段末统一提交，沿用第 1 阶段做法）。

## 设计与拍板

- 设计：`stage2/STAGE2-DESIGN.md`（1,019 行，§0–§11 + 附录 A–C），新定 S2-N1–S2-N40，待拍板 P2-1–P2-8。
- 已拍板：`stage2/DECISIONS.md`。用户 2026-12-02 07:51 点“全按推荐开工”，8 条全按推荐定：
  P2-1 dex 038、P2-2 V4 返回键进第 2 段、P2-3 载体 Activity 子类化同意、
  P2-4 native 静态注册、P2-5 事件订阅按第 1 阶段提案、P2-6 @附加清单默认
  application、P2-7 v2/v3 验签延后第 3 段、P2-8 W0 最小 DEX 真机门禁做。
- 设计提交：`216206e`（`stage2 design: DEX 第 1 阶段+权限流细化设计 1019行 + 8条已拍板决定`），未推送（无远端）。

## W0：最小 DEX 真机门禁包（三次真机未过，D-INT-30 已修，新包待用户重验）

### 产物

- **W0 APK**：`stage2/w0/w0dex.apk`，**20,360 字节**，
  SHA-256 `4ee277354720d1d7837765009a49d6900edc7b79ecaa3d94f1b7c9b4182c9141`。
  两次独立构建逐字节一致（确定性构建）。前三版已作废：首版 17,960 字节
  `ad53873e092a8e20d75a9f9baf1a628b43c5484cf9b95b06fca234372ce0e0a6`
  （真机未过，见 D-INT-28）、第二版 19,832 字节
  `f60df8d311a342c3d43cc5543b1e4748159b0f63e7c310eb47ac9b6b2db7ef48`
  （真机未过，见 D-INT-29）、诊断版 20,360 字节
  `3c4d335ee24cd47a9459f70548e4386c145e3484ca586f3a93ff0d218ced86b1`
  （真机未过，见 D-INT-30；与新包同为 20,360 字节，SHA 不同）。
- 包名 `com.example.w0dex`，label `w0dex`，minSdk 26 / targetSdk 35，arm64-v8a。
  调试密钥为 W0 工程新建（指纹前 16 位 `9ed6cba60c4c2d38`，`stage2/w0/w0dex/.tie/debug.keystore`，不入库）。
- 条目 6 个：`AndroidManifest.xml`（DEFLATED）、`lib/arm64-v8a/libw0dex.so`
  （STORED，8,768 字节，数据偏移 4096）、`classes.dex`（STORED，448 字节，
  数据偏移 12912，%4=0）、`META-INF/MANIFEST.MF`、`.SF`、`.RSA`。

### 最小 DEX 038

- `stage2/w0/classes.dex`，448 字节，
  SHA-256 `b579cb15ee4646d08dd5b40d773120face3c65b42fbb91191c3a83b379e4ec08`，
  magic `dex\n038\0`。由第 0 段发射器改版而来（`stage2/w0/emit_min_dex_038.py`，
  只改 magic 与自验文案，布局与内容与 P0-3 的 039 版一致）。
  D-INT-30 修了返回指令（`0x000e` return-void → `0x0011` return-object），
  见下。
- 三项核查全过：发射器自验 **76/76**、独立校验 **98/98**、section 集核查 **56/56**
  （`stage2/w0/verify_min_dex_038.py`、`check_section_set_038.py`）。
  旧 DEX（SHA `5e708923…`）的三项核查 75/75、97/97、56/56 同样“全过”，
  但那是错的——检查与发射器共用同一张错的 opcode 表（见 D-INT-30）。

### 打包链（与第 1 阶段同路，补了 DEX 一环）

- 底包：`tiecc build-apk`（W0 工程 `stage2/w0/w0dex/`，问候模板），21,573 字节，
  SHA-256 `2117abd9d5596a4984aa9451148b91b727b5446e37f938eb70630efec27bd2e8`
  （中间产物，hasCode=false、无 DEX，已作废）。
- 清单补丁：`stage2/w0/patch_manifest.py` 把 `<application>` 的 `hasCode`
  由 false 翻成 true（AXML 原地改 1 字节，文件偏移 1616，长度不变 2232；
  不翻则安装器不建类加载器，`FindClass` 找不到 Probe，设计 MFT-342 定为错误）。
- 探针 `.so`：`stage2/w0/harness.c`（NDK clang 编译，8,768 字节，0 警告），只做
  `ANativeActivity_onCreate` 里经 PathClassLoader 找应用类（D-INT-28 修复：
  `getApplicationInfo()` 取 `sourceDir` → `new PathClassLoader(sourceDir,
  getSystemClassLoader())` → `loadClass("com.tiedirect.probe.Probe")`）
  → `GetStaticMethodID(hello)` → 调用并比对 `"TieDirect"`，结果写 logcat
  （标签 `W0Dex`）。D-INT-29 只加诊断（见下），逻辑不变。DT_NEEDED 只有
  `liblog.so`/`libdl.so`/`libc.so`，无 TEXTREL，VERNEED 只有 `LIBC`，rseq 0 处，
  `ANativeActivity_onCreate` 已导出。
- 组装 + 签名：`stage2/w0/w0_pack.cpp`（小工具，0 警告），调 tiecc 自身的
  `assemble_zip`（固定顺序、固定 1980-01-01 时间戳、`.so` STORED + 4096 对齐、
  `classes.dex` STORED + 4 字节对齐）与 `sign_apk`（v1+v2+v3，与 build-apk 同一路签名器）。

### 三重验证（主机侧，全过）

1. `tiecc verify-apk --verbose`：**PASS**，8 项全 ok（含新增的
   “dex 与 hasCode：ok（hasCode=true，包内有 classes.dex）”与“.so 动态依赖：ok”）。
2. Google `apksigner verify --verbose --min-sdk-version 26`：**Verifies**，v2 ✓、v3 ✓。
   v1 报 false——与第 1 阶段问候 APK（已真机安装运行）的 apksigner 输出逐项一致，
   属 tiecc 自研签名的既有形态，真机安装只认 v2/v3，不阻塞。
3. `aapt2 dump xmltree`：package、minSdk 26、targetSdk 35、`hasCode=true`（0x0101000c）、
   主 Activity `android.app.NativeActivity`、exported=true、configChanges=4000、
   launchMode=1、screenOrientation=-1、lib_name=w0dex、MAIN/LAUNCHER，全部正确。

### 真机门禁（待用户重验，W1 开工的前提）

- 安装并打开 W0 APK（黑屏是预期的，无界面、无绘制，只做 JNI 探针）。
- 跑 `adb logcat -s W0Dex`，期望看到：
  `W0: PathClassLoader ok`、`W0: loadClass ok`、`W0: GetStaticMethodID ok`、
  `W0: PASS hello() = TieDirect`。
- 首版结果（用户 2026-12-02 09:24，NX789J / SDK 36）：**未过**——只有
  `W0: onCreate`，随后 `W0: FAIL FindClass com/tiedirect/probe/Probe`，
  无 PASS 行。根因见 D-INT-28（发射器没错，是探针 .so 的 FindClass 用法错了）。
- 第二版结果（用户 2026-12-02 09:38，NX789J / SDK 36）：**未过**——
  `W0: onCreate`、`W0: PathClassLoader ok`、`W0: loadClass ok`，随后
  `W0: FAIL GetStaticMethodID hello`，仍无 PASS 行。D-INT-28 修复生效
  （类已加载），问题移到方法查找这一步，见 D-INT-29。
- 诊断版结果（用户 2026-12-02 09:43，NX789J / SDK 36）：**未过**——
  `W0: onCreate`、`W0: PathClassLoader ok`、`W0: loadClass ok`、
  `W0: loaded class = com.tiedirect.probe.Probe`，随后
  `W0: FAIL GetStaticMethodID hello`，并打出异常原文
  `java.lang.VerifyError: Verifier rejected class com.tiedirect.probe.Probe:
  ... hello(): [0x2] return-void not expected`（完整原文见 D-INT-30）。
  诊断目的达成：根因已定，见 D-INT-30。
- 任一 FAIL 行即 W0 未过，停下修假设，不开 W1。判定标准沿用第 0 段 `section-set/SECTION-SET.md` §4 的 V1–V5。

## D-INT-27（W0 挖出的第 1 阶段遗留缺陷，已修）

- 现象：W0 首版包（`f29e0169…`，已作废）的 `classes.dex` 数据偏移 10505，%4=1，
  未 4 字节对齐，违反设计 PKG-446。
- 根因：`sign_apk`（`src/packaging/signer.cpp`）为 v1 签名重建 ZIP 时，
  只给 `lib/` 条目恢复了 4096 对齐，`classes.dex` 的对齐被丢掉。
  第 1 阶段无 DEX，从未暴露。
- 修：重建时按条目在未签名 ZIP 里的 payload 偏移推断对齐（%4096==0 → 4096，
  %4==0 → 4），任意 STORED 条目都保留原有对齐（multidex 的 classes2.dex 同样受益）。
- 回归：`tests/packaging/test_packaging.cpp` 新增第 16 组（8 条断言）：
  未签名包 dex 已对齐、签名后 dex 仍 4 对齐、.so 仍页对齐。
- 全量测试：**514/514**（第 1 阶段 506 + 8；packaging 82→90；其余不变）。
  tiecc 重建 0 警告。

## D-INT-28（W0 首版真机未过，已修）

- 现象：用户 2026-12-02 09:24 在 NX789J（SDK 36）上报：logcat 只有
  `W0: onCreate`，随后 `W0: FAIL FindClass com/tiedirect/probe/Probe`，
  无 `W0: PASS hello() = TieDirect`。
- 已核实无问题的两方：DEX 本身（448 字节、038、头部 Adler32 校验和与
  SHA-1 签名与内容一致、类 `Lcom/tiedirect/probe/Probe;`（public，父类
  Object）含静态方法 `hello()Ljava/lang/String;`（`const-string v0,
  "TieDirect"; return-object v0`）、独立校验 97/97）；清单
  （`<application>` 的 `hasCode` 是资源 0x0101000c、TYPE_INT_BOOLEAN、
  值 1，运行时会给应用建类加载器并加载 classes.dex）。
- 根因：探针 `.so` 在 `ANativeActivity_onCreate` 里直接调
  `(*env)->FindClass(env, "com/tiedirect/probe/Probe")`。从原生入口
  进来的 JNI 调用没有应用类加载器的上下文，FindClass 走的是 framework
  类的加载器（boot/platform），看不到应用 DEX 里的类——这是
  NativeActivity 下 FindClass 的经典坑。发射器假设没错，不用动发射器。
- 修（只改 `stage2/w0/harness.c`，头注释已登记 D-INT-28）：经
  `activity->clazz` 调 `getApplicationInfo()` 取 `sourceDir`（APK 路径），
  `new PathClassLoader(sourceDir, ClassLoader.getSystemClassLoader())`，
  再 `loadClass("com.tiedirect.probe.Probe")`；其余逻辑（调 hello、比对
  `"TieDirect"`、logcat 标签 W0Dex 与文案）不变。注意
  `activity->clazz.getClassLoader()` 对 framework 类返回 null，别走那条路。
  每步 JNI 调用后查异常、记 FAIL 行、清异常（`Fail()` 辅助函数）。
- 新包：`stage2/w0/w0dex.apk` 19,832 字节，SHA-256
  `f60df8d311a342c3d43cc5543b1e4748159b0f63e7c310eb47ac9b6b2db7ef48`，
  两次独立构建逐字节一致；探针 `.so` 8,240 字节，DT_NEEDED 只有
  liblog/libdl/libc，无 TEXTREL，无 GLIBC_*，`ANativeActivity_onCreate`
  已导出；DEX 未变（448 字节，SHA `5e708923…`）；classes.dex 数据偏移
  12384，%4=0（D-INT-27 修复仍成立）。
- 三重验证（主机侧，全过）：`tiecc verify-apk --verbose` **PASS**（8 项全 ok）；
  Google `apksigner verify --verbose --min-sdk-version 26` **Verifies**
  （v2 ✓、v3 ✓；v1 false 为自研签名既有形态，与第 1 阶段一致）；
  `aapt2 dump xmltree` 属性全对（package、hasCode=true、exported=true、
  configChanges=4000、launchMode=1、screenOrientation=-1、lib_name=w0dex）。
  aapt2/apksigner 均在 `/tmp/bt34/android-14/`（未被 VM 清掉，无需重下）。
- W0 状态：**待用户重验**（同一判定：`W0: PASS hello() = TieDirect` 即过）。

## D-INT-29（W0 第二版真机未过，诊断包待用户重验）

- 现象：用户 2026-12-02 09:38 在 NX789J（SDK 36）上报：`W0: onCreate`、
  `W0: PathClassLoader ok`、`W0: loadClass ok`，随后
  `W0: FAIL GetStaticMethodID hello`，仍无 `W0: PASS hello() = TieDirect`。
  D-INT-28 的修复生效了（类已加载成功），问题移到方法查找这一步。
- 已排除的项（静态检查已穷尽）：DEX 已逐字节复核——class_data 在 290
  （direct_methods=1，method_idx=0，access_flags=0x9 即 public|static，
  code_off=300）；code_item 在 300（registers=1，ins=0，outs=0，tries=0，
  debug_off=0，insns_size=3，指令 `const-string v0, string@4` +
  `return-object v0`）；method_id（class=Probe，proto=0，
  name_idx=5='hello'）；proto（shorty='L'，return=String，params=0）；
  class_def 各字段全对；头部校验和与 SHA-1 一致。harness 第 4 步的调用
  `GetStaticMethodID(env, probe, "hello", "()Ljava/lang/String;")` 本身
  写法也对。
- 缺的证据：运行时的异常原文——GetStaticMethodID 失败时抛出的到底是什么
  （NoSuchMethodError 的完整 message、还是别的），以及 loadClass 实际载入
  的类名。
- 诊断（只改 `stage2/w0/harness.c`，不改逻辑，头注释已登记 D-INT-29）：
  `Fail()` 里在 `ExceptionClear` 之前先调 `(*env)->ExceptionDescribe(env)`，
  再把异常的 `toString()` 经 `__android_log_print` 打出来（`W0: exception: …`，
  保证 `adb logcat -s W0Dex` 能看到；ExceptionDescribe 往 stderr 写，应用进程
  里未必进 logcat）。取文本前须先清异常（待处理异常时除少数 JNI 函数外其余
  调用都不安全），异常对象本身是局部引用，清异常后仍可调它的方法。
  另在 `loadClass ok` 之后加一行日志，打出载入类的名字（经
  `GetObjectClass(probe)` → `getName()Ljava/lang/String;`，失败也不阻塞，
  记一行即可）。
- 新包：`stage2/w0/w0dex.apk` 20,360 字节，SHA-256
  `3c4d335ee24cd47a9459f70548e4386c145e3484ca586f3a93ff0d218ced86b1`，
  两次独立构建逐字节一致；探针 `.so` 8,768 字节，0 警告，DT_NEEDED 只有
  liblog/libdl/libc，无 TEXTREL，`ANativeActivity_onCreate` 已导出；DEX 未变
  （448 字节，SHA `5e708923…`）；classes.dex 数据偏移 12912，%4=0
  （D-INT-27 修复仍成立）；w0_pack 按当前源码重编过（0 警告）。
- 三重验证（主机侧，全过）：`tiecc verify-apk --verbose` **PASS**（8 项全 ok）；
  Google `apksigner verify --verbose --min-sdk-version 26` **Verifies**
  （v2 ✓、v3 ✓；v1 false 为自研签名既有形态，与第 1 阶段一致）；
  `aapt2 dump xmltree` 属性全对（package、hasCode=true、exported=true、
  configChanges=4000、launchMode=1、screenOrientation=-1、lib_name=w0dex）。
  aapt2/apksigner 均在 `/tmp/bt34/android-14/`。
- W0 状态：**待用户重验**——期望看到 `W0: loaded class = com.tiedirect.probe.Probe`
  与 `W0: exception: …`（异常原文），据此再定下一步。

## D-INT-30（W0 诊断版真机未过，根因已定，已修）

- 异常原文（用户 2026-12-02 09:43，NX789J / SDK 36）：
  `W0: loaded class = com.tiedirect.probe.Probe` 之后
  `W0: FAIL GetStaticMethodID hello`，异常为
  `java.lang.VerifyError: Verifier rejected class com.tiedirect.probe.Probe:
  java.lang.String com.tiedirect.probe.Probe.hello() failed to verify:
  java.lang.String com.tiedirect.probe.Probe.hello(): [0x2] return-void not
  expected`（类声明在 `/data/app/~~…/com.example.w0dex-…/base.apk`）。
- 根因（已定）：最小 DEX 发射器把返回指令写错了。第三个 16 位单元是
  `0x000e`，其 opcode 字节是 **0x0e = return-void**；返回 String 的方法
  必须用 **0x11 = return-object**，正确单元是 `0x0011`。校验器在偏移 0x2
  处见到 return-void 就拒了整个类。loadClass 能过是因为 ART 把校验推迟到
  首次使用方法时（GetStaticMethodID 触发），不是 DEX 加载本身有问题。
- **纠正**：D-INT-28 与 D-INT-29 两节里“DEX 本身没问题”“逐字节复核全对”的
  写法是错的——复核把 `0x000e` 错认成 return-object，只核对了“第三单元是
  0x000e”这个值本身，没核对 0x0e 这个 opcode 到底是什么意思。主聊此前
  的逐字节复核犯了同一个错，特此纠正。
- **教训（shared wrong assumption）**：第 0 段的发射器自验 75/75 与独立
  校验 97/97 都把 0x000e 错认成 return-object（verify.log 里那句
  `[PASS] return-object returns v0 -- 0x000e` 本身就是错的）。检查与发射器
  共用了同一张错的 opcode 表（0x0e = return-object），所以一个坏掉的 DEX
  全绿通过。独立校验“不共享代码”只防了实现 bug，没防住共享的错误前提。
  第 0 段报告（已合入 main 的历史）不改，纠正只记在这里。
- 修（只动 `stage2/w0/` 的三个脚本）：
  - `emit_min_dex_038.py`：`OP_RETURN_OBJECT = 0x0E` → `0x11`；补
    `OP_RETURN_VOID = 0x0E` 进 opcode 表（让 0x0e 的值 visibly 绑到正确
    的名字上）；自验断言期望值改为 `0x0011`，并加一条断言——逐项核对
    代码流里的全部 opcode（0x1a const-string、0x11 return-object）。
    头部 Adler32 与 SHA-1 是发射时重算的（`hashlib.sha1` /
    `zlib.adler32`），不是写死的，指令改一字节后自动重算。
  - `verify_min_dex_038.py`：反汇编器里 0x0e 改认作 return-void（显式
    解码，不再归入 UNKNOWN，这样写错的 DEX 会反汇编成 visibly 错的
    "return-void" 而不是通过期望文本比对），return-object 改认 0x11；
    “return-object returns v0”断言期望值改为 `0x0011`；加一条断言——按
    Dalvik 字节码表逐项核对本 DEX 用到的全部 opcode（只数指令起始单元，
    不数 const-string 的 string 索引操作数单元；第一版写错成数全部单元，
    被操作数 0x04 绊了一次，已改成按反汇编行取 opcode）。
  - `check_section_set_038.py`：硬编码的期望指令元组由
    `(0x001A, 0x0004, 0x000E)` 改为 `(0x001A, 0x0004, 0x0011)`（同一张
    错表的第三处，不改它会在新 DEX 上报 FAIL）。
- 新 DEX：`stage2/w0/classes.dex` 448 字节，SHA-256
  `b579cb15ee4646d08dd5b40d773120face3c65b42fbb91191c3a83b379e4ec08`，
  指令单元 `[0x001a, 0x0004, 0x0011]`。三项核查全过：发射器自验 **76/76**
  （75 + 新增 1 条 opcode 全集断言）、独立校验 **98/98**（97 + 新增 1 条）、
  section 集核查 **56/56**。
- 新包：`stage2/w0/w0dex.apk` 20,360 字节，SHA-256
  `4ee277354720d1d7837765009a49d6900edc7b79ecaa3d94f1b7c9b4182c9141`，
  两次独立构建逐字节一致；探针 `.so` 8,768 字节（诊断版 harness.c，未改逻辑，
  NDK r27c 重编，0 警告），DT_NEEDED 只有 liblog/libdl/libc，无 TEXTREL，
  `ANativeActivity_onCreate` 已导出；classes.dex 数据偏移 12912，%4=0
  （D-INT-27 修复仍成立）；w0_pack 按当前源码重编过（0 警告）。
- 三重验证（主机侧，全过）：`tiecc verify-apk --verbose` **PASS**（8 项全 ok）；
  Google `apksigner verify --verbose --min-sdk-version 26` **Verifies**
  （v2 ✓、v3 ✓；v1 false 为自研签名既有形态，与第 1 阶段一致）；
  `aapt2 dump xmltree` 属性全对（package、hasCode=true、exported=true、
  configChanges=4000、launchMode=1、screenOrientation=-1、lib_name=w0dex）。
  aapt2/apksigner 均在 `/tmp/bt34/android-14/`。
- **给 W1 C++ DEX 后端的教训**：opcode 表须对照 Dalvik 规范逐项核对，不得
  从探针脚本里抄（探针的表本身就是错的）；W1 后端须有断言返回指令精确字节
  的测试——对每种返回形态（void / 值 / 宽值 / 对象）各发一个方法并断言
  发出的 opcode 字节（0x0e / 0x0f / 0x10 / 0x11）与 proto 的返回类型一致；
  校验器与发射器不得共用同一张 opcode 表（至少一方的表要以规范原文为
  唯一来源，另一方独立重写）。
- W0 状态：**待用户重验**（同一判定：`W0: PASS hello() = TieDirect` 即过）。

## 待办（只列事实）

- W0 真机确认：首版未过（2026-12-02 09:24，D-INT-28）；第二版未过
  （2026-12-02 09:38，D-INT-29）；诊断版未过（2026-12-02 09:43，D-INT-30，
  根因已定并修复，新包待用户重验）。
  **W1 须等它通过才开工。**
- W0 产物（`stage2/w0/`：DEX、探针 .so、打包工具、报告）与 D-INT-27 修复
  （`src/packaging/signer.cpp`、`tests/packaging/test_packaging.cpp`）、D-INT-28
  修复（`stage2/w0/harness.c`，只改 W0 探针）、D-INT-30 修复
  （`stage2/w0/emit_min_dex_038.py`、`verify_min_dex_038.py`、
  `check_section_set_038.py`，只改 W0 探针脚本）尚未提交，随第 2 阶段实现一起提交
  （沿用第 1 阶段“阶段末统一提交”的做法）。
