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
import shutil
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
BRIDGE_DEMO = os.path.join(REPO, "examples", "bridge-demo")
BRIDGE2_DEMO = os.path.join(REPO, "examples", "bridge2-demo")
TTS_DEMO = os.path.join(REPO, "examples", "tts-demo")
OVERLAY_DEMO = os.path.join(REPO, "examples", "overlay-demo")
D75_DEMO = os.path.join(REPO, "examples", "d75-demo")
TASKGROUP_DEMO = os.path.join(REPO, "examples", "taskgroup-demo")
NOTIFY_DEMO = os.path.join(REPO, "examples", "notify-demo")
TTSSTOP_DEMO = os.path.join(REPO, "examples", "ttsstop-demo")
PERMISSION_DEMO = os.path.join(REPO, "examples", "permission-demo")
CORO_DEMO = os.path.join(REPO, "examples", "coro-demo")
OVERLAY_DEMO = os.path.join(REPO, "examples", "overlay-demo")
TTS_DEMO = os.path.join(REPO, "examples", "tts-demo")
# E8：事件桥设计基线（设计稿提交）；载体模板相对它零改动。
BRIDGE_BASELINE_REF = "a8203f8"
# E8：桥相关 DEX 名——CallBuiltin 名（td_bridge_next_*，设计 §3.3）
# 是原生侧符号，绝不得出现在 DEX 方法表/字符串表里；nativeOnBridge*
# 是假想的 DEX 侧桥入口形态，同样不得出现。
BRIDGE_FORBIDDEN = ("td_bridge", "nativeOnBridge")
ACC_NATIVE = 0x0100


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


def find_apksigner():
    # 与 find_android_jar 同序：TIECC_APKSIGNER → 内置回退
    # $HOME/workspace/aster-tiecode-plugin/tools/android-14/apksigner
    # → PATH。缺失时调用方按 BLOCKED 处理（不判 FAIL）。
    env = os.environ.get("TIECC_APKSIGNER", "")
    if env and os.path.isfile(env):
        return env
    fallback = os.path.join(os.environ.get("HOME", ""),
                            "workspace", "aster-tiecode-plugin", "tools",
                            "android-14", "apksigner")
    if os.path.isfile(fallback):
        return fallback
    import shutil
    return shutil.which("apksigner") or ""


def read_uleb128(data, pos):
    # DEX uleb128：返回 (值, 下一位置)。
    result = 0
    shift = 0
    while True:
        b = data[pos]
        pos += 1
        result |= (b & 0x7F) << shift
        if not (b & 0x80):
            return result, pos
        shift += 7


def dex_method_table(dex_bytes):
    # 最小 DEX 方法表读取（E8 用）：method_ids 全表 + 各 class_def 的
    # class_data，返回 [(类描述符, 方法名, 原型描述符, access_flags)]。
    # method_ids 只有引用（无 access_flags）；native 判定（0x0100）
    # 须走 class_data 的 encoded_method（native 方法 code_off 为 0，
    # 但仍有 class_data 条目）。未在任何 class_data 里出现的方法
    # （如父类引用）access_flags 留 0。
    import struct
    if len(dex_bytes) < 0x70 or dex_bytes[:4] != b"dex\n":
        return []
    strs = dex_strings(dex_bytes)
    type_n, type_off = struct.unpack_from("<II", dex_bytes, 0x40)
    types = []
    for i in range(type_n):
        sidx = struct.unpack_from("<I", dex_bytes, type_off + i * 4)[0]
        types.append(strs[sidx] if sidx < len(strs) else "?")
    proto_n, proto_off = struct.unpack_from("<II", dex_bytes, 0x48)

    def proto_desc(pidx):
        if pidx >= proto_n:
            return "?"
        _, ridx, params_off = struct.unpack_from(
            "<III", dex_bytes, proto_off + pidx * 12)
        params = ""
        if params_off:
            cnt = struct.unpack_from("<I", dex_bytes, params_off)[0]
            params = "".join(
                types[struct.unpack_from(
                    "<H", dex_bytes, params_off + 4 + j * 2)[0]]
                if struct.unpack_from(
                    "<H", dex_bytes, params_off + 4 + j * 2)[0] < len(types)
                else "?"
                for j in range(cnt))
        ret = types[ridx] if ridx < len(types) else "?"
        return "(" + params + ")" + ret

    method_n, method_off = struct.unpack_from("<II", dex_bytes, 0x58)
    methods = []
    for i in range(method_n):
        cidx, pidx, nidx = struct.unpack_from(
            "<HHI", dex_bytes, method_off + i * 8)
        name = strs[nidx] if nidx < len(strs) else "?"
        cls = types[cidx] if cidx < len(types) else "?"
        methods.append([cls, name, proto_desc(pidx), 0])
    class_n, class_off = struct.unpack_from("<II", dex_bytes, 0x60)
    for i in range(class_n):
        cdef = struct.unpack_from("<8I", dex_bytes, class_off + i * 32)
        data_off = cdef[6]
        if not data_off:
            continue
        p = data_off
        n_static, p = read_uleb128(dex_bytes, p)
        n_instance, p = read_uleb128(dex_bytes, p)
        n_direct, p = read_uleb128(dex_bytes, p)
        n_virtual, p = read_uleb128(dex_bytes, p)
        for _ in range(n_static + n_instance):
            _, p = read_uleb128(dex_bytes, p)
            _, p = read_uleb128(dex_bytes, p)
        midx = 0
        for _ in range(n_direct):
            diff, p = read_uleb128(dex_bytes, p)
            flags, p = read_uleb128(dex_bytes, p)
            _, p = read_uleb128(dex_bytes, p)
            midx += diff
            if midx < len(methods):
                methods[midx][3] = flags
        midx = 0
        for _ in range(n_virtual):
            diff, p = read_uleb128(dex_bytes, p)
            flags, p = read_uleb128(dex_bytes, p)
            _, p = read_uleb128(dex_bytes, p)
            midx += diff
            if midx < len(methods):
                methods[midx][3] = flags
    return [(c, n, pr, f) for (c, n, pr, f) in methods]


def find_forbidden_methods(method_names, forbidden):
    # 方法名里含任一 forbidden 子串的，返回去重排序后的命中表。
    return sorted({m for m in method_names
                   if any(f in m for f in forbidden)})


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
    pool_base = off + sstart
    offs = struct.unpack_from("<%dI" % scount, axml_bytes, off + hsize)
    strings = []
    for o in offs:
        p = pool_base + o
        if flags & 0x100:
            # UTF-8 串（清单串池改 UTF-8 后）：[UTF-16 长度][UTF-8 长度]
            # + 字节 + NUL；每个长度 <0x80 时 1 字节，否则 2 字节。
            def _u8len(q):
                b0 = axml_bytes[q]
                if b0 & 0x80:
                    return ((b0 & 0x7F) << 8) | axml_bytes[q + 1], q + 2
                return b0, q + 1
            _, p = _u8len(p)  # UTF-16 长度，只消费
            ln, p = _u8len(p)  # UTF-8 长度
            strings.append(axml_bytes[p:p + ln].decode("utf-8", "replace"))
            continue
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
    # S4-CF-N2 (a)：原生载体 onCreate 包装——DEX 方法表须含
    # Window.takeSurface(SurfaceHolder$Callback2;)V 引用（新方法引用，
    # 修前全仓 0 次）与 takeSurface 字符串。
    triples = {(c, n, pr)
               for (c, n, pr, _f) in dex_method_table(dex_bytes)}
    if ("Landroid/view/Window;", "takeSurface",
            "(Landroid/view/SurfaceHolder$Callback2;)V") not in triples:
        return fail("code-a-demo DEX 缺 takeSurface 方法引用：原生 "
                    "onCreate 包装未生成")
    if "takeSurface" not in strs:
        return fail("code-a-demo DEX 缺 takeSurface 字符串")
    # D-INT-111：与探针 APK 的 DEX 方法引用逐项比对——探针 DEX
    # （javac 产出、真机已证能画）是框架方法签名的权威；CF-1 初版
    # 写成 Window$Callback2，启动即 NoSuchMethodError。另断言错误
    # 类型在 DEX 字符串表里不存在。
    probe = os.path.expanduser(
        "~/workspace/takesurface-probe/takesurface-probe.apk")
    if not os.path.exists(probe):
        print("E2E BLOCKED：找不到探针 APK "
              "~/workspace/takesurface-probe/takesurface-probe.apk，"
              "takeSurface 探针比对未执行。")
        return 2
    try:
        pz = zipfile.ZipFile(probe)
        probe_triples = {(c, n, pr)
                         for (c, n, pr, _f) in
                         dex_method_table(pz.read("classes.dex"))}
    except Exception as e:
        return fail(f"探针 APK 读失败：{e}")
    want = ("Landroid/view/Window;", "takeSurface",
            "(Landroid/view/SurfaceHolder$Callback2;)V")
    if want not in probe_triples:
        return fail("探针 DEX 缺 takeSurface(SurfaceHolder$Callback2) "
                    "引用：探针包异常，先核对探针")
    if want not in triples:
        return fail("code-a-demo DEX 的 takeSurface 引用与探针不一致")
    if any("Window$Callback2" in s for s in strs):
        return fail("code-a-demo DEX 含错误类型 Window$Callback2："
                    "D-INT-111 回归")
    print("code-a-demo DEX（D-INT-111）：takeSurface 引用与探针逐项"
          "一致，无 Window$Callback2 残留")
    # S4-CF-N4 (b)：原生载体 onCreate 包装——DEX 方法表须含
    # Window.takeInputQueue(InputQueue$Callback;)V 引用（新方法引用）
    # 与 takeInputQueue 字符串；错误形态 Window$Callback 不得出现
    # （负面对照：把参数写错时本处失败）。
    if ("Landroid/view/Window;", "takeInputQueue",
            "(Landroid/view/InputQueue$Callback;)V") not in triples:
        return fail("code-a-demo DEX 缺 takeInputQueue 方法引用：原生 "
                    "onCreate 包装未加 (b) 释放")
    if "takeInputQueue" not in strs:
        return fail("code-a-demo DEX 缺 takeInputQueue 字符串")
    if any("Window$Callback" in s for s in strs):
        return fail("code-a-demo DEX 含错误类型 Window$Callback："
                    "takeInputQueue 参数写错")
    print("code-a-demo DEX（CF-4）：含 takeInputQueue 方法引用，无 "
          "Window$Callback 残留")
    # S4-CF-N3：onCreate$td 体内不得含 invoke-super（改名剥离；
    # 否则第二次 NativeActivity.onCreate 重注册 takeSurface(this)），
    # onCreate 包装体须含 takeSurface 与 onCreate$td 调用——须真实
    # dexdump -d 核对（D-75 同款，不只信字符串表）。
    dexdump = find_dexdump()
    if not dexdump:
        print("E2E BLOCKED：找不到 dexdump（TIECC_DEXDUMP / 内置回退 / "
              "PATH 均无），code-a-demo onCreate$td invoke-super 核对"
              "未执行。")
        return 2
    with open(os.path.join(work, "code-a.dex"), "wb") as f:
        f.write(dex_bytes)
    p = subprocess.run([dexdump, "-d", os.path.join(work, "code-a.dex")],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120)
    if p.returncode != 0:
        return fail(f"code-a-demo dexdump 退出码 {p.returncode}："
                    f"{p.stderr[:500]}")
    block = d75_activity_block(p.stdout)
    if block is None:
        return fail("code-a-demo DEX 里找不到 TieDirectActivity 类")
    td = dex_method_section(block, "onCreate$td")
    if td is None:
        return fail("code-a-demo DEX 缺 onCreate$td 方法：原生用户体"
                    "未改名")
    if "invoke-super" in td:
        return fail("code-a-demo onCreate$td 仍含 invoke-super：改名剥离"
                    "未生效，第二次 NativeActivity.onCreate 会重注册 "
                    "takeSurface(this)")
    wrap = dex_method_section(block, "onCreate")
    if wrap is None:
        return fail("code-a-demo DEX 缺 onCreate 包装方法")
    if "takeSurface" not in wrap:
        return fail("code-a-demo onCreate 包装体不含 takeSurface 调用")
    if "onCreate$td" not in wrap:
        return fail("code-a-demo onCreate 包装体不含 onCreate$td 调用")
    if "takeInputQueue" not in wrap:
        return fail("code-a-demo onCreate 包装体不含 takeInputQueue 调用")
    # S4-CF-N4 (b)：dispatch 覆写须在原生载体上（体见
    # build_dispatch_method：native → if-nez → super），super 目标
    # 为 NativeActivity；两个 native 声明须为 0x0109。
    for name, event, native in (
            ("dispatchTouchEvent", "Landroid/view/MotionEvent;",
             "nativeOnTouchEvent"),
            ("dispatchKeyEvent", "Landroid/view/KeyEvent;",
             "nativeOnKeyEvent")):
        sec = dex_method_section(block, name)
        if sec is None:
            return fail(f"code-a-demo DEX 缺 {name} 方法：原生载体"
                        "未加 (b) dispatch 覆写")
        if "invoke-super" not in sec or "NativeActivity" not in sec:
            return fail(f"code-a-demo {name} 体不含到 NativeActivity 的 "
                        "invoke-super：super 目标不对")
        if native not in sec:
            return fail(f"code-a-demo {name} 体不调 {native}")
        if not re.search(
                r"name\s+: '" + native + r"'\n\s+type\s+: "
                r"'\(J" + re.escape(event) + r"\)Z'\n\s+access\s+: 0x0109",
                block):
            return fail(f"code-a-demo DEX 缺 {native} native 声明 "
                        "(0x0109)")
    print("code-a-demo DEX（CF-4）：含 takeInputQueue 方法引用；"
          "onCreate 包装体含 takeSurface + takeInputQueue + onCreate$td 调用；"
          "onCreate$td 无 invoke-super；dispatch ×2（super → NativeActivity）"
          "+ native 声明 ×2（0x0109）在")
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
                 # S4-DBG：debug 标识改走统一 SurfaceView（设计稿
                 # stage4/STAGE4-DBG-SURFACE-DESIGN.md §10/§12.1）：
                 # setupDebugSurface（取代 addDebugBadge）建两块
                 # SurfaceView（缎带 86×86dp + 面板 288×208dp），
                 # setZOrderOnTop + TRANSLUCENT；载体类实现
                 # SurfaceHolder$Callback（surfaceCreated/Changed/
                 # Destroyed 是载体类的回调方法，不再转发 native）；
                 # onClick 调 DEX 侧 drawDebugPanel 切换面板展开，
                 # doFrame 每秒推 nativeOnDebugLog 诊断行；缎带文字
                 # 与面板文字由 DEX 侧 Canvas/Paint 系统字体画（S4-SF），
                 # 故 DEX 里有 "DEBUG" / "TieDirect Performance" 串
                 # （系统字体轮起又回 DEX 字符串表）与展开标志字段
                 # __td_dbg_expanded，不再有 Dialog 相关串
                 # （requestWindowFeature/ setDimAmount/
                 # setBackgroundDrawable/dismiss/ dismissDebugDialogs）
                 # 与 setRotation（旋转改 DEX 整数数学）。7 个旧 debug
                 # native（nativeOnDebugSetup / SurfaceCreated /
                 # SurfaceChanged / SurfaceDestroyed / Frame / Toggle /
                 # IsExpanded）S4-SF 已全删，只留 nativeOnDebugLog
                 # 一个日志转发，见下 gone 表。onApplyWindowInsets 等
                 # insets 串仍由 D-INT-94 的 WebView 自身监听器
                 # （网页演示$3）提供。
                 # D-75 H4：UI 恢复唤醒接线（Activity 载体）：
                 # nativeOnUiResume（native 方法）与 __td_ui_handler
                 # （Handler 字段）；Runnable 接口与 run()V 的形态
                 # 由 check_d75_ui_resume_wiring 用 dexdump 按类核对
                 # （字符串表里 Runnable 另有匿名类的同名引用，
                 # 全表搜会串味）。
                 "onApplyWindowInsets", "getInsets", "setTranslationY",
                 "requestApplyInsets", "setOnApplyWindowInsetsListener",
                 "statusBars", "captionBar", "setupDebugSurface",
                 "onClick", "doFrame", "surfaceCreated", "surfaceChanged",
                 "surfaceDestroyed", "nativeOnDebugLog",
                 "setZOrderOnTop", "Landroid/view/SurfaceView;",
                 "Landroid/view/SurfaceHolder$Callback;",
                 "__td_dbg_ribbon_sv", "__td_dbg_panel_sv",
                 "nativeOnUiResume", "__td_ui_handler"):
        if want not in strs:
            return fail(f"webview-demo DEX 缺标识 {want}")
    # S4-DBG：Dialog 缎带残留不得回来（设计稿 §10/§12.1：DEX 里须无
    # Dialog 缎带引用）。S4-SF 起 "DEBUG" / "TieDirect Performance" /
    # __td_dbg_expanded 已回 DEX（DEX 侧 Canvas/Paint 绘制 + 展开标志
    # 回 DEX 字段），故不再列入 gone；7 个旧 debug native（S4-SF 已删）
    # 须一个都不在（负面对照：dint115 旧 DEX 跑本检查失败）。
    for gone in ("addDebugBadge", "dismissDebugDialogs",
                 "requestWindowFeature",
                 "setDimAmount", "setBackgroundDrawable", "dismiss",
                 "setRotation", "Landroid/app/Dialog;",
                 "__td_dbg_ribbon_dlg", "__td_dbg_panel_dlg",
                 "nativeOnDebugSetup", "nativeOnDebugSurfaceCreated",
                 "nativeOnDebugSurfaceChanged",
                 "nativeOnDebugSurfaceDestroyed", "nativeOnDebugFrame",
                 "nativeOnDebugToggle", "nativeOnDebugIsExpanded"):
        if gone in strs:
            return fail(f"webview-demo DEX 仍含 Dialog 缎带残留 {gone}")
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
    # S4-DBG：debug 缎带/面板改走 SurfaceView（decor view 的 addView
    # 挂两块小 SurfaceView），不再 addContentView。
    if "addContentView" in strs:
        return fail("webview-demo DEX 仍含 addContentView：S4-DBG 的"
                    "debug 缎带/面板已改走 SurfaceView，不得再用"
                    "addContentView 挂进 Activity")
    # S4-CF-N2 (a) 负面对照：Activity 载体不调 takeSurface——
    # 同一检查在旧形态 DEX 上须为假（D-INT-105 同款敏感性）。
    if "takeSurface" in strs:
        return fail("webview-demo DEX 不应含 takeSurface：Activity 载体"
                    "无原生 onCreate 包装")
    print(f"webview-demo DEX：{len(strs)} 个字符串，含 $code$0、"
          f"onCreate$td、getContentHeight、getLayerType、nativeJs_报告、"
          f"postDelayed、getLocationOnScreen、静态对照、度量体高、"
          f"setupDebugSurface、surfaceCreated/Changed/Destroyed、"
          f"nativeOnDebugLog、"
          f"setZOrderOnTop、SurfaceView、SurfaceHolder$Callback、"
          f"onClick、doFrame（S4-DBG 统一 SurfaceView 缎带），"
          f"无 setLayerType、无 addContentView、无 Dialog 缎带残留；"
          f"清单 theme=TYPE_REFERENCE 0x01030007；"
          f".so：{so}")
    return 0


