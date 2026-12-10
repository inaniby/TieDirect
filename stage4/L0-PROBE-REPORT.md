# TieDirect 自写链接器 L-0 探针报告

> **状态**：探针完成，结论分三档（见末尾总表）。只做探针与分析，未写实现、未提交、未改任何代码与设计稿。
> **探针时间**：2026-12-10 09:00–10:20（CST，UTC+8）。
> **设计稿**：`~/workspace/linker-wt/stage4/STAGE4-SELF-LINKER-DESIGN.md`（下称“设计稿”），已读回 §10.1 探针表、§2.2 等价清单、§5.4 DT_NEEDED 表、§7.1 td_runtime.c 现状与附录 A/B。
> **探针对象**：bridge2-demo 两载体（`bridge2-demo-native-a414b74c.apk` / `bridge2-demo-activity-236afb08.apk`）、webview-demo 两载体（`webview-demo-dint118-native-3d66bd9b.apk` / `webview-demo-dint118-activity-20b7906f.apk`）内 `lib/arm64-v8a/*.so`；`td_runtime.c`（主仓 `src/runtime/td_runtime.c`）；NDK r27c（`~/workspace/aster-tiecode-plugin/tools/ndk`）；tiecc（主仓 `build/src/cli/tiecc`，`--version` 报 `37924f8`，与主仓 HEAD 一致）。

## 环境说明（工具链）

- `aarch64-linux-gnu-readelf` / `aarch64-linux-gnu-objdump` / `aarch64-linux-gnu-gcc` 在探针全程**不可用**（`which` 无结果；`apt-get update` 卡死在 azure/cogentco 双源上，父代理已接手处理，本探针未再碰 apt）。以下替代手段已覆盖全部 8 项所需能力：
  - 主机 `readelf`（GNU Binutils 2.42，与架构无关，可解析 AArch64 ELF）：全部 `-h -l -d -s -r -n` dump。
  - NDK 自带 `toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-objdump` / `llvm-readelf`（LLVM 18.0.3）：全部反汇编。
  - NDK clang（`aarch64-linux-android26-clang` 等）：`td_runtime.o` 编译与重链实验。
- tiecc 构建复现性已验证：默认参数重建 bridge2-demo 原生包，SHA-256 `a414b74c812e…` 与原 APK 文件名哈希一致，`.so` 188,408 字节逐字节相同（见 ⑥）。

## 探针对象清单

| # | 包 | `.so` | 大小 | SHA-256（前 16 位） |
|---|---|---|---|---|
| b2n | `bridge2-demo-native-a414b74c.apk` | `libbridge2demo.so` | 188,408 | `3e9474bc693d267c` |
| b2a | `bridge2-demo-activity-236afb08.apk` | `libbridge2demo.so` | 188,832 | `761c0cd4789cd771` |
| wvn | `webview-demo-dint118-native-3d66bd9b.apk` | `libwebviewdemo.so` | 153,232 | `863b1c98bd0db058` |
| wva | `webview-demo-dint118-activity-20b7906f.apk` | `libwebviewdemo.so` | 153,640 | `53286b417a36d7b9` |

---

## ① 地面实况 `.so` 全量 dump（§2.2 等价清单逐项核对）

**方法**：`unzip -p <apk> lib/arm64-v8a/*.so` 后对 4 个 `.so` 做 `readelf -a`（=`-h -l -d -s -r -n`），另用 NDK `llvm-objdump -d` 抽查 `.text` 首尾与 `.plt`。

**关键输出（4 个 `.so` 共性）**：ELF64 LE、ET_DYN、AArch64、入口 `0x0`；程序头 **10 个**；节头 **25 个**；动态段 **27 条**；NEEDED 顺序 `liblog.so`、`libandroid.so`、`libdl.so`、`libc.so`；无 `DT_SONAME`；无 SysV `DT_HASH`（只有 `GNU_HASH`）；无 `.symtab` / `.strtab`；`.comment` 三行均为 `Linker: LLD 18.0.3` / `Android (12470979, …) clang version 18.0.3 …` / `TieDirect 0.1-stage1`；节名集合 4 个包完全相同（25 个，见下）。

### §2.2 逐项结论

