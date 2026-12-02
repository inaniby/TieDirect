# W7 NOTES — Manifest 泛化

分支 `stage2-dex-permissions`，基底 f949762（W5/W6，全量 1397/1397）。
本轮只改 `src/manifest/*`、`tests/manifest/*` 与本文件，**不提交、不推送、
不改 `stage2/STAGE2-REPORT.md`、不改 `src/cli/*`、不改 `src/packaging/*`、
不改 `src/binding/*`**。版本仍 `0.0.1-dev`。

> 注意：写本文件时，同一工作树内 W8 组（`src/packaging/apk_verify.*` 等）
> 与 W9 组（`src/binding/android_jar.*`）正在并行改动，且 W8 的中间态使
> 主树 `tiecc` 构建失败（`apk_verify.cpp:537` 等 `fail_detail` 不存在，
> 非本轮引入）。为拿到干净的全量数，本轮在隔离 worktree
> `/tmp/tiedirect-w7-worktree`（detached HEAD f949762 + 仅本轮 5 个文件）
> 里另建 `tiecc` 跑全量；`/tmp` 易失，VM 重启后需重建 worktree 与构建目录。

## 改动文件清单

| 文件 | 改动 |
|---|---|
| `src/manifest/manifest_decl.h` | §6.1 新增 `carrier_classes: vector<string>`（DEX 二进制名，斜杠形）、`aar_components_merged: bool`；§6.3 item 4 新增 `icon` / `theme`（空 = 内置默认）；`ManifestComponent` 新增 `has_intent_filter: bool`（只记标志，不存 intent-filter 内容，见“未决问题”）。 |
| `src/manifest/manifest_check.h` | `AarManifestInfo` 扩展 `components` / `uses_features` / `queries` / `app_label` / `app_icon` / `app_theme`；`ManifestCheckInput` 新增 `dex_classes` + `dex_classes_known`（C4）、`project_classes`（C5 的本工程类表）；声明 `merge_aar_manifests()`；C4/C5 注释由“第 2 阶段留待”改为已启用。 |
| `src/manifest/manifest_check.cpp` | `parse_aar_manifest` 两路扩展（见下）；新增 `merge_aar_manifests()`；C1 未知能力名 CLI-011 → CLI-301（附已知名列表）；C5 警告 MFT-392 → 报错 MFT-341（三源：绑定表 / 本工程类表 / carrier_classes，`android.app.NativeActivity` 豁免保留）；C4 启用（MFT-341，无 DEX 类表时记 skip 不静默放过）；C9 未动（W1–W4 已启用）。 |
| `src/manifest/manifest_gen.cpp` | 未知能力名 CLI-011 → CLI-301；`CheckFragmentNode` 加 MFT-343（activity/service/receiver 带 intent-filter 缺 `android:exported`）与 MFT-301（静态 receiver，提示用 `注册广播接收器()`）；发射 `decl.uses_features`（排序去重；`glEsVersion:<v>` 发 int 属性）；icon/theme 取 `decl.icon` / `decl.theme`（空则默认）；组件发射时去重：@附加清单 声明胜过合并进来的同名组件，记警告 MFT-344；合并组件带 intent-filter 缺 exported 即 MFT-343。 |
| `src/manifest/capabilities.def` | 未动（4 行已是唯一表；manifest 侧此前已走 `load_capabilities()`，本轮核实无其他硬编码——见“能力表唯一化”）。 |
| `tests/manifest/test_manifest.cpp` | §6 未知能力名期望 CLI-011 → CLI-301；新增 §11–§16 六组（见“套件结果”）。 |
| `stage2/w7-NOTES.md` | 本文件（新建）。 |

## 套件结果

| 套件 | 结果 | 基线 |
|---|---|---|
| manifest（`tests/manifest/run_tests.py`，含编译 `-Wall -Wextra -Werror`） | **109/109** | 50/50（W5/W6） |
| 全量 `python3 tests/run_all.py <tiecc>`（隔离 worktree，见文首） | **1455 通过、1 失败**（见下） | 1397/1397 |

