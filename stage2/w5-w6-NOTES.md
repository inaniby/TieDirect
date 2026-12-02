# W5+W6 NOTES — 权限流 + 广播接收器

分支 `stage2-dex-permissions`，基底 7c87bac（W1–W4，全量 1269/1269）。
本轮只改实现与测试，**不提交、不推送、不改 `stage2/STAGE2-REPORT.md`、
不改 `src/cli/*`**。版本仍 `0.0.1-dev`。

## 改动文件清单

| 文件 | 改动 |
|---|---|
| `stdlib/活动.t` | 3 个 `@虚拟事件`（`申请权限完毕` / `获得返回数据` / `获得广播`）+ 4 个方法（`请求权限` / `权限已授予` / `应显示权限说明` / `注册广播接收器`）。方法声明为占位符 `=...`（与 `文本.输出` 同形）：空体非 void 方法会触发 TD-F-308（已实测 4 报错后改回）。 |
| `src/parser/ast.h` | `AstExpr` 增加 `builtin_event_no` / `builtin_request_code` 注解字段。 |
| `src/sema/sema.h` | 增加 `next_permission_request_code_ = 1`（1–65535，满了绕回 1）。 |
| `src/sema/sema.cpp` | `check_call`：方法名在 4 名表内且接收者派生自 活动（先查 `"结绳.安卓.活动"` 再查 `"活动"`）→ `is_builtin_call` + `builtin_name`；`请求权限` 取事件号 `event_number_in_chain(recv_cls, "申请权限完毕")` 并分配请求码；`注册广播接收器` 取 `"获得广播"` 事件号。 |
| `src/hir/hir.h` | `HirExpr` 增加 `builtin_event_no` / `builtin_request_code`。 |
| `src/hir/hir_builder.cpp` | 从 `CallExpr` 复制两个注解字段。 |
| `src/ir/ir_builder.cpp` | `lower_call_expr`：`td_request_permission` / `td_register_receiver` 特判——操作数 = [接收者（含 `check_null`）、显式参数…、const 事件号、（权限另加 const 请求码）]，签名按实际操作数类型构造（`ir_verify` 要求逐操作数类型精确相等）。其余两个 builtin 走通用路径（仅参数）。 |
| `src/runtime/td_runtime.h` | 声明 4 个 builtin + 测试专用 `td_test_reset_receiver`（只清运行时单接收器状态，不向系统注销）。 |
| `src/runtime/td_runtime.c` | 见下节。 |
| `src/manifest/manifest_gen.cpp` | 主 Activity 名切换（P2-3）：`has_code` 时 `包名 + ".TieDirectActivity"`，否则 `android.app.NativeActivity`。改动点：activity 元素、`found_main` 自解析、`components` 跳过、`CheckFragmentNode` 的 MFT-307 重复检查（新增 `main_activity` 参数，两个调用点都更新）。驱动无需改：驱动已在 `generate_manifest_axml` 之前按 `DexFile` 是否为空设置 `manifest_decl.has_code`（`src/cli/driver.cpp:390`）。 |
| `src/packaging/apk_verify.cpp` | **V-S5 修复（全量首轮发现，见“回归”节）**：主 Activity 判定从只认 `android.app.NativeActivity` 改为两形皆认——`android.app.NativeActivity` 或 `<package>.TieDirectActivity`（包名取自清单根节点已解析的 `package` 属性）。其余形状仍不认。`verify-apk` CLI 与打包内存内自验共用此函数，一处修复两处生效。 |

### `td_runtime.c` 新增内容

