# TieDirect 第 1 阶段 A 组草稿：分模块布局 + 工作量拆分

- **性质**：设计草稿，只写设计，不写编译器代码。本文件只含模块划分、接口草案、数据结构形态与工作量拆分；不含任何可编译的实现文件。
- **日期**：2026-12-01
- **依据**：`docs/TIEC-DIRECT-COMPILER-DESIGN.md`（§2 架构、§8 阶段计划）；`stage0-probes/STAGE0-PROBE-REPORT.md`（第 0 阶段结论）。
- **已定前提（用户定，不再讨论）**：分模块实现，不做单文件（设计 §2.5）；实现语言 C++；分叉全取推荐项——F1 A 以 B 先行、F2 A、F3 A、F4 A、F5 A；第 1 阶段交付：词法器 + 解析器 + 语义分析 + HIR + IR + AArch64 后端 + ELF/链接 + Manifest 泛化 + 打包签名 + `build-apk` 端到端，`@code` 只接方案 B 调用表达式子集，jar/aar 绑定读取器与 `.d.t` 校验。
- **合规**：安卓基本库 GPLv3，只学设计、不复制、不翻译 `.t` 源码；本草稿引用 `.t` 只写文件名 + 行号 + 形态，不贴源码行。
- **第 0 阶段结论对本草稿的影响**：`@code` 总数是 3,005（块式 1,014 + 行内 1,991），不是设计文档的 1,014；方案 B 先行覆盖率 70.4%（2,115/3,005）；目标 AAR 的 class major 只在 51/52，过滤表阈值定为 major > 52 即报错；R.txt 的 Chromium 正则在本目标集上符合率 100%（15,114/15,114），第 1 阶段可直接按此正则实现；最小 DEX 448 字节结构自洽但“可加载”未证实（主机无 ART 工具），且 dex 039 与 minSdk 26 的匹配待澄清——这两项只影响第 2 阶段的 DEX 后端，不阻塞第 1 阶段（第 1 阶段不发 DEX，见 N15）。

---

## §1 分模块布局

### 1.1 目录树

顶层只放构建入口与工程文件；全部编译器实现在 `src/` 下按段分子目录；测试在 `tests/` 下按段分子目录。`runtime/`（调度器、协程运行时）第 1 阶段不存在，第 4 阶段再建（N16）。

```
TieDirect/
├── CMakeLists.txt            # 根构建入口（N4；只列名，本草稿不写其内容）
├── README.md
├── docs/
│   └── TIEC-DIRECT-COMPILER-DESIGN.md
├── stage0-probes/            # 第 0 阶段探针（已交付，不动）
├── stage1/
│   └── drafts/               # 本阶段各组草稿（含本文件）
├── src/
│   ├── common/               # S1：全编译器共用的值类型与工具，无业务语义
│   ├── lexer/                # S1：词法器
│   ├── parser/               # S1：解析器 + AST + @code 方案 B 解析器
│   ├── sema/                 # S1：语义分析（登记 + 标注/检查两遍）
│   ├── hir/                  # S1：HIR 脱糖
│   ├── ir/                   # S1：IR（有类型中间表示）+ 校验 + 打印
│   ├── backend-aarch64/      # S1：AArch64 原生后端 + ELF .o 发射
│   ├── backend-dex/          # S2：第 1 阶段只留接口桩（N15）
│   ├── binding/              # S1：jar/aar 读取器 + 绑定表 + .d.t 校验
│   ├── manifest/             # S1：Manifest 声明表 + 泛化能力表 + 二进制 XML 生成
│   ├── packaging/            # S1：链接 + ZIP + 签名 + 内存内自验 + APK 组装
│   └── cli/                  # S1：命令行入口与 build-apk 编排
└── tests/
    ├── lexer/ parser/ sema/ hir/ ir/
    ├── backend-aarch64/ binding/ manifest/ packaging/
    └── e2e/                  # 端到端：问候程序 .t 输入 + 期望 APK 产物断言
```

阶段标记说明：`S1` = 第 1 阶段实现；`S2` = 第 2 阶段实现；`S3` = 第 3 阶段实现；`S4` = 第 4 阶段实现。桩（stub）指“接口已定、实现报未实现”，不是空目录占位。

### 1.2 各目录的模块、职责与对外接口

约定：每个模块一对文件 `name.h` / `name.cpp`，头文件与实现同目录（N2）；命名空间 `tiedirect`（N3）；接口签名草案用 C++ 声明写在本节代码块里（设计文档里的签名草案，不是编译器代码文件）。

#### 1.2.1 `src/common/`——共用值类型与工具（S1）

| 模块文件 | 职责 |
|---|---|
| `arena.h` | 竞技场分配器：编译期所有树/图节点只从 arena 分配，`Compilation` 析构时整块释放，不逐节点析构 |
| `diagnostics.h` / `diagnostics.cpp` | 诊断收集器：错误/警告的统一形态、首错模式、JSON 序列化（供 `diagnose` 与 IDE 复用，N18） |
| `source_table.h` / `source_table.cpp` | 源文件表：文件 id → 路径/内容；`SourceLoc`（文件 id + 行 + 列，列按码点计）与 `SourceRange` |
| `utf8.h` / `utf8.cpp` | UTF-8 解码/编码、码点列换算、全角标点归一化（只覆盖逗号/冒号两处，其余全角标点报错，沿设计 §2.2） |
| `crypto.h` / `crypto.cpp` | SHA-1、SHA-256、Adler-32（DEX 头校验与 APK 签名共用；不引入外部密码库） |
| `leb128.h` | uleb128 / sleb128 / uleb128p1 编解码（DEX 与 DWARF 共用） |
| `version.h` | 编译器版本号、`IR_VERSION`（N13） |

```cpp
namespace tiedirect {

// 源码位置：列按码点计（设计 §2.2：CJK 标识符、码点列）。
struct SourceLoc { uint32_t file = 0; uint32_t line = 1; uint32_t column = 1; };
struct SourceRange { SourceLoc begin; SourceLoc end; };

// 诊断编码：TD-xxxx，按段分段（N6）。1xxx 词法、2xxx 解析、3xxx 语义、
// 4xxx HIR/IR、5xxx 后端、6xxx 绑定、7xxx Manifest/打包。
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

// 竞技场：节点只从这里分配；调用方只持非拥有指针（N5）。
class Arena {
 public:
  template <typename T, typename... Args> T* make(Args&&... args);
  void reset();  // 整个 Compilation 结束时调用
 private:
  std::vector<std::unique_ptr<char[]>> blocks_;
};

}  // namespace tiedirect
```

#### 1.2.2 `src/lexer/`——词法器（S1）