| # | 项 | 实测（4 包） | 结论 |
|---|---|---|---|
| E-1 | 文件类型 | ET_DYN、AArch64、入口 0 | **已证实**：与设计稿一致 |
| E-2 | 程序头 | 10 个：PHDR、LOAD×4（R / R E / RW / RW）、DYNAMIC、GNU_RELRO、GNU_EH_FRAME、GNU_STACK（RW，size 0）、NOTE | **已证实**：类型与数量与设计稿一致；LOAD Align 均为 `0x1000`（见 ⑤） |
| E-3 | 段到节映射 | b2n 实测：LOAD R=`.note.android.ident .dynsym .gnu.version .gnu.version_r .gnu.hash .dynstr .rela.dyn .rela.plt .rodata .eh_frame_hdr .eh_frame`；LOAD R E=`.text .plt`；LOAD RW=`.data.rel.ro .fini_array .init_array .dynamic .got .got.plt .relro_padding`；LOAD RW=`.data .bss`；其余 3 包分组相同 | **已证实**：与设计稿一致 |
| E-4 | 动态段 | 27 条，顺序与设计稿所列一致（NEEDED×4 → FLAGS BIND_NOW → FLAGS_1 NOW → RELA/RELASZ/RELAENT/RELACOUNT → JMPREL/PLTRELSZ/PLTGOT/PLTREL → SYMTAB/SYMENT/STRTAB/STRSZ → GNU_HASH → INIT_ARRAY/INIT_ARRAYSZ → FINI_ARRAY/FINI_ARRAYSZ → VERSYM/VERNEED/VERNEEDNUM → NULL）；无 DT_SONAME | **已证实**；b2n 数值：`RELACOUNT 209`、`PLTRELSZ 3840`、`INIT_ARRAY 0x2ef80` / `FINI_ARRAY 0x2ef70`、`VERNEEDNUM 1` |
| E-5 | NEEDED | 4 条，顺序 `liblog.so`、`libandroid.so`、`libdl.so`、`libc.so` | **已证实**；溯源见 ② |
| E-6 | 重定位 | 类型集合 4 包相同（RELATIVE / JUMP_SLOT / ABS64 / GLOB_DAT），条数随内容变：b2n 209/160/99/31=499；b2a 209/162/96/31=498；wvn 175/141/86/31=433；wva 175/143/83/31=432 | **已证实（集合）**；每类已逐条解释：RELATIVE 209 = 203（`.data.rel.ro`→`.rodata`，字符串表数据指针等）+ 4（init/fini）+ 1（`.data` 内 `g_td_ui_post_fn`→`.text`）+ 1（`__emutls_v.g_td_env` 模板指针→`.rodata`，见 ⑧）；GLOB_DAT 31 = 全部 `__td_*` 数据符号（13 `__td_jni_class_*` + 13 `__td_jni_method_*` + `__td_string_table[_count]` + `__td_js_methods[_count]` + `td_on_input`）；JUMP_SLOT 160 = 75 个未定义函数（77 个 UND 减 2 个弱 NOTYPE 的 `__td_js_*`，数据符号不走 PLT）+ 85 个本 `.so` 内已定义全局函数（`GLOBAL DEFAULT` 可抢占，跨目标文件调用走 PLT）；ABS64 99 = 指向**已定义全局符号**的 `.data.rel.ro` 表项（73 条指 `.text` 内 71 个 `td_*`/`td_on_*` 函数、26 条指 `.bss` 内 26 个 `__td_jni_*` 槽位），lld 对具名全局目标保留符号化 ABS64、不转为 RELATIVE——**设计稿 §4.3“目标在 .so 内 → RELATIVE”表述不精确**，须按“具名全局目标用 ABS64、匿名/节内目标用 RELATIVE”订正（见末尾订正清单第 4 条） |
| E-7 | 未定义符号 | b2n/b2a UND 77 个；wvn/wva UND 71 个（两载体同演示 UND 集完全相同）。弱未定义只在 bridge2：`__td_js_method_count` / `__td_js_methods`（WEAK UND）；webview 中二者为已定义全局（`.data.rel.ro` 内 `__td_js_methods` 64 字节、`__td_js_method_count` 8 字节），故无弱 UND | **已证实**；归属见 ② |
| E-8 | 导出符号 | 原生载体含 `ANativeActivity_onCreate`（156 字节，b2n 0x19010、wvn 0x11590）；活动载体无此符号，入口为 `Java_<包>_TieDirectActivity_nativeOnActivityCreate`（116 字节，b2a 0x19190、wva 0x11700）；`Java_*` 转发器：b2n 22 个、b2a 26 个、wvn 24 个、wva 28 个；其余为全部 `.t` 全局函数 | **已证实**：入口符号按载体切换，与 D-INT-80 一致 |
| E-9 | `.note.android.ident` | NT_VERSION（type 1），desc 132 字节：u32 sdk=`26`（0x1a）+ `r27c\0` + build-id ASCII `12479018`；4 个包 note 字节**完全相同**（SHA 前 16 位 `1626acc45103cdd6`） | **已证实**；来源见 ④（crtbegin_so.o 原样带来，非 lld 生成——设计稿附录 B 第 8 条“lld 生成”须订正） |
| E-10 | 页对齐 | 4 个 LOAD 段 Align 均为 `0x1000` | **已证实**；16KB 问题见 ⑤ |
| E-11 | `.init_array` / `.fini_array` | 各 16 字节，文件内全零（`od` 核实），靠 `R_AARCH64_RELATIVE` 填充；但**各含 2 条目，不是设计稿所写的“1 条目”**（b2n：fini 0x2ef70→0x148a8、0x2ef78→0x14890；init 0x2ef80→0x2c110、0x2ef88→0x2c744；wvn 同构：fini 0xff68/0xff50、init 0x23c20/0x24254） | **已证实（形态）**；来源见 ③；设计稿 E-11 与 §2.2“各 16 字节（1 条目）”须订正为 2 条目 |
| E-12 | `.eh_frame` / `.eh_frame_hdr` | 有；`GNU_EH_FRAME` 指向 `.eh_frame_hdr`（4 包均有 1 个 GNU_EH_FRAME 程序头） | **已证实** |
| E-13 | `.comment` | 有，内容 `Linker: LLD 18.0.3` + clang 18.0.3 + `TieDirect 0.1-stage1`（即输入 `.o` 的 comment 合并：后端标识 + clang 标识 + LLD 标识） | **已证实** |
| E-14 | 调试信息 | 4 个实测包均无 `.symtab`（25 节） | **已证实**；与旗标关系见 ⑥（strip 旗标控制，非后端行为） |

### 本稿未列的段/条目（有无遗漏）

- **节**：4 个包的节名集合完全相同，无设计稿 §2.2 之外的节。有一项输入有、输出无：`crtbegin_so.o` 带有 `.note.gnu.property`（BTI/PAC），成品 `.so` 中**无此节**（lld 未将其传播到输出）。自写链接器按 §2.2 不发此节即与实测一致，无需补。
- **动态段条目**：27 条之外无其他条目；无 `DT_SONAME`、无 `DT_HASH`、无 `DT_INIT`/`DT_FINI`（只有 `INIT_ARRAY`/`FINI_ARRAY`）、无 `DT_PREINIT_ARRAY`、无 `DT_RUNPATH`/`DT_RPATH`、无 `DT_FLAGS_1` 之外的 FLAGS。
- **程序头**：10 个之外无其他；`GNU_STACK` RW、size 0。
- **PLT 余量已解释**：`.plt` 大小 = 32 字节 PLT0 + 16×JUMP_SLOT 条数（b2n：0xa20=162 槽=2+160；wvn：0x8f0=143 槽=2+141；b2a/wva 同理差值均为 2）。无未解释的 PLT 槽。
- **`.relro_padding`**：NOBITS，b2n 0x8b0 字节，使 RELRO 覆盖到 LOAD RW 末尾（RELRO end = 0x30000 = LOAD RW end，见 ⑤）。

---

## ② `DT_NEEDED` 逐条溯源

**方法**：`readelf --dyn-syms -W` 列全部 UND 符号（去重、去版本后缀），按符号归属到系统库；再逐个查 NDK sysroot stub（`sysroot/usr/lib/aarch64-linux-android/<api>/{libc,liblog,libandroid}.so`）验证归属。

**关键输出（b2n/b2a，UND 77 个）**：

| 归属 | 数量 | 符号 |
|---|---|---|
| `libc.so`（全部带 `@LIBC`） | 52 | `__cxa_atexit`、`__cxa_finalize`、`__errno`、`__register_atfork`、`__system_property_get`、`abort`、`calloc`、`clock_gettime`、`eventfd`、`fclose`、`fflush`、`fopen`、`fprintf`、`free`、`getauxval`、`localtime_r`、`malloc`、`memcmp`、`memcpy`、`memset`、`pthread_cond_*`（7）、`pthread_condattr_*`（3）、`pthread_create/detach/equal/join/self`、`pthread_getspecific`、`pthread_setspecific`、`pthread_key_create/delete`、`pthread_mutex_*`（5）、`pthread_once`、`read`、`realloc`、`snprintf`、`strcmp`、`strlen`、`strncmp`、`sysconf`、`vsnprintf`、`write` |
| `libandroid.so`（无版本后缀） | 22 | `AInputEvent_getType`、`AInputQueue_*`（5）、`AKeyEvent_*`（2）、`ALooper_*`（4）、`AMotionEvent_*`（3）、`ANativeActivity_finish`、`ANativeWindow_*`（6） |
| `liblog.so` | 1 | `__android_log_print` |
| 弱未定义（不记 NEEDED） | 2 | `__td_js_method_count`、`__td_js_methods` |

