# TieDirect（结绳直编）

方向：以结绳语法语义为前端，经一套有类型 IR 直出 AArch64 .so + 直接 DEX，不转译任何源码，独立新线。

- 设计：`docs/TIEC-DIRECT-COMPILER-DESIGN.md`（523 行，§0–§9）
- 分叉（用户 2026-12-01 定，取推荐项）：F1 A 以 B 先行、F2 A、F3 A、F4 A、F5 A
- 铁律：不改 `~/workspace/projects/Aster` 及 AsterUI-cn-s1s2、系统能力第 0/1 段、结绳插件；GPLv3 红线：安卓基本库只学设计，绝不复制、翻译 .t 源码。
- 阶段：第 0 段探针 → 第 1 段前端+IR+原生后端 → 第 2 段 DEX 第 1 阶段+权限流 → 第 3 段 @code 完整版+DEX 扩展+multidex+资源 → 第 4 段 IDE 服务+增量/并行+标准库重写+协程。每阶段交付后等用户点头。
