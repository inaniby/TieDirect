# 第 2 阶段报告（DEX 第 1 阶段 + 权限流）

> 状态：设计已提交（`216206e`），**W0 已过**（用户 2026-12-02 09:47 真机
> logcat：`W0: PASS hello() = TieDirect`）；W1–W4 已实现并集成，已提交
> （`7c87bac`，全量 1269/1269）；W5/W6 已实现并集成，已提交（`f949762`，
> 全量 1397/1397）；W7/W8/W9 已实现并集成，全量 1519/1519，待提交。
> 分支：`stage2-dex-permissions`。W0 已提交（`5e34da4`）。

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
- D-INT-30 修复版结果（用户 2026-12-02 09:47，NX789J / SDK 36）：**过**——
  `W0: onCreate`、`W0: PathClassLoader ok`、`W0: loadClass ok`、
  `W0: loaded class = com.tiedirect.probe.Probe`、
  `W0: GetStaticMethodID ok`、`W0: PASS hello() = TieDirect`。
  **W0 通过，W1 解锁。** 最小 DEX“可加载”由第 0 段的未证实项正式闭合
  （设计附录 B-6；第 0 段报告本身是已合入的历史，不改）。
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
- W0 状态：**已过**（用户 2026-12-02 09:47，见上）。W0 已提交
  （`5e34da4`，18 个文件：`stage2/w0/`、本报告、D-INT-27 的
  `src/packaging/signer.cpp` + `tests/packaging/test_packaging.cpp`；
  `.gitignore` 补 `stage2/w0/w0_pack` 构建产物排除）。

## W1–W4：DEX 发射器 + 原生接线 + 事件分发器（集成中）

两组并行实现（DEX 组 W1/W2、原生/运行时组 W3/W4），总协调员集成驱动接线。
进度细节在 `stage2/w1-w2-NOTES.md` 与 `stage2/w3-w4-NOTES.md`。

### W1：DEX 发射器（DEX 组）

- `src/backend-dex/dex_emit.*`（布局发射 + 写盘前自验 TD-D-114，45 项）
  + `dex_backend.*` 驱动（替换第 1 阶段桩 `dex_stub.cpp`，TD-N-401 退役）
  + 引用计数器（方法/字段引用数，超 65,536 报 TD-D-102/103，只计数不分包）。
  dex 038（P2-1 已定）；checksum Adler-32、signature SHA-1，复用
  `src/common/crypto.h` 已有实现。
- **D-INT-30 落实**：发射器自验、校验器、载体模板建码各持一份对照 Dalvik
  规范独立拼写的 opcode 表，互不共用（0x0e return-void / 0x0f return /
  0x10 return-wide / 0x11 return-object；第 0 段探针文档误写作 0x0e 的旧错
  已在三处注释写明）。测试断言每种返回形态的精确 opcode 字节（void /
  int / long / double / 对象各一方法），并有负向对照：只改 opcode 字节、
  重算 checksum/signature 使文件“自洽”，校验器仍须抓住（校验项 64）。
  实现中独立校验还真抓到过一次发射器 bug（class_defs 未按 class_idx 排序），已修。
- 产物验证（三层）：发射器写盘前自验（TD-D-114）→ `DexBackend::emit_dex()`
  内调独立校验（TD-D-115，97 项编号），不过即返回空 DexFile → 测试用独立
  迷你读取器解析产物字节，断言每方法的精确码元与 proto 返回类型。
- 双载体 DEX（包 `com.example.demo`，事件 `#申请权限完毕` + `#获得广播`）：
  **1,492 字节，SHA-256 `14375daac9e61f21763be2eebe150a300aaa8169075879f39f931b3e5aa6be54`，
  方法引用 13、字段引用 2**；单 Activity DEX 1,032 字节。问候程序（无载体事件）
  仍产空 DexFile、无错误。
- dex 套件新增 **218/218**（`tests/dex/`：载体模板 99 + 发射器 99 + 校验器 20）。

### W2：载体模板 + 独立校验 + debug_info（DEX 组）

- `src/backend-dex/carrier_templates.*`：两个类、八个方法（Activity 5 +
  Receiver 3）、字段 `mNativeHandle: J`（两类各一，private、非 static）。
  - `TieDirectActivity : android/app/NativeActivity`：`<init>()V`、
    `onRequestPermissionsResult(I[Ljava/lang/String;[I)V`（invoke-super 目标
    `NativeActivity`，沿继承链上溯到 `Activity`）、
    `onActivityResult(IILandroid/content/Intent;)V`（super 目标直接写
    `android/app/Activity`，设计明文）、
    `nativeOnPermissionResult(JI[Ljava/lang/String;[I)V`、
    `nativeOnActivityResult(JIILandroid/content/Intent;)V`（均为
    public|static|native，`code_off` 0）。
  - `TieDirectReceiver : android/content/BroadcastReceiver`：`<init>()V`、
    `onReceive(Landroid/content/Context;Landroid/content/Intent;)V`（只取
    `getAction()`，不取 extras、不调 super）、
    `nativeOnBroadcast(JLjava/lang/String;)V`（public|static|native）。
  - 转发函数 C 签名：`(JNIEnv*, jclass, jlong, jint, jobjectArray, jintArray)` /
    `(JNIEnv*, jclass, jlong, jint, jint, jobject)` /
    `(JNIEnv*, jclass, jlong, jstring)`；JNI 导出名
    `Java_<包>_<类>_<方法>`（`jni_export_name()` 已实现，包名换工程实际包名）。
  - 字段主路：wrapper 建主窗口实例后经 JNI `SetLongField` 写一次；
    Receiver 实例由 `td_register_receiver` 建完立即写。备路全局句柄
    `g_td_activity_handle` 由运行时组实现。
- `src/backend-dex/dex_verify.*`（独立校验 TD-D-115，零共用代码——与发射器
  不共用 opcode 表，也不共用排表以外的任何东西）、`dex_debug.*`
  （debug_info 状态机 + 行号映射文件）。
- `DexBackend` 构造签名未变；`BindingTable` 参数保留给第 3 段的父类核对
  （TD-D-111）；载体父类名目前是写死的模板常量，平台 android.jar 的父类核对
  未做（W9 做）。

### W3：原生接线（原生/运行时组）

- D-BE-12：`.bss` 缓存槽 + `td_jni_init_cache`（`src/runtime/td_jni_cache.h`
  新建，8 槽契约；once 守卫，失败即 `td_panic`，重试无意义）。
- wrapper 接线：输入泵初始化（`td_input_init`）与
  `onInputQueueCreated/onInputQueueDestroyed` 回调赋值（P2-2 已定）；
  `Java_*` 转发函数生成（`src/backend-aarch64/aarch64_backend.*`，
  `.data.rel.ro.tdinputcbs` 指针表）。链接器 NDK 共享库链接加 `-landroid`
  （照 `HasLibLog` 探针写法）。
- `.so` 导出核对（带包名 `com.example.permissiondemo` 的真实后端 `.o`，
  临时发射程序在 /tmp，未入库；因驱动尚未接包名，tiecc 目前打不出带包名的 `.o`——
  集成后由驱动接线覆盖）：主机交叉链 `nm -D` 见 3 个 `Java_*`（T）与
  `ANativeActivity_onCreate`；NDK 链同样 3 个，`ALooper_prepare` /
  `ANativeActivity_finish` 强未定义到 libandroid；qemu 静态桩调
  `ANativeActivity_onCreate(0,0,0)` 打印 `你好 TieDirect`、退出 0。无包名 `.o`
  的 `Java_*` 数量为 0（断言在后端单测与外部检查里）。
- 后端套件：单测 174→517、外部 33→43（新增 `test_stage2_native_wiring`，约 343 断言）。
- 本轮修掉一个 bug：`collect_jni_cache_site_ids` 初版把符号形当成 `bind3:`
  解析，漏了尖括号，`bind<3>:` 全被跳过（探针 `count=0`）；测试抓到后改成
  `bind<` + 数字 + `>:`，修后探针 `count=2 9 11`。

### W4：事件分发器做实（原生/运行时组）

- `td_event_register` / `td_event_fire` 做实（`src/runtime/td_runtime.c`，
  256 表；`td_event_fire(handle, event_no)` 跨基类/派生类同号事件只能末注册
  胜出——见下裁决）。
- 方法体内事件块报 TD-F-312（`src/sema/sema.cpp`，文案含“移到类体”）；
  HIR 删静默丢弃分支，改置 `failed_=true`。
- 新增运行时套件 `tests/runtime/`（173 项：假 JNI 表 + 强 libandroid 桩 +
  16 个 `__td_jni_*` 定义）；sema 27→28。
- 另发现第 1 段遗留：设计 §4.7 假设的 `__td_init_all` 不存在，wrapper 改为
  有 `__td_init` 时直接调本类 `__td_init`；且第 1 段问候 wrapper 从不调
  `__td_init`，事件注册此前从未对主窗口实例跑过（第 1 段的创建完毕是 wrapper
  直接调处理函数，不走事件表）。

### 集成（总协调员，驱动接线）

- 包名唯一来源：**工程配置 `cfg.package`**。驱动在 `emit_object()` 前调
  `backend.set_app_package(cfg.package)`，在 `emit_dex()` 前调
  `DexBackend::set_package(cfg.package)`（新增 setter，构造签名未变；
  未设时回落 `IrModule.module_name`）。`manifest_decl.package_name` 后文
  赋同值；`IrModule.module_name` 是首文件包名，可能分叉，不用它。
  （裁决 DEX 组留下的第 1 点；模板将来需要 `const-string` 时另加 literals
  表，不擅自改 `CarrierSet` 形状——第 2 点。）
- `--gc-sections` 下保留 `Java_*`：驱动把 `obj.exported_symbols` 里 `Java_`
  前缀符号追加进 `link_opts.gc_keep`，否则 APK 链接丢转发器节。
- DEX 进包：驱动在 APK 段调 `DexBackend::emit_dex()`，`DexFile.bytes` 经
  `Packaging::set_dex_bytes()`（新增 setter）作 `classes.dex`（STORED、4 字节
  对齐；zip_writer 本就按名对齐；空即不写）。`--verbose` 打印
  `dex: methods=<n>/65536 fields=<n>/65536`（空为 `dex: none`）；行号映射写
  `<工程>/.tie/line-map.txt`（不进 APK，`--verbose` 下打印路径）。
- `ManifestDecl.has_code`（新增字段，默认 false）：驱动按 DEX 是否为空赋值，
  `manifest_gen` 由写死 false 改为读它；`Packaging::build_apk` 的 `has_dex`
  输入改为 `!dex_bytes_.empty()`。
- **C9 提前启用**（设计 §6.4 的三项里 C9 先行，C4 留待 W7）：`manifest_check`
  的 C9 由“有 DEX 即报错 MFT-342（第 1 阶段不应出现 DEX）”改为一致性检查——
  has_dex 与 `decl.has_code` 不一致才报 MFT-342（两向文案与 CLI verify-apk
  一致：“DEX 存在但 hasCode=false”/“hasCode=true 但包内无 classes.dex”）。
  不改不行：DEX 进包后旧逻辑会把每个带 DEX 的构建都判错。C4 仍跳过（W7，
  需 `ManifestDecl.carrier_classes`）。
- 集成测试：`tests/packaging/test_packaging.cpp` 新增第 17 组（8 条断言）：
  有 DEX + hasCode=true 构建成功、classes.dex 在包内且 STORED、4 对齐、大小
  一致、自验 V-S1..V-S5 通过、重建逐字节一致；C9 两向负向对照（DEX +
  hasCode=false → MFT-342；hasCode=true + 无 DEX → MFT-342）。
- 集成裁决（W3/W4 歧义项，记在这里；设计文档的订正留待 W13 一并做）：
  - (a) 缓存槽成对命名（`jni_calls.h` C-N39），设计单数 `__td_jni_cache_<n>`
    装不下一对——按成对实现，设计文档待订正。
  - (b) `td_event_fire(handle, event_no)` 跨基类/派生类同号事件冲突：第 2 段
    接受末注册胜出，类名限域编号留待以后（第 2 段的演示是单窗口，无此冲突）。
  - (c) S2-N27“void 事件返 0”：运行时注册表不带返回类型，无法区分，接受。
  - (d) 事件参数是 `TdArray*` 包，不是设计 §1.4 的 `TdEventArgs` 结构——
    接受为第 2 段形态，W5/W6 统一用 `TdArray*`。
  - (e) `__td_init_all` 不存在（见 W4）；wrapper 调本类 `__td_init`。
  - (f) 预分发过的输入事件不 `finishEvent`：第 2 段接受。
  - (g) 载体类/`mNativeHandle` 用直接 JNI（经实例 `GetObjectClass`），不走
    后端槽位：接受。
  - (h) JNI varargs 槽：运行时用 `CallObjectMethod`=34、`CallBooleanMethod`=37，
    后端 `jni_calls.h` 注释写的是 A 形态槽 36/39——两条路径各自自洽，两张表
    不要混用；W5/W6 用后端发射器时走 A 形态。
  - (i) `td_jni_init_cache` 的 once 守卫失败即 `td_panic`：接受。
  - (j) 链接问候 `.o` 时 ld 报 `.eh_frame` 无 `.eh_frame_hdr` 表：第 1 段 `.o`
    同样报，是既有行为，链接仍成功，忽略。
- 全量复验（集成后，`python3 tests/run_all.py /tmp/tiedirect-s2/src/cli/tiecc`，
  约 4 分 51 秒）：**TOTAL: 1269 passed, 0 failed, 0 skipped**（基线 514 → 1269，
  目标 ≥556 已超；native 560、binding 53、cli 56、dex 218、hir 10、ir 14、
  lexer 7、manifest 41、packaging 100、parser 8、runtime 173、sema 28、e2e 1；
  增量：dex +218、runtime +173、native +353、packaging +10、sema +1）。
  问候 APK（e2e）：36,177 字节，SHA-256
  `610e55f618eeb8e8a9e0db59fda3ddf2d48c89be2ee43414101183c0ac4b40ad`，
  5 个条目、只有 `.so`（无载体事件 → 无 DEX，行为与第 1 阶段一致），
  verify-apk PASS（“dex 与 hasCode：ok”）。构建 0 警告。

## W5/W6：权限流 + 广播接收器

- 范围（设计 §9.1）：**W5** 权限流——`活动.t` 声明 + builtin 决议 + 权限
  状态机（请求码查表、回调 → `#申请权限完毕` 事件；回调请求码不在表里
  即 logcat 警告 + 丢弃，设计 §3.2 已定）+ 载体 Activity 接线；**W6**
  广播接收器——动态注册 + `TieDirectReceiver` 接线 + `#获得广播` 事件。
  演示权限 CAMERA（S2-N21，未换）。
- 实现（未提交，随本轮提交）：
  - `stdlib/活动.t`：3 个 `@虚拟事件`（`申请权限完毕` / `获得返回数据`
    / `获得广播`）+ 4 个方法（`请求权限` / `权限已授予` /
    `应显示权限说明` / `注册广播接收器`，占位符 `=...` 声明——空体非 void
    方法会触发 TD-F-308，已实测后改回）。
  - `src/parser/ast.h`、`src/sema/sema.{h,cpp}`：`AstExpr` 增加
    `builtin_event_no` / `builtin_request_code`；sema 在 `check_call` 中
    做 builtin 决议（方法名在 4 名表内且接收者派生自 活动）并分配请求码
    （1–65535，绕回 1，源码顺序、确定性）。
  - `src/hir/hir.h`、`src/hir/hir_builder.cpp`、`src/ir/ir_builder.cpp`：
    注解字段透传 HIR；IR 层 `td_request_permission` /
    `td_register_receiver` 特判：操作数 = [接收者、显式参数…、const
    事件号、（权限另加 const 请求码）]。
  - `src/runtime/td_runtime.{h,c}`：4 个 builtin + 测试专用
    `td_test_reset_receiver`；新增 JNI 索引 28/49/61/172/174（均对主机
    JDK 17 `jni.h` 逐个核对）；已授予同步触发（S2-N15）、表满返 0
    （S2-N16）、永久拒绝判定（S2-N17）、未知请求码回调警告 + 丢弃；
    接收器类名经 `Class.getName` 从运行中 Activity 推导。
  - `src/manifest/manifest_gen.cpp`：主 Activity 名切换（P2-3）——
    `decl.has_code` 为真 → `package_name + ".TieDirectActivity"`；为假
    → `android.app.NativeActivity`（`has_code` 由驱动在
    `generate_manifest_axml` 之前按 DEX 是否为空设置）。
  - `src/packaging/apk_verify.cpp`：V-S5 回归修复（见下）。
- V-S5 回归（全量首轮 1374/1375 唯一失败，已修）：`build_apk` 的 V-S5
  自验把主 Activity 名硬编码为 `android.app.NativeActivity`，W5 按 P2-3
  改名后认不出主 Activity（“缺少 MAIN/LAUNCHER 的主 Activity”），
  `build_apk` 返回空。修为接受两形（`android.app.NativeActivity` 或
  `<package>.TieDirectActivity`，包名取自清单根节点），其余形状仍不认；
  `verify-apk` CLI 与打包自验共用此函数，一处修复两处生效。另加
  packaging §17b 钉子：载体主 Activity 改名为任意类后重签，断言仅 V-S5
  失败且原因是“缺少 MAIN/LAUNCHER 的主 Activity”。
- 交 W9：权限/广播平台 API 签名清单（设计 §3.3，6 个类，9 条；本轮未读
  android.jar）——`Activity.requestPermissions([Ljava/lang/String;I)V`、
  `Context.checkSelfPermission(Ljava/lang/String;)I`、
  `Activity.shouldShowRequestPermissionRationale(Ljava/lang/String;)Z`、
  `Context.registerReceiver(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;)Landroid/content/Intent;`、
  `Intent.getAction()Ljava/lang/String;`、
  `Intent.getData()Landroid/net/Uri;`、`Uri.toString()Ljava/lang/String;`、
  `IntentFilter.<init>(Ljava/lang/String;)V`、
  `<包>.TieDirectReceiver.<init>()V`。缓存槽位（`td_jni_cache.h`，W4 定，
  8 槽）：0 `requestPermissions`、1 `checkSelfPermission`、2
  `shouldShowRationale`、3 `registerReceiver`、4 `getAction`、5
  `getData`、6 `toString`、7 `IntentFilter.<init>`；接收器 `<init>` 不进
  缓存，每次注册现查。
- 集成裁决（W5/W6 歧义项，设计文档的订正留待 W13 一并做）：
  - (k) 接收器类名推导：设计 §3.5 未说明运行时如何得知
    `TieDirectReceiver` 类名（运行时不知道应用包名）。实现为
    `Class.getName` 取运行中 Activity 类名再换后缀（两后缀均为 18 字符）。
    被否决的备选（编译器传隐藏参数）：`IrBuilder` 无包名。
  - (l) 接收器全局引用：设计 §3.5 的“后端 `.bss` 槽”简写未照做——后端不
    发此类槽；等效实现为运行时静态 `g_td_receiver_obj`（全局引用，
    Activity 生命周期内持有）。
  - (m) 请求码分配在 sema，事件号在 sema 用 `event_number_in_chain` 算好
    随调用下传——`IrClass.events` 只含本类上有处理块的事件，`@虚拟事件`
    不在其中，IR 层查基类事件会失败。
  - (n) `td_request_permission` / check / rationale 用
    `g_td_activity->clazz` 作 Context/Activity jobject；handle 是原生对象
    指针，不是 jobject。
  - (o) 广播：仅动态注册（S2-N20），单接收器实例，重复注册返 false +
    logcat；第 2 段无注销 API；`#获得广播` 只带动作，extras 忽略 + debug
    logcat（S2-N19）；静态 `<receiver>` 不支持。
  - (p) `td_test_reset_receiver` 是测试专用 API，只清运行时表项，不向系统
    注销；生产代码不得调用。
  - (q) 事件参数用 `TdArray*`（W4 裁决 (d) 的延续）。
  - (r) JNI varargs 槽：运行时用 `CallObjectMethod`=34、
    `CallBooleanMethod`=37（W4 裁决 (h)；后端发射器走 A 形态 36/39，
    两张表不要混用）。
- 套件（W5/W6 组，`python3 tests/run_all.py`，约 5 分钟）：
  **TOTAL: 1390 passed, 0 failed, 0 skipped**（基线 1269 → 1390；
  sema 30、ir 28、runtime 255、manifest 50、backend-aarch64 523、
  packaging 108；其余不变）。问候 `build-apk` + `verify-apk` 通过：
  42,529 字节（增长来自新运行时代码链进 `.so`），无 `classes.dex`，
  `hasCode=false`。构建 0 警告，版本仍 `0.0.1-dev`。
- 主机未真验：无设备、无系统广播，权限弹窗与广播流程未在真机验证；
  真机 V1–V7 是 W12 的事。本轮验收 = 套件 + 状态机单测 + 接线检查。

## D-INT-31（集成时发现：只调权限内置、不写处理块的程序不出 DEX，已修）

- 发现：总协调员按 W5/W6 回报第 1 项核对 `build_carriers` 触发扫描，用
  scratch 工程实测两变体——**A 只调 `请求权限(...)` 不写处理块：
  不出 `classes.dex`**（APK 42,625 字节，5 条目无 DEX）；
  **B 只写 `#申请权限完毕` 处理块不调用：出 DEX**（1,036 字节，dex 038，
  verify-apk PASS）。即触发扫描的事件表通道通、builtin 调用通道断。
- 根因：`needs_activity` / `needs_receiver`
  （`src/backend-dex/carrier_templates.cpp`）除事件表外还扫
  `ir.binding_refs` 找 `request_permission` / `check_permission` /
  `should_show_rationale` / `register_receiver` 子串（DEX 组已按设计
  §2.1“IR 事件表 + binding_refs”写好，且 `test_binding_ref_triggers`
  已测通）；但 IR 层 `lower_call` 的 `CallBuiltin` 分支（通用分支与
  W5 特判分支）从不把内置名记进 `binding_refs_`——只有 `CallBinding`
  分支记。生产侧缺了，消费侧没错。
- 修（IR 层，设计一致的通道）：`src/ir/ir_builder.cpp` 新增
  `is_carrier_trigger_builtin()`（匿名命名空间），两分支在
  `call.symbol = e.builtin_name` 后把四个载体触发内置名
  （`td_request_permission` / `td_check_permission` /
  `td_should_show_rationale` / `td_register_receiver`，去重沿用
  `binding_ref_seen_`）记进 `binding_refs_`；其余内置（如 `td_print`）
  不记。`src/ir/ir.h` 的 `binding_refs` 注释同步。
  `ir_verify` 只对 `CallBinding` 查 `binding_refs`，无验证影响。
- 测试：`tests/ir/test_ir.cpp` 新增 `test_permission_builtin_binding_refs`
  （只调四个内置 + 一次 `文本.输出`、不写处理块）：四名全在
  `binding_refs`、`td_print` 不在、总数恰为 4。ir 套件 28 → **35/35**。
