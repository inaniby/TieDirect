# 启动器图标修法决策记录

> **状态**：设计稿，待用户拍板。**实现未开始。**
> 本文件两部分：上半是本次新定决策（S4-I-N1–S4-I-N8，已定、有明确推荐与论证，
> 论证见 `stage4/STAGE4-ICON-DESIGN.md` §1–§8 与附录）；下半是待拍板清单（S4-I-1–S4-I-11），
> 每个待拍板项写清现状、选项、推荐项与理由、影响面，留给用户点选——
> 仿第 4 阶段协程 S4-C1–S4-C15、桥 S4-E1–S4-E9、载体修法 S4-CF-1–S4-CF-6 的做法。
> 分支 `fix-launcher-icon`（从 main `6c35370` 建；worktree `~/workspace/icon-fix-wt`）；
> 版本号仍是 `0.0.1-dev`。
> 总纲已定、本文不重议：用户 2026-12-10 06:36 点“修图标”，设计先行，等设计稿批了再实施。

---

## 一、新定决策（S4-I-N1–S4-I-N8，摘要；完整论证见设计稿）

| # | 事项 | 决定（一句话） |
|---|---|---|
| S4-I-N1 | 根因定性 | 双重根因：清单 icon 以字符串写出（`manifest_gen.cpp:948`）+ 包里无 res/、无 `resources.arsc`；只修一件仍看不见图标，两件同轮做（设计稿 §0.2） |
| S4-I-N2 | 目标态 | 清单 icon 是 `0x7f……` 引用 + `res/…/ic_launcher.png` 在包里 + `resources.arsc` 映射 ID；已用 Aster 对照包实测（icon=`@0x7f010000`、192x192 PNG 9,512B、arsc 876B，设计稿 §0.3） |
| S4-I-N3 | 框架图标 ID 已核实 | `R$mipmap.sym_def_app_icon = 0x010D0000`、`R$drawable.sym_def_app_icon = 0x01080093`（API 35 `android.jar`）；可作 fallback，不作默认（设计稿 §1.7） |
| S4-I-N4 | AAR 合并未接线 | `merge_aar_manifests` 全仓零调用点（DEP-1 deferred）；`decl.icon` 今天永远是空、永远走默认字符串；AAR 图标路径须先接线才存在（设计稿 §1.2、§8） |
| S4-I-N5 | D-INT-88 记录位置 | `src/sema/DEVIATIONS.md` 里没有 D-INT-88 条目；记录在 STAGE3-REPORT.md、代码注释与 stage3 设计表里；本轮新建 D-INT-121 条目登记（设计稿 §1.5、附录 B） |
| S4-I-N6 | 应用无图标输入口 | `ProjectConfig` 无 icon 字段、`tiedirect.proj` 无 icon 键、sema 无写 `decl.icon` 处；`@附加清单` 只作子元素追加，写不了 application 自身属性（设计稿 §1.2） |
| S4-I-N7 | 结绳对照：配置层，非注解 | 结绳启动图标走编译器配置 `android.appConfig.appIcon`（`"/res/icon.png"`），无 mipmap 注解；`@安卓资源[.图片/.动画/.布局/.XML]` 挂在类/变量/方法上，与图标无关（设计稿 §1.6） |
| S4-I-N8 | 池与打包现状 | mipmap 不在 16 种白名单内（R.txt 行被跳过，`Find` 为 null）；app 无自有资源；全仓无 arsc 写出点；PNG 编码器不存在（CRC32 已有 `Crc32Ieee`）；`manifest_gen` 收得到 bindings 但从未用池（设计稿 §1.1、§1.4、§1.8） |

**计数核对**：新定 8 条（S4-I-N1–S4-I-N8）。

---

## 二、待拍板清单（S4-I-1–S4-I-11）

每条给现状 + 提案 + 影响面 + 已定列（用户点选后填）。实现按已定列做；若改决定，改动点见“影响面”列。

