# P0-3 最小 DEX 发射探针（min-dex）

- 日期：2026-12-01
- 依据：设计文档 `docs/TIEC-DIRECT-COMPILER-DESIGN.md` §5.1–§5.3（DEX 版本基线 dex 039）
- 产物：`classes.dex` —— **448 字节**，SHA-256
  `77abb90106e2ef2551dd47371f46befb87aa308ad66d5a1a93c6cb9ac27f2e89`
- 结论：发射器自验 **75/75 通过**，独立校验 **97/97 通过**。文件结构自洽；
  是否能被 ART 加载、安装时 dex2oat 是否接受，须留给 P0-4 在真机上验证
  （本机无 `dexdump`/`d8`，未做第三方工具交叉核对）。

## 1. 产物内容

一个类、一个方法，别无其他：

```java
public class com.tiedirect.probe.Probe extends java.lang.Object {
    public static String hello() { return "TieDirect"; }
}
```

- 类 `Lcom/tiedirect/probe/Probe;`：`ACC_PUBLIC`，父类 `Ljava/lang/Object;`，
  无接口、无实例字段、无静态字段。
- 方法 `public static String hello()`：`ACC_PUBLIC | ACC_STATIC`（0x9），
  direct 方法（静态方法进 `direct_methods`），无参数、无 `this`。
- 方法体（3 个 16 位码元，`insns_size = 3`）：
  - `@0: const-string v0, string@4` —— 格式 21c，opcode `0x1a`，
    单元 `0x001a` + 字符串索引 `0x0004`（`"TieDirect"`）
  - `@2: return-object v0` —— 格式 11x，opcode `0x0e`，单元 `0x000e`
- `registers_size = 1`（仅 `v0`，放返回的引用）；`ins_size = 0`；
  `outs_size = 0`（无出站调用）；`tries_size = 0`。

## 2. 各节布局

文件按 DEX 规范顺序排列（偏移均为十进制字节偏移）：

| 偏移 | 节 | 大小 | 说明 |
|---|---|---|---|
| 0 | header | 112 | magic `dex\n039\0`，见 §3 |
| 112 | string_ids | 6 × 4 = 24 | 见 §4 |
| 136 | type_ids | 3 × 4 = 12 | 见 §4 |
| 148 | proto_ids | 1 × 12 = 12 | 见 §4 |
| 160 | method_ids | 1 × 8 = 8 | 见 §4 |
| 168 | class_defs | 1 × 32 = 32 | 见 §5 |
| 200 | data：string_data_items | 90 | 6 条，见 §4 |
| 290 | data：class_data_item | 8 | 见 §5 |
| 298 | 对齐填充 | 2 | 零字节，code_item 须 4 字节对齐 |
| 300 | data：code_item | 22 | 16 字节头 + 3 码元 |
| 322 | 对齐填充 | 2 | 零字节，map_list 须 4 字节对齐 |
| 324 | map_list | 4 + 10 × 12 = 124 | 见 §6 |
| 448 | 文件末尾 | — | `file_size = 448` |

不存在的节（size 0 / off 0）：`field_ids`（无字段）、`call_site_ids` /
`method_handles`（不用 `invoke-custom` / `invoke-polymorphic`，设计 §5.3
明确避开未核实区）、`type_list`（无参数、无接口）、注解、静态字段初值、
调试信息、`link_data`。

## 3. header（112 字节）

- `magic`：`"dex\n039\0"`（dex 039，Android 9+；覆盖 minSdk 26 目标）。
- `checksum`：`0xcc403db5`，Adler-32，覆盖除 magic 与本字段外的其余全部内容
  （即 `data[12:]`）。
- `signature`：`b5c5e8c443fbe23c5c4c6252c334479bfd53a9e0`，20 字节 SHA-1，
  覆盖除 magic / checksum / 本字段外的其余全部内容（即 `data[32:]`）。
  计算顺序：先算 signature 填入，再算 checksum（checksum 覆盖 signature 字段）。
- `file_size = 448`，`header_size = 112`，`endian_tag = 0x12345678`，
  `link_size = link_off = 0`，`map_off = 324`（非零）。
- `data_size = 248`，`data_off = 200`，`data_size + data_off == file_size`。

## 4. 各 id 表内容

### string_ids（6 条，按 UTF-16 码点排序，无重复）

| idx | 字符串 | string_data_off |
|---|---|---|
| 0 | `L`（shorty） | 200 |
| 1 | `Lcom/tiedirect/probe/Probe;` | 203 |
| 2 | `Ljava/lang/Object;` | 232 |
| 3 | `Ljava/lang/String;` | 252 |
| 4 | `TieDirect` | 272 |
| 5 | `hello` | 283 |

