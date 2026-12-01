#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
P0-1: @code 形态分布统计（TieDirect 第 0 阶段探针）.

只读扫描结绳公开仓库安卓基本库 .t 源码（GPLv3：只统计形态，不复制、不翻译源码）,
输出每处 @code / 行内 code 的形态分类。

计数规则（见 CODE-SHAPE.md）:
  * 块式: 独占一行的 `@code` ... 独占一行的 `@end`, 计 1 处。
  * 行内语句式: 行首 `code <内容>` (单行), 计 1 处。
  * 行内表达式式: `= code <表达式>` (如常量定义右端), 计 1 处。
  * `//` 注释里的 `code` 与 `/* */` 注释里的 `code` 不计。
  * @code 块内部的 Java 文本不参与行内 code 计数；块内不允许嵌套 @code。

分类（每处归入一个主类；多类命中时按优先级）:
  优先级: 含匿名类 > 含 try-catch > 生命周期覆写 > 含局部变量 > 多语句 > 单表达式调用
  其余归入"其他"并记录具体形态。

只用 Python 标准库。用法:
  python3 count_code_shapes.py [--src <源代码目录>] [--out <输出目录>]
"""
import argparse
import collections
import csv
import json
import pathlib
import re
import sys

# ---------------------------------------------------------------------------
# 形态常量
# ---------------------------------------------------------------------------
LIFECYCLE_NAMES = [
    "onCreate", "onStart", "onResume", "onPause", "onStop", "onDestroy",
    "onRestart", "onNewIntent", "onActivityResult", "onRequestPermissionsResult",
    "onSaveInstanceState", "onRestoreInstanceState", "onBackPressed",
    "onCreateView", "onDestroyView", "onAttach", "onDetach",
    "onConfigurationChanged", "onLowMemory", "onTrimMemory",
    "onCreateOptionsMenu", "onOptionsItemSelected",
    "onServiceConnected", "onServiceDisconnected",
]
LIFECYCLE_RE = re.compile(
    r"(?:^|\n)\s*(?:@Override\s*\n\s*)?"
    r"(?:public|protected|private)\s+(?:static\s+)?(?:final\s+)?"
    r"[^\n;{(]*?\b(" + "|".join(LIFECYCLE_NAMES) + r")\s*\("
)
CONTROL_KWS = ["if", "else", "for", "while", "do", "switch", "case", "synchronized"]
CONTROL_RE = re.compile(r"\b(" + "|".join(CONTROL_KWS) + r")\b")
TRY_RE = re.compile(r"\b(try|catch|finally)\b")
LAMBDA_RE = re.compile(r"->")
# 匿名类: new <类型>(...) { ; 类型可为 #cls<...> / 限定名 / 泛型。
# 圆括号内不允许出现 ; { } , 避免把 "new X(...); ... 方法(){...}" 误判为匿名类。
ANON_RE = re.compile(
    r"\bnew\s+(?:#cls<[^>]*>(?:\.[\w$]+)*|[A-Za-z_][\w.$]*(?:<[^;{}]*>)?)\s*\([^;{}]*\)\s*\{"
)
# Java 局部变量声明里的类型
_PRIM = r"int|long|short|byte|boolean|char|float|double"
_TYPE = (
    r"(?:"
    + _PRIM
    + r"|var|String|Object"
    + r"|[A-Z][\w$]*(?:<[^;{}]*>)?(?:\[\])*"
    + r"|(?:[a-z][\w$]*\.)+[A-Z][\w$]*(?:<[^;{}]*>)?(?:\[\])*"
    + r"|#cls<[^>]*>(?:\.[\w$]+)*"
    + r"|#\w+(?:\.[\w$]+)*"
    + r")"
)
LOCAL_DECL_RE = re.compile(r"^\s*(?:final\s+)?" + _TYPE + r"\s+(\w+)\s*(=|;)")
FOR_VAR_RE = re.compile(r"\bfor\s*\(\s*(?:final\s+)?" + _TYPE + r"\s+\w+\s*[:=]")
METHOD_DECL_RE = re.compile(
    r"(?:^|\n)\s*(?:@Override\s*\n\s*)?"
    r"(?:public|protected|private)\s+(?:static\s+)?(?:final\s+)?"
    r"[^\n;{(]*?\b(\w+)\s*\("
)
CLASS_DECL_RE = re.compile(r"\b(?:class|interface|enum)\s+\w+")
FIELD_LINE_RE = re.compile(
    r"^\s*(?:(?:public|protected|private|static|final|transient|volatile)\s+)+"
    + _TYPE
    + r"\s+\w+\s*(?:=|;)"
)
# 单条语句是否"调用/赋值/返回/构造/字段访问"形态
CALLISH_RE = re.compile(
    r"^\s*(?:return\b|throw\b)?\s*"
    r"(?:#?[A-Za-z_][\w.$<>]*|\(|new\b|#cls<[^>]*>|#\w+|#sys<[^>]*>)"
)

ATCODE_RE = re.compile(r"^\s*@code\s*$")
ATEND_RE = re.compile(r"^\s*@end\s*$")
INLINE_STMT_RE = re.compile(r"^(\s*)code\s+(.*)$")
INLINE_EXPR_RE = re.compile(r"=\s*code\s+(\S.*)$")
CODE_WORD_RE = re.compile(r"\bcode\b")

CLASSES = ["单表达式调用", "多语句", "含局部变量", "含try-catch", "含匿名类", "生命周期覆写", "其他"]


# ---------------------------------------------------------------------------
# Java 文本清洗: 去字符串/字符/注释(保留换行, 供行号/深度分析)
# ---------------------------------------------------------------------------
def strip_java(text):
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == '"':
            j = i + 1
            while j < n and text[j] != '"':
                if text[j] == "\\":
                    j += 1
                j += 1
            i = j + 1
            out.append('""')
            continue
        if c == "'":
            j = i + 1
            while j < n and text[j] != "'":
                if text[j] == "\\":
                    j += 1
                j += 1
            i = j + 1
            out.append("''")
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i)
            i = n if j < 0 else j
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            if j < 0:
                i = n
            else:
                out.append(text[i:j + 2].count("\n") * "\n")
                i = j + 2
            continue
        out.append(c)
        i += 1
    return "".join(out)


def strip_line_comment(line):
    """去掉行内 // 注释(不处理字符串内的 //, 调用方已先 strip_java 者除外)。"""
    idx = line.find("//")
    return line[:idx] if idx >= 0 else line


