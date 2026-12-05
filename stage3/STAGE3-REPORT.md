# 第 3 阶段报告（@code 完整版 + DEX 扩展 + multidex + 资源/R 管线）

> 状态：已合入 main（合并提交 `04631fa`，合入记录见末尾；W12 全部通过，
> 2026-12-05 20:28，V8–V19；V18 此机不可测已关闭）。
> 设计已提交（`3803eab`），分支 `stage3-code-dex-resources`（保留未删）。
> 用户 2026-12-02 19:29 点“全按推荐开工”，P3-1–P3-8 全按推荐定。
> W0 已过（见 `stage3/W0-PROBE-REPORT.md`）。

## 设计与拍板

- 设计：`stage3/STAGE3-DESIGN.md`（1,025 行，§0–§9 + 附录 A–C），
  新定 S3-N1–S3-N30，待拍板 P3-1–P3-8。
- 已拍板：`stage3/DECISIONS.md`（83 行）。用户 2026-12-02 19:29 点
  “全按推荐开工”：P3-1 布局 XML/PNG 资源不进第 3 段、P3-2 跨块缝合
  不做、P3-3 匿名类/lambda 只接受监听器形态、P3-4 finally 接受、
  P3-5 multidex 引用图贪心、P3-6 主 dex keep 自动+用户 keep 文件结合、
  P3-7 按键+触摸点按（手势留第 4 段）、P3-8 三个独立演示工程。
- W0 探针数字订正（第 0 段正则误报已修正）：@code 总数仍 3,005，
  方案 B 覆盖率仍 70.4%，但匿名类 **99→90 处**、try-catch **270→277 处**、
  含局部变量 **234→236 处**；finally 仅 9/277 处（3.2%）；
  try-with-resources 4 处不在 A 子集内；49 处片段 48 处文件内成对、
  仅 1 处开片段。

## W1：Java 子集前端骨架（`code_a.*` 解析器 + B 套件迁移 + TD-F-504 口径修订）

### 交付

- 新建 `src/parser/code_a.h` / `src/parser/code_a.cpp`：Java 子集递归下降
  解析器（与主解析器同一风格），输入 @code 块的 Token 子流，输出 Java 子集
  AST（语句/表达式/声明三类节点，带源码位置）。
- 删除 `src/parser/code_b.cpp` / `src/parser/code_b.h`（494 行）。
- 词法器最小改动：`TokenKind::Tilde`（`~`，沿用同一套 Token 切分，
  不是另起词法器）。
- 全量套件 **2402/2402**（基线 2401，+1：parser 黄金文件 8→9；其余分项
  与基线一致）：native 567、binding 83、cli 73、dex 826、hir 10、ir 35、
  lexer 7、manifest 109、packaging 179、parser 9、permission 5、
  runtime 468、sema 30、e2e 1。parser 断言 **339/339**（原 210 个），
  黄金文件 **9/9**（原 8 个）。

### 覆盖的 A 子集（设计 §3.2）

- 表达式：字面量 / 标识符 / 字段访问 / 方法调用（含链式）/ 数组访问与
  长度 / 括号 / 算术比较逻辑位运算 / 三元 / 类型转换 / 字符串 `+` 拼接 /
  `instanceof`（→ BelongsExpr）。
- 语句：表达式语句、赋值（含 8 种复合赋值）、局部变量声明（含 `final`
  与 `var`）、return、if/else（含 else-if 链）、for 传统三段式与增强 for、
  while、do-while、break/continue、语句块只作 if/循环/try 的体、
  try-catch-finally（含多 catch `A | B e`）、只许 `throw new <异常>(…)`。
- 声明：匿名类 / lambda 监听器形态、生命周期覆写方法声明（解析层只做
  形态接受，降法是 W3 的事）。
- `#` 引用点沿用 B 的 `extract_refs` 语义与 TD-F-402 口径，不重写。

### TD-F-504 口径修订（设计 §3.8）

- 新文案（`code_a.cpp` 的 `kUnsupportedMessage`，sema 的
  `code_b_resolve.cpp` 两处旧文案同步更新，码与触发条件不变）：
  “暂不支持：@code 的该 Java 形态不在方案 A 子集内，**第 3 阶段仍不
  支持该形态**，请改用绑定声明 + 结绳代码”。诊断位置仍取整块 @code
  的 SourceRange，行内 code 取该行范围。
- 触发条件：switch、泛型实例化、throws 声明、字段/方法（除生命周期覆写
  外）/类/接口/包/导入声明、注解、synchronized、assert、native 方法声明、
  花括号不平衡的块、裸块、try-with-resources、`throw` 非 `new` 形态、
  `<<=` / `>>=` / `>>>=`。
- **TD-F-505 不拆分、不启用**：(a) 设计 §3.8 自身的触发条件表写
  TD-F-504“整块报，不逐行抢救”；(b) 设计拟用的 TD-F-505 码已被英文模式
  占用（`src/sema/language_mode.cpp:69`、cli 三处）。全部超子集形态
  一律报 TD-F-504（整块 @code 范围）。

### 新诊断码定稿（全仓核对空闲；设计附录 A 的暂定码有误，见下）

- **TD-F-510**：匿名类/lambda 超边界（W1 解析期：匿名类方法数 ≠1、
  多方法；匿名类/lambda 嵌套超一层；W2：覆写签名不一致、捕获变量写回）。
- **TD-F-511**：生命周期覆写错误（W2 sema 用：签名与父类不一致、
  重复覆写、非主 Activity 类内覆写；W1 解析期不用——方法名不在清单内时
  按 §3.8 触发表报 TD-F-504，因那属于“除生命周期覆写外的方法声明”）。
- **TD-F-512**：`var` 声明问题（W1 解析期：无初始化器；W2：类型推断失败）。
- 待定（W2 定稿，不写入实现）：TD-F-513（@code 局部变量与合成方法参数
  同名遮挡）、TD-F-514（多 return 分支类型不一致）、TD-F-515
  （catch/throw 类型错误）、TD-F-516（字符串 `==` 字符串警告，Warning 级）。

### 设计偏差登记（实现与设计/任务书不一致处）

1. **设计附录 A 的暂定码 TD-F-505/506/507/508 全部与现存码冲突**：
   全仓核对结果，TD-F-501–509 全部已被占用（501 接口/顶级语句不接受、
   502 未知语言值、503 语言声明位置、504 @code B 子集外、505 英文模式
   不接受、506 解析器顶级/注解位置错误、507 @外部Java文件已放弃、
   508 @前缀代码等不接受注解、509 语言声明冲突）。设计写“暂定、须全仓
   核对空闲”但未核对。下一空闲码是 **TD-F-510**，W1 按此定稿
   （TD-F-510/511/512）。附录 A 待 W13 修订。
2. **任务书/设计 §3.3 写“@code 后带标记仍报 TD-F-201（文案不变）”，
   与现状冲突**：现存代码是 **TD-F-403**（`parser.cpp:426`），且
   `sema/code_b_resolve.cpp:107` 与 parser 测试都钉死 TD-F-403；
   C-18“诊断码只加不改”禁止改码。判定为设计/任务书笔误。W1 做法：
   **保留 TD-F-403**，只把文案里过时的“第 3 阶段随方案 A 再议”改为
   已定口径（“第 3 阶段已定：不接受标记形态”），码不变。W13 修订设计。
3. **C-1（P3-3 (b) 字面定义只覆盖 71/90 处匿名类）**：W1 按字面定义做
   （单方法接口的匿名类 + 单表达式或单块 lambda）。另 17 处多方法监听器
   接口在 W1 报 TD-F-510（匿名类方法数 ≠1）。拓宽为“回调接口/回调抽象
   类的匿名实现”的提案待 W3 前由用户定。
4. **C-2（DECISIONS.md 写“单表达式 lambda”，设计 §3.6 写“单表达式或
   单块 lambda”）**：以设计正文 §3.6 为准，两种 lambda 体均接受。
   DECISIONS.md 的文案不一致待 W13 统一修订。
5. **W1 边界小扩展**（设计 §3.2 未明示，记入待 W13 用户确认）：
   - `++` / `--`（前缀与后缀）：传统 for 更新刚需；后缀 `++`/`--`
     消费后立即跳出 postfix 循环，否则 `a++ + ++b` 会被贪成 `(a++)++`。
   - 泛型类型作声明/转换类型（如 `List<String> x`、`(List<String>) x`），
     只拒绝泛型实例化（`new ArrayList<String>(…)`、菱形 `<>` → TD-F-504）。
   - `String.class` 解析为字段访问（设计未列但未禁）；`int.class`
     报 TD-F-201（类型名不能作表达式）。
   - 赋值按 Java 表达式算子处理（最低优先级、右结合），是 §3.2
     “赋值语句”的超集。
   - 语句末尾分号宽容：缺分号时若下一 Token 已换行、或为 `}`、或流已尽，
     视为语句结束；同一行内缺分号报 TD-F-201（B 的按行语义延续）。
   - `a++ ++b` 的最大吞吐宽容与 `>>>` / `>> >` 无法区分的宽容
     （词法器无 `>>`/`>>>` 专门 Token，由连续 `>` 拼出）。

### 实现决策（补充设计未定处）

- **AST 方案：新形态用全新 `Java*` 节点，不复用结绳语句节点**。复用
  IfStmt/VarDecl/ReturnStmt/LoopStmt/BreakStmt 会被 sema 当结绳节点检查
  （Java 标识符报 TD-F-301、Java return 报 TD-F-308、Java break 在
  loop_depth=0 时报 TD-F-309），产生错误诊断；新节点在 sema 缺省分支
  静默跳过、hir 缺省分支失败（无诊断），由 W2/W3 接管降法。表达式层复用
  既有节点（字面量、IdentifierExpr、FieldAccessExpr、CallExpr、IndexExpr、
  CastExpr、BelongsExpr 作 `instanceof`、BinaryExpr、UnaryExpr、
  ArrayLiteralExpr），只在无等价物时新增节点。
- **B 形态兼容层（`try_b_shape`）**：Java 解析器先按 Java 语法解析出语句，
  再对语句的 Token 切片（去末尾 `;`）用 B 的原判定逻辑重判；B 接受的形态
  一律返回与 B 一字不差的 CodeStmt（fragment 文本与 refs 相同），从而
  golden 文件 `code_b.ast.txt`、sema 的 `code_b_resolve`、hir 的
  `desugar_code` 行为全不变。唯一有意偏差：复合赋值（`x += #y;`）不判为
  B 形态——B 的 `find('=')` 会把 lhs 错切为 `x +`，脱糖必败 TD-I-102，
  从未成功编译过；交 Java 解析作复合赋值。
- **行内 code 收集**：语句位置改为收整行（去掉原有的遇 `;` 即停），实现
  “同一行多条语句分号分隔即合法”；值位置（`parse_inline_code_expr`）
  保留遇 `;` 即停（`;` 属于外层结绳语句），`parse_code_expr` 再去掉切片
  末尾一个 `;`。风险：同一行内 `code …;` 后再写结绳语句会被整体吞进
  @code 解析（结绳惯例是一行一条语句，现有测试无此写法）。
- **值位置 Java 表达式**：B 形态 → CodeExpr（CallExpr/Assign/ReturnCall，
  与 B 一致）；其余 Java 表达式解析后产 CodeExpr + 新 `CodeForm::JavaExpr`
 （fragment 为 Token 拼接文本，refs 为 extract_refs 结果）；sema 现有分支
  会一律拒值位置 code（TD-F-504，既有行为），降法待 W2/W3。
- **匿名类/lambda 边界（W1 解析期）**：匿名类体只许方法声明（字段声明
  → TD-F-504；实例初始化块 → TD-F-504）；方法数 ≠1 报 TD-F-510；
  匿名类/lambda 嵌套只许一层（最深 2 层）；lambda 体内、匿名类方法体内
  loop_depth_ 归零（内层 break/continue 不属于外层循环）。多 catch
  （`catch (A | B e)`）接受。
- **生命周期覆写解析层只做形态接受**：13 个生命周期方法清单内
  （onCreate/onStart/onResume/onPause/onStop/onDestroy/onRestart/
  onSaveInstanceState/onRestoreInstanceState/onNewIntent/
  onConfigurationChanged/onLowMemory/onBackPressed）接受为
  JavaLifecycleMethod；名不在清单内报 TD-F-504；含 throws 报 TD-F-504；
  签名/重复/归属检查留给 W2（TD-F-511）。
- **`var` 判定**：类型位置单个标识符 `var`（无泛型参数、无数组后缀）
  即 is_var；无初始化器报 TD-F-512；变量名后 `[]` 报 TD-F-201。
- **其余 TD-F-504 触发点**：花括号不平衡（整块，先于解析检查）；
  switch/synchronized/assert/class/interface/enum/package/import/
  case/default/extends/implements 语句首；注解（`@`）；裸块 `{` 作独立语句；
  字段声明（非 final 修饰符 + 类型 + 名 + `;`/`=`/`,`，含 static 初始化块）；
  try-with-resources（`try (`）；`throw` 非 `new …` 形态；
  `<<=`/`>>=`/`>>>=`。break/continue 在循环外报 TD-F-201（非 TD-F-504）；
  语法 malformed（如缺 `)`、缺 `;`、catch 头 malformed、try 后无
  catch/finally）报 TD-F-201。

### 迁移中发现并已修的实现问题

详见 `stage3/W1-MIGRATION.md`：(1) 复合赋值被 `parse_binary` 误吃
（`n += 3;` 在 `=` 处报 TD-F-201）；(2) `<<=` / `>>=` / `>>>=` 的词法
切分（`<<=` → `Less + LessEq` 等，移位分支按此识别）；(3) 无方法体方法
声明 `native void foo();` 曾被当成表达式报 TD-F-201（有返回类型分支现
接受 `)` 后 `;`，`parse_method_decl_stmt` 在 `;` 处报 TD-F-504；
无返回类型分支仍只认 `{`，普通调用不受影响）。

### 已知遗留（B 已有问题，不修；W2/W3 接管）

- `fragment_is_subset` 的字符串字面量误报（`foo("if")` 文本扫描命中禁词）
  是 B 已有问题，不修。
- A 新形态目前只解析（sema 静默跳过、hir 无诊断失败，W2/W3 接管）。
- 行内整行收集的风险（见上“实现决策”）。
- 值位置 Java 表达式（`CodeForm::JavaExpr`）待 W2/W3 降法。
- 括号表达式 `(x)` 在 x 为类型时按转换解析、x 为变量时误解析
  （类型转换前瞻的歧义，优先按转换解析）。
- 拓宽提案（C-1）与 DECISIONS.md 文案不一致（C-2）待用户/W13 定。

## W2：try-catch-finally 降法（sema → HIR → IR → DEX + 异常转错误码）

### 交付

- 全量套件 **2539/2539**（基线 2402，+137）：binding 105（+22）、
  dex 885（+59：emit +47、verify +12）、hir 13（+3）、ir 47（+12）、
  runtime 490（+22）、sema 49（+19）；其余与基线一致：native 567、
  cli 73、lexer 7、manifest 109、packaging 179、parser 9（黄金文件数
  不变，`code_a_try.t` 内容扩展：`#错误<码>` / `#错误<信息>` +
  finally）、permission 5、e2e 1。
- 链路：sema（`check_java_try` / `check_java_throw` / `check_java_var_decl`
  / `check_java_expr`）→ HIR（`HirStmt::Try` / `Throw`，
  `desugar_java_stmt` / `desugar_java_expr`）→ IR（`IrOp::Throw` /
  `IrOp::MoveException`，`IrTryRegion` / `IrTryHandler`，
  `lower_try_stmt`）→ DEX（`CarrierMethod.tries`，`code_item` 扩展
  try_item + catch_handlers，发射器自验 50–60 项、校验器断言 122–130）
  → 运行时（`td_jni_exception_code`）。
- 形态覆盖（W0 口径 277 处抽样）：单 catch、多 catch、finally、try 内
  return、不可达 catch 负向、throw 负向、`#错误` 三形态。

### 新诊断码定稿（全仓核对空闲，C-18）

- **TD-F-513**：不可达 catch（后一个 catch 类型是前一个的子类型或
  等同；同一多 catch 内重复类型亦然）。核对：此前全仓仅 W1 报告的暂定
  清单提到该码，无代码/测试使用。
- **TD-F-514**：catch/throw 类型错误（catch 类型未绑定/歧义/非异常
  类型；throw 表达式非已绑定异常实例）。核对：此前全仓无使用。
- **DT-226**：`@异常映射` 声明错误（异常类型不在绑定表内、文件内或
  跨文件重复映射、非异常类型、非法二进制名）。核对：此前全仓零命中。
- **DT-220**：`@异常映射` 形态错误（缺错误码、缺类型名、错误码非
  int32）——既有解析形态码，复用。
- **TD-F-402**：`#错误` 在 catch 块外、多 catch 中 `#错误<码>`、未知
  `#错误<…>` 形态——既有口径，复用。
- **TD-D-107**（catch 类型描述符非法，发射器）、**TD-D-114**（发射器
  自验失败）、**TD-D-115**（校验器失败，文案带“校验项 N”）、
  **TD-I-101**（IR 校验器 Alloc 目标不在类表）——既有码，复用。
- **W1 暂定码映射作废**：W1 报告暂定 TD-F-513（@code 局部变量与合成方法
  参数同名遮挡）、TD-F-514（多 return 分支类型不一致）、TD-F-515
  （catch/throw 类型错误）——现 513 = 不可达 catch、514 = catch/throw
  类型错误；**TD-F-515、TD-F-516 仍保留**（全仓零命中，515 原暂定
  catch/throw 已被 514 吸收，516 原暂定字符串 `==` 警告）。
- **TD-D-121**（合成内部类 `Enclosing$N` 与用户类重名）：仅设计稿
  §3.4/§3.6 与附录 A 提到，代码中空闲，留给 W3。

### 设计偏差（逐条）

1. **catch-all 编码（设计 §4.1 E-3 错，按 DEX 规范实现）**：设计写
   catch-all 用 `type_idx = NO_INDEX (0xffffffff)`。规范里没有这个槽位：
   `encoded_catch_handler` 的 size 是 sleb128，“If non-positive, then
   this is the negative of the number of catch types, and the catches are
   followed by a catch-all handler”（AOSP DEX format 文档）。纯 catch-all
   编码为 size **0**（-0 == 0）。发射器按此编码；校验器初版写 `hsize < 0`
   漏了 size 0，已修正为 `hsize <= 0`，并删去“typed == 0 即报错”
   （size 0 是合法的纯 catch-all）。
2. **try 范围“排序、无重叠”（设计 §4.1）**：嵌套 try-catch 在真实 Java
   里产生包含式重叠。校验器允**包含**（嵌套）、拒**部分交叉**（两范围
   相交且互不包含），按 D-INT-34 规则“校验器不得比 ART 更严”
   （ART `FindCatchHandler` 内层优先解析重叠范围）。
3. **throw 覆盖**：IR 层允许 throw 在 try 范围外（沿调用链 / JNI 边界
   外传，合成方法可漏到 JNI 边界是 §3.5 的设计）；仅 DEX 载体方法断言
   不得漏出境（校验项 128、发射器自验项 59）。处理块内的 throw（重抛）
   亦属此列。
4. **finally 内联复制**：不做 pending-action 机制；finally 块在每条退出
   路径（正常落空、return、catch 体退出、catch-all 重抛路径）内联复制。
   break/continue 在 try 内先跑全部外层 finally（内层优先）再跳目标。
   例外：classic-for 的 continue 改写不穿越 Try 块（try 内的 continue
   跳过更新表达式；finally 仍由 IR try 栈先跑），完整修复需 W4 控制流
   脱糖。

### 实现决策（补充设计未定处）

- **通用错误码 = 1**：沿用第 1 阶段 §4.5 既有约定（`td_runtime.c` 的
  `td_jni_check_exception` 与 `td_jni_describe_exception` 均已调
  `td_set_last_jni_error(1)`）。
- **`@异常映射` 形态**：文件顶层 `.d.t` 声明
  `@异常映射("java/io/IOException", 2)`——异常二进制名（字符串）+ 错误码
  （非负 int32）；错误码 0 允许映射。`td_jni_exception_code(env,
  mappings, count)`：先 `ExceptionDescribe` 打原文（C-2），再取异常对象、
  清异常、取类名（`.` 转 `/` 后查表），命中返回映射码、未命中返回通用码
  1；无异常待处理返回 0 且不动 `td_last_jni_error()`。
- **`#错误<码>`** 折叠为编译期常量（catch 类型静态已知）；**`#错误<信息>`**
  解析为 `java/lang/Throwable.getMessage()Ljava/lang/String;` 绑定调用；
  多 catch（`A | B e`）中 `#错误<码>` 静态不可折叠 → TD-F-402，
  `#错误<信息>` 仍可用（HIR 取首类型、IR 槽类型取
  `java.lang.Throwable` 作公共超类型）。
- **dt_parser EOF 冲刷 bug（修）**：仅含注解的行在 `ParseDtFile` 的
  文件级分支前 `continue`，文件以裸 `@异常映射` 行结尾时静默解析为
  零条映射且无错。已加 EOF 冲刷：文件顶层 `@导入Java` / `@异常映射`
  按形态处理（形态错 → DT-220），类内 `@异常映射` → DT-220。
- **IR 外部类桩**：Java `new` 降为 IR `Alloc`，但 IR 校验器要求 Alloc
  目标在模块类表内、Java 类不是结绳类。`IrClass.is_external = true` 桩
  条目由 `IrBuilder` 在 lowering 中记录、`build()` 末尾统一加入（中途加入
  会使 `class_by_name_` 指针失效）；打印标 `[外部]`。原生后端仍拒
  （`kErrUnknownClass`，无布局）；DEX 侧真正构造 Java 对象是 W4 的事。
- **IR join 块删除**：try-return + catch-return 的双闭合形态下，空的
  join 块不可达，IR 校验器（每个块须以终结符结尾、不可达块亦然）会拒；
  `lower_try_stmt` 在无出口跳入时删掉空 join 块，并把 region 末端改到首
  个 catch 处理块（或 finally 处理块）。
- **sema 宽容边界**：只查 Java 语句结构 + 新诊断 + `#错误` 引用 +
  Java 局部变量/作用域；Java 调用/运算符类型不查（Java 调用方法未找到
  不报错，完整解析是 W4 的合成方法降法）。
- **throw 诊断不双报**：不可解析的 throw 类型报 TD-F-301（`check_java_expr`
  既有口径）即返回；可解析的非异常类型报 TD-F-514。
- **Java `++` / `--`**：IR Unary 无此算子，HIR 脱糖为赋值序列（前缀
  `++x` → `Seq{ x = x+1; x }`，后缀 `x++` → `Seq{ __post = x; x = x+1;
  __post }`，临时名按源码位置派生防碰撞）。

### 套件（新增断言数）

- sema 49/49（+19；17 个新测试函数：单 catch / 多 catch / finally /
  不可达子类型 / 不可达等同 / 多 catch 内重复 / catch 未绑定 / catch 非
  异常 / throw 正常 / `throw null` / throw 非异常 / throw 未绑定且不双
  报 / `#错误<码>` 已映射折叠为 "2" / 未映射折叠为 "1" / 多 catch
  `#错误<码>` → TD-F-402 / `#错误<信息>` 绑定非空 / try 块内 `#错误`
  → TD-F-402）。
- binding 105/105（+22；第 13 节 `@异常映射`：子类型/异常类型判定、
  点分名映射验证与提交、跨文件重复 → DT-226、同文件重复 → DT-226、
  未知类 → DT-226、非异常类 → DT-226、非法二进制名 → DT-226、缺错误码
  → DT-220、错误码 0 允许映射；暴露 dt_parser EOF 冲刷 bug）。
- hir 13/13（+3；`java_try` 黄金：`try` / `throw 创建 java.io.IOException`
  （仅 Alloc，`<init>` 是 W4）/ `catch (Ljava/io/IOException; e)` 内折叠
  常量 `2` / `finally`；多 catch 黄金子串）。
- ir 47/47（+12；Sema→HIR→IR 全链路黄金 `java_try.tir`（外部类桩
  `[外部]`、catch-all 重抛块）；10 个 try-region 校验变异测试：合法 /
  嵌套包含合法 / 部分重叠拒 / 无处理块拒 / 范围非法拒 / 处理块首指令非
  MoveException 拒 / 处理块外 MoveException 拒 / catch-all 非末尾拒 /
  处理块缺失拒 / Throw 非引用操作数拒；暴露 TD-I-101 外部类桩问题）。
- runtime 490/490（+22；`test_exception_code` 5 例：无异常 → 0 且
  last error 不动、已映射 IOException → 2 且 describe +1、未映射 →
  通用码 1、空表 → 1、getName 查找被禁 → 1 且新异常被清）。
- dex 885/885（+59）：emit 686/686（+47；try 发射：typed catch 的
  handler 列表字节与类型解析、纯 catch-all 的 size 字节为 `0x00`、奇数
  insns 的 2 字节零填充与 try_items 4 对齐、双 try 嵌套的两 handler 入口、
  两次发射逐字节一致；自验负向：部分重叠 → TD-D-114 自验项 56）；
  verify 100/100（+12；try DEX 好例通过 + 9 个变异：122 未排序、123
  范围越界、124 部分重叠、125 handler_off 非法、126 catch 类型索引越界、
  127 游离 move-exception、128 throw 未覆盖、129 goto 越界、130
  new-instance 类型引用越界；纯 catch-all 好例通过）。
- parser 9/9（黄金数不变；`code_a_try.t` 扩展 `#错误<码>` /
  `#错误<信息>` 与 finally，AST 打印 `Ref: #error<码>` /
  `Ref: #error<信息>`）。

### 已知遗留（W4 接管，不修）

- IR `CallBinding` 分支丢 receiver 操作数（W4 合成方法接线须把 receiver
  作 operand[0]）；裸 Java 调用（无 receiver，如 `this.foo()`）→ TD-I-102；
  Java 语法调结绳方法 → TD-I-102。
- Java `new T(args)` 只产 Alloc，`<init>` 调用是 W4；构造参数已降法并
  留在节点上供 W4 用；`new T[n]` → TD-I-102；`new T[]{...}` → ArrayCtor。
- 增强 for 遍历 Java Iterable → TD-I-102（IR Iter 走结绳 `长度()` 协议）；
  遍历数组走 Iter。
- 原生后端 Throw / MoveException 报不支持（无原生异常展开；W4 把
  @code 块抽成合成 DEX 方法后才可执行）。
- 校验器 `handler_entries` 的“处理块内”判定用“pc ≥ 首个处理块入口”
  近似（处理块代码排在正常代码之后）；仅对 throw 指令断言，不对
  invoke 断言（框架调用可能抛异常）。

## W3：匿名类/lambda → 合成内部类 + 生命周期覆写（sema → HIR → IR → DEX）

### 交付

- 全量套件 **2709/2709**（W2 基线 2539，+170）：sema 107（+58）、
  hir 25（+12）、ir 68（+21）、dex 964（+79：carrier 150（+51）、
  emit 707（+21）、verify 107（+7））；其余与 W2 一致：native 567、
  binding 105、cli 73、lexer 7、manifest 109、packaging 179、parser 9、
  permission 5、runtime 490、e2e 1。
- 链路：sema（`check_java_anon` / `check_java_lambda` /
  `check_java_lifecycle` / `check_java_super_call` + 捕获跟踪器）→
  HIR（`HirSyntheticClass` / `SyntheticNew` / `is_super_call` /
  `is_lifecycle_override`）→ IR（`IrOp::SynthNew` /
  `IrOp::CallSuper`，`IrSyntheticClass`，`is_lifecycle_override`）→
  DEX（`synth_classes.*` attach + fill，`<init>` 模板 + 功能方法桩体
  + 生命周期覆写桩体，发射器自验项 61、校验器断言 131）。
- 形态覆盖：单方法接口匿名类（Runnable、View.OnClickListener 点号
  形态）、类基匿名类（Worker）、lambda 表达式体/块体/带类型参数、
  捕获（@code 局部只读、#引用点、无捕获、`this`）、生命周期覆写
  （方法体 @code 形态 + 类体 @code 形态、super 调用、#引用点）。

### 新诊断码定稿（全仓核对空闲，C-18）

- **TD-D-121**：合成内部类 `Enclosing$N` 与用户自有类重名（绑定表
  类或骨架已有类），不静默改名。核对：此前全仓仅设计稿 §3.4/§3.6、
  附录 A 与 W2 报告暂定清单提到，无代码/测试使用；现为 W3 定稿。
- **TD-F-510**（匿名类/lambda 超边界）、**TD-F-511**（生命周期覆写
  错误）——W1 已定，W3 启用；设计 §3.6/§3.7 写的 TD-F-507/508 已被
  占用，W1 已改用 510/511。
- **TD-D-109**（引用缺失）：复用既有码——带参父类构造（W3 不决议）
  与生命周期覆写无载体 Activity 时报此码。
- **TD-D-107**（类型描述符非法）：复用——合成字段/方法签名无 DEX
  描述符（Task/Ptr 等结绳专有类型）。
- **TD-I-102**：复用——HIR 降法失败（sema 写回缺失、非生命周期
  super 调用、裸 Java 调用、Java 语法调结绳方法等）。
- **TD-I-101 / TD-I-103**：复用——IR 校验器（SynthNew 目标不在合成
  类表 → 101；实参数量/捕获类型/CallSuper 接收者 → 103）。
- **TD-D-114**（发射器自验失败，新增自验项 61：iput 字段引用越界）、
  **TD-D-115**（校验器失败，新增校验项 131：iput 字段引用越界）。

### 设计偏差（逐条）

1. **捕获字段命名（`__capref_<N>`，防碰撞）**：设计未定 #引用点捕获
   字段的命名。初版 `__cap_ref<N>` 会与名为 `ref0` 的标识符捕获
   `__cap_ref0` 碰撞；现改为 `__capref_<N>`（第 6 字符为 'r'，与
   `__cap_<名>` 的 '_' 区分，构造上无碰撞）。
2. **节点精确的捕获改写（sema 标注，取代按名改写）**：设计未定 HIR
   如何把体内的捕获引用改写为字段读。按名查表有遮挡漏洞（体内同名
   局部会误改）。现 sema 在引用节点上标注（`AstExpr.is_java_capture`
   / `java_capture_field` / `java_capture_type`，取最内层匿名体的字
   段），HIR 按节点标注改写；创建点取值仍按名/引用点查包围体的改写表
   （嵌套情形：捕获值本身是包围体的捕获时读包围合成实例字段）。
3. **effectively-final 与“捕获后赋值不影响已捕获值”的张力**：设计
   §3.6 说捕获后原变量再赋值不影响已捕获的值（拷贝语义），任务书要求
   包围方法内捕获局部在初始化后再赋值即报 TD-F-510。按任务书（更严）
   实现：`JavaCaptureTracker` 在同一体/跟踪器生命期内记录全部赋值点，
   体外赋值 → TD-F-510（`finish`），体内写回 → TD-F-510（`pop_anon`）。
   拷贝语义本身仍成立（SyntheticNew 在创建点取值）。
4. **合成类无构造器 HirFunction（W3 形态）**：设计 §3.4 预期合成类含
   构造器函数；W3 的 HIR/IR 合成类只含功能方法，不含构造器函数——
   `<init>` 是 DEX 模板（无参 super 构造 + iput 捕获字段），不由
   HirFunction 降法产生。构造器决议与带参父类构造是 W4 的事（带参时
   DEX 报 TD-D-109）。
5. **功能方法访问标志一律 public**：HIR 不携带匿名方法的可见性；接
   口实现本就须 public，类基覆写放宽可见性亦合法，故 DEX 侧功能方法
   统一 ACC_PUBLIC。W4 如需精确还原父类可见性再补。
6. **生命周期覆写体在 W3 是桩体**：IR 已完整降法（含 CallSuper 与
   #引用点），但 DEX 侧只发 return-void 桩体（W4 把 IR 体真正编译为
   Dalvik 码后替换）。任务书“DEX 侧直接发射”在 W3 指方法本身（签名/
   标志/归属）直接发射，不进合成方法；方法体代码生成是 W4 的合成方法
   工作。
7. **`this` 在匿名体内的类型**：sema 把 Java `this` 定为包围类类型，
   但合成方法运行时的接收者是合成实例。IR 侧 `load_local` 改走
   `this_value`（按函数所属类取类型），使 `this` 裸值形态通过校验；
   `this` 作 Java 调用接收者或作实参传入时仍按包围类类型核对（语义
   上角是 W4 议题：合成实例不是包围类实例）。
8. **校验器子类型兼容**：IR 校验器原先要求实参/槽位/返回值/字段值类
   型严格相等，合成实例（类型 `Enclosing$N`）无法流入接口类型槽位。
   现 `value_compatible` 接受子类型：合成类实现接口/继承父类、普通类
   走基链（直接匹配；接口的超接口与 Java 超链多步须绑定表，校验器没
   有，W4 再议）。StoreElem 与 SynthNew 捕获值仍严格相等（数组元素型
   不变、捕获值须与字段型逐项一致）。

### 实现决策（补充设计未定处）

- **捕获跟踪器**：`JavaCaptureTracker`（sema.cpp）：栈式匿名体入口
  （节点、体作用域、捕获标识符/#引用点、体内赋值）+ 方法级赋值表；
  `attribute_callable_body` / `check_java_lifecycle` /
  `attribute_event_block_ctx` 三处建/收跟踪器（保存恢复式）。捕获按
  首次引用源码顺序定字段序；标识符捕获 `__cap_<名>`，#引用点捕获
  `__capref_<N>`（N 为该体序号）。
- **内类解析修复（既有 bug，W3 必需）**：`resolve_java_type_name`
  的简单名扫描只比二进制末段（`View$OnClickListener`），从不比
  `ClassRecord.simple_name`（绑定表已算好，剥 `$` 前缀得
  `OnClickListener`），于是语料主形态 `new View.OnClickListener()`
  报 TD-F-301。已修：扫描亦比 simple_name（sema 测试
  `java_anon_onclick_ok` 改用真实点号形态验证）。
- **HIR 捕获改写表保留**：`LowerCtx.java_captured_names/refs` 仍用于
  `capture_value_expr` 的创建点取值（嵌套匿名类的捕获值本身是包围体
  捕获时读包围字段）；体内的引用改写走节点标注（见偏差 2）。
- **CallExpr Java 拦截放宽**：原先只拦截接收者为已绑定 Java 类的调
  用；`this.foo()` 会漏进结绳通用路径产出无 callee 的残 Call。现
  `expr_callee == nullptr` 且 callee 为字段访问时一律走 Desugar Java
  路径（内置调用有 expr_callee，不受影响；未绑定接收者在
  `lower_java_call` 内报 TD-I-102）。
- **生命周期收集**：`lower_class` 末尾收集类体 @code（直接声明或含它
  的 BlockStmt）与方法体/属性体 @code 内的声明（递归进 If/循环/
  Match/Java if/for/while/try），经 `desugar_lifecycle_override` 降为
  带标志的 HirFunction；`lower_stmt` 内仍跳过（不产方法体 HIR）。
- **IR 合成类形态**：`IrSyntheticClass`（点分名、父类、接口、捕获字
  段、`super_ctor_arg_count`、功能方法）；`IrModule.synthetic_classes`
  按 HIR 顺序（不排序，DEX 同序发射）。
  `IrFunction.is_lifecycle_override` 随方法进 `module.functions`（虚
  表照常编号）。
- **DEX `<init>` 模板**：invoke-direct super `<init>()V`（无参；带参
  → TD-D-109）+ 每捕获字段一条 iput（宽类型占双寄存器，寄存器布局按
  宽计）+ return-void；`registers_size = ins_size = 1 + 捕获宽和`，
  `outs_size = 1`。iput 操作码按 AOSP Dalvik 表（0x59 int、0x5a
  wide、0x5b object、0x5c boolean、0x5d byte、0x5f short；char 无
  IrType 形态，I16 一律 short）。
- **DEX 桩体返回**：void → return-void；引用 → const/4 v0,#0 +
  return-object；int/bool/byte/short/float → const/4 + return；
  long/double → const-wide/16 v0,#0 + return-wide（避用 const-wide
  0x18，两表均未收该 opcode）。
- **iput 进两表**：发射器 `emit_opcode_units` 与校验器
  `verify_opcode_units` 均新增 0x59–0x5f（22c，2 码元，三份独立拼写，
  D-INT-30）；字段引用越界检查：发射器自验项 61、校验器断言 131（此
  前两表只认 iget-wide 0x53）。
- **TD-D-121 核对点**：`attach_synthetic_classes` 内对绑定表
  （`find_class` 按二进制名）与骨架已有类双查；`needs_activity` 扩
  展：合成类或生命周期覆写即建 Activity（应用入口与类加载宿主）。
- **attach/fill 分工与指针失效教训**：attach 在排表前把合成类
  （`<init>` 留空）与生命周期覆写桩体写进骨架，fill 在排表后填
  `<init>` 索引；现有填表循环跳过合成类（按 IR 合成名识别）。实现中
  曾把 Activity 指针取在 push_back 之前，vector 重分配后指针悬空、
  覆写方法悄悄丢失（测试抓获）；现 lookup 移到全部 push_back 之后。
- **测试基建**：DEX 套件新增绑定源编译（`binding_table.cpp` 等 9 个，
  `tests/dex/run_tests.py` 的 BINDING 表）；packaging 与
  backend-aarch64 套件补 `synth_classes.cpp` 进编译列表
  （backend-aarch64 另补绑定源，因 `find_class` 需链接）。

### 套件（新增断言数）

- sema 107/107（+58；45 个新测试函数：匿名类 Runnable/OnClickListener
  点号形态/多方法计数/多方法接口/签名名不符/签名参数不符/final 基类/
  类基正常/类基重载/类基无此方法/类基 final 方法/类基 static 方法/嵌
  套一层正常/嵌套超层/捕获只读/无捕获/捕获 #引用点/捕获局部遮挡/捕获
  写回/捕获后赋值/`this`/super 作值；lambda 调用实参/无类型参数/变量
  初始化/块体/未知目标/参数个数不符/参数类型不符/多方法目标/捕获只读/
  捕获写回/构造器实参；生命周期 onCreate/super 调用/#引用点/类体形态/
  参数类型不符/2 参/非 void 返回/缩小可见性/public 放宽/重复覆写/非
  Activity 类/生命周期体外 super/super 参数个数不符；暴露内类解析
  bug，已修）。
- hir 25/25（+12；4 个新黄金：`java_anon_runnable`（合成类 +
  `合成创建`）、`java_anon_onclick`（捕获字段 `__capref_0`/`__cap_n`
  + 创建点取值 `本对象.标题, n` + binding 调用）、`java_lambda`
  （$1/$2/$3 三合成类，表达式体 `返回 42`）、`java_lifecycle`
  （`[生命周期覆写]` + `super.onCreate` + `本对象.标题`）；类基匿名
  类、lambda 捕获、`this`、类体生命周期覆写子串断言）。
- ir 68/68（+21；4 个新黄金 `*.tir`（SynthNew/call_super/合成类节）；
  9 个校验变异：SynthNew 合法/未知类 → TD-I-101/实参数量 → TD-I-103/
  捕获类型 → TD-I-103/合成字段读未知字段 → TD-I-101；CallSuper 合法/
  接收者错类 → TD-I-103/无接收者 → TD-I-101/实参数量 → TD-I-103；暴
  露校验器子类型兼容缺口，已补 `value_compatible`）。
- dex 964/964（+79）：carrier 150/150（+51；合成类骨架精确码元
  （`<init>` 8 码元：invoke-direct + iput + iput-object + return-void）、
  字段标志 0x12、功能方法桩体、生命周期覆写标志/描述符/行号、仅合成
  类亦建 Activity、TD-D-121 绑定分支/骨架分支、带参父类构造 →
  TD-D-109）；emit 707/707（+21；合成 DEX 过独立校验器、`<init>`/run/
  onCreate 精确码元与寄存器数、两次发射逐字节一致、iput 越界 →
  TD-D-114 自验项 61）；verify 107/107（+7；合成 DEX 好例通过、iput
  越界 → 校验项 131、iput 改未知 opcode → 校验项 60）。
- 其余套件数不变：native 567、binding 105、cli 73、lexer 7、manifest
  109、packaging 179、parser 9、permission 5、runtime 490、e2e 1。

### 已知遗留（W4 接管，不修）

- 合成方法体代码生成：功能方法与生命周期覆写在 DEX 侧现为桩体；W4
  把 IR 体编译为 Dalvik 码（合成方法归属、两后端接线）。
- IR `CallBinding` 仍丢 receiver 操作数（W2 遗留）；Java `new T(args)`
  的 `<init>` 调用仍是 W4（W3 只把实参留在 SyntheticNew 操作数里，
  `super_ctor_arg_count` 拆分供 W4 用）。
- 捕获 effectively-final 只在同一体/跟踪器生命期内核对：生命周期体
  的跟踪器看不到包围结绳方法在 @code 块之后的赋值（跨方法缺口）。
- 捕获字段类型无 DEX 形态（Task/Ptr）→ TD-D-107；校验器子类型只认直
  接接口/父类与普通类基链，接口超接口与 Java 超链多步不认。
- 字段初始器等非方法上下文无跟踪器，捕获检查在彼处跳过（边界）。

## W4：@code 合成方法与两后端接线（sema → HIR → IR → 原生 JNI / DEX Dalvik）

### 交付

- 全量套件 **2759/2759**（W3 基线 2709，+50）：sema 115（+8）、
  hir 32（+7）、dex 999（+35：carrier 150、emit 707、verify 107、
  ir_to_dalvik 35 新）；其余与 W3 一致：native 567、binding 105、
  cli 73、ir 68、lexer 7、manifest 109、packaging 179、parser 9、
  permission 5、runtime 490、e2e 1。
- 链路：sema（多 return 类型一致 TD-F-515、生命周期体禁引包围局部
  TD-F-511、字段初始器补捕获跟踪器、Java 局部遮挡成员）→ HIR
  （`HirCodeHolder` / `CodeMethodCall`，@code 块抽为 `$code$<N>` 静
  态方法，classic-for `continue` 改走 step_bb）→ IR（`IrOp::CallCode`
  / `IrOp::LoadClass`、`IrCodeHolder`、CallBinding 补接收者、
  `new T(args)` 发 CallBinding `<init>`、校验器接绑定表走 Java 超链）
  → 原生（isel `emit_code_call` 经 Activity 类加载器调静态合成方法，
  `td_jni_load_app_class`）/ DEX（`ir_to_dalvik.*` 把 IR 体编译为
  Dalvik 码，功能方法/生命周期覆写/$code 方法均真码，桩体删除）。
- 端到端：`examples/code-a-demo/`（try-catch-finally + 匿名类
  Runnable + 生命周期覆写 onCreate 三形态同一程序），构建出 APK
  （57,545 字节，SHA-256
  7945c3af24672693a37f91acf2083c20fc7e0b2f0aa8439f414ae43136244267，
  verify-apk 通过；DEX 含 `$Code` 持有类 `$code$0/$code$1`、匿名
  Runnable `run`、onCreate 覆写、setTitle），e2e 脚本并进第二断言。
  主机全绿只是 provisional；真机验证（W12）由用户执行，预期 logcat
  输出“计数 11”。

### 新诊断码定稿（全仓核对空闲，C-18）

- **TD-F-515**：@code 块多 return 分支类型不一致。核对：TD-F-501–
  514 已占用（513 不可达 catch、514 catch/throw 类型错误，sema.cpp
  有代码），515/516 全仓无代码使用；W2 报告曾暂定 514 为多 return，
  系笔误，现正为 515。`return;` 计 void，`return null;` 不约束类型。
- 其余皆复用既有码：TD-F-511（生命周期体引用包围结绳局部/参数、
  生命周期体内 valued return）、TD-F-510（捕获后赋值）、TD-F-402
  （#mem/#expr 复杂/#get 异类/#set 作 $code 参数）、TD-F-403（@code
  后带标记，W1 已定）、TD-D-107（合成字段/签名无 DEX 描述符；
  Task/Ptr 捕获仍此口径）、TD-D-109（合成类父类构造实参数量与类型
  不一致；“父类无此 <init>”在载体层因 fixup 自证已不可达，存在性由
  HIR 的 `<init>` 决议把关）、TD-D-121（持有类与用户类重名）、
  TD-D-114/115（发射器自验/校验器失败）、TD-I-101/102/103、
  TD-N-201（原生侧 B 形态 CallBinding 仍拒）。

### W2/W3 遗留处置（9 条，逐条）

1. **合成方法体代码生成**：已修。新增 `src/backend-dex/ir_to_dalvik.*`
   （IR→Dalvik 编译器，约 1900 行，opcode 拼写独立于发射/校验两表，
   D-INT-30）；功能方法、生命周期覆写、$code 持有类方法均经它编译，
   W3 桩体（`stub_return_code` / `stub_min_registers`）已删。
   `<init>` 仍由模板手写（fill_synthetic_methods）。
2. **IR `CallBinding` 丢 receiver**：已修。`lower_call_expr` 的
   is_binding 分支与 `lower_code_call` 的绑定分支均把接收者作
   operands[0]、接收者类型前置进签名 params（校验器要求 operands ==
   params）；金标见 `call_binding bind2:<init>` /
   `bind3:setOnClickListener`。
3. **`new T(args)` 的 `<init>` 调用**：已修。HIR 侧
   `resolve_java_method` + `resolve_java_class` 决议 `<init>`（仅当
   类有 `<init>` 记录时；无则保持旧 Alloc 形态；有但无匹配 → TD-I-102）；
   IR 侧 Create 发 CallBinding `<init>`（接收者 + 实参）；父类构造实
   参做实：HIR/IR 新增 `super_ctor_arg_types`，`<init>` 描述符含之，
   fill 发 invoke-direct（≤5 实参 35c，否则 /range）；`new T[n]` 数组
   创建经 HIR `length` 字段做实（多维非空 → TD-I-102）。
4. **捕获 effectively-final 跨方法缺口**：已定（fail-closed）。
   生命周期体引用包围结绳方法局部/参数 → TD-F-511（生命周期在
   Activity 上稍后运行，无法捕获结绳局部；只许字段 #引用点与自身
   参数）。事件块的生命周期静默丢失是 W3 bug，HIR `lower_class` 已
   修（亦扫描 EventBlockDecl 体）。
5. **Task/Ptr 捕获无 DEX 形态**：明确报错口径，无代码改动。
   TD-D-107 仍为该口径（`ir_type_descriptor` 对 Task/Ptr 返回空 →
   “合成字段类型无 DEX 描述符”）；全仓核对 TD-D-107 各使用点，含义
   一致。
6. **非方法上下文（字段初始器）无捕获跟踪器**：已修。
   `attribute_field_init` 现建 `JavaCaptureTracker` 并调
   `java_capture_finish`（与方法体同口径）。
7. **classic-for `continue` 不穿越 Try**：已修。HIR Loop 增
   `loop_step_stmt`（classic-for 的更新语句进此槽，不再追加进体）；
   IR Cond 循环有 step 时建真实 `step_bb`（continue 目标），体落入
   step，step 再跳条件；`rewrite_continues_in_hir` 已删（它跳过 Try
   节点，致 `continue` 在 try 内跑 finally 却跳过更新；前置更新则
   顺序错）。现顺序：finallys → 更新 → 条件（Java 序）。
8. **`this` 作调用接收者/实参按包围类核对**：部分做实。IR `this_value`
   改按槽位声明类型取接收者（$code 方法的接收者参数是包围类类型，
   校验器 load_local 要求结果类型 == 槽位类型）；sema 侧 `this` 在
   匿名体内的映射（到合成实例）仍遗留，仅当 `java_synthetic_class`
   为空时适用旧口径。
9. **接口超接口与 Java 超链多步须绑定表**：已修。`verify_ir` 增可选
   `BindingTable*` 参数，驱动层传 `&bindings`；`is_subtype_of` 有
   绑定表时走 Java 超链与接口传递闭包（visited 集防环）；无绑定表时
   保持旧直接匹配（IR 测试传 nullptr）。

### 设计偏差（逐条）

1. **校验器放宽 invoke-static 跨类（项 67）**：ART 允许跨类静态调
   用，发射器无此检查；W4 的 @code 静态 Java 调用须跨类。`dex_verify`
   两处（35c 0x71、/range 0x77）删同类检查；invoke-super 同名同
   proto（项 66）保留。
2. **合成方法参数命名/去重/顺序**：设计未定细节。参数按源名命名
   （标识符/#name/#this），#cls/#ncls 为 `$cls$<N>`；按同一性去重
   （局部/字段/访问器按 Symbol*，接收者按 "this"，#cls 按二进制名）；
   顺序为首次出现顺序（源码序遍历）。
3. **#mem/#expr（复杂）/#get（异类）/#set 作 $code 参数 → TD-F-402**：
   S3-N4 全文更宽；这些形态须 IR/解析器工作，超出 W4，抽取时报
   TD-F-402。#mem 仅限包围类结绳字段（调用点 FieldRead），#get 仅
   限无类部或类部 == 包围类的结绳访问器。
4. **语句位 @code 返回值丢弃；非 void 方法内的 valued return 不抽取**：
   A 形态 @code 在语句位，返回值由调用方丢弃；valued return 在非 void
   方法内时不抽取（内联降法，return 透传到包围方法；要取 $code 返回
   值用 B 形态）。
5. **包围局部/参数的赋值/自增/自减不抽取**：参数按值拷贝，写回会丢；
   含此类写操作的 @code 块内联降法（原 W4 前行为）。
6. **生命周期体引用包围结绳局部 → TD-F-511**（fail-closed，见遗留 4）。
7. **未覆盖的 throw 补隐式 catch-all 重抛 try**：DEX 编译器对不在
   任何 try 区内的 Throw 补一条覆盖正常代码区的 catch-all try +
   处理块（move-exception + throw），满足发射器自验项 59 / 校验器
   项 128，同时保留 §3.5 的 JNI 异常通道。
8. **内联 finally 在 try 区内的局限**：finally 抛出的异常会被路由到
   catch 处理器（Java 会直接外传）；W2 内联 finally 设计所致，已知
   局限。
9. **原生侧 B 形态 CallBinding 仍 TD-N-201**：原生 JNI 降法只做
   CallCode；CallBinding 的原生降法不在 W4 范围。权限演示无 @code，
   故不受影响。
10. **CheckNull/CheckBounds 在 DEX 编译器内跳过**：Dalvik 在解引用
    时自抛 NullPointerException / ArrayIndexOutOfBoundsException，
    异常类型相同。
11. **`ir_type_descriptor` / `ir_signature_descriptor` 提升为共享 IR
    辅助**（ir.h/ir.cpp）；synth_classes.cpp 内相同的本地拷贝已删。
12. **0x16/0x17 const-wide 表勘误**：0x16 = const-wide/16（2 码元），
    0x17 = const-wide/32（3 码元）；W3 桩体与两 opcode 表均曾把 0x17
    误标为 const-wide/16（2 码元），已正；两处 five-forms 夹具改用
    0x16。
13. **W2 报告笔误正**：多 return 不是 TD-F-514（514 是 catch/throw
    类型错误），是 TD-F-515（见新诊断码）。
14. **B 形态 Assign 分类修（解析器）**：RHS 须含顶层 `(`（调用）才
    是 B 形态，否则为 A 形态 Java 赋值（`#计数 = -1`、
    `x = #错误<码>` 现解析为 Java 赋值；golden
    `code_a_try.ast.txt` 已更新）。
15. **B 形态调用接收者为普通 Java 局部时为 A 形态**：`r.run()`（r 是
    Java 局部）曾误判为 B 形态调用，IR 报“无接收者”；现 Call 分支要
    求接收者含 # 或为裸调用（`foo()` 仍为 B，golden 为证）。
16. **B 形态 #引用点比对去空格**：`join_token_text` 在 token 间插空
    格（`# this` / `# 标题`），脱糖比对前去掉 `#` 后紧跟的空格（字符
    串字面量实参不动）；接收者与实参均修。
17. **B 形态绑定查找走父类链**：`#this.setTitle(...)`（setTitle 在
    父类 Activity 上）曾因只查包围类本身而决议失败。现
    `find_binding_method_on_chain` 走结绳 base_class 链，遇内置
    `活动` 桥接 `android/app/Activity`，再走绑定超类链
    （ClassRecord.super_name）。
18. **DEX 绑定调用按类序号决议**：binding_id 的 N 是类序号
    （bind<N>:成员）；DEX 编译器先按序号取类，接收者类型法对结绳类
    接收者失效（接收者是结绳类，方法在 Java 父类上）。
19. **DEX 绑定调用重载决议**：按名取首个同名方法会错（
    `NumberFormatException("bad")` 的 `<init>` 取成 `()V`，自验 48
    报错）。现按元数过滤 + 类型相容打分（精确 > String→CharSequence/
    Object、子类→父类、数值加宽），无匹配回退首个。
20. **DEX 方法内字符串字面量是 java.lang.String**：IR 曾一律降为
    CallNative `td_string_from_utf8`（结绳 Text）。现 FuncState 增
    `is_dex`（合成类/$code 方法/生命周期覆写），DEX 方法内字符串降
    为 IrValue StringLit（DEX 编译器发 const-string）；原生方法不变。
21. **原生后端跳过生命周期覆写**：生命周期覆写是 DEX 方法（含
    super 调用），原生后端不编译（isel 拒 CallSuper，TD-N-201），
    亦不导出其符号；DEX 后端从 ir.functions 读
    is_lifecycle_override 编译。
22. **CallCode 符号形态统一为 `code<N>:$code$<M>`**：IR 侧曾漏尖括
    号（`code0:`），isel 与 `collect_jni_cache_site_ids` 按注释
    `code<0>:` 解析；现 IR 侧补尖括号，4 个 IR 金标已更新（含字符串
    表新增的三条 intern 记录）。
23. **DEX 编译器 LoadLocal/StoreLocal 查槽号**：曾查
    `inst.result.id`（目标临时值），应查 `inst.slot`（IR 侧
    load_local/store_local 设 slot）；ir.h 注释已正。
24. **DEX 编译器字段/静态/实例化 fixup 偏移**：`off = pc()` 曾在
    legalize4 之前取；legalize4 发 move 推进 pc，致字段引用 fixup
    写到指令位（自验 29，未知 opcode 0x03）。现 emit_field_access /
    emit_static_access / new-instance / new-array / IsInstance /
    const-class 六处均在 legalize4 之后取 off（CheckCast 与
    emit_invoke_call 本就顺序正确）。
25. **fill_synthetic_methods 防卫 count/types 不一致**：测试手写 IR
    曾设 `super_ctor_arg_count = 1` 但 `super_ctor_arg_types` 为空，
    按 count 下标空向量段错误（139）。现不一致报 TD-D-109；“父类无
    此 <init>”在载体层因 fixup 自证已不可达（存在性由 HIR 把关），
    故该测试改测不匹配情形。

### 实现决策（补充设计未定处）

- **抽取点 HIR 层**（`HirBuilder::lower_stmt`）：结绳方法内的 A 形态
  @code 块（全 Java 语句的 BlockStmt 或单个 Java 语句）抽为持有类
  `<包>/<类>$Code` 的静态方法 `$code$<N>`（N 按源码位置排序），原语
  句变 CallCode；B 形态 CodeStmt 走既有 CodeCall → CallBinding 路
  径不变；值位 CodeExpr 不变；生命周期体与匿名类体不抽取（已是 DEX
  方法），`in_java_code` 标志防重抽；仅含生命周期方法的块不抽取。
- **参数收集（HIR 时，sema 写回为准）**：源码序遍历 + Java 局部作用
  域栈；参数 = 全部 #引用点出现 + 解析到包围方法局部/参数的裸标识
  符 + 用到 `this`/字段访问时的接收者参数；#sys 折常量、#错误为体
  内 catch 变量，均不作参数；#name 到字段不作独立参数（$code 体内
  FieldRead 接收者字段）；#name 到类折为 StringLit（类全名）；不下
  降进匿名/lambda 体（读 sema 写回的捕获，包围结绳局部作 $code 参数）；
  包围局部重绑定（has_enclosing_rebind）时不抽取。
- **返回值**：首个非 null 记录的 return 表达式类型；无 return 为
  void；仅 `return null;` 为 Object 类型。
- **新 IR 操作**：`IrOp::CallCode`（符号 `code<站号>:$code$<M>`，站号
  模块内顺序；原生 isel 加基数 10000（`kJniCodeSiteBase`）得 .bss 槽，
  与 CallBinding 的 `TD_JNI_CACHE_COUNT + N` 区分）；
  `IrOp::LoadClass`（类名 = 二进制名；原生走
  `td_jni_load_app_class`，DEX 发 const-class 0x1c）。IR 构建 CallCode
  时 intern 三个字符串（持有类点分名、方法名、描述符），isel 按内容
  扫描字符串表取偏移。
- **原生侧 CallCode**：`emit_code_call`（isel.cpp）：实参先物化到临时
  栈区（`td_jni_env` 是调用，会 clobber  caller-saved 寄存器），再取
  env、经 Activity 类加载器取持有类（`td_jni_load_app_class`，
  C-2）、NewGlobalRef 缓存、GetStaticMethodID（C-6）、
  CallStatic<Type>MethodA、异常检查（§3.5 通道）；类加载 NULL 时跳
  过调用、结果置零（C-N40 哲学）。`td_jni_load_app_class`（runtime）：
  env 经 `td_jni_env()`，activity 经 `g_td_activity->clazz` →
  GetObjectClass → getClassLoader → loadClass（点分名），返回局部引
  用（CallCode 的初始化自做 NewGlobalRef；LoadClass 直接用局部引
  用），失败时 describe-then-clear（`td_jni_failed`）并置 last error。
  JNI 偏移表补齐静态调用全返回类型（CallStaticBooleanMethodA 952、
  Byte 976、Char 1000、Short 1024、Long 1072、Float 1096、Double
  1120；I16/U16 走 Short，非 Char，与实例分支一致；已对 JDK jni.h
  核对）。
- **DEX 编译器寄存器布局**：v0–v2 scratch，v3+ 值寄存器（临时/局部
  顺序分配，wide 对齐偶数），invoke 区（最大调用实参数），ins 寄存
  器在末尾（参数，this 居首）；35c（≤5 实参且至多 3 个需 scratch
  合法化）否则 /range（连续 invoke 区，wide 占两格）；单一 return
  收尾；try 区按布局连续段分区；debug_info 用 `debug_positions`
  （多点形态，单调过滤防倒退行号，见 dex_emit）。
- **DEX opcode 表**：发射器与校验器两表独立拼写（D-INT-30），均补齐
  编译器所发全部 opcode（move/const/const-wide/const-string/
  const-class/check-cast/instance-of/array-length/new-array/cmp/if/
  aget/aput/iget/iput/sget/sput/invoke/neg/not/转换/算术 23x）。
  0x17 是 const-wide/32（编译器用 0x16 作 const-wide/16）。
- **测试基建**：DEX 套件新增 `ir_to_dalvik.cpp` 进 BACKEND_DEX 源表
  与 `test_ir_to_dalvik`（35 断言：手写 IR 直接编译、分支、未覆盖
  throw 补隐式 catch-all、端到端合成 run、跨类 invoke-static 项 67
  松弛）；packaging 与 backend-aarch64 套件补 `ir_to_dalvik.cpp`
  （synth_classes 调 `compile_ir_to_dalvik`，否则链接失败）；
  e2e 脚本并进 code-a-demo 第二断言（android.jar 按驱动同序定位：
  TIECC_ANDROID_JAR → ANDROID_HOME → 内置回退）。

### 套件（新增断言数）

- sema 115/115（+8；多 return 类型一致 TD-F-515、生命周期体禁引
  包围局部 TD-F-511、字段初始器捕获跟踪器、Java 局部遮挡成员等）。
- hir 32/32（+7；@code 抽取 7 测试：持有类/方法编号/参数顺序/
  #cls 参数/valued return 不抽取/重绑定不抽取/事件块生命周期；4 个
  Java 金标更新为抽取形态）。
- ir 68/68（数不变；4 个 Java 金标更新：原生函数现为 `call_code
  code<0>:$code$0`，$code 体进 code holder 节；`new IOException()`
  发 `call_binding bind2:<init>`；lambda 金标 receiver 进
  operands[0]）。
- dex 999/999（+35）：carrier 150/150（功能方法/生命周期覆写现为真
  编译码，registers_size 改为编译值 run=4/onCreate=5；
  `test_synthetic_init_super_args_td_d_109` 改测 count/types 不匹配；
  <init> 仍模板手写）；emit 707/707（opcode 表补齐；onCreate 寄存器
  期望 2→5）；verify 107/107；ir_to_dalvik 35/35 新（见实现决策）。
- 其余套件数不变：native 567、binding 105、cli 73、lexer 7、
  manifest 109、packaging 179、parser 9、permission 5、runtime 490、
  e2e 1（脚本内含问候 + code-a-demo 两断言）。

### 已知遗留（W5 接管 / 本轮发现的缺口，不修）

- **裸 Java 静态调用 sema 未解析**：`Integer.parseInt("abc")` 报
  TD-F-301（`check_java_expr` 的 IdentifierExpr 分支不走
  `resolve_java_type_name`；脱糖静态检测亦须 Class Symbol）。演示
  避开静态调用（try 用 `throw new`，整数转文本用结绳 if/else）。
  W5 或后续议题。
- **结绳方法体内裸字段名不降为 FieldRead**：`计数 = 计数 + 1`（裸
  字段名）在普通方法体内降为 Local，IR 报“无槽位”（TD-I-102）；须
  写 `本对象.计数`。既有缺口（@code 体内已有 W4 的裸字段 FieldRead
  处理），不在 W4 范围；演示已改显式 `本对象.计数`。
- **W3 偏差 7 剩余部分**：sema 侧 `this` 在匿名体内映射到合成实例
  （`this` 作调用接收者/实参时）仍按包围类核对；IR 侧 `this_value`
  槽位类型修已做。
- **内联 finally 在 try 区内的局限**（见偏差 8）：finally 抛出的异
  常路由到 catch 处理器，Java 会直接外传。
- **DEX 绑定调用重载决议的近似**：按元数 + 类型相容打分；多重载同
  元数且类型均相容时取首个（未做完整 Java 重载决议，见设计 §3.4）。
- **B 形态实参求值顺序**：`lower_code_call` 先降实参后降接收者
  （B 形态接收者/实参皆无副作用的 #引用点/字面量，故无实际影响；
  Java 的接收者优先顺序仅对有效应接收者有意义，B 形态表达不了）。

## W5：DEX 扩展（发射器 E-1–E-7 + 校验器新增项 + 载体模板 5 类 + JS 接口类 + RegisterNatives 扩展）

### 交付

- 全量套件 **3173/3173**（W4 基线 2759，+414）：native 593（内部
  550 + external 43；external 曾因 golden 未更新失败 3 项，更新
  后全过）、binding 105、
  cli 73、dex 1251（+252：carrier 319、emit 758、verify 135、
  ir_to_dalvik 35）、hir 33（+1）、ir 69（+1）、lexer 7、manifest 109、
  packaging 179、parser 9、permission 5、runtime 619（+129）、
  sema 120（+5）、e2e 1。完整输出见 `~/workspace/w5-full-run.log`。
- E-1–E-7 落实（逐条）：
  - **E-1 注解发射：已落地**。`annotations_directory_item` +
    `annotation_set_item` + `annotation_item` + 零元素
    `encoded_annotation`；map 登记 0x2004/0x2007；注解类型须在绑
    定表里可查，否则 TD-D-116；map 登记 0x2006 的条件仍是“某
    class_def.annotations_off 非 0”（C-11）。发射器自验新增 62
    （目录/集/项交叉一致）、校验器新增 132（深层解析 + map 首偏
    移核对）。
  - **E-2 接口：已落地**。类可声明实现的接口（interfaces
    type_list，逐项 align4 的例外保留）；载体类实现平台接口时签名
    须与绑定表一致（TD-D-111 父类/接口存在、缺方法 BND-134、描述
    符不符 TD-D-117；任一失败该类整类跳过并报用户，不静默缺类，
    §11 R9）。发射器自验新增 63、校验器新增 135。
  - **E-3 try：查漏补缺**。W2 的 DEX 编码与校验断言已落地，本轮
    只贯通 IR→code_item 链路：手建带 try 的方法 + 多点
    debug_positions → 发射 → 独立校验，catch-all 仍编为 handler
    size 0x00（AOSP 规范；设计 §4.1 E-3 写的 NO_INDEX 是错的，
    见偏差 1）。
  - **E-4 多点 debug_info：查漏补缺**。状态机 W2/W4 已实现完整
    规则并复用；本轮加多点编码逐字节测试（ADVANCE_PC/LINE 跳变、
    入口 SET_PROLOGUE_END、出口 SET_EPILOGUE_BEGIN）与校验器新增
    134（行号单调不减）；模板方法仍为单点 debug_info（固定形态
    体只有一行映射点，正确）。
  - **E-5 多类发射：已落地**。7 类同发（Activity + 模板 5 类 +
    JS 类）→ 发射 → 独立校验：class_defs 按 class_idx 排序、
    Object.<init> 等方法引用去重、两次发射逐字节确定。
  - **E-6 字段/方法数扩展：计数与报错已落地，边界成功未覆盖**。
    65,537 方法引用 → TD-D-102、返回空；恰 65,536 引用的成功发
    射未在套件内覆盖（性能原因，见遗留 1）。method/field 上限仍
    65,536，不改；超限走 W7 multidex，不静默截断。
  - **E-7 字符串与类型扩展：已落地**。MUTF-8 规则不变；合成名
    `$code$12` 与 `Foo$12`、含 `$` 的类型描述符
    `Ltest/Foo$12;` 发射 + 独立校验通过（$ 为普通 ASCII）。
    发射器自验新增 64、校验器新增 133（只查定义类/定义方法；
    类型表里的平台内部类如 `TextToSpeech$OnInitListener` 不查）。
- 载体模板 5 类（模板仍是数据，只加表行）：`TieDirectWebViewClient`
  （onPageFinished、onReceivedError、shouldOverrideUrlLoading）、
  `TieDirectWebChromeClient`（onProgressChanged、onJsAlert/onJsConfirm，
  只转事件、不替用户弹框）、`TieDirectTtsInitListener`（onInit）、
  `TieDirectTtsProgressListener`（onStart/onDone/onError，按
  utteranceId）、`TieDirectOverlayListener`（onTouch，
  ACTION_DOWN/MOVE/UP）。方法体为固定形态转发代码（调 native 方法
  → 事件分发器，沿用第 2 段 §1.2.2 的注册表键与调用约定）；每个
  模板类的方法签名须与绑定表一致（见 E-2）。
- JS 接口类（设计 §4.3，Option A）：用户侧结绳类的方法显式标注
  `@JavascriptInterface` 才暴露；编译器为该类生成 DEX 载体形态：
  方法上发射 `RuntimeVisibleAnnotations`（注解类型
  `Landroid/webkit/JavascriptInterface;`），方法体为转发代码
  （JS 调用 → native 方法 → 结绳方法体）；返回值只许 Java 基本类
  型、String、void，对象返回值报 TD-D-116；实例由运行时持有全局
  引用防 GC（16 项持有表，Activity 销毁时删全局引用，与接收器注
  销同一钩子，C-8）。`addJavascriptInterface` 调用本身走绑定声明
  （编译器不替用户调）。JS 接口方法的调用线程是 WebView 的 JS 线
  程（非主线程）——方法体内不得直接碰 UI，已写进演示工程注释与本
  节；per-app 调用点与 Tie 方法分发表是 W6 的事（见遗留 3）。
- RegisterNatives 扩展（设计 §4.4）：新增 11 个转发 native 方法
  一律显式 `RegisterNatives`，注册点仍是 `td_input_init` 里的
  `td_register_carrier_natives()`（现 14 个：旧 3 + 新 11）；注册
  表与载体模板表同步维护（套件覆盖对照，见套件一节）；探查按
  access_flags 分 static/instance（静态用 `GetStaticMethodID`
  槽位 113，miss 时先打异常原文再清，再记 `not declared, skipped`
  日志）；`JNI_OnLoad` 不做注册（C-1）；新增缓存项
  `MotionEvent.getAction()I` 在 `td_jni_init_cache()` 里填充
  （槽位 8，`TD_JNI_CACHE_COUNT` 8→9；填充失败即 `td_panic`，
  S2-N33 口径）。
- sema → HIR → IR 标志贯通：`Symbol.is_js_interface`（方法上的
  `@JavascriptInterface` 才置位；类/字段上的同名标注不置位）→
  `HirFunction.is_js_interface` → `IrFunction.is_js_interface`
  （JS 方法仍是原生方法，不走 `is_dex`）；`"JavascriptInterface"`
  进 `is_known_annotation`，未知注解仍报 TD-F-303。

### 新诊断码定稿（全仓核对空闲，C-18）

- **TD-D-111**：载体类父类/接口不在绑定表。**首次代码使用**——
  第 2 段预留（carrier_templates.h 旧注“第 3 段父类核对”），W4
  未做，W5 落地（carrier_templates.cpp:1097/1105 两处：父类与接
  口各一）。核对：此前全仓除文档注释外无代码使用。
- **TD-D-116**：新码（设计附录 A.2 已定）。两处含义：(a) JS 接
  口方法返回/参数类型不被允许（对象/数组返回值、静态 JS 方法，
  carrier_templates.cpp:991/1002/1012）；(b) 注解发射失败——注
  解类型不在绑定表 / 描述符非法（dex_emit.cpp:1083/1091/1099）。
  核对：此前全仓无代码使用。
- **TD-D-117**：新码（设计附录 A.2 已定）。载体模板方法在绑定表
  里但描述符不一致（沿用 TD-D-110 的口径；**TD-D-110 本身代码
  仍未使用**，只存在于文档）。核对：此前全仓无代码使用。
- **BND-134**：第 2 段已有码（android_jar.cpp 9 行平台表核对），
  W5 新用于载体模板平台校验：必需的平台方法签名缺失，缺一行报
  一个，该载体类整类跳过。套件内仅否定测试出现 1 个（见下）。
- 其余皆复用既有码：TD-D-102（方法引用超 65,536）、TD-D-107
  （描述符非法）、TD-D-112（debug_info 行号倒退）、TD-D-114/115
  （发射器自验/校验器失败——校验项 132–135 均报 TD-D-115，项号
  在文案里）、TD-D-121（JS 类二进制名冲突）、TD-F-303（未知注解；
  与“默认参数缺失”共用同一码，第 2 段既有）。
- **TD-F-516**：仍空闲未用（W2 报告曾暂定为字符串 `==` 警告，
  从未落地；本轮核对全仓零命中，不占用）。
- 发射器自验新增项 62/63/64、校验器新增项 132/133/134/135——
  均为内部检查编号（接 W2/W3 之后：此前 1–131 已用，56/67/108/109
  空闲未动），不占新诊断码。

### 平台方法签名缺失情况（BND-134，逐条）

- 套件内：**1 个**，只在否定测试
  `test_platform_missing_method_bnd_134_skips_class` 里：手建绑
  定表删掉 `WebViewClient.onPageFinished` → 恰 1 个 BND-134，
  `TieDirectWebViewClient` 整类跳过，其余类继续（Activity +
  其余模板类仍建出）。其余平台测试全过（全在场、签名不符
  TD-D-117、缺父类 TD-D-111、无 jar 跳过）。
- 真实 android.jar：2026-12-03 经 `javap` 核对，
  `~/workspace/aster-tiecode-plugin/tools/android.jar` 内 5 类
  模板的全部方法均在（WebViewClient 3 个、WebChromeClient 3 个、
  OnInitListener 1 个、UtteranceProgressListener 3 个、
  OnTouchListener 1 个，另 `JavascriptInterface` 注解类与
  `WebView.addJavascriptInterface` 均在），**预期 0 个 BND-134**。
- 未做：真实 jar + 模板类的端到端驱动校验（套件只用手建表；
  cli 的 `build-apk-android-jar-ok` 只建问候程序，不触发模板类；
  permission-demo 构建不传 `--android-jar`，走跳过分支）。见遗留 2。

### 设计偏差（逐条）

1. **E-3 设计文本错（设计 §4.1 E-3）**：设计写 catch-all 编码为
   `type_idx = NO_INDEX (0xffffffff)`，是错的。AOSP 规范：纯
   catch-all 编码为 handler size 0（sleb128 0x00）。W2 已按规范
   落地，本轮只做查漏补缺（E-3 测试断言 size 字节 0x00），不改
   设计方向。
2. **Activity 锚点规则（设计未言明）**：任一载体类都牵出
   `TieDirectActivity`——运行时经 Activity 运行时类名派生各载
   体类的点分名，再经其类加载器 loadClass（D-INT-42 的派生形
   态）；无 Activity 时派生无从谈起，native 注册不到类。接收器
   走同一派生路径，故只建接收器的应用同样缺锚点：**第 2 段潜伏
   缺口**（接收器单建的应用在运行时解析不到接收器类），本轮一
   并关闭。两处旧测试随之改动（`test_broadcast_event_builds_receiver`
   与 `test_binding_ref_triggers`：类数 1→2，Activity 在前）。
3. **校验项 134 比 ART 解码严**：ART 只要求 debug_info 能解码，
   行号倒退在 ART 侧是未定义行为；本轮按发射器不变量收紧——行
   号单调不减是 `emit_debug_info` 的既有保证（TD-D-112），校验
   器以项 134 独立复核（D-INT-30：检查与发射零共用代码）。
4. **平台校验触发条件（设计未言明无 jar 时怎么办）**：实现定为
   “绑定表无 `java/lang/Object` 锚点即跳过”。驱动仅在
   `--android-jar` 或声明了依赖时加载 jar；无 jar 时表为空，
   若照字面跑校验，每个载体类都报 TD-D-111。**全量回归曾因此
   失败 2 项**（cli `new-permission-demo-builds`、permission
   `test-perm-build-apk`；同期另 3 项失败是 backend-aarch64 external
   golden 未更新，见实现决策），修后全绿；
   回归测试 `test_platform_no_jar_skips_verification`（空表 →
   不报错、两类照常建出）。jar 已加载但缺某类时仍正常报 TD-D-111。
5. **0x2007 注释订正（D-INT-48 纠正：本条原结论是错的）**：W5 当时
   称校验器旧注释“0x2007 不存在”是错的、实为 `ANNOTATION_SET_ITEM`，
   并据此把 0x2007 写进注释与校验逻辑——该“订正”本身是错的：
   0x2007 在 DEX 规范里根本不存在，annotation_set_item 是 **0x1003**，
   0x2005 是 encoded_array。D-INT-48 已把发射器常量、校验器三处
   与测试断言全部改成 0x1003（见报告末尾 D-INT-48 一节）；本条原文
   保留作教训，不再改写历史。map 循环只对九类 G14 段断言对齐的既有
   行为不变（0x1003 与 0x2004 同 0x2007 一样不须 4 字节对齐）。
6. **项 132 的 set_off==0 合法**：注解目录里集偏移 0 即“该字段/
   方法无注解集”（规范允许；旧测试 `craft_ann_dir_dex` 正是此
   形态）。项 132 初版曾拒 set_off==0，测试失败后按规范修正
   为跳过、不计入 map 核对。
7. **JS 类不牵 Activity；per-app 调用点是 W6 的事**：JS 方法名
   与签名随应用而变，无法进静态注册表。本轮交付通用 helper
   `td_register_natives_for_class`（按点分名加载类 +
   RegisterNatives，返回注册数）与 16 项全局引用持有表
   （`td_js_interface_hold` / 销毁时全释放）；per-app 调用点与
   Tie 方法分发表是 W6 的工作。
8. **E-6 边界成功未覆盖**：见遗留 1（性能原因，非语义缺口）。
9. **type_list size 是 u32（测试初版误按 uleb 读）**：DEX 规范里
   type_list 的大小字段是 4 字节（D-INT-37 的 d8 实测“6 字节项
   后补 2 字节”即 4+2）；发射器（`put_u32_at`）与校验器
   （`rd32`）均正确，是测试的等长补丁读法错了，已修正。
   另：class_def 里 interfaces_off 在 +12（+8 是 superclass_idx），
   测试初版取错偏移，已修正。
10. **模板方法体细节以实现为准（测试初版三处算错，已修正）**：
    move-result 复用已死的 this 槽 v2（非 v3/v5）；/range 洗牌时
    对象型参数用 move-object（0x?07）而非 move（0x?01）；
    outs_size = max(调 super 的 ins，native 参数寄存器数)
    （如 onPageFinished 为 4 非 3、onReceivedError 为 6 非 5）；
    registers_size = 2 + ins（onReceivedError 为 7 非 8，洗牌不
    另占寄存器）。另：抽象父类方法（TTS progress 三方法）不调
    super，且 `build_ref_tables` 只在 `calls_super` 时收集 super
    引用，故其 super_idx 为 -1 是正确的（测试初版误期望 ≥0）。

### 实现决策（补充设计未定处）

- **转发方法体共享构造器**：`build_forward_method` 一个构造器
  供全部模板覆写方法用。寄存器布局 v0–v1 = mNativeHandle（J）、
  v2 = this、v3.. = 入参（宽类型占 2 格）；体：
  [invoke-super {this, 入参}] → iget-wide v0,v2 →
  invoke-static native {handle, 入参} → [move-result] → return。
  super 只调 void 具象回调（WebViewClient/WebChromeClient 的
  onPageFinished、onReceivedError、onProgressChanged）；布尔回调
  不调 super（super 返回 false 即默认行为，由 native 返回值定
  夺）；抽象父类方法不调 super（调了会抛 AbstractMethodError）。
  native 入参寄存器数 > 5（仅 onReceivedError、onJsAlert、
  onJsConfirm，均为 6 个）时走 invoke-static/range：入参按顺序
  前移一格（目标恒小于源，12x move 之间不互相覆盖），首寄存器 v0。
- **模板方法体逐字节对照数**：`test_template_forward_code_units`
  覆盖 7 个方法（onPageFinished、onReceivedError、
  shouldOverrideUrlLoading、onProgressChanged、onJsAlert、onInit、
  onStart）+ JS `<init>(J)V` 1 个（`test_js_interface_init_code_units`），
  均逐码元对照（含 super/native/field 的表索引代入）；另 4 个
  触发/形态测试断言描述符、calls_super、registers/ins/outs 与
  debug_line 来源；`test_all_templates_together` 对 6 类同发做
  发射 + 独立校验。
- **平台校验走超链**：`find_platform_method_chain` 沿 super_name
  上行 + 接口超接口展开（BindingTable 只做精确类查找，不走超
  链）；名在但描述符不符 → TD-D-117，名也不在 → BND-134。
  JS 类只查父类存在，不查方法签名（其方法是结绳方法，不是平台
  覆写）；合成类/$Code 持有类跳过校验（父类与方法由 HIR/IR 层
  把关）。
- **JS 方法形态**：DEX 侧每方法 native 名 `nativeJs_<方法名>`、
  签名与结绳方法一一对应；`<init>(J)V` 先调 super `<init>` 再把
  handle 存进 mNativeHandle（registers_size 3）；JS 类二进制名
  = 包前缀 + 结绳限定名末段；两 JS 类二进制名冲突 → TD-D-121；
  静态 JS 方法 → TD-D-116（无 this 可绑）。
- **RegisterNatives 同步对照**：运行时测试以 11 行同步表对照
  （类 + 方法名 + 签名 + 函数指针，按注册顺序：
  WebViewClient 3、WebChromeClient 3、TtsInit 1、TtsProgress 3、
  Overlay 1）+ ART 解析循环（14 个全解析）+ loadClass 历史
  （6 个类名）+ 幂等重注册 + 静态探查拦截。`MAX_REG_NATIVES`
  16→32（测试桩：14 初始化 + 2 JS + 1 部分注册 = 17，超 16
  后桩子静默丢弃导致计数断言失败）。`td_carrier_receiver_class`
  重构为通用后缀派生加载器（6 类共用；接收器行为不变）。
- **golden 更新**：`TD_JNI_CACHE_COUNT` 8→9 使原生后端为每个
  程序多发 slot 8（`MotionEvent.getAction`）的两节
  `.bss.__td_jni_class_8` / `.bss.__td_jni_method_8`：
  symbols 86→90、sections 59→61，relocs 仅符号索引重编号，
  disasm/debugline 无实质变化。`--update-goldens` 再生成并逐行
  核对后入库（symbols/sections/relocs 三份）。

### 套件（新增断言数）

- dex 1251/1251（+252）：carrier 319/319（+169；模板 5 类触发/
  形态/逐字节对照、JS 类形态/坏类型 TD-D-116/平台校验 5 测试、
  接收器锚点规则 2 处更新）；emit 758/758（+51；E-1 注解往返正
  负、E-3 try+debug、E-4 多点编码、E-5 七类同发、E-6 TD-D-102、
  E-7 $ 命名）；verify 135/135（+28；项 132–135 正负：可见性/
  type_idx、$ 命名两形态、行号倒退、接口重复/自身/父类）；
  ir_to_dalvik 35/35 不变。
- runtime 619/619（+129；11 模板 native 行 + 2 JS 行进假 JNI 表、
  6 类 distinct 假类对象 + loadClass 历史、缓存槽 8→9、注册 3→14
  同步表 + ART 解析 + 幂等 + 拦截、3 个新测试：
  `test_template_forwarders` / `test_register_natives_for_class` /
  `test_js_interface_hold`）。
- sema 120/120（+5；`@JavascriptInterface` 接受 + 标志置位、
  未标注不置位、未知注解仍 TD-F-303）。
- hir 33/33（+1；`[JS 接口]` 标记恰出现一次）。
- ir 69/69（+1；`[JS 接口]` 标记恰出现一次）。
- native 593/593（内部 550 + external 43，golden 更新后全过）。
- 其余套件数不变：binding 105、cli 73、lexer 7、manifest 109、
  packaging 179、parser 9、permission 5、e2e 1。

### 已知遗留（W6 接管 / 本轮发现的缺口，不修）

- **E-6 恰 65,536 成功发射未验证（性能，非语义缺口）**：
  `build_ref_tables` 在该规模下是二次的（`add_method` 去重线性
  扫描 65k²/2 ≈ 21 亿次 + 方法排序比较器每次调带堆分配 UTF-16
  键的 `string_index`；单建表实测约 35 秒），发射器 class_data
  布局每方法又调两次线性 `method_index`（dex_emit.cpp 约 1148
  行与 1550 行），65,536 引用完整发射实测超过 10 分钟。把查找
  改成二分/索引映射是共享已验证代码的性能改动，超出 W5 的 E-6
  范围（计数与报错），记为后续事项。TD-D-102 失败路径已覆盖
  （65,537 → TD-D-102、返回空，约 35 秒建表一次）。
- **真实 android.jar + 模板类的端到端平台校验未跑**：套件只用
  手建表；javap 核对全部方法在 jar 内，预期 0 个 BND-134；待
  W12 真机验证或后续演示工程覆盖。
- **JS per-app 调用点与 Tie 方法分发表是 W6 的事**：W5 只交付
  `td_register_natives_for_class` + 16 项全局引用持有表；JS 方
  法体目前只记日志 + 返回安全默认值（布尔回调返回 0/false），
  W6 换成事件分发。
- **项 132 的“集内 method_idx 越界”属项 114 已覆盖**：注解目录
  的 field/method 索引范围由项 114 断言（已有
  `test_annotations_directory_indices`），项 132 不重复编号。
- **校验项 134 比 ART 严**（见偏差 3）：行号单调是发射器不变量
  检查；ART 只要求能解码，倒退的行号映射在 ART 侧未定义。
- **W4 遗留未动**：裸 Java 静态调用 sema 未解析、结绳方法体内
  裸字段名不降为 FieldRead、W3 偏差 7 剩余部分、内联 finally
  在 try 区内的局限、DEX 绑定调用重载决议的近似、B 形态实参求
  值顺序（均见 W4 一节）。

## W6：事件与运行时（输入泵 + 14 新事件 + 启动活动并等待返回 + Extras + 多动作接收器 + JS per-app 接线）

### 交付

- 全量套件 **3668/3668**（W5 基线 3173，+495）：native 825（内部
  782 + external 43）、binding 105、cli 73、dex 1257（+6：载体触
  发 `td_start_activity_for_result` / `#获得返回数据` 事件名）、
  hir 33、ir 132（+63）、lexer 7、manifest 109、packaging 179、
  parser 9、permission 5、runtime 805（+186）、sema 128（+8）、
  e2e 1。完整输出见 `~/workspace/w6-full-run.log`。
- 14 个新事件全部落地（§7.1 清单为准，见偏差 1）：事件号按第 1 阶
  段规则（每类自 1 起按声明顺序；`event_number_in_chain` 沿基链
  查找），`stdlib/活动.t` 的声明顺序即事件号；运行时
  `TdActivityEvent` 常量 1–18（ABI，只追加）与 sema 侧 18 项对照
  测试一一对应。订阅沿用 P2-5（窗口/组件容器/自定义组件自动插
  入 `订阅事件()`，其余须显式写，否则 TD-F-311）。

| 号 | 事件 | 参数 |
|---|---|---|
| 5 | 按键按下 | 按键码：整数 |
| 6 | 按键抬起 | 按键码：整数 |
| 7 | 触摸按下 | x：整数，y：整数 |
| 8 | 触摸移动 | x：整数，y：整数 |
| 9 | 触摸抬起 | x：整数，y：整数 |
| 10 | 网页加载完毕 | 网址：文本 |
| 11 | 网页加载失败 | 网址：文本，错误码：整数，描述：文本 |
| 12 | 网页加载进度 | 网址：文本，进度：整数 |
| 13 | 网页脚本弹窗 | 网址：文本，消息：文本；返回 逻辑型 |
| 14 | 语音合成就绪 | 状态：整数（onInit status，SUCCESS=0） |
| 15 | 语音朗读开始 | 话语编号：文本 |
| 16 | 语音朗读完成 | 话语编号：文本 |
| 17 | 语音朗读失败 | 话语编号：文本 |
| 18 | 悬浮窗触摸 | 动作：整数，x：整数，y：整数 |

- 输入泵（§7.1）：`td_on_input` 做实。BACK 按下退出不变
  （D-INT-26，V6 形态不变）；其余 KEY 按动作分发 DOWN(0)→
  #按键按下、UP(1)→#按键抬起，包 [keyCode]；MOTION（type 2）按
  `AMotionEvent_getAction()` 低字节（高字节是指针序号）分发
  DOWN→#触摸按下、MOVE(2)→#触摸移动、UP→#触摸抬起，包 [x, y]
  （NDK `AMotionEvent_getX/getY(ev,0)` 浮点截断为整数像素；事
  件包只有 int64 槽，浮点参数不支持——`td_event_fire` 既有结论）。
  `finishEvent` 的 handled = 1 当且仅当 `td_event_fire` 返回非
  0，否则 0（无订阅 → 0）。输入回调跑在主线程（D-INT-43 的实
  测结论）；事件块执行不跨线程，不引入调度器。wrapper 接线仍是
  第 2 段形态（`ANativeActivity_onCreate` 设
  `onInputQueueCreated/Destroyed` + 调 `td_input_init`），本轮
  无 wrapper 代码改动。
- 11 个 W5 转发器接线到新事件 10–18（`td_runtime.c` 的 W5 转发
  器；事件 5–9 走本轮输入泵，见上）：page_finished→10、received_error→11、
  should_override 不发事件恒返回 0、progress_changed→12（平台
  签名无 URL，运行时懒读 `WebView.getUrl()`，读不到为空串，事
  件照发）、js_alert/js_confirm→13（返回 true = 接受并静默调
  `JsResult.confirm()`——只返回 true 不 confirm 会挂住 JS 调用；
  返回 false = WebView 弹默认对话框）、tts_init→14、
  tts_start→15/done→16/error→17、overlay_touch→18（x/y 经浮
  点 JNI `CallFloatMethod` 槽位 55 取，失败为 0，事件照发）。
  手势（滑动/长按/多指）不做（P3-7 (b) 已定）。
- `启动活动并等待返回` + Extras（§7.2）：用户 API
  `启动活动并等待返回(意图: Intent, 请求码: 整数 = -1): 逻辑型`
  （`活动.t` 占位方法；接收者须派生自 活动，否则不决议，
  TD-F-301）。sema 内置 `td_start_activity_for_result`；请求码
  按调用点确定性分配（S2-N22 的 16 位规则：省略/-1 → 每调用点
  依次分配，自 1 起，超 65535 绕回 1；显式码须为 0–65535 的整数
  字面量，否则新诊断 **TD-F-516**；变量/表达式不能作请求码——
  运行时按 (kind, code) 查表，码须编译期确定）。IR 内置分支操
  作数 [接收者句柄， 意图对象， 事件号， 请求码]，记进
  `binding_refs_` 作载体触发（`needs_activity` 亦匹配该内置名；
  只写 `#获得返回数据` 事件块同样触发 Activity 载体）。运行时
  `td_start_activity_for_result` 经 JNI 缓存槽位 9
  `Activity.startActivityForResult`（槽数 9→10），先在 16 槽请
  求表登记（满 → 假，S2-N16 同款），JNI 异常时撤登记返假。
  `#获得返回数据` 的真实触发路径仍是既有 `td_on_activity_result`
  + 同一请求表（`TD_REQUEST_ACTIVITY_RESULT`）；主机套件覆盖，
  真机触发路径待 W12 验收 V15。
- Extras/Bundle（§7.2，S2-N19“Extras 忽略并记 debug 日志”退
  役）：`onReceive`/`onActivityResult` 收到的 Intent 对象原样
  放进事件包的末槽（无则 NULL；jobject 只在当前 JNI 帧内有效，
  跨帧持有须 `NewGlobalRef`）。取/放 extra 与结果码常量
  （`RESULT_OK` 等）一律走绑定声明（`Intent.getStringExtra` /
  `getIntExtra` / `getBooleanExtra` / `putExtra`、
  `code #mem<android.app.Activity.RESULT_OK>`；签名须在绑定表
  里可查，否则 BND-134；编译器不硬编码常量值）；取不到的 extra
  按 Java 语义返回 null/默认值，不报错。新 stdlib
  `stdlib/Intent.t`：`包名 android.content` +
  `@指代类("android/content/Intent") 类 Intent`（无字段/方法/
  构造器；方法走绑定声明），使 @code 里
  `#意图.getStringExtra("键")` 经 `lower_java_call` 的限定名查
  找可决议；纯结绳调用仍走既有绑定调用通道（见偏差 2）。
  permission-demo 的 获得广播 块已改 2 参数（动作 + 意图）。
- 多动作接收器 + 用户注销（§7.3）：同一接收器实例挂最多 16
  个动作的表（动作串 → (handle, event_no)）；同一动作重复注册
  返回假，不同动作成功（第 2 段“同/不同动作重复注册都失败”
  已废止）。`td_on_broadcast` 按动作查表分发，未知动作记警告
  后丢弃。系统在注册时复制 IntentFilter，故每次增/删都重建
  Filter（`<init>` 首动作 + `addAction` 其余）并用同一实例重
  新注册；表项只在系统调用成功后提交。动态注册仍优先 3-arg +
  `RECEIVER_EXPORTED`（flag 2），API 34 以下回退 2-arg（C-7，
  D-INT-46）。新用户 API `注销广播接收器(动作: 文本): 逻辑型`
  → sema 内置 `td_unregister_receiver_action`：未知动作返回假
  并记 logcat 警告，不报错、不崩溃；还有剩余动作时重建 Filter
  重注册后删表项；无剩余时 `unregisterReceiver` + 删两个全局引
  用；JNI 失败时表项保留（可重试）。销毁钩子仍自动注销全部
  （C-8，D-INT-47）；用户注销与自动注销是两回事，不得互相替
  代。多动作不增加实例数（Filter 与接收器实例同走 `.bss` 全局
  引用防 GC）。
- JS 接口 per-app 接线（§4.3，W5 遗留关闭）：三件。
  (1) IR 为每个 `is_js_interface` 方法合成一条跳板
  `IrFunction.is_js_trampoline`（`<类>.__td_js_trampoline_<方法>`，
  单基本块：String 入参经 CallNative `td_js_arg_string` 转
  Text、调结绳方法（句柄作接收者）、String 返回经 CallNative
  `td_js_result_string` 转回；其余类型直通；void 直接返回；
  JNI 签名按结绳方法签名算，`(J<参数>)<返回>`）。跳板对 DEX 不
  可见（DEX 后端只遍历 `is_lifecycle_override` /
  `is_js_interface` / 合成 / `$code` 持有方法）。
  (2) 原生后端发 `.data.rel.ro.tdjsmethods` 表（`__td_js_methods`
  / `__td_js_method_count`，每项 32 字节 {类点分名， 方法名，
  JNI 签名， 函数指针}；字符串进 `.rodata.str` 去重；指针经
  ABS64 重定位；跳板符号用 JNI 导出名
  `Java_<包>_<类>_nativeJs_<方法>`（`_`→`_1` 单遍转义，中文原
  样——PKG-448 的 `JniExportName` 同规则），不用 `mangle_name`；
  无包名时跳板仍为普通混淆函数、不发表（运行时弱符号兜底）。
  (3) 运行时 `td_register_js_methods()` 在 `td_input_init` 里
  （`td_register_carrier_natives()` 之后）按表逐方法
  `RegisterNatives`，配 `td_js_arg_string` /
  `td_js_result_string` / `td_js_interface_wrap`（桥对象 →
  DEX 影子实例，NewGlobalRef + 持有表；JS 线程约束见下）。
  JS 调用 → native 方法 → 结绳方法体、返回值沿 JNI 回 JS 的通
  路至此接通；JS 线程约束（WebView 的 JS 线程非主线程，方法体
  内不得直接碰 UI）已写进运行时头注释、演示工程注释与本节。
  拦截点见偏差 3。
- 第 1 阶段设计 JNI_OnLoad 前提复核（S3-N28，清单见下；只出清
  单，不改第 1 阶段设计文档本身——设计文档的订正是 W13 的事）。

### 新诊断码定稿（全仓核对空闲，C-18）

- **TD-F-516**：`启动活动并等待返回` 的请求码须为 0–65535 的整
  数字面量（-1 表示由编译器分配）。核对：TD-F-501–515 已占，
  516 全仓零命中；TD-D-118/119/120 是 W7 multidex 预留，未动。
  触发三例：65536、-2、变量（各一测例）。
- 其余皆复用既有码：TD-F-301（非活动接收者调内置方法；普通结
  绳调用调不到绑定 Java 方法——见偏差 3）、TD-F-302（事件块参
  数/返回类型与定义事件不兼容；本轮起对 @虚拟事件块也生效，见
  偏差 4）、TD-F-308（缺返回值；本轮起对带返回类型的事件块也
  生效，见偏差 4）、TD-F-311（未订阅事件）、TD-I-102（内置调
  用无 DEX 形态；`addJavascriptInterface` 在 DEX 方法内报此码，
  见偏差 3）、TD-I-103（调用实参类型与签名不一致；本轮校验器
  放宽一项，见偏差 5）、BND-134（绑定签名不在绑定表）。

### JNI_OnLoad 前提复核清单（S3-N28）

第 1 阶段“运行时在 `JNI_OnLoad` 里保存 `JavaVM*`”的前提已被
D-INT-41 真机证伪：NativeActivity 经 `android_dlopen_ext` 加载
`.so`，VM 从不调 `JNI_OnLoad`；活路是 `td_input_init` 从
`ANativeActivity->vm` 取 `JavaVM*`，`JNI_OnLoad` 只剩备份路径
（函数体本身保留）。仍写旧前提处逐条如下（只列清单，不改设计
文档本身；代码逻辑已无按旧前提写的分支）。

设计文档（W13 订正，清单到此为止）：

- `stage1/STAGE1-DESIGN.md:1418`：“运行时在 `JNI_OnLoad` 里保
  存 `JavaVM*`”——改为“运行时在 `td_input_init` 里从
  `ANativeActivity->vm` 取 `JavaVM*`（D-INT-41；`JNI_OnLoad`
  是备份路径）”。
- `stage1/STAGE1-DESIGN.md:1470`：表行“`JNI_OnLoad` | JNI 入口：
  保存 `JavaVM*`、调 `__td_init_all`”——改为只写“返回 JNI 版本
  `JNI_VERSION_1_6`（备份路径）；`JavaVM*` 由 `td_input_init`
  保存，`__td_init_all` 只由 `ANativeActivity_onCreate` 调”。
- `stage1/STAGE1-DESIGN.md:1471`：`__td_init_all`“由 `JNI_OnLoad`
  与 `ANativeActivity_onCreate` 两路调用”——改为只由
  `ANativeActivity_onCreate` 调（`JNI_OnLoad` 路已死）。
- `stage1/STAGE1-DESIGN.md:2371`：C-N43 根集本身仍准，但“初始
  化顺序”一节经 `JNI_OnLoad` 的说法已死，改为经
  `td_input_init`。
- `stage1/STAGE1-DESIGN.md:2457`：第 39 项选项 (b)“`JNI_OnLoad`
  里按表注册”是历史提案文字；第 2 段已定 `td_input_init` 内
  `RegisterNatives`（D-INT-45），改为提案已否决、注明现行做法。
- `stage1/drafts/C-ir-backend.md:620, 676, 677, 766（部分）, 816`：
  与设计稿同款旧 wording（草案源），按上改；`:696`（动态符号
  三类）仍准——`JNI_OnLoad` 仍作为备份路径导出。
- `stage1/drafts/A-modules.md:673`（N21 根集）、
  `stage1/drafts/D-binding-cli-test.md:831`（gc-sections 根集）、
  `docs/TIEC-DIRECT-COMPILER-DESIGN.md:401`（管线链接根）：
  `JNI_OnLoad` 只作链接根列出，仍准，无需改。

代码注释（清单到此为止，本轮未改——与设计文档同批 W13 处理，
以免注释与文档再次脱节）：

- `src/runtime/td_jni_cache.h:4`：“fills them at JNI_OnLoad”——
  改为“fills them at JNI_OnLoad (backup path) or from
  td_input_init (D-INT-41, the live path)”。
- `src/backend-aarch64/aarch64_backend.cpp:745`：“filled eagerly
  by td_jni_init_cache at JNI_OnLoad”——改为“filled eagerly by
  td_jni_init_cache (called from td_input_init, D-INT-41;
  JNI_OnLoad is only the backup path)”。

已准、无需改：`stage2/STAGE2-DESIGN.md`（:159, :160, :164,
:233, :329, :363, :461, :891, :913, :999, :1000 均带“W13 订正
（D-INT-41）”）、`stage3/STAGE3-DESIGN.md`（C-1，S3-N28）、
`stage3/DECISIONS.md:43`、`stage2/STAGE2-REPORT.md`（D-INT-41
一节）、`src/runtime/td_runtime.c:168, 463, 1174, 1381-1388,
2561` 与 `td_runtime.h:210, 355, 399`（双路径 / D-INT-41）、
`td_runtime.c:930-937` 的 `JNI_OnLoad` 函数本身（仅备份路径，
stage2 §2.3）、`tests/runtime/test_runtime.c`（宿主侧以
JNI_OnLoad 作测试 setup 路径，注释准确）、
`tests/backend-aarch64/CONTRACT.md:156, 211` 与
`DEVIATIONS.md:168`（“no JNI_OnLoad synthesis”是后端范围陈述，
准确）、`stage2/w3-w4-NOTES.md:37`（描述函数本身，准确；可补
“仅备份路径”，非必需）。
### 设计偏差（逐条）

1. **§9 W6 行“新事件 13 个”是设计文本笔误**：§7.1 列出 14 个
   （本节表），以 §7.1 为准，全部 14 个已落地。另：§7.1 的事件
   号按第 1 阶段规则分配，须全仓核对空闲——事件号是每类内顺序
   号，无全局空闲问题；新增的唯一诊断码 TD-F-516 已全仓核对
   （见上）。
2. **获得广播 / 获得返回数据签名扩展（设计未言明 Intent 如何到
   用户代码）**：设计 §7.2 只写事件名与“Extras 可取”，没写
   Intent 对象以什么形态进事件块。实现定为事件签名末位加意图
   参数：`获得广播(动作: 文本, 意图: android.content.Intent)`、
   `获得返回数据(请求码: 整数, 结果码: 整数, 数据: 文本, 意图:
   android.content.Intent)`；新 stdlib `Intent.t` 供 @code 里的
   绑定调用决议。纯结绳调用（如 `意图.getStringExtra(...)` 写
   成结绳调用语句）仍失败——绑定 Java 方法只能走 @code / Java
   子集调用（见偏差 3 的 TD-F-301 成因），演示工程与本节已写明。
3. **JS 桥包装的拦截点不在设计写的位置（设计 §4.3 的方向性修
   正）**：设计说“desugar lower_java_call 或 IR CallBinding
   lowering 处拦截”。实测：用户写的绑定调用是 Java 语句
   （JavaExprStmt），在原生方法内先被抽为 `$code` 合成方法
   （W4），根本到不了原生 FuncState 下的 `lower_call_expr`；
   而普通结绳调用语句调不到绑定 Java 方法（sema 在符号表里查
   不到绑定类的方法，报 TD-F-301）——所以设计假定的“结绳调用
   点”不存在。实现改为两处互补拦截：(a) HIR
   `extract_code_block`——抽取时把桥参数改型为 Class
   `java.lang.Object`（`$code` 方法的 DEX 描述符随之成为真实
   的 `Ljava/lang/Object;`，体内 CallBinding 取到真 Object），
   调用点实参换成 `td_js_interface_wrap(桥, <类简名>)`（CallBuiltin，
   在原生方法内降——无 DEX 形态的问题不存在）；(b)
   `lower_call_expr` 保留拦截作安全网与 DEX 守卫：内联（未抽
   取）路径照常包装，DEX 方法内遇桥实参报 TD-I-102。另两个
   落点：(i) 体内标识符的类型取自 AST（`expr_type`），不是改型
   后的 `$code` 参数类型——为此给 LowerCtx 加了
   `code_param_types`（参数名 → 改型后类型），体内标识符改取参
   数类型（其余参数与 AST 类型一致，无行为变化）；(ii) 改型必
   须用 Class `java.lang.Object` 而非 `object_type()`——绑定签
   名（按 Java 描述符建）把该槽位声明为 Class，校验器认为
   Object 种与 Class 是两种类型（见偏差 5 的同源问题）。局限：
   字段作桥对象时无调用点值可包装（体内经接收者读），保持旧形
   态——W4 已有的“`$code` 方法内 Tie 对象”缺口， workaround 是
   先赋给局部量；嵌在 if/for/try 体内的
   `addJavascriptInterface` 调用不拦截（只扫顶层 Java 表达式
   语句），同理。
4. **@虚拟事件块的定义决议与缺返回检查（设计未言明，W6 实施中
   发现的两处既有缺口）**：(a) `attribute_event_block_ctx` 找定
   义事件时只认 `kind == SymbolKind::Event`（DefineEventDecl），
   @虚拟事件的方法符号从不命中——于是全部 @虚拟事件块的参数/
   返回兼容检查（TD-F-302）被跳过，且 `ctx.return_type` 为空，
   事件块里写 `返回 <值>` 反而报 TD-F-308“无返回类型的方法内
   出现带值返回”。后果：#网页脚本弹窗 的处理块根本写不出返回
   值，事件 13 不可用。本轮改过滤条件为“Event 符号或
   `is_virtual_event` 方法符号”，TD-F-302 自此对 @虚拟事件块
   也生效（IR 夹具 `eb_perm` 漏写 3 参数随之现形，已补）。
   (b) 同一函数此前也不做缺返回检查（检查只在
   `attribute_callable_body`）。本轮补：带返回类型的事件块缺
   返回报 TD-F-308（与方法同码）——运行时读处理块返回值作
   JsResult 判定，缺返回会读到未定义值。(c) 另一面：@虚拟事件
   的 stdlib 声明本身（空体 + 非 void 返回）也被 TD-F-308 拦住
   （`attribute_callable_body` 不区分声明与实现），导致任何程序
   都编不过——本轮在 `attribute_method` 里对带 `@虚拟事件` 注
   解的方法提前返回（与 `= ...` 占位方法同理：声明而已，实现是
   用户的事件块）。
5. **校验器放宽一项（潜伏的 W4 缺口）**：DEX 方法内字符串字面
   量是 Class `java.lang.String`（`string_value` 的 DEX 分支），
   而绑定签名（按 Java 描述符建）把 `Ljava/lang/String;` 声明
   为 Tie Text——校验器认为两者不兼容，任何 `$code` 绑定调用带
   字符串实参都报 TD-I-103（W4 黄金用例里没有带串实参的绑定调
   用，故一直潜伏；本轮 `addJavascriptInterface` 的名字实参首
   次撞上）。本轮在 `types_compatible` 里接受“Class
   `java.lang.String` 值进 Text 槽位”（同一运行时值：Java
   String 对象；只单向放宽，Text 值进 Class String 槽位的形态
   不存在——绑定签名永不声明 Class String）。
6. **TD-F-308 之外，`td_runtime.c:1343` 的原生广播描述符是旧的
   （本轮发现的真 bug）**：`kBroadcastNative` 表仍写旧描述符
   `"(JLjava/lang/String;)V"`（:1212 的注释已改，表没改），
   RegisterNatives 探查会因描述符不符跳过 DEX 声明的方法，广播
   静默失效。已改 `"(JLjava/lang/String;Landroid/content/Intent;)V"`；
   运行时测试同步更新（BroadcastFn 5 参 + 描述符断言）。
7. **JS 注册缺 once 守卫**：`td_register_js_methods()` 原无
   once 守卫（与 `td_register_carrier_natives` 的
   `g_td_carrier_natives_registered` 不同），每次 `td_input_init`
   都会重注册。本轮加 `g_td_js_methods_registered`，整表走完
   一遍后置位，`td_test_reset_jni()` 里与载体守卫一起清。
8. **`td_js_interface_wrap` 签名改 C 串 → `TdString*`**：初版取
   `const char* simple_name`，编译器无法从结绳 文本 直接给出；
   改为与其它运行时内置一致的 `const TdString*`（头注释已更新）。
9. **模板 native 缺静态 `Java_*` 导出（W5 潜伏缺口，本轮真实
   jar 端到端校验发现）**：W5 的 5 类模板 native 只做了
   RegisterNatives 注册，未发静态导出；V-S7 自验 PKG-448 要求
   DEX 引用的每个 native 在主 `.so` 里有 `Java_*` 导出——于是
   任何用到模板类的应用都在打包自验失败（W5 的问候/权限演示
   都不触发模板类，故未发现）。本轮按第 2 段载体同形态补 11 个
   单指令尾分支转发器（`Java_<包>_<模板类>_nativeOn*` →
   `td_on_*`，见实现决策）；静态导出与 RegisterNatives 注册并
   存（ART 优先走注册表）。真实 jar 端到端校验随之通过（见下）。
10. **其余小处**：`td_on_progress_changed` 的 URL 懒读（设计未
    写平台签名无 URL 时怎么办——运行时调 `WebView.getUrl()`，
    读不到为空串，事件照发）；`网页脚本弹窗` 返回 true 时静默
    confirm（设计只写“不替用户弹框”，没写只返 true 不 confirm
    会挂住 JS 调用）；悬浮窗 x/y 经浮点 JNI 取（设计未写取法）；
    FindClass 记录数组每测重置（测试桩只留前 16 次调用，原是跨
    测累积，W6 的 JS 走查把它顶满了）。

### 实现决策（补充设计未定处）

- **JS 跳板签名**：跳板签名按结绳方法签名逐项映射（Text→Ptr，
  其余同型），`has_this=false`，参数槽位 env 0 / clazz 1 /
  handle 2 / 实参 3+；入口处 StoreLocal 全部参数（调用会破坏实
  参寄存器，§3.4 规则 3），env 与 handle 只 LoadLocal 一次复
  用；Call 的签名按实际操作数类型现拼（与 `lower_call_expr`
  的内置路径同款），校验器接受。跳板不进 DEX（见上），故不改
  `ir_to_dalvik`。
- **模板转发器寄存器约定**：与第 2 段载体转发器同款——JNI 实参
  已在 x0..x5，与 helper 的 AAPCS64 形参顺序一致，单指令 `b`
  即全体；bool 返回的 helper 返回 C int（0/1），w0 直通即 JNI
  boolean。转发器无包名时不发（与第 2 段同规则）；golden 程序
  无包名，故 golden 无变化。
- **接收器 Filter 重建**：`td_build_intent_filter` /
  `td_system_register_receiver` /
  `td_system_unregister_receiver` 三个静态 helper 供注册/注销/
  销毁三路共用；Filter 与接收器实例同为 `.bss` 全局引用
  （`g_td_receiver_filter_obj` / `g_td_receiver_obj`），重注册
  时传 Filter 全局引用（合法 jobject）；`registerReceiver`
  调用的日志 `"broadcast receiver registered %s via %s"` 恢复
  （W5 形态）。
- **请求码计数器**：`next_activity_request_code_`（sema，初值
  1）与 `next_permission_request_code_` 同款；每 Sema 实例独立，
  套件内确定性为 1、2……；显式码不占计数器。
- **事件包形态**：沿用第 2 段 `(handle, args_ptr)` 调用约定；
  获得广播 / 获得返回数据的 Intent 槽位是包的末槽（第 4/第 5
  个 int64 槽之后无其它槽——包共 7 槽，零初始化后按事件专属形
  态填充）。

### 真实 android.jar 端到端平台校验（W5 遗留，本轮关闭）

- 驱动：`/tmp/w6-jar-check` 临时工程（不入库；触发 5 类模板
  的事件块 10–18 全写），
  `tiecc build-apk --android-jar
  ~/workspace/aster-tiecode-plugin/tools/android.jar`，
  构建成功、自验通过，APK 88,274 字节，SHA-256
  `a0fc187b45b4edf4a11b07d9182918b74a2eefd13166f4b6e60638267f1359b7`；
  DEX 6 类（Activity + 5 模板），`.so` 含 14 个 `Java_*` 导出
  （3 载体 + 11 模板），**0 个 BND-134**（W5 经 javap 核对的
  11 个方法全在 jar 内，驱动层亦然）。
- 校验中先撞上偏差 9（PKG-448），修后再过；另 permission-demo
  以新 stdlib 重建通过（81,666 字节，SHA-256
  `9daed1b8ae272a72e368479fe2fcb2846dd18b462195147d7ffa1773752ef459`）。
- 仍待 W12 真机：模板回调的真机触发（V15 形态）与本节全部事
  件的真机验收。

### 套件（新增断言数）

- runtime 805/805（+186；输入泵 5 测例、11 转发器逐事件断言、
  多动作接收器 3 测例、start-activity 4 测例、JS 转换/包装/表
  走查、缓存槽 9→10 与注册数 14→16 的计数更新、FindClass 记
  录每测重置）。
- ir 132/132（+63；JS 跳板合成 25、包装拦截 22、DEX 边界 1、
  启动活动内置降低 15）。
- sema 128/128（+8；18 事件号对照、启动活动决议与 TD-F-516
  三例、非活动接收者、#网页脚本弹窗 事件块带/缺返回两例）。
- dex 1257/1257（+6；`td_start_activity_for_result` 触发 Activity
  载体、`#获得返回数据` 事件名触发 Activity 载体）。
- native 825/825（内部 782 + external 43；JS 跳板发射 +74、14
  转发器逐项对照 +132；golden 仅槽位 9 的两节 `.bss` 增量，
  symbols 90→94、sections 61→63，relocs 仅索引重编号——golden
  程序无包名，故 14 转发器不进 golden）。
- 其余套件数不变：binding 105、cli 73、hir 33、lexer 7、
  manifest 109、packaging 179、parser 9、permission 5、e2e 1。

### 已知遗留（W7 接管 / 本轮发现的缺口，不修）

- **真机验收**：14 事件、输入泵分发、启动活动返回触发、Extras
  取值、多动作接收器、JS 桥真机调用——主机/套件通过，真机待
  W12（V15 形态）；`#获得返回数据` 的真机触发路径已在主机套
  件覆盖，设备侧仍待验。
- **字段桥对象与嵌套调用不包装**（见偏差 3）：字段作桥、if/for/
  try 体内的 `addJavascriptInterface` 调用保持旧形态（W4 的
  `$code` 方法内 Tie 对象缺口的同款）；workaround 是先赋给局
  部量、顶层调用。
- **A 形态 @code 调 `addJavascriptInterface` 报 TD-I-102**：
  CallNative/CallBuiltin 无 DEX 形态，设计 §4.3 已记录的边界，
  本轮以测试固化（`test_js_wrap_dex_boundary`）。
- **W5 遗留已关闭**：JS per-app 接线（本轮）、真实 jar 端到端
  平台校验（本轮，见上）。仍遗留：E-6 恰 65,536 成功发射未验
  证（W7）、W4 遗留未动（见 W5 一节末）。

## W7：multidex（引用图贪心分包 + DEX 类级增量缓存 + 性能修复）

### 交付

- 全量套件 **3979/3979**（W6 基线 3668，+311）：native 825、binding
  105、cli 75（+2）、dex 1548（+291）、hir 33、ir 132、lexer 7、
  manifest 109、packaging 197（+18）、parser 9、permission 5、
  runtime 805、sema 128、e2e 1。完整输出见
  `~/workspace/runall-w7.log`。
- 触发语义（§5.2，S3-N15）：方法引用数或字段引用数任一超 65,536
  即分包；TD-D-102/103 从“报错”改为“触发分包并记 --verbose 行”
  （`dex[<i>]: methods=<n>/65536 fields=<n>/65536 classes=<n>`，
  多 dex 时加 `multidex: <n> dex files; main dex classes:...` 行）。
  未超限时仍只产 `classes.dex`。计数口径不变（method_ref_count =
  method_ids 条数，field_ref_count = field_ids 条数）；分包后每
  dex 各自计数，各自 < 65,536（校验器断言）。`--no-multidex` 逃生
  口（S3-N29）：超限仍报 TD-D-102/103，不分包。
- 分包算法（§5.3，P3-5 (a) 引用图贪心，`src/backend-dex/multidex.*`，
  `partition_carriers`）：
  - 步骤 0：单类自身需求 ≥ 65,536 报 TD-D-119（设计写“超 65,536”，
    按 verify-apk 的 > 65,535 口径收紧一位，见偏差 4）。
  - 步骤 1 建图：全量类为节点，类间引用为边，边权为引用数；边源：
    父类、接口、方法/字段描述符里的 `L...;`、ref_fixups 的类。
    节点按类名排序，不依赖哈希迭代顺序。
  - 步骤 2 定主 dex：主 Activity 类 + 沿引用图从主 Activity 出发
    **一跳可达**的类 + 全部回调载体类 + 用户 keep 类。**“一跳可达”
    界定原文**：与主 Activity 类直接相邻的类——被主 Activity 直接
    引用，或直接引用主 Activity，无向一跳邻居；边含父类/接口/
    描述符/ref_fixups 四种。常量 `kMainDexOneHop = 1`（`multidex.h`），
    若真机证伪启动 `NoClassDefFoundError`，返工点是把 hop 上限改为
    沿引用图全闭包，不改分包框架。回调载体判定：二进制名末段以
    `TieDirect` 开头，或 `is_js_interface_class`；合成类只按启动
    期可达性进主 dex。主 dex 强制集需求 > 65,535 报 TD-D-118
    （附最大的引用来源）。
  - 步骤 3 装箱：待分包池按类名排序，每次取与已装箱类引用最强的
    类，并列取类名最小者；加入后任一计数将超 65,535 即封箱开新
    dex。装箱用每类预计算的引用键集并集计数（与精确重算等价），
    循环内不再重建表。
  - 步骤 4 校验：每 dex 各自计数 < 65,536；主 dex 缺启动类 →
    TD-D-118；类跨 dex 重复 → TD-D-120；分包后仍超限报 TD-D-119
    内部错误。
  - 步骤 5 输出：`classes.dex` 主 + `classes2.dex`、`classes3.dex`……
    按装箱顺序编号；两次分包同一分配（确定性构建，分包后两次构建
    逐字节一致，套件断言）。
- 打包接线与 keep 规则（§5.4，P3-6 (b) 自动 + 用户 keep 文件结合）：
  ZIP 顺序 `AndroidManifest.xml` → `res/…` → `assets/…` →
  `lib/<abi>/lib*.so`（字典序）→ `classes.dex` → `classes2.dex`……
  （编号顺序，紧跟主 dex）→ `META-INF/…`；每个 dex 条目 4 字节
  对齐（PKG-446 口径扩展到全部 dex 条目）；`zip_entry_order_rank`
  对 `classesN.dex`（N≥2）同样返回 rank 4，排序比较器加数字序
  分支（避免 `classes10.dex` 按字典排在 `classes2.dex` 之前）。
  用户 keep 文件 `--multidex-keep <文件>`：只支持
  `-keep class <类名>` 一行一类（`#` 后注释、空行忽略），其余
  ProGuard 语法报 CLI-303；文件不存在报 CLI-303；keep 的类不在
  类表亦报 CLI-303；用户 keep 的类强制进主 dex。`--multidex-keep`
  与 `--no-multidex` 同用报 CLI-304（退出码 2）。
  编译器自动 keep：启动路径类 + 全部载体类 + 反射/JNI 触达类
  （由绑定表与 JNI 调用点静态算出；载体判定见上）。
- DEX 类级增量缓存（§5.5，S3-N17，`src/backend-dex/dex_cache.*`）：
  缓存对象是单个类的已发射方法码元（`CarrierMethod.code` 的 16 位
  码元序列，逐方法序列化）；键 = 类内容哈希（类名+父类+接口+字段
  表+方法表，含方法体码元与 ref_fixups）+ 编译器版本 `0.0.1-dev`
  + dex 基线 `038` + 本次分包引用表指纹（全部 method/field 引用
  排序后的 SHA-256；表指纹必须进键，因码元里的 invoke/iget 操作
  数是全局表索引）。位置 `<工程>/.tie/dex-cache/`（不入库），
  每类一文件 `<key-hex>.bin`，形态 magic `TDC1` + payload 的
  SHA-256 + payload。命中复用码元（lookup 内逐字节核对缓存码元
  与当前类内容一致，否则按 miss 处理，不记警告、不计命中：存疑
  即重编）；损坏（读不出/magic 不符/哈希不符/方法表不一致）→
  警告 TD-D-116 + miss，不报错；`store` 写盘失败静默（缓存是优化，
  不是正确性）；命中不改变分包结果；命中率由调用方打 --verbose 行
  `dex-cache: hit=<n>/total=<n>`。**诚实说明**：本阶段缓存复用的是
  `build_carriers` 已物化在内存里的方法码元，发射器仍按全局表布局
  整个 dex，字节输出与无缓存时逐字节一致；真正的“跳过整类发射”
  须等第 4 段增量编译重构发射器后才有时间收益；本模块交付键、
  命中/失效/损坏回退与命中率统计的完整形态，不是计时收益。
  与绑定表缓存（第 4 段）是两张表，不得混淆。
- verify-apk V-S7 扩展（§8.2）：循环处理 `classes.dex`、
  `classes2.dex`……：编号须连续（出现 `classes3.dex` 却无
  `classes2.dex` → PKG-452，见偏差 1）；每 dex 各自结构自验 +
  引用计数 < 65,536 + 4 字节对齐（PKG-446 口径扩展到全部 dex
  条目）；无类跨 dex 重复 → TD-D-120；任一 dex 含
  `TieDirectActivity` 而它不在主 dex → TD-D-118；载体行改查主
  dex（Activity 缺失 → MFT-341），PKG-448 native 检查覆盖全部
  dex 的 native 方法。V-S7 失败码：PKG-446/448/452、MFT-341/342、
  TD-D-102/103/115/118/120。

### W5 遗留性能缺口（本轮先修）

- 修复前（W5 报告实测）：`build_ref_tables` 单建表约 35 秒
  （`add_method` 去重线性扫描 65k²/2 ≈ 21 亿次 + 排序比较器每次
  调带堆分配 UTF-16 键的 `string_index`）；完整发射超过 10 分钟
  （class_data 布局每方法两次线性 `method_index`）。
- 修复后（本轮实测，65,000 方法单类，> 65,536 规模）：
  `build_ref_tables` **820.0 ms**，`emit_dex_bytes` **1,626.8 ms**，
  合计 **2,446.8 ms**（套件 `[perf]` 行；探针复测发射 1,815.0 ms，
  同一量级）。修复前后对照：建表 35 秒 → 0.82 秒（约 43 倍）；
  发射 > 10 分钟 → 1.6 秒（约 370 倍以上）。
- 四处修复（均不改字节布局，回归见下）：
  1. `DexRefTables` 惰性哈希索引（`carrier_templates.*`）：
     6 张 `unordered_map`（string/type/proto/method/field/proto
     描述符），`string_index`/`type_index`/`proto_index`/
     `proto_index_for_descriptor`/`method_index`/`field_index`
     全部改走哈希；`add_method`/`add_field` 去重改走
     `unordered_set`。
  2. `ensure_index` 过期 bug（修复中发现，见偏差 5）：惰性索引在
     排序中途就被建好，随后向量赋值导致索引过期（`method_index`
     返回 -1，`test_dex_emit`/`test_carrier_templates` 段错误）。
     改为按向量规模失效——任一规模与建表时不同即清空全部映射
     重建（含 `proto_desc_index_` 缓存一并清空）。
  3. `build_class_data` 定位线性扫（`dex_emit.cpp`）：每方法用指针
     线性扫定位类内序号（65k²/2）与类序号，改为每类预算一次
     指针→序号映射与类基址（O(1)）。
  4. 比较器堆分配与每轮重排（`dex_emit.cpp`）：`method_idx_of`/
     `field_idx_of` 比较器每次比较都拼 `"L"+类名+";"`（数百万次
     堆分配），描述符按类预计算一次；方法/字段排序从定点迭代内
     提到循环外只排一次（顺序只由 method_idx/field_idx 决定，与
     code_off 无关；uleb 长度爬升使迭代跑多轮，gprof 实测旧实现
     `method_index` 被调 1,836 万次，其中 1,609 万次来自每轮重排）。
- 字节回归证据：dex 套件 1548/1548 全绿（含发射器字节级断言）；
  65k 探针发射字节数在三次修复阶段全程不变（2,968,944 字节）。
  448 字节探针是第 0 段手写 dex 039 产物（`stage0-probes/min-dex/`），
  不是当前 038 发射器的 golden，本轮未作该口径的逐字节对照——
  发射器字节回归以 dex 套件为准。

### 诊断码定稿清单（C-18，全仓核对）

| 码 | 含义 | 核对证据 |
|---|---|---|
| TD-D-118 | 主 dex 装不下启动类（强制集需求 > 65,535，或 verify-apk 发现启动类只在从 dex） | 新码，全仓零命中后启用 |
| TD-D-119 | 单类自身引用超限（≥ 65,536），或分包后仍超限（内部错误） | 新码，全仓零命中后启用 |
| TD-D-120 | 同一类出现在两个 dex | 新码，全仓零命中后启用 |
| PKG-452 | 从 dex 缺失/顺序错（`classes3.dex` 却无 `classes2.dex`） | 新码；设计写 PKG-450，但 PKG-450 已被 V-S6（.so 动态依赖）占用，见偏差 1 |
| CLI-303 | keep 文件错误（不存在、语法超出 `-keep class` 子集、keep 的类不在类表） | 新码，全仓零命中后启用 |
| CLI-304 | `--multidex-keep` 与 `--no-multidex` 同用（冲突，退出码 2） | 新码，全仓零命中后启用 |

### 偏差（实现与设计不符处，逐条）

1. **PKG-450 冲突 → PKG-452**：设计附录 A 把 PKG-450 指给 multidex
   从 dex 缺失/顺序错；全仓核对发现 PKG-450 已被占用
   （`src/packaging/apk_verify.cpp:1254`、`apk_verify.h:47`，V-S6
   的 .so 动态依赖检查）。从 dex 顺序错改用新码 PKG-452（全仓零
   命中）；`apk_verify.h` 注释已更新。
2. **V-S8 冲突 → 资源检查改 V-S9**：设计 §8.2 把 V-S8 指给资源检查；
   现有 V-S8 是 .so 条目名与 lib_name 须 ASCII（D-INT-40，失败码
   PKG-447）。资源检查改用新项 V-S9（W8 落地，`apk_verify.h` 注释
   已预留）。
3. **从 dex 压缩方法 STORED，不是 DEFLATED**：设计 §5.4 称从 dex 与主
   dex 一致为 DEFLATED 级别 6；但已落地的第 1/2 段实现对
   `classes.dex` 用 STORED。W7 为全部 dex 保持 STORED，主 dex 字节
   不变（`packaging.h` 注释已写明）。
4. **TD-D-119 边界收紧一位**：设计写单类“超 65,536”报 TD-D-119；
   verify-apk 按 > 65,535 判超限，故单类自身需求 ≥ 65,536 即报
   TD-D-119，主 dex 强制集 > 65,535 即报 TD-D-118，每 dex 上限取
   65,535（含）。
5. **`ensure_index` 过期 bug**：见“性能修复”第 2 项。惰性索引在
   `build_ref_tables` 排序中途被建好、随后向量赋值过期，导致
   `method_index` 返回 -1、两个 dex 二进制段错误（13 个失败）。
   修为按规模失效重建；探针确认 `method_index`/`type_index`/
   `proto_index_for_descriptor` 恢复正确后 dex 套件 1548/1548。
6. **TD-D-116 警告码的复用**：缓存损坏警告用 TD-D-116（设计附录 A
   的“TD-D-116 的子形态”）；TD-D-116 在 W5 已作注解发射失败码，
   本轮未另立子码——警告与错误的区分靠 diagnostics 的
   warning/error 级别，不靠码号后缀。

### 套件（新增断言数）

- dex 1548/1548（+291；`tests/dex/test_multidex.cpp` 新：方法超限
  分包、字段超限分包、未超限单 dex、TD-D-119、TD-D-118、
  `--no-multidex` 逃生口、keep 文件自动+用户两路、keep 文件错误
  CLI-303 三例、`emit_dex_files` 端到端（≥2 文件、逐 dex 独立校验、
  两次构建逐字节一致）、dex_cache（首查 miss、存入后 hit、类内容
  变了 miss、损坏文件 → TD-D-116 警告 + miss）、缓存命中复用发射
  两次逐字节一致、性能探针 `[perf]` 行（建表/发射分开计时，各
  < 60 秒断言）。
- packaging 197/197（+18；第 24 节两 dex 打包：ZIP 顺序 Manifest
  → lib → classes.dex → classes2.dex → META-INF、两 dex 均为
  STORED、4 字节对齐、自验 V-S1..V-S8 通过；负向 1 同类跨 dex →
  TD-D-120；负向 2 启动类只在从 dex → TD-D-118；负向 3 跳号包
  `classes.dex` + `classes3.dex` → V-S7 失败码 PKG-452）。
- cli 75/75（+2；`--no-multidex --multidex-keep` → CLI-304，rc=2；
  `--multidex-keep` 不存在的文件 → CLI-303，rc=1）。
- 其余套件数不变：native 825、binding 105、hir 33、ir 132、lexer 7、
  manifest 109、parser 9、permission 5、runtime 805、sema 128、e2e 1。

### 已知遗留（W8 接管 / 本轮发现的缺口，不修）

- **真机验收**：分包 APK（classes2.dex 及以后）的设备侧加载、
  主 dex 一跳可达性的真机证伪（`NoClassDefFoundError` 时返工点
  是步骤 2 扩为启动路径闭包）、dex-cache 的真机构建耗时——主机/
  套件通过，真机待 W12。
- **W6 遗留已关闭**：E-6 恰 65,536 成功发射未验证（W7）——本轮分包
  边界套件只覆盖“每 dex < 65,536”与超限分包；恰 65,536 个引用的
  单 dex 成功发射仍不在套件内覆盖（`test_dex_emit.cpp:1285` 明文），
  仍遗留，待后续补用例。W4 遗留未动（见 W5 一节末）。
- **缓存的计时收益**：本轮缓存只交付形态与正确性（见上“诚实说明”），
  跳过整类发射的计时收益等第 4 段增量编译重构发射器。

## W8：资源/R 管线（R.txt 重编号 + R 类生成 + verify-apk V-S9）

### 语料实测与资源类型白名单（定稿）

- 语料：`/home/hatch/workspace/tiecode-compiler-public/stdlibs/安卓基本库/依赖库/`
  下 43 个 AAR（androidx 41 + material 1 + others 1）；全部 R.txt
  共 **15,114 行**（与第 0 段探针一致）。类型分布：styleable 4,744、
  attr 2,419、style 2,230、id 1,930、dimen 1,327、color 930、drawable
  666、layout 357、string 237、anim 107、integer 86、animator 38、
  interpolator 25、bool 12、xml 5、plurals 1。appcompat-1.3.1.aar：
  R.txt 1,682 行；`res/` 544 条目；`int` 1,638 行、`int[]` 44 行。
  `int[]` 数组行共 413 个，其中 287 个含非零成员（1,460 个非零成员，
  0 个框架 0x01* 成员）。
- **资源类型白名单（16 种，定稿）**：anim、animator、attr、bool、
  color、dimen、drawable、id、integer、interpolator、layout、plurals、
  string、style、styleable、xml。语料中无 mipmap/raw/font 类型，故不
  进白名单（未来含这些类型的 AAR 须扩白名单，记为已知缺口）。
- R.txt 值语义（实测确立）：0x0 值行 9,838 行（65%），含库自身定义
  的资源（如 appcompat 自有 `int anim abc_fade_in 0x0`、`int string
  abc_search_hint 0x0`），即“打包期才编号”的占位值；0x7f 值行 938
  行为库构建时已编号的引用符号旧值（如无 res/ 的
  asynclayoutinflater-1.0.0.aar 有 126 个非零行，全为 core 的符号），
  重编号时一律忽略旧值、统一重编；styleable `int` 行为小十进制索引
  （非 ID）；`int[]` 行为成员 ID 数组（appcompat 全 0x0，其它库多为
  非零）。
- W0 aapt2 探针（§6.1）：aapt2 在本机可用，
  `/home/hatch/workspace/aster-tiecode-plugin/tools/android-14/aapt2`，
  版本 `Android Asset Packaging Tool (aapt) 2.19-10229193`；只探针、
  不接线（P3-1 (c) 已定资源编译不进第 3 段）。

### 交付

- 全量套件 **4090/4090**（W7 基线 3979，+111）：native 825、binding
  147（+42）、cli 81（+6）、dex 1572（+24）、hir 33、ir 132、lexer 7、
  manifest 109、packaging 222（+25）、parser 9、permission 5、
  runtime 805、sema 142（+14）、e2e 1。完整输出见
  `~/workspace/runall-w8b.log`。注：dex 的 +24 是 test_resources 的
  24 个断言首次计入 dex 总数（见下“测试中发现并修复的缺口”第 9 条）；
  hir/ir 的 33/132 是链接修复后恢复（此前全量一轮曾因缺
  resource_pool.cpp 链接失败而记 0，见同节第 8 条）。
- 资源池（`src/binding/resource_pool.*`，新）：白名单 16 种
  （`kResourceTypeWhitelist`，`IsResourceType`）；`AarResources`
  （aar_path、package、packaged、rtable、manifest_bytes、res_files）、
  `FinalResource`（type/name/final_id/is_array/is_styleable_index/
  array_values/winner_library/winner_aar）、`ResourcePool`
  （`BuildTables` 合并 + 重编号、`ComputeMisses` 返回
  `CorrespondenceMisses{forward, reverse}`、`CheckCorrespondence`
  汇总报一条 PKG-451（列前 10 处）、`Build` = 两者、`Find`、
  `LibrarySymbols`、`PackagedResFiles`（仅已打包库、首库胜出重名
  去重、按路径字典序））。公开的 `ExtractResourceDeclarations`
  （供 V-S9 复用同一抽取规则）与 `ResourceDeclarations`（含
  `enum_names` 向量：enum/flag 名只作 `int id` 行正向证据，反向
  不要求有行）。`int[]` 成员解析用跨库 `StyleableIndexMap`（按加载
  顺序、每索引首个命中胜出）；styleable 名拆分一律用 `int[]` 行名
  最长前缀匹配。非白名单类型行在建表与 1:1 两路均跳过（已知缺口）。
  `BuildTables` 对空 package 兜底 `tiedirect.res.lib<N>`。
- 映射规则（已验证，C++ 实现照此做）：文件型（layout/drawable/
  anim/animator/interpolator/xml/mipmap/raw/font）按
  `res/<类型>*/<名>.<扩展>` stem 比对（`.9.png` 去后缀；anim↔animator
  交叉；drawable 也可来自 values `<item type="drawable">`；任意文件
  型也可来自 values `<item type="<T>">`）；值型（string/color/dimen/
  style/attr/id/bool/integer/plurals）扫 `res/values*/.xml` 的
  `<标签 name="...">` 与 `<item type="T" name="...">`（style 名点→
  下划线归一化，如 `AlertDialog.AppCompat` ↔ `AlertDialog_AppCompat`）；
  color 另认 `res/color/<名>.xml`；id 另认全部 res XML 里的
  `@+id/<名>`、`<id name="..."/>` 与 enum/flag 名（aapt 会为 enum 名发
  `int id` 行；反向不要求 enum 名有行）；styleable 数组 ↔
  `<declare-styleable name>`；styleable int 行用最长前缀匹配拆
  styleable + attr（`android_` 前缀 ↔ `android:`，如
  `LinearLayoutCompat_Layout_android_layout_height`）；attr 反向排除
  `android:` 前缀（框架属性）与 styleable 后缀。
- ID 分配：打包期统一编号；app 优先、依赖列表靠前者优先（第 3 段
  应用无自有 res/ 与 R.txt，app 优先实际空转，顺序即依赖声明顺序）；
  每个库有自己的 R 类（R 类字段 = 该库 R.txt 全部行对应的符号，值取
  合并优胜者的最终 ID）；两后端消费同一张资源表。编号方案：最终 ID
  = `0x7f000000 | (type_id << 16) | entry_index`，**仅标量 `int` 行
  消耗 type_id**（styleable int 行是指索引、`int[]` 行无最终 ID，均
  不占 type_id；由 dex 测试实测确立）；type_id 按标量 final 的类型
  首次出现顺序从 1 起，entry_index 按类型从 0 起；styleable int 行
  值为索引（不变）；`int[]` 行为成员 ID 数组（成员 i = 索引为 i 的
  int 行对应的 attr 最终 ID；`android_` 成员取 0——框架 attr ID 无
  来源，记为已知缺口，须后续接 android.jar 的 R$attr 常量表；无对应
  int 行的位置取 0）。
- 绑定表（`src/binding/binding_table.*`）：`BindingTable` 新增公开
  成员 `aar_resources`（每 AAR 一项，按加载顺序；JAR 不贡献），以及
  `set_resource_pool` / `resource_pool()` / `has_resources()`。AAR
  分支：R.txt 加载改为先记 `has_rtable` 再 `push_back` 到 `rtables`
  （拷贝后 move 进 `AarResources`）；枚举 `res/` 条目（跳过目录条
  目）存入 `ar.res_files`；存 `AndroidManifest.xml` 原字节到
  `ar.manifest_bytes`。包名提取**不在** binding 层做（避免
  binding↔manifest 循环依赖），由 driver 经 `read_axml` 提取。
- 驱动（`src/cli/driver.cpp`）：新增 DEP-1 最小接线
  `ExtractDependencyDecls`（扫已解析 AST 的类注解 `@外部依赖库`，
  只认类级；参数文本按 `ParseDependencyDecl` 形态重建：字符串重加
  引号并转义 `\`/`"`、布尔取 真/假、其它形态原样交解析器报 BND-140；
  相对路径以声明文件所在目录为 base_dir，无 `/` 时用 project_dir）。
  新增 `AttachResourcePool`（无 AAR 时空过；否则从各 AAR manifest
  经 `read_axml` 提包名——失败或非 ASCII 留空由建池兜底；
  `pool->Build`（内含 1:1 检查 PKG-451）；挂到绑定表；`--verbose`
  每库打印 `resource: <aar-basename> R.txt rows=<n>
  ids=0x........-0x........ res files=<n>`，无优胜 final 时
  `ids=none`）。`runPipeline` 重排：先解析全部 `.t`（`.d.t` 先记入
  `dt_files` 列表，不占 file_id）→ 提依赖 → 加载绑定 → 建池挂池 →
  再校验 `.d.t` → sema。`run_diagnose` 同样重排（解析 → 提依赖 →
  加载绑定 → 建池 → sema）。
- sema（`src/sema/sema.*`）：`try_check_resource_ref`（返回 true
  表示已按资源处理；非资源形态返回 false）、`check_resource_index`
  （下标须为非负 IntLiteral 且在范围内，否则 TD-F-517）、
  `check_resource_namespace_name`（名字为 `R` 时报 TD-F-517 并返回
  true，调用方须跳过定义）、静态形状 helper `is_resource_ref_shape`
  （`R.<类型>.<名>`）、`is_bare_r_ref`（`R.<类型>`）。决议逻辑：类型
  不在白名单 → TD-F-517 附 16 种列表；无池 → TD-F-517（未加载任何
  含资源的依赖，须先经 `@外部依赖库` 声明含 R.txt 的 AAR）；符号不
  存在 → TD-F-517；优胜库 `不打包` → TD-F-517；数组形态（`int[]`）
  返回 `array_of(int32)` 并写 `is_resource_array` +
  `resource_array_values`；标量与 styleable int 行（值为小十进制
  索引）均作 int32 常量。钩子位置：`check_field_access` 首行（完整
  形态拦截；随后 `R.<类型>` 不完整引用分两种文案报 TD-F-517）；
  `check_expr` 的 IdentifierExpr 分支（裸 `R` → TD-F-517）与
  IndexExpr 分支（对象为资源数组时校验下标后返回 int32）；
  `check_java_expr` 的 FieldAccess 分支首行（先拦截再递归求值
  object，否则内层 `R.<类型>` 会先报不完整）与 IndexExpr 分支（同款
  下标校验）；`check_assign`（资源引用/`R.<类型>`/裸 `R` 作左值均报
  TD-F-517“资源引用是常量，不可赋值”，另含 IndexExpr 左值的数组形
  态）。`R` 作普通标识符定义检查加在 9 处 `is_keyword_name` 调用点
  （类名、字段名、方法名、方法参数、属性读名、属性写名、属性参数
  （改为 `else if` 链）、事件名、变量声明）与 `check_java_var_decl`
  首行（@code 局部变量）。`FieldAccessExpr` 新增资源注解字段
  `is_resource_ref`、`is_resource_array`、`resource_id`、
  `resource_array_values`（sema 写、HIR 读）。
- HIR（`src/hir/hir_builder.cpp`）：`lower_expr` 的 FieldAccessExpr
  分支（资源标量折叠为 IntLit，`int_value = resource_id`，类型取
  `expr_type`）；IndexExpr 分支（资源数组折叠为 IntLit，取
  `resource_array_values[下标]`，下标非 IntLiteral/越界时防御性失
  败）。@code 路径的 `desugar_java_expr` 对共享节点回退到
  `lower_expr`，故 @code 内资源引用同样折叠。
- DEX R 类生成（`src/backend-dex/dex_backend.cpp`）：
  `append_resource_carriers`（每已打包库生成外层 `R` 空类 + 每类型
  一个 `R$<类型>` 类，父类 `java/lang/Object`；字段 `public static
  final`（0x0019），标量值 = 最终 ID，数组值 = 成员 ID 数组；`不打包`
  依赖不生成；字段按名排序、类按包名+类型排序；同名类已存在时跳过）；
  在 `emit_dex()` 与 `emit_dexes()` 内 `build_carriers` 之后、空检查
  之前追加（只有资源、无载体的程序也产 DEX）。R 类包名取 AAR
  AndroidManifest.xml 的 package 属性（`read_axml` 解析；解析失败
  或含非 ASCII 时回退到 `tiedirect.res.lib<N>` 形态）；R 类字段进
  field_ids（计入 §5.2 计数，资源多的工程可能因此触发 multidex，
  是预期行为）。原生后端与 DEX 用法均降为整数常量（sema 决议后
  HIR 折叠；R 类本身仍生成，供 V-S9 与 @code 的 Java 侧引用存在性
  检查）。
- 发射器 static_values（`src/backend-dex/dex_emit.cpp`）：现
  `static_values_off` 恒写 0，R 字段值须补 encoded_array 发射（map
  类型码 0x2005，校验器 `dex_verify.cpp` 的 map 检查将其作变长节通
  过，无需改校验器；但须在 map_list 登记 0x2005 条目，条目按偏移排
  序）。`CarrierField` 须加常量初值字段（`has_constant_value`、
  `constant_value`、`constant_array`）。自验 item 64 扩展：类名末段
  含 `$` 时除 `$Code`/`$<数字>` 外，另许 `R$<白名单类型>`。
  `build_class_data` 拆分 static/instance 两节（旧实现 static 数恒
  写 0，因既有载体类无静态字段；现 static 节在前、instance 节在后，
  各节内按 field_idx 升序、idx_diff 节内累进）；static_values 构建
  （每类一项 encoded_array：uleb128 字段数 + 每 static 字段一个
  encoded_value，int 用 VALUE_INT 0x04 最小字节符号扩展、int[] 用
  VALUE_ARRAY 0x1c、无初值 static 字段用 VALUE_ZERO 0x1e、无 static
  字段的类无此项；与 code_off 无关，不参与定点迭代）；布局循环加
  static_values 段（变长项紧密排列、段首 align4）；map_count 加
  0x2005 一项；组装段 class_defs base+28 写 `static_values_offs[i]`
  （原恒 0）、memcpy static_values 项、map 组装加
  `{kMapEncodedArray, static_values_count, first_sv}`。
- 打包接线（`src/packaging/packaging.cpp`）：`build_apk` 在 Manifest
  条目后、.so 条目前插入 res/ 条目（仅已打包库，`PackagedResFiles()`
  已按路径字典序；DEFLATED 方法 8；zip_writer 的 DOS 时间恒为
  1980-01-01；条目名含非 ASCII 报 PKG-451；`.xml` 文件须为二进制
  AXML（魔数 `03 00 08 00`）或源码文本 XML（可带 UTF-8 BOM 与前导
  空白，首个非空白须为 `<?xml`），否则 PKG-451）。ZIP 顺序
  `AndroidManifest.xml` → `res/…`（按 `res/` 内路径字典序）→
  `assets/…` → `lib/<abi>/lib*.so` → `classes.dex` →
  `classes2.dex`…… → `META-INF/…`（与 W7 的多 dex 顺序一致）。
  `不打包=真` 的依赖打包时不含其 `classes.jar` 与资源。
- verify-apk V-S9（`src/packaging/apk_verify.*`）：只凭 APK 字节，
  res/ 声明（经 `ExtractResourceDeclarations`，与池内同一规则）↔
  R 类字段双向核对（anim↔animator 交叉；styleable 声明须有 int[]
  字段；attr 声明须有独立 int attr 行或为某 styleable 后缀；id 声明
  须有 int id 行；R 字段反向须有声明；styleable int 字段后缀须为已
  声明 attr 或 `android_` 前缀）、最终 ID 在不同 (类型, 名) 间无冲
  突（styleable 索引按 styleable 排除）、失败码 PKG-451。无 res/
  且无 R 类时跳过（`passed=true, skipped=true`），DEX 元数据读不到
  时跳过（V-S7 负责结构失败）。`DexInfo` 新增 `StaticFieldValue`
  {cls, name, type, has_value, value, array_values}、`static_fields`、
  `static_fields_ok`；新增 `DexReadEncodedValue`（只认 VALUE_INT
  0x04、VALUE_ARRAY 0x1c、VALUE_ZERO 0x1e，其它返回失败；位域正确：
  `value_type = byte & 0x1f`、`value_arg = byte >> 5`）；`ReadDexInfo`
  读 field_ids（表头偏移 84）并解析 class_data 的 static 字段索引
  （节内 diff 累进）与 static_values（计数须等于 static 字段数；
  解析失败只置 `static_fields_ok=false`，不影响 `info.ok` 即
  V-S7）。
- 端到端证据（手工，主机侧，未发用户上机）：`/tmp/res-e2e/resapp`
  （`tiecc new resapp --apk` 脚手架 + 合成 AAR `deps/test.aar` +
  main.t 用 `R.string.app_name`、`R.layout.main`、
  `R.styleable.MyView[0]`）跑 `tiecc build-apk --verbose`：`resource:
  test.aar R.txt rows=8 ids=0x7f010000-0x7f040000 res files=2`；
  `dex[1]: methods=8/65536 fields=9/65536 classes=7`；APK 82,156 字节，
  SHA-256 `8f1b1e2ec5423ce85e27bec3703857ae599c6aa054a9a228b29432fc48819684`；
  ZIP 顺序 Manifest → res/layout/main.xml → res/values/values.xml →
  lib → classes.dex → META-INF；`verify-apk --verbose` PASS，含
  `[verify] 资源：ok（res/ 条目与 R 类字段一一对应；最终 ID 无冲突
  （R 字段 8 个，res/ 条目 2 个））`。

### 诊断码定稿清单（C-18，全仓核对）

- **TD-F-517**（新码，全仓零命中后启用）：资源引用不存在、类型不
  在白名单、`R` 作普通标识符定义、引用 `不打包` 依赖的资源、非常量
  数组下标、裸数组引用、资源引用作赋值目标。**TD-F-506 已被占用**
  （解析器顶级/注解位置错误，`src/parser/parser.cpp`、`parser.h`、
  `tests/parser/test_parser.cpp`）；TD-F-501–516 均已占，517/518/
  519 全仓零命中，取 517。
- **PKG-451**（新码，全仓核对空闲，仅设计稿/报告提到）：res/ 形态
  错、1:1 缺失、非 ASCII 资源文件名、V-S9 失败。
- **V-S9**（新检查项）：V-S8 已被 .so 条目名与 lib_name 须 ASCII
  检查占用（D-INT-40，失败码 PKG-447），资源检查用新项 V-S9，失败
  码 PKG-451（`apk_verify.h` 注释已预留此口径）。
- **BND-135 不启用**：设计 §6.2 写 R.txt 格式不符报 BND-135；既有码
  BND-151（行格式不符，`r_table.cpp:76`）、BND-152（值格式不符）已
  覆盖，C-18 不改旧码，BND-135 空闲但不启用。

### 设计偏差（实现与设计不符处，逐条）

1. **XML 形态校验（§6.1 前提不成立）**：设计称“AAR 的 res/ 已是
   编译形态（库构建时 aapt 已编译）”、“源码形态 XML 即报错
   PKG-451——AAR 的 res/ 不应含源码形态 XML”。实测 43 个 AAR 的
   res/ XML 共 **836 个源码形态、0 个二进制 XML**（appcompat 的
   `res/layout/*.xml`、`res/values/values.xml`、`res/drawable/*.xml`
   均以 `<?xml` 开头；另有 PNG 165 个、其它 10 个）。标准 Maven AAR
   的 res/ 本就是源码形态，编译只在应用构建时由 aapt2 做。按字面
   实现将拒掉全部真实 AAR。改为二进制 AXML 与源码文本 XML 均原样
   通过，无法解析的 XML（既非二进制 AXML 魔数 `03 00 08 00`、又非
   `<?xml` 文本开头）报 PKG-451。非 ASCII 资源文件名报 PKG-451
   （按设计，无反证）。
2. **1:1 检查（§6.2 逐库 1:1 不成立）**：设计称“`res/` 条目与 R.txt
   行须一一对应（任一方向缺失均报 PKG-451——AAR 自身不一致）”。
   原型验证：appcompat 单库即多处“行多于条目”（anim
   `fragment_fast_out_extra_slow_in`、layout `notification_*`、
   dimen `compat_*`、color `androidx_core_*`、id 153 行 vs values
   声明 9 个、styleable 数组缺声明等）。根因：R.txt 是合并符号表，
   含传递依赖符号（如 core、fragment 的资源）与布局内 `@+id` 隐式
   声明；`int id async 0x0` 这类行对应的是 `<enum name="async">`，
   不是 id 声明。改为**合并池比对**（全部已加载的已打包库 + 应用，
   不再逐库），任一方向缺失报 PKG-451。C++ 探针最终数：正向缺失
   **98 行 / 32 个去重（类型，名）对**，反向缺失 **0**，合并后
   finals 6,397 个，标量 final ID 4,390 个全不重复。32 个正向缺失
   全部是语料版本 skew（定义 AAR 不在 43 个之中，或框架资源）：
   attr `animate_relativeTo`（material 的 R.txt 为 0x0 行、未在任何
   库 values 中声明）+ 3 个 styleable `*_animate_relativeTo`；bool
   `abc_allow_stacked_button_bar`；color
   `abc_input_method_navigation_guard`；drawable
   `abc_ic_star_black_16dp/36dp/48dp`、
   `abc_ic_star_half_black_16dp/36dp/48dp`、
   `abc_text_select_handle_{left,middle,right}_mtrl_{dark,light}`
   （文件实为无 dark/light 后缀的 `.png`）、
   `notification_template_icon_bg/low_bg`（框架 drawable）；string
   `abc_font_family_{body_1,body_2,button,caption,display_1,display_2,
   display_3,display_4,headline,menu,subhead,title}_material`。
3. **BND-135 不启用**：见诊断码定稿清单（BND-151/152 已覆盖）。
4. **TD-F-506 已被占用 → TD-F-517**：见诊断码定稿清单。
5. **V-S8 已被占用 → V-S9**：见诊断码定稿清单。
6. **res/ DEFLATED 编码器**：设计 §6.3 写 DEFLATED 级别 6；实现用
   shipped zip 编码器（stored 块的 DEFLATE 格式，与 Manifest 一致，
   D-C8 同款偏差），方法字段仍为 8。
7. **框架 attr 数组成员取 0**：`int[]` 成员中 `android_` 前缀的
   attr（如 `android:layout_width`）无 ID 来源（框架 attr ID 不在
   AAR 内），取 0；须后续接 android.jar 的 R$attr 常量表（已知缺口）。
8. **DEP-1 最小接线**：`@外部依赖库` 类注解的依赖提取是第 2 段遗留，
   本段按最小形态补齐（只认类级注解；参数文本重建后交
   `ParseDependencyDecl`；相对路径以声明文件所在目录为 base_dir）。
9. **BND-118 既有局限（非 W8 引入）**：用
   `BindingTable::load_from_dependencies` 全量加载 43 个 AAR 时，
   lifecycle-livedata-core-2.3.1、media-1.7.0、webkit-1.11.0、
   material-1.6.1 等 AAR 的 classes.jar 因泛型 Signature 擦除后与
   描述符不一致报 38 个 BND-118 错误（类解析器既有严格性）。真实
   构建中声明这些 AAR 作依赖会同样失败，属第 2 段遗留、W8 范围外。
   W8 的语料探针与套件因此改为直接读 zip 取 R.txt + res/（不解析
   类）。

### 测试中发现并修复的缺口（均属 W8 实现内修）

1. **校验器 133 项漏放行 R$ 类**：发射器自验 item 64 已放行
   `R$<白名单类型>`，但独立校验器 `dex_verify.cpp` 的 133 项未放行，
   资源-only DEX 报 TD-D-115“类名含 $ 但不是 $Code/$<数字> 形态：
   com/example/test/R$attr”。已修：133 项镜像 64 项规则（头为 `R`
   且尾为白名单类型），`dex_verify.cpp` 新增 include
   `binding/resource_pool.h`。连带：`tests/backend-aarch64/run_tests.py`
   补 `resource_pool.cpp` + `axml.cpp`（它也编 `dex_verify.cpp`）；
   `tests/packaging/run_tests.py` 的 BINDING 同样补
   `resource_pool.cpp`（其 `dex_emit.cpp` 早就用了 `IsResourceType`）。
2. **测试读取器 encoded_value 位域写反**（测试 bug，非实现错）：DEX
   encoded_value 首字节是 type 在低 5 位、arg 在高 3 位
   （`(arg<<5)|type`，如 4 字节 VALUE_INT 首字节 0x64）；
   `tests/dex/test_resources.cpp` 读取器曾写反。`apk_verify.cpp` 的
   `DexReadEncodedValue` 是对的（`value_type = byte & 0x1f`）。另修：
   测试断言改用显式查找（map 的 `operator[]` 会默认插入 0 值，
   `MyView_title == 0` 曾空过）。
3. **type_id 仅标量行消耗**：`BuildTables` 只在标量分支分配 type_id，
   styleable 不占；故夹具中 attr=3（title 0x7f030000）、id=4
   （my_button 0x7f040000），不是此前认为的 attr=4。已修正 dex/
   sema/packaging 三处测试期望与 `resource_pool.h` 头注释。
4. **V-S9 检查 2 漏 attr/id 声明集**：检查 2 只查 `declared` 集，
   `<attr name>` 声明在 `attrs` 集、`@+id` 声明在 `ids` 集，会把合法
   的 `R.attr.title` / `R.id.*` 字段误判为缺失（打包自验报
   PKG-451）。已修 `apk_verify.cpp` 检查 2：attr 字段认 `attrs`，
   id 字段认 `ids`。
5. **1:1 检查集合口径**：attr 行只查了 `declared` 表，没查 `<attr
   name>` 所在的 `attrs` 表；id 行只查了 `@+id` 所在的 `ids` 表，
   没查 `<item type="id">` 所在的 `declared` 表——初测正向缺失
   3,273 处（原型 68 处）。修后正向 113 处；再查反向缺失 62 处全是
   enum/flag 名——它们只应作正向证据，不应反向要求有行；另
   `view_tree_lifecycle_owner` 等 id 的真实声明形态是 values 里的
   `<id name="..."/>` 标签，扫描器漏了该标签。修复：
   `ResourceDeclarations` 新增 `enum_names` 向量（enum/flag 名进该
   表，不进 `ids`）；`DeclaredSets` 新增 `enum_ids`（只作正向证据）；
   `RecordXmlElement` 加 `<id name>` → `ids` 分支；正向 id 检查三路
   并查（`ids`、`enum_ids`、`declared` 的 `(id, 名)`）。修后探针最终
   数：正向 98 行 / 32 个去重对（全部是版本 skew）、反向 0、标量
   final ID 4,390 个不重复。
6. **活动锚点缺口（MFT-341）**：手工端到端发现：只有 R 类的 DEX
   仍使 `has_code=true`（驱动 `driver.cpp:567`：`manifest_decl.has_code
   = has_dex`），清单便声明 `TieDirectActivity` 为主活动，而 DEX
   里没有它——V-S7 MFT-341 正确拦住，且真机上也会起不来。根因：W8
   打破了“有 DEX ⟺ 有载体类”的等价（`manifest_gen.cpp:549-551`：
   `main_activity = decl.has_code ? package.TieDirectActivity :
   android.app.NativeActivity`）。已定修法：在 `build_carriers` 里把
   `want_activity` 扩展为“资源池将产 R 类时同样要活动锚点”（W5 已
   定：任一载体类都须 TieDirectActivity 作锚点，W5 起统一补上；R 类
   虽非载体类，但含 R 类的 DEX 须有锚点，否则清单声明无法兑现）。
   `build_carriers` 已收 `bindings` 参数，可经
   `bindings->resource_pool()` 判：任一已打包库 `LibrarySymbols(i)`
   非空即要锚点；`bindings == nullptr` 时返回 false（既有测试
   `build_carriers(ir,..., nullptr, diags)` 行为不变）。备选方案 A
   （驱动侧按 DEX 是否含 TieDirectActivity 定 has_code）已否决：
   会连带触发 MFT-342（hasCode=false 却有 DEX）且丢掉 R 类，改动面
   更大。修后手工端到端 rc=0（见上“端到端证据”）；dex 测试期望随
   之订正：类数 5→6、field_ids 7→8、field_ref_count 7→8、
   method_ref_count 0→8（活动锚点含 8 个方法引用与 mNativeHandle
   字段；探针 `/tmp/probe_res.cpp` 实测）。
7. **verify-apk CLI 打印漏 V-S9 行**：`cmd_verify_apk.cpp` 只映射
   V-S1..V-S8（10 行），V-S9 被静默丢弃—— verdict 仍含 V-S9，但用
   户看不到资源行。已修：映射扩到 V-S9，打印 11 行（新增“资源”行）；
   help 文本与 `cmd_verify_apk.h` 注释同步；CLI 黄金用例 9 例同步
   更新（夹具均无 res/，资源行恒为 skip）。
8. **hir/ir 套件链接缺 resource_pool.cpp**：sema.cpp 引用
   `IsResourceType`/`ResourcePool::Find`，hir/ir 两套件的 runner
   未链 `resource_pool.cpp`，全量一轮中两套件以 0 通过记 FAIL（链接
   失败）。已修：两 runner 的 LIB_SRCS 各补 `binding/resource_pool.cpp`
   + `manifest/axml.cpp`；全仓核对：其余编 sema.cpp 的 runner
   （sema 本身）均已含 resource_pool.cpp。
9. **dex runner 不聚合 test_resources**：dex runner 只认 `TOTAL:` 行，
   test_resources 打的是 `resources-dex: 20/24 passed`，24 个断言从
   未计入 dex 总数（W7 全量 1548 亦不含）。已修：test_resources 另打
   一行 `TOTAL: N passed, M failed, 0 skipped`，dex 总数现为 1572
   （1548 + 24）。

### 套件（新增断言数）

- binding 147/147（+42；新 `tests/binding/test_resources.cpp`）：
  白名单 16 种 + mipmap/raw/font 拒收；合成夹具 A（string/layout/
  drawable/color/attr/id/styleable 数组齐全）正向：最终 ID 取值
  （app_name 0x7f010000 等）、styleable int 行取索引、int[] 成员解析
  （attr 成员取最终 ID、`android_` 成员取 0）、`LibrarySymbols` 9
  行、`PackagedResFiles` 字典序、空 package 兜底
  `tiedirect.res.lib0`；负向：R.txt 行无声明 → PKG-451（正向恰 1
  处）、res/ 文件无行 → PKG-451（反向恰 1 处）、mipmap 行两路跳过；
  交叉规则：anim↔animator、`.9.png` 去后缀、style 名点→下划线、
  enum/flag 正向证据且反向不要求、`<id name>` 双向、依赖靠前者优先
  （后库 R 字段值取优胜者最终 ID）、`不打包` 库 res/ 不进打包清单；
  `ExtractResourceDeclarations`（二进制 AXML 只记文件型、PNG 只记
  文件型、`@+id` 与 enum 名分表）；语料对照：43 AAR（递归遍历
  `依赖库/` 整目录）、R.txt 15,114 行、finals 6,397、正向 98 行、
  反向 0、去重正向缺失恰为 32 个已核实 skew 对（任一新缺失即失败）、
  标量 final ID 4,390 个不重复、每库摘要 43 行、包名兜底。语料缺失
  时打印 `SKIP` 并 exit 0（run_all 按 `^PASS `/`^FAIL ` 行计数，无
  TOTAL 行，SKIP 行不计入也不失败）。runner 重构为 `build_and_run`
  （test_binding 用 androidx 目录、test_resources 用父目录 `依赖库/`
  作语料根，源表加 `resource_pool.cpp` + `axml.cpp`）。
- sema 142/142（+14；`tests/sema/test_sema.cpp`，AST 程序化构造，
  合成资源池与 binding 夹具同口径：string app_name/hello、layout
  main、styleable MyView 数组 + attr title；仅标量行占 type_id：
  string=1、layout=2、attr=3）：标量取值（`R.string.app_name` →
  `is_resource_ref`、resource_id 0x7f010000）、layout 取值
  （0x7f020000）、数组下标（`R.styleable.MyView[0]` →
  `is_resource_array`、成员 [attr 最终 ID, 0]）、不存在引用、无池、
  裸 `R`、`R.<类型>` 不完整、白名单外类型（mipmap）、`R` 作类名、
  `R` 作变量名、引用 `不打包` 依赖资源、非常量下标、越界下标、资源
  引用作赋值目标——全部报 TD-F-517。辅助：`make_test_resource_pool`、
  `make_resource_bindings`、`run_res_expr`、`res_ref_of`；类型名
  `整数` = int32。runner 补源 `binding/resource_pool.cpp` +
  `manifest/axml.cpp`。
- dex 1572/1572（+24；新 `tests/dex/test_resources.cpp`）：合成资源
  池 → `DexBackend::emit_dex()` → 迷你读取器读回 class_defs/
  field_ids/static_values：R 类 6 个（`R`、`R$string`、`R$layout`、
  `R$styleable`、`R$attr` + 活动锚点）、字段值（app_name 0x7f010000、
  hello 0x7f010001、main 0x7f020000、title 0x7f030000、MyView_title
  索引 0、MyView_android_layout_width 索引 1、MyView 数组
  [0x7f030000, 0]）、field_ids == 8、field_ref_count == 8、
  method_ref_count == 8、两次构建逐字节一致、不打包依赖无 R 类无
  DEX、无资源池无 DEX（问候行为不变）。runner 补源
  `resource_pool.cpp` + `axml.cpp`、TESTS 加 `test_resources`；另修
  `test_dex_emit.cpp:245` 聚合初始化缺 `CarrierField` 新字段
  （`{{"f", "", 0x2, false, 0, {}}}`）。
- packaging 222/222（+25；第 25 节 V-S9 + res/ 打包，
  `tests/packaging/test_packaging.cpp`）：合成夹具与其它套件同口径，
  另加 `R$id`（my_button 只由布局 `@+id` 声明，覆盖检查 2 的 ids
  分支；标量类型顺序 string=1、layout=2、attr=3、id=4，故 my_button
  0x7f040000）；正向：含 res/ + R 类的 APK 构建成功、ZIP 顺序
  Manifest(0) → res/layout/main.xml(1) → res/values/values.xml(2)
  → .so(3) → classes.dex(4) → META-INF、res/ 条目 DEFLATED（方法
  8）、自验 V-S1..V-S9 全过且 V-S9 非跳过；负向 1–3（最终 ID 冲突、
  DEX 缺 R$layout、R 类多余字段）走 `assemble_zip` 无签名包
  （V-S1..V-S3 跳过）验证仅 V-S9 失败且码为 PKG-451，另冲突例加验
  `build_apk` 自验同样拦住（坏资源打不出包，PKG-451）；负向 4：
  形态不符的 `.xml`（非 AXML 非源码 XML）→ 打包期 PKG-451；负向 5：
  非 ASCII 资源文件名（经 `BuildTables` 绕过 1:1，只测打包侧校验）
  → 打包期 PKG-451。手写 R 类 DEX 助手 `make_res_dex`（字段按名排
  序：MyView < MyView_android_layout_width < MyView_title）。既有 6
  处 `vr.items.size() == 8` 检查改为 9（V-S9 恒占一项，含跳过时）；
  runner BINDING 加 `resource_pool.cpp`（MANIFEST 已有 `axml.cpp`）。
- cli 81/81（+6；`tests/cli/run_tests.py`，合成 AAR 用 Python
  zipfile 现场生成，Dummy.class 用手写最小 class 文件字节码——137
  字节，magic + 52 版 + 9 项常量池 + 空 `<init>`，已用 `javap -c`
  验证；AAR 须含 `classes.jar`（空 zip 报 BND-106）与
  `AndroidManifest.xml`（缺失报 BND-108）；`@外部依赖库` 路径以
  声明文件所在目录为 base_dir（`src/main.t` 声明 `"deps/test.aar"`
  会解到 `src/deps/test.aar` 而报 BND-142，须写
  `"../deps/test.aar"`））：res-new、res-build-apk（`--verbose`，
  rc=0）、res-verbose-line（`resource: test.aar R.txt rows=8
  ids=0x7f010000-0x7f040000 res files=2`）、res-apk-contents
  （res/layout/main.xml、res/values/values.xml、classes.dex 均在
  包内）、res-verify-apk（PASS 且含 `[verify] 资源：ok`）、
  res-missing-ref（引用不存在的资源 → TD-F-517，rc=1）。另 9 个
  verify-apk 黄金用例随 V-S9 行同步更新为 11 行逐字比对（见上第 7
  条）。
- 其余套件数不变：native 825、hir 33、ir 132、lexer 7、manifest
  109、parser 9、permission 5、runtime 805、e2e 1。

### 已知遗留（W9 接管 / 本轮发现的缺口，不修）

- **真机验收**：W8 的 APK 只作主机端到端证据，未发用户上机；资源
  引用在真机上的实际取值、res/ 的设备侧加载、R 类字段的 Dalvik 侧
  可见性待 W12（V8–V19）。
- **E-6 仍遗留**：恰 65,536 个引用的单 dex 成功发射仍不在套件内覆盖
  （`tests/dex/test_dex_emit.cpp:1285` 明文），W7、W8 均未补。
- **mipmap/raw/font 不进白名单**：语料中无此三类，未来含这些类型的
  AAR 须扩白名单（`resource_pool.h` 的 `kResourceTypeWhitelist`）。
- **`android_` 数组成员取 0**：须后续接 android.jar 的 R$attr 常量表
  （见偏差 7）。
- **BND-118 既有局限**：见偏差 9，属第 2 段遗留。
- **W6/W7 遗留未动**：见 W5、W6、W7 各节末（W4 code-a-demo、W6
  权限演示重建等均未在本轮重验）。

## W9：Manifest 收尾（静态 `<receiver>` + MFT-301 移除 + 组件模型补齐 + MFT-345）

### 交付

- 全量套件 **4135/4135**（W8 基线 4090，+45）：native 825、binding
  147、cli 86（+5）、dex 1579（+7）、hir 33、ir 132、lexer 7、
  manifest 127（+18）、packaging 233（+11）、parser 9、permission 5、
  runtime 809（+4）、sema 142、e2e 1。完整输出见
  `~/workspace/runall-w9-rest.log`（其余套件）与各套件小结。注：本
  机单核编译慢，dex 套件单跑约 11 分钟，`tests/run_all.py` 的
  600 秒单套件超时容不下 dex（基线在 W8 时同样超时，见
  `~/workspace/runall-w9-baseline.log` 的 `TimeoutExpired`），故全
  量数由各套件分跑汇总，非一次 `run_all.py` 直出；套件内容与计数
  口径不变。
- 静态 `<receiver>`（§7.3，S3-N22）：`@附加清单` 写 receiver 节点
  即生成静态声明。`android:exported` 与 `intent-filter` 必填，缺一
  报 **MFT-345**（新码，全仓核对空闲：实现前除设计稿附录 A.4 与
  DECISIONS 的预留提及外无任何代码占用）；类须为编译器生成的
  `TieDirectReceiver`，否则报 **MFT-346**（新码，实现前全仓零命
  中）；第 2 段 §3.5 的 MFT-301 临时报错“静态 receiver 第 3 阶段交
  付，请用 `注册广播接收器()` 动态注册”退役——该分支删除，旧测试
  改为断言 MFT-345 且无“第 3 阶段交付”字样；**MFT-301 码本身保留**
  （C-18：只加不改，旧码不复用、不删除），仍用于白名单外节点、
  intent-filter/queries/provider 子元素越界、权限名非法。
- `onReceive` 走同一事件分发：第 2 段 §3.1 的映射表不变——载体
  `TieDirectReceiver.onReceive` 转发 `nativeOnBroadcast`，
  `td_on_broadcast` 按 action 查表 fire（`#获得广播`）。静态
  receiver 与动态注册的同一动作同时存在时，Android 为两路各建
  一个接收器实例，两路都会收到广播，**不去重**（实现注释、
  `driver.cpp` 的 `--verbose` 行注释与本节均写明）。日志形态：
  同一广播到达两次，logcat 出现两行 `broadcast received <动作>`，
  `#获得广播` 事件块执行两次——主机套件
  `test_receiver_static_and_dynamic_both_fire` 覆盖（动态注册后
  两次调 `td_on_broadcast`，`g_h_calls == 2` 且日志行数 +2）。
- 载体触发补线：只声明静态 receiver、源码既不订阅 `#获得广播` 也
  不调 `注册广播接收器()` 的程序，以前不会生成 `TieDirectReceiver`
  （`needs_receiver` 只看 IR），清单将指向 DEX 里不存在的类、C5
  以 MFT-341 让构建失败。现驱动层在 DEX 发射前经
  `collect_static_receivers`（`manifest_gen.h`，扫 fragments +
  raw_nodes，只认生成类）算出标志，经 `DexBackend::set_static_receiver`
  传进 `build_carriers(..., static_receiver=true)`；接收器触发同
  样补 Activity 锚点（W5 既有规则）。CLI 端到端 `recv-build-apk`
  即此形态（静态声明-only），构建成功即证明触发链通。
- `--verbose` 静态 receiver 行（第 2 段无此行，新增）：每静态
  receiver 一行，形态 `manifest: static receiver <类名>
  exported=<true/false> actions=<动作1,动作2,...>`。
- verify-apk：V-S7 row9 扩展——命名 `<包>.TieDirectReceiver` 的
  receiver 节点须带 exported + intent-filter（缺一即 MFT-345），
  类须在 DEX 里（缺失即 MFT-341）；其它类名的 receiver 不归本检查
  （库组件的类存在性是 C5 的构建期事项）。正/负向各进 packaging
  套件（负向按 17b 手法：生成好清单后改树、重序列化、重组包重签名）。

### 组件模型补齐清单（逐项：缺什么、补了什么）

以第 2 段设计 §3.5、§6.2/§6.3 对照 `src/manifest/*` 现状逐项核对：

| # | 缺口 | 补齐 | 码 |
|---|---|---|---|
| 1 | 静态 receiver 被 MFT-301 一刀拒绝，无生成语义 | 删除临时报错分支；receiver 节点正常生成 | MFT-301 退役（码保留） |
| 2 | receiver 的 exported/intent-filter 无必填规则（MFT-343 只在带 filter 缺 exported 时触发，无 filter 的 receiver 静默通过） | 两者必填，缺一即报 | MFT-345（新） |
| 3 | receiver 类名无约束（任意不存在/用户自写类都进清单） | 只许生成类（绝对名或相对 `.TieDirectReceiver`），其余拒绝 | MFT-346（新） |
| 4 | MFT-343 的 exported 规则漏了 provider（activity/service/receiver 有，provider 无） | provider 加入 MFT-343（fragment 路径与 AAR 合并路径原已覆盖） | MFT-343（既有） |
| 5 | provider 子元素全无校验（任意子元素静默通过） | 白名单 meta-data/intent-filter/grant-uri-permission/path-permission/property，越界报 MFT-301 | MFT-301（既有） |
| 6 | provider 缺 `android:authorities` 无校验（平台无默认值、至少须一个 authority，见 `<provider>` 官方文档） | 缺/空即报；fragment 路径与合并组件路径同查 | MFT-347（新） |
| 7 | 嵌在组件里的 intent-filter 从不校验（只有根 intent-filter 走校验；action/category 缺 `android:name` 的空条目静默进清单） | 抽 `check_intent_filter` lambda，根与嵌套同走；action/category 缺名即报 | MFT-306（既有） |
| 8 | 组件的 `android:exported` 取值无校验（`exported="yes"` 静默进清单） | 只许 `"true"`/`"false"` | MFT-348（新） |
| 9 | C5 类存在性检查只看 raw_nodes/components，`@附加清单` fragments（驱动真实路径）完全逃过 | `run_manifest_checks` 内解析 fragments 逐项查类（解析失败跳过不重复报，生成期已报 MFT-303） | MFT-341（既有） |
| 10 | 组件类名不支持相对形态（`.Foo` 在 C5 与生成时都按字面比对，必失败） | 生成前统一按包名展开（fragment + raw_nodes），C5 同规则解析；接收器相对名 `.TieDirectReceiver` 同样接受 | 无新码（Android 相对名规则） |
| 11 | fragment 属性全按字符串写 AXML（见下“布尔类型”条） | 见下 | — |

- **布尔类型（第 11 项的根因，第 2 段 W7 潜伏缺口）**：fragment
  属性经 `ToAxmlAttr` 全写 TYPE_STRING，但 Android
  `TypedArray.getBoolean` 只认 TYPE_INT_BOOLEAN，非布尔/整数值
  经 `Integer.decode(String)` 强制转换、失败回默认值（官方文档），
  故 fragment 里 `android:exported="true"` 在设备上读回是 false
  （`hasValue` 为真、安装不报错，值却静默变 false）——MFT-345
  要求的 exported=true 若无此修复即形同虚设。本轮在 `ToAxmlAttr`
  把已知布尔型 `android:` 属性（exported、enabled、debuggable、
  hasCode、persistent、multiprocess、grantUriPermissions、
  allowBackup、largeHeap、supportsRtl、extractNativeLibs、
  usesCleartextTraffic、resizeableActivity、directBootAware、
  requestLegacyExternalStorage、required）的值 `"true"`/`"false"`
  写成真正布尔（0x12），与主 Activity 的既有写法（D-INT-23）
  一致；其余值仍走字符串（exported 的非法值由 MFT-348 在校验期
  拦截）。套件断言重解析后 exported 的 kind 为 Bool。
- **未补的**：重复声明同一组件（两个 fragment 写同一 activity 名）
  仍只报 MFT-394 警告且两个节点都进清单（第 2 段既有行为；安装器
  对重复组件的反应未经核实，不在本轮改）；`activity-alias` 未进
  白名单（第 2 段形态不变）；provider 的 authorities 只查非空，
  不校验点分形态（单段 authority 合法性的官方口径未核实，不误报）；
  service/provider 的运行时接线不在第 3 段（只做清单声明与校验，
  不发运行时代码——已守住）。

### 套件覆盖（正/负向数）

- manifest 127（+18）：静态 receiver 黄金正向 2（完整节点进
  AXML：布尔 exported + action；相对名展开）；MFT-345 负向 2
  （缺 exported、缺 intent-filter）；MFT-346 负向 2（绝对/相对
  外来类名）；MFT-301 退役 1（同 fragment 改断言 MFT-345 且无旧文
  案）；`collect_static_receivers` 1（只收生成类、actions 顺序）；
  provider 4（MFT-343、grant-uri-permission 正向、junk 子元素
  MFT-301、MFT-347）；MFT-306 嵌套 action 缺名 1；MFT-348 1；布尔
  类型 1（fragment exported=true 重解析为 Bool）；C5 fragment 覆
  盖 2（未知类 MFT-341、生成类在 carrier_classes 通过）。
- dex 1579（+7）：`test_static_receiver_flag_builds_receiver`（标
  志开 → receiver + Activity 锚点；标志关且无 IR 需求 → 无载体）。
- runtime 809（+4）：`test_receiver_static_and_dynamic_both_fire`
  （两路调用 → 事件执行两次 + 日志行 +2）。
- packaging 233（+11）：V-S7 receiver 正向 3（DEX 双类、清单生成、
  APK 构建+自验通过）与负向 3（缺 exported → MFT-345、缺
  intent-filter → MFT-345、DEX 缺接收器类 → MFT-341），另 5 个为
  夹具断言（DEX 发出、APK 组装）。
- cli 86（+5）：`recv-new`、`recv-build-apk`（静态声明-only 形态，
  触发链端到端证明）、`recv-verbose-line`、`recv-verify-apk`、
  `recv-missing-exported`（缺 exported → MFT-345，rc=1）。
- 其余套件数不变：native 825、binding 147、hir 33、ir 132、lexer 7、
  parser 9、permission 5、sema 142、e2e 1。

### 与设计有偏差的地方（逐条）

1. **静态 receiver 的类须为 `TieDirectReceiver`“或其子类”（§7.3），
   本轮只认生成类本身**：第 3 段不存在编译器生成的接收器子类，
   且用户自写子类的形态是第 4 段标准库迁移的事；清单层也拿不到
   IR 类的继承链，无法验证“某类是 TieDirectReceiver 的子类”。
   故 MFT-346 按精确名执行（绝对名与相对名），子类名出现时同样
   报 MFT-346。待第 4 段用户自写接收器类形态定稿后放宽。
2. **静态 receiver 在应用进程未启动时收到广播（V14 前半）的冷
   启动路径不在本轮**：本轮保证的是清单声明、DEX 类存在、同一
   事件分发（进程已在运行时，静态实例的 `onReceive` 经已注册的
   native 到达 `#获得广播`）。进程未启动时系统只会实例化接收器
   类，`.so` 从不加载（`NativeActivity.onCreate` 才
   `System.loadLibrary`；`td_register_carrier_natives` 只在
   `td_input_init` 里跑）——`nativeOnBroadcast` 无注册实现，且
   即使加载了 `.so`，事件表与窗口句柄也未初始化，`#获得广播` 的
   事件块无从执行。V14 前半要通过，须另立冷启动设计（接收器侧
   加载库 + 运行时冷初始化 + 事件订阅重建），属 W10/W12 的待定
   项，不在本轮擅自改载体模板方向。W12 验收 V14 时以此为准。
3. **空 intent-filter 只查存在、不查至少一个 action**：设计
   §7.3 只写“intent-filter 必填”；无 action 的 filter 永不匹配，
   但属无用而非非法，本轮不加码。
4. **MFT-345/346/347/348 四个新码**：设计附录 A.4 只列 MFT-345；
   MFT-346（外来接收器类）、MFT-347（provider 缺 authorities）、
   MFT-348（exported 非布尔值）是补齐清单新增的，均按 S3-N30
   的 MFT-345+ 区间取号、实现前全仓核对空闲（MFT-346/347/348
   实现前零命中；MFT-345 实现前仅设计稿预留）。设计稿附录 A.4
   须补三行（W13 文档订正时带）。
5. **v2/v3 验签与演示工程未动**：W10 的事（范围锁死）；service/
   provider 运行时接线未进第 3 段（只做声明与校验）。

### 已知遗留（W10 接管 / 本轮发现的缺口，不修）

- **V14 冷启动**：见偏差 2。真机验收时先验进程内静态分发（应用
  运行时发广播，两路日志），冷启动单独立项。
- **重复组件声明**：见补齐清单“未补的”第 1 条（MFT-394 警告 +
  双节点进清单，第 2 段既有行为）。
- **E-6 仍遗留**：恰 65,536 个引用的单 dex 成功发射仍不在套件内
  覆盖（`tests/dex/test_dex_emit.cpp:1285` 明文），W7、W8 均未补。
- **mipmap/raw/font 不进白名单**：见 W8 遗留。
- **`android_` 数组成员取 0**：见 W8 遗留。
- **BND-118 既有局限**：见 W8 偏差 9，属第 2 段遗留。
## W10：v2/v3 签名验签（PKG-453）+ 三演示工程 + CLI 收尾 + W12 准备

### 交付

- **v2/v3 验签 RSA 阶段独立码 PKG-453**（`src/packaging/apk_verify.cpp`，
  另见偏差 1）：V-S2 的 `fail_code` 起 PKG-442、V-S3 起 PKG-443，
  证书公钥解析失败与 RSA 验签失败时切 PKG-453；结构/摘要失败仍
  PKG-442/443。`--no-sign` 语义不变（V-S1..V-S3 记 skip）；验签失败
  即 `verify_apk_bytes` 返 `ok=false`（fail-closed，`build-apk` 自验拒收）。
- **载体类构造缺口关闭**（设计 §4.2/§4.3 未规定用户如何实例化载体
  类，见偏差 2）：新增 `src/binding/carrier_classes.h/.cpp`
  （`AddGeneratedCarrierClasses`，5 类各合成一个 public `<init>()V`，
  已有同名类时用户 AAR 类优先、不报 BND-131），`driver.cpp`
  的 `loadBindingsForPipeline` 单点注入；`carrier_templates.cpp`
  新增 `has_carrier_alloc`（扫 `IrOp::Alloc`，覆盖函数、`$Code`
  方法与合成类方法），接进五个 `needs_*` 谓词；`td_runtime.c`
  新增 `td_forwarder_handle`（非零句柄直通、零句柄回退
  `g_td_activity_handle`），用于 10 个模板 forwarder（`shouldOverride`
  本就忽略句柄；`td_on_broadcast` 用自有查表；不进 `td_event_fire`，
  广播/输入泵语义不变；无 Activity 时仍返 NULL 丢弃，旧行为保留）。
- **三个演示工程**（`examples/webview-demo`、`examples/tts-demo`、
  `examples/overlay-demo`）+ `tiecc new` 三模板
  （`--webview-demo`/`--tts-demo`/`--overlay-demo`，各含 `--apk`
  含义，默认名 = 旗标名去 `--`，一次只能选一个，多选报 CLI-001）。
  资源演示复用 webview-demo（`deps/demo-res.aar` 二进制 +
  `deps/make_demo_res_aar.py` 生成脚本，与 CLI 测试的
  `_make_test_aar` 同形；`R.string.app_name` 重编号后恒为
  0x7f010000 = 2130771968）。
- **CLI 收尾**：`--multidex-keep`/`--no-multidex` 确认已在 W7
  （CLI-303/304 套件在）；`--verbose` 三行核实见下。
- **APK 与清单**：六个包重打进 `stage3/`（三演示 + 权限演示 +
  code-a-demo + res-e2e）+ 篡改包 `stage3/tampered-v2.apk`（V18 用）；
  三重验证全过；`stage3/W12-CHECKLIST.md`（V8–V19）。

### v2/v3 验签：PKG-447 碰撞与 PKG-453 定稿（C-18，全仓核对）

- 设计 §7.4/§10 V18/附录 A.5 写 PKG-447 是“第 2 段预留、本段启用”；
  实查第 2 段 D-INT-40 已占用 PKG-447（V-S8 非 ASCII `.so` 名，
  `apk_verify.cpp:1768` 与 `tests/packaging/test_packaging.cpp:1401,1429-1430`），
  D-INT-40 称该码“空闲”是错的。C-18 禁止复用；全仓 grep：PKG-441–452
  全占（450 = V-S6，451 = V-S9/资源，452 = multidex 序号），PKG-453
  实现前零命中 → 取 **PKG-453**。
- 设计“第 2 段只做摘要比较”不准确：V-S2/V-S3 自第 1 段起已做 RSA
  验签（`rsa_verify_pkcs1_sha256`，失败码沿用 PKG-442/443）；W10 只
  把 RSA 阶段拆出独立码（仿 V-S1 的形态：`fail_code` 起 PKG-441、
  RSA 阶段切 PKG-449）。v3 轮换信息不启用（签名器本就发空 attrs，
  已满足）；签名算法只 RSA（`ParseSigner` 已拒非 RSA 算法）。
- 篡改分期（须如实写，设计 V18 的措辞把两者混在一起）：内容字节
  篡改先败于摘要比较（PKG-442/443）；只有签名记录字节篡改（摘要完
  好、RSA 坏）才报 PKG-453。测试定位器走 EOCD → 签名块
  （`APK Sig Block 42`）→ v2/v3 对（`0x7109871a`/`0xf05368c0`）→
  签名记录（`Lp(signed_data)[min/max]Lp(sigs)Lp(pubkey)`，记录 =
  u32 算法 `0x0103` + `Lp(签名)`）翻转一字节。

### 演示工程形态（试探验证过的形态，逐项）

- **webview-demo**：字段持 WebView（`stdlib/WebView.t` 指代类，W10
  前已在仓内）+ onCreate 覆写里建实例并 `setContentView`（W8 试探
  形态；创建完毕里的 `#this.setContentView` 不走——`#this` 的 Java
  调用只在生命周期覆写里决议）+ 创建完毕里把字段先拷到 Java 局部
  再调方法（`#字段` 作 `addJavascriptInterface` 的接收者时 W6 拦截
  路径当局部变量查，TD-I-102，拷局部是 W6 已知绕法）+ 桥对象须是
  普通标识符结绳局部变量（`#桥对象` 不触发拦截）+ JS 开关
  `getSettings().setJavaScriptEnabled(true)`（分两句写——链式调用
  中间返回值 sema 不回填；WebView 默认 JS 是关的，不开则页内脚本
  不跑、V9 永不触发）+ data URL 自带页（见偏差 4）。
  问候方法内打 `JS桥调用 问候 …` 行；未标注的 `普通方法` 在 DEX 里
  根本不存在（只有 `@JavascriptInterface` 方法才生成 `nativeJs_`
  导出），JS 调它抛异常被 catch，页面显示“普通方法不可达”（V9 负向）。
- **tts-demo**：字段持 TextToSpeech（`stdlib/TextToSpeech.t` 指代类）
  + `speak` 用 `new Bundle()` 作第 3 参数（null 在 `#字段` 接收者下
  被当作局部变量名，TD-I-102；T1 形态）。
- **overlay-demo**：全部 Java 语句集中在一个 `@code` 块里；
  `TextView` 用 `append`（`setText` 因 `CharSequence` 重载歧义解不
  出）；`setOnTouchListener`/`getContext` 须把接收者强转为声明类
  （绑定表只查本类方法）；`WindowManager` 用字面量（静态字段访问
  `@code` 不支持：`window`/`-2`/`2038`/`8`/`-3`）；
  `SYSTEM_ALERT_WINDOW` 须用户在系统设置里手动授予“在其他应用上层显示”。
- **资源**：webview-demo 的 `@外部依赖库("../deps/demo-res.aar")` +
  `R.string.app_name == 2130771968` 判等打印固定行；构建打
  `resource: demo-res.aar R.txt rows=8 ids=0x7f010000-0x7f040000 res files=2`。

### 实现中修的 @code 缺口（均属演示 enabler）

- `hir/desugar.cpp` `resolve_java_method`：精确匹配步曾是死代码——
  它把 params 描述符传给 `find_method`，而后者的键是全描述符
  （params + 返回类型），精确匹配永不命中，全靠名 + 元数回退，
  同元数重载无法区分（如 `Context.getSystemService(String)` 与
  `getSystemService(Class)`；亦是 `setText` 歧义的成因之一）。
  改为按 params 段直接比对；回退保留。
- `ir/ir_builder.cpp`：Cast 与 Belongs 目标加入 `external_classes_`
  stubs（与 Alloc 同款前例；校验器要求每个 CheckCast 目标都在模块
  类表里，从不 `new` 的绑定类否则报 TD-I-101）；CheckCast 改带结果
  临时变量（旧形态原地改操作数临时变量的类型 → TD-I-103“临时变量
  类型不一致”，临时变量类型定义时固定）。
- `backend-aarch64/isel.cpp` `emit_check_cast`：先物化 CheckCast
  结果再检查（vtable 加载写 kScratchReg0，会毁掉已溢出的操作数；
  溢出的结果目的寄存器本身就是 kScratchReg0；trap 路径不返回）。
- `backend-dex/ir_to_dalvik.cpp` invoke 发射：`legalize4` 在目的
  寄存器 ≥ 16 时在 invoke 与 move-result 之间插了一个 move
  （move-result 操作数 4 位；`dex_verify` 自验项 62 要求 move-result
  紧跟 invoke-kind）。新 CheckCast 结果临时变量改变寄存器分配后
  暴露（TD-D-114“自验项 31”）。改为目的 < 16 直写、否则经
  kScratch0 中转（move-result 写 kScratch0，再 move 到目的）。
- 以上四项的单元测试归 W11（范围锁死）；端到端由 overlay-demo
  CLI 测试覆盖（ov1 形态修前失败、修后通过）。

### @code 限制清单（W10 不修，记入报告；W11/第 4 段再定）

- 静态字段访问不支持（`TextToSpeech.QUEUE_FLUSH`、`Context.WINDOW_SERVICE`
  → TD-F-301 未找到符号；用字面量）。
- `find_methods_by_name` 只查接收者本类方法（继承方法须强转接收者
  到声明类，如 `(android.view.View)tv`、`(android.view.ViewManager)wm`）。
- 无 Java 子类型隐式转换（`View v = tv` → TD-F-302；`String` →
  `CharSequence` 不认；`setText(CharSequence)` 双 1 元重载歧义，
  `append(CharSequence)` 唯一 1 元可解）。
- 内部类须 `$` 形（`WindowManager$LayoutParams`；点号形找不到）。
- `#this` 的 Java 调用只在生命周期覆写里决议；提取的 `$code` 里
  `#this` 调 Java 方法会 TD-N-201/槽位错。
- 链式调用中间返回值 sema 不回填（`tv.getContext().getSystemService(…)`
  不走，须拆成两句）。
- `null` 字面量：`Object o = null` → TD-F-302；null 作实参且接收者
  是 `#字段` 时被当作局部变量名（TD-I-102）。
- `@code` 字符串里不能用单引号（词法器当字符字面量，TD-F-201）
  与 `+` 串联（子集外，TD-I-102）；页内字符串一律用 `\"` 转义双引号。
- `#字段` 作 `addJavascriptInterface` 的接收者时 W6 拦截路径当局部
  变量查（TD-I-102）；绕法：先拷 Java 局部（与 W6 字段作实参绕法同款）。
- `diagnose --json` 无 `--android-jar` 时平台类型全缺（预期内）；
  `diagnose` 与 `build-apk` 对同一文件可能报不同首错/错数。

### CLI 收尾核实（W10 任务 3）

- `--multidex-keep`/`--no-multidex`：W7 已落地
  （`cmd_build.cpp:156-162,221-225`、`driver.cpp:505-517`；
  CLI-303/304 套件在）。✓
- `resource:` 行：W8 落地，`res-verbose-line` 套件在；webview-demo
  构建实测打出。✓
- `dex-cache:` 行：**W7 疏漏，本轮补齐**（见偏差 5）。
  `emit_dex_files` 只在分包循环里接缓存，单 dex 快捷路径直接返回，
  缓存从不落盘，行永远打不出。`dex_emit.cpp` 单 dex 分支加同款
  lookup/store（指纹取全表）；二次构建实测
  `dex-cache: hit=2/total=2`，APK SHA 与修复前逐字节一致
  （mydemo `b8555a0e…`）。✓
- `multidex:` 行：代码在（`driver.cpp:550-554`），只在 dex 数 > 1
  时打；CLI 层无 >64K 引用的可行触发，触发归 V12 构造工程
  （代码级核实，非 CLI 断言）。✓

### APK（`stage3/`，三重验证全过）

| 包 | 体积 | SHA-256 |
|---|---|---|
| `webview-demo.apk` | 90,729 | `c78b3385c628b07536af2b6c06faf7ac2ee722acfda340199e701fae6defcef8` |
| `tts-demo.apk` | 86,674 | `0438a345a473f363fbc82249cc28082a36c47f43eb32c9a9ce4cc66a4a4cef9c` |
| `overlay-demo.apk` | 84,386 | `b201e78be14886d947cec7081b2da2271a3bc05c042682129ac6dcafaaac268a` |
| `permission-demo.apk` | 83,946 | `6b971e429728760426400fe0255d35678355ceb9fa069ad9d179e59255c97d2f` |
| `code-a-demo.apk` | 84,665 | `68ce0831f32de02e9d2152994959c716693a68f58bccd72d49ef67bdd6106513` |
| `res-e2e.apk` | 82,268 | `17d81b924f3ac50835046b0976701402ccf138b180cea59d043084c62aee6c85` |
| `tampered-v2.apk`（V18 篡改包） | 90,729 | `f749342dd8c41e2b1a1cb96db3c07e0d7848c6f9fc43a07faaa4a17383358041` |

- 三重验证：每包 `tiecc verify-apk` PASS（11 行）、`apksigner verify`
  通过（v2/v3 `true`；v1 JAR 形式 `false`——签名器自第 2 段即此形态，
  tiecc V-S1 验 v1 通过，非 W10 回归）、`aapt2 dump xmltree` 正常
  （`LC_ALL=C.UTF-8`；中文 APK 文件名拷到 ASCII 路径再验 apksigner）。
  清单确认：webviewdemo 含 INTERNET、overlaydemo 含
  SYSTEM_ALERT_WINDOW、permissiondemo 含 CAMERA。
- DEX 抽查（`dexlist2.py`）：webview-demo 11 类（Activity + 双客户端
  + `桥接` 影子类 + R 类 + `$Code`；`问候` 有 `nativeJs_问候` 导出，
  `普通方法` 无导出）；tts-demo 4 类（Activity + 双 TTS 监听器 +
  `$Code`）；overlay-demo 3 类（Activity + OverlayListener + `$Code`）。
- code-a-demo 与 W4 的 57,545 字节 / `7945c3af…` **不一致**（预期内：
  W4 之后编译器/运行时/标准库均有改动；V17 锚点是 logcat“计数 11”，
  不是旧 SHA）。permission-demo 与第 2 段的 54,510 字节 /
  `53295861…` 亦不一致，同理（V19 锚点是行为）。
- res-e2e 与 W8 的 82,156 字节 / `8f1b1e2e…` 不一致，同理（按 W8
  报告步骤重建，`/tmp/res-e2e/resapp`）。

### 套件（分跑汇总，计数口径与基线一致）

- 基线 4135/4135（分跑汇总；`run_all.py` 的 600 秒单套件超时容不下
  dex，仿 W9）。W10 最终 **4197**（只涨不掉）：
  lexer 7、parser 9、sema 142、hir 33、ir 132、backend-aarch64 825、
  binding **164**（+17，载体类注入）、manifest 127、packaging **251**
  （+18，§24 v23）、dex **1587**（+8，载体 Alloc 触发）、cli **100**
  （+14，三模板 12 + 多模板冲突 1 + dex-cache 行 1）、permission 5、
  runtime **814**（+5，forwarder 回退）、e2e 1。
  日志：`~/workspace/runall-w10-{lexer,parser,sema,hir,ir,backend-aarch64,binding,manifest,packaging,dex,cli,permission,runtime,e2e}.log`
  （各套件分跑；dex 日志中途出现两轮运行并行写同一日志——上一轮残留
  进程未及时退出；最终以完成轮（EXIT=0）的 TOTAL 为准，文件内仅一条
  TOTAL 行、无空洞）。
- packaging v23（18 项）：好包 V-S2/V-S3 过；v2 签名篡改 → V-S2
  PKG-453 且 V-S3 仍过；v3 签名篡改 → V-S3 PKG-453 且 V-S2 仍过；
  内容篡改 → V-S2 PKG-442、V-S3 PKG-443 且无 PKG-453；`--no-sign`
  包 V-S1..V-S3 skip。
- CLI 新用例（14 项）：三模板各 `new-<x>-default/content/builds/verify-apk`
  （构建须 `--android-jar`，无 jar 时 skip——沿用既有 `real_jar` 守卫
  形态）；`new-two-demos-conflict`（多模板同用 → CLI-001）；
  `build-apk-dex-cache-line`（二次构建 `--verbose` 含 `dex-cache: hit=`）。

### 与设计有偏差的地方（逐条）

1. **PKG-447 → PKG-453**：见“PKG-453 定稿”一节。设计 §7.4/§10 V18/
   附录 A.5 须 W13 文档订正（PKG-447 → PKG-453）；W12 清单 V18 已按
   PKG-453 写。
2. **载体类构造是设计缺口**：设计 §4.2/§4.3 从未规定用户代码如何
   实例化载体类（试探 B 证实：`new …TieDirectWebViewClient()` 在注入
   前报 TD-F-301；即使构造出来，模板 `<init>` 也不设 `mNativeHandle`，
   forwarder 取句柄 0 即丢事件；运行时注释称“forwarder 回退到
   `g_td_activity_handle`”，实无此回退）。W10 补三件：绑定表注入
   生成载体类、`has_carrier_alloc` 扫描、forwarder 句柄回退。方向未
   变（仍是编译器生成载体类 + 模板 forwarder），只是补上了缺失的接线。
3. **V14 冷启动缺口原样保留**：W9 偏差 2，不改载体模板方向；
   W12 清单 V14 标红（进程内静态分发先验，冷启动单独立项、单独判）。
   可选路径（供用户定）：接收器侧加载库 + 运行时冷初始化 + 事件订阅重建。
4. **webview 演示页用 data URL，不用 `https://example.com`**：设计
   未规定 URL；example.com 从不调桥，V9 无从触发，data 页 onload 自
   触发是验收必需。INTERNET 权限保留（`@附加权限` 示例；data 页本身
   不走网络）。
5. **dex-cache 单 dex 补齐**：见“CLI 收尾核实”。W7 报告未记载单 dex
   例外，设计 §5.5 亦无此例外，属疏漏；本轮按“缺失则补”修。
   修复不改字节输出（lookup 内逐字节核对、不一致按 miss；二次构建
   SHA 与修复前一致已实测）。
6. **模板与示例的包名差**：模板按派生规则（`webview_demo` 等，CLI
   套件断言此形态）；提交版示例用中文结绳包名（`示例.网页演示` 等）
   与去下划线 Android 包名（`com.example.webviewdemo` 等）——与
   permission-demo 的先例一致（提交版 `com.example.permissiondemo`，
   模板 `com.example.permission_demo`），任务给定。

### 已知遗留（W11 接管 / 本轮发现的缺口，不修）

- `@code` 四项修（desugar 精确匹配、Cast stubs/CheckCast 结果临时
  变量、aarch64 `emit_check_cast` 物化顺序、dex move-result 中转）
  的单元测试归 W11；本轮只端到端覆盖（overlay-demo CLI 测试）。
- **V14 冷启动**：见偏差 3。
- **E-6 仍遗留**：恰 65,536 个引用的单 dex 成功发射仍不在套件内覆盖
  （`tests/dex/test_dex_emit.cpp:1285` 明文），W7、W8 均未补。
- **mipmap/raw/font 不进白名单**：见 W8 遗留。
- **`android_` 数组成员取 0**：见 W8 遗留。
- **BND-118 既有局限**：见 W8 偏差 9，属第 2 段遗留。
- **W6 遗留**：JS 桥字段作实参（绕法：先赋局部）、`addJavascriptInterface`
  调用嵌在 if/for/try 体内不拦截（只顶层 Java 表达式语句）。
- **W9 遗留**：重复组件声明只警告 MFT-394（双节点进清单）、
  `activity-alias` 未白名单、provider authorities 只查非空。
- **V12/V15/V16 无现成演示工程**：W12 清单给了构造形态（V12 引用数
  超限构造工程、V15 `启动活动并等待返回` 形态、V16 按键/触摸事件形态），
  现场构造；若构造本身有问题，先调构造，不记编译器失败。
- **apksigner 对自签包报 v1 JAR 形式 `false`**：签名器自第 2 段即此
  形态；tiecc V-S1 验 v1 通过；非 W10 回归。

## W11：套件补齐（新增 ≥120 例 + 全量复验 + 黄金测试与真机门禁归属复核）

### 交付

- **新增 120 个 CHECK**（4197 式计数单位；另有 parser 16 个断言不计入
  该总数，因 parser 在 `run_all.py` 里按金标数计）：sema +12
  （142→154）、hir +12（33→45）、ir +19（132→151）、
  backend-aarch64 +12（825→837：内部 782→794，外部 43 不变）、
  manifest +11（127→138）、dex +54（1587→1641：
  carrier_templates 344→362、dex_emit 758→766、dex_verify 135→138、
  ir_to_dalvik 35→44、multidex 291→307、resources-dex 24 不变）。
  其余套件未动：lexer 7、parser 金标 9、binding 164、packaging 251、
  cli 100、permission 5、runtime 814、e2e 1。**全量 4317/4317，
  0 失败**（计数方法见下）。
- **探针先行**：补测试前用 `tiecc build-apk` 在探针工程上把 W10
  报告的每条 @code 限制逐条复测一遍（探针 `/tmp/w11-probe/`，不入
  库），以实测诊断码为准写测试；三处与 W10 报告不符（见偏差 1–3）。
- **测试暴露的 4 个实现 bug 均已修**（只修测试暴露的 bug，不加新
  功能；详见偏差 4–7）：
  1. `build_carriers` 锚点缺口（JS-only / 纯 @code 程序的 DEX 缺
     `TieDirectActivity`，后者甚至无 DEX 且静默成功）。
  2. `emit_move` 宽寄存器截断（dest/src ≥ 16 的 move 全错编）。
  3. Belongs 目标未决议导致 IR 构建器段错（无空 guard）。
  4. 校验器 id 表 / class_data 上限比发射器小 1（65535 vs 65536）。
- **E-6 已覆盖**：恰 65,536 个方法引用与恰 65,536 个字段引用的单
  dex 成功发射各一例（方法侧 32,768 名 × 2 重载、字段侧 256 类 ×
  256 同名段；建表 ~620ms、发射 ~1.3s）；另补分包器边界对（方法与
  字段各一对：恰 65,535 → 单 dex、恰 65,536 → 分 2 dex，见偏差 8）。

### 全量复验（计数方法）

- 与 W9/W10 同法：`tests/run_all.py` 的 600 秒单套件超时容不下
  dex（单跑约 11 分钟），故各套件分跑汇总；日志
  `~/workspace/runall-w11-final-<suite>.log` + 汇总
  `~/workspace/runall-w11-final-summary.log`。基线复验日志另存
  `~/workspace/runall-w11-baseline-<suite>.log`（4197/4197 已核）。
- 分项：lexer 金标 7/7、parser 金标 9/9、sema 154/154、hir 45/45、
  ir 151/151、backend-aarch64 内部 794 + 外部 43、binding 164
  （105 + 17 + 42）、manifest 138/138、packaging 251/251、
  dex TOTAL 1587→1641（carrier 362 + emit 766 + verify 138 +
  ir_to_dalvik 44 + multidex 307 + resources-dex 24）、cli 100、
  permission 5、runtime 814、e2e 1。合计 **4317**。
- 构建目录 `/tmp/tiedirect-s2`（VM 替换后重建；工具链按
  `~/AGENTS.md` 重装后 `aster doctor` 13 ok / 0 warnings）。
  提交前恢复跑套件改动的已跟踪编译产物；构建产物与 APK 不入库。

### 新增测试一览（按套件）

- **sema（12）**：L4 子类型无隐式转换、L8 `Object o = null`、
  L12 裸 Java 静态调用、L10a 点式内部类、L10b `$` 式内部类、
  L3 sema 放行（HIR 层报错）、L2 `String + String` 正向、L6
  `char c = 'x'` 正向、P8 null 字面量、P12 `#问候框` 赋 TextView、
  P12b 指代类字段正向、P4 `#问候框` 赋父类 View。
- **hir（11）**：W10 修 1 两重载精确匹配（String / Class）、L3
  继承方法、L3b 强转后正向、setText 歧义、append 唯一重载正向、
  L7 链式调用错切位置、L11 `setText(null)`、setText(int) 正向、
  P2 串联正向、P6b 字符正向。
- **ir（18）**：W10 修 2 Cast/Belongs 目标进 stubs（各一）+
  CheckCast 结果临时变量各异、W10 修 1 String/Class 重载签名、
  P1 静态字段、P2c `String + int`、P10b `String + #引用`、P15
  裸字段、W6b 嵌套体内 `addJavascriptInterface`、W6 A 形态
  （创建完毕）字段桥、L7 链式调用 IR 落点、P3 `#引用` 作接收者、
  P11 生命周期覆写里 `#引用` 作接收者、P6 `String s = 'x'`、
  P2 `String + String` 正向、P6b `char` 正向、P2b `String +`
  变量正向。
- **dex（13）**：ir_to_dalvik move-result dest ≥ 16（W10 修 +
  emit_move 修）、carrier `$Code` 持有者-only 牵出 Activity、
  JS-only 牵出 Activity、JS + `$Code` 组合 3 类、Task 捕获
  TD-D-107、Ptr 捕获 TD-D-107、emit 方法/字段恰 65,536、
  verify move/from16 三形态往返、multidex 方法/字段边界各一对。
- **backend-aarch64（2）**：`emit_check_cast` 先物化结果再检查
  （mov → CBZ → vtable ldr 顺序 + `td_panic_cast` CALL26 重定位）、
  P5 `#this.setTitle` → TD-N-201。
- **manifest（9）**：MFT-346 子类钉死（绝对名 + 相对名）、重复
  activity 警告（2 节点 + 3 节点两例）、activity-alias → MFT-301、
  provider authorities 单段正向 / 空串 MFT-347 / 多段正向、
  重复 service 不报 MFT-394（只跟踪 activity）。
- **parser（7）**：多字符 `'ab'` → TD-F-201、空 `''` → TD-F-201、
  `'x'` 正向、`"it's"` 正向、链式 `#引用` 调用解析为单 B 形态、
  `String + String` 正向、`String +` 变量正向。

### 补齐清单逐项打勾（W1–W10 各节“已知遗留 / 未覆盖”核对）

| # | 来源 | 缺口 | 结果 |
|---|---|---|---|
| 1 | W10 遗留 | @code 四项修的单元测试 | ✅ 已补（见上；desugar 精确匹配、Cast/Belongs stubs + CheckCast 结果临时变量、dex move-result、aarch64 `emit_check_cast`） |
| 2 | W10 遗留 / W7 / W8 | E-6 恰 65,536 单 dex 成功发射 | ✅ 已补（方法 + 字段各一例；另补分包器边界对） |
| 3 | W10 报告 | @code 限制逐条用例（单引号 / `+` 子集 / 静态字段 / 只查本类方法 / 无子类型隐式转换 / `#this` 只在生命周期覆写里决议） | ✅ 已补（P1/P2/P2b/P2c/P3/P4/P5/P6/P6b/P6c/P7/P8/P9/P10b/P11/P12/P12b/L3/L3b/L10a/L10b/L11；三处与 W10 报告不符见偏差 1–3） |
| 4 | W4 遗留 | 裸 Java 静态调用 TD-F-301、方法体内裸字段名须写 `本对象.字段` | ✅ 已补（sema L12、ir P15；只钉口径，未改语义） |
| 5 | W6 遗留 | 字段桥对象与嵌套体内的 `addJavascriptInterface` 不包装、A 形态报 TD-I-102 | ✅ 已补（ir：W6b 嵌套、W6 A 形态创建完毕；W6a 字段桥在生命周期内已有 `test_js_wrap_dex_boundary`（W6），本轮补 A 形态对照） |
| 6 | W9 遗留 | MFT-346“或其子类”收紧口径 | ✅ 已补（绝对名 + 相对名子类均报 MFT-346，钉死精确名口径） |
| 7 | W9 遗留 | 重复组件声明、activity-alias、authorities | ✅ 已补（见 manifest 一览；重复 service 不报 MFT-394 亦钉死） |
| 8 | W8 遗留 | mipmap/raw/font 不进白名单 | ✅ 早已覆盖（`tests/binding/test_resources.cpp:119-122` 白名单拒绝 + 213-214 mipmap 行跳过；本轮核对打勾，不新增） |
| 9 | W8 遗留 | `android_` 数组成员取 0 | ✅ 早已覆盖（`tests/binding/test_resources.cpp:154`；本轮核对打勾） |
| 10 | W5 遗留 | 项 132 vs 114、项 134 比 ART 严 | ✅ 早已覆盖（项 132 属项 114 已覆盖，`test_annotations_directory_indices`；项 134 为已记录偏差；本轮核对打勾） |
| 11 | W2 遗留 | 校验器 handler-entries 近似 | ✅ 早已覆盖（`test_try_dex_passes` / `test_try_assertions`，`tests/dex/test_dex_verify.cpp:1021/1029`；本轮核对打勾） |
| 12 | W3 遗留 | Task/Ptr 捕获 → TD-D-107 | ✅ 已补（carrier：Task 与 Ptr 各一例） |
| 13 | W8 偏差 9 | BND-118（第 2 段遗留） | ❌ 未补——第 2 段既有局限，无新增口径可钉；记入已知遗留，不修 |
| 14 | W1 | `fragment_is_subset` 字符串字面量误判（B 形态预存） | ❌ 未补——有意不钉：钉死一个误判等于把错误行为锁进套件；记入已知遗留，不修 |
| 15 | W4 遗留 | 内联 finally 在 try 区内的局限、DEX 绑定调用重载决议近似、B 形态实参求值顺序 | ❌ 未补——设计已记录的近似，无可诊断的码；只记入已知遗留 |
| 16 | W7 | dex-cache 计时收益 | ❌ 未补——第 4 段事，不可主机测试；记入已知遗留 |
| 17 | W10 遗留 | V14 冷启动 | ❌ 未补——设计缺口，真机门禁（W12 V14）；主机不可验 |
| 18 | W10 遗留 | apksigner 对自签包报 v1 JAR 形式 `false` | ❌ 未补——签名器自第 2 段即此形态，非回归；只记录 |
| 19 | CLI | 无已记录的 CLI 缺口可补 | ❌ 未补——W10 的 diagnose/build-apk 首错差异是已知局限，钉死它等于锁死差异；见偏差 12 |

### 黄金测试与真机门禁归属表

- 黄金文件总数 **38**（另有 16 个输入文件）：backend-aarch64
  `expected/` 5（debugline、disasm、relocs、sections、symbols）、
  binding `expected/` 1（`annotation-1.3.0.jar.classes`）、hir
  `expected/` 8（含 5 个 Java 金标：java_anon_onclick、
  java_anon_runnable、java_lambda、java_lifecycle、java_try）、ir
  `expected/` 6（问候 + 同 5 个 Java `.tir`）、lexer `expected/` 7
  （+7 输入）、manifest `expected/` 1（manifest-basic.txt）、
  packaging `expected/` 1（apk-entries.txt）、parser `expected/` 9
  （+9 输入）。
- **主机覆盖 38 / 38**：全部 38 个金标比较的都是主机产出的编译器
  输出与期望文件，无需真机；本轮全量复验中 lexer 7/7、parser 9/9
  均过，其余金标由所属套件的 `run_tests.py` 覆盖（hir/ir 的金标
  比较在各自 runner 内；backend-aarch64 的 5 个外部金标由
  `run_tests.py` 的外部段覆盖，43 例全过；binding/manifest/
  packaging 的金标文件由各自套件的测试读取）。
- **真机门禁金标 0**：没有任何一个金标只能真机验。
- **V8–V19（12 项）无金标覆盖**：它们是 `stage3/W12-CHECKLIST.md`
  里的行为型真机门禁（V8–V12 DEX/权限/返回键、V13 资源、V14 冷
  启动、V15 启动活动并等待返回、V16 按键/触摸、V17 WebView/JS、
  V18 篡改包、V19 overlay），不在金标体系内，归 W12 由用户真机
  验收；其中 V18 的主机部分已有 packaging v23 测试覆盖，V13 的
  资源值部分已有 CLI res-verbose-line 等测试覆盖——其余部分仍是
  真机门禁，不得说成已验证。
- **缺口 0**：金标体系无未覆盖项；W11 未给任何金标新增文件（本轮
  新增的都是手写断言测试，金标文件数不变）。

### 偏差（实现与设计 / 与 W10 报告不符，逐条）

1. **W10 报告 P1 误记 TD-F-301**：静态字段作 Java 变量初值
   （`TextToSpeech.QUEUE_FLUSH`）实测报 **TD-I-102**“局部变量
   'TextToSpeech' 无槽位（HIR 不一致）”。机制：解析器产
   `FieldAccessExpr`（对象 = 标识 `TextToSpeech`）；sema 因
   `stdlib/TextToSpeech.t:24` 定义同名 Tie 类而放行（字段访问落
   到“未知 Java 字段：W4 决议；W2 不报错”，不报错）；HIR 把对象当
   局部读，IR 报无槽位。无同名 Tie 类时 sema 报 TD-F-301（另一
   路径）。测试按实测 TD-I-102 写（含本地空类夹具复现探针路径）。
2. **W10 报告 P2（“`+` 在子集外”）不准确**：`String + String`
   与 `String + String` 变量均构建通过（走 `td_string_concat`）；
   只有 `String + int`（P2c）与 `String + #引用`（P10b）报
   TD-I-103（IR 校验 `ir_verify.cpp:948` 实参类型不一致）。测试
   按实测写：P2/P2b 正向，P2c/P10b 负向。
3. **W10 报告 P6 误记 TD-F-201**：`String s = 'x'` 实测报
   **TD-I-103**“store_local 值类型与槽位类型不一致”；TD-F-201
   “字符字面量只能含一个字符”的真实触发是多字符 `'ab'` 与空
   `''`（webview 页 JS `'世界'` 是 2 字符，属此例）。测试按实测写。
4. **build_carriers 锚点缺口（W11 修，测试暴露）**：
   `src/backend-dex/carrier_templates.cpp` 的 `build_carriers` 里，
   早退 `if (!want_activity && !want_receiver && !want_templates
   && !want_js) return set;` 跑在 `attach_synthetic_classes`（加
   $Code 持有者）之前，且 `want_js` 算出后从未并入
   `want_activity`（`if (want_templates || want_receiver)
   want_activity = true;` 漏了 JS），与 W5 报告自述的规则“任一
   载体类都须 TieDirectActivity 作锚点”及 W8 的 R 类锚点推理
   相矛盾。后果（均探针证实）：(a) JS-only 程序 DEX 只有 2 类
   （JS 类 + $Code 持有者），无 TieDirectActivity，打包自验报
   MFT-341（fail-closed）；(b) 纯 @code 程序 `emit_dex()` 返空
   （`carriers.classes.empty()` → 无 DEX），APK 不含 classes.dex
   却**静默构建成功**——$code 方法不存在，原生 CallCode 运行时跳
   过（C-N40 哲学），与 W4 设计 §3.4（@code → `$code$<N>` DEX
   方法）相矛盾。修：加 `want_code = !ir.code_holders.empty()`，
   并入 OR（`want_templates || want_receiver || want_js ||
   want_code`），早退条件加 `!want_code`。另：`needs_activity`
   （:903）亦不覆盖 $code 持有者与 JS 接口（只覆盖事件/绑定引用/
   合成类/生命周期覆写）。测试更新：`test_js_interface_class_shape`
   1→2 类 + Activity 断言（旧注释把“JS 实例不需 Activity”与
   “DEX 不需 Activity 类”混为一谈，MFT-341 探针证伪后者）；
   `test_emit_annotation_round_trip` 同改。
5. **emit_move 宽寄存器截断（W11 修，测试暴露）**：
   `src/backend-dex/ir_to_dalvik.cpp` 的 `emit_move` 恒用 12x
   （4 位寄存器），dest/src ≥ 16 的 move 全错编（接收者合法化、
   返回 move、W10 的 move-result 中转 move 均受影响——W10 的修只
   覆盖了 move-result 本身）。探针：13 个哑 ConstInt 临时变量 +
   CallVirtual 结果 temp 13（→v16）时，接收者合法化编成
   move-object v0, v3（应为 v0, v19）、中转编成 v0, v1（应为
   v16, v0）、返回编成 v1, v1（应为 v17, v16）。修：两寄存器均
   < 16 走 12x；否则 dest < 256 走 from16（22x：0x02/0x05/0x08，
   两长度表 `dex_emit.cpp:26` 与 `dex_verify.cpp:23` 同补）；
   dest ≥ 256 报 TD-I-102（fail-closed，/16 的 32x 形态未从仓内
   资料核实，不猜，记入已知遗留）。校验器对 move 不做寄存器类型
   追踪（只查长度、move-result 紧邻、返回一致性、invoke 实参数/
   寄存器、引用界），故错编能通过自验——overlay-demo 在 W10
   通过即因此。
6. **Belongs 目标未决议崩溃（W11 修，测试暴露）**：HIR 的
   Belongs 分支（`src/hir/hir_builder.cpp:2254`）只用
   `checker_.resolve_type_ref`（不查 Java 绑定表），简单名
   `Context` 决议为 null；IR 构建器（`src/ir/ir_builder.cpp:1902`）
   解引用 `e.target_type->qualified_name` 无空 guard → 段错
   （rc=139）。Cast 分支无此问题（用 sema 算好的 `expr_type`，
   其 `check_java_expr` 的 Cast 分支先试绑定表感知的
   `java_type_from_ref`；且 `ir_type_from(nullptr)` 本身空安全）。
   修两处：(a) HIR Belongs 分支在 `resolve_type_ref` 为 null 时回
   退 `desugar_.java_type_from_ref`（该方法由 private 改 public，
   `src/hir/desugar.h`）；(b) IR Belongs 分支空 guard，null 时报
   TD-I-102“属于 目标类型未决议（HIR 不一致）”并返回（fail-closed）。
7. **校验器 id 表 / class_data 上限差一（W11 修，E-6 测试暴露）**：
   发射器允 65,536 引用（`kMaxRefCount = 65536`，
   `src/backend-dex/dex_emit.cpp:308`，超限报 TD-D-102），校验器
   项 17（`src/backend-dex/dex_verify.cpp:411-414`）却拒任何
   > 65,535 的 id 表，class_data 检查（~1538 行）亦拒单类
   > 65,535 字段/方法。修：两处 65535→65536（文案同步）；type_list
   上限（:498，`n > 65535`）有意未动（不在 E-6 路径上，65,536
   项 type_list 非现实情形）。另：恰 65,536 测试的构造约束——
   65,536 个不同方法名会使 STRING 表本身超限，故方法侧用
   32,768 名 × `()V`/`(I)V` 两重载、字段侧用 256 类 × 256 同名段；
   `make_many_methods_set` 不产隐式 `Object.<init>`（全静态
   native 方法），计数恰为 n。
8. **分包器与发射器的上限口径不同（设计内在，非 bug）**：分包器
   用 `kMultidexLimit - 1` = 65,535 作单 dex 保守上限
   （`src/backend-dex/multidex.cpp:190/304/371/394`，
   `kMultidexLimit = 65536`，`multidex.h:51`），发射器硬上限
   65,536。故恰 65,536 引用在分包器必分 2 dex（测试钉死），与
   E-6“恰 65,536 单 dex 成功发射”并存——E-6 测发射器单 dex
   能力，分包器另有保守上限。
9. **字段类型不认 Java 名（实现现状，测试钉死）**：Tie 字段声明
   里写简单名 `WebView` 或全限定名 `android.webkit.WebView` 均
   报 TD-F-301（字段类型走 Tie 解析，不查绑定表）；须用
   `@指代类` 使结绳限定名与 Java 限定名逐字一致（stdlib/WebView.t
   同款：包名 `android.webkit` + 类 `WebView` +
   `@指代类("android/webkit/WebView")`），字段写简单名即解析到
   该指代类。P12b 正向测试用此夹具；P12/P4 负向测试用本地
   `文本框` 类（无指代类，类型不一致 → TD-F-302）。
10. **链式调用错切在 B 形态分类，不在解析器**：`#标题.getContext().
    getSystemService("window")` 解析为正确的嵌套 CallExpr AST
    （`--dump-ast` 证实；`call_tail_ok` 允链式尾）；`try_b_shape`
    因接收者含 # 而接纳为 B，`parse_call_fragment` 把实参切成
    `). getSystemService ( "window"`，`desugar_code` 将其作
    `HirExpr::Kind::Local`，IR 报 TD-I-102。HIR 测试钉错切位置
    （dump 含该错切局部名），IR 测试钉落点。不修（W11 只钉测试）。
11. **`test_js_interface_class_shape` 与
    `test_emit_annotation_round_trip` 的断言更新**（见偏差 4）：
    均为 1→2 类 + Activity 断言；旧断言“仅 JS 类，不牵出
    Activity”与 MFT-341 探针证据相矛盾，已改。
12. **CLI 未新增**：见补齐清单第 19 项。另：`tiecc diagnose` 不接受
    `--android-jar`（CLI-001），探针期间确认，属已知 CLI 口径，
    未钉测试（diagnose 的首错语义与 build-apk 不同，见 W10 报告；
    钉死差异等于锁死差异）。

### 已知遗留（W12 接管 / 本轮发现的缺口，不修）

- **W1 `fragment_is_subset` 字符串字面量误判**：B 形态预存，钉死
  等于锁死错误行为；不修，留待 B 形态重整时处理。
- **W4 遗留未动**：内联 finally 在 try 区内的局限、DEX 绑定调用
  重载决议近似、B 形态实参求值顺序（设计已记录近似，无可诊断的码）。
- **W7 dex-cache 计时收益**：第 4 段事。
- **W10 V14 冷启动**：设计缺口，W12 V14 真机门禁。
- **apksigner 对自签包报 v1 JAR 形式 `false`**：签名器自第 2 段即
  此形态，非回归。
- **BND-118**：第 2 段既有局限。
- **emit_move dest ≥ 256**：报 TD-I-102（fail-closed）；/16 的 32x
  形态未从仓内资料核实，不猜；若将来需 256+ 寄存器，先核形态再做。
- **校验器 type_list 上限 65535 未动**：不在 E-6 路径上（见偏差 7）。
- **校验器对 move 不做寄存器类型追踪**：已知弱项（见偏差 5），不修。
- **V8–V19 真机验收仍在 W12**：本轮全部为住机套件/自验通过，
  未作真机验证；W4/W6 的 APK 只作主机端到端证据，未发用户上机。

### W11 收尾（总协调独立复验，HEAD `1eb3af2`）

- **独立复验**：总协调从 HEAD 重新 configure + 构建（`tiecc 0.0.1-dev (IR v1, 1eb3af2)`），逐套件分跑（`run_all.py` 的 600 秒单套件超时容不下 dex，沿用 W9–W11 的分跑做法；日志 `~/workspace/runall-coord-final-*.log`），**全量 4317/4317，0 失败**，14 套件全部 exit=0：lexer 7、parser 9、sema 154、hir 45、ir 151、backend-aarch64 794+43=837、binding 164（105 + carrier 17 + resources 42——carrier 二进制的汇总行是 `17 checks, 0 failures`，与另两行格式不同，核对时须数 `^PASS ` 行）、manifest 138、packaging 251、cli 100、permission 5、runtime 814、dex 1641、e2e 1。合计 4317，与 W11 的数一致。
- **W12 包重打**：W11 修了 4 处编译器 bug（`build_carriers` 锚点、`emit_move` 宽寄存器截断、Belongs 空 guard、校验器上限差一），W10 的包已过期。总协调从 HEAD 重打 7 个包进 `stage3/`（`tiecc build-apk --android-jar <真实 jar>`；res-e2e 按 W8/CLI 测试的配方重建，`tiecc new resapp --apk` + 合成 test.aar；tampered-v2 按 packaging 测试的方法翻转 v2 签名记录一字节），三重验证全过（6 个正常包 `tiecc verify-apk` PASS + apksigner `Verifies` + aapt2 包名正确；tampered-v2 的 V-S2 FAIL（PKG-453）、apksigner `DOES NOT VERIFY`（v2 RSA 签名失败），与 V18 负向预期一致）。新 SHA 见 `stage3/W12-CHECKLIST.md`（已同步刷新）：webview-demo 90,737 字节 `4db6d129…`、tts-demo 86,674 `0438a345…`（与 W10 一致）、overlay-demo 84,450 `cc1bbe9f…`、permission-demo 83,946 `6b971e42…`（与 W10 一致）、code-a-demo 84,793 `adfc6a8f…`、res-e2e 82,268 `82180eed…`（体积与 W10 相同，SHA 变只因重建脚手架生成了新调试密钥）、tampered-v2 90,737 `a7374560…`。W10 的旧 SHA（`c78b3385…` / `b201e78b…` / `68ce0831…` / `17d81b92…` / `f749342d…`）全部作废。
- **W12 状态**：W0–W11 全部完成；V8–V19 待用户真机执行（清单 `stage3/W12-CHECKLIST.md`）；V14 冷启动缺口仍为已知风险（标红）。

## P3-3 拓宽：匿名类/lambda 接受边界拓宽为“回调接口/回调抽象类的匿名实现”（用户 2026-12-03 定）

### 背景与定稿

W3 按设计 P3-3 (b) 字面定义“只接受监听器形态”实现：解析期与 sema
均以 `anon_methods.size() != 1` 为门禁，多方法匿名类一律报 TD-F-510。
W0 报告 §2.2 核实 90 处匿名类（20 个实例）中该字面定义只覆盖 71 处，
另 17 处多方法监听器接口被拒。用户 2026-12-03 点“拓宽 P3-3，再验 W12”，
定拓宽 (b)：接受边界拓宽为**“回调接口 / 回调抽象类的匿名实现”**，
判定以基类型为准；非回调的匿名类仍报 TD-F-510，边界仍在，只拓宽到
回调接口 / 抽象类为止，不再拓宽。

### 17 处清单与核对结果

17 处（W0 报告 §2.2(a)，20 个实例）：TextWatcher 2、X509TrustManager 2、
SensorEventListener、LocationListener、OnItemSelectedListener、
AnimatorListener、AnimationListener、SimpleOnGestureListener、
SimpleDrawerListener、PageView.OnPageChangeListener、
ScaleGestureDetector.OnScaleGestureListener、CountDownTimer、
ItemClickListener、GestureDetector.OnGestureListener、FPListener 2、
ActivityLifecycleCallbacks、SeekBar.OnSeekBarChangeListener。
另 3 处非监听器自定义子类（自定义 View 子类、自定义 LinearSmoothScroller
子类、自定义 ActionMode 实现）不在 17 处内，须继续拒。

核对时发现 W0 报告“以上全是框架回调接口 / 回调抽象类”的说法与实测不符，
逐处用真实 android.jar（API 35，javap）核实方法集后：

- **SimpleOnGestureListener 是具体类**（`public class ... implements
  OnGestureListener, OnDoubleTapListener, OnContextClickListener`），
  但其 4 个覆写方法全是回调接口声明的方法——按“接口闭包”规则接受。
- **ActionMode 是抽象类**，但其站点的 13 个方法里 `invalidateContentRect()`
  是具体方法——抽象类规则下仍应拒绝（与 17 处外的 ActionMode 站点同形）。
- **ItemClickListener 是 17 处中唯一例外**：它是具体自定义类
  （`public class ItemClickListener extends RecyclerView
  .SimpleOnItemTouchListener`，高级列表框.t:63），覆写的 onItemClick /
  onItemLongClick 是它自己定义的具体钩子方法，不属于任何回调接口；
  结构上与 View / LinearSmoothScroller 的自身方法覆写无法区分（都是
  具体类 + 自身具体方法覆写；方法可见性、构造参数均无区分度）。按
  “回调接口 / 回调抽象类”判定，它不合规，须继续报 TD-F-510——
  即结构规则下是 **16/17 接受**，不是 17/17。接受它须另加名字白名单
  或放宽到全部具体类多方法覆写（后者会同时放行 View /
  LinearSmoothScroller / ActionMode，任务明文禁止）。**须用户定。**

真实抽象方法集（javap 核实）：LocationListener 只有 1 个抽象方法
（onLocationChanged(Location)，其余 onStatusChanged / onProviderEnabled /
onProviderDisabled 均为 default），语料站点覆写了 1 抽象 + 3 默认方法——
接口规则必须允许覆写默认方法，同时要求覆盖全部抽象方法；
ActivityLifecycleCallbacks 7 个抽象 + 多个 default（Pre/Post 变体）；
AnimatorListener 4 个抽象 + 2 个 default（onAnimationStart/End 的
(Animator, boolean) 重载）；TextWatcher 3 个抽象；X509TrustManager 3 个
抽象；其余接口站点均实现全部抽象方法；CountDownTimer 抽象类 2 个抽象方法
（onTick/onFinish）全实现；SimpleDrawerListener 站点覆写 onDrawerOpened /
onDrawerClosed（均属 DrawerListener 接口）。

### 判定规则（定稿，结构规则）

- **接口基**：匿名方法与接口的抽象 / 默认方法一一对应，且覆盖全部抽象
  方法；否则 TD-F-510。
- **抽象类基**：匿名方法覆盖链上全部未实现抽象方法，且每个方法须是未实现
  抽象方法或基类所实现的回调接口方法；否则 TD-F-510。
- **具体类基**：单方法沿用旧规则（链上找同签名可覆写方法）；多方法时每个
  方法须是基类所实现的回调接口的方法（接口闭包），不要求覆盖全部接口方法
  （基类已实现，匿名类只覆写关心的部分）；否则 TD-F-510。
- **已知局限（未改）**：单方法类基对抽象类的部分实现仍按旧规则接受
  （既有行为；`new CountDownTimer(){ onTick(){...} }` 这类单方法部分实现
  不报错，须将来另立规则收紧）。

### 实现（解析期 → sema → HIR；IR 与 DEX 已循环处理多方法，无需改）

- `src/parser/code_a.cpp::parse_anon_body`：`methods.size() != 1` 改为仅
  空体报 TD-F-510（多方法边界移到 sema）。
- `src/parser/ast.h::JavaNewExpr`：新增 `anon_method_targets`（逐方法
  覆写目标，与 anon_methods 一一对应）；`anon_method_name` /
  `anon_method_descriptor` 保留首个方法供既有测试与单方法路径使用。
- `src/sema/sema.cpp`：新增 `collect_interface_methods`（接口全部可覆写
  方法：抽象 + 默认，不含静态，含继承接口）、`collect_interface_closure_methods`
  （某类含超类链的接口闭包方法）、`collect_required_abstract_methods`
  （抽象类链上尚未实现的抽象方法：子类具体实现遮蔽超类抽象声明，接口抽象
  方法未被链上具体实现时计入）；`check_java_anon` 按三类基分流判定，
  写回逐方法目标，体检查改为逐方法循环（每方法自建 body_scope、绑参数、
  更新捕获登记项的 body_scope；捕获跟踪器按匿名类登记一次，各方法体共享
  捕获字段；不可在体检查期间持有指向 `tr->anons` 元素的指针——嵌套匿名类
  push 会使 vector 重分配失效，须每次用 `find_capture_entry` 重找）。
- `src/hir/desugar.cpp::lower_java_anon`：门禁改为基类型空或
  `anon_method_targets` 空或其大小与 `anon_methods` 不等 → TD-I-102；
  循环逐方法建 HirFunction（用 targets[i] 的名与描述符），合成类含多方法。

### 测试（套件只涨不掉）

- parser：两方法匿名类解析期接受测试（`anon_methods.size() == 2`；
  OnClickListener 只有 1 个抽象方法，sema 仍报 TD-F-510）。
- sema：夹具在 `make_java_bindings()` 表尾追加 17 个类型（真实方法集）
  + 参数类型桩 + 拒收夹具（PlainBox、ActionModeLike）；17 处逐处接受测试
  （ItemClickListener 除外，写拒收测试并注释原因）+ 拒收覆盖
  （View 形多方法 PlainBox、ActionMode 形、部分实现 TwoMethod 仅 a、
  Runnable 两方法、SimpleOnGestureListener 覆写非接口方法 foo）；
  既有 `test_java_anon_multi_method_count`（TwoMethod a+b）改为接受。
- HIR / IR：新增 `java_anon_two_method` 黄金（TwoMethod a+b，合成类含
  2 个方法，HIR 与 IR 各一例）。
- 全量：基线 4317/4317 → **4360/4360**（+43：sema +38、hir +2、ir +3；
  均为 check() 调用数，parser 黄金数不变）。

### 与设计的偏差

- 设计 §3.6 的接受边界表与 DECISIONS.md 的 P3-3 条已同步改成拓宽后的
  定义，写明用户 2026-12-03 定；设计稿原写的 TD-F-507 是暂定码，
  实现码为 TD-F-510（见 W3 一节），以 TD-F-510 为准。
- ItemClickListener 例外：结构规则下 16/17 接受，须用户另行定是否按名
  放行；未擅自拓宽。
- 单方法类基对抽象类的部分实现仍按旧规则接受（已知局限，见上）。

## ItemClickListener 名字白名单（用户 2026-12-03 定）

### 背景与定稿

P3-3 拓宽后 17 处中 16 处被接受，唯一例外是 ItemClickListener：它是
具体自定义类（高级列表框.t:63，`public class ItemClickListener extends
RecyclerView.SimpleOnItemTouchListener`），onItemClick / onItemLongClick
是它自身的具体钩子方法，不在任何回调接口内；结构上与 View /
LinearSmoothScroller 的自身方法覆写无法区分，结构规则不能接受它。
用户 2026-12-03 点“ItemClickListener 也接受，加名字白名单”：按名放行，
结构规则不动。

### 机制（`src/sema/sema.cpp::is_anon_class_name_whitelisted`）

- 白名单是 `check_java_anon` 旁的静态表，仅含 `ItemClickListener`
  一个条目；新增条目须用户定。
- 按**简单名**匹配（binary_name 最后一个 '/' 后的段）：该类是结绳
  基本库自定义类，真实二进制名取决于 .t 包名、未在 TieDirect 记录中
  定稿，夹具用 `com/example/ItemClickListener` 作替身；按简单名匹配
  可覆盖真实名。代价：同名类在任意包下都会被放行——但白名单只取消
  “须属回调接口”这一条，方法仍须是链上真实可覆写方法（非静态、非
  final），不在链上的方法仍报 TD-F-510，故不会放行凭空捏造的方法。
- 接入点：仅具体类基多方法分支（`check_java_anon` 的 else 分支）。
  白名单命中时跳过接口闭包收集，逐方法在链上找同签名可覆写方法；
  未命中时原判定不变。单方法路径沿用旧规则（链上找方法），不受白名
  单影响；接口基与抽象类基分支也不受影响。

### 测试（套件只涨不掉）

- `test_java_anon_itemclicklistener_reject` 改为
  `test_java_anon_itemclicklistener_ok`（onItemClick + onItemLongClick
  接受，targets 写回 2 个）。
- 新增 `test_java_anon_itemclicklistener_non_chain_reject`
  （onItemClick + 不在链上的 foo → TD-F-510），覆盖白名单不放行
  凭空方法的边界。
- 拒收对照不变：PlainBox 多方法、ActionModeLike、SimpleOnGestureListener
  覆写非接口方法 foo 仍报 TD-F-510。
- 全量：基线 4393/4393 → 4395/4395（sema 192→194，+2；其余套件数不变，0 失败）。

### 与设计的偏差

- 设计 §3.6 与 DECISIONS.md 的 P3-3 条已同步写明白名单机制与条目，
  写明用户 2026-12-03 定。
- 17/17 全接受；白名单按简单名匹配是已知取舍（见上），真实二进制名
  待将来 .t 类绑定表定稿后可收紧为全名匹配。

## D-INT-48：DEX map 的 annotation_set 类型码 0x2007 写错（ART 拒载整个 dex，webview-demo 启动闪退）

### 真机证据

用户 2026-12-03 14:32 装 14:20 交付的 webview-demo 包（SHA `4db6d129…`）
后贴 logcat：启动即闪退，
`ClassNotFoundException: Didn't find class "com.example.webviewdemo.TieDirectActivity"`，
根本原因行 `Failure to verify dex file: Unknown map section type 2007`——
ART 校验 DEX 时发现 map 里有个类型码 0x2007 不认识，整个 dex 拒载，
所以类找不到。另两个包用户当时还没测。

### 诊断（先解析包内 DEX 再动手）

从 `stage3/webview-demo.apk` 取出 classes.dex（5,056 字节，dex 038），
按头字段解析 map（17 项）：`0x2007 size=1 offset=0x12b8` 确实存在；
注解目录（`0x2006`，偏移 0x12a0）的方法注解表指向该偏移，0x12b8 处
是 1 项的 annotation_set（其内 1 个 annotation_off 指向 0x12c0 的
annotation_item，可见性 0x01），即 0x2007 条目对应的正是
annotation_set 段。另：`0x2005 size=5 offset=0x12c4` 处是 5 个
encoded array（`01 64 …` 形态，static_values），与发射器 W8 的
`kMapEncodedArray = 0x2005` 一致。permission-demo / tts-demo 的 map
各只有 13 项、完全没有注解段——错常量从未被触发，这就是只在
webview-demo 爆的原因（WebView / JS 接口类带注解，annotation_set
只有类带注解时才出现）。

### 根因与订正：任务文本的 0x2005 也是错的，正确值是 0x1003

发射器 `src/backend-dex/dex_emit.cpp:331` 把 annotation_set 的 map
类型码写成 `kMapAnnotationSetItem = 0x2007`；校验器
`dex_verify.cpp:1116/1250/1392` 用同一张错表（其中 1116 的注释还
声称“0x2007 不存在是错的”——那是 W5 的一次错误“订正”，见 W5 一节
第 5 条的 D-INT-48 纠正），所以主机全绿、真机才爆。这是 D-INT-30
（opcode 表）、D-INT-36（debug_info 类型码）之后第三次“检查与发射器
共用同一张错表”。

**订正**：追加任务文本称“annotation_set_item 应为 0x2005”是错的，
核实后未照抄。独立证据——真实 d8 DEX
（`~/workspace/apk-analysis/work/dex/classes.dex`，9,223,648 字节，
D-INT-37 用过同一文件）的 map：`0x1003 ANNOTATION_SET_ITEM`
（12,253 项）、`0x1002 ANNOTATION_SET_REF_LIST`（391 项）、
`0x2005 ENCODED_ARRAY`（991 项）、`0x2006 ANNOTATIONS_DIRECTORY`
（6,073 项），无 0x2007。0x2005 是 encoded_array，已被本发射器的
static_values 占用（webview-demo 的 map 里 0x2005 条目就是它），
若把 annotation_set 也改成 0x2005，map 会出现两个 0x2005 条目
（校验器 fail 89“类型重复”），ART 照样拒载。正确值是 **0x1003**。

### 修复

- `dex_emit.cpp:331`：`kMapAnnotationSetItem` 0x2007 → **0x1003**，
  附 D-INT-48 注释（写明独立证据与 0x2005 不可用的原因）。
- `dex_verify.cpp`：1116 注释、1250 注释、1392 `find_map(0x2007)`
  全部改成 0x1003；1116 注释写明 W5“订正”是错的。
- `tests/dex/test_dex_emit.cpp`：E-1 往返测试的 0x2007 断言改成
  0x1003；新增 `test_emit_map_aosp_annotation_types`——测试内硬编码
  AOSP 常量表（不读发射器常量），断言注解 DEX 的 map 含 0x1003 /
  0x2004 / 0x2006、不含 0x2007、本 DEX 无 static_values 故不含
  0x2005，并结构核对 0x1003 条目指向的 annotation_set_item
  （size + 各 annotation_off 指向可见性 ∈ {0,1,2} 的 annotation_item）。
- 负向对照：把发射器常量临时改回 0x2007，单编 test_dex_emit 重跑，
  新测试 3 处变红（has_set、!has_nonexistent、set_size），连校验器
  也独立拦住（既有测试 1214 行“7 类 DEX 须通过独立校验”变红）；
  恢复 0x1003 后 780/780。

### 套件与重打

- dex 套件 1655/1655（基线 1641，+14，全是新测试的 CHECK）。
- 全量（D-INT-48 提交前）：**4374/4374**（P3-3 的 4360 + 14）。
- 六包 + 篡改包全部重打（`tiecc build-apk --android-jar <真实 jar>`；
  res-e2e 按 W8 配方重建；tampered-v2 按 packaging 测试方法在新
  webview-demo 包的 v2 签名记录里翻转一字节），三重验证全过：
  6 个正常包 `tiecc verify-apk` PASS + apksigner exit=0 + aapt2 包名
  正确；tampered-v2 的 V-S2 FAIL（PKG-453，`apk_verify.cpp:1004` 的
  content-digest 不一致分支）+ apksigner DOES NOT VERIFY（v2 RSA
  签名失败），与 V18 负向预期一致。
- 字节变化：**只有 webview-demo 变了**（90,737 字节，SHA
  `40671945…`；DEX 内除 0x2007→0x1003 一字节外其余偏移/大小全同）
  与由它派生的 tampered-v2（90,737 字节，SHA `d43691ec…`）；其余
  5 个包 SHA 与 W11 完全一致。清单 `stage3/W12-CHECKLIST.md` 已刷新。
- V14 冷启动已知风险未动。

## D-INT-49：$code 探查返回 NULL 后未检查就调用，ART 直接 abort（tts/overlay-demo 启动 1 秒闪退）

### 真机证据

用户 2026-12-03 14:47–14:48 贴两份 tombstone，同一故障模式：

- **tts-demo**（14:46:36，PID 24648，`com.example.ttsdemo`）与
  **overlay-demo**（14:47:34，PID 958，`com.example.overlaydemo`）——
  启动 1 秒即闪退：`signal 6 (SIGABRT), code -1 (SI_QUEUE)`；
  `Abort message: 'JNI DETECTED ERROR IN APPLICATION: mid == null in
  call to CallStaticVoidMethodA from long
  android.app.NativeActivity.loadNativeCode(...)'`。
- 崩点帧：tts 是 `libttsdemo.so` 内
  `td__真传__话需求真__话需求真__话需求真__分建实例+212`；overlay
  是 `liboverlaydemo.so` 内同款中文生成符号
  `td__真传__授测求真__授测求真__授测求真__分建实例+212`。
- 与 D-INT-48 的区别：这两份没有 dex 校验失败、没有
  ClassNotFoundException——DEX 已加载，.so 已跑起来，是原生侧在
  `loadNativeCode`（即 `ANativeActivity_onCreate` →
  `td_input_init` 链路）里用空方法 ID 调了静态方法，ART 直接 abort。

### 崩点定位（出包 .so 反汇编为准）

- 用 `tiecc build-apk --no-strip` 重建 tts-demo 得未 strip 的 .so
  （242 个符号；符号名是 hex 转义 UTF-8，如 `E7_A4_BA_E4_BE_8B` =
  真传）。崩点符号
  `td__真传__语音演示__语音演示__语音演示__分建实例` 在 0x8cf0；
  +212 = **0x8dc4**，正是 `ldr x17, [x16, #0x478]`
  （CallStaticVoidMethodA 槽位，1144）后的 `blr x17`，与 tombstone
  的 +212 完全吻合。该函数是 `创建完毕` 事件的原生实现，内含一次
  $code 合成方法调用（JNI 调用点 site 10000）。
- **出包 .so 与重建 .so 的 .text 逐指令相同**（8,859 条，0 差异；
  段布局也相同），所以 +212 的映射可直接沿用到出包 .so。
- 调用点数据（已从 `.rodata.str` 读出，出包与重建逐字节相同）：
  类名 `示例.语音演示.语音演示$Code`（点分形，`loadClass` 用）、
  方法名 `$code$0`、描述符 `(L示例/语音演示/语音演示;)V`。
- DEX 侧核实：tts-demo 的 classes.dex 含 `$code$0`（method_idx 24）
  与 `$code$1`（idx 25），均为 public|static（access 0x09），proto
  12 逐字节等于 `(L示例/语音演示/语音演示;)V`。overlay-demo 的
  `$code$0` 同形（`(L示例/悬浮演示/悬浮演示;)V`），code-a-demo 的
  `$code$0`/`$code$1` 同形。**permission-demo 的 DEX 里没有任何
  `$code` 方法**（其 `examples/permission-demo/src/main.t` 里没有
  `@code` 块）——这是它没爆的更深层原因，不只是“不走 TTS/悬浮窗
  载体路径”。

### 缺陷形态

`src/backend-aarch64/jni_calls.cpp::emit_jni_call` 的惰性初始化
序列（反汇编 0x8d30–0x8d98 与源码一致）：

- `td_jni_load_app_class` 返回 NULL 时有 `cbz → load_fail_label`
  保护（W4 已有）；
- 但 `NewGlobalRef` 的结果**不检查**就存进类槽位；
- `GetStaticMethodID`（表偏移 904，槽位 113）的结果**不检查**
  就存进方法槽位，随即落到调用路径调
  `CallStaticVoidMethodA`（表偏移 1144）。

即：类加载失败有失败路径，方法探查失败没有。这是与 D-INT-42
同类的“失败必须先处理再往下走”违规，只不过出在探查这一步。
运行时 `td_jni_load_app_class`（`src/runtime/td_runtime.c:2572`）
本身没问题：取 Activity 的 ClassLoader 调 `loadClass(点分名)`，
失败会描述 + 清异常并返回 NULL。

### 逐项核对：探查输入全部正确，NULL 不是名字/签名写错

- 类名 / 方法名 / 描述符：出包 .so 字符串逐字节核对无误
  （类名在 0x478a，`$code$0` 在 0x47b0，描述符在 0x47b8，与
  反汇编的 adrp 目标一致）。
- DEX 方法记录：`$code$0`/`$code$1` 存在，public|static，
  proto 12、shorty `VL` 全部正确。
- class_data 差量：直接方法与虚方法在**规范的延续读法**下
  （virtual 的 method_idx_diff 相对最后一个 direct 方法）全部
  解出正确的方法名（onActivityResult / onRequestPermissionsResult /
  onInit / onDone / onError / onStart / onTouch / run）。**纠正**：
  本轮诊断初期的“virtual diff 相对 0 起算”说法是误解码，现已
  证伪——发射器写的是规范延续差量，无须修。
- JNI 缓存槽位无共用：`$code` 槽是 `10000+N`，与 `bind<N>` 槽
  （`TD_JNI_CACHE_COUNT+N`）基址不同；`$code$0` 与 `$code$1`
  分属不同 site（10000 / 10001），不共用槽位。
- ART 侧：`FindMethodID`（AOSP `runtime/jni_internal.cc`）先调
  `EnsureInitialized` 再调 `FindDirectMethod`；签名比较是
  `Signature::operator==(std::string_view)`
  （`libdexfile/dex/signature.cc`），**纯字符串比对，不解析参数
  类型**——名字与签名都对得上时查找“应当”命中。
- W11 的 `emit_move` 宽寄存器截断已排除：崩点附近的 move
  （`mov x16, x0` 等）反汇编解码正确；出包 .so 与 W11 修复后
  重建的 .so 的 .text 零差异，若截断仍在必有差异。

### 为什么探查返回 NULL（未完全证实，记为假说）

以上核对排除了名字、签名、类加载器、槽位、DEX 记录、shorty、
class_data 全部静态输入。真机上 `GetStaticMethodID` 仍返回 NULL
（随后 ART 抛 NoSuchMethodError 待处理），其确切 ART 内部触发
点在主机侧无法复现。唯一的结构差异是：**$code 方法是全应用
唯一一组 JNI 探查目标，其签名与方法体引用了 DEX 里只有 type
记录、没有 class_def 的纯原生类**——参数类型
`L示例/语音演示/语音演示;`，且 `$code$0`/`$code$1` 方法体里有
`iget-object` 访问该类的字段 `语音`（`TextToSpeech` 类型）。
其余所有 JNI 探查（框架类方法、载体 native 方法）只用框架类型，
全部可解析；permission-demo 没有 $code 调用，从不触发；
webview-demo 死在更早的 D-INT-48，修完后也会走到同一点。
最可能的剩余解释是 `EnsureInitialized` 环节（类初始化/校验）
因该不可解析类型失败——主机上无法区分“查找 miss”与“初始化
失败”，须真机实验确认（例如把 $code 方法签名改成只用框架类型
或无参数，看 mid 是否还为 NULL）。

**更深的开放问题（本次不修，须另定设计）**：即使探查成功，
$code 方法体里的 `iget-object` 也无法在 ART 里执行——它访问的
是原生 Tiecode 对象的字段，而该类在 DEX 里没有 class_def，
运行时解析字段必报 NoClassDefFoundError。$code 方法以 DEX
字段访问形态触碰原生对象状态，在现有机制下原则上跑不通；
$code 如何向 DEX 侧交待状态（只传句柄/值、不传对象引用）须另
立设计决策。本次 D-INT-49 只修“NULL mid 不得调用 + 失败路径”，
不改 $code 机制。

### 修复

- `src/backend-aarch64/jni_calls.cpp::emit_jni_call`：
  - `NewGlobalRef` 返回后加 `cbz → mid_fail_label`（同时覆盖
    FindClass 分支返回 NULL 的情形——`NewGlobalRef(NULL)`
    返回 NULL）；
  - `GetStaticMethodID`/`GetMethodID` 返回并存槽后加
    `cbz → mid_fail_label`（槽位保持 0，下次调用重试探查）；
  - 新增 `mid_fail_label` 块：`ExceptionDescribe`（打异常原文，
    ART 的 NoSuchMethodError 含类名 + 方法名 + 签名）→
    `ExceptionClear` → `td_set_last_jni_error(1)` →
    跳到已有的 `load_fail_label`（结果置零、返回）。调用后异常
    检查路径末尾加一跳，跳过该块。
- `src/backend-aarch64/aarch64_backend.cpp` 与 `regalloc.cpp`
  的 `is_call_op`：补上 `CallCode`、`LoadClass`、`NewArray`、
  `Alloc`——这四者都降为可返回的 BL（`td_jni_env` /
  `td_jni_load_app_class` / `td_array_new` / `td_alloc`），此前
  未列入，**只含其中一种调用的函数会被当成叶子函数、不建帧、
  不存 x30，第一个 BL 覆盖返回地址后 `ret` 死循环**。这是回归
  测试执行时撞出的第二个同类缺陷（见下）。两处（帧布局与寄存器
  分配的 call 位置表）都补，否则只修一处仍会在另一处错。
- 黄金文件随之更新（`--update-goldens`）：`序号数组` 函数
  （调 `td_array_new`）以前是 60 字节无帧叶子函数，现在是
  76 字节带帧——旧 golden 编码的正是该 bug；其余变化只是该函数
  变大 16 字节带来的段偏移位移。

### 回归测试

- 静态（`tests/backend-aarch64/test_backend.cpp::test_jni`，
  沿用已有的编码扫描写法）：在 `emit_jni_call` 的输出字流里，
  断言 GetStaticMethodID 表加载（LDR imm12 113）与
  CallStaticVoidMethodA 表加载（imm12 143）之间有一个 CBZ x0，
  且其后有 ExceptionDescribe 表加载（imm12 16）。
- 执行（qemu，新增）：
  - `test_jni_null_mid`：手工建最小 IR 模块（含一个 CallCode
    site 0 的测试函数 `TestJniNullMid` + 空 `创建完毕` 处理函数，
    因 `emit_object` 要求入口），写出 `jni_null_mid.o`；另断言
    `.bss.__td_jni_class_10000` / `__td_jni_method_10000` 槽位
    与三处运行时符号引用存在。
  - `tests/backend-aarch64/fake_jni_null_mid.c`：fake JNI
    （JNIEnvExt 形态，D-INT-44；表按字节偏移 / 8 索引）——
    `GetStaticMethodID` 返回 NULL 并置“待处理异常”，
    `CallStaticVoidMethodA` 只计数（绝不该被调），
    `ExceptionDescribe`/`ExceptionClear` 计数，
    `td_jni_load_app_class` 返回 fake 非空类，
    `td_set_last_jni_error` 记录错误码；另 stub 入口包装器引用
    的其余运行时符号（harness 不调 `ANativeActivity_onCreate`）。
    main 调测试函数后断言：探查恰 1 次、静态调用 0 次、
    describe/clear 各 1 次、last error 为 1、无待处理异常，
    打印 `D-INT-49 PASS`，否则 exit 1。
  - `run_tests.py` 新增一节：静态链接 fake + `jni_null_mid.o`，
    qemu-aarch64 运行，断言 exit 0 与 `D-INT-49 PASS`。
- 负向对照（两层都红）：
  - 静态：把 `jni_calls.cpp` 的修复暂存还原，in-process 两处变红
    （`describe_at > call_at`、`saw_cbz_mid`）。
  - 执行：同上状态下手动链接运行，fake 的
    `CallStaticVoidMethodA` 被调 1 次（`FAKE CallStaticVoidMethodA
    CALLED`），`ExceptionDescribe` 0 次，exit 1。随后恢复修复。

### 套件与重打

- 后端套件 **47/47**（原 45 项 + 2 项新 qemu 检查；in-process
  计数随新 CHECK 上涨）。
- 全量（D-INT-49 提交前）：**4393/4393**（D-INT-48 的 4374 + 19：
  后端 in-process +15、external +4；其余套件数不变）。
- 六包 + 篡改包全部重打（`tiecc build-apk --android-jar <真实 jar>`；
  res-e2e 按 W8 配方重建；tampered-v2 按 packaging 测试方法在新
  webview-demo 包的 v2 签名记录里翻转一字节），三重验证重跑；
  清单 `stage3/W12-CHECKLIST.md` 已刷新。字节变化：**四个包变了**
  ——webview-demo 90,785 字节 SHA `5d19f09f…`、tts-demo 86,770
  字节 SHA `2f2d4648…`、overlay-demo 84,498 字节 SHA `650b8b63…`、
  code-a-demo 84,905 字节 SHA `fba12e02…`、tampered-v2 90,785
  字节 SHA `3a0c6294…`（由新 webview-demo 派生）；permission-demo
  83,946 字节 SHA `6b971e42…` **未变**（无 $code 调用）；res-e2e
  82,268 字节 SHA `03a05223…`（体积同前，SHA 变只因重建脚手架
  生成了新调试密钥）。D-INT-48 的 SHA（`40671945…` /
  `0438a345…` / `cc1bbe9f…` / `adfc6a8f…` / `82180eed…` /
  `d43691ec…`）全部作废。
- V14 冷启动已知风险未动。

## D-INT-50：R 类静态初值数组标签 0x1c 写错（ART 拒载整个 dex，webview-demo 启动闪退）

### 真机证据

用户 2026-12-03 16:27 贴 logcat（webview-demo，PID 9673，全新安装目录；
装的是 16:23 交付的新包 SHA `5d19f09f…`，90,785 字节）：

- D-INT-48 的 map 错误已消失，ART 走到下一步又拒了整个 dex：
  `Failure to verify dex file: unexpected static field initial value type: 1c`。
- 即某类的 `encoded_static_field_values` 里出现 encoded_value 类型码 0x1c，
  而按 AOSP 规范有效码只到 0x12（0x00 byte、0x02 short、0x03 char、0x04 int、
  0x05 long、0x06 float、0x07 double、0x08 method_type、0x09 method_handle、
  0x0a string、0x0b type、0x0c field、0x0d method、0x0e enum、0x0f array、
  0x10 annotation、0x11 null、0x12 boolean）。

### 诊断（以包内 DEX 字节为准）

- webview-demo 的 classes.dex（5,056 字节，11 个 class_def，map_off 0x12f0）：
  map 在 D-INT-48 后已正确（annotation_set 0x1003、annotation_item 0x2004、
  encoded_array 0x2005、annotations_directory 0x2006）。
- R$styleable 类（class_data @0xf96）有 3 个静态字段（field_idx 9/10/11，
  flags 0x19）：`MyView` 类型 `[I`、`MyView_android_layout_width` 类型 `I`、
  `MyView_title` 类型 `I`；其 static_values @0x12e1 为
  `03 1c 02 64 00 00 03 7f 04 00 04 01 04 00 00`（size=3，首元素标签 0x1c
  即 ART 报错的那个码；数组元素 2 个：int 0x7f030000 与 int 0；随后 int 1、
  int 0；末尾 1 个 0x00 字节为 map 4 字节对齐填充，0x12e1+15=0x12f0=map_off）。
  其余 R 类的静态初值全是普通 int（0x64 标签）且正确；5 个 encoded_array
  条目在 map（0x2005）里起于 0x12c4，与发射器给 5 个 R 类的
  static_values_off（0x12c4/0x12ca/0x12d0/0x12d6/0x12e1）一一对应。
  故三选一的答案是 (b)：发射器给数组常量写了错的 encoded_value 标签；
  不是 static_values_off 指错（a），也不是元素个数写错（c）。
- 诊断中的弯路（不要重复）：一度以为 class_def_item 是 28 字节而发射器
  写 32 字节步长是 bug——32 字节分段下 11 条 class_def 全对得上（flags=0x1、
  超类正确、class_data_off 落在 0xf00 区域、R 类 static_values_off 指向 5 个
  encoded_array），且 data_off 算术（0x570 + 11×32 = 0x6d0 = data_off）支持 32；
  W0 探针 `emit_min_dex_038.py:237/298` 明文写 class_def 32 字节，该 DEX 真机
  加载过。故 32 字节是对的（ART 的 ClassDef 结构含填充字段），28 字节之说
  已证伪。另：诊断脚本 `/tmp/dint50/parse_art_view.py` 的 encoded_value 步进
  写错了（每元素前进 `1+varg`，应为 `1+(varg+1)`），其元素遍历输出不可信，
  以原始字节 dump 为准。

### 根因

- `src/backend-dex/dex_emit.cpp:1236`，W8 的 static_values 编码里对 `[I`
  类型字段写 `sv.push_back(0x1c); // VALUE_ARRAY`——但 AOSP 的 encoded_value
  数组类型码是 **0x0f**，不是 0x1c。0x1c 是 const-class **指令操作码**（21c，
  `dex_emit.cpp:56` 与 `dex_verify.cpp:53` 的 opcode 表），W8 把两个命名空间
  的 0x1c 混淆了。
- 同一个错表共**四**处，D-INT-48 的翻版（检查与发射器共用同一张错表）：
  1. 发射器 `dex_emit.cpp:1236`（数组 0x1c）与 `:1232`（无常量初值的 static
     字段写 `0x1e` 当“VALUE_ZERO”；AOSP 没有 VALUE_ZERO，无初值应为
     VALUE_NULL 0x11——该分支当前无包触发，R 类字段全有常量、载体类无 static
     字段，但代码是活的，是颗地雷）。
  2. 校验器 `dex_verify.cpp` 的 `skip_encoded_value`（check 132，注解深层
     有效性）：引用型全体 +0x0d 错位（0x15 method_type、0x16 method_handle、
     0x17 string、0x18 type、0x19 field、0x1a method、0x1b enum、0x1c array、
     0x1d annotation、0x1e null、0x1f boolean）；定长组缺 long 0x05、double
     0x07，错把 0x10/0x11 当 4/8 字节定长型。此 DEX 的注解 0 元素故从未触发。
  3. 测试迷你解码器 `tests/dex/test_resources.cpp:read_encoded_value`：
     0x1c 当数组、0x1e 当 VALUE_ZERO——故主机套件全绿。
  4. 打包验签 `src/packaging/apk_verify.cpp` 的 `DexReadEncodedValue`
     （V-S9 资源校验读 static_values 用）：0x1c 当数组、0x1e 当“VALUE_ZERO”。
     发射器改 0x0f 后此处读不到数组初值，V-S9 全灭——全量首跑 6 处失败全是
     它（packaging 5 处 + cli 的 res-verify-apk 1 处）；改 0x0f/0x11 后
     packaging 251/251、cli 100/100。教训：同一张错表有四份拷贝，修发射器
     时必须全仓扫 `VALUE_ARRAY`/`VALUE_ZERO`/encoded_value，不能只修发现
     的三处。
- 更深一层：校验器根本没有任何校验项读 static_values_off——坏标签无从被抓。
  D-INT-48 的 map 类型码有校验项 114/132 兜底（只是表错了），static_values
  是连兜底都没有。
- 为什么只在 webview-demo 爆：六包逐个扫描——只有 webview-demo 与 res-e2e
  的 DEX 里有 `[I` 静态字段（同源 R$styleable，demo-res.aar）；tts/overlay/
  permission-demo/code-a-demo 的 DEX 里根本没有 static_values 段。
- 补丁验证（不依赖发射器）：把包内 DEX 0x12e2 处 0x1c→0x0f 后，
  R$styleable 解析为合法 array[2]=[0x7f030000, 0]，dexdump 不再报
  `EncodedArrayValueIterator::Next() unimplemented: type Array`（只剩补丁未
  重算的 checksum 不符，属预期）；d8 对照：android.jar 的 R$array/R$attr 经
  d8 编出的 DEX 里 int=0x04，与 AOSP 表一致。
- 另记观察（不修）：R.txt 原文 `int[] styleable MyView { 0x0, 0x0 }`，
  DEX 数组为 [0x7f030000, 0]——发射器按 attr 名解析（title→0x7f030000，
  框架 android:layout_width→0，因合成 R.txt 记 0x0），属 W8 解析行为，
  与本次 crash 无关。
- D-INT-48 的修法本身没有引入此问题（只改了 map 类型码值，未动偏移与
  static_values 内容）；0x1c 自 W8 起就在。

### 修复

- 发射器（`src/backend-dex/dex_emit.cpp`）：数组标签 0x1c→**0x0f**；
  无常量初值 0x1e→**0x11**（VALUE_NULL）；注释写明 0x1c 是 const-class
  指令操作码、0x1e 不存在。
- 注释订正（`src/backend-dex/carrier_templates.h:88-91`）：无常量初值的
  static 字段在 static_values 里取 VALUE_NULL（0x11），旧文案
  “static_values_off = 0”与发射器实际行为不符。
- 校验器（`src/backend-dex/dex_verify.cpp`）：
  1. `skip_encoded_value` 按 AOSP 表重写（定长 0x00/0x02/0x03/0x04/0x05/
     0x06/0x07；uleb 0x08/0x09/0x0a/0x0b/0x0c/0x0d；enum 0x0e 双 uleb；
     array 0x0f；annotation 0x10；null 0x11 无负载 arg 须为 0；boolean 0x12
     无负载 arg≤1；其余 false），并从 check 132 块内提升到函数作用域，
     供 132 与 136 共用（不复制第二份表）。
  2. 新增校验项 **136**（static_values 深层有效性）：逐 class_def 读
     static_values_off（+28）与 class_data 静态字段数；off 非 0 时解析为
     encoded_array，元素数须等于静态字段数，每个 encoded_value 须用共用
     skipper（AOSP 表）完整跳过；off==0 不拒（规范允许无初值，d8 在无常量
     时即置 0）。
- 测试（`tests/dex/test_resources.cpp`）：迷你解码器 0x1c→0x0f、0x1e→0x11
  （VALUE_ZERO→VALUE_NULL）；既有 MyView 断言即为数组回归；新增原始字节
  断言：R$styleable static_values 首值标签字节 == 0x0f（测试内硬编码 AOSP
  常量，不走解码器；为此给 DexRClasses 加了 static_values_off 记录）。
- 打包验签（`src/packaging/apk_verify.cpp`）：`DexReadEncodedValue`（V-S9
  读 static_values 用）数组 0x1c→**0x0f**、“VALUE_ZERO”0x1e→**0x11**
  （VALUE_NULL），注释同步；全仓扫 `VALUE_ARRAY`/`VALUE_ZERO`/
  encoded_value 确认再无第五份错表（其余 0x1c/0x1e 命中全是注释里的旧值
  记录与负向对照测试的有意写入）。
- 测试（`tests/dex/test_dex_verify.cpp`）：新增
  `test_static_values_assertions`——手工 CarrierSet（单类，static final
  int=7、static final [I]={0x7f030000,0}、static int 无常量），测试内用硬
  编码 AOSP 表的 walker 定位各值标签字节；好 DEX 通过；三个负向对照（数组
  标签→0x1c、null 标签→0x1e、int 标签→0x1c，各自重算 checksum/signature）
  须报校验项 136（`verify_fails_item(bad, 136)` 精确断言）。

### 回归

- dex 套件 1672/1672（基线 1655，+17：verify 新测试 ~15、resources 原始
  字节断言 +2）。
- 负向对照（发射器标签临时改回 0x1c，单编两测试重跑）：test_resources
  5/25、test_dex_verify 143/150，双双变红——其中 DexBackend 路径连发射都
  被自验拦住（自验跑独立校验，136 抓住 0x1c），直接发射路径则在
  “static_values: good dex passes”处被 136 抓住；恢复 0x0f 后双双全绿。
- 全量首跑 4406 通过、6 失败——全是第四份错表（apk_verify.cpp 的 V-S9
  读取器）未同步：packaging 5 处（V-S9 相关）+ cli 的 res-verify-apk 1 处；
  修后 packaging 251/251、cli 100/100。
- 全量（D-INT-50 提交前）：**4412/4412**（基线 4395，dex 1655→1672，+17；
  packaging 与 cli 数不变，0 失败）。

### 套件与重打

- 六包 + 篡改包全部重打（`tiecc build-apk --android-jar <真实 jar>`；
  res-e2e 按 W8 配方重建；tampered-v2 按 packaging 测试方法在新
  webview-demo 包的 v2 签名记录里翻转一字节），三重验证全过：
  6 个正常包 `tiecc verify-apk` PASS + apksigner `Verifies` + aapt2 包名
  正确；tampered-v2 的 v2 签名 FAIL（`tiecc verify-apk` FAIL、
  apksigner `DOES NOT VERIFY`，v2 RSA 签名失败），与 V18 负向预期一致。
  清单 `stage3/W12-CHECKLIST.md` 已刷新。字节变化：**只有 webview-demo
  与 res-e2e 变了**——两包 DEX 里的 R$styleable 数组标签 0x1c→0x0f
  （webview-demo 的 DEX 经逐字节比对：除该字节与随之重算的 checksum/
  signature 外其余字节全同）；其余 4 个包 SHA 与 D-INT-49 完全一致
  （它们的 DEX 里没有 static_values 段，错标签从未被触发）：
  webview-demo 90,785 字节 SHA `e89db5fe…`、res-e2e 82,268 字节 SHA
  `4430ae38…`（体积同前，SHA 变还有一部分原因是重建脚手架生成了新调试
  密钥）、tampered-v2 90,785 字节 SHA `f078c49f…`（由新 webview-demo
  派生）；tts-demo 86,770 字节 SHA `2f2d4648…` 未变、overlay-demo 84,498
  字节 SHA `650b8b63…` 未变、permission-demo 83,946 字节 SHA `6b971e42…`
  未变、code-a-demo 84,905 字节 SHA `fba12e02…` 未变。D-INT-49 的 SHA
  （`5d19f09f…` / `03a05223…` / `3a0c6294…`）全部作废。
- V14 冷启动已知风险未动；$code 的 `iget-object` 开放问题不动。

## D-INT-51：$code 合成方法寄存器类型错配（VerifyError，tts/overlay 功能断）

### 真机证据（两份）

**第一份——tts-demo**（用户 2026-12-03 16:30 传完整 log
`~/workspace/user/files/03_12-16-30-14_810_13_b2io.log`；装的是 16:23
交付的新包 SHA `2f2d4648…`，全新安装目录
`~~29JJcSvtZBMc_jxvXv6jQQ==`）：

- D-INT-49 已修好：这次没有 SIGABRT，.so 正常加载（`Load .../libttsdemo.so
  ...: ok`），`jni vm captured`，cache slot 0–9 全 ok，native 注册全成功
  （`nativeOnPermissionResult`、`nativeOnActivityResult`、
  `nativeOnTtsInit/Start/Done/Error` 四个 TTS 回调都注册了，
  receiver/WebView/Overlay 类按预期 skipped），Activity 正常 resume、
  前台约 5 秒后正常 pause/stop，全 log 无 FATAL。
- 但 TTS 核心功能是断的：启动时打了一条 `W System.err:
  java.lang.VerifyError: Verifier rejected class
  示例.语音演示.语音演示$Code: void 示例.语音演示.语音演示$Code.$code$1(
  示例.语音演示.语音演示) failed to verify: void
  示例.语音演示.语音演示$Code.$code$1(示例.语音演示.语音演示): [0xD]
  register v0 has type Reference: java.lang.String but expected
  Integer`，调用链 `NativeActivity.loadNativeCode` ←
  `NativeActivity.onCreate`。VerifyError 被打出来后应用继续跑（没闪退），
  但 `$code$1` 这个合成方法永远执行不了——原生侧一调它就会在调用时抛
  VerifyError。

**第二份——overlay-demo**（用户 2026-12-03 16:32 传完整 log
`~/workspace/user/files/03_12-16-31-58_588_14_2fcv.log`；装的是 16:23
交付的新包 SHA `650b8b63…`，全新安装目录
`~~FBTTx1hziPFrrodfjvhWKA==`）：

- 与 tts-demo 同款：.so 正常加载，cache slot 0–9 全 ok，
  `nativeOnOverlayTouch
  (JLandroid/view/View;Landroid/view/MotionEvent;)Z` 注册成功，其余载体类
  按预期 skipped，Activity 正常 resume，log 末尾仍在前台，全 log 无 FATAL。
- 同一条 VerifyError，换了类型对：`Verifier rejected class
  示例.悬浮演示.悬浮演示$Code: void
  示例.悬浮演示.悬浮演示$Code.$code$0(示例.悬浮演示.悬浮演示) failed to
  verify: void 示例.悬浮演示.悬浮演示$Code.$code$0(
  示例.悬浮演示.悬浮演示): [0x29] register v0 has type Reference:
  android.content.Context but expected Reference: java.lang.String`。
- 即：tts 是 `$code$1` 的 0xD 处 v0 String vs Integer；overlay 是
  `$code$0` 的 0x29 处 v0 Context vs String。两次都是 v0 的类型错配，
  都是合成 $code 方法的 lowering 问题——**这是系统性 bug，不是 tts 个例**。
  应用都能启动，但各自的 $code 方法都执行不了（悬浮窗功能断、TTS 功能断）。

### 诊断（以包内 DEX 字节与反汇编为准）

- tts `$code$1`（registers 13，ins 1）：`0008: const-string v0, "你好"`、
  `000a: const/4 v0, #int 0`、`000b: const-string v0, "u1"`、
  `000d: invoke-virtual {v5, v0, v0, v6, v0},
  TextToSpeech.speak:(CharSequence, int, Bundle, String)I`——speak 的三
  个常量实参全进了 v0，ART 在 0xD 处见 v0 最后是 String 而第二参须 Integer。
- overlay `$code$0`（registers 34）：`0023: move-object/from16 v17, v4`
  （Context）、`0025: const-string v0, "window"`、`0027:
  move-object/from16 v0, v17`（接收者合法化进 v0，覆写了 "window"）、
  `0029: invoke-virtual {v0, v0}, Context.getSystemService:(String)Object`
  ——ART 在 0x29 处见 v0 是 Context 而参数须 String。
- dexdump 交叉验证：发射器的 move 操作码表是对的（0x01 move、0x02
  move/from16、0x04 move-wide、0x05 move-wide/from16、0x07 move-object、
  0x08 move-object/from16、0x0a move-result、0x0b move-result-wide、0x0c
  move-result-object、0x0d move-exception；0x03/0x06/0x09 是未用操作码）。
  此前一度怀疑 move 表错位，dexdump 已证伪，勿再提。dexdump 在
  tts/overlay/permission 上另报 `invalid stream - reg >= reg size (14 >= 1)`
  与 `parameter iterator` 警告（debug_info 问题，非致命，待查或不修）。

### 根因

- `src/backend-dex/ir_to_dalvik.cpp` 的 `emit_invoke` 里每个实参都用
  scratch=kScratch0=v0 物化；Temp/Param/Slot 返回自有寄存器所以无事，
  但常量（ConstInt/ConstBool/ConstNull/ConstFloat/StringLit）在
  `reg_for_value` 里是 `emit_const(..., scratch)` 后返回 scratch，于是
  多个常量实参全进 v0、后写覆写先写；且 `emit_invoke_call` 的 35c 合法化
  （>=16 的寄存器移进 scratch v0–v2）也从 v0 起，会覆写已在 v0 的常量。
- 寄存器布局：v0–v2 是 scratch（`kScratch0/1/2 = 0/1/2`），v3+ 是值寄存器
  （`kValueBase = 3`，locals/temps/return 单调分配），其后是 invoke area，
  再上是 ins（参数在顶）。
- 二元/比较/数组运算都用了不同 scratch（lhs→v0、rhs→v1，arr→v0、idx→v1、
  val→v2），全仓扫 `reg_for_value` 调用点确认只有两处 invoke
  （`emit_invoke` 与 `emit_synth_new`）把 N 个实参 funnel 进同一个
  kScratch0。`emit_move` 会跳过自移动（`dest == src` 时 return），宽/引用
  移动用 move/from16（W11 修过）。

### 为什么主机没抓住

- 项目的 dex_verify 只查指令长度、move-result 紧跟 invoke、return 与 proto
  一致、try 范围——**没有任何寄存器类型追踪**（无逐寄存器类型状态，不按
  被调方法 proto 核对 invoke 实参类型）。发射器自验同样没有类型模型。
  一个 v0 类型冲突的 $code 方法能通过全部主机检查，只有做完整类型推断的
  ART verifier 才拒它——且拒的是单个类（VerifyError），不是整个 dex。
  与 D-INT-30/36/48/50 同族：主机检查与发射器共用盲区——这次盲区不是一
  张错表，而是根本没有类型模型。

### 为什么是功能断而非闪退

- VerifyError 在类加载校验时抛出（`NativeActivity.loadNativeCode` →
  `onCreate`），以 `W System.err` 打出后应用继续跑——但 `$Code` 类校验
  失败，之后任何一次对 `$code$1`/`$code$0` 的调用都会在调用点抛
  VerifyError。应用能启动（其余类正常），只有该 @code 功能是死的。
  对照 D-INT-48/50（整个 dex 被拒 → ClassNotFoundException → Activity
  实例化时闪退）与 D-INT-49（JNI abort）。

### 修复

- `emit_invoke_call` 改签为接受 `const std::vector<IrValue>& operands`，
  物化移进函数内、紧贴 invoke 分路径处理——35c 路径：宽值感知的 scratch
  分配模拟（按实参顺序，每常量一格、每需合法化（自有寄存器 >=16）一格；
  宽值占 2 格且须从偶数格起；3 格 scratch 放不下时走 /range；
  `scratch_for[i]` 记每实参的 scratch 号，-1 表示不用）；Temp/Param/Slot
  保自有寄存器，>=16 的合法化从常量占完之后的 scratch 起；需 scratch 数
  （常量数 + 需合法化数）>3 或实参 >5 时走 /range 路径：逐个实参物化即拷
  进 invoke area（只需一个 scratch v0）。`emit_invoke` 改为直接传
  `inst.operands`；`emit_synth_new` 改为 `init_operands = [inst.result] +
  inst.operands` 后传（接收者即 new-instance 的 dest，其 Temp 寄存器与
  `result_reg(inst)` 一致）。
- 已知限制（不修，只记）：/range 路径本身有既有限制未修（invoke area
  起始奇偶与宽实参对齐是旧代码同款问题，不属本次范围）。

### 回归

- 测试（`tests/dex/test_ir_to_dalvik.cpp`，三个新测试 + 辅助
  `string_lit`、`find_invoke_35c`）：
  1. `test_invoke_mixed_const_args`（tts 形：CallVirtual `speak`，实参
     [Temp TextToSpeech, StringLit "你好", ConstInt 0, Temp Bundle,
     StringLit "u1"]，断言 invoke-virtual 0x6e 的 5 个实参寄存器两两不同且
     为 [v3, v0, v1, v4, v2]，const-string 分别进 v0/v2、const/4 进 v1）；
  2. `test_invoke_wide_receiver_plus_const`（overlay 形：13 个哑 ConstInt
     临时变量把参数顶到 v19 左右，`getContext()` 得 Context temp（v16），
     再 `getSystemService("window")`，断言第二处 invoke 的两实参为 {v0,
     v1}（按操作数顺序分配：接收者先占 v0、常量后占 v1）、const-string 在
     v1、接收者合法化为 `move-object/from16 v0, v16`，第一处 invoke
     （getContext）接收者合法化进 v0）；
  3. `test_invoke_range_many_consts`（6 操作数、5 常量走 /range，断言出现
     invoke-virtual/range **0x74** 而非 0x6e，arg count==6、base==v4；
     注意 0x6f 是 invoke-super，不是 /range）。
  测试独立于发射器——断言指令序列/寄存器分配。
  `test_move_result_dest_wide` 的既有断言须保持通过（单实参调用时合法化
  进 v0 的行为不变）。
- `test_ir_to_dalvik` **67/67** 全过；负向对照（`git stash push
  src/backend-dex/ir_to_dalvik.cpp` 回旧写法）62 passed、5 failed（测试 1
  的 3 处 + 测试 2 的 2 处变红；测试 3 的 /range 在旧写法下也走 /range，
  故仍绿——它防的是未来回归，不是本次 bug 的检出器；对照后已 `git stash
  pop` 恢复修复）。
- dex 套件 **1695/1695** 全过（基线 1672；分项 carrier_templates 362、
  dex_emit 780、dex_verify 152、test_ir_to_dalvik 67、test_multidex 307、
  test_resources 27）。

### 六包 $code 全扫

- 工具：`/tmp/dint51/sweep_code.py`（提 DEX、列全部 $Code 类的 $code$N
  方法原始码元）与 `/tmp/dint51/verify_code.py`（迷你 ART 式寄存器类型
  检查器：跟踪每寄存器类型 int/long/float/double/ref 描述符/zero，逐
  invoke 核对实参寄存器与被调方法参数类型；类别错配为 ERROR，ref 描述符
  不同但同为引用为 SUSPECT）。
- 当前六包（D-INT-50 重打版）共有 **6 个 $code 方法**：webview-demo
  $code$0（54 码元）、tts-demo $code$0（29）、$code$1（20，已知坏）、
  overlay-demo $code$0（124，已知坏）、permission-demo 0 个、code-a-demo
  $code$0（56）、$code$1（16）、res-e2e 0 个。
- 扫查结果：tts $code$1@0xd 报 ERROR（v0 String vs int，与真机 log
  一字不差）；overlay $code$0@0x29 报 SUSPECT（v0 Context vs String，即
  已知 bug，判为 suspect 只因两者同为引用）；其余 SUSPECT 均为合法的子类/
  接口赋值（TieDirectWebViewClient→WebViewClient、
  TieDirectWebChromeClient→WebChromeClient、
  TieDirectTtsProgressListener→UtteranceProgressListener，超类链在 DEX
  内可证；TieDirectTtsInitListener→TextToSpeech$OnInitListener、
  TieDirectOverlayListener→View$OnTouchListener、代码演示$1→Runnable 是
  接口实现，超类链只到 Object，须按载体模板构造定性；TextView→View、
  WindowManager$LayoutParams→ViewGroup$LayoutParams 是框架超类关系）。
  webview $code$0 最初报的 6 个 ERROR 是扫查器自身解码错（move/from16
  的 FMT_LEN 写成 1 码元，应为 2 码元：0x02/0x05/0x08 均 2 码元；已改，
  重打后重扫确认）。

### 套件与重打

- 本修复改动 $code 发射，六个演示包 + 篡改包须全部重打；重打与
  D-INT-52（D-INT-50 订正）、D-INT-53（try_item）合并进行，新 SHA 见
  D-INT-53 节末的重打记录；重打后用 `/tmp/dint51/verify_code.py` 重扫六包
  $code 方法（预期 0 ERROR；overlay $code$0@0x29 的 SUSPECT 应消失）。
- V14 冷启动已知风险未动；本修复只消除 verifier 在 0xD/0x29 处的拒绝，
  D-INT-49 报告里的 `iget-object` 开放问题（$code 方法体访问无 class_def
  的 Tiecode 原生对象字段）未动——方法通过校验后能否在运行时执行，仍待
  W12 真机验证，另立设计。
- 另：dexdump 在 code-a-demo 上另报 `Invalid try_item start_addr: 80002`
  （try/catch 表问题，W2 范畴），另立 D-INT-53，见后节，不属本节。

## D-INT-52：D-INT-50 的 encoded_value 表是幻影表，须订正（数组静态初值应写 null）

### 订正声明

- D-INT-50（提交 `d3fb503`）的诊断与修复是**错的**：它所依据的
  encoded_value 表（0x05 long、0x06 float、0x07 double、0x08
  method_type、0x09 method_handle、0x0a string、0x0b type、0x0c field、
  0x0d method、0x0e enum、0x0f array、0x10 annotation、0x11 null、
  0x12 boolean）与 AOSP 规范、ART、d8 全不符。本节明确订正 `d3fb503`，
  D-INT-50 一节保留原样、不静默改写。
- D-INT-50 的补丁验证同样不可信：重打后的 D-INT-50 版包上 dexdump
  报 `Bad encoded_array value: Bogus encoded_value value_type f`——
  0x0f 在真实表里不存在。

### 真实表（AOSP dex-format，现场取回）

- byte 0x00、short 0x02、char 0x03、int 0x04、**long 0x06**、**float
  0x10**、**double 0x11**、**method_type 0x15**、**method_handle 0x16**、
  **string 0x17**、**type 0x18**、**field 0x19**、**method 0x1a**、
  **enum 0x1b**、**array 0x1c**、**annotation 0x1d**、**null 0x1e**、
  **boolean 0x1f**；value_arg = 字节数-1（规范原文 "size - 1"）。
- D-INT-50 错的第二处：索引型（0x15–0x1b）的索引是 (arg+1) 字节
  小端整数，**不是** uleb128；只有 array 的 size、annotation 的
  type_idx/size/name_idx 用 uleb128。D-INT-50 的跳过器把索引读成
  uleb128，是第二张错表。

### 三重独立证据

1. AOSP 规范页（source.android.com dex-format，encoded_value 表，
   2026-12-03 10:15 现场取回）。
2. 真实 d8 DEX 全扫（`~/workspace/apk-analysis/work/dex/classes.dex`，
   9,223,648 字节；修正后的 walker：1,614 个带 static_values 的类、
   37,258 个值、**0 解析失败**；类型直方图 int 32,923、null 1,295、
   string 1,977、bool 187、long 559、float 98、double 21、char 65、
   short 111、byte 22；**数组值 0 个**——d8 从不在 static_values 里
   写数组）。
3. dexdump 拒收 D-INT-50 版 webview/res-e2e（`Bogus encoded_value
   value_type f`，0x0f 在真实表里根本不存在）。
- 另：字段↔初值配对（26,738 个成功配对）：long 0x06、float 0x10、
  double 0x11、string 0x17、boolean 0x1f 均由字段类型反向证实；null
  从不与 primitive 字段配对（**0 例**），null 与数组字段配对 361 例；
  string 值的定长小端编码由 MediaBrowserCompat 的 7 个 String 常量
  逐字节证实（索引 34440 写成 `88 86` 两字节小端，head 0x37；
  uleb128 会读成 `88 86 37` 三字节错值）。

### 真机 0x1c 报错的真正原因

- ART 源码 `DexFileVerifier::CheckStaticFieldTypes`（os.unplugged.com
  镜像现场核对）：按字段类型逐个核对静态初值，switch 只含
  kBoolean/kByte/kShort/kChar/kInt/kLong/kFloat/kDouble 与
  kNull/kString/kType（须为引用型），**没有 kArray 分支**，数组值落进
  default 报 `unexpected static field initial value type: %x`——即
  0x1c 是合法的数组类型码，但 ART 根本不接受静态字段初值为数组
  （d8 对 [I 字段写 null，数组在 <clinit> 里构造）。D-INT-50 把“ART
  不接受数组初值”误诊为“0x1c 不是合法类型码”。
- 另：null 只许用于引用/数组型字段（kNull/kString/kType 分支要求
  field_type == kPrimNot）；null 用于 primitive 字段报 `'L' vs 'I'`——
  D-INT-50 的无常量分支（写 0x11 当 null）即使按它的表也是错的，
  0x11 是 double；且该分支在当时的包里无触发，是颗地雷。

### D-INT-50 改错的四处（均须纠回）

1. 发射器 `dex_emit.cpp`：无常量初值写 `0x11`（真实表里 0x11 是
   double，应为 null **0x1e**——且只许用于引用/数组型字段）；
   [I 数组写 `0x0f`（真实表里 0x0f 不存在，应为 null **0x1e**）。
2. 校验器 `dex_verify.cpp` 的 `skip_encoded_value`：按幻影表重写
   （类型码全错；索引读成 uleb128）。
3. 测试解码器 `tests/dex/test_resources.cpp:read_encoded_value` 与
   R$styleable 断言（数组标签字节 ==0x0f）。
4. 打包验签 `src/packaging/apk_verify.cpp` 的 `DexReadEncodedValue`
   （0x1c 当数组、0x1e 当 VALUE_ZERO）。四处共用同一张错表，是
   D-INT-30/36/48 之后第四次“检查与发射器共用同一张错表”。

### 修复

- 发射器（`src/backend-dex/dex_emit.cpp`）：数组型静态字段（类型首
  字符 `[`）写 VALUE_NULL **0x1e**，不写数组字面量；无常量初值的字
  段按类型写零值（primitive：Z→boolean false 0x1f、B→0x00、S→0x02、
  C→0x03、I→0x04、J→0x06、F→0x10、D→0x11，各 1 字节 0x00；
  引用/数组型→null 0x1e；primitive 写零值与 JVM 默认初值等价）。
  `carrier_templates.h` 的注释同步订正（旧文案称 VALUE_NULL 是 0x11、
  0x1e 不存在，全是幻影表之言）。
- 校验器（`src/backend-dex/dex_verify.cpp`）：`skip_encoded_value`
  按真实 AOSP 表重写（定长组按 arg+1 字节；索引型按 (arg+1) 字节
  小端读并核对所属表；array/annotation 用 uleb；null arg 须 0；
  boolean arg≤1；method_handle 不核对索引范围——method_handles 表
  无头计数）；校验项 **136** 增加 ART 字段类型核对（primitive 须
  完全匹配类型码；null/string/type 只许用于引用/数组型字段；
  array/annotation/field/method/enum/method_type/method_handle 作
  静态初值一律拒）。
- 测试（`tests/dex/test_resources.cpp`）：迷你解码器 array 0x1c、
  null 0x1e；StaticValue 加 `is_null`；MyView 断言改为 is_null；
  原始字节断言改为首值标签 ==0x1e。
- 打包验签（`src/packaging/apk_verify.cpp`）：`DexReadEncodedValue`
  的 null 0x1e、array 0x1c（int 0x04 不变；V-S9 的 styleable 分类
  用字段类型 `[I`、不用数组值，故不受影响）。
- 测试（`tests/dex/test_dex_verify.cpp`）：
  `test_static_values_assertions` 按真实表重写（好 DEX：int 7、
  [I→null、无常量 int→int 0）；四处负向对照：(a) 空数组编码
  （0x1c+size 0）→136（字段类型规则）；(b) 幻影标签 0x0f→136；
  (c) int 标签→0x11 double→136（字段类型规则）；(d) int 0 标签→
  null 0x1e→136（null 不许用于 primitive）；另加两处原始字节断言
  （null 标签 ==0x1e、int 0 标签 ==0x04）。
- 诊断脚本 `/tmp/dint51/walk_encoded.py`：类型码按真实表改（载荷
  规则本就是对的，保留）。

### 回归

- dex 套件 **1696/1696**（基线 1695；dex_verify 152→153：循环内
  的数组内容断言与 int==7 断言随改写为按内容分支而删（-2），新增
  一处负向对照与两处原始字节断言（+3），其余分项不变；0 失败）。
- 真实 d8 DEX 全扫（修正后的 walker）：1,614 类、37,258 值、0 解析
  失败（见上“三重独立证据”第 2 条）。
- dexdump 交叉：待重打后在新包上确认（预期 webview/res-e2e 不再报
  `Bogus encoded_value value_type f`）。

### 运行时后果

- R$styleable.MyView 数组值由 [0x7f030000, 0] 变为 null。六个演示
  均不读 R$styleable.MyView 数组本身（grep 确认：只在 demo-res.aar
  生成脚本里出现，无演示代码调 obtainStyledAttributes 传它）；此前
  DEX 根本加载不了，null 严格优于拒载。不擅自补 <clinit> 构造数组。
- APK 重打与 D-INT-51、D-INT-53 合并进行，新 SHA 见 D-INT-53 节末
  的重打记录。
- V14 冷启动已知风险未动；$code 的 `iget-object` 开放问题未动。

## D-INT-53：try_item 的 start_addr 写成 u16、handler_off 基准写错（dexdump 拒收 code-a-demo）

### 证据

- dexdump 在 code-a-demo 上报 `Failure to verify dex file: Invalid
  try_item start_addr: 80002`（其余五包只有 debug_info 警告）。
  code-a-demo 是唯一带 try/catch 的包（W2 的 $code$0 有 2 条 try），
  故只有它触发。
- 包内 DEX 实测（code-a-demo `$code$0`，code_off 0x6f8，56 码元，
  tries=2）：try[0] start=2 count=8 handler_off=0x91；try[1] start=13
  count=21 handler_off=0x95；handlers 列表在 0x788：`02 7f 08 0d 22
  00 22 00 0a 00 01 00 01 00 00 00`（2 项：handler[0] 为 1 个 typed
  catch + catch-all，handler[1] 为纯 catch-all）。

### 根因（两处，都在 `src/backend-dex/dex_emit.cpp`）

1. **start_addr 写成 u16**：规范里 try_item 是 {uint start_addr,
   ushort insn_count, ushort handler_off}（8 字节）。发射器用
   put_u16_at 写 start、put_u16_at 写 count、put_u16_at 写
   handler_off（6 字节占 8 字节槽），ART 按 u32 读 start：try[0]
   的字节 `02 00 08 00` 读成 start_addr 0x00080002（= start 2 |
   count 8<<16），与 dexdump 报错的 "80002" 一字不差，随即报
   `Invalid try_item start_addr`。
2. **handler_off 基准错**：发射器写成相对 code_item 首字节
   （`list_base - base + handler_offs[i]`，try[0]=0x91、
   try[1]=0x95）；规范是相对 encoded_catch_handler_list 首字节
   （应为 1 与 5）。ART 按列表内偏移核对
   （CheckAndGetHandlerOffsets），0x91/0x95 不在其中，修完 (a)
   后会报 `Bogus handler offset`。try[1] 的 0x95 与发射器公式
   (list_base-base)+handler_offs[1] = 0x90+5 一致，说明发射器算术
   没错，错的只是基准。
- 自家校验器与发射器共用同一套错布局（u16 读 start、code_item
  相对核对 handler_off），故主机全绿——D-INT-30/36/48/50 之后
  第五次“检查与发射器共用同一张错表/错布局”。

### 对照验证（真实 d8 DEX）

- 两个带 try 的方法（`Func0.callWithRuntimeException`、
  `a1/c.execute`）：try_item 按 `<IHH` 解析 start/count/
  handler_off 均合理；handler_off = 0x1 = 列表内偏移（相对
  code_item 应为 0x30/0xa8，文件里是 0x1）——基准确为列表首字节。

### 修复

- 发射器：start_addr 改 put_u32_at；insn_count 在 +4；handler_off
  在 +6，取 handler_offs[i]（列表内偏移，不加 list_base - base）；
  两处注释订正。
- 校验器：TryRange.start 改 uint32_t；try_item 按 rd32/+4/+6 读；
  先走一遍 handler 列表算出各处理项的列表内偏移（ART
  CheckAndGetHandlerOffsets 的做法），try 的 handler_off 须等于
  其中一项（否则 125）；hpos = base + list_base + hoff。
- 测试：test_dex_emit 的 try 四组断言与 try+debug 断言按真实布局
  重写（start rd32、count +4、hoff +6、hoff 列表相对：demoTyped/
  demoCatchAll/demoOdd 为 1，demoTwo 为 1 与 4）；test_dex_verify
  的 try 断言偏移同步（put32 写 start、count 在 +4、hoff 在 +6、
  126 控制按列表基址定位），新增两处 D-INT-53 负向对照：(a) 旧布局
  try_item（start u16、count u16、hoff u16）→123；(b) 旧
  code_item 相对 handler_off（33）→125。

### 回归

- test_dex_emit **784/784**（基线 780，+4：三处 hoff==1 与 demoTwo
  hoff1==4）；test_dex_verify **155/155**（基线 153，+2 新对照）。
- dex 套件 **1702/1702**（基线 1696；分项 carrier_templates 362、
  dex_emit 784、dex_verify 155、test_ir_to_dalvik 67、test_multidex
  307、test_resources 27）。
- dexdump 交叉：见下“套件与重打”（重打后的 code-a-demo 包）。

### 套件与重打

- 六包 + 篡改包用含 D-INT-51/52/53 的 tiecc 重打（`stage3/` 当前
  文件；D-INT-50 的 SHA 全部作废）：
  - webview-demo 90,777 字节 SHA-256
    `025bccb1a68ba4276b8cf21607dee8ea4e836b73cbb0becb6d502d0d3522a65c`
    （体积比 D-INT-50 版少 8 字节）
  - tts-demo 86,770 字节 SHA-256
    `98798ecf588a7a28bea25cc303d99e5fe1a87e920628d5bd1e90582d9650ef88`
  - overlay-demo 84,498 字节 SHA-256
    `95c1d91fef3dad1e07eecfcaef03e7d406b076e563d5f8ab251b35be36c5db49`
  - permission-demo 83,946 字节 SHA-256
    `6b971e429728760426400fe0255d35678355ceb9fa069ad9d179e59255c97d2f`
    （与 D-INT-50 完全一致，未变）
  - code-a-demo 84,905 字节 SHA-256
    `92b029800b71772653c17d1fa0e36c4ae453ac3b477871015929b897e6fc6b79`
  - res-e2e 82,260 字节 SHA-256
    `7087155e370678f001aea2527ca50882054891a9d15a1e8783262f5413cc7584`
    （体积比 D-INT-50 版少 8 字节，SHA 变另有一部分原因是重建脚
    手架生成了新调试密钥）
  - tampered-v2 90,777 字节 SHA-256
    `e4df7777536324bde4a2370dda5850f08a9c7e757465aee36a3abbdf0e030194`
    （由新 webview-demo 派生）
- 三重验证（LC_ALL=C.UTF-8）全过：6 个正常包 `tiecc verify-apk`
  PASS（webview/res-e2e 资源 ok，其余 skip）+ apksigner `Verifies`
  + aapt2 包名正确（com.example.webviewdemo / ttsdemo / overlaydemo /
  permissiondemo / codeademo / resapp，versionCode 1、versionName
  1.0）；tampered-v2 的 `tiecc verify-apk` FAIL（预期）+
  apksigner `DOES NOT VERIFY`，与 V18 负向预期一致。
- dexdump 独立交叉（六包提出的 classes.dex）：六包均无
  `Failure`/`Bogus`/`Invalid try_item` 报错——code-a-demo 的
  `Invalid try_item start_addr: 80002` 已消失，webview/res-e2e 的
  `Bogus encoded_value value_type f` 已消失。仅剩既有的 debug_info
  警告（`invalid stream - reg >= reg size (14 >= 1)`、
  `parameter iterator`，非致命，待查或不修）。
- $code 重扫（`/tmp/dint51/verify_code.py`，六包共 6 个 $code 方法）：
  tts `$code$1@0xd` 的 ERROR 已消失，overlay `$code$0@0x29` 的
  SUSPECT 已消失——D-INT-51 的两处错配已修好；其余包 0 errors。
  唯 webview-demo `$code$0` 仍有 5 个 ERROR（接收者寄存器被判为
  int 而非 WebView），是 D-INT-51 之前就存在的独立问题，另立
  D-INT-54（见下节），不属 D-INT-53。
- W12 清单 SHA 本次未刷新：D-INT-54 修完后六包将再次重打、SHA 再
  变，清单随 D-INT-54 一并刷新（见 D-INT-54 节）。
- V14 冷启动已知风险未动；$code 的 `iget-object` 开放问题未动。

## D-INT-54：R 类晚追加使已回填的引用索引错位（webview $code$0 读错字段与字符串）

### 证据

- D-INT-53 重打后用 `$code` 扫查器（`/tmp/dint51/verify_code.py`，后
  因 VM 重启丢失，重写于 `~/workspace/dint54/verify_code.py`）重扫
  六包：tts/overlay/permission/code-a/res-e2e 干净，唯 webview-demo
  `$code$0` 有 5 个 ERROR（接收者寄存器被判为 int 而非 WebView）。
  旧包（D-INT-50 版）对照同样 5 个 ERROR——是 D-INT-51 之前就存在
  的独立问题，不是 D-INT-51/52/53 的回归。
- dexdump 反汇编（新包重打前，D-INT-53 版 webview DEX）：
  `iget-object v6, v5, Ltiedirect/res/lib0/R$attr;.title:I //
  field@0004`，随后 `move-object v3, v6` 再分发给各 WebView 调用；
  另两处 `const-string v0, "VZ"` 与 `const-string v1, "Z"`。而源码
  （`examples/webview-demo/src/main.t:69-76` 的 @code）是
  `android.webkit.WebView wv = #网页;`、
  `wv.addJavascriptInterface(#this, "bridge");`、
  `wv.loadUrl("data:text/html,<h1>你好TieDirect</h1>...")`。字段索
  引与字符串取值双双错位。

### 根因：排表与回填之间载体集又变了

- 顺序（修前）：`DexBackend::emit_dex()` 先调 `build_carriers()`——
  其中 `build_ref_tables(skeleton)` 建表、`patch_carrier_refs` 把
  `$code` 方法等编译产物的引用 fixup 回填为表索引；回 `emit_dex`
  后才调 `append_resource_carriers()` 追加 R 类；再进
  `emit_dex_bytes()`，它对含 R 类的载体集**重建**引用表并按新表发
  id 表。R 类的加入改了字段/字符串/类型表的排序，已回填的索引随
  之失效——代码里的旧索引指向新表里另一条目。
- 探针实证（临时加在 `patch_compiled_refs` 的 stderr 打印，
  用后已删）：`#网页` 的 fixup（`L示例/网页演示/网页演示;`、`网页`、
  `Landroid/webkit/WebView;`）在无 R 表里解得 idx=4；最终表里 4
  号是 `R$attr.title:I`，正确字段在 12 号。字符串同理：
  `"bridge"` 无 R 表 50 号、最终表 60 号；data: URL 无 R 表 51
  号、最终表 61 号。方法引用不受影响（R 类无方法），类型引用在
  本包里未移位（`Lcom/example/...`、`Landroid/...` 都排在 R 类
  型之前）。
- 为什么只在 webview-demo 爆：六包里只有它同时满足两条——(a) 有
  已打包 AAR 依赖、会追加 R 类；(b) `$code` 方法读活动字段并取字
  符串常量，且活动类类型（`L示例/...;`，非 ASCII 排在拉丁字母之
  后）与字符串都排在 R 条目之后。tts/overlay/permission/code-a
  无 R 类，追加是空操作，DEX 与 D-INT-53 版逐字节一致；res-e2e
  有 R 类但无 `$code` 方法、其余引用都排在 R 条目之前，DEX 也逐
  字节一致。
- 为什么主机没抓住：三层缺口叠加。(a) 发射器自验与独立校验只查引
  用越界，不查字段访问 opcode 与字段类型的匹配——`iget-object`
  读 int 字段在主机眼里合法。(b) 字符串错位根本无法由 DEX 校验发
  现：任意字符串都是合法的 const-string 操作数，错串只能靠定序
  修复预防。(c) 扫查器只在 D-INT-53 重打后才第一次对六包全扫；
  此前各包只在各自的 D-INT 里单点验证，webview 的字段错位从 W8
  引进 R 类那天起就一直潜伏（D-INT-48/50 的两次 webview 重打都
  只修了报错点，没扫过 `$code` 体）。

### 修复（两处）

1. **定序**：`append_resource_carriers` 移进 `build_carriers`、
   `build_ref_tables` 之前（声明进 `carrier_templates.h`；
   `dex_backend.cpp` 里 `emit_dex`/`emit_dexes` 的两次外层调用删
   除——`has_class` 去重使重复调用本就是空操作，而排表后的追加正
   是根因，只留一次调用）。载体集在排表前最终确定；无资源池/无已
   打包库时调用是空操作，问候程序与无资源包行为不变。
2. **校验器加固**（`dex_verify.cpp`，校验项 137/138，ART 语义的
   独立拼写，不共用发射器表）：字段访问全家（iget/iput/sget/
   sput，0x52–0x6d）的 opcode 家族须与字段类型一致——窄访问限
   I/F、宽限 J/D、object 限引用、boolean/byte/char/short 各限
   Z/B/C/S。越界码沿用既有约定（iget-wide 68、iput 全家 131），
   其余家族越界用 137；类型不符用 138。修后旧形态在构建期即报
   TD-D-115，不再静默产出坏 DEX。

### 回归

- 新测试：`tests/dex/test_resources.cpp` 增 D-INT-54 回归测试
  （手造含 R 池的 IrModule：`$code$0` 读活动字段 `#网页` 并取
  字符串 `"bridge"`，断言最终 DEX 里字段引用解得
  `L示例/主窗口;.网页:Landroid/webkit/WebView;`、
  const-string 解得 `"bridge"`，12 个断言）；
  `tests/dex/test_dex_verify.cpp` 增 137/138 测试（iput-object
  指 int 字段、iput 指 text 字段、iget-object 读 int 字段各
  →138；sget-object 引用越界 →137；iget 指 int 字段、sget-object
  指 text 字段两处正向对照须通过，11 个断言）。
- 负向对照（只 stash 源码修复、留测试）：dex_verify 162/166
  （4 处变红：3 处 138、1 处 137）、test_resources 35/39（4
  处变红：字段类/名/类型与 const-string 取值）；对照后恢复修复，
  dex 套件 **1725/1725**（基线 1702，+23：dex_verify 155→166、
  test_resources 27→39；其余分项不变）。
- 探针复核（修复后、提交前）：`#网页` fixup 解得 idx=12、
  `"bridge"` 解得 60、data: URL 解得 61，与最终表一致；方法/
  类型 fixup 未变。
- 全量套件 **4465/4465**（基线 4442，+23：dex_verify +11、
  test_resources +12；0 失败）。
- dexdump 交叉（新包）：六包均无 `Failure`/`Bogus`/`Invalid`；
  webview `$code$0` 现为 `iget-object v6, v5,
  L示例/网页演示/网页演示;.网页:Landroid/webkit/WebView; //
  field@000c`，`const-string v0, "bridge" // string@003c`，
  `const-string v1, "data:text/html,..." // string@003d`——与源码
  一致。
- `$code` 重扫（重写的扫查器，`~/workspace/dint54/verify_code.py`；
  旧脚本随 VM 重启丢失，重写版在 ERROR 检出上与原版逐项一致：
  在 D-INT-53 版旧包上同样报 webview 5 ERROR、其余 0 ERROR；
  SUSPECT 数略少——tts 2（原 3）、code-a 0（原 1），因接口实
  现改走 DEX 内接口表判定，属误报减少非漏报）：六包共 6 个
  `$code` 方法，**0 errors**——webview 从 5 ERROR 清零；剩余
  SUSPECT 均为校验器在 DEX 内证不出的合法赋值（活动类→Context、
  String→CharSequence 等框架超类/接口关系）。

### 套件与重打

- 六包 + 篡改包用含 D-INT-54 的 tiecc 重打（`stage3/` 当前文件；
  D-INT-53 的 SHA 除 permission 外全部作废）：
  - webview-demo 90,777 字节 SHA-256
    `e32087c212baaddde86c78fb5279276c3c19eb37c4702f90166da6f68422ecb0`
    （唯一 DEX 变了的包：classes.dex 5,048 字节 SHA
    `3abc958116848154…`，旧 `fc8ef99a858c96e3…`）
  - tts-demo 86,770 字节 SHA-256
    `98798ecf588a7a28bea25cc303d99e5fe1a87e920628d5bd1e90582d9650ef88`
    （与 D-INT-53 完全一致，DEX 逐字节同）
  - overlay-demo 84,498 字节 SHA-256
    `95c1d91fef3dad1e07eecfcaef03e7d406b076e563d5f8ab251b35be36c5db49`
    （与 D-INT-53 完全一致，DEX 逐字节同）
  - permission-demo 83,946 字节 SHA-256
    `6b971e429728760426400fe0255d35678355ceb9fa069ad9d179e59255c97d2f`
    （与 D-INT-50 起完全一致，未变）
  - code-a-demo 84,905 字节 SHA-256
    `92b029800b71772653c17d1fa0e36c4ae453ac3b477871015929b897e6fc6b79`
    （与 D-INT-53 完全一致，DEX 逐字节同）
  - res-e2e 82,260 字节 SHA-256
    `1a7512165495cd6cd5249eed29524e492df4a9daca1f71ee436d787755e95613`
    （APK SHA 变只因重建脚手架生成了新调试密钥；包内 classes.dex
    1,760 字节与 D-INT-53 版逐字节同）
  - tampered-v2 90,777 字节 SHA-256
    `137ec1813d94ff221cc09eb4268e0488a01bf4940a62c1d6483f716658d1302d`
    （由新 webview-demo 派生）
- 三重验证（LC_ALL=C.UTF-8）全过：6 个正常包 `tiecc verify-apk`
  PASS（webview/res-e2e 资源 ok，其余 skip）+ apksigner `Verifies`
  + aapt2 包名正确（com.example.webviewdemo / ttsdemo / overlaydemo /
  permissiondemo / codeademo / resapp，versionCode 1、versionName
  1.0）；tampered-v2 的 `tiecc verify-apk` FAIL（预期）+
  apksigner `DOES NOT VERIFY`（v2 RSA 签名未通过），与 V18 负向预
  期一致。注：中途 VM 重启清掉了 /tmp（构建目录与诊断脚本全失）
  与 apt 装的 OpenJDK 21；构建目录已重建，诊断脚本已重写进
  `~/workspace/dint54/`（verify_code.py、tamper_v2.py、
  rebuild_resapp.py），Java 21 已从本地 apt 缓存用 dpkg 恢复
  （openjdk-21-jre-headless + java-common + ca-certificates-java
  + libpcsclite1）。
- W12 清单 SHA 已刷新为本节的新 SHA（见 W12-CHECKLIST.md）。
- 未动项与保留缺口：V14 冷启动已知风险未动。`$code` 的
  `iget-object` 开放问题未动——D-INT-54 只修了引用索引（现在指
  向正确的字段）；字段所属的 Tiecode 活动类在 DEX 里仍无
  class_def，ART 能否执行此类 iget 仍是 D-INT-49 报告里的开放问
  题，须另立设计，主机扫查（只查寄存器类型）证明不了真机行为，
  以 W12 V8 真机为准。

## D-INT-55：生命周期覆写 super 调用指向无 class_def 的结绳父类（ART 拒验 onCreate，webview/code-a-demo 启动即 FATAL）

- 真机证据（用户 2026-12-03 20:29:53，webview-demo 新包 SHA `e32087c2…`，全新安装目录）：
  `java.lang.VerifyError: Verifier rejected class com.example.webviewdemo.TieDirectActivity: void ...onCreate(android.os.Bundle) failed to verify: [0x2] 'this' argument 'Reference: com.example.webviewdemo.TieDirectActivity' not instance of 'Unresolved Reference: 结绳.安卓.活动'`。
  调用链 `Class.newInstance` ← `AppComponentFactory.instantiateActivity` ← `Instrumentation.newActivity` ← `performLaunchActivity`。DEX 已能加载（D-INT-48/54 的问题已过），现在是 Activity 类本身校验失败，应用完全起不来。
- 根因：包内 DEX 字节证实——`TieDirectActivity` 的 class_def superclass 本身正确（`Landroid/app/NativeActivity;`），错的是 `onCreate` 方法体开头的 `invoke-super`：0x2 处 `invoke-super {v3, v4}, L结绳/安卓/活动;.onCreate:(Landroid/os/Bundle;)V`。
  来源：`src/backend-dex/ir_to_dalvik.cpp` 的 CallSuper 分支按 `fn_.class_name`（源码类 `示例.网页演示.网页演示`）在 `module_.classes` 里找基类（`结绳.安卓.活动`）作 super 目标；但该覆写方法实际落在载体 `TieDirectActivity` 上，其 DEX 父类是 NativeActivity，而 `结绳.安卓.活动` 在 DEX 里没有 class_def，ART 校验 `this`（父链 NativeActivity→Activity）不是它的实例，直接失败。
  注：ir_builder.cpp:2290 的注释早已写明设计意图——“DEX 后端把目标解析为载体的直接父类（NativeActivity → Activity 链）”——实现未兑现。
  另：super 目标必须是 NativeActivity 而不是 Activity——NativeActivity 确实覆写了 onCreate（加载 .so），指到 Activity 会跳过 .so 加载。
- 影响范围：code-a-demo 同款（`TieDirectActivity.onCreate` 0x2 亦为 `L结绳/安卓/活动;.onCreate`，源码 `super.onCreate` 两处，注释且明言“须先调 super.onCreate，否则 NativeActivity 的 onCreate 不跑”）——D-INT-55 影响 webview + code-a，不只 webview。tts/overlay 无生命周期覆写（源码 grep `super`：仅 webview 1 处、code-a 2 处），故无此问题；overlay 的 TieDirectActivity 正常启动与此一致。
- 为什么主机没抓住：发射器自验与独立校验器（dex_verify.cpp:950）只核对 invoke-super 的目标方法与调用方“同名同 proto”，不核对声明类是否可解析（有 class_def 或为平台类）；主机套件里也没有“super 目标可解析”的断言。又是“检查只查一半”的同类缺口（D-INT-30/36/48/50/52 一脉）。
- 修复（设计含义见下）：
  - `src/backend-dex/ir_to_dalvik.h`：新增 `DexCodeContext`（`lifecycle_super_binary`），`compile_ir_to_dalvik` 加可选第 5 参（默认 null，旧调用方不动）。
  - `src/backend-dex/ir_to_dalvik.cpp`：Compiler 持 context；CallSuper 分支：生命周期覆写时用 context 的父类（无 context → TD-I-102 fail-closed，不再静默发向源码父类）；非生命周期（合成类 functional 方法）走旧查找。
  - `src/backend-dex/synth_classes.cpp`：生命周期循环传 `activity->super_name`（即 kActivitySuper = `android/app/NativeActivity`）。
  - 方案 (a)（载体直接继承 NativeActivity，Tiecode 活动类生命周期改走原生侧调用——覆写方法体仍由 DEX 发，但 super 目标取载体父类）。方案 (b)（给 Tiecode 活动类发 DEX 桥接 class_def）未取：桥接类须带字段与构造链，改动面大；且字段交待问题（D-INT-49 开放问题）由 D-INT-56 另行决策，不在此轮搭桥。
- 回归测试：
  - `tests/dex/test_ir_to_dalvik.cpp` 增 2 例（10 检查点）：正例——手写生命周期覆写 onCreate（源码类基 `结绳.安卓.活动`）+ context（NativeActivity），断言 invoke-super 的方法引用 fixup 类为 `Landroid/app/NativeActivity;`、方法 onCreate、proto `(Landroid/os/Bundle;)V`、含 0x6f；负向对照——无 context 编译失败、报 TD-I-102（旧代码会静默发出不可解析的引用并通过）。
  - 独立断言（不共用发射器表）：`~/workspace/dint555657/verify_code.py` 新增 SUPER-ERROR 检查——全方法扫 invoke-super（0x6f/0x75），声明类须为平台类（android/java/javax/dalvik/kotlin/androidx）或本 DEX 有 class_def。校准：未修包 webview 与 code-a 各 1 处 SUPER-ERROR（均为 onCreate@0x2 → `L结绳/安卓/活动;`），其余包 0 处。
  - 全量套件 **4475/4475**（基线 4465，新增 10 检查点；dex 1735/0，test_ir_to_dalvik 77/0）。
- 六包 + 篡改包重打（`tiecc build-apk --android-jar <真实 jar>`；res-e2e 按 W8/CLI 测试配方重建，tampered-v2 按 D-INT-50 配方从新 webview-demo 派生）：
  - webview-demo 90,745 字节 SHA-256 `bb0cd91598cfed57b0f622fc9252a9f0027846f85933c262b94854958a660824`（DEX 5,048→5,016 字节，invoke-super 目标改了）
  - tts-demo 86,770 字节 SHA-256 `98798ecf588a7a28bea25cc303d99e5fe1a87e920628d5bd1e90582d9650ef88`（未变，DEX 与 D-INT-54 逐字节同）
  - overlay-demo 84,498 字节 SHA-256 `95c1d91fef3dad1e07eecfcaef03e7d406b076e563d5f8ab251b35be36c5db49`（未变，DEX 与 D-INT-54 逐字节同）
  - permission-demo 83,946 字节 SHA-256 `6b971e429728760426400fe0255d35678355ceb9fa069ad9d179e59255c97d2f`（未变）
  - code-a-demo 84,873 字节 SHA-256 `ed7713e09f930b4bb428c5aa104b24bc72c3d0d328fcc8df1d13231a11e752d7`（DEX 同改）
  - res-e2e 82,260 字节 SHA-256 `361c2e444f2de0a1c938b841b6e24e565b62c4d27a0494fbb0c40af270c710cc`（APK SHA 变只因重建脚手架生成了新调试密钥，包内 classes.dex 1,760 字节 SHA `c97a326d…` 与 D-INT-54 逐字节同）
  - tampered-v2 90,745 字节 SHA-256 `8b4cd5e096f00e26d32a6930d9ed46df4da9157e0d38af0bfca0179fcfb91950`（由新 webview-demo 派生）
- 三重验证（LC_ALL=C.UTF-8）全过：6 个正常包 `tiecc verify-apk` PASS + apksigner `--verbose` `Verifies` + aapt2 包名正确；tampered-v2 的 `tiecc verify-apk` FAIL（预期，v2 RSA 签名未通过）+ apksigner `DOES NOT VERIFY`，与 V18 负向预期一致。扩展扫查器六包 0 super-errors、0 invoke 实参错配；overlay 的 4 处 UNDEF-MOVE（D-INT-57）未动，见下轮。
- W12 清单 SHA 已刷新为本节的新 SHA（见 W12-CHECKLIST.md）。
- 未动项与保留缺口：V14 冷启动已知风险未动。`$code` 的 `iget-object` 开放问题未动——webview onCreate 的 `#网页` iput/iget 与 tts `$code$0` 的 `#语音` iput/iget 仍指向无 class_def 的 Tiecode 活动类，ART 运行时能否执行此类字段访问仍是 D-INT-49 报告里的开放问题，由 D-INT-56 首次落地决策，不在本节另立设计。

## D-INT-56：$code 方法拿到的活动对象是原生 Tiecode 结构体指针，不是合法 Java 对象（tts-demo 在 TextToSpeech 构造里 SIGSEGV）

- 真机证据（用户 2026-12-03 20:30:15，tts-demo 新包 SHA `98798ecf…`，全新安装目录）：
  `signal 11 (SIGSEGV), code 1 (SEGV_MAPERR), fault addr 0x00000000f533ac70`，进程 1 秒。
  关键帧：`#00 nterp_op_invoke_virtual` ← `#01 TextToSpeech.getDeviceSpecificPlaybackSessionId+0` ← `#03 TextToSpeech.addDeviceSpecificSessionIdToParams+0` ← `#05 TextToSpeech.<init>+122` ← `#08 示例.语音演示.语音演示$Code.$code$0+16` ← `#09 art_quick_invoke_static_stub` ← `#12 CallStaticVoidMethodA` ← `#13 libttsdemo.so td__真传__…__分建实例+220`。
  寄存器：x1 = fault addr 0xf533ac70；x0 = x2 = 0x5b = 91；x3/x4 = ASCII "DeviceId"、x5/x6 = "dIeceveD"。
- 根因：包内 DEX 字节证实——tts `$code$0`（registers 15，ins 1，29 码元）0x8 处 `invoke-direct {v3, v4, v5}, TextToSpeech.<init>(Context, OnInitListener)`，v4 = v14 = p0（$code 方法唯一参数，类型 `L示例/语音演示/语音演示;`）；崩点 `$code$0+16` 正是该构造调用。原生侧 `emit_code_call`（isel.cpp）按 IR 实参原样传参：首参是原生 `this`（Tiecode 活动结构体指针），不是 Java 对象；$code$0 直接拿它当 Context 传给 `new TextToSpeech`，框架构造器里第一次 virtual 调用即踩非法地址。这是 D-INT-49 报告里开放问题（$code 方法拿到的原生 Tiecode 活动对象在 DEX 侧不是合法 Java 对象）的真机实证。两种可能已用字节证据排除其一：不是 D-INT-51 的翻版——invoke 实参寄存器无误（v4 = p0，0x2 处 move-object 已把 p0 拷进 v4），坏的是对象本身。
- 修复（设计含义见下）：
  - 活动实参：IR 层 `lower_code_method_call`（ir_builder.cpp）——$code 调用的 Receiver 实参（HIR Local `本对象`）在包围类为活动类（base 链到达 `结绳.安卓.活动` 或 `活动`，`class_is_activity`）时，换成 `CallBuiltin td_activity_jobject`，结果 temp 带包围类类型（与 $code 签名首参一致）。非活动类保持原样（其 `this` 是 $code 方法期望的类型，换 Activity 会是类型错误）。
  - 运行时：`td_activity_jobject`（td_runtime.c，返回 `g_td_activity->clazz`，即 TieDirectActivity 实例）去 static，并在 td_runtime.h 声明；生成代码可直接 BL 调用（与 `td_js_interface_wrap` 同款内置形态）。
  - 字段交待（D-INT-49 开放问题的首次落地，见“设计含义”）：活动类的 DEX 可见实例字段由 DEX 后端物化为载体 Activity 的实例字段（build_carriers，public，沿活动链收集、后代同名胜出；Task/Ptr 无描述符不物化、静态字段不物化）；$code 方法、功能方法与生命周期覆写内声明类为活动链的字段引用在 DEX 编译时改写为载体类（ir_to_dalvik.cpp `field_declaring_class`，经 DexCodeContext 的 `activity_classes` + `carrier_binary`，由 synth_classes.cpp 在 attach 入口统一算出、三个编译点传入；活动链共享 helper `activity_chain_classes` 在 carrier_templates.h/.cpp）。
- 设计含义（D-INT-49 状态交待，单列）：
  - $code 方法与生命周期覆写收到的活动对象一律是载体 Activity 实例（合法 Java 对象，亦是 Context）；活动类的 DEX 可见字段由 DEX 后端物化为载体 Activity 类的实例字段，字段引用在 DEX 编译时由结绳活动类改写为载体类。
  - 原生侧结构体字段与 DEX 侧载体字段是两份存储，本轮不同步（@code 内读写只影响 DEX 侧，@code 外的原生读写只影响原生侧），同步问题留待后续设计。演示包字段使用核对：tts `#语音` 只在 @code 内读写（$code$0 写、$code$1 读）；webview `#网页` 只在 @code 内（onCreate 写/读、创建完毕 @code 读后拷局部）；code-a `#标题`/`#计数` 只在 @code 内读/写；overlay 无字段；原生侧均不读这些字段，故两份存储的缺口本轮不触发。
  - 已知局限（本轮不修）：活动类的静态字段若被 @code 访问，走 `emit_static_access`，不改写（仍指无 class_def 的结绳类）；演示里没有静态活动字段。
- 为什么主机没抓住：主机套件与自验只核对字段引用的（类，名，类型）三元组在表内存在——表是发射器自己排的，结绳活动类作声明类时引用“存在”于表里，校验器从未问“声明类本身是否可解析”；且 $code 方法在主机上从不真正执行（无 ART、无 Activity），坏 Context 只有真机能撞出来。又是“检查与发射器共用同一张表”的同类缺口（D-INT-30/36/48/50/52 一脉）。
- 回归测试：
  - `tests/ir/test_ir.cpp` 增 `test_code_call_activity_receiver`（12 检查点，手建 HirModule）：正例——活动基类时 CallCode 首参为 `td_activity_jobject` 结果 temp、0 次 LoadLocal；负向对照——非活动基类时无 builtin、1 次 LoadLocal。手工模块须补 `files` 表，否则 TD-I-101 file_id 越界（测试脚手架问题，非实现问题）。
  - `tests/dex/test_ir_to_dalvik.cpp` 增 2 例（12 检查点）：LoadField（tts $code$1 读 `#语音`）+ context 时 fixup 类为 `Lcom/example/ttsdemo/TieDirectActivity;`、名 `语音`、类型 `Landroid/speech/tts/TextToSpeech;`，且含 iget-object（0x54）；负向对照——无 context 时 fixup 保持结绳声明类 `L示例/语音演示/语音演示;`（旧行为，可见而非静默改向）。
  - `tests/dex/test_carrier_templates.cpp` 增 `test_activity_fields_materialized_on_carrier`（8 检查点）：`语音`（TextToSpeech）与 `标题`（文本）物化为 public 字段；Ptr 句柄与 static 计数不物化；载体字段数为 3（mNativeHandle + 2）。
  - 独立断言（不共用发射器表）：`~/workspace/dint555657/verify_code.py` 新增 FIELD-ERROR 检查——全方法扫 iget/iput/sget/sput（0x52–0x69），声明类须为平台类或本 DEX 有 class_def，且字段（名 + 类型）须在该类声明字段里。校准：D-INT-55 包上 webview 3 处（onCreate `#网页` ×2 + $code$0 `#网页`）、tts 3 处（$code$0 `#语音` ×2 + $code$1 `#语音`）、code-a 7 处（onCreate `#标题` + $code$0/$code$1 `#计数` ×6）、overlay/permission/res-e2e 0 处。
  - 全量套件 **4507/4507**（D-INT-55 的 4475 + 32；ir 166/166，dex 1755/1755，test_ir_to_dalvik 89，test_carrier_templates 370）。
- 六包 + 篡改包重打（`tiecc build-apk --android-jar <真实 jar>`；res-e2e 按 W8/CLI 测试配方重建，tampered-v2 按 D-INT-50 配方从新 webview-demo 派生）：
  - webview-demo 90,901 字节 SHA-256 `426dc9af3de733904569fd4d402ec0eaf02a9a66f30f36eb25779df990f2972e`（DEX 5,020 字节 SHA `4fb31f6eac073cb8…`，载体新增 `#网页` 字段、onCreate/$code$0 字段引用改写）
  - tts-demo 86,942 字节 SHA-256 `d7e00e9a6abf21824ddce23cb161c1d32e370dba51d34ae462c5fdb05c01b653`（DEX 2,736 字节 SHA `d0337fa782e72488…`，载体新增 `#语音` 字段、$code$0/$code$1 字段引用改写）
  - overlay-demo 84,666 字节 SHA-256 `2cee82ebd7fd0f48f7330cace7b15fa728c4a27db52365c03432fa7d190f8260`（DEX 2,656 字节 SHA `d40e744166932ddf…` 与 D-INT-55 逐字节同——无活动字段；APK 变只因 .so 的 $code 调用首参改走 td_activity_jobject）
  - permission-demo 84,042 字节 SHA-256 `dd35917b23ba8f90285ef4e0a4389f7483a22852a12486d7011bd97676951d6d`（DEX 1,520 字节 SHA `80e13bb91eab8b0e…` 与 D-INT-55 逐字节同；.so 变只因运行时新导出 td_activity_jobject 符号）
  - code-a-demo 85,045 字节 SHA-256 `c0963cb2a96083c57eabe26aa99e232c7855184aaefc2b178d197836343fc321`（DEX 2,212 字节 SHA `0de80721402bd833…`，载体新增 `#标题`/`#计数` 字段、onCreate/$code 字段引用改写）
  - res-e2e 82,420 字节 SHA-256 `4552d3f3db2f3f9ed4942297a8e9b688b8c2bfa41c97a765e0a3dcca66755545`（DEX 1,824 字节 SHA `2a44e8e5736b7f3c…`，resapp 脚手架活动类自带 `问候框` 字段（`L结绳/安卓/文本框;`）亦被物化；APK SHA 变另有一部分原因是重建脚手架生成了新调试密钥）
  - tampered-v2 90,901 字节 SHA-256 `3dda1c7c14c426240635d8650439a77caf8b1ef68ead295c250d565b71939abb`（由新 webview-demo 派生）
- 三重验证（LC_ALL=C.UTF-8）全过：6 个正常包 `tiecc verify-apk` PASS + apksigner `--verbose` `Verifies` + aapt2 包名正确；tampered-v2 的 `tiecc verify-apk` FAIL（预期）+ apksigner `DOES NOT VERIFY`，与 V18 负向预期一致。扩展扫查器六包 0 super-errors、0 invoke 实参错配、0 field-errors（D-INT-55 包上的 webview 3、tts 3、code-a 7 全部清零）；overlay 的 4 处 UNDEF-MOVE（D-INT-57）未动，见下轮。
- W12 清单 SHA 已刷新为本节的新 SHA（见 W12-CHECKLIST.md）。
- 未动项与保留缺口：V14 冷启动已知风险未动。原生结构体字段与 DEX 载体字段两份存储不同步（见设计含义），同步问题留待后续设计。活动类静态字段的 @code 访问不改写（见已知局限）。

## D-INT-57：纯写目标寄存器 ≥16 时的 legalize4 预读读到未定义寄存器（overlay-demo $code$0 在 0x37 处被 ART 拒验）

- 真机证据（用户 2026-12-03 20:31，overlay-demo 新包 SHA `95c1d91f…`，全新安装目录）：应用正常启动，.so 正常加载，cache slot 0–9 全 ok，`nativeOnOverlayTouch` 注册成功，Activity 正常 resume，全 log 无 FATAL；但 `$code$0` 被拒：`VerifyError: Verifier rejected class 示例.悬浮演示.悬浮演示$Code: void ...$code$0(示例.悬浮演示.悬浮演示) failed to verify: [0x37] copy-reference v0<-v19 type=Undefined`。与 D-INT-51 的区别：上一轮 overlay 是 `[0x29] register v0 has type Reference: android.content.Context but expected Reference: java.lang.String`（dad9191 已修）；这次是 0x37 处 move-object 从 v19 拷到 v0，而 v19 在该点类型未定义。应用能启动、悬浮窗功能断。overlay 的 TieDirectActivity 正常启动，无 D-INT-55 的未解析父类问题。
- 根因：包内 DEX 字节证实——overlay `$code$0`（registers 34，ins 1，124 码元）：
  - `0037: move-object/from16 v0, v19`——v19 此时未定义（v19 直到 `003b: move-object/from16 v19, v0` 才被赋值）；`0039: new-instance v0, WindowManager$LayoutParams`。源码 `examples/overlay-demo/src/main.t` 第 28 行 `lp = new android.view.WindowManager$LayoutParams(-2, -2, 2038, 8, -3)`。
  - 同根另有 3 处：`003e/0044/004a: move/from16 v1, v20/v21/v22`——neg-int（`const/4 v0, #2; move v1, v20; neg-int v1, v0; move v20, v1`，读 v20 的值随即被覆写）。
  - 发射器 `ir_to_dalvik.cpp` 的 `legalize4(reg, type, scratch)`：reg ≥ 16 时先发一条 `move scratch, reg` 预读，再返回 scratch 供指令使用。预读对读操作数正确（须把值物化进 4 位寄存器），但对纯写目标寄存器是错的：目标寄存器首次定义前没有值，预读读的是未定义寄存器，ART 校验即拒。`Alloc`、`emit_unary` 等 13 处纯写点都用了 `legalize4(dest, ...)`。
- 定性：**不是 dad9191（D-INT-51）的回归，是 W4 时期就有的旧缺陷**。证据：(1) git blame——Alloc 的 `legalize4(dest, ...)` 引入于 `c14a894`（W4，ir_to_dalvik.cpp 创建时），早于 dad9191；(2) D-INT-53 时代的旧 DEX（`~/workspace/dint54/old-dex/overlay-demo.dex`，dad9191 之后）与新包的 $code$0 逐字节相同、0x37 move 已在其中；(3) 上一轮校验器停在第一个错（0x29）处，0x37 从未被走到——ART 校验遇首错即停，修完 0x29 才露出 0x37。
- 修复：
  - 新增 `legalize_dest(reg, scratch)`（ir_to_dalvik.cpp，`reg < 16 ? reg : scratch`，不发任何 move），替换 13 处纯写目标的 `legalize4(dest, ...)`：ArrayLen、Alloc、NewArray、IsInstance、LoadClass、LoadField、LoadStatic、LoadElem、emit_unary、emit_compare、emit_cmp_compare、emit_conv、SynthNew。指令仍写 scratch，随后的 post-move（`d → dest`）不变，行为差量最小（只去掉预读）。
  - 读操作数处保留 `legalize4`：ArrayLen 的 arr、NewArray 的 len、IsInstance/CheckCast 的 src、LoadField/LoadStatic/LoadElem 的 obj/val/arr/idx、emit_unary 的 src、emit_compare 的 lhs/rhs、emit_conv 的 src、Throw 的值、Branch 条件。CheckCast 是原地操作（`check-cast s` 后 `move dest, s`），无 dest 预读，不动；`emit_invoke` 的 move-result 路径（W10）早已用 `dest < 16 ? dest : kScratch0` 且不发预读（须紧贴 invoke，预读 move 会插在 invoke 与 move-result 之间，dex_verify item 62 拒收），是本修复的既有先例；`emit_arith` 是 23x（8 位字段）直接用 dest，无 legalize4。
  - 别名安全：dest 与操作数同寄存器时，操作数走另一 scratch 预读（emit_unary 用 kScratch1 作 dest、kScratch2 作 src），值先读后写，去掉 dest 预读安全。
- 为什么主机没抓住：(1) ART 校验遇首错即停，D-INT-51 轮只走到 0x29，0x37 从未被校验到；(2) D-INT-54 的扫查器只核对 invoke 实参类型，不查 move 源寄存器的定义状态；(3) 主机套件与自验从不真正执行 $code 方法（无 ART），寄存器未定义只有真机校验能撞出来。又是“检查与发射器共用同一张假设”的同类缺口（D-INT-30/36/48/50/52 一脉）——这次是“目标寄存器首次定义前可读”的隐含假设。
- 回归测试（`tests/dex/test_ir_to_dalvik.cpp`，+12 检查点）：
  - `test_alloc_high_reg_no_preread`（6 检查点）：14 个 int temp 占 v3–v16，Alloc 结果落 v17（与 overlay $code$0 的 v19 同形）；断言 new-instance 写 v0（scratch）、其前无任何 move（0x01/0x02/0x04/0x05/0x07/0x08）、其后有 move-object/from16 v17←v0。
  - `test_neg_high_reg_no_preread`（6 检查点）：同款寄存器压力，Neg 结果落 v17、源为 v3；断言 neg-int 为 `0x317b`（v1, v3）、其前无 move、其后有 move/from16 v17←v1。
  - 负向对照：把修复 stash、只留新测试，旧代码下两处 `no pre-read move` 断言变红（其余 99 项仍过），新代码下全绿——测试精确锁定本缺陷，不误报。
  - 独立断言（不共用发射器表）：`~/workspace/dint555657/verify_code.py` 的 UNDEF-MOVE 检查（$code 方法内 move/move/from16/move-object/move-object/from16 的源寄存器须已定义；move-exception 建模为 `Ljava/lang/Throwable;`）六包全扫：0 super-errors、0 undef-move（overlay 的 4 处清零）、0 invoke 实参错配、0 field-errors；tts 2、overlay 4 处 SUSPECT 均为 DEX 内证不出的合法赋值（与 D-INT-55/56 轮一致）。
  - 全量套件 **4519/4519**（D-INT-56 的 4507 + 12；dex 1767/1767，test_ir_to_dalvik 101）。
- 六包 + 篡改包重打（`tiecc build-apk --android-jar <真实 jar>`；res-e2e 按 W8/CLI 测试配方重建，tampered-v2 按 D-INT-50 配方从新 webview-demo 派生）：
  - overlay-demo 84,650 字节 SHA-256 `35b114fe290f00eb0abf80506d878616003e41d40da37ba79b3e2219fcda62db`（DEX 2,656→2,640 字节 SHA `45272ba0686166d2…`，正好少 4 条 move/from16 的 16 字节；其余字节未变）
  - webview-demo 90,901 字节 SHA-256 `426dc9af3de733904569fd4d402ec0eaf02a9a66f30f36eb25779df990f2972e`（与 D-INT-56 逐字节同——其 $code 方法里没有落在 ≥16 寄存器的纯写目标）
  - tts-demo 86,942 字节 SHA-256 `d7e00e9a6abf21824ddce23cb161c1d32e370dba51d34ae462c5fdb05c01b653`（同上，未变）
  - permission-demo 84,042 字节 SHA-256 `dd35917b23ba8f90285ef4e0a4389f7483a22852a12486d7011bd97676951d6d`（同上，未变）
  - code-a-demo 85,045 字节 SHA-256 `c0963cb2a96083c57eabe26aa99e232c7855184aaefc2b178d197836343fc321`（同上，未变）
  - res-e2e 82,415 字节 SHA-256 `cd74ec445056849974e0fe6210e4777c3a06d54d13b73475b0e5c18f9eceb0ac`（DEX 1,824 字节 SHA `2a44e8e5…` 与 D-INT-56 逐字节同；APK SHA 变只因重建脚手架生成了新调试密钥）
  - tampered-v2 90,901 字节 SHA-256 `3dda1c7c14c426240635d8650439a77caf8b1ef68ead295c250d565b71939abb`（由未变的 webview-demo 派生，与 D-INT-56 完全一致）
- 三重验证（LC_ALL=C.UTF-8）全过：6 个正常包 `tiecc verify-apk` PASS + apksigner `--verbose` `Verifies` + aapt2 包名正确；tampered-v2 的 `tiecc verify-apk` FAIL（预期）+ apksigner `DOES NOT VERIFY`，与 V18 负向预期一致。
- W12 清单 SHA 已刷新为本节的新 SHA（见 W12-CHECKLIST.md）。
- 未动项与保留缺口：V14 冷启动已知风险未动。`$code` 的 `iget-object` 开放问题按 D-INT-56 的结论处理（活动字段已物化为载体 Activity 实例字段，字段引用已改写为载体类），不另起设计。
- 附记（重打插曲）：首轮重打在 `~` 下跑脚本，5 个演示包报 TD-F-301 未编出（`build-apk` 相对当前工作目录解析 stdlib/绑定，`WebView`/`TextToSpeech` 类型与 `创建完毕` 事件找不到）；在仓内重跑即成。另：VM 重启清空 /tmp（构建目录与 apt 交叉工具链全失），重建构建目录并重装工具链后全量重跑才得 4519——第一遍全量 4472 是 `aarch64-linux-gnu-readelf` 缺失致 native 套件尾部崩溃（809 通过、0 失败，属环境问题，非回归）。

## D-INT-58：虚表槽位目标空串致 .so 带强未定义符号 td_，真机 dlopen 失败

- 真机证据（用户 2026-12-03 23:18，webview-demo 新包 SHA `426dc9af…`，PID 14141，全新安装目录）：`java.lang.UnsatisfiedLinkError: Unable to load native library ".../libwebviewdemo.so": dlopen failed: cannot locate symbol "td_" referenced by ".../libwebviewdemo.so"...`，调用链 `NativeActivity.onCreate(NativeActivity.java:178)` ← `com.example.webviewdemo.TieDirectActivity.onCreate(Unknown Source:53)`。DEX 侧已过（D-INT-55 修完后 onCreate 能跑到 loadNativeCode），现在是原生侧 .so 载入失败，应用完全起不来。tts 与 overlay 的 .so 都正常加载。
- 诊断（包内字节证据）：
  - 从 `stage3/webview-demo.apk` 取出 `libwebviewdemo.so`，`llvm-readelf --dyn-syms` 见强未定义符号 `td_`（dynsym idx 4，NOTYPE GLOBAL UND）；唯一引用它的重定位在 `.data.rel.ro` 虚地址 0x13608（R_AARCH64_ABS64），是网页演示类虚表的最后一槽（槽 26）。
  - 虚表 28 项已全解码：桥接 vtable（`Java_..._nativeJs_1问候` + 桥接.问候/普通方法）+ 网页演示 vtable（18 个基类活动方法 + 7 个自有方法：准备界面、5 个事件处理函数、最后一槽空）。
  - 六个包全查：`td_` 强 UND 只在 webview-demo 与 code-a-demo 的 .so 里；tts/overlay/permission/res-e2e 只有弱未定义 `__td_js_method_count` / `__td_js_methods`（WEAK，加载时解为 0，不拦 dlopen）。恰好只有 webview 与 code-a 的源码含 `onCreate` 生命周期覆写，相关性完整。
- 根因（两层）：
  1. `Desugar::signature_from_descriptor`（`src/hir/desugar.cpp:972`）只填 `sig.name`，从不填 `sig.qualified_name`；三处合成函数点（匿名类方法 ~1743、lambda 方法 ~1806、生命周期覆写 ~1869）只设 `fn->qualified_name`，不设 `fn->signature.qualified_name`——而 `hir_builder.cpp` 对全部普通方法都回填（347/416/515/544/569/1767 行）。IR 经 `ir_signature_from`（`src/ir/ir.cpp:217`）原样透传空串。
  2. 后端虚表发射（`src/backend-aarch64/aarch64_backend.cpp:740`）用 `method.signature.qualified_name` 作重定位目标 → `mangle_name("")` = `"td_"`；且生命周期覆写原生侧本就不编译（`:289` 跳过、`:892` 不导出，W4 设计：体是 DEX 方法），目标符号根本不存在，仍被加入 `undefined_symbols`。
  - 只修第 1 层不够——修完名后目标会变成 `td__...onCreate`，仍无原生定义，dlopen 照样失败；必须同时让无原生定义的槽位发空指针（与虚表注释“空洞即空指针”一致；原生侧永远不会虚调用生命周期覆写，只由 ART 经 DEX 方法调用，空指针槽位不可达）。
- 为什么主机没抓住：D-INT-55 之前 DEX 校验先死、走不到 dlopen（被上层失败掩盖，同 D-INT-57 模式）；主机套件与自验从不真正 dlopen .so（无 Android 动态链接器），未定义符号只有真机加载能撞出来。
- 修复（提交 `8c641e9`）：
  - `src/hir/desugar.cpp` 三处：匿名类方法、lambda 方法、生命周期覆写合成点各加 `fn->signature.qualified_name = fn->qualified_name;`。
  - `src/backend-aarch64/aarch64_backend.cpp` 虚表循环：目标不在 `defined_symbols` 时跳过重定位、槽位置空。`defined_symbols` 在函数发射时填完（`:337`），虚表循环在 `:714` 之后，顺序无问题。
  - 新增 V-S10（失败码 PKG-454，已核对 PKG-450/451/452/453 均被占用）：`src/packaging/linker.h` / `linker.cpp` 新增 `elf_undefined_strong_symbols`（只读 DYNSYM、SHN_UNDEF、绑定非弱）与 `elf_defined_symbols`；`src/packaging/apk_verify.cpp` 新增 V-S10 检查块：每个 .so 条目的强未定义符号必须能在本 .so、APK 内同名 DT_NEEDED .so 或 NDK sysroot 的 DT_NEEDED 库里解析到；弱未定义不拦；NDK 未找到时整项跳过（V-S9 同款）；任一 DT_NEEDED 库在 sysroot 与 APK 内都找不到时该 .so 跳过并注明。NDK 库符号取全部 API 级别 stub 的并集（API 级别差异是另一类检查）。`build-apk` 流程内跑 `verify_apk_bytes`（`packaging.cpp:188`），V-S10 失败会在出包时直接拦住。`verify-apk` 打印 12 行（新增 `.so 未定义符号` 行）。
- 回归测试：
  - HIR（`tests/hir/test_hir.cpp`，+1）：`test_java_lifecycle_oncreate_hir` 断言脱糖后生命周期覆写函数的 `signature.qualified_name == "示例.演示.主窗口.onCreate"`。
  - 后端（`tests/backend-aarch64/test_backend.cpp`，新增 `test_vtable_lifecycle_override_null_slot`）：虚表含生命周期覆写方法（`is_lifecycle_override=true`，不发原生函数）→ 7 槽、6 个重定位、slot 6 无重定位且 8 字节为 0、无未定义符号指向 onCreate、无 `"td_"`。
  - 打包（`tests/packaging/test_packaging.cpp`，+7 检查点 + 新 fixture `tests/packaging/fixtures/app_undef.c`）：V-S10 正向（`seam_so` 通过）与负向（引用未定义 `td_` 的 .so 组装 APK 后自验 FAIL 且报 PKG-454）；强未定义检测器认出 `td_` 且不把弱未定义当作强符号。`verify_apk_bytes` 的 `items.size()` 断言由 9 改为 10；cli verify 期望输出按 12 行更新；permission 套件计数 10→11。
  - 附带修复（测试暴露）：仓内陈旧 `build/`（2026-12-03 03:28 的 `c5f3ffa` 版 tiecc）在 `find_tiecc` 里优先于 /tmp 构建，致 `run_all` 聚合里 permission 套件误用旧二进制（无 V-S10 行，ok_rows=10）；已删该 `build/` 目录（gitignored 构建产物，可再生），permission 套件改走 `/tmp/tiedirect-s2`。
  - 全量套件 **4729/4729**（基线 4519；binding 164、cli 100、dex 1767、hir 48、ir 166、lexer 7、manifest 138、packaging 258、parser 9、permission 5、runtime 814、sema 194、backend-aarch64 1011 + 外部 47、e2e 1；只涨不掉）。
- 负向对照：旧 webview .so（22:53 包，`~/workspace/dint58/apk/lib/arm64-v8a/libwebviewdemo.so`）装进无签名 APK，新 V-S10 下复验为 FAIL（`.so lib/arm64-v8a/libwebviewdemo.so 有无法解析的强未定义符号：td_`）——新检查精确命中本缺陷。新包三 .so（webview/code-a/tts）V-S10 均为 ok（35 个强未定义符号均可解析）；新 webview .so dynsym 共 36 个 UND，0 个叫 `td_`。
- 六包 + 篡改包重打（同 D-INT-57 配方，`tiecc build-apk --android-jar <真实 jar>`；res-e2e 按 W8/CLI 测试配方重建，tampered-v2 按 D-INT-50 配方从新 webview-demo 派生）：
  - webview-demo 90,837 字节 SHA-256 `4059c4cb5a233bcb9c942dced1f65c0bd6f9080dc4a704d3cafa8721dd12bba5`（90,901→90,837）
  - tts-demo 87,054 字节 SHA-256 `ecf1bf12489ca5ba8901263786c6b573f0b5db0629f1ecb88bcb74b4a144a213`（86,942→87,054，演示修复所致，见下）
  - overlay-demo 84,650 字节 SHA-256 `35b114fe290f00eb0abf80506d878616003e41d40da37ba79b3e2219fcda62db`（未变）
  - permission-demo 84,042 字节 SHA-256 `dd35917b23ba8f90285ef4e0a4389f7483a22852a12486d7011bd97676951d6d`（未变）
  - code-a-demo 84,997 字节 SHA-256 `c7a1b7164bbb385f1cd7aba13215af915286eda45ab5a1acf050f2e5d592c4ee`（85,045→84,997）
  - res-e2e 82,420 字节 SHA-256 `49b0b3a843a96a1118ef37f35b87bef9c51dc89ac11e0bcc5225003bd57a69cc`（DEX 1,824 字节 SHA `2a44e8e5…` 与 D-INT-57 逐字节同；APK SHA 变只因新调试密钥）
  - tampered-v2 90,837 字节 SHA-256 `b228c3b8cb16fbe866f4f1104908ab067af35f1765e08d48821f7aee52ea729d`（由新 webview-demo 派生）
- 三重验证（LC_ALL=C.UTF-8）全过：6 个正常包 `tiecc verify-apk` PASS + apksigner `Verifies` + aapt2 包名正确；tampered-v2 的 `tiecc verify-apk` FAIL（预期）+ apksigner `DOES NOT VERIFY`，与 V18 负向预期一致。
- W12 清单 SHA 已刷新为本节的新 SHA（见 W12-CHECKLIST.md）。
- 未动项与保留缺口：V14 冷启动已知风险未动。`tiecc --version` 在本次重打时显示 `8c641e9`（D-INT-58 提交哈希，cmake 配置时固化）。
- 附记（环境）：本轮中途 VM 重启清空 /tmp（构建目录与 apt 交叉工具链、Java 21 全失）与一次 apt 锁占用；按 AGENTS.md 重装工具链（Java 21.0.13.1、aarch64-linux-gnu-gcc 13.3.0、readelf 恢复）并重建构建目录后，全量重跑才得 4729——首轮全量因测试暴露的两个问题（cli 期望输出未更新、仓内陈旧 build/ 误导 permission 套件）报 4719 通过 + 10 失败，修完期望输出并删陈旧 build/ 后重跑全绿。

### tts-demo：onInit status -1（手机侧无 TTS 引擎，非编译器 bug）

- 真机证据（用户 2026-12-03 23:17，tts-demo 新包 SHA `d7e00e9a…`，PID 4163）：.so 正常加载，cache 全 ok，四个 TTS 回调 native 全注册成功，`activity handle set`，全 log 无 VerifyError、无 FATAL；`$code$0` 执行，`new TextToSpeech` 构造完成，`nativeOnTtsInit` 回调触发，随后 event 14 分发、“语音合成就绪”，Activity 正常 resume。问题：`I TieDirect: tts init status -1`（TextToSpeech.ERROR = -1）。
- 定性：**手机侧原因**。依据：(1) 构造器跑完、onInit 正常回调，证明 Context（D-INT-56 改完的载体 Activity 实例）与监听器都合法——Context 坏会在构造器里 SIGSEGV（D-INT-56 原样），不会走到干净的 onInit(-1)；(2) status 由框架的 TTS 引擎服务绑定返回，运行时只是原样转发（`src/runtime/td_runtime.c:2153` 的 `td_log(0, "tts init status %d", status)`）；(3) 用户 2026-12-03 23:39 确认：设置 → 语言页语音一栏只有“语音输入 / Muse”，没有“文字转语音输出”入口，机上没有可用的 TTS 引擎——与 -1 对得上。
- 用户侧检查方法：`adb shell pm list packages | grep -i tts`（看装了哪些 TTS 引擎包）、`adb shell settings get secure tts_default_synth`（默认引擎）、`adb shell dumpsys texttospeech`（绑定的引擎与可用语音），或设置 → 系统 → 语言和输入法 → 文字转语音输出 → 首选引擎。
- 演示侧修复（提交 `3a42de9`，单独提交，非编译器 bug，无 D-INT 编号）：`语音合成就绪(状态)` 处理原先不看 `状态`，直接打印“语音合成就绪”并调 speak；-1 时仍报就绪是假就绪。现只在 `状态 == 0`（SUCCESS）时报就绪并朗读，否则打印“语音合成失败”，不调 speak。W12 清单 V10 负向路径已按两层更新（无引擎 → 语音合成失败；有引擎无语音数据 → 语音朗读失败 u1）。

### overlay-demo：addView 抛 RuntimeException（未授权，非编译器 bug；清单声明本就存在）

- 真机证据（用户 2026-12-03 23:17，overlay-demo 新包 SHA `35b114fe…`，PID 10404）：.so 正常加载，cache 全 ok，`nativeOnOverlayTouch` 注册成功，`activity handle set`，全 log 无 VerifyError、无 FATAL；`$code$0` 执行。问题（onCreate 期间）：`D WindowClient: Add to mViews: android.widget.TextView{...}` 随后 `D WindowClient: get RuntimeException`、`W VRI[TieDirectActivity]: add view failed and remove related objects`——`$code$0` 调 `WindowManager.addView` 加 TextView（悬浮窗）失败；之后 DecorView 正常加上、正常 resume，应用活着、悬浮窗没出来。log 里没有该异常的 message/stack。
- 定性：**手机侧未授权（权限侧），非编译器 bug、非窗口参数问题**。依据：(1) TYPE_APPLICATION_OVERLAY 必须持有 SYSTEM_ALERT_WINDOW 应用操作授权，未授予时 addView 抛 SecurityException（RuntimeException 子类）——与观测症状完全一致（addView 期间 RuntimeException、视图被移除、应用活着）；(2) 用户 2026-12-03 23:39 确认 overlay-demo 没有注册/申请“在其他应用的上层显示”权限；(3) 其他失败模式可排除：TextView 建成功、WindowManager 取成功、参数合法（宽高 -2、类型 2038、标志 8、格式 -3）、视图无父级、显示正常（DecorView 随后正常加上）。
- 关键核实（推翻 23:42 的“清单里根本没有注册”）：对交付包本身做 `aapt2 dump xmltree`——`stage3/overlay-demo.apk`（SHA-256 `35b114fe290f00eb0abf80506d878616003e41d40da37ba79b3e2219fcda62db`，84,650 字节，与用户所测包一致）清单里有 `<uses-permission android:name="android.permission.SYSTEM_ALERT_WINDOW" />`；演示源码 `examples/overlay-demo/src/main.t:19` 亦有 `@附加权限("android.permission.SYSTEM_ALERT_WINDOW")`。故清单声明层无缺口，不补声明、不占 D-INT 编号、不另提交。用户在设置里找不到入口的原因：SYSTEM_ALERT_WINDOW 的开关不在应用的常规“权限”列表页，在“特殊应用权限 / 在其他应用的上层显示”入口下。
- 用户侧后续步骤：装新包（本轮 overlay-demo 未变，SHA 仍是 `35b114fe…`）后去设置 → 应用 → 悬浮演示 → 在其他应用的上层显示 → 允许，再测悬浮窗；或 `adb shell appops set com.example.overlaydemo SYSTEM_ALERT_WINDOW allow` 直接授权。验证：`adb shell cmd appops get com.example.overlaydemo SYSTEM_ALERT_WINDOW` 应为 allow。
- 未做项：演示本身未加“主动跳设置页申请”（`Settings.canDrawOverlays` 检查 + 跳 `ACTION_MANAGE_OVERLAY_PERMISSION`）——W12 V10/V11 既定验收就是手动授予，且该能力是新框架功能、不是本次失败的成因；记为后续体验改善项，不在本轮做。W12 清单 V11 步骤 1 已按实测修正（未授权时 addView 抛 RuntimeException、视图被移除、应用不崩溃；原“不报错”说法与 log 不符）。
## D-INT-60：V12 链接失败——JNI 缓存槽每站点一个 .bss 节，节数超 65535 致 ELF 写坏

- 触发：V12 multidex 构造工程（200 类 × 350 @code 块 = 70,000 个 $code 调用点）构建 8 分 29 秒后在链接阶段失败：`PKG-431: 链接失败 (rc=1): ld.lld: error: /tmp/tiedirect-link-XXXXXX/obj0.o: invalid sh_type for string table section [index 9826]: expected SHT_STRTAB, but got SHT_NOBITS`。
- 根因（两层）：
  1. 后端给每个 JNI 缓存槽单独建一个 `.bss` 节（`.bss.__td_jni_class_<id>` / `.bss.__td_jni_method_<id>`，每调用点 2 节）。70,000 个 $code 调用点 → 约 140,000 个 .bss 节，全 .o 约 140,900 节。
  2. ELF 写出器（`src/backend-aarch64/elf_writer.cpp`）把 `e_shnum` 与 `e_shstrndx` 以 `uint16_t` 截断写出；节数超 65535 后截断值（此处 9826）指向 .bss 节而非 `.shstrtab`，lld 读到错位的节头表即拒收。算术核对：140,898 mod 65536 = 9826，与报错的 index 9826 一致。
  3. 中途曾试 `adrp_add_symbol`（按全局槽符号取址）替代节符号取址，链接又报 `relocation R_AARCH64_ADR_PREL_PG_HI21 cannot be used against symbol '__td_jni_method_10000'; recompile with -fPIC`——共享库里 ADRP 不能直接对可抢占的全局符号，须走 GOT；节符号是局部的，本来就没这个问题。故最终方案不改取址机制，只改布局。
- 修法（D-INT-60，单独提交）：全部缓存槽合进一个 `.bss` 节（`.bss.__td_jni_cache`），按 id 定址（class 槽 `id*16`、method 槽 `id*16+8`，见 `src/backend-aarch64/jni_calls.h` 的 `kJniCacheSection` / `jni_cache_class_offset` / `jni_cache_method_offset`），节大小 `16 * (max_id + 1)`（id 空间稀疏——CallCode id 自 10000 起——但 .bss 是 NOBITS，不占文件字节）。调用序列仍用 `adrp_add(节名, 偏移)`（节符号取址，-fPIC 合法），不走 `adrp_add_symbol`。改动：`src/backend-aarch64/aarch64_backend.cpp`（槽位发射）、`src/backend-aarch64/jni_calls.cpp`（5 处取址加偏移）、`src/backend-aarch64/jni_calls.h`（共享常量）。
- 套件：`tests/backend-aarch64/test_backend.cpp` 两处既有断言按新布局更新（$code 站点节检查、固定槽位节检查，改查合并节 + 符号偏移），`run_tests.py` 的节存在检查同步改；新增回归测试 `test_dint60_jni_cache_single_bss`（1000 个不同 $code 调用点：合并节唯一、大小 `16*11000`、总节数 < 500、无残留分槽节、首末槽偏移正确）；3 个 golden 文件再生（`expected/{symbols,sections,relocs}.txt`：节数 63→44，合并节 0xa0=160 字节，20 个分槽节符号消失、槽符号仍在且偏移正确，如 `__td_jni_class_0`=0、`__td_jni_method_0`=8、`__td_jni_class_9`=0x90）。
- 全量套件：4674 通过、0 失败（基线 4729；差额 -55 全在后端套件 C++ 单元 1011→956，外部 47 不变，其余 13 套件与 e2e 计数全同基线）。-55 已用混合实验对清（HEAD 测试文件 + 现版后端源码编出的二进制：854 次断言执行，832 过 + 22 败——22 败全是旧分槽节断言撞新布局，属预期）：后端布局改动 -157（逐符号循环少跑：vtable 测试每符号 2 断言 ×19 符号 = -38、stage2 接线每符号 1 断言 ×19 = -19；分槽节消失致每槽 5 个节属性断言跳过 ×20 槽 = -100），测试更新 +102（jni_null_mid +16、stage2 接线改查合并节 +25、新增 dint60 回归 11 + 2×25 节 = +61）；1011 - 157 + 102 = 956。无测试删除、无断言删除（只改 2 处旧断言），0 失败。HEAD 外部在 worktree 里 46 过 1 败是 disasm golden 嵌绝对路径的路径差，非真实失败；主树 47 全过。
- 验证：V15 actresult-demo 在新编译器下链接通过（旧版曾报上述 ADRP 错误），`actresultapp.apk` 83,796 字节 SHA-256 `7f568f9c…`；V12 multidex 工程重建（见 V12 一节）。
- 保留：ELF 写出器对超 65535 节的扩展编号（e_shnum=0 + SHN_XINDEX）仍未做——合并布局后节数恒 < 1000，永不触发；若将来某模块节数再超限，须另立项。单 .bss 节的 id 定址使 .bss 虚拟大小随最大 id 走（V12 约 1.28MB），属 NOBITS 虚拟占用，无文件字节代价。
- 附记（环境）：本轮中途 VM 重启清空 /tmp（构建目录、已建 APK、报告草稿、apt 工具链全失）；按 AGENTS.md 重装工具链（Java 21.0.13.1、aarch64-linux-gnu-gcc 13.3.0、readelf、qemu-aarch64 恢复，llvm-18 软链重建），`aster doctor` 13 ok / 0 warnings 后重建构建目录；V14/V15/V16 的 /tmp 成品包须用新编译器重打（源码在 stage3/ 下未失）。

## D-INT-63：multidex 分包后码元引用未按子表重映射（V12 自验项 49 失败）

- 触发：D-INT-60 修完后 V12 multidex 工程重建（约 7 分 55 秒）失败于新错误：`TD-D-114: DEX 自验失败（自验项 49：invoke/range 参数个数与 proto 不符 (D-INT-38))`，位置 `dex_emit.cpp:735`（发射器自验）。400 块单 dex 最小复现（`~/workspace/dint60/miniproj`，301,988 字节 APK，SHA `8f3bce47…`）通过，故问题在 multidex 切分或规模。
- 根因：`patch_carrier_refs` 只在 `build_carriers` 里对全集调一次（全表索引）；`emit_dex_files` 分包后每 dex 用自己的子表（按（类、名、proto）排序的保序子集，索引必然不同），码元里的引用不再重映射。W7 测试没拦住，因为 `make_class` 的方法体只有 `{0x000e}` return-void，无 invoke、无 fixup。同样受影响的还有 `<init>`（`fill_synthetic_methods` 与 `make_init`/`make_js_init` 手写全表索引）与模板方法（`build_forward_method`、`build_perm_method`、`build_activity_result_method`、`build_on_receive_method` 手写索引）；自验与独立校验只查参数个数与越界，不查方法身份，故错位可能静默通过，必须全修。
- 修法（D-INT-63，单独提交）：全部手写索引改为 `DexRefFixup`（符号化：类/名/proto）；`patch_carrier_refs` 去掉 `<init>` 跳过，并移到填体之后（填体函数改写占位 0 + fixup 后再统一回填）；`emit_dex_files` 分包循环里在缓存处理之后、`emit_dex_bytes` 之前，按子表再调一次 `patch_carrier_refs`（子表提到循环顶层，供指纹与再回填共用；缓存存的是全表索引的码元，写回后再重映射，`patch_carrier_refs` 可重入——只按 fixup 查表，不读当前码元值）。引用收集已完备（定义 + fixup + `build_ref_tables` 的隐含引用段），表里不缺项。改动：`src/backend-dex/carrier_templates.cpp` / `.h`（`make_init`/`make_js_init`/`build_forward_method`/`build_perm_method`/`build_activity_result_method`/`build_on_receive_method` 改 fixup + `patch_carrier_refs` 去跳过 + 填体后回填 + `patch_carrier_refs` 头文件声明）、`src/backend-dex/synth_classes.cpp` / `.h`（`fill_synthetic_methods` 改 fixup、去 `tables` 参数）、`src/backend-dex/dex_emit.cpp`（分包循环按子表再回填）。
- 修复过程中的错（须认）：第一遍给三个固定布局模板方法写的 fixup 偏移数错了一位（perm/result 的 native 引用写成 code[7]，实为 code[6]；onReceive 的 getAction 写成 code[4]、native 写成 code[8]，实为 code[3]、code[7]），把 invoke 的 unit2 码元覆写掉，致 dex 套件 31 败（`test_carrier_templates` 7、`test_ir_to_dalvik` 2、`test_resources` 22，发射器自验报参数个数不符）。以一个最小复现逐码元打印核对后按实际布局改回（perm/result：super 1、字段 4、native 6；onReceive：字段 1、getAction 3、native 7），其余 fixup 偏移均按 `code.size()` 动态取，本来就对。教训：固定布局的偏移须从码元初始化列表逐项数，不可凭印象写。
- 回归测试：`tests/dex/test_multidex.cpp` 新增 `test_dint63_multidex_invoke_refs`——调用点调一个 `(II)V` 共享方法（与其它 `()V` 方法描述符不同，错指即参数个数不符；方法体 const/4 v0,#1、const/4 v1,#2、invoke-static {v0,v1}、return-void，fixup offset 3）；先按全表回填再调 `emit_dex_files`，验 ≥2 dex、无错、每 dex 独立校验通过。未修时 invoke 持全表索引（70,001 截断为 uint16_t 得 4,465，指到某 `()V` 方法），自验项 49 或独立校验项 118 即报参数个数不符。
- 套件：dex 套件 **1776 通过、0 失败**（carrier_templates 370、dex_emit 784、dex_verify 166、ir_to_dalvik 101、multidex 316、resources 39）。单 dex 不变性已验：六包 `classes.dex` 逐字节一致（webview 5,020 字节、tts 2,736、overlay 2,640、permission 1,520、code-a 2,212、res-e2e 1,824），故 D-INT-63 不改变单 dex 输出，现有六包（D-INT-58 版）继续有效，无须重打替换，清单 SHA 不变。
- 验证：V12 重建成功（见 V12 一节）：`dex[1]: methods=65460/65536 fields=2/65536 classes=188`、`dex[2]: methods=4552/65536 fields=0/65536 classes=13`、`multidex: 2 dex files`，APK 34,581,058 字节 SHA-256 `1fd5b24e680bbde3e689f7ec7001e6e26514b6fda3596a2c82b9cf257adf3481`，三重验证全过（verify-apk PASS、apksigner 验过、aapt2 包名 `com.example.multidexapp`）。
- 附记（V12 口径偏差）：清单 V12 的构造方法写“数万个各不相同的结绳方法（每个方法即一个 DEX 方法引用）”——此说法不准确：普通结绳方法**不**进 DEX method_ids，只有 @code 相关物才进（@code 调用的框架方法、$code 合成方法定义、载体类方法、匿名类/桥接方法）。V12 实际构造是 200 类 × 350 @code 块 = 70,000 块，每块调 `android.graphics.Rect` 构造 + `width()`，方法引用总数 70,012（dex[1] 65,460 + dex[2] 4,552）。清单的判定（安装运行、无 `NoClassDefFoundError`、分包行、每 dex 计数 < 65,536）不受影响，不改判定。

## D-INT-59：创建完毕在 super.onCreate 内跑、早于 onCreate 覆写体，$code 读到空 WebView 字段抛 NPE 又被静默吞掉（webview-demo 黑屏，V8/V9 受阻）

- 触发：用户 2026-12-04 01:04 报 webview-demo（SHA `4059c4cb…`，D-INT-58 包）显示黑屏。证据 log `~/workspace/user/files/04_12-00-54-15_814_19_144c.log`（PID 12933，178 行）：.so 正常加载，WebView 工厂 156.0.8078.47 初始化完成，chromium 库加载成功，`js interface wrapped 桥接`，`资源 app_name 2130771968`，正常 resume，无 FATAL/VerifyError；但无 `网页加载完毕` / `网页加载失败` / `JS桥调用` 任一行，屏幕黑屏。清单 V8/V9 预期屏幕大标题 `你好TieDirect` 与 `你好 世界|普通方法不可达`。
- 根因（编译器 bug，两点）：（1）**生命周期时序**——载体 onCreate 先调 `super.onCreate`，而 `NativeActivity.onCreate` 内的 `loadNativeCode` 同步触发原生 `ANativeActivity_onCreate`，后者直接调创建完毕 handler；此时载体 onCreate 还没执行到 `new WebView` / `iput 网页`，故创建完毕里 $code$0 的 `iget 网页` 得 null，首个 `setWebViewClient` 即抛 NullPointerException。DEX 侧已用 dexdump 核对无误（载体 onCreate 先 `invoke-super NativeActivity.onCreate` 再 `new WebView` / `iput` / `setContentView`；$code$0 依次 `iget 网页`、`setWebViewClient`、`setWebChromeClient`、`getSettings().setJavaScriptEnabled(true)`、`addJavascriptInterface`、`loadUrl("data:text/html,...")`，接线都对；onPageFinished→`nativeOnPageFinished`、桥接.问候→`nativeJs_问候` 也都对）。（2）**异常被静默吞掉**——`emit_jni_call`（`src/backend-aarch64/jni_calls.cpp`）的 post-call 异常块只查 `ExceptionOccurred` → `ExceptionClear`，**不调 `ExceptionDescribe`**（与 D-INT-49 的 mid_fail 路径不同，后者会打原文），故 logcat 无任何痕迹；创建完毕正常返回，随后 onCreate 才建 WebView 并 setContentView——WebView 在、无内容、无客户端、无 loadUrl → 黑屏。
- 修法（D-INT-59，单独提交，两处）：（a）**创建完毕改到原生 onStart 回调分发**：`ANativeActivity_onCreate` 不再直调 handler，改把 `activity->callbacks->onStart`（ANativeActivityCallbacks 偏移 0，NDK `native_activity.h` 有载，框架的 `NativeActivity.onStart` 转发）接线到新生成函数 `td_on_start_dispatch_created`（指针表 `.data.rel.ro.tdinputcbs` 加第三项，偏移 16，ABS64 重定位指该函数；表由 16 字节扩为 24 字节）。该函数读 `.bss.__td_created_dispatched` 一次标志（8 字节，零初始化）：已分发即返回，否则置 1、经 `td_activity_handle()` 取实例（已由 wrapper 发布，空则跳过）、调 handler。onStart 在整个 onCreate 返回后才由框架调，故 onCreate 覆写体的字段写入先可见。wrapper 帧恒 16 字节（原只在 handler 有 `this` 时），`[sp, 8]` 存“已接线”标志：接线失败时（activity/callbacks 为空，如 qemu 桩）回退为在 wrapper 内直接调 dispatch 函数（其一次标志防重复分发），保证创建完毕仍恰好跑一次。（b）**异常不再静默**：`emit_jni_call` 的 post-call 异常块在 `ExceptionClear` 之前先调 `ExceptionDescribe`（与 D-INT-49 的 mid_fail 块同形态），以后 JNI 调用抛异常先在 logcat 打原文再清。设计文档未定创建完毕相对 onCreate 覆写的时序语义，本修法即定为“创建完毕在 onCreate 覆写体跑完之后（onStart 时）分发”。
- 套件与测试更新：`tests/backend-aarch64/test_backend.cpp`——指针表断言 16 字节/2 reloc → 24 字节/3 reloc（第三项偏移 16、符号 `td_on_start_dispatch_created`）；wrapper 断言不再直调 handler，改为调 `td_on_start_dispatch_created`（回退路径）；新增 dispatch 函数断言（调 `td_activity_handle` 再调 handler）与 `.bss.__td_created_dispatched` 断言（8 字节、STT_OBJECT、GLOBAL）；`tests/backend-aarch64/fake_jni_null_mid.c` 补 `td_activity_handle` 桩（返 NULL，永不被调）；黄金文件（symbols/sections/relocs/disasm/debugline）随合法输出变化重生成。后端套件 **in-process 989/0、external 47/0**；qemu 桩（activity==0）走回退路径，仍打印 `你好 TieDirect`；D-INT-49 空 mid 桩仍过（探针失败走 mid_fail，不经过 post-call 检查，Describe/Clear 计数仍为 1）。
- 重打与验证：六包 + 篡改包全部重打，三重验证全过（verify-apk PASS ×6、apksigner 通过、aapt2 包名正确；篡改包 verify-apk FAIL、apksigner DOES NOT VERIFY，v3 摘要不匹配，预期内），扩展扫查器六包 0 errors。新 SHA：webview `bdb2a947…`（91,245 字节）、tts `33c5d643…`（87,478）、overlay `c21d9514…`（85,042）、permission `bd873612…`（84,434）、code-a `c8b2d139…`（85,405）、res-e2e `f024f5f1…`（82,812）、tampered-v2 `85aeae57…`（91,245）。六包的 classes.dex 与 D-INT-58 版逐字节一致（5,020 / 2,736 / 2,640 / 1,520 / 2,212 / 1,824 字节，改动只在原生 .so）；APK 体积各涨约 400 字节（新 dispatch 函数 + .bss 标志 + 指针表第三项）。新 webview .so 已反汇编核对：`ANativeActivity_onCreate` 内 `str x13, [x12]`（onStart 接线）、`str x9, [sp, #8]`（已接线标志置 1）、结尾 `cbnz` 标志后回退调 `td_on_start_dispatch_created`；dispatch 函数内一次标志检查、`td_activity_handle`、空检查、调创建完毕 handler 全齐。D-INT-58 的六包 SHA 作废，见清单。
- 待真机验证：V8/V9（webview-demo 新包，预期屏幕大标题 + `网页加载完毕` / `JS桥调用` 行）仍由用户执行；本修法只保证时序与诊断，不保证 data: URL 在该机上一定加载（若仍黑屏，logcat 现应有异常原文可查）。
- 附记（环境）：本轮中途 VM 重启清空 /tmp 与 apt 工具链；已按 `~/AGENTS.md` 从本地 apt 缓存用 dpkg 恢复（binutils-aarch64、qemu-user、gcc-aarch64-linux-gnu、openjdk-21-jre-headless、llvm-18 + 软链），`aster doctor` 13 ok / 0 warnings；构建目录重建于 `/tmp/tiedirect-s2`。

## D-INT-61：发射器 outs_size 只计 operands，SynthNew 的 <init> invoke 漏算 receiver（code-a-demo $code$1 真机 VerifyError，V17 未过）

- 触发：用户口头称 V17“已过”，但 log `~/workspace/user/files/V17-___37_pybc.log`（code-a-demo，PID 23964，172 行）为准——`VerifyError: Verifier rejected class 示例.代码演示.代码演示$Code:...$code$1(...): [0x5] invalid argument count (2) exceeds outsSize (1)`，随后 `Rejecting re-init on previously-failed class`；演示只打印 `计数不对`（预期 `计数 11`），应用没崩但功能断。V17 只覆盖 @code A 的块 2（匿名 Runnable，捕获 `#计数` 1 个 int）：`Runnable r = new Runnable() { public void run() { #计数 = #计数 + 10;}}; r.run();`。
- 根因（编译器 bug，发射器 + 校验缺口两点）：（1）**发射器算错 outs_size**——`src/backend-dex/ir_to_dalvik.cpp` 的 `allocate_registers()` 对 `Call/CallVirtual/CallBinding/CallSuper/SynthNew` 五种一律取 `inst.operands.size()` 作 max_invoke_args。`SynthNew` 的 operands 是构造器实参（不含 receiver），而 `emit_synth_new` 发 `<init>` 调用时把 `inst.result`（新实例）当前置 receiver，实参是 `1 + operands.size()` 个。$code$1 的 SynthNew 只捕获 1 个 int，故只计 1，漏了 receiver，outs_size 应为 2、实为 1。同漏宽类型：outsSize 应为寄存器格数最大值（J/D 各占 2 格），旧代码按实参个数计；`/range` 路径按宽类型占 2 格填 invoke 区，故宽实参也会超区。（2）**校验缺口**——发射器自验（`dex_emit.cpp`）的 35c/3rc 检查（自验项 48/49）只核对实参个数与 proto 一致，不管 outs_size；独立校验器（`dex_verify.cpp`）的 35c/3rc 检查（项 118/120）同样只核对与 proto 一致，且 `outs` 在读出后被 `(void)outs` 丢掉。两道防线都没拦住，ART 在真机上才报。
- 修法（D-INT-61，单独提交，三处）：（a）**发射器**（`ir_to_dalvik.cpp`）：`allocate_registers()` 改按寄存器格数计（宽类型=2），`SynthNew` 再加 receiver 1 格；只增不减 outs_size，是安全的。（b）**发射器自验**（`dex_emit.cpp`）：35c 与 3rc 各加一处新断言 **自验项 65**——invoke 的实参个数不得超过方法 `outs_size`。（c）**独立校验器**（`dex_verify.cpp`）：去掉 `(void)outs`，35c 与 3rc 各加一处新断言 **校验项 139**——invoke 的实参个数不得超过方法 outs_size。
- 回归测试：`tests/dex/test_ir_to_dalvik.cpp` 新增 `test_dint61_synth_new_outs_size`——编一个 SynthNew（捕获 1 个 int）的方法，验 `outs_size == 2` 且发出的 `invoke-direct`（0x70）A 字段确为 2；`tests/dex/test_dex_verify.cpp` 新增 `test_dint61_outs_size_trap`——取合法 DEX，把某方法的 code_item 头 outs 字段（code_off+4）改小到 invoke 实参个数以下，断言校验项 139 抓住（另附正向对照）。`tests/dex/dex_test_reader.h` 补 `dextest::wr16`（原只有 `wr32`）。另：新自验项 65 抓出一个旧 fixture 漏写——`test_invoke_static_cross_class` 手写的 `call` 方法 invoke-static 带 1 个实参而 `outs_size` 默认 0，补 `outs_size = 1`（这正是该断言要抓的漏网形态，不是测试删除）。
- 验证：dex 套件 **1785/0**（基线 1776，+9 正好是新增断言数）；全量套件 **4725/0**（基线 4716，+9）。code-a-demo 重编后 dexdump 核对：`$code$1` 的 outs 已由 1 变 2，`invoke-direct {v4, v6}, ...$1.<init>:(I)V`（2 实参）不再超限。六包 + 篡改包重打，三重验证全过（verify-apk PASS ×6、apksigner 通过、aapt2 包名正确；篡改包 verify-apk FAIL、apksigner DOES NOT VERIFY，v3 摘要不匹配，预期内），扩展扫查器六包 0 errors。**只有 code-a-demo 变了**（DEX 仍为 2,212 字节，改动只在 `$code$1` 的 code_item 头 outs 字段与随之重算的 checksum/signature；APK 体积仍为 85,405 字节，SHA `c8b2d139…`→`16db42f4…`）；其余 5 个包的 classes.dex 与 D-INT-59 版逐字节一致（webview/tts/overlay/permission 无 SynthNew；res-e2e 的 APK SHA 变只因重建脚手架生成了新调试密钥，DEX 1,824 字节 SHA `2a44e8e5…` 与 D-INT-59 逐字节同）；tampered-v2 由未变的 webview-demo 派生，SHA `85aeae57…` 未变。D-INT-59 的 `c8b2d139…`（code-a）/`f024f5f1…`（res-e2e）作废，见清单。
- 待真机验证：V17（code-a-demo 新包，预期 logcat `计数 11` 且无 VerifyError）仍由用户执行；本修法只保证 outs_size 与校验，不保证 try-catch-finally 块 1 与 onCreate 覆写块 3 的真机行为（V17 一次覆盖三类形态，重测时三块都须看）。
## D-INT-62：V19 广播后 ANR——输入泵 `td_on_input` 的 NULL 事件分支 `continue` 是运行时唯一无界无进展循环（加固修法；确切自旋位置仍需 ANR trace 确认）

- 触发：用户 2026-12-04 01:31 报 permission-demo（D-INT-58 包，SHA `dd35917b…`）广播后 ANR：`ANR in com.example.permissiondemo ... Reason: Input dispatching timed out (... is not responding. Waited 8000ms for KeyEvent)`，ANR 窗口内应用占 CPU 97%（主线程 74%），随后 `Killing 16008: bg anr`。广播是按第 2 段一键命令发的（`adb shell "am start -n com.example.permissiondemo/.TieDirectActivity; sleep 3; am broadcast -a com.example.permissiondemo.PING"`），命令本身不发按键、同一命令第 2 段 V7 已过，ANR 不是测试操作造成的。用户 02:00 补充：广播那段 log 弄丢了，但分发是正常的、与重跑之前一致——广播分发本身算过，待查的只是广播后 ANR。重跑 log `~/workspace/user/files/V19___-___33_ljh7.log`（01:32:54，PID 30161）：权限 `假 真`（V4 不再询问路径）已过、BACK 退出已过（finished=true、接收器干净注销），但**重跑里广播根本没到**（无 `broadcast received` 行，应是用户手动只跑了启动+BACK，未发广播），故重跑不能作“广播后无 ANR”的证据；V7 重测须按清单新口径走“广播→返回键退出全程无 ANR”。
- 诊断（源码 + 反汇编逐段核对，广播全路径无自旋点）：（1）DEX 载体 `TieDirectReceiver.onReceive`：取 `mNativeHandle`、`Intent.getAction()`、调 `nativeOnBroadcast`、返回，无循环。（2）`td_on_broadcast`（`src/runtime/td_runtime.c`）：复制 action 串、按 action 查表（`td_receiver_lookup` 有界线性扫）、组 2 元包、打 `broadcast received`、调 `td_event_fire`，无循环。（3）`td_event_fire`：按 (handle, event_no) 有界线性扫找最新注册处理块、解包调之，无循环。（4）原生广播处理块（`.so` 反汇编，`__td_init` 注册事件 4→0x8c40）：取常量 `广播 `、`td_string_concat`、`td_print`、返回，直线码、无分支回跳。（5）`td_string_concat` / `td_string_from_cstr` / `td_jni_copy_string` / `td_print`：memcpy 与单次 `__android_log_print`，无循环。（6）输入泵 `td_on_input` 与第 2 段逐行同（W6 只加了按键/触摸分发），第 2 段 V7 同命令已过；清单无静态 receiver（只有动态注册），无重复递送。（7）`no handler for event 6` 是无害 warn：event 6 = 按键抬起（TD_EVENT_KEY_UP），permission-demo 未订阅；BACK DOWN 已由运行时消费并调 `ANativeActivity_finish`，BACK UP 再分发无订阅即丢弃，属设计行为（§1.2.2）。
- 根因候选（唯一无界无进展循环，加固修法）：运行时仅有的两个 `while` 里，字符串比较是有界的；**输入泵 drain 循环是唯一可能无进展自旋的点**——`while (AInputQueue_getEvent(queue, &ev) >= 0)` 内 `if (ev == NULL) continue;`：`continue` 不消耗任何事件、不调 `finishEvent`，只等 `getEvent` 变负值才退出。一旦 `getEvent` 返回 >= 0 但给出 NULL（NDK 契约称 >= 0 即有事件，*outEvent 应有效，故按契约不应触发；但个别实现或竞态下可能），即原地死循环，主线程空转、按键 8 秒无响应——与 V19 ANR 症状完全吻合。须诚实说明：**ANR trace（`/data/anr/anr_com.example.permissiondemo_16008_2026-12-04-01-31-34-984`）未拿到，无法确认主线程当时确在此分支自旋**；本修法是消除该唯一无界循环的加固，不是“已证实即根因”。若重测仍 ANR，须取 trace 文件的主线程栈再定。
- 修法（D-INT-62，单独提交，一处）：`td_on_input` 的 NULL 事件分支由 `continue` 改 `break`，并打 warn 日志（`input pump: getEvent returned NULL event, stop draining`），真机可查该分支是否触发过。`break` 后 looper 下次有输入再调本函数，残留事件仍在队列里、不丢（fd 仍可读，looper 会立即再调）。
- 回归测试：`tests/runtime/test_runtime.c` 在输入泵测试里加 NULL 事件案——脚本放 [NULL, back_down]，验 `td_on_input` 返回 1、`finishEvent` 次数为 0、back_down 本次不处理（以此证明 `break` 确实发生；旧代码 `continue` 会继续处理 back_down）。区分度已实测：临时把 `break` 改回 `continue`，测试即 `FAIL line 1478: g_finish_event_count == 0`；恢复后通过。运行时套件 **817/0**（基线 814，+3）。
- 验证：全量套件 **4728/0**（基线 4725，+3 正好是新增断言数）。六包 + 篡改包重打，三重验证全过（verify-apk PASS ×6、apksigner 通过、aapt2 包名正确；篡改包 verify-apk FAIL、apksigner DOES NOT VERIFY，v3 摘要不匹配，预期内），扩展扫查器六包 0 errors。**只改原生 `.so`**：六包的 classes.dex 与 D-INT-61 版逐字节一致（5,020 / 2,736 / 2,640 / 1,520 / 2,212 / 1,824；code-a 的 `$code$1` outs 仍为 2）；APK 体积各涨约 64–80 字节（新增 warn 日志串与分支码）。新 SHA：webview `81996c13…`（91,309 字节）、tts `9d5699f2…`（87,542）、overlay `7d2563a3…`（85,122）、permission `3a6b727b…`（84,498）、code-a `236bb442…`（85,485）、res-e2e `eba620d4…`（82,876）、tampered-v2 `541861d5…`（91,309）。D-INT-61 的 `bdb2a947…` / `33c5d643…` / `c21d9514…` / `bd873612…` / `16db42f4…` / `5898e48d…` / `85aeae57…` 作废，见清单。
- 待真机验证：V19（permission-demo 新包，按清单 V7 新口径“广播→返回键退出全程无 ANR”重测）仍由用户执行；若再 ANR，取 `/data/anr/` 下 trace 文件的主线程栈（该文件是定根因的确证，源码侧已无其它候选）。
## V18 订正：篡改包配方缺陷与“此机不可测，关闭”

- 旧配方失效：旧篡改包（SHA `b228c3b8…`）只翻了 v2 签名块 value 里一字节，APK 内容一个字节没动，v3 完好；Android 16 安装器走 v3 校验即通过，用户 2026-12-04 01:16 真机装上了——**装上即失败，不能判过**。新配方改翻 classes.dex 内容一字节（data_off 79344，flip_off 79444），新包 SHA `541861d5…`（91,309 字节，D-INT-62 重打版；`tamper_v2.py` 已改新配方）。
- 真机三路全放行：用户 01:46 用文件管理器装新包，文件管理器报红字“校验不通过”，但点了“直接安装”（文件管理器旁路，绕过系统验签）后装上了；启动即崩——ART 拒载 dex（`Bad checksum (3158c1f1, expected a9d4c1c2)`），`TieDirectActivity` 建不出来，篡改代码一行没跑。用户 01:54 用系统安装器装也成功，01:57 用 `adb install` 装 SHA 已确认的新包也成功——三路全放行，手机验签确定被禁用。用户 01:58 确认手机上有核心破解类模块，同意此项不用测了。
- 最终结论：清单与报告里 V18 记为“**此机不可测，关闭**（用户确认有核心破解类模块，系统验签被禁用；非编译器问题）”，不要记过、不要记未过，不再写“待换手机重测”。主机侧四项证据照旧列齐（apksigner 验不过 v3 摘要不匹配、verify-apk v2/v3 签名 FAIL、文件管理器红字“校验不通过”、ART 拒载 dex 启动即崩）。最终篡改包（`541861d5…`）已复验：`tiecc verify-apk` FAIL（v2/v3 签名 FAIL，另有 zip 结构与 dex 校验和 FAIL）、apksigner DOES NOT VERIFY（v3 摘要不匹配）；对照 webview-demo `verify-apk` PASS。另记：ART 的 dex 校验和是第二道防线（篡改 classes.dex 内容即触发，启动即崩），但它不是 V18 的判定标准；真机步骤须用 `adb install -r stage3/tampered-v2.apk`，不要用文件管理器点“直接安装”。

## D-INT-64~87 摘要（W12 真机轮次，逐轮一句话；完整经过见 `stage3/W12-TEST-INSTRUCTIONS.md` 与 `stage3/W12-CHECKLIST.md`）

本节只作登记，不展开——D-INT-64~87 的逐轮诊断、log 证据与重打记录在测试说明与清单里已有完整叙述，报告正文自 D-INT-88 起详写（V8/V9 收尾链）。D-INT-63 之前见上文各节。

| 轮次 | 提交 | 根因（一句话） | 结论 |
|---|---|---|---|
| D-INT-64 | `de63c6e` | 二次进入 ANR：进程级全局状态（`g_td_finished`、`__td_created_dispatched` 一次标志、receiver 挂第一实例 Context）未为新实例重建 | V19 真机确认修好（2026-12-04 12:03，BACK 干净退出 5 次、全程无 ANR） |
| D-INT-65 | `47e5290` | V17 计数：匿名 Runnable 拷值捕获，+10 落不到计数字段；改为 #引用点（字段）按包围实例引用 | 真机未生效（探针 2 仍 0），根因在 D-INT-74 |
| D-INT-66 | `1cd3ebc` | 原生活动字段读写走原生副本，与 DEX 载体不同步；改为走载体 | V15 选择器与 V17 计数统一修好 |
| D-INT-67 | `5cf300c` | 输入泵加 motion 真机探针，V16 触摸未分发定位 | 诊断探针 |
| D-INT-68 | `5687b1f` | webview-demo 加 WebView 可见性探针，V8/V9 黑屏定位 | 诊断探针 |
| D-INT-69 | `90d475f` | 运行时接管原生窗口并绘制首帧 | V16 触摸修好，已过 |
| D-INT-70 | `49f33a8` | WebView 设软件渲染层，V8/V9 黑屏绕过 GPU 合成路径 | 未见效，后被 D-INT-84 删掉 |
| D-INT-71 | `ec4a292` | V17 计数探针（try-catch-finally / Runnable / 结绳 +1 三步逐值打印） | 探针定性：块 2（Runnable 捕获/run）有问题 |
| D-INT-72 | `2f4e5c1` | TTS 在有引擎手机上仍 -1：清单缺 Android 11+ TTS 服务 `<queries>` 声明；`@附加能力("语音合成")` 打通 | V10 已过（有引擎手机 status 0、朗读完成、用户听到“你好”） |
| D-INT-73 | `4d63e47` | onNativeWindowRedrawNeeded 不再绘不透明黑首帧 | 未见效 |
| D-INT-74 | `8be11bd` | 匿名类 `__capref_0` 捕获字段的类型写成 DEX 里无 class_def 的结绳源码活动类，ART 校验 run() 时无法对未解析类型证 assignability，+10 落不到字段；改写为载体二进制名 | V17 真机确认修好（2026-12-04 15:04，`探针2 计数10` + `计数 11`） |
| D-INT-75 | `f3585ac` | 创建与 redraw 均不再绘不透明黑首帧，V8 黑屏决定性实验 | 黑帧无罪；“双渲染管线抢主窗口”分析不适用（无持续 native 渲染循环） |
| D-INT-76 | `8582371` | webview-demo 加 View 层级状态探针；对照样例证任何 View 都不显示 | 诊断探针 |
| D-INT-77 | `bdb94cf` | 窗口创建时打几何 + 格式诊断行 | gfxinfo 证 ViewRootImpl 0 帧、原生 surface 正常（红帧能呈现） |
| D-INT-78 | `31cad38`、`50888c8` | 窗口创建时设 RGBA_8888 + 恢复创建时首帧 | 格式已变 1，仍 0 帧——RGB_565 假设已死；V16 在新包上重验已过 |
| D-INT-79 | `e7f1bf3`、`9e92fff` | 探针④（帧回调/主线程回调）证 Looper 与 VSYNC 均正常；机制定性 + Activity 载体切换方案（见 `stage3/D-INT-79-ACTIVITY-CARRIER-PLAN.md`） | ④排除，断点在安卓原生窗口 ViewRootImpl 绘制步骤 |
| D-INT-80 | `4226e09`–`259e201`（9 提交） | 换 Activity 载体：载体种类贯通 + `--carrier activity\|native` 开关（默认 native）；DEX 载体 Activity 模式（父类 `android/app/Activity`；onCreate 包装 loadLibrary → `nativeOnActivityCreate(Activity)` → 用户体 `onCreate$td`；dispatchTouchEvent/dispatchKeyEvent 覆写）；Activity 载体运行时；后端 JNI 入口 + 链接根符号；清单去 `android.app.lib_name` | 用户 2026-12-04 19:36 点“换 Activity 载体”；换载体后绘制修好（帧数 21→71、Contexts: 1），断点移到 WebView 内容渲染 |
| D-INT-81 | `32acabf`、`3d54594` | dispatch 覆写寄存器错位：this 须是 v3（ins 首寄存器），结果用局部 v2 | 修好 |
| D-INT-82 | `de2f8a3`、`7417f3b` | 包装体必先调一次 super（有用户体时也不省）；`259e201` 的注释前提是错的 | 修好 |
| D-INT-83 | `9bd8fc1`、`2342bce` | Activity 载体下应用类加载与 JS 桥包装走 `td_activity_jobject()` 双路径（ANativeActivity\* 恒 NULL） | 修好 |
| D-INT-84 | `77bdb4b`、`7a2d32c` | 去掉 WebView 软件渲染层 + 加绘制状态探针（层类型/内容高） | 帧数 71、内容高读数为零（后被 D-INT-89 订正为反了的读数，实际非零） |
| D-INT-85 | `82c9845`、`4fb1dac`、`0e97cd7` | DOM 真空诊断探针（问候返回值 + 报告方法）；e2e 的 dex_strings helper 误把 utf16_size 当字节数截中文标识亦已修 | 探针证实 DOM 有内容（`JS桥报告 你好 世界\|普通方法不可达`） |
| D-INT-86 | `57c48b6`、`09680cd` | ≥2 个 @JavascriptInterface 方法时注解段交错排布（dexdump 报 List too large）；修为三段连续排布 + 校验器连续走段断言 | 修好；D-INT-84 包只有 1 个标注方法故不受影响，不是白屏根源 |
| D-INT-87 | `1540c1b`、`e3554d2`、`ff0fd23` | WebView 布局/绘制诊断探针（JS 度量 + 延时内容高 + 静态对照页） | 布局跑了（JS 度量 811/827/827、静态页内容高非零）；用户发现内容被标题栏盖住（静态页截图左上角半行 `static`） |

## D-INT-88：清单 theme 以 TYPE_STRING 写出被系统忽略 + 屏上位置探针

- 触发：D-INT-87 真机——布局跑了，但内容被标题栏盖住（静态页截图左上角露出半行 `static`）。标题栏从何而来，是本轮要查的。
- 根因（清单编码）：清单 `theme` 以 TYPE_STRING（0x03）写出，系统 `getResourceId` 忽略并回退默认主题（带标题栏）；修为 TYPE_REFERENCE（0x01），值 `0x01030007`（`Theme.NoTitleBar.Fullscreen`，application 级，activity 继承）。AXML 属性类型规则：主题引用须发 TYPE_REFERENCE，TYPE_STRING 写出的主题会被系统忽略。
- 探针（`ecbc9b3`）：`getLocationOnScreen` + 高满屏——JS 页与静态页均读 WebView 的屏上 Y 与高。D-INT-88 pivot：Y 零 + 高满屏 + 标题栏在 = 标题栏在 DecorView 外（ROM 绘制），该 pivot 后被 D-INT-93 的调查证实成立。
- 真机回归（`7ad495e`）：theme 修完的新包（SHA `23093d9a…`）页面不加载——log 断在 `WebView 设置完毕`，无 `网页加载完毕` / `JS桥调用`。**这不是 theme 修法本身错了**（theme 修法后被 D-INT-93 证实已生效）；加载回归的根因在 D-INT-92（DEX 发射器 NewArray 发错类型，$Code 类被 ART 拒掉，页面从未加载）。D-INT-88 当时把“theme 未生效”当作标题栏的定性，该定性在 D-INT-93 被推翻，见下。
- 提交：`5ca5276`（清单 theme 发 TYPE_REFERENCE，框架样式 id 表，aapt2 同款）、`ec840af`（manifest 回归测试：theme 引用/回退/往返，+11 断言）、`ecbc9b3`（webview-demo 屏上位置探针 + e2e 断言）。

## D-INT-89：@code 比较全取反 + $code$0 存活探针

- 触发：D-INT-88 回归——页面不加载。查加载链时发现探针读数自相矛盾：D-INT-87 `$3.run` 的 `ch2==0` 与 D-INT-88 `$code$1` 的 `sy==0` / `vh==dh` 在真机上读数全反。
- 根因（编译器真 bug，两后端同款）：`emit_compare` 先写 `const/4 dest,0`、条件成立跳过 `const/4 dest,1`，比较结果取反（Eq 得 !=、Ne 得 ==，余类同）；`emit_cmp_compare` 同款。修法（`4f700f5`）：先写 1、条件成立跳过写 0。回归测试 `test_dint89_compare_polarity`。
- 读数订正：D-INT-87 的“延时内容高为零”与 D-INT-84 的“内容高为零”都是反了的读数，实际非零——布局早已跑通，断点不在布局。`$code$0` 无比较，不影响 loadUrl 路径，故比较取反不是 D-INT-88 加载回归的根因。
- 存活探针：`$code$0` 存活探针证 `$code$0` 没跑——加载回归的线索指向“$code 方法根本没执行”，D-INT-90 接手。
- 存疑声明：D-INT-89 称“`$code$0` 与 D-INT-87 包逐字节同”与标记 iput 的存在矛盾，该说法存疑，勿再引用。
- 测试说明：`bc7f716`（新包 SHA `166874a2…`）。

## D-INT-90：CallCode 失败日志 + wrap 位置订正

- 背景：D-INT-89 的存活探针证 `$code$0` 没跑，但 log 里有 `js interface wrapped 桥接`——表面矛盾。订正：“矛盾”前提作废——wrap 在 CallCode 之前（wrap 在原生事件处理器的调用点，不在 `$code$0` 里面），wrap 出现不等于 `$code$0` 跑了。
- 根因线索（日志盲区）：CallCode 失败只经 ART ExceptionDescribe 打印（非 TieDirect 标签，过滤 log 看不见）；`$code` 的 JNI 调用在懒加载持有类失败时按 fail 路径“跳过调用、返回零值”，会静默吞掉整个 `$code` 方法。
- 修法（`ae6748d`）：`td_log_code_call_fail`——CallCode 失败时打 TieDirect 标签日志。测试说明 `3026887`（诊断包 SHA `e953e859…`）。
- 真机命中分支 (a)（`940ea8f`）：GetStaticMethodID 返回 NULL。`$code$0` 存在于 DEX 中，但查方法时须先校验其持有类——持有类已被 ART 拒掉，校验失败即返回 NULL。为什么持有类被拒，D-INT-91 接手。
- 当时定性（已推翻）：本轮把标题栏定性为“theme 未生效”；D-INT-93 推翻了它（theme 已生效，标题栏是系统画的窗口装饰）。

## D-INT-91：异常文本诊断 + 附带发现 getName 查法错误

- 真机结果（2026-12-05 17:23）：根因已定——DEX 发射器 NewArray 发错类型。异常原文：`java.lang.VerifyError: Verifier rejected class 示例.网页演示.网页演示$Code: void ...$Code.$code$1(...): [0xFFFFFFFF] can't new-array class 'I' (not an array)`。演示源码 `int[] loc = new int[2]`（D-INT-88 getLocationOnScreen 探针），DEX 却发 `new-array v1, v0, I`（元素类型，应发数组类型 `[I`）；ART 拒掉整个 `$Code` 类，GetStaticMethodID 为 `$code$0` 查方法时须先校验该类即失败返回 NULL，CallCode 静默跳过，页面从未加载。D-INT-90 命中的分支 (a) 至此闭环。
- 修法（`5f9b8cd`）：`td_log_code_call_exception`——CallCode 失败时把待决异常的类名 + 消息以 TieDirect 标签打出来（先 Describe 打原文、再 clear、再取类名/消息；D-INT-90 的诊断包只打了“失败”，没打“为什么失败”，本轮补上）。查法正确性已在注释里写明，勿照抄 `td_jni_exception_code` 的旧模式（见下）。
- 附带发现（未修，另立项）：`td_jni_exception_code`（`src/runtime/td_runtime.c:1085-1089`）的 getName 查法是错的——在异常类自身（`clazz`，即 `GetObjectClass(exc)`）上查 `getName`，且在异常对象（`exc`）上调用；`getName` 是 `java/lang/Class` 的方法，应在 `java/lang/Class` 的类对象（`GetObjectClass(clazz)`）上查、在类对象（`clazz`）上调用。异常类及其超类（Throwable、Object）都不声明 `getName`，ART 严格查找下恒失败。故 `@异常映射` 的类名决议恒失败、恒回通用码 1。主机 fake JNI 对任意名字都返回 id，验不出 ART 的严格查找。改它会改变异常码映射行为，须另立 D-INT 并经用户知晓后修，不在本轮动。
- 测试说明：`940ea8f`（诊断包 SHA `ae1b9510…`）。

## D-INT-92：DEX 发射器 NewArray 发错类型（加载回归的根因）

- 根因（编译器 bug）：`src/backend-dex/ir_to_dalvik.cpp` 的 NewArray 分支取元素类型描述符（`I`）作类型索引，应发数组类型本身的描述符（`[I`）。ART 校验器拒非数组类型，拒掉整个 `$Code` 类——D-INT-91 的 VerifyError 即此。主机侧 codegen 全对（NewArray 的发射逻辑在主机自验里按元素类型核对，无人按“须为数组类型”断言），只有 ART 的严格校验能撞出来，又是“检查与发射器共用同一张假设”的同类缺口（D-INT-30/36/48/50/52/57 一脉）。
- 修法（`a5a5752`）：NewArray 分支直接取结果类型本身的描述符（结果类型必为数组类型，`ir_verify` 已核）；元素为空时退化为 `[Ljava/lang/Object;`。校验器补 140 断言（TD-D-115：new-array 的类型索引须为数组类型）。
- 真机确认修好加载（2026-12-05 18:31）：`探针 代码已跑` + `探针 加载已调`、进度 10→100、`JS桥调用 问候 世界`、`JS桥返回 你好 世界`、`JS桥报告 你好 世界|普通方法不可达`、`网页加载完毕`、度量 811/827/827、静态页内容高非零/延时非零，无 `code call $code$0 failed`、无 VerifyError；截图 `static` 字已画出；gfxinfo 帧数 36、AHardwareBuffer 1216x704 已回来。
- 只剩标题栏：标题栏仍在、`static` 上半被切；探针（极性已正，D-INT-89 修完后）JS 页与静态页均为 `屏上Y零`（WebView Y=0）+ `高满屏`；状态栏仍可见。标题栏问题 D-INT-93 接手。
- 包与套件：新包 116,005 字节 SHA `da9f338e…`（测试说明 `168c25d`）；全量套件 5359/5359（D-INT-92 时）。

## D-INT-93：标题栏调查——theme 已生效，标题栏是系统画的窗口装饰（caption bar）

- 结论（2026-12-05 18:39）：**theme 已生效，标题栏是系统画的窗口装饰（caption bar）**。D-INT-90 的“theme 未生效”定性已推翻；D-INT-88 的 pivot（Y 零 + 高满屏 + 标题栏在 = ROM 绘制）成立。
- 证据（四点）：（1）探针 Y=0 + 高满屏证 DecorView 里无标题栏（`windowNoTitle` 与 `windowFullscreen` 均生效）；（2）清单 theme TYPE_REFERENCE 0x01030007（application 级，activity 继承）；（3）代码未改窗口 flags；resources.arsc 不需要（框架主题由系统框架资源解析）。（4）状态栏可见是 Android 15+ 强制全面屏（targetSdk 35，内容画在状态栏之后、状态栏透明覆盖，FLAG_FULLSCREEN 对 targetSdk 35 已不隐藏状态栏；官方文档亦列 caption bar 为系统栏之一，内容无 insets 即画在其后）。标题栏显示组件类名而非 label，亦佐证非主题标题栏。
- 唯一未完全证实：窗口是否确处自由窗口/桌面模式（须 `dumpsys window windows`）。
- 备用方案（当时未实施，等用户点头）：A（内容按 WindowInsets 留顶部内边距）；B（WindowInsetsController 藏系统栏）藏不掉标题栏、C（退出强制全面屏）去不掉标题栏、D（`resizeableActivity=false` 退出自由窗口）前提未证实且手段粗暴，单用均不能过 V8/V9。
- 用户 2026-12-05 18:41 选先做 E（`dumpsys window windows` 确认窗口模式）再定。E 结果（2026-12-05 18:42，用户回传 `dumpsys-window_117_9cn9.txt`，已逐份核过）：窗口模式是 `mWindowingMode=fullscreen`，不是自由窗口/桌面模式——D（`resizeableActivity=false` 退出自由窗口）已死（本就全屏，无自由窗口可退）；全文件无 freeform/desktop/DecorCaption 字样；可见窗口仅 4 个（两手势桩 + StatusBar + 本应用窗口），无标题栏独立窗口；本窗口 `mSystemDecorRect=[0,0][0,0]`、帧满屏、`EDGE_TO_EDGE_ENFORCED` 已置位、`mZteImeFits=false`（ZTE ROM）。标题栏不是独立窗口、也不在 DecorView 里，是系统/ROM 画在全屏窗口之上的覆盖装饰，应用侧去不掉。**只剩 A（内容按 WindowInsets 留顶部内边距）能过 V8/V9**，用户 2026-12-05 18:44 已批 A。
- 测试说明：`5c8d1b4`（D-INT-92 加载已修好 + D-INT-93 标题栏调查结论）。

## D-INT-94：备用方案 A——WebView 按 WindowInsets 留顶部内边距 + 四个编译器缺口

- 实施（`60b3ba6`）：创建完毕里给 WebView 挂 `OnApplyWindowInsetsListener`，`onApplyWindowInsets` 读 `statusBars | captionBar` 的 `.top`，`setTranslationY((float) top)` 下移；运行时读 insets、不写死像素高度，标题栏消失即回 0、不留空隙；insets 变化重算。选 `setTranslationY` 不用 `setPadding`（padding 不移动 View，`getLocationOnScreen` 仍读 Y=0）。
- 顺带补四个编译器缺口（均属 @code 子集实施缺口，设计 §3.2 已列位运算在子集内，实施时漏了整数位运算形态；其余三处是子集边界外的实现补齐）：（1）整数位运算 `|`/`&`/`^`（新 IR op BitAnd/BitOr，两后端支持 or-int/or-long/and-int/and-long 与 AND/ORR）；（2）点号拼写嵌套类静态调用（类名链逐段试 `$`）；（3）静态调用不再求值接收者；（4）绑定类公开字段读走 IR 校验绑定表回退（`Insets.top`）。L10a 旧口径修订：点号嵌套类名现可解析，与 `$` 形等价（旧 TD-F-301 负向测试改为正向断言）。
- 真机确认 V8/V9 已过（2026-12-05 20:28，安卓窗口主包 SHA `292bbb28…`，116,829 字节）：JS 页 `你好 世界|普通方法不可达` 完整可见、静态页 `静态对照` + `static` 完整可见，标题栏仍在但不再盖字；log 里 JS 页与静态页均为 `探针 屏上Y非零`（WebView 已按 insets 下移），其余行不变，无 `code call $code$0 failed`、无 VerifyError；gfxinfo 帧数 37、AHardwareBuffer 1216x704 在。
- 安卓原生窗口复测（2026-12-05 20:31，同批包 SHA `b71895a5…`，115,565 字节）：仍不能渲染——页面已加载、JS 桥已调通、探针全“好”（含 `屏上Y非零`，insets 监听器在原生窗口下也生效），但 ViewRootImpl 仍 0 帧（50th 4950ms 哨兵值、Contexts: 0、GPU 内存 0、AHardwareBuffer 缺失）、截图全黑。D-INT-79 以来的原生窗口 View 不渲染问题未变，D-INT-94 的 insets 修复不影响它（那是 ViewRootImpl 绘制问题，不是布局问题）。未修，见已知遗留。
- 附带未修缺口（D-INT-94 发现，记入已知遗留）：静态字段访问仍不在 @code 子集内（`TextToSpeech.QUEUE_FLUSH` 形态）；`Desugar::resolve_java_class` 与 `Sema::resolve_java_type_name` 的 `$` 试解重复；`ir_verify.cpp::ir_type_from_descriptor` 与 `IrBuilder` 版映射重复；`try_resolve_java_class_chain` 首段守卫未查包围作用域的字段/全局。
- 全量套件 5368/5368（基线 5359，+9 全是 IR 新断言，零删减）。测试说明 `cbe9df1`（两包 SHA `292bbb28` 安卓窗口与 `b71895a5` 安卓原生窗口）+ `ce0e94e`（V8/V9 已过）。

## W12 真机验证总述（V8–V19 全部通过，2026-12-05 20:28）

| # | 项 | 真机结论 | 关键修法 |
|---|---|---|---|
| V8 | WebView 加载 | **已过**（2026-12-05 20:28，D-INT-94 安卓窗口包 SHA `292bbb28…`：静态页 `静态对照` + `static` 完整可见，标题栏不再盖字；`探针 屏上Y非零`；gfxinfo 帧数 37） | D-INT-92（new-array 根因）+ D-INT-94（insets 方案 A） |
| V9 | JS 桥 | **已过**（同次启动：`JS桥调用 问候 世界`、`JS桥返回 你好 世界`、`JS桥报告 你好 世界\|普通方法不可达`，屏幕有 `你好 世界` 与 `普通方法不可达`，无崩溃） | 同上 |
| V10 | TTS | **已过**（有引擎手机上 status 0、朗读完成、用户听到“你好”） | D-INT-72（清单缺 `<queries>`） |
| V11 | 悬浮窗 | **已过**（显示 + 触摸全过） | — |
| V12 | multidex | **已过** | D-INT-60/63 |
| V13 | 资源 | **已过** | — |
| V14 | 静态 receiver | **已过**（前台部分；冷启动仍是已知缺口，须另立冷启动设计） | — |
| V15 | 启动活动并等待返回 | **已过**（两条路全过） | D-INT-66 |
| V16 | 按键/触摸分发 | **已过**（D-INT-78 新包已重验） | D-INT-69（触摸） |
| V17 | @code A | **已过**（`探针1 计数0`、`探针2 计数10`、`计数 11` 全对） | D-INT-74 |
| V18 | v2/v3 验签 | **此机不可测，关闭**（手机有核心破解类模块，系统验签被禁用；签名确实是坏的，apksigner/verify-apk 均验不过；不记过、不记未过） | — |
| V19 | 回归 | **已过**（V3/V4/V6/V7 全过；二次进入后新实例重注册 receiver、重跑创建完毕、BACK 干净退出 5 次、全程无 ANR） | D-INT-64 |

- 最终包（SHA 已核对，`stage3/` 磁盘文件除 webview-demo 外均与下表一致；webview-demo 的 D-INT-94 最终版在 `~/workspace/dint94/webview-demo-dint94-292bbb28.apk`，`stage3/webview-demo.apk` 仍是 D-INT-92 版 SHA `da9f338e…`，未更新——APK 不入库，合入后以 main 上重打为准，见合入记录）：webview-demo 安卓窗口 116,829 字节 SHA `292bbb28…`、安卓原生窗口复测 115,565 字节 SHA `b71895a5…`；keytouch-demo 88,557 字节 SHA `2d8b617a…`；tts-demo 93,342 字节 SHA `bb7abe63…`；code-a-demo 93,005 字节 SHA `81364770…`；overlay-demo 85,122 字节 SHA `7d2563a3…`；permission-demo 88,706 字节 SHA `eca7f0d9…`；actresult-demo 88,588 字节 SHA `49b66126…`；multidex-demo 34,581,058 字节 SHA `1fd5b24e…`；recvapp 82,715 字节 SHA `16364768…`；res-e2e 82,876 字节 SHA `eba620d4…`；tampered-v2 91,309 字节 SHA `541861d5…`。
- 全量套件 **5368/5368**（D-INT-94 时基线，见 `~/workspace/dint94-runall3.log`）。
- 命名（用户 2026-12-05 18:58 定，跟结绳一样；用户已获结绳作者授权，无侵权问题）：NativeActivity 以后叫**安卓原生窗口**，Activity 叫**安卓窗口**。此后文档一律用这两个名字（代码标识符 `NativeActivity` / `ANativeActivity` / `--carrier native|activity` 不变）。
- debug 标识（用户 2026-12-05 18:58 定，待做）：debug 构建（`debug_build=true`，编译期定义 `调试版`/`正式版`，默认 debug）时，应用界面右上角须加 `debug` 标识，像 AsterUI 的 DEBUG 标识那样。**不在 W13 范围，之后再做**。
- 第 4 阶段待改（用户 2026-12-05 20:38 定）：`@指代类` 的类路径分隔符从 `/` 改为 `.`（如 `@指代类("android/webkit/WebView")` 改为 `@指代类("android.webkit.WebView")`），`/` 不适合。下一阶段一起改，不进 W13。
- 用户 2026-12-05 20:34 已批合入主线（W13）。下一步：文档订正提交 → 合并提交 → 合入记录（main 上全量复验 + APK 逐字节比对）。

## 已知遗留（第 3 段终态，W13 之后；按优先级）

- **安卓原生窗口 View 仍不渲染**（D-INT-79 以来，未修）：2026-12-05 20:31 复测确认（同批包 SHA `b71895a5…`）——页面已加载、JS 桥已调通、探针全“好”（含 `屏上Y非零`，insets 监听器在原生窗口下也生效），但 ViewRootImpl 仍 0 帧（50th 4950ms 哨兵值、Contexts: 0、GPU 内存 0、AHardwareBuffer 缺失）、截图全黑。D-INT-94 的 insets 修复不影响它（那是 ViewRootImpl 绘制问题，不是布局问题）。第 3 段靠换 Activity 载体（安卓窗口）绕过去了，原生窗口的渲染问题本身未立项修。
- **debug 标识待做**（用户 2026-12-05 18:58 定）：见上节，W13 之后立项。
- **`td_jni_exception_code` 的 getName 查法错误**（D-INT-91 附带发现，未修）：`@异常映射` 的类名决议恒失败、恒回通用码 1。改它会改变异常码映射行为，须另立 D-INT 并经用户知晓后修。
- **D-INT-94 附带四处缺口**（未修）：静态字段访问仍不在 @code 子集内（`TextToSpeech.QUEUE_FLUSH` 形态）；`Desugar::resolve_java_class` 与 `Sema::resolve_java_type_name` 的 `$` 试解重复；`ir_verify.cpp::ir_type_from_descriptor` 与 `IrBuilder` 版映射重复；`try_resolve_java_class_chain` 首段守卫未查包围作用域的字段/全局。
- **V14 冷启动静态广播投递**须另立设计（前台部分已过，冷启动仍是已知缺口）。
- **W7 恰 65,536 引用的单 dex 发射未进套件**。
- **icon 仍是字符串**（无 resources.arsc/mipmap 资源 ID，启动器图标缺失）；应用样式 `@style/...` 作 theme 时仍以字符串写出（须另立资源表设计）。
- **第 4 阶段待改**：`@指代类` 分隔符 `/` → `.`（用户 2026-12-05 20:38 定）。
- **D-INT-89 存疑说法**：称“`$code$0` 与 D-INT-87 包逐字节同”与标记 iput 的存在矛盾，该说法存疑，勿再引用。
- **@code 既有限制汇总**（W10 已记，终态仍在）：方法决议只查接收者本类方法、不走超类链（绕法：显式转型到超类）；CodeCall 接收者须为 #ref（绕法：先存 Java 局部变量）；方法调用结果直接赋给 `#字段` 会坏构建（TD-I-102，绕法：先存 Java 局部再赋值，布尔用 `if (局部)` 转 1/0）；`#this` 方法调用只在生命周期覆写里决议（事件 @code 里 `#this.setContentView` / `#this.getWindow()` 报 TD-I-102，DecorView 须经 `vw.getRootView()` 取；`准备界面()` 绕法即由此而来）；整数字面量作长整形实参须写 `5000L`（写 `5000` 报 TD-I-103）。`准备界面()` 经反汇编证实为空壳 no-op、非根因；长期干净修法是让 #this 在事件 @code 里也能决议、演示删掉 `准备界面()`（编译器改进项，非白屏修复）。

## 合入记录：stage3-code-dex-resources → main（用户 2026-12-05 20:34 点确认）

- 合并提交：`04631fa`（`merge stage3-code-dex-resources: 第 3 阶段 @code 完整版 + DEX 扩展 + multidex + 资源/R 管线（真机 V8–V19 全部通过，V18 此机不可测已关闭，全量 5368/5368）`，--no-ff 合并提交；分支 `stage3-code-dex-resources` 保留未删，与 stage0-probes/stage1-frontend-ir/stage2-dex-permissions 同例）。main 原为 `7234f07`（第 2 阶段合入点）。合并无冲突（main 自 `7234f07` 后无新提交）。
- 合入前文档订正：`66e7f90`（W13 文档订正——D-INT-88/89/90/91/92/93/94 结论进报告 + 设计稿附录 D + DECISIONS.md P3 已定列补齐与 W13 新增决策 + 清单与测试说明 W12 最终结论）。
- 合入后验证（main 上，2026-12-05）：重建通过（`tiecc 0.0.1-dev (IR v1, 04631fa)`，构建目录 `/tmp/tiedirect-s2`，VM 重启后重建）；全量套件 **5368/5368**，0 失败，0 跳过（native 1093、binding 164、cli 104、dex 2063、hir 48、ir 181、lexer 7、manifest 163、packaging 259、parser 9、permission 5、runtime 1074、sema 197、e2e 1；日志 `~/workspace/w13-runall-main.log`），与合入前基线（D-INT-94 时 5368/5368，`~/workspace/dint94-runall3.log`）一致，只涨不掉。
- 合入后 webview-demo APK（main 上重打，`--carrier activity`）：**116,829 字节**，SHA-256 `292bbb28ac3dd8fe2056af92f74addbc7043ef8cc58a108f889f5c4a134f2dcf`——与合入前最终包（D-INT-94，`~/workspace/dint94/webview-demo-dint94-292bbb28.apk`）逐字节一致（合并提交本身无冲突消解改动，main 的代码树与分支尖端一致；调试密钥复用项目 `examples/webview-demo/.tie/debug.keystore`，故重打逐字节一致）。三重验证全过：tiecc verify-apk PASS；apksigner Verifies（v2 ✓、v3 ✓，v1 false 为自研签名既有形态）；aapt2 属性全对（package `com.example.webviewdemo`、minSdk=26、targetSdk=35、INTERNET、hasCode=true、versionCode=1、versionName=1.0）。
- 真机结论：V8–V19 已在合入前最终包上全过（见 W12 真机验证总述一节；V18 此机不可测已关闭）；合入后未再真机重验（合入不改代码行为）。安卓原生窗口复测包（SHA `b71895a5…`）仍不能渲染，未修，见已知遗留。
- 推送（Git Data API 的 gh_push.py，2026-12-05）：stage3-code-dex-resources 推 `cbe9df1`、`ce0e94e`、`66e7f90`（自远端 `60b3ba6` 起）；main 推合并提交 `04631fa`（自远端 `7234f07` 起）。推完用 gh_api.py 独立核对：远端 main `04631fa88f718ff7468f811961dd6b98afc8e0d8`、远端 stage3-code-dex-resources `66e7f906ba8502362ed4085c8a4cd2e03c046fe8`，与本地一致。
- 附记：`tests/backend-aarch64/.build/harness` 与 `test_backend` 两个二进制在仓内已被跟踪（自第 1 阶段起），套件每次跑都会改动它们；合入后全量复验跑完已用 `git checkout` 恢复为合并提交版本、`harness_jni_null_mid` 已删（未入库）；本次合入把分支上的版本带进 main，属既有状态，未新增入库的构建产物（APK 与调试密钥仍不入库）。
