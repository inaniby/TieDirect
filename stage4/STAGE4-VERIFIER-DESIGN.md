# TieDirect 独立校验器设计稿

> **状态**：设计稿，待用户拍板。**实现未开始。**
> 分支 `verifier-design`（从 main `8900d92` 建；worktree `~/workspace/verifier-design-wt`）；
> 版本号仍是 `0.0.1-dev`。
> 总纲已定、本文不重议：用户 2026-12-11 在 llm.asm 边聊定优先级——独立校验器先做，
> 排在 HAL 和热重载沙箱之前；按老规矩设计稿 + 决策清单先行，批了再实施。
> 本稿只出设计，不含实现代码。

---

## §0 背景与范围

### §0.1 问题（两次吃亏，已证实，不是假设）

TieDirect 主机侧校验与发射器共用假设，已两次“主机过了、真机崩”：

| # | bug | 主机为什么过了 | 真机怎么崩的 |
|---|---|---|---|
| ① | 自写链 `R_AARCH64_RELATIVE` 加数算两次（`src/packaging/so_writer.cpp:1248`，修法 `ac9c55e`） | 主机 packaging 套件、verify-apk、apksigner 全过——没有一条检查核对 RELATIVE 的 addend 语义 | V-L-4 webview 包启动约 1 秒即崩：`SIGSEGV`，fault addr `0x3b031b0100003031`，回溯 `td_jni_init_cache+104 ← td_input_init+136 ← ANativeActivity_onCreate+88`（tombstone 2026-12-10 21:51:14，NX789J、Android 16）。根因：`.data+0x50` 的 `__emutls_v.g_td_env` 模板指针应为 `0xbba0`、实为 `0xbbb8`（偏高 `0x18`，即加数）；`0xbbb8` 处 8 字节是 `.rodata` 末尾 `"exynos9810"` 的 `"10"` + 填充 + `.eh_frame_hdr` 头，垃圾值进 TLS JNIEnv* 缓存后解引用即崩。系统性影响：`.data.rel.ro` 169 条 RELATIVE，指向 `.rodata` 的指针串首/串中由 NDK 的 168/0 变自写链的 7/130 |
| ② | 清单属性顺序（D-INT-128，图标修法第 4 轮，修法 `feccc23`） | 主机 aapt2、verify-apk、zipalign 全过；label 字节与 icon 引用逐字节正确 | 真机安装器、启动器、应用信息页回退到蓝格机器人图标与包名 `com.example.webviewdemo`。根因：清单发射器按声明顺序写属性，未按资源 id 排序；设备解析器按资源 id 查属性（疑似二分查找），未升序时 label/icon 查不到。证据：S1（我方清单只改属性顺序、仍 1800 字节、同属性多重集）真机通过，我方清单失败；版本号显示是同一根因的另一面（S1 版本 1/1.0 全对，C1/C5 含 versionCode=1/versionName=1.0、aapt2 可读，安装器却显示 0/null） |

两次的共同教训：**主机校验与发射器共用同一张表、同一个假设时，校验只能证明“发射器按自己的理解写对了”，证明不了“写出的字节符合格式规范与设备/加载器的真实要求”。** 校验器的地面真值必须来自发射器之外：格式规范 + 外部工具。

### §0.2 目标（一句话）

为 TieDirect 做一个与 tiecc 发射器不共用表、代码或假设的独立校验器，直接读最终 APK / `.so` / DEX / AXML 字节，对照格式规范与 llvm-objdump / apksigner / aapt2 等外部工具，一次报出全部不匹配，并给每个旧 bug 一个“旧包失败、新包通过”的回归用例。

### §0.3 范围：做什么、不做什么

做：

- 独立工具，Python 3 标准库实现（§3.1），读最终产物字节，不读 tiecc 中间表示。
- 首轮范围待 S4-V-1 拍板（三选一，推荐 (a)：先做 ELF 重定位 + AXML 属性顺序，即两处已证实 bug 的检查面；DEX + arsc 列为第二轮）。
- 每个检查项写清地面真值来源（§4）；每个旧 bug 一个回归用例（§6）。
- 报告一次报出全部不匹配（§7），不首错即停。

不做：

- 不做成 tiecc 内部自检套件（不进 tiecc 二进制、不调 tiecc 代码、不读 tiecc 的表）；tiecc 内置的 `verify-apk` 与 `dex_verify.cpp` 保留，关系见 §8。
- 不替真机门禁：校验器通过 ≠ 真机通过（§2.2）。
- 不首轮贪全量（待 S4-V-1 拍板）。
- 不改 tiecc 发射器代码：校验器只读产物、只报错，不修产物；修法仍走正常分支流程。

### §0.4 llm.asm SASS 工具链做法（用户定方向的来源）

用户 2026-12-11 在 llm.asm 边聊定的做法，本稿照搬其模式，不另发明：

- 汇编器 / 反汇编器 / 调度校验器用 Python 标准库独立写，再跟 nvdisasm 逐字节对照。
- 对应到 TieDirect：校验器用 Python 标准库独立写，再跟 llvm-objdump / readelf / aapt2 / apksigner 的输出逐项对照（§5）。
- 关键一条：独立实现与外部工具对照是两回事——独立实现是“按规范自己算一遍”，外部工具对照是“拿第三方实现的结果再核一遍”；两者不一致时报“工具间分歧”，不静默取一方（§3.4）。

---

## §1 现状核对（逐项读回代码与实测，不是凭印象）

### §1.1 tiecc 已有的检查（校验器不得共用的部分）

校验器与以下检查的**覆盖可以重叠，代码与表必须零共用**（§2.1、§8）：

| 已有检查 | 位置 | 覆盖 | 为什么仍不够 |
|---|---|---|---|
| `verify-apk` | `src/packaging/apk_verify.cpp`，检查项 V-S1–V-S11 | APK 结构、签名、清单、资源、符号（V-S10 已改查随编译器附的 libc 符号清单，1803 行） | 在 tiecc 进程内；检查口径与发射器同源；RELATIVE addend 语义与 AXML 属性顺序均不在 V-S1–V-S11 内 |
| DEX 独立校验 | `src/backend-dex/dex_verify.cpp`（4134 行），诊断 TD-D-115 | header / 各 id 表排序与去重 / proto shorty / class_defs 顺序与 class_data 四组列表升序 / map_list / checksum 与 SHA-1 / code_item 结构（return opcode 与 proto 返回类型一致，D-INT-30）/ debug_info 可完整解码 | 已是“与发射器零共用代码”的校验（自带 LEB128 / MUTF-8 解码），但仍在 tiecc 进程内、仍是 tiecc 的一部分；本校验器的 DEX 检查（§4.3）不得抄它的表与代码，须按规范重写并与 d8 对照 |
| arsc writer 自读校验 | `src/packaging/arsc_writer.cpp`，不符报 MFT-353 | 写完自读：entry 数 = 池 mipmap 行数 + string 行、ID 与 (density → 文件) 逐项相等 | 写出器自验——与本稿 §0.1 的教训同构：自读只能证明“按自己的理解写对了” |
| packaging 套件 | `tests/packaging/`，682/682（main `8900d92` 口径） | 链接器各写出项的正负对照 | 同上：套件断言由实现者按实现理解所写；RELATIVE 加数 bug 发生时套件全绿 |