- 复验（修复后，同一 scratch 工程 A 重建）：出 `classes.dex`（1,036
  字节，dex 038），verify-apk PASS；aapt2 实测清单主 Activity 名已为
  `com.example.permtrig.TieDirectActivity`（P2-3 开关端到端通，
  exported=true、configChanges=4000、launchMode=1、screenOrientation=-1，
  资源 ID 全部解析）。变体 B 的 APK SHA-256
  `67637a399f754a265cbd104df3416d2d626a58396e2714edd8ad68664e341866`
  （44,272 字节）；变体 A 修复后 SHA-256
  `a08137725943ae7b5edddeaa5e40622e34a41a2606452c1f7c259f9ca67924aa`。
- 全量复验（D-INT-31 修复后，`python3 tests/run_all.py
  /tmp/tiedirect-s2/src/cli/tiecc`，约 4 分 47 秒）：**TOTAL: 1397 passed,
  0 failed, 0 skipped**（1390 + ir 7 条新断言；native 566、binding 53、
  cli 56、dex 218、hir 10、ir 35、lexer 7、manifest 50、packaging 108、
  parser 8、runtime 255、sema 30、e2e 1）。问候 APK（e2e）：42,529 字节，
  SHA-256 `24caadd4a775d98d325609d530b058510d196262b00690fc7ae24cdf77b6d2a8`，
  5 个条目、只有 `.so`（无载体事件 → 无 DEX，行为与第 1 阶段一致），
  verify-apk PASS。构建 0 警告。

## W7：Manifest 泛化

- 范围（设计 §9.1 W7）：组件合并扩展、AAR 清单合并扩展、能力表唯一化
  （D-CLI-4）、自查启用（C4/C5；C9 已提前启用，未重做）、
  MFT-341/342/343/344。
- 实现（未提交，随本轮提交）：
  - `src/manifest/manifest_decl.h`：新增 `carrier_classes`（DEX 二进制名，
    斜杠形）、`aar_components_merged`、`icon`/`theme`；
    `ManifestComponent` 新增 `has_intent_filter` 标志。
  - `src/manifest/manifest_check.{h,cpp}`：`AarManifestInfo` 扩展组件 /
    uses-feature / queries / application 属性；`ManifestCheckInput` 新增
    `dex_classes` + `dex_classes_known`（C4）、`project_classes`（C5）；
    新增 `merge_aar_manifests()`；C1 未知能力名 CLI-011 → CLI-301；C5
    警告 MFT-392 → 报错 MFT-341；C4 启用。
  - `src/manifest/manifest_gen.cpp`：未知能力名 CLI-011 → CLI-301；
    MFT-343（intent-filter 缺 exported）、MFT-301（静态 receiver）；
    发射 `uses_features`；icon/theme 取值；组件发射去重（MFT-344）。
  - `src/manifest/capabilities.def` 未动（4 行已是唯一表）。
- 自查语义（设计 §6.4）：
  - **C4（MFT-341）**：`decl.carrier_classes` 每个类须在 `input.dex_classes`
   （DEX `class_defs` 类表）中出现，缺失报错并点名 + 附 DEX 实际类表；
    无 DEX 类表时记 skip，不静默放过、不误报；无载体类（问候形态）通过。
  - **C5（MFT-341）**：三源检查——绑定表 / 本工程类表
    （`input.project_classes`）/ `carrier_classes`；
    `android.app.NativeActivity` 豁免保留（平台 android.jar 未接线前
    框架类不在任何表里）；无绑定表时记 skip。
  - **MFT-343**：@附加清单 activity/service/receiver 带 intent-filter 缺
    `android:exported` 即报错；AAR 组件与合并组件同规则；
    `exported="false"` 通过。
  - **MFT-344**：AAR 组件与 app 声明冲突时 app 优先、警告；同名且声明
    相同则静默去重（按附录 A.4“声明不一致”才警告的精确含义）；
    生成时片段组件胜过合并组件同样警告。
  - **MFT-301**：静态 `<receiver>` 片段即报错，文案提示用
    `注册广播接收器()` 动态注册（AAR 合并进来的 receiver 不受此限）。
  - AAR 清单合并扩展：二进制 AXML + 文本 XML 两路解析组件 /
    uses-feature / queries / application 属性；合并去重、label/icon/theme
    填充、`aar_components_merged` 置真。
- 能力表唯一化（D-CLI-4 / S2-N28）：manifest 侧已完成（`ManifestGen` 与
  C1 均走 `tiedirect::load_capabilities()`；`src/manifest/` 内除 `.def`
  本身外无能力名硬编码）；CLI 侧硬编码位置交 W8（见 W8 节）。
- 套件：manifest **109/109**（基线 50，新增 59 个检查，§11–§16 六组，
  达设计 §8.2 最少新增 6 组要求）。全量在隔离 worktree 跑为 1455/1456，
  唯一失败是 native 外部段 `golden disasm.txt` 的 objdump 首行绝对路径
  差异（隔离路径造成的人工差异，非回归；原路径全量复核见集成节）。
- 未决（W7）：AAR 组件 intent-filter 子元素内容（action/category）合并
  未做，只保留 `has_intent_filter` 标志供 MFT-343；合并期 app 侧冲突检测
  覆盖 `decl.components` + `decl.raw_nodes`，未解析的 fragments 字符串在
  合并时不可见，冲突由生成时去重 + MFT-344 兜底；`glEsVersion` 非法值
  回落为字符串属性不报错，是否收紧待定。

## W8：打包 / CLI

- 范围（设计 §9.1 W8）：verify-apk 内迁（V-S6/V-S7）、`--no-sign`
  （D-CLI-12）、v1 RSA 验签（D-CLI-7 的一半）、CLI 薄 wrapper、
  CLI-301/302。
- 实现（未提交，随本轮提交）：
  - `src/packaging/apk_verify.{h,cpp}`：V-S1..V-S7、skip 三态、
    PKG-446/448/449/450；`packaging.{h,cpp}`（`SigningConfig.sign`）；
    `signer.cpp`（v3 证书解析，见 D-INT-32）；`zip_writer.{h,cpp}`（zlib
    感知解压）；CMakeLists（`find_package(ZLIB)` + 链 backend-dex）。
  - `src/cli/cmd_verify_apk.{h,cpp}`：薄 wrapper（~1300 行 → ~200 行）；
    `cmd_build.cpp`（CLI-301/302、警告行、hint 可见修复）；
    `driver.cpp`（`sign` 接线）；`options.cpp/.h`（能力校验走
    `load_capabilities()`，硬编码 4 名已除；`tests/cli/run_tests.py:225`
    的期望已由 CLI-011 改为 CLI-301）。
  - `tests/packaging/test_packaging.cpp`（§11/§17/§17b 改 NDK `.so` +
    真 DEX、§18/§19/§20）；`tests/cli/make_fixtures.py`（UTF-16 AXML、
    内嵌 PKCS#7、v3 maxSdk、SPKI 单层 Lp、新夹具三件）。
- 内迁前后打印格式对照（cli 套件逐字节断言）：非 verbose 与旧版黄金输出
  逐字节一致，只差两处有意变更：(a) 新增第 9 行 `[verify] DEX 载体类：
  <ok/FAIL/skip>`；(b) `no_signature.apk` 的 v1/v2/v3 由 FAIL 改 skip、
  总体 FAIL→PASS（rc 1→0，S2-N29）。verbose 除 (a)(b) 外一致；v1/v2/v3
  的 ok 明细去掉已成假话的 `（RSA 验签跳过，待打包组，见 D-CLI-7）` 后缀；
  其余明细逐字沿用旧版措辞。9 个夹具（good/tampered/no_signature/
  with_dex/misaligned/bad_libname/with_dex_good/with_dex_no_carrier/
  with_dex_bad_opcode）全部按预期行表现。
- `--no-sign`（S2-N29）：跳过 v1+v2+v3 全部签名，不建调试密钥
  （`ensureDebugKeystore` 与密钥段全跳），产物为未签名 ZIP；`build-apk`
  成功后 stderr 打 `warning: unsigned APK cannot be installed (use
  --no-sign only for inspection)`；verify-apk 的签名三项记 skip、其余照常、
  总体 PASS。无签名 APK 装不上是预期行为。
- CLI-301：`--capability bogus` → rc 2，`CLI-301: 未知能力名：bogus` +
  提示行 `已知能力名：notify, wifi-scan, tts, webview`（能力表走唯一的
  `load_capabilities()` / `find_capability()` /
  `known_capability_names()`，无第二张表）。
- CLI-302：`--no-sign` 与 `--keystore` / `--key-alias` 同用 → rc 2
  （检查点在 release 检查之前）。`--cert` 不存在，alias 即选证书条目。
- v1 RSA 验签范围：只做 v1 RSA + v2/v3 内容摘要对照。V-S1 走
  `BigUint::ModPow` 验 PKCS#7（内嵌 .SF、authAttrs、证书公钥），失败按段
  分码：摘要/缺文件 → PKG-441；PKCS#7 结构错、证书公钥解析失败、RSA 验签
  失败、内容/messageDigest 不符 → **PKG-449**。v2/v3 签名验签未做（P2-7，
  延后第 3 段）。新码 PKG-446（dex 未 4 对齐）、PKG-448（DEX native 方法
  缺 JNI 导出）、PKG-449（v1 RSA 失败）、**PKG-450**（V-S6 失败，设计未给
  码，见未决问题）、CLI-301/302，均为退出码 2，首错优先，只加不改。
- 内迁中挖出的真问题（均已修）：D-INT-32（见下）、`VerifyItem.first_passed`
  缺失致第一行状态被第二行带偏（zip 行、dex 行误印 FAIL）、`printCliError`
  传 `false` 致 CLI-301 的提示行永不显示（§7.1 要求默认可见）、D-INT-33
  （见下）、夹具三处与 tiecc 口径不符（openssl `cms -sign` 出 detached
  PKCS#7 改 Python 自建内嵌版、v2/v3 public_key 双层 Lp、AXML 用 UTF-8
  字符串池改 UTF-16）。
- 套件：packaging **131/131**（新增 §18/§19/§20 共 20 个检查点）、cli
  **66/66**。全量 1519/1519（与 W9 的第二次全量一致，含三组未提交工作）。
- 未决（W8）：PKG-450 是否保留（设计未给 V-S6 分配码；446 已占、447 预留
  第 3 段）；设计 §6.7“v2/v3 只做摘要对照”与第 1 阶段代码/设计（V-S2 验
  RSA 签名）矛盾——W8 按“不新增、不拆除”处理。

## D-INT-32（W8 内迁挖出：证书解析器只认 v1 证书，已修）

- 现象：openssl v3 证书使 V-S1/V-S2/V-S3 全灭。
- 根因：证书解析器不跳 TBSCertificate 开头的可选 `[0]` 版本号字段
  （v3 证书有，v1 没有）；修为 `SkipTbsVersion()` 跳可选 `[0]`。
- 影响面：仅打包自验的证书解析；签名本身不受影响（签发一直正常）。

## D-INT-33（W8 内迁挖出：`JniExportName` 转义顺序错，已修）

- 现象：PKG-448（DEX native 方法缺 JNI 导出）永真。
- 根因：JNI 导出名转义顺序错，生成 `Java_com_1example_1…` 形错误名，
  与 `.so` 里的真导出名对不上；修为正确转义顺序。
- 教训：转义类单测须含 `_` 与数字下划线组合的对照例（已补）。

## W9：绑定接线

- 范围（设计 §9.1 W9）：DEP-1（`@外部依赖库` →
  `BindingTable::load`）+ 平台 android.jar 发现与签名核对。
- 实现（未提交，随本轮提交）：
  - 新建 `src/binding/android_jar.{h,cpp}`：平台签名表（9 行）、
    `FindAndroidJar`（发现顺序）、`VerifyPlatformSignatures`（精确描述符
    核对）、`LoadBindingsWithPlatform`（DEP-1 汇合入口：`@外部依赖库` +
    平台 jar 一次建表，平台类记 `packaged=false` 只读不打包，问候程序空
    依赖行为不变）。
  - `src/binding/CMakeLists.txt`、`tests/binding/run_tests.py`：加入新源文件；
    `tests/binding/test_binding.cpp`：新增 §13（发现顺序 7 条）、§14
    （真 jar 核对 11 条）、§15（DEP-1 汇合 7 条），§6 加擦除单测 5 条。
- 9 条签名逐条核对（javap 与本轮实现两路独立核对，一致）：平台 8 条全部
  命中（其中 4 条有重载，精确命中目标描述符）；第 9 条
  `<包>.TieDirectReceiver.<init>` 按设计本就不在 android.jar 里（载体类由
  编译器生成进 DEX，其 `<init>` 由 W1/W2 载体模板测试核对；签名表以
  `in_platform_jar=false` 标出，核对函数跳过它）。
- android.jar 有效 API 级别：对象
  `~/workspace/aster-tiecode-plugin/tools/android.jar`，9,914,912 字节、
  5,985 条目、5,981 个 `.class`、全部 major 52。证据一致指向 API 35 存根
  （`VERSION_CODES` 顶到 `VANILLA_ICE_CREAM = 35`、无 `BAKLAVA` 常量、
  `OnBackInvokedDispatcher` 存在即 ≥33），但 MANIFEST 未写 API 级别
  （只有 `Manifest-Version` 与 `Created-By: soong_zip`），严格意义上仍未
  pin；W10 仍须以 targetSdk 35 构建验证为准。**订正任务书前提**：
  `NotificationChannelGroup` 实测存在（2,472 字节，`javap` 可见完整成员），
  先前的“缺失”说法不成立。
- 诊断码冲突（W13 须订正设计文档附录 A.3）：BND-131 在第 1 阶段已被定义并
  实现（“重复类内容不同”，`binding_table.cpp` 与套件 §7 在用），按设计
  §0.5“只加不改”不得复用。本轮改用全仓确认空闲的新码：**BND-133**（平台
  jar 找不到）、**BND-134**（平台方法签名缺失，每缺一行报一个）。
- 本轮挖出的两个 binding 内必需修复（都在 binding 内，附实测数）：
  - 方法索引 O(n²)：`AddParsedClass` 每次插入都全量重建方法索引，
    android.jar 整读 **222,430 ms**（66 类 15 ms、342 类 453 ms，二次缩放
    确认）。改为增量登记（等价性已证明：键含类名前缀无跨类冲突、BND-117
    保类内无冲突）→ **~1,500 ms**（套件内 943 ms；H12 基线参考值
    1,456 ms）。
  - BND-118 致 65 个类加载失败（含 `Intent`，9 条核对无从谈起）：38 条是
    空类界 `::` 应擦成第一接口界而非 Object（JLS §4.4 最左界）；27 条是
    方法签名引用类级类型变量。修：`SignatureEraser` 重构 +
    `EraseSignatureWithOuter` + `ParseTypeVarBounds`，字段/方法 Signature
    比对推迟到类 Signature 读出后。整 jar 现为 **5,981 类、0 错误**（修前
    5,916 类、65 错误）。
- 套件：binding **83/83**（基线 53，+30）。全量第二次 1519/1519 全绿
  （第一次 1388/0 失败但 packaging 套件因 W8 中途编辑编译失败未跑；后 W8
  修好，第二次全绿）。
- 未决（W9）：设计文档订正（W13）：附录 A.3 的 BND-131→BND-133/BND-134；
  D-W9-1（`--android-jar` / `TIECC_ANDROID_JAR` 已设置但文件不存在时立即
  报 BND-133、不继续往下找）请 W13 确认后写入 §1.2.7；平台 jar 是否每次
  构建都加载（(A)/(B)，总协调员定——见集成节）；DEP-1 另一半：
  `@外部依赖库` 声明从 AST 到驱动的提取时序，需驱动层定；android.jar API
  级别仍未 pin；性能基线锁定（W13）：android.jar 整读耗时取多次中位值后
  单列一行（与“48 包 < 500 ms”不是同一量级）。

## W7/W8/W9 集成（总协调员）

- 基线：三组改动全在树上未提交时，原路径全量复验 **1519/1519**（与
  W8/W9 各自的全量一致；问候 APK 42,529 字节 `24caadd4…` 不变）。
- 接线（驱动 + 打包，本轮新增，见下）：
  - (a) `ManifestDecl.carrier_classes` 来源：驱动在 `emit_dex()` 之后、
    `generate_manifest_axml` 之前，从 `dex_backend.carriers().classes`
    取 `binary_name` 填入（与 DEX 同源，不会分叉）。
  - (b) C4 的 DEX 类表：驱动经 `Packaging::set_dex_classes()` 传载体二
    进制名（第 2 段 DEX 只含载体类，此表即 `class_defs` 全集）；不另做
    DEX 读者——`Packaging` 已持 `dex_bytes_`，但读实际字节取类名须新解析
    器，而载体表与 DEX 同源，分叉不可能发生，传表即可。
  - (c) C5 的绑定表与本工程类表：驱动经 `Packaging::set_bindings()` 传
    早期建好的 `BindingTable`（借用，活到 `build_apk()` 返回）、经
    `set_project_classes()` 传 IR 类表（`ir_module->classes` 的
    `qualified_name`；C5 比对时作 `.`→`/` 归一化，点形斜杠形皆可）。
    自此 C4/C5 在管线内真正跑起来（此前恒 skip）；问候与权限演示均无
    @附加清单组件，不受影响。
  - (d) AAR 合并驱动接线：未接——`parse_aar_manifest` /
    `merge_aar_manifests` 管线内仍无人调用；接线须 DEP-1 的依赖提取（哪
    些 AAR 要读），与 DEP-1 另一半同属待定，留待 W10/第 3 段。
  - (e) 平台 jar 是否每次构建都加载：定 **(B) 仅在需要时加载**。注意
    `LoadBindingsWithPlatform` 本身是无条件加载（找不到即 BND-133 硬失败），
    所以条件放在调用方：驱动只在 `--android-jar` 显式给出时才调它，否则
    走原 `BindingTable::load({})`。`--android-jar` 旗标新增（`BuildOptions.android_jar`、
    `cmd_build.cpp` 解析 + help、`driver.cpp` 两处调用点
    `runPipeline` / `run_diagnose` 共用同一 helper）。“需要 DEX 时加载”
    的另一半触发器未接：管线内现无任何消费方需要平台表（C5 有
    NativeActivity 豁免、TD-D-111 是第 3 段），待 TD-D-111 落地时再接。
  - (f) `--verbose` 的 `aar_components_merged` 打印行已加在驱动（该标志
    管线内永不置真，第 2 段不打印）。
  - PKG-450 保留：设计未给 V-S6 分配码，W8 新占的 PKG-450 已实现并有
    测试；按设计 §0.5“只加不改”合规，W13 记入附录 A。
  - 设计 §6.7“v2/v3 只做摘要对照”与第 1 阶段代码/设计（V-S2 验 RSA 签名）
    矛盾：维持 W8 的“不新增、不拆除”，W13 裁决。
- 接线测试（本轮新增）：
  - packaging §21（C4/C5 接线，5 断言）：载体在 DEX + 组件指向工程类
    → 构建成功；载体不在 DEX 类表 → MFT-341；组件指向不存在的类 →
    MFT-341；不调 setter 时 C4/C5 记 skip 且构建成功（skip 契约）。
    packaging 131 → **136/136**。
  - cli `--android-jar`（2 断言）：显式路径不存在 → rc 1 + BND-133；
    真实 jar → 构建成功且问候 APK 逐字节不变。cli 66 → **68/68**。
- 端到端复验（接线后，scratch 权限变体，`--verbose`）：
  - 变体 A（只调 `请求权限` 不写处理块）：出 DEX，SHA-256
    `a08137725943ae7b5edddeaa5e40622e34a41a2606452c1f7c259f9ca67924aa`——
    与 D-INT-31 修复后接线前逐字节一致（接线未扰动 DEX 路径），
    verify-apk PASS。
  - 变体 B（只写 `#申请权限完毕` 处理块）：SHA-256
    `67637a399f754a265cbd104df3416d2d626a58396e2714edd8ad68664e341866`——
    同样逐字节一致，verify-apk PASS。
  - 变体 A + 真实 android.jar：构建成功（3.74 秒，含 jar 加载）。
  - 变体 A + 不存在的 jar：`BND-133: --android-jar 指定的平台
    android.jar 不存在: /tmp/no-such.jar`（D-W9-1 的 fail-closed 行为端
    到端通）。
  - 注意：`/tmp/perm-a`、`/tmp/perm-b` 在 VM 重启时被清掉过一次，本轮已
    按原内容重建；`/tmp` 易失，复验工程须现建。
- 全量复验（接线后，`python3 tests/run_all.py
  /tmp/tiedirect-s2/src/cli/tiecc`，约 5 分 31 秒）：**TOTAL: 1526 passed,
  0 failed, 0 skipped**（1519 + packaging 5 + cli 2；native 566、binding
  83、cli 68、dex 218、hir 10、ir 35、lexer 7、manifest 109、packaging
  136、parser 8、runtime 255、sema 30、e2e 1）。问候 APK（e2e）：42,529
  字节，SHA-256 `24caadd4a775d98d325609d530b058510d196262b00690fc7ae24cdf77b6d2a8`，
  5 个条目、只有 `.so`（无载体事件 → 无 DEX，行为与第 1 阶段一致），
  verify-apk PASS。构建 0 警告。

## W10：权限演示端到端

- 范围（设计 §9.1 W10）：`examples/permission-demo` + `tiecc new
  --permission-demo` + `build-apk` + `verify-apk` 9 项。
- 演示工程（新增）：`examples/permission-demo/`（包名
  `com.example.permissiondemo`，label `权限演示`，minSdk 26 / targetSdk
  35，arm64-v8a）。`src/main.t` 按 §8.1 形态写（类 `权限演示 : 活动`、
  `@附加权限("android.permission.CAMERA")`、创建完毕内注册广播接收器 +
  请求权限、申请权限完毕与获得广播两个处理块）。
  - 与 §8.1 原形的一处偏差（语言限制，非设计改动）：§8.1 写的
    `"权限结果 " + 权限名 + " " + 已授予 + " " + 永久拒绝` 编不过——
    `+` 只接受文本 + 文本（TD-F-302），逻辑型不能直接拼串。改用
    如果/否则分支拼三条固定串，logcat 文本与 §8.1/§8.3 的 V4/V5 口径逐
    字一致（`权限结果 android.permission.CAMERA 真 假` / `假 假` /
    `假 真`）。
  - 注解位置：`@附加权限` 写在 `类` 行之前（解析器只接受声明前的注解，
    设计 §8.1 的形状是“自写形状，非 .t 原文”，位置不限）。
- 脚手架（`src/cli/cmd_new.cpp`）：新增 `--permission-demo` 模板开关。
  含 `--apk` 的含义（演示只能是 APK 工程）；无工程名时默认
  `permission-demo`（设计 §7.2 的字面形态）；广播动作随工程包名走
  （`<包名>.PING`，与 V7 的 `adb shell am broadcast -a <包名>.PING`
  对应）。`tiecc new --help` 已同步。
- 演示 APK（主机侧）：`examples/permission-demo` 干净构建 **45,816 字节**，
  SHA-256 `9db71b0c09897bc2177a609c930aaeaf23390b2cbddfadad5672edb0572dd86f`，
  总耗时 1.90 秒（目标 < 5 秒）；两次独立构建逐字节一致。APK 含
  `classes.dex` 1,512 字节（dex 038，方法 13/65536、字段 2/65536）与两
  个载体类（`TieDirectActivity`、`TieDirectReceiver`）；`.so` 内含
  `权限结果 `、`广播 `、`com.example.permissiondemo.PING`、
  `android.permission.CAMERA` 四串。
