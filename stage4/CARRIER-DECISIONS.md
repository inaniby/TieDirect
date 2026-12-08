# 安卓原生窗口载体修法决策记录

> **状态**：设计稿，待用户拍板。**实现未开始**。
> 本文件两部分：上半是本次新定决策（S4-CF-N1–S4-CF-N7，已定、有明确推荐与论证，
> 论证见 `stage4/STAGE4-CARRIER-DESIGN.md` §2–§9）；下半是待拍板清单（S4-CF-1–S4-CF-6），
> 每个待拍板项写清现状、选项、推荐项与理由、影响面，留给用户点选——
> 仿第 4 阶段协程开工前 S4-C1–S4-C15、桥 S4-E1–S4-E9 与第一批 S4-B1-1–S4-B1-9 的做法。
> 分支 `stage4-carrier-fix`（从 main `0693d69` 建；派单时基底写的是 `5f09523`，
> 但第一批已先合入 main，main 前进到 `0693d69`）；版本号仍是 `0.0.1-dev`。
> 总纲已定、本文不重议：用户 2026-12-08 15:10 点“这个先立项”——原生窗口载体修法设计先行，
> (a)/(b) 由用户读完设计稿后再拍板；安卓窗口载体不动，不走 GameActivity、不走 EGL。

---

## 一、新定决策（S4-CF-N1–S4-CF-N7，摘要；完整论证见设计稿 §2）

| # | 事项 | 决定（一句话） |
|---|---|---|
| S4-CF-N1 | 根因定性 | 唯一根因是 `takeSurface(this)` 接管 surface（设计稿 §0.2：AOSP 三行 + `takeSurface` 文档原文 + `PhoneWindow` 只做赋值；D-INT-79 排除链 8 项全死；探针单变量已证 `takeSurface(null)` 恢复绘制） |
| S4-CF-N2 | (a) 的 DEX 形态 | 原生载体新增 onCreate 覆写：super.onCreate → `takeSurface(null)` → 用户体 `onCreate$td`（若有）；registers_size=4（v0=Window、v1=this、v2=Bundle、v3=null）；新方法引用 `Window.takeSurface(SurfaceHolder$Callback2;)V`（设计稿 §3.1–§3.2；D-INT-111 订正：初版误写 `Window$Callback2`，真机启动即 `NoSuchMethodError`） |
| S4-CF-N3 | 用户 onCreate 改名范围扩展 | 原生模式下**仅 onCreate** 改名 `onCreate$td` + 去 super 调用（validator 66 同款）；onStart/onDestroy 在原生模式下不动（无包装体，改名即丢用户体）（设计稿 §3.3） |
| S4-CF-N4 | (a) 下输入与窗口 | 输入保持 native 泵（不释输入队列；V16 + 探针 ANR 反证）；`td_on_native_window_created` 不跑（窗口不到），首帧黑绘与 setBuffersGeometry 随之停用，启动窗口改由 View 首帧消除；`g_td_native_window` 恒 NULL，但生产代码无读出点（设计稿 §3.4–§3.5） |
| S4-CF-N5 | (b) 的形态 | (a) 之上加 `takeInputQueue(null)` + dispatchTouchEvent/dispatchKeyEvent 转发（复用 `build_dispatch_method` 与 `td_on_touch_event`/`td_on_key_event`；注册表“声明才注册”契约，运行时零改动）；分发语义继承 D-INT-107（0 → 跳过 super，非零 → 调 super）（设计稿 §4） |
| S4-CF-N6 | setFormat 不在本轮 | 分开试（设计稿 §5）；D-INT-78 已证格式不是 0 帧原因；探针截图在 RGB_565 下显示正常 |
| S4-CF-N7 | 工作分解 | CF-1–CF-7 共 7 项（设计稿 §9）；CF-2（SurfaceView）推荐不做；没有一项依赖第二批小修补，也没有一项依赖桥第二批 |

**计数核对**：新定 7 条（S4-CF-N1–S4-CF-N7）。

---

## 二、待拍板清单（S4-CF-1–S4-CF-6）

每条给现状 + 提案 + 影响面 + 已定列（用户点选后填）。实现按已定列做；若改决定，改动点见“影响面”列。

