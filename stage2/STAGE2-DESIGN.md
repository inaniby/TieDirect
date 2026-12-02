# TieDirect 第 2 阶段设计：直接 DEX 后端第 1 阶段 + 权限流

- **基底**：`main @ c862f21`（第 1 阶段已合入：前端 + IR + 原生后端，问候 APK 真机 V1/V2 过，全量 506/506）
- **分支**：`stage2-dex-permissions`（从 main 建；本文档是该分支的唯一新增文件）
- **依据**：`docs/TIEC-DIRECT-COMPILER-DESIGN.md`（523 行，§0–§9，总纲）；`stage1/STAGE1-DESIGN.md`（2,680 行，§0–§11 + 附录 A–C，本文档的版式模板）；`stage1/STAGE1-REPORT.md`（第 1 阶段报告，遗留项与 D-INT-26 见该报告）；`stage1/DECISIONS.md`（已拍板决定）；`stage0-probes/STAGE0-PROBE-REPORT.md`（第 0 段探针报告）
- **性质**：只出设计，不写实现代码、不提交、不推送、不动其他项目。F2=A 不变（应用代码走原生 `.so`，DEX 只含编译器生成的载体类）；不转译代码；C++17；分模块实现；版本号仍是 `0.0.1-dev`。
- **合规**：安卓基本库是 GPLv3，只学设计，绝不复制、翻译 `.t` 源码；本设计文档中的示例均为按语法形状自写，引用 `.t` 只写文件名 + 行号 + 形态分类，不贴源码行。

---

## §0 总则与已定前提

### 0.1 方向（一句话）

第 2 阶段让编译器第一次产出真正的 `classes.dex`：DEX 里只有编译器按固定模板生成的回调载体类（权限结果转发、Activity 结果转发、广播接收器），应用代码仍走原生 `.so`；同时打通权限申请全流程（申请 → 系统弹窗 → 回调 → 事件块执行），并把第 1 阶段的事件分发器从桩做成真的、把返回键（V4）修好。

### 0.2 已定前提（用户定，不再讨论）

| 前提 | 来源 |
|---|---|
| F2=A：应用代码走原生 `.so`，DEX 只含回调载体类 | 总纲 §5.5、§8.2 F2；用户 2026-12-01 定 |
| 不转译代码：不生成 Java/Kotlin 源码再交别的编译器 | 用户 2026-12-01 定；总纲 §0 原则 1 |
| 接受 dex，但必须是编译器直接发 DEX | 用户 2026-12-01 19:04 定 |
| 分模块实现，不做单文件 | 用户 2026-12-01 20:27 定；总纲 §2.5 已改 |
| 版本号从 `0.0.1-dev` 开始，`0.1.0` 留给以后的稳定版 | 用户 2026-12-01 22:04 定 |
| 问候程序退化（V3 挂起，屏幕文字归第 4 阶段） | 用户 2026-12-02 01:28 定（设计 §8.1 / 第 1 阶段 §11 第 33 条） |
| V4 修复“先放着”（第 1 阶段尾不修） | 用户 2026-12-02 01:44 定；是否进第 2 段见 §5 与 §11 P2-2 |
| 第 1 阶段按退化形态通过：V1/V2 过 + V3 已退化 + V4 未过（已往后放）+ V5 待定 | 第 1 阶段报告“真机实测结果” |
| minSdk 26 / targetSdk 35 | 总纲 §8.3 Q4；第 1 阶段问候工程已按此验证 |

### 0.3 第 0/1 阶段结论对本设计的影响（直接引用，不重测）

| 结论 | 来源 | 对第 2 阶段的影响 |
|---|---|---|
| 最小 DEX 448 字节，SHA-256 `77abb901…2e89`；发射器自验 75/75、独立校验 97/97、section 核查 56/56；但“可加载”未证实（主机无 dexdump/d8/dex2oat/ART/adb） | 第 0 段 P0-3/P0-4 | 第 2 段开工门禁 W0：先把这只最小 DEX 装包上真机跑通（§9.1），再开 W1；发射器按探针的布局与自验清单实现，不另发明最小集 |
| 最小 section 集：10 节存在，`field_ids` 与 `type_list` 为 0 缺省可接受；`call_site_ids`/`method_handles`/注解/`static_values`/`debug_info`/`link_data` 缺省符合设计预期；类无 `<init>` | 第 0 段 P0-4 | 第 2 段载体类**有**字段（`mNativeHandle`）与带参方法，故 `field_ids` 与 `type_list` 不再缺省；其余缺省项仍缺省（§2.4） |
| dex 039 是 Android 9（API 28）引入，Android 8.x 的 ART 可能拒收；用户真机 SDK 36 不受影响 | 第 0 段 P0-4 未核实清单第 10 项 | 本设计提案改发 dex 038（S2-N6），已定（§11 P2-1，2026-12-02 07:51）；见 §2.9 |
| 目标 AAR 48 个、class 3,591 个、major 只在 51/52；过滤表 major > 52 即报错；R.txt 15,114 行符合率 100% | 第 0 段 P0-2 | 第 2 段绑定读取器沿用该过滤表；平台绑定源另见 §6.7（android.jar） |
| `@code` 总数 3,005（不是 1,014）；方案 B 先行覆盖率 70.4% | 第 0 段 P0-1 | 与第 2 段无关（@code 方案 A 是第 3 段）；总数订正已登记在第 1 阶段附录 B-1，本设计不再重复登记 |
| `backend-dex/` 第 1 阶段只留桩（`dex_stub.cpp`，`emit_dex()` 报 TD-N-401）；`build-apk` 不含 `.dex`，不留“空 DEX”假产物 | 第 1 阶段 §1.2.8 | 第 2 段把桩换成真实现（§1.2.1）；桩的接口（`DexBackend` 构造、`DexFile` 结构）原样保留，只换实现 |
| native 方法导出形态已定：`Java_<包>_<类>_<方法>`、静态注册、签名 `(JNIEnv*, jobject, jlong, jint, …)`、中文方法名不直接进导出符号 | 第 1 阶段 §4.6 | 第 2 段载体类直接按名链接，不需要 IR 或 `.so` 改结构（§2.3） |
| `td_event_register` / `td_event_fire` 是桩（接受调用、什么都不做）；事件块降为独立 IRFunc + 注册项 + 分发表（编号按类内声明顺序从 1 起） | 第 1 阶段 §3.8 #2、`src/runtime/td_runtime.c` | 第 2 段把分发器做成真的（§5.2 另见 §4）；IR 结构不动 |
| Manifest 侧预留检查：C4 载体类在 DEX 里缺失（MFT-341）、C5 组件指向不存在的类第 2 段起改为报错、C9 DEX 与 `hasCode` 不一致（MFT-342）；第 1 阶段三项恒跳过 | 第 1 阶段 §6.4 | 第 2 段三项全部启用（§6.4） |
| `hasCode=false`，包内无 `classes.dex`；`verify-apk` 8 项全 ok（含“.so 动态依赖”） | 第 1 阶段报告 | 第 2 段翻转为 `hasCode=true` + 包内有 `classes.dex`；`verify-apk` 变 9 项（§7.5） |
| D-BE-12：JNI 缓存槽 `.bss` 尚未发射 | 第 1 阶段报告遗留项第 2 条 | 进第 2 段（§4 第 1 项；S2-N33） |
| D-INT-26：返回键不会退出（无事件循环）；Aster 现成做法已查到（`ALooper_prepare` + `AInputQueue_attachLooper` + `aui_on_input` 回调，`AKEYCODE_BACK=4` → `ANativeActivity_finish`，带防重复标志） | 第 1 阶段报告 D-INT-26 | 是否进第 2 段见 §5（已定：进；§11 P2-2，2026-12-02 07:51） |
| D-CLI-3：`verify-apk` 7 项实现仍在 CLI，未迁入 `packaging/apk_verify.*`（7 项 vs 5 项映射未定）；D-CLI-7：RSA 验签数学未接入 CLI | 第 1 阶段报告遗留项 | 见 §4 第 4/5 项；迁移映射表见 §6.5 |
| D-CLI-4：CLI 硬编码 4 个已 seeded 能力名，待 `capabilities.def` 定为唯一表 | 第 1 阶段报告遗留项 | 进第 2 段（§4 第 6 项；S2-N28）。`capabilities.def` 文件本身第 1 阶段已存在（4 行），缺的是“唯一表”的接线 |
| DEP-1：`@外部依赖库` 仍传空表 | 第 1 阶段报告遗留项 | 进第 2 段（§4 第 7 项；S2-N32） |
| D-CLI-12：debug + `--no-sign` 目前仍签名 | 第 1 阶段报告遗留项 | 进第 2 段（§4 第 8 项；S2-N29） |
| D-INT-3：导入文件语言继承未接线 | 第 1 阶段报告 D-INT-3 | 往后放（§4 第 3 项；S2-N34） |
| 方法体内事件块：sema 已检查，HIR 静默丢弃 | 第 1 阶段报告遗留项第 7 条 | 进第 2 段：定为报错（§4 第 2 项；S2-N25） |
| lexer 黄金 7/8、parser 黄金 8/12，未及第 1 阶段 §8.2 目标 | 第 1 阶段报告遗留项第 9 条 | 进第 2 段关账（§4 第 9 项；S2-N35） |
| D-OPEN-1：包名派生规则文本与 §7.2 示例矛盾，现行按规则文本 | 第 1 阶段报告遗留项第 10 条 | 进第 2 段（§4 第 10 项；S2-N36） |
| dex 版本基线（第 1 阶段 §11 第 7 条，原待拍板）：(a) 维持 039（minSdk 实为 28，与 Q4 冲突）、(b) 改发 038、(c) 按目标设备分开发 | 第 1 阶段 §11 第 7 条 | 原样带入本设计 §11 P2-1，已定（b）038（2026-12-02 07:51） |

### 0.4 输入来源与冲突裁决（S2-S1–S2-S10）

| # | 裁决 | 内容 |
|---|---|---|
| S2-S1 | 总纲优先 | 总纲（设计文档）与第 1 阶段设计冲突时，以总纲为准；第 2 阶段设计只细化总纲，不改总纲方向。例外见 S2-S2（须同步回总纲的差异登记在附录 B）。 |
| S2-S2 | “不替 Activity”的澄清 | 总纲 §6.2 称选项 A 分工下“DEX 只带载体类，不替 Activity”。第 2 段的权限/返回数据回调只能由 Activity 子类接住（NativeActivity 不转发这两个回调，见 §2.2 的论证），故载体形态定为“编译器生成的 `NativeActivity` 子类”。裁决：子类仍属载体类（模板生成、无应用逻辑、不承载业务代码），应用 Activity 的角色仍由 NativeActivity 派生类承担，不违 F2=A；总纲该句补一笔澄清（附录 B-2）。 |
| S2-S3 | 第 1 阶段设计优先于草稿 | 第 1 阶段设计已定稿的接口（`DexBackend` 构造、`DexFile`、`ManifestDecl`、诊断码前缀）第 2 段原样沿用，不另起接口；改动只发生在实现侧。 |
| S2-S4 | 探针结论优先于推断 | 凡第 0 段探针已实测的数字（最小 DEX 布局、自验清单、major 分布、R.txt 正则），第 2 段直接引用，不重测、不改口径；凡探针标注“未核实”的项，第 2 段要么闭合（§2.9 的 dex 版本、W0 的“可加载”），要么原样登记为未核实，不写成已证实。 |
| S2-S5 | fail-closed 贯穿 | 与第 1 阶段同一哲学：DEX 发射后先自验再写盘（总纲 §0 原则 5）；载体类缺失、native 方法缺失、`hasCode` 与 DEX 不一致、引用计数超限，一律编译期/打包期报错，不产半成品 APK。 |
| S2-S6 | 诊断码只加不改 | 第 1 阶段附录 A 的全部诊断码（码与含义）第 2 段不动；新增只加新码（TD-D-xxx、MFT-343/344、PKG-446/448/449、CLI-301/302），不复用、不改义。预留码（MFT-341/342、PKG-447）按预留时的含义启用。 |
| S2-S7 | 第 2 段不碰第 1 段的通过项 | 问候程序、问候 APK（`558b858c…`）、全量 506 套件的期望输出，第 2 段不改；第 2 段的新增只加套件、不改旧套件的通过标准（旧套件回归须全绿，见 §8.5）。 |
| S2-S8 | 用户是真机验证者 | 与第 1 阶段一致：V3 截图、权限弹窗的允许/拒绝操作、广播发送，均由用户在真机上执行；边聊只核对日志与返回值。 |
| S2-S9 | 暂缓定的第 1 阶段 §11 条目 | 31 条“按提案先行”的条目中，与第 2 段有关的 6 条带入本设计 §11（P2-1、P2-4、P2-5、P2-6，另加 P2-3/P2-7/P2-8 三条新增）；其余 25 条仍按第 1 阶段提案先行，第 2 段不碰（清单见 §11 末尾）。 |
| S2-S10 | 决策编号 | 本设计的新定事项编号为 S2-N1–S2-N40（§10）；已拍板编号为 P2-1–P2-8（§11，2026-12-02 07:51 全按推荐定）。正文引用一律用编号，不用“第 X 条”这种易漂移的写法。 |

### 0.5 诊断码总规则（全编译器通用，沿用第 1 阶段 §0.5）

- 形态：`<域>-<三位数字>`（如 `TD-D-102`、`MFT-341`）；域与第 1 阶段一致（`TD-F` 前端、`TD-I` HIR/IR、`TD-N` 原生后端、`BND` 绑定、`DT` `.d.t`、`MFT` Manifest、`PKG` 打包、`CLI` 命令行），第 2 段新增一个域：**`TD-D`（直接 DEX 后端，含载体模板与 DEX 校验）**。
- 规则：诊断输出只比对“错误码 + 文件:行:列”（消息正文不比对——文案可改，码与位置不可改）；首错优先（`diagnose` 只报首错）；“暂不支持”类一律写明阶段号（如“第 3 阶段交付”)，不写含糊的“以后支持”。
- 第 2 段新增码表见附录 A；第 1 阶段附录 A 的码表全文有效，不重复抄录。

---

## §1 分模块布局

### 1.1 目录树（只列第 2 阶段新增/改动的模块，其余沿用第 1 阶段 §1.1）

```
src/
├── backend-dex/             # 第 2 阶段：桩换成真实现（第 1 阶段只留 dex_stub.cpp）
│   ├── dex_backend.h/.cpp   # 驱动：CarrierSet → DexFile（沿用第 1 阶段的 DexBackend 接口）
│   ├── dex_emit.h/.cpp      # 文件布局发射（写盘前自验，不过即不写盘）
│   ├── dex_verify.h/.cpp    # 独立校验（零共用代码，模型是第 0 段 verify_min_dex.py 的 97 项检查）
│   ├── dex_debug.h/.cpp     # debug_info_item 状态机 + 行号映射文件
│   └── carrier_templates.h/.cpp  # 回调载体类模板（权限/Activity 结果/广播接收器）
├── backend-aarch64/         # 改动：D-BE-12（JNI 缓存槽 .bss）+ wrapper 接线（输入泵初始化、回调赋值）
├── runtime/                 # 改动：td_runtime.c — 事件分发器做实、输入泵、权限 JNI 调用、JNI 缓存初始化
├── manifest/                # 改动：组件合并扩展、AAR 清单合并扩展、capabilities.def 唯一表、MFT-341/342/343/344
├── packaging/               # 改动：verify-apk 内迁（V-S6/V-S7）、--no-sign、DEX 进包、v1 RSA 验签
├── cli/                     # 改动：verify-apk 变薄 wrapper、能力名校验走 capabilities.def
├── binding/                 # 改动：DEP-1 接线（@外部依赖库 → BindingTable::load）+ 平台绑定源（android.jar）
├── sema/                    # 改动：方法体内事件块报 TD-F-312；权限 API 的 builtin 决议
└── stdlib/                  # 改动：活动.t — 加三个 @虚拟事件与四个权限/广播方法（只加声明与 builtin 映射，不加新类）
tests/
├── dex/                     # 新增：发射器、自验、独立校验、debug_info、载体模板
├── runtime/                 # 新增：事件分发器、输入泵（主机可测部分）、权限状态机
├── permission/              # 新增：权限流端到端（主机形态）与演示程序
├── manifest/                # 扩展：组件/AAR 合并、能力表单一化
├── packaging/               # 扩展：V-S6/V-S7、--no-sign、v1 RSA 验签
├── cli/                     # 扩展：verify-apk 9 项、能力名校验
├── lexer/ parser/           # 补黄金：lexer +1、parser +4（关账第 1 阶段遗留）
└── binding/                 # 扩展：DEP-1 接线、平台绑定源发现
examples/
└── permission-demo/         # 新增：第 2 阶段端到端锚点（权限演示程序，见 §8.1）
```

### 1.2 各模块的改动、职责与对外接口

#### 1.2.1 `src/backend-dex/`——直接 DEX 后端（本阶段的主角）

