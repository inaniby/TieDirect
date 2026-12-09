// tiedirect:language=zh
// TTS 演示（第 3 段 W10；P3-8 (a)）。
//
// 形态（W10 试探 T1）：字段持有 TextToSpeech（stdlib/TextToSpeech.t
// 指代类）；speak 用 new Bundle() 作第 3 参数——null 作 Bundle 实参
// 在 #字段 接收者下会被当作局部变量名（TD-I-102），new Bundle() 避
// 开。
//
// 与 `tiecc new --tts-demo` 模板的差别（同 permission-demo 的先
// 例）：结绳包名用中文（示例.语音演示）、Android 包名去下划线
// （com.example.ttsdemo）。
//
// 真机验收（W12 V9）：#语音合成就绪 → 朗读开始 → #语音朗读完成，
// 失败时 #语音朗读失败。
//
// D-INT-72：Android 11+ 包可见性——无 <queries> 声明时应用解析不到
// TTS 引擎服务，new TextToSpeech 绑不上引擎、onInit 回 -1（有引擎
// 的手机上亦然）。@附加能力("语音合成") 经 capabilities.def 的 tts
// 行（queries intent:android.intent.action.TTS_SERVICE）把 <queries>
// 写进清单；无此声明时清单里 queries 出现 0 次。
包名 示例.语音演示

导入 结绳.安卓

@附加能力("语音合成")
类 语音演示 : 活动
    变量 语音: TextToSpeech

    事件 语音演示:创建完毕()
        @code
            #语音 = new android.speech.tts.TextToSpeech(#this, new com.example.ttsdemo.TieDirectTtsInitListener());
            #语音.setOnUtteranceProgressListener(new com.example.ttsdemo.TieDirectTtsProgressListener());
        @end
    结束 事件

    事件 语音演示:语音合成就绪(状态: 整数)
        // D-INT-58 轮诊断：状态是 TTS 引擎 onInit 回传值，0 = SUCCESS，
        // -1 = ERROR（机上无可用 TTS 引擎时即 -1）。只在 0 时报就绪并
        // 朗读；否则报失败，不调 speak（旧版不看状态、-1 也报“就绪”，
        // 是假就绪）。
        如果 状态 == 0 则
            文本.输出("语音合成就绪")
            @code
                #语音.speak("你好", 0, new android.os.Bundle(), "u1");
            @end
        否则
            文本.输出("语音合成失败")
        结束 如果
    结束 事件

    事件 语音演示:语音朗读开始(话语编号: 文本)
        文本.输出("语音朗读开始 " + 话语编号)
    结束 事件

    事件 语音演示:语音朗读完成(话语编号: 文本)
        文本.输出("语音朗读完成 " + 话语编号)
    结束 事件

    事件 语音演示:语音朗读失败(话语编号: 文本)
        文本.输出("语音朗读失败 " + 话语编号)
    结束 事件

    // R7（D-INT-119 补修，载体修法 (b) 缎带点按演示改动）：
    // 同时订阅触摸按下 + 触摸移动 + 触摸抬起——(b) 的分发语义是“只订阅的
    // 事件型透传”（设计稿 §4.3）：没有 DOWN 订阅点按进不了 View 树，缎带
    // 也点不开；缺 MOVE/UP 时，UP 在 native 即返 0 跳过 super，点按的
    // DOWN+UP 到不齐、onClick 永不完成（缎带按下态粘住、面板不出）。
    // 空处理块放行：不印复查行、不推进轮换、不改其它逻辑；订阅本身即让
    // dispatch 返回非零、调 super 透传。
    事件 语音演示:触摸按下(x: 整数, y: 整数)
    结束 事件

    事件 语音演示:触摸移动(x: 整数, y: 整数)
    结束 事件

    事件 语音演示:触摸抬起(x: 整数, y: 整数)
    结束 事件
结束 类
