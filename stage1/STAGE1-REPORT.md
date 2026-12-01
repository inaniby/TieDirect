# TieDirect 第 1 阶段报告（正式）

> 基底 `stage1-frontend-ir @ ae0389c`；本阶段全部文件未提交、未推送。
> 版本 `tiecc 0.0.1-dev (IR v1, ae0389c)`（用户 2026-12-01 22:04 定从
> 0.0.1-dev 开始，0.1.0 留给以后的稳定版，见 D-VER-1）。
> 本报告由第 1 阶段集成与联调（2026-12-01 晚）汇总：六路交付 + 集成期
> 临时头删除、接口适配与联调修复，数字均为集成者本人重跑结果。

## 结论总览

- **全量测试 506 通过、0 失败、0 跳过**（目标 ≥103 已超；473 为初版数，
  D-INT-17 回归用例 +15、D-INT-18 回归用例 +4、D-INT-21 回归用例 +4、
  D-INT-22 回归用例 +3、D-INT-23 回归用例 +1、D-INT-24 回归用例 +4、
  D-INT-25 回归用例 +2）；
  `python3 tests/run_all.py /tmp/tiedirect-fix18/src/cli/tiecc`，
  耗时约 3 分 49 秒，聚合退出码 0。
- **e2e 从 BLOCKED 变为 PASS**：问候程序 build-apk 退出码 0，
  APK 产出，`tiecc verify-apk` 通过。
- **问候 APK**：21,585 字节，
  SHA-256 `558b858c761c1ad98f47deeb8a30485b9d8d4955bb81aca02170e8e9dd07bb5d`
  （`816b0270…` 因 D-INT-24/D-INT-25 真机打开闪退已作废；
  `bcc484ca…` 因 D-INT-23 真机安装失败已作废；`51b9014b…` 因 D-INT-22
  已作废；`531cc5c5…` 因 D-INT-21 已作废；`be67edaf…` 因 D-INT-18
  已作废；初版 79,535 字节 `bd620b54…` 因 D-INT-17 已作废，见下）。
- **构建 0 警告**：全新构建目录 `/tmp/tiedirect-build`，
  `cmake -DCMAKE_BUILD_TYPE=Release` + `-Wall -Wextra -Werror`，
  `tiecc` 链接通过。
- **主机验证**：`.so` 导出 `ANativeActivity_onCreate`；
  qemu-aarch64 下跑 `.so` 入口 harness，stdout 恰为 `你好 TieDirect`，
  退出码 0（provisional，真机门禁仍以 V1–V5 为准）。
- **真机已验（2026-12-02 01:26–01:44，包 `558b858c…`）**：V1 过（安装成功）、
  V2 过（正常打开、无闪退）；V3 已退化（用户 2026-12-02 01:28 点头，设计
  §8.1 / §11 第 33 条：黑屏，绘制 API 未实现，屏幕文字往后放）；V4
  **未过**（用户 2026-12-02 01:42 报返回键不会退出，见 D-INT-26，修复
  已往后放）；V5 待定（随提交决定；重装结果与 V1–V4 必然一致）。
  **第 1 阶段通过判定更新为 V1/V2 过 + V3 已退化 + V4 未过（已往后放）
  + V5 待定**。

## W1–W14 完成情况

| 步骤 | 内容 | 状态 |
|---|---|---|
| W1 | 公共基础设施（`src/common/`：Arena、Diagnostics、SourceTable、UTF-8、SHA-256、ZIP、日志） | 完成 |
| W2 | 词法器（关键字注册表、归一化、分词、Token 流） | 完成；套件 7/7（§8.2 目标 8，黄金文件数未及目标，见遗留项） |
| W3 | 解析器（递归下降、AST、位置携带） | 完成；套件 8/8（§8.2 目标 12，黄金文件数未及目标，见遗留项） |
| W4 | 语义分析（Enter + Attribute 两遍、名字解析、类型检查、隐式转换） | 完成；套件 27/27（含集成期新增回归用例 `text_output_static_stdlib`，见 D-INT-16） |
| W5 | HIR（AST→HIR 降法、转储） | 完成；套件 10/10，三份黄金逐字节一致 |
| W6 | IR（HIR→IR 降法、校验器、`.tir` 转储） | 完成；套件 14/14，`greeting.tir` 逐字节一致 |
| W7 | 原生后端（指令选择、寄存器分配、ELF 发射、链接） | 完成；套件 205/205（单元 172 + 外部 33，含 qemu 真跑） |
| W8 | 绑定读取器（ZIP 解包、class 解析、绑定表、`.d.t` 校验、R.txt 读表） | 完成；套件 53/53 |
| W9 | Manifest/打包（声明表、AXML、ZIP 组装、签名、自验） | 完成；Manifest 33/33、打包 59/59 |
| W10 | CLI（`new`/`build`/`build-apk`/`diagnose`/`verify-apk`/`complete` 桩、工程配置） | 完成；套件 56/56（含集成期把 4 例 CLI-090 占位改为真实构建断言） |
| W11 | 问候程序端到端（控制台形态 + APK 形态 + `verify-apk` 通过） | 完成；e2e 1/1 PASS（集成前 BLOCKED） |
| W12 | 套件补齐（103+ 全部写完并通过） | 完成；聚合 473/473，见下表 |
| W13 | 真机验证 V1–V5 | V1/V2/V4 过，V3 已退化（用户点头），V5 待做（见真机实测结果） |
| W14 | 文档与移交（实施对照更新、模块注释、构建小结基线锁定） | 完成，本报告即实施对照；构建小结基线：见“构建验证”与“问候端到端” |

## 各套件通过数（集成者重跑，2026-12-01 晚）

