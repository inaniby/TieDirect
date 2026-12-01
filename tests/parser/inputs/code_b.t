类 测试
    方法 调用原生()
        @code
            #this.setTitle(#标题);
            #x = #getCount();
            return #getTitle();
        @end
        变量 v: 整数 = code nativeValue()
        code #this.setTitle(#标题);
    结束 方法

    方法 原生(): 整数 = code nativeCall()
结束 类