全量明细（隔离 worktree，`tiecc` 由 `/tmp/tiedirect-w7-build` 产出，构建 rc=0、
0 警告）：backend-aarch64 单元 523/523 + 外部 42/43、binding 53、cli 56、dex 218、
hir 10、ir 35、lexer 7、manifest 109、packaging 108、parser 8、runtime 255、
sema 30、e2e 1，合计 1455 通过。唯一失败是 native 外部段的
`golden disasm.txt matches`：diff 只有一行——objdump 输出首行的绝对路径
（`/tmp/tiedirect-w7-worktree/...` vs golden 内嵌的
`/home/hatch/workspace/projects/TieDirect/...`），是隔离 worktree 路径造成的人工
差异，不是回归（W5/W6 在原路径跑外部段为 43/0；本轮改动不涉后端代码生成，
disasm 其余内容逐行一致）。在原路径跑全量须等 W8 中间态修好后由总协调员复核。

新增 §11–§16（设计 §8.2 要求 manifest 最少新增 6 组，已达）：

- §11 声明表新字段默认值 + 能力表唯一性（已知名恰为 `.def` 4 行、4 个能力名均可生成、CLI-301 文案附已知名列表）。
- §12 AAR 解析扩展：文本 XML（4 组件 / uses-feature 名称+glEsVersion / queries 三种 / application 三属性 / 无 package → MFT-391）与二进制 AXML 同款事实。
- §13 `merge_aar_manifests`：app 优先（冲突 MFT-344 恰一次）、相同声明静默去重、uses-feature/queries 去重、label 留 app、icon/theme 取首个 AAR、`aar_components_merged` 置真、合并结果进生成 AXML；intent-filter 缺 exported 的 AAR 组件 → MFT-343 且不合并。
- §14 C4：载体类在 DEX 类表内通过；缺失 → MFT-341 并点名；未提供 DEX 类表时记 skip、不报错；无载体类（问候形态）通过。
- §15 C5 → MFT-341：未知类报错；本工程类表 / carrier_classes 命中通过；android.jar 存在时框架类命中通过（jar 缺失时 SKIP，与 binding 套件同款可选形态）；片段 MFT-343 三例（activity/service 缺 exported 报错、`exported="false"` 通过）；静态 receiver → MFT-301（文案含“注册广播接收器”）。
- §16 生成时合并行为：uses-feature 排序发射、glEsVersion 发 int 131072、icon/theme 发射、片段组件胜过合并组件（恰一个、同名去重、MFT-344 警告）。

构建：`cmake --build /tmp/tiedirect-s2-manifest --target tiecc` 在 W8 中间态下失败，
与本轮无关（见文首）；隔离 worktree 构建 rc=0、0 警告。
`tests/manifest/run_tests.py` 自带编译 0 警告（`-Werror` 通过）。
全量隔离 worktree 构建与运行日志：`/tmp/w7-build3.log`、`/tmp/w7-runall.log`
（/tmp 易失，仅供本次复核）。

## 能力表唯一化（D-CLI-4 / S2-N28）接线结果

- manifest 侧已完成：`ManifestGen` 与 `manifest_check` 的 C1 都走
  `tiedirect::load_capabilities()`（编译期嵌入 `.def`，不读运行时文件）；
  `src/manifest/` 内除 `capabilities.def` 本身外无任何能力名硬编码（已 grep 核实）。
- 未知能力名诊断码按设计附录 A.6 由 CLI-011 改为 **CLI-301**（manifest 两处：
  `manifest_gen.cpp`、`manifest_check.cpp` C1，均附已知名列表）。
- CLI 侧未动（W8 组所有）：硬编码仍在，见下节。

## CLI 硬编码位置与拟改写法（交 W8 组；本轮只读未改）

位置 1 — `src/cli/options.cpp:234-239`：

```cpp
bool isKnownCapability(const std::string& name) {
  return name == "notify" || name == "wifi-scan" || name == "tts" ||
         name == "webview";
}
std::string knownCapabilitiesList() {
  return "notify, wifi-scan, tts, webview";
}
```

位置 2 — `src/cli/cmd_build.cpp:233-238`（调用点）：

