# TieDirect 第 0 阶段探针报告

- 日期：2026-12-01
- 工作目录：`~/workspace/projects/TieDirect`，分支 `stage0-probes`，基底 commit `221c30e`
- 依据：`docs/TIEC-DIRECT-COMPILER-DESIGN.md`（523 行，§0–§9）
- 合规：安卓基本库是 GPLv3，只学设计、统计形态；本报告及全部探针输出未贴任何 `.t` 源码行，引用只写文件名 + 行号 + 形态分类
- 状态：未提交、未推送；真机验证尚未做，等用户点头后另行安排

## 结论先行（四句话）

1. **@code 总数不是 1,014，是 3,005**：设计文档的 1,014 只计了块式 `@code…@end`，漏了 1,991 处行内 `code`。方案 B（调用表达式子集）先行覆盖率 **70.4%**，不是按 1,014 算的数。
2. **目标 AAR 全部干净**：48 个包（.aar 43 + .jar 5），class 共 3,591 个，major 只在 51/52 两档；R.txt 15,114 行符合率 100%；AndroidManifest 43/43 存在。绑定过滤表建议：**major > 52 即报错**。
3. **最小 DEX 结构自洽**：448 字节，SHA-256 `77abb90106e2ef2551dd47371f46befb87aa308ad66d5a1a93c6cb9ac27f2e89`；发射器自验 75/75、独立校验 97/97、section 集核查 56/56 全过。
4. **但“可加载”未证实**：主机无 dexdump/d8/dex2oat/ART/adb 等任何工具，推断集是“结构成立、加载待证”；另发现 dex 039 与 minSdk 26 的匹配待澄清（dex 039 是 Android 9 引入，Android 8.x 的 ART 可能拒收；用户真机 SDK 36 不受影响）。

---

## P0-1 @code 形态分布

输出：`stage0-probes/code-shape/`（`count_code_shapes.py`、`code-shape-counts.json`、`.csv`、`CODE-SHAPE.md`）；脚本重跑 md5 与首次一致。

### 总数核实：3,005，不是 1,014

| 形态 | 数量 |
|---|---:|
| 块式 `@code … @end` | 1,014 |
| 行内语句式 `code …`（行首） | 1,970 |
| 行内表达式式 `= code …` | 21 |
| **合计** | **3,005** |

成因：此前的 1,014 与本次块式数量完全一致，应是对带 `@` 的块式开标记的计数，漏掉了不带 `@` 的行内 `code`（1,991 处）。设计 §3 自己举的单行调用例子正是行内式，因此 1,014 不能作为 @code 总数；后续覆盖率的分母应为 3,005。另排除注释中的 `code` 6 处（`//` 2 处、`/* */` 4 处）；块式 `@code`/`@end` 各 1,014 行一一配对，无嵌套、无孤立、无未闭合。

### 分布（总数 3,005，优先级：含匿名类 > 含 try-catch > 生命周期覆写 > 含局部变量 > 多语句 > 单表达式调用）

| 类 | 数量 | 占比 |
|---|---:|---:|
| 单表达式调用 | 2,115 | 70.4% |
| 含 try-catch | 270 | 9.0% |
| 多语句 | 237 | 7.9% |
| 含局部变量 | 234 | 7.8% |
| 含匿名类 | 99 | 3.3% |
| 生命周期覆写 | 32 | 1.1% |
| 其他 | 18 | 0.6% |

按形态拆分：单表达式调用里行内 1,961 处、块式 154 处；多语句/含局部变量/含 try-catch/含匿名类/生命周期覆写几乎全是块式（232/224/263/96/32 处）。

### 方案 B 覆盖率

- **先行覆盖率 70.4%**（2,115 / 3,005）；严格口径（剔除 6 处“方法包装的单条返回”块）70.2%，差别可忽略。
- **放宽口径 71.6%**（2,152 / 3,005）：多语句类 237 处中 37 处可启发式判定逐句拆为调用表达式，是上界估计、非解析器实测结论。
- 剩下的三成（890 处）须走方案 A 的 Java 子集或重写为绑定声明 + 结绳代码，其中 try-catch 270 处与含局部变量 234 处占大头（合计 504 处，16.8%）；含匿名类 99 处与生命周期覆写 32 处只有方案 A 能接（或重写）。

### 两个结构发现

- **49 处块是跨结绳语句的 Java 片段**（花括号不平衡，25 处多开、24 处多闭）：try/catch 对、lambda 开闭被拆进不同方法。Java 子集前端不能假设每个 @code 块都是完整、可独立解析的 Java 单元，须按“片段”处理或要求配对闭合。
- **46 处块含有生命周期方法声明**，其中 32 处归入“生命周期覆写”，12 处因含匿名类、2 处因含 try-catch 按优先级归入更高类。

### 典型形态示例（只写形态描述 + 文件名 + 行号）