结论：tiecc 内已有检查不少，但**没有一个检查的地面真值在 tiecc 之外**。独立校验器补的正是这一层。

### §1.2 两处已证实 bug 的完整证据（校验器的第一批回归用例）

#### ① RELATIVE 加数重复（修法 `ac9c55e`，V-L-4 崩溃）

- 机制：`self_linker.cpp` 解析重定位时已把加数折进 `target_offset`（`tgt_offset = sym.value + rel.addend`，STT_SECTION / LOCAL / GLOBAL Section / Common 四处同款）；`so_writer.cpp:1248` 发射 RELATIVE 时又加一次 `p.addend`（`fr.rela.addend = rel_target + p.addend`，`rel_target` 已含加数）。1242–1244 行注释自写“RELATIVE's addend is the target address itself”，`+ p.addend` 与注释自相矛盾。修法：去掉 `+ p.addend`，只留 `rel_target`。
- 影响面：所有由输入 ABS64（加数非零）派生的 RELATIVE 都错；`td_runtime.o` 单文件 87/137 条 `.rela.data.rel.ro` ABS64 加数非零，另有 `.rela.data` 2/2 条。
- 主机可复现的数字证据（修前 → 修后，webview 自写链包）：
  - `.data+0x08`（`td_ui_post_real` 函数指针）：`0x39614`（落 `.bss`，不在 `.text`）→ `0x2719c`（在 `.text` 内）；NDK 对照 `0x2427c`。
  - `.data+0x50`（`__emutls_v.g_td_env` 模板）：`0xbbb8`（指向故障地址来源）→ `0xbba0`（8 个零模板）；NDK 对照 `0xbb98`。
  - `.data.rel.ro` RELATIVE → `.rodata`：7 串首 / 130 串中 → 168 串首 / 0 串中；NDK 同形 168/0。
- **登记缺口**：此 bug 尚无 DEVIATIONS 条目（grep `RELATIVE` / `加数` 仅命中 D-INT-127 `__dso_handle` 的无关上下文；当前最高号 D-INT-129）。实施时取下一个空号 **D-INT-130** 补登记，见 §10 V-7。

#### ② AXML 属性顺序（D-INT-128，已登记）

- 机制：`axml.cpp: write_axml` 的 `write_el` 按声明顺序写属性，未排序；设备解析器按资源 id 查属性（疑似二分查找），未升序时 label/icon（有时还有 versionCode/versionName）查不到、回退包名与默认图标。
- 修法：每个元素写属性前排序——android-ns 属性按框架资源 id 升序在前，再跟无 ns / 未知 id 属性（相对顺序不变，`stable_sort`）；`AndroidAttrResId` 表已按 API 35 android.jar R.attr 逐项核对，17 项全对。
- aapt2 规范顺序（S1 实测，校验器的真值表）：
  - manifest：`[versionCode, versionName, package]`
  - application：`[theme, label, icon, hasCode]`
  - activity：`[label, name, exported, launchMode, screenOrientation, configChanges]`
  - uses-sdk：`[minSdkVersion, targetSdkVersion]`
  - uses-permission：`[name]`
  - meta-data：`[name, value]`
- 注意：S1 与我方清单同元素、同属性多重集、同值、清单仍 1800 字节，只有三处顺序不同——属性顺序是唯一差别，也是根因。版本号显示是同一根因的另一面（§0.1 表 ② 行）。

### §1.3 外部工具现状（已核实路径与可用性）

| 工具 | 路径 | 用途（本稿） | 状态 |
|---|---|---|---|
| `llvm-objdump-18` / `llvm-readelf-18` | `/usr/bin/llvm-objdump-18`、`/usr/bin/llvm-readelf-18` | ELF 反汇编与结构输出 | 已装（llvm-18） |
| `readelf` / `objdump` | `/usr/bin/readelf`、`/usr/bin/objdump` | ELF 结构输出（第二意见，与 llvm 族交叉） | 已装 |
| `aapt2` | `~/workspace/aster-tiecode-plugin/tools/android-14/aapt2` | `dump xmltree`（AXML 真值）、`dump resources`（arsc 真值） | 已有（build-tools r34） |
| `apksigner` | `~/workspace/aster-tiecode-plugin/tools/android-14/apksigner` | `verify` v1/v2/v3（签名真值） | 已有（build-tools r34） |
| `zipalign` | `~/workspace/aster-tiecode-plugin/tools/android-14/zipalign` | `-c 4` 对齐检查 | 已有（build-tools r34） |
| `d8` | `~/workspace/aster-tiecode-plugin/tools/android-14/d8` | DEX 校验对照 | 已有（build-tools r34） |
| `android.jar`（API 35） | `~/workspace/aster-tiecode-plugin/tools/android.jar` | R.attr 真值表（校验器独立重建的来源，不得抄 `axml.cpp` 的表） | 已有 |
| `python3` | `/usr/bin/python3` | 校验器运行环境 | 已装 |

### §1.4 旧包 / 新包留存现状

| 用例 | 旧包（失败） | 新包（通过） | 备注 |
|---|---|---|---|
| RELATIVE（V-REG-1） | `~/workspace/vl3-dual/postfix-rebased/apks/*-self-294b238.apk`（13 包；webview 181,089 字节，SHA `8f7459def6d741a0b8b862ed7a9c2934a53ec65f5e8ef158900d764fabd47d9a`） | `~/workspace/vl3-dual/postfix-rebased/apks/*-self-d3edac3.apk`（13 包；webview 186,289 字节，SHA `3799c13c8c6393f17e0ac9a599f4991e7b42f1f349594080b004bb3b9a9c72e5`；test-log_230 真机通过） | 两批各 13 包成对，SHA 清单见该目录 `SHA256SUMS.txt` |
| AXML（V-REG-2） | 第三轮未排序清单包（分支 `01d9482` 构建，275,037 字节；SHA 待实施时从该提交重打并登记——见 §6.2） | `~/workspace/icon-fix/out-native-custom.apk`（275,037 字节，SHA `fa1cabf502f4530df66aa001f79d6d561509043196eadb595f41b34629abaf3e`；test-log_229 真机通过） | 旧包与新包同字节数（纯属性重排），须凭 SHA 区分，不得凭文件名 |
| AXML 正向对照 | `~/workspace/icon-fix/variants/S1-attrorder.apk`（280,208 字节，SHA `a22a52d48af58bfae0ac98033906cb235ca182dc9f1872b51a014ead97680add`；真机通过，版本 1/1.0 全对） | — | S1 只改属性顺序，是 A1 检查的正向夹具 |