| # | 事项 | 现状与提案 | 影响面 | 来源 | 已定（待用户点选） |
|---|---|---|---|---|---|
| S4-CF-1 | (a)/(b) 二选一与分步 | 现状：原生载体 View 0 帧（D-INT-79）；探针只证了 (a) 的画（截图），(b) 的触摸无人验过；(b) 包含 (a) 的全部改动（设计稿 §4）。选项：(a) 只做 (a) 收尾——View 能画、收不到触摸（WebView 不能滚、点不了链接），原生载体修一半；(b) (b) 为目标态、分两步——先 (a) 验画（V-A1–V-A4）、再 (b) 验触摸（V-B1–V-B4），各带独立判定、定位时分开；(c) (b) 一轮做完——改动一次到位，验证同轮跑（判定仍分开）。提案：**(b)**（理由：(a) 收尾等于承认“默认载体下 View 应用看得见、点不动”，修一半；(b) 的增量改动小且多为复用（dispatch builder、运行时入口、注册表都已存在，设计稿 §4.1–§4.2），分步的最大成本只是多一轮真机验证——而本项目的规矩本就是每步真机验证后才合入，分步不额外花钱，只花一次验证；(c) 的风险是画与触摸的定位混在一起，(b) 的分步把定位分界写死在 CF-3 通过后方可开 CF-4）。 | §3/§4 的改动面；§6 的 V-A/V-B 验证项；§9 的 CF-1/CF-3/CF-4/CF-5 顺序与提交数 | 设计稿 §3、§4、§6、§9 | |
| S4-CF-2 | SurfaceView 的范围与时机 | 现状：D-INT-79 §3.2(3) 已有 SurfaceView 草图（生成布局放 SurfaceView → holder 回调 → `ANativeWindow_fromSurface`）；但读回源码后证实**现有演示无原生绘制**——greeting 只有 `文本框` 字段声明 + 创建完毕打 log，keytouch 同款 + 两事件，全仓无生产代码调 `td_native_window()`、无 .t 绘制 builtin 经原生窗口（设计稿 §3.5 的举证）。选项：(a) 本轮不做——纯原生演示今天屏幕就是黑的（首帧黑），(a) 后仍是黑的、无画面回归，事件与 log 照常；SurfaceView 待将来有原生绘制需求（游戏、自定义画布）时另立项；(b) 同轮做——(a) 之外再加 holder 回调模板类 + `ANativeWindow_fromSurface` 接线 + 生命周期单测。提案：**(a)**（理由：做了无人用——没有一个现有演示或标准库例程经 ANativeWindow 绘图；(b) 的 holder 生命周期（surfaceCreated/Destroyed）与窗口生命周期的对应关系须另行验证，是独立的工作量，塞进本轮会挤占 (a)/(b) 的验收；若将来立项，D-INT-79 的草图仍是起点）。 | §3.5–§3.6 的纠正与出路；§9 的 CF-2（不做）与 CF-2a（若改选）；keytouch/greeting 的验收口径（黑屏是预期、事件照常） | 设计稿 §3.5、§3.6、§9；D-INT-79 §3.2(3) | |
| S4-CF-3 | setFormat 是否同轮 | 现状：NativeActivity.onCreate 设 RGB_565（format 4）；D-INT-78 已证格式不是 0 帧原因（格式改成 1 仍 0 帧）；探针截图在 RGB_565 下白底黑字正常；WebView 富内容（渐变、图片）在 16 位下可能色带，但未实测。选项：(a) 本轮不调、分开试——(a)/(b) 只验“画出来 + 触摸到”，V-A1 截图验收时留意色带，若出现再加 `setFormat(1 /* RGBA_8888 */)` 或 `setFormat(-3 /* TRANSLUCENT */)`（值由彼时拍板）；(b) 同轮加 RGBA_8888——进同一 onCreate 包装体。提案：**(a)**（理由：setFormat 与 takeSurface 是两个独立调用，分开试才能分清“画出来”是哪个的功劳；探针已按单变量原则证了 (a)，同轮加格式是违背单变量原则的捆绑；色带至今只是推测，未在真机上出现过）。 | §5 的旋钮；§3.1 的包装体指令序列（同轮加则多一行调用 + 一个常量）；V-A1 的截图验收口径 | 设计稿 §5；D-INT-78 | |
| S4-CF-4 | dispatch 契约：继承还是改 | 现状：Activity 载体的 dispatch 语义是 D-INT-107 纠正后的形态——native 返回 0（无 .t 处理块）→ 跳过 super（View 收不到），非零（有处理块）→ 调 super（View 也收到）（设计稿 §4.3，已核对 `build_dispatch_method` 的 if-eqz +6；D-INT-115 前为 if-nez +6，见 §4.3 订正）。后果：View 触摸只在 .t 订阅了对应事件型时才透传；轮换演示只订阅 DOWN → MOVE/UP 不透传 → WebView 滚动与点击在默认形态下仍不通（与安卓窗口载体今天同款）。选项：(a) 继承原样——(b) 复用 builder 与运行时入口 verbatim，V-B1 按此口径写（要测滚动/点击，演示先同时订阅 DOWN + MOVE + UP）；(b) 改契约——未订阅也透传（native 默认返 1 或 dispatch 总调 super），须重验 bridge-demo V-E3 的按钮形态与 D-INT-107 的坐标绕法，且 `td_on_touch_event` 两载体共用、一改两边都变。提案：**(a)**（理由：(b) 是跨载体行为变更， blast radius 是两个载体 + 一个已验证的绕法（坐标分发），不属于“修原生载体”的范围；(a) 的语义已有明确口径与验收写法，滚动/点击测得到（演示同时订阅 DOWN + MOVE + UP 即可）；改契约若要做，另立项、单独立项单验证）。 | §4.3 的语义与后果；§6.2 的 V-B1 口径；bridge-demo 的 V-E3 回归范围 | 设计稿 §4.3、§6.2；D-INT-107 | |
| S4-CF-5 | 验证演示：复用还是新立；V-B1 的 MOVE/UP 订阅方式 | 现状：webview-demo（V8/V9 口径：两行字 + log 两行）、keytouch-demo（V16 口径：触摸/按键 log 行）、coro-demo（V-C1-native 口径）都已存在；(a)/(b) 的验证只是换 `--carrier native` 重打，源码不动。V-B1 要测 WebView 滚动/点击，但 §4.3 的语义要求演示先同时订阅 DOWN + MOVE + UP，否则 MOVE/UP 不透传。选项：(a) 复用现有演示重打 + V-B1 的演示同时订阅 DOWN + MOVE + UP（空处理块放行，不印复查行、不推进轮换；没有 DOWN 订阅点按进不了 View 树——R7，见设计稿 §6.2 V-B1 与 DBG 补充稿 §8.2/§13 第 7 条）；(b) 新立原生专用小演示（启动即订阅全部触摸事件型、页面含可点链接与长内容）。提案：**(a)**（理由：一个功能区一个演示是第 3 阶段以来的惯例，但本轮的验证对象是载体、不是新功能——复用已有演示最能证明“载体修了，演示没动”；空处理块放行是最小改动（两行事件声明 + 空体），不改轮换计数；(b) 的收益只是少改两行，代价是一个新工程与一套新测试说明）。 | §6 的 V-A/V-B 验证项；测试说明的 V-A/V-B 两节与包表；webview-demo 源码是否小改 | 设计稿 §6；W12 测试说明版式 | |
| S4-CF-6 | Handler 进原生载体与否；死代码去留 | 现状：D-75 的 Handler 建在 `td_activity_init`（安卓窗口载体）；原生载体走 `td_input_init`，不建 Handler，UI 恢复靠 5 处同步排空点（V-C1-native 已证：取消传播靠下一按机会排空，无 tick 行是预期）；D-75 §4.1 已否决“UI 线程上 `ALooper_prepare` + eventfd”（光准备 looper 没人 pump）。(a) 后 `td_draw_first_frame` 在 (a) 路径上成死代码（窗口不到，见 §3.5）。选项：(a) Handler 不进本轮、死代码不删——(b) 之后 UI 恢复仍机会排空，首帧函数留着（回退时复用）；(b) Handler 随 (b) 同轮加（`td_input_init` 内建 Handler，走 D-75 同款唤醒）+ 死代码删除。提案：**(a)**（理由：Handler 是独立的唤醒机制变更（D-75 的工作量级），与“修 View 绘制/触摸”无关；机会排空已在 V-C1-native 上真机证实可行；死代码删除是清理，不是功能——删了回退靠构建开关、不是靠死代码，但删不删不影响本轮验收，留给合入前由实施时定（删须用户点头，见设计稿 §10 风险 7）；(b) 若要做，另立项、单验证）。 | §4.2/§4.4 的 UI 恢复路径；§10 风险 6/7；CF-4/CF-5 的验收（无 tick 行是预期） | 设计稿 §4.2、§4.4、§10；D-75 设计 §4.1、§6.5 | |

**计数核对**：待拍板 6 条（S4-CF-1–S4-CF-6）。
