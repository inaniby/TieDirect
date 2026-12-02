# TieDirect 第 3 阶段 W0 门禁探针报告

- 日期：2026-12-02
- 工作目录：`~/workspace/projects/TieDirect`，分支 `stage3-code-dex-resources`，基底 commit `3803eab`
- 依据：`stage3/STAGE3-DESIGN.md` §9 W0 行 + §3.1 + §3.7 + §6.1；`stage0-probes/STAGE0-PROBE-REPORT.md`；`stage3/DECISIONS.md` P3-2/P3-3/P3-4
- 合规：安卓基本库是 GPLv3，只统计形态；本报告及全部探针输出未贴任何 `.t` 源码行，引用只写文件名 + 行号 + 形态分类
- 状态：**W0 通过**（四项探针全部完成；aapt2 可用、分布统计支持 P3-3 (b) / P3-4 (a) 的方向、P3-2 (a) 可执行、生命周期清单齐全）

## 结论先行（四句话 + 两项提请确认）

1. **aapt2 可用且输出确定**：`aapt2 2.19-10229193`，`compile` 与 `link` 各一例均 exit 0，同一输入跑两次 SHA-256 完全相同。P3-1 (a) 的工具链前提成立（只探针、不接线）。
2. **匿名类 90 处（非 99）、try-catch 277 处（非 270）**：第 0 段的匿名类正则有误报缺陷（见 §2.1），9 处 `new File(...)` 构造后跟循环体被误判为匿名类；修正后总数仍 3,005，方案 B 覆盖率仍 70.4%。监听器形态（广义）占 87/90 处（96.7%）；按 P3-3 (b) 字面定义（单方法接口）覆盖 71/90 处（78.9%），另 17 处是多方法监听器接口，3 处是非监听器自定义子类。
3. **finally 极少**：9/277 处（3.2%），不是多数。P3-4 (a) 仍定稿，但理由须订正：不是“占多数故唯一合理”，而是“DEX catch-all 零成本 + 避免 9 处重写”。
4. **49 处不平衡块复核通过**：48 处在同一文件内成对（16 对 try/catch + 3 对 lambda + 4 对匿名类 + 1 对 synchronized），仅 1 处开片段在文件内无闭合；P3-2 (a)（整块报 TD-F-504）可执行，且该 1 处证明跨块缝合在文件内也配不齐。

**提请用户确认（不阻塞 W1 开工；影响 §3.6 与 TD-F-507 的最终口径，须在 W3 前定）：**

- **C-1：P3-3 (b) 的“监听器形态”是否含多方法监听器接口。**设计 §3.6 与 DECISIONS 的字面定义是“单方法接口”，多方法匿名类报 TD-F-507；但实测 17 处（18.9%）是 TextWatcher、X509TrustManager 这类多方法监听器接口，其降法与单方法监听器同形（合成内部类 + 覆写方法），区分单/多方法没有实现收益。推荐：(b) 的“监听器形态”明确为“回调接口/回调抽象类的匿名实现（含多方法监听器接口）”，则 (b) 覆盖 87/90 处；若用户坚持字面单方法定义，则 17 处按 TD-F-507 处理，(b) 覆盖 71/90 处。
- **C-2：lambda 文案对齐。**DECISIONS P3-3 (b) 写“单表达式 lambda”，设计 §3.6 写“单表达式或单块 lambda”；实测 5 处 lambda-only 中 4 处含块体 lambda（另有 3 处块体 lambda 在匿名类体内）。推荐按 §3.6（单表达式或单块）定稿，否则 4 处 lambda-only 须报 TD-F-507。

**设计稿前提订正（数字为准，W13/设计组同步）：**第 0 段分布表 99/270 订正为 90/277（§2.1 的正则缺陷）；DECISIONS P3-3 “若分布证明全是监听器形态则 (b) 即全覆盖”的前提不成立——广义监听器形态占 96.7%，但字面单方法定义只覆盖 78.9%（见 C-1）；DECISIONS P3-4 “若 finally 占多数，(a) 是唯一合理选项”的条件未触发（finally 仅 3.2%）。

---

## §1 aapt2 可调用性：通过