`*.apk` 在 `.gitignore` 内，不入库；回归用例登记路径 + SHA-256，不把包本身放进仓（§6.3）。

---

## §2 目标与独立性口径

### §2.1 什么叫“独立”（三条红线，任一违反即不算独立）

| # | 红线 | 具体含义 |
|---|---|---|
| I-1 | 不共用表 | 校验器的常量表（资源 id 表、重定位类型表、DEX opcode 表、系统符号表）须独立来源：从格式规范或 `android.jar` / 外部工具输出重建，不得复制 tiecc 源码里的表（`AndroidAttrResId`、`system_symbols.txt`、`dex_verify.cpp` 的表、packaging 的硬编码对照表）。V-0 探针逐项登记每张表的来源 |
| I-2 | 不共用代码与假设 | 校验器不 import、不链接、不调用 tiecc 的任何代码；不读 tiecc 的中间表示（IR / `.o` 输入 / 构建日志）；只读最终产物字节（APK / `.so` / DEX / AXML）与外部工具输出。校验器自己的解析器（ELF / AXML / DEX / arsc / ZIP）按规范从零写 |
| I-3 | 真值在 tiecc 之外 | 每条检查项的“对”由格式规范 + 外部工具输出定义（§4、§5），不是由 tiecc 的输出定义。tiecc 的 `verify-apk` 与 `dex_verify.cpp` 的结论不得作为任何检查项的真值；两者结论与校验器不一致时，按 §8 处理 |

### §2.2 校验器的判定与真机门禁的关系

- 校验器是**主机门禁**，不是真机门禁的替代品。RELATIVE 修法后仍须真机 V-L-4（test-log_230），AXML 修法后仍须真机安装器截图——校验器通过只证明“字节符合规范与外部工具的理解”，不证明“设备接受”。
- 反过来，真机通过也不免校验器：真机只证明“这一个包在这台设备上跑起来了”，校验器证明“这一批包的结构都对”。两者并行，缺一不可（待 S4-V-9 拍板）。
- 校验器不得输出“真机可免”之类的结论；报告只写字节层面的通过/失败。

### §2.3 严重度与已知偏差清单（WARN 的 fail-closed 规则）

| 严重度 | 含义 | 对退出码的影响 |
|---|---|---|
| FAIL | 字节不符合规范或与外部工具输出不一致 | 退出码 1（§7） |
| WARN | 字节与规范有偏差，但该偏差已在 `src/sema/DEVIATIONS.md` 登记为已知未修项（如 d1 余量 LOCAL OBJECT/NOTYPE/FILE、D-INT-124 弱 UND 重复 29、ADRP+ADD 277 对 DEFAULT 具名目标走 GOT 待核实） | 不阻塞，退出码仍为 0；报告列出登记号 |
| INFO | 对照性信息（如与 NDK 链产物的允许差异：build-id、note 内容、hash 排布——按 S4-L-1 (a) 行为等价口径） | 只记录 |

**fail-closed 规则**：WARN 必须有 DEVIATIONS 登记号；无登记号的偏差不得降级为 WARN，一律 FAIL。校验器实施时维护一张“已知偏差 → 登记号”映射表，映射表本身是校验器源码的一部分，随 DEVIATIONS 的增减同步更新。

---

## §3 架构

### §3.1 形态与落点（待 S4-V-5 拍板，推荐 (a)）

- 形态：独立 Python 3 脚本工具，不进 tiecc 二进制、不参与 tiecc 构建；tiecc 构建不依赖它。
- 落点（推荐）：仓内 `tools/verifier/`（`td_verify.py` 主入口 + `checks/` 各格式检查模块 + `fixtures/` 回归用例登记），随 TieDirect 仓版本管理；运行时只依赖 Python 3 标准库 + §1.3 的外部工具（外部工具缺失时对应检查项报“工具不可用”，不静默跳过——见 §3.4）。
- 调用：`python3 tools/verifier/td_verify.py <apk> [--checks E,A] [--json out.json]`；测试套件与 01:00 全量门禁可调它（§9 V-V-5）。

### §3.2 模块划分

| 模块 | 职责 | 地面真值来源 |
|---|---|---|
| `zip_reader.py` | ZIP 容器解析：条目表、压缩方式、对齐、定序 | ZIP 规范；`zipalign -c 4` 对照 |
| `elf_reader.py` | ELF 解析：头、程序头、节、动态段、`.dynsym`、`.symtab`、`.rela.dyn`、`.eh_frame_hdr` | ELF 规范（System V gABI + AArch64 补充）；`llvm-readelf-18` / `readelf` 对照 |
| `axml_reader.py` | AXML 解析：串池、资源映射、元素树、属性（ns / 名 / 值类型 / 资源 id） | Android 二进制 XML 格式（AOSP `ResourceTypes.h`）；`aapt2 dump xmltree` 对照 |
| `dex_reader.py` | DEX 解析：header、id 表、class_defs、code_item、debug_info | DEX 格式规范；`d8` 对照；`dex_verify.cpp` 的口径只作参考，不得抄代码与表 |
| `arsc_reader.py` | arsc 解析：package、TypeSpec、Type、entry、config | AOSP `ResourceTypes.h`；`aapt2 dump resources` 对照 |
| `checker.py` | 检查项注册与执行（V-CHK-*）、一次收集全部不匹配 | §4 清单 |
| `reporter.py` | 人读文本 + JSON 报告、退出码（§7） | — |
| `fixtures.py` | 回归用例登记（路径 + SHA-256 + 期望 verdict） | §6 清单 |

### §3.3 调用方式与输入

- 输入：最终 APK 文件（校验器自行解包其中的 `lib/arm64-v8a/*.so`、`classes*.dex`、`AndroidManifest.xml`、`resources.arsc`）；也接受单个 `.so` / `.dex` / AXML 文件直验（便于回归用例只验一个文件）。
- 不接受的输入：tiecc 中间产物（`.o`、IR 文本、构建日志）——收到即报错退出（I-2）。
- 检查范围可选（`--checks` 按格式分组：E / A / D / R / Z）；默认全量（按 S4-V-1 定下的范围）。

### §3.4 自带解析 vs 外部工具对照（双通道，待 S4-V-7 拍板，推荐 (a)）

- 双通道：每条检查项先由校验器自带解析按规范算一遍，再拿外部工具输出核一遍；两者一致才判 PASS。
- 外部工具缺失时：对应检查项报 `TOOL-MISSING`（FAIL 的一种，不静默跳过、不降级 WARN）——缺工具等于没验，不能算过。
- 两者不一致时：报 `TOOL-DIVERGENCE`（工具间分歧），附双方输出，不静默取一方；分歧本身是一条 FAIL，须人工裁决后才能消除（裁决结果进设计稿附录或 DEVIATIONS）。
- 外部工具输出只作对照，不作解析替代：校验器不得“调 aapt2 出结果就完事”——aapt2 只能证明 aapt2 读得懂，不能证明字节符合规范；自带解析才是第一判据。

