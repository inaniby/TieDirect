#pragma once

// @code 方案 B 解析器（设计 §1.2.3 / §2.5）：只接受调用表达式子集
// 三类形态——(a) 单个调用表达式、(b) 赋值、(c) return 调用/表达式；
// 其余形态报“暂不支持”TD-F-504，语法错误报 TD-F-201。
// 块式 @code…@end 与行内 code 都接：块内按行拆分，每行须是三类
// 形态之一，多行均为单调用表达式语句的块逐行接受、各行独立成
// 一条 CodeStmt；多行时返回包着多条 CodeStmt 的 BlockStmt。
// 第 3 阶段由 code_java.* 接管；B 的调用节点种类与 A 共用 IR 调用节点。

#include <vector>

#include "common/arena.h"
#include "common/diagnostics.h"
#include "lexer/token.h"
#include "parser/ast.h"

namespace tiedirect {

class CodeBParser {
 public:
  // 输入 @code 块的 Token 子流（块式可含首尾的 @code / @end 标记，
  // 行内为单行 Token）；输出一条 AstStmt*（单条 CodeStmt，或多行
  // 时包着多条 CodeStmt 的 BlockStmt）。
  // 非子集形态：返回 nullptr，并在 diags 记 TD-F-504“暂不支持”
  // 而非语法错误；语法错误记 TD-F-201。
  AstStmt* parse_code_block(const std::vector<Token>& tokens, Arena& arena,
                            Diagnostics& diags);
};

}  // namespace tiedirect
