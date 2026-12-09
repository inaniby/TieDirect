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

    // R7（D-INT-119 补修，载体修法 (b) 缎带点按演示改动）：
    // 同时订阅触摸按下 + 触摸移动 + 触摸抬起——(b) 的分发语义是“只订阅的
    // 事件型透传”（设计稿 §4.3）：没有 DOWN 订阅点按进不了 View 树，缎带
    // 也点不开；缺 MOVE/UP 时，UP 在 native 即返 0 跳过 super，点按的
    // DOWN+UP 到不齐、onClick 永不完成（缎带按下态粘住、面板不出）。
    // 空处理块放行：不印复查行、不推进轮换、不改其它逻辑；订阅本身即让
    // dispatch 返回非零、调 super 透传。本块只补 View 树三订阅，与悬浮窗
    // 触摸事件 18（另一路）无关。
    事件 悬浮演示:触摸按下(x: 整数, y: 整数)
    结束 事件

    事件 悬浮演示:触摸移动(x: 整数, y: 整数)
    结束 事件

    事件 悬浮演示:触摸抬起(x: 整数, y: 整数)
    结束 事件
结束 类
