# W9 NOTES — 绑定接线：DEP-1 + 平台 android.jar 发现与签名核对

分支 `stage2-dex-permissions`，基底 f949762（W5/W6，全量 1397/1397）。
本轮只改 `src/binding/*` 与 `tests/binding/*`，**不提交、不推送、不改
`stage2/STAGE2-REPORT.md`、不改 `src/cli/*`、不改 `src/manifest/*`、
不改 `src/packaging/*`**。版本仍 `0.0.1-dev`，构建 0 警告。

工作树里另有 W7/W8 的并行改动（manifest/packaging/cli），不是本轮的，
本轮未碰。

## 改动文件清单（本轮）

| 文件 | 改动 |
|---|---|
| `src/binding/android_jar.h`（新） | 平台签名表（9 行）、`AndroidJarOptions`、`FindAndroidJar`、`VerifyPlatformSignatures`、`LoadBindingsWithPlatform`（DEP-1 汇合入口） |
| `src/binding/android_jar.cpp`（新） | 上述实现；新诊断码 BND-133（找不到平台 jar）、BND-134（平台方法签名缺失） |
| `src/binding/CMakeLists.txt` | 加入 `android_jar.cpp` |
| `src/binding/binding_table.cpp` / `.h` | 方法索引改为增量更新（删 `RebuildMethodIndex`）；见“性能修复”节 |
| `src/binding/class_file.cpp` | Signature 一致性比对推迟到类 Signature 读出后（类级类型变量）；见“BND-118 修复”节 |
| `src/binding/descriptor.cpp` / `.h` | `SignatureEraser` 重构 + `EraseSignatureWithOuter` + `ParseTypeVarBounds`；空类界 `::` 擦除改为第一接口界 |
| `tests/binding/run_tests.py` | 编译清单加入 `android_jar.cpp` |
| `tests/binding/test_binding.cpp` | §6 加 5 条擦除单测；新增 §13 发现顺序、§14 真 jar 签名核对、§15 DEP-1 汇合 |

## 9 条签名的逐条核对结果（对真 android.jar）

核对分两路独立进行，均命中 8/8 平台行：

1. **javap（独立于本轮代码）**：`javap -classpath android.jar` 逐类核对。
2. **本轮实现**：`BindingTable::load({android.jar})` + `VerifyPlatformSignatures`
   （精确 `(类, 方法, 描述符)` 命中），binding 套件 §14 断言。

| # | 类 | 方法 | 描述符 | 结果 |
|---|---|---|---|---|
| 1 | `android/app/Activity` | `requestPermissions` | `([Ljava/lang/String;I)V` | 命中（另有一重载 `([Ljava/lang/String;II)V`，精确描述符命中第 1 条） |
| 2 | `android/content/Context` | `checkSelfPermission` | `(Ljava/lang/String;)I` | 命中（抽象方法） |
| 3 | `android/app/Activity` | `shouldShowRequestPermissionRationale` | `(Ljava/lang/String;)Z` | 命中（另有一重载 `(Ljava/lang/String;I)Z`，精确描述符命中第 1 条） |
| 4 | `android/content/Context` | `registerReceiver` | `(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;)Landroid/content/Intent;` | 命中（抽象方法；另有 3 个重载，精确描述符命中第 1 条） |
| 5 | `android/content/Intent` | `getAction` | `()Ljava/lang/String;` | 命中 |
| 6 | `android/content/Intent` | `getData` | `()Landroid/net/Uri;` | 命中 |
| 7 | `android/net/Uri` | `toString` | `()Ljava/lang/String;` | 命中（抽象方法） |
| 8 | `android/content/IntentFilter` | `<init>` | `(Ljava/lang/String;)V` | 命中（另有一重载 `(Ljava/lang/String;Ljava/lang/String;)V`，精确描述符命中第 1 条） |
| 9 | `<应用包>.TieDirectReceiver`（载体类） | `<init>` | `()V` | **不在 android.jar 里——按设计本就不在**。载体类由编译器生成进 DEX，其 `<init>` 由 W1/W2 的载体模板测试核对（本轮签名表以 `in_platform_jar=false` 标出该行，`VerifyPlatformSignatures` 跳过它；空表负向对照确认 8 行全缺时报 8 个 BND-134） |