| 套件 | 通过 / 失败 / 跳过 | 备注 |
|---|---|---|
| lexer | 7 / 0 / 0 | |
| parser | 8 / 0 / 0 | |
| sema | 27 / 0 / 0 | 集成前 26，+1 为 D-INT-16 回归用例 |
| hir | 10 / 0 / 0 | 三份黄金逐字节一致 |
| ir | 14 / 0 / 0 | `greeting.tir` 逐字节一致 |
| native（backend-aarch64） | 207 / 0 / 0 | 单元 174 + 外部 33；D-INT-25 断言 +2 |
| binding | 53 / 0 / 0 | |
| manifest | 41 / 0 / 0 | D-INT-21 资源图断言 +4、D-INT-22 枚举整数断言 +3、D-INT-23 exported 断言 +1 |
| packaging | 82 / 0 / 0 | D-INT-17 第 15 组 + D-INT-18 算法断言 4 条 + D-INT-24 回归用例 4 条 |
| cli | 56 / 0 / 0 | 集成前 55，4 例占位改为真实断言后 56；D-INT-20 夹具 AXML 修正后仍 56 |
| e2e | 1 / 0 / 0 | 集成前 BLOCKED（退出码 2） |
| **合计** | **506 / 0 / 0** | 目标 ≥103（初版 473，D-INT-17 回归 +15，D-INT-18 回归 +4，D-INT-21 回归 +4，D-INT-22 回归 +3，D-INT-23 回归 +1，D-INT-24 回归 +4，D-INT-25 回归 +2） |

聚合命令：`python3 tests/run_all.py /tmp/tiedirect-build/src/cli/tiecc`
（约 3 分 48 秒；CLI 套件两次 TIEKEY1 RSA-2048 生成各约 20 秒）。
构建目录 `/tmp/tiedirect-build`（全新；未复用、未删除仓内 `build/`）。

## 构建验证

- 配置：`cmake -S. -B /tmp/tiedirect-build -DCMAKE_BUILD_TYPE=Release`，
  CMake 3.28，C++17。
- 构建：`cmake --build /tmp/tiedirect-build --target tiecc -j4`，
  `-Wall -Wextra -Werror` 下 **0 错误、0 警告**。
- 二进制：`/tmp/tiedirect-build/src/cli/tiecc`；
  `--version` 输出 `tiecc 0.0.1-dev (IR v1, ae0389c)`。
- 仓内新增 `.gitignore`（`build/`、`tests/*/build/`、`*.o`、`*.a`、
  `*.so`、`*.apk`、`tiecc`、CMake 生成物、`.tie/`、编辑器/OS 文件）。

## 问候端到端（W11，集成者重跑）

工程 `examples/greeting`（`greeting` / `com.example.greeting` /
label `问候`，minSdk 26 / targetSdk 35，abi arm64-v8a；`src/main.t`：
`包名 示例.问候`，`导入 结绳.安卓`，类 `主窗口: 活动`，字段
`问候框: 文本框`，事件 `主窗口:创建完毕()` 内调
`文本.输出("你好 TieDirect")`）。

- `tiecc build-apk --project examples/greeting`：退出码 0，
  总耗时约 1.44 秒；APK **21,585 字节**，
  SHA-256 `558b858c761c1ad98f47deeb8a30485b9d8d4955bb81aca02170e8e9dd07bb5d`
  （e2e 聚合跑出的同一 APK 字节数与 SHA-256 与此一致）。
  `816b0270…` 包因 D-INT-24/D-INT-25 真机打开闪退已作废；
  `bcc484ca…` 包因 D-INT-23 真机安装失败已作废；`51b9014b…` 包因
  D-INT-22 真机安装失败已作废；`531cc5c5…` 包因 D-INT-21 真机安装
  失败已作废；`be67edaf…` 包因 D-INT-18 真机安装失败已作废；
  初版 APK（79,535 字节，`bd620b54…`）因 D-INT-17 真机安装失败
  已作废，不再分发。APK 体积从 78,689 字节降到 21,585 字节：bfd
  链出的旧 .so 以 64KB 页对齐（0x10000）排段，段间约 57KB 全零
  填充；lld 以 4KB 对齐紧排，内容未少（`.so` 10,656 字节，仍含
  `ANativeActivity_onCreate`、字符串表与全部运行时符号）。
- `tiecc verify-apk <apk> --verbose`：**PASS**——zip 结构 ok
  （5 个条目，CRC 全过，无重名）；v1 签名 ok；v2 签名 ok
  （content digest 一致，SHA-256；RSA 验签跳过，见 D-CLI-7）；
  v3 签名 ok（摘要与 v2 一致且与内容重算一致）；`.so` 对齐 ok
  （`lib/arm64-v8a/libgreeting.so` 按 4096 对齐）；Manifest ok
  （package=com.example.greeting，minSdk=26，targetSdk=35，
  主 Activity 存在，lib_name=greeting）；dex 与 hasCode ok
  （hasCode=false，包内无 classes.dex）。
- APK 内容：5 个条目；`.so` `lib/arm64-v8a/libgreeting.so` 67,760 字节；
  `AndroidManifest.xml`；无 `.dex`。
- `aarch64-linux-gnu-readelf -Ws`：`.so` 导出 `ANativeActivity_onCreate`
  （GLOBAL FUNC）；除 libc 之外无未定义符号（集成前曾有未定义的
  `td_结绳.安卓.文本.输出.输出`，见 D-INT-16）。
- qemu-aarch64：对 APK 内 `.so` 的动态链接 harness（调
  `ANativeActivity_onCreate(0, 0, 0)`）：stdout 恰为 `你好 TieDirect`，
  退出码 0（provisional；主机无 ART、无系统字体渲染、无屏幕，
  不能代替 V1–V5）。后端套件的外部检查另含静态链接 harness
  （对其自有 greeting.o），同样输出 `你好 TieDirect`、退出码 0。
- 控制台 `build`（非 APK）：到达链接段后报 PKG-431（`undefined
  reference to 'main'`）——预期行为，问候模板是 Android 程序，
  无 `main` 可链可执行文件；能走到链接段即证明
  词法→解析→语义→HIR→IR→后端全通。

## 真机待验清单 V1–V5（用户在真机上执行，本阶段不发包）