def count_semis(text):
    """统计圆括号深度为 0 处的分号数(排除 for(...) 头里的分号)。"""
    depth = 0
    n = 0
    for ch in text:
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth = max(0, depth - 1)
        elif ch == ";" and depth == 0:
            n += 1
    return n


def split_top_statements(text):
    """按花括号深度 0 且圆括号深度 0 处的分号切分顶层语句。"""
    stmts, cur = [], []
    bd = pd = 0
    for ch in text:
        if ch == "{":
            bd += 1
        elif ch == "}":
            bd -= 1
        elif ch == "(":
            pd += 1
        elif ch == ")":
            pd = max(0, pd - 1)
        if ch == ";" and bd == 0 and pd == 0:
            stmts.append("".join(cur))
            cur = []
        else:
            cur.append(ch)
    tail = "".join(cur).strip()
    if tail:
        stmts.append(tail)
    return [s.strip() for s in stmts if s.strip()]


def is_callish(stmt):
    """单条语句是否为调用/赋值/返回/构造/字段访问形态。"""
    s = stmt.strip()
    if not s:
        return False
    if s.startswith(("}", "{", "});", ");")):
        return False
    if re.match(r"^(break|continue|throw)\b", s):
        return False
    if re.match(r"^(if|for|while|do|switch|synchronized)\b", s):
        return False
    # 赋值: 左端出现顶层 = (排除 == / != / <= / >= / =>)
    if re.search(r"(?<![=!<>])=(?!=)", s):
        return True
    if CALLISH_RE.match(s):
        return True
    # 纯标识符 / 字段访问 / #引用(无分号的裸表达式, 如 code #数组.length)
    if re.fullmatch(r"#?[A-Za-z_][\w.$<>]*", s):
        return True
    return False