def check_carrier_templates_only_d75_diff():
    # E8 + D-75 H4 + S4-CF-N2/N3 + S4-CF-N4 + S4-DBG + D-INT-113 +
    # D-INT-114 + D-INT-115 + D-INT-116 + D-INT-117 + S4-B2-4 +
    # S4-E10 + 面板圆角卡片 + Q_rsqrt（第 4 阶段 Q6）：载体模板
    # 相对桥设计基线 a8203f8 的改动只允许 H4 的 D-75 唤醒接线与 CF-1
    # 的原生 onCreate 包装 + 改名扩展与 CF-4 的 (b) takeInputQueue +
    # dispatch 覆写与 S4-DBG 的统一 SurfaceView 缎带与 D-INT-113 的
    # setFormat 接收者订正与 D-INT-114 的状态栏 translationY 与
    # D-INT-114 补轮的 dispatch 极性注释订正（只改注释、不改码元）与
    # D-INT-115 的 dispatch 改 if-eqz + 缎带 translation/_sv +
    # dispatch 探针 + 探针 debug_build 门控补（正式版不调探针）
    # ——carrier_templates.cpp 净增 1523 行、删 662 行（190/4 是 D-75
    # + CF-1 + CF-4，余 515/660 是 S4-DBG 的 Dialog 版改 SurfaceView
    # 版 443/648 + D-INT-113 4/1 + D-INT-114 43/2 + D-INT-114 补轮
    # 注释订正 7/3 + D-INT-115 18/6，另 S4-SF 的系统字体轮 731/-4
    # 是 DEX 侧 Canvas/Paint 绘制 + 只留 nativeOnDebugLog；D-INT-116
    # 的 drawDebugPanel 标题段 float 临时值改走 v4（v3 恒为标题串）
    # 净增 5 行；D-INT-117 的 drawDebugPanel 5 处截断修法（单参
    # toString/valueOf 改 /range、脚注 idx_reg 24→8、const_int
    # const/16 加固）净增 27 行、删 2 行，按基线 diff 口径）；面板圆角
    # 卡片 + 16dp 边距（2026-12-09 用户定：drawDebugPanel 面板底改
    # drawRoundRect + setup 补 rightMargin/bottomMargin + outs_size
    # 6→8）净增 39 行、删 0 行（修法提交 44 增 5 删，5 删皆为基线后
    # 新增的旧行，抵增不计删），四卡亦圆角（2026-12-10 用户定：
    # draw_card 卡底改 drawRoundRect，半径 12dp = pad）净增 11 行、
    # 删 0 行，另 S4-E10 的 bridge_next_activity_result 通道
    # （main 合入侧 needs_activity 补 5 行，rebase 后 pin 由 1518 补
    # 到 1523）净增 5 行、删 0 行，另 4
    # 文件各 1–4 行注释改名
    # （carrier_templates.h、dex_backend.h、dex_emit.cpp 各 1/1，
    # dex_verify.cpp 1651/3：4/3 是 S4-DBG 注释改名，余 811/0 是
    # D-INT-116 的校验项 145（寄存器合并类型推导），余 836/0 是
    # D-INT-117 的校验项 146（invoke 实参 int/float 类型推导）+
    # 最小堆工作表），
    # synth_classes.cpp 净增 21 行、删 3 行
    # （CF-1b 改名 12/3 + S4-B2-4 的 carrier_type_descriptor 纯原生类
    # fail-closed 9/0），另 ir_to_dalvik.cpp 净增 39 行、删 2 行
    # （S4-B2-4 的 field_type_descriptor 纯原生类 fail-closed 9/0 +
    # Q_rsqrt 的 DEX 移位接通与位重解释 defer 30/2：Shr 按符号选
    # shr/ushr、ShrU（@code `>>>`）恒发 ushr、Bitcast 报 TD-I-106），
    # 且 diff 里须含四处 D-75 标识（Runnable /
    # nativeOnUiResume / __td_ui_handler / build_d75_run）与两处
    # CF-1 标识（takeSurface / build_native_on_create）与两处
    # S4-DBG 标识（setupDebugSurface / SurfaceHolder$Callback）与一处
    # S4-B2-4 标识（B2-4）与一处 S4-E10 标识
    # （bridge_next_activity_result）。
    # 桥本身仍是 DEX 零改动（其 native 方法集对照见 check_bridge_demo
    # 的基线比较）；模板再有任何改动都须先有意识地更新本 pin
    # （只读 git diff，不改工作树）。
    p = subprocess.run(
        ["git", "-C", REPO, "diff", "--numstat",
         BRIDGE_BASELINE_REF + "..HEAD", "--", "src/backend-dex/"],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        timeout=60)
    if p.returncode != 0:
        return fail(f"载体模板基线 diff 执行失败：{p.stderr.strip()}")
    want = ("1523\t662\tsrc/backend-dex/carrier_templates.cpp\n"
            "1\t1\tsrc/backend-dex/carrier_templates.h\n"
            "1\t1\tsrc/backend-dex/dex_backend.h\n"
            "1\t1\tsrc/backend-dex/dex_emit.cpp\n"
            "1651\t3\tsrc/backend-dex/dex_verify.cpp\n"
            "39\t2\tsrc/backend-dex/ir_to_dalvik.cpp\n"
            "21\t3\tsrc/backend-dex/synth_classes.cpp")
    if p.stdout.strip() != want:
        return fail("载体模板相对桥设计基线 "
                    f"{BRIDGE_BASELINE_REF} 的改动不是 H4 的 D-75 接线"
                    f" + CF-1 的原生 onCreate 包装与改名扩展 + CF-4 的 "
                    f"(b) takeInputQueue + dispatch 覆写 + S4-DBG 的统一 "
                    f"SurfaceView 缎带 + D-INT-113 的 setFormat 接收者订正"
                    f" + D-INT-114 的状态栏 translationY + D-INT-114 补轮"
                    f"的 dispatch 极性注释订正 + D-INT-115 的 dispatch 改"
                    f" if-eqz + 缎带 translation/_sv + dispatch 探针 + 探针"
                    f" debug_build 门控补 + D-INT-116 的 drawDebugPanel"
                    f" 标题段 float 临时值改走 v4 + 校验项 145 + D-INT-117"
                    f" 的 drawDebugPanel 5 处截断修法 + 校验项 146 + S4-B2-4"
                    f" 的 $code/合成类纯原生字段 fail-closed + S4-E10"
                    f" 的组合发起触发 + 面板圆角卡片 + 16dp 边距 + 四卡亦圆角"
                    f" + Q_rsqrt 的 DEX 移位接通与位重解释 defer"
                    f"（应为 1523 增 662 删 carrier_templates.cpp、"
                    f"各 1 增 1 删 carrier_templates.h/dex_backend.h/"
                    f"dex_emit.cpp、1651 增 3 删 dex_verify.cpp、39 增 2 删 "
                    f"ir_to_dalvik.cpp、21 增 3 删 synth_classes.cpp）：\n{p.stdout}")
    p = subprocess.run(
        ["git", "-C", REPO, "diff", BRIDGE_BASELINE_REF + "..HEAD",
         "--", "src/backend-dex/"],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        timeout=60)
    if p.returncode != 0:
        return fail(f"载体模板基线 diff 执行失败：{p.stderr.strip()}")
    for marker in ("java/lang/Runnable", "nativeOnUiResume",
                   "__td_ui_handler", "build_d75_run"):
        if marker not in p.stdout:
            return fail(f"载体模板 diff 缺 D-75 标识 {marker}：不是 D-75 "
                        f"接线改动")
    for marker in ("takeSurface", "build_native_on_create"):
        if marker not in p.stdout:
            return fail(f"载体模板 diff 缺 CF-1 标识 {marker}：不是 CF-1 "
                        f"原生 onCreate 包装改动")
    for marker in ("takeInputQueue", "dispatchTouchEvent"):
        if marker not in p.stdout:
            return fail(f"载体模板 diff 缺 CF-4 标识 {marker}：不是 CF-4 "
                        f"(b) takeInputQueue + dispatch 改动")
    for marker in ("setupDebugSurface", "SurfaceHolder$Callback"):
        if marker not in p.stdout:
            return fail(f"载体模板 diff 缺 S4-DBG 标识 {marker}：不是 S4-DBG "
                        f"统一 SurfaceView 缎带改动")
    for marker in ("D-INT-116",):
        if marker not in p.stdout:
            return fail(f"载体模板 diff 缺 D-INT-116 标识 {marker}：不是 "
                        f"D-INT-116 修法 + 校验项 145 改动")
    for marker in ("B2-4",):
        if marker not in p.stdout:
            return fail(f"载体模板 diff 缺 S4-B2-4 标识 {marker}：不是 "
                        f"S4-B2-4 $code/合成类纯原生字段 fail-closed 改动")
    for marker in ("bridge_next_activity_result",):
        if marker not in p.stdout:
            return fail(f"载体模板 diff 缺 S4-E10 标识 {marker}：不是 "
                        f"S4-E10 组合发起触发改动")
    print(f"载体模板：相对桥设计基线 {BRIDGE_BASELINE_REF} 仅 H4 的 "
          f"D-75 接线（53 增 0 删）+ CF-1 的原生 onCreate 包装与改名"
          f"扩展（carrier_templates.cpp 81 增 2 删、synth_classes.cpp "
          f"21 增 3 删：CF-1b 改名 12/3 + S4-B2-4 fail-closed 9/0）+ CF-4 的 "
          f"(b) takeInputQueue + dispatch 覆写"
          f"（carrier_templates.cpp 56 增 2 删）+ S4-DBG 的统一 "
          f"SurfaceView 缎带（carrier_templates.cpp 443 增 648 删、"
          f"另 4 文件注释改名）+ D-INT-113 的 setFormat 接收者订正"
          f"（carrier_templates.cpp 4 增 1 删）+ D-INT-114 的状态栏"
          f" translationY（carrier_templates.cpp 43 增 2 删）+ D-INT-116"
          f" 的 drawDebugPanel 标题段 float 临时值改走 v4（净增 5 行）"
          f" + 校验项 145（dex_verify.cpp 811 增 0 删）+ 面板圆角卡片"
          f" + 16dp 边距（carrier_templates.cpp 净增 39 行、删 0 行）")
    return 0