- JNI 索引：`NEW_OBJECT=28`、`CALL_INT_METHOD=49`、`CALL_VOID_METHOD=61`、`NEW_OBJECT_ARRAY=172`、`SET_OBJECT_ARRAY_ELEMENT=174`（另有已用的 `NEW_STRING_UTF=167`）；文件头注释已按主机 JDK 17 `jni.h` 逐个核对字节偏移（`index × 8`）。运行时用 varargs 槽（34/37）——与后端 A 形态槽（36/39）是两张表，不要混用。
- 工具函数：`td_jni_new_string_utf`、`td_jni_new_object0/1`、`td_jni_new_object_array`、`td_jni_set_object_array_element`、`td_jni_call_int_method`、`td_jni_call_void_method`、`td_jni_call_object_method2`、`td_cstr_from_td`（`TdString` 的 NUL 终止拷贝；分配失败 panic）。
- `td_request_permission`：已授予 → 按 S2-N15 同步触发 `#申请权限完毕(perm, 真, 假)`，不弹窗、不建表项；未授予 → 先入请求表再 `requestPermissions(String[]{perm}, code)`；发请求中任何一步失败 → 删表项、返 0；表满 → logcat `permission queue full`、返 0（S2-N16）。
- `td_check_permission`：`checkSelfPermission` 返回 0（`PERMISSION_GRANTED`）→ 1，否则 0；JNI 异常 → 闭失败返 0。
- `td_should_show_rationale`：`shouldShowRequestPermissionRationale` 直传。
- `td_register_receiver`：接收器类名从运行中 Activity 的运行时类名推导（`Class.getName` → `"<包>.TieDirectActivity"` → `"<包>.TieDirectReceiver"`，两个后缀均为 18 字符）；`NewObject` + 写 `mNativeHandle` + `NewGlobalRef`（`g_td_receiver_obj` 静态持有，Activity 生命周期内有效）+ `IntentFilter(action)` + `registerReceiver`；单接收器检查在前，系统注册成功后才提交表项；重复注册返 0 + logcat。
- 附带修：`req_mid == NULL` 分支不再误记 "permission queue full" 日志。
- 演示权限是 **CAMERA**（S2-N21 已定，未换）。

## 套件结果

| 套件 | 结果 | 基线 |
|---|---|---|
| sema（`tests/sema/test_sema.cpp`：`test_permission_builtins_activity` / `test_permission_builtins_non_activity` + `permission_lib_unit()`） | **30/30** | 28 |
| ir（`tests/ir/test_ir.cpp`：`test_permission_builtin_lowering`，全管线 sema→hir→ir，`verify_ir` 通过，扫描 CallBuiltin 操作数） | **28/28** | 14 |
| runtime（`tests/runtime/test_runtime.c`：`test_permission_builtins()`，fake JNI 扩展新槽位 28/49/61/167/172/174） | **255/255** | 173 |
| manifest（`tests/manifest/test_manifest.cpp`：§3b，主 Activity 名随 `has_code` 切换 + 片段重声明载体主 Activity → MFT-307） | **50/50** | 41 |
| backend-aarch64（`tests/backend-aarch64/test_backend.cpp`：`test_permission_builtin_emit()`，手写 IR 断言 `td_request_permission` / `td_register_receiver` 的 CALL26 重定位） | **523/523** | 517 |
| packaging（`tests/packaging/test_packaging.cpp`：§17b V-S5 负向钉子，8 个 CHECK） | **108/108** | 93（首轮 92/93，见“回归”节） |
| 全量 `python3 tests/run_all.py <tiecc>` | **1390/1390，全绿** | 1269/1269 |

runtime 基线 173 是实测 HEAD 版（`/tmp` 编译运行）；backend 基线 517 是实测 HEAD worktree。外部子套件 backend-aarch64 external：43/0。

## 回归：全量首轮 1374/1375（1 失败）→ 已修

- 首轮全量：1374 通过、1 失败：`packaging: dexapk: build with dex + hasCode=true succeeds`。
- 根因：`src/packaging/apk_verify.cpp` 的 V-S5 自验把主 Activity 名硬编码为 `android.app.NativeActivity`（约 560 行）；W5 按 P2-3 把有 DEX 时的主 Activity 改为 `包名.TieDirectActivity` 后，V-S5 认不出主 Activity，报“缺少 MAIN/LAUNCHER 的主 Activity”，`build_apk` 返回空。`manifest_check`（C1/C5/C9）与 `manifest_gen` 自解析均无此硬编码，首轮排查已排除。
- 修复：V-S5 接受两形（`android.app.NativeActivity` 或 `<package>.TieDirectActivity`），其余形状仍不认（见改动表 `apk_verify.cpp` 行）。
- 钉子：packaging §17b——把载体主 Activity 改名为任意类后重签，断言仅 V-S5 失败且原因是“缺少 MAIN/LAUNCHER 的主 Activity”（签名在改名后算，故 V-S1–V-S4 不受影响；改名用 `read_axml` → 改属性 → `write_axml` 往返）。