**关键输出（wvn/wva，UND 71 个）**：`libandroid.so` 22 个与 `liblog.so` 1 个与 bridge2 完全相同；`libc.so` 48 个（比 bridge2 少 4 个：`pthread_cond_timedwait`、`pthread_condattr_init/setclock/destroy`——webview 演示不用条件变量超时/属性）；弱未定义 0 个。22+1+48=71，归属无剩余。

**`libdl.so` 结论**：4 个 `.so` 的 `--dyn-syms` 与全文件 `strings` 中均无 `dlopen` / `dlsym` / `dladdr` / `dlclose` / `android_dlopen_ext` 的任何引用（0 处）；`td_runtime.c` 与后端源码中也无调用。**已证实：`libdl.so` 的 `DT_NEEDED` 无符号依据，是 NDK 链接驱动默认带的**。旁证：⑦ 的重链实验中，仅用 `td_runtime.o` + `-llog -landroid`（未传 `-ldl`）调用 NDK clang 驱动，所得 `.so` 的动态段仍含 `libdl.so`（4 条 NEEDED 顺序不变）。设计稿 §5.4 对 `libdl.so` 的定性成立；去留建议见总表（倾向“引用驱动”，须真机验证）。

**`liblog.so` / `libandroid.so`“出现即记”核实**：`__android_log_print` 唯一对应 `liblog.so`，22 个 `A*` 符号唯一对应 `libandroid.so`（已逐个在 API 26 stub 中核对归属：`AInputEvent_getType` 在 `libandroid.so` 中，不在 `libc.so`；其余 21 个同理）。两演示均同时出现两组符号，故两条 NEEDED 均出现；“出现即记”规则与实测一致。未探到“只出现其一”的反例（两个演示都全有），规则本身无反证。

**`libc.so` 52 个符号的来源分解（b2n）**：40 个来自 `td_runtime.o`（见 ⑦）+ 6 个来自 compiler-rt `emutls.c.o`（`pthread_getspecific`、`realloc`、`pthread_once`、`pthread_setspecific`、`pthread_key_delete`、`pthread_key_create`）+ 3 个来自 compiler-rt `aarch64.c.o`（`getauxval`、`__system_property_get`、`strncmp`）+ 3 个来自 `crtbegin_so.o`（`__cxa_atexit`、`__cxa_finalize`、`__register_atfork`）。40+6+3+3=52，逐个核对无剩余。`memfd_create`（`aarch64.c.o` 的 WEAK UND）**未**进入成品 `.so`（lld 丢弃了无引用的弱未定义；对照：被 `td_runtime.o` 以 GOT 引用的弱未定义 `__td_js_*` 则保留）。

---

## ③ `.init_array` / `.fini_array` 溯源

**方法**（设计稿 §10.1 建议的 `-Wl,-y` 追踪之外，改用三重交叉核对，均在主机上完成）：(a) 对 NDK 链出 `.so` 做重定位溯源（RELATIVE 条目的目标地址落在哪个输入节）；(b) 逐个检查全部输入件（`td_runtime.o`、`crtbegin_so.o`、`crtend_so.o`、compiler-rt builtins 归档 279 个成员）有无 init/fini 节；(c) 以 `--no-strip` 重建同一演示，用 `.symtab` 按名确认两个目标地址的函数身份（见 ⑥ 的 nostrip 产物）。

**关键输出**：

- **`.fini_array`（2 条目）全部来自 `crtbegin_so.o`**（API 26，`sysroot/usr/lib/aarch64-linux-android/26/crtbegin_so.o`）：
  - `crtbegin_so.o` 有 `.fini_array.0`（8 字节，`.rela.fini_array.0` → `.text+0x18`）与 `.fini_array`（8 字节，`.rela.fini_array` → `.text+0x0`），无 `.init_array` 节。lld 将两个 8 字节节合并为成品 16 字节 `.fini_array`。
  - 成品 b2n：`0x2ef70 → 0x148a8`（`.text+0x18`）、`0x2ef78 → 0x14890`（`.text+0x0`）；nostrip `.symtab` 确认 `0x14890 = __on_dlclose`（16 字节）、`0x148a8 = __on_dlclose_late`（8 字节）。wvn 同构（`.text` 起点 0xff50：`0xff50 = __on_dlclose`、`0xff68 = __on_dlclose_late`，反汇编形态与 crtbegin 一致）。
  - `__on_dlclose`：`adr x0, __dso_handle; b __cxa_finalize@plt`；`__on_dlclose_late`：`b __emutls_unregister_key`（目标 0x2bfd4，nostrip 确认为 `__emutls_unregister_key`，60 字节，LOCAL HIDDEN）。
- **`.init_array`（2 条目）全部来自 compiler-rt `aarch64.c.o`**（`libclang_rt.builtins-aarch64-android.a` 279 个成员中**唯一**含 `.init_array` 的成员）：
  - `aarch64.c.o` 有 `.init_array.90`（16 字节，2 条 RELA：`.text.init_have_lse_atomics`、`__init_cpu_features`）。成品 b2n：`0x2ef80 → 0x2c110`、`0x2ef88 → 0x2c744`；nostrip `.symtab` 确认 `0x2c110 = init_have_lse_atomics`（152 字节）、`0x2c744 = __init_cpu_features`（140 字节，另有 `__init_cpu_features_constructor` 0x2c1a8，1436 字节，为 ifunc 解析器，不在 init_array 内）。wvn 同构（0x23c20 为 `getauxval(16)` 判 HWCAP bit 8 的 `init_have_lse_atomics` 形态；0x24254 为 `__system_property_get` + `getauxval(16/26)` 的 `__init_cpu_features` 形态）。
  - `aarch64.c.o` 定义 `__aarch64_have_lse_atomics`（GLOBAL HIDDEN，成品 `.so` 内位于 `.bss` 0x5bf58，1 字节）；其 UND 为 `getauxval`、`__system_property_get`、`strncmp`、WEAK `memfd_create`。