def check_bridge_demo(work):
    # E8（设计 §5.7 / §10 E8 行）：DEX 侧零改动验证。桥是纯原生侧机制
    # （桥表 + td_event_fire 挂接），不新增 DEX 方法、不改载体模板、
    # 不加 verify_carrier_platform 豁免。
    # 断言：build-apk --carrier activity 退出 0；APK 存在且 verify-apk
    # 通过；apksigner v2/v3 均为 true；DEX 字符串表与方法表不含任何桥
    # 相关名（td_bridge_* / nativeOnBridge* 的反向断言，仿
    # check_webview_demo 的 setLayerType 形态）；DEX 的 native 方法集
    # 相对不含桥的基线（webview-demo 与 permission-demo 两演示 DEX 的
    # native 方法集并集，见下基线对照注释）无新增；
    # nativeOnTaskEvent（C13 既有入口）须在场——证明 native 方法解析
    # 本身有效，非空集假过；载体模板相对设计基线 a8203f8 只有 H4 的
    # D-75 接线 + CF-1 包装 + CF-4 (b) + S4-DBG 缎带（见
    # check_carrier_templates_only_d75_diff）。
    print("=== 桥演示工程（DEX 零改动验证，E8）===")
    rc = check_carrier_templates_only_d75_diff()
    if rc != 0:
        return rc
    jar = find_android_jar()
    if not jar:
        print("E2E BLOCKED：找不到平台 android.jar（TIECC_ANDROID_JAR / "
              "ANDROID_HOME / 内置回退均无），bridge-demo 未执行。")
        return 2
    signer = find_apksigner()
    if not signer:
        print("E2E BLOCKED：找不到 apksigner（TIECC_APKSIGNER / 内置回退"
              "均无），bridge-demo 的签名验证未执行。")
        return 2
    out_dir = os.path.join(work, "bridge-out")
    env = dict(os.environ)
    # E0 构建命令同款：stdlib 与运行时 C 显式指到仓库内（tiecc 也会按
    # 可执行文件/当前目录探测；setdefault 只在调用方未设时补）。
    env.setdefault("TIECC_STDLIB", os.path.join(REPO, "stdlib"))
    env.setdefault("TIEDIRECT_RUNTIME_C",
                  os.path.join(REPO, "src", "runtime", "td_runtime.c"))
    p = subprocess.run(
        [TIECC, "build-apk", "--project", BRIDGE_DEMO, "--out", out_dir,
         "--android-jar", jar, "--carrier", "activity"],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        timeout=300, env=env)
    print("--- bridge-demo build-apk stdout ---")
    print(p.stdout, end="")
    print("--- bridge-demo build-apk stderr ---")
    print(p.stderr, end="")
    if p.returncode != 0:
        return fail(f"bridge-demo build-apk 退出码 {p.returncode}")
    apk = os.path.join(out_dir, "桥接演示.apk")
    if not os.path.isfile(apk):
        return fail(f"bridge-demo APK 不存在：{apk}")
    size = os.path.getsize(apk)
    sha = hashlib.sha256(open(apk, "rb").read()).hexdigest()
    print(f"bridge-demo APK：{apk}（{size} 字节，SHA-256 {sha}）")
    p = subprocess.run([TIECC, "verify-apk", apk],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120)
    print("--- bridge-demo verify-apk ---")
    print(p.stdout, end="")
    if p.returncode != 0:
        return fail(f"bridge-demo verify-apk 退出码 {p.returncode}")
    p = subprocess.run([signer, "verify", "--verbose",
                        "--min-sdk-version", "26", apk],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120)
    print("--- bridge-demo apksigner verify ---")
    print(p.stdout, end="")
    print(p.stderr, end="")
    if p.returncode != 0:
        return fail(f"bridge-demo apksigner 退出码 {p.returncode}")
    if "Verifies" not in p.stdout:
        return fail("bridge-demo apksigner 未报 Verifies：\n" + p.stdout)
    for scheme in ("Verified using v2 scheme (APK Signature Scheme v2): "
                   "true",
                   "Verified using v3 scheme (APK Signature Scheme v3): "
                   "true"):
        if scheme not in p.stdout:
            return fail(f"bridge-demo apksigner {scheme} 未满足：\n"
                        f"{p.stdout}")
    try:
        z = zipfile.ZipFile(apk)
        names = z.namelist()
        dex_bytes = z.read("classes.dex")
    except Exception as e:
        return fail(f"bridge-demo APK 读失败：{e}")
    if "classes.dex" not in names:
        return fail(f"bridge-demo APK 缺 classes.dex：{names}")
    so = [n for n in names if n.startswith("lib/arm64-v8a/") and
          n.endswith(".so")]
    if not so:
        return fail(f"bridge-demo APK 缺 .so：{names}")
    if "AndroidManifest.xml" not in names:
        return fail(f"bridge-demo APK 缺 AndroidManifest.xml：{names}")
    strs = dex_strings(dex_bytes)
    for bad in BRIDGE_FORBIDDEN:
        if any(bad in s for s in strs):
            return fail(f"bridge-demo DEX 字符串表含 {bad}：桥不得新增 "
                        f"DEX 标识")
    table = dex_method_table(dex_bytes)
    if not table:
        return fail("bridge-demo DEX 方法表为空：方法表解析异常")
    method_names = [n for (_c, n, _p, _f) in table]
    # 负面对照：在临时副本（名单副本，非 DEX 副本）里加一个真实存在的
    # 方法名 onCreate，扫描须命中——证明该检查真实敏感；随后恢复原
    # 名单做正式断言。
    neg = find_forbidden_methods(method_names,
                                 BRIDGE_FORBIDDEN + ("onCreate",))
    if "onCreate" not in neg:
        return fail("负面对照未触发：方法表扫描未发现 onCreate，E8 检查"
                    "不敏感")
    print(f"负面对照：forbidden+onCreate 命中 {neg}（预期命中，检查敏感）")
    hits = find_forbidden_methods(method_names, BRIDGE_FORBIDDEN)
    if hits:
        return fail(f"bridge-demo DEX 方法表含桥相关方法：{hits}")
    native = {(n, pr) for (_c, n, pr, fl) in table if fl & ACC_NATIVE}
    if "nativeOnTaskEvent" not in {n for (n, _p) in native}:
        return fail("bridge-demo DEX 未找到 nativeOnTaskEvent：native 方法"
                    "解析异常或载体缺 C13 入口")
    # 基线对照：不含桥的两演示 DEX 的 native 方法集并集。E8-FIX：
    # 单一 webview-demo 基线口径有缺口——webview-demo 不注册广播
    # 接收器，而 bridge-demo 为覆盖 V-E3 必须调 `注册广播接收器`
    # （E3：未注册动作的桥任务以通用码 1 立即失败），该引用触发
    # needs_receiver，载体即发射第 3 段 W6 的 TieDirectReceiver
    # 转发方法 nativeOnBroadcast(JLjava/lang/String;
    # Landroid/content/Intent;)V。对照实验：零桥代码的
    # permission-demo（第 2 段演示，同样注册接收器）DEX 里同样含
    # 该方法——任一覆盖 V-E3 的演示都会相对“不用广播的 webview-demo
    # 基线”多出这一个 W6 转发方法，不是桥新增的入口。故基线取
    # webview-demo（Activity/WebView 路径）与 permission-demo
    # （广播接收器路径）两演示 native 方法集的并集：桥真正新增的
    # native 方法不会在任一不含桥的演示里出现，仍会被本断言捕获。
    # 比较键取 (方法名, 原型)，不取声明类：三演示包名不同，类描述
    # 符必然不同；载体 native 方法名与原型在演示间应完全一致。
    # permission-demo 按其自有套件 tests/permission/run_tests.py
    # 的命令构建（默认载体、不加 --carrier）：基线只取其 DEX 的
    # native 方法集，载体差异不影响 (方法名, 原型) 键。
    webview_apk = os.path.join(work, "webview-out", "网页演示.apk")
    if not os.path.isfile(webview_apk):
        return fail(f"基线 webview-demo APK 不存在：{webview_apk}")
    try:
        wdex = zipfile.ZipFile(webview_apk).read("classes.dex")
    except Exception as e:
        return fail(f"基线 webview-demo APK 读失败：{e}")
    wnative = {(n, pr) for (_c, n, pr, fl) in dex_method_table(wdex)
               if fl & ACC_NATIVE}
    perm_out = os.path.join(work, "permission-out")
    p = subprocess.run(
        [TIECC, "build-apk", "--project", PERMISSION_DEMO, "--out",
         perm_out, "--android-jar", jar],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        timeout=300, env=env)
    if p.returncode != 0:
        return fail(f"基线 permission-demo build-apk 退出码 "
                    f"{p.returncode}")
    perm_apk = os.path.join(perm_out, "权限演示.apk")
    if not os.path.isfile(perm_apk):
        return fail(f"基线 permission-demo APK 不存在：{perm_apk}")
    try:
        pdex = zipfile.ZipFile(perm_apk).read("classes.dex")
    except Exception as e:
        return fail(f"基线 permission-demo APK 读失败：{e}")
    pnative = {(n, pr) for (_c, n, pr, fl) in dex_method_table(pdex)
               if fl & ACC_NATIVE}
    baseline = wnative | pnative
    extra = sorted(native - baseline)
    if extra:
        return fail("bridge-demo DEX 相对 webview-demo + permission-demo "
                    f"并集基线新增 native 方法：{extra}")
    # 负面对照：往 bridge-demo 的 native 方法集副本里临时注入一个
    # 假的桥风格 native 方法名，基线比较须把它报出来——证明修正后
    # 的检查仍对真正的新增敏感（不是并集把断言放空）。随后丢弃副本，
    # 正式断言已在上文通过。
    control = sorted((native | {("nativeOnBridgeFake", "(J)V")})
                     - baseline)
    if ("nativeOnBridgeFake", "(J)V") not in control:
        return fail("负面对照未触发：并集基线比较未发现注入的假 native "
                    "方法，E8-FIX 后的检查不敏感")
    print(f"负面对照：注入 nativeOnBridgeFake 后基线比较命中 {control}"
          f"（预期命中，检查敏感）")
    print(f"bridge-demo DEX：{len(table)} 个方法，native {len(native)} 个"
          f"（含 nativeOnTaskEvent，无 td_bridge/nativeOnBridge，相对 "
          f"webview-demo + permission-demo 并集基线无新增 native 方法）;"
          f"apksigner v2/v3 true；.so：{so}")
    return 0


