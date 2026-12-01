# P0-4：DEX 最小 section 集验证（section-set）

- 日期：2026-12-01
- 依据：设计文档 `docs/TIEC-DIRECT-COMPILER-DESIGN.md` §5.1（推断必要集）、§5.3（ART 校验要求）、§5.6（debug_info 可选）、§6.2–§6.3（Manifest 与打包形态）
- 核查对象：`stage0-probes/min-dex/classes.dex`（448 字节，SHA-256 `77abb90106e2ef2551dd47371f46befb87aa308ad66d5a1a93c6cb9ac27f2e89`）
- 核查脚本：`check_section_set.py`（独立实现，不 import 发射器代码），日志 `check_section_set.log`
- **结论一句话：推断集在结构层面逐项成立（独立核查 56/56 通过），但“最小 DEX 可被 ART 加载”这一核心断言仍未证实——主机无任何 DEX/ART 工具，真机验证尚未做。**

## 1. §5.1 推断必要集逐项对照

逐项状态由 `check_section_set.py` 实测（读 header + map_list + class_def + class_data + code_item），非抄 MIN-DEX.md 的记载。

| # | 节（设计 §5.1） | 状态 | offset | size | 按设计推断是否可接受 |
|---|---|---|---|---|---|
| 1 | header | 存在 | 0 | 112 | 是。magic `dex\n039\0`；checksum `0xcc403db5`（Adler-32）与 signature `b5c5e8c443fbe23c5c4c6252c334479bfd53a9e0`（SHA-1）均与内容一致；`map_off = 324` 非零；`file_size = 448`；`endian_tag = 0x12345678` |
| 2 | string_ids | 存在 | 112 | 6 × 4 = 24 | 是 |
| 3 | type_ids | 存在 | 136 | 3 × 4 = 12 | 是 |
| 4 | proto_ids | 存在 | 148 | 1 × 12 = 12 | 是（`shorty = "L"`，返回 `Ljava/lang/String;`，无参数） |
| 5 | field_ids | **为 0 缺省** | 0 | 0 | 按推断可接受（本探针无字段）；是否被 ART 接受**未核实**（见 §5 第 4 项） |
| 6 | method_ids | 存在 | 160 | 1 × 8 = 8 | 是（`Probe.hello()Ljava/lang/String;`） |
| 7 | class_defs | 存在 | 168 | 1 × 32 = 32 | 是（`class_idx = 0`，`superclass_idx = 1`，`access_flags = PUBLIC`） |
| 8 | class_data_item | 存在 | 290 | 8 | 是（`static_fields = 0, instance_fields = 0, direct_methods = 1, virtual_methods = 0`；direct 方法 `access = 0x9`，`code_off = 300`） |
| 9 | code_item | 存在 | 300 | 22 | 是（16 字节头 + 3 码元：`const-string v0, string@4` / `return-object v0`；`registers = 1, ins = 0, outs = 0, tries = 0`；4 字节对齐） |
| 10 | string_data_item | 存在 | 200 | 90（6 条） | 是（data 区首节） |
| 11 | type_list | **为 0 缺省** | —（无此节） | 0 | 按推断可接受（无参数、无接口：`parameters_off = 0`，`interfaces_off = 0`）；是否被 ART 接受**未核实**（见 §5 第 5 项） |
| 12 | map_list | 存在 | 324 | 4 + 10 × 12 = 124 | 是（10 条，按偏移升序、不重叠、覆盖 `[0, 448)`） |

文件其余字节：data 区 `string_data_items` 200–289、`class_data_item` 290–297、
对齐填充 298–299（零字节）、`code_item` 300–321、对齐填充 322–323（零字节）、
`map_list` 324–447。`data_off = 200`，`data_size = 248`，`data_off + data_size == file_size`。

## 2. 其他节：为 0 / 缺省逐项

