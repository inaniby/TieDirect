#!/usr/bin/env python3
# tests/e2e/run_e2e.py — 端到端：问候程序 build-apk 全链路（L3）。
#
# 用法：python3 tests/e2e/run_e2e.py <tiecc 可执行文件> [仓库根目录]
# 断言（设计 §8.2 e2e 4 例之一）：
#   1. tiecc build-apk --project examples/greeting 退出码 0；
#   2. APK 存在；
#   3. tiecc verify-apk 通过；
#   4. APK 含 lib/arm64-v8a/*.so 与 AndroidManifest.xml；
#   5. APK 不含 .dex（第 1 阶段 hasCode=false，无 DEX 后端产物）。
# 通过时打印 APK 字节数与 SHA-256。
#
# BLOCKED 形态：管线尚未齐全时 build-apk 报 CLI-090，脚本不判 FAIL，
# 而是打印结构化的 BLOCKED 报告（缺失段取自 CLI-090 诊断），退出码 2，
# 与真实断言失败（退出码 1）区分。管线落盘后同一脚本直接跑通。

import hashlib
import os
import re
import subprocess
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = sys.argv[2] if len(sys.argv) > 2 else os.path.dirname(
    os.path.dirname(HERE))
TIECC = sys.argv[1] if len(sys.argv) > 1 else "tiecc"
GREETING = os.path.join(REPO, "examples", "greeting")
CODE_A_DEMO = os.path.join(REPO, "examples", "code-a-demo")


def fail(msg):
    print(f"E2E FAIL：{msg}")
    return 1


def find_android_jar():
    # 与驱动 FindAndroidJar 同序：TIECC_ANDROID_JAR → $ANDROID_HOME →
    # 内置回退 $HOME/workspace/aster-tiecode-plugin/tools/android.jar。
    env = os.environ.get("TIECC_ANDROID_JAR", "")
    if env and os.path.isfile(env):
        return env
    home = os.environ.get("ANDROID_HOME", "")
    if home:
        cand = os.path.join(home, "platforms", "android-35", "android.jar")
        if os.path.isfile(cand):
            return cand
    fallback = os.path.join(os.environ.get("HOME", ""),
                            "workspace", "aster-tiecode-plugin", "tools",
                            "android.jar")
    if os.path.isfile(fallback):
        return fallback
    return ""


def dex_strings(dex_bytes):
    # 最小 DEX 字符串表读取（仅核对 $code 方法名等标识，不作完整校验）。
    # string_data_item：uleb128 的 utf16_size（UTF-16 码元数，不是
    # 字节数）+ MUTF-8 字节 + NUL 终结。旧实现把 utf16_size 当字节数
    # 切，含中文的标识（如 nativeJs_报告）会被截断成 nativeJs_�——
    # D-INT-85 加中文断言时 e2e 误报“DEX 缺标识”。故按 NUL 终结读
    # 字节（MUTF-8 里 NUL 只作终结符，字符 NUL 编作 0xC0 0x80），
    # 再按 UTF-8 解码；ASCII 标识行为不变。
    import struct
    if len(dex_bytes) < 0x70 or dex_bytes[:4] != b"dex\n":
        return []
    n, off = struct.unpack_from("<II", dex_bytes, 0x38)
    out = []
    for i in range(n):
        so = struct.unpack_from("<I", dex_bytes, off + i * 4)[0]
        j = so
        # 跳过 uleb128 的 utf16_size（只作格式存在，不用作字节数）。
        while j < len(dex_bytes):
            b = dex_bytes[j]
            j += 1
            if not (b & 0x80):
                break
        end = dex_bytes.find(b"\x00", j)
        if end < 0:
            end = len(dex_bytes)
        out.append(dex_bytes[j:end].decode("utf-8", "replace"))
    return out