def check_bridge2_demo(work):
    # 桥第二批 B2-E8（设计 §15 E8 行）：DEX 侧零改动验证——第二批的
    # 4 个新方法 + 10 个超时重载 + 3 个新结果类全是原生侧 / stdlib
    # 声明，不新增 DEX 方法、不改载体模板（B2-E2 的 needs_activity
    # 触发改动只改何时建 Activity 载体，不改模板本身；模板 pin 见
    # check_carrier_templates_only_d75_diff，B2-E8 不动它）。
    # 断言与 check_bridge_demo 同款：build-apk --carrier activity
    # 退出 0；APK 存在且 verify-apk 通过；apksigner v2/v3 均为 true；
    # DEX 字符串表与方法表不含任何桥相关名（BRIDGE_FORBIDDEN 反向
    # 断言）；DEX 的 native 方法集相对四演示并集基线无新增；
    # nativeOnTaskEvent（C13 既有入口）须在场。
    # 基线四演示（E8-FIX 同款推理再推一格）：bridge2-demo 为覆盖
    # V-E10/V-E13 在创建完毕建 TextToSpeech + TieDirectTtsInitListener，
    # 该引用触发第 3 段 W6 的 TTS 监听器转发方法 nativeOnTtsInit
    # (JI)V——任一建 TTS 监听器的演示都会相对“webview + permission”
    # 基线多出这一个 W6 转发方法，不是桥新增的入口。B2-E10 接线后
    # bridge2-demo 又在第 2 步懒建悬浮窗（TieDirectOverlayListener），
    # 同理触发 W6 的悬浮窗监听器转发方法 nativeOnOverlayTouch
    # (JLandroid/view/View;Landroid/view/MotionEvent;)Z——任一建悬
    # 浮窗监听器的演示都会多出这一个 W6 转发方法，也不是桥新增的入
    # 口。故基线取 webview-demo（Activity/WebView 路径）与
    # permission-demo（广播接收器路径）与 tts-demo（TTS 监听器路径）
    # 与 overlay-demo（悬浮窗监听器路径）四演示 native 方法集的并
    # 集：桥真正新增的 native 方法不会在任一不含桥的演示里出现，仍
    # 会被本断言捕获。比较键取 (方法名, 原型)，不取声明类。
    # tts-demo 按默认载体构建（与 permission-demo 基线同款）：基线只
    # 取其 DEX 的 native 方法集，载体差异不影响 (方法名, 原型) 键。
    # overlay-demo 同款（默认载体）。
    print("=== 桥接演示二工程（DEX 零改动验证，B2-E8）===")
    jar = find_android_jar()
    if not jar:
        print("E2E BLOCKED：找不到平台 android.jar（TIECC_ANDROID_JAR / "
              "ANDROID_HOME / 内置回退均无），bridge2-demo 未执行。")
        return 2
    signer = find_apksigner()
    if not signer:
        print("E2E BLOCKED：找不到 apksigner（TIECC_APKSIGNER / 内置回退"
              "均无），bridge2-demo 的签名验证未执行。")
        return 2
    out_dir = os.path.join(work, "bridge2-out")
    env = dict(os.environ)
    env.setdefault("TIECC_STDLIB", os.path.join(REPO, "stdlib"))
    env.setdefault("TIEDIRECT_RUNTIME_C",
                  os.path.join(REPO, "src", "runtime", "td_runtime.c"))
    p = subprocess.run(
        [TIECC, "build-apk", "--project", BRIDGE2_DEMO, "--out", out_dir,
         "--android-jar", jar, "--carrier", "activity"],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        timeout=300, env=env)
    print("--- bridge2-demo build-apk stdout ---")
    print(p.stdout, end="")
    print("--- bridge2-demo build-apk stderr ---")
    print(p.stderr, end="")
    if p.returncode != 0:
        return fail(f"bridge2-demo build-apk 退出码 {p.returncode}")
    apk = os.path.join(out_dir, "桥接演示二.apk")
    if not os.path.isfile(apk):
        return fail(f"bridge2-demo APK 不存在：{apk}")
    size = os.path.getsize(apk)
    sha = hashlib.sha256(open(apk, "rb").read()).hexdigest()
    print(f"bridge2-demo APK：{apk}（{size} 字节，SHA-256 {sha}）")
    p = subprocess.run([TIECC, "verify-apk", apk],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120)
    print("--- bridge2-demo verify-apk ---")
    print(p.stdout, end="")
    if p.returncode != 0:
        return fail(f"bridge2-demo verify-apk 退出码 {p.returncode}")
    p = subprocess.run([signer, "verify", "--verbose",
                        "--min-sdk-version", "26", apk],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120)
    print("--- bridge2-demo apksigner verify ---")
    print(p.stdout, end="")
    print(p.stderr, end="")
    if p.returncode != 0:
        return fail(f"bridge2-demo apksigner 退出码 {p.returncode}")
    if "Verifies" not in p.stdout:
        return fail("bridge2-demo apksigner 未报 Verifies：\n" + p.stdout)
    for scheme in ("Verified using v2 scheme (APK Signature Scheme v2): "
                   "true",
                   "Verified using v3 scheme (APK Signature Scheme v3): "
                   "true"):
        if scheme not in p.stdout:
            return fail(f"bridge2-demo apksigner {scheme} 未满足：\n"
                        f"{p.stdout}")
    try:
        z = zipfile.ZipFile(apk)
        names = z.namelist()
        dex_bytes = z.read("classes.dex")
    except Exception as e:
        return fail(f"bridge2-demo APK 读失败：{e}")
    if "classes.dex" not in names:
        return fail(f"bridge2-demo APK 缺 classes.dex：{names}")
    so = [n for n in names if n.startswith("lib/arm64-v8a/") and
          n.endswith(".so")]
    if not so:
        return fail(f"bridge2-demo APK 缺 .so：{names}")
    if "AndroidManifest.xml" not in names:
        return fail(f"bridge2-demo APK 缺 AndroidManifest.xml：{names}")
    strs = dex_strings(dex_bytes)
    for bad in BRIDGE_FORBIDDEN:
        if any(bad in s for s in strs):
            return fail(f"bridge2-demo DEX 字符串表含 {bad}：桥不得新增 "
                        f"DEX 标识")
    table = dex_method_table(dex_bytes)
    if not table:
        return fail("bridge2-demo DEX 方法表为空：方法表解析异常")
    method_names = [n for (_c, n, _p, _f) in table]
    neg = find_forbidden_methods(method_names,
                                 BRIDGE_FORBIDDEN + ("onCreate",))
    if "onCreate" not in neg:
        return fail("负面对照未触发：方法表扫描未发现 onCreate，B2-E8 检查"
                    "不敏感")
    print(f"负面对照：forbidden+onCreate 命中 {neg}（预期命中，检查敏感）")
    hits = find_forbidden_methods(method_names, BRIDGE_FORBIDDEN)
    if hits:
        return fail(f"bridge2-demo DEX 方法表含桥相关方法：{hits}")
    native = {(n, pr) for (_c, n, pr, fl) in table if fl & ACC_NATIVE}
    if "nativeOnTaskEvent" not in {n for (n, _p) in native}:
        return fail("bridge2-demo DEX 未找到 nativeOnTaskEvent：native 方法"
                    "解析异常或载体缺 C13 入口")
    webview_apk = os.path.join(work, "webview-out", "网页演示.apk")
    if not os.path.isfile(webview_apk):
        return fail(f"基线 webview-demo APK 不存在：{webview_apk}")
    try:
        wdex = zipfile.ZipFile(webview_apk).read("classes.dex")
    except Exception as e:
        return fail(f"基线 webview-demo APK 读失败：{e}")
    wnative = {(n, pr) for (_c, n, pr, fl) in dex_method_table(wdex)
               if fl & ACC_NATIVE}
    perm_out = os.path.join(work, "permission-out")
    perm_apk = os.path.join(perm_out, "权限演示.apk")
    if not os.path.isfile(perm_apk):
        p = subprocess.run(
            [TIECC, "build-apk", "--project", PERMISSION_DEMO, "--out",
             perm_out, "--android-jar", jar],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
            timeout=300, env=env)
        if p.returncode != 0:
            return fail(f"基线 permission-demo build-apk 退出码 "
                        f"{p.returncode}")
        if not os.path.isfile(perm_apk):
            return fail(f"基线 permission-demo APK 不存在：{perm_apk}")
    try:
        pdex = zipfile.ZipFile(perm_apk).read("classes.dex")
    except Exception as e:
        return fail(f"基线 permission-demo APK 读失败：{e}")
    pnative = {(n, pr) for (_c, n, pr, fl) in dex_method_table(pdex)
               if fl & ACC_NATIVE}
    tts_out = os.path.join(work, "tts-out")
    p = subprocess.run(
        [TIECC, "build-apk", "--project", TTS_DEMO, "--out",
         tts_out, "--android-jar", jar],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        timeout=300, env=env)
    if p.returncode != 0:
        return fail(f"基线 tts-demo build-apk 退出码 {p.returncode}")
    tts_apk = os.path.join(tts_out, "语音演示.apk")
    if not os.path.isfile(tts_apk):
        return fail(f"基线 tts-demo APK 不存在：{tts_apk}")
    try:
        tdex = zipfile.ZipFile(tts_apk).read("classes.dex")
    except Exception as e:
        return fail(f"基线 tts-demo APK 读失败：{e}")
    tnative = {(n, pr) for (_c, n, pr, fl) in dex_method_table(tdex)
               if fl & ACC_NATIVE}
    overlay_out = os.path.join(work, "overlay-out")
    p = subprocess.run(
        [TIECC, "build-apk", "--project", OVERLAY_DEMO, "--out",
         overlay_out, "--android-jar", jar],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        timeout=300, env=env)
    if p.returncode != 0:
        return fail(f"基线 overlay-demo build-apk 退出码 {p.returncode}")
    overlay_apk = os.path.join(overlay_out, "悬浮演示.apk")
    if not os.path.isfile(overlay_apk):
        return fail(f"基线 overlay-demo APK 不存在：{overlay_apk}")
    try:
        odex = zipfile.ZipFile(overlay_apk).read("classes.dex")
    except Exception as e:
        return fail(f"基线 overlay-demo APK 读失败：{e}")
    onative = {(n, pr) for (_c, n, pr, fl) in dex_method_table(odex)
               if fl & ACC_NATIVE}
    baseline = wnative | pnative | tnative | onative
    extra = sorted(native - baseline)
    if extra:
        return fail("bridge2-demo DEX 相对 webview-demo + permission-demo "
                    f"+ tts-demo + overlay-demo 并集基线新增 native 方法：{extra}")
    control = sorted((native | {("nativeOnBridgeFake", "(J)V")})
                     - baseline)
    if ("nativeOnBridgeFake", "(J)V") not in control:
        return fail("负面对照未触发：并集基线比较未发现注入的假 native "
                    "方法，B2-E8 后的检查不敏感")
    print(f"负面对照：注入 nativeOnBridgeFake 后基线比较命中 {control}"
          f"（预期命中，检查敏感）")
    print(f"bridge2-demo DEX：{len(table)} 个方法，native {len(native)} 个"
          f"（含 nativeOnTaskEvent，无 td_bridge/nativeOnBridge，相对 "
          f"webview-demo + permission-demo + tts-demo + overlay-demo 并集基线无新增 "
          f"native 方法）;apksigner v2/v3 true；.so：{so}")
    return 0


def steps_page_url_issues(literals):
    # 返回问题表（空表 = 通过）。前 7 份步骤页 data: URL 每份只允许
    # 一个裸 #，即末尾的 :target 锚点 #sN；文档部分的 #（CSS 选择器/
    # 颜色）必须写 %23，否则第一个裸 # 即 fragment 起点，文档在该处
    # 截断、页面白屏（D-INT-107）。第 8 份是 V-B2 等按键后退出小页
    # （第二批小修补）：无锚点、无 #、无 %23，须含“等按键后退出”与
    # 销毁失败行原文——D-INT-107 的性质（文档无裸 # 截断）对它同样
    # 成立，只是形态不同，故单独立断言，不放进 7 份的循环。
    issues = []
    if len(literals) != 8:
        issues.append(f"步骤页 data: URL 应为 8 份（7 步骤页 + 1 销毁页），"
                      f"实得 {len(literals)} 份")
        return issues
    for i, lit in enumerate(literals[:7], 1):
        head, sep, frag = lit.rpartition("#")
        if not sep:
            issues.append(f"第 {i} 份无锚点 #s{i}")
            continue
        if "#" in head:
            issues.append(f"第 {i} 份文档部分含裸 #（应在首个 # 前截断）："
                          f"{head[-40:]}")
        if frag != f"s{i}":
            issues.append(f"第 {i} 份锚点应为 #s{i}，实为 #{frag}")
        if lit.count("%23") != 7:
            issues.append(f"第 {i} 份 %23 应为 7 个，实为 "
                          f"{lit.count('%23')} 个")
        if "<div id=bar>" not in head:
            issues.append(f"第 {i} 份文档部分缺 <div id=bar>")
        if head.count("<div class=s id=s") != 7:
            issues.append(f"第 {i} 份文档部分步骤 div 应为 7 个，实为 "
                          f"{head.count('<div class=s id=s')} 个")
    destroy = literals[7]
    if "#" in destroy:
        issues.append("第 8 份销毁页含裸 #（无锚点页不应有 #）")
    if "等按键后退出" not in destroy:
        issues.append("第 8 份销毁页缺“等按键后退出”")
    if "bridge waiters failed on destroy: count=1 code=1" not in destroy:
        issues.append("第 8 份销毁页缺销毁失败行原文")
    return issues


