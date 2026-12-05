#pragma once

// @code 方案 A 解析器（第 3 阶段 W1，设计 §3.2/§3.3/§3.8）：
// Java 子集递归下降解析器（与主解析器同一风格）。
// 输入为 @code 块的 Token 子流（块式含首尾的 @code / @end 标记，
// 行内为单行 Token）；输出一条 AstStmt*（单条语句，或多条时包着
// 各语句的 BlockStmt；B 的三类形态仍产 CodeStmt，与 B 的 AST 一字
// 不差——B 形态判定见 code_a.cpp 的 try_b_shape）。
// 词法器沿用同一套 Token 切分，不另起词法器；Java 关键字走独立的
// 关键字表，不与结绳关键字注册表混用。
// 诊断：超子集形态报 TD-F-504（A 口径，整块 @code 的 SourceRange；
// 行内 code 取该行范围）；语法错误报 TD-F-201；# 引用形态错误报
// TD-F-402（沿用 B 的 extract_refs 语义）；匿名类/lambda 超边界报
// TD-F-510；var 无初始化器报 TD-F-512；TD-F-505 不拆分、不启用
// （设计附录 A 的 TD-F-505/506/507/508 暂定码与现存码冲突，见报告）。
// 生命周期覆写解析层只做形态接受（签名/重复/归属由 W2 的 TD-F-511 检查）。

#include <vector>

#include "common/arena.h"
#include "common/diagnostics.h"
#include "lexer/token.h"
#include "parser/ast.h"

namespace tiedirect {

class CodeAParser {
 public:
  // 解析 @code 块（语句位置）。失败返回 nullptr 且 diags 已记首错。
  AstStmt* parse_code_block(const std::vector<Token>& tokens, Arena& arena,
                            Diagnostics& diags);
  // 解析行内 code 值位置的单个 Java 表达式（= code …）。
  // B 形态产 CodeExpr（CallExpr/Assign/ReturnCall，与 B 一致）；
  // 其余 Java 表达式产 CodeExpr/JavaExpr（解析接受，降法待 W2/W3）。
  // 失败返回 nullptr 且 diags 已记首错。
  CodeExpr* parse_code_expr(const std::vector<Token>& tokens, Arena& arena,
                            Diagnostics& diags);
};

}  // namespace tiedirect
