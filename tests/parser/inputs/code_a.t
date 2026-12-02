类 测试
    方法 演示()
        @code
            int a = x > 0 ? 1 : 2;
            boolean b = obj instanceof String;
            String s = (String) obj;
            int c = (x << 2) | (y >> 1);
            int d = ~x + -y;
            var n = 5;
            final int m = 6;
            n += 3;
            i++;
            Object o = new Object();
            int[] arr = new int[3];
            int len = arr.length;
            int v = arr[0] + foo().bar(1);
            if (a > 0) { foo(); } else if (b) { bar(); } else { baz(); }
            for (int i = 0; i < 3; i++) { break; }
            for (String s2 : 列表) { continue; }
            while (n > 0) { n--; }
            do { n++; } while (n < 10);
            try { foo(); } catch (IOException | RuntimeException e) { }
                finally { bar(); }
            throw new RuntimeException("错");
            按钮.setOnClickListener(new View.OnClickListener() {
                public void onClick(View v) {
                    #this.setTitle(#标题);
                }
            });
            按钮.setOnClickListener(v -> #this.setTitle(#标题));
            按钮.setOnClickListener(v -> { #this.setTitle(#标题); });
            protected void onCreate(Bundle savedInstanceState) {
                #this.setTitle(#标题);
            }
            return 1 + 2;
        @end
    结束 方法
结束 类