---

## §4 校验项清单

编号：`V-CHK-E*`（ELF）、`V-CHK-A*`（AXML）、`V-CHK-D*`（DEX）、`V-CHK-R*`（arsc）、`V-CHK-Z*`（ZIP/APK）。
首轮范围按 S4-V-1 定；下表把三档范围的检查项一次列清，实施按已定范围取子集。

### §4.1 ELF（V-CHK-E1–E10，首轮，S4-V-1 (a) 的核心）

| # | 检查 | 地面真值 | 关联 bug / 备注 |
|---|---|---|---|
| E1 | ELF 头：`ET_DYN`、机器码 AArch64（183）、LOAD 段 16KB 对齐（Align `0x4000`） | ELF 规范；`readelf -h -l` | L-0 ⑤；与 NDK 链产物对照（允许差异：build-id、note，见 §2.3 INFO） |
| E2 | 动态段：`DT_NEEDED` 集合由符号引用驱动（无引用则无 `libdl.so`）、`BIND_NOW`、无 `DT_SONAME`、无 VERNEED | ELF 规范；`readelf -d` | S4-L-9（L-0 ④：首轮不发 note、不发 VERNEED）；`libdl.so` 去留按引用定 |
| E3 | **RELATIVE 重定位 addend 语义**：每条 `R_AARCH64_RELATIVE` 的 addend 必须等于其目标地址本身（loader 写 addend + load bias）；且 addend 指向的目标须落在有效节内；指向 `.rodata` 字符串的指针须落在串首（不得落在串中） | ELF 规范（`R_AARCH64_RELATIVE` 语义）；`llvm-readelf -r` + 自解析双通道 | **bug ① 的直接检查**。旧包证据：`.data+0x50` `0xbbb8` ≠ `0xbba0`、`.data+0x08` `0x39614` 不在 `.text` 内、串首 7/137。另查：函数指针目标须在 `.text` 内（`llvm-objdump -d` 抽查） |
| E4 | JUMP_SLOT / GLOB_DAT / ABS64：类型与目标一致，addend 语义按规范（ABS64 的 addend 是目标地址 + 加数，须与 `.rela.dyn` 逐条核对） | ELF 规范；`readelf -r` | 与 E3 同源；ABS64 是 RELATIVE 的上游（加数折进 `target_offset` 的那一步） |
| E5 | `.dynsym` 可见性：HIDDEN / INTERNAL 不进 `.dynsym`；WEAK 不提级为 GLOBAL；DEFAULT 具名目标的决议按 §5.6 | ELF 规范；`readelf --dyn-syms` | D-INT-121（L-8 已修）；可见性是 V-L-3 B-1 的归零项 |
| E6 | `.eh_frame_hdr` 的 `fde_count` == FDE 记录数 | ELF / `.eh_frame_hdr` 格式；自解析 + `readelf --debug-dump=frames-interp` | d2 / D-INT-125（已修；26/26 包 hdr `fde_count` 与 FDE 数一致） |
| E7 | `.symtab` LOCAL 函数名完整（`--no-strip` 时 LOCAL STT_FUNC 名须在） | ELF 规范；`readelf -s` | d1 / D-INT-126（已修函数名部分；LOCAL OBJECT / NOTYPE / FILE 余量按 §2.3 作 WARN，须有登记号） |
| E8 | `__dso_handle` 合成：`.data.rel.ro` 首部 8 字节零槽 + 自指 RELATIVE（addend = 槽自身地址）、`.symtab` LOCAL HIDDEN OBJECT 8 字节 | ELF 规范；crtbegin 语义（D-INT-127 登记的实测结论：平凡输入 ld.lld 直链无此符号，加 `crtbegin_so.o` 后有） | d5 / D-INT-127（已修） |
| E9 | GOT / PLT 一致性：GOT 槽内容与重定位一致；ADRP+ADD（277）对 DEFAULT 具名目标走 GOT | ELF 规范；`llvm-objdump -d` | 遗留待核实（ADRP+ADD 277 走 GOT 是自写链遗留项）：在核实前按 §2.3 作 WARN（须登记号），不得静默 PASS |
| E10 | `.init_array` / `.fini_array` 条目数与 RELATIVE 填充一致（条目须由 RELATIVE 填充、目标在 `.text` 内） | ELF 规范；`readelf -x` + `-r` | B-3（init/fini 0 vs 2 待 V-L-4 真机验证）：校验器只断言结构，不替代真机 |

### §4.2 AXML（V-CHK-A1–A6，首轮，S4-V-1 (a) 的核心）

| # | 检查 | 地面真值 | 关联 bug / 备注 |
|---|---|---|---|
| A1 | **元素内属性顺序**：android-ns 属性按框架资源 id 升序在前，再跟无 ns / 未知 id 属性（相对顺序不变）；id 表须独立重建（从 API 35 `android.jar` R.attr 读，不得抄 `axml.cpp` 的 `AndroidAttrResId` 表） | aapt2 规范顺序（S1 实测，§1.2 ②）；`aapt2 dump xmltree` 双通道 | **bug ② 的直接检查**。旧包证据：S1（只改顺序）通过、我方旧清单失败；C1/C5 版本 0/null。校验器须逐元素逐属性核对，不只核 manifest/application/activity 三处 |
| A2 | 属性值类型：`label` 是 STRING、`icon` 是 REFERENCE（`0x7f010000`）、`versionCode` 是 INT_DEC、`versionName` 是 STRING；`theme` 是 REFERENCE | AXML 值类型规范；`aapt2 dump xmltree` | label/icon 同败曾证明“不是编码值问题，是属性查找失败”——A2 与 A1 须同时过，单过一项不算过 |
| A3 | 串池：UTF-8 / UTF-16 标志与实际编码一致；池内串引用有效、无越界 | AXML 串池格式；`aapt2 dump xmltree` | 第一轮串池 UTF-8 修法曾真机失败——池编码本身须验，不只验标志位 |
| A4 | 资源映射：每条映射 id 在 `android.jar` R.attr 或应用资源范围内；映射数与属性名数一致 | R.attr + arsc；自解析 | 第三轮“资源映射改 14 条短映射”曾真机失败——映射值须逐条核对 |
| A5 | chunk 结构：`START_ELEM` headerSize 16、attributeStart 20、attributeSize 20；chunk size 与实际长度一致 | AXML 格式；aapt2 输出 | D-INT-20（headerSize/attributeStart 写 36/36 曾致 apksig “Attributes end/start offset out of bounds”） |
| A6 | 清单与 arsc 一致：`label` / `icon` 引用在 arsc 中存在（icon `0x7f010000` 有 mipmap 条目；`string/app_name` `0x7f020000` 存在，值为 label 文本） | arsc + `aapt2 dump resources` | 跨格式一致性：清单引用悬空时，单看 AXML 全对、装包仍失败 |