def check_steps_page_data_urls():
    # D-INT-107：桥演示步骤页 data: URL 转义检查（纯源码检查，不构建）。
    # 断言：main.t 里前 7 份步骤页 data: URL 每份只含一个裸 #（末尾锚点
    # #sN），文档部分的 7 个 # 全写 %23，且文档含顶栏 div 与 7 个步骤
    # div；第 8 份销毁页（V-B2）无 #、含“等按键后退出”与销毁失败行
    # 原文；修前形态（裸 #）须被同一检查报出（负面对照）。
    print("=== 桥演示步骤页 data: URL 转义检查（D-INT-107）===")
    main_t = os.path.join(BRIDGE_DEMO, "src", "main.t")
    try:
        src = open(main_t, encoding="utf-8").read()
    except Exception as e:
        return fail(f"桥演示 main.t 读失败：{e}")
    lits = re.findall(
        r'wv\.loadUrl\("(data:text/html,<meta name=viewport.*?)"\);', src)
    issues = steps_page_url_issues(lits)
    if issues:
        return fail("步骤页 data: URL 检查未通过：\n" + "\n".join(issues))
    # 负面对照：把第 1 份的 %23 还原成裸 #（即修前形态），同一检查
    # 必须报出文档部分裸 #——证明该检查真实敏感；随后丢弃副本。
    bad = list(lits)
    bad[0] = bad[0].replace("%23", "#")
    neg = steps_page_url_issues(bad)
    if not any("裸 #" in s for s in neg):
        return fail("负面对照未触发：修前形态（裸 #）未被步骤页检查报出，"
                    "D-INT-107 检查不敏感")
    print(f"负面对照：修前形态命中 {neg}（预期命中，检查敏感）")
    print("步骤页 data: URL：8 份——前 7 份每份 1 个裸 #（末尾 #sN 锚点）+ "
          "7 个 %23，含顶栏 div 与 7 个步骤 div；第 8 份销毁页无 #、"
          "含“等按键后退出”与销毁失败行原文")
    return 0


def touch_subscription_issues(src, cls):
    # 返回问题表（空表 = 通过）。D-INT-119：(b) 分发语义是“只订阅的
    # 事件型透传”——点按要 DOWN+UP 都到 View 树才完成 onClick；只订
    # 阅触摸按下、缺触摸移动/抬起时，UP 在 native 即返 0 跳过 super，
    # 缎带按下态粘住、面板永不出（2026-12-09 真机：bridge/taskgroup
    # 两演示 DOWN super=1 pressed=1、UP super=0 + no handler for
    # event 9）。断言三订阅齐全：事件声明行须各出现一次。
    issues = []
    for ev in ("触摸按下", "触摸移动", "触摸抬起"):
        pat = re.compile(rf"^\s*事件\s+{cls}:{ev}\(", re.M)
        n = len(pat.findall(src))
        if n != 1:
            issues.append(f"{cls} 缺 {ev} 事件声明（应恰 1 行，实得 {n} 行）")
    return issues


def check_touch_subscriptions_dint119():
    # D-INT-119：bridge-demo 与 taskgroup-demo 的 R7 三订阅检查（纯
    # 源码检查，不构建）。D-INT-119 补修扩展到其余 9 个演示：coro、
    # d75、notify、ttsstop 四演示原只有触摸按下，code-a、greeting、
    # overlay、permission、tts 五演示原无触摸订阅。断言 11 个演示
    # 均同时订阅触摸按下 + 触摸移动 + 触摸抬起；修前形态（缺抬起/
    # 移动声明、无订阅）须被同一检查报出（负面对照）。webview-demo
    # 不在本检查内——其三订阅在 S4-CF-5 (a) 已订正，由 V-D118-3 另验。
    print("=== 触摸三订阅检查（D-INT-119）===")
    demos = ((BRIDGE_DEMO, "桥接演示"), (TASKGROUP_DEMO, "任务组演示"),
             (CORO_DEMO, "协程演示"), (D75_DEMO, "D75演示"),
             (NOTIFY_DEMO, "通知演示"), (TTSSTOP_DEMO, "语音停止演示"),
             (CODE_A_DEMO, "代码演示"), (GREETING, "主窗口"),
             (OVERLAY_DEMO, "悬浮演示"), (PERMISSION_DEMO, "权限演示"),
             (TTS_DEMO, "语音演示"))
    for demo, cls in demos:
        main_t = os.path.join(demo, "src", "main.t")
        try:
            src = open(main_t, encoding="utf-8").read()
        except Exception as e:
            return fail(f"{cls} main.t 读失败：{e}")
        issues = touch_subscription_issues(src, cls)
        if issues:
            return fail(f"{cls} 触摸订阅检查未通过：\n" + "\n".join(issues))
    # 负面对照 1：把桥演示的触摸抬起声明行改成注释（即修前形态），
    # 同一检查必须报出缺抬起——证明该检查真实敏感；随后丢弃副本。
    src = open(os.path.join(BRIDGE_DEMO, "src", "main.t"),
               encoding="utf-8").read()
    bad = src.replace("事件 桥接演示:触摸抬起(", "// 事件 桥接演示:触摸抬起(", 1)
    neg = touch_subscription_issues(bad, "桥接演示")
    if not any("触摸抬起" in s for s in neg):
        return fail("负面对照未触发：修前形态（缺触摸抬起）未被触摸订阅"
                    "检查报出，D-INT-119 检查不敏感")
    print(f"负面对照 1：修前形态命中 {neg}（预期命中，检查敏感）")
    # 负面对照 2：无订阅形态（code-a/greeting/overlay/permission/
    # tts 修前形态）——空源码须报三项全缺。
    neg2 = touch_subscription_issues("", "主窗口")
    if len(neg2) != 3:
        return fail("负面对照 2 未触发：无订阅形态应报三项全缺，"
                    f"实得 {neg2}")
    print(f"负面对照 2：无订阅形态命中 {neg2}（预期命中，检查敏感）")
    print("触摸三订阅：11 个演示均同时订阅触摸按下 + 触摸移动 "
          "+ 触摸抬起（各恰 1 行事件声明）")
    return 0


def bridge_top_bar_issues(src):
    # 返回问题表（空表 = 通过）。D-INT-108：桥演示步骤页蓝条被系统
    # 标题栏盖住致无字——创建完毕 须有 webview-demo D-INT-94 同款
    # insets 监听（statusBars + captionBar → setTranslationY →
    # requestApplyInsets），顶移须存 #顶移 字段；触摸按下 的顶栏命
    # 中区须含顶移下界（MotionEvent y 是窗口坐标，不随下移变，旧式
    # y < 屏高 16% 在修后会错位）。监听挂在 创建完毕 而不在 准备界面
    # 的 onCreate 里（TD-F-511 不许生命周期体内带值返回）。
    issues = []
    for needle in ("statusBars()", "captionBar()",
                   "setTranslationY", "requestApplyInsets",
                   "setOnApplyWindowInsetsListener",
                   "OnApplyWindowInsetsListener"):
        if needle not in src:
            issues.append(f"创建完毕 缺 insets 监听要素：{needle}")
    if "#顶移 = " not in src and "#顶移=" not in src:
        issues.append("监听 未把 insets top 存入 #顶移 字段")
    # 位置断言：监听不得在 准备界面 的 onCreate 里（TD-F-511 不许
    # 生命周期体内带值返回，监听的 return insets; 放那里会报
    # TD-F-511）；应在 创建完毕。
    prep_start = src.find("方法 准备界面()")
    if prep_start != -1:
        prep_end = src.find("结束 方法", prep_start)
        prep_block = src[prep_start:prep_end] if prep_end != -1 else ""
        if "OnApplyWindowInsetsListener" in prep_block:
            issues.append("监听不得放在 准备界面 的 onCreate 里（TD-F-511）")
    if "变量 顶移" not in src:
        issues.append("桥演示缺 顶移 字段声明")
    if "y >= 本对象.顶移" not in src:
        issues.append("触摸按下 顶栏命中区缺下界 y >= 顶移")
    if "本对象.顶移 + 本对象.屏高 * 16 / 100" not in src:
        issues.append("触摸按下 顶栏命中区上界未加顶移")
    return issues


def check_bridge_top_bar_insets():
    # D-INT-108：桥演示步骤页蓝条 insets 下移 + 顶栏命中区检查
    # （纯源码检查，不构建）。修前形态（无监听、旧式命中区）须被
    # 同一检查报出（负面对照）。
    print("=== 桥演示步骤页蓝条 insets 下移检查（D-INT-108）===")
    main_t = os.path.join(BRIDGE_DEMO, "src", "main.t")
    try:
        src = open(main_t, encoding="utf-8").read()
    except Exception as e:
        return fail(f"桥演示 main.t 读失败：{e}")
    issues = bridge_top_bar_issues(src)
    if issues:
        return fail("桥演示蓝条 insets 检查未通过：\n" + "\n".join(issues))
    # 负面对照：修前形态——删监听要素与顶移存取、命中区退回旧式
    # y < 屏高 16%——同一检查必须报出（证明该检查真实敏感）。
    bad = src
    for needle in ("statusBars()", "captionBar()", "setTranslationY",
                   "requestApplyInsets", "setOnApplyWindowInsetsListener",
                   "OnApplyWindowInsetsListener", "#顶移 = t;",
                   "变量 顶移", "y >= 本对象.顶移",
                   "本对象.顶移 + 本对象.屏高 * 16 / 100"):
        bad = bad.replace(needle, "REMOVED-D-INT-108")
    neg = bridge_top_bar_issues(bad)
    if len(neg) < 5:
        return fail("负面对照未触发：修前形态（无监听、旧式命中区）未被"
                    f"蓝条检查报出，仅 {len(neg)} 项：{neg}")
    print(f"负面对照：修前形态命中 {len(neg)} 项（预期命中，检查敏感）")
    print("桥演示蓝条：创建完毕 含 insets 监听 + #顶移，触摸按下 "
          "命中区为 顶移 <= y < 顶移 + 屏高 16%")
    return 0


def find_dexdump():
    # 与 find_android_jar 同序：TIECC_DEXDUMP → 内置回退
    # $HOME/workspace/aster-tiecode-plugin/tools/android-14/dexdump
    # → PATH。缺失时调用方按 BLOCKED 处理（不判 FAIL）。
    env = os.environ.get("TIECC_DEXDUMP", "")
    if env and os.path.isfile(env):
        return env
    fallback = os.path.join(os.environ.get("HOME", ""),
                            "workspace", "aster-tiecode-plugin", "tools",
                            "android-14", "dexdump")
    if os.path.isfile(fallback):
        return fallback
    import shutil
    return shutil.which("dexdump") or ""


def find_nm():
    import shutil
    return (shutil.which("nm") or shutil.which("llvm-nm-18") or
            shutil.which("llvm-nm") or "")


def d75_activity_block(dexdump_text):
    # 返回 TieDirectActivity 类的 dexdump 文本块（接口/字段/方法均
    # 在块内）。须按类取块、不可全表搜：演示里另有匿名 Runnable 类
    # （其接口也是 Ljava/lang/Runnable;）与 View.post(Runnable)
    # 引用，全表搜 "Runnable" 会串味。
    m = re.search(r"Class descriptor\s+: '(L[^']*/TieDirectActivity;)'",
                  dexdump_text)
    if not m:
        return None
    start = m.start()
    nxt = dexdump_text.find("\nClass #", start + 10)
    return dexdump_text[start:nxt if nxt != -1 else len(dexdump_text)]


def dex_method_section(block, name):
    # 返回 dexdump -d 块内名为 name 的方法的节（从其 name 行起到
    # 下一个 name 行止；无此方法返回 None）。节内含反汇编，可断言
    # invoke-super / takeSurface 等指令的有无（S4-CF-N2 (a) 用）。
    starts = [m.start() for m in re.finditer(r"name\s+: '([^']+)'",
                                             block)]
    names = re.findall(r"name\s+: '([^']+)'", block)
    for i, n in enumerate(names):
        if n != name:
            continue
        end = starts[i + 1] if i + 1 < len(starts) else len(block)
        return block[starts[i]:end]
    return None


