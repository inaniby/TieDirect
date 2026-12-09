// tiedirect:language=zh
// 第 4 阶段任务组真机验证演示（协程 C8，设计稿 §3.3、S4-C4/S4-C12）。
// 点按屏幕轮换演示，每 4 次一轮：第 1 次 V-G1 全部完成、第 2 次 V-G2
// 首个失败、第 3 次 V-G3 取消全部（两下点按：启动、再取消）、第 4 次
// V-G4 组离开作用域任务继续运行。步骤页仿 d75-demo：4 步全列、高亮
// 当前步；日志除 logcat 外还写应用私有目录 test-log.txt（全局机制，
// 每行带 HH:MM:SS.mmm 时间戳）。
// 组员挂起原语（与 d75-demo 池任务体同款）：组员是 @异步方法，等
// `下一次网页加载完毕()`；步骤方法先订阅、后加载触发页（data: URL
// 自完成加载），页面加载完组员恢复。订阅在先、加载在后，无竞态；
// 步骤页加载在订阅之前（点按处理先切步骤页、再跑当步），且同一点按
// 里的触发页加载会盖掉步骤页加载（步骤页永不完成），故步骤页自身
// 的 page-finished 不会误完成组员。
// V-G3 例外：组员等一个永不发送的广播（`下一次广播
// ("com.example.taskgroup.PING")`，接收器在创建完毕注册，演示内任
// 何处都不发送）。若 V-G3 组员也等网页加载，启动点按的步骤页加载
// 会在订阅之后完成——该步没有触发页加载来盖掉它——组员会被步骤页
// 自己的 page-finished 先完成、取消落空。
// 触发页会盖掉步骤页：V-G1 的等待者跑完后切回完成页（步骤 1 下印
// “组全部完成 成员全部成功”）；V-G2 的等待者以失败结束、跑不到切
// 页代码，V-G4 无等待者，触发页留到下一次点按（点按处理先切步骤页）。
// V-G2/V-G3 的失败/取消证据须由复查读：失败/取消经 `等待` 传播后，
// 等待者方法剩余代码不跑，错误码/取消态只能由后来的同步代码读已存
// 的任务句柄——复查在下一次点按开头先印（coro-demo V-C3 同款形态）。
// V-G3 取消点按的顺序是铁律：先 `取消全部()`、再切步骤页。V-G3 的
// 组员等的是广播，步骤页加载完成不了它们；先取消仍是安全顺序——
// 取消后组员已从桥等待者表摘除（`td_task_cancel` 同款），之后任何
// 加载/广播都不会再唤醒它们。
// 真机测试步骤（供汇总进测试说明 stage3/W12-TEST-INSTRUCTIONS.md）：
//   V-G1：点按到第 1 次 → log 见“成员甲 完成”“成员乙 完成”
//     “组全部完成 成员全部成功”（须按此顺序），界面切回完成页。
//   V-G2：点按到第 2 次 → log 见“成员甲 开始 将失败”“成员乙 完成”；
//     下一次点按开头见复查行“组等待者失败 错误码 42 信息正确”。
//     （复查行须在“成员乙 完成”行之后——等全部成员才报首个失败，
//     不是立即失败。）
//   V-G3：点按到第 3 次 → log 见“组已启动 成员挂起中 再点按取消”；
//     再点按 → 见“已调用取消全部”；下一次点按开头见复查行
//     “组等待者已取消”，且“组已启动”行与复查行之间不得出现
//     “成员甲 完成”/“成员乙 完成”（组员被取消、未跑剩余段）。
//   V-G4：点按到第 4 次 → log 见“任务组已离开作用域 任务继续运行”，
//     之后见“成员丙 完成”“成员丁 完成”（组离开作用域后组员继续跑完）。
//   各步运行中再点按不推进轮换（V-G3 启动后须先点按取消），等当步
//   跑完再点按。
包名 示例.任务组演示

导入 结绳.安卓