- **`td_runtime.o` 与后端 `.o` 均无 init/fini 节**：`td_runtime26.o` 18 个节中无 `.init_array` / `.fini_array`；后端源码 `src/backend-aarch64/` 与 `src/ir/` grep `init_array|fini_array|constructor|frame_dummy` 为 0 条；`td_runtime.c` grep 同款亦为 0 条（仅有注释中的 `constructor` 字样与 JNI `<init>` 方法名，无属性、无 `.init_array` 引用）。
- **`__cxa_atexit` 的注册谁做**：`crtbegin_so.o` 还定义了 `__dso_handle`（GLOBAL HIDDEN）、`atexit`（0x34，28 字节，内部调 `__cxa_atexit`）、`pthread_atfork`（0x50，16 字节，内部调 `__register_atfork`）、`__atexit_handler_wrapper`。但**没有任何输入引用 `atexit` / `pthread_atfork`**：`td_runtime26.o` 的 UND 中无此二者，`td_runtime.c` 全文无 `atexit` / `pthread_atfork` 调用，`emutls.c.o` 的 UND 中也无。成品 `.so` 中 `__cxa_atexit` / `__register_atfork` 的 JUMP_SLOT 仅来自 crtbegin 自身的两个包装函数。因此：`__cxa_atexit` 的注册路径存在但**无调用者**；`__cxa_finalize` 在 dlclose 时由 `__on_dlclose` 调，但因从未有人经 `__cxa_atexit` 登记过析构器，该调用实际无事可做。crtbegin 的两个包装函数是随 `crtbegin_so.o`（普通目标文件，非归档成员）无条件拉入的死代码，其唯一生效部分是两条 `.fini_array` 与 `.note.android.ident`。

**结论（已证实，主机证据）**：两条目来源已完全确定——fini 全出自 `crtbegin_so.o`，init 全出自 compiler-rt `aarch64.c.o`；`td_runtime.c` 与后端均无贡献。设计稿附录 B 第 3 条“来源不明”至此关闭。

**结论（倾向判断，须真机验证）**：自写链接器缺省 crtbegin 与 `aarch64.c.o` 的 init/fini 时，真机加载大概率仍正常，理由：(a) init 两函数只做 LSE 原子能力检测（`init_have_lse_atomics` 置 `__aarch64_have_lse_atomics`；`__init_cpu_features` 读系统属性与 HWCAP），缺省后该标志恒为 0，outline 原子操作走 LL/SC 回退路径——正确性不受影响，只损失 LSE 快路径；(b) fini 两函数在 dlclose 时做 `__cxa_finalize`（无登记项）与 `__emutls_unregister_key`（注销 emutls pthread key），缺省后 dlclose 时 emutls key 泄漏（进程内一次性的 key 残留，不影响运行中的 TLS 访问）；(c) `__cxa_atexit` 注册路径本身无调用者。但“加载仍正常”与“演示全过”须真机验证（V-L-3/V-L-4 口径），主机上无法证明 Android 动态链接器对缺失 init/fini 的容忍度。

---

## ④ note 与 VERNEED 可省性

**方法（主机上能做的都做了）**：(a) 字节级溯源：比较 `crtbegin_so.o` 的 `.note.android.ident` 与成品 `.so` 的 note；(b) 手工改副本：手术式清零 note 的 132 字节 desc（保留头与名），`readelf -a` 复核结构完整性；(c) 用 NDK 链接驱动重链：`aarch64-linux-android26-clang -shared -nostartfiles -fPIC td_runtime26.o -llog -landroid`，得到一份不带 note 的合法 `.so`，对照其动态段。

**关键输出**：

- **note 的来源**：`crtbegin_so.o`（API 26）的 `.note.android.ident` 与成品 `.so` 的 note **逐字节相同**（0x98 字节；desc：sdk=26、`r27c`、build-id `12479018`；4 个成品包的 note 字节也彼此相同）。`crtbegin_so.o` 内对应符号为 `note_android_ident`（152 字节 OBJECT，LOCAL）及 `ndk_version` / `ndk_build_number`。**已证实：note 来自 crtbegin 输入件，不是 lld 生成**（设计稿附录 B 第 8 条“lld 生成的”须订正）。另：crtbegin 还有 `.note.gnu.property`（BTI/PAC），成品 `.so` 中无此节（lld 未传播）。
- **清零 note desc 的副本**（`b2n-nonote2.so`，仅清 0x280 起 132 字节 desc，保留 namesz/descsz/type 与名 `Android`）：`readelf -n` 正常显示 `Owner Andr / NT_VERSION / 全零 desc`，`readelf -a` 退出 0、无警告；动态段 27 条完整。**主机可验证的**：ELF 结构完整性不受影响；note 除 NOTE 程序头与 `.note.android.ident` 节外无其他引用者。**主机不可验证的**：Android 链接器是否接受 desc 全零 / 无 note 的 `.so`（须真机加载对比）。
- **重链产物 `relink-nostartfiles.so`**（150,264 字节，仅 `td_runtime.o` 输入）：9 个程序头（无 NOTE），无 `.note.android.ident`、无 `.fini_array` / `FINI_ARRAY` / `FINI_ARRAYSZ`，但仍有 `.init_array`（16 字节，来自 `aarch64.c.o`，因 `__aarch64_ldadd4_relax` 的引用链拉入）与 `VERSYM` / `VERNEED` / `VERNEEDNUM 1`；NEEDED 仍为 4 条（含 `libdl.so`，见 ②）；动态段 25 条（27−2，正好少两条 FINI）。**已证实：不带 note、不带 fini 的 `.so` 是 NDK 自身链接路径的合法输出形态**（只需去掉 crtbegin），lld 并不强制要求 note 存在。
- **VERNEED 的牵连**：成品 `.so` 的 `VERNEED`（0x2718）与 `VERSYM`（0x2450）互相引用；52 个 `@LIBC` 符号的 versym 项为 2（`LIBC`），其余为 1（`*global*`）。自写链接器若省 VERNEED，须同时省 `VERSYM` / `VERNEED` / `VERNEEDNUM` 三条动态项（或把 52 个 versym 项重写为 1）。bionic 不做符号版本检查（设计稿 §4.7 引 `apk_verify.cpp:1504` 注释），故省掉在机制上 plausibly 可行。

**结论（倾向判断，须真机验证）**：倾向“note 与 VERNEED 均可省”，依据：(a) note 内容来自 crtbegin 而非加载器必需的元数据，lld 在无 crtbegin 时产出的无 note `.so` 结构合法；(b) bionic 忽略符号版本，VERNEED 对加载无功能影响；(c) 同类先行者（Aster 的自写链接器）发 GNU hash 而不发 note 亦可加载（模型参考）。但**加载器是否用 note 的 sdk 字段做兼容行为分支**（设计稿 §4.4 所言）是真机才能回答的事：若某 Android 版本在无 note 时回落到 targetSdk 而行为有差，需以真机加载 + 演示全过为准。本探针不声称任何真机结果。