每条 `string_data_item` = `uleb128(utf16_size)` + MUTF-8 字节 + `0x00`。
本探针全部字符串为 ASCII，MUTF-8 与 UTF-8 相同；发射器仍按完整 MUTF-8
规则实现（`U+0000` → `0xC0 0x80`，`U+10000` 以上编为代理对各 3 字节）。
排序键是逐字符解码后的 UTF-16 码元序列，不是字节序比较（设计 §5.2）。

### type_ids（3 条，按 string_id 索引排序）

| idx | descriptor_idx | 描述符 |
|---|---|---|
| 0 | 1 | `Lcom/tiedirect/probe/Probe;` |
| 1 | 2 | `Ljava/lang/Object;` |
| 2 | 3 | `Ljava/lang/String;` |

### proto_ids（1 条）

`shorty_idx = 0`（`"L"`：返回类型为引用类型坍缩为 `L`，无参数），
`return_type_idx = 2`（`Ljava/lang/String;`），`parameters_off = 0`
（无参数，故无 `type_list`）。排序规则（先返回类型、再参数字典序）在
单条 proto 下平凡满足。

### method_ids（1 条）

`class_idx = 0`（Probe）、`proto_idx = 0`、`name_idx = 5`（`hello`）。
排序（定义类 → 方法名 → proto）在单条下平凡满足。

## 5. class_defs 与 class_data

`class_def_item`（32 字节）：

- `class_idx = 0`，`access_flags = 0x1`（PUBLIC）
- `superclass_idx = 1`（`Ljava/lang/Object;`，外部类，本文件无其定义，
  故“父类先于子类”的排序规则在此处空满足）
- `interfaces_off = 0`，`source_file_idx = 0xffffffff`（`NO_INDEX`，无源文件名）
- `annotations_off = 0`，`static_values_off = 0`
- `class_data_off = 290`

`class_data_item`（8 字节，290–297）：

```
00 00 01 00   ; static_fields=0, instance_fields=0, direct_methods=1, virtual_methods=0
00            ; method_idx_diff = 0  (method_ids[0] = hello)
09            ; access_flags = PUBLIC|STATIC
ac 02         ; code_off = 300 (uleb128)
```

`code_off` 以 uleb128 形式嵌在 class_data 里，而 code_item 的偏移又依赖
class_data 的长度，布局用不动点迭代求解（本探针两轮收敛：300 的 uleb128
占 2 字节）。

## 6. map_list（10 条）

按偏移排序、每种类型至多一次、覆盖整个文件且不重叠：

| type | size | offset |
|---|---|---|
| `HEADER_ITEM` (0x0000) | 1 | 0 |
| `STRING_ID_ITEM` (0x0001) | 6 | 112 |
| `TYPE_ID_ITEM` (0x0002) | 3 | 136 |
| `PROTO_ID_ITEM` (0x0003) | 1 | 148 |
| `METHOD_ID_ITEM` (0x0005) | 1 | 160 |
| `CLASS_DEF_ITEM` (0x0006) | 1 | 168 |
| `STRING_DATA_ITEM` (0x2002) | 6 | 200 |
| `CLASS_DATA_ITEM` (0x2000) | 1 | 290 |
| `CODE_ITEM` (0x2001) | 1 | 300 |
| `MAP_LIST` (0x1000) | 1 | 324 |

注意：空节（`field_ids`、`type_list`、`call_site_ids`、`method_handles` 等）
**不进 map_list**。空节的 off 为 0，若列入会与 header 的偏移重叠；
dx/d8 的惯例同样只列非空节。变长节（string_data / class_data / code）
的跨度不按 `size × 固定项长` 算，校验时按“下一节起点”取实际跨度。

## 7. 校验结果

### 发射器自验（`emit_min_dex.py`，写盘前执行，不过即不写盘）

- **75/75 通过**，日志：`emit.log`。
- 核对项：magic；checksum（Adler-32）与 signature（SHA-1）与内容一致；
  `file_size` / `header_size` / `endian_tag` / `link_*` / `map_off != 0`；
  string_ids 按 UTF-16 码点排序、无重复、内容与模型一致、每条 utf16_size
  与实际一致；type_ids 按 string idx 排序、无重复；proto_ids 排序与内容、
  shorty、参数表为空、返回类型；field_ids 为空；method_ids 排序、无重复、
  内容；class_defs 无同名重复、父类先于子类、access / 父类 / source_file /
  注解 / 静态初值 / class_data_off；class_data 四个计数与 direct 方法的
  idx 差分、access、code_off；code_item 的寄存器数、ins/outs/tries、
  debug_info_off、insns_size（3 码元）、4 字节对齐、三条指令的 opcode 与
  操作数自洽；map_list 按偏移排序、类型唯一、条目与预期节一致、节之间不
  重叠、覆盖 `[0, file_size)`。