| 模块文件 | 职责 | 对外接口 |
|---|---|---|
| `dex_backend.h` / `.cpp` | 驱动：接 `CarrierSet`（载体类模型）+ `BindingTable`，产 `DexFile`；引用计数器（方法/字段引用数，超 65,536 即报错 TD-D-102/103）；dex 版本基线（038，已定，P2-1） | `DexBackend::emit_dex()`（沿用第 1 阶段接口；S1 桩：报 TD-N-401；S2：真实现。构造参数不变：`(const IrModule&, const BindingTable*, Diagnostics&)`，载体模型由驱动在 `emit_dex()` 内从 IR 事件表 + `ManifestDecl` 现算，不另加构造参数——接口冻结，见 S2-S3） |
| `dex_emit.h` / `.cpp` | 文件布局发射：header → string_ids → type_ids → proto_ids → field_ids → method_ids → class_defs → data → map_list；id 表排序与去重；checksum（Adler-32）与 signature（SHA-1）；写盘前自验（§2.5） | `emit_dex_bytes(const CarrierSet&, const BindingTable&, DexEmitStats*)`；`DexEmitStats{method_ref_count, field_ref_count}` 供 `--verbose` 与 `verify-apk` 打印 |
| `dex_verify.h` / `.cpp` | 独立校验：与发射器零共用代码；逐项核对 header/各 id 表排序/去重、`class_defs` 顺序、map_list、checksum/SHA-1、code_item 结构、debug_info 可解析性；不过即报错 TD-D-115 | `verify_dex_bytes(const std::vector<uint8_t>&, Diagnostics&)`；测试用的“坏 DEX”夹具由本模块的测试目录提供 |
| `dex_debug.h` / `.cpp` | `debug_info_item` 状态机发射（§2.7）与行号映射文件写出（`.tie/line-map.txt`，不进 APK） | `emit_debug_info(method, positions)`；`write_line_map(path, entries)` |
| `carrier_templates.h` / `.cpp` | 载体类模板：按 `CarrierSet` 生成三个载体类的类模型（方法体为固定 Dalvik 指令序列，见 §2.2）；模板名、父类、接口、方法签名、字段（`mNativeHandle`）全部由本模块定 | `CarrierSet build_carriers(const IrModule&, const ManifestDecl&, const BindingTable&, Diagnostics&)`；`CarrierClass{ binary_name, super_name, interfaces, fields, methods{ name, descriptor, access, code: vector<uint16_t>, debug_line } }` |

```cpp
namespace tiedirect {

// 载体类模型：DEX 发射器的输入（不是 IR；应用类不进 DEX，F2=A）。
struct CarrierMethod {
  std::string name;            // 如 "onRequestPermissionsResult"
  std::string descriptor;      // 如 "(I[Ljava/lang/String;[I)V"
  uint32_t access_flags = 0;   // ACC_PUBLIC 等（DEX 值，总纲 §5.2）
  std::vector<uint16_t> code;  // 固定模板的方法体（16 位码元序列）
  uint32_t debug_line = 0;     // 行号：对应 .t 事件声明行（§2.7）
};

struct CarrierClass {
  std::string binary_name;     // 如 "com/example/permissiondemo/TieDirectActivity"
  std::string super_name;      // 如 "android/app/NativeActivity"
  std::vector<std::string> interfaces;
  // 字段：mNativeHandle (J) 一个；其余字段第 2 段不加。
  std::vector<CarrierMethod> methods;  // direct + virtual，分组由发射器定
};

struct CarrierSet {
  std::vector<CarrierClass> classes;  // 第 2 段固定 2 个（§2.2）
  uint32_t dex_version = 38;          // 038（已定，P2-1；039 须改此一处）
};

}  // namespace tiedirect
```

#### 1.2.2 `src/runtime/`——运行时（事件分发器做实 + 输入泵 + 权限 JNI）

| 改动点 | 内容 |
|---|---|
| `td_event_register` / `td_event_fire` 做实 | 注册表：`(handle, class_name, event_no) → fn_ptr`（定长数组 256 项，满即 `td_panic`——注册表满是编译器 bug，不是运行时错误）；`td_event_fire` 按键查表、调处理块函数（签名 `(handle, args_ptr)`，见 S2-N26），返回值按 S2-N27 打包回 `i64`；查不到注册项即 logcat 警告 + 返回 0（不崩溃——事件未订阅时静默丢弃，与第 1 阶段“事件块未订阅报 TD-F-311”的编译期检查互补） |
| 输入泵（D-INT-26，见 §5） | 新增 `td_input_init(ANativeActivity*)`、`td_on_input_queue_created/destroyed`、`td_on_input(fd, events, data)`；BACK 键 → `ANativeActivity_finish`（带防重复标志 `g_td_finished`） |
| 权限 JNI 调用 | 新增 `td_request_permission` / `td_check_permission` / `td_should_show_rationale` / `td_register_receiver`（§3.3）；全部经 `td_jni_env()` 取 `JNIEnv*`（`JavaVM*` 由 `td_input_init` 从 `ANativeActivity->vm` 取——W13 订正（D-INT-41）：NativeActivity 经 `android_dlopen_ext` 加载 .so，VM 从不调 `JNI_OnLoad`，第 1 阶段“`JNI_OnLoad` 保存 `JavaVM*`”的前提已被真机证伪），每次 JNI 调用后检查异常 → `td_last_jni_error`（第 1 阶段 §4.5 的机制） |
| JNI 缓存初始化（D-BE-12） | 新增 `td_jni_init_cache()`：填充 `.bss` 缓存槽（jclass/jmethodID，见 §1.2.3）；由 `td_input_init` 调一次（W13 订正（D-INT-41）：原定由 `JNI_OnLoad` 调——`JNI_OnLoad` 从不跑，改由 `td_input_init` 在 `__td_init` 与创建完毕之前调；只调一次，静态守卫位防重入，与 `__td_init_all` 同形态） |

#### 1.2.3 `src/backend-aarch64/`——原生后端（两处改动）

1. **D-BE-12：JNI 缓存槽 `.bss` 发射**。后端为每个“（类，方法/字段）”缓存项发一个 `.bss` 槽：`__td_jni_cache_<n>`（8 字节指针槽，零初始化）。缓存项的登记表由后端在发射期从两处收集：(a) IR 里的 `call_binding` 节点（第 1 阶段已发 JNI 调用的位置）；(b) 第 2 段新增的运行时权限/广播调用点（由 `td_runtime.c` 的调用表提供登记清单——运行时侧的缓存项由运行时自己登记，后端只发槽，见 §1.2.2 的 `td_jni_init_cache`）。槽的填充时机：`td_input_init` → `td_jni_init_cache()`（W13 订正（D-INT-41）：原写 `JNI_OnLoad` → `td_jni_init_cache()`——`JNI_OnLoad` 从不跑；首次填充，`FindClass` 结果转 `NewGlobalRef` 后存槽；`GetMethodID`/`GetFieldID` 结果直接存槽）。填充失败（类/方法找不到）即 `td_panic`（ fail-closed：缺失的绑定在启动期就炸，不等到调用点）。槽的读取：调用点直接读槽（`ldr xN, [__td_jni_cache_<n>]`），不每次 `FindClass`。
2. **wrapper 接线（`ANativeActivity_onCreate` 生成代码）**：第 1 阶段的 wrapper 只做三件事（建主窗口实例、调 `创建完毕`、返回）。第 2 段加两件：(a) 设 `activity->callbacks->onInputQueueCreated/onInputQueueDestroyed` 指向运行时函数（§5.2）；(b) 调 `td_input_init(activity)`（D-INT-26 已定进第 2 段，P2-2；(a)(b) 都发）。另：主窗口实例句柄建成后立即写入运行时全局句柄（`g_td_activity_handle`，供载体类回调的后备路径，见 §2.3）与载体 Activity 的 `mNativeHandle` 字段（经 JNI `SetLongField`，见 §2.3）。

#### 1.2.4 `src/manifest/`——Manifest 泛化（第 2 段落地）

| 改动点 | 内容 |
|---|---|
| 组件合并扩展 | `@附加清单` 的 `service` / `receiver` / `provider` 节点正式启用（第 1 阶段白名单已有，类缺失只警告 MFT-392；第 2 段起类缺失改为报错 MFT-341，与 C4 合并——第 1 阶段 §6.4 C5 的预定动作） |
| `android:exported` 规则扩展 | 带 `intent-filter` 的 activity / service / receiver 必须显式声明 `android:exported`（Android 12+ 规则；第 1 阶段只对主 Activity 做了 D-INT-23）；缺失即报错 MFT-343（新增，见附录 A） |
| AAR 清单合并扩展 | 第 1 阶段只做 `minSdkVersion` 检查 + `uses-permission` 合并；第 2 段加组件合并（activity/service/receiver/provider）、`uses-feature` 合并、`<queries>` 合并、`<application>` 属性合并（`label`/`icon`/`theme` 等——第 1 阶段记为字符串，值形态不变）；冲突规则：app 优先，AAR 与 app 声明同一组件且不一致时记警告 MFT-344（新增） |
| `capabilities.def` 唯一表（D-CLI-4） | `manifest` 模块提供唯一加载入口 `load_capabilities()`（编译期嵌入 `.def` 内容，不读运行时文件——`tiecc` 换目录仍可用）；`ManifestGen` 与 CLI 共用同一张表；`--capability` 传未知名即报错 CLI-301（附可用名列表） |
| 自查启用 | C4（MFT-341）、C5（并入 MFT-341）、C9（MFT-342）全部启用；自查仍在 ZIP 组装之前跑（第 1 阶段 §6.4 的时序不变） |

#### 1.2.5 `src/packaging/`——打包（verify 内迁 + DEX 进包 + --no-sign + v1 RSA）

| 改动点 | 内容 |
|---|---|
| `verify-apk` 内迁（D-CLI-3） | `packaging/apk_verify.*` 的 V-S1..V-S5 扩展为 V-S1..V-S7：V-S6 = `.so` 动态依赖（现 CLI 独有，下移）、V-S7 = DEX（结构自验 + `hasCode` 一致 + 载体类存在 + 引用计数 < 65,536）；CLI 的 `cmd_verify_apk.cpp` 变薄 wrapper（只负责读文件、调 `verify_apk_file()`、打印 9 项）；映射表见 §7.5 |
| DEX 进包 | ZIP 组装加 `classes.dex` 条目：STORED（不压缩）、4 字节对齐（S2-N10）；`hasCode` 由 `ManifestGen` 按“DEX 是否存在”写 `true`（第 1 阶段写死 `false` 的位置改掉）；无载体类时不产 DEX（问候程序仍无 DEX——载体类只在工程用到权限/广播/返回数据事件时生成；“用到”的判定见 §2.1） |
| `--no-sign`（D-CLI-12） | 语义定稿见 S2-N29；打包跳过 v1+v2+v3 三段签名，ZIP 仍组装；`verify-apk` 的签名三项记 `skip(未签名)` 而不是 FAIL；`build-apk` 日志打警告行 |
| v1 RSA 验签（D-CLI-7 一半） | `verify_apk_bytes` 的 V-S1 接 `BigUint::ModPow`（`packaging/bignum.h:39` 已存在，不另立库）：解析 `.RSA` 的 PKCS#7 → 取签名者证书公钥（RSA）→ 验签 `.SF` 摘要；失败报 PKG-449（新增）。v2/v3 的签名字节验签仍只做摘要对照，延后第 3 段（P2-7） |

#### 1.2.6 `src/cli/`——命令行（薄 wrapper + 校验）

- `cmd_verify_apk.cpp`：删 8 项检查的本地实现（约 400 行），改为调 `packaging/apk_verify.*` 并打印 9 项；退出码规则不变（第 1 阶段 §7.8）。
- `cmd_build.cpp`：`--capability` 的值校验走 `manifest::load_capabilities()`（未知名 CLI-301）；`--no-sign` 与 `--keystore/--cert` 同用即报错 CLI-302。
- `driver.cpp`：`build-apk` 编排加 DEX 一步（IR → `DexBackend::emit_dex()` → `Packaging` 的 `.dex` 参数，第 1 阶段预留的参数位启用）；`--verbose` 新增行见 §7.4。

#### 1.2.7 `src/binding/`——绑定（DEP-1 接线 + 平台绑定源）

- **DEP-1 接线**：`driver` 把 `@外部依赖库` 解析出的包清单（路径、`不打包`、`排除`）传给 `BindingTable::load()`（第 1 阶段传空表）；问候程序无依赖，行为不变。
- **平台绑定源（android.jar）**：编译器读平台 jar 作 framework 类的绑定源（第 2 段只需要 6 个类的方法签名，见 §3.3 的清单）。发现顺序：`--android-jar <路径>` > 环境变量 `TIECC_ANDROID_JAR` > `$ANDROID_HOME/platforms/android-<minSdk>/android.jar` > `$HOME/workspace/aster-tiecode-plugin/tools/android.jar`（本机已验证存在：9,914,912 字节、5,985 条目、含 `android/app/Activity` 与 `android/app/NativeActivity`，`Activity.class` major 52；有效 API 级别待 W10 核实并写入阶段报告——该 jar 未在 MANIFEST 里写 API 级别，`OnBackInvokedDispatcher` 存在说明 API ≥ 33）。找不到即报错 BND-133（W13 订正：附录 A.3 原写 BND-131——BND-131 在第 1 阶段已被定义（“重复类内容不同”），按 §0.5“只加不改”不得复用；平台 jar 找不到改用 BND-133，平台方法签名缺失用 BND-134，见附录 A.3），绝不静默回落手写表（手写表无法逐项对 class 文件校验，违背总纲 §4.2 的校验原则）。D-W9-1（W13 确认写入）：`--android-jar` / `TIECC_ANDROID_JAR` 已设但文件不存在时，立即报 BND-133，不继续往下找（显式指定的路径不存在是配置错误，不是“未找到”——继续找会掩盖拼写错误）。性能基线（W9 实测，单列）：android.jar 整读约 1.5 秒（方法索引 O(n²) 修复前 222,430 ms；修复后 ~1,500 ms，套件内 943 ms，H12 基线参考值 1,456 ms；与“48 包 < 500 ms”不是同一量级，见报告 W9 节）。
- **过滤**：平台 jar 的 class major 同样走 major ≤ 52 的过滤表（第 0 段 P0-2 的阈值）；平台 jar 只读、不打包（其类永不进 DEX——DEX 里只有载体类与应用类，framework 类只以类型/方法引用的形态出现）。

#### 1.2.8 `src/sema/` 与 `src/hir/`——两处小改动

| 改动点 | 内容 |
|---|---|
| 方法体内事件块 → 报错 | sema 遇方法体内的事件块报 `TD-F-312`（新增，见附录 A；文案含修复提示“移到类体”）；HIR 的静默丢弃分支删除（删了之后方法体内事件块在 sema 即被拦住，到不了 HIR）。类体事件块形态不变 |
| 权限 API 的 builtin 决议 | `请求权限` / `权限已授予` / `应显示权限说明` / `注册广播接收器` 四个活动方法按第 1 阶段 `文本.输出` 的决议形态（D-INT-16）决议为 `CallBuiltin`（`td_request_permission` 等）；决议失败（接收者不是活动）按普通方法调用走，找不到即报 TD-F-301（沿用现有码） |

#### 1.2.9 `src/ir/`——不动

第 2 段不需要 IR 改结构（第 1 阶段 §3.9 的保证点逐项成立：载体类不由 IR 生成——由 `carrier_templates.*` 从事件表 + `ManifestDecl` 生成；权限调用是普通 `call_binding`/`CallBuiltin` 节点；事件分发走已有的注册项 + 分发表）。IR 版本号仍为 v1。

#### 1.2.10 `stdlib/活动.t`——只加声明（不加新类）

第 2 段在 `活动.t` 上加：三个 `@虚拟事件`（`申请权限完毕`、`获得返回数据`、`获得广播`）与四个方法（`请求权限`、`权限已授予`、`应显示权限说明`、`注册广播接收器`）。形态见 §3.1。注意：这是标准库的最小增量，不是第 4 阶段的标准库重写；新增声明须走 `.d.t` 校验的同一思路——方法签名逐项对 android.jar 核对（§3.3 的清单），对不上即编译期报错。

### 1.3 依赖图（第 2 段增量）

```
                    CarrierSet (carrier_templates.*)
                           │
              ┌────────────┴────────────┐
              ▼                         ▼
        dex_emit.* ──► DexFile ──► dex_verify.*（独立）
              │                         │
              └──────► DexEmitStats ────┘
                           │
IR 事件表 + ManifestDecl ──┤
                           ▼
              driver ──► Packaging (.dex 参数启用)
                           │
              ┌────────────┼────────────┐
              ▼            ▼            ▼
        ManifestGen  apk_verify.*  signer (--no-sign)
         (hasCode)   (V-S6/V-S7)   (v1 RSA: bignum)

td_runtime.c ◄── td_input_init (JavaVM* 取自 ANativeActivity->vm + td_jni_init_cache；W13 订正：JNI_OnLoad 从不跑）
     │  ▲
     │  └── td_event_fire ←── Java_* 转发函数（.so 导出）
     │
     └── td_request_permission 等 ──► JNI ──► Activity/载体类

binding: BindingTable::load( @外部依赖库 + android.jar 平台源 )
```

新增依赖禁令（第 1 阶段 §1.3 的白名单续）：`dex_verify.*` 不得 include `dex_emit.*`（零共用代码是独立校验的前提）；`carrier_templates.*` 不得读 `.t` 源码（只消费 IR 事件表 + `ManifestDecl`）；`td_runtime.c` 不得依赖任何 C++ 头文件（保持纯 C，可被 NDK clang 与宿主 gcc 双编）。

### 1.4 模块间交接的数据结构（第 2 段新增）

| 结构 | 生产者 | 消费者 | 说明 |
|---|---|---|---|
| `CarrierSet` | `carrier_templates.*` | `dex_emit.*`、`ManifestGen`（组件名）、`manifest_check`（MFT-341 的期望类表） | 载体类模型（§1.2.1）；第 2 段固定 2 个类 |
| `DexEmitStats` | `dex_emit.*` | `driver`（`--verbose`）、`verify-apk`（V-S7 的计数对照） | `{method_ref_count, field_ref_count, dex_bytes, dex_version}` |
| `PermissionRequest`（运行时结构） | `td_request_permission` | 权限状态机（§3.2） | `{request_code, permission, handle, event_no, state}`；定长 16 槽 FIFO |
| `TdEventArgs` 约定 | 各事件的转发函数 | IR 生成的处理块函数 | 事件专属结构体指针（§5.2 的分发器调用约定）；每种事件一个结构体定义，见 §3.2/§5.2 |

