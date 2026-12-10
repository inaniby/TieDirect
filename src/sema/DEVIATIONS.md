# A2 路偏差登记（语义分析 + HIR + IR）

> 与 `stage1/STAGE1-DESIGN.md`（权威）及上级任务指令的偏差。凡设计稿内部
> 自相矛盾处，登记所选的解释。凡上级任务与设计稿不一致处，以上级任务为准。

## 语言与构建

- **D-01** 实现语言 C++17（设计 §0 写 C++20，上级任务定 C++17，以 C++17 为准）。
- **D-02** 无 Arena：所有权用 `std::unique_ptr`。`Sema` / `HirBuilder` 构造
  签名与设计草图不同（无 `Arena&`；`HirBuilder` 另取 `SymbolTable&`、
  泛型请求表、`BindingTable&`）。`HirBuilder::build()` 返回
  `std::unique_ptr<HirModule>`，`Sema::run()` 返回原地标注的同一棵 AST
 （`AstCompilationUnit*`，出错为 `nullptr`）。
- **D-03** `Diagnostics::first_error()` 返回指针（无错时 `nullptr`），
  设计草图返回引用（空时悬空，故改指针）。

## 临时头文件（待 B / W1 / D 路落地后删除并改指）

- **D-04** 仓内尚无 `src/`（基底 `ae0389c` 只有 `README.md`、`docs/`、
  `stage0-probes/`、`stage1/`），parser / common / binding / manifest
  均不存在。A2 在 `src/sema/` 内自写了临时头文件，均标
  TEMPORARY / PROVISIONAL：`ast.h`（AST + `SourceLoc`/`SourceRange` +
  `Diagnostic`/`Diagnostics`）、`binding_table.h`（只读查询）、
  `ManifestDecl`（暂住 `src/sema/manifest_collect.h`）。字段名与设计草图
  一致，待相关路落地后删除并改指 `common/source_table.h`、
  `common/diagnostics.h`、`parser/ast.h`、`src/binding/binding_table.h`、
  `src/manifest/manifest_decl.h`。

## 语义

- **D-05** 数值转换：第 3 步接受任意数值→数值（含窄化），不只拓宽。
- **D-06** 值输出：第 7 步接受任意非空值 → `文本`。
- **D-07** `#sys<main_pkg>` 的主包：取首文件包名，无包名时取模块名。
- **D-08** 自动订阅集合含 `活动`（视作窗口等价类），设计只列
  窗口 / 组件容器 / 自定义组件。
- **D-09** `@code` 的 `#mem` 绑定方法：`resolved_type` 由 JVM 描述符映射
  得到（非占位）。
- **D-10** 语言判定顺序：先逐层校验值合法性（未知 → TD-F-502，
  `en` → TD-F-505），再做冲突检查（TD-F-509）。一期只有 `zh` 合法，
  故 TD-F-509 在一期实际不可达（两个合法且不同的值不存在）。
- **D-11** 诊断码冲突：附录 A.1 与 §2.4 正文 / B 草案对 TD-F-501–508
  的分配不一致。采用正文 / B 草案（501=接口、502=闭包、503=英文关键字、
  506=顶层语句、507=`@外部Java文件`、508=透传注解）；附录的 502（未知语言
  值）、503（文件声明位置非法）因正文未另用该码而沿用。
- **D-12** 字符字面量类型为 `整数`（i32）。
- **D-13** 空数组字面量 `{}` → `对象` 的数组。
- **D-14** 键值循环挂在 HIR Iter 上（`loop_is_key_value`），IR 再展开为
  迭代器协议 `迭代器()` / `有下一个()` / `下一个()`；`下一个()` 返回的
  对偶对象字段假定为 `键` / `值`（待 stdlib 迭代器协议定稿后核对）。
  列表循环长度：数组用 `array_len`，类用虚方法 `长度()`。
- **D-15** `__td_init` 在每个 `创建` 序列末尾调用（类有 init 函数时）。
- **D-16** 事件触发的返回值在表达式位置被丢弃（NullLit 占位）；语句位置
  触发正常。
- **D-17** 缺失返回检查是浅层的：方法体内任意位置出现 `返回` 即通过
  TD-F-308，非全路径分析。
- **D-18** `@编译条件` 只支持 `真` / `假` / `已定义(X)` / `未定义(X)` 的
  左结合 `且` / `或` 链，无括号。
- **D-19** `创建` 作用于 `@禁止创建对象` 的类报 TD-F-302（设计无专用码）。
- **D-20** getter / setter 方法名取 `取<属性名>` / `置<属性名>`（上级任务），
  设计 §3.8#1 措辞为 `属性读 标题()` / `属性写 标题(值)`，以后者为准的
  表述被任务指令覆盖。

## IR

- **D-21** 文件 id：§3.5 称 0 保留给合成节点，§3.6 示例却以
  `; file 0 = 主窗口.t` 作真实文件。采 §3.6：文件 id 为 0..N-1 的真实文件；
  合成节点继承其语法归属点的位置。`SourceLoc::file` 为无符号数，无 -1
  标记；`verify_ir` 检查 7 为 `file_id < files.size()`。
- **D-22** 显式 `订阅事件()` 在 IR 层降为 Nop：注册集中在 `__td_init`，
  §4.7 的 `call_native` 清单无订阅符号。
- **D-23** `td_event_fire` 的参数打包：无参传空指针；有参以
  `new_array` + `store_elem` 打包为 `对象` 数组。运行时拆包布局为后端约定。
- **D-24** `@code` 调用的 IR 签名是尽力而为：返回类型取片段声明的
  `result_type`（未知时为空）；Tiecode 侧虚调用按方法名 + 参数个数匹配
  虚表槽（片段内无完整签名）；`call_binding` 签名由实参类型拼出。
- **D-25** `属于` 的 IR 形态：设计 §3.8#8 描述为 check_cast 的检查部分 +
  cmp；IR 将其融合为一条 `is_instance` 指令（不陷阱、产 bool）。
  `check_cast` 保留陷阱形态。
- **D-26** 文本 `==` / `!=` 降为文本值上的 `eq` / `ne`；内容比较由后端实现
  （§4.7 无 `td_string_equals`）。
- **D-27** 文本 `+` 降为 `call_native td_string_concat`（§4.7）。
- **D-28** 计数循环方向：步长为负数字面量时用 `gt` 比较；步长非常量时
  用 `lt`（运行时符号不追踪）。
- **D-29** `HirStmt` 新增 `loop_key_type` / `loop_value_type` 字段，
  由 Desugar 从映射的泛型实参填入；缺失时 IR 回退为 `对象`。
- **D-30** `HirEvent` 不带处理函数名；IR 层由处理函数方法中限定名以
  `.<事件名>` 结尾者推导。
- **D-31** `vtable_slot_for` 失败返回 -1（槽位 0 合法，不能表失败）；
  虚调用目标缺失时 lowering 报 TD-I-102。
- **D-32** `IrBuilder::build()` 按限定名排序类与函数（设计 §3.2 确定性
  顺序）；`HirModule` 保持源码顺序。
- **D-33** `verify_ir` 的支配分析只在可达块上进行；不可达块本身已是
  TD-I-101 错误。
- **D-34** `ir_type_from` 中元组 → `对象`、函数值 → `ptr`（一期二者不到 IR，
  映射只防 stray 节点崩溃）。

- **D-35** 泛型实例化具体名：对限定的泛型名做 mangling（含包名），如包
  `示例` 中的 `集合<文本>` → `示例.集合__文本`（设计 §3.2 示例只写了
  非限定名）。
- **D-36** 名字解析：词法作用域步（局部变量、当前类成员）直接获胜
  （遮挡，非歧义）；歧义 TD-F-301 只在类名解析步之间判定（同文件 →
  同包 → 显式导入 → 全限定名），见设计 §2.7 Attribute 遍。
- **D-37** `空` 字面量：只许赋给可空类型（设计 §3.2），转换步记 None
  （无指令）；赋给非可空类型报 TD-F-302。
- **D-38** 未决议的 `#名称` 报 TD-F-301（与普通名字解析同一文案，
  设计 §2.5.1）；TD-F-402 覆盖 `#sys` / `#mem` / `#get` / `#set` /
  `#expr` 的结构性失败与 Java 侧未找到。
- **D-39** `resolve_overload`：参数形态失败（空位无默认值、实参过多）
  报 TD-F-303，不再与“无匹配重载”共用 TD-F-301（`fill_defaults`
  本就按 303 报，决议层先拒是缺口）。

- **D-40** `Sema` 新增 `symbol_table_mut()`：HIR 需要可变符号表
  （Desugar 解析泛型实例化），`symbol_table()` 只读口不够驱动层用。
- **D-41** `文本.输出` 的内置决议覆盖两种接收者形态：文本值
  （`s.输出(...)`）与静态形态（`文本.输出(...)`，其决议目标为
  `ensure_builtins` 登记的内置方法符号）；后者原实现只走了静态调用，
  未标 `is_builtin_call`，违反与 B/D 路的集成契约，已修复。
  `文本.输出` 以外无其他内置方法（一期）。

- **D-42** 事件原生调用（`td_event_register` / `td_event_fire`）的
  handle 形参：运行时签名写 `i64`，IR 层传对象引用（后端降为句柄）。
  `verify_ir` 在该位置接受任意引用类型，不按 i64 强求。
- **D-43** HIR 调用约定：实例方法（含事件处理函数与 `__td_init`）的
  `param_names[0]` 为 `本对象`（签名 params 列表不含隐式 this）；
  IR 按此约定把槽位 0 作为 this，真实参数自槽位 1 起映射。
- **D-44** `任务<T>` 的属性读（是否完成/是否成功/是否取消/错误码/
  错误信息，第 4 阶段 C3）在 `stdlib/任务.t` 里以零参占位方法
  （`方法 是否完成(): 逻辑型 = ...`）声明，而非 `属性读` 声明：
  属性读无占位形态，空体属性读会触 TD-F-308 缺返回检查；带返回值的
  假体则会进 IR、给出错误值。决议走 `resolve_property` 的方法作取值
  器路径（读作属性）。副作用：`t.是否完成()` 作方法调用亦可通过
  （设计 §3.2 只列属性读形态）；运行时接线（C6–C8）时若收紧，需把
  声明改回真属性读并补占位形态。
- **D-45** `任务组.启动` 的形参在 `stdlib/任务.t` 里写作 `对象` 是
  占位：声明处无法写出“异步调用”这一形态。`sema.cpp` 的
  `check_call` 对 `任务组.启动` 做形态检查（实参须恰为一个决议到
  `@异步方法` 的调用，否则 TD-F-521），不按形参类型检查实参；参数
  个数不对时落回普通流程（TD-F-301，无匹配重载）。方法无重载：
  `启动` 名由任务组独占（名匹配，同 `文本.输出` 的内置决议先例）。
  （C4 起异步调用在调用点返回 `任务<T>`，此处只查形态——C3 时
  “调用仍返回 T”的表述已随 C4 接线失效。）
- **D-46** 取消码常量 `TD_TASK_CANCELLED`（S4-C9 (c)）：值由实现定，
  C3 只做标准库侧声明。语言的 `常量` 声明须带值（值即定值），写值即
  提前定值，故 `stdlib/任务.t` 只以注释声明其名与约束（负值、与用户
  码 ≥0、通用码 1 均不重叠），常量定义与取值由运行时 C6/C7 在
  `td_runtime.h` 落定。
- **D-47** 全限定 `结绳.安卓.任务<T>` 不作 `任务<T>` 类型：类型解析只
  对短名 `任务` 走 `task_of`（第 1 阶段既有行为）；全限定名走普通泛
  型类实例化路径，得普通类类型（`等待` 它报 TD-F-518）。用户写短名
  `任务<T>`（同 `文本` 的既有待遇：全限定 `结绳.安卓.文本` 同样不作
  内置文本类型）。
- **D-48** 运行时 helper 契约（第 4 阶段 C4 定，C6 实现本体；设计稿
  §10.1 只列名字，参数形态由本项定）：`td_task_new(frame, entry) ->
  Ptr` 建任务、绑帧、置帧 `__task` 与固定前缀初值（`__state`=0、
  `__err_code`=0、`__cancelled`=false、`__err_msg`=空、
  `__home_sched`=当前调度器）；调用方在 `td_task_new` **之后**才把
  参数写进帧字段（否则初值写会被覆盖）；`td_task_complete(task)` 不
  带结果参数（结果已由状态机先写进帧 `__result`）；`td_task_fail(task,
  code, msg)`；`td_task_await_register(awaited, waiter) -> T`：被等任
  务已成功时直接回值且不登记，已失败/已取消时把同一错误/取消写进
  等待者帧（固定前缀布局编译期已知）并回占位值，未决时登记并回占
  位值；`td_task_is_done(task) -> Bool`（是否已终态）。设计稿的
  “恢复时读被等任务状态”在本项改为运行时侧传播（IR 无直接读被等
  任务结果/错误码/信息的 helper），可观测行为与设计 §6.5 一致
  （取消先查、再查失败/成功）。
- **D-49** 存活分析过近似（第 4 阶段 C4）：循环体内同名遮挡声明的
  def/use 共享循环集合时一并提升（多存不多错）；挂起保存时跳过尚
  未分配槽位的声明——其值在挂起时点尚不存在（声明在 await 之后），
  恢复后首次使用前必由声明初始化，故跳过是可靠的（见
  `IrBuilder::snapshot_frame_entries` 注释）。
- **D-50** `等待` 的不支持位置（第 4 阶段 C4）：循环首部表达式（条件/
  起止/步长/被遍历源）、Match 的模式、try 体内——到 IR 即 TD-I-104。
  循环首部每轮求值、Match 模式按序求值，提升到体外是错的；try 体
  内 `等待` 与 finally 内联的交互未定。设计稿 §6.4 未明说这三处，
  本项以 TD-I-104 大声拒绝，不静默错降。
- **D-51** 异步虚调用按静态目标热启动（第 4 阶段 C4）：帧/入口函数由
  静态目标决定，不走虚表分发；覆写异步方法的虚分发不受支持（热启
  动会跑基类方法的帧/入口）。`super` + 异步方法同款不受支持。设计
  稿 §6.6 未提虚分发，本项先按静态目标，虚分发待后续阶段定。
- **D-52** 异步方法的虚表项保持源码签名（第 4 阶段 C4）：`IrClass.methods`
  不改——全部调用点都走热启动，该虚表项是死的；改它会改虚表槽位键
  （`name + signature.to_string()`），牵连既有虚表布局。
- **D-53** `td_task_await_register` 返回 `T` 的调用约定（第 4 阶段
  C4 留待，C5 定案）：`T` 走 AAPCS64 的自然返回寄存器——非浮点
  （整数/指针/引用/逻辑型）在 x0；f32 在 s0、f64 在 d0。C 语言一个
  符号只能有一种返回类型，故浮点 `T` 用按宽度分出的符号（C6 实现
  三个入口，本体共享；`ir_builder.cpp` 的 `await_register_symbol`
  按 `await_type` 选符号，两处登记点——段尾与恢复块——同款）：
  `td_task_await_register`（非浮点 T）、
  `td_task_await_register_f32`（T=f32，C 声明 `float ...(...)`）、
  `td_task_await_register_f64`（T=f64，C 声明 `double ...(...)`）。
  后端通用 `CallNative` 路径已按返回类型取 x0/s0/d0
  （`calling_convention.cpp` 的 `layout_ret` + `move_call_result`），
  三个符号都不用后端特判。未选的另一候选是“返回值恒走 x0（原值
  位）”：它须给后端加位转换（GPR↔FPR 的 fmov 编码器尚无此形态，
  且 D-INT-66 已明言浮点经 i64 位传“无位转换 op”而排除在载体字段
  重定向之外），故否决。
- **D-54** 异步方法的参数恒进帧（第 4 阶段 C4）：入口函数只接帧（单
  参数 `__frame`），参数槽位在 bb0 每次进入时从帧读出（段 0 与恢复
  同款）；挂起保存/恢复还原时参数与提升局部同款处理。
- **D-55** 既有 bug（第 4 阶段 C4 探针发现，D-55 单独立项已修）：
  静态方法调用的 IR 符号名被拼两遍（`ir_builder.cpp` 的静态调用
  路径 `e.callee->qualified_name + "." + e.callee->name`，而方法符
  号的 `qualified_name` 已是全名）：`主窗口.取数()` 降为
  `call 示例.主窗口.取数.取数`。C4 的热启动不用该路径（用
  `owner_class + "." + e.name`），故不受影响。修法（与热启动同款）：
  静态调用路径改 `owner_class->qualified_name + "." + e.name`（属
  性存取器的取/置形态同），无持有类时直接用 `qualified_name`；热启
  动处“既有 bug，不在此修”的旧注释同步改掉。回归检查
  `test_static_call_symbol_single_name_d55`（7 项）：同步静态调用
  降为 `call 示例.主窗口.取数`、全模块无拼两遍符号；对照为同一方法
  （取数）的热启动调用符号不变。负面对照：修前形态下恰好 2 项失败
  （符号单拼、无拼两遍），热启动对照仍过。核查结论：拼两遍的调用点
  仅此一处（其余 `qualified_name + "." +` 均为类名 + 成员名，正确；
  见 `aarch64_backend.cpp:277`、`desugar.cpp:264/1910`、
  `sema.cpp:498/586/629/672`、`symbol_table.cpp:68`）。

- **D-56** 热启动写帧的字段类名（第 4 阶段 C4，探针发现、当场修）：
  热启动往被调方法帧里存参数时，`StoreField.class_name` 一度错标
  为调用方帧类（`store_frame_field` 恒取 `st.sm->frame_class_name`）。
  校验器按接收值类型查字段故验过，但后端按 `class_name` 取字段偏移
  会写错位置（两帧布局不同，如 `__result` 只在被调方存在）。修法：
  `load/store_frame_field` 拆出 `_as` 变体（显式帧类名），热启动
  传被调方法的帧类名；单测 `coro_hot_start_param_store_frame_class`
  断言 `__live_本对象` 的 StoreField 标被调帧类。

- **D-57** `Suspend` 的原生展开（第 4 阶段 C5）：展开只是返回序列
  （`emit_epilogue`，即恢复调用方栈帧 + `ret`），不另发 helper
  调用、不重存帧——帧保存（已提升局部 + `__state` 置下一段号）
  已由 C4 的降法在 `Suspend` 之前以普通 `StoreField` 发出（见
  `lower_await_stmt` 的慢速路径），原生侧复用通用字段读写；恢复
  时入口函数按帧 `__state` 重新分发。`Suspend` 的操作数（被等任务/
  下一段标号）原生侧不再读取，只由 `ir_verify` 核对（TD-I-104）；
  驱动先跑 `verify_ir` 才进后端（`driver.cpp`），故后端可假定其良
  构；直接驱动后端而绕过校验时，操作数不足仍报 TD-N-201（防静默
  跳过，与 `Jump` 的缺操作数处理同款）。帧访问与热启动调用点
  （`Alloc` + `td_task_new` + 参数进帧 + 同步 `Call` 入口函数）
  均走既有通用路径（`emit_load/store_field` 按 `class_name` 取
  `ClassLayout` 偏移；`emit_call` 按 `layout_args`/`layout_ret`），
  C5 未加特判；帧字段偏移与 IR 布局一致由后端单测
  `coro_suspend_emit_frame_offsets` 核对（`__state`@8 等，见
  `tests/backend-aarch64/test_backend.cpp`）。

- **D-58** 帧固定前缀重排与 `__result` 恒占槽位（第 4 阶段 C6）：
  设计稿 §6.2 的字段顺序是 `__state / __task / __result /
  __err_code / __err_msg / __cancelled / __home_sched`，C4 照此
  实施；但 `__result` 的大小随 T 变化（空：无字段；整数/单精度：
  4 字节；文本/指针/双精度：8 字节；逻辑型：1 字节），插在前缀
  中间会使 `__err_code` 等的偏移随 T 的大小类变化（空 24 /
  整数 28 / 文本 32），D-48 的“固定前缀布局编译期已知”即不
  成立——C 运行时无类型信息，无法按 T 算偏移；且 void T 无
  `__result` 时 `td_task_complete` 读 `__result` 会越过 48 字节
  帧尾。C6 改为 `__state / __task / __err_code / __err_msg /
  __cancelled / __home_sched / __result`，且 void T 也占一个 8 字
  节指针哑槽位：前缀偏移恒为 `__state`@8、`__task`@16、
  `__err_code`@24、`__err_msg`@32、`__cancelled`@40、
  `__home_sched`@44、`__result`@48，与 T 无关（运行时常量见
  `td_runtime.h` 的 `TdTaskFrameOffsets`）。void 帧的哑槽位从不
  写入、从不读取（`返回` 降法只在非空 T 时存 `__result`；
  `td_task_await_register` 的返回值在 T=`空` 时由调用方忽略）。
  `ir_verify` 增 `__result` 存在性核对（只核对存在，类型随 T）。
  设计稿 §6.2 的表序未改——布局由 IR 段定（§6.2 原文），本项
  即 IR 段的定稿。

- **D-59** 独立线程的调用点接线（第 4 阶段 C6）：`@异步方法
  (独立线程=真)` 的标志只在 sema 符号上
  （`is_async_dedicated_thread`，C1 记“供 C6 独立线程调度用”），
  未带到 HIR/IR 函数上；但 HIR 调用表达式的 `callee` 就是 sema
  符号指针（`lower_async_call` 已读它的 `owner_class` /
  `qualified_name` / `is_async`），故 C6 在 `lower_async_call`
  里直接读 `e.callee->is_async_dedicated_thread`：为真时改发
  `td_task_new_dedicated`（任务归属一条独立线程），否则
  `td_task_new`。不另给 HIR/IR 函数加标志（只调用点需要它）。

- **D-60** C6 运行时契约细化（第 4 阶段 C6；设计稿 §5/§7 未写到
  的实现细节，以本项为准）：
  - 取消：`td_task_cancel` 只置标志且**立即**把任务转为已取消态
    （S4-C1 (a1)：检查点仍只在恢复点——段内不检查，运行中的段跑
    完当前段才停；但终态转移不等下一恢复点，否则挂起中被取消的
    任务在被等任务永不完成时永远到不了恢复点，与 §5.1“挂起中被
    取消以已取消态完成”矛盾）。挂起中的任务从被等任务等待者链表
    摘掉（此后完成被等任务不再唤醒）；帧的释放见 D-62（挂起中由
    取消直接释放，运行中由入口返回路径释放，不投递恢复）。
  - 帧字段的跨线程读写：运行时以原子写更新帧前缀字段，入口函数
    以普通读读取（生成代码的读法）；单字对齐访问在 AArch64/x86-64
    上是良性的。任务对象字段与等待者链表只由全局任务锁保护；
    段执行不持锁。
  - 任务对象本身不回收（无 GC，与 `TdString`/`TdArray` 同款；
    指针归 Tie 代码持有，终态后仍可查是否完成/错误码）；帧在终态
    时连带释放（结果/错误先抄进任务对象，等待者读任务对象）。
    独立线程通道随任务对象永生（不释放），故线程退出与投递之间
    无记录释放竞态。
  - `td_task_is_done(NULL)` 报 1（无任务可等，视同已决——不挂起；
    空任务上 `等待` 得占位值 0，不静默挂死）。
  - 恢复投递的竞态：恢复只能发给挂起中的任务（登记在某等待者
    链表里时入口不在运行）；被等任务可在登记与 `Suspend` 返回
    之间完成并投递恢复——登记之后到 `Suspend` 之间不再写帧（保
    存与置段号已提前到登记之前，见 D-62），此时原入口调用只剩
    栈帧恢复 + `ret`（不读帧），与恢复块的执行重叠是良性的
    （与 C4/C5 的挂起模型同款；旧表述“尾部只剩 epilogue + ret”
    在 D-62 之前不准确，彼时尾部含保存与置段号）。
  - UI 恢复的 Activity 载体缺口：Activity 载体没有
    NativeActivity 的输入队列、主线程也没有预备好的 native
    looper（Java Looper 不产生 ALooper），故该路径上恢复只入队
    不唤醒，须由宿主显式调 `td_task_drain_ui_resumes()` 排空，或
    由后续项（C9/C13）经 JNI post 到 UI 线程。（第 4 阶段 C13 订正：
    post 机制不在 C13 范围，未做——见 D-73 末段；本缺口仍在。）
    本项不静默宣称该路径已通；NativeActivity 路径（输入泵 looper）
    与宿主测试（显式排空）已通。
  - 池停后又有投递时，恢复在投递线程内联执行（不复活池；停是
    关停路径，正常运行期不停池；与 .t 的提交时重建不同——TieDirect
    池是进程级固定池，停后重建会复活已停线程）。
  - 未知线程归属工作池（轮询分配），不是 UI 线程：主线程必先被
    识别（`td_input_init`/`td_activity_init` 记录；或首个创建者
    成为 UI 线程），故“未知”只剩 JNI 回调等后台线程；若默认归属
    UI，工作池将永远 unreachable——没有任何代码先在池线程上运行，
    池线程也就永远创建不出池归属的任务。后台线程创建的任务本就
    跑在后台（热启动在创建线程上），恢复回池与其执行位置一致。