## android.jar 有效 API 级别：验证结论与未 pin 部分

实测对象：`~/workspace/aster-tiecode-plugin/tools/android.jar`，
9,914,912 字节、5,985 条目、其中 `.class` 5,981 个、全部 major 52。

- **MANIFEST 未写 API 级别**：`META-INF/MANIFEST.MF` 只有
  `Manifest-Version: 1.0` 与 `Created-By: soong_zip`（AOSP 构建产物），
  无 API 级别字段。**此项未 pin，无法从 jar 本身直接读出。**
- **VERSION_CODES 顶到 35**：`android.os.Build$VERSION_CODES` 含
  `VANILLA_ICE_CREAM = 35`，无 `BAKLAVA`（36）。这是“API 35 存根”的
  强证据，但常量表顶值不等于清单声明的 API 级别，仍属推断。
- **`OnBackInvokedDispatcher` 存在**（`android/window/OnBackInvokedDispatcher.class`，
  511 字节，接口，含 `registerOnBackInvokedCallback`），说明 API ≥ 33。
- **订正任务书前提**：任务书称“NotificationChannelGroup 缺失令人困惑”。
  **实测存在**：`android/app/NotificationChannelGroup.class`（2,472 字节，
  major 52），`javap` 可见完整成员（构造器、`getId`/`getName`/`getChannels`/
  `isBlocked`/`clone` 等）。该 jar 不是“裁剪到缺 NotificationChannelGroup”
  的形态；先前的“缺失”说法不成立，特此纠正。
- **结论**：证据一致指向 **API 35 存根**（VERSION_CODES 顶 35、无 36 常量、
  全部 major 52），但 MANIFEST 无声明，**严格意义上仍未 pin**。W10 仍须
  以 targetSdk 35 构建验证为准；若将来需要 pin，应以 AOSP 构建来源或
  `android.os.Build.VERSION.SDK_INT` 的存根值核对，不应只凭常量表顶值
  写死。

## 诊断码冲突：设计附录 A.3 的 BND-131 不能用（已改新码）

- 设计附录 A.3 把 BND-131 定为“平台 android.jar 找不到”。但 **BND-131
  在第 1 阶段已被定义并实现**：第 1 阶段设计附录 A.3“重复类内容不同
  （附两来源）”，`src/binding/binding_table.cpp:218` 与 binding 套件 §7
  均已用 BND-131 指重复类冲突。按设计 §0.5（S2-S6：诊断码只加不改，
  不复用、不改义），复用 BND-131 会把“找不到平台 jar”与“重复类内容
  不同”混成同一个码，违反只加不改。
- 本轮改用空闲码（全仓 grep 确认无任何一处使用）：
  - **BND-133**：平台 android.jar 找不到（发现顺序穷尽仍无，或权威路径
    不存在）。
  - **BND-134**：平台方法签名与 android.jar 不符（每缺一行报一个）。
- **W13 须订正设计文档**附录 A.3：BND-131 那行改为 BND-133（找不到）并
  补 BND-134（签名不符）。本轮未改设计文档（W13 所有）。

## 发现顺序与权威路径裁决（D-W9-1，待 W13 确认）

设计 §1.2.7 只列了发现顺序，未说明“某一级已设置但文件不存在时是
报错还是继续往下找”。本轮实现按 fail-closed（S2-S5）定：

- `--android-jar` 与 `TIECC_ANDROID_JAR` 是**权威路径**：已设置但文件
  不存在 → 立即报 BND-133（附该路径），**不继续往下找**。理由：显式
  指定的 jar 一旦被静默换成另一份（可能不同 API 级别），平台 API 表面
  会无声变化；报错比“看似成功实则换了 jar”诚实。
- `$ANDROID_HOME/...` 与内置 fallback 是**环境候选**：文件不存在 →
  继续往下一级；全部穷尽仍无 → 报 BND-133（附全部试过的候选路径）。
- 测试 §13 覆盖全部 7 种情形（含两个“不继续往下找”的负向对照）。
- 若总协调员 / W13 认为 env 也应继续往下找，改动点只有
  `FindAndroidJar` 里的两处 early-return，测试 §13(d) 须同步改。

## DEP-1 汇合形态（`LoadBindingsWithPlatform`）

