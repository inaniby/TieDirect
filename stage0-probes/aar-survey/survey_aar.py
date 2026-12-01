#!/usr/bin/env python3
"""TieDirect 第 0 阶段探针 P0-2：目标 AAR/JAR 核实。

目标集：结绳公开仓库 stdlibs/安卓基本库/依赖库/ 下全部 .aar/.jar。
只读目标包，绝不修改；解包全程在内存中完成（zipfile + BytesIO），
不在磁盘上写任何解包产物。

核查内容：
  1. 包总数（.aar / .jar）、每包相对路径、字节大小、SHA-256。
  2. 每包 classes 集合的 class 文件头：magic 0xCAFEBABE、minor/major
     版本；每包 major 分布（min / max / 众数 / 各 major 计数）与全集汇总。
     .aar 取包内 /classes.jar 再解一层；.jar 本身即 classes 集合；
     无 classes.jar 的包记为“无 classes.jar”。
  3. 每个 .aar 的 /R.txt 存在性；若存在，逐行按整行匹配检验设计
     §4.4 的正则（见 R_TXT_RE），统计符合 / 不符合 / 总行数，
     不符合行只记录行号与不符原因（不保存行内容）。
  4. 每个 .aar 的 /AndroidManifest.xml 存在性（只判存在，不解析）。

R.txt 正则说明：
  设计文档 §4.4 原文写的是无锚点形式
      (int(?:\\[\\])?) (\\w+) (\\w+) (.+)$
  （引自 Chromium resource_utils.py）。本脚本按“整行匹配”检验，
  使用的完整正则为：
      ^(int(?:\\[\\])?) (\\w+) (\\w+) (.+)$
  即行首 ^ + 设计正则 + 行尾 $（设计正则自带 $，本脚本补 ^ 做全行锚定）。

用法：
  python3 survey_aar.py [依赖库目录] [输出目录]
默认：
  依赖库目录 = ~/workspace/tiecode-compiler-public/stdlibs/安卓基本库/依赖库
  输出目录   = 本脚本所在目录（stage0-probes/aar-survey）
输出：
  aar-survey.json  原始计数（每包明细）
  aar-survey.csv   每包汇总表
只用标准库：zipfile + struct + hashlib + json + csv + re。
"""

import csv
import hashlib
import io
import json
import re
import struct
import sys
import zipfile
from collections import Counter
from pathlib import Path

DEFAULT_DEP_DIR = Path.home() / "workspace" / "tiecode-compiler-public" / \
    "stdlibs" / "安卓基本库" / "依赖库"

# 设计 §4.4 正则按整行匹配的完整形式（补行首 ^；原文自带行尾 $）。
R_TXT_RE = re.compile(r"^(int(?:\[\])?) (\w+) (\w+) (.+)$")
WORD_RE = re.compile(r"\w+")

CLASS_MAGIC = 0xCAFEBABE

# JVMS 表 4.1-A（设计 §4.1 引用）：major 45=JDK 1.0.2 … 65=Java 21。
# 45 + (N - 1) = Java N（N>=2 时 major = N + 44；Java 8 -> 52）。
MAJOR_TO_JAVA = {m: m - 44 for m in range(45, 66)}


def java_of(major):
    if major in MAJOR_TO_JAVA:
        return f"Java {MAJOR_TO_JAVA[major]}"
    if major < 45:
        return "早于 JDK 1.0.2"
    return f"Java {major - 44}（按 major-44 推算，未核实）"


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def read_class_versions(zf):
    """枚举 zip 内全部 .class，读文件头。返回 (Counter(major), bad_magic, mr_count, total)。

    mr_count：META-INF/versions/ 下的多版本（multi-release）class 个数。
    bad_magic：magic != 0xCAFEBABE 或头不足 8 字节的 .class 个数。
    """
    majors = Counter()
    bad_magic = 0
    mr_count = 0
    total = 0
    for info in zf.infolist():
        if info.is_dir() or not info.filename.endswith(".class"):
            continue
        total += 1
        if info.filename.startswith("META-INF/versions/"):
            mr_count += 1
        try:
            head = zf.read(info.filename)[:8]
        except Exception:
            bad_magic += 1
            continue
        if len(head) < 8:
            bad_magic += 1
            continue
        magic, minor, major = struct.unpack(">IHH", head)
        if magic != CLASS_MAGIC:
            bad_magic += 1
            continue
        majors[major] += 1
    return majors, bad_magic, mr_count, total


