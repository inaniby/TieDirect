# 第 3 阶段设计：@code 方案 A + DEX 扩展 + multidex + 资源/R 管线

> **状态**：设计稿，待用户拍板。**实现未开始**。
> 分支 `stage3-code-dex-resources`（从 `main` 7234f07 切出）；版本号仍是 `0.0.1-dev`。
> 结构仿第 2 阶段设计稿（`stage2/STAGE2-DESIGN.md`，1,019 行）：§0 背景与范围、§1 目标、
> §2 本次新定事项、§3–§8 各子系统、§9 W 计划、§10 验收、§11 风险、附录 A–C。
> 待拍板清单见 `stage3/DECISIONS.md`（P3-1–P3-8），开工前由用户点选。

---

## §0 背景与范围

### 0.1 一句话方向

第 3 阶段把 `@code` 从调用表达式子集（方案 B）扩展为 Java 子集前端完整版（方案 A），
同时做 DEX 载体类扩展、multidex 分包、资源/R 管线，并收尾第 2 阶段明确留下的项
（静态 `<receiver>`、`启动活动并等待返回`、按键/触摸分发、v2/v3 签名验签）。

### 0.2 总纲定语（只写交付物与验证，不写时间表）

总纲 `docs/TIEC-DIRECT-COMPILER-DESIGN.md` §8.1 第 3 阶段行：

| 交付什么 | 怎么验证 |
|---|---|
| Java 子集前端完整版（§3.2）；DEX 载体类扩展（WebViewClient/WebChromeClient、TTS 监听器、悬浮窗监听器、JS 接口类）；multidex 分包（§5.7）；资源/R 管线（§4.4，预编译资源形态）；DEX 类级增量缓存 | WebView 加载 + JS 桥调用真机通过；TTS 就绪/完成回调真机通过；悬浮窗交互真机通过；方法引用数超 65,536 的工程分包后仍可安装运行 |

总纲 §8.2 真分叉在本阶段的状态：F1（@code 方案 A，以 B 先行）——第 2 阶段已交付 B，
本阶段扩展为 A；F2=A、F3=A、F4=A、F5=A 均已定，本阶段不重议。
总纲 §8.3 开放问题第 1 条（资源编译怎么做：编译器内最小二进制 XML 发射，还是调用 aapt2 子进程）
由本设计 P3-1 收尾——推荐不进第 3 段（§6.1 的理由）。

### 0.3 第 2 阶段的收尾清单（本阶段的输入，逐项有出处）

第 2 阶段设计 §9.4（“第 2 阶段不做的事”）列出的 7 项，全部进第 3 阶段：

| # | 留给第 3 段的项 | 出处 | 本设计落点 |
|---|---|---|---|
| 1 | multidex 分包（第 2 段只计数、不分包） | STAGE2 §9.4、§2.8；总纲 §5.7 | §5 |
| 2 | `@code` 方案 A（第 2 段仍是方案 B 的调用表达式子集） | STAGE2 §9.4；总纲 §3.2 | §3 |
| 3 | WebViewClient / WebChromeClient、TTS 监听器、悬浮窗监听器、JS 接口类 | STAGE2 §9.4、§2.2.2 | §4 |
| 4 | 资源/R 管线（第 2 段只读 R.txt，不做资源编译） | STAGE2 §9.4；总纲 §4.4 | §6 |
| 5 | 静态 `<receiver>` 声明（第 2 段只动态注册） | STAGE2 §9.4、§3.5；MFT-301 | §7.3 |
| 6 | `启动活动并等待返回` 的用户 API（`onActivityResult` 载体第 2 段已发，真机触发待第 3 段） | STAGE2 §9.4、§8.3 注记 | §7.2 |
| 7 | 按键/触摸事件分发到 `#事件`（第 2 段只处理 BACK 键退出，其余 `finishEvent(handled=0)`） | STAGE2 §9.4、§5.2、S2-N24 | §7.1 |

第 2 阶段报告另有两项遗留进第 3 段：

| # | 遗留项 | 出处 | 本设计落点 |
|---|---|---|---|
| 8 | `#获得返回数据` 的真机触发（第 2 段只验载体存在 + 转换函数单测） | STAGE2-REPORT W12 最终结论 | §10 V15 |
| 9 | 第 1 阶段设计里“`JNI_OnLoad` 保存 JavaVM*”的前提复核 | STAGE2 附录 B-8；D-INT-41 | §2 S3-N28、§9 W6 |

第 2 阶段设计 §11 尾部“第 1 阶段 §11 其余 25 条”中与第 3 段有关的带入项：

| 第 1 阶段 §11 条 | 内容 | 本阶段处理 |
|---|---|---|
| #6 | 资源编译路线（第 3 阶段前定） | 本设计 P3-1 定稿（推荐不进第 3 段） |
| #9 | `@code` 方案 B 文案边界（TD-F-504） | 本设计 §3.8 修订 TD-F-504 口径（B→A） |
| #24 | 绑定表缓存（第 4 阶段） | 不进第 3 段；与 §5.5 的 DEX 类级增量缓存是两张表，不得混淆 |
| #25 | class major / R.txt 未核实是否立项（提案不立项） | 不变：不立项 |
| #29 | `.so` 页对齐默认 4096；`--page-size` 只许 4096\|16384 | 不变 |
| #30 | 签名密钥算法只 RSA | 不变（v2/v3 验签仍只验 RSA，§7.4） |
| #31 | v3 轮换信息不启用 | 不变 |
| #39 | native 方法静态注册（已被 D-INT-45 推翻） | 已推翻；本设计 §4.4 把 RegisterNatives 规则推广到新增方法 |

### 0.4 非目标（不进第 3 段，拿不准的见 DECISIONS.md，不擅自扩范围）

总纲 §8.1 第 4 阶段的东西一律不进第 3 段：IDE 服务（补全与诊断一期范围之外）、
增量/并行（fork 进程池、内容哈希缓存、声明级失效、APK 指纹快捷路径）、
绑定表缓存、协程展开（`任务<T>` 与任务组、状态机降法、调度器、权限/TTS/通知的任务形态 API）、
标准库迁移（按 79 个 .t 文件的设计重写）、类型别名、接口、顶级语句、英文关键字。
第 1 阶段 §11 已定一期不引入的（顶级语句、接口、类型别名）仍不引入。
问候程序的 V3 退化（屏幕文字）仍是第 4 阶段的事——但 §10 的 V8（WebView 加载）
首次在真机屏幕上给出可见内容，与问候退化的闭合是两回事，不得混淆。
布局 XML → 二进制 XML、PNG 处理这类资源编译不进第 3 段（P3-1）。

### 0.5 第 2 阶段已证实的约束（铁律：本设计不许再假设，出处为 D-INT 编号或报告节号）

下表是第 3 段实现必须遵守的已证实约束。违反其中任何一条即设计错误，
实现组发现冲突时停下报设计组，不自行“修正”约束。

| # | 约束 | 出处 |
|---|---|---|
| C-1 | `JNI_OnLoad` 从不跑：NativeActivity 经 `android_dlopen_ext` 加载 `.so`，VM 从不调 `JNI_OnLoad`；JavaVM 从 `ANativeActivity->vm`（+8 偏移）取，在 `td_input_init` 里捕获后调 `td_jni_init_cache()` | D-INT-41；STAGE2-REPORT D-INT-41 |
| C-2 | 原生侧 `FindClass` 解析应用类必定 NULL（走 framework 加载器，看不到应用 DEX）；应用类改经 Activity 自身类加载器解析（`Class.getClassLoader()` → `loadClass` 点分名）；JNI 失败必须先 ExceptionDescribe 打原文再 clear，残留异常会毒死后续 JNI 调用 | D-INT-42 |
| C-3 | `JavaVM*` 是指向函数表指针的指针，取槽位前必须先解引用一次（`(*vm)->GetEnv(vm, ...)`）；主线程回调不跑在未 attach 的线程上（第十次 log 全部 TieDirect 行都在 TID = PID） | D-INT-43 |
| C-4 | `JNIEnv*` 的值是 JNIEnvExt 对象地址，其首字段才是指向函数表的指针；表访问须经 NULL 安全的静态辅助两次 load（取表指针 → NULL 检查 → 取槽位 → NULL 检查 → 再调用） | D-INT-44 |
| C-5 | `.so` 经 `android_dlopen_ext` 在类加载器名字空间加载，ART 按名解析 native 方法时搜不到已存在的 `Java_*` 符号；全部 carrier native 方法须在 `td_input_init` 里显式 `RegisterNatives`；静态导出符号保留 | D-INT-45；STAGE2 附录 B-7 |
| C-6 | DEX 里 carrier native 方法是静态方法（access_flags 0x109）时探查须用 `GetStaticMethodID`（`GetMethodID` 只解析实例方法）；读 DEX access_flags 时须把 static/instance 分清再写探查 | D-INT-46 |
| C-7 | `registerReceiver` 2-arg 重载在 Android 14+ 上对非系统广播抛 `SecurityException`；须优先 3-arg + `RECEIVER_EXPORTED`（=2），API 34 以下回退 2-arg | D-INT-46；STAGE2 附录 B-9 |
| C-8 | 不调 `unregisterReceiver` 即报 `IntentReceiverLeaked`；运行时内部在 Activity 销毁时自动注销（`td_input_init` 接 `callbacks->onDestroy` → `td_unregister_receiver`）；注销只发生在 onDestroy，应用运行时接收器一直在 | D-INT-47；STAGE2 附录 B-10 |
| C-9 | DEX 发射器所有段写前一律 4 字节对齐；校验器按 AOSP G14 只对九类段断言对齐（六张 id 表、type_list、code_item、annotations_directory_item；string_data/class_data/debug_info 不在内） | D-INT-34 |
| C-10 | string_data 项间禁填充（ART 按顺序逐项走 string_data 段，填充的 0x00 被当成长度 0 的字符串头）；string_data 项紧密排列，只在段边界对齐 | D-INT-35 |
| C-11 | map 里 debug_info 段类型码是 0x2003（不是 0x2006）；只在某 class_def.annotations_off 非 0 时才登记 0x2006 条目；G14 对齐判断里 annotations_directory 是 0x2006（不是 0x2007） | D-INT-36 |
| C-12 | debug_info 项紧密排列（顺序走的段项间禁填充，type_list 例外——核对真实 d8/R8 DEX：9,454 项逐项 4 字节对齐，因按偏移访问）；校验器用 ART 原谓词（顺序走的段段尾 <= 下一段开头且间隙全零） | D-INT-37 |
| C-13 | 35c 格式 invoke 指令：`opcode | (reg_g << 8) | (arg_count << 12)`，A（参数个数，bits 12–15）与 G（第 5 个寄存器，bits 8–11）不得写反；5 参数 invoke-static 的 F/G 寄存器不得互换 | D-INT-38 |
| C-14 | ZIP local header 与 central directory 的 UTF-8 标志位（bit 11，0x0800）须置；但 CP437 解码解释已被证伪（新包 flag 已是 0x0800，报错仍一字不差）——不得再用 CP437 解释 .so 加载失败 | D-INT-39 |
| C-15 | Android 16 安装器扫描原生库时直接跳过非 ASCII 文件名的 `.so` 条目；`.so` 文件名与 lib_name 一律用 ASCII 安全名（包名最后一段）；清单 label 仍中文 | D-INT-40 |
| C-16 | Dalvik 返回 opcode 全表：0x0e void / 0x0f return / 0x10 return-wide / 0x11 return-object；0x1a = const-string；返回 String 的方法须用 return-object 0x11 | D-INT-30 |
| C-17 | 第 2 段发射器的已验证路径（对齐/紧密排列/35c 编码/返回 opcode）不改，只加新能力；回归用 448 字节探针布局逐字节对照 + 全量套件 | STAGE2 §2.5、§8；本设计 §4.1 |
| C-18 | 诊断码只加不改：新码须全仓核对空闲后定稿（BND-131 被复用的教训：W9 改用 BND-133/BND-134） | STAGE2 附录 A.3 |

### 0.6 来源与冲突裁决

- 依据：总纲（`docs/TIEC-DIRECT-COMPILER-DESIGN.md`，只读）；第 0 段报告
  （`stage0-probes/STAGE0-PROBE-REPORT.md`）；第 1 阶段设计与报告；第 2 阶段设计与报告；
  仓库现状（`src/parser/code_b.cpp` 的 B 子集实现、`src/backend-dex/` 的发射器、
  `src/packaging/` 的签名与验签）。
- 冲突裁决（仿第 2 阶段 §0.4）：总纲 > 本设计 > 第 1/2 阶段设计；终稿与来源不一致处以终稿为准，
  差异登记在附录 B；总纲原文不改，修订由用户点头后另行做。
- GPLv3 红线不变：安卓基本库是 GPLv3，只学设计，绝不复制、翻译 .t 源码；
  引用 .t 只写文件名 + 行号 + 形态分类，不贴源码行。
- 术语：本设计称“载体类”为编译器生成的 DEX 类（含第 2 段的 `TieDirectActivity` /
  `TieDirectReceiver` 与本阶段新增的 WebView/TTS/悬浮窗/JS 接口类）；
  “合成方法/合成内部类”为编译器为 `@code` 生成的 DEX 方法/类（§3.4–§3.6）；
  “主 dex”为 `classes.dex`，“从 dex”为 `classes2.dex`、`classes3.dex`……。
  Activity 字段的规范存储是载体（D-INT-56 物化整条活动链的实例字段；
  D-INT-66：native 函数里 `本对象.字段` 的读/写经运行时 helper
  `td_activity_field_get/set[_text]` 走载体 JNI 字段访问，不再直读原生
  对象内存——原生副本与载体不同步是 V15/V17 的根因；float/double 字段
  暂不重定向，见 §3.6 注）。

---

## §1 目标

### 1.1 交付物清单