探针输入（`/tmp/w0-aapt2/src/`，最小输入）：`res/values/strings.xml`（单个字符串资源 `app_name`）与最小 `AndroidManifest.xml`（单 Activity，含 MAIN/LAUNCHER intent-filter）；link 时 `-I` 接 `~/workspace/aster-tiecode-plugin/tools/android.jar`（API 35）。

| 检查项 | 结果 |
|---|---|
| 二进制 | `~/workspace/aster-tiecode-plugin/tools/android-14/aapt2`，ELF 64-bit x86-64 |
| `aapt2 version` | `Android Asset Packaging Tool (aapt) 2.19-10229193`，exit 0 |
| `aapt2 compile`（strings.xml → strings.zip） | exit 0，无 stderr 输出；产物 370 字节 |
| `aapt2 link`（→ app.apk） | exit 0，无 stderr 输出；产物 1,375 字节，内含 `AndroidManifest.xml` + `resources.arsc` |
| 确定性（同一输入跑两次） | compile 产物 SHA-256 两次相同：`92d2ea4270464721fd7b0d224cbca2ae11218b52393fd81fe841bd35ffa7ad16`；link 产物 SHA-256 两次相同：`99de922b92ea9d0fe7969c24e986b2595e4d20cfe52d06d0d425e58a57ce53f3` |

结论：aapt2 在本机构建链上可调用、输出确定。P3-1 (a)（以后做资源编译时调 aapt2 子进程）的工具链前提成立。本探针只探针、不接线；未验证除最小字符串资源外的资源形态（布局 XML、PNG 等不在本探针范围内）。

---

## §2 匿名类与 try-catch 形态分布：P3-3 / P3-4 的定稿依据

### 2.1 方法：先复现第 0 段，再修正匿名类检测器

1. **复现**：重跑 `stage0-probes/code-shape/count_code_shapes.py`（输出到 `/tmp/w0-repro/`），汇总、逐处明细、6 条 warnings 与已提交的 `code-shape-counts.json` **逐字节相等**：总数 3,005（块式 1,014 / 行内语句 1,970 / 行内表达式 21），七类分布与第 0 段报告一致。
2. **发现第 0 段 ANON_RE 的误报缺陷**：第 0 段判定匿名类的正则为 `new <类型> \([^;{}]*\) \{`，其中 `[^;{}]*` 可含圆括号，引擎会贪婪跨过 `).方法(...)` 链、取最后一个 `)` 再匹配其后的 `{`。于是 `new File(...)` 构造后跟 for 循环体（`for (... : new File(...).listFiles()) {`）被误判为匿名类；同理适用于任何 `new X(...)` 后经方法链紧跟 `{` 的写法（if 条件、for 循环头等）。本探针的修正检测器：从 `new <类型>(` 起按圆括号深度找配对 `)`，其后（跳空白）紧跟 `{` 才算匿名类；其余判定（strip_java、分类优先级、局部变量/方法声明正则）与第 0 段完全一致。
3. **修正后全量重分类**（只换匿名类判定，其余不动）：9 处改变分类，**总数仍 3,005**：

| 类 | 第 0 段 | 修正后 | 变化 |
|---|---:|---:|---|
| 单表达式调用 | 2,115 | 2,115 | 0 |
| 含 try-catch | 270 | **277** | +7 |
| 含局部变量 | 234 | **236** | +2 |
| 多语句 | 237 | 237 | 0 |
| 含匿名类 | 99 | **90** | −9 |
| 生命周期覆写 | 32 | 32 | 0 |
| 其他 | 18 | 18 | 0 |

改变的 9 处（文件 + 行号）：`工具类/结绳_文件操作.t:461、574、587、600、646`，`数据存储/结绳_Properties.t:167、183、217、234`。其中 7 处改归含 try-catch、2 处（574、587）改归含局部变量。方案 B 覆盖率不受影响（仍 70.4%，2,115/3,005；9 处均不在单表达式调用类内）。第 0 段 §3.1 的“方案 A 覆盖九成上限约 87.7%”算式订正为 87.8%（100% − 9.2% − 3.0%），结论不变。

### 2.2 匿名类细分（修正后：90 处，123 个实例）

90 处 = 85 处含匿名类 + 5 处仅 lambda；123 个匿名类实例分布在 85 处内（单处最多 12 个实例：`组件/安卓_悬浮窗.t:344`）。实例类型共 62 种；Top 类型：`Runnable` 31 个、`DialogInterface.OnClickListener` 17 个、含 `OnClickListener` 的类型合计 20 个。

