// tiedirect:language=zh
// 桥第二批演示（第 4 阶段桥第二批，设计 stage4/STAGE4-BRIDGE-BATCH2-DESIGN.md）。
//
// 8 步一轮（点按轮换，第 8 步等按键后退出）：
//   1 等获得返回数据（V-E8，组合发起 + 等待；选图成功 + 选择器 BACK 失败）
//   2 等悬浮窗触摸（V-E9）
//   3 等语音合成就绪（V-E10）
//   4 等网页加载进度（V-E11，阈值 50/100 + 坏地址失败配对）
//   5 超时（V-E12，等按键 3 秒超时，码 -3；对照：2 秒内按音量下键正常完成）
//   6 粘性（V-E13，已就绪后调用即完成，不得见第二次 onInit）
//   7 超时等待的取消（V-E14，等按键 10 秒超时，2 秒内点按取消）
//   8 等按键后退出（销毁失败，同 bridge-demo 第 8 步判据）
//
// 骨架（B2-E0）：WebView + 步骤页 + R7 订阅 + 创建完毕接线；
// 桥方法调用与分发在 B2-E10 接线（新桥方法随 B2-E1–B2-E6 落地）。
// 步骤页照 bridge-demo 形态：8 步全列、高亮当前步、日志落 test-log.txt；
// 本演示无广播步骤，顶栏是标题、不是发送按钮，故触摸按下无顶栏坐标分支。
// D-INT-107：data: URL 里文档部分的 # 须写 %23；末尾 #sN 是唯一的合法 fragment。
// D-INT-108：insets 监听挂创建完毕，顶移存 #顶移 字段。
包名 示例.桥接演示二

导入 结绳.安卓