- **D-61** 热启动调用点的帧释放（第 4 阶段 C6）：新增 helper
  `td_task_finish(task)`（设计稿 §10.1 清单之外的新增——清单只
  列名字，帧释放的落点由本项定）：热启动调用点在同步执行第 0 段
  之后调它；任务若已终态则释放其帧，挂起时无操作（挂起时另置
  `suspended` 标志，见 D-62）。恢复路径的帧释放在 `td_task_resume`
  的跑后清理；热启动路径无恢复包装，若无此调用，首个等待即快速
  传播终态的任务会在此漏一帧。语句位（`e.type` 为空、任务值已丢
  弃）时从帧 `__task` 取任务指针。

- **D-62** 取消与恢复的帧生命周期（第 4 阶段 C6；单测场景 F/I
  抓到的实现 bug，修在本项）：
  - 帧只在入口不在执行时释放。取消据 `suspended` 标志（入口已
    Suspend 返回、当前未在执行；由 `td_task_run_entry` 跑后清理 /
    `td_task_finish` 在入口返回后置 1，由 run_entry 在调用入口前
    清 0）决定：挂起中直接释放帧（不投递恢复——入口的取消退出段
    不再运行，任务已终态、剩余代码本就不该跑）；运行中不释放、
    也不投递恢复，帧由入口返回路径（run_entry 跑后清理 /
    `td_task_finish`）释放。旧实现“取消投递一次恢复、
    `td_task_resume` 终态分支释放帧”是错的：释放可发生在入口仍
    在执行时（运行中取消的段内帧读写、热启动尾部写 `__state`），
    即 use-after-free；`td_task_resume` 的终态分支改为无操作
    （不释放、不入队），陈旧投递到 run_entry 时由其终态分支处理。
  - `等待` 的保存与置段号提前到登记之前（C5 降法改动，见
    `lower_await_stmt`）：登记之后，被等任务的完成方 / 取消方
    可随时投递恢复，恢复入口按帧 `__state` 分发；若保存与置段
    号留在登记之后，恢复可能与慢速路径尾部并发执行——恢复读到
    旧段号 0 会重跑第 0 段（用户代码重复执行），或读到保存一半
    的局部。提前保存与慢速路径再保存一次等价（保存与登记之间无
    用户代码）；提前置段号无害（`__state` 只在入口分发时读，快
    速路径续行后仍为 k+1 不影响执行）。登记之后到 `Suspend` 之
    间不再写帧，恢复与尾部的并发即良性（D-60 的竞态说明以此为准，
    “尾部只剩 epilogue + ret”此前表述不准确——旧降法尾部含保存与
    置段号，见 D-60 原文的修正）。

- **D-63** `任务<T>` API 的接线位置（第 4 阶段 C7）：六成员
  （取消/是否完成/是否成功/是否取消/错误码/错误信息）在 IR 层
  `IrBuilder::lower_task_api_call` 拦截（接收者类型为 Task 且方法
  名在六名之内时降为运行时观测接口 `CallNative`），不在 sema
  标内置（`文本.输出` 的先例）。原因：方法调用（`t.取消()`）与
  属性读（`t.是否完成`）到 HIR 均为 callee 为占位方法的 Call
  （D-44），IR 一处拦截兼顾两种形态；sema 标内置须另给
  FieldAccessExpr 加内置字段并经 HIR 属性读透传，改动面更大。
  派生形态：是否成功/是否取消无直达 helper，以 `td_task_state`
  == 1 / == 3 比较（状态值见 `td_runtime.h`，IR 层不引运行时头
  文件，用字面量）；错误信息在调用点把 NULL 转空串（运行时
  helper 在无错误时回 NULL，见 D-60/C6 契约，设计稿 §3.2 要求成
  功时为空串）。空任务接收者按普通实例调用语义 CheckNull
  （`td_task_is_done(NULL)` 报 1 是 `等待` 的内部约定，不适用于
  显式 API 调用）。DEX 上下文内遇此调用即“运行时调用无 DEX 形
  态”（fail-closed，与其它 `CallNative` 同款）。声明仍是 D-44
  的零参占位方法形态，未收紧为真属性读。
  （C7 前实测：不拦截时报 TD-I-102“方法 '是否完成' 不在类 '' 的
  虚表中”——Task 类型无类符号，虚表查不到占位方法。）

- **D-64** 恢复块重登记后的取消/失败再查（第 4 阶段 C7；C6 遗留
  的慢速路径传播缺口，本项修）：`lower_await_stmt` 的恢复块在
  重登记之后再查一次帧取消/失败标志。C6 的恢复块只在登记前查：
  慢速路径下，被等任务在等待者挂起后才失败/取消，恢复入口进恢复
  块时帧标志尚未写（写标志的是重登记本身——
  `td_await_register_impl` 把同一错误/取消写进等待者帧并转其为
  同一终态），等待者会在已失败/已取消态下继续跑 `等待` 后的代码，
  违设计稿 §5.2“`等待` 后代码不执行”。登记前的两查保留：恢复块
  执行中并发取消的等待者由此退出（段内不查，恢复点唯一，
  S4-C1 (a1)）。运行时本体不改（登记时传播已是 C6 的实现），只
  改生成代码的检查位置。IR 单测钉住读数：单等待程序的
  `__cancelled`/`__err_code` 帧读各 3 次（段尾、恢复块登记前、
  恢复块登记后）。

- **D-65** `td_jni_exception_code` 的 getName 查法（第 4 阶段
  C7 前置修；D-INT-91 附带发现，设计稿 §5.4 已要求 C7 前修）：
  旧查法在异常类自身上查 getName、又在异常对象自身上调用——
  异常类及其超类（Throwable、Object）都不声明 getName，ART 上
  恒失败、恒回通用码 1。新查法与 `td_log_code_call_exception`
  的已核实查法一致：getName 是 `java/lang/Class` 的方法，须在
  `GetObjectClass(异常类对象)` 得到的 Class 类对象上查、在异常
  类对象上调用；每步 NULL 检查，失败静默清掉（查不到 Class 类
  对象、查不到 getName、调 getName 回 NULL 时均清掉可能挂起的
  新异常）。主机 fake JNI 对任意名字都返回 id、验不出 ART 的严
  格查找，故测试侧 fake 一并收紧为 ART 语义（只影响测试）：
  getName 只在 `java/lang/Class` 类对象上可决议，其它类上查即
  NoSuchMethodError；在非 Class 对象上调 getName 即返回 NULL +
  挂起异常；`GetObjectClass(类对象)` 返回 Class 类对象。
  getClassLoader 不收紧（它也是 Context 的方法，Activity 类经继
  承可决议，fake 无继承表）。负面对照：先收紧 fake、未修运行时，
  运行时套件仅映射用例 5 条断言失败（恒回通用码 1），其余全过；
  修后 1188/1188。
  另：纯 Tie 代码无外部触发时到不了慢速路径——热启动同步执行，
  首个挂起须被等任务已挂起，而挂起只能由更早的挂起产生；慢速
  路径的恢复须由平台回调（C9/C10 的权限/TTS）、跨线程完成或取
  消触发。生成代码的慢速路径由 IR 单测钉住、运行时语义由运行时
  单测覆盖；真机 V-C3/V-C4 待 C9/C10 的平台任务形态落地后验。

- **D-66** 任务组的运行时契约（第 4 阶段 C8；设计稿 §3.3、§12 C8
  行；决策 S4-C4 (a)、S4-C12 (a1)+(b1)）：
  - 组状态在运行时侧注册表（键为 Tie `任务组` 对象指针，只比较、
    不解引用）；成员只增不减，任务对象不回收（D-60），组注册表项
    与成员数组随进程永生、不释放。组对象离开 Tie 作用域时无任何
    释放动作（语言无析构/终结器）：成员继续运行，想停须显式
    `取消全部` 或 `等待 全部完成`（设计稿 §3.3 写死）。
  - `全部完成()` 每次调用新建一个无帧无入口的状态占位任务（与 C9
    平台任务同款形态），只承载终态供 `等待` 登记；等待者登记为该
    占位任务的依赖者（同一挂起登记机制，`td_task_await_register`，
    见 §9.2）。成员已全部终态（含空组）时立即完成，否则在最后一
    个成员终态时完成；占位任务是一次性的。
  - 首个结果按**完成顺序第一个非成功终态**记（S4-C4 (a) 的“首个
    失败”）：成员失败时记其错误码/信息，成员取消时记取消；失败与
    取消之间同样以先到达者为准——设计稿只定了各自的分支（有失败→
    失败、有取消→取消），两者同时出现时的优先级未定，本项取“先
    到达者为准”（与“按完成顺序第一个”的表述一致；若用户另定
    “失败恒优先”，改一处比较即可）。已终态成员在登记时（热启动
    第 0 段内已完成）按登记顺序记。
  - 成员终态的通知挂在三处转移点（complete/fail 的
    `td_task_terminal_locked`、`td_task_cancel`、
    `td_task_await_register` 的等待者传播路径），均在持
    `g_td_task_lock` 时进行；占位任务的完成与等待者恢复拼进同一
    恢复链表、锁外恢复。用户直接取消占位任务时它转为已取消、等
    待者按取消传播；组随后完成时跳过已终态的待决任务并摘掉。
  - `取消全部()` 只置标志即返回（S4-C12 (a1)）：逐个
    `td_task_cancel`，不等成员完成。按 D-60，取消同步把成员状态
    转为已取消（故“返回后成员未必已终态”不指成员对象的状态——状
    态在返回时已是已取消）；未必的是**执行**：运行中段跑完当前段
    才停、等待者只在恢复点感知（恢复只入队、须排空/下一恢复才跑）。
    单测断言此点：运行中段在 `取消全部` 返回后仍跑到检查点，且
    占位任务的等待者在排空前未重跑。
  - `td_task_group_start` 的重复登记：同一组内重复登记是无操作；
    跨组登记忽略并打日志（任务只归属启动它的组，不事后改组；
    S4-C12 (b1) 的运行时一半，另一半是 sema 的 TD-F-521 形态检查）。

- **D-68** 普通方法重载决议（第 4 阶段 C9；决策 S4-C5 (a)；设计稿
  §8.2 S4-N10）：同名方法按完整签名决议（含返回类型；同名同参不
  同返回不再算重复定义——`FunctionSignature::same_shape_as` 含返
  回类型比较）。决议分两步：先按参数类型与转换代价取最低代价候
  选集；无平局时期望类型不起作用（类型不符由用点的 TD-F-302 报）；
  最低代价平局时才以期望返回类型决胜——返回类型与期望类型相容
  （Exact 或 Inherit 转换，或期望为任务形态时返回类型为 `任务<T>`）
  的候选胜出；恰一个胜出即取之，无一胜出报 TD-F-301“未找到方法…
  的匹配重载（期望返回类型…，候选均不匹配）”，多于一个胜出仍报
  TD-F-301 歧义（不静默选错）。期望类型来源：变量声明初值（声明
  类型）、返回表达式（方法返回类型）、如果/循环条件（`逻辑型`）、
  `等待` 操作数（任务形态）。普通赋值 RHS 与调用实参不传期望类型
  （`check_assign` 保持先 RHS 后 LHS 的顺序；须先绑定到带类型变
  量再用）——无期望类型时（如裸语句调用）同名同参不同返回仍报
  TD-F-301 歧义。`Ctx` 新增 `expected_type`/`expected_task`（值
  位置置位、检查后恢复；`check_call` 入口取走并清掉，接收者与实
  参不继承外层期望类型；`check_binary` 操作数与 `check_field_access`
  对象检查前清期望类型、用后恢复，防泄漏）。本项唯一应用点是
  `请求权限` 的两形态（事件形态返 `逻辑型`、任务形态返
  `任务<权限结果>`）；其它同名同参不同返回的重载同样走此规则。

- **D-69** `权限结果` 的运行时构造（第 4 阶段 C9；设计稿 §8.2、
  §9.2）：结果对象由运行时在分发时构造（`td_alloc(16)` + 按固定
  偏移填两字段：已授予 @8、永久拒绝 @9，对象大小 16；常量
  `TD_PERMISSION_RESULT_SIZE`/`TD_PERMISSION_RESULT_GRANTED_OFF`/
  `TD_PERMISSION_RESULT_PERMANENT_OFF` 写死在 `td_runtime.h`，与
  D-58 帧偏移常量同款做法——编译器定布局、运行时按固定偏移访问；
  字段声明顺序即布局顺序，sema 单测钉住，改顺序须同步改运行时
  常量）。虚表指针留 NULL：`权限结果` 无方法故字段访问不受影响，
  但 `属于`/虚调用会因虚表为空而返回假/陷阱——属已知局限，不静默
  错读。拒绝/永久拒绝不算任务失败：任务以 `权限结果` 正常完成
  （已授予假），调用方按字段分支（与事件形态语义一致）。

- **D-70** Activity 载体 UI looper 方案（第 4 阶段 C9；C6 的 D-60
  的本项解法，R-C7）：取方案 (ii) 条件排空——分发器
  `td_task_dispatch_permission_result` 内，完成任务后若调用线程
  是已记录的 UI 线程，同步调 `td_task_drain_ui_resumes()`；权限
  回调由 Android 在 UI 线程投递，故回调线程上排空即在 UI 线程上
  执行恢复段（不在回调线程直接跑状态机段；回调线程 = UI 线程时
  排空仍是 UI 线程执行）。非 UI 线程到达时不排空，队列留待
  looper；Binder 线程回调的跨线程投递由 C13 的 post 机制接。
  （第 4 阶段 C13 订正：通用 `nativeOnTaskEvent` 转发已由 C13 引入，
  见 D-73；但 post 机制不在 C13 范围，未做——见 D-73 末段。）
  `nativeOnTaskEvent` 本身不由 C9 引入——权限复用既有
  `nativeOnPermissionResult` 转发，通用 `nativeOnTaskEvent` 留给
  C13（TTS 需要时）。单测覆盖“回调线程 ≠ 执行线程”：等待者 UI
  归属，另一线程调分发器，恢复只入队不内联执行，主线程排空后等
  待者在主线程上跑。

- **D-71** 挂起任务登记表句柄（第 4 阶段 C9；设计稿 §9.2、决策
  S4-C6 (a)）：登记表 `td_task_registry`（固定 32 槽，只由
  `g_td_task_lock` 保护，与任务状态同一把锁；运行时创建平台任务
  时登记，任务终态时注销——终态转移点与取消处）。权限的句柄 =
  请求码（sema 按调用点确定性分配的 int32）；句柄重复时拒绝登记
  （不覆盖，避免先登记的任务永挂起）、满时打日志返回 0，调用方
  须使任务失败，不静默挂死（`td_request_permission_task` 在登记
  失败或申请发不出去时任务立即以通用码 1 失败）。同一调用点并发
  执行时请求码重复是事件形态既有的局限（待决请求表同款）。分发
  器按句柄查任务，查到按事件恢复状态机（恢复投递到归属调度器，
  §7.2）；查不到（已终态/已注销）丢弃并打日志，不崩溃（与
  `td_event_fire` 无订阅时丢弃一致）。任务与事件共存：
  `td_on_permission_result` 先触发事件、再分发任务；事件块里取
  消任务时分发查不到即丢弃（取消优先于到达的回调）。

- **D-72** TTS 任务形态句柄与错误码（第 4 阶段 C10；设计稿 §8.3、
  §9.2；决策 S4-C2 (b1)）：句柄取**独立分配的朗读序号**（不用
  “事件号 + 序号”组合——分发器由入口（done/error）已知事件，
  事件号进句柄是冗余信息）：进程内单调递增的 int64，从
  `TD_TASK_HANDLE_TTS_BASE` 起（D-INT-104 之前为“从 1 起”，见
  D-77 (a)；0 保留作“非任务话语编号”）；分配由 `g_td_tts_lock` 保护（与登记
  分开，序号唯一即够，不须与登记原子）。话语编号为
  `"td-tts-<序号>"`（运行时与载体之间的私有约定）：`td_on_tts_done`/
  `td_on_tts_error` 按前缀解析编号，解析失败（事件形态的用户自定
  编号如 `"u1"`、NULL、非全数字后缀）回 0、分发跳过，只走事件；
  用户代码撞上此前缀时分发按序号查表，查不到即丢弃（不崩）。登
  记表复用 C9 的 `td_task_registry`（D-71 的满/重复规则同款）；
  `td_tts_speak_task` 调 `speak` 用 QUEUE_FLUSH（0）、Bundle 传
  NULL（Java 允许；@code 传 `new Bundle()` 只因 @code 里 null 会
  被当作局部变量名，见 tts-demo 注释）、方法 id 每次现查（不进
  `td_jni_init_cache` 的缓存槽，朗读是低频调用）。错误码：未就绪
  时任务立即失败，错误码取最近一次 onInit 的状态码（如 -1；onInit
  从未到达时取通用码 1）；speak 返回非 0 时任务立即失败，错误码
  取 speak 返回值本身（TTS 侧状态码）；speak 调不出去（无 JNIEnv、
  GetMethodID/GetObjectClass/NewStringUTF 失败、JNI 异常）或登记失
  败时取通用码 1；`语音朗读失败`（onError 一参形态不带状态码）取
  通用码 1。**就绪失败码 -1 与取消码 `TD_TASK_CANCELLED` (-1)
  数值相同**：以任务状态（失败态 vs 已取消态）区分，不以错误码
  区分（`是否取消` 读状态，不读错误码）。就绪状态是全局量
  （`g_td_tts_ready` / `g_td_tts_init_status`，由 `td_on_tts_init`
  维护），与事件形态同款假设（单 TTS 实例；多实例时取最近一次
  onInit）。排空规则沿用 D-70 方案 (ii)（调用线程是 UI 线程时同
  步排空；TTS 回调由 Android 在 Binder 线程投递，非 UI 线程到达
  时不排空，队列留待 looper/C13 的 post 机制）。载体不改：
  `nativeOnTaskEvent` 通用转发仍留给 C13，TTS 复用既有
  `nativeOnTtsDone`/`nativeOnTtsError` 转发（第 4 阶段 C13 订正：
  通用转发已由 C13 引入，见 D-73；post 机制未做，见 D-73 末段）；`td_tts_speak_task`
  不进 `is_carrier_trigger_builtin`——TTS 载体类由 @code 的
  `new TextToSpeech` / `setOnUtteranceProgressListener` 绑定引用
  触发（任务形态本身不安装监听器，仍须用户在 创建完毕 里 @code
  安装，与事件形态同款前置步骤）。

- **D-73** DEX 侧任务事件通用转发（第 4 阶段 C13；设计稿 §9.1、
  §10.3、§12 C13 行；决策 S4-C6 (a)）：新增 native 方法
  `nativeOnTaskEvent(JIJ)V`，每任务事件载体类各声明一份
  （TieDirectActivity、TieDirectTtsInitListener、
  TieDirectTtsProgressListener；不新增载体类，DEX 里仍只有载体类，
  不含状态机）。载体回调在既有转发之外多调它一次，顺序为既有转发
  先、通用转发后；载体只转发句柄+事件+参数，不理解任务语义。
  - 签名定为 `(JIJ)V`（handle J，event_no I，arg J），不是设计稿
    字面的 `nativeOnTaskEvent(handle, event_no, args)` 泛形：三处
    回调的可用载荷类型不同（权限的登记句柄是 int 请求码、TTS 的
    是 "td-tts-<n>" 字符串后缀），单一签名只能取其一；取数字形，
    因为权限句柄可直接以 int-to-long 转发，而 TTS 序号须解析字符
    串、按 §9.1 的 dumb-forwarder 规则载体不得解析。`args` 的复数
    形在本项实现为单个 `arg`（J）。
  - 转发关系（不重复、不遗漏）：
    * `onRequestPermissionsResult`：既有 `nativeOnPermissionResult`
      （事件触发 + 任务分发，C9）→ 通用 `nativeOnTaskEvent(handle,
      2, requestCode)`（int-to-long，requestCode 作登记句柄；
      v4/v5 的数组与 v2 的 this 在既有转发后已死，复用为转换目的
      与事件号槽位，registers_size/outs_size 不变）。
    * TTS `onInit/onStart/onDone/onError`：既有 `nativeOnTts*`
      （事件触发 + 任务分发，C10）→ 通用 `nativeOnTaskEvent(handle,
      14/15/16/17, 0)`（arg 恒 0；体末追加 3 个空闲寄存器——事件
      号 1 + arg J 2 个——见 `build_forward_method` 的 task_forward
      分支；registers_size +3、outs_size 至少 5）。
    * 其它回调（WebView/悬浮窗/广播/活动返回）不转发：无任务形态
      挂接，非任务事件不进任务通道。
  - 运行时 `td_on_task_event(env, clazz, handle, event_no, arg)`：
    env 为 NULL 时无操作；未知 event_no 只打日志、不崩溃；arg ==
    0 时无句柄可查（TTS 侧分发已由既有 native 做完）；arg != 0
    时按句柄查 `td_task_registry`，查到且任务仍 pending 即
    `td_task_resume`（恢复投递回顾属调度器，见 td_runtime.h），
    查不到时静默丢弃——到达本方法时 C9/C10 的任务多半已完成并注
    销，查不到是预期状态，不打日志（否则每次回调多一条丢弃日志）。
    结果数据（权限的已授予/永久拒绝、TTS 的话语序号）不走本通道，
    仍由既有 native 分发器携带——任务完成只在一处发生，不重复。
    注册与静态导出与既有 native 同款：`td_register_carrier_natives`
    三表（Activity/TTS-init/TTS-progress）各加一项
    `{"nativeOnTaskEvent", "(JIJ)V", td_on_task_event}`（探针 miss
    即 info 级跳过，与无载体应用同款）；后端 `aarch64_backend`
    的 Java_* 转发桩各加一项（V-S7 PKG-448 核对 DEX 引用的 native
    在 .so 中存在）。注册总数 17 → 20（载体 native；另 2 个 JS
    方法不变，共 22）。
  - `verify_carrier_platform` 豁免：设计稿 §10.3 称“对新增 native
    方法的豁免按既有规则补（D-INT-99 同款）”，实测不需要另补——
    该函数的循环在按名豁免之前已有 native 跳过规则（`(m.access_flags
    & 0x100) != 0` 即 continue，native 方法是我们自己的），
    `nativeOnTaskEvent` 以 0x109（PUBLIC|STATIC|NATIVE）声明，
    走该跳过分支，不会报 BND-134、不会整类擦除；D-INT-99 的按名
    豁免只针对 private 非 native 合成方法（addDebugBadge/
    dismissDebugDialogs），与 native 方法无关。在该条件后另加一个
    永不可达的按名分支是死代码，故不加；豁免机制由 coro-demo 的
    真机包构建（真实 android.jar 下 verify 全程跑过、Activity 类
    未被擦除）与载体单测（声明的 access_flags 为 0x109）共同钉住。
  - `Suspend` 到 DEX 即 TD-I-102（与 C7 的 D-63、D-67 的任务 API/
    任务组调用在 DEX 下 fail-closed 一致，不重复）：`ir_to_dalvik`
    的 `Suspend` 分支本已报 TD-I-102（C4 预留），本项只把文案从
    “展开在第 4 阶段 C13”（前瞻表述）改为定稿表述“无 DEX 形态：
    状态机只由原生后端发射”，并补负向单测（dex 套件）。三者分工：
    任务 API 调用降为 `CallNative`、任务组调用降为运行时调用，
    在 DEX 下由 `CallNative`/`CallBuiltin` 分支报 TD-I-102；
    `Suspend` 由自有分支报 TD-I-102；码相同、分支不同，各管一段，
    无重复拦截。
  - 未做（D-60/D-70/D-72 前瞻的 “C13 的 post 机制”）：Binder 线程
    回调到达时把 UI 归属恢复 post 到 UI 线程的 JNI 机制不在本项
    范围——设计稿 §12 的 C13 行与派单均未列它；载体里没有可 post
    的目标（DEX 无 Runnable/Handler 类，native 侧无法凭空造一个
    post 到 Java Looper 的调用）。非 UI 线程到达时仍走 D-70 (ii)
    （调用线程是 UI 线程时同步排空）+ C6 的 eventfd/looper 路径
    （有 looper 时唤醒）；Activity 载体无 ALooper 的缺口（D-60）
    仍在，须另立项（在载体里加 post 目标或在运行时准备 UI 线程
    ALooper 并泵它），不在本项内静默宣称已通。

