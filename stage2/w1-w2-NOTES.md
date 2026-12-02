# W1+W2 进度笔记（DEX 组实现员）

- 分支：`stage2-dex-permissions`（基底 5e34da4，W0 已过）
- 范围：W1 发射器 + 引用计数器 + dex 038；W2 载体模板 + 独立校验 + debug_info
- 状态：**已完成，全量全绿（见末尾）**。未提交、未推送（按任务要求）。
- 构建目录：`/tmp/tiedirect-s2-dex`（tiecc 在 `/tmp/tiedirect-s2-dex/src/cli/tiecc`）

## 改动文件清单

### 新增（src/backend-dex/）
| 文件 | 内容 |
|---|---|
| `carrier_templates.h` / `.cpp` | 载体模板 + `DexRefTables`（引用表排序与查找，见下）+ `build_carriers` 两路重载 + `jni_export_name` + `carrier_line_map` |
| `dex_emit.h` / `.cpp` | 文件布局发射 + 写盘前自验（TD-D-114）+ 引用计数器（TD-D-102/103） |
| `dex_verify.h` / `.cpp` | 独立校验（TD-D-115），与发射器零共用代码 |
| `dex_debug.h` / `.cpp` | `debug_info_item` 状态机编码 + 行号映射文件写出 |
| `dex_backend.cpp` | 驱动（替换桩）：build_carriers → emit → 独立校验 → DexFile |

### 修改
| 文件 | 内容 |
|---|---|
| `src/backend-dex/dex_backend.h` | 只改注释（S1 桩 → S2 真实现）；接口形状未动 |
| `src/backend-dex/CMakeLists.txt` | 桩 `dex_stub.cpp` 换成 5 个新源文件 |
| `src/backend-dex/dex_stub.cpp` | 删除（TD-N-401 桩已退役） |
| `tests/backend-aarch64/run_tests.py` | 链接行：`dex_stub.cpp` → 5 个新源文件（否则 native 套件编不过） |
| `tests/backend-aarch64/test_backend.cpp` | `test_dex_stub` → `test_dex_backend`：问候模块现返回空 DexFile 且**无错误**（新契约；旧断言 TD-N-401 已失效） |

### 新增（tests/dex/）
| 文件 | 检查数 |
|---|---|
| `run_tests.py` | 汇总 3 个二进制，只打一行 TOTAL（供 run_all.py 聚合） |
| `test_carrier_templates.cpp` | 99 |
| `test_dex_emit.cpp` | 99 |
| `test_dex_verify.cpp` | 20 |
| `dex_test_reader.h` | 测试用迷你 DEX 读取器（仅测试用） |

### 未动（按任务要求）
- 未提交、未推送；未改 `stage2/STAGE2-REPORT.md`；未改 `src/cli/*`；
  未改 `~/workspace/projects/Aster`、AsterUI-cn-s1s2、系统能力第 0/1 段、结绳插件。

## 关键设计点（与设计稿的对照）

### D-INT-30：三份独立的 opcode 表
发射器自验（`dex_emit.cpp`）、校验器（`dex_verify.cpp`）、载体模板建码
（`carrier_templates.cpp`）各持一份对照 Dalvik 规范独立拼写的 opcode 表，
互不 include。返回形态三份一致：`0x0e return-void` / `0x0f return` /
`0x10 return-wide` / `0x11 return-object`。第 0 段探针文档 MIN-DEX.md §1
曾把 return-object 误写作 0x0e，W0 真机 VerifyError 已证实那是错的，
此处三份表均以规范为准，并在三处注释里写明了这一教训。

### 引用索引问题与 DexRefTables
模板方法体是 `vector<uint16_t>` 码元，invoke/iget 的操作数须是最终的方法/
字段表索引，而索引只有排表后才知道。解法：`DexRefTables`
（`carrier_templates.h`）：模板建码时查索引、发射器用同一份表布局文件，
校验器从文件字节独立重算、独立验证排序与引用。共享的是“排表”，不是
opcode 表；排表排错了会在校验层被抓住（自验项 25/45 与校验项 24/27/
34/39/42/50 均覆盖排序）。隐含引用由方法名推导（`<init>` → super.`<init>`；
`onRequestPermissionsResult` → super 同名；`onActivityResult` →
`android/app/Activity` 同名（设计 §2.2.2 明文）；`onReceive` →
`Intent.getAction`），规则只在一处（`build_ref_tables`）。