| # | 交付物 | 可验形态 |
|---|---|---|
| D1 | Java 子集前端完整版（方案 A）：`@code` 接受 B 三类 + 局部变量声明 + if/else + 循环 + try-catch-finally + 匿名类/lambda（监听器形态）+ 生命周期覆写；B→A 升级换解析路径，IR 调用节点复用 | §3；套件：黄金 + 形态覆盖对照（§10 V17） |
| D2 | DEX 扩展：发射器新增注解/接口/try-catch/多点 debug_info/多类能力；载体模板新增 WebViewClient、WebChromeClient、TTS 双监听器、悬浮窗监听器、JS 接口类 | §4；套件 + 真机 V8–V11 |
| D3 | multidex 分包：引用图分包、主 dex keep、从 dex 产出与加载、TD-D-102/103 语义变更 | §5；套件 + 真机 V12 |
| D4 | 资源/R 管线：AAR `res/` 纳入、R.txt 重编号、R 类字段引用、资源引用语法 `R.<类型>.<名>`、ZIP `res/` 条目 | §6；套件 + 真机 V13 |
| D5 | 运行时收尾：按键/触摸分发到 `#事件`、`启动活动并等待返回` 用户 API、Extras/Bundle、多动作接收器 + 用户注销 API、静态 `<receiver>` | §7；套件 + 真机 V14–V16 |
| D6 | v2/v3 签名验签（PKG-447 启用） | §7.4；套件 + 真机 V18 |
| D7 | DEX 类级增量缓存（键 = 类内容哈希 + 编译器版本 + dex 基线） | §5.5；套件（命中/失效对照） |
| D8 | 演示工程：webview-demo、tts-demo、overlay-demo（形态见 P3-8）；权限演示 APK 不回归（V1–V7 仍过） | §9 W10、§10 V19 |

### 1.2 成功标准（一句话）

第 3 阶段通过当且仅当 §10 的 V8–V19 在真机上全过，且 V1–V7 在最终包上不回归；
主机全量套件绿不代替真机，真机结论以 §10 为准。

### 1.3 分模块布局（增量，第 2 阶段 §1 的延续）

第 2 阶段的模块划分不变；本阶段新增与改动的模块如下（完整文件清单由实现组在 W 计划里定，
只列接口与归属）：

| 模块 | 归属 | 本阶段动作 |
|---|---|---|
| `src/parser/code_a.*`（新建） | Java 子集前端 | 新建：Java 子集解析器（§3.2）；`CodeBParser` 退役（§3.3） |
| `src/parser/code_b.*` | Java 子集前端 | 删除（B 的三类形态由 A 解析器全覆盖；TD-F-504 文案改 §3.8） |
| `src/hir/desugar.*` | HIR | `@code` 脱糖扩展：合成方法提取（§3.4）、try-catch/匿名类/生命周期覆写降法（§3.5–§3.7） |
| `src/ir/ir_builder.*` | IR | CodeCall 复用 + 合成方法调用节点；try/catch 的 IR 形态（§3.5） |
| `src/backend-dex/dex_emit.*` | DEX 发射器 | 新增注解/接口/try_item/多点 debug_info/多类发射（§4.1）；已验证路径不改（C-17） |
| `src/backend-dex/dex_verify.*` | DEX 校验器 | 新增校验项（§4.1）；沿用 ART 原谓词形态（C-12） |
| `src/backend-dex/carrier_templates.*` | 载体模板 | 模板表新增 5 类（§4.2）；模板仍是数据（加类只加表行） |
| `src/backend-dex/dex_multidex.*`（新建） | multidex | 新建：引用图分包、主 dex keep、DexFileSet（§5） |
| `src/backend-dex/dex_cache.*`（新建） | DEX 增量缓存 | 新建：类级增量缓存（§5.5） |
| `src/binding/*` | 绑定 | R.txt 读表复用（第 1/2 段已落地）；新增资源表（§6.2） |
| `src/packaging/*` | 打包/签名/验签 | ZIP `res/` 条目与多 dex 顺序（§5.4、§6.3）；v2/v3 验签（§7.4，PKG-447） |
| `src/runtime/td_runtime.c`、`jni_calls.*` | 运行时 | 输入泵（§7.1）、RegisterNatives 扩展（§4.4）、接收器多动作与注销（§7.3） |
| `examples/webview-demo`、`tts-demo`、`overlay-demo`（新建） | 演示 | 新建（形态见 P3-8）；`permission-demo` 不改 |
| `tests/*` | 套件 | 新增 ≥120 例（§9 W11 的基线要求）；黄金测试扩展 |

---

## §2 本次新定事项

本节是第 3 阶段的新定决策（S3-N1–S3-N30），共 30 条，分四组。
每条的完整论证见所指章节；本表只写决定。待拍板项不在本表，见 `stage3/DECISIONS.md`（P3-1–P3-8）。

### 2.1 A 组（@code 方案 A，S3-N1–S3-N10）

| # | 事项 | 决定 |
|---|---|---|
| S3-N1 | §3.2 子集边界修订 | A 子集 = B 三类 + 局部变量声明 + if/else + 循环 + try-catch-finally + 匿名类/lambda（监听器形态）+ 生命周期覆写；仍不接受 switch、泛型实例化、throw/throws、字段声明、包/导入声明；总数订正 1,014 → 3,005（§3.1） |
| S3-N2 | B→A 升级路径 | 新建 `code_a.*` Java 子集解析器，删除 `code_b.*`；B 的三类形态由 A 全覆盖；IR 的 CodeCall 节点复用（总纲 §3.3 已明写）；TD-F-504 文案改 §3.8（§3.3） |
| S3-N3 | @code 方法体归属 | 一律降为 DEX 合成方法，原生侧经 JNI 调用；DEX 后端直接发方法体；两后端同一 IR（§3.4） |
| S3-N4 | #引用点 → 参数 | #引用点按出现顺序编为合成方法参数；#this → 接收者参数；#mem 一层嵌套上限不变；#sys 照旧（§3.4） |
| S3-N5 | try-catch 降法 | DEX try_item + catch_handlers；catch 块内仍是 Java 子集；异常在 catch 边界按总纲 §7 映射表转错误码；未捕获异常沿 JNI 边界由运行时捕获转任务失败（§3.5） |
| S3-N6 | 匿名类/lambda 降法 | 合成内部类（DEX 载体类形态，命名 `Enclosing$N`）；捕获变量提升为合成字段（标识符捕获时拷贝值；#引用点捕获时传包围实例、体内读/写直达原始字段，D-INT-65 Direction B；标识符写回不支持）；lambda 降为同一形态，不走 invokedynamic（§3.6） |
| S3-N7 | 生命周期覆写 | @code 块内的方法声明只许是生命周期覆写（签名须与父类一致，否则 TD-F-508）；覆写方法体降为载体 Activity 子类的方法体（DEX 侧），不进合成方法（§3.7） |
| S3-N8 | 花括号不平衡块 | 默认处理仍是整块报 TD-F-504（B 阶段口径延续，code_b.cpp:280-285）；是否做跨块缝合见 P3-2（§3.8） |
| S3-N9 | 局部变量遮挡规则 | @code 局部变量与结绳局部变量同名时，@code 局部变量遮挡（Java 作用域规则）；#引用点不受遮挡影响（#名 恒指结绳符号）（§3.2） |
| S3-N10 | @code 与异步 | @code 块相对挂起永远是原子（总纲 §7 已定）；@code 内不许出现 `等待`（不是 Java，无从写）（§3.2） |

### 2.2 B 组（DEX 扩展与 multidex，S3-N11–S3-N18）

| # | 事项 | 决定 |
|---|---|---|
| S3-N11 | 发射器新增能力 | 注解（RuntimeVisibleAnnotations）、接口、try_item/catch_handlers、多点 debug_info、多类发射、字段/方法数扩展；已验证路径不改（C-17）（§4.1） |
| S3-N12 | 载体模板表扩展 | 新增 WebViewClient、WebChromeClient、TTS OnInitListener、TTS UtteranceProgressListener、悬浮窗监听器、JS 接口类；模板仍是数据（加类只加表行）（§4.2） |
| S3-N13 | JS 接口类 | `@JavascriptInterface` 注解发射；方法须显式标注，无标注的方法不暴露；实例由运行时持有全局引用防 GC（§4.3） |
| S3-N14 | RegisterNatives 推广 | 新增 native 方法一律显式 RegisterNatives（C-5 的规则推广）；探查按 access_flags 分 static/instance（C-6 的教训写死）；静态导出符号保留（§4.4） |
| S3-N15 | multidex 触发 | 任一引用计数超 65,536 即分包（TD-D-102/103 从“报错”改为“触发分包并记 --verbose 行”）；仍报错的情形：单类自身引用超限、主 dex 装不下启动类（新码 TD-D-118/119）（§5.2） |
| S3-N16 | 主 dex 内容 | 启动路径类 + 全部回调载体类 + 启动期可达的合成内部类；其余按引用图分包；分包结果打 --verbose（§5.3） |
| S3-N17 | DEX 类级增量缓存 | 键 = 类内容哈希 + 编译器版本 + dex 版本基线；命中复用 code_item 字节；存疑即重编；缓存目录 `.tie/dex-cache/`（不入库）；与绑定表缓存（第 4 段）是两张表（§5.5） |
| S3-N18 | dex 版本基线 | 仍 038（P2-1 已定，不改）；multidex 不改变 dex 版本（§5.1） |

### 2.3 C 组（资源 / 事件 / 运行时，S3-N19–S3-N26）

| # | 事项 | 决定 |
|---|---|---|
| S3-N19 | 资源管线形态 | 预编译资源（AAR `res/` 原样打包 + R.txt 重编号）；布局 XML/PNG 编译不进第 3 段（P3-1）（§6.1） |
| S3-N20 | 资源 ID 分配 | app 优先、依赖列表靠前者优先（总纲 §4.4）；每个库有自己的 R 类；最终 ID 在打包期统一编号；两后端消费同一张资源表（§6.2） |
| S3-N21 | 资源引用语法 | `R.<类型>.<名>`（第 1 阶段已预告该形态）；不存在报 TD-F-506；原生后端取整数常量、DEX 后端取 R 类字段引用（§6.2） |
| S3-N22 | 静态 receiver | `@附加清单` 写 receiver 节点即生成静态声明（exported 与 intent-filter 必填，缺一报 MFT-345）；MFT-301 的“第 3 阶段交付”报错移除；静态 receiver 的 onReceive 走同一事件分发（§7.3） |
| S3-N23 | 多动作接收器 + 用户注销 | `注册广播接收器(动作1, 动作2, ...)` 多动作；新增 `注销广播接收器(动作)` 用户 API；运行时销毁时仍自动注销全部（C-8 不变）（§7.3） |
| S3-N24 | Extras/Bundle | `onReceive`/`onActivityResult` 可取 extras（Bundle 读值走绑定声明 `Intent.get*Extra` 系列）；第 2 段“Extras 忽略”退役（§7.2） |
| S3-N25 | `启动活动并等待返回` | 事件形态（`#获得返回数据`，载体第 2 段已发）；任务形态仍是第 4 段（总纲 §7.5）；请求码由编译器按调用点确定性分配（沿用 S2-N22 的 16 位规则）（§7.2） |
| S3-N26 | 输入泵范围 | 按键（除 BACK 外）与触摸点按分发到 `#事件`（S2-N24 的收尾）；BACK 键退出不变；按钮点击事件进第 3 段；手势（滑动/长按）见 P3-7（§7.1） |

### 2.4 D 组（签名 / CLI / 验收，S3-N27–S3-N30）

| # | 事项 | 决定 |
|---|---|---|
| S3-N27 | v2/v3 签名验签 | 解析 APK Signing Block 的 v2/v3 块、验 signed_data RSA，失败启用 PKG-447；v3 轮换信息不启用（第 1 阶段 §11 #31 已定）；--no-sign 语义不变（S2-N29）（§7.4） |
| S3-N28 | 第 1 阶段设计 JNI_OnLoad 前提复核 | 全仓复核“JNI_OnLoad 保存 JavaVM*”的前提，改为 `td_input_init` 从 `ANativeActivity->vm` 取（C-1）；第 1 阶段设计相关节由本设计 W13 一并订正（§9 W6） |
| S3-N29 | CLI 新增 | `--multidex-keep <文件>`（keep 规则，P3-6）、`--no-multidex`（超限仍报 TD-D-102/103 的逃生口）；--verbose 新增 dex 分包行与资源重编号行（§8） |
| S3-N30 | 诊断码只加不改 | 新码用 TD-F-505+、TD-D-116+、MFT-345+、PKG-450+、CLI-303+，全仓核对空闲后定稿（C-18）（附录 A） |

**计数核对**：A 组 10 + B 组 8 + C 组 8 + D 组 4 = **30 条**。

---

## §3 @code 方案 A（Java 子集前端完整版）

### 3.1 现状与修订依据

**现状（第 1/2 段已落地，可核实）**：`src/parser/code_b.cpp`（494 行）实现方案 B：
只接受三类形态——(a) 单个调用表达式（`#接收者.方法(参数)`，含链式调用）、
(b) 赋值（至少一侧含 #引用或调用）、(c) `return #调用` / `return 表达式`；
块式 `@code … @end` 按行拆分，每行须是三类形态之一，多行单调用表达式语句的块逐行接受；
超出子集的形态（语句块、局部变量声明、if/循环、try/catch、匿名类/lambda、方法声明、
花括号不平衡）整块报 TD-F-504（文案“暂不支持：@code 的该 Java 形态须走方案 A（第 3 阶段）”，`code_b.cpp:279-282`，不缝合）；
`#` 引用点按 `extract_refs` 解析（#this、#名称、#cls/#ncls/#mem/#expr/#get/#set/#sys，
形态错误报 TD-F-402；#mem 只允许一层嵌套；#expr 的复杂表达式须用括号包起来）。
脱糖：B 语句 → HIR `CodeCall`（`src/hir/desugar.cpp:620-662`），IR 层按名 + 元数匹配调用
（`src/ir/ir_builder.cpp:1555-1743`，片段无完整签名）。
另：`parser.cpp:427` 的 `@code` 标记形态（`@code` 后带标记）报“第 3 阶段随方案 A 再议”，
本阶段一并议定（§3.8）。

**修订依据（第 0 段探针，数字为准）**：

| 形态（优先级：含匿名类 > 含 try-catch > 生命周期覆写 > 含局部变量 > 多语句 > 单表达式调用） | 处数 | 占比 |
|---|---|---|
| 单表达式调用 | 2,115 | 70.4% |
| 含 try-catch | 270 | 9.0% |
| 多语句 | 237 | 7.9% |
| 含局部变量 | 234 | 7.8% |
| 含匿名类 | 99 | 3.3% |
| 生命周期覆写 | 32 | 1.1% |
| 其他 | 18 | 0.6% |
| **合计** | **3,005** | 100% |

- 总数订正：总纲 §3/§8/§9 写 1,014 是错的——1,014 只计了块式 `@code…@end`，
  漏了 1,991 处行内 `code`（行内语句式 1,970 + 行内表达式式 21）。
  后续覆盖率的分母一律为 3,005（附录 B-1）。
- 方案 B 先行覆盖率 70.4%（2,115 / 3,005）；放宽口径 71.6%（2,152 / 3,005，
  多语句类 237 处中 37 处可逐行拆为调用表达式，是上界估计）。
  剩下的 890 处（29.6%）现报 TD-F-504（第 1 阶段设计 §2.5 已写死该口径）。
