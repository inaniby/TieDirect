# TieDirect 自写链接器设计

> **状态**：用户 2026-12-10 08:58 已批 S4-L-1–S4-L-11 全按推荐 (a)，实施进行中；L-0 探针已完成（结论见附录 C）。
> 分支 `self-linker`（从 main `6c35370` 建；worktree `~/workspace/linker-wt`）。
> 总纲已定、本文不重议：用户 2026-12-10 08:46 点“做自写链接器设计”，设计先行，
> 等设计稿批了再实施。

---

## §0 背景与范围

### §0.1 问题（用户所问，已核实）

用户问：tiecc 编译还要 NDK 吗？核实结论是：APK 构建今天还要 NDK（r27c，随工具走，
用户不用另装）。NDK 用在三处（全是构建时）：

1. 编 `td_runtime.c` → `td_runtime.o`；
2. 最后链 `.so`：NDK clang 作链接驱动（lld），因为要链 bionic、走 Android 链接语义（D-INT-24）；
3. `verify-apk` 验包时用 NDK sysroot 解析未定义符号（找不到 NDK 时这项检查跳过，不记失败）。

不用 NDK 的部分：`.t` → 机器码（tiecc 自己的 AArch64 后端）、DEX 发射（自己的 DEX 后端）、
清单/资源/打包/签名（自己的代码）、控制台构建（宿主交叉 gcc）。aapt2 / apksigner / D8
tiecc 都不调（只在注释里拿 aapt2 输出做交叉核对）。

用户 2026-12-10 08:46 点做自写链接器设计：像 Aster 的 `link-obj` 那样直接写 ELF `.so`，
把链接驱动那一步也收进来，编译器掌控全流程。

### §0.2 目标（一句话）

tiecc 自己写 ELF `.so`，替代 `link_objects()` 里 `cc -shared` 那一步；构建时不再为链接
调 NDK clang。最终链接点是唯一的 `driver.cpp:549`（`linkObjectsToSharedLibrary`）。

### §0.3 范围：替代什么、不替代什么

替代：

- `link_objects()` 内的链接命令（`linker.cpp:580-630` 的 `cc -shared -fPIC … -o libapp.so`），
以及随之而来的临时写盘（`obj<N>.o` 落盘再调链接器）——自写链接器直接读内存态目标文件，
像今天 `driver.cpp:518-519` 传 `objects` 那样，不再经磁盘中转。
- 链接驱动带来的隐式行为：`-llog` / `-landroid` 的探针（`HasLibLog` / `HasLibAndroid`）、
`-Wl,--gc-sections` + `-Wl,-u,<根符号>` 的保根方式、llvm-strip 的剥离——全部由自写链接器
显式实现（见 §6、§7）。

不替代（各有归属，见对应节）：

- `td_runtime.c` 的编译（§7，单独给选项）。
- `verify-apk` 的 NDK sysroot 用法（§8，单独给选项）。
- DEX 发射、清单、资源、打包、签名（不动）。
- 控制台可执行文件构建（宿主交叉 gcc，主机测试用，首轮不动——见 S4-L-N1）。
- D8（迁移设计范围；本稿只动原生链接）。

### §0.4 Aster 的机制（已读回原文，不是凭印象）

Aster 的自写链接器（`~/workspace/projects/Aster/src/aster.cpp`，单文件 44980 行）：

- **命令**：`link-obj`（约 `:44859`，`linkObjects(sources, output, 0x400000, 2, …)`）。
- **合并**：`linkObjects`（约 `:15269`）读每个输入 `.o` 的标准 ELF（`parseObject`，
只认 283/275/277 与 TLS 重定位），合并 `.text` / `.data` / `.rodata` / `.bss` / `.tls`；
`-g` 时 DWARF 各单元拼接、地址重写；`.eh_frame` 的 FDE 逐个重建（CIE 只走一次）。
- **决议**：符号按名进 `definitions` 表；重复定义报错
`duplicate global symbol 'X' across input objects`；未解析的在 `resolveRelocations`
（约 `:13673`）里报错 `undefined function symbol 'X'` / `undefined global variable symbol 'X'`。
- **重定位应用**：`resolveRelocations` 只处理 CALL26（283）、ADR_PREL_PG_HI21（275）、
ADD_ABS_LO12_NC（277），逐条打补丁，带越界与指令形态检查（CALL26 须指着 `BL`、
ADRP 须指着 `ADRP`、delta 须在 ±128MiB 内）。
- **`.so` 形态**：`writeSharedObject`（约 `:13791`）与 `writeSharedObjectDyn`（约 `:14391`）；
每个未定义*函数*得一个 `.plt` stub + `.got.plt` 槽（`R_AARCH64_JUMP_SLOT`，`DT_JMPREL` /
`DT_PLTRELSZ` / `DT_PLTREL` / `DT_PLTGOT`）；每个未定义*对象*得一个 `.got` 槽
（`R_AARCH64_GLOB_DAT`，在 `DT_RELA` 范围内）；每个已定义全局的地址取法得一个 GOT 槽，
由 `R_AARCH64_RELATIVE` 填充（计入 `DT_RELACOUNT`）；SysV `DT_HASH` 与 GNU `DT_GNU_HASH`
两者都发；页大小是参数（默认 4096，`writeElfBytes` 里有 Android 16KB 的论证）。
- **初始化串联**：每个 `.o` 的 `__aster_init` 经 `__aster_init_next` 按命令行链接顺序串联。
- **签名核对**：链接器只按名匹配；防漂移靠 `include`（规范 §1016-1073），与本稿无关。

TieDirect 取的是“Aster 直接写 ELF”这个模型，不是照搬 Aster 的代码：输入是 TieDirect
后端的目标文件（§3），输出是 Android `.so`（§4），决议规则按 TieDirect 的现状（§5）。

---

## §1 现状（已核实）

### §1.1 今天的链接流程（`src/packaging/linker.cpp` 全文已读）

```
driver.cpp:516 AArch64Backend backend(*ir_module, &bindings, diags_);
driver.cpp:517 ObjectFile obj = backend.emit_object(); // 内存态 ELF.o
driver.cpp:518 objects = [obj.bytes] // 唯一输入
driver.cpp:527 link_opts: shared_library=apk, strip, gc_sections,
gc_keep(+ Java_* 转发器), entry_symbol, abi, min_sdk
driver.cpp:549 linkObjectsToSharedLibrary(objects, link_opts, diags_)
linker.cpp:664 shared_library 时必须找到 NDK，否则 PKG-433 硬失败；
API 级 = min_sdk 夹到 [21, 35]；cc = aarch64-linux-android<api>-clang；
strip = llvm-strip
linker.cpp:490 link_objects(objects, config, opts, diags):
- 验机器码：每个输入 elf_machine == 183（AArch64），否则 PKG-431
- 临时目录 tiedirect-link-XXXXXX；写 obj<N>.o 落盘
- 编 runtime：cc -c -fPIC -O2 td_runtime.c -o td_runtime.o（失败 PKG-431）
- 链接：cc [-shared] -fPIC [-Wl,--gc-sections] [-Wl,-u,<根>…]
obj0.o … td_runtime.o [-llog] [-landroid] -o libapp.so / app（失败 PKG-431）
- strip（opts.strip 时）：llvm-strip --strip-unneeded（失败 PKG-431）
- 事后检查：根符号在（缺失 PKG-432）、机器码 183
```

要点：

- 输入只有一个：后端出的内存态目标文件（`driver.cpp:518-519`）。`td_runtime.o`
是链接函数内部现编现加的，不是驱动层传进来的。
- `-llog` / `-landroid` 是探针式附加：`HasLibLog` / `HasLibAndroid` 用
`cc -print-file-name=liblog.so` 问工具链，找得到才加（D-INT-26）。
- GC 根：`-Wl,-u,<sym>`（GNU ld 没有 `--gc-keep`，`-u` 强迫符号为未定义从而保根；
NDK clang 的 lld 同样接受）。根 = `gc_keep` + 入口符号（共享库默认
`ANativeActivity_onCreate`，活动载体为 `Java_<包>_TieDirectActivity_nativeOnActivityCreate`，
控制台为 `main`）；活动载体模式硬编码 `ANativeActivity_onCreate` 会强迫出一个不存在的
未定义符号、触发 V-S10（PKG-454），故入口符号由驱动层按载体给定（D-INT-80）。
- 事后检查（`linker.cpp:640-660`）：链接产物须含根符号（PKG-432）、须为 AArch64 ELF
（PKG-431）。这两项与链接器无关，是产物自检，保留。
- `runtime_c_path` 的发现顺序（LNK-1 选项 (a)，`linker.h`）：环境变量
`TIEDIRECT_RUNTIME_C` → 工作目录下 `src/runtime/td_runtime.c` → 若没有任何 `td_*`
未定义符号则链一个合成空 `.c`；否则 PKG-433。

### §1.2 接线缝 LNK-1（已冻结）

`src/packaging/linker.h` 是权威声明（`src/cli/driver.h` 的旧副本已删，只引用此处）：
`LinkOptions` 字段冻结（`shared_library` / `strip` / `gc_sections` / `gc_keep` /
`abi` / `entry_symbol` / `min_sdk`），`linkObjectsToSharedLibrary(objects, opts, diags)`
是唯一入口。本稿不改接线缝的签名与语义，只换 `link_objects` 的内部实现——驱动层
（`driver.cpp:527-551`）与调用方（测试、e2e）不用改。

### §1.3 已有的 ELF 读码（复用，不是从零开始）

`linker.cpp` 已有一套 ELF64 检查工具（`ParseElfHeader` / `ForEachSection` /
`elf_machine` / `elf_has_symbol` / `elf_undefined_symbols` /
`elf_undefined_strong_symbols` / `elf_defined_symbols` / `elf_needed_libraries` /
`elf_verneed_names`），今天供事后检查与 `verify-apk` 用。自写链接器的输入解析
复用这一套（补 `.rela.*` 读取与符号表全量读取），不另写一套 ELF 解析。

### §1.4 引用但无 DEVIATIONS 条目的两项（见附录 B）

- D-C5（子进程链接器的设计决定，`linker.h:2` 引用“见 DEVIATIONS.md D-C5”）——
`src/sema/DEVIATIONS.md` 全文 grep 为 0 条，不存在。
- D-INT-24（NDK 链接，`driver.cpp:546` / `linker.cpp:554` / `linker.h` 多处引用）——
同样 0 条。实施时补登记（自写链接器即 D-INT-24 的终结，见 §11）。

---

## §2 目标与等价口径

### §2.1 等价口径（待 S4-L-1 拍板，推荐 (a)）

- (a) **行为等价**：新链接器出的 `.so` 在真机上与 NDK 链出的 `.so`
行为一致（加载成功、入口可调、事件分发、DEX 桥接、演示全过），且
`readelf` 对照符合 §2.2 的等价清单。逐字节不等价是可以的。
- (b) **逐字节等价**：与 NDK 链出的 `.so` 逐字节相同。不推荐：build-id、
`.note.android.ident` 的内容、hash 排布都与链接器实现细节绑定，追逐逐字节
等价是把 lld 的内部选择也抄过来，成本高、无真机收益。

### §2.2 等价清单（V-L-2 的判定表，主机对照用）

以 2026-12-10 实测的 NDK 链出 `.so`（bridge2-demo 原生包，
`lib/arm64-v8a/libbridge2demo.so`，188,408 字节）为基准，逐项对照：

