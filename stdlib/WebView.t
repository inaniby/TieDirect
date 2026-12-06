// WebView.t — TieDirect 最小标准库：android.webkit.WebView 的指代声明
// （第 3 段 W10，webview-demo 用）。
//
// 本文件只含指代声明，不含方法：WebView 的方法（setWebViewClient /
// setWebChromeClient / addJavascriptInterface / loadUrl /
// setContentView 等）全部走绑定声明——用户代码用 @code 形态调用，
// desugar 按接收者类型限定名 android.webkit.WebView 查绑定表决议；
// 签名须在绑定表里可查，否则报 BND-134（第 3 段 W6 §7.2）。纯结绳
// 调用（网页.loadUrl(...)）走结绳路径，会报方法未找到。
//
// 类名取 Java 名 WebView（不是中文名）：指代类的结绳类型即其限定名，
// 须与 Java 限定名逐字一致，@code 里 `new ...WebView` 的结果才能赋
// 给本类型字段（Intent.t 同款前例）。用户侧变量名仍用中文
// （`变量 网页: WebView`）。
//
// 本类无字段、无方法、无构造器声明：new WebView 不走本声明（用户须
// 用绑定 new 构造，见绑定表）。WebView 实例须由用户存在字段里跨
// 事件持有——结绳局部变量活不过事件块（见 STAGE3-REPORT.md W10 一节）。
// GPLv3 红线：只学设计，不复制、不翻译安卓基本库。
包名 android.webkit

@指代类("android.webkit.WebView")
类 WebView
结束 类
