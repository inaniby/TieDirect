# 独立校验器真机验证 V-VER-DEV（2026-12-11）

> 目的：校验器判 PASS 的包，在真机上确实能跑；验证校验器的 verdict 与真机现实一致。
> 校验器本身不替代真机门禁（S4-V-N7：校验器通过 ≠ 真机通过）。这是校验器第一次上真机对表。
> 校验器：`verifier-design` 分支，`tools/verifier/td_verify.py`（尖 `59e6239`）。

## 校验器 verdict（先说结论，再说全量跑的已知 FAIL）

### 回归口径（判 PASS 的依据）

`python3 tools/verifier/fixtures.py` 全回归 **36 项全 PASS，exit 0**（2026-12-11 重跑）：

- V-REG-1 新包 13 个：在 scope E 内 **全部 PASS**（E3a/E3b/E6/E8 全过；greeting、permission 是 E3c 而非 E3b）。旧包 294b238 在 scope E 内 FAIL E3a、E3b（或 E3c）、E6、E8，符合预期。
- V-REG-2 新包 1 个：在 scope A 内 **全部 PASS**（A1 在 9 个元素上全过）。旧包 01d9482 在 scope A 内 FAIL A1 ×3，符合预期。S1 正向对照 A1 PASS ×9。

### 全量跑的 verdict（诚实记录：全量跑不干净，但 FAIL 全是已登记的已知项，无意外）

全量跑（`td_verify.py <apk>`，不加 `--checks`）时，14 个新包的 exit 均为 1，FAIL 集如下——**全部落在 `fixtures.py` 登记的 `known_other` 内，无范围外 FAIL**（D1/Z2 现已 PASS：本机 java 已恢复，OpenJDK 21）：

| 包 | 全量跑 FAIL 集 | 原因（已登记，非包缺陷） |
|---|---|---|
| V-REG-1 新包 13 个 | A1、A2、A4、A6、R1、R2、R3、R4（d75 无 A4） | 清单仍是属性排序修法前的（V-REG-2 那 bug 的时代），且包里无 arsc |
| V-REG-2 新包 | E1、E2 | `.so` 是 NDK 链的（图标包建于自写链合入前）：LOAD 对齐 0x1000（自写链要 0x4000）、VERNEED 存在、NEEDED 含 libdl.so |

**A1 FAIL 对应真机行为**：V-REG-1 新包的清单属性未排序，设备解析器查不到 label/icon——真机上图标/标题就是机器人 + 包名，属预期（见下“图标/label 不看”）。这正是校验器 A1 要抓的；真机上看到机器人 + 包名，反而与校验器 verdict 一致。

## 包（以此为准）

### 本轮测的 12 个（V-L-4 包，校验器 scope E 判 PASS，真机尚未测）

都在 `~/workspace/vl3-dual/postfix-rebased/apks/`，尖 `ac9c55e`（RELATIVE 加数重复修法后重打）。SHA/字节数与 `fixtures.py` 登记逐项一致（已核）。

| 包 | 字节数 | SHA-256 前缀 | Android 包名 |
|---|---|---|---|
| `bridge-self-d3edac3.apk` | 209969 | `2fd39fc0…` | `com.example.bridgedemo` |
| `bridge2-self-d3edac3.apk` | 225795 | `4821d9af…` | `com.example.bridge2demo` |
| `taskgroup-self-d3edac3.apk` | 198893 | `fb606bec…` | `com.example.taskgroupdemo` |
| `coro-self-d3edac3.apk` | 184912 | `036e0bbe…` | `com.example.corodemo` |
| `d75-self-d3edac3.apk` | 185382 | `68eef2fc…` | `com.example.d75demo` |
| `notify-self-d3edac3.apk` | 180306 | `d17b2790…` | `com.example.notifydemo` |
| `ttsstop-self-d3edac3.apk` | 186863 | `5b69eb98…` | `com.example.ttsstopdemo` |
| `code-a-self-d3edac3.apk` | 170372 | `10d398b3…` | `com.example.codeademo` |
| `greeting-self-d3edac3.apk` | 155465 | `6489675d…` | `com.example.greeting` |
| `overlay-self-d3edac3.apk` | 168407 | `f2a28015…` | `com.example.overlaydemo` |
| `permission-self-d3edac3.apk` | 167977 | `ca1aca20…` | `com.example.permissiondemo` |
| `tts-self-d3edac3.apk` | 170870 | `1ca663da…` | `com.example.ttsdemo` |

完整 SHA 见 `tools/verifier/fixtures.py` 的 `_V_REG_1_PAIRS`（已核对 13/13 一致）。

### 对照（已真机通过，不必重测）

| 包 | 字节数 | SHA-256 前缀 | 真机结果 |
|---|---|---|---|
| `webview-self-d3edac3.apk`（V-L-4 第 13 个） | 186289 | `3799c13c…` | 已过（`test-log_230`，2026-12-10 22:42） |
| `out-native-custom.apk`（V-REG-2 新包，图标修法包） | 275037 | `fa1cabf5…` | 已过（`test-log_229`，2026-12-10 22:35） |

注意：webview 包与图标包同为 `com.example.webviewdemo`，两者都是对照、都不必重测，不存在同时装的冲突。

## 通用做法（与 V-L-4 相同，见 `stage3/W12-TEST-INSTRUCTIONS.md` §“自写链接器真机验证 V-L-4/V-L-5”）