| # | 事项 | 现状与提案 | 影响面 | 来源 | 已定（待用户点选） |
|---|---|---|---|---|---|
| S4-I-1 | 引用发射与查不到的语义 | 现状：icon 是 `AxmlAttribute::String`，默认 `"@mipmap/ic_launcher"`；`decl.icon` 是“引用描述字符串”（`@mipmap/…`、`@android:…`、`@0x……` 三种形）。选项：(a) manifest_gen 内解析描述 → 池 `Find(type, name)` 取最终 ID → `AxmlAttribute::Reference`；框架形查框架表（沿用 `FrameworkStyleId` 模式）；查不到/还原失败一律编译期报错、不回退字符串；(b) 同 (a) 但查不到时回退字符串（保旧行为、静默失效）；(c) 只把默认串改成框架图标引用（不动解析器、不动池）。提案：**(a)**（理由：(b) 是把本稿要修的 bug 藏回去——字符串形态静默失效正是根因；(c) 只换了默认图，没修“自定义/AAR 图标永远是字符串”的病，且框架图标与 TieDirect 无关）。 | §3 的解析表与发射；`manifest_gen.cpp`、`axml.h/cpp`；诊断码（MFT-3xx 段须实施时核对空闲号）；`test_manifest.cpp` 与 golden 同步 | 设计稿 §1.1、§1.2、§3 | |
| S4-I-2 | `resources.arsc` 怎么做 | 现状：全仓无 arsc 写出点；ZIP 定序（Manifest → res/ → assets/ → lib/ → dex → META-INF）无 arsc 档。选项：(a) 自写最小 ARSC writer（1 package / 1 mipmap type / 5 entries，ID 与 arsc 同源取池，写完自读校验；ZIP 顺序在 Manifest 后加 arsc 档；与自写 AXML 同款哲学）；(b) 打包期调 aapt2 link（tools/ 已有 aapt2；但引入构建期外部工具依赖，TieDirect 管线至今自写，aapt 输入模型与本管线不对齐）；(c) 不写 arsc（仅当默认图选框架图标时成立，见 S4-I-3(c)）。提案：**(a)**（理由：最小 arsc 仅约 1–2KB（对照包 876B 含 1 entry），格式固定、写完可自读校验；(b) 是把编译器核心产物交给外部工具，且 aapt2 link 要整套 res 编译输入，本管线没有，改动面反而更大）。 | §5 的 writer 与自读校验；`packaging.cpp` 的 ZIP 定序表；verify-apk 新检查项编号顺延 | 设计稿 §0.3、§1.4、§5 | |
| S4-I-3 | 默认图标形态与密度 | 现状：默认串是 `@mipmap/ic_launcher`，但背后无任何文件。选项：(a) 五密度 mipmap PNG（48/72/96/144/192），深红圆角方块（缎带红 RGB(155,38,52)）+ 白色 “TD”（内置 5x7 点阵，不引字体）；(b) 单 `drawable-nodpi/ic_launcher.png` 192x192（仿 Aster 对照包；省 4 个文件，但须改默认串，且高密度屏上放大发虚）；(c) 框架图标 `@android:mipmap/sym_def_app_icon`（`0x010D0000`，零新机械、零 arsc，但图标是系统默认形，与 TieDirect 无关）。提案：**(a)**（理由：名字不用改（默认串已是 `@mipmap/ic_launcher`），改动面最小；五密度是 Android 官方推荐形态，高密度屏不发虚；(c) 的图标与 TieDirect 无关，修完用户仍认不出这是 TieDirect 的包）。 | §4.1–§4.2 的图案与密度；`res/mipmap-*/` 五条目；测试说明 V-I-3 的截图判据 | 设计稿 §0.3、§1.7、§4 | |
| S4-I-4 | 默认图生成方式 | 现状：全仓无 PNG 编码器；ZIP 的 DEFLATE 只会 stored 块。选项：(a) 编译器内最小 PNG 编码器（RGBA + filter 0 + fixed-Huffman DEFLATE + Adler-32 + CRC32 复用 `Crc32Ieee`，约 100–150 行），现绘现编，不进仓二进制资产；(b) 仓内放预渲染 PNG 资产（5 文件合计 ~10KB，构建期原样拷贝；图案改动须重新生成且生成过程须可复现）；(c) 只用 stored 块的 PNG 编码器（最简单，但五密度合计 ~290KB，包体翻倍还多，见 §4.3 算账）。提案：**(a)**（理由：fixed-Huffman 下 flat 色块五张合计 <10KB，与对照包 9,512B 同量级；(b) 是二进制进仓、改动须另找工具链复现；(c) 的体积代价不可接受）。 | §4.3 的编码器；`src/packaging/` 或新 `src/png/` 的落点（实施时定）；自验（Python zlib 解码逐像素比对） | 设计稿 §1.8、§4.3 | |
| S4-I-5 | 图标归属：配置还是注解 | 现状：应用没有任何图标输入口（S4-I-N6）。选项：(a) 项目配置 `tiedirect.proj [android] icon = <路径>`（跟结绳 `appConfig.appIcon` 同款归属；应用身份与 label/package 同节，不新增注解、不新增解析管线）；(b) 源码注解（仿 `@安卓资源.图片` 补一个 mipmap 形态；但图标是应用级身份，没有自然的挂载点，且结绳明确没有该注解）；(c) 两者都给（配置优先、注解可覆盖；但两套入口的优先级与冲突语义须另定）。提案：**(a)**（理由：结绳已验证“配置层管图标”这条路；(b) 是为一个应用级属性发明一套类级注解，挂载点与解析管线都是新成本；(c) 首轮不建议——两套入口的优先级是新增语义，等有人真要注解形态时再加）。 | §7.1 的配置键；`options.cpp` 的 proj 解析 + `ProjectConfig` 字段；`decl.icon` 优先级表（§7.4） | 设计稿 §1.6、§7 | |
| S4-I-6 | 自定义图标输入形态 | 现状：无自定义入口（S4-I-5 定了才有）。选项：(a) 单母版 + 编译器下采样（用户只给一张 ≥192 的正方形 PNG，双线性下采样到五密度）；(b) 五密度目录形态（用户备五张图，逐密度指定）；(c) 只收恰好 192x192 的 PNG（不接受更大母版）。提案：**(a)**（理由：用户只备一张图最省事；(b) 是五倍准备工作，且与“默认图现绘现编”的管线不统一；(c) 的 192 上限没有道理——更大母版下采样质量更好，不应拒收）。 | §7.2 的母版校验与双线性下采样；测试说明 V-I-4 的四种非法输入负对照 | 设计稿 §7.2 | |
| S4-I-7 | 声明缺失/非法的语义 | 现状：无自定义入口，故无语义。选项：(a) 一律编译期报错、不静默回退默认（`icon` 路径不存在 / 非 PNG / 非正方形 / 边长 <192 四种各一例；默认图生成失败同样报错，不出无图标包）；(b) 非法时警告 + 回退默认图（不断构建）。提案：**(a)**（理由：用户明示要换图，静默回退等于撒谎——与 S4-I-1(b) 否决的理由相同；报错码复用 MFT-3xx 或新增，实施时按诊断码现状取）。 | §7.3 的四种报错；测试说明 V-I-4 的负对照 | 设计稿 §3.3、§7.3 | |
| S4-I-8 | AAR 合并接线范围 | 现状：`merge_aar_manifests` 全仓零调用点（DEP-1 deferred），只在单测里存在。选项：(a) 全量接入 runPipeline（sema 之后、清单生成之前；合并只搬运引用描述串，ID 解析统一在 §3 做；今天的实际回归面是零——唯一 AAR 消费者的夹具 AAR 无 application 属性、无组件，见 §1.3）；(b) 只接 icon/theme 两行（须拆 merge 函数，新增接缝）；(c) 本轮不接（AAR 图标继续不生效，另立项）。提案：**(a)**（理由：不接线，AAR 图标路径永远是死代码，S4-I-1 的解析器只有默认串可测；(b) 的拆分是为了“少改”而新增接缝，得不偿失；(c) 等于承认合并函数继续死着——DEP-1 的遗留接线迟早要做，本轮顺手做掉，回归面已核对为零）。 | §8 的接入位置；`driver.cpp` 的 runPipeline；`merge_aar_manifests` 的调用点；测试说明 V-I-5 的 aapt2 前后对比 | 设计稿 §1.2、§1.3、§8 | |
| S4-I-9 | 池扩展形态 | 现状：mipmap 不在 16 种白名单内，R.txt 行被跳过；app 无自有资源入口；1:1 检查跳过 mipmap。选项：(a) mipmap 进白名单（16 → 17 种）+ 池新增 app 资源入口（推荐 `AddAppResource(type, name, res_files)`，不伪造 R.txt 行；默认图与自定义图均以 app 输入进池，排首位）+ 1:1 检查覆盖 mipmap（43 个 AAR 语料无 mipmap 行，零回归；未来缺文件 newly 报 PKG-451 是正确的 fail-closed）；(b) 图标不走池（manifest_gen 直写固定 ID 如 `0x7f010000`，arsc 另算；但 ID 冲突风险自担，且违背“两后端消费同一张资源表”原则）。提案：**(a)**（理由：(b) 是绕开资源表走私 ID，池不知道、后端不知道、verify-apk 验不到；(a) 的改动面是白名单 +1 与一个新入口，回归面已核对为零）。 | §6 的白名单、入口、1:1 检查、ID 分配；`test_resources.cpp` 的 mipmap 跳过断言改为正向；R.txt 形态不变 | 设计稿 §1.4、§6 | |
| S4-I-10 | 验证口径 | 现状：无图标检查（verify-apk 无图标项；测试说明无 V-I 项；golden 里 icon 仍是字符串）。选项：(a) V-I-1–V-I-5（主机 aapt2 引用 + 包结构 + 负对照；真机默认图标两载体截图 + 自定义图标卸载重装 + 回归抽查；verify-apk 新检查项编号按实施时现状顺延，不得复用 V-S8/V-S9）；(b) 只做主机检查、不做真机（图标是显示问题，log 行证明不了，须截图）。提案：**(a)**（理由：图标是显示问题，主机 aapt2 只能证明引用与文件在，不能证明启动器画出来了；(b) 等于放弃最终判据——本项目的规矩是屏幕为准，图标更须如此）。 | §9 的 V-I-1–V-I-5；`stage3/W12-TEST-INSTRUCTIONS.md` 新增一节；verify-apk 检查项编号 | 设计稿 §9 | |
| S4-I-11 | 合入顺序 | 现状：本分支基底 main `6c35370`；另有三条未合入分支（`stage4-batch2`、`stage4-bridge-batch2`、`stage4-dbg-panel-rounded`）。选项：(a) batch2 → bridge2（rebase 或先合入 batch2）→ 本分支最后（本分支不依赖前两者、不被依赖，合入时若 main 前进则 rebase + 重跑全量）；(b) 本分支插队先合入（须前两者 rebase 到含图标的 main，改动面无重叠但基底要重算）；(c) 与 D-INT-120 修法同批合入（两者无重叠文件，可并行实施，但合入仍须逐批、逐批跑全量）。提案：**(a)**（理由：用户已定序“桥第二批验证过后做标准库迁移”，batch2/bridge2 在迁移之前；图标不阻塞迁移，也不被迁移依赖，排最后最稳；(b) 会打乱已定序，(c) 的“同批”在操作上仍是逐批，没有收益）。 | §10.2 的顺序；rebase 时 manifest golden 与 e2e pin 按合并后 diff 重算 | 设计稿 §10.2 | |