**（a）单方法 vs 多方法：**

| 形态 | 实例数 | 占比 |
|---|---:|---:|
| 单方法（1 个覆写方法） | 100 | 81.3% |
| 多方法（≥2 个覆写方法） | 23 | 18.7% |
| 其中：多方法监听器接口 | 20 | 16.3% |
| 其中：非监听器自定义子类 | 3 | 2.4% |
| 零方法实例 | 0 | —（修正后无；第 0 段正则下的 9 处零方法实例全是 §2.1 的误报） |

方法数分布：1 方法 100、2 方法 5、3 方法 7、4 方法 8、5 方法 1、6 方法 1、7 方法 1。

多方法监听器接口 20 个实例（17 处）：`TextWatcher` 2、`X509TrustManager` 2、`SensorEventListener`、`LocationListener`、`OnItemSelectedListener`、`AnimatorListener`、`AnimationListener`、`SimpleOnGestureListener`、`SimpleDrawerListener`、`PageView.OnPageChangeListener`、`ScaleGestureDetector.OnScaleGestureListener`、`CountDownTimer`、`ItemClickListener`、`GestureDetector.OnGestureListener`、`#cls<_悬浮窗_权限申请窗口>.FPListener` 2、`ActivityLifecycleCallbacks`、`SeekBar.OnSeekBarChangeListener`。以上全是框架回调接口/回调抽象类。

非监听器例外 3 个实例（3 处）：`组件/安卓_画板.t:8`（匿名 `View` 子类，覆写 onMeasure/onLayout/onSizeChanged/onDraw）、`AndroidX/高级列表框.t:96`（匿名 `LinearSmoothScroller` 子类，覆写 4 个滚动方法）、`组件/安卓_悬浮窗.t:344`（匿名 `ActionMode` 子类，实现 5 个方法；同处另有 11 个监听器实例）。这 3 处是 (b) 下的 TD-F-507 例外（自定义视图/滚动行为/动作模式实现，非回调注册）。

**处数口径（P3-3 定稿用）：**含非监听器实例的处共 3 处（3.3%）；含多方法监听器实例的处共 17 处（18.9%），其中 1 处（悬浮窗.t:344）与非监听器例外重叠。于是：广义监听器形态（单方法 + 多方法监听器）覆盖 **87/90 处（96.7%）**；按 (b) 字面定义（单方法接口）覆盖 **71/90 处（78.9%）**，19 处（21.1%）须报 TD-F-507。

**（b）lambda：**仅 lambda 的 5 处（`Java/JVM_基本类型.t:307、761、776、791`，`环境/安卓_基本类型.t:458`）；全库 `->` 共 9 命中：单表达式体 2、块体 7（其中 3 处在匿名类体内：悬浮窗.t:344）。5 处 lambda-only 中 4 处含块体 lambda（761、776、791、458；776 含 1 个表达式体 + 1 个块体）。无 lambda 链、无返回 lambda 的形态。

**（c）捕获变量（按 123 个匿名类体计）：**

| 捕获形态 | 体数 | 占比 |
|---|---:|---:|
| 只读捕获（引用外围局部变量/#引用点，不赋值） | 102 | 82.9% |
| 无捕获 | 21 | 17.1% |
| 写回（给捕获的局部变量赋值） | **0** | 0% |

其中 101/123 个匿名类体引用 #引用点（#名是主导的捕获形态）。写回 0 处：Java 的 effectively-final 规则在全库成立；§3.6 “写回不支持（报 TD-F-507）”无反例。注：第 0 段正则下的 2 处“写回”是误报——赋值发生在 for 循环体内，不在匿名类体内。

**（d）嵌套层数：**仅 2 个实例含内层匿名类（`工具类/安卓_网络相关.t:1228、1270`，均为 Runnable 内嵌 Runnable），内层不再嵌套，最大深度 2 层，在 §3.6 “只许一层”之内。