def classify_rtxt_line(line):
    """R.txt 不符合行的原因分类（只描述形态，不返回行内容）。"""
    if line.strip() == "":
        return "空行"
    tokens = line.split()
    if len(tokens) < 4:
        return "列数不足（少于 4 列）"
    if tokens[0] not in ("int", "int[]"):
        return "第 1 列类型词不是 int 或 int[]"
    if not WORD_RE.fullmatch(tokens[1]):
        return "第 2 列（资源类型）含非 \\w 字符"
    if not WORD_RE.fullmatch(tokens[2]):
        return "第 3 列（资源名）含非 \\w 字符"
    return "列间分隔或第 4 列格式不符（可能多空格、制表符或值为空）"


def survey_rtxt(zf):
    """返回 (exists, total, ok, bad, counterexamples[{line, reason} 最多 3 条])。"""
    try:
        raw = zf.read("R.txt")
    except KeyError:
        return False, 0, 0, 0, []
    text = raw.decode("utf-8", errors="replace")
    lines = text.splitlines()
    total = len(lines)
    ok = 0
    bad = 0
    counterexamples = []
    for idx, line in enumerate(lines, start=1):
        if R_TXT_RE.match(line):
            ok += 1
        else:
            bad += 1
            if len(counterexamples) < 3:
                counterexamples.append(
                    {"line": idx, "reason": classify_rtxt_line(line)})
    return True, total, ok, bad, counterexamples


def mode_of(counter):
    """众数：计数最高的 major 值；并列时全部列出（升序）。"""
    if not counter:
        return []
    top = max(counter.values())
    return sorted(m for m, c in counter.items() if c == top)


def survey_package(path, dep_dir):
    rel = str(path.relative_to(dep_dir))
    kind = path.suffix.lower().lstrip(".")  # 'aar' 或 'jar'
    rec = {
        "rel_path": rel,
        "kind": kind,
        "size_bytes": path.stat().st_size,
        "sha256": sha256_of(path),
        "has_classes_jar": None,      # 仅 aar 有意义
        "has_android_manifest": None,  # 仅 aar 有意义
        "has_rtxt": None,              # 仅 aar 有意义
        "rtxt_total_lines": None,
        "rtxt_ok_lines": None,
        "rtxt_bad_lines": None,
        "rtxt_counterexamples": [],
        "libs_jars": [],               # aar 内 /libs/*.jar（仅记录存在性）
        "class_total": 0,
        "class_bad_magic": 0,
        "class_multi_release": 0,
        "major_counts": {},            # str(major) -> 个数
        "major_min": None,
        "major_max": None,
        "major_mode": [],
    }
    try:
        outer = zipfile.ZipFile(path)
    except zipfile.BadZipFile:
        rec["error"] = "不是合法 ZIP"
        return rec
    with outer:
        names = set(outer.namelist())
        if kind == "aar":
            rec["has_android_manifest"] = "AndroidManifest.xml" in names
            rec["libs_jars"] = sorted(
                n for n in names
                if n.startswith("libs/") and n.endswith(".jar"))
            try:
                cj_bytes = outer.read("classes.jar")
                rec["has_classes_jar"] = True
            except KeyError:
                rec["has_classes_jar"] = False
                return rec
            try:
                inner = zipfile.ZipFile(io.BytesIO(cj_bytes))
            except zipfile.BadZipFile:
                rec["error"] = "classes.jar 不是合法 ZIP"
                return rec
            with inner:
                majors, bad, mr, total = read_class_versions(inner)
            r_exists, r_total, r_ok, r_bad, r_ce = survey_rtxt(outer)
            rec["has_rtxt"] = r_exists
            if r_exists:
                rec["rtxt_total_lines"] = r_total
                rec["rtxt_ok_lines"] = r_ok
                rec["rtxt_bad_lines"] = r_bad
                rec["rtxt_counterexamples"] = r_ce
        else:  # jar 本身即 classes 集合
            majors, bad, mr, total = read_class_versions(outer)
    rec["class_total"] = total
    rec["class_bad_magic"] = bad
    rec["class_multi_release"] = mr
    rec["major_counts"] = {str(m): c for m, c in sorted(majors.items())}
    if majors:
        rec["major_min"] = min(majors)
        rec["major_max"] = max(majors)
        rec["major_mode"] = mode_of(majors)
    return rec