- 入口签名：`LoadBindingsWithPlatform(deps, jar_opts, opts, diags)`，
  其中 `deps` 是已解析的 `@外部依赖库` 声明（`DependencyDecl` 向量，
  空 = 问候程序）。函数内先 `ExpandDependencies`（目录展开、去重、
  BND-14x），再把平台 jar 作为最后一项拼进同一份
  `load_from_dependencies` 调用：**一次建表**，重复类规则（BND-131）
  同时适用于用户依赖与平台 jar 之间（用户 AAR 若自带内容不同的
  `android/app/Activity`，即报 BND-131，不静默覆盖）。
- 平台类记 `packaged=false`（SourceRef，编译期只读、不打包；其类永不
  进 DEX，只以类型/方法引用出现），用户依赖类保持原 `packaged` 标志。
- 平台 jar 找不到 → BND-133；必需签名缺失 → BND-134；全程不回落手写
  表（设计 §1.2.7）。
- 问候程序（无依赖）行为不变：空依赖时只加载平台 jar；`BindingTable::load({})`
  本身未动（仍返回空表、无错误，§15(e) 断言）。
- **驱动接线是集成点（本轮未改 `src/cli/*`）**：见下节。

## 性能修复：方法索引增量更新（222,430 ms → ~1,500 ms）

- 现象：`BindingTable::load({android.jar})` 单次耗时 **222,430 ms**，
  且 binding 套件跑 3 次整 jar 加载时 280 秒超时都跑不完。
- 根因：`AddParsedClass` 每次插入一个类后都调 `RebuildMethodIndex()`
  全量重建 `(类, 方法, 描述符)` 索引，复杂度 O(n²)。实测缩放：
  66 类 15 ms、342 类 453 ms（比值 30× ≈ (342/66)²=27×），外推
  5,981 类约 139 秒，与实测 222 秒同量级。
- 修：只为新插入的类增量登记其方法（`binding_table.cpp`，
  `RebuildMethodIndex` 删除）。等价性证明：方法键以二进制类名为前缀
  （无跨类冲突），`ParseClassFile` 以 BND-117 拒绝类内同名同描述符
  （无类内冲突），故新类的键必然全新，增量登记结果与全量重建逐项
  相同；去重路径（字节相同）不新增方法，无需登记；冲突路径直接返回
  false，不登记。
- 效果：android.jar 整读 **222,430 ms → 1,456 ms**（套件内实测 943 ms，
  机器负载有波动；取首次记录值 1,456 ms 为 H12 基线，见下），
  appcompat 453 ms → 210 ms，annotation 15 ms → 5 ms。
  全量套件回归见“套件结果”节。
- H12 基线（首次记录值）：android.jar 全量读表 **~1.5 秒**（5,981 类，
  -O2 主机实测 943–1,700 ms 之间波动，取 1,456 ms 记为基线参考值；
  与第 1 阶段“48 包 < 500 ms”是不同量级——平台 jar 单文件即 5,981 类，
  不是 48 包的量级，W13 锁基线时应单列一行）。

## BND-118 修复：65 个类加载失败 → 0（android.jar 全绿）

- 现象：修索引前整 jar 加载 `classes=5916, errors=65`，65 个错误全是
  BND-118“方法 Signature 擦除后与描述符不一致”。其中
  `android/content/Intent` 本身加载失败——9 条签名核对会直接失败，
  W9 交付物无从谈起，故必须在本轮修掉（根因在 `src/binding/*` 内，
  属 W9 范围）。
- 65 条全部分类（逐条核对 `/tmp/w9_errs.txt` 的 65 行，无“其它”）：
  - **38 条：空类界 `::`**。方法级类型参数只有接口界，如
    `<T::Landroid/os/Parcelable;>(Ljava/lang/String;)TT;`，擦除应为
    第一接口界 `Parcelable`（JLS §4.4 最左界），旧代码无条件擦成
    `Object`。修：`descriptor.cpp` 的 `SignatureEraser::ParseTypeParams`
    里类界为空时取第一接口界的擦除；无界时才取 Object。
  - **27 条：类级类型变量**。方法签名引用类上声明的类型变量，如
    `AdServicesOutcomeReceiver` 的 `(TE;)V`（E 界为 Throwable）与
    `GenericDocument$Builder` 的 `TBuilderType`。旧 `EraseSignature`
    只认方法自身的 `<...>`，类级变量一律擦成 Object。修：新增
    `EraseSignatureWithOuter(sig, outer_bounds, ...)` 与
    `ParseTypeVarBounds(sig, ...)`；`class_file.cpp` 把字段/方法
    Signature 的一致性比对推迟到类属性读完之后，用类 Signature 解析
    出的类级类型变量界作 outer 再比对（形态检查仍在原地 inline 做，
    只推迟“擦除值 vs 描述符”的比对；枚举构造器 quirk 豁免原样保留）。