| 节 | 状态 | 实测依据 | 按设计推断是否可接受 |
|---|---|---|---|
| `call_site_ids` | 缺省（header 无此字段；map_list 无 `CALL_SITE_ID_ITEM`） | map_list 10 条中无此类型 | 是。设计 §5.1：仅 `invoke-custom` / `invoke-polymorphic` 时需要；本探针不用，§5.3 明确避开未核实区 |
| `method_handles` | 缺省（map_list 无 `METHOD_HANDLE_ITEM`） | 同上 | 是，同上 |
| `annotations`（`ANNOTATION_ITEM` / `ANNOTATION_SET_ITEM` / `ANNOTATION_SET_REF_LIST` / `ANNOTATIONS_DIRECTORY_ITEM`） | 缺省 | `class_def.annotations_off = 0`；map_list 无四类注解条目 | 是。本探针无注解；回调载体类需 `@JavascriptInterface` 等运行期注解时须补（MIN-DEX.md §8.4） |
| `static_values`（`ENCODED_ARRAY_ITEM`） | 缺省 | `class_def.static_values_off = 0`；map_list 无 `ENCODED_ARRAY_ITEM` | 是。本探针无静态字段 |
| `debug_info_item` | 缺省 | `code_item.debug_info_off = 0`；map_list 无 `DEBUG_INFO_ITEM` | 按设计 §5.6“调试信息整体可选”可接受；是否被 ART 接受**未核实**（见 §5 第 3 项） |
| `link_data` | 缺省 | `link_size = 0`，`link_off = 0` | 是。未链接文件为空（设计 §5.1 文件顺序注记） |
| `source_file` | 缺省 | `class_def.source_file_idx = 0xffffffff`（`NO_INDEX`） | 是（无源文件名）；是否被 ART 接受**未核实**（见 §5 第 9 项） |
| `field_ids` | 为 0 缺省（见 §1 第 5 行） | `field_ids_size = 0`，`field_ids_off = 0`；map_list 无 `FIELD_ID_ITEM` | 按推断可接受；**未核实** |
| `type_list` | 为 0 缺省（见 §1 第 11 行） | map_list 无 `TYPE_LIST` | 按推断可接受；**未核实** |
| `try_item` / `encoded_catch_handler_list` | 缺省 | `code_item.tries_size = 0` | 是。本探针无异常处理 |

补充：空节**不进 map_list**（`field_ids`、`type_list`、`call_site_ids`、`method_handles` 等均无条目）。
这是 dx/d8 的惯例（MIN-DEX.md §6）：空节的 off 为 0，若列入会与 header 的偏移重叠。
该惯例本身**未核实**（见 §5 第 7 项）。

另有一项本探针结构之外的缺省：**类无 `<init>` 构造器**（只有一个静态方法 `hello()`）。
DEX 层面类无构造器是合法的（构造器只是普通 direct 方法），`Class.forName` + 静态方法调用
理论上不需要构造器；但 `new Probe()` / 反射实例化在运行期会失败。是否影响本次验证目标，
**未核实**（见 §5 第 8 项）。

## 3. 主机工具核查记录

核查时间：2026-12-01 12:23 UTC；主机：Ubuntu 24.04.5 LTS，x86_64。

| 工具 | 结果 | 说明 |
|---|---|---|
| `dexdump` | **无**（`command -v` 未找到；全盘 `find / -maxdepth 4` 无此文件） | 无法做第三方反汇编/结构核对 |
| `d8` | **无** | 无法做 dx/d8 交叉编译对照 |
| `dex2oat` | **无** | 无法在主机上模拟安装时 AOT 编译与校验 |
| `dexlist` | **无** | — |
| `art` / `dalvikvm` | **无** | 无 ART 运行时可加载验证 |
| `dx`、`dexmerger`、`smali`、`baksmali`、`jadx` | **无** | — |
| `apksigner`、`zipalign`、`aapt`、`aapt2` | **无** | 主机不能做 APK 签名/对齐/资源编译 |
| `adb`、`fastboot` | **无** | 主机不能直连真机；发包须走既有渠道（见 §4.4） |
| Android SDK（`ANDROID_HOME` / `ANDROID_SDK_ROOT`，`/usr/lib/android-sdk`、`/opt/android-sdk`、`~/sdk`） | **无** | — |
| `java` / `javac` / `keytool` | 有（OpenJDK 21.0.13.1，`/usr/bin/java`） | 仅 JDK，无 Android build-tools；对 DEX 验证无帮助 |