def main(argv):
    dep_dir = Path(argv[1]) if len(argv) > 1 else DEFAULT_DEP_DIR
    out_dir = Path(argv[2]) if len(argv) > 2 else Path(__file__).resolve().parent
    if not dep_dir.is_dir():
        print(f"依赖库目录不存在：{dep_dir}", file=sys.stderr)
        return 2
    packages = sorted(dep_dir.rglob("*.aar")) + sorted(dep_dir.rglob("*.jar"))
    packages = sorted(packages, key=lambda p: str(p.relative_to(dep_dir)))
    records = [survey_package(p, dep_dir) for p in packages]

    total_majors = Counter()
    total_classes = 0
    total_bad = 0
    for r in records:
        for m, c in r["major_counts"].items():
            total_majors[int(m)] += c
        total_classes += r["class_total"]
        total_bad += r["class_bad_magic"]

    summary = {
        "target_dir": str(dep_dir),
        "total_packages": len(records),
        "aar_count": sum(1 for r in records if r["kind"] == "aar"),
        "jar_count": sum(1 for r in records if r["kind"] == "jar"),
        "aar_without_classes_jar": sum(
            1 for r in records
            if r["kind"] == "aar" and r["has_classes_jar"] is False),
        "aar_with_rtxt": sum(
            1 for r in records
            if r["kind"] == "aar" and r["has_rtxt"] is True),
        "aar_without_rtxt": sum(
            1 for r in records
            if r["kind"] == "aar" and r["has_rtxt"] is False),
        "aar_with_manifest": sum(
            1 for r in records
            if r["kind"] == "aar" and r["has_android_manifest"] is True),
        "aar_without_manifest": sum(
            1 for r in records
            if r["kind"] == "aar" and r["has_android_manifest"] is False),
        "rtxt_total_lines": sum(r["rtxt_total_lines"] or 0 for r in records),
        "rtxt_ok_lines": sum(r["rtxt_ok_lines"] or 0 for r in records),
        "rtxt_bad_lines": sum(r["rtxt_bad_lines"] or 0 for r in records),
        "class_total": total_classes,
        "class_bad_magic": total_bad,
        "major_counts_all": {str(m): c for m, c in sorted(total_majors.items())},
        "major_min_all": min(total_majors) if total_majors else None,
        "major_max_all": max(total_majors) if total_majors else None,
        "major_mode_all": mode_of(total_majors),
        "errors": [r["rel_path"] for r in records if "error" in r],
    }
    summary["rtxt_conformance_rate"] = (
        summary["rtxt_ok_lines"] / summary["rtxt_total_lines"]
        if summary["rtxt_total_lines"] else None)

    out_dir.mkdir(parents=True, exist_ok=True)
    json_path = out_dir / "aar-survey.json"
    with open(json_path, "w", encoding="utf-8") as f:
        json.dump({"summary": summary, "packages": records}, f,
                  ensure_ascii=False, indent=2)
        f.write("\n")

    csv_path = out_dir / "aar-survey.csv"
    with open(csv_path, "w", encoding="utf-8", newline="") as f:
        w = csv.writer(f)
        w.writerow(["rel_path", "kind", "size_bytes", "sha256",
                    "has_classes_jar", "has_android_manifest", "has_rtxt",
                    "rtxt_total_lines", "rtxt_ok_lines", "rtxt_bad_lines",
                    "class_total", "class_bad_magic", "class_multi_release",
                    "major_min", "major_max", "major_mode",
                    "major_counts"])
        for r in records:
            w.writerow([r["rel_path"], r["kind"], r["size_bytes"], r["sha256"],
                        r["has_classes_jar"], r["has_android_manifest"],
                        r["has_rtxt"], r["rtxt_total_lines"],
                        r["rtxt_ok_lines"], r["rtxt_bad_lines"],
                        r["class_total"], r["class_bad_magic"],
                        r["class_multi_release"], r["major_min"],
                        r["major_max"],
                        ";".join(str(m) for m in r["major_mode"]),
                        ";".join(f"{m}:{c}" for m, c in
                                 sorted(r["major_counts"].items(),
                                        key=lambda kv: int(kv[0])))])

    print(f"包总数：{summary['total_packages']}（aar {summary['aar_count']}，"
          f"jar {summary['jar_count']}）")
    print(f"class 总数：{total_classes}，坏 magic：{total_bad}")
    print(f"major 汇总：{summary['major_counts_all']}，"
          f"min={summary['major_min_all']}，max={summary['major_max_all']}，"
          f"mode={summary['major_mode_all']}")
    print(f"R.txt：存在 {summary['aar_with_rtxt']} / 缺失 "
          f"{summary['aar_without_rtxt']}；符合率 "
          f"{summary['rtxt_ok_lines']}/{summary['rtxt_total_lines']}")
    print(f"AndroidManifest：存在 {summary['aar_with_manifest']} / 缺失 "
          f"{summary['aar_without_manifest']}")
    print(f"写出：{json_path}\n写出：{csv_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
