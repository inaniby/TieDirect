// tiedirect:language=zh
// 悬浮窗演示（第 3 段 W10；P3-8 (a)；W10 试探 ov1 形态）。
//
// 全部 Java 语句集中在一个 @code 块里：TextView 用 append（setText
// 因 CharSequence 重载歧义解不出），setOnTouchListener / getContext
// 须把接收者强转为声明类（绑定表只查本类方法），WindowManager 用字
// 面量（静态字段访问 @code 不支持）。
//
// 与 `tiecc new --overlay-demo` 模板的差别（同 permission-demo 的
// 先例）：结绳包名用中文（示例.悬浮演示）、Android 包名去下划线
// （com.example.overlaydemo）。
//
// 真机验收（W12 V10）：用户须先在系统设置里手动授予“在其他应用上
// 层显示”，悬浮窗可见、触摸时 #悬浮窗触摸。
包名 示例.悬浮演示

导入 结绳.安卓

@附加权限("android.permission.SYSTEM_ALERT_WINDOW")
类 悬浮演示 : 活动
    事件 悬浮演示:创建完毕()
        @code
            android.widget.TextView tv = new android.widget.TextView(#this);
            tv.append("悬浮窗");
            ((android.view.View)tv).setOnTouchListener(new com.example.overlaydemo.TieDirectOverlayListener());
            android.content.Context ctx = ((android.view.View)tv).getContext();
            android.view.WindowManager wm = (android.view.WindowManager)ctx.getSystemService("window");
            android.view.WindowManager$LayoutParams lp = new android.view.WindowManager$LayoutParams(-2, -2, 2038, 8, -3);
            ((android.view.ViewManager)wm).addView(tv, lp);
        @end
    结束 事件

    事件 悬浮演示:悬浮窗触摸(动作: 整数, x: 整数, y: 整数)
        文本.输出("悬浮窗触摸")
    结束 事件
结束 类