- **D-74** 调试与行号映射（第 4 阶段 C14；设计稿 §6.7、§12 C14 行）：
  - 段首行定义（设计稿只写“每段首指令映射到源码行”，未定“首指令”
    的取法）：段首行 = 段入口块首条指令的 range.begin.line——段 0
    取方法体首块，段 k+1 取第 k 个等待点的续行块；开头 range 为空
    （行 0）或与方法 range 全等的指令是编译器生成的收尾（无用户指
    令的段只剩完成序列、空方法体），跳过；整块无可用指令时回退——
    段 0 用方法 range，第 k+1 段用第 k 个等待点的语句 range（该段无
    用户指令——等待即方法末尾，恢复点即等待点本身）。
  - 段 k+1 的首指令是等待结果的赋值（HIR 提升把 `变量 x = 等待 t`
    改写为 `__await#k = 等待 t` + `x = __await#k`，后者在续行块首
    条），属等待语句本身，故段 k+1 -> 等待行，不是下一语句行。这与
    DWARF 行程序一致——恢复块指令（取消/失败快查、帧还原、重登记）
    同样带等待语句的 range，调试器在恢复点先落在等待行、再单步到
    下一语句；映射文件与 DWARF 不互相矛盾。
  - 映射文件形态：沿用 §5.6 的行号映射文件同款文本形态，不另立新
    格式——段条目 `<方法限定名>$StateMachine <段号> -> <文件>:<行>`，
    帧字段条目 `<方法限定名>$Frame.<字段名> <字段序号> ->
    <文件>:<行>`（序号为帧类字段顺序，从 0 起，即帧布局顺序；行号
    为溯源声明行）。名带 `$StateMachine` / `$Frame.` 标记，查表时
    按（名，号）精确匹配，与载体条目（二进制类名含 `/`）不冲突。
    文件路径取 `ir.files`——实构建为绝对路径（`opts.sources` 为绝
    对路径）；dex_debug.h 注的“工程相对路径”与此不符，既有载体条
    目同款（`find_handler_loc` 同样取 `ir.files`），不在本项改。
  - 帧字段溯源（设计稿只写“带原变量名后缀”，未定逐类取法）：固定
    前缀字段（`__state` 等 7 个）溯源即字段名本身、位置为方法声明
    行；参数（`__live_<参数名>`，含 `本对象`）溯源为参数名、位置为
    方法声明行（HIR 不记逐参数位置）；提升局部溯源为 VarDecl 节点
    的名与声明行；`__await_task_<k>` 操作数为 plain 变量时溯源为该
    变量名，否则为固定前缀 `__await_task_`、位置为等待语句行；循环
    /匹配内部槽位溯源为去 `__live_` 前缀后的内部槽位名（如
    `__loop#0_var`、`__match#0`，确定性内部名）。
  - 写出点：控制台构建（`!apk`）在 IR 校验后、链接前写
    `<工程>/.tie/line-map.txt`——缺 main 的 Android 模板工程（链接
    报 PKG-431）仍能拿到映射文件；APK 构建在 DEX 段与载体条目合并
    后一次写出（无 DEX 但有状态机时只写状态机条目）；无状态机时不
    写，行为与 C14 前一致。`--verbose` 时另打印 `coro:
    <方法>$StateMachine <段号> -> <文件>:<行>`（构建输出即查表）。
  - 查表：`tiecc diagnose --map <行号映射文件> --method <方法限定名>
    --segment <段号>` 据映射文件反查，输出映射文件原行形态；查无
    此段/文件不可读/格式错误报 CLI-001。查表只做段号 -> 行（设计
    稿“至少做到段号 → 行的查表正确”），帧字段条目不另设查表入口。
  - 覆盖核对：`ir_verify` 对状态机入口函数核对段首行条数 == 段数
    且段号 0..段数-1 各恰一条、帧字段溯源覆盖帧类全部字段各恰一条，
    否则 TD-I-104（与 C4 的形态核对同款严格度）。
  - 局限（主机侧验证）：无真机调试器接入，映射文件与 DWARF 行程序
    在真机调试器上的一致性未验证；段首行断言以映射文件查表 + 探针
    程序为准（见设计稿 §12 C14 行验收注）。

- **D-75** Activity 载体无 ALooper 的缺口——V-C3/V-C5/V-C6 真机恢复
  路径核查结论（第 4 阶段 C15；设计稿 §7.3、§12 C15 行、§13.2；
  决策 S4-C15 (a)；D-60/D-70/D-72/D-73 的收口）——**已修**（第 4 阶段
  D-75，H1–H5；设计稿 `stage4/STAGE4-D75-DESIGN.md`，决策 S4-D75-1–
  S4-D75-8 全按推荐批；唤醒契约见 D-79；真机 V-D75-1–V-D75-3 待 H6 验证）：
  - 已修（H1–H5，Handler 唤醒通道；NativeActivity 路径不动）：
    `td_activity_init` 内建主 looper 的 `Handler`（H1），`td_task_ui_wake`
    两档分发——Handler 已建时 `Handler.post`（载体 Activity 实例自身作
    `Runnable`），否则现有 eventfd 路径（H2）；空→非空才 post 的合并协议
    `g_td_ui_wake_pending`（H3）；载体 DEX 接线 `Runnable` + `run()` +
    `nativeOnUiResume` + `__td_ui_handler` 字段 + `.so` 转发桩（H4，注册
    总数 20 → 21）；coro-demo 收紧 V-C3/V-C6 口径 + d75-demo 两页（H5）。
    完成方只入队 + post，恢复段仍只在 UI 线程上执行（R-C7 不变）；语言与
    诊断零改动（无新诊断码）。站点日志只新路径打
    `task ui resume tick: drained <n>`（n>0 才打，见 D-79）。
  - 缺口本体（代码核查，非推测）：Activity 载体无 NativeActivity
    输入队列，主线程无预备好的 native looper（Java Looper 不产生
    ALooper）；`td_task_ui_attach_looper` 无 looper 可挂，
    `td_task_ui_wake` 在无 eventfd 时 `ALooper_forThread()` 取 NULL
    即无操作。故工作池线程完成、恢复投递到 UI 归属的任务只入队
    不唤醒（`td_task_resume` → `td_task_ui_enqueue`，
    见 `td_runtime.c` 的 `td_task_resume`（:5740）与 `td_task_ui_enqueue`
    （:7166））。UI 恢复队列的排空点计数订正：原文“三处”是 D-INT-104
    之前的计数，现为 **5 处调用点 + Handler tick 新路径**：(1)
    `td_task_dispatch_permission_result` 内 D-70 (ii) 条件排空（调用线程
    是已记录 UI 线程时同步排空，`:3889`）；(2) `td_task_dispatch_tts_done`
    内同款（`:4006`）；(3) `td_task_dispatch_tts_error` 内同款（`:4019`）；
    (4) `td_task_dispatch_tts_stop` 内同款（`:4037`，D-INT-104 加）；
    (5) `td_event_fire` 尾（桥 E4：本次完成 ≥1 个桥等待者且调用线程是 UI
    线程时，`:605`）。另加 Handler tick（`td_on_ui_resume` →
    `td_task_drain_ui_resumes()`，`:7001`，D-75 修后新路径）。此外还有
    ALooper eventfd 回调（Activity 载体上不存在，只 NativeActivity）与
    宿主/测试的显式 `td_task_drain_ui_resumes()` 调用。事件分发
    （`td_event_fire`，含触摸按下）本身不排空（无桥等待者完成时）。
  - V-C5 可过（有前提）：UI恢复流程等的是权限任务；
    `onRequestPermissionsResult` 由 Android 在主（UI）线程投递
    （D-70 的前提），分发器内 `td_task_on_ui_thread()` 为真 → 同步
    排空 → 恢复段在 UI 线程上执行（R-C7：回调线程 = UI 线程时排空
    仍是 UI 线程执行，不在回调线程直接跑状态机段）。前提是权限
    未授予、真挂起：已授予时 `td_request_permission_task` 经
    granted_sync 同步完成，`等待` 走快速路径、不挂起、不测恢复；
    测试说明要求先在设置里撤销录音权限重测。演示页用独立权限
    RECORD_AUDIO，使 V-C5 首次点按即真挂起（不与 V-C1 的 CAMERA
    抢同一权限的首次弹窗）。
  - V-C6 到达时机（修前未定，修后由 Handler tick 保证、待 H6 真机核对）：
    修前：TTS 回调按 D-72 注释走 Binder 线程 → 分发器内不排空 → 恢复只入队，
    须等下一次 UI 线程分发（如一次权限回调）排空；“朗读完成”是否在朗读结束后
    立即出现，取决于 TTS 回调实际线程——代码注释称 Binder 线程，未在真机上核实。
    修后（H1–H5）：无论回调在哪个线程，`td_task_ui_wake` 都经 Handler.post 唤醒
    UI 线程 tick 排空，时延口径 ≤100ms（V-D75-3；H5 已把测试说明的到达时机由观察项
    改为时延断言）；回调实际线程仍以 log 里 `tts start/done` 行与 tick 行两相对照
    核实。事件形态 V10 不受此限（事件块在调用线程上直接执行，不经恢复队列）。
  - V-C3 取消传播的观测口径（H5 已收紧，修前的“如实记录”口径退役）：
    `td_task_cancel` 使被取消任务立即终态，等待者经 `td_resume_list` →
    `td_task_resume` 入 UI 队列；修前等待者以已取消完成须等一次排空——取消点按
    本身的事件分发不排空（无桥等待者完成时），故复查行“仍挂起”只说明自取消后
    尚无 UI 线程分发来排空恢复队列，如实记录，不硬凑。修后（H1–H5）：入队即
    Handler.post 唤醒 tick 排空，无需另一次点按，时延口径 ≤100ms（V-D75-1，
    从 `长任务已取消` 行到 `task ui resume tick` 行的时间戳相减）；复查行须为
    `等待者已取消`，不再接受“仍挂起”。真机时延待 H6 验证。
  - 工作池完成 → UI 恢复的跨线程路径（修前无唤醒机制，修后已通）：
    修前：无 looper、无 post 目标（D-73 末段的 post 机制不在 C13 范围、未做）；
    触发条件是恢复投递的归属为 UI 线程、而完成方不在 UI 线程上（工作池线程完成、
    Binder 线程回调完成）；绕法是宿主显式调 `td_task_drain_ui_resumes()`（测试用），
    或经 JNI post 到 UI 线程（未实现）。修后（H1–H5）：post 目标已在载体里补上
    （Activity 实现 `Runnable`，见 D-79），完成方在任何线程上都经
    `Handler.post` 唤醒 UI 线程 tick 排空；Handler 未建（创建失败或宿主无 JVM）
    时仍退回修前行为（只入队、靠既有排空点）。
  - ALooper_prepare 路线否决（设计稿 §4.1；S4-D75-N1 的后一半）：
    `ALooper_prepare` 只创建 looper 对象，不 pump 它；回调只在有人调
    `ALooper_pollOnce`/`ALooper_pollAll` 时才执行。NativeActivity 路径上 pump
    的人是框架的输入泵；Activity 主线程跑 Java `Looper.loop()`，只处理 Java
    `MessageQueue`，永远不调 `ALooper_pollOnce`——Java Looper 与 ALooper 是两个
    独立的循环，无桥接 API。故在 `td_activity_init` 里补 prepare 也修了等于没修：
    eventfd 写了没人读，回调永不执行（旁证：`td_task_ui_wake` 的回退档在 UI 线程上
    调 `ALooper_forThread()` 取 NULL，正因为从来没人 prepare 过；就算补上 prepare，
    取到的 looper 依然没人 pump）。补救须另起泵线程（回调跑在泵线程上，违反 R-C7
    “恢复段须在 UI 线程执行”）或在 UI 线程入口轮询（即候选 F，被候选 E 支配，否决），
    代价均大于换路线，故否决，不实施。
  - NativeActivity 路径不动：`td_input_init` 不建 Handler，唤醒仍走 eventfd
    （`td_on_input_queue_created` 挂接唯一调用点不变）；`td_task_ui_wake` 的
    eventfd 档与 `td_task_ui_resume_cb` 原样保留。宿主（无 JVM）路径不动：
    无 Handler、无 looper，测试显式排空（现有行为）。

- **D-76** 任务<…> 类型活动字段的载体形态（D-INT-102；V-C3 崩溃
  根因）：`ir_type_descriptor(Task)` 返 `""`（任务无通用 DEX
  形态），故旧行为下两处同时失效——`emit_carrier_field_get/set`
  把空串 intern 为 JNI 签名（运行时 `td_activity_field_resolve`
  因空签名报 `activity field: bad name/sig id`、get 返 0 / set 空
  操作）、DEX 载体字段物化因描述符为空跳过该字段。`开始长任务`
  读 `本对象.长任务外` 得空任务，`是否完成` 判空后 panic
  （main.t:182）。修法（针对性，不改全局描述符）：任务值是原生
  堆指针（i64 句柄，`type_size_bytes(Task) == 8`），载体字段以 `J`
  存放——新增 `ir_carrier_field_descriptor()`（Task → `"J"`，
  其余同 `ir_type_descriptor`），`emit_carrier_field_get/set` 与
  DEX 载体字段物化均走它；IR 校验器新增 **TD-I-105**：
  `td_activity_field_get/set[_text]` 的 (name_id, sig_id) 须指向
  字符串表里的非空串（编译期拦截空签名）。
  - 不改全局描述符的既有约束（保住）：合成类捕获任务仍报
    TD-D-107（`synth_classes.cpp` 的 `carrier_type_descriptor`
    未改）、JS 接口 Task 参数仍因空描述符被拦、
    `ir_signature_descriptor` 对 Task 参数仍返空。
  - 已知局限：$code 里读写 `任务<…>` 类型活动字段仍报“字段类型
    无 DEX 描述符”fail-closed（`field_type_descriptor` 未改，需
    `is_wide(任务)` 与 DEX 寄存器分配联动，另立项）。

- **D-77** 挂起任务登记表句柄命名空间与 TTS 话语被停止（D-INT-104；
  V-C2 第 2、3 轮回归：`task registry: duplicate handle 2, rejected`）。
  两处根因（均在运行时 + DEX 模板，与 D-INT-103 的文本 `==` 改动
  无关——D-INT-103 只改 IR 的 `==`/`!=` 降法与新增 `td_string_eq`，
  登记表以 int64 句柄为键、无文本比较；回归是时序相关：coro_131
  里用户取消长任务只在朗读开始后 1.3 秒（话语仍在播、随后被下
  一次 speak 以 QUEUE_FLUSH 冲掉），coro_130 里是 11.5 秒后取消
  （话语已自然播完、onDone 已到））：
  - (a) 句柄命名空间相撞：`td_task_registry` 是权限与 TTS 共用的
    一张表、键为裸 int64；权限任务取请求码（1、2、3），TTS 任务
    取朗读序号（1、2、3、…）。长任务的话语 td-tts-2（序号 2）
    被冲掉后任务永挂起（见 (b)），其条目占着句柄 2；第 2 轮循环
    演示的 `请求权限` 再登记句柄 2 即被拒，任务立即以通用码 1
    失败、`等待` 传播失败、`循环演示()` 静默死掉。修法：朗读序号
    从 `TD_TASK_HANDLE_TTS_BASE`（2^60）起分配，句柄 = 基址 +
    序号；权限请求码是小整数，两段永不相交。话语编号
    `"td-tts-<序号>"` 随之变长（26 字符内，`id_buf[32]` 装得下；
    解析的溢出守卫仍有效）。D-72 的“从 1 起”改为“从基址起”，
    其余不变。
  - (b) TTS 话语被停止无分发：Android 对已开始播放后被停止/冲掉
    （QUEUE_FLUSH）的话语只发 `onStop(String, boolean)`（API 26+
    具体方法）、不发 onDone；旧 `TieDirectTtsProgressListener`
    只转发 onStart/onDone/onError，无 onStop 路径，故被冲话语的
    任务永挂起、登记条目永泄漏（32 槽满后全部任务登记失败）。
    修法：DEX 模板加 `onStop(Ljava/lang/String;Z)V` 覆写（不调
    super——父类方法为空实现；无对应用户事件、不做任务事件通用
    转发）→ native `nativeOnTtsStop(JLjava/lang/String;Z)V` →
    运行时 `td_on_tts_stop`（记日志，不触发事件）→
    `td_task_dispatch_tts_stop`：查到 → 任务以通用码 1 失败（未
    播完不是成功完成，与 onError 同款，见 S4-C2 (b1)）；查不到
    → 打日志丢弃；排空规则同 done/error（D-70 方案 (ii)）。无
    用户事件（stdlib 无 `语音朗读停止` 事件，不新增——是 API
    追加，须另立设计批了再做）。

- **D-78** 桥结果类的运行时构造与布局冻结（第 4 阶段 E5；设计稿 §3.2、
  §5.3；决策 S4-E1 (a)）：`触摸结果`（虚表 @0、x @8、y @12，对象大小
  16）与 `广播结果`（虚表 @0、动作 @8、意图 @16，对象大小 24）由运行时
  在分发时按固定偏移构造（`td_bridge_result_touch` /
  `td_bridge_result_broadcast`：`td_alloc` + 按偏移填字段；常量
  `TD_TOUCH_RESULT_SIZE`/`TD_TOUCH_RESULT_X_OFF`/`TD_TOUCH_RESULT_Y_OFF`/
  `TD_BROADCAST_RESULT_SIZE`/`TD_BROADCAST_RESULT_ACTION_OFF`/
  `TD_BROADCAST_RESULT_INTENT_OFF` 写死在 `td_runtime.h`，与 D-69 的
  `权限结果` 常量同款做法——编译器定布局、运行时按固定偏移访问；
  字段声明顺序即布局顺序，改顺序须同步改运行时常量）。D-INT-105 订正：
  `触摸结果` 的 y 是 @12 不是 @16、大小是 16 不是 24——`整数` 是 I32
  （4 字节），编译器布局为 x @8、y @12（layout_for：偏移从 8 起、逐字
  段 align_up + type_size_bytes）；E5 的旧常量按 int64 排布（y @16、
  大小 24），运行时把 y 写到 @16，编译器在 #12 读到 x 的高 32 位、恒
  为 0，真机 V-E2 三次点按全判“上区”。`广播结果` 不受影响（两字段
  均为指针、8 字节，@8/@16、大小 24 本就正确）。虚表指针留
  NULL：两结果类无方法故字段访问不受影响，但 `属于`/虚调用会因虚表
  为空而返回假/陷阱——属已知局限，不静默错读（D-69 同款）。单字段事
  件不构造对象：按键码与网址直接以 int64 位模式经
  `td_task_complete_with_result` 完成（`td_bridge_result_key` /
  `td_bridge_result_page` 只返回位模式本身，不分配对象；与
  `td_task_dispatch_permission_result` 同款）。`广播结果.意图` 是分发
  时 JNI 局部引用原样进槽（W6 Extras 同款“帧内有效”约定）：桥完成 +
  排空都在分发这次原生调用内同步发生，等待者的恢复段在该调用返回前
  读到意图，引用仍有效（设计稿 §3.2 R-E4；后批加进非 UI 线程分发的
  事件时须先转全局引用或排除在外）。对象随任务结果永生、不释放
  （无 GC，与任务对象同款）。