@附加能力("语音合成")
@附加权限("android.permission.SYSTEM_ALERT_WINDOW")
类 桥接演示二 : 活动
    变量 网页: WebView
    变量 点按次数: 整数
    变量 屏宽: 整数
    变量 屏高: 整数
    变量 顶移: 整数
    变量 语音: TextToSpeech
    变量 意图对象: Intent
    变量 加载失败事件码: 整数

    方法 测量屏幕()
        @code
            android.view.View vw = (android.view.View) #网页;
            int w = vw.getWidth();
            int h = vw.getHeight();
            #屏宽 = w;
            #屏高 = h;
        @end
    结束 方法

    // 步骤页：WebView 首页，8 步全列、高亮当前步。:target + fragment：
    // 整份 HTML 一份内容、7 份全量字面量（每步一份，只差末尾 fragment；
    // @code 内字符串 + 无 DEX 形态 TD-I-102，拼串走不通；语言也无整
    // 数转文本）。同文档 fragment 切换不重载页面、不触发
    // page-finished；V-E11 切走后切回是跨文档导航，才走守卫（见触摸按下）。
    方法 加载步骤页(第几: 整数)
        @code
            android.webkit.WebView wv = #网页;
            if (第几 == 1) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23bar{position:fixed;top:0;left:0;right:0;height:15vh;background:%231565c0;color:%23fff;text-align:center;line-height:15vh;font-size:34px}%23list{margin-top:15vh;padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=bar>桥接演示二</div><div id=list><div class=s id=s1><b>1 等获得返回数据</b><br>点按后选图，见结果码 -1 与数据 URI；再选一次、选择器按 BACK，见失败复查行</div><div class=s id=s2><b>2 等悬浮窗触摸</b><br>前置：先在系统设置授予悬浮窗权限；点按后点悬浮窗，见动作 0 与左上区</div><div class=s id=s3><b>3 等语音合成就绪</b><br>点按后见就绪行与状态值</div><div class=s id=s4><b>4 等网页加载进度</b><br>点按后见 50 与 100 完成行，再点按见失败复查行</div><div class=s id=s5><b>5 超时</b><br>点按后 3 秒内不按键，见错误码 -3；对照：2 秒内按音量下键见正常完成</div><div class=s id=s6><b>6 粘性</b><br>点按后立即见就绪行，log 只有一条 onInit</div><div class=s id=s7><b>7 超时等待的取消</b><br>点按后见取消演示，再点按见已取消，10 秒到时不见 -3</div><div class=s id=s8><b>8 等按键后退出</b><br>点按后按 BACK 退出，重进读 log</div></div>#s1");
            else if (第几 == 2) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23bar{position:fixed;top:0;left:0;right:0;height:15vh;background:%231565c0;color:%23fff;text-align:center;line-height:15vh;font-size:34px}%23list{margin-top:15vh;padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=bar>桥接演示二</div><div id=list><div class=s id=s1><b>1 等获得返回数据</b><br>点按后选图，见结果码 -1 与数据 URI；再选一次、选择器按 BACK，见失败复查行</div><div class=s id=s2><b>2 等悬浮窗触摸</b><br>前置：先在系统设置授予悬浮窗权限；点按后点悬浮窗，见动作 0 与左上区</div><div class=s id=s3><b>3 等语音合成就绪</b><br>点按后见就绪行与状态值</div><div class=s id=s4><b>4 等网页加载进度</b><br>点按后见 50 与 100 完成行，再点按见失败复查行</div><div class=s id=s5><b>5 超时</b><br>点按后 3 秒内不按键，见错误码 -3；对照：2 秒内按音量下键见正常完成</div><div class=s id=s6><b>6 粘性</b><br>点按后立即见就绪行，log 只有一条 onInit</div><div class=s id=s7><b>7 超时等待的取消</b><br>点按后见取消演示，再点按见已取消，10 秒到时不见 -3</div><div class=s id=s8><b>8 等按键后退出</b><br>点按后按 BACK 退出，重进读 log</div></div>#s2");
            else if (第几 == 3) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23bar{position:fixed;top:0;left:0;right:0;height:15vh;background:%231565c0;color:%23fff;text-align:center;line-height:15vh;font-size:34px}%23list{margin-top:15vh;padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=bar>桥接演示二</div><div id=list><div class=s id=s1><b>1 等获得返回数据</b><br>点按后选图，见结果码 -1 与数据 URI；再选一次、选择器按 BACK，见失败复查行</div><div class=s id=s2><b>2 等悬浮窗触摸</b><br>前置：先在系统设置授予悬浮窗权限；点按后点悬浮窗，见动作 0 与左上区</div><div class=s id=s3><b>3 等语音合成就绪</b><br>点按后见就绪行与状态值</div><div class=s id=s4><b>4 等网页加载进度</b><br>点按后见 50 与 100 完成行，再点按见失败复查行</div><div class=s id=s5><b>5 超时</b><br>点按后 3 秒内不按键，见错误码 -3；对照：2 秒内按音量下键见正常完成</div><div class=s id=s6><b>6 粘性</b><br>点按后立即见就绪行，log 只有一条 onInit</div><div class=s id=s7><b>7 超时等待的取消</b><br>点按后见取消演示，再点按见已取消，10 秒到时不见 -3</div><div class=s id=s8><b>8 等按键后退出</b><br>点按后按 BACK 退出，重进读 log</div></div>#s3");
            else if (第几 == 4) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23bar{position:fixed;top:0;left:0;right:0;height:15vh;background:%231565c0;color:%23fff;text-align:center;line-height:15vh;font-size:34px}%23list{margin-top:15vh;padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=bar>桥接演示二</div><div id=list><div class=s id=s1><b>1 等获得返回数据</b><br>点按后选图，见结果码 -1 与数据 URI；再选一次、选择器按 BACK，见失败复查行</div><div class=s id=s2><b>2 等悬浮窗触摸</b><br>前置：先在系统设置授予悬浮窗权限；点按后点悬浮窗，见动作 0 与左上区</div><div class=s id=s3><b>3 等语音合成就绪</b><br>点按后见就绪行与状态值</div><div class=s id=s4><b>4 等网页加载进度</b><br>点按后见 50 与 100 完成行，再点按见失败复查行</div><div class=s id=s5><b>5 超时</b><br>点按后 3 秒内不按键，见错误码 -3；对照：2 秒内按音量下键见正常完成</div><div class=s id=s6><b>6 粘性</b><br>点按后立即见就绪行，log 只有一条 onInit</div><div class=s id=s7><b>7 超时等待的取消</b><br>点按后见取消演示，再点按见已取消，10 秒到时不见 -3</div><div class=s id=s8><b>8 等按键后退出</b><br>点按后按 BACK 退出，重进读 log</div></div>#s4");
            else if (第几 == 5) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23bar{position:fixed;top:0;left:0;right:0;height:15vh;background:%231565c0;color:%23fff;text-align:center;line-height:15vh;font-size:34px}%23list{margin-top:15vh;padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=bar>桥接演示二</div><div id=list><div class=s id=s1><b>1 等获得返回数据</b><br>点按后选图，见结果码 -1 与数据 URI；再选一次、选择器按 BACK，见失败复查行</div><div class=s id=s2><b>2 等悬浮窗触摸</b><br>前置：先在系统设置授予悬浮窗权限；点按后点悬浮窗，见动作 0 与左上区</div><div class=s id=s3><b>3 等语音合成就绪</b><br>点按后见就绪行与状态值</div><div class=s id=s4><b>4 等网页加载进度</b><br>点按后见 50 与 100 完成行，再点按见失败复查行</div><div class=s id=s5><b>5 超时</b><br>点按后 3 秒内不按键，见错误码 -3；对照：2 秒内按音量下键见正常完成</div><div class=s id=s6><b>6 粘性</b><br>点按后立即见就绪行，log 只有一条 onInit</div><div class=s id=s7><b>7 超时等待的取消</b><br>点按后见取消演示，再点按见已取消，10 秒到时不见 -3</div><div class=s id=s8><b>8 等按键后退出</b><br>点按后按 BACK 退出，重进读 log</div></div>#s5");
            else if (第几 == 6) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23bar{position:fixed;top:0;left:0;right:0;height:15vh;background:%231565c0;color:%23fff;text-align:center;line-height:15vh;font-size:34px}%23list{margin-top:15vh;padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=bar>桥接演示二</div><div id=list><div class=s id=s1><b>1 等获得返回数据</b><br>点按后选图，见结果码 -1 与数据 URI；再选一次、选择器按 BACK，见失败复查行</div><div class=s id=s2><b>2 等悬浮窗触摸</b><br>前置：先在系统设置授予悬浮窗权限；点按后点悬浮窗，见动作 0 与左上区</div><div class=s id=s3><b>3 等语音合成就绪</b><br>点按后见就绪行与状态值</div><div class=s id=s4><b>4 等网页加载进度</b><br>点按后见 50 与 100 完成行，再点按见失败复查行</div><div class=s id=s5><b>5 超时</b><br>点按后 3 秒内不按键，见错误码 -3；对照：2 秒内按音量下键见正常完成</div><div class=s id=s6><b>6 粘性</b><br>点按后立即见就绪行，log 只有一条 onInit</div><div class=s id=s7><b>7 超时等待的取消</b><br>点按后见取消演示，再点按见已取消，10 秒到时不见 -3</div><div class=s id=s8><b>8 等按键后退出</b><br>点按后按 BACK 退出，重进读 log</div></div>#s6");
            else if (第几 == 7) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23bar{position:fixed;top:0;left:0;right:0;height:15vh;background:%231565c0;color:%23fff;text-align:center;line-height:15vh;font-size:34px}%23list{margin-top:15vh;padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=bar>桥接演示二</div><div id=list><div class=s id=s1><b>1 等获得返回数据</b><br>点按后选图，见结果码 -1 与数据 URI；再选一次、选择器按 BACK，见失败复查行</div><div class=s id=s2><b>2 等悬浮窗触摸</b><br>前置：先在系统设置授予悬浮窗权限；点按后点悬浮窗，见动作 0 与左上区</div><div class=s id=s3><b>3 等语音合成就绪</b><br>点按后见就绪行与状态值</div><div class=s id=s4><b>4 等网页加载进度</b><br>点按后见 50 与 100 完成行，再点按见失败复查行</div><div class=s id=s5><b>5 超时</b><br>点按后 3 秒内不按键，见错误码 -3；对照：2 秒内按音量下键见正常完成</div><div class=s id=s6><b>6 粘性</b><br>点按后立即见就绪行，log 只有一条 onInit</div><div class=s id=s7><b>7 超时等待的取消</b><br>点按后见取消演示，再点按见已取消，10 秒到时不见 -3</div><div class=s id=s8><b>8 等按键后退出</b><br>点按后按 BACK 退出，重进读 log</div></div>#s7");
            else wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:26px;line-height:1.5;padding:20px}h1{font-size:34px}</style><h1>等按键后退出</h1><p>已挂起等按键等待者</p><p>按 BACK 退出，重进读 log</p><p>过：bridge waiters failed on destroy: count=1 code=1</p>");
        @end
    结束 方法

    方法 加载正常页()
        @code
            android.webkit.WebView wv = #网页;
            wv.loadUrl("data:text/html,<h1>桥加载二</h1>");
        @end
    结束 方法

    // 坏地址用本机回环未监听端口：无 DNS、无需联网，connect 即拒，
    // onReceivedError 带 WebView 错误码 -6（ERROR_CONNECT）；若机上
    // 实际码不是 -6，以事件行与任务行一致且不为通用码 1 为准（R-E7
    // 原样透传，见测试说明 V-E11）。
    方法 加载坏地址()
        @code
            android.webkit.WebView wv = #网页;
            wv.loadUrl("http://127.0.0.1:9/");
        @end
    结束 方法

    // 准备界面：建 WebView（抄 bridge-demo；onCreate 覆写里建实例并
    // setContentView——创建完毕里的 #this.setContentView 不走，#this
    // 的 Java 调用只在生命周期覆写里决议）。
    方法 准备界面()
        @code
            protected void onCreate(android.os.Bundle savedInstanceState) {
                super.onCreate(savedInstanceState);
                #网页 = new android.webkit.WebView(#this);
                #this.setContentView(#网页);
            }
        @end
    结束 方法

    // 准备语音：建 TextToSpeech（抄 tts-demo；只挂 init 监听——本演示
    // 只等就绪，不朗读，不挂 utterance 进度监听）。
    // D-INT-72：须 @附加能力("语音合成")，否则 Android 11+ 包可见性
    // 拦住 TTS 引擎服务、onInit 回 -1。
    方法 准备语音()
        @code
            #语音 = new android.speech.tts.TextToSpeech(#this, new com.example.bridge2demo.TieDirectTtsInitListener());
        @end
    结束 方法

    事件 桥接演示二:创建完毕()
        准备界面()
        准备语音()
        本对象.点按次数 = 0
        本对象.加载失败事件码 = 0
        本对象.屏宽 = 0
        本对象.屏高 = 0
        本对象.顶移 = 0
        @code
            android.webkit.WebView wv = #网页;
            wv.setWebViewClient(new com.example.bridge2demo.TieDirectWebViewClient());
            // V-E11 进度事件须挂 WebChromeClient（onProgressChanged），
            // 抄 webview-demo；D-INT-109：须显式 setWebViewClient，
            // 否则 onPageFinished 永不到达、桥永不完成。
            wv.setWebChromeClient(new com.example.bridge2demo.TieDirectWebChromeClient());
            // 应用侧去不掉；WebView 按 WindowInsets 下移
            // （statusBars + captionBar），让步骤页蓝条与白字完整
            // 可见。抄 bridge-demo 的 D-INT-94 监听原样搬进本块
            // （不在 准备界面 的 onCreate 里：TD-F-511 规定生命
            // 周期体内不得带值返回，监听的 return insets; 放在
            // onCreate 的 @code 里会报 TD-F-511）。监听器每次
            // insets 变化都重算为当前 top（绝对值、幂等），标题栏
            // 消失即回 0，不留空隙。顶移同步存 #顶移 字段（先拷
            // Java 局部再写字段，D-INT-68 形态），供触摸按下算顶
            // 栏命中区（本演示顶栏不是按钮，暂不作命中判断，字段
            // 仍保留供后续步骤复用）。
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
        文本.输出("桥接演示二：点按屏幕轮换演示，8 次一轮：1 等获得返回数据、2 等悬浮窗触摸、3 等语音合成就绪、4 等网页加载进度、5 超时、6 粘性、7 超时等待的取消、8 等按键后退出")
    结束 事件

    // 骨架版触摸按下（B2-E0）：只轮换步骤页；分发与复查行在 B2-E10 接线。
    // V-E11 切走后切回是跨文档导航，失败等待者未完成时跳过切回（同
    // bridge-demo 守卫，B2-E10 随分发一起补）。
    事件 桥接演示二:触摸按下(x: 整数, y: 整数)
        测量屏幕()
        本对象.点按次数 = 本对象.点按次数 + 1
        变量 第几: 整数 = ((本对象.点按次数 - 1) % 8) + 1
        加载步骤页(第几)
        文本.输出("桥接演示二：演示方法待接线（B2-E10）")
    结束 事件

    // R7（D-INT-119，载体修法 (b) V-D118-1 缎带点按演示改动）：
    // 同时订阅触摸按下 + 触摸移动 + 触摸抬起——(b) 的分发语义是“只订阅的
    // 事件型透传”（设计稿 §4.3）：没有 DOWN 订阅点按进不了 View 树，WebView
    // 的手势起不来、缎带也点不开；只有 DOWN 订阅、缺 MOVE/UP 时，UP 在
    // native 即返 0 跳过 super，点按的 DOWN+UP 到不齐、onClick 永不完成
    // （缎带按下态粘住、面板不出）。空处理块放行：不印复查行、不推进轮换、
    // 不改其它逻辑；订阅本身即让 dispatch 返回非零、调 super 透传。
    事件 桥接演示二:触摸移动(x: 整数, y: 整数)
    结束 事件

    事件 桥接演示二:触摸抬起(x: 整数, y: 整数)
    结束 事件

    // V-E12 对照轮 / V-E14：按键事件行（桥等待者完成时事件块先行，
    // 设计稿 §5.4）；事件块不消费按键，系统音量界面仍出现。
    事件 桥接演示二:按键按下(按键码: 整数)
        如果 按键码 == 25 则
            文本.输出("事件：按键按下 25")
        否则 按键码 == 24 则
            文本.输出("事件：按键按下 24")
        否则
            文本.输出("事件：按键按下 其它键")
        结束 如果
    结束 事件

    // V-E11 失败路事件侧：错误码与任务侧复查行比对（R-E7 原样透传）。
    事件 桥接演示二:网页加载失败(网址: 文本, 错误码: 整数, 描述: 文本)
        本对象.加载失败事件码 = 错误码
        如果 错误码 == -6 则
            文本.输出("事件：网页加载失败 错误码 -6 " + 网址)
        否则 错误码 == -2 则
            文本.输出("事件：网页加载失败 错误码 -2 " + 网址)
        否则 错误码 == -1 则
            文本.输出("事件：网页加载失败 错误码 -1 " + 网址)
        否则 错误码 == 1 则
            文本.输出("事件：网页加载失败 错误码 1 " + 网址)
        否则
            文本.输出("事件：网页加载失败 错误码其它 " + 网址)
        结束 如果
    结束 事件
结束 类