**（e）未闭合的匿名类片段：**9 个实例未闭合（体花括号在块内无配对 `}`）：`AndroidX/高级列表框.t:503、527`（OnClick/OnLongClick 各 1）、`Java/JVM_多线程.t:17、69`、`工具类/安卓_网络相关.t:875、924`、`工具类/结绳_快捷嵌入式代码.t:159、187、193`（均为 run 方法）。全部是单方法监听器形态，但因是片段，归 P3-2 (a) 管（整块报 TD-F-504），与 (b) 的接受范围无关。

### 2.3 try-catch 细分（修正后：277 处，318 个 catch 子句）

| 指标 | 数字 |
|---|---:|
| 含 `finally` | **9 处（3.2%）** |
| catch 块数分布 | 0 块 20 处、1 块 223 处、2 块 11 处、3 块 19 处、4 块 4 处 |
| 多 catch（`catch (A \| B e)`） | 0 处 |
| try-with-resources（`try (...)`） | **4 处**，全在 `数据存储/结绳_Properties.t:167、183、217、234`（即 §2.1 改分类的 4 处） |
| try+catch 齐全 | 239 处 |
| 仅 try 无 catch（开片段） | 19 处 |
| 仅 catch 无 try（闭片段） | 18 处 |
| 仅 finally（无 try/catch） | 1 处（`工具类/结绳_快捷嵌入式代码.t:147`，行内） |
| catch 异常类型 Top | `Exception` 157、`IllegalArgumentException` 27、`IOException` 19、`NullPointerException` 18、`IllegalAccessException` 18、`java.io.IOException` 15、`JSONException` 8 |

finally 9 处（文件 + 行号）：`工具类/安卓_存储卡操作.t:112`、`工具类/安卓_网络相关.t:971`、`工具类/结绳_快捷嵌入式代码.t:147`、`工具类/结绳_文件操作.t:14、51、122、885`、`环境/安卓_窗口.t:460`、`组件/安卓_画板.t:77`。其中 8 处是 try+catch+finally 齐全的完整块（try 出现 1–6 次、catch 2–4 个），1 处是仅 finally 的行内片段。

### 2.4 P3-3 / P3-4 定稿结论

**P3-3 (b) 定稿：只接受监听器形态。**定稿口径（数字为准）：

- 接受：单方法回调匿名类（100 个实例，全部形态：Runnable/各类 *Listener/Handler/Thread/TimerTask/Comparator/函数式接口等）与单表达式或单块 lambda（9 处 `->` 命中）；捕获只读或无捕获（123 体全数满足），嵌套至多一层（实测最大 2 层）。
- 按 (b) 字面定义（单方法接口）报 TD-F-507：19 处——17 处多方法监听器接口 + 3 处非监听器自定义子类（1 处重叠）。若用户确认 C-1（多方法监听器纳入 (b)），则 TD-F-507 例外只剩 3 处。
- 例外形态清单：① 多方法监听器接口 20 实例/17 处（见 §2.2(a) 全表）；② 自定义 `View` 子类 1 处、自定义 `LinearSmoothScroller` 子类 1 处、自定义 `ActionMode` 实现 1 处。
- 9 个未闭合匿名类实例不进 (b) 的讨论范围（P3-2 (a) 已判 TD-F-504）。

**P3-4 (a) 定稿：finally 接受。**finally 仅 9/277 处（3.2%），**不是多数**，故 DECISIONS 中“若 finally 占多数，(a) 是唯一合理选项”的条件未触发；但 (a) 仍是定稿选项，理由订正为：DEX catch-all handler 天然表达 finally、实现零附加成本，且接受 finally 可避免 9 处重写；选 (b)（拒绝 finally）只省 9 处重写代价、换不来任何实现简化。另：4 处 try-with-resources 不在 A 子集内（设计 §3.2 未列），仍报 TD-F-504（或由 W1 另行决定是否接，4 处量小）。

---

## §3 49 处跨语句片段复核：P3-2 (a) 可执行

复核方法：对 1,014 个块式 @code 逐块算花括号余额（strip_java 后 `{` 数 − `}` 数），与第 0 段一致：**49 处不平衡，多开 25 处、多闭 24 处**；余额直方图：−3:1、−2:3、−1:20、0:965、+1:20、+2:4、+3:1。

### 3.1 49 处的成因分解（恰好分完，无剩余）

