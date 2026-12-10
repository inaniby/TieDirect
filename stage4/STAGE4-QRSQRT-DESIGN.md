# 第 4 阶段设计：原生 .t 的 Q_rsqrt——位移与位重解释

> **状态**：设计稿，待用户拍板。**实现未开始**。
> 用户 2026-12-10 在“位移操作”边聊提的新任务：让原生 .t 也能像 Aster 那样写
> Q_rsqrt（纯 .t，不用 @code）。按老规矩：先出设计稿 + 决策清单拿给用户批，批了再实施。
> 分支 `qrsqrt-design`（从 main `9c17c51` 建；任务派发时 main 尖为 `6c35370`，建分支时
> batch2+bridge2 合入已落地、main 已到 `9c17c51`，故以当前 main 为基底；合入中的
> batch2+bridge2 未碰、main 未改）；版本号仍是 `0.0.1-dev`。
> 结构仿第 4 阶段 D-75 设计稿（`stage4/STAGE4-D75-DESIGN.md`）：§0 背景与范围、§1 目标、
> §2 本次新定事项、§3 缺口精确机制、§4 候选方案比较、§5 约束与不变量、§6 推荐方案、
> §7 语义细则、§8 演示与验证、§9 主机套件、§10 工作分解、§11 验收、§12 风险、附录。
> 待拍板清单见 `stage4/QRSQRT-DECISIONS.md`（S4-Q-1–S4-Q-7），开工前由用户点选。

---

## §0 背景与范围

### 0.1 一句话方向

Q_rsqrt（快速开方倒数，Quake III 的 `0x5f3759df` 魔数算法）是“低层位操作”
的最小完整用例：它只用两样东西——整数移位（`>>`）与浮点/整数位重解释
（union 或 bitcast）。Aster 已能写（见 §0.2），TieDirect 的原生 .t 今天写不出来，
缺口恰好三处（§0.3，逐项源码核实）。本设计只补这三处缺口，不做别的语言扩展。

### 0.2 Aster 前例（已验证，可直接对照）

Aster 版 Q_rsqrt 已在 v0.23.82-dev + qemu-aarch64 上实测通过（退出码 0，三项断言全过），
关键是 union 位重解释：

```c
union F32Bits { f: f32, i: i32 }
u.i = 1597463007 - (u.i >> 1);  // 0x5f3759df - (bits >> 1)，再一次牛顿迭代
```

三项断言（数值照抄，后文验收逐字复用）：

| # | 断言 | 数值 |
|---|---|---|
| A1 | 4.0f 的位模式经 `1597463007 - (i >> 1)` | 得 `1056397791`（4.0f 位 = `0x40800000` = 1082130432；`>> 1` = 541065216；1597463007 − 541065216 = 1056397791） |
| A2 | `1/sqrt(4.0)` | 在 0.49–0.51 内（真值 0.5） |
| A3 | `1/sqrt(2.0)` | 在 0.697–0.717 内（真值约 0.7071） |

Aster 的写法注记（只作对照，不照搬）：浮点字面量默认 f64，写 f32 须显式 `f32(...)`；
仅英文主线已测，中文 cn-s1s2 的 union + f32 未测。TieDirect 里对应的写法是
`4.0f` 后缀（F 后缀 → FloatLiteral → f32，见 §3.3）与 `: 单精度` 显式转换。

### 0.3 三处缺口（源码核实结论，逐项有出处）

| # | 缺口 | 核实结论（证据） | 本设计落点 |
|---|---|---|---|
| G1 | .t 原生语法没有 `<<` `>>` | 词法器无移位 Token（`token.h`/`lexer.cpp` 搜不到 Shift/Shl/Shr；`<<` 分词为两个 `<`）；`parser.cpp:15-57` 的优先级表与 op 映射无移位（`| & ^` 在 40，`:` 转换在 90）；`BinaryOp` 有 Shl/Shr/ShrU 但只限 @code（`ast.h:453-455`，注“Java 子集”）；HIR 无移位（`src/hir/` 搜不到 Shl/Shr）；HIR→IR 的名字链无 `"<<"`（`ir_builder.cpp:3397+` 的 else 分支报“内部错误：不支持的二元运算符”）；IR 有 Shl/Shr（`ir.h:132`）但无人产生（只有 `ir.cpp:126-127` 打印与 `ir_verify.cpp:787-788` 校验引用）；AArch64 isel 拒收（`isel.cpp:1625-1631` 报“不支持的 IR 指令”+ UDF）；DEX 有映射（`ir_to_dalvik.cpp:1564-1569`，shl/shr-int/long），但 ushr 未映射 | §3.1、§6.1；S4-Q-1、S4-Q-2、S4-Q-6 |
| G2 | 没有 union，也没有 bitcast | 全仓搜不到 `union`；`bitcast` 只两处注释（`ir_builder.h:160`、`ir_builder.cpp:851`，D-INT-66：float/double Activity 字段被排除在载体重定向之外，正因“no bitcast op yet to move their raw bits through an i64”）；.t 只有 `类` 声明（`KwClass`，`ast.h:247` ClassDecl），无 struct/union 声明形态 | §3.2、§6.2–§6.3；S4-Q-3、S4-Q-4 |
| G3 | 显式转换 `:` 是数值转换，不是位重解释 | sema 原生 `CastExpr` 检查（`sema.cpp:4031-4052`）走 `try_convert`，接受 Numeric 步；`is_numeric_conversion`（`sema/types.cpp:373`）= 任意数值类型互转；lowering：AArch64 `emit_conv` 浮点→整数用 `fcvtzs`/`fcvtzu`（向零截断），DEX `emit_conv` 用 float-to-int `0x87`（截断）；故 `4.0f : 整数` = 4，不是 `0x40800000` | §3.3、§6.2；S4-Q-3 |

**订正一处任务书说法**：任务书称“AArch64 后端有 LSL/LSR”不准确。核实：
编码器只有 `add_reg_lsl`（`isel.cpp:224`，ADD 的 LSL 操作数形态，`isel.cpp:2309`
用于地址计算），无独立 LSL/LSR/ASR 指令发射；isel 不仅不发射移位，反而在
`emit_instruction` 分发处把 Shl/Shr 判为“不支持的 IR 指令”（`isel.cpp:1625-1631`）。
所以 AArch64 侧缺口是两层：isel 无移位发射 + 编码器无独立移位指令。