---

## ⑤ 页对齐

**方法**：`readelf -l` 核实 4 个 `.so` 的 LOAD Align；读 AOSP 官方文档（`developer.android.com/guide/practices/page-sizes`，2026-12-10 抓取）与 NDK r27c `CHANGELOG.md` 的 16KB 条款；`--page-size 16384` 重建 bridge2-demo 对照；计算 RELRO 的 16KB 合规性。

**关键输出**：

- **实测**：4 个成品 `.so` 的 4 个 LOAD 段 Align **全部为 `0x1000`**（4KB）；另用 `-nostartfiles` 重链的 `.so` 与 `--no-strip` 产物同样全部 `0x1000`。
- **AOSP 口径**（官方文档原文要点）：Android 15 起 AOSP 支持 16KB 页设备；targetSdk 为 Android 15（API 35）及以上的应用在 Google Play 上须支持 16KB 页（64 位设备），2027-02-01 起不合规的更新无法发布；检查方法：`llvm-objdump -p` 看 LOAD 段 align，**小于 `2**14`（如 `2**13` / `2**12`）即须重建**；RELRO 另有三选一合规条件：无 `GNU_RELRO`，或 `(VirtAddr + MemSiz) % 0x4000 == 0`，或 RELRO 占满其 LOAD 段剩余部分。
- **RELRO 合规性（主机可算）**：b2n 的 `GNU_RELRO` 为 VirtAddr 0x2e1f0 + MemSiz 0x1e10（含 `.relro_padding` 0x8b0 填充）= 末地址 0x30000，`0x30000 % 0x4000 == 0`，且等于所在 LOAD RW 段末地址——**RELRO 两条合规路径同时满足**。不合规的只有 LOAD `p_align 0x1000 < 0x4000` 这一项。
- **NDK 口径**：r27c `CHANGELOG.md` 载明 16KB 页设备将无法运行既有原生应用，须重建全部原生代码以 16KiB 对齐；“未来版本 NDK 将默认启用此模式”（r27c 尚未默认启用）。
- **`--page-size 16384` 对照（附带发现）**：`tiecc build-apk … --page-size 16384` 构建 bridge2-demo 三次，产物 APK 与默认 4KB 构建 **逐字节相同**（SHA-256 均为 `a414b74c812e…`，225,791 字节；ZIP 内 `.so` 数据起始偏移均为 4096，extra 字段长度 1229 = 4096 对齐的填充量）。`--page-size 8192` / `16385` 均正确报 CLI-001 错，说明解析与校验生效，但 16384 的取值未落到产物上。源码链路表面完整（`cmd_build.cpp:176` 解析 → `driver.cpp:754 set_page_size` → `packaging.cpp:120 ZipEntrySpec{…, 0, page_size_}` → `zip_writer.cpp:220` 按 alignment 填 extra），二进制 `--version` 报 `37924f8` 与主仓 HEAD 一致。**已证实（黑盒）：当前 tiecc 二进制中 `--page-size 16384` 不生效**；根因未定位（未决，见总表）。另注意：该旗标只控制 APK 内 `.so` 的 ZIP 条目对齐，**不控制 ELF LOAD 段对齐**——即使它生效，也不能使 `.so` 通过 AOSP 的 ELF 对齐检查。

**结论（已证实，主机证据 + 官方文档）**：当前 `.so`（LOAD Align 0x1000）**不符合** AOSP 的 16KB ELF 对齐检查；RELRO 部分合规。用户真机 NX789J（Android 16、SDK 36）能正常加载，说明该机运行在 4KB 页模式（AOSP：16KB 是按设备配置的，4KB 页设备不受影响）；4KB 对齐在 16KB 页设备上加载是否安全——按 AOSP 文档的表述，答案是否定的（须重建为 16KB 对齐），其机制是加载器按页粒度映射段，`p_align < 页大小` 时段映射无法对齐。

**结论（倾向判断，须真机验证）**：首轮自写链接器取 4KB 还是 16KB，倾向 **16KB**（`Align 0x4000`，`p_offset` 与 `p_vaddr` 按 16KB 对齐，RELRO 末地址保持 16KB 对齐——当前 `.relro_padding` 机制已满足后者），理由：(a) bridge2-demo 的 targetSdk 已是 35，AOSP 的 Play 合规线已覆盖；(b) 16KB 对齐的 `.so` 在 4KB 页设备上同样可加载（对齐要求是“至少”，大对齐兼容小页），反之不成立；(c) NDK r28+ 将默认 16KB，tiecc 自写链接器无须跟随 r27c 的 4KB 默认。但“16KB 对齐产物在 NX789J 上加载与演示全过”仍须真机验证（该机若为 4KB 页，则只能证不坏、不能证 16KB 页上能跑；16KB 页设备的最终验证须 16KB 模拟器或真机）。

---

## ⑥ `.symtab` 有无与构建旗标

**方法**：同一演示（bridge2-demo，`examples/bridge2-demo`，min_sdk 26 / target_sdk 35）用主仓 tiecc 以 4 种组合构建（产物放 `/tmp/l0/b6-*`，未动主仓）：默认（debug + strip）、`--release`、`--no-strip`、`--release --no-strip`；`readelf -S` 查 `.symtab`。环境变量 `TIECC_STDLIB` 与 `TIEDIRECT_RUNTIME_C` 均设，显式传 `--android-jar ~/workspace/aster-tiecode-plugin/tools/android.jar`。`--release` 须 `--keystore` + `--key-alias`（PKG-421）；所用密钥为工程自带的调试密钥 `examples/bridge2-demo/.tie/debug.keystore`、别名 `tie-debug`、口令为空（`cmd_new.cpp:91 save_keystore(…, "")`；口令 `tiecc-debug` 试过，报 PKG-423 解密失败，属 JKS 回退路径的口令，非 TIEKEY1 口令）。

**关键输出**：

| 组合 | APK 大小 | `.so` 大小 | `.so` SHA-256 | 节数 | `.symtab` | `.debug_*` |
|---|---|---|---|---|---|---|
| 默认 debug + strip | 225,791 | 188,408 | `3e9474bc…` | 25 | 无 | 无 |
| `--release` + strip | 218,451 | 188,408 | `3e9474bc…`（与默认**逐字节相同**，`cmp` 通过） | 25 | 无 | 无 |
| debug + `--no-strip` | 265,359 | 227,976 | `a67c2376…` | 30 | 有 | `.debug_line`（0xeb3）、`.debug_info`（0x13b4）、`.debug_abbrev`（0x1d） |
| `--release` + `--no-strip` | 258,019 | 227,976 | `a67c2376…`（与 debug no-strip **逐字节相同**） | 30 | 有 | 同上 |