---

## §2 DEX 第 1 阶段细化

### 2.1 总形态（先定七条）

1. **输入不是 IR 应用类**：第 2 段 DEX 发射器的输入是 `CarrierSet`（载体类模型，§1.2.1），不是 `IrModule` 的应用类。应用代码仍在 `.so`（F2=A）。`DexBackend` 的构造签名不变，`emit_dex()` 内部先调 `build_carriers()` 再发射。
2. **载体类只在需要时生成**：“需要”的判定：工程用到以下任一事件/调用时生成对应载体类——`#申请权限完毕` 或 `请求权限` 调用 → `TieDirectActivity`；`#获得返回数据` → `TieDirectActivity`（同一类）；`#获得广播` 或 `注册广播接收器` 调用 → `TieDirectReceiver`。问候程序三者都不用，故问候 APK 第 2 段仍无 DEX（回归基线不变，见 S2-S7）。
3. **单 DEX 先行**：只产 `classes.dex` 一个文件；引用计数器实时计数，方法/字段引用数任一超 65,536 即报错 TD-D-102/103（不分包、不静默截断；multidex 是第 3 段，总纲 §5.7）。
4. **dex 版本 038**（已定，P2-1；S2-N6）：`dex\n038\0`。第 2 段只用基础指令（`const-string`、`return-*`、`invoke-*`、`move-result*`、`iget/iput`、`new-instance`），038 全部覆盖；038 覆盖 minSdk 26 的 Android 8.x 设备，039 会排除它们。
5. **发射器 C++ 全新实现**：不复用第 0 段的 Python 探针代码（语言不同）；探针的布局顺序、最小 section 集、自验清单（75 项）、独立校验形态（97 项）照搬为 C++ 实现的规约（S2-N5）。
6. **调试信息默认生成**（§2.7），`--release` 可关闭；行号映射文件写 `.tie/line-map.txt`，不进 APK。
7. **DEX 里的类全是编译器生成的**：无应用类、无第三方类、无手写 Java 类；`@指代类` 的类不生成 `class_def`（总纲 §5.4——它们在绑定表里）。

### 2.2 载体类模板三件套（形态定稿）

#### 2.2.1 为什么必须是 Activity 子类（论证，第 2 段最关键的设计判断）

权限结果与 Activity 结果的回调入口是 `Activity.onRequestPermissionsResult` 与 `Activity.onActivityResult`——只有**发起请求的那个 Activity 实例**才会收到回调。应用的 Activity 是 `android.app.NativeActivity`，而 NativeActivity 没有覆写这两个方法（它的覆写只覆盖生命周期与输入队列相关的回调）；从原生侧经 JNI 调 `requestPermissions` 可以发出请求，但结果无处可去——没有任何现成的 NativeActivity 槽能接住它。

因此第 2 段的载体形态是：**编译器生成一个 `NativeActivity` 的子类作为应用的 Activity**，子类只覆写两个方法、只做转发，不承载任何应用逻辑：

```
类 TieDirectActivity : android.app.NativeActivity     // DEX 里的类，模板生成
  字段 mNativeHandle : 长整数                            // 原生对象句柄（见 §2.3）
  方法 onRequestPermissionsResult(请求码: 整数, 权限: 文本[], 结果: 整数[]): 空
    超级.onRequestPermissionsResult(请求码, 权限, 结果)   // 先调 super（S2-N7）
    本地转发.权限结果(mNativeHandle, 请求码, 权限, 结果)  // native static 方法
  方法 onActivityResult(请求码: 整数, 结果码: 整数, 数据: 意图): 空
    超级.onActivityResult(请求码, 结果码, 数据)
    本地转发.活动结果(mNativeHandle, 请求码, 结果码, 数据)
```

- **与总纲 §6.2 的关系**：总纲称“DEX 只带载体类，不替 Activity”。本设计的裁决（S2-S2）：子类仍属载体类——它由编译器按固定模板生成、无应用逻辑、应用代码仍在 `.so`；它“替”的是回调接住点，不是 Activity 的角色。附录 B-2 登记该澄清。
- **Manifest 的变化**：主 Activity 的 `android:name` 从 `android.app.NativeActivity` 改为生成的子类二进制名（如 `com.example.permissiondemo.TieDirectActivity`）；`meta-data android.app.lib_name` 仍指 `.so` 名；其余属性（`exported`、`configChanges`、`launchMode`、`screenOrientation`）不变。`verify-apk` 的“主 Activity 存在”检查改为按子类名核对。
- **为什么不用独立的 helper 类**：helper 类收不到 Activity 回调——回调只发给 Activity 实例。任何“helper 类 + 注册”的方案都绕不开“谁是 Activity”这一问；子类是唯一不改应用结构（仍是 NativeActivity 派生、仍是同一个 `.so` 入口 `ANativeActivity_onCreate`）的解法。这是游戏引擎的通行做法，不是 TieDirect 的发明。
- **包名**：载体类进**应用包**（包名取工程配置，S2-N1），类名固定 `TieDirectActivity` / `TieDirectReceiver`。应用自有同名类即报错 TD-D-104（S2-N40），不静默改名（改名会让 Manifest 与 DEX 的类名对应关系不可预测）。

#### 2.2.2 `TieDirectActivity`（权限结果转发 + Activity 结果转发）

| 方法 | 描述符 | 方法体（固定模板，Dalvik 指令序列） |
|---|---|---|
| `<init>()` | `()V` | 调 super `<init>`（`invoke-direct`）；`return-void`。第 2 段的载体类**有**构造器（第 0 段最小 DEX 无构造器是探针的简化，不是规范） |
| `onRequestPermissionsResult` | `(I[Ljava/lang/String;[I)V` | `invoke-super`（调 `android/app/NativeActivity.onRequestPermissionsResult`，S2-N7）→ `iget` 取 `mNativeHandle` → `invoke-static` 调 native 转发 `Java_<包>_TieDirectActivity_nativeOnPermissionResult(JNIEnv*, jclass, jlong, jint, jobjectArray, jintArray)` → `return-void` |
| `onActivityResult` | `(IILandroid/content/Intent;)V` | 同上形态：`invoke-super`（`android/app/Activity.onActivityResult`）→ `iget` → `invoke-static` 调 `nativeOnActivityResult(JNIEnv*, jclass, jlong, jint, jint, jobject)` → `return-void` |
| `nativeOnPermissionResult` | `(J I [Ljava/lang/String; [I)V` | `native` 方法，`code_off` 为 0（总纲 §5.4）；实现在 `.so`（§2.3） |
| `nativeOnActivityResult` | `(J I I Landroid/content/Intent;)V` | 同上，`native` 方法 |

- **字段**：`mNativeHandle: J`（private，非 static）。第 2 段载体类的唯一字段。
- **行号**：两个覆写方法的 `debug_line` 取对应 `@虚拟事件` 的声明行（`申请权限完毕` / `获得返回数据` 在 `活动.t` 里的行号，见 §2.7）。
- **访问标志**：类 `ACC_PUBLIC`；覆写方法 `ACC_PUBLIC`；native 方法 `ACC_PUBLIC | ACC_STATIC | ACC_NATIVE`（`0x109`）；构造器 `ACC_PUBLIC | ACC_CONSTRUCTOR`（`0x10001`）。

#### 2.2.3 `TieDirectReceiver`（广播接收器）

| 方法 | 描述符 | 方法体 |
|---|---|---|
| `<init>()` | `()V` | 调 super `<init>`；`return-void` |
| `onReceive` | `(Landroid/content/Context;Landroid/content/Intent;)V` | `iget` 取 `mNativeHandle` → 从 `Intent` 取 action（`invoke-virtual android/content/Intent.getAction()Ljava/lang/String;`）→ `invoke-static` 调 native 转发 `nativeOnBroadcast(JNIEnv*, jclass, jlong, jstring)` → `return-void`。注意：不调 super（`BroadcastReceiver.onReceive` 是抽象方法，无 super 可调） |
| `nativeOnBroadcast` | `(J Ljava/lang/String;)V` | `native` 方法，`code_off` 为 0 |

- **字段**：`mNativeHandle: J`（同 §2.2.2）。
- **Extras**：第 2 段不取（S2-N19）：`onReceive` 只取 action；extras 忽略并在 logcat 记一行 debug 级日志。Bundle 形态是第 3 段的事。
- **注册形态**：动态注册（`Context.registerReceiver`，S2-N20）。`registerReceiver` 的调用点在原生侧（§3.5），不在 DEX 里。

#### 2.2.4 第 2 段不做的载体类

WebViewClient / WebChromeClient、TTS 监听器（`OnInitListener` / `UtteranceProgressListener`）、悬浮窗监听器、JS 接口类（`@JavascriptInterface`）——全部是第 3 段（总纲 §8 第 3 阶段）。第 2 段的 `carrier_templates.*` 只含上述两个类；模板表是数据（加一个类只加表行，不改发射器）。

### 2.3 载体类 → 原生：native 方法的命名、签名与句柄传递

- **命名**：沿用第 1 阶段 §4.6（`Java_<包>_<类>_<方法>`，下划线转义 `_1`，中文方法名不直接进导出符号——载体类的三个 native 方法名全是 ASCII，`nativeOnPermissionResult` / `nativeOnActivityResult` / `nativeOnBroadcast`，无转义问题）。
- **签名**：`(JNIEnv*, jclass, jlong, jint, …)`——第 1 阶段 §4.6 的形态（`jobject` 参数在此处是 `jclass`，因为三个方法都是 `static native`，S2-N3）。随后是原生对象句柄 `jlong` + 事件编号由运行时按请求码查表得到（见 §3.2，不由 DEX 传——DEX 只传请求码，事件编号是原生侧的注册表概念）。
- **句柄传递（两路，主 + 备）**：
  1. **主路**：载体类的 `mNativeHandle` 字段。主窗口实例建成后（wrapper 内，`ANativeActivity_onCreate`），原生侧经 JNI `SetLongField` 把句柄写进载体实例的字段（载体实例即 Activity 本身：`activity->clazz` 就是 `TieDirectActivity` 实例；Receiver 实例由 `td_register_receiver` 建，建完立即写字段）。字段只写一次，重复写即 logcat 警告（防重复初始化）。
  2. **备路**：运行时全局句柄 `g_td_activity_handle`（wrapper 建实例后即写）。转发函数读字段得 0 时回退到全局句柄；两者都为 0 即 logcat 记 `FATAL` 级一行并丢弃本次回调（fail-closed：不带野句柄进分发器）。
  3. **时序保证**：回调只可能发生在原生侧主动发起的请求之后（权限申请、广播注册都由原生侧发起），而发起点都在句柄写完之后；故字段为空的回调在正常流程里到不了，不存在竞态。备路只是防御性编程，不是时序依赖。
- **注册方式**：显式 `RegisterNatives`（W13 订正，D-INT-45：设计原定“维持静态注册”（S2-N4、§11 P2-4），真机证实静态注册在 NativeActivity 加载路径下是死路——.so 经 `android_dlopen_ext` 加载，ART 按名解析搜不到 `Java_*` 符号，且 `JNI_OnLoad` 从不跑（D-INT-41）。改为 `td_input_init` 里 `td_jni_init_cache()` 之后调 `td_register_carrier_natives()`：对 DEX 里 3 个 static native 方法（access_flags 0x109）先 `GetStaticMethodID` 探查（D-INT-46 订正：`GetMethodID` 只解析实例方法，探静态方法全 miss）再 `RegisterNatives`，直传 C 函数指针；静态导出符号保留（无害）。`JNI_OnLoad` 保留为第二路径（只做缓存初始化备用），不做注册；`JavaVM*` 由 `td_input_init` 从 `ANativeActivity->vm` 取（D-INT-41）。
- **转发函数的实现位置**：三个 `Java_*` 函数由原生后端按第 1 阶段 §4.6 的导出形态发进 `.so`（函数体由后端生成，不是手写 C——函数体做四件事：数组/字符串转换 → 查请求表（权限）或直接取参（广播）→ `td_event_fire` → 返回；转换细节见 §3.3）。链接根已含 `Java_*`（第 1 阶段 §4.8），不用改链接驱动。链接后自验核对 DEX 引用的全部 native 方法在 `.so` 动态符号表中存在，缺失即报 PKG-448（新增码，见附录 A）。

### 2.4 发射器形态（`dex_emit.*`）

- **实现语言与来源**：C++17 全新实现（S2-N5）。规约来源：第 0 段探针（布局顺序、最小 section 集、自验 75 项、独立校验 97 项）+ 总纲 §5.1–§5.3。探针的 Python 代码不复用（语言不同），但探针修过的两个 bug（header 第二段打包偏移、code_item 头格式 `<HHHHII`）记为发射器的回归用例（重蹈即败）。
- **Section 顺序与内容**（第 2 段实际发出的集）：
  `header`（112 字节，magic `dex\n038\0`）→ `string_ids` → `type_ids` → `proto_ids` → `field_ids`（第 2 段**有**：`mNativeHandle` 等字段）→ `method_ids` → `class_defs`（2 个）→ `data`（`string_data_item`、`type_list`（第 2 段**有**：方法参数表与接口表）、`class_data_item`、`code_item`、`debug_info_item`）→ `map_list`。仍缺省：`call_site_ids`、`method_handles`（不用 `invoke-custom`/`invoke-polymorphic`，总纲 §5.3）、注解（第 2 段无运行期必需注解）、`static_values`（无静态字段初值）、`link_data`。
- **id 表排序规则**（总纲 §5.1，发射器必须一次写对）：`string_ids` 按 MUTF-8 解码后的 UTF-16 码点排序、无重复；`type_ids` 按 `string_id` 索引排序；`proto_ids` 先按返回类型、再按参数表字典序；`field_ids` 按（定义类、字段名、类型）；`method_ids` 按（定义类、方法名、proto）；`class_defs` 按父类/接口先于子类（第 2 段的两个载体类的父类都在 DEX 外——`android/app/NativeActivity` 与 `android/content/BroadcastReceiver` 只以 `type_id` 出现，不占 `class_def`，故类间无顺序约束；若将来应用类进 DEX，该规则再启用）。
- **code_item**：4 字节对齐；`registers_size` 按模板方法实际用量定（第 2 段模板方法的寄存器数 ≤ 6，全在 16 个以内，不用 `move/16` 变体）；`ins_size`/`outs_size` 按描述符算（含 `this`）；`tries_size` 为 0（无异常处理——语言无异常机制，总纲 §3.2）；`debug_info_off` 按 §2.7 填（`--release` 时为 0）。
- **checksum 与 signature**：`checksum` = 除 `magic` 与本字段外其余内容的 Adler-32；`signature` = 除 `magic`/`checksum`/本字段外其余内容的 20 字节 SHA-1（复用 `src/common/` 已有的 SHA-256 模块旁的 SHA-1 实现——第 1 阶段 W1 已有 SHA-256；SHA-1 若无则补一个 80 行的独立实现，不引外部库）。
- **引用计数器**：发射期实时累计 `method_ref_count`（`method_ids` 条数）与 `field_ref_count`（`field_ids` 条数）；任一超 65,536 即报错 TD-D-102/103，错误信息附最大的引用来源（第 2 段最大的来源恒为“载体类模板”或“平台绑定引用”，计数本身很小——第 2 段预期方法引用 < 100、字段引用 < 20；计数器是为第 3 段 multidex 探路的脚手架）。

### 2.5 校验（发射器自验 + 独立校验，两层）

| 层 | 位置 | 检查项（第 2 段子集，总纲 §5.3 的落地） | 失败码 |
|---|---|---|---|
| 自验 | `dex_emit.*` 写盘前 | 各 id 表排序且无重复；`class_defs` 无同名重复；`map_list` 条目按偏移排序、不重叠、`map_off` 非零；`type_ids_size`/`proto_ids_size` ≤ 65535；数组类型 ≤ 255 维；方法描述符参数总长 ≤ 255；字符串符合 `SimpleName`/`MemberName`/`TypeDescriptor` 语法；每个方法的控制流可达且有唯一出口（第 2 段模板方法全是直线代码 + `return-*`，检查是平凡的）；`move-result*` 紧跟 `invoke-kind`；`checksum` 与 `signature` 与内容一致 | TD-D-114（附自验项编号） |
| 独立校验 | `dex_verify.*`（零共用代码） | 复核自验的全部结构项（独立实现）；另核：`debug_info_item` 可按状态机完整解码（无截断、无非法操作码）；`code_item` 的 `insns_size` 与实际码元数一致；`class_data_item` 的四组列表各自按索引升序 | TD-D-115（附校验项编号） |
| 打包自查 | `manifest_check`（C4/C5/C9） | 载体类在 DEX 里存在（MFT-341）；`hasCode` 与 DEX 存在性一致（MFT-342）；`@附加清单` 的组件类存在（MFT-341） | MFT-341/342 |
| CLI 自验 | `verify-apk` V-S7 | DEX 结构自验 + `hasCode` + 载体类存在 + 引用计数 < 65,536 | PKG-44x（见 §6.5） |

- **ART 校验器的风险登记**：总纲 §5.3 列出的 ART 严格项（无效控制流、`monitorenter` 不平衡、0 长度参数类型列表、寄存器类型冲突）第 2 段全部规避（无同步块、无 0 参方法——`<init>` 是 `()V`，参数表为空但那是方法描述符的合法形态，不是“0 长度参数类型列表”的违规情形；寄存器类型由模板固定，不存在分叉汇合）。ART 校验器的完整拒绝规则清单仍未核实（第 0 段未核实第 1 项），第 2 段的兜底是 W0 真机门禁 + 权限演示真机 V1–V7（ART 在安装时做 dex2oat 校验，装得上、跑得起来即通过）。

