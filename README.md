# TieDirect（结绳直编）

方向：以结绳语法语义为前端，经一套有类型 IR 直出 AArch64 .so + 直接 DEX，不转译任何源码，独立新线。

- 设计：`docs/TIEC-DIRECT-COMPILER-DESIGN.md`（523 行，§0–§9）
- 分叉（用户 2026-12-01 定，取推荐项）：F1 A 以 B 先行、F2 A、F3 A、F4 A、F5 A
- 铁律：不改 `~/workspace/projects/Aster` 及 AsterUI-cn-s1s2、系统能力第 0/1 段、结绳插件；GPLv3 红线：安卓基本库只学设计，绝不复制、翻译 .t 源码。
- 阶段：第 0 段探针 → 第 1 段前端+IR+原生后端 → 第 2 段 DEX 第 1 阶段+权限流 → 第 3 段 @code 完整版+DEX 扩展+multidex+资源 → 第 4 段 IDE 服务+增量/并行+标准库重写+协程。每阶段交付后等用户点头。

## 构建（第 1 阶段）

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build        # 各模块套件 + CLI（55 例）+ e2e
# 或直接跑聚合脚本（不依赖 CTest）：
python3 tests/run_all.py build/tiecc
```

要求：CMake ≥ 3.28、C++17 编译器、`-Wall -Wextra -Werror`（0 警告）；
zlib 可选（有则 DEFLATED 条目全验，无则 verify-apk 对 DEFLATED 条目报 skip）。
版本格式：`tiecc 0.0.1-dev (IR v1, <git 短哈希>)`，见 `tiecc --version`。

## 命令（`tiecc --help` 看全表）

```sh
tiecc new <工程名> --apk [--language zh|en] [--path <目录>] [--no-git]
tiecc build [--project <目录>] [--out <目录>]          # 原生 .so/可执行文件
tiecc build-apk [--project <目录>] [--out <目录>] [--release --keystore <文件> --key-alias <别名>]
tiecc diagnose <文件或目录> [--json]                   # 只报首错
tiecc verify-apk <apk> [--verbose]                     # 盘上复核：ZIP/v1/v2/v3/.so 对齐/AXML/dex
tiecc complete                                          # 桩：第 4 阶段交付
```

问候示例：`examples/greeting/`（`tiecc build-apk --project examples/greeting`），
最小标准库：`stdlib/活动.t`、`stdlib/文本框.t`、`stdlib/文本.t`（全部自写，
只含最小声明与空方法体）。第 1 阶段报告：`stage1/STAGE1-REPORT.md`。