- **D-79** Handler 唤醒契约（第 4 阶段 D-75，H1–H4；设计稿 §6；
  决策 S4-D75-1–S4-D75-8 全按推荐批；D-75 的修后契约登记）：
  - 创建点（S4-D75-5 (a)）：`td_activity_init` 内建（`td_ui_handler_create`，
    `td_runtime.c:2330`，在 `td_task_record_ui_thread` 之后、同一 UI 线程上调，
    调用点 `:2426`）：`Looper.getMainLooper()` → `new Handler(looper)` →
    存全局引用 `g_td_ui_handler`。类与方法 id 走 `td_jni_init_cache` 槽位表
    （`TD_JNI_CACHE_HANDLER_INIT` = 10、`TD_JNI_CACHE_HANDLER_POST` = 11、
    `TD_JNI_CACHE_LOOPER_GET_MAIN_LOOPER` = 12）。`td_input_init` 不建
    （NativeActivity 路径不动）。Handler 是 looper 绑定的、不是实例绑定的，
    已建好即跨 Activity 实例复用；建失败时下一次 `td_activity_init` 重试
    （guard 只在非 NULL 时跳过）。
  - 创建失败降级（不 panic）：任一步失败（槽位空、返回 NULL、挂起异常）时记一条
    error 日志（`ui handler unavailable: ...`），Handler 置空，`td_activity_init`
    仍成功返回——唤醒失败不是启动失败，应用靠既有排空点继续工作。`td_jni_init_cache`
    的失败 panic 政策只针对缓存槽位本身；Handler 对象创建是运行期对象创建，不适用。
    （降级被误读为“已修”的风险见设计稿 §12 R-D75-7：验收先核对启动 log 里
    `ui handler created` 行。）
  - Runnable 形态（S4-D75-2 (a)）：载体 Activity 类自身实现 `java/lang/Runnable`
    （零新类；debug 标识的接口先例同款），`run()V`（public，体为调
    `nativeOnUiResume()` 后 return）。post 的对象是载体 Activity 实例自身
    （`g_td_activity_jobject`，`td_activity_init` 每次重建时更新）；post 时取当前
    全局引用，读引用与更新同持 `g_td_sched_lock`。已 post 但未执行的 Message 持有
    旧实例的强引用——旧实例在消息执行前不会被回收；即使执行时 Activity 已销毁，
    `run()` 也只是调 native 排空（队列是进程级的，与活动实例无关），无害。
  - 唤醒分发（S4-D75-1 (a)；`td_task_ui_wake` 两档，`:7141`）：Handler 已建且
    Activity 实例非空时优先 `Handler.post(activity-as-Runnable)`；post 用调用线程
    自己的 `JNIEnv*`（每次 `td_jni_env()` 现取，不缓存；`JNIEnv` 不得跨线程共用），
    `post` 方法 id 取缓存槽位。Handler 未建、或本次 post 无法尝试（无 env、无方法
    id、无 Activity 实例）时走现有 eventfd 路径（NativeActivity 与宿主不变）。
    测试替身：post 调用点后挂可注入函数指针（默认真 JNI post，测试时经
    `td_test_set_ui_post_fn` 指计数替身，只计次数、不真 post；drain 仍由测试显式调）。
  - 合并协议（S4-D75-3 (a)；`g_td_ui_wake_pending`，由 `g_td_ui_queue_lock` 保护，
    与队列同一把锁）：入队（`td_task_ui_enqueue`，`:7166`）持锁链入节点，若标志为 0
    则置 1 并记“须 post”，否则不 post（已有待唤醒在途）；post 在锁外做（JNI 调用
    不持运行时锁）。排空（`td_task_drain_ui_resumes`，`:6936`）循环取节点直到队空，
    然后持锁复查：队仍空才清标志为 0；排空期间又有入队则不清标志、继续循环排空。
    清零只发生在持锁确认队空的那一刻——此后入队的节点必见标志 0 而 post，不丢唤醒；
    突发入队只产生一次 post，不泛滥。同步排空点（D-70 (ii) 的 4 处、桥的 1 处）同样走
    `td_task_drain_ui_resumes`，故同样遵守本协议；同步排空前已 post 的 Message
    随后执行时见队空、无操作（幂等）。旧 eventfd 路径不参与本协议：Handler 未建时
    每次入队都写 eventfd（沿用 H2 前行为）。`td_test_reset_tasks` 复位时清标志为 0。
  - post 失败的字面行为：post 返回假或抛异常时记一条 error 日志
    （`task ui: Handler.post failed, wake lost`），本次唤醒丢失，不 panic、不重试、
    **不回退 eventfd**；且 `g_td_ui_wake_pending` 保持 1（入队时已置 1，失败不复位），
    故其后入队在 Handler 路上亦不再 post（Handler 已建时 eventfd 写也被抑制），
    队列留待下一次排空点；该次排空清标志后，后续入队重新 post。应用退出时 looper
    已退出即属此情形，队列本就不再被需要。
  - 降级规则（设计稿 §6.5）：Handler 未建（创建失败或宿主无 JVM）时 `td_task_ui_wake`
    走现有 eventfd 路径；eventfd 也无时无操作，行为与 D-75 修前一致（启动时一条
    error 日志，只记一次）。post 无法尝试时同样降级走 eventfd（见唤醒分发）。
    机会排空扩展（候选 E）不做（S4-D75-4 (b)）：`td_event_fire` 与分发器原样不动；
    降级模式已有 5 处条件排空；若以后需要可单加。
  - 站点日志（S4-D75-8 (a)）：只新路径打 `task ui resume tick: drained <n>`——
    `td_on_ui_resume`（native 回调入口，`void()`，`:7001`）排空且 n>0 时打一条 info
    日志，n==0 不打（免空转刷屏）；n 计取走的节点数（陈旧投递也计——节点已从队列取走，
    `run_entry` 见终态即返回，不是完成数）。旧的 5 处同步排空点与 eventfd 回调
    调 `td_task_drain_ui_resumes()`，不经过 `td_on_ui_resume`，不打此行。
    时延 Δ 的读法：取消点按的 `长任务已取消` 行（时间 T）→ tick 行（时间 T+Δ）→
    下一次点按的复查行读 `等待者已取消`；Δ 从 test-log.txt 的毫秒时间戳直接相减；
    验收阈值 ≤100ms（S4-D75-7 (a)）。
  - DEX 改动面定格（S4-D75-5 (a) 的实际落点；设计稿 §6.2 清单第 5 项“onCreate 里
    建 Handler”是未选的一支，不采用）：只改 Activity 载体——1 个接口
    （`java/lang/Runnable`）+ 1 个方法（`run()V`，public）+ 1 个 native 方法
    （`nativeOnUiResume()V`，`make_native` 声明）+ 1 个字段（`__td_ui_handler`，
    private，`Landroid/os/Handler;`）。**字段只声明、不在 onCreate 里另建**：
    Handler 的创建已由运行时在 `td_activity_init` 内完成并以全局引用
    `g_td_ui_handler` 持有，DEX 侧只声明字段（`carrier_templates.cpp` 原文：
    “创建已由运行时完成，DEX 侧只声明字段、不在 onCreate 里另建”）。
    `run()` 由 `verify_carrier_platform` 按接口查到，native 方法走既有 0x100
    跳过规则，均不须豁免（D-INT-97/99 与 D-73 同款）。注册：
    `td_register_carrier_natives` 加一项
    `{"nativeOnUiResume", "()V", (void*)td_on_ui_resume}`，总数 20 → 21；
    `.so` 加 `Java_<pkg>_TieDirectActivity_nativeOnUiResume` 静态导出
    （`aarch64_backend.cpp` 的 `kForwarders`，activity_only，单指令分支到
    `td_on_ui_resume`；D-73 的 `nativeOnTaskEvent` 同款核对：DEX 引用的 native
    在 `.so` 的 `Java_*` 导出里存在）。NativeActivity 载体、WebViewClient、
    TTS 监听器、Receiver 类不动；`Suspend` 到 DEX 仍报 TD-I-102。
  - 演示口径注（H5）：V-D75-2（池 → UI 空闲恢复）的后台完成方是
    `@异步方法(独立线程=真)` 任务（独立线程），不是工作池 worker 线程——
    d75-demo 页头注释已披露；工作池线程完成与独立线程完成走同一条唤醒路
    （完成方在非 UI 线程调 `Handler.post`），故该页验证的是“后台线程完成 →
    UI 空闲恢复”这一条路，工作池线程完成本身无单独演示页。V-D75-1/V-D75-3
    用 coro-demo（V-C3/V-C6 口径已收紧，见 D-75）。

- **D-80** 任务组 类型活动字段的载体形态（D-INT-110；V-G3 崩溃根因，
  D-INT-102/D-76 的同类问题，对象是任务组不是任务<T>）：`任务组` 是纯
  原生标准库类（`stdlib/任务.t`，包名 `结绳.安卓`），DEX 后端从不给它
  生成 class_def。`ir_carrier_field_descriptor()` 只把 `IrTypeKind::Task`
  映为 `"J"`，`任务组` 的 IR 类型是普通 Class，于是落到
  `ir_type_descriptor` 得 `"L结绳/安卓/任务组;"`——非空，所以 DEX 载体
  字段物化（`carrier_templates.cpp:2842`）照常 emit，
  `emit_carrier_field_get/set` 的 JNI 签名（`ir_builder.cpp:866/907`）
  也是这个悬空描述符，TD-I-105 的非空检查拦不住。运行时
  `td_activity_field_resolve`（`td_runtime.c:3549`）GetFieldID 查不到该
  字段（类型类不存在），get 返 0、set 空操作；第 273 行读到空接收者调
  `.启动` 即 CheckNull trap → `td_panic_null` → SIGABRT（真机 log：
  两次 `activity field 当前组: no such field (L结绳/安卓/任务组;)`，
  分别对应 272 行写与 273 行读；tombstone `panic: null dereference
  at file 9:273`）。
  - 修法（针对性，不改全局描述符；D-76 同款）：组值是原生对象指针
    （8 字节，`type_size_bytes(Class) == 8`；`创建` lowers to
    `IrOp::Alloc` via `td_alloc`；运行时组 API 取 `void*`、以该指针为
    登记键 `td_task_group_find_or_create_locked`），载体字段以 `J` 存放
    ——`ir_carrier_field_descriptor()` 对
    `qualified_name == "结绳.安卓.任务组"` 的 Class 型返 `"J"`（按限定名
    匹配，避免误伤同名用户类）；`emit_carrier_field_get/set` 与 DEX
    载体字段物化均走它，运行时 `J` 走 GetLongField/SetLongField。
    单测 `test_activity_task_group_field_carrier_sig_j`（照 D-INT-102
    形态）；e2e `check_taskgroup_demo` 加 DEX 断言（字段 `当前组` 类型
    为 `J`，且无 `L结绳/安卓/任务组;` 引用；负面对照是旧包
    `a95fdb2b…` 的 DEX，已实核字段类型确为该悬空描述符）。
  - 已关闭（第二批小修补 B2-3/B2-4/B2-6，S4-B2-3 (a)/S4-B2-4 (a)/
    S4-B2-5 (a)/S4-B2-6 (a)）：限定名分支由通用规则取代——`IrType`
    携 DEX 形态标志（sema 决议类符号时写入；`@指代类` 绑定类为真，
    纯原生类为假；`ir_type_from` 携带；未决议标志由 verify_ir 以
    TD-I-105 fail-closed），`ir_carrier_field_descriptor()` 按标志
    判定：有 DEX 形态 → `L`，纯原生类 → `J`，`Task` 种分支不动。
    D-INT-110 单测转为通用规则断言（任务组/用户自定类/权限结果
    → `J`，`@指代类` Intent → `Landroid/content/Intent;`）。
  - 订正（B2-0 探针，设计稿附录 C.1）：上条“已知局限”称 $code 里
    读写 `任务组` 型字段“报‘字段类型无 DEX 描述符’fail-closed”是
    误记——探针实测 load/store 均编译通过，发出悬空
    `L结绳/安卓/任务组;` 直通（`权限结果` 同款）；只有 `Task` 种
    才 fail-closed。B2-4 之后才是真正的编译期 fail-closed：
    `field_type_descriptor` 对纯原生类返 `""`，
    `emit_field_access` 报 TD-I-102“字段类型无 DEX 描述符”（回归
    单测 `test_code_field_pure_native_fails_closed`；合成类捕获
    同款，`carrier_type_descriptor` 返 `""`，由调用点报 TD-D-107）。
  - 已记录的明确限制（不是缺口）：$code 内无法读写纯原生类字段
    （fail-closed + 明确诊断）；`$code` 状态交待的一般问题仍开放
    （2026-12-03 备忘，设计稿 D-B2-2），须另立设计——`J` opaque
    路径须 `is_wide` 与 DEX 寄存器分配联动（D-76 同款量级），不塞
    进小修补。
- **D-81** 通知任务形态（第 4 阶段 B1-1；设计稿 §3；决策 S4-B1-1 (a)、
  S4-B1-4 (a)、S4-B1-5 (a)、S4-B1-8 (a)）：`活动.发送通知(标题: 文本,
  正文: 文本): 任务<空>`，sema 决议为 CallBuiltin
  `td_notify_post_task`（操作数 [接收者, 标题, 正文]，无事件号/请求
  码；IR 与 `td_tts_speak_task` 同款分支，DEX 内 fail-closed，不触发
  载体）。运行时建平台任务 → 同步发送 → 成功以空完成（位模式 0）、
  失败以 -1（未授权，SDK >= 33 且 POST_NOTIFICATIONS 未授予；与取消
  码 -1 以任务状态区分，D-72 同款规则）/ -2（频道未建，
  createNotificationChannel 调用失败）/ 通用码 1 失败；不进
  `td_task_registry`（同步完成，无后续回调）。固定默认渠道（id
  `tiedirect-default`，名 `通知`，重要度 3，首次发送自动创建）与固定
  通知 id 1（同 id 覆盖）；小图标为框架 drawable
  `android.R$drawable.ic_dialog_info`（运行时 JNI 解析）；发送不自动
  申请权限、不追踪点击；发送在调用线程执行，不另起线程、不进工作池；
  DEX 零改动；不新增诊断码、不新增清单能力键。
  - 实施偏差（设计稿 §3.5 称“新增 JNI 小助手 3 个，其余调用复用现有
    助手”，实际须 6 个，均属同一固定原型模式、无口径变化）：(a)
    `setSmallIcon(int)` 返 Builder，须对象返回的 int 参调用
    `td_jni_call_object_method_int`（现有助手无 (int) 形态，且
    CallVoidMethod 只能用于 void 返回方法）；(b) SDK 判定与小图标解析
    须读静态 int 字段，新增 `td_jni_get_static_field_id`（槽 144）与
    `td_jni_get_static_int_field`（槽 150，槽位按 NDK sysroot jni.h
    的 JNINativeInterface_ 顺序核对）及 `td_jni_read_static_int`；
    (c) 其余 3 个与设计一致：`td_jni_new_object2`（Builder 构造）、
    `td_jni_new_object3`（Channel 构造）、
    `td_jni_call_void_method_int_object`（notify(int, Notification)）。
    SDK 读不到（-1）时按 >= 33 处理（fail-closed：多查一次权限）。
    单测 `test_coro_notify_task_b1_1`（未授权 -1、频道失败 -2、成功完
    成、SDK 判定、助手缺失负面对照）；sema 单测
    `test_notify_task_await_ok` 等；IR 单测
    `test_coro_notify_task_lowers_to_runtime`。
- **D-82** 语音朗读停止事件（事件块，19 号；第 4 阶段 B1-2；设计稿
  §4；决策 S4-B1-2 (c)、S4-B1-3 (a)、S4-B1-N2/N3）：`活动` 上
  `语音朗读停止(话语编号: 文本)`，事件号 19（`TD_EVENT_TTS_STOPPED`，
  接在 18 悬浮窗触摸之后；声明顺序即事件号，跨套件对照
  `test_w6_event_numbers` 同步扩展为 1..19）。运行时
  `td_on_tts_stop` 内任务分发（`td_task_dispatch_tts_stop`，被冲掉
  的话语任务以通用码 1 失败，D-77 (b) 既有行为不变）在先、事件分发
  （`td_event_fire`，1 槽包带话语编号文本）在后；事件块先跑、桥完
  成在 `td_event_fire` 内事件块之后（桥设计 §8 共存规则，桥方法见
  D-83）。取消不产生停止事件：取消只置标志、朗读继续到 onDone，
  本函数只在引擎 onStop 到达时被调；任务已终态或从未建任务时分发
  丢弃、事件照发（事件与任务独立）。`interrupted` 不暴露（只记日志）。
  DEX 零改动（onStop 转发已在模板里）；不新增诊断码。单测
  `test_coro_tts_stop_event_b1_2`（onStop 时事件块跑且任务已先失败、
  任务已终态/无任务时事件照发、取消后无停止事件、只走任务分发的
  修前形态负面对照、env NULL）；sema 单测为事件号对照扩展。
  - 实施说明（设计稿 §4.2 措辞与代码的出入）：设计稿称挂接顺序
    “与 td_on_tts_done/error 的既有顺序一致：任务分发 → 事件分发”，
    但代码里 done/error 是事件先行、任务随后；本项按任务指令取
    任务分发 → 事件分发（任务的失败先落袋，再跑事件块），与
    done/error 的顺序相反——不是笔误，是 B1-2 的既定挂接顺序。
- **D-83** 语音朗读停止事件的桥方法（第 4 阶段 B1-3；设计稿 §4；
  决策 S4-B1-2 (c)、S4-B1-3 (a)）：`活动` 上
  `下一次语音朗读停止(): 任务<文本>`，sema 决议为 CallBuiltin
  `td_bridge_next_tts_stop`，IR 操作数只 [接收者]（入口即知事件号，
  与其余 6 个桥方法同款，见 `is_bridge_builtin`）；运行时以
  (handle, 19, filter=NULL) 登记进桥等待者表，结果种别
  TD_BRIDGE_RESULT_TEXT（单字段事件直接返话语编号文本，复用
  `td_bridge_result_page` 的位模式直返，不另立结果类；无失败事件，
  fail_event = 0）。完成走既有路径：`td_on_tts_stop` 经
  `td_event_fire`（事件块先跑）→ `td_bridge_complete`（桥后完成，
  两段分离 + D-75 Handler tick / 条件排空，与桥第一批同款）；取消
  即同步摘除、销毁时挂起等待者以通用码 1 失败（E6 既有机制）。
  DEX 零改动；不新增诊断码。单测
  `test_coro_tts_stop_bridge_b1_3`（onStop 时桥等待者完成、值为话
  语编号、事件块先跑桥后完成、只走任务分发的修前形态负面对照、
  句柄隔离、已取消等待者不被完成、env NULL/句柄 NULL）；sema 单测
  `test_bridge_next_tts_stop_await_ok` 与
  `test_bridge_next_builtin_names`（t7 内置名）；IR 单测
  `test_bridge_next_lowering_passes_receiver`（7 个桥入口）。
- **D-84** 原生窗口载体 onCreate 包装的寄存器布局（第 4 阶段 CF-1a；
  设计稿 §3.1；决策 S4-CF-N2）：设计稿写 `v0=Window、v1=this
  (p0)、v2=Bundle (p1)、v3=null`，但 DEX ins 规则是 ins 占最高的
  `ins_size` 个寄存器（D-INT-81 同款：`this = registers_size -
  ins_size`），`registers_size=4、ins_size=2` 时 `p0=v2、p1=v3`，
  设计稿的编号按此规则不成立。实装纠正为 `v0=Window
  （move-result-object）、v1=null 常量、v2=this (p0)、v3=Bundle
  (p1)`，指令序列与设计一致（super → getWindow → takeSurface(null)
  → 用户体 → return），只改寄存器编号、不改语义。单测
  `test_native_carrier_oncreate_wrapper_cf1` 逐码元对照纠正后的
  布局；设计口径不改（设计稿 §3.1 的编号以本条为准）。
- **D-85** debug 面板改圆角卡片 + 右下 16dp 边距（第 4 阶段；
  用户 2026-12-09 19:39/19:42 定，只改面板外观）：面板底由
  `drawColor` 整块填色改 `drawRoundRect`（半径 12dp = 内边距
  12dp，内容起于距边 12dp 内，圆角曲线永不裁文字；依据为 AsterUI
  `dbg_paint_panel` 用 `AUI_SHAPE_MEDIUM` = 12dp）；2026-12-10
  用户定“里面四张小卡片也圆角”：四卡亦改 `drawRoundRect`，半径
  取与外框一致 12dp（用户未指定半径；AsterUI 四卡用 SMALL 8dp，
  本轮取 12dp，用户看后要改再调），半径即 pad；卡底处 v7=pad、
  v8=scaledDensity 溢到 v25/v26（头部已画完，headerCenterY/dot
  皆死；draw_card 内不用 v25/v26）、画完恢复（v7 脚注还要用）。
  须先 `drawColor(0, PorterDuff.Mode.CLEAR)` 整画布清透明
  （TRANSLUCENT surface，四角须透出下层内容；不清则旧帧直角底
  残留在四角），再画圆角；调用窗口 v1..v8（`outs_size` 6 → 8），
  面板底处 v7/v8 溢到 v21/v22、画完恢复，画笔复用 card_detail
  （8 支 Paint 不变）；尺寸 288×208dp、标题/LIVE、四卡、脚注、
  颜色、字体一律不动，不加阴影/描边，缎带不动。摆放由贴右、下边
  缘改为右、下各留 16dp 边距（尺寸不变）：面板
  `FrameLayout.LayoutParams`（BOTTOM|RIGHT）补
  `rightMargin`/`bottomMargin` = 16dp；设计稿 §1.1 几何表本就写
  “右下 16dp 边距”（面板 y = H-16-208），实装漏置 margin（全 0）
  致贴边，本轮是按设计稿补齐（AsterUI `dbg_panel_geo` 同款）。
  主机断言为设计稿 §8.2 的 H-9（`drawRoundRect` 恰 5 次：面板底
  1 + 四卡 4 + proto + 清在圆角之前 + `CLEAR` 引用 + `drawColor`
  只剩 2 参清透明；`drawRect` 仅剩绿点 1 次；margin 字段引用在
  `addView` 之前；旧直角/贴边版失败）。
- **D-86** Q_rsqrt 语言新增（第 4 阶段；设计稿
  `stage4/STAGE4-QRSQRT-DESIGN.md`；决策 S4-Q-1–S4-Q-8 全按推荐批，
  用户 2026-12-10 15:02）：移位 `<<` / `>>` 与联合 `联合` 全线接通。
  - 移位优先级 **65**（比较 60 与加法 70 之间；设计稿 §2.7.1 优先级表
    同步加 65 行，见 `stage1/STAGE1-DESIGN.md`）。`>>` 跟左操作数符号
    （有符号算术、无符号逻辑；S4-Q-2(a)）；结果 = 左操作数类型（与
    `|`/`&`/`^` 取较宽不同）；移位量硬件掩码（i32 mod 32、i64 mod 64，
    不检查、不 trap、不钳制；S4-Q-6(a)）。词法器把 `<<` / `>>` 并成单
    Token（`<<=` 仍 `<` + `<=`，`>>=` 仍 `>` + `>=`，`>>>` 为 `>>` +
    `>`）；嵌套泛型闭合 `>>` 由解析器按 C++11 同款拆成两个 `>`（原生
    `consume_close_angle` + `pending_greater_`，@code 同款待用计数；
    深度扫描把 `ShiftRight` 计为两个 `>`）。
  - 联合（S4-Q-3(a)）：新关键字 `联合`（仅 Zh 行；英文 `union` 不同注，
    S4-Q-4——不立注册表首个 En 行先例）；顶级 `联合 名 … 结束 联合`，
    成员只许 `变量`（值类型字段），不许方法/继承/基类/泛型；成员数 ≥2、
    不可带初始值、不可为可空类型；非值类型成员（文本/引用/数组）报
    TD-F-302；直接/间接自含报 TD-F-302。纯字节重解释，无 active-member
    跟踪；槽位类型 = 最大成员的 IR 类型，并列取先声明者。设计稿 §6.2
    例称 F32位槽位取 i32，但其通则为并列取先声明者（f 在先 → f32）——
    例与通则不一致，本次按通则实现（Q_rsqrt 两种槽位皆可，bitcast
    双向兜底），以本条为准。IR 新增 `IrOp::Bitcast`（同宽传送；AArch64
    用 FMOV 通用↔浮点寄存器；`ir_verify` 核对源与目标同宽）；union
    字段读写 lowering 为槽位读写 + 按需 Bitcast。`desugar.cpp` 的三处
    `std::stoll` 取值点（组件配置注解值、`#sys` 整数常量折叠）仍按
    十进制取值，0x 文本到那里会被截为 0——改 base 会动八进制配置值的
    既有语义，故不改（已知缺口）。
  - 0x 字面量（S4-Q-8，用户追加）：词法 + 解析的 0x 分支自第 1 阶段即
    已存在（设计初稿称“不支持 0x”为误核，已订正），本次只补端到端
    核实与断言（0x 取值、L 后缀、大写 0X、0x 缺数字报 TD-F-201）。
  - DEX 覆盖（S4-Q-5(c)）：DEX 只做移位——`>>` 按结果类型选 shr/ushr；
    新增 `IrOp::ShrU`（@code `>>>`，此前到 IR 即报“不支持的二元运算
    符”，R-Q-4 随本次闭环：原生恒发 LSRV、DEX 恒发 ushr）。位重解释
    先只做原生：DEX 方法内遇 `Bitcast` 报新码 **TD-I-106**（不静默；
    `error()` 助手写死 TD-I-102，故直接调 `diags_.error` 并置
    `failed_`）。
  - 验收：纯 .t 演示 `examples/qrsqrt/`（`联合 F32位` + `快速开方倒数`
    + `魔数步`），qemu-aarch64 三项断言 V-Q-1–V-Q-3；全量只涨不掉。