### 2.6 与原生 `.so` 的分工边界（F2=A 不变，再确认一次）

| 东西 | 在哪 | 理由 |
|---|---|---|
| 应用代码（业务逻辑、UI 构造、事件块体） | 原生 `.so` | F2=A |
| 载体类（2 个） | `classes.dex` | 只做转发 |
| 事件分发器（注册表 + 查表 + 调处理块） | 原生 `.so`（`td_runtime.c`） | 分发逻辑是应用语义，不进 DEX |
| 权限状态机（§3.2） | 原生 `.so`（`td_runtime.c`） | 状态是应用状态；DEX 只传原始回调参数 |
| 输入泵（§5） | 原生 `.so`（`td_runtime.c` + wrapper） | NativeActivity 回调的原生侧 |
| JNI 缓存槽（D-BE-12） | 原生 `.so` 的 `.bss` | 方法 ID 缓存是原生侧的 |
| `JNI_OnLoad`（第二路径） | 原生 `.so` | 仅作缓存初始化备用；`JavaVM*` 由 `td_input_init` 从 `ANativeActivity->vm` 取（W13 订正，D-INT-41：NativeActivity 经 `android_dlopen_ext` 加载 .so，VM 从不调 `JNI_OnLoad`） |

### 2.7 行号映射与调试信息取舍

- **取舍**：第 2 段**生成** `debug_info_item`（总纲 §5.6“一期默认生成”，`--release` 可关闭；S2-N9）。理由：载体方法是编译器生成的模板代码，出问题时栈回溯必须能定位到“哪个事件的载体”，而不是一个无行号的 DEX 地址。代价：发射器多一个状态机编码器 + 独立校验多一项解码检查（§2.5）；ART 对 `debug_info` 格式错误敏感，故自验与独立校验都须覆盖它。
- **行号来源**：载体方法的 `debug_line` 取对应 `@虚拟事件` 在 `活动.t` 里的声明行（`申请权限完毕` / `获得返回数据` / `获得广播`）。`<init>` 取载体类模板的“声明行”——模板无 `.t` 行，取 1（并在行号映射文件里标注 `template` 来源，不伪装成 `.t` 行）。
- **状态机编码**：按总纲 §5.6 的规则：`line_start` 取方法首个映射行；行差 ∈ [-4, +10] 且地址差可表示时发特殊操作码，否则先发 `DBG_ADVANCE_PC` / `DBG_ADVANCE_LINE`；方法入口后发 `DBG_SET_PROLOGUE_END`、出口前发 `DBG_SET_EPILOGUE_BEGIN`；最后发 `DBG_END_SEQUENCE`。第 2 段模板方法只有一个映射点（单行），编码退化为“一个特殊操作码 + `DBG_END_SEQUENCE`”——简单到不可能错，但编码器仍按完整状态机实现（第 3 段应用类进 DEX 时复用）。
- **行号映射文件**：写 `<工程>/.tie/line-map.txt`（不进 APK，S2-N9）。格式沿用 tiec 的行号回溯形态（输出名 → 原始符号名、输出行号 → 原始文件与行号），每行一条：`<DEX 类名>.<方法> <DEX 行> -> <文件>:<行>`。`--verbose` 下打印文件路径。
- **原生侧对照**：原生 `.debug_line` 与 DEX `debug_info_item` 消费同一 `IRSourceLoc`（第 1 阶段 §3.9 保证点 7）；第 2 段不需要 IR 补位置信息。

### 2.8 单 DEX 先行（multidex 是第 3 段）

- 只产 `classes.dex`；方法/字段引用数由计数器守门（TD-D-102/103）；超限即报错，不自动分包。
- 分包结果打印（总纲 §5.7 的要求）在第 2 段退化为一行 `--verbose` 输出：`dex: methods=<n>/65536 fields=<n>/65536`（计数器值，供第 3 段分包时对照基线）。

### 2.9 dex 039/038 的闭合（第 0 段未核实第 10 项）

- **现状**：总纲 §5.1 定基线 `dex\n039\0`，Q4 定 minSdk 26；第 0 段未核实 dex 039 在 Android 8.x 是否被 ART 接受；第 1 阶段 §11 第 7 条列入待拍板；本设计 §11 P2-1 已定（b）038（2026-12-02 07:51）。
- **本设计定稿（S2-N6，已定，P2-1）**：改发 dex 038。理由三条：(1) ART 接受不高于自身版本的 dex（038 是 Android 8.0 的原生版本，API 26–36 全接受；039 会排除 API 26–27，与 Q4 的 minSdk 26 冲突）；(2) 第 2 段只用基础指令，038 与 039 在指令集上无差别（无 039 专属 opcode 需求）；(3) 改动点只有一个常量（`CarrierSet.dex_version`，§1.2.1），IR 与模板都不受影响。
- **闭合方式**：P2-1 已定（b）038，发射器按定稿版本发；W0 真机门禁（用户真机 SDK 36）验证“可加载”，API 26–27 设备的覆盖是**设计推断**（ART 版本兼容规则），不是实测结论——阶段报告里须原样写明，不写成“已验证 API 26”。
- **若 P2-1 选 (a) 维持 039**：minSdk 实为 28，Q4 须同步改（工程配置 `minSdk` 默认值 26 → 28，问候工程与权限演示工程的 `minSdk` 同步改，`verify-apk` 的 minSdk 检查口径同步改）；改动点清单见 §11 P2-1 的影响面列。
- **若 P2-1 选 (c) 按目标设备分开发**：第 2 段不做（分发逻辑是打包期的新维度，工作量另计；第 2 段只发一个版本）。

---

## §3 权限流细化

### 3.1 API 形态（`活动.t` 新增声明，见 §1.2.10）

以下形态为自写形状（未抄任何 `.t` 源码行；方法名取自 Android 公开 API 的中文对应，签名按总纲 §6.1 的事件形态定）：

```
类 活动
  @虚拟事件 申请权限完毕(权限名: 文本, 已授予: 逻辑型, 永久拒绝: 逻辑型)
  @虚拟事件 获得返回数据(请求码: 整数, 结果码: 整数, 数据: 文本)   // 数据为 URI 字符串，无数据时为空
  @虚拟事件 获得广播(动作: 文本)

  方法 请求权限(权限名: 文本): 逻辑型        // builtin td_request_permission
  方法 权限已授予(权限名: 文本): 逻辑型       // builtin td_check_permission
  方法 应显示权限说明(权限名: 文本): 逻辑型   // builtin td_should_show_rationale
  方法 注册广播接收器(动作: 文本): 逻辑型     // builtin td_register_receiver
结束 类
```

- **事件的订阅**：三个 `@虚拟事件` 都是生命周期挂接点（总纲 §6.1 的映射表新增两行：`onRequestPermissionsResult → #申请权限完毕`、`onActivityResult → #获得返回数据`、`BroadcastReceiver.onReceive → #获得广播`）；`活动` 属于自动订阅的三类之一（窗口——第 1 阶段 §11 第 20 条提案），用户侧只写事件块，不写 `订阅事件()`（自动订阅清单的定稿见 §11 P2-5）。
- **`请求权限` 的返回值**：真 = 请求已受理（将发事件，或已授权时同步发事件，见 §3.2）；假 = 请求未受理（队列满，S2-N16）。返回值不是授权结果——授权结果只走事件。
- **权限名的形态**：`android.permission.CAMERA` 这类全限定形态；非法形态在语义分析收集时即报错 MFT-301（第 1 阶段 §6.1 的合并规则已定）；权限名**不**要求在绑定表里存在（权限是字符串，不是类）。

### 3.2 申请流程与状态机

```
用户代码：请求权限("android.permission.CAMERA")
   │
   ├─ 权限已授予？ ──是──► 同步触发 #申请权限完毕(权限名, 真, 假)（S2-N15，无弹窗）
   │
   └─ 否 ──► 入队（FIFO，16 槽；满则返回假，S2-N16）
              │
              ├─ 队首发出：JNI 调 Activity.requestPermissions([权限], 请求码)
              │     请求码由编译器按调用点确定性分配（16 位，S2-N22）
              │
              └─ 系统弹窗 → 用户允许/拒绝
                           │
                           ▼
              TieDirectActivity.onRequestPermissionsResult
                           │
                           ▼
              native 转发 → 查请求表（按请求码）→ td_event_fire
                           │
                           ▼
              #申请权限完毕(权限名, 已授予, 永久拒绝)
                永久拒绝 = 已拒绝 且 shouldShowRequestPermissionRationale==假
                           （且已请求过一次——首次请求前该 API 恒为假，不可单独作判定，S2-N17）
```

- **状态**：每权限四态——`未申请` / `已请求（等待回调）` / `已授权` / `已拒绝`（含 `永久拒绝` 标志）。状态存在原生侧的请求表里（`PermissionRequest`，§1.4），不进 IR、不进 DEX。
- **并发**：同一时间只发一个系统弹窗（Android 的行为：多次 `requestPermissions` 调用会排队，但结果回调按请求码区分；本设计在原生侧串行化——队首未完成前不发下一个，避免两个弹窗叠加的不可预测行为）。
- **队首完成判定**：收到该请求码的 `onRequestPermissionsResult` 即完成，出队，发下一个。
- **Activity 被销毁时**：请求表清空（进程内状态，不持久化）；未完成的请求不补发事件（Activity 销毁即应用退出流程，事件无处可去）。
- **结果码的映射**：`PackageManager.PERMISSION_GRANTED (0)` → 已授予真；`PERMISSION_DENIED (-1)` → 已授予假。`grantResults` 数组与 `permissions` 数组按下标一一对应（Android 的保证）；长度不一致（不应发生）即按“全部拒绝”处理并记 logcat 警告（fail-closed）。

### 3.3 运行时申请实现（`td_runtime.c`，JNI 调用清单）

第 2 段需要的 framework 方法签名（逐项对 android.jar 核对，见 §1.2.7；签名取自 Android 公开 API 文档）：

| 调用 | 类 | 方法 | 描述符 |
|---|---|---|---|
| 发起申请 | `android/app/Activity` | `requestPermissions` | `([Ljava/lang/String;I)V` |
| 查授权 | `android/content/Context` | `checkSelfPermission` | `(Ljava/lang/String;)I` |
| 查说明 | `android/app/Activity` | `shouldShowRequestPermissionRationale` | `(Ljava/lang/String;)Z` |
| 注册接收器 | `android/content/Context` | `registerReceiver` | `(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;)Landroid/content/Intent;` |
| 取 action | `android/content/Intent` | `getAction` | `()Ljava/lang/String;` |
| 取 data | `android/content/Intent` | `getData` | `()Landroid/net/Uri;` |
| Uri 转串 | `android/net/Uri` | `toString` | `()Ljava/lang/String;` |
| 建过滤器 | `android/content/IntentFilter` | `<init>` | `(Ljava/lang/String;)V` |
| 建接收器 | `TieDirectReceiver`（载体类） | `<init>` | `()V` |

> W13 订正（D-INT-46）：上表“注册接收器”一行是 2-arg 形态，它仍是平台真实方法；但第 2 段运行时优先调 3-arg `(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;I)Landroid/content/Intent;`（flag `RECEIVER_EXPORTED` = 2），API 34 以下回退 2-arg——2-arg 在 Android 14+ 上对非系统广播抛 `SecurityException`。见 §3.5。

- **调用约定**：全部经 `td_jni_env()` 取 `JNIEnv*`（`JavaVM*` 由 `td_input_init` 从 `ANativeActivity->vm` 取——W13 订正（D-INT-41）：`JNI_OnLoad` 从不跑）；`FindClass` / `GetMethodID` 结果走 D-BE-12 缓存槽（首次填充在 `td_jni_init_cache()`，失败即 `td_panic`）；每次调用后 `ExceptionCheck` → 有异常则 `ExceptionClear` + `td_set_last_jni_error()` + 返回失败值（第 1 阶段 §4.5 的机制）；字符串往返用 `GetStringUTFChars` / `NewStringUTF`（内部 UTF-8，第 1 阶段 §11 第 35 条提案 (a) 的先行形态）。
- **转发函数的转换**：`nativeOnPermissionResult` 把 `String[]` + `int[]` 转为（权限名 UTF-8 串、已授予布尔），按请求码查表得 `(handle, event_no)`，拼 `TdEventArgs`（权限结果结构体）调 `td_event_fire`；`nativeOnActivityResult` 把 `Intent` 取 `getData()` → `Uri.toString()`（null → 空串转 `空`），拼结构体调 `td_event_fire`；`nativeOnBroadcast` 把 `jstring` 转 UTF-8 串，拼结构体调 `td_event_fire`。转换失败（数组长度异常、字符串取不到）即按“拒绝/空”处理并记 logcat，不抛异常回 Java（Java 侧的转发方法声明为 `void`，无返回值可报）。

### 3.4 状态查询与诊断

| 查询 | 形态 | 说明 |
|---|---|---|
| `权限已授予(权限名)` | 同步调用，返回逻辑型 | `checkSelfPermission` 的直接包装；任何 JNI 异常即返回假并记 `td_last_jni_error` |
| `应显示权限说明(权限名)` | 同步调用，返回逻辑型 | `shouldShowRequestPermissionRationale` 的直接包装；首次请求前恒为假（Android 的语义，原样透传，不加工） |
| 请求受理状态 | `请求权限` 的返回值（真/假） | 真 = 已受理；假 = 队列满（S2-N16） |
| 运行时日志 | logcat `TieDirect` 标签 | 关键行：`permission request <权限> code=<码>`、`permission result <权限> granted=<真/假> permanent=<真/假>`、`permission queue full`、`broadcast received <动作>`（真机核对的关键字，见 §8.3） |

编译期诊断（权限流相关）：权限名非法形态 MFT-301（已有）；`请求权限` 的接收者不是活动时按普通方法调用走、找不到报 TD-F-301（已有）；其余不新增编译期码（权限流的失败都在运行时走事件与日志，不走编译期诊断）。

### 3.5 广播接收器（动态注册，S2-N20）

- **注册**：`注册广播接收器(动作)` → `td_register_receiver`：建 `TieDirectReceiver` 实例（`NewObject`，写 `mNativeHandle` 字段）→ 建 `IntentFilter(动作)` → 优先 3-arg `registerReceiver(receiver, filter, RECEIVER_EXPORTED)`，API 34 以下回退 2-arg（W13 订正，D-INT-46：2-arg 在 Android 14+ 上对非系统广播抛 `SecurityException`）→ 实例转 `NewGlobalRef` 存 `.bss` 槽（防 GC 回收；第 2 段只支持一个接收器实例——重复注册同一动作即返回假并记 logcat；多动作接收器是第 3 段的事）。
- **注销**：用户 API 仍不提供注销（`unregisterReceiver` 的用户 API 是第 3 段的事）；但运行时内部在 Activity 销毁时自动注销（W13 订正，D-INT-47：原写“接收器随 Activity 销毁而失效”是错的——不调 `unregisterReceiver` 会报 `IntentReceiverLeaked`；`td_input_init` 接 `callbacks->onDestroy` → `td_unregister_receiver`，注销成功打 `broadcast receiver unregistered <动作>`，随后删全局引用、清表项；注销只发生在 onDestroy，应用运行时接收器一直在）。
- **事件**：`#获得广播(动作)`（S2-N19：只带动作；extras 忽略并记 debug 级 logcat）。
- **静态 `<receiver>` 声明**：第 2 段不支持（`@附加清单` 写 `receiver` 节点仍走白名单校验，但无动态注册对应的静态语义——静态 receiver 需要 `exported` 与 intent-filter 的完整形态，随第 3 段的组件模型一起做；第 2 段遇静态 receiver 声明报 MFT-301“第 3 阶段交付”，不静默接受）。

### 3.6 演示程序的权限声明

权限演示程序（§8.1）在源码里写 `@附加权限("android.permission.CAMERA")`（源码级声明，总纲 §1.2）；编译器把该权限并入 Manifest 声明表（第 1 阶段 §6.1 的合并规则：三层并入集合、去重）。演示程序不声明其他权限；`POST_NOTIFICATIONS` 等权限不在第 2 段演示（一个权限走完“允许/拒绝/永久拒绝”三态即覆盖状态机）。

---

## §4 第 1 段遗留项分流（逐项结论）

