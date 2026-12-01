# 第 1 阶段设计草稿（D 组）：绑定读取器 + Manifest/打包 + CLI + 测试验证计划

- **性质**：设计草稿，只写设计，不写编译器代码。本文件内的代码块均为**数据结构草图与接口签名草案**，供第 1 阶段实现时照此写代码，不是编译器代码文件。
- **日期**：2026-12-01
- **工作目录**：`~/workspace/projects/TieDirect`，分支 `stage1-frontend-ir`
- **依据**：`docs/TIEC-DIRECT-COMPILER-DESIGN.md`（§4 jar/aar、§6.2 Manifest、§6.3 构建打包、§6.4 IDE 服务一期范围为重点）；`stage0-probes/STAGE0-PROBE-REPORT.md`（P0-2 AAR 结论、P0-3/P0-4 最小 DEX 结论）。
- **合规**：安卓基本库是 GPLv3，只学设计，绝不复制、翻译 `.t` 源码。本草稿引用 `.t` 只写文件名 + 行号 + 形态，不贴源码行；测试夹具一律由编译器自研脚本生成最小 class 文件，绝不从真实 AAR/`.t` 复制内容。
- **已定前提**（用户 2026-12-01 定，不再讨论）：分模块实现，不做单文件；F1 A 以 B 先行、F2 A、F3 A、F4 A、F5 A。
- **第 0 阶段结论**（本草稿直接采用，不再论证）：目标 AAR 48 个（.aar 43 + .jar 5）、class 3,591 个、major 只在 51/52；过滤表 **major > 52 即报错**；R.txt 15,114 行按 Chromium 正则符合率 100%；最小 DEX 结构自洽但**未真机验证，第 1 阶段不依赖它**（第 1 阶段不出 DEX，见 §0.2）。
- **本文编号约定**：`Nxx` = 本次新定事项（§8.1，设计文档没定、由本草稿定）；`Pxx` = 待拍板事项（§8.2，须用户拍板，本草稿不擅自定）；`BND-/DT-/MFT-/PKG-/CLI-` = 本草稿新定的错误码命名空间（见 N1）。

## §0 范围与模块划分

### 0.1 D 组负责什么

D 组负责第 1 阶段的四块：**绑定读取器**（jar/aar 解包、class 文件解析、绑定信息表、`.d.t` 校验、R.txt 读表）、**Manifest/打包**（Manifest 泛化、AXML 生成、ZIP 组装、签名、自验、密钥管理）、**CLI**（`tiecc` 命令形态）、**测试验证计划**（套件组织、问候程序、真机判定标准）。前端（词法/解析/语义）、HIR/IR、原生后端、事件降法由其他组负责；D 组只定义与它们的**接口**，不设计它们的内部。

### 0.2 第 1 阶段的硬边界（D 组范围内的“不做”清单）

| # | 不在第 1 阶段做 | 去向 |
|---|---|---|
| 1 | 不出 DEX（无 `classes.dex`，无载体类） | 第 2 阶段。相应地，第 1 阶段 APK 的 `application` 节点 `hasCode=false`（见 N12），`tiecc verify-apk` 按“无 DEX”形态验收 |
| 2 | `@code` 只接受方案 B 的调用表达式子集（设计 §3.3）；其余形态报“暂不支持”，不静默错编 | 第 3 阶段方案 A |
| 3 | 资源编译：布局 XML → 二进制 XML、PNG 处理、aapt2 调用 | 第 3 阶段（设计 §8.3 Q1 待拍板，见 P4） |
| 4 | 资源 ID 最终重编号（见 §3.2，N9） | 第 3 阶段随资源管线一起做 |
| 5 | multidex 分包；单 DEX 引用计数器 | 第 3 阶段（第 1 阶段无 DEX，计数器无从谈起） |
| 6 | AAR 清单的组件合并（activity/service/receiver/provider） | 第 2 阶段（载体类落地时，见 N10） |
| 7 | IDE 服务除补全与诊断以外的查询接口（悬停、定义/引用、重命名、签名帮助、格式化等） | 第 4 阶段（设计 §6.4） |
| 8 | 远程 Maven 坐标下载、AAR 传递依赖（POM）解析 | 后期另立设计（设计 §4.3） |
| 9 | `.d.t` 生成工具的实现 | 本草稿只定其输入输出（§2.5），实现另行排期；不属于编译器本体 |

### 0.3 D 组模块划分（分模块实现，不做单文件）

```
src/binding/class_reader.{h,cpp}     # class 文件解析（§1.3）
src/binding/binding_table.{h,cpp}    # 绑定信息表：建表、查询、去重、过滤（§1.4–§1.7）
src/binding/dependency.{h,cpp}       # @外部依赖库 解析：路径、目录展开、不打包、排除（§1.8）
src/binding/dt_validator.{h,cpp}     # .d.t 逐项校验（§2）
src/binding/dt_generator.{h,cpp}     # .d.t 生成工具（独立工具，§2.5；不属编译器本体）
src/binding/rtxt.{h,cpp}             # R.txt 读表（§3.1）
src/binding/resource_table.{h,cpp}   # 资源表：跨 AAR 去重与胜出记录（§3.2）
src/manifest/manifest_table.{h,cpp}  # Manifest 声明表：三层合并（§4.1）
src/manifest/manifest_fragment.{h,cpp} # @附加清单 片段结构化校验与 ${参数} 替换（§4.2）
src/manifest/axml.{h,cpp}            # AXML（二进制 XML）生成（§4.3）
src/packaging/zip_writer.{h,cpp}     # ZIP 组装：定序、对齐、定戳（§5.1）
src/packaging/signer.{h,cpp}         # 签名 v1+v2+v3 与内存内自验（§5.2）
src/packaging/keystore.{h,cpp}       # debug 密钥自动生成与复用、release 密钥加载（§5.3）
src/packaging/apk_builder.{h,cpp}    # APK 组装总控：自查清单 + 各步耗时 + 构建小结（§5.4）
src/cli/cli.{h,cpp}                  # 命令分发与全局参数（§6.1）
src/cli/cmd_new.{h,cpp}              # tiecc new
src/cli/cmd_build.{h,cpp}            # tiecc build / build-apk
src/cli/cmd_complete.{h,cpp}         # tiecc complete
src/cli/cmd_diagnose.{h,cpp}         # tiecc diagnose
src/cli/cmd_verify_apk.{h,cpp}       # tiecc verify-apk（N22）
tests/…                              # 套件组织见 §7.2
```

模块间依赖方向（单向，不成环）：`class_reader` → `binding_table` → `dt_validator`；`rtxt` → `resource_table`；`manifest_table` + `manifest_fragment` → `axml`；`zip_writer` + `signer` + `keystore` → `apk_builder`；`cli` 调用以上各模块，不反向依赖 CLI。语义分析查绑定表只经过 `binding_table` 的查询接口，不直接读 `class_reader` 的解析中间态。

### 0.4 错误码命名（N1）

第 1 阶段新增五类错误码，格式为 `<域>-<三位数字>`，诊断输出一律带错误码、源码位置（文件/行/列，码点列）、一句话文案；同一错误码在全工程内只对应一种错误情形：

| 前缀 | 域 | 编号段 | 例子 |
|---|---|---|---|
| `BND-` | 绑定读取器（解包、class 解析、去重、过滤、重载登记） | BND-101…BND-199 | BND-101 非法 class magic；BND-121 major 超限；BND-131 重复类内容不同 |
| `DT-` | `.d.t` 校验 | DT-201…DT-299 | DT-201 声明类在绑定表中不存在；DT-211 方法签名对不上 |
| `MFT-` | Manifest 声明与 AXML 生成 | MFT-301…MFT-399 | MFT-301 非法清单节点名；MFT-321 能力声明缺权限 |
| `PKG-` | 打包（ZIP、签名、自验、密钥） | PKG-401…PKG-499 | PKG-401 ABI 与 ELF 不一致；PKG-421 release 缺密钥 |
| `CLI-` | CLI 用法与工程配置 | CLI-001…CLI-099 | CLI-001 未知参数；CLI-011 未知能力名 |

诊断的 JSON 形态（`diagnose --format json` 与 `complete` 的 lint 输出共用，字段名固定）：`{code, level: "error"|"warning", file, line, column, message, hint?}`；`line`/`column` 为 1-based，列按码点计。`hint` 只给可机械执行的修复提示（如“在 @外部依赖库 加 排除=…”），不给猜测性建议。

---

## §1 绑定读取器细化

### 1.1 总流程与入口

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
    const std::vector<DependencyDecl>& deps,  // @外部依赖库 声明（已解析，见 §1.8）
    const BindingOptions& opts);              // 见 §1.1.1