# ---------------------------------------------------------------------------
# 分类
# ---------------------------------------------------------------------------
def analyze_java_content(body_text):
    """分析一段 Java 文本(块内多行, 或行内单行), 返回特征字典。"""
    s = strip_java(body_text)
    feats = {}
    feats["has_anon"] = bool(ANON_RE.search(s) or LAMBDA_RE.search(s))
    feats["has_try"] = bool(TRY_RE.search(s))
    m = LIFECYCLE_RE.search(s)
    feats["has_lifecycle"] = bool(m)
    feats["lifecycle_name"] = m.group(1) if m else None
    feats["has_method_def"] = bool(METHOD_DECL_RE.search(s))
    feats["has_class_decl"] = bool(CLASS_DECL_RE.search(s))
    feats["has_control"] = bool(CONTROL_RE.search(s))
    feats["n_semis"] = count_semis(s)
    feats["brace_balance"] = s.count("{") - s.count("}")
    feats["has_brace"] = ("{" in s) or ("}" in s)
    nonempty = [ln for ln in s.splitlines() if ln.strip()]
    feats["n_nonempty_lines"] = len(nonempty)
    feats["core"] = re.sub(r"[\s{}();,]", "", s)
    # 局部变量: 按行 + 花括号深度判定
    feats["has_localvar"] = False
    feats["localvar_sample"] = None
    member_style = feats["has_method_def"] or feats["has_class_decl"]
    depth = 0
    for ln in s.splitlines():
        if FOR_VAR_RE.search(ln):
            feats["has_localvar"] = True
            feats["localvar_sample"] = ln.strip()[:80]
            break
        if LOCAL_DECL_RE.match(ln):
            # 深度 0: 仅当块不是成员式(即裸语句序列)时才算局部变量;
            # 成员式块里深度 0 的同形行是字段声明, 不算。
            if depth >= 1 or not member_style:
                feats["has_localvar"] = True
                feats["localvar_sample"] = ln.strip()[:80]
                break
        depth += ln.count("{") - ln.count("}")
    # 仅字段声明? (至少一行真正匹配字段声明形态, 避免 "仅 }" 这类片段被空真判定)
    feats["field_only"] = False
    if nonempty and not feats["has_method_def"] and not feats["has_class_decl"]:
        if (any(FIELD_LINE_RE.match(ln) for ln in nonempty)
                and all(FIELD_LINE_RE.match(ln) or ln.strip() in ("{", "}")
                        for ln in nonempty)):
            feats["field_only"] = True
    return feats


