# 预编 runtime 件（L-5，S4-L-4 选 (b) 首轮）

`td_runtime.o` 与 `libtd_rt_builtins.a` 是随 tiecc 附带的预编件，
用户侧永远不编它们；`src/runtime/td_runtime.c` 改动后，须按下面命令
重编并随新版 tiecc 一起发布。版本绑定：本文件入 git，`tiecc --version`
的 git hash 间接覆盖本文件（含下面两个 SHA-256）。

## td_runtime.o

- 来源：`src/runtime/td_runtime.c`（本仓）
- 重编命令（NDK r27c，`~/workspace/aster-tiecode-plugin/tools/ndk`）：
  `aarch64-linux-android26-clang -c -fPIC -O2 src/runtime/td_runtime.c -o src/runtime/td_runtime.o`
- API 级：编译用 API 26；一份 `.o` 覆盖 API 21–35（L-0 ⑦ 结论：
  63 个外部 UND 符号在每一级 stub 中全部可归属，无需按 API 级分档）。
- 必须是 NDK clang 件（仿真 TLS）：重定位总数 4523 条；6 种新增类型
  共 436 条（ADR_GOT_PAGE 63、LD64_GOT_LO12_NC 63、LDST64 185、
  LDST32 76、LDST8 48、LDST128 1）；TLSDESC 0 条；CALL26 →
  `__emutls_get_address` 恰 120 次；GLOBAL FUNC 160 个（含桥第二批
  B2-E4/E5/E6 的 10 个：`td_bridge_next_*` 4、`td_bridge_result_*` 3、
  `td_event_has_handler`、`td_test_reset_timer`、`td_test_timer_started`）。
  旧值（4319/420/150）为 B2-E6 之前的 `.o`，2026-12-10 随本轮重编更新。
- **测试线宿主 gcc 件不发货**：宿主 gcc 编的是真实 TLS（40 条
  TLSDESC），误喂时链接器报 PKG-436。
- SHA-256：
  `24e5ef3b463de9fca54de29851e68f93be494e4b178403accdce58b0b2708553`

## libtd_rt_builtins.a

- 来源：NDK r27c compiler-rt 归档
  `toolchains/llvm/prebuilt/linux-x86_64/lib/clang/18/lib/linux/libclang_rt.builtins-aarch64-android.a`
  中提取的 7 个成员（按需拉取）：
  `emutls.c.o`（定义 `__emutls_get_address`）、`aarch64.c.o`
  （定义 `__init_cpu_features` 等；今天无符号引用它，不会被拉取，
  与 T1“首轮缺省 init/fini”一致）、`outline_atomic_ldadd4_1..5.S.o`
  （`__aarch64_ldadd4_relax` 各变体）。
- 成员的重定位类型全在 13 种支持范围内（emutls.c.o 用 LDST32/64/8，
  aarch64.c.o 用 ADR_GOT_PAGE + LD64_GOT_LO12_NC + LDST64/8）。
- 提取命令（NDK 的 llvm-ar）：
  `llvm-ar x libclang_rt.builtins-aarch64-android.a <成员>` 后
  `llvm-ar rcs libtd_rt_builtins.a <7 个成员>`。
- SHA-256：
  `b84550f269b6da3298ba549c823941c13c4faf713741b8bc4a9b761bf1b92963`

## 查找与环境变量（L-7）

- 归档查找顺序：`TIEDIRECT_RT_BUILTINS_A`（直接指归档文件）→
  `TIEDIRECT_RUNTIME_DIR`（目录下的 `libtd_rt_builtins.a`）→
  可执行文件旁 → CWD 的 `src/runtime/libtd_rt_builtins.a`。
- 有运行时 `.o` 时归档缺失或 SHA-256 不符报 PKG-433；无运行时
  （`"__none__"` 路径）时归档可选，不加载。
- `.o` 的查找顺序相同（`TIEDIRECT_RUNTIME_O` →
  `TIEDIRECT_RUNTIME_DIR` → 可执行文件旁 → CWD），见 L-5 行。

## system_symbols.txt

- 来源：NDK r27c stub `.so`（`toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib/aarch64-linux-android/`），API 21–35 并集（与 V-S10 旧 sysroot 走法的并集口径一致）。
- 生成命令：`python3 tools/gen_system_symbols.py`（只读 stub 的 `.dynsym` 导出符号；交叉核对：与 `aarch64-linux-gnu-readelf --dyn-syms` 逐库一致，API 26：libc 1224 / liblog 8 / libandroid 209 / libdl 9）。
- 内容：1803 行，`libc.so` 1434 / `liblog.so` 18 / `libandroid.so` 339 / `libdl.so` 12；无跨库重叠符号（故链接器决议无需跨库优先级）。
- 用途：自写链接器（§5.2 第 3 步）与 `verify-apk` V-S10 共用；NDK 升级时重生成并随新版 tiecc 发布（与 `.o` 同款版本绑定，加载时验 SHA-256，不符报 PKG-438）。
- SHA-256：
  `d69645cec1bcec37757f6cbf36d4244ff8b3ca96d628ff44f547ffb4eb2fc02b`
