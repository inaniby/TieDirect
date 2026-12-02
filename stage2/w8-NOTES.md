# W8 NOTES（打包/CLI：verify-apk 内迁 + --no-sign + v1 RSA + CLI-301/302）

> 只改 `src/packaging/*`、`src/cli/*`、`tests/packaging/*`、`tests/cli/*`。
> 不提交、不推送。分支 `stage2-dex-permissions`，基线 HEAD `f949762`（全量 1397/1397）。
> 构建目录 `/tmp/tiedirect-s2-packaging`（VM 重启会丢，重建即可）。

## 进度

- [x] 通读设计 §0–§11 + 附录（重点 §6.5/§7.5/§7.2/§7.6、S2-N29/S2-N31）
- [x] 基线 tiecc 建成（0 警告）；抓内迁前金样（见下）
- [x] `packaging/apk_verify.*`：V-S6/V-S7 内迁、skip 三态、PKG-446/448/449/450
- [x] `packaging/packaging.*` + `cli/driver.*`：`--no-sign` 接线
- [x] `cli/options.*` + `cmd_build.*`：CLI-301（走 `load_capabilities()`）、CLI-302、警告行
- [x] `cli/cmd_verify_apk.*`：薄 wrapper（删本地 8 项实现，~1300 行 → ~200 行）
- [x] `tests/packaging/*`、`tests/cli/*`：对照测试 + 新夹具（packaging 131/131，cli 66/66）
- [x] 全量 `tests/run_all.py` 全绿：**1519 passed, 0 failed, 0 skipped**
  （基线 1397；+122 含 W7/W8/W9 三组树上未提交工作；分项 packaging 131、cli 66、
  manifest 109、binding 83、dex 218、native 566、runtime 255、其余全绿）

## 内迁前金样（旧版 tiecc，`/tmp/w8-golden/`，夹具由 `tests/cli/make_fixtures.py` 现场生成）

非 verbose（逐行，9 项变 8 项后见对照节）：

```
good:        zip ok, v1 ok, v2 ok, v3 ok, .so对齐 ok, .so动态依赖 ok, Manifest ok, dex与hasCode ok → PASS rc=0
tampered:    zip FAIL, v1 FAIL, v2 FAIL, v3 FAIL, .so对齐 ok, .so动态依赖 ok, Manifest ok, dex与hasCode ok → FAIL rc=1
no_signature: zip ok, v1 FAIL, v2 FAIL, v3 FAIL, 其余 ok → FAIL rc=1
with_dex:    前 7 项 ok, dex与hasCode FAIL → FAIL rc=1
misaligned:  .so对齐 FAIL, 其余 ok → FAIL rc=1
bad_libname: Manifest FAIL, 其余 ok → FAIL rc=1
not_a_zip:   仅 [verify] zip 结构：FAIL 一行 + verify-apk: FAIL → rc=2
```

verbose 明细（旧版，逐字）：
- zip ok：`5 个条目，CRC 全过，无重名`（no_signature 为 `2 个条目`，with_dex 为 `6 个条目`）
- v1 ok：`全部条目摘要与 MANIFEST.MF 一致，.SF 摘要一致，.RSA 结构正常（RSA 验签跳过，待打包组，见 D-CLI-7）`
- v2 ok：`content digest 一致（SHA-256）；签名者证书指纹前 16 位：<16 hex>（RSA 验签跳过，待打包组，见 D-CLI-7）`
- v3 ok：`摘要与 v2 一致且与内容重算一致（RSA 验签跳过，待打包组，见 D-CLI-7）`
- .so 对齐 ok：`1 个 .so，数据偏移均按 4096 对齐（lib/arm64-v8a/libgreeting.so）`
- .so 动态依赖 ok：`无 libc.so.6 / GLIBC_* 引用（lib/arm64-v8a/libgreeting.so）`；tampered 例外：`无动态依赖需要检查`
  （篡改字节打在 .so 首字节，`elf_machine != 183` 被跳过）
