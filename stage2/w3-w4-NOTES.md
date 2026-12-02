# W3+W4 进度记录（原生/运行时组，第 2 阶段）

分支 `stage2-dex-permissions`（基底 5e34da4）。不提交、不推送；`stage2/STAGE2-REPORT.md` 不动；`src/cli/*` 不动。

## 状态

- W3（原生接线：D-BE-12 缓存槽 + wrapper 输入泵 + `Java_*` 转发器）与 W4（事件分发器做实 + TD-F-312）实现完成，套件全绿（见“验证”）。
- 全量 `python3 tests/run_all.py` 已跑（结果见“验证”）。

## 改动文件

| 文件 | 改动 |
|---|---|
| `src/runtime/td_jni_cache.h`（新建） | 槽位契约：8 个固定槽 id 0–7，`TD_JNI_CACHE_COUNT=8`；`bind<N>` 槽位从 8 起 |
| `src/runtime/td_runtime.h` | 分发器契约注释；`JNI_OnLoad`、`td_jni_env`、`td_jni_init_cache`、缓存读接口；输入泵 API；三个 `td_on_*` 转发器；16 槽请求表 + 单接收器 API |
| `src/runtime/td_runtime.c` | 真分发器（256 表，upsert、末注册胜出、TdArray 解包、最多 7 参）；完整 JNI 层（表索引直读、`JNI_OnLoad`、env 缓存、缓存填充）；输入泵（`td_input_init` + 队列创建/销毁 + `td_on_input`，BACK-down 一次 finish）；`td_set_activity_handle`（全局 + 尽力写 `mNativeHandle`）；请求表 + 接收器；三个转发器（转换失败仍发事件、未知 code 丢弃） |
| `src/backend-aarch64/elf_writer.h` | `kRelocJump26 = 282` |
| `src/backend-aarch64/isel.h`、`isel.cpp` | `CodeBuffer::b_symbol`（`0x14000000` + JUMP26 重定位） |
| `src/backend-aarch64/jni_calls.h`、`jni_calls.cpp` | `collect_jni_cache_site_ids`（扫描 `bind<N>:`，得 `TD_JNI_CACHE_COUNT + N`，排序去重） |
| `src/backend-aarch64/aarch64_backend.h` | `set_app_package()` + `app_package_` 成员（默认空 = 不发转发器） |
| `src/backend-aarch64/aarch64_backend.cpp` | wrapper 接线（见下）；`Java_*` 转发器发射；`.bss` 缓存槽发射；`.data.rel.ro.tdinputcbs` 指针表；`Java_*` 进 `exported_symbols` |
| `src/packaging/linker.cpp` | 共享库 NDK 链接加 `-landroid`（照 `HasLibLog` 的探针写法，`HasLibAndroid`） |
| `src/sema/sema.cpp` | 方法体内事件块报 TD-F-312（文案含“移到类体”） |
| `src/hir/hir_builder.cpp` | 删 `lower_stmt` 尾部的事件块静默丢弃分支（改置 `failed_ = true`；尾部只可能走到事件块——其余 12 种语句都有分支） |
| `tests/backend-aarch64/test_backend.cpp` | `test_stage2_native_wiring`：`collect_jni_cache_site_ids` 单测、16 个缓存槽、指针表、wrapper 重定位 + `sub/add sp,#16`、有/无 `__td_init`、3 个 `Java_*` 单字 `B` 桩 + `_1` 转义 + 无包名无 `Java_*` |
| `tests/backend-aarch64/run_tests.py` | `ALLOWED_UNDEFINED` 加 libandroid 11 个符号 + libc 的 `memcmp`、`__stack_chk_guard`、`__vsnprintf_chk`（运行时新用）；readelf 断言（`td_input_init`、`td_set_activity_handle`、回调表、缓存槽、无包名无 `Java_*`、新节） |
| `tests/backend-aarch64/expected/*.txt` | golden 重生成（只含 wrapper 变大 0x28→0x64、新节/新符号、符号索引重编号） |
| `tests/sema/test_sema.cpp` | `test_event_block_in_method_body`（TD-F-312 + 文案含“移到类体”） |
| `tests/runtime/`（新建） | `run_tests.py` + `test_runtime.c`：假 JNI 表 + 强 libandroid 桩 + 16 个 `__td_jni_*` 全局定义；分发器、JNI 缓存、输入泵、转发器、请求表 |

## 关键决策（已定，不再改）