**结论（已证实）**：

1. `.symtab` 有无**只由 `--strip` / `--no-strip` 决定**（build-apk 默认 `--strip`）。`--strip` 时 llvm-strip `--strip-unneeded`  removes `.symtab` 与 `.debug_*`，节数 25；`--no-strip` 时保留，后端发出的 DWARF（`.debug_line` / `.debug_info` / `.debug_abbrev`）与 `.symtab` / `.strtab` 全部保留，节数 30。设计稿附录 B 第 11 条的疑问至此有答案：不是“debug 就有符号表”，是 strip 旗标控制。
2. `--release` 对 `.so` **无任何影响**：release+strip 与 debug+strip 的 `.so` 逐字节相同（动态段 `diff` 也相同）；release+no-strip 与 debug+no-strip 的 `.so` 逐字节相同。APK 大小的差异（218,451 vs 225,791）只来自签名/证书部分。也就是说，当前 tiecc 的 `--release` 不改变原生 `.so` 的优化级别与调试信息（只影响打包签名身份）。S4-L-8 的事实依据：自写链接器按“strip 旗标”处理 `.symtab` 即可，debug/release 不必分流。
3. `--no-strip` 产物的 `.symtab` 是 ③⑧ 的关键旁证：它按名确认了 `__on_dlclose`（0x14890）、`__on_dlclose_late`（0x148a8）、`init_have_lse_atomics`（0x2c110）、`__init_cpu_features`（0x2c744）、`__emutls_unregister_key`（0x2bfd4）、`__aarch64_ldadd4_relax`（0x2c0e0）、`__aarch64_have_lse_atomics`（`.bss` 0x5bf58）与 4 个 `__emutls_v.*` / `__emutls_t.g_td_env`（0xfc98）的身份与地址。

---

## ⑦ `td_runtime.o` 的 UND × API 级

**方法**：现行流程编译一份 `td_runtime.o`（`aarch64-linux-android26-clang -c -fPIC -O2 src/runtime/td_runtime.c`，228,544 字节，ET_REL，18 节；仅有 `-Wtautological-pointer-compare` 警告两处：`:1999` `ANativeWindow_setBuffersGeometry != NULL`、`:2015` `ANativeWindow_getWidth/getHeight != NULL`，与探针无关）；`readelf -s` 列全部 UND；逐个查 NDK sysroot stub（API 21…35，`sysroot/usr/lib/aarch64-linux-android/<api>/{libc,liblog,libandroid}.so` 的 `.dynsym`）。

**关键输出**：

- `td_runtime26.o` 的 UND 共 **95 个**（具名）：30 个后端提供（`__td_jni_class_0..12`、`__td_jni_method_0..12`、`__td_string_table[_count]`、`__td_js_methods[_count]`，其中后 4 个为 WEAK UND）+ 2 个 compiler-rt（`__emutls_get_address`、`__aarch64_ldadd4_relax`，见 ⑧）+ **63 个外部符号**（libc 40、libandroid 22、liblog 1）。
- 63 个外部符号的 API 级矩阵（逐个核对 stub `.dynsym`）：**API 21 至 35 每一级均为“全部可归属、无剩余”**——libc 40、liblog 1、libandroid 22 在每一级都存在。`AInputEvent_getType` 归属 `libandroid.so`（API 26 stub 核对：`libc.so` 0 处、`libandroid.so` 1 处），不在 libc。
- **附带发现（设计稿 §7.1 订正）**：`td_runtime.c` 把 `ALooper_*` / `AInputQueue_*` 等声明为 `__attribute__((weak))`（:100–119），但编译出的 `.o` 中这 22 个符号全部是 **GLOBAL（强）UND**，不是 WEAK。根因已定位：`td_runtime.c` 在 :57–60 先 `#include <android/input.h>` / `<android/looper.h>` / `<android/native_activity.h>` / `<android/native_window.h>`，NDK 头文件已将这些函数声明为强符号；其后的弱重声明不改变已声明符号的绑定（先声明者为准）。最小复现已验证：仅有弱声明时 clang 产 WEAK UND（`weaktest.o`：`ALooper_forThread` WEAK UND）；加上 `!= NULL` 比较仍保持 WEAK；只有“先有强声明、后有弱重声明”才翻转为 GLOBAL。成品 `.so` 中 22 个符号同样为强 UND。因此设计稿 §7.1“弱声明以容忍旧 API 级缺失”在构建产物层面**不成立**——旧 API 级缺失这些符号时 dlopen 仍会失败（所幸这 22 个符号在 API 21 stub 中已全部存在，矩阵无缺口，该风险当前无实际触发点）。

**结论（已证实）**：**一份 `td_runtime.o` 覆盖全部 API 级（21…35），无需按 API 级分档**——就外部符号存在性而言。分档的唯一潜在动因是弱声明失效（上条），但因 22 个符号自 API 21 起即存在，该动因不成立。§7.3 默认假设“一句话就够”成立。

---

## ⑧ `__emutls_get_address` 的来源

**方法**：`td_runtime.o` 与后端分别查 UND / 引用；查 compiler-rt builtins 归档（279 个成员）谁定义它；查成品 `.so` 中它的形态。

**关键输出**：

- **引用方是 `td_runtime.o`，不是后端**：`td_runtime26.o` 中 `__emutls_get_address` 为 GLOBAL UND，有 **120 处 `R_AARCH64_CALL26`** 引用；后端源码 `src/backend-aarch64/` 与 `src/ir/` grep `Thread_local|__thread|emutls|\.tls` 为 0 条；后端不发 TLS 节（设计稿 §3.1 无 `.tls`）。`td_runtime.c` 有 4 处 `static _Thread_local` 变量（`:276 g_last_jni_error`、`:284 g_td_env`、`:1631 g_td_env_attached`、`:6077 g_td_thread_home`）——**设计稿 §7.1“无 `__thread`”不准确**：无 `__thread` 拼写，但有等价的 C11 `_Thread_local`（4 处）。
- **编译器行为**：NDK clang 对 Android 目标默认用仿真 TLS（emulated TLS）：每个 `_Thread_local` 变量生成一个 32 字节的 `__emutls_v.<var>` 控制块（在 `.data` 中，4 个）与一个 `__emutls_t.<var>` 模板（在 `.rodata` 中，`__emutls_t.g_td_env` 在 0xfc98，8 字节）；每次访问先 `ADRP+ADD` 取控制块地址、再 `BL __emutls_get_address`。成品 `.so` 的 `.data`（0x98 字节）与 `td_runtime.o` 的 `.data` 大小完全一致，旁证后端无 `.data` 贡献、4 个控制块全出自 runtime。
- **定义方是 compiler-rt**：`libclang_rt.builtins-aarch64-android.a` 的 `emutls.c.o` 定义 `__emutls_get_address`（WEAK，492 字节）；成品 `.so` 中它正是 **WEAK DEFINED、492 字节**（b2n 0x2bde8、wvn 0x23904），与 `emutls.c.o` 的定义逐项吻合（绑定 WEAK、大小 492）。`emutls.c.o` 的 UND 为 13 个 libc 符号（`pthread_getspecific/setspecific`、`pthread_key_create/delete`、`pthread_once`、`malloc/realloc/free`、`memcpy/memset`、`abort`、`pthread_mutex_lock/unlock`），其中 6 个新符号进入成品 `.so` 的 `@LIBC` 集（见 ② 的分解）。
- **连带**：`td_runtime.o` 另有 2 处 `CALL26` 引用 `__aarch64_ldadd4_relax`（outline 原子操作，LSE 检测的另一半）；定义方为同一归档的 `outline_atomic_ldadd4_1.S.o`（48 字节，GLOBAL HIDDEN；成品 `.so` 内 0x2c0e0，nostrip `.symtab` 确认）。该引用链还会拉入 `aarch64.c.o`（`__aarch64_have_lse_atomics` 的定义方，见 ③）。