**结论：主机无此工具，未验证。** 本阶段未做任何第三方工具交叉核对；
`check_section_set.py` 的 56/56 是“按 DEX 格式规范自查结构自洽”，不是 ART 接受性验证。
不得把 56/56 理解为“可加载”。

## 4. 真机验证方法（本阶段只准备方法与产物，不实际发包上真机）

目标真机：用户真机 NX789J、SDK 36、aarch64（Android 16）。验证目标就是
`Class.forName("com.tiedirect.probe.Probe")` 成功并调 `hello()` 返回 `"TieDirect"`。

### 4.1 把 classes.dex 打进 APK 的步骤

复用 Aster 已验证的打包形态（`src/aster.cpp:18576 buildApk`；设计 §6.3），不写新打包代码。
最小验证 APK 的条目：

1. **AndroidManifest.xml**（二进制 XML，AXML；复用 Aster `AXML::nativeActivity` 结构）：
   `package` 取探针包名（如 `com.tiedirect.probe`）；`uses-sdk minSdk 26 / targetSdk 35`（Q4 定值）；
   `application` 节点含一个 `android.app.NativeActivity` activity（`MAIN` + `LAUNCHER` intent-filter，
   `meta-data android.app.lib_name` 指向第 2 步的 `.so`）；`application android:hasCode="true"`
   （APK 含 DEX 代码，不能沿用纯 NativeActivity 的 `hasCode="false"`）。
2. **classes.dex**（本探针产物，448 字节，SHA-256 见文首）：ZIP 条目名即 `classes.dex`，
   放 APK 根目录；压缩方式用 DEFLATED（常规 APK 形态；STORED 亦可，ART 两种都接受，
   但须与 zipalign 的 4 字节对齐要求一致——未压缩条目才需对齐）。
3. **lib/arm64-v8a/libprobe.so**：最小原生库，只导出 `ANativeActivity_onCreate`；
   入口内经 JNI 做验证调用（见 §4.2）。`.so` 的 ZIP 条目按页对齐（4096 或 16384，
   与目标设备页大小一致；Aster `buildApk` 的 `--page-size` 形态）。
   `--abi arm64-v8a` 须与 ELF 头 `e_machine = AArch64` 一致，否则安装时报
   `INSTALL_FAILED_NO_MATCHING_ABIS`（Aster 已验证的自查点）。
4. **resources.arsc + res/drawable-nodpi/ic_launcher.png**（可选，但建议带上）：
   Aster 打包形态含图标与 `app_name` 字符串表；最小验证可只留 `app_name`，
   图标缺省时 launcher 用系统默认图标，不影响验证。
5. **签名 v1 + v2 + v3 三重签名**（Aster `buildApk` 默认形态；RSA PKCS#1 v1.5 + SHA-256；
   debug 密钥首次自动生成并复用项目密钥，`--sign-mode debug` 默认；
   release 须自带 `--keystore/--cert`，编译器绝不代造）。
   签名后做内存内自验 v1+v2+v3（Aster 同款哲学：自验不过不写盘），再用
   `aster verify-apk`（若可用）核对签名结构。
6. **发包**：主机无 `adb`，走既有渠道把 APK 发到真机（此前 APK 真机验证走 WhatsApp 频道；
   真机侧用文件管理器或 `pm install` 安装）。

注：不在 DEX 里加 Java Activity 子类。验证调用走原生侧 JNI（§4.2），
与设计 F2=A 的分工（DEX 只含载体类、应用逻辑走原生 `.so`）一致，
且不扩大本次探针的 DEX 形态（加 Activity 子类须补 `<init>`、onCreate 覆写、
Manifest activity 声明，是另一轮探针的事）。

### 4.2 真机上的加载与调用步骤

`.so` 的 `ANativeActivity_onCreate` 内（或首个 NativeActivity 回调内）执行：