| 模块文件 | 职责 |
|---|---|
| `token.h` | `Token`、`TokenKind` 的定义（Token 流的形态见 §2.1） |
| `keywords.def` | 关键字注册表数据文件：拼写 → 规范种（N8；中文单语先行，双语后加表行） |
| `keywords.h` / `keywords.cpp` | 注册表加载与查询：拼写查规范种 |
| `lexer.h` / `lexer.cpp` | `.t` 文本 → `Token` 流；注解 `@名(参数)` 的词法形态；非法字符/非法全角标点报错 |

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

#### 1.2.3 `src/parser/`——解析器 + AST + `@code` 方案 B（S1）

| 模块文件 | 职责 |
|---|---|
| `ast.h` | 全部 AST 节点类型（类/方法/属性/事件/注解/表达式/控制流/`@code` 的 Code 节点）；每个节点带 `SourceRange` |
| `parser.h` / `parser.cpp` | 递归下降解析器：Token 流 → AST；解析失败即停，报首错位置；顶级语句模式暂不支持（一期只接受类级源文件） |
| `ast_printer.h` / `ast_printer.cpp` | AST 文本倾印（测试黄金文件用；不参与编译） |
| `code_b.h` / `code_b.cpp` | `@code` 方案 B 解析器：只接受调用表达式子集（三类形态：单个调用表达式、赋值、`return` 调用/表达式），其余形态报“暂不支持”（N12） |

```cpp
namespace tiedirect {

struct AstNode { SourceRange range; virtual ~AstNode() = default; };
// AstClass / AstMethod / AstProperty / AstEventDef / AstEventBlock /
// AstAnnotation / AstExpr / AstStmt 等派生节点定义于 ast.h；节点全部由 Arena 分配。

class Parser {
 public:
  Parser(std::vector<Token> tokens, Arena& arena, Diagnostics& diags);
  // 返回编译单元 AST；失败返回 nullptr 且 diags 已记首错。
  AstCompilationUnit* parse();
};

// @code 方案 B：解析结果直接复用 AST 的调用/赋值/返回节点种类（N12）。
// 第 3 阶段方案 A 由 code_java.h/.cpp 接管本文件，B 的调用节点种类不变，
// 但 B 的“非法形态报错”测试用例须随子集扩大而改写（风险 R1）。
class CodeBParser {
 public:
  // 输入 @code 块的 Token 子流；输出一条 AstStmt*（调用/赋值/返回三选一）。
  // 非子集形态：返回 nullptr，并在 diags 记“暂不支持”而非语法错误。
  AstStmt* parse_code_block(const std::vector<Token>& tokens, Arena& arena, Diagnostics& diags);
};

}  // namespace tiedirect
```

#### 1.2.4 `src/sema/`——语义分析（S1）

| 模块文件 | 职责 |
|---|---|
| `types.h` / `types.cpp` | 类型表示：基本类型、类类型、可空 `?`、泛型实例化、函数签名；签名随身携带（调用点检查并把结果签名写回节点，沿设计 §2.2） |
| `symbol_table.h` / `symbol_table.cpp` | 符号表：类/包/成员登记；跨 TU 注册表形态预留接口（序列化共享放第 4 阶段） |
| `sema.h` / `sema.cpp` | 语义分析驱动：第一遍登记（Enter）→ 第二遍标注/检查（Attribute） |
| `type_checker.h` / `type_checker.cpp` | 类型检查：名字解析（按 §1.3 顺序，歧义报错）、隐式转换（按 §1.1 顺序表）、运算符重载决议 |
| `conversions.h` / `conversions.cpp` | 隐式转换表与用户定义转换（`@隐式操作("cast")`）的求解 |
| `generics.h` / `generics.cpp` | 泛型单态化：每个实例化生成一个具体类（确定性命名，禁止随机名） |
| `code_b_resolve.h` / `code_b_resolve.cpp` | `@code` B 的 `#引用` 求解：引用点解析为 IR 调用引用（原生后端走 JNI，DEX 后端走 invoke；第 1 阶段只接原生侧） |
| `manifest_collect.h` / `manifest_collect.cpp` | 收集 `@附加权限` / `@附加清单` / 能力声明进 Manifest 声明表（类型见 §1.2.9） |

```cpp
namespace tiedirect {

class Sema {
 public:
  Sema(AstCompilationUnit* ast, const BindingTable& bindings, Arena& arena, Diagnostics& diags);
  // 两遍走完，返回标注后 AST（同一棵 AST 原地标注，不另产一棵树，见 §2.2）。
  // 失败返回 nullptr；泛型实例化产生的新类追加进同一 AST 的类表。
  AstCompilationUnit* run();
  // 语义分析期收集的 Manifest 声明（只读视图；所有权归 Sema 内的收集器）。
  const ManifestDecl& manifest_decl() const;
};

}  // namespace tiedirect
```

#### 1.2.5 `src/hir/`——HIR 脱糖（S1）

| 模块文件 | 职责 |
|---|---|
| `hir.h` | HIR 节点类型：仍是树形、仍带类型，但已无语法糖节点 |
| `hir_builder.h` / `hir_builder.cpp` | 标注后 AST → HIR 的驱动 |
| `desugar.h` / `desugar.cpp` | 脱糖规则：属性访问 → getter/setter 调用；事件块 → 注册 + 分发表；`@组件配置` → 布局构造代码；`循环` 四形态 → 三种循环；`创建` → 分配 + 字段初始化序列；字符串/数组字面量 → 构造调用 |
| `hir_printer.h` / `hir_printer.cpp` | HIR 文本倾印（测试用） |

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

#### 1.2.6 `src/ir/`——IR（S1，本编译器必须新做的核心件）

| 模块文件 | 职责 |
|---|---|
| `ir.h` | IR 定义：`IrModule` / `IrFunction` / `IrBasicBlock` / `IrInstruction` / `IrValue`；每个值带静态类型，每个调用点带完整签名，每个节点带源码位置 |
| `ir_builder.h` / `ir_builder.cpp` | HIR → IR 线性化：基本块、显式控制流、显式调用（含虚方法分发表）、显式内存操作、装箱/拆箱点 |
| `ir_printer.h` / `ir_printer.cpp` | IR 文本倾印（测试黄金文件与排错用） |
| `ir_verify.h` / `ir_verify.cpp` | IR 校验器：类型一致、调用签名完整、控制流可达、寄存器类型（供 DEX 校验复用）；不过即报错，不向后端交付 |