def d75_wiring_issues(block, mode):
    # 返回问题表（空表 = 通过）。mode：debug（Activity 调试版：
    # 接线 + debug 标识两接口共存）、release（Activity 正式版：
    # 接线在、debug 标识不在）、native（NativeActivity 载体：
    # 接线四项全不在）。方法/字段按 (名, 类型, access) 三元组认，
    # 不只认名字——nativeOnUiResume 须是 0x0109（PUBLIC STATIC
    # NATIVE），run 须是 0x0001（PUBLIC），字段须是 private
    # Handler。
    if block is None:
        return ["DEX 里找不到 TieDirectActivity 类"]
    issues = []
    m = re.search(r"Superclass\s+: '([^']+)'", block)
    if mode == "native":
        if m and m.group(1) != "Landroid/app/NativeActivity;":
            issues.append(f"NativeActivity 载体父类应为 NativeActivity，"
                          f"实为 {m.group(1)}")
    else:
        if m and m.group(1) != "Landroid/app/Activity;":
            issues.append(f"Activity 载体父类应为 Activity，实为 "
                          f"{m.group(1)}")
    ifaces = re.findall(r": '(L[^']+;)'", block[
        block.find("  Interfaces"):block.find("  Static fields")]
        if "  Interfaces" in block else "")
    triples = re.findall(
        r"name\s+: '([^']+)'\n\s+type\s+: '([^']+)'\n\s+access\s+: "
        r"(0x[0-9a-f]+)", block)
    methods = {(n, t, a) for (n, t, a) in triples}
    names = {n for (n, _t, _a) in triples}
    if mode == "native":
        if "Ljava/lang/Runnable;" in ifaces:
            issues.append("NativeActivity 载体不应实现 Runnable")
        for triple in (("__td_ui_handler", "Landroid/os/Handler;",
                        "0x0002"),
                       ("run", "()V", "0x0001"),
                       ("nativeOnUiResume", "()V", "0x0109")):
            if triple in methods:
                issues.append(f"NativeActivity 载体不应有 {triple[0]}")
        return issues
    if "Ljava/lang/Runnable;" not in ifaces:
        issues.append("Activity 载体未实现 java/lang/Runnable")
    if ("__td_ui_handler", "Landroid/os/Handler;", "0x0002") not in methods:
        issues.append("Activity 载体缺 private __td_ui_handler "
                      "(Landroid/os/Handler;)")
    if ("run", "()V", "0x0001") not in methods:
        issues.append("Activity 载体缺 public run()V")
    if ("nativeOnUiResume", "()V", "0x0109") not in methods:
        issues.append("Activity 载体缺 nativeOnUiResume()V (0x0109)")
    if mode == "debug":
        if "Landroid/view/View$OnClickListener;" not in ifaces:
            issues.append("debug 版载体缺 OnClickListener 接口")
        if "Landroid/view/Choreographer$FrameCallback;" not in ifaces:
            issues.append("debug 版载体缺 FrameCallback 接口")
        # S4-DBG：统一 SurfaceView 缎带——载体类实现
        # SurfaceHolder$Callback，setup 方法取代 addDebugBadge，
        # 另有三个 surface 回调方法。
        if "Landroid/view/SurfaceHolder$Callback;" not in ifaces:
            issues.append("debug 版载体缺 SurfaceHolder$Callback 接口")
        for name in ("onClick", "doFrame", "setupDebugSurface",
                     "surfaceCreated", "surfaceChanged",
                     "surfaceDestroyed"):
            if name not in names:
                issues.append(f"debug 版载体缺 {name} 方法")
    elif mode == "release":
        if len(ifaces) != 1:
            issues.append(f"正式版载体接口应只有 Runnable，实为 {ifaces}")
        for name in ("onClick", "doFrame", "setupDebugSurface",
                     "surfaceCreated", "surfaceChanged",
                     "surfaceDestroyed", "addDebugBadge",
                     "dismissDebugDialogs"):
            if name in names:
                issues.append(f"正式版载体不应有 {name} 方法")
    return issues


def check_d75_ui_resume_wiring(work):
    # D-75 H4（设计 §9 的 5–7 项）：DEX 接线须用真实 dexdump -d
    # 核对，不只信主机自验（校验器与 emitter 不共用同一张表）。
    # 断言：(5) Activity 载体 DEX 含 Runnable/run/nativeOnUiResume/
    # __td_ui_handler，NativeActivity 载体 DEX 四项全无（反向断言）；
    # (6) 正式版亦含接线、debug 版帧回调与 run() 共存；
    # (7) nativeOnUiResume 在 .so 的 Java_* 导出里存在（nm -D），
    # NativeActivity 的 .so 里不存在（activity_only）。
    # 另有 verify-apk（check_webview_demo / check_bridge_demo 已跑，
    # PKG-448 亦核对 DEX native 有 JNI 导出）。负面对照两处：
    # 同一检查在 NativeActivity 块上须报缺失、在涂改后的 Activity
    # 块上须报缺失——证明检查真实敏感。
    print("=== D-75 H4 唤醒接线 DEX 核对（dexdump + nm）===")
    dexdump = find_dexdump()
    if not dexdump:
        print("E2E BLOCKED：找不到 dexdump（TIECC_DEXDUMP / 内置回退 / "
              "PATH 均无），D-75 接线核对未执行。")
        return 2
    nm = find_nm()
    if not nm:
        print("E2E BLOCKED：找不到 nm（PATH 无 nm/llvm-nm），D-75 的 "
              ".so 导出核对未执行。")
        return 2
    webview_apk = os.path.join(work, "webview-out", "网页演示.apk")
    perm_apk = os.path.join(work, "permission-out", "权限演示.apk")
    for apk in (webview_apk, perm_apk):
        if not os.path.isfile(apk):
            return fail(f"D-75 核对缺 APK：{apk}（须先跑 webview-demo / "
                        f"bridge-demo 构建）")
    try:
        wdex = zipfile.ZipFile(webview_apk).read("classes.dex")
        pdex = zipfile.ZipFile(perm_apk).read("classes.dex")
        wso_name = [n for n in zipfile.ZipFile(webview_apk).namelist()
                    if n.startswith("lib/arm64-v8a/") and n.endswith(".so")]
        pso_name = [n for n in zipfile.ZipFile(perm_apk).namelist()
                    if n.startswith("lib/arm64-v8a/") and n.endswith(".so")]
    except Exception as e:
        return fail(f"D-75 核对 APK 读失败：{e}")
    if not wso_name or not pso_name:
        return fail(f"D-75 核对 APK 缺 .so：{wso_name} / {pso_name}")
    tmp = os.path.join(work, "d75-dex")
    os.makedirs(tmp, exist_ok=True)
    with open(os.path.join(tmp, "webview.dex"), "wb") as f:
        f.write(wdex)
    with open(os.path.join(tmp, "perm.dex"), "wb") as f:
        f.write(pdex)
    with open(os.path.join(tmp, "webview.so"), "wb") as f:
        f.write(zipfile.ZipFile(webview_apk).read(wso_name[0]))
    with open(os.path.join(tmp, "perm.so"), "wb") as f:
        f.write(zipfile.ZipFile(perm_apk).read(pso_name[0]))
    p = subprocess.run([dexdump, "-d", os.path.join(tmp, "webview.dex")],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120)
    if p.returncode != 0:
        return fail(f"D-75 dexdump webview DEX 退出码 {p.returncode}："
                    f"{p.stderr[:500]}")
    wdump = p.stdout
    p = subprocess.run([dexdump, "-d", os.path.join(tmp, "perm.dex")],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120)
    if p.returncode != 0:
        return fail(f"D-75 dexdump permission DEX 退出码 {p.returncode}："
                    f"{p.stderr[:500]}")
    pdump = p.stdout
    wblock = d75_activity_block(wdump)
    pblock = d75_activity_block(pdump)
    issues = d75_wiring_issues(wblock, "debug")
    if issues:
        return fail("D-75 Activity 调试版 DEX 接线未通过：\n" +
                    "\n".join(issues))
    issues = d75_wiring_issues(pblock, "native")
    if issues:
        return fail("D-75 NativeActivity DEX 反向断言未通过：\n" +
                    "\n".join(issues))
    # 负面对照 1：同一检查在 NativeActivity 块上须报缺失（四项全无
    # 时 debug 模式的检查必须报出）——证明该检查对“无接线”敏感。
    neg = d75_wiring_issues(pblock, "debug")
    if len(neg) < 4:
        return fail("负面对照未触发：NativeActivity 块上 debug 模式检查"
                    f"只报 {len(neg)} 项：{neg}")
    print(f"负面对照 1：NativeActivity 块上 debug 检查报 {len(neg)} 项"
          f"（预期命中，检查敏感）")
    # 负面对照 2：涂改 Activity 块（四标识各改一字）后同一检查须
    # 报缺失——证明该检查对“标识被改”敏感，不是只认类名。
    bad = wblock
    for old, new in (("Ljava/lang/Runnable;", "Ljava/lang/Object;"),
                     ("__td_ui_handler", "__td_ui_handlerX"),
                     ("'run'", "'runX'"),
                     ("nativeOnUiResume", "nativeOnUiResumeX")):
        bad = bad.replace(old, new)
    neg = d75_wiring_issues(bad, "debug")
    if len(neg) < 4:
        return fail("负面对照未触发：涂改后的 Activity 块上 debug 检查"
                    f"只报 {len(neg)} 项：{neg}")
    print(f"负面对照 2：涂改后的 Activity 块上报 {len(neg)} 项（预期命"
          f"中，检查敏感）")
    # (7) .so 导出核对（D-73 同款）：Activity 的 .so 须导出
    # Java_*_TieDirectActivity_nativeOnUiResume；NativeActivity 的
    # .so 不得导出（activity_only）。
    for so_path, want, label in (
            (os.path.join(tmp, "webview.so"), True, "webview"),
            (os.path.join(tmp, "perm.so"), False, "permission")):
        p = subprocess.run([nm, "-D", so_path],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           text=True, timeout=60)
        if p.returncode != 0:
            return fail(f"D-75 nm -D {label} .so 退出码 {p.returncode}："
                        f"{p.stderr[:300]}")
        found = any("TieDirectActivity_nativeOnUiResume" in line
                    for line in p.stdout.splitlines())
        if want and not found:
            return fail("D-75 .so 缺导出：webview .so 里找不到 "
                        "Java_*_TieDirectActivity_nativeOnUiResume")
        if not want and found:
            return fail("D-75 .so 多导出：permission（NativeActivity）"
                        ".so 不应导出 nativeOnUiResume（activity_only）")
    print("D-75 .so 导出：webview .so 含 "
          "Java_*_TieDirectActivity_nativeOnUiResume，permission .so "
          "无（activity_only）")
    # (6) 正式版：webview-demo --release（用仓内 debug keystore 签，
    # 只作测试）出正式版 DEX：接线在、debug 标识不在。
    jar = find_android_jar()
    if not jar:
        print("E2E BLOCKED：找不到平台 android.jar，D-75 正式版核对"
              "未执行。")
        return 2
    ks = os.path.join(REPO, "examples", "webview-demo", ".tie",
                      "debug.keystore")
    if not os.path.isfile(ks):
        print("E2E BLOCKED：找不到 webview-demo 的 debug keystore，D-75 "
              "正式版核对未执行。")
        return 2
    rel_out = os.path.join(work, "webview-release-out")
    p = subprocess.run(
        [TIECC, "build-apk", "--project", WEBVIEW_DEMO, "--out", rel_out,
         "--android-jar", jar, "--carrier", "activity", "--release",
         "--keystore", ks, "--key-alias", "tiekey1"],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        timeout=300)
    print("--- D-75 webview-demo --release build-apk stdout ---")
    print(p.stdout, end="")
    print("--- D-75 webview-demo --release build-apk stderr ---")
    print(p.stderr, end="")
    if p.returncode != 0:
        return fail(f"D-75 正式版 build-apk 退出码 {p.returncode}")
    rel_apk = os.path.join(rel_out, "网页演示.apk")
    if not os.path.isfile(rel_apk):
        return fail(f"D-75 正式版 APK 不存在：{rel_apk}")
    p = subprocess.run([TIECC, "verify-apk", rel_apk],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120)
    print("--- D-75 正式版 verify-apk ---")
    print(p.stdout, end="")
    if p.returncode != 0:
        return fail(f"D-75 正式版 verify-apk 退出码 {p.returncode}")
    try:
        rdex = zipfile.ZipFile(rel_apk).read("classes.dex")
    except Exception as e:
        return fail(f"D-75 正式版 APK 读失败：{e}")
    with open(os.path.join(tmp, "release.dex"), "wb") as f:
        f.write(rdex)
    p = subprocess.run([dexdump, "-d", os.path.join(tmp, "release.dex")],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120)
    if p.returncode != 0:
        return fail(f"D-75 dexdump 正式版 DEX 退出码 {p.returncode}："
                    f"{p.stderr[:500]}")
    rblock = d75_activity_block(p.stdout)
    issues = d75_wiring_issues(rblock, "release")
    if issues:
        return fail("D-75 Activity 正式版 DEX 接线未通过：\n" +
                    "\n".join(issues))
    print("D-75 DEX：Activity 调试版含 Runnable/run/nativeOnUiResume/"
          "__td_ui_handler（与 onClick/doFrame 共存），正式版亦含接线"
          "且无 debug 标识，NativeActivity 版四项全无；.so 导出核对"
          "通过；正式版 verify-apk PASS")
    return 0


def taskgroup_demo_issues(src):
    # 返回问题表（空表 = 通过）。任务组真机验证演示（V-G1–V-G4）：
    # 源码半钉五件事——(a) 组 API 四件齐全（创建/启动/全部完成/
    # 取消全部），缺一件即演示不覆盖该语义；(b) V-G3 的广播接收器
    # 注册齐全（组员等永不发送的广播，缺注册则广播等待形态不成立）；
    # (c) setWebViewClient 挂接在 创建完毕（D-INT-109 同款：缺它则
    # onPageFinished 永不到达、等网页加载的组员永挂起）；(d) 步骤页
    # 4 步齐全（id=s1..s4）；(e) 两条复查行齐全（V-G2 错误码 42 /
    # V-G3 已取消），缺它则失败/取消的证据无处可读（等待者方法剩余
    # 代码不跑）。
    issues = []
    for marker in ("创建 任务组()", ".启动(", "全部完成()", "取消全部()",
                   "注册广播接收器(\"com.example.taskgroup.PING\")"):
        if marker not in src:
            issues.append(f"taskgroup-demo 缺组 API 或广播注册：{marker}")
    call = ("wv.setWebViewClient(new "
            "com.example.taskgroupdemo.TieDirectWebViewClient());")
    if call not in src:
        issues.append("taskgroup-demo 缺 setWebViewClient 挂接：创建完毕 "
                      "里须有 wv.setWebViewClient(new "
                      "com.example.taskgroupdemo.TieDirectWebViewClient());")
    else:
        start = src.find("事件 任务组演示:创建完毕()")
        end = src.find("结束 事件", start) if start != -1 else -1
        block = src[start:end] if start != -1 and end != -1 else ""
        if call not in block:
            issues.append("setWebViewClient 调用不在 创建完毕 里"
                          "（须照 d75-demo 挂在 创建完毕）")
    for step in ("id=s1", "id=s2", "id=s3", "id=s4"):
        if step not in src:
            issues.append(f"taskgroup-demo 步骤页缺第 {step[-1]} 步")
    for line in ("组等待者失败 错误码 42 信息正确", "组等待者已取消"):
        if line not in src:
            issues.append(f"taskgroup-demo 缺复查行：{line}")
    return issues