def classify(body_text, kind):
    """返回 (主类, 原因, 特征)。优先级: 匿名类 > try-catch > 生命周期 > 局部变量 > 多语句 > 单表达式调用。"""
    feats = analyze_java_content(body_text)
    if feats["has_anon"]:
        return "含匿名类", "含 new X(...){...} 匿名类或 lambda", feats
    if feats["has_try"]:
        return "含try-catch", "含 try/catch/finally", feats
    if feats["has_lifecycle"]:
        return "生命周期覆写", "声明了 %s 方法" % feats["lifecycle_name"], feats
    if feats["has_localvar"]:
        return "含局部变量", "含局部变量声明", feats
    if feats["field_only"]:
        return "其他", "仅字段声明", feats
    if not feats["core"]:
        if feats["n_nonempty_lines"] == 0:
            return "其他", "空块/仅注释", feats
        return "其他", "仅括号/分号片段", feats
    # 行内表达式式 "= code <表达式>": 表达式位置本身保证是单个表达式
    if kind == "inline-expr" and feats["n_semis"] == 0 and not feats["has_control"] \
            and not feats["has_brace"]:
        return "单表达式调用", "行内表达式位置的单个表达式", feats
    if feats["n_semis"] >= 2 or feats["has_control"]:
        return "多语句", "%d 条语句%s" % (
            feats["n_semis"], "，含控制流" if feats["has_control"] else ""), feats
    if feats["n_semis"] == 1:
        stmts = split_top_statements(strip_java(body_text))
        # 方法包装的单条 return/调用: 去掉签名行与孤括号行后再判
        core_lines = []
        for ln in strip_java(body_text).splitlines():
            t = ln.strip()
            if not t or t in ("{", "}", "});", ");"):
                continue
            if t.startswith("@"):
                continue
            if METHOD_DECL_RE.search(ln) and "(" in ln and ";" not in ln:
                continue
            core_lines.append(t)
        core_text = " ".join(core_lines)
        if is_callish(core_text) or (len(stmts) == 1 and is_callish(stmts[0])):
            return "单表达式调用", "单条调用/赋值/返回语句", feats
        return "其他", "单条语句但非调用形态", feats
    # n_semis == 0
    core_lines = []
    for ln in strip_java(body_text).splitlines():
        t = ln.strip()
        if not t or t in ("{", "}", "});", ");"):
            continue
        if t.startswith("@"):
            continue
        if METHOD_DECL_RE.search(ln) and "(" in ln:
            continue
        core_lines.append(t)
    core_text = " ".join(core_lines)
    if core_text and is_callish(core_text) and not feats["has_control"]:
        return "单表达式调用", "无分号的裸表达式", feats
    if feats["has_control"]:
        return "多语句", "含控制流但无分号(片段)", feats
    return "其他", "无分号且非调用形态", feats


def decomposable(feats_body_text):
    """启发式判定: 多语句块是否可逐句拆为调用表达式。
    规则: 无控制流关键字、无花括号、无 lambda、无匿名类, 且每条顶层语句均为
    调用/赋值/返回/构造/字段访问形态。返回 True/False。
    注意: 这是上界估计——单条语句内的三元/强转/链式调用等仍可能超出方案 B 的
    表达式子集, 须以方案 B 的表达式解析器为准。"""
    s = strip_java(feats_body_text)
    if CONTROL_RE.search(s) or "{" in s or "}" in s:
        return False
    if LAMBDA_RE.search(s) or ANON_RE.search(s):
        return False
    stmts = split_top_statements(s)
    if len(stmts) < 2:
        return False
    return all(is_callish(st) for st in stmts)