| # | 项 | NDK 链出（实测） | 自写链接器须做到 |
|---|---|---|---|
| E-1 | 文件类型 | ELF64 LE，ET_DYN，AArch64，入口 0 | 同 |
| E-2 | 程序头 | 10 个（归档 bridge2 包实测）：PHDR、LOAD R、LOAD R E、LOAD RW、LOAD RW、DYNAMIC、GNU_RELRO、GNU_EH_FRAME、GNU_STACK（RW，size 0）、NOTE | 与当前 NDK 链一致：当前驱动路径新打的包为 8 个（PHDR、LOAD×3、DYNAMIC、GNU_RELRO、GNU_EH_FRAME、NOTE，无 GNU_STACK，.data 与 .bss 合并在同一个 LOAD RW），自写链为 7 个（8 个减 NOTE）。归档包的 10 个源自旧驱动调用形态，非链接器行为差（L-8 V-L-3 实测订正；归档包 readelf 复核仍为 10 个，V-L-3 文档称“归档包亦为 8 个”是错的） |
| E-3 | 段到节映射 | LOAD R：`.note.android.ident.dynsym.gnu.version.gnu.version_r.gnu.hash.dynstr.rela.dyn.rela.plt.rodata.eh_frame_hdr.eh_frame`；LOAD R E：`.text.plt`；LOAD RW：`.data.rel.ro.fini_array.init_array.dynamic.got.got.plt.relro_padding`；LOAD RW：`.data.bss` | 同（节分组同；`.relro_padding` 与 `.data` 的归属同） |
| E-4 | 动态段 | 27 条：NEEDED ×4、FLAGS BIND_NOW、FLAGS_1 NOW、RELA/RELASZ/RELAENT/RELACOUNT、JMPREL/PLTRELSZ/PLTGOT/PLTREL、SYMTAB/SYMENT/STRTAB/STRSZ、GNU_HASH、INIT_ARRAY/INIT_ARRAYSZ、FINI_ARRAY/FINI_ARRAYSZ、VERSYM/VERNEED/VERNEEDNUM | 条目种类同；值按新布局算；**无 DT_SONAME**（实测无，见附录 B） |
| E-5 | NEEDED | `liblog.so`、`libandroid.so`、`libdl.so`、`libc.so`（此顺序） | `liblog` / `libandroid` / `libc` 顺序同；`libdl.so` 默认不记（引用驱动，L-0 ② 证实无任何符号引用；须真机验证 T4，见 §5.4 / 附录 C） |
| E-6 | 重定位 | 209 × RELATIVE、160 × JUMP_SLOT、99 × ABS64、31 × GLOB_DAT（合计 499；`.rela.dyn` 339 条、`.rela.plt` 160 条） | 类型集合同；条数随内容变，但每类须可逐条解释（无一类是“不知道哪来的”） |
| E-7 | 未定义符号 | libandroid 系（`ALooper_*`、`AInputQueue_*`、`AKeyEvent_*`、`AMotionEvent_*`、`ANativeActivity_finish`、`ANativeWindow_*`）、`__android_log_print`（liblog）、libc 系（带 `@LIBC` 版本后缀，如 `__cxa_atexit@LIBC`、`calloc@LIBC`），以及弱未定义 `__td_js_method_count` / `__td_js_methods`（加载时解为 0） | 同（符号集合同；弱未定义保留弱绑定） |
| E-8 | 导出符号 | 入口符号（`ANativeActivity_onCreate` 或活动载体 JNI 入口）+ `Java_*` 转发器 + 全部 `.t` 函数（全局符号） | 同（导出集合须一致；`--gc-sections` 保根后的集合，见 §6） |
| E-9 | `.note.android.ident` | NT_VERSION，内容含 `r27c` 与 build-id | L-0 ④ 倾向可省（首轮不发；须真机验证 T2）——见 §4.4 / 附录 C；若真机不接受则复刻 |
| E-10 | 页对齐 | LOAD 段 `Align 0x1000`（4KB） | 首轮取 16KB（`Align 0x4000`；L-0 ⑤ 倾向，须真机验证 T3）——实测 4KB 不合规（AOSP 检查），见 §4.5 / 附录 C |
| E-11 | `.init_array` / `.fini_array` | 各 16 字节（2 条目）；文件内全零，靠 `R_AARCH64_RELATIVE` 重定位填充（fini 目标 `0x14890` / `0x148a8`，init 目标 `0x2c110` / `0x2c744`） | 条目数同（2 条目）；来源已定（L-0 ③）：fini 全出自 `crtbegin_so.o`（`__on_dlclose` + `__on_dlclose_late`），init 全出自 compiler-rt `aarch64.c.o`（`init_have_lse_atomics` + `__init_cpu_features`）；首轮缺省与否见附录 C（T1，须真机验证） |
| E-12 | `.eh_frame` / `.eh_frame_hdr` | 有；`GNU_EH_FRAME` 程序头指向 `.eh_frame_hdr` | 同（后端 `.eh_frame` 原样搬运 + 重建 `_hdr`） |
| E-13 | `.comment` | 有（合并自输入 `.o`） | 同（原样合并） |
| E-14 | 调试信息 | 实测包无 `.symtab`（已 strip；`.symtab` 有无只由 `--strip` / `--no-strip` 决定，L-0 ⑥；`--release` 对 `.so` 逐字节无影响） | 按 S4-L-8（debug 保留 / 正式版不发；`.symtab` 按 strip 旗标发不发） |

---

## §3 输入目标文件

### §3.1 后端 `emit_object()` 到底产出什么（已读代码核实）

`src/backend-aarch64/aarch64_backend.cpp:136` `emit_object()` → `ObjectFile{bytes, exported_symbols}`，
经 `ElfWriter`（`src/backend-aarch64/elf_writer.h` / `elf_writer.cpp`，自研、无 libelf 依赖）
写成完整 ET_REL AArch64 `.o`。其形态是自写链接器的输入契约：

**节**（按 `emit_object()` 装配顺序）：

| 节 | 内容 | 备注 |
|---|---|---|
| `.text.<符号>` | 每个 IR 函数一个节 | `--gc-sections` 用（见 §6）；入口包装器也在此（`.text.ANativeActivity_onCreate` 或 `.text.<JNI 入口>`） |
| `.data.rel.ro.<类>.vtable` | 类虚表（槽位为函数地址） | 含 ABS64 重定位（见下） |
| `.data.rel.ro.tdinputcbs` | `ANativeActivity` 回调表（`td_on_input_queue_created/destroyed`） | ABS64 重定位 |
| `.rodata.str` | 模块字符串表（UTF-8 + NUL 逐条） | 无重定位 |
| `.data.rel.ro.tdstrtab` | `__td_string_table`（`{data ptr, len}` 数组）+ `__td_string_table_count` | ABS64 重定位指 `.rodata.str` |
| `.data.rel.ro.tdjsmethods` | `__td_js_methods`（32 字节/条）+ `__td_js_method_count` | 只在有 JS 跳板方法时；ABS64 重定位 |
| `.bss.<名>` | 全局变量（SHT_NOBITS，零初始化） | 阶段 1 无 `.data` 全局（IR 表达不了非零常量初值）；静态类字段同此，名 `<类>.<字段>` |
| `.debug_line` / `.debug_info` | DWARF（行号 + 类型） | 含 ABS64 / PREL32 重定位 |
| `.eh_frame` | 展开帧（FDE `initial_location` 为 PREL64） | 链接时须重建 `_hdr`（见 §4.3） |
| `.comment` | 编译器标识 | 原样合并 |

**符号**：每个 IR 函数是全局 FUNC 符号；每个全局是全局 OBJECT 符号；`Java_*`
转发器是全局 FUNC 符号（定义在后端对象内）；`__td_string_table` /
`__td_string_table_count` / `__td_js_methods` / `__td_js_method_count`
是全局 OBJECT 符号（定义在后端对象内）。未定义符号（`section` 为空 →
SHN_UNDEF）：`td_*` runtime 函数（由 `td_runtime.o` 提供，见 §7）、
以及 IR 调用中出现的外部函数名。符号表顺序遵循 ELF 规则（局部在前、
全局在后；`sh_info` 为首个全局的下标；节符号由 `ElfWriter` 自动生成）。

**重定位类型**（`elf_writer.h:26-32`，isel 与后端实际发出的）：

| 编号 | 名称 | 用处 |
|---|---|---|
| 283 | `R_AARCH64_CALL26` | `BL` 调用（isel `:352`） |
| 282 | `R_AARCH64_JUMP26` | `B` 跳转（isel `:362`） |
| 275 + 277 | `R_AARCH64_ADR_PREL_PG_HI21` + `R_AARCH64_ADD_ABS_LO12_NC` | `ADRP` + `ADD` 取地址对（isel `:388-400`，符号或节符号 + addend） |
| 257 | `R_AARCH64_ABS64` | 虚表槽位、DWARF `low_pc`、`.debug_line`、`tdstrtab` / `tdjsmethods` / `tdinputcbs` 表项 |
| 260 | `R_AARCH64_PREL64` | `.eh_frame` FDE `initial_location` |
| 261 | `R_AARCH64_PREL32` | DWARF `.debug_info` 内偏移 |

重定位可指名符号（定义或未定义）或空符号 + 节名（此时目标是该节的节符号，
带 addend）。自写链接器必须全部支持——没有“后端不发的类型可以不管”的余地，
因为 §3.3 的未来输入（预编 `.o` / `.a` 成员）可能用到同一集合之外的类型
（届时报不支持的类型错，不静默）。

### §3.2 链接器解析输入的要求

- 读标准 ELF ET_REL：ELF 头、节头表、`.symtab` + `.strtab`、`.rela.*`、
`.shstrtab`。复用 `linker.cpp` 的 `ParseElfHeader` / `ForEachSection`
与符号读取（需补 `.rela.*` 的全量读取——今天只有检查用的符号读取）。
- 校验：`elf_machine == 183`（AArch64），否则 PKG-431（复用今天 `link_objects`
的检查口径）；节头表、符号表、重定位表越界即 PKG-431，不静默。
- 同一个输入内重名节的处理：后端每个函数自带 `.text.<符号>`，节名唯一；
但预编 `.o` 可能有多个同名节（如两个 `.text`）——按“节名 + 输入序号”
区分，不合并同名节（合并会破坏 `--gc-sections` 的节粒度，见 §6）。

### §3.3 未来输入（与 cxx 引入的交汇点）

cxx 引入设计（修订稿，分支 `cxx-interop`，§6）定：符号来自三类——libc（隐式）、
预编 `.so`（按 S4-X-2 声明）、预编 `.a`/`.o`（仅手头已有时才接，经
`[native] objects` 读入）。自写链接器是承接后两类的部件：

- 预编 `.o`：与后端 `.o` 同一通道（§3.2），直接进链接。
- 预编 `.a`：ar 归档，按需拉成员（成员逐个验机器码，非 arm64 成员即 PKG-431）；
拉成员的规则是标准链接器规则：只拉提供当前未解析符号的成员（与 lld 一致）。
- 预编 `.so`：不参与符号决议与重定位（它是独立的共享库）；链接器只记
`DT_NEEDED`（名取 SONAME、有则用之、无则用文件名；打包文件名须与之一致——
cxx S4-X-2 已定口径），并把它的导出符号当作“已定义”供决议（读它的
`.dynsym`；读不到符号表时该 `.so` 的符号一律视为外部动态导入，不报错——
见 §5.3）。
- 两份设计的交汇点只有一个：`driver.cpp:549` 的 `objects` 向量 +
`LinkOptions` + `DT_NEEDED` 记录。cxx 的实现（I-3/I-4）须以此为准写，
不得另开链接接缝；自写链接器的实现须把 cxx 的输入当作必备输入（§10 的
验证须含 cxx-demo 的三腿——若 cxx 先合入）。

---

## §4 `.so` 写出

### §4.1 布局（按 lld 实测复刻，见 §2.2）

段（按文件顺序）：ELF 头 → 程序头表 → LOAD R（只读数据：`.note.android.ident`
`.dynsym` `.gnu.version` `.gnu.version_r` `.gnu.hash` `.dynstr` `.rela.dyn`
`.rela.plt` `.rodata` `.eh_frame_hdr` `.eh_frame`）→ LOAD R E（`.text` `.plt`）→
LOAD RW（`.data.rel.ro` `.fini_array` `.init_array` `.dynamic` `.got` `.got.plt`
`.relro_padding`）→ LOAD RW（`.data` `.bss`，`.bss` 只占内存）→ 节头表。

程序头：PHDR、LOAD ×4（R / R E / RW / RW）、DYNAMIC、GNU_RELRO（覆盖
`.data.rel.ro` … `.got.plt`）、GNU_EH_FRAME（指向 `.eh_frame_hdr`）、GNU_STACK
（RW，size 0）、NOTE（指向 `.note.android.ident`）。入口地址 0（ET_DYN 无入口）。