def manifest_theme(axml_bytes):
    # 最小 AXML 读取：只取 application 元素的 android:theme 属性的
    # (type, data)。D-INT-88 回归 guard：theme 必须是 TYPE_REFERENCE
    # (0x01) 且 data 为框架样式 id（NoTitleBar.Fullscreen =
    # 0x01030007）；TYPE_STRING (0x03) 会被系统忽略（getResourceId
    # 返回 0），标题栏就盖住 WebView 内容。返回 None 表示读不到。
    import struct
    if len(axml_bytes) < 8 or axml_bytes[:2] != b"\x03\x00":
        return None
    off = 8
    ctype, hsize, csize = struct.unpack_from("<HHI", axml_bytes, off)
    if ctype != 0x0001:
        return None
    scount, _, flags, sstart, _ = struct.unpack_from(
        "<IIIII", axml_bytes, off + 8)
    if flags & 0x100:
        return None  # UTF-8 字符串池暂不支持
    pool_base = off + sstart
    offs = struct.unpack_from("<%dI" % scount, axml_bytes, off + hsize)
    strings = []
    for o in offs:
        p = pool_base + o
        ln = struct.unpack_from("<H", axml_bytes, p)[0]
        p += 2
        if ln & 0x8000:
            ln = ((ln & 0x7FFF) << 16) | struct.unpack_from(
                "<H", axml_bytes, p)[0]
            p += 2
        strings.append(axml_bytes[p:p + ln * 2].decode(
            "utf-16-le", "replace"))
    off += csize
    ctype, hsize, csize = struct.unpack_from("<HHI", axml_bytes, off)
    if ctype == 0x0180:  # 资源映射表，跳过
        off += csize
    while off < len(axml_bytes):
        ctype, hsize, csize = struct.unpack_from("<HHI", axml_bytes, off)
        if ctype == 0x0102:
            name_idx = struct.unpack_from("<I", axml_bytes, off + 20)[0]
            astart, asize, acount = struct.unpack_from(
                "<HHH", axml_bytes, off + 24)
            if name_idx < len(strings) and strings[name_idx] == "application":
                aoff = off + 16 + astart
                for _i in range(acount):
                    aname = struct.unpack_from("<I", axml_bytes, aoff + 4)[0]
                    dtype = axml_bytes[aoff + 15]
                    vdata = struct.unpack_from("<I", axml_bytes, aoff + 16)[0]
                    if aname < len(strings) and strings[aname] == "theme":
                        return (dtype, vdata)
                    aoff += asize
                return None
        off += csize
    return None


def check_code_a_demo(work):
    # 第 3 段 W4：@code A 端到端（try-catch/匿名类/生命周期覆写）。
    # 断言：build-apk 退出 0；APK 存在且 verify-apk 通过；含 classes.dex
    # 与 .so；DEX 含 $code$0/$code$1（合成方法）与 onCreate/setTitle。
    print("=== @code A 演示工程 ===")
    jar = find_android_jar()
    if not jar:
        print("E2E BLOCKED：找不到平台 android.jar（TIECC_ANDROID_JAR / "
              "ANDROID_HOME / 内置回退均无），code-a-demo 未执行。")
        return 2
    out_dir = os.path.join(work, "code-a-out")
    p = subprocess.run(
        [TIECC, "build-apk", "--project", CODE_A_DEMO, "--out", out_dir,
         "--android-jar", jar],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        timeout=300)
    print("--- code-a-demo build-apk stdout ---")
    print(p.stdout, end="")
    print("--- code-a-demo build-apk stderr ---")
    print(p.stderr, end="")
    if p.returncode != 0:
        return fail(f"code-a-demo build-apk 退出码 {p.returncode}")
    apk = os.path.join(out_dir, "代码演示.apk")
    if not os.path.isfile(apk):
        return fail(f"code-a-demo APK 不存在：{apk}")
    size = os.path.getsize(apk)
    sha = hashlib.sha256(open(apk, "rb").read()).hexdigest()
    print(f"code-a-demo APK：{apk}（{size} 字节，SHA-256 {sha}）")
    p = subprocess.run([TIECC, "verify-apk", apk],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120)
    print("--- code-a-demo verify-apk ---")
    print(p.stdout, end="")
    if p.returncode != 0:
        return fail(f"code-a-demo verify-apk 退出码 {p.returncode}")
    try:
        z = zipfile.ZipFile(apk)
        names = z.namelist()
        dex_bytes = z.read("classes.dex")
    except Exception as e:
        return fail(f"code-a-demo APK 读失败：{e}")
    if "classes.dex" not in names:
        return fail(f"code-a-demo APK 缺 classes.dex：{names}")
    so = [n for n in names if n.startswith("lib/arm64-v8a/") and
          n.endswith(".so")]
    if not so:
        return fail(f"code-a-demo APK 缺 .so：{names}")
    if "AndroidManifest.xml" not in names:
        return fail(f"code-a-demo APK 缺 AndroidManifest.xml：{names}")
    strs = dex_strings(dex_bytes)
    for want in ("$code$0", "$code$1", "onCreate", "setTitle", "run"):
        if want not in strs:
            return fail(f"code-a-demo DEX 缺标识 {want}")
    print(f"code-a-demo DEX：{len(strs)} 个字符串，含 $code$0/$code$1、"
          f"onCreate、setTitle、run；.so：{so}")
    return 0


