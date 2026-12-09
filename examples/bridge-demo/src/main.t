// tiedirect:language=zh
// 第 4 阶段事件 → 任务桥演示工程（E10）。
// 点按屏幕轮换演示，每 8 次一轮：第 1 次 V-E1 等按键、第 2 次 V-E2
// 等触摸、第 3 次 V-E3 等广播、第 4 次 V-E4 等加载、第 5 次 V-E5
// 取消、第 6 次 V-E6 等两次按键、第 7 次 V-E7 共存演示、第 8 次
// V-B2 等按键后退出（挂起桥等待者，按 BACK 退出，销毁时等待者以
// 通用码 1 失败，见第二批小修补设计稿 §6.2）。V-E5 开始
// 后，下一次点按是取消（不计轮换）；V-E4 的失败复查行在下一次点
// 按时先打印（仿 coro-demo 取消传播复查行），再跑当轮演示。
// 整数没有转文本的路（见 code-a-demo 注“整数转文本无现成路，逐值
// 判”），按键码/错误码一律逐值判后打字面行；触摸坐标打四分区的区
// 名（屏宽/屏高由 @code 读 WebView 实测尺寸，不写死像素）。
// 真机测试步骤（供 E10 汇总进测试说明 stage3/W12-TEST-INSTRUCTIONS.md）：
//   V-E1：点按到第 1 次 → 见“桥等按键中 按音量下键”；按音量下键 →
//     先见“事件：按键按下 25”，再见“桥按键按下 25”。
//   V-E2：点按到第 2 次 → 见“桥等触摸中 再点按屏幕”；第 3 次点按
//     请点屏幕左上四分之一区域——本次点按既是被等的触摸、又轮换
//     到第 3 页，故先见“桥等广播中 …”（第 3 页开始行），随后见
//     “桥触摸按下 左上区”（事件先行、桥后恢复，见 V-E7 同款顺序）。
//   V-E3：见“桥等广播中 …”后（不要再点按），发广播
//     adb shell am broadcast -a com.example.bridge.PING -p com.example.bridgedemo
//     → 见“收到广播 com.example.bridge.PING”。
//   V-E4：点按到第 4 次 → 见“桥等加载中”，随后见“桥加载成功
//     data:text/html,<h1>桥加载</h1>”与“事件：网页加载失败 错误码 -6
//     http://127.0.0.1:9/”；等 3 秒再点按一次 → 先见“桥加载失败任务
//     错误码 -6 与事件一致”，再跑第 5 页。
//   V-E5：第 5 页见“桥取消演示 再点按屏幕取消”后，再点按一次 →
//     见“桥等按键已取消”（不计轮换）；再按音量下键 → 只见
//     “事件：按键按下 25”，不得见“桥按键按下 25”；继续点按轮换回
//     第 1 页再按音量下键 → 应再见“桥按键按下 25”（重复等按键正常）。
//   V-E6：点按到第 6 次 → 见“桥等两次按键 按一次音量下键”与两行
//     “桥等按键中 …”；按一次音量下键 → 见两行“桥按键按下 25”。
//   V-E7：点按到第 7 次 → 见“桥共存演示 按音量下键”；按音量下键 →
//     先见“事件：按键按下 25”，再见“桥按键按下 25”，且系统音量界面
//     仍出现（桥不消费事件）。
//   V-B2：点按到第 8 次 → 见“桥等按键后退出 按 BACK 退出，重进读 log”
//     与小页“等按键后退出”；按 BACK 退出 → 重进后读 test-log，见
//     “bridge waiters failed on destroy: count=1 code=1”；无崩溃。
//     BACK 不触发按键事件（两载体皆然），等待者留在销毁时失败，不
//     会被 BACK 先完成。
包名 示例.桥接演示

导入 结绳.安卓