节头表保留（调试与 `readelf` 对照用；strip 时按 S4-L-8 处理）。

### §4.2 动态段（27 条，种类与实测一致）

按实测顺序发：NEEDED ×4 → FLAGS BIND_NOW → FLAGS_1 NOW → RELA / RELASZ /
RELAENT / RELACOUNT → JMPREL / PLTRELSZ / PLTGOT / PLTREL → SYMTAB / SYMENT /
STRTAB / STRSZ → GNU_HASH → INIT_ARRAY / INIT_ARRAYSZ → FINI_ARRAY / FINI_ARRAYSZ →
VERSYM / VERNEED / VERNEEDNUM → NULL。**无 DT_SONAME**（实测无；不自造——
APK 内的 `.so` 文件名即加载名，`DT_NEEDED` 指向它时用文件名）。

### §4.3 PLT / GOT / RELA（与 Aster 的 `.so` 写法同源，但按 TieDirect 的输入）

- 每个未定义**函数**：一个 `.plt` stub（`ADRP` + `ADD` + `BR`，典型 16 字节）+
一个 `.got.plt` 槽（`R_AARCH64_JUMP_SLOT`，在 `.rela.plt` 内，`DT_JMPREL` /
`DT_PLTRELSZ` / `DT_PLTREL` / `DT_PLTGOT` 描述）。调用点的 CALL26 重定位
改指 PLT stub（Aster `writeSharedObjectDyn` `:14440` 的做法：`r.symbol =
pltSymbol(r.symbol)`）。
- 每个未定义**对象**（全局/数组）：一个 `.got` 槽（`R_AARCH64_GLOB_DAT`，
在 `.rela.dyn` 内）。
- 每个已定义全局的**地址取法**（ADRP + ADD 指着它）：一个 `.got` 槽，由
`R_AARCH64_RELATIVE` 填充（计入 `DT_RELACOUNT`；RELATIVE 条目排在
`.rela.dyn` 前部——与实测 `RELACOUNT 209` 一致）。
- `.data.rel.ro` 内的 ABS64 重定位（虚表槽位、`tdstrtab` / `tdjsmethods` /
`tdinputcbs` 表项）：指向**具名全局符号**的表项保留符号化
`R_AARCH64_ABS64`（实测 99 条：73 条指 `.text` 内 `td_*` / `td_on_*` 函数、
26 条指 `.bss` 内 `__td_jni_*` 槽位——L-0 ① E-6 已逐条核对，无一指向未定义
符号）；匿名/节内目标（字符串指针、init/fini 条目、`g_td_ui_post_fn`、
emutls 模板指针）用 `R_AARCH64_RELATIVE`；目标是未定义符号 →
`R_AARCH64_GLOB_DAT`。设计稿初版“目标在 `.so` 内 → RELATIVE；实测 99 条
ABS64 即 GLOB_DAT 的形态”已由 L-0 ① E-6 订正（见附录 C 订正 D4/D7）。
- `.eh_frame`：FDE 的 `initial_location`（PREL64）按新布局重算；`.eh_frame_hdr`
按 `.eh_frame` 重建（二进制搜索表）；`GNU_EH_FRAME` 指向它。
- `.init_array` / `.fini_array`：条目来源见 L-0 ③；文件内写 0，靠
`R_AARCH64_RELATIVE` 填充（与实测一致）。

### §4.4 `.note.android.ident`（探针定，S4-L-9）

实测 `.note.android.ident` 是 `NT_VERSION` 类型，内容含 NDK 版本（`r27c`）
与 build-id。Android 加载器用它判断 `.so` 的目标 API（影响兼容行为）。
自写链接器有两个选择：(a) 不发（加载器回落到应用的 targetSdk——须在真机上
证明行为一致）；(b) 发一个内容等价的 note（API 级取 minSdk，build-id 取
链接产物 hash 的前 N 字节——须证明加载器接受）。首轮不预设立场，L-0 ④
探针定（见 §10.1）。

**L-0 ④ 结论（2026-12-10，见附录 C）**：note 来自 `crtbegin_so.o` 输入件
（与成品逐字节相同），不是 lld 生成的；不带 note、不带 fini 的 `.so` 是 NDK
自身链接路径的合法输出形态（`-nostartfiles` 重链，9 程序头、25 动态项）。
倾向**首轮不发 note**（须真机验证 T2：无 note 的包加载并跑演示；并观察
加载器是否用 note 的 sdk 字段做兼容分支）。若真机不接受，回退到 (b) 复刻。

### §4.5 页对齐与 16KB（探针定）

实测 NDK 链出的 `.so` 的 LOAD 段 `Align 0x1000`（4KB），且在用户的 NX789J
（Android 16、SDK 36）上加载正常。Aster 的 `linkObjects` 把页大小当参数
（默认 4096，`writeElfBytes` 里有 Android 16KB 的论证）。自写链接器首轮
按实测取 4KB 对齐（与 lld 的行为一致）；16KB 页设备的加载要求（段偏移与
`p_align` 的关系）列为 L-0 ⑤ 探针：同一份 `.so` 在 16KB 页设备上的加载
行为须有结论，不能只凭“4KB 能跑”就定。

**L-0 ⑤ 结论（2026-12-10，见附录 C）**：实测 LOAD Align 全为 `0x1000`，
按 AOSP 官方检查（`developer.android.com/guide/practices/page-sizes`，
2026-12-10 抓取）**不合规**（`p_align < 0x4000` 即须重建）；RELRO 合规
（末地址 `0x30000`，`% 0x4000 == 0`，且等于所在 LOAD RW 段末地址）。
倾向**首轮取 16KB 对齐**（`Align 0x4000`，`p_offset` 与 `p_vaddr` 按
16KB 对齐，RELRO 末地址保持 16KB 对齐——当前 `.relro_padding` 机制已满足
后者），理由：bridge2-demo 的 targetSdk 已是 35，AOSP 的 Play 合规线已覆盖；
16KB 对齐的 `.so` 在 4KB 页设备上同样可加载（对齐要求是“至少”），反之不成立。
须真机验证 T3（NX789J 上加载与演示全过；16KB 页设备的最终验证须 16KB
模拟器或真机）。附带：`--page-size 16384` 在当前 tiecc 二进制中不生效
（3 次构建逐字节相同，根因未定位，见附录 C U1），且该旗标只管 ZIP 条目对齐、
不管 ELF 对齐——实施时不要依赖它做 16KB ELF 对齐。

### §4.6 GNU hash（只发 GNU，不发 SysV）

实测动态段只有 `GNU_HASH`，无 `DT_HASH`。Aster 发两者。自写链接器与 lld
一致：只发 GNU hash（布隆过滤器 + 桶 + 链，标准算法）。不发 `DT_HASH`
（多余，且与“按 lld 实测复刻”的口径一致）。

### §4.7 VERNEED（探针定，S4-L-9）

实测 `.gnu.version` / `.gnu.version_r` 存在，`VERNEEDNUM 1`（libc.so，
版本名 `LIBC`；未定义符号带 `@LIBC` 后缀）。bionic 没有 glibc 的符号版本
机制（`apk_verify.cpp:1504` 的注释），但 lld 仍为 NDK 的版本化 libc 符号
发 VERNEED。自写链接器是否发 VERNEED、发哪些版本名，列为 L-0 ④ 探针
（与 note 同一探针：加载器是否接受无 VERNEED 的 `.so`；若不接受，
则按 NDK stub 的版本信息复刻）。

**L-0 ④ 结论（2026-12-10，见附录 C）**：倾向**首轮不发 VERNEED**（须真机
验证 T2）：bionic 忽略符号版本，VERNEED 对加载无功能影响；省掉须连带省
`VERSYM` / `VERNEED` / `VERNEEDNUM` 三条动态项（或把 52 个 versym 项重写为
1）。若真机不接受，回退到按 NDK stub 复刻。

---

## §5 符号决议

### §5.1 决议表（与 Aster 同规则，按 TieDirect 的输入）

- 全局定义表：`符号名 → (输入序号，节，节内偏移，大小，类型）`。
同一符号两个强定义即报错（`duplicate global symbol 'X' across input objects`——
与 Aster 同文；TieDirect 诊断码按 PKG-43x 号段顺延，实施时定号，不复用
Aster 的文案以外的东西）。
- 弱定义 vs 强定义：弱定义不覆盖强定义；两个弱定义取第一个（与 lld 一致）。
- 未定义符号的三种去向（见 §5.2 / §5.3）。

### §5.2 未解析符号 → 动态导入（`.so` 形态的默认去向）

`.so` 形态下，未解析的强未定义符号不报错，改走动态导入（§4.3 的 PLT/GOT），
并记入提供它的 `DT_NEEDED` 库。决议顺序：

1. 本 `.so` 内的定义；
2. 预编 `.so`（cxx）的 `.dynsym`（若该 `.so` 有符号表）；
3. 系统库符号清单（§8 的清单；命中哪个库就记哪个库的 `DT_NEEDED`）；
4. 以上皆无 → 构建错，点名缺失符号（与今天 lld 报错的形态一致：
`undefined reference to 'X'` 风格，诊断码 PKG-43x）。

弱未定义符号（`STB_WEAK`，如 `__td_js_method_count` / `__td_js_methods`）
加载时解为 0，不报错、不记 `DT_NEEDED`（与 `apk_verify.cpp` 的 V-S10
口径一致：弱未定义不拦 dlopen）。

### §5.3 预编 `.so` 的符号（cxx 的交汇）

预编 `.so` 的导出符号（`.dynsym`）参与决议；若该 `.so` 被 strip 到无
`.dynsym`（只有 `.symtab` 或两者皆无），则它的符号一律视为“外部动态导入”，
不参与决议、不报错——调用它的符号走 §5.2 的动态导入，`DT_NEEDED` 照记。
（strip 掉的 `.so` 的符号是读不出来的，猜不得。）

### §5.4 `DT_NEEDED` 集的决定规则（实测四条，各有依据）

| 库 | 依据（须在 L-0 探针里逐条证实） |
|---|---|
| `libc.so` | runtime 与后端对象引用的 libc 函数（`calloc` / `free` / `fopen` / `pthread_*` / `clock_gettime` / `eventfd` / `__cxa_atexit` 等）；恒记 |
| `liblog.so` | `__android_log_print`（`td_runtime.c` 调日志）；`td_*` 未定义符号里出现即记，否则不记（今天 lld 的 `-llog` 是探针式附加，见 §1.1） |
| `libandroid.so` | `ALooper_*` / `AInputQueue_*` / `ANativeWindow_*` / `ANativeActivity_finish`（runtime 的输入泵与窗口操作）；出现即记（D-INT-26 的 `-landroid` 同款） |
| `libdl.so` | 实测有，但 `td_runtime.c` 与后端对象里没有任何 `dlopen` / `dlsym` 引用——L-0 ② 已证实它是 NDK 链接驱动默认带的（仅 `td_runtime.o` 重链亦复现）。自写链接器改为**引用驱动**（有 `dlopen` 系引用才记），默认不记——须真机验证 T4（去掉 `libdl.so` 的包加载与演示全过） |

### §5.5 入口符号与事后检查（保留）

入口符号（`ANativeActivity_onCreate` 或活动载体 JNI 入口）须在链接产物中
存在，否则 PKG-432（保留今天 `linker.cpp:640-660` 的事后检查）。`Java_*`
转发器由 `gc_keep` 保根（见 §6），不另设入口。

### §5.6 可见性与抢占规则（L-8，用户 2026-12-10 17:35 批：按标准 ELF 语义修）

根因：可见性（`st_other` 低 2 位，`elf_reader.cpp:217` 已解析出）在整个链路
从未被读取——决议层和写出层都丢了它，所有符号一律按“可抢占的 GLOBAL
DEFAULT”处理。后果见附录 C.6 ④：6 个 HIDDEN 定义以 GLOBAL 进 `.dynsym`，
且 ADRP 走 GOT 槽、配对 LDST 直打符号地址，拼出的地址是垃圾
（`__init_cpu_features` 实测：`adrp x8,0x26000 + ldr x8,[x8,#2216]` →
`0x268a8`，既非符号地址 `0x2e8a8` 也非 GOT 槽）。

