# W1：B 套件迁移清单（B → A 黄金测试）

> 依据：设计 `stage3/STAGE3-DESIGN.md` §3.3（B→A 升级路径）。
> 迁移原则：**B 接受的形态 A 必须全接受**，否则是回归；B 拒绝的 5 个形态
> （try-catch / if / 局部变量 / 一行多语句 / 纯 Java 赋值）按 §3.3 转为接受。
> 迁移后测试：`tests/parser/test_parser.cpp` 的 `test_code_a()`，
> 断言 **339/339**（原 `test_code_b()` 210 个），黄金文件 **9/9**。

## B 用例逐例对照（13 个）

| # | B 用例（`test_code_b()`） | A 黄金测试（`test_code_a()`） | 结果 |
|---|---|---|---|
| 1 | 块式三行：调用 / 赋值 / return，`#this` + `#标题` 引用点 | code_a block（断言 CodeStmt 形态与 refs 一字不差） | 通过 |
| 2 | 行内 code：变量初始化 CodeExpr、语句 CodeStmt、单行方法 ReturnStmt+CodeExpr | code_a inline（断言不变） | 通过 |
| 3 | # 引用点形态：`#cls` / `#mem` / `#get` / `#set` / `#sys` | code_a refs（断言不变） | 通过 |
| 4 | TD-F-504 拒绝 try-catch | **接受**：JavaTryStmt（1 个 catch，`Exception e`）→ code_a try-catch accepted | 通过（行为变更，§3.3） |
| 5 | TD-F-504 拒绝 if | **接受**：JavaIfStmt → code_a if accepted | 通过（行为变更，§3.3） |
| 6 | TD-F-504 拒绝局部变量 `int x = 5;` | **接受**：JavaVarDecl → code_a local var accepted | 通过（行为变更，§3.3） |
| 7 | TD-F-504 拒绝一行多语句 `foo(); bar();` | **接受**：2 条 CodeStmt → code_a multi-stmt one line accepted | 通过（行为变更，§3.3） |
| 8 | TD-F-504 拒绝纯赋值 `x = 5;` | **接受**：JavaExprStmt / BinaryExpr Assign → code_a plain assign accepted | 通过（行为变更，§3.3） |
| 9 | TD-F-201：@code 未闭合 | code_a TD-F-201 unclosed block | 通过 |
| 10 | TD-F-201：行内 code 无内容 | code_a TD-F-201 inline empty | 通过 |
| 11 | TD-F-402：`#mem` 两层嵌套 | code_a TD-F-402 nested mem | 通过 |
| 12 | TD-F-402：未知 `#sys` | code_a TD-F-402 unknown sys | 通过 |
| 13 | TD-F-403：`@code` 标记 | code_a TD-F-403 marker | 通过 |

结论：**B 接受形态全接受，成立**——用例 1/2/3/9/10/11/12/13（B 接受的 8 个）
的 AST 断言一字未改，全部通过；用例 4–8（B 拒绝的 5 个）按 §3.3 转为接受，
A 黄金测试覆盖其新 AST 形态。

## 黄金文件对照

| 文件 | 变化 | 结果 |
|---|---|---|
| `tests/parser/inputs/code_b.t` + `expected/code_b.ast.txt` | **不变**（B 形态的 CodeStmt 文本与 refs 逐字相同，`try_b_shape` 兼容层保证） | 通过 |
| `tests/parser/inputs/err_code_super.t` + `expected/err_code_super.ast.txt` | 改名 `code_a_try.t` / `code_a_try.ast.txt`，期望由旧 TD-F-504 报错改为 JavaTryStmt 倾印（try-catch 已接受，文件名不再是“错误”） | 通过 |
| `tests/parser/inputs/code_a.t` + `expected/code_a.ast.txt` | **新增**：综合 @code 块（var/final、三元、`instanceof`、转换、移位、`~`、复合赋值、`++`、new/数组、链式调用、if-else 链、for 两形态、while/do-while、try 多 catch+finally、throw、匿名类、lambda 两体、生命周期覆写、return 表达式） | 通过 |

## B 的三条限制取消（§3.3，测试覆盖）

1. 同一行多条语句分号分隔即合法：`foo(); bar();`（块式）与行内
   `code foo(); bar();` 均接受（后者由行内收整行实现）。
2. return 可为任意 Java 表达式：`return;`（裸 return）与
   `return 1 + 2;` 均接受。
3. 赋值可为纯 Java 赋值：`x = 5;` 与复合赋值 `n += 3;` 均接受。

## 迁移中发现的实现问题（已修，均在 W1 提交内）

1. **复合赋值被 `parse_binary` 误吃**：`n += 3;` 里 `+` 被当成二元加法，
   随后在 `=` 处报 TD-F-201。修为 `parse_binary` 遇 `+ - * / % & | ^`
   后紧跟 `=` 时不作二元算子，交 `parse_assignment` 处理。
2. **`<<=` / `>>=` / `>>>=` 的词法切分**：词法器把第二个 `<` 与 `=`
   并成 `LessEq`（`<<=` → `Less + LessEq`），`>>=` → `Greater + GreaterEq`，
   `>>>=` → `Greater + Greater + GreaterEq`；`parse_binary` 的移位分支
   已按此切分识别并报 TD-F-504（原先按 `Less + Less + Assign` 判定，
   永远走不到）。
3. **无方法体方法声明的误判**：`native void foo();` 曾被当成表达式报
   TD-F-201。修为 `looks_like_method_decl` 的有返回类型分支接受 `)`
   后 `;`（无方法体声明），`parse_method_decl_stmt` 在 `;` 处报 TD-F-504；
   无返回类型分支仍只认 `{`，普通调用 `foo();` 不受影响。

## 未迁移 / 未覆盖

- `src/sema/code_b_resolve.cpp`（CodeStmt 的 # 引用求解）**保留不动**：
  B 形态的 CodeStmt 经 `try_b_shape` 一字不差地复现，其求解路径不变；
  两处 TD-F-504 旧文案（“第 1 阶段只接受调用表达式子集”）已随口径修订
  更新为 A 文案（码与触发条件不变，仅文案）。
- A 新形态（Java* 节点）目前只解析：sema 缺省分支静默跳过，hir 缺省
  分支失败（无诊断），降法由 W2/W3 接管（见 STAGE3-REPORT.md 的 W1 一节）。
