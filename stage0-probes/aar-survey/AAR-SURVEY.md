# TieDirect 第 0 阶段探针 P0-2：目标 AAR/JAR 核实报告

目标集：结绳公开仓库 `stdlibs/安卓基本库/依赖库/` 下全部 `.aar` / `.jar`。
只读目标包，未修改；解包全程在内存中完成（`zipfile` + `BytesIO`），磁盘无解包产物。
核查脚本：`survey_aar.py`（只用标准库 `zipfile` + `struct` 等），复现命令：
`python3 survey_aar.py`（默认目标目录与输出目录）。原始计数见 `aar-survey.json` / `aar-survey.csv`。

## 1. 总数

| 类别 | 个数 |
| --- | ---: |
| .aar | 43 |
| .jar | 5 |
| 合计 | **48** |

初步清点 48 个，复核一致：48 个（aar 43 + jar 5）。无打不开的包（errors 为空）。

## 2. 完整清单（相对路径 + 字节大小 + SHA-256）

相对路径以 `stdlibs/安卓基本库/依赖库/` 为基准。

| 相对路径 | 字节大小 | SHA-256 |
| --- | ---: | --- |
| `androidx/activity-1.2.4.aar` | 69550 | `ae8e9c7de57e387d2ad90e73f3a5a5dfd502bd4f034c1dccfdb3506d1d2df81a` |
| `androidx/annotation-1.3.0.jar` | 31705 | `97dc45afefe3a1e421da42b8b6e9f90491477c45fc6178203e3a5e8a05ee8553` |
| `androidx/annotation-experimental-1.1.0.aar` | 17209 | `0157de61a2064047896a058080f3fd67ba57ad9a94857b3f7a363660243e3f90` |
| `androidx/appcompat-1.3.1.aar` | 1084067 | `959b1daefe40d5e7eed1022f97730b22bc5fd52e6a6083eba284fa86c2971303` |
| `androidx/appcompat-resources-1.3.1.aar` | 65246 | `e3306cd3e9a19a28a5de5ec3b379580f237c4d81c15c3d795404be9291890a75` |
| `androidx/asynclayoutinflater-1.0.0.aar` | 7826 | `f7eab60c57addd94bb06275832fe7600611beaaae1a1ec597c231956faf96c8b` |
| `androidx/cardview-1.0.0.aar` | 22527 | `1193c04c22a3d6b5946dae9f4e8c59d6adde6a71b6bd5d87fb99d82dda1afec7` |
| `androidx/collection-1.1.0.jar` | 42953 | `632a0e5407461de774409352940e292a291037724207a787820c77daf7d33b72` |
| `androidx/constraintlayout-2.1.4.aar` | 476596 | `0df714c0b51e54710ebf746eb469d333176bbb3cb29f80775dc3ca4eb3162512` |
| `androidx/constraintlayout-core-1.0.4.jar` | 443912 | `3e477f4de231e58b25f5a992f3be45e97d332c34a39a9e3e7d4b78ae0ac2256f` |
| `androidx/coordinatorlayout-1.2.0.aar` | 43965 | `779408b1aa330cd4a7adf1b2e85fd289c30e7edd2e8e42847b7d06589af715fa` |
| `androidx/core-1.6.0.aar` | 927395 | `875dbec888c91b05521575fd180cc08824d2c4d12b10b0261b4f9d6825214ef1` |
| `androidx/core-common-2.1.0.jar` | 11257 | `fe1237bf029d063e7f29fe39aeaf73ef74c8b0a3658486fc29d3c54326653889` |
| `androidx/core-runtime-2.1.0.aar` | 6059 | `dd77615bd3dd275afb11b62df25bae46b10b4a117cd37943af45bdcbf8755852` |
| `androidx/cursoradapter-1.0.0.aar` | 10591 | `a81c8fe78815fa47df5b749deb52727ad11f9397da58b16017f4eb2c11e28564` |
| `androidx/customview-1.1.0.aar` | 33346 | `01f76ab043770a97b054046f9815717b82ce0355c02967d16c61981359dc189a` |
| `androidx/documentfile-1.0.1.aar` | 11278 | `9c53d24ce55e7836b44e5a85b3f6fa006fdf8742d4a1a80d8d432deea66108d1` |
| `androidx/drawerlayout-1.2.0.aar` | 34912 | `f4ba16c51d5182497fe128e298af930f0ec6bd5497c7440a4c67042d15dd7702` |
| `androidx/fragment-1.3.6.aar` | 298197 | `12f0831b4f08092d5dda272c1923c11a022ff20ceffed3e801751e21bb8d1c1e` |
| `androidx/gridlayout-1.0.0.aar` | 43271 | `a7e5dc6f39dbc3dc6ac6d57b02a9c6fd792e80f0e45ddb3bb08e8f03d23c8755` |
| `androidx/interpolator-1.0.0.aar` | 7669 | `33193135a64fe21fa2c35eec6688f1a76e512606c0fc83dc1b689e37add7732a` |
| `androidx/legacy-support-core-ui-1.0.0.aar` | 11309 | `0d1260c6e7e6a337f875df71b516931e703f716e90889817cd3a20fa5ac3d947` |
| `androidx/legacy-support-core-utils-1.0.0.aar` | 4104 | `a7edcf01d5b52b3034073027bc4775b78a4764bb6202bb91d61c829add8dd1c7` |
| `androidx/lifecycle-common-2.3.1.jar` | 23505 | `15848fb56db32f4c7cdc72b324003183d52a4884d6bf09be708ac7f587d139b5` |
| `androidx/lifecycle-livedata-2.3.1.aar` | 10654 | `b1e061139126f883d4010f23fe7ba460adea432d453c88a00b868cbf9ac037ce` |
| `androidx/lifecycle-livedata-core-2.3.1.aar` | 8868 | `e55d38c372460f0a03997ddc950c67227511340fd74f8634d99d29653cd81ab1` |
| `androidx/lifecycle-process-2.3.1.aar` | 8921 | `d6853dbd7d1e79a3e5bf55e04439084208dce38a2969e076269264ae3334c2ff` |
| `androidx/lifecycle-runtime-2.3.1.aar` | 11230 | `dd294f4a689c71ff877fd41f3b67a3a62f7760d44ce420e6130f1fc3569d8f00` |
| `androidx/lifecycle-viewmodel-2.3.1.aar` | 11144 | `b6db4c274a12ff85a4747e1e6669c7e98aefa2571ace9d1f1a6fa6be417ce838` |
| `androidx/lifecycle-viewmodel-savedstate-2.3.1.aar` | 15480 | `97137a8af6a31776a14e4866ab808c7c0a791b484bdbc788bbd83e66407564c0` |
| `androidx/loader-1.1.0.aar` | 30268 | `a83b597cd2409dc177f7f932f7c4082ef7b5508b69b6c4ba71607e75dbd99971` |
| `androidx/localbroadcastmanager-1.1.0.aar` | 7607 | `a22b94a77789f3b34becd24082231300524011ccc83f026142c49ad60131379b` |
| `androidx/media-1.7.0.aar` | 344158 | `81a199ee87c6d3d59fb35f7dbec71b3f1d507128611099b6ac3a4b1c5a0bf1f9` |
| `androidx/print-1.0.0.aar` | 15782 | `1d5c7f3135a1bba661fc373fd72e11eb0a4adbb3396787826dd8e4190d5d9edd` |
| `androidx/recyclerview-1.2.1.aar` | 393328 | `a1ea0329ee6d938305dfd0f8ce5c48dea2aac14e5606d23e7fb60afcfb655d6e` |
| `androidx/savedstate-1.1.0.aar` | 11201 | `d60bbe44c2c08083a17c5dc678a6d6b4d0a2d664858016ab5c049cbea90a63b7` |
| `androidx/slidingpanelayout-1.1.0.aar` | 23302 | `bf37a0cd98193051b040ca8ae9d7e30ecb99c98bcc2ad4263d3117257910cc6c` |
| `androidx/swiperefreshlayout-1.1.0.aar` | 36200 | `2ce7906cd1dea05aec81975db22d54382359c05a21b2527ad848bc60f6b27293` |
| `androidx/tracing-1.0.0.aar` | 4444 | `07b8b6139665b884a162eccf97891ca50f7f56831233bf25168ae04f7b568612` |
| `androidx/transition-1.4.1.aar` | 181918 | `36d28d9ec33a8c64313842bce99c95736da5b27a6b3a513639050de82f075726` |
| `androidx/vectordrawable-1.1.0.aar` | 33236 | `46fd633ac01b49b7fcabc263bf098c5a8b9e9a69774d234edcca04fb02df8e26` |
| `androidx/vectordrawable-animated-1.1.0.aar` | 34496 | `76da2c502371d9c38054df5e2b248d00da87809ed058f3363eae87ce5e2403f8` |
| `androidx/versionedparcelable-1.1.1.aar` | 31061 | `57e8d93260d18d5b9007c9eed3c64ad159de90c8609ebfc74a347cbd514535a4` |
| `androidx/viewpager-1.0.0.aar` | 53513 | `147af4e14a1984010d8f155e5e19d781f03c1d70dfed02a8e0d18428b8fc8682` |
| `androidx/viewpager2-1.0.0.aar` | 61552 | `e95c0031d4cc247cd48196c6287e58d2cee54d9c79b85afea7c90920330275af` |
| `androidx/webkit-1.11.0.aar` | 162424 | `4801af58afed7f7f88f5a0216d3f8cafb00473475eba44974e48f957179dd110` |
| `material/material-1.6.1.aar` | 1842484 | `82c65f5130aaabc3aa02cc78ff7d75f261ece19e69b8fec6e0777172f3e6c98d` |
| `others/flexbox-2.0.1.aar` | 76569 | `18d5d2972830bd6e3810f8d6d33f4cf7da5510b5670fccf9f4a53b1092e89991` |