类 任务组演示 : 活动
    变量 网页: WebView
    变量 点按次数: 整数
    // V-G3 跨点按的状态：当前组（启动点按建、取消点按用）、取消等待者
    // 任务句柄（复查读）、两枚复查/待点按旗。
    变量 当前组: 任务组
    变量 组失败等待者: 任务<空>
    变量 组取消等待者: 任务<空>
    变量 组失败待复查: 逻辑型
    变量 组取消待复查: 逻辑型
    变量 组取消待点按: 逻辑型

    // WebView 创建沿用 d75-demo 的 准备界面 形态：onCreate 覆写里建
    // 实例并 setContentView（创建完毕里的 #this.setContentView 不走
    // ——#this 的 Java 调用只在生命周期覆写里决议）。
    方法 准备界面()
        @code
            protected void onCreate(android.os.Bundle savedInstanceState) {
                super.onCreate(savedInstanceState);
                #网页 = new android.webkit.WebView(#this);
                #this.setContentView(#网页);
            }
        @end
    结束 方法

    // 步骤页：WebView 首页，4 步全列、高亮当前步。:target + fragment：
    // 整份 HTML 一份内容、每步一份全量字面量（只差末尾 fragment；
    // @code 内字符串 + 无 DEX 形态 TD-I-102，拼串走不通；语言也无整
    // 数转文本）。同文档 fragment 切换不重载页面、不触发
    // page-finished（V-G1/V-G2/V-G4 的触发页加载是跨文档导航，才走桥等待）。
    // D-INT-107：data: URL 里文档部分的 # 须写 %23（裸 # 即 fragment
    // 起点，文档在首个 # 处截断致白屏）；末尾 #sN 是唯一的合法 fragment。
    方法 加载步骤页(第几: 整数)
        @code
            android.webkit.WebView wv = #网页;
            if (第几 == 1) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23list{padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=list><div class=s id=s1><b>1 全部完成</b><br>点按后等成员甲、成员乙完成与组全部完成</div><div class=s id=s2><b>2 首个失败</b><br>点按后等成员乙完成，下次点按看复查行错误码 42</div><div class=s id=s3><b>3 取消全部</b><br>点按启动，再点按取消，下次点按看复查行组等待者已取消</div><div class=s id=s4><b>4 离开作用域</b><br>点按后见任务组已离开作用域，之后成员丙、成员丁完成</div></div>#s1");
            else if (第几 == 2) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23list{padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=list><div class=s id=s1><b>1 全部完成</b><br>点按后等成员甲、成员乙完成与组全部完成</div><div class=s id=s2><b>2 首个失败</b><br>点按后等成员乙完成，下次点按看复查行错误码 42</div><div class=s id=s3><b>3 取消全部</b><br>点按启动，再点按取消，下次点按看复查行组等待者已取消</div><div class=s id=s4><b>4 离开作用域</b><br>点按后见任务组已离开作用域，之后成员丙、成员丁完成</div></div>#s2");
            else if (第几 == 3) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23list{padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=list><div class=s id=s1><b>1 全部完成</b><br>点按后等成员甲、成员乙完成与组全部完成</div><div class=s id=s2><b>2 首个失败</b><br>点按后等成员乙完成，下次点按看复查行错误码 42</div><div class=s id=s3><b>3 取消全部</b><br>点按启动，再点按取消，下次点按看复查行组等待者已取消</div><div class=s id=s4><b>4 离开作用域</b><br>点按后见任务组已离开作用域，之后成员丙、成员丁完成</div></div>#s3");
            else wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23list{padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=list><div class=s id=s1><b>1 全部完成</b><br>点按后等成员甲、成员乙完成与组全部完成</div><div class=s id=s2><b>2 首个失败</b><br>点按后等成员乙完成，下次点按看复查行错误码 42</div><div class=s id=s3><b>3 取消全部</b><br>点按启动，再点按取消，下次点按看复查行组等待者已取消</div><div class=s id=s4><b>4 离开作用域</b><br>点按后见任务组已离开作用域，之后成员丙、成员丁完成</div></div>#s4");
        @end
    结束 方法

    // V-G1 完成页：步骤 1 高亮 + 步骤 1 下印“组全部完成 成员全部成功”
    // （界面输出）。跨文档导航（内容与步骤页不同），其 page-finished
    // 无桥等待者、直接丢弃，不干扰下一轮。
    方法 加载组完成页()
        @code
            android.webkit.WebView wv = #网页;
            wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23list{padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=list><div class=s id=s1><b>1 全部完成</b><br>点按后等成员甲、成员乙完成与组全部完成<br><b>组全部完成 成员全部成功</b></div><div class=s id=s2><b>2 首个失败</b><br>点按后等成员乙完成，下次点按看复查行错误码 42</div><div class=s id=s3><b>3 取消全部</b><br>点按启动，再点按取消，下次点按看复查行组等待者已取消</div><div class=s id=s4><b>4 离开作用域</b><br>点按后见任务组已离开作用域，之后成员丙、成员丁完成</div></div>#s1");
        @end
    结束 方法

    // 触发页：data: URL 自完成加载（无 DNS、无需联网），其
    // page-finished 完成等它的组员。订阅在先（组员热启动段内）、加载
    // 在后（各步方法末尾），无竞态。
    方法 加载触发页()
        @code
            android.webkit.WebView wv = #网页;
            wv.loadUrl("data:text/html,<h1>组加载</h1>");
        @end
    结束 方法

    事件 任务组演示:创建完毕()
        准备界面()
        本对象.点按次数 = 0
        本对象.组失败待复查 = 假
        本对象.组取消待复查 = 假
        本对象.组取消待点按 = 假
        // V-G3 组员等的广播动作（桥演示同款注册；演示内任何处都不发送
        // 该广播，组员保持挂起、只等取消）。
        注册广播接收器("com.example.taskgroup.PING")
        @code
            android.webkit.WebView wv = #网页;
            // D-INT-109：须给 WebView 挂 TieDirectWebViewClient，否则
            // onPageFinished 永不到达 native 侧（WebView 默认 client
            // 是空操作），桥的 下一次网页加载完毕 永不完成、组员永挂起。
            // 类本身后端恒发射（DEX 里有类、native 也已注册），缺的只
            // 是这一行挂接。照 d75-demo 的放法挂在 创建完毕（不在
            // 准备界面 的 onCreate 里，见该处 TD-F-511 注释）。
            // setWebViewClient 是 void 调用，无带值 return，不触 TD-F-511。
            wv.setWebViewClient(new com.example.taskgroupdemo.TieDirectWebViewClient());
            // D-INT-108 同款：WebView 按 WindowInsets 下移
            // （statusBars + captionBar），让步骤页文字完整可见。
            // 监听不能放进 准备界面 的 onCreate 里：TD-F-511 规定
            // 生命周期体内不得带值返回，监听的 return insets; 放
            // 在 onCreate 的 @code 里会报 TD-F-511。
            android.view.View wvView = (android.view.View) wv;
            android.view.View.OnApplyWindowInsetsListener insetsListener = new android.view.View.OnApplyWindowInsetsListener() {
                public android.view.WindowInsets onApplyWindowInsets(android.view.View v, android.view.WindowInsets insets) {
                    android.graphics.Insets top = insets.getInsets(android.view.WindowInsets.Type.statusBars() | android.view.WindowInsets.Type.captionBar());
                    int t = top.top;
                    v.setTranslationY((float) t);
                    return insets;
                }
            };
            wvView.setOnApplyWindowInsetsListener(insetsListener);
            wvView.requestApplyInsets();
        @end
        加载步骤页(1)
        文本.输出("任务组演示：点按屏幕轮换演示，4 次一轮：1 全部完成、2 首个失败、3 取消全部、4 离开作用域")
    结束 事件

    // 组员甲/乙：等一次网页加载后完成（V-G1 共用；V-G4 用丙/丁）。
    @异步方法
    方法 成员甲()
        等待 下一次网页加载完毕()
        文本.输出("成员甲 完成")
    结束 方法

    @异步方法
    方法 成员乙()
        等待 下一次网页加载完毕()
        文本.输出("成员乙 完成")
    结束 方法

    // V-G3 专用组员：等一个永不发送的广播（见页头注释：若等网页加载，
    // 启动点按的步骤页加载会在订阅后完成、取消落空）。广播等待者被取
    // 消时从桥等待者表摘除、剩余段不跑，故无完成行——这正是 V-G3 的
    // 判定依据之一。
    @异步方法
    方法 等广播的成员甲()
        等待 下一次广播("com.example.taskgroup.PING")
        文本.输出("成员甲 完成")
    结束 方法

    @异步方法
    方法 等广播的成员乙()
        等待 下一次广播("com.example.taskgroup.PING")
        文本.输出("成员乙 完成")
    结束 方法

    // 组员丙/丁：V-G4 专用（与甲/乙同形态、名字不同，log 行不与 V-G1
    // 混淆）。
    @异步方法
    方法 成员丙()
        等待 下一次网页加载完毕()
        文本.输出("成员丙 完成")
    结束 方法

    @异步方法
    方法 成员丁()
        等待 下一次网页加载完毕()
        文本.输出("成员丁 完成")
    结束 方法

    // V-G2 的失败组员：热启动段内即失败（42 / "组员失败"），不挂起。
    // 组等待者须等全部成员终态才以首个失败失败（S4-C4 (a)：等全部、
    // 不是立即失败），故复查行须在“成员乙 完成”行之后。
    @异步方法
    方法 会失败的成员()
        文本.输出("成员甲 开始 将失败")
        失败(42, "组员失败")
    结束 方法

    // V-G1：组全部完成等待者。两名组员全部成功后恢复，印完成行并切
    // 回完成页（界面输出）。
    @异步方法
    方法 组全部完成等待者(组: 任务组)
        等待 组.全部完成()
        文本.输出("组全部完成 成员全部成功")
        加载组完成页()
    结束 方法

    // V-G2：组首个失败等待者。等待者以首个失败失败时，本方法剩余代码
    // 不跑（`等待` 传播失败），“不应出现”行是防线；错误码/信息由复查
    // 在下一次点按开头读已存的任务句柄。
    @异步方法
    方法 组失败等待者(组: 任务组)
        等待 组.全部完成()
        文本.输出("组失败等待者恢复（不应出现）")
    结束 方法

    // V-G3：组取消等待者。组员被取消后，本方法以已取消完成（S4-C4：
    // 有成员取消 → 等待者以已取消完成），剩余代码不跑；取消态由复查
    // 在下一次点按开头读已存的任务句柄。
    @异步方法
    方法 组取消等待者(组: 任务组)
        等待 组.全部完成()
        文本.输出("组取消等待者恢复（不应出现）")
    结束 方法

    // V-G1 入口：建组、启动两名组员、启动等待者、最后触发页面加载
    // （订阅在先、加载在后）。
    方法 组全部完成演示()
        变量 组 = 创建 任务组()
        组.启动(成员甲())
        组.启动(成员乙())
        组全部完成等待者(组)
        加载触发页()
    结束 方法

    // V-G2 入口：建组、启动失败组员与成功组员、启动等待者（句柄存起
    // 供复查）、最后触发页面加载。失败组员热启动即失败；成功组员在
    // 加载后完成；等待者在全部成员终态后以首个失败 42 失败。
    方法 组首个失败演示()
        变量 组 = 创建 任务组()
        组.启动(会失败的成员())
        组.启动(成员乙())
        本对象.组失败等待者 = 组失败等待者(组)
        本对象.组失败待复查 = 真
        加载触发页()
    结束 方法

    // V-G2 复查（下一次点按开头）：读已存的等待者任务句柄。
    方法 组失败复查()
        如果 本对象.组失败等待者.是否完成 则
            如果 本对象.组失败等待者.错误码 == 42 则
                如果 本对象.组失败等待者.错误信息 == "组员失败" 则
                    文本.输出("组等待者失败 错误码 42 信息正确")
                否则
                    文本.输出("组等待者失败异常 错误信息不对")
                结束 如果
            否则
                文本.输出("组等待者失败异常 错误码不对")
            结束 如果
        否则
            文本.输出("组等待者失败异常 等待者未完成")
        结束 如果
    结束 方法

    // V-G3 入口（第一次点按）：建组存起（取消点按要用）、启动两名等
    // 广播的组员、启动等待者（句柄存起供复查），不触发页面加载——组员
    // 保持挂起，等下一次点按取消。
    方法 组取消演示开始()
        本对象.当前组 = 创建 任务组()
        本对象.当前组.启动(等广播的成员甲())
        本对象.当前组.启动(等广播的成员乙())
        本对象.组取消等待者 = 组取消等待者(本对象.当前组)
        本对象.组取消待点按 = 真
        文本.输出("组已启动 成员挂起中 再点按取消")
    结束 方法

    // V-G3 取消（第二次点按）：只置标志即返回（S4-C12 (a1)），组员在
    // 取消后以已取消终态、等待者经 tick 恢复为已取消；复查在下一次
    // 点按开头读。
    方法 组取消演示取消()
        本对象.当前组.取消全部()
        本对象.组取消待复查 = 真
        文本.输出("已调用取消全部")
    结束 方法

    // V-G3 复查（下一次点按开头）：读已存的等待者任务句柄。
    方法 组取消复查()
        如果 本对象.组取消等待者.是否取消 则
            文本.输出("组等待者已取消")
        否则 本对象.组取消等待者.是否完成 则
            文本.输出("组等待者取消异常 未以取消完成")
        否则
            文本.输出("组等待者取消异常 等待者未完成")
        结束 如果
    结束 方法

    // V-G4 入口：组在 helper 里建、组员启动后 helper 返回（组离开作用
    // 域），再触发页面加载——组员继续跑完（设计稿 §3.3 写死：组离开
    // 作用域不自动杀死任务）。
    方法 组离开作用域演示()
        启动组后离开()
        加载触发页()
    结束 方法

    方法 启动组后离开()
        变量 组 = 创建 任务组()
        组.启动(成员丙())
        组.启动(成员丁())
        文本.输出("任务组已离开作用域 任务继续运行")
    结束 方法

    事件 任务组演示:触摸按下(x: 整数, y: 整数)
        // V-G3 取消点按：先取消、再切步骤页（见页头注释：取消后组员已
        // 从桥等待者表摘除，之后任何加载/广播都不会再唤醒它们）。
        // 取消后返回，不推进轮换。
        如果 本对象.组取消待点按 则
            本对象.组取消待点按 = 假
            组取消演示取消()
            加载步骤页(3)
            返回
        结束 如果
        // 复查（上一轮留下的）：先印复查行，再跑当轮（coro-demo V-C3
        // 同款形态）。
        如果 本对象.组失败待复查 则
            本对象.组失败待复查 = 假
            组失败复查()
        结束 如果
        如果 本对象.组取消待复查 则
            本对象.组取消待复查 = 假
            组取消复查()
        结束 如果
        本对象.点按次数 = 本对象.点按次数 + 1
        变量 第几: 整数 = ((本对象.点按次数 - 1) % 4) + 1
        加载步骤页(第几)
        如果 第几 == 1 则
            组全部完成演示()
        否则 第几 == 2 则
            组首个失败演示()
        否则 第几 == 3 则
            组取消演示开始()
        否则
            组离开作用域演示()
        结束 如果
    结束 事件

    // R7（D-INT-119，载体修法 (b) V-D118-2 缎带点按演示改动）：
    // 同时订阅触摸按下 + 触摸移动 + 触摸抬起——(b) 的分发语义是“只订阅的
    // 事件型透传”（设计稿 §4.3）：没有 DOWN 订阅点按进不了 View 树，WebView
    // 的手势起不来、缎带也点不开；只有 DOWN 订阅、缺 MOVE/UP 时，UP 在
    // native 即返 0 跳过 super，点按的 DOWN+UP 到不齐、onClick 永不完成
    // （缎带按下态粘住、面板不出）。空处理块放行：不印复查行、不推进轮换、
    // 不改其它逻辑；订阅本身即让 dispatch 返回非零、调 super 透传。
    事件 任务组演示:触摸移动(x: 整数, y: 整数)
    结束 事件

    事件 任务组演示:触摸抬起(x: 整数, y: 整数)
    结束 事件
结束 类
