// tiedirect:language=zh
// WebView + JS 桥演示（第 3 段 W10；P3-8 (a)）。
//
// 形态（W8/W10 试探验证）：字段持有 WebView（stdlib/WebView.t 指代
// 类），onCreate 覆写里建实例并 setContentView（创建完毕里的
// #this.setContentView 不走——#this 的 Java 调用只在生命周期覆写里
// 决议），创建完毕里把字段先拷到 Java 局部再调四个方法——#字段 作
// addJavascriptInterface 的接收者时，W6 的拦截路径把 #网页 当局部变
// 量查（TD-I-102 无槽位），拷局部是 W6 已知绕法（字段作实参同款）；
// 桥对象须是普通标识符结绳局部变量，#桥对象不触发拦截。JS 默认
// 是关的，须先 `getSettings().setJavaScriptEnabled(true)`（分两句
// 写——链式调用中间返回值 sema 不回填），否则页内脚本不跑、V9 永
// 不触发。加载的是 data URL 自带页（不依赖网络）：页面可见内容供
// V8 截图，onload 脚本调 bridge.问候 供 V9（问候方法内打“JS桥调
// 用”行），再调未标注的 bridge.普通方法——DEX 里根本无此方法，JS
// 侧抛异常被 catch，页面显示“普通方法不可达”（V9 负向）。@code 字符串里不能用单引号
// （词法器当字符字面量）与 `+` 串联（子集外），故页内字符串一律用
// `\"` 转义双引号。资源取值复用本工程的合成 AAR
// （R.string.app_name，首个 string 重编号后恒为 0x7f010000 =
// 2130771968）。
// INTERNET 为普通权限，安装即授，无须运行时申请。
//
// 与 `tiecc new --webview-demo` 模板的差别（同 permission-demo 的
// 先例）：结绳包名用中文（示例.网页演示）、Android 包名去下划线
// （com.example.webviewdemo）、另加资源取值行与 deps/demo-res.aar。
//
// 真机验收（W12 V8）：页面加载成功、JS 调 bridge.问候 得回值、无标
// 注方法 JS 调不到、logcat 有“资源 app_name 2130771968”行。
包名 示例.网页演示

导入 结绳.安卓

类 桥接
    @JavascriptInterface
    方法 问候(内容: 文本): 文本
        文本.输出("JS桥调用 问候 " + 内容)
        // D-INT-85：记录返回值——log 已证调用到达、参数正确（“世界”），
        // 但返回值是否为空/null 尚未证实；返回值即本行打印的字符串，
        // 与返回语句同一变量，若本行空则返回必空。
        变量 结果: 文本 = "你好 " + 内容
        文本.输出("JS桥返回 " + 结果)
        返回 结果
    结束 方法

    // D-INT-85：DOM 状态诊断。页内脚本在 innerHTML 赋值与 try/catch
    // 之后调 bridge.报告(document.body.innerHTML)，log 即页面最终
    // DOM 内容：有字 = DOM 有内容（内容高为零是探针/布局问题，不是
    // DOM 空）；空 = DOM 真空；不出现 = 脚本在报告前已中断。
    @JavascriptInterface
    方法 报告(内容: 文本): 文本
        文本.输出("JS桥报告 " + 内容)
        返回 内容
    结束 方法

    方法 普通方法(内容: 文本): 文本
        返回 "普通 " + 内容
    结束 方法
结束 类