```

```cpp
struct BindingOptions {
    uint16_t maxClassMajor = 52;   // 过滤阈值：第 0 阶段结论，major > 52 即报错（BND-121）
    bool keepPrivate = false;      // false：private 成员只留 .d.t 点名的（设计 §4.1）
    bool keepSynthetic = false;    // false：丢弃 ACC_SYNTHETIC / ACC_BRIDGE 成员
};
```

**失败关闭**：任一包解不开、任一 class 解析失败、任一重复类内容不同、任一 major 超限，整个 `loadBindings` 即失败，不产“部分可用”的绑定表；错误清单一次报全（不只报首个），但 `build` 命令的终端输出只展示首错 + 错误总数（与 `diagnose` 首错模式一致，见 §6.6）。

### 1.2 解包：ZIP 中央目录与 AAR 双层解包

**1.2.1 ZIP 读取规则**

- 只读 ZIP **中央目录**（End of Central Directory → Central Directory）枚举条目，不按本地文件头顺序扫描；中央目录损坏、EOCD 缺失、多盘 ZIP、ZIP64 扩展——一律报错（BND-102），不启发式修复。
- 条目解压只支持 `STORED (0)` 与 `DEFLATED (8)` 两种压缩方法；其余方法（bzip2、LZMA 等）报错 BND-103，指明条目名与方法号。
- 校验：解压后长度须等于中央目录记载的未压缩长度；CRC-32 须一致；不一致报错 BND-104（指明条目名）。**不校验 ZIP 的 data descriptor 形态**（流式写出的包可能有 descriptor，以中央目录为准）。
- 路径规则：条目名一律按 `/` 分隔；含 `..` 段、绝对路径、反斜杠分隔的条目报错 BND-105（防目录穿越，解包全程只在内存中进行，**不向磁盘写解包产物**——沿用第 0 阶段探针的做法）。
- 空包（无任何条目）与无 `.class` 条目的 jar 报错 BND-106（“包内无类文件”），不静默当作空依赖。

**1.2.2 jar 与 aar 的分流**

| 包类型 | 判定 | 取法 |
|---|---|---|
| `.jar` | 后缀 `.jar` | 直接按 §1.2.1 枚举 `*.class` |
| `.aar` | 后缀 `.aar` | 先取 `/classes.jar` 条目（必须存在，不存在报错 BND-107）；将其内容**在内存中再解一层 ZIP**（同一套 §1.2.1 规则）；同时取 `/AndroidManifest.xml`（必须存在，不存在报错 BND-108；内容只作存在性记录与 minSdk/权限提取，见 §3.3）、`/R.txt`（存在则读表，见 §3.1；不存在记为“无资源表”，不报错）、`/res/`（第 1 阶段**不读、不复制**，见 N29 的补充说明 §3.4） |

- 后缀判定只看小写化后的文件后缀；后缀既非 `.jar` 也非 `.aar` 报错 BND-109。
- AAR 的 `/libs/*.jar`：第 0 阶段实测 0 个；第 1 阶段若遇到，**不自动纳入**（不递归读），记一条警告 `BND-191`（“包内嵌套 jar 未纳入绑定”，附条目名），由用户显式再声明。是否自动纳入为待拍板事项（见 P8）。
- AAR 的 `/jni/<abi>/*.so`：第 1 阶段不处理（不链入、不打包）；遇到记警告 `BND-192`。原生库的显式引入走 `@外部动态库`（设计 §1.2），不走 AAR 内嵌路径。

**1.2.3 多版本 JAR（Multi-Release）选择（N3）**

- 判定：`META-INF/MANIFEST.MF` 含 `Multi-Release: true`（大小写不敏感，值去空白后比较）。
- 选择规则（确定性，不猜）：对同一二进制类名，若 `META-INF/versions/<N>/<二进制名>.class` 存在，取满足 `N ≤ 8` 且 class major `≤ 52` 的最大 `N` 对应的版本化条目；若无满足条件的版本化条目，取根条目。`N > 8` 的版本化条目一律不取（其 class major 必然 > 52，取了也会被 §1.6 的过滤拒绝；不取是为了让错误信息指向“版本化条目被跳过”，而不是误导性的 major 报错）。
- 记录：绑定记录的 `mr_version` 字段记实际取用的 `N`（根条目记 0）；版本化条目与根条目内容不同是**合法**的（这是 MR JAR 的设计用途），不适用 §1.7 的重复类报错——重复类判定只在**不同包**之间做，同一包内的 MR 版本选择不算重复。
- 非 MR 包里出现 `META-INF/versions/` 条目：忽略，不报错（容错），但记警告 `BND-193`。

### 1.3 class 文件解析步骤

解析器按 JVMS 第 4 章逐段推进，任何一步结构非法即报错（BND-11x），不跳过、不修复、不猜默认值。解析产物为 §1.4 的绑定记录；解析器**不执行**字节码、不读 `Code` 属性的方法体（方法体是 DEX/原生后端的输入，不是绑定表的输入）。

**步骤 1：魔数与版本**

```cpp
struct ClassFileHead { uint32_t magic; uint16_t minor, major; };
ClassFileHead readHead(Reader& r);   // magic != 0xCAFEBABE → BND-101
                                     // major > 52 → BND-121（见 §1.6）；major < 45 → BND-122
```

- `minor` 不作限制（任意值接受并记录）；`major` 接受范围 45…52（45=JDK 1.0.2 … 52=Java 8，按 JVMS 表 4.1-A）。
- 注意：major 检查在读完常量池**之前**做还是之后做——定为**之前**：魔数对上后立即读 major，超限直接报错，不继续解析常量池（错误定位更准，也避免解析高版本 class 的新常量池 tag 时误报）。

**步骤 2：常量池（17 种 tag）**

常量池条目按 `constant_pool_count`（含第 0 项占位，索引从 1 起）逐项解码，建三张映射：`索引 → Utf8 字符串`、`索引 → 类名（二进制名）`、`索引 → (类, 名, 描述符)` 三元组。17 种 tag 的解码表（tag 值按 JVMS §4.4）：

| tag | 名 | 解码内容 | 占槽 |
|---|---|---|---|
| 1 | CONSTANT_Utf8 | `u2 length` + MUTF-8 字节（须按 MUTF-8 解码，非法序列报错 BND-112） | 1 |
| 3 | CONSTANT_Integer | `u4` | 1 |
| 4 | CONSTANT_Float | `u4`（按 IEEE 754 读，不参与绑定表，只校验长度） | 1 |
| 5 | CONSTANT_Long | `u4 high` + `u4 low` | **2** |
| 6 | CONSTANT_Double | `u4 high` + `u4 low` | **2** |
| 7 | CONSTANT_Class | `u2 name_index`（须指 Utf8） | 1 |
| 8 | CONSTANT_String | `u2 string_index`（须指 Utf8） | 1 |
| 9 | CONSTANT_Fieldref | `u2 class_index` + `u2 name_and_type_index` | 1 |
| 10 | CONSTANT_Methodref | 同上 | 1 |
| 11 | CONSTANT_InterfaceMethodref | 同上 | 1 |
| 12 | CONSTANT_NameAndType | `u2 name_index` + `u2 descriptor_index`（均须指 Utf8） | 1 |
| 15 | CONSTANT_MethodHandle | `u1 reference_kind`（须在 1…9 范围内）+ `u2 reference_index` | 1 |
| 16 | CONSTANT_MethodType | `u2 descriptor_index`（须指 Utf8） | 1 |
| 17 | CONSTANT_Dynamic | `u2 bootstrap_method_attr_index` + `u2 name_and_type_index` | 1 |
| 18 | CONSTANT_InvokeDynamic | 同上 | 1 |
| 19 | CONSTANT_Module | `u2 name_index` | 1 |
| 20 | CONSTANT_Package | `u2 name_index` | 1 |

- `long`/`double` 占两个槽位：第二槽为保留槽，**不得被任何索引引用**；解析时跳过第二槽；若后续条目引用了保留槽索引，报错 BND-113。
- 索引越界、tag 值不在上表（2、13、14 及其他）、`name_index` 指向非 Utf8 项，一律报错 BND-111（附常量池索引与 tag 值）。
- **只解码、不求值**：`Integer`/`Float`/`Long`/`Double`/`String` 常量只校验结构长度，不把值写进绑定表（绑定表只需要 `ConstantValue` 属性里的字段初值，见步骤 5；常量池里的字面量本身不进绑定表）。

**步骤 3：类级信息**

- `access_flags`（u2）、`this_class`（须指 Class 项）→ 二进制类名、`super_class`（`0` 表无父类，即 `java/lang/Object` 本身；非 0 须指 Class 项）、`interfaces[]`（每个须指 Class 项）。
- 类名校验：二进制名须符合 JVMS §4.2.1 的 `BinaryName` 形态（`/` 分隔、无空段、无 `.class` 后缀）；非法报错 BND-114。
- 接口数、字段数、方法数、属性数均为 u2 计数；计数与实际字节数对不上（提前 EOF 或剩余字节超长）报错 BND-115。

**步骤 4：字段与方法**

```cpp
// 每字段：access_flags, name_index, descriptor_index, attributes[]
// 每方法：access_flags, name_index, descriptor_index, attributes[]
// name/descriptor 均须指 Utf8；描述符按步骤 6 解析；解析失败报错 BND-116（附成员名与描述符原文）
```

- 同一类内**同名同描述符**的字段/方法不得重复出现（JVMS §4.5/§4.6）；重复报错 BND-117（附成员名与描述符）。注意：同名不同描述符是合法重载（见 §1.7），不报错。
- `<init>` 与 `<clinit>` 按名识别：`<init>` 记 `is_constructor=true`；`<clinit>` 记 `is_static_init=true`；两者不进入结绳侧的可调用方法表（结绳无构造器，F3=A；`<clinit>` 由运行时触发，不由结绳代码调用）。

**步骤 5：属性抽取（只读绑定需要的属性，其余跳过）**

| 属性名 | 位置 | 抽取内容 | 缺失时 |
|---|---|---|---|
| `ConstantValue` | 字段 | `constantvalue_index` → 常量值（按字段描述符定类型：整数族/浮点/`String`；`long`/`double` 同理） | 无初值（记 `has_constant_value=false`） |
| `Signature` | 类/字段/方法 | 泛型签名字符串原文（按 JVMS §4.7.9.1 文法做**形态校验**：括号配对、类型变量引用存在；不展开泛型） | 记空（非泛型成员） |
| `InnerClasses` | 类 | 每项 `inner_class_info_index` / `outer_class_info_index` / `inner_name_index` / `inner_access_flags`；`inner_name_index==0` 表匿名类（简单名记空） | 无嵌套信息（顶层类） |
| `Exceptions` | 方法 | `checked` 异常类名列表（只记录，不作 throws 检查——语言无异常机制） | 记空 |
| `SourceFile` | 类 | 源文件名（只记录，供诊断与行号映射参考） | 记空 |
| `Deprecated` / `RuntimeVisibleAnnotations` 等 | 各处 | **跳过**（只跳过长度，不解析内容）；运行期必需的注解（如 `@JavascriptInterface`）由第 2 阶段 DEX 载体类生成时再处理，第 1 阶段不读注解 | — |
| `Code` | 方法 | **跳过**（只按 `attribute_length` 跳过，不解析字节码） | — |

- `Signature` 擦除一致性校验（设计 §4.1 第 5 步）：`Signature` 擦除后的描述符须与 `descriptor` 一致；不一致报错 BND-118（附成员名、描述符、Signature 原文）。校验方法：按 JVMS §4.7.9.1 文法解析 Signature 后取擦除形，与描述符逐字符比较。
- 未知属性名：按 `attribute_length` 跳过，不报错（前向兼容：高版本 class 的新属性不致命）。
- 属性长度越界（`attribute_length` 超出剩余字节）报错 BND-119。

**步骤 6：描述符解析（JVMS §4.3.2 字段 / §4.3.3 方法）**

```cpp
// 字段描述符：FieldType := BaseType | ObjectType | ArrayType
//   BaseType := B | C | D | F | I | J | S | Z
//   ObjectType := L <BinaryName> ;
//   ArrayType := [ FieldType          （维度上限 255，按 DEX 限制先行收紧）
// 方法描述符：( {ParameterDescriptor} ) ReturnDescriptor
//   ParameterDescriptor := FieldType
//   ReturnDescriptor := FieldType | V
```

- 解析产物为 `TypeRef` 树（`kind: void|boolean|byte|char|short|int|long|float|double|object|array`，`object` 带二进制名，`array` 带元素类型与维度）。
- 非法描述符（未知字母、缺 `;`、括号不配对、方法参数含 `V`、返回类型缺失）报错 BND-116（附描述符原文）。
- **类型映射**：描述符字母表与 DEX 类型描述符是同一字母表（设计 §4.1 第 6 步），故 `TypeRef` 同时服务原生后端（JNI 签名）与第 2 阶段 DEX 后端；第 1 阶段的映射表只做“描述符 → TypeRef”，不做“Java 类型 → 结绳类型”的语义映射（后者是语义分析的职责，见 §1.4.3）。

**步骤 7：收尾校验**

- 解析完最后一个属性后，文件须**恰好**结束；剩余字节 > 0 报错 BND-115（“class 文件尾部有多余字节”）；提前 EOF 在任何一步都报 BND-115（附已读偏移）。
- 校验通过后生成绑定记录（§1.4），并记 `sha256`（class 文件原始字节的 SHA-256，供 §1.7 去重用）与 `class_major`/`class_minor`。

### 1.4 绑定信息表结构

每类一条记录；表以“二进制类名 → 记录”为主索引，另建“方法 (名, 描述符) 双键索引”（§1.7）与“中文名 → 记录”反向索引（中文名由 `.d.t` 填，见 §2.4）。

```cpp
struct SourceRef {
    std::string packagePath;   // 依赖包的工程相对路径，如 "libs/appcompat.aar"
    std::string entryPath;     // 包内条目路径，如 "classes.jar" 内 "androidx/core/app/ActivityCompat.class"
                               // jar 包时直接是 "androidx/....class"；aar 包时记 "classes.jar!androidx/....class"
    std::string sha256;        // class 文件原始字节 SHA-256（十六进制小写）
    uint16_t major, minor;     // class 文件版本
    uint16_t mrVersion = 0;    // 多版本 JAR 取用的 N；根条目记 0（N3）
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
    // 注意（N28）：不从 LocalVariableTable 读参数名；方法身份只由 (名, 描述符) 决定。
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
    std::vector<SourceRef> sources;  // 逐字节相同的重复类去重后，全部来源记在这里（N2）
    std::string sourceFile;          // SourceFile 属性，无则空
};

struct BindingTable {
    // 主索引：二进制类名 → 记录下标
    std::unordered_map<std::string, size_t> byBinaryName;
    std::vector<ClassRecord> classes;
    // 方法双键索引：(类名, 方法名, 描述符) → (记录下标, 方法下标)
    std::unordered_map<std::string, std::pair<size_t, size_t>> byMethodKey;
    // 中文名反向索引：中文类名 → 记录下标；中文成员名 → (记录下标, 成员下标)
    // 由 dt_validator 在校验通过后填入（§2.4）；无 .d.t 声明的类型不在此索引中。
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

**1.4.1 序列化形态（供跨 TU 共享与增量缓存复用）**

- 绑定表以内容哈希为缓存键：键 = 全部依赖包的 `(包路径, 包文件 SHA-256, 不打包标志, 排除表)` 列表的哈希 + 编译器版本号 + `maxClassMajor`；键命中即复用上次的序列化表，不重读 class 文件（复用设计 §2.4 第 6 条“内容哈希为准、存疑即重编”的缓存哲学）。
- 序列化格式为编译器内部二进制 blob（只读快照，不作跨版本兼容承诺；版本号变化即失效重建）。第 1 阶段只定“有缓存、键如上、失效即重建”三条，不定 blob 的字节格式（格式由实现组在模块内定，须写进模块注释）。

**1.4.2 过滤规则（§1.3 步骤 4–5 的汇总）**

| 规则 | 动作 | 依据 |
|---|---|---|
| `ACC_SYNTHETIC` / `ACC_BRIDGE` 成员 | 丢弃，不进表 | 设计 §4.1 第 7 步 |
| `private` 成员 | 默认丢弃；**只留 `.d.t` 点名的**（`.d.t` 声明了该成员才保留——保留动作在 `dt_validator` 校验时触发，见 §2.3） | 设计 §4.1 第 7 步 |
| `major > 52` 的 class | 报错 BND-121，不静默跳过 | 第 0 阶段结论 |
| `major < 45` 的 class | 报错 BND-122（“class 版本过低，不支持”） | JVMS 表 4.1-A 下限 |
| 同一类内同名同描述符重复 | 报错 BND-117 | JVMS §4.5/§4.6 |

**1.4.3 绑定表不做的事（与语义分析的分界）**

- 不做“Java 类型 → 结绳类型”的语义映射（如 `java.lang.String` 对应结绳的 `文本`）：映射规则由语义分析组定义，绑定表只提供 `TypeRef`（描述符级事实）。
- 不做重载决议：绑定表只提供“按名取全部候选”（`findMethodsByName`），决议（按实参类型选最匹配）由语义分析做；决议歧义报错的位置也在语义分析。
- 不做可见性检查：绑定表记录 `accessFlags`，调用点是否可见（`private`/`protected`/包私有）由语义分析按调用点所在包判定。

### 1.5 多版本 JAR 选择（已在 §1.2.3 定稿，此处只补查询侧）

- 查询时调用方看不到 MR 选择过程：`findClass` 返回的是已选版本的那条记录；`mrVersion` 只在诊断与 `--verbose` 行里出现（“类 X 取自 META-INF/versions/8/…”）。
- 同一包内既有根条目又有版本化条目、且版本化条目因 major 超限被跳过时，记警告 `BND-194`（“版本化条目 major 超限，已回退根条目”），不报错（根条目可用即不阻塞构建）。

### 1.6 版本过滤表（第 0 阶段结论的落地）

| class major | Java 版本 | 第 1 阶段动作 |
|---:|---|---|
| < 45 | 早于 JDK 1.0.2 | 报错 BND-122 |
| 45…52 | JDK 1.0.2 … Java 8 | 接受 |
| > 52 | Java 9+ | 报错 BND-121（附包路径、条目路径、major 值） |

- 过滤表**只按 major 数值设限，不按 API 级别设限**（class major ↔ Android API 级别的官方对照表仍未核实，见 P11；第 0 阶段结论亦然）。
- 将来引入 major 53+ 的包：须先重跑第 0 阶段 P0-2 探针再上调阈值；上调阈值是改 `BindingOptions.maxClassMajor` 一行 + 更新本节表格 + 重跑全部绑定套件，不改解析逻辑。
- 阈值不设命令行开关（`--max-class-major` 不提供）：过滤表是编译器版本的一部分，不是用户可调参数；用户拿到 BND-121 时的修复路径是换包（用 major ≤ 52 的版本），不是调阈值。

### 1.7 重复类处理（N2）

判定在**包间**进行（同一包内的 MR 版本选择见 §1.2.3，不算重复）：

```cpp
// 伪流程（设计草案）：
//   key = 二进制类名
//   若 key 未见过：建记录，sources = [当前来源]
//   若 key 见过：
//     若当前 class 字节 SHA-256 == 已存记录任一来源的 SHA-256：
//         去重：sources 追加当前来源（N2：全部来源都保留在记录里，供诊断与 --verbose 追溯）
//     否则：报错 BND-131，指明两个来源（包路径 + 条目路径 + SHA-256 前 16 位）与类名
//           报错文案须同时列出“已存来源”与“冲突来源”，不只列一个。
```

- 逐字节相同的判定标准是**整个 class 文件字节的 SHA-256**，不是“字段/方法集合相同”——后者会把“同名同签名但实现不同”的类误判为相同（方法体不同即不同，绑定表虽不存方法体，但字节哈希能捕捉它）。
- 报错后继续扫描其余包（把全部重复类冲突一次报全），但 `loadBindings` 整体仍失败。
- 显式排除（N4，见 §1.8）是重复类的唯一合法解法：用户在 `@外部依赖库` 里写 `排除=…` 排除掉其中一方的类，被排除的类不参与建表、不参与重复判定。

### 1.8 方法重载：按“名 + 描述符”双键登记

- 绑定表内方法键为 `(类名, 方法名, 描述符)` 三元组；同一类内同名不同描述符的方法共存，各占一条记录（设计 §4.3）。
- 查询分两档：`findMethod(类, 名, 描述符)` 精确命中（供 `.d.t` 校验与已知签名的调用点）；`findMethodsByName(类, 名)` 返回全部重载候选（供语义分析的重载决议；决议规则与歧义报错由语义分析组定，见 §1.4.3）。
- 诊断要求：重载决议歧义时，语义分析的报错须列出全部候选方法的描述符（绑定表提供候选列表，文案由语义分析组写）。
- `<init>` 同样按双键登记（多个构造器共存是合法的），但不进入结绳侧可调用表（F3=A，无构造器调用；`<init>` 只在原生后端分配对象后由运行时按字段初始化序列调用，见设计 §2.2 HIR 的 `创建` 降法）。

### 1.9 `@外部依赖库` 语义（定稿）

形态（沿用设计 §4.5，补全路径与目录规则）：

```
@外部依赖库("libs/appcompat.aar")                          // 参与编译与打包
@外部依赖库("libs/compile-only.aar", 不打包=真)            // 仅编译期依赖
@外部依赖库("libs/mixed.aar", 不打包=真, 排除="com.example.Foo, com.example.Bar")  // N4
@外部依赖库("libs/")                                       // 目录形态：取目录下全部 .aar/.jar
```

| 规则 | 内容 |
|---|---|
| 路径基准 | 以声明所在的 `.t` 文件目录为基准；建议相对路径 + `/` 分隔；绝对路径允许（但工程内建议不用，跨机器构建会失效） |
| 目录形态 | 路径指向目录时，取目录下**直接子项**的全部 `.aar`/`.jar`（不递归子目录）；按文件名字典序排序后依次读入（保证确定性）；目录为空报错 BND-141（“依赖目录为空”） |
| 路径不存在 | 报错 BND-142（附声明位置与解析后的绝对路径） |
| 参与打包（默认） | 类绑定可见；第 2 阶段起，其 `classes.jar` 的类可进 DEX、资源可进 APK（第 1 阶段无 DEX/资源打包，只记标志位供第 2 阶段用） |
| `不打包=真` | 类绑定可见（语义分析可查）；打包时不含其 `classes.jar` 与资源；**运行时触达即链接期报错**：原生后端在链接集里不含该依赖的符号，链接失败即报错（PKG-431，附类名与来源包），不在运行时才炸；第 1 阶段的链接集由原生后端组维护，D 组只提供“该类来自不打包依赖”的标记（`ClassRecord` 的来源包携带 `packaged=false`） |
| `排除=…`（N4） | 逗号分隔的二进制类名列表（`/` 分隔，如 `com/example/Foo`；也接受 `.` 分隔，解析时统一转 `/`）；被排除的类不读入绑定表、不参与重复判定；排除名在包内不存在时记警告 `BND-195`（“排除的类不存在”，附类名），不报错；`排除` 与 `不打包=真` 可叠加（先排除、再按不打包处理剩余类） |
| 依赖传递 | 一期只支持扁平声明：所有依赖须在工程里显式列出；AAR 自身的传递依赖（POM）一期不解析（设计 §4.3） |
| 重复声明 | 同一包路径被声明两次：若两次的 `不打包`/`排除` 完全一致，去重（记警告 `BND-196`）；不一致报错 BND-143（“同一依赖声明冲突”，附两次声明位置） |
| 声明位置 | `@外部依赖库` 只允许出现在文件顶层（类外）；类内出现报错 DT-231（由语义分析在收集声明时报，D 组定错误码与文案） |

### 1.10 绑定读取器的自测点（供 §7 套件引用）

- 最小合法 class（空类、无字段无方法）解析通过；含 `long`/`double` 常量（占两槽）的 class 解析后常量池索引不错位（回归用例：后随条目的索引须与 javap 式人工核对一致——人工核对只核对索引号，不贴 class 字节）。
- major 51/52 接受、53 报错 BND-121；非法 magic 报错 BND-101；截断文件报错 BND-115。
- 同一类在两包中逐字节相同 → 去重且 `sources` 记两条；内容不同 → BND-131 指明两来源。
- MR JAR：取最大 `N ≤ 8` 的版本化条目；`N=9` 条目被跳过且有警告 BND-194。
- R.txt 15,114 行规模的读表性能基线：单次读表（含正则全行校验）< 50 ms（主机实测，见 §7.4）。

---

## §2 `.d.t` 校验细化

### 2.1 总原则：`.d.t` 只声明、不生成；中文名唯一来源；逐项校验

- `.d.t` 文件是**人写的绑定声明**：只含声明、类型信息、`@输出名` 映射与平台注解；方法体写作 `= ...`（沿用 tiec 的形态，见设计 §4.2）；类头带 `@禁止输出`（只提供声明，不由编译器生成实现）与 `@输出名("原生名")`；静态成员带 `@静态`。
- **中文名的唯一来源**：class 文件里没有中文名；没有 `.d.t` 声明的 Java 类型，结绳代码里只能用全限定名引用，不能用中文短名（设计 §4.2）。
- **逐项校验**：`.d.t` 里声明的每个类、每个方法、每个字段，编译器都在绑定信息表里按“类名 + 方法名 + 描述符”核对；签名对不上即**编译期报错**（DT-21x），不在运行时才炸。
- `.d.t` 文件本身由前端解析（与普通 `.t` 同一解析器，`.d.t` 后缀只作“声明文件”标记）；校验在语义分析的登记遍之后、检查遍之前进行（顺序：绑定表建好 → `.d.t` 登记中文名 → 逐项校验 → 校验通过后中文名反向索引才生效；校验失败的中文名**不进入**反向索引，避免错误级联）。

### 2.2 校验规则（逐项）

| # | 校验项 | 规则 | 失败 |
|---|---|---|---|
| R1 | 类存在 | `.d.t` 类声明的 `@指代类("二进制名")` 或 `@TiecodeClass("结绳类名")` 所指的 Java 类须在绑定表里存在（二进制名按 `/` 分隔；`.` 分隔亦接受，解析时统一转 `/`） | DT-201（附 `.d.t` 位置与二进制名） |
| R2 | 方法签名 | 声明的每个方法：名 + 参数类型列表 + 返回类型须与绑定表里同一类的某方法**逐项相等**（参数类型按描述符比较，泛型擦除后比较；`Signature` 泛型形不参与比较） | DT-211（附期望签名与绑定表里最接近的候选——“最接近”指定为同名方法中参数个数相同的那个；无同名方法时附“该类无此名方法”） |
| R3 | 字段签名 | 声明的每个字段：名 + 字段类型须与绑定表里同一类的某字段相等 | DT-212（附期望类型与实际类型） |
| R4 | 静态性一致 | `.d.t` 声明 `@静态` 的成员，绑定表里须为 `static`；未声明 `@静态` 的成员，绑定表里须为非 `static`；不一致即错（不静默改） | DT-213 |
| R5 | 构造器禁声明 | `.d.t` 不得声明构造器（F3=A，无构造器）；出现名为 `创建` 或 `<init>` 的方法声明报错 | DT-214 |
| R6 | 中文名唯一（N6） | 同一包内，同一中文类名只能指一个 Java 类；同一类内，同一中文成员名只能指一个 (名, 描述符)；冲突即错，不取第一个 | DT-215（附两次声明位置） |
| R7 | 中文名形态 | 中文类名/成员名须为合法标识符（CJK 字母/下划线开头，后接 CJK 字母/数字/下划线）；含 ASCII 标点、空格、空串报错 | DT-216 |
| R8 | 重复声明 | 同一 `.d.t` 内或跨 `.d.t` 文件重复声明同一 Java 成员（同一 (类, 名, 描述符)）：声明内容完全一致时去重（警告 DT-291）；不一致时报错 | DT-217 |
| R9 | 未声明的 Java 类型 | 结绳代码引用了绑定表里存在、但无 `.d.t` 声明的 Java 类型：允许用全限定名引用（不报错），中文短名引用报错（由语义分析报“未声明的中文名”，错误码 DT-218） | DT-218 |
| R10 | 私有成员 | `.d.t` 声明了 `private` 成员：校验通过后该成员**保留**进绑定表（见 §1.4.2 的保留规则）；声明了 `private` 但绑定表里不存在该成员，仍按 R2/R3 报 DT-211/DT-212（不因私有而放宽） | — |

**2.2.1 签名比较的细节**

- 参数类型比较在**描述符层**做：`.d.t` 声明里写的是结绳类型名（如 `文本`、`整数`），校验时先经“结绳类型 → 描述符”的映射表换算（映射表由语义分析组提供，D 组只规定比较发生在换算后的描述符上）；换算失败（未知类型名）由语义分析先报错，校验不继续。
- `void` 返回：`.d.t` 方法无返回类型声明时，期望返回描述符为 `V`；绑定表里返回非 `V` 即 DT-211。
- 可变参数（`varargs`）：`.d.t` 声明的最后一个参数若为数组类型且绑定表里方法带 `ACC_VARARGS`，按“数组形”比较（不展开为变长）；`.d.t` 不得用变长写法声明 varargs 方法（写法待定，见 P5）。
- 泛型：只比较擦除后描述符；`Signature` 泛型形不一致不报错（JVMS 本身不要求 Signature 与描述符之外的任何东西一致；设计 §4.1 第 5 步的擦除一致性校验只在 class 解析时做一次，不在 `.d.t` 校验时重复做）。

### 2.3 标记的校验点

| 标记 | 出现位置 | 校验点 |
|---|---|---|
| `@指代类("二进制名")` | 类头 | R1：二进制名须在绑定表里存在；与 `@TiecodeClass` 二选一，不可同现（同现报错 DT-221） |
| `@TiecodeClass("结绳类名")` | 类头 | 结绳类名即中文名（R6/R7）；须同时有 `@输出名` 或 `@TiecodeAlias` 给出原生完整类名，否则无法定位 Java 类，报错 DT-222 |
| `@TiecodeAlias("原生完整类名")` | 类头 | 原生完整类名须在绑定表里存在（同 R1）；与 `@指代类` 指向同一类时须一致，不一致报错 DT-223 |
| `@导入Java("二进制名")` | 文件顶层 | 引入的 Java 类型须在绑定表里存在（不存在报错 DT-224）；引入后该类型进入当前文件作用域（短名可用全限定名的最后一段；与已有符号重名即歧义报错，由语义分析报） |
| `@TiecodeMethod("方法签名")` | 方法声明 | 签名串格式见 N5（下）；解析失败报错 DT-225；解析成功后按 R2 校验 |
| `@TiecodeGetter` / `@TiecodeSetter` | 属性读/写声明 | 须对应绑定表里的一个方法：Getter 对应无参、返回非 `V` 的方法；Setter 对应单参、返回 `V` 的方法；对应不上报错 DT-226 |
| `@TiecodeDeclareEvent("事件名")` | 事件声明 | 事件名须为合法标识符；同一类内事件名不得重复（重复报错 DT-227）；事件所指的平台回调方法（如 `onClick`）是否存在**不校验**（事件是结绳侧概念，不要求绑定表里有同名 Java 方法） |
| `@输出名("原生名")` | 类/成员头 | 原生名须与绑定表里的名一致（类：二进制名最后一段；成员：方法/字段名）；不一致报错 DT-228 |
| `@禁止输出` | 类头 | 只作标记：该类不生成类定义（IR 里只以绑定引用出现）；无校验点，但与 `@强制输出` 同现报错 DT-229 |
| `@强制输出` | 类/成员头 | 只作标记（防裁剪）；无校验点 |
| `@静态` / `@隐藏` / `@禁止创建对象` | 成员/类头 | `@静态` 按 R4 校验；`@隐藏` 校验点：被隐藏的成员不得再被结绳代码引用（引用即报错，由语义分析报，错误码 DT-230）；`@禁止创建对象` 与 `创建` 调用同现由语义分析报（错误码 DT-232） |

**N5：`@TiecodeMethod` 签名串格式（本次新定）**：签名串形态为 `方法名(参数类型, …): 返回类型`，其中类型用 Java 二进制名（`/` 或 `.` 分隔均可）或基本类型字母（`B C D F I J S Z V`，`V` 只许作返回类型）；参数为空写作 `方法名(): 返回类型`；字符串须能完整解析，多余字符、缺括号、未知类型字母均报 DT-225。示例形态（自写形状，非 `.t` 原文）：`@TiecodeMethod("setTitle(java/lang/CharSequence): void")`。该格式只用于 `.d.t` 里的标记值，不进入结绳语言本身。

### 2.4 中文名反向索引的填入时机

- 校验全部通过后，`dt_validator` 把（中文类名 → 记录下标）与（中文成员名 → (记录下标, 成员下标)）写入 `BindingTable.byChineseClassName` / `byChineseMemberName`（见 §1.4）。
- 任一校验失败：该文件全部中文名不入索引；其他校验通过的文件的中文名正常入索引（按文件隔离，避免一个坏文件拖垮全部绑定）。
- 中文名解析顺序（语义分析侧）：同文件中文名 → 同包中文名 → 显式导入 → 全限定名（与设计 §1.3 的顺序一致；歧义报错）。

### 2.5 `.d.t` 生成工具：只定输入输出，不设计实现（N7 的补充）

- **定位**：独立的辅助工具，不属于编译器本体；不参与 `tiecc build` 流程；由用户或标准库维护者显式调用。
- **输入**：(a) 一个或多个 jar/aar 包路径；(b) 可选的人工映射表（文件格式待定，见 P6）：Java 二进制名 → 中文名的映射行；无映射表时，工具只生成“无中文名”的声明骨架（类名/成员名用 Java 名原文占位，并标记 `TODO-中文名` 注释行）。
- **输出**：一个或多个 `.d.t` 声明文件：每类一个文件或每包一个文件（由调用参数定，见 P6）；内容只含声明、类型信息、`@输出名` 映射与平台注解；方法体一律写作 `= ...`；类头带 `@禁止输出`；静态成员带 `@静态`；不生成任何实现代码、不生成任何方法体逻辑。
- **输出保证**：工具输出的 `.d.t` 须能通过 §2.2 的全部校验（工具自带“生成后自校验”一步：调 `dt_validator` 对刚生成的 `.d.t` 跑一遍校验，不过即报错不写盘）。
- **实现不定**：工具的内部实现（语言、解析方式、映射表格式细节）不在本草稿设计，见 P6。

---

## §3 R.txt 读表与资源

### 3.1 R.txt 读表（第 1 阶段做完）

- **格式**（第 0 阶段已证实，可直接按此实现，不必再留“格式未定”分支）：每行四列 `int` 或 `int[]`、资源类型、资源名、值；整行匹配正则 `^(int(?:\[\])?) (\w+) (\w+) (.+)$`（Chromium 正则补行首 `^`，第 0 阶段在 15,114 行上符合率 100%）。
- **读表步骤**：
  1. 按行读（UTF-8；BOM 若存在则跳过首行 BOM；`\r\n` 与 `\n` 均接受，行尾空白不计）。
  2. 每行须完整匹配正则；**任一行不匹配即报错**（BND-151，附包路径与行号），不猜、不跳过该行。
  3. 值列解析：`int` 行的值须为单个 `0x[0-9a-fA-F]+`；`int[]` 行的值须为 `{ 0x…, 0x…, … }` 形态（花括号内逗号分隔的十六进制数，允许空数组 `{}`）；格式不符报错 BND-152。
  4. 资源类型与资源名须为 `\w+`（正则已保证）；类型名不在已知列表（`anim`/`attr`/`color`/`dimen`/`drawable`/`id`/`layout`/`string`/`style`/`styleable` 等）时**不报错**（类型集合开放扩展），只记录。
- **读表产物**：

```cpp
struct ResourceEntry {
    std::string kind;        // "int" 或 "int[]"
    std::string type;        // 如 "string"、"layout"
    std::string name;        // 如 "app_name"
    std::vector<uint32_t> values; // int 行含 1 个值；int[] 行含 N 个值
    std::string sourceAar;   // 来源 AAR 包路径
};
struct RTable {
    // 键：(type, name)；值：全部来源的条目（去重与胜出在 resource_table 里做，见 §3.2）
    std::vector<ResourceEntry> entries;
    const ResourceEntry* find(const std::string& type, const std::string& name) const;
};
```

- **性能基线**：15,114 行规模的单包读表（含正则全行校验）< 50 ms（主机实测，见 §7.4）；48 包全量读表 < 500 ms。超基线即记性能回归（不阻塞构建，但须在构建小结里标出，见 §5.4）。

### 3.2 资源 ID 分配：第 1 阶段做到哪一步（N9）

| 步骤 | 第 1 阶段 | 说明 |
|---|---|---|
| 读表（§3.1） | 做 | 全部 AAR 的 R.txt 都读，格式全行校验 |
| 跨 AAR 去重 | 做（表层级） | 同一 `(type, name)` 在多个 AAR 出现时，按“app 优先、依赖列表靠前者优先”的规则（设计 §4.4，官方文档确认）定胜出者；**胜出者与落选者都记录**在资源表里（落选者进 `losers` 列表，供诊断与 `--verbose` 追溯）；冲突本身不报错 |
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

### 3.3 AAR 清单合并：第 1 阶段做到哪一步（N10）

- **做**：解析每个 AAR 的 `/AndroidManifest.xml`（二进制 XML，只读到能取 `package`、`uses-sdk/minSdkVersion`、`uses-permission` 三类节点为止的最小解析；完整 AXML 解析器见 §4.3，复用同一模块），做两件事：(a) `minSdkVersion` 检查：库的 `minSdkVersion` 不得高于 app 的 `minSdkVersion`（官方文档确认），高于即报错 MFT-331（附库包路径与两值）；(b) `uses-permission` 合并：库声明的权限并入 Manifest 声明表（权限集合并，去重；与源码级 `@附加权限` 冲突时不报错，源码级优先——同一权限出现两次只记一次）。
- **不做**：组件合并（activity/service/receiver/provider）、`uses-feature` 合并、`<application>` 属性合并、`<queries>` 合并——全部随第 2 阶段载体类落地时一起做（组件声明须等载体类模板，见设计 §6.2 第 3 层）。
- AAR 清单的 `targetSdkVersion`：第 1 阶段**忽略**（app 配置为准）；AAR 清单缺 `package` 属性时记警告 MFT-391，不阻塞。

### 3.4 AAR `/res/`：第 1 阶段不读、不复制（N29）

- 第 1 阶段不读 AAR 的 `/res/`、不将其复制进 APK；理由：没有资源编译（§0.2 第 3 项），复制过去的 XML 资源是源码形态 XML，不是二进制 XML，ART/系统读不到；复制等于制造“看起来有、实际不可用”的资源。
- 相应地，第 1 阶段的资源表（§3.2）只含 R.txt 条目，不含 `res/` 内容；第 3 阶段资源管线落地时再把 `res/` 纳入（读表 → 编译 → 打包 → 重编号，一次做全）。
- 若用户代码在第 1 阶段引用了资源（如 `R.string.app_name` 形态的访问）：语义分析报“第 1 阶段不支持资源引用”（错误码由语义分析组定，D 组只定：资源引用在第 1 阶段是编译期错误，不是警告）。

---

## §4 Manifest 泛化细化

### 4.1 声明表三层（设计 §6.2 的落地）

声明表是 Manifest 生成的唯一输入；三层按优先级从高到低合并（高优先级胜出；同层内重复声明去重，不报错；跨层冲突时高优先级覆盖低优先级，并记一条 `--verbose` 可见的覆盖记录）。

```cpp
struct ManifestDecl {
    // 第 1 层：源码级声明（@附加权限 / @附加清单），由语义分析收集
    std::vector<std::string> sourcePermissions;   // @附加权限("权限名") 的原始串
    std::vector<ManifestFragment> sourceFragments; // @附加清单 的结构化节点（§4.2）
    // 第 2 层：能力声明（能力名 → 声明清单的开放映射表）
    std::vector<std::string> capabilities;        // tiecc --capability / 工程配置列出的能力名
    // 第 3 层：组件声明（编译器自动生成）
    std::vector<ComponentDecl> autoComponents;    // 第 1 阶段：只有主 Activity（见 §4.3）
                                                  // 第 2 阶段起：+ 载体类对应的组件
    // 合并结果（由 manifest_table 算出，供 axml 消费）
    std::set<std::string> permissions;   // 合并后的权限集合
    std::vector<QueryDecl> queries;      // 合并后的 queries（第 1 阶段只来自能力表）
    std::string minSdk = "26", targetSdk = "35"; // 工程配置（Q4）；AAR 的 minSdk 只作检查（§3.3）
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

**能力表（N11）**：第 1 阶段的能力名 → 声明清单映射表开放扩展（新增能力只加表行，不改代码）；初始 seeded 四项与 Aster 的 4 个固定 tick（`notify`/`wifi-scan`/`tts`/`webview`）**声明内容等价**（权限与 queries 逐项照搬 Aster `ManifestCaps` 的已有映射，只换承载结构）；能力名未知时报错 CLI-011（附已知能力名列表）。能力表以数据文件形态存放（`src/manifest/capabilities.def`，每行 `能力名 = 权限…; queries…`，格式由实现组定，须写进模块注释），不硬编码在 C++ 里。

**合并规则**：

1. 权限：三层全部并入集合，去重；`@附加权限` 的权限名须为合法 Android 权限形态（`[a-zA-Z][a-zA-Z0-9_]*(\.[a-zA-Z][a-zA-Z0-9_]*)+`，如 `android.permission.CAMERA`；自定义权限亦须含至少一个 `.`）；非法形态在语义分析收集时即报错 MFT-301。
2. 组件：第 1 阶段只有主 Activity（§4.3）；第 2 阶段起载体类组件由事件组提供、经同一张表合并。
3. `minSdk`/`targetSdk`：只取工程配置（见 N14 的 `tie.proj`）；`@附加清单` 里写 `uses-sdk` 节点**不允许**（见 §4.2 的节点白名单，`uses-sdk` 不在白名单内，出现即报错 MFT-302）。

### 4.2 `@附加清单` 片段语义分析期结构化校验

`@附加清单("内容", 节点="…")` 的片段在**语义分析期**解析为结构化节点，不是原样透传字符串（设计 §1.2）；校验失败即编译期报错。

**4.2.1 片段解析**

- `内容` 须为单个 XML 元素（可含子元素与属性）；多根元素、空串、非 XML 文本报错 MFT-303（附片段原文前 80 字符）。
- `节点` 参数指定挂接位置，取值只许：`manifest`（根节点下）、`application`（`<application>` 下）、`activity`（主 Activity 下）、`queries`（`<queries>` 下）；其他值报错 MFT-304。`节点` 省略时默认 `application`（与 tiec 的默认行为一致——默认挂接点为 application；若 tiec 默认不同，以 tiec 公开文档为准，见 P7）。
- `${参数名}` 替换（N27）：只允许常量参数——参数须为同一文件内 `常量` 声明的字符串常量，或工程配置（`tie.proj` `[android]` 节）的字符串值；替换在 Manifest 生成期做；参数未定义、或值不是字符串常量，报错 MFT-305；`${…}` 内出现表达式、函数调用一律报错（只许裸参数名）。

**4.2.2 节点白名单（节点名 × 挂接位置）**

| 节点名 | 允许的挂接位置 | 说明 |
|---|---|---|
| `uses-permission` | `manifest` | 须带 `android:name` 属性；缺属性报错 MFT-306 |
| `uses-feature` | `manifest` | 须带 `android:name` 或 `android:glEsVersion` |
| `permission` | `manifest` | 自定义权限声明 |
| `queries` | `manifest` | 其子元素只许 `package` / `intent` / `provider` |
| `activity` | `application` | 须带 `android:name`；第 1 阶段只许声明主 Activity 之外的 activity（主 Activity 由编译器生成，重复声明主 Activity 报错 MFT-307） |
| `service` / `receiver` / `provider` | `application` | 须带 `android:name`；第 1 阶段声明的组件若指向不存在的类（不在绑定表与本工程类表中），**警告** MFT-392（第 2 阶段起改为报错，见 §4.4） |
| `meta-data` | `application` / `activity` | 须带 `android:name` 与 `android:value`（或 `android:resource`，第 1 阶段 `android:resource` 报错 MFT-308——资源引用第 1 阶段不支持，见 §3.4） |
| `intent-filter` | `activity` / `service` / `receiver` | 子元素只许 `action` / `category` / `data` |
| `uses-library` | `application` | 须带 `android:name` |
| `uses-sdk` | —（任何位置都不许） | 见 §4.1 第 3 条；出现即 MFT-302 |

- 白名单外的节点名报错 MFT-301（附节点名与挂接位置、以及该位置允许的节点名列表）。
- 属性名校验：属性须带 `android:` 前缀或为无前缀的已知属性（如 `name` 在 `uses-permission` 里不许，必须是 `android:name`）；未知属性名记警告 MFT-393（不阻塞，防新属性误杀），但属性值含 `${…}` 时仍按 §4.2.1 校验。
- 片段之间冲突（如两个片段声明了同一 `android:name` 的 activity）：后者覆盖前者，记警告 MFT-394（附两次声明位置）；不报错（源码级声明以最后一次为准，与 tiec 的“后写覆盖”习惯一致）。

### 4.3 AXML 生成形态

AXML 生成器输入 `ManifestDecl`（合并后），输出二进制 XML 字节；复用 Aster 的自研 Builder 形态（`AXML::nativeActivity` 结构：manifest → uses-sdk → uses-permission/queries → application → activity → meta-data + intent-filter），不引入 aapt/aapt2。

**4.3.1 生成的节点骨架（第 1 阶段）**

```
<manifest package=<工程包名> android:versionCode=<n> android:versionName=<串>>
  <uses-sdk android:minSdkVersion="26" android:targetSdkVersion="35" />
  <uses-permission android:name="…" />            <!-- 合并后的权限集合，字典序排列 -->
  <queries>…</queries>                            <!-- 有 queries 时才生成，无则省略整个节点 -->
  <application android:hasCode="false"             <!-- N12：第 1 阶段无 DEX -->
               android:label=<工程 label>
               android:icon="@mipmap/ic_launcher"  <!-- 见下：图标占位规则 -->
               android:theme="@android:style/Theme.NoTitleBar.Fullscreen">
    <activity android:name="android.app.NativeActivity"
              android:configChanges="orientation|keyboardHidden|screenSize|smallestScreenSize|screenLayout|uiMode"  <!-- N13 -->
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

**4.3.2 生成规则**

- `package`：取工程配置（见 N14）；包名须符合 Android 包名形态（`[a-zA-Z][a-zA-Z0-9_]*(\.[a-zA-Z][a-zA-Z0-9_]*)+`，至少两段）；不合法报错 MFT-311（附包名与工程配置位置）。
- `label`：取工程配置（默认工程名，见 N14）；`label` 可含中文（UTF-8 进字符串池）。
- `icon`：第 1 阶段固定写 `@mipmap/ic_launcher`（占位）；工程未提供图标资源时，AXML 里仍写该引用（系统在无资源时回退默认图标，不阻塞安装）；图标资源的实际打包随第 3 阶段资源管线。图标占位规则为本次新定（N13 的一部分）。
- `configChanges`（N13）：取值为 `orientation|keyboardHidden|screenSize|smallestScreenSize|screenLayout|uiMode`（与 Aster 现有 NativeActivity AXML 的取值一致，只换承载结构）；用户不得在 `@附加清单` 里改主 Activity 的 `configChanges`（改即报错 MFT-309——主 Activity 的属性由编译器定型，源码片段不得覆盖）。
- `android.app.lib_name`：取链接产出的 `.so` 名（去 `lib` 前缀与 `.so` 后缀，如 `libapp.so` → `app`）；多 `.so` 时取主 `.so`（入口 `.so`，含 `ANativeActivity_onCreate` 的那个）；无主 `.so` 报错 PKG-432（见 §5.4）。
- 字符串池：全部字符串去重后按字典序（UTF-16 码点序）排列；字符串池、资源映射（`resourceMap`，第 1 阶段为空——无编译资源 ID）、XML 树三段按 AXML 格式写出；写出后立即做一遍**自解析校验**（用同一模块的读路径把刚生成的 AXML 读回，节点数与属性数须与输入一致，否则报错 MFT-312，不写盘）。
- `versionCode`/`versionName`：取工程配置；未配置时默认 `1` / `"1.0"`（N14）。

### 4.4 打包自查清单（Manifest 侧）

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

---

## §5 打包细化

### 5.1 ZIP 组装：定序、对齐、定戳（N15）

- **条目顺序**（固定，与内容无关，保证确定性）：`AndroidManifest.xml` → `res/…`（第 1 阶段无）→ `assets/…`（第 1 阶段无）→ `lib/<abi>/lib*.so`（按 so 名字典序）→ `classes.dex`（第 1 阶段无）→ `META-INF/…`（签名时生成，见 §5.2）。顺序固定后，同一输入的两次构建产出逐字节相同的 APK（见 §7.4 的逐字节比对测试）。
- **压缩方法**：`.so` 一律 `STORED`（不压缩——系统要求 `.so` 以未压缩形态存放才能直接 mmap；压缩过的 `.so` 安装后无法按页对齐加载）；其余条目（第 1 阶段只有 `AndroidManifest.xml`）用 `DEFLATED`（压缩级别 6，固定值）。
- **页对齐**：`.so` 条目的数据起始偏移按页对齐（N16：默认页大小 **4096**，`--page-size` 可选 `4096|16384`）；对齐用 ZIP `extra` 字段的 padding 实现（extra 字段只含对齐填充，不含时间戳扩展）；`AndroidManifest.xml` 不作页对齐要求（4 字节对齐即可）。
- **时间戳**：全部条目用固定时间戳 **1980-01-01 00:00:00 UTC**（DOS 时间 `0x0021 0x0000`）；不取文件 mtime、不取构建时间。固定戳是逐字节可复现构建的前提（见 §7.4）。
- **ZIP64**：第 1 阶段不用（APK < 4 GiB 时不写 ZIP64 扩展；超 4 GiB 报错 PKG-402——第 1 阶段的工程不可能达到，报错只是防呆）。
- **组装接口草案**：

```cpp
struct ZipEntrySpec {
    std::string name;        // 条目名，如 "lib/arm64-v8a/libapp.so"
    std::vector<uint8_t> data; // 条目内容（内存中）
    uint16_t method;         // 0 = STORED，8 = DEFLATED
    size_t alignment = 1;    // 数据起始偏移对齐要求（.so 为页大小）
};
std::vector<uint8_t> assembleZip(const std::vector<ZipEntrySpec>& entries);
// 按 §5.1 的固定顺序重排 entries 后写出；顺序错、重名条目、对齐失败均报错 PKG-403。
```

### 5.2 签名 v1+v2+v3 与内存内自验

复用 Aster 的自研打包形态（`buildApk` 的 v1+v2+v3、内存内自验），不引入 apksigner/zipalign 外部工具。

**5.2.1 签名顺序与内容**

1. 先组装未签名 ZIP（§5.1），再签名；签名算法 **RSA PKCS#1 v1.5 + SHA-256**（固定，不提供 ECDSA 选项——第 1 阶段只支持 RSA 密钥；ECDSA 密钥传入即报错 PKG-422，见 P9）。
2. **v1（JAR 签名）**：对除 `META-INF/` 外的全部条目算 SHA-256 摘要，写 `META-INF/MANIFEST.MF`；对 `MANIFEST.MF` 算摘要写 `META-INF/<ALIAS>.SF`；对 `.SF` 做 PKCS#7 签名写 `META-INF/<ALIAS>.RSA`（`<ALIAS>` 取密钥别名的大写化去空白形，默认 `TIECC`）。
3. **v2**：在 ZIP 末尾（中央目录之前）插入 APK Signing Block（v2 块）：对全部条目内容（除中央目录与 EOCD 外）算摘要，摘要算法 SHA-256；块内含签名者块（证书 + 签名）。
4. **v3**：复用 v2 的 content digest（不重算内容摘要），另写 v3 块（含密钥轮换信息占位——第 1 阶段轮换信息为空，见 P12）。
5. **v1+v2+v3 缺一不可**：三重签名全部生成；任一失败即整体失败，不产“只签了 v1”的半成品 APK。

**5.2.2 内存内自验（写盘前必做，不过即不写盘）**

| # | 自验项 | 失败 |
|---|---|---|
| V-S1 | v1：重算每个条目的 SHA-256，与 `MANIFEST.MF` 对照；重算 `.SF` 摘要，与 `.RSA` 内的 PKCS#7 对照 | PKG-441 |
| V-S2 | v2：重算 content digest，与 v2 块内摘要对照；验 RSA 签名（公钥验签） | PKG-442 |
| V-S3 | v3：块结构解析通过；content digest 与 v2 一致 | PKG-443 |
| V-S4 | ZIP 结构自验：中央目录可解析、条目数与组装时一致、`.so` 对齐偏移符合页大小 | PKG-444 |
| V-S5 | Manifest 自验：AXML 可解析、package 与工程配置一致、主 Activity 存在、`android.app.lib_name` 指向的 `.so` 在包内存在 | PKG-445 |

自验全部在内存中做（对 `std::vector<uint8_t>` 形态的 APK 字节做校验），通过后才写盘；写盘后不再二次验盘上文件（盘上文件与内存字节逐字节一致是写盘函数的责任，由 §7.4 的逐字节比对测试覆盖）。

### 5.3 密钥管理：debug 自动生成复用、release 绝不代造（N17）

| 构建形态 | 密钥来源 | 规则 |
|---|---|---|
| debug（默认） | 首次自动生成，之后复用 | 生成位置：工程目录下的 `.tie/debug.keystore`（工程本地，不放用户主目录——工程换机器即换密钥，debug 密钥不跨工程共享）；生成时写一条 `--verbose` 行（“首次生成调试密钥：<路径>”）；复用时不打印密钥内容，只打印路径与指纹前 16 位；密钥文件权限 `0600` |
| debug 密钥规约（草案） | RSA 2048、SHA-256、有效期 30 年、别名 `tie-debug`、DN `CN=TieDirect Debug, O=TieDirect` | 该规约是本次新定（N17 的一部分）；正式 DN 与有效期见 P8 的待拍板项——本草稿只定“有规约、存在 `.tie/debug.keystore`、权限 0600”三条，DN 细节待确认 |
| release（`--release`） | 须自带 `--keystore <路径> --key-alias <别名>` | 缺任一参数报错 PKG-421；编译器**绝不代造** release 密钥（代造即静默用弱密钥发布，禁止）；keystore 不存在、别名不存在、密码错误均报错 PKG-423（附原因，不回显密码） |
| 密码传入 | `--keystore-password-file <文件>` 或环境变量 `TIECC_KEYSTORE_PASSWORD` | **绝不接受命令行明文密码参数**（`--keystore-password <明文>` 不提供——会进 shell 历史与进程列表）；密码文件权限须 ≤ `0600`，否则警告 PKG-491（仍继续——警告不阻塞）；密码只存于内存，构建结束即清零（`explicit_bzero` 形态） |
| `tiecc new --apk` | 建工程时即生成调试密钥 | 沿用 Aster 的做法（建工程时即生成调试密钥，见设计 §6.3）；生成失败（目录不可写）即 `new` 失败，不产半成品工程 |

### 5.4 打包总控：自查 → 组装 → 签名 → 自验 → 写盘

```cpp
struct ApkBuildInput {
    std::vector<uint8_t> manifestAxml;   // §4.3 产物
    std::vector<SoInput> sharedLibs;     // .so 字节 + abi + 是否主 so
    std::string abi;                     // 如 "arm64-v8a"
    SigningConfig signing;               // debug/release、keystore 路径、别名
    size_t pageSize = 4096;              // N16
    bool verbose = false;
};
struct ApkBuildOutput {
    std::vector<uint8_t> apkBytes;       // 内存中的 APK（写盘前）
    std::string sha256;                  // APK 字节的 SHA-256
    BuildSummary summary;                // 构建小结（见下）
};
ApkBuildOutput buildApk(const ApkBuildInput& in); // 任一步失败即抛错，不产半成品
```

**构建小结（`--verbose` 结尾输出，固定格式）**：

```
[build] 完成：app.apk
[build] 体积：APK 123,456 字节（.so 98,304 字节，Manifest 1,024 字节）
[build] 编译：12 个文件，9 个复用缓存，3 个新编；耗时 1.23 秒
[build] 链接：0.31 秒；打包：0.05 秒；签名：0.12 秒；自验：通过
[build] SHA-256：<64 位十六进制>
```

- 小结字段固定为：产物路径、APK 总字节、`.so` 字节、Manifest 字节、编译文件数/复用数/新编数、总耗时、各步耗时（编译/链接/打包/签名/自验）、自验结果、APK SHA-256。
- `--verbose` 的每行输出后立即刷盘（`flush`，Aster 的教训：verbose 行须刷盘，否则崩溃时日志丢失——见设计 §6.3）。
- **JSON 形态的构建小结第 1 阶段不做**（N26：只出人类可读文本；机器可读的构建摘要待第 4 阶段 IDE 服务需要时再定格式）。

---

## §6 CLI 形态

### 6.1 总则

- **命令名前缀**：本草稿用 `tiecc`（draft 名；最终编译器名与 CLI 前缀待用户拍板，见 P1——设计 §8.3 Q5 已列为开放问题，本草稿不擅自定终名）。
- **命令风格**：沿用 Aster 的命令风格（子命令 + `--flag` 长参数为主，短参数只给 `-h/--help`、`-v/--version`、`-j/--jobs` 三个）；参数值含空格时须引号包裹；未知参数报错 CLI-001（附“最接近的已知参数”提示，如 `--job` → `--jobs`）。
- **退出码**（N18）：`0` 成功；`1` 编译/语义/绑定/Manifest/打包错误（诊断已输出）；`2` 用法错误（未知参数、缺参数、工程配置非法、文件不存在）；`3` 内部错误（编译器不变量失败、断言触发——须附“请报 bug，附复现工程”的文案与内部位置）。
- **`--verbose` 全局可用**：任何子命令都接受 `--verbose`（刷盘规则见 §5.4）；`--quiet` 不提供（第 1 阶段不做静默模式；错误输出永远打印）。
- **工作目录**：未指定工程路径时，默认当前目录；当前目录无工程文件（见 N14 的 `tie.proj`）时报错 CLI-002（“当前目录不是 TieDirect 工程”，附 `tiecc new` 提示）。

### 6.2 `tiecc new`（建工程）

```
tiecc new [--apk] [--name <工程名>] [--package <包名>] [--language zh] <目录>
```

| 项 | 内容 |
|---|---|
| 输入 | 目标目录（不存在则创建；存在且非空报错 CLI-021）；`--name`（默认取目录名）；`--package`（默认按 Aster 的派生规则从工程名派生：非 ASCII 变 `_`、段首须字母、数字开头补 `a`、无剩余用 `app`、上限 115 字节——规则沿用 Aster 的已定规则，见 MEMORY；此处只复用规则，不重定） |
| `--apk` | 建 Android 工程（含 `tie.proj` 的 `[android]` 节、主 `.t` 骨架、调试密钥生成——见 §5.3）；不带 `--apk` 建纯库/控制台工程（无 `[android]` 节、无密钥生成） |
| `--language` | 只接受 `zh`（N24：第 1 阶段中文单语；传 `en` 报错 CLI-022“第 1 阶段只支持中文”，不静默回退） |
| 输出 | 工程目录：`tie.proj`（见 N14）、`src/main.t`（问候程序骨架，见 §7.1）、`.tie/`（调试密钥，见 §5.3，仅 `--apk`）；终端打印工程路径与下一步提示（`cd <目录> && tiecc build-apk`） |
| 退出码 | 0 成功；2 用法/目录错误 |

**N14：工程文件 `tie.proj`（本次新定，草案）**：INI 形态，节与键如下（未列出的键一律不认，出现即警告 CLI-031“未知配置键”，不报错——防新键误杀）：

```ini
[project]
name = 我的应用            ; 工程名（可含中文，见 Aster 的项目名规则）
language = zh              ; 第 1 阶段只许 zh（N24）
version_code = 1
version_name = "1.0"

[android]                  ; 仅 --apk 工程有本节
package = com.example.wodeyingyong   ; APK 包名（派生规则见 §6.2）
label = 我的应用                     ; 应用 label（默认 = name）
min_sdk = 26
target_sdk = 35
abi = arm64-v8a            ; 第 1 阶段只许 arm64-v8a；其他值报错 CLI-032
```

### 6.3 `tiecc build` 与 `tiecc build-apk`

```
tiecc build [--jobs N] [--verbose] [--strip|--no-strip] [--gc-sections|--no-gc-sections]
            [--gc-keep <符号>[,...]] [--capability <名>[,...]] [--language zh]
            [--config <tie.proj 路径>] [--out <输出目录>] [工程目录]
tiecc build-apk <同 build 的全部参数>
            [--abi arm64-v8a] [--release|--debug] [--keystore <路径> --key-alias <别名>]
            [--keystore-password-file <文件>] [--page-size 4096|16384]
            [--min-sdk 26] [--target-sdk 35] [--sign|--no-sign]
```

| 命令 | 输入 | 输出 | 退出码 |
|---|---|---|---|
| `build` | 工程目录（默认当前目录）；`src/` 下全部 `.t` 与 `.d.t`；`@外部依赖库` 声明的包 | `out/<工程名>.so`（+ 中间 `.o` 留在 `out/obj/`，供增量复用）；终端输出诊断或构建小结 | 0 成功；1 编译/链接错误；2 用法错误 |
| `build-apk` | 同 `build`，另加 `[android]` 配置与签名配置 | `out/<工程名>.apk`（+ `out/<工程名>.so` 保留）；终端输出构建小结（含 APK SHA-256，见 §5.4） | 0 成功；1 编译/链接/打包/签名错误；2 用法错误 |

**参数语义**：

| 参数 | 语义 | 默认 |
|---|---|---|
| `--jobs N` | fork 进程池并行度；默认在线 CPU 数，钳在 [1, 32]；`--jobs 1` 为串行逃生口；产物与串行逐字节一致（设计 §6.3） | 在线 CPU 数 |
| `--verbose` | 每行刷盘的详细日志 + 构建小结（§5.4） | 关 |
| `--strip` / `--no-strip` | 是否 strip `.so`（去符号表与调试信息） | N19：`build` 默认 `--no-strip`；`build-apk` 默认 `--strip`；显式参数覆盖默认 |
| `--gc-sections` / `--no-gc-sections` | 链接期按 `--gc-sections` 裁剪未用段；根集合：`ANativeActivity_onCreate`、`main`、`JNI_OnLoad` 及全部 `__tie_init` 符号（N20：初始化段符号前缀定为 `__tie_init`，与 Aster 的 `__aster_init` 对应，只换前缀） | `build-apk` 默认开；`build` 默认关 |
| `--gc-keep <符号>[,...]` | 追加 GC 根（逗号分隔，可重复出现，累加）；符号不存在时警告 PKG-492（不阻塞——根符号可能来自后续链接的库） | 无 |
| `--capability <名>[,...]` | 声明能力（逗号分隔，可重复出现，累加）；未知能力名报错 CLI-011（附已知列表）；能力声明进入 Manifest 声明表第 2 层（§4.1） | 无 |
| `--language zh` | 只接受 `zh`（N24） | 取 `tie.proj` 的 `language`，无则 `zh` |
| `--config <路径>` | 显式指定工程文件路径（默认 `<工程目录>/tie.proj`） | 默认路径 |
| `--out <目录>` | 输出目录（不存在则创建） | `<工程目录>/out` |
| `--abi` | 目标 ABI；第 1 阶段只许 `arm64-v8a`，其他值报错 CLI-032；与 ELF `e_machine` 不一致即 PKG-401（自查 C2） | `arm64-v8a` |
| `--release` / `--debug` | release 须自带密钥（§5.3），debug 自动生成复用 | `--debug` |
| `--keystore` / `--key-alias` | release 密钥（见 §5.3） | 无 |
| `--keystore-password-file` | 密码文件（见 §5.3） | 或环境变量 `TIECC_KEYSTORE_PASSWORD` |
| `--page-size` | `.so` 页对齐大小，只许 `4096` 或 `16384` | 4096（N16；16K 页对齐的取舍见 P3） |
| `--min-sdk` / `--target-sdk` | 覆盖工程配置的 min/target SDK；只接受整数；`min-sdk > target-sdk` 报错 CLI-033；`min-sdk < 26` 报错 CLI-034（第 1 阶段下限 26，与 Q4 一致） | 工程配置值 |
| `--sign` / `--no-sign` | 是否签名；`--no-sign` 只许与 `--debug` 联用（release + `--no-sign` 报错 CLI-035——release APK 无签名无法发布，禁止）；`--no-sign` 产出的 APK 跳过 §5.2 的签名与自验 V-S1…V-S3，但仍做 V-S4/V-S5 | `--sign` |

### 6.4 `tiecc complete`（补全）

```
tiecc complete --uri <文件> --line <行> --col <列> [--stdin] [--trigger <字符>]
```

- **输入**：`--uri`（文件路径）、`--line`/`--col`（1-based，列按码点计）、`--stdin`（从 stdin 读未保存正文，未传则读盘上文件）、`--trigger`（触发字符，如 `.`，可空）。
- **输出**：JSON（stdout，单行）：`{candidates: [{kind, name, detail?, sortKey?}], degraded: true|false}`；`kind` 取值：`keyword` / `class` / `variable` / `method` / `property-read` / `property-write` / `event` / `annotation` / `constant`（设计 §6.4 的候选种）；`degraded=true` 表解析失败后退回包导出清单（静默降级，不输出诊断——设计 §6.4 的失败策略）。
- **退出码**：恒为 `0`（N30：补全失败不以退出码报错；无候选时返回空 `candidates`，不报错；文件不存在才返回 2）。
- **性能**：单次补全（含增量源更新）在守护进程内完成；冷启动补全（无守护进程）先全量编译做预编译再查询（设计 §6.4 的形态）；第 1 阶段补全不要求守护进程常驻——无守护进程时每次调用冷起（慢但正确），守护进程形态随第 4 阶段 IDE 服务一起做。

### 6.5 `tiecc diagnose`（诊断）

```
tiecc diagnose [--format text|json] [--file <文件> | <工程目录>]
```

- **输入**：单个文件或工程目录（默认当前工程）；只分析、不产产物（设计 §6.4 的 `ideMode` 形态）。
- **输出**：N21——`--format text`（默认）只报**首错**（第一个错误的位置 + 文案 + 错误码 + 一行 hint）；`--format json` 报 `{first: <首错对象>, all: [<全部错误对象>], count: <n>}`（对象形态见 §0.4）。
- **退出码**：无错误 0；有错误 1（text 与 json 一致）；用法错误 2。

### 6.6 `tiecc verify-apk`（APK 自验，第 1 阶段新增，N22）

```
tiecc verify-apk [--verbose] <apk 路径>
```

- **输入**：APK 文件路径。
- **检查项**（只做主机可做的静态检查，不装包、不运行）：ZIP 结构（中央目录可解析、条目无重名）；v1+v2+v3 签名验证（同 §5.2.2 的 V-S1…V-S3）；`.so` 页对齐（按 `--page-size` 的默认值 4096 核对，见 P3 的备注）；AXML 可解析、package 非空、主 Activity 存在、`android.app.lib_name` 指向的 `.so` 在包内存在；`hasCode=false` 时包内须无 `classes.dex`（第 1 阶段规则；第 2 阶段起改为“有 DEX 时 hasCode 须为 true”）；`minSdkVersion`/`targetSdkVersion` 读出并打印。
- **输出**：逐项 `ok/FAIL` + 最后 `verify-apk: PASS` 或 `FAIL`；`--verbose` 时打印每项细节（签名者证书指纹前 16 位、权限列表、`.so` 清单）。
- **退出码**：全部通过 0；任一项失败 1；文件不存在/不是 ZIP 2。
- **定位**：`verify-apk` 是 `build-apk` 内存内自验（§5.2.2）的**盘上复核**——同一套检查逻辑，输入一个是内存字节、一个是盘上文件；实现上共用同一校验函数（`verifyApkBytes(bytes)`），不写两份。

### 6.7 诊断输出形态（各命令共用）

- 终端诊断格式（text）：`<文件>:<行>:<列>: <错误码> <文案>`，下一行缩进写 `hint: <提示>`（有 hint 时）；多错误时 `build` 只展示首错 + `（共 N 个错误，见 tiecc diagnose --format json）`。
- 颜色：stderr 输出时错误码与位置加粗/红色（终端支持时）；`--verbose` 不影响颜色；管道输出（非终端）时不着色。
- 诊断不写日志文件（第 1 阶段不做日志落盘；`--verbose` 的构建日志只打终端，不写文件——日志落盘待第 4 阶段 IDE 服务需要时再定）。

---

## §7 测试与验证计划

### 7.1 问候程序形态（按设计 §1.6 示例，N23）

第 1 阶段问候程序取设计 §1.6 示例的**子集形态**：类 + 组件配置 + 生命周期事件（`创建完毕`）+ 问候文本显示；**不含按钮与点击事件**（按钮点击走事件分发，第 2 阶段交付；第 1 阶段的问候程序无交互，只验证“启动 → 显示问候文本 → 不崩溃”）。

```tiecode
包名 示例.应用

类 主窗口: 窗口
  @组件配置({宽度=-1, 高度=-2}, 根布局=真)
  变量 根布局: 线性布局

  @组件配置({内容="你好 TieDirect"}, 父布局=根布局)
  变量 问候文本: 文本框

  事件 主窗口:创建完毕()
    置窗口布局(根布局)
  结束 事件
结束 类
```

- 上例为**形状演示**（自写，未抄任何 `.t` 源码；名字取自设计 §1.6 与语法.md 自身的示例形状）：`置窗口布局` 是 `窗口` 类的真实方法名（设计 §1.6 已核实）；其余名字为形状演示，不承诺每个 API 名在第 1 阶段都已存在。
- **形态落点说明**：`窗口` / `线性布局` / `文本框` 三个类在第 1 阶段须以“绑定声明 + `.d.t`”形态存在（来自 android.jar 或目标 AAR 的绑定，或第 1 阶段最小标准库的声明——由前端/标准库组定，D 组只要求：问候程序引用的每个类与方法在绑定表里可查，否则问候程序编不过）；若第 1 阶段结束时上述三类尚未以绑定形态就绪，问候程序退化为“最小原生窗口 + 问候文本”的形态（退化须在阶段验收报告里明写，不静默替换——退化形态的判定见 P9）。
- 问候文本固定为 `你好 TieDirect`（中文 + ASCII 混合，覆盖 UTF-8 多字节与 ASCII 单字节两路）。

### 7.2 套件组织方式

```
tests/
  binding/                 # 绑定读取器
    BND-101-illegal-magic/         # 每个用例一个目录：输入 + 期望
    BND-121-major-53-rejected/
    BND-131-duplicate-class-conflict/
    BND-132-duplicate-class-identical-dedup/
    BND-141-empty-dependency-dir/
    BND-151-rtxt-bad-line/
    …（一错误码至少一用例；一规则多边界时拆多用例）
  dt/                      # .d.t 校验
    DT-201-class-not-found/
    DT-211-method-signature-mismatch/
    DT-215-chinese-name-conflict/
    …
  manifest/                # Manifest 与 AXML
    MFT-301-illegal-fragment-node/
    MFT-311-illegal-package-name/
    MFT-321-capability-missing-permission/
    …
  packaging/               # 打包与签名
    PKG-401-abi-mismatch/
    PKG-421-release-without-keystore/
    PKG-444-so-alignment/
    …
  cli/                     # CLI 形态
    CLI-001-unknown-flag/
    CLI-011-unknown-capability/
    CLI-021-new-nonempty-dir/
    …
  greeting/                # 问候程序端到端
    greeting-minimal/      # 源码 + 期望：干净构建、APK 产物、verify-apk 通过
  fixtures/                # 夹具生成脚本与生成物（不手写二进制）
    gen_minimal_class.py   # 生成最小合法 class 文件的脚本（只用标准库）
    gen_multi_release_jar.py
    gen_aar.py             # 生成最小 AAR（含 classes.jar + R.txt + AndroidManifest.xml）
    gen_rtxt.py            # 生成大规模 R.txt（15,114 行量级，性能基线用）
  run_tests.py             # 套件总控：发现用例、跑用例、计数、汇总
```

**命名规则**：用例目录名 = `<错误码或主题>-<NNN>-<短横线小写英文名>`；无错误码的通过型用例用主题名（如 `greeting-minimal`、`rtxt-15114-lines`）。**计数方式**：每个用例目录计 1；用例内多断言不另计；总控输出 `PASS <n>/<m>` 与失败用例清单；失败用例须打印“期望 vs 实际”的 diff（stdout/stderr/退出码三者各一列）。

**用例目录内容**（固定四件）：`input/`（输入文件：`.t`、`.d.t`、jar/aar 夹具、或 `tie.proj`）、`expected.json`（期望：`{exit_code, stdout_contains: […], stderr_contains: […], artifacts: […]}`）、`run.sh`（可选，特殊跑法才写；默认跑法由总控按用例类型推导）、`README.md`（一句话：测什么、为什么——只写意图，不贴实现细节）。

**夹具规则**：全部夹具由 `fixtures/` 下的生成脚本在跑套件时**现场生成**（不提交二进制夹具）；生成脚本只用 Python 标准库；生成的最小 class 文件须先过一遍独立校验（与第 0 阶段 P0-3 的“发射器自验 + 独立校验零共用代码”同一做法）；**绝不从真实 AAR/`.t` 复制内容**进夹具（GPLv3 红线）。

### 7.3 真机验证判定标准（V1–V5，沿用第 0 阶段 P0-4 的形态）

第 1 阶段的真机验证只针对**问候程序**（§7.1）与**最小 DEX 探针的遗留验证**（P0-4 的 V1–V5 方法已备好，但最小 DEX 本身不在第 1 阶段交付物内——见 §0.2 第 1 项；若第 2 阶段开工前要跑最小 DEX 真机验证，沿用 P0-4 的方法与判定，不另立标准）。

| 编号 | 判定 | 通过标准 | 失败定位 |
|---|---|---|---|
| V1 | 安装成功 | `adb install <apk>` 退出 0；`pm list packages` 含工程包名 | 安装失败 → 查签名（v1/v2/v3）、Manifest（package/主 Activity）、APK 结构 |
| V2 | 启动不闪退 | 启动后 5 秒内进程存活，`logcat` 无 `FATAL EXCEPTION`、无 `Native crash` | 闪退 → 查 `.so` 加载（`lib_name` 是否指向包内 `.so`）、`ANativeActivity_onCreate` 导出、ABI 一致性 |
| V3 | 问候显示 | 屏幕可见 `你好 TieDirect`（目视确认，或截图后人工确认；截图只作记录，不作自动判定） | 无显示 → 查窗口创建、布局设置、文本内容（`内容="你好 TieDirect"` 是否进布局） |
| V4 | verify-apk 通过 | 主机上 `tiecc verify-apk <apk>` 输出 `PASS`（§6.6） | 不通过 → 按逐项 FAIL 定位（签名/ZIP/Manifest/对齐） |
| V5 | 不崩溃 | 前台运行 10 秒无崩溃、无 ANR（`logcat` 无 `ANR in`） | 崩溃 → 按 tombstone/logcat 定位（原生侧先查 `.so` 符号，框架侧查布局） |

- V1–V5 全部通过才算问候程序真机验证通过；任一失败即整体不通过，失败项须记入阶段验收报告（附 logcat 片段与 APK SHA-256）。
- 真机为唯一门禁（沿用 Aster 的工作方式）：主机验证（§7.4）全部通过**不等于**真机通过；主机通过、真机失败时，以真机为准，不改判定标准去迁就主机结果。

### 7.4 主机可做的验证（每步通过标准）

| # | 验证 | 通过标准 | 说明 |
|---|---|---|---|
| H1 | 严格构建 0 警告 | 编译器自身以最高警告级别干净构建（`-Wall -Wextra -Werror` 形态；警告即失败） | 每次提交前跑；警告数计入构建小结的回归项 |
| H2 | 套件计数 | `run_tests.py` 输出 `PASS n/n`（n = 全部用例数）；任一失败即整体失败 | 用例数随新增错误码增长；计数口径见 §7.2 |
| H3 | APK 逐字节比对 | 同一工程连续两次 `build-apk` 产出的 APK 逐字节相同（SHA-256 一致）；换机器（同源码、同工具链版本）构建亦逐字节相同 | 依赖 §5.1 的固定戳与固定顺序；失败即查时间戳/顺序/哈希输入 |
| H4 | verify-apk | `tiecc verify-apk` 对全部套件产出的 APK 输出 `PASS` | 覆盖签名/ZIP/Manifest/对齐 |
| H5 | R.txt 读表性能 | 15,114 行单包读表 < 50 ms；48 包全量 < 500 ms（主机实测） | 超基线记性能回归（§3.1） |
| H6 | 绑定表缓存 | 第二次构建（依赖未变）复用缓存：`--verbose` 显示“绑定表缓存命中”，且产物与首次逐字节一致 | 缓存键见 §1.4.1；键命中但内容变化即缓存 bug，按失败计 |
| H7 | 问候程序干净构建 | 问候程序 `build-apk` 退出 0、0 警告、产物 APK 存在、SHA-256 记录在案 | 问候程序是 H7 与 V1–V5 的共同输入物 |

### 7.5 必须真机的验证（主机做不了的）

| # | 验证 | 为什么主机做不了 |
|---|---|---|
| D1 | V1 安装成功 | 须真实包管理器（PackageManager）解析 APK、校验签名、写 `/data/app` |
| D2 | V2 启动不闪退 | 须真实 ART/ NativeActivity 加载 `.so`、调 `ANativeActivity_onCreate` |
| D3 | V3 问候显示 | 须真实窗口系统合成画面并显示 |
| D4 | V5 不崩溃（10 秒前台） | 须真实运行时的线程调度与生命周期 |
| D5 | 最小 DEX 可加载性（P0-4 遗留，第 2 阶段开工前） | 主机无 dexdump/d8/dex2oat/ART/adb（第 0 阶段已核查缺失）；“可加载”只能由真机 ART 判定 |

### 7.6 每步通过标准（阶段验收门）

第 1 阶段验收须同时满足：H1–H7 全部通过（主机）**且** V1–V5 全部通过（真机，问候程序）。任一步不通过即阶段不通过，不以“主机全绿”代替真机门。验收产物：套件总控输出（`PASS n/n`）、两次构建的 APK SHA-256（须一致）、`verify-apk` 输出、真机 V1–V5 记录表（每项 PASS/FAIL + 失败时的 logcat 片段）。

---

## §8 本次新定事项与待拍板

### 8.1 本次新定事项（设计文档没定、由本草稿定，共 30 条）

| 编号 | 事项 | 落点 |
|---|---|---|
| N1 | 错误码命名空间 `BND-/DT-/MFT-/PKG-/CLI-` + 编号段 + 诊断 JSON 形态 | §0.4 |
| N2 | 逐字节相同去重后，全部来源记入 `ClassRecord.sources[]`（供诊断与 `--verbose` 追溯） | §1.4、§1.7 |
| N3 | 多版本 JAR 选择规则：取最大 `N ≤ 8` 且 major ≤ 52 的版本化条目，否则取根条目；`mrVersion` 字段 | §1.2.3、§1.5 |
| N4 | `@外部依赖库` 的 `排除="类名, …"` 参数形态（二进制名，`.`/`/` 均可；不存在记警告 BND-195） | §1.9 |
| N5 | `@TiecodeMethod` 签名串格式：`方法名(参数类型, …): 返回类型`，类型用 Java 二进制名或基本类型字母 | §2.3 |
| N6 | 中文名唯一性范围：同一包内类名唯一、同一类内成员名唯一 | §2.2 R6 |
| N7 | `.d.t` 生成工具的输入输出（输入 jar/aar + 可选映射表；输出只含声明的 `.d.t`；生成后自校验） | §2.5 |
| N8 | R.txt 读表用 Chromium 正则 `^(int(?:\[\])?) (\w+) (\w+) (.+)$` 全行匹配；任一行不匹配即报错 BND-151 | §3.1 |
| N9 | 资源 ID 分配第 1 阶段不做最终重编号：保留占位 ID（`provisional=true`），跨 AAR 冲突只记胜出者与落选者；重编号随第 3 阶段资源管线 | §3.2 |
| N10 | AAR 清单合并第 1 阶段只做权限合并 + minSdk 检查；组件合并随第 2 阶段 | §3.3 |
| N11 | 能力表初始 seeded 四项与 Aster 的 4 个 tick 声明内容等价；能力表以 `capabilities.def` 数据文件存放，不硬编码 | §4.1 |
| N12 | `application` 的 `hasCode=false`（第 1 阶段无 DEX）；第 2 阶段翻为 true | §4.3 |
| N13 | AXML 主 Activity 的 `configChanges` 取值与 `icon="@mipmap/ic_launcher"` 占位规则；源码片段不得覆盖主 Activity 的 `configChanges`（MFT-309） | §4.3 |
| N14 | 工程文件 `tie.proj`（INI 形态）与 `[project]`/`[android]` 节键清单；未知键警告不报错 | §6.2 |
| N15 | ZIP 确定性规则：固定条目顺序、固定时间戳 1980-01-01、`.so` 一律 STORED、其余 DEFLATED（级别 6） | §5.1 |
| N16 | `.so` 页对齐默认 4096；`--page-size` 只许 4096\|16384 | §5.1、§6.3 |
| N17 | debug 密钥位置 `.tie/debug.keystore`（工程本地）、权限 0600、复用只打印路径与指纹前 16 位；release 密码只走密码文件或环境变量，绝不接受命令行明文 | §5.3 |
| N18 | CLI 退出码 0/1/2/3（成功/编译打包错/用法错/内部错） | §6.1 |
| N19 | `--strip` 默认值：`build` 默认 `--no-strip`，`build-apk` 默认 `--strip` | §6.3 |
| N20 | GC 根符号前缀 `__tie_init`（与 Aster 的 `__aster_init` 对应） | §6.3 |
| N21 | `diagnose` 文本模式只报首错、JSON 模式报首错 + 全表 + 计数 | §6.5 |
| N22 | 新增 `tiecc verify-apk` 子命令（与内存内自验共用 `verifyApkBytes`） | §6.6 |
| N23 | 第 1 阶段问候程序取 §1.6 子集形态（无按钮、无点击事件）；问候文本固定为 `你好 TieDirect` | §7.1 |
| N24 | `--language` 只接受 `zh`（传 `en` 报错 CLI-022，不静默回退） | §6.2、§6.3 |
| N25 | 套件组织：用例目录命名、计数方式（每目录计 1）、`expected.json` 四件套、夹具现场生成 | §7.2 |
| N26 | JSON 形态构建小结第 1 阶段不做（只出人类可读文本） | §5.4 |
| N27 | `@附加清单` 的 `${参数名}` 只许常量参数，替换在 Manifest 生成期做 | §4.2.1 |
| N28 | class 解析不读参数名（不读 `LocalVariableTable`）；方法身份只由 (名, 描述符) 决定；诊断里参数用 p0/p1… 占位 | §1.3、§1.4 |
| N29 | AAR 的 `/res/` 第 1 阶段不读、不复制；第 1 阶段引用资源是编译期错误 | §3.4 |
| N30 | `complete` 退出码恒为 0（失败静默降级，不以退出码报错；文件不存在才返回 2） | §6.4 |

### 8.2 待拍板事项（须用户拍板，本草稿不擅自定，共 13 条）

| 编号 | 事项 | 背景与选项 | 影响面 |
|---|---|---|---|
| P1 | 编译器最终名称与 CLI 命令名前缀（本草稿暂用 `tiecc`） | 设计 §8.3 Q5 已列为开放问题；`tiecc` 只是草稿占位名 | CLI 全命令、工程文件名前缀、文档与报错文案 |
| P2 | dex 039 与 minSdk 26 的匹配（Android 8.x 设备是否接受 dex 039） | 第 0 阶段 P0-4 未核实项 10；用户真机 SDK 36 不受影响 | 第 2 阶段 DEX 发射的版本选择（039 或改发 038）；第 1 阶段不受影响（无 DEX） |
| P3 | `.so` 页对齐默认值：4096 还是 16384 | targetSdk 35 下 Android 15 的 16K 页要求待确认；本草稿暂定默认 4096 + `--page-size` 可选（N16） | 首个发布 APK 的兼容性；`verify-apk` 的对齐核对基准 |
| P4 | 资源编译怎么做：编译器内实现最小二进制 XML 发射，还是调用 aapt2 子进程 | 设计 §8.3 Q1；第 3 阶段资源管线的前置决策 | 第 3 阶段工作量与外部工具依赖 |
| P5 | 结绳普通方法是否允许重载（同名不同参共存） | 设计 §8.3 Q2；绑定侧已允许 Java 重载（§1.8），语言侧待定；另：`.d.t` 里 varargs 方法的声明写法一并待定 | 语义分析的重载决议规则；`.d.t` 写法 |
| P6 | 类型别名是否引入 | 设计 §8.3 Q3；一期可后放 | 语言规范；`.d.t` 里的类型写法 |
| P7 | 跨包引用冲突的报错文案与修复提示；`@附加清单` 的 `节点` 省略时默认挂接点是否为 `application` | 设计 §8.3 Q4；本草稿暂定默认 `application`（§4.2.1），以 tiec 公开文档为准，须核实 | 诊断文案；Manifest 片段语义 |
| P8 | `.d.t` 生成工具的映射表文件格式、每类一个文件还是每包一个文件、debug 密钥 DN 与有效期细节 | 本草稿只定了输入输出（N7）与密钥位置（N17），细节待定 | 标准库维护流程；密钥规约 |
| P9 | AAR 内嵌 `/libs/*.jar` 与 `/jni/<abi>/*.so` 是否自动纳入 | 第 0 阶段实测 0 个；本草稿暂定不自动纳入、记警告（§1.2.2） | 依赖完整性；打包内容 |
| P10 | 签名密钥算法：只支持 RSA，还是接受 ECDSA | 本草稿暂定只支持 RSA（§5.2.1），ECDSA 传入即报错；是否放宽待定 | release 签名兼容性 |
| P11 | v3 签名密钥轮换信息是否启用 | 本草稿暂定轮换信息为空（§5.2.1）；是否启用、轮换策略待定 | 密钥管理流程 |
| P12 | 第 1 阶段问候程序若三类（窗口/线性布局/文本框）尚未以绑定形态就绪，是否接受退化为“最小原生窗口 + 问候文本” | 见 §7.1 的形态落点说明；退化须在验收报告里明写 | 第 1 阶段验收标准；前端/标准库组的工作边界 |
| P13 | class major ↔ Android API 级别的官方对照表、R.txt 的官方行格式——两项未核实，是否立项核实 | 设计 §8.3 Q6；本草稿按“只按 major 数值设限、只按 Chromium 正则读表”先行（§1.6、§3.1） | 过滤表与读表的长期正确性 |

### 8.3 与其他组/阶段的接口清单（D 组交付后须对齐的点）

1. 语义分析组：绑定表查询接口（§1.4）、结绳类型 → 描述符映射表（§2.2.1 的比较基础）、重载决议与歧义报错文案（§1.4.3）、资源引用的第 1 阶段报错码（§3.4）。
2. 前端组：`@外部依赖库` / `@附加权限` / `@附加清单` 三类声明的收集时机与位置（文件顶层，见 §1.9、§4.2）、`.d.t` 的解析入口（§2.1 的登记遍顺序）。
3. 原生后端组：链接集里的“不打包依赖”标记（§1.9 的 `packaged=false`）、主 `.so` 判定（§4.3.2 的 `lib_name`）、GC 根 `__tie_init`（N20）、`--strip` 的 strip 实现。
4. 第 2 阶段（DEX 组）：载体类清单（§4.4 的 C4/C5 检查启用条件）、`hasCode` 翻转为 true 的切换点（N12）、`verify-apk` 的“有 DEX 时 hasCode 须为 true”规则（§6.6）。
5. 第 3 阶段（资源组）：资源表 `provisional=true` 的重编号接手点（N9）、AAR `/res/` 的纳入点（N29）、资源编译方案（P4）。

---

## 附录：错误码总表（本草稿新定，按域分组）

| 错误码 | 情形 | 位置 |
|---|---|---|
| BND-101 | class 文件魔数非法（非 0xCAFEBABE） | §1.3 步骤 1 |
| BND-102 | ZIP 中央目录损坏 / EOCD 缺失 / 多盘 / ZIP64 | §1.2.1 |
| BND-103 | 不支持的 ZIP 压缩方法 | §1.2.1 |
| BND-104 | 解压长度或 CRC-32 不一致 | §1.2.1 |
| BND-105 | ZIP 条目路径非法（含 `..`/绝对路径/反斜杠） | §1.2.1 |
| BND-106 | 包内无 `.class` 条目 | §1.2.1 |
| BND-107 | AAR 缺 `/classes.jar` | §1.2.2 |
| BND-108 | AAR 缺 `/AndroidManifest.xml` | §1.2.2 |
| BND-109 | 依赖包后缀既非 `.jar` 也非 `.aar` | §1.2.2 |
| BND-111 | 常量池 tag 非法 / 索引越界 / 引用类型错 | §1.3 步骤 2 |
| BND-112 | 常量池 MUTF-8 序列非法 | §1.3 步骤 2 |
| BND-113 | 引用了 `long`/`double` 的保留槽 | §1.3 步骤 2 |
| BND-114 | 二进制类名非法 | §1.3 步骤 3 |
| BND-115 | 结构长度对不上（提前 EOF / 尾部多余字节） | §1.3 步骤 3/7 |
| BND-116 | 描述符非法（字段/方法） | §1.3 步骤 4/6 |
| BND-117 | 同一类内同名同描述符重复 | §1.3 步骤 4 |
| BND-118 | `Signature` 擦除后与描述符不一致 | §1.3 步骤 5 |
| BND-119 | 属性长度越界 | §1.3 步骤 5 |
| BND-121 | class major > 52 | §1.6 |
| BND-122 | class major < 45 | §1.6 |
| BND-131 | 重复类内容不同（附两来源） | §1.7 |
| BND-141 | 依赖目录为空 | §1.9 |
| BND-142 | 依赖路径不存在 | §1.9 |
| BND-143 | 同一依赖声明冲突（`不打包`/`排除` 不一致） | §1.9 |
| BND-151 | R.txt 行不匹配正则 | §3.1 |
| BND-152 | R.txt 值列格式不符 | §3.1 |
| BND-191 | AAR 内嵌 `/libs/*.jar` 未纳入（警告） | §1.2.2 |
| BND-192 | AAR 内嵌 `/jni/*.so` 未处理（警告） | §1.2.2 |
| BND-193 | 非 MR 包出现 `META-INF/versions/` 条目（警告） | §1.2.3 |
| BND-194 | 版本化条目 major 超限、已回退根条目（警告） | §1.5 |
| BND-195 | `排除` 的类在包内不存在（警告） | §1.9 |
| BND-196 | 同一依赖重复声明且内容一致（警告，去重） | §1.9 |
| DT-201 | `.d.t` 类在绑定表里不存在 | §2.2 R1 |
| DT-211 | 方法签名对不上 | §2.2 R2 |
| DT-212 | 字段签名对不上 | §2.2 R3 |
| DT-213 | 静态性不一致 | §2.2 R4 |
| DT-214 | `.d.t` 声明构造器 | §2.2 R5 |
| DT-215 | 中文名冲突 | §2.2 R6 |
| DT-216 | 中文名形态非法 | §2.2 R7 |
| DT-217 | 同一成员重复声明且内容不一致 | §2.2 R8 |
| DT-218 | 无 `.d.t` 声明的类型的中文短名引用 | §2.2 R9 |
| DT-221 | `@指代类` 与 `@TiecodeClass` 同现 | §2.3 |
| DT-222 | `@TiecodeClass` 缺原生类名（无 `@输出名`/`@TiecodeAlias`） | §2.3 |
| DT-223 | `@TiecodeAlias` 与 `@指代类` 指向不一致 | §2.3 |
| DT-224 | `@导入Java` 的类型不在绑定表里 | §2.3 |
| DT-225 | `@TiecodeMethod` 签名串解析失败 | §2.3 |
| DT-226 | `@TiecodeGetter`/`@TiecodeSetter` 对应不上方法 | §2.3 |
| DT-227 | 同一类内事件名重复 | §2.3 |
| DT-228 | `@输出名` 与绑定表里的名不一致 | §2.3 |
| DT-229 | `@禁止输出` 与 `@强制输出` 同现 | §2.3 |
| DT-230 | 引用了 `@隐藏` 的成员 | §2.3 |
| DT-231 | `@外部依赖库` 出现在类内 | §1.9 |
| DT-232 | 对 `@禁止创建对象` 的类调用 `创建` | §2.3 |
| DT-291 | 同一成员重复声明且内容一致（警告，去重） | §2.2 R8 |
| MFT-301 | 非法清单节点名 / 权限名非法形态 | §4.1、§4.2.2 |
| MFT-302 | `@附加清单` 写 `uses-sdk` | §4.1 |
| MFT-303 | 清单片段非单个 XML 元素 | §4.2.1 |
| MFT-304 | `节点` 参数取值非法 | §4.2.1 |
| MFT-305 | `${参数名}` 未定义或非字符串常量 | §4.2.1 |
| MFT-306 | `uses-permission` 缺 `android:name` | §4.2.2 |
| MFT-307 | 重复声明主 Activity | §4.2.2 |
| MFT-308 | `meta-data` 用 `android:resource`（第 1 阶段不支持资源引用） | §4.2.2 |
| MFT-309 | 源码片段改主 Activity 的 `configChanges` | §4.3.2 |
| MFT-311 | APK 包名非法 | §4.3.2 |
| MFT-312 | AXML 生成后自解析校验不一致 | §4.3.2 |
| MFT-321 | 能力声明缺对应权限/queries | §4.4 C1 |
| MFT-331 | AAR 的 minSdk 高于 app | §3.3、§4.4 C3 |
| MFT-341 | （预留，第 2 阶段）载体类/组件在 DEX 里缺失 | §4.4 C4/C5 |
| MFT-342 | （预留，第 2 阶段）DEX 存在但 `hasCode=false`（或反之） | §4.4 C9 |
| MFT-391 | AAR 清单缺 `package` 属性（警告） | §3.3 |
| MFT-392 | `@附加清单` 组件指向不存在的类（第 1 阶段警告，第 2 阶段起报错） | §4.2.2 |
| MFT-393 | 清单片段未知属性名（警告） | §4.2.2 |
| MFT-394 | 同一组件被两片段声明，后者覆盖前者（警告） | §4.2.2 |
| PKG-401 | `--abi` 与 ELF `e_machine` 不一致 | §4.4 C2 |
| PKG-402 | APK 超 4 GiB（ZIP64 未启用） | §5.1 |
| PKG-403 | ZIP 组装失败（顺序错/重名条目/对齐失败） | §5.1 |
| PKG-421 | release 缺密钥参数 | §5.3 |
| PKG-422 | 非 RSA 密钥传入 | §5.2.1 |
| PKG-423 | keystore 不存在/别名不存在/密码错误 | §5.3 |
| PKG-431 | 运行时触达 `不打包` 依赖的类（链接期报错） | §1.9 |
| PKG-432 | 主 `.so` 缺失 | §4.3.2、§4.4 C8 |
| PKG-441 | v1 自验失败 | §5.2.2 |
| PKG-442 | v2 自验失败 | §5.2.2 |
| PKG-443 | v3 自验失败 | §5.2.2 |
| PKG-444 | ZIP 结构自验失败 | §5.2.2 |
| PKG-445 | Manifest 自验失败 | §5.2.2 |
| PKG-491 | 密码文件权限过宽（警告） | §5.3 |
| PKG-492 | `--gc-keep` 符号不存在（警告） | §6.3 |
| CLI-001 | 未知参数 | §6.1 |
| CLI-002 | 当前目录不是工程 | §6.1 |
| CLI-011 | 未知能力名 | §4.1、§6.3 |
| CLI-021 | `new` 的目标目录存在且非空 | §6.2 |
| CLI-022 | `--language` 传了 `en`（第 1 阶段只支持中文） | §6.2 |
| CLI-031 | 未知配置键（警告） | §6.2 |
| CLI-032 | `--abi` / 工程 `abi` 不是 `arm64-v8a` | §6.2、§6.3 |
| CLI-033 | `--min-sdk` > `--target-sdk` | §6.3 |
| CLI-034 | `--min-sdk` < 26 | §6.3 |
| CLI-035 | release + `--no-sign` | §6.3 |
