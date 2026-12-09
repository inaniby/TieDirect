// tiedirect:language=zh
// 第 4 阶段第一批 B1-4：语音朗读停止事件演示（设计稿 §4.5、§8.2）。
// 点按屏幕轮换演示，每 3 次一轮：第 1 次 V-T1 事件块接停止、第 2 次
// V-T2 桥等停止、第 3 次 V-T3 取消不产生停止。仅限有 TTS 引擎的手
// 机（与 V-C6 同款口径）；无引擎时各步报“长朗读失败 语音合成未就
// 绪”，本演示在该机上不可测。
// 长文本共 74 字（标点在内），正常朗读约 15–20 秒，远大于两次点按
// 的间隔——第 1/2 步的冲掉发生在同一 点按内（长朗读刚起即被短朗读
// 冲掉），第 3 步取消后须等约 15–20 秒才见朗读完成行。
// 步骤页仿 d75-demo：3 步全列、高亮当前步；日志除 logcat 外还写
// 应用私有目录 test-log.txt（全局机制，每行带 HH:MM:SS.mmm 时间戳）。
// 轮换守卫（d75-demo 同款）：任一步的朗读在途时再点按不推进轮换、
// 只印“朗读进行中 请稍候”——第 3 步的长朗读须读完才放行，否则下
// 一步的新朗读会冲掉它、多出一条停止行，污染 V-T3 的“全程无停止
// 行”判定。第 1/2 步的长朗读任务失败复查在下一次点按开头先印
// （coro-demo V-C3 / taskgroup-demo V-G2 同款形态）。
// 真机测试步骤（供 B1-4 汇总进测试说明 stage3/W12-TEST-INSTRUCTIONS.md）：
//   V-T1：点按到第 1 次 → log 见“语音朗读停止 <长文本编号>”；下
//     一次点按开头见复查行“长朗读任务失败 错误码 1”（D-77 (b)
//     既有行为：被冲话语的朗读任务以通用码 1 失败）。
//   V-T2：点按到第 2 次 → log 先见“语音朗读停止 <长文本编号>”
//     （事件行），再见“桥等到停止 <长文本编号>”（桥行）；事件行
//     在前、桥行在后。
//   V-T3：点按到第 3 次 → log 见“已取消长朗读任务”，等约 15–20
//     秒 → 见“语音朗读完成 <长文本编号>”，且全程无“语音朗读停
//     止”行；取消后朗读仍继续是预期（协作式取消，V-C3 同款）。
包名 示例.语音停止演示

导入 结绳.安卓