- **转发器 = 单条 `b <helper>`**：JNI 参数已按 AAPCS64 顺序落在 x0–x5，与 `td_on_*` 签名一致；全部转换放 `td_runtime.c`。后端编码器无 GOT 加载，做完整 JNI 转换不现实。
- **输入泵回调双处赋值且幂等**：wrapper 发机器码写 `callbacks+88/+96`（经 `.data.rel.ro.tdinputcbs` 指针表 ABS64 重定位，`cbz x0` / `cbz callbacks` 守卫，qemu 桩 activity=0 不崩）；`td_input_init` 在 C 里重赋同一对。运行时不依赖 wrapper 也能正确。
- **分发器**：256 表、键 `(handle, class_name, event_no)`、upsert、满表 `td_panic`（设计：编译器 bug）；`td_event_fire` 按 `(handle, event_no)` 找最近注册；无注册记警告返 0。参数是 `TriggerEvent` 建的 `TdArray*` 包，解包成 `(handle, s0..s6)`，最多 7 个事件参数；整数/指针/文本/布尔直通，浮点以原始位进整数寄存器（文档化限制）；void 处理器的 x0 未定义，调用方须忽略 void 事件返回值。
- **缓存槽成对命名**：设计 §1.2.3 的单数 `__td_jni_cache_<n>` 装不下一对（类，方法），按 `jni_calls.h` 的 C-N39 成对 `__td_jni_class_<n>` / `__td_jni_method_<n>`。固定表 8 项（§3.3 的 9 项减去包相关的载体项）；`CallBinding` 站点槽位从 8 起，站点槽位只在 CallBinding lowering 落地后才物化（isel 目前仍拒 CallBinding）。
- **JNI_OnLoad 在 `td_runtime.c`**：存 `JavaVM*`、调 `td_jni_init_cache()`、返 `JNI_VERSION_1_6`。不调 `__td_init_all`——它不存在（第 1 段遗留缺口，见歧义 (e)）。
- **宿主 libandroid 弱引用**：非 Android 下 `td_runtime.c` 弱声明 + NULL 检查，无桩链接、泵空转；Android 用 NDK 头强引用。后果：宿主 `.so` dynsym 会出现弱未定义 libandroid 符号，`ALLOWED_UNDEFINED` 已按名放行；链接器对 NDK 共享库链接加 `-landroid`。
- **`Java_*` 与 `--gc-sections`**：APK 构建开 `--gc-sections`，根只有 `ANativeActivity_onCreate` + `gc_keep`。后端把 `Java_*` 列进 `ObjectFile.exported_symbols`；驱动须把它们加进 `LinkOptions.gc_keep`（见“集成点”，驱动改动不由本组做）。

## 本轮挖出的 bug（已修）

- `collect_jni_cache_site_ids` 初版把符号形当成 `bind3:` 解析，漏了尖括号，`bind<3>:` 全被跳过（探针 `count=0`）；测试抓到后改成 `bind<` + 数字 + `>:` 解析。修后探针 `count=2 9 11`。

## 设计歧义（请总协调员在集成时裁决，不要直接改代码）

- (a) 槽位命名：成对 vs 设计单数（见决策）。
- (b) `td_event_fire(handle, event_no)` 跨基类/派生类同号事件冲突：事件号是类内编号，同一实例上基类事件与派生类同号事件共享 `(handle, event_no)`，只能末注册胜出。要根治须把类名传进 fire，或按继承链编号。
- (c) S2-N27 “void 事件返 0”在运行时无法区分：注册表不带返回类型，void 处理器的 x0 是后端未清零的残值。
- (d) 事件参数是 `TdArray*` 包，不是 §1.4 的 `TdEventArgs` 逐事件 C 结构。
- (e) 第 1 段设计 §4.7 假设的 `__td_init_all` 不存在；wrapper 改为有 `__td_init` 时直接调本类 `__td_init`。另：第 1 段问候 wrapper 是直接 `td_alloc` 分配实例，从不调 `__td_init`，所以此前事件注册从未对主窗口实例跑过。
- (f) 预分发过的输入事件不 `finishEvent`（native_app_glue 形态）。
- (g) 运行时缓存项只对固定框架表走后端槽位；载体类/`mNativeHandle` 用直接 JNI（经实例 `GetObjectClass`），不走后端槽位。
- (h) **JNI 调用形态不一致**：运行时 `td_runtime.c` 用 varargs 槽 `CallObjectMethod`=34、`CallBooleanMethod`=37（对无参 `getData`/`toString` 与单 String 参数的 rationale 调用均正确）；后端 `jni_calls.h` 注释写的是 A 形态槽 `CallObjectMethodA`=36、`CallBooleanMethodA`=39。两条路径各自自洽，但两张表不要混用——W5/W6 用后端发射器时走 A 形态。
- (i) `td_jni_init_cache` 有 once 守卫：首次填充失败会 `td_panic`，所以“失败后重试”无意义；守卫本身无害。
- (j) 链接问候 `.o` 时 ld 报 `.eh_frame` 无 `.eh_frame_hdr` 表（`error in ...(.eh_frame); no .eh_frame_hdr table will be created`）。第 1 段的 `.o` 同样报，是既有行为，链接仍成功（rc=0），不是本轮引入。

