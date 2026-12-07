// tiedirect:language=zh
// 第 4 阶段 D-75 演示工程骨架（H0）。
// 两页内容（池恢复、TTS 到达复核）在 H5 填入；本轮只一页占位界面，
// 验证骨架干净构建与 Activity 载体接线。
// 结构仿 bridge-demo：WebView + 准备界面（onCreate 覆写里建实例并
// setContentView）+ 创建完毕里挂 D-INT-94 insets 监听（标题栏是系
// 统画的 caption bar，应用侧去不掉，WebView 按 WindowInsets 下移）。
包名 示例.D75演示

导入 结绳.安卓

类 D75演示 : 活动
    变量 网页: WebView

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

    方法 加载占位页()
        @code
            android.webkit.WebView wv = #网页;
            wv.loadUrl("data:text/html,<meta name=viewport content=width=device-width,initial-scale=1><h1>D75 演示</h1><p>占位页：池恢复与 TTS 到达复核两页在 H5 填入。</p>");
        @end
    结束 方法

    事件 D75演示:创建完毕()
        准备界面()
        @code
            android.webkit.WebView wv = #网页;
            // D-INT-108 同款：WebView 按 WindowInsets 下移
            // （statusBars + captionBar），让占位页文字完整可见。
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
        加载占位页()
        文本.输出("D75演示：占位页已加载，两页内容在 H5 填入")
    结束 事件
结束 类