### 0.4 不在本设计范围内的事

- 复合赋值 `<<=` `>>=`：@code 明确拒收（`code_a.cpp` 判“不在方案 A 子集内”）；原生 .t 也不引入（见 §7.8）。
- `>>>`（无符号右移）：原生 .t 不引入（见 S4-Q-2）；@code 的 ShrU 保持现状（其 DEX ushr 映射缺失记为遗留 R-Q-4，本设计随 DEX 移位工作一并补，不另立项）。
- @code 的 Java 子集：`code_a.cpp` 的移位解析（peek 两个 `<` / 两个 `>`，优先级 8）不动；本设计只动原生 .t 管线。
- C/C++ 引入（cxx-interop 另案）、ELF 可执行程序（用户 2026-12-10 14:42 提的后续方向，届时再定设计）、闭包/类/面向对象（另案）。
- 十六进制字面量 `0x...`：**已支持**（订正：设计初稿称“词法器不支持 0x 前缀”为误核——
  `lex_number` 的 0x 分支与 `parse_int_value` 的 base-16 取值自第 1 阶段即已存在；
  S4-Q-8 用户 2026-12-10 15:02 追加定稿：魔数可写 `0x5f3759df`，本次补端到端核实与断言）。

---

## §1 目标

纯 .t（不用 @code）写出 Q_rsqrt，编过，跑过 §0.2 的三项断言（A1–A3），全量套件全绿。

目标 .t 写法（union 形态，中文类型名；bitcast 形态见附录 A）：

```t
// tiedirect:language=zh
包名 示例.快速开方倒数

联合 F32位
    变量 f: 单精度
    变量 i: 整数
结束 联合

类 快速开方
    方法 快速开方倒数(x: 单精度): 单精度
        变量 u: F32位
        u.f = x
        u.i = 0x5f3759df - (u.i >> 1)
        变量 y: 单精度 = u.f
        y = y * (1.5f - 0.5f * x * y * y)
        返回 y
    结束 方法
结束 类
```

写法注记（均已核实，非假设）：

- 类型名用中文：`单精度`（f32）、`整数`（i32）。`.t` 源码类型名只认中文
  （`builtin_named`，`sema/types.cpp:351-359`：`整数`/`单精度`/`双精度`/`长整数`…）；
  `i32`/`f32` 只是 IR 拼写（`ir_name`），不进源码。
- 字面量：`1.5f` / `0.5f` / `4.0f` 是 F 后缀单精度字面量（`lexer.cpp:286-289`；
  sema `FloatLiteral` 的 `is_float` 为真 → f32，`sema.cpp:3892-3894`）；不带后缀的
  `4.0` 是 f64。魔数写 `0x5f3759df`（= 十进制 1597463007，在 i32 范围内；S4-Q-8）。
- `u.i >> 1`：`u.i` 是 `整数`（有符号 i32），`>>` 按推荐语义为算术移位（S4-Q-2 选 (a)），
  与 Aster 的 `u.i >> 1` 位结果一致。

---

## §2 本次新定事项

| # | 事项 | 决定（一句话） | 论证 |
|---|---|---|---|
| S4-Q-N1 | 缺口定性：移位是全管线缺口 | 从词法器到 AArch64 发射共 6 层要补（词法 / 解析 / sema / HIR→IR / isel / 编码器）；IR 与 DEX 映射层已有，只须接通 | §3.1；G1 的逐层证据链——任何一层漏补，`<<` 都到不了机器码 |
| S4-Q-N2 | 位重解释口子二选一，推荐 union | union（Aster 同款）优于 bitcast 内置：通用（任意等宽对，不止 float/int）、顺带解 D-INT-66 注释所指的缺口（float 字段缺位重解释原语）、与用户“像 Aster 那样”的要求直接对应 | §4.3；S4-Q-3 |
| S4-Q-N3 | 类型名与字面量用中文现状 | 类型名 `整数`/`单精度`，字面量 `4.0f`；不引入源码级 `i32`/`f32` 别名 | §1 写法注记；`builtin_named` 只认中文，i32/f32 只是 IR 拼写 |
| S4-Q-N4 | 覆盖：原生必需，DEX 移位同形态、位重解释先只做原生 | 原生 .so 是验收路径；DEX 的移位映射已有、顺带接通零成本；DEX 的位重解释（union 字段 / bitcast）需 Float/Double bits 方法调用或报错，先 defer | §4.4；S4-Q-5 |
| S4-Q-N5 | 移位语义：`>>` 跟左操作数符号，移位量硬件掩码 | 有符号算术、无符号逻辑；i32 mod 32、i64 mod 64；与 AArch64/DEX 硬件行为一致，零成本、无 UB | §4.1、§4.2、§4.5；S4-Q-1、S4-Q-2、S4-Q-6 |
| S4-Q-N6 | 验收：qemu 跑断言 + 全量全绿 | 纯计算、无 Android API，qemu-aarch64 与真机同为 AArch64；Aster 前例即 qemu 实测（退出码 0）；真机演示 APK 为可选（S4-Q-7） | §8、§11 |

**计数核对**：新定 6 条（S4-Q-N1–S4-Q-N6）。待拍板 7 条（S4-Q-1–S4-Q-7，见 `stage4/QRSQRT-DECISIONS.md`）。

---

## §3 缺口的精确机制

### 3.1 G1：移位——六层缺口，一层都不能少