WEBVIEW_DEMO = os.path.join(REPO, "examples", "webview-demo")


def check_webview_demo(work):
    # 第 3 段 W10 + D-INT-84 + D-INT-85：WebView 演示工程（Activity 载体）。
    # 断言：build-apk --carrier activity 退出 0；APK 存在且 verify-apk
    # 通过；含 classes.dex 与 .so；DEX 含 $code$0/onCreate$td（合成
    # 方法与用户体）与 D-INT-84 探针方法 getContentHeight/getLayerType、
    # D-INT-85 诊断方法 nativeJs_报告（桥接类 报告 的 native 入口）、
    # D-INT-88 屏上位置探针 getLocationOnScreen；清单 theme 必须是
    # TYPE_REFERENCE 0x01030007（D-INT-88：字符串 theme 会被系统忽略、
    # 标题栏盖住内容）；DEX 不含 setLayerType——D-INT-84 去掉的软件
    # 渲染层不得回来（回归 guard：软件层在本机上从未见效且是白屏首要嫌疑）。
    print("=== WebView 演示工程（Activity 载体）===")
    jar = find_android_jar()
    if not jar:
        print("E2E BLOCKED：找不到平台 android.jar（TIECC_ANDROID_JAR / "
              "ANDROID_HOME / 内置回退均无），webview-demo 未执行。")
        return 2
    out_dir = os.path.join(work, "webview-out")
    p = subprocess.run(
        [TIECC, "build-apk", "--project", WEBVIEW_DEMO, "--out", out_dir,
         "--android-jar", jar, "--carrier", "activity"],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        timeout=300)
    print("--- webview-demo build-apk stdout ---")
    print(p.stdout, end="")
    print("--- webview-demo build-apk stderr ---")
    print(p.stderr, end="")
    if p.returncode != 0:
        return fail(f"webview-demo build-apk 退出码 {p.returncode}")
    apk = os.path.join(out_dir, "网页演示.apk")
    if not os.path.isfile(apk):
        return fail(f"webview-demo APK 不存在：{apk}")
    size = os.path.getsize(apk)
    sha = hashlib.sha256(open(apk, "rb").read()).hexdigest()
    print(f"webview-demo APK：{apk}（{size} 字节，SHA-256 {sha}）")
    p = subprocess.run([TIECC, "verify-apk", apk],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120)
    print("--- webview-demo verify-apk ---")
    print(p.stdout, end="")
    if p.returncode != 0:
        return fail(f"webview-demo verify-apk 退出码 {p.returncode}")
    try:
        z = zipfile.ZipFile(apk)
        names = z.namelist()
        dex_bytes = z.read("classes.dex")
    except Exception as e:
        return fail(f"webview-demo APK 读失败：{e}")
    if "classes.dex" not in names:
        return fail(f"webview-demo APK 缺 classes.dex：{names}")
    so = [n for n in names if n.startswith("lib/arm64-v8a/") and
          n.endswith(".so")]
    if not so:
        return fail(f"webview-demo APK 缺 .so：{names}")
    if "AndroidManifest.xml" not in names:
        return fail(f"webview-demo APK 缺 AndroidManifest.xml：{names}")
    strs = dex_strings(dex_bytes)
    for want in ("$code$0", "onCreate$td", "getContentHeight",
                 "getLayerType", "nativeJs_报告", "postDelayed",
                 "getLocationOnScreen",
                 # D-INT-94：WindowInsets 监听器（内容按 insets 留顶部
                 # 内边距，标题栏不再盖字）。onApplyWindowInsets 是
                 # 监听器方法；getInsets/setTranslationY/requestApplyInsets/
                 # setOnApplyWindowInsetsListener 是调用链；statusBars/
                 # captionBar 是掩码（`|` 位运算）。
                 # D-INT-95：debug 标识——debug 构建的 DEX 含
                 # addDebugBadge 方法与 "DEBUG" 字符串（右上角缎带）。
                 # D-INT-97：缎带重做为斜向红缎带 + 点按展开指标面板：
                 # onClick（点缎带切换面板）与 doFrame（Choreographer
                 # 帧采样）是三回调的另两项，setRotation 画 +45° 缎带，
                 # "TieDirect Performance" 是面板标题。
                 # D-INT-99：缎带/面板改走两个透明 Dialog 窗（盖在
                 # 标题栏之上）：requestWindowFeature（去标题）、
                 # setDimAmount（不压暗底层）、setBackgroundDrawable
                 # （透明背景）、dismiss（点缎带收起面板窗、
                 # onDestroy dismiss 两窗）、dismissDebugDialogs
                 # （onDestroy 调的防漏窗 helper）。onApplyWindowInsets
                 # 等 insets 串仍由 D-INT-94 的 WebView 自身监听器
                 # （网页演示$3）提供，debug 缎带已不再用 insets。
                 "onApplyWindowInsets", "getInsets", "setTranslationY",
                 "requestApplyInsets", "setOnApplyWindowInsetsListener",
                 "statusBars", "captionBar", "addDebugBadge", "DEBUG",
                 "onClick", "doFrame", "setRotation",
                 "TieDirect Performance", "requestWindowFeature",
                 "setDimAmount", "setBackgroundDrawable", "dismiss",
                 "dismissDebugDialogs"):
        if want not in strs:
            return fail(f"webview-demo DEX 缺标识 {want}")
    # D-INT-88：清单 theme 必须是 TYPE_REFERENCE 0x01030007
    # （NoTitleBar.Fullscreen），字符串形式会被系统忽略、标题栏
    # 盖住 WebView 内容。
    theme = manifest_theme(z.read("AndroidManifest.xml"))
    if theme != (0x01, 0x01030007):
        return fail(f"webview-demo 清单 theme 不是 TYPE_REFERENCE "
                    f"0x01030007：{theme}")
    # D-INT-87：延时探针（静态对照页）与 JS 度量探针（setTimeout 读
    # offsetHeight 等）只以子串形式出现在 DEX 字符串常量里（整条
    # data: URL / 整段页内脚本），不是独立字符串表项，故作子串
    # 断言，不作精确匹配——精确匹配会误报“DEX 缺标识”。
    for want in ("静态对照", "度量体高"):
        if not any(want in s for s in strs):
            return fail(f"webview-demo DEX 缺标识 {want}")
    if "setLayerType" in strs:
        return fail("webview-demo DEX 仍含 setLayerType：D-INT-84 去掉的"
                    "软件渲染层不得回来")
    # D-INT-99：debug 缎带/面板改走 Dialog 窗，不再 addContentView。
    if "addContentView" in strs:
        return fail("webview-demo DEX 仍含 addContentView：D-INT-99 的"
                    "debug 缎带/面板已改走 Dialog 窗，不得再用"
                    "addContentView 挂进 Activity")
    print(f"webview-demo DEX：{len(strs)} 个字符串，含 $code$0、"
          f"onCreate$td、getContentHeight、getLayerType、nativeJs_报告、"
          f"postDelayed、getLocationOnScreen、静态对照、度量体高、"
          f"addDebugBadge、DEBUG、onClick、doFrame、setRotation、"
          f"TieDirect Performance、requestWindowFeature、setDimAmount、"
          f"setBackgroundDrawable、dismiss、dismissDebugDialogs"
          f"（D-INT-95/97/99 debug 标识），"
          f"无 setLayerType、无 addContentView；"
          f"清单 theme=TYPE_REFERENCE 0x01030007；"
          f".so：{so}")
    return 0


