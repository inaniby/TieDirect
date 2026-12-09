// tiedirect:language=zh
// 第 4 阶段第一批 B1-4：通知任务形态演示（设计稿 §3.6、§8.1）。
// 点按屏幕轮换演示，每 3 次一轮：第 1 次 V-N2 无权限发送、第 2 次
// V-N1 前置申请通知权限、第 3 次 V-N1 发送通知；V-N3 是 V-N1 通过
// 后再点按第 3 步一次（标题不同、通知栏仍只有一条通知）。
// 步骤页仿 d75-demo：3 步全列、高亮当前步；日志除 logcat 外还写
// 应用私有目录 test-log.txt（全局机制，每行带 HH:MM:SS.mmm 时间戳）。
// 第 3 步的标题每轮交替（通知标题一 / 通知标题二），供 V-N3 核对
// “第二次的标题覆盖第一次”。
// 真机测试步骤（供 B1-4 汇总进测试说明 stage3/W12-TEST-INSTRUCTIONS.md）：
//   V-N2：全新安装（权限未授予），点按到第 1 次 → log 见“通知发送
//     失败 错误码 -1”；通知栏无新通知；应用不崩。
//   V-N1：点按到第 2 次 → 系统弹出通知权限申请框，点“允许”→ log
//     见“通知权限已授予”；再点按到第 3 次 → log 见“通知已发送”，
//     下拉通知栏可见一条通知，标题与正文与演示写的一致。
//   V-N3：V-N1 通过后，再点按第 3 步发送一次（标题不同）→ 通知栏
//     仍只有一条通知，标题为第二次的标题；log 见两次“通知已发送”。
包名 示例.通知演示

导入 结绳.安卓