def check_taskgroup_demo(work):
    # 任务组演示检查：源码半（组 API + 挂接 + 步骤页 + 复查行）与
    # DEX 半（现打 taskgroup-demo 包，dexdump 实核类定义与
    # setWebViewClient 调用恰 1 处，D-INT-109 同款）与 .so 半
    # （组运行时三入口字符串在 .so 里——冒烟检查，不是语义证明；
    # 语义由真机 V-G1–V-G4 验）。
    print("=== taskgroup-demo 任务组演示检查（V-G1–V-G4）===")
    main_t = os.path.join(TASKGROUP_DEMO, "src", "main.t")
    try:
        src = open(main_t, encoding="utf-8").read()
    except Exception as e:
        return fail(f"taskgroup-demo main.t 读失败：{e}")
    issues = taskgroup_demo_issues(src)
    if issues:
        return fail("taskgroup-demo 检查未通过：\n" + "\n".join(issues))
    # 负面对照一：删挂接调用（即 D-INT-109 修前形态），同一检查必须报出。
    bad = src.replace(
        "wv.setWebViewClient(new "
        "com.example.taskgroupdemo.TieDirectWebViewClient());",
        "REMOVED-D-INT-109")
    neg = taskgroup_demo_issues(bad)
    if not neg:
        return fail("负面对照未触发：修前形态（无 setWebViewClient 调用）"
                    "未被 taskgroup-demo 检查报出")
    print(f"负面对照一：修前形态命中 {len(neg)} 项（预期命中，检查敏感）")
    # 负面对照二：删组 API 调用（缺 取消全部），同一检查必须报出。
    bad2 = src.replace("取消全部()", "REMOVED-GROUP-API")
    neg2 = taskgroup_demo_issues(bad2)
    if not neg2:
        return fail("负面对照未触发：缺组 API 形态（无 取消全部 调用）"
                    "未被 taskgroup-demo 检查报出")
    print(f"负面对照二：缺组 API 形态命中 {len(neg2)} 项（预期命中）")
    jar = find_android_jar()
    if not jar:
        print("E2E BLOCKED：找不到平台 android.jar，taskgroup-demo 未执行。")
        return 2
    dexdump = find_dexdump()
    if not dexdump:
        print("E2E BLOCKED：找不到 dexdump，taskgroup-demo DEX 核对未执行。")
        return 2
    out_dir = os.path.join(work, "taskgroup-out")
    env = dict(os.environ)
    env.setdefault("TIECC_STDLIB", os.path.join(REPO, "stdlib"))
    env.setdefault("TIEDIRECT_RUNTIME_C",
                  os.path.join(REPO, "src", "runtime", "td_runtime.c"))
    p = subprocess.run(
        [TIECC, "build-apk", "--project", TASKGROUP_DEMO, "--out", out_dir,
         "--android-jar", jar, "--carrier", "activity"],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        timeout=300, env=env)
    print("--- taskgroup-demo build-apk stdout ---")
    print(p.stdout, end="")
    print("--- taskgroup-demo build-apk stderr ---")
    print(p.stderr, end="")
    if p.returncode != 0:
        return fail(f"taskgroup-demo build-apk 退出码 {p.returncode}")
    apk = os.path.join(out_dir, "任务组演示.apk")
    if not os.path.isfile(apk):
        return fail(f"taskgroup-demo APK 不存在：{apk}")
    size = os.path.getsize(apk)
    sha = hashlib.sha256(open(apk, "rb").read()).hexdigest()
    print(f"taskgroup-demo APK：{apk}（{size} 字节，SHA-256 {sha}）")
    try:
        dex = zipfile.ZipFile(apk).read("classes.dex")
        so = zipfile.ZipFile(apk).read("lib/arm64-v8a/libtaskgroupdemo.so")
    except Exception as e:
        return fail(f"taskgroup-demo APK 读 classes.dex/.so 失败：{e}")
    for sym in (b"td_task_group_start", b"td_task_group_all_done",
                b"td_task_group_cancel_all"):
        if sym not in so:
            return fail(f"taskgroup-demo .so 里找不到组运行时入口：{sym!r}")
    print("taskgroup-demo .so：组运行时三入口齐全")
    tmp = os.path.join(work, "taskgroup-dex")
    os.makedirs(tmp, exist_ok=True)
    with open(os.path.join(tmp, "classes.dex"), "wb") as f:
        f.write(dex)
    p = subprocess.run([dexdump, "-d", os.path.join(tmp, "classes.dex")],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120)
    if p.returncode != 0:
        return fail(f"taskgroup-demo dexdump 退出码 {p.returncode}："
                    f"{p.stderr[:500]}")
    dump = p.stdout
    if ("Class descriptor  : "
            "'Lcom/example/taskgroupdemo/TieDirectWebViewClient;'") not in dump:
        return fail("taskgroup-demo DEX 里找不到 TieDirectWebViewClient 类定义")
    n_calls = dump.count("WebView;.setWebViewClient")
    if n_calls != 1:
        return fail("taskgroup-demo DEX 里 WebView.setWebViewClient 调用应恰为 "
                    f"1 处，实为 {n_calls} 处")
    print("taskgroup-demo DEX：含 TieDirectWebViewClient 类定义，"
          "WebView.setWebViewClient 调用恰 1 处")
    # D-INT-110：载体字段 当前组 的类型须为 J（原生对象指针句柄）。
    # 修前形态为悬空的 L结绳/安卓/任务组;（任务组是纯原生类，DEX 里
    # 无 class_def），运行时 GetFieldID 查不到、V-G3 启动点按
    # SIGABRT。负面对照是旧包 a95fdb2b 的 DEX：字段类型确为
    # L结绳/安卓/任务组;（已实核），以下两断言在该 DEX 上均失败。
    idx = dump.find("name          : '当前组'")
    if idx == -1:
        return fail("taskgroup-demo DEX 里找不到载体字段 当前组")
    seg = dump[idx:idx + 300]
    if "type          : 'J'" not in seg:
        return fail("taskgroup-demo DEX 里载体字段 当前组 的类型应为 J")
    if "L结绳/安卓/任务组;" in dump:
        return fail("taskgroup-demo DEX 里仍有悬空的 L结绳/安卓/任务组; 引用")
    print("taskgroup-demo DEX：载体字段 当前组 类型为 J，"
          "无悬空任务组引用")
    return 0


def d75_webview_client_issues(src):
    # 返回问题表（空表 = 通过）。D-INT-109：d75-demo 漏了
    # setWebViewClient，WebView 默认 client 是空操作，onPageFinished
    # 永不到达 native 侧，桥的 下一次网页加载完毕 永不完成、池任务体
    # 永挂起、V-D75-2 卡在“池加载”。类本身后端恒发射（修前包的 DEX
    # 里已有该类、native 也已注册），缺的只是挂接这一行——故断言钉
    # 的是源码里的挂接调用，不只认 DEX 里有类。位置：照 bridge-demo
    # 挂在 创建完毕；准备界面 的 onCreate 里亦可（setWebViewClient
    # 是 void 调用，无带值 return，不触 TD-F-511）。
    call = ("wv.setWebViewClient(new "
            "com.example.d75demo.TieDirectWebViewClient());")
    if call not in src:
        return ["d75-demo 缺 setWebViewClient 挂接：准备界面 或 创建完毕"
                " 里须有 wv.setWebViewClient(new "
                "com.example.d75demo.TieDirectWebViewClient());"]
    issues = []
    for label, start_pat, end_pat in (
            ("创建完毕", "事件 D75演示:创建完毕()", "结束 事件"),
            ("准备界面", "方法 准备界面()", "结束 方法")):
        start = src.find(start_pat)
        if start == -1:
            continue
        end = src.find(end_pat, start)
        block = src[start:end] if end != -1 else src[start:]
        if call in block:
            return issues
    return ["setWebViewClient 调用不在 准备界面 或 创建完毕 里"
            "（须照 bridge-demo 挂在 创建完毕）"]


def check_d75_webview_client(work):
    # D-INT-109：d75-demo WebViewClient 挂接检查。
    # 源码半：main.t 里 准备界面 或 创建完毕 须有 setWebViewClient
    # 挂接调用；修前形态（无调用）须被同一检查报出（负面对照）。
    # DEX 半：现打 d75-demo 包（--carrier activity），dexdump 实核
    # classes.dex 含 TieDirectWebViewClient 类定义，且含且仅含 1 处
    # WebView.setWebViewClient 调用（源码调用 → 后端发射的 invoke；
    # 修前包 94109fd3 的 DEX 里该调用为 0 处，已实核，是 DEX 半的
    # 负面对照）。类定义本身不敏感（修前包里也有类），故不单独认类。
    print("=== d75-demo WebViewClient 挂接检查（D-INT-109）===")
    main_t = os.path.join(D75_DEMO, "src", "main.t")
    try:
        src = open(main_t, encoding="utf-8").read()
    except Exception as e:
        return fail(f"d75-demo main.t 读失败：{e}")
    issues = d75_webview_client_issues(src)
    if issues:
        return fail("d75-demo WebViewClient 检查未通过：\n" + "\n".join(issues))
    # 负面对照：删挂接调用（即修前形态），同一检查必须报出。
    bad = src.replace(
        "wv.setWebViewClient(new "
        "com.example.d75demo.TieDirectWebViewClient());",
        "REMOVED-D-INT-109")
    neg = d75_webview_client_issues(bad)
    if not neg:
        return fail("负面对照未触发：修前形态（无 setWebViewClient 调用）"
                    "未被 WebViewClient 检查报出")
    print(f"负面对照：修前形态命中 {len(neg)} 项（预期命中，检查敏感）")
    # DEX 半：现打 d75-demo 包，dexdump 实核。
    jar = find_android_jar()
    if not jar:
        print("E2E BLOCKED：找不到平台 android.jar，d75-demo 未执行。")
        return 2
    dexdump = find_dexdump()
    if not dexdump:
        print("E2E BLOCKED：找不到 dexdump，d75-demo DEX 核对未执行。")
        return 2
    out_dir = os.path.join(work, "d75-out")
    env = dict(os.environ)
    env.setdefault("TIECC_STDLIB", os.path.join(REPO, "stdlib"))
    env.setdefault("TIEDIRECT_RUNTIME_C",
                  os.path.join(REPO, "src", "runtime", "td_runtime.c"))
    p = subprocess.run(
        [TIECC, "build-apk", "--project", D75_DEMO, "--out", out_dir,
         "--android-jar", jar, "--carrier", "activity"],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        timeout=300, env=env)
    print("--- d75-demo build-apk stdout ---")
    print(p.stdout, end="")
    print("--- d75-demo build-apk stderr ---")
    print(p.stderr, end="")
    if p.returncode != 0:
        return fail(f"d75-demo build-apk 退出码 {p.returncode}")
    apk = os.path.join(out_dir, "D75演示.apk")
    if not os.path.isfile(apk):
        return fail(f"d75-demo APK 不存在：{apk}")
    size = os.path.getsize(apk)
    sha = hashlib.sha256(open(apk, "rb").read()).hexdigest()
    print(f"d75-demo APK：{apk}（{size} 字节，SHA-256 {sha}）")
    try:
        dex = zipfile.ZipFile(apk).read("classes.dex")
    except Exception as e:
        return fail(f"d75-demo APK 读 classes.dex 失败：{e}")
    tmp = os.path.join(work, "d75-dex")
    os.makedirs(tmp, exist_ok=True)
    with open(os.path.join(tmp, "classes.dex"), "wb") as f:
        f.write(dex)
    p = subprocess.run([dexdump, "-d", os.path.join(tmp, "classes.dex")],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120)
    if p.returncode != 0:
        return fail(f"d75-demo dexdump 退出码 {p.returncode}："
                    f"{p.stderr[:500]}")
    dump = p.stdout
    if ("Class descriptor  : "
            "'Lcom/example/d75demo/TieDirectWebViewClient;'") not in dump:
        return fail("d75-demo DEX 里找不到 TieDirectWebViewClient 类定义")
    n_calls = dump.count("WebView;.setWebViewClient")
    if n_calls != 1:
        return fail("d75-demo DEX 里 WebView.setWebViewClient 调用应恰为 "
                    f"1 处，实为 {n_calls} 处")
    print("d75-demo DEX：含 TieDirectWebViewClient 类定义，"
          "WebView.setWebViewClient 调用恰 1 处")
    return 0


def b1_data_url_issues(literals):
    # 返回问题表（空表 = 通过）。B1 两演示的步骤页 data: URL：3 份
    # （每步一份），每份只含一个裸 #（末尾锚点 #sN），文档部分的
    # 4 个 # 全写 %23（D-INT-107 同款；本页 CSS 只有 4 处 #：list
    # 选择器、ccc 边框、fff3cd 高亮底、f0ad4e 高亮边框），且文档含
    # 3 个步骤 div。
    issues = []
    if len(literals) != 3:
        issues.append(f"步骤页 data: URL 应为 3 份，实得 {len(literals)} 份")
        return issues
    for i, lit in enumerate(literals, 1):
        head, sep, frag = lit.rpartition("#")
        if not sep:
            issues.append(f"第 {i} 份无锚点 #s{i}")
            continue
        if "#" in head:
            issues.append(f"第 {i} 份文档部分含裸 #（应在首个 # 前截断）："
                          f"{head[-40:]}")
        if frag != f"s{i}":
            issues.append(f"第 {i} 份锚点应为 #s{i}，实为 #{frag}")
        if lit.count("%23") != 4:
            issues.append(f"第 {i} 份 %23 应为 4 个，实为 "
                          f"{lit.count('%23')} 个")
        if head.count("<div class=s id=s") != 3:
            issues.append(f"第 {i} 份文档部分步骤 div 应为 3 个，实为 "
                          f"{head.count('<div class=s id=s')} 个")
    return issues