### 载体模板（设计 §2.2，寄存器布局见源码注释）
- `TieDirectActivity : android/app/NativeActivity`：字段 `mNativeHandle: J`
  （private）；`<init>` 调 super `<init>`；`onRequestPermissionsResult`
  `(I[Ljava/lang/String;[I)V` 与 `onActivityResult` `(IILandroid/content/Intent;)V`
  均为 invoke-super → iget-wide → invoke-static → return-void；
  native 方法 `nativeOnPermissionResult` / `nativeOnActivityResult` 为
  `ACC_PUBLIC|ACC_STATIC|ACC_NATIVE`（0x109），`code_off` 为 0。
- `TieDirectReceiver : android/content/BroadcastReceiver`：同名字段；
  `onReceive` 为 iget-wide → invoke-virtual `getAction` →
  move-result-object → invoke-static `nativeOnBroadcast` → return-void，
  **不调 super**（`onReceive` 是抽象方法）。
- 触发判定（§2.1.2）：IR 事件 `#申请权限完毕` / `#获得返回数据` 或
  binding_ref 含 `request_permission` / `check_permission` /
  `should_show_rationale` → Activity；`#获得广播` 或 `register_receiver`
  → Receiver；都不用 → 空 CarrierSet、无 DEX、无错误（问候程序）。
- 包名来源：`DexBackend` 构造签名已冻结（无 ManifestDecl 参数），驱动取
  `IrModule.module_name`（= 首文件包名）；另提供 `build_carriers(ir,
  ManifestDecl, …)` 重载供驱动接线时取 `ManifestDecl.package_name`
  （见“W3 需要的东西”）。
- debug_line：取事件处理函数的源码行（IR 里 `IrEventInfo.handler_name`
  对应函数的 `range.begin.line`）；`<init>` 与找不到处理函数的事件方法
  取 1 并记 source "template"。注意：设计 §2.7 写的是取 `@虚拟事件` 在
  `活动.t` 里的声明行；IR 的 `IrEventInfo` 无位置信息，能拿到的最接近
  位置是处理函数行，两者在同一事件块附近，行号映射文件如实标注来源。

### 发射器（设计 §2.4）
- dex 038（`dex\n038\0`）；section 顺序与第 0 段探针一致；`class_defs` 按
  `class_idx` 排序（实测抓到过一次未排序的回归，见“修过的 bug”）；
  `field_ids` 与 `type_list` 第 2 段**有**（`mNativeHandle` 与方法参数表）；
  `call_site_ids` / `method_handles` / 注解 / `static_values` / `link_data`
  缺省；`code_item` 4 字节对齐；`tries_size` 为 0。
- checksum = Adler-32（除 magic 与本字段外其余内容）；signature = SHA-1
  （除 magic/checksum/本字段外其余内容），复用 `src/common/crypto.h` 已有
  实现（SHA-1 与 Adler-32 均已存在，无需补写）。
- 引用计数器：方法/字段引用数即 `method_ids` / `field_ids` 条数，超
  65,536 报 TD-D-102/103（不分包）；`DexEmitStats` 供 `--verbose` 与
  `verify-apk`（`dex: methods=<n>/65536 fields=<n>/65536` 的计数来源）。
- 布局用不动点迭代求解（class_data 含 code_off 的 uleb128，code 偏移又
  依赖 class_data 长度；第 0 段探针同法，10 轮不收敛报 TD-D-114）。
- 自验（TD-D-114，45 项编号）：表排序/去重、内容与模型一致、checksum 与
  signature、return opcode 与 proto 返回类型一致、move-result 紧跟 invoke、
  引用索引在范围内、map_list 排序/不重叠/覆盖。

### 独立校验（设计 §2.5）
- 自带 LEB128 / MUTF-8 解码（含代理对重组、C0 80 的 U+0000 特许）、header
  解析、反汇编、debug_info 状态机解码；核对项编号 1–97（TD-D-115 附编号）。
- 除结构项外另核：proto shorty 与类型一致、class_data 四组列表严格升序、
  native 方法 `code_off` 为 0 且非 native 方法须有 code、invoke-super
  目标与调用方同名同 proto、invoke-static 转发须在同一类、debug_info 可
  完整解码至 `DBG_END_SEQUENCE`、map_list 含自身条目与 HEADER 条目。

### debug_info（设计 §2.7）
- 默认生成；单映射点编码为 `line_start, params=0, SET_PROLOGUE_END,
  特殊操作码, SET_EPILOGUE_BEGIN, END_SEQUENCE`（行差/地址差超范围时先发
  `ADVANCE_PC` / `ADVANCE_LINE`）；行号/地址倒退报 TD-D-112。