- 效果：android.jar **5,981 类、0 错误**（修前 5,916 类、65 错误）。
  旧行为对照：`EraseSignature("<T::...Parcelable;>(...)TT;")` 等 5 条
  新单测（§6）钉住两处修复；`ParseTypeVarBounds` 另有 3 条单测。
- 附带说明：字段 Signature 同样改走推迟比对（同机理；本 jar 里字段
  无此情形，属防御性一致处理，不另立项）。

## 类文件 major 过滤（第 0 段阈值，沿用）

- `ParseClassFile` 已有：major > 52 → BND-121，major < 45 → BND-122，
  在常量池之前检查（设计 §5.3 步骤 1）。android.jar 全员 major 52，
  过滤不触发（§14 逐类断言 5,981 个类的 `sources[0].major == 52`）。
- 本轮新增 §15(c)：依赖加载路径上 major 53 的类 → BND-121（此前
  只在 `ParseClassFile` 直调层面有单测 §5，未覆盖 `load` 路径）。

## --android-jar 旗标接线：给总协调员的集成点写法建议

本轮未改 CLI。驱动层（`src/cli/driver.cpp` 的两处
`BindingTable::load({}, diags_)`：`run_diagnose` 约 186 行、
`runPipeline` 约 238 行）建议按以下形态接线（供总协调员 / W8 采纳，
本轮只给写法，不动手）：

```cpp
// 1. options 里加字段（src/cli/options.h，与 --no-sign 的接线形态一致）：
//    std::string android_jar;  // --android-jar <路径>，空 = 未传
//    解析：--android-jar <路径>（长选项；短选项不另设，与设计 §7.4 的
//    CLI 表一致）。--android-jar 与 TIECC_ANDROID_JAR 同时存在时旗标优先
//    （FindAndroidJar 已按此顺序实现，驱动只需透传）。
// 2. 依赖清单来源（DEP-1 的另一半，本轮未做，需 sema 侧提供）：
//    Sema 跑完后从 AST/语义结果里收集 @外部依赖库 声明（解析用现成的
//    ParseDependencyDecl，base_dir 取声明文件的目录），得到
//    std::vector<DependencyDecl> deps；问候程序无声明 → 空向量。
//    注意时序：绑定表须在 Sema 之前建好（Sema 构造取 bindings），而
//    依赖声明要从解析后的 AST 里取——驱动须先做一遍“只解析、取声明”
//    的轻量扫描（或 Sema 侧在构造前提供静态提取函数），不能等 Sema
//    跑完再建表。两种时序的取舍由总协调员定，本轮不替驱动选。
// 3. 两处调用点统一换成：
//    AndroidJarOptions jar_opts;
//    jar_opts.explicit_path = options_.build.android_jar;  // 字段名按 1.
//    jar_opts.min_sdk = cfg.min_sdk;  // 工程 minSdk（默认 26）；
//    //  fallback_path 留空 = 用内置默认（$HOME/.../tools/android.jar）。
//    BindingTable bindings =
//        LoadBindingsWithPlatform(deps, jar_opts, BindingOptions{}, diags_);
//    if (diags_.has_errors()) return 1;
//    其余管线（前端、DEX、打包）不改：bindings 已含平台类，
//    build_carriers / DexBackend 的 BindingTable 参数原样透传。
```