def b1_demo_issues(name, class_name, pkg, src, api_markers, review_lines):
    # 返回问题表（空表 = 通过）。B1 演示源码半钉五件事——(a) 本批
    # API 调用齐全（通知：发送通知/请求权限/附加权限；停止：桥方法/
    # 朗读/取消/停止事件块），缺一件即演示不覆盖该语义；(b)
    # setWebViewClient 挂接在 创建完毕（D-INT-109 同款）；(c)
    # insets 监听在 创建完毕（D-INT-108 同款：statusBars +
    # captionBar → setTranslationY → requestApplyInsets，顶移存
    # #顶移 字段；监听放 onCreate 会报 TD-F-511）；(d) 步骤页 3 步
    # 齐全且 data: URL 转义正确（D-INT-107 同款）；(e) 复查行齐全。
    issues = []
    for marker in api_markers:
        if marker not in src:
            issues.append(f"{name} 缺本批 API 调用：{marker}")
    call = ("wv.setWebViewClient(new "
            f"{pkg}.TieDirectWebViewClient());")
    if call not in src:
        issues.append(f"{name} 缺 setWebViewClient 挂接：创建完毕 里须有 "
                      f"wv.setWebViewClient(new {pkg}."
                      "TieDirectWebViewClient());")
    else:
        start = src.find(f"事件 {class_name}:创建完毕()")
        end = src.find("结束 事件", start) if start != -1 else -1
        block = src[start:end] if start != -1 and end != -1 else ""
        if call not in block:
            issues.append("setWebViewClient 调用不在 创建完毕 里"
                          "（须照 d75-demo 挂在 创建完毕）")
    for needle in ("statusBars()", "captionBar()", "setTranslationY",
                   "requestApplyInsets", "setOnApplyWindowInsetsListener",
                   "OnApplyWindowInsetsListener"):
        if needle not in src:
            issues.append(f"{name} 创建完毕 缺 insets 监听要素：{needle}")
    if "#顶移 = t;" not in src:
        issues.append(f"{name} 监听未把 insets top 存入 #顶移 字段")
    if "变量 顶移" not in src:
        issues.append(f"{name} 缺 顶移 字段声明")
    prep_start = src.find("方法 准备界面()")
    if prep_start != -1:
        prep_end = src.find("结束 方法", prep_start)
        prep_block = src[prep_start:prep_end] if prep_end != -1 else ""
        if "OnApplyWindowInsetsListener" in prep_block:
            issues.append(f"{name} 监听不得放在 准备界面 的 onCreate 里"
                          "（TD-F-511）")
    for step in ("id=s1", "id=s2", "id=s3"):
        if step not in src:
            issues.append(f"{name} 步骤页缺第 {step[-1]} 步")
    lits = re.findall(
        r'wv\.loadUrl\("(data:text/html,<meta name=viewport.*?)"\);', src)
    for issue in b1_data_url_issues(lits):
        issues.append(f"{name} {issue}")
    for line in review_lines:
        if line not in src:
            issues.append(f"{name} 缺复查行：{line}")
    return issues


def check_b1_demos(work):
    # 第一批 B1-4 演示检查：notify-demo（V-N1–V-N3）与 ttsstop-demo
    # （V-T1–V-T3）。源码半（本批 API + setWebViewClient 挂接 +
    # insets 监听 + 步骤页 3 步与 data: URL 转义 + 复查行）与 DEX 半
    # （现打两演示包，dexdump 实核类定义与 setWebViewClient 调用恰
    # 1 处，D-INT-109 同款）；负面对照：源码半删挂接/删复查行/还原
    # %23 三形态须被同一检查报出，DEX 半以无挂接的临时副本实打实核
    # 0 处（证明 ==1 断言真实敏感，不只数源码行）。
    print("=== 第一批 B1-4 演示检查（notify-demo + ttsstop-demo）===")
    demos = (
        ("notify-demo", NOTIFY_DEMO, "通知演示",
         "com.example.notifydemo", "通知演示.apk",
         ("发送通知(", "请求权限(\"android.permission.POST_NOTIFICATIONS\")",
          "@附加权限(\"android.permission.POST_NOTIFICATIONS\")"),
         ("通知发送失败 错误码 -1", "通知权限已授予", "通知已发送")),
        ("ttsstop-demo", TTSSTOP_DEMO, "语音停止演示",
         "com.example.ttsstopdemo", "语音停止演示.apk",
         ("下一次语音朗读停止()", "语音.朗读(本对象.长文本)",
          ".取消()", "语音朗读停止(话语编号: 文本)"),
         ("语音朗读停止 ", "桥等到停止 ", "语音朗读完成 ",
          "长朗读任务失败 错误码 1", "已取消长朗读任务")),
    )
    for name, demo_dir, class_name, pkg, _apk, markers, lines in demos:
        main_t = os.path.join(demo_dir, "src", "main.t")
        try:
            src = open(main_t, encoding="utf-8").read()
        except Exception as e:
            return fail(f"{name} main.t 读失败：{e}")
        issues = b1_demo_issues(name, class_name, pkg, src, markers, lines)
        if issues:
            return fail(f"{name} 检查未通过：\n" + "\n".join(issues))
        print(f"{name} 源码半通过：本批 API + 挂接 + 监听 + 3 步页 + "
              "复查行齐全")
        # 负面对照一：删挂接调用（D-INT-109 修前形态）。
        call = (f"wv.setWebViewClient(new {pkg}.TieDirectWebViewClient());")
        bad = src.replace(call, "REMOVED-D-INT-109")
        neg = b1_demo_issues(name, class_name, pkg, bad, markers, lines)
        if not neg:
            return fail(f"负面对照未触发：{name} 修前形态（无 "
                        "setWebViewClient 调用）未被检查报出")
        print(f"{name} 负面对照一：修前形态命中 {len(neg)} 项（预期命中）")
        # 负面对照二：删一条复查行。
        bad2 = src.replace(lines[0], "REMOVED-REVIEW-LINE")
        neg2 = b1_demo_issues(name, class_name, pkg, bad2, markers, lines)
        if not neg2:
            return fail(f"负面对照未触发：{name} 缺复查行形态未被检查报出")
        print(f"{name} 负面对照二：缺复查行形态命中 {len(neg2)} 项"
              "（预期命中）")
        # 负面对照三：把第 1 份 data: URL 的 %23 还原成裸 #（D-INT-107
        # 修前形态）。
        lits = re.findall(
            r'wv\.loadUrl\("(data:text/html,<meta name=viewport.*?)"\);',
            src)
        bad_lits = list(lits)
        if bad_lits:
            bad_lits[0] = bad_lits[0].replace("%23", "#")
        neg3 = b1_data_url_issues(bad_lits)
        if not any("裸 #" in s for s in neg3):
            return fail(f"负面对照未触发：{name} 修前形态（裸 #）未被步骤页"
                        "检查报出")
        print(f"{name} 负面对照三：修前形态命中 {neg3}（预期命中）")
    jar = find_android_jar()
    if not jar:
        print("E2E BLOCKED：找不到平台 android.jar，B1 演示未执行。")
        return 2
    dexdump = find_dexdump()
    if not dexdump:
        print("E2E BLOCKED：找不到 dexdump，B1 演示 DEX 核对未执行。")
        return 2
    env = dict(os.environ)
    env.setdefault("TIECC_STDLIB", os.path.join(REPO, "stdlib"))
    env.setdefault("TIEDIRECT_RUNTIME_C",
                  os.path.join(REPO, "src", "runtime", "td_runtime.c"))
    for name, demo_dir, _class_name, pkg, apk_name, _m, _l in demos:
        out_dir = os.path.join(work, f"{name}-out")
        p = subprocess.run(
            [TIECC, "build-apk", "--project", demo_dir, "--out", out_dir,
             "--android-jar", jar, "--carrier", "activity"],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
            timeout=300, env=env)
        print(f"--- {name} build-apk stdout ---")
        print(p.stdout, end="")
        print(f"--- {name} build-apk stderr ---")
        print(p.stderr, end="")
        if p.returncode != 0:
            return fail(f"{name} build-apk 退出码 {p.returncode}")
        apk = os.path.join(out_dir, apk_name)
        if not os.path.isfile(apk):
            return fail(f"{name} APK 不存在：{apk}")
        size = os.path.getsize(apk)
        sha = hashlib.sha256(open(apk, "rb").read()).hexdigest()
        print(f"{name} APK：{apk}（{size} 字节，SHA-256 {sha}）")
        try:
            dex = zipfile.ZipFile(apk).read("classes.dex")
        except Exception as e:
            return fail(f"{name} APK 读 classes.dex 失败：{e}")
        tmp = os.path.join(work, f"{name}-dex")
        os.makedirs(tmp, exist_ok=True)
        with open(os.path.join(tmp, "classes.dex"), "wb") as f:
            f.write(dex)
        p = subprocess.run([dexdump, "-d", os.path.join(tmp, "classes.dex")],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           text=True, timeout=120)
        if p.returncode != 0:
            return fail(f"{name} dexdump 退出码 {p.returncode}："
                        f"{p.stderr[:500]}")
        dump = p.stdout
        if ("Class descriptor  : "
                f"'L{pkg.replace('.', '/')}/TieDirectWebViewClient;'") \
                not in dump:
            return fail(f"{name} DEX 里找不到 TieDirectWebViewClient 类定义")
        n_calls = dump.count("WebView;.setWebViewClient")
        if n_calls != 1:
            return fail(f"{name} DEX 里 WebView.setWebViewClient 调用应恰为 "
                        f"1 处，实为 {n_calls} 处")
        print(f"{name} DEX：含 TieDirectWebViewClient 类定义，"
              "WebView.setWebViewClient 调用恰 1 处")
    # DEX 负面对照：notify-demo 临时副本删挂接调用后实打一包，DEX 里
    # 该调用应为 0 处（==1 断言在其上须失败）——证明 DEX 半真实敏感，
    # 不只数源码行。副本在临时工作目录内，不动仓库内演示。
    neg_dir = os.path.join(work, "notify-demo-neg")
    shutil.copytree(NOTIFY_DEMO, neg_dir)
    neg_main = os.path.join(neg_dir, "src", "main.t")
    neg_src = open(neg_main, encoding="utf-8").read()
    # 删挂接调用须保持源码可编译：替换成 Java 注释行（不是裸标识符，
    # 裸 REMOVED-D-INT-109 会被 @code 侧解析、报 TD-F-301，包打不出
    # 来、负面对照无从核对），DEX 里该调用即为 0 处。
    neg_src = neg_src.replace(
        "wv.setWebViewClient(new "
        "com.example.notifydemo.TieDirectWebViewClient());",
        "// REMOVED-D-INT-109")
    with open(neg_main, "w", encoding="utf-8") as f:
        f.write(neg_src)
    out_dir = os.path.join(work, "notify-neg-out")
    p = subprocess.run(
        [TIECC, "build-apk", "--project", neg_dir, "--out", out_dir,
         "--android-jar", jar, "--carrier", "activity"],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        timeout=300, env=env)
    if p.returncode != 0:
        return fail(f"DEX 负面对照包 build-apk 退出码 {p.returncode}")
    apk = os.path.join(out_dir, "通知演示.apk")
    try:
        dex = zipfile.ZipFile(apk).read("classes.dex")
    except Exception as e:
        return fail(f"DEX 负面对照包读 classes.dex 失败：{e}")
    tmp = os.path.join(work, "notify-neg-dex")
    os.makedirs(tmp, exist_ok=True)
    with open(os.path.join(tmp, "classes.dex"), "wb") as f:
        f.write(dex)
    p = subprocess.run([dexdump, "-d", os.path.join(tmp, "classes.dex")],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, timeout=120)
    if p.returncode != 0:
        return fail(f"DEX 负面对照 dexdump 退出码 {p.returncode}："
                    f"{p.stderr[:500]}")
    n_calls = p.stdout.count("WebView;.setWebViewClient")
    if n_calls != 0:
        return fail("DEX 负面对照未触发：无挂接副本的 DEX 里 "
                    f"WebView.setWebViewClient 调用应为 0 处，实为 {n_calls} 处")
    print("DEX 负面对照：无挂接副本 DEX 里 setWebViewClient 调用为 0 处"
          "（==1 断言在其上失败，检查敏感）")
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
    rc = check_steps_page_data_urls()
    if rc != 0:
        return rc
    rc = check_touch_subscriptions_dint119()
    if rc != 0:
        return rc
    rc = check_bridge_top_bar_insets()
    if rc != 0:
        return rc
    rc = check_bridge_demo(work)
    if rc != 0:
        return rc
    rc = check_bridge2_demo(work)
    if rc != 0:
        return rc
    rc = check_d75_ui_resume_wiring(work)
    if rc != 0:
        return rc
    rc = check_d75_webview_client(work)
    if rc != 0:
        return rc
    rc = check_taskgroup_demo(work)
    if rc != 0:
        return rc
    rc = check_b1_demos(work)
    if rc != 0:
        return rc
    print("E2E PASS：问候 + @code A 演示 + WebView 演示 + 桥演示均构建并自验通过")
    return 0


if __name__ == "__main__":
    sys.exit(main())