按设计 §8.3，判定标准与 AsterUI 的 V1–V5 形态一致，只换验证对象为
问候程序 APK（真机 NX789J、SDK 36；V3 由用户拍截图确认）：

| 项 | 内容 | 判定 |
|---|---|---|
| V1 | 安装 | `adb install <apk>` 返回 `Success`；安装后包名与工程配置一致 |
| V2 | 启动 | 点击图标后 3 秒内出现主 Activity（无黑屏超过 3 秒、无 ANR 弹窗）；启动耗时（秒，`logcat` 时间戳差） |
| V3 | 显示 | 屏幕中央显示 `你好 TieDirect`（中英混合文本完整可见、无截断、无乱码）；真机截图（用户拍） |
| V4 | 退出 | 返回键退出，无崩溃弹窗；`logcat` 无 `FATAL EXCEPTION` |
| V5 | 复验 | 同一 APK 二次安装/启动，V1–V4 结果一致（无首次安装才通过的偶然性） |

**V1–V5 全过才算第 1 阶段通过**；任一失败即第 1 阶段未通过，
不以“主机全绿”代替。

### 真机实测结果（2026-12-02 01:26，用户 NX789J、包 `558b858c…`）

| 项 | 结果 |
|---|---|
| V1 安装 | **过**：安装成功，包名一致 |
| V2 启动 | **过**：点击图标正常打开，无闪退、无 ANR |
| V3 显示 | **退化（用户 2026-12-02 01:28 点头，设计 §8.1 / §11 第 33 条）**：打开后黑屏。根因是绘制 API（`画文本(串, x, y)`）第 1 阶段未实现——`文本.输出` 在真机上只写 logcat，文本框只是占位成员、不画布局，窗口内无任何绘制。按设计退化条款，问候程序退化为“控制台形态 + APK 空壳”：只验安装、启动、不崩溃、日志里出现 `你好 TieDirect`，不验屏幕文本。屏幕文字（画文本 API）往后放，归第 4 阶段标准库重写时做（与 `stdlib/活动.t`、`stdlib/文本框.t` 的注释一致）。logcat 验证：`adb logcat -s TieDirect` 应见 `你好 TieDirect`（用户待确认）。 |
| V4 退出 | **未过**：用户 2026-12-02 01:42 报返回键不会退出（见 D-INT-26）。此前“V4 过（用户确认）”是按选项点选误记的，用户当时并未实际按过返回键，特此纠正。修复已往后放（用户 2026-12-02 01:44 定“先放着”）。 |
| V5 复验 | 待定：随提交决定；同一 APK 重装结果与 V1–V4 必然一致 |

第 1 阶段通过判定更新为：**V1/V2 过 + V3 已退化 + V4 未过（已往后放）+ V5 待定**。

## 集成工作（头号阻塞与适配点）

集成期删除的临时头文件：`src/sema/ast.h`（463 行）、
`src/sema/binding_table.h`（89 行）。删后全仓 grep 确认无任何文件
再 include 二者（仅 driver.h / aarch64_backend.h 的历史注释与
D-INT-6 注释提及文件名）。

适配点（以真实 AST 为准；可给真实 AST 节点补字段，未改 A1 解析器
行为与黄金文件）：

- `src/common/diagnostics.h`：补 `error()` / `warning()` 与 `all()`；
  `src/common/source_table.h`：补 `make_range()`。
- `src/parser/ast.h`：补回写字段——`AstExpr` 基类
  （`resolved_type` / `resolved_symbol` / `resolved_callee` /
  `conversion_step` / `converter_symbol` / `is_property_call` /
  `is_builtin_call` / `builtin_name`）；`CodeRef`（`const_value` /
  `binding_id` / `mem_nesting` / `needs_parens`）；`VarDecl` /
  `ConstDecl`（`resolved_type` / `annotations` / `auto_created`）；
  `MethodDecl` / `PropertyReadDecl` / `PropertyWriteDecl`
  （`resolved_symbol` / `has_await`）；`DefineEventDecl`（`number` /
  `resolved_symbol`）；`EventBlockDecl`（`resolved_event_number` /
  `handler_qualified_name` / `resolved_symbol`）；`ClassDecl`
  （`qualified_name` / `is_binding` / `binding_binary_name` /
  `no_create` / `is_compiled_out` / `resolved_symbol`）；
  `CodeStmt` / `CodeExpr`（`has_marker`）。
- 新增 `src/sema/ast_util.h`：类型化访问器与注解工具
  （`expr_type` / `expr_symbol` / `decl_symbol` / `code_ref_*` /
  `is_this_expr` / `annotation_args_texts` / `binary_op_name` 等）。
- sema / hir / ir / 后端 / CLI 全面改指真实头文件
  （`common/source_table.h`、`common/diagnostics.h`、
  `parser/ast.h`、`binding/binding_table.h`、
  `manifest/manifest_decl.h`；`sema/manifest_collect.h` 的暂存
  `ManifestDecl` 换成规范 `manifest/manifest_decl.h`；
  `driver.h` 的 `LinkOptions` 副本已删，改 include
  `packaging/linker.h`；`TIECC_HAVE_PIPELINE` 守卫的临时头条件已删）。
- 问候语义缺口（集成期发现并修，设计 §2.3 #18、§3.8 #11 要求、
  A2 未实现）：**G-1** `@虚拟事件` 方法未登记进事件表——`enter_method`
  遇 `is_virtual_event` 即登记；**G-2** 事件查找不走基类链——
  `SymbolTable::event_number_in_chain` 走目标类 + 基类链。
- 驱动改写：单次构建共享一个 `Sema` + 一个 `HirBuilder` +
  一个 `IrBuilder` + 一个后端（多文件同一张符号表，见 D-INT-1）；
  文件 id 改 0 起（D-21）；每文件调 `set_file_path` 与
  `decide_language`；`diagnose` 也共享单 Sema 并前置 stdlib
  （D-INT-11）；`run_diagnose` 的 `--language` 透传
  （此前校验了但未转发）。