- 方案 A 要覆盖九成以上，除表达式/调用/赋值/return/if/局部变量外，必须接 try-catch（270 处）
  与匿名类/lambda（99 处），否则即使其余形态全接，上限也只有约 87.7%；
  生命周期覆写（32 处）量小但只能由 A 接。
- **49 处块是跨结绳语句的 Java 片段**（花括号不平衡，25 处多开、24 处多闭）：
  try/catch 对、lambda 开闭被拆进不同方法。Java 子集前端不能假设每个 @code 块都是
  完整、可独立解析的 Java 单元（第 0 段报告原文）。另：46 处块含有生命周期方法声明，
  其中 32 处归入生命周期覆写，12 处因含匿名类、2 处因含 try-catch 按优先级归入更高类。
- 目标 AAR 侧已核实（第 0 段）：48 个包（.aar 43 + .jar 5），class 3,591 个，
  major 只在 51/52；绑定过滤表 major > 52 即报错——本阶段不改该表。

**总纲 §3.2 的修订**：总纲一期边界写“一期：表达式、赋值、方法调用、字段访问、return、
if/else、局部变量声明、基本算术与比较；不接受：try/catch/finally、匿名类、lambda、
泛型实例化语法、switch”。按第 0 段分布修订为 §3.2 的 A 子集（S3-N1）：
try-catch-finally 与匿名类/lambda（监听器形态）从“不接受”移入“接受”，
其余“不接受”项不变；switch 仍用 `假如`，泛型实例化仍不接受。
修订只登记在本设计附录 B，总纲原文由用户点头后另行改（§0.6）。

### 3.2 A 子集的边界（S3-N1、S3-N9、S3-N10）

**接受**（按形态列出，超出即 TD-F-505，见 §3.8）：

1. 表达式：字面量（数值/字符串/布尔/null/字符）、标识符、字段访问、方法调用（含链式调用）、
   数组访问与数组长度、括号表达式、基本算术与比较（`+ - * / %`、`< <= > >= == !=`、
   `&& || !`、位运算 `& | ^ ~ << >> >>>`）、三元 `? :`、类型转换 `(T) expr`、
   字符串 `+` 拼接（Java 语义：任一操作数为 String 即拼接）、`instanceof`。
2. 语句：表达式语句、赋值（含复合赋值 `+= -= *= /= %= &= |= ^=`）、局部变量声明
   （含 `final` 修饰，类型须为已绑定类型或 `var`——`var` 的类型推断规则见下）、
   `return`（带值/不带值）、`if/else`、`for`（传统三段式与增强 for）、`while`、`do-while`、
   `break`/`continue`（只在循环内）、语句块 `{ … }`（只作为 if/循环/try 的体，
   不接受裸块作独立语句——裸块无对应结绳形态，诊断须指明）、
   try-catch-finally（§3.5）、`throw`（只许 `throw new <已绑定异常>(…)`，
   抛出后沿 §3.5 的异常通道走；`throws` 声明不接受——Java 方法的受检异常声明
   在合成方法上无意义，编译器按实际抛出的异常类型生成 handlers）。
3. 声明：匿名类（§3.6）、lambda（§3.6）、生命周期覆写方法声明（§3.7）。
   其余方法声明、字段声明、类/接口声明、包/导入声明一律不接受。
4. 引用点：#this、#名称、#cls<类型>、#ncls<类型>、#mem<…>（一层嵌套上限不变）、
   #expr<…>（括号包裹规则不变）、#get<属性>/#set<属性>、#sys<line/source/main_pkg/time>——
   全部沿用 B 的 `extract_refs` 语义与 TD-F-402 报错口径，不重写。

**仍不接受**：switch（用 `假如`）、泛型实例化语法（`new ArrayList<String>(…)`、
菱形 `<>`）、`throws` 声明、字段/方法（除生命周期覆写外）/类/接口/包/导入声明、
注解（除 §4.3 的 `@JavascriptInterface` 由载体模板生成外，用户 @code 内不接受注解）、
`synchronized`（并发语义超出本阶段范围，须走第 4 段的任务模型）、
`assert`、`native` 方法声明。

**语义缝合点（总纲 §3.2 要求“逐个定义”，本设计写死）**：

| 缝合点 | 规则 |
|---|---|
| null 语义 | Java `null` 与结绳 `空` 同一值；`== null` 与结绳的空判断同一语义；对 null 解引用在两后端均为运行时错误（原生侧 SIGSEGV 由 ART/JNI 边界转异常，见 §3.5） |
| 数值提升 | Java 数值提升规则（byte/short/char → int；二元运算按 Java 规则提升）；与结绳侧数值类型交互时按绑定签名的 Java 类型为准，不按结绳侧推断 |
| 字符串相等 | `==` 比引用（Java 语义），内容相等用 `.equals`；诊断：@code 内 `字符串 == 字符串` 且两侧均为 String 类型时给警告（不报错，文案提示用 `.equals`）——警告码 TD-F-5xx 待定，见附录 A |
| 异常缺失时的行为 | 结绳语言无异常机制（总纲 §1.1）；@code 内抛出的 Java 异常不进入结绳错误通道，沿 §3.5 的通道走（catch 边界转错误码 / JNI 边界转任务失败） |
| 遮挡规则（S3-N9） | @code 局部变量与结绳局部变量同名时，@code 局部变量遮挡（Java 作用域规则）；#引用点不受遮挡影响（#名 恒指结绳符号）；@code 局部变量与合成方法参数同名时报 TD-F-5xx（参数名由编译器生成，用户侧不可见——诊断须给出遮挡的 @code 变量名与位置） |
| `var` 类型推断 | `var x = <表达式>` 的类型按初始化表达式的 Java 类型推断；无初始化器的 `var` 声明报 TD-F-5xx；推断失败（表达式类型未知）报 TD-F-5xx，附绑定查询失败的原因 |
| 与异步的关系（S3-N10） | @code 块相对挂起永远是原子（总纲 §7 已定，解除结绳“异步方法中不能用 code 初始化局部变量”的限制）；@code 内不许出现 `等待`（不是 Java，无从写；若出现 `等待` 标识符，按普通 Java 标识符解析，绑定查不到即报绑定错误） |

### 3.3 B→A 升级：换解析路径，复用 IR 调用节点（S3-N2）

总纲 §3.3 已明写：“B 不是方案 A 的子集实现——B 的调用节点与 A 的 Java 子集 AST 节点种类不同，
从 B 升级到 A 要换掉 @code 的整条解析路径（但 IR 的调用节点可以复用）”。
本设计按此执行：

- 新建 `src/parser/code_a.*`：Java 子集解析器，输入为 @code 块的 Token 子流
  （沿用 `parser.cpp:496` 的收集形态：块式收 Token 直到 `@end`，行内收整行），
  输出 Java 子集 AST（语句/表达式/声明三类节点，带源码位置）。
  解析器为递归下降（与主解析器同一风格）；Java 关键字走独立的关键字表
  （不与结绳关键字注册表混用——结绳关键字注册表是双语形态，Java 关键字是另一张表，
  两表不得互相污染）。
- 删除 `src/parser/code_b.*`（494 行）：B 的三类形态由 A 解析器全覆盖——
  单个调用表达式、赋值、`return 调用/表达式`都是 A 子集的真子集，
  B 的按行拆分与整块 TD-F-504 口径由 A 的语句级解析替代（§3.8）。
  删除前须把 B 的套件逐例迁移为 A 的黄金测试（B 接受的形态 A 必须全接受，
  否则是回归；迁移清单由 W1 交付）。
- IR 复用：HIR `CodeCall` 节点（B 的脱糖产物）保留，A 的调用表达式语句脱糖为同一节点；
  A 新增的语句种类（局部变量声明、if、循环、try-catch、匿名类、生命周期覆写）
  脱糖为 HIR 的对应节点（与结绳侧的同类节点同一套种类——总纲 §3.2“同一套节点种类”）；
  IR 层不区分 @code 来源与结绳来源（总纲 §3.2 的 DEX 后端同一 invoke 编码路径）。
- 词法器：`@code` 块内容按同一套 Token 切分（`lexer.h:5` 已定），
  Java 字符串转义（`\" \\ \n \t \r \'` 等，`lexer.cpp:309` 已定）不变；
  Java 子集解析器不另起词法器。
- `@code` 标记形态（`parser.cpp:427` 的“第 3 阶段随方案 A 再议”）：
  本设计议定为**不接受**——`@code` 后带标记仍报 TD-F-201（文案不变），
  理由：标记形态在第 0 段 3,005 处中无一例（探针未见该形态），
  为零样本形态加解析分支无依据；若以后基本库出现该形态，另立设计。

### 3.4 @code 方法体的归属：DEX 合成方法 + 原生侧 JNI 调用（S3-N3、S3-N4）

**问题**：@code 的 Java 方法体要在两个后端上执行。原生后端（AArch64）没有 Java 执行环境，
不能直接执行 Java 语句；逐句把 Java 翻译成 JNI 调用序列（“原生侧逐句 JNI 化”）对
直来直去的调用可行，但对 try-catch（须异常表）、匿名类（须类）、生命周期覆写（须方法体）
无从表达——逐句 JNI 化与 §3.1 的覆盖目标直接冲突。因此：

**决定（S3-N3）**：每个 @code 块（块式一块、行内一行）的方法体一律降为一个 DEX 合成方法，
原生侧经 JNI 调用该方法；DEX 后端直接发射该方法的方法体。两后端消费同一 IR，
分工只在发射侧。

| 方面 | 规则 |
|---|---|
| 合成方法归属 | 每个含 @code 的结绳类对应一个合成持有类 `<包>/<类>$Code`（DEX 类，载体类形态）；持有类内的合成方法按 @code 块编号命名 `$code$<N>`（N 为该类内 @code 块的确定性序号，按源码位置排序）；持有类不含应用逻辑，只含合成方法（F2=A 不变——应用代码仍在 `.so`，合成方法只是 @code 的执行载体，与第 2 段的载体 Activity 子类同一性质） |
| 方法签名 | 合成方法为 `static`；参数 = #引用点按出现顺序（S3-N4）；返回值 = @code 块的返回值类型（无 return 即 void；有 return 即 return 表达式的类型；多 return 分支的类型须一致，否则报 TD-F-5xx）；参数与返回值类型一律为已绑定 Java 类型或结绳值类型的 JNI 映射（映射表沿用 B 的 CodeCall 参数映射，不另立表） |
| 原生侧调用 | 原生后端把 @code 语句降为一次 JNI 调用：取持有类（经 Activity 类加载器，C-2）→ 取合成方法（`GetStaticMethodID`，C-6）→ 传参（#引用点求值）→ `CallStatic<Type>Method` → 取返回值；调用失败（异常挂起）按 §3.5 的通道处理；合成方法的 JNI 调用走 `td_jni_*` 辅助（C-4 的两次 load 规则） |
| DEX 侧发射 | DEX 后端把合成方法的方法体直接发射为 Dalvik 字节码（与载体模板方法同一发射路径）；合成方法的方法体行号映射进 debug_info（沿用第 2 段 §2.7 的状态机编码，多点形态见 §4.1） |
| 命名冲突 | 用户自有类与合成持有类重名（`<包>/<类>$Code`）即报错 TD-D-121，不静默改名（沿用 S2-N40 的 TD-D-104 口径）；合成方法名 `$code$<N>` 与用户方法重名不可能（`$` 不在结绳标识符字符集内，Java 侧由编译器生成） |
| 生命周期覆写例外 | §3.7 的生命周期覆写方法体不进合成方法（直接作载体 Activity 子类的方法体） |

**#引用点 → 参数（S3-N4）**：#引用点在语义分析期求解为 IR 引用（总纲 §3 要求），
再按出现顺序编为合成方法参数。#this → 接收者参数（调用方的 `this` 对象）；
#名称 → 同名结绳局部变量/字段/参数的值（须在调用点可读，否则报 TD-F-402 的既有口径）；
#cls<类型>/#ncls<类型> → 类对象参数（`Class` 对象，经类加载器取，C-2）；
#mem<…> → 成员访问求值后的值（一层嵌套上限不变，超限报 TD-F-402）；
#expr<…> → 括号内表达式求值后的值；#get<属性>/#set<属性> → 属性读/写的值；
#sys<line/source/main_pkg/time> → 编译期常量（行号/源文件名/主包名/构建时间，
构建时间取固定值以保确定性构建——沿用第 1 阶段 §6.5 的固定时间戳哲学，
`#sys<time>` 的值取 APK 时间戳 1980-01-01 00:00:00 UTC，不取构建时刻）。

### 3.5 try-catch-finally 的降法与异常通道（S3-N5）

**DEX 侧**：try-catch-finally 降为 Dalvik `code_item` 的 try_item + catch_handlers
（发射器新增能力，§4.1）：`try` 块的地址范围记一条 try_item；每个 `catch (T e)` 记一个
类型化 handler（T 须为已绑定异常类型，否则报 TD-F-5xx）；`finally` 记一个 catch-all handler
（DEX 的 catch-all 天然表达 finally 语义；finally 块内不许再抛未捕获异常——
finally 块内抛异常的行为按 Java 语义（压掉原异常），诊断不警告，照 Java 语义执行）。
`catch` 块的参数 `e` 为该 catch 块内的局部变量（Java 作用域规则）。
try 块内含 `return` 时，finally 先执行再返回（Java 语义，发射器须生成正确的
move-result / return 序列——校验器新增 try/catch 交叉断言，§4.1）。
多 catch 按源码顺序匹配（Java 语义：首个匹配的类型胜出；不可达 catch
——后一个 catch 的类型是前一个的子类型——报 TD-F-5xx，不静默接受）。

**异常转错误码（catch 边界）**：catch 到的 Java 异常在 catch 边界按总纲 §7 的映射表
转为错误码：映射表由绑定声明提供（异常类型 → 错误码的声明，形态为 `.d.t` 的
`@异常映射` 声明——新声明形态，W2 定字段细节）；未映射的异常用通用错误码
（总纲 §7 已定“未映射的异常用通用错误码”）。
catch 块内可用 `#错误` 引用取错误码（新 #引用形态，`#错误<码>` 与 `#错误<信息>`，
W2 定细节；不存在的 #错误形态报 TD-F-402 的既有口径）。

**未捕获异常（JNI 边界）**：合成方法内未捕获的 Java 异常沿 JNI 边界由运行时捕获：
原生侧调用合成方法后检查 `ExceptionOccurred`（C-2 的先打原文再清规则），
按映射表转为错误码完成当前任务（总纲 §7“任务失败即错误通道”）；
DEX 侧（载体方法体内 @code 的异常）由 ART 沿调用链抛到载体方法的调用方，
载体方法体的异常处理与第 2 段的权限/广播回调同一形态（回调方法内不许漏异常出境——
漏出即 ART 崩溃，校验器须断言载体方法体的异常出口，§4.1）。