- 三重验证（主机侧，全过）：
  1. `tiecc verify-apk --verbose`：**PASS**，9 项全 ok（含 Manifest 行
     的权限 `android.permission.CAMERA` 与 DEX 载体类行）。
  2. Google `apksigner verify --verbose --min-sdk-version 26`：
     **Verifies**，v2 ✓、v3 ✓（v1 false 为自研签名既有形态，与第 1 阶段
     一致；注：apksigner 对中文 APK 文件名会报
     `FileNotFoundException`，须拷到 ASCII 路径再验——工具侧的编码问题，
     与 APK 本身无关）。
  3. `aapt2 dump xmltree`：package、minSdk=26、targetSdk=35、
     uses-permission CAMERA、hasCode=true、主 Activity
     `com.example.permissiondemo.TieDirectActivity`（P2-3 载体子类）、
     exported=true、configChanges=4000、launchMode=1、
     screenOrientation=-1、lib_name=权限演示，全部正确。
  - 注：`/tmp/bt34`（apksigner/aapt2）在 VM 重启时被清掉过一次，本轮已
    重下 build-tools r34（`bt34-full.zip` 在 /tmp，未入库）重装；
    `/tmp` 易失，复验工具须现装。
- 套件（新增 9 例）：`tests/permission/run_tests.py`（test-perm-*，4 例：
  build-apk、verify-apk 9 项、DEX 存在 + 对齐 + hasCode、载体类自家
  DEX 读者核对）**4/4**；CLI 套件新增 5 例（脚手架默认形态、内容、
  具名形态、PING 动作随包名、脚手架工程能编出 APK），cli **73/73**。
  全量复验：**TOTAL: 1535 passed, 0 failed, 0 skipped**（基线 1526 + 9；
  native 566、binding 83、cli 73、dex 218、hir 10、ir 35、lexer 7、
  manifest 109、packaging 136、parser 8、permission 4、runtime 255、
  sema 30、e2e 1；问候 APK 42,529 字节 `24caadd4…` 不变）。
- android.jar 有效 API 级别（W9 的证据本轮独立复核）：`javap`
  `Build$VERSION_CODES` 含 `VANILLA_ICE_CREAM`（35）不含 `BAKLAVA`
  （36），`ApplicationStartInfo`（35 新增）存在，`OnBackInvokedDispatcher`
 （33+）存在——类证据把 jar 钉在 **API 35**；MANIFEST 仍只写
  `Manifest-Version` 与 `Created-By: soong_zip`，形式上未声明级别。本轮
  以 targetSdk 35 构建验证为准（设计 §8.1 的工程配置），与 jar 的 35
  一致。
- 调试手记（W10 实施时踩到，非编译器缺陷）：手动在仓库外跑
  `tiecc build-apk` 时，`TIECC_STDLIB` 与 `TIEDIRECT_RUNTIME_C` 两个环境
  变量都必须设（CLI 套件的 `run()` 固定设这两个；只设前者会走到
  “运行时源文件缺失 PKG-433”，两个都不设时走 CWD 回退找 stdlib，找
  不到就静默“只编工程源文件”，再报易误读的 TD-F-301）。复验一律用套件
  或从仓库根目录跑。
- 顺带修复（W10 调试时发现，一行）：`src/cli/options.cpp` 的多错提示
  写“见 tiecc diagnose --format json”，但 diagnose 只接受 `--json`
  （`--format` 会报 CLI-001），已改成 `--json`。
- 未决（W10）：真机 V1–V7（W12）待用户在真机上执行（见下“待用户真机
  做的事”）；W11 套件补齐（新增 ≥50、全量 ≥556）另行做。

## D-INT-34（真机 V2 失败：DEX 段未 4 字节对齐，ART 拒包，已修）

- 编号说明：任务书称 D-INT-32，但报告里 D-INT-32（证书解析器）与
  D-INT-33（JniExportName）已被 W8 占用，顺延为 D-INT-34。
- 现象（用户 2026-12-02 13:00 logcat）：演示 APK 启动闪退，
  `ClassNotFoundException: Didn't find class
  "com.example.permissiondemo.TieDirectActivity"`；Suppressed 行：
  `Failure to verify dex file '.../base.apk': Offset(1053) should be
  aligned by 4 for maplist item of type 4097.`
- 根因（逐字节核对 1,512 字节旧 DEX）：4097 = 0x1001 是
  TYPE_TYPE_LIST，不是 map_list——map_list 本身在偏移 1352，是对齐
  的。出问题的是 map_list 里登记的两个段：**TYPE_TYPE_LIST off=1053
  （%4=1）、TYPE_CLASS_DATA off=1113（%4=1）**；其余段都对齐
  （string_ids 112、type_ids 228、proto_ids 280、field_ids 376、
  method_ids 392、class_defs 496、string_data 560、code 1164、
  debug_info 1320、map_list 1352）。发射器写 type_list 与 class_data
  前没做 4 字节对齐填充——前置的 string_data 是变长项，结尾可能落在
  奇数偏移；W0 最小 DEX 没有这种变长段结尾，所以恰好过了。
- 修复（发射器 `src/backend-dex/dex_emit.cpp`）：所有段写入前一律按
  4 字节对齐，不足补零——布局循环里给 string_data、type_list、
  class_data、debug_info 每项写前补 `align4`（code_item 与 map_list
  原已有）；自验加两项（46：map_off 对齐；47：map_list 每条偏移对
  齐）。超对齐无害，只多 44 字节填充。
- 校验器（`src/backend-dex/dex_verify.cpp`，与发射器零共用）：逐项
  断言偏移对齐，新增校验项 98（map_off）、99–104（六张 id 表）、
  106/107（proto 参数与接口 type_list）、110（map_list 条目）。
- 口径收窄（本轮插曲，教训）：第一版校验器断言了全部段偏移
  （105 string_data、108 class_data、109 debug_info），全量跑出
  cli 3 失败——夹具用的 W0 最小 DEX 的 string_data 单项本就未对齐
  （203/283，%4=3）。按 AOSP 约束 G14 收口：须 4 字节对齐的只有九
  类（六张 id 表、type_list、code_item、annotations_directory_item）；
  string_data、class_data、debug_info 不在内——W0 的 class_data 在
  290（%4=2）真机照样 PASS 就是实证。**校验器不得比 ART 更严**，
  否则会把 ART 接受的合法 DEX 判死刑。105/108/109 三项已删，110
  项只对 G14 九类生效。
- 回归测试：
  - `tests/dex/test_dex_emit.cpp` 新增 `test_section_alignment`：
    演示同规模双载体 DEX 逐段断言偏移 %4==0；类名长度 1..8 轮换的
    边界合成集（带参方法强制出 type_list、行号强制出 debug_info），
    string_data 段尾余数全覆盖。
  - `tests/dex/test_dex_verify.cpp` 新增 `test_misaligned_sections`：
    只改 map 条目偏移 +1 并重算 checksum/signature——G14 三类
    （TYPE_LIST、CODE、STRING_ID）负向须被抓住，非 G14 两类
    （CLASS_DATA、STRING_DATA）正向须放过。
  - 有效性验证：临时撤掉发射器修复重跑，旧错法下新测试全红
    （map 条目、debug_off、string_data 偏移未对齐，连既有
    `verify_dex_bytes` 断言也红），撤回后全绿。
- 新演示 APK：`stage2/permission-demo.apk`，**45,860 字节**，SHA-256
  `c6f905e2bf541e5f724a95e0f3ec3c644113c6ea09b79fd4bb62ee164f2b092f`
  （旧包 45,816 字节 `9db71b0c…` 作废）；两次独立构建逐字节一致
  （构建约 1.9 秒）；新 classes.dex 1,556 字节，13 个段全部 %4==0
  （TYPE_LIST 1088、CLASS_DATA 1152、map_list 1396）。
- 三重验证（主机侧，最终二进制重验，全过）：
  1. `tiecc verify-apk --verbose`：**PASS**，9 项全 ok。
  2. Google `apksigner verify --verbose --min-sdk-version 26`：
     **Verifies**，v2 ✓、v3 ✓（v1 false 为自研签名既有形态）。
  3. `aapt2 dump xmltree` / `dump badging`：package、minSdk=26、
     targetSdk=35、CAMERA、hasCode=true、主 Activity、exported=true、
     configChanges=4000、launchMode=1、screenOrientation=-1，全部正确。
- 全量复验：**TOTAL: 1796 passed, 0 failed, 0 skipped**（基线 1535
  + dex 新增 261；native 566、binding 83、cli 73、dex 479、hir 10、
  ir 35、lexer 7、manifest 109、packaging 136、parser 8、permission 4、
  runtime 255、sema 30、e2e 1）。问候 APK 42,529 字节 `24caadd4…`
  不变。构建 0 警告。
- 真机待用户重验 V1–V7（W12，见下节）；主机全绿不代替真机。

## D-INT-35（真机第二次重验又失败：string_data 项间填充被 ART 当成空串头，已修）

- 编号：D-INT-35（提交前已核对，D-INT-32/33/34 均被占用，35 空闲）。
- 现象（用户 2026-12-02 13:23 logcat）：第二次重验仍启动闪退，
  `ClassNotFoundException: Didn't find class
  "com.example.permissiondemo.TieDirectActivity"`；Suppressed 变了：
  `Failure to verify dex file '.../base.apk': String longer than
  indicated size 0`。对齐报错已没，说明 D-INT-34 的段对齐生效了；
  这是 D-INT-34 修过头引入的新错。
- 根因（逐字节核对 1,556 字节旧 DEX）：29 个 string_ids 全部正确
  （size 与字节数一致，全 ASCII，都有 NUL 结尾）。问题在
  string_data 段内部：D-INT-34 把每个 string_data 项都按 4 字节对
  齐，项与项之间塞了 0x00 填充。例：字符串 [1] "I" 在 568，占 3 字
  节到 571，填充字节在 571，下一个字符串 [2] "L" 在 572。ART 是按
  顺序逐项走 string_data 段的：读到 571 的填充字节 0x00 就当成长度
  0 的字符串头，紧接着看到 572 的 'L'（0x4C，非零）→ 报错。结论：
  **string_data 项之间必须紧密排列、不留填充；4 字节对齐只做在段
  与段之间**（最后一段字符串结束后的填充再接 type_list）。
- 修复（发射器 `src/backend-dex/dex_emit.cpp`）：布局循环取消
  string_data 项间 `align4`，改为紧密排列；type_list 写前 `align4`
  保留（段边界对齐）；class_data / debug_info 项间 `align4` 保留
  ——它们是按 class_def.class_data_off / code_item.debug_info_off
  偏移访问的，不像 string_data 是顺序走的；W0 的 class_data 在
  290（%4=2）真机照样过是实证。
- 校验器（`src/backend-dex/dex_verify.cpp`，与发射器零共用）：新
  增校验项 105，断言 string_data 各项目连续（下一项偏移 == 上一
  项末尾 NUL 之后）且顺序与 string_ids 一致；保留 G14 的段级对齐
  断言（98、99–104、106/107、110）。
- 回归测试：
  - `tests/dex/test_dex_emit.cpp`：`test_section_alignment` 去掉
    逐项 %4==0 断言（已是错断言），改断言紧密排列（新增助手
    `check_string_data_tight`）；新增 `test_string_data_tightly_packed`
    ——方法名 a..e 五个 1 字符短串（每项 3 字节），断言至少 3 个
    3 字节项且紧密排列 + 独立校验通过。
  - `tests/dex/test_dex_verify.cpp`：新增
    `test_string_data_contiguity`——正向好 DEX 通过；负向在项 0
    与项 1 之间插 0 字节填充，须由 105 抓住。注：插 4 个 0 字节而
    不是 1 个——插 1 个会把 map_off 移歪 1 字节而先触发 98（map_off
    未对齐），掩盖待测的 105；插 4 个保持 map_off 对齐，失败唯一
    归因于 105；错法本质相同（项间出现 0x00 填充）。
  - 有效性验证：临时撤掉发射器修复（`git stash`）重跑，旧错法下
    新测试全红（`string_data 项不连续` + 校验项 105 抓住旧发射器
    输出，连既有 `verify_dex_bytes` 断言也红），撤回后全绿。
- 新演示 APK：`stage2/permission-demo.apk`，**45,828 字节**，SHA-256
  `baf3c915a0dc4f4dbfa76db7e83542d48eac84cece430c73852a235af0161f5e`
  （旧包 45,860 字节 `c6f905e2…` 作废）；两次独立构建逐字节一致
  （构建约 1.8 秒）；新 classes.dex 1,524 字节（少了 32 字节填充），
  29 个字符串零间隙紧密排列，13 个段全部 %4==0（TYPE_LIST 1056、
  CLASS_DATA 1120、map_list 1364）。
- 三重验证（主机侧，最终二进制重验，全过）：
  1. `tiecc verify-apk --verbose`：**PASS**，9 项全 ok。
  2. Google `apksigner verify --verbose --min-sdk-version 26`：
     **Verifies**，v2 ✓、v3 ✓（v1 false 为自研签名既有形态）。
  3. `aapt2 dump xmltree`：package、minSdk=26、targetSdk=35、
     CAMERA、hasCode=true、主 Activity、exported=true、
     configChanges=4000、launchMode=1、screenOrientation=-1，全部正确。
- 全量复验：**TOTAL: 1981 passed, 0 failed, 0 skipped**（基线 1796
  + dex 新增 185；native 566、binding 83、cli 73、dex 664、hir 10、
  ir 35、lexer 7、manifest 109、packaging 136、parser 8、permission 4、
  runtime 255、sema 30、e2e 1）。问候 APK 42,529 字节 `24caadd4…`
  不变。构建 0 警告。
- 真机待用户重验 V1–V7（W12，见下节）；主机全绿不代替真机。

## D-INT-36（真机第三次重验又失败：debug_info 段在 map 里登记错了类型码，已修）

- 编号：D-INT-36（提交前已核对，D-INT-32/33/34/35 均被占用，36 空闲）。
- 现象（用户 2026-12-02 13:38 logcat）：第三次重验仍启动闪退，
  `ClassNotFoundException: Didn't find class
  "com.example.permissiondemo.TieDirectActivity"`；Suppressed 又变了：
  `Failure to verify dex file '.../base.apk': Bad index for field
  annotation: e060001 >= 2`。对齐报错与字符串报错都已消失；这是第三
  个独立的 DEX 发射问题。
- 根因（逐字节核对 1,524 字节旧 DEX）：map_list 里有一条
  `TYPE_ANNOTATIONS_DIRECTORY (0x2006) size=5 off=1324`，但 1324 处
  的字节是 **debug_info 项**，不是 annotations_directory：
  code_item 的 debug_info_off 指向 1324、1332……共 5 项，每项 8 字
  节，1324..1364。两个 class_def 的 annotations_off 都是 0——这个
  DEX 里根本没有 annotations_directory，发射器把 debug_info 段在
  map 里登记错了类型码（应为 0x2003 TYPE_DEBUG_INFO_ITEM，写成了
  0x2006）。ART 信 map，把 debug_info 字节按 annotations_directory
  解析：第一个 field_idx 读出来就是字节 `01 00 06 0e` 的小端 u32 =
  0x0e060001，打印成 e060001，field_ids 只有 2 个 → 报错。与报错逐
  字节吻合。另注：class_data 里的 method_idx/field_idx 是差量编码
  （首项绝对值、后续是增量），核对时不要按绝对值读；code_item 之
  间有 4 字节对齐填充，不是紧密排列。
- 修复（发射器 `src/backend-dex/dex_emit.cpp`）：`kMapDebugInfo` 由
  0x2006 改为 0x2003，新增 `kMapAnnotationsDirectory = 0x2006`；
  class_def.annotations_off 向量化（第 2 段恒为 0），map 里只在某
  class_def.annotations_off 非 0 时才登记 0x2006 条目（第 2 段恒不
  登记）；核对 map 其余 12 条的类型码与段内容逐一相符（header、六
  张 id 表、type_list、class_data、code、string_data、map_list 全对，
  只有 debug_info 这一条错）。
- 校验器（`src/backend-dex/dex_verify.cpp`，与发射器零共用）：新增
  校验项 111（map 里的 debug_info 条目必须被某个
  code_item.debug_info_off 引用）、112（map 里的
  annotations_directory 条目必须被某个 class_def.annotations_off
  引用）、113（class_def 写了 annotations_off 但 map 里无 0x2006
  条目）、114（解析 annotations_directory 项，field_idx/method_idx
  对照 field_ids/method_ids 数量断言合法，报错文案与 ART 一致，如
  `Bad index for field annotation: e060001 >= 2`）。顺带订正同一张
  错表里的另一处：G14 对齐判断把 annotations_directory 写成 0x2007
  （不存在的码）改为 0x2006，debug_info 注释由 0x2006 改为 0x2003。
- 回归测试：
  - `tests/dex/test_dex_emit.cpp` 新增 `test_map_debug_info_type_code`：
    双载体 DEX 断言 map 含 0x2003、无 0x2006，13 条类型码不多不少，
    0x2003 条目偏移等于首个 debug_info_off，独立校验通过。
  - `tests/dex/test_dex_verify.cpp` 新增 `test_map_debug_info_type_code`
    与 `test_annotations_directory_indices`：正向好 DEX 通过；负向
    把 0x2003 条目类型码改回 0x2006，须由 112 抓住；手工拼一个带真
    实 annotations_directory 的 DEX（map 末尾追加 0x2006 条目、文件
    尾追加目录字节、class_def[0].annotations_off 指向它、
    file_size/data_size 修正、重算 checksum/signature）——合法
    field_idx/method_idx 通过，field_idx 与 method_idx 越界各一例
    须由 114 抓住，文案与 ART 一致。
  - 有效性验证：临时把发射器常量改回 0x2006 重跑，新测试全红
    （D-INT-36 断言 + 校验项 112 连既有断言也红），恢复后全绿。
- 新演示 APK：`stage2/permission-demo.apk`，**45,828 字节**，SHA-256
  `109313522e7dc1f12b5f7026ec841ac6a63ae9ad4b42f13e5c58b707dbc6a765`
  （旧包同为 45,828 字节 `baf3c915…` 作废——体积不变是因 map 条目数
  不变，只是类型码 0x2006→0x2003）；两次独立构建逐字节一致（构建
  约 1.9 秒）；新 classes.dex 1,524 字节，map 13 条：debug_info 登
  记为 0x2003（1324 处），无 0x2006 条目，全部 %4==0。
- 三重验证（主机侧，最终二进制重验，全过）：
  1. `tiecc verify-apk --verbose`：**PASS**，9 项全 ok。
  2. Google `apksigner verify --verbose --min-sdk-version 26`：
     **Verifies**，v2 ✓、v3 ✓（v1 false 为自研签名既有形态）。
  3. `aapt2 dump xmltree`：package、minSdk=26、targetSdk=35、
     CAMERA、hasCode=true、主 Activity、exported=true、
     configChanges=4000、launchMode=1、screenOrientation=-1，全部正确。
- 全量复验：**TOTAL: 2044 passed, 0 failed, 0 skipped**（基线 1981
  + dex 新增 63；native 566、binding 83、cli 73、dex 727、hir 10、
  ir 35、lexer 7、manifest 109、packaging 136、parser 8、permission 4、
  runtime 255、sema 30、e2e 1）。问候 APK 42,529 字节 `24caadd4…`
  不变。构建 0 警告。
- 真机待用户重验 V1–V7（W12，见下节）；主机全绿不代替真机。

## D-INT-37（真机第四次重验又失败：debug_info 项间填充把 ART 的逐项解析带偏，已修）

- 编号：D-INT-37（提交前已核对，全仓无撞号）。
- 现象（用户 2026-12-02 13:57 logcat）：第四次重验仍启动闪退，
  `ClassNotFoundException: Didn't find class
  "com.example.permissiondemo.TieDirectActivity"`；Suppressed 又变了：
  `Failure to verify dex file '.../base.apk': Section overlap or
  out-of-order map: 55f, 554`。前三个错（段对齐、字符串、map 类型码）
  都已消失；这是 D-INT-34 那轮 blanket 对齐留下的第四个后遗症。
- 根因（逐字节核对 1,524 字节旧 DEX）：debug_info 项每项内容只有 6
  字节（line_start 1 字节 + parameters_size 1 字节 + RESTART_LOCAL 2
  字节 + SET_PROLOGUE_END 1 字节 + END_SEQUENCE 1 字节），但 D-INT-34
  给每项补了 align4，项与项之间隔了 2 个 0x00 填充，5 项占
  1324..1364（间距 8 字节）。ART 的 CheckMap 按顺序逐项解析
  debug_info 段算段尾（读 line_start、参数、opcode 直到
  END_SEQUENCE，再读下一项）；填充字节把解析带偏了，逐项算过，走
  偏后的段尾恰好落在 1375（0x55f），超过了下一段 map_list 的开头
  1364（0x554）→ 报错 `Section overlap or out-of-order map: 55f,
  554`，数值逐字节吻合（Python 按规范操作码表模拟，从 1324 起逐项
  解析，走偏终点恰好是 1375）。
- 教训链：D-INT-34 把 align4 blanket 铺到所有段的“项”上；
  string_data 项间填充爆了 D-INT-35，debug_info 项间填充爆了
  D-INT-37。
- 一次清干净（四个顺序走的段逐一核对，确认项间零填充）：
  - string_data：D-INT-35 已改为紧密排列，无残留。
  - type_list：**保留逐项 align4**。任务书称“type_list 项间零填
    充”是错的，未照做——实测真实 d8/R8 编出的 DEX
    （`~/workspace/apk-analysis/work/dex/classes.dex`，9,223,648 字
    节，18 个 map 条目）：type_list 9,454 项逐项 4 字节对齐（6 字节
    项后补 2 字节填充，全部 %4==0）。type_list 是按偏移访问的段，
    逐项对齐正确，不能打包。
  - class_data：改为段首 align4 一次、项间紧密排列（d8 实测：
    7,625 项间隙全为 0）。
  - debug_info：改为仅当存在非空项时段首 align4 一次、项间紧密
    排列（d8 实测：4,287 项间隙全为 0；string_data 68,134 项间隙
    全为 0）。
  - code_item：项间对齐保留（按偏移访问，G14 要求 code_item 4 字
    节对齐；code[1] 之后本来就有 2 字节间隙 1226→1228，ART 照样过）。
  - d8 实测还定出 ART 的原谓词：debug_info 段走完终点
    5,576,650，下一段 type_list 在 5,576,652，中间 2 字节零填充，
    ART 照样放过——原谓词是 walked_end <= 下一段开头且间隙全为
    零，不是等式断言。校验器按此写，不比 ART 更严（D-INT-34 教训）。
- 修复（发射器 `src/backend-dex/dex_emit.cpp`，布局循环）：type_list
  保持逐项 align4（注释写明 d8 实测证据与 106/107 要求）；class_data
  改为段首 align4 一次、项间紧密；debug_info 改为仅当存在非空项时
  段首 align4 一次、项间紧密；code_item 不动。