规则（与 GNU ld、NDK ld.lld 一致；`preemptible = bind != LOCAL &&
visibility == DEFAULT`，GNU_UNIQUE 视同可抢占；PROTECTED 按规范不可抢占，
重定位按 HIDDEN 处理，`.dynsym` 里保留但 `st_other` 写 3）：

| 情形 | 决议与写出 |
|---|---|
| 已定义 non-preemptible（HIDDEN/INTERNAL/PROTECTED） | 本地解析：ADRP（275）与 ADD（277）/LDST* 下半直接按最终布局算地址，不走 GOT；CALL26/JUMP26 直接调用，不建 PLT stub、无 JUMP_SLOT；ABS64 改 `R_AARCH64_RELATIVE`（无 `.dynsym` 项可指）；不进 `.dynsym`，`.symtab` 里降为 LOCAL（`st_other` 保留可见性，HIDDEN 写 2） |
| 已定义 preemptible（DEFAULT GLOBAL/WEAK） | 原样：ADRP+ADD 走 GOT（§4.3）；CALL26/JUMP26 建 PLT stub；ABS64 保持符号式（`.init_array`/`.fini_array` 例外，仍 RELATIVE）；进 `.dynsym`，bind 取自决议结果（WEAK 定义保持 WEAK，不提级） |
| ADRP+LDST 对 preemptible 指名目标 | 不可链接：报 PKG-437（fail-closed；两家链接器都拒链——加载时会读 GOT 槽地址而非符号地址）。LDST* 单独对 preemptible 指名目标同样 PKG-437（import 的已有） |
| 311/312 GOT 对 | 不变：始终走 GOT 槽 |
| 未定义符号 | 不变：按 §5.2 走动态导入（弱未定义保持 WEAK、无提供方库） |

当前输入中的分布（已核实）：6 个 HIDDEN 定义——`__aarch64_cpu_features`、
`__aarch64_have_lse_atomics`、`__init_cpu_features`、`__init_cpu_features_resolver`
（`aarch64.c.o`）、`__aarch64_ldadd4_relax`（`outline_atomic_ldadd4_1.S.o`）、
`__emutls_unregister_key`（`emutls.c.o`）；PROTECTED/INTERNAL 均为 0。
`td_runtime.o` 的 1426 条 ADRP 全指节符号；指名 HIDDEN 的 ADRP 共 8 条
（`aarch64.c.o` 7 条 + `ldadd4_1.S.o` 1 条）；指名 DEFAULT 的 ADRP 为 0，
1229 条 ADD（277）全指节符号——ADRP+ADD 对 DEFAULT 指名目标的形态在真实
输入中未出现，§4.3 现行走 GOT 的做法本次不作结论，记为待核实。

附带修：`__emutls_get_address` 输入为 WEAK DEFAULT，旧写出层一律 `bind=1`
把它提级为 GLOBAL；修后 `.dynsym` 里保持 WEAK。

附带修（V-L-1 (c)）：`.note.GNU-stack`（编译器在每个 `.o` 里发的空标记，
lld 丢弃）——合并层早已跳过（`self_linker.cpp`），L-8 起写出层
`skip_sec` 也显式丢弃，任何路径都进不了产物；§29 (g) 断言真实链接产物
不含该节。

---

## §6 GC 与保根

### §6.1 为什么需要 GC（现状）

今天的链接行带 `-Wl,--gc-sections`：后端把每个 IR 函数发到独立的
`.text.<符号>` 节（`aarch64_backend.h:1-3` 的第 3 条），链接器据此丢掉
未被引用的节（死代码、未用到的虚表、未用到的字符串）。没有 GC，
`.so` 会变大（全部 `.t` 函数与全部虚表都进包），且 `--gc-sections`
关掉后 `Java_*` 转发器与入口符号的保根逻辑（`-u`）也失去意义。

### §6.2 等价实现（待 S4-L-6 拍板，推荐 (a)）

- (a) **实现段 GC（mark/sweep）**：以根集合为起点（入口符号 +
`gc_keep` 的全部符号 + `.init_array` / `.fini_array` 指向的符号 +
导出符号），沿重定位边遍历可达节；不可达的节不写入产物。输入节粒度
已经是现成的（每个函数一节、每个虚表一节、每个全局一节），mark/sweep
是标准算法，工作量在“遍历”不在“发明”。
- (b) **不做 GC**：全部节都进包。正确性不受影响（多余代码只是占体积），
但 `.so` 体积回升、且与今天的产物行为在“包大小”上不等价；`--gc-sections`
的用户选项变成空操作，须在文档里明说。
- (c) **只保根、不 GC**：根符号强制保留，其余节全留。等价于 (b) 加一个
“根一定在”的保证，没有中间收益，不推荐。

### §6.3 保根规则（与今天的 `-u` 等价）

根集合 = 入口符号 + `gc_keep`（含全部 `Java_*` 转发器，驱动层已按
`obj.exported_symbols` 收集，`driver.cpp:534-538`）+ `.init_array` /
`.fini_array` 的目标 + 全部导出的全局符号（GLOBAL / WEAK + DEFAULT
可见性的已定义符号，即进入 `.dynsym` 的定义；
`ResolvedSymbol::preemptible()`）。`.eh_frame` 不产生根：FDE 跟随
函数——函数活则其 FDE 留，函数死则其 FDE 随之丢掉（丢 FDE 时重写
后续 FDE 的 CIE_pointer 与 patch 偏移，见 `gc.cpp` §4；CIE_pointer
以字段自身地址即记录首 +4 为基准）。HIDDEN / INTERNAL / PROTECTED
定义与 STB_LOCAL 符号不是根，随其节一起被扫。根符号缺失（定义不
存在）即构建错（与今天 `-u` 强迫未定义符号的语义一致：根必须存在，
缺了就是错，不静默）。

订正（2026-12-10，L-8）：本节旧表述“.eh_frame 覆盖的函数为根”是
错的，已被 NDK ld.lld 受控实验推翻（`-ffunction-sections`，
`-O0`）：死的导出 GLOBAL（有 FDE、无 FDE 皆保留）、死的 HIDDEN
GLOBAL（有 FDE）与死的 static（`used`，有 FDE）连 FDE 一起丢掉。
导出本身即保根，与 `.eh_frame` 无关。旧规则下 L-4 测试钉住的
“14 节 → 9 节、.eh_frame 70 → 45 字节”是错的期望：`dead_fn` /
`dead_helper` / `dead2` 皆 GLOBAL / DEFAULT，按新规则保留，仅
`.rodata.dead_str` 与 `.data.rel.ro.dead_tab` 被扫（14 节 → 12 节，
`.eh_frame` 保持 70 字节、2 个 FDE；imports `{ext_fn, dead_ext}`，
needed `{liblog.so, libc.so}`）。

---

## §7 `td_runtime.c` 的去处

### §7.1 现状（已核实）

`src/runtime/td_runtime.c`，7941 行，`td_` 出现 2521 次。头文件：
`errno.h`、`pthread.h`、`stdarg.h`、`stdio.h`、`stdlib.h`、`string.h`、
`sys/eventfd.h`、`time.h`、`unistd.h`、`android/log.h`。它用
`ALooper` / `AInputQueue` / `ANativeWindow`（libandroid）、
`__android_log_print`（liblog）、libc（`calloc` / `free` / `fopen` /
`pthread_*` / `clock_gettime` / `eventfd` / `__errno` / `__cxa_atexit` 等）。
它把 `ALooper_*` / `AInputQueue_*` 写了 `__attribute__((weak))`
（`:96-119`），但 `:57–60` 的 NDK 头文件先强声明，产物中 22 个符号为
强 UND——旧 API 级容忍在构建产物层面不存在（L-0 ⑦：所幸 22 个符号自
API 21 起即存在，无实际缺口）。无 `__thread` 拼写，但有 4 处等价的 C11
`static _Thread_local`（`:276` `g_last_jni_error`、`:284` `g_td_env`、`:1631`
`g_td_env_attached`、`:6077` `g_td_thread_home`），是 emutls 的唯一来源
（L-0 ⑧）。无 `constructor` 属性、无 `.init_array` / `.fini_array` 引用。

### §7.2 选项（待 S4-L-4 拍板，推荐 (b) 首轮 + (a) 远期）

- (a) **改写成 `.t`**：runtime 逻辑用 TieDirect 语言重写，走后端出目标文件。
利：全流程零 clang、零预编二进制件；弊：7941 行 C，含 JNI、ALooper 回调、
pthread、eventfd、弱符号声明、可变参数（`stdarg.h`）等，`.t` 今天未必有
等价表达（弱符号、回调指针、系统调用、宏）；是四个选项里工作量最大的，
且改写期间 runtime 行为须逐项回归。列为远期方向，首轮不做。
- (b) **随编译器附预编好的 `td_runtime.o`**：tiecc 发布时带一份
预编的 `td_runtime.o`（arm64-v8a；API 级矩阵见下），构建时直接链，不编。
利：构建时零 clang、零 NDK；runtime 机器码与今天完全一致（同一份源码、
同一套编译参数，只是在 tiecc 发布时编一次，不是在用户构建时编）；改动面
最小（`link_objects` 里“编 runtime”那一步换成“取预编文件”）。
弊：tiecc 发布件里多一个二进制件；runtime 改动时须在 tiecc 自己的构建
流程里重编（用户侧不编）；API 级矩阵须定（见 §7.3）。
- (c) **首轮仍调 clang 只编这一个文件**：链接驱动换成自写，`td_runtime.c`
仍用 NDK clang 编。利：零 runtime 改动；弊：NDK 仍是构建依赖，“编译器
掌控全流程”的目的打对折——用户构建仍要 NDK 在场。只能当过渡，须明说代价，
不能当作终态。
- (d) **tiecc 自己出 runtime 的目标文件**：runtime 实现为 tiecc 内嵌的
IR 构造代码（C++ 里直接构造 IR / 机器码），不经过 `.t` 源码也不经过 clang。
利：零外部件、零预编二进制；弊：7941 行 C 用手写 IR 构造重写，作者体验
比 (a) 更差（没有源码形态、没有类型检查、没有调试信息），本质上是 (a)
的劣化版；除非 (a) 被证明不可行（某些构造 `.t` 表达不了），否则不选。

### §7.3 选项 (b) 的细节（选 (b) 时才需定）

- **API 级矩阵**：`td_runtime.o` 编译时用的 API 级只影响它引用的符号。
runtime 引用的 libc / libandroid / liblog 符号须在目标 API 级存在；
弱声明的 `ALooper_*` / `AInputQueue_*` 本来就是为旧 API 级容忍缺失而设——
但 L-0 ⑦ 已证实该弱声明在产物层面失效（见 §7.1），所幸 22 个符号自
API 21 起即存在。**L-0 ⑦ 结论（2026-12-10，见附录 C）：一份 `td_runtime.o`
（API 26 编译）覆盖全部 API 级 21…35**——63 个外部 UND 符号（libc 40、
liblog 1、libandroid 22）在每一级 stub 中全部可归属，无剩余；无需按 API 级分档。
- **存放与查找**：预编 `.o` 随 tiecc 发布（与 tiecc 二进制同目录或
`tools/` 下）；查找顺序：显式路径（环境变量或配置）→ tiecc 安装目录 →
找不到即 PKG-433（与今天 `runtime_c_path` 找不到的口径一致）。
- **版本管理**：`td_runtime.o` 与 tiecc 版本绑定（同一次发布）；`tiecc --version`
的 hash 须覆盖它（或另记 hash，实施时定）；runtime 源码改动 → tiecc
构建流程重编 → 随新版发布。用户侧永远不编它。
- **回退**：(b) 被探针证伪时（例如 API 级矩阵分档太多），回退到 (c) 过渡，
不阻塞自写链接器本身（链接器与 runtime 来源解耦——见 §11 的 L-5）。

---

## §8 `verify-apk` 的 NDK sysroot 依赖

### §8.1 现状（已核实，`src/packaging/apk_verify.cpp:2108-2141`）

