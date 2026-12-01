# C 路偏差登记（绑定 + Manifest + 打包/签名/链接）

第 1 阶段 C 路（`src/binding/`、`src/manifest/`、`src/packaging/`、
`tests/binding/`、`tests/manifest/`、`tests/packaging/`）与设计文档
（`docs/TIEC-DIRECT-COMPILER-DESIGN.md`、`stage1/STAGE1-DESIGN.md`）
的全部偏差。分两类：**设计时已定的偏差**（D-C1–D-C18）与
**测试中发现并修复的实现 bug**（D-C19–D-C24，修在 C 路自己的文件内）。

## 设计时已定的偏差

- **D-C1（binding）**：私有成员保留在绑定表内（以 `access_flags` 标记），
  不做可见性检查；可见性是 sema 的职责（设计 §5.4）。
  synthetic/bridge 成员仍在加载时丢弃。
- **D-C2（binding）**：`.d.t` 成员无 `@输出名`/`@TiecodeMethod` 时，
  用中文名原文当 Java 名匹配（覆盖“`.d.t` 直接写 Java 名”的文件）。
- **D-C3（binding）**：第 1 阶段强制**全局**中文成员名唯一，
  因为 §5.4 的反向索引是扁平的；按类限定的索引须改索引结构。
- **D-C4（binding/packaging）**：CRC-32/IEEE 在 `binding/hash_util.h`
  与 `packaging/hash_util.h` 各有一份相同实现，因为 `common/crypto.h`
  尚无 CRC-32；W1 补上后合入 common。
- **D-C5（linker）**：驱动缝 `linkObjectsToSharedLibrary(objects, opts, diags)`
  没有运行时参数，运行时按 `TIEDIRECT_RUNTIME_C` 环境变量 →
  `src/runtime/td_runtime.c`（相对当前目录）的顺序发现；两者皆无时，
  仅当某 `.o` 存在未定义的 `td_*` 符号才报 PKG-433，否则无运行时链接。
  主 API `link_objects(objects, config, opts, diags)` 接受显式
  `runtime_c_path`，缺失即 PKG-433（任务原文要求）。
  建议后续把运行时参数补进缝签名（LNK-1 选项 (b)）。
- **D-C6（manifest）**：`so_name` 为空时回退到包名最后一段；
  驱动应显式把 `so_name` 设为输出名。
- **D-C7（signer）**：TIEKEY1 密钥库的 XOR 掩码只是混淆，
  不是基于口令的加密；文件本身 0600。JKS/PKCS#12 第 1 阶段不可读
  （PKG-423）。Debug 密钥 RSA-2048，首次生成约 15–20 秒
  （两个 1024 位素数），生成一次后复用。
- **D-C8（zip_writer）**：DEFLATE 编码只发 stored 块（合法 DEFLATE、
  确定性输出），不是设计 §6.5 写的 level 6 压缩。APK 体积略大，
  换取无压缩器依赖与逐字节可复现。
- **D-C9（packaging）**：`artifact.h` 在本地定义
  `ObjectFile`/`SharedLibrary`，packaging 暂不链接 backend-aarch64；
  后端落盘后再接。
- **D-C10（linker）**：`-llog` 只在交叉工具链提供 `liblog.so` 时才链
  （用 `<驱动> -print-file-name=liblog.so` 探测）。D-INT-24 起，
  APK `.so` 走 NDK clang（r27c），探针命中 sysroot stub，`-llog`
  已正常链入；控制台可执行文件与显式 `link_objects` 单元测试仍
  走宿主交叉 gcc（无 sysroot），不带 `-llog`。
- **D-C11（manifest）**：AAR 的 `AndroidManifest.xml` 同时接受
  二进制 AXML 与纯文本 XML——真实夹具 AAR（appcompat-1.3.1 等）
  发的都是纯文本 manifest。
- **D-C12（manifest_check）**：C1 审计的是**合并后**的权限/queries
  集（或生成的 AXML），不是源码层；只审源码层会对每个能力都误报。
- **D-C13（binding）**：`.d.t` 的具体行语法由本路定义（见
  `src/binding/dt_parser.h` 头注释），公开仓库里没有 `.d.t` 实例。
- **D-C14（linker）**：`linker.h` 的 `LinkOptions` 与 `driver.h` 的
  副本字段逐字节相同（ODR 兼容）；集成时必须删 `driver.h` 的副本，
  改为 `#include "packaging/linker.h"`。`packaging.h` 不得 include
  `linker.h`（否则同一 TU 内两份定义重定义）。
- **D-C15（signer）**：PKCS#7 `signingTime` 固定为 1980-01-01
  （字节可复现构建）；证书有效期用真实当前时间（30 年，
  ≥2050 年用 GeneralizedTime）。