集成期改动的文件（除上列头文件外）：`src/sema/`（`sema.h` /
`sema.cpp` 全写、`symbol_table.h/.cpp`、`type_checker.h/.cpp`、
`generics.h/.cpp`、`code_b_resolve.h/.cpp`、`manifest_collect.h/.cpp`、
`language_mode.h`、`conversions.h`、`CMakeLists.txt`）、`src/hir/`
（`hir.h`、`desugar.h/.cpp`、`hir_builder.h/.cpp` 全写）、`src/ir/`
（`ir.h`、`ir_verify.h`、`ir_builder.h/.cpp`）、
`src/backend-aarch64/aarch64_backend.h`、`isel.h`、
`src/backend-dex/dex_backend.h`、`src/binding/`（`TypeRef` →
`JvmTypeRef`，见 D-INT-2）、`src/cli/`（`driver.h/.cpp` 全写、
`cmd_diagnose.cpp`、`cmd_new.cpp`、`cmd_verify_apk.cpp`）、
`tests/sema/`、`tests/hir/`、`tests/ir/`、`tests/backend-aarch64/`、
`tests/binding/`、`tests/cli/`（`run_tests.py`、
`make_fixtures.py`）、根 `.gitignore`（新增）。

## 偏差登记（汇总）

### 各路登记（原文在各自文件内，此处只汇总编号与状态）

- **A2 路** `src/sema/DEVIATIONS.md`：D-01–D-43。D-02（无 Arena）
  已被集成期的 Arena 构造取代；D-03（`first_error()` 返回指针）
  已被真实 `Diagnostics`（返回引用）取代；D-04（临时头文件）
  已关闭（本阶段集成删除）；D-40（`symbol_table_mut()`）已实现；
  其余 D-05–D-39、D-41–D-43 按登记执行（D-41 `文本.输出` 内置
  决议见 D-INT-16 的订正）。
- **后端路** `tests/backend-aarch64/DEVIATIONS.md`：
  D-BE-1（无合成位置标记）、D-BE-3（`td_alloc` 失败返 NULL）、
  D-BE-5（临时头冲突，已关闭）、D-BE-6–D-BE-11（已修：adrp、
  SP 移动、`.debug_line`、`.eh_frame`、空基类、帧大小口径）、
  D-BE-12（**未闭合**：JNI 缓存槽 `.bss` 尚未发射）、D-BE-13
  （`.debug_info` / `.eh_frame` 最小形态，按设计）。
- **C 路** `tests/C-ROUTE-DEVIATIONS.md`：D-C1–D-C24
  （绑定私有成员保留、`.d.t` 默认形态、中文成员名全局唯一、
  CRC-32、链接子进程、TIEKEY1、stored DEFLATE、AXML、签名
  时间戳固定 1980-01-01 等；D-C19–D-C24 为测试发现的 bug，已修）。
- **D 路**（本报告前身草稿段）：D-VER-1（版本号 0.0.1-dev）、
  D-ROOT-1（根 CMake `EXISTS` 守卫，分批落地期）、D-CLI-1
  （verify-apk 退出码按设计 §7.8）、D-CLI-2（临时诊断码 CLI-090；
  **已关闭**：管线已通，`build`/`build-apk`/`diagnose` 不再报
  CLI-090）、D-CLI-3（verify-apk 7 项实现仍在 CLI，待 7 项 vs
  5 项映射定后迁入 `packaging/apk_verify.*`）、D-CLI-4（CLI 硬编码
  4 个已 seeded 能力名，待 capabilities.def 定为唯一表）、
  D-CLI-5（已解决）、D-CLI-6（已解决，TIEKEY1）、D-CLI-7
  （RSA 验签数学未接入 CLI，v1 只做 DER 结构检查，v2/v3 只做
  content digest 重算对照）、D-CLI-8（`to_json()` bare 数组，
  `diagnose --json` 自行拼对象形态）、D-CLI-9（`Sema` 3 参；
  **已取代**：集成期改为 4 参
  `(files, Arena&, bindings, diags)`，与设计 §1.2.4 草案一致）、
  D-CLI-10（CLI-001 提示）、D-CLI-11（管线守卫与 `const_cast`
  传表；**已关闭**：守卫已删，改用 `symbol_table_mut()`）、
  D-CLI-12（**待定**：debug + `--no-sign` 目前仍签名）、D-AGG-1
  （聚合传参加已修）、DEP-1（`@外部依赖库` 仍传空表）、D-OPEN-1
  （包名派生规则文本与 §7.2 示例矛盾，现行按规则文本）。
- **全局**：实现语言 C++17（设计 §0 写 C++20，上级任务定 C++17，
  以 C++17 为准；D-01 / D-C16）；链接用子进程调系统链接器
  （非自研链接器）；签名简化（TIEKEY1 自研格式、v1 `.RSA` 只做
  DER 结构检查、RSA 验签数学未接入 CLI）。

### 集成期新增偏差 D-INT-1–D-INT-16

- **D-INT-1**（共享 Sema 多文件模型）：单次构建共享一个 `Sema` +
  一张 `SymbolTable` + 一个 `HirBuilder`，产出一个 `HirModule` /
  一个 IR 模块；与设计 §1.2.4 的 4 参草案一致。跨 TU 注册表
  序列化仍是第 4 阶段的事；第 1 阶段只做构建内内存共享。
- **D-INT-2**（`JvmTypeRef` 更名）：binding 侧 `TypeRef` 与
  `parser/ast.h` 的 `TypeRef` 重名，binding 六文件改名
  `JvmTypeRef`（`descriptor.h/.cpp`、`class_file.h/.cpp`、
  `binding_table.h`、`dt_validator.cpp`）。
- **D-INT-3**（导入者语言继承未接线）：`decide_language` 按
  CLI `--language` > 文件声明 > 项目逐文件 `cfg.files` > 项目默认
  > zh；导入文件的语言继承未接线（第 1 阶段文件均为 zh，不影响）。
