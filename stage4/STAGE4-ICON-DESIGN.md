# 启动器图标缺失修法设计稿

> **状态**：设计稿，待用户拍板。**只写设计，未动实现代码。**
> 分支 `fix-launcher-icon`（从 main `6c35370` 建；worktree `~/workspace/icon-fix-wt`）；
> 版本号仍是 `0.0.1-dev`。
> 本稿只修一件事：让 `android:icon` 真正指向一个存在的图标资源，使启动器显示图标。
> 不改 theme（D-INT-88 已修）、不改载体、不改 DEX/运行时分发。

---

## §0 背景与范围

### §0.1 问题（用户所见，已核实）

用户在 `AndroidManifest.xml` 里看到 `android:icon="\@mipmap/ic_launcher"`，问斜杠是怎么回事。
核查结论（2026-12-10，主代理已用 aapt2 核实 `bridge2-demo-native` 包）：

- `/` 本身没问题，是资源引用的标准分隔符（`@类型/名字`）。
- 真正有问题的是 `\`：它是转储工具的转义，意思是“这是个纯字符串，不是个引用”。
  aapt2 在同个包里显示 icon 是 `"@mipmap/ic_launcher" (Raw: "@mipmap/ic_launcher")`（字符串），
  而 theme 是 `@0x01030007`（真正的引用）。
- 后果：系统读图标要的是资源 ID，字符串拿不到 ID，图标被忽略，启动器没有图标。

### §0.2 根因（双重，已证实，不是假设）

1. **清单侧**：`src/manifest/manifest_gen.cpp:946-948` 把 icon 按
   `AxmlAttribute::String` 写出，默认值就是字符串 `"@mipmap/ic_launcher"`：

   ```cpp
   application.attrs.push_back(AxmlAttribute::String(
       kAndroidNamespace, "icon",
       decl.icon.empty() ? "@mipmap/ic_launcher" : decl.icon));
   ```

   这与 theme 的旧病同款——theme 已由 D-INT-88 修成 `AxmlAttribute::Reference`
   （见同文件 `:949-968` 注释），icon 还没修。`PackageParser` 用 `getResourceId` 读 icon，
   字符串返回 0，图标被忽略。
2. **资源侧**：包里根本没有图标资源可指。`bridge2-demo-native` 包内 `res/` 条目为 0 个，
   且全仓没有任何 `resources.arsc` 的写出点（见 §1.5）。只修清单发射、把 icon 改成
   `0x7f……` 引用而不补资源与 arsc，引用是悬空的，启动器一样拿不到图。
   **两件缺一不可，须同轮做完；任何一件单独交付都看不见图标。**

### §0.3 目标态（已用真实 APK 对照，不是推测）

取 Aster 的 `icon_text_demo.apk`（`~/workspace/projects/Aster/ci-artifacts/`，aapt 构建）作对照，
aapt2 dump 与 unzip 实测：

```
A: http://schemas.android.com/apk/res/android:icon(0x01010002)=@0x7f010000
res/drawable-nodpi/ic_launcher.png   192x192，9,512 字节，ZIP 内 Stored
resources.arsc                       876 字节，ZIP 内 Stored
```

即目标态三件套：**清单 icon 是 `0x7f……` 引用 + `res/…/ic_launcher.png` 在包里 +
`resources.arsc` 把 ID 映射到该文件**。本稿的全部改动都是为了凑齐这三件套。
（注：对照包用的是 `drawable-nodpi` 单文件；本稿推荐的默认形态仍是 `mipmap` 五密度，
见 §4 与 S4-I-3——`@mipmap/ic_launcher` 是今天写死的默认串，不改名字只改形态，
改动面最小；单 nodpi 文件列为选项 (b)。）

### §0.4 本稿做五件事（都是设计，不含实现）

| # | 事项 | 落点 |
|---|---|---|
| 1 | icon 改成引用发射：ID 从资源池查，不写死 | §3 |
| 2 | 默认图标图形与生成方式（五密度 mipmap PNG，编译器内生成） | §4 |
| 3 | 最小 `resources.arsc` 写出 + 打包接线 | §5 |
| 4 | 资源池扩展：mipmap 进白名单、app 自有资源入口、ID 分配 | §6 |
| 5 | 项目配置自定义图标 + AAR 合并接线（DEP-1） | §7、§8 |

验证口径见 §9；工作分解与合入顺序见 §10；不做事项见 §11。

---

## §1 现状核对（逐项读回代码与实测，不是凭印象）

### §1.1 清单发射：icon 是字符串，theme 是引用

`src/manifest/manifest_gen.cpp:941-968`（已读回原文）：

- `:941` label 是 String；`:946-948` icon 是 String（默认 `"@mipmap/ic_launcher"`，否则 `decl.icon` 原样写出）；
- `:949-968` theme 是 D-INT-88 修后的形态：`@android:style/` 开头且 `FrameworkStyleId` 查表命中
  → `AxmlAttribute::Reference`（如 `0x01030007`）；查不到 → 保持 String。
- `AxmlAttribute::Reference`（`src/manifest/axml.h:38-56`）发 TYPE_REFERENCE（0x01），
  raw 值即资源 ID；`FrameworkStyleId`（`src/manifest/axml.cpp:227` 起）以 API 35 `android.jar`
  的 `android.R$style` 为准，aapt2 对照一致。
- `generate_manifest_axml(decl, bindings, diags)`（`src/manifest/manifest_gen.h:21`）收得到
  `bindings`，但 **manifest_gen.cpp 全文件没有任何 `resource_pool` 引用**——池在调用点已建好，
  清单生成却从来没用过它。引用发射须把池接进来，这是本稿 §3 的改动点。
- 另：`src/manifest/axml.cpp:175` 有属性 ID 表，`{"icon", 0x01010002}`，与 aapt2 dump 的
  `android:icon(0x01010002)` 一致。

### §1.2 `decl.icon` 的来源：今天只有两条路，且一条是死的

`src/manifest/manifest_decl.h:106-110`：`icon`/`theme` 是 `std::string`，空 = 内置默认；
注释写明“AAR merge fills them only when the app leaves them empty”。实际来源核对：

- **应用侧没有任何输入口**：`ProjectConfig`（`src/cli/driver.h:90-105`）无 icon 字段；
  `tiedirect.proj` 的 `[android]` 节只有 package / package_prefix / min_sdk / target_sdk /
  label / abi（`src/cli/options.cpp:110-159`）；sema 全仓没有任何写 `decl.icon` 的地方。
  今天应用改不了自己的图标。
- **`@附加清单` 也写不了 icon**：application 挂载的节点在 `manifest_gen.cpp:1091-1092`
  是以**子元素**追加到 `<application>` 下，不是写到 `<application>` 元素自身的属性上。
  用户写 `<application android:icon="…">` 片段只会得到一个嵌套的 `<application>` 子元素，
  不是应用属性。——这条是读代码确认的，不是假设。
- **AAR 合并是唯一填充口，但是死的**：`merge_aar_manifests`
  （`src/manifest/manifest_check.cpp:327`，`:408-409`：`decl.icon` 为空且 AAR 有
  `app_icon` 时取第一个 AAR 的）**全仓零调用点**（grep `merge_aar_manifests(` 只剩定义本身）。
  驱动 `driver.cpp:722` 注释明言“pipeline wiring deferred with DEP-1”。
  AAR 的 icon/theme/label/组件合并今天全部不生效，只在单测里存在
  （`tests/manifest/test_manifest.cpp:861-921`：合并填 icon/theme、AXML 往返，
  均只测函数本身）。
- AAR 的 icon 值本身是规范串：AXML 路径读 `child.attr_value(kAndroidNamespace, "icon")`
  （`manifest_check.cpp:174`），Reference 属性的 `attr_value` 返回规范形
  `"@mipmap/…"` 或 `"@0x…"`；文本路径读 `AttrText`（`:276`）得字面串。
  所以 `decl.icon` 今天的约定就是“引用描述字符串”，不是 ID——§3 的解析器按此约定写。

### §1.3 AAR 合并接线的实际回归面（已核对，不是“全量未知”）

- 今天唯一声明 AAR 依赖的演示是 webview-demo：
  `examples/webview-demo/src/main.t:60` `@外部依赖库("../deps/demo-res.aar")`；
  其余演示均无 AAR 依赖。
- 该夹具 AAR 的清单就是一行 `<manifest package="com.example.test" />`
  （`examples/webview-demo/deps/demo-res.aar` 内实测），无 application 元素、无 icon/label/theme、无组件。
  故**把合并全量接通后，今天没有任何已发包的清单会变**（webview-demo 得不到任何新属性；
  其余演示根本不走合并）。实施时以 aapt2 dump 前后对比为证（见 §9 V-I-5）。
- 真正的合并用户是未来的标准库迁移（结绳安卓基本库带 43 个 AAR）；那时合并才开始有实际输入。

### §1.4 资源池与打包：mipmap 不在白名单，app 没有自有资源，arsc 不存在

- 白名单 16 种（`src/binding/resource_pool.h:12` 头注释）：anim、animator、attr、bool、color、
  dimen、drawable、id、integer、interpolator、layout、plurals、string、style、styleable、xml。
  **无 mipmap/raw/font**——“语料中无此三类，未来含这些类型的 AAR 须扩白名单（已知缺口）”。
  `resource_pool.cpp:289`：非白名单文件类型不进 1:1 检查；
  `tests/binding/test_resources.cpp:205-214`：`int mipmap ic_launcher 0x0` 行建池后
  `pool.Find("mipmap", "ic_launcher") == nullptr`（行被跳过）。mipmap 行今天进不了池。
- **app 自有资源不存在**：池头注释明言“第 3 段应用无自有 res/ 与 R.txt，app 优先实际空转”。
  `ResourcePool::Build` 只接 AAR 列表（`src/cli/driver.cpp:299-336` `AttachResourcePool`，
  只读 `bindings->aar_resources`）；`BuildTables` 注释“app 自有资源（第 3 段无）排首位”是预留位。
  默认图标须以 app 资源身份进池，这是本稿 §6 的改动点。
- 打包：`src/packaging/packaging.cpp:79-131` 按 `PackagedResFiles()` 把已打包库的 res/ 条目
  原样写入 APK（DEFLATED；ZIP 顺序注释：Manifest 0、res/ 1、assets/ 2、lib/ 3、dex 4、
  META-INF 5——**没有 resources.arsc 的位置**）。全仓 grep `arsc` 无任何写出点。
  STAGE3-REPORT.md:4313 早已登记：“icon 仍是字符串（无 resources.arsc/mipmap 资源 ID，
  启动器图标缺失）”。
- ID 分配（池头注释）：最终 ID = `0x7f000000 | (type_id << 16) | entry_index`，
  type_id 按标量 final 类型的首次出现顺序从 1 起；冲突规则 app 优先、依赖靠前者优先。
  若工程无 AAR、mipmap 是唯一类型，则 `(mipmap, ic_launcher)` 的最终 ID 为 `0x7f010000`——
  与 §0.3 对照包的实测值恰好一致，可作实施对照（但 §3 强调：ID 由池算出，不写死）。

### §1.5 D-INT-88 的记录位置（与派单假设不符，见附录 B）

`src/sema/DEVIATIONS.md` 里**没有 D-INT-88 条目**（grep 无命中）。D-INT-88 的完整记录在：
STAGE3-REPORT.md（§D-INT-88 节与 §D-4 表）、`manifest_gen.cpp:949` 注释、`axml.h:38` 注释、
`stage3/STAGE3-DESIGN.md:1066-1067`（D-3/D-4 行）。本稿的 DEVIATIONS 登记须新建
“D-INT-121 启动器图标”条目（编号顺延：现有 D-INT-120 为最新），并在其中注明 D-INT-88 的
引用位置，不假装 DEVIATIONS 里已有该条。

### §1.6 结绳对照（已核实本地公开仓，不假设有现成 mipmap 注解可抄）

来源：`~/workspace/tiecode-compiler-public/docs/结绳语法.md`、
`docs/平台集成编译器.md`、`headers/tiec/c_api.h`（均已读回原文）：

- 资源注解两组，无 mipmap 专属注解：
  `@附加权限("权限名")`、`@附加清单("内容")`（节点两种写法都认：
  `.节点("application")` 与具名参数形 `节点="application"`（结绳现有写法，
  如浏览框组件.t:7 `节点="component.property"`；结绳原样能编；用户 2026-12-10
  06:51 定两种都认）；不带节点默认 `"application"`；节点可取 manifest /
  application.property / component.property / component.child；方法上的内容支持
  `${参数名}` 调用点常量替换，结绳语法.md:1129、1162-1178）、
  `@附加资源("路径")`（拷到 Android assets/附加资源目录，:1130）；
  `@安卓资源("路径")` 通用目录，`@安卓资源.图片/.动画/.布局/.XML` 分别进 drawable / anim /
  layout / xml（:158、1131-1135）。基本库里实际只见到 `@安卓资源.XML` 一处（无障碍.t）。
- `@值输出规则("@android/drawable" / "@android/drawable-xxh" / "@android/string" /
  "@android/theme" / "@android/anim" / "@android/xml")`（:167-172、1078）：绑定到类后，
  该类接收的常量值在编译期转资源引用；值以 `@` 开头直接引已有资源名，否则按文件路径解析
  并复制到对应资源目录。
- **启动图标不在源码注解里**：结绳走编译器配置层，
  `android.appConfig.appIcon`（例 `"/res/icon.png"`，平台集成编译器.md:137、
  `headers/tiec/c_api.h:135`），另有 searchPrefixes 的 res/assets 搜寻路径。
- 对本稿的含义：图标归属应跟结绳一样放**项目配置层**（`tiedirect.proj`），而不是给源码加注解；
  结绳没有 mipmap 注解可抄，也不要仿 `@安卓资源.图片` 补一个 mipmap 形态——图标是应用级身份，
  不是类级资源，注解没有自然的挂载点。详见 §7 与 S4-I-5。

### §1.7 框架图标 ID（已核实，可作 fallback，但不作默认）

API 35 `android.jar`（`~/workspace/aster-tiecode-plugin/tools/android.jar`），
`javap -constants` 实测：

- `android.R$mipmap.sym_def_app_icon = 17629184` = `0x010D0000`
- `android.R$drawable.sym_def_app_icon = 17301651` = `0x01080093`

框架图标无需 arsc 即可解析（系统框架资源），可作“引用链最小验证”的 fallback，
但它是系统默认图标形，与 TieDirect 无关，不作默认图标（见 S4-I-3 选项 (c)）。

### §1.8 默认图生成的原材料（已核对）

- CRC32 已有：`Crc32Ieee`（`src/packaging/hash_util.h:14-15`，ZIP 在用）。
- **PNG 编码器不存在**：全仓无 PNG 写出点。ZIP 的 DEFLATE 编码器只会 stored 块
  （`src/packaging/packaging.cpp` 注释“DEFLATED 用 shipped zip 编码器（stored 块的 DEFLATE 格式）”），
  PNG 若只用 stored 块则体积爆炸（见 §4.3 算账），故须另写 fixed-Huffman DEFLATE（约 100–150 行，
  RFC 1951 固定表 + Adler-32），或改走预渲染资产（见 S4-I-4）。
- 字体：默认图只画 ASCII “TD”，内置 5x7 点阵，不引任何字体文件、不涉许可；
  不要用 Aster 的 logo 与图标集（另一条线的目标）。

---

## §2 目标形态（总装配图）

```
tiedirect.proj [android] icon = <路径>（可选；不设走默认）
        │  §7
        ▼
driver runPipeline：AttachResourcePool（池已建，§6）→ sema（decl 齐）
        │  merge_aar_manifests 接通（§8，DEP-1）
        ▼
manifest_gen：decl.icon 解析为 (type, name) → 池 Find 取最终 ID
        │  查不到 → 编译期报错（§3）；框架形查框架表
        ▼  AxmlAttribute::Reference（TYPE_REFERENCE）
AndroidManifest.xml（icon = @0x7f010000 之类，由池算出）
        │
        ├─ res/mipmap-{mdpi,hdpi,xhdpi,xxhdpi,xxxhdpi}/ic_launcher.png（§4，编译器生成）
        └─ resources.arsc（§5，最小 writer：1 package / 1 mipmap type / 5 entries）
打包 ZIP 顺序：Manifest → resources.arsc → res/ → assets/ → lib/ → dex → META-INF
```

不变的：ZIP 时间戳 1980-01-01、条目名 ASCII、DEFLATED/STORED 口径见 §5.3、
构建确定性（同输入同 SHA）。

---

## §3 引用发射：`decl.icon` 解析 → 池查 ID → Reference

### §3.1 解析规则（`decl.icon` 是“引用描述字符串”，见 §1.2）

| 输入形 | 含义 | ID 来源 |
|---|---|---|
| `@mipmap/ic_launcher`（默认） | app 资源 | 池 `Find("mipmap", "ic_launcher")` |
| `@mipmap/<名>`、`@drawable/<名>` | app 资源 | 池 `Find(type, name)` |
| `@android:mipmap/<名>`、`@android:drawable/<名>` | 框架资源 | 框架表（沿用 `FrameworkStyleId` 模式，新增 `FrameworkMipmapId` / `FrameworkDrawableId`，以 API 35 `android.jar` 为准，aapt2 对照） |
| `@0x........`（AAR 旧 ID 的规范形） | 旧 ID，无意义 | **不直接采用**：须先还原 (type, name) 再查池；还原不出来 → 报错（见 §3.3） |
| 其它（无 `@`、空串、非法字符） | 非法 | 报错 |

### §3.2 发射

- 查到 ID → `AxmlAttribute::Reference(kAndroidNamespace, "icon", <规范串>, id)`，
  与 theme 的 D-INT-88 形态一致；`attr_value` 仍返回规范串，现有读回路径不受影响。
- manifest_gen 须从 `bindings.resource_pool()` 取池（调用点已传入 bindings，
  见 §1.1；今天 manifest_gen 不用池是缺口，不是接口缺失）。
- `@0x……` 的还原：AAR 清单里的引用 ID 是该 AAR 构建时的旧编号，重编号后无效；
  还原须靠 AAR 的 R.txt 反向查 `(type, name)`（该库 R.txt 里旧 ID 对应的行）。
  若 AAR 未带 R.txt 或行不存在 → 报错，不猜。

### §3.3 查不到的语义（fail-closed，不静默回退字符串）

- app 资源在池里查不到、框架名查表不命中、`@0x……` 还原失败 → **编译期报错**，
  不回退字符串形态。理由：字符串形态是静默失效的旧病（本稿 §0.2 的根因），
  回退等于把 bug 藏回去；报错码复用 MFT-3xx（清单）或新增，实施时按诊断码现状取
  （TD-F 最高 522、TD-I 最高 105，见桥第二批设计附录；MFT 段须实施时核对空闲号）。
- 唯一的例外是 §8 的 AAR 路径：AAR 自身 1:1 检查（PKG-451）已过的前提下，
  其 icon 查不到应视为编译器 bug，同样报错，不降级。

---

## §4 默认图标：图案、密度、生成方式

### §4.1 图案（推荐，待 S4-I-3 拍板）

- **深红圆角方块 + 白色 “TD”**。底色取 debug 缎带红 RGB(155, 38, 52) 作品牌色
  （与缎带同色，TieDirect 视觉身份一致）；圆角半径取边长的 1/6（与面板圆角 12dp 同款比例感，
  非硬性）；“TD” 白字居中，内置 5x7 ASCII 点阵（T、D 两字母各 5x7，字间距 1px，按密度缩放，
  不引字体文件）。
- 不用 Aster 的 logo 与图标集（另一条线的目标）；不用系统默认图标形作默认（见 §1.7）。

### §4.2 密度（推荐，待 S4-I-3 拍板）

五密度 mipmap PNG，与默认串 `@mipmap/ic_launcher` 的名字一致：

| 密度 | 尺寸 | 用途 |
|---|---|---|
| mdpi | 48x48 | 基准 |
| hdpi | 72x72 | 1.5x |
| xhdpi | 96x96 | 2x |
| xxhdpi | 144x144 | 3x |
| xxxhdpi | 192x192 | 4x |

不做自适应图标（`mipmap-anydpi-v26` XML + 前景/背景层，本轮不做，见 §11）；
不设 `android:roundIcon`（系统由 icon 派生，见 §11）。Android 16 启动器对 legacy
mipmap PNG 照常显示（系统加罩），不做自适应只是少了自定义前景/背景层，不是没有图标。

### §4.3 生成方式（推荐，待 S4-I-4 拍板）

**编译器内最小 PNG 编码器，现绘现编，不进仓二进制资产。**

- 绘制：按 §4.1 在内存里画 RGBA 位图（圆角方块填充 + 5x7 点阵描字），五密度各一张。
- 编码：PNG（colortype 6 RGBA、bitdepth 8、filter 0 None）+ zlib 流
  （`0x78 0x01` + fixed-Huffman DEFLATE + Adler-32）+ chunk CRC32（复用 `Crc32Ieee`）。
  fixed-Huffman 约 100–150 行（RFC 1951 固定表）， flat 色块压缩率极高。
- **算账（为什么不用 stored 块）**：五密度 RGBA 原始字节 = 48²×4 + 72²×4 + 96²×4 +
  144²×4 + 192²×4 ≈ 9KB + 20KB + 36KB + 81KB + 144KB ≈ **290KB**。
  只用 stored 块的 PNG 会让 APK 胀大 ~290KB（现 bridge2 包才 ~226KB，翻倍还多）。
  fixed-Huffman 下 flat 色块每张约 0.5–3KB，五张合计 **<10KB**。
  对照：Aster 对照包的 192x192 调色板 PNG 是 9,512 字节。
- 备选（b）仓内放预渲染 PNG 资产：5 个文件合计 ~10KB，构建期原样拷贝；
  缺点是二进制进仓、图案改动须重新生成且生成过程须可复现（脚本与工具链另定）。
  备选（c）单 `drawable-nodpi` 文件（仿 Aster 对照包）：省 4 个文件，但与默认串
  `@mipmap/ic_launcher` 的名字不一致（须改默认串），且高密度屏上放大发虚。
- 编码器自验：Python `zlib.decompress` 解 IDAT、逐像素比对；`file` 认 PNG；
  真机启动器显示为最终判据（§9 V-I-3）。

---

## §5 `resources.arsc` 最小 writer

### §5.1 为什么必须有 arsc

系统解析 app 资源 ID（`0x7f……`）只走应用自己的 `resources.arsc`。
无 arsc 时 `Resources.getDrawable(0x7f010000)` 抛 `NotFoundException`，
启动器回退默认图标——与今天字符串被忽略的结果一样，只是换了个失败点。
D-INT-93 的“resources.arsc 不需要”只对**框架**主题成立（框架资源由系统解析），
不延及 app 资源。本稿须写 arsc。

### §5.2 最小形态（只含图标，不含其它资源）

- 1 个 package chunk（package 名 = 应用包名，`com.example.…`）；
- 1 个 type chunk（`mipmap`，type_id 由池的分配顺序定，与 §6 一致）；
- 5 个 entry（每密度 1 个），每个 entry 指到对应的 `res/mipmap-*/ic_launcher.png`，
  config 按密度填（mdpi/hdpi/xhdpi/xxhdpi/xxxhdpi）。
- 规模对照：Aster 对照包的 arsc 仅 876 字节（含 1 个 drawable entry）；
  本稿 5 个 entry 的 arsc 约 1–2KB。
- **ID 与 arsc 必须同源**：entry 的 ID 取池 `Find` 的最终 ID（§6），
  不另算、不写死；writer 只负责序列化池已有的 (type, name, id, 文件) 映射。
  校验：writer 写完后自读一遍，entry 数 = 池 finals_ 中 mipmap 行数，ID 逐项相等，
  否则构建失败（MFT-312 同款自查思路）。

### §5.3 打包接线

- ZIP 顺序在 §6.3 现有定序上加一档：`AndroidManifest.xml` → **`resources.arsc`** →
  `res/…` → `assets/…` → `lib/…` → `classes.dex` → `META-INF/…`
  （与 aapt 的顺序一致；`assemble_zip` 的显式定序表 +1 档，见 `packaging.cpp` 注释）。
- 条目压缩：PNG 与 arsc 用 **STORED**（与 aapt 对照包一致：PNG 与 arsc 均 Stored；
  PNG 已是熵编码，再 DEFLATE 无收益；arsc 仅 1–2KB，差异可忽略）。
  其余 res/ 条目沿用 W8 的 DEFLATED 口径，不动。
- 时间戳仍 1980-01-01，条目名 ASCII，构建确定性不变。
- D-INT-122 后续修法（2026-12-10，用户批“把这些一起做了”，分支
  `fix-launcher-icon`，提交 8c8f6c9/949d5aa/e880bf4/dd9843c/a105979，
  未合入未推送；全量 9833/9833，0 失败，e2e PASS）：
  - 清单改 STORED + 4 字节对齐；arsc 与 PNG（STORED）4 字节对齐
    （此前 arsc 数据偏移 %4=2、3 个 PNG %4=1/2/3）；DEFLATED 条目
    不对齐（zipalign 免检压缩条目）。
  - .so/dex 的 ZIP 内偏移做 16K 对齐：默认 page_size 4096→16384，
    dex 由硬编码 4 改为 page_size_；v1 签名重组装对齐推断链加
    16384 优先（16384→4096→4）。主机核验：6 包 .so/dex 数据偏移
    %16384==0、`zipalign -c 4` 全过。注意：`zipalign -c 16384`
    不是 16K 页对齐的正确检查——它要求每个未压缩条目都 16K 对齐
    （含清单/arsc/PNG，aapt2 自产包也不过）；16K 页对齐只约束
    可加载代码（.so/dex），以直接读数据偏移为准（packaging 第
    30 节测试 + 主机逐包偏移表）。
  - arsc 增 string/app_name 类型（0x7f020000，值即 label 文本，
    与 aapt2/Aster 一致）；TypeSpec flags 按条目定（有非零密度
    config 0x100、只有默认 config 0x0；真 aapt2 2.19 实测）。
    清单 label 仍保持字面量不变。不改的三项（真 aapt2 同款）：
    TypeSpec flags 0x100 本身不是 bug、lastPublicType/Key 0/0、
    类型池 UTF-16。
  - activity 补 label（值与应用 label 相同，与 Aster 一致）。
  - 真 16K 页同余还需链接器侧 .so 的 p_align 0x4000——那是 L-7
    自写链接器的事：self-linker 分支 L-7 已完成并核实（e45cb67，
    LOAD 全部 16KB 对齐），待合入；本分支仍用 NDK 驱动链 .so，
    其 p_align 为 0x1000。

---

## §6 资源池扩展

### §6.1 mipmap 进白名单

`kResourceTypeWhitelist` 16 → 17 种，加 `mipmap`。`IsResourceType("mipmap")` 为真后：

- R.txt 的 `int mipmap <名> <值>` 行进池（今天被跳过，见 §1.4）；
- `ExtractResourceDeclarations` 对 `res/mipmap-*/<名>.png` 抽 `(mipmap, <名>)` 声明
  （今天 `resource_pool.cpp:289` 跳过，改为纳入）；
- 1:1 检查（PKG-451）覆盖 mipmap：R.txt 有行而 res/ 无文件、或反之，均报错。
  回归面：43 个 AAR 语料中无 mipmap 行（W8 实测），故白名单扩展对既有语料零回归；
  未来 AAR 含 mipmap 行缺文件时会 newly 报 PKG-451——这是正确的 fail-closed，
  不是回归。

### §6.2 app 自有资源入口

池新增 app 侧输入（形态待实施定，推荐 `AddAppResource(type, name, res_files)`，
不伪造 R.txt 行）：

- 默认图标以 app 输入进池，排首位（沿用 `BuildTables` 注释“app 自有资源排首位”的预留位，
  app 优先规则于是真正生效一次）；
- 自定义图标（§7）同样以 app 输入进池，(type, name) 仍为 `(mipmap, ic_launcher)`，
  覆盖默认图（同 (type, name) 的 app 输入唯一，覆盖即替换，不并存）；
- AAR 的 mipmap 行按既有规则进池（依赖声明顺序，app 优先）。

### §6.3 ID 分配

沿用池既有规则（`0x7f000000 | (type_id << 16) | entry_index`，type_id 按首次出现顺序）。
默认图标在无 AAR 工程里的 ID 为 `0x7f010000`（与 §0.3 对照包一致，可作对照）；
有 AAR 时 type_id 顺延，ID 由池算出，manifest_gen 与 arsc writer 都只读池的结果，
**全仓不写死 `0x7f010000`**。

---

## §7 项目配置与自定义图标

### §7.1 归属（推荐，待 S4-I-5 拍板）

**放项目配置 `tiedirect.proj`，不给源码加注解。** 理由（结绳对照，§1.6）：

- 结绳的启动图标走编译器配置 `android.appConfig.appIcon`，不在源码注解里；
  结绳没有 mipmap 注解可抄；`@安卓资源.图片` 一族挂在类/变量/方法上，
  图标是应用级身份，没有自然的挂载点。
- TieDirect 今天已有同款先例：`label`、`package`、`min_sdk` 等应用身份都在
  `tiedirect.proj [android]` 节（`src/cli/options.cpp:110-159`），图标跟它们放一起，
  不新增注解、不新增解析管线。

形态（推荐）：

```ini
[android]
icon = res/icon.png
```

路径相对工程目录（与 `@附加资源` 相对 .t 文件的约定不同，配置层路径一律相对工程目录，
与 `tiedirect.proj` 自身位置一致）。

### §7.2 自定义图标的输入形态（推荐，待 S4-I-6 拍板）

- **单母版 + 编译器下采样**：用户只给一张 192x192（或更大）的正方形 PNG，
  编译器双线性下采样到五密度。母版须为 PNG、须正方形、边长 ≥192；
  非 PNG / 非正方形 / 边长 <192 → 编译期报错（见 §7.3）。
  不接受 SVG/矢量（无光栅器）；不接受五密度目录形态（用户要备五张图太啰嗦，
  且与“默认图现绘现编”的管线不统一）。
- 下采样算法：直通 alpha 双线性插值（约 40 行）；母版自身即 xxxhdpi 档，
  其余四档由它下采样。alpha 预乘与否按实施时核对（flat 图无半透明渐变时两者无差；
  母版带半透明边缘时以核对结果为准，写进实施提交）。

### §7.3 缺失与非法的语义（推荐，待 S4-I-7 拍板）

- `icon` 指的路径不存在、不是 PNG、不是正方形、边长 <192 → **编译期报错**，
  不静默回退默认图。理由同 §3.3：用户明示要换图，静默回退等于撒谎。
- 默认图生成失败（理论上不应发生：图案与编码器都是编译器内置）→ 同样报错，
  不出无图标包。

### §7.4 优先级（`decl.icon` 的最终值）

1. `tiedirect.proj [android] icon`（若设；解析为 `@mipmap/ic_launcher` 的引用描述，
   文件进池作 app 输入，见 §6.2）；
2. AAR 合并（第一个声明 icon 的 AAR，见 §8）；
3. 内置默认 `@mipmap/ic_launcher`。

`@附加清单` 不参与（它写不了 application 自身属性，见 §1.2）。

---

## §8 AAR 合并接线（DEP-1）

### §8.1 接入位置与范围（推荐，待 S4-I-8 拍板）

- **全量接入 `merge_aar_manifests`**（推荐）：位置在 `runPipeline` 里 sema 之后、
  `generate_manifest_axml` 之前（`driver.cpp` 约 :701 前；池已建 `:464`、decl 已齐）。
  合并只搬运**引用描述字符串**（`decl.icon = "@mipmap/…"`），不解析 ID；
  ID 解析统一在 §3 的发射时做（池已建、AAR 资源已进池）。
- 范围说明：该函数除 icon/theme 外还合并组件、uses-feature、queries、label。
  今天的实际回归面是零（§1.3：唯一 AAR 消费者的夹具 AAR 无 application 属性、无组件），
  实施时以 aapt2 dump 前后对比为证。拆函数只接 icon/theme 两行反而新增接缝，
  不推荐（见 S4-I-8 选项 (b) 的否决理由）。
- 合并时 `decl.icon` 已有值（proj 配置）则 AAR 不覆盖——app 优先（既有语义，
  `manifest_check.cpp:408` 的 `decl->icon.empty()` 守卫）。

### §8.2 AAR 的 icon 查不到时

AAR 的 icon 引用在池里查不到 → 编译期报错（§3.3 同款）。分两种情形，实施时区分诊断：

- AAR 自身 1:1 检查已过但 icon 仍查不到 → 编译器 bug 形态，报错并附 AAR 路径与引用串；
- AAR 自身 1:1 检查未过 → PKG-451 已在建池时报，不到发射这一步。

### §8.3 `不打包=真` 的依赖

其资源不进池（W8 既有语义：`packaged=false` 的库不打包资源）。
若其清单声明了 icon，合并时**不采纳**（与“资源不进池”一致；采纳了也查不到 ID，
按 §8.2 报错，不如在合并时直接跳过并记 `--verbose` 一行）。

---

## §9 验证（V-I-1–V-I-5）

### §9.1 主机检查

**V-I-1 引用与包结构（主机，必过）**

- `aapt2 dump xmltree <apk> --file AndroidManifest.xml`：
  `android:icon(0x01010002)=@0x7f010000`（ID 以池算出为准，无 AAR 工程里为 `0x7f010000`），
  **无** `(Raw: "@mipmap/...")` 后缀（有 Raw 即仍是字符串，不过）。
- `unzip -l <apk>`：`res/mipmap-mdpi/ic_launcher.png`、`res/mipmap-hdpi/ic_launcher.png`、
  `res/mipmap-xhdpi/ic_launcher.png`、`res/mipmap-xxhdpi/ic_launcher.png`、
  `res/mipmap-xxxhdpi/ic_launcher.png`（5 个）+ `resources.arsc`（1 个）；
  `res/` 总数不再是 0。
- `tiecc verify-apk` PASS（含新图标检查项，编号按实施时 verify-apk 现状顺延：
  V-S8/V-S9 已占资源检查，见 `resource_pool.h` 头注释“供 verify-apk V-S9 复用”；
  新检查项不得复用已有编号）；
- `apksigner verify` v2/v3 均为 true；构建确定性：同输入重打逐字节同 SHA。

**V-I-2 负对照（主机，必过）**

- 旧包（main `6c35370` 打的 bridge2/webview 包）：aapt2 仍显示字符串 + `res/` 为 0，
  新检查对旧包**失败**（检查本身须对旧形态敏感，不是恒通过）。
- 探针：临时删默认图生成（或把池的 mipmap 行去掉）→ 构建期报错，不出包
  （fail-closed 的证据；探针做完即撤，不留分支）。

### §9.2 真机检查

**V-I-3 默认图标（真机，两载体）**

- 各装原生与安卓窗口包一次，启动器见深红圆角方块 + 白色 “TD” 图标（截图为准，
  不是 log 行）；点图标能启动（与旧行为一致）；`--release` 正式包同样有图标
  （debug/release 走同一清单路径，须各验一次）。
- 判据：截图里启动器图标可见且图案与 §4.1 一致；`adb shell dumpsys package <包名>` 的
  `applicationInfo.icon` 非 0（辅助证据，截图为主）。

**V-I-4 自定义图标（真机 + 主机）**

- 主机：`tiedirect.proj [android] icon = <一张 192x192 测试 PNG>`，重打，
  aapt2 仍为 `@0x7f……` 引用，arsc 仍在；换一张图重打，包 SHA 变、图标像素变
  （解包 `res/mipmap-xxxhdpi/ic_launcher.png` 与母版逐像素比对，下采样可预期）。
- 真机：卸载重装后启动器见新图（**须卸载重装，不要覆盖安装**——启动器缓存旧图标，
  覆盖安装可能仍显示旧图；此条写进测试说明）。
- 主机负对照：`icon` 指不存在的路径 / 非 PNG / 非正方形 / 边长 <192 → 构建期报错，
  不出包（四种各一例）。

**V-I-5 回归（主机 + 真机）**

- 主机：全量套件通过；e2e 11 演示构建通过；webview-demo 的 aapt2 dump 除 icon 行外
  与合入前逐项一致（合并接通无其它清单变化，见 §1.3）。
- 真机：任一已验证过的演示（如 bridge2-demo）重打后 V-E8–V-E14 关键行不变
  （图标改动不碰运行时，回归只须抽查一轮，不重跑全部真机项）。

---

## §10 工作分解与合入顺序

### §10.1 分解（I-0–I-7，逐项单独提交）

| # | 事项 | 内容 | 依赖 |
|---|---|---|---|
| I-0 | 探针与基线 | aapt2 dump 现状 + Aster 对照包 + 框架 ID 表（本稿 §0.3/§1.7/附录 A 已做，实施时复核一遍） | — |
| I-1 | 池扩展 | mipmap 进白名单 + app 资源入口 + 1:1 检查覆盖 mipmap + 测试（`test_resources.cpp` 的 mipmap 跳过断言改为正向） | — |
| I-2 | 默认图生成器 | PNG 编码器（fixed-Huffman + Adler-32 + CRC32）+ TD 图案绘制 + 五密度；自验：Python zlib 解码逐像素比对 | I-1（ID 由池出，生成器只管像素） |
| I-3 | ARSC writer + 打包 | 最小 writer（1 package / 1 type / 5 entries）+ 自读校验 + ZIP 顺序加 arsc 档 + STORED 口径 | I-1 |
| I-4 | 引用发射 | `decl.icon` 解析 + 池查 ID + 框架表 + fail-closed + manifest 测试同步（`manifest-basic.txt` golden 的 icon 行由字符串改为引用；`test_manifest.cpp:903-921` 的往返断言同步） | I-1 |
| I-5 | 项目配置与自定义图 | proj `[android] icon` 键（`options.cpp` + `ProjectConfig`）+ 母版读入/校验/双线性下采样 + 四种非法输入报错 | I-1、I-2 |
| I-6 | AAR 合并接线 + 文档 | `merge_aar_manifests` 接入 runPipeline + 测试说明（V-I-1–V-I-5）+ DEVIATIONS 登记 D-INT-121 | I-4 |
| I-7 | 全量 + 打包 + 真机验证 | 全量套件、两载体包、V-I-1–V-I-5 真机轮；合入与推送须用户点头 | I-0–I-6 |

### §10.2 与其它线的关系与合入顺序

- **D-INT-120（V-E8 失败腿）**：无代码冲突。D-INT-120 的修法面是运行时桥事件 3 完成路径
  （`td_event_fire` / 桥等待者完成）；本稿的改动面是清单生成、axml、资源池、打包、驱动、
  proj 解析。无重叠文件。两者可并行设计与实施，合入顺序互不阻塞。
- **标准库迁移**：无依赖。本稿不碰 `.t` 标准库、不碰 D8 打包步（第三方 classes.jar 转 dex 是
  迁移设计里的事项，与 arsc 无关）；迁移的 AAR 资源将来进池时复用本稿的 mipmap 白名单与
  app 资源入口，是顺带收益，不是依赖。
- **面板圆角分支**（`stage4-dbg-panel-rounded`）：无代码冲突（面板改 `carrier_templates.cpp`，
  本稿不碰）。合入顺序建议：`stage4-batch2` → `stage4-bridge-batch2`（rebase 或先合入 batch2，
  用户已定序）→ **本分支**。本分支基底 main `6c35370`；若前两者先合入，main 前进，本分支须
  rebase 并重跑全量（manifest golden 与 e2e pin 按合并后 diff 重算，与面板分支同款注意事项）。
- **本分支不依赖 batch2/bridge2**：基底 main 已含 D-INT-118 之前的全部内容；icon 改动不读
  `td_event_has_handler`，不读桥第二批的任何符号。合入时若 main 已含 batch2/bridge2，
  只是 rebase，不改设计。

---

## §11 不做 / 待定事项

- **自适应图标不做**：`mipmap-anydpi-v26/ic_launcher.xml` + 前景/背景层（另立项）。
  本轮 legacy PNG 在 Android 16 启动器上照常显示（系统加罩），只是没有自定义前景/背景层。
- **`android:roundIcon` 不做**：不设该属性，系统由 icon 派生圆形图标。
- **SVG/矢量图标不做**：无矢量光栅器；自定义图标只收 PNG。
- **源码注解不做**：不补 `@安卓资源.图标` 或任何 mipmap 注解（归属已定为项目配置，§7.1）。
- **R 类字段不做**：默认图标不生成 `R$ mipmap` 类字段（应用代码今天无 `R.mipmap.…` 引用需求；
  若将来要 `R.<类型>.<名>` 访问 app 图标，另立项）。
- **app theme（`@style/…`）不做**：仍以字符串写出（D-INT-88 只修了框架 theme）；
  须另立资源表设计，与本稿的 arsc 是同一张“应用资源表”主题，但本轮只做 mipmap，不顺带做 style。
- **`@0x……` 旧 ID 的还原细节待实施定**：AAR 清单里的引用旧 ID 须靠该库 R.txt 反向查
  (type, name)（§3.2）；若实施时发现 R.txt 里无该旧 ID 行（例如 AAR 的 R.txt 被裁剪），
  则该形态报“无法还原”错，不猜。
- **PNG 压缩细节待实施定**：fixed-Huffman 是推荐，filter 策略（None vs Sub）与
  alpha 预乘（§7.2）按实施时核对结果写进提交，不在本稿定死。
- **.so 的 ELF 侧 p_align 0x4000 待 L-7 合入**：ZIP 侧 16K 对齐已做
  （D-INT-122，§5.3 附注）；真 16K 页同余还需链接器产 .so 的 p_align
  为 0x4000，属 L-7（self-linker 分支已完成并核实，LOAD 全部 16KB
  对齐，待合入；本分支 NDK 产物仍为 0x1000）。
- **清单串池属性名在前 + 资源映射短映射（D-INT-122 第 3 项）**：
  串池把有框架资源 ID 的串（属性名）排在前面，其余串仍按 UTF-16
  码点序排在后面；资源映射只覆盖池首的属性名，与 aapt2/Aster
  同构。TypeSpec flags、lastPublicType/Key、类型池 UTF-16 三项不
  动（已由真 aapt2 对照证伪）。

---

## 附录 A 证据清单（命令与关键输出）

| # | 证据 | 命令 / 位置 | 关键输出 |
|---|---|---|---|
| A1 | bridge2 包 icon 是字符串 | `aapt2 dump xmltree bridge2-demo-native-a414b74c.apk --file AndroidManifest.xml` | `android:icon="…" (Raw: "@mipmap/ic_launcher")`；同处 theme `@0x01030007` |
| A2 | bridge2 包 res/ 为 0 | `unzip -l bridge2-demo-native-a414b74c.apk \| grep -c res/` | `0` |
| A3 | 目标态对照包 | `aapt2 dump xmltree icon_text_demo.apk --file AndroidManifest.xml` + `unzip -l` | `icon=@0x7f010000`；`res/drawable-nodpi/ic_launcher.png` 192x192 9,512B Stored；`resources.arsc` 876B Stored |
| A4 | 框架图标 ID | `javap -constants -classpath android.jar android.R\$mipmap` / `android.R\$drawable` | `sym_def_app_icon = 0x010D0000`（mipmap）、`0x01080093`（drawable） |
| A5 | icon 发射是字符串 | `src/manifest/manifest_gen.cpp:946-948` | `AxmlAttribute::String(…, "icon", …)` |
| A6 | theme 已修成引用 | `src/manifest/manifest_gen.cpp:949-968`、`src/manifest/axml.h:38-56` | `AxmlAttribute::Reference`，TYPE_REFERENCE |
| A7 | 合并零调用点 | `grep -rn "merge_aar_manifests(" src/ --include="*.cpp"` | 只剩定义本身（`manifest_check.cpp:327`）；`driver.cpp:722` 注 DEP-1 deferred |
| A8 | 唯一 AAR 消费者与夹具 | `examples/webview-demo/src/main.t:60`；`demo-res.aar` 内清单 | `@外部依赖库("../deps/demo-res.aar")`；夹具清单仅 `<manifest package="com.example.test" />` |
| A9 | mipmap 不在白名单 | `src/binding/resource_pool.h:12` 头注释；`resource_pool.cpp:289`；`tests/binding/test_resources.cpp:205-214` | 16 种无 mipmap；行被跳过，`Find` 为 null |
| A10 | 无 arsc 写出点 | `grep -rn arsc src/` | 无写出点；`packaging.cpp:79-131` 只有 res/ 条目 |
| A11 | 应用无图标输入口 | `src/cli/driver.h:90-105`；`src/cli/options.cpp:110-159`；`manifest_gen.cpp:1091-1092` | ProjectConfig 无 icon；proj 无 icon 键；`@附加清单` 只作子元素 |
| A12 | 结绳对照 | `tiecode-compiler-public/docs/平台集成编译器.md:137`；`headers/tiec/c_api.h:135`；`docs/结绳语法.md:158、1129-1135、1162-1178、167-172` | `appIcon: "/res/icon.png"`（配置层）；无 mipmap 注解；`@安卓资源[.图片/.动画/.布局/.XML]` |
| A13 | CRC32 已有、PNG 编码器无 | `src/packaging/hash_util.h:14-15`；全仓 grep PNG | `Crc32Ieee` 在用；无 PNG 写出点 |
| A14 | 既有 icon 测试 | `tests/manifest/test_manifest.cpp:616、706-757、861-921`；`tests/manifest/expected/manifest-basic.txt:5` | golden 里 icon 仍是字符串 `@mipmap/ic_launcher`；合并单测只测函数本身 |

---

## 附录 B 与假设不符的点（派单时假设 vs 实测）

1. **“AAR 合并来的 decl.icon”今天不存在**：派单背景写“AAR 合并来的 decl.icon 与默认值的处理”，
   仿佛合并已在跑。实测 `merge_aar_manifests` 全仓零调用点（DEP-1 deferred），
   `decl.icon` 今天永远是空 → 永远走默认字符串。AAR 图标路径须先接线才存在，见 §8。
2. **“DEVIATIONS 里 D-INT-88 条目”不存在**：`src/sema/DEVIATIONS.md` grep `D-INT-88` 无命中。
   D-INT-88 的记录在 STAGE3-REPORT.md、代码注释与 stage3 设计表里。本稿登记须新建 D-INT-121 条目。
3. **“结绳有 mipmap 注解可仿”不成立**：结绳无任何 mipmap 注解；启动图标走编译器配置
   `appConfig.appIcon`。本稿据此把图标归属定为项目配置，不补源码注解。
4. **“只改清单发射就能修”不成立**：包里无 res/、无 arsc，单改引用发射只会得到悬空引用。
   本稿三件套（引用 + res/ + arsc）同轮做，见 §0.2。
5. **`@附加清单` 写不了 icon**：派单未提及，但核对发现 application 挂载节点只作子元素追加
   （`manifest_gen.cpp:1091-1092`），故 `@附加清单` 不能作为图标输入口。优先级表（§7.4）据此不含它。
6. **默认串 `@mipmap/ic_launcher` 的名字不用改**：本稿保留该名字，只改它的发射形态与背后的资源；
   改名（如改 drawable-nodpi）反而扩大改动面，见 S4-I-3。
