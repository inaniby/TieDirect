// tiedirect:language=zh
// 第 4 阶段事件 → 任务桥演示工程（E0 骨架）。
// 桥方法（下一次按键按下 等）随 E1/E2 落地后，演示页（6 个桥演示 +
// 取消 + 多等待者 + 事件块共存）与真机 V-E1–V-E7 在 E10 补齐。
// 骨架只含一个事件块占位：创建完毕里打一行日志。
// 最小 @code（仅一条 Java 变量声明）：--carrier activity 须 DEX
// 载体类，无 @code 内容即不发 DEX、构建报 CLI-305（D-INT-80）；
// 单条调用语句会被判为 B 形态、进原生侧报 TD-N-201（CallBinding
// 无 JNI 桥接），故用一条非 B 形态的 Java 变量声明，整块抽为
// $code 合成方法出 DEX；新建的 TextView 不挂载，仅触发 DEX 发射。
包名 示例.桥接演示

导入 结绳.安卓

类 桥接演示 : 活动
    事件 桥接演示:创建完毕()
        文本.输出("桥接演示：骨架就绪")
        @code
            android.widget.TextView tv = new android.widget.TextView(#this);
        @end
    结束 事件
结束 类