- **D-INT-4**（基类决议走 checker）：`enter_file` 的基类原先手写
  `lookup_class`，撞上 `ensure_builtins()` 注册的未限定桩类
  “活动”，`主窗口` 的 `base_class` 错指空事件表的桩类，问候报
  TD-F-301；现走 `TypeChecker::resolve_type_ref`（同文件 →
  同包 → 导入 → 唯一裸名，设计 §2.7）。
- **D-INT-5**（数组包装委托）：`整数[]` 解析为
  `{name="", array_element=…}` 的包装节点，`resolve_type_ref`
  遇空名曾直接返空；现委托给 `Generics::resolve_type_ref`
  的数组分支。
- **D-INT-6**（后端补 `Diagnostics` 包含）：后端头文件原先经临时
  `sema/ast.h` 间接拿到 Diagnostics；现直接 include
  `common/diagnostics.h`。
- **D-INT-7**（`driver.h` 命名空间嵌套）：命名空间在
  `#include "../packaging/linker.h"` 之前打开，造成
  `tiedirect::tiedirect` 嵌套，`LinkOptions` 与 `kTieccVersion`
  查找失败；现命名空间改在 include 之后打开。
- **D-INT-8**（`ObjectFile` / `DexFile` 归一）：后端与 dex 后端
  各有一份与 `packaging/artifact.h` 相同的结构体副本；已删副本，
  改 include `artifact.h`。
- **D-INT-9**（死代码）：`driver.cpp` 的 `readFileBytes` 已删；
  `cli090()` 标 `[[maybe_unused]]`（只在管线关闭分支调用）。
- **D-INT-10**（RegisterEvent 类目标 → this）：事件块目标是类名
  时，RegisterEvent 的目标由类名 Ident 改为 `this` Local
  （类名作值无槽位，曾报 TD-I-102）。
- **D-INT-11**（diagnose 前置 stdlib）：`diagnose` 亦共享单 Sema，
  并像 `build` 一样前置 stdlib `*.t`；否则主文件单独编译时基类
  `活动` 落到桩类，事件误报 TD-F-301。
- **D-INT-12**（旧格式调试密钥再生）：`ensureDebugKeystore` 遇既有
  非 TIEKEY1 文件（D 路落盘前的 keytool JKS 占位）不再直接复用
  （否则签名时 PKG-423 拒收），而是移至 `debug.keystore.old`
  后重新生成 TIEKEY1；调试密钥由 tiecc 管理、可再生。
- **D-INT-13**（APK Signing Block 的 size 语义）：size 字段 = 除首个
  size 字段外的块长度（pairs + 尾 size + magic），块总长 =
  size + 8；CLI verifier 与夹具 `build_signing_block` 此前同把
  size 当总长（少算 8 字节），互相印证才未暴露，真实签名器按
  规范写反被误报“缺 APK Signing Block”；两处同修。
- **D-INT-14**（v2/v3 块内口径）：v2 signer 长度前缀是 u32
  （与签名器 `Lp` / 自验 `LpReader` 一致；CLI verifier 与夹具
  此前用 u64）；v3 块 id 是规范值 `0xf05368c0`，签名器与自验此前
  写 `0xf05368ac`（笔误），已改。
- **D-INT-15**（content digest 口径）：摘要 = 对除签名块外的全部
  文件内容（[块前][中央目录][EOCD 原样]）按 1 MiB 分块，
  终值 `SHA-256(0x5A || 块数 || 各块摘要直接拼接)`；EOCD 参与哈希
  时就是文件中的原样（其 cd_offset 是签名块插入后的最终值，
  不回调——签名器两段式即为此故）；CLI verifier 与夹具此前只算
  块前一段且终值里给每块摘要加长度前缀，互相印证才未暴露；
  夹具 `sign_apk` 已改为两段式（零摘要量块大小 → EOCD 调最终
  偏移算摘要 → 真摘要重签）。
- **D-INT-16**（`文本.输出` 静态形态决议）：静态形态决议到 stdlib
  声明的占位方法（`结绳.安卓.文本.输出`，非桩符号）后，builtin
  判定两条都不命中，调用落到占位方法上——占位方法不进 IR，
  `.so` 引用未定义的 `td_结绳.安卓.文本.输出.输出`，真机/ qemu
  下首次调用即崩；现以“接收者类是文本”为判据（桩符号与 stdlib
  声明两路均覆盖），静态形态亦决议为 CallBuiltin `td_print`；
  sema 新增回归用例 `text_output_static_stdlib`（27/27）。

- **D-INT-17**（v2/v3 签名块三处与规范不符，真机安装失败）：
  用户 2026-12-01 23:44 `adb install` 初版问候 APK 报
  `INSTALL_PARSE_FAILED_NO_CERTIFICATES`（v3 signer #0 解析失败）。
  根因三处，全是签名器与自验器“两边同错、互相印证”（同 D-INT-13/14/15
  模式）：(a) v2/v3 块值缺外层长度前缀——规范与 AOSP
  `ApkSignatureSchemeV3Verifier`（`signers = getLengthPrefixedSlice(block)`）
  要求块值是 `Lp(signers 序列)`，签名器只写了 `Lp(signer)`；
  (b) signer 的 public key 字段写了整张证书 DER，规范要求
  SubjectPublicKeyInfo；(c) signed_data 的 additional attributes 写了
  4 字节零字，规范要求空序列（一个 u32 零）。已修：签名器
  （`BuildV2Signer`/`BuildV3Signer`/`sign_apk` + 新增 `build_spki_der`）、
  自验 `apk_verify.cpp`（读外层 Lp、公钥对 SPKI、attrs 须恰好耗尽）、
  CLI `cmd_verify_apk.cpp`（`extractV2Digest`/`extractV3Digest` 先读外层
  Lp）、夹具 `make_fixtures.py`（同三处）；packaging 新增第 15 组用例
  （外层 Lp + 单 signer + SPKI 公钥断言，旧写法两处即败）；全量
  488/488；新 APK 经 AOSP 忠实解析器 + openssl 独立验证（v2/v3
  签名均验过、内容摘要与重算一致、SPKI 可解析且与证书公钥一致）。