**`throw` 的处理**：@code 内 `throw new <已绑定异常>(…)` 降为 Dalvik `throw` 指令
（0x27）；`throw` 的表达式须为已绑定异常类型的实例，否则报 TD-F-5xx；
`throw null` 按 Java 语义抛 NullPointerException（不特殊处理）。

**finally 是否接受**：见 P3-4（推荐接受；W0 统计 270 处里 finally 的出现次数后定稿）。

### 3.6 匿名类与 lambda：合成内部类（S3-N6）

**降法**：匿名类 `new <接口或类>(<参数>) { <成员> }` 与 lambda
`(<参数>) -> <表达式或块>` 一律降为编译器生成的合成内部类
（DEX 载体类形态，命名 `Enclosing$N`，N 为确定性序号）；
lambda 不走 `invokedynamic`/`invoke-custom`（总纲 §8.3 #6 已绕开 invoke-custom——
本设计延续该绕开决定）。

| 方面 | 规则 |
|---|---|
| 接受边界 | 回调接口 / 回调抽象类的匿名实现全接受（用户 2026-12-03 定拓宽 (b)，见下文“P3-3 拓宽”）：单方法接口的匿名类；多方法接口的匿名类（须实现全部抽象方法，可覆写默认方法）；回调抽象类的匿名实现（须覆盖全部未实现抽象方法，且每个方法须是未实现抽象方法或基类所实现回调接口的方法）；具体类的多方法匿名实现（每个方法须是基类所实现回调接口的方法，不要求覆盖全部接口方法）；单表达式或单块 lambda。非回调的匿名类仍报 TD-F-510（具体类自身方法的覆写、抽象类的具体方法覆写、未覆盖全部抽象方法、与任一回调接口方法不匹配的方法）；匿名类内再嵌套匿名类/lambda 只许一层（超限报 TD-F-510）；匿名类的方法声明只许覆写（签名须与父方法一致，否则 TD-F-510） |
| 合成内部类 | 每个匿名类/lambda 生成一个合成内部类（实现同一接口/继承同一父类）；类名 `Enclosing$N`（Enclosing 为最近的结绳类或合成持有类）；类文件形态与载体类同一发射路径（§4.1 的多类发射） |
| 捕获 | 匿名类/lambda 捕获的变量（@code 局部变量、#引用点、合成方法参数）提升为合成内部类的合成字段（`final` 语义）。标识符捕获在创建点拷贝值；捕获后原变量再赋值不影响已捕获的值（Java 语义）。**#引用点捕获在创建点传包围实例（按引用，D-INT-65 Direction B）**：合成字段类型为包围类，体内对该字段的读/写经捕获的实例直达原始字段（写通——Java 语义里匿名类经包围实例访问字段本来就是写通的，effectively-final 只约束捕获的局部变量）；标识符捕获的写回仍不支持——匿名类内给捕获变量赋值报 TD-F-507（Java 的 effectively-final 规则，诊断文案须指明该变量） |
| 实例化 | `new` 匿名类表达式降为合成内部类的构造调用（`<init>` 带捕获字段参数）；lambda 表达式降为同一构造调用（参数为捕获值）；构造调用走同一 invoke 编码路径（C-13） |
| 命名冲突 | 用户自有类与合成内部类重名（`Enclosing$N`）即报错 TD-D-121（与 §3.4 同一码）；`$` 不在结绳标识符字符集内，用户侧写不出该形态，重名只可能来自用户自有 Java 侧类（绑定声明引入的类名含 `$` 时） |
| 49 处片段的关联 | lambda 开闭被拆进不同方法的 49 处片段（§3.1）不在本节处理——先由 §3.8 的配对闭合口径处理（P3-2） |

**W0 核实**：99 处含匿名类的形态分布（单方法接口 vs 多方法、捕获变量情况、嵌套层数）
由 W0 探针统计后定稿 P3-3（推荐监听器形态全接受）。

**P3-3 拓宽（用户 2026-12-03 定）**：W0 报告 §2.2 核实 90 处匿名类
（20 个实例）中按字面“只接受监听器形态”只覆盖 71 处，另 17 处多方法
监听器接口（TextWatcher、X509TrustManager、SensorEventListener、
LocationListener、OnItemSelectedListener、AnimatorListener、
AnimationListener、SimpleOnGestureListener、SimpleDrawerListener、
PageView.OnPageChangeListener、ScaleGestureDetector.OnScaleGestureListener、
CountDownTimer、ItemClickListener、GestureDetector.OnGestureListener、
FPListener、ActivityLifecycleCallbacks、SeekBar.OnSeekBarChangeListener）
报 TD-F-510。用户定拓宽 (b)：接受边界从字面“监听器形态”拓宽为
**“回调接口 / 回调抽象类的匿名实现”**，判定以基类型为准（接口基：
匿名方法与接口的抽象 / 默认方法一一对应且覆盖全部抽象方法；抽象类基：
覆盖链上全部未实现抽象方法，且每个方法须是未实现抽象方法或基类所实现
回调接口的方法；具体类基多方法：每个方法须是基类所实现回调接口的方法）。
拓宽后 17 处中 16 处被接受；唯一例外是 ItemClickListener（具体自定义类，
其 onItemClick / onItemLongClick 是自身的具体钩子方法，不在任何回调接口内，
结构上与 View.onDraw 等无法区分，故仍报 TD-F-510，须用户另行定是否按名放行）。
**名字白名单（用户 2026-12-03 定）**：ItemClickListener 按名放行——白名单仅含
该一个条目（`src/sema/sema.cpp::is_anon_class_name_whitelisted`），按简单名匹配
（该类是结绳基本库自定义类，真实二进制名取决于 .t 包名、未在 TieDirect 记录中
定稿；按简单名匹配可覆盖真实名）。白名单只取消“须属回调接口”这一条：方法仍须
是链上真实可覆写方法（非静态、非 final），不在链上的方法仍报 TD-F-510。白名单
外的类仍按结构规则判定；新增条目须用户定。拓宽后 17/17 全接受。
非回调的匿名类仍报 TD-F-510，边界仍在，只拓宽到回调接口 / 抽象类为止。
诊断码说明：本节原写的 TD-F-507 是设计稿暂定码，实现时 TD-F-510 已占用
该触发条件（见 STAGE3-REPORT.md W3 一节），以 TD-F-510 为准。

### 3.7 生命周期覆写（S3-N7）

@code 块内的方法声明只许是生命周期覆写：方法名须为 Android 生命周期方法
（`onCreate`/`onStart`/`onResume`/`onPause`/`onStop`/`onDestroy`/`onRestart`/
`onSaveInstanceState`/`onRestoreInstanceState`/`onNewIntent`/`onConfigurationChanged`/
`onLowMemory`/`onBackPressed`——清单以 android.jar 的 `Activity` 方法表为准，
W3 核实后定稿；不在清单内的方法声明报 TD-F-508）；
签名须与父类方法一致（参数类型、返回类型、可见性——覆写不得缩小可见性，
Java 规则；不一致报 TD-F-508，附父类签名的诊断）；
覆写方法的方法体 = @code Java，降为载体 Activity 子类（`TieDirectActivity`）
的同名方法体（DEX 侧直接发射），不进 §3.4 的合成方法；
覆写方法体内可用 `super.<方法>(…)` 调父类实现（`super` 调用降为 invoke-super，
C-13 的半字节规则适用）；覆写方法体内仍可用 #引用点（求解规则同 §3.4，
参数改为覆写方法的参数——覆写方法的参数即父类签名的参数，不另加 #参数）；
一个类内同一生命周期方法只许覆写一次（重复覆写报 TD-F-508）；
生命周期覆写只许出现在应用主 Activity 类的 @code 块内（其他类的 @code 出现
生命周期方法声明报 TD-F-508——载体 Activity 子类只有一个，覆写无处可挂）。
第 0 段实测：46 处块含有生命周期方法声明（32 处归入生命周期覆写），
W3 以该 46 处为黄金测试输入（只学形态、不贴源码）。

### 3.8 诊断口径与 TD-F-504 的修订

- TD-F-504 的口径从“B 子集外”改为“A 子集外”：文案改为
  “暂不支持：@code 的该 Java 形态不在方案 A 子集内，请改用绑定声明 + 结绳代码”
  （仍写明阶段号——第 2 阶段 §0.5 的规则“‘暂不支持’类一律写明阶段号”延续，
  文案须含“第 3 阶段”的字样，改为“第 3 阶段仍不支持该形态”更准确——W1 定最终文案，
  诊断位置仍取整块 @code 的 SourceRange，行内 code 取该行范围，第 1 阶段 §2.5 已定）。
- TD-F-504 的触发条件（A 子集外，整块报，不逐行抢救）：
  switch、泛型实例化、throws 声明、字段/方法（除生命周期覆写外）/类/接口/包/导入声明、
  注解、synchronized、assert、native 方法声明、花括号不平衡的块（S3-N8）。
- 新增码（附录 A，须全仓核对空闲）：TD-F-505（A 子集外形态的细分——与 TD-F-504 的区别：
  TD-F-504 保留给“整块超子集”，TD-F-505 给“块内单条语句超子集且可定位到行”——
  是否拆两个码由 W1 定，若不拆则只留 TD-F-504）、TD-F-506（资源引用不存在，§6.2）、
  TD-F-507（匿名类/lambda 超边界）、TD-F-508（生命周期覆写签名/位置错误）。
- B 阶段的 TD-F-201（@code 块为空/未闭合/括号不匹配）与 TD-F-402（#引用形态错误）口径不变；
  B 的“一行只写一条语句，多条语句请分行写”限制取消（A 解析器按语句解析，不按行拆分——
  同一行多条语句只要分号分隔即合法，Java 语义）；
  B 的“return 后请写调用或含 # 引用的表达式”限制取消（A 的 return 可为任意 Java 表达式）；
  B 的“赋值至少一侧须含 # 引用或调用”限制取消（A 的赋值可为纯 Java 赋值）。
- 诊断位置规则：解析期错误取违规 Token 的 SourceRange（首错优先，`diagnose` 只报首错，
  第 1 阶段已定）；语义期错误取 @code 块的 SourceRange 或违规引用点的范围。
- 正文其余写 TD-F-5xx 的地方（§3.2 的字符串相等警告/遮挡/var 推断、§3.4 的多 return
  类型不一致、§3.5 的 catch/throw 类型错误、§7.2 的请求码越界、§11 R2 的回退报错），
  具体码号由 W1（解析/语义期）与 W2（异常）定稿，全仓核对空闲后填入附录 A；
  定稿前不得把 TD-F-5xx 写进实现。

---

## §4 DEX 扩展

### 4.1 发射器新增能力（S3-N11）与第 2 段发射器的关系

**关系（先写死）**：第 2 段发射器（`src/backend-dex/dex_emit.*`、dex 038、单 DEX、
引用计数器、载体模板两类）是基底；第 3 段只加新能力，不改已验证路径
（C-17：对齐/紧密排列/35c 编码/返回 opcode 的已验证路径一字不改；
第 2 段的套件（最小集复现、448 字节探针布局逐字节对照、code_item 头格式回归、
debug_info 编码往返）必须全过，否则是回归）。
新增能力以新模块或新函数入发射器，不得在第 2 段已验证的写段函数里改写
已验证的字节布局——新段类型（注解、try_item）走新增的写段函数。

**新增能力清单**：

| # | 能力 | 依据与规则 |
|---|---|---|
| E-1 | 注解发射 | `RuntimeVisibleAnnotations`（`annotations_directory_item` + `annotation_set_item` + `annotation_item` + `encoded_annotation`）：供 §4.3 的 `@JavascriptInterface`；注解类型为 `Ldalvik/annotation/...` 或平台注解（须在绑定表里可查，否则报 TD-D-116）；map 登记 0x2006 的条件仍是“某 class_def.annotations_off 非 0”（C-11）；G14 对齐：annotations_directory_item 在九类对齐段内（C-9） |
| E-2 | 接口 | 类可声明实现的接口（`interfaces` type_list，type_list 逐项 align4 的例外保留，C-12）；接口方法须为抽象或默认方法；载体类实现平台接口时签名须与绑定表一致（沿用 TD-D-110 的口径） |
| E-3 | try_item / catch_handlers | `code_item` 扩展：`tries_size`、`tries`（try_item：start_addr/insn_count/handler_off）、`handlers`（encoded_catch_handler_list）；try 范围不得重叠错乱（校验器断言：try_item 按 start_addr 排序、无重叠、handler_off 指向合法的 handler）；catch 类型须为已绑定异常类型（type_idx 合法）；catch-all handler 的 type_idx 为 `NO_INDEX`（0xffffffff 的 DEX 编码形态，按 DEX 格式规范） |
| E-4 | 多点 debug_info | 第 2 段模板方法只有一个映射点（单行），编码退化为“一个特殊操作码 + `DBG_END_SEQUENCE`”；第 3 段合成方法与覆写方法有多行映射点，状态机按完整规则编码（第 2 段 §2.7 已实现的完整状态机复用：行差 ∈ [-4, +10] 且地址差可表示时发特殊操作码，否则先发 `DBG_ADVANCE_PC` / `DBG_ADVANCE_LINE`；方法入口后发 `DBG_SET_PROLOGUE_END`、出口前发 `DBG_SET_EPILOGUE_BEGIN`；最后发 `DBG_END_SEQUENCE`）；debug_info 项紧密排列（C-12）；行号倒退报 TD-D-112（既有码） |
| E-5 | 多类发射 | 一个 `DexFile` 含多个类（合成持有类、合成内部类、载体类）；class_defs 按类名排序（DEX 格式要求 class_defs 按 class_idx 排序）；跨类的方法/字段引用走同一张 method_ids/field_ids 表（去重规则不变）；类级增量缓存见 §5.5 |
| E-6 | 字段/方法数扩展 | method_ids/field_ids 仍受 65,536 上限约束（上限本身是 DEX 格式的，不可改）；超限时走 §5 的 multidex，不静默截断（S3-N15） |
| E-7 | 字符串与类型扩展 | MUTF-8 编码规则不变（TD-D-106 既有码）；合成方法名含 `$`（`$code$<N>`、`Enclosing$N`）——MUTF-8 里 `$` 为普通 ASCII，无转义问题；类型描述符含 `$` 的内部类名按 JVM 内部名形态（`L包/类$N;`） |