V-S10（D-INT-58）：每个 `.so` 的强未定义符号须能在本 `.so`、APK 内同名
`DT_NEEDED` `.so`、或 NDK sysroot 的 `DT_NEEDED` 库里解析到；否则真机
dlopen 失败。NDK sysroot 的库符号按需懒加载（同一库名取全部 API 级别
stub 的并集——API 级别差异是另一类检查，此处只断言符号存在）。NDK 未找到时
跳过（不记失败）；某 `DT_NEEDED` 库在 sysroot 与 APK 内都找不到时，该
`.so` 跳过并注明。

### §8.2 选项（待 S4-L-5 拍板，推荐 (a)）

- (a) **随编译器附一份 libc 符号清单**：tiecc 构建时从 NDK stub
`.so` 读出各系统库（`libc.so` / `liblog.so` / `libandroid.so` /
`libdl.so`）的导出符号，存成数据文件随 tiecc 发布；`verify-apk` 与自写
链接器共用同一份清单（链接器用它定 §5.2 的决议去向，验包用它断言符号存在）。
利：构建与验包都不用 NDK；清单与 tiecc 版本绑定（与 §7.3 的 `.o` 同款管理）；
弊：多一个随发布的数据文件；NDK 升级时须重生成（tiecc 构建流程的事）。
- (b) **继续用 NDK sysroot，但降级为可选**：即现状（找不到就跳过）。利：零改动；
弊：自写链接器省了链接驱动，验包却仍要 NDK 才完整——“编译器掌控全流程”
在验包环节打对折；且用户侧无 NDK 时 V-S10 永远跳过，等于没验。
- (c) **取消 sysroot 检查，靠链接器自证**：链接器在链接时已逐个决议每个未定义
符号的去向（§5.2），验包只须核对“`.so` 的未定义符号集合 ⊆ 链接器记录的
已决议集合”（链接时把决议记录写进构建产物元数据，或验包时重算决议）。
利：彻底不要 sysroot；弊：验包与链接的耦合变紧（验一个别人给的 APK 时
没有链接记录可查——须保留“无记录时跳过”的分支，与 (b) 的跳过同款）。

---

## §9 与 cxx 引入、图标修法的关系与合入顺序

### §9.1 交汇点（只有一个）

三份设计在 `driver.cpp:549` 交汇：`linkObjectsToSharedLibrary(objects, opts, diags)`。

- **图标修法**（分支 `fix-launcher-icon`，实施中）：改 `packaging.cpp`（res/ 与
`resources.arsc` 条目）与清单发射；不碰 `linker.cpp` / `linker.h` /
`driver.cpp` 的链接段。唯一共用文件是 `packaging.cpp`（图标加资源条目，
自写链接器不碰打包段——除非 cxx 的第二 lib 条目也在 `packaging.cpp`，
见下）。rebase 成本小。
- **cxx 引入**（分支 `cxx-interop`，设计已修订，待批）：改 `driver.cpp:549`
的收集点（`objects` 向量多进预编 `.o` / `.a` 成员）与 `packaging.cpp`
（预编 `.so` 的第二 lib 条目 + `DT_NEEDED` 记录）。自写链接器是 cxx
的承接部件（§3.3）：cxx 的 I-3（链接 `.a` / `.o`）与 I-4（`DT_NEEDED`）
须以自写链接器的接口为准写，不得另开链接接缝。
- **自写链接器**：只换 `link_objects` 的内部实现（`linker.cpp`）与
`td_runtime.c` 的来源（§7）、`verify-apk` 的符号清单（§8）；接线缝
`LinkOptions` 与 `driver.cpp:549` 不动。

### §9.2 合入顺序（待 S4-L-11 拍板，推荐 (a)）

- (a) **图标 → cxx → 自写链接器**：按“已设计好的先走、最大的最后走”。
cxx 已设计完（待批），自写链接器最大；自写链接器的规约（本稿 §3.3 / §5）
已把 cxx 的输入当作必备输入，cxx 先合入不产生返工——自写链接器实现时
以 cxx 合入后的 `objects` 向量与 `DT_NEEDED` 记录为输入契约。
- (b) **图标 → 自写链接器 → cxx**：cxx 的实现直接以自写链接器为目标，
不用先按子进程链接器写一遍、再随自写链接器重验；代价是 cxx 的实施要等
自写链接器做完（最大的件先走，cxx 延后）。
- (c) **自写链接器与 cxx 并行**：两分支并行实施，在 `driver.cpp:549` 会合；
合入时逐批、逐批跑全量。代价是会合时要同时处理两份改动（`linker.cpp` 与
`driver.cpp` 的收集点），rebase 成本最大。

---

## §10 验证口径

### §10.1 L-0 探针先行（实施前必须先跑，结论进设计稿附录）

| # | 探针 | 方法 | 要回答的问题 |
|---|---|---|---|
| ① | 地面实况 `.so` 全量 dump | 对 bridge2-demo 两载体包与 webview-demo 两包：`readelf -h -l -d -s -r -n` + `objdump -d` 抽查 | 等价清单 §2.2 的每一项是否都有实测依据；有无本稿未列的段/条目 |
| ② | `DT_NEEDED` 逐条溯源 | `readelf --dyn-syms` 列全部 UND 符号，按符号归属到 `libc.so` / `liblog.so` / `libandroid.so` / `libdl.so`；`libdl.so` 须有结论（无引用则确认为驱动默认） | §5.4 的四条依据是否成立；`libdl.so` 去留 |
| ③ | `.init_array` / `.fini_array` 溯源 | 链接时加 `-Wl,-y,<符号>` / `--trace-symbol` 追踪两条目的来源输入；或逐个去掉输入（`td_runtime.o` / 后端 `.o`）重链，看条目是否消失 | 两条目来自哪个输入；自写链接器缺省时真机是否仍正常（`__cxa_atexit` 的注册谁做） |
| ④ | note 与 VERNEED 可省性 | 手工改一个 NDK 链出的 `.so`：抹掉 `.note.android.ident` / `.gnu.version_r`（或用 `ld -shared` 不带 note 的形态重链），真机加载并跑演示 | 加载器是否接受无 note / 无 VERNEED 的 `.so`；S4-L-9 的答案 |
| ⑤ | 页对齐 | 同一份 `.so`（4KB 对齐）与一份 16KB 对齐的重链版，在 NX789J（Android 16）上加载对比；并查 Android 16KB 页规则的适用口径 | §4.5 的答案：首轮取 4KB 还是 16KB |
| ⑥ | `.symtab` 有无与构建旗标 | 同一演示分别以 debug / `--release` / `--strip` 构建，`readelf -S` 查 `.symtab` 有无 | S4-L-8 的事实依据：strip 是构建旗标控制还是链接器默认行为 |
| ⑦ | `td_runtime.o` 的 UND × API 级 | 编一份 `td_runtime.o`（现行流程），`readelf --dyn-syms` 列 UND，逐个查 NDK 各 API 级 stub（21…35） | §7.3 的答案：一份 `.o` 覆盖全部 API 级，还是按 API 级分档 |
| ⑧ | `__emutls_get_address` 的来源 | `td_runtime.o` 与后端 `.o` 分别查 UND / 引用：谁引用了 `__emutls_get_address`（或谁拉进了 compiler-rt emutls） | 自写链接器是否须处理 emutls；若须，处理方式（随 runtime 附带 / 链接器合成） |

### §10.2 验证项 V-L-1–V-L-5（待 S4-L-10 拍板，推荐 (a)）

- **V-L-1 主机对照**：同一演示分别用 NDK 链接与自写链接器构建，`readelf -a`
对照 §2.2 等价清单逐项过；差异项须逐条解释（归入“等价清单允许的差异”
或“须修的偏差”）。负对照：输入 `.o` 损坏 / 非 AArch64 / 缺符号 /
重复定义时，自写链接器须报 PKG-431 / 缺符号错 / 重复定义错（各至少一组）。
- **V-L-2 主机负对照**：旧的子进程链接产物（NDK 链出的 `.so`）在新检查下
须仍通过等价清单（新检查不得把旧产物判为不合格——除非该项本就是新口径，
此时须明说）；新链接器对 §2.2 的每一项都有断言覆盖。
- **V-L-3 双链对照**：全部现有演示（webview / bridge / bridge2 / taskgroup /
coro / d75 / notify / ttsstop / code-a / greeting / overlay / permission / tts）
各打两份（NDK 链 + 自写链），`readelf` 对照过后逐个上真机跑原验证项，
行为一致（同一份测试说明、同一判据）。
- **V-L-4 真机回归**：V-L-3 的自写链包在真机上跑过各演示的原验证项
（缎带点按、桥等待、任务组、TTS、通知等），屏幕与 log 均与 NDK 链包一致。
- **V-L-5 回归抽查**：全量套件（`tests/run_all.py`）在新链接器下全绿；
`tiecc verify-apk` 对新链接器出的包 PASS；`apksigner verify` v2/v3 为 true。

判定标准：V-L-1–V-L-5 全过才算验证过；其中 V-L-3 / V-L-4 是真机门禁，
主机对照不能替代。

---

## §11 工作分解

