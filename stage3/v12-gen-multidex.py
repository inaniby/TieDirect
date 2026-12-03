#!/usr/bin/env python3
"""V12 multidex 构造工程生成器（第 3 段 W12）。

用法（在仓库根目录）：
    python3 stage3/v12-gen-multidex.py [工程目录，缺省 stage3/multidex-demo]

生成：
  - src/main.t：主窗口活动（创建完毕只打印问候）。
  - src/bulk_00.t .. src/bulk_19.t：20 个文件 × 10 类 = 200 个批量类
    （组0 .. 组199），每类 1 个方法、方法内 350 个 @code 块，
    共 200 × 350 = 70,000 个 @code 块。

为什么这样构造（探针结论，见 stage3/STAGE3-REPORT.md D-INT-59 前）：
  - 清单建议的“数万个结绳方法”不成立：普通结绳方法不进 DEX
    method_ids（实测 code-a-demo 仅 18 个引用，全是 $code/载体/
    框架方法）；只有 @code 相关物才进 DEX：$code 合成方法定义、
    @code 内调用的不同框架方法、匿名类/桥方法。
  - 每个 @code 块 = 一个 $code$N 方法定义 = 1 个 method_id；每类
    的 $Code 类独立（L示例/多包/组N$Code），分包算法按类贪心拆分，
    单类 350 个方法远低于上限，不会触发 TD-D-118。
  - 相同内容的 @code 块会在类内去重（探针：乙类两个 `int x = 常量;`
    块只剩 1 个 $code 方法），故每块用全局唯一的 Rect 构造常量
    （4g..4g+3）与局部名 r{g}，保证 70,000 个块体各不相同。
  - 裸 Java 静态调用 sema 不解析（W4 已知缺口），故用实例调用：
    `new android.graphics.Rect(...).width()`；Rect 构造器与
    width() 在 android.jar 绑定里可解析（探针已验）。
  - 批量方法永不被调用（创建完毕只打印问候），故 200 个 $Code 类
    启动期不可达，进从 dex；主 dex 只留载体 + 主活动。
  - 引用总数约 70,000（$code 定义）+ 约 50（载体/框架）> 65,536，
    触发分包；--verbose 应输出 `multidex: N dex files`（N >= 2）
    与每 dex `methods=<65536` 行。

确定性：同一输入生成同一源码；构建确定性由编译器保证（W7）。
"""
import os
import sys

N_CLASSES = 200
BLOCKS_PER_CLASS = 350
FILES = 20  # 每文件 10 类

HEADER = "// tiedirect:language=zh\n// V12 multidex 构造工程：由 stage3/v12-gen-multidex.py 生成，勿手改。\n包名 示例.multidexapp\n\n导入 结绳.安卓\n\n"


def class_source(idx):
    lines = [f"类 组{idx}"]
    lines.append("    方法 跑()")
    for b in range(BLOCKS_PER_CLASS):
        g = idx * BLOCKS_PER_CLASS + b
        a, c, d, e = 4 * g, 4 * g + 1, 4 * g + 2, 4 * g + 3
        lines.append("        @code")
        lines.append(
            f"            android.graphics.Rect r{g} = new android.graphics.Rect({a}, {c}, {d}, {e});"
        )
        lines.append(f"            r{g}.width();")
        lines.append("        @end")
    lines.append("    结束 方法")
    lines.append("结束 类")
    return "\n".join(lines) + "\n"


def main():
    proj = sys.argv[1] if len(sys.argv) > 1 else "stage3/multidex-demo"
    src = os.path.join(proj, "src")
    os.makedirs(src, exist_ok=True)
    # 主活动
    with open(os.path.join(src, "main.t"), "w", encoding="utf-8") as f:
        f.write(
            HEADER
            + """类 主窗口: 活动
    变量 问候框: 文本框

    事件 主窗口:创建完毕()
        文本.输出("你好 TieDirect")
    结束 事件
结束 类
"""
        )
    per_file = N_CLASSES // FILES
    for fi in range(FILES):
        parts = [HEADER]
        for ci in range(fi * per_file, (fi + 1) * per_file):
            parts.append(class_source(ci))
            parts.append("")
        with open(os.path.join(src, f"bulk_{fi:02d}.t"), "w", encoding="utf-8") as f:
            f.write("\n".join(parts))
    total = N_CLASSES * BLOCKS_PER_CLASS
    print(f"生成完毕：{N_CLASSES} 类 × {BLOCKS_PER_CLASS} 块 = {total} 个 @code 块 -> {proj}")


if __name__ == "__main__":
    main()