| # | 遗留项 | 结论 | 落点 |
|---|---|---|---|
| 1 | D-BE-12：JNI 缓存槽 `.bss` 未发射 | **进第 2 段（必需）**。权限 JNI 调用与载体回调都要缓存的 `jclass`/`jmethodID`；无缓存槽则每次调用都 `FindClass`/`GetMethodID`（慢且每次都要处理异常）。形态见 §1.2.2/§1.2.3；编号 S2-N33 | W3 |
| 2 | 方法体内事件块：sema 已检查，HIR 静默丢弃 | **进第 2 段：定为报错**。方法体内事件块报 `TD-F-312`（新增码；文案含“移到类体”的修复提示）。不做局部订阅形态——方法返回即注销，异步事件永不到达，语义上无意义；用户写错位置时报错比静默丢弃诚实。HIR 的静默丢弃分支删除。编号 S2-N25 | W4 前（sema 改动） |
| 3 | D-INT-3：导入文件语言继承未接线 | **往后放**。第 2 段仍只接受 zh（第 1 阶段 S-10：`--language en` 报 `TD-F-505`）；全 zh 工程里“导入者继承”无观测效应，接线了也测不出来。英文落地时再接线（届时须补 zh→en→zh 翻转探针，沿用第 1 阶段语言门验证的形态）。编号 S2-N34 | —（第 4 段后） |
| 4 | D-CLI-3：`verify-apk` 7 项仍在 CLI，未迁入 `packaging/apk_verify.*`（7 项 vs 5 项映射未定） | **进第 2 段**。映射现已可定（第 1 阶段后 CLI 是 8 项：D-INT-24 加了“.so 动态依赖”；内部是 V-S1..V-S5）：内迁为 V-S1..V-S7（V-S6 = `.so` 动态依赖下移，V-S7 = DEX），CLI 变薄 wrapper，9 项 1:1 映射（映射表见 §7.5）。编号 S2-N30 | W8 |
| 5 | D-CLI-7：RSA 验签数学未接入 CLI | **进第 2 段一半**：v1 RSA 验签接 `BigUint::ModPow`（`packaging/bignum.h:39` 已存在，不另立库），失败报 PKG-449（新增）。v2/v3 的签名字节验签（不只是摘要对照）**往后放**第 3 段（已定，P2-7）。编号 S2-N31 | W8 |
| 6 | D-CLI-4：CLI 硬编码 4 个已 seeded 能力名，待 `capabilities.def` 定为唯一表 | **进第 2 段**。`manifest` 提供唯一加载入口（编译期嵌入 `.def` 内容）；CLI 与 `ManifestGen` 共用；未知能力名报 CLI-301（附可用名列表）。编号 S2-N28 | W7 |
| 7 | DEP-1：`@外部依赖库` 仍传空表 | **进第 2 段（必需）**。权限 API 的绑定来自平台 android.jar（§1.2.7），用户 AAR 依赖来自 `@外部依赖库`；两路都在 `BindingTable::load()` 里汇合。问候程序无依赖，行为不变。编号 S2-N32 | W10 |
| 8 | D-CLI-12：debug + `--no-sign` 目前仍签名 | **进第 2 段**。语义定稿（S2-N29）：`--no-sign` 跳过 v1+v2+v3 全部签名；`verify-apk` 的签名三项记 `skip(未签名)`；`build-apk` 打警告行；无签名 APK 装不上是预期行为（文档写明，不当 bug）。编号 S2-N29 | W8 |
| 9 | lexer 黄金 7/8、parser 黄金 8/12 | **进第 2 段关账**。补 lexer 黄金 1 例、parser 黄金 4 例（内容由实现组从第 1 阶段 §2.3 的语法点清单里挑未覆盖的 5 项）；补完即达第 1 阶段 §8.2 目标（8/12），不再拖。编号 S2-N35 | W12 |
| 10 | D-OPEN-1：包名派生规则文本与 §7.2 示例矛盾，现行按规则文本 | **进第 2 段**。裁决：规则文本为准（第 1 阶段已按规则文本实现，改实现的风险大于改文档）；修正第 1 阶段设计 §7.2 的示例（1 行）+ 加 1 例包名派生单测。编号 S2-N36 | W12 |
| 11 | D-INT-26：返回键不退出 | **见 §5**（已定进第 2 段，P2-2）。编号 S2-N23 | W3/W4 |
| 12 | 第 0 段未证实项：dex 039/038、最小 DEX“可加载” | **本设计闭合**：dex 版本见 §2.9（已定 038，P2-1）；“可加载”由 W0 真机门禁 + 权限演示 V1–V7 闭合 | W0/W13 |

---

## §5 D-INT-26 与事件模型（返回键不退出）

### 5.1 根因（复述第 1 阶段报告 D-INT-26，不重查）

运行时根本没有事件循环：后端生成的 `ANativeActivity_onCreate` 只建主窗口实例、调 `创建完毕` 处理函数就返回；没人读按键事件队列，也没人调退出，返回键事件一直晾在队列里。与黑屏（V3）同一类缺口：设计 §8.1 说第 1 阶段验证“程序能启动、能画出文本、能退出”，“能退出”同样未实现。用户 2026-12-02 01:42 报返回键无反应；01:44 定“先放着”，第 1 阶段尾不修；V4 记未过。

### 5.2 输入泵设计（Aster 现成做法，只学设计）

Aster 的做法（`AsterUI/src/aui_impl.ast`，第 1 阶段报告已核实）：`onInputQueueCreated` 里 `ALooper_forThread()` 为空时先 `ALooper_prepare(1)`，再 `AInputQueue_attachLooper(queue, looper, 1, aui_on_input, …)`；回调里 `AInputQueue_getEvent` 循环取事件，`AInputQueue_preDispatchEvent` 后按 `AInputEvent_getType` 分发（KEY=1，MOTION=2），按键走 `AKeyEvent_getKeyCode`（`AKEYCODE_BACK=4`），根页面按返回键调 `aui_finish()`——先置防重复标志，再 `ANativeActivity_finish(activity)`；每条事件以 `AInputQueue_finishEvent(queue, ev, handled)` 收尾。

第 2 段的落地（`td_runtime.c` + wrapper，两处）：

1. **wrapper 接线**（`ANativeActivity_onCreate` 生成代码，§1.2.3）：建实例后设 `activity->callbacks->onInputQueueCreated = td_on_input_queue_created`、`onInputQueueDestroyed = td_on_input_queue_destroyed`，并调 `td_input_init(activity)`。`td_input_init` 存 activity 指针进运行时全局（`g_td_activity`，供 `ANativeActivity_finish` 用）。
2. **`td_on_input_queue_created`**：`ALooper_forThread()` 为空时 `ALooper_prepare(1)`（Aster 的注释警告：Java UI 线程可能没注册 NDK looper，`forThread` 返回 0 时直接 attach 会解引用空指针或静默丢全部输入——照搬该守卫）；存 `g_td_looper`；`AInputQueue_attachLooper(queue, looper, 1, td_on_input, NULL)`。`td_on_input_queue_destroyed` 里 `AInputQueue_detachLooper(queue)` 并清全局。
3. **`td_on_input(fd, events, data)`**：循环 `AInputQueue_getEvent(queue, ev)`（≥0 继续）；`AInputQueue_preDispatchEvent` 非 0 则跳过分发；`AInputEvent_getType` 分发：
   - KEY（1）：`AKeyEvent_getKeyCode` == 4（BACK）且动作为按下（`AKeyEvent_getAction` == 0，`AKEY_EVENT_ACTION_DOWN`）→ 若 `g_td_finished` 已置则直接 `finishEvent(handled=1)` 返回；否则置 `g_td_finished`，调 `ANativeActivity_finish(g_td_activity)`，`finishEvent(handled=1)`。其余按键 → `finishEvent(handled=0)`（不消费，交给系统默认处理——音量键等不在第 2 段处理）。
   - MOTION（2）：`finishEvent(handled=0)`（第 2 段无触摸处理；触摸分发是第 3 段的事，见 §9.4）。
   - 其他类型：`finishEvent(handled=0)`。
4. **返回 1**（Aster 的 `aui_on_input` 返回 1——回调已处理该 fd 的事件）。
5. **防重复**：`g_td_finished` 是 `volatile int` 标志位；`ANativeActivity_finish` 只调一次（重复调 `finish` 在部分 ROM 上会抛异常，Aster 的 `aui_finish` 同样先置标志）。

### 5.3 已定：进第 2 段（S2-N23，P2-2 已定，2026-12-02 07:51）

理由四条：(1) 工作量小（约百行 C + wrapper 两行接线，Aster 形态已验证）；(2) 第 2 段就是事件模型轮次——输入泵是事件循环的原生一半，与 DEX 载体类是同一条事件环路的两半（载体类接 Java 回调，输入泵接原生输入），分开做等于事件模型只做一半；(3) V4 是第 1 阶段唯一未过的 V 项，权限演示程序若不能按返回键退出，演示本身就是残的；(4) 用户的“先放着”是第 1 阶段尾的暂缓，不是永久否决——本设计把它收进第 2 段，列入 §11 P2-2，用户 2026-12-02 07:51 已定进第 2 段。

主机侧无法真验（无设备输入、无 looper 真环境）：输入泵的验收只认真机 V6（§8.3）；主机套件只做到“wrapper 发了接线代码 + 回调函数符号存在 + `td_on_input` 的按键分发逻辑单测（伪造 `AInputEvent` 结构）”。

### 5.4 若 P2-2 否决（继续往后放）

（P2-2 已定进第 2 段，本节为未采用的备选分支，留档。）

输入泵与按键/触摸分发整体移入第 3 段（与 WebView/触摸一起）；第 2 段的 wrapper 保持第 1 阶段形态（不发接线代码）；第 2 段验收的 V6 记“未过（已往后放）”，不阻塞第 2 段提交（与第 1 阶段 V4 的处理一致）；`td_runtime.c` 里不留输入泵的半成品代码（不留死代码是第 1 阶段集成期的教训，D-INT-9）。

---

## §6 Manifest 泛化 + 打包细化

### 6.1 声明表变化（`ManifestDecl`）

第 1 阶段的 `ManifestDecl`（权限集、组件声明、queries、uses-sdk、application 属性、`@附加清单` 的结构化节点）第 2 段加两项：

| 新增字段 | 内容 |
|---|---|
| `carrier_classes: vector<string>` | 载体类二进制名表（由 `build_carriers()` 填，供 `ManifestGen` 写主 Activity 名、供 `manifest_check` 的 C4 检查对照） |
| `aar_components_merged: bool` | AAR 清单合并是否已跑（第 1 阶段只合权限；第 2 段合组件/uses-feature/queries/application 属性后置真，供 `--verbose` 打印一行） |

其余字段不变。`ManifestDecl` 在 `Sema::run()` 返回后以值移交给 `ManifestGen`、此后冻结（第 1 阶段 §1.3 的交接规则不变）。

### 6.2 `@附加清单` 白名单的变化（第 2 段启用项）

第 1 阶段 §6.2 的白名单表第 2 段改两处：

| 节点 | 第 1 阶段 | 第 2 段 |
|---|---|---|
| `service` / `receiver` / `provider`（`application` 下） | 声明的组件若指向不存在的类，警告 MFT-392 | 指向不存在的类即**报错 MFT-341**（与 C4 合并；第 1 阶段 §6.4 C5 的预定动作） |
| `receiver`（`application` 下） | 白名单有，但无对应语义 | 静态 `<receiver>` 声明第 2 段仍不支持——写了即报 MFT-301“静态 receiver 第 3 阶段交付，请用 `注册广播接收器()` 动态注册”（§3.5）；不是静默接受 |

其余节点（`uses-permission`、`uses-feature`、`permission`、`queries`、`activity`、`meta-data`、`intent-filter`、`uses-library`）规则不变；`uses-sdk` 仍在任何位置都不许（MFT-302）。

### 6.3 AAR 清单合并扩展

第 1 阶段只做两件事（`minSdkVersion` 检查 + `uses-permission` 合并）；第 2 段加四件：

1. **组件合并**：AAR 清单里的 activity / service / receiver / provider 并入声明表（去重：与 app 声明同一 `android:name` 的组件，app 优先，AAR 的丢弃并记警告 MFT-344）。
2. **`uses-feature` 合并**：并入集合，去重。
3. **`<queries>` 合并**：`package` / `intent` / `provider` 子元素并入，去重。
4. **`<application>` 属性合并**：`label` / `icon` / `theme` 等属性——app 有则 app 赢，app 无则取 AAR 的（多个 AAR 冲突时取依赖列表靠前者，总纲 §4.4 的冲突规则）。

AAR 清单的 `targetSdkVersion` 第 2 段仍忽略（app 配置为准，第 1 阶段 §5.7 的既定规则）；AAR 清单缺 `package` 属性仍记警告 MFT-391，不阻塞。合并的输入仍是 AAR 的 `/AndroidManifest.xml`（二进制 XML，只读到能取所需节点为止的最小解析，复用 `manifest` 的 AXML 读者）。

### 6.4 打包自查启用项（第 1 阶段 §6.4 的 C4/C5/C9）

| 检查 | 第 1 阶段 | 第 2 段 |
|---|---|---|
| C4 载体类在 DEX 里缺失 | 留待第 2 阶段，恒跳过 | **启用**：`ManifestDecl.carrier_classes` 里的每个类须在 `classes.dex` 的 `class_defs` 里出现；缺失即报错 MFT-341（附类名与 DEX 内实际类表） |
| C5 `@附加清单` 的组件指向不存在的类 | 警告 MFT-392 | **改为报错 MFT-341**（与 C4 合并；检查点：组件类须在绑定表、本工程类表或 `carrier_classes` 三者之一里） |
| C9 DEX 存在但 `hasCode=false`（或反之） | 不适用（无 DEX） | **启用**：不一致即报错 MFT-342（附 `hasCode` 值与 DEX 存在性） |

自查仍在 ZIP 组装之前跑（不过即不组装、不签名、不写盘）；自查结果逐项写入 `--verbose` 日志（通过项记 `ok`，跳过项记 `skip(第 3 阶段)`——第 2 段没有跳过项，C4/C5/C9 全启用）。

### 6.5 `verify-apk` 内迁（D-CLI-3，S2-N30）

内迁后的分工：`packaging/apk_verify.*` 做全部检查（V-S1..V-S7），`cli/cmd_verify_apk.cpp` 只做三件事——读文件、调 `verify_apk_file()`、按 9 项打印。映射表（“7 项 vs 5 项”之谜的终结：D-CLI-3 登记时 CLI 是 7 项，D-INT-24 后 CLI 是 8 项，内迁时 CLI 是 9 项——新增的第 9 项是 DEX 载体类检查）：

| CLI 打印项（9 项） | 内部检查 | 说明 |
|---|---|---|
| zip 结构 | V-S4 | 不变 |
| v1 签名 | V-S1（含新增的 RSA 验签，§6.7） | 失败码 PKG-449（新增） |
| v2 签名 | V-S2 | 不变（摘要对照） |
| v3 签名 | V-S3 | 不变（摘要对照） |
| .so 对齐 | V-S4 | 不变 |
| .so 动态依赖 | **V-S6（新增，下移）** | 原 CLI 独有实现下移，逻辑不变（禁 `libc.so.6` / `GLIBC_*`） |
| Manifest | V-S5 | 不变 |
| dex 与 hasCode | **V-S7（新增）** | DEX 结构自验 + `hasCode` 一致（MFT-342 的产物侧对照） |
| DEX 载体类 | **V-S7（新增）** | 载体类在 DEX 里存在 + 引用计数 < 65,536（MFT-341 的产物侧对照） |

- `VerifyItem.id` 的取值从 `"V-S1".."V-S5"` 扩展为 `"V-S1".."V-S7"`（`apk_verify.h` 的注释同步改）。
- 内迁的回归防护：CLI 套件里原有的 8 项夹具（`make_fixtures.py`）全部保留，另加 2 例新夹具（缺载体类的 DEX、超限引用计数的 DEX——后者用手工拼的 `method_ids` 超大 DEX，不真发 65,537 个方法）；内迁前后同一批夹具的输出须逐字节一致（CLI 打印格式不变是内迁的验收条件）。
- `verify_apk_bytes`（内存内自验）与 `verify_apk_file`（磁盘文件自验）共用同一套 V-S1..V-S7（第 1 阶段已共用，内迁后仍共用——`build-apk` 的内存内自验自动获得 V-S6/V-S7）。

### 6.6 `--no-sign` 语义定稿（D-CLI-12，S2-N29）

- `--no-sign`：跳过 v1+v2+v3 全部签名步骤；ZIP 仍组装（含 DEX、`.so`、Manifest）；产物为未签名 APK。
- `verify-apk` 对未签名 APK：v1/v2/v3 三项记 `skip(未签名)`（不是 FAIL）；其余 6 项正常检查。
- `build-apk --no-sign` 打一行警告：`warning: unsigned APK cannot be installed (use --no-sign only for inspection)`（文案定稿，写进 CLI 套件期望输出）。
- `--no-sign` 与 `--keystore` / `--cert` 同用即报错 CLI-302（新增码；冲突的语义是明确的：又要外部密钥又不要签名）。
- debug 构建仍默认用自动生成的调试密钥签名（第 1 阶段行为不变）。

### 6.7 v1 RSA 验签（D-CLI-7 一半，S2-N31）

- V-S1 接 `BigUint::ModPow`（`packaging/bignum.h:39` 已存在，不另立库）：解析 `.RSA` 的 PKCS#7 → 取签名者证书的 RSA 公钥 `(n, e)` → 对 `.SF` 的签名做 `ModPow(sig, e, n)` → 比对 PKCS#1 v1.5 填充后的 SHA-256 摘要；失败报 PKG-449（新增）。
- 失败分两种，文案区分：`v1 RSA 验签失败（签名与证书公钥不符）`与 `v1 证书解析失败（非 RSA 公钥或 DER 结构错）`——后者是工具限制（ECDSA 证书），不是“签名无效”，须在文案里写清（第 1 阶段 §11 第 30 条：只支持 RSA；ECDSA 密钥传入即报错 PKG-422 的既定规则不变）。
- v2/v3 的签名字节验签（对 `signed_data` 做 RSA 验签，不只是内容摘要对照）**仍不做**，延后第 3 段（已定，P2-7）。第 2 段的 v2/v3 检查仍是“内容摘要一致 + 与 v2 摘要对照”（第 1 阶段已验证的形态）。

### 6.8 DEX 进包形态

- `classes.dex` 条目：STORED（不压缩）、4 字节对齐（S2-N10；ZIP 条目偏移按 4 对齐，`.so` 仍按页对齐 4096——两者对齐口径不同，写进打包套件的期望输出）。
- `hasCode`：`ManifestGen` 按“`CarrierSet` 是否非空”写 `true`/`false`（第 1 阶段写死 `false` 的位置改掉，见 §1.2.5）。
- 无载体类时不产 DEX：问候程序第 2 段仍无 DEX（§2.1 第 2 条的判定）；`build-apk` 不留“空 DEX”假产物（第 1 阶段 §1.2.8 的禁令延续）。
- APK 指纹：DEX 字节进 APK 指纹（内容哈希缓存的键含 DEX 字节哈希；第 4 阶段的增量缓存复用同一键——第 2 段只把键算对，不做缓存）。

