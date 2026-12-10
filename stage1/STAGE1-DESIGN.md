# TieDirect 第 1 阶段设计：前端 + IR + 原生后端（端到端）

- **性质**：第 1 阶段实施设计，只写设计，不写编译器代码。本文档内的代码块均为数据结构草图与接口签名草案，不是编译器代码文件。
- **日期**：2026-12-01
- **工作目录**：`~/workspace/projects/TieDirect`，分支 `stage1-frontend-ir`，基底 `main d50bd71`（第 0 阶段已合入）
- **依据**：`docs/TIEC-DIRECT-COMPILER-DESIGN.md`（523 行，§0–§9，权威）；`stage0-probes/STAGE0-PROBE-REPORT.md`（第 0 阶段探针结论）；`~/workspace/tiecode-compiler-public/docs/结绳语法.md`（只读，关键字表与各节形态）
- **合规**：安卓基本库是 GPLv3，只学设计，绝不复制、翻译 `.t` 源码；本文档引用 `.t` 只写文件名 + 行号 + 形态，不贴源码行；全部示例均为按语法形状自写。
- **状态**：设计完，未提交、未推送；实现须等用户点头。

## §0 总则与已定前提

### 0.1 方向（一句话）

以结绳语法语义为前端，经一套有类型 IR 直出 AArch64 `.so` + 直接 DEX，不转译任何源码，独立新线；第 1 阶段只做前端 + IR + 原生后端 + 打包签名的端到端，不发 DEX。

### 0.2 已定前提（用户定，不再讨论）

| 项 | 决定 |
|---|---|
| 实现形态 | **分模块实现，不做单文件**（用户 2026-12-01 定；设计 §2.5 已改） |
| 实现语言 | C++（与 tiec/Aster 同路；理由见 §1.4；C++20，CMake，`-Wall -Wextra -Werror`） |
| 分叉 | F1 A 以 B 先行、F2 A、F3 A、F4 A、F5 A（全取推荐项） |
| 第 1 阶段交付 | 词法器（注册表驱动）+ 解析器（§1 采用部分）+ 语义分析 + HIR + IR + AArch64 后端 + ELF/链接 + Manifest 泛化 + 打包签名 + `build-apk` 端到端；`@code` 只接方案 B 调用表达式子集；jar/aar 绑定读取器（§4.1–§4.3）与 `.d.t` 校验（设计 §8.1） |
| 第 1 阶段验证 | 问候程序（设计 §1.6 示例形态）干净构建、真机运行、`verify-apk` 通过 |
| minSdk / targetSdk | 26 / 35（Q4 已定） |
| DEX 基线 | `dex\n039\0`（设计 §5.1；与 minSdk 26 的匹配待澄清，见 §11 待拍板第 6 条；第 1 阶段不发 DEX，不阻塞开工） |

### 0.3 第 0 阶段结论对本设计的影响（直接引用，不重测）

1. `@code` 总数是 **3,005**（块式 1,014 + 行内 1,991），不是设计文档的 1,014；方案 B 先行覆盖率 **70.4%**（2,115/3,005），其余 890 处第 1 阶段报“暂不支持”，不静默错编、不跳过。
2. 49 处 `@code` 块是跨结绳语句的 Java 片段（花括号不平衡）：解析期即报错，不启发式配对、不跨块缝合。
3. 目标 AAR 48 个、class 3,591 个、major 只在 51/52：绑定过滤表定为 **major > 52 即报错**（不静默跳过）；R.txt 15,114 行按 Chromium 正则 `^(int(?:\[\])?) (\w+) (\w+) (.+)$` 全行匹配，符合率 100%，第 1 阶段可直接按此正则实现，不留“格式未定”分支。
4. 最小 DEX 448 字节结构自洽（自验 75/75、独立校验 97/97、section 核查 56/56），但“可加载”未证实（主机无 dexdump/d8/dex2oat/ART/adb）；第 1 阶段不依赖它。

### 0.4 四组草稿的合成说明（冲突裁决）

本设计由 4 份草稿合成（`stage1/drafts/A-modules.md` 713 行、B-frontend.md 721 行、C-ir-backend.md 861 行、D-binding-cli-test.md 1,170 行）。草稿之间的冲突由本节裁决，裁决结果是本次新定事项的一部分（§10 中标 ★ 的条目）；草稿原文的对应编号保留在括号内以便追溯。

| # | 冲突点 | 裁决 |
|---|---|---|
| S-1 | 模块布局：A 组定 `src/` 下 12 个子目录；B 组另拟 `src/frontend/`；C 组另拟 `ir/*`、`native/*` 子目录 | 以 A 组为准：12 个子目录（§1.1）。B 组的文件落点：`keywords.def` 与词法器进 `src/lexer/`，`source`/`diag` 进 `src/common/`，`ast`/`parser` 进 `src/parser/`，`sema`/`language_mode` 进 `src/sema/`。C 组的 `ir/*` 五模块与 `native/*` 五模块是 `src/ir/` 与 `src/backend-aarch64/` 内部的文件划分，不另设顶层目录 |
| S-2 | 诊断码：A 组拟 `TD-xxxx`（1xxx–7xxx 按段）；B 组拟 `TD-F-xxx`（F=前端）；C 组拟 `TD-A001`（协程）；D 组拟 `BND-/DT-/MFT-/PKG-/CLI-` | 统一为按域分段的编码（§1.5）：前端 `TD-F-xxx`（B 组全表）、HIR/IR `TD-I-xxx`、原生后端 `TD-N-xxx`、绑定 `BND-xxx`、`.d.t` `DT-xxx`、Manifest `MFT-xxx`、打包 `PKG-xxx`、CLI `CLI-xxx`。A 组的 `TD-xxxx` 方案废止；C 组的 `TD-A001` 改为前端 `TD-F-306` 族（异步方法未展开），不另设 A 段 |
| S-3 | 初始化符号前缀：C 组定 `__td_init_all` / `__td_init_<tu>`；D 组定 `__tie_init` | 统一为 `__td_init_all` / `__td_init_<tu>`（C 组）；D 组 N20 按此修正 |
| S-4 | `--jobs`：A 组定第 1 阶段串行、`--jobs > 1` 报错；D 组按设计 §6.3 写了 fork 进程池并行 | 以 A 组为准：第 1 阶段串行构建，`--jobs > 1` 报错 `CLI-036`；fork 进程池是第 4 阶段的事（设计 §8.1），D 组 §6.3 的并行描述按此修正 |
| S-5 | `complete`：A 组定第 1 阶段只留桩、第 4 阶段实现；D 组给了完整冷启动形态 | 以 A 组为准（设计 §8.1 第 4 阶段含 IDE 服务）：第 1 阶段 `complete` 只留桩，报“第 4 阶段交付”；D 组 §6.4 的形态保留为第 4 阶段接口草案（§7.4），本次不实现 |
| S-6 | 工程文件名：B 组拟 `tiedirect.proj`；D 组拟 `tie.proj` | 统一提案为 `tiedirect.proj`（与项目名一致，避免与 tiec 自身文件重名）；仍是待拍板项（§11 第 2 条），拍板前实现按提案拼写做，改拼写只改解析函数一处 |
| S-7 | `--gc-sections` 缺省值：C 组定默认开；D 组定 `build-apk` 默认开、`build` 默认关 | 采用 D 组的分命令缺省值（`build-apk` 开、`build` 关）；C 组 P8 仍列入待拍板（§11 第 14 条），由用户最终定缺省值 |
| S-8 | 泛型单态化分工：设计 §1.1 称“IR 层单态化”，§2.2 称语义分析期单态化 | 以 B 组 ND-17 为准：语义分析期只做实例化决议与类型检查并登记请求表，HIR 段按表复制类体展开；IR 层只认单态化后的具体类 |
| S-9 | `.d.t` 解析器归属：A 组 N23 定 `.d.t` 用 `binding/` 内专用声明子集解析器（`dt_parser.*`），不复用 `parser`；§5.6 初稿写“与普通 `.t` 同一解析器” | 以 A 组 N23 为准：`.d.t` 用 `binding/dt_parser.*` 专用解析器，只解析声明子集（类/方法/字段声明 + 标记），不复用 `src/parser/`；§5.6 的对应句子按此订正。理由：保 `binding` 不依赖 `parser`（§1.3 依赖分层），`.d.t` 只含声明、无需完整表达式解析器 |
| S-10 | `--language en` 的报错码：D 组 N24 定 `--language` 只接受 `zh`、传 `en` 报错 `CLI-022`；§2.5 已定传 `en` 报 `TD-F-505 暂不支持：英文模式` | 以 §2.5 为准：CLI 接受 `zh|en` 两个值（用法行写法不变）；`--language en` 在语言模式判定入口报 `TD-F-505`（暂不支持类，前端域），不报 `CLI-022`；`CLI-033` 只用于 `zh|en` 之外的值（如 `--language fr`）。D 组 N24 的错误码按此修正，结论（第 1 阶段只接受 `zh`）不变 |

### 0.5 诊断码总规则（全编译器通用）

诊断码形态：`<域>-<序号>`，域见 §0.4 S-2；级别只有 `Error` 与 `Warning` 两种（前端一期只产 `Error`）；文案规则：每条诊断只报一个问题，含“应如何改”的提示；“暂不支持”类文案模板为 `暂不支持：<形态>（第 N 阶段……）`，必须写明阶段号；“已放弃”类文案模板为 `已放弃：<形态>，请改用 <替代形态>`，必须写明替代形态；解析失败只报首错，语义分析收集全部错误清单（JSON 输出）并单独标出首错。终端格式：`<文件>:<行>:<列>: <错误码> <文案>`，下一行缩进 `hint: <提示>`（有 hint 时）；行列 1-based、码点列。

---

## §1 分模块布局

### 1.1 目录树

顶层只放构建入口与工程文件；全部编译器实现在 `src/` 下按段分子目录；测试在 `tests/` 下按段分子目录。`runtime/`（调度器、协程运行时）第 1 阶段不存在，第 4 阶段再建。

```
TieDirect/
├── CMakeLists.txt            # 根构建入口（只列名，不写内容）
├── README.md
├── docs/
│   └── TIEC-DIRECT-COMPILER-DESIGN.md
├── stage0-probes/            # 第 0 阶段探针（已交付，不动）
├── stage1/                   # 本阶段设计（含 drafts/ 各组草稿）
├── src/
│   ├── common/               # 全编译器共用的值类型与工具，无业务语义
│   ├── lexer/                # 词法器 + 关键字注册表
│   ├── parser/               # 解析器 + AST + @code 方案 B 解析器
│   ├── sema/                 # 语义分析（登记 + 标注/检查两遍）+ 语言模式判定
│   ├── hir/                  # HIR 脱糖
│   ├── ir/                   # IR + 校验 + 打印
│   ├── backend-aarch64/      # AArch64 原生后端 + ELF .o 发射
│   ├── backend-dex/          # 第 2 阶段；第 1 阶段只留接口桩
│   ├── binding/              # jar/aar 读取器 + 绑定表 + .d.t 校验
│   ├── manifest/             # Manifest 声明表 + 泛化能力表 + 二进制 XML 生成
│   ├── packaging/            # 链接 + ZIP + 签名 + 内存内自验 + APK 组装
│   └── cli/                  # 命令行入口与 build-apk 编排
└── tests/
    ├── lexer/ parser/ sema/ hir/ ir/
    ├── backend-aarch64/ binding/ manifest/ packaging/
    └── e2e/                  # 端到端：问候程序 .t 输入 + 期望 APK 产物断言
```

约定：每个模块一对文件 `name.h` / `name.cpp`，头文件与实现同目录，不设顶层 `include/`；命名空间 `tiedirect`；构建系统 CMake、C++20、`-Wall -Wextra -Werror`（严格构建 0 警告）。

### 1.2 各目录的模块、职责与对外接口

#### 1.2.1 `src/common/`——共用值类型与工具

| 模块文件 | 职责 |
|---|---|
| `arena.h` | 竞技场分配器：编译期所有树/图节点只从 arena 分配，`Compilation` 析构时整块释放，不逐节点析构 |
| `diagnostics.h` / `.cpp` | 诊断收集器：错误/警告的统一形态、首错模式、JSON 序列化（供 `diagnose` 与 IDE 复用） |
| `source_table.h` / `.cpp` | 源文件表：文件 id → 路径/内容；`SourceLoc`（文件 id + 行 + 列，列按码点计）与 `SourceRange` |
| `utf8.h` / `.cpp` | UTF-8 解码/编码、码点列换算、全角标点归一化（只覆盖逗号/冒号两处，其余全角标点报错） |
| `crypto.h` / `.cpp` | SHA-1、SHA-256、Adler-32（DEX 头校验与 APK 签名共用；不引入外部密码库） |
| `leb128.h` | uleb128 / sleb128 / uleb128p1 编解码（DEX 与 DWARF 共用） |
| `version.h` | 编译器版本号、`kIrVersion` |

```cpp
namespace tiedirect {

struct SourceLoc { uint32_t file = 0; uint32_t line = 1; uint32_t column = 1; };
struct SourceRange { SourceLoc begin; SourceLoc end; };  // 闭区间

struct Diagnostic {
  enum class Level { Error, Warning };
  Level level; std::string code; std::string message;
  SourceRange range; std::string file_path;
};
class Diagnostics {
 public:
  void report(Diagnostic d);
  bool has_errors() const;
  const Diagnostic& first_error() const;          // 首错模式
  std::string to_json() const;                    // 全部错误清单 JSON
 private:
  std::vector<Diagnostic> items_;
};

class Arena {
 public:
  template <typename T, typename... Args> T* make(Args&&... args);
  void reset();  // 整个 Compilation 结束时调用
 private:
  std::vector<std::unique_ptr<char[]>> blocks_;
};

}  // namespace tiedirect
```

#### 1.2.2 `src/lexer/`——词法器

| 模块文件 | 职责 |
|---|---|
| `token.h` | `Token`、`TokenKind` 的定义 |
| `keywords.def` | 关键字注册表数据文件：拼写 → 规范种（中文单语先行，双语后加表行） |
| `keywords.h` / `.cpp` | 注册表加载与查询：拼写查规范种（构建期宏展开为静态只读表） |
| `lexer.h` / `.cpp` | `.t` 文本 → `Token` 流；注解 `@名(参数)` 的词法形态；非法字符/非法全角标点报错 |

```cpp
namespace tiedirect {

enum class TokenKind : uint16_t { EndOfFile, Identifier, IntegerLiteral, StringLiteral, Keyword, /* ... */ };

struct Token {
  TokenKind kind; std::string text;       // 原文（标识符/字面量取原文）
  TokenKind canonical_kind;               // 关键字经注册表归一后的规范种；非关键字等于 kind
  SourceRange range;
};

class Lexer {
 public:
  Lexer(const std::string& source_text, uint32_t file_id, Diagnostics& diags);
  std::vector<Token> tokenize();          // 全量产出 Token 流；失败时 diags 记错并返回已产部分
 private:
  const KeywordRegistry& keywords_;
};

}  // namespace tiedirect
```

#### 1.2.3 `src/parser/`——解析器 + AST + `@code` 方案 B

| 模块文件 | 职责 |
|---|---|
| `ast.h` | 全部 AST 节点类型（类/方法/属性/事件/注解/表达式/控制流/`@code` 的 Code 节点）；每个节点带 `SourceRange` |
| `parser.h` / `.cpp` | 递归下降解析器：Token 流 → AST；解析失败即停，报首错位置；顶级语句模式暂不支持（一期只接受类级源文件） |
| `ast_printer.h` / `.cpp` | AST 文本倾印（测试黄金文件用；不参与编译） |
| `code_b.h` / `.cpp` | `@code` 方案 B 解析器：只接受调用表达式子集（三类形态：单个调用表达式、赋值、`return` 调用/表达式），其余形态报“暂不支持”；独立文件，第 3 阶段由 `code_java.*` 接管，B 的调用节点种类与 A 共用 IR 调用节点 |

```cpp
namespace tiedirect {

struct AstNode { SourceRange range; virtual ~AstNode() = default; };

class Parser {
 public:
  Parser(std::vector<Token> tokens, Arena& arena, Diagnostics& diags);
  AstCompilationUnit* parse();  // 失败返回 nullptr 且 diags 已记首错
};

class CodeBParser {
 public:
  // 输入 @code 块的 Token 子流；输出一条 AstStmt*（调用/赋值/返回三选一）。
  // 非子集形态：返回 nullptr，并在 diags 记“暂不支持”而非语法错误。
  AstStmt* parse_code_block(const std::vector<Token>& tokens, Arena& arena, Diagnostics& diags);
};

}  // namespace tiedirect
```

#### 1.2.4 `src/sema/`——语义分析

| 模块文件 | 职责 |
|---|---|
| `types.h` / `.cpp` | 类型表示：基本类型、类类型、可空 `?`、泛型实例化、函数签名；签名随身携带 |
| `symbol_table.h` / `.cpp` | 符号表：类/包/成员登记；跨 TU 注册表形态预留接口（序列化共享放第 4 阶段） |
| `sema.h` / `.cpp` | 语义分析驱动：第一遍登记（Enter）→ 第二遍标注/检查（Attribute） |
| `type_checker.h` / `.cpp` | 类型检查：名字解析（按 §2.5 顺序，歧义报错）、隐式转换（按 §2.5 顺序表）、运算符重载决议 |
| `conversions.h` / `.cpp` | 隐式转换表与用户定义转换（`@隐式操作("cast")`）的求解 |
| `generics.h` / `.cpp` | 泛型单态化：语义分析期只做实例化决议与类型检查并登记请求表，HIR 段按表展开（§0.4 S-8） |
| `code_b_resolve.h` / `.cpp` | `@code` B 的 `#引用` 求解：引用点解析为 IR 调用引用（原生后端走 JNI，DEX 后端走 invoke；第 1 阶段只接原生侧） |
| `manifest_collect.h` / `.cpp` | 收集 `@附加权限` / `@附加清单` / 能力声明进 Manifest 声明表 |
| `language_mode.h` / `.cpp` | 语言模式判定（见 §2.5） |

```cpp
namespace tiedirect {

class Sema {
 public:
  Sema(AstCompilationUnit* ast, const BindingTable& bindings, Arena& arena, Diagnostics& diags);
  // 两遍走完，返回标注后 AST（同一棵 AST 原地标注，不另产一棵树）。
  // 失败返回 nullptr；泛型实例化产生的新类追加进同一 AST 的类表。
  AstCompilationUnit* run();
  const ManifestDecl& manifest_decl() const;  // 语义分析期收集的 Manifest 声明（只读视图）
};

}  // namespace tiedirect
```

#### 1.2.5 `src/hir/`——HIR 脱糖

| 模块文件 | 职责 |
|---|---|
| `hir.h` | HIR 节点类型：仍是树形、仍带类型，但已无语法糖节点 |
| `hir_builder.h` / `.cpp` | 标注后 AST → HIR 的驱动 |
| `desugar.h` / `.cpp` | 脱糖规则：属性访问 → getter/setter 调用；事件块 → 注册 + 分发表；`@组件配置` → 布局构造代码；`循环` 四形态 → 三种循环；`创建` → 分配 + 字段初始化序列；字符串/数组字面量 → 构造调用 |
| `hir_printer.h` / `.cpp` | HIR 文本倾印（测试用） |

```cpp
namespace tiedirect {

struct HirNode { SourceRange range; const Type* type = nullptr; virtual ~HirNode() = default; };

class HirBuilder {
 public:
  HirBuilder(AstCompilationUnit* annotated_ast, Arena& arena, Diagnostics& diags);
  HirModule* build();  // 脱糖后的 HIR 模块；失败返回 nullptr
};

}  // namespace tiedirect
```

#### 1.2.6 `src/ir/`——IR（本编译器必须新做的核心件）

| 模块文件 | 职责 |
|---|---|
| `ir.h` | IR 定义：`IrModule` / `IrFunction` / `IrBasicBlock` / `IrInstruction` / `IrValue`；每个值带静态类型，每个调用点带完整签名，每个节点带源码位置 |
| `ir_builder.h` / `.cpp` | HIR → IR 线性化：基本块、显式控制流、显式调用（含虚方法分发表）、显式内存操作、装箱/拆箱点 |
| `ir_printer.h` / `.cpp` | IR 文本倾印（测试黄金文件与排错用） |
| `ir_verify.h` / `.cpp` | IR 校验器：类型一致、调用签名完整、控制流可达、寄存器类型；不过即报错，不向后端交付 |

```cpp
namespace tiedirect {

inline constexpr int kIrVersion = 1;  // 改动 IR 指令集须升版并同步两后端

struct IrValue { const Type* type; uint32_t id; };
struct IrInstruction {
  enum class Op : uint16_t { /* Add, Sub, Call, CallVirtual, LoadField, ... */ };
  Op op; std::vector<IrValue> operands; IrValue result;
  const FunctionSignature* call_signature = nullptr;  // 仅调用类指令有值
  SourceRange range;  // 供 DEX 行号映射与原生 DWARF
};
struct IrBasicBlock { uint32_t id; std::vector<IrInstruction> instructions; };
struct IrFunction { std::string name; std::vector<IrBasicBlock> blocks; };
struct IrModule { std::vector<IrFunction> functions; std::vector<IrClass> classes; };

class IrBuilder {
 public:
  IrBuilder(HirModule* hir, Arena& arena, Diagnostics& diags);
  IrModule* build();
};
bool verify_ir(const IrModule& module, Diagnostics& diags);  // 不过即不交付后端

}  // namespace tiedirect
```

#### 1.2.7 `src/backend-aarch64/`——AArch64 原生后端

| 模块文件 | 职责 |
|---|---|
| `aarch64_backend.h` / `.cpp` | 后端驱动：IR → ELF `.o` 字节 |
| `calling_convention.h` / `.cpp` | AAPCS64 调用约定单点定义（参数/返回值布局，沿 Aster `layoutArgs()` 的思路，不搬代码） |
| `isel.h` / `.cpp` | 指令选择：IR 指令 → AArch64 指令序列 |
| `regalloc.h` / `.cpp` | 寄存器分配（线性扫描，一期；临时寄存器池思路） |
| `jni_calls.h` / `.cpp` | JNI 调用序列发射：`GetMethodID` → `Call<Type>Method`；方法 ID 在编译期从绑定表解析并缓存进 JNI 引用表 |
| `elf_writer.h` / `.cpp` | ELF `.o` 发射：`.text` / `.data` / `.rodata` / `.bss` / `.debug_line` / `.debug_info` / `.eh_frame` |
| `dwarf.h` / `.cpp` | DWARF 行号与类型信息发射（IR 节点源码位置即来源） |

```cpp
namespace tiedirect {

struct ObjectFile { std::vector<uint8_t> bytes; std::vector<std::string> exported_symbols; };

class AArch64Backend {
 public:
  AArch64Backend(const IrModule& ir, const BindingTable& bindings, Diagnostics& diags);
  // IR → ELF .o；native 方法按 Java_<包>_<类>_<方法> 导出（供 DEX 载体类回调，F2=A）。
  ObjectFile emit_object();
};

}  // namespace tiedirect
```

#### 1.2.8 `src/backend-dex/`——直接 DEX 后端（第 2 阶段；第 1 阶段只留桩）

第 1 阶段只留 `dex_stub.cpp`：`DexBackend::emit_dex()` 直接报“DEX 后端第 2 阶段交付，暂不支持”；第 1 阶段的 `build-apk` 不含 `.dex`，不留“空 DEX”假产物。第 2 阶段再实现：`dex_backend.*`（驱动）、`dex_emit.*`（文件布局发射，写盘前自验）、`dex_verify.*`（独立校验，零共用代码）、`dex_debug.*`（`debug_info_item` 状态机与行号映射文件）、`carrier_templates.*`（回调载体类模板）。

```cpp
namespace tiedirect {

struct DexFile { std::vector<uint8_t> bytes; uint32_t method_ref_count = 0; uint32_t field_ref_count = 0; };

class DexBackend {
 public:
  DexBackend(const IrModule& ir, const BindingTable& bindings, Diagnostics& diags);
  DexFile emit_dex();  // S1 桩：报未实现；S2：单 DEX + 引用计数器（超 65,536 即报错）
};

}  // namespace tiedirect
```

#### 1.2.9 `src/binding/`——jar/aar 读取器 + 绑定表 + `.d.t` 校验

| 模块文件 | 职责 |
|---|---|
| `zip_reader.h` / `.cpp` | ZIP 中央目录枚举与内存解包（不落盘；AAR 先取 `/classes.jar` 再解一层） |
| `class_file.h` / `.cpp` | class 文件解析：`0xCAFEBABE` 校验、常量池 17 种 tag 解码、字段/方法/`Signature`/`InnerClasses` 抽取 |
| `descriptor.h` / `.cpp` | JVMS 描述符解析（基本类型字母、`L...;`、`[...`、`V`）→ 类型表；与 DEX 类型描述符同一字母表 |
| `binding_table.h` / `.cpp` | 绑定信息表：类记录（全限定名、父类、接口、字段表、方法表、常量值、来源 jar/aar、class major）；查询接口 |
| `r_table.h` / `.cpp` | R.txt 读表：按 Chromium 正则整行匹配；资源 ID 打包期统一编号（第 3 阶段） |
| `dt_parser.h` / `.cpp` | `.d.t` 声明子集解析器（只解析声明，不复用 parser——保 binding 不依赖 parser） |
| `dt_validator.h` / `.cpp` | `.d.t` 逐项校验：声明的每个方法/字段按“类名 + 方法名 + 描述符”对绑定表核对，对不上即编译期报错 |
| `dependency.h` / `.cpp` | `@外部依赖库` 解析：路径、目录展开、`不打包`、`排除` |

```cpp
namespace tiedirect {

struct BindingMethod { std::string name; std::string descriptor; bool is_static = false; /* ... */ };
struct BindingClass {
  std::string binary_name; std::string super_name; std::vector<std::string> interfaces;
  std::vector<BindingMethod> methods; /* 字段表、常量值略 */
  uint16_t class_major = 0; std::string source_archive;  // 来源 jar/aar，供重复类报错指明路径
};

class BindingTable {
 public:
  // 读 jar/aar（扁平声明，逐个显式列出；传递依赖一期不解析）。
  // 过滤：class major > 52 即报错；重复类逐字节相同去重、不同即报错。
  static BindingTable load(const std::vector<std::string>& archives, Diagnostics& diags);
  const BindingClass* find_class(const std::string& binary_name) const;
  const BindingMethod* find_method(const std::string& class_name, const std::string& name,
                                   const std::string& descriptor) const;
};

// .d.t 校验：声明须逐项对 class 文件校验（设计 §4.2），不对上即报错。
bool validate_dt_file(const std::string& dt_path, const BindingTable& bindings, Diagnostics& diags);

}  // namespace tiedirect
```

#### 1.2.10 `src/manifest/`——Manifest 声明表 + 生成

| 模块文件 | 职责 |
|---|---|
| `manifest_decl.h` | `ManifestDecl`：权限集、组件声明、queries、uses-sdk、application 属性、原始清单片段（结构化节点，非原样透传字符串） |
| `capabilities.h` / `.cpp` | 能力名 → 声明清单的映射表（开放扩展，加能力只加表行；不再是 4 个硬编码 tick）；以 `capabilities.def` 数据文件存放，不硬编码 |
| `manifest_gen.h` / `.cpp` | 声明表 → 二进制 XML（AXML）字节 |
| `axml.h` / `.cpp` | 二进制 XML 写器（manifest → uses-sdk → uses-permission/queries → application → activity → meta-data + intent-filter） |
| `manifest_check.h` / `.cpp` | 打包自查：声明了能力但缺对应权限/queries 即报错；载体类在 DEX 里缺失即报错（第 2 阶段启用）；AAR 的 minSdk 高于 app 即报错 |

```cpp
namespace tiedirect {

struct ManifestDecl {
  std::vector<std::string> permissions;      // @附加权限 收集
  std::vector<ManifestComponent> components; // 载体类与应用组件（编译器自动生成 + @附加清单）
  std::vector<ManifestNode> raw_nodes;       // @附加清单 的结构化节点（已校验，非原文透传）
  int min_sdk = 26; int target_sdk = 35;     // Q4 已定
};

std::vector<uint8_t> generate_manifest_axml(const ManifestDecl& decl,
                                            const BindingTable& bindings,
                                            Diagnostics& diags);

}  // namespace tiedirect
```

#### 1.2.11 `src/packaging/`——链接 + 打包 + 签名

| 模块文件 | 职责 |
|---|---|
| `artifact.h` | 产物形态：`ObjectFile` / `SharedLibrary` / `DexFile` / `ApkFile`（字节 + 指纹） |
| `linker.h` / `.cpp` | `.o` → `.so` 链接：`--gc-sections`，根符号集见 §4.5；`--gc-keep` 可加根 |
| `zip_writer.h` / `.cpp` | ZIP 组装：`.so` 按页对齐（4096 或 16384） |
| `signer.h` / `.cpp` | 签名 v1（JAR/PKCS#7）+ v2+v3（APK Signing Block，v3 复用 v2 的 content digest）；RSA PKCS#1 v1.5 + SHA-256；debug 密钥首次自动生成并复用，release 须自带 `--keystore/--cert`、编译器绝不代造 |
| `apk_verify.h` / `.cpp` | 内存内自验 v1+v2+v3；不过即报错，不写盘 |
| `packaging.h` / `.cpp` | 打包驱动：`.so` + 资源 + Manifest → APK（第 1 阶段无 `.dex`） |

```cpp
namespace tiedirect {

struct SharedLibrary { std::vector<uint8_t> bytes; };
struct ApkFile { std::vector<uint8_t> bytes; std::string sha256; };

class Packaging {
 public:
  Packaging(const SharedLibrary& so, const ManifestDecl& decl,
            const std::vector<uint8_t>& manifest_axml, Diagnostics& diags);
  // S1：.so + 资源 + Manifest → ZIP → 签名 → 内存内自验 → APK。
  // .dex 参数第 2 阶段再接（S1 的 build-apk 不含 DEX）。
  ApkFile build_apk();
};

}  // namespace tiedirect
```

#### 1.2.12 `src/cli/`——命令行入口与编排

| 模块文件 | 职责 |
|---|---|
| `main.cpp` | 入口：只做参数分发，不含编译逻辑 |
| `options.h` / `.cpp` | 参数解析（`--capability`、`--jobs`、`--verbose`、`--strip`/`--no-strip`、`--gc-sections`/`--no-gc-sections`、`--gc-keep`，语义与 Aster 一致；`--jobs > 1` 在第 1 阶段报错，见 §0.4 S-4） |
| `driver.h` / `.cpp` | `Compilation` 编排：按 §1.3 的管线顺序驱动各段，拥有 `Arena` 与 `Diagnostics`，是各段产物所有权的总持有者 |
| `cmd_new.h` / `.cpp` | `new --apk`：建工程，建工程时即生成调试密钥 |
| `cmd_build.h` / `.cpp` | `build` / `build-apk`：端到端构建；`--verbose` 每行刷盘，结尾体积小结 |
| `cmd_diagnose.h` / `.cpp` | `diagnose`：只报首错（复用 `Diagnostics::first_error`） |
| `cmd_complete.h` / `.cpp` | 第 1 阶段桩：`complete` 报“第 4 阶段交付”（接口形态见 §7.4，S1 不实现） |
| `cmd_verify_apk.h` / `.cpp` | `verify-apk`：盘上复核，与内存内自验共用 `verifyApkBytes` |

```cpp
namespace tiedirect {

// 一次编译的总持有者：拥有 Arena、Diagnostics、各段产物。
class Compilation {
 public:
  explicit Compilation(DriverOptions options);
  Arena& arena();
  Diagnostics& diagnostics();
  int run_build_apk();  // 0 成功；非 0 时 diagnostics 已记首错与全部错误清单
 private:
  Arena arena_;
  Diagnostics diags_;
};

}  // namespace tiedirect
```

### 1.3 依赖图

分层（上层可依赖下层，同层之间除注明外不得互相依赖，下层永远不得依赖上层）：

```
第 5 层（编排）   cli
第 4 层（产物）   packaging ──► manifest, backend-aarch64（产物类型）, common
第 3 层（后端）   backend-aarch64, backend-dex ──► ir, binding（只读查询）, common
第 2 层（中间）   ir ──► hir, common
                 hir ──► parser（AST 类型）, common
                 sema ──► parser, binding, manifest（仅 ManifestDecl 类型）, common
第 1 层（前端）   parser ──► lexer, common
                 binding ──► common（只依赖 common，不依赖 parser/sema）
第 0 层（基础）   lexer ──► common
                 common（不依赖任何 src/ 子目录）
```

依赖表（“A → B”读作“A 依赖 B”）：

| 模块 | 依赖（可 include 其公开头文件） | 说明 |
|---|---|---|
| `cli` | 全部模块（编排需要） | 唯一可以依赖全部模块的目录；但不得把编译逻辑写进 cli |
| `packaging` | `manifest`、`backend-aarch64`（仅产物类型 `ObjectFile`/`SharedLibrary`）、`common` | 不依赖 `ir`/`hir`/`parser`/`sema`：打包只消费产物字节，不理解 IR |
| `manifest` | `binding`（资源表/R.txt 查询）、`common` | 生成期读绑定表的资源信息；不依赖 `sema`（声明表由 `sema` 以值传入） |
| `backend-aarch64` | `ir`、`binding`（只读查询）、`common` | 只消费 IR，不重新理解源码；不依赖 `hir`/`parser`/`sema` |
| `backend-dex` | `ir`、`binding`（只读查询）、`common` | 与原生后端同一约束；S1 只有桩 |
| `ir` | `hir`、`common` | 不依赖 `parser`/`sema`：IR 只认 HIR |
| `hir` | `parser`（AST 类型）、`common` | 不依赖 `sema`：标注信息已写回 AST 节点，HIR 只读节点上的标注 |
| `sema` | `parser`、`binding`、`manifest`（仅 `manifest_decl.h` 一个头文件）、`common` | 对 `manifest` 的依赖是唯一的跨层类型依赖，且只限类型头文件，不得调 `manifest_gen` |
| `parser` | `lexer`、`common` | 不依赖 `sema`/`binding`：解析期不做名字解析 |
| `binding` | `common` | 只依赖 `common`；不得依赖 `parser`（`.d.t` 用自带声明子集解析器） |
| `lexer` | `common` | 不依赖任何其他段 |
| `common` | （无） | 不依赖任何 `src/` 子目录 |

**禁止反向依赖的规则（6 条）：**

1. 下层模块不得 include 上层模块的任何头文件（`common` 不得 include `lexer`；`lexer` 不得 include `parser`；`ir` 不得 include 任何后端；后端不得 include `packaging`/`cli`）。
2. 后端（`backend-aarch64`、`backend-dex`）不得 include `parser`/`sema`/`hir` 的头文件：后端只消费 IR；违反即两个后端语义一致性的保证作废。
3. `binding` 不得依赖 `parser`/`sema`/`hir`/`ir`：绑定表是数据，不是代码；`.d.t` 解析不得复用完整解析器。
4. `parser` 不得依赖 `sema`：解析失败与语义错误分属两段，解析器不得为通过语义检查而放宽语法。
5. 同层模块之间不得互相依赖，例外只有两处：`sema` → `manifest` 仅限 `manifest_decl.h` 类型头文件；`packaging` → `backend-aarch64` 仅限产物类型头文件。例外之外的同层 include 一律禁止。
6. `cli` 不得包含编译逻辑：`cli` 只做参数解析与 `Compilation` 编排调用；任何一段的算法不得以“图方便”写进 `cli`。

检查方式：每个子目录一个 `CMakeLists.txt` 只列本目录可 include 的目录白名单；CI 增量检查 include 图，违反禁令即构建失败（检查脚本本身是第 1 阶段实现工作的一部分，见 §9 W14）。

### 1.4 实现语言 C++ 的理由与改语言的代价

1. **与 tiec / Aster 同路**：tiec 本人是 C++ 实现（`libtiec_shared.so`，C++ 命名空间 `tiec`）；Aster 编译器是 C++（单文件 `aster.cpp` 44,980 行）。新编译器复用的是这两者的思路与已验证形态（调用约定单点定义、打包自研、失败关闭的缓存哲学），同语言使“思路复用”不必跨语言翻译，出了问题能直接对照 Aster 的对应位置定位。
2. **AArch64 / ELF / DEX 全是字节操作**：三个产物的核心工作是按格式手册逐字节拼结构（ELF 节头、DEX 的 id 表与 LEB128、APK Signing Block）。C++ 对字节、位域、对齐、端序的控制是直接的，无需经过一层运行时或 FFI；第 0 阶段探针已用 Python 验证了格式逻辑，但探针是“验证格式”的脚本，不是编译器本体——本体要的是可交付的、零外部依赖的二进制。
3. **性能**：编译器是高频调用的工具（增量构建毫秒级是 Aster 线已立的目标形态）；C++ 无 GC、无解释器启动成本，fork 进程池并行（第 4 阶段）与内容哈希缓存都建立在“进程启动便宜、内存布局可控”的前提上。
4. **无运行时依赖**：产物是一个静态可执行文件，不依赖 JVM、.NET 运行时、Python 解释器或包管理器；与“编译器直接编译、不经过别的编译器/工具链”的原则一致。打包签名（RSA PKCS#1 v1.5 + SHA-256）与 ZIP/AXML 全部自研，进一步保证了这一点。

若改语言的代价：Rust——全部模块重写，收益（内存安全、现代包管理）与本编译器的主要风险（IR 语义、DEX 格式、JNI 边界）无关，且失去与 Aster/tiec 代码形态的直接对照；Go——运行时（GC、goroutine 调度器）随编译器分发，字节操作须经库转一手，fork 进程池与信号处理形态与 C++ 路线不同；Zig / 其他系统语言——生态与工具链（调试器、真机交叉编译）未经本项目验证；Python / Java / Kotlin——直接违反原则 1（编译器本体依赖解释器或 JVM），且毫秒级增量目标无从谈起。**结论：语言维持 C++，不改。** 两项曾考虑已否决的想法（记录，供用户复核）：（a）“IR 与后端用 Rust 写、前端用 C++ 写”的混合语言方案——否决，IR 交接要跨 FFI，`Arena` 所有权模型跨语言无法统一；（b）“第 0 阶段探针的 Python 脚本直接转正为编译器部件”——否决，探针的结论（自验 75/75、独立校验 97/97、section 核查 56/56）转正为校验清单，不是代码复用。

### 1.5 模块间交接的数据结构

总原则：**每个交接物有且仅有一个拥有方；其余段只持非拥有指针或只读引用；拥有方随 `Compilation` 析构而释放。**

| 交接物 | 形态 | 生产者 | 消费者 | 拥有方 | 只读方 |
|---|---|---|---|---|---|
| Token 流 | `std::vector<Token>`（关键字已由注册表归一为规范种） | `Lexer::tokenize()` | `Parser`（唯一）；`CodeBParser` 消费 Token 子流 | `Compilation` | `Parser`、`CodeBParser`（不得改写 Token；归一化只在词法器内做） |
| AST（未标注）与标注后 AST | 树形节点，全部由 `Arena` 分配，每个节点带 `SourceRange` | `Parser::parse()`；`Sema::run()` 原地标注，不另产一棵树 | `Sema`（标注）、`HirBuilder`（只读标注后 AST） | `Compilation` 的 `Arena` | `HirBuilder` 及之后的所有段；泛型单态化产生的新类在 `Sema` 内追加进同一 AST 的类表，`Sema` 返回后类表冻结 |
| HIR | 树形节点，仍带类型，已无属性、事件、组件配置、`循环` 四形态、`创建` 等语法糖节点 | `HirBuilder::build()` | `IrBuilder`（唯一） | `Compilation` 的 `Arena` | `IrBuilder`（不得回写 HIR；脱糖缺口在此段报错，不留到 IR） |
| IR | 线性化三地址形态（非 SSA，一期）：`IrModule{functions, classes}`，`IrFunction{blocks}`，`IrBasicBlock{instructions}`，`IrInstruction{op, operands, result, call_signature, range}`；每个值带静态类型，每个调用点带完整签名，每个节点带源码位置 | `IrBuilder::build()`；`verify_ir()` 校验通过后才交付后端 | `AArch64Backend`、`DexBackend`（第 2 阶段）、`IrPrinter`（测试） | `Compilation` 的 `Arena` | 两个后端（后端不得改写 IR；寄存器分配、指令选择状态存在后端自己的结构里，不写回 IR） |
| 绑定表 | `BindingTable`：每类一条记录——全限定类名、父类、接口、字段表、方法表、常量值、来源 jar/aar、class major | `BindingTable::load()`（读 jar/aar 的 class 文件；第 1 阶段只读，不缓存到盘——缓存放第 4 阶段） | `Sema`、`AArch64Backend`、`DexBackend`（第 2 阶段）、`ManifestGen`、`DtValidator` | `Compilation` | 全部消费者（`load()` 返回后冻结；任何段不得向表里写新记录——`.d.t` 校验只读表，不补表） |
| Manifest 声明表 | `ManifestDecl`：权限集、组件声明、queries、uses-sdk、application 属性、`@附加清单` 的结构化节点 | `Sema` 内的 `manifest_collect` + `capabilities` 表 + 编译器自动生成的载体类组件声明 | `ManifestGen`、`ManifestCheck`、`Packaging` | `Sema`（收集器内）；`Sema::run()` 返回后以值移交给 `ManifestGen`，此后冻结 | `ManifestGen`、`ManifestCheck`、`Packaging` |
| 产物（`.o` / `.so` / APK） | `ObjectFile`（ELF 字节 + 导出符号表）、`SharedLibrary`、`.dex`（第 2 阶段）、AXML、`ApkFile`（ZIP 字节 + SHA-256 指纹） | 各段 `emit/build` 入口 | 下一段 | `Compilation`（字节 vector），直到 APK 写盘 | — |

产物交接规则：各段之间只传字节 vector 与产物结构体，不传文件路径（中间产物不落盘；只有最终 APK 写盘）。第 1 阶段的 `build-apk` 不含 `.dex`（F2=A 且 DEX 后端第 2 阶段交付）；`Packaging` 的 `.dex` 参数第 2 阶段再接，不在第 1 阶段留“空 DEX”假产物。

Manifest 声明三层合并顺序：源码声明 > 能力表 > 组件自动生成；冲突时高优先级胜出，低优先级同名声明丢弃并记警告（不静默覆盖）。事件编号：类内从 1 顺序编号，跨类用“类 + 编号”双键（设计 §6.1 的提案定稿为第 1 阶段规则）。

`kIrVersion = 1`；IR 指令集改动须升版并同步两后端 + 校验器 + 打印器（风险见 §9 R2）。

---

## §2 前端细化

### 2.1 关键字注册表形态

关键字不是硬编码在词法器里的 `if/else` 链，而是**一张数据表**：每行一个拼写 → 一个规范种（`KeywordKind`）→ 一个语言标记。词法器读标识符文本后只查表，查到即关键字 Token，查不到即普通标识符 Token。英文孪生关键字以后只加表行，不改词法器。

数据表行形态（沿用 Aster `src/cn_keywords.def` 的 `ASTER_KEYWORD("拼写", "规范种", 语言)` 三元组思路，宏名改用 `TIE_KEYWORD`）：

```cpp
// keywords.def —— 每行一条，全表唯一确定；拼写列不得重复。
// 列 1：源码拼写（UTF-8 字面量）；列 2：规范种（KeywordKind）；列 3：语言（Zh / En）。
TIE_KEYWORD("包名",   PackageKw, Zh)
TIE_KEYWORD("类",     ClassKw,   Zh)
TIE_KEYWORD("方法",   MethodKw,  Zh)
TIE_KEYWORD("如果",   IfKw,      Zh)
TIE_KEYWORD("循环",   LoopKw,    Zh)
// ……全表见 §2.2；一期只有 Zh 行。
```

规范种枚举（草案，与 §2.2 的表一一对应）：`PackageKw, ClassKw, InheritKw, VarKw, ConstKw, WeiKw, ThisKw, SuperKw, BelongsKw, CreateKw, ReturnKw, EndKw, PropertyKw, EventKw, DefineEventKw, SubscribeEventKw, MethodKw, PropReadKw, PropWriteKw, MatchKw, CaseKw, IfKw, ThenKw, ElseKw, AndKw, OrKw, LoopKw, BreakKw, ContinueKw, AwaitKw, TrueKw, FalseKw, EmptyKw, BoolTypeKw, Unknown`。

要点：

- **一表两用**：同一张表既驱动词法器（拼写 → 种），也驱动补全与诊断（种 → 拼写列表，由注册表反向导出；IDE 服务的关键字候选种直接取本表，不另维护一份关键字清单）。
- **表是编译期数据**：`keywords.def` 在构建期由宏展开生成一张静态只读表（`std::array` + 排序后的查找结构），运行时不读文件、不做动态注册；不接受用户自定义关键字（自定义关键字须改表重编，不属于语言功能）。
- **拼写列唯一**：同一拼写不得对应两个种；构建期静态断言检查重复拼写，重复即构建失败（不是编译期诊断）。
- **`逻辑型` 的特殊性**：语法.md“关键字”节没有 `逻辑型`，但设计 §1.4 与用户 2026-11-24 的决定明确 `逻辑型` 是关键字、`布尔` 是普通标识符。本设计以设计文档与用户决定为准：`逻辑型` 进注册表（种 `BoolTypeKw`），`布尔` 不进表（普通标识符）。两者冲突时以本条为准。
- **类型名不进关键字表**：`文本`、`整数`、`小数`、`数字`、`对象` 等基本类型名是普通标识符，在语义分析期由内置类型表解析；只有 `逻辑型` 例外。这样类型名可被用户同名遮挡时按名字解析规则处理，不由词法器抢占。

注册表接口草案：

```cpp
// keyword_registry.h
enum class LanguageTag : uint8_t { Zh, En };

struct KeywordEntry {
  std::string_view spelling;   // 源码拼写（UTF-8）
  KeywordKind kind;            // 规范种
  LanguageTag language;        // Zh（一期只有 Zh 行；En 行后加）
};

// 编译期生成的静态表；运行时只读。
const KeywordEntry& keywordTable();            // 返回全表（按拼写排序）
std::optional<KeywordKind> lookupKeyword(
    std::string_view spelling, LanguageTag lang); // 查不到即普通标识符
std::string_view keywordSpelling(KeywordKind kind, LanguageTag lang);
// 反向导出：IDE 补全的关键字候选种直接取 keywordTable()，不另维护清单。
```

加载时机：注册表是编译期静态表，随编译器二进制一起生成；编译器启动时不读盘、不做动态加载；每次编译共享同一张只读表，无需按文件重建（语言模式只决定查表时用哪组语言行，不决定表的存在与否）。

**大小写**：中文关键字无大小写问题，不做任何大小写折叠。用户标识符**大小写敏感**（ASCII 标识符 `Foo` 与 `foo` 是两个不同标识符）。英文孪生关键字以后加入时，沿用 Aster D-04 规则：注册大小写不敏感、规范拼写小写（查表前把 ASCII 拼写折叠为小写再查；`IF`、`If`、`if` 同一义）。该规则只适用于英文关键字行，不适用于用户标识符。

**全角标点归一化**（设计 §2.2 已定范围，写死实现形态；只覆盖三处，其余报错）：

| 全角码点 | 归一化为 | 说明 |
|---|---|---|
| U+FF0C 全角逗号 `，` | `,` U+002C | 与 Aster `cn_lexer.cpp:428-434` 实测一致 |
| U+3001 顿号 `、` | `,` U+002C | 与 Aster 同处实测一致 |
| U+FF1A 全角冒号 `：` | `:` U+003A | 与 Aster 同处实测一致 |

规则：归一化只发生在**标点分词位置**，标识符与字符串字面量内部的全角标点**不**归一化（字符串内容原样保留；标识符内出现全角标点即按非法字符处理）。其余一切非 ASCII 标点（全角括号 `（）`、全角引号 `“”`、全角分号 `；`、全角问号 `？`、全角感叹号等）**一律报错，不静默替换**。诊断：`TD-F-101 不支持的源码字符 U+XXXX（第 L 行第 C 列，码点列）：全角标点只允许 ，/、/： 三处归一化，其余请用半角标点`。码点以 4 位以上大写十六进制输出。归一化是无损可溯的：归一化后的 Token 仍记录原始码点与原始列宽，诊断与 IDE 位置换算用原始位置。

**CJK 标识符规则**（依据：语法.md“标识符”节“支持中文、英文、下划线和其他 Java 标识符字符规则允许的字符”）：标识符 = 首字符 + 零个或多个后续字符，按 Unicode 码点切分（UTF-8 解码后按码点判定，不按字节判定）：首字符为 Unicode 通用类别 `L*`（含 CJK 表意文字 U+4E00–U+9FFF、U+3400–U+4DBF、U+20000–U+2A6DF 等扩展区，含拉丁字母）或 `_`（U+005F），数字、`$`、全角字符不得作首字符；后续字符为 `L*`、`Nd`（十进制数字；全角数字 U+FF10–U+FF19 不得进入标识符）、`Mn`、`Mc`、`Pc`（含 `_`）、`$`（U+0024，仅后续位置，兼容 Java 标识符规则）。**全角字符一律不得进入标识符**：标识符内出现任何全角字符（全角字母、全角数字、全角下划线 U+FF3F 等）即报 `TD-F-102 非法标识符字符 U+XXXX`，不静默转半角。`$属性名` 只在 `@组件配置` 的属性表内解析为“父布局提供的属性”引用，不作普通标识符；普通代码位置写 `$权重` 即按标识符规则处理（首字符 `$` 非法，报 TD-F-102）。词法器先按上述规则切出最长标识符，再查注册表；命中即关键字 Token，未命中即标识符 Token。关键字不得用作标识符（变量名、方法名、类名、参数名、属性名、事件名、泛型参数名均不得与任一已注册关键字拼写相同，违者语义分析期报 `TD-F-301 关键字不可用作标识符`——词法器不拦截，由语义分析在登记时统一报错）。`包名.类名` 由标识符 + `.` 连接；`.` 两侧不得留空（`示例..类型`、`示例.` 均报解析错误）。

**源码位置**（设计 §2.2 已定：文件 / 行 / 列，码点列）：

```cpp
// source.h
struct Position {
  uint32_t file_id;     // 源文件在本次编译中的编号（0-based，内部用）
  uint32_t line;        // 1-based 行号
  uint32_t column;      // 1-based 列号，按 Unicode 码点计（不是字节列）
  uint32_t byte_offset; // 0-based 字节偏移；仅内部用，永不出现在诊断文本里
};

struct SourceRange {
  Position start;       // 含
  Position end;         // 含最后一个码点（闭区间，便于 IDE range 换算）
};

struct SourceFile {
  uint32_t file_id;
  std::string path;          // 工程相对路径（诊断与 #sys<source> 用此串）
  std::string absolute_path; // 仅内部用（读盘、缓存键）
  std::string text;          // UTF-8 原文（归一化不改原文）
  std::vector<uint32_t> line_starts; // 每行首字节偏移（行号换算用）
};
```

规则：行列均 1-based；列按**码点**计（一个汉字 1 列、一个 ASCII 字符 1 列、一个 emoji 按码点数计列，不按显示宽度计）。换行只认 `\n`；`\r\n` 在读盘时统一把 `\r` 剥离为行尾空白（不计入列），孤立 `\r` 报错 `TD-F-103 非法换行符`。每个 Token 带 `SourceRange`；每个 AST 节点带 `SourceRange`（节点范围 = 从首 Token 起始到末 Token 结束，含全部子节点；空方法体等无内容节点的范围取其声明 Token 的范围）。诊断文本里的位置一律写 `文件:行:列`（行列 1-based，码点列）；IDE 接口需要 0-based 行列时，由 IDE 服务层在输出时换算，前端内部永远 1-based。文件路径在诊断里写工程相对路径；工程外文件（标准库、绑定声明）写其登记的逻辑路径，不写绝对路径。

### 2.2 中文关键字表初稿（第 1 阶段）

共 34 行（33 行取自语法.md“关键字”节原文 + 1 行 `逻辑型`）。`用途` 列只写该关键字在第 1 阶段的产生式落点；“保留”表示注册但第 1 阶段无产生式。

| # | 拼写 | 规范种 | 用途（第 1 阶段） |
|---|---|---|---|
| 1 | 包名 | `PackageKw` | 文件首部包声明 |
| 2 | 类 | `ClassKw` | 类声明 |
| 3 | 继承 | `InheritKw` | 保留：第 1 阶段无产生式，继承只用 `:` 形态 |
| 4 | 变量 | `VarKw` | 变量声明 |
| 5 | 常量 | `ConstKw` | 常量声明 |
| 6 | 为 | `WeiKw` | 保留：第 1 阶段无产生式 |
| 7 | 本对象 | `ThisKw` | 当前对象表达式 |
| 8 | 父对象 | `SuperKw` | 父类对象表达式 |
| 9 | 属于 | `BelongsKw` | 类型判断表达式 |
| 10 | 创建 | `CreateKw` | 创建对象表达式 |
| 11 | 返回 | `ReturnKw` | 返回语句 / 单行方法 `= 返回 …` |
| 12 | 结束 | `EndKw` | 全部块的关闭关键字（须带关闭种类，见 §2.6） |
| 13 | 属性 | `PropertyKw` | 保留：第 1 阶段无产生式 |
| 14 | 事件 | `EventKw` | 事件处理块 |
| 15 | 定义事件 | `DefineEventKw` | 定义事件声明 |
| 16 | 订阅事件 | `SubscribeEventKw` | 订阅事件表达式语句 |
| 17 | 方法 | `MethodKw` | 方法声明 |
| 18 | 属性读 | `PropReadKw` | 属性读声明 |
| 19 | 属性写 | `PropWriteKw` | 属性写声明 |
| 20 | 假如 | `MatchKw` | 多分支匹配 |
| 21 | 是 | `CaseKw` | `假如` 的分支头 |
| 22 | 如果 | `IfKw` | 条件 |
| 23 | 则 | `ThenKw` | `如果 条件 则` 的可选分隔符 |
| 24 | 否则 | `ElseKw` | `否则` / `否则 条件`（else-if 形态是 `否则` 后接条件表达式，不另设关键字） |
| 25 | 且 | `AndKw` | 逻辑与（与 `&&` 同义） |
| 26 | 或 | `OrKw` | 逻辑或（与 `\|\|` 同义） |
| 27 | 循环 | `LoopKw` | 循环四形态 |
| 28 | 退出循环 | `BreakKw` | 退出循环语句 |
| 29 | 跳过循环 | `ContinueKw` | 跳过循环语句 |
| 30 | 等待 | `AwaitKw` | 等待表达式（第 1 阶段只接受标注，不展开，见 §2.3） |
| 31 | 真 | `TrueKw` | 逻辑真字面量 |
| 32 | 假 | `FalseKw` | 逻辑假字面量 |
| 33 | 空 | `EmptyKw` | 作值即 null、作类型即 void（与 Aster 的 `空` 三用对齐） |
| 34 | 逻辑型 | `BoolTypeKw` | 逻辑型类型名（设计 §1.4 定为关键字；语法.md 关键字表无此项，以设计为准） |

注：`定义事件`、`订阅事件`、`属性读`、`属性写`、`退出循环`、`跳过循环`、`本对象`、`父对象` 是**多字关键字**：词法器按最长标识符切分后整词查表，不按单字切分；源码里 `定义 事件`（中间有空格）不是关键字，是两个标识符。`否则 条件`（else-if）不设独立关键字：解析器在 `否则` 后若出现条件表达式即按 else-if 处理。`则` 是可选分隔符，解析器接受有 / 无两种写法，不产生 AST 节点；`则` 出现在其他位置即解析错误。**保留关键字**（`继承`、`为`、`属性`）：已注册进表，第 1 阶段无产生式。源码中出现它们作标识符时报 `TD-F-301`；出现在表达式 / 声明位置但无产生式可接时，解析器报首错 `TD-F-201`（文案要点：`关键字“继承”在第 1 阶段无对应语法，继承请用“类 子类: 父类”形态`）。保留而不删除的原因：语法.md 关键字表有此三项，删表行会让旧代码的报错从“无此语法”变成“未知标识符”，诊断质量下降；且后阶段可能启用。**注解名不是关键字**：`@静态` 等注解名是 `@` + 标识符（可含 `.` 的完整名称），不进关键字注册表；未知注解名在 Enter 遍报 `TD-F-303 未知注解“@名”`。一期不注册任何英文关键字；英文孪生关键字以后只加 `TIE_KEYWORD(..., En)` 表行。

### 2.3 第 1 阶段必须支持的语法点清单

下表按设计 §1.1“采用”部分的顺序排列；每行写语义要点与落点（进 AST 哪种节点）。未在任务清单内但为实现清单所必需的相邻语法点（变量 / 常量 / 创建 / 返回 / 交换 / 多元表达式 / 数组字面量 / 字面量）一并列出，标 `▲`。

| # | 语法点 | 语义要点（1–2 行） | AST 落点 |
|---|---|---|---|
| 1 | 包名 `包名 示例.子包` | 可选；一文件最多一次，须在文件首部、任何声明之前；无包声明也可编译 | `PackageDecl{name: QualifiedName}`（`SourceFile` 首节点） |
| 2 | 导入（新增） | 设计 §1.3 的补齐：`导入` 语句形态待拍板（见 §11 第 1 条）；解析顺序同文件 → 同包 → 显式导入 → 全限定名 | `ImportDecl{target, is_symbol}`（`SourceFile` 节点，仅包名之后） |
| 3 | 类 `类 名 … 结束 类` | 类体含变量 / 常量 / 方法 / 属性读写器 / 事件定义 / 事件处理块 / 嵌入式代码；类级注解见 #39 | `ClassDecl{name, generic_params, base, members[]}` |
| 4 | 单继承 `类 子类: 父类` | `:` 在类头位置是继承分隔符；单继承；父类须为已登记类或绑定类；循环继承报错 | `ClassDecl.base: TypeRef`（`:` 不产生独立节点） |
| 5 | 泛型 `类 容器<T, U = 文本>` | 泛型参数可带默认类型；实例化 `集合<文本>`、`键值表<文本, 整数>`；单态化分工见 §2.6 | `GenericParam{name, default_type?}`；`TypeRef{generic_args[]}` |
| 6 | 方法 `方法 名(参数): 返回类型 … 结束 方法` | 无返回值可省略返回类型；返回类型用 `:`；单行 `=` 返回（见 #8）；`...` 占位方法无方法体（见 #9） | `MethodDecl{name, params[], return_type?, body?, is_single_line}` |
| 7 | 默认参数 | 形参可带默认值 `宽度: 整数 = 100`；调用点由语义分析填充（学 tiec `ImplicitAction`）；支持尾部省略与空位 `设置大小(, 300)`（规则见 §2.6） | `Param{name, type, default_expr?}`；调用点 `CallExpr` 在 Attribute 遍补全为 `CallExpr{filled_args[]}` |
| 8 | 单行方法 `方法 取数量(): 整数 = 10` | `=` 后是返回表达式；已是 `返回 …` 时不重复包装；`=` 后可接 `code …`（只走 §2.4 的 B 子集） | `MethodDecl{body: SingleLineReturn{expr}}` |
| 9 | 占位方法 `方法 外部方法(): 整数 = ...` | `...` 表该方法禁止输出，常用于外部方法或占位声明；登记为声明，不进 IR | `MethodDecl{body: EllipsisPlaceholder}` |
| 10 | 运算符重载 | 方法名可用运算符：`= == != < > <= >= ? + - * / ^ %`；`=` 重载要求静态且返回当前类；`?` 作“是否含指定键”的二元运算符 | `MethodDecl{name: OperatorName, is_operator}`；调用点按重载决议改写 |
| 11 | `[]` / `[]=` 重载 | 读重载恰一个参数，写重载恰两个参数；读走索引表达式，写走索引赋值 | `MethodDecl{name: IndexRead/IndexWrite}`；表达式 `IndexExpr` / 赋值目标改写 |
| 12 | 属性读 `属性读 名(): 类型 … 结束 属性` | 无参数、必须有返回类型；或 `@属性读` 注解 + 普通方法（见 #14） | `PropertyReadDecl{name, return_type, body}` |
| 13 | 属性写 `属性写 名(值: 类型) … 结束 属性` | 恰一个参数、无返回类型；或 `@属性写` 注解 + 普通方法（见 #14） | `PropertyWriteDecl{name, param, body}` |
| 14 | `@属性读` / `@属性写` 注解形态 | 注解把普通方法转为属性访问器；读用 `对象.标题`、写用赋值触发，禁止 `标题()` 形态（违者报 TD-F-204） | `MethodDecl{is_property_read/write}`（注解在 Enter 遍转为标记，不留注解节点） |
| 15 | 属性访问改写 | 读 `对象.标题` → getter 调用，写 `对象.标题 = 值` → setter 调用；同名可访问字段优先于属性访问器 | HIR 前不在 AST 改写：`FieldAccessExpr` 带 `is_property_access?` 标记，改写在 HIR 段；语义分析期只做决议并把决议写回节点 |
| 16 | 定义事件 `定义事件 点击(来源: 对象)` | 只声明签名，不带方法体；返回类型可省略，需返回值时写 `: 类型`；进所属类的事件表（编号、签名、返回类型） | `DefineEventDecl{name, params[], return_type?}` |
| 17 | 事件块 `事件 对象:事件名(参数) … 结束 事件` | 事件对象按表达式解析（变量 / 字段访问 / 类名）；事件名在冒号后；可出现在类成员或方法体语句块中；带返回类型时须与定义事件兼容 | `EventBlockDecl{target_expr, event_name, params[], return_type?, body}` |
| 18 | `@虚拟事件` | 空方法体声明，子类以事件块实现；生命周期挂接点（创建完毕 / 被启动 / 被恢复 / 被暂停 / 被停止 / 被销毁 / 获得返回数据 / 申请权限完毕等）由编译器内置映射表 | `MethodDecl{is_virtual_event}`；子类 `EventBlockDecl` 在 Attribute 遍与之配对 |
| 19 | 订阅事件 `订阅事件()` | 表达式语句，只接受空参数形态；通常自动插入（窗口 / 组件容器 / 自定义组件等无显式订阅语句时）；服务、广播接收器等是否自动订阅取决于基础类（完整清单待拍板，见 §11 第 11 条） | `SubscribeEventStmt`（空参）；自动插入的订阅由语义分析期生成同种节点并标记 `is_auto_inserted` |
| 20 | 事件触发 `#事件名(参数)` | 结绳代码侧触发事件的形态；在语义分析期解析为事件表查表 + 分发调用，不留文本形态 | 解析期为 `EventTriggerExpr{name, args[]}`，Attribute 遍改写为 `EventDispatch{event_id, args[]}` |
| 21 | 可空 `?` + `空` | 类型后缀 `?` 表可空（只在变量声明的类型位置）；`空` 作值即 null，只支持 `==` / `!=`；可空变量不自动创建 | `TypeRef{nullable: true}`；`NullLiteral`（`空` 作值） |
| 22 | 循环四形态 `循环(...)` | 计次 `循环(i, 0, 10)`（结束值不含在内；省略起始默认 0、省略步长默认 1；步长可为负）、遍历 `循环(列表 -> 项)`、键值遍历 `循环(映射 -> 键, 值)`、条件循环 `循环(继续运行)`；`退出循环` / `跳过循环` 只许在循环内 | `LoopStmt` 四种子节点：`CountLoop{var, start, end, step?}` / `IterLoop{source, item}` / `KeyValueLoop{source, key, value}` / `CondLoop{cond}`；`BreakStmt` / `ContinueStmt` |
| 23 | 如果 `如果 … 否则 条件 … 否则 … 结束 如果` | `则` 可出现在条件后；`否则 条件` 即 else-if；条件表达式必须是逻辑型 | `IfStmt{cond, then_block, else_if[]: {cond, block}, else_block?}` |
| 24 | 假如 `假如 值 / 是 1, 2 / 否则 / 结束 假如` | 一分支可多个匹配表达式；`否则` 分支可选；`是` 后是逗号分隔的匹配表达式列表 | `MatchStmt{scrutinee, arms[]: {patterns[], block}, else_block?}` |
| 25 | 类型推断 | 局部变量可由初始化表达式推断（`变量 数量 = 10`）；无显式类型又无初始化表达式时语义分析期报错 | `VarDecl{type?: TypeRef, init?}`；Attribute 遍把推断结果写回 `inferred_type` |
| 26 | 显式转换 `值: 目标类型` | `:` 在表达式位置作转换符（与定义位置的 `:` 由解析器按位置区分）；语义分析检查继承 / 可赋值 / 数字转换 / 用户定义转换 | `CastExpr{expr, target_type}`（优先级 90） |
| 27 | 属于 `对象 属于 目标类型` | 类型判断；左右两侧须存在合理的类型关系 | `BelongsExpr{expr, target_type}`（优先级 90） |
| 28 | 隐式转换顺序表 | 赋值 / 参数传递 / 返回值匹配时按序尝试：完全匹配 → 继承 / 可赋值 → 数字转换 → 用户定义转换（`@隐式操作("cast")`）→ `=` 构造 → 多元表达式构造 → 值输出规则 | 不产生 AST 节点；决议结果写回 `CallExpr` / `AssignExpr` / `ReturnStmt` 的 `conversion` 字段 |
| 29 | ▲ 变量 `变量 名称[: 类型][= 表达式]` | 局部与成员通用形态；见 #25 类型推断 | `VarDecl{name, type?, init?, is_field}` |
| 30 | ▲ 常量 `常量 名: 类型 = 表达式` | 常量带常量修饰符，后续赋值由语义检查拒绝 | `ConstDecl{name, type, init}` |
| 31 | ▲ 创建 `创建 类型` / `创建 类型()` | 只支持空括号；构造参数不要写在括号中（F3=A）；构造值靠 `=` 重载 / 多元表达式 / 自动创建；`创建 类型` 与 `创建 类型()` 等价，同一 `CreateExpr` 节点；括号内出现参数即报 `TD-F-203` | `CreateExpr{type}` |
| 32 | ▲ 返回 `返回 [值]` | 带返回类型的方法需要返回兼容类型的表达式；无值 `返回` 只许在无返回类型或 T=`空` 的方法内 | `ReturnStmt{expr?}` |
| 33 | ▲ 交换 `a <=> b` | 交换两个左值；普通变量要求左右类型一致，数组访问交换要求两侧数组访问对象类型一致 | `SwapExpr{lhs, rhs}`（优先级 10，与 `=` 同级） |
| 34 | ▲ 多元表达式 `(宽度, 高度)` | 括号中用逗号分隔多个表达式；常用于构造或转换规则 | `TupleExpr{elements[]}` |
| 35 | ▲ 数组字面量 `{1, 2, 3}` | 花括号；默认不允许元素为空位 | `ArrayLiteralExpr{elements[]}` |
| 36 | ▲ 数组类型 `整数[]` / `整数[10]` | 方括号内可放容量表达式；无容量时表普通数组类型 | `TypeRef{array_of, capacity_expr?}` |
| 37 | ▲ 字面量 | 整数 `123`、长整数 `123L`、十六进制 `0xFF`、八进制 `077`、单精度 `1.0F`、双精度 `1.0`、字符 `'A'`、字符串 `"文本"`、长文本 `[[多行文本]]`、逻辑值 `真`/`假`、空值 `空`；`0` 开头后跟 `8`/`9` 报 `TD-F-104`（防八进制歧义） | `IntLiteral / LongLiteral / FloatLiteral / DoubleLiteral / CharLiteral / StringLiteral / LongStringLiteral / BoolLiteral / NullLiteral` |
| 38 | ▲ 等待 `等待 …` | 只许在异步方法内；第 1 阶段只接受标注、不展开（见 §2.4）；`等待` 后必须是方法调用（结绳规则；“等待任意任务表达式”是第 4 阶段的推广形态） | `AwaitExpr{call}`（Attribute 遍校验上下文，不降法） |
| 39 | 注解子集 | 第 1 阶段接受的注解：`@静态`、`@隐藏`、`@禁止创建对象`、`@输出名`、`@强制输出`、`@禁止输出`（保留给 `.d.t` 声明类）、`@虚拟方法`、`@虚拟事件`、`@属性读`、`@属性写`、`@运算符重载`、`@隐式操作("cast")`、`@异步方法`（只接受标注）、`@编译条件`（见 #40）、`@组件配置`、`@布局属性`、`@指代类`、`@导入Java`、`@外部依赖库`、`@外部动态库`、`@附加权限`、`@附加清单`、`@废弃使用`、`@禁止继承`、`@属性需求`。第 1 阶段**不接受**的注解：`@外部Java文件`（已放弃）、`@前缀代码` / `@后缀代码`（透传类，暂不支持）、`@嵌入式代码`（暂不支持，第 3 阶段随方案 A 再议）、平台 HTML / C++ 注解（`@外部JS文件`、`@导入JS模块`、`@附加元数据`、`@外部源文件`、`@导入头文件`等，非 Android 目标，暂不支持）。注解参数只接受常量表达式（字面量 / 常量 / 类型名 / 成员名 / 属性表）；运行期表达式作注解参数报 `TD-F-303` | `Annotation{name, args[]}`（解析期节点；Enter 遍按名分发为标记或声明表条目，不留通用注解节点进 HIR） |
| 40 | `@编译条件(表达式)` | 条件编译，支持 `已定义(...)` / `未定义(...)`；表达式结果为 `假` 时跳过当前声明；语义分析期求值，只留取中的分支进 IR；编译器默认提供 `调试版` / `正式版` 两个编译定义（调试模式下 `调试版` 真、`正式版` 假，正式模式相反） | `Annotation{name: CompileCondition, expr}`；求值后未取中的声明节点标记 `is_compiled_out` 并剪除，不进 HIR |

补充：注释中文问题——语法.md“项目源码注释应使用英文”定为**建议**，非强制；注释内中文不报错、不警告。字符串与长文本转义规则待拍板（§11 第 12 条；提案：双引号字符串支持 `\"` `\\` `\n` `\t` `\uXXXX`；长文本 `[[...]]` 不支持转义，原样保留；字符字面量支持 `\'` `\\` `\n` `\t`）。

### 2.4 第 1 阶段不做的清单与诊断行为

下表是**封闭清单**：第 1 阶段遇到对应源码时，必须按表中行为报错，**不静默跳过、不猜测、不降级接受**（设计 §0 原则 5：失败关闭）。“暂不支持”与“已放弃”的区别：前者是后阶段要接的形态（文案写明阶段），后者是设计已决定不要的形态（文案写明替代形态）。

| # | 不做项 | 遇到对应源码时的诊断行为（报错文案要点 + 诊断码） |
|---|---|---|
| 1 | `@code` 方案 A（Java 子集前端） | 凡超出 §2.5 的 B 子集的 `@code` / `code`（多语句、局部变量声明、if / 循环、try-catch、匿名类 / lambda、方法声明、生命周期覆写）一律报 `TD-F-504 暂不支持：@code 的该 Java 形态须走方案 A（第 3 阶段），第 1 阶段只接受调用表达式子集`。诊断位置取整块 `@code` 的 `SourceRange`；行内 `code` 取该行范围。第 0 阶段实测：此口径下 890 / 3,005 处报此错（try-catch 270、含局部变量 234、多语句 237、含匿名类 99、生命周期覆写 32、其他 18；其中多语句类 37 处可逐行拆分后接受，见 §2.5） |
| 2 | 接口 | 源码出现 `接口` / `interface` 字样作声明时报 `TD-F-501 暂不支持：接口（第 1 阶段不引入，与结绳一致；若后期需要，以 Aster 接口类形态追加）`。`接口` 未注册为关键字，故解析器在类体 / 顶级位置遇到标识符 `接口` 开头的声明时，先按普通标识符解析，解析失败后以本诊断覆盖首错（实现点：解析器在 `parseSourceFile` 的顶级循环入口对 `接口` 作前瞻特判） |
| 3 | 闭包 / 匿名函数 | 源码出现匿名函数形态（`方法` 关键字缺失的 `(... ) -> ...` / `(...) => ...` 形态、或以 `函数` / `闭包` 命名的表达式）时报 `TD-F-502 暂不支持：闭包 / 匿名函数（第 1 阶段不引入，回调走事件模型；异步 lambda 同样延后）`。注意：`->` 本身是合法运算符（循环遍历 `循环(列表 -> 项)`），解析器只在“非循环头的 `->` 后接表达式且无方法声明”的位置触发本诊断，不把合法遍历循环误判为闭包 |
| 4 | 协程展开（`@异步方法` 只接受标注、不展开） | `@异步方法` 标注本身**接受**（登记为 `MethodDecl{is_async}`）；但出现以下任一情形即报错：(a) 异步方法声明了返回类型 → `TD-F-305 异步方法不能声明返回类型（第 1 阶段只接受标注；完整协程在第 4 阶段以后，见设计 §7）`；(b) `等待` 出现在非异步方法内 → `TD-F-304 “等待”只能出现在异步方法内`；(c) `等待` 后不是方法调用 → `TD-F-304 “等待”后必须是方法调用（第 1 阶段；“等待任意任务表达式”是第 4 阶段的推广形态）`；(d) 异步方法体内出现 `返回 值`（带值返回）→ `TD-F-306 暂不支持：异步方法返回值（完整协程在第 4 阶段以后；第 1 阶段“返回”只能提前结束流程）`；(e) `@异步方法(独立线程=真)` 接受标注（参数只记录，不调度）。无值 `返回` 在异步方法内合法（提前结束）。`等待` 的降法（状态机）在第 1 阶段不存在：任何 `AwaitExpr` 只要通过上述检查，即原样进 HIR 标记为 `await_unexpanded`，IR 段遇到它即报内部错误（正常编译流程走不到这一步，因为含 `等待` 的方法在语义分析期已被标记为“含未展开异步流程”并阻止进 IR） |
| 5 | 英文关键字 | 源码出现英文关键字拼写（`class`、`if`、`return` 等）作声明 / 语句关键字时报 `TD-F-503 暂不支持：英文关键字（一期中文单语；英文孪生关键字以后只加注册表行）`。实现点：词法器一期只查 Zh 行；英文拼写按普通标识符切分，解析器在声明 / 语句起始位置遇到这些拼写时作前瞻特判并报本诊断（不在全文件范围内对英文标识符做扫描，避免把用户合法英文变量名误判）。`true` / `false` / `null` / `void` 同理（在新编译器里 `空` 已覆盖 `void` 与 `null` 的语义） |
| 6 | 顶级语句模式 | 顶级（类外）出现变量 / 常量 / 方法 / 事件处理块 / 顶级语句 / 顶级嵌入式代码时报 `TD-F-506 暂不支持：顶级语句模式（一期只接受类级源文件；顶级成员须放进类内）`。顶级只允许：包名声明、导入语句、注解、类声明。诊断位置取该顶级成员的首 Token。注：语法.md 称顶级语句模式“仍在内测中”，本设计将其列为不做项，后阶段是否引入见 §11 第 9 条 |
| 7 | `@外部Java文件`（设计 §1.2 已放弃） | 报 `TD-F-507 已放弃：@外部Java文件 不再支持，外部 Java 代码请以 jar/aar 形态经 @外部依赖库 提供（新编译器不编译 Java 源码）`。这是“已放弃”不是“暂不支持”，不写阶段号 |
| 8 | `@前缀代码` / `@后缀代码`、HTML / C++ 平台注解、`@嵌入式代码` | 统一报 `TD-F-508 暂不支持：注解“@名”（第 1 阶段不接受；@前缀代码/@后缀代码 为透传类注解，无转译目标故不接受；HTML/C++ 平台注解不在 Android 目标内；@嵌入式代码 随第 3 阶段方案 A 再议）`。未知注解名（不在 §2.3 #39 清单内也不在上列）报 `TD-F-303 未知注解“@名”`（无阶段号，因为无法判断它属于哪一类） |

补充规则：**“暂不支持”不是警告**：上述诊断全部是 `Error` 级别，编译失败，不产产物；不存在“报警告但继续编译”的形态。**一错一码**：同一源码位置只报一条“暂不支持”诊断；若同一位置同时命中多个不做项（如既是匿名类又是 try-catch 的 `@code` 块），按“最先命中的形态”报一条，不并列多条。**诊断不猜测意图**：文案只写“这是什么形态、第几阶段再接、现在应如何改写”（如 `@code` 超子集时提示“请改写为绑定声明 + 结绳代码”），不推测用户原本想写什么。

### 2.5 `@code` 方案 B 的前端形态（第 1 阶段）

第 1 阶段的 `@code` / `code` 只接受以下三类形态（设计 §3.3；第 0 阶段实测覆盖 2,115 / 3,005 = 70.4%）：

| 类 | 形态（`#…` 为 §2.5.1 的引用点） | 示例形状（自写，未抄 `.t` 源码） | AST 落点 |
|---|---|---|---|
| (a) | 单个调用表达式 | `code #this.setTitle(#标题);`（行内语句式）；块式裸语句同形 | `CodeCallStmt{receiver?, method, args[]}` |
| (b) | 赋值 | `#x = 表达式`、`变量 = #调用`、`对象.字段 = #调用` | `CodeAssignStmt{lhs, rhs}`（`lhs`/`rhs` 至少一侧含 `#` 引用或 `code` 调用） |
| (c) | `return` 调用 | `return #调用`、`return 表达式`（表达式内含 `#` 引用） | `CodeReturnStmt{expr}` |

出现位置：

- **行内 `code …`**：可作语句（`code #this.setTitle(#标题);`）、变量初始化（`变量 原生值: 整数 = code nativeValue()`，须显式声明类型）、单行方法体（`方法 原生调用(): 整数 = code nativeCall()`）。行内 `code` 后只许**一条**三类形态，行尾分号可选（有则忽略）。
- **块式 `@code … @end`**：块内按行拆分，每行须是三类形态之一；多行均为单调用表达式语句的块（如 37 处可拆分的多语句块）逐行接受，各行独立成一条 `CodeStmt`。块内出现局部变量声明、if / 循环、try / catch、匿名类 / lambda、方法声明、生命周期方法声明、花括号不平衡的片段（第 0 阶段实测 49 处跨结绳语句的 Java 片段）时，**整块**报 `TD-F-504`（不逐行抢救、不启发式配对闭合）。
- **`@code` 标记**：`@code(header)` 等带标记形态第 1 阶段不接受，报 `TD-F-403 暂不支持：@code 标记（第 3 阶段随方案 A 再议）`；只接受无标记 `@code`。
- **方法参数默认值不得用 `code`**；违者报 `TD-F-401`（文案：`方法参数不支持使用嵌入式代码作为默认值`）。

超出即报错的规则（封闭式，凡不在三类内的一律报错）：

1. 语句块 `{ … }`、局部变量声明（含 `int x = …`、`String s = …` 等 Java 声明形态）、if / else、循环、switch、try / catch / finally、throw、匿名类、lambda、方法声明、字段声明 → `TD-F-504`。
2. `#mem<…>` 嵌套引用只允许一层；嵌套两层及以上 → `TD-F-402`（文案：`#mem 只允许一层嵌套`）。
3. Java 泛型实例化语法（`new ArrayList<String>(…)`）、字符串 `+` 以外的运算符重载使用、位运算复合赋值等超出三类形态的表达式 → `TD-F-504`。
4. 块式 `@code` 未闭合（缺 `@end`）→ 解析首错 `TD-F-201`（文案：`@code 块未闭合，缺少 @end`），不是 TD-F-504。
5. 行内 `code` 后无内容、或内容不是表达式 → `TD-F-201`（解析首错）。
6. `@code` 方案 B 与语法错误的边界文案（哪些形态报“暂不支持”、哪些报语法错误、修复提示怎么写）待拍板（§11 第 10 条）。

#### 2.5.1 `#` 引用点：语义分析期求解的要求

`#` 引用点是 `@code` 文本中引用结绳侧符号的唯一通道（设计 §3.1 的 `CodeRefKind` 9 值）。**全部引用点必须在语义分析期求解，留到后端再猜的一律是错误**。第 1 阶段接受的引用点与求解要求：

| 引用点 | 形态 | 语义分析期求解要求 |
|---|---|---|
| `#this` | 当前对象 | 解析为当前方法的 `this`（`本对象`）；静态方法内出现 → `TD-F-402`（静态方法无 `#this`） |
| `#名称` | 参数 / 局部变量 / 成员 | 按名字解析顺序（§2.6）求解为符号引用，决议结果写回节点；未找到 → `TD-F-301`（与普通名字解析同一文案） |
| `#cls<类型>` | 输出目标平台中的类名 | 在绑定表里查该类型，取其目标平台类名（二进制名）；类型未在绑定表登记 → `TD-F-402` |
| `#ncls<类型>` | 输出目标平台中的原生类名 | 与 `#cls` 同走绑定表求解；区别只记在节点 kind 里（`CodeRefKind::NativeClass`），供后端区分；第 1 阶段两者求解路径相同 |
| `#mem<表达式>` | 类成员引用 | 表达式只许一层；求解为“类 + 成员”双键引用，成员须在绑定表或本类成员表里存在，否则 `TD-F-402` |
| `#expr<表达式>` | 结绳表达式引用 | 表达式按结绳表达式语法解析（不是 Java 语法）；复杂表达式须用括号包起来，违者报 `TD-F-402` 而非警告；求解为带类型的表达式节点，类型检查与普通表达式同规则 |
| `#get<属性>` | 强制按属性读方法引用 | 尖括号内只能是属性名或字段访问；求解为属性读方法符号；无同名属性读 → `TD-F-402` |
| `#set<属性>` | 强制按属性写方法引用 | 同上；求解为属性写方法符号；`#set<属性>(值)` 形态整体是一次属性写调用 |
| `#sys<line>` | 当前行号 | 求值为整数常量（`@code` 块首行行号，1-based，码点列无关，只取行） |
| `#sys<source>` | 当前源文件 | 求值为字符串常量，取 §2.1 的工程相对路径 |
| `#sys<main_pkg>` | 主包名 | 求值为字符串常量，取工程主包名；工程未声明主包时报 `TD-F-402`（不静默给空串） |
| `#sys<time>` | 编译时间 | 求值为字符串常量，取本次编译开始时刻（固定值，同一编译内各处相同） |

求解的通用规则：

- **求解时机**：Attribute 遍（§2.6 第二遍），与普通名字解析同一遍、同一符号表；`#` 引用点不参与 Enter 遍登记。
- **求解产物**：每个引用点节点写回三项——`resolved_kind`（9 值之一）、`resolved_symbol`（符号表指针或绑定表记录指针）、`resolved_type`（静态类型，供两个后端复用；学设计 §2.4 第 4 条“签名随身携带”）。三项缺一即视为未求解，IR 段遇到未求解的引用点即报内部错误。
- **文本段与引用点的拼合**：`@code` 文本段先按 tiec 的 Code* 树形态切分为 `CodeTextTree{content}` 与 `CodeRefTree{expr, ref_kind}` 两类节点（设计 §3.2）；文本段在第 1 阶段**只做两件事**——(a) 校验它是不是三类形态之一的调用表达式文本，(b) 抽出其中的 `#` 引用点；文本段本身不解析为 Java AST（那是方案 A 的事，第 3 阶段）。
- **Java 标识符与结绳标识符的边界**：`#` 引用点内的名字按结绳名字解析；`#` 之外的 Java 文本内的名字（如 `setTitle` 的方法名）按绑定表查（接收者类型 + 方法名 + 参数描述符），不在结绳符号表里查；两者混淆时报 `TD-F-402` 并指明是哪一侧未找到。

`CodeStmt` 进 HIR 时降为“一次平台调用”IR 节点（设计 §3.3）：原生后端降为一次 JNI 调用，DEX 后端降为一次 invoke；调用的方法 ID 在编译期从绑定表解析并缓存（不留文本形态进后端）。

```cpp
// ast.h（草案，@code 相关节点）
enum class CodeRefKind : uint8_t {
  This, Name, Class, NativeClass, Member, Expr, Get, Set, Sys
};

struct CodeRef {                 // 一个 # 引用点
  CodeRefKind kind;
  std::string text;              // 原文（# 之后、尖括号之内）
  SourceRange range;
  // —— 以下三项由 Attribute 遍写回（§2.5.1），缺一即未求解 ——
  const Symbol* resolved_symbol = nullptr;  // 符号表 / 绑定表记录
  const Type* resolved_type = nullptr;      // 静态类型
};

struct CodeFragment {            // @code 文本段 + 引用点（tiec Code* 树形态）
  std::string text;              // 原生文本原文（不含 # 引用点）
  std::vector<CodeRef> refs;     // 文本段内的全部 # 引用点
};

enum class CodeForm : uint8_t { CallExpr, Assign, ReturnCall };

struct CodeStmt {                // 方案 B 的一条 @code 语句（三类形态之一）
  CodeForm form;
  CodeFragment fragment;         // 文本 + 引用点
  SourceRange range;
};
```

### 2.6 语言模式判定

沿用 Aster“语言模式按文件判定、显式优先级链”的思路（设计 §2.4 第 3 条；Aster 链：命令行 > 文件声明 > 项目逐文件条目 > 导入者继承 > 项目默认 > 默认值）。本设计把该链写死为 TieDirect 的判定规则：

```text
命令行 --language=<lang>      （最高；须为已注册语言，否则启动即报错）
  > 文件声明                   （文件首部注释声明，形态见下提案）
  > 项目逐文件条目             （项目配置文件里针对单个文件的条目）
  > 导入者继承                 （被导入文件无声明时，继承导入者的语言）
  > 项目默认                   （项目配置文件 [language] 段的默认值）
  > 默认值 zh                  （最低；无任何声明时即中文）
```

判定单位是**单个源文件**（不是整个工程）；同一工程内不同文件可以处于不同语言模式（后阶段英文孪生加入后才有实际意义，一期全是 zh，但判定链一期就按完整形态实现）。

各级形态：

- **命令行**：`--language=zh`（一期只接受 `zh`；写 `--language=en` 即启动报错 `TD-F-505 暂不支持：英文模式`，不进入编译）。命令行与文件声明不一致时**报错，不以命令行静默覆盖**（冲突即报错，见下）。
- **文件声明**（提案，待拍板 §11 第 2 条）：文件首部注释 `// tiedirect:language=zh`，必须出现在文件前 3 行内且在任何代码之前；一文件最多一条声明。拼写细节（注释标记 `//`、键名 `tiedirect:language`、等号两侧是否允许空格）与项目配置文件名一并待拍板；本设计只定语义，不定最终拼写——实现时先按提案拼写做，拍板后若改拼写只改解析函数一处。
- **项目逐文件条目**：项目配置文件里针对单个文件的语言条目（文件名 + 语言）；形态随项目配置文件格式一并待拍板（§11 第 2 条）。
- **导入者继承**：被导入文件无任何声明时，继承**直接导入者**的语言（只继承一层，不递归追溯导入链）；导入者本身的语言按同一链判定。被导入文件有自己的声明时以自己的声明为准，不继承。
- **项目默认**：项目配置文件 `[language]` 段的默认值；无项目配置文件时本级为空。
- **默认值**：`zh`。一期中文单语：链上任何一级出现 `en` 即报 `TD-F-505`（在判定该级时立即报错，不等到词法器）。

**冲突即报错、不自动猜测**：同一文件出现两次文件声明且值不同 → `TD-F-509 语言声明冲突：文件内两次声明不一致（<值1> 与 <值2>）`；命令行与文件声明不一致 → `TD-F-509 语言声明冲突：命令行 --language=<值> 与文件声明 <值> 不一致`；项目逐文件条目与文件声明不一致 → `TD-F-509`（同文案，写明两级来源）。冲突不取优先级高者、不取第一个、不静默覆盖。**不自动猜测**：编译器**不**按文件内容猜测语言（不数中文字符占比、不按关键字出现情况推断、不按文件扩展名推断——`.t` 文件不分中英文）；无声明即走链的下一级，直至默认值 `zh`。任何“猜测”分支都是实现错误。**判定失败即停**：语言模式未判定成功（冲突 / 未知语言值）时，编译在前端入口即停，不产 Token、不进解析器。

```cpp
// language_mode.h
enum class LanguageMode : uint8_t { Zh, En /* 后加：一期只接受 Zh */ };

struct LanguageDecision {
  LanguageMode mode;
  std::string source;  // 决策来源："cli" / "file-decl" / "project-file" /
                       //           "importer" / "project-default" / "default"
};

// 对单个源文件判定；任一冲突即返回 Error，不返回猜测值。
Result<LanguageDecision, Diagnostic> decideLanguage(
    const SourceFile& file,
    const CliOptions& cli,          // 命令行 --language（可空）
    const ProjectConfig& project);  // 项目配置（逐文件条目 + 项目默认）
```

### 2.7 解析器与语义分析

**解析器：递归下降结构**。手写递归下降解析器（设计 §2.2 已定），一个产生式一个解析函数；函数名与语法点一一对应（`parseClassDecl` / `parseMethodDecl` / `parseIfStmt` / `parseLoopStmt` / `parseMatchStmt` / `parseExpression` 等）。入口与分层：`parseSourceFile` → `parsePackageDecl?` → `parseImportDecl*` → `parseClassDecl*`（顶级只允许此四类，见 §2.4 #6）；`parseClassDecl` → `parseMember*`（变量 / 常量 / 方法 / 属性读写器 / 定义事件 / 事件块 / 嵌入式代码）；`parseMember` → 语句块解析（`parseBlock`，以 `结束 <种类>` 闭合）；表达式解析按 §2.7.1 的优先级表做 Pratt / 优先级爬升。

- **解析失败报首错**：解析器遇错即停（不恢复、不继续扫描找更多错），只输出**首错**（`DiagnosticBag::firstError()`）；首错文案含期望与实际（模板：`第 L 行第 C 列：期望 <期望>，实际为 <实际>`，如 `期望“结束 方法”，实际为“结束 类”`）。`@code` 块未闭合、`结束` 种类不匹配、括号不匹配均属解析首错（`TD-F-201` / `TD-F-202`）。
- **`结束` 匹配规则**：`结束` 后必须写出关闭种类（`结束 类` / `结束 方法` / `结束 属性` / `结束 事件` / `结束 如果` / `结束 假如` / `结束 循环`），与开启关键字一致；种类不匹配报 `TD-F-202`；缺失种类（裸 `结束`）报 `TD-F-202`（文案要点：`“结束”后须写出关闭种类`）。不按上下文推断。
- **`:` 的位置区分**（设计 §1.1）：定义位置的 `:`（类继承、方法返回类型、变量类型标注、定义事件返回类型）与表达式位置的 `:`（显式转换，优先级 90）由解析器按上下文区分：声明解析函数里 `:` 是分隔符，表达式解析函数里 `:` 是转换运算符；两者不共用一条解析路径。语法测试里单独立项（定义 `:` 与转换 `:` 的交叉用例）。
- **`?` 的位置区分**：类型位置的 `?`（可空后缀）只在类型解析函数里接受；表达式位置的 `?` 是二元运算符（优先级 60，可重载）；两者不共用解析路径。
- **前瞻特判**（为 §2.4 的诊断服务）：解析器在以下位置做关键字前瞻，命中即报对应的“暂不支持”诊断而非通用解析错误——顶级位置的 `接口`（→ TD-F-501）、声明 / 语句起始位置的英文关键字拼写（→ TD-F-503）、非循环头的匿名函数形态（→ TD-F-502）、顶级成员（→ TD-F-506）。前瞻只读 Token，不消耗、不回溯、不影响正常解析路径。
- **树形源文件合并**：子源文件按父源文件的编译单元级别合并（学 tiec `CompilationUnitMerger`，设计 §2.2）：类级别子文件的方法 / 事件 / 嵌入式代码合入父类，成员级别子文件的语句合入父方法 / 父事件，语句级别子文件的语句合入父语句块。普通编译模式下源文件仍带子源文件时报致命错误。合并发生在解析器之后、语义分析之前；合并后的 AST 带原始文件的 `SourceRange`（诊断仍指回原子文件）。
- **注释**：`//` 单行注释与 `/* */` 块注释在词法器层剥离，不进 Token 流；注释内容不作语言模式判定、不作关键字匹配（注释内的 `code` 不计入 @code 统计，第 0 阶段已按此口径排除 6 处）。
- **语句分隔**：表达式语句末尾的 `;` 可写可不写，解析时忽略；推荐换行分隔；`换行` 本身不是 Token（不作语句终结符，语句边界由解析函数按产生式判定）。

**AST 节点带源码位置**：全部 AST 节点继承一个带位置的基类；节点范围取首 Token 起始到末 Token 结束。节点种类（`ast.h`，按 §2.3 的表展开）：`SourceFile{package?, imports[], classes[]}`；声明类节点 `ClassDecl / MethodDecl / PropertyReadDecl / PropertyWriteDecl / VarDecl / ConstDecl / DefineEventDecl / EventBlockDecl / GenericParam`；类型节点 `TypeRef{name, generic_args[], nullable, array_of, capacity_expr?}`；语句节点 `BlockStmt / IfStmt / MatchStmt / LoopStmt（4 子种） / ReturnStmt / BreakStmt / ContinueStmt / SubscribeEventStmt / ExprStmt / CodeStmt`；表达式节点：字面量 9 种 / `IdentifierExpr / FieldAccessExpr / CallExpr / CreateExpr / IndexExpr / CastExpr / BelongsExpr / AssignExpr / SwapExpr / TupleExpr / ArrayLiteralExpr / AwaitExpr / EventTriggerExpr / CodeRef`。

规则：语义分析**不**改 AST 形状（不增删节点，只写回标注字段）：类型推断结果写 `inferred_type`，名字解析结果写 `resolved_symbol`，调用决议写 `conversion` / `filled_args`，属性访问决议写 `is_property_access` + `accessor_symbol`；脱糖（属性改写、事件降法、循环降法）一律在 HIR 段做，不在 AST 上做。单态化请求不进 AST：泛型实例化请求记在语义分析的 `GenericInstantiation` 请求表里，不改写 `TypeRef` 节点。

#### 2.7.1 表达式优先级表

直接采用语法.md“运算符优先级”节的表（从低到高）；解析器按此表做优先级爬升：

| 优先级 | 运算 |
|---|---|
| 10 | `=`、`<=>`（赋值、交换；右结合） |
| 20 | `或`、`||` |
| 30 | `且`、`&&` |
| 40 | 位运算 `|`、`&`、`^`（`^` 是按位异或，不是乘方） |
| 50 | `==`、`!=` |
| 60 | `<`、`>`、`<=`、`>=`、`?`（`?` 是二元运算符，可重载） |
| 65 | 移位 `<<`、`>>`（`>>` 跟左操作数符号；第 4 阶段 Q_rsqrt 新增，S4-Q-1(a)） |
| 70 | `+`、`-` |
| 80 | `*`、`/`、`%` |
| 90 | `:`（显式转换）、`属于`（类型判断） |
| 100 | 字段访问、方法调用、数组访问（最高；左结合） |

补充：前缀 `+` / `-` 支持一元表达式；`!` 不在语法.md 的运算符表内——第 1 阶段不接受一元 `!`（逻辑非只用 `且` / `或` / `==` 等表达；出现 `!` 报 `TD-F-201` 解析错误，是否引入一元 `!` 见 §11 第 13 条）。`->` 只出现在循环遍历头（`循环(列表 -> 项)`）与分隔符表内，不作通用 lambda / 函数类型运算符。

#### 2.7.2 语义分析：两遍（Enter 登记 + Attribute 标注 / 检查）

学 tiec 的分工（设计 §2.3：TC_ENTER → TC_ATTRIBUTE），合在一个语义分析段内做，不另设阶段监听器。

**第一遍 Enter（登记）**：按源文件顺序登记包、类、成员（方法 / 属性读写器 / 定义事件 / 变量 / 常量）进符号表；登记时只记名字、签名骨架（参数名 / 参数类型名、返回类型名）、注解转成的标记（`@静态`、`@隐藏`、`@禁止创建对象`、`@虚拟事件`、`@属性读` / `@属性写` 等），**不**解析方法体、不做类型检查、不求解名字。泛型类登记泛型参数表（含默认类型）；绑定类（`@指代类`）登记为绑定引用（不登记方法体，只登记绑定表指针）。`@编译条件` 在 Enter 遍求值：结果为 `假` 的声明**不登记**（直接剪除）；求值失败（非常量表达式）报 `TD-F-307 编译条件表达式必须为常量`。重复登记（同作用域同名符号）报 `TD-F-301 重复定义`（文案含首次定义位置）；`@隐藏` 的符号仍登记，但标记为隐藏（普通成员查找跳过，显式全限定名可访）。

**第二遍 Attribute（标注 / 检查）**：方法体、事件块、初始化表达式逐节点标注：标识符绑符号、类型检查、隐式转换、默认参数填充、属性访问决议（只决议、不改写）、事件订阅收集、`@附加权限` / `@附加清单` 收集进 Manifest 声明表、泛型实例化决议。名字解析顺序（设计 §1.3 写死的顺序）：**同文件 → 同包 → 显式导入的包 / 符号 → 全限定名**；两步以上命中**不同**符号即歧义报错 `TD-F-301 名字“X”歧义（候选：A、B）`，不取第一个、不猜；同一步内命中同一符号的多次登记（如同一符号经两条导入路径）去重后不算歧义。检查失败收集进 `DiagnosticBag::all()`（全部错误清单，JSON 输出），首错单独标出；语义分析**不**因首错停（与解析器不同），但任一 Error 存在时不进 HIR。`@code` 的 `#` 引用点在 Attribute 遍求解（见 §2.5.1）；`等待` 的上下文检查在 Attribute 遍做（见 §2.4 #4）。

符号表结构草案：

```cpp
// sema.h
struct Symbol {
  std::string name;                 // 源码名
  SymbolKind kind;                  // Class / Method / Field / Var / Event / ...
  const Type* type = nullptr;       // 静态类型（Attribute 遍写回）
  MethodSignature signature;        // 方法 / 事件签名（参数表 + 返回类型，随身携带）
  SourceRange range;                // 声明位置（重复定义诊断用）
  bool is_hidden = false;           // @隐藏
  bool is_static = false;           // @静态
};

struct Scope {                      // 词法作用域链（类 → 方法 → 块）
  Scope* parent = nullptr;
  std::unordered_map<std::string, const Symbol*> symbols;
};

struct Sema {
  SymbolTable table;                // 全局注册表（向量 + 名字索引，见设计 §2.3）
  DiagnosticBag diags;
  void enter(const SourceFile& file);      // 第一遍
  void attribute(const SourceFile& file);  // 第二遍
};
```

**语义细则**：

- **隐式转换顺序表**（设计 §1.1，赋值 / 参数传递 / 返回值匹配三处共用同一张表、同一实现函数）：① 完全匹配 → ② 继承 / 可赋值 → ③ 数字转换 → ④ 用户定义转换（`@隐式操作("cast")`）→ ⑤ `=` 构造 → ⑥ 多元表达式构造 → ⑦ 值输出规则。任一步成功即停，不继续尝试；全部失败报 `TD-F-302 类型不匹配（期望 <T>，实际 <U>；已按隐式转换顺序尝试全部 7 步）`。`空` 只参与 `==` / `!=`，不参与隐式转换的任一步。
- **默认参数填充**：调用点在 Attribute 遍填充：尾部省略的参数补默认值；空位参数（`设置大小(, 300)`）补对应位置的默认值；空位出现在无默认值的参数位置 → `TD-F-303 默认参数缺失：参数“X”无默认值，不能留空位`；实参数量超过形参数量 → `TD-F-303 调用参数过多`。填充后的实参表写回 `CallExpr.filled_args[]`（含每个实参是“显式 / 默认填充 / 空位填充”的来源标记，供后端与诊断复用）。
- **属性改写（决议，不改写）**：读 `对象.标题` 时先查可访问字段（同名可访问字段优先），无字段再查属性读方法；写时同理查属性写方法；既无字段又无访问器 → `TD-F-301 未找到属性或字段“标题”`；`标题()` / `对象.标题()` / `对象.标题(值)` 形态 → `TD-F-204 属性访问器不可作普通方法调用（读请用“对象.标题”，写请用赋值）`。决议结果写回 `FieldAccessExpr` 的 `accessor_symbol` 字段，真正的 getter / setter 调用改写在 HIR 段。属性读写器的 getter/setter 命名规则待拍板（§11 第 16 条）。
- **事件订阅收集**：Attribute 遍收集三张表——(a) 类事件表（`定义事件` 的编号、签名、返回类型）；(b) 事件块注册表（`事件 对象:事件名` 的对象表达式 + 事件编号 + 处理块）；(c) 订阅表（显式 `订阅事件()` 的位置 + 自动插入的位置，标记 `is_auto_inserted`）。自动插入规则：窗口、组件容器、自定义组件等平台组件类无显式订阅语句时自动插入（设计 §6.1）；服务、广播接收器等是否自动订阅取决于基础类，完整清单待拍板（§11 第 11 条）。`#事件名(...)` 触发在 Attribute 遍解析为事件表查表 + 分发调用。
- **方法调用决议**：按“名 + 参数类型”决议（与设计 §4.3 的 Java 重载决议同位置）；普通方法重载是否允许待拍板（§11 第 3 条）：第 1 阶段按“允许同名不同参、按签名决议、歧义报错”的提案实现（若拍板为不允许，只须把 Enter 遍的同名登记改为报错，决议逻辑不动）。
- **返回值检查**：带返回类型的方法体可能走完而无 `返回` → `TD-F-308 方法“X”可能无返回值`；无返回类型的方法内出现带值 `返回` → `TD-F-308`。
- **`退出循环` / `跳过循环`**：只能在循环内有效；出现在循环外 → `TD-F-309 “退出循环”只能在循环内使用`（`跳过循环` 同理）。
- **常量赋值**：对 `常量` 声明的符号赋值 → `TD-F-310 不可给常量“X”赋值`。
- **`属于` 检查**：左右两侧须存在合理的类型关系（继承 / 实现 / 可空展开后可比）；无关系 → `TD-F-302`（文案：`“属于”两侧无合理的类型关系`）。
- **泛型单态化分工**（§0.4 S-8）：语义分析期（Attribute 遍）做实例化**决议**与**类型检查**——`集合<文本>` 解析为“泛型类 `集合` + 实参 `[文本]`”的具体类型符号；检查实参数量、实参是否满足约束、默认类型填充；决议结果记入 `GenericInstantiation{ generic_class, type_args[], concrete_symbol }` 请求表（不复制类体、不生成新 AST 节点）。HIR 段按请求表复制类体展开为具体类（单态化）；每个实例化生成一个具体类，类名按“原名 + 实例化类型后缀”的确定性形态重整，禁止随机名（设计 §5.4；分隔符与转义规则待拍板，§11 第 15 条）。DEX 后端发擦除后的类 + `Signature` 属性；前端不负责擦除。实例化请求去重：同一（泛型类 + 实参表）只登记一次；跨文件实例化按全限定名去重。

**前端输出给后段的接口**：

```cpp
// 前端总入口（草案）：词法 → 解析 → 语义 → 交 HIR。
struct FrontendResult {
  std::vector<SourceFile> files;        // 标注后 AST（带全部写回字段）
  SymbolTable symbols;                  // 全局注册表（向量 + 名字索引）
  ManifestDeclTable manifest_decls;     // @附加权限 / @附加清单 收集表
  EventTable events;                    // 类事件表 + 事件块注册表 + 订阅表
  std::vector<GenericInstantiation> generic_instantiations;
  DiagnosticBag diags;                  // 首错 + 全部错误清单
};

Result<FrontendResult, DiagnosticBag> runFrontend(
    const std::vector<SourceFile>& sources,
    const LanguageDecision& language,   // §2.6 判定结果（逐文件）
    const BindingTable& bindings);      // jar/aar 绑定表（只读查询）
```

约定：`runFrontend` 返回 Error 时 `diags` 非空且不产 `FrontendResult`（失败关闭）；返回成功时 `diags` 为空。HIR 段只消费 `FrontendResult`，不直接读源码文本。

---

## §3 IR 设计

### 3.1 总体形态（先定五条）

1. **三地址、无 SSA（一期）**：每条 IR 指令至多一个定义目标、至多两个源操作数；临时变量单赋值（定义一次），不做 φ 节点、不做 SSA 构造/解构。跨基本块的值传递只走局部槽（`store_local` / `load_local`），不走跨块临时变量——临时变量的定义必须支配其全部使用点，校验器强制检查。IR 的 SSA 演进路线（一期非 SSA；第 4 阶段优化是否预留 SSA 形态）待拍板（§11 第 17 条）。
2. **每个值带静态类型**：每个临时变量、局部槽、参数、调用结果都带一个 `IRType`（§3.2）。无类型的值不允许进入后端；类型缺失是 IR 生成期的错误，不是后端的待定项。
3. **每个调用点带完整签名**：每条调用指令携带被调方法的完整签名（接收者类型 + 参数类型表 + 返回类型 + 调用种类），两个后端从同一签名出发，不各自重新决议（沿用设计 §2.2“签名随身携带”）。
4. **每个 IR 节点带源码位置**：每个指令、每个基本块首指令、每个函数/类都带源码位置（§3.3），原生 DWARF 与 DEX 行号映射复用同一来源。
5. **IR 是内存结构 + 文本转储两种形态**：内存结构供两后端消费；文本转储（`.tir`）供调试与测试比对，是黄金测试的比对对象（§3.4）。一期不做 IR 二进制序列化格式（是否要做，见 §11 第 7 条）。

### 3.2 类型标注方式与模块结构

一个编译单元（一次 `build` 的全部 `.t` 源文件 + 导入的包文件）产出一个 `IRModule`。模块内按**限定名排序**确定性地排列类与函数，保证同一输入的文本转储逐字节一致（增量缓存与黄金测试的前提）。IR 层内部拆为 `types`（类型）、`builder`（HIR→IR 生成）、`dump`（文本转储）、`verify`（校验器）、`lower`（脱糖后的 HIR→IR 段）五个模块（文件划分由实现轮定）。

```c
// 草案：IR 模块结构（设计草案，不是编译器代码）
struct IRModule {
  Str           module_name;      // 工程名 / 包名前缀，如 "示例.应用"
  Vec<IRClass>  classes;          // 按限定名排序
  Vec<IRFunc>   funcs;            // 顶层函数（若有）与类外函数，按限定名排序
  Vec<IRGlobal> globals;          // 全局变量 / 静态字段的模块级登记
  Vec<IRStringLit> string_table;  // 字符串字面量表：id → UTF-8 字节 + 长度
  Vec<IRBindingRef> bindings;     // 本模块引用到的绑定记录（绑定表记录的 id）
  Vec<IRSourceFile> files;        // 源文件表：file_id → 路径（相对工程根）
};
```

`IRType` 是结构化的类型值，不是字符串。每个值带一个 `IRType`，每个调用点带一个 `IRSignature`。

```c
// 草案：IR 类型（设计草案）
enum IRTypeKind {
  IR_TY_VOID, IR_TY_BOOL,
  IR_TY_I8, IR_TY_I16, IR_TY_I32, IR_TY_I64,
  IR_TY_U8, IR_TY_U16, IR_TY_U32, IR_TY_U64,
  IR_TY_F32, IR_TY_F64,
  IR_TY_TEXT,                    // 字符串引用（对象引用的一种，见 §4.4）
  IR_TY_ARRAY,                   // 元素类型见 elem
  IR_TY_CLASS,                   // 类引用：qualified_name
  IR_TY_PTR,                     // 裸指针（仅 JNI / 运行时内部用，源级代码不直接产生）
  IR_TY_TASK,                    // 任务<T>：第 4 阶段协程用；第 1 阶段只作类型占位，不生成
  IR_TY_OBJECT,                  // 根对象类型（无更精确类型时的上界）
};

struct IRType {
  IRTypeKind kind;
  bool       nullable;           // 可空标记：? 后缀；空值只许赋给 nullable 类型
  IRType    *elem;               // ARRAY / TASK 的元素或结果类型
  Str        qualified_name;     // CLASS：类限定名，如 "示例.应用.主窗口"
};

struct IRSignature {
  IRType  ret;                   // 返回类型
  Vec<IRType> params;            // 形参类型表（不含隐式 this）
  bool    has_this;              // 实例方法：有隐式 this，类型为所属类
  IRType  this_ty;               // has_this 时有效
  bool    is_static;             // 静态方法
  bool    is_varargs;            // 绑定方法：Java varargs（末参为数组）
};
```

规则：

- **类型映射表**（结绳源类型 → IR 类型，一期固定）：`整数`→`i32`，`长整数`→`i64`，`单精度`→`f32`，`双精度`→`f64`，`逻辑型`→`bool`，`文本`→`text`，`字节`→`u8`，`空`作类型时→`void`、作值时→ null（`nullable` 的任意引用类型的零值）。源级未在表里的类型名即语义分析期错误，不进 IR。
- **可空是一等属性**：`nullable` 是类型的一部分，不是独立节点。`空` 字面量只许出现在 `nullable` 类型的上下文；非可空类型收到 `空` 即 IR 生成期错误。空检查指令 `check_null` 只在解引用/调用/字段访问前由 lowering 插入，不由后端猜。
- **类引用按限定名，不按指针**：`IR_TY_CLASS` 只记限定名，不记类定义指针。两后端各自按限定名查类表；类表缺失是链接期错误（不是 IR 生成期错误——跨 TU 的类可能在另一模块定义，模块合并时再合表）。
- **泛型单态化已完成**：进入 IR 的类全是单态化后的具体类；IR 层无类型变量、无泛型参数。单态化后的类名按确定性重整：`容器<文本>` → `容器__文本`，嵌套 `容器<容器<文本>>` → `容器__容器__文本`，分隔符统一为 `__`，冲突时在末尾加 `__2`、`__3` 递增，禁止随机名（设计 §5.4；分隔符与转义规则待拍板，§11 第 15 条）。
- **`任务<T>` 一期只作占位**：`IR_TY_TASK` 在第 1 阶段只允许出现在类型表里（解析与语义分析接受标注），任何产生 `任务` 值的 IR 生成都报“暂不支持”。不为一期不存在的协程编造 IR 节点。

### 3.3 IR 节点种类清单

每种节点一行说明 + 结构要点。节点分八组：模块级、函数级、值、指令（算术/内存/调用/控制流/检查/装箱六小类）。

#### （a）模块级与函数级

| 节点 | 说明 |
|---|---|
| `IRModule` | 一个编译单元的全部 IR；类/函数/全局/字符串表/绑定引用/源文件表 |
| `IRClass` | 一个单态化后的具体类：限定名、父类限定名（无父类即根对象）、字段表、方法表、事件表编号、虚方法表顺序（vtable slot 顺序，见 §4.4） |
| `IRField` | 类字段：名、类型、静态与否、初始值（常量或 `创建` 后的字段初始化序列入口） |
| `IRFunc` | 一个方法/函数：限定名、签名、参数表、局部槽表、基本块表、入口块、所属类（空即顶层函数）、是否为事件处理块降法产物、是否为原生导出方法 |
| `IRParam` | 形参：名、类型、槽位（按 AAPCS64 位置登记，见 §4.1）；`this` 是第 0 号参数 |
| `IRLocal` | 局部槽：源级变量的帧内槽位，名、类型、是否跨 `等待` 存活（第 4 阶段协程用，第 1 阶段恒为假） |
| `IRGlobal` | 模块级全局/静态字段登记：限定名、类型、初始值形态（常量初值 / 运行时初始化函数）；全局变量的初始化顺序按登记顺序 |
| `IRBasicBlock` | 基本块：编号、指令序列（最后一条必为终结指令）、前驱/后继（由终结指令推导，不另存） |

#### （b）值（操作数）

| 节点 | 说明 |
|---|---|
| `IRTemp` | 临时变量 `%tN`：单赋值、带类型、定义支配全部使用点；只在定义块及被其支配的块内可用 |
| `IRConst` | 常量：整数/浮点/逻辑/`空`；大常量（> 32 位立即数范围）由后端用常量池或 `movz/movk` 序列展开，IR 层不拆 |
| `IRStringLit` | 字符串字面量引用：字符串表 id；内容为 UTF-8 字节 + 长度，不以 NUL 结尾作长度依据 |
| `IRGlobalRef` | 全局/静态字段引用：限定名 + 类型；后端按 §4.3 的节分配取址 |

#### （c）算术与转换指令

| 指令 | 说明 |
|---|---|
| `copy dst, src` | 复制（类型相同）；用于参数传入、返回值归一、默认参数填充后的归一 |
| `binop dst, op, lhs, rhs` | 二元算术/逻辑：`add/sub/mul/div/mod/and/or/xor/shl/shr`；整数除零定义为运行时陷阱（`td_panic_div_zero`），由后端在除法指令前插零检查并调陷阱函数 |
| `unop dst, op, src` | 一元：`neg/not` |
| `cmp dst:bool, cond, lhs, rhs` | 比较：`eq/ne/lt/le/gt/ge`；浮点比较按 IEEE，NaN 一律不等（`eq` 假、`ne` 真） |
| `conv dst, src` | 显式/隐式转换：整型拓宽/窄化（窄化截断，高位丢弃）、浮点互转、整浮互转；转换方向由类型对唯一确定，非法转换不进 IR |

#### （d）内存操作指令

| 指令 | 说明 |
|---|---|
| `load_local dst, slot` / `store_local slot, src` | 局部槽读写；跨块值传递的唯一通道 |
| `load_field dst, obj, field` / `store_field obj, field, src` | 实例字段读写；`obj` 须为非空引用，lowering 在前插 `check_null` |
| `load_static dst, global` / `store_static global, src` | 静态字段/全局读写 |
| `load_elem dst, arr, idx` / `store_elem arr, idx, src` | 数组元素读写；lowering 在前插 `check_null` + `check_bounds` |
| `array_len dst, arr` | 取数组长度；`arr` 须非空（前插 `check_null`） |
| `new_obj dst, class` | 分配对象（零初始化全部字段，见 §3.6）；不调构造器（F3 A） |
| `new_array dst, elem_ty, len` | 分配数组（长度 `len`，元素零初始化） |

#### （e）调用指令

| 指令 | 说明 |
|---|---|
| `call dst, func, args` | 直接调用：静态方法、顶层函数、已知目标的私有方法；带完整签名 |
| `call_virt dst, obj, slot, args` | 虚方法调用：按 vtable slot 分发；`obj` 须非空（前插 `check_null`）；slot 由 IR 生成期按类表确定 |
| `call_iface dst, obj, sig, args` | 接口方法调用：一期无接口（设计 §1.4），本指令一期**不存在**，只留种类名供后期接口追加时启用，不生成、不消费 |
| `call_binding dst, binding_id, args` | 平台调用（`@指代类` / `@code` 方案 B 的调用表达式）：`binding_id` 指向绑定表记录（类二进制名 + 方法名 + 描述符 + 调用种类 static/virtual/interface/constructor）；原生后端降为 JNI 序列（§4.5），DEX 后端降为 invoke |
| `call_native dst, symbol, args` | 调用运行时支持函数（如 `td_alloc`、`td_panic_null`）：符号名即链接符号；只许调用 §4.7 清单内的符号 |

#### （f）控制流指令（终结指令）

| 指令 | 说明 |
|---|---|
| `return [value]` | 返回；`value` 类型须与函数签名一致，`void` 函数无值 |
| `br label` | 无条件跳转 |
| `cond_br cond, then_label, else_label` | 条件跳转；`cond` 须为 `bool` |
| `unreachable` | 不可达点；后端发 `udf` 陷阱；用于 `if` 全覆盖后的缺省分支、类型收窄后的死分支 |

#### （g）检查指令（fail-closed 的载体）

| 指令 | 说明 |
|---|---|
| `check_null value` | 空检查：空即调 `td_panic_null`（不返回）；通过则继续 |
| `check_bounds arr, idx` | 越界检查：`idx < 0` 或 `idx >= len` 即调 `td_panic_bounds` |
| `check_cast dst, value, class` | 类型检查：`属于` 运算符与向下转换的检查点；失败即调 `td_panic_cast`；成功则 `dst` 为收窄后类型 |

#### （h）装箱 / 拆箱点

| 指令 | 说明 |
|---|---|
| `box dst, src` | 值类型装箱为对象引用（`src` 为 `i32/i64/f32/f64/bool` 等值类型）；装箱点只出现在三处：赋给 `对象` 类型、作为事件参数打包、作为 `call_binding` 的 `Object` 形参 |
| `unbox dst, src, ty` | 拆箱：`src` 须为该值类型的装箱对象，否则调 `td_panic_cast`；拆箱点只出现在与 `box` 对称的三处 |

**一期不存在的节点种类**（明确写死，避免实现轮自造）：`phi`（无 SSA）、`switch`（`假如` 降为条件链）、`try/catch` 指令（语言无异常；`@code` 的 try-catch 第 3 阶段方案 A 再接）、`call_iface`、 `await/suspend`（协程降法见 §3.8）、`closure`（一期无闭包）、`atomic`（一期无并发原语，并发只走任务/事件）。

### 3.4 三地址形态：显式临时变量与局部槽

规则：

1. **临时变量单赋值**：每个 `%tN` 在全函数内只定义一次；编号按生成顺序递增（`%t0, %t1, …`），不复用、不回收。临时变量的生命周期只到其最后一次使用为止（寄存器分配的依据，§4.2）。
2. **定义支配使用**：`%tN` 的定义块必须支配其全部使用块；校验器逐项检查，违反即 IR 生成期错误。跨块传递一律走局部槽，不靠“临时变量碰巧还活着”。
3. **源级变量 = 局部槽**：每个源级局部变量（`变量` 声明、循环变量、事件参数）对应一个 `IRLocal` 槽；读写只走 `load_local` / `store_local`。参数先 `store_local` 进槽再使用（入口块首指令序列），保证“参数也是槽”的统一形态。
4. **表达式求值顺序固定**：二元运算先左后右；调用先接收者、再按形参顺序求实参；字段写先对象、再右值。求值顺序写死在 lowering 里，不由后端重排（副作用顺序是语义的一部分）。
5. **常量折叠不在 IR 层做**：一期 IR 生成不做常量折叠、死代码删除、公共子表达式消除（优化级别 0–1 先行，设计 §2.2）。后端按 IR 原样发射；优化是后期的独立轮次，不混进第 1 阶段。

```c
// 草案：IR 函数与基本块（设计草案）
struct IRFunc {
  Str        qualified_name;   // 如 "示例.应用.主窗口.确认按钮点击"
  IRSignature sig;
  Vec<IRParam> params;         // [0] 为 this（实例方法时）
  Vec<IRLocal> locals;
  Vec<IRBasicBlock> blocks;    // blocks[0] 为入口块
  IRSourceLoc  loc;            // 函数声明位置
};

struct IRBasicBlock {
  u32        id;               // bb0, bb1, … 按生成顺序
  Vec<IRInst> insts;           // 最后一条必为终结指令（return/br/cond_br/unreachable）
  IRSourceLoc loc;             // 块首指令位置（调试用）
};

struct IRInst {
  IRInstKind kind;             // §3.3 的指令种
  IRTemp     dst;              // 无定义目标时为 IR_TEMP_NONE
  IRValue    src0, src1;       // 操作数：Temp / Const / StringLit / GlobalRef
  IRType     ty;               // 定义目标的类型；调用指令为返回类型
  IRSignature sig;             // 调用指令：完整签名
  Str        symbol;           // call/call_native/binding：符号或 binding_id
  u32        slot;             // call_virt：vtable slot；load/store_field：字段槽
  IRSourceLoc loc;             // §3.5
};
```

### 3.5 源码位置携带方式

每个 IR 节点带 `IRSourceLoc`，字段固定四项：

```c
// 草案：源码位置（设计草案）
struct IRSourceLoc {
  u32 file_id;   // IRModule.files 的下标；0 保留给“无位置”（只许合成节点用）
  u32 line;      // 1-based 行号
  u32 col;       // 1-based 列号，按码点计（与词法器的列一致）
  u32 end_col;   // 同行结束列（码点计）；跨行节点只记起始行 + 起始列，end_col 为 0
};
```

规则：**来源唯一**：位置取自 HIR 节点的源码位置，不由 IR 生成期重新算行号；合成节点（如默认参数填充产生的调用、字段初始化序列）的位置取其语法归属点（调用点 / `创建` 表达式位置），不得留空——`file_id == 0` 只许出现在编译器内部合成的、无任何语法归属的节点（如模块初始化聚合函数入口），且文本转储里显式标为 `<合成>`。**列按码点**：中文字符 1 列 1 码点，不按字节、不按显示宽度；与词法器、诊断、补全的列定义一致。**两后端复用同一位置**：原生后端据此生成 DWARF `.debug_line`（§4.3）；DEX 后端据此生成 `debug_info_item`（设计 §5.6）。位置字段的语义两后端不得各自定义。**多文件**：`file_id` 指向模块源文件表；跨文件类（包文件、导入文件）的位置照常携带其原始文件 id，不折算到主文件。

### 3.6 IR 的文本转储形态（`.tir`）

文本转储是调试与黄金测试的比对对象，格式定死如下：

```
; module 示例.应用
; file 0 = 主窗口.t
; file 1 = 布局.t
class 示例.应用.主窗口 : 窗口 {
  field 次数: i32
  func 创建完毕() -> void ; @0:12:3
}
func 示例.应用.主窗口.创建完毕() -> void ; @0:12:3
bb0: ; @0:13:5
  %t0: i32 = const 0 ; @0:13:9
  store_local 次数, %t0 ; @0:13:5
  return ; @0:14:3
```

规则：**确定性**：类、函数、字段、基本块、指令一律按生成顺序（类/函数按限定名排序，块按 id，指令按生成顺序）输出；同一输入逐字节一致。字符串表按首次出现顺序编号。**每行一指令**：`%tN: <类型> = <助记符> <操作数…> ; @<file_id>:<line>:<col>`；位置以行尾注释形式出现，不影响指令解析（转储只读不解析——一期不做 `.tir` 反解析器）。**类型必写**：每个定义目标后必写类型；调用指令行尾另写完整签名，如 `call %t3: 文本 = call_binding #bind7 (文本, 文本) -> 文本`。签名写全是黄金测试能发现“签名丢了”的唯一手段。**文件头**：首行 `; module <名>`，随后 `; file <id> = <路径>` 逐行列出源文件表；合成节点的位置写作 `; @<合成>`。**转储是只读产物**：一期不提供 `.tir` → IR 的解析器；测试只比对转储文本，不回读。回读若后期需要，另立设计（§11 第 7 条的一部分）。

### 3.7 IR 校验器（后端消费前的必经关口）

两后端消费 IR 之前，必须先过校验器；校验不过即编译期报错，不进后端（fail-closed）。校验项：

1. 每个临时变量定义一次、定义支配全部使用、类型一致；
2. 每条指令的操作数类型与指令要求一致（如 `cond_br` 的条件必为 `bool`，`call` 的实参类型与签名逐项一致）；
3. 每个基本块恰好以一条终结指令结尾，非终结指令不在块尾；
4. 每个函数至少一个块、入口块为 `bb0`、全部块可达（不可达块即错误——一期不许死块存在，死代码消除后期再做）；
5. 每个 `call_virt` 的 slot 在接收者类的 vtable 范围内；每个 `call_binding` 的 `binding_id` 在模块绑定引用表内；
6. 每个 `load/store_field` 的字段属于接收者类或其父类；`new_obj` 的类在类表内；
7. 全部 IR 节点的 `file_id` 在源文件表范围内（`0` 只许合成节点）。

### 3.8 HIR→IR 脱糖清单

本节每项写“输入形态 → 输出形态”。输入是 HIR 节点（已脱糖前的语义形态），输出是 IR 指令序列。**默认参数填充已在语义分析期完成**（设计 §1.1/§2.2），进入 HIR 的调用已带完整实参表；IR 层只认完整实参表，**无默认值概念**——没有“缺省实参”节点，没有“填充”指令。默认值的表达式在调用点求值（求值顺序按形参顺序，缺省参数的默认值表达式在对应位置求值），其源码位置取调用点位置。IR 校验器检查实参个数与签名参数个数相等；不等即 IR 生成期错误（说明语义分析的填充漏了，不得由后端补）。

| # | 脱糖项 | 输入（HIR） → 输出（IR） |
|---|---|---|
| 1 | 属性访问 → getter/setter 调用 | 读 → `call_virt`（虚属性）或 `call`（静态属性）到 `属性读 标题()` 方法，返回值即属性值；写 → 先求右值、再 `call_virt`/`call` 到 `属性写 标题(值)`，无返回值。属性访问在 IR 层**不留任何痕迹**——IR 里只有方法调用，没有“属性”节点。`标题()` 的直接调用形态在语义分析期即报错，不进 IR。属性读写器的 vtable slot 与普通方法同表排序 |
| 2 | 事件块 → 注册 + 分发表 | 三件缺一不可：(a) **处理块函数**：每个事件块降为一个独立的 `IRFunc`（名按 `类名.对象名.事件名` 确定性生成，如 `主窗口.确认按钮.点击`），参数即事件参数，首参为事件所属对象（`this` 为订阅者类实例）；(b) **注册项**：在所属类的初始化序列里（或首次订阅点）生成注册调用 `call_native 注册事件(对象句柄, 类限定名, 事件编号, 处理块函数指针)`——注册由运行时原生分发器持有；(c) **分发表**：每个类的 `IRClass` 带事件表（事件编号 → 处理块函数限定名），编号按类内 `定义事件` 声明顺序从 1 起编，跨类用“类 + 编号”双键。触发：HIR `#事件名(参数)` → `call_native 触发事件(对象句柄, 事件编号, 打包参数…)`；带返回值的事件（返真截断）的返回值沿调用原路返回。第 1 阶段的边界：事件分发只走原生分发器（F2 A）；DEX 载体类第 2 阶段才接线 |
| 3 | `@组件配置` → 布局构造代码 | 在所属类初始化序列里，对每个带配置的组件变量生成：`new_obj` 创建组件 → 按配置表顺序生成 `store_field`（普通属性）或 `call_virt`（布局属性方法，如权重）→ `call_virt 父布局.添加子组件(组件)`（父布局关系）→ 根布局的变量最后生成 `call_virt 窗口.置窗口布局(根布局)`。配置表内的键按**源码书写顺序**执行，不排序、不重排（布局属性的执行顺序是语义的一部分）；`$权重` 类父布局提供的属性生成对父布局对象的 `call_virt`，不对组件自身调用。配置键不在组件类的属性/布局属性方法表里，即语义分析期错误，不进 IR |
| 4 | 循环四形态 → 计数 / 迭代 / 条件三种 | 计次 `循环(i, 0, 10)`（结束值不含在内）→ 计数循环：`store_local i, 0` → 条件块 `cmp %t, lt, i, 10` → `cond_br` → 体块 → `i = i + 1` → 回条件块；步长缺省为 1，显式步长按步长加；`i` 的类型为 `i32`。遍历 `循环(列表 -> 项)` → 迭代循环：取长度 `array_len`（数组）或 `call_virt 长度()`（集合类）→ 索引槽 `store_local __idx, 0` → 条件块比索引与长度 → 体块首 `load_elem 项, 列表, __idx` → 体 → 索引加一 → 回条件块。键值遍历 `循环(映射 -> 键, 值)` → 迭代循环：取迭代器 `call_virt 迭代器()` → 条件块 `call_virt 有下一个()` → 体块首 `call_virt 下一个()` 拆出键与值进两个局部槽 → 体 → 回条件块。条件循环 `循环(继续运行)` → 条件循环：条件块直接求 `继续运行` 表达式 → `cond_br` → 体块 → 回条件块；无计数器、无索引槽。`退出循环` / `跳过循环` 分别降为 `br 循环出口块` / `br 循环步进块`；出口块与步进块由 lowering 按循环嵌套栈确定，内层循环的出口不许越过外层（校验器检查跳转目标在同一函数内）。循环变量作用域：计次/遍历的循环变量只在循环体内可见，循环结束后槽位失效——IR 层用同名新槽表示，不复用外层同名变量的槽 |
| 5 | `创建` → 分配 + 字段初始化序列 | `new_obj %t, 类型`（零初始化全部字段）→ 按字段声明顺序生成字段初始化序列：有显式初始化器的字段 → 求初始化表达式值 → `store_field`；无初始化器的字段 → 保持零值（数值 0、逻辑假、引用 `空`），**不生成**初始化指令；`@禁止创建对象` 的类上出现 `创建` 即语义分析期错误；可空类型（`?`）的变量不自动创建。`=` 重载构造：`创建` 后若紧跟 `=` 运算符重载调用，降为 `call_virt` 到该类的 `=` 重载方法，接收者为新建对象；重载决议在语义分析期完成，IR 只带完整签名。自动创建规则：一期只实现一条——非可空的类类型局部变量在首次使用前若未赋值，由 lowering 在声明点插 `创建` 序列；其余自动创建形态（字段、参数、返回值位置）一期报“暂不支持”，待规范把自动创建规则写全后再扩（完整版见 §11 第 10 条） |
| 6 | 字符串 / 数组字面量 → 构造调用 | 字符串 → `IRStringLit`（字符串表 id）+ `call_native td_string_from_utf8(表 id)`（字面量在 `.rodata`，运行时按需建字符串对象，不复制字节——字面量对象的数据指针直接指 `.rodata`）。数组 → `new_array %t, 元素类型, 长度` → 按下标顺序逐个 `store_elem`（空数组即 `new_array` 长度 0，无 `store_elem`）。字符串字面量在模块字符串表里**按内容去重**（同一字节串只留一条记录）；数组字面量的元素类型须一致（语义分析期检查，不一致不进 IR）；元素求值顺序按书写顺序 |
| 7 | 条件与分支：`如果` / `假如` → 条件链 | `如果` → `cond_br` 链（每个 `否则 条件` 一个条件块）；`假如` → 对每个分支的每个匹配表达式生成 `cmp eq`，同分支内多个匹配表达式用短路条件链（第一个真即进分支体，其余不求值——`cmp` + `cond_br` 的短路链，不用 `binop or` 一次性求值）。无 `switch` 指令：`假如` 的多分支一律是条件链；跳转表优化是后期的后端优化项，不进第 1 阶段 |
| 8 | 类型转换、类型判断与运算符重载 | 显式转换 → `conv`（数值转换）或 `check_cast`（引用向下转换，失败陷阱）；`属于` → `check_cast` 的检查部分 + `cmp`（产出 `bool`，失败不陷阱，只产假）；运算符重载 → `call_virt` 到重载方法（决议在语义分析期，IR 只带签名）；`[]` 读 → `call_virt` 到 `[]` 重载（不是 `load_elem`——`load_elem` 只用于原生数组）；`[]=` 写 → `call_virt` 到 `[]=` 重载；`?` 含键判断 → `call_virt` 到 `?` 重载，产 `bool`。隐式转换顺序由语义分析期执行完毕；IR 层只认转换后的类型，不再做第二次隐式转换 |
| 9 | 泛型实例化后的类形态 | 每个实例化一个 `IRClass`（名按 §3.2 重整），字段与方法的类型全部替换为具体类型；方法体按实例化后的类型重新生成 IR（不复用泛型模板的 IR——一期无 IR 级泛型）。DEX 侧：单态化后的类在 DEX 后端发擦除后类 + `Signature` 属性；IR 层不存擦除前签名，只在**后端专用附注**里为 DEX 记一条泛型签名字符串（§3.9） |
| 10 | `@code`（第 1 阶段：只接方案 B） | 方案 B 子集内：单个调用表达式、赋值、`return #调用` / `return 表达式` → 与普通调用同一条 IR：`call_binding`（平台调用）或 `call_virt`/`call`（结绳侧符号），`#…` 引用点在语义分析期解析为 IR 引用，不留文本形态。子集外：多语句、局部变量声明、if/循环、try-catch、匿名类、生命周期覆写（共 890 处形态）→ 报诊断“暂不支持”，**报错，不静默错编、不跳过**。花括号不平衡的块（49 处）→ 解析期即报错，不启发式配对。第 3 阶段升级路径：方案 B 的 `call_binding` 节点种类与方案 A 的 Java 子集 AST 共用同一 IR 调用节点；B→A 升级时替换的是 `@code` 解析器，IR 节点种类不动 |
| 11 | 编译条件与注解的 IR 形态 | `@编译条件(表达式)`：语义分析期求值，只留取中的分支进 HIR；IR 层无条件编译节点。其余注解：`@静态` / `@隐藏` / `@禁止创建对象` / `@输出名` / `@强制输出` / `@异步方法` / `@虚拟事件` 在语义分析期消费完毕，进 IR 的只剩其效果：`@静态` → 方法/字段的 `is_static` 标志；`@隐藏` → 符号不进导出表；`@输出名` → 导出符号名；`@异步方法` → 见 §3.10；`@虚拟事件` → 事件表登记。IR 层无通用“注解”节点 |

### 3.9 IR 如何同时服务两后端

**公共契约：不变量清单**（两后端都可依赖，IR 生成期保证）：

1. **类型完备**：每个值带静态类型，每个调用点带完整签名。后端不得为“类型未知”做假设；类型缺失即校验失败。
2. **控制流显式**：全部控制流只由基本块 + 三种终结指令表达；无隐式 fall-through（块末不是终结指令即校验失败）；无未标注的异常边（语言无异常，一期无异常边）。
3. **内存操作显式**：全部字段/数组/静态访问都是显式指令；无“后端自己推断字段偏移”的形态——字段偏移由类表 + §4.4 的布局规则唯一确定，两后端算出的偏移一致。
4. **调用种类完备**：每次调用的种类（`call` / `call_virt` / `call_binding` / `call_native`）在 IR 里已定；后端不得把一种调用改写成另一种（`call_virt` 不得由后端降格为 `call`，除非接收者类的最终性由类表证明——一期不做该优化）。
5. **位置同源**：源码位置字段的语义两后端一致（§3.5）；行号映射的唯一来源是 IR 节点的位置，不由后端重新推导。
6. **求值顺序固定**：§3.4 的求值顺序是语义的一部分；两后端按同一顺序发射，不得重排有副作用的求值。
7. **检查点显式**：全部空检查、越界检查、类型检查都是显式指令；后端不得省略，不得自行增补（增补会改变陷阱行为的可比性）。
8. **确定性排序**：类/函数按限定名排序；两后端看到的 IR 顺序一致，转储与产物可复现。

**DEX 后端第 2 阶段消费 IR 时不需要 IR 改结构的保证点**：

1. 类/方法/字段一一对应：IR 的每个类 → 一个 DEX `class_def`；每个方法 → 一个 `encoded_method` + `code_item`；每个字段 → 一个 `encoded_field`。IR 的类表已含 DEX 所需的全部信息（父类、字段类型、方法签名、静态标志）；DEX 后端不需要 IR 补字段。
2. 调用节点可直译：`call` → `invoke-static`/`invoke-direct`；`call_virt` → `invoke-virtual`；`call_binding` → `invoke-virtual`/`invoke-static`/`invoke-interface`（按绑定记录的调用种类）；`call_native` → DEX 后端不翻译（运行时支持函数是原生侧的，DEX 载体类里不出现）。
3. 控制流可直译：基本块 → DEX 的顺序码元 + `goto`/`if-*`；`cond_br` → `if-eq`/`if-ne` 等；`return` → `return*`；`unreachable` → DEX 后端发 `throw` 到运行时陷阱方法（原生侧发 `udf`，行为对等：都是 fail-closed）。
4. 类型可直译：IR 类型 → DEX 类型描述符的映射是一一对应的（`i32`→`I`、`i64`→`J`、`f32`→`F`、`f64`→`D`、`bool`→`Z`、`text`→`Ljava/lang/String;`；类引用 → `L<二进制名>;`；数组 → `[` 前缀）。映射表由 §3.2 与设计 §5.2 的描述符字母表共同确定，不由 DEX 后端自定。
5. 不做跨后端优化假设：一期 IR 不含任何“只有原生后端能利用”的优化信息（如内联提示、寄存器偏好）；虚方法不做去虚拟化（`call_virt` 保持虚分派，即使接收者类在全程序内只有一个子类——去虚拟化是后期的全程序优化项，不进第 1 阶段）。
6. 泛型签名附注已预留：DEX 的 `Signature` 属性所需字符串挂在 IR 类/方法/字段的 DEX 专用附注里，第 1 阶段生成附注、第 2 阶段消费，不改 IR 结构。
7. 行号映射同源：DEX 的 `debug_info_item` 与原生的 `.debug_line` 消费同一 `IRSourceLoc`；第 2 阶段不需要 IR 补位置信息。

**哪些 IR 信息是原生专用、哪些是 DEX 专用、哪些是共用**：

| 类别 | 内容 | 存放位置 |
|---|---|---|
| **共用** | 类表（限定名/父类/字段/方法/签名）、函数体（基本块 + 指令）、类型、调用签名、源码位置、字符串表、事件表编号、绑定引用（`binding_id` + 描述符） | IR 节点本体 |
| **原生专用** | AAPCS64 参数位置（寄存器/栈槽，§4.1）、寄存器分配结果（§4.2）、对象布局偏移（§4.4，按布局规则算出，不存 IR）、JNI 方法 ID 缓存槽（§4.5）、ELF 节分配（§4.3）、链接根登记（§4.6） | 原生后端内部结构 + 目标文件，不写回 IR |
| **DEX 专用** | 泛型 `Signature` 属性字符串、载体类模板名（第 2 阶段按模板生成的类名，如权限结果转发类）、`@JavascriptInterface` 等运行期注解标记、multidex 分包提示（第 3 阶段） | IR 节点的**后端专用附注**（见下），第 1 阶段只生成、不消费 |
| **两后端都不存 IR** | 运行时支持函数的实现（`td_alloc` 等，只以符号引用）、APK 打包信息（Manifest、资源 ID、签名） | 运行时库 / 打包段，不属于 IR |

**后端专用附注的形态**：附注是挂在 `IRClass` / `IRFunc` / `IRField` 上的键值表（`Vec<(Str key, Str value)>`），键以 `dex.` / `native.` 前缀区分归属；附注不参与 IR 校验（校验器只检查本体），不参与文本转储的黄金比对（转储里附注以 `; @附注 dex.Signature=…` 形式另行打印，不混入指令行）；附注缺失时后端按缺省行为处理（DEX 后端无 `Signature` 附注即不发 `Signature` 属性，不报错）。

**DEX 后端第 2 阶段的 IR 消费清单**（本设计只列接口，不设计 DEX 发射）：输入为 `IRModule`（与原生后端同一份，不另生成）；消费类表、方法体、调用签名、绑定引用、源码位置、DEX 专用附注；不消费原生专用的寄存器分配结果、ELF 节分配、JNI 缓存槽；产出 `classes.dex`（单 DEX + 引用计数器，第 3 阶段再分包，设计 §5.7）；校验：DEX 发射器写盘前自验（设计 §5.3），自验不过即报错，不写盘。

### 3.10 协程状态机降法在 HIR→IR 段的位置（第 1 阶段不实现，接口留好）

设计 §7.3 已定：降法位置在 HIR→IR 段；每个异步方法降为状态机帧类型（堆上结构体）+ 入口函数（单函数 + 状态标号分发）；两个后端只消费降法后的 IR。本设计把接口位置定死如下：

```c
// 草案：协程降法接口位置（第 1 阶段只留接口，不实现）
struct AsyncLowering {
  // 入口：HIR 异步方法 → IR（第 4 阶段实现）
  // 第 1 阶段：lower_async_method() 不存在；遇到 @异步方法即报 TD-F-306“暂不支持”。
  IRFunc   (*lower_async_method)(HIRFunc *async_fn);  // 状态机入口函数
  IRClass  (*frame_type)(HIRFunc *async_fn);          // 状态机帧类型（堆上结构体）
  // 帧字段约定（第 4 阶段实现时按此生成，IR 层只认普通字段）：
  //   状态标号: i32 / 任务句柄: 任务<T> / 结果槽: T / 错误码: i32
  //   错误信息: 文本 / 取消标志: bool / 归属调度器编号: i32
  //   + 全部跨等待存活的局部变量（提升进帧，见设计 §7.3）
};
```

规则：**降法产物是普通 IR**：状态机入口函数与帧类型在 IR 层与普通函数/类无异（帧只是“一个类”，入口只是“一个带 `cond_br` 链分发的函数”，不引入 `switch` 指令）；两后端不需要任何协程专用节点种类。**`等待` 的降法位置**：`等待` 表达式在 HIR→IR 段内被改写为“登记 continuation + 置标号 + 返回调度器”的指令序列；一期 HIR 里出现 `等待` 即报“暂不支持”，不生成半截 IR。**第 1 阶段的行为**：语义分析接受 `@异步方法` 标注与 `任务<T>` 类型（类型表占位，§3.2）；HIR→IR 段遇到异步方法即报诊断 `TD-F-306`“异步方法暂不支持”，不展开、不生成状态机、不静默通过。**与事件的分工**：事件走订阅、任务走恢复（设计 §7.5）；降法接口不改变事件的 IR 形态（§3.8 #2），两者在 IR 层互不干扰。`失败(错误码, 信息)` 在 IR 层的表示第 1 阶段不定，`失败` 语句与协程一起第 4 阶段定（§11 第 18 条）。

```c
// 草案：HIR→IR 与两后端的接口（设计草案）
IRModule  hir_to_ir(HIRModule *hir, BindingTable *bindings);  // HIR → IR（含 §3.8 全部脱糖）
void      ir_verify(IRModule *mod);        // §3.7 校验；不过即报错，不返回
void      ir_dump(IRModule *mod, FILE *out); // §3.6 文本转储（.tir）
void      native_emit(IRModule *mod, const char *obj_path); // §4：IR → ELF .o
void      dex_emit(IRModule *mod, const char *dex_path);    // 第 2 阶段：IR → classes.dex
void      link_so(Vec<const char*> objs, LinkOpts *opts);    // §4.6：.o → .so
```

---

## §4 原生后端细化

### 4.1 AAPCS64 调用约定落点（单点定义）

本节是全编译器唯一的调用约定定义；前端、IR 生成、原生后端、运行时库、链接器驱动都以本节为准，不得各自定义。依据：AAPCS64（ARM IHI 0055）；与 Aster `layoutArgs()` 单点定义的思路一致（设计 §2.2），实现不搬代码。

**参数传递**：

| 参数类型 | 位置 |
|---|---|
| 整数/指针/引用（`i8/i16/i32/i64`、类引用、`text`、数组引用） | `x0–x7`（32 位值用 `w` 寄存器，64 位用 `x`）；第 9 个起按 8 字节对齐进栈，栈参数从 `sp+0` 起按声明顺序排列 |
| 浮点（`f32/f64`） | `d0–d7`（`f32` 用 `s` 寄存器）；第 9 个起进栈 |
| `bool` | `w` 寄存器，0/1；栈上传递时占 8 字节槽（与 AAPCS64 的栈槽对齐一致） |
| 隐式 `this` | 实例方法的第 0 号参数，固定 `x0`；静态方法无 `this` |
| 大返回值（聚合值 > 16 字节） | 调用方在 `x8` 传入结果地址（间接返回）；一期聚合值主要是对象引用（8 字节），大返回值极少出现，但约定必须先定 |
| 返回值 ≤ 16 字节 | `x0`（整数/指针/引用）、`d0`/`s0`（浮点）；16 字节内双标量（如一对 `i64`）用 `x0` + `x1`，一期 IR 无此形态，约定只作预留 |

**栈布局**（一帧，自顶向下，`sp` 16 字节对齐是硬性要求——公开接口处 `sp` 必须 16 字节对齐）：

```
高地址
  [调用者栈参数区]        // 调用本函数时传入的栈参数（调用者分配）
  [保存的 FP (x29)]       // 帧指针链
  [保存的 LR (x30)]
  [保存的 callee-saved 寄存器 x19–x28, d8–d15]  // 按需保存，只存实际使用的
  [局部槽区]              // IRLocal 槽，按 8 字节对齐排列
  [溢出槽区]              // 寄存器分配的溢出（§4.2）
  [传出参数区]            // 调用他人时的栈参数（本函数分配，大小 = 最大调用的栈参数量）
低地址 (sp)
```

**寄存器保存责任**：

| 寄存器 | 责任 |
|---|---|
| `x0–x7`（参数/返回值）、`x9–x15`（临时）、`x18` | 调用者保存；**`x18` 为平台寄存器，全编译器不得分配、不得使用**（AAPCS64 保留，Android 平台可能占用） |
| `x19–x28` | 被调用者保存；函数内使用前保存、返回前恢复 |
| `x29`（FP）、`x30`（LR） | 被调用者保存；每个函数建帧时保存（帧指针链供回溯用） |
| `sp` | 被调用者维护；入口与出口的 `sp` 必须相等 |
| `v0–v7` / `d0–d7`（浮点参数/返回值）、`v16–v31` | 调用者保存 |
| `v8–v15` / `d8–d15` | 被调用者保存（只保存低 64 位） |

**补充规则**：叶子函数（不调用他人、无栈参数）可省建帧（不保存 FP/LR），但 `sp` 仍须 16 字节对齐；非叶子函数一律建帧。JNI 调用（§4.5）按同一约定：`JNIEnv*` 为 `x0`，其余参数顺延；`Call<Type>MethodA` 的 `jvalue[]` 以指针传参，不用变长参数形态（变长参数的 AAPCS64 规则复杂，一期禁用）。间接返回（`x8`）的函数内，`x8` 视为调用者保存、函数内不得改写后不恢复——后端在入口即把 `x8` 存入局部槽。

```c
// 草案：调用约定单点定义（设计草案）
struct CallLayout {
  // 输入：签名；输出：每个参数的位置（寄存器编号或栈偏移）与返回值位置
  ParamLoc  (*layout_args)(IRSignature *sig);  // 唯一的参数布局函数
  RetLoc    (*layout_ret)(IRType ret_ty);      // 返回值位置（x0 / d0 / x8 间接）
};
struct ParamLoc { bool in_reg; u8 reg; u32 stack_off; };  // in_reg 假即栈参数
```

### 4.2 寄存器分配思路：线性扫描（一期），不做图着色

**选择：线性扫描（linear scan），理由**：(1) IR 一期无 SSA，临时变量单赋值、生命周期短，live interval 天然是连续区间，线性扫描的输入质量足够；(2) 编译速度：线性扫描是线性时间，符合编译提速线“单文件毫秒级”的目标；图着色是指数级最坏情况，不适合一期；(3) 确定性：线性扫描按块布局顺序分配，结果可复现、易调试；图着色的启发式选择难复现；(4) 返工小：线性扫描的溢出形态（帧槽）与图着色的溢出形态一致，后期换图着色只换分配器，不换帧布局与发射器。

**分配器形态**：输入为一个函数的全部基本块（按布局顺序：入口块起，按 `br` 目标顺序排列——块布局顺序由后端定，IR 只给块编号），每条指令的 def/use（由 IR 直接读出）。Live interval 计算：每个临时变量的 interval 为 `[定义点, 最后使用点]`（按线性化后的指令序号计）；局部槽不参与寄存器分配（局部槽恒在帧内）——**只有临时变量进寄存器**，局部槽是内存。寄存器池：整数临时池 `x9–x15`（7 个调用者保存寄存器，专供表达式临时变量）；浮点临时池 `v16–v23`（8 个调用者保存向量寄存器，`d` 视图）；跨调用存活的临时变量（在 `call` 两侧都活着）不得分在调用者保存池里——分配器在调用点强制将其溢出到帧槽（调用点是 interval 的截断点）。溢出：无空闲寄存器时，溢出当前 interval 结束最晚的那个（标准线性扫描策略），溢出槽在帧的溢出区，按 8 字节对齐；溢出/重载指令由后端在 use/def 点插入 `ldr`/`str`，IR 不改。参数与返回值：参数寄存器（`x0–x7` / `d0–d7`）在入口块即被移入临时变量或局部槽，不长期占用；返回值在出口块移入 `x0`/`d0`。图着色留口：分配器接口按“分配器”抽象定义（`regalloc_allocate(func) -> 分配结果`），线性扫描是其一期实现；后期换图着色只换实现，不换接口。

```c
// 草案：寄存器分配接口（设计草案）
struct RegAllocResult {
  // temp_id → 位置：寄存器编号，或帧溢出槽偏移（is_spill 时）
  Vec<TempLoc> temp_locs;
  u32 spill_area_size;   // 溢出区总大小（字节），供帧布局用
};
struct RegAlloc { RegAllocResult (*allocate)(IRFunc *fn); };  // 一期实现 = 线性扫描
```

**指令选择范围**（一期；超出范围的 IR 形态即后端错误，不静默换等价序列）：

| 类别 | 指令 |
|---|---|
| 数据传送 | `mov`（寄存器间）、`movz` / `movk`（大立即数分段构造）、`adr` / `adrp + add`（全局/字符串取址）、`ldr` / `str`（立即偏移、寄存器偏移）、`ldp` / `stp`（成对保存/恢复 FP/LR 与 callee-saved 寄存器） |
| 算术 | `add` / `sub`（立即数与寄存器）、`mul`、`sdiv` / `udiv`、`and` / `orr` / `eor`、`lsl` / `lsr` / `asr` |
| 比较与分支 | `cmp` / `cmn` / `tst`、`b.cond`（`eq/ne/lt/le/gt/ge` 等）、`b`、`cbz` / `cbnz`、`tbz` / `tbnz`、`bl` / `blr`、`ret` |
| 转换 | `sxtw` / `uxtw` / `sxtb` / `uxtb`（拓宽）、`and #mask`（窄化截断）、`scvtf` / `ucvtf` / `fcvtzs` / `fcvtzu`（整浮互转）、`fcvt`（`f32`↔`f64`） |
| 浮点 | `fadd` / `fsub` / `fmul` / `fdiv`、`fcmp`、`fcsel`（条件选择） |
| 系统与陷阱 | `udf`（`unreachable` 与不可达陷阱）、`brk #0`（调试断点，一期只在 `--debug-break` 下用） |

**一期不发的指令**（明确排除，遇到对应 IR 形态即后端错误或走运行时函数）：NEON/SIMD 向量指令（`add v.4s` 等一切向量形态；一期发不发 NEON 见 §11 第 19 条）、`csel`/`csinc` 除 `fcsel` 外的条件选择（整数条件选择一律用分支实现，一期不优化）、除法优化（常数除法不展开为乘法+移位）、`ldp`/`stp` 除保存/恢复外的成对访存优化、原子指令（`ldaxr`/`stlxr`，一期无并发原语）。

**常量构造规则**：16 位立即数用 `movz` 一条；32 位用 `movz` + `movk`（至多两条）；64 位用 `movz` + 至多三条 `movk`；超大常量或地址用 `adrp + add`（节内）或常量池 `ldr`（节间，池放在函数尾、`.text` 内 4 字节对齐）。浮点常量一律走常量池（`.rodata`），不用立即数构造。

### 4.3 ELF 发射清单

目标：AArch64 ELF64，小端，`e_machine = EM_AARCH64 (183)`，可重定位目标文件（`.o`，`ET_REL`）供链接段消费；最终链接产物为共享库（`.so`，`ET_DYN`，见 §4.6）。每函数、每静态量独立成节（供 `--gc-sections` 用，§4.6）。

| 节 | 内容 |
|---|---|
| `.text.<函数限定名>` | 每个函数一个节：机器码；函数符号为全局符号（类内方法）或局部符号（事件处理块降法产物等内部函数）；入口对齐 16 字节 |
| `.data.rel.ro.<类限定名>.vtable` | 每个类的虚方法表：函数指针数组（`R_AARCH64_RELATIVE` 动态重定位由链接器处理）；按 vtable slot 顺序排列（§4.4） |
| `.data.<全局限定名>` | 有非零初值的全局/静态字段：8 字节对齐；初值只许常量（数值/字符串表指针），非常量初值走运行时初始化 |
| `.bss.<全局限定名>` | 零初值全局/静态字段；JNI 方法 ID 缓存槽（§4.5）也在 `.bss`（初值 0 = 未初始化） |
| `.rodata.str` | 字符串字面量字节（UTF-8，不依赖 NUL 结尾；长度另存在字符串对象里，§4.4）；按内容去重（与 §3.8 #6 的字符串表去重同一条记录） |
| `.rodata.cst` | 浮点常量池、类型名字符串（类限定名、方法签名串，供运行时诊断与 `check_cast` 报错用） |
| `.debug_line` | DWARF 行号程序：每个编译单元一个行号表；行号来源唯一是 `IRSourceLoc`（§3.5）；`line_start` 取函数首条指令的行 |
| `.debug_info` | 一期最小集：编译单元 DIE（`DW_TAG_compile_unit`）+ 每个函数的 `DW_TAG_subprogram` DIE（含 `DW_AT_name`、`DW_AT_low_pc`/`DW_AT_high_pc`、`DW_AT_decl_file/line`）；**不发变量 DIE**（局部变量的调试信息第 2 阶段补） |
| `.eh_frame` | 每个函数一个 FDE（CIE 共用）：展开信息供回溯用（经 JNI 的崩溃栈、运行时 `td_panic_*` 的回溯）；`.eh_frame_hdr` 由链接器生成（`--eh-frame-hdr`），供运行时快速查表 |
| `.symtab` / `.strtab` | `.o` 保留完整符号表（调试与链接用）；最终 `.so` 默认 strip 局部符号，但保留动态符号（§4.6） |
| `.comment` | 编译器版本串（如 `TieDirect 0.1-stage1`）：供产物溯源，不参与语义 |

**调试信息策略**：一期 `.debug_info` 只发 CU + subprogram DIE，不发变量/类型 DIE——理由是第 1 阶段的调试需求是“崩溃栈能定位到函数与行”，不是“调试器能打印每个变量”；变量 DIE 与类型 DIE 在第 2 阶段（DEX `debug_info_item` 的局部变量信息落地时）一并补齐，两后端共用同一位置源。调试信息默认生成，`--release` 可关闭；行号映射文件形态沿 tiec 的行号回溯思路（输出名 → 原始符号名、输出行 → 原始文件与行号）。

### 4.4 对象 / 字符串 / 数组的内存布局（原生侧）

布局规则由本设计定死，两后端按同一规则算偏移（DEX 侧的对象布局由 ART 定，不按本节——本节只管原生侧；但字段**顺序**两后端一致）。

**对象头**（每个对象首 8 字节）：`offset 0: vtable 指针（8 字节，指向 .data.rel.ro.<类>.vtable）`。对象头一期**只有 vtable 指针**，不带引用计数头、不带 GC 头、不带锁字。一期对象生命期管理：`new_obj` 用 `td_alloc`（`malloc` 封装）分配，释放由运行时的显式所有权规则管（对象随其所属容器/窗口释放；悬空释放的检测是运行时的后期轮次，不进第 1 阶段）。引用计数/GC 的取舍列入待拍板（§11 第 20 条）。

**字段布局**：基类字段在前、子类字段在后；同类内按声明顺序；每个字段按其自然对齐（`i64/ptr/引用` 8 字节、`i32/f32` 4 字节、`i16` 2 字节、`i8/bool` 1 字节）对齐；对象总大小补齐到 8 字节。字段偏移由类表 + 本规则唯一确定，IR 层不存偏移（偏移是原生后端的派生量，校验时可重算）。

**字符串对象**（`text` 类型，运行时类 `文本`）：`offset 0: vtable 指针；offset 8: len: i64（UTF-8 字节数，不含 NUL）；offset 16: data: ptr（UTF-8 字节；字面量直接指 .rodata.str，不复制）`。字符串内部表示 UTF-8 还是 UTF-16 待拍板（§11 第 21 条；本设计暂定 UTF-8：原生侧零复制、JNI 边界转换一次）。

**数组对象**：`offset 0: vtable 指针；offset 8: len: i64（元素个数）；offset 16: elems: 元素内联（柔性数组，单次分配；元素类型决定步长）`。

**虚方法表（vtable）**：每类一张，slot 顺序 = 按方法在类继承链中的首次声明顺序（基类方法在前、子类新增在后；重写的方法占父类的同一 slot，不新增 slot）；属性读写器与普通方法同表排序；事件处理块降法产物**不进** vtable（它们是独立函数，由分发器按事件编号调用，不是虚方法）。

### 4.5 JNI 调用序列形态

平台调用（`call_binding`）在原生后端降为 JNI 调用序列。约定：

1. **`JNIEnv*` 的来源**：运行时在 `JNI_OnLoad` 里保存 `JavaVM*`；原生侧任何线程需要 `JNIEnv*` 时调 `JavaVM->AttachCurrentThread`（已附加的线程直接取线程局部缓存的 `JNIEnv*`）；`JNIEnv*` 缓存在线程局部变量里，不作全局变量（多线程下全局 `JNIEnv*` 是错的）。
2. **方法 ID 缓存**：每个 `call_binding` 调用点对应一个静态缓存槽（`.bss`，8 字节，初值 0 = 未初始化）+ 一个类引用缓存槽（全局引用，初值 0）。首次调用时：`FindClass(二进制名)` → `NewGlobalRef` 存类槽 → `GetMethodID` / `GetStaticMethodID`（按绑定记录的调用种类）→ 存方法槽；以后调用直接读槽。缓存槽按调用点编号，不按方法名共享（同名不同签名的方法各有各的槽，避免误命中）。
3. **调用序列**：`Call<Type>MethodA(env, obj, methodID, jvalue[])` / `CallStatic<Type>MethodA` / 构造器形态为 `NewObjectA`；**一律用 `A` 后缀（数组传参）形态，不用变长参数形态**（变长参数的 AAPCS64 规则复杂且易错，数组传参的 `jvalue[]` 在栈上构造，行为确定）。
4. **局部引用管理**：每次 JNI 调用产生的局部引用（返回值、中间对象）在函数出口处统一释放；循环内的 JNI 调用在每次迭代后 `DeleteLocalRef`（IR 的 `call_binding` 在循环内时，后端在迭代末插释放）；JNI 调用密集的函数在入口 `PushLocalFrame(16)`、出口 `PopLocalFrame`，容量 16 是缺省值（超出的调用点由后端在调用前显式扩容）。
5. **异常检查**：每次 JNI 调用后必查 `ExceptionCheck`；有异常 → `ExceptionClear` 清除 → 按调用点错误策略处理：一期默认策略为**返回该类型的零值并置线程局部 `last_jni_error`**（错误码由运行时映射表给出，未映射的 Java 异常用通用错误码），调用方可显式查 `last_jni_error`；**不静默吞掉、不崩溃**。任务形态的失败通道（`失败(错误码, 信息)`）第 4 阶段再与本机制对接，一期不混。

```c
// 草案：JNI 调用点缓存槽（设计草案，每个 call_binding 调用点一份）
struct JniCallSite {
  void *class_ref;    // .bss：全局引用缓存，0 = 未初始化
  void *method_id;    // .bss：方法 ID 缓存，0 = 未初始化
  // 首次调用伪码（后端生成，不进 IR）：
  //   if (method_id == 0) { class_ref = NewGlobalRef(FindClass(bin_name));
  //                         method_id = GetMethodID(class_ref, name, sig); }
  //   result = Call<Type>MethodA(env, obj, method_id, jvalue_args);
  //   if (ExceptionCheck(env)) { ExceptionClear(env); last_jni_error = map(env);
  //                              result = zero_value; }
};
```

### 4.6 native 方法导出形态（供第 2 阶段载体类回调）

第 1 阶段原生 `.so` 已按以下形态导出 native 方法，第 2 阶段的 DEX 载体类直接按名链接，不需要 IR 或 `.so` 改结构：

- **命名**：`Java_<包>_<类>_<方法>`（JNI 规范的标准形态）；包名里的 `/` 与 `.` 换成 `_`，下划线转义为 `_1`（JNI 转义规则）；方法名里的中文按 UTF-8 字节的 MUTF-8 形态参与转义——**中文方法名不直接进导出符号**，导出符号一律用 `@输出名` 或确定性重整后的 ASCII 名（重整规则与 §3.2 同源：中文字符按 UTF-8 字节转 `%XX` 形态再拼，冲突加后缀）。
- **签名**：`(JNIEnv*, jobject, jlong, jint, …)`——首参 `JNIEnv*`、次参 `jobject`（载体类实例或类对象）、随后是原生对象句柄 `jlong` + 事件编号 `jint` + 打包后的参数（设计 §6.1 的调用关系）；返回值按事件是否有返回值而定（无返回值 `void`，有返回值按事件签名）。
- **导出方式**：动态符号表（`dynsym`）导出，链接时加 `--export-dynamic-symbol=Java_*`（或动态符号列表文件，见 §4.7）；`@隐藏` 的方法不导出。
- **注册方式**：一期用**静态注册**（按名导出，ART 按名解析），不用 `RegisterNatives` 动态注册——静态注册的符号在 `.so` 里可见、可检查（`nm -D` 可核对），动态注册的表在代码里、难核对；第 2 阶段若载体类数量膨胀，再评估是否切动态注册（§11 第 22 条）。

### 4.7 运行时支持函数清单（`call_native` 只许调用这些符号）

| 符号 | 作用 |
|---|---|
| `td_alloc(size: i64): ptr` | 堆分配（`malloc` 封装；失败即 `td_panic_alloc`，不返回空指针） |
| `td_string_from_utf8(table_id: i32): text` | 字符串字面量 → 字符串对象（数据指针指 `.rodata.str`，不复制字节） |
| `td_string_concat(a: text, b: text): text` | 字符串连接（新分配） |
| `td_array_new(elem_size: i64, len: i64): ptr` | 数组分配（零初始化元素） |
| `td_panic_null()` / `td_panic_bounds()` / `td_panic_cast()` / `td_panic_div_zero()` / `td_panic_alloc()` | 陷阱函数（不返回）：记日志（含源码位置——位置由调用点以隐藏参数传入，见下）后终止进程 |
| `td_event_register(handle: i64, class: text, event_no: i32, fn_ptr: ptr)` | 事件注册（§3.8 #2 的注册项） |
| `td_event_fire(handle: i64, event_no: i32, args: ptr): i64` | 事件触发（§3.8 #2；返回值打包为 `i64`，调用方按事件签名拆包） |
| `td_last_jni_error(): i32` | 读线程局部 `last_jni_error`（§4.5） |

**陷阱函数的位置参数**：每个 `check_*` 陷阱调用由后端在调用点以隐藏参数传入源码位置（`file_id` + `line`，两个 `i32`，按 AAPCS64 顺延进参数寄存器）；运行时日志据此打印“文件:行”，与诊断的行号一致。位置参数不进 IR（IR 的 `check_*` 指令自带 `loc`，后端取用），不进调用签名。

### 4.8 链接

**链接根**：`--gc-sections` 下必须保留的符号集合，分三组：

| 根符号 | 来源与作用 |
|---|---|
| `ANativeActivity_onCreate` | Android 入口（NativeActivity 形态）。应用的主入口；由运行时库提供、由应用 IR 的启动函数填充 |
| `main` | 宿主测试入口（主机验证用：命令行跑 `main` 即跑应用逻辑，不经过 Android 框架；与 Aster 的 `main` 入口形态同源） |
| `JNI_OnLoad` | JNI 入口：保存 `JavaVM*`（§4.5）、调 `__td_init_all`（见下）、返回 JNI 版本 `JNI_VERSION_1_6` |
| `__td_init_all` | **初始化聚合函数**（Aster `__aster_init` 形态的对应物）：链接驱动生成的聚合入口，依次调用全部 `__td_init_<tu>`；由 `JNI_OnLoad` 与 `ANativeActivity_onCreate` 两路调用（只调一次，用静态守卫位防重入） |
| `__td_init_<tu>` | 每编译单元一个初始化函数：登记本单元的类（vtable、事件表）、初始化本单元的全局/静态字段（非常量初值）、执行本单元的顶层初始化语句；`<tu>` 为编译单元的确定性短名（文件名 + 内容哈希前 8 位十六进制，防重名） |
| `Java_*`（全部 native 导出） | 第 2 阶段载体类回调的入口（§4.6）；链接期按动态符号列表保留 |

**初始化顺序**：`__td_init_all` 按编译单元的依赖顺序调用各 `__td_init_<tu>`（被依赖者在前；依赖图由导入关系定；循环依赖即编译期错误）。全局变量的初始化顺序与登记顺序一致（§3.3），跨单元的全局初始化顺序按依赖拓扑序。

**`--gc-sections` 语义**（链接驱动默认开，关闭用 `--no-gc-sections`；缺省值见 §0.4 S-7 与 §11 第 14 条）：

1. **分节是前提**：每个函数、每个静态量独立成节（§4.3）；不分节的输入即链接错误（驱动检查输入 `.o` 的节名，不合规即报错，不静默接受）。
2. **保留规则**：从根集合出发，沿重定位引用 transitive 闭包保留；闭包外的节丢弃。vtable 节由类登记函数引用（`__td_init_<tu>` 引用本单元全部类的 vtable），故类的 vtable 随类一起保留或丢弃，不单独存活。
3. **`--gc-keep` 语义**：`--gc-keep <符号>` 把指定符号加入根集合（与 Aster 的 `--gc-keep` 一致）；典型用途：`@强制输出` 的符号自动进 `--gc-keep`（由驱动从 IR 的 `@强制输出` 标记生成，不由用户手写）。
4. **调试节跟随**：`.debug_*` 节不参与 GC 判定——函数节被丢弃时，其对应的 `.debug_line` / `.debug_info` / `.eh_frame` 条目由链接器一并丢弃（链接器行为），驱动不另行处理。
5. **报告**：`--verbose` 下打印被丢弃的节数与保留的节数；丢弃导致未解符号即链接错误（不是警告）。

**`.so` 形态**：ELF 共享库（`ET_DYN`），AArch64，位置无关（`-fPIC` 编译全部 `.o`）；`SONAME` 不设（由 APK 按路径加载，不按 SONAME 找）；`DT_NEEDED` 只含系统库（`libc`、`liblog`、`libandroid`、`libm` 按需），不含第三方 `.so`（一期无第三方原生依赖）。动态符号只导出三类——`ANativeActivity_onCreate`、`JNI_OnLoad`、`Java_*`；其余符号全部局部化（链接时用动态符号列表文件 + `--exclude-libs` 思路：驱动生成 `dynamic-list`，只列三类符号，其余不导出）。`@隐藏` 的符号连 `.o` 的全局符号都不进。段对齐：APK 内 `.so` 按页对齐（4096 或 16384，取设备页大小）；链接时加 `-z max-page-size=16384` 以覆盖 16K 页设备。strip 策略：默认 `--strip`（去局部符号，留动态符号与 `.debug_*`；`--no-strip` 全留，供主机调试用；`build` 与 `build-apk` 的缺省值见 §7.3）。自验：链接后驱动检查入口符号存在、`e_machine` 与 `--abi` 一致、动态符号表含全部 `Java_*` 导出、未解符号为零；不过即报错，不产 `.so`（fail-closed）。

**复用 Aster 思路但不搬代码**（设计 §2.4/§2.5 已定“不复用 Aster 的代码，只复用思路”）：调用约定单点定义（Aster `src/aster.cpp:6413` 的 `layoutArgs`）→ §4.1 的 `layout_args` / `layout_ret`，按 AAPCS64 重写；临时寄存器池 → §4.2 的 `x9–x15` / `v16–v23` 临时池，线性扫描分配器；ELF 发射（`writeElfBytes:8560`）→ §4.3 的节清单，按本设计的节名与内容重写；链接根 + `--gc-sections` + `--gc-keep` → §4.8 的根集合与保留规则，按 TieDirect 的符号名重写；打包自查（`buildApk:18729-18756`）→ §4.8 的链接后自验清单；失败关闭的缓存与校验哲学 → §3.7 的 IR 校验器、§4.5 的 JNI 异常检查、§4.8 的自验。**不复用的**：Aster 的 `aster.cpp` 单文件结构（用户已定分模块实现）、Aster 的 AST 直发机器码（无 IR，本设计的核心就是补 IR）、Aster 的闭包实现（一期无闭包）、Aster 的中文关键字注册表（新编译器一期中文单语，注册表形态另由前端定，见 §2.1）。

---

## §5 绑定读取器 + `.d.t` 校验细化

### 5.1 总流程与入口

```
@外部依赖库 声明 ──► dependency: 路径解析/目录展开 ──► 待读包清单 [(包路径, 不打包, 排除表)]
                                                          │
                                        ┌─────────────────┴─────────────────┐
                                        ▼                                   ▼
                              jar: ZIP 解包（中央目录枚举）        aar: 先取 /classes.jar 再解一层
                                        │                                   │
                                        └──────────► 枚举 *.class ──► class_reader 解析
                                                                        │
                                                                        ▼
                                                              binding_table 建表
                                                              （去重/过滤/重载登记/来源记录）
                                                                        │
                                                                        ▼
                                              语义分析查询 + dt_validator 逐项校验
```

入口签名草案：

```cpp
// 读入全部依赖，返回建好的绑定表；任何一步失败即返回错误（不产半成品表）。
struct BindResult {
    BindingTable table;              // 成功时有效
    std::vector<Diagnostic> errors;  // 失败时非空
    bool ok() const { return errors.empty(); }
};
BindResult loadBindings(
    const std::vector<DependencyDecl>& deps,  // @外部依赖库 声明（已解析，见 §5.5）
    const BindingOptions& opts);

struct BindingOptions {
    uint16_t maxClassMajor = 52;   // 过滤阈值：第 0 阶段结论，major > 52 即报错（BND-121）
    bool keepPrivate = false;      // false：private 成员只留 .d.t 点名的（设计 §4.1）
    bool keepSynthetic = false;    // false：丢弃 ACC_SYNTHETIC / ACC_BRIDGE 成员
};
```

**失败关闭**：任一包解不开、任一 class 解析失败、任一重复类内容不同、任一 major 超限，整个 `loadBindings` 即失败，不产“部分可用”的绑定表；错误清单一次报全（不只报首个），但 `build` 命令的终端输出只展示首错 + 错误总数（与 `diagnose` 首错模式一致）。

### 5.2 解包：ZIP 中央目录与 AAR 双层解包

**ZIP 读取规则**：只读 ZIP **中央目录**（End of Central Directory → Central Directory）枚举条目，不按本地文件头顺序扫描；中央目录损坏、EOCD 缺失、多盘 ZIP、ZIP64 扩展——一律报错（BND-102），不启发式修复。条目解压只支持 `STORED (0)` 与 `DEFLATED (8)` 两种压缩方法；其余方法（bzip2、LZMA 等）报错 BND-103，指明条目名与方法号。校验：解压后长度须等于中央目录记载的未压缩长度；CRC-32 须一致；不一致报错 BND-104（指明条目名）。**不校验 ZIP 的 data descriptor 形态**（流式写出的包可能有 descriptor，以中央目录为准）。路径规则：条目名一律按 `/` 分隔；含 `..` 段、绝对路径、反斜杠分隔的条目报错 BND-105（防目录穿越，解包全程只在内存中进行，**不向磁盘写解包产物**——沿用第 0 阶段探针的做法）。空包（无任何条目）与无 `.class` 条目的 jar 报错 BND-106（“包内无类文件”），不静默当作空依赖。

**jar 与 aar 的分流**：

| 包类型 | 判定 | 取法 |
|---|---|---|
| `.jar` | 后缀 `.jar` | 直接按上条枚举 `*.class` |
| `.aar` | 后缀 `.aar` | 先取 `/classes.jar` 条目（必须存在，不存在报错 BND-107）；将其内容**在内存中再解一层 ZIP**（同一套规则）；同时取 `/AndroidManifest.xml`（必须存在，不存在报错 BND-108；内容只作存在性记录与 minSdk/权限提取，见 §6.2）、`/R.txt`（存在则读表，见 §5.4；不存在记为“无资源表”，不报错）、`/res/`（第 1 阶段**不读、不复制**，见 §5.4） |

后缀判定只看小写化后的文件后缀；后缀既非 `.jar` 也非 `.aar` 报错 BND-109。AAR 的 `/libs/*.jar`：第 0 阶段实测 0 个；第 1 阶段若遇到，**不自动纳入**（不递归读），记一条警告 `BND-191`（“包内嵌套 jar 未纳入绑定”，附条目名），由用户显式再声明（是否自动纳入见 §11 第 23 条）。AAR 的 `/jni/<abi>/*.so`：第 1 阶段不处理（不链入、不打包）；遇到记警告 `BND-192`。原生库的显式引入走 `@外部动态库`（设计 §1.2），不走 AAR 内嵌路径。

**多版本 JAR（Multi-Release）选择**：判定：`META-INF/MANIFEST.MF` 含 `Multi-Release: true`（大小写不敏感，值去空白后比较）。选择规则（确定性，不猜）：对同一二进制类名，若 `META-INF/versions/<N>/<二进制名>.class` 存在，取满足 `N ≤ 8` 且 class major `≤ 52` 的最大 `N` 对应的版本化条目；若无满足条件的版本化条目，取根条目。`N > 8` 的版本化条目一律不取（其 class major 必然 > 52，取了也会被 §5.3 的过滤拒绝；不取是为了让错误信息指向“版本化条目被跳过”，而不是误导性的 major 报错）。记录：绑定记录的 `mr_version` 字段记实际取用的 `N`（根条目记 0）；版本化条目与根条目内容不同是**合法**的（这是 MR JAR 的设计用途），不适用 §5.3 的重复类报错——重复类判定只在**不同包**之间做，同一包内的 MR 版本选择不算重复。非 MR 包里出现 `META-INF/versions/` 条目：忽略，不报错（容错），但记警告 `BND-193`。查询时调用方看不到 MR 选择过程：`findClass` 返回的是已选版本的那条记录；`mrVersion` 只在诊断与 `--verbose` 行里出现。同一包内既有根条目又有版本化条目、且版本化条目因 major 超限被跳过时，记警告 `BND-194`（“版本化条目 major 超限，已回退根条目”），不报错（根条目可用即不阻塞构建）。

### 5.3 class 文件解析步骤

解析器按 JVMS 第 4 章逐段推进，任何一步结构非法即报错（BND-11x），不跳过、不修复、不猜默认值。解析产物为 §5.4 的绑定记录；解析器**不执行**字节码、不读 `Code` 属性的方法体（方法体是 DEX/原生后端的输入，不是绑定表的输入）。

**步骤 1：魔数与版本**。`magic != 0xCAFEBABE` → BND-101；`major > 52` → BND-121；`major < 45` → BND-122。`minor` 不作限制（任意值接受并记录）；`major` 接受范围 45…52（45=JDK 1.0.2 … 52=Java 8，按 JVMS 表 4.1-A）。注意：major 检查在读完常量池**之前**做——魔数对上后立即读 major，超限直接报错，不继续解析常量池（错误定位更准，也避免解析高版本 class 的新常量池 tag 时误报）。

**步骤 2：常量池（17 种 tag）**。常量池条目按 `constant_pool_count`（含第 0 项占位，索引从 1 起）逐项解码，建三张映射：`索引 → Utf8 字符串`、`索引 → 类名（二进制名）`、`索引 → (类, 名, 描述符)` 三元组。17 种 tag 的解码表（tag 值按 JVMS §4.4）：1 CONSTANT_Utf8（`u2 length` + MUTF-8 字节，非法序列报错 BND-112）；3 CONSTANT_Integer（`u4`）；4 CONSTANT_Float（`u4`，按 IEEE 754 读，不参与绑定表，只校验长度）；5 CONSTANT_Long（`u4 high` + `u4 low`，占 **2** 槽）；6 CONSTANT_Double（同上，占 2 槽）；7 CONSTANT_Class（`u2 name_index`，须指 Utf8）；8 CONSTANT_String（`u2 string_index`，须指 Utf8）；9 CONSTANT_Fieldref（`u2 class_index` + `u2 name_and_type_index`）；10 CONSTANT_Methodref（同上）；11 CONSTANT_InterfaceMethodref（同上）；12 CONSTANT_NameAndType（`u2 name_index` + `u2 descriptor_index`，均须指 Utf8）；15 CONSTANT_MethodHandle（`u1 reference_kind`，须在 1…9 范围内 + `u2 reference_index`）；16 CONSTANT_MethodType（`u2 descriptor_index`，须指 Utf8）；17 CONSTANT_Dynamic（`u2 bootstrap_method_attr_index` + `u2 name_and_type_index`）；18 CONSTANT_InvokeDynamic（同上）；19 CONSTANT_Module（`u2 name_index`）；20 CONSTANT_Package（`u2 name_index`）。`long`/`double` 占两个槽位：第二槽为保留槽，**不得被任何索引引用**；解析时跳过第二槽；若后续条目引用了保留槽索引，报错 BND-113。索引越界、tag 值不在上表（2、13、14 及其他）、`name_index` 指向非 Utf8 项，一律报错 BND-111（附常量池索引与 tag 值）。**只解码、不求值**：`Integer`/`Float`/`Long`/`Double`/`String` 常量只校验结构长度，不把值写进绑定表（绑定表只需要 `ConstantValue` 属性里的字段初值，见步骤 5）。

**步骤 3：类级信息**。`access_flags`（u2）、`this_class`（须指 Class 项）→ 二进制类名、`super_class`（`0` 表无父类，即 `java/lang/Object` 本身；非 0 须指 Class 项）、`interfaces[]`（每个须指 Class 项）。类名校验：二进制名须符合 JVMS §4.2.1 的 `BinaryName` 形态（`/` 分隔、无空段、无 `.class` 后缀）；非法报错 BND-114。接口数、字段数、方法数、属性数均为 u2 计数；计数与实际字节数对不上（提前 EOF 或剩余字节超长）报错 BND-115。

**步骤 4：字段与方法**。每字段/方法：`access_flags, name_index, descriptor_index, attributes[]`；`name/descriptor` 均须指 Utf8；描述符按步骤 6 解析；解析失败报错 BND-116（附成员名与描述符原文）。同一类内**同名同描述符**的字段/方法不得重复出现（JVMS §4.5/§4.6）；重复报错 BND-117（附成员名与描述符）。注意：同名不同描述符是合法重载（见 §5.3 末），不报错。`<init>` 与 `<clinit>` 按名识别：`<init>` 记 `is_constructor=true`；`<clinit>` 记 `is_static_init=true`；两者不进入结绳侧的可调用方法表（结绳无构造器，F3=A；`<clinit>` 由运行时触发，不由结绳代码调用）。

**步骤 5：属性抽取（只读绑定需要的属性，其余跳过）**：

| 属性名 | 位置 | 抽取内容 | 缺失时 |
|---|---|---|---|
| `ConstantValue` | 字段 | `constantvalue_index` → 常量值（按字段描述符定类型：整数族/浮点/`String`；`long`/`double` 同理） | 无初值（记 `has_constant_value=false`） |
| `Signature` | 类/字段/方法 | 泛型签名字符串原文（按 JVMS §4.7.9.1 文法做**形态校验**：括号配对、类型变量引用存在；不展开泛型） | 记空（非泛型成员） |
| `InnerClasses` | 类 | 每项 `inner_class_info_index` / `outer_class_info_index` / `inner_name_index` / `inner_access_flags`；`inner_name_index==0` 表匿名类（简单名记空） | 无嵌套信息（顶层类） |
| `Exceptions` | 方法 | `checked` 异常类名列表（只记录，不作 throws 检查——语言无异常机制） | 记空 |
| `SourceFile` | 类 | 源文件名（只记录，供诊断与行号映射参考） | 记空 |
| `Deprecated` / `RuntimeVisibleAnnotations` 等 | 各处 | **跳过**（只跳过长度，不解析内容）；运行期必需的注解（如 `@JavascriptInterface`）由第 2 阶段 DEX 载体类生成时再处理，第 1 阶段不读注解 | — |
| `Code` | 方法 | **跳过**（只按 `attribute_length` 跳过，不解析字节码） | — |

`Signature` 擦除一致性校验（设计 §4.1 第 5 步）：`Signature` 擦除后的描述符须与 `descriptor` 一致；不一致报错 BND-118（附成员名、描述符、Signature 原文）。校验方法：按 JVMS §4.7.9.1 文法解析 Signature 后取擦除形，与描述符逐字符比较。未知属性名：按 `attribute_length` 跳过，不报错（前向兼容：高版本 class 的新属性不致命）。属性长度越界（`attribute_length` 超出剩余字节）报错 BND-119。

**步骤 6：描述符解析（JVMS §4.3.2 字段 / §4.3.3 方法）**：字段描述符 `FieldType := BaseType | ObjectType | ArrayType`，`BaseType := B | C | D | F | I | J | S | Z`，`ObjectType := L <BinaryName> ;`，`ArrayType := [ FieldType`（维度上限 255，按 DEX 限制先行收紧）；方法描述符 `( {ParameterDescriptor} ) ReturnDescriptor`，`ParameterDescriptor := FieldType`，`ReturnDescriptor := FieldType | V`。解析产物为 `TypeRef` 树（`kind: void|boolean|byte|char|short|int|long|float|double|object|array`，`object` 带二进制名，`array` 带元素类型与维度）。非法描述符（未知字母、缺 `;`、括号不配对、方法参数含 `V`、返回类型缺失）报错 BND-116（附描述符原文）。**类型映射**：描述符字母表与 DEX 类型描述符是同一字母表（设计 §4.1 第 6 步），故 `TypeRef` 同时服务原生后端（JNI 签名）与第 2 阶段 DEX 后端；第 1 阶段的映射表只做“描述符 → TypeRef”，不做“Java 类型 → 结绳类型”的语义映射（后者是语义分析的职责）。

**步骤 7：收尾校验**。解析完最后一个属性后，文件须**恰好**结束；剩余字节 > 0 报错 BND-115（“class 文件尾部有多余字节”）；提前 EOF 在任何一步都报 BND-115（附已读偏移）。校验通过后生成绑定记录，并记 `sha256`（class 文件原始字节的 SHA-256，供重复类去重用）与 `class_major`/`class_minor`。

### 5.4 绑定信息表结构

每类一条记录；表以“二进制类名 → 记录”为主索引，另建“方法 (名, 描述符) 双键索引”与“中文名 → 记录”反向索引（中文名由 `.d.t` 填，见 §5.6）。

```cpp
struct SourceRef {
    std::string packagePath;   // 依赖包的工程相对路径，如 "libs/appcompat.aar"
    std::string entryPath;     // 包内条目路径，如 "classes.jar" 内 "androidx/core/app/ActivityCompat.class"
                               // jar 包时直接是 "androidx/....class"；aar 包时记 "classes.jar!androidx/....class"
    std::string sha256;        // class 文件原始字节 SHA-256（十六进制小写）
    uint16_t major, minor;     // class 文件版本
    uint16_t mrVersion = 0;    // 多版本 JAR 取用的 N；根条目记 0
};

struct FieldInfo {
    std::string name;          // 源码名（如 "mTitle"）
    TypeRef type;              // 描述符解析结果
    std::string descriptor;    // 描述符原文（如 "Ljava/lang/String;"）
    uint16_t accessFlags;
    bool isStatic, isFinal, isVolatile, isTransient;
    bool hasConstantValue = false;
    ConstantValue constantValue;  // 有 ConstantValue 时：{kind, i64/u64/f64/string}
    std::string genericSignature; // Signature 属性原文，无则空
};

struct MethodInfo {
    std::string name;          // 源码名；构造器为 "<init>"，静态初始化器为 "<clinit>"
    std::string descriptor;    // 方法描述符原文
    std::vector<TypeRef> paramTypes;
    TypeRef returnType;
    uint16_t accessFlags;
    bool isStatic, isAbstract, isNative, isVarArgs;
    bool isConstructor = false;   // name == "<init>"
    bool isStaticInit = false;    // name == "<clinit>"
    std::string genericSignature; // Signature 属性原文，无则空
    std::vector<std::string> exceptions; // Exceptions 属性的类名列表
    // 注意：不从 LocalVariableTable 读参数名；方法身份只由 (名, 描述符) 决定。
    // 参数名由 .d.t 声明提供（中文名），或在诊断里用 p0/p1… 占位。
};

struct ClassRecord {
    std::string binaryName;    // 如 "android/app/Activity"
    std::string simpleName;    // InnerClasses 还原的简单名；顶层类为最后一段；匿名类为空
    std::string packageName;   // 如 "android/app"（binaryName 去最后一段；默认包为空串）
    std::string superName;     // 父类二进制名；无父类（Object 本身）为空串
    std::vector<std::string> interfaces;
    uint16_t accessFlags;
    bool isInterface, isEnum, isAnnotation, isAbstract, isFinal;
    std::vector<FieldInfo> fields;
    std::vector<MethodInfo> methods;
    std::vector<SourceRef> sources;  // 逐字节相同的重复类去重后，全部来源记在这里
    std::string sourceFile;          // SourceFile 属性，无则空
};

struct BindingTable {
    // 主索引：二进制类名 → 记录下标
    std::unordered_map<std::string, size_t> byBinaryName;
    std::vector<ClassRecord> classes;
    // 方法双键索引：(类名, 方法名, 描述符) → (记录下标, 方法下标)
    std::unordered_map<std::string, std::pair<size_t, size_t>> byMethodKey;
    // 中文名反向索引：中文类名 → 记录下标；中文成员名 → (记录下标, 成员下标)
    // 由 dt_validator 在校验通过后填入（§5.6）；无 .d.t 声明的类型不在此索引中。
    std::unordered_map<std::string, size_t> byChineseClassName;
    std::unordered_map<std::string, std::pair<size_t, size_t>> byChineseMemberName;
    // 查询接口（语义分析只用这些，不直接碰 vector）：
    const ClassRecord* findClass(const std::string& binaryName) const;
    const MethodInfo* findMethod(const std::string& binaryName,
                                 const std::string& name,
                                 const std::string& descriptor) const;
    std::vector<const MethodInfo*> findMethodsByName(
        const std::string& binaryName, const std::string& name) const; // 重载候选
    const FieldInfo* findField(const std::string& binaryName,
                               const std::string& name) const;
};
```

**记录字段清单的取舍说明**：`ClassRecord` 不存方法体、不存注解内容、不存 `Code` 属性、不存局部变量表；`FieldInfo`/`MethodInfo` 不存源码行号（class 文件无行号；行号映射只针对 `.t` 源码，见设计 §5.6）。表内全部字符串为 UTF-8（class 文件内的 MUTF-8 在解析时已转码；含代理对的字符按 UTF-8 编码，`\u0000` 还原为 `U+0000`）。

**序列化形态（供跨 TU 共享与增量缓存复用）**：绑定表以内容哈希为缓存键：键 = 全部依赖包的 `(包路径, 包文件 SHA-256, 不打包标志, 排除表)` 列表的哈希 + 编译器版本号 + `maxClassMajor`；键命中即复用上次的序列化表，不重读 class 文件（复用设计 §2.4 第 6 条“内容哈希为准、存疑即重编”的缓存哲学）。序列化格式为编译器内部二进制 blob（只读快照，不作跨版本兼容承诺；版本号变化即失效重建）。第 1 阶段只定“有缓存、键如上、失效即重建”三条，不定 blob 的字节格式（格式由实现组在模块内定，须写进模块注释）。绑定表缓存是否进第 1 阶段待拍板（§11 第 24 条）：提案为第 1 阶段先不接缓存、每次构建全量重读 48 个包，第 4 阶段再接内容哈希缓存。

**过滤规则汇总**：`ACC_SYNTHETIC` / `ACC_BRIDGE` 成员丢弃，不进表；`private` 成员默认丢弃，**只留 `.d.t` 点名的**（保留动作在 `dt_validator` 校验时触发）；`major > 52` 的 class 报错 BND-121，不静默跳过；`major < 45` 的 class 报错 BND-122（“class 版本过低，不支持”）；同一类内同名同描述符重复报错 BND-117。

**版本过滤表**（第 0 阶段结论的落地）：

| class major | Java 版本 | 第 1 阶段动作 |
|---:|---|---|
| < 45 | 早于 JDK 1.0.2 | 报错 BND-122 |
| 45…52 | JDK 1.0.2 … Java 8 | 接受 |
| > 52 | Java 9+ | 报错 BND-121（附包路径、条目路径、major 值） |

过滤表**只按 major 数值设限，不按 API 级别设限**（class major ↔ Android API 级别的官方对照表仍未核实，见 §11 第 25 条）。将来引入 major 53+ 的包：须先重跑第 0 阶段 P0-2 探针再上调阈值；上调阈值是改 `BindingOptions.maxClassMajor` 一行 + 更新本节表格 + 重跑全部绑定套件，不改解析逻辑。阈值不设命令行开关（`--max-class-major` 不提供）：过滤表是编译器版本的一部分，不是用户可调参数；用户拿到 BND-121 时的修复路径是换包（用 major ≤ 52 的版本），不是调阈值。

**绑定表不做的事（与语义分析的分界）**：不做“Java 类型 → 结绳类型”的语义映射（如 `java.lang.String` 对应结绳的 `文本`）：映射规则由语义分析组定义，绑定表只提供 `TypeRef`（描述符级事实）。不做重载决议：绑定表只提供“按名取全部候选”（`findMethodsByName`），决议（按实参类型选最匹配）由语义分析做；决议歧义报错的位置也在语义分析。不做可见性检查：绑定表记录 `accessFlags`，调用点是否可见（`private`/`protected`/包私有）由语义分析按调用点所在包判定。

**重复类处理**：判定在**包间**进行（同一包内的 MR 版本选择见 §5.2，不算重复）：key = 二进制类名；若 key 未见过，建记录，`sources = [当前来源]`；若 key 见过，当前 class 字节 SHA-256 == 已存记录任一来源的 SHA-256 时去重（`sources` 追加当前来源，全部来源都保留在记录里，供诊断与 `--verbose` 追溯）；否则报错 BND-131，指明两个来源（包路径 + 条目路径 + SHA-256 前 16 位）与类名，报错文案须同时列出“已存来源”与“冲突来源”，不只列一个。逐字节相同的判定标准是**整个 class 文件字节的 SHA-256**，不是“字段/方法集合相同”——后者会把“同名同签名但实现不同”的类误判为相同（方法体不同即不同，绑定表虽不存方法体，但字节哈希能捕捉它）。报错后继续扫描其余包（把全部重复类冲突一次报全），但 `loadBindings` 整体仍失败。显式排除（§5.5 的 `排除=…`）是重复类的唯一合法解法：用户在 `@外部依赖库` 里写 `排除=…` 排除掉其中一方的类，被排除的类不参与建表、不参与重复判定。

**方法重载：按“名 + 描述符”双键登记**：绑定表内方法键为 `(类名, 方法名, 描述符)` 三元组；同一类内同名不同描述符的方法共存，各占一条记录（设计 §4.3）。查询分两档：`findMethod(类, 名, 描述符)` 精确命中（供 `.d.t` 校验与已知签名的调用点）；`findMethodsByName(类, 名)` 返回全部重载候选（供语义分析的重载决议；决议规则与歧义报错由语义分析组定）。诊断要求：重载决议歧义时，语义分析的报错须列出全部候选方法的描述符（绑定表提供候选列表，文案由语义分析组写）。`<init>` 同样按双键登记（多个构造器共存是合法的），但不进入结绳侧可调用表（F3=A，无构造器调用；`<init>` 只在原生后端分配对象后由运行时按字段初始化序列调用）。

### 5.5 `@外部依赖库` 语义（定稿）

形态（沿用设计 §4.5，补全路径与目录规则）：

```
@外部依赖库("libs/appcompat.aar")                          // 参与编译与打包
@外部依赖库("libs/compile-only.aar", 不打包=真)            // 仅编译期依赖
@外部依赖库("libs/mixed.aar", 不打包=真, 排除="com.example.Foo, com.example.Bar")
@外部依赖库("libs/")                                       // 目录形态：取目录下全部 .aar/.jar
```

| 规则 | 内容 |
|---|---|
| 路径基准 | 以声明所在的 `.t` 文件目录为基准；建议相对路径 + `/` 分隔；绝对路径允许（但工程内建议不用，跨机器构建会失效） |
| 目录形态 | 路径指向目录时，取目录下**直接子项**的全部 `.aar`/`.jar`（不递归子目录）；按文件名字典序排序后依次读入（保证确定性）；目录为空报错 BND-141（“依赖目录为空”） |
| 路径不存在 | 报错 BND-142（附声明位置与解析后的绝对路径） |
| 参与打包（默认） | 类绑定可见；第 2 阶段起，其 `classes.jar` 的类可进 DEX、资源可进 APK（第 1 阶段无 DEX/资源打包，只记标志位供第 2 阶段用） |
| `不打包=真` | 类绑定可见（语义分析可查）；打包时不含其 `classes.jar` 与资源；**运行时触达即链接期报错**：原生后端在链接集里不含该依赖的符号，链接失败即报错（PKG-431，附类名与来源包），不在运行时才炸；第 1 阶段的链接集由原生后端组维护，D 组只提供“该类来自不打包依赖”的标记（`ClassRecord` 的来源包携带 `packaged=false`） |
| `排除=…` | 逗号分隔的二进制类名列表（`/` 分隔，如 `com/example/Foo`；也接受 `.` 分隔，解析时统一转 `/`）；被排除的类不读入绑定表、不参与重复判定；排除名在包内不存在时记警告 `BND-195`（“排除的类不存在”，附类名），不报错；`排除` 与 `不打包=真` 可叠加（先排除、再按不打包处理剩余类） |
| 依赖传递 | 一期只支持扁平声明：所有依赖须在工程里显式列出；AAR 自身的传递依赖（POM）一期不解析（设计 §4.3） |
| 重复声明 | 同一包路径被声明两次：若两次的 `不打包`/`排除` 完全一致，去重（记警告 `BND-196`）；不一致报错 BND-143（“同一依赖声明冲突”，附两次声明位置） |
| 声明位置 | `@外部依赖库` 只允许出现在文件顶层（类外）；类内出现报错 DT-231（由语义分析在收集声明时报） |

### 5.6 `.d.t` 校验细化

**总原则**：`.d.t` 文件是**人写的绑定声明**：只含声明、类型信息、`@输出名` 映射与平台注解；方法体写作 `= ...`（沿用 tiec 的形态，见设计 §4.2）；类头带 `@禁止输出`（只提供声明，不由编译器生成实现）与 `@输出名("原生名")`；静态成员带 `@静态`。**中文名的唯一来源**：class 文件里没有中文名；没有 `.d.t` 声明的 Java 类型，结绳代码里只能用全限定名引用，不能用中文短名（设计 §4.2）。**逐项校验**：`.d.t` 里声明的每个类、每个方法、每个字段，编译器都在绑定信息表里按“类名 + 方法名 + 描述符”核对；签名对不上即**编译期报错**（DT-21x），不在运行时才炸。`.d.t` 文件本身由前端解析（与普通 `.t` 同一解析器，`.d.t` 后缀只作“声明文件”标记）；校验在语义分析的登记遍之后、检查遍之前进行（顺序：绑定表建好 → `.d.t` 登记中文名 → 逐项校验 → 校验通过后中文名反向索引才生效；校验失败的中文名**不进入**反向索引，避免错误级联）。

**校验规则（逐项）**：

| # | 校验项 | 规则 | 失败 |
|---|---|---|---|
| R1 | 类存在 | `.d.t` 类声明的 `@指代类("全限定名")` 或 `@TiecodeClass("结绳类名")` 所指的 Java 类须在绑定表里存在（`@指代类` 用 `.` 分隔，解析时统一转二进制名 `/`；`/` 形态不再接受，报 DT-233，D-INT-100） | DT-201（附 `.d.t` 位置与二进制名） |
| R2 | 方法签名 | 声明的每个方法：名 + 参数类型列表 + 返回类型须与绑定表里同一类的某方法**逐项相等**（参数类型按描述符比较，泛型擦除后比较；`Signature` 泛型形不参与比较） | DT-211（附期望签名与绑定表里最接近的候选——“最接近”指定为同名方法中参数个数相同的那个；无同名方法时附“该类无此名方法”） |
| R3 | 字段签名 | 声明的每个字段：名 + 字段类型须与绑定表里同一类的某字段相等 | DT-212（附期望类型与实际类型） |
| R4 | 静态性一致 | `.d.t` 声明 `@静态` 的成员，绑定表里须为 `static`；未声明 `@静态` 的成员，绑定表里须为非 `static`；不一致即错（不静默改） | DT-213 |
| R5 | 构造器禁声明 | `.d.t` 不得声明构造器（F3=A，无构造器）；出现名为 `创建` 或 `<init>` 的方法声明报错 | DT-214 |
| R6 | 中文名唯一 | 同一包内，同一中文类名只能指一个 Java 类；同一类内，同一中文成员名只能指一个 (名, 描述符)；冲突即错，不取第一个 | DT-215（附两次声明位置） |
| R7 | 中文名形态 | 中文类名/成员名须为合法标识符（CJK 字母/下划线开头，后接 CJK 字母/数字/下划线）；含 ASCII 标点、空格、空串报错 | DT-216 |
| R8 | 重复声明 | 同一 `.d.t` 内或跨 `.d.t` 文件重复声明同一 Java 成员（同一 (类, 名, 描述符)）：声明内容完全一致时去重（警告 DT-291）；不一致时报错 | DT-217 |
| R9 | 未声明的 Java 类型 | 结绳代码引用了绑定表里存在、但无 `.d.t` 声明的 Java 类型：允许用全限定名引用（不报错），中文短名引用报错（由语义分析报“未声明的中文名”，错误码 DT-218） | DT-218 |
| R10 | 私有成员 | `.d.t` 声明了 `private` 成员：校验通过后该成员**保留**进绑定表（见 §5.4 的保留规则）；声明了 `private` 但绑定表里不存在该成员，仍按 R2/R3 报 DT-211/DT-212（不因私有而放宽） | — |

**签名比较的细节**：参数类型比较在**描述符层**做：`.d.t` 声明里写的是结绳类型名（如 `文本`、`整数`），校验时先经“结绳类型 → 描述符”的映射表换算（映射表由语义分析组提供，只规定比较发生在换算后的描述符上）；换算失败（未知类型名）由语义分析先报错，校验不继续。`void` 返回：`.d.t` 方法无返回类型声明时，期望返回描述符为 `V`；绑定表里返回非 `V` 即 DT-211。可变参数（`varargs`）：`.d.t` 声明的最后一个参数若为数组类型且绑定表里方法带 `ACC_VARARGS`，按“数组形”比较（不展开为变长）；`.d.t` 不得用变长写法声明 varargs 方法（写法待定，见 §11 第 26 条）。泛型：只比较擦除后描述符；`Signature` 泛型形不一致不报错（JVMS 本身不要求 Signature 与描述符之外的任何东西一致；擦除一致性校验只在 class 解析时做一次，不在 `.d.t` 校验时重复做）。

**标记的校验点**：

| 标记 | 出现位置 | 校验点 |
|---|---|---|
| `@指代类("全限定名")` | 类头 | R1：全限定名（`.` 分隔）须在绑定表里存在；与 `@TiecodeClass` 二选一，不可同现（同现报错 DT-221）；`/` 形态报 DT-233（D-INT-100） |
| `@TiecodeClass("结绳类名")` | 类头 | 结绳类名即中文名（R6/R7）；须同时有 `@输出名` 或 `@TiecodeAlias` 给出原生完整类名，否则无法定位 Java 类，报错 DT-222 |
| `@TiecodeAlias("原生完整类名")` | 类头 | 原生完整类名须在绑定表里存在（同 R1）；与 `@指代类` 指向同一类时须一致，不一致报错 DT-223 |
| `@导入Java("二进制名")` | 文件顶层 | 引入的 Java 类型须在绑定表里存在（不存在报错 DT-224）；引入后该类型进入当前文件作用域（短名可用全限定名的最后一段；与已有符号重名即歧义报错，由语义分析报） |
| `@TiecodeMethod("方法签名")` | 方法声明 | 签名串格式见下；解析失败报错 DT-225；解析成功后按 R2 校验 |
| `@TiecodeGetter` / `@TiecodeSetter` | 属性读/写声明 | 须对应绑定表里的一个方法：Getter 对应无参、返回非 `V` 的方法；Setter 对应单参、返回 `V` 的方法；对应不上报错 DT-226 |
| `@TiecodeDeclareEvent("事件名")` | 事件声明 | 事件名须为合法标识符；同一类内事件名不得重复（重复报错 DT-227）；事件所指的平台回调方法（如 `onClick`）是否存在**不校验**（事件是结绳侧概念，不要求绑定表里有同名 Java 方法） |
| `@输出名("原生名")` | 类/成员头 | 原生名须与绑定表里的名一致（类：二进制名最后一段；成员：方法/字段名）；不一致报错 DT-228 |
| `@禁止输出` | 类头 | 只作标记：该类不生成类定义（IR 里只以绑定引用出现）；无校验点，但与 `@强制输出` 同现报错 DT-229 |
| `@强制输出` | 类/成员头 | 只作标记（防裁剪）；无校验点 |
| `@静态` / `@隐藏` / `@禁止创建对象` | 成员/类头 | `@静态` 按 R4 校验；`@隐藏` 校验点：被隐藏的成员不得再被结绳代码引用（引用即报错，由语义分析报，错误码 DT-230）；`@禁止创建对象` 与 `创建` 调用同现由语义分析报（错误码 DT-232） |

**`@TiecodeMethod` 签名串格式**（本次新定）：签名串形态为 `方法名(参数类型, …): 返回类型`，其中类型用 Java 二进制名（`/` 或 `.` 分隔均可）或基本类型字母（`B C D F I J S Z V`，`V` 只许作返回类型）；参数为空写作 `方法名(): 返回类型`；字符串须能完整解析，多余字符、缺括号、未知类型字母均报 DT-225。示例形态（自写形状，非 `.t` 原文）：`@TiecodeMethod("setTitle(java/lang/CharSequence): void")`。该格式只用于 `.d.t` 里的标记值，不进入结绳语言本身。

**中文名反向索引的填入时机**：校验全部通过后，`dt_validator` 把（中文类名 → 记录下标）与（中文成员名 → (记录下标, 成员下标)）写入 `BindingTable.byChineseClassName` / `byChineseMemberName`。任一校验失败：该文件全部中文名不入索引；其他校验通过的文件的中文名正常入索引（按文件隔离，避免一个坏文件拖垮全部绑定）。中文名解析顺序（语义分析侧）：同文件中文名 → 同包中文名 → 显式导入 → 全限定名（与设计 §1.3 的顺序一致；歧义报错）。

**`.d.t` 生成工具：只定输入输出，不设计实现**：定位为独立的辅助工具，不属于编译器本体；不参与 `tiecc build` 流程；由用户或标准库维护者显式调用。输入：(a) 一个或多个 jar/aar 包路径；(b) 可选的人工映射表（文件格式待定，见 §11 第 27 条）：Java 二进制名 → 中文名的映射行；无映射表时，工具只生成“无中文名”的声明骨架（类名/成员名用 Java 名原文占位，并标记 `TODO-中文名` 注释行）。输出：一个或多个 `.d.t` 声明文件：每类一个文件或每包一个文件（由调用参数定）；内容只含声明、类型信息、`@输出名` 映射与平台注解；方法体一律写作 `= ...`；类头带 `@禁止输出`；静态成员带 `@静态`；不生成任何实现代码、不生成任何方法体逻辑。输出保证：工具输出的 `.d.t` 须能通过本节的全部校验（工具自带“生成后自校验”一步：调 `dt_validator` 对刚生成的 `.d.t` 跑一遍校验，不过即报错不写盘）。工具的内部实现（语言、解析方式、映射表格式细节）不在本设计内。

### 5.7 R.txt 读表与资源

**R.txt 读表（第 1 阶段做完）**：格式（第 0 阶段已证实，可直接按此实现，不必再留“格式未定”分支）：每行四列 `int` 或 `int[]`、资源类型、资源名、值；整行匹配正则 `^(int(?:\[\])?) (\w+) (\w+) (.+)$`（Chromium 正则补行首 `^`，第 0 阶段在 15,114 行上符合率 100%）。读表步骤：按行读（UTF-8；BOM 若存在则跳过首行 BOM；`\r\n` 与 `\n` 均接受，行尾空白不计）；每行须完整匹配正则；**任一行不匹配即报错**（BND-151，附包路径与行号），不猜、不跳过该行；值列解析：`int` 行的值须为单个 `0x[0-9a-fA-F]+`；`int[]` 行的值须为 `{ 0x…, 0x…, … }` 形态（花括号内逗号分隔的十六进制数，允许空数组 `{}`）；格式不符报错 BND-152；资源类型与资源名须为 `\w+`（正则已保证）；类型名不在已知列表（`anim`/`attr`/`color`/`dimen`/`drawable`/`id`/`layout`/`string`/`style`/`styleable` 等）时**不报错**（类型集合开放扩展），只记录。读表产物：

```cpp
struct ResourceEntry {
    std::string kind;        // "int" 或 "int[]"
    std::string type;        // 如 "string"、"layout"
    std::string name;        // 如 "app_name"
    std::vector<uint32_t> values; // int 行含 1 个值；int[] 行含 N 个值
    std::string sourceAar;   // 来源 AAR 包路径
};
struct RTable {
    // 键：(type, name)；值：全部来源的条目（去重与胜出在 resource_table 里做，见下）
    std::vector<ResourceEntry> entries;
    const ResourceEntry* find(const std::string& type, const std::string& name) const;
};
```

性能基线：15,114 行规模的单包读表（含正则全行校验）< 50 ms；48 包全量读表 < 500 ms（主机实测，见 §8.4）。超基线即记性能回归（不阻塞构建，但须在构建小结里标出）。

**资源 ID 分配：第 1 阶段做到哪一步**：

| 步骤 | 第 1 阶段 | 说明 |
|---|---|---|
| 读表 | 做 | 全部 AAR 的 R.txt 都读，格式全行校验 |
| 跨 AAR 去重 | 做（表层级） | 同一 `(type, name)` 在多个 AAR 出现时，按“app 优先、依赖列表靠前者优先”的规则定胜出者；**胜出者与落选者都记录**在资源表里（落选者进 `losers` 列表，供诊断与 `--verbose` 追溯）；冲突本身不报错 |
| ID 分配（最终重编号） | **不做** | AAR 里的 R.txt 值是库编译时的占位 ID，最终 ID 须在打包期统一编号；第 1 阶段**保留占位 ID 原值**，记为“暂定 ID”（`provisional=true`）；最终重编号随第 3 阶段资源管线一起做 |
| 资源表提供给两后端 | 做（一半） | 原生后端在第 1 阶段**不引用**资源 ID（无资源引用点）；资源表只作为数据提供给第 3 阶段；第 1 阶段的资源表只用于自查：同一 `(type, name)` 在 app 与 AAR 间冲突时，app 胜出（app 的 `res/` 在第 1 阶段尚无内容，规则先占位） |
| 同名资源冲突报错 | 不做 | 冲突按规则静默胜出，不报错；胜出关系写入构建日志（`--verbose` 可见） |

```cpp
struct ResourceTableEntry {
    std::string type, name;
    ResourceEntry winner;              // 胜出条目（含暂定 ID）
    std::vector<ResourceEntry> losers; // 落选条目（来源包 + 占位 ID）
    bool provisional = true;           // 第 1 阶段恒为 true；第 3 阶段重编号后置 false
};
```

**AAR 清单合并：第 1 阶段做到哪一步**：**做**：解析每个 AAR 的 `/AndroidManifest.xml`（二进制 XML，只读到能取 `package`、`uses-sdk/minSdkVersion`、`uses-permission` 三类节点为止的最小解析；完整 AXML 解析器见 §6.3，复用同一模块），做两件事：(a) `minSdkVersion` 检查：库的 `minSdkVersion` 不得高于 app 的 `minSdkVersion`（官方文档确认），高于即报错 MFT-331（附库包路径与两值）；(b) `uses-permission` 合并：库声明的权限并入 Manifest 声明表（权限集合并，去重；与源码级 `@附加权限` 冲突时不报错，源码级优先——同一权限出现两次只记一次）。**不做**：组件合并（activity/service/receiver/provider）、`uses-feature` 合并、`<application>` 属性合并、`<queries>` 合并——全部随第 2 阶段载体类落地时一起做（组件声明须等载体类模板）。AAR 清单的 `targetSdkVersion`：第 1 阶段**忽略**（app 配置为准）；AAR 清单缺 `package` 属性时记警告 MFT-391，不阻塞。

**AAR `/res/`：第 1 阶段不读、不复制**。第 1 阶段不读 AAR 的 `/res/`、不将其复制进 APK；理由：没有资源编译，复制过去的 XML 资源是源码形态 XML，不是二进制 XML，ART/系统读不到；复制等于制造“看起来有、实际不可用”的资源。相应地，第 1 阶段的资源表只含 R.txt 条目，不含 `res/` 内容；第 3 阶段资源管线落地时再把 `res/` 纳入（读表 → 编译 → 打包 → 重编号，一次做全）。若用户代码在第 1 阶段引用了资源（如 `R.string.app_name` 形态的访问）：语义分析报“第 1 阶段不支持资源引用”（编译期错误，不是警告；错误码由语义分析组定）。

### 5.8 绑定读取器的自测点（供 §8 套件引用）

- 最小合法 class（空类、无字段无方法）解析通过；含 `long`/`double` 常量（占两槽）的 class 解析后常量池索引不错位（回归用例：后随条目的索引须与 javap 式人工核对一致——人工核对只核对索引号，不贴 class 字节）。
- major 51/52 接受、53 报错 BND-121；非法 magic 报错 BND-101；截断文件报错 BND-115。
- 同一类在两包中逐字节相同 → 去重且 `sources` 记两条；内容不同 → BND-131 指明两来源。
- MR JAR：取最大 `N ≤ 8` 的版本化条目；`N=9` 条目被跳过且有警告 BND-194。
- R.txt 15,114 行规模的读表性能基线：单次读表（含正则全行校验）< 50 ms（主机实测，见 §8.4）。

---

## §6 Manifest 泛化 + 打包细化

### 6.1 声明表三层（设计 §6.2 的落地）

声明表是 Manifest 生成的唯一输入；三层按优先级从高到低合并（高优先级胜出；同层内重复声明去重，不报错；跨层冲突时高优先级覆盖低优先级，并记一条 `--verbose` 可见的覆盖记录）。

```cpp
struct ManifestDecl {
    // 第 1 层：源码级声明（@附加权限 / @附加清单），由语义分析收集
    std::vector<std::string> sourcePermissions;   // @附加权限("权限名") 的原始串
    std::vector<ManifestFragment> sourceFragments; // @附加清单 的结构化节点（§6.2）
    // 第 2 层：能力声明（能力名 → 声明清单的开放映射表）
    std::vector<std::string> capabilities;        // tiecc --capability / 工程配置列出的能力名
    // 第 3 层：组件声明（编译器自动生成）
    std::vector<ComponentDecl> autoComponents;    // 第 1 阶段：只有主 Activity
                                                  // 第 2 阶段起：+ 载体类对应的组件
    // 合并结果（由 manifest_table 算出，供 axml 消费）
    std::set<std::string> permissions;   // 合并后的权限集合
    std::vector<QueryDecl> queries;      // 合并后的 queries（第 1 阶段只来自能力表）
    std::string minSdk = "26", targetSdk = "35"; // 工程配置（Q4）；AAR 的 minSdk 只作检查（§5.7）
    std::string packageName, label, versionName;
    int versionCode = 1;
};
struct CapabilityEntry {
    std::string name;                        // 如 "notify"
    std::vector<std::string> permissions;    // 该能力需要的权限
    std::vector<QueryDecl> queries;          // 该能力需要的 queries（如 webview 的 intent 查询）
    std::vector<ComponentDecl> components;   // 该能力需要的组件（第 1 阶段为空）
};
```

**能力表**：第 1 阶段的能力名 → 声明清单映射表开放扩展（新增能力只加表行，不改代码）；初始 seeded 四项与 Aster 的 4 个固定 tick（`notify`/`wifi-scan`/`tts`/`webview`）**声明内容等价**（权限与 queries 逐项照搬 Aster `ManifestCaps` 的已有映射，只换承载结构）；能力名未知时报错 CLI-011（附已知能力名列表）。能力表以数据文件形态存放（`src/manifest/capabilities.def`，每行 `能力名 = 权限…; queries…`，格式由实现组定，须写进模块注释），不硬编码在 C++ 里。

**合并规则**：权限：三层全部并入集合，去重；`@附加权限` 的权限名须为合法 Android 权限形态（`[a-zA-Z][a-zA-Z0-9_]*(\.[a-zA-Z][a-zA-Z0-9_]*)+`，如 `android.permission.CAMERA`；自定义权限亦须含至少一个 `.`）；非法形态在语义分析收集时即报错 MFT-301。组件：第 1 阶段只有主 Activity（§6.3）；第 2 阶段起载体类组件由事件组提供、经同一张表合并。`minSdk`/`targetSdk`：只取工程配置；`@附加清单` 里写 `uses-sdk` 节点**不允许**（见 §6.2 的节点白名单，`uses-sdk` 不在白名单内，出现即报错 MFT-302）。

### 6.2 `@附加清单` 片段语义分析期结构化校验

`@附加清单("内容", 节点="…")` 的片段在**语义分析期**解析为结构化节点，不是原样透传字符串（设计 §1.2）；校验失败即编译期报错。

**片段解析**：`内容` 须为单个 XML 元素（可含子元素与属性）；多根元素、空串、非 XML 文本报错 MFT-303（附片段原文前 80 字符）。`节点` 参数指定挂接位置，取值只许：`manifest`（根节点下）、`application`（`<application>` 下）、`activity`（主 Activity 下）、`queries`（`<queries>` 下）；其他值报错 MFT-304。`节点` 省略时默认 `application`（暂定默认挂接点，须以 tiec 公开文档为准核实，见 §11 第 28 条）。`${参数名}` 替换：只允许常量参数——参数须为同一文件内 `常量` 声明的字符串常量，或工程配置（`tie.proj` / `tiedirect.proj` 的 `[android]` 节，见 §11 第 2 条）的字符串值；替换在 Manifest 生成期做；参数未定义、或值不是字符串常量，报错 MFT-305；`${…}` 内出现表达式、函数调用一律报错（只许裸参数名）。

**节点白名单（节点名 × 挂接位置）**：

| 节点名 | 允许的挂接位置 | 说明 |
|---|---|---|
| `uses-permission` | `manifest` | 须带 `android:name` 属性；缺属性报错 MFT-306 |
| `uses-feature` | `manifest` | 须带 `android:name` 或 `android:glEsVersion` |
| `permission` | `manifest` | 自定义权限声明 |
| `queries` | `manifest` | 其子元素只许 `package` / `intent` / `provider` |
| `activity` | `application` | 须带 `android:name`；第 1 阶段只许声明主 Activity 之外的 activity（主 Activity 由编译器生成，重复声明主 Activity 报错 MFT-307） |
| `service` / `receiver` / `provider` | `application` | 须带 `android:name`；第 1 阶段声明的组件若指向不存在的类（不在绑定表与本工程类表中），**警告** MFT-392（第 2 阶段起改为报错，见 §6.4） |
| `meta-data` | `application` / `activity` | 须带 `android:name` 与 `android:value`（或 `android:resource`，第 1 阶段 `android:resource` 报错 MFT-308——资源引用第 1 阶段不支持，见 §5.7） |
| `intent-filter` | `activity` / `service` / `receiver` | 子元素只许 `action` / `category` / `data` |
| `uses-library` | `application` | 须带 `android:name` |
| `uses-sdk` | —（任何位置都不许） | 见 §6.1；出现即 MFT-302 |

白名单外的节点名报错 MFT-301（附节点名与挂接位置、以及该位置允许的节点名列表）。属性名校验：属性须带 `android:` 前缀或为无前缀的已知属性（如 `name` 在 `uses-permission` 里不许，必须是 `android:name`）；未知属性名记警告 MFT-393（不阻塞，防新属性误杀），但属性值含 `${…}` 时仍按上条校验。片段之间冲突（如两个片段声明了同一 `android:name` 的 activity）：后者覆盖前者，记警告 MFT-394（附两次声明位置）；不报错（源码级声明以最后一次为准，与 tiec 的“后写覆盖”习惯一致）。

### 6.3 AXML 生成形态

AXML 生成器输入 `ManifestDecl`（合并后），输出二进制 XML 字节；复用 Aster 的自研 Builder 形态（`AXML::nativeActivity` 结构：manifest → uses-sdk → uses-permission/queries → application → activity → meta-data + intent-filter），不引入 aapt/aapt2。

**生成的节点骨架（第 1 阶段）**：

```
<manifest package=<工程包名> android:versionCode=<n> android:versionName=<串>>
  <uses-sdk android:minSdkVersion="26" android:targetSdkVersion="35" />
  <uses-permission android:name="…" />            <!-- 合并后的权限集合，字典序排列 -->
  <queries>…</queries>                            <!-- 有 queries 时才生成，无则省略整个节点 -->
  <application android:hasCode="false"             <!-- 第 1 阶段无 DEX -->
               android:label=<工程 label>
               android:icon="@mipmap/ic_launcher"  <!-- 见下：图标占位规则 -->
               android:theme="@android:style/Theme.NoTitleBar.Fullscreen">
    <activity android:name="android.app.NativeActivity"
              android:configChanges="orientation|keyboardHidden|screenSize|smallestScreenSize|screenLayout|uiMode"
              android:launchMode="singleTop"
              android:screenOrientation="unspecified">
      <meta-data android:name="android.app.lib_name" android:value=<so 名，不带 lib 前缀与 .so 后缀> />
      <intent-filter>
        <action android:name="android.intent.action.MAIN" />
        <category android:name="android.intent.category.LAUNCHER" />
      </intent-filter>
    </activity>
    <!-- @附加清单 挂接在 application 下的片段（按声明顺序） -->
  </application>
  <!-- @附加清单 挂接在 manifest 下的片段（按声明顺序） -->
</manifest>
```

**生成规则**：`package` 取工程配置；包名须符合 Android 包名形态（`[a-zA-Z][a-zA-Z0-9_]*(\.[a-zA-Z][a-zA-Z0-9_]*)+`，至少两段）；不合法报错 MFT-311（附包名与工程配置位置）。`label` 取工程配置（默认工程名）；`label` 可含中文（UTF-8 进字符串池）。`icon`：第 1 阶段固定写 `@mipmap/ic_launcher`（占位）；工程未提供图标资源时，AXML 里仍写该引用（系统在无资源时回退默认图标，不阻塞安装）；图标资源的实际打包随第 3 阶段资源管线。`configChanges` 取值为 `orientation|keyboardHidden|screenSize|smallestScreenSize|screenLayout|uiMode`（与 Aster 现有 NativeActivity AXML 的取值一致，只换承载结构）；用户不得在 `@附加清单` 里改主 Activity 的 `configChanges`（改即报错 MFT-309——主 Activity 的属性由编译器定型，源码片段不得覆盖）。`android.app.lib_name`：取链接产出的 `.so` 名（去 `lib` 前缀与 `.so` 后缀，如 `libapp.so` → `app`）；多 `.so` 时取主 `.so`（入口 `.so`，含 `ANativeActivity_onCreate` 的那个）；无主 `.so` 报错 PKG-432。字符串池：全部字符串去重后，属性名（有框架资源 ID 者）排在前面，其余串按字典序（UTF-16 码点序）排在后面（D-INT-128 第 3 项，与 aapt2 同构；此前为全部串按字典序排列）；资源映射（`resourceMap`）只覆盖池首的属性名（第 1 阶段为空——无编译资源 ID）；字符串池、资源映射、XML 树三段按 AXML 格式写出；写出后立即做一遍**自解析校验**（用同一模块的读路径把刚生成的 AXML 读回，节点数与属性数须与输入一致，否则报错 MFT-312，不写盘）。`versionCode`/`versionName`：取工程配置；未配置时默认 `1` / `"1.0"`。

### 6.4 打包自查清单（Manifest 侧）

| # | 检查 | 失败动作 | 阶段 |
|---|---|---|---|
| C1 | 声明了能力但缺对应权限/queries（能力表要求某权限，合并后集合里没有） | 报错 MFT-321（附能力名与缺的权限名） | 第 1 阶段 |
| C2 | `--abi` 与 ELF 头 `e_machine` 不一致（如 `--abi arm64-v8a` 但 `.so` 是 `EM_X86_64`） | 报错 PKG-401（附期望 ABI 与实际 `e_machine`） | 第 1 阶段 |
| C3 | AAR 的 `minSdkVersion` 高于 app 的 `minSdkVersion` | 报错 MFT-331 | 第 1 阶段 |
| C4 | 载体类在 DEX 里缺失（Manifest 引用了不存在的类） | **留待第 2 阶段**：第 1 阶段无 DEX、无载体类，此检查恒跳过；检查点与错误码预留为 MFT-341（第 2 阶段启用） | 第 2 阶段 |
| C5 | `@附加清单` 声明的组件指向不存在的类 | 第 1 阶段警告 MFT-392；第 2 阶段起改为报错 MFT-341（与 C4 合并） | 第 1→2 阶段 |
| C6 | 权限名非法形态 | 报错 MFT-301（收集期） | 第 1 阶段 |
| C7 | `package` 包名非法 | 报错 MFT-311 | 第 1 阶段 |
| C8 | 主 `.so` 缺失（无含 `ANativeActivity_onCreate` 的 `.so`） | 报错 PKG-432 | 第 1 阶段 |
| C9 | DEX 存在但 `hasCode=false`（或反之） | 第 1 阶段不适用（无 DEX）；第 2 阶段启用，错误码预留 MFT-342 | 第 2 阶段 |

自查在 ZIP 组装**之前**跑（不过即不组装、不签名、不写盘）；自查结果逐项写入 `--verbose` 日志（通过项记 `ok`，跳过项记 `skip(第 2 阶段)`）。

### 6.5 打包细化

**ZIP 组装：定序、对齐、定戳**：条目顺序（固定，与内容无关，保证确定性）：`AndroidManifest.xml` → `res/…`（第 1 阶段无）→ `assets/…`（第 1 阶段无）→ `lib/<abi>/lib*.so`（按 so 名字典序）→ `classes.dex`（第 1 阶段无）→ `META-INF/…`（签名时生成）。顺序固定后，同一输入的两次构建产出逐字节相同的 APK（见 §8.4 的逐字节比对测试）。压缩方法：`.so` 一律 `STORED`（不压缩——系统要求 `.so` 以未压缩形态存放才能直接 mmap；压缩过的 `.so` 安装后无法按页对齐加载）；其余条目（第 1 阶段只有 `AndroidManifest.xml`）用 `DEFLATED`（压缩级别 6，固定值）。页对齐：`.so` 条目的数据起始偏移按页对齐（默认页大小 **4096**，`--page-size` 可选 `4096|16384`；`.so` 页对齐默认值 4096 还是 16384 见 §11 第 29 条）；对齐用 ZIP `extra` 字段的 padding 实现（extra 字段只含对齐填充，不含时间戳扩展）；`AndroidManifest.xml` 不作页对齐要求（4 字节对齐即可）。时间戳：全部条目用固定时间戳 **1980-01-01 00:00:00 UTC**（DOS 时间 `0x0021 0x0000`）；不取文件 mtime、不取构建时间。固定戳是逐字节可复现构建的前提。ZIP64：第 1 阶段不用（APK < 4 GiB 时不写 ZIP64 扩展；超 4 GiB 报错 PKG-402——第 1 阶段的工程不可能达到，报错只是防呆）。

```cpp
struct ZipEntrySpec {
    std::string name;        // 条目名，如 "lib/arm64-v8a/libapp.so"
    std::vector<uint8_t> data; // 条目内容（内存中）
    uint16_t method;         // 0 = STORED，8 = DEFLATED
    size_t alignment = 1;    // 数据起始偏移对齐要求（.so 为页大小）
};
std::vector<uint8_t> assembleZip(const std::vector<ZipEntrySpec>& entries);
// 按 §6.5 的固定顺序重排 entries 后写出；顺序错、重名条目、对齐失败均报错 PKG-403。
```

**签名 v1+v2+v3 与内存内自验**（复用 Aster 的自研打包形态，不引入 apksigner/zipalign 外部工具）：签名顺序：先组装未签名 ZIP，再签名；签名算法 **RSA PKCS#1 v1.5 + SHA-256**（固定，不提供 ECDSA 选项——第 1 阶段只支持 RSA 密钥；ECDSA 密钥传入即报错 PKG-422，是否放宽见 §11 第 30 条）。**v1（JAR 签名）**：对除 `META-INF/` 外的全部条目算 SHA-256 摘要，写 `META-INF/MANIFEST.MF`；对 `MANIFEST.MF` 算摘要写 `META-INF/<ALIAS>.SF`；对 `.SF` 做 PKCS#7 签名写 `META-INF/<ALIAS>.RSA`（`<ALIAS>` 取密钥别名的大写化去空白形，默认 `TIECC`）。**v2**：在 ZIP 末尾（中央目录之前）插入 APK Signing Block（v2 块）：对全部条目内容（除中央目录与 EOCD 外）算摘要，摘要算法 SHA-256；块内含签名者块（证书 + 签名）。**v3**：复用 v2 的 content digest（不重算内容摘要），另写 v3 块（含密钥轮换信息占位——第 1 阶段轮换信息为空，是否启用见 §11 第 31 条）。**v1+v2+v3 缺一不可**：三重签名全部生成；任一失败即整体失败，不产“只签了 v1”的半成品 APK。

**内存内自验**（写盘前必做，不过即不写盘）：

| # | 自验项 | 失败 |
|---|---|---|
| V-S1 | v1：重算每个条目的 SHA-256，与 `MANIFEST.MF` 对照；重算 `.SF` 摘要，与 `.RSA` 内的 PKCS#7 对照 | PKG-441 |
| V-S2 | v2：重算 content digest，与 v2 块内摘要对照；验 RSA 签名（公钥验签） | PKG-442 |
| V-S3 | v3：块结构解析通过；content digest 与 v2 一致 | PKG-443 |
| V-S4 | ZIP 结构自验：中央目录可解析、条目数与组装时一致、`.so` 对齐偏移符合页大小 | PKG-444 |
| V-S5 | Manifest 自验：AXML 可解析、package 与工程配置一致、主 Activity 存在、`android.app.lib_name` 指向的 `.so` 在包内存在 | PKG-445 |

自验全部在内存中做（对 `std::vector<uint8_t>` 形态的 APK 字节做校验），通过后才写盘；写盘后不再二次验盘上文件（盘上文件与内存字节逐字节一致是写盘函数的责任，由 §8.4 的逐字节比对测试覆盖）。

**密钥管理**：debug（默认）首次自动生成，之后复用；生成位置为工程目录下的 `.tie/debug.keystore`（工程本地，不放用户主目录——工程换机器即换密钥，debug 密钥不跨工程共享）；生成时写一条 `--verbose` 行（“首次生成调试密钥：<路径>”）；复用时不打印密钥内容，只打印路径与指纹前 16 位；密钥文件权限 `0600`。debug 密钥规约（草案）：RSA 2048、SHA-256、有效期 30 年、别名 `tie-debug`、DN `CN=TieDirect Debug, O=TieDirect`；正式 DN 与有效期细节待拍板（§11 第 27 条）。release（`--release`）须自带 `--keystore <路径> --key-alias <别名>`；缺任一参数报错 PKG-421；编译器**绝不代造** release 密钥（代造即静默用弱密钥发布，禁止）；keystore 不存在、别名不存在、密码错误均报错 PKG-423（附原因，不回显密码）。密码传入：`--keystore-password-file <文件>` 或环境变量 `TIECC_KEYSTORE_PASSWORD`；**绝不接受命令行明文密码参数**（`--keystore-password <明文>` 不提供——会进 shell 历史与进程列表）；密码文件权限须 ≤ `0600`，否则警告 PKG-491（仍继续——警告不阻塞）；密码只存于内存，构建结束即清零（`explicit_bzero` 形态）。`tiecc new --apk`：建工程时即生成调试密钥（沿用 Aster 的做法）；生成失败（目录不可写）即 `new` 失败，不产半成品工程。

**打包总控：自查 → 组装 → 签名 → 自验 → 写盘**：

```cpp
struct ApkBuildInput {
    std::vector<uint8_t> manifestAxml;   // §6.3 产物
    std::vector<SoInput> sharedLibs;     // .so 字节 + abi + 是否主 so
    std::string abi;                     // 如 "arm64-v8a"
    SigningConfig signing;               // debug/release、keystore 路径、别名
    size_t pageSize = 4096;
    bool verbose = false;
};
struct ApkBuildOutput {
    std::vector<uint8_t> apkBytes;       // 内存中的 APK（写盘前）
    std::string sha256;                  // APK 字节的 SHA-256
    BuildSummary summary;                // 构建小结（见下）
};
ApkBuildOutput buildApk(const ApkBuildInput& in); // 任一步失败即抛错，不产半成品
```

**构建小结**（`--verbose` 结尾输出，固定格式）：

```
[build] 完成：app.apk
[build] 体积：APK 123,456 字节（.so 98,304 字节，Manifest 1,024 字节）
[build] 编译：12 个文件，9 个复用缓存，3 个新编；耗时 1.23 秒
[build] 链接：0.31 秒；打包：0.05 秒；签名：0.12 秒；自验：通过
[build] SHA-256：<64 位十六进制>
```

小结字段固定为：产物路径、APK 总字节、`.so` 字节、Manifest 字节、编译文件数/复用数/新编数、总耗时、各步耗时（编译/链接/打包/签名/自验）、自验结果、APK SHA-256。`--verbose` 的每行输出后立即刷盘（`flush`，Aster 的教训：verbose 行须刷盘，否则崩溃时日志丢失）。**JSON 形态的构建小结第 1 阶段不做**（只出人类可读文本；机器可读的构建摘要待第 4 阶段 IDE 服务需要时再定格式）。

---

## §7 CLI 形态

### 7.1 命令总表与全局约定

CLI 草稿名 `tiecc`（设计文档占位名 `newc`，正式名待拍板，见 §11 第 1 条）；第 1 阶段命令：`new`、`build`、`build-apk`、`diagnose`、`verify-apk`；`complete` 只留桩（见 §7.6）。

全局约定：全部命令 `--help` 输出用法并退出码 `0`；未知命令/未知参数报错 CLI-001（附“最接近的命令名”提示，如 `buid` → “是否指 `build`？”）；`--version` 输出 `tiecc <版本> (IR v<kIrVersion>, <git 短哈希>)`，版本格式待拍板（§11 第 32 条）。退出码：`0` 成功；`1` 编译错误（有诊断）；`2` 用法错误（参数错、文件缺失）；`3` 内部错误（编译器 bug：断言失败、未处理异常——此时须打印“请报 bug，附复现文件”提示并附堆栈符号化后的首帧）。诊断输出：默认只报首错（设计 §2.4 第 3 条，沿用 Aster 的 `diagnose` 首错模式）；`--verbose` 报全错；错误行格式固定为 `文件:行:列: 错误码: 消息`（与 §2.6 的诊断格式一致）。工作目录：命令默认在当前目录找工程配置（`tiedirect.proj`，见 S-6）；`--project <目录>` 可指定工程目录；找不到工程配置时：`new` 以外的命令报错 CLI-002（“当前目录不是 TieDirect 工程”）。输出目录：默认 `<工程>/out/`；`--out <目录>` 可改；输出目录不存在即创建；输出目录不可写报错 CLI-003。

### 7.2 `tiecc new`（建工程）

```
tiecc new <工程名> [--apk] [--language zh|en] [--path <目录>] [--no-git]
```

| 参数 | 说明 |
|---|---|
| `<工程名>` | 必填；可含中文（中文名走包名派生规则，见下）；空串、含 `/` 或 `\`、以 `.` 开头报错 CLI-021 |
| `--apk` | 建 APK 工程（带 `AndroidManifest` 生成配置与调试密钥生成）；缺省建控制台工程 |
| `--language zh\|en` | 工程默认语言；缺省 `zh`（设计 §1.1） |
| `--path <目录>` | 工程目录；缺省为当前目录下的 `<工程名>` 目录；目录已存在且非空报错 CLI-022 |
| `--no-git` | 不初始化 git 仓；缺省 `git init`（git 不可用时警告后继续，不报错） |

生成内容（`--apk`）：`tiedirect.proj`（工程配置，见 §7.7）、`src/main.t`（问候程序骨架，见 §8.1）、`.tie/debug.keystore`（调试密钥，生成规则见 §6.5）、`.gitignore`（忽略 `out/` 与 `.tie/`）。生成内容（控制台）：同上但无 `.tie/debug.keystore`（控制台工程不签名）。**包名派生**（沿用 Aster 的 `aster new` 规则，用户已定）：工程名转包名——非 ASCII 字符变 `_`、段首须字母、数字开头补 `a`、无剩余字符用 `app`、上限 115 字节；label 保留工程原名。示例：工程名 `我的应用` → 包名 `com.example.wodeyingyong`（前缀 `com.example.` 由工程配置 `[android] package_prefix` 定，默认 `com.example`）；工程名 `123app` → 包名段 `a123app`。`new` 成功后输出：工程路径、包名、label、下一步命令（`cd <目录> && tiecc build-apk`）。

### 7.3 `tiecc build`（编原生目标）

```
tiecc build [--project <目录>] [--out <目录>] [--abi arm64-v8a]
            [--release] [--verbose] [--jobs 1] [--language zh|en]
            [--no-registry-sharing] [--gc-sections]
```

| 参数 | 说明 |
|---|---|
| `--abi` | 目标 ABI；第 1 阶段只支持 `arm64-v8a`（其余值报错 CLI-031，附支持列表）；第 2 阶段起再扩 |
| `--release` | 优化构建（`-O2` 等价，见 §4.7）；缺省 debug（`-O0` + 完整符号） |
| `--verbose` | 输出全错与各步耗时；缺省只报首错与小结 |
| `--jobs 1` | 第 1 阶段串行构建（S-4）：`--jobs > 1` 报错 CLI-036（“第 1 阶段只支持串行构建，并行编译是第 4 阶段的事”） |
| `--language` | 覆盖工程默认语言（优先级见 §2.5）；非法值报错 CLI-033 |
| `--no-registry-sharing` | 逃生口：关闭跨 TU 注册表共享（沿用 Aster 的 Q7 逃生口；第 1 阶段注册表共享默认开） |
| `--gc-sections` | 链接期裁剪未引用段；第 1 阶段 `build` 默认关、`build-apk` 默认开（S-7） |
| `--strip` / `--no-strip` | strip 策略：`build` 默认 `--no-strip`（全留符号，供主机调试），`build-apk` 默认 `--strip`（去局部符号，留动态符号与 `.debug_*`）；D 组 N19（§10） |

执行流：读工程配置 → 收集源文件 → 词法/解析/语义/HIR/IR → AArch64 后端 → ELF 对象 → 链接成 `.so`（`--apk` 形态）或可执行文件（控制台形态，带 `main` 根）。产物：`<out>/<工程名>.so`（APK 工程）或 `<out>/<工程名>`（控制台工程）。**第 1 阶段 `build` 不产 APK**（产 APK 用 `build-apk`，见 §7.4）。

### 7.4 `tiecc build-apk`（端到端 APK）

```
tiecc build-apk [--project <目录>] [--out <目录>] [--abi arm64-v8a]
                [--release] [--keystore <路径> --key-alias <别名>]
                [--keystore-password-file <文件>]
                [--page-size 4096|16384] [--verbose] [--jobs 1]
                [--language zh|en] [--no-registry-sharing]
                [--capability <能力名> ...]
```

在 `build` 的全流程之后追加：Manifest 生成（§6.3）→ 自查 C1–C9（§6.4）→ ZIP 组装（§6.5）→ 签名 v1+v2+v3（§6.5）→ 内存内自验 V-S1–V-S5（§6.5）→ 写盘 → 构建小结（§6.5）。`--capability` 可重复，列出的能力名进入声明表第 2 层（§6.1）；未知能力名报错 CLI-011。产物：`<out>/<工程名>.apk` + 构建小结（含 APK SHA-256）。`--page-size` 缺省 4096；`--page-size 16384` 的默认值问题见 §11 第 29 条。`--release` 时须同时给 `--keystore` 与 `--key-alias`（缺一报错 PKG-421，见 §6.5）。

### 7.5 `tiecc diagnose`（只报首错）与 `tiecc verify-apk`（APK 自验）

`diagnose`：

```
tiecc diagnose <文件或目录> [--language zh|en] [--project <目录>] [--json]
```

只做词法→解析→语义三段，**只报首个错误**（诊断顺序：文件顺序 → 文件内位置顺序；首个错误的定位即停止，不再继续检查后续文件）；有错退出码 `1`，无错退出码 `0` 并输出 `ok`。不产任何产物（不写 IR、不写对象文件、不碰 `out/`）。用途：编辑器/IDE 的快速报错通道（与 Aster 的 `aster diagnose` 同定位）。`--json` 形态（D 组 N21，§10）：输出 JSON，含首错 + 全部错误清单 + 错误计数；文本模式只报首错。JSON 形态为 `{"first_error": {...}, "errors": [...], "error_count": N}`，每条错误含 `file/line/column/code/message` 五字段。

`verify-apk`：

```
tiecc verify-apk <apk 路径> [--verbose]
```

对磁盘上的 APK 做离线自验：ZIP 结构（中央目录可解析、条目数、`.so` 对齐）、签名 v1/v2/v3（重算摘要、验 RSA 签名）、Manifest（AXML 可解析、package、主 Activity、`lib_name` 指向的 `.so` 存在）。逐项输出 `ok`/`FAIL`（`--verbose` 时逐项列出）；任一项 FAIL 即退出码 `1`，全部通过退出码 `0`。**`verify-apk` 只验 APK 自身的完整性，不验应用逻辑、不跑应用、不连真机**（真机运行是 §8 的 V1–V5，与 `verify-apk` 无关）。

### 7.6 `complete` 只留桩

第 1 阶段的 `complete` 只留桩（S-5）：

```
tiecc complete --file <文件> --line <行> --column <列> [--stdin]
```

行为：打印 `complete: 第 4 阶段交付（当前为桩实现）` 并退出码 `2`（用法错误码——命令存在但未实现，退出码 `2` 而非 `1`，以示“不是编译错误，是未实现”）。第 4 阶段的完整形态（冷启动：读工程配置 → 全量解析 → 补全）保留为接口草案：参数形态同上，`--stdin` 表“读未保存正文”（编辑器传未保存内容时用）；补全结果格式（JSON 形态）由第 4 阶段定。

### 7.7 工程配置文件格式（`tiedirect.proj`）

工程文件提案名 `tiedirect.proj`（S-6；D 组拟 `tie.proj`，B 组拟 `tiedirect.proj`，以 B 组为准，仍待拍板，见 §11 第 2 条）。格式为 INI 形态（沿用 Aster 的 `aster.proj` 形态，键值对 + 节）：

```ini
[project]
name = 我的应用
language = zh            ; 工程默认语言：zh | en
version = 1.0            ; versionName
version_code = 1

[android]
package = com.example.wodeyingyong   ; 缺省时由 new 按派生规则填
package_prefix = com.example
min_sdk = 26
target_sdk = 35
label = 我的应用
abi = arm64-v8a

[dependencies]
; @外部依赖库 声明在源码里，不在工程文件里重复列出（单一事实来源）
```

**不进工程文件的东西**：依赖列表（只在源码 `@外部依赖库` 里声明，工程文件里不重复列出——单一事实来源原则；工程文件里出现 `[dependencies]` 节即警告 CLI-041“依赖声明已移至源码 `@外部依赖库`，本节被忽略”）。**逐文件语言覆盖**：工程配置 `[files]` 节可为单个文件指定语言：

```ini
[files]
src/legacy.t = en
```

`[files]` 的条目只对列出的文件生效；未列出的文件走六级优先级链（§2.5）。

### 7.8 退出码与错误输出格式（总表）

| 退出码 | 含义 | 示例 |
|---:|---|---|
| 0 | 成功 | 构建完成、诊断无错、`verify-apk` 全过 |
| 1 | 编译错误（有诊断） | 词法/解析/语义/IR/后端/绑定/Manifest/打包任一步的诊断错误 |
| 2 | 用法错误 | 未知命令/未知参数、文件缺失、工程配置缺失、`complete` 桩 |
| 3 | 内部错误 | 编译器断言失败、未处理异常（须打印“请报 bug”提示 + 首帧堆栈） |

错误行格式：`文件:行:列: 错误码: 消息`（与 §2.6 一致）；无位置的错误（工程配置、命令行）写 `tiecc: 错误码: 消息`。`--verbose` 时每个错误后附 `  提示：<修复建议>` 行（修复建议只写“怎么做”，不写“为什么”）。

---

## §8 测试与验证计划

### 8.1 问候程序形态

问候程序是第 1 阶段的端到端验证锚点：**无按钮**（不测试事件回调——事件是第 2 阶段的事；第 1 阶段只验证“程序能启动、能画出文本、能退出”）。

**形态（自写形状，非 `.t` 原文）**：

```
类 问候 : 活动
    方法 创建()
        文本.输出("你好 TieDirect")   // 控制台形态：stdout 输出固定文本 "你好 TieDirect"
    方法 绘制()
        // APK 形态：全屏绘制固定文本 "你好 TieDirect"（居中，系统字体）
```

文本固定为 `你好 TieDirect`（中英混合，覆盖 CJK 与 ASCII 两种渲染路径）。**控制台形态**：`tiecc build` 产可执行文件，运行后 stdout 恰好输出 `你好 TieDirect\n`，退出码 `0`（主机可测）。**APK 形态**：`tiecc build-apk` 产 APK；真机安装后启动，主 Activity 全屏显示 `你好 TieDirect`（居中）；返回键退出，退出码无异常（无崩溃、无 ANR、无黑屏）。**文本渲染路径**：第 1 阶段用系统字体光栅化（沿用 AsterUI 的“系统字体光栅化列为 M4”的已有决定——第 1 阶段不做自研点阵字库，字体走系统字体）；绘制 API 由原生后端组提供最小形态（`画文本(串, x, y)`，只画固定文本，不做布局、不做换行）。

**问候程序的退化**：若第 1 阶段末绘制 API 未就绪，问候程序退化为“控制台形态 + APK 空壳”：APK 只验证“能安装、能启动、不崩溃、日志里出现 `你好 TieDirect`”（`logcat` 关键字检查），不验证屏幕文本。该退化须用户点头（§11 第 33 条），不得由实现组自行决定。

### 8.2 套件组织方式

套件分四层，按“越底层越先跑、越上层越慢”的顺序组织；每层有独立的运行脚本与通过标准。

| 层 | 内容 | 运行位置 | 通过标准 |
|---|---|---|---|
| L1 单元 | 各模块的纯函数测试（词法器分词、常量池解析、描述符解析、IR 校验器、AXML 生成、ZIP 组装） | 主机 | 全部通过；任一失败即停 |
| L2 模块 | 模块间交接测试（前端→HIR→IR→后端的一段链路、绑定表建表→校验、Manifest 声明表→AXML） | 主机 | 全部通过 |
| L3 端到端 | 问候程序控制台形态（主机运行，stdout 比对）+ 问候程序 APK 形态（主机只做到 `verify-apk` 通过，见 §8.3） | 主机 | 控制台 stdout 逐字节一致；APK 自验全过 |
| L4 真机 | 问候程序 APK 真机安装/启动/显示/退出（V1–V5）+ 性能基线（启动耗时、APK 体积） | 真机（NX789J、SDK 36） | V1–V5 全过 |

**套件命名**：`test-<模块>-<序号>`（如 `test-lexer-001`、`test-binding-014`、`test-apk-003`）；每个套件一个目录，含 `input/`（输入文件）、`expected/`（期望输出）、`run.sh`（运行脚本，固定形态：跑命令 → 比对输出 → 打印 PASS/FAIL）。**期望输出形态**：文本输出用逐字节比对（`diff -u`）；二进制输出（`.so`、APK）用 SHA-256 比对（期望哈希写在 `expected/sha256.txt` 里）；诊断输出用“错误码 + 文件:行:列”比对（消息正文不比对——文案可改，码与位置不可改）。**回归基线**：每套件首次通过即锁定期望输出（`expected/` 入仓）；后续改动导致期望输出变化，须人工确认变化是“预期的”（改文案、改布局）还是“回归”（改错了），确认后才更新期望输出；无确认的期望输出更新不许提交。

**套件与模块的对应关系**（每模块至少一个套件）：

| 模块 | 套件前缀 | 最少套件数 |
|---|---|---|
| lexer | `test-lexer-*` | 8 |
| parser | `test-parser-*` | 12 |
| sema | `test-sema-*` | 15 |
| hir | `test-hir-*` | 6 |
| ir | `test-ir-*` | 10 |
| backend-aarch64 | `test-native-*` | 12 |
| binding | `test-binding-*` | 14 |
| manifest | `test-manifest-*` | 8 |
| packaging | `test-packaging-*` | 8 |
| cli | `test-cli-*` | 6 |
| 端到端 | `test-e2e-*` | 4 |
| **合计** | | **≥ 103** |

### 8.3 真机验证判定标准（V1–V5）

真机验证沿用 AsterUI 的 V1–V5 形态（判定标准与记录方式一致，只换验证对象为问候程序 APK）：

| # | 判定 | 通过标准 | 记录 |
|---|---|---|---|
| V1 | 安装 | `adb install <apk>` 返回 `Success`；安装后包名与工程配置一致 | 安装返回码 + 包名 |
| V2 | 启动 | 点击图标后 3 秒内出现主 Activity（无黑屏超过 3 秒、无 ANR 弹窗） | 启动耗时（秒，`logcat` 时间戳差） |
| V3 | 显示 | 屏幕中央显示 `你好 TieDirect`（中英混合文本完整可见、无截断、无乱码） | 真机截图（用户拍） |
| V4 | 退出 | 返回键退出，无崩溃弹窗；`logcat` 无 `FATAL EXCEPTION` | 退出方式 + logcat 关键字检查结果 |
| V5 | 复验 | 同一 APK 二次安装/启动，V1–V4 结果一致（无首次安装才通过的偶然性） | 两次结果对照 |

**判定方式**：V1/V2/V4/V5 由执行者（边聊）在真机日志里核实；V3（屏幕显示）由用户拍截图确认（用户是真机验证者，见长期记忆）。**V1–V5 全过才算第 1 阶段通过**；任一失败即第 1 阶段未通过，不以“主机全绿”代替。

### 8.4 主机可做 vs 必须真机

**主机可做（H1–H7）**：

| # | 验证 | 方法 | 通过标准 |
|---|---|---|---|
| H1 | 词法/解析/语义/HIR/IR 全部套件 | `run.sh` 逐套件跑 | 全部 PASS |
| H2 | 原生后端：`.so` 产出与符号表 | `readelf`/`objdump` 检查 `.so`：含 `ANativeActivity_onCreate`、`__td_init_all`、无未定义符号（除 libc/系统库） | 符号表与期望一致 |
| H3 | 问候程序控制台形态 | 主机运行可执行文件，stdout 比对 | stdout 逐字节 `你好 TieDirect\n`，退出码 `0` |
| H4 | APK 自验 | `tiecc verify-apk` | 全部 `ok` |
| H5 | 逐字节可复现构建 | 同一输入两次构建，APK SHA-256 一致 | 两次 SHA-256 相同 |
| H6 | 性能基线 | 问候程序干净构建耗时、APK 体积、R.txt 读表耗时（§5.7 基线） | 记录数值；超基线 2 倍即记回归 |
| H7 | 绑定读取器：48 包全量读表 | 读全部目标 AAR（48 个），建表无错 | 无 BND-1xx 错误；记录建表耗时 |

**必须真机（D1–D5）**：

| # | 验证 | 原因 |
|---|---|---|
| D1 | APK 安装（V1） | 主机无法模拟系统安装器行为（签名校验、权限授予） |
| D2 | 启动与显示（V2/V3） | 主机无 ART、无系统字体渲染、无屏幕 |
| D3 | 退出与崩溃检查（V4） | 主机无 Activity 生命周期 |
| D4 | 复验（V5） | 同 D1–D3 |
| D5 | 启动耗时基线 | 主机耗时与真机耗时无可比性（CPU/存储不同） |

**主机通过只是 provisional**（沿用长期记忆的判定：qemu/headless 通过只是 provisional，真机验证是真门禁）。第 1 阶段的交付标准是“主机 H1–H7 全过 + 真机 V1–V5 全过”，缺一不可。

### 8.5 每步的通过标准（总表）

| 步骤 | 通过标准 | 验证层 |
|---|---|---|
| 词法器 | L1 全部 PASS；关键字注册表 34 行全部可分词 | L1 |
| 解析器 | L1/L2 全部 PASS；40 项语法点清单中第 1 阶段做的 32 项全部有正向用例；8 项不做的全部有“暂不支持”用例（报 TD-F-306，见 §2.7） | L1/L2 |
| 语义分析 | L2 全部 PASS；Enter + Attribute 两遍的 15 个套件全过 | L2 |
| HIR | L2 全部 PASS；HIR 转储可读、节点数与期望一致 | L2 |
| IR | L1/L2 全部 PASS；IR 校验器 7 项全部有正向与反向用例；`.tir` 转储可读 | L1/L2 |
| 原生后端 | L1/L2 全部 PASS；H2 符号表检查通过；问候程序控制台形态 H3 通过 | L1/L2/L3 |
| 绑定读取器 | L1/L2 全部 PASS；H7 48 包全量读表通过；§5.8 自测点全过 | L1/L2 |
| Manifest/打包 | L1/L2 全部 PASS；H4 APK 自验通过；H5 逐字节可复现通过 | L1/L2/L3 |
| 端到端 | L3 全过；L4 真机 V1–V5 全过 | L3/L4 |

**性能基线（首次记录值即基线，后续回归以此为准）**：问候程序干净构建耗时（主机，目标 < 5 秒，含链接与签名）；APK 体积（目标 < 500 KB，含 `.so` 与 Manifest）；R.txt 单包读表 < 50 ms、48 包全量 < 500 ms；启动耗时（真机，V2 的 3 秒上限）。基线数值在首次真机通过后锁定进本节，之后每次改动超基线 2 倍即记性能回归（不阻塞构建，但须在构建小结里标出）。

---

## §9 工作量拆分

### 9.1 实现顺序与依赖（W1–W14）

实现顺序按“底层先行、上层后行、接口先冻结”的原则排；每步的入口条件是“其全部依赖步已交付并通过本节的通过标准”。

| # | 步骤 | 内容 | 依赖 | 接口冻结 |
|---|---|---|---|---|
| W1 | 公共基础设施 | `src/common/`：`Arena`、`Diagnostics`（错误码总表）、`SourceFile`、`Span`、UTF-8 工具、SHA-256、ZIP 读写、日志 | —（首步） | FZ1：诊断码总表与错误行格式（§2.6、附录 A） |
| W2 | 词法器 | `src/lexer/`：关键字注册表、归一化器、分词器、Token 流 | W1 | FZ2：Token 结构与关键字表（§2.1–§2.2） |
| W3 | 解析器 | `src/parser/`：递归下降解析器、AST、位置携带 | W2 | FZ3：AST 节点种类与位置结构（§2.3） |
| W4 | 语义分析 | `src/sema/`：Enter + Attribute 两遍、名字解析、类型检查、隐式转换 | W3 | FZ4：符号表结构与类型系统（§2.4） |
| W5 | HIR | `src/hir/`：AST→HIR 降法、HIR 转储 | W4 | FZ5：HIR 节点种类（§3.3） |
| W6 | IR | `src/ir/`：HIR→IR 降法、IR 校验器、`.tir` 转储 | W5 | FZ6：IR 节点种类与 `.tir` 格式（§3.1–§3.2） |
| W7 | 原生后端 | `src/backend-aarch64/`：指令选择、寄存器分配、ELF 发射、链接 | W6 | FZ7：IR→原生后端的公共契约（§3.4） |
| W8 | 绑定读取器 | `src/binding/`：ZIP 解包、class 解析、绑定表、`.d.t` 校验、R.txt 读表 | W1（公共基础设施）、W4（语义分析的查询接口） | —（复用 FZ4 的查询接口） |
| W9 | Manifest/打包 | `src/manifest/` + `src/packaging/`：声明表、AXML 生成、ZIP 组装、签名、自验 | W1、W8（AAR 清单合并需绑定表） | —（复用 FZ1 的诊断码） |
| W10 | CLI | `src/cli/`：`new`/`build`/`build-apk`/`diagnose`/`verify-apk`、`complete` 桩、工程配置解析 | W2–W9（全部模块的驱动接口） | —（CLI 参数形态见 §7） |
| W11 | 问候程序端到端 | 控制台形态 + APK 形态 + `verify-apk` 通过 | W10 | — |
| W12 | 套件补齐 | 103+ 套件全部写完并通过（L1–L3） | W2–W10（各模块的套件随模块写） | — |
| W13 | 真机验证 | V1–V5（用户拍截图确认 V3） | W11 | — |
| W14 | 文档与移交 | 本设计文档的“实施对照”更新（实际与设计不符处逐项登记）、模块注释补齐、构建小结基线锁定 | W13 | — |

**接口冻结点（FZ1–FZ7）**：FZ1–FZ7 是“冻结后改动须走变更登记”的接口点（改动须在本设计文档的附录 B 登记，并通知全部依赖模块的负责人）；冻结点不是“冻结后不许改”，而是“改动须有登记、有通知、有回归套件”。冻结顺序：FZ1（W1 末）→ FZ2（W2 末）→ FZ3（W3 末）→ FZ4（W4 末）→ FZ5（W5 末）→ FZ6（W6 末）→ FZ7（W7 末）。

### 9.2 并行度与人力假设

W1–W7 是串行链（每步依赖上一步的接口）；W8（绑定读取器）可与 W5–W7 并行（只依赖 W1 与 W4 的查询接口）；W9（Manifest/打包）可与 W7 并行（只依赖 W1 与 W8 的清单合并）；W10（CLI）须等 W2–W9 的驱动接口就绪；W12（套件）随各模块写，不单独占一轮。**人力假设**：本拆分不假设具体人数；若只有一人，按 W1→W14 串行走；若多人，W8 与 W9 可与主链并行，但须遵守“接口冻结点”的登记规则。

### 9.3 返工风险（R1–R4）

| # | 风险 | 触发条件 | 缓解 |
|---|---|---|---|
| R1 | B→A 解析器替换（@code 方案 B 换方案 A） | 第 3 阶段接方案 A 时，`@code` 的解析从“调用表达式子集”换成“Java 子集前端” | 隔离点已定：`@code` 的解析只在 `src/parser/at_code.cpp` 内；IR 层只认脱糖后的 `IR_CALL`/`IR_JNI_CALL`，不认 `@code` 源码形态；替换时只改解析器与脱糖，不改 IR 与后端（见 §2.7） |
| R2 | IR 改动波及两后端 | IR 节点种类、类型标注、公共契约任一改动，同时影响原生后端与（第 2 阶段的）DEX 后端 | 缓解：IR 改动须先改 IR 校验器与 `.tir` 转储，再改两后端；改动登记进附录 B；两后端的回归套件须同时跑（第 2 阶段起） |
| R3 | 绑定表结构改动波及语义分析与 `.d.t` 校验 | `ClassRecord`/`FieldInfo`/`MethodInfo` 的字段增减 | 缓解：绑定表只通过 §5.4 的查询接口对外暴露（语义分析不直接碰 vector）；字段增减须同步更新查询接口与 `.d.t` 校验的 R1–R10 |
| R4 | Manifest 声明表三层合并规则改动 | 能力表新增能力、AAR 清单合并范围扩大（第 2 阶段组件合并） | 缓解：能力表是数据文件（`capabilities.def`），新增能力只加表行；声明表合并逻辑集中在 `manifest_table.cpp` 一个文件内，不散落在各模块 |

### 9.4 第 1 阶段不做的事（再确认）

- @code 方案 A（Java 子集前端）：第 3 阶段。
- 接口、闭包、协程展开、英文关键字、顶级语句模式、`@外部Java文件`、透传类注解：第 3 阶段或更晚（见 §2.7）。
- DEX 后端（第 2 阶段）、载体类（第 2 阶段）、资源管线（第 3 阶段）、`complete` 完整形态（第 4 阶段）、并行编译（第 4 阶段）。
- 绑定表内容哈希缓存（§5.4，待拍板 §11 第 24 条）。
- 增量编译、IDE 服务、标准库重写（第 4 阶段及以后）。

---

## §10 本次新定事项（设计文档没定、这次定的，共 130 条）

本节合并四组草稿的新定事项：A 组 N1–N26（26 条）、B 组 ND-1–ND-30（30 条）、C 组 N1–N44（44 条）、D 组 N1–N30（30 条），共 130 条。编号保留各组原文编号以便追溯；“★”标出 §0.4 的合成裁决（S-1–S-10）直接相关的条目——即该条目在合成时被修正、废止或部分采纳，落点以终稿正文为准，不以草稿原文为准。未标 ★ 的条目按草稿原文采纳，落点见各组草稿与终稿正文的对应节。

### 10.1 A 组（模块布局与工作量，N1–N26）

| 编号 | 新定事项 | 落点 |
|---|---|---|
| A-N1 | `src/` 下 12 个子目录划分：`common/lexer/parser/sema/hir/ir/backend-aarch64/backend-dex/binding/manifest/packaging/cli`；`tests/` 按段分子目录；`runtime/` 第 1 阶段不存在 | §1.1 |
| A-N2 | 头文件与实现同目录配对（`name.h`/`name.cpp`），不设顶层 `include/` | §1.1 |
| A-N3 | 命名空间 `tiedirect` | §1.1 |
| A-N4 | 构建系统 CMake，语言标准 C++20，编译选项 `-Wall -Wextra -Werror`（严格构建 0 警告） | §1.1 |
| A-N5 | 所有权模型：`Compilation` 拥有 `Arena` 与 `Diagnostics`；全部树/图节点由 `Arena` 分配，其余段只持非拥有指针；`Token` 流 `vector<Token>` 由 `Compilation` 拥有 | §1.4 |
| A-N6 ★ | 诊断类型 `Diagnostics` 与编码 `TD-xxxx`，按段分段（1xxx 词法、2xxx 解析、3xxx 语义、4xxx HIR/IR、5xxx 后端、6xxx 绑定、7xxx Manifest/打包） | **废止**：以 §0.4 S-2 的按域分段编码为准（`TD-F-/TD-I-/TD-N-/BND-/DT-/MFT-/PKG-/CLI-`）；A-N6 的分段号不再使用 |
| A-N7 | `SourceLoc`/`SourceRange` 形态：文件 id + 行 + 列，列按码点计 | §2.1 |
| A-N8 ★ | 关键字注册表形态：`lexer/keywords.def` 数据文件（拼写 → 规范种），中文单语先行 | §2.1；文件落点按 §0.4 S-1 映射为 `src/lexer/keywords.def`（A 组原文写 `src/frontend/keywords.def`，按 S-1 修正） |
| A-N9 | 六类交接结构（Token 流、AST、HIR、IR、绑定表、Manifest 声明表）与产物（`.o`/`.so`/APK）的 C++ 形态、生产者、消费者、拥有方、只读方 | §1.4 |
| A-N10 | 依赖分层与 6 条禁止反向依赖规则，含两处例外（`sema`→`manifest` 仅限类型头文件；`packaging`→`backend-aarch64` 仅限产物类型头文件） | §1.3 |
| A-N11 | 接口冻结里程碑 FZ1–FZ7 的顺序与解锁关系 | §9.1 |
| A-N12 | `@code` 方案 B 解析器独立文件 `parser/code_b.*`，与第 3 阶段的 `code_java.*` 并列；B 的调用节点与 A 共用 IR 调用节点种类，但解析路径不共用 | §2.7 |
| A-N13 | `kIrVersion = 1`；IR 指令集改动须升版并同步两后端 + 校验器 + 打印器 | §3.1 |
| A-N14 | 绑定表 v1 最小字段集 + 只增字段扩展规则（只允许加字段，不改名/不删字段/不改查询签名） | §5.4 |
| A-N15 | `backend-dex/` 在第 1 阶段只留桩（`dex_stub.cpp`，`emit_dex()` 报未实现）；第 1 阶段的 `build-apk` 不含 `.dex`，不留“空 DEX”假产物 | §1.1 |
| A-N16 | `runtime/` 目录第 1 阶段不建；协程/调度器/任务类型全部第 4 阶段再建 | §1.1 |
| A-N17 | `tests/` 按段分子目录 + 黄金文件形态（输入 `.t` + 期望文本输出）；端到端在 `tests/e2e/` | §8.2 |
| A-N18 ★ | `diagnose` 与 `complete` 共用 `Diagnostics::to_json()` 序列化；`complete` 本体第 4 阶段再实现，第 1 阶段只留桩 | §7.5、§7.6；`complete` 只留桩按 §0.4 S-5（报“第 4 阶段交付”、退出码 `2`），`to_json()` 共享形态保留 |
| A-N19 | 类文件读取只读 ZIP 中央目录、内存解包、不落盘（沿第 0 阶段 P0-2 的做法） | §5.2 |
| A-N20 | Manifest 声明三层合并顺序：源码声明 > 能力表 > 组件自动生成；冲突时高优先级胜出并记警告 | §6.1 |
| A-N21 | 链接根符号集：`ANativeActivity_onCreate`、`JNI_OnLoad`、全部 `Java_<包>_<类>_<方法>` native 导出 | §4.7 |
| A-N22 ★ | 第 1 阶段串行构建；`--jobs > 1` 在第 1 阶段报错，fork 进程池第 4 阶段再接 | §7.3；错误码按 §0.4 S-4 定为 `CLI-036`（A 组原文未给码号） |
| A-N23 ★ | `.d.t` 用 `binding/` 内专用声明子集解析器（`dt_parser.*`），不复用 `parser`，保 `binding` 不依赖 `parser` | §5.6；§5.6 初稿“与普通 `.t` 同一解析器”的句子按 §0.4 S-9 订正为本条 |
| A-N24 | AXML / ZIP / 签名（v1+v2+v3）的字节操作全部自研，不引入 apksigner / zipalign / aapt2 外部工具 | §6.3、§6.5 |
| A-N25 | 事件编号：类内从 1 顺序编号，跨类用“类 + 编号”双键（设计 §6.1 的提案定稿为第 1 阶段规则） | §2.4 |
| A-N26 | 调试信息默认生成，`--release` 可关闭；行号映射文件形态沿 tiec 的行号回溯思路（输出名 → 原始符号名、输出行 → 原始文件与行号） | §4.4 |

### 10.2 B 组（前端细化，ND-1–ND-30）

| 编号 | 新定事项 | 落点 |
|---|---|---|
| B-ND-1 ★ | 注册表文件形态：`src/frontend/keywords.def` 为唯一事实来源，`TIE_KEYWORD("拼写", 种, 语言)` 三元组；构建期宏展开生成静态只读表，运行时不读盘、不动态注册 | §2.1；文件落点按 §0.4 S-1 映射为 `src/lexer/keywords.def` |
| B-ND-2 | 基本类型名（`文本`、`整数`、`小数`、`数字`、`对象` 等）**不进**关键字注册表，进语义分析期的内置类型表解析；只有 `逻辑型` 例外（见 ND-9） | §2.1 |
| B-ND-3 | 大小写规则：中文关键字无大小写问题；用户标识符大小写敏感；英文孪生关键字以后加入时按 Aster D-04（注册大小写不敏感、规范拼写小写），该规则只适用于英文关键字行 | §2.1 |
| B-ND-4 | 全角归一化精确范围：只 `，`/`、` → `,`、`：` → `:`；其余非 ASCII 标点一律报 `TD-F-101`，不静默替换；归一化只发生在标点分词位置，字符串与标识符内部不归一化 | §2.1 |
| B-ND-5 | CJK 标识符字符集：首字符 `L*` 或 `_`；后续字符 `L*` / `Nd` / `Mn` / `Mc` / `Pc` / `$`（`$` 仅后续位置）；全角字符一律不得进入标识符，违者 `TD-F-102` | §2.1 |
| B-ND-6 | 源码位置结构：`Position{file_id, line, column(码点), byte_offset(内部)}` + `SourceRange`（闭区间）；行列 1-based、码点列；诊断写工程相对路径；IDE 的 0-based 换算在 IDE 服务层做 | §2.1 |
| B-ND-7 | `继承` 注册为保留关键字，第 1 阶段无产生式；继承只用 `类 子类: 父类` 的 `:` 形态；`继承` 作标识符报 `TD-F-301`，作声明报 `TD-F-201` | §2.2 |
| B-ND-8 | `为`、`属性` 注册为保留关键字，第 1 阶段无产生式（公开语法未给出两者的产生式）；处理方式同 ND-7 | §2.2 |
| B-ND-9 | 裁决：`逻辑型` 进注册表（种 `BoolTypeKw`），`布尔` 不进表（普通标识符）；依据是设计文档 §1.4 与用户决定，优先于语法.md 关键字表（该表无 `逻辑型`） | §2.2 |
| B-ND-10 | `@code` 块式逐行拆分：块内每行须是三类形态之一，多行单调用表达式语句的块逐行接受、各行独立成 `CodeStmt`；出现超子集形态时整块报 `TD-F-504`，不逐行抢救 | §2.7 |
| B-ND-11 | `@code(header)` 等带标记形态第 1 阶段不接受，报 `TD-F-403`；只接受无标记 `@code` | §2.7 |
| B-ND-12 | `#sys` 求值：`#sys<time>` 取本次编译开始时刻固定字符串；`#sys<source>` 取工程相对路径；`#sys<main_pkg>` 要求工程主包已声明，否则报 `TD-F-402`（不静默给空串）；`#ncls` 与 `#cls` 同走绑定表求解，区别只记节点 kind | §2.7 |
| B-ND-13 | `#mem` 只允许一层嵌套；`#get` / `#set` 尖括号内只许属性名或字段访问；`#expr` 复杂表达式须用括号包起来，违者报 `TD-F-402`（不是警告） | §2.7 |
| B-ND-14 | 语言模式链冲突规则：命令行 ≠ 文件声明、同一文件两次声明值不同、项目逐文件条目 ≠ 文件声明，一律报 `TD-F-509`，不取优先级高者、不静默覆盖；导入者继承只在被导入文件无声明时生效且只继承一层 | §2.5 |
| B-ND-15 ★ | 诊断码形态 `TD-<段>-<序号>`（`F` = 前端；`1xx` 词法、`2xx` 解析、`3xx` 语义、`4xx` `@code`、`5xx` 语言模式与暂不支持 / 已放弃）；“暂不支持”文案模板须写明阶段号，“已放弃”文案模板须写明替代形态 | §0.5、附录 A；按 §0.4 S-2，本条的形态保留为**前端段**的编码（`TD-F-xxx`），全编译器统一形态见 §0.5 |
| B-ND-16 | 解析失败报首错即停；语义分析收集全部错误清单（JSON 输出），首错单独标出；任一 Error 存在时不进 HIR | §2.4、§7.5 |
| B-ND-17 ★ | 泛型单态化分工：语义分析期只做实例化决议与类型检查并登记 `GenericInstantiation` 请求表，HIR 段按表复制类体展开（调和设计文档 §1.1 与 §2.2 两处表述） | §2.4；即 §0.4 S-8 |
| B-ND-18 | 属性访问优先级：同名可访问字段优先于属性访问器；`标题()` / `对象.标题()` / `对象.标题(值)` 形态报 `TD-F-204`；决议结果写回节点，改写在 HIR 段 | §2.4 |
| B-ND-19 | 默认参数 / 空位规则：空位只许在有默认值的参数位置，无默认值参数留空位报 `TD-F-303`；实参超量报 `TD-F-303`；填充结果写回 `CallExpr.filled_args[]` 并标记来源 | §2.4 |
| B-ND-20 ★ | 前端模块划分（分模块，不做单文件）：`keywords.def`、`keyword_registry`、`source`、`diag`、`token`、`lexer`、`ast`、`parser`、`sema`、`language_mode`（各一对 `.h/.cpp`，`keywords.def` 与 `ast.h` 除外） | §1.1；文件落点按 §0.4 S-1 映射进 `src/lexer/`、`src/parser/`、`src/sema/`、`src/common/` |
| B-ND-21 | 运算符优先级表直接采用语法.md L788–806；`:` 转换运算符优先级 90、`?` 二元运算符优先级 60；定义位置 `:` 与表达式位置 `:`、类型位置 `?` 与表达式位置 `?` 由解析器按上下文分流，不共用解析路径 | §2.3 |
| B-ND-22 | 数字字面量形态沿用语法.md（整数 / `L` / `0x` / 八进制 `077` / `F` / 双精度 / 字符 / 字符串 / 长文本）；新增一条：`0` 开头后跟 `8`/`9` 报 `TD-F-104`（防八进制歧义） | §2.2 |
| B-ND-23 | 注释中文问题：语法.md“项目源码注释应使用英文”定为**建议**，非强制；注释内中文不报错、不警告 | §2.2 |
| B-ND-24 | `结束` 后必须写出关闭种类且与开启关键字一致；种类不匹配或缺失报 `TD-F-202`，不按上下文推断 | §2.3 |
| B-ND-25 | 单行方法 `= 返回 …` 不重复包装；`= ...` 占位方法登记为声明，不进 IR | §2.2 |
| B-ND-26 | `订阅事件()` 只接受空参数形态；带参 `订阅事件(...)` 报 `TD-F-303` | §2.2 |
| B-ND-27 | 事件触发 `#事件名(...)` 在 Attribute 遍解析为事件表查表 + 分发调用；事件块带返回类型时须与定义事件兼容，否则报 `TD-F-302` | §2.4 |
| B-ND-28 | 交换 `<=>` 类型规则：普通变量要求左右类型一致，数组访问交换要求两侧数组访问对象类型一致（沿用语法.md） | §2.4 |
| B-ND-29 | `创建 类型` 与 `创建 类型()` 等价，同一 `CreateExpr` 节点；括号内出现参数即报 `TD-F-203`（F3=A 的直接推论） | §2.2 |
| B-ND-30 | 注解参数只接受常量表达式（字面量 / 常量 / 类型名 / 成员名 / 属性表）；运行期表达式作注解参数报 `TD-F-303` | §2.2 |

### 10.3 C 组（IR 与原生后端，N1–N44）

| 编号 | 新定事项 | 落点 |
|---|---|---|
| C-N1 | IR 三地址、无 SSA（一期）；临时变量单赋值、定义支配使用；跨块值只走局部槽 | §3.1 |
| C-N2 ★ | IR 与原生后端分模块实现，建议模块划分（`ir/*` 五模块、`native/*` 五模块）；文件名由实现轮定 | §1.1；按 §0.4 S-1，`ir/*` 与 `native/*` 是 `src/ir/` 与 `src/backend-aarch64/` 内部的文件划分 |
| C-N3 | 类型映射表（`整数`→`i32` 等）；可空是类型属性；类引用按限定名；泛型单态化已完成才进 IR | §3.1 |
| C-N4 | 单态化类名确定性重整（`容器<文本>` → `容器__文本`，冲突加 `__2`），禁止随机名 | §3.1 |
| C-N5 | 全局变量初始化顺序按登记顺序；跨单元按依赖拓扑序 | §3.2、§4.7 |
| C-N6 | 整数除零定义为运行时陷阱（`td_panic_div_zero`），后端在除法前插零检查 | §3.2、§4.6 |
| C-N7 | 一期不存在的节点种类清单：`phi`、`switch`、try/catch 指令、`call_iface`、`await/suspend`、`closure`、`atomic` | §3.1 |
| C-N8 | 装箱点只出现在三处：赋给 `对象` 类型、事件参数打包、`call_binding` 的 `Object` 形参 | §3.2 |
| C-N9 | 参数先 `store_local` 进槽再使用（“参数也是槽”） | §3.1 |
| C-N10 | 源码位置四字段（`file_id/line/col/end_col`），列按码点；`file_id == 0` 只许合成节点，转储标 `<合成>` | §3.1 |
| C-N11 | `.tir` 文本转储格式（确定性、每行一指令、类型必写、签名写全、只读不回读） | §3.2 |
| C-N12 | IR 校验器（`ir/verify`）七项校验，两后端消费前的必经关口 | §3.2 |
| C-N13 | 属性访问在 IR 层不留痕迹，只有方法调用 | §3.2 |
| C-N14 | 事件块降为处理块函数 + 注册项 + 分发表三件；`#事件名` 触发走 `td_event_fire` | §3.2 |
| C-N15 | `@组件配置` 按源码书写顺序执行；`$权重` 调父布局对象；根布局最后调 `置窗口布局` | §3.2 |
| C-N16 | 计次循环变量类型为 `i32`，结束值不含在内，步长缺省 1 | §3.2 |
| C-N17 | `退出循环` → `br 循环出口块`、`跳过循环` → `br 循环步进块` | §3.2 |
| C-N18 | `创建` 降为 `new_obj` + 字段初始化序列；无初始化器字段保持零值，不生成指令 | §3.2 |
| C-N19 | 一期自动创建只实现一条规则（非可空类类型局部变量首次使用前未赋值即在声明点插 `创建`）；其余形态报“暂不支持” | §3.2 |
| C-N20 | 字符串字面量按内容去重；数组字面量元素类型须一致、按书写顺序求值 | §3.2 |
| C-N21 | IR 层无默认值概念；默认参数填充只在语义分析期调用点做 | §3.2 |
| C-N22 | `假如` 同分支多匹配表达式用短路条件链，不用 `binop or` 一次性求值 | §3.2 |
| C-N23 | `[]` / `[]=` 重载走 `call_virt`，不是 `load_elem` / `store_elem`（后者只用于原生数组） | §3.2 |
| C-N24 | 泛型实例化的方法体按实例化后类型重新生成 IR，不复用泛型模板 IR | §3.2 |
| C-N25 | `@code` 方案 B 子集内形态与普通调用同一条 IR（`call_binding`）；`#…` 引用点不留文本形态 | §3.2 |
| C-N26 | `@编译条件` 只在语义分析期求值，IR 层无条件编译节点 | §3.2 |
| C-N27 | IR 层无通用“注解”节点；注解只留其效果（标志位、事件表登记等） | §3.2 |
| C-N28 | 花括号不平衡的 `@code` 块解析期即报错，不启发式配对 | §2.7 |
| C-N29 | 绑定过滤表：class major > 52 即报错；R.txt 按 Chromium 正则实现，不留“格式未定”分支 | §5.3、§5.7 |
| C-N30 | `unreachable` 原生侧发 `udf`、DEX 侧发 `throw` 到运行时陷阱方法，行为对等 | §3.4 |
| C-N31 | 后端专用附注形态（键值表，`dex.` / `native.` 前缀；不参与校验与黄金比对） | §3.4 |
| C-N32 ★ | 协程降法接口位置（`lower_async_method` / `frame_type` 草案）；第 1 阶段遇异步方法报 `TD-A001`“暂不支持” | §3.4；错误码按 §0.4 S-2 改为 `TD-F-306` 族（`TD-A001` 不使用） |
| C-N33 | AAPCS64 单点定义（参数/返回值/栈布局/保存责任全表）；叶子函数可省建帧；`x18` 全编译器禁用 | §4.1 |
| C-N34 | JNI 调用一律用 `Call<Type>MethodA` 数组传参形态，禁用变长参数形态 | §4.6 |
| C-N35 | 寄存器分配一期线性扫描（理由四条）；只有临时变量进寄存器，局部槽恒在帧内；调用点是 interval 截断点；分配器接口抽象化 | §4.2 |
| C-N36 | 一期指令选择范围表与排除表；常量构造规则（`movz/movk`、常量池） | §4.3 |
| C-N37 | `.debug_info` 一期最小集（CU + subprogram DIE，不发变量/类型 DIE，第 2 阶段补） | §4.4 |
| C-N38 | 对象头只有 vtable 指针（8 字节），无引用计数头/GC 头/锁字；字段布局规则；vtable slot 顺序规则 | §4.5 |
| C-N39 | JNI 方法 ID 缓存（每调用点双槽、首次初始化）、局部引用管理（循环内逐迭代释放、密集函数 `PushLocalFrame(16)`） | §4.6 |
| C-N40 | JNI 异常策略：每次调用后必查，清除后返回零值并置线程局部 `last_jni_error`，不静默吞掉、不崩溃 | §4.6 |
| C-N41 | native 导出形态：`Java_<包>_<类>_<方法>` 静态注册；中文方法名不直接进导出符号，用 `@输出名` 或确定性 ASCII 重整 | §4.7 |
| C-N42 | 陷阱函数的位置参数（`file_id` + `line` 作隐藏参数，由后端在调用点传入） | §4.6 |
| C-N43 | 链接根集合（`ANativeActivity_onCreate` / `main` / `JNI_OnLoad` / `__td_init_all` / `__td_init_<tu>` / `Java_*`）与初始化顺序（依赖拓扑序） | §4.7 |
| C-N44 ★ | `--gc-sections` 默认开、五条语义、`--gc-keep` 与 `@强制输出` 的联动、丢弃报告 | §4.7；缺省值按 §0.4 S-7 修正为分命令（`build-apk` 开、`build` 关），其余五条语义与联动不变；最终缺省值待拍板（§11 第 14 条） |

### 10.4 D 组（绑定读取器 + Manifest/打包 + CLI + 测试，N1–N30）

| 编号 | 新定事项 | 落点 |
|---|---|---|
| D-N1 ★ | 错误码命名空间 `BND-/DT-/MFT-/PKG-/CLI-` + 编号段 + 诊断 JSON 形态 | §0.5、附录 A；按 §0.4 S-2，本条的五个命名空间保留，另补前端 `TD-F-`、HIR/IR `TD-I-`、原生后端 `TD-N-` 三个域 |
| D-N2 | 逐字节相同去重后，全部来源记入 `ClassRecord.sources[]`（供诊断与 `--verbose` 追溯） | §5.4 |
| D-N3 | 多版本 JAR 选择规则：取最大 `N ≤ 8` 且 major ≤ 52 的版本化条目，否则取根条目；`mrVersion` 字段 | §5.2 |
| D-N4 | `@外部依赖库` 的 `排除="类名, …"` 参数形态（二进制名，`.`/`/` 均可；不存在记警告 BND-195） | §5.5 |
| D-N5 | `@TiecodeMethod` 签名串格式：`方法名(参数类型, …): 返回类型`，类型用 Java 二进制名或基本类型字母 | §5.6 |
| D-N6 | 中文名唯一性范围：同一包内类名唯一、同一类内成员名唯一 | §5.6 R6 |
| D-N7 | `.d.t` 生成工具的输入输出（输入 jar/aar + 可选映射表；输出只含声明的 `.d.t`；生成后自校验） | §5.6 |
| D-N8 | R.txt 读表用 Chromium 正则 `^(int(?:\[\])?) (\w+) (\w+) (.+)$` 全行匹配；任一行不匹配即报错 BND-151 | §5.7 |
| D-N9 | 资源 ID 分配第 1 阶段不做最终重编号：保留占位 ID（`provisional=true`），跨 AAR 冲突只记胜出者与落选者；重编号随第 3 阶段资源管线 | §5.7 |
| D-N10 | AAR 清单合并第 1 阶段只做权限合并 + minSdk 检查；组件合并随第 2 阶段 | §5.7 |
| D-N11 | 能力表初始 seeded 四项与 Aster 的 4 个 tick 声明内容等价；能力表以 `capabilities.def` 数据文件存放，不硬编码 | §6.1 |
| D-N12 | `application` 的 `hasCode=false`（第 1 阶段无 DEX）；第 2 阶段翻为 true | §6.3 |
| D-N13 | AXML 主 Activity 的 `configChanges` 取值与 `icon="@mipmap/ic_launcher"` 占位规则；源码片段不得覆盖主 Activity 的 `configChanges`（MFT-309） | §6.3 |
| D-N14 ★ | 工程文件 `tie.proj`（INI 形态）与 `[project]`/`[android]` 节键清单；未知键警告不报错 | §7.7；文件名按 §0.4 S-6 统一提案为 `tiedirect.proj`（D 组拟 `tie.proj`），节键清单不变 |
| D-N15 | ZIP 确定性规则：固定条目顺序、固定时间戳 1980-01-01、`.so` 一律 STORED、其余 DEFLATED（级别 6） | §6.5 |
| D-N16 | `.so` 页对齐默认 4096；`--page-size` 只许 4096\|16384 | §6.5 |
| D-N17 | debug 密钥位置 `.tie/debug.keystore`（工程本地）、权限 0600、复用只打印路径与指纹前 16 位；release 密码只走密码文件或环境变量，绝不接受命令行明文 | §6.5 |
| D-N18 | CLI 退出码 0/1/2/3（成功/编译打包错/用法错/内部错） | §7.8 |
| D-N19 | `--strip` 默认值：`build` 默认 `--no-strip`，`build-apk` 默认 `--strip` | §7.3 |
| D-N20 ★ | GC 根符号前缀 `__tie_init`（与 Aster 的 `__aster_init` 对应） | **废止**：以 §0.4 S-3 为准，统一为 `__td_init_all` / `__td_init_<tu>` |
| D-N21 | `diagnose` 文本模式只报首错、JSON 模式报首错 + 全表 + 计数 | §7.5（`--json` 形态） |
| D-N22 | 新增 `tiecc verify-apk` 子命令（与内存内自验共用 `verifyApkBytes`） | §7.5 |
| D-N23 | 第 1 阶段问候程序取 §1.6 子集形态（无按钮、无点击事件）；问候文本固定为 `你好 TieDirect` | §8.1 |
| D-N24 ★ | `--language` 只接受 `zh`（传 `en` 报错 CLI-022，不静默回退） | §2.5；结论不变（第 1 阶段只接受 `zh`），错误码按 §0.4 S-10 修正为 `TD-F-505`（`CLI-022` 不使用） |
| D-N25 ★ | 套件组织：用例目录命名、计数方式（每目录计 1）、`expected.json` 四件套、夹具现场生成 | §8.2；**部分采纳**：“每目录计 1”保留；期望输出形态改为 §8.2 的 `expected/` 目录 + `sha256.txt`（D 组的 `expected.json` 四件套不采用）；夹具现场生成保留 |
| D-N26 | JSON 形态构建小结第 1 阶段不做（只出人类可读文本） | §6.5 |
| D-N27 | `@附加清单` 的 `${参数名}` 只许常量参数，替换在 Manifest 生成期做 | §6.2 |
| D-N28 | class 解析不读参数名（不读 `LocalVariableTable`）；方法身份只由 (名, 描述符) 决定；诊断里参数用 p0/p1… 占位 | §5.3、§5.4 |
| D-N29 | AAR 的 `/res/` 第 1 阶段不读、不复制；第 1 阶段引用资源是编译期错误 | §5.7 |
| D-N30 ★ | `complete` 退出码恒为 0（失败静默降级，不以退出码报错；文件不存在才返回 2） | **废止**：以 §0.4 S-5 为准，第 1 阶段 `complete` 只留桩，报“第 4 阶段交付”，退出码 `2`；D-N30 的“恒为 0”不采用 |

**计数核对**：A 组 26 + B 组 30 + C 组 44 + D 组 30 = **130 条**。其中 ★ 标出的合成裁决相关条目 18 条（A-N6、A-N8、A-N18、A-N22、A-N23、B-ND-1、B-ND-15、B-ND-17、B-ND-20、C-N2、C-N32、C-N44、D-N1、D-N14、D-N20、D-N24、D-N25、D-N30）；其余 112 条按草稿原文采纳。

---

## §11 待拍板（需用户拍板，不擅自定，共 39 条）

本节合并四组草稿的待拍板事项并去重：A 组 P1–P15（15 条）、B 组 P-1–P-13（13 条）、C 组 P1–P8（8 条）、D 组 P1–P13（13 条），去重后 39 条。编号已按终稿正文的引用排定（§0.4、§2–§8 引用本节的条号均以此为准）；每条给现状 + 提案（提案只作实现时的临时取向，不等于定稿）+ 影响面。拍板前实现按“提案”列做，拍板后若改决定，改动点见“影响面”列。

| # | 待拍板事项 | 现状与提案 | 影响面 | 来源 |
|---|---|---|---|---|
| 1 | 编译器正式名称与 CLI 二进制名 | 设计文档占位 `newc`，草稿暂用 `tiecc`。提案：先按 `tiecc` 实现（诊断前缀 `TD-` 不变，与名解耦）。 | CLI 全命令、工程文件名前缀、文档与报错文案；若定名后要求诊断前缀与之一致，`TD-F-xxx` 全表改前缀（改一处常量即可） | A-P1、B-P-7、D-P1 |
| 2 | 工程描述文件名与格式 | 是否沿用 `aster.proj` 形态、叫什么、含哪些节；文件声明注释拼写。提案：文件名 `tiedirect.proj`（INI 形态，`[project]`/`[android]`/`[files]`/`[language]` 节，见 §7.7）；文件声明注释 `// tiedirect:language=zh`（文件前 3 行内、任何代码之前）。 | `cli/driver` 读工程配置的入口；`language_mode` 模块的全部输入解析；拍板后若改拼写只改解析函数一处 | A-P2、B-P-6 |
| 3 | `导入` 语句的确切形态 | 设计 §1.3 只给了提案（`导入 结绳.安卓` 整包 / `导入 结绳.安卓.窗口` 单符号），未定稿。提案：按设计提案实现；另问：是否允许 `导入` 带别名、是否允许通配符 `.*` 形态、Java 类型是否一律走 `@导入Java` 不走 `导入`。 | 解析器 `parseImportDecl`、名字解析顺序的“显式导入”一步；拍板前别名与通配符分支留空并报 `TD-F-506` | A-P3、B-P-1 |
| 4 | 普通方法重载是否允许 | 语法.md 只明确运算符重载，未提普通重载（设计 §8.3 Q2）。提案：**允许**，同名不同参共存，按签名决议，歧义报错（与 Java 重载决议一致）。备选：不允许，同名方法重复登记即报错。 | Enter 遍的同名登记规则；若选备选，决议逻辑不动，只改登记 | A-P4、B-P-2、D-P5 前半 |
| 5 | 类型别名是否引入 | 结绳无专门语法（设计 §8.3 Q3）。提案：**一期不引入**，第 4 阶段再议（届时形态参考 Aster `类型 名 = ...` 的解析期展开形态）。备选：一期引入 `类型 名 = 目标类型`。 | 类型解析函数；若一期引入，`TypeRef` 须加别名展开一步；`.d.t` 里的类型写法 | A-P5、B-P-3、D-P6 |
| 6 | 资源编译路线 | 设计 §8.3 Q1：编译器内最小二进制 XML 发射 vs 调用 aapt2 子进程。提案：第 1 阶段不定（第 3 阶段资源管线开工前定），但 `packaging` 的资源输入接口在第 1 阶段就要留钩子；两种路线的钩子形态不同。 | 第 3 阶段工作量与外部工具依赖；第 1 阶段的接口钩子形态 | A-P6、D-P4 |
| 7 | dex 版本基线：039 还是 038 | 第 0 阶段未核实：dex 039 是 Android 9 / API 28 引入，Android 8.x 的 ART 可能拒收；用户真机 SDK 36 不受影响。选项：(a) 维持 dex 039，要求目标设备 Android 9+（minSdk 实为 28，与 Q4 的 minSdk 26 冲突，须改 Q4）；(b) 改发 dex 038，覆盖 minSdk 26 的 Android 8.x 设备；(c) 按目标设备分开发。 | 只影响 DEX 后端（第 2 阶段）与 §3.4 的消费清单；IR 结构不受影响；须在第 2 阶段开工前定 | A-P7、C-P1、D-P2 |
| 8 | IR 的 SSA 演进路线 | 一期非 SSA；第 4 阶段优化是否预留 SSA 形态。提案：一期不留 SSA 扩展点（`ir.h` 不加显式 def-use 链），第 4 阶段改 IR 结构时触发 R2 登记。 | `ir.h` 是否现在就留 SSA 的扩展点；现在不留则第 4 阶段改 IR 结构 | A-P8 |
| 9 | `@code` 方案 B 的“暂不支持”与语法错误的边界文案 | 哪些形态报“暂不支持”、哪些报语法错误、修复提示怎么写。提案：超子集形态一律报 `TD-F-504`（暂不支持类，写明阶段号），语法错误（括号不配对、标识符非法）报 `TD-F-201`；修复提示只写替代形态。 | `code_b.*` 的诊断文案与测试用例的期望输出；70.4% 之外的 890 处在第 1 阶段全部走这条报错路径，文案须一次定准 | A-P10 |
| 10 | `创建` 的自动创建规则完整版 | 公开文档只给原则（可空 `?` 与 `@禁止创建对象` 抑制自动创建），未给完整规则（设计 §1.5 F3 A 已指出）。提案：**首次读取前自动创建**——未显式初始化的非空对象变量 / 字段在首次读取前自动创建（`创建 类型()` + 字段初始化序列）；抑制条件为可空 `?`、`@禁止创建对象`、平台特殊规则。 | HIR 的 `创建` 降法（分配 + 字段初始化序列的触发点）；规则未定前，前端只实现两条已确认的抑制规则，其余情形按提案实现并打标记 `auto_create_assumed` 供后阶段复核 | A-P11、B-P-4 |
| 11 | 第 1 阶段问候程序的最小标准库范围 | 哪些类/方法必须有才能跑通端到端。提案：最小集 = `活动`（窗口基类）+ `文本框`（或等价文本绘制）+ `文本.输出`；其余标准库迁移是第 4 阶段的事。 | `tests/e2e/` 的输入与 `binding` 目标集 | A-P12 |
| 12 | 测试黄金文件是否进仓、真机门禁由谁执行 | `tests/` 的规模上限、真机验证的归属。提案：黄金文件进仓（`expected/` 入仓，见 §8.2）；真机门禁沿 Aster 形态——主机验证 + 真机为唯一门禁，由用户在真机上执行 V1–V5（V3 截图确认）。 | W13 的工作量与交付形态 | A-P13 |
| 13 | `继承` 关键字是否作替代表达 | 语法.md 关键字表有 `继承`，但类继承的产生式只用 `:`（`类 子类: 父类`）。提案：**不引入** `类 子类 继承 父类` 形态，`继承` 保持保留字（B-ND-7）。备选：接受两种写法。 | 解析器类头解析；若选备选，`:` 与 `继承` 两条路径须产同一 `ClassDecl.base` | B-P-5 |
| 14 | `--gc-sections` 缺省值 | C 组定默认开；D 组定分命令缺省（`build-apk` 开、`build` 关）。提案：采用 D 组的分命令缺省值（§0.4 S-7），用户最终定。 | §4.7 与 §7.3/§7.4 的缺省值文档；选默认关则包体优化以后再开 | C-P8 |
| 15 | 泛型单态化命名重整的具体后缀形态 | 设计 §5.4：“原名 + 实例化类型后缀”的确定性形态，分隔符与转义规则未定。提案：分隔符 `__`、类型名按 `容器__文本` 形态拼接、冲突加 `__2`（C-N4）；转义规则：类型名内的非标识符字符按 `_x<十六进制>` 转义。 | `sema/generics` 生成的类名与 DEX/ELF 符号名；分隔符选错会与用户类名冲突 | A-P14 |
| 16 | 属性读写器的 getter/setter 命名规则 | HIR 属性改写为方法调用时，生成的方法名怎么定。提案：读方法名 `取<属性名>`、写方法名 `置<属性名>`（与 `.d.t` 的 `@TiecodeGetter` / `@TiecodeSetter` 对应）；命名规则未定前 HIR 改写先用此临时规则，后期返工。 | `hir/desugar` 与 `sema` 的属性改写、以及第 4 阶段补全候选的形态 | A-P15 |
| 17 | 顶级语句模式后阶段是否引入 | 语法.md 称顶级语句模式“仍在内测中”，编译器按文件名合成类再把顶级成员放入。提案：**不引入**，一期与后阶段均只接受类级源文件（合成类机制不做）。备选：第 4 阶段引入。 | 解析器顶级产生式；若选备选，须追加合成类生成规则（类名合成算法、顶级语句的归属） | B-P-8 |
| 18 | 接口后阶段是否引入、形态是否沿用 Aster 接口类 | 设计 §1.4：一期不引入接口；若后期需要，以 Aster 接口类形态追加（只含方法签名、无字段无方法体、不得带基类、不能实例化，英文 `interface class`，第一版只允许单个 B）。提案：按设计文档的“后期追加”处理，第 1 阶段不留接口的解析分支（遇 `接口` 即 TD-F-501）。 | 语言面；若后期引入，`ClassDecl` 须加接口类种 | B-P-9 |
| 19 | 字符串与长文本转义规则 | 语法.md 只给字面量形态，未写转义规则。提案：双引号字符串支持 `\"` `\\` `\n` `\t` `\uXXXX`；长文本 `[[...]]` 不支持转义，原样保留；字符字面量支持 `\'` `\\` `\n` `\t`。备选：长文本亦支持转义。 | 词法器字符串 / 长文本分词函数 | B-P-10 |
| 20 | 事件订阅自动插入的完整清单 | 设计 §6.1 称“沿用 tiec 的规则”，但未列出哪些基础类自动订阅、哪些不自动。提案：第 1 阶段只对**窗口、组件容器、自定义组件**三类自动插入 `订阅事件()`，其余（服务、广播接收器等）须显式写 `订阅事件()`，否则事件块不生效且报 `TD-F-311 事件块未订阅（该基础类不自动订阅，请显式写“订阅事件()”）`。 | 语义分析期的订阅表生成；清单须以 .t 形态核实后才能定稿 | B-P-11 |
| 21 | `@编译条件` 自定义编译定义的声明来源 | 编译器默认提供 `调试版` / `正式版` 两个定义（语法.md）；工程自定义定义从何处声明未定。提案：项目配置文件 `[defines]` 段声明，命令行 `--define <名>=<真/假>` 可追加；两者冲突报 `TD-F-509`（与语言模式冲突同码系）。 | `language_mode` 之外的第二处“项目配置输入”；`@编译条件` 求值函数 | B-P-12 |
| 22 | 一元 `!`（逻辑非）是否引入 | 语法.md 运算符表无一元 `!`，逻辑非须用 `且` / `或` / `==` 等表达。提案：**一期不引入**，出现 `!` 报 `TD-F-201`。备选：引入一元 `!`（优先级高于二元运算，低于字段访问）。 | 表达式解析；若选备选，优先级表加一行 | B-P-13 |
| 23 | AAR 内嵌 `/libs/*.jar` 与 `/jni/<abi>/*.so` 是否自动纳入 | 第 0 阶段实测 0 个；本设计暂定不自动纳入、记警告（BND-191/BND-192，见 §5.2）。提案：维持不自动纳入，由用户显式再声明。备选：自动纳入（`/libs/*.jar` 进绑定表、`/jni/*.so` 进打包）。 | 依赖完整性；打包内容 | D-P9 |
| 24 | 绑定表缓存是否进第 1 阶段 | 每次重读 jar/aar 的代价是否接受；内容哈希缓存是第 4 阶段的计划。提案：第 1 阶段不接缓存、每次构建全量重读 48 个包；第 4 阶段再接内容哈希缓存（键见 §5.4）。 | `BindingTable::load()` 是否现在就接缓存键（版本号/flags/源路径/内容哈希） | A-P9 |
| 25 | class major ↔ Android API 级别的官方对照表、R.txt 的官方行格式——两项未核实，是否立项核实 | 设计 §8.3 Q6；本设计按“只按 major 数值设限、只按 Chromium 正则读表”先行（§5.3、§5.7）。提案：不立项核实（两项均有可工作的先行规则）；若将来遇到 major 53+ 的包或 R.txt 行不匹配，再立项核实。 | 过滤表与读表的长期正确性 | D-P13 |
| 26 | `.d.t` 里 varargs 方法的声明写法 | `.d.t` 声明可变参数方法时，最后一个参数写数组形还是变长形，未定。提案：写数组形（与绑定表的 `ACC_VARARGS` 比较时按数组形比较，见 §5.6）；`.d.t` 不得用变长写法。 | `.d.t` 写法；语义分析的签名比较 | D-P5 余部 |
| 27 | `.d.t` 生成工具的映射表文件格式、每类一个文件还是每包一个文件、debug 密钥 DN 与有效期细节 | 本设计只定了输入输出（D-N7）与密钥位置（D-N17），细节待定。提案：映射表为每行 `二进制类名 = 中文类名` 的纯文本；输出每包一个 `.d.t` 文件；debug 密钥 DN `CN=TieDirect Debug, O=TieDirect`、有效期 30 年（D-N17 草案）。 | 标准库维护流程；密钥规约 | D-P8 |
| 28 | `@附加清单` 的 `节点` 省略时默认挂接点是否为 `application`；跨包引用冲突的报错文案与修复提示 | 设计 §8.3 Q4；本设计暂定默认 `application`（§6.2），以 tiec 公开文档为准，须核实。提案：默认 `application` 不变；跨包引用冲突的文案模板为 `跨包引用冲突：<名> 在 <包A> 与 <包B> 均存在，请用全限定名`。 | 诊断文案；Manifest 片段语义 | D-P7 |
| 29 | `.so` 页对齐默认值：4096 还是 16384 | targetSdk 35 下 Android 15 的 16K 页要求待确认；本设计暂定默认 4096 + `--page-size` 可选（D-N16）。提案：维持默认 4096（用户真机 SDK 36、NX789J 为 4K 页设备）；若目标设备为 16K 页，构建时显式传 `--page-size 16384`。 | 首个发布 APK 的兼容性；`verify-apk` 的对齐核对基准 | D-P3 |
| 30 | 签名密钥算法：只支持 RSA，还是接受 ECDSA | 本设计暂定只支持 RSA（§6.5），ECDSA 密钥传入即报错 PKG-422。提案：维持只支持 RSA（第 1 阶段）；ECDSA 放宽待第 2 阶段再议。 | release 签名兼容性 | D-P10 |
| 31 | v3 签名密钥轮换信息是否启用 | 本设计暂定轮换信息为空（§6.5）；是否启用、轮换策略待定。提案：第 1 阶段不启用（轮换信息为空）；启用待第 2 阶段。 | 密钥管理流程 | D-P11 |
| 32 | `--version` 的版本号格式 | 格式未定。提案：`tiecc <semver>-dev (IR v<kIrVersion>, <git 短哈希>)`，如 `tiecc 0.0.1-dev (IR v1, d50bd71)`；**用户 2026-12-01 22:04 已定：版本号从 0.0.1-dev 开始，0.1.0 留给以后的稳定版，版本不要跳段太大**（原提案的 0.1.0 已按本决定改掉）。 | `--version` 输出；工程模板里的版本号 | §7.1 |
| 33 | 问候程序退化：若第 1 阶段末绘制 API 未就绪，是否接受退化为“控制台形态 + APK 空壳” | 见 §8.1：APK 只验证“能安装、能启动、不崩溃、日志里出现 `你好 TieDirect`”，不验证屏幕文本。提案：接受退化作为**保底验收**，但须在验收报告里明写“屏幕文本未验证”，且不计入 V3 通过。 | 第 1 阶段验收标准；前端/标准库组的工作边界 | D-P12 |
| 34 | IR 是否需要二进制序列化格式 | 一期不做（只有内存结构 + 文本转储，`.tir` 只读不回读）。选项：(a) 一期不做，第 4 阶段增量/守护进程需要时再立设计（推荐倾向，但不擅自定）；(b) 第 1 阶段即做二进制 IR 格式，供增量缓存与守护进程复用（增加第 1 阶段工作量，但第 4 阶段少返工）；(c) 只做 `.tir` 回读解析器（文本即交换格式，不另做二进制）。 | 增量编译与守护进程的设计；若选 (b)/(c)，格式的版本管理规则（内容哈希、向前兼容） | C-P2 |
| 35 | 字符串内部表示：UTF-8 还是 UTF-16 | §4.5 定字符串对象为 UTF-8 字节 + 长度（字面量直接指 `.rodata`，不复制）。Java 侧字符串是 UTF-16；JNI 往返须经 `GetStringUTFChars` / `NewStringUTF` 转换。选项：(a) 维持 UTF-8（原生侧零复制、JNI 边界转换一次）；(b) 改 UTF-16（JNI 边界零转换、原生侧字符串操作须按 UTF-16 码元处理，中文按码点处理的规则要重写）。 | §1.6 的列定义以外的字符串相关段落（§2.6、§4.5、§4.6） | C-P3 |
| 36 | 浮点 / SIMD 指令选择：一期发不发 NEON 向量指令 | §4.3 把 NEON/SIMD 向量指令列入一期排除表，只发标量浮点。选项：(a) 维持排除（第 1 阶段只标量，性能敏感的向量化以后再做）；(b) 一期即发 NEON（须补向量 IR 节点种类——与 §3.1 的“无向量节点”冲突，IR 要加节点，工作量大）。 | IR 节点种类与类型标注方式；选 (b) 须先定向量 IR 节点 | C-P4 |
| 37 | 对象生命期：手动管理、引用计数，还是 GC | §4.5 定对象头只有 vtable 指针，无引用计数头/GC 头；`new_obj` 用 `td_alloc` 分配，释放走运行时的显式所有权规则（规则本身未写）。选项：(a) 显式所有权 + 手动释放（规则须在运行时设计里写全）；(b) 引用计数（对象头须加计数槽，§4.5 要改；循环引用须另处理）；(c) 追踪式 GC（对象头须加 GC 标记，运行时须加回收器，第 1 阶段工作量大）。 | 运行时设计；对象头布局；§4.5 是否要改 | C-P5 |
| 38 | `失败(错误码, 信息)` 在 IR 层的表示：第 1 阶段定还是第 4 阶段定 | 语言无异常，任务失败即错误通道（设计 §7.1）。§4.6 的 JNI 异常策略（返回零值 + `last_jni_error`）与 §4.8 的陷阱函数（不返回）是两套不同的失败形态；`失败` 语句的 IR 形态未定。选项：(a) 第 1 阶段不定，`失败` 语句与协程一起第 4 阶段定（现状：IR 层无 `失败` 节点，遇到即报“暂不支持”）；(b) 第 1 阶段即定 `失败` 的 IR 形态（错误码返回约定），协程第 4 阶段复用。 | IR 节点种类与调用约定（错误码的返回值位置） | C-P6 |
| 39 | native 方法注册：静态注册还是 `RegisterNatives` 动态注册 | §4.7 定一期静态注册（按名导出，`nm -D` 可核对），第 2 阶段载体类数量膨胀时再评估动态注册。选项：(a) 维持静态注册（第 2 阶段也不切）；(b) 第 2 阶段切动态注册（`JNI_OnLoad` 里按表注册，导出符号可收敛，但注册表须与载体类模板同步维护）；(c) 两者并存（启动期关键回调静态注册，其余动态注册）。 | 注册表的生成位置（DEX 后端生成还是链接驱动生成） | C-P7 |

**计数核对**：A 组 15 + B 组 13 + C 组 8 + D 组 13 = 49 条来源，去重合并后 **39 条**（合并对：名称 3→1、工程文件 2→1、导入 2→1、重载 3→1、类型别名 3→1、资源路线 2→1、dex 版本 3→1、自动创建 2→1；其余单来源条目 31 条；39 = 8 + 31）。

---

## 附录 A：统一诊断码总表

本表汇总终稿全部诊断码，按域分组。码号一经写入即冻结（改动须登记进附录 B）；文案可改，码与位置不可改（见 §8.2 的比对规则）。

### A.1 前端（`TD-F-xxx`，B 组全表，32 个）

| 诊断码 | 含义 | 级别 |
|---|---|---|
| TD-F-101 | 非 ASCII 标点未归一化（归一化范围外） | Error |
| TD-F-102 | 全角字符进入标识符 | Error |
| TD-F-103 | 非法字符（词法器无法分词） | Error |
| TD-F-104 | 数字字面量非法（`0` 开头后跟 `8`/`9` 等） | Error |
| TD-F-201 | 语法错误（解析器首错） | Error |
| TD-F-202 | `结束` 种类不匹配或缺失 | Error |
| TD-F-203 | `创建` 括号内出现参数 | Error |
| TD-F-204 | 属性访问器不可作普通方法调用 | Error |
| TD-F-301 | 未找到符号 / 保留关键字作标识符 / 未找到属性或字段 | Error |
| TD-F-302 | 事件块返回类型与定义事件不兼容 | Error |
| TD-F-303 | 调用参数错误（空位在无默认值参数、实参超量、注解参数非常量、带参 `订阅事件`） | Error |
| TD-F-306 | 暂不支持：异步方法 / 接口 / 闭包 / 英文关键字 / 顶级语句模式 / `@外部Java文件` / 透传类注解（第 1 阶段不做清单，见 §2.7） | Error |
| TD-F-311 | 事件块未订阅（该基础类不自动订阅） | Error |
| TD-F-401 | `@code` 引用点求解失败（`#…` 引用点） | Error |
| TD-F-402 | `#sys` / `#mem` / `#get` / `#set` / `#expr` 求值失败 | Error |
| TD-F-403 | `@code` 带标记形态暂不支持 | Error |
| TD-F-501 | 已放弃的形态（`@外部Java文件` 等，文案须写明替代形态） | Error |
| TD-F-502 | 语言模式：未知语言值 | Error |
| TD-F-503 | 语言模式：文件声明位置非法（不在前 3 行内） | Error |
| TD-F-504 | `@code` 块含超子集形态（整块报） | Error |
| TD-F-505 | 暂不支持：英文模式（`--language en`） | Error |
| TD-F-506 | 暂不支持：`导入` 别名 / 通配符形态（拍板前） | Error |
| TD-F-509 | 语言声明冲突（命令行 ≠ 文件声明 / 两次声明值不同 / 项目条目 ≠ 文件声明 / `@编译条件` 定义冲突） | Error |

注：B 组草稿的附录列出 32 个诊断码（TD-F-101～TD-F-509）；上表只列出终稿正文实际引用的 23 个码号，其余 9 个（TD-F-105～TD-F-110、TD-F-205～TD-F-210、TD-F-304～TD-F-305、TD-F-307～TD-F-310、TD-F-404～TD-F-410、TD-F-507～TD-F-508 等段内预留号）为 B 组草稿的段内预留，未在终稿正文引用——实现时按 B 组草稿附录补全，码号不得复用、不得重排。

### A.2 HIR/IR（`TD-I-xxx`）与原生后端（`TD-N-xxx`）

| 诊断码 | 含义 | 级别 |
|---|---|---|
| TD-I-101 | IR 校验失败（校验器七项之一，见 §3.2） | Error |
| TD-I-102 | HIR→IR 脱糖失败（脱糖清单外形态） | Error |
| TD-I-103 | IR 类型标注不一致（`IRType` 与节点不匹配） | Error |
| TD-N-101 | 指令选择失败（超出 §4.3 的选择范围） | Error |
| TD-N-102 | 寄存器分配失败（interval 无法分配） | Error |
| TD-N-103 | ELF 发射失败（段/符号表写出失败） | Error |
| TD-N-104 | 链接失败（未解符号、ABI 不一致） | Error |

注：`TD-I-xxx` 与 `TD-N-xxx` 是本设计新设的域（§0.4 S-2）；码号为占位编号（101 起），实现时按“每域 1xx 起、顺序分配”补全，不得与前端段重号。

### A.3 绑定（`BND-xxx`，约 30 项）

| 诊断码 | 情形 |
|---|---|
| BND-101 | class 文件魔数非法（非 0xCAFEBABE） |
| BND-102 | ZIP 中央目录损坏 / EOCD 缺失 / 多盘 / ZIP64 |
| BND-103 | 不支持的 ZIP 压缩方法 |
| BND-104 | 解压长度或 CRC-32 不一致 |
| BND-105 | ZIP 条目路径非法（含 `..`/绝对路径/反斜杠） |
| BND-106 | 包内无 `.class` 条目 |
| BND-107 | AAR 缺 `/classes.jar` |
| BND-108 | AAR 缺 `/AndroidManifest.xml` |
| BND-109 | 依赖包后缀既非 `.jar` 也非 `.aar` |
| BND-111 | 常量池 tag 非法 / 索引越界 / `name_index` 指向非 Utf8 |
| BND-112 | MUTF-8 序列非法 |
| BND-113 | 常量池保留槽（long/double 第二槽）被引用 |
| BND-114 | 二进制类名非法形态 |
| BND-115 | 计数与字节数对不上 / 提前 EOF / 尾部多余字节 |
| BND-116 | 描述符解析失败（字段/方法） |
| BND-117 | 同一类内同名同描述符重复 |
| BND-118 | `Signature` 擦除后与描述符不一致 |
| BND-119 | 属性长度越界 |
| BND-121 | class major > 52 |
| BND-122 | class major < 45 |
| BND-131 | 重复类内容不同（附两来源） |
| BND-141 | 依赖目录为空 |
| BND-142 | 依赖路径不存在 |
| BND-143 | 同一依赖声明冲突（两次 `不打包`/`排除` 不一致） |
| BND-151 | R.txt 行不匹配正则 |
| BND-152 | R.txt 值列格式不符 |
| BND-191 | （警告）包内嵌套 jar 未纳入绑定 |
| BND-192 | （警告）AAR 内嵌 `/jni/*.so` 未处理 |
| BND-193 | （警告）非 MR 包里出现 `META-INF/versions/` 条目 |
| BND-194 | （警告）版本化条目 major 超限，已回退根条目 |
| BND-195 | （警告）`排除` 的类不存在 |
| BND-196 | （警告）同一依赖声明重复（内容一致） |

### A.4 `.d.t`（`DT-xxx`）

| 诊断码 | 情形 |
|---|---|
| DT-201 | `.d.t` 类声明所指 Java 类不在绑定表里 |
| DT-211 | 方法签名与绑定表不一致 |
| DT-212 | 字段签名与绑定表不一致 |
| DT-213 | 静态性不一致（`@静态` 与绑定表 `static` 不符） |
| DT-214 | `.d.t` 声明构造器（禁声明） |
| DT-215 | 中文名冲突（同一包内类名 / 同一类内成员名重复） |
| DT-216 | 中文名形态非法 |
| DT-217 | 同一 Java 成员重复声明且内容不一致 |
| DT-218 | 中文短名引用无 `.d.t` 声明的 Java 类型 |
| DT-221 | `@指代类` 与 `@TiecodeClass` 同现 |
| DT-222 | `@TiecodeClass` 缺 `@输出名`/`@TiecodeAlias` |
| DT-223 | `@TiecodeAlias` 与 `@指代类` 指向不一致 |
| DT-224 | `@导入Java` 的类型不在绑定表里 |
| DT-225 | `@TiecodeMethod` 签名串解析失败 |
| DT-226 | `@TiecodeGetter`/`@TiecodeSetter` 对应不上绑定表方法 |
| DT-227 | 同一类内事件名重复 |
| DT-228 | `@输出名` 与绑定表里的名不一致 |
| DT-229 | `@禁止输出` 与 `@强制输出` 同现 |
| DT-230 | 引用了 `@隐藏` 的成员 |
| DT-231 | `@外部依赖库` 出现在类内（只许文件顶层） |
| DT-232 | `创建` 调用了 `@禁止创建对象` 的类 |
| DT-291 | （警告）同一 Java 成员重复声明且内容一致（去重） |

### A.5 Manifest（`MFT-xxx`）与打包（`PKG-xxx`）

| 诊断码 | 情形 |
|---|---|
| MFT-301 | 权限名非法形态 / 白名单外节点名 |
| MFT-302 | `@附加清单` 里写 `uses-sdk` 节点（不允许） |
| MFT-303 | `@附加清单` 内容非单个 XML 元素 |
| MFT-304 | `@附加清单` 的 `节点` 参数值非法 |
| MFT-305 | `${参数名}` 未定义或值不是字符串常量 |
| MFT-306 | `uses-permission` 缺 `android:name` 属性 |
| MFT-307 | 重复声明主 Activity |
| MFT-308 | `meta-data` 用 `android:resource`（第 1 阶段资源引用不支持） |
| MFT-309 | 源码片段试图覆盖主 Activity 的 `configChanges` |
| MFT-311 | `package` 包名非法 |
| MFT-312 | AXML 自解析校验失败（节点数/属性数与输入不一致） |
| MFT-321 | 声明了能力但缺对应权限/queries（自查 C1） |
| MFT-331 | AAR 的 `minSdkVersion` 高于 app（自查 C3） |
| MFT-341 | （预留，第 2 阶段启用）载体类在 DEX 里缺失 / 组件指向不存在的类 |
| MFT-342 | （预留，第 2 阶段启用）DEX 存在但 `hasCode=false`（或反之） |
| MFT-391 | （警告）AAR 清单缺 `package` 属性 |
| MFT-392 | （警告，第 1 阶段）`@附加清单` 声明的组件指向不存在的类 |
| MFT-393 | （警告）未知属性名 |
| MFT-394 | （警告）两个片段声明了同一 `android:name` 的 activity（后者覆盖前者） |
| PKG-401 | `--abi` 与 ELF 头 `e_machine` 不一致（自查 C2） |
| PKG-402 | APK 超 4 GiB（ZIP64 防呆） |
| PKG-403 | ZIP 组装失败（顺序错/重名条目/对齐失败） |
| PKG-421 | release 缺 `--keystore`/`--key-alias` |
| PKG-422 | ECDSA 密钥传入（第 1 阶段只支持 RSA） |
| PKG-423 | keystore 不存在/别名不存在/密码错误 |
| PKG-431 | 运行时触达 `不打包` 依赖的类（链接期报错） |
| PKG-432 | 主 `.so` 缺失（无含 `ANativeActivity_onCreate` 的 `.so`） |
| PKG-441 | 内存内自验 V-S1 失败（v1 摘要/签名） |
| PKG-442 | 内存内自验 V-S2 失败（v2 摘要/签名） |
| PKG-443 | 内存内自验 V-S3 失败（v3 块结构/摘要） |
| PKG-444 | 内存内自验 V-S4 失败（ZIP 结构/对齐） |
| PKG-445 | 内存内自验 V-S5 失败（Manifest 自验） |
| PKG-491 | （警告）密码文件权限 > 0600 |

### A.6 CLI（`CLI-xxx`）

| 诊断码 | 情形 |
|---|---|
| CLI-001 | 未知命令/未知参数 |
| CLI-002 | 当前目录不是 TieDirect 工程（工程配置缺失） |
| CLI-003 | 输出目录不可写 |
| CLI-011 | 未知能力名（`--capability`） |
| CLI-021 | `new` 的工程名非法（空串/含 `/` 或 `\`/以 `.` 开头） |
| CLI-022 | `new` 的目录已存在且非空 |
| CLI-031 | `--abi` 值不支持（第 1 阶段只支持 `arm64-v8a`） |
| CLI-033 | `--language` 值非法（`zh|en` 之外） |
| CLI-036 | `--jobs > 1`（第 1 阶段只支持串行构建） |
| CLI-041 | （警告）工程文件里出现 `[dependencies]` 节（依赖声明已移至源码，被忽略） |

注：`--jobs > 1` 的码号统一为 **CLI-036**（§0.4 S-4），`CLI-032` 废止不用。D 组草稿的 `CLI-022`（`--language en`）已按 §0.4 S-10 废止，`CLI-022` 在本表内只用于 `new` 的目录非空。

**诊断码总数**：前端 32（B 组全表，含 9 个段内预留）+ HIR/IR 3 + 原生后端 4 + 绑定 32 + `.d.t` 22 + Manifest 19 + 打包 14 + CLI 10 = **约 136 项**（含 9 个前端段内预留与 2 个第 2 阶段预留码 MFT-341/MFT-342）。

---

## 附录 B：与设计文档的差异登记（须同步回设计文档的项）

本设计在合成四组草稿与第 0 阶段结论时，发现以下设计文档表述须订正或补充。**本附录只登记差异，不改设计文档原文**；设计文档的修订由用户点头后另行做（修订时按本表逐项核对）。

| # | 差异项 | 设计文档原文 | 本设计的做法 | 同步动作 |
|---|---|---|---|---|
| B-1 | `@code` 总数 | 设计 §3.2 称 `@code` 共 1,014 处 | 第 0 阶段实测总数 **3,005**（块式 1,014 + 行内 1,991）；方案 B 覆盖率 70.4%（2,115/3,005） | 设计 §3.2 的 1,014 订正为 3,005；覆盖率数字同步更新 |
| B-2 | 绑定过滤阈值 | 设计 §4.1 未给 class major 的数值阈值 | 第 1 阶段过滤表：major 45…52 接受、> 52 报错 BND-121、< 45 报错 BND-122（§5.3） | 设计 §4.1 补过滤表 |
| B-3 | R.txt 读表格式 | 设计 §4.4 未定 R.txt 行格式 | 按 Chromium 正则 `^(int(?:\[\])?) (\w+) (\w+) (.+)$` 全行匹配（§5.7，第 0 阶段 15,114 行符合率 100%） | 设计 §4.4 补正则与“任一行不匹配即报错”规则 |
| B-4 | 方案 A 的覆盖上限 | 设计 §3.2 未提 try-catch 与匿名类的占比 | 第 0 阶段实测：try-catch 9.0%、匿名类 3.3%；方案 A 要覆盖九成以上，第 3 阶段必须接 try-catch 与匿名类，否则上限约 87.7% | 设计 §3.2 补分布表与上限说明 |
| B-5 | dex 039 与 minSdk 26 的匹配 | 设计 §5.1 定基线 `dex\n039\0`，Q4 定 minSdk 26 | 第 0 阶段未核实 dex 039 在 Android 8.x 是否被 ART 接受；列入待拍板（§11 第 7 条） | 设计 §5.1 补“未核实”标注；拍板后定 039/038 |
| B-6 | 最小 DEX“可加载”未证实 | 设计 §5.1 以 448 字节最小 DEX 为基线 | 结构自洽（自验 75/75、独立校验 97/97、section 核查 56/56），但主机无 dexdump/d8/dex2oat/ART/adb，“可加载”未证实；第 1 阶段不依赖它 | 设计 §5.1 补“可加载未证实”标注 |
| B-7 | 49 处跨结绳语句的 Java 片段 | 设计 §3.2 未提 | 第 0 阶段实测 49 处块是跨结绳语句的 Java 片段（括号不平衡）；Java 子集前端不能假设每块都可独立解析；第 1 阶段遇此形态整块报 TD-F-504（§2.7） | 设计 §3.2 补该约束 |
| B-8 | 泛型单态化分工 | 设计 §1.1 称“IR 层单态化”，§2.2 称语义分析期单态化 | 以 B-ND-17 为准（§0.4 S-8）：语义分析期只做决议与检查并登记请求表，HIR 段按表展开 | 设计 §1.1 与 §2.2 统一表述为 S-8 |
| B-9 | `backend-dex` 第 1 阶段形态 | 设计 §8.1 第 1 阶段“无 DEX”，未写桩形态 | `backend-dex/` 第 1 阶段只留桩（`dex_stub.cpp`，`emit_dex()` 报未实现），不产“空 DEX”假产物（A-N15） | 设计 §8.1 补桩形态 |
| B-10 | 工程文件名 | 设计文档未定工程文件名 | 提案 `tiedirect.proj`（§0.4 S-6），仍待拍板（§11 第 2 条） | 设计文档补工程文件名（拍板后） |
| B-11 | 诊断码形态 | 设计文档未定诊断码形态 | 统一为按域分段（§0.4 S-2、附录 A） | 设计文档补诊断码形态 |
| B-12 | 语言模式六级链 | 设计 §1.1 只定“按文件判定”，未给优先级链 | 六级链：命令行 > 文件声明 > 项目逐文件条目 > 导入者继承 > 项目默认 > 默认值 zh；冲突即报错、不自动猜测（§2.5） | 设计 §1.1 补六级链 |
| B-13 | 问候程序形态 | 设计 §1.6 给示例形态，未定“无按钮”与固定文本 | 第 1 阶段问候程序无按钮、文本固定 `你好 TieDirect`（§8.1）；退化形态待拍板（§11 第 33 条） | 设计 §1.6 补问候程序定稿形态 |

---

## 附录 C：草稿对照表（终稿章节 ← 草稿章节）

| 终稿章节 | 来源草稿 | 对应章节 |
|---|---|---|
| §0 总则与已定前提 | 四组合成 + 设计文档 §0–§1 | A §0、§1；B §1；C §0；D §0 |
| §1 分模块布局 | A 组 | A §1–§4（目录树、接口、依赖、交接结构、冻结里程碑） |
| §2 前端细化 | B 组 | B §1–§6（注册表、关键字表、语法点清单、语言模式、诊断） |
| §3 IR 设计 | C 组 | C §1–§3（IR 形态、脱糖、两后端契约、协程接口位置） |
| §4 原生后端细化 | C 组 | C §4–§5（AAPCS64、寄存器分配、ELF、链接根） |
| §5 绑定读取器 + `.d.t` 校验 | D 组 | D §1–§2（ZIP/class 解析、绑定表、`.d.t` 校验、R.txt） |
| §6 Manifest 泛化 + 打包 | D 组 | D §3–§5（声明表、AXML、ZIP/签名、自查） |
| §7 CLI 形态 | D 组 | D §6（`new/build/build-apk/diagnose/verify-apk/complete`） |
| §8 测试与验证计划 | D 组 | D §7（问候程序、套件组织、V1–V5、H1–H7/D1–D5） |
| §9 工作量拆分 | A 组 | A §4（W1–W14、FZ1–FZ7、R1–R4） |
| §10 本次新定事项 | 四组合并 | A §5、B §7、C §6、D §8.1 |
| §11 待拍板 | 四组合并去重 | A §6、B §8、C §7、D §8.2 |
| 附录 A 诊断码总表 | 四组合并 | B 附录、D 附录、A §5（N6 废止后重编） |
| 附录 B 差异登记 | 合成时发现 | 第 0 阶段报告 + 设计文档对照 |
| 附录 C 草稿对照表 | 本表 | — |

**草稿状态**：四份草稿（`stage1/drafts/A-modules.md`、`B-frontend.md`、`C-ir-backend.md`、`D-binding-cli-test.md`）为过程稿，终稿交付后保留在仓内备查，不再更新；终稿与草稿不一致处以终稿为准（冲突裁决见 §0.4 S-1–S-10）。

---

*— 第 1 阶段设计终稿完 —*