| # | 层 | 现状（证据） | 缺口 |
|---|---|---|---|
| 1 | 词法器 | 无移位 Token（`token.h`、`lexer.cpp` 搜不到 Shift/Shl/Shr）；`<<` 分词为两个 `<`（`TokenKind::Less`） | 须新增 `<<` / `>>` Token（`>>>` 不新增，见 §0.4） |
| 2 | 解析器（原生） | `binary_precedence`（`parser.cpp:15-36`，设计 §2.7.1 的表）：10 赋值、20 或、30 且、40 `\| & ^`、50 `== !=`、60 `< > <= >= ?`、70 `+ -`、80 `* / %`、90 `:` 转换——无移位；`binary_op_for`（`:37-57`）同样无移位；`parse_expression` = `parse_binary(10)`（`:1225`） | 优先级表与 op 映射各加一项（S4-Q-1 定 65）；`a << 1` 今天分词为 `a < < 1`，解析即错 |
| 3 | sema | 无移位专属规则；`BinaryExpr` 通用检查（`sema.cpp:4075` 起）只处理 Assign/Swap 后走通用路径——解析器产不出移位，故从未走到 | 补移位类型规则：左右操作数须为整数、结果 = 左操作数类型（§6.1） |
| 4 | HIR | 无移位算子（`src/hir/` 搜不到 Shl/Shr）；`HirExpr::Binary` 以名字字符串带算子（`hir_builder.cpp:2290+`，`binary_op_name(bin->op)`，`ast_util.h:183-185` 已有 `"<<"` / `">>"` / `">>>"` 的名字映射） | HIR 层不新增算子（名字即算子，名字映射已有）；缺口在下一层 |
| 5 | HIR→IR | `ir_builder.cpp:3397+` 的名字→`IrOp` 链：`+ - * / % == != < <= > >= 且 或 \| & ^`，无 `"<<"` / `">>"` / `">>>"`，落入 else 报“内部错误：不支持的二元运算符” | 名字链加两项：`"<<"` → `IrOp::Shl`、`">>"` → `IrOp::Shr` |
| 6 | IR | `IrOp::Shl` / `Shr` 已有（`ir.h:132`）；`ir_verify` 已有整数操作数检查（`ir_verify.cpp:787-788`，Xor/Shl/Shr 一组）；但**无人产生**（全仓只有 `ir.cpp:126-127` 打印与 `ir_verify` 引用） | 接通即用；补一处校验：结果类型亦须整数（现只查操作数，§6.1） |
| 7 | AArch64 isel + 编码器 | `emit_instruction` 的算术路由（`isel.cpp:1462-1471`）只含 Add/Sub/Mul/Div/Mod/And/Or/BitAnd/BitOr；Shl/Shr 落到 `isel.cpp:1625-1631`（与 Xor/Box/Unbox 一组）报“不支持的 IR 指令”+ UDF；即使走到 `emit_arith`，末尾 switch 也只有 Add/Sub/Mul（`default: break`，无声漏发）；编码器只有 `add_reg_lsl`（`:224`，ADD 的 LSL 操作数形态），无独立 LSL/LSR/ASR 发射 | isel 路由 + `emit_arith` 加移位发射；编码器加独立 LSL/LSR/ASR（§6.1） |
| 8 | DEX | `ir_to_dalvik.cpp:1564-1569` 已有映射（Shl → shl-int/long，Shr → shr-int/long）；`kOpUshrInt`（`0x9a`）/`kOpUshrLong`（`0xa5`）已定义但无 case 映射；`dex_emit`/`dex_verify` 认 `0x98/0x99/0x9a`（shl/shr/ushr-int） | 移位接通即用（按左操作数符号选 shr/ushr，§6.1）；ShrU（@code `>>>`）的 ushr 映射随 DEX 移位工作一并补 |

对照：@code 的移位只活在解析层——`code_a.cpp:1736-1814` 以 peek 两个 `<` / 两个 `>`（`>>>` 三个 `>`）认出移位，优先级 8（比较 7、加法 9 之间），`<<=`/`>>=`/`>>>=` 明确拒收；测试只有 parser 级（`tests/parser/inputs/code_a.t:7`：`int c = (x << 2) | (y >> 1);`），dex/ir/e2e 套件里搜不到移位 lowering 断言。

### 3.2 G2：union / bitcast——语言里没有位重解释的口子

- 全仓搜不到 `union`（源码、测试、文档均无）。
- `bitcast` 只两处注释，都是 D-INT-66 的同一缺口：`ir_builder.h:160` 与
  `ir_builder.cpp:851`——float/double Activity 字段被排除在载体重定向之外，
  “no bitcast op yet to move their raw bits through an i64”。
  也就是说：缺位重解释原语不只挡 Q_rsqrt，还挡着一个已登记的 D-INT-66 遗留项。
- 声明形态：.t 只有 `类`（`KwClass`，`ast.h:247` ClassDecl；成员为
  VarDecl / ConstDecl / MethodDecl / Property / 事件 / CodeStmt），无 struct/union
  声明形态。union（若选）须新增声明节点与关键字注册（`联合`，见 S4-Q-4）；
  bitcast（若选）须新增内置（名字与形态见 S4-Q-4）。
- 关键字注册表现状：`src/lexer/keywords.def` 只有 Zh 行（“一期只有 Zh 行”，
  `grep -c "En)"` = 0）；注册表结构支持 En 行（列 3 为 Zh/En），但尚无先例——
  英文 `union` / `bitcast` 是否同注，见 S4-Q-4。

### 3.3 G3：`:` 是数值转换——`4.0f : 整数` 得 4，不是位模式

- sema 原生 `CastExpr` 检查（`sema.cpp:4031-4052`）：`try_convert(from, to)`，
  接受 Exact / Inherit / Numeric / UserDefined 四步；`is_numeric_conversion`
  （`sema/types.cpp:373`）= `from->is_numeric() && to->is_numeric()`，
  即任意数值类型互转都是合法的 Numeric 步（“数字转换”，`conversions.cpp:133`）。
- lowering 两条线都是**值转换**（向零截断），不是位重解释：
  - AArch64 `emit_conv`（`isel.cpp:1923+`）：浮点→整数用 `fcvtzs`（有符号）
    / `fcvtzu`（无符号）；整数→浮点用 `scvtf` / `ucvtf`；同宽同种是 plain move。
  - DEX `emit_conv`（`ir_to_dalvik.cpp:1714+`）：F32→int 用 `kOpFloatToInt`
   （`0x87`，Dalvik float-to-int，截断）。
- 结论：`4.0f : 整数` = 4（`fcvtzs`），`0x40800000`（1082130432）拿不到。
  显式转换的语义不动（§5）；位重解释必须另开口子（§6.2 或 §6.3）。

### 3.4 容易误读的四个“有 ≠ 能用”