**校验器新增项**（`dex_verify.*`，编号接第 2 段的 118–121 之后，见附录 A 的 TD-D-116/117 关联）：
注解交叉断言（annotation 的 type_idx 合法、method_idx 合法）；
try_item 排序与无重叠断言、handler_off 合法断言、catch 类型合法断言；
载体方法体的异常出口断言（回调方法内不许漏异常出境，§3.5）；
多类 class_defs 排序断言；合成方法命名形态断言（`$code$<N>` / `Enclosing$N`）。
校验器仍分两层：发射器自验（TD-D-114）与独立校验（TD-D-115），
独立校验与发射器零共用代码（第 0 段的教训：共用错表会错认同一处，D-INT-30）。

### 4.2 载体模板扩展（S3-N12）

第 2 段的 `carrier_templates.*` 只含两个类（`TieDirectActivity`、`TieDirectReceiver`）；
模板表是数据（加一个类只加表行，不改发射器）——本阶段新增 5 类（6 个模板行，
TTS 占两行），模板表仍是数据：

| # | 载体类 | 父类/接口 | 职责 | 接入的事件 |
|---|---|---|---|---|
| 1 | `TieDirectWebViewClient` | `android.webkit.WebViewClient` | WebView 页面回调：`onPageFinished`、`onReceivedError`、`shouldOverrideUrlLoading` | `#网页加载完毕`、`#网页加载失败`（新事件，§7.1） |
| 2 | `TieDirectWebChromeClient` | `android.webkit.WebChromeClient` | WebView Chrome 回调：`onProgressChanged`、`onJsAlert`/`onJsConfirm`（只转事件，不替用户弹框——弹框形态由用户代码决定） | `#网页加载进度`、`#网页脚本弹窗`（新事件，§7.1） |
| 3 | `TieDirectTtsInitListener` | `android.speech.tts.TextToSpeech$OnInitListener` | TTS 初始化回调 `onInit(status)` | `#语音合成就绪`（新事件，§7.1） |
| 4 | `TieDirectTtsProgressListener` | `android.speech.tts.UtteranceProgressListener` | TTS 朗读回调 `onStart/onDone/onError`（按 utteranceId） | `#语音朗读开始`、`#语音朗读完成`、`#语音朗读失败`（新事件，§7.1） |
| 5 | `TieDirectOverlayListener` | 悬浮窗触摸监听器（`android.view.View$OnTouchListener`，挂在悬浮窗的根 View 上） | 悬浮窗触摸/拖动回调 `onTouch`（ACTION_DOWN/MOVE/UP） | `#悬浮窗触摸`（新事件，§7.1） |
| 6 | `TieDirectJsInterface` | 用户 JS 接口类（见 §4.3） | `@JavascriptInterface` 方法的执行载体 | JS 调用的方法本身（非事件形态——JS 调方法是同步调用，返回值沿 JNI 回 JS） |

**模板生成规则**：每个模板类的方法体为固定形态的转发代码（调 native 方法 →
事件分发器，沿用第 2 段 §1.2.2 的注册表键 `(handle, class_name, event_no)` →
`fn_ptr` 与 `(handle, args_ptr)` 调用约定，S2-N26 不变）；
模板方法的 Dalvik 字节码由发射器按模板表生成（不手写字节码——手写字节码是
D-INT-38 的教训来源，模板方法体须经套件逐字节对照）；
每个模板类的方法签名须与绑定表一致（TD-D-110 的口径沿用；
平台方法签名缺失报 BND-134，沿用 S2-N32 的发现顺序与 BND-133/134）。
**取舍**：WebViewClient/WebChromeClient、TTS 双监听器、悬浮窗监听器、JS 接口类
全部进第 3 段（总纲 §8.1 明写）；悬浮窗的完整组件模型（创建/布局/拖动/权限申请
`SYSTEM_ALERT_WINDOW` 的用户 API）不进第 3 段——悬浮窗的创建与权限走
`@附加清单` + 绑定声明调用 `WindowManager.addView`，本阶段只做监听器
（触摸回调）与事件分发；悬浮窗组件模型的用户 API 是第 4 段以后（标准库迁移时定）。

### 4.3 JS 接口类（S3-N13）

- 用户侧写一个结绳类（或绑定声明）作 JS 接口，方法须显式标注 `@JavascriptInterface`
  （结绳侧的标注形态为方法前的 `@JavascriptInterface` 注解——新注解形态，
  W5 定词法细节；无标注的方法不暴露给 JS——ART/WebView 的安全规则：
  未标注的方法 JS 调不到，编译器不得静默给全部方法加标注）。
- 编译器为该类生成 DEX 载体形态：方法上发射 `RuntimeVisibleAnnotations`
  （E-1），注解类型为 `Landroid/webkit/JavascriptInterface;`；
  方法体为转发代码（JS 调用 → native 方法 → 结绳方法体；返回值沿 JNI 回 JS——
  返回值类型只许 Java 基本类型、String、void（WebView 的 `addJavascriptInterface`
  约束：JS 只能调返回基本类型/String/void 的方法，对象返回值不支持——
  对象返回值报 TD-D-116，附 WebView 约束的诊断）。
- 实例由运行时持有全局引用防 GC（沿用第 2 段 §3.5 的 `.bss` 全局引用形态；
  注销时机：Activity 销毁时删全局引用，与接收器注销同一钩子，C-8）。
- `addJavascriptInterface` 的调用本身走绑定声明（用户代码调
  `WebView.addJavascriptInterface(对象, 名字)`，绑定表里须有该方法签名，
  否则报 BND-134）；编译器不替用户调 `addJavascriptInterface`。
- JS 接口方法的调用线程：WebView 的 JS 线程（非主线程）——方法体内不得直接碰 UI
  （须切主线程，诊断不警告——JS 线程约束由用户代码自担，设计文档须写明，
  演示工程 webview-demo 的 JS 桥方法只做纯计算 + 事件转发，不碰 UI）。

### 4.4 native 方法注册的推广（S3-N14）

- 新增 native 方法（WebView/TTS/悬浮窗/JS 接口的转发方法、合成方法的调用入口）
  一律显式 `RegisterNatives`（C-5 的规则推广到全部新增方法）；
  注册点仍是 `td_input_init` 里的 `td_register_carrier_natives()`（D-INT-45 的位置），
  注册表须与载体模板同步维护（第 2 段 §2.3 的代价现在必须付——模板表新增 5 类，
  注册表不同步即第十二次重验的 `UnsatisfiedLinkError` 重演）。
- 探查按 access_flags 分 static/instance（C-6 的教训写死）：
  静态方法用 `GetStaticMethodID`（槽位 113），实例方法用 `GetMethodID`；
  探查 miss 时先打异常原文再清（C-2），再记 `not declared, skipped` 日志
  （第十三次重验的教训：探针 miss 时必须打日志，不得静默跳过）。
- 静态导出符号保留（`Java_*` 仍导出，供 `nm -D` 核对——第 1 阶段 §4.6 的形态保留，
  但 ART 不走静态解析，导出只是可观测性，不作注册依据）。
- `JNI_OnLoad` 不做注册（C-1：从不跑）；`td_jni_init_cache()` 的调用点仍是
  `td_input_init`（C-1），新增的缓存项（WebView/TTS/悬浮窗的类与方法 ID）
  在 `td_jni_init_cache()` 里填充，填充失败即 `td_panic`（S2-N33 的口径）。

---

## §5 multidex

### 5.1 基线与原则

- dex 版本基线仍 038（S3-N18，P2-1 已定，不改）；multidex 不改变 dex 版本。
- minSdk 26 → API ≥ 21，ART 原生支持加载多个 DEX，无需 multidex 库
  （总纲 §5.7 已定；API ≤ 20 的 `MultiDex.install` 路径不走）。
- 一期策略的收尾：总纲 §5.7“一期策略：先做单 DEX + 引用计数器；
  multidex 分包放第 3 阶段”——计数器已在第 2 段落地（TD-D-102/103，§2.4），
  本阶段做分包。
- 原则：分包是确定性过程（同一输入两次构建产出逐字节相同的 APK 集合——
  第 1 阶段 §6.5 的确定性构建哲学延续到多 dex）；分包结果打 --verbose
  （总纲 §5.7 的要求）；超限时不静默截断（第 2 段 §2.4 的口径延续）。

### 5.2 触发条件与 TD-D-102/103 的语义变更（S3-N15）

- 触发：方法引用数或字段引用数任一超 65,536 即分包（TD-D-102/103 从“报错”
  改为“触发分包并记 --verbose 行”）；未超限时仍只产 `classes.dex` 一个文件
  （单 DEX 先行不变——第 2 段的演示工程方法引用 < 100，不触发分包）。
- 仍报错的情形（新码，附录 A）：TD-D-118（主 dex 装不下启动类——
  启动路径类 + 全部载体类自身的方法/字段引用已超 65,536，分包无解，
  报错附最大的引用来源）；TD-D-119（单类自身引用超限——
  某个类的 method_ids/field_ids 需求自身超 65,536，分包无法拆散一个类，
  报错附该类名与计数）。
- `--no-multidex` 逃生口（S3-N29）：超限仍报 TD-D-102/103（第 2 段口径），
  不分包；供“分包行为可疑时回退单 DEX 报错”的诊断用。
- 计数口径不变：`method_ref_count` = method_ids 条数，`field_ref_count` = field_ids 条数
  （第 2 段 §2.4 的定义）；分包后每 dex 各自计数，各自 < 65,536（校验器断言）。

### 5.3 分包算法与主 dex 内容（S3-N16）

**分包算法**：引用图贪心（推荐，见 P3-5；备选包名前缀）。

| 步骤 | 规则 |
|---|---|
| 1. 建图 | 全量类为节点，类间引用（方法调用、字段访问、继承、接口实现）为边；边权为引用数 |
| 2. 定主 dex | 主 dex 固定包含：应用启动路径类（主 Activity 类 + 其直接引用的启动期类，沿引用图从主 Activity 出发一跳可达的类——“一跳”的界定由 W7 定，须写进实现注释）+ 全部回调载体类（第 2 段两类 + 本阶段新增 5 类 + 合成持有类中启动期可达者）+ 合成内部类中启动期可达者；其余类进入待分包池 |
| 3. 装箱 | 待分包池按引用图贪心装箱：每次取与已装箱类引用最强的类装入当前 dex，当前 dex 的方法/字段引用任一近 65,536 即封箱开新 dex；装箱顺序确定性（按类名排序后贪心，不依赖哈希迭代顺序——确定性构建的要求） |
| 4. 校验 | 每 dex 各自计数 < 65,536；主 dex 含全部启动类（校验器断言：主 dex 缺启动类即报错 TD-D-118）；无类跨 dex 重复（校验器断言：同一类出现在两个 dex 即报错 TD-D-120）；从 dex 只含非启动类 |
| 5. 输出 | `classes.dex`（主）+ `classes2.dex`、`classes3.dex`……（从，按装箱顺序编号）；分包结果打 --verbose（每 dex 的类数/方法引用数/字段引用数 + 主 dex 清单） |

**主 dex 必须含什么的兜底**：总纲 §5.7 写“若启动期需要的类不在主 DEX 中，
应用以 `java.lang.NoClassDefFoundError` 崩溃”；对反射、JNI 调用 Java 方法等
不透明路径可能漏判——漏判时用 keep 规则手动指定（见 §5.4 的 `--multidex-keep`，
P3-6）；分包算法的“一跳可达”界定若被真机证伪（启动崩溃 `NoClassDefFoundError`），
则扩大为“启动路径闭包”（沿引用图从主 Activity 出发全闭包），
该扩大是算法参数调整，不改分包框架（W7 的真机门禁须覆盖该情形，§10 V12）。

### 5.4 打包接线与 keep 规则

- ZIP 顺序（第 1 阶段 §6.5 的定序扩展）：`AndroidManifest.xml` → `res/…`（§6.3）→
  `assets/…` → `lib/<abi>/lib*.so`（按 so 名字典序）→ `classes.dex` →
  `classes2.dex`、`classes3.dex`……（按编号顺序，紧跟主 dex）→ `META-INF/…`。
  从 dex 的压缩方法与主 dex 一致（DEFLATED，压缩级别 6——沿用第 1 阶段 §6.5 的定值；
  `.so` 仍 STORED 不压缩）。
- ZIP 对齐：每个 dex 条目 4 字节对齐（PKG-446 的口径扩展到全部 dex 条目；
  第 2 段 PKG-446 只覆盖 `classes.dex`）。
- keep 规则（P3-6，推荐“自动 + 用户 keep 文件结合”）：
  编译器自动 keep（启动路径类 + 全部载体类 + 反射/JNI 触达类——
  触达类由绑定表与 JNI 调用点静态算出）；用户 keep 文件（`--multidex-keep <文件>`，
  multiDexKeepProguard 形态的 `-keep` 规则子集——只支持 `-keep class <类名>` 一行一类，
  其余 ProGuard 语法报 CLI-303；W7 定 keep 文件的完整语法边界）；
  用户 keep 的类强制进主 dex（即使引用图未将其划入主 dex）。
- 加载顺序：ART 按 dex 文件名顺序加载（`classes.dex` → `classes2.dex` → ……）；
  编译器不干预加载顺序（ART 原生支持，minSdk 26 无需 multidex 库）；
  安装器对多 dex 无额外要求（v2/v3 签名覆盖全部 dex 条目，§7.4）。

### 5.5 DEX 类级增量缓存（S3-N17）

总纲 §8.1 第 3 段交付明写“DEX 类级增量缓存”。与绑定表缓存（第 4 段，
第 1 阶段 §11 #24 已定第 4 阶段再接内容哈希缓存）是两张表，不得混淆：

| 方面 | DEX 类级增量缓存（本阶段） | 绑定表缓存（第 4 段，不做） |
|---|---|---|
| 缓存对象 | 已发射的单个类的 code_item 字节（类级） | 绑定表（包级，全部依赖包的类/方法签名表） |
| 键 | 类内容哈希（类名 + 方法体 IR 哈希 + 字段表哈希）+ 编译器版本号 + dex 版本基线（038） | 全部依赖包的 (包路径, 包文件 SHA-256, 不打包标志, 排除表) 列表哈希 + 编译器版本 + maxClassMajor |
| 命中 | 复用上次的 code_item 字节，不重发射该类 | （第 4 段） |
| 失效 | 存疑即重编（第 1 阶段 §2.4 第 6 条的缓存哲学）；版本号变化即失效；键不匹配即失效 | （第 4 段） |
| 位置 | `.tie/dex-cache/`（不入库，沿用 `.tie/` 不入库的政策） | （第 4 段定） |

- 缓存粒度是类，不是 dex：分包后每 dex 的类仍各自按类缓存；缓存命中不改变分包结果
  （分包按引用图算，与缓存无关——缓存只省发射时间，不省分包计算）。
