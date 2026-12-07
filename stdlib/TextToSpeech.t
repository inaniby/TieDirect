// TextToSpeech.t — TieDirect 最小标准库：android.speech.tts.TextToSpeech
// 的指代声明（第 3 段 W10，tts-demo 用）。
//
// 本文件只含指代声明与一个任务形态方法声明：TextToSpeech 的其余方法
// （speak / setOnUtteranceProgressListener 等）全部走绑定声明——用户
// 代码用 @code 形态调用（#语音.speak(...)），desugar 按接收者类型限定名
// android.speech.tts.TextToSpeech 查绑定表决议；签名须在绑定表里可
// 查，否则报 BND-134（第 3 段 W6 §7.2）。纯结绳调用（语音.speak(...))
// 走结绳路径，会报方法未找到。
//
// 唯一的结绳方法声明是 朗读（第 4 阶段 C10；设计稿 §8.3）：
// `朗读(话语): 任务<空>`，sema 决议为内置 td_tts_speak_task（见
// src/sema/sema.cpp 的 check_call）；方法体不在此——运行时直接调
// speak，挂起任务由语音朗读完成/失败事件接恢复。事件形态（语音合成
// 就绪/朗读开始/朗读完成/朗读失败，14–17 号）保留并存。
//
// 类名取 Java 名 TextToSpeech（不是中文名）：指代类的结绳类型即其
// 限定名，须与 Java 限定名逐字一致，@code 里 `new ...TextToSpeech`
// 的结果才能赋给本类型字段（Intent.t 同款前例）。用户侧变量名仍
// 用中文（`变量 语音: TextToSpeech`）。
//
// 本类无字段、无方法、无构造器声明：new TextToSpeech 不走本声明
// （用户须用绑定 new 构造，见绑定表）。TTS 实例须由用户存在字段
// 里跨事件持有——结绳局部变量活不过事件块，Java 对象又不能声明
// 为结绳局部变量类型之外的形态（见 STAGE3-REPORT.md W10 一节）。
// GPLv3 红线：只学设计，不复制、不翻译安卓基本库。
包名 android.speech.tts

@指代类("android.speech.tts.TextToSpeech")
类 TextToSpeech
    // 第 4 阶段 C10：任务形态朗读（设计稿 §8.3 / S4-N10）：调 speak
    // 后挂起，语音朗读完成（事件 16 号）时任务完成，语音朗读失败
    // （事件 17 号）或就绪失败时任务以错误码失败（错误码取 TTS 侧
    // 的状态码，未映射的沿用通用码 1，见 S4-C2 (b1)）；未就绪时调
    // 朗读 的任务立即失败（错误码取就绪失败码，不挂起）。语音合成
    // 就绪（事件 14 号）仍是事件：就绪是前置条件不是单次请求。
    // 占位声明（= ...），不进 IR（同 文本.输出 的 stdlib 声明）；
    // 运行时契约见 src/sema/DEVIATIONS.md D-72。
    方法 朗读(话语: 文本): 任务<空> = ...
结束 类