## 3. 每包 major 版本分布

`classes` = 该包 classes 集合中的 `.class` 文件数（.aar 取包内 `/classes.jar` 再解一层；.jar 本身即集合）。`bad magic` = magic ≠ `0xCAFEBABE` 或头不足 8 字节的个数。`MR` = `META-INF/versions/` 下的多版本 class 个数。major 51 = Java 7，52 = Java 8（JVMS 表 4.1-A，设计 §4.1 引用）。

| 包 | classes | bad magic | MR | min | max | 众数 | 各 major 计数 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `androidx/activity-1.2.4.aar` | 53 | 0 | 0 | 51 | 51 | 51 | 51:53 |
| `androidx/annotation-1.3.0.jar` | 66 | 0 | 0 | 52 | 52 | 52 | 52:66 |
| `androidx/annotation-experimental-1.1.0.aar` | 6 | 0 | 0 | 52 | 52 | 52 | 52:6 |
| `androidx/appcompat-1.3.1.aar` | 342 | 0 | 0 | 51 | 51 | 51 | 51:342 |
| `androidx/appcompat-resources-1.3.1.aar` | 32 | 0 | 0 | 51 | 51 | 51 | 51:32 |
| `androidx/asynclayoutinflater-1.0.0.aar` | 6 | 0 | 0 | 51 | 51 | 51 | 51:6 |
| `androidx/cardview-1.0.0.aar` | 12 | 0 | 0 | 51 | 51 | 51 | 51:12 |
| `androidx/collection-1.1.0.jar` | 17 | 0 | 0 | 51 | 51 | 51 | 51:17 |
| `androidx/constraintlayout-2.1.4.aar` | 163 | 0 | 0 | 52 | 52 | 52 | 52:163 |
| `androidx/constraintlayout-core-1.0.4.jar` | 188 | 0 | 0 | 52 | 52 | 52 | 52:188 |
| `androidx/coordinatorlayout-1.2.0.aar` | 14 | 0 | 0 | 52 | 52 | 52 | 52:14 |
| `androidx/core-1.6.0.aar` | 590 | 0 | 0 | 52 | 52 | 52 | 52:590 |
| `androidx/core-common-2.1.0.jar` | 9 | 0 | 0 | 51 | 51 | 51 | 51:9 |
| `androidx/core-runtime-2.1.0.aar` | 6 | 0 | 0 | 51 | 51 | 51 | 51:6 |
| `androidx/cursoradapter-1.0.0.aar` | 9 | 0 | 0 | 51 | 51 | 51 | 51:9 |
| `androidx/customview-1.1.0.aar` | 16 | 0 | 0 | 51 | 51 | 51 | 51:16 |
| `androidx/documentfile-1.0.1.aar` | 5 | 0 | 0 | 51 | 51 | 51 | 51:5 |
| `androidx/drawerlayout-1.2.0.aar` | 10 | 0 | 0 | 52 | 52 | 52 | 52:10 |
| `androidx/fragment-1.3.6.aar` | 142 | 0 | 0 | 51 | 51 | 51 | 51:142 |
| `androidx/gridlayout-1.0.0.aar` | 21 | 0 | 0 | 51 | 51 | 51 | 51:21 |
| `androidx/interpolator-1.0.0.aar` | 4 | 0 | 0 | 51 | 51 | 51 | 51:4 |
| `androidx/legacy-support-core-ui-1.0.0.aar` | 6 | 0 | 0 | 51 | 51 | 51 | 51:6 |
| `androidx/legacy-support-core-utils-1.0.0.aar` | 1 | 0 | 0 | 51 | 51 | 51 | 51:1 |
| `androidx/lifecycle-common-2.3.1.jar` | 22 | 0 | 0 | 51 | 51 | 51 | 51:22 |
| `androidx/lifecycle-livedata-2.3.1.aar` | 11 | 0 | 0 | 52 | 52 | 52 | 52:11 |
| `androidx/lifecycle-livedata-core-2.3.1.aar` | 7 | 0 | 0 | 51 | 51 | 51 | 51:7 |
| `androidx/lifecycle-process-2.3.1.aar` | 9 | 0 | 0 | 52 | 52 | 52 | 52:9 |
| `androidx/lifecycle-runtime-2.3.1.aar` | 7 | 0 | 0 | 51 | 51 | 51 | 51:7 |
| `androidx/lifecycle-viewmodel-2.3.1.aar` | 12 | 0 | 0 | 51 | 51 | 51 | 51:12 |
| `androidx/lifecycle-viewmodel-savedstate-2.3.1.aar` | 8 | 0 | 0 | 52 | 52 | 52 | 52:8 |
| `androidx/loader-1.1.0.aar` | 20 | 0 | 0 | 51 | 51 | 51 | 51:20 |
| `androidx/localbroadcastmanager-1.1.0.aar` | 4 | 0 | 0 | 52 | 52 | 52 | 52:4 |
| `androidx/media-1.7.0.aar` | 226 | 0 | 0 | 52 | 52 | 52 | 52:226 |
| `androidx/print-1.0.0.aar` | 7 | 0 | 0 | 51 | 51 | 51 | 51:7 |
| `androidx/recyclerview-1.2.1.aar` | 202 | 0 | 0 | 51 | 51 | 51 | 51:202 |
| `androidx/savedstate-1.1.0.aar` | 9 | 0 | 0 | 51 | 51 | 51 | 51:9 |
| `androidx/slidingpanelayout-1.1.0.aar` | 9 | 0 | 0 | 52 | 52 | 52 | 52:9 |
| `androidx/swiperefreshlayout-1.1.0.aar` | 20 | 0 | 0 | 52 | 52 | 52 | 52:20 |
| `androidx/tracing-1.0.0.aar` | 3 | 0 | 0 | 52 | 52 | 52 | 52:3 |
| `androidx/transition-1.4.1.aar` | 136 | 0 | 0 | 51 | 51 | 51 | 51:136 |
| `androidx/vectordrawable-1.1.0.aar` | 12 | 0 | 0 | 51 | 51 | 51 | 51:12 |
| `androidx/vectordrawable-animated-1.1.0.aar` | 13 | 0 | 0 | 51 | 51 | 51 | 51:13 |
| `androidx/versionedparcelable-1.1.1.aar` | 15 | 0 | 0 | 51 | 51 | 51 | 51:15 |
| `androidx/viewpager-1.0.0.aar` | 24 | 0 | 0 | 51 | 51 | 51 | 51:24 |
| `androidx/viewpager2-1.0.0.aar` | 45 | 0 | 0 | 51 | 51 | 51 | 51:45 |
| `androidx/webkit-1.11.0.aar` | 171 | 0 | 0 | 52 | 52 | 52 | 52:171 |
| `material/material-1.6.1.aar` | 855 | 0 | 0 | 51 | 51 | 51 | 51:855 |
| `others/flexbox-2.0.1.aar` | 26 | 0 | 0 | 51 | 51 | 51 | 51:26 |