- 缓存损坏（blob 读不出、哈希不符）即回退全量发射并记警告（不报错、不静默用坏缓存；
  警告码 TD-D-116 的子形态，见附录 A）。
- 增量缓存的命中率须在 --verbose 里打印（`dex-cache: hit=<n>/total=<n>`），
  供第 4 段的增量/并行工作对照基线。

---

## §6 资源/R 管线

### 6.1 形态：预编译资源（S3-N19）

- 本阶段做**预编译资源形态**（总纲 §8.1 的定语）：AAR 的 `res/` 按原样打包、
  ID 按 R.txt 重编号；不做布局 XML → 二进制 XML、PNG 处理这类资源编译
  （P3-1，推荐不进第 3 段）。
- 理由（写进设计，供 P3-1 点选时参考）：(1) 总纲 §8.1 第 3 段交付明写“预编译资源形态”，
  资源编译是 §8.3 开放问题第 1 条的“后期需要，另立设计”；(2) AAR 的 `res/` 已是
  编译形态（库构建时 aapt 已编译），原样打包 + 重编号即满足 AAR 资源可用；
  用户自写 res/ XML 在 TieDirect 工程里不存在（`tiecc new` 模板不建 `res/`，
  用户资源一律来自 AAR 依赖）；(3) aapt2 子进程形态（build-tools r34 的 aapt2 已在机上，
  `~/workspace/aster-tiecode-plugin/tools/android-14/aapt2`）与编译器内最小二进制 XML 发射
  都是独立工作量，塞进第 3 段会挤占 @code A 与 multidex 的验收。
- 第 1 阶段的旧决定收尾：第 1 阶段设计称“AAR `/res/`：第 1 阶段不读、不复制……
  第 3 阶段资源管线落地时再把 `res/` 纳入（读表 → 编译 → 打包 → 重编号，一次做全）”——
  本阶段把 `res/` 纳入；其中“编译”一步在预编译形态下退化为“校验 res/ 条目形态
  （二进制 XML 即原样过，源码形态 XML 即报错 PKG-451——AAR 的 res/ 不应含源码形态 XML，
  含即说明该 AAR 非标准产物）”，不做源码 XML 到二进制 XML 的转换。
- W0 探针：aapt2 在本机构建链上是否可调用、输出是否确定（`aapt2 compile`/`link` 各跑一例，
  只探针、不接线——为 P3-1 的“以后做”留证据；若 aapt2 在本机不可用，P3-1 的 (a) 选项
  在以后也须先修工具链）。

### 6.2 资源表与 ID 分配（S3-N20、S3-N21）

- **读表**：R.txt 读表沿用第 1/2 段已落地的形态（Chromium 正则
  `(int(?:\[\])?) (\w+) (\w+) (.+)$`，第 0 段实测 15,114 行符合率 100%；
  格式不符即报错 BND-135（新码，须全仓核对空闲）——不猜格式，总纲 §4.4 已定）。
  读表范围从“只读 R.txt”扩展为“读 R.txt + 枚举 `res/` 条目”：
  `res/` 条目与 R.txt 行须一一对应（R.txt 有行而 `res/` 无条目、或反之，
  均报 PKG-451——AAR 自身不一致，编译器不猜）。
- **ID 分配**：AAR 里的 R.txt 值是库编译时的占位 ID，打包期统一编号
  （总纲 §4.4）；冲突规则：app 优先、依赖列表靠前者优先（官方文档确认的规则，
  总纲 §4.4 已引）；每个库有自己的 R 类（同名资源在不同库的 R 类里各有一份，
  最终 ID 按 app/依赖优先级取胜者的值）；两个后端消费同一张资源表
  （原生后端取整数常量，DEX 后端取 R 类字段引用——总纲 §4.4 的原句）。
- **资源引用语法（S3-N21）**：用户代码写 `R.<类型>.<名>`（第 1 阶段已预告该形态）；
  语义分析查资源表，不存在报 TD-F-506（附可用类型列表）；
  `R` 为编译器内置资源命名空间（不是类、不是包——`R` 作普通标识符定义即报
  TD-F-506 的“R 是保留的资源命名空间”形态，不静默遮挡）；
  资源类型限定为 R.txt 里出现的类型（string/layout/drawable/id/color/dimen/style 等，
  以实测的 R.txt 类型集合为准，W8 核实后定稿类型白名单）；
  数组形态 `int[]`（R.txt 的 `int[]` 行）引用为 `R.<类型>.<名>[下标]`（下标须为常量，
  非常量下标报 TD-F-506）。
- **R 类生成**：DEX 后端为每个库生成 R 类（`R$<类型>` 内部类形态，
  字段为 `public static final int`，值为最终 ID）；R 类字段引用走 field_ids
  （计入 §5.2 的字段引用计数——资源多的工程可能因此触发 multidex，
  这是预期行为，不是 bug）；原生后端把 `R.<类型>.<名>` 降为整数常量
  （编译期常量，不走 JNI 取字段）。

### 6.3 打包接线

- ZIP 顺序：`AndroidManifest.xml` → `res/…`（本阶段新增，按 `res/` 内路径字典序）→
  `assets/…` → `lib/<abi>/lib*.so` → `classes.dex` → `classes2.dex`…… →
  `META-INF/…`（第 1 阶段 §6.5 的定序扩展，§5.4 的多 dex 顺序与此一致）。
- `res/` 条目压缩方法：DEFLATED，压缩级别 6（与 `AndroidManifest.xml` 一致）；
  时间戳固定 1980-01-01 00:00:00 UTC（第 1 阶段 §6.5 的确定性构建规则）；
  `res/` 条目名须为 ASCII（非 ASCII 资源文件名报 PKG-451——
  C-15 的教训推广：安装器对非 ASCII 条目名的处理不可信，资源文件名只许 ASCII）。
- `不打包=真` 的依赖：类绑定可见，但 DEX/原生后端不引用其类，打包时不含其
  `classes.jar` 与资源（总纲 §4.4 已定）；若用户代码在运行时触达该依赖的类，
  链接期即报错（总纲 §4.4 的原句，不在运行时才炸）——资源同理：
  引用了 `不打包` 依赖的资源即报 TD-F-506（编译期错误）。
- verify-apk 扩展：V-S7（DEX）之外新增资源检查项（V-S8：`res/` 条目与 R.txt 一一对应 +
  最终 ID 无冲突 + R 类字段存在；映射表见 §8.2）。

---

## §7 运行时收尾：事件 / 输入 / Manifest / 签名

### 7.1 输入泵与按键/触摸分发（S3-N26）

- 第 2 段的输入泵只处理 BACK 键退出（D-INT-26），其余按键与触摸一律
  `finishEvent(handled=0)`（S2-N24）；本阶段把输入泵与按键/触摸分发整体做实：
  wrapper 接线代码（第 1 阶段形态）+ `td_runtime.c` 的输入泵三函数
  （第 2 段 §5.2 的备选方案原话“输入泵与按键/触摸分发整体移入第 3 段”）。
- 分发规则：KEY 事件（除 BACK 外）与 MOTION 事件（触摸点按：ACTION_DOWN/MOVE/UP）
  分发到 `#事件`（事件模型沿用第 2 段 §1.2.2 的注册表键
  `(handle, class_name, event_no)` → `fn_ptr` 与 `(handle, args_ptr)` 调用约定，
  S2-N26 不变）；BACK 键退出不变（D-INT-26，V6 的形态不变）；
  按钮点击事件进第 3 段（第 2 段 §8.1 注记“按钮点击事件是第 3 段触摸分发的范围”）；
  手势（滑动/长按/多指）见 P3-7（推荐留第 4 段以后）。
- 新事件（事件号由实现组按第 1 阶段的事件编号规则分配，须全仓核对空闲）：
  `#按键按下`、`#按键抬起`、`#触摸按下`、`#触摸移动`、`#触摸抬起`、
  `#网页加载完毕`、`#网页加载失败`、`#网页加载进度`、`#网页脚本弹窗`、
  `#语音合成就绪`、`#语音朗读开始`、`#语音朗读完成`、`#语音朗读失败`、
  `#悬浮窗触摸`。事件参数结构体按事件专属形态定义（S2-N26 的 `args_ptr` 指向
  事件专属结构体——每事件的参数表由 W6 定，须写进实现注释与演示工程）。
- 事件订阅：新事件的自动订阅清单沿用 P2-5 的规则（窗口、组件容器、自定义组件
  三类自动插入 `订阅事件()`，其余须显式写 `订阅事件()`，否则事件块不生效且报
  TD-F-311——第 1 阶段 §11 第 20 条的提案先行形态不变）。
- 输入泵的线程规则：输入事件回调跑在主线程（第 2 段的实测结论：全部 TieDirect 行
  都在 TID = PID，D-INT-43 的证伪结论）；事件块执行不跨线程，不引入调度器
  （调度器是第 4 段协程的事）。

### 7.2 `启动活动并等待返回` 与 Extras（S3-N25、S3-N24）

- 用户 API：`启动活动并等待返回(意图: Intent, 请求码: 整数)`——
  意图为绑定声明的 `android.content.Intent` 对象（构造走绑定声明，
  编译器不另设意图构造语法）；请求码由编译器按调用点确定性分配
  （沿用 S2-N22 的 16 位规则：0–65535，同一调用点多次申请复用同一码；
  用户显式传请求码时须在 16 位内，否则报 TD-F-5xx）。
- 结果事件：`#获得返回数据(请求码, 结果码, 数据)`（第 2 段 §3.1 的映射表已定
  `onActivityResult → #获得返回数据`，载体已发；本阶段做实真机触发——
  第 2 段 W12 的遗留项第 8 条，§10 V15 验收）。
- Extras/Bundle（S3-N24）：`onReceive`/`onActivityResult` 可取 extras；
  Bundle 读值走绑定声明（`Intent.getStringExtra/getIntExtra/getBooleanExtra` 等，
  签名须在绑定表里可查，否则报 BND-134）；第 2 段“Extras 忽略并在 logcat 记一行
  debug 级日志”（第 2 段 §3.3 的 S2-N19）退役——第 3 段起 extras 正常取，
  取不到的 extra（key 不存在）按 Java 语义返回 null/默认值，不报错；
  Bundle 的写值（`putExtra`）同样走绑定声明，不另设语法。
- 结果码：`RESULT_OK`/`RESULT_CANCELED` 等常量走绑定声明（`Activity.RESULT_OK`），
  编译器不硬编码常量值（绑定表为准）。

### 7.3 静态 `<receiver>` 与接收器收尾（S3-N22、S3-N23）

- 静态 `<receiver>`（S3-N22）：`@附加清单` 写 receiver 节点即生成静态声明；
  `android:exported` 与 `intent-filter` 必填，缺一报 MFT-345（新码）；
  MFT-301 的“静态 receiver 第 3 阶段交付，请用 `注册广播接收器()` 动态注册”
  报错移除（第 2 段 §3.5 的临时报错退役）；静态 receiver 的类须为
  `TieDirectReceiver` 或其子类（编译器生成的接收器类——用户自写接收器类
  的形态是第 4 段标准库迁移的事，本阶段静态 receiver 只挂编译器生成的类）；
  静态 receiver 的 `onReceive` 走同一事件分发（`#获得广播`，第 2 段 §3.1 的映射表不变）；
  静态 receiver 与动态注册的同一动作同时存在时，两路都会收到广播
  （Android 语义，不去重——设计文档须写明，演示工程须覆盖该情形的日志形态）。
- 多动作接收器（S3-N23）：`注册广播接收器(动作1, 动作2, ...)` 多动作
  （第 2 段只支持一个接收器实例、重复注册同一动作即返回假——第 2 段 §3.5 的限制
  在本阶段解除：同一接收器实例可挂多个动作，不同动作的 `onReceive` 按 action 分发）；
  动态注册仍优先 3-arg + `RECEIVER_EXPORTED`，API 34 以下回退 2-arg（C-7 不变）。
- 用户注销 API（S3-N23）：新增 `注销广播接收器(动作)` 用户 API；
  注销不存在的动作返回假并记 logcat（不报错、不崩溃——沿用 S2-N27 的
  “查不到注册项返回 0 并记 logcat 警告”的哲学）；
  运行时销毁时仍自动注销全部（C-8 不变——用户 API 的注销与运行时自动注销
  是两回事，不得互相替代）。
- 接收器实例持有：仍走 `.bss` 全局引用防 GC（第 2 段 §3.5 的形态）；
  多动作不增加实例数（一个接收器实例挂多个动作）。

### 7.4 v2/v3 签名验签（S3-N27）

- P2-7 的收尾：第 2 段只做 v1 RSA 验签（PKG-449）+ v2/v3 内容摘要对照；
  第 3 段做 v2/v3 的签名字节验签：解析 APK Signing Block 的 v2/v3 块、
  取 `signed_data`、用证书公钥（RSA）验签，失败启用 PKG-447（第 2 段附录 A.5 预留码，
  第 3 段启用；第 2 段不触发）。
- v3 轮换信息不启用（第 1 阶段 §11 #31 已定）；签名算法只 RSA（第 1 阶段 §11 #30 已定）；
  v2/v3 验签只验签名本身，不验安装器才验的项（如证书链有效期——安装器的职责，
  verify-apk 不越俎代庖）。
- `--no-sign` 语义不变（S2-N29：跳过 v1+v2+v3 全部签名；verify-apk 的签名三项记
  `skip(未签名)`；`build-apk` 打警告行；无签名 APK 装不上是预期行为）。
- 验签失败的 APK 不得继续走“安装”路径（fail-closed——verify-apk 报 PKG-447 即停，
  不产“验签失败但可装”的中间态）；篡改包的负向用例进套件（§10 V18）。

---

## §8 CLI 与诊断

### 8.1 CLI 新增（S3-N29）

| 选项 | 语义 |
|---|---|
| `--multidex-keep <文件>` | keep 规则文件（§5.4）；文件不存在报 CLI-303；规则语法只支持 `-keep class <类名>` 一行一类，其余 ProGuard 语法报 CLI-303 |
| `--no-multidex` | 超限仍报 TD-D-102/103（第 2 段口径），不分包（逃生口，§5.2） |
| `--multidex-keep` 与 `--no-multidex` 同用 | 冲突，报 CLI-304（keep 文件在不分包时无意义） |

