# W4 实施进度（TieDirect 第 3 段 W4：@code 合成方法与两后端接线）

基线：2709/2709（2026-12-02 全量，exit=0）。分支 stage3-code-dex-resources，HEAD f314356。

## 已定关键决议（实施中如有变，更新此处）
- TD-F-515 = @code 块多 return 分支类型不一致（代码中空闲；W2 报告把 514 暂定给多 return 是错的，514 代码中已被 catch/throw 检查占用）。
- TD-D-107 = “类型描述符非法”，Task/Ptr 捕获沿用此口径（不新开码）。
- 参数命名（已定稿）：包围局部/参数/#名称 用源名（n、标题、本对象），
  #cls/#ncls 用 $cls$<N>（N 按首次出现顺序）；同 identity 去重（符
  号指针 / #cls 二进制名）；body lowering 按 CodeRef 指针查表
  （lower_code_ref 查 code_param_for_ref；普通标识符 Local(名) 即参
  数名，无须查表）。
- #mem/#expr(复杂)/#get(异类)/#set 作 $Code 参数 → TD-F-402（提取期明确报错）；只许：#mem 本类字段、#expr 裸标识符、#get 本类属性读。
- #cls/#ncls → 参数，类型 java/lang/Class；新 IR op LoadClass（native 走 td_jni_load_app_class，DEX 走 const-class）。
- DEX 编译器：单出口 epilogue（return 槽 + goto），处理块放最后，try 按布局连续段分区多 try_item；裸 throw（未被 try 覆盖）加隐式 catch-all 重抛 try。
- verifier item 67（invoke-static 须同类）放宽（ART 允许跨类静态调用）；item 128（throw 须覆盖）保留，编译器用隐式 try 满足。
- native CallCode：symbol 编 "code<N>:$code$<M>"（N 为站号，复用 bind<N> 约定；站 id = 10000+N，防与 bind 冲突）；类/方法/描述符三串由 IR builder 进字符串表，isel 按内容反查 id。
- 生命周期体引用包围方法局部变量/参数 → TD-F-511（fail-closed）；字段可读；匿名体内引用走捕获，不触发。
- classic-for continue 跨 Try：HIR Loop 加 loop_step_stmt，IR 层 step_bb（取代 rewrite_continues_in_hir 文本改写）。
- 事件块内生命周期覆写：HIR lower_class 补扫 EventBlockDecl（W3 漏扫 bug）。

## 进度
- [x] 基线全量 2709/2709
- [x] 诊断码核对（TD-F-515 空闲，TD-D-107 口径，TD-D-110/122+ 空闲）
- [x] sema：TD-F-515 + 生命周期局部引用 + #name 解析到局部 + 字段初始器口径
- [x] sema 测试（115/115，+8）
- [x] HIR 抽取（$Code 持有类 + 参数表 + in_java_code + step_bb + 事件块生命周期）
- [x] hir 测试（32/32，+7；4 个 Java golden 更新到抽取后形态）
- [x] IR：CallCode + LoadClass + CallBinding receiver（lower_call_expr + lower_code_call）+ <init> 接线 + this_value 槽位类型 + verifier 子类型（BindingTable*）+ ir_printer + 描述符公共函数
- [x] ir 测试（68/68；4 个 Java golden 更新到抽取后形态，`<init>` 补表后 try/lambda golden 含 Alloc 后 CallBinding；make_exception_bindings 两处补 `<init>()V`）
- [x] native：td_jni_load_app_class（local ref）+ isel CallCode（emit_jni_call app-class 变体 + 临时栈区保参 + td_jni_env）+ LoadClass + collect_jni_cache_site_ids（code<N> 站基数 10000）+ call_offset_for 静态全类型
- [x] backend-aarch64 + runtime 测试（567；backend 测试源列表补 ir.cpp）
- [x] 全量中期 2724/2724（+15，sema +8、hir +7）
- [x] verifier item 67 放宽（dex_verify.cpp 两处分支删同类检查，method_class/caller_class 死代码一并清）
- [x] DEX 编译器（新文件）+ opcode 表扩展（emit/verify）+ CarrierMethod ref_fixups/debug_positions + 桩体替换 + <init> 带参
  - ir_to_dalvik.h/.cpp（~1900 行）；0x16=const-wide/16（2 码元）、0x17=const-wide/32（3 码元）修正（W3 桩体与两表旧值均错写 0x17 作 const-wide/16；测试夹具同步改 0x16）
  - DexTryItem/DexTryHandler 拆到 dex_try.h（解 ir_to_dalvik.h ↔ carrier_templates.h 循环引用）；DexRefTables 在 ir_to_dalvik.h 前置声明
  - attach：功能方法/生命周期覆写/$Code 持有类均走 compile_ir_to_dalvik；<init> 描述符含父类构造实参类型 + 父类 <init> 引用记 fixup（收集用）；fill_synthetic_methods 带参父类构造做实（35c ≤5 实参，/range 多于 5 实参）
  - build_ref_tables 收集 fixup 引用；patch_carrier_refs 回填（跳过 <init>）；dex_emit debug_info 用 debug_positions（多点，行号不后退过滤）
  - stub_return_code/stub_min_registers 已删；test_dex_emit onCreate 寄存器期望 2→5（编译体布局 scratch 3 + ins 2）
- [x] dex 测试（814/814 → 849/849，+35：新 test_ir_to_dalvik.cpp；含 item-67 跨类 invoke-static 测试）
- [ ] e2e @code A 程序 + APK
- [ ] 全量套件 + 报告 W4 节 + 提交

## 完成（2026-12-02）
- 全量套件 2759/2759（W3 基线 2709，+50：sema +8、hir +7、dex +35）。
- 端到端 examples/code-a-demo/ 构建出 APK（57,545 字节，SHA-256
  7945c3af24672693a37f91acf2083c20fc7e0b2f0aa8439f414ae43136244267，
  verify-apk 通过；DEX 含 $Code 持有类 $code$0/$code$1、匿名
  Runnable run、onCreate 覆写、setTitle）；e2e 脚本并进第二断言。
- 9 条遗留全部处置（见 STAGE3-REPORT.md W4 节：1/2/3/6/7/9 已修，
  4/5 明确口径，8 部分做实）。
- 实施中发现并修的 6 个实现问题（均在 W4 报告偏差 14–25）：
  B 形态 Assign 分类、B 形态调用接收者、#引用点空格、父类链绑定
  查找、绑定调用类序号决议、绑定调用重载决议、DEX 字符串字面量、
  原生跳过生命周期覆写、CallCode 符号尖括号、LoadLocal 槽号、
  fixup 偏移（6 处）、fill count/types 防卫。
- 发现的缺口（不修，记 W4 报告已知遗留）：裸 Java 静态调用 sema
  未解析；结绳方法体内裸字段名不降为 FieldRead。
- 报告：stage3/STAGE3-REPORT.md 已写 W4 节。