1. 单表达式调用（行内方法调用）：`AndroidX/AndroidX_组件.t:38`
2. 单表达式调用（行内 `return` 调用）：`AndroidX/AndroidX_组件.t:43`
3. 单表达式调用（行内表达式，常量定义右端）：`AndroidX/AndroidX_布局.t:8`
4. 单表达式调用（块式裸语句）：`AndroidX/AndroidX_窗口.t:223`
5. 多语句（块式，6 条语句含控制流）：`AndroidX/AndroidX_布局.t:39`
6. 含局部变量（块式，方法体内声明布局参数变量）：`AndroidX/Google_弹性布局.t:148`
7. 含 try-catch（块式片段，只有 `try {`，与后方 `} catch …` 块配对）：`Java/JVM_反射.t:1427`
8. 含匿名类（行内，局部变量初始化为 `new Thread(new Runnable() { …`）：`工具类/结绳_快捷嵌入式代码.t:159`
9. 生命周期覆写（块式，声明 `onCreate` 方法）：`环境/安卓_窗口.t:723`
10. 其他（块式片段，只有 `});`，闭合前方 lambda/匿名类）：`Java/JVM_基本类型.t:769`

抽查验证：随机抽查含匿名类 15 处、含 try-catch 15 处、生命周期覆写 32 处（全部），逐一核对原文特征全部属实。

---

## P0-2 目标 AAR 核实

输出：`stage0-probes/aar-survey/`（`survey_aar.py`、`aar-survey.json`、`.csv`、`AAR-SURVEY.md`）；SHA-256 与 `sha256sum` 抽查一致；解包全程内存完成，磁盘无解包产物。

### 包总数：48 个

.aar 43 个、.jar 5 个，无打不开的包。43 个 .aar 全部含有 `/classes.jar`；多版本（multi-release）class 0 个；`/libs/*.jar` 0 个。

### class major 版本分布（共 3,591 个 class，坏 magic 0 个）

| major | Java 版本 | 数量 | 占比 |
|---:|---|---:|---:|
| 51 | Java 7 | 2,093 | 58.3% |
| 52 | Java 8 | 1,498 | 41.7% |

**min = 51，max = 52，众数 = 51**；实测集里没有任何 class 高于 major 52。48 个包全部是单一 major（32 个包全 51，16 个包全 52）。最大单包 `material-1.6.1.aar`（855 个 class，全 51），其次 `androidx/core-1.6.0.aar`（590 个，全 52）。

### R.txt：存在 43/43，符合率 100%

总行数 15,114，符合 15,114，不符合 0，**无反例**。其中 12 个 .aar 的 R.txt 存在但为空（0 行）；`int[]` 分支确有命中（全集 413 行）。检验用的完整正则（设计 §4.4 原文无锚点，本探针按整行匹配补行首 `^`）：`^(int(?:\[\])?) (\w+) (\w+) (.+)$`。

### AndroidManifest.xml：存在 43/43，缺 0 个

只判存在性，未解析二进制内容。

### 绑定过滤表建议

**major > 52 即报错（不静默跳过），只接受 major ≤ 52。**理由：阈值取实测最大值，覆盖全部现有目标包零误报；与设计 §4.1“超版本报错”规则一致；目标集为 AndroidX 1.x 时代库，与 minSdk 26 + D8 脱糖覆盖 Java 8 的背景自洽。将来引入 major 53+ 的包须先重跑探针再上调阈值。

**未核实**：class major ↔ Android API 级别 / D8 `--min-api` 的官方对照表未核实（设计 §4.1 已标注）；本建议不依赖该对照。R.txt 官方行格式未核实，只证实 Chromium 正则在本目标集上 100% 成立。

---

## P0-3 最小 DEX 发射探针

输出：`stage0-probes/min-dex/`（`emit_min_dex.py`、`verify_min_dex.py`、`classes.dex`、`emit.log`、`verify.log`、`MIN-DEX.md`）；两个脚本只用 Python 标准库；重跑两次哈希一致。