```c
// 伪代码：只描述调用顺序，不作为可编译代码
jclass c = (*env)->FindClass(env, "com/tiedirect/probe/Probe");
// 或 Class.forName("com.tiedirect.probe.Probe")，等价；FindClass 在 native 侧更直接
jmethodID m = (*env)->GetStaticMethodID(env, c, "hello", "()Ljava/lang/String;");
jstring r = (*env)->CallStaticObjectMethod(env, c, m);
const char *s = (*env)->GetStringUTFChars(env, r, NULL);
__android_log_print(ANDROID_LOG_INFO, "TieDirect-P04", "hello() = %s", s);
```

要点：

- `FindClass` 用斜杠分隔的二进制名 `com/tiedirect/probe/Probe`；`Class.forName` 用点分隔
  `com.tiedirect.probe.Probe`。两者任选其一，报告里写明用的是哪一个。
- `hello` 是静态方法，进 `direct_methods`；取 `GetStaticMethodID`，签名 `()Ljava/lang/String;`。
- 调用后立即查 `ExceptionCheck`：有异常即记为失败并打印异常（`ExceptionDescribe` 输出到 logcat），
  不继续往下走。
- `GetStringUTFChars` 取回 UTF-8 后与 `"TieDirect"` 做 `strcmp`。

### 4.3 判定标准（全部满足才算通过）

| # | 判定项 | 通过标准 |
|---|---|---|
| V1 | 安装成功 | `pm install` / 包安装器返回成功；logcat 无 `INSTALL_FAILED_DEXOPT`、无 dex2oat 报错 |
| V2 | 类可加载 | `FindClass` / `Class.forName` 返回非空，无 `ClassNotFoundException`、`NoClassDefFoundError`、`VerifyError` |
| V3 | 方法可解析 | `GetStaticMethodID` 返回非空，无 `NoSuchMethodError` |
| V4 | 调用返回预期值 | logcat 出现 `hello() = TieDirect`，且 `strcmp` 结果为相等；无异常 pending |
| V5 | 应用不崩溃 | 启动后 NativeActivity 正常进入前台，无 `FATAL EXCEPTION` |

V1–V5 全过，§5.1 推断集的“可加载”断言才算成立；任一项失败即按 §4.4 定位。

### 4.4 失败时如何定位（区分 DEX 结构错 / 打包错 / 签名错）

| 现象 | 归类 | 定位方法 |
|---|---|---|
| 安装时 `INSTALL_FAILED_DEXOPT`；logcat 有 `dex2oat` / `dexopt` 报错（如 `Verification failed`、`register vN has type X but expected Y`、无效控制流） | **DEX 结构错 / ART 校验拒绝** | 看 dex2oat 的具体报错行：它点名哪条规则；对照 §5.3 的自验清单逐项排查；先复核 `check_section_set.py` 是否仍 56/56（排除产物被改写） |
| `ClassNotFoundException` / `NoClassDefFoundError`，但安装成功 | **打包错**（DEX 未进 APK 或条目名不对） | 解包 APK（`unzip -l`）：确认根目录有 `classes.dex`；确认其 SHA-256 与探针产物一致；确认 `application hasCode="true"` |
| `VerifyError`（类加载时）/ `NoSuchMethodError` | **DEX 内容错** | 类存在但方法解析失败：核对 `method_ids` / `class_data` / `code_item`（`check_section_set.py` 相关项）；可能是 proto/method 表排序或 code_off 错误 |
| `INSTALL_PARSE_FAILED_*`（如 `INSTALL_PARSE_FAILED_BAD_MANIFEST`） | **打包错**（Manifest） | 核对 AXML：package 名、activity 声明、`meta-data lib_name` 与 `.so` 文件名一致 |
| `INSTALL_FAILED_NO_MATCHING_ABIS` | **打包错**（`.so`） | 核对 `--abi arm64-v8a` 与 ELF `e_machine = AArch64` 是否一致 |
| 安装时签名报错（`INSTALL_PARSE_FAILED_NO_CERTIFICATES`、v2 block 校验失败）或 `verify-apk` 报 v1/v2/v3 任一失败 | **签名错** | 与 DEX 无关：复核签名步骤（密钥、APK Signing Block 位置、ZIP 中央目录未被改写）；重新签名后复测 |
| `INSTALL_FAILED_*` 其他（如存储空间、版本降级） | 与本探针无关 | 按 Android 安装错误常规排查，不记入推断集结论 |
| `hello()` 返回非 `"TieDirect"` 但无异常 | **DEX 内容错**（指令/字符串索引错） | 核对 `const-string` 的 string 索引（应为 string@4 `"TieDirect"`）与 code_item 反汇编 |