- 校验器（`src/backend-dex/dex_verify.cpp`，与发射器零共用，新增
  校验项 115/116/117；保留已有的 105 与 111–114）：
  - 115 debug_info：按规范操作码表从 map 登记处（0x2003）起逐项
    解析 `size` 项；段尾断言用 ART 原谓词（walked_end > 下一段开
    头时报 `Section overlap or out-of-order map: <hex>, <hex>`，文
    案与 ART 一致；否则间隙须全为零）。
  - 116 class_data：从最小的 class_def.class_data_off 起逐项解析
    `size` 项（不用 map 登记的偏移——`test_misaligned_sections`
    把 map 里的 class_data 偏移 +1 后仍须放过）；段尾断言同 115。
  - 117 type_list：从 map 登记处起逐项 align4 前进，断言每项偏移
    %4==0、段尾衔接（不断言连续，与 106/107 同源）。
  - 115/116 不另设“逐项末尾等于下一引用偏移”的边界断言：顺序走
    查本身就是连续性断言，保留边界断言会先报“项不连续”而掩盖
    ART 的 overlap 文案。
- 回归测试：
  - `tests/dex/test_dex_emit.cpp`：在 `check_string_data_tight` 旁
    新增 `parse_debug_info_item_test`（测试侧独立拼写规范操作码
    表）与 `check_debug_info_tight`（逐项解析断言连续、段尾对齐到
    map_off、间隙全零）；`test_section_alignment` 的 `check_aligned`
    改为只断言 code_off %4==0，删掉 debug_off %4==0，改为调
    `check_debug_info_tight`；新增 `test_debug_info_tightly_packed`
    （一个类含 3 个静态方法 m1/m2/m3，debug_line 分别为 1/42/200，
    项长 6/6/7 字节，覆盖 %4 余数 2 与 3；断言至少一项长度非 4 倍数、
    紧密排列、独立校验器通过）。
  - `tests/dex/test_dex_verify.cpp`：新增 `test_debug_info_contiguity`
    （正向好 DEX 通过；负向在 debug_info 项 0..n-2 末尾各插 2 个
    0x00 填充——D-INT-34 的逐项 align4 错法原样复现——修正后续
    debug_info_off、map_off、data_size、file_size、MAP_LIST 自指，
    重算 checksum/signature，断言校验项 115 以 ART 的 overlap 文案
    抓住）与 `test_class_data_contiguity`（正向双载体 DEX 通过；负
    向在 class_data 项 0 末尾插 4 个 0x00 填充，修正
    class_def[1].class_data_off、全部 code_off（uleb 原地重写）、
    全部 debug_info_off、map 的 code/debug_info/map_list 条目、
    data_size、file_size，重算，断言校验项 116 抓住）；117 只做正
    向覆盖（好 DEX 通过）+ 发射侧断言，负向难以隔离（type_list 内
    容处处被引用，改动会先触发别的校验项；已有
    `test_misaligned_sections` 经 110 覆盖 type_list 未对齐）。
    负向用例的教训：只改头里的 map_off 不够，map 条目 MAP_LIST
    自指（0x1000 条目的 off 须等于新 map_off）也要同步改，否则先
    报 92 掩盖待测项；class_data 负向须按新 map_off 读条目（map
    本身已后移）。
  - 有效性验证：临时撤掉发射器修复重跑，新测试全红（dex_emit
    617/636：新 tight 断言 + 既有 verify 集成断言红；dex_verify
    115/116 正向红），恢复后全绿。
- 新演示 APK：`stage2/permission-demo.apk`，**45,820 字节**，SHA-256
  `a75aa90660ec6023e33ec2ae74f0e4b8930e13e074917b976e8886b04f650e7e`
  （旧包 45,828 字节 `10931352…` 作废）；两次独立构建逐字节一致
  （构建约 2.0 秒 / 1.1 秒）；新 classes.dex 1,516 字节（少了 8 字
  节：5 项 × 2 字节填充 − 段尾 2 字节对齐），debug_info 1324..1354
  （5 项 × 6 字节零间隙），段尾 2 字节零填充到 map 1356，map 13 条：
  debug_info 0x2003（1324 处），type_list 1056、class_data 1120、
  string_data 560 不变。
- 三重验证（主机侧，最终二进制重验，全过）：
  1. `tiecc verify-apk --verbose`：**PASS**，9 项全 ok。
  2. Google `apksigner verify --verbose --min-sdk-version 26`：
     **Verifies**，v2 ✓、v3 ✓（v1 false 为自研签名既有形态）。注：
     `/tmp/bt34` 在 VM 重启时又被清掉，本轮用的是
     `~/workspace/aster-tiecode-plugin/tools/android-14/` 下的
     build-tools r34；aapt2 新版须用 `aapt2 dump xmltree <apk>
     --file AndroidManifest.xml` 形态。
  3. `aapt2 dump xmltree`：package、minSdk=26、targetSdk=35、
     CAMERA、hasCode=true、主 Activity、exported=true、
     configChanges=4000、launchMode=1、screenOrientation=-1、
     lib_name=权限演示，全部正确。
- 全量复验：**TOTAL: 2128 passed, 0 failed, 0 skipped**（基线 2044
  + dex 新增 84；native 566、binding 83、cli 73、dex 727→811、hir
  10、ir 35、lexer 7、manifest 109、packaging 136、parser 8、
  permission 4、runtime 255、sema 30、e2e 1）。问候 APK 42,529 字节
  `24caadd4…` 不变。构建 0 警告。
- 真机待用户重验 V1–V7（W12，见下节）；主机全绿不代替真机。
- 发射器铁律（D-INT-34/35/37 三轮的结论，写死）：**顺序走的段
  （string_data、class_data、debug_info）项间禁填充，紧密排列，
  4 字节对齐只做在段边界**；type_list 例外——按偏移访问，逐项 4
  字节对齐（d8 实测 9,454 项全 %4==0 为证）；code_item 逐项 4 字节
  对齐（按偏移访问，G14 要求）。校验器用 ART 原谓词（walked_end
  <= 下一段开头且间隙全零）而非等式断言，不得比 ART 更严。
- 未动（顺带发现，不属本次任务）：`src/backend-dex/dex_debug.cpp`
  里常量名是错的（kDbgSetPrologueEnd = 0x06，规范里 0x06 是
  DBG_RESTART_LOCAL，带 1 个 uleb 操作数；0x07 才是
  SET_PROLOGUE_END）——但发射字节本身与规范解析一致（0x06 的操作
  数字节恰好就是特殊操作码字节，两种读法落在同一边界），且校验器
  既有的逐项解码用同款表、对当前发射形态边界一致，故只修项间填充，
  不顺手改名。

## D-INT-38（真机第五次重验又失败：35c invoke 的 A 与 G 半字节写反，已修）

- 编号：D-INT-38（提交前已核对，全仓无撞号）。
- 现象（用户 2026-12-02 15:00 logcat）：第五次重验 DEX 终于能加载
  了（不再是 "Failure to verify dex file" / ClassNotFoundException），
  但启动仍闪退，改成方法校验错：
  `java.lang.VerifyError: Verifier rejected class
  com.example.permissiondemo.TieDirectActivity: void
  ...<init>(): [0xFFFFFFFF] invalid arg count (0) in invoke-direct`；
  `onActivityResult` 与 `onRequestPermissionsResult` 同样是
  invoke-super 的 `invalid arg count (0)`。
- 根因（逐字节核对 1,516 字节旧 DEX）：发射器写 35c 格式 invoke
  指令时把 A 与 G 两个半字节写反了——规范是 unit0 = opcode |
  (G << 8) | (A << 12)，A（参数个数）在 bits 12–15，G（第 5 个参数
  寄存器）在 bits 8–11；发射器写成 A << 8 | G << 12，A 永远是 0，
  参数个数被写进了 G。实测：`<init>` 里调 super `<init>` 的
  invoke-direct 三个字是 `0170 0001 0000`（应为 `1070 …`）；
  invoke-super 是 `046f 0002 5432`（应为 `406f …`，寄存器字
  0x5432 是对的，ins=4，this 在 v2）。ART 按方法原型要求参数个数
  （`<init>` 要 1 个 this，onActivityResult /
  onRequestPermissionsResult 各要 4 个），读到 A=0 就报
  `invalid arg count (0)`。五个 code_item 里所有 invoke 都是同一错法。
  错的注释与错的代码互相印证：`invoke_unit0` 的注释也写着
  `opcode | (A << 8) | (G << 12)`，三份独立拼写的 opcode 表只覆盖
  了 opcode 字节，没覆盖半字节布局——半字节布局是第四张表，之前
  无人核对。
- 顺带发现的第二处（同一批指令，同一错类）：两处 5 参数
  invoke-static 的 F/G 寄存器也写反了——代码是
  `invoke_unit0(kOpInvokeStatic, 5, 4)` + `invoke_unit2(0, 1, 3, 5)`，
  即第 4 个参数取 v5、第 5 个取 v4；但注释写的是
  `{v0,v1,v3,v4,v5}`，描述符 `(JI[Ljava/lang/String;[I)V` 与
  native 侧 `td_on_permission_result(env, clazz, handle,
  request_code, permissions /* String[] */, grant_results /* int[]
  */)` 都要求 String[] 在前、int[] 在后（onActivityResult 同理：
  `(JIILandroid/content/Intent;)V`，int 在前、Intent 在后）。只修
  A/G 的话，ART 下一步会报参数类型不符，故一并改成 F=v4、G=v5。
- 修复（发射器 `src/backend-dex/carrier_templates.cpp`）：
  `invoke_unit0` 改成 `opcode | (reg_g << 8) | (arg_count << 12)`，
  注释同步改成规范写法；两处 5 参数调用点改成
  `invoke_unit0(kOpInvokeStatic, 5, 5)` +
  `invoke_unit2(0, 1, 3, 4)`，寄存器顺序与描述符一致。
- 发射器自验（`src/backend-dex/dex_emit.cpp`，新增 bad 48/49）：
  opcode 表补 0x72（invoke-interface）与 0x74–0x78（invoke-*/range）；
  逐指令断言 35c/3rc 的参数个数与寄存器范围（按描述符独立解析，
  不与校验器共用——`proto_arg_regs` 只读
  `DexRefTables::MethodRef::proto` 描述符串）。
- 校验器（`src/backend-dex/dex_verify.cpp`，与发射器零共用，新增
  校验项 118–121）：
  - 118：35c 的 A 与原型要求的参数寄存器数不符（J/D 各占 2 个，
    其余 1 个，非静态另加 1 个 this；A <= 5）。报错文案与 ART 一致：
    `invalid arg count (N) in invoke-<kind>`。
  - 119：35c 参数寄存器超出 registers_size。
  - 120：3rc 个数不符（个数在 unit0 的 bits 8–15）。
  - 121：3rc 首寄存器超出 registers_size。
  - opcode 表补 0x72 与 0x74–0x78；invoke-super/static 的同名同
    proto / 同类断言扩展到 range 形态（0x75/0x77）；move-result 紧跟
    invoke 的判定覆盖 0x72 与 0x74–0x78。
- 回归测试：
  - `tests/dex/test_carrier_templates.cpp`：硬编码期望字全部改成
    正确字节（0x0170→0x1070、0x046f→0x406f、0x4571→0x5571、
    0x5310→0x4310、0x016e→0x106e、0x0371→0x3071）——这些期望字
    本身就是旧错法的编码，测试与发射器错在同一处，D-INT-30 的教训
    重演：期望字须对照规范逐项核对，不能只抄发射器输出。
  - `tests/dex/test_dex_verify.cpp`：新增
    `test_invoke_arg_count_trap`（逐形态断言 word0 精确字节；负向：
    A=0 的 35c 旧字节（0x0170/0x046f 原样复现）、参数寄存器越界、
    invoke-interface A=0、range count 错、range 首寄存器越界；正向：
    invoke-interface 与 range 的等价改写通过；只重算
    checksum/signature 对照通过）。
  - 撤掉发射器修复复验：模板测试 5 处红（94/99），证明新测试能
    抓住旧错法；校验测试整套因发射器自验拒绝出包（bad 48）而拿不
    到夹具 DEX——旧错法在发射层即被拦住，校验层的负向对照以篡改
    字节用例为准（与 D-INT-30 同款做法）。
- 新 DEX（1,516 字节）invoke 字全对：`<init>` `1070`；
  invoke-super `406f` + `5432`；invoke-static 5 参数 `5571` +
  `4310`；invoke-virtual `106e`；invoke-static 3 参数 `3071` +
  `0210`。
- 全量复验：**TOTAL: 2143 passed, 0 failed, 0 skipped**（基线 2128
  + dex 新增 15；native 566、binding 83、cli 73、dex 811→826、hir
  10、ir 35、lexer 7、manifest 109、packaging 136、parser 8、
  permission 4、runtime 255、sema 30、e2e 1）。问候 APK 42,529 字节
  `24caadd4…` 不变。构建 0 警告。
- 新演示 APK：`stage2/permission-demo.apk`，**45,820 字节**，
  SHA-256
  `f3c514366abd8ec131cdcbedb40d0ab98f12c6799c71d33c3b9217e731c9469e`
  （旧包同为 45,820 字节 `a75aa906…` 作废——体积不变是因只改了
  指令字）。两次独立构建逐字节一致。三重验证全过：tiecc
  verify-apk PASS（9 项）；apksigner Verifies，v2 ✓、v3 ✓（v1
  false 为自研签名既有形态）；aapt2：package、minSdk=26、
  targetSdk=35、CAMERA、hasCode=true、主 Activity、exported=true、
  configChanges=4000、launchMode=1、screenOrientation=-1，全部正确。
- 真机待用户重验 V1–V7（W12，见下节）；主机全绿不代替真机。

## D-INT-39（真机第六次重验又失败：ZIP 条目缺 UTF-8 标志，中文 .so 名被按 CP437 解码，已修）

- **订正（D-INT-40，真机 `ls` 证据）**：本节的 CP437 误读机制已被证伪——
  用户 2026-12-02 15:50 在真机 root 下 `ls` 应用目录，输出只有
  `base.apk oat`，根本没有 `lib/` 目录：安装器压根没解出 .so，不是解
  出来名字写错了。真正机制见 D-INT-40：安装器直接跳过非 ASCII 文件名
  的 .so 条目，.so 从未落盘。flag 修复本身保留（ZIP 规范正确做法，
  对将来其它非 ASCII 条目名仍有意义），但它不是这次的解法；解法是
  D-INT-40 的 ASCII 库名。第 22 节的 22b 夹具已随之改写（中文 so_name
  的包不再自验通过，改由 V-S8 抓住；见 D-INT-40 回归测试）。代码里
  V-S4/V-S5 与 `zip_writer.h` 注释的 CP437 表述已同步订正。
- 编号：D-INT-39（提交前已核对，全仓无撞号）。
- 现象（用户 2026-12-02 15:25 logcat）：第六次重验 DEX 已能加载、
  类已能实例化（不再是 dex 校验错 / VerifyError），但启动仍闪退，
  改成 NativeActivity.onCreate 里的错：
  `java.lang.RuntimeException: Unable to start activity ...:
  java.lang.IllegalArgumentException: Unable to find native library
  权限演示`；`Caused by: ... at
  android.app.NativeActivity.onCreate(NativeActivity.java:164)`——即
  `System.loadLibrary("权限演示")` 找不到 `lib权限演示.so`。
- 根因（逐字节核对新 APK）：APK 里 .so 条目的名字节是正确的
  UTF-8：`lib/arm64-v8a/lib` + `e6 9d 83 e9 99 90 e6 bc 94 e7 a4 ba`
  + `.so`（即 `lib权限演示.so`），method=0（STORED），在
  `lib/arm64-v8a/` 下，ABI 目录是对的；清单里的
  `android.app.lib_name` 也是 `权限演示`，与 .so 的意图名字一致。
  但 local header 与 central directory 里该条目的 general purpose
  flag 都是 **0x0000，UTF-8 标志位（bit 11，0x0800）没置**。按 ZIP
  规范，bit 11 不置时文件名按 CP437 解码；Android 安装时按 CP437
  解码，解出来的 .so 落盘名字是
  `libµ¥âΘÖÉµ╝öτñ║.so`（CP437 误读再转 UTF-8），与
  `lib权限演示.so` 对不上，loadLibrary 找不到。问候 APK 能过是因
  为它的 .so 是 ASCII 名 `libgreeting.so`，不需要该标志——这是第一
  个非 ASCII 的 .so 文件名，所以现在才爆。
- 修复（打包器 `src/packaging/zip_writer.*`）：`assemble_zip` 写
  local header 与 central directory 时 flags 一律置 0x0800
  （`kZipFlagUtf8`，所有条目都置；ASCII 名两种解码结果相同，不受
  影响）。v1 签名重建同样走 `assemble_zip`（`signer.cpp` 从条目名
  + 数据重建 specs，不带 flags），故签名后包的标志也对；v2/v3 只
  插签名块、改 EOCD 偏移，不动条目。改 flag 位不改条目数据，v1
  签名（MANIFEST.MF 只含条目数据摘要）不受影响；包是打包时先写、
  签名在后，顺序不变。`parse_zip_central` 新增 `local_flags` 字段
  （读 local header +6 处），供校验器对照两处。
- 校验器（`src/packaging/apk_verify.*`，与打包器零共用）：
  - V-S4 zip 结构行：名字节含非 ASCII（任一字节 >= 0x80）的条目，
    local header 与 central directory 的 bit 11 必须都置，否则
    FAIL（指明缺在哪一处）。
  - V-S5：`lib/arm64-v8a/lib<lib_name>.so` 须存在（原有）之外，若
    lib_name 含非 ASCII 字节，该 .so 条目的两处 bit 11 也必须都置，
    否则 FAIL（文案点明 CP437 解码后果与 loadLibrary）。
  - 未动 `binding/zip_reader.cpp`（只读 AAR/JAR，不走安装路径；
    只查 bit 0 加密位，bit 11 不影响它）。
- 回归测试（`tests/packaging/test_packaging.cpp`，第 22 节，17 例）：
  - `utf8flag: assemble` / `parse back` / `bit 11 set in local +
    central of every entry` / `Chinese .so name bytes round-trip` /
    `local header flags are 0x0800 on disk`（local flags 直接读字节，
    不经解析器，与解析器不共用同一误读）。
  - 全 APK：中文 so_name（`权限演示`）出包 + 自验通过；
    `built .so entry has bit 11 in both headers`。
  - 负向：清掉 bit 11（两处、只 local、只 central 各一例）须使
    自验失败；两处都清时 V-S4 与 V-S5 都 FAIL，单清一处时 V-S4
    FAIL。
  - 撤掉打包器修复复验：新测试 4 处红（`bit 11 set ...`、
    `local header flags ...`、`apk builds`、`apk available for
    tamper`——build_apk 内含自验门禁，V-S4/V-S5 一 FAIL 构建即停，
    故其余 9 例因无 APK 可验而跳过；负向对照以 22c 篡改字节用例为
    准，与 D-INT-30 同款做法），恢复后全绿。
- 全量复验：**TOTAL: 2160 passed, 0 failed, 0 skipped**（基线 2143
  + packaging 新增 17；native 566、binding 83、cli 73、dex 826、hir
  10、ir 35、lexer 7、manifest 109、packaging 136→153、parser 8、
  permission 4、runtime 255、sema 30、e2e 1）。问候 APK 仍为 42,529
  字节，但 e2e 重建后的 SHA 变了（`f492cd51…`，旧 `24caadd4…`）——
  所有条目都多了 0x0800 标志位，字节变了是预期内的，体积不变。
  构建 0 警告。
- 新演示 APK：`stage2/permission-demo.apk`，**45,820 字节**，
  SHA-256
  `e432f013fee43b1eca491a3dc6dfb0d0466c2b198c5b81359a1b77319d5443f0`
  （旧包同为 45,820 字节 `f3c51436…` 作废——体积不变是因只改了
  flag 位）。两次独立构建逐字节一致（约 2.3 秒）。Python zipfile
  复核：6 个条目 flag 均为 0800，`lib/arm64-v8a/lib权限演示.so` 在
  名单内且能读出 33,384 字节 ELF。三重验证全过：tiecc verify-apk
  PASS（9 项）；apksigner Verifies，v2 ✓、v3 ✓（v1 false 为自研签
  名既有形态）；aapt2：package、minSdk=26、targetSdk=35、CAMERA、
  hasCode=true、主 Activity、exported=true、configChanges=4000、
  launchMode=1、screenOrientation=-1，全部正确。
- 真机待用户重验 V1–V7（W12，见下节）；主机全绿不代替真机。

## D-INT-40（真机第七次重验又失败：安装器跳过非 ASCII .so 条目，根本没解压，已修）

- 编号：D-INT-40（提交前已核对，全仓无撞号）。
- 现象（用户 2026-12-02 15:41 logcat）：第七次重验报错与上轮一字不差，
  仍是 `Unable to find native library 权限演示`；但新包已逐字节核过——
  local header 与 central directory 的 flag 全是 0x0800、名字节正确、
  .so 数据偏移 4096 已对齐、清单 lib_name 值确为 `权限演示`、无
  extractNativeLibs（默认解压），所以 D-INT-39 的 CP437 解释已被证伪
  或用户测的仍是旧包。
- 决定性证据（用户 2026-12-02 15:50 真机 root 下 `ls`）：
  `/data/app/~~AI1eQA2AKWGBdvrv_Il6kg==/com.example.permissiondemo-ha-oJAtIBaNpRirKcsiRGA==/`
  输出只有 `base.apk oat`——根本没有 `lib/` 目录。安装器压根没解出
  .so，不是解出来名字写错了。结论：Android 16 安装器在扫描原生库时
  直接跳过了非 ASCII 文件名的 .so 条目，.so 从未落盘，
  `System.loadLibrary("权限演示")` 无库可找。问候 APK（ASCII 名
  libgreeting.so）能过，就是对照。
- 修复（库名派生，`src/cli/options.*` + `src/cli/driver.cpp`）：
  新增 `deriveAsciiSoName(package_name, fallback)`：.so 文件名与清单
  `android.app.lib_name` 一律用 ASCII 安全名，规则为包名最后一段
  （问候 `com.example.greeting` → `greeting`，与现有行为一致；权限
  演示 `com.example.permissiondemo` → `permissiondemo`，即
  `libpermissiondemo.so`、lib_name `permissiondemo`）；包名为空时用
  `derivePackageSegment` 对 fallback（工程名/`--output-name`）做
  ASCII 清洗；最后一段本身含非 ASCII 时同样清洗。driver 改为
  `manifest_decl.so_name = deriveAsciiSoName(cfg.package, out_name)`；
  清单的 `android:label` 仍保持中文 `权限演示`，只改内部库名。
  D-INT-39 的 flag 修复保留（`kZipFlagUtf8`，所有条目仍置 0x0800）。