```cpp
namespace tiedirect {

inline constexpr int kIrVersion = 1;  // N13：改动 IR 指令集须升版并同步两后端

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

#### 1.2.7 `src/backend-aarch64/`——AArch64 原生后端（S1）

| 模块文件 | 职责 |
|---|---|
| `aarch64_backend.h` / `aarch64_backend.cpp` | 后端驱动：IR → ELF `.o` 字节 |
| `calling_convention.h` / `calling_convention.cpp` | AAPCS64 调用约定单点定义（参数/返回值布局，沿 Aster `layoutArgs()` 的思路） |
| `isel.h` / `isel.cpp` | 指令选择：IR 指令 → AArch64 指令序列 |
| `regalloc.h` / `regalloc.cpp` | 寄存器分配（临时寄存器池思路） |
| `jni_calls.h` / `jni_calls.cpp` | JNI 调用序列发射：`GetMethodID` → `Call<Type>Method`；方法 ID 在编译期从绑定表解析并缓存进 JNI 引用表 |
| `elf_writer.h` / `elf_writer.cpp` | ELF `.o` 发射：`.text` / `.data` / `.rodata` / `.bss` / `.debug_line` / `.debug_info` / `.eh_frame` |
| `dwarf.h` / `dwarf.cpp` | DWARF 行号与类型信息发射（IR 节点源码位置即来源） |

```cpp
namespace tiedirect {

// 后端产物：一段字节 + 导出符号表；所有权归调用方（Compilation），见 §2.7。
struct ObjectFile { std::vector<uint8_t> bytes; std::vector<std::string> exported_symbols; };

class AArch64Backend {
 public:
  AArch64Backend(const IrModule& ir, const BindingTable& bindings, Diagnostics& diags);
  // IR → ELF .o；native 方法按 Java_<包>_<类>_<方法> 导出（供 DEX 载体类回调，F2=A）。
  ObjectFile emit_object();
};

}  // namespace tiedirect
```

#### 1.2.8 `src/backend-dex/`——直接 DEX 后端（S2；第 1 阶段只留桩）

| 模块文件 | 阶段 | 职责 |
|---|---|---|
| `dex_backend.h` / `dex_backend.cpp` | S2 | 后端驱动：IR → `classes.dex` 字节 |
| `dex_emit.h` / `dex_emit.cpp` | S2 | DEX 文件布局发射：header / string_ids / type_ids / proto_ids / field_ids / method_ids / class_defs / code_item / map_list；写盘前自验（checksum/SHA-1、排序、map_off 非零），不过即不写盘 |
| `dex_verify.h` / `dex_verify.cpp` | S2 | 发射器自验与独立校验（与发射器零共用代码，第 0 阶段 P0-3/P0-4 的探针形态转正） |
| `dex_debug.h` / `dex_debug.cpp` | S2 | `debug_info_item` 状态机发射与行号映射文件 |
| `carrier_templates.h` / `carrier_templates.cpp` | S2 | 回调载体类模板：权限结果转发、BroadcastReceiver、Activity 结果转发（第 2 阶段）；WebView/TTS/悬浮窗/JS 接口类（第 3 阶段） |
| `dex_stub.cpp` | S1 | 第 1 阶段桩：`DexBackend::emit_dex()` 直接报“DEX 后端第 2 阶段交付，暂不支持”（N15） |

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

#### 1.2.9 `src/binding/`——jar/aar 读取器 + 绑定表 + `.d.t` 校验（S1）

| 模块文件 | 职责 |
|---|---|
| `zip_reader.h` / `zip_reader.cpp` | ZIP 中央目录枚举与内存解包（不落盘，N19；AAR 先取 `/classes.jar` 再解一层） |
| `class_file.h` / `class_file.cpp` | class 文件解析：`0xCAFEBABE` 校验、常量池 17 种 tag 解码、字段/方法/`Signature`/`InnerClasses` 抽取 |
| `descriptor.h` / `descriptor.cpp` | JVMS 描述符解析（基本类型字母、`L...;`、`[...`、`V`）→ 类型表；与 DEX 类型描述符同一字母表 |
| `binding_table.h` / `binding_table.cpp` | 绑定信息表：类记录（全限定名、父类、接口、字段表、方法表、常量值、来源 jar/aar、class major）；查询接口（类型/成员/签名/资源 ID） |
| `r_table.h` / `r_table.cpp` | R.txt 读表：按 Chromium 正则整行匹配（第 0 阶段实测符合率 100%，可直接实现）；资源 ID 打包期统一编号 |
| `dt_parser.h` / `dt_parser.cpp` | `.d.t` 声明子集解析器（只解析声明，不复用 parser——保 binding 不依赖 parser，N23） |
| `dt_validator.h` / `dt_validator.cpp` | `.d.t` 逐项校验：声明的每个方法/字段按“类名 + 方法名 + 描述符”对绑定表核对，对不上即编译期报错 |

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
  // 过滤：class major > 52 即报错（第 0 阶段结论）；重复类逐字节相同去重、不同即报错。
  static BindingTable load(const std::vector<std::string>& archives, Diagnostics& diags);
  const BindingClass* find_class(const std::string& binary_name) const;
  const BindingMethod* find_method(const std::string& class_name, const std::string& name,
                                   const std::string& descriptor) const;
};

// .d.t 校验：声明须逐项对 class 文件校验（设计 §4.2），不对上即报错。
bool validate_dt_file(const std::string& dt_path, const BindingTable& bindings, Diagnostics& diags);

}  // namespace tiedirect
```

#### 1.2.10 `src/manifest/`——Manifest 声明表 + 生成（S1）

| 模块文件 | 职责 |
|---|---|
| `manifest_decl.h` | `ManifestDecl`：权限集、组件声明（activity/service/receiver/provider）、queries、uses-sdk、application 属性、原始清单片段（结构化节点，非原样透传字符串） |
| `capabilities.h` / `capabilities.cpp` | 能力名 → 声明清单的映射表（开放扩展，加能力只加表行；不再是 4 个硬编码 tick） |
| `manifest_gen.h` / `manifest_gen.cpp` | 声明表 → 二进制 XML（AXML）字节 |
| `axml.h` / `axml.cpp` | 二进制 XML 写器（manifest → uses-sdk → uses-permission/queries → application → activity → meta-data + intent-filter） |
| `manifest_check.h` / `manifest_check.cpp` | 打包自查：声明了能力但缺对应权限/queries 即报错；载体类在 DEX 里缺失即报错；AAR 的 minSdk 高于 app 即报错 |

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

#### 1.2.11 `src/packaging/`——链接 + 打包 + 签名（S1）

| 模块文件 | 职责 |
|---|---|
| `artifact.h` | 产物形态：`ObjectFile` / `SharedLibrary` / `DexFile` / `ApkFile`（字节 + 指纹，见 §2.7） |
| `linker.h` / `linker.cpp` | `.o` → `.so` 链接：`--gc-sections`，根符号集见 N21；`--gc-keep` 可加根 |
| `zip_writer.h` / `zip_writer.cpp` | ZIP 组装：`.so` 按页对齐（4096 或 16384） |
| `signer.h` / `signer.cpp` | 签名 v1（JAR/PKCS#7）+ v2+v3（APK Signing Block，v3 复用 v2 的 content digest）；RSA PKCS#1 v1.5 + SHA-256；debug 密钥首次自动生成并复用，release 须自带 `--keystore/--cert`、编译器绝不代造 |
| `apk_verify.h` / `apk_verify.cpp` | 内存内自验 v1+v2+v3；不过即报错，不写盘 |
| `packaging.h` / `packaging.cpp` | 打包驱动：`.so` + `.dex`（第 1 阶段无 DEX，只打 `.so` + 资源 + Manifest）+ 资源 + Manifest → APK |

```cpp
namespace tiedirect {

struct SharedLibrary { std::vector<uint8_t> bytes; };
struct ApkFile { std::vector<uint8_t> bytes; std::string sha256; };

class Packaging {
 public:
  Packaging(const SharedLibrary& so, const ManifestDecl& decl,
            const std::vector<uint8_t>& manifest_axml, Diagnostics& diags);
  // S1：.so + 资源 + Manifest → ZIP → 签名 → 内存内自验 → APK。
  // .dex 参数第 2 阶段再接（S1 的 build-apk 不含 DEX，见 §8.1 与 N15）。
  ApkFile build_apk();
};

}  // namespace tiedirect
```

#### 1.2.12 `src/cli/`——命令行入口与编排（S1）

| 模块文件 | 职责 |
|---|---|
| `main.cpp` | 入口：只做参数分发，不含编译逻辑 |
| `options.h` / `options.cpp` | 参数解析（`--capability`、`--jobs`、`--verbose`、`--strip`/`--no-strip`、`--gc-sections`/`--no-gc-sections`、`--gc-keep`，语义与 Aster 一致；`--jobs > 1` 在第 1 阶段报错，见 N22） |
| `driver.h` / `driver.cpp` | `Compilation` 编排：按 §1.3 的管线顺序驱动各段，拥有 `Arena` 与 `Diagnostics`，是各段产物所有权的总持有者（N5） |
| `cmd_new.h` / `cmd_new.cpp` | `new --apk`：建工程，建工程时即生成调试密钥 |
| `cmd_build.h` / `cmd_build.cpp` | `build` / `build-apk`：端到端构建；`--verbose` 每行刷盘，结尾体积小结 |
| `cmd_diagnose.h` / `cmd_diagnose.cpp` | `diagnose`：只报首错（复用 `Diagnostics::first_error`） |
| `cmd_complete.h` / `cmd_complete.cpp` | S4 桩：`complete` 一期只报“第 4 阶段交付”（接口形态见设计 §6.4，S1 不实现） |

```cpp
namespace tiedirect {

// 一次编译的总持有者：拥有 Arena、Diagnostics、各段产物（N5）。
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

依赖表（“A → B”读作“A 依赖 B”；禁令见表后）：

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
| `binding` | `common` | 只依赖 `common`；不得依赖 `parser`（`.d.t` 用自带声明子集解析器，N23） |
| `lexer` | `common` | 不依赖任何其他段 |
| `common` | （无） | 不依赖任何 `src/` 子目录 |

**禁止反向依赖的规则（6 条，N10）：**

1. 下层模块不得 include 上层模块的任何头文件（`common` 不得 include `lexer`；`lexer` 不得 include `parser`；`ir` 不得 include 任何后端；后端不得 include `packaging`/`cli`）。
2. 后端（`backend-aarch64`、`backend-dex`）不得 include `parser`/`sema`/`hir` 的头文件：后端只消费 IR；违反即两个后端语义一致性的保证作废。
3. `binding` 不得依赖 `parser`/`sema`/`hir`/`ir`：绑定表是数据，不是代码；`.d.t` 解析不得复用完整解析器（N23）。
4. `parser` 不得依赖 `sema`：解析失败与语义错误分属两段，解析器不得为通过语义检查而放宽语法。
5. 同层模块之间不得互相依赖，例外只有两处：`sema` → `manifest` 仅限 `manifest_decl.h` 类型头文件；`packaging` → `backend-aarch64` 仅限产物类型头文件。例外之外的同层 include 一律禁止。
6. `cli` 不得包含编译逻辑：`cli` 只做参数解析与 `Compilation` 编排调用；任何一段的算法不得以“图方便”写进 `cli`。

检查方式：每个子目录一个 `CMakeLists.txt` 只列本目录可 include 的目录白名单；CI 增量检查 include 图，违反禁令即构建失败（检查脚本本身是第 1 阶段实现工作的一部分，见 §4 W11）。

---

## §2 模块间交接的数据结构

总原则（N5/N9）：**每个交接物有且仅有一个拥有方；其余段只持非拥有指针或只读引用；拥有方随 `Compilation` 析构而释放。** 下表逐项写明形态、生产者、消费者、拥有方、只读方。

### 2.1 Token 流

| 项 | 内容 |
|---|---|
| 形态 | `std::vector<Token>`（`Token{kind, text, canonical_kind, range}`，见 §1.2.2）；关键字已由注册表归一为规范种 |
| 生产者 | `Lexer::tokenize()` |
| 消费者 | `Parser`（唯一消费者）；`CodeBParser` 消费 Token 子流 |
| 拥有方 | `Compilation`（存于 `Compilation` 内，`Parser` 持引用） |
| 只读方 | `Parser`、`CodeBParser`（不得改写 Token；归一化只在词法器内做） |
| 生命周期 | 一次编译内有效；`Parser` 返回后即无用，不进入后续段 |

### 2.2 AST（未标注）与标注后 AST

| 项 | 内容 |
|---|---|
| 形态 | 树形节点（`AstNode` 派生类，见 §1.2.3）；每个节点带 `SourceRange`；节点全部由 `Arena` 分配 |
| 生产者 | `Parser::parse()`（未标注 AST）；`Sema::run()` 原地标注，不另产一棵树 |
| 消费者 | `Sema`（标注）、`HirBuilder`（只读标注后 AST） |
| 拥有方 | `Compilation` 的 `Arena`（节点无单独所有权，随 arena 释放） |
| 只读方 | `HirBuilder` 及之后的所有段（不得再改 AST；泛型单态化产生的新类在 `Sema` 内追加进同一 AST 的类表，`Sema` 返回后类表冻结） |
| 注意 | “标注后 AST”不是第二棵树，是同一棵 AST + 节点上写回的符号绑定、类型与签名（设计 §2.2“签名随身携带”）。`Sema` 返回后，AST 是冻结的只读输入 |

### 2.3 HIR

| 项 | 内容 |
|---|---|
| 形态 | 树形节点（`HirNode`，见 §1.2.5）；仍带类型，但已无属性、事件、组件配置、`循环` 四形态、`创建` 等语法糖节点 |
| 生产者 | `HirBuilder::build()`（脱糖全部在此段做完） |
| 消费者 | `IrBuilder`（唯一消费者） |
| 拥有方 | `Compilation` 的 `Arena` |
| 只读方 | `IrBuilder`（不得回写 HIR；脱糖缺口在此段报错，不留到 IR） |

### 2.4 IR

| 项 | 内容 |
|---|---|
| 形态 | 线性化三地址形态（非 SSA，一期）：`IrModule{functions, classes}`，`IrFunction{blocks}`，`IrBasicBlock{instructions}`，`IrInstruction{op, operands, result, call_signature, range}`（见 §1.2.6）；每个值带静态类型，每个调用点带完整签名，每个节点带源码位置 |
| 生产者 | `IrBuilder::build()`；`verify_ir()` 校验通过后才交付后端 |
| 消费者 | `AArch64Backend`、`DexBackend`（第 2 阶段）；`IrPrinter`（测试） |
| 拥有方 | `Compilation` 的 `Arena` |
| 只读方 | 两个后端（后端不得改写 IR；后端各自的寄存器分配、指令选择状态存在后端自己的结构里，不写回 IR） |
| 版本 | `kIrVersion = 1`（N13）；指令集改动须升版并同步两后端 + 校验器 + 打印器（风险 R2） |

### 2.5 绑定表（Binding Table）

| 项 | 内容 |
|---|---|
| 形态 | `BindingTable`（见 §1.2.9）：每类一条记录——全限定类名、父类、接口、字段表（名、目标侧类型映射、static/final/可见性）、方法表（名、参数类型列表、返回类型、static/abstract/native/varargs、构造器标记、泛型签名原文）、常量值、来源 jar/aar、class major |
| 生产者 | `BindingTable::load()`（读 jar/aar 的 class 文件；第 1 阶段只读，不缓存到盘——缓存放第 4 阶段，见 P9） |
| 消费者 | `Sema`（名字解析与签名核对）、`AArch64Backend`（JNI 方法 ID 解析）、`DexBackend`（第 2 阶段）、`ManifestGen`（资源表）、`DtValidator` |
| 拥有方 | `Compilation`（`BindingTable` 对象本身；`load()` 失败即整个编译失败） |
| 只读方 | 全部消费者（绑定表在 `load()` 返回后冻结；任何段不得向表里写新记录——`.d.t` 校验只读表，不补表） |
| 过滤规则 | class major > 52 即报错（第 0 阶段结论）；重复类逐字节相同去重、不同即报错并指明两个来源路径 |

### 2.6 Manifest 声明表（ManifestDecl）

| 项 | 内容 |
|---|---|
| 形态 | `ManifestDecl`（见 §1.2.10）：权限集、组件声明、queries、uses-sdk、application 属性、`@附加清单` 的结构化节点 |
| 生产者 | `Sema` 内的 `manifest_collect`（收集 `@附加权限` / `@附加清单` / 能力声明）+ `capabilities` 表（能力名 → 声明清单）+ 编译器自动生成的载体类组件声明 |
| 消费者 | `ManifestGen`（生成 AXML）、`ManifestCheck`（打包自查）、`Packaging`（组装） |
| 拥有方 | `Sema`（收集器内）；`Sema::run()` 返回后以值移交给 `ManifestGen`，此后冻结 |
| 只读方 | `ManifestGen`、`ManifestCheck`、`Packaging` |
| 合并顺序 | 源码声明 > 能力表 > 组件自动生成（N20）；冲突时高优先级胜出，低优先级同名声明丢弃并记警告（不静默覆盖） |

### 2.7 产物（`.o` / `.so` / APK）

| 产物 | 形态 | 生产者 | 消费者 | 拥有方 |
|---|---|---|---|---|
| `.o`（`ObjectFile`） | ELF 目标文件字节 + 导出符号表 | `AArch64Backend::emit_object()` | `Linker` | `Compilation`（字节 vector） |
| `.so`（`SharedLibrary`） | 链接后共享库字节 | `Linker` | `Packaging` | `Compilation` |
| `.dex`（`DexFile`） | DEX 文件字节 + 方法/字段引用计数 | `DexBackend::emit_dex()`（第 2 阶段；第 1 阶段无此产物） | `Packaging` | `Compilation` |
| Manifest（AXML） | 二进制 XML 字节 | `ManifestGen` | `Packaging`、`ManifestCheck` | `Compilation` |
| APK（`ApkFile`） | ZIP 字节 + SHA-256 指纹 | `Packaging::build_apk()` | `cli`（写盘）、真机验证 | `Compilation` 直到写盘；写盘后以文件为准 |

产物交接规则：各段之间只传字节 vector 与产物结构体，不传文件路径（中间产物不落盘；只有最终 APK 写盘）。第 1 阶段的 `build-apk` 不含 `.dex`（F2=A 且 DEX 后端第 2 阶段交付）；`Packaging` 的 `.dex` 参数第 2 阶段再接，不在第 1 阶段留“空 DEX”假产物。

---

## §3 实现语言 C++ 的理由与改语言的代价

### 3.1 为什么是 C++

1. **与 tiec / Aster 同路**：tiec 本人是 C++ 实现（`libtiec_shared.so`，C++ 命名空间 `tiec`）；Aster 编译器是 C++（单文件 `aster.cpp` 44,980 行）。新编译器复用的是这两者的思路与已验证形态（调用约定单点定义、打包自研、失败关闭的缓存哲学），同语言使“思路复用”不必跨语言翻译，出了问题能直接对照 Aster 的对应位置定位。
2. **AArch64 / ELF / DEX 全是字节操作**：三个产物的核心工作是按格式手册逐字节拼结构（ELF 节头、DEX 的 id 表与 LEB128、APK Signing Block）。C++ 对字节、位域、对齐、端序的控制是直接的，无需经过一层运行时或 FFI；第 0 阶段探针已用 Python 验证了格式逻辑，但探针是“验证格式”的脚本，不是编译器本体——本体要的是可交付的、零外部依赖的二进制。
3. **性能**：编译器是高频调用的工具（增量构建毫秒级是 Aster 线已立的目标形态）；C++ 无 GC、无解释器启动成本，fork 进程池并行（第 4 阶段）与内容哈希缓存都建立在“进程启动便宜、内存布局可控”的前提上。
4. **无运行时依赖**：产物是一个静态可执行文件，不依赖 JVM、.NET 运行时、Python 解释器或包管理器；与“编译器直接编译、不经过别的编译器/工具链”的原则一致——编译器本身也不应依赖另一个重型运行时才能跑。打包签名（RSA PKCS#1 v1.5 + SHA-256）与 ZIP/AXML 全部自研（N24），进一步保证了这一点。

### 3.2 若改语言的代价

| 改为 | 代价 |
|---|---|
| Rust | 全部模块重写；收益（内存安全、现代包管理）真实但与本编译器的主要风险（IR 语义、DEX 格式、JNI 边界）无关；失去与 Aster/tiec 代码形态的直接对照；团队（当前实现者）须先过语言关再过编译器关。属“换地基”，不在第 1 阶段讨论范围。 |
| Go | 运行时（GC、goroutine 调度器）随编译器分发；AArch64/ELF/DEX 的字节操作要经 `encoding/binary` 等库转一手；fork 进程池与信号处理形态与 C++ 路线不同；与 Aster 的对照断裂。 |
| Zig / 其他系统语言 | 生态与工具链（调试器、真机交叉编译）未经本项目验证；招聘与交接成本未知。 |
| Python / Java / Kotlin | 直接违反原则 1：编译器本体依赖解释器或 JVM，且与“不转译、不经过别的编译器”的方向冲突；性能目标（毫秒级增量）无从谈起。 |

结论：**语言维持 C++，不改。** 构建系统 CMake + C++20 + `-Wall -Wextra -Werror`（N4；严格构建 0 警告，沿 Aster 的主机验证形态）。

### 3.3 异议 / 分叉

**本组无异议。** 语言维持 C++（§3.1 的四条理由），不提议改语言。记录两点曾考虑但已否决的想法，供用户复核（不是待拍板项，是已决事项的记录）：

- （a）“IR 与后端用 Rust 写、前端用 C++ 写”的混合语言方案：否决。两段之间的 IR 交接要跨 FFI，`Arena` 所有权模型（N5）跨语言无法统一；两个后端语义一致的保证会被 FFI 边界切断。
- （b）“第 0 阶段探针的 Python 脚本直接转正为编译器部件”（如 DEX 发射器沿用 Python）：否决。探针脚本的使命是验证格式，不是交付编译器；转正等于给编译器绑一个 Python 解释器依赖，与 §3.1 第 4 条冲突。探针的结论（自验 75/75、独立校验 97/97、section 核查 56/56）转正为 `dex_verify` 的校验清单，不是代码复用。

若用户对本节有不同意见，以用户拍板为准；在此之前按 C++ 写。

---

## §4 工作量拆分

### 4.1 顺序、依赖与并行

规模估计只用相对档（小 / 中 / 大），不写人日数字。依赖列写的是“必须先完成”的前置项；无前置依赖的步骤在接口冻结后可并行。

| 步骤 | 内容 | 规模 | 前置依赖 | 可并行 |
|---|---|---|---|---|
| W1 | `common/`：Arena、Diagnostics、SourceTable、UTF-8、crypto、LEB128、version | 中 | —（最先做） | 否（所有人的地基） |
| W2 | 接口冻结 FZ1–FZ7（见 §4.2）：先把 §2 的六类交接结构与 `ManifestDecl`/`Artifact` 的头文件定稿 | 小 | W1（只依赖 common 的值类型） | 否（冻结是串行关口） |
| W3 | `lexer/`：Token、关键字注册表、词法器 | 中 | W1、FZ1（Token 形态） | 可与 W4 并行（只依赖 Token 头文件） |
| W4 | `parser/`：AST、递归下降解析器、AST 倾印 | 大 | W1、FZ2（AST 节点种类） | 可与 W3、W7 并行 |
| W5 | `binding/`：ZIP 读取、class 文件解析、描述符、绑定表、`R.txt`、`.d.t` 解析与校验 | 大 | W1、FZ5（绑定表查询接口） | 可与 W3/W4 并行；但 `sema` 要等它交付才能联调 |
| W6 | `sema/`：类型、符号表、两遍驱动、类型检查、隐式转换、泛型单态化、Manifest 收集、`@code` B 求解 | 大 | W4（AST）、W5（绑定表）、FZ5 | 否（前端的关键路径） |
| W7 | `@code` 方案 B 解析器（`parser/code_b.*`） | 小 | W3（Token）、W4（AST 调用节点种类） | 可与 W6 并行；联调等 W6 |
| W8 | `hir/`：HIR、脱糖、HIR 倾印 | 中 | W6（标注后 AST） | 否 |
| W9 | `ir/`：IR 定义、线性化、IR 校验器、IR 倾印 | 大 | W8（HIR）、FZ4（IR 指令集） | 否（两后端的地基） |
| W10 | `backend-aarch64/`：调用约定、指令选择、寄存器分配、JNI 调用、ELF 发射、DWARF | 大 | W9（IR）、W5（绑定表查询） | 可与 W11、W12 并行（只依赖 IR 与产物类型） |
| W11 | `manifest/` + `packaging/`：能力表、AXML、Manifest 生成与自查、链接、ZIP、签名、自验、APK 组装 | 大 | W6（ManifestDecl）、W10（`.so` 产物类型）；`ManifestGen` 本体可先行 | `manifest` 可与 W10 并行；`packaging` 联调等 W10 |
| W12 | `cli/`：参数解析、Compilation 编排、`new`/`build`/`build-apk`/`diagnose` | 中 | W1–W11 的驱动接口（各段 `run/emit/build` 入口） | 骨架可与 W3–W11 并行；端到端联调最后 |
| W13 | `tests/` 与端到端：每段黄金文件、问候程序真机验证、verify-apk | 中 | 各段交付（随段走，不单独立项收尾） | 随段并行；真机门禁最后 |
| W14 | 依赖禁令检查：各目录 `CMakeLists.txt` 的 include 白名单 + CI 的 include 图检查 | 小 | W1（目录结构定稿） | 可与 W3 并行 |

推荐开工顺序：W1 → W2（冻结）→ W3 + W4 + W5（三分头并行）→ W6 → W7（并行收尾）→ W8 → W9 → W10 + W11（并行）→ W12 → W13（真机门禁）→ W14 全程跟随。

### 4.2 接口冻结里程碑（FZ1–FZ7）

冻结的意思是“头文件定稿，后续只加字段、不改名、不改语义”；冻结之后依赖该接口的步骤才能并行开工。冻结顺序即 §4.1 的依赖顺序：

| 里程碑 | 冻结内容 | 解锁的步骤 |
|---|---|---|
| FZ1 | `Token` / `TokenKind`（§1.2.2） | W3、W4、W7 |
| FZ2 | AST 节点种类（§1.2.3） | W4、W6、W8 |
| FZ3 | HIR 节点种类（§1.2.5） | W8、W9 |
| FZ4 | IR 指令集 + `kIrVersion = 1`（§1.2.6） | W9、W10、S2 的 DEX 后端 |
| FZ5 | `BindingTable` 查询接口（§1.2.9） | W5、W6、W10 |
| FZ6 | `ManifestDecl`（§1.2.10） | W6（收集侧）、W11（生成侧） |
| FZ7 | 产物结构体 `ObjectFile` / `SharedLibrary` / `ApkFile`（§1.2.11） | W10、W11、W12 |

### 4.3 返工风险点

**R1——B→A 解析器替换（`@code` 的解析路径要换掉，IR 调用节点可复用）。**
设计 §3.3 已明写：方案 B 不是方案 A 的子集实现，B 的解析器在第 3 阶段会被 A 的 Java 子集解析器替换。隔离措施：B 的解析器只活在 `parser/code_b.*` 一个文件里（N12），不渗透进 `parser.cpp` 的主递归下降流程；B 产出的调用/赋值/返回节点与 A 产出的同一 IR 调用节点种类共用（`IrInstruction::Call`），所以替换只波及解析层，不波及 IR 与后端。必须改写的东西：B 的“非法形态报错”测试用例（子集扩大后，原先报“暂不支持”的形态要改为接受并产出正确 IR）；49 处跨结绳语句的 Java 片段（花括号不平衡，第 0 阶段结论）是 A 的解析器必须处理的形态，B 不必处理——A 的设计须在第 3 阶段前写明片段处理规则（配对闭合或按片段处理），本阶段不定。

**R2——IR 改动波及两后端（IR 是唯一共享地基，改一处、两处都要动）。**
IR 指令集一旦冻结（FZ4），任何改动都要同步改：`ir_builder`（生产侧）、`ir_verify`（校验侧）、`ir_printer`（测试侧）、`backend-aarch64`（isel 与寄存器分配）、`backend-dex`（第 2 阶段的发射器）。缓解措施：`kIrVersion` 升版制（N13）——改指令集必须升版，升版时两后端的对应改动是同一提交的一部分，不允许“只改 IR、不改后端”的半截提交；第 1 阶段只冻结最小指令集（算术、比较、调用、字段读写、数组访问、控制流、装箱/拆箱点），协程状态机降法（第 4 阶段）与 `@code` A 的新节点种类（第 3 阶段）都以“加指令、不改旧指令”的方式演进；IR 校验器是改动的守门员——改完 IR 先过 `verify_ir`，不过不准进后端联调。

**R3——绑定表结构定早定晚的影响。**
定早（第 1 阶段初冻结 FZ5）：`sema` 与 `.d.t` 校验能早开工、早联调；风险是 class 文件里后来发现需要的字段（如 `Signature` 的泛型细节、`InnerClasses` 的匿名类还原、`Exceptions` 表）不在 v1 里，补字段要改 `BindingClass`/`BindingMethod` 结构并同步全部查询点。定晚：结构一次到位，但 `sema` 被阻塞在等待绑定表上，前端关键路径拉长。定稿（N14）：**定早，但只定最小字段集 + 只增字段扩展规则**——v1 含类名/父类/接口/字段表/方法表/常量值/来源/major（§1.2.9）；后续只允许加字段、不允许改名/删字段/改查询签名；新增字段的默认值须使旧查询结果不变。`Signature` 与 `InnerClasses` 在 v1 即包含（class 文件解析一步到位，第 0 阶段已证实目标集干净），不留到以后补。

**R4——Manifest 泛化与 AAR 清单合并的接口风险（附加）。**
`ManifestGen` 同时消费三处输入：`ManifestDecl`（源码声明）、`capabilities` 表（能力名 → 声明清单）、AAR 的 `/AndroidManifest.xml`（清单合并）。第 1 阶段 AAR 清单合并只做“存在性 + minSdk 校验”，不做完整合并（完整合并是第 3 阶段资源/R 管线的一部分）；若第 1 阶段把合并接口定得过死，第 3 阶段要返工。缓解：`ManifestGen` 的输入以 `ManifestDecl` 为唯一结构化输入，AAR 清单以“原始字节 + 解析后的节点列表”两形态传入，合并规则函数独立成 `manifest_merge`（第 1 阶段只实现 minSdk 校验分支，其余分支报“第 3 阶段交付”）。

---

## §5 本次新定事项（设计文档没定、这次定的）

以下 26 条是本草稿新定的事项；设计文档已有定论的（F1–F5、minSdk 26/targetSdk 35、dex 039 基线、能力 tick 泛化方向等）不在此列。

| 编号 | 新定事项 |
|---|---|
| N1 | `src/` 下 12 个子目录划分：`common/lexer/parser/sema/hir/ir/backend-aarch64/backend-dex/binding/manifest/packaging/cli`；`tests/` 按段分子目录；`runtime/` 第 1 阶段不存在 |
| N2 | 头文件与实现同目录配对（`name.h`/`name.cpp`），不设顶层 `include/` |
| N3 | 命名空间 `tiedirect` |
| N4 | 构建系统 CMake，语言标准 C++20，编译选项 `-Wall -Wextra -Werror`（严格构建 0 警告） |
| N5 | 所有权模型：`Compilation` 拥有 `Arena` 与 `Diagnostics`；全部树/图节点由 `Arena` 分配，其余段只持非拥有指针；`Token` 流 `vector<Token>` 由 `Compilation` 拥有 |
| N6 | 诊断类型 `Diagnostics` 与编码 `TD-xxxx`，按段分段（1xxx 词法、2xxx 解析、3xxx 语义、4xxx HIR/IR、5xxx 后端、6xxx 绑定、7xxx Manifest/打包） |
| N7 | `SourceLoc`/`SourceRange` 形态：文件 id + 行 + 列，列按码点计 |
| N8 | 关键字注册表形态：`lexer/keywords.def` 数据文件（拼写 → 规范种），中文单语先行 |
| N9 | 六类交接结构（Token 流、AST、HIR、IR、绑定表、Manifest 声明表）与产物（`.o`/`.so`/APK）的 C++ 形态、生产者、消费者、拥有方、只读方（§2 全表） |
| N10 | 依赖分层与 6 条禁止反向依赖规则（§1.3），含两处例外（`sema`→`manifest` 仅限类型头文件；`packaging`→`backend-aarch64` 仅限产物类型头文件） |
| N11 | 接口冻结里程碑 FZ1–FZ7 的顺序与解锁关系（§4.2） |
| N12 | `@code` 方案 B 解析器独立文件 `parser/code_b.*`，与第 3 阶段的 `code_java.*` 并列；B 的调用节点与 A 共用 IR 调用节点种类，但解析路径不共用 |
| N13 | `kIrVersion = 1`；IR 指令集改动须升版并同步两后端 + 校验器 + 打印器 |
| N14 | 绑定表 v1 最小字段集 + 只增字段扩展规则（只允许加字段，不改名/不删字段/不改查询签名） |
| N15 | `backend-dex/` 在第 1 阶段只留桩（`dex_stub.cpp`，`emit_dex()` 报未实现）；第 1 阶段的 `build-apk` 不含 `.dex`，不留“空 DEX”假产物 |
| N16 | `runtime/` 目录第 1 阶段不建；协程/调度器/任务类型全部第 4 阶段再建 |
| N17 | `tests/` 按段分子目录 + 黄金文件形态（输入 `.t` + 期望文本输出）；端到端在 `tests/e2e/` |
| N18 | `diagnose` 与 `complete` 共用 `Diagnostics::to_json()` 序列化；`complete` 本体第 4 阶段再实现，第 1 阶段只留桩 |
| N19 | 类文件读取只读 ZIP 中央目录、内存解包、不落盘（沿第 0 阶段 P0-2 的做法） |
| N20 | Manifest 声明三层合并顺序：源码声明 > 能力表 > 组件自动生成；冲突时高优先级胜出并记警告 |
| N21 | 链接根符号集：`ANativeActivity_onCreate`、`JNI_OnLoad`、全部 `Java_<包>_<类>_<方法>` native 导出 |
| N22 | 第 1 阶段串行构建；`--jobs > 1` 在第 1 阶段报错，fork 进程池第 4 阶段再接 |
| N23 | `.d.t` 用 `binding/` 内专用声明子集解析器（`dt_parser.*`），不复用 `parser`，保 `binding` 不依赖 `parser` |
| N24 | AXML / ZIP / 签名（v1+v2+v3）的字节操作全部自研，不引入 apksigner / zipalign / aapt2 外部工具 |
| N25 | 事件编号：类内从 1 顺序编号，跨类用“类 + 编号”双键（设计 §6.1 的提案定稿为第 1 阶段规则） |
| N26 | 调试信息默认生成，`--release` 可关闭；行号映射文件形态沿 tiec 的行号回溯思路（输出名 → 原始符号名、输出行 → 原始文件与行号） |

---

## §6 待拍板（本组拿不准、需用户拍板的）

以下 15 条本组不擅自定，等用户拍板后再写入定稿。条目按“影响第 1 阶段开工”在前排序。

| 编号 | 待拍板事项 | 为什么拿不准 |
|---|---|---|
| P1 | 编译器正式名称与 CLI 二进制名（`newc` 为设计文档占位） | 名称定不下来，`cli/main.cpp` 的二进制名、`cmd_*` 的帮助文案、工程模板里的命令名都只能用占位；不影响模块划分，但影响第 1 阶段交付物的对外名字 |
| P2 | 工程描述文件名与格式（是否沿用 `aster.proj` 形态、叫什么、含哪些节） | `cli/driver` 读工程配置的入口依赖它；不定则 `build-apk` 只能接受命令行参数先行，工程文件支持要后补 |
| P3 | `导入` 语句的最终形态（设计 §1.3 提案：`导入 结绳.安卓` 整包与 `导入 结绳.安卓.窗口` 单符号两种写法是否都要） | 影响 `parser` 的顶级语句种类与 `sema` 的名字解析顺序实现；提案已给出，但用户未定稿 |
| P4 | 普通方法重载是否允许（设计 §8.3 Q2） | 影响 `sema` 的重载决议与 `binding` 的“名 + 描述符”双键是否向结绳侧方法表延伸；Java 侧重载已定，结绳侧未定 |
| P5 | 类型别名是否进一期（设计 §8.3 Q3） | 进则 `parser`/`sema` 各加一种声明与展开规则；不进则一期报错“暂不支持”；工作量不大但属语言面改动，不宜擅自加 |
| P6 | 资源编译路线（设计 §8.3 Q1：编译器内最小二进制 XML 发射 vs 调用 aapt2 子进程） | 第 3 阶段的事，但 `packaging` 的资源输入接口在第 1 阶段就要留钩子；两种路线的钩子形态不同 |
| P7 | dex 版本基线 039 vs 038（第 0 阶段未核实项 10：dex 039 是 Android 9 引入，minSdk 26 的目标含 Android 8.x 设备时是否被 ART 接受） | 第 1 阶段不发 DEX，不阻塞开工；但 `backend-dex` 桩里的版本常量取哪个，须在第 2 阶段开工前定 |
| P8 | IR 的 SSA 演进路线（一期非 SSA；第 4 阶段优化是否预留 SSA 形态） | 影响 `ir.h` 是否现在就留 SSA 的扩展点（如显式 def-use 链）；现在不留则第 4 阶段改 IR 结构，触发 R2 |
| P9 | 绑定表缓存是否进第 1 阶段（每次重读 jar/aar 的代价是否接受；内容哈希缓存是第 4 阶段的计划） | 影响 `BindingTable::load()` 是否现在就接缓存键（版本号/flags/源路径/内容哈希）；不接则每次构建全量重读 48 个包 |
| P10 | `@code` 方案 B 的“暂不支持”与语法错误的边界文案（哪些形态报“暂不支持”、哪些报语法错误、修复提示怎么写） | 影响 `code_b.*` 的诊断文案与测试用例的期望输出；70.4% 之外的 890 处在第 1 阶段全部走这条报错路径，文案须一次定准 |
| P11 | `创建` 的自动创建规则完整版（F3=A 的规则，公开文档只给原则、未给完整规则，设计 §1.5 已指出） | 影响 `hir/desugar` 的 `创建` 降法与 `sema` 的可空抑制规则；规则不全则 `创建` 的边界行为无法写测试 |
| P12 | 第 1 阶段问候程序的最小标准库范围（哪些类/方法必须有才能跑通端到端） | 影响 `tests/e2e/` 的输入与 `binding` 目标集；标准库迁移是第 4 阶段的事，但第 1 阶段端到端需要一个最小可用集先行 |
| P13 | 测试黄金文件是否进仓、真机门禁由谁执行（`tests/` 的规模上限、真机验证的归属） | 影响 W13 的工作量与交付形态；沿 Aster 的形态是“主机验证 + 真机为唯一门禁”，但本仓的真机验证安排尚未定 |
| P14 | 泛型单态化命名重整的具体后缀形态（设计 §5.4：“原名 + 实例化类型后缀”的确定性形态，分隔符与转义规则未定） | 影响 `sema/generics` 生成的类名与 DEX/ELF 符号名；分隔符选错会与用户类名冲突 |
| P15 | 属性读写器的 getter/setter 命名规则（HIR 属性改写为方法调用时，生成的方法名怎么定） | 影响 `hir/desugar` 与 `sema` 的属性改写、以及第 4 阶段补全候选的形态；命名规则现在不定，HIR 改写只能先用临时规则，后期返工 |

---

## 附：与设计文档的对照（本草稿未改动设计文档的任何定论）

- 管线：`.t` → 词法器 → 解析器 → AST → 语义分析 → HIR → IR → 两个后端（设计 §2.1），本草稿只把每段落到目录与文件，未改段划分。唯一补充：`backend-dex` 在第 1 阶段是桩（设计 §8.1 第 1 阶段本就“无 DEX”）。
- `@code`：F1 A 以 B 先行；第 1 阶段只接 B，第 3 阶段扩展为 A（设计 §3.5、§8.1）。本草稿只把 B 的解析器定为独立文件（N12），未改方案。
- 后端分工：F2=A，应用代码走原生 `.so`，DEX 只含回调载体类（设计 §5.5）。本草稿的 `backend-aarch64` 与 `backend-dex` 划分与之一致。
- 构造器：F3=A，保持无构造器（设计 §1.5）。`hir/desugar` 的 `创建` 降法按此写；完整自动创建规则待拍板（P11）。
- 协程：F4=A、F5=A，第 4 阶段以后（设计 §7）。本草稿第 1 阶段不建 `runtime/`（N16），一期只接受 `@异步方法` 标注、不展开（设计 §7.6）。
- 总数订正：设计文档的 `@code` 1,014 处按第 0 阶段结论订正为 3,005（本草稿通篇按 3,005 计；设计文档正文的订正由设计文档维护者做，本草稿不改设计文档）。