定位顺序建议：先确认 APK 解包结构（打包/签名问题最容易排除），再看安装期 dex2oat 日志
（DEX 结构问题），最后看运行期 logcat（内容问题）。三类错误不要混记：
签名错与 DEX 无关，修签名重测即可，不动 DEX；DEX 结构错才回到发射器。

### 4.5 可选的安装前结构关卡（不替代真机加载）

若真机侧可用 `adb shell`（需另备 adb 的机器或 Termux 内工具）：

```sh
adb push classes.dex /data/local/tmp/
adb shell dex2oat --dex-file=/data/local/tmp/classes.dex --oat-file=/data/local/tmp/probe.oat
```

`dex2oat` 退出码 0 且无 verification 报错，说明 ART 校验器接受该 DEX 的结构，
是比“装 APK 跑起来”更早的关卡；但它不等同于 V2–V4（不验证类加载与调用）。
本阶段未执行（主机无 adb、无真机连接）。

## 5. 结论与未核实清单

### 5.1 结论

- **推断集在结构层面成立**：设计 §5.1 的 12 项中，8 项存在（header、string_ids、type_ids、
  proto_ids、method_ids、class_defs、class_data_item、code_item、string_data_item、map_list——
  计 10 个存在节，含 header 与 map_list），2 项为 0 缺省（field_ids、type_list），
  另 `call_site_ids` / `method_handles` / 注解 / `static_values` / `debug_info_item` /
  `link_data` 均缺省且符合设计预期。独立核查脚本 `check_section_set.py` **56/56 通过**，
  逐项实测值与 MIN-DEX.md 的记载一致（文件 SHA-256 复核一致）。
- **“可加载”未证实**：结构自洽 ≠ ART 接受。主机无 `dexdump` / `d8` / `dex2oat` /
  `dexlist` / `art` / `dalvikvm`，无 Android SDK、无 adb，**未做任何第三方工具交叉核对**；
  最小 DEX 在 ART 上的实际可加载性须等真机按 §4 执行 V1–V5。
- **推断集的成立状态**：**结构成立、加载待证**。在真机 V1–V5 全过之前，
  §5.1 的“最小可加载集合”仍是推断，不是结论。

### 5.2 未核实清单（逐项标状态）