- 校验器（`src/packaging/apk_verify.*`，与打包器零共用）：
  - 新增 V-S8（PKG-447，空闲码已核对）：`lib/<abi>/` 下的 .so 条目名
    必须是 ASCII，且清单 `android.app.lib_name` 必须是 ASCII（为空时
    跳过后一项，由 V-S5 覆盖缺 lib_name）；任一违反即 FAIL。“lib_name
    指向的 .so 须存在”仍由 V-S5 负责，不重复。
  - `tiecc verify-apk` 打印表随之扩展：V-S1..V-S8、10 行，新增
    `.so 名字 ASCII` 行（排在 `.so 动态依赖` 之后）；
    `cmd_verify_apk.*` 的 by_id 表与完整性检查改为 1..8。
  - D-INT-39 的机制说明已订正：V-S4/V-S5 与 `zip_writer.h` 注释里的
    CP437 表述改为“安装器跳过非 ASCII .so 条目（真机 ls 证据）”，
    flag 检查本身保留（ZIP 规范要求）。
- 回归测试：
  - 打包套件第 22 节改写：22b 夹具改走 `assemble_zip` + `sign_apk`
    直接出包（绕开 Packaging 的自验门禁），中文 so_name 的包自验
    须在 V-S8 上 FAIL，同时 V-S4/V-S5 仍通过（标志位已置）；22c
    篡改字节用例不变（清标志位仍使 V-S4/V-S5 FAIL）。
  - 打包套件新增第 23 节（D-INT-40，20 例）：23a 中文 label 全包，
    so_name permissiondemo——出包 + 自验通过（8 项），.so 条目是
    libpermissiondemo.so、无中文 .so 条目，AXML 回读 lib_name 是
    permissiondemo、label 仍是 权限演示，V-S5 明细含
    `lib_name=permissiondemo`；23b 中文 so_name 直接调
    Packaging::build_apk 须被拒（空包 + PKG-447）；23c
    deriveAsciiSoName 单元 7 例（包名最后一段优先、greeting 不变、
    下划线段原样、空包名回落清洗、ASCII 回落小写化、非 ASCII 末段
    清洗、数字开头段去数字）。
  - 其余 3 处 `vr.items.size() == 7` 断言改为 8（apk/dexapk/nosign）。
  - CLI 套件 verify-apk 黄金输出对照改为 10 行（新增 `.so 名字 ASCII`
    行，9 个用例的状态表各补一项；bad_libname 的 lib_name 是 ASCII
    的 "other"，V-S8 为 ok）——初版全量曾因此红 9 例（全是 CLI 的
    verify-apk 黄金对照），补齐状态表后全绿。
  - 权限端到端：verify-apk 由 9 行改为 10 行（用例改名
    test-perm-verify-apk-10），新增 test-perm-so-name-ascii（.so 条
    目确为 libpermissiondemo.so、lib_name=permissiondemo、无中文
    .so 条目）；e2e 问候 .so 断言收紧为确为 libgreeting.so。
  - 负向对照即 22b 夹具本身（旧形态字节进新校验器，V-S8 FAIL）与
    23b（中文 so_name 被拒），新校验项抓住旧错法已由这两例证明。
- 全量复验：**TOTAL: 2187 passed, 0 failed, 0 skipped**（基线 2160
  +27：packaging 153→179（+26）、permission 4→5（+1）；native 566、
  binding 83、cli 73、dex 826、hir 10、ir 35、lexer 7、manifest 109、
  parser 8、runtime 255、sema 30、e2e 1）。构建 0 警告。
- 新演示 APK：`stage2/permission-demo.apk`，**45,782 字节**，SHA-256
  `0afbf6f7d856769e90fddae54e30bfe3b182c3271b7653305b19c288407ac85f`
  （旧包 45,820 字节 `e432f013…` 作废——体积变小 38 字节是因 .so 条目
  名与清单字符串长度变化及对齐填充变化）。两次独立构建逐字节一致。
  Python zipfile 复核：6 个条目 flag 均为 0800，.so 条目是
  `lib/arm64-v8a/libpermissiondemo.so`。三重验证全过：tiecc verify-apk
  PASS（10 项，新增 `.so 名字 ASCII：ok（lib_name=permissiondemo）`）；
  apksigner Verifies，v2 ✓、v3 ✓（v1 false 为自研签名既有形态）；
  aapt2：package、minSdk=26、targetSdk=35、CAMERA、hasCode=true、主
  Activity、exported=true、configChanges=4000、launchMode=1、
  screenOrientation=-1、lib_name=`permissiondemo`、label=`权限演示`，
  全部正确。
- 真机待用户重验 V1–V7（W12，见下节）；主机全绿不代替真机。

## D-INT-41（真机第八次重验：启动已通但 CAMERA 弹窗没出现，已修）

- 编号：D-INT-41（提交前已核对，全仓无撞号）。
- 现象（用户 2026-12-02 16:19 报 + 上传 logcat
  `02_12-16-17-33_327_0_ngay.log`，119 行）：新包 `0afbf6f7…` 全新
  安装目录；`nativeloader: Load .../lib/arm64/libpermissiondemo.so
  ... : ok`，TieDirectActivity 正常 launch/start/resume，全 log 无
  FATAL、无 VerifyError、无 ClassNotFound——V1、V2 过。但启动后
  CAMERA 系统弹窗没出现（V3 失败），用户另报黑屏；整份 log 零条
  TieDirect 标签行、零条“权限结果”行；Activity 在启动约 4 秒后
  pause/stop（用户见黑屏无弹窗后离开应用）。
- 黑屏是本阶段预期状态（无绘制 API，与第 1 阶段问候程序的 V3 退化
  “控制台形态 + APK 空壳”一致），不是本次任务的修复对象。
- 诊断（按顺序，四步全查完）：
  1. 演示工程 `examples/permission-demo/src/main.t`：创建完毕里确实
     调了 `注册广播接收器("com.example.permissiondemo.PING")` 与
     `请求权限("android.permission.CAMERA")`；sema 把后者决议为
     CallBuiltin `td_request_permission`（事件号 = 申请权限完毕的
     事件号、请求码按调用点确定性分配），IR 层另传接收者句柄 + 隐藏
     参数（`src/ir/ir_builder.cpp` 1574–1620 行附近）。
  2. 运行时入口分发：出包 .so 反汇编证实——
     `ANativeActivity_onCreate`（0x4fa0）依次 `bl td_input_init` →
     `td_alloc` → `__td_init` → `td_set_activity_handle` → 创建完毕
     处理函数；`__td_init`（0x4b70）三次 `td_event_register`
     （事件 1 创建完毕、2 申请权限完毕、4 获得广播）；创建完毕处理
     函数（0x4c60）`bl td_register_receiver`（事件号 4）与
     `bl td_request_permission`（事件号 2、请求码 1）。分发链本身
     没断。
  3. `td_request_permission` 的 JNI 路径：实现本身完整（查已授予 →
     同步发事件；否则登记 pending → 建 String[] →
     `Activity.requestPermissions`），但入口处 `td_jni_env()` 返回
     NULL 即静默 return 0（无任何 log）。`g_td_java_vm` 全仓只在
     `JNI_OnLoad` 里赋值（`src/runtime/td_runtime.c` 667/676 行）；
     而 NativeActivity 是经 `android_dlopen_ext`（类加载器名字空间）
     加载 .so，不走 `System.loadLibrary`，VM 从不调 `JNI_OnLoad`。
     旁证：用户 logcat 里 `nativeloader: Load ... using class loader
     ns clns-9 (caller=<unknown>): ok`——正是 android_dlopen_ext 的
     加载路径（调用方未知，非 Java 层 loadLibrary）。于是
     `td_jni_env()` 恒为 NULL，`td_request_permission` 与
     `td_register_receiver` 双双静默 return 0；`td_set_activity_handle`
     也在 env==NULL 处提前返回，mNativeHandle 没写上（有全局句柄
     兜底）；`td_jni_init_cache()` 从未跑过，8 个缓存槽全是 0。以上
     五处静默失败与“零条 TieDirect 行”严丝合缝。
  4. 载体模板请求侧：结果回调（onRequestPermissionsResult → native
     转发器）早已接线，但发起请求的那一侧没有任何别的调用方——唯一
     的发起路径就是第 2 步的创建完毕处理函数 →
     `td_request_permission`，断点就在第 3 步的 NULL env。
  - 根因一句话：设计全线假设 `JNI_OnLoad` 会跑（STAGE2-DESIGN.md
    §1.2.2、§3.3、§4 与第 1 阶段 §4.5：“JavaVM* 由 JNI_OnLoad
    保存”），但 NativeActivity 加载 .so 不触发 `JNI_OnLoad`，
    `g_td_java_vm` 恒为 NULL，所有 JNI 内置静默失败。
  - 顺带闭合第 1 阶段悬案：`td_print`（文本.输出）在 Android 下走
    `__android_log_print`（标签 TieDirect），不是 stdout——问候程序
    的“你好 TieDirect”没被用户确认过是验证口径问题（从未有人在真
    机上跑 `logcat -s TieDirect` 核对），不是代码问题；演示程序的
    处理函数经反汇编证实会跑，修好 VM 后 V4/V5 的“权限结果 …”行
    会出现在 logcat 里。
- 修复（`src/runtime/td_runtime.c` + `td_runtime.h`）：
  - `td_input_init`：取 `act->vm`（NDK 结构，vm 在 +8 偏移）存进
    `g_td_java_vm`，随即调 `td_jni_init_cache()`（幂等，有
    `g_td_jni_cache_ready` 守卫）。跑在主线程、在 `__td_init` 与创建
    完毕处理函数之前，所以处理函数的每次 JNI 调用都有 live env。
    `act->vm == NULL` 时跳过（宿主测试的 fake activity 无 vm，保持
    no-op）。`JNI_OnLoad` 保留为第二路径（同一 VM；缓存初始化幂等）。
  - `td_jni_init_cache` 的 `static int ready` 改为文件级
    `g_td_jni_cache_ready`（行为不变），供测试复位用。
  - 新增测试钩子 `td_test_reset_jni()`（沿用 `td_test_reset_receiver`
    的先例）：清 VM、清线程 env、清 ready 位、清 16 个缓存槽，模拟
    JNI_OnLoad 从未跑过的全新进程。
  - 过时注释订正：`g_td_java_vm` 与缓存槽注释里的“由 JNI_OnLoad 保
    存/填充”改为“JNI_OnLoad 或 td_input_init（D-INT-41）”。设计文档
    STAGE2-DESIGN.md §1.2.2/§3.3/§4 的同一前提已证伪，留待设计稿下
    次修订时改（本轮只改报告与代码注释）。
- 回归测试：
  - 运行时套件新增 `test_input_init_vm`（24 例）：fake JNI +
    `td_test_reset_jni()`，全程不调 `JNI_OnLoad`——先以 vm=NULL 的
    activity 调 `td_input_init`，断言 `td_jni_env()==NULL` 且
    `td_request_permission(CAMERA, 事件 5, 请求码 43)==0`、无 void
    调用（复现真机静默失败）；再把 `vm` 置为 fake JavaVM 重调，断
    言 env 非空、FindClass/GetMethodID 各 +8、两个缓存槽非空；
    `td_request_permission` 返回 1 且 fake 录到一次
    `requestPermissions` 调用（对象 = Activity、方法 = 缓存槽、
    String[] 含 CAMERA、请求码 43、数组长 1、新串为
    `android.permission.CAMERA`）、pending 表有该条目；二次
    `td_input_init` 幂等（FindClass 计数不变）；
    `td_set_activity_handle` 的 mNativeHandle 写入也恢复
    （SetLongField 计数 +1、对象/字段/值全对）；末尾清掉 code 43
    的 pending 条目。
  - 负向对照：临时撤掉 `td_input_init` 里的 VM 捕获重跑，新增测试
    16 处红（279→263），恢复后全绿。
  - 后端套件 wrapper 断言加一项（D-INT-41）：
    `ANativeActivity_onCreate` 的 CALL26 重定位里须有创建完毕处理
    函数（`mangle_name(kWindow + ".创建完毕")`），即分发到创建完毕
    有发射期断言。
- 全量复验：**TOTAL: 2212 passed, 0 failed, 0 skipped**（基线 2187
  +25：runtime 255→279（+24）、native 566→567（+1，后端 wrapper
  断言）；binding 83、cli 73、dex 826、hir 10、ir 35、lexer 7、
  manifest 109、packaging 179、parser 8、permission 5、sema 30、e2e
  1）。构建 0 警告。
- 新演示 APK：`stage2/permission-demo.apk`，**46,454 字节**，SHA-256
  `94978029d7dca380b3f20a9b5ff37900842ca7bd43d8b52a6fb5806c8ec7d0db`
  （旧包 45,782 字节 `0afbf6f7…` 作废——体积变大 672 字节是因 .so
  里多了 VM 捕获 + 缓存初始化 + 测试复位函数）。两次独立构建逐字节
  一致。出包 .so 反汇编复核：新 `td_input_init` 里
  `ldr x8, [x0, #0x8]`（取 vm）→ 非空判断 → 存入 `g_td_java_vm` →
  `bl td_jni_init_cache`，与修复一致。三重验证全过：tiecc
  verify-apk PASS（10 项）；apksigner rc=0，v2 ✓、v3 ✓（v1 false
  为自研签名既有形态）；aapt2：package、minSdk=26、targetSdk=35、
  CAMERA、hasCode=true、主 Activity、exported=true、
  configChanges=4000、launchMode=1、screenOrientation=-1、lib_name=
  `permissiondemo`、label=`权限演示`，全部正确。
- 真机待用户重验 V3（W12，见下节）；主机全绿不代替真机。V1/V2 已在
  第八次重验过（见本节现象段的用户 logcat 证据）。

## D-INT-42（真机第九次重验：D-INT-41 修复已进包，CAMERA 弹窗还是没出现，已修）

- 编号：D-INT-42（提交前已核对，全仓无撞号）。
- 现象（用户 2026-12-02 16:33 报 + 上传 logcat
  `02_12-16-32-36_498_1_y6j9.log`）：新包 `94978029…` 全新安装目录
  （`~~BfmRk2BSXB1jPg4J36cmPA==`）；`.so` 加载 ok、
  TieDirectActivity 正常 launch/start/resume、前台停留约 17 秒后
  pause/stop；全 log 无 FATAL、无 VerifyError；**仍旧零条 TieDirect
  标签行、零条“权限结果”行**，弹窗未出现。
- 诊断（按顺序，四步全查完）：
  1. 任务书的头号嫌疑——`td_jni_init_cache` 用 FindClass 解析应用
     类——**已证伪（缓存路径）**：8 个缓存项全是框架类
     （`android/app/Activity`、`android/content/Context`、
     `android/content/Intent`、`android/net/Uri`、
     `android/content/IntentFilter`），FindClass 经 boot 加载器可解；
     权限路径只对 `java/lang/String`（boot 类）用 FindClass。另从
     NDK `jni.h` 用程序解析 `JNINativeInterface` 成员顺序逐项核对
     JNI 表偏移（FindClass=6、ExceptionOccurred=15、
     ExceptionClear=17、NewGlobalRef=21、DeleteLocalRef=23、
     NewObject=28、GetObjectClass=31、GetMethodID=33、
     CallObjectMethod=34、CallBooleanMethod=37、CallIntMethod=49、
     CallVoidMethod=61、GetFieldID=94、SetLongField=110、
     NewStringUTF=167、GetStringUTFLength=168、GetStringUTFChars=169、
     ReleaseStringUTFChars=170、GetArrayLength=171、
     NewObjectArray=172、GetObjectArrayElement=173、
     SetObjectArrayElement=174、GetIntArrayElements=187、
     ReleaseIntArrayElements=195；JavaVM AttachCurrentThread=4、
     GetEnv=6），`td_runtime.c` 的索引与 NDK 头完全一致——“表偏移
     错位”嫌疑已死（先前手工计数漏了 `ToReflectedField`（index
     12）才差 1）。
  2. D-INT-41 修复在出包 .so 里：从当前 APK（SHA `94978029…`）解出
     .so（34,056 字节）反汇编——`ANativeActivity_onCreate` 依次
     `bl td_input_init` → `td_alloc` → `__td_init` →
     `td_set_activity_handle` → 创建完毕处理函数；`td_input_init`
     里 `ldr x8, [x0, #0x8]` 取 vm、存入 `g_td_java_vm`、
     `bl td_jni_init_cache`；`td_jni_init_cache` 用 env[48]=FindClass、
     env[168]=NewGlobalRef、env[264]=GetMethodID，失败时走 panic
     （log + abort）——log 里无崩溃，所以缓存初始化要么成功、要么因
     env==NULL 静默返回；`td_request_permission` 有三处静默提前返回
     （handle/permission 为空、env==NULL、activity 为空、两个缓存方
     法 ID 全空）；`__td_init` 注册 3 个事件（1 创建完毕、2 申请权限
     完毕、4 获得广播）；创建完毕处理函数依次调
     `td_register_receiver`（事件号 4）与 `td_request_permission`
     （事件号 2、请求码 1），返回值均忽略；.so 里存在全部日志字符
     串。
  3. **真 bug（D-INT-42 根因）**：`td_register_receiver`
     （`src/runtime/td_runtime.c`，旧版）用
     `td_jni_find_class(env, recv_name)` 解析应用接收器类
     `com/example/permissiondemo/TieDirectReceiver`——按 D-INT-28
     （W0 探针在同一台真机上已实证：原生侧 FindClass 走 framework
     加载器、看不到应用 DEX），该调用在真机上必定返回 NULL + 挂起
     ClassNotFoundException，随后 `td_jni_check_exception` 清掉异常
     并静默 return 0。**这会静默破坏 V7（广播注册）**，且是任务头号
     嫌疑的同一类 bug，只是位置在接收器路径而非缓存路径。
  4. 弹窗仍未出现的最可能解释：log 本身无法区分新旧包（.so 加载行
     新旧包一样）；D-INT-41 包交付约 16:31、log 抓于 16:32:36，间隔
     仅约 90 秒——用户很可能重验时装的仍是 D-INT-40 的旧包（旧包里
     `g_td_java_vm` 恒为 NULL → env NULL →
     `td_request_permission` 静默 return 0，与“零条 TieDirect 行”
     严丝合缝）。但仅凭 log 无法排除——这正是本轮必须加观测日志的
     原因：新包的每一步都有 TieDirect 日志行，旧包没有这些行，下次
     贴 log 时一眼可辨新旧包、一步可定位断点。
  - 根因一句话：`td_register_receiver` 用原生侧 `FindClass` 解析应
    用接收器类，在真机上必定返回 NULL（D-INT-28 已证实），广播注册
    静默失败（V7 断）；而第九次 log 里零条 TieDirect 行最可能的原
    因是用户测的仍是 D-INT-41 之前的旧包——本轮同时把启动/请求路径
    的每一步都改成带日志的响亮失败，使新旧包可凭 log 区分。
  - 另发现（超出本轮范围，不修，记入跟进项）：后端
    `src/backend-aarch64/jni_calls.cpp` 的 CallBinding 懒初始化
    （约 188–191 行）也用 FindClass 解析类——用户代码经 CallBinding
    调 Java 方法时在真机上有同类风险，属第 3 段/绑定路径的跟进项
    （演示程序只走运行时内置，不走 CallBinding）。
- 修复（`src/runtime/td_runtime.c` + `td_runtime.h`）：
  - 接收器类解析改经 Activity 自身的类加载器：
    `Class.getClassLoader()`（在已有的 `java/lang/Class` 上取方法
    ID）拿到 loader，再
    `ClassLoader.loadClass("(点分二进制名)")`
    （`java/lang/ClassLoader` 是框架类，FindClass 安全）。loadClass
    要点分名（`com.example.permissiondemo.TieDirectReceiver`），不要
    斜杠形式。新增一参 `CallObjectMethod` 辅助
    `td_jni_call_object_method1`（loadClass 只取一个 String 参数）。
    本地解析即可（注册只跑一次），不动固定缓存表
    （`TD_JNI_CACHE_COUNT` 仍为 8，不动后端 .bss 槽位）。
  - 异常原文输出：新增 `td_jni_describe_exception(env)`
    （ExceptionDescribe，JNI 表 index 16、偏移 128，已用 NDK 头核
    实），在缓存初始化 panic 前、接收器/请求路径的 JNI 失败处先
    describe 再 clear（D-INT-29 模式）。枚举补
    `TD_JNI_IDX_EXCEPTION_DESCRIBE = 16`。新增
    `td_jni_check_exception_logged(env, what)`（带步骤名的
    describe+warn）与 `td_jni_failed(env, value, what)`（值 NULL 或
    异常挂起即失败并记日志；与
    `value == NULL || check_exception` 链不同，异常总是被检查——无
    短路，见下负向对照的连锁分析）。
  - 观测日志（TieDirect 标签；新包的身份标识，旧包没有这些行）：
    - `td_input_init`：VM 取到打 `jni vm captured`，取不到打 warn
      `jni vm missing: ANativeActivity->vm is NULL`。
    - `td_jni_init_cache`：逐项打
      `jni cache slot N <类>.<方法> ok`（8 行）；env 为空打 warn
      `jni cache init skipped: no JNIEnv`；panic 前先 describe 异常
      原文。
    - `td_event_fire`：分发时打 `event <号> dispatched to <类名>`
      （1=创建完毕、2=申请权限完毕、4=获得广播）。
    - `td_request_permission`：入口打
      `request permission <权限名> code=<请求码>`；env/activity/缓存
      空时各打 warn；`requestPermissions` 调用异常时 describe +
      `permission request failed`。
    - `td_register_receiver`：入口打
      `register receiver action=<动作>`；env/activity 空、各解析步骤
      失败时打 warn（带步骤名与异常原文）。
    - `td_set_activity_handle`：env 空打 warn，成功打
      `activity handle set`。
    - `td_jni_env` 内部不记（调用频繁）。
  - 头文件注释：`td_input_init` 注释补“取 act->vm 并填缓存
    （D-INT-41）”。
- 回归测试（`tests/runtime/test_runtime.c`，runtime 279→303，+24）：
  - fake JNI 增加“真机加载器”模式（开关
    `g_find_class_fail_app_classes`：非 `android/`、`java/` 开头的
    类名返回 NULL 并挂起异常，框架类正常）；fake 增加
    ExceptionDescribe（index 16，只计数不清异常）与
    `getClassLoader`/`loadClass` 支持（`g_getclassloader_mid`、
    `g_loadclass_mid`、`FAKE_LOADER`、`FAKE_RECEIVER_CLASS`，
    loadClass 调用时快照最近一次 NewStringUTF 参数为点分接收器
    名）；新增 `find_class_call_count`（区分“从未查”与“查了失
    败”）。
  - 新增测试 `test_device_loader_receiver_and_request`：复位 JNI +
    接收器单例、开真机模式、带 vm 的 activity 初始化、断言接收器注
    册成功且走 loadClass（点分名
    `com.example.demo.TieDirectReceiver`、FindClass 从未被调该类
    名）、断言请求路径走到 `requestPermissions`（请求码 43）、断言
    全程无异常被 describe（成功路径不应有失败输出）。
  - 改 `test_permission_builtins` 的接收器段：在真机模式下断言接收
    器走 loadClass（FindClass 计数为 0、loadClass 计数 +1、点分名、
    NewObject 的类是 loadClass 返回的类）。
  - `main()` 里用 freopen 把 stderr 重定向到临时文件跑完全部测试、
    恢复后断言 9 条关键日志行都在（VM 已取、缓存逐项 ok、activity
    handle 已设、事件分发、接收器注册、请求入口/成功）。测试日志共
    87 行，远小于 64KB 断言缓冲。
  - 负向对照：临时撤掉接收器修复（只还原 `td_runtime.c` 到 HEAD）
    重跑，**36 处红**（303→267）：接收器段 19 处（注册失败连带
    NewObject/SetLongField/广播全断）、新测试 9 处、日志断言 9 处；
    恢复后全绿。负向分析还挖出旧代码的第二处连锁缺陷：旧接收器代
    码 `recv_class == NULL || td_jni_check_exception(env)` 短路，
    FindClass 失败后异常挂起不清，随后的请求路径在 NewStringUTF 检
    查处把残留异常当成自己的失败而静默 return 0——旧代码下接收器失
    败还会连带毒死权限请求；新代码的 `td_jni_failed` 无短路且先
    describe 再 clear，断了这条连锁。