@附加权限("android.permission.POST_NOTIFICATIONS")
类 通知演示 : 活动
    变量 网页: WebView
    变量 点按次数: 整数
    变量 顶移: 整数
    变量 通知已发过: 逻辑型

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

    // 步骤页：WebView 首页，3 步全列、高亮当前步。:target + fragment：
    // 整份 HTML 一份内容、每步一份全量字面量（只差末尾 fragment；
    // @code 内字符串 + 无 DEX 形态 TD-I-102，拼串走不通；语言也无整
    // 数转文本）。同文档 fragment 切换不重载页面、不触发
    // page-finished。D-INT-107：data: URL 里文档部分的 # 须写 %23
    // （裸 # 即 fragment 起点，文档在首个 # 处截断致白屏）；末尾 #sN
    // 是唯一的合法 fragment。
    方法 加载步骤页(第几: 整数)
        @code
            android.webkit.WebView wv = #网页;
            if (第几 == 1) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23list{padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=list><div class=s id=s1><b>1 无权限发送</b><br>点按后直接发送通知，未申请权限，应见通知发送失败 错误码 -1</div><div class=s id=s2><b>2 申请通知权限</b><br>点按后弹出系统权限申请框，点允许后见通知权限已授予</div><div class=s id=s3><b>3 发送通知</b><br>点按后发送通知，见通知已发送，下拉通知栏见一条通知</div></div>#s1");
            else if (第几 == 2) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23list{padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=list><div class=s id=s1><b>1 无权限发送</b><br>点按后直接发送通知，未申请权限，应见通知发送失败 错误码 -1</div><div class=s id=s2><b>2 申请通知权限</b><br>点按后弹出系统权限申请框，点允许后见通知权限已授予</div><div class=s id=s3><b>3 发送通知</b><br>点按后发送通知，见通知已发送，下拉通知栏见一条通知</div></div>#s2");
            else wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23list{padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=list><div class=s id=s1><b>1 无权限发送</b><br>点按后直接发送通知，未申请权限，应见通知发送失败 错误码 -1</div><div class=s id=s2><b>2 申请通知权限</b><br>点按后弹出系统权限申请框，点允许后见通知权限已授予</div><div class=s id=s3><b>3 发送通知</b><br>点按后发送通知，见通知已发送，下拉通知栏见一条通知</div></div>#s3");
        @end
    结束 方法

    事件 通知演示:创建完毕()
        准备界面()
        本对象.点按次数 = 0
        本对象.顶移 = 0
        本对象.通知已发过 = 假
        @code
            android.webkit.WebView wv = #网页;
            // D-INT-109：须给 WebView 挂 TieDirectWebViewClient，否则
            // onPageFinished 永不到达 native 侧（WebView 默认 client
            // 是空操作）。类本身后端恒发射（DEX 里有类、native 也已
            // 注册），缺的只是这一行挂接。照 bridge-demo 的放法挂在
            // 创建完毕（不在 准备界面 的 onCreate 里，见该处 TD-F-511
            // 注释）。setWebViewClient 是 void 调用，无带值 return，
            // 不触 TD-F-511。
            wv.setWebViewClient(new com.example.notifydemo.TieDirectWebViewClient());
            // D-INT-108 同款：WebView 按 WindowInsets 下移
            // （statusBars + captionBar），让步骤页文字完整可见。
            // 监听不能放进 准备界面 的 onCreate 里：TD-F-511 规定
            // 生命周期体内不得带值返回，监听的 return insets; 放
            // 在 onCreate 的 @code 里会报 TD-F-511。顶移同步存
            // #顶移 字段（先拷 Java 局部再写字段，D-INT-68 形态）。
            android.view.View wvView = (android.view.View) wv;
            android.view.View.OnApplyWindowInsetsListener insetsListener = new android.view.View.OnApplyWindowInsetsListener() {
                public android.view.WindowInsets onApplyWindowInsets(android.view.View v, android.view.WindowInsets insets) {
                    android.graphics.Insets top = insets.getInsets(android.view.WindowInsets.Type.statusBars() | android.view.WindowInsets.Type.captionBar());
                    int t = top.top;
                    v.setTranslationY((float) t);
                    #顶移 = t;
                    return insets;
                }
            };
            wvView.setOnApplyWindowInsetsListener(insetsListener);
            wvView.requestApplyInsets();
        @end
        加载步骤页(1)
        文本.输出("通知演示：点按屏幕轮换演示，3 次一轮：1 无权限发送、2 申请通知权限、3 发送通知")
    结束 事件

    // V-N2：未授权时发送任务以 -1 失败（设计稿 §3.2、§8.1）。
    //   发送通知 是同步完成/同步失败的任务形态（不登记），故任务在
    //   返回时已终态——先存后查终态（coro-demo 朗读流程同款），直接
    //   `等待` 会把失败传播给本方法、无输出。已授予时本步会成功、
    //   印“通知已发送”——那是正确行为，V-N2 须在全新安装（权限未
    //   授予）时测。
    @异步方法
    方法 无权限发送演示()
        变量 任务: 任务<空> = 发送通知("通知标题一", "通知任务形态演示正文")
        如果 任务.是否完成 则
            如果 任务.是否成功 则
                文本.输出("通知已发送")
            否则 任务.错误码 == -1 则
                文本.输出("通知发送失败 错误码 -1")
            否则 任务.错误码 == -2 则
                文本.输出("通知发送失败 错误码 -2")
            否则
                文本.输出("通知发送失败")
            结束 如果
        否则
            等待 任务
            文本.输出("通知已发送")
        结束 如果
    结束 方法

    // V-N1 前置：申请通知权限（coro-demo 申请权限流程同款形态）。
    //   允许后印“通知权限已授予”；拒绝/永久拒绝各印对应行。
    @异步方法
    方法 申请通知权限演示()
        变量 许可: 权限结果 = 等待 请求权限("android.permission.POST_NOTIFICATIONS")
        如果 许可.已授予 则
            文本.输出("通知权限已授予")
        否则 许可.永久拒绝 则
            文本.输出("通知权限已拒绝 永久拒绝")
        否则
            文本.输出("通知权限已拒绝")
        结束 如果
    结束 方法

    // V-N1 发送 + V-N3 覆盖：发送通知，任务完成即印“通知已发送”。
    //   标题每轮交替（通知标题一 / 通知标题二）：V-N1 首发标题一，
    //   V-N3 再发标题二，固定通知 id 1 使第二条覆盖第一条，通知栏
    //   仍只有一条通知、标题为第二次的标题。
    @异步方法
    方法 发送通知演示()
        变量 标题: 文本 = "通知标题一"
        如果 本对象.通知已发过 则
            标题 = "通知标题二"
            本对象.通知已发过 = 假
        否则
            本对象.通知已发过 = 真
        结束 如果
        变量 任务: 任务<空> = 发送通知(标题, "通知任务形态演示正文")
        如果 任务.是否完成 则
            如果 任务.是否成功 则
                文本.输出("通知已发送")
            否则 任务.错误码 == -1 则
                文本.输出("通知发送失败 错误码 -1")
            否则 任务.错误码 == -2 则
                文本.输出("通知发送失败 错误码 -2")
            否则
                文本.输出("通知发送失败")
            结束 如果
        否则
            等待 任务
            文本.输出("通知已发送")
        结束 如果
    结束 方法

    事件 通知演示:触摸按下(x: 整数, y: 整数)
        本对象.点按次数 = 本对象.点按次数 + 1
        变量 第几: 整数 = ((本对象.点按次数 - 1) % 3) + 1
        加载步骤页(第几)
        如果 第几 == 1 则
            无权限发送演示()
        否则 第几 == 2 则
            申请通知权限演示()
        否则
            发送通知演示()
        结束 如果
    结束 事件

    // R7（D-INT-119 补修，载体修法 (b) 缎带点按演示改动）：
    // 同时订阅触摸按下 + 触摸移动 + 触摸抬起——(b) 的分发语义是“只订阅的
    // 事件型透传”（设计稿 §4.3）：没有 DOWN 订阅点按进不了 View 树，WebView
    // 的手势起不来、缎带也点不开；只有 DOWN 订阅、缺 MOVE/UP 时，UP 在
    // native 即返 0 跳过 super，点按的 DOWN+UP 到不齐、onClick 永不完成
    // （缎带按下态粘住、面板不出）。空处理块放行：不印复查行、不推进轮换、
    // 不改其它逻辑；订阅本身即让 dispatch 返回非零、调 super 透传。
    事件 通知演示:触摸移动(x: 整数, y: 整数)
    结束 事件

    事件 通知演示:触摸抬起(x: 整数, y: 整数)
    结束 事件
结束 类