要点：
- 48 个包**全部是单一 major**（无一包混用两个 major）：32 个包全为 51，16 个包全为 52。
- class 文件总数 3,591，坏 magic 0，多版本（multi-release）class 0，`/libs/*.jar` 0 个；43 个 .aar 全部含有 `/classes.jar`（无“无 classes.jar”的包）。
- 最大单包：`material/material-1.6.1.aar`（855 个 class，全 51）；其次 `androidx/core-1.6.0.aar`（590 个，全 52）。

## 4. 汇总 major 分布

| major | 对应 Java 版本 | class 个数 | 占比 |
| ---: | --- | ---: | ---: |
| 51 | Java 7 | 2093 | 58.3% |
| 52 | Java 8 | 1498 | 41.7% |
| **合计** | | **3591** | 100.0% |

- min = **51**（Java 7），max = **52**（Java 8），众数 = **51**（Java 7，2,093 个，58.3%）。
- 实测集里**没有任何 class 高于 major 52**。

## 5. R.txt 存在性与格式符合率

- 存在：**43 / 43** 个 .aar；缺失：**0** 个。
- 总行数 15114，符合 15114，不符合 0，符合率 **100.0%**。
- 不符合行：0 条，因此无反例。
- 其中 12 个 .aar 的 R.txt 存在但为空（0 行）：`annotation-experimental-1.1.0`、`core-runtime-2.1.0`、`cursoradapter-1.0.0`、`documentfile-1.0.1`、`interpolator-1.0.0`、`lifecycle-livedata-2.3.1`、`lifecycle-livedata-core-2.3.1`、`localbroadcastmanager-1.1.0`、`print-1.0.0`、`tracing-1.0.0`、`versionedparcelable-1.1.1`、`webkit-1.11.0`（均为 `androidx/` 下）。
- `int[]` 分支确有命中：全集 413 行以 `int[]` 开头（如 styleable 数组），其余为 `int`；第 2 列（资源类型）分布前五：styleable 4,744、attr 2,419、style 2,230、id 1,930、dimen 1,327（另有 color/drawable/layout/string/anim/integer/animator/interpolator/bool/xml/plurals）。