- **D-INT-18**（签名算法 ID 写反，真机安装失败）：用户 2026-12-02
  00:04 装 `be67edaf…` 包报 `SHA256withRSA/PSS signature did not
  verify`。apksig `SignatureAlgorithm.java` 权威映射：0x0101 =
  RSA_PSS_WITH_SHA256、0x0103 = RSA_PKCS1_V1_5_WITH_SHA256；我们写了
  0x0101 却发 PKCS#1 字节，Android 按 PSS 验签失败。已修：签名器
  （`kSigAlgRsaPkcs1Sha256 = 0x0103`，4 处）、自验与 CLI 各 2 处、
  夹具常量；test 15 补 4 条算法断言（packaging 74→78）。另：自写
  Java JCA 验证器曾因 `bytes(sd)` 在解析后捕获导致假阴性，已修正
  （先捕获 sdBytes 再解析），修正后 JCA SHA256withRSA verify=true。
  纠正：用户 2026-12-01 23:37 的 `Parse packageName failed` 不是用户
  手动签名的问题，是我们签名器的问题（当时误判，已纠正）。

- **D-INT-19**（内容摘要两处与 AOSP 不符）：AOSP
  `ApkSigningBlockUtils.computeContentDigestsPer1MbChunk` 规则：摘要
  输入三段 [块前][中央目录][EOCD]，且 EOCD 的 cd_offset 字段须置为
  签名块偏移（不是最终 CD 偏移）；分块按段切（每段各自按 1 MiB 切块，
  不跨段拼流）。实证：按段切块变体精确复现 apksigner 实际摘要
  `7f2e81e9…`。我们旧实现：EOCD 用最终偏移 + 跨段拼流切块（小 APK
  只得 1 块，Android 得 3 块）。已修：`sign_apk`（摘要 EOCD 用
  cd_offset=块偏移；输出 EOCD 补丁仍写 cd_offset+block_size）、
  `apk_content_digest_sha256`（哈希 EOCD 副本，cd_offset 改 entries_end）、
  `ChunkedContentDigest`（按段分块，空段不产生块）；夹具与 CLI
  第三份摘要实现同步改为转调统一函数。

- **D-INT-20**（AXML 两个字段与 aapt 实测不符，apksigner 拒解析
  Manifest）：不带 `--min-sdk-version` 的 apksigner 先报
  `MinSdkVersionException: malformed binary resource`，内层
  `Attributes end offset out of bounds: 96, max: 80`。初判
  headerSize 应为 36 是错的：按 36 改后报 `Attributes start offset
  out of bounds: 65535, max: 40`——apksig `Chunk.get()` 以
  chunk_start + headerSize 切 contents，又把 attributeStart 当作
  contents 内偏移。实测取证（Gallery v2.7.4 与结绳宿主 APK 的真
  aapt Manifest）：START_ELEM headerSize=16、attributeStart=20，
  且 attributeStart 以 16 字节节点头末尾为基准。已修：AXML 写器
  （headerSize 16、attributeStart 20）、自家读者与 CLI 解析器
  （属性偏移改为 16 + attr_start）、CLI 夹具 Python 写器（同改
  36→20）；全量 492/492；新 APK 经 apksigner（`--min-sdk-version
  26`）Verifies（v2/v3 ✓）与 `tiecc verify-apk` PASS 双验通过。
  附注：不带 `--min-sdk-version` 时 apksigner 仍报 DOES NOT VERIFY，
  原因是 v1 JAR 签名 SHA-256+RSA 在 API 9–17 不支持——我方 minSdk
  为 26，设备按 manifest 的 minSdk 验签，此项不影响真机安装。

- **D-INT-21**（AXML 资源图为空，安装报 activity 未指定 android:name）：
  用户装 `531cc5c5…` 报 `INSTALL_PARSE_FAILED_MANIFEST_MALFORMED:
  <activity> does not specify android:name`，并贴出清单工具的转储：
  元素都在，属性值全空。根因：AXML 写器把资源图（0x0180）写成空
  （size 8、0 条目）。Android 的 PackageParser 按框架资源 ID 认
  属性（`ResXMLTree::getResourceID` 按字符串池索引查资源图），图
  为空时每个属性都解析为 0，于是 `android:name` 认不出来；清单
  工具同样按资源图解析，故打出空壳。取证：(1) 自写解码器逐字节
  解出旧包 Manifest，activity 确有 `android:name =
  android.app.NativeActivity`（命名空间也对），排除生成器漏写；
  (2) 实测真 aapt 包（结绳宿主 APK 资源图 41 条、Gallery 13 条，
  均按池索引排布，`rmap[0]=0` 证实索引式而非紧缩式）；(3) aapt2
  2.19 `dump xmltree` 对旧包打出无编号属性（`android:name=…`
  无 `(0x01010003)`），对真包则带编号——与“图为空”一致。已修：
  写器按池索引用一表填资源图（45 个已核实 ID：AOSP public.xml +
  两真包实测；`name 0x01010003`、`hasCode 0x0101000c`、
  `configChanges 0x0101001f`、`versionCode 0x0101021b` 等，未核实
  的名一律填 0）；CLI `verify-apk` 解析 0x0180 块，主 activity
  的 `name` 解析不到 0x01010003 即 FAIL（旧包用新检查即 FAIL，
  阴性对照已过）；CLI 夹具 Python 写器同步发资源图；manifest
  套件补 4 条资源图断言（37/37）。新 APK 经 aapt2 `dump xmltree`
  全部属性带正确编号、apksigner（`--min-sdk-version 26`）Verifies
  （v2/v3 ✓）、`tiecc verify-apk` PASS 三重验证，全量 496/496。