其余 CLI 形态不变（第 1 阶段 §7 的命令总表与退出码；第 2 阶段 §7 的增量）。
`--verbose` 新增行：dex 分包行（每 dex 的类数/方法引用数/字段引用数 + 主 dex 清单，
§5.3）、资源重编号行（每库的 R.txt 行数/重编号后 ID 范围，§6.2）、
DEX 类级增量缓存行（`dex-cache: hit=<n>/total=<n>`，§5.5）、
`dex: methods=<n>/65536 fields=<n>/65536` 的第 2 段行保留（分包后改为每 dex 一行）。

### 8.2 verify-apk 映射扩展（第 2 段 §7.5 的延续）

| 检查项 | 内容 | 失败码 |
|---|---|---|
| V-S7（扩展） | DEX 结构自验 + `hasCode` 一致 + 载体类存在 + 引用计数 < 65,536（第 2 段形态）→ 扩展为：每 dex 各自计数 < 65,536 + 主 dex 含启动类 + 无类跨 dex 重复 + 合成方法/内部类命名形态 | PKG-44x（既有）/ TD-D-118/119/120（新增） |
| V-S8（新增） | 资源：`res/` 条目与 R.txt 一一对应 + 最终 ID 无冲突 + R 类字段存在 | PKG-451 |
| V-S2/V-S3（扩展） | v2/v3 签名验签（§7.4）：v2/v3 块存在且 signed_data 验签通过 | PKG-447（启用） |

CLI 的 `cmd_verify_apk.cpp` 仍为薄 wrapper（第 2 段 §7.5 的形态不变，
只负责读文件、调 `verify_apk_file()`、打印各项）。

---

## §9 工作量拆分（W0–W13）

每步有可验交付物；每步交付后停下等用户点头的仍是“阶段交付后”等用户点头——
W 步之间不停（第 2 阶段 §9 的同一节奏）。W0 为开工门禁（探针），不过则停下修假设。

| # | 工作 | 前置 | 可验交付物 |
|---|---|---|---|
| W0 | 门禁探针：aapt2 可调用性（`aapt2 compile`/`link` 各一例，只探针不接线）；99 处匿名类与 270 处 try-catch 的形态分布统计（单方法接口 vs 多方法、捕获情况、finally 出现次数）；49 处跨语句片段复核；生命周期方法清单核实（android.jar 的 Activity 方法表） | 无（开工第一步） | 探针报告（数字 + P3-3/P3-4 的定稿依据）；不过则停下修假设，不开 W1 |
| W1 | Java 子集前端骨架：`code_a.*` 解析器（表达式/语句/声明）+ B 套件迁移为 A 黄金测试 + TD-F-504 口径修订（§3.8） | W0 通过；P3-2 已定 | 解析器套件；B 接受的形态 A 全接受（迁移清单逐例对照）；TD-F-504 新文案 |
| W2 | try-catch-finally 降法：IR 形态 + DEX try_item/catch_handlers + 异常转错误码（映射表 `@异常映射` 声明 + `#错误` 引用）+ 原生侧 JNI 边界捕获 | W1 | try-catch 套件（含 270 处的抽样形态）；校验器 try 断言 |
| W3 | 匿名类/lambda → 合成内部类 + 捕获提升 + 生命周期覆写接线（载体 Activity 子类方法体） | W1 | 匿名类/lambda 套件；46 处生命周期块形态的黄金测试（只学形态） |
| W4 | @code 合成方法与两后端接线：持有类 `$Code` + `$code$<N>` + #引用点→参数 + 原生侧 JNI 调用 + DEX 侧直接发射 | W2、W3 | 端到端 @code A 程序（主机套件 + 问候形态的真机前置验证） |
| W5 | DEX 扩展：发射器 E-1–E-7 + 校验器新增项 + 载体模板 5 类 + JS 接口类（注解发射）+ RegisterNatives 扩展 | W4 | 发射器套件（注解/try/多类逐字节对照）；模板方法体逐字节对照 |
| W6 | 事件与运行时：输入泵（按键/触摸分发）+ 新事件 13 个 + `启动活动并等待返回` + Extras/Bundle + 多动作接收器与用户注销 + 第 1 阶段设计 JNI_OnLoad 前提复核（S3-N28） | W5 | 输入泵套件；事件分发套件；第 1 阶段设计订正清单 |
| W7 | multidex：引用图分包 + 主 dex keep（自动 + `--multidex-keep`）+ DexFileSet + ZIP 多 dex 顺序 + verify-apk V-S7 扩展 + TD-D-102/103 语义变更 | W5 | 分包套件（含超限构造用例）；分包结果 --verbose 行 |
| W8 | 资源/R 管线：`res/` 纳入 + ID 重编号 + R 类生成 + 资源引用语法 + verify-apk V-S8 | W5 | 资源套件（R.txt 15,114 行对照 + 重编号对照）；资源引用黄金 |
| W9 | Manifest 收尾：静态 `<receiver>` + MFT-301 移除 + 组件模型补齐 + MFT-345 | W6、W8 | Manifest 套件；静态 receiver 黄金 |
| W10 | v2/v3 签名验签（PKG-447 启用）+ 演示工程（webview-demo、tts-demo、overlay-demo，形态见 P3-8）+ CLI（`--multidex-keep`/`--no-multidex`） | W6–W9 | 三个演示 APK（三重验证全过）；篡改包负向用例 |
| W11 | 套件补齐：新增 ≥120 例、全量复验（目标全量 ≥2521 例，以 W11 收尾数为准）；黄金测试与真机门禁归属复核 | W10 | 全量套件数 + 0 失败 + 0 警告 |
| W12 | 真机验收 V8–V19（§10，须用户在真机上执行） | W11 | 真机结论（逐项可判，见 §10） |
| W13 | 文档订正（附录 B 的差异登记逐项核对进设计稿；总纲修订由用户点头后另行做；实施后与设计稿的偏差登记见附录 D）+ 合入 main（用户 2026-12-05 20:34 已批；远端 origin `https://github.com/inaniby/TieDirect`，用户 2026-12-05 15:26 建库授权；推送走 Git Data API 的 gh_push.py，推完用 gh_api.py 独立核对远端 ref） | W12 通过 | 合入记录（仿第 2 阶段 W13 的形态：合并提交 + main 上全量复验 + APK 逐字节比对；见 STAGE3-REPORT.md 末尾合入记录一节） |

**返工风险**：W2/W3 的降法若被真机证伪（合成方法调用链、异常出口），
返工点在 §3.4–§3.6 的降法表，不动 §3.2 的子集边界；
W7 的“一跳可达”若被真机证伪（启动 `NoClassDefFoundError`），
返工点在 §5.3 的步骤 2（扩大为启动路径闭包），不改分包框架；
W0 的分布统计若推翻 P3-3/P3-4 的推荐（监听器形态非主流、finally 占多数），
则 P3-3/P3-4 回用户重定，W3/W2 的对应部分顺延。

---

## §10 验收（真机 V8–V19，仿第 2 段 V1–V7 的写法，逐条可判）

判定方式：V8–V19 由执行者（边聊）在真机日志里核实；V8（WebView 加载）与 V11（悬浮窗显示）
由用户拍截图确认。**V8–V19 全过且 V1–V7 不回归才算第 3 阶段通过**；任一失败即未通过，
不以“主机全绿”代替。`#获得返回数据` 的真机触发（第 2 段遗留）在 V15 闭合。

| # | 项 | 判定（真机 NX789J / SDK 36） |
|---|---|---|
| V8 | WebView 加载 | webview-demo 真机打开，WebView 加载页面成功（logcat 有 `#网页加载完毕` 行；用户截图可见页面内容——第 1 阶段问候退化以来首次屏幕可见内容） |
| V9 | JS 桥 | 页面 JS 调 `@JavascriptInterface` 方法，结绳侧收到调用并回值（logcat 有 JS 桥调用行与返回值行；无标注的方法 JS 调不到——负向用例：调未标注方法无反应且无崩溃） |
| V10 | TTS | tts-demo 真机：`#语音合成就绪` 出现 → 朗读开始 → `#语音朗读完成` 出现，无崩溃；朗读失败时 `#语音朗读失败` 出现（负向用例可用无效 utteranceId 触发） |
| V11 | 悬浮窗 | overlay-demo 真机：悬浮窗显示（用户截图可见）+ 触摸悬浮窗出现 `#悬浮窗触摸` 行，无崩溃 |
| V12 | multidex | 方法引用数超 65,536 的构造工程分包后安装运行（`adb install` 成功，主 Activity 启动，无 `NoClassDefFoundError`；--verbose 有分包行；从 dex 存在且计数各自 < 65,536） |
| V13 | 资源 | 资源演示（webview-demo 或独立资源用例）：`R.string.<名>` 取值正确（logcat 有取值行，与 AAR 的 R.txt 值一致）；`res/` 条目在 APK 内存在且 ID 无冲突（verify-apk V-S8 通过） |
| V14 | 静态 receiver | 清单声明的静态 receiver 在应用未启动时收到广播（先杀应用进程，再发广播，logcat 有 `#获得广播` 行）；动态注册的同一动作在应用运行时同样收到（两路不去重的形态可判） |
| V15 | 启动活动并等待返回 | `启动活动并等待返回` → 目标 Activity 返回数据 → `#获得返回数据(请求码, 结果码, 数据)` 收到，extras 取值正确，无崩溃（第 2 段遗留闭合） |
| V16 | 按键/触摸分发 | 非 BACK 按键（音量键）与触摸点按分发到 `#事件`（logcat 有 `#按键按下` / `#触摸按下` 行）；按钮点击事件出现；BACK 键仍退出（V6 形态不变） |
| V17 | @code A | 含 try-catch/匿名类/生命周期覆写的 @code 程序真机运行（抽样：第 0 段 890 处口径的形态抽样——try-catch、匿名类、生命周期覆写各至少一例真机过；TD-F-504 的触发口径仍是 A 子集外） |
| V18 | v2/v3 验签 | verify-apk 对 v2/v3 签名验签通过（正常包）；篡改包（改一字节后重打包不重签）报 PKG-447（负向用例）；`--no-sign` 包的签名三项记 `skip(未签名)`（S2-N29 不变） |
| V19 | 回归 | V1–V7 在最终包上仍过（权限演示 APK 54,510 字节 `53295861…` 的形态不回归；新包上至少复验 V3/V4 与 V6/V7——权限路径与接收器路径在第 3 段有改动：RegisterNatives 扩展与多动作接收器） |

**演示工程形态**（P3-8 待拍板，推荐三个独立工程）：
webview-demo（WebView 加载 + JS 桥）、tts-demo（TTS 就绪/朗读回调）、
overlay-demo（悬浮窗显示 + 触摸回调）；权限演示工程 `examples/permission-demo` 不改，
只作 V19 回归锚点；资源演示复用 webview-demo（`R.string` 取值）或独立资源用例——
由 W10 定（不另立演示工程）。

---

## §11 风险与回退

| # | 风险 | 影响面 | 回退 |
|---|---|---|---|
| R1 | Java 子集前端的语义缝合点被真机证伪（数值提升、字符串相等、null 语义在两后端不一致） | §3.2 的缝合表；@code A 的全部用例 | 缝合表逐项收紧（报错代替猜测）；子集边界不动 |
| R2 | 合成方法的 JNI 调用链在真机上断（类加载器找不到持有类、GetStaticMethodID miss、异常残留毒死后续调用） | §3.4；全部 @code A 用例 | 回退到“@code 只走 DEX 侧”（原生侧 @code 报错 TD-F-5xx）；D-INT-42/46 的教训已写进 C-2/C-6 |
| R3 | try-catch 的 DEX 编码被 ART 拒（try_item/handler 形态错） | §3.5、§4.1 E-3 | try-catch 退回 TD-F-504（第 3 段不接，270 处重写）；覆盖率上限回落到 87.7%（第 0 段结论），须报用户重定范围 |
| R4 | 匿名类/lambda 的捕获语义被真机证伪（捕获字段值不对、GC 回收合成内部类实例） | §3.6 | 捕获收紧为“只许捕获 #引用点与 final 局部变量”（写回已禁；再收紧即只许 #引用点） |
| R5 | 主 dex 漏判启动类（`NoClassDefFoundError`） | §5.3 步骤 2 | 扩大为启动路径闭包（§5.3 已写）；再不行则用户 keep 文件兜底（§5.4） |
| R6 | 分包后从 dex 加载顺序错（ART 不按文件名顺序加载） | §5.4 | 查 ART 的加载顺序实测；顺序由编译器在 Manifest 或 dex 命名上显式控制（须另立设计，不在本设计内） |
| R7 | 资源重编号与 AAR 的 R.txt 不一致（`res/` 条目与 R.txt 行对不上） | §6.2 | PKG-451 报错停下（fail-closed，不猜）；该 AAR 标为不支持，须用户换 AAR |
| R8 | v2/v3 验签的 signed_data 解析错（APK Signing Block 形态误判） | §7.4 | v2/v3 验签退回第 2 段形态（摘要对照，PKG-447 不启用）；安装器本身会验签，真机 V1 是门禁（P2-7 的原话） |
| R9 | WebView/TTS/悬浮窗的平台方法签名在 android.jar 里缺失 | §4.2 的模板表 | 缺一行报一个 BND-134（S2-N32 的口径）；该载体类整类跳过并报用户（不静默缺类） |
| R10 | 演示工程三件互相干扰（WebView 与悬浮窗抢焦点、TTS 与音频焦点冲突） | §10 V8–V11 | 演示工程拆分（P3-8 的推荐本就是三个独立工程）；干扰本身不阻塞编译器交付 |

---

## 附录 A：统一诊断码总表（第 3 段新增；第 1/2 阶段附录 A 全文有效）

新码均为**暂定**，须全仓核对空闲后定稿（C-18；BND-131 的教训）。

### A.1 前端（`TD-F-xxx`，新增 5 个）

| 码 | 含义 | 来源 |
|---|---|---|
| TD-F-504（修订） | @code 形态不在方案 A 子集内（文案改 §3.8；口径从“B 子集外”改为“A 子集外”） | §3.8 |
| TD-F-505 | @code 块内单条语句超 A 子集且可定位到行（与 TD-F-504 的拆分与否由 W1 定；若不拆则本码不启用） | §3.8 |
| TD-F-506 | 资源引用不存在（`R.<类型>.<名>` 查资源表无此项；附可用类型列表；`R` 作普通标识符定义；`不打包` 依赖的资源引用） | §6.2 |
| TD-F-507 | 匿名类/lambda 超边界（多方法匿名类、嵌套超一层、捕获变量写回、覆写签名不一致） | §3.6 |
| TD-F-508 | 生命周期覆写错误（方法名不在清单内、签名与父类不一致、重复覆写、非主 Activity 类内覆写） | §3.7 |

### A.2 直接 DEX 后端（`TD-D-xxx`，新增 6 个）