- Manifest ok：`package=com.example.greeting，minSdk=26，targetSdk=35，主 Activity 存在，lib_name=greeting`
- dex 与 hasCode ok：`hasCode=false，包内无 classes.dex`
- FAIL 明细：zip `条目 lib/arm64-v8a/libgreeting.so CRC 不一致`；v1 `条目 lib/arm64-v8a/libgreeting.so 的 SHA-256 摘要与 MANIFEST.MF 不一致`；
  v2 `content digest 与 v2 块内摘要不一致`；v3 `v3 摘要与内容重算摘要不一致`；.so 对齐 `.so 数据偏移未按 4096 对齐：lib/arm64-v8a/libgreeting.so（偏移 4095）`；
  Manifest `android.app.lib_name 指向的 .so 不在包内：lib/arm64-v8a/libother.so`；dex 与 hasCode `hasCode=false 但包内有 classes.dex`；
  no_signature：v1 `缺 META-INF/MANIFEST.MF`、v2/v3 `缺 APK Signing Block`；not_a_zip：`找不到 EOCD，不是 ZIP 文件`

## 裁决与设计歧义（按设计提案做，记下来）

1. **v2/v3 RSA 验签已在第 1 阶段的 packaging 里**：`src/packaging/apk_verify.cpp` 的 V-S2/V-S3
   自 `d9f10ff`（第 1 阶段）起就调 `rsa_verify_pkcs1_sha256` 验 `signed_data`，第 1 阶段设计
   §1925–1926 行也明文写 V-S2“验 RSA 签名（公钥验签）”。第 2 阶段设计 §6.7
   “v2/v3 仍只做摘要对照”与此不符。W8 **不新增、不拆除**（S2-S7：不碰第 1 段通过项；
   拆除会弱化已验证行为）；P2-7 的“延后”理解为“W8 不新做 CLI 侧的 v2/v3 验签”。
   W8 新做的只是把 v1 RSA（packaging 已有）经内迁带进 CLI 路径，并给 v1 RSA 失败单独立码 PKG-449。
2. **PKG-449 的分界**：V-S1 内，摘要/缺文件/结构缺失 → 沿用 PKG-441；进入 PKCS#7/RSA 段后的失败
   （PKCS#7 解析失败、证书公钥解析失败、RSA 验签失败）→ PKG-449（设计 §6.7 两种文案都归此码）。
3. **V-S6 无设计码**：设计附录只给了 446/448/449；V-S6（.so 动态依赖）失败在旧 CLI 里本无诊断码。
   W8 新增 **PKG-450**（内存内自验 V-S6 失败），因 `build_apk` 的自验失败必须至少带一条诊断
   （否则 driver 会把空 APK 当成功写盘），且 446 已占（dex 对齐）、447 已预留（v2/v3 验签，第 3 段）。
   记为设计缺口，W13 汇总时请总协调员确认是否保留此码。
4. **V-S7 的诊断码按原因分**：dex 未 4 对齐 → PKG-446；native 方法在 .so 缺失 → PKG-448；
   载体类缺失 → MFT-341（与 C4 同码，产物侧对照）；hasCode 不一致 → MFT-342（与 C9 同码）；
   引用计数超限 → TD-D-102/103；DEX 结构自验失败 → TD-D-115（`dex_verify.*` 的码，原样透传）。
5. **无签名 APK 的判定**：ZIP 内既无 `META-INF/*.SF/.RSA`、又无 APK Signing Block
   → 未签名，V-S1/V-S2/V-S3 记 `skip(未签名)`；任一签名材料存在但不全/损坏 → FAIL。
   旧夹具 `no_signature.apk` 按 S2-N29 改为 skip + 其余项通过 → rc 0（旧期望 FAIL 作废，见对照节）。
6. **V-S7 载体类判定**：主 Activity 名为 `<package>.TieDirectActivity` 时，要求该类在 DEX 的
   `class_defs` 里出现；主 Activity 为 `android.app.NativeActivity` 时不要求载体类
   （问候程序无 DEX 时该行记 skip）；其余主 Activity 名由 V-S5 先拦，V-S7 不重复判。
   `TieDirectReceiver` 不强制要求（只在用到广播时才生成）。
7. **V-S7 结构自验用 `dex_verify::verify_dex_bytes`**（独立校验，自带 opcode 表，与发射器零共用，
   D-INT-30 合规：V-S7 不引入第三张 opcode 表，也不复用发射器的表；W8 新增的 DEX 元数据读取器
   只读方法元数据（类名/方法名/access_flags），不解码指令，不含 opcode 表）。