1. 先卸载手机上现有的同包名演示：`adb uninstall <包名>`（上表），再用 adb 装：`adb install -r <apk>`（不要用文件管理器点“直接安装”——那是旁路，会绕过系统验签）。
2. 启动应用，按各演示的步骤页走完既定步骤；抓应用私有 `test-log.txt` 与 `adb logcat -d -s TieDirect`；有画面变化的项截图。
3. **过：各演示既定验证项的行为与 NDK 链包一致**（同一屏幕、同一 log 行）。任何差异（崩溃、步骤卡住、log 缺行/多行、屏幕不对）都算没过，贴关键 log 行与截图。
4. **链接器专盯项（12 个包全适用）**：能装、能启动、无崩溃（B-1 回归主 gate——修法前旧 `.so` 在 qemu 下 dlopen 即 SIGSEGV）；log 里无 `dlopen failed` / SIGSEGV / `cannot locate symbol`；步骤正常步进、`test-log.txt` 有记录。
5. **T1 专盯（init/fini 缺省）**：自写链包 `.init_array`/`.fini_array` 各 0 条目（NDK 链 2 条目）——应用仍须正常加载运行（LSE 检测走 LL/SC 回退，无可观测差异为过；若加载慢、启动崩或功能异常即没过，贴 log）。

## 图标/label 不看（重要）

12 个 V-L-4 包建于自写链 `f84913e`，图标修法在其后才合入，**不含图标修法**。因此真机上这 12 个包的图标/标题仍是蓝格机器人 + 包名，属预期。**判据只看功能**（启动、演示页、JS 桥/滚动等按各包既定验证项），**不看图标/label**。不要因为图标是机器人就判没过——那是另一条线（fix-launcher-icon，已合入 main `8900d92`），不在本轮判据内。

## 逐演示判据（详见 `stage3/W12-TEST-INSTRUCTIONS.md` §“V-L-4 — 逐演示”）

| 演示 | 跑的既定验证项 | 关键判据（与 NDK 链包一致为过） |
|---|---|---|
| bridge | V-E1、V-E2、V-E4、V-E5 + V-D118-1（缎带点按出面板） | 四项行为与 NDK 链包一致；缎带点按出面板 |
| bridge2（当前版） | V-E8（两腿）、V-E9、V-E10、V-E11（三腿）、V-E12（两腿）、V-E13、V-E14 | 七项行为与 NDK 链包一致；V-E8 失败腿注意 D-INT-120（见下） |
| taskgroup | V-G1、V-G2、V-G3、V-G4 + V-D118-2（缎带点按出面板） | 四项行为与 NDK 链包一致；缎带点按出面板 |
| coro | 点按屏幕 6 次一轮：1 权限 V-C1、2 朗读 V-C6、3 循环 V-C2、4 长任务 V-C3、5 失败 V-C4、6 UI 恢复 V-C5 + V-D119B-1（缎带点按出面板） | 6 步全与 NDK 链包一致；缎带点按出面板 |
| d75 | 点按屏幕 2 次一轮：1 池恢复 V-D75-2、2 TTS 到达 V-D75-3 + V-D119B-2（缎带点按出面板） | 两项与 NDK 链包一致；缎带点按出面板 |
| notify | V-N1、V-N2、V-N3 + V-D119B-3（缎带点按出面板） | 三项与 NDK 链包一致；缎带点按出面板 |
| ttsstop | V-T1、V-T2、V-T3 + V-D119B-4（缎带点按出面板） | 三项与 NDK 链包一致；缎带点按出面板 |
| code-a | V17（@code A）+ V-D119B-5（缎带点按出面板） | @code A 行为与 NDK 链包一致；缎带点按出面板 |
| greeting | 启动 + 步骤页步进 + V-D119B-6（缎带点按出面板） | 能装、能启动、无崩溃（B-1 主 gate）；步骤步进、log 行正常；缎带点按出面板 |
| overlay | V-DBG-1、V-DBG-3、V-DBG-4、V-DBG-5 + V-D119B-7（缎带点按出面板） | 缎带可见、可展开收起、FPS 跳动、面板值对 |
| permission | V19（V3 权限弹窗允许/拒绝、V4 拒绝路径、V6 返回键退出、V7 广播）+ V-D119B-8（缎带点按出面板） | 四项与 NDK 链包一致；缎带点按出面板 |
| tts | V-C6 + V-D119B-9（缎带点按出面板） | 朗读完成到达；缎带点按出面板 |

**bridge2 的 V-E8 失败腿**：D-INT-120 已登记未修——失败腿目前以结果码 0 完成、未以通用码 1 失败，属已知未修偏差，测时照实记录，不要因此判 bridge2 没过（成功腿与 V-E9–V-E14 仍按 NDK 链包验收）。

## 回传给我什么

每演示：`test-log.txt` + `adb logcat -d -s TieDirect` + 屏幕截图（有画面变化的项）；一句话：过了 / 没过（没过贴关键 log 行与截图，并注明是哪个演示、哪一步、与 NDK 链包差在哪）。

12 个包包名各不相同，可一次全装、按任意顺序测。全部过 = 校验器 scope E 的 verdict 与真机现实一致；任一没过 = 校验器漏判或误判，贴证据，我来查是包的问题还是校验器的问题。
