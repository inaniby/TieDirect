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
// 子步状态机（B2-E10）：V-E8 两腿（选图成功 + 选择器 BACK 失败）
// 共用第 1 步，返回子步标志；V-E11 三腿（等 50、等 100、坏地址失
// 败）共用第 4 步，进度子步标志；V-E12 两腿（3 秒超时 + 2 秒内按
// 键对照）共用第 5 步，超时子步标志。子步点按不推进轮换（不增
// 点按次数、不重载步骤页——跨文档导航会触发进度事件，可能提前满
// 足待决的进度等待者）；失败腿的复查行沿用 bridge-demo 的“下次
// 点按先打复查行”模式。V-E11 的 50/100 两腿各订阅后加载测试页
// （分开两次加载，不是一次加载双订阅）。悬浮窗在第 2 步懒建（在
// 等悬浮窗触摸方法内 @code 建窗，照抄 overlay-demo 块），不在创
// 建完毕建——避免未授权限时启动即崩（SecurityException）；TTS
// 在创建完毕建（准备语音），onInit 早到正是 V-E10/V-E13 的粘性
// 场景。V-E12/V-E14 的超时等待者不直接 等待（失败会传播致方法死
// 亡），而是存字段 + 设待查标志，由下次点按的复查行读 是否完成/
// 是否成功/是否取消/错误码（沿用 bridge-demo V-E4/V-E5 的复查模式）。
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
    // V-E8：返回任务句柄与复查标志、子步（0 选图成功腿、1 选择器
    // BACK 失败腿）。
    变量 返回任务: 任务<返回数据结果>
    变量 返回待查: 逻辑型
    变量 返回子步: 整数
    // V-E9：悬浮窗懒建标志（第 2 步方法内建窗，只建一次）。
    变量 悬浮窗已建: 逻辑型
    // V-E11：失败腿任务句柄与复查标志、子步（0 等 50、1 等 100、
    // 2 坏地址失败腿）。
    变量 进度失败任务: 任务<空>
    变量 进度失败待查: 逻辑型
    变量 进度子步: 整数
    // V-E12：超时任务句柄与复查标志、子步（0 三秒超时腿、1 两秒
    // 内按键对照腿）。
    变量 超时任务: 任务<整数>
    变量 超时待查: 逻辑型
    变量 超时子步: 整数
    // V-E14：取消任务句柄与复查标志、取消演示运行中标志。
    变量 取消任务: 任务<整数>
    变量 取消待查: 逻辑型
    变量 取消演示运行中: 逻辑型
    // 第 8 步：等按键后退出用的桥任务句柄（销毁失败 count=1 的来源）。
    变量 按键桥任务: 任务<整数>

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
        本对象.返回待查 = 假
        本对象.返回子步 = 0
        本对象.悬浮窗已建 = 假
        本对象.进度失败待查 = 假
        本对象.进度子步 = 0
        本对象.超时待查 = 假
        本对象.超时子步 = 0
        本对象.取消待查 = 假
        本对象.取消演示运行中 = 假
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

    // V-E8：准备选图意图（ACTION_GET_CONTENT + image/*）。
    // 静态字段访问 @code 不支持（overlay-demo 同款限制），动作名用
    // 字面量 "android.intent.action.GET_CONTENT"。
    方法 准备选图意图()
        @code
            android.content.Intent intent = new android.content.Intent("android.intent.action.GET_CONTENT");
            intent.setType("image/*");
            #意图对象 = intent;
        @end
    结束 方法

    // V-E8：等获得返回数据（组合发起 + 等待，设计稿 §5）。桥任务先
    // 存字段再 等待（仿 bridge-demo 等一次按键）；成功腿直接打结果
    // 行并清待查；失败腿（选择器 BACK）等待传播致方法死亡，任务侧
    // 错误码由下次点按的复查行读出（仿 bridge-demo V-E4）。
    @异步方法
    方法 等返回数据()
        准备选图意图()
        本对象.返回任务 = 下一次获得返回数据(本对象.意图对象)
        本对象.返回待查 = 真
        变量 结果: 返回数据结果 = 等待 本对象.返回任务
        本对象.返回待查 = 假
        如果 结果.结果码 == -1 则
            文本.输出("返回数据结果码 -1 数据 " + 结果.数据)
        否则 结果.结果码 == 0 则
            文本.输出("返回数据结果码 0 数据 " + 结果.数据)
        否则
            文本.输出("返回数据结果码其它 数据 " + 结果.数据)
        结束 如果
    结束 方法

    // V-E9：悬浮窗懒建（照抄 overlay-demo 块）。不在创建完毕建——
    // 未授 SYSTEM_ALERT_WINDOW 时 addView 抛 SecurityException，
    // 启动即崩；第 2 步点按时才建（前置：先在系统设置授予权限，
    // 未授记不可测）。只建一次。
    方法 建悬浮窗()
        如果 本对象.悬浮窗已建 则
            返回
        结束 如果
        本对象.悬浮窗已建 = 真
        @code
            android.widget.TextView tv = new android.widget.TextView(#this);
            tv.append("悬浮窗");
            ((android.view.View)tv).setOnTouchListener(new com.example.bridge2demo.TieDirectOverlayListener());
            android.content.Context ctx = ((android.view.View)tv).getContext();
            android.view.WindowManager wm = (android.view.WindowManager)ctx.getSystemService("window");
            android.view.WindowManager$LayoutParams lp = new android.view.WindowManager$LayoutParams(-2, -2, 2038, 8, -3);
            ((android.view.ViewManager)wm).addView(tv, lp);
        @end
    结束 方法

    // V-E9：打印一次悬浮窗触摸（动作 + 四分区区名，仿 bridge-demo
    // 等一次触摸）。精确坐标以 log 的 overlay touch 行为准（±20px），
    // 区名交叉核对；屏尺寸未量到时打明，不猜区。
    方法 打印悬浮窗触摸(动作: 整数, 横: 整数, 纵: 整数, 第几次: 整数)
        变量 前缀: 文本 = "悬浮窗触摸 第二次"
        如果 第几次 == 1 则
            前缀 = "悬浮窗触摸 第一次"
        结束 如果
        变量 动作名: 文本 = "动作其它"
        如果 动作 == 0 则
            动作名 = "动作 0"
        否则 动作 == 1 则
            动作名 = "动作 1"
        结束 如果
        如果 本对象.屏宽 == 0 则
            文本.输出(前缀 + " " + 动作名 + " 未量到屏幕尺寸")
        否则 横 < 本对象.屏宽 / 2 则
            如果 纵 < 本对象.屏高 / 2 则
                文本.输出(前缀 + " " + 动作名 + " 左上区")
            否则
                文本.输出(前缀 + " " + 动作名 + " 左下区")
            结束 如果
        否则
            如果 纵 < 本对象.屏高 / 2 则
                文本.输出(前缀 + " " + 动作名 + " 右上区")
            否则
                文本.输出(前缀 + " " + 动作名 + " 右下区")
            结束 如果
        结束 如果
    结束 方法

    // V-E9：等悬浮窗触摸——一次点按 = 两次顺序等待（设计稿 §6）。
    // 第一次等 DOWN，第二次等 UP（同一按下的抬起；DOWN 分发时恢复
    // 段同步重登记，UP 尚未来到，无竞态）。
    @异步方法
    方法 等悬浮窗触摸()
        建悬浮窗()
        文本.输出("等悬浮窗触摸 点悬浮窗")
        变量 结果: 悬浮窗触摸结果 = 等待 下一次悬浮窗触摸()
        打印悬浮窗触摸(结果.动作, 结果.x, 结果.y, 1)
        变量 结果2: 悬浮窗触摸结果 = 等待 下一次悬浮窗触摸()
        打印悬浮窗触摸(结果2.动作, 结果2.x, 结果2.y, 2)
    结束 方法

    // V-E10 / V-E13 共用：等语音合成就绪（设计稿 §7）。TTS 对象在
    // 创建完毕里已建，onInit 早到正是粘性场景：已就绪时调用即立即
    // 完成（登记后复查）；状态非 0 也完成（状态即结果）。判据是任
    // 务完成、状态值与事件行一致，不是状态必须为 0。
    @异步方法
    方法 等语音合成就绪()
        文本.输出("等语音合成就绪")
        变量 状态: 整数 = 等待 下一次语音合成就绪()
        如果 状态 == 0 则
            文本.输出("语音合成就绪 状态 0")
        否则 状态 == -1 则
            文本.输出("语音合成就绪 状态 -1")
        否则
            文本.输出("语音合成就绪 状态其它")
        结束 如果
    结束 方法

    // V-E11 50 腿：订阅后加载测试页（订阅在先，加载在后）。完成行
    // 本身即证明已达阈值（运行时按 ≥ 阈值匹配）；另打“满格/未满”
    // 分桶（进度 == 100 时满格）以区分跳值直达 100 的情形。
    @异步方法
    方法 等进度50()
        文本.输出("等进度到 50")
        变量 结果: 网页加载进度 = 等待 下一次网页加载进度(50)
        如果 结果.进度 == 100 则
            文本.输出("进度到 50 完成 满格")
        否则
            文本.输出("进度到 50 完成 未满")
        结束 如果
    结束 方法

    // V-E11 100 腿：订阅后加载测试页。完成行进度 = 100（不论是进
    // 度事件的 100 还是完毕配对的 100）。
    @异步方法
    方法 等进度100()
        文本.输出("等进度到 100")
        变量 结果: 网页加载进度 = 等待 下一次网页加载进度(100)
        如果 结果.进度 == 100 则
            文本.输出("进度到 100 完成")
        否则
            文本.输出("进度到 100 完成 进度其它（不应出现）")
        结束 如果
    结束 方法

    // V-E11 失败腿：同一桥调用等失败事件——坏地址的失败事件（11）
    // 到达时任务以事件自带的错误码失败（E7 推广，R-E7 原样透传），
    // 等待 后代码不执行；任务侧错误码由下一次点按的复查行读出。
    @异步方法
    方法 等进度失败()
        变量 结果: 网页加载进度 = 等待 下一次网页加载进度(50)
        文本.输出("进度失败等待者恢复（不应出现）")
    结束 方法

    // V-E11 失败腿入口：先订阅失败等待者、再加载坏地址（订阅在先，
    // 加载在后，无竞态）。
    方法 等进度失败入口()
        文本.输出("等进度失败 坏地址")
        本对象.进度失败任务 = 等进度失败()
        本对象.进度失败待查 = 真
        加载坏地址()
    结束 方法

    // V-E12 超时腿：不直接 等待（失败会传播致方法死亡），存字段 +
    // 设待查标志，由下次点按的复查行读 是否完成/是否成功/是否取消/
    // 错误码（沿用 bridge-demo V-E4/V-E5 的复查模式）。
    方法 等按键超时()
        文本.输出("等按键 3 秒超时 3 秒内不按键")
        本对象.超时任务 = 下一次按键按下(3000)
        本对象.超时待查 = 真
    结束 方法

    // V-E12 对照腿：与超时腿共用同一复查分支——成功 →“已完成
    // （对照：按键先到，无 -3）”，失败码 -3 → 超时行。
    方法 等按键超时对照()
        文本.输出("等按键超时对照 2 秒内按音量下键")
        本对象.超时任务 = 下一次按键按下(3000)
        本对象.超时待查 = 真
    结束 方法

    // V-E14：开始超时等待的取消演示——订阅一次按键等待（10 秒超
    // 时），取消由下一次点按触发（仿 bridge-demo V-E5：运行中点按
    // 即取消，不计轮换）。
    方法 等按键取消演示()
        文本.输出("等按键 10 秒超时 再点按取消")
        本对象.取消任务 = 下一次按键按下(10000)
        本对象.取消待查 = 真
        本对象.取消演示运行中 = 真
    结束 方法

    // V-E14：取消超时等待——直接取消桥任务本身（终态摘除桥条目），
    // 不是取消外层异步方法任务（仿 bridge-demo 取消按键等待）。
    方法 取消超时等待()
        如果 本对象.取消任务.取消() 则
            文本.输出("超时等待已取消")
        否则 本对象.取消任务.是否完成 则
            文本.输出("超时等待已完成 取消无效")
        否则
            文本.输出("超时等待取消失败")
        结束 如果
    结束 方法

    // 第 8 步：等按键后退出——挂起一次按键桥等待者，按 BACK 退出
    // 时销毁使等待者以通用码 1 失败（仿 bridge-demo V-B2）。
    @异步方法
    方法 等一次按键后退出()
        文本.输出("桥等按键后退出 按 BACK 退出，重进读 log")
        本对象.按键桥任务 = 下一次按键按下()
        变量 码: 整数 = 等待 本对象.按键桥任务
        如果 码 == 25 则
            文本.输出("桥按键按下 25")
        否则 码 == 24 则
            文本.输出("桥按键按下 24")
        否则
            文本.输出("桥按键按下 其它键")
        结束 如果
    结束 方法

    // 触摸按下：轮换 + 子步分发 + 复查行（仿 bridge-demo 触摸按下）。
    // 顺序：先打四路复查行（V-E8 失败腿、V-E11 失败腿、V-E12 超时/
    // 对照、V-E14 取消确认），再跑 V-E14 取消阶段（运行中点按即取消，
    // 不计轮换），再跑子步腿（不推进轮换、不重载步骤页），最后正常
    // 轮换（点按次数 +1、算第几、守卫后加载步骤页、分发各步方法）。
    // 子步点按不重载步骤页：跨文档导航会触发进度事件，可能提前满足
    // 待决的进度等待者；V-E11 失败等待者未完成时跳过切回（切回是跨
    // 文档导航，其 page-finished 会把失败等待者误完成为成功，下次
    // 轮换再切）。其余步是同文档 fragment 切换，不重载、不触发
    // page-finished。第 4 步本身跳过重载（随后各腿加载测试页/坏地址
    // 会顶掉本次导航）。
    事件 桥接演示二:触摸按下(x: 整数, y: 整数)
        测量屏幕()
        // 复查 1：V-E8 失败腿（选择器 BACK 取消路）。
        如果 本对象.返回待查 则
            如果 本对象.返回任务.是否完成 则
                本对象.返回待查 = 假
                如果 本对象.返回任务.是否成功 则
                    文本.输出("返回数据复查 成功")
                否则 本对象.返回任务.是否取消 则
                    文本.输出("返回数据复查 已取消")
                否则 本对象.返回任务.错误码 == 1 则
                    文本.输出("返回数据失败 错误码 1（选择器取消）")
                否则
                    文本.输出("返回数据失败 错误码其它")
                结束 如果
            结束 如果
        结束 如果
        // 复查 2：V-E11 失败腿（坏地址配对失败路）。
        如果 本对象.进度失败待查 则
            如果 本对象.进度失败任务.是否完成 则
                本对象.进度失败待查 = 假
                如果 本对象.进度失败任务.是否成功 则
                    文本.输出("进度失败复查 等待者成功（不应出现）")
                否则 本对象.进度失败任务.是否取消 则
                    文本.输出("进度失败复查 等待者取消（不应出现）")
                否则 本对象.进度失败任务.错误码 == 本对象.加载失败事件码 则
                    如果 本对象.进度失败任务.错误码 == 1 则
                        文本.输出("进度失败任务 错误码 1 与事件一致（通用码 不应出现）")
                    否则 本对象.进度失败任务.错误码 == -6 则
                        文本.输出("进度失败任务 错误码 -6 与事件一致")
                    否则 本对象.进度失败任务.错误码 == -2 则
                        文本.输出("进度失败任务 错误码 -2 与事件一致")
                    否则 本对象.进度失败任务.错误码 == -1 则
                        文本.输出("进度失败任务 错误码 -1 与事件一致")
                    否则
                        文本.输出("进度失败任务 错误码其它 与事件一致")
                    结束 如果
                否则
                    文本.输出("进度失败任务 错误码与事件不一致（不应出现）")
                结束 如果
            结束 如果
        结束 如果
        // 复查 3：V-E12 超时腿 / 对照腿共用分支。
        如果 本对象.超时待查 则
            如果 本对象.超时任务.是否完成 则
                本对象.超时待查 = 假
                如果 本对象.超时任务.是否成功 则
                    文本.输出("超时对照 已完成（按键先到，无 -3）")
                否则 本对象.超时任务.是否取消 则
                    文本.输出("超时复查 已取消（不应出现）")
                否则 本对象.超时任务.错误码 == -3 则
                    文本.输出("超时 错误码 -3")
                否则
                    文本.输出("超时复查 错误码其它")
                结束 如果
            结束 如果
        结束 如果
        // 复查 4：V-E14 取消确认（取消后 10 秒到时不得见 -3）。
        如果 本对象.取消待查 则
            如果 本对象.取消任务.是否完成 则
                本对象.取消待查 = 假
                如果 本对象.取消任务.是否取消 则
                    文本.输出("超时等待已取消 10 秒到时无 -3")
                否则 本对象.取消任务.是否成功 则
                    文本.输出("取消复查 已完成（不应出现）")
                否则
                    文本.输出("取消复查 失败码其它")
                结束 如果
            结束 如果
        结束 如果
        // V-E14 取消阶段：运行中点按即取消，不计轮换。
        如果 本对象.取消演示运行中 则
            取消超时等待()
            本对象.取消演示运行中 = 假
            返回
        结束 如果
        // 子步腿：不推进轮换、不重载步骤页。
        如果 本对象.点按次数 > 0 则
            变量 当前第几: 整数 = ((本对象.点按次数 - 1) % 8) + 1
            如果 当前第几 == 1 且 本对象.返回子步 == 1 则
                本对象.返回子步 = 0
                等返回数据()
                返回
            否则 当前第几 == 4 且 本对象.进度子步 == 1 则
                本对象.进度子步 = 2
                等进度100()
                加载正常页()
                返回
            否则 当前第几 == 4 且 本对象.进度子步 == 2 则
                本对象.进度子步 = 0
                等进度失败入口()
                返回
            否则 当前第几 == 5 且 本对象.超时子步 == 1 则
                本对象.超时子步 = 0
                等按键超时对照()
                返回
            结束 如果
        结束 如果
        // 正常轮换。
        本对象.点按次数 = 本对象.点按次数 + 1
        变量 第几: 整数 = ((本对象.点按次数 - 1) % 8) + 1
        变量 切回步骤页: 逻辑型 = 真
        如果 第几 == 4 则
            切回步骤页 = 假
        结束 如果
        如果 本对象.进度失败待查 则
            如果 本对象.进度失败任务.是否完成 == 假 则
                切回步骤页 = 假
            结束 如果
        结束 如果
        如果 切回步骤页 则
            加载步骤页(第几)
        结束 如果
        如果 第几 == 1 则
            等返回数据()
            本对象.返回子步 = 1
        否则 第几 == 2 则
            等悬浮窗触摸()
        否则 第几 == 3 则
            等语音合成就绪()
        否则 第几 == 4 则
            等进度50()
            加载正常页()
            本对象.进度子步 = 1
        否则 第几 == 5 则
            等按键超时()
            本对象.超时子步 = 1
        否则 第几 == 6 则
            等语音合成就绪()
        否则 第几 == 7 则
            等按键取消演示()
        否则
            等一次按键后退出()
        结束 如果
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
