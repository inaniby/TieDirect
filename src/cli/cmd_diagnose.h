// cmd_diagnose.h — tiecc diagnose：只报首错。
#pragma once

#include <string>
#include <vector>

namespace tiedirect {

// diagnose <文件或目录> [--language zh|en] [--project <目录>] [--json]
//   [--verbose]
// 只做词法→解析→语义三段，只报首个错误；有错退出码 1，无错退出码 0
// 并输出 ok；用法错误退出码 2。不产任何产物。
int runDiagnose(const std::vector<std::string>& args);
void printDiagnoseHelp();

}  // namespace tiedirect