### 独立校验（`verify_min_dex.py`，与发射器零共用代码）

- **97/97 通过**，日志：`verify.log`。
- 独立重新实现 uleb128 / MUTF-8 解码（含代理对重组）/ header 解析 /
  反汇编（只认本探针会出现的 opcode：`0x1a` const-string、`0x0e`
  return-object、`0x00` nop），逐项核对：magic、checksum、signature、
  file_size、header_size、endian_tag、map_off、各节 size/off、string_ids
  内容、type_ids、proto_ids（含 shorty `L` 与返回类型）、method_ids、
  class_defs、class_data、code_item（反汇编结果与期望对照：
  `@0 const-string v0, string@4` / `@2 return-object v0`）、map_list
  （逐条目在文件内、定长节跨度、覆盖且不重叠、类型集合恰为预期 10 种、
  无 FIELD_ID / TYPE_LIST / CALL_SITE / METHOD_HANDLE 条目）。
- 两个脚本互相独立：校验器不 import 发射器的任何代码，期望值是写死在
  校验器里的探针约定（contract），不是从发射器模型里读出来的。

### 复现

```sh
cd stage0-probes/min-dex
python3 emit_min_dex.py    # 自验通过后写 classes.dex + emit.log
python3 verify_min_dex.py  # 独立校验 classes.dex + verify.log
```

两次运行均须退出码 0。发射器是确定性的：同一输入两次运行产出逐字节相同
（本次 sha256 见文首；重跑后若哈希变化即说明发射器引入了非确定性）。

## 8. 已知局限（留给 P0-4 结论）

1. **未在真机/ART 上加载过。** 本机无 `dexdump` / `d8` / ART，
   结构自洽 ≠ 可加载。P0-4 须把 `classes.dex` 打进 APK（或用
   `dex2oat` / 真机 `dalvikvm`）实测：设计 §5.1 的“最小可加载集合”
   推断（header + string/type/proto/method/class_defs + class_data +
   code + string_data + map_list）是否成立。
2. **无 `<init>` 构造器。** 类只含静态方法 `hello()`，没有构造器方法。
   DEX 层面类无构造器是合法的（构造器只是普通 direct 方法），但
   `new Probe()` / 反射实例化在运行期会失败；P0-4 若要实例化，须补
   `<init>`（`ACC_CONSTRUCTOR`，调 `super.<init>`）。
3. **无 debug_info（`debug_info_off = 0`）。** 行号映射缺失，崩溃栈只有
   方法名、没有行号。设计 §5.6 要求一期默认生成 debug_info；本探针
   为最小化而省略，正式发射器须补。
4. **无注解、无静态字段初值。** `annotations_off = 0`、
   `static_values_off = 0`，`source_file_idx = NO_INDEX`。对本探针的
   纯静态方法可接受；回调载体类（第 1 阶段）需要 `@JavascriptInterface`
   等运行期注解时须补 `annotations_directory_item`。
5. **无字段、无接口、无参数、无异常处理。** `field_ids` / `type_list` /
   `try_item` 均为空，`tries_size = 0`。`invoke-*`、`iget/iput`、
   `new-instance`、`check-cast` 等指令形态均未在本探针中出现，正式
   发射器须逐个补探针。
6. **单 DEX、无 multidex。** 方法/字段引用数各 1，远低于 65,536 上限；
   分包策略见设计 §5.7，不在本探针范围。
7. **字符串均为 ASCII。** MUTF-8 编码器虽按完整规则实现，但含非 BMP
   字符（如 emoji）与 `U+0000` 的字符串尚未实测；正式发射器须补用例。

## 9. 文件清单

| 文件 | 说明 |
|---|---|
| `emit_min_dex.py` | 最小 DEX 发射器（仅标准库），内置自验 |
| `verify_min_dex.py` | 独立解析校验脚本（零共用代码） |
| `classes.dex` | 产物，448 字节，见文首 SHA-256 |
| `emit.log` | 发射器自验日志（75/75 通过） |
| `verify.log` | 独立校验日志（97/97 通过） |
| `MIN-DEX.md` | 本文件 |