- **classes.dex：448 字节，SHA-256 `77abb90106e2ef2551dd47371f46befb87aa308ad66d5a1a93c6cb9ac27f2e89`**
- **发射器自验：75/75 通过**（写盘前执行，不过即不写盘）
- **独立校验：97/97 通过**（`RESULT: ALL PASS`），校验脚本与发射器零共用代码，期望值写死为探针约定
- 内容：dex 039，单类 `Lcom/tiedirect/probe/Probe;`（public，父类 `Ljava/lang/Object;`，无接口、无字段），单方法 `public static String hello()` 返回 `"TieDirect"`，方法体 3 个码元：`@0 const-string v0, string@4`（21c）+ `@2 return-object v0`（11x）
- 布局：header 112 → string_ids（6 条）→ type_ids（3 条）→ proto_ids（1 条，shorty `L`）→ method_ids（1 条）→ class_defs（1 条）→ data（string_data 90 字节、class_data 8 字节、code_item 22 字节，code_off 300、map_off 324）→ map_list（10 条）
- checksum `0xcc403db5`（Adler-32）、signature `b5c5e8c4…a9e0`（SHA-1）均与内容一致；map_list 按偏移排序、类型唯一、覆盖全文件无重叠
- 执行中修了两个发射器 bug（header 第二段打包偏移 56→64；code_item 头格式应为 `<HHHHII` 而非 `<HHHHHI`，且 insns_size 是 3 个码元不是 2 个），均已验证通过
- 已知局限：无构造器、无 debug_info、无注解、无静态字段初值、无字段/接口/异常处理；结构自洽但尚未在真机/ART 上加载验证

---

## P0-4 最小 section 集验证

输出：`stage0-probes/section-set/`（`SECTION-SET.md`、`check_section_set.py`、`check_section_set.log`）；核查脚本独立实现，不 import 发射器代码，**56/56 通过**，文件 SHA-256 复核与 P0-3 一致；`min-dex/` 未动。

### 设计 §5.1 推断必要集逐项对照（实测）

| # | 节 | 状态 | offset | size |
|---|---|---|---|---:|
| 1 | header | 存在 | 0 | 112 |
| 2 | string_ids | 存在 | 112 | 6 × 4 |
| 3 | type_ids | 存在 | 136 | 3 × 4 |
| 4 | proto_ids | 存在 | 148 | 1 × 12 |
| 5 | field_ids | **为 0 缺省** | 0 | 0 |
| 6 | method_ids | 存在 | 160 | 1 × 8 |
| 7 | class_defs | 存在 | 168 | 1 × 32 |
| 8 | class_data_item | 存在 | 290 | 8 |
| 9 | code_item | 存在 | 300 | 22 |
| 10 | string_data_item | 存在 | 200 | 90（6 条） |
| 11 | type_list | **为 0 缺省** | — | 0 |
| 12 | map_list | 存在 | 324 | 124（10 条） |

存在的 10 节全部符合设计预期；为 0 缺省的 2 项（field_ids、type_list）按推断可接受。另缺省且符合设计预期：call_site_ids、method_handles、注解（`annotations_off=0`）、static_values（`static_values_off=0`）、debug_info_item（`debug_info_off=0`）、link_data（`link_size/link_off=0`）、source_file（`NO_INDEX`）。另记一项结构外缺省：类无 `<init>` 构造器。

### 主机工具核查：主机无此工具，未验证

2026-12-01 12:23 UTC，Ubuntu 24.04.5 x86_64，逐一 `command -v` 核查并全盘 find 复核：dexdump、d8、dex2oat、dexlist、art、dalvikvm、dx、dexmerger、smali、baksmali、jadx、apksigner、zipalign、aapt/aapt2、adb/fastboot 全部缺失，无 Android SDK（`ANDROID_HOME` 未设）；仅有 OpenJDK 21，对 DEX 验证无帮助。56/56 是“按 DEX 格式规范自查结构自洽”，不是 ART 接受性验证。

### 结论：结构成立、加载待证

推断集在结构层面逐项成立，但“最小 DEX 可被 ART 加载”这一核心断言仍未证实，须等真机验证。真机验证方法已备好（见 `section-set/SECTION-SET.md` §4）：复用 Aster `buildApk` 已验证形态（AXML Manifest + `lib/arm64-v8a` 页对齐 `.so` + v1+v2+v3 三重签名），`classes.dex` 放 APK 根目录；原生 `.so` 内经 JNI `FindClass` → `GetStaticMethodID(hello, ()Ljava/lang/String;)` → 调用并比对 `"TieDirect"`；判定标准 V1–V5（安装成功、类可加载、方法可解析、返回预期值、不崩溃），失败定位表区分 DEX 结构错 / 打包错 / 签名错三类。**本阶段只准备方法与产物，不实际发包上真机。**

### 仍未核实清单（12 项）

1. ART 校验器的完整拒绝规则 — 未核实
2. 最小 DEX 在 ART 上的实际可加载性 — 未核实（须真机 V1–V5）
3. debug_info 缺省是否可接受 — 未核实
4. field_ids 为空是否可接受 — 未核实
5. type_list 缺省是否可接受 — 未核实
6. call_site_ids / method_handles 缺省 — 未核实（按设计可接受）
7. 空节不进 map_list 的惯例 — 未核实
8. 类无 `<init>` 是否影响 `Class.forName` + 静态调用 — 未核实
9. `source_file_idx = NO_INDEX` 是否可接受 — 未核实
10. **dex 039 与 minSdk 26 的版本-平台匹配 — 未核实（待澄清）**：dex 039 是 Android 9（API 28）引入，旧版 ART 遇到高于自身支持的 dex 版本可能拒绝；用户真机 SDK 36 不受影响，但目标含 Android 8.x 设备时须确认 dex 039 是否被其 ART 接受，或改发 dex 038
11. invoke-polymorphic / invoke-custom 等 opcode 细节 — 未核实（一期已避开）
12. 字段/方法引用的运行时解析语义 — 未核实