| 误读 | 现实 |
|---|---|
| IR 有 Shl/Shr，所以移位快好了 | IR 有算子但无人产生；isel 还明确拒收；编码器无独立移位指令 |
| DEX 有 shl/shr 映射，所以 DEX 移位能用 | HIR→IR 的名字链断在 `"<<"`（报内部错误），DEX 映射是死代码 |
| @code 能写 `<<`，所以移位机制已通 | @code 只在解析层认出移位；parser 级测试之后无 lowering 测试 |
| `:` 能转类型，所以位重解释有路 | `:` 是 Numeric 值转换（截断）；位重解释须另开口子 |

---

## §4 候选方案比较

### 4.1 移位优先级：65 / 60 / 40

| # | 方案 | 含义 | 结论 |
|---|---|---|---|
| (a) | **65**（比较 60 与加法 70 之间） | `a << b + c` = `a << (b + c)`；`a < b << c` = `a < (b << c)` | **推荐**：C/Java 同款（移位高于关系、低于加法）；code_a 的 8（比较 7、加法 9 之间）换算到原生刻度正是 65；`BinaryOp` 注释现写的“60，同级”与 code_a 实际的 8 vs 7 不符，属旧注，本设计一并订正 |
| (b) | 60（与 `< > <= >=` 同级） | `a < b << c` 按左结合 = `(a < b) << c`（比较结果再移位，几无用处） | 否决：与 C/Java 相悖；code_a 实际也不是同级（8 vs 7） |
| (c) | 40（与 `\| & ^` 同级） | 移位与按位运算同级 | 否决：C 里移位高于关系、远高于按位运算；40 会使 `a << b \| c` 等常见式子结合错乱 |

### 4.2 `>>` 的有符号语义：跟左操作数 / Java 式 / 恒算术

| # | 方案 | 含义 | 结论 |
|---|---|---|---|
| (a) | **跟左操作数符号**：有符号算术、无符号逻辑 | `整数 >> 1` = ASR/shr-int（符号扩展）；`无符号整数32 >> 1` = LSR/ushr-int（零扩展） | **推荐**：单算子，与 C 同款；Q_rsqrt 在 i32 上为算术，与 Aster 一致；`<<` 与符号无关（LSL/shl） |
| (b) | Java 式：`>>` 恒算术 + 引入 `>>>` 恒逻辑 | 两个算子，语义与类型无关 | 备选：多一个算子、多一套 Token/优先级/IR 映射；@code 已有 ShrU 可复用其名字映射，但原生引入 `>>>` 是语言面扩大 |
| (c) | `>>` 恒算术，不引 `>>>` | 无符号数右移也符号扩展（对无符号数是错语义） | 否决：无符号类型右移得符号扩展是陷阱 |

注：(a) 下同一源码算子 `>>` 按类型 lowering 到不同指令（ASR/LSR、shr/ushr），
与 `+` 按类型走整数/浮点加法同款，不新增 IR 算子（`IrOp::Shr` 单个，lowering 查
操作数符号；IR 类型本就分有符号/无符号，`is_signed_integer_type` 已存在）。

### 4.3 位重解释口子：union (a) / bitcast 内置 (b)

| # | 方案 | 改动面 | 通用性 | DEX 难度 | Aster 一致性 | 结论 |
|---|---|---|---|---|---|---|
| (a) | **union**：新声明 `联合 F32位 { f: 单精度, i: 整数 }` | parser（关键字+声明节点）/ sema（union 类型、字段表、大小/对齐）/ HIR（字段访问）/ IR（新增 `Bitcast` 原语，见 §6.2）/ AArch64（FMOV）/ DEX（视覆盖） | 通用：任意等宽类型对（f32/i32、f64/i64，将来其它 punning 同款） | 中：union 字段以最大成员类型存，访问时按字段类型重解释 | 直接对应 Aster 的 `union F32Bits` | **推荐** |
| (b) | bitcast 内置：`位重解释<整数>(x)` | parser（内置调用，近乎零新增）/ sema（内置签名+等宽检查）/ IR（新增 `Bitcast` 原语）/ AArch64（FMOV）/ DEX（Float/Double bits 方法调用） | 一次性：只解决 float↔int 这一对（可扩展，但每对都是新签名） | 低：DEX 直接调 `Float.floatToRawIntBits` / `intBitsToFloat`（静态方法调用） | 无对应物（Aster 用 union，不用 bitcast） | 备选：改动最小，但与用户“像 Aster 那样”不直接对应，且 D-INT-66 的缺口（字段级位重解释）仍须另想办法 |

共同点：无论选 (a) 还是 (b)，IR 层都需要一个位重解释原语（`IrOp::Bitcast`，
同宽传送；AArch64 用 FMOV，DEX 用 bits 方法调用或报错）——选 (b) 并不能省掉
这个原语，省掉的只是 union 的声明与类型系统部分。

推荐 (a) 的三条理由：① 用户原话是“像 Aster 那样”，Aster 的口子就是 union；
② 通用——f64/i64 与将来的 punning 不用再立项；③ 顺带解 D-INT-66：
float 字段的载体重定向缺的正是这个原语，union 落地后该注释可随之上线（不属本次
验收，但缺口登记可更新）。

### 4.4 覆盖范围：原生+DEX 同形态 / 先只做原生 / DEX 只做移位

| # | 方案 | 内容 | 结论 |
|---|---|---|---|
| (a) | 原生 + DEX 同形态 | 移位与位重解释在 DEX 方法里与原生同一写法、同一语义（union 字段存最大成员类型、访问时 bits 方法转换；bitcast 直接调 bits 方法） | 备选：完整，但 DEX 的 union lowering 是额外工作，验收（原生）不依赖它 |
| (b) | 先只做原生 | DEX 方法内遇移位/位重解释一律报明确错误（新 TD-I 码） | 备选：改动最小，但 DEX 的移位映射已有、接通零成本，白白禁掉可惜 |
| (c) | **DEX 只做移位，位重解释先只做原生** | 移位：原生与 DEX 同形态（DEX 映射已有，顺带接通；ShrU 的 ushr 映射一并补）；位重解释：原生做，DEX 方法内遇 union/bitcast 报明确错误（新 TD-I 码），DEX 位重解释作后续项 | **推荐**：验收路径（原生）完整；DEX 不丢已有的移位能力；defer 的部分边界清晰、有明确错误而不是静默错 |

### 4.5 移位量语义：硬件掩码 / trap / 钳制