```cpp
for (const auto& cap : bo.capabilities) {
  if (!isKnownCapability(cap)) {
    printCliError("CLI-011", "未知能力名：" + cap,
                  "已知能力名：" + knownCapabilitiesList());
    return 2;
  }
}
```

位置 3 — `src/cli/options.h:36-40`（注释本身已登记 D-CLI-4，称“校验应改读该表”）。

拟改写法（W8 组定夺，仅建议）：

```cpp
// options.cpp：改读唯一表（manifest 侧已提供的加载入口）。
#include "manifest/capabilities.h"
bool isKnownCapability(const std::string& name) {
  std::vector<CapabilityEntry> table;
  Diagnostics diags;  // .def 损坏是编译器 bug（CLI-000），此处只读表
  return load_capabilities(&table, diags) &&
         find_capability(table, name) != nullptr;
}
std::string knownCapabilitiesList() {
  std::vector<CapabilityEntry> table;
  Diagnostics diags;
  if (!load_capabilities(&table, diags)) return "";
  std::string out;
  for (const auto& n : known_capability_names(table)) {
    if (!out.empty()) out += ", ";
    out += n;
  }
  return out;
}
```

并同步两处：

- `cmd_build.cpp:235` 的码由 CLI-011 改为 **CLI-301**（与 manifest 侧一致；设计附录 A.6）。
- `tests/cli/run_tests.py:225` 仍期望 `CLI-011`（CLI 路径先于 manifest 拦截未知能力名，
  故该用例目前仍过）；CLI 改读表后须把该行期望改为 CLI-301。
- 注意 `load_capabilities` 每次调都解析嵌入文本；若 CLI 在意重复解析成本，
  可在进程内缓存一次（manifest 侧目前每次生成都重解析，保持现状即可）。

## 留给总协调员的集成点

1. **`ManifestDecl.carrier_classes` 的来源（C4 的前提）**：驱动未填。
   建议接线位置 `src/cli/driver.cpp`，`emit_dex()` 之后、`generate_manifest_axml`
   之前（`manifest_decl.has_code = !dex.bytes.empty();` 附近，约 390 行）：
   ```cpp
   manifest_decl.carrier_classes.clear();
   for (const auto& c : dex_backend.carriers().classes)
     manifest_decl.carrier_classes.push_back(c.binary_name);  // 斜杠形
   ```
   `DexBackend::carriers()` 已存在（`src/backend-dex/dex_backend.h:36`）。
   未接线前：C4 在管线内恒记 skip（`C4 (no DEX class list)`），不报错、不阻塞。
2. **C4 的 DEX 类表（`ManifestCheckInput.dex_classes` + `dex_classes_known`）**：
   `Packaging` 持有 `dex_bytes_`（`src/packaging/packaging.cpp:57` 附近），但无 DEX
   类名提取器。接线二选一（总协调员定）：(a) `packaging` 调 `backend-dex` 的
   DEX 读者取 `class_defs` 类名（注意 `dex_verify.*` 不得被发射器以外的模块
   依赖的方向问题——读类名只需轻量解析，不必复用 `dex_verify`）；(b) driver
   在 `emit_dex()` 后从 `dex_backend.carriers()` 取类名，经 `Packaging` 新参数
   或 `ManifestCheckInput` 传入。未接线前同第 1 条：C4 恒 skip。
3. **C5 的绑定表与本工程类表**：`Packaging::build_apk` 构造
   `ManifestCheckInput` 时未传 `bindings`（`src/packaging/packaging.cpp:54-58`），
   故 C5 在管线内恒记 skip（`C5 (no bindings)`），MFT-341 目前只在 manifest
   套件内可测。接线：`Packaging` 需新增 `bindings` 入口（driver 持有
   `BindingTable`，见 `driver.cpp` 的 `bindings` 变量）与 `project_classes`
   入口（本工程类表来源建议：sema 的类表；未接线前 app 自有类指向的组件
   会 MFT-341——接线与豁免策略由总协调员定，manifest 侧已按设计三源实现）。
   注意：`Packaging` 构造签名改动归 W8/总协调员，不属 W7。