---

## 对后续阶段的影响

1. **Java 子集边界（第 2/3 阶段）**：方案 B 先行覆盖 70.4%（2,115/3,005），以行内单表达式为主，是可行的过渡形态；但第 3 阶段的方案 A 若要覆盖九成以上，除表达式/调用/赋值/return/if/局部变量外，必须接 try-catch（270 处，9.0%）与匿名类/lambda（99 处，3.3%），否则即使其余形态全接，上限也只有约 87.7%；生命周期覆写（32 处，1.1%）量小但只能由 A 接。另须注意 49 处 @code 块是跨结绳语句的 Java 片段（括号不平衡），Java 子集前端不能假设每个 @code 块都是完整、可独立解析的 Java 单元，须按“片段”处理或要求配对闭合；设计文档 §3.2 的子集边界须按此修订（补 try-catch 与匿名类两项，并写明片段处理规则），且 1,014 这个总数在设计文档里须订正为 3,005。
2. **绑定过滤表（第 1 阶段）**：目标 AAR 的 class major 全在 51/52，过滤表阈值定为 major > 52 即报错，覆盖全部现有目标包零误报；R.txt 的 Chromium 正则在本目标集上 100% 成立（15,114/15,114），第 1 阶段的类文件读取器与 R.txt 读表可直接按此正则实现，不必再留“格式未定”的分支；但 class major ↔ API 级别的官方对照表仍未核实，过滤表只按 major 数值设限，不按 API 级别设限。将来引入 major 53+ 的包须先重跑 P0-2 再上调阈值。
3. **DEX 发射器最小集（第 2 阶段）**：推断集在结构层面成立——10 节存在、field_ids 与 type_list 为 0 缺省、call_site_ids/method_handles/注解/static_values/debug_info/link_data 缺省均符合设计预期，正式发射器可按此最小集先行，第 2 阶段不必先补 debug_info 与注解（回调载体类需 `@JavascriptInterface` 等运行期注解时再补）；但“可加载”仍是推断不是结论，第 2 阶段开工前须先跑通真机 V1–V5（最小 DEX 装包加载调通），否则发射器是在未经证实的地基上盖楼。另须在第 2 阶段前澄清 dex 039 与 minSdk 26 的匹配：若目标含 Android 8.x 设备，须确认 dex 039 是否被其 ART 接受，或改发 dex 038；用户真机 SDK 36 不影响本次真机验证。
4. **第 1 阶段可直接开工的部分**：前端 + IR + 原生后端不依赖上述未核实项；@code 在第 1 阶段只接方案 B 的调用表达式子集（覆盖 70.4%），其余形态在第 1 阶段报“暂不支持”而非静默错编，待第 3 阶段方案 A 再接；jar/aar 绑定读取器按 major ≤ 52 与 R.txt 正则实现。

---

## 文件清单（全部在 `stage0-probes/` 内，未提交、未推送）

| 目录 | 文件 |
|---|---|
| `stage0-probes/` | `STAGE0-PROBE-REPORT.md`（本报告） |
| `stage0-probes/code-shape/` | `count_code_shapes.py`、`code-shape-counts.json`、`code-shape-counts.csv`、`CODE-SHAPE.md` |
| `stage0-probes/aar-survey/` | `survey_aar.py`、`aar-survey.json`、`aar-survey.csv`、`AAR-SURVEY.md` |
| `stage0-probes/min-dex/` | `emit_min_dex.py`、`verify_min_dex.py`、`classes.dex`、`emit.log`、`verify.log`、`MIN-DEX.md` |
| `stage0-probes/section-set/` | `check_section_set.py`、`check_section_set.log`、`SECTION-SET.md` |

复现命令（均在仓内，全部通过；P0-1 脚本重跑 md5 与首次一致，P0-3 重跑 SHA-256 一致）：

```sh
python3 stage0-probes/code-shape/count_code_shapes.py
python3 stage0-probes/aar-survey/survey_aar.py
python3 stage0-probes/min-dex/emit_min_dex.py
python3 stage0-probes/min-dex/verify_min_dex.py
python3 stage0-probes/section-set/check_section_set.py
```

## 工作树状态

分支 `stage0-probes`，基底 commit `221c30e`，未提交、未推送；`git status` 仅显示 `stage0-probes/` 为未跟踪新增目录，无其他改动，未动 Aster、AsterUI-cn-s1s2、系统能力第 0/1 段、结绳插件。