- **D-INT-22**（activity 枚举属性写成字符串，安装报
  `For input string: "orientation|keyboardHidden|..."`）：用户装
  `51b9014b…` 报 `INSTALL_PARSE_FAILED_UNEXPECTED_EXCEPTION:
  Failed to read manifest ... For input string:
  "orientation|keyboardHidden|screenSize|smallestScreenSize|
  screenLayout|uiMode"`。根因：`configChanges` 是枚举位掩码属性，
  PackageParser 用 `TypedArray.getInt` 读，字符串值会抛
  `NumberFormatException`——这是 Java 的典型报错文本，直接指认了
  故障点。`launchMode` 与 `screenOrientation` 同样是 getInt 读取
  的枚举，写成字符串会在 configChanges 修好后依次爆出，故三处
  同修。取证：结绳宿主 APK 的 aapt 产物（`configChanges =
  0x000006a0`、`launchMode = 2`，均为整数）。已修：生成器把三者改
  为整数——`configChanges` 按 `ActivityInfo` 位表把
  `orientation|keyboardHidden|screenSize|smallestScreenSize|
  screenLayout|uiMode` 算成位掩码 0x0FA0（4000），未知标志报
  MFT-312；`launchMode` singleTop = 1；`screenOrientation`
  unspecified = -1；CLI 夹具同步改整数。注意：aapt 写 configChanges
  用 TYPE_INT_HEX（0x11），我方用 TYPE_INT_DEC（0x10），两者在
  getInt 看来等价，aapt2 转储分别显示 `0x000006a0` 与 `4000`，
  只是显示形态不同。manifest 套件补 3 条断言（40/40），黄金
  `manifest-basic.txt` 同步刷新。新 APK 经 aapt2 `dump xmltree`
  （三属性现为 `4000` / `1` / `-1`）、apksigner（`--min-sdk-version
  26`）Verifies（v2/v3 ✓）、`tiecc verify-apk` PASS 三重验证，
  全量 499/499。

- **D-INT-23**（主 Activity 缺 `android:exported`，targetSdk 31+
  拒装）：用户装 `bcc484ca…` 报 `INSTALL_PARSE_FAILED_MANIFEST_
  MALFORMED: ... Targeting S+ (version 31 and above) requires that
  an explicit value for android:exported be defined when intent
  filters are present`。根因：Android 12 起，带 intent-filter 的
  activity / service / receiver 必须显式声明 `android:exported`；
  我方 targetSdk 35，规则强制生效，而生成器从未写过该属性。已修：
  生成器给主 Activity 加 `android:exported=true`（布尔，启动入口
  必须为 true）；CLI `verify-apk` 在解析时把 exported 随 activity
  帧记录，主 Activity（MAIN+LAUNCHER）未显式声明为 true 即 FAIL
  （旧包用新检查即 FAIL，阴性对照已过）；CLI 夹具同步加 exported；
  manifest 套件补 1 条断言（41/41），黄金同步刷新。新 APK 经 aapt2
  `dump xmltree`（`exported(0x01010010)=true`）、apksigner
  （`--min-sdk-version 26`）Verifies（v2/v3 ✓）、`tiecc verify-apk`
  PASS 三重验证，全量 500/500。

- **D-INT-24**（APK `.so` 用宿主 glibc 工具链链接，安装成功、打开
  闪退）：用户装 `816b0270…` 包，V1 安装成功，打开即崩溃。根因：
  链接器用宿主交叉 gcc（`aarch64-linux-gnu-gcc`）链 `.so`，
  `readelf -d` 显示 DT_NEEDED=`libc.so.6`、未定义符号全带
  `@GLIBC_2.17`；Android 只有 bionic `libc.so`，dlopen 必失败。
  此前 qemu 能跑是因为后端套件的 harness 是静态链接二进制，与
  APK 里的 `.so` 不是同一条路；APK 的 `.so` 从未在任何测试里真正
  执行过。按用户指点查 Aster 的做法（研究员报告）：Aster 的 `.so`
  根本不经 NDK——自研 ELF 发射器直接写 bionic 形态（无版本化符号，
  DT_NEEDED 由 `ndkLibraryFor` 前缀映射表自动补）；NDK 在 Aster
  历史上只出现过一次，是把 aster 编译器本身编成 bionic 版（glibc
  静态 PIE 启动调 rseq 遭 seccomp SIGSYS 杀死，rc=159）。TieDirect
  第 1 阶段的短期照抄方案是换链接驱动、不换架构：APK `.so` 改调
  NDK clang（`aarch64-linux-android<minSdk>-clang`，问候工程
  minSdk 26），NDK 发现顺序 `ANDROID_NDK_HOME` → `TIECC_NDK` →
  本机默认 `~/workspace/aster-tiecode-plugin/tools/ndk`（r27c），
  找不到即报 PKG-433 硬失败、绝不静默回落宿主 gcc（静默回落正是
  埋下本问题的根因）；strip 同步改 `llvm-strip`（NDK 无
  `aarch64-linux-android26-strip`）；控制台可执行文件仍走宿主
  gcc，供主机/qmu 侧运行。NDK clang 实测：DT_NEEDED 只有
  `liblog.so`/`libdl.so`/`libc.so`，符号为 bionic 的 `@LIBC` 版本
  （非 `@GLIBC_*`），rseq 指令 0 处，`__android_log_print` 由
  `-llog` 正常链入（D-C10 预期的行为）。另新增 `verify-apk` 检查
  项“.so 动态依赖”：解析 `.so` 的 `.dynamic`/`.gnu.version_r`，
  DT_NEEDED 含 `libc.so.6` 或版本引用以 `GLIBC_` 开头即 FAIL
  （抄 Aster `validate_apk.py [3b]` 的思路；无动态段的夹具最小
  ELF 头跳过不判）；旧包用新检查即 FAIL（阴性对照已过）。packaging
  套件补 4 条断言（82/82）：NDK `.so` 的 DT_NEEDED/VERNEED 为
  bionic、宿主 gcc `.so` 被同一批检测器检出（夹具运行时补一次
  `strlen` 调用，否则 `.so` 无 libc 引用、无从检出）。自研 ELF
  发射器（Aster 路线，彻底摆脱 NDK）列为第 3/4 阶段方向，本轮不做。