---

## §7 CLI 形态（第 2 段增量）

### 7.1 命令总表（只列变化，第 1 阶段 §7.1 其余不变）

| 命令 | 第 2 段变化 |
|---|---|
| `tiecc build-apk` | 编排加 DEX 一步（`DexBackend::emit_dex()` → `Packaging` 的 `.dex` 参数启用）；`--no-sign` 语义见 §6.6；`--android-jar <路径>` 新增（平台绑定源，见 §1.2.7；不传则走发现顺序） |
| `tiecc verify-apk` | 9 项（§7.5）；实现内迁（§6.5）；`--verbose` 下打印 DEX 引用计数与载体类表 |
| `tiecc build` | `--capability` 的值校验走 `capabilities.def`（未知能力名 CLI-301） |
| `tiecc diagnose` / `tiecc new` / `tiecc complete` | 无变化（`complete` 仍是桩，第 4 阶段） |

### 7.2 `tiecc new`（无变化）

工程模板不变（问候模板仍是第 1 阶段的形态）；新增一个模板：`tiecc new --permission-demo`（权限演示工程骨架，见 §8.1；模板内容与 §8.1 的演示程序一致）。

### 7.3 `tiecc build-apk`（编排变化）

```
.t 源码 ──► 前端 ──► HIR ──► IR ──► AArch64 后端 ──► .o ──► 链接 ──► .so
                                        │
                                        ├─► DexBackend::emit_dex() ──► classes.dex
                                        │     （CarrierSet 非空时；否则跳过，不产假 DEX）
                                        │
                                        └─► ManifestGen（hasCode 按 DEX 存在性写）
                                              │
                                              ▼
                                    Packaging（ZIP + 签名 + 内存内自验 V-S1..V-S7）
                                              │
                                              ▼
                                            APK
```

### 7.4 `--verbose` 新增行

```
dex: version=038 classes=2 methods=14/65536 fields=3/65536 bytes=2048
dex: carriers: com.example.permissiondemo.TieDirectActivity, com.example.permissiondemo.TieDirectReceiver
manifest: hasCode=true carriers=2 aar-merged=true
verify: V-S7 ok (dex self-check + carriers + refs)
permission: request android.permission.CAMERA code=17 (编译期确定的请求码打印在 build 日志里，供真机核对)
```

### 7.5 `tiecc verify-apk`（9 项，见 §6.5 映射表）

打印格式不变（每项一行 `ok` / `FAIL` / `skip` + 明细）；退出码规则不变（第 1 阶段 §7.8：全 ok 即 0，任一 FAIL 即非 0，`--verbose` 下逐项打印）。新增第 9 项“DEX 载体类”的 FAIL 明细须含缺失的类名（定位用）。

### 7.6 退出码与错误输出格式（总表增量）

新增码的退出码归属：TD-D-xxx（DEX 后端）与第 1 阶段的 TD-N-xxx 同级（后端错误，退出码 2）；MFT-341/342/343/344（Manifest，退出码 2）；PKG-446/448/449（打包，退出码 2）；CLI-301/302（命令行用法错误，退出码 2——与第 1 阶段 CLI-001 同级）。错误输出格式不变（`文件:行:列: 码 消息`，首错优先）。

---

## §8 测试与验证计划

### 8.1 权限演示程序形态（第 2 阶段的端到端锚点）

权限演示程序是第 2 阶段的端到端验证锚点：**无按钮**（沿用第 1 阶段问候程序的“无按钮”形态——事件是第 2 段才做实的，但演示的触发点仍是生命周期事件，不是按钮点击；按钮点击事件是第 3 段触摸分发的范围）。

**形态（自写形状，非 `.t` 原文）**：

```
类 权限演示 : 活动
  @附加权限("android.permission.CAMERA")

  事件 权限演示:创建完毕()
    注册广播接收器("com.example.permissiondemo.PING")
    请求权限("android.permission.CAMERA")
  结束 事件

  事件 权限演示:申请权限完毕(权限名: 文本, 已授予: 逻辑型, 永久拒绝: 逻辑型)
    文本.输出("权限结果 " + 权限名 + " " + 已授予 + " " + 永久拒绝)
  结束 事件

  事件 权限演示:获得广播(动作: 文本)
    文本.输出("广播 " + 动作)
  结束 事件
结束 类
```

- **工程**：`examples/permission-demo`（包名 `com.example.permissiondemo`，label `权限演示`，minSdk 26 / targetSdk 35，abi arm64-v8a）。`tiecc new --permission-demo` 生成同一骨架（§7.2）。
- **控制台形态**：`tiecc build` 不适用（权限演示是 Android 程序，无 `main`；第 1 阶段问候程序的 PKG-431 预期行为同样适用——能走到链接段即证明管线全通）。
- **APK 形态**：`tiecc build-apk` 产 APK（含 `classes.dex`，`hasCode=true`）；真机安装后启动，主 Activity 出现；系统弹出 CAMERA 权限弹窗；用户允许/拒绝后，logcat 出现 `权限结果 android.permission.CAMERA 真/假 假/真`（见 §8.3 的 V4/V5）；`adb shell am broadcast -a com.example.permissiondemo.PING` 后 logcat 出现 `广播 com.example.permissiondemo.PING`。
- **文本固定**：logcat 行的文本固定为上述两行（中英混合 + 权限名原文，覆盖 CJK 与 ASCII 两种路径；`已授予`/`永久拒绝`以 `真`/`假` 输出）。

### 8.2 套件组织方式（沿用第 1 阶段 §8.2 的四层，新增套件如下）

| 模块 | 套件前缀 | 最少新增套件数 | 内容要点 |
|---|---|---|---|
| dex（发射器） | `test-dex-*` | 12 | 最小集复现（448B 探针的布局逐字节对照）、id 表排序/去重、checksum/SHA-1、引用计数（含超限报错 TD-D-102/103 的构造用例）、code_item 头格式（探针 bug 回归）、debug_info 编码与解码往返、载体模板三件套（方法体码元逐字节对照） |
| runtime（事件/权限/输入） | `test-runtime-*` | 8 | 分发器注册/触发/查不到（警告不崩溃）、权限状态机（四态 + 队列满 + 已授权同步触发）、请求码分配确定性、输入泵按键分发（伪造 `AInputEvent` 结构，BACK→finish、其余→handled=0）、JNI 缓存槽填充与读取 |
| permission（端到端） | `test-perm-*` | 4 | 演示程序 `build-apk` 退出码 0 + `verify-apk` 9 项全 ok + APK 含 `classes.dex` + `hasCode=true` + 载体类在 DEX 里存在（自家 DEX 读者核对） |
| manifest | `test-manifest-*` | 6 | 组件合并、AAR 清单合并扩展、MFT-341/342/343/344（含阴性对照：旧包用新检查即 FAIL）、能力表唯一化（未知能力名 CLI-301） |
| packaging | `test-packaging-*` | 8 | V-S6/V-S7（含 2 例新夹具）、`--no-sign`（签名项 skip + 警告行）、v1 RSA 验签（ModPow 正向 + 篡改 `.SF` 即 FAIL 的阴性对照）、DEX STORED + 4 字节对齐 |
| cli | `test-cli-*` | 4 | verify-apk 9 项打印格式（内迁前后逐字节一致）、`--android-jar` 发现顺序、CLI-301/302 |
| lexer / parser | `test-lexer-*` / `test-parser-*` | 1 + 4 | 关账第 1 阶段遗留（§4 第 9 项） |
| binding | `test-binding-*` | 3 | DEP-1 接线（`@外部依赖库` 非空表建表）、平台 android.jar 发现（找不到报 BND-133，W13 订正）、平台方法签名核对（§3.3 的 9 个签名逐项） |
| **合计新增** | | **≥ 50** | 全量目标 **≥ 556**（第 1 阶段 506 + 新增 50；只多不少） |

套件命名、期望输出形态（文本逐字节比对、二进制 SHA-256 比对、诊断“码 + 文件:行:列”比对）、回归基线规则，全部沿用第 1 阶段 §8.2。

### 8.3 真机验证判定标准（V1–V7，权限演示程序）

| # | 判定 | 通过标准 | 记录 |
|---|---|---|---|
| V1 | 安装 | `adb install <apk>` 返回 `Success`；安装后包名与工程配置一致 | 安装返回码 + 包名 |
| V2 | 启动 | 点击图标后 3 秒内出现主 Activity（无黑屏超过 3 秒、无 ANR 弹窗）；启动耗时（秒，`logcat` 时间戳差） | 启动耗时 |
| V3 | 权限弹窗 | 启动后出现 CAMERA 权限系统弹窗（用户截图确认） | 截图 |
| V4 | 允许路径 | 弹窗点“允许”→ logcat 出现 `权限结果 android.permission.CAMERA 真 假`（`TieDirect` 标签）；无崩溃、无 `FATAL EXCEPTION` | logcat 关键字行 |
| V5 | 拒绝路径 | 清除应用数据后重进（或重装）→ 弹窗点“拒绝”→ logcat 出现 `权限结果 android.permission.CAMERA 假 假`；再 `请求权限` 一次（重进应用）→ 弹窗点“拒绝”→ logcat 出现 `权限结果 android.permission.CAMERA 假 真`（永久拒绝，Android 11+ 两次拒绝即永久拒绝的语义） | 两次 logcat 关键字行 |
| V6 | 退出 | 返回键退出，无崩溃弹窗；`logcat` 无 `FATAL EXCEPTION`（P2-2 已定通过，测；见 §5.3） | 退出方式 + logcat 检查结果 |
| V7 | 广播与复验 | `adb shell am broadcast -a com.example.permissiondemo.PING` 后 logcat 出现 `广播 com.example.permissiondemo.PING`；同一 APK 二次安装/启动，V1–V6 结果一致 | logcat 行 + 两次结果对照 |

**判定方式**：V1/V2/V4/V5/V6/V7 由执行者（边聊）在真机日志里核实；V3（权限弹窗）由用户拍截图确认。**V1–V7 全过才算第 2 阶段通过**；任一失败即第 2 阶段未通过，不以“主机全绿”代替。另：`#获得返回数据` 的真机触发待第 3 段（Intent API，§2.2.2 的注记）——第 2 段只验载体存在 + 转换函数单测，不在本表里冒充已验。

### 8.4 主机可做 vs 必须真机（第 2 段增量）

**主机可做（H8–H12）**：

| # | 验证 | 方法 | 通过标准 |
|---|---|---|---|
| H8 | DEX 发射器与独立校验全部套件 | `run.sh` 逐套件跑 | 全部 PASS |
| H9 | 载体类在 DEX 里存在且描述符正确 | 自家 DEX 读者（`dex_verify.*` 的测试入口）读 `classes.dex` | 类名、方法名、描述符、字段与期望一致 |
| H10 | 权限演示 `build-apk` + `verify-apk` 9 项 | 主机跑 `build-apk` 与 `verify-apk` | 退出码 0；9 项全 ok |
| H11 | 逐字节可复现构建（含 DEX） | 同一输入两次构建，APK SHA-256 一致 | 两次 SHA-256 相同 |
| H12 | 绑定读取器：48 包 + android.jar 全量读表 | 读全部目标 AAR 与平台 jar，建表无错 | 无 BND-1xx 错误；记录建表耗时（基线：48 包 < 500 ms 是第 1 阶段基线，android.jar 另记一行） |

**必须真机（D6–D8）**：

| # | 验证 | 原因 |
|---|---|---|
| D6 | DEX 可加载（V1/V2）+ 权限回调全流程（V3–V5） | 主机无 ART、无系统权限弹窗 |
| D7 | 退出（V6） | 主机无 Activity 生命周期与输入队列 |
| D8 | 广播接收（V7 前半） | 主机无 `am broadcast` 的系统行为 |

**主机通过只是 provisional**（沿用第 1 阶段 §8.4 的判定）。第 2 段的交付标准是“主机 H1–H12 全过 + 真机 V1–V7 按 §8.3 记”，缺一不可。

### 8.5 每步的通过标准（总表）

| 步骤 | 通过标准 | 验证层 |
|---|---|---|
| W0 最小 DEX 真机门禁 | 最小 DEX 装包上真机，`FindClass` + `hello()` 返回 `TieDirect`（见 §9.1 W0） | L4（真机） |
| DEX 发射器 | L1 全部 PASS；探针布局逐字节对照通过；引用计数器正向与超限用例全过 | L1 |
| 载体模板 | L1 全部 PASS；三件套方法体码元逐字节对照通过 | L1 |
| 事件分发器 | L1/L2 全部 PASS；注册/触发/查不到三态全过 | L1/L2 |
| 权限流 | L1/L2 全部 PASS；状态机四态 + 队列满 + 已授权同步触发全过 | L1/L2 |
| 输入泵（仅 P2-2 通过时） | L1 全部 PASS（伪造事件单测）；L4 真机 V6 通过 | L1/L4 |
| Manifest/打包 | L1/L2 全部 PASS；H10 APK 自验 9 项通过；H11 逐字节可复现通过 | L1/L2/L3 |
| 绑定接线 | L1/L2 全部 PASS；H12 48 包 + android.jar 全量读表通过 | L1/L2 |
| 端到端 | L3 全过；L4 真机 V1–V7 按 §8.3 记 | L3/L4 |

**性能基线（第 1 阶段基线延续 + 新增）**：问候程序干净构建耗时（主机，目标 < 5 秒）；权限演示干净构建耗时（主机，目标 < 5 秒，含 DEX 发射）；APK 体积（问候 < 500 KB 不变；权限演示 < 500 KB，含 `classes.dex`）；R.txt 单包读表 < 50 ms、48 包全量 < 500 ms（不变）；android.jar 全量读表另记基线（首次记录值即基线）；启动耗时（真机，V2 的 3 秒上限不变）。基线数值在首次真机通过后锁定进本节，之后每次改动超基线 2 倍即记性能回归（不阻塞构建，但须在构建小结里标出）。

---

## §9 工作量拆分

### 9.1 实现顺序与依赖（W0–W13）

| 步骤 | 内容 | 依赖 | 交付物 |
|---|---|---|---|
| W0 | **开工门禁：最小 DEX 上真机**。复用第 0 段 P0-3 的 `classes.dex`（448 字节，SHA-256 `77abb901…`）+ 第 1 阶段已验证的打包形态（AXML Manifest + `.so` + v1+v2+v3 签名），装包上真机；原生 `.so` 内经 JNI `FindClass` → `GetStaticMethodID(hello, ()Ljava/lang/String;)` → 调用并比对 `"TieDirect"`。**不过则停下修发射器假设，不继续盖楼**（第 0 段报告“对后续阶段的影响”第 3 条的明确要求）。判定标准沿用第 0 段 `section-set/SECTION-SET.md` §4 的 V1–V5（安装成功、类可加载、方法可解析、返回预期值、不崩溃） | 第 0 段探针产物、第 1 阶段打包 | 真机结果记录（进阶段报告）；若不过，W1 不开工 |
| W1 | DEX 发射器（`dex_emit.*` + `dex_backend.*` 驱动 + 引用计数器 + dex 038） | W0 通过；P2-1 已定 | `DexFile` 产出；发射器套件 |
| W2 | 载体模板（`carrier_templates.*`：两个类、五个方法、字段 `mNativeHandle`）+ 独立校验（`dex_verify.*`）+ debug_info（`dex_debug.*`） | W1 | 载体类模型；校验器套件 |
| W3 | 原生接线：D-BE-12（`.bss` 缓存槽 + `td_jni_init_cache`）+ wrapper 接线（输入泵初始化与回调赋值，仅 P2-2 通过时）+ `Java_*` 转发函数生成 | W2；P2-2（仅输入泵部分） | `.so` 导出 `Java_*`；缓存槽套件 |
| W4 | 事件分发器做实（`td_event_register` / `td_event_fire`）+ 方法体内事件块报错 TD-F-312 | W3 | 分发器套件；sema 改动 |
| W5 | 权限流：`活动.t` 声明 + builtin 决议 + 权限状态机 + 载体 Activity 接线 | W4；P2-3（载体 Activity 子类形态） | 权限状态机套件 |
| W6 | 广播接收器：动态注册 + `TieDirectReceiver` 接线 + `#获得广播` 事件 | W5 | 接收器套件 |
| W7 | Manifest 泛化：组件合并扩展、AAR 清单合并扩展、能力表唯一化（D-CLI-4）、自查启用（C4/C5/C9）、MFT-341/342/343/344 | W5/W6 | manifest 套件 |
| W8 | 打包/CLI：verify-apk 内迁（V-S6/V-S7）、`--no-sign`（D-CLI-12）、v1 RSA 验签（D-CLI-7 一半）、CLI 薄 wrapper、CLI-301/302 | W7 | packaging/cli 套件 |
| W9 | 绑定接线：DEP-1（`@外部依赖库` → `BindingTable::load`）+ 平台 android.jar 发现与签名核对 | W5（权限 API 的签名清单） | binding 套件 |
| W10 | 演示程序端到端：`examples/permission-demo` + `tiecc new --permission-demo` + `build-apk` + `verify-apk` 9 项 | W1–W9 | 演示 APK（主机验证通过） |
| W11 | 套件补齐：新增 ≥ 50（§8.2），全量 ≥ 556；lexer/parser 黄金关账；D-OPEN-1 示例修正 | W1–W10 | 全量套件报告 |
| W12 | 真机验证 V1–V7（§8.3） | W10；用户在真机上执行 | 真机实测结果表（进阶段报告） |
| W13 | 文档与移交：阶段报告、实施对照更新、模块注释、构建小结基线锁定（DEX 引用计数、android.jar 读表耗时、权限演示 APK 体积与 SHA-256） | W11/W12 | `stage2/STAGE2-REPORT.md` |