- 全量复验：**TOTAL: 2236 passed, 0 failed, 0 skipped**（基线 2212
  +24：runtime 279→303；其余套件计数不变：binding 83、cli 73、dex
  826、hir 10、ir 35、lexer 7、manifest 109、packaging 179、parser
  8、permission 5、sema 30、native 567、e2e 1）。构建 0 警告。
- 新演示 APK：`stage2/permission-demo.apk`，**49,254 字节**，SHA-256
  `4ba0d9643aad9ebf56aded452ae45e9334648194943abc6ff2159a1f5c71e1ee`
  （旧包 46,454 字节 `94978029…` 作废——体积变大 2,800 字节是因 .so
  里多了观测日志串 + describe 辅助 + loadClass 解析路径；.so
  34,056→36,856 字节；DEX 未变，1,516 字节）。两次独立构建逐字节
  一致。出包 .so 复核：含 `loadClass`、`getClassLoader`、
  `jni vm captured`、`jni cache slot %d %s.%s ok`、
  `register receiver action=`、`request permission %.*s code=%d` 等
  串。三重验证全过：tiecc verify-apk PASS（.so 名字 ASCII ok、
  Manifest ok、dex 与 hasCode ok、DEX 载体类 ok 等）；apksigner
  rc=0，v2 ✓、v3 ✓（v1 false 为自研签名既有形态）；aapt2：package
  `com.example.permissiondemo`、minSdk=26、targetSdk=35、CAMERA、
  label=`权限演示`、主 Activity、exported=true、
  configChanges=4000、launchMode=1、screenOrientation=-1、lib_name=
  `permissiondemo`，全部正确。
- 本次新增日志行清单（供用户下次贴 log 时对照——旧包没有这些行，
  出现即证明跑的是新包）：
  - `TieDirect info: jni vm captured`
  - `TieDirect info: jni cache slot 0 android/app/Activity.requestPermissions ok`（slot 1–7 同理，共 8 行）
  - `TieDirect info: activity handle set`
  - `TieDirect info: event 1 dispatched to 权限演示`
  - `TieDirect info: register receiver action=com.example.permissiondemo.PING`
  - `TieDirect info: broadcast receiver registered com.example.permissiondemo.PING`
  - `TieDirect info: request permission android.permission.CAMERA code=1`
  - `TieDirect info: permission request android.permission.CAMERA code=1`
  - 若某一步失败，对应 warn 行 + 异常原文（ExceptionDescribe 输出）
    会出现在同一位置。
- 真机待用户重验 V3（W12，见下节）；主机全绿不代替真机。V1/V2 已在
  第八次重验过（见 D-INT-41 节）。本次重验请先确认 log 里出现
  `jni vm captured`（新包身份标识），再看弹窗是否出现；若仍无弹窗，
  把含上述日志行的完整 log 贴回，按行号即可定位断点。

## D-INT-43（真机第十次重验：观测日志定位到“no JNIEnv”——JavaVM* 少一次解引用，已修）

- 编号：D-INT-43（提交前已核对，全仓无撞号）。
- 现象（用户 2026-12-02 16:52 贴 logcat `02_12-16-52-10_770_2_h0up.log`）：新包 `4ba0d964…` 已确认在跑（身份标识行出现）；`.so` 加载 ok、TieDirectActivity 正常 launch/start/resume、前台停留约 22 秒；全 log 无 FATAL。首次出现 TieDirect 标签行（启动瞬间，TID 16903 = PID，即主线程）：
  - `I TieDirect: jni vm captured`（VM 取到了）
  - `W TieDirect: jni cache init skipped: no JNIEnv`
  - `W TieDirect: activity handle: no JNIEnv, mNativeHandle not written`
  - `I TieDirect: register receiver action=com.example.permissiondemo.PING`
  - `W TieDirect: register receiver: no JNIEnv`
  - `I TieDirect: request permission android.permission.CAMERA code=1`
  - `W TieDirect: request permission android.permission.CAMERA: no JNIEnv`
  - 结论：VM 已捕获，但 `td_jni_env()` 拿不到 JNIEnv，缓存初始化、mNativeHandle 写入、接收器注册、权限请求四步全因此失败，弹窗发不出去。
- 根因：`td_jni_env()` 取 JavaVM 函数表时少一次解引用。NDK `jni.h` 定 `typedef const struct JNIInvokeInterface* JavaVM`，即 `JavaVM*` 是指向函数表指针的指针，正确调用是 `(*vm)->GetEnv(vm, ...)`；旧代码把 `JavaVM*` 当成表本身直接取 `[6]`（GetEnv）/`[4]`（AttachCurrentThread），读到的是 JavaVM 对象之后 32/48 字节处的无关字（两个函数指针全错），两路都“失败”——主线程明明已 attach（TID == PID），却处处报 no JNIEnv。任务书的“回调跑在未 attach 的线程上”假设已被 log 证伪（TID == PID，且 `ANativeActivity_onCreate` 由 `NativeActivity.onCreate` 经 `loadNativeCode` 在主线程调用，wrapper 以 x0 = activity 调 `td_input_init`）。
  - 为什么主机测试没抓住：fake JNI 把函数表本身当 `JavaVM*` 传（`JNI_OnLoad(g_vm_table, …)`、`g_fake_activity.vm = g_vm_table`），与旧代码的错误模型互相印证——与 D-INT-30 的 opcode 表同款教训（检查与实现共用同一张错表）。【D-INT-44 订正：本节原写“`JNIEnv*` 的表访问没有这个问题（`JNIEnv` 本身就是指向 `JNINativeInterface` 的单指针）”是错的——`JNIEnv` 同样是“指向函数表的指针”，`JNIEnv*` 的值是 JNIEnvExt 对象地址，其首字段才是指向 JNINativeInterface 的指针，标准写法 `(*env)->FindClass(env, ...)` 同样须先解引用一次。D-INT-43 只修了 JavaVM 一侧，JNIEnv 一侧的同款错误留到了 D-INT-44。】
  - 附带核实：JNIInvokeInterface 的槽位索引本身没错（NDK `jni.h`：reserved0–2、DestroyJavaVM 3、AttachCurrentThread 4、DetachCurrentThread 5、GetEnv 6），错的只是到达这张表之前的解引用层数；`act->vm` 取值（+8 偏移，D-INT-41）与 wrapper 传参（x0 = activity）都已核对无误。
- 修复（`src/runtime/td_runtime.c` + `td_runtime.h`）：
  - `td_jni_env()` 先 `void** vm_table = *(void***)g_td_java_vm;` 再取槽位；表指针为 NULL 时打日志返回 NULL。GetEnv 仍优先；返回非 OK 时打 `jni GetEnv failed: <code>`（-2 = JNI_EDETACHED，-3 = JNI_EVERSION，两者可区分）；随后 AttachCurrentThread 改传 `JavaVMAttachArgs {JNI_VERSION_1_6, "TieDirect", NULL}`（旧代码传 NULL），成功打 `jni thread attached`、失败打 `jni attach failed <code>`；成功后记线程局部 `g_td_env_attached = 1`。
  - 新增 `td_jni_detach_current_thread()`：仅当本线程是 `td_jni_env` attach 上来的才调 `DetachCurrentThread`（槽位 5）并清掉缓存的 env；主线程与 Java 发起的线程（env 来自 GetEnv）绝不 detach。第 2 阶段不产生运行时自有线程，故暂无调用点——为以后运行时自有线程退出时调用而设；`td_test_reset_jni` 同步清该标志。
  - `JNI_OnLoad` 保留为第二路径（同样走已修复的 `td_jni_env`）。
- 回归测试（`tests/runtime/test_runtime.c`，runtime 303 → 330）：
  - fake JNI 改按真实 ABI 建模：新增 `g_vm_obj`（== `g_vm_table`），`JavaVM*` 一律传 `&g_vm_obj`（`JNI_OnLoad` 与两处 `g_fake_activity.vm` 均已改）；`g_vm_table[5]` 补 `fake_detach`；`fake_get_env`/`fake_attach` 的返回值可控（`g_get_env_ret`/`g_attach_ret`），并记录 attach 参数（版本与线程名）。
  - 新增 `test_jni_env_attach`：① GetEnv 报 JNI_EDETACHED、attach 成功——env 非空、attach 参数版本 0x00010006、线程名 `TieDirect`、缓存填满、权限请求发到 `requestPermissions`（请求码 43）；② detach 只 detach 本次 attach 的线程，之后 `td_jni_env` 重新 attach；③ attach 失败——`td_jni_env()` 为 NULL、请求返回 0 且无 JNI 调用；④ 主线程路径——GetEnv 直接成功、attach 零次调用、detach 是空操作。main 的 log 断言新增 `jni thread attached`、`jni attach failed`、`jni GetEnv failed: -2`。
  - 负向对照：把运行时解引用临时改回旧写法重跑，runtime 套件多处红（`test_jni_cache` 的 `g_get_env_count == 1` 与 8 项缓存断言全灭），恢复后全绿——证明新 fake 能抓住旧错法。
- 验证：全量 2263/2263（基线 2236 +27：runtime 303 → 330；其余计数不变），构建 0 警告。新演示 APK `stage2/permission-demo.apk`，49,278 字节，SHA-256 `53e7f8e6510537daa453f7f866d6eb2d2c109123ca6a9173364b4893aaa7ab56`（旧包 49,254 字节 `4ba0d964…` 作废；体积 +24 字节是 .so 里多了 attach 参数与 detach 路径），两次独立构建逐字节一致。三重验证全过：tiecc verify-apk PASS（10 项）；apksigner Verifies，v2 ✓、v3 ✓（v1 false 为自研签名既有形态）；aapt2：package、minSdk=26、targetSdk=35、CAMERA、hasCode=true、主 Activity、exported=true、configChanges=4000、launchMode=1、screenOrientation=-1、lib_name=`permissiondemo`、label=`权限演示`，全部正确。出包 .so 已复核含新日志串（`jni thread attached`、`jni attach failed`、`jni GetEnv failed`）。
- 本次新增/变化的日志行（供用户下次贴 log 时对照）：`jni thread attached`（attach 成功时出现，主线程上不应出现——GetEnv 直接成功）；`jni attach failed <code>`；`jni GetEnv failed: <code>`（-2 = 线程未 attach，-3 = 版本被拒）。其余 D-INT-42 的日志行不动。
- 真机待用户重验 V3（W12，见下节）；主机全绿不代替真机。

## D-INT-44（真机第十一次重验：启动即 SIGSEGV——JNIEnv* 表访问同样少一次解引用，已修）

- 编号：D-INT-44（提交前已核对，全仓无撞号）。
- 现象（用户 2026-12-02 17:11 贴 tombstone）：新包 `53e7f8e6…` 启动即闪退，比第十次更糟——第十次能进应用（只缺弹窗），这次进程启动 1 秒就崩。
- tombstone 逐行解读：
  - `signal 11 (SIGSEGV), code 2 (SEGV_ACCERR), fault addr 0x0000007372298f10`；`Cause: trying to execute non-executable memory`——CPU 跳去执行了一段堆内存。
  - `pid: 17617, tid: 17617`（主线程），`Process uptime: 1s`，`Cmdline: com.example.permissiondemo`。
  - 关键寄存器：`x0 = b40000744229ccb0`（与 x19 相同，应为 env）；`x8 = b400007372298f10`（与 fault addr 同值去 tag，即被跳去的地址，落在 `[anon:scudo:primary]` 堆区）；`lr = 00000072f53d113c`；`pc = 0000007372298f10`。
  - backtrace（共 4 帧）：`#00 pc 0000000000006f10 [anon:scudo:primary]`；`#01 pc 0000000000006138 libpermissiondemo.so (td_jni_init_cache+108)`；`#02 pc 0000000000006554 libpermissiondemo.so (td_input_init+60)`；`#03 pc 0000000000005750 libpermissiondemo.so (ANativeActivity_onCreate+48)`。
  - 结论：崩在 `td_jni_init_cache+108` 的一次间接跳转，跳去的函数指针是堆地址——D-INT-43 改的 VM 函数表取指路径读到了错误的值。
- 根因（一句话）：`TD_JNI_FN` 宏（`src/runtime/td_runtime.c:500`）把 `env` 当成 JNINativeInterface 表本身直接取槽位（`((void**)(env))[(idx)]`），但真实 ART 里 JNIEnv* 值是线程 JNIEnvExt 对象的地址、其首字段才是指向函数表的指针——标准 C JNI 写法是 `(*env)->FindClass(env, ...)`，须先解引用一次；旧宏读到的是 JNIEnvExt+48（堆指针），第一个 FindClass 调用就跳进了不可执行堆内存。D-INT-43 报告里“`JNIEnv*` 的表访问没有这个问题”是错的（见上节订正）——同款错误只修了 JavaVM 一侧，JNIEnv 一侧留到了这次。
- 反汇编证据（出包 .so，36,880 字节，从旧包 `53e7f8e6…` 提取，逐项核对）：
  - `td_jni_init_cache` 始于 0x60cc：0x60f4 `bl td_jni_env`；0x60fc `mov x19, x0`（x19 = env）；0x6124 `ldr x8, [x19, #0x30]`（env+48 = slot 6 FindClass，无解引用）；0x6138 `blr x8`——0x60cc+0x6c = 0x6138，**正是 tombstone 的 +108 崩点**。
  - `td_input_init` 始于 0x6518：0x6528 `ldr x8, [x0, #0x8]`（act->vm，+8）；0x6554 `bl td_jni_init_cache`（= +60，与 backtrace #02 一致）；`ANativeActivity_onCreate` 0x5750 `bl td_input_init`（= +48，与 #03 一致）。调用链与 tombstone 逐帧吻合。
  - `td_jni_env` 反汇编证实 D-INT-43 的 JavaVM 侧修法是对的：0x6368 `ldr x20, [x8]`（一次解引用得表），0x6370 `ldr x9, [x20, #0x30]`（GetEnv slot 6），0x63e0 `ldr x8, [x20, #0x20]`（Attach slot 4）。所以 GetEnv 已能成功，崩只发生在随后 JNIEnv 表的使用上。
  - tombstone 寄存器亦吻合：x0/x19 = env（`mov x0, x19` 在 0x6130，FindClass 首参），x8 = [env+48] 读到的堆指针。
- 类型核实（NDK `jni.h`，`~/workspace/aster-tiecode-plugin/tools/ndk/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include/jni.h`）：C 模式 `typedef const struct JNINativeInterface* JNIEnv;`、`typedef const struct JNIInvokeInterface* JavaVM;`；C++ 模式 `struct _JNIEnv` 与 `struct _JavaVM` 均以 `functions` 为首字段；JNIInvokeInterface 顺序 reserved0–2、DestroyJavaVM 3、AttachCurrentThread 4、DetachCurrentThread 5、GetEnv 6；JNINativeInterface 顺序 reserved0–3、GetVersion 4、DefineClass 5、FindClass 6。槽位索引本身没错，错的只是到达表之前的解引用层数（与 D-INT-43 同款，只发生在 JNIEnv 一侧）。
- 修复（`src/runtime/td_runtime.c`）：
  - `TD_JNI_FN` 改为经 NULL 安全的静态辅助 `td_jni_table_fn(env, idx)`（env 或表为 NULL 时返回 NULL；所有调用点本就先判空再调用，NULL 表永远不会变成间接调用）；文件头注释与宏注释已订正（旧注释“`env` points at the JNINativeInterface struct”是错的）。
  - D-INT-42 的观测日志保留。
- 回归测试（`tests/runtime/test_runtime.c`，runtime 330 → 348）：
  - fake 按真实 ART 建模——新增 `g_fake_jni_env_obj[200]`（[0]=表指针，[1..199]=NULL 哨兵），`fake_get_env`/`fake_attach` 改写 `*env = g_fake_jni_env_obj`，`setup_fake_jni` 初始化该对象，`test_forwarders`/`test_permission_builtins` 的 `env` 改为 `g_fake_jni_env_obj`。
  - 新增 `test_jni_env_deref`：设备路径（`td_input_init` 填缓存 +8/+8，权限请求发到 `requestPermissions`，请求码 43）；VM 表指针 NULL（`g_vm_obj = NULL` → `td_jni_env()` 返回 NULL、请求返回 0、不崩）；env 表指针 NULL（`g_fake_jni_env_obj[0] = NULL` → 请求返回 0、不崩）；结尾恢复状态，与 `test_jni_cache` 之后的状态一致。
  - 位置讲究：定义在 `test_jni_env_attach` 之前，main() 里在 `test_device_loader_receiver_and_request()` 之后、`test_jni_env_attach()` 之前调用——必须排在 `test_forwarders` 之后，因为 fake 每次填缓存都从计数器发新方法 id（`0x3000 + g_get_method_count`），而 `test_forwarders` 匹配首次填充的 id（getData 0x3005、toString 0x3006）；曾因排在 `test_jni_cache` 之后导致 `test_forwarders:1113` segfault（CHECK 不中止，NULL 的 data_text 在下一行被解引用），干净树复验 330/330 证实是新测试的排序问题，已移位并加注释说明。
  - 负向对照已做：把 `TD_JNI_FN` 临时改回旧写法重跑，runtime 测试二进制以 exit 134（SIGABRT）失败，stderr 有 `TieDirect panic: jni cache init: FindClass failed`；修复已用 `/tmp/td_runtime.c.fixed` 恢复（`git diff` 核对：2 文件，132 行新增、11 行删除）。
- 验证：全量 **2281/2281**（基线 2263 +18：runtime 330 → 348；其余计数不变），构建 0 警告。新演示 APK `stage2/permission-demo.apk`，**50,302 字节**，SHA-256 `53ae4efd210dc7faeecf9a8df9647af152722a9abcefc23cd441e1e1d907f687`（旧包 49,278 字节 `53e7f8e6…` 作废；体积 +1,024 字节是 .so 里多了 `td_jni_table_fn`、NULL 检查与新日志串），两次独立构建逐字节一致。三重验证全过：tiecc verify-apk PASS（10 项）；apksigner Verifies，v2 ✓、v3 ✓（v1 false 为自研签名既有形态）；aapt2：package、minSdk=26、targetSdk=35、CAMERA、hasCode=true、主 Activity、exported=true、configChanges=4000、launchMode=1、screenOrientation=-1、lib_name=`permissiondemo`、label=`权限演示`，全部正确。出包 .so 已反汇编复核：`td_jni_init_cache` 里 FindClass 前是两次 load（0x6184 `ldr x8, [x19]` 取表指针；0x6188 `cbz x8` NULL 检查；0x618c `ldr x9, [x8, #0x30]` 取 slot 6；0x6190 `cbz x9` NULL 检查；0x61a0 `blr x9`）；`td_jni_env` 亦然（0x640c `ldr x20, [x8]` 解引用得表；0x6414 `ldr x9, [x20, #0x30]` GetEnv slot 6）。
- 真机待用户重验 V3（W12，见下节）；主机全绿不代替真机。

## D-INT-45（真机第十二次重验：弹窗已出现，点弹窗、结果回调就闪退，已修）

- 编号：D-INT-45（提交前已核对，全仓无撞号）。
- 现象（用户 2026-12-02 17:32 贴 logcat，17:33 确认“这次出现弹窗了”）：**V3 已过**——CAMERA 系统弹窗终于出现；但用户一点弹窗、系统把结果发回 carrier，应用即闪退。
  - `java.lang.UnsatisfiedLinkError: No implementation found for void com.example.permissiondemo.TieDirectActivity.nativeOnPermissionResult(long, int, java.lang.String[], int[]) (tried Java_com_example_permissiondemo_TieDirectActivity_nativeOnPermissionResult and Java_com_example_permissiondemo_TieDirectActivity_nativeOnPermissionResult__JI_3Ljava_lang_String_2_3I) - is the library loaded, e.g. System.loadLibrary?`
  - 调用链：`TieDirectActivity.nativeOnPermissionResult(Native Method)` ← `onRequestPermissionsResult` ← `Activity.dispatchRequestPermissionsResult` ← `ActivityThread.deliverResults`。
  - 结论：弹窗出现、用户点了、系统把结果发回 carrier，carrier 调 native 回调时找不到实现而崩。V3 过，V4 断在结果回调的 native 方法解析上。
- 根因（一句话）：.so 是框架经 `android_dlopen_ext` 在类加载器名字空间（log：`nativeloader: Load .../libpermissiondemo.so using class loader ns clns-9 (caller=<unknown>): ok`）加载的，不是经 `System.loadLibrary`，ART 按名解析 native 方法时搜不到它的符号；且 `JNI_OnLoad` 从不跑（D-INT-41），动态注册那条路也是死的——静态注册在 NativeActivity 加载路径下是死路。
- 证据（主机上逐项核实，与第十二次 log 互相印证）：
  - 符号在、无名可查：出包 .so（旧包 `53ae4efd…`）里三个短名符号确实存在（`nm -D`）：`Java_com_example_permissiondemo_TieDirectActivity_nativeOnPermissionResult`（0x57f0）、`..._nativeOnActivityResult`（0x5800）、`Java_com_example_permissiondemo_TieDirectReceiver_nativeOnBroadcast`（0x5810），另有 `JNI_OnLoad`（0x6108）与 `ANativeActivity_onCreate`（0x5780）。符号在、无名可查——不是缺符号，而是解析路径看不见它。
  - DEX 里 native 方法一共 3 个（从出包 DEX 的 method_ids + class_data 逐条枚举；direct/virtual 的 method_idx 各自从 0 起算，按直接方法累计算成 15/16 是误读）：`TieDirectActivity.nativeOnPermissionResult(JI[Ljava/lang/String;[I)V`、`TieDirectActivity.nativeOnActivityResult(JIILandroid/content/Intent;)V`、`TieDirectReceiver.nativeOnBroadcast(JLjava/lang/String;)V`，access 均为 0x109（public static native），code_off=0。
  - 全仓无 `RegisterNatives` 调用（`grep` 零命中）：注册只走静态按名查找这一条路，死路是注定的。
  - 槽位核实（NDK `jni.h`）：JNINativeInterface 顺序 reserved0–3、GetVersion 4……RegisterNatives 215（SetDoubleArrayRegion 214、UnregisterNatives 216），与仓内常量 FindClass=6 交叉核对无误。
