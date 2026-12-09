// tiedirect:language=zh
// @code 方案 A 端到端演示（第 3 段 W4）：同一程序含 try-catch、匿名类、
// 生命周期覆写三类 @code 形态。真机验收（W12）看 logcat：
//   应输出“计数 11”（try 显式抛错进 catch 置 -1，finally +1 得 0，
//   匿名 run +10 得 10，结绳 +1 得 11）。
// 构建须带 --android-jar（平台类 Runnable/Bundle 等只在平台包里；
// 不带则绑定表为空，报 TD-F-301）。
// 注意：结绳方法体内读/写字段须写 本对象.字段（裸字段名是既有缺口，
// 降为 Local 后 IR 报“无槽位”，见 W4 报告）；@code 内用 #计数。
// 已知缺口（W4 报告）：裸 Java 静态调用（如 Integer.parseInt）sema
// 未解析（IdentifierExpr 分支不走 Java 类名决议），故 try 用
// throw new，整数转文本用结绳 if/else 判定，不走静态调用。
包名 示例.代码演示

导入 结绳.安卓

类 代码演示 : 活动
    变量 标题: 文本
    变量 计数: 整数

    事件 代码演示:创建完毕()
        本对象.标题 = "代码演示"
        本对象.计数 = 0
        演示()
        如果 本对象.计数 == 11 则
            文本.输出("计数 11")
        否则
            如果 本对象.计数 == 10 则
                文本.输出("计数不对 实际10")
            否则
                如果 本对象.计数 == 1 则
                    文本.输出("计数不对 实际1")
                否则
                    文本.输出("计数不对 实际其他")
                结束 如果
            结束 如果
        结束 如果
    结束 事件

    方法 演示()
        // @code 块 1：try-catch-finally。显式抛
        // NumberFormatException，进 catch 置 -1，finally +1。
        @code
            try {
                throw new NumberFormatException("bad");
            } catch (NumberFormatException e) {
                #计数 = -1;
            } finally {
                #计数 = #计数 + 1;
            }
        @end
        // D-INT-71 探针 1：try-catch-finally 之后计数应为 0
        // （catch 置 -1，finally +1）。整数转文本无现成路，逐值判。
        如果 本对象.计数 == 0 则
            文本.输出("探针1 计数0")
        否则
            如果 本对象.计数 == -1 则
                文本.输出("探针1 计数-1")
            否则
                如果 本对象.计数 == 1 则
                    文本.输出("探针1 计数1")
                否则
                    文本.输出("探针1 计数其他")
                结束 如果
            结束 如果
        结束 如果
        // @code 块 2：匿名类 Runnable（单方法监听器形态），同步 run()。
        // run 体引用包围字段 #计数（捕获经合成实例）。
        @code
            Runnable r = new Runnable() {
                public void run() {
                    #计数 = #计数 + 10;
                }
            };
            r.run();
        @end
        // D-INT-71 探针 2：Runnable run 之后计数应为 10（+10）。
        如果 本对象.计数 == 10 则
            文本.输出("探针2 计数10")
        否则
            如果 本对象.计数 == 0 则
                文本.输出("探针2 计数0")
            否则
                如果 本对象.计数 == 9 则
                    文本.输出("探针2 计数9")
                否则
                    文本.输出("探针2 计数其他")
                结束 如果
            结束 如果
        结束 如果
        // @code 块 3：生命周期覆写 onCreate（载体 Activity 子类方法体）。
        // 须先调 super.onCreate（否则 NativeActivity 的 onCreate 不跑，
        // 原生侧收不到创建回调，“创建完毕”事件不触发）。
        @code
            protected void onCreate(android.os.Bundle savedInstanceState) {
                super.onCreate(savedInstanceState);
                #this.setTitle(#标题);
            }
        @end
        本对象.计数 = 本对象.计数 + 1
    结束 方法

    // R7（D-INT-119 补修，载体修法 (b) 缎带点按演示改动）：
    // 同时订阅触摸按下 + 触摸移动 + 触摸抬起——(b) 的分发语义是“只订阅的
    // 事件型透传”（设计稿 §4.3）：没有 DOWN 订阅点按进不了 View 树，缎带
    // 也点不开；缺 MOVE/UP 时，UP 在 native 即返 0 跳过 super，点按的
    // DOWN+UP 到不齐、onClick 永不完成（缎带按下态粘住、面板不出）。
    // 空处理块放行：不印复查行、不推进轮换、不改其它逻辑；订阅本身即让
    // dispatch 返回非零、调 super 透传。
    事件 代码演示:触摸按下(x: 整数, y: 整数)
    结束 事件

    事件 代码演示:触摸移动(x: 整数, y: 整数)
    结束 事件

    事件 代码演示:触摸抬起(x: 整数, y: 整数)
    结束 事件
结束 类