| # | 方案 | 内容 | 结论 |
|---|---|---|---|
| (a) | **硬件掩码**（i32 mod 32、i64 mod 64） | 负移位量与超大移位量经掩码折成有效量；不检查、不 trap、不钳制 | **推荐**：与 AArch64（LSL/LSR/ASR 对移位量寄存器取低 6 位）与 DEX（shl-int 掩 0x1f、shl-long 掩 0x3f）硬件行为一致，零成本；C 的越界移位是 UB，本设计明确定义为掩码、无 UB |
| (b) | 越界 trap | 移位量超出 0..31/63 时调 trap（TD 运行时 trap） | 否决：每次移位多一次比较+分支；Q_rsqrt 的移位量是常量 1，trap 永不触发却人人买单 |
| (c) | 钳制到 0..31/63 | 超界量钳制到边界值 | 否决：与硬件行为不一致（硬件是掩码不是钳制）；`x >> 33` 在硬件是 `x >> 1`，钳制会得 `x >> 31`，两处结果不同，易错 |

---

## §5 约束与不变量

| # | 约束 | 落点 |
|---|---|---|
| 1 | 不改 @code 子集 | `code_a.cpp` 的移位解析（peek、优先级 8、`<<=` 拒收）不动；`BinaryOp` 的 Shl/Shr/ShrU 枚举不动 |
| 2 | 不改 `:` 的数值转换语义 | Numeric 步原样；`4.0f : 整数` 仍为 4（截断）；位重解释不走 `:` |
| 3 | 不改运行时 | `td_runtime.c` 不动；Q_rsqrt 是纯编译器工作（前端 + 两个后端），不依赖运行时 |
| 4 | 诊断码复用优先 | TD-F 现最高 522（新码自 523 起）、TD-I 现最高 105（新码自 106 起）；类型错误类优先复用 TD-F-302（显式转换不成立的既有码）；DEX 不支持位重解释用新 TD-I 码（§6.4） |
| 5 | union 成员只限值类型（首版） | 数值/逻辑型/字节；引用/文本/数组成员报 TD-F-302 类错误（布局不确定、无意义） |
| 6 | 全量套件只涨不掉 | 基线以实施时 main 的计数为准（参考：bridge2 分支 10618/10618）；新增断言覆盖 Q1–Q7 的验证标准 |
| 7 | 复合赋值与 `>>>` 不进本次范围 | `<<=` / `>>=` 不引入；原生不引 `>>>`（S4-Q-2 选 (a) 的前提） |

---

## §6 推荐方案详细设计

### 6.1 移位 lowering（逐层，推荐方案 S4-Q-1(a) + S4-Q-2(a) + S4-Q-6(a)）

| 层 | 改动 |
|---|---|
| 词法器 | 新增 `ShiftLeft` / `ShiftRight` Token（`<<` / `>>`）；`>>>` 不新增（仍按三个 `>`，只供 @code 的 peek 逻辑）；`<<=` 仍分词为 `<` + `<=`（不引入复合赋值，解析按比较报错，与现状一致） |
| 解析器 | `binary_precedence` 加移位 65（比较 60 与加法 70 之间）；`binary_op_for` 加 Shl/Shr；`parse_binary` 不动（左结合、`prec+1` 递归已通用）；`BinaryOp` 注释“优先级 60，同级”订正为 65 |
| sema | `BinaryExpr` 通用检查补移位规则：左右操作数须为整数类型（`整数`/`长整数`/无符号变体/`字节`；字节/整数8/16 按现有数值运算的提升规则先提升为整数，以 sema 现状为准、实施时核对）；结果类型 = 左操作数类型；操作数非整数报 TD-F-302 类错误 |
| HIR | 不新增算子：`HirExpr::Binary` 的名字字符串由 `binary_op_name` 已覆盖（`"<<"` / `">>"`）；名字即算子 |
| HIR→IR | `ir_builder.cpp:3397+` 的名字链加两项：`"<<"` → `IrOp::Shl`、`">>"` → `IrOp::Shr`；其余名字不动 |
| IR | Shl/Shr 已有；`ir_verify` 补一处校验：结果类型亦须整数（现只查操作数，`ir_verify.cpp:787-788`） |
| AArch64 isel | `emit_instruction` 的算术路由加 Shl/Shr → `emit_arith`；`emit_arith` 加移位发射：`<<` 用 LSL、`>>` 按左操作数符号用 ASR（有符号）/ LSR（无符号）；i32 用 w 形态、i64 用 x 形态；移位量取 rhs 寄存器（硬件取低 6 位掩码）；编码器新增独立 LSL/LSR/ASR 发射（现只有 `add_reg_lsl`） |
| DEX | 映射已有：Shl → shl-int/long、Shr → shr-int/long（`ir_to_dalvik.cpp:1564-1569`）；按左操作数符号选 shr（有符号）/ ushr（无符号）；ShrU（@code `>>>`）的 ushr 映射一并补（`kOpUshrInt`/`kOpUshrLong` 已定义，缺 case） |

### 6.2 union（推荐 S4-Q-3(a)）详细设计

**声明形态**（沿 .t 的块形态，与 `类 ... 结束 类` 同款）：

```t
联合 F32位
    变量 f: 单精度
    变量 i: 整数
结束 联合
```

- 关键字 `联合`（注册表新行 `KwUnion`，Zh；英文 `union` 是否同注见 S4-Q-4——
  注册表结构支持 En 行，但一期只有 Zh 行，英文同注是首个 En 行先例）。
- 成员只允许值类型字段（数值/逻辑型/字节），写法与类字段同款（`变量 名: 类型`）；
  不允许方法、继承、基类、泛型（首版）；成员数 ≥2（单成员 union 无意义，报 TD-F-302 类错误）。

**语义**（纯字节重解释，C/Aster 同款，无 active-member 跟踪）：

- 所有成员偏移 0；大小 = 最大成员大小；对齐 = 最大成员对齐；小端解释（AArch64 小端，
  字段从偏移 0 起按小端读）。
- 读任一字段即按该字段类型解释同一组字节；写任一字段即覆盖全部字节；赋值即按位拷贝
  （大小 = union 大小）；无构造/析构；不等宽成员读小字段只读其宽度的低位字节。