- 与设计稿的偏差：设计 §2.3、S2-N4、DECISIONS.md P2-4 原定“维持静态注册（第 2 段只有 3 个 native 方法）”。真机证据推翻了它：静态注册的前提是 .so 经 `System.loadLibrary` 加载，而 NativeActivity 的 .so 永远走 `android_dlopen_ext`——第 2 段的 3 个方法一个都解析不到。改为显式 `RegisterNatives`；设计稿 §2.3/S2-N4 待修订（见待办）。
- 修复（`src/runtime/td_runtime.c`、`src/runtime/td_runtime.h`）：
  - 枚举加 `TD_JNI_IDX_REGISTER_NATIVES = 215`；新增 `TdJNINativeMethod`（与 `JNINativeMethod` 同布局：名、签名、函数指针）与 `td_jni_register_natives()` 包装（经 `TD_JNI_FN`，槽位 NULL 时返回 -1）。
  - 新增导出函数 `td_register_carrier_natives()`（`td_runtime.h` 有完整注释）：在 `td_input_init` 里 `td_jni_init_cache()` 之后调用（VM/env/Activity 类已就绪的那个点）。对三个 DEX native 方法逐个先 `GetMethodID` 探查（未声明则 info 级跳过——问候类无载体应用一个都不注册），再 `RegisterNatives` 直传 C 函数指针（`td_on_permission_result` / `td_on_activity_result` / `td_on_broadcast`）；每次成功/失败打 TieDirect 日志（含方法名与签名/结果）。一次守卫 `g_td_carrier_natives_registered`（`td_test_reset_jni()` 里复位）；env/activity 缺失时早返、不置守卫，下次 init 重试。
  - 接收器类解析抽成共用静态辅助 `td_carrier_receiver_class(env, activity_class, quiet_missing)`（D-INT-42 的派生名 + 类加载器 `loadClass`），`td_register_receiver` 与注册函数共用；辅助改用 `GetObjectClass` 代替两处 `FindClass`（`GetObjectClass` 作用在 Class 对象上得 `java/lang/Class`，作用在 loader 上得其 ClassLoader 子类），使 `td_input_init` 的 FindClass 计数保持 +8（只来自缓存填充）。
  - `quiet_missing=1`（注册路径）：接收器类缺失是问候类应用的预期状态，`ClassNotFoundException` 静默清除、只记 info 级“no receiver class, skipped”，不打 warn、不置粘性 `td_last_jni_error`；`quiet_missing=0`（`td_register_receiver`）保持原样大声。探查未命中同理：新增 `td_jni_clear_exception()`（静默清异常，不置标志），`GetMethodID` 探针 miss 时用它——miss 是预期，不算 JNI 错误。
  - 静态导出符号保留（无害）；`JNI_OnLoad` 不做注册（它没有 Activity 实例，且应用类对其 FindClass 不可见），只保留缓存初始化第二路径。
- 回归测试（`tests/runtime/test_runtime.c`，runtime 348 → 391）：
  - fake：`g_env_table` 扩到 216，槽位 215 接 `fake_register_natives`（记录 clazz、名、签名、函数指针；返回码可控，失败时不记录——与 ART 一致，失败的注册不绑定方法）；新增 `fake_art_resolve`（ART 按名查找模型：只查已注册表，注册前返回 NULL = 真机 UnsatisfiedLinkError 模型）与 `find_reg_entry`（按 pass 起点划范围查表，因表跨 init 累积、ART 从不反注册）；`fake_get_method_id` 加按名返回 NULL 的控制（声明探针模型）；`fake_call_object_method` 的 loadClass 加失败控制（DEX 无接收器类模型）。
  - 新增 `test_register_carrier_natives`（排在 `test_jni_env_attach` 之后、`test_request_table` 之前；main() 加 6 条日志断言）：(1) 注册前三方法解析全 NULL（真机失败模型）；(2) 设备序列 `td_input_init` 注册恰好 3 条，名/签名/函数指针全对，FindClass 只 +8；(3) 注册后 ART 全能解析到 C 函数；(4) 经解析出的指针调用，分发到 C 实现并触发事件（允许结果，granted=1、permanent=0）；(5) 二次 init 幂等、无新增注册；(6) RegisterNatives 返回 -1 时打 warn、该 pass 不绑定任何方法；(7) 问候形态（三方法均未声明）全部跳过、零注册、且 `td_last_jni_error()` 仍为 0；(8) DEX 无接收器类时广播跳过、两 Activity 方法仍注册、且 `td_last_jni_error()` 仍为 0。
  - 连带更新两处既有断言（行为有意改变，计数仍钉死）：`test_input_init_vm` 与 `test_jni_env_deref` 的 GetMethodID +8 改为 +14（8 缓存 + 6 注册探针：2 个 Activity 探针 + getName/getClassLoader/loadClass + 1 个广播探针）；`test_jni_env_attach` 的 Attach 失败子块计数 1/1/2 改为 2/2/3（init 里 `td_jni_env()` 在无缓存状态下被调两次——缓存填充与注册各一次，每次都重试 GetEnv+Attach）。
  - 负向对照已做：(1) 的注册前解析（`fake_art_resolve` 返回 NULL）即第十二次真机失败的复现；(6) 的失败注入与 (7)(8) 的缺失模型覆盖了“注册缺失/失败仍静默”的回归面。测试不依赖 dlsym 按名查找。
- 验证：全量 **2324/2324**（基线 2281 +43：runtime 348 → 391；其余计数不变），构建 0 警告。新演示 APK `stage2/permission-demo.apk`，**53,070 字节**，SHA-256 `2172fd5167f8cc71837d7a299b3432a12a67b62bfe163dd242a58cf3139e3081`（旧包 50,302 字节 `53ae4efd…` 作废；体积 +2,768 字节是 .so 里多了注册函数、接收器辅助与新日志串），两次独立构建逐字节一致。三重验证全过：tiecc verify-apk PASS（DEX 载体类 ok，方法 13/65536，字段 2/65536）；apksigner Verifies，v2 ✓、v3 ✓（v1 false 为自研签名既有形态，与问候 APK 一致）；aapt2：package、minSdk=26、targetSdk=35、CAMERA、hasCode=true、label=`权限演示`、lib_name=`permissiondemo`，全部正确。出包 .so 已复核：`nm -D` 三个 `Java_*` 短名符号仍在（0x5b80/0x5b90/0x5ba0，静态注册保留无害）；新日志串在 .so 里（`registered native %s %s`、`register natives failed: %s` 等）；反汇编 `td_register_carrier_natives`（0x69a8）见两处 `ldr …, [#0x6b8]`（215×8=1720，RegisterNatives 槽位）各后跟 `blr`，且取表前均先解引用 env（D-INT-44 修法在场）；新 DEX 再验：native 方法恰好 3 个，签名与注册表逐字一致。另：`apksigner`/`aapt2` 须在 `LC_ALL=C.UTF-8` 下调用——POSIX locale 会把中文文件名 `权限演示.apk` 绞成 `????`（`FileNotFoundException`）。e2e 问候 APK 亦重建通过（49,833 字节，SHA-256 `55dd4df9b0ccf32ced05417cfab581e5492773db68ed4e5aee094f2a6b079191`）。
- 真机待用户重验 V4–V7（W12，见下节）；**V3 已在第十二次重验通过**（2026-12-02 17:32–17:33，弹窗出现）；主机全绿不代替真机。

## D-INT-46（真机第十三、十四次重验：RegisterNatives 全被跳过、广播接收器仍失败，已修）

- 编号：D-INT-46（提交前已核对，全仓无撞号）。
- 现象（用户 2026-12-02 17:56 贴第十三次重验 logcat
  `02_12-17-56-12_359_3_18p9.log`，PID 18013，全新安装目录；17:59
  贴第十四次重验 logcat `02_12-17-59-54_787_4_1vm0.log`，PID
  12176，同一 D-INT-45 包、用户按 revoke 命令撤销授权后重测）：
  - 第十三次：启动瞬间（1796205352.853，全部 TieDirect 行同一
    毫秒）：`jni vm captured`、缓存 8 行全 ok，随后
    `register natives: nativeOnPermissionResult/nativeOnActivityResult/nativeOnBroadcast not declared, skipped` ×3、
    `activity handle set`、`register receiver action=com.example.permissiondemo.PING`、
    `W TieDirect: broadcast registerReceiver failed`、
    `request permission android.permission.CAMERA code=1`、
    `permission result android.permission.CAMERA granted=真 permanent=假`、
    `event 2 dispatched to 示例.权限演示.权限演示`、
    `权限结果 android.permission.CAMERA 真 假`。之后 Activity 正常
    resume，前台约 11 秒后 pause/stop，全 log 无 FATAL、无
    UnsatisfiedLinkError、无崩溃。用户说“这次又没弹窗了”。
  - 第十四次：启动行与第十三次一字不差（3× skipped、
    `broadcast registerReceiver failed`），但这次
    `request permission ... code=1` 之后是
    `permission request ... code=1`（请求真发给系统了）；约 1.4
    秒后（1796205576.533）再次闪退，报错与第十二次一字不差：
    `UnsatisfiedLinkError: No implementation found for ... TieDirectActivity.nativeOnPermissionResult(long, int, String[], int[])`，
    调用链 `nativeOnPermissionResult` ←
    `onRequestPermissionsResult` ←
    `dispatchRequestPermissionsResult` ← `deliverResults`。
- 结论（第十三次 + 第十四次共同证实）：
  - 没弹窗是**预期行为**，不是回归：第十二次用户点了“允许”，授权已记进系统、重装后仍在；第十三次请求时权限已授予，系统直接回结果、不弹系统弹窗。V3 要复测须先撤销授权（`adb shell pm revoke com.example.permissiondemo android.permission.CAMERA` 或设置里关掉）。
  - 第十三次的“V4 过”是**假过**：`权限结果 ... 真 假` 走的是 native 侧“已授予”快径（同毫秒内请求即回结果，从未调 `requestPermissions`、从未经过 Java 回调）。第十四次撤销授权后走真弹窗路径，点选后立刻复现第十二次的闪退——Java 回调路径一直是断的。
  - 真 bug 两处（见下）。
- 根因 1（一句话）：探查用的 `GetMethodID`（槽位 33）只解析实例方法，而 DEX 里的三个 carrier native 方法全是**静态**方法（access_flags 0x109 = public|static|native），ART 的 `GetMethodID` 对静态方法一律返回 NULL + `NoSuchMethodError`——三个探针全 miss，`RegisterNatives` 一次都没发生，D-INT-45 的修复在真机上等于没装。
- 根因 1 的证据（主机上逐项核实）：
  - 出包 DEX 实测（`stage2/permission-demo.apk` 的 `classes.dex`，按头部字段解析 map + class_data 差量编码）：三个 native 方法全在 direct methods 里，access_flags 均为 `0x109`；模板源头 `src/backend-dex/carrier_templates.cpp` 的 `make_native` 写死 `kAccPublic | kAccStatic | kAccNative`（0x109）。C 实现的第二参数也是 `clazz`（jclass）不是 jobject，与静态一致。
  - 槽位核实（NDK `jni.h`）：JNINativeInterface 顺序里 GetMethodID 33（264/8，见 `td_runtime.c` 文件头注释）、GetStaticMethodID 113（904/8）。
  - fake 共错：D-INT-45 的 fake 里 `fake_get_method_id` 对任何名字都返回 id（不分静态/实例），所以主机测试全绿、真机全跳——与 D-INT-30 的 opcode 表、D-INT-43 的 fake 同款教训（测试与代码共用错误的模型）。
- 根因 2（一句话）：`td_register_receiver` 调的是 2 参数 `Context.registerReceiver(BroadcastReceiver, IntentFilter)`；Android 14+（本机 API 36、targetSdk 35）上，非系统广播用该重载注册会抛 `SecurityException`（须指定 `RECEIVER_EXPORTED` 或 `RECEIVER_NOT_EXPORTED`），所以接收器从未注册上，V7 永远触发不了。
- 根因 2 的证据（主机上逐项核实）：
  - 设计稿 §3.5 与 STAGE2-DESIGN.md:452/475 写的就是 2-arg 形态（设计时未考虑 API 34 的行为变更）；`android.jar`（API 35）`javap` 确认 3-arg 重载 `registerReceiver(BroadcastReceiver, IntentFilter, int)` 存在，`RECEIVER_EXPORTED = 2`、`RECEIVER_NOT_EXPORTED = 4`（`javap -constants`）。
  - 失败点定位：第十三/十四次 log 里接收器类解析、`<init>`、mNativeHandle 写字段、全局引用、IntentFilter 诸步均无错误行（各有自己的 `td_jni_failed` 日志），唯一失败行是 `registerReceiver` 调用后的 `broadcast registerReceiver failed`——调用本身抛了异常，且旧代码只 `td_jni_check_exception` 不打原文，所以异常种类在 log 里看不见。
  - 用 EXPORTED 不用 NOT_EXPORTED：V7 的触发是 `adb shell am broadcast`（shell UID 2000，从应用外发来），NOT_EXPORTED 的接收器收不到应用外广播；EXPORTED 才能收到。代价是任何应用都能发 PING 动作触发本接收器——处理块只打日志，演示接受，见下节设计偏差。
- 与设计稿的偏差：STAGE2-DESIGN.md §3.5 / S2-N20 / :452 的 `registerReceiver(receiver, filter)` 2-arg 形态已被真机证据推翻（API 34+ 上对非系统广播抛 SecurityException）；改为优先 3-arg + `RECEIVER_EXPORTED`、API 34 以下回退 2-arg。设计稿待修订（见待办）。另：D-INT-45 报告里“DEX 里 native 方法 access 均为 0x109”当时已写明，但注册探查仍用了实例方法的 `GetMethodID`——0x109 的含义（static）在 D-INT-45 就该被读出来。
- 修复（`src/runtime/td_runtime.c`）：
  - 枚举加 `TD_JNI_IDX_GET_STATIC_METHOD_ID = 113`；新增 `td_jni_get_static_method_id()`（与 `td_jni_get_method_id` 同形，槽位 113）。
  - `td_register_carrier_natives` 的三个探查全改 `GetStaticMethodID`（两 Activity 方法 + 广播方法）；探查 miss 时先 `td_jni_describe_exception` 打异常原文再清（第十三次 log 只写“not declared, skipped”而方法明明已声明——吞掉原文让 bug 藏了一整轮），随后 `td_set_last_jni_error(0)` 复位粘性标志——miss 对问候类应用仍是预期状态，不算 JNI 错误；日志仍为 info 级 skip。`RegisterNatives` 失败路径本就 describe，不变。
  - 新增 `td_jni_call_object_method3()`（槽位 34 的三参数形态，与既有 `call_object_method`/`call_object_method1/2` 同款固定原型模式）。
  - `td_register_receiver`：IntentFilter 建好后，先在缓存的 Context 类上 `GetMethodID` 惰性解析 3-arg 重载 `(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;I)Landroid/content/Intent;`；解析到就调 3-arg + `TD_RECEIVER_EXPORTED`（2）；解析不到（API 34 以下，该重载不存在）则清异常、回退缓存的 2-arg 方法。失败处改 `td_jni_check_exception_logged(env, "registerReceiver")`（打异常原文 + warn 行），不再只打 `broadcast registerReceiver failed`。成功日志带上实际走的重载（`broadcast receiver registered %s via registerReceiver 3-arg (flags=2)` / `2-arg`），下次真机日志可直接确认走的是哪条路。
  - 新增常量 `TD_RECEIVER_EXPORTED = 2` / `TD_RECEIVER_NOT_EXPORTED = 4`（`android.content.Context`，API 34+）。
  - 问候类应用行为不变：注册路径 `quiet_missing=1` 仍静默跳过接收器（不打 warn、不置粘性标志）；`td_register_receiver` 只在应用显式注册时才被调，问候应用不调它。
- 回归测试（`tests/runtime/test_runtime.c`，runtime 391 → 438）：
  - fake 按真实 ART 建模（D-INT-30/43/44 的教训：与代码共错的 fake 比没有 fake 更糟）：
    - 新增 `kFakeStaticMethods` 表（(类，名，签名) 三元组，三个 carrier native 全是静态）；`fake_get_method_id` 对静态方法返回 NULL + 挂异常（GetMethodID 只解析实例方法）；新增 `fake_get_static_method_id`（槽位 113），只对 (类，名，签名) 全对的静态方法返回 id，其余（实例方法、错类探查）一律 NULL + 挂异常；两 fake 共用 null 名单（问候形态）；静态探查单独计数/记录（`g_get_static_method_*`，每测在 `setup_fake_jni` 里清零——数组只 16 项，跨测累积会把本测探针推出记录范围）。
    - `fake_call_object_method` 扩为三参数形态（CallObjectMethod 本就是变参槽；只在 3-arg 分支读第三个参数，1/2-arg 调用永远不走到该分支）；新增 `registerReceiver` 重载模型：记录 2-arg/3-arg 两个 mid（`fake_get_method_id` 内捕获）；控制 `g_register_receiver_3arg_missing`（API 34 以下：3-arg 解析失败）与 `g_register_receiver_2arg_throws`（API 34+：2-arg 调用抛 SecurityException）；3-arg 分支 flags 缺 EXPORTED/NOT_EXPORTED 位时也抛（与 ART 规则一致）；默认即真机模型（API 34+：3-arg 在、2-arg 抛）。
    - getData/toString 分支改按当前缓存 mid 匹配（`__td_jni_method_5/6`），不再写死首次填充的 0x3005/0x3006——缓存重填会重 mint id，旧写法让 activity-result 的 data 路径只在首次填充前有效。
  - `test_register_carrier_natives` 新增 (4b) 与 (9)，既有 (2) 补记静态探查起点：
    - (4b) Java 回调路径端到端：三个 native 不只注册，还要经 `fake_art_resolve` 解析出的指针分发到 C 实现——broadcast（事件 9，动作 `android.intent.action.BOOT_COMPLETED`）与 activity-result（事件 6，请求码 3、结果 -1、data `content://x/y`）与既有的 permission-result 分发并列；第十四次重验证明“只断言注册成功”不够——注册成功不等于回调通。
    - (9) 探针模型断言：(9a) `GetMethodID` 对静态 native 返回 NULL + 挂异常（旧探查的精确失败）；(9b) `GetStaticMethodID` 对错类（Activity 类上探 `nativeOnBroadcast`）返回 NULL；(9c) 对正确的类返回 id；(9d) (2) 的三次探查确经 `GetStaticMethodID`、类/名/签名全对。
    - (4)(4b) 的分发调用加 NULL 守卫：指针为 NULL 时只记 CHECK 失败、不直接调用——否则负向对照会在 NULL 函数指针上段错误，掩盖真正的失败行。
  - 新增 `test_register_receiver_api34`：(a) API 34+：3-arg 被调、flags==2、2-arg 一次没调、注册成功且表项已提交；(b) API 34 以下（3-arg 缺失 + 2-arg 不抛）：回退 2-arg 成功；(c) API 34+ 上只走 2-arg（第十三/十四次失败的主机复现）：返回 0、describe 次数增加、表项未提交。main() 加 3 条日志断言（3-arg 成功行、`broadcast registerReceiver failed`、`jni exception in registerReceiver:`）。
  - 连带更新两处既有断言（行为有意改变，计数仍钉死）：`test_input_init_vm` 与 `test_jni_env_deref` 的 GetMethodID +14 改为 +11（8 缓存 + 3 接收器类解析：getName/getClassLoader/loadClass），另断言 GetStaticMethodID +3（三次静态探查）。
  - 负向对照已做（两次，均已恢复原代码、复跑全绿）：
    - 探查改回 `GetMethodID`：runtime 测试多处变红（计数 +11/+3、`g_register_natives_count`、三方法解析、(4)(4b) 三路分发指针全 NULL）——证明 fake 能抓住旧错法；另 `test_device_loader_receiver_and_request` 的“全程无 describe”断言也红（旧探查 miss 时 describe 3 次）。
    - 接收器强制走 2-arg：API-34 测试 (a) 变红（`g_reg_recv_3arg_used`、`g_reg_recv_flags`、注册返回），既有的两处接收器测试（`test_permission_builtins`、`test_device_loader_receiver_and_request`）也红（默认 fake 即 API 34+，2-arg 抛异常）——证明测试覆盖了 2-arg 死路。
- 验证：全量 **2371/2371**（基线 2324 +47：runtime 391 → 438；其余计数不变：native 567、binding 83、cli 73、dex 826、hir 10、ir 35、lexer 7、manifest 109、packaging 179、parser 8、permission 5、sema 30、e2e 1），构建 0 警告。新演示 APK `stage2/permission-demo.apk`，**53,374 字节**，SHA-256 `a126c5eefaa350f8fe4ebbd2f85eaab3a49519e43762295625fad7bbb8dbcf50`（旧包 53,070 字节 `2172fd51…` 作废；体积 +304 字节是 .so 里多了静态探查、3-arg 注册路径与新日志串），两次独立构建逐字节一致。三重验证全过：tiecc verify-apk PASS（10 项）；apksigner Verifies，v2 ✓、v3 ✓（v1 false 为自研签名既有形态）；aapt2：package、minSdk=26、targetSdk=35、CAMERA、hasCode=true、主 Activity、exported=true、configChanges=4000、launchMode=1、screenOrientation=-1、lib_name=`permissiondemo`、label=`权限演示`，全部正确；DEX native 方法恰好 3 个。出包 .so 已复核：新日志串在 .so 里（`registered native %s %s`、`registerReceiver 3-arg (flags=2)`、`jni exception in %s:`）；`nm -D` 三个 `Java_*` 短名符号仍在。e2e 问候 APK 亦重建通过（50,137 字节，SHA-256 `0e8fe0461bf5542774afdb4306b073cd7af858f63fce6f80bc1c4a3c8af4f653`）。

## D-INT-47（真机第十六次重验：V6 过了，但退出时 IntentReceiverLeaked，已修）

- 编号：D-INT-47（提交前已核对，全仓无撞号）。
- 现象（用户 2026-12-02 18:19 贴第十六次重验两份 log）：
  - V5 前半过（`02_12-18-16-57_585_7_5bc8.log`）：`权限结果 android.permission.CAMERA 假 假`（拒绝、非永久），无崩溃。V5 后半（第二次拒绝→`假 真`）未验。
  - V6 过（`02_12-18-18-24_908_6_b8lw.log`，PID 16049）：返回键（KEYCODE_BACK）→ `finished= true`、`quitSafely`，无 FATAL、无崩溃弹窗；但退出时出一条 ERROR（见下）。
  - V7 未验到：广播是在应用已退出后才发的，接收器已不在，log 里无 `广播 …` 行，须应用在前台时再发一次。