| 成因 | 处数 | 形态 |
|---|---|---|
| try/catch 对被拆进不同方法 | 32（16 对） | 开 `try {` 块 + 闭 `} catch … { … }` 块；16 对全在 `Java/JVM_反射.t:1427–1668` 区间内成对出现 |
| lambda 开闭被拆进不同方法 | 6（3 对） | `Java/JVM_基本类型.t:761/769、776/783、791/799`（开块含 `->`，闭块仅 `});`） |
| 匿名类开闭被拆进不同方法 | 9（4 对 + 1 处未配对） | `AndroidX/高级列表框.t:503/538`（±3）、`Java/JVM_多线程.t:17/30、69/82`、`工具类/安卓_网络相关.t:924/945`；未配对 1 处见 §3.2 |
| synchronized 开闭被拆 | 2（1 对） | `Java/JVM_多线程.t:116/124` |
| **合计** | **49** | |

第 0 段报告的“try/catch 对、lambda 开闭被拆进不同方法仍是主因”确认成立：try/catch 对 32 处（65.3%）+ lambda 开闭 6 处（12.2%）合计 38/49 处（77.6%）；其余 11 处是匿名类开闭（9 处）与 synchronized 开闭（2 处），同属“跨结绳语句的 Java 片段”同一性质，无 P3-2 (a) 无法覆盖的新形态。

### 3.2 配对核查：48/49 处文件内成对，1 处文件内无闭合

- 按文件顺序做余额栈配对（开片段压栈、闭片段抵消）：49 块内 48 处配成 24 对，仅 1 处开片段未配对：`工具类/安卓_网络相关.t:875`（余额 +2，Runnable 匿名类开片段）。
- 全文件累计余额验证：75 个含 @code 的文件（79 个 .t 文件中 75 个有 @code）里 73 个文件全部 @code 处余额归零；仅 2 个文件残留 +2：`工具类/安卓_网络相关.t` 与 `工具类/结绳_快捷嵌入式代码.t`。两文件块外含花括号的行数为 0（即闭合不存在于任何 @code 之外），故残留的开片段是：网络相关.t:875（块式，+2）与快捷嵌入式代码.t:187（行内，+2），均为 Runnable 匿名类开片段，其闭合在文件内任何 @code 处都不存在。
- 结论：**P3-2 (a)（要求配对闭合、不平衡块整块报 TD-F-504）可执行**——49 处全部适用同一口径，无须逐形态特判；且上述 2 处残留证明即使做跨块缝合（P3-2 (b)/(c)），在文件内也配不齐这两处，缝合不能全覆盖 49 处。缝合的不可行性是 (a) 的额外支持，不是 (a) 的反例。

---

## §4 生命周期方法清单核实：13 个全在，签名见表

核实方法：`javap -classpath ~/workspace/aster-tiecode-plugin/tools/android.jar android.app.Activity`（javap 21.0.13.1）。该 android.jar 经 `android.os.Build$VERSION_CODES` 核实为 **API 35**（含 `VANILLA_ICE_CREAM`，不含 `BAKLAVA`），与第 2 阶段钉住的 API 35 一致。

设计 §3.7 清单的 13 个方法在 `Activity` 方法表内**全部存在，无缺失**；设计 §3.7 只列方法名、未写签名，故无“签名不符”项，签名以实测为准（供 W3 签名匹配用）：

| 方法 | 实测签名（Activity 内声明） |
|---|---|
| onCreate | `protected void onCreate(android.os.Bundle)`；另有重载 `public void onCreate(Bundle, android.os.PersistableBundle)` |
| onStart | `protected void onStart()` |
| onResume | `protected void onResume()` |
| onPause | `protected void onPause()` |
| onStop | `protected void onStop()` |
| onDestroy | `protected void onDestroy()` |
| onRestart | `protected void onRestart()` |
| onSaveInstanceState | `protected void onSaveInstanceState(android.os.Bundle)`；另有重载 `public void onSaveInstanceState(Bundle, android.os.PersistableBundle)` |
| onRestoreInstanceState | `protected void onRestoreInstanceState(android.os.Bundle)`；另有重载 `public void onRestoreInstanceState(Bundle, android.os.PersistableBundle)` |
| onNewIntent | `protected void onNewIntent(android.content.Intent)`；另有重载 `public void onNewIntent(Intent, android.app.ComponentCaller)` |
| onConfigurationChanged | `public void onConfigurationChanged(android.content.res.Configuration)` |
| onLowMemory | `public void onLowMemory()` |
| onBackPressed | `public void onBackPressed()`（本桩 android.jar 内无 Deprecated 标注；桩 jar 的标注不具权威性，W3 不依赖此项） |