- union 值以最大成员的 IR 类型作槽位类型（F32位 → i32/f32 同为 4 字节，槽位取 i32；
  一般规则：槽位类型 = 最大成员的 IR 类型，并列最大时取先声明者）。

**IR 原语**（union 落地必需，bitcast 方案也共用）：

- 新增 `IrOp::Bitcast`：`result = operand[0]` 的位重解释，要求源与目标**同宽**
  （`ir_verify` 核对宽度相等，否则报错）；不是 `Conv`（`Conv` 是值转换）。
- union 字段访问 lowering：读字段时，若槽位类型与字段类型不同，加 `Bitcast`
  （如槽位 i32、读 `f`（f32）时 `Bitcast i32 → f32`）；写字段时反向 `Bitcast`
  后存槽位；同类型字段访问无转换、直接读写槽位。
- AArch64：`Bitcast` 用 FMOV（通用↔浮点寄存器同宽传送，无转换）：
  i32↔f32 用 FMOV w/s，i64↔f64 用 FMOV x/d。
- DEX：按 S4-Q-5 选 (c)，DEX 方法内遇 `Bitcast`（即 union 访问）报新 TD-I 码，
  不静默；若将来选 (a) 全覆盖，lowering 为 `Float.floatToRawIntBits` /
  `Float.intBitsToFloat`（f32↔i32）、`Double.doubleToRawLongBits` /
  `Double.longBitsToDouble`（f64↔i64）静态方法调用。

### 6.3 bitcast 内置（备选 S4-Q-3(b)，若用户改选）

- 形态（推荐）：泛型函数式 `位重解释<整数>(x)`（英文 `bitcast<i32>(x)`——
  类型名仍用中文 `整数`，英文只在内置名上；泛型调用形态以实施时语法核对为准，
  若泛型调用不可行，退为一对定名内置，见 S4-Q-4）。
- 语义：同宽才合法（f32↔i32、f64↔i64；不等宽报 TD-F-302 类错误）；纯位重解释，
  无数值转换；lowering 与 §6.2 的 `IrOp::Bitcast` + FMOV / bits 方法调用完全相同。
- 与 (a) 的差：省掉 union 的声明与类型系统（无新关键字、无新类型 kind、无布局计算），
  但 D-INT-66 的字段级缺口仍须另想办法，且每对新类型组合都要新签名。

### 6.4 诊断码

| 情况 | 码 | 说明 |
|---|---|---|
| 移位操作数非整数 | TD-F-302 类（复用） | 类型错误类既有码；信息写明“移位操作数须为整数类型” |
| union 成员非值类型 / 单成员 union | TD-F-302 类（复用） | 同上 |
| bitcast（若选）宽度不等 | TD-F-302 类（复用） | 同上 |
| DEX 方法内用 union / bitcast（S4-Q-5 选 (c) 时） | 新 TD-I 码（自 106 起） | 明确报错，不静默；信息写明“DEX 方法暂不支持位重解释” |
| HIR→IR 遇未知二元运算符 | 现有“内部错误：不支持的二元运算符”（`ir_builder.cpp`） | 不动；移位接通后不再触发 |

---

## §7 语义细则（规范性）

- 7.1 优先级：移位 65（比较 60 < 移位 65 < 加法 70 < 乘法 80 < 显式转换 90）；左结合。
  `a << b + c` = `a << (b + c)`；`a < b << c` = `a < (b << c)`；
  `a << b << c` = `(a << b) << c`。
- 7.2 移位类型：左右操作数须为整数类型；结果类型 = 左操作数类型。
- 7.3 `>>` 符号：左操作数有符号 → 算术（ASR/shr-int，符号扩展）；无符号 → 逻辑
  （LSR/ushr-int，零扩展）。`<<` 与符号无关（LSL/shl）。
- 7.4 移位量：硬件掩码（i32 mod 32、i64 mod 64；DEX shl-int 掩 0x1f、shl-long 掩 0x3f）；
  负移位量与超大移位量经掩码折成有效量；不检查、不 trap、不钳制。
- 7.5 宽度：i32（w 寄存器 / int）与 i64（x 寄存器 / long）都支持；字节/整数8/16
  按现有数值运算的提升规则先提升为整数（实施时核对 sema 现状）。
- 7.6 union：成员值类型；大小 = 最大成员；对齐 = 最大成员；偏移全 0；小端解释；
  无 active-member 跟踪；读/写任意字段合法；赋值按位拷贝；不能作基类、不能被继承、
  不能有方法；字段不能是引用/文本/数组（首版）。
- 7.7 字面量：`4.0f` = f32（F 后缀）；`4.0` = f64；魔数写 `0x5f3759df`
  （= 十进制 1597463007；S4-Q-8，0x 字面量自第 1 阶段即已支持）。
- 7.8 不引入：复合赋值 `<<=` / `>>=`；原生 `>>>`；union 的取地址/指针成员（首版）。

---

## §8 演示与验证

演示形态：主机测试（backend-aarch64 套件的 qemu harness 先例）+ 最小 .t 程序，
不立 Android 演示 APK（纯计算、无 Android API；真机演示见 S4-Q-7）。

| # | 验什么 | 怎么操作 | 看到什么算过 |
|---|---|---|---|
| V-Q-1 | A1：位模式 | qemu-aarch64 跑 Q_rsqrt harness（.t 编出 .so，C main 静态链接调用） | harness 退出码 0；魔数步结果 = 1056397791 |
| V-Q-2 | A2：`1/sqrt(4.0)` | 同上 | `快速开方倒数(4.0f)` ∈ [0.49, 0.51] |
| V-Q-3 | A3：`1/sqrt(2.0)` | 同上 | `快速开方倒数(2.0f)` ∈ [0.697, 0.717] |
| 回归 | 全量套件 | `tests/run_all.py` | 只涨不掉（基线以实施时 main 为准） |

**断言放哪里**：.t 无 `断言` 关键字（`keywords.def` 无此行），三项断言放 C harness
里（`tests/backend-aarch64/run_tests.py` 的 qemu harness 先例：C main 调 .t 函数，
`check` 失败即非零退出；静态链接，因 qemu-aarch64 在此无 sysroot）。
.t 侧提供两个函数：`快速开方倒数(x: 单精度): 单精度`（完整算法）与
`魔数步(i: 整数): 整数`（只做 `1597463007 - (i >> 1)`，供 A1 直接比整数）。