- V6 的判定标准（设计 §8.3：返回键退出、无崩溃弹窗、logcat 无 `FATAL EXCEPTION`）是满足的——V6 算过。但 `IntentReceiverLeaked` 是 ERROR 级，每次退出都会出一条，必须修掉。
- 泄漏证据（V6 log，1796206678.732）：
  ```
  E ActivityThread: Activity com.example.permissiondemo.TieDirectActivity has leaked IntentReceiver com.example.permissiondemo.TieDirectReceiver@3733f7a that was originally registered here. Are you missing a call to unregisterReceiver()?
  E ActivityThread: android.app.IntentReceiverLeaked: Activity com.example.permissiondemo.TieDirectActivity has leaked IntentReceiver ...
      at android.app.LoadedApk$ReceiverDispatcher.<init>(LoadedApk.java:1960)
      at android.app.LoadedApk.getReceiverDispatcher(LoadedApk.java:1627)
      at android.app.ContextImpl.registerReceiverInternal(ContextImpl.java:1920)
      at android.app.ContextImpl.registerReceiver(ContextImpl.java:1871)
      at android.app.ContextImpl.registerReceiver(ContextImpl.java:1858)
      at android.content.ContextWrapper.registerReceiver(ContextWrapper.java:784)
      at android.app.NativeActivity.loadNativeCode(Native Method)
      at android.app.NativeActivity.onCreate(NativeActivity.java:170)
  ```
  注册点在 onCreate（经 loadNativeCode），销毁时系统强制注销并报错。
- 根因（一句话）：`td_register_receiver` 只注册、从不注销——运行时没有任何 Activity 销毁钩子（`td_input_init` 只接了 onInputQueueCreated/Destroyed），`ANativeActivity_finish` 之后框架调 onDestroy 时无人调 `Context.unregisterReceiver`，系统在销毁时强制注销并报 `IntentReceiverLeaked`。
- 修复（`src/runtime/td_runtime.c`、`.h`）：
  - `td_input_init` 接 `callbacks->onDestroy`（Android 侧经 `td_on_destroy_android` shim，与 onInputQueueCreated/Destroyed 同款模式；后端 wrapper 不用动——它只写输入队列那一对，`td_input_init` 是唯一接线点，且 wrapper 先调 `td_input_init`，无覆盖冲突）。
  - 新增 `td_on_destroy` → `td_unregister_receiver`：表项在用才动手；从缓存的 Context 类上惰性解析 `unregisterReceiver(BroadcastReceiver)V`（API 1 就有，无需重载回退）；调 `CallVoidMethod`（新增单对象参数辅助 `td_jni_call_void_method1`，槽位 61），成功打 `broadcast receiver unregistered <action>`；失败打异常原文 + `broadcast unregisterReceiver failed`；随后 `DeleteGlobalRef`（新增 `td_jni_delete_global_ref`，槽位 22）放掉接收器的全局引用，再清表项。表项在调用成功或抛异常后都清（抛过异常的接收器已不在，再调一次只会再抛）；只有“连尝试都做不到”（无 JNIEnv/activity/Context 类/方法）才提前返回、保留状态。
  - 共享清表路径：新增 `td_receiver_clear_state()`，`td_unregister_receiver` 与 `td_test_reset_receiver` 共用；`g_td_receiver_obj` 与头文件里“stage 2 没有注销 API”的两处旧注释已订正。
  - 不动 V7：注销只发生在 onDestroy——应用运行时接收器一直在，广播仍能收到；V6 的退出路径不变（finish → destroy → unregister），无 FATAL。
- 回归测试（`tests/runtime/test_runtime.c`，runtime 438 → 468）：
  - fake 新增 `fake_delete_global_ref`（槽位 22）+ 计数/记录；`unregisterReceiver` 探针用专用记录（`g_unregister_mid`/`g_unregister_sig`，与 `g_getname_mid` 同款模式——16 项的 GetMethodID 累积记录数组到本测时索引已越界，首次实现用它定位探针直接段错误，见下）。
  - 新增 `test_receiver_unregister_on_destroy`：(a) 注册→销毁：探针恰好一次（名 `unregisterReceiver`、签名 `(Landroid/content/BroadcastReceiver;)V`）、CallVoidMethod 恰好一次（对象是 Activity、方法是该 mid、参数是接收器全局引用）、DeleteGlobalRef 恰好一次（同一引用）、表项已清；(b) 销毁两次：第二次静默无操作（无第二次注销、无第二次删引用、无第二次探针）；(c) 从未注册就销毁：零 JNI 调用、零报错；(d) 注册失败（D-INT-46 的 2-arg 抛错形态）后销毁：不调 unregister；(e) unregisterReceiver 本身抛异常：调用照样发生、异常被 describe、表项照样清、第二次销毁仍无操作。main() 加日志断言（`broadcast receiver unregistered com.example.demo.PING`）。
  - 插曲：首次实现在测试里用累积的 `g_get_method_count` 作下标去 16 项的 `g_get_method_names` 数组里找探针，数组早已越界、测试二进制段错误（exit 139，日志里注销行已打、随后崩）；改专用记录后通过——与 D-INT-46 的教训一致：累积计数不能当数组下标。
  - 负向对照已做（均已恢复原代码、复跑全绿）：(1) 去掉 onDestroy 接线：构建直接失败（-Werror 下未使用的静态 shim）——接线缺失在编译期就露馅；(2) `td_unregister_receiver` 开头直接 return：runtime 测试 23 处变红（445 passed / 23 failed，含新日志断言）——证明测试覆盖了注销本身。
- 验证：全量 **2401/2401**（基线 2371 +30：runtime 438 → 468；其余计数不变：native 567、binding 83、cli 73、dex 826、hir 10、ir 35、lexer 7、manifest 109、packaging 179、parser 8、permission 5、sema 30、e2e 1），构建 0 警告。新演示 APK `stage2/permission-demo.apk`，**54,510 字节**，SHA-256 `53295861595b7dd9329e1ad46763daedb50c110a9ed581587bec1a0a74a1cae9`（旧包 53,374 字节 `a126c5ee…` 作废；体积 +1,136 字节是 .so 里多了销毁钩子、注销路径与新日志串），两次独立构建逐字节一致。三重验证全过：tiecc verify-apk PASS（10 项）；apksigner Verifies，v2 ✓、v3 ✓（v1 false 为自研签名既有形态）；aapt2：package、minSdk=26、targetSdk=35、CAMERA、hasCode=true、主 Activity、exported=true、configChanges=4000、launchMode=1、screenOrientation=-1、lib_name=`permissiondemo`、label=`权限演示`，全部正确；DEX native 方法恰好 3 个（dexdump：`nativeOnPermissionResult`、 `nativeOnActivityResult`、`nativeOnBroadcast`，均为 0x0109 PUBLIC STATIC NATIVE）。出包 .so 已复核：新日志串在 .so 里（`broadcast receiver unregistered %s`、`broadcast unregister: no JNIEnv`）；`registered native %s %s` 仍在。e2e 问候 APK 亦重建通过（51,273 字节，SHA-256 `3f090da5f72d3bf6f685c96ae2fc2edb71b960485f551ea2b3a9d89985b0bcfb`）。

## 待用户真机做的事（W12，V1–V7，设计 §8.3）

- 安装演示 APK（`examples/permission-demo` 的出包，主机验证已过；包名
  `com.example.permissiondemo`）后按 §8.3 逐项核：
  - **V1、V2 已过**（第八次重验）；**V3 过**（第十二次重验：CAMERA 弹窗
    出现；第二十次重验在最终包上复现）；**V4 过**（第十五次重验：撤销→弹窗→点允许→`权限结果
    android.permission.CAMERA 真 假`、无崩溃，Java 回调真走通；第二十次重验在最终包上复现）；
    **V5 全过**（第十六次重验：点“拒绝”→`权限结果 android.permission.CAMERA 假 假`；
    第十七次重验：第二次拒绝→`假 真`）；**V6 过**（第十六次重验：返回键→`finished= true`、
    `quitSafely`，无 FATAL、无崩溃弹窗——但带一条 `IntentReceiverLeaked` ERROR，根因见 D-INT-47；
    第十九次重验在最终包上复验：退出时 `broadcast receiver unregistered …PING`，无 leak）；
    **V7 过**（第十八次重验：一键命令启动+等 3 秒+发广播→`广播 com.example.permissiondemo.PING`；
    第十九次重验在最终包上复验通过）。**V1–V7 全过，最终结论见下节“W12 最终结论”。**
  - **重验前必须先撤销授权**，否则 V3 测不到（系统已授予直接回
    结果、不弹系统弹窗——第十三次的教训）：
    `adb shell pm revoke com.example.permissiondemo android.permission.CAMERA`
    （或设置里关掉 CAMERA 权限），再冷启应用。
  - **第十三次的 V4“过”是假过**：那次 `权限结果 ... 真 假` 走的是
    已授予快径（未调 `requestPermissions`、未经过 Java 回调）；第十
    四次撤销授权后走真弹窗路径，点选后立刻复现第十二次的闪退。
    V4 只有在“撤销授权→弹窗→点允许→`权限结果 ... 真 假`、无崩
    溃”这条完整链路走通后才算过。
  - V1 安装：`adb install` 返回 `Success`，包名一致。
  - V2 启动：点图标 3 秒内出现主 Activity，无 ANR。
  - V3 权限弹窗：启动后出现 CAMERA 权限系统弹窗（截图确认）。
  - V4 允许路径：弹窗点“允许”→ logcat（标签 `TieDirect`）出现
    `权限结果 android.permission.CAMERA 真 假`，无崩溃。
  - V5 拒绝路径：清数据后重进→点“拒绝”→ logcat 出现
    `权限结果 android.permission.CAMERA 假 假`；再请求权限一次→点
    “拒绝”→ logcat 出现 `权限结果 android.permission.CAMERA 假 真`
    （永久拒绝，Android 11+ 两次拒绝语义）。
  - V6 退出：返回键退出，无崩溃弹窗，logcat 无 `FATAL EXCEPTION`。
  - V7 广播与复验：`adb shell am broadcast -a
    com.example.permissiondemo.PING` 后 logcat 出现
    `广播 com.example.permissiondemo.PING`；同一 APK 二次安装/启动，
    V1–V6 结果一致。
- **V1–V7 全过才算第 2 阶段通过**；任一失败即第 2 阶段未通过，不以
  “主机全绿”代替。`#获得返回数据` 的真机触发待第 3 段（Intent API），
  不在本表里。

## W12 最终结论：V1–V7 全过，第 2 阶段通过（2026-12-02 18:43）

- 最终演示 APK：`stage2/permission-demo.apk`，**54,510 字节**，SHA-256 `53295861595b7dd9329e1ad46763daedb50c110a9ed581587bec1a0a74a1cae9`（D-INT-47 修复版，提交 `cf58ce9`）。全量套件 **2401/2401**，构建 0 警告。
- 逐项结论（真机 NX789J / SDK 36，用户执行）：
  - V1 安装：`adb install` 返回 `Success`，包名一致（多轮均过）。
  - V2 启动：点图标 3 秒内出现主 Activity，无 ANR（多轮均过）。
  - V3 弹窗：CAMERA 系统弹窗出现（第十二次重验首次出现；第二十次重验在最终包上复现——撤销→冷启→弹窗）。
  - V4 允许：撤销→弹窗→点允许→`权限结果 android.permission.CAMERA 真 假`、无崩溃（第十五次重验真走通 Java 回调；第二十次重验在最终包上复现，约 6.7 秒后回结果）。
  - V5 拒绝：`假 假`（第十六次重验）→`假 真`（第十七次重验，永久拒绝）。如实记录：前半 `假 假`是在上一包 `a126c5ef…` 上过的，后半 `假 真`在最终包上出现过（第十九、二十次重验 log 里均有）；两包之间权限路径一个字节未动（D-INT-47 只改销毁路径）。
  - V6 返回键：返回键→`finished= true`、`quitSafely`，无 FATAL、无崩溃弹窗（第十六次重验过，但带 `IntentReceiverLeaked` ERROR；第十九次重验在最终包上复验：退出时 `broadcast receiver unregistered com.example.permissiondemo.PING`，全 log 无 `IntentReceiverLeaked`）。
  - V7 广播：一键命令启动+等 3 秒+发广播→`broadcast received …PING` → `event 4 dispatched` → `广播 com.example.permissiondemo.PING`（第十八次重验过；第十九次重验在最终包上复验通过）。
- **第 2 阶段通过**：V1–V7 全过，任一失败即未通过的标准已满足；主机全绿（2401/2401）不代替真机，真机结论以本节为准。`#获得返回数据` 的真机触发待第 3 段，不在本表。
- 订正记录：第十三次重验的 V4“过”是假过（已授予快径），见 D-INT-46 节与“待用户真机做的事”一节；本节结论以第十五次（真链路）与第二十次（最终包复现）为准。

## 待办（只列事实）

- W0 已过（2026-12-02 09:47，用户真机 `W0: PASS hello() = TieDirect`），
  已提交（`5e34da4`）。W1 解锁。
- W1–W4 已实现并集成，已提交（`7c87bac`，52 个文件，全量 1269/1269）。
- W5/W6 已实现并集成，已提交（`f949762`，22 个文件，全量 1397/1397）。
- W7/W8/W9 已实现并集成（全量 1519/1519），接线（`carrier_classes` 来源、
  C4/C5 输入、`--android-jar` 选项 B）已做，全量复验 1526/1526；待提交。
  下一步 W10（权限演示 APK）。
- W10 已实现（权限演示端到端，见上节；演示 APK 45,816 字节
  `9db71b0c…`，三重验证全过；`tiecc new --permission-demo` 已接线；
  新增套件 9 例：permission 4/4、cli 73/73；全量复验 1535/1535）。
  下一步 W11（套件补齐：新增 ≥50、全量 ≥556）与 W12（真机 V1–V7，须
  用户在真机上执行，见上节“待用户真机做的事”）。
- D-INT-34 已修并提交（见上节；新演示 APK 45,860 字节
  `c6f905e2…`，旧包 `9db71b0c…` 作废；全量复验 1796/1796）。真机
  V1–V7 待用户用新包重验（W12）。
- D-INT-35 已修（见上节；新演示 APK 45,828 字节
  `baf3c915…`，旧包 `c6f905e2…` 作废；全量复验 1981/1981）。真机
  V1–V7 待用户用新包重验（W12）。
- D-INT-36 已修（见上节；新演示 APK 45,828 字节
  `10931352…`，旧包 `baf3c915…` 作废；全量复验 2044/2044）。真机
  V1–V7 待用户用新包重验（W12）。
- D-INT-37 已修（见上节；新演示 APK 45,820 字节
  `a75aa906…`，旧包 `10931352…` 作废；全量复验 2128/2128）。真机
  V1–V7 待用户用新包重验（W12）。
- D-INT-38 已修（见上节；新演示 APK 45,820 字节
  `f3c51436…`，旧包 `a75aa906…` 作废；全量复验 2143/2143）。真机
  V1–V7 待用户用新包重验（W12）。
- D-INT-39 已修（见上节；新演示 APK 45,820 字节
  `e432f013…`，旧包 `f3c51436…` 作废；全量复验 2160/2160）。真机
  V1–V7 待用户用新包重验（W12）。
- D-INT-40 已修（见上节；新演示 APK 45,782 字节
  `0afbf6f7…`，旧包 `e432f013…` 作废；全量复验 2187/2187）。真机
  V1–V7 待用户用新包重验（W12）。
- D-INT-41 已修（见上节；新演示 APK 46,454 字节
  `94978029…`，旧包 `0afbf6f7…` 作废；全量复验 2212/2212）。用户
  2026-12-02 16:18 贴第八次重验 logcat：V1、V2 过（.so 已解出并加
  载，D-INT-40 修复真机证实有效），V3 失败（CAMERA 弹窗没出现，
  根因见 D-INT-41）。真机 V3–V7 待用户用新包重验（W12）。
- D-INT-42 已修（见上节；新演示 APK 49,254 字节
  `4ba0d964…`，旧包 `94978029…` 作废；全量复验 2236/2236）。用户
  2026-12-02 16:33 报第九次重验还是没有弹窗（CAMERA 弹窗未出现，
  仍旧零条 TieDirect 行）；根因见 D-INT-42：接收器类解析走
  FindClass 真机必失败（V7 断），另第九次 log 很可能测的是旧包
  （本轮已加观测日志作新包身份标识）。真机 V3–V7 待用户用新包重
  验（W12）。
- D-INT-43 已修（见上节；新演示 APK 49,278 字节
  `53e7f8e6…`，旧包 `4ba0d964…` 作废；全量复验 2263/2263）。用户
  2026-12-02 16:52 贴第十次重验 logcat：观测日志定位到“no JNIEnv”
  （VM 已捕获、JNIEnv 拿不到，四步全失败）；根因见 D-INT-43：取
  JavaVM 函数表时少一次解引用（`JavaVM*` 是指向表指针的指针），
  任务书的“回调跑在未 attach 的线程上”假设已被 log 证伪
  （TID == PID）。真机 V3–V7 待用户用新包重验（W12）。
- D-INT-44 已修（见上节；新演示 APK 50,302 字节
  `53ae4efd…`，旧包 `53e7f8e6…` 作废；全量复验 2281/2281）。用户
  2026-12-02 17:11 贴第十一次重验 tombstone：新包启动即 SIGSEGV
  闪退（1 秒就崩，比第十次更糟）；根因见 D-INT-44：`TD_JNI_FN`
  宏把 `env` 当成 JNINativeInterface 表本身直接取槽位，JNIEnv*
  的值实为 JNIEnvExt 对象地址、首字段才是指向函数表的指针，
  旧宏读到 JNIEnvExt+48 的堆指针当 FindClass、第一次调用就跳进
  不可执行堆内存（D-INT-43 报告里“`JNIEnv*` 的表访问没有这个
  问题”是错的，已订正）。真机 V3–V7 待用户用新包重验（W12）。
- D-INT-45 已修（见上节；新演示 APK 53,070 字节
  `2172fd51…`，旧包 `53ae4efd…` 作废；全量复验 2324/2324）。用户
  2026-12-02 17:32–17:33 报第十二次重验：**V3 过**（弹窗出现），V4
  断在结果回调——点弹窗后 `UnsatisfiedLinkError: No implementation
  found for ... nativeOnPermissionResult`；根因见 D-INT-45：.so 经
  `android_dlopen_ext` 加载，ART 按名解析搜不到已存在的 `Java_*`
  符号，`JNI_OnLoad` 又从不跑，须在 `td_input_init` 里显式
  `RegisterNatives`。真机 V4–V7 待用户用新包重验（W12）。
- D-INT-46 已修（见上节；新演示 APK 53,374 字节 `a126c5ef…`，旧包
  `2172fd51…` 作废；全量复验 2371/2371）。用户 2026-12-02 17:56 报
  第十三次重验：没弹窗、但 `权限结果 ... 真 假` 出现无崩溃（V4
  假过——已授予快径）；17:59 报第十四次重验（撤销授权后同一包
  重测）：弹窗出现、点选后约 1.4 秒又闪退，与第十二次一字不差
  的 `UnsatisfiedLinkError`；根因见 D-INT-46：(1) 注册探查用
  `GetMethodID` 探静态 native 方法，三个全 miss、`RegisterNatives`
  一次没发生；(2) 2-arg `registerReceiver` 在 API 34+ 上对非系统
  广播抛 `SecurityException`，接收器从未注册上。真机 V3–V7 待用户
  先撤销授权再用新包重验（W12）。
- D-INT-47 已修（见上节；新演示 APK 54,510 字节
  `53295861…`，旧包 `a126c5ef…` 作废；全量复验 2401/2401）。用户
  2026-12-02 18:19 报第十六次重验：V5 前半过（拒绝→`假 假`）、V6
  过（返回键退出、无崩溃）但带 `IntentReceiverLeaked` ERROR；根因
  见 D-INT-47：接收器只注册不注销。真机 V5 后半、V6、V7 待用户用新
  包复验（W12；V7 须应用在前台时发广播）。
- 设计稿 §2.3/S2-N4（维持静态注册）与 DECISIONS.md P2-4 已被
  D-INT-45 的真机证据推翻，待修订为 RegisterNatives。
- 设计稿 §3.5/S2-N20（`registerReceiver` 2-arg 形态）已被 D-INT-46
  的真机证据推翻，待修订为“优先 3-arg + `RECEIVER_EXPORTED`，API
  34 以下回退 2-arg”；另 D-INT-45 报告已写明 native 方法 access
  为 0x109（static），探查却仍用 `GetMethodID`——以后读 DEX
  access_flags 时须把 static/instance 分清再写探查。
- W13 已做（2026-12-02）：设计文档订正全部落地——附录 A.3 BND-131→BND-133/BND-134、D-W9-1
  写入 §1.2.7、android.jar 整读耗时基线单列（约 1.5 秒）、附录 B-2 真机核实、§1.2.2/§1.2.3/
  §2.3/§2.6/§3.3 的 JNI_OnLoad 前提订正（D-INT-41）、§2.3/S2-N4/P2-4 与 DECISIONS.md P2-4
  的静态注册推翻（D-INT-45）、§3.5 的 3-arg 注册与销毁时自动注销（D-INT-46/47）、附录 B
  新增 B-7–B-10；待办里“设计稿 §2.3/S2-N4 待修订”与“§3.5/S2-N20 待修订”两项已闭合。
- 第 2 阶段通过（W12 最终结论见上节；V1–V7 全过，最终包 54,510 字节 `53295861…`，
  全量 2401/2401）。下一步：合入 main（用户 2026-12-02 18:44 点确认，见末尾合入记录一节）。

## 合入记录：stage2-dex-permissions → main（用户 2026-12-02 18:44 点确认）

- 合并提交：`c499041`（`merge stage2-dex-permissions: 第 2 阶段 DEX 第 1 阶段 + 权限流
  （真机 V1–V7 全过，全量 2401/2401）`，--no-ff 合并提交；分支 `stage2-dex-permissions`
  保留未删，与 stage0-probes/stage1-frontend-ir 同例）。main 原为 `c862f21`（第 1 阶段合入点）。
- 合入后验证（main 上，2026-12-02）：重建通过（`tiecc 0.0.1-dev (IR v1, c499041)`）；
  全量套件 **2401/2401**，0 失败，0 跳过，构建 0 警告（e2e 问候 APK 51,273 字节，
  SHA-256 `3f090da5f72d3bf6f685c96ae2fc2edb71b960485f551ea2b3a9d89985b0bcfb`，与 D-INT-47
  报告一致）。
- 合入后权限演示 APK（main 上重打）：**54,510 字节**，SHA-256
  `53295861595b7dd9329e1ad46763daedb50c110a9ed581587bec1a0a74a1cae9`——与合入前最终包逐字节
  一致（合并提交本身无冲突消解改动，main 的代码树与分支尖端一致；APK 逐字节一致是证据）。
  三重验证全过：tiecc verify-apk PASS（10 项）；apksigner Verifies（v2 ✓、v3 ✓，v1 false
  为自研签名既有形态）；aapt2 属性全对（package、minSdk=26、targetSdk=35、CAMERA、
  hasCode=true、主 Activity、exported=true、configChanges=4000、launchMode=1、
  screenOrientation=-1、lib_name=`permissiondemo`、label=`权限演示`）。
- 真机结论：V1–V7 已在合入前最终包上全过（见 W12 最终结论一节）；合入后未再真机重验
  （合入不改代码行为）。不推送（本仓无远端）。
- 附记：`tests/backend-aarch64/.build/harness` 与 `test_backend` 两个二进制在仓内已被跟踪
  （自第 1 阶段起），套件每次跑都会改动它们；本次合入把分支上的版本带进 main，属既有状态，
  未新增入库的构建产物（APK 与调试密钥仍不入库）。