- **D-C16**：实现语言 C++17（设计写 C++20，上级任务定 C++17）。
- **D-C17（linker）**：GNU ld 没有 `--gc-keep` 标志；GC 根改用
  `-Wl,-u,<符号>` 实现（等效：强制符号为未定义即成 GC 根），
  默认根为 `ANativeActivity_onCreate`/`main` 加 `opts.gc_keep`。
- **D-C18（signer/apk_verify）**：v2/v3 签名覆盖的 `signed_data`
  是**去掉 4 字节长度前缀**的内容（AOSP signer/verifier 的做法：
  双方都在签名前先剥前缀）。
- **D-C19（r_table，测试发现的 bug，已修）**：R.txt 的 `int` 值
  除 `0x…` 十六进制外也接受纯十进制。真实 AAR 的 R.txt 大量用
  十进制（styleable 属性下标，如 `int styleable ActionBar_background 0`；
  appcompat 1682 行里 434 行是十进制），旧实现只认 `0x…`，
  在第 1207 行报 BND-152，整个 AAR 加载失败。
- **D-C20（descriptor，测试发现的 bug，已修）**：
  (a) `EraseSignature` 之前把类型变量一律擦为 `Ljava/lang/Object;`；
  按 JVMS，类型变量的擦除是其**最左 bound**（如
  `<T:Landroid/view/View;>(I)TT;` → `(I)Landroid/view/View;`）；
  现解析前导 `<…>` 形式类型参数段并记录 bound（含 bound 引用更早
  类型变量的情形）。(b) 内部类后缀 `Outer<TK;TV;>.Inner;` 之前被
  整个丢掉，现按 JVMS 擦为 `Outer$Inner;`。
- **D-C21（class_file，测试发现的 bug，已修）**：javac 给枚举
  构造器写 `Signature=()V`，而其描述符是 `(String;I)V`
  （两个合成参数不在泛型签名里）。BND-118 一致性检查对枚举
  构造器（`ACC_ENUM` 类的 `<init>`）豁免；其余方法照常检查。
  （实测：`InspectableProperty$ValueType`、`RestrictTo$Scope`。）
- **D-C22（axml，测试发现的 bug，已修）**：AXML 写器把起始元素块
  的 `attributeStart` 写成 20（那是 `attributeSize`），正确值是
  36（块头长度）。读器按 36 读属性，错位后报“属性值大小非法”
  （MFT-312），`write_axml` → `read_axml` 往返失败，
  连带 `generate_manifest_axml` 的写后重读自检也失败。
- **D-C23（capabilities，测试发现的 bug，已修）**：
  `capabilities.def` 的 `tts` 行是裸 `queries …` 右侧（无权限），
  但解析器只接受 `; queries …` 尾部，于是把整行当成一条名为
  `queries intent:…` 的权限。解析器现接受裸 `queries` 形式，
  `.def` 头注释已同步说明两种形式。
- **D-C24（binding_table，测试发现的 bug，已修）**：MR-JAR 选择
  之前对 `N > 8` 的版本化条目完全不报 BND-194（设计验收行明确要求
  “N=9 条目被跳过且有警告 BND-194”）。现扫描 `META-INF/versions/`
  条目，`N > 8` 即记 `skipped_higher` 并报 BND-194；同时修了
  `ChooseMrEntry` 内找到候选后 `return best` 直接返回、跳过末尾
  警告发射的问题（改为 `break` 落到统一出口）。

## 其余实现说明（非偏差，仅记录）

- v3 签名块：minSdk 26、maxSdk `0x7fffffff`，key rotation 信息
  第 1 阶段为空；v3 复用 v2 的 content digest。
- 第 1 阶段无 `.dex`，不写空 `classes.dex`；`--page-size` 只支持
  4096/16384；ZIP 不用 ZIP64（>4 GiB 报 PKG-402）。
- `strip` 用 `--strip-unneeded`（去局部符号，留动态符号与 `.debug_*`）。
- v1/v2/v3 签名只由自研校验器验证，未经 `apksigner`/dexdump/ART
  校验（宿主无这些工具）。
- 链接用子进程驱动 `aarch64-linux-gnu-gcc`（任务定为第 1 阶段
  实现方式）；临时 `.o` 用后删除；根符号缺失报 PKG-432。
- 密码只从 `--keystore-password-file` 或 `TIECC_KEYSTORE_PASSWORD`
  环境变量来，绝不走明文 CLI 标志；密码文件权限检查（≤0600，
  否则 PKG-491 警告）由 CLI 层做，`Packaging` 只接收已解析的口令。