- **CF-2（SurfaceView）本轮不做**（设计稿 §3.5–§3.6、决策
  S4-CF-2 推荐 (a)）：现有演示无原生绘制——greeting 只有 `文本框`
  字段声明 + 创建完毕打 log，keytouch 同款 + 两事件，全仓无生产
  代码调 `td_native_window()`、无 .t 绘制 builtin 经原生窗口；
  (a) 后两演示屏幕仍是黑的（首帧黑），无画面回归，事件与 log
  照常。SurfaceView 待将来有原生绘制需求（游戏、自定义画布）时
  另立项。
- **D-INT-111** takeSurface 方法引用参数类型写错致真机启动即崩
  （第 4 阶段 CF-1；2026-12-08）：CF-1 初版把参数类型写成
  `Window$Callback2`，webview-demo 与 coro-demo 两包在
  `TieDirectActivity.onCreate` 启动即报 `NoSuchMethodError: No
  virtual method takeSurface(Landroid/view/Window$Callback2;)V`，
  V-A1/V-A4 阻塞（keytouch 包无 DEX、不受影响）。正确是
  `SurfaceHolder$Callback2`——探针 DEX（javac 产出、真机已证）
  即 `takeSurface(Landroid/view/SurfaceHolder$Callback2;)V`，AOSP
  `PhoneWindow.java` 亦然（`import
  android.view.SurfaceHolder.Callback2;`）。`javap android.jar`
  查不到 takeSurface（@hide 方法不在公开 android.jar 里），主机
  校验拦不住。修法：`carrier_templates.cpp` 的
  `build_native_on_create` 方法引用改
  `(Landroid/view/SurfaceHolder$Callback2;)V`，只改参数类型、不
  改指令序列与寄存器编号（D-84 形态保持）；单测/e2e 断言同步；
  设计稿 §3.1–§3.2 与决策 S4-CF-N2 同步订正。教训：手写框架
  方法引用须以探针 DEX 为准（javac 产出、真机已证），不得凭
  方法名推测嵌套类归属；@hide 方法不在公开 android.jar 里，
  `javap` 与平台绑定表都查不到它。审计（同批）：DEX 发射侧
  全部手写框架方法引用（`carrier_templates.cpp` 的 46 个
  `e.invoke` 三元组 + fixup 方法引用 + 11 个模板回调签名）与
  运行时 JNI 固定表（13 槽）及直接查表调用均为公开 API，且多
  数已在真机演示上跑过，唯一 @hide 的是 takeSurface；CF-4
  待用的 `takeInputQueue(Landroid/view/InputQueue$Callback;)V`
  已按 AOSP（`PhoneWindow.takeInputQueue(InputQueue.Callback)`）
  核对无误，无须纠正。回归检查
  `test_take_surface_ref_exact_dint111` 钉住完整引用字符串并
  断言错误形态不存在（改回即两处同失败）；e2e 与探针 APK 的
  DEX 方法引用逐项比对一致，且 DEX 字符串表无
  `Window$Callback2` 残留。

- **D-INT-112** CF-4 (b) 的 dispatch native 缺 .so 静态导出致 V-S7
  PKG-448 失败（第 4 阶段 CF-4；2026-12-08）：原生载体 (b) 起
  声明 `nativeOnTouchEvent` / `nativeOnKeyEvent`，DEX 侧齐全，但
  .so 的 `Java_*` 转发桩表（`aarch64_backend.cpp` 的 kForwarders）
  无此二项；build-apk 自验在 code-a-demo 报 `PKG-448: V-S7 自验
  失败: DEX 引用的 native 方法在 .so 中缺失：
  Java_com_example_codeademo_TieDirectActivity_nativeOnKeyEvent`。
  根因：V-S7 的 PKG-448 核对只在 `lib_name` 非空（原生模式）时
  跑——Activity 模式清单无 `lib_name`，该核对整段跳过
  （`apk_verify.cpp` 的 `!manifest_lib_name.empty()` 门），故
  Activity 载体一直缺这两个导出也未被拦住（实测：5d0ceeb 的
  tiecc 打 webview-demo `--carrier activity` 自验通过，其 .so
  的 DYNSYM 确无此二导出）。修法：kForwarders 补两项（非
  `activity_only`；helper 即运行时已有的 `td_on_touch_event` /
  `td_on_key_event`，与模板类同款“静态导出与 RegisterNatives
  并存”）；后端单测转发桩表由 18 枚增至 20 枚；e2e E8 pin 由
  134/2 更新为 190/4。附带：`takeInputQueue` 签名在 CF-4 已按探
  针 android.jar 以 javac 17 + D8 + dexdump 独立再验（见 CF-4
  实施报告），与 D-INT-111 的 AOSP 核对一致。教训：DEX 侧新增
  native 声明时须同步核对 .so 转发桩表与 V-S7——Activity 载体
  的“一直缺导出也过”不是导出齐全的证据，只是核对未覆盖。

- **D-INT-113** setupDebugSurface 的 setFormat 接收者写错致真机启动
  即崩（第 4 阶段 S4-DBG；2026-12-08）：缎带实施在
  `build_debug_setup_surface` 里两处（缎带/面板）把 `setFormat(I)V`
  的接收者写成 `SurfaceView`，用户真机启动即报
  `NoSuchMethodError: No virtual method setFormat(I)V in class
  Landroid/view/SurfaceView`，栈顶 `setupDebugSurface` →
  `onCreate`，两次（PID 21685、30823），(b) 包与 activity 包都崩
  （setupDebugSurface 两载体共用），V-B1/V-DBG 全部阻塞。正确是
  `SurfaceHolder.setFormat(int)`——`javap android.jar` 实证：
  `SurfaceView` 有 `getHolder()`、`setZOrderOnTop(boolean)`，无
  `setFormat`；`SurfaceHolder` 有 `public abstract void
  setFormat(int)`。修法：两处均先 `getHolder`、再对 holder 以
  invoke-interface 调 `SurfaceHolder.setFormat(I)V`，指令总数不
  变，setupDebugSurface 仍为 157 码元；单测码元/fixup 钉点同步订
  正（码元 35/40、fixup 36/41）。教训：与 D-INT-111 同类——手写
  方法引用接收者类写错；主机校验不查方法引用、拦不住；javap 能
  查到的须以 javap 为准，不得凭“方法名属于哪个类”的直觉写接收
  者。审计（本轮新增全部手写方法引用，javap android.jar API 35 /
  AOSP）：缎带——`setZOrderOnTop` / `getHolder` /
  `SurfaceView(Context)` / `addCallback` / `setOnClickListener` /
  `setTranslationX/Y` / `setClickable` / `setVisibility` /
  `getResources` / `getDisplayMetrics` / `getWindow` /
  `getDecorView` / `addView` / `FrameLayout$LayoutParams(III)` /
  `postFrameCallback` 均已核对无误；CF-4——`takeSurface` /
  `takeInputQueue`（D-INT-111/AOSP 已核）、
  `dispatchTouchEvent` / `dispatchKeyEvent`（Activity 有此二方法；
  super 目标 NativeActivity/Activity 由 CF-4 单测钉住）；7 个新
  native 方法已由 D-INT-112 的转发桩覆盖。回归检查
  `test_set_format_holder_ref_dint113` 扫描缎带/面板两处引用
  （`SurfaceHolder.setFormat` 恰 2 处、`SurfaceView.setFormat` 0
  处）并在排表层断言错误形态不存在（接收者改回即失败）；旧 (b)
  包 DEX（`1afe9d56…` / `3f938744…`）含 `SurfaceView.setFormat`，
  跑新检查失败；新包 DEX 含 `SurfaceHolder.setFormat`、无
  `SurfaceView.setFormat` 残留（dexdump 实核）。

- **D-INT-114** 缎带字体/截断/通道互换 + 点按路径判定 (c)（第 4 阶段
  S4-DBG；2026-12-09）：用户真机报字体不行、靠状态栏处被截断；
  主代理实测颜色也不对。三项修法（提交 `a5243d4` / `7d17ca5` /
  `dc3f9c2` / `2e1bb75` / `ed9a8be` / `93cafe1`，另演示加高
  `e9cd1a4`；全量 9393/9393、0 失败；e2e pin 637/653 → 680/655）：
  (1) 字体——8x8 手绘字形（`td_dbg_font.h/.c`，`td_dbg_font_gen.py`
  生成，字形表未动）；缎带 `DEBUG` 用 11sp，密度 3.0 时 scale 4，
  每字 32×32 设备 px、4px 细笔画，+45° 最近邻旋转后锯齿发虚，
  且一半文字被状态栏盖住，致细小难认。修法：渲染器侧假粗体
  （`td_dbg_draw_text` / `td_dbg_draw_text_rotated` 里
  `bold_row = row | (row >> 1)`，bit7 最左列，向右多画一列；不改
  字形表，字形抽查继续过）+ 缎带 `DEBUG` 11sp → 14sp（scale 4→5，
  文字 200×40px，落在 312×48px 斜带内）；面板 sp 不变，同享加粗。
  黄金测试白像素 846 → 1989。(2) 截断——实测几何：缎带
  SurfaceView 86×86dp、TOP|RIGHT + translation (22,22)dp；斜带
  104×16dp、中心局部 (34,8)dp，半高垂向 42.4dp → 带顶在窗口 y =
  −12.4dp；`DEBUG` 文块垂向半幅约 23dp → 文字跨窗口 y 7–53dp；
  状态栏盖住屏幕 y 0–约 71 设备 px ≈ 24dp（截图 y 0–54，926×2048
  图、比例 0.7615）→ 带顶与文字上部（7–24dp）被盖。修法：DEX 侧
  `build_debug_setup_surface` 里缎带 translationY 改为状态栏高 px
  + 34.4dp 换算 px（34.4 = 42.4 − 8），带顶恰落状态栏下沿；
  translationX 保持 22dp；状态栏高用
  `Resources.getIdentifier("status_bar_height","dimen","android")`
  + `getDimensionPixelSize` 读（android.jar 类文件解析核对，均为
  Resources 公开虚方法：`(Ljava/lang/String;Ljava/lang/String;
  Ljava/lang/String;)I`、`(I)I`；本机无 javap 二进制），得 0 回退
  24dp；86×86dp、+45°、中心 x (W-30dp) 不变，面板不动。Dialog 版
  (W-30,30) 的屏幕相对几何不能直接搬用（SurfaceView 的窗口从状态
  栏下方才开始）。(3) 颜色——代码往 RGBA_8888 缓冲（format 1，
  `ANativeWindow_setBuffersGeometry(win,0,0,1)` 钉死；`td_dbg_draw_
  window` 拒非 1 格式）里直接写 AARRGGBB 形态的 uint32 常量
  `0xFF9B2634`；小端内存字节为 [0x34,0x26,0x9B,0xFF]，SurfaceFlinger
  按 RGBA_8888 读 byte0=R → 显示 (52,38,155) 蓝色，与截图采样逐字节
  吻合。修法：新增 `TD_DBG_RGBA(r,g,b,a)` 宏，按小端 RGBA_8888 缓冲
  字节序组值 `((a)<<24)|((b)<<16)|((g)<<8)|(r)`，全部 8 个
  `TD_DBG_*` 颜色常量改走它（缎带 `0xFF34269B`、面板底
  `0xF71F1611`、卡片底 `0xF72E2621`、绿 `0xFF7DD143`、蓝
  `0xFFFF9E5C`、橙 `0xFF4DB7FF`、紫 `0xFFFF84BA`、次色
  `0xFFBEAEA4`；白/透明不受影响；首帧黑 `0xFF000000` 是碰巧对的，
  R=G=B=0）。黄金测试改按 SurfaceFlinger 的读法取通道（byte0=R），
  并加互换负面对照（旧值 `0xFF9B2634` / `0xFF43D17D` 各计 0；互换
  缓冲跑新检查失败，见 `test_dbg_color_swapped_buffer`）；新黄金数：
  缎带红 5699、白 1989、红斜率 0.805、白斜率 0.783、FNV
  `ce3d938a4bb2a059`（旧 6842/846/0.818/0.773/
  `bc5329c96e2a3275`；红+白恒 7688，文字多盖 1143 红像素），面板暗
  492432、白 17748、绿 2620、FNV `cb17842cebae91f8`（旧 509487/
  11423/1914/`8909b90558806521`）。教训：主机黄金测试须按合成器
  解释缓冲区的字节序断言通道顺序，不得按代码自身字节序读数——
  “主机数红、真机显蓝”即由此漏检。回归检查：旧 dint113 DEX
  （setupDebugSurface 157 码元、`getIdentifier` /
  `getDimensionPixelSize` 引用 0 处）跑新检查失败；新包 192 码元、
  两方法引用各 1 处（dexdump 实核）。
  点按路径判定 (c)（本轮新定性，修法待用户拍板、本轮未改契约）：
  log 169/170 里 11 次缎带区点按一次没展开面板。dexdump 实证两包
  （原生 `8ee5b6e5…`、activity `522777cc…`）的
  `dispatchTouchEvent` 完全同形：`if-nez v2, +6`——native 返回非零
  → 跳过 super、直接返回 1，返回 0 → 调 super；与
  `build_dispatch_method` 注释一致，与 git 历史一致（if-nez 分发由
  `ffd64e8` D-INT-80 (B) 引入，仅经 `32acabf` D-INT-81 修寄存器错位，
  分支方向从未改过）。`td_event_fire` 返回处理块的 x0；后端不对
  void 返回清零 x0（`td_event_fire` 注释原文）；空处理块返回时
  x0 = handle（首参、非零指针）→ `td_on_touch_event` 返 1 → super
  被跳过。结论：(a) 命中框与绘制位置错位——已排除（点按
  (1188,136)/(1149,116) 采样为实色带色 (54,44,131)/(51,41,128)，
  落在可见斜带上且在 View 命中框内）；(b) onClick 已触发但
  toggle/显隐未生效——不可达，非原因（dexdump 已证接线正确：
  `setOnClickListener`、`onClick` 调 `nativeOnDebugToggle` 后按
  返回值切面板显隐；但 onClick 从未被触发，无 `dbg fps` 行）；
  (c) 真正原因：dispatch 契约把已订阅的点按拦在 View 树之外——
  webview-demo 同时订阅 DOWN/MOVE/UP（空处理块，R7）时，三种点按
  都被 native 消费、永不进 View 树：缎带 SurfaceView 永远收不到
  点按，WebView 也收不到点按。佐证：log 169 里所谓“点链接切到
  静态页”实际是 D-INT-87 的 5 秒定时器（`main.t` 第 195–211 行，
  主页加载 00:46:20.287、静态页加载 00:46:25.173，相隔 4.9 秒），
  不是点按所致。影响：V-B1 的“页面响应”判定（链接点按/滚动可见）
  与 V-DBG-3（点缎带展开）在演示订阅触摸事件的前提下不可达，须
  用户拍板修法方向后才可验，不得以 log dispatch 行代判。候选方向
  （待用户定）：(A) void/空处理块返回 0 使 super 被调（改后端 void
  返回清零 x0 或事件分发返回值口径，属编译器改动）；(B) dispatch
  改为 native 与 super 都走（改“已消费”语义）；(C) native 侧缎带
  命中判定（`td_on_touch_event` 内按缎带几何判断点按是否落带上、
  落带则直接 toggle 面板并返回 1，缎带级修法、不改契约）；(D) 接受
  缎带在订阅触摸事件的演示里点不开，改在不订阅的演示里验
  V-DBG-3。**订正**：此前 D-INT-107 摘要口径（“native 返回 0 才
  跳过 super，非零时调 super”）与 shipped DEX 相反，以 dexdump
  为准；D-INT-107 的症状本身仍可用真实语义解释（DOWN 有处理块 →
  native 非零 → super 被跳过 → WebView 收不到 DOWN，UP 无处理块
  → native 0 → 调 super → WebView 只收到 UP，按钮缺 DOWN 故不可
  用）；R7 的推理同样倒置——订阅 DOWN 并不会让点按“进 View 树”，
  反而使其进不了 View 树；不订阅时 native 返回 0 才会调 super、
  点按才进 View 树。设计稿 §4.3 与测试说明里的相关表述随本条
  订正。
  演示主页加高（`e9cd1a4`）：用户报“无法滑动”，log 170 已证分发
  全通（MOVE 242 条、事件 8 分发），原因是演示页无溢出（度量体高
  811、文档高 827、窗口高 827，内容高 = 窗口高）；只改主页
  data: URL，追加 80 行编号行（滚动行 1–80），文档高目标 ≥2000px；
  静态对照页不动；度量上报行数值会变（只作信息、不作判定口径），
  V8/V9 判定不受影响。
  附带实测（两处预期被推翻）：keytouch 包 SHA 在 dint114 变了
  （`442a08b6…`，旧 `8e953a12…`，字节数同为 155765）——同一树重打
  一次 SHA 逐字节同（构建确定性得证）；新旧 .so 同长 144744 字节，
  差异呈 +0/+4 字节移位形态（旧 .text 片段在新 .so 里以 +4 偏移
  重现），首个 .text 差异在偏移 0xde2c——即 `td_runtime.c` 缎带改动
  （加粗/14sp/颜色）被链接进了无 DEX 的 keytouch .so（未被 GC 掉），
  致后续代码移位；keytouch 输入里只有 `td_runtime.c` 变过，归因
  成立；本轮未动链接/GC（超出范围），只报现象。正式版 SHA 也变了
  （原生 178396→178544、activity 179248→179392）：演示含 e9cd1a4
  加高内容（.so 含“滚动行”），变化在预期内；DEX 侧正式版仍 0
  debug 串。

- **D-INT-114 补轮订正：点按路径判定 (c) 有误**（2026-12-09，主代理
  复核推翻；提交 `d0f12d6` / `ecc43cf`）：本条 (c) 把
  `dispatchTouchEvent` 的 `if-nez` 分支极性读反了——称“native 返回
  非零 → 跳过 super、返回 0 → 调 super”，并据此把 D-INT-107 摘要
  口径、R7 推理、测试说明里的分发语义与 V-DBG-3 排查顺序全写反，
  还称“设计稿 §4.3 随本条订正”。实证（主代理，dint113 activity
  包 `522777cc…` 与 dint114 原生包 `8cf939d5…` 两包 dexdump 同形）：
  `0006: if-nez v2, 000c`（opcode `0x39`）——native 返回 0 → 跳到
  `000c: return v2`（跳过 super），非零 → `0008: invoke-super`
  （调 super）；`td_on_touch_event`（`td_runtime.c:3952`）有处理块
  时返 1（`answer != 0 ? 1 : 0`），`td_runtime.h` 注明“Boolean
  forwarders return 1 when the event was consumed”。所以真实语义仍
  是原设计 §4.3——0 → 跳过 super，非零 → 调 super；(c) 所称“三
  种点按永不进 View 树”不成立，候选修法 A/B/C/D 的前提随之作废
  （不再由用户拍板）。误判根源：`carrier_templates.cpp` 里
  `build_dispatch_method` 的头注释与 `test_carrier_templates.cpp`
  的 dispatch 断言注释都写着“已消费（非零）跳 return”，把极性写
  反了——if-nez 的分支条件是 v2 == 0；字节断言本身一直是对的
  （code[6]=0x0239、code[7]=6 → code[12] return），两处注释已在
  `ecc43cf` 订正。另：本条称“设计稿 §4.3 随本条订正”不实——git
  log 证实 D-INT-114 轮没有任何提交动过设计稿，§4.3 从未被改错，
  补轮只回滚了测试说明（`d0f12d6`）。本条其余内容仍有效：字体/
  截断/颜色三修、演示加高、keytouch 与正式版 SHA 变化归因、以及
  “log 169 的‘点链接切静态页’实为 D-INT-87 的 5 秒定时器”——后
  者另行订正了 V-B1（静态页导航是 `postDelayed 5000L` 所致，链接
  点按响应仍待证，须点按后 1 秒内立即变化才算）。点按路径现状：
  接线（`setOnClickListener`、`onClick` 调 `nativeOnDebugToggle`
  后按返回值切显隐）与 toggle（翻转 `expanded` 返回新值）均已证
  无误，原因仍未决——(a) 命中框错位或 (d) 面板 surface 未绘制；
  补轮在 `ecc43cf` 加诊断打点（`dbg onclick toggle expanded=` /
  `dbg surface created|changed|destroyed kind=`），一次缎带区点按
  即可判定，见测试说明 V-DBG-3。