注：第 1 阶段的 W1–W14 是 14 步；第 2 阶段是 W0–W13 也是 14 步（W0 是新增的开工门禁，W14 并入 W13——文档移交与真机验证之间无并行可分的工作）。

### 9.2 并行度与人力假设

沿用第 1 阶段 §9.2：W1/W2（DEX 组）与 W3/W4（原生/运行时组）可并行（接口是 `CarrierSet` 与 `DexFile`，第 1 阶段已冻结）；W5/W6（权限/广播）依赖 W4 的分发器；W7/W8/W9（Manifest/打包/绑定）依赖 W5 的载体类表与签名清单；W10 依赖全部；W11/W12/W13 串行收尾。人力假设与第 1 阶段一致（实现组按模块分工，集成者最后汇总——第 1 阶段的集成模式复用）。

### 9.3 返工风险（R1–R4）

| # | 风险 | 触发信号 | 应对 |
|---|---|---|---|
| R1 | ART 拒收自发 DEX（debug_info 格式、038 版本、类排序三者任一假设错） | W0 通过但 W2 的载体 DEX 装不上（`INSTALL_PARSE_FAILED_DEXOPT` 或运行时 `ClassNotFoundException`） | 先退到 `debug_info_off=0`（关调试信息）再测；再退到最小集（去字段、去 super 调用）定位；定位后修发射器，不改载体模板的语义 |
| R2 | 载体 Activity 子类化被框架行为打断（如 `meta-data android.app.lib_name` 的解析、NativeActivity 静态初始化顺序） | 权限演示 V2 启动即崩（`ANativeActivity_onCreate` 未调到） | 检查点：子类 `<init>` 是否调了 super；`lib_name` 是否仍指向 `.so`；`AndroidManifest.xml` 的 activity 名是否与 DEX 类名逐字节一致；三者都对仍崩则回退到“主 Activity 仍写 `android.app.NativeActivity` + 权限回调走轮询”（§2.2 的备选路径，须另立设计——本设计不定该路径，只登记触发条件） |
| R3 | 权限回调时序竞态（弹窗未关时 `onResume` 先到、或两次 `requestPermissions` 的回调错位） | V5 的第二次拒绝未报永久拒绝，或请求码查表落空（logcat `permission result` 行缺失） | 状态机加“回调请求码不在表里即 logcat 警告 + 丢弃”分支（已设计，§3.2）；时序问题定位后修状态机，不改 DEX 模板 |
| R4 | verify-apk 内迁时 CLI 行为漂移（打印格式、退出码、夹具期望输出变了） | CLI 套件回归失败（内迁前后夹具输出逐字节比对不过） | 内迁的验收条件就是“同一批夹具输出逐字节一致”（§6.5）；不过即回滚内迁，先保 CLI 行为，再重做内迁 |

### 9.4 第 2 阶段不做的事（再确认）

- multidex 分包（第 3 段；第 2 段只计数、不分包）
- `@code` 方案 A（第 3 段；第 2 段仍是方案 B 的调用表达式子集）
- WebViewClient / WebChromeClient、TTS 监听器、悬浮窗监听器、JS 接口类（第 3 段）
- 资源/R 管线（第 3 段；第 2 段只读 R.txt，不做资源编译）
- 静态 `<receiver>` 声明（第 3 段；第 2 段只动态注册）
- `启动活动并等待返回` 的用户 API（Intent 构造，第 3 段；`onActivityResult` 载体第 2 段发，真机触发待第 3 段）
- 按键/触摸事件分发到 `#事件`（第 3 段；第 2 段只处理 BACK 键退出，其余 `finishEvent(handled=0)`）
- v2/v3 签名验签（第 3 段；第 2 段只做 v1 RSA + 摘要对照）
- ECDSA 密钥、v3 密钥轮换信息（第 1 阶段 §11 第 30/31 条的提案仍有效：第 2 段不启用）
- 协程展开、`任务<T>`、调度器（第 4 阶段；第 2 段只接受 `@异步方法` 标注、不展开，沿用第 1 阶段行为）
- IDE 服务、增量/并行、绑定表缓存（第 4 阶段）
- 类型别名、接口、顶级语句模式（第 1 阶段 §11 的既定提案不变）
- 英文关键字（第 1 阶段 S-10 不变：`--language en` 报 `TD-F-505`）

---

## §10 本次新定事项（设计文档没定、这次定的，共 40 条）

### 10.1 A 组（DEX 与载体类，S2-N1–S2-N12）

| # | 事项 | 决定 |
|---|---|---|
| S2-N1 | 载体类的包名 | 进应用包（包名取工程配置），类名固定 `TieDirectActivity` / `TieDirectReceiver`（§2.2.1） |
| S2-N2 | 载体 Activity 的形态 | 编译器生成 `android.app.NativeActivity` 的子类，只覆写 `onRequestPermissionsResult` 与 `onActivityResult`、只做转发（§2.2.1、§2.2.2） |
| S2-N3 | 载体类 native 方法的形态 | `static native` 方法；句柄经 `mNativeHandle` 字段传，全局句柄 `g_td_activity_handle` 作后备（§2.3） |
| S2-N4 | native 方法注册方式 | 维持静态注册（第 1 阶段 §4.6），第 2 段不切 `RegisterNatives`（§2.3；已定，见 §11 P2-4）——**W13 订正（D-INT-45）**：真机推翻，改显式 `RegisterNatives`（见 §2.3 注册方式） |
| S2-N5 | DEX 发射器的实现来源 | C++17 全新实现，不复用第 0 段 Python 探针代码；探针的布局顺序、最小 section 集、自验清单、独立校验形态照搬为规约（§2.4） |
| S2-N6 | dex 版本基线 | 改发 dex 038（已定，§11 P2-1；§2.9） |
| S2-N7 | 载体覆写方法是否调 super | 调：先 `invoke-super`，再 `invoke-static` 转发（§2.2.2） |
| S2-N8 | 引用计数器 | 发射期实时计数；方法/字段引用数任一超 65,536 即报错 TD-D-102/103，不分包（§2.4、§2.8） |
| S2-N9 | debug_info 与行号映射文件 | 默认生成（载体方法行号取 `@虚拟事件` 声明行），`--release` 可关闭；行号映射文件写 `<工程>/.tie/line-map.txt`，不进 APK（§2.7） |
| S2-N10 | `classes.dex` 的 ZIP 形态 | STORED（不压缩）、4 字节对齐；`hasCode=true`（§6.8） |
| S2-N11 | `onActivityResult` 载体的交付范围 | 载体随模板发（覆写 + 转发 + 事件声明），但用户侧触发 API（Intent 构造）第 3 段；第 2 段只验载体存在 + 转换函数单测，真机触发待第 3 段（§2.2.2、§8.3） |
| S2-N12 | 载体类的注解与静态字段 | 第 2 段无注解、无静态字段初值（`@JavascriptInterface` 等运行期注解随第 3 段的 JS 接口类一起做，§2.2.4） |

### 10.2 B 组（权限流，S2-N13–S2-N22）

| # | 事项 | 决定 |
|---|---|---|
| S2-N13 | 权限 API 的形态 | 三个活动方法 + 一个注册方法：`请求权限` / `权限已授予` / `应显示权限说明` / `注册广播接收器`（§3.1）；决议为 `CallBuiltin`（§1.2.8） |
| S2-N14 | `#申请权限完毕` 的事件签名 | `(权限名: 文本, 已授予: 逻辑型, 永久拒绝: 逻辑型)`（§3.1） |
| S2-N15 | 已授权时 `请求权限` 的行为 | 不弹窗，同步触发 `#申请权限完毕(权限名, 真, 假)`（在 `请求权限` 返回前；§3.2） |
| S2-N16 | 并发请求的排队 | FIFO 队列 16 槽；满则 `请求权限` 返回假、不发事件、记 logcat（§3.2） |
| S2-N17 | “永久拒绝”的判定 | 已拒绝 且 `shouldShowRequestPermissionRationale == 假`（且已请求过一次——首次请求前该 API 恒为假，不可单独作判定；§3.2） |
| S2-N18 | `#获得返回数据` 的事件签名 | `(请求码: 整数, 结果码: 整数, 数据: 文本)`；数据为 `Intent.getData()` 的 URI 字符串，无数据时为空（§3.1） |
| S2-N19 | `#获得广播` 的事件内容 | 第 2 段只带动作；extras 忽略并记 debug 级 logcat（Bundle 形态第 3 段；§2.2.3、§3.5） |
| S2-N20 | 广播接收器的注册形态 | 动态注册（`Context.registerReceiver`）；静态 `<receiver>` 声明第 3 段；第 2 段只支持一个接收器实例（§3.5） |
| S2-N21 | 演示的权限与广播动作 | 演示权限选 `android.permission.CAMERA`；演示广播动作用应用包名 + `.PING`，由 `adb shell am broadcast` 发送（§8.1） |
| S2-N22 | 权限请求码的分配 | 由编译器按调用点确定性分配（16 位，0–65535；同一调用点多次申请复用同一码；§3.2） |

### 10.3 C 组（事件模型与输入泵，S2-N23–S2-N27）

| # | 事项 | 决定 |
|---|---|---|
| S2-N23 | D-INT-26（V4 返回键）是否进第 2 段 | 已定：进（§5.3 的四条理由；§11 P2-2） |
| S2-N24 | 除 BACK 外的按键与触摸 | 第 2 段只 `finishEvent(handled=0)`，不分发到事件模型；按键/触摸分发第 3 段（§5.2） |
| S2-N25 | 方法体内事件块 | 改为编译期报错 TD-F-312（文案含“移到类体”的修复提示）；不做局部订阅形态；HIR 的静默丢弃分支删除（§4 第 2 项） |
| S2-N26 | 事件分发器的调用约定 | 注册表键 `(handle, class_name, event_no)` → `fn_ptr`；处理块函数签名 `(handle, args_ptr)`，`args_ptr` 指向事件专属结构体（§1.2.2、§1.4） |
| S2-N27 | `td_event_fire` 的返回值约定 | 带返回值事件的返回值打包为 `i64` 沿原路返回（调用方按事件签名拆包）；无返回值事件返回 0；查不到注册项返回 0 并记 logcat 警告（不崩溃；§1.2.2） |

### 10.4 D 组（Manifest/打包/CLI/遗留分流，S2-N28–S2-N40）

| # | 事项 | 决定 |
|---|---|---|
| S2-N28 | `capabilities.def` 唯一表 | `manifest` 提供唯一加载入口（编译期嵌入 `.def` 内容，不读运行时文件）；CLI 与 `ManifestGen` 共用；未知能力名报 CLI-301（§1.2.4、§4 第 6 项） |
| S2-N29 | `--no-sign` 语义 | 跳过 v1+v2+v3 全部签名；`verify-apk` 的签名三项记 `skip(未签名)`；`build-apk` 打警告行；无签名 APK 装不上是预期行为（§6.6） |
| S2-N30 | `verify-apk` 内迁 | 内部扩展为 V-S1..V-S7（V-S6 = `.so` 动态依赖下移，V-S7 = DEX）；CLI 变薄 wrapper，9 项 1:1 映射（映射表 §7.5；§6.5） |
| S2-N31 | RSA 验签的范围 | v1 RSA 验签进第 2 段（接 `BigUint::ModPow`，失败报 PKG-449）；v2/v3 签名验签延后第 3 段（已定，§11 P2-7；§6.7） |
| S2-N32 | DEP-1 接线 + 平台绑定源 | `driver` 把 `@外部依赖库` 清单传给 `BindingTable::load()`；平台绑定源为 android.jar（发现顺序 `--android-jar` > `TIECC_ANDROID_JAR` > `$ANDROID_HOME/platforms/android-<minSdk>/android.jar` > `~/workspace/aster-tiecode-plugin/tools/android.jar`；找不到报 BND-133（W13 订正：原写 BND-131，第 1 阶段已定义，不得复用），绝不静默回落手写表；§1.2.7） |
| S2-N33 | D-BE-12 进第 2 段 | `.bss` 缓存槽 + `td_jni_init_cache()`（由 `td_input_init` 调一次——W13 订正（D-INT-41）：原写由 `JNI_OnLoad` 调，`JNI_OnLoad` 从不跑）；填充失败即 `td_panic`（§1.2.2、§1.2.3） |
| S2-N34 | D-INT-3 往后放 | 第 2 段仍只接受 zh，导入文件语言继承无观测效应；英文落地时再接线（§4 第 3 项） |
| S2-N35 | lexer/parser 黄金关账 | 补 lexer 黄金 1 例、parser 黄金 4 例，达第 1 阶段 §8.2 目标（8/12；§4 第 9 项） |
| S2-N36 | D-OPEN-1 裁决 | 规则文本为准；修正第 1 阶段设计 §7.2 的示例（1 行）+ 加 1 例包名派生单测（§4 第 10 项） |
| S2-N37 | Manifest 自查启用与新增码 | MFT-341/342 启用；MFT-343 新增（带 intent-filter 的组件缺 `android:exported`）；MFT-344 新增（AAR 清单合并冲突警告）；组件类缺失由警告 MFT-392 改为报错 MFT-341（§6.4） |
| S2-N38 | AAR 清单合并扩展 | 组件、`uses-feature`、`<queries>`、`<application>` 属性四件并入（app 优先；§6.3） |
| S2-N39 | W0 开工门禁 | 最小 DEX（第 0 段 P0-3，448 字节）先装包上真机跑通再开 W1；不过则停下修发射器假设（§9.1 W0） |
| S2-N40 | 载体类名冲突 | 应用自有同名类（与 `TieDirectActivity` / `TieDirectReceiver` 重名）即报错 TD-D-104，不静默改名（§2.2.1） |

**计数核对**：A 组 12 + B 组 10 + C 组 5 + D 组 13 = **40 条**。

---

## §11 已拍板（用户 2026-12-02 07:51 点“全按推荐开工”，共 8 条）

每条给现状 + 提案 + 影响面 + 已定列（用户 2026-12-02 07:51 全按推荐定）。实现按已定列做；若改决定，改动点见“影响面”列。

| # | 事项 | 现状与提案 | 影响面 | 来源 | 已定（2026-12-02 07:51） |
|---|---|---|---|---|
| P2-1 | dex 版本基线：038 还是 039 | 第 0 阶段未核实 dex 039 在 Android 8.x 是否被 ART 接受；用户真机 SDK 36 不受影响。选项：(a) 维持 dex 039，要求目标设备 Android 9+（minSdk 实为 28，与 Q4 的 minSdk 26 冲突，须改 Q4 与工程配置）；(b) 改发 dex 038，覆盖 minSdk 26 的 Android 8.x 设备；(c) 按目标设备分开发（第 2 段不做）。提案：**(b) 038**（§2.9 的三条理由）。 | 只影响 DEX 后端（`CarrierSet.dex_version` 一处常量）与 §2.9 的闭合写法；IR、模板、载体类都不受影响；若选 (a)，工程配置 `minSdk` 默认值 26 → 28、问候与权限演示工程同步改、`verify-apk` 的 minSdk 检查口径同步改 | 第 1 阶段 §11 第 7 条（原样带入） | 选 (b) 038 |
| P2-2 | D-INT-26（V4 返回键）是否进第 2 段 | 用户 2026-12-02 01:44 定第 1 阶段尾“先放着”。提案：**进第 2 段**（§5.3 的四条理由：工作量小、事件模型轮次、V4 是唯一未过的 V 项、“先放着”是暂缓不是否决）。备选：继续往后放（第 3 段与触摸一起做；第 2 段 V6 记“未过（已往后放）”，不阻塞提交，见 §5.4）。 | wrapper 接线代码的有无（§1.2.3）；`td_runtime.c` 的输入泵三函数；§8.3 的 V6 是否可测；若选备选，第 2 段验收表里的 V6 恒为未过 | 第 1 阶段报告 D-INT-26；用户 2026-12-02 01:44 的暂缓决定 | 进第 2 段 |
| P2-3 | 载体 Activity 子类化 NativeActivity | 权限/返回数据回调只能由 Activity 子类接住（§2.2.1 的论证）；总纲 §6.2 称“DEX 只带载体类，不替 Activity”。提案：**同意子类化**——子类仍属载体类（模板生成、无应用逻辑），应用代码仍在 `.so`，F2=A 不变；总纲该句补澄清（附录 B-2）。备选：不同意（则权限回调无处可接，第 2 段须改走轮询形态——须另立设计，本设计不定该路径，见 §9.3 R2）。 | Manifest 主 Activity 名（`android.app.NativeActivity` → 生成的子类名）；`verify-apk` 的主 Activity 检查口径；若选备选，§2.2、§3.2、§8.3 全部重写 | 总纲 §6.2；§2.2.1 的论证 | 同意子类化 |
| P2-4 | native 方法注册：静态注册维持还是切 `RegisterNatives` | 第 1 阶段 §4.6 定一期静态注册（按名导出，`nm -D` 可核对），第 2 阶段载体类数量膨胀时再评估。提案：**维持静态注册**（第 2 段只有 3 个 native 方法，无膨胀问题；注册表须与载体模板同步维护的代价现在付不起）。备选：切动态注册（`JNI_OnLoad` 里按表注册，导出符号可收敛）。 | 注册表的生成位置（DEX 后端生成还是链接驱动生成）；`.so` 动态符号表形态；若选备选，§2.3 与链接根清单须同步改 | 第 1 阶段 §11 第 39 条（原样带入） | 维持静态注册——**W13 订正（D-INT-45）**：真机推翻，改显式 `RegisterNatives`（`td_input_init` 里 `td_register_carrier_natives()`，§2.3）；静态导出符号保留 |
| P2-5 | 事件订阅自动插入的完整清单 | 总纲 §6.1 称“沿用 tiec 的规则”，但未列出哪些基础类自动订阅、哪些不自动。提案：按第 1 阶段 §11 第 20 条的提案先行——第 2 阶段只对**窗口、组件容器、自定义组件**三类自动插入 `订阅事件()`，其余（服务、广播接收器等）须显式写 `订阅事件()`，否则事件块不生效且报 `TD-F-311`。清单须以 `.t` 形态核实后才能定稿（第 1 阶段的同一备注）。 | 语义分析期的订阅表生成；`#申请权限完毕` 等三个新事件落在“窗口自动订阅”里，用户侧不用写订阅语句 | 第 1 阶段 §11 第 20 条（原样带入） | 按第 1 阶段提案先行（窗口、组件容器、自定义组件三类自动订阅） |
| P2-6 | `@附加清单` 的 `节点` 省略时默认挂接点 | 第 1 阶段设计暂定默认 `application`（§6.2），以 tiec 公开文档为准，须核实。提案：**默认 `application` 不变**；跨包引用冲突的文案模板为 `跨包引用冲突：<名> 在 <包A> 与 <包B> 均存在，请用全限定名`（第 1 阶段的同一提案）。 | 诊断文案；Manifest 片段语义；第 2 段的组件声明（service/receiver/provider）都走该默认挂接点 | 第 1 阶段 §11 第 28 条（原样带入） | 默认 application 不变 |
| P2-7 | v2/v3 签名验签是否进第 2 段 | 第 2 段只做 v1 RSA 验签（S2-N31）+ v2/v3 内容摘要对照（第 1 阶段已验证的形态）。提案：**延后到第 3 段**（v2/v3 签名验签要解析签名块、验签 `signed_data`，是独立的工作量；第 2 段的验收不依赖它——安装器本身会验签，真机 V1 就是验签的门禁）。备选：第 2 段一起做（W8 膨胀约一个工作单元）。 | `packaging/apk_verify.*` 的 V-S2/V-S3 实现范围；PKG-447 预留码的启用时间 | D-CLI-7 的余部 | 延后到第 3 段 |
| P2-8 | W0 最小 DEX 真机门禁是否先跑 | 第 0 段报告明确要求“第 2 阶段开工前须先跑通真机 V1–V5（最小 DEX 装包加载调通），否则发射器是在未经证实的地基上盖楼”。提案：**做**（W0，§9.1）——用第 0 段现成的 `classes.dex`（448 字节）装包，真机上 `FindClass` + `hello()` 返回 `TieDirect` 即过；不过则停下修假设。备选：跳过 W0，直接开 W1（省一次真机往返，但“可加载”仍是推断）。 | W1 的开工条件；若选备选，R1 的风险敞口变大（载体 DEX 装不上时才发现地基问题） | 第 0 段报告“对后续阶段的影响”第 3 条 | 做 W0 |

