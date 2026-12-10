# TieDirect 独立校验器（`tools/verifier/`）

独立于 tiecc 的字节级校验器：只读最终产物（APK / `.so` / DEX / AXML），
按格式规范 + 外部工具（llvm-readelf / readelf / llvm-objdump / aapt2 /
apksigner / zipalign / d8）双通道核对，不 import tiecc 代码、不读 tiecc
的表、不以 `tiecc verify-apk` 的结论为输入。设计稿：
`stage4/STAGE4-VERIFIER-DESIGN.md`；地面真值探针报告：`V0-PROBE-REPORT.md`。

## 用法

```sh
python3 tools/verifier/td_verify.py <apk> [--checks E,A,D,R,Z] [--json out.json]
python3 tools/verifier/td_verify.py --so <file.so> [--checks E]
python3 tools/verifier/td_verify.py --dex <file.dex> [--checks D]
python3 tools/verifier/td_verify.py --axml <file.xml> [--checks A]
```

退出码：0 = 无 FAIL；1 = 有 FAIL（含 TOOL-MISSING 与 TOOL-DIVERGENCE）；
2 = 输入/用法错误（拒绝 `.o` / `.ir` / `.log` 等中间产物）。
一次报出全部不匹配，不在第一个 FAIL 处停。

检查组：E（ELF，V-CHK-E1–E10）、A（AXML，A1–A6）、D（DEX，D1–D6）、
R（arsc，R1–R4）、Z（ZIP/签名，Z1–Z3）。

## 回归与套件

```sh
python3 tools/verifier/fixtures.py   # 回归用例 V-REG-1/V-REG-2 + 参考包 + 负对照，36 项
python3 tests/verifier/run_tests.py  # V-V-1–V-V-5 套件，7 项
python3 tests/run_all.py <tiecc>    # 全量聚合（含 verifier 一项）
```

回归用例登记在 `fixtures.py`（路径 + SHA-256 + 字节数 + 期望 verdict，
包本身不入库）。过期规则：旧包在期望之外的新检查上 FAIL，或新包在范围
内 FAIL，即用例过期——重打旧包或更新期望，不得静默改期望。

## 已知口径（实测结论，不要“修掉”）

- **参考包不全 PASS**：aapt2 参考包 `ref-aapt2-v3.apk` 实测失败恰为 6 项
  aapt2 惯例（A4 / A6 / E2 / R3 / R4 / Z1），见 `fixtures.py` 的
  `REFERENCE_PACKAGE` 与测试说明 V-V 一节。
- **Z1 对齐**：4 字节对齐 FAIL；4K/16K 只记 INFO（vl3-dual 管线只 4 字节
  对齐 dex 且真机通过）。
- **E1/E2 是自写链输出口径**：NDK 链 `.so` 在这两项上 FAIL 属预期。
- **D1/Z2 与环境有关**：本机现已有 java（OpenJDK 21），d8/apksigner 可跑，
  D1/Z2 翻为 PASS；无 java 的机器上 D1 TOOL-DIVERGENCE、Z2 FAIL 属环境效应。

## 缓存键规则（V-6 发现，V-7 立规）

`VerifyContext.cache` 是扁平共享命名空间，各检查模块的缓存键须加模块
前缀：`elf:` / `axml_` / `dex_` / `arsc_` / `zip_`（elf 的工具结果缓存用
`("tool", argv)` 元组键）。起因：A 检查与 R 检查曾共用无前缀的
`aapt2_resources` 键、所缓存元组形状不同，致假 TOOL-DIVERGENCE；V-7 已
改名 `axml_aapt2_resources` / `arsc_aapt2_resources`。新模块加第一个键
时，把前缀加进 `tests/verifier/run_tests.py` 的 `_CACHE_PREFIXES`；
审计断言键无跨模块重名、无前缀的 `aapt2_*` 键不得复活。