检验用的完整正则（设计 §4.4 原文为无锚点形式 `(int(?:\[\])?) (\w+) (\w+) (.+)$`，本探针按整行匹配，补行首 `^` 做全行锚定）：

```
^(int(?:\[\])?) (\w+) (\w+) (.+)$
```

结论：设计 §4.4 引用的 R.txt 行格式在本目标集上**全部成立**，可直接按该正则读表；空 R.txt（0 行）是合法形态，读表时按“无资源条目”处理即可。

## 6. AndroidManifest.xml 存在性

- 存在：**43 / 43** 个 .aar；缺失：**0** 个。
- 只判存在性，未解析二进制内容。结论与设计 §4.4 一致：`/AndroidManifest.xml` 是唯一强制条目，本目标集 43/43 齐全，清单合并有完整输入。

## 7. 绑定过滤表建议

### 建议阈值

**major > 52 的 class 文件即报错（不静默跳过）**，即只接受 major ≤ 52（Java 8 及以下）。

### 理由

1. **实测分布就是上限**：目标集 3,591 个 class 全集 max = 52，无一例外；阈值取实测最大值，覆盖全部现有目标包，零误报。
2. **与设计 §4.1 的规则一致**：设计规定“过滤表未定前，超版本 class 文件报错（不静默跳过）”；本探针把“超版本”定为 major > 52。
3. **Java 版本对照（JVMS 表 4.1-A，设计 §4.1 引用）**：51 = Java 7，52 = Java 8，55 = Java 11，61 = Java 17。阈值 52 即“Java 8 及以下放行，Java 9+ 报错”。
4. **minSdk 26 / targetSdk 35 背景**：目标集是 AndroidX 1.x 时代的库（appcompat 1.3.1、core 1.6.0、material 1.6.1 等），其发布基线就是 Java 7/8 字节码；minSdk 26（Android 8.0）+ D8 脱糖可覆盖 Java 8 语言/库形态，与实测 max 52 自洽。
5. **可演进**：将来目标集引入 major 53+ 的包时，须先重跑本探针复核分布、再上调阈值，而不是静默放宽。

### 未核实项（明写）

- **class major ↔ Android API 级别 / D8 `--min-api` 的官方对照表未核实**（设计 §4.1 已标注“未核实”）。本阈值建议**不依赖**该对照，只依赖实测分布 + JVMS 的 major↔Java 版本映射；若后续要把阈值表述为“API 级别”而非“Java 版本”，须先核实该对照表。
- R.txt 的官方行格式未核实（设计 §4.4 已标注）；本探针只证实了 Chromium 正则在本目标集 15,114 行上 100% 成立，未证实其为官方格式。

## 8. 文件清单

- `survey_aar.py`：核查脚本（标准库 only），复现命令 `python3 survey_aar.py`。
- `aar-survey.json`：原始计数（汇总 + 每包明细，含 SHA-256、R.txt 反例、libs jar 等字段）。
- `aar-survey.csv`：每包汇总表（与 JSON 同源）。
- `AAR-SURVEY.md`：本报告。