| # | 项 | 内容 | 依赖 |
|---|---|---|---|
| L-0 | 探针 | §10.1 的 ①–⑧，结论写进本稿附录（实施前必须先跑） | 无 |
| L-1 | ELF 输入解析 | 复用 `linker.cpp` 的 ELF 读码，补 `.rela.*` 全量读取与符号表全量读取；输入校验（机器码 183、越界 fail-closed）+ 正负对照 | L-0 |
| L-2 | 符号决议与重定位 | 定义表、重复定义报错、弱符号规则；七种重定位应用（CALL26/JUMP26/ADRP+ADD/ABS64/PREL64/PREL32 + 节符号）；未解析符号的动态导入决议（§5.2）+ 缺符号报错 | L-1 |
| L-3 | `.so` 写出 | 段布局、程序头、动态段（27 条）、PLT/GOT、RELA、GNU hash、RELRO、`.eh_frame_hdr`、note/VERNEED（按 S4-L-9）、INIT/FINI_ARRAY（按 L-0 ③） | L-2 |
| L-4 | GC 与保根 | mark/sweep（按 S4-L-6）、根集合（§6.3）、PKG-432 事后检查保留 | L-2 |
| L-5 | `td_runtime.c` 去处 | 按 S4-L-4：(b) 预编 `.o` 的存放/查找/版本管理 + API 级矩阵（L-0 ⑦）；(a) 改写成 `.t` 列为后续，不进首轮分解。**已实施（2026-12-10）**：预编 `td_runtime.o`（NDK API 26，SHA-256 见 `src/runtime/PREBUILT.md`）+ `libtd_rt_builtins.a` 随 tiecc 附带；查找 `TIEDIRECT_RUNTIME_O` → `TIEDIRECT_RUNTIME_DIR` → 可执行文件旁 → CWD，SHA-256 不符报 PKG-433；6 种新增重定位（278/285/286/299/311/312）已覆盖，真实链接 packaging 429/429。 | L-0 |
| L-6 | `verify-apk` 符号清单 | 按 S4-L-5：(a) 清单生成（tiecc 构建时从 NDK stub 读）+ 链接器与验包共用；(c) 的自证分支（若选）。**已实施（2026-12-10）**：清单 `src/runtime/system_symbols.txt`（NDK r27c stub `.dynsym`，API 21–35 并集，1803 行：libc 1434 / liblog 18 / libandroid 339 / libdl 12，无跨库重叠；生成器 `tools/gen_system_symbols.py`，SHA-256 见 `src/runtime/PREBUILT.md`）随 tiecc 附带；加载 `TIEDIRECT_SYSTEM_SYMBOLS` → `TIEDIRECT_RUNTIME_DIR` → 可执行文件旁 → CWD，缺失/读不出/SHA-256 不符/格式错报 PKG-438；V-S10 改查清单（逐 DT_NEEDED 库），NDK sysroot 旧走法与“找不到跳过”已去掉；链接器与验包共用同一份清单（§30：加载的 provider 直接插进 `LinkInput.sys_syms`）；packaging 459/459。 | L-2 |
| L-7 | 驱动接缝切换 | `link_objects` 内部换成自写链接器；`LinkOptions` 与 `driver.cpp:549` 不动；控制台构建仍走老路（S4-L-N1）；诊断码 PKG-43x 顺延。**已实施（2026-12-10）**：APK `.so` 默认走自写链接器（预编 `.o` 或无运行时时；显式 `TIEDIRECT_RUNTIME_C` 逃生口与控制台仍走 NDK 驱动，NDK 发现只在逃生口上运行）；归档查找 `TIEDIRECT_RT_BUILTINS_A` → `TIEDIRECT_RUNTIME_DIR` → 可执行文件旁 → CWD，SHA-256 不符/缺失报 PKG-433；packaging 496/496。驱动级验证（NDK 藏起）：问候演示 build-apk 成功，APK 149,561 字节（`.so` 138,536 字节，SHA-256 `eb781c32…`），链接 0.075 秒（NDK 驱动对照 5.3 秒），verify-apk 通过；产物指纹 ET_DYN/AArch64、NEEDED `[liblog, libandroid, libc]`（引用驱动，无 libdl）、BIND_NOW、无 VERNEED、无 note、LOAD 16KB 对齐、245 个 FDE、`.eh_frame` + `.eh_frame_hdr` 齐全。实施中修掉两个驱动级才暴露的问题：① strip=true 时写出器把跳过的 `.debug_*` 节字节拷到偏移 0、盖掉 ELF 头（§31 (h) 回归测试）；② GC 的 `.eh_frame` 两处只认 PREL64，但真实输入（后端对象与 NDK 编的运行时）FDE 全是 PREL32，整段 `.eh_frame` 曾被扫掉（§28 新增 PREL32 镜像测试；设计稿 §4“FDE initial_location 为 PREL64”表述是错的）。遗留待 L-8 裁决（均已决，见 §6.3 / §5.6）：GC 保根策略——§6.3 原文“.eh_frame 覆盖的函数为根”是错的，已被 NDK ld.lld 受控实验推翻，L-8 改为导出全局符号为根、FDE 跟随函数（L-4 期望改为 14 节 → 12 节；“10 个未引用函数与 18 个 FDE”在问候演示上未复现）；HIDDEN 符号以 GLOBAL 进 `.dynsym`（L-8 已修，见 §5.6）；弱未定义符号在 `.dynsym` 里与定义重复出现（31 条，只影响 UND 清单外观，加载时就地解析，D-INT-124 登记）。 | L-3、L-4、L-5 |
| L-8 | 测试、文档、收尾 | 主机测试（V-L-1/V-L-2 的正负对照）+ e2e 双链对照（V-L-3）+ 测试说明（V-L-4/V-L-5）+ DEVIATIONS 新条目（D-INT-12x，实施时取号；并补 D-C5 / D-INT-24 的登记）+ 本稿附录 B 的推翻项落袋。**可见性已实施（2026-12-10）**：见 §5.6 与附录 C.6 ④；packaging 650/650（GOT 34→32、NDK 双链对照 §29 (j)、真加载 qemu 对照：新 .so 加载成功、旧 .so SIGSEGV）。**GC 已实施（2026-12-10）**：见 §6.3；CIE_pointer 差 4 同批修（4 条 FDE 由 invalid 变有效）；packaging 650/650。V-L-1/V-L-2 主机对照（§32，106 检查）与 V-L-3 双链对照（13 演示，修法前基底，见 `~/workspace/vl3-dual/VL3-COMPARISON.md`）已完成。**V-L-3 修法后重打（2026-12-10）**：见 `~/workspace/vl3-dual/VL3-COMPARISON-POSTFIX.md`——B-1 可见性归零、B-2 GC 对照口径归零、C-1 消失、B-3 init/fini 未变；verify-apk 26/26 + 对照组 3/3，apksigner v1 false/v2 true/v3 true。新发现 d1–d6：d1（`--no-strip` 的 `.symtab` 缺 53 LOCAL 名）、d2（`.eh_frame_hdr` 的 `fde_count` 少 4 条，interior 零字致 §8 计数提前停止，与 C-1 同一遍历缺陷，建议优先）、d3（`.comment` 未去重，外观）、d4（D-INT-124 弱 UND 重复，29 条/演示）、d5（`__dso_handle` 未合成，缺 1 RELATIVE 槽，目前零影响）、d6（`.relro_padding` 偏大，16KB 对齐成本）；d2/d1/d5 已登记 D-INT-125/126/127，修法待定。**d2 已修（2026-12-10）**：`so_writer.cpp` §8 改按输入节分段计数（`placed[]` 定位），packaging §33 新增 5 项检查（655/655，旧代码 3 项 FAIL）；`gc.cpp` §4 单节遍历的 `break` 是正确的，不动；DEVIATIONS D-INT-125 已更新。**d1 已修（2026-12-10）**：L-2 新增 `LinkResult::local_funcs`（LOCAL STT_FUNC），GC 重映射/丢弃，写出层 §9/§15/§16 补写 LOCAL 函数名（hidden 之后、全局量之前，`sh_info` 后移）；packaging §34 新增 8 项检查（666/666，新旧写出器对照 3 vs 0）；DEVIATIONS D-INT-126 已更新，LOCAL OBJECT/NOTYPE/FILE 仍遗留。**d5 已修（2026-12-10）**：写出层 §4b 合成 `__dso_handle`（crtbegin 等价物：`.data.rel.ro` 首部 8 字节零槽 + 自指 RELATIVE，`.symtab` LOCAL HIDDEN OBJECT 8 字节）；机制订正：非 lld 合成，是 `crtbegin_so.o` 的定义（平凡输入 ld.lld 直链无此符号）；packaging §35 新增 15 项检查（682/682，新旧对照 24/3/2 有名 vs 16/2/1 无名）；DEVIATIONS D-INT-127 已更新。**d4 已修（2026-12-10）**：`td_runtime.o` 按 PREBUILT.md 命令从当前 `td_runtime.c` 现编（228544 字节，SHA `24e5ef3b463de9fca54de29851e68f93be494e4b178403accdce58b0b2708553`，与 L-8 轮现编值一致——`.c` 自 L-8 后未变；仍从当前 `.c` 现编，非抄旧 SHA），pinned SHA 在 `linker.cpp` 与 PREBUILT.md 同步更新；GLOBAL FUNC 150→160（含 B2-E4/E5/E6 的 10 个），重定位 4319→4523（6 种新增类型 420→436）；packaging §29 真链检查跟进（B2-E6 新增的 4 个 libc UND 进硬编码表、新类型 pendings 538→554）；当前版 bridge2-demo 自写链 build-apk 成功（APK 225795 字节，SHA `d538604e2a53815c…`，verify-apk PASS）。**Rebase 到 e10f89c（Q_rsqrt 合入）已完成**：40 提交全 replay、无冲突；packaging 650/650；重打 13 个自写链 APK 与 V-L-3 的包逐字节相同（Q_rsqrt 对既有演示零影响）。V-L-4/V-L-5 测试说明已写（`stage3/W12-TEST-INSTRUCTIONS.md` 末节，13 包 SHA 清单 + 逐演示验证项）；**V-L-3 postfix2 重打（2026-12-10，尖 `d3edac3`）**：见 `~/workspace/vl3-dual/VL3-COMPARISON-POSTFIX.md` 附录 C——运行时内容差消除（仅 self/仅 ndk 定义符号 0/0，无对照组），B-1/B-2/C-1 仍归零（FDE −7、`.text` −160 均分解到 B-3，余 4 字节未分解；hdr `fde_count` 26/26 等于 FDE 数；RELATIVE −4/JUMP_SLOT −4），B-3 未变；**V-L-4 重打（2026-12-10，尖 `d3edac3`）**：13 包在 `~/workspace/vl3-dual/postfix-rebased/apks/`（新后缀 `d3edac3`，bridge2 当前版），verify-apk 13/13 PASS，apksigner v2/v3 全 true，测试说明已更新（bridge2 行改 V-E8–V-E14 + D-INT-120 提示）；packaging 全量 **682/682**。V-L-4 真机待测，V-L-5 全量待 01:00 门禁。**D-INT-120 已补登记（2026-12-10）**：V-E8 失败腿以结果码 0 完成（S4-E11 (a) 要求通用码 1 失败；根因 `td_bridge_next_activity_result` 登记时 `fail_event_no` 传 0，`td_bridge_complete` 只响应成功事件），未修、待定。DEVIATIONS：补 D-INT-24/D-C5，新条目 D-INT-120–D-INT-127。 | L-7 |

---

## 附录 A 证据清单（命令与关键输出）

- 地面实况 `.so`：`~/workspace/bridge2/bridge2-demo-native-a414b74c.apk` 内
`lib/arm64-v8a/libbridge2demo.so`，188,408 字节。命令：
`unzip -p <apk> lib/arm64-v8a/libbridge2demo.so > lib.so` 后
`aarch64-linux-gnu-readelf -h -l -d -s -r -n lib.so`。
关键输出：ET_DYN、10 程序头、27 条动态段、NEEDED 为
`liblog.so` / `libandroid.so` / `libdl.so` / `libc.so`、无 DT_SONAME、
209 RELATIVE / 160 JUMP_SLOT / 99 ABS64 / 31 GLOB_DAT、
`.init_array` 0x2ef80 / `.fini_array` 0x2ef70 各 16 字节（2 条目，文件内全零，
靠 RELATIVE 重定位填充，fini 目标 0x14890 / 0x148a8，init 目标 0x2c110 /
0x2c744——L-0 ③ 已定来源，见附录 C）、
`.note.android.ident` NT_VERSION 含 `r27c`、LOAD Align 0x1000。
- 今天的链接流程：`src/packaging/linker.cpp:490-755`（`link_objects`）、
`:664-755`（`linkObjectsToSharedLibrary`）、`src/cli/driver.cpp:516-551`、
`src/packaging/linker.h`（`LinkOptions` 冻结声明）。
- 后端目标文件形态：`src/backend-aarch64/aarch64_backend.cpp:136`
（`emit_object()`）、`:341`（`.text.<符号>`）、`:565`（虚表节）、
`:840-952`（`tdinputcbs` / `tdstrtab` / `tdjsmethods`）、
`src/backend-aarch64/elf_writer.h:26-32`（七种重定位编号）、
`src/backend-aarch64/isel.cpp:352-400`（CALL26/JUMP26/ADRP+ADD 的发射点）。
- Aster 自写链接器：`~/workspace/projects/Aster/src/aster.cpp` —
`linkObjects` 约 `:15269`、`resolveRelocations` 约 `:13673`、
`writeSharedObject` 约 `:13791`、`writeSharedObjectDyn` 约 `:14391`、
`link-obj` 命令约 `:44859`；`docs/language-spec.md` §1016-1073（`include` 与链接）。
- `td_runtime.c`：`src/runtime/td_runtime.c`，7941 行；弱声明 `:96-119`
（L-0 ⑦：被 `:57–60` 的 NDK 头文件强声明覆盖，产物中 22 个符号为强 UND）；
无 `__thread` 拼写、但有 4 处 C11 `static _Thread_local`（L-0 ⑧），无
constructor 属性。
- `verify-apk` V-S10：`src/packaging/apk_verify.cpp:2108-2141`（NDK sysroot
懒加载、找不到跳过）。
- cxx 引入设计：分支 `cxx-interop`，
`stage4/STAGE4-CXX-INTEROP-DESIGN.md` §6（构建输入三类）、§7（链接步，
预编 `.so` 记 `DT_NEEDED`）、附录 C 第 7 条（自写链接器不在 cxx 本稿范围，
链接点 `driver.cpp:549` 是唯一接入点）。

---

## 附录 B 与假设不符的点（派单时假设 vs 实测）