### §4.3 DEX（V-CHK-D1–D6，第二轮；S4-V-1 选 (b) 时进首轮）

| # | 检查 | 地面真值 | 备注 |
|---|---|---|---|
| D1 | header：magic、checksum、SHA-1、file_size、header_size、map_list 位置与内容 | DEX 格式规范；`d8` 对照 | 规范章节号由 V-0 探针 pin |
| D2 | 各 id 表排序与去重：string_ids、type_ids、proto_ids、field_ids、method_ids | DEX 格式规范 | 与 `dex_verify.cpp` 同口径、零共用代码（§8） |
| D3 | class_defs 顺序与 class_data 四组列表升序（static_fields / instance_fields / direct_methods / virtual_methods） | DEX 格式规范 | 同上 |
| D4 | code_item 结构：return opcode 与 proto 返回类型一致 | DEX 格式规范；ART 校验器语义 | D-INT-30（return opcode 与 proto 返回类型不一致曾致 ART 校验失败） |
| D5 | debug_info 可完整解码（LEB128 / MUTF-8 状态机走完，无截断） | DEX 格式规范 | 同上 |
| D6 | DEX 与 `.so` 转发桩表一致：DEX 新增 native 方法须在 `.so` 有同名转发桩（反之亦然） | 总设计 §5.5；自解析双格式对照 | DEX 新增 native 须同步 `.so` 转发桩表——曾有遗漏致真机缺方法 |

### §4.4 resources.arsc（V-CHK-R1–R4，第二轮；S4-V-1 选 (b) 时进首轮）

| # | 检查 | 地面真值 | 备注 |
|---|---|---|---|
| R1 | package / TypeSpec / Type 结构：1 package、每类型 1 个 TypeSpec、每条目每密度 1 个 Type chunk（1 个 entry id × N 个 density config，不是 N 个 entry id） | arsc 格式（AOSP `ResourceTypes.h`）；`aapt2 dump resources` | `arsc_writer.h` 登记的 aapt2 实测形态（5 密度图标只出 1 个 resource `0x7f010000` 挂 5 个 config） |
| R2 | TypeSpec flags：有非零密度 config 的条目 `0x100`，只有默认 config 的条目 `0x0` | aapt2 2.19 实测（见 `arsc_writer.h` 注释） | flags 错则密度选择失效 |
| R3 | entry id 与清单引用一致（`0x7f010000` mipmap、`0x7f020000` string/app_name） | AXML + 池；`aapt2 dump resources` | 与 A6 同源、反向核对 |
| R4 | config 密度与 res/ 文件一一对应（每个 density config 有对应 PNG 文件；无悬空 config、无缺文件） | ZIP 清单 + arsc | 缺文件时安装器读不到图标（与 A6 同类失效） |

### §4.5 ZIP / APK 容器与签名（V-CHK-Z1–Z3，第二轮；S4-V-1 选 (c) 全量时进首轮）

| # | 检查 | 地面真值 | 备注 |
|---|---|---|---|
| Z1 | ZIP 定序与对齐：Manifest → arsc → res/ → assets/ → lib/ → dex → META-INF；`.so` / dex ZIP 内 16K 对齐，未压缩条目 4 字节对齐 | ZIP 规范；`zipalign -c 4` | 第二轮清单 STORED + 16K 对齐曾真机失败——对齐本身须验 |
| Z2 | 签名：v1 + v2 + v3 自签结构有效，`apksigner verify` 为 true（v1 false / v2 true / v3 true 是已知形态，见 V-L-3 postfix 结论——v1 false 是自签形态的既定事实，不判 FAIL，记 INFO） | APK 签名方案 v2/v3 规范；`apksigner`（外部工具为准） | 签名是 tiecc 自实现（`src/packaging/signer.cpp`），更须外部工具验 |
| Z3 | `zipalign -c 4` 通过 | zipalign（外部工具为准） | 与 Z1 同源、工具侧复核 |

---

## §5 外部工具对照表

| 工具 | 对照项 | 调用形态（实施时 pin 确切命令） | 输出解析 |
|---|---|---|---|
| `llvm-readelf-18` | E1、E2、E4、E5、E7、E10 | `llvm-readelf-18 -h -l -d -s -r -x <节> <so>` | 按节/条目逐项比对，不只比 exit 码 |
| `readelf` | E1、E2、E4、E5（第二意见） | `readelf -h -l -d -s -r <so>` | 与 llvm-readelf 交叉；两者分歧报 TOOL-DIVERGENCE |
| `llvm-objdump-18` | E3（函数指针目标在 `.text` 内）、E9 | `llvm-objdump-18 -d --no-show-raw-insn <so>` | 目标地址落在 `.text` 地址区间内 |
| `aapt2 dump xmltree` | A1–A5 | `aapt2 dump xmltree <apk> AndroidManifest.xml` | 逐元素逐属性比对顺序、ns、值类型 |
| `aapt2 dump resources` | A6、R1–R3 | `aapt2 dump resources <apk>` | entry id、flags、config 逐项比对 |
| `apksigner verify` | Z2 | `apksigner verify --verbose <apk>` | v1/v2/v3 各自 true/false（v1 false 记 INFO，见 Z2） |
| `zipalign -c 4` | Z1、Z3 | `zipalign -c 4 <apk>` | exit 码 + 输出 |
| `d8` | D1–D6 | `d8 --release --output /tmp/... <dex>` 或等价校验调用（V-0 pin） | 成功/失败 + 诊断；失败须与自解析结论一致 |

---

## §6 回归用例清单（旧包失败、新包通过）

### §6.1 V-REG-1：RELATIVE 加数重复

- 旧包：`~/workspace/vl3-dual/postfix-rebased/apks/webview-self-294b238.apk`（181,089 字节，SHA `8f7459def6d741a0b8b862ed7a9c2934a53ec65f5e8ef158900d764fabd47d9a`）。
- 新包：`~/workspace/vl3-dual/postfix-rebased/apks/webview-self-d3edac3.apk`（186,289 字节，SHA `3799c13c8c6393f17e0ac9a599f4991e7b42f1f349594080b004bb3b9a9c72e5`；test-log_230 真机通过）。
- 断言：旧包 E3 FAIL（`.data+0x50` 为 `0xbbb8` ≠ `0xbba0`；`.data+0x08` `0x39614` 不在 `.text` 内；`.rodata` 串首 7/137）；新包 E3 PASS（`.data+0x50` `0xbba0`、`.data+0x08` `0x2719c` 在 `.text` 内、串首 168/168）。
- 扩展：其余 12 个演示新旧包成对登记（同目录 `SHA256SUMS.txt`），V-4 实施时逐个过；旧包在 E3 之外的已修检查上须 PASS（防止用例本身过期——旧包只应在 E3 上失败）。