- **D-INT-115** 缎带全文被裁 + 点按不到 onClick + 滑动失效（第 4 阶段
  S4-DBG；2026-12-09）：用户真机复验 dint114b 原生 webview 包
  （`2988cc04…`，log `test-log_172` / 截图 `1000543915_171`）：缎带
  只见“BUG”，“DE”被裁；两次缎带区点按 (1168,298)/(1148,288) 均落
  可见带上，log 有 dispatch + 事件 7/9、全程无 `dbg onclick` 行；
  随后 log `test-log_173` 多次滑动 DOWN/MOVE/UP 全到、事件 7/8/9
  全分发、文档高 3173，页面不动。三项根因 + 一项潜伏缺陷 + 一项
  探针缺口（提交见下；全量与包见测试说明）：
  (1) 框内裁切——`td_dbg_draw_ribbon_pixels`（`td_runtime.c:2226`）
  把带子 rect（104×16dp）与文字 “DEBUG” 14sp（scale 5、
  200×40px）的中心都定在 surface 局部 (34dp, 8dp)；45° 旋转后带
  子竖向半伸 37dp、文字框竖向半伸 28.3dp，中心离顶仅 8dp → 带子
  上半与文字 “DE”（上端伸至约 -14dp）画到 surface 外被裁。
  dint114 的 translationY（状态栏高 + 34.4dp）只移动整个框子，
  改不了框内裁切。修法：带子+文字中心放回 surface 正中
  (43dp, 43dp)，SurfaceView 框子 translation 改为 (+13dp, -13dp)
  对准既定缎带中心 (W-30dp, 30dp)，框 [W-73, W+13]×[-13, 73]；
  状态栏高读法（`getIdentifier` + `getDimensionPixelSize` 与三串
  常量）随之删除，`setupDebugSurface` 192 码元 → 165 码元、
  fixup 47 → 43。带子顶 -12.4dp 由屏幕角裁（与 HuxerUI 一致），文
  字框顶屏上 1.7dp、全文在屏内。主机黄金测试同步加五字母分箱断言
  （白像素按逆旋转映射回未旋转文字坐标，按字母分箱；密度 3.0、
  中心 43dp）：新黄金数缎带红 9422、白 3167、红斜率 0.954、白斜率
  0.933、FNV `3b63c7a0b9675861`（旧 5699/1989/0.805/0.783/
  `ce3d938a4bb2a059`），五字母 D/E/B/U/G = 677/588/712/600/590
  （全部 > 0）；负面对照：中心临时回 (34,8) 时红/白/FNV 恰回旧数、
  五字母分箱全为 0、6 项失败，恢复 (43,43) 后 0 失败。教训：主机
  黄金测试只数红/白像素总量与斜率、不查五个字母是否齐全，放过了
  “DE”被裁。
  (2) dispatch 分支极性倒置——**点按 (a) 与滑动失效的真正原因，
  同一根因**。`build_dispatch_method` 用的是 `if-nez`（0x39）：
  dexdump 自解 dint114b 原生 webview 包
  `0006: if-nez v2, 000c // +0006`，`000c` 是 return——if-nez 在
  v2 != 0 时分支，故 native 返回非零（有 .t 处理块，`td_on_touch_
  event` / `td_on_key_event` 均 `answer != 0 ? 1 : 0`）→ 跳过
  super、直接返回 1；返回 0（无处理块）→ 落下调 super。与设计稿
  §4.3 / S4-CF-N5 / R7 的契约（0 → 跳过 super，非零 → 调 super）
  正好相反。后果：webview-demo 同时订阅 DOWN/MOVE/UP（R7 空处理
  块）时，三种点按全被拦在 View 树之外——缎带 SurfaceView 永远
  收不到点按（onClick 永不触发），WebView 也收不到点按（滑动、
  链接点按全不通）；反之不订阅时 native 返 0 才会调 super、点按
  才进 View 树。D-INT-114 (c) 对代码的读法是对的（“三种点按永不
  进 View 树”），补轮称“if-nez 的分支条件是 v2 == 0”才是错的
  （if-nez 在 v2 != 0 时分支，if-eqz 才在 v2 == 0 时分支；补轮引
  用的 dexdump 行本身 `if-nez v2, 000c` 即是证据——目标 000c 是
  return，不是 super）。修法：builder 改用 `if-eqz`（0x38），
  代码与契约一致，契约本身不动；设计稿 §4.3 的代码引用与
  `CARRIER-DECISIONS.md` S4-CF-4 的括号注随之订正（语义表述本
  来就是对的，只改操作码引用）。dex 测试钉死新操作码
  （`code[6] = 0x0238` if-eqz）与分发尾形。
  (3) 潜伏 `_sv` NPE——`__td_dbg_ribbon_sv` 与 `__td_dbg_panel_sv`
  字段在 `carrier_templates.cpp:2903-2904` 声明，但全仓无任何写
  入；dexdump 证实旧包 `setupDebugSurface` 里无此二字段的 iput，
  `onClick` 两处 iget `__td_dbg_panel_sv`。首次点缎带成功触发
  onClick 时，`setVisibility` 调在 null 上即 NPE。修法：
  `setupDebugSurface` 里缎带 addView 后存 `__td_dbg_ribbon_sv`
  （v9）、面板 addView 后存 `__td_dbg_panel_sv`（v6）；dex 测试
  钉死两处 iput（码元 85 `0xF95b`、138 `0xF65b`）与 fixup（86、
  139）。
  (4) dispatch 探针缺口（本轮新加，D-INT-112 同款）——探针
  `nativeOnDebugDispatchProbe` 已在运行时注册表（`kActivityNatives`
  8 项）与 DEX 声明，但 .so 转发桩表 `kForwarders` 缺此项，原生
  模式自验 V-S7 会报 PKG-448。修法：补转发桩（helper
  `td_on_debug_dispatch_probe`），后端测试导出表 27 → 28 项。
  另：探针 fixup 偏移初版写错（12，应为引用字 13；`patch_compiled_
  refs` 按 `code_offset` 写表索引，写 12 会覆盖 invoke 操作码），
  已纠正为 13，dex 测试钉死 `find_fixup(*dt, 13)`。
  探针与滚动打点（本轮新加，供真机判定）：`nativeOnDebugDispatchProbe`
  只记 DOWN/UP（MOVE 跳过），日志行 `dbg dispatch action=%d
  (%d, %d) super=%d ribbon=screen(%d,%d) %dx%d clickable=%d pressed=%d
  vis=%d`（字段为空时 `ribbon=null`；super 语义：0 = super 未调或
  super 返 false，1 = 某 View 消费了此次点按）；`dispatchTouchEvent`
  16 码元（探针 [12]–[14]、[15] return，两路汇合于 [12]），
  `dispatchKeyEvent` 保持 13 码元、不调探针；方法数原生 24 → 25、
  活动 31 → 32。演示主页 JS 加 scroll 监听 + 每秒轮询，上报
  `滚动Y=` / `轮询滚动Y=`（`window.scrollY`）。判定树（见测试说明
  V-B / V-DBG-3）：super 真 + scrollY 变 → WebView 滚了但屏上没动
  （渲染/合成问题）；super 真 + scrollY 恒 0 → WebView 收到点按但
  不滚；super 假 → View 树没消费。
  (5) 探针正式版泄漏（打包时发现，D-INT-115 补）——`build_dispatch_
  method` 无条件给 `dispatchTouchEvent` 加探针 invoke，fixup 在
  DEX 方法表里建 `nativeOnDebugDispatchProbe` 引用；而 8 个 debug
  native 声明本身受 `debug_build` 门控（正式版不发射）。dint115
  首版打包实测：正式版两包 strings 各 1 条
  `nativeOnDebugDispatchProbe`（dint114b 为 0 条），V-DBG-8
  （正式版 DEX 含 debug 的串 0 条）不成立。修法：`build_dispatch_
  method` 加 `debug_build` 参数（默认 true），探针只在 debug 构
  建时加；正式版 `dispatchTouchEvent` 回 13 码元、[12] 即 return。
  回归检查 `test_dispatch_probe_debug_only_dint115`：两载体正式版
  均 13 码元、无探针 fixup、无该方法声明；重打后正式版两包
  strings 回 0 条（新 SHA 见测试说明包表）。教训：DEX 新增 native
  声明须同步核对正式版门控——声明受门控、调用点不受门控时，fixup
  仍会把名字写进方法表。

- **S4-SF** 缎带与面板文字改用系统字体（第 4 阶段 S4-SF；2026-12-09）：
  用户 09:10 定“直接用系统字体就行了”，09:21 点“全按推荐批，开工”
  （设计稿 `stage4/STAGE4-DBG-SYSTEMFONT-DESIGN.md`，决策清单
  `DBG-SYSTEMFONT-DECISIONS.md`，S4-SF-1–S4-SF-11 全按推荐实施）。
  附带已知缺陷：dint115 真机截图（09:09，`1000544109_175`）面板标题
  `TieDirect Performance`（位图宽 1008px）压住 767px 起的绿色 `LIVE`，
  换字体时一并修。实施三提交：SF-2 `6d44245`（运行时）、SF-1
  `b6b9169`（DEX）、SF-3 `625ff6b`（主机测试）；DEX 全量 4380/4380、
  运行时 2445/2445，0 失败；7 包重打于 `~/workspace/carrier-fix-b/sf1/`
  （新 SHA 见测试说明包表，dint115 包已作废）。
  (1) 渲染路径 (a)——DEX 侧 Canvas/Paint 直接画缎带与面板文字
  （Typeface.DEFAULT），不走 native JNI 转发。删位图字形表（`td_dbg_font.c`
  / `.h`，121 行）、像素绘制函数、badge 状态（`TdDbgState` / `g_td_dbg`，
  483 行）、7 个旧 debug native 方法（Setup/SurfaceCreated/SurfaceChanged/
  SurfaceDestroyed/Frame/Toggle/IsExpanded）、ANativeWindow 缎带引用；
  新增 DEX 方法 `drawDebugRibbon`（118 码元）与 `drawDebugPanel`
  （715 码元），字段 13 → 25 个（新增 `__td_dbg_scaled_density`(F)、
  `__td_dbg_win_w` / `__td_dbg_win_h`(I)、`__td_dbg_expanded`(Z)、
  8 支 Paint 字段）。字体与字重：Typeface.DEFAULT；DEBUG/标题/LIVE/
  卡值加粗（DEFAULT_BOLD），卡标签/卡说明/脚注常规；全部抗锯齿。
  字号单位：文字 sp 经 `scaledDensity`、几何 dp 经 `density`（setup
  同读两值，新增 `__td_dbg_scaled_density` 字段）。缎带旋转：
  `canvas.save()` → `rotate(45, cx, cy)` → `drawRect` → `drawText`
  → `restore()`；x = cx − measureText("DEBUG")/2，基线 y =
  cy − (ascent + descent)/2（FontMetrics 居中；`drawText` 的 y 是基线
  不是左上角）；缎带字号 14sp → 12sp 两步规则（measureText 超带子长
  即缩）。面板每秒全重绘，不做文字层增量。视觉口径不变：缎带
  86×86dp、+45°、RGB (155,38,52)、白字 DEBUG 14sp；面板 288×208dp、
  标题 + LIVE、四卡、脚注——尺寸、颜色、角度、文案、布局数值全不变。
  (2) 只留一个 native 方法——`nativeOnDebugLog(String)` 转发 `td_log`
  （`td_runtime.c:2045`：`td_jni_copy_string` 取 UTF-8 → 异常时
  `td_jni_check_exception_logged`（Occurred → Describe → Clear，取串
  失败即 return）→ `td_log(0, "%s", text)` → `free`）。5 行诊断行
  格式串与 tag 逐字保留（DEX 侧今天没有任何日志入口，走
  `android.util.Log` 会断掉用户上传 test-log.txt 的工作流）；.so
  转发桩表 `kForwarders` 删 7 个 badge 映射、加 1 项
  `nativeOnDebugLog` → `td_on_debug_log`（D-INT-112 教训：DEX 声明
  与 .so 桩表须同步）。SF-2 偏差（已记）：`td_on_debug_log` 签名用
  `void* msg` 而非 `jstring`（本 TU 不含 jni.h，全部 native 入口一律
  用 `void*`）；`test_backend.cpp` 的 3 项按“配对”删——`kJava` 与
  `kHelpers` 是并行数组、循环共用下标与界 `28`，只删 `kHelpers`
  3 项会下标错位、尾部读 NULL，故同步删对应 3 个 `kJava` 项并改
  `28 → 25`；`td_dbg_font_gen.py` 保留未删（构建/CMake/现行文档无
  调用规则，历史文档有提及，现为孤儿脚本，待主代理决定去留）；
  `td_on_destroy` 实际位置 :6314，非设计稿所写 :5633（行号过期，
  内容无误）；`tests/backend-aarch64/run_tests.py:89` 的
  `ALLOWED_UNDEFINED` 仍有 `ANativeWindow_fromSurface` / `release`
  两项及缎带注释——允许列表，留着无害，仅注释过期。
  (3) 标题/LIVE 不重叠——量宽 + 右对齐 + 缩字/截断硬规则：LIVE 恒
  右对齐（liveX = panel_w − pad − liveW），永不移动；标题 14sp 量宽，
  titleX + titleW + gap <= liveX 则画，否则缩 12sp 重测，仍放不下则
  `TextUtils.ellipsize` + `TextPaint` 拷贝 + `TruncateAt.END` 截断；
  规则须使重叠在任何密度与字号下都不可能发生（系统字体下标题约
  477px，位图时 1008px 压住 767px 起的 LIVE）。
  (4) 展开标志回 DEX 字段——`__td_dbg_expanded`(Z)，setup 不再读
  native 初态，面板初态恒 GONE；旋转后 activity 重建、面板收起（回
  Dialog 版原行为，已记为风险；V-DBG-6 判据说明同步改——D-INT-115
  前的“面板仍是展开态”口径作废）。
  (5) 主机黄金测试退役——主机没有 Roboto，任何主机画像素 golden
  都是假 golden。改为结构断言 + 绘制调用断言（H-1–H-7，含负面对照：
  dint115 旧包 classes.dex（13,996 字节）含 7 个旧 native 方法 +
  dispatch 探针，无 drawDebugRibbon/drawDebugPanel、无
  nativeOnDebugLog，跑新检查失败；新 DEX 通过）。字形正确性只由
  真机截图判定——此验证降级已在设计稿 §8.1 明写，不要在主机上硬造
  字体断言。H-1–H-7：drawDebugRibbon 118 码元（45.0f 常量在 [55]
  `0x4234`；save→rotate→drawRect→drawText→restore 调用序；两次
  measureText 均在 rotate 前；`"DEBUG"` 串 2 次；getFontMetrics/
  ascent/descent 在）；drawDebugPanel 715 码元（LIVE measureText
  在 LIVE drawText 前；fit 规则分支指令存在；TextUtils.ellipsize
  在；drawRect 5 次、drawText 15 次、drawColor 1 次；卡标签串逐字；
  脚注串 `Blit --%% / %d x %d`；win_w/win_h 字段在；无
  save/rotate/restore）；H-5 汇总：5 行诊断格式串逐字 + 每方法
  String.format 与 nativeOnDebugLog 在；7 个旧 native 缺失 +
  nativeOnDebugLog 在；setup 165 → 373 码元、fixup 43 → 103；
  onClick 24 → 44 码元；surface 回调 24/20/20 → 52/66/34 码元；
  doFrame 87 → 115 码元；e2e pin 705/664 → 1436/660；方法数活动
  32 → 28、原生 25 → 21；字段数活动 15 → 27、原生 14 → 26。
  (6) SF-1 实施中发现并修复的两处校验器问题（教训）：
  (a) drawDebugPanel 的 `this` 寄存器超限（D-INT-101 同款，校验项
  144）——字段访问（22c 格式）的对象与目标寄存器位域均为 4 位
  （v0–v15），`this`=v29（registers 32，ins 3）被截断成 v13。
  修法：方法开头 `move_reg(0, 29, true)` 把 `this` 搬进 v0，全方法
  字段访问一律以 v0 为对象寄存器；holder 不常驻，首尾各读一次进
  调用窗口 v2。其余 4 位位域指令已核对无高位寄存器：invoke 35c
  参数全在 v1–v6 调用窗口；invoke-range 首寄存器可任意；binop
  （23x）、new_array 外的 22c、branch21t（21t，8 位）均可。
  (b) doFrame 的 log_format 复用宽值寄存器（D-INT-98，校验项
  143）——校验器是**线性扫描**（定义支配使用；发射器从不跨宽窄
  复用寄存器），`log_format` 原用 v0/v1 作临时（fmt/arr），把宽值
  `now`（v0–v1，长整对）写成窄值；线性扫描随后在首帧块的
  `iput-wide v0, v7`（offset 103，`0x705a`）处判错——即使该块控制
  流上只经 `first_off` 到达。修法：doFrame 的 log_format 临时改为
  fmt=v2、arr=v3、box=v6、idx=v8、res=v9（v2/v3 为已死的 elapsed
  宽值、v6 为已死的 cmp 结果、v8–v9 为从未读的入参 frameTimeNanos；
  参数 v4/v5 不动）。教训：宽值寄存器即使在某分支上已死，只要线性
  顺序上后方仍有宽值使用，就绝不能复作窄值临时。
  另两项实施教训：(c) `Paint.setTypeface` 返回 Typeface（非 void），
  调用后须接 `move-result-object`，漏即校验失败；(d) `aput-object`
  是 0x4d 不是 0x4b（0x4b 是 aput），操作码取值须以
  `dex_emit.cpp` / `dex_verify.cpp` 两表为准、与 `ir_to_dalvik.cpp`
  交叉核对，不可凭记忆写；(e) fixup 偏移指向引用单元（操作码 +1），
  码元锚点断言须用操作码位置（setup 的 setVisibility 在 [123]、
  postFrameCallback 在 [369]，不是 fixup 偏移 124/370）；(f)
  `find_method_access_off` 这类“首个静态方法”定位须跳过私有方法——
  SF-1 后 draw 方法（私有）method_idx 排在首个静态 native 之前。
  另：Android 方法签名核对——JDK 21 为 JRE-only，`javap` 不可用，
  改用 Python 解析 android.jar 内 .class 文件的方法/字段表核对，
  全部确认（`Canvas.save/rotate/drawRect/drawText/drawColor/restore`、
  `Paint.setAntiAlias/setColor/setTypeface/setTextSize/measureText/
  getFontMetrics`、`Paint$FontMetrics.ascent/descent`、
  `SurfaceHolder.lockCanvas/unlockCanvasAndPost`、
  `Typeface.DEFAULT/DEFAULT_BOLD`、`TextUtils.ellipsize`、
  `TextPaint.<init>(Paint)`、`TextUtils$TruncateAt.END`）。
- **D-INT-116** sf1 包启动即崩 `VerifyError [0xF8]`（第 4 阶段
  S4-SF；2026-12-09）：用户真机两次启动同错（PID 28613/4201）：
  `VerifyError: Verifier rejected class com.example.webviewdemo.
  TieDirectActivity: void drawDebugPanel(int, int) failed to verify:
  [0xF8] register v3 has type Conflict but expected Reference:
  java.lang.String`，崩在类加载（`Class.newInstance`），应用起不
  来；sf1 7 包随即作废。
  根因：drawDebugPanel 标题段把 float（两次 sum 与 12sp 缩字临时
  值）与标题 String 共用 v3——fit 路到 00e4 合并点时 v3 是 float
  （00ad/00af 与 00c4/00c6 的 `add-float v3`、00b7/00b9 的
  `const/high16 v3` + `mul-float v3`），截断路到 00e4 时 v3 是
  String（00d9 `const-string`、00e3 `move-object v3, v6`），两路
  合并成 Conflict，00f8 的 `drawText(String, F, F, Paint)` 要
  String 即拒载整类。源注释“标题串常驻 v3（fit 路为原串）”是错
  的——fit 路 v3 是 float 宽。主机 DEX 校验器漏过：线性扫描
  （143/144）只按程序顺序取“最后一次写”的类型，不建 ART 那种
  合并类型推导（与 D-INT-98 的 143、D-INT-101 的 144 同类缺口）。
  修法：pad+dot、两次 sum、12sp 缩字临时值一律改走 v4（v4 在此
  处已死；截断路 avail 也是 float，两路合并不冲突），v3 在到达
  drawText 的全部路径上恒为 String；指令数不变，drawDebugPanel
  仍为 715 码元。`drawDebugRibbon` 干净（唯一合并是 fit 分支，
  v7=“DEBUG” 两路皆 String）；`format_string` 直线无分支。
  校验项 145（主机校验器，`dex_verify.cpp`，接 143/144 之后）：
  建模 ART 的寄存器合并类型推导——每条指令入口状态做定点数据流
  （worklist），分支目标与 fall-through 均继承出口状态，try 覆
  盖区内的指令另以处理块入口为后继；同一寄存器在合并点上既有原
  始类型又有引用类型（或宽窄不一致）即 Conflict；只有 Conflict
  （或类型错配）的寄存器被某条指令按特定类型使用时才报——合并后
  先覆写再读的不报（如 drawDebugPanel 合并点的 v5/v6），不造假
  阳性；Unknown 一律放过，只判已知错配；switch payload 解码失败
  只留 fall-through（漏报、不误报）；invoke-polymorphic/custom
  （0x79/0x7a）未建模。两处 ART 语义细节：(a) const 0 记 MT_Z
  （ART 视 const 0 为 null，DEX 编译器以 `const/4 v, 0` 表 null；
  retObject 夹具 `const/4 v0, 0; return-object v0` 即此形态；MT_Z
  与原始/引用合并时向对方退让，与宽值合并成 Conflict）；(b)
  const/4（11n）的寄存器取低 4 位（a4），143/144 的 `rw_def_n
  (a8)` 在此误标另一寄存器（a8 是“字面量<<4|寄存器”），本项不
  沿用——该误标只弱化 143/144（假阴性），未修，不属本轮范围。
  测试（`test_dint116_merge_type_conflict`，10 断言）：正向修后
  载体 DEX 通过；负向把标题段 6 处 v4 改回 v3（复现 sf1 旧形），
  首错确为 `drawDebugPanel@248`（即真机崩溃的 0xF8 处，校验项
  145）；只重算校验和的对照通过。初版 145 曾误报 48 项（两处真
  假阳性：const/4 取 a8 错标寄存器；const 0 未作 null 兼容），修
  后 dex_verify 267/267 全过，dex 全套 4390/4390（SF 轮 4380 +
  本轮 10）。
  另：本轮全量复跑发现 SF-1 遗留的后端测试过期——SF-1（b6b9169）
  删了旧 7 个缎带 native、kForwarders 同步删 7 加 1，但后端测试
  的 kJava/kHelpers 仍期望已删的 4 个 debug 转发桩（setup/
  surfaceCreated/surfaceChanged/surfaceDestroyed），致
  backend-aarch64 1224 通过、12 失败（4 符号 ×3 检查）。SF 轮
  全量日志（ALL DONE 01:06:53）是实施前（00:48–01:06）的旧
  日志，未能拦住此缺口。本轮只改测试期望：删 4 个已删桩、补
  nativeOnDebugLog（SF-1 所留唯一 debug 转发），25 项 → 22 项，
  不改任何实现行为；in-process 测试 1236 通过、0 失败。
