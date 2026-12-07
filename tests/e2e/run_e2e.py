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
BRIDGE_DEMO = os.path.join(REPO, "examples", "bridge-demo")
PERMISSION_DEMO = os.path.join(REPO, "examples", "permission-demo")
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


def check_carrier_templates_unchanged():
    # E8：载体模板相对设计基线零改动（只读 git diff，不改工作树）。
    p = subprocess.run(
        ["git", "-C", REPO, "diff", BRIDGE_BASELINE_REF + "..HEAD",
         "--", "src/backend-dex/"],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        timeout=60)
    if p.returncode != 0:
        return fail(f"载体模板基线 diff 执行失败：{p.stderr.strip()}")
    if p.stdout.strip():
        return fail("载体模板相对设计基线 "
                    f"{BRIDGE_BASELINE_REF} 有改动：\n{p.stdout}")
    print(f"载体模板：git diff {BRIDGE_BASELINE_REF}..HEAD "
          f"-- src/backend-dex/ 为空")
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
    # 本身有效，非空集假过；载体模板相对设计基线 a8203f8 零改动。
    print("=== 桥演示工程（DEX 零改动验证，E8）===")
    rc = check_carrier_templates_unchanged()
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


def steps_page_url_issues(literals):
    # 返回问题表（空表 = 通过）。每份步骤页 data: URL 只允许一个裸 #，
    # 即末尾的 :target 锚点 #sN；文档部分的 #（CSS 选择器/颜色）必须
    # 写 %23，否则第一个裸 # 即 fragment 起点，文档在该处截断、页面
    # 白屏（D-INT-107）。
    issues = []
    if len(literals) != 7:
        issues.append(f"步骤页 data: URL 应为 7 份，实得 {len(literals)} 份")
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
        if lit.count("%23") != 7:
            issues.append(f"第 {i} 份 %23 应为 7 个，实为 "
                          f"{lit.count('%23')} 个")
        if "<div id=bar>" not in head:
            issues.append(f"第 {i} 份文档部分缺 <div id=bar>")
        if head.count("<div class=s id=s") != 7:
            issues.append(f"第 {i} 份文档部分步骤 div 应为 7 个，实为 "
                          f"{head.count('<div class=s id=s')} 个")
    return issues


def check_steps_page_data_urls():
    # D-INT-107：桥演示步骤页 data: URL 转义检查（纯源码检查，不构建）。
    # 断言：main.t 里 7 份步骤页 data: URL 每份只含一个裸 #（末尾锚点
    # #sN），文档部分的 7 个 # 全写 %23，且文档含顶栏 div 与 7 个步骤
    # div；修前形态（裸 #）须被同一检查报出（负面对照）。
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
    print("步骤页 data: URL：7 份，每份 1 个裸 #（末尾 #sN 锚点）+ "
          "7 个 %23，含顶栏 div 与 7 个步骤 div")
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
    rc = check_bridge_top_bar_insets()
    if rc != 0:
        return rc
    rc = check_bridge_demo(work)
    if rc != 0:
        return rc
    print("E2E PASS：问候 + @code A 演示 + WebView 演示 + 桥演示均构建并自验通过")
    return 0


if __name__ == "__main__":
    sys.exit(main())