8. **`--cert` 不存在**：CLI 只有 `--keystore` / `--key-alias`（alias 即选证书条目）。
   CLI-302 判 `--no-sign` 与 `--keystore` / `--key-alias` 任一同用；检查点放在 release 检查之前
   （更具体的冲突优先），退出码 2。
9. **packaging 测试的 `.so` 须换 NDK 链产物**：`tests/packaging` 的 `app_so` 是宿主 gcc 产物
   （D-INT-24 阴性对照本身就断言它含 `libc.so.6`），V-S6 进 `verify_apk_bytes` 后，
   `build_apk` 自验会把它判 FAIL。故 §11/§17 的 `build_apk` 改用同一测试里已建的 NDK 产物
   `seam_so`（`linkObjectsToSharedLibrary`，DT_NEEDED 只有 `libc.so`）；`app_so` 保留作 V-S6
   阴性对照与 D-INT-24 检测器用例。
10. **packaging 测试的 fake DEX（448 个 0 字节）须换真 DEX**：V-S7 结构自验会判它 FAIL。
    §17/§17b 改用 `emit_dex_bytes` 手工合成的 CarrierSet
    （类 `com.example.test.TieDirectActivity`，无 native 方法——PKG-448 不触发；
    结构自验与载体行均通过）。`tests/packaging/run_tests.py` 增编 `dex_emit.cpp` /
    `dex_debug.cpp` / `dex_verify.cpp`。
11. **CLI 夹具 v3 maxSdk**：`make_fixtures.py` 写 v3 `max_sdk=35`，而 packaging V-S3
    要求 `26 / 0x7fffffff`（tiecc 自身签名器即写此值）。夹具须与签名器一致，改夹具为
    `0x7fffffff`（不是改 V-S3——V-S3 的口径是第 1 阶段已验证的）。
12. **DEFLATE 真压缩**：夹具 AXML 用 zlib 真压缩（level 6），而 packaging 的
    `inflate_stored_blocks` 只认 stored 块；tiecc 自身产的 APK 全是 stored 块，
    但旧 CLI（编入 zlib）能验外部真压缩 APK。内迁不得悄悄丢此能力：`zip_writer.*`
    新增 zlib 感知的 `inflate_entry_data()`（有 zlib 时走 zlib，无 zlib 时退回 stored 块；
    无 zlib 且遇真压缩条目时按旧 CLI 口径记 skip，不判 FAIL）。
    `src/packaging/CMakeLists.txt` 增 `find_package(ZLIB)`；`tests/packaging/run_tests.py`
    探针式决定是否加 `-DTIECC_HAVE_ZLIB -lz`。
13. **--no-sign 不建调试密钥**：`runBuild` 里 `ensureDebugKeystore` 与 `Packaging::build_apk`
    的密钥段在 `!sign` 时全部跳过；产物为未签名 ZIP；`build-apk` 成功后打警告行
    `warning: unsigned APK cannot be installed (use --no-sign only for inspection)`（stderr）。

## 内迁对照（新旧输出差异清单，cli 套件据此断言）

- 非 verbose：除以下两点外逐字节一致——(a) 新增第 9 行 `[verify] DEX 载体类：<ok/FAIL/skip>`；
  (b) `no_signature.apk` 的 v1/v2/v3 由 FAIL 改 skip，且总结果由 FAIL 改 PASS（rc 1→0，S2-N29）。
- verbose：除 (a)(b) 外，v1/v2/v3 的 ok 明细去掉 `（RSA 验签跳过，待打包组，见 D-CLI-7）`
  （功能已实现，旧文案成假话）；其余明细逐字沿用旧版措辞（V-S4/V-S5 的 FAIL 文案已按旧版对齐，
  V-S1/V-S2/V-S3 的 FAIL 文案中与旧版 1:1 对应的也已对齐，见实现）。
- `with_dex.apk`（假 DEX：`dex\n039\0` + 零字节）：第 8 行 FAIL 不变（hasCode 先于对齐判，
  明细 `hasCode=false 但包内有 classes.dex`，与旧版一致），第 9 行新增
  skip（`hasCode=false，载体类未核对`）。

## 内迁中挖出的真问题（均已修，见实现）

