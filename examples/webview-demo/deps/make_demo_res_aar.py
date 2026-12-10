#!/usr/bin/env python3
# 生成 webview-demo 用的合成 AAR（deps/demo-res.aar）。
# 与 tests/cli/run_tests.py 的 _make_test_aar 同形：classes.jar 内一
# 个手写最小类文件（BND-106 要求至少一个类；无泛型签名，避开
# BND-118）+ 文本 AndroidManifest + R.txt（8 行）+ res/（2 文件）。
# R.txt 的 string 由资源池重编号决议（具体值不钉死；图标占首位后
# 首个 string 不再是 0x7f010000），见
# examples/webview-demo/src/main.t 的资源取值行。
# 用法：python3 make_demo_res_aar.py（在 deps/ 目录旁生成 demo-res.aar）
import io
import os
import struct
import zipfile


def _dummy_class():
    def u1(b):
        return struct.pack(">B", b)

    def u2(n):
        return struct.pack(">H", n)

    def u4(n):
        return struct.pack(">I", n)

    def utf8(s):
        b = s.encode()
        return u1(1) + u2(len(b)) + b

    cp = b""
    cp += u1(7) + u2(3)
    cp += u1(7) + u2(4)
    cp += utf8("com/example/test/Dummy")
    cp += utf8("java/lang/Object")
    cp += utf8("<init>")
    cp += utf8("()V")
    cp += u1(12) + u2(5) + u2(6)
    cp += u1(10) + u2(2) + u2(7)
    cp += utf8("Code")
    code = bytes([0x2A, 0xB7, 0x00, 0x08, 0xB1])
    code_attr = (u2(9) + u4(2 + 2 + 4 + len(code) + 2 + 2)
                 + u2(1) + u2(1) + u4(len(code)) + code + u2(0) + u2(0))
    method = u2(0x0001) + u2(5) + u2(6) + u2(1) + code_attr
    return (u4(0xCAFEBABE) + u2(0) + u2(52) + u2(10) + cp
            + u2(0x0021) + u2(1) + u2(2) + u2(0) + u2(0) + u2(1)
            + method + u2(0))


def make_demo_res_aar(path):
    rtxt = ("int string app_name 0x0\nint string hello 0x0\n"
            "int layout main 0x0\n"
            "int[] styleable MyView { 0x0, 0x0 }\n"
            "int styleable MyView_title 0\n"
            "int styleable MyView_android_layout_width 1\n"
            "int attr title 0x0\nint id my_button 0x0\n")
    values = ('<?xml version="1.0" encoding="utf-8"?>\n<resources>\n'
              '    <string name="app_name">Demo</string>\n'
              '    <string name="hello">Hi</string>\n'
              '    <attr name="title" format="string" />\n'
              '    <declare-styleable name="MyView">\n'
              '        <attr name="title" />\n'
              '        <attr name="android:layout_width" />\n'
              '    </declare-styleable>\n</resources>\n')
    layout = ('<?xml version="1.0"?>\n<LinearLayout '
              'xmlns:android="http://schemas.android.com/apk/res/'
              'android">\n'
              '    <TextView android:id="@+id/my_button" />\n'
              '</LinearLayout>\n')
    jar = io.BytesIO()
    with zipfile.ZipFile(jar, "w") as z:
        z.writestr("com/example/test/Dummy.class", _dummy_class())
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("classes.jar", jar.getvalue())
        z.writestr("AndroidManifest.xml",
                   '<manifest package="com.example.test" />\n')
        z.writestr("R.txt", rtxt)
        z.writestr("res/values/values.xml", values)
        z.writestr("res/layout/main.xml", layout)


if __name__ == "__main__":
    here = os.path.dirname(os.path.abspath(__file__))
    out = os.path.join(here, "demo-res.aar")
    make_demo_res_aar(out)
    print("wrote " + out)