**第 1 阶段 §11 其余 25 条的处理**：仍按第 1 阶段提案先行，第 2 段不碰——名称（#1，已定 `tiecc`）、工程文件（#2，已定 `tiedirect.proj`）、导入形态（#3，已定）、重载（#4，已定允许）、类型别名（#5，已定一期不引入）、资源编译路线（#6，第 3 阶段前定）、IR 的 SSA 演进（#8，第 4 阶段）、`@code` 方案 B 文案边界（#9，第 1 阶段已定 TD-F-504）、自动创建规则（#10，已定首次读取前）、问候最小标准库（#11，已定）、黄金与真机门禁归属（#12，已定）、`继承` 替代表达（#13，提案不引入）、`--gc-sections` 缺省值（#14，分命令缺省）、泛型单态化命名（#15，分隔符 `__` 提案）、属性读写器命名（#16，`取/置` 提案）、顶级语句模式（#17，提案不引入）、接口（#18，提案后期追加）、字符串转义（#19，已定）、`!` 一元非（#22，提案不引入）、AAR 内嵌 jar/so（#23，提案不自动纳入）、绑定表缓存（#24，第 4 阶段）、class major/R.txt 未核实是否立项（#25，提案不立项）、`.d.t` varargs 写法（#26，数组形提案）、`.d.t` 生成工具细节（#27，映射表/每包一文件提案）、`.so` 页对齐默认（#29，4096 提案）、签名密钥算法（#30，只 RSA）、v3 轮换信息（#31，不启用）、`--version` 格式（#32，已定 0.0.1-dev）、问候退化（#33，已定认退化）、IR 二进制序列化（#34，第 4 阶段）、字符串内部表示（#35，UTF-8 提案）、NEON（#36，排除提案）、对象生命期（#37，第 4 阶段；第 2 段注记：载体类句柄在本阶段不释放，对象生命期仍按第 1 阶段显式所有权——无释放）、`失败` 的 IR 形态（#38，第 4 阶段）。

---

## 附录 A：统一诊断码总表（第 2 段新增；第 1 阶段附录 A 全文有效）

### A.1 直接 DEX 后端（`TD-D-xxx`，新增域，15 个）

| 码 | 含义 | 来源 |
|---|---|---|
| TD-D-101 | DEX 发射输入非法（`CarrierSet` 为空或缺类） | §2.1 |
| TD-D-102 | 方法引用数超 65,536（附最大的引用来源；multidex 第 3 段） | §2.4 |
| TD-D-103 | 字段引用数超 65,536（附最大的引用来源；multidex 第 3 段） | §2.4 |
| TD-D-104 | 类名冲突/重复类定义（载体类与应用自有类重名，S2-N40） | §2.2.1 |
| TD-D-105 | 方法描述符非法（参数含 `void` / 参数总长超 255 / 数组维度超 255） | §2.4 |
| TD-D-106 | 字符串非法（MUTF-8 编码失败 / 超长） | §2.4 |
| TD-D-107 | 类型描述符非法 | §2.4 |
| TD-D-108 | DEX 版本不受目标设备支持（预留：039 基线时启用；038 基线时本码不触发） | §2.9 |
| TD-D-109 | 载体类模板生成失败（模板名未知 / 方法签名缺失） | §1.2.1 |
| TD-D-110 | 载体方法签名与绑定表不一致（覆写方法描述符与父类方法不符） | §2.2.2 |
| TD-D-111 | 载体类父类/接口不在绑定表（平台 android.jar 里找不到父类） | §2.2.2 |
| TD-D-112 | `debug_info_item` 生成失败（状态机编码溢出 / 行号倒退） | §2.7 |
| TD-D-113 | 行号映射文件写失败（`.tie/line-map.txt` 写不出） | §2.7 |
| TD-D-114 | DEX 自验失败（附自验项编号） | §2.5 |
| TD-D-115 | DEX 独立校验失败（附校验项编号） | §2.5 |

### A.2 前端（`TD-F-xxx`，新增 1 个）

| 码 | 含义 | 来源 |
|---|---|---|
| TD-F-312 | 方法体内事件块（事件块只许出现在类体；文案含“移到类体”的修复提示） | §4 第 2 项 |

### A.3 绑定（`BND-xxx`，新增 2 个；W13 订正）

| 码 | 含义 | 来源 |
|---|---|---|
| BND-133 | 平台 android.jar 找不到（发现顺序见 §1.2.7；`--android-jar` / `TIECC_ANDROID_JAR` 已设但文件不存在时立即报本码，不继续往下找；绝不静默回落手写表） | §1.2.7 |
| BND-134 | 平台方法签名缺失（android.jar 里找不到 §3.3 清单里的方法签名；每缺一行报一个） | §3.3 |

> 订正：本节原写 BND-131（“平台 android.jar 找不到”）——BND-131 在第 1 阶段已被定义（“重复类内容不同”），按 §0.5“只加不改”不得复用；W9 已改用全仓确认空闲的 BND-133/BND-134，见报告 W9 节。

### A.4 Manifest（`MFT-xxx`，启用 2 个 + 新增 2 个）

| 码 | 含义 | 来源 |
|---|---|---|
| MFT-341 | 载体类在 DEX 里缺失 / `@附加清单` 的组件指向不存在的类（第 1 阶段预留，第 2 段启用；C4/C5） | §6.4 |
| MFT-342 | DEX 存在但 `hasCode=false`（或反之）（第 1 阶段预留，第 2 段启用；C9） | §6.4 |
| MFT-343 | 带 `intent-filter` 的组件缺 `android:exported`（activity / service / receiver 通用） | §1.2.4 |
| MFT-344 | AAR 清单合并冲突（同一组件在 AAR 与 app 清单中声明不一致，app 优先，警告） | §6.3 |

### A.5 打包（`PKG-xxx`，新增 3 个 + 预留 1 个）

| 码 | 含义 | 来源 |
|---|---|---|
| PKG-446 | `classes.dex` 未 4 字节对齐（ZIP 组装检查） | §6.8 |
| PKG-447 | v2/v3 签名验签失败（**预留**，第 3 段启用；第 2 段不触发） | §6.7 |
| PKG-448 | DEX 引用的 native 方法在 `.so` 动态符号表中缺失（链接后自验） | §2.3 |
| PKG-449 | v1 RSA 验签失败（签名与证书公钥不符 / 证书解析失败） | §6.7 |

### A.6 CLI（`CLI-xxx`，新增 2 个）

| 码 | 含义 | 来源 |
|---|---|---|
| CLI-301 | 未知能力名（`--capability <名>` 不在 `capabilities.def` 里；附可用名列表） | §1.2.4 |
| CLI-302 | `--no-sign` 与 `--keystore` / `--cert` 同用（冲突） | §6.6 |

---

## 附录 B：与设计文档的差异登记（须同步回设计文档的项）

本设计在细化总纲与第 1 阶段设计时，发现以下总纲表述须订正或补充。**本附录只登记差异，不改总纲原文**；总纲的修订由用户点头后另行做（修订时按本表逐项核对）。

| # | 差异项 | 总纲原文 | 本设计的做法 | 同步动作 |
|---|---|---|---|---|
| B-1 | dex 版本基线 | 总纲 §5.1 定基线 `dex\n039\0`，Q4 定 minSdk 26 | 已定改发 dex 038（S2-N6，§11 P2-1）；038 覆盖 API 26–36，039 排除 API 26–27 | 总纲 §5.1 补版本选择（拍板后定 038/039） |
| B-2 | “DEX 只带载体类，不替 Activity” | 总纲 §6.2 称选项 A 分工下 DEX 只带载体类、不替 Activity | 裁决（S2-S2）：编译器生成的 `NativeActivity` 子类仍属载体类（模板生成、无应用逻辑），应用 Activity 的角色仍由 NativeActivity 派生类承担，不违 F2=A | 总纲 §6.2 补一笔澄清（W13 核实：真机已证实——V1–V7 全过，载体子类形态在真机上有效；同步仍待用户点头后写入总纲） |
| B-3 | 生命周期映射表的挂接点 | 总纲 §6.1 称权限/返回数据等走 DEX 载体类，未写清 Activity 子类形态 | 挂接点明细：`onRequestPermissionsResult → #申请权限完毕`、`onActivityResult → #获得返回数据`、`BroadcastReceiver.onReceive → #获得广播`，前两者由载体 Activity 子类接住（§3.1） | 总纲 §6.1 的映射表补两行 |
| B-4 | 引用计数器的落地时间 | 总纲 §5.7 称“一期策略：先做单 DEX + 引用计数器” | 计数器在第 2 段落地（TD-D-102/103，§2.4）；`--verbose` 打印计数值供第 3 段分包对照基线（§2.8） | 总纲 §5.7 补“计数器第 2 段落地” |
| B-5 | 权限流的两种形态 | 总纲 §7.5 称“权限流两种形态并存：第 2 阶段交付事件形态，第 4 阶段在同一载体上加任务形态” | 本设计只交付事件形态（§3）；任务形态（`等待 请求权限(...)`）仍是第 4 阶段，不提前 | 总纲 §7.5 不变；本设计确认分工 |
| B-6 | 最小 DEX“可加载”的闭合 | 总纲 §5.1 以 448 字节最小 DEX 为基线；第 0 段标注“可加载未证实” | W0 开工门禁闭合（§9.1 W0）：最小 DEX 装包上真机跑通再开 W1 | 总纲 §5.1 补“可加载由第 2 段 W0 闭合” |
| B-7 | native 方法注册方式（静态 → RegisterNatives） | 总纲未定注册方式；第 1 阶段 §4.6 定一期静态注册，本设计 S2-N4/§11 P2-4 原定维持静态 | D-INT-45 真机证伪：.so 经 `android_dlopen_ext` 加载，ART 按名解析搜不到 `Java_*` 符号，且 `JNI_OnLoad` 从不跑；改显式 `RegisterNatives`（`td_input_init` 里 `td_register_carrier_natives()`）。探查须用 `GetStaticMethodID`（D-INT-46：三个 native 方法全是 static，`GetMethodID` 只解析实例方法） | 设计 §2.3、S2-N4、§11 P2-4 已修订（W13）；总纲不改（总纲未定该项） |
| B-8 | JNI_OnLoad 保存 JavaVM* 的前提 | 第 1 阶段设计称 `JavaVM*` 由 `JNI_OnLoad` 保存；本设计 §1.2.2/§1.2.3/§2.3/§2.6/§3.3 沿用 | D-INT-41 真机证伪：NativeActivity 经 `android_dlopen_ext` 加载 .so，VM 从不调 `JNI_OnLoad`；`JavaVM*` 改由 `td_input_init` 从 `ANativeActivity->vm` 取，缓存初始化改由 `td_input_init` 调 | 设计 §1.2.2/§1.2.3/§2.3/§2.6/§3.3 已修订（W13）；第 1 阶段设计的前提待第 3 段复核 |
| B-9 | registerReceiver 2-arg 形态 | 本设计 §3.5/S2-N20 定 2-arg `registerReceiver(receiver, filter)` | D-INT-46 真机证伪：2-arg 在 Android 14+ 上对非系统广播抛 `SecurityException`；改优先 3-arg + `RECEIVER_EXPORTED`，API 34 以下回退 2-arg | 设计 §3.5 已修订（W13） |
| B-10 | 接收器注销（“随 Activity 销毁而失效”） | 本设计 §3.5 称第 2 段不提供注销 API，接收器随 Activity 销毁而失效 | D-INT-47 真机证伪：不调 `unregisterReceiver` 即报 `IntentReceiverLeaked`；运行时内部在 Activity 销毁时自动注销（`td_input_init` 接 `callbacks->onDestroy` → `td_unregister_receiver`）；用户 API 的注销仍是第 3 段的事 | 设计 §3.5 已修订（W13） |

---

## 附录 C：来源对照表（终稿章节 ← 来源）

| 终稿章节 | 来源 | 对应章节 |
|---|---|---|
| §0 总则与已定前提 | 总纲 + 第 1 阶段设计 + 第 1 阶段报告 + 第 0 段报告 | 总纲 §0、§8；第 1 阶段 §0、§11；第 1 阶段报告“遗留未闭合项”；第 0 段报告“对后续阶段的影响” |
| §1 分模块布局 | 第 1 阶段 §1（增量） | 第 1 阶段 §1.2.8（桩接口）、§1.3（交接结构） |
| §2 DEX 第 1 阶段细化 | 总纲 §5 + 第 0 段 P0-3/P0-4 | 总纲 §5.1–§5.7；第 0 段 MIN-DEX.md、SECTION-SET.md |
| §3 权限流细化 | 总纲 §6.1、§6.2、§7.5 | 总纲 §6.1（事件降法）、§6.2（Manifest 泛化）、§7.5（权限两种形态） |
| §4 第 1 段遗留项分流 | 第 1 阶段报告“遗留未闭合项” | 第 1 阶段报告遗留项第 1–12 条逐项 |
| §5 D-INT-26 与事件模型 | 第 1 阶段报告 D-INT-26 | 第 1 阶段报告 D-INT-26 全文；Aster `AsterUI/src/aui_impl.ast` 的输入泵形态（只学设计） |
| §6 Manifest 泛化 + 打包 | 第 1 阶段 §6 | 第 1 阶段 §6.1–§6.5（声明表、自查 C4/C5/C9、verify-apk） |
| §7 CLI 形态 | 第 1 阶段 §7 | 第 1 阶段 §7.1–§7.8（命令总表、退出码） |
| §8 测试与验证计划 | 第 1 阶段 §8 | 第 1 阶段 §8.1–§8.5（问候程序、套件组织、V1–V5、H/D 表） |
| §9 工作量拆分 | 第 1 阶段 §9 | 第 1 阶段 §9.1–§9.4（W1–W14、返工风险、不做清单） |
| §10 本次新定事项 | 本设计新定 | S2-N1–S2-N40（A 组 12、B 组 10、C 组 5、D 组 13） |
| §11 已拍板 | 第 1 阶段 §11 的带入项 + 本设计新增 | P2-1/P2-4/P2-5/P2-6 带入第 1 阶段 §11；P2-2/P2-3/P2-7/P2-8 新增 |
| 附录 A 诊断码总表 | 第 1 阶段附录 A（增量） | TD-D-xxx 新增域；MFT/PKG/CLI/BND/TD-F 各加新码 |
| 附录 B 差异登记 | 细化时发现 | 总纲 §5.1、§5.7、§6.1、§6.2、§7.5 |
| 附录 C 来源对照表 | 本表 | — |

**来源状态**：第 1 阶段设计（`stage1/STAGE1-DESIGN.md`）与报告（`stage1/STAGE1-REPORT.md`）已合入 main（c862f21）；第 0 段探针报告（`stage0-probes/STAGE0-PROBE-REPORT.md`）已合入 main（d50bd71）；总纲（`docs/TIEC-DIRECT-COMPILER-DESIGN.md`）是只读依据，本文档不改它。终稿与来源不一致处以终稿为准（冲突裁决见 §0.4 S2-S1–S2-S10）。

---

*— 第 2 阶段设计终稿完 —*
