# 第 2 阶段报告（DEX 第 1 阶段 + 权限流）

> 状态：设计已提交（`216206e`），**W0 已过**（用户 2026-12-02 09:47 真机
> logcat：`W0: PASS hello() = TieDirect`）；W1–W4 已实现并集成，已提交
> （`7c87bac`，全量 1269/1269）；W5/W6 已实现并集成，全量 1397/1397，
> 待提交。分支：`stage2-dex-permissions`。W0 已提交（`5e34da4`）。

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

## 待办（只列事实）

- W0 已过（2026-12-02 09:47，用户真机 `W0: PASS hello() = TieDirect`），
  已提交（`5e34da4`）。W1 解锁。
- W1–W4 已实现并集成，已提交（`7c87bac`，52 个文件，全量 1269/1269）。
- W5/W6 已实现（全量 1390/1390），集成时挖出 D-INT-31（只调内置不出
  DEX）已修，全量复验 1397/1397；待提交。
  下一步 W7/W8/W9（Manifest 泛化 / 打包 CLI / 绑定接线，可并行，皆依赖
  W5；W9 须用 W5 交的 9 条 API 签名清单对 android.jar 核对）。
- W10 依赖 W1–W9：`examples/permission-demo` + `tiecc new
  --permission-demo` + `build-apk` + `verify-apk` 9 项；另须核实
  android.jar 的有效 API 级别与第 2 段所需的 9 个方法签名，写入阶段报告。
  做到 W10 停下回报，不开 W12（真机验证 V1–V7 须用户在真机上执行）。