1. **D-C5 与 D-INT-24 在 `DEVIATIONS.md` 里不存在**：`linker.h:2` 引用
“见 DEVIATIONS.md D-C5”，但 `src/sema/DEVIATIONS.md` 全文 grep
D-C5 为 0 条；D-INT-24 同样 0 条。子进程链接器与 NDK 链接这两个设计决定
从未登记——实施时补登记（见 L-8）。
2. **NDK 链出的 `.so` 没有 `DT_SONAME`**：动态段 27 条里无 SONAME。
自写链接器不自造 SONAME（APK 内的 `.so` 文件名即加载名）。
3. **`.init_array` / `.fini_array` 各 16 字节（2 条目），文件内全零**，靠
`R_AARCH64_RELATIVE` 重定位填充。两条目的来源已由 L-0 ③ 确定（见附录 C）：
fini 全出自 `crtbegin_so.o`（`.fini_array.0` + `.fini_array` 合并，
`__on_dlclose` + `__on_dlclose_late`），init 全出自 compiler-rt
`aarch64.c.o` 的 `.init_array.90`（`init_have_lse_atomics` +
`__init_cpu_features`）；`td_runtime.c` 与后端均无贡献。首轮缺省与否见
附录 C（T1，须真机验证）。【L-0 已结】
4. **`__emutls_get_address`（compiler-rt 仿真 TLS）出现在成品 `.so` 里**，
引用方是 `td_runtime.o`（120 处 CALL26，源于 4 处 C11 `static _Thread_local`），
定义方是 compiler-rt `emutls.c.o`（WEAK，492 字节，与成品一致）；后端无
任何 TLS 引用。自写链接器须处理 emutls，推荐随 runtime 附带 `emutls.c.o`
等归档成员（按需拉取，与 §3.3 预编 `.a` 的规则相同）；另有 `__aarch64_ldadd4_relax`
（`outline_atomic_ldadd4_1.S.o`）与 `aarch64.c.o` 的引用链。见附录 C（L-0 ⑧）。
【L-0 已结】
5. **`DT_NEEDED` 里有 `libdl.so`，但没有任何 `dlopen` / `dlsym` 引用**：
`td_runtime.c` 与后端代码里只在注释中提到 `android_dlopen_ext`（加载机制，
不是调用）。L-0 ② 已证实 `libdl.so` 是 NDK 链接驱动默认带的（仅 `td_runtime.o`
重链亦复现）；自写链接器改为引用驱动，默认不记（须真机验证 T4）。【L-0 已结】
6. **LOAD 段对齐是 4KB（`Align 0x1000`）**，且该包在 Android 16 真机上加载正常。
L-0 ⑤ 已证实 4KB 按 AOSP 官方检查不合规（`p_align < 0x4000` 即须重建），
RELRO 合规；首轮取 16KB 对齐（须真机验证 T3）。【L-0 已结】
7. **lld 只发 GNU hash，不发 SysV `DT_HASH`**（动态段有 `GNU_HASH`，无 `HASH`）。
Aster 发两者。自写链接器与 lld 一致：只发 GNU hash。
8. **`.note.android.ident` 是 lld 生成的**（NT_VERSION，含 NDK 版本 `r27c`
与 build-id），不是输入带来的——**此假设已由 L-0 ④ 推翻**：note 来自
`crtbegin_so.o` 输入件（与成品逐字节相同）；lld 在无 crtbegin 时不产生
note。首轮倾向不发 note（须真机验证 T2）。【L-0 已结】
9. **`linker.cpp` 已有一套 ELF 检查工具**（`ParseElfHeader` / `ForEachSection` /
符号与 NEEDED 读取），自写链接器复用它，不是从零写 ELF 解析。
但今天的读码只有检查用的符号读取，没有 `.rela.*` 全量读取——L-1 须补。
10. **后端对象大量使用节符号 + ABS64 重定位**（虚表、`tdstrtab` /
`tdjsmethods` / `tdinputcbs` 的表项、DWARF），不是只有函数调用重定位。
自写链接器的重定位应用必须覆盖 ABS64 / PREL64 / PREL32 与节符号目标，
不能只做 Aster `resolveRelocations` 的三种（283/275/277）。
11. **成品 `.so` 无 `.symtab`**（25 个节，无 `.symtab` / `.strtab`），但 CLI
默认是 debug 构建。L-0 ⑥ 已证实：`.symtab` 有无**只由 `--strip` /
`--no-strip` 决定**；`--release` 对 `.so` 逐字节无影响（debug 与 release
的 `.so` 在 strip / no-strip 两档下分别逐字节相同）。自写链接器按 strip
旗标处理 `.symtab` 即可，debug/release 不必分流。【L-0 已结】

---

## 附录 C L-0 探针结论（2026-12-10 09:00–10:20，探针报告 `stage4/L0-PROBE-REPORT.md`）

探针对象：bridge2-demo 两载体（`bridge2-demo-native-a414b74c.apk` /
`bridge2-demo-activity-236afb08.apk`）、webview-demo 两载体
（`webview-demo-dint118-native-3d66bd9b.apk` /
`webview-demo-dint118-activity-20b7906f.apk`）内 `lib/arm64-v8a/*.so`；
`td_runtime.c`；NDK r27c；tiecc（主仓 `build/src/cli/tiecc`，`37924f8`）。
工具链说明：探针全程 `aarch64-linux-gnu-*` 不可用（apt 卡死在 azure/cogentco
双源上，父代理已接手恢复）；全部 dump 用主机 `readelf`（GNU Binutils 2.42）
与 NDK `llvm-objdump` / `llvm-readelf` 完成，无能力缺口。tiecc 构建复现性已
验证：默认参数重建 bridge2-demo 原生包，SHA-256 `a414b74c812e…`、`.so`
188,408 字节逐字节相同。

### C.1 已证实（主机证据，8 项）

1. **§2.2 等价清单 E-1–E-14 逐项有实测依据**：4 个 `.so` 的程序头（10）、
节（25，同名集合）、动态段（27 条）、NEEDED（4 条同顺序）、重定位类型集
（RELATIVE / JUMP_SLOT / ABS64 / GLOB_DAT）、无 SONAME / 无 SysV HASH /
无 `.symtab` 全部一致；差异只在随内容的条数与地址。另：`crtbegin_so.o`
带的 `.note.gnu.property`（BTI/PAC）成品中无此节，自写链接器按 §2.2
不发即与实测一致；`.plt` 大小 = 32 字节 PLT0 + 16×JUMP_SLOT 条数，无未解释
的 PLT 槽；`.relro_padding` 为 NOBITS（b2n 0x8b0 字节），使 RELRO 覆盖到
LOAD RW 末尾。
2. **DT_NEEDED 四条逐条有符号依据，唯 `libdl.so` 无任何符号引用**：b2n/b2a
UND 77 个 = libc 52（`@LIBC`）+ libandroid 22 + liblog 1（`__android_log_print`）
+ 弱 `__td_js_*` 2 个（不记 NEEDED）；wvn/wva UND 71 个（libc 48，少
`pthread_cond_timedwait` 与 3 个 `pthread_condattr_*`）。52 个 libc 符号
的来源分解：`td_runtime.o` 40 + emutls.c.o 6 + aarch64.c.o 3 + crtbegin_so.o 3。
`libdl.so`：4 个 `.so` 的 `--dyn-syms` 与全文件 `strings` 中 `dlopen` /
`dlsym` / `dladdr` / `dlclose` / `android_dlopen_ext` 均为 0 处；仅
`td_runtime.o` 重链亦复现 `libdl.so` NEEDED——确认为 NDK 驱动默认带入。
3. **`.init_array` / `.fini_array` 来源已完全确定**：fini 2 条目全出自
`crtbegin_so.o`（`.fini_array.0` + `.fini_array`，`__on_dlclose` +
`__on_dlclose_late`）；init 2 条目全出自 compiler-rt `aarch64.c.o`
（`.init_array.90`，`init_have_lse_atomics` + `__init_cpu_features`）；
`td_runtime.c` 与后端均无贡献。`__cxa_atexit` 注册路径存在但无调用者
（`atexit` / `pthread_atfork` 无任何输入引用）；`__cxa_finalize` 在
dlclose 时由 `__on_dlclose` 调，但从未有人登记过析构器。
4. **`.note.android.ident` 来自 `crtbegin_so.o`**（与成品逐字节相同：desc
132 字节，sdk=26、`r27c`、build-id `12479018`），不是 lld 生成；不带 note、
不带 fini 的 `.so` 是 NDK 自身链接路径的合法输出（`-nostartfiles` 重链，
9 程序头、25 动态项）。VERNEED 只牵连 52 个 `@LIBC` 符号，省掉须连带省
`VERSYM` / `VERNEED` / `VERNEEDNUM` 三条动态项（或把 52 个 versym 项重写为 1）。
5. **LOAD Align 全为 `0x1000`**；按 AOSP 官方检查（2026-12-10 抓取）LOAD
对齐不合规，RELRO 合规（末地址 0x30000，`% 0x4000 == 0`，且等于所在
LOAD RW 段末地址）。`--page-size 16384` 在当前 tiecc 二进制中不生效
（3 次构建逐字节相同；且该旗标只管 ZIP 条目对齐、不管 ELF 对齐），见 C.3 U1。
6. **`.symtab` 有无只由 `--strip` / `--no-strip` 决定**；`--release` 对
`.so` 逐字节无影响（debug 与 release 的 `.so` 在 strip / no-strip 两档下
分别逐字节相同；APK 大小差异只来自签名/证书部分）。自写链接器按 strip
旗标处理 `.symtab` 即可。
7. **一份 `td_runtime.o`（API 26 编译）覆盖全部 API 级 21…35**：95 个 UND
= 30 个后端提供 + 2 个 compiler-rt（`__emutls_get_address`、
`__aarch64_ldadd4_relax`）+ 63 个外部（libc 40、libandroid 22、liblog 1），
63 个外部符号在 API 21–35 每一级 stub 中全部可归属，无剩余；无需按 API 级分档。
8. **`__emutls_get_address` 的引用方是 `td_runtime.o`**（120 处 CALL26，
源于 4 个 `_Thread_local` 变量），**定义方是 compiler-rt `emutls.c.o`**
（WEAK，492 字节，与成品一致）；后端无任何 TLS 引用。连带：
`__aarch64_ldadd4_relax`（`outline_atomic_ldadd4_1.S.o`，48 字节）与
`aarch64.c.o` 的引用链。

### C.2 倾向判断（须真机验证，T1–T4）

| # | 判断 | 依据 | 真机验证 |
|---|---|---|---|
| T1 | 自写链接器缺省 crtbegin 与 `aarch64.c.o` 的 init/fini，真机加载大概率仍正常 | init 只做 LSE 原子能力检测（缺省走 LL/SC 回退）；fini 只做 `__cxa_finalize`（无登记项）与 `__emutls_unregister_key`（泄漏一次性 key）；`__cxa_atexit` 路径无调用者 | V-L-3/V-L-4 口径：无 init/fini 的包上真机跑演示 |
| T2 | note 与 VERNEED 均可省（首轮不发） | lld 无 crtbegin 时的合法输出 + bionic 忽略符号版本 | 无 note / 无 VERNEED 的包上真机加载并跑演示；观察加载器是否用 note 的 sdk 字段做兼容分支 |
| T3 | 首轮取 16KB 对齐（`Align 0x4000`） | bridge2-demo targetSdk 已是 35，AOSP Play 合规线已覆盖；16KB 对齐在 4KB 页设备上同样可加载，反之不成立；NDK r28+ 将默认 16KB | NX789J 上加载与演示全过；16KB 页设备的最终验证须 16KB 模拟器或真机 |
| T4 | `libdl.so` 改为引用驱动（默认不记） | 无任何符号引用，风险极低 | 去掉 `libdl.so` 的包加载与演示全过 |

### C.3 未决（阻塞点）

- **U1**：`--page-size 16384` 在当前 tiecc 二进制（`37924f8`，与 HEAD 一致）
中不生效，根因未定位。源码链路（`cmd_build.cpp:176` 解析 →
`driver.cpp:754 set_page_size` → `packaging.cpp:120 ZipEntrySpec` →
`zip_writer.cpp:220` 按 alignment 填 extra）经逐行核对无误。建议后续在
/tmp 复制主仓重建 tiecc 排查；在此之前不要依赖该旗标做 16KB ZIP 对齐。
（不阻塞自写链接器本身：ELF 的 16KB 对齐由 L-3 写出时直接控制。）
- **U2**：`--release` 对 `.so` 逐字节无影响——是设计如此还是 release 优化
未接线，须设计方确认（不影响 L-0 结论：自写链接器按 strip 旗标处理
`.symtab` 即可）。
- **U3**：全部“须真机验证”项（T1–T4）均待用户在 NX789J 上执行；主机上已做到极限。