**结论（已证实）**：自写链接器**须处理 emutls**，处理方式（二选一，均为已验证可行的形态）：(a) **随 runtime 附带**：把 `emutls.c.o`（及 `outline_atomic_ldadd4_*.S.o`、`aarch64.c.o` 等被引用拉入的 compiler-rt 成员）当作链接输入，与 `td_runtime.o` 同等对待——即自写链接器须实现“归档按需拉成员”规则（与设计稿 §3.3 预编 `.a` 的规则相同：只拉提供当前未解析符号的成员）；(b) **链接器合成**：自写链接器自己生成 `__emutls_get_address` 与 `__aarch64_have_lse_atomics` 的实现（约 500 字节代码 + pthread key 管理），不依赖 compiler-rt 归档。推荐 (a)，因 (b) 须复刻 emutls 的线程 key 生命周期语义（`pthread_key_create` / `pthread_setspecific` / 析构），且 `__emutls_get_address` 的 WEAK 绑定与 492 字节实现已有现成件。另：`td_runtime.c` 的 4 个 `_Thread_local` 若未来改写为显式 pthread TLS，emutls 依赖即消失，但那是 §7.2 (a) 改写成 `.t` 时的事，不属首轮。

---

## 设计稿订正清单（本探针发现的与实测不符处）

| # | 设计稿位置 | 原表述 | 实测订正 |
|---|---|---|---|
| D1 | §2.2 E-11、附录 B 第 3 条 | `.init_array` / `.fini_array`“各 16 字节（1 条目）” | 各 16 字节 = **2 条目**（fini：`__on_dlclose` + `__on_dlclose_late`；init：`init_have_lse_atomics` + `__init_cpu_features`） |
| D2 | §2.2 E-11、附录 B 第 3 条 | 两条目“来源不明” | 来源已确定：fini 全出自 `crtbegin_so.o`，init 全出自 compiler-rt `aarch64.c.o` |
| D3 | 附录 B 第 8 条、§4.4 | `.note.android.ident`“是 lld 生成的” | note 来自 `crtbegin_so.o` 输入件，与成品逐字节相同；lld 在无 crtbegin 时不产生 note |
| D4 | §4.3 | “`.data.rel.ro` 内的 ABS64：目标在 `.so` 内 → RELATIVE” | 实测：指向**具名全局符号**的表项保留符号化 `R_AARCH64_ABS64`（b2n 99 条：73 条指 `.text` 函数、26 条指 `.bss` 的 `__td_jni_*`）；只有匿名/节内目标（字符串指针、init/fini、`g_td_ui_post_fn`、emutls 模板指针）用 RELATIVE |
| D5 | §7.1 | “无 `__thread`” | 无 `__thread` 拼写，但有 4 处等价的 C11 `static _Thread_local`（:276、:284、:1631、:6077），是 emutls 的唯一来源 |
| D6 | §7.1 | “把 `ALooper_*` / `AInputQueue_*` 声明为 `__attribute__((weak))`，以容忍旧 API 级缺失” | 弱声明被 :57–60 的 NDK 头文件强声明覆盖，产物中 22 个符号为强 UND；旧 API 级容忍在构建产物层面不存在（但 22 个符号自 API 21 起即存在，无实际缺口） |
| D7 | §5.4 / §2.2 E-6 | “实测 99 条 ABS64 即此类（GLOB_DAT）在 `.rela.dyn` 内的形态” | 99 条 ABS64 已逐条核对：无一指向未定义符号，全部指向已定义全局（见 ① E-6），不是 GLOB_DAT 的形态；GLOB_DAT 另有 31 条（`__td_*` 数据符号） |

---

## 结论总表（三档）

### 已证实（主机证据）

1. §2.2 等价清单 E-1–E-14 逐项有实测依据；4 个 `.so` 的程序头（10）、节（25，同名集合）、动态段（27 条）、NEEDED（4 条同顺序）、重定位类型集（4 类）、无 SONAME / 无 SysV HASH / 无 `.symtab` 全部一致；差异只在随内容的条数与地址（重定位条数、`.so` 大小、dynsym 数）。
2. `DT_NEEDED` 四条逐条有符号依据，唯 `libdl.so` 无任何符号引用、系 NDK 驱动默认带入（重链实验复现）。
3. `.init_array` / `.fini_array` 来源已完全确定（fini ← `crtbegin_so.o` 两节合并；init ← compiler-rt `aarch64.c.o` 的 `.init_array.90`）；`td_runtime.c` 与后端均无贡献；`__cxa_atexit` 注册路径存在但无调用者。
4. `.note.android.ident` 来自 `crtbegin_so.o`（逐字节相同），不是 lld 生成；不带 note、不带 fini 的 `.so` 是 NDK 自身链接路径的合法输出（`-nostartfiles` 重链，9 程序头、25 动态项）；VERNEED 只牵连 52 个 `@LIBC` 符号，省掉须连带省 `VERSYM`。
5. 4 个 `.so` 的 LOAD Align 全为 `0x1000`；按 AOSP 官方检查，LOAD 对齐不合规，RELRO 合规（末地址 0x30000，`% 0x4000 == 0`）；`--page-size 16384` 在当前 tiecc 二进制中不生效（3 次构建逐字节相同），且该旗标只管 ZIP 对齐、不管 ELF 对齐。
6. `.symtab` 有无只由 `--strip` / `--no-strip` 决定；`--release` 对 `.so` 逐字节无影响（debug 与 release 的 `.so` 在 strip / no-strip 两档下分别逐字节相同）。
7. 一份 `td_runtime.o`（API 26 编译）覆盖全部 API 级 21…35：63 个外部 UND 符号在每一级 stub 中全部可归属，无剩余。
8. `__emutls_get_address` 的引用方是 `td_runtime.o`（120 处 CALL26，源于 4 个 `_Thread_local` 变量），定义方是 compiler-rt `emutls.c.o`（WEAK，492 字节，与成品 `.so` 中的定义一致）；后端无任何 TLS 引用。