- **D-INT-25**（字符串表 `.rodata.tdstrtab` 含 ABS64 指针重定位，
  链出 `.so` 带 TEXTREL，Android 拒载）：换 NDK clang 后首次链接
  即被 lld 拒收：`relocation R_AARCH64_ABS64 cannot be used
  against local symbol`（`__td_string_table`）。核查旧包：
  `readelf -d` 显示旧 glibc `.so` 确实带 `TEXTREL` 标志——即便
  libc.so.6 存在，Android 链接器也会因 TEXTREL 拒载该 `.so`，
  这是闪退的第二根因。根因：后端把字符串表（`{data ptr, len}`
  表项，data 指针经 ABS64 重定位指向 `.rodata.str`）发在只读节
  `.rodata.tdstrtab`，ABS64 重定位落到只读节即成 TEXTREL。已修：
  字符串表改发 `.data.rel.ro.tdstrtab`（`SHF_ALLOC|SHF_WRITE`），
  与虚表（`.data.rel.ro.<class>.vtable`）同一形态；运行时读取
  逻辑不动（指针仍由动态链接器在加载时解析）；后端测试补 SHF_WRITE
  /SHF_ALLOC 断言（207/207），黄金 sections/relocs 已刷新。
  新 `.so` 的 `.data.rel.ro` 落在 PT_GNU_RELRO 内，无 TEXTREL。

- **D-INT-26**（返回键不会退出，V4 未过）：用户 2026-12-02 01:42 报
  `558b858c…` 包按返回键无反应。根因：运行时根本没有事件循环——
  后端生成的 `ANativeActivity_onCreate` 只建主窗口实例、调 `创建完毕`
  处理函数就返回了；没人读按键事件队列，也没人调退出，返回键事件
  一直晾在队列里。与黑屏（V3）同一类缺口：设计 §8.1 说第 1 阶段验证
  “程序能启动、能画出文本、能退出”，“能退出”同样未实现。Aster 的
  现成做法已查到（`AsterUI/src/aui_impl.ast`，只学设计）：`onInputQueueCreated`
  里 `ALooper_forThread()` 为空时先 `ALooper_prepare(1)`，再
  `AInputQueue_attachLooper(queue, looper, 1, aui_on_input, …)`；回调里
  `AInputQueue_getEvent` 循环取事件，`AInputQueue_preDispatchEvent`
  后按 `AInputEvent_getType` 分发（KEY=1，MOTION=2），按键走
  `AKeyEvent_getKeyCode`（`AKEYCODE_BACK=4`），根页面按返回键调
  `aui_finish()`——先置 `g_aui_finished` 防重复，再
  `ANativeActivity_finish(g_aui_activity)`；每条事件以
  `AInputQueue_finishEvent(queue, ev, handled)` 收尾。注意 Aster
  自己的最小示例（`VERSION_HISTORY.md:3216`）也明确写“黑屏是预期的，
  没有 UI 工具包”。修复方案：运行时加最小输入泵（上述 Aster 形态，
  约百行 C + 入口接线），留待事件模型轮次做。**用户 2026-12-02 01:44
  定“先放着”，本轮不修**；V4 记未过。
与 `run_diagnose` 原先从 1 起）；`本对象` 按实例接收者处理
（解析器把它做成 `IdentifierExpr("本对象")`，静态访问检查与
HIR 降法须排除类名误判）；`属于`（Belongs）的 IR 目标类型取
AST 目标 TypeRef 决议的类型（非布尔结果类型）；事件处理函数
参数名映射修正（`param_names[i+1]`，首项是本对象）；方法体内
事件块 sema 检查、HIR 静默丢弃（见遗留项）。

## 遗留未闭合项

1. **V1–V5**：V1/V2 已过（2026-12-02 01:26，包 `558b858c…`）；
   V3 已退化（用户点头，屏幕文字归第 4 阶段）；V4 未过（返回键不退出，
   见 D-INT-26，修复已往后放）；V5 待定（随提交决定）。
2. **D-BE-12**：JNI 缓存槽 `.bss` 尚未发射（后端路登记，第 2 阶段）。
3. **D-CLI-12**：debug + `--no-sign` 目前仍签名（Packaging 无跳过
   签名的入口）；须定 `--no-sign` 的语义或删该旗标。
4. **D-CLI-3 / D-CLI-7**：verify-apk 的 7 项实现仍在 CLI，未迁入
   `packaging/apk_verify.*`（待 7 项 vs 5 项映射定）；RSA 验签数学
   未接入 CLI（v1 只做 DER 结构检查，v2/v3 只做摘要对照）。
5. **D-CLI-4**：CLI 硬编码 4 个已 seeded 能力名，待
   `capabilities.def` 定为唯一表后改读该表。
6. **DEP-1**：`@外部依赖库` 仍传空表（问候程序无依赖）。
7. **方法体内事件块**：sema 已检查，HIR 无处安放处理函数，现静默
   丢弃（类成员事件块是受支持形态）；第 2 阶段须定形态或报错。
8. **D-INT-3**：导入文件的语言继承未接线（第 1 阶段全 zh，不影响）。
9. **W2/W3 黄金数**：lexer 7 例（§8.2 目标 8）、parser 8 例
   （§8.2 目标 12），现有黄金文件数未及目标。
10. **D-OPEN-1**：包名派生规则文本与 §7.2 示例矛盾，现行按规则文本。
11. **签名只由自研校验器验证**：未经 `apksigner` / dexdump / ART
    （C 路登记；主机无 ART，本阶段不做）。
12. **第 0 阶段探针的未证实项**（沿用）：主机无 dexdump / d8 /
    dex2oat / ART / adb，“可加载”未证实；dex 039 与 minSdk 26
    的匹配待澄清（真机 SDK 36 不受影响）。
