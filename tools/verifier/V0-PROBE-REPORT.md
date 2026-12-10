# V-0 地面真值探针报告

> 设计稿 §10 V-0。实施前必须先跑，结论进设计稿附录。
> 探针时间：2026-12-11。基底 main `8900d92`，分支 `verifier-design`。
> 探针输出原文（工具输出）存于 `/tmp/v0-probe/outputs/`（主机侧，不入库）；
> 本报告登记结论与 pin 定的调用形态、表来源、规范出处。

## 1. 探针包（SHA 已核）

| 包 | 路径 | SHA-256 前 12 | 字节 |
|---|---|---|---|
| RELATIVE 旧包 | `~/workspace/vl3-dual/postfix-rebased/apks/webview-self-294b238.apk` | `8f7459def6d7` | 181,089 |
| RELATIVE 新包 | `~/workspace/vl3-dual/postfix-rebased/apks/webview-self-d3edac3.apk` | `3799c13c8c63` | 186,289 |
| AXML 新包 | `~/workspace/icon-fix/out-native-custom.apk` | `fa1cabf502f4` | 275,037 |
| AXML 正向对照 S1 | `~/workspace/icon-fix/variants/S1-attrorder.apk` | `a22a52d48af5` | 280,208 |
| aapt2 参考包 | `~/workspace/icon-fix/ref-aapt2-v3.apk` | `b292f448ac96` | 16,959 |

## 2. 外部工具调用形态（已 pin，实施时照抄）

| 工具 | 调用形态 | 版本 / 说明 |
|---|---|---|
| `llvm-readelf-18` | `llvm-readelf-18 -h -l -d -r -s -x <节> <so>` | llvm-18，`/usr/bin` |
| `readelf` | `readelf -h -l -d -s -r <so>` | 第二意见，与 llvm-readelf 交叉 |
| `llvm-objdump-18` | `llvm-objdump-18 -d --no-show-raw-insn <so>` | llvm-18，`/usr/bin` |
| `aapt2 dump xmltree` | `aapt2 dump xmltree --file AndroidManifest.xml <apk>` | build-tools r34；**注意 `--file` 在前**，`aapt2 dump xmltree <apk> AndroidManifest.xml` 会报 `missing required flag --file` |
| `aapt2 dump resources` | `aapt2 dump resources <apk>` | build-tools r34 |
| `apksigner verify` | `apksigner verify --verbose <apk>` | build-tools r34；四包均 `Verifies`，v1=false / v2=true / v3=true（v1 false 是自签既定形态，Z2 记 INFO） |
| `zipalign -c 4` | `zipalign -c 4 <apk>` | build-tools r34；两包均 exit 0 |
| `d8` | `d8 --release --output <已存在目录> <dex文件>` | D8 8.2.2-dev；输出须是已存在目录（传不存在路径报 `Invalid output`）；输入可直接是 `.dex`，产出 `classes.dex`，exit 0 |
| `dexdump` | `dexdump <dex>` | build-tools r34；DEX 结构第二意见 |
| `javap` | `javap -classpath <android.jar解开目录> -constants android.R$attr` | 生成 R.attr 表的来源（见 §4） |

## 3. E3 关键修正（设计稿 V-REG-1 的数字断言须按本节改）

设计稿 §6.1 的 V-REG-1 断言（`.data+0x50 为 0xbbb8`、`.data+0x08 为 0x39614`、串首 7/137）
是**崩溃调查时原始崩溃 .so 的运行时值**，不是重打旧包（294b238）的文件值。
实测：

- **文件里的 `.data+0x08`、`.data+0x50` 在新旧两包都是 `0x0`**——RELATIVE 重定位的值不在
  `.data` 文件里，由加载器按 `.rela.dyn` 的 `r_addend` 写。**E3 必须读 `.rela.dyn` 的
  `r_addend`，不得读 `.data` 文件值**（读 `.data` 会新旧同为 0，验不出区别）。
- 重打旧包（294b238）实测值（`.rela.dyn` 的 `r_addend`）：
  - `.data.rel.ro` 内的 RELATIVE：168 条，指向 `.rodata` 的 137 条中串首 8 / 串中 129
    （设计稿写 7/130；总数 137 一致，分档差 1，系串边界判定差一个空串/边界字节，
    不影响 verdict——旧包串中 129 条仍是 FAIL）。
  - `@.data+0x08` 的 RELATIVE addend = `0x3786c`，不在 `.text` 内（设计稿的 `0x39614`
    是原始崩溃 .so 的值，不是重打旧包的值）。
  - `@.data+0x50` 的 RELATIVE addend = `0xb748`（设计稿的 `0xbbb8` 是原始崩溃 .so 的值）。
- 新包（d3edac3）实测值：
  - `.data.rel.ro` 内的 RELATIVE：169 条，指向 `.rodata` 的 168 条全部串首，串中 0
    （与设计稿 168/0 一致）。
  - `@.data+0x08` addend = `0x2719c`，在 `.text` 内；`@.data+0x50` addend = `0xbba0`。

**结论**：E3 用不变量断言，不得把崩溃调查的原始地址（`0xbbb8`、`0x39614`）硬编码为期望值：

- E3a：指向 `.rodata` 的 RELATIVE addend 须落串首（旧包 129 条串中 → FAIL；新包 0 条 → PASS）。
- E3b：函数指针类 RELATIVE addend 须落在 `.text` 内（旧包 `@.data+0x08` 的 `0x3786c`
  不在 `.text` 内 → FAIL；新包 `0x2719c` 在 `.text` 内 → PASS）。
- E3c：全部 RELATIVE addend 须落在有效节地址区间内（不在节间空隙）。

## 4. R.attr 表（A1 的地面真值，独立重建）