**真机**：按 S4-Q-7。推荐 (a) 不做演示 APK（qemu 与真机同为 AArch64，同一份 .so
机器码；Aster 前例即 qemu 实测）；若用户选 (b)，加 V-Q-4：演示 APK 真机复验三项断言。

---

## §9 主机套件（新增断言清单）

| # | 套件 | 新增断言 |
|---|---|---|
| 1 | lexer | `<<` / `>>` 分词为移位 Token（非两个 `<` / `>`）；`<<=` 仍分词为 `<` + `<=`（不引入复合赋值） |
| 2 | parser | 优先级：`a << b + c` = `a << (b + c)`、`a < b << c` = `a < (b << c)`；`>>` 解析；`a << 1` 不再报比较类型错误 |
| 3 | sema | 移位操作数非整数报 TD-F-302 类错误；结果类型 = 左操作数类型；union 声明（成员非值类型报错、单成员报错）；`4.0f : 整数` 仍为 4（负面对照：显式转换仍是数值转换） |
| 4 | hir | `"<<"` / `">>"` 名字通过 HIR（`binary_op_name` 已覆盖，回归断言） |
| 5 | ir | `"<<"` → `IrOp::Shl`、`">>"` → `IrOp::Shr`；`Bitcast` 同宽核对（不等宽报错）；结果类型须整数 |
| 6 | native | LSL/LSR/ASR 发射（i32 w 形态、i64 x 形态）；`>>` 有符号 ASR、无符号 LSR；FMOV（`Bitcast` i32↔f32、i64↔f64）；Q_rsqrt 函数的汇编断言（可选 golden） |
| 7 | dex | shl/shr-int/long 映射；有符号 shr、无符号 ushr；ShrU（@code `>>>`）的 ushr 映射补齐；DEX 方法内 union/bitcast 报新 TD-I 码（S4-Q-5 选 (c) 时） |
| 8 | e2e | Q_rsqrt 程序 qemu 运行三项断言全过、退出码 0（V-Q-1–V-Q-3） |
| 9 | 全量 | 只涨不掉（基线以实施时 main 为准；参考 bridge2 分支 10618/10618） |

**独立验证规则**：新断言须在修前形态上失败、在修后形态上通过（负面对照：
`a << 1` 在修前解析失败、在修后通过；`4.0f : 整数` 在修前修后都得 4；
DEX 的 ushr 映射在修前缺失、在修后存在）。

---

## §10 工作分解

> 每项交付后等用户点头再做下一项（第 1–4 阶段的节奏）；每项含交付物与验证标准；
> 真机验证项见 §8（按 S4-Q-7）。

| # | 工作 | 交付物 | 验证标准 |
|---|---|---|---|
| Q0 | 准备：基线与骨架 | 全量基线（实施时 main 的计数）；Q_rsqrt .t 程序骨架（§1 写法）与 C harness 骨架 | 骨架干净构建；全量基线一次跑通 |
| Q1 | 词法 + 解析（移位） | 词法器 ShiftLeft/ShiftRight Token；`binary_precedence` 加 65；`binary_op_for` 加 Shl/Shr；`BinaryOp` 注释订正 | §9 的 1–2 项 |
| Q2 | sema（移位类型规则） | 移位操作数/结果类型规则；TD-F-302 类错误 | §9 的 3 项（移位部分） |
| Q3 | HIR→IR 接通 | 名字链加 `"<<"` → Shl、`">>"` → Shr；`ir_verify` 结果类型校验补齐 | §9 的 4–5 项（移位部分） |
| Q4 | AArch64 isel（移位） | 路由 + `emit_arith` 移位发射；编码器独立 LSL/LSR/ASR | §9 的 6 项（移位部分） |
| Q5 | 位重解释口子（按 S4-Q-3） | (a) union：关键字 `联合` + 声明节点 + union 类型/字段表/布局 + `IrOp::Bitcast` + FMOV；或 (b) bitcast 内置 + 同款 `Bitcast` | §9 的 3、5、6 项（位重解释部分） |
| Q6 | DEX（按 S4-Q-5） | 移位映射接通（shr/ushr 按符号）+ ShrU ushr 补齐；位重解释报新 TD-I 码（选 (c) 时）或 bits 方法 lowering（选 (a) 时） | §9 的 7 项 |
| Q7 | 演示与验收 | Q_rsqrt 程序 + C harness；qemu 三项断言 V-Q-1–V-Q-3；全量 | §9 的 8–9 项；§11 |
| Q8 | 契约登记与合入 | DEVIATIONS.md 登记（新增 D-？：移位优先级 65、`>>` 跟符号、union/bitcast 口子、DEX 覆盖边界）；设计稿 §2.7.1 优先级表更新（移位 65）；合入 main（用户点头后） | 全量只涨不掉；合入后 Q_rsqrt 程序重跑三项断言仍过 |

**工作量粗估**：9 项（Q0–Q8）。主干是 Q1/Q4/Q5（词法解析 + 原生发射 + 位重解释口子）；
Q2/Q3/Q6 是接通层；Q7 是验证项。约当 1 个 D-INT 轮次偏上的量级，实际以实施为准。

---

## §11 验收

### 11.1 主机验收

- Q_rsqrt 纯 .t（不用 @code）编过；qemu-aarch64 跑三项断言（A1–A3）全过、退出码 0。
- 全量套件只涨不掉（基线以实施时 main 为准）。
- 诊断：移位/union/bitcast 的错误复用 TD-F-302 类；DEX 不支持位重解释用新 TD-I 码
  （S4-Q-5 选 (c) 时）；无其它新码。
- 显式转换仍是数值转换（`4.0f : 整数` = 4，负面对照）。

### 11.2 真机验证（按 S4-Q-7）

推荐 (a)：不做演示 APK。理由见 §8；若用户选 (b)，加 V-Q-4 真机复验三项断言。

### 11.3 合入标准

- 主机验收全部通过，用户点头后合入 `main`（第 1–4 阶段的合入节奏）；
  推送顺序：先推分支再推 main。

---

## §12 风险与未定事项