### §6.2 V-REG-2：AXML 属性顺序

- 旧包：第三轮未排序清单包，从分支 `01d9482` 重打（275,037 字节；SHA 待实施时重打后登记进 `fixtures.py`，不得凭文件名认包）。重打命令与 tiecc 版本（`01d9482` 的 tiecc）须一并登记。
- 新包：`~/workspace/icon-fix/out-native-custom.apk`（275,037 字节，SHA `fa1cabf502f4530df66aa001f79d6d561509043196eadb595f41b34629abaf3e`；test-log_229 真机通过）。
- 断言：旧包 A1 FAIL（manifest / application / activity 至少一处属性未按 id 升序；另 C1/C5 形态的版本 0/null 可作 A1 的辅助证据）；新包 A1 PASS（与 S1 逐元素逐属性一致）。
- 正向对照：`~/workspace/icon-fix/variants/S1-attrorder.apk`（280,208 字节，SHA `a22a52d48af58bfae0ac98033906cb235ca182dc9f1872b51a014ead97680add`；真机通过，版本 1/1.0 全对）——A1 PASS，版本可读。

### §6.3 用例的维护规则

- 每个旧 bug 一个用例；新 bug 发现时按同款加用例（旧包 = 修法前提交的包或重打，新包 = 修法后真机通过的包），不得“只登记新包通过”。
- 用例登记路径 + SHA-256 + 期望 verdict（旧包 FAIL 的检查项、新包 PASS 的检查项）；包本身不入库（`*.apk` 在 `.gitignore` 内），路径指向 `~/workspace/` 下的留存目录。
- 用例过期规则：旧包在“E3/A1 之外”的检查上出现新的 FAIL 时，用例标记过期（须重打旧包或更新期望），不得静默改期望。

---

## §7 报告形态与退出码

- 一次报出全部不匹配：检查项全部跑完再汇总，不在第一个 FAIL 处停；报告按检查项编号列出每项的 verdict（PASS / FAIL / WARN / INFO / TOOL-MISSING / TOOL-DIVERGENCE）与证据（偏移、期望值、实际值、外部工具输出行）。
- 人读文本（默认 stdout）+ 机器可读 JSON（`--json out.json`）：JSON 每项含 `id`、`severity`、`expected`、`actual`、`evidence`、`tool`（外部工具对照结果）。
- 退出码：0 = 无 FAIL（WARN/INFO 不阻塞）；1 = 有 FAIL（含 TOOL-MISSING 与 TOOL-DIVERGENCE）；2 = 输入/用法错误（文件不存在、非 APK/ELF/DEX、拒绝中间产物输入——fail-closed）。
- 报告头须含：校验器版本、被验包 SHA-256、检查范围（S4-V-1 已定范围）、外部工具版本（`llvm-readelf-18 --version`、`aapt2 version` 等，V-0 pin 采集方式）。

---

## §8 与 verify-apk / dex_verify.cpp / arsc 自读校验的关系

| 已有检查 | 关系 | 结论不一致时 |
|---|---|---|
| `verify-apk`（V-S1–V-S11，tiecc 内置） | 覆盖可重叠（Z1/Z2 与 V-S 项有交集），代码与表零共用；verify-apk 仍是 tiecc 内置检查，随构建跑 | 以校验器 + 外部工具为准；分歧记入 DEVIATIONS（新号顺延），不得改校验器去迎合 verify-apk |
| `dex_verify.cpp`（TD-D-115，tiecc 内置） | DEX 检查口径可参考，代码与表零共用；本校验器的 D1–D6 按规范重写 | 同上 |
| arsc writer 自读校验（MFT-353） | 写出器自验保留；本校验器的 R1–R4 是外部审计，不替代自读 | 同上 |
| packaging 套件（682/682） | 套件断言仍由实现者维护；校验器的回归用例（§6）是另一层：旧包 FAIL / 新包 PASS，断言由 bug 证据定义，不由实现理解定义 | 套件绿、校验器红时，以校验器为准查根因（两次教训的复现形态） |

一句话：tiecc 内的检查证明“实现按自己的理解写对了”，独立校验器证明“写出的字节符合规范与外部工具的理解”；两者结论不一致时，错的优先怀疑实现侧，不是校验器侧——但须有证据（§3.4 的 TOOL-DIVERGENCE 机制），不是盲信。

---

## §9 验证口径（V-V-1–V-V-5，校验器自身的验证；待 S4-V-9 拍板口径，推荐 (a)）

- **V-V-1 正负对照**：全部回归用例（§6）旧包 FAIL、新包 PASS；aapt2 参考包（`~/workspace/icon-fix/ref-aapt2-v3.apk`，aapt2 自己出的包）全 PASS；故意损坏的包（改一个 RELATIVE addend、乱序一个属性）对应检查项 FAIL、其余 PASS。
- **V-V-2 外部工具对照**：校验器自带解析与外部工具输出逐项一致（§5 表）；人为制造分歧（改外部工具版本或改输入）时报 TOOL-DIVERGENCE，不静默取一方。
- **V-V-3 全量报告**：对一个故意多处损坏的包（RELATIVE 错 + 属性乱序 + 签名坏），一次报出全部三处 FAIL（计数核对：3/3，不少报、不早停）。
- **V-V-4 零共用审计**：grep 证明校验器不 import tiecc 代码、不读 tiecc 的表（`AndroidAttrResId`、`system_symbols.txt`、`dex_verify.cpp` 的表、packaging 硬编码对照表）；每张表的来源逐项登记在 V-0 探针报告里；审计本身是测试套件的一项，跑全量时必跑。
- **V-V-5 接入测试套件**：`tests/verifier/` 新套件（回归用例 + 正负对照 + 零共用审计）；全量 14 套件 + verifier 套件在 01:00 门禁跑；`tiecc verify-apk` 的结论不作为 verifier 套件的输入。

判定标准：V-V-1–V-V-5 全过才算校验器验证过；其中 V-V-1（旧包 FAIL / 新包 PASS）是硬门禁——旧包不 FAIL 等于用例失效，须先修用例再谈校验器通过。

---

## §10 工作分解