@外部依赖库("../deps/demo-res.aar")
@附加权限("android.permission.INTERNET")
类 网页演示 : 活动
    变量 网页: WebView
    // D-INT-68 探针字段：load 完成后 @code 取 WebView 尺寸/可见性，
    // Tiecode 判零/非零打行（整数转文本无现成路，见 code-a-demo 注）。
    变量 探针宽: 整数
    变量 探针高: 整数
    变量 探针可见: 整数
    // D-INT-76 探针字段：View 层级状态（是否已附加到窗口、是否显示、
    // 窗口可见性、是否有焦点、DecorView 可见性），区分“View 没画”
    // 还是“画了但没到 surface”。
    变量 探针已附加: 整数
    变量 探针已显示: 整数
    变量 探针窗口可见: 整数
    变量 探针有焦点: 整数
    变量 探针装饰可见: 整数
    // D-INT-79 探针字段④：主线程 Looper 是否驱动 Choreographer。
    // postOnAnimation 经 Choreographer 申请 VSYNC，下一帧才跑；
    // View.post 只走主 Looper 消息队列。两者都用匿名 Runnable
    // （code-a 已验证形态），run 里置 #字段，网页加载完毕里读。
    变量 探针帧回调: 整数
    变量 探针主线程回调: 整数
    // D-INT-84 探针字段：绘制状态。探针层类型是 View.getLayerType()
    // （0=无层、1=软件、2=硬件），确认软件层是否已去掉；探针内容高
    // 是 WebView.getContentHeight()（内容高度，>0 说明 DOM 已布局
    // 出内容）。两者区分“内容已布局但没画到屏幕”与“根本没内容”。
    变量 探针层类型: 整数
    变量 探针内容高: 整数
    // D-INT-87 探针字段：延时内容高。创建完毕里 postDelayed 5 秒
    // 后重读 getContentHeight()（JS 页的，不含静态对照页）。
    // 三态：0=未测（第一次网页加载完毕时延时探针还没跑），
    // 1=延时后非零（布局终于跑了，只是晚），2=延时后仍为零
    // （布局从未跑）。读数在第二次网页加载完毕（静态对照页）
    // 时随探针块一起打行。
    变量 探针延时内容高: 整数
    // D-INT-88 探针字段：WebView 屏上位置。屏上Y：getLocationOnScreen
    // 的 y（0=在屏顶，1=非零）；高满屏：WebView 高 == DecorView 高
    //（1=满屏，0=不满）。预期（主题生效、无标题栏）：屏上Y零 +
    // 高满屏；屏上Y非零 = 内容在标题栏之下；屏上Y零但高不满屏 =
    // 标题栏以覆盖式盖在内容上。
    变量 探针屏上Y: 整数
    变量 探针高满屏: 整数
    // D-INT-89 探针字段：$code$0 是否跑到。代码已跑：创建完毕 @code
    // 首行置 1（$code$0 从未跑则为 0）；加载已调：loadUrl 前置 1
    //（$code$0 跑了但在 loadUrl 前抛异常则代码已跑=1、加载已调=0）。
    // 两者皆 1 = $code$0 走完 loadUrl，加载失败在 WebView/回调层。
    变量 探针代码已跑: 整数
    变量 探针加载已调: 整数

    方法 准备界面()
        @code
            protected void onCreate(android.os.Bundle savedInstanceState) {
                super.onCreate(savedInstanceState);
                #网页 = new android.webkit.WebView(#this);
                #this.setContentView(#网页);
            }
        @end
    结束 方法

    事件 网页演示:创建完毕()
        准备界面()
        变量 标题编号: 整数 = R.string.app_name
        如果 标题编号 == 2130771968 则
            文本.输出("资源 app_name 2130771968")
        否则
            文本.输出("资源编号不对")
        结束 如果
        变量 桥对象: 桥接
        @code
            // D-INT-89：$code$0 存活标记。首行置 #探针代码已跑，
            // loadUrl 前置 #探针加载已调（见字段注释）。
            #探针代码已跑 = 1;
            android.webkit.WebView wv = #网页;
            // D-INT-84：去掉 D-INT-70 的软件渲染层
            // （setLayerType(1, null)，LAYER_TYPE_SOFTWARE）。
            // 软件层自 D-INT-70 起一直带着，从未见效（14:10 仍黑
            // 屏）；用户贴过的分析明确警告软件层在很多机型上反而
            // 直接黑/空白，只有特定老 GPU 才做 A/B 验证。Activity
            // 载体是标准 Activity 窗口，应走默认硬件加速路径。本轮
            // 即去掉它的对照实验：若屏幕出字，软件层就是盖子；若
            // 仍白屏，软件层排除，下一步看 gfxinfo 帧数。
            android.view.View wvView = (android.view.View) wv;
            wv.setWebViewClient(new com.example.webviewdemo.TieDirectWebViewClient());
            wv.setWebChromeClient(new com.example.webviewdemo.TieDirectWebChromeClient());
            android.webkit.WebSettings ws = wv.getSettings();
            ws.setJavaScriptEnabled(true);
            wv.addJavascriptInterface(桥对象, "bridge");
            // D-INT-79 探针④：主线程 Looper 是否驱动 Choreographer。
            // postOnAnimation 经 Choreographer 申请 VSYNC，下一帧才
            // 跑；View.post 只走主 Looper 消息队列。两个 Runnable 都
            // 在创建完毕里挂（loadUrl 之前，留足到网页加载完毕的
            // 60ms 窗口给回调触发）；run 里置 #字段，加载完毕里读。
            // 接收者已是 View（wvView），post/postOnAnimation 是
            // View 的方法；post 返回 boolean 存 Java 局部（D-INT-68
            // 拷局部规则），postOnAnimation 返回 void 直接调。
            Runnable frameProbe = new Runnable() {
                public void run() {
                    #探针帧回调 = 1;
                }
            };
            wvView.postOnAnimation(frameProbe);
            Runnable looperProbe = new Runnable() {
                public void run() {
                    #探针主线程回调 = 1;
                }
            };
            boolean okLooper = wvView.post(looperProbe);
            // D-INT-94：标题栏是系统画的 caption bar（D-INT-93），
            // 应用侧去不掉；内容按 WindowInsets 留顶部内边距
            // （statusBars + captionBar），让两行字完整可见。
            // 运行时读 insets（不写死像素高）；监听器每次 insets
            // 变化都重算为当前 top（绝对值、幂等），标题栏消失
            // 即回 0，不留空隙。setTranslationY（不用 setPadding）
            // 是为让 getLocationOnScreen 探针读到非零 Y（padding
            // 只缩内容区、不移动 View，探针仍读 Y=0）。
            android.view.View.OnApplyWindowInsetsListener insetsListener = new android.view.View.OnApplyWindowInsetsListener() {
                public android.view.WindowInsets onApplyWindowInsets(android.view.View v, android.view.WindowInsets insets) {
                    android.graphics.Insets top = insets.getInsets(android.view.WindowInsets.Type.statusBars() | android.view.WindowInsets.Type.captionBar());
                    v.setTranslationY((float) top.top);
                    return insets;
                }
            };
            wvView.setOnApplyWindowInsetsListener(insetsListener);
            wvView.requestApplyInsets();
            // D-INT-85：脚本末尾调 bridge.报告(document.body.innerHTML)，
            // 把页面最终 DOM 内容打到 log（见桥接类 报告 方法注释）。
            // D-INT-87：再加 setTimeout 1 秒后调 bridge.报告读 JS 侧
            // 布局度量（body.offsetHeight / documentElement.
            // scrollHeight / window.innerHeight）：度量 > 0 = 渲染器
            // 布局跑了（断点在绘制/合成或 Java 侧内容高更新）；全
            // 为 0 = 渲染器布局从未跑。
            // D-INT-89：loadUrl 前置 #探针加载已调（见字段注释）。
            #探针加载已调 = 1;
            // D-INT-114：主页追加 80 行编号行（滚动行 1–80），使文档高远大于窗口高、滑动可见；静态对照页不动。
            wv.loadUrl("data:text/html,<h1>你好TieDirect</h1><script>document.body.innerHTML=bridge.问候(\"世界\");try{bridge.普通方法(\"x\");document.body.innerHTML+=\"|普通方法可达\";}catch(e){document.body.innerHTML+=\"|普通方法不可达\";}bridge.报告(document.body.innerHTML);for(var i=1;i<=80;i++){document.body.innerHTML+=\"<p>滚动行 \"+i+\"</p>\";}setTimeout(function(){bridge.报告(\"度量体高=\" + document.body.offsetHeight + \" 文档高=\" + document.documentElement.scrollHeight + \" 窗口高=\" + window.innerHeight);},1000);window.addEventListener('scroll',function(){bridge.报告('滚动Y='+window.scrollY);});setInterval(function(){bridge.报告('轮询滚动Y='+window.scrollY);},1000);</script>");
            // D-INT-87：延时 5 秒重读内容高 + 加载静态对照页。
            // Runnable 里只读 #字段、不拷 Java 局部（run 里现读
            // #网页，与 D-INT-79 只写字段同款机制）；5 秒是给用户
            // 留足看 JS 页的时间（2-3 秒截图是 JS 页，5 秒后才切
            // 静态页）。读完先置 #探针延时内容高（三态见字段注释），
            // 再 loadUrl 静态页；静态页的网页加载完毕会把两组读数
            // 一起打行。
            Runnable delayedProbe = new Runnable() {
                public void run() {
                    android.webkit.WebView wv2 = #网页;
                    int ch2 = wv2.getContentHeight();
                    if (ch2 == 0) {
                        #探针延时内容高 = 2;
                    } else {
                        #探针延时内容高 = 1;
                    }
                    wv2.loadUrl("data:text/html,<h1>静态对照</h1><p>static</p>");
                }
            };
            wvView.postDelayed(delayedProbe, 5000L);
        @end
        // D-INT-89：$code$0 存活读数（见字段注释）。@code 返回后打，
        // fail 路径下也会打（CallCode 失败静默返零值）。
        如果 本对象.探针代码已跑 == 1 则
            文本.输出("探针 代码已跑")
        否则
            文本.输出("探针 代码未跑")
        结束 如果
        如果 本对象.探针加载已调 == 1 则
            文本.输出("探针 加载已调")
        否则
            文本.输出("探针 加载未调")
        结束 如果
        文本.输出("WebView 设置完毕")
    结束 事件

    事件 网页演示:网页加载完毕(网址: 文本)
        文本.输出("网页加载完毕 " + 网址)
        // D-INT-68 探针：V8/V9 log 证明页面已加载、桥已调通，但屏幕
        // 仍黑。load 完成后取 WebView 的宽/高/visibility，区分零
        // 尺寸（布局问题）、不可见（可见性问题）、尺寸可见却黑
        // （渲染/合成问题）。visibility 0=VISIBLE。isShown 未用：
        // 它是 View 的方法，@code 重载决议只查 WebView 本类方法
        // （TD-I-102），不在绑定表内。
        @code
            android.view.View vw = (android.view.View) #网页;
            int w = vw.getWidth();
            int h = vw.getHeight();
            int v = vw.getVisibility();
            #探针宽 = w;
            #探针高 = h;
            #探针可见 = v;
            // D-INT-76：View 层级状态探针。isAttachedToWindow/isShown/
            // hasWindowFocus/getWindowVisibility 是 View 的方法（接收
            // 者已转为 View）；DecorView 经 getRootView 取（同为 View
            // 的方法）。@code 既有限制（D-INT-68“拷局部”规则）：方法调
            // 用结果须先存 Java 局部再赋给 #字段，直接 `#字段 =
            // vw.方法()` 或把方法调用写进 if/三元条件都会报 TD-I-102
            // “局部变量无槽位”；布尔值用 if/else 转 1/0。
            boolean attached = vw.isAttachedToWindow();
            if (attached) {
                #探针已附加 = 1;
            } else {
                #探针已附加 = 0;
            }
            boolean shown = vw.isShown();
            if (shown) {
                #探针已显示 = 1;
            } else {
                #探针已显示 = 0;
            }
            int wv = vw.getWindowVisibility();
            #探针窗口可见 = wv;
            boolean focused = vw.hasWindowFocus();
            if (focused) {
                #探针有焦点 = 1;
            } else {
                #探针有焦点 = 0;
            }
            // DecorView 经 getRootView 取（View 的方法）：#this 的方法
            // 调用只在生命周期覆写里决议（见文件头注释），在事件的
            // @code 里 #this.getWindow() 报 TD-I-102；getRootView 返回
            // 层级顶的 View 即 DecorView。
            android.view.View decor = vw.getRootView();
            int dv = decor.getVisibility();
            #探针装饰可见 = dv;
            // 强制重绘：若 View 只是缺一次失效通知，invalidate +
            // requestLayout 会让它画；屏幕是否变化由用户报。
            vw.invalidate();
            vw.requestLayout();
            // D-INT-84：绘制状态探针。getContentHeight 是 WebView
            // 的方法（内容高度，>0 说明 DOM 已布局出内容）；
            // getLayerType 是 View 的方法（0=无层、1=软件、2=硬件），
            // 确认软件层是否已去掉。结果先存 Java 局部再赋 #字段
            // （D-INT-68 拷局部规则）。
            android.webkit.WebView wv2 = #网页;
            int ch = wv2.getContentHeight();
            #探针内容高 = ch;
            int lt = vw.getLayerType();
            #探针层类型 = lt;
            // D-INT-88：屏上位置。getLocationOnScreen 填 int[2]（x, y）；
            // 数组创建与下标访问见 @code 子集（W4 NewArray / aget）。
            // 结果先存 Java 局部再赋 #字段（D-INT-68 拷局部规则）。
            int[] loc = new int[2];
            vw.getLocationOnScreen(loc);
            int sy = loc[1];
            if (sy == 0) {
                #探针屏上Y = 0;
            } else {
                #探针屏上Y = 1;
            }
            int dh = decor.getHeight();
            int vh = vw.getHeight();
            if (vh == dh) {
                #探针高满屏 = 1;
            } else {
                #探针高满屏 = 0;
            }
        @end
        如果 本对象.探针宽 == 0 则
            文本.输出("探针 宽为零")
        否则
            文本.输出("探针 宽非零")
        结束 如果
        如果 本对象.探针高 == 0 则
            文本.输出("探针 高为零")
        否则
            文本.输出("探针 高非零")
        结束 如果
        如果 本对象.探针可见 == 0 则
            文本.输出("探针 可见")
        否则
            文本.输出("探针 不可见")
        结束 如果
        如果 本对象.探针已附加 == 1 则
            文本.输出("探针 已附加")
        否则
            文本.输出("探针 未附加")
        结束 如果
        如果 本对象.探针已显示 == 1 则
            文本.输出("探针 已显示")
        否则
            文本.输出("探针 未显示")
        结束 如果
        如果 本对象.探针窗口可见 == 0 则
            文本.输出("探针 窗口可见")
        否则
            文本.输出("探针 窗口不可见")
        结束 如果
        如果 本对象.探针有焦点 == 1 则
            文本.输出("探针 有焦点")
        否则
            文本.输出("探针 无焦点")
        结束 如果
        如果 本对象.探针装饰可见 == 0 则
            文本.输出("探针 装饰可见")
        否则
            文本.输出("探针 装饰不可见")
        结束 如果
        // D-INT-79 探针④读数：帧回调触发 = VSYNC 到达主 Looper 的
        // Choreographer；主线程回调触发 = 主 Looper 在泵消息。
        // 两者都触发 → ④（全局 Looper/vsync 坏）排除，断点在
        // NativeActivity 窗口的 ViewRootImpl 绘制步骤；
        // 只主线程回调触发 → Looper 在泵、VSYNC 未送达，④确认；
        // 两者都未触发 → 主 Looper 被堵（与 onPageFinished 已投递
        // 的证据矛盾，若出现须重新评估）。
        如果 本对象.探针帧回调 == 1 则
            文本.输出("探针 帧回调触发")
        否则
            文本.输出("探针 帧回调未触发")
        结束 如果
        如果 本对象.探针主线程回调 == 1 则
            文本.输出("探针 主线程回调触发")
        否则
            文本.输出("探针 主线程回调未触发")
        结束 如果
        // D-INT-84 绘制状态读数：内容高非零 = DOM 已布局出内容；
        // 层类型非软件 = 软件层已去掉（应为无层 0）。
        如果 本对象.探针内容高 == 0 则
            文本.输出("探针 内容高为零")
        否则
            文本.输出("探针 内容高非零")
        结束 如果
        // D-INT-87 延时读数：只在第二次网页加载完毕（静态对照页）
        // 时有值（第一次时延时探针还没跑，字段为 0，不打行）。
        // 延时内容高非零 = JS 页布局终于跑了，只是晚于加载完毕；
        // 仍为零 = JS 页布局从未跑。注意：本块的“内容高”是当前
        // 页（静态对照页）的，延时值是 JS 页 5 秒后的。
        如果 本对象.探针延时内容高 == 1 则
            文本.输出("探针 延时内容高非零")
        结束 如果
        如果 本对象.探针延时内容高 == 2 则
            文本.输出("探针 延时内容高为零")
        结束 如果
        如果 本对象.探针层类型 == 1 则
            文本.输出("探针 层类型软件")
        否则
            文本.输出("探针 层类型非软件")
        结束 如果
        // D-INT-88 屏上位置读数：屏上Y零 + 高满屏 = 全屏无标题栏
        // （主题生效）；屏上Y非零 = 内容在标题栏之下；屏上Y零但
        // 高不满屏 = 标题栏以覆盖式盖在内容上。
        如果 本对象.探针屏上Y == 0 则
            文本.输出("探针 屏上Y零")
        否则
            文本.输出("探针 屏上Y非零")
        结束 如果
        如果 本对象.探针高满屏 == 1 则
            文本.输出("探针 高满屏")
        否则
            文本.输出("探针 高不满屏")
        结束 如果
        文本.输出("探针 已强制重绘")
    结束 事件

    事件 网页演示:网页加载失败(网址: 文本, 错误码: 整数, 描述: 文本)
        文本.输出("网页加载失败 " + 网址)
    结束 事件

    事件 网页演示:网页加载进度(网址: 文本, 进度: 整数)
        文本.输出("网页加载进度 " + 网址)
    结束 事件

    事件 网页演示:网页脚本弹窗(网址: 文本, 消息: 文本): 逻辑型
        文本.输出("网页脚本弹窗 " + 网址)
        返回 真
    结束 事件

    // R7（S4-CF-5 (a) 订正，载体修法 (b) V-B1 / 缎带 V-DBG-3 验证演示改动）：
    // 同时订阅触摸按下 + 触摸移动 + 触摸抬起——(b) 的分发语义是“只订阅的
    // 事件型透传”（设计稿 §4.3）：没有 DOWN 订阅点按进不了 View 树，WebView
    // 的手势起不来、缎带也点不开。空处理块放行：不印复查行、不推进轮换、
    // 不改其它逻辑；订阅本身即让 dispatch 返回非零、调 super 透传。
    事件 网页演示:触摸按下(x: 整数, y: 整数)
    结束 事件

    事件 网页演示:触摸移动(x: 整数, y: 整数)
    结束 事件

    事件 网页演示:触摸抬起(x: 整数, y: 整数)
    结束 事件
结束 类