@附加能力("语音合成")
类 语音停止演示 : 活动
    变量 网页: WebView
    变量 语音: TextToSpeech
    变量 点按次数: 整数
    变量 顶移: 整数
    变量 长文本: 文本
    变量 长朗读任务: 任务<空>
    变量 短朗读任务: 任务<空>
    变量 桥停止任务: 任务<文本>
    变量 长失败待复查: 逻辑型
    变量 朗读运行中: 逻辑型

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
            if (第几 == 1) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23list{padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=list><div class=s id=s1><b>1 事件块接停止</b><br>点按后朗读长文本，随即被短文本冲掉，见语音朗读停止</div><div class=s id=s2><b>2 桥等停止</b><br>点按后桥等停止，同样冲掉长文本，先见事件行、再见桥行</div><div class=s id=s3><b>3 取消不产生停止</b><br>点按后朗读长文本随即取消，等朗读完成，全程无停止行</div></div>#s1");
            else if (第几 == 2) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23list{padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=list><div class=s id=s1><b>1 事件块接停止</b><br>点按后朗读长文本，随即被短文本冲掉，见语音朗读停止</div><div class=s id=s2><b>2 桥等停止</b><br>点按后桥等停止，同样冲掉长文本，先见事件行、再见桥行</div><div class=s id=s3><b>3 取消不产生停止</b><br>点按后朗读长文本随即取消，等朗读完成，全程无停止行</div></div>#s2");
            else wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23list{padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=list><div class=s id=s1><b>1 事件块接停止</b><br>点按后朗读长文本，随即被短文本冲掉，见语音朗读停止</div><div class=s id=s2><b>2 桥等停止</b><br>点按后桥等停止，同样冲掉长文本，先见事件行、再见桥行</div><div class=s id=s3><b>3 取消不产生停止</b><br>点按后朗读长文本随即取消，等朗读完成，全程无停止行</div></div>#s3");
        @end
    结束 方法

    事件 语音停止演示:创建完毕()
        准备界面()
        本对象.点按次数 = 0
        本对象.顶移 = 0
        本对象.长文本 = "这是一段很长的朗读文字，用来演示语音朗读停止事件。请在朗读结束之前把它冲掉，这样就能看到停止事件出现。朗读还在继续，请不要着急，慢慢听它读完这段话。"
        本对象.长失败待复查 = 假
        本对象.朗读运行中 = 假
        @code
            #语音 = new android.speech.tts.TextToSpeech(#this, new com.example.ttsstopdemo.TieDirectTtsInitListener());
            #语音.setOnUtteranceProgressListener(new com.example.ttsstopdemo.TieDirectTtsProgressListener());
        @end
        @code
            android.webkit.WebView wv = #网页;
            // D-INT-109：须给 WebView 挂 TieDirectWebViewClient，否则
            // onPageFinished 永不到达 native 侧（WebView 默认 client
            // 是空操作）。类本身后端恒发射（DEX 里有类、native 也已
            // 注册），缺的只是这一行挂接。照 bridge-demo 的放法挂在
            // 创建完毕（不在 准备界面 的 onCreate 里，见该处 TD-F-511
            // 注释）。setWebViewClient 是 void 调用，无带值 return，
            // 不触 TD-F-511。
            wv.setWebViewClient(new com.example.ttsstopdemo.TieDirectWebViewClient());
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
        文本.输出("语音停止演示：点按屏幕轮换演示，3 次一轮：1 事件块接停止、2 桥等停止、3 取消不产生停止")
    结束 事件

    // V-T1 复查（下一次点按开头）：读已存的长朗读任务句柄。被冲话
    // 语的朗读任务以通用码 1 失败（D-77 (b) 既有行为）；若任务成功
    // 或错误码不是 1、或仍未终态，均印异常行（防线）。
    方法 长朗读失败复查()
        如果 本对象.长朗读任务.是否完成 则
            如果 本对象.长朗读任务.是否成功 则
                文本.输出("长朗读任务失败异常 任务成功")
            否则 本对象.长朗读任务.错误码 == 1 则
                文本.输出("长朗读任务失败 错误码 1")
            否则
                文本.输出("长朗读任务失败异常 错误码不对")
            结束 如果
        否则
            文本.输出("长朗读任务失败异常 任务未完成")
        结束 如果
    结束 方法

    // V-T1：事件块接停止。长朗读（任务形态，不等待）随即被短朗读
    // （QUEUE_FLUSH）冲掉 → onStop 到达 → 停止事件块跑（印“语音
    // 朗读停止 <长文本编号>”），长朗读任务以通用码 1 失败（复查在
    // 下一次点按开头）。未就绪时朗读任务同步失败（不挂起），须在
    // 冲掉前查终态——直接冲掉会让短朗读也失败、且无停止事件可测。
    @异步方法
    方法 事件块接停止演示()
        本对象.长朗读任务 = 本对象.语音.朗读(本对象.长文本)
        如果 本对象.长朗读任务.是否完成 则
            如果 本对象.长朗读任务.错误码 == -1 则
                文本.输出("长朗读失败 语音合成未就绪")
            否则
                文本.输出("长朗读失败")
            结束 如果
        否则
            本对象.朗读运行中 = 真
            本对象.长失败待复查 = 真
            本对象.短朗读任务 = 本对象.语音.朗读("你好")
        结束 如果
    结束 方法

    // V-T2：桥等停止。先登记桥等待者（`下一次语音朗读停止()` 的调
    // 用即登记，bridge-demo 等一次按键同款），再同样冲掉长文本 →
    // 桥任务完成，印“桥等到停止 <编号>”。事件块先跑、桥后完成
    // （桥设计 §8 的共存顺序），故 log 里事件行在前、桥行在后。
    // 未就绪时取消桥等待者（否则无停止到达、桥任务永挂起）。
    @异步方法
    方法 桥等停止演示()
        本对象.桥停止任务 = 下一次语音朗读停止()
        本对象.长朗读任务 = 本对象.语音.朗读(本对象.长文本)
        如果 本对象.长朗读任务.是否完成 则
            如果 本对象.长朗读任务.错误码 == -1 则
                文本.输出("长朗读失败 语音合成未就绪")
            否则
                文本.输出("长朗读失败")
            结束 如果
            本对象.桥停止任务.取消()
        否则
            本对象.朗读运行中 = 真
            本对象.长失败待复查 = 真
            本对象.短朗读任务 = 本对象.语音.朗读("你好")
            变量 编号: 文本 = 等待 本对象.桥停止任务
            文本.输出("桥等到停止 " + 编号)
        结束 如果
    结束 方法

    // V-T3：取消不产生停止。朗读长文本后立即取消其任务（协作式取
    // 消，只置标志）；朗读继续到完成，语音朗读完成事件块印“语音
    // 朗读完成 <编号>”，全程无停止行。取消后不设失败复查（任务以
    // 已取消终态，不以错误码 1 失败），轮换守卫由语音朗读完成事
    // 件块清旗。
    @异步方法
    方法 取消不产生停止演示()
        本对象.长朗读任务 = 本对象.语音.朗读(本对象.长文本)
        如果 本对象.长朗读任务.是否完成 则
            如果 本对象.长朗读任务.错误码 == -1 则
                文本.输出("长朗读失败 语音合成未就绪")
            否则
                文本.输出("长朗读失败")
            结束 如果
        否则
            本对象.朗读运行中 = 真
            如果 本对象.长朗读任务.取消() 则
                文本.输出("已取消长朗读任务")
            否则
                文本.输出("取消长朗读任务失败")
            结束 如果
        结束 如果
    结束 方法

    事件 语音停止演示:触摸按下(x: 整数, y: 整数)
        // 复查（上一轮留下的）：先印复查行，再跑当轮（coro-demo V-C3
        // 同款形态）。轮换守卫拦住时复查仍跑——失败行不受守卫影响。
        如果 本对象.长失败待复查 则
            本对象.长失败待复查 = 假
            长朗读失败复查()
        结束 如果
        // 运行中再点按不推进轮换：等当步跑完再点按（d75-demo 同款）。
        如果 本对象.朗读运行中 则
            文本.输出("朗读进行中 请稍候")
            返回
        结束 如果
        本对象.点按次数 = 本对象.点按次数 + 1
        变量 第几: 整数 = ((本对象.点按次数 - 1) % 3) + 1
        加载步骤页(第几)
        如果 第几 == 1 则
            事件块接停止演示()
        否则 第几 == 2 则
            桥等停止演示()
        否则
            取消不产生停止演示()
        结束 如果
    结束 事件

    // R7（D-INT-119 补修，载体修法 (b) 缎带点按演示改动）：
    // 同时订阅触摸按下 + 触摸移动 + 触摸抬起——(b) 的分发语义是“只订阅的
    // 事件型透传”（设计稿 §4.3）：没有 DOWN 订阅点按进不了 View 树，WebView
    // 的手势起不来、缎带也点不开；只有 DOWN 订阅、缺 MOVE/UP 时，UP 在
    // native 即返 0 跳过 super，点按的 DOWN+UP 到不齐、onClick 永不完成
    // （缎带按下态粘住、面板不出）。空处理块放行：不印复查行、不推进轮换、
    // 不改其它逻辑；订阅本身即让 dispatch 返回非零、调 super 透传。
    事件 语音停止演示:触摸移动(x: 整数, y: 整数)
    结束 事件

    事件 语音停止演示:触摸抬起(x: 整数, y: 整数)
    结束 事件

    事件 语音停止演示:语音合成就绪(状态: 整数)
        // 状态是 TTS 引擎 onInit 回传值，0 = SUCCESS，-1 = ERROR
        //（机上无可用 TTS 引擎时即 -1；见 tts-demo 注释与 D-INT-72）。
        如果 状态 == 0 则
            文本.输出("语音合成就绪")
        否则
            文本.输出("语音合成失败")
        结束 如果
    结束 事件

    事件 语音停止演示:语音朗读开始(话语编号: 文本)
        文本.输出("语音朗读开始 " + 话语编号)
    结束 事件

    事件 语音停止演示:语音朗读完成(话语编号: 文本)
        // 任一话语的完成都清轮换守卫：第 1/2 步的短朗读完成、第 3 步
        // 的长朗读完成；被冲的长话语无完成事件（只有停止事件），不
        // 经此处清旗。
        本对象.朗读运行中 = 假
        文本.输出("语音朗读完成 " + 话语编号)
    结束 事件

    事件 语音停止演示:语音朗读失败(话语编号: 文本)
        // 朗读失败时清旗，防轮换守卫卡死（d75-demo 同款）。
        本对象.朗读运行中 = 假
        文本.输出("语音朗读失败 " + 话语编号)
    结束 事件

    事件 语音停止演示:语音朗读停止(话语编号: 文本)
        文本.输出("语音朗读停止 " + 话语编号)
    结束 事件
结束 类