| # | 项 | 内容 | 依赖 |
|---|---|---|---|
| V-0 | 地面真值探针（实施前必须先跑，结论进本稿附录） | 对旧/新包 + aapt2 参考包跑 §5 全部外部工具，输出存为夹具；pin 每条检查项的规范章节号（ELF / AXML / DEX / arsc / ZIP 各自的出处）；独立重建 R.attr 表（从 `android.jar` 读，不抄 `axml.cpp`）；核实 d8 的 DEX 校验调用形态；登记每张表的来源（I-1） | 无 |
| V-1 | 骨架与报告器 | CLI、APK 解包、检查项注册、一次收集全部、文本 + JSON 报告、退出码（§7）；拒绝中间产物输入（fail-closed） | V-0 |
| V-2 | ELF 检查 E1–E10 | `elf_reader.py` + 检查项 + 外部工具对照（llvm-readelf / readelf / llvm-objdump）；E3/E4 的 RELATIVE/ABS64 语义是核心 | V-1 |
| V-3 | AXML 检查 A1–A6 | `axml_reader.py` + 检查项 + aapt2 对照；A1 的 R.attr 独立表是核心 | V-1 |
| V-4 | 回归用例 RELATIVE + AXML | V-REG-1 / V-REG-2 落地（旧包重打与 SHA 登记、期望 verdict、过期规则）；V-V-1 正负对照 | V-2、V-3 |
| V-5 | DEX 检查 D1–D6（第二轮；S4-V-1 选 (b) 时进首轮） | `dex_reader.py` + 检查项 + d8 对照；D6 跨格式一致性（DEX native ↔ `.so` 转发桩） | V-1 |
| V-6 | arsc + ZIP/APK 检查 R1–R4、Z1–Z3（第二轮；S4-V-1 选 (c) 时进首轮） | `arsc_reader.py` + 检查项 + aapt2 dump resources 对照；ZIP 定序/对齐 + apksigner/zipalign 对照 | V-1 |
| V-7 | 测试、文档、收尾 | `tests/verifier/` 套件（V-V-1–V-V-5）+ DEVIATIONS 登记（RELATIVE 加数 bug 补登 **D-INT-130**；校验器本身的新条目按实施时取号）+ 测试说明（`stage3/W12-TEST-INSTRUCTIONS.md` 新增 V-V 一节）+ 本稿附录 A/B 落袋 | V-4（首轮）/ V-6（全量） |

---

## §11 不做 / 待定事项

- 不做：校验器不修产物、不接 tiecc 构建、不替代真机门禁、不首轮贪全量（§0.3）。
- 待定（不阻塞设计批复，实施时按 S4-V-1 已定范围取）：D5 的 debug_info 解码深度（全量解码 vs 结构走完）；Z2 的 v1 false 形态是否随签名实现变化而改判（现按 INFO）；E9 的 ADRP+ADD 277 走 GOT 核实（自写链遗留，校验器先作 WARN）。
- 与其它线的关系：cxx-interop 重分析已完成（2026-12-11 00:31，报告 `~/workspace/cxx-interop-reanalysis.md`，留作备用，校验器优先；用户 2026-12-11 00:28 定）；结论是设计方向与声明模型全部成立、链接层假设被自写链合入整体推翻（核心层已就绪——`.a` 腿 GNU ar 解析 + 按需拉取、`.so` 腿 PrebuiltSharedLib + find_provider + NEEDED 推导、`.init_array` 机制均已实现，只剩 driver 接线）、S4-X-2 推荐 (a) 不变。校验器设计与实施不依赖 cxx 结论，两线互不阻塞；但 cxx 落地后新增的链接形态（预编 `.a` 按需拉取、预编 `.so` 第二 lib 条目）进入校验器检查面时，须按 §6.3 同款加回归用例。HAL 与热重载沙箱排在校验器之后（用户 2026-12-11 定优先级），本稿不议。

---

## 附录 A 证据清单（命令与关键输出）

- RELATIVE 修前/修后数字：`~/workspace/linker-crash/rela-compare.txt`（self total 430 / ndk total 438；self RELATIVE 171 / ndk RELATIVE 175）；`.data+0x50` 修前 `0xbbb8` → 修后 `0xbba0`、`.data+0x08` 修前 `0x39614` → 修后 `0x2719c`、串首 7/130 → 168/0（见自写链修法回报与主代理静态复核）。
- AXML 顺序证据：`~/workspace/icon-fix/diff-report.txt`（我方清单 vs aapt2 清单：池、映射、chunk 序列逐项差异）；S1 包 `~/workspace/icon-fix/variants/S1-attrorder.apk`（280,208 字节，SHA `a22a52d4…`）；修好包 `~/workspace/icon-fix/out-native-custom.apk`（275,037 字节，SHA `fa1cabf502…`）。
- 外部工具路径：`which llvm-objdump-18 llvm-readelf-18 readelf objdump python3` 全在 `/usr/bin`；`~/workspace/aster-tiecode-plugin/tools/android-14/` 下有 `aapt2`、`apksigner`、`zipalign`、`d8`（build-tools r34）；`android.jar`（API 35）在 `~/workspace/aster-tiecode-plugin/tools/android.jar`。
- tiecc 已有检查：`src/packaging/apk_verify.cpp`（V-S1–V-S11）；`src/backend-dex/dex_verify.cpp`（4134 行，TD-D-115）；`src/packaging/arsc_writer.cpp`（自读校验，MFT-353）；`src/sema/DEVIATIONS.md`（D-INT-128 属性顺序、D-INT-121 可见性、D-INT-125/126/127 d2/d1/d5；RELATIVE 加数 bug 尚无条目，最高号 D-INT-129）。
- 回归包 SHA 清单：`~/workspace/vl3-dual/postfix-rebased/apks/SHA256SUMS.txt`（294b238 旧批 13 包 + d3edac3 新批 13 包）。
- V-7 落袋（2026-12-11，分支 `verifier-design`，不改正文）：`tests/verifier/run_tests.py`（V-V-1–V-V-5，7 项）+ `tests/run_all.py` 接入（EXPECTED 加 `("verifier", 7)`，目标总计 103 → 110）；`src/sema/DEVIATIONS.md` 补登 D-INT-130（RELATIVE 加数 bug）；测试说明 `stage3/W12-TEST-INSTRUCTIONS.md` 新增 V-V 一节；V-V 套件跑通（见本附录末尾的 V-7 小结）。校验器本身的表来源登记见 `tools/verifier/V0-PROBE-REPORT.md` §7；缓存键前缀规则见 `tools/verifier/td_verify.py`（`VerifyContext.cache` 注释）与 `tools/verifier/README.md`。

## 附录 B 与假设不符的点（派单时假设 vs 实测）

- 派单称“旧包用已存的失败包（如 V-L-4 崩溃前的包、图标修法前的包）”——实测：RELATIVE 旧包已存（294b238 批 13 包，SHA 清单齐全）；AXML 旧包（第三轮 `01d9482` 构建）未在 `~/workspace/icon-fix/` 内找到已存文件，须从该提交重打（§6.2）。不是“两个旧包都已存”。
- 派单称范围三选一是“(1) ELF+AXML；(2) 再加 DEX+arsc；(3) 全量”——本稿按此列，但 (2) 的 DEX 部分已有 tiecc 内独立校验（`dex_verify.cpp`，TD-D-115），外部独立校验是增量而非救火；(3) 的“全量”另含 ZIP/签名（Z1–Z3），须在决策清单里说清全量的边界，不含糊。
- 总设计 `docs/TIEC-DIRECT-COMPILER-DESIGN.md` §5.3 已有“校验：发射器要满足 ART 校验器”一节与 `dex_verify.cpp`——独立校验器不是从零发明校验概念，是把校验的地面真值从 tiecc 内移到 tiecc 外。