14. **D-INT-32：证书解析器只认 v1 证书**：`signer.cpp` 的 `parse_cert_pubkey` 与
    `build_pkcs7_signed_data` 的 TBS 读取点都假定序列号紧跟 TBS（tiecc 自签证书是 v1，
    无版本字段），openssl/keytool 的 v3 证书带 `[0]` 版本字段，解析必败，V-S1/V-S2/V-S3
    全灭。修：`SkipTbsVersion()` 跳可选 `[0]`；同时 `parse_cert_pubkey` 的失败文案与
    PKCS#7 结构失败拆开（后者含 detached 内容情形，见 17）。
15. **`VerifyItem` 第一行状态被第二行带偏**：V-S4/V-S7 各背两行打印，`passed` 是两行
    的与；wrapper 用 `passed` 印第一行，导致“zip ok 但 .so 未对齐”时 zip 行误印 FAIL，
    “dex 行 ok 但载体类缺失”时 dex 行误印 FAIL。修：`VerifyItem` 增 `first_passed`，
    `add`/`add2` 与 5 处手工构造点分别填第一行状态；wrapper 第一行改读 `first_passed`。
16. **CLI-301 的提示行永不显示**：`cmd_build.cpp` 的 `printCliError` 调
    `printDiagnostic(d, false)`，hint 只在 verbose 时印；§7.1 要求提示默认可见
    （`main.cpp` 即用 `true`）。修：`cmd_build.cpp` 改传 `true`，CLI-301 的
    “已知能力名：notify, wifi-scan, tts, webview”才打得出来。
17. **夹具 `.RSA` 是 detached PKCS#7**：本机 openssl 3.0.13 的 `cms -sign`
    默认不内嵌 content（contentInfo 只有 OID），tiecc 解析器只接受内嵌形态（第 1 阶段
    已验证的形态）。修：`make_fixtures.py` 改用 Python 自建 PKCS#7（内嵌 .SF、
    authAttrs 三项、UTCTime 固定 1980-01-01，签名走 `pkeyutl -sign`），与
    `signer.cpp` 的写出形态一致；`openssl cms` 不再用于夹具。
18. **夹具 v2/v3 的 public_key 被包了两层 Lp**：`build_v2_value`/`build_v3_value`
    写 `lp32(spki)` 再进 signer 拼装的 `lp32`，`ParseSigner` 的 SPKI 比对必败。
    修：夹具只写原始 SPKI，一层 Lp 由拼装处给（与 tiecc 签名器 `AppendLp` 一致）。
19. **夹具 AXML 是 UTF-8 字符串池**：`read_axml` 明确拒绝 UTF-8 池，tiecc 写出器只写
    UTF-16 池。修：夹具 `string_pool` 改 UTF-16（u16 码元数 + UTF-16LE + u16 NUL，flags=0）。
20. **D-INT-33：`JniExportName` 的转义顺序错了**：先把 `/` 转 `_` 再把全部 `_` 转义为
    `_1`，分隔下划线也被转义，查 `Java_com_1example_1...`，PKG-448 永真。修：按
    `carrier_templates::jni_export_name` 的单遍规则（`_`→`_1`、`/`.→`_` 同遍处理）。
21. **V-S5 文案的权威是旧 CLI，不是第 1 阶段 packaging**：两者在“主 Activity 缺失”
    一处措辞不同（旧 CLI：`主 Activity 缺失（无 MAIN + LAUNCHER 的 activity）`；
    第 1 阶段 packaging：`缺少 MAIN/LAUNCHER 的主 Activity`）。迁移按旧 CLI，
    packaging 套件 §17b 的期望随之改旧 CLI 文案。
22. **V-S7 检查顺序**：hasCode 判在对齐判之前（旧 CLI 顺序；`with_dex.apk` 的金样
    证明：既未对齐又 hasCode 不符时旧版报 hasCode 明细）。

## 未决问题

- 需总协调员确认：PKG-450 是否保留（见裁决 3）；设计 §6.7“v2/v3 只做摘要对照”与
  第 1 阶段代码/设计（V-S2 验 RSA 签名）的矛盾（见裁决 1），W13 汇总。
- 全量已全绿（1519/1519，`/tmp/w8-fullrun.log`），无新增未决。
