// tiedirect:language=zh
// V14 静态 receiver 构造工程：静态声明 + 动态注册同动作。
// 进程内广播预期两行“广播 com.example.recvapp.PING”（静态+动态不去重）。
// 冷启动前半是已知风险（进程未启动时 .so 不加载），本轮不改载体模板。
包名 示例.recvapp

导入 结绳.安卓

@附加清单("<receiver android:name='.TieDirectReceiver' android:exported='true'><intent-filter><action android:name='com.example.recvapp.PING' /></intent-filter></receiver>", 节点="application")
类 主窗口: 活动
    变量 问候框: 文本框

    事件 主窗口:创建完毕()
        注册广播接收器("com.example.recvapp.PING")
        文本.输出("你好 TieDirect")
    结束 事件

    事件 主窗口:获得广播(动作: 文本, 意图: Intent)
        文本.输出("广播 " + 动作)
    结束 事件
结束 类