4. **AAR 清单合并的驱动接线**：`parse_aar_manifest` 与 `merge_aar_manifests`
   目前在管线内无人调用（grep 核实：除 manifest 套件外无调用点；`Packaging`
   的 `input.aar_manifests` 恒为空，故 C3 也只在套件内可测）。AAR 清单来源
   与 `@外部依赖库` 接线（DEP-1）同属 W10；W10 接线时顺序应为：
   解析各 AAR 清单 → `merge_aar_manifests(&manifest_decl, ...)` →
   `generate_manifest_axml` → `run_manifest_checks`（`aar_manifests` 仍供 C3）。
   `merge_aar_manifests` 的调用点建议在 driver（manifest 生成之前）。
5. **`--verbose` 的一行**：设计 §6.1 要求 `aar_components_merged` 置真后供
   `--verbose` 打印一行。打印点在 driver（CLI），W8/总协调员处理；
   manifest 侧只置标志，不打印。
6. **C9 已启用，不动**：`manifest_check.cpp` 的 MFT-342 双向一致检查是 W1–W4
   集成时提前启用的，本轮未改；全量回归里 C9 阴性对照仍在 packaging 套件。

## 设计歧义处理（按设计提案做，已记录）

- **MFT-344 的触发条件**：设计 §6.3 item 1 称同名组件“丢弃并记警告”，附录 A.4
  称“声明不一致”时警告。本轮按附录 A.4 的精确含义：同名且声明（kind/属性/
  intent-filter 标志）相同 → 静默去重；同名但不一致 → 警告 MFT-344。
  若总协调员定为“同名即警告”，改 `merge_aar_manifests` 内一处分支即可。
- **MFT-343 的 provider**：设计只列 activity/service/receiver，provider 不带
  intent-filter，故不检查 provider。
- **静态 receiver（MFT-301）**：只拦 `@附加清单` 片段/结构化节点；AAR 合并进来的
  receiver 组件不受此限（AAR 的 receiver 是第三方声明，不是 app 的静态声明）。
- **`uses_features` 的发射位置**：设计只说合并，未写发射位置。本轮按常规清单顺序
  发在 uses-permission 之后、queries 之前；`BasicDecl` 的 uses_features 为空，
  golden `manifest-basic.txt` 不受影响（已验证）。
- **AAR 组件的 intent-filter 内容不保留**：只保留 `has_intent_filter` 标志
  （供 MFT-343）；intent-filter 的 action/category 内容合并未在 §6.3 列出，
  本轮不做——AAR activity 若靠 intent-filter 触发，合并后会丢该过滤器，
  属已知缺口，见“未决问题”。
- **CLI-301 与 CLI-011 并存期**：manifest 路径已报 CLI-301，CLI 路径（先拦截）
  仍报 CLI-011；两者在 W8 改完 CLI 后统一为 CLI-301。`tests/cli/run_tests.py:225`
  在过渡期内仍期望 CLI-011，是有意的（见上节）。

## 未决问题

1. AAR 组件 intent-filter 子元素内容（action/category/data）合并未做（见上节）；
   若第 3 段前有 AAR 依赖 intent-filter 触发，需补。
2. `merge_aar_manifests` 的 app 侧冲突检测覆盖 `decl.components` + `decl.raw_nodes`；
   `@附加清单` 未解析的 fragments（字符串形态）在合并时不可见，冲突在生成时
   由发射去重 + MFT-344 兜底（§16 已测），但合并期不报——可接受，记录在此。
3. `glEsVersion` 的文本形态（如 `"0x00020000"`）在发射时按 `stoi(_, 0)` 转 int；
   非法值回落为字符串属性，不报错——AAR 侧脏数据时的行为，总协调员可定是否收紧。
4. 全量数已补（见“套件结果”）：1455 通过 + 1 个人工路径差异失败（native 外部
   disasm golden），在原路径复核后应为全绿。
5. 真机验证：本轮全是主机可测内容（清单合并/自查/诊断码），无真机项；
   端到端真机验证（V1–V7）归 W12。