# ---------------------------------------------------------------------------
# 扫描
# ---------------------------------------------------------------------------
def scan_file(path, rel):
    """扫描一个 .t 文件, 返回 occurrences 列表与 warnings 列表。"""
    text = path.read_text(encoding="utf-8", errors="replace")
    lines = text.splitlines()
    occurrences = []
    warnings = []
    in_block = False
    block_start = None
    block_lines = []
    in_block_comment = False

    def flush_block(end_line):
        body = "\n".join(block_lines)
        cls, reason, feats = classify(body, "block")
        occurrences.append({
            "file": rel, "start_line": block_start, "end_line": end_line,
            "kind": "block", "class": cls, "reason": reason,
            "n_statements": feats["n_semis"],
            "has_anon": feats["has_anon"], "has_try": feats["has_try"],
            "has_lifecycle": feats["has_lifecycle"],
            "has_localvar": feats["has_localvar"],
            "decomposable": bool(cls == "多语句" and decomposable(body)),
        })

    for idx, raw in enumerate(lines, 1):
        # --- 块式 ---
        if ATCODE_RE.match(raw):
            if in_block:
                warnings.append("%s:%d 块内出现嵌套 @code(按 Java 文本处理, 不另计)" % (rel, idx))
                block_lines.append(raw)
            else:
                in_block = True
                block_start = idx
                block_lines = []
            continue
        if ATEND_RE.match(raw):
            if in_block:
                flush_block(idx)
                in_block = False
                block_start = None
                block_lines = []
            else:
                warnings.append("%s:%d 孤立 @end(无对应 @code)" % (rel, idx))
            continue
        if in_block:
            block_lines.append(raw)
            continue
        # --- 块外: 注释处理 ---
        stripped = raw.strip()
        if in_block_comment:
            if CODE_WORD_RE.search(raw):
                warnings.append("%s:%d /* */ 注释中的 code, 不计" % (rel, idx))
            if "*/" in raw:
                in_block_comment = False
            continue
        if stripped.startswith("/*"):
            if "*/" not in raw[raw.find("/*") + 2:]:
                in_block_comment = True
            continue
        if stripped.startswith("//"):
            # // 注释里的 code 是假命中, 不计; 但记录以备核查
            if CODE_WORD_RE.search(raw):
                warnings.append("%s:%d // 注释中的 code, 不计" % (rel, idx))
            continue
        # --- 行内语句式: 行首 code ---
        m = INLINE_STMT_RE.match(raw)
        if m:
            body = strip_line_comment(m.group(2)).strip()
            cls, reason, feats = classify(body, "inline-stmt")
            occurrences.append({
                "file": rel, "start_line": idx, "end_line": idx,
                "kind": "inline-stmt", "class": cls, "reason": reason,
                "n_statements": feats["n_semis"],
                "has_anon": feats["has_anon"], "has_try": feats["has_try"],
                "has_lifecycle": feats["has_lifecycle"],
                "has_localvar": feats["has_localvar"],
                "decomposable": bool(cls == "多语句" and decomposable(body)),
            })
            continue
        # --- 行内表达式式: = code ... ---
        m2 = INLINE_EXPR_RE.search(raw)
        if m2:
            # 排除字符串内的假命中: code 前的双引号数为偶数才算
            if raw[:m2.start()].count('"') % 2 == 0:
                body = strip_line_comment(m2.group(1)).strip()
                cls, reason, feats = classify(body, "inline-expr")
                occurrences.append({
                    "file": rel, "start_line": idx, "end_line": idx,
                    "kind": "inline-expr", "class": cls, "reason": reason,
                    "n_statements": feats["n_semis"],
                    "has_anon": feats["has_anon"], "has_try": feats["has_try"],
                    "has_lifecycle": feats["has_lifecycle"],
                    "has_localvar": feats["has_localvar"],
                    "decomposable": False,
                })
                continue
        # --- 其它 code 词形: 告警核查, 防止漏计 ---
        if CODE_WORD_RE.search(raw):
            warnings.append("%s:%d 含 code 词但未归入任何形态: %s" % (rel, idx, raw.strip()[:80]))
        if re.match(r"^\s*code\b", raw):
            warnings.append("%s:%d 行首 code 但未匹配语句式: %s" % (rel, idx, raw.strip()[:80]))
    if in_block:
        warnings.append("%s:%d @code 块未闭合(缺 @end)" % (rel, block_start))
    if in_block_comment:
        warnings.append("%s 文件末尾 /* 注释未闭合" % rel)
    return occurrences, warnings


