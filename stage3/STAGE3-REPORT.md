# 第 3 阶段报告（@code 完整版 + DEX 扩展 + multidex + 资源/R 管线）

> 状态：设计已提交（`3803eab`），分支 `stage3-code-dex-resources`。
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