- **D-INT-117** dint116 包启动仍崩 `VerifyError [0x116]`（第 4
  阶段 S4-SF；2026-12-09）：用户真机两次启动同错（PID 3078/
  11167）：`VerifyError: Verifier rejected class
  com.example.webviewdemo.TieDirectActivity: void
  drawDebugPanel(int, int) failed to verify: [0x116] register v14
  has type Float but expected Integer`，崩在类加载；dint116 4
  个 debug 包随即作废。
  根因（与 D-INT-116 不同类）：不是合并冲突，是发射器把错误的
  寄存器传给了 invoke 实参——0116 的 `Integer.toString(v14)` 要
  int，但 v14 在全方法只被写成 float（0044/0046 的 `add-float
  v14`，某 Y 位置浮点临时值）；FPS 整数是第一个 int 参数 v30
  （0114 `if-lez v30, 011c` 守的就是这处 toString）。全方法审
  计（drawDebugPanel 62 处 invoke + drawDebugRibbon 12 处
  invoke，逐条核对实参寄存器类型与被调签名）又发现 4 处潜伏
  点：017d/018d 的 `Integer.valueOf(v15)`（v15 是 float，
  FontMetrics.ascent；守卫 016e/0170：fps>0 或 frame_max_last>0
  即进分支，真机 fps=120 可达，必崩）与 0297/029e 的
  `aput-object v6, v5, v24`（索引 v24 是 float）；另有一处值错
  误（非类型错）：0296 脚注第一格索引应为 0、实发 `const/4 v8,
  #int 1`（029d 的 1 是对的），只改寄存器不改此值，footer 会成
  `"Blit --% / null x <H>"`。017d 的目标 int 定为 v31：
  `carrier_templates.cpp:1997` 写 `format_string("%d ms", {31},
  ...)`；doFrame 注释（:2346）“FRAME 卡的值是 1 秒窗口的
  frame_max_last”；doFrame 调用点只传 `(fps, frame_max_last)`，
  每帧间隔只存 `__td_dbg_frame_last` 字段、不作参数传入，调用点
  签名不动（红线）；值与 `"Max %d ms"` detail 回显是本意。已核
  无问题：0x0f8（D-INT-116 修点）、0292/0299 的
  `Integer.valueOf(v2/v3)`（刚 `iget win_w/win_h:I`）、0182/
  0192 的 aput（索引 v5=`const/4 #int 0`）、0198–0289 及 02a0
  之后全部 invoke。
  深层根因：4 位位域静默截断——35c invoke 参数、`const/4` 目
  标、`move/convert` 两端等均为 4 位位域，≥16 的寄存器被静默截
  断成低 4 位（30→v14、31→v15、24→v8）；`const4_unit0` 不掩码
  reg_a：reg 24 的高位（0x18）漏进字面量位域，致 i=0 与 i=1 都
  发成 `const/4 v8, #int 1`（0296 的 1 是漏入值、应为 0；029d
  的 1 是字面量本值、恰对）。35c 编码：unit0 = op | (G<<8) |
  (A<<12)，A=参数个数、G=第 5 参数寄存器；unit2 = C|D<<4|E<<8|
  F<<12。旧 toString 码元 `0x1071/0x001e`，旧 valueOf `0x1071/
  0x001f`（D 槽的 1 为发射器残留，ART 只读前 A 个参数）。
  修法（等码元，drawDebugPanel 仍 715 码元）：(1) 0116 的
  toString 实参改 v30（fps）；(2) 017d/018d 的 valueOf 实参改
  v31（frame_max_last）；(3) 脚注 `format_string` 的 idx_reg
  由 24 改 8（v8=scaledDensity 在脚注处已死，其后只读 v1/v2/
  v3/v4/v5/v6/v21，且 idx_reg=8 与 args {2,3}、临时寄存器
  {4,5,6}、res_reg 21 均不冲突）；(4) 0296 的 `const/4 v8` 值
  改 0。单参 toString/valueOf 改走 `/range`（首寄存器 16 位位
  域，与 35c 同为 3 码元，码元数不变）。脚注原拟策略 A
  （`const_int` 在 reg≥16 时改走 const/16，idx_reg 仍 24，panel
  715→717），后改策略 B（idx_reg 24→8，panel 回到 715 码元，
  审计地址不变）：索引改 v8 使旧 DEX 可由修后 DEX 等码元重建
  （负对照所需）；`const_int` 的 const/16 分支保留作根因加固
  （本次无调用方触发——改后无任何调用方传 reg≥16，防后患），
  注释已同步说明。
  校验项 146（主机校验器，`dex_verify.cpp`，接 145 之后）：145
  只分原始/引用/宽三类（MT_P 含 int 与 float），0x116 的 float→
  int 错配看不见。本项沿 145 的定点数据流（worklist、分支/
  switch/try 后继、入口状态），把原始类型细分为 int（FT_I）与
  float（FT_F），格 FT {U,I,F,R,W,H,C,Z}；int 上下文只接受 I/Z，
  float 上下文接受 F/I/Z（ART 接受 Integer 作 float——float 常
  量只能经 const 装入，const 位模式无法区分 int/float；dint115
  包的 const→float 运算在真机上已通过即为证），引用上下文只接
  受 R/Z，宽值只接受 W；I 与 F 合并成 Conflict；只在寄存器被按
  特定类型使用时才报，合并后先覆写再读的不报（145 同款策略）；
  Unknown 一律放过，只判已知错配；switch payload 解码失败只留
  fall-through；invoke-polymorphic/custom（0x79/0x7a）未建模。
  检查范围：invoke 实参（含 this，按签名逐参核对 int/float/
  引用/宽值）与 aput/new-array/array-length 的 int 操作数。
  aget（0x44）兼管 int/float 数组，统一记为 I（float 数组值被记
  成 I 时作 float 用仍通过，作 int 用会被漏过——载体方法中无此
  形态，已写进块首注释）。22c 字段访问的目标寄存器取 a8（8
  位）——但 iget/array-length 的目标寄存器是 4 位 A，必须取
  a4：146 初版误用 a8 致好 DEX 在 0xEE 误报（`add-float v5` 的
  v5 在 00ea 的 iget 后未被重定义为 float，因 a8=0x42 越界致
  ft_def 空操作），已修为 a4（0x21 array-length、0x52–0x58
  iget）。教训：12x/22c 的目标寄存器是 4 位 A（a4），21c/23x/
  11x 才是 8 位（a8）；145 用 a4 是对的。工作表用最小堆
  （`std::priority_queue`，按 pc 升序；新增 `#include <queue>`）：
  145/146 原栈是深度优先、fall-through 优先，会先探到 "--" 路
  直抵脚注、再回头处理分支目标里的 FRAME 卡，首错会是 0x297
  而不是更早的 0x17d（实测：stage1 首错曾为 @663 而非 @381）。
  最小堆保证首错即最低地址的缺陷，与审计地址顺序一致。只改了
  146，145 仍用栈。
  测试（`test_dint117_invoke_int_float`，24 断言；dex_verify
  267→291）：由修后 DEX 等码元重建 dint116 旧 DEX（5 处改回旧
  形态），首错须为 0x116（278）；再逐处恢复修法，首错须依次推
  进 0x17d（381）→ 0x18d（397）→ 0x297（663）→ 0x29e（670）
  → 通过；另断言脚注第一格索引值为 0（`0x0812` = const/4 v8,
  #int 0，值错误、146 不判、须单独钉）。定位按码元值扫描：
  toString /range {v30} 恰 1 处、valueOf /range {v31} 恰 2 处、
  脚注 aput (0x064d, 0x0805) 恰 2 处。
  全量：14 套件全 exit 0（dex 4414/4414；e2e pin 同步后单跑亦
  过，见下）。4 个 debug 包在 `~/workspace/carrier-fix-b/
  dint117/` 重打（webview 原生 `e09dba87…` 181,224 字节、activity
  `b1d99065…` 182,124 字节、coro 原生 `80ebbc59…` 179,167 字节、
  activity `02620466…` 180,067 字节；字节数与 dint116 包同），
  每包三重验证（tiecc verify-apk 通过、apksigner v2/v3 均为
  true、dexdump 逐包核 5 处地址 + dispatch `if-eqz v2` ×2 +
  `SurfaceHolder.setFormat` 2 处 + `SurfaceView.setFormat` 0
  处 + 旧 7 native 0 处）。e2e 载体模板 pin 同步（`tests/e2e/
  run_e2e.py`，单独提交）：carrier_templates.cpp 1441/660 →
  1468/662、dex_verify.cpp 815/3 → 1651/3（+836 与 146 提交一
  致）；初版编辑失败是 old_text 用了双反斜杠 `\\t`/`\\n`，文
  件里是单反斜杠 `\t`/`\n` 的 Python 转义，已用 Python 脚本重
  做并单跑 e2e 确认通过。

- **D-INT-118** 缎带点按到不了 onClick（第 4 阶段第二批小修补；
  2026-12-09）：用户真机报“3 个 apk 都一样点击不显示”——
  bridge-demo 原生/安卓窗口、taskgroup-demo 安卓窗口三包缎带点
  按均不出面板。log 为证：bridge-2 日志 18:46:23–18:46:32 九次
  缎带区点按（(1130,108)…(1148,126)，均在缎带屏上矩形
  (979,-42) 279x279 内）全部 `super=0`、无 `toggle expanded`
  行，且每次都把演示步进了（event 7 已分发）；而顶栏点按
  （(608,301) 等）因广播发送分支末尾 x0 非零而 `super=1`。同一
  处理块按路径返 0/1，证明返回值是残留值，不是“已订阅”信号。
  根因：分发决策用了处理块的 x0。`td_event_fire`
  （`td_runtime.c:566`）返回处理块的 x0，注释明写 void 处理块
  的 x0 未定义（后端不在 void return 时清零），调用方须忽略 void
  事件的返回值；但 `td_on_touch_event`（`:3631`）、
  `td_on_key_event`（`:3674`）、`td_on_overlay_touch`、原生输入
  泵（`:2768` 附近）四处却用 `answer != 0 ? 1 : 0` 作分发决策。
  空处理块（webview-demo）返回时 x0 恰为 handle（非零）→ 误打
  误撞透传，dint117 轮 V-DBG-3/V-B1 才过的；有实体的处理块
  （bridge-demo、taskgroup-demo）在演示步进路径上末尾留 x0=0
  → native 返 0 → super 被跳过 → 点按永不到 View 树。设计
  §4.3 的契约本就是“有处理块 → 调 super”，不是“处理块返回非零
  → 调 super”；webview-demo 源码注释（`main.t:425-435`）“订阅
  本身即让 dispatch 返回非零”写的是设计假设，实现没做到。第二
  批 diff 未动分发代码（`git diff main...stage4-batch2` 中
  `td_on_touch_event|td_event_fire|build_dispatch_method|
  dispatchTouchEvent` 命中 0），不是第二批回归，是潜伏缺陷首次
  在 bridge/taskgroup 演示上被验出来——V-DBG 只在 webview-demo
  上验过，从未在 bridge/taskgroup-demo 上验过缎带点按。
  修法：新增 `td_event_has_handler`（与 fire 同一查找，只答有
  无，不跑处理块、不碰桥完成），四处分发点先查订阅再 fire、返
  回订阅与否；`td_event_fire` 的返回值（处理块 x0）与桥完成原
  样不动；BACK 显式 `return 1` 路径不动；JS 弹窗两处
  `answer != 0` 是值返回事件（`: 逻辑型`），不在本缺陷内。其余
  `td_event_fire` 调用方（权限结果、返回数据、广播、页面加载/
  失败/进度、JS 弹窗、TTS、生成代码的 TriggerEvent）均忽略返回
  值，不受影响。探针 `nativeOnDebugDispatchProbe` 记的即 native
  返回值，修后 super=0 当且仅当无订阅、super=1 当且仅当有订
  阅，原混淆由构造消除，探针不动。
  测试：新增 `test_dispatch_subscribed_dint118`
  （`handler_zero` 模拟 void 处理块留 0）：旧代码下 4 项失败
  （2470 passed / 4 failed）；修后运行时 2482 passed、0 failed
  （基线 2454，+28）。全量 10295/10295、0 失败（基线 10267，
  +28 runtime；14 套件全 exit 0，e2e PASS；日志
  `~/workspace/dint118-suites.log`，ALL DONE 11:18:02）。
  5 个包在 `~/workspace/dint118/` 重打（bridge 原生
  `ca8c4b38…` 204,706 字节、bridge activity `b3fc0e82…`
  205,634 字节、taskgroup activity `43c0d64a…` 194,557 字节、
  webview 原生 `3d66bd9b…` 182,013 字节、webview activity
  `20b7906f…` 182,913 字节），每包三重验证（build-apk 自验 +
  tiecc verify-apk PASS + apksigner v2/v3 均为 true + dexdump
  核 dispatch `if-eqz v2` ×2（两 webview 载体）+ .so 动态符号含
  `td_event_has_handler` + bridge native 方法表与 batch2 包一
  致、无新增）。

- **D-INT-119** 缎带点按仍不出面板（D-INT-118 遗留缺口；2026-12-09）：
  用户真机报“除了 WebView 的，其他的缎带点击都不显示面板”。
  三份 log 定案：webview-demo（`WebView-test-log_184`，原生）V-D118-3
  已过（toggle expanded=1/0/1/0、滚动Y 0→2346）；bridge-demo
  （`test-log_186`，原生）与 taskgroup-demo（`___test-log_185`，
  安卓窗口）每次缎带区点按 DOWN `super=1 pressed=1`、UP 却是
  `super=0` + `no handler for event 9`，全程无 `toggle expanded`
  行、无 kind=1 surface，且 pressed 粘在 1（后续 DOWN 行仍
  pressed=1，因 UP 从未到 View 树、按下态从未清除）。
  根因：点按要 DOWN+UP 都到 View 树才完成 onClick；两演示只订阅
  触摸按下（DOWN，事件 7），触摸抬起（UP，事件 9）与触摸移动
  （事件 8）均无订阅，UP 在 native 即返 0 跳过 super。D-INT-118
  只修了分发决策，没补演示订阅——是 D-INT-118 的遗留缺口，不是
  D-INT-118 修错了。第二批 diff 未动分发代码（命中 0），也不是
  第二批回归。修法：给两演示补空的触摸移动 + 触摸抬起处理块，照抄
  webview-demo `examples/webview-demo/src/main.t:425-435` 的 R7
  形态（含注释，写明订阅本身即让 dispatch 透传）；空处理块不推进
  演示步进、不印复查行、不改其它逻辑；bridge-demo 的 8 步轮换与
  taskgroup-demo 的 4 步轮换仍只由 DOWN 驱动。UP/MOVE 此后透传到
  View 树，与 webview-demo 现状一致，是 R7 的既定语义，不是副作用
  扩散。另订正 bridge-demo 顶栏坐标分发旧注释：D-INT-118 后触摸已
  按订阅透传到 WebView，但顶栏 div 无 onclick，故仍须坐标分发
  （原注释称 WebView 收不到 DOWN，已过期）。
  测试：新增 e2e 触摸三订阅检查（`tests/e2e/run_e2e.py` 的
  `touch_subscription_issues` / `check_touch_subscriptions_dint119`，
  D-INT-107 同款纯源码检查）：红——旧源码上报 bridge 缺移动/抬起
  （CHECK RC=1）；绿——修后 CHECK RC=0，负面对照命中（抬起声明行
  改注释即报缺抬起）。全量 10295/10295、0 失败（基线 10295，无数
  值变化；本轮只加 e2e 检查，runtime 仍 2482；14 套件全 exit 0，
  e2e PASS；日志 `~/workspace/dint119-suites.log`：首轮 13 套件
  11:38–12:04 全过，VM 重启杀死 e2e，补跑 e2e 12:37:17 ALL DONE）。
  3 个包在 `~/workspace/dint119/` 重打（bridge 原生 `21c3cf7e…`
  205,506 字节、bridge activity `b7f9fac1…` 206,450 字节、
  taskgroup activity `b94dbafb…` 195,405 字节），每包三重验证
  （build-apk rc=0 + tiecc verify-apk rc=0 + apksigner v2/v3 均为
  true + dexdump 核 dispatch `if-eqz v2` 000c（模板未动）+ .so 核
  `td_event_register` 注册点：新 bridge 两包 1/7/8/9/5/11、新
  taskgroup 包 1/7/8/9，dint118 旧 bridge 包只 1/7/5/11 无 8/9）。
  webview-demo 不用重打（源码未动）；dint118 三包作废（bridge/
  taskgroup），webview 两包仍用 dint118 包。
  其余演示审计（只审计、不修）：coro-demo、d75-demo、notify-demo、
  ttsstop-demo 只有触摸按下（UP 不到，onClick 不完成）；code-a-demo、
  greeting、overlay-demo、permission-demo、tts-demo 无触摸订阅
  （DOWN 也不到，缎带完全点不动；overlay-demo 的悬浮窗触摸事件 18
  走另一路，不属 View 树分发）。全部演示的类都继承 `活动`，debug
  包均有统一 SurfaceView 缎带。等用户定夺。
- **D-INT-119 补修** 其余 9 个演示补 R7 触摸订阅（2026-12-09，用户
  20:44 点“一起补”）：D-INT-119 条目末尾审计的 9 个演示全部补齐，
  无遗留、无不补的演示。coro-demo、d75-demo、notify-demo、
  ttsstop-demo 补空的触摸移动 + 触摸抬起处理块（插在触摸按下处理块
  之后，照抄 bridge-demo 的 R7 注释形态）；code-a-demo、greeting、
  overlay-demo、permission-demo、tts-demo 补三订阅（按下+移动+
  抬起，空处理块，插在类尾 `结束 类` 之前，无订阅版 R7 注释形态；
  overlay-demo 另注“只补 View 树三订阅，与悬浮窗触摸事件 18
  无关”）。空处理块一律不推进步进、不印复查行、不改其它逻辑；
  9 个演示逐个核对过：类均继承 `活动`，debug 包均有统一
  SurfaceView 缎带，无冲突。修前 e2e 检查红（修前 CHECK RC=1，
  首报 coro-demo 缺移动/抬起）；修后 e2e 触摸三订阅检查扩展到
  11 个演示（bridge、taskgroup、coro、d75、notify、ttsstop、
  code-a、greeting、overlay、permission、tts；webview-demo 不在
  检查内，其三订阅在 S4-CF-5 (a) 已订正，由 V-D118-3 另验），
  11 个演示均三订阅齐全（各恰 1 行），负面对照 1（桥演示抬起改
  注释）与负面对照 2（无订阅形态报三项全缺）均命中。全量
  10295/10295、0 失败（与 D-INT-119 基线同数同口径；本轮只加
  e2e 检查与演示源码，基线无数值变化；14 套件全 exit 0，e2e
  PASS；日志 `~/workspace/dint119b-suites.log`，驱动
  `~/workspace/dint119b-run-suites.sh`）。10 个包在
  `~/workspace/dint119b/` 重打（coro 原生 `c1c49e9e…` 180,756
  字节、coro activity `fa7e88e8…` 181,672 字节、d75 activity
  `8155c85f…` 181,859 字节、notify activity `17a6eb57…` 177,057
  字节、ttsstop activity `ce0e2d4d…` 183,615 字节、code-a 原生
  `531b9dd5…` 166,181 字节、greeting 原生 `8957b03a…` 151,713
  字节、overlay activity `dcd7ddd7…` 165,175 字节、permission
  activity `5784f76b…` 164,741 字节、tts activity `e88c5fa2…`
  167,611 字节），每包三重验证（build-apk 自验通过 + tiecc
  verify-apk rc=0 PASS + apksigner v2/v3 均为 true + dexdump 核
  dispatch `if-eqz v2` 000c（模板未动，7 个 activity 包触摸 ×1、
  按键 ×2、if-nez ×0）+ .so 核 `td_event_register` 注册点：10
  包全含 7/8/9；coro 两包 1/2/7/8/9/14/15/16/17、d75 包
  1/7/8/9/11/14/15/16/17、notify 包 1/7/8/9、ttsstop 包
  1/7/8/9/14/15/16/17/19、code-a 与 greeting 包 1/7/8/9、
  overlay 包 1/7/8/9/18、permission 包 1/2/4/7/8/9、tts 包
  1/7/8/9/14/15/16/17）。测试说明加 V-D119B-1–V-D119B-9（每演示
  缎带点按判据：点缎带展开、log 见 `toggle expanded=1` 与
  DOWN/UP 两行 `super=1`；再点收起、log 见 `toggle expanded=0`）。
  真机复验待用户定夺；D-INT-119 的三包用户已定不测，本轮十包
  同样未发真机。

- **D-INT-120** V-E8 失败腿以结果码 0 完成（桥第二批；2026-12-10；
  随 bridge2 进 main 未登记，2026-12-10 补登记）：`下一次获得返回
  数据` 的失败腿应以通用码 1 失败——决策 S4-E11 (a)（`stage4/
  BRIDGE-BATCH2-DECISIONS.md`）：结果码 ≠ `RESULT_OK`（-1）→ 任务
  以通用码 1 失败；= `RESULT_OK` → 完成；测试说明 §V-E8 的失败腿
  判据是下次点按先见复查行“返回数据失败 错误码 1（选择器取消）”。
  实际：选择器里按 BACK（`RESULT_CANCELED` = 0）后，任务以结果码
  0 完成，未失败、未记失败复查行；成功腿（选图，结果码 -1）正常。
  根因：`td_bridge_next_activity_result`（`src/runtime/td_runtime.c:7373`）
  登记桥条目时 `fail_event_no` 传 0、`alt_success_event` 传 0；
  `td_bridge_complete`（`:6961`）的注释明写“失败事件号为空（0）的
  条目只响应成功事件”，故事件 3 到达即按 `TD_BRIDGE_RESULT_
  ACTIVITY_RESULT` 构造结果对象完成任务，从不按 S4-E11 (a) 查结果
  码。影响：V-E8 失败腿判据不成立；调用方无法靠任务失败区分“用户
  取消”与“拿到结果”，须自行查结果码；成功腿不受影响。状态：未修，
  待定（用户 2026-12-10 20:16 定随 L-8 后续 5 项修法一起补登记，
  修法本身待定）。

- **桥第二批 B2-E5** 3 个新结果类的冻结布局（2026-12-09；设计稿
  §3.2；与 `stdlib/桥接.t` 的类声明一一对应；`TD_*_SIZE` 与字段
  偏移见 `src/runtime/td_runtime.h`）：`返回数据结果`——请求码
  @8、结果码 @12、数据 @16、意图 @24，大小 32；`悬浮窗触摸结果`
  ——动作 @8、x @12、y @16，大小 20；`网页加载进度`——网址 @8、
  进度 @16，大小 20；虚表 @0 留 NULL（结果类无方法，字段访问不
  读虚表）；`整数` 是 I32，按 int32 写；指针字段 8 字节对齐。
  注意：设计表写的大小是字段末端（紧排）；后端 `layout_for`
  （`aarch64_backend.cpp:193` 起：偏移从 8 起、逐字段 align_up +
  type_size_bytes，对象大小 = align_up(offset, 8)）算出的
  object_size 对两类 20 字节的类是 24。两类大小共存安全：字段访
  问不越过 20，运行时构造的对象永不由编译器分配/拷贝，故
  `TD_*_SIZE` 按设计表取 20/20/32。

- **桥第二批 R-E4 局限**（2026-12-09；第一批设计 §3.2 的 R-E4 保
  证只对 UI 归属等待者成立，见桥第二批设计稿附录 A 第 2 项）：
  `返回数据结果.意图` 与 `广播结果.意图` 是分发这次原生调用内的
  JNI 局部引用原样进槽，只在分发这次原生调用内有效；`td_event_
  fire` 只排空 UI 恢复队列，池归属等待者的恢复段可能在 JNI 帧返
  回后跑，届时意图已失效。本批沿用帧内有效约定 + 登记局限（池
  归属等待者不得读 `意图`），不转全局引用（任务结果对象永生、无
  删除点，转即永漏）。`数据` 不受此限：`td_on_activity_result`
  在分发调用内经 `td_text_from_jstr` eager 拷成 `TdString`，结
  果对象持有的是拷贝指针。

- **`TD_TASK_TIMEOUT` = -3**（桥第二批 S4-E16；任务错误码，不是
  诊断码）：10 个桥方法的超时重载到时以该码失败（超时 ≠ 取消）。
  -1 已占（`TD_TASK_CANCELLED`；另 TTS 状态码 -1 作任务失败码是
  D-72 既有用例），-2 已占（通知频道未建）。注意 `RESULT_OK` =
  -1 与 `TD_TASK_CANCELLED` = -1 同值不同域，测试说明须写清。

- **请求码默认 -1 的一元减号形态**（B2-E10 修法；2026-12-09）：
  声明里的默认 `-1` 解析为 `UnaryExpr("-", IntLiteral(1))`，不
  是 `IntLiteral(-1)`；请求码校验（TD-F-516）只认 `IntLiteral`
  时，省略请求码的调用（默认 -1）会误报。此缺口自第 2 段
  `启动活动并等待返回` 起就存在（此前调用一律写显式码，未触发），
  B2-E10 演示接线第一次以省略形态调组合方法才暴露。修法：sema
  以 `int_literal_value` 读值（字面量 -1 与一元减号 -1 均认作
  -1），两方法（`启动活动并等待返回` 与 `下一次获得返回数据`）
  共用；显式 -2/越界/变量仍报 TD-F-516 不变。回归：
  `test_bridge_batch2_default_code_unary_minus`（默认改写为解析
  器真实形态后，两路省略调用按调用点分配 1、2）。