def main():
    ap = argparse.ArgumentParser(description="P0-1: @code 形态分布统计")
    ap.add_argument("--src", default=None,
                    help="安卓基本库源代码目录(默认: ~/workspace/tiecode-compiler-public/stdlibs/安卓基本库/源代码)")
    ap.add_argument("--out", default=None, help="输出目录(默认: 脚本所在目录)")
    args = ap.parse_args()
    src = pathlib.Path(args.src) if args.src else (
        pathlib.Path.home() / "workspace/tiecode-compiler-public/stdlibs/安卓基本库/源代码")
    outdir = pathlib.Path(args.out) if args.out else pathlib.Path(__file__).resolve().parent
    files = sorted(src.rglob("*.t"))
    all_occ, all_warn = [], []
    per_file = []
    for p in files:
        rel = str(p.relative_to(src))
        occ, warn = scan_file(p, rel)
        all_occ.extend(occ)
        all_warn.extend(warn)
        by_class = collections.Counter(o["class"] for o in occ)
        per_file.append({
            "file": rel,
            "blocks": sum(1 for o in occ if o["kind"] == "block"),
            "inline_stmt": sum(1 for o in occ if o["kind"] == "inline-stmt"),
            "inline_expr": sum(1 for o in occ if o["kind"] == "inline-expr"),
            "total": len(occ),
            "by_class": {c: by_class.get(c, 0) for c in CLASSES},
        })
    total = len(all_occ)
    by_class = collections.Counter(o["class"] for o in all_occ)
    by_kind = collections.Counter(o["kind"] for o in all_occ)
    n_decomp = sum(1 for o in all_occ if o["decomposable"])
    summary = {
        "total": total,
        "by_kind": {k: by_kind.get(k, 0) for k in ("block", "inline-stmt", "inline-expr")},
        "by_class": {c: by_class.get(c, 0) for c in CLASSES},
        "by_class_pct": {c: round(by_class.get(c, 0) * 100.0 / total, 1) if total else 0.0
                         for c in CLASSES},
        "scheme_b_coverage_pct": round(
            by_class.get("单表达式调用", 0) * 100.0 / total, 1) if total else 0.0,
        "decomposable_multi_count": n_decomp,
        "relaxed_coverage_pct": round(
            (by_class.get("单表达式调用", 0) + n_decomp) * 100.0 / total, 1) if total else 0.0,
        "n_files": len(files),
        "n_warnings": len(all_warn),
    }
    data = {
        "generated_by": "count_code_shapes.py (P0-1)",
        "source_root": str(src),
        "counting_rules": {
            "block": "独占一行的 @code ... 独占一行的 @end 计 1 处",
            "inline_stmt": "行首 code <内容> 计 1 处",
            "inline_expr": "= code <表达式> 计 1 处",
            "excluded": "// 与 /* */ 注释中的 code 不计; @code 块内 Java 文本不另计行内 code",
        },
        "priority": "含匿名类 > 含try-catch > 生命周期覆写 > 含局部变量 > 多语句 > 单表达式调用",
        "lifecycle_names": LIFECYCLE_NAMES,
        "summary": summary,
        "per_file": per_file,
        "occurrences": all_occ,
        "warnings": all_warn,
    }
    outdir.mkdir(parents=True, exist_ok=True)
    with open(outdir / "code-shape-counts.json", "w", encoding="utf-8") as f:
        json.dump(data, f, ensure_ascii=False, indent=2)
    with open(outdir / "code-shape-counts.csv", "w", encoding="utf-8", newline="") as f:
        w = csv.writer(f)
        w.writerow(["file", "start_line", "end_line", "kind", "class", "reason",
                    "n_statements", "has_anon", "has_try", "has_lifecycle",
                    "has_localvar", "decomposable"])
        for o in all_occ:
            w.writerow([o["file"], o["start_line"], o["end_line"], o["kind"], o["class"],
                        o["reason"], o["n_statements"], int(o["has_anon"]), int(o["has_try"]),
                        int(o["has_lifecycle"]), int(o["has_localvar"]),
                        int(o["decomposable"])])
    print("files: %d" % len(files))
    print("total occurrences: %d" % total)
    print("by kind: %s" % dict(by_kind))
    print("by class:")
    for c in CLASSES:
        print("  %s: %d (%.1f%%)" % (c, by_class.get(c, 0),
                                     by_class.get(c, 0) * 100.0 / total if total else 0))
    print("scheme B coverage (单表达式调用): %.1f%%" % summary["scheme_b_coverage_pct"])
    print("decomposable multi-statement: %d -> relaxed coverage: %.1f%%"
          % (n_decomp, summary["relaxed_coverage_pct"]))
    print("warnings: %d" % len(all_warn))
    for wn in all_warn:
        print("  WARN:", wn)
    print("wrote: %s" % (outdir / "code-shape-counts.json"))
    print("wrote: %s" % (outdir / "code-shape-counts.csv"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