### V-0–V-7 实施结论（V-7 追加，2026-12-11；只追加附录，正文决策表不动）

- **E3 修正（V-0 §3）**：设计稿 §6.1 的 V-REG-1 断言（`.data+0x50` 为 `0xbbb8`、`.data+0x08` 为 `0x39614`、串首 7/137）是崩溃调查时原始崩溃 `.so` 的运行时值，不是重打旧包（294b238）的文件值——文件里的 `.data+0x08`、`.data+0x50` 在新旧两包都是 `0x0`，RELATIVE 的值由加载器按 `.rela.dyn` 的 `r_addend` 写。E3 必须读 `.rela.dyn` 的 `r_addend`，不得读 `.data` 文件值。重打旧包实测：`.data.rel.ro` 内 RELATIVE 168 条、指向 `.rodata` 的 137 条中串首 8 / 串中 129（设计稿 7/130，差 1 系串边界判定差一个空串/边界字节，verdict 一致）；`@.data+0x08` addend `0x3786c` 不在 `.text` 内；`@.data+0x50` addend `0xb748`。新包（d3edac3）：169 条、指向 `.rodata` 的 168 条全部串首，串中 0；`@.data+0x08` `0x2719c` 在 `.text` 内，`@.data+0x50` `0xbba0`。E3 只断言不变量（E3a 串首、E3b 函数指针类落 `.text` / `.bss` 加数须有定义 OBJECT 覆盖、E3c 落有效节内），不硬编码崩溃调查地址。
- **V-REG-1 期望更新（V-4）**：设计稿 §6.1 称旧包“只应在 E3 上失败”，实测旧包（294b238）还 FAIL E6 与 E8——不是用例过期：该批包建于 d2 修法（D-INT-125：`.eh_frame_hdr` fde_count 254 vs 258 FDE）与 d5 修法（D-INT-127：`.data.rel.ro` 首部无自指 RELATIVE）之前，同批旧 bug 所致。期望改为旧包 FAIL E3a + E3b（greeting/permission 落 E3c：坏加数落在节外）+ E6 + E8、新包四项全 PASS，登记在 `fixtures.py`（V_REG_1 的 `old_fail` 与文件头注释），设计稿 §6.1 正文不动。
- **V-REG-2 旧包重打 SHA（V-4）**：AXML 旧包从 `01d9482` 重打，与第三轮原包逐字节一致：275,037 字节，SHA `9dd6a3ac71b26773cac129dd9588edc63cc8893fe6393820b6f154bf3ea9ca59`，落点 `~/workspace/icon-fix/out-native-custom-01d9482.apk`；重打命令与 tiecc 版本登记在 `fixtures.py`（V_REG_2 的 `old_tiecc_commit` / `old_rebuild`）。新包 `out-native-custom.apk`（275,037 字节，SHA `fa1cabf502…`）与 S1 正向对照（280,208 字节，SHA `a22a52d48a…`）不变。
- **参考包口径收窄（V-7）**：设计稿 §9 称 aapt2 参考包（`~/workspace/icon-fix/ref-aapt2-v3.apk`）“全 PASS”，实测失败恰为 6 项 aapt2 惯例，不是包缺陷：A4（`android.jar` 公开 stub 缺隐藏属性 `compileSdkVersion` `0x01010572` / `compileSdkVersionCodename` `0x01010573`）、A6/R3（aapt2 把 label 留作字面量、无 `string/app_name`）、R4（mipmap 在 `res/mipmap-*-v4/` 目录）、Z1（aapt2 的 ZIP 顺序 res/ 在 arsc 之前）、E2（NDK 链 VERNEED / NEEDED `libdl.so`）。套件按此 6 项集严格核对（`fixtures.py` REFERENCE_PACKAGE 的 `known_fail`），集外多一项即过期。D1/Z2 与环境有关（本机现已有 java，D1/Z2 翻为 PASS；无 java 时 D1 TOOL-DIVERGENCE、Z2 FAIL），不计入惯例集。
- **Z1 对齐降级（V-6）**：设计稿 §4.5 称“`.so` / dex ZIP 内 16K 对齐”，实测 vl3-dual 管线只 4 字节对齐 dex（`.so` 4K 对齐）且真机通过；4 字节对齐仍是 FAIL 级硬要求，4K/16K 只记 INFO。另 r34 的 zipalign 无 `-P` 选项、`-p` 只对齐到 4K 不是 16K，故 `zipalign -c 4` 只复核 4 字节部分，16K 无工具等价物、自解析为准。
- **D-INT-130 登记（V-7）**：RELATIVE 加数 bug 补登 D-INT-130（`src/sema/DEVIATIONS.md`，取号前 grep 确认最高号仍为 D-INT-129，无撞号）。机制：`self_linker.cpp` 解析时把加数折进 `target_offset`，`so_writer.cpp:1248` 发射时又加一次 `p.addend`；修法 `ac9c55e`（去掉 `+ p.addend`，2026-12-10）；验证为主机静态复核 + V-L-4 真机 test-log_230 + 本校验器 V-REG-1。
- **缓存键前缀规则（V-6 发现，V-7 落袋）**：`VerifyContext.cache` 是扁平共享命名空间，各检查模块的缓存键须加模块前缀（`elf:` / `axml_` / `dex_` / `arsc_` / `zip_`；elf 的工具结果缓存用 `("tool", argv)` 元组键）。起因：A 检查与 R 检查曾共用无前缀的 `aapt2_resources` 键、所缓存元组形状不同，致假 TOOL-DIVERGENCE；V-7 已改名 `axml_aapt2_resources` / `arsc_aapt2_resources`，规则写进 `td_verify.py`（`VerifyContext.cache` 注释）与 `tools/verifier/README.md`，并由 `tests/verifier/` 的 V-V-4 缓存键审计断言（键无跨模块重名）。
- **V-7 小结**：套件 `tests/verifier/run_tests.py` 7 项全过——V-V-1 回归 36/36（含 V-REG-1 13 对、V-REG-2、参考包 6 项集、两项负对照），V-V-2 双通道一致（V-REG-2 新包 E/A 组 0 TOOL-DIVERGENCE）与人为分歧（篡改 `llvm-readelf -r` 输出 → 1 条 V-CHK-E3 TOOL-DIVERGENCE），V-V-3 三处损坏包一次报出 E3a + A1 + Z2（3/3，Z2 由自解析 `signing block malformed` 捕获），V-V-4 零共用审计与缓存键审计，V-V-5 聚合接入（`("verifier", 7)`）。环境变化：本机现已有 java（OpenJDK 21），d8/apksigner 可跑，D1/Z2 在回归全量审计中由 FAIL 翻为 PASS——`fixtures.py` 的过期规则只对“新增失败”敏感，消失的已知失败不触发过期，36 项仍全过。