| 码 | 含义 | 来源 |
|---|---|---|
| TD-D-116 | DEX 发射新增能力失败（注解发射失败 / JS 接口方法返回值类型不许 / 缓存损坏回退全量发射的警告形态） | §4.1、§4.3、§5.5 |
| TD-D-117 | 载体方法签名与绑定表不一致（第 3 段新增模板类的方法签名不符；沿用 TD-D-110 的口径） | §4.2 |
| TD-D-118 | 主 dex 装不下启动类（启动路径类 + 全部载体类自身引用已超 65,536，分包无解） | §5.2 |
| TD-D-119 | 单类自身引用超限（某类的 method_ids/field_ids 需求自身超 65,536，分包无法拆散一个类） | §5.2 |
| TD-D-120 | 同一类出现在两个 dex（分包重复） | §5.3 |
| TD-D-121 | 类名冲突（合成持有类 `<包>/<类>$Code` 或合成内部类 `Enclosing$N` 与用户自有类重名，不静默改名） | §3.4、§3.6 |

### A.3 绑定（`BND-xxx`，新增 1 个）

| 码 | 含义 | 来源 |
|---|---|---|
| BND-135 | R.txt 行格式不符（Chromium 正则不匹配；不猜格式） | §6.2 |

### A.4 Manifest（`MFT-xxx`，新增 1 个）

| 码 | 含义 | 来源 |
|---|---|---|
| MFT-345 | 静态 `<receiver>` 缺 `android:exported` 或 `intent-filter` | §7.3 |

### A.5 打包（`PKG-xxx`，启用 1 个 + 新增 2 个）

| 码 | 含义 | 来源 |
|---|---|---|
| PKG-447（启用） | v2/v3 签名验签失败（第 2 段预留，第 3 段启用） | §7.4 |
| PKG-450 | multidex 从 dex 缺失/顺序错（ZIP 内从 dex 条目缺失或编号不连续） | §5.4 |
| PKG-451 | 资源不一致（`res/` 条目与 R.txt 行对不上 / `res/` 含源码形态 XML / 非 ASCII 资源文件名 / 最终 ID 冲突） | §6.1、§6.2、§6.3 |

### A.6 CLI（`CLI-xxx`，新增 2 个）

| 码 | 含义 | 来源 |
|---|---|---|
| CLI-303 | `--multidex-keep` 文件不存在 / keep 规则语法超出 `-keep class <类名>` 子集 | §5.4、§8.1 |
| CLI-304 | `--multidex-keep` 与 `--no-multidex` 同用（冲突） | §8.1 |

---

## 附录 B：与设计文档的差异登记（须同步回设计文档的项）

本设计在细化总纲与第 1/2 阶段设计时，发现以下总纲表述须订正或补充。
**本附录只登记差异，不改总纲原文**；总纲的修订由用户点头后另行做（修订时按本表逐项核对）。

| # | 差异项 | 总纲原文 | 本设计的做法 | 同步动作 |
|---|---|---|---|---|
| B-1 | @code 总数 | 总纲 §3/§8/§9 写 1,014 处 | 订正为 3,005（块式 1,014 + 行内 1,991）；覆盖率分母一律 3,005 | 总纲 §3、§8、§9 的 1,014 改 3,005 |
| B-2 | §3.2 子集边界 | 总纲 §3.2 一期边界：不接受 try/catch/finally、匿名类、lambda | 修订：try-catch-finally 与匿名类/lambda（监听器形态）移入接受；其余不接受项不变 | 总纲 §3.2 补修订后的边界表（§3.2） |
| B-3 | B→A 升级路径 | 总纲 §3.3 称“从 B 升级到 A 要换掉 @code 的整条解析路径（但 IR 的调用节点可以复用）” | 本设计执行：新建 `code_a.*`、删除 `code_b.*`、CodeCall 复用 | 总纲 §3.3 不变；本设计确认执行 |
| B-4 | @code 方法体归属 | 总纲未定 @code 方法体在原生后端的执行形态 | 定：DEX 合成方法 + 原生侧 JNI 调用（§3.4） | 总纲 §3.2 补一笔（合成方法形态） |
| B-5 | 异常通道 | 总纲 §7 称“JNI 边界的 Java 异常由运行时捕获，按映射表转为错误码” | 本设计细化：catch 边界转错误码（`@异常映射` 声明 + `#错误` 引用）+ JNI 边界转任务失败（§3.5） | 总纲 §7 补映射表与 #错误引用的形态 |
| B-6 | 资源编译 | 总纲 §4.4 称“一期只支持预编译资源；布局 XML → 二进制 XML 不在一期做——若后期需要，另立设计”；§8.3 开放问题第 1 条同 | 本设计：预编译资源形态进第 3 段；布局 XML/PNG 编译不进第 3 段（P3-1） | 总纲 §4.4 补“第 3 段仍为预编译资源形态” |
| B-7 | multidex 落地时间 | 总纲 §5.7 称“一期策略：先做单 DEX + 引用计数器；multidex 分包放第 3 阶段” | 计数器第 2 段已落地；分包本阶段做（§5） | 总纲 §5.7 补“分包第 3 段落地” |
| B-8 | 静态 receiver | 总纲 §6.2 称 Manifest 泛化含 receiver，未写静态/动态分工 | 本设计：静态 receiver 第 3 段做实（§7.3）；动态注册第 2 段已做 | 总纲 §6.2 补静态/动态分工 |
| B-9 | 任务形态 API | 总纲 §7.5 称“权限流两种形态并存：第 2 阶段交付事件形态，第 4 阶段在同一载体上加任务形态” | 本设计确认：`启动活动并等待返回` 仍是事件形态（§7.2）；任务形态仍是第 4 段，不提前 | 总纲 §7.5 不变；本设计确认分工 |
| B-10 | DEX 类级增量缓存 | 总纲 §8.1 第 3 段交付含“DEX 类级增量缓存”，未写键与失效规则 | 本设计定：键 = 类内容哈希 + 编译器版本 + dex 基线；存疑即重编（§5.5） | 总纲 §8.1 补缓存键与失效规则 |

---

## 附录 C：来源对照表（终稿章节 ← 来源）

| 终稿章节 | 来源 | 对应章节 |
|---|---|---|
| §0 背景与范围 | 总纲 + 第 2 阶段设计 + 第 2 阶段报告 | 总纲 §8；第 2 阶段 §9.4、§11、附录 B；第 2 阶段报告 W12、D-INT-34–47 |
| §1 目标 | 总纲 §8.1 + 第 2 阶段 §1 | 总纲 §8.1 第 3 阶段行；第 2 阶段 §1 的模块划分 |
| §2 本次新定事项 | 本设计新定 | S3-N1–S3-N30（A 组 10、B 组 8、C 组 8、D 组 4） |
| §3 @code 方案 A | 总纲 §3 + 第 0 段 P0-1 + 第 1 阶段 §2.5 | 总纲 §3.2、§3.3；第 0 段分布表；第 1 阶段 §2.5（B 子集边界）；`src/parser/code_b.cpp` 现状 |
| §4 DEX 扩展 | 总纲 §5 + 第 2 阶段 §2 | 总纲 §5.1–§5.7；第 2 阶段 §2.2（载体模板）、§2.4–§2.7（发射器） |
| §5 multidex | 总纲 §5.7 + 第 2 阶段 §2.4、§2.8 | 总纲 §5.7；第 2 阶段 §2.8（单 DEX 先行） |
| §6 资源/R 管线 | 总纲 §4.4 + 第 1 阶段 §6.5 | 总纲 §4.4；第 1 阶段 §6.5（ZIP 定序、AAR res/ 不读） |
| §7 运行时收尾 | 总纲 §6.1、§6.2、§7.5 + 第 2 阶段 §3、§5 | 总纲 §6.1（事件降法）、§7.5（权限两种形态）；第 2 阶段 §3.5（接收器）、§5（输入泵） |
| §8 CLI 与诊断 | 第 1 阶段 §7 + 第 2 阶段 §7 | 第 1 阶段 §7（命令总表）；第 2 阶段 §7.5（verify-apk 映射） |
| §9 工作量拆分 | 第 1/2 阶段 §9 | 第 2 阶段 §9（W0–W13 的节奏） |
| §10 验收 | 第 2 阶段 §8.3 | 第 2 阶段 §8.3（V1–V7 的写法）；第 2 阶段报告 W12 最终结论 |
| §11 风险与回退 | 第 2 阶段 §9.3 | 第 2 阶段 §9.3（返工风险的写法） |
| 附录 A 诊断码总表 | 第 1/2 阶段附录 A（增量） | TD-F/TD-D/BND/MFT/PKG/CLI 各加新码 |
| 附录 B 差异登记 | 细化时发现 | 总纲 §3、§3.2、§3.3、§4.4、§5.7、§6.2、§7、§7.5、§8.1 |
| 附录 C 来源对照表 | 本表 | — |

**来源状态**：总纲（`docs/TIEC-DIRECT-COMPILER-DESIGN.md`）是只读依据，本文档不改它；
第 0 段探针报告已合入 main（d50bd71）；第 1 阶段设计与报告已合入 main（c862f21）；
第 2 阶段设计与报告已合入 main（c499041、7234f07，全量 2401/2401）。
第 3 阶段设计与报告已合入 main（04631fa，全量 5368/5368；合入记录见 STAGE3-REPORT.md 末尾合入记录一节）。
终稿与来源不一致处以终稿为准（冲突裁决见 §0.6）。

---

## 附录 D：W13 订正——实施后与设计稿的偏差登记（2026-12-05）

W12 全部通过后复核设计稿，实施与设计不一致处登记如下。本附录只登记偏差，
不改上文原文；总纲的修订由用户点头后另行做。

| # | 差异项 | 设计稿原文 | 实施的做法 | 同步动作 |
|---|---|---|---|---|
| D-1 | 载体种类 | 全文只写 NativeActivity 载体（§0.5 C-1、§3.7、§4.2）；`--carrier` 开关不存在 | D-INT-80 增加 Activity 载体：`--carrier activity\|native`（默认 native）；DEX 载体 Activity 模式（父类 `android/app/Activity`；onCreate 包装 loadLibrary → `nativeOnActivityCreate(Activity)` → super.onCreate → 用户体 `onCreate$td`，super 恰好一次；dispatchTouchEvent/dispatchKeyEvent 覆写）；Activity 载体运行时；后端 JNI 入口 + 链接根符号；清单 Activity 模式去 `android.app.lib_name`；运行时取 Activity 对象一律走 `td_activity_jobject()` 双路径（安卓窗口载体下 ANativeActivity\* 恒 NULL，D-INT-83）。用户 2026-12-04 19:36 点“换 Activity 载体”。V8/V9 最终是在 Activity 载体（安卓窗口）上过的；安卓原生窗口 View 仍 0 帧未修 | 总纲补载体种类与 `--carrier` 开关；§3.7 补 Activity 载体包装顺序 |
| D-2 | @code 子集实施缺口 | §3.2 已列位运算 `& \| ^ ~ << >> >>>` 在子集内 | D-INT-94 补四个实施缺口：整数位运算 `\|`/`&`/`^`（新 IR op BitAnd/BitOr，两后端支持）；点号拼写嵌套类静态调用（类名链逐段试 `$`）；静态调用不再求值接收者；绑定类公开字段读走 IR 校验绑定表回退（`Insets.top`）。L10a 修订：点号嵌套类名现可解析，与 `$` 形等价（旧 TD-F-301 负向测试改为正向断言）。位运算是实施漏了已定子集形态，其余三处是子集边界外的实现补齐 | 总纲 §3.2 补点号嵌套类名与静态调用求值口径 |
| D-3 | 标题栏 | §10 V8/V9 只写“页面内容可见”，未规定标题栏 | D-INT-93 结论：theme 已生效（TYPE_REFERENCE 0x01030007，D-INT-88），标题栏是系统/ROM 画在全屏窗口之上的覆盖装饰（caption bar），应用侧去不掉；D-INT-90 的“theme 未生效”定性已推翻。V8/V9 靠内容按 WindowInsets 留顶部内边距（`setTranslationY`，D-INT-94，运行时读 insets、不写死像素）通过 | 总纲补标题栏（caption bar）与 insets 内边距形态 |
| D-4 | 清单 theme 编码 | 未写 AXML 属性类型口径 | D-INT-88：清单 `theme` 须发 TYPE_REFERENCE（0x01）；TYPE_STRING（0x03）写出的主题被系统 `getResourceId` 忽略并回退默认主题 | 总纲补清单属性类型口径 |
| D-5 | V18 验收口径 | §10 V18 写“篡改包报 PKG-447（负向用例）；`--no-sign` 包的签名三项记 `skip(未签名)`” | 真机结论：此机不可测，关闭（手机有核心破解类模块，系统验签被禁用，文件管理器旁路/系统安装器/adb install 三路全放行；签名确实是坏的，apksigner/verify-apk 均验不过；不记过、不记未过，不再写“待换手机重测”）。主机侧四项证据照旧（apksigner 验不过 v3 摘要不匹配、verify-apk v2/v3 签名 FAIL、文件管理器红字“校验不通过”、ART 拒载 dex 启动即崩） | §10 V18 补“此机不可测，关闭” |
| D-6 | V14 冷启动 | §10 V14 写“清单声明的静态 receiver 在应用未启动时收到广播” | 真机结论：前台部分已过，冷启动仍是已知缺口，须另立冷启动设计 | §10 V14 补冷启动缺口 |
| D-7 | 命名 | 全文用 NativeActivity / Activity | 用户 2026-12-05 18:58 定：NativeActivity 叫**安卓原生窗口**，Activity 叫**安卓窗口**（跟结绳一样；用户已获结绳作者授权）。报告与清单已按此写；本设计稿正文的历史措辞保留，附录 D 起新写内容用新名（代码标识符 `NativeActivity` / `ANativeActivity` / `--carrier native\|activity` 不变） | 总纲统一命名 |
| D-8 | W13 推送 | §9 W13 行原写“本地仓、无远端、不推送” | 已过时：远端 origin `https://github.com/inaniby/TieDirect`（用户 2026-12-05 15:26 建库授权）；W13 推送 main 与 `stage3-code-dex-resources`（Git Data API 的 gh_push.py，推完用 gh_api.py 独立核对远端 ref）。§9 W13 行已订正 | — |
| D-9 | 第 4 阶段待改 | — | 用户 2026-12-05 20:38 定：`@指代类` 的类路径分隔符从 `/` 改为 `.`（如 `@指代类("android/webkit/WebView")` 改为 `@指代类("android.webkit.WebView")`），`/` 不适合。下一阶段一起改，不进 W13 | 第 4 段设计时改 |

---

*— 第 3 阶段设计终稿完 —*