- `debug_line == 0` 的方法（合成方法）不发 debug_info，`debug_info_off` 为 0。
- 行号映射文件格式：`<DEX 类名>.<方法> <DEX 行> -> <文件>:<行>` 或 `-> template`。

## 产出验证（DexFile）
- 双载体 DEX（包 `com.example.demo`，事件 `#申请权限完毕` + `#获得广播`）：
  **1,492 字节，SHA-256 `14375daac9e61f21763be2eebe150a300aaa8169075879f39f931b3e5aa6be54`**，
  方法引用 13、字段引用 2；单 Activity DEX：1,032 字节。
- 方法引用 13 的构成：Activity 5（`<init>`、2 覆写、2 native）+ 超类 3
  （`NativeActivity.<init>`、`NativeActivity.onRequestPermissionsResult`、
  `Activity.onActivityResult`）+ Receiver 3（`<init>`、`onReceive`、
  `nativeOnBroadcast`）+ 超类 2（`BroadcastReceiver.<init>`、`Intent.getAction`）。
- 字段引用 2：两个类的 `mNativeHandle` 各一。
- 验证方式（三层）：① 发射器写盘前自验（TD-D-114）；② `DexBackend::emit_dex`
  内调独立校验（TD-D-115），不过即返回空 DexFile；③ 测试用独立迷你读取器
  解析产物字节，断言每方法的精确码元（含 5 种 return opcode）与 proto
  返回类型。问候程序（无载体事件）仍产空 DexFile、无错误，e2e 问候 APK
  构建通过（35,249 字节，SHA-256 `675480bf…c55460`，与 W0 后一致）。

## 修过的 bug（实现中发现的）
1. **class_defs 未按 class_idx 排序**：发射器初版按 CarrierSet 输入顺序写
   class_defs，独立校验项 50 抓住（五形态合成 DEX：`test/RetVoid` 在
   `test/RetDouble` 之前）。修：排表后按 `type_index` 排好类再布局；自验补
   45 号项。教训：校验器独立重算排序的价值正在于此。
2. **map_list 漏自身条目**：布局计数时漏了 MAP_LIST 自身，文件短 12 字节。
   修：计数 +1，组装时把 MAP_LIST 条目排入。
3. **`carrier_line_map` 漏 `<init>` 条目**：`continue` 跳过了 `push_back`。
   修：先 push 再 continue。
4. **MUTF-8 的 C0 80**：校验器初版把 C0 80（U+0000 的合法编码）误判为超长
   编码。修：`cp == 0` 时特许通过。
5. **native 套件旧桩测试**：`test_dex_stub` 断言 TD-N-401，已随桩退役；改为
   `test_dex_backend`（问候模块 → 空 DexFile、无错误），并把 run_tests.py
   的链接行换成 5 个新源文件。

## 测试结果
- 新增 dex 套件：**218/218**（carrier_templates 99 + dex_emit 99 + dex_verify 20），
  0 警告（`-Wall -Wextra -Werror`，三个二进制 + tiecc 整编均 exit 0）。
- 全量 `python3 tests/run_all.py /tmp/tiedirect-s2-dex/src/cli/tiecc`：
  **TOTAL: 1259 passed, 0 failed, 0 skipped**（聚合：全部通过）。
  各套件：native 560、binding 53、cli 56、dex 218、hir 10、ir 14、lexer 7、
  manifest 41、packaging 90、parser 8、runtime 173、sema 28、e2e 1。
  基线 514 → 1259（+745；其中 dex +218，其余为并行组的新增套件与 native 增长）。
