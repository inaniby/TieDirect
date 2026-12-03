// TextToSpeech.t — TieDirect 最小标准库：android.speech.tts.TextToSpeech
// 的指代声明（第 3 段 W10，tts-demo 用）。
//
// 本文件只含指代声明，不含方法：TextToSpeech 的方法（speak /
// setOnUtteranceProgressListener 等）全部走绑定声明——用户代码用
// @code 形态调用（#语音.speak(...)），desugar 按接收者类型限定名
// android.speech.tts.TextToSpeech 查绑定表决议；签名须在绑定表里可
// 查，否则报 BND-134（第 3 段 W6 §7.2）。纯结绳调用（语音.speak(...))
// 走结绳路径，会报方法未找到。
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

@指代类("android/speech/tts/TextToSpeech")
类 TextToSpeech
结束 类
