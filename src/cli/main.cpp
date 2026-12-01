// main.cpp — tiecc 入口：只做参数分发，不含编译逻辑。
//
// 全局约定（STAGE1-DESIGN.md §7.1）：
//   全部命令 --help 输出用法并退出码 0；未知命令/未知参数报错 CLI-001
//   （附“是否指 X？”提示）；--version 输出
//   tiecc <版本> (IR v<kIrVersion>, <git 短哈希>)。
//   退出码：0 成功；1 编译错误（有诊断）；2 用法错误；3 内部错误。
#include <iostream>
#include <string>
#include <vector>

#include "cmd_build.h"
#include "cmd_complete.h"
#include "cmd_diagnose.h"
#include "cmd_new.h"
#include "cmd_verify_apk.h"
#include "options.h"

namespace {

void printUsage() {
  std::cout << "用法：tiecc <命令> [参数]\n"
            << "命令：\n"
            << "  new         建工程（tiecc new --help）\n"
            << "  build       编原生目标（tiecc build --help）\n"
            << "  build-apk   端到端 APK（tiecc build-apk --help）\n"
            << "  diagnose    只报首错（tiecc diagnose --help）\n"
            << "  verify-apk  APK 盘上复核（tiecc verify-apk --help）\n"
            << "  complete    补全（第 1 阶段只留桩，第 4 阶段交付）\n"
            << "全局：\n"
            << "  --version   输出版本\n"
            << "  --help      输出本用法\n";
}

int printUnknownCommand(const std::string& cmd) {
  tiedirect::Diagnostic d;
  d.level = tiedirect::Diagnostic::Level::Error;
  d.code = "CLI-001";
  d.message = "未知命令：" + cmd;
  std::string sug = tiedirect::closestWord(
      cmd, {"new", "build", "build-apk", "diagnose", "verify-apk", "complete",
            "--help", "--version"});
  if (!sug.empty()) d.hint = "是否指 " + sug + "？";
  tiedirect::printDiagnostic(d, true);  // CLI-001 的“是否指”提示须默认可见（§7.1）
  return 2;
}

}  // namespace

int main(int argc, char** argv) {
  std::vector<std::string> args(argv + 1, argv + argc);
  if (args.empty()) {
    printUsage();
    return 2;
  }
  const std::string& first = args[0];
  if (first == "--version" || first == "-v") {
    std::cout << tiedirect::tieccVersionString() << "\n" << std::flush;
    return 0;
  }
  if (first == "--help" || first == "-h") {
    printUsage();
    return 0;
  }
  std::vector<std::string> rest(args.begin() + 1, args.end());
  try {
    if (first == "new") return tiedirect::runNew(rest);
    if (first == "build") return tiedirect::runBuild(rest, false);
    if (first == "build-apk") return tiedirect::runBuild(rest, true);
    if (first == "diagnose") return tiedirect::runDiagnose(rest);
    if (first == "verify-apk") return tiedirect::runVerifyApk(rest);
    if (first == "complete") return tiedirect::runComplete(rest);
    return printUnknownCommand(first);
  } catch (const std::exception& e) {
    std::cerr << "tiecc: 内部错误：" << e.what() << "\n"
              << "请报 bug，附复现文件\n"
              << std::flush;
    return 3;
  } catch (...) {
    std::cerr << "tiecc: 内部错误：未处理异常\n"
              << "请报 bug，附复现文件\n"
              << std::flush;
    return 3;
  }
}