| # | 项 | 状态 | 说明 / 需补的验证 |
|---|---|---|---|
| 1 | ART 校验器的完整拒绝规则（硬/软失败分类、try/handler、debug info 的全部要求） | **未核实** | 设计 §5.3 已列为未核实；本文档只核对了 §5.3 明确列举的三类典型被拒情形（无效控制流、monitor 不平衡、0 长度参数类型列表）在本探针中不出现。本探针无 monitor、无 try、无参数，故三类均为空满足，不构成对校验器规则的覆盖 |
| 2 | 最小 DEX 在 ART 上的实际可加载性 | **未核实** | 须真机按 §4 执行 V1–V5；主机无工具 |
| 3 | debug_info 缺省是否可接受 | **未核实** | 设计 §5.6 称“调试信息整体可选，`debug_info_off` 为 0 即无调试信息”，但 ART 是否接受 `debug_info_off = 0` 须真机佐证；若被拒，正式发射器须按 §5.6 默认生成 debug_info |
| 4 | field_ids 为空是否可接受 | **未核实** | DEX 规范允许 `field_ids_size = 0`；但 ART 校验是否要求该节存在（或对空节有额外要求）须真机佐证。本探针无字段，是“空节可接受”断言的最小用例 |
| 5 | type_list 缺省是否可接受 | **未核实** | 同上。本探针无参数、无接口，是“无 type_list”断言的最小用例；有参数/接口时 type_list 必须存在，不在本轮范围 |
| 6 | call_site_ids / method_handles 缺省是否可接受 | **未核实**（按设计可接受） | 设计 §5.1 称仅 `invoke-custom` / `invoke-polymorphic` 时需要；本探针不用这两条指令，缺省符合设计，但仍须真机佐证“不用即不必存在” |
| 7 | 空节不进 map_list 的惯例 | **未核实** | dx/d8 的惯例（MIN-DEX.md §6）；若 ART 要求空节也列入 map_list，本探针会被拒，须真机佐证 |
| 8 | 类无 `<init>` 构造器是否影响 `Class.forName` + 静态调用 | **未核实** | 理论上不影响（构造器只是普通 direct 方法）；须真机佐证 V2–V4。若需实例化，须补 `<init>`（MIN-DEX.md §8.2） |
| 9 | `source_file_idx = NO_INDEX` 是否可接受 | **未核实** | 本探针无源文件名；须真机佐证。正式发射器有源文件时应填入 |
| 10 | dex 039 与 minSdk 26 的版本-平台匹配 | **未核实**（待澄清） | 设计 §5.1 称 dex 039“覆盖 minSdk 26 目标”，但 dex 039 是 Android 9（API 28）引入的版本；旧版 ART 遇到高于自身支持的 dex 版本可能拒绝。用户真机为 SDK 36，不影响本次真机验证；但若目标含 Android 8.x 设备，须另行确认 dex 039 是否被其 ART 接受，或改发 dex 038 |
| 11 | `invoke-polymorphic` / `invoke-custom` / `const-method-handle` / `const-method-type` 的 opcode 与格式细节 | **未核实** | 设计 §5.3 已列为未核实；一期不用，已避开，不影响本探针结论 |
| 12 | 字段/方法引用的运行时解析语义（链接、虚分派、接口解析） | **未核实** | 设计 §5.3 已列为未核实；本探针只有一个静态方法、无字段、无虚分派，不覆盖 |

### 5.3 已核实清单（本阶段实际做过的）

| # | 项 | 状态 | 证据 |
|---|---|---|---|
| A | header 各字段与 checksum / signature | **已核实** | `check_section_set.py`：magic、file_size、header_size、endian_tag、map_off 非零、Adler-32、SHA-1 均通过；SHA-256 复核与 MIN-DEX.md 一致 |
| B | §5.1 12 项逐项存在/缺省与 offset/size | **已核实** | 同上 56/56；对照表见 §1 |
| C | call_site_ids / method_handles / 注解 / static_values / debug_info / link_data 缺省 | **已核实** | 同上；逐项见 §2 |
| D | map_list 完整性（10 条、升序、不重叠、覆盖全文件、空节不列入） | **已核实** | 同上 |
| E | class_def / class_data / code_item 细节（注解与静态初值 off 为 0、source_file NO_INDEX、debug_info_off 为 0、指令为 const-string + return-object） | **已核实** | 同上 |
| F | 主机工具可用性 | **已核实** | §3：dexdump / d8 / dex2oat / dexlist / art / dalvikvm / aapt / adb 等 18 项逐一 `command -v` 核查，全盘 find 复核，均无；结论“主机无此工具，未验证” |

## 6. 文件清单

| 文件 | 说明 |
|---|---|
| `stage0-probes/section-set/SECTION-SET.md` | 本文件 |
| `stage0-probes/section-set/check_section_set.py` | 独立核查脚本（不 import 发射器代码），56/56 通过 |
| `stage0-probes/section-set/check_section_set.log` | 核查脚本运行日志 |
| `stage0-probes/min-dex/classes.dex` | 核查对象（P0-3 产物，未改动；SHA-256 复核一致） |
| `stage0-probes/min-dex/MIN-DEX.md` | P0-3 说明（引用，未改动） |