@附加权限("android.permission.INTERNET")
类 桥接演示 : 活动
    变量 网页: WebView
    变量 点按次数: 整数
    // V-E5 取消用的桥任务句柄：等一次按键 把下一次按键按下() 建的
    // 桥任务存这里，取消直接取消桥任务本身（E6 终态摘除桥条目），
    // 不是取消外层异步方法任务。
    变量 按键桥任务: 任务<整数>
    // V-E4 失败路：等加载失败 的任务句柄与事件侧错误码，失败复查
    // 在下一次点按时读（`等待` 失败传播，无异常机制，想自行处理
    // 先查任务状态，见协程设计 S4-N7）。
    变量 加载失败任务: 任务<空>
    变量 加载失败事件码: 整数
    变量 加载失败待查: 逻辑型
    变量 取消演示运行中: 逻辑型
    // V-E2 分区用的屏幕尺寸（@code 实测，不写死像素）。
    变量 屏宽: 整数
    变量 屏高: 整数
    // D-INT-108：insets 监听（创建完毕里挂）把 WebView 下移的像素数
    // （statusBars + captionBar 高）。触摸按下算顶栏命中区用：
    // MotionEvent y 是窗口坐标，不随 setTranslationY 变，蓝条在窗
    // 口里占 [顶移, 顶移 + 屏高 15%]。
    变量 顶移: 整数

    // WebView 创建沿用 webview-demo 的 准备界面 形态：onCreate 覆写
    // 里建实例并 setContentView（创建完毕里的 #this.setContentView
    // 不走——#this 的 Java 调用只在生命周期覆写里决议）。
    // D-INT-108：此前漏了 webview-demo 的 D-INT-94 insets 监听，
    // WebView 顶端被系统标题栏盖住约 289 像素（实测，见 D-INT-108
    // 修复说明），蓝条只露底部、白字落在标题栏后看不见。监听原样
    // 搬进 创建完毕（不在本方法里：TD-F-511 规定生命周期体内不得
    // 带值返回，监听的 return insets; 放在 onCreate 的 @code 里
    // 会报 TD-F-511；webview-demo 的监听本来就在 创建完毕）。
    方法 准备界面()
        @code
            protected void onCreate(android.os.Bundle savedInstanceState) {
                super.onCreate(savedInstanceState);
                #网页 = new android.webkit.WebView(#this);
                #this.setContentView(#网页);
            }
        @end
    结束 方法

    // D-INT-68 探针形态：字段先拷到 Java 局部再读方法，结果赋 #字段。
    方法 测量屏幕()
        @code
            android.view.View vw = (android.view.View) #网页;
            int w = vw.getWidth();
            int h = vw.getHeight();
            #屏宽 = w;
            #屏高 = h;
        @end
    结束 方法

    // 步骤页：WebView 首页，7 步全列、高亮当前步。:target + fragment：
    // 整份 HTML 一份内容、7 份全量字面量（每步一份，只差末尾 fragment；
    // @code 内字符串 + 无 DEX 形态 TD-I-102，拼串走不通；语言也无整
    // 数转文本）。同文档 fragment 切换不重载页面、不触发
    // page-finished；V-E4 切走后切回是跨文档导航，才走守卫（见触摸按下）。
    // D-INT-107：data: URL 里文档部分的 # 须写 %23（裸 # 即 fragment
    // 起点，文档在首个 # 处截断致白屏）；末尾 #sN 是唯一的合法 fragment。
    方法 加载步骤页(第几: 整数)
        @code
            android.webkit.WebView wv = #网页;
            if (第几 == 1) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23bar{position:fixed;top:0;left:0;right:0;height:15vh;background:%231565c0;color:%23fff;text-align:center;line-height:15vh;font-size:34px}%23list{margin-top:15vh;padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=bar>发送广播</div><div id=list><div class=s id=s1><b>1 等按键</b><br>点按后按音量下键，先见事件行，再见桥行</div><div class=s id=s2><b>2 等触摸</b><br>点按后，再点左上区，见精确坐标与左上区</div><div class=s id=s3><b>3 等广播</b><br>点顶部发送广播，见收到广播</div><div class=s id=s4><b>4 等加载</b><br>点按后见加载成功与失败行，再点按见复查行</div><div class=s id=s5><b>5 取消</b><br>点按后见取消演示，再点按见已取消，按键只见事件行</div><div class=s id=s6><b>6 等两次按键</b><br>点按后见两行等按键中，按一次音量下键见两行桥按键按下</div><div class=s id=s7><b>7 共存</b><br>点按后按音量下键，先见事件行，再见桥行，音量界面出现</div></div>#s1");
            else if (第几 == 2) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23bar{position:fixed;top:0;left:0;right:0;height:15vh;background:%231565c0;color:%23fff;text-align:center;line-height:15vh;font-size:34px}%23list{margin-top:15vh;padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=bar>发送广播</div><div id=list><div class=s id=s1><b>1 等按键</b><br>点按后按音量下键，先见事件行，再见桥行</div><div class=s id=s2><b>2 等触摸</b><br>点按后，再点左上区，见精确坐标与左上区</div><div class=s id=s3><b>3 等广播</b><br>点顶部发送广播，见收到广播</div><div class=s id=s4><b>4 等加载</b><br>点按后见加载成功与失败行，再点按见复查行</div><div class=s id=s5><b>5 取消</b><br>点按后见取消演示，再点按见已取消，按键只见事件行</div><div class=s id=s6><b>6 等两次按键</b><br>点按后见两行等按键中，按一次音量下键见两行桥按键按下</div><div class=s id=s7><b>7 共存</b><br>点按后按音量下键，先见事件行，再见桥行，音量界面出现</div></div>#s2");
            else if (第几 == 3) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23bar{position:fixed;top:0;left:0;right:0;height:15vh;background:%231565c0;color:%23fff;text-align:center;line-height:15vh;font-size:34px}%23list{margin-top:15vh;padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=bar>发送广播</div><div id=list><div class=s id=s1><b>1 等按键</b><br>点按后按音量下键，先见事件行，再见桥行</div><div class=s id=s2><b>2 等触摸</b><br>点按后，再点左上区，见精确坐标与左上区</div><div class=s id=s3><b>3 等广播</b><br>点顶部发送广播，见收到广播</div><div class=s id=s4><b>4 等加载</b><br>点按后见加载成功与失败行，再点按见复查行</div><div class=s id=s5><b>5 取消</b><br>点按后见取消演示，再点按见已取消，按键只见事件行</div><div class=s id=s6><b>6 等两次按键</b><br>点按后见两行等按键中，按一次音量下键见两行桥按键按下</div><div class=s id=s7><b>7 共存</b><br>点按后按音量下键，先见事件行，再见桥行，音量界面出现</div></div>#s3");
            else if (第几 == 4) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23bar{position:fixed;top:0;left:0;right:0;height:15vh;background:%231565c0;color:%23fff;text-align:center;line-height:15vh;font-size:34px}%23list{margin-top:15vh;padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=bar>发送广播</div><div id=list><div class=s id=s1><b>1 等按键</b><br>点按后按音量下键，先见事件行，再见桥行</div><div class=s id=s2><b>2 等触摸</b><br>点按后，再点左上区，见精确坐标与左上区</div><div class=s id=s3><b>3 等广播</b><br>点顶部发送广播，见收到广播</div><div class=s id=s4><b>4 等加载</b><br>点按后见加载成功与失败行，再点按见复查行</div><div class=s id=s5><b>5 取消</b><br>点按后见取消演示，再点按见已取消，按键只见事件行</div><div class=s id=s6><b>6 等两次按键</b><br>点按后见两行等按键中，按一次音量下键见两行桥按键按下</div><div class=s id=s7><b>7 共存</b><br>点按后按音量下键，先见事件行，再见桥行，音量界面出现</div></div>#s4");
            else if (第几 == 5) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23bar{position:fixed;top:0;left:0;right:0;height:15vh;background:%231565c0;color:%23fff;text-align:center;line-height:15vh;font-size:34px}%23list{margin-top:15vh;padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=bar>发送广播</div><div id=list><div class=s id=s1><b>1 等按键</b><br>点按后按音量下键，先见事件行，再见桥行</div><div class=s id=s2><b>2 等触摸</b><br>点按后，再点左上区，见精确坐标与左上区</div><div class=s id=s3><b>3 等广播</b><br>点顶部发送广播，见收到广播</div><div class=s id=s4><b>4 等加载</b><br>点按后见加载成功与失败行，再点按见复查行</div><div class=s id=s5><b>5 取消</b><br>点按后见取消演示，再点按见已取消，按键只见事件行</div><div class=s id=s6><b>6 等两次按键</b><br>点按后见两行等按键中，按一次音量下键见两行桥按键按下</div><div class=s id=s7><b>7 共存</b><br>点按后按音量下键，先见事件行，再见桥行，音量界面出现</div></div>#s5");
            else if (第几 == 6) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23bar{position:fixed;top:0;left:0;right:0;height:15vh;background:%231565c0;color:%23fff;text-align:center;line-height:15vh;font-size:34px}%23list{margin-top:15vh;padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=bar>发送广播</div><div id=list><div class=s id=s1><b>1 等按键</b><br>点按后按音量下键，先见事件行，再见桥行</div><div class=s id=s2><b>2 等触摸</b><br>点按后，再点左上区，见精确坐标与左上区</div><div class=s id=s3><b>3 等广播</b><br>点顶部发送广播，见收到广播</div><div class=s id=s4><b>4 等加载</b><br>点按后见加载成功与失败行，再点按见复查行</div><div class=s id=s5><b>5 取消</b><br>点按后见取消演示，再点按见已取消，按键只见事件行</div><div class=s id=s6><b>6 等两次按键</b><br>点按后见两行等按键中，按一次音量下键见两行桥按键按下</div><div class=s id=s7><b>7 共存</b><br>点按后按音量下键，先见事件行，再见桥行，音量界面出现</div></div>#s6");
            else if (第几 == 7) wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:22px;line-height:1.4}%23bar{position:fixed;top:0;left:0;right:0;height:15vh;background:%231565c0;color:%23fff;text-align:center;line-height:15vh;font-size:34px}%23list{margin-top:15vh;padding:6px 10px}.s{padding:8px;margin:6px 0;border-left:6px solid %23ccc}.s:target{background:%23fff3cd;border-left-color:%23f0ad4e}</style><div id=bar>发送广播</div><div id=list><div class=s id=s1><b>1 等按键</b><br>点按后按音量下键，先见事件行，再见桥行</div><div class=s id=s2><b>2 等触摸</b><br>点按后，再点左上区，见精确坐标与左上区</div><div class=s id=s3><b>3 等广播</b><br>点顶部发送广播，见收到广播</div><div class=s id=s4><b>4 等加载</b><br>点按后见加载成功与失败行，再点按见复查行</div><div class=s id=s5><b>5 取消</b><br>点按后见取消演示，再点按见已取消，按键只见事件行</div><div class=s id=s6><b>6 等两次按键</b><br>点按后见两行等按键中，按一次音量下键见两行桥按键按下</div><div class=s id=s7><b>7 共存</b><br>点按后按音量下键，先见事件行，再见桥行，音量界面出现</div></div>#s7");
            else wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><style>body{margin:0;font-size:26px;line-height:1.5;padding:20px}h1{font-size:34px}</style><h1>等按键后退出</h1><p>已挂起等按键等待者</p><p>按 BACK 退出，重进读 log</p><p>过：bridge waiters failed on destroy: count=1 code=1</p>");
        @end
    结束 方法

    方法 加载正常页()
        @code
            android.webkit.WebView wv = #网页;
            wv.loadUrl("data:text/html,<h1>桥加载</h1>");
        @end
    结束 方法

    // 坏地址用本机回环未监听端口：无 DNS、无需联网，connect 即拒，
    // onReceivedError 带 WebView 错误码 -6（ERROR_CONNECT）；若机上
    // 实际码不是 -6，以事件行与任务行一致且不为通用码 1 为准（R-E7
    // 原样透传，见测试说明 V-E4）。
    方法 加载坏地址()
        @code
            android.webkit.WebView wv = #网页;
            wv.loadUrl("http://127.0.0.1:9/");
        @end
    结束 方法

    事件 桥接演示:创建完毕()
        准备界面()
        本对象.点按次数 = 0
        本对象.加载失败事件码 = 0
        本对象.加载失败待查 = 假
        本对象.取消演示运行中 = 假
        本对象.屏宽 = 0
        本对象.屏高 = 0
        本对象.顶移 = 0
        注册广播接收器("com.example.bridge.PING")
        @code
            android.webkit.WebView wv = #网页;
            wv.setWebViewClient(new com.example.bridgedemo.TieDirectWebViewClient());
            // D-INT-108：标题栏是系统画的 caption bar（D-INT-93），
            // 应用侧去不掉；WebView 按 WindowInsets 下移
            // （statusBars + captionBar），让步骤页蓝条与白字完整
            // 可见。抄 webview-demo 的 D-INT-94 监听原样搬进本块
            // （不在 准备界面 的 onCreate 里：TD-F-511 规定生命
            // 周期体内不得带值返回，监听的 return insets; 放在
            // onCreate 的 @code 里会报 TD-F-511）。监听器每次
            // insets 变化都重算为当前 top（绝对值、幂等），标题栏
            // 消失即回 0，不留空隙。顶移同步存 #顶移 字段（先拷
            // Java 局部再写字段，D-INT-68 形态），供触摸按下算顶
            // 栏命中区（见触摸按下注释）。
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
        文本.输出("桥接演示：点按屏幕轮换演示，8 次一轮：1 等按键、2 等触摸、3 等广播、4 等加载、5 取消、6 等两次按键、7 共存、8 等按键后退出")
    结束 事件

    // V-E1 / V-E5 / V-E6 / V-E7 共用：等下一次按键按下（设计稿 §3.1）。
    // 桥任务先存字段再 `等待`（字段任务形态，仿 coro-demo 长任务等待者），
    // V-E5 取消时直接取消该桥任务。
    @异步方法
    方法 等一次按键()
        文本.输出("桥等按键中 按音量下键")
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

    // V-E2：等下一次触摸按下（设计稿 §3.2，触摸结果 x/y）。
    // 坐标打四分区区名：与点按位置大体一致即算过（区名须与点按所在
    // 四分之一区域一致）；屏尺寸未量到时打明，不猜区。
    @异步方法
    方法 等一次触摸()
        文本.输出("桥等触摸中 再点按屏幕")
        变量 结果: 触摸结果 = 等待 下一次触摸按下()
        如果 本对象.屏宽 == 0 则
            文本.输出("桥触摸按下 未量到屏幕尺寸")
        否则 结果.x < 本对象.屏宽 / 2 则
            如果 结果.y < 本对象.屏高 / 2 则
                文本.输出("桥触摸按下 左上区")
            否则
                文本.输出("桥触摸按下 左下区")
            结束 如果
        否则
            如果 结果.y < 本对象.屏高 / 2 则
                文本.输出("桥触摸按下 右上区")
            否则
                文本.输出("桥触摸按下 右下区")
            结束 如果
        结束 如果
    结束 方法

    // V-E3：等下一次广播（设计稿 §3.2，广播结果.动作回显过滤值）。
    // 接收器在创建完毕里已注册（仿 permission-demo）；未注册时桥任
    // 务以通用码 1 立即失败、不静默挂起（设计稿 §5.2）。
    @异步方法
    方法 等一次广播()
        文本.输出("桥等广播中 com.example.bridge.PING")
        变量 结果: 广播结果 = 等待 下一次广播("com.example.bridge.PING")
        文本.输出("收到广播 " + 结果.动作)
    结束 方法

    // V-E4 成功路：等下一次网页加载完毕，成功后串行走失败路
    // （设计稿 §4.1“加载完再往下走是典型串行流程”）。
    // 先订阅失败等待者、再调加载坏地址（订阅在先，加载在后，无竞态）。
    @异步方法
    方法 等加载成功()
        变量 网址: 文本 = 等待 下一次网页加载完毕()
        文本.输出("桥加载成功 " + 网址)
        本对象.加载失败任务 = 等加载失败()
        本对象.加载失败待查 = 真
        加载坏地址()
    结束 方法

    // V-E4 失败路：同一桥调用等失败事件——失败事件到达时任务以事
    // 件自带的错误码失败（E7 成对事件，R-E7 原样透传），`等待` 后
    // 代码不执行；任务侧错误码由下一次点按的复查行读出。
    @异步方法
    方法 等加载失败()
        变量 网址: 文本 = 等待 下一次网页加载完毕()
        文本.输出("桥加载失败等待者恢复（不应出现） " + 网址)
    结束 方法

    // V-E4 入口：先订阅成功等待者、再加载正常页（订阅在先，加载在后）。
    方法 加载演示()
        文本.输出("桥等加载中")
        等加载成功()
        加载正常页()
    结束 方法

    // V-E5：开始取消演示——订阅一次按键等待，取消由下一次点按触发
    // （仿 coro-demo 长任务：运行中点按即取消，不计轮换）。
    方法 开始取消演示()
        文本.输出("桥取消演示 再点按屏幕取消")
        等一次按键()
        本对象.取消演示运行中 = 真
    结束 方法

    方法 取消按键等待()
        如果 本对象.按键桥任务.取消() 则
            文本.输出("桥等按键已取消")
        否则 本对象.按键桥任务.是否完成 则
            文本.输出("桥等按键已完成 取消无效")
        否则
            文本.输出("桥等按键取消失败")
        结束 如果
    结束 方法

    // V-E6：两个任务同等一次按键（设计稿 §7 广播语义，各得一份结果）。
    方法 等两次按键()
        文本.输出("桥等两次按键 按一次音量下键")
        等一次按键()
        等一次按键()
    结束 方法

    // V-E7：同一按键既有事件块又有桥等待（设计稿 §8 共存，事件先行）。
    方法 共存演示()
        文本.输出("桥共存演示 按音量下键")
        等一次按键()
    结束 方法

    // V-B2（第二批小修补）：等按键后退出——挂起一次按键桥等待者，
    // 按 BACK 退出时销毁使等待者以通用码 1 失败（修补 1 映射层），
    // log 见“bridge waiters failed on destroy: count=1 code=1”。
    // BACK 不触发按键事件（两载体皆然），等待者不会被 BACK 先完成。
    // 若先按了音量键，等待者正常完成（同 等一次按键 口径），不走
    // 销毁失败路。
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

    事件 桥接演示:触摸按下(x: 整数, y: 整数)
        测量屏幕()
        // 第 3 件：步骤页顶栏是发送广播按钮——点按落进顶栏即发广播，
        // 不推进轮换、不跑 V-E4 复查与取消分支。坐标分发，不走 JS 桥：
        // WebView 收不到触摸 DOWN（void 处理函数返回值未指定，载体
        // 跳过 super.dispatchTouchEvent），HTML 按钮的点按永远触发
        // 不了。坐标系（D-INT-108）：载体 dispatchTouchEvent 里
        // MotionEvent 的 getX/getY 是窗口坐标（相对 DecorView 左
        // 上），不随 WebView 的 setTranslationY 变；屏高是 WebView
        // 布局高（也不随下移变），本事件刚量的屏高与触摸坐标同系。
        // 创建完毕 的 insets 监听把 WebView 下移 顶移 后，蓝条在窗
        // 口里占 [顶移, 顶移 + 屏高 15%]，故命中区是
        // 顶移 <= y < 顶移 + 屏高 16%（视觉栏 15vh、命中区放 1%
        // 余量）。顶移为 0（监听未触发时）退化为旧式 y < 屏高
        // 16%；屏高为 0 时上界为 顶移、y < 顶移 不成立，自动落回
        // 正常轮换。监听挂在 创建完毕（见该处注释：TD-F-511 不许
        // 生命周期体内带值返回，监听不能放进 onCreate）。
        如果 y >= 本对象.顶移 且 y < (本对象.顶移 + 本对象.屏高 * 16 / 100) 则
            发送广播("com.example.bridge.PING")
            返回
        结束 如果
        // V-E4 失败复查（仿 coro-demo 取消传播复查行）：先打复查行，
        // 再跑当轮演示；失败未到时不打行、不清旗，下次点按再查。
        如果 本对象.加载失败待查 则
            如果 本对象.加载失败任务.是否完成 则
                本对象.加载失败待查 = 假
                如果 本对象.加载失败任务.是否成功 则
                    文本.输出("桥加载失败复查 等待者成功（不应出现）")
                否则 本对象.加载失败任务.是否取消 则
                    文本.输出("桥加载失败复查 等待者取消（不应出现）")
                否则 本对象.加载失败任务.错误码 == 本对象.加载失败事件码 则
                    如果 本对象.加载失败任务.错误码 == 1 则
                        文本.输出("桥加载失败任务 错误码 1 与事件一致（通用码 不应出现）")
                    否则 本对象.加载失败任务.错误码 == -6 则
                        文本.输出("桥加载失败任务 错误码 -6 与事件一致")
                    否则 本对象.加载失败任务.错误码 == -2 则
                        文本.输出("桥加载失败任务 错误码 -2 与事件一致")
                    否则 本对象.加载失败任务.错误码 == -1 则
                        文本.输出("桥加载失败任务 错误码 -1 与事件一致")
                    否则
                        文本.输出("桥加载失败任务 错误码其它 与事件一致")
                    结束 如果
                否则
                    文本.输出("桥加载失败任务 错误码与事件不一致（不应出现）")
                结束 如果
            结束 如果
        结束 如果
        如果 本对象.取消演示运行中 则
            取消按键等待()
            本对象.取消演示运行中 = 假
        否则
            本对象.点按次数 = 本对象.点按次数 + 1
            变量 第几: 整数 = ((本对象.点按次数 - 1) % 8) + 1
            // 步骤页高亮切步：V-E4 当步跳过（随后加载正常页会顶掉
            // 本次导航）；失败等待者未完成时跳过（切回是跨文档导航，
            // 其 page-finished 会把失败等待者误完成为成功，下次轮
            // 换再切）。其余步是同文档 fragment 切换，不重载、不触
            // 发 page-finished。是否完成只在待查时读（任务未建时
            // 字段为空，不直接读）。
            变量 切回步骤页: 逻辑型 = 真
            如果 第几 == 4 则
                切回步骤页 = 假
            结束 如果
            如果 本对象.加载失败待查 则
                如果 本对象.加载失败任务.是否完成 == 假 则
                    切回步骤页 = 假
                结束 如果
            结束 如果
            如果 切回步骤页 则
                加载步骤页(第几)
            结束 如果
            如果 第几 == 1 则
                等一次按键()
            否则 第几 == 2 则
                等一次触摸()
            否则 第几 == 3 则
                等一次广播()
            否则 第几 == 4 则
                加载演示()
            否则 第几 == 5 则
                开始取消演示()
            否则 第几 == 6 则
                等两次按键()
            否则 第几 == 7 则
                共存演示()
            否则
                等一次按键后退出()
            结束 如果
        结束 如果
    结束 事件

    // R7（D-INT-119，载体修法 (b) V-D118-1 缎带点按演示改动）：
    // 同时订阅触摸按下 + 触摸移动 + 触摸抬起——(b) 的分发语义是“只订阅的
    // 事件型透传”（设计稿 §4.3）：没有 DOWN 订阅点按进不了 View 树，WebView
    // 的手势起不来、缎带也点不开；只有 DOWN 订阅、缺 MOVE/UP 时，UP 在
    // native 即返 0 跳过 super，点按的 DOWN+UP 到不齐、onClick 永不完成
    // （缎带按下态粘住、面板不出）。空处理块放行：不印复查行、不推进轮换、
    // 不改其它逻辑；订阅本身即让 dispatch 返回非零、调 super 透传。
    事件 桥接演示:触摸移动(x: 整数, y: 整数)
    结束 事件

    事件 桥接演示:触摸抬起(x: 整数, y: 整数)
    结束 事件

    // V-E7 事件侧：同一按键的事件块先于桥恢复跑（设计稿 §5.4 事件块
    // 先行）；事件块不消费按键，系统音量界面仍出现（设计稿 §8）。
    事件 桥接演示:按键按下(按键码: 整数)
        如果 按键码 == 25 则
            文本.输出("事件：按键按下 25")
        否则 按键码 == 24 则
            文本.输出("事件：按键按下 24")
        否则
            文本.输出("事件：按键按下 其它键")
        结束 如果
    结束 事件

    // V-E4 失败路事件侧：错误码与任务侧复查行比对（R-E7 原样透传）。
    事件 桥接演示:网页加载失败(网址: 文本, 错误码: 整数, 描述: 文本)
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