sema 断言要点：`请求权限` → `td_request_permission`，事件号 2，请求码按源码顺序 1、2；`权限已授予` → `td_check_permission`，请求码 0；`应显示权限说明` → `td_should_show_rationale`；`注册广播接收器` → `td_register_receiver`，事件号 4；非 活动 接收者 → TD-F-301。

runtime 断言要点：已授予同步触发（返 1、无表项、无 `CallVoidMethod`）；未授予建表项 + `requestPermissions`（`String[1]` + 码 43，`SetObjectArrayElement(array, 0, perm)`），再模拟 `td_on_permission_result` 触发事件并消费表项；发请求中抛异常 → 返 0 且表项已删；表满 16 槽 → 返 0；`checkSelfPermission` 授予/拒绝/异常三态；`shouldShowRequestPermissionRationale` 直传；接收器注册全链路（类名推导、`NewObject`、`mNativeHandle` 写值、全局引用、`IntentFilter` + `registerReceiver` 参数、表项）+ 重复注册返 0 + `td_on_broadcast` 触发 `#获得广播`；NULL 守卫。

问候 `build-apk` + `verify-apk` 通过：42,529 字节（W1/W2 为 35,249；增长来自新运行时代码链进 `.so`），无 `classes.dex`，`hasCode=false`。

## 交 W9：权限/广播平台 API 签名清单（设计 §3.3，6 个类，9 条）

W9 用此表对 `android.jar` 核对绑定；**本轮未读 android.jar**。

| 类 | 方法 | 描述符 | 用途 |
|---|---|---|---|
| `android/app/Activity` | `requestPermissions` | `([Ljava/lang/String;I)V` | 发起权限请求（W5） |
| `android/content/Context` | `checkSelfPermission` | `(Ljava/lang/String;)I` | 查权限授予状态（W5） |
| `android/app/Activity` | `shouldShowRequestPermissionRationale` | `(Ljava/lang/String;)Z` | 永久拒绝判定（W5，S2-N17） |
| `android/content/Context` | `registerReceiver` | `(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;)Landroid/content/Intent;` | 动态注册广播接收器（W6） |
| `android/content/Intent` | `getAction` | `()Ljava/lang/String;` | 读广播动作（W6） |
| `android/content/Intent` | `getData` | `()Landroid/net/Uri;` | 读返回数据 Uri（`#获得返回数据`，W4 已接线） |
| `android/net/Uri` | `toString` | `()Ljava/lang/String;` | Uri 转文本（W4 已接线） |
| `android/content/IntentFilter` | `<init>` | `(Ljava/lang/String;)V` | 按动作构造过滤器（W6） |
| `com.example.<app>.TieDirectReceiver`（载体类，包名随应用） | `<init>` | `()V` | 接收器实例化（W6） |

缓存槽位（`td_jni_cache.h`，W4 定，8 槽）：0 `requestPermissions`、1 `checkSelfPermission`、2 `shouldShowRationale`、3 `registerReceiver`、4 `getAction`、5 `getData`、6 `toString`、7 `IntentFilter.<init>`。接收器 `<init>` 不进缓存（每次注册时 `GetMethodID` 现查）。

## 清单主 Activity 名切换：实现位置与条件

