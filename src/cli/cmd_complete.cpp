// cmd_complete.cpp — tiecc complete 桩（STAGE1-DESIGN.md §7.6、§0.4 S-5）。
#include "cmd_complete.h"

#include <iostream>

#include "options.h"

namespace tiedirect {

void printCompleteHelp() {
  std::cout << "用法：tiecc complete --file <文件> --line <行> --column <列> "
               "[--stdin]\n"
            << "  第 1 阶段只留桩，第 4 阶段交付。\n";
}

int runComplete(const std::vector<std::string>& args) {
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string& a = args[i];
    if (a == "--help" || a == "-h") {
      printCompleteHelp();
      return 0;
    }
    if (a == "--file" || a == "--line" || a == "--column") {
      if (i + 1 >= args.size()) {
        std::cerr << "tiecc: CLI-001: " << a << " 缺参数值\n" << std::flush;
        return 2;
      }
      ++i;
      continue;
    }
    if (a == "--stdin") continue;
    if (a.rfind("-", 0) == 0) {
      Diagnostic d;
      d.code = "CLI-001";
      d.message = "未知参数 " + a;
      std::string sug = closestWord(
          a, {"--file", "--line", "--column", "--stdin", "--help"});
      if (!sug.empty()) d.hint = "是否指 " + sug + "？";
      printDiagnostic(d, true);  // CLI-001 的“是否指”提示须默认可见（§7.1）
      return 2;
    }
    std::cerr << "tiecc: CLI-001: complete 不接受位置参数：" << a << "\n"
              << std::flush;
    return 2;
  }
  std::cout << "complete: 第 4 阶段交付（当前为桩实现）\n" << std::flush;
  return 2;
}

}  // namespace tiedirect