## 集成点（驱动/CLI，总协调员做，不由本组改 `src/cli/*`）

- `src/cli/driver.cpp` 约 291 行（`AArch64Backend backend(*ir_module, &bindings, diags_);` 之后，`manifest_decl` 在 279 行已取到）：加 `backend.set_app_package(manifest_decl.package_name);`。无包名时不发转发器（后端默认）。
- 同函数约 307 行（`link_opts.gc_keep = bo.gc_keep;`）：把 `obj.exported_symbols` 中 `Java_` 前缀的符号追加进 `link_opts.gc_keep`，否则 APK 构建的 `--gc-sections` 会丢掉转发器节。
- W5 契约：`td_request_permission` / `td_register_receiver` / 第 3 段 start-activity 内建须把事件号（sema 按类内声明顺序给）传进 `td_request_register` / `td_receiver_register`——运行时推不出事件号。
- 基线全量跑期间 DEX 组并行删了 `dex_stub.cpp`：我早先那次后台全量（405 通过、1 失败）里的 dex 失败是并行改动中的竞态，不是代码问题；DEX 组随后已把 `run_tests.py`/`test_backend.cpp` 同步到真实 DEX 后端（`test_dex_backend`）。

## 验证

- 后端单测（in-process）：517/517（基线 174；新增 `test_stage2_native_wiring` 约 343 个断言）。`test_dex_backend` 用真实 DEX 后端文件编译。
- 后端外部：43/43（含新 readelf 断言 12 项、golden 5 项、qemu 问候）。
- sema：28/28（基线 27；新增 TD-F-312 一项）。
- 运行时新套件：173/173（分发器、JNI 缓存、输入泵、转发器、请求表）。
- `.so` 导出核对（带包名 `com.example.permissiondemo` 的真实后端 `.o`，临时发射程序在 /tmp，未入库）：
  - 主机交叉链：`aarch64-linux-gnu-gcc -shared greeting_pkg.o td_runtime.o`，`nm -D` 见 3 个 `Java_*`（T）与 `ANativeActivity_onCreate`；libandroid 符号为弱未定义（w）。
  - NDK 链：`aarch64-linux-android26-clang -shared ... -llog -landroid`，`nm -D` 同样 3 个 `Java_*`；`ALooper_prepare`/`ANativeActivity_finish` 为强未定义（U，解析到 libandroid）。
  - qemu 静态桩调 `ANativeActivity_onCreate(0,0,0)`：打印 `你好 TieDirect`，退出 0（新 wrapper 路径：activity=0 时 `td_input_init` 空转、`__td_init` 不存在跳过、`td_set_activity_handle` 存全局后因无 JNIEnv 返回）。
  - 无包名 `.o` 链出的 `.so`：`Java_*` 数量为 0。
- 全量：`python3 tests/run_all.py /tmp/tiedirect-s2-native/src/cli/tiecc`（约 4 分钟），结果见回报。
- 构建 0 警告：`tiecc` 重建（cmake --build）无 warning；`td_runtime.c` 主机 gcc 与 NDK clang 均干净；测试二进制均 `-Wall -Wextra -Werror`。
- 版本仍是 `tiecc 0.0.1-dev (IR v1, 5e34da4)`。

## 未做 / 主机上无法验

- 真机 V4（返回键退出）与 V6 是 W12 的事；主机无设备输入，本轮不写“已验证退出”。输入泵的验收以运行时套件（假 looper/队列/事件脚本）+ wrapper 接线检查为准。
- 未提交、未推送；未改 `stage2/STAGE2-REPORT.md`、`src/cli/*`。
