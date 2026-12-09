// tiedirect:language=zh
// 第 4 阶段 D-75 演示工程（H5）。
// 点按屏幕轮换演示，每 2 次一轮：第 1 次 V-D75-2 池恢复、第 2 次
// V-D75-3 TTS 到达复核。步骤页仿 bridge-demo：2 步全列、高亮当前步；
// 日志除 logcat 外还写应用私有目录 test-log.txt（全局机制，每行带
// HH:MM:SS.mmm 时间戳）。
// 池恢复页的链条（V-D75-2）：点按 → 池恢复等待者（UI 归属）在 UI 线
// 程等池任务体；池任务体先等一次网页加载（桥任务，订阅在先、加载在
// 后），页面加载完 → 桥任务完成 → 池任务体在后台线程恢复、印
// “池任务完成”并完成 → 等待者在 UI 线程经 Handler tick 恢复、印
// “池恢复完成”并切完成页。两行时间戳差 ≤ 100ms 即过。
// 后台完成方的形态（诚实说明）：语言层目前没有“把工作提交到共享工
// 作池”的公开 API，纯 .t 无法直接建出工作池归属的任务（工作池归属
// 只来自工作池线程自身与未知线程如 TTS Binder 线程的创建点）；本页
// 的后台完成方是 `@异步方法(独立线程=真)` 任务（独立线程）。工作池
// 恢复与独立线程恢复走同一条唤醒路——完成方在非 UI 线程调
// td_task_complete → 等待者进 UI 恢复队列 → Handler.post →
// `task ui resume tick` 排空——故本页验证的正是 V-D75-2 要的“后台
// 完成 → UI 空闲恢复”；log 行名按设计稿 §8 用“池任务完成 / 池恢复
// 完成”。真把任务体放到共享工作池是语言层后续事，不在本演示展开。
// TTS 到达页（V-D75-3）：复用 coro-demo 的朗读路径（`等待 语音.朗读
// （"你好"）` + 语音朗读完成事件块），核对事件侧“语音朗读完成”与任
// 务侧“朗读完成”的时间戳差 ≤ 100ms；无引擎手机见“朗读失败 语音合
// 成未就绪”，本页跳过、只测池恢复页。
// 真机测试步骤（供 H5 汇总进测试说明 stage3/W12-TEST-INSTRUCTIONS.md）：
//   V-D75-2：点按到第 1 次 → 见“池任务已启动”，步骤页切到触发页
//     （池加载）；不做任何点按，等 → log 见“池任务完成”与“池恢复
//     完成”，两行时间戳差 ≤ 100ms，界面切回步骤页、步骤 1 下见
//     “池恢复完成”。
//   V-D75-3：点按到第 2 次 → 有引擎手机听到“你好”；log 里事件侧
//     “语音朗读完成”之后 ≤ 100ms 内见任务侧“朗读完成”。
//   两页运行中再点按不推进轮换（见“池恢复进行中 请稍候”/“朗读进
//   行中 请稍候”），等当页跑完再点按。
包名 示例.D75演示

导入 结绳.安卓

