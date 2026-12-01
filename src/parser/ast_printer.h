#pragma once

// AST 文本倾印（设计 §1.2.3）：测试黄金文件用，不参与编译。
// 输出为确定性缩进树，每行“节点名：值”；位置信息不输出
//（黄金文件比对只关心结构与内容，不比对行列）。

#include <string>

#include "parser/ast.h"

namespace tiedirect {

std::string print_ast(const AstCompilationUnit* unit);
void print_ast(const AstCompilationUnit* unit, std::string& out);

}  // namespace tiedirect