- 来源：`android.jar`（API 35）内 `android/R$attr.class`，`javap -constants` 读出，
  共 **1544** 项。落点 `tools/verifier/r_attr.py`（`R_ATTR` 名→id + `R_ATTR_BY_ID` id→名）。
- 14 项清单属性逐项核对通过：theme `0x01010000`、label `0x01010001`、icon `0x01010002`、
  name `0x01010003`、hasCode `0x0101000c`、exported `0x01010010`、launchMode `0x0101001d`、
  screenOrientation `0x0101001e`、configChanges `0x0101001f`、value `0x01010024`、
  minSdkVersion `0x0101020c`、versionCode `0x0101021b`、versionName `0x0101021c`、
  targetSdkVersion `0x01010270`。
- `package` 无资源 id（无 ns 的 manifest 属性），A1 排序时按无 ns 属性处理，与设计稿一致。
- 未抄 `src/manifest/axml.cpp` 的 `AndroidAttrResId` 表（红线 I-1）。

## 5. AXML / arsc / 签名探针结论

- 新包清单与 S1 的 `aapt2 dump xmltree` 输出**逐字节一致**（diff 无差异）：manifest
  `[versionCode, versionName, package]`、application `[theme, label, icon, hasCode]`、
  activity `[label, name, exported, launchMode, screenOrientation, configChanges]`、
  uses-sdk `[minSdkVersion, targetSdkVersion]`、uses-permission `[name]`、
  meta-data `[name, value]`——与设计稿 §1.2 的 S1 顺序完全一致，id 升序已由 §4 的表证实。
- `aapt2 dump resources`（新包）：mipmap `0x7f010000`（5 个 density config：mdpi/hdpi/xhdpi/xxhdpi/xxxhdpi）、
  string `0x7f020000` `"网页演示"`——A6/R3 的真值。
- apksigner：四包均 `Verifies`，v1=false / v2=true / v3=true——Z2 的 v1 false 记 INFO 有据。
- zipalign：两包均 `-c 4` exit 0——Z1/Z3 有据。
- d8：`--release --output <已存在目录> <dex>` 产出 `classes.dex`、exit 0——D1–D6 外部工具通道已 pin。

## 6. 规范出处（每条检查项的出处，实施时写进检查项注释）

| 格式 | 规范出处 | 关键章节/条目 |
|---|---|---|
| ELF | System V gABI（通用 ELF）+ AArch64 ELF 补充规范 | `R_AARCH64_RELATIVE` 类型号 1027；`DT_NEEDED`/`BIND_NOW`/`DT_SONAME` 动态段语义；`.eh_frame_hdr` 的 `fde_count`；`.dynsym` 可见性（`STV_HIDDEN`/`STV_INTERNAL` 不进 `.dynsym`） |
| AXML | AOSP `libandroidfw` `ResourceTypes.h`（二进制 XML 格式） | `ResXMLTree_attrExt`（attributeStart 20、attributeSize 20、headerSize 16）；串池 `ResStringPool_header`（UTF-8/UTF-16 标志）；资源映射 `ResXMLTree_attrExt` 的 `resId` |
| DEX | DEX 格式规范（Android 源码 `libdexfile` / `dex_format.h`） | header（magic/checksum/SHA-1/file_size）；各 id 表排序去重；`class_defs` 顺序；code_item 的 return opcode 与 proto 返回类型一致；debug_info 的 LEB128/MUTF-8 解码 |
| arsc | AOSP `libandroidfw` `ResourceTypes.h` | `ResTable_package` / `ResTable_typeSpec`（flags `0x100`/`0x0`）/ `ResTable_type`（entry id × density config）；`0x7f010000` mipmap / `0x7f020000` string |
| ZIP/APK | ZIP APPNOTE（PKWARE）+ APK 签名方案 v2/v3 规范 | ZIP 定序与对齐（`.so`/dex 16K 对齐、未压缩条目 4 字节对齐）；v2/v3 签名块结构；`zipalign -c 4` |

## 7. 每张表的来源登记（红线 I-1）

| 表 | 来源 | 未抄 tiecc 的证据 |
|---|---|---|
| R.attr（资源 id） | `android.jar` API 35，`javap -constants android.R$attr` | `tools/verifier/r_attr.py` 头部注明；14 项清单属性与 S1 实测 id 逐项核对通过 |
| AArch64 重定位类型号 | AArch64 ELF 补充规范（`R_AARCH64_RELATIVE`=1027 等） | 类型号写进 `elf_reader.py` 注释，注明规范出处；不抄 `self_linker.cpp` 的表 |
| DEX opcode 表 | DEX 格式规范（`dex_format.h` 的 opcode 定义） | 写进 `dex_reader.py` 注释，注明规范出处；不抄 `dex_verify.cpp` 的表 |
| 系统符号表（如需） | `llvm-readelf` / `readelf` 对 `.so` 的输出 + `android.jar` | 不抄 `src/runtime/system_symbols.txt`；E2 的 `libdl.so` 判定只看 `DT_NEEDED` 与符号引用，不查系统符号清单 |
| AXML 值类型码 | AOSP `ResourceTypes.h`（`Res_value` 的 `dataType`） | 写进 `axml_reader.py` 注释，注明规范出处 |

## 8. AXML 旧包现状（V-REG-2 待 V-4 处理）

- 第三轮未排序清单包（分支 `01d9482` 构建）在 `~/workspace/icon-fix/` 内无已存文件
  （设计稿附录 B 已登记）；V-4 实施时从 `01d9482` 重打并登记 SHA。
- V-0 已确认新包与 S1 的清单逐字节一致，可作 V-REG-2 的新包 / 正向对照基准。