@附加能力("语音合成")
类 D75演示 : 活动
    变量 网页: WebView
    变量 语音: TextToSpeech
    变量 点按次数: 整数
    变量 池恢复运行中: 逻辑型
    变量 朗读运行中: 逻辑型

    // WebView 创建沿用 bridge-demo 的 准备界面 形态：onCreate 覆写
    // 里建实例并 setContentView（创建完毕里的 #this.setContentView
    // 不走——#this 的 Java 调用只在生命周期覆写里决议）。
    方法 准备界面()
        @code
            protected void onCreate(android.os.Bundle savedInstanceState) {
                super.onCreate(savedInstanceState);
                #网页 = new android.webkit.WebView(#this);
                #this.setContentView(#网页);
            }
        @end
    结束 方法

    // 步骤页：WebView 首页，2 步全列、高亮当前步。:target + fragment：
    // 整份 HTML 一份内容、每步一份全量字面量（只差末尾 fragment；
    // @code 内字符串 + 无 DEX 形态 TD-I-102，拼串走不通；语言也无整
    // 数转文本）。同文档 fragment 切换不重载页面、不触发
    // page-finished（V-D75-2 的触发页加载是跨文档导航，才走桥等待）。
    // D-INT-107：data: URL 里文档部分的 # 须写 %23（裸 # 即 fragment
    // 起点，文档在首个 # 处截断致白屏）；末尾 #sN 是唯一的合法 fragment。
    方法 加载步骤页(第几: 整数)
        @code
            android.webkit.WebView wv = #网页;
            if (第几 == 1) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23list{padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=list><div class=s id=s1><b>1 池恢复</b><br>点按后见池任务已启动，不做点按，等池任务完成与池恢复完成</div><div class=s id=s2><b>2 TTS 到达</b><br>点按后听到你好，核对事件侧语音朗读完成与任务侧朗读完成的时延</div></div>#s1");
            else wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23list{padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=list><div class=s id=s1><b>1 池恢复</b><br>点按后见池任务已启动，不做点按，等池任务完成与池恢复完成</div><div class=s id=s2><b>2 TTS 到达</b><br>点按后听到你好，核对事件侧语音朗读完成与任务侧朗读完成的时延</div></div>#s2");
        @end
    结束 方法

    // 池恢复完成页：步骤 1 高亮 + 步骤 1 下印“池恢复完成”（界面输出）。
    // 跨文档导航（内容与步骤页不同），其 page-finished 无桥等待者、
    // 直接丢弃，不干扰下一轮。
    方法 加载池完成页()
        @code
            android.webkit.WebView wv = #网页;
            wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23list{padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=list><div class=s id=s1><b>1 池恢复</b><br>点按后见池任务已启动，不做点按，等池任务完成与池恢复完成<br><b>池恢复完成</b></div><div class=s id=s2><b>2 TTS 到达</b><br>点按后听到你好，核对事件侧语音朗读完成与任务侧朗读完成的时延</div></div>#s1");
        @end
    结束 方法

    // V-D75-2 的触发页：data: URL 自完成加载（无 DNS、无需联网），
    // 其 page-finished 完成桥任务。订阅在先（池任务体内）、加载在后
    // （池恢复演示末尾），无竞态。
    方法 加载触发页()
        @code
            android.webkit.WebView wv = #网页;
            wv.loadUrl("data:text/html,<h1>池加载</h1>");
        @end
    结束 方法

    事件 D75演示:创建完毕()
        准备界面()
        本对象.点按次数 = 0
        本对象.池恢复运行中 = 假
        本对象.朗读运行中 = 假
        @code
            #语音 = new android.speech.tts.TextToSpeech(#this, new com.example.d75demo.TieDirectTtsInitListener());
            #语音.setOnUtteranceProgressListener(new com.example.d75demo.TieDirectTtsProgressListener());
        @end
        @code
            android.webkit.WebView wv = #网页;
            // D-INT-109：须给 WebView 挂 TieDirectWebViewClient，否则
            // onPageFinished 永不到达 native 侧（WebView 默认 client
            // 是空操作），桥的 下一次网页加载完毕 永不完成、池任务体
            // 永挂起。类本身后端恒发射（DEX 里有类、native 也已注册），
            // 缺的只是这一行挂接。照 bridge-demo 的放法挂在 创建完毕
            // （不在 准备界面 的 onCreate 里，见该处 TD-F-511 注释）。
            // setWebViewClient 是 void 调用，无带值 return，不触 TD-F-511。
            wv.setWebViewClient(new com.example.d75demo.TieDirectWebViewClient());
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
        文本.输出("D75演示：点按屏幕轮换演示，2 次一轮：1 池恢复、2 TTS 到达")
    结束 事件

    // V-D75-2 的后台完成方：独立线程任务（形态说明见页头注释）。
    // 第一段在 UI 线程热启动：订阅一次网页加载后挂起；页面加载完、
    // 桥任务完成 → 本任务恢复到独立线程执行，印“池任务完成”。
    // 本方法只在后台线程印完成行——该行的时间戳即后台完成时刻。
    @异步方法(独立线程=真)
    方法 池任务体()
        等待 下一次网页加载完毕()
        文本.输出("池任务完成")
    结束 方法

    // V-D75-2 的 UI 归属等待者：在 UI 线程创建（归属 UI），等池任务体；
    // 池任务体在后台线程完成 → 本等待者进 UI 恢复队列、经 Handler
    // tick 恢复（D-75），印“池恢复完成”并切完成页（界面输出）。
    @异步方法
    方法 池恢复等待者()
        等待 池任务体()
        本对象.池恢复运行中 = 假
        文本.输出("池恢复完成")
        加载池完成页()
    结束 方法

    // V-D75-2 入口：先印启动行、再启动等待者（其内订阅桥任务），
    // 最后触发页面加载（订阅在先、加载在后）。
    方法 池恢复演示()
        文本.输出("池任务已启动")
        本对象.池恢复运行中 = 真
        池恢复等待者()
        加载触发页()
    结束 方法

    // V-D75-3：TTS 朗读完成任务形态（复用 coro-demo V-C6 的朗读流程
    // 原样，见该方法头注释；时延口径按 V-D75-3：事件侧“语音朗读完成”
    // 之后 ≤ 100ms 内见任务侧“朗读完成”）。
    //   验什么：`等待 语音.朗读("你好")` 在朗读完成后以任务完成，
    //   任务侧出“朗读完成”；无引擎时任务立即失败、不静默挂起。
    //   怎么操作：点按屏幕到第 2 次（2 次一轮的第 2 次）→ 有引擎手机
    //   听到“你好”朗读。
    //   看到什么算过：有引擎手机听到朗读且任务侧出“朗读完成”，且
    //   事件侧“语音朗读完成”行与任务侧“朗读完成”行的时间戳差
    //   ≤ 100ms（同一 test-log.txt 时间戳相减）；无引擎手机任务侧
    //   出“朗读失败 语音合成未就绪”（不静默挂起、不崩溃）。
    @异步方法
    方法 朗读流程()
        // 先存后等：未就绪时 朗读 的任务同步失败（不挂起），须在
        // 等待前查终态——直接 `等待` 会把失败传播给本方法、无输出。
        变量 任务: 任务<空> = 本对象.语音.朗读("你好")
        如果 任务.是否完成 则
            // 已终态：只可能是立即失败——朗读成功不可能同步完成
            //（speak 是异步的，完成经 语音朗读完成 到达）。
            如果 任务.是否成功 则
                文本.输出("朗读完成")
            否则 任务.错误码 == -1 则
                文本.输出("朗读失败 语音合成未就绪")
            否则
                文本.输出("朗读失败")
            结束 如果
        否则
            等待 任务
            文本.输出("朗读完成")
        结束 如果
        本对象.朗读运行中 = 假
    结束 方法

    // V-D75-3 入口：印开始行后跑朗读流程。
    方法 TTS到达复核()
        文本.输出("TTS 到达复核 开始朗读")
        本对象.朗读运行中 = 真
        朗读流程()
    结束 方法

    事件 D75演示:触摸按下(x: 整数, y: 整数)
        // 运行中再点按不推进轮换：等当页跑完再点按（池恢复页的等待者
        // 与 TTS 页的朗读流程各有自己的完成行，轮换重叠会串页）。
        如果 本对象.池恢复运行中 则
            文本.输出("池恢复进行中 请稍候")
            返回
        否则 本对象.朗读运行中 则
            文本.输出("朗读进行中 请稍候")
            返回
        结束 如果
        本对象.点按次数 = 本对象.点按次数 + 1
        变量 第几: 整数 = ((本对象.点按次数 - 1) % 2) + 1
        加载步骤页(第几)
        如果 第几 == 1 则
            池恢复演示()
        否则
            TTS到达复核()
        结束 如果
    结束 事件

    // R7（D-INT-119 补修，载体修法 (b) 缎带点按演示改动）：
    // 同时订阅触摸按下 + 触摸移动 + 触摸抬起——(b) 的分发语义是“只订阅的
    // 事件型透传”（设计稿 §4.3）：没有 DOWN 订阅点按进不了 View 树，WebView
    // 的手势起不来、缎带也点不开；只有 DOWN 订阅、缺 MOVE/UP 时，UP 在
    // native 即返 0 跳过 super，点按的 DOWN+UP 到不齐、onClick 永不完成
    // （缎带按下态粘住、面板不出）。空处理块放行：不印复查行、不推进轮换、
    // 不改其它逻辑；订阅本身即让 dispatch 返回非零、调 super 透传。
    事件 D75演示:触摸移动(x: 整数, y: 整数)
    结束 事件

    事件 D75演示:触摸抬起(x: 整数, y: 整数)
    结束 事件

    事件 D75演示:语音合成就绪(状态: 整数)
        // 状态是 TTS 引擎 onInit 回传值，0 = SUCCESS，-1 = ERROR
        //（机上无可用 TTS 引擎时即 -1；见 tts-demo 注释与 D-INT-72）。
        如果 状态 == 0 则
            文本.输出("语音合成就绪")
        否则
            文本.输出("语音合成失败")
        结束 如果
    结束 事件

    事件 D75演示:语音朗读开始(话语编号: 文本)
        文本.输出("语音朗读开始 " + 话语编号)
    结束 事件

    事件 D75演示:语音朗读完成(话语编号: 文本)
        文本.输出("语音朗读完成 " + 话语编号)
    结束 事件

    事件 D75演示:语音朗读失败(话语编号: 文本)
        // 朗读失败时 朗读流程 的 `等待` 会把失败传播给本方法、末尾
        // 的清旗跑不到；此处清旗，防轮换守卫卡死。
        本对象.朗读运行中 = 假
        文本.输出("语音朗读失败 " + 话语编号)
    结束 事件

    事件 D75演示:网页加载失败(网址: 文本, 错误码: 整数, 描述: 文本)
        // 触发页加载失败时桥任务以事件自带错误码失败，池任务体与等
        // 待者的 `等待` 会把失败向上传播、完成行不出；此处清旗，防
        // 轮换守卫卡死。触发页是 data: URL，正常不应走到这里。
        本对象.池恢复运行中 = 假
        文本.输出("池加载失败")
    结束 事件
结束 类