def main():
    work = tempfile.mkdtemp(prefix="tiecc-e2e-")
    out_dir = os.path.join(work, "out")
    print(f"问候工程：{GREETING}")
    print(f"输出目录：{out_dir}")

    p = subprocess.run(
        [TIECC, "build-apk", "--project", GREETING, "--out", out_dir],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=300)
    print("--- build-apk stdout ---")
    print(p.stdout, end="")
    print("--- build-apk stderr ---")
    print(p.stderr, end="")
    if p.returncode != 0:
        m = re.search(r"缺：(.+)）$", p.stderr, re.M)
        if "CLI-090" in p.stderr:
            print("E2E BLOCKED：管线尚未齐全，build-apk 未能执行。")
            print(f"  缺失段：{m.group(1) if m else '（未能解析）'}")
            print("  待该段落盘后重跑本脚本，同一断言直接生效。")
            return 2
        return fail(f"build-apk 退出码 {p.returncode}（非 CLI-090）")

    apk = os.path.join(out_dir, "greeting.apk")
    if not os.path.isfile(apk):
        return fail(f"APK 不存在：{apk}")
    size = os.path.getsize(apk)
    sha = hashlib.sha256(open(apk, "rb").read()).hexdigest()
    print(f"APK：{apk}")
    print(f"APK 字节数：{size}")
    print(f"APK SHA-256：{sha}")

    p = subprocess.run([TIECC, "verify-apk", apk],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120)
    print("--- verify-apk ---")
    print(p.stdout, end="")
    if p.returncode != 0:
        return fail(f"verify-apk 退出码 {p.returncode}")

    try:
        z = zipfile.ZipFile(apk)
        names = z.namelist()
    except Exception as e:
        return fail(f"APK 不是合法 ZIP：{e}")
    so = [n for n in names if n.startswith("lib/arm64-v8a/") and
          n.endswith(".so")]
    if so != ["lib/arm64-v8a/libgreeting.so"]:
        return fail(f"问候 .so 名须为 libgreeting.so（D-INT-40：包名最后一段）：{so}")
    if "AndroidManifest.xml" not in names:
        return fail(f"APK 缺 AndroidManifest.xml：{names}")
    dex = [n for n in names if n.endswith(".dex")]
    if dex:
        return fail(f"第 1 阶段 APK 不应含 .dex：{dex}")
    print(f"APK 条目：{len(names)} 个，.so：{so}")
    print(f"E2E PASS：问候 APK 构建并自验通过（{size} 字节，SHA-256 {sha}）")
    rc = check_code_a_demo(work)
    if rc != 0:
        return rc
    rc = check_webview_demo(work)
    if rc != 0:
        return rc
    print("E2E PASS：问候 + @code A 演示 + WebView 演示均构建并自验通过")
    return 0


if __name__ == "__main__":
    sys.exit(main())
