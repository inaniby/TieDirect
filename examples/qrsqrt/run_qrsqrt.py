#!/usr/bin/env python3
"""Q_rsqrt qemu 验收（第 4 阶段 Q7）：纯 .t 演示 + C harness 三项断言。

流程（设计稿 §8：.t 编出 .so，C main 静态链接调用；harness 先例见
tests/backend-aarch64/run_tests.py）：
  1. `tiecc build --project examples/qrsqrt`：.t 编过（sema/HIR/IR/
     后端全过）；链接因缺 `main` 入口报 PKG-431——预期内（.t 本身无
     main 形态；纯计算演示不立 Android 入口）。链接前写出的
     `obj0.o` 由监视循环拷出（链接驱动跑约 2 秒，窗口充足）。
  2. `aarch64-linux-gnu-gcc -O2 -c src/runtime/td_runtime.c`。
  3. `aarch64-linux-gnu-gcc -O2 -static harness.c obj0.o td_runtime.o`
     （静态链接，qemu-aarch64 在此无 sysroot）。
  4. `qemu-aarch64` 跑三项断言：A1 魔数步、A2 1/sqrt(4.0)、
     A3 1/sqrt(2.0)；harness 任一断言失败即非零退出。

用法：python3 examples/qrsqrt/run_qrsqrt.py [--tiecc <path>] [--keep]
退出码：0 全过；1 失败（构建 / 链接 / 断言任一环节）。
"""
import argparse
import glob
import os
import shutil
import subprocess
import sys
import time

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
DEMO = os.path.join(REPO, "examples", "qrsqrt")
TIECC = os.path.join(REPO, "build", "src", "cli", "tiecc")
RUNTIME_C = os.path.join(REPO, "src", "runtime", "td_runtime.c")
CC = "aarch64-linux-gnu-gcc"
QEMU = "qemu-aarch64"

# .t 函数限定名（与 examples/qrsqrt/src/main.t 一致）。
QRSQRT_QNAME = "示例.快速开方倒数.快速开方.快速开方倒数"
MAGIC_QNAME = "示例.快速开方倒数.快速开方.魔数步"


def mangle_name(qualified_name):
    """与 calling_convention.cpp mangle_name 同款：td_ 前缀；. → __；
    其余字节 → _XX 大写十六进制。"""
    out = "td_"
    for b in qualified_name.encode("utf-8"):
        c = chr(b)
        if c.isascii() and (c.isalnum() or c == "_"):
            out += c
        elif c == ".":
            out += "__"
        else:
            out += "_%02X" % b
    return out


HARNESS_TEMPLATE = """\
// Q_rsqrt qemu harness（由 run_qrsqrt.py 生成；__asm__ 标签取 .t 函数
// 的 mangled 符号，见 calling_convention.cpp mangle_name）。
// .t 静态方法无 this：float fn(float) / int fn(int)，AAPCS64。
#include <stdio.h>

extern float qrsqrt_fn(float x) __asm__("{QRSQRT}");
extern int magic_step_fn(int i) __asm__("{MAGIC}");

static int failures = 0;
static void check(const char* name, int ok) {{
  printf("%s: %s\\n", name, ok ? "PASS" : "FAIL");
  if (!ok) ++failures;
}}

int main(void) {{
  // A1：4.0f 位模式 0x40800000 = 1082130432，经魔数步得 1056397791。
  int bits = magic_step_fn(1082130432);
  printf("A1 magic_step(1082130432) = %d\\n", bits);
  check("A1", bits == 1056397791);
  // A2：1/sqrt(4.0) ∈ [0.49, 0.51]。
  float y4 = qrsqrt_fn(4.0f);
  printf("A2 qrsqrt(4.0f) = %f\\n", (double)y4);
  check("A2", y4 >= 0.49f && y4 <= 0.51f);
  // A3：1/sqrt(2.0) ∈ [0.697, 0.717]。
  float y2 = qrsqrt_fn(2.0f);
  printf("A3 qrsqrt(2.0f) = %f\\n", (double)y2);
  check("A3", y2 >= 0.697f && y2 <= 0.717f);
  if (failures == 0) {{
    printf("QRSQRT ALL PASS\\n");
    return 0;
  }}
  printf("QRSQRT FAILURES=%d\\n", failures);
  return 1;
}}
"""


def run(cmd, **kw):
    print("+ " + " ".join(cmd))
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tiecc", default=TIECC)
    ap.add_argument("--keep", action="store_true",
                    help="保留工作目录（默认删）")
    args = ap.parse_args()
    work = os.path.join(DEMO, ".build")
    os.makedirs(work, exist_ok=True)
    obj = os.path.join(work, "qrsqrt.o")
    if os.path.exists(obj):
        os.remove(obj)

    # 1. tiecc build：.t 编过；链接缺 main 报 PKG-431（预期）。
    # 监视循环在链接驱动跑完前拷出 obj0.o。
    out_dir = os.path.join(work, "out")
    os.makedirs(out_dir, exist_ok=True)
    proc = subprocess.Popen(
        [args.tiecc, "build", "--project", DEMO, "--out", out_dir],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    copied = None
    while proc.poll() is None:
        for cand in glob.glob("/tmp/tiedirect-link-*/obj0.o"):
            try:
                shutil.copy(cand, obj)
                copied = cand
                break
            except OSError:
                continue
        if copied is not None:
            break
        time.sleep(0.005)
    out, err = proc.communicate()
    print(out, end="")
    print(err, end="", file=sys.stderr)
    if copied is None:
        print("QRSQRT FAIL：未拷出 obj0.o（tiecc build 未写出目标文件）")
        return 1
    if proc.returncode == 0:
        print("QRSQRT FAIL：tiecc build 意外成功（预期缺 main 报 PKG-431）")
        return 1
    if "PKG-431" not in err and "undefined reference to `main'" not in err:
        print("QRSQRT FAIL：tiecc build 失败原因不是缺 main：")
        print(err)
        return 1
    print(f"tiecc build：.t 编过，链接缺 main（预期，PKG-431）；"
          f"obj0.o 已拷出（{copied}）")

    # 2. td_runtime.o（宿主交叉 gcc，与 backend-aarch64 harness 同款）。
    runtime_o = os.path.join(work, "td_runtime.o")
    r = run([CC, "-O2", "-c", RUNTIME_C, "-o", runtime_o])
    if r.returncode != 0:
        print(r.stdout, r.stderr)
        print("QRSQRT FAIL：td_runtime.c 编译失败")
        return 1

    # 3. harness.c 生成 + 静态链接。
    harness_c = os.path.join(work, "harness.c")
    with open(harness_c, "w") as f:
        f.write(HARNESS_TEMPLATE.format(
            QRSQRT=mangle_name(QRSQRT_QNAME),
            MAGIC=mangle_name(MAGIC_QNAME)))
    harness = os.path.join(work, "harness")
    r = run([CC, "-O2", "-static", harness_c, obj, runtime_o,
             "-o", harness])
    if r.returncode != 0:
        print(r.stdout, r.stderr)
        print("QRSQRT FAIL：harness 静态链接失败")
        return 1

    # 4. qemu-aarch64 跑三项断言。
    r = run([QEMU, harness])
    print(r.stdout, end="")
    print(r.stderr, end="", file=sys.stderr)
    if r.returncode != 0:
        print(f"QRSQRT FAIL：harness 退出码 {r.returncode}")
        return 1
    print("QRSQRT PASS：三项断言全过")
    if not args.keep:
        shutil.rmtree(work, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
