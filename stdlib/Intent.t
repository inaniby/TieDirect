// Intent.t — TieDirect 最小标准库：android.content.Intent 的指代声明。
//
// 本文件只含指代声明，不含方法：Intent 的方法（getStringExtra /
// getIntExtra / getBooleanExtra / putExtra 等）全部走绑定声明——用户
// 代码用 @code 形态调用（code #意图.getStringExtra("键")），desugar
// 按接收者类型限定名 android.content.Intent 查绑定表决议；签名须在
// 绑定表里可查，否则报 BND-134（第 3 段 W6 §7.2）。纯 Tie 调用
// （意图.getStringExtra(...)）走 Tie 路径，会报方法未找到。
//
// 活动.t 的 启动活动并等待返回(意图: Intent, ...) 与 获得返回数据/
// 获得广播 的末参 意图 均引用本类（短名 Intent 唯一，按 §2.7 短名
// 回退规则解析）。本类无字段、无方法、无构造器声明：new Intent
// 不走本声明（用户须用绑定 new / 绑定调用构造，见绑定表）。
// GPLv3 红线：只学设计，不复制、不翻译安卓基本库。
包名 android.content

@指代类("android/content/Intent")
类 Intent
结束 类
