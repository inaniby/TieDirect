#!/usr/bin/env python3
# tests/run_all.py — 聚合各模块测试套件（L2/L3），输出总计（设计 §8.2）。
#
# 用法：python3 tests/run_all.py <tiecc 可执行文件> [仓库根目录]
# 发现规则：tests/*/run_tests.py（模块套件）与 tests/e2e/run_e2e.py
# （端到端）。只有 cli 套件以 tiecc 路径为 argv[1] 调用（其余模块套件
# 自行从源码编测试二进制，不取 tiecc 路径；backend-aarch64 套件用
# argparse，只认 --update-goldens，多传位置参数会直接报错）。
# 模块套件须打印 “TOTAL: N passed, M failed, K skipped”行供聚合。
# 退出码：0 全部通过；1 任一套件 FAIL；2 全部通过但 e2e 处于 BLOCKED
# （管线未齐，见 run_e2e.py）；3 tiecc 不存在或无法执行。
# 目标：总计 ≥110 例（§8.2：lexer 8、parser 12、sema 15、hir 6、ir 10、
# native 12、binding 14、manifest 8、packaging 8、cli 6、e2e 4；
# verifier 7：设计稿 STAGE4-VERIFIER-DESIGN.md §9 V-V-1–V-V-5）。
# 尚未落盘的模块套件列为 PENDING，不计入通过数。

import glob
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = sys.argv[2] if len(sys.argv) > 2 else os.path.dirname(HERE)
TIECC = sys.argv[1] if len(sys.argv) > 1 else "tiecc"

# §8.2 的套件清单（设计名 → 目标例数）。verifier 套件不取 tiecc 路径
# （其余模块套件亦然，cli 除外）；它只验独立校验器，不以
# `tiecc verify-apk` 的结论为输入（设计稿 §9 V-V-5）。
EXPECTED = [
    ("lexer", 8), ("parser", 12), ("sema", 15), ("hir", 6), ("ir", 10),
    ("native", 12), ("binding", 14), ("manifest", 8), ("packaging", 8),
    ("cli", 6), ("e2e", 4), ("verifier", 7),
]
TARGET_TOTAL = sum(n for _, n in EXPECTED)
# 测试目录名 → 设计名（目录名与 §8.2 名称不一致时映射）。
NAME_MAP = {"backend-aarch64": "native"}


def parse_counts(name, stdout, returncode):
    """从套件输出解析（通过数，失败数，跳过数，状态行）。
    约定优先级：TOTAL 行（cli）→ golden: N/N（lexer/parser 等）
    → PASS/FAIL 行计数。状态以退出码为准。"""
    m = re.search(r"TOTAL: (\d+) passed, (\d+) failed, (\d+) skipped",
                  stdout)
    if m:
        return int(m.group(1)), int(m.group(2)), int(m.group(3))
    m = re.search(r"golden: (\d+)/(\d+)", stdout)
    if m:
        ok, total = int(m.group(1)), int(m.group(2))
        return ok, total - ok, 0
    # “<套件>: N passed, M failed” 小结行（backend-aarch64 单元 172 +
    # 外部 33 两行并存时求和；其余套件用 “N/N passed” 形态，不命中）。
    ms = re.findall(r"^[\w][\w -]*: (\d+) passed, (\d+) failed",
                    stdout, re.M)
    if ms:
        return (sum(int(p) for p, _ in ms),
                sum(int(f) for _, f in ms), 0)
    np_ = len(re.findall(r"^PASS ", stdout, re.M))
    nf = len(re.findall(r"^FAIL ", stdout, re.M))
    return np_, nf, 0


def main():
    if not os.path.isfile(TIECC) or not os.access(TIECC, os.X_OK):
        print(f"run_all：tiecc 不存在或不可执行：{TIECC}")
        return 3

    total_pass = total_fail = total_skip = 0
    e2e_blocked = False
    any_fail = False
    ran = []

    suites = sorted(glob.glob(os.path.join(REPO, "tests", "*",
                                           "run_tests.py")))
    for script in suites:
        dirname = os.path.basename(os.path.dirname(script))
        name = NAME_MAP.get(dirname, dirname)
        # 只有 cli 套件接受 tiecc 路径参数；其余套件不传（D-AGG-1：
        # backend-aarch64 套件用 argparse，多传位置参数会报
        # "unrecognized arguments"，曾使聚合把 native 记为 0/0/0 FAIL）。
        cmd = [sys.executable, script]
        if name == "cli":
            cmd.append(TIECC)
        p = subprocess.run(cmd,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           text=True, timeout=600)
        np_, nf, ns = parse_counts(name, p.stdout, p.returncode)
        status = "PASS" if (p.returncode == 0 and nf == 0) else "FAIL"
        total_pass += np_
        total_fail += nf
        total_skip += ns
        if status == "FAIL":
            any_fail = True
        ran.append(name)
        print(f"[{name}] {status}：{np_} passed, {nf} failed, {ns} skipped")
        if status == "FAIL":
            tail = (p.stdout + p.stderr).rstrip().split("\n")[-5:]
            print("  末尾输出：")
            for line in tail:
                print("   " + line)

    e2e = os.path.join(REPO, "tests", "e2e", "run_e2e.py")
    if os.path.isfile(e2e):
        p = subprocess.run([sys.executable, e2e, TIECC, REPO],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           text=True, timeout=600)
        print("--- e2e 输出（末尾）---")
        print("\n".join(p.stdout.rstrip().split("\n")[-4:]))
        if p.returncode == 0:
            total_pass += 1
            print("[e2e] PASS：1 passed")
        elif p.returncode == 2:
            e2e_blocked = True
            print("[e2e] BLOCKED：管线未齐，1 例未执行")
        else:
            any_fail = True
            print(f"[e2e] FAIL：退出码 {p.returncode}")
        ran.append("e2e")

    pending = [name for name, _ in EXPECTED if name not in ran]
    print(f"TOTAL: {total_pass} passed, {total_fail} failed, "
          f"{total_skip} skipped（目标 ≥{TARGET_TOTAL}）")
    if pending:
        print("PENDING（套件未落盘）：" + "、".join(pending))
    if any_fail:
        return 1
    if e2e_blocked:
        print("聚合结果：BLOCKED（e2e 待管线齐全）")
        return 2
    print("聚合结果：全部通过")
    return 0


if __name__ == "__main__":
    sys.exit(main())