- **未决（请总协调员定）**：平台 jar 是否每次构建都加载。
  `LoadBindingsWithPlatform` 按设计是无条件加载（找不到即 BND-133
  硬失败）。后果：没有 android.jar 的机器上，连问候程序构建都会失败
  （本机 fallback 存在，故本机问候构建不受影响）。两个选项：
  (A) 无条件加载（按设计字面；android.jar 成为必需的工具链文件，
  与 NDK/JDK 同等地位；`tiecc new` 的文档须写明）；
  (B) 仅当工程用到权限/广播/返回数据（即 `build_carriers` 会产 DEX）
  或声明了 `@外部依赖库` 时加载平台 jar，其余构建走旧的
  `BindingTable::load(deps)`（问候程序完全不受影响）。
  本轮推荐 (B) 作默认、(A) 作备选——问候程序“行为不变”是设计 §4
  第 7 项的明文要求，(B) 更贴合该句；但决定权在总协调员（涉及
  `tiecc build` 在无 jar 机器上的行为承诺）。无论选哪项，BND-133
  的触发条件不变（选 (B) 时，只在“需要平台 jar 的构建”里触发）。
- 另：`--android-jar` 的 CLI 单测（设计 §8.2 cli 表“--android-jar
  发现顺序”）在驱动接线后由 W8/总协调员补，本轮的 §13 是 binding
  层的发现顺序单测，不替代 CLI 层测试。

## 套件结果

| 套件 | 结果 | 基线 |
|---|---|---|
| binding（`python3 tests/binding/run_tests.py`） | **83/83** | 53/53（+30：§6 擦除 5 条、§13 发现 7 条、§14 平台核对 11 条、§15 DEP-1 7 条） |
| 全量第 1 次（后台） | TOTAL 1388 passed, 0 failed，但 packaging 套件 0/0/0（编译失败，未跑） | 1397/1397 |
| 全量第 2 次（`python3 tests/run_all.py /tmp/tiedirect-s2-binding/src/cli/tiecc`） | **TOTAL 1519 passed, 0 failed, 0 skipped，全绿**（native 566、binding 83、cli 66、dex 218、hir 10、ir 35、lexer 7、manifest 109、packaging 131、parser 8、runtime 255、sema 30、e2e 1） | 1397/1397 |

- 第 1 次全量的 packaging 0/0/0 是 W8 在同一工作树里边改边跑的中途状态
  （`test_packaging.cpp:878` 用了未声明的 `EndsWith`，编译失败）；随后
  W8 修掉该处，packaging 单独重跑 130/131（仅 `sign: deterministically
  signed apk verifies` 失败，该测试用空绑定表、只走签名/验签路径，与
  本轮改动无关）；第 2 次全量时 W8 已修好，packaging 131/131，全量
  1519 全绿。W7/W8 的并行改动（manifest 50→109、cli 56→66、packaging
  108→131）均计入第 2 次全量数，不是本轮的增量。

- android.jar 整读耗时（H12 基线参考值）：**1,456 ms**（-O2 主机，
  5,981 类 0 错误；套件内同项实测 943 ms，机器负载波动区间
  943–1,700 ms，W13 锁基线时取多次中位值）。
- 构建：cmake Release `tiecc` 0 警告；`tiecc --version` →
  `tiecc 0.0.1-dev (IR v1, f949762)`。
- 主机未真验：无设备；权限弹窗、广播、DEX 加载的真机验证是 W12
  的事。本轮验收 = 套件 + 签名核对 + 加载耗时。

## 未决问题（交总协调员）

1. **设计文档订正（W13）**：附录 A.3 的 BND-131 复用问题——BND-131
   已有“重复类内容不同”之义，平台 jar 找不到须用 BND-133、签名不符
   须用 BND-134（本轮已实现并测试）。另 D-W9-1（权威路径不继续往下
   找）请 W13 确认后写入 §1.2.7。
2. **平台 jar 是否每次构建都加载**（见“--android-jar 旗标接线”节
   的 (A)/(B)，请总协调员定；本轮推荐 (B)）。
3. **DEP-1 的另一半**：`@外部依赖库` 声明从 AST 到驱动的提取时序
   （先解析取声明再建表 vs Sema 内提取），需驱动层定，本轮只提供了
   汇合入口 `LoadBindingsWithPlatform`。
4. **android.jar API 级别仍未 pin**（见“API 级别”节）：证据指向 35，
   MANIFEST 无声明；W10 以 targetSdk 35 构建验证为准。
5. **性能基线锁定（W13）**：android.jar 整读耗时取多次中位值后单列
   一行（与“48 包 < 500 ms”不是同一量级，不宜共用一行基线）。