- 过程中的一次全量曾出现 native external 5 FAIL（.so 未定义符号 + 4 个
  golden 不匹配），经核查与本次改动无关：.so 由 greeting.o + td_runtime.o
  链接，不含 backend-dex；且在 pristine HEAD 工作树（5e34da4）复核时 native
  套件除 1 项路径相关的 disasm golden（工作树路径不同所致）外全绿；工作树
  的 5 项来自并行组的未提交改动（src/backend-aarch64/*、src/runtime/
  td_runtime.c）。本次最终全量运行时该 5 项已消失（并行组已修），与本次
  改动无关，特此记录。

## W3 需要的东西（载体类名、方法名与签名、mNativeHandle 形态）
- 包名：应用包（点分，如 `com.example.demo`）→ 二进制名
  `com/example/demo/TieDirectActivity`、`com/example/demo/TieDirectReceiver`。
- 类与父类：
  - `TieDirectActivity : android/app/NativeActivity`
  - `TieDirectReceiver : android/content/BroadcastReceiver`
- 字段（两类各一）：`mNativeHandle: J`，private，非 static。
  主路：wrapper 建主窗口实例后经 JNI `SetLongField` 写一次；Receiver 实例由
  `td_register_receiver` 建完立即写字段。备路：运行时全局句柄
  `g_td_activity_handle`（本组不实现，W3/运行时组）。
- 方法与签名（描述符）：
  - `TieDirectActivity.<init>()V`（public|constructor）
  - `TieDirectActivity.onRequestPermissionsResult(I[Ljava/lang/String;[I)V`
    （public virtual；先 invoke-super 再 invoke-static 转发）
  - `TieDirectActivity.onActivityResult(IILandroid/content/Intent;)V`
    （public virtual；同上；super 目标是 `android/app/Activity`，不是
    `NativeActivity`——设计 §2.2.2 明文如此）
  - `TieDirectActivity.nativeOnPermissionResult(JI[Ljava/lang/String;[I)V`
    （public|static|native，`code_off` 0）
  - `TieDirectActivity.nativeOnActivityResult(JIILandroid/content/Intent;)V`
    （public|static|native，`code_off` 0）
  - `TieDirectReceiver.<init>()V`（public|constructor）
  - `TieDirectReceiver.onReceive(Landroid/content/Context;Landroid/content/Intent;)V`
    （public virtual；只取 `Intent.getAction()`，不取 extras、不调 super）
  - `TieDirectReceiver.nativeOnBroadcast(JLjava/lang/String;)V`
    （public|static|native，`code_off` 0）
- JNI 导出名（`Java_<包>_<类>_<方法>`，`_` → `_1`，`.`/`/` → `_`）：
  - `Java_com_example_demo_TieDirectActivity_nativeOnPermissionResult`
  - `Java_com_example_demo_TieDirectActivity_nativeOnActivityResult`
  - `Java_com_example_demo_TieDirectReceiver_nativeOnBroadcast`
  （包名换成工程实际包名；`jni_export_name()` 已实现，供 W3/原生组调用）
- native 转发函数签名（第 1 阶段 §4.6 形态，`jobject` 位置是 `jclass`，
  因三个方法都是 static native）：
  - `(JNIEnv*, jclass, jlong, jint, jobjectArray, jintArray)`
  - `(JNIEnv*, jclass, jlong, jint, jint, jobject)`
  - `(JNIEnv*, jclass, jlong, jstring)`
- 驱动接线（给总协调员，不改 `src/cli/*` 的前提下需集成的点）：
  - `DexBackend::emit_dex()` 已就绪（构造签名未变）；驱动在 `build-apk`
    编排里调它，把返回的 `DexFile.bytes` 作 `classes.dex` 交给打包
    （STORED、4 字节对齐；`hasCode=true`；无载体类时 `DexFile.bytes` 为空，
    不产 DEX、不改 `hasCode`）。
  - 若驱动手头有 `ManifestDecl`，建议调 `build_carriers(ir, decl, …)`
    重载取 `decl.package_name`；否则 `DexBackend` 内部用
    `IrModule.module_name`，两者触发判定相同。**注意**：`ManifestDecl`
    的包名与 IR `module_name` 不一致时，以调用方传入的为准——接线时请
    核对两者同源（若工程配置与首文件包名可能分叉，须在驱动层定唯一来源，
    不要两边各取各的）。
  - `--verbose` 打印建议：`dex: methods=<n>/65536 fields=<n>/65536`
    （`DexEmitStats` / `DexFile.method_ref_count` / `field_ref_count` 已有）。
  - 行号映射文件：`write_line_map(<工程>/.tie/line-map.txt,
    carrier_line_map(ir, carriers))`，不进 APK；`--verbose` 下打印路径。
    （调用点在驱动层，本组只提供了写出函数与条目生成函数。）
- 已知缺口 / 提醒（非本次范围）：
  - 模板方法体若将来需要 `const-string`（字符串常量），`CarrierMethod`
    形状无处放字符串常量——须另加机制（如 literals 表），不要擅自改
    `CarrierSet` 形状，先报总协调员定。
  - `onRequestPermissionsResult` 的 invoke-super 目标是 `NativeActivity`
   （它本身不声明该方法，解析时沿继承链上溯到 `Activity`）；`onActivityResult`
    的目标直接写 `Activity`。两者都是设计明文，ART 侧的最终确认靠权限
    演示真机 V1–V7（W12），若 ART 拒收再回设计层定。
  - `DexBackend` 目前不消费 `BindingTable`（参数保留给第 3 段的父类核对
    TD-D-111）；平台 android.jar 的父类核对未做——载体父类名目前是写死
    的模板常量。