| # | 风险/未定 | 说明 | 缓解 |
|---|---|---|---|
| R-Q-1 | `>>` 在原生与 @code 里语义不同 | 原生 `>>` 跟左操作数符号（S4-Q-2(a)）；@code 的 `>>` 是 Java 语义（恒算术，Shr）。同一写法在两处语义不同 | 文档写明（§7.3）；Q_rsqrt 在 i32 上一致（算术），无实际冲突；@code 的 Shr 映射与优先级不动 |
| R-Q-2 | 移位量掩码与 C 的 UB 差异 | C 的越界移位是未定义行为；本设计定掩码（有定义） | §7.4 写死掩码；测试覆盖负移位量与超大移位量 |
| R-Q-3 | DEX 的位重解释 defer | S4-Q-5 选 (c) 时，DEX 方法内用 union/bitcast 编译报错 | 明确的新 TD-I 码（不是静默错）；DEX 位重解释作后续项 |
| R-Q-4 | @code `>>>` 的 DEX ushr 映射缺失（既有缺口） | `kOpUshrInt`/`kOpUshrLong` 已定义但无 case；@code `>>>` 今天 lowering 不通（只有 parser 测试） | 本设计 Q6 随 DEX 移位工作一并补；原生不引 `>>>` |
| R-Q-5 | NaN/Inf 的位重解释 | union/bitcast 对 NaN 的 payload 位原样保留（FMOV / intBitsToFloat 均保留）；`1/sqrt` 的牛顿迭代在输入 NaN/负数时行为与 Aster 一致（不特殊处理） | 验收不断言 NaN/负数输入；文档写明 |
| R-Q-6 | 魔数写 `0x5f3759df`（S4-Q-8） | 0x 字面量自第 1 阶段即已支持（`lex_number` 0x 分支 + `parse_int_value` base-16）；设计初稿“只能写十进制”为误核，已订正 | 附录 A 用 0x 形态；lexer/parser 补 0x 断言 |

---

## 附录 A：Aster 原文对照与目标 .t 写法（两种口子形态）

Aster 原文（任务书给出，v0.23.82-dev + qemu-aarch64 实测通过）：

```c
union F32Bits { f: f32, i: i32 }
u.i = 1597463007 - (u.i >> 1);  // 0x5f3759df - (bits >> 1)，再一次牛顿迭代
```

目标 .t 写法——union 形态（推荐，S4-Q-3(a)；§1 同款，字段用 `变量` 形态）：

```t
联合 F32位
    变量 f: 单精度
    变量 i: 整数
结束 联合

方法 快速开方倒数(x: 单精度): 单精度
    变量 u: F32位
    u.f = x
    u.i = 0x5f3759df - (u.i >> 1)
    变量 y: 单精度 = u.f
    y = y * (1.5f - 0.5f * x * y * y)
    返回 y
结束 方法
```

目标 .t 写法——bitcast 形态（备选，S4-Q-3(b)；名字与形态待 S4-Q-4 定）：

```t
方法 快速开方倒数(x: 单精度): 单精度
    变量 i: 整数 = 位重解释<整数>(x)
    i = 0x5f3759df - (i >> 1)
    变量 y: 单精度 = 位重解释<单精度>(i)
    y = y * (1.5f - 0.5f * x * y * y)
    返回 y
结束 方法
```

## 附录 B：缺口核查证据索引

| 缺口 | 证据（文件:行） |
|---|---|
| 词法器无移位 Token | `src/lexer/token.h`、`src/lexer/lexer.cpp`（搜不到 Shift/Shl/Shr；`<<` 分词为两个 `<`） |
| 解析器优先级表无移位 | `src/parser/parser.cpp:15-36`（`binary_precedence`）、`:37-57`（`binary_op_for`）、`:1225`（`parse_binary(10)`） |
| BinaryOp 有移位但只限 @code | `src/parser/ast.h:453-455`（Shl/Shr/ShrU，注“Java 子集”）；`src/parser/code_a.cpp:1736-1814`（peek 认移位，优先级 8） |
| HIR 无移位 | `src/hir/` 全目录搜不到 Shl/Shr；`src/hir/hir_builder.cpp:2290+`（`binary_op_name` 有 `"<<"` 名字映射，但 HIR→IR 断链） |
| HIR→IR 名字链断 | `src/ir/ir_builder.cpp:3397+`（else 报“内部错误：不支持的二元运算符”） |
| IR 有算子无人产生 | `src/ir/ir.h:132`（Shl/Shr）；`src/ir/ir_verify.cpp:787-788`（整数操作数检查）；产生方：无（只有 `src/ir/ir.cpp:126-127` 打印） |
| AArch64 isel 拒收 | `src/backend-aarch64/isel.cpp:1462-1471`（算术路由无 Shl/Shr）、`:1625-1631`（报“不支持的 IR 指令”+ UDF）、`:224`（`add_reg_lsl`，唯一 LSL 形态） |
| DEX 映射已有、ushr 缺 | `src/backend-dex/ir_to_dalvik.cpp:152-154,163-165`（shl/shr/ushr-int/long 常量）、`:1564-1569`（Shl/Shr 映射，无 ShrU/ushr case） |
| 无 union / bitcast | 全仓搜不到 `union`；`src/ir/ir_builder.h:160`、`src/ir/ir_builder.cpp:851`（D-INT-66 注释） |
| `:` 是数值转换 | `src/sema/sema.cpp:4031-4052`（CastExpr 接受 Numeric 步）；`src/sema/types.cpp:373`（`is_numeric_conversion`）；`src/backend-aarch64/isel.cpp:1923+`（`emit_conv`，`fcvtzs`/`fcvtzu`）；`src/backend-dex/ir_to_dalvik.cpp:1714+,1748`（F32→int 用 `0x87`） |
| 类型名/字面量 | `src/sema/types.cpp:351-359`（`builtin_named` 只认中文）；`src/lexer/lexer.cpp:286-289`（F 后缀 → FloatLiteral）；`src/sema/sema.cpp:3892-3894`（FloatLiteral → f32） |
| 关键字注册表 | `src/lexer/keywords.def`（一期只有 Zh 行；`类` 为 `KwClass, Zh`） |
| 诊断码现状 | TD-F 现最高 522、TD-I 现最高 105（全仓 grep，2026-12-10） |
