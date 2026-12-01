// cmd_complete.h — tiecc complete：第 1 阶段只留桩（第 4 阶段交付）。
#pragma once

#include <string>
#include <vector>

namespace tiedirect {

// complete --file <文件> --line <行> --column <列> [--stdin]
// 第 1 阶段桩：打印提示并退出码 2（用法错误码——命令存在但未实现，
// 退出码 2 而非 1，以示“不是编译错误，是未实现”，见 §7.6）。
int runComplete(const std::vector<std::string>& args);
void printCompleteHelp();

}  // namespace tiedirect