### C.4 设计稿订正清单（本探针发现的与实测不符处，D1–D7）

| # | 设计稿位置 | 原表述 | 实测订正 |
|---|---|---|---|
| D1 | §2.2 E-11、附录 B 第 3 条 | `.init_array` / `.fini_array`“各 16 字节（1 条目）” | 各 16 字节 = **2 条目**（fini：`__on_dlclose` + `__on_dlclose_late`；init：`init_have_lse_atomics` + `__init_cpu_features`） |
| D2 | §2.2 E-11、附录 B 第 3 条 | 两条目“来源不明” | 来源已确定：fini 全出自 `crtbegin_so.o`，init 全出自 compiler-rt `aarch64.c.o` |
| D3 | 附录 B 第 8 条、§4.4 | `.note.android.ident`“是 lld 生成的” | note 来自 `crtbegin_so.o` 输入件，与成品逐字节相同；lld 在无 crtbegin 时不产生 note |
| D4 | §4.3 | “`.data.rel.ro` 内的 ABS64：目标在 `.so` 内 → RELATIVE” | 实测：指向**具名全局符号**的表项保留符号化 `R_AARCH64_ABS64`（b2n 99 条：73 条指 `.text` 函数、26 条指 `.bss` 的 `__td_jni_*`）；只有匿名/节内目标（字符串指针、init/fini、`g_td_ui_post_fn`、emutls 模板指针）用 RELATIVE |
| D5 | §7.1 | “无 `__thread`” | 无 `__thread` 拼写，但有 4 处等价的 C11 `static _Thread_local`（:276、:284、:1631、:6077），是 emutls 的唯一来源 |
| D6 | §7.1 | “把 `ALooper_*` / `AInputQueue_*` 声明为 `__attribute__((weak))`，以容忍旧 API 级缺失” | 弱声明被 :57–60 的 NDK 头文件强声明覆盖，产物中 22 个符号为强 UND；旧 API 级容忍在构建产物层面不存在（但 22 个符号自 API 21 起即存在，无实际缺口） |
| D7 | §5.4 / §2.2 E-6 | “实测 99 条 ABS64 即此类（GLOB_DAT）在 `.rela.dyn` 内的形态” | 99 条 ABS64 已逐条核对：无一指向未定义符号，全部指向已定义全局（见 C.1 第 1 条 E-6）；GLOB_DAT 另有 31 条（`__td_*` 数据符号） |

### C.5 由 L-0 定下的实施决策（S4-L-9 等）

- **S4-L-9（note / VERNEED）**：首轮不发 note、不发 VERNEED/VERSYM/
VERNEEDNUM（T2 真机验证；若真机不接受则回退到复刻）。
- **页对齐**：首轮 16KB（T3 真机验证）。
- **`libdl.so`**：引用驱动，默认不记（T4 真机验证）。
- **init/fini**：首轮缺省 crtbegin 与 `aarch64.c.o` 的 init/fini（T1 真机验证）。
- **emutls**：自写链接器须处理——推荐随 runtime 附带 `emutls.c.o` 及
`outline_atomic_ldadd_*.S.o`、`aarch64.c.o` 等被引用拉入的 compiler-rt 成员，
当作链接输入，与 `td_runtime.o` 同等对待（归档按需拉成员，与 §3.3 预编
`.a` 的规则相同）；链接器合成 `__emutls_get_address` 是备选（b），不首选。
- **S4-L-4（API 级矩阵）**：一份 `td_runtime.o` 覆盖全部 API 级，无需分档。
- **S4-L-8（`.symtab` 旗标）**：只由 `--strip` / `--no-strip` 决定；
`--release` 对 `.so` 无影响，debug/release 不必分流。

### C.6 L-2 实施时发现的重定位类型缺口（2026-12-10，须用户定夺）

§3.1 的七种（257/260/261/275/277/282/283）只覆盖 tiecc 后端自己的
`.o`（实测 `greeting.o` / `coro.o` / `jni_null_mid.o` 仅用其中五种，
无一越界）。但 L-5 首轮要链的预编 `td_runtime.o` 另有七种之外的类型，
L-2 按 S4-L-3 对其报 PKG-436（§3.1 原文本就预见预编件“可能用到同一
集合之外的类型（届时报不支持的类型错，不静默）”——但实测证明这不是
未来输入的问题，首轮输入 `td_runtime.o` 本身就越界）。L-5/L-7 若要
链真实的 `td_runtime.o`，S4-L-3 须扩展。

**U4 已决（2026-12-10，凭实测落袋）**：以哪一份 `td_runtime.o` 为
准——**APK 构建件（NDK clang 编译）**，测试线件不作准。两份的差异
来自编译器不同，不是旗标：

| | APK 构建件（发货） | 测试线件（不发货） |
|---|---|---|
| 编译命令 | `aarch64-linux-android26-clang -c -fPIC -O2 td_runtime.c`（`linker.cpp:501-513` 的 `cc`，APK 路径走 NDK clang；见 `linker.h:3` D-INT-24） | `aarch64-linux-gnu-gcc -O2 -fPIC -Wall -Wextra -Werror -c`（`tests/backend-aarch64/run_tests.py:270-274`，宿主交叉 gcc） |
| TLS 方式 | 仿真 TLS：`__emutls_get_address` 恰 120 次 `CALL26`（与 L-0 ⑧ 一致），0 条 TLSDESC | 真实 TLS：`.tbss` + 40 条 TLSDESC（562–569 各 10 条），无 `__emutls_get_address` |
| 重定位总数 | 4,319 条 | 3,429 条 |
| 七种之外 | **6 种、420 条（9.7%）**：见下表 | 9 种、449 条（13.1%）：下表 6 种 + TLSDESC 族 4 种（40 条） |

NDK 件七种之外的 6 种（即 S4-L-3 须扩展的范围）：

| 编号 | 名称 | 条数 | 用处 / 目标 |
|---|---|---|---|
| 311 | `R_AARCH64_ADR_GOT_PAGE` | 63 | 取可抢占全局地址（`stderr` 等 libc 对象、`ALooper_*` 等函数） |
| 312 | `R_AARCH64_LD64_GOT_LO12_NC` | 63 | 与 311 成对（`ADR` + `LDR` 取 GOT 槽） |
| 286 | `R_AARCH64_LDST64_ABS_LO12_NC` | 182 | `ADRP` 后 `LDR`/`STR` 64 位（目标多为 `.bss` 节符号） |
| 285 | `R_AARCH64_LDST32_ABS_LO12_NC` | 69 | 同上，32 位 |
| 278 | `R_AARCH64_LDST8_ABS_LO12_NC` | 42 | 同上，8 位 |
| 299 | `R_AARCH64_LDST128_ABS_LO12_NC` | 1 | 同上，128 位 |

六种全是“地址计算”类重定位（`ADRP` 的配对下半段：GOT 对 311/312、
LD/ST 对 278/285/286/299），均为 L-3 已有 GOT 槽机制的直接延伸，
打补丁编码不同而已；**不引入新动态重定位种类，不设 TLS 段**。
TLSDESC 族（562–569）**不在扩展范围**：无发货输入使用它（NDK 件
0 条）；测试线 gcc 件是测试产物——后端套件用宿主 gcc 直接链接它，
不走自写链接器；控制台构建按 L-7 保留旧路径。误喂 gcc 件时自写
链接器仍报 PKG-436。

compiler-rt 随附成员（L-0 ⑧ 定的按需拉取）同样落在六种之内，无
新增类型：`emutls.c.o`（53 条：278/285/286 各 2–4 条，其余为七种；
定义 `__emutls_get_address` WEAK FUNC 492 字节；UND 为 libc 的
`pthread_getspecific`/`realloc`/`memset`/`pthread_once`/
`pthread_mutex_lock`）与 `aarch64.c.o`（139 条：286 占 104 条、
311/312 各 1 条；定义 `__init_cpu_features` + resolver）均出自
NDK `libclang_rt.builtins-aarch64-android.a`（clang 18）。
`__aarch64_ldadd4_relax` 只由 `outline_atomic_ldadd4_1.S.o` 定义
（其余 4 个变体各自定义 `acq`/`rel`/`acq_rel`/`sync`），按需拉取
无歧义。NDK 件的 compiler-rt UND 恰为上述两符号，与 L-0 ⑦ 一致。

**待用户定**：S4-L-3 从 7 种扩到 13 种（新增 278/285/286/299/
311/312 六种），TLSDESC 族不进。推荐批——六种是 L-3 已有机制的
延伸，NDK 件 + 随附成员全覆盖后即可链真实 runtime；不批则 L-5/L-7
无法链真实的 `td_runtime.o`（PKG-436）。

> 订正（L-5 实施，2026-12-10）：上表 LDST8 的编号原写 284 是错的——
> 284 是 `R_AARCH64_LDST16_ABS_LO12_NC`（16 位，无输入用它，不进
> 范围）；LDST8 是 **278**（`/usr/include/elf.h` 核实；NDK 件 42 条、
> emutls.c.o 2 条、aarch64.c.o 3 条、ldadd4_1.S.o 1 条全为 278）。
> 错号是探针时把 LDST16 的号安到了 LDST8 头上，真实链接测试以
> PKG-436（type 278）当场抓出。六种的范围不变（仍是 LDST8/32/64/
> 128 + GOT 对），只改编号。
>
> 实施补记（L-5，2026-12-10）：① LDST 补丁须同时认 GPR 形与 SIMD&FP
> 形（同种类型、V 位不同：LDST32 是 LDR/STR W 或 LDR/STR s，LDST64
> 是 LDR/STR X 或 LDR/STR d；NDK 件 `td_task_cancel` 有 `ldr d0, [x8]`
> 0xFD400100，只认 GPR 形会报 PKG-437 写不出）；② E-12：`.eh_frame_hdr`
> 重建按打补丁的重定位类型定 initial_location 字段大小（PREL32 读
> 4 字节符号扩展、PREL64 读 8 字节），无对应 PREL pending 时 fail-closed，
> NDK 件的 PREL32 FDE 不再被当成 PREL64 读出垃圾值；③ GOT 槽共 32 个
> （31 个已定义目标 + memfd_create），全经 311/312 GOT 对（L-8 之前
> 是 34 个，另 2 个来自 aarch64.c.o 的 ADRP 指名目标
> `__aarch64_cpu_features`、`__aarch64_have_lse_atomics`，当时设计
> §4.3 让指名 ADRP 目标走 GOT 槽；L-8 起这两个符号是 HIDDEN，直解
> 不再占槽）；④ 已知小偏差已闭环（L-8，2026-12-10，用户 17:35 批按
> 标准 ELF 语义修）：可见性已处理，6 个 HIDDEN 定义
> （`__aarch64_cpu_features`、`__aarch64_have_lse_atomics`、
> `__init_cpu_features`、`__init_cpu_features_resolver`、
> `__aarch64_ldadd4_relax`、`__emutls_unregister_key`）不再进
> `.dynsym`（`.symtab` 里为 LOCAL/HIDDEN），ADRP+LDST 对直解
> （`__init_cpu_features` 反汇编：ADRP 页 + LDR 立即数算出的有效
> 地址 == `__aarch64_cpu_features` 符号地址），GOT 槽 34→32，
> `__emutls_get_address` 在 `.dynsym` 里保持 WEAK；另与 NDK lld
> 双链对照（`tests/packaging/test_packaging.cpp` §29 (j)）：
> `.dynsym` 名字/属性一致（仅 `memfd_create` 类型 OBJECT 对
> NOTYPE 一处解释项）、`.got` 32 槽一致、`.rela.dyn` 总数与
> ABS64/JUMP_SLOT 一致、GLOB_DAT/RELATIVE 分档差恰为 31 个已定义
> GOT 槽（lld 用 GLOB_DAT，本设计 §4.3 用 RELATIVE）。