**W3 注意（签名匹配须以 1 参形态为准）：**4 个方法有 2 参重载（onCreate、onSaveInstanceState、onRestoreInstanceState 带 `PersistableBundle`；onNewIntent 带 `ComponentCaller`）。@code 覆写只接受上表左列的 1 参/0 参形态；写 2 参形态即签名不一致，报 TD-F-508。`onBackPressed` 无参、`onLowMemory` 无参、`onConfigurationChanged` 1 参（`Configuration`）、其余 6 个生命周期方法无参或 1 参 `Bundle`/`Intent`，与 Android 常规形态一致。

**清单外、Activity 内存在的邻近方法（不在 §3.7 清单内，供 W3/设计组判断是否以后扩范围；不算清单缺失）：**`onPostCreate(Bundle)`、`onPostResume()`（真生命周期钩子，最先的扩范围候选）；`onActivityResult(int, int, Intent)`、`onRequestPermissionsResult(int, String[], int[])`（第 2 段载体已接，不在 §3.7 清单内是合理的）；`onTrimMemory(int)`（ComponentCallbacks2）；`onUserLeaveHint()`、`onWindowFocusChanged(boolean)`、`onContentChanged()`；按键/触摸回调 `onKeyDown/onKeyUp/onTouchEvent` 等（属 §7.1 输入泵范围，不属生命周期覆写）；菜单类 `onCreateOptionsMenu/onOptionsItemSelected` 等。清单作为“第 3 段接受的覆写范围”是完整的。

---

## §5 对设计稿的订正与待确认清单（汇总）

| # | 项 | 内容 |
|---|---|---|
| D-1 | 分布数字订正 | 设计 §3.1 分布表：含匿名类 99 → **90**，含 try-catch 270 → **277**，含局部变量 234 → **236**；总数 3,005 与方案 B 覆盖率 70.4% 不变 |
| D-2 | 第 0 段正则缺陷 | ANON_RE `[^;{}]*` 可跨圆括号，误判 `new X(...)` 后经方法链紧跟 `{` 的写法；修正方法见 §2.1（括号配对判定）。第 0 段报告的 99/270 数字以此为准订正 |
| D-3 | P3-3 (b) 前提订正 | “(b) 即全覆盖”的前提不成立：广义监听器形态 87/90（96.7%），字面单方法定义 71/90（78.9%）；见提请确认 C-1 |
| D-4 | P3-4 (a) 理由订正 | finally 9/277（3.2%），“占多数故唯一合理”的条件未触发；(a) 定稿理由改为零成本 + 避免 9 处重写 |
| D-5 | try-with-resources | 4 处（Properties.t:167、183、217、234）不在 A 子集内，仍报 TD-F-504（或 W1 另行决定是否接） |
| D-6 | lambda 文案差 | DECISIONS “单表达式 lambda” vs 设计 §3.6 “单表达式或单块 lambda”；实测 4 处 lambda-only 含块体；见提请确认 C-2 |
| D-7 | 生命周期签名 | §3.7 清单 13 个全在；W3 签名匹配以 1 参形态为准（4 个方法有 2 参重载，见 §4） |

## 复现方法

- 第 0 段计数复现：`python3 stage0-probes/code-shape/count_code_shapes.py --out /tmp/w0-repro`（汇总与已提交 JSON 逐字节一致）。
- 修正版匿名类检测（§2.1）：`new <类型>(` 起按圆括号深度找配对 `)`，其后跳空白紧跟 `{` 才算匿名类；分类其余规则与第 0 段相同。探针脚本在 `/tmp/w0-repro/`（`w0_deep.py`、`w0_dig.py`、`w0_correct.py`，未入仓；本报告 §2.1 已写清算法，可重写复现）。
- aapt2 探针输入：`/tmp/w0-aapt2/src/`（单字符串 `strings.xml` + 最小 Manifest）。
- 生命周期核实：`javap -classpath ~/workspace/aster-tiecode-plugin/tools/android.jar android.app.Activity`（API 35）。

*— 第 3 阶段 W0 探针报告完 —*