- **D-INT-24** APK `.so` 链接必须走 NDK clang（bionic），不得走宿主 gcc（补登记；2026-12-10，L-8）：宿主 gcc 链出的 `.so` 带 `libc.so.6`（DT_NEEDED）与 `GLIBC_*`（VERNEED），设备无法加载。断言：NDK 链出物的 DT_NEEDED 只有 bionic 库名、无 `libc.so.6`，VERNEED 无 `GLIBC_*`；同一批检测器必须能认出宿主 gcc 产物（否则检查是摆设）。L-7 supersede：默认路径已改为进程内自写链接器（零子进程、零 NDK）；NDK 驱动只保留在显式 `TIEDIRECT_RUNTIME_C` 逃生口与控制台构建之后。运行时来源亦随 L-5 改为预编 `td_runtime.o`（`TIEDIRECT_RUNTIME_O` → `TIEDIRECT_RUNTIME_DIR` → 可执行文件旁 → CWD，SHA-256 不符报 PKG-433）。
- **D-C5（linker，见 tests/C-ROUTE-DEVIATIONS.md D-C5）**（补登记；2026-12-10，L-8）：驱动缝 `linkObjectsToSharedLibrary(objects, opts, diags)` 没有运行时参数，运行时按 `TIEDIRECT_RUNTIME_C` 环境变量 → `src/runtime/td_runtime.c`（相对当前目录）的顺序发现；两者皆无时，仅当某 `.o` 存在未定义的 `td_*` 符号才报 PKG-433，否则无运行时链接。主 API `link_objects(objects, config, opts, diags)` 接受显式 `runtime_c_path`，缺失即 PKG-433。L-7 supersede：默认路径改为进程内自写链接器，运行时发现顺序改为预编件四级查找（见 D-INT-24）；逃生口（显式 `.c` 运行时）仍走 NDK 驱动，缝签名未变。
- **D-INT-121** 可见性未处理，HIDDEN 符号以 GLOBAL 进 `.dynsym`（L-7 遗留，L-8 已修；2026-12-10）：`st_other` 在解析层已读出（`elf_reader.cpp:217`），但决议层与写出层全程丢弃，所有符号一律按“可抢占的 GLOBAL DEFAULT”处理。输入里 6 个 HIDDEN 符号（`__aarch64_cpu_features`、`__aarch64_have_lse_atomics`、`__init_cpu_features`、`__init_cpu_features_resolver`、`__aarch64_ldadd4_relax`、`__emutls_unregister_key`），问候演示终包里 4 个进 `.dynsym`（另 2 个被 GC 扫掉）；另附带 WEAK 定义被提级为 GLOBAL（`__emutls_get_address`）。运行期后果：ADRP（275）走 GOT 槽、配对 LDST（278/286）直打符号地址，拼出地址是 GOT 槽页 + 符号低 12 位（实测 `__init_cpu_features` @0x21658 处 `adrp x8,0x26000; ldr x8,[x8,#2216]` 得 0x268a8 垃圾值），`.init_array` 跑 `__init_cpu_features` 时行为不确定。修法（用户 2026-12-10 17:35 批，按标准 ELF 语义）：HIDDEN/INTERNAL/PROTECTED 已定义符号本地解析，ADRP/LDR 直接按最终布局算地址不走 GOT；`.dynsym` 只放 GLOBAL/WEAK 已定义 + UND；DEFAULT 具名目标的 ADRP+LDST 对报 PKG-437 fail-closed（与 GNU ld/lld 一致）；`.symtab` 里 HIDDEN 写 LOCAL；WEAK 保持 WEAK。验证：真加载一次（qemu-aarch64 下 dlopen）确认 `__init_cpu_features` 跑过不崩（新 `.so` dlopen 成功、probe 返回 1；旧 `.so` 对照 dlopen 即 SIGSEGV），静态 readelf 不能代替。遗留待核实：ADRP+ADD（277）对 DEFAULT 具名目标现行走 GOT 的做法，真实输入中未出现，未作结论。
- **D-INT-122** GC 保根规则与设计稿 §6.3 不一致（L-7 遗留，L-8 已修；2026-12-10）：§6.3 原文称“`.eh_frame` 覆盖的函数为根”，实现（L-4）是 FDE 跟随函数。lld 受控实验证明 §6.3 原文方向反了：死的导出 GLOBAL（有无 FDE 都）保留，死的 HIDDEN/静态函数（有 FDE 也）照样丢。修法（用户 2026-12-10 17:35 批，按 §6.3/lld 口径）：根 = 入口 + `gc_keep` + init/fini 目标 + 全部导出的已定义全局符号（GLOBAL/WEAK + DEFAULT 可见性，即 `.dynsym` 中的定义）；`.eh_frame` 不产生根，FDE 跟随函数。§6.3 已重写，`gc.h` 注释同步改。L-4 测试期望同步改（14 节 → 12 节；`.eh_frame` 保持 70 字节、2 个 FDE；imports `{ext_fn, dead_ext}`、needed `{liblog.so, libc.so}`）。注：L-7 备注的“10 个未引用函数 + 18 个 FDE”在问候演示上未复现（`.dynsym` 已定义差 0；FDE 差 7 不是 18，6 个属未链的 crtbegin + 1 个 `__emutls_unregister_key`；`td_bridge_next_*` 两边都在，因 `td_runtime.o` 无 `-ffunction-sections` 整节保留），不作为验收依据。
- **D-INT-123** GC 改写 `.eh_frame` 时 CIE_pointer 差 4，4 条 FDE 损坏（L-8 实施中发现，同批修；2026-12-10）：`gc.cpp:269-273` 用 `r.offset - r.cie_pointer` / `at - it->second`，DWARF 惯例应为记录首 +4（`r.offset + 4 - r.cie_pointer` / `at + 4 - it->second`）；因少 4，`new_offset.find(old_cie)` 在真实输入上永不命中，改写被静默跳过。损坏的 4 条 FDE（`emutls_init`、`emutls_key_destructor`、`__init_cpu_features_constructor`、`__init_cpu_features`）readelf 判 `cie=invalid`，仅影响栈回溯/崩溃定位，不影响调用与加载。L-4 测试的合成输入用了同一错惯例（FDE@45 cie_ptr=45 应为 49），测试通过却掩盖了 bug，同步修正。验收：真实产物 readelf `cie=invalid` 数为 0。
- **D-INT-124** 弱未定义符号在 `.dynsym` 里与定义重复出现（L-7 遗留，外观偏差，未修；2026-12-10）：29 条弱 UND/演示在 `.dynsym` 里与定义重复出现（webview 31 条；修法前 31 条/演示、webview 33 条，少的 2 条是 HIDDEN 数据符号 `__aarch64_cpu_features`、`__aarch64_have_lse_atomics`，B-1 修法的附带收益；剩余 29 条 = `__td_jni_class_*` 13 条 + `__td_jni_method_*` 13 条 + `__td_string_table`、`__td_string_table_count`、`td_on_input`；lld 会就地解析后去掉）；加载时解析到本地定义，行为等价，V-S10 通过。未修，记为已知偏差。
- **D-INT-125** `.eh_frame_hdr` 的 `fde_count` 比 FDE 记录数少 4（V-L-3 修法后重打新发现，2026-12-10 已修；2026-12-10）：13/13 自写链包 hdr `fde_count` 字段比 `.eh_frame` FDE 记录数少 4（greeting：244 vs 248；其余演示同样差 4），漏掉的是末尾 4 条 FDE（greeting：`__aarch64_ldadd4_relax`、`init_have_lse_atomics`、`__init_cpu_features_constructor`、`__init_cpu_features`，均为 aarch64.c.o / outline-atomic builtins 尾簇，4 条本身全部有效，`cie=invalid` 0）。根因：合并后的 `.eh_frame` 内含 interior 4 字节零字——各输入 `.eh_frame` 均以 4 字节零终止字结尾，合并时原样拼接，零字落在合并节中部（greeting 在偏移 11500 处）；`so_writer.cpp` §8 的 FDE 计数遍历（`len == 0 → break`）在第一个零字处提前停止；`gc.cpp` §4 的记录解析有同样的提前停止逻辑。与 C-1（D-INT-123）同一遍历缺陷：修前恰好掩盖了损坏的 4 条（修前 hdr 241 = 记录 245 − 4 损坏），C-1 修好 FDE 本身后改为漏掉有效的 4 条，暴露出来。影响：基于 hdr 二分查找的运行时 unwinder 找不到这 4 个函数的 FDE（它们在加载/init 时运行）；直接解析 `.eh_frame` 的工具（readelf）不受影响。修法（2026-12-10，用户定 d2 优先修）：`so_writer.cpp` §8 的计数遍历改按输入节分段走——用 `placed[]` 定位每个 `.eh_frame` 输入节，在其自有字节内跟长度链，零字只结束本节记录（下节从其 `placed` 偏移重开），不再对合并字节做 `len == 0 → break`。分段走才对：合并字节里的零字既可是输入终止字、也可是节间对齐垫补（greeting 11500 处前一条 FDE 恰好收在 11500，下节 8 对齐起于 11504），垫补不足 4 字节时还会把下一记录的长度字错读成非零大数，单靠“跳零字”修不全。订正：`gc.cpp` §4 的记录解析不是同一 bug——它一次只走一个输入节，终止字本来就在节末，`break` 正确，不动。验证：packaging 新增 §33（5 项：双输入 CIE+FDE+终止字，断言 `fde_count` == 2、hdr 计数字段 == 2、两条目各指 fn_a/fn_b 且 FDE 在 `.eh_frame` 内）；旧代码跑新检查 3 项 FAIL、新代码 655/655 全过。真包核验（13 演示逐包 readelf hdr 计数 == FDE 数）随 V-L-3 重跑做。
- **D-INT-126** `--no-strip` 构建的 `.symtab` 缺 53 个 LOCAL 函数符号（V-L-3 修法后重打新发现，2026-12-10 已修；2026-12-10）：greeting 自写链 `.symtab` 257 条目 vs NDK 链 480 条目；已定义 FUNC 名集合自写 201 vs NDK 254，差 53 个，全部是 LOCAL 函数（`td_runtime.o` 的静态函数 43 个 + crtbegin/builtins LOCAL 10 个）；其中 46 个函数的代码与 FDE 都在产物中，缺的只是 `.symtab` 里的名字，另 7 个是被 GC 的函数；连带缺失 LOCAL OBJECT 2 vs 77、NOTYPE LOCAL 1 vs 43、FILE 0 vs 4。机制：`so_writer.cpp` §9 只写“null + 每输出节一个节符号 + 已定义全局量”，LOCAL 符号按现状不写入。影响：仅 `--no-strip` 构建（默认 `--strip` 构建双链都没有 `.symtab`）；影响调试/符号化，不影响执行。修法（2026-12-10，用户定 5 项一起修）：L-2 `LinkResult` 新增 `local_funcs`（LOCAL STT_FUNC 定义，节索引 + 节内偏移 + 大小；同名静态函数各记一条，不去重），GC 按节存活重映射/丢弃（死静态函数随节扫掉）；写出层 §9 计入 `.strtab`/`.symtab` 计数、§15 在 hidden 定义之后、全局量之前写 LOCAL 条目（bind 0、可见性保留，`sh_info` 相应后移）、§16 `sh_info` 更新。验证：packaging §34（8 项：3 个 LOCAL 名全在、重名记两次且值各异、`sh_info`/计数自洽、GC 后 0 个）+ 最小驱动新旧对照（新写出器 3 个、旧写出器 0 个）；全量 666/666。遗留：LOCAL OBJECT（2 vs 77）、NOTYPE LOCAL（1 vs 43）、FILE（0 vs 4）仍未写，本批只补函数名；53 个之数以 V-L-3 重跑的逐包 readelf 为准（46 活 + 7 GC 扫掉为当时口径）。
- **D-INT-127** `__dso_handle` 未合成（V-L-3 修法后重打新发现，2026-12-10 已修；2026-12-10）：`.data.rel.ro` 缺 1 个 RELATIVE 槽（greeting 对照组 1448 vs 1456 字节，−8）；NDK 链该节首槽是一条 RELATIVE 重定位，addend 指向自身地址，该地址即 `__dso_handle`（LOCAL HIDDEN OBJECT，8 字节）；自写链产物中无 `__dso_handle` 符号、无此槽。机制订正：不是 lld 合成——`__dso_handle` 由 `crtbegin_so.o` 定义（GLOBAL HIDDEN OBJECT，8 字节，在 `.data.rel.ro` 内；实测：平凡输入 ld.lld 直链无 `__dso_handle`，加 `crtbegin_so.o` 后 `.symtab` 见 LOCAL HIDDEN OBJECT 8 字节、`.rela.dyn` 首条为自指 RELATIVE）。自写链接器不吃 crtbegin 输入，故无此槽。修法（2026-12-10，用户定 5 项一起修）：写出层 §4b 合成 crtbegin 等价物——`.data.rel.ro` 首部预留 8 字节零槽（无该节输入时仍建节），其内各节 `placed` 偏移 +8；§6/§12 补 1 条 RELATIVE（addend = 槽自身地址，RELATIVE 段内按偏移排第一）；§9/§15/§16 `.symtab` 补 LOCAL HIDDEN OBJECT 条目（8 字节，值 = 节首；locals 末位，全局量之前，`sh_info` +1）。影响：目前为零——无任何活代码引用 `__dso_handle`（`__cxa_atexit` 未被使用）；将来若有用 `__cxa_atexit` 的代码接入，链接会以未定义引用失败而非静默出错。验证：packaging §35（15 项：节 24 字节、自指 RELATIVE 首条、vtab 槽 +8、ABS64 槽不动、`.symtab` 形态、`.dynsym` 无、strip 后槽在、无输入时建节）+ 最小驱动新旧对照（新：节 24、rela 3、RELACOUNT 2、有名；旧：节 16、rela 2、RELACOUNT 1、无名）；全量 682/682。既有断言随新口径更新：§27 计数 4/2→5/3、§29 GOT 对 1/1→2/2 与 1/0→2/1、§29 双链总量 +1、分流差改为 `got_slots`、§32 E-4 自链 RELA* 由无改有（FINI/INIT 仍无）。
- **D-INT-129** 启动器无图标：双重根因（第 4 阶段图标修法；
  2026-12-10，分支 `fix-launcher-icon`，基底 main `6c35370`）。
  (1) 清单 icon 按字符串写出（`manifest_gen.cpp:948`，
  `AxmlAttribute::String`），PackageParser 用 getResourceId 读
  icon，字符串返回 0、图标被忽略（theme 同款问题已由 D-INT-88
  修成引用）；(2) 包内 `res/` 为 0、无 `resources.arsc`，引用
  无物可指。修法七项（I-0–I-7 逐项提交）：I-1 池扩展（mipmap
  进白名单 + `AddAppResource`，应用资源排首位、优先于库，
  `ic_launcher → 0x7f010000`）；I-2 默认图生成器（深红圆角方块
  + 白 “TD”，五密度 PNG，编译器内最小 fixed-Huffman 编码器）；
  I-3 最小 ARSC writer（1 entry id × 5 density config）+ 打包
  （arsc STORED、res/ PNG STORED、ZIP 定序）；I-4 引用发射
  （池查 / 框架表 / `@0x` 经 AAR R.txt 反向还原，查不到记
  MFT-351，不回退字符串）+ 驱动接线 + 新检查 V-S11（PKG-455，
  V-S10 已被 D-INT-58 占用）；I-5 项目配置自定义图标
  （`tiedirect.proj [android] icon`，母版 PNG 解码 + 双线性
  下采样，非法记 MFT-352）；I-6 AAR 合并全量接线（DEP-1，
  sema 后、清单生成前；proj 图标优先，不打包的依赖不采纳）；
  I-7 全量 + 打包 + 主机验证 V-I-1/V-I-2。编号说明：本号原为 D-INT-121（本分支基
  底 main 最新为 D-INT-117，D-INT-118/119/120 只在未合入的
  `stage4-batch2` 上，故取 D-INT-121，不改用 D-INT-118以免与 batch2
  合入时撞号），因与自写链分支的 D-INT-121（可见性未处理，L-8）撞号，
  合入 main 时改号为 D-INT-129；合入顺序 batch2 → bridge2 → 本分支最后。
  实施中与设计稿的出入：V-S11 而非 V-S10；`read_axml` 对
  app 引用读回为 aapt2 形态 `@0x7f010000`（应用名不在池内，
  读回无法还原，kind + ref id 为证，golden 附 `[ref:...]`）；
  res/ 文件源与 C5 绑定表在 Packaging 内分开（`set_resource_pool`
  vs `set_bindings`），否则无条件挂绑定表会使 C5 对未接通的类
  表误报 MFT-341；alpha 插值取直通（设计 §7.2 留实施核对）。
  诊断码：MFT-351（图标引用查不到）、MFT-352（自定义图标母版
  非法）、MFT-353（ARSC 自读校验失败）。
- **D-INT-128** 清单属性未按资源 id 升序（图标修法第 4 轮，
  2026-12-10，分支 `fix-launcher-icon`）。三轮修法后清单
  label/icon 在安装器、启动器、应用信息页仍读不出；二分第一
  轮 5 组（多出项、UTF-8 池、资源映射轮换、数值组、池顺序）全
  过，第二轮组合 C1/C5 与 S1/S2 全过。根因：清单发射器
  （`axml.cpp: write_axml`）按声明顺序写属性，未排序；设备解
  析器按资源 id 查属性（疑似二分查找），属性未按 id 升序时
  label/icon 查不到、回退包名与默认图标。证据：S1（我方清单
  只改属性顺序、仍 1800 字节、同属性多重集）真机通过，我方
  清单失败；版本号显示是同一根因的另一面——S1（已排序）版本
  1/1.0 全对，C1/C5（含 versionCode=1/versionName=1.0，aapt2
  可读）安装器却显示 0/null，我方清单则版本可读、label/icon
  不可读，查得到哪个属性取决于顺序。修法：`write_axml` 在每
  个元素写属性前排序——android-ns 属性按框架资源 id 升序在
  前，再跟无 ns / 未知 id 属性（相对顺序不变，stable_sort），
  与 aapt2 规范顺序一致；`AndroidAttrResId` 表按 API 35
  android.jar R.attr 核对（17 项）。测试：新增 axml-attrorder
  8 项（旧发射器失败、新发射器通过），golden
  `manifest-basic.txt` 重生成（仅属性顺序变）。本号原为 D-INT-122，因与自写链分支的 D-INT-122（GC 保根，L-8）撞号，合入 main 时改号为 D-INT-128；此前已作本分支图标修法后续提交的标注（第 1–3 轮），此处正式登记。
- **D-INT-130** RELATIVE 加数重复计算（自写链接器，V-L-4 崩溃；2026-12-10，分支
  `self-linker`，修法 `ac9c55e`，已合入 main `8900d92`）。机制：`self_linker.cpp`
  解析输入重定位时已把加数折进 `target_offset`（`tgt_offset = sym.value +
  rel.addend`），`so_writer.cpp:1248` 发射 `R_AARCH64_RELATIVE` 时又加一次
  `p.addend`（`fr.rela.addend = rel_target + p.addend`），每个由输入 ABS64（加数非零）派生的
  RELATIVE 都被抬高一个加数。影响：`.data.rel.ro` 内 169 条 RELATIVE 全错位；指向 `.rodata`
  的指针串首/串中由 NDK 链的 168/0 变自写链的 7/130；先崩在 TLS 模板——`.data+0x50` 的 `__emutls`
  模板指针高出 `0x18`，落在 `"exynos9810"` 的 `"10"` 尾部 + `.eh_frame_hdr`
  字节上，`__emutls_get_address` 把垃圾值 `0x3b031b0100003031` 存进线程本地 JNIEnv*
  缓存，`td_jni_init_cache+104` 处 SIGSEGV，webview 演示启动即崩（V-L-4）。注：V-0
  探针在重打旧包（294b238）上实测为 8/129，与崩溃调查原始值 7/130 差 1，系串边界判定差一个空串/边界字节，verdict
  一致。修法：发射时直接以目标地址本身作 addend（去掉 `+ p.addend`；ABS64/GLOB_DAT 仍用
  `p.addend`，它们经 `.dynsym` 解析、加数是偏移量；`self_linker.cpp` 的折叠不动），一处改动、1
  行。验证：主机静态复核（修后 `.data+0x50` 为 `0xbba0`、`.data+0x08` 为 `0x2719c` 且在 `.text`
  内、串首 168/0）+ V-L-4 真机 test-log_230 通过 + 独立校验器回归用例 V-REG-1（旧包 FAIL
  E3a/E3b/E6/E8、新包全 PASS；E6/E8 是同批 d2/d5 的旧包附带失败，见设计稿 §6.1 修订）。登记缺口补登：设计稿已在
  §1.2 与附录 A 注明此 bug 尚无条目、实施时取 D-INT-130，此处即该登记。

## 接口改动（相对设计草图）

- `Sema(AstCompilationUnit*, const BindingTable&, Diagnostics&)`；
  `Sema::run() -> AstCompilationUnit*`；`Sema::symbol_table()`（只读）、
  `Sema::symbol_table_mut()`（HIR 用，见 D-40）、
  `Sema::generic_instantiations()`、`Sema::manifest_decl()`、
  `Sema::events()` / `event_blocks()` / `subscriptions()`。
- `HirBuilder(AstCompilationUnit*, SymbolTable&, const vector<GenericInstantiation>&, const BindingTable&, Diagnostics&)`；
  `HirBuilder::build() -> unique_ptr<HirModule>`。HIR 调用约定（D-43）：
  实例方法的 `HirFunction::param_names[0]` 为 `本对象`。
- `Desugar` 构造取 `SymbolTable&`（非常量）、`TypeInterner&`、
  `BindingTable&`、`HirModule&`、`Diagnostics&`。
- `IrBuilder(HirModule*, Diagnostics&)`；`IrBuilder::build() -> unique_ptr<IrModule>`。
- `bool verify_ir(const IrModule&, Diagnostics&)`；自由函数
  `std::string print_ir(const IrModule&)`、`
  std::string print_hir(const HirModule&)`。
- `IrModule::binding_refs` 为首次使用顺序的去重绑定 id 列表；
  `IrFunction::locals` 不含参数（参数在 `params` 中，槽位 0..n-1）。

## TD 诊断码实际使用

- Sema：TD-F-301（未找到 / 重复 / 歧义 / 关键字作标识符）、TD-F-302
  （类型不匹配）、TD-F-303（调用参数 / 注解错误）、TD-F-304（等待）、
  TD-F-306（异步 / 接口 / 闭包等“暂不支持”族）、
  TD-F-307（编译条件非常量）、TD-F-308（返回）、TD-F-309（循环外
  退出/跳过）、TD-F-310（常量赋值）、TD-F-311（事件块未订阅）、
  TD-F-402（`#` 引用求解失败）、TD-F-403（`@code` 标签）、
  TD-F-502（未知语言值）、TD-F-503（文件声明位置非法）、TD-F-505
  （`en`）、TD-F-507（`@外部Java文件`）、TD-F-508（透传注解）、
  TD-F-509（语言冲突，一期不可达，见 D-10）、TD-F-204（属性作调用）、
  TD-F-522（`@异步方法` 参数非法，第 4 阶段 C1）、TD-F-518（`等待`
  的操作数不是 `任务<T>`，第 4 阶段 C2）、TD-F-519（异步方法缺
  返回，第 4 阶段 C2）、TD-F-520（`失败` 误用，第 4 阶段 C2）、
  TD-F-521（用户直接创建 `任务<T>` 或 `任务组.启动` 的操作数不是
  异步方法调用，第 4 阶段 C3）；
  TD-F-305（异步返回类型）于第 4 阶段 C1 退役（码保留，不再发出）。
  TD-F-306 的异步用点（sema 的“异步方法返回值”）于第 4 阶段 C2
  退役（码保留，族内其它“暂不支持”与 HIR 的 `await` 拒绝仍可用，
  后者待 C4 降法接管）。
  MFT-301 / MFT-302 / MFT-303 / MFT-304 /
  MFT-321（Manifest）。TD-F-101–104、201、202 属词法 / 解析器，
  Sema 不发。TD-F-203、TD-F-401 本轮实现未发出（203 `创建` 参数、
  401 `#` 引用失败均由 302 / 402 覆盖）；TD-F-501、506 未在本轮触发
  （501 接口、506 顶层语句）。
- `@code` B 子集越界整块报 TD-F-504；`#` 引用缺失写回时 IR 拒绝
  （TD-I-102）。
- HIR：TD-I-102（脱糖 / lowering 失败）、TD-F-306（`await` 到达 HIR 时拒绝）。
- IR：TD-I-101（verify 结构性失败）、TD-I-102（HIR→IR lowering 失败）、
  TD-I-103（verify 类型不一致）；TD-I-106（DEX 方法内位重解释，第 4 阶段 Q_rsqrt）。