- 位置：`src/manifest/manifest_gen.cpp`（`generate_manifest_axml` 内，`main_activity` 局部变量）。
- 条件：`decl.has_code` 为真 → `package_name + ".TieDirectActivity"`；为假 → `"android.app.NativeActivity"`。`has_code` 由驱动在 `generate_manifest_axml` 之前设置：DEX 非空即真（`src/cli/driver.cpp:390`）。即：**有载体类（DEX 非空）才改名，无 DEX 保持 NativeActivity**。
- `manifest_check.cpp` 的 C5 对 `android/app/NativeActivity` 的豁免未动；`decl.components` 在 `src/sema` / `src/cli` 中无生产者（实践中为空）。

## 集成注意（W7/W8/W9 接口假设与设计歧义）

1. **接收器类名推导**：设计 §3.5 未说明运行时如何得知 `TieDirectReceiver` 类名（运行时不知道应用包名）。本轮实现：`Class.getName` 取运行中 Activity 的运行时类名再换后缀。被否决的备选：编译器传隐藏参数——`IrBuilder` 没有包名（`IrModule.module_name` 可能与 `cfg.package` 分叉；`DexBackend.set_package` 是驱动层）。
2. **接收器全局引用**：设计 §3.5 的“后端 `.bss` 槽”简写未照做——后端不发射此类槽；等效实现为运行时静态 `g_td_receiver_obj`（全局引用，Activity 生命周期内持有）。
3. **请求码分配在 sema**：每调用点一个，源码顺序，1–65535 绕回 1；同一构建内确定性。不在 HIR/IR 分配。
4. **事件号在 sema 算**：`IrClass.events` 只含本类上有处理块/声明的事件（`HirClass.events` 来自 `DefineEventDecl` + `EventBlockDecl`；`@虚拟事件` 不在其中），IR 层查基类无处理块的事件会失败；故事件号用 `event_number_in_chain` 在 sema 期算好，随 builtin 调用下传。
5. **`td_request_permission` / check / rationale 用 `g_td_activity->clazz` 作 Context/Activity jobject**（与 `td_on_permission_result` 内已有的 rationale 调用一致）；handle 是原生对象指针，不是 jobject。
6. **状态机细节**：FIFO 16 槽；已授予同步触发（S2-N15）；永久拒绝 = 拒绝且 `shouldShowRequestPermissionRationale == false`（S2-N17）；未知请求码回调 → logcat 警告 + 丢弃（§3.2/R3）；`grantResults` 0 = 授予、-1 = 拒绝；长度不匹配 → 全按拒绝 + 警告。
7. **广播细节**：仅动态注册（S2-N20），单接收器实例，重复注册返 false + logcat；第 2 阶段无注销 API；`#获得广播` 只带动作，extras 忽略 + debug logcat（S2-N19）；静态 `<receiver>` 第 2 阶段不支持。
8. **`td_test_reset_receiver` 是测试专用 API**，只清运行时表项，不向系统注销；生产代码不得调用。
9. **`td_jni_call_int_method` 在函数指针为 NULL 时返 -1**（闭失败 → 按拒绝处理）。
10. **驱动接线（`src/cli/*` 未改，需总协调员集成）**：本轮未发现必须改驱动的点——`has_code` 已由驱动按 DEX 设置；载体触发条件（`#申请权限完毕` / `#获得返回数据` 或 `request_permission` / `check_permission` / `should_show_rationale` 绑定引用 → Activity；`#获得广播` 或 `register_receiver` → Receiver；无 → 空 CarrierSet、无 DEX）由 W1/W2 的 `build_carriers` 承担，本轮未改触发逻辑。**但须核对**：`stdlib/活动.t` 新增的 4 个方法名与 3 个事件名是否已被 `build_carriers` 的触发扫描识别（W1/W2 的扫描按方法/事件名匹配；若扫描表是硬编码旧名单，需把新名加进去，否则用了权限 API 的程序可能不出 DEX）。
11. **主机未真验**：无设备、无系统广播，权限弹窗与广播流程未在真机验证；真机 V1–V7 是 W12 的事。本轮验收 = 套件 + 状态机单测 + 接线检查。
12. D-INT-30 教训已遵守：三张独立 opcode 表；`return-object` 是 `0x11`，`return-void` 是 `0x0e`；新增 JNI 索引均对主机 JDK 17 `jni.h` 逐个核对。