### 倾向判断（须真机验证）

- T1（③）：自写链接器缺省 crtbegin 与 `aarch64.c.o` 的 init/fini 时，真机加载大概率仍正常（LSE 检测缺省走 LL/SC 回退；fini 缺省只泄漏 emutls key；`__cxa_atexit` 路径无调用者）。须真机验证：无 init/fini 的包上真机跑演示（V-L-3/V-L-4 口径）。
- T2（④）：note 与 VERNEED 均可省（lld 无 crtbegin 时的合法输出 + bionic 忽略符号版本）。须真机验证：无 note / 无 VERNEED 的包上真机加载并跑演示；并观察加载器是否用 note 的 sdk 字段做兼容分支。
- T3（⑤）：首轮取 16KB 对齐（`Align 0x4000`）而非 4KB。须真机验证：16KB 对齐产物在 NX789J（4KB 页）上加载与演示全过；16KB 页设备上的最终验证须 16KB 模拟器或真机。
- T4（②）：`libdl.so` 改为“引用驱动”（有 `dlopen` 系引用才记 `DT_NEEDED`），即自写链接器默认不记。须真机验证：去掉 `libdl.so` 的包加载与演示全过（主机上无法证明加载器对缺失 NEEDED 的容忍度——虽然该库无任何引用，风险极低）。

### 未决（阻塞点）

- U1（⑤ 附带）：`--page-size 16384` 在当前 tiecc 二进制（`37924f8`，与 HEAD 一致）中不生效，根因未定位。源码链路（解析→`set_page_size`→`ZipEntrySpec`→extra 填充）经逐行核对无误。建议后续：在 /tmp 复制一份主仓源码重建 tiecc 排查（本探针未动主仓构建，故未做）；在此之前不要依赖该旗标做 16KB ZIP 对齐。
- U2（⑥ 附带）：`--release` 对 `.so` 逐字节无影响——是设计如此还是 release 优化未接线，须设计方确认（不影响 L-0 结论：自写链接器按 strip 旗标处理 `.symtab` 即可）。
- U3：全部“须真机验证”项（T1–T4）均待用户在 NX789J 上执行；主机上已做到极限，无 Android 动态链接器可用。

## 须真机验证的事项（汇总，供父代理排期）

| # | 验证内容 | 产物（主机已备好） | 判据 |
|---|---|---|---|
| V-T1 | 无 init/fini 的 `.so` 加载 | `relink-nostartfiles.so`（无 note、无 fini、有 init；或由自写链接器出无 init/fini 版） | 加载成功、演示全过 |
| V-T2 | 无 note / 无 VERNEED 的 `.so` 加载 | `b2n-nonote2.so`（note desc 清零副本；VERNEED 版须重链） | 加载成功、演示全过；与有 note 版行为一致 |
| V-T3 | 16KB 对齐 `.so` 加载 | 待自写链接器出 16KB 版（当前 NDK 链出只有 4KB 版） | NX789J 上加载与演示全过；16KB 页设备/模拟器上加载 |
| V-T4 | 去掉 `libdl.so` 的 `.so` 加载 | 待自写链接器出无 `libdl.so` 版 | 加载成功、演示全过 |

## 附录：关键命令与产物

```sh
# ① 全量 dump（4 个 .so）
unzip -p <apk> lib/arm64-v8a/*.so > x/<n>.so
readelf -a x/<n>.so
~/workspace/aster-tiecode-plugin/tools/ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-objdump -d --no-show-raw-insn x/<n>.so

# ② UND 归属
readelf --dyn-syms -W x/<n>.so | grep UND
# stub 核对：readelf --dyn-syms -W $SYS/<api>/{libc,liblog,libandroid}.so

# ③ 输入件检查
readelf -S -W $SYS/26/crtbegin_so.o            # .fini_array.0 + .fini_array，无 .init_array
readelf -r -W $SYS/26/crtbegin_so.o            # fini 目标 .text+0x18 / .text+0x0
ar x libclang_rt.builtins-aarch64-android.a    # 279 成员；仅 aarch64.c.o 有 .init_array

# ④ 重链（无 note / 无 fini）
aarch64-linux-android26-clang -shared -nostartfiles -fPIC td_runtime26.o -llog -landroid -o relink-nostartfiles.so

# ⑤ 对齐
readelf -l -W x/<n>.so | grep LOAD             # Align 0x1000
# AOSP：https://developer.android.com/guide/practices/page-sizes（2026-12-10 抓取）

# ⑥ 四档构建（产物 /tmp/l0/b6-*）
export TIECC_STDLIB=~/workspace/projects/TieDirect/stdlib
export TIEDIRECT_RUNTIME_C=~/workspace/projects/TieDirect/src/runtime/td_runtime.c
tiecc build-apk --project ~/workspace/projects/TieDirect/examples/bridge2-demo --out /tmp/l0/b6-<n> \
  --carrier native [--release --keystore <工程>/.tie/debug.keystore --key-alias tie-debug] [--no-strip] \
  --android-jar ~/workspace/aster-tiecode-plugin/tools/android.jar
readelf -S -W x/<n>.so | grep -E "symtab|debug_"

# ⑦ td_runtime.o
aarch64-linux-android26-clang -c -fPIC -O2 ~/workspace/projects/TieDirect/src/runtime/td_runtime.c -o td_runtime26.o
readelf -s -W td_runtime26.o | grep UND

# ⑧ emutls
readelf -r -W td_runtime26.o | grep -c __emutls_get_address   # 120
readelf -s -W rt/emutls.c.o | grep __emutls_get_address       # WEAK DEFINED 492
```

主机中间产物（`/tmp/l0/`，探针结束即为临时件，不随报告归档）：`dump-*.txt`（4 份 `readelf -a`）、`td_runtime26.o`、`relink-nostartfiles.so`、`b2n-nonote.so` / `b2n-nonote2.so`、`b6-default|release|nostrip|rel-nostrip|16k`（5 份 tiecc 构建）、`rt/` 与 `rtall/`（compiler-rt 归档解包）、`weaktest*.o`（弱声明最小复现）。
