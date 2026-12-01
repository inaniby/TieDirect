// cmd_diagnose.cpp — tiecc diagnose 实现（STAGE1-DESIGN.md §7.5）。
//
// 诊断顺序：文件顺序 → 文件内位置顺序；首个错误的定位即停止，不再继续
// 检查后续文件。文本模式只报首错；--json 输出 {"first_error": {...},
// "errors": [...], "error_count": N}（每条错误含 file/line/column/
// code/message 五字段）。
#include "cmd_diagnose.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <iostream>

#include "driver.h"
#include "options.h"

namespace tiedirect {
namespace {

namespace fs = std::filesystem;

void printCliError(const std::string& code, const std::string& message,
                   const std::string& hint = "") {
  Diagnostic d;
  d.level = Diagnostic::Level::Error;
  d.code = code;
  d.message = message;
  d.hint = hint;
  printDiagnostic(d, false);
}

// diagnose --json 的对象形态（§7.5）：
//   {"first_error": {...}, "errors": [...], "error_count": N}
// 每条错误含 file/line/column/code/message 五字段（hint 有则附带）。
// 不直接用 Diagnostics::to_json()：已落盘的 common 的 to_json() 返回
// bare 数组（见偏差登记 D-CLI-8），与 §7.5 的对象形态不一致。
std::string jsonEscape(const std::string& s) {
  std::string out;
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out += static_cast<char>(c);
        }
    }
  }
  return out;
}

std::string diagnosticToJson(const Diagnostic& d) {
  std::string out = "{\"file\": \"" + jsonEscape(d.file_path) +
                    "\", \"line\": " + std::to_string(d.range.begin.line) +
                    ", \"column\": " + std::to_string(d.range.begin.column) +
                    ", \"code\": \"" + jsonEscape(d.code) +
                    "\", \"message\": \"" + jsonEscape(d.message) + "\"";
  if (!d.hint.empty()) out += ", \"hint\": \"" + jsonEscape(d.hint) + "\"";
  out += "}";
  return out;
}

std::string diagnoseJson(const Diagnostics& diags) {
  std::string out = "{\"first_error\": ";
  if (!diags.has_errors()) {
    out += "null";
  } else {
    out += diagnosticToJson(diags.first_error());
  }
  out += ", \"errors\": [";
  bool first = true;
  for (const auto& d : diags.items()) {
    if (d.level != Diagnostic::Level::Error) continue;
    if (!first) out += ", ";
    first = false;
    out += diagnosticToJson(d);
  }
  out += "], \"error_count\": " + std::to_string(diags.error_count()) + "}";
  return out;
}

}  // namespace

void printDiagnoseHelp() {
  std::cout << "用法：tiecc diagnose <文件或目录> [--language zh|en] "
               "[--project <目录>] [--json] [--verbose]\n"
            << "  只做词法→解析→语义三段，只报首个错误；不产任何产物。\n"
            << "  --json 输出首错 + 全部错误清单 + 错误计数。\n";
}

int runDiagnose(const std::vector<std::string>& args) {
  std::string target;
  std::string project_dir = ".";
  std::string language;
  bool json = false;
  bool verbose = false;
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string& a = args[i];
    if (a == "--help" || a == "-h") {
      printDiagnoseHelp();
      return 0;
    } else if (a == "--json") {
      json = true;
    } else if (a == "--verbose") {
      verbose = true;
    } else if (a == "--project") {
      if (i + 1 >= args.size()) {
        printCliError("CLI-001", "--project 缺参数值", "用法：--project <目录>");
        return 2;
      }
      project_dir = args[++i];
    } else if (a == "--language") {
      if (i + 1 >= args.size()) {
        printCliError("CLI-001", "--language 缺参数值", "用法：--language zh|en");
        return 2;
      }
      language = args[++i];
    } else if (a.rfind("-", 0) == 0) {
      Diagnostic d;
      d.code = "CLI-001";
      d.message = "未知参数 " + a;
      std::string sug = closestWord(
          a, {"--language", "--project", "--json", "--verbose", "--help"});
      if (!sug.empty()) d.hint = "是否指 " + sug + "？";
      printDiagnostic(d, true);  // CLI-001 的“是否指”提示须默认可见（§7.1）
      return 2;
    } else if (target.empty()) {
      target = a;
    } else {
      printCliError("CLI-001", "diagnose 只接受一个文件或目录",
                    "用法：tiecc diagnose <文件或目录>");
      return 2;
    }
  }
  if (target.empty()) {
    printCliError("CLI-001", "diagnose 缺文件或目录",
                  "用法：tiecc diagnose <文件或目录>");
    return 2;
  }
  if (language == "en") {
    Diagnostic d;
    d.code = "TD-F-505";
    d.message = "暂不支持：英文模式（第 1 阶段只支持中文）";
    d.hint = "去掉 --language en，或改用 --language zh";
    printDiagnostic(d, false);
    return 1;
  }
  if (!language.empty() && language != "zh") {
    printCliError("CLI-033", "--language 值非法：" + language, "只接受 zh|en");
    return 2;
  }

  std::error_code ec;
  std::vector<std::string> files;
  if (fs::is_regular_file(target, ec)) {
    files.push_back(fs::absolute(target, ec).string());
  } else if (fs::is_directory(target, ec)) {
    std::vector<fs::path> found;
    for (const auto& e : fs::recursive_directory_iterator(target, ec)) {
      if (e.is_regular_file() && e.path().extension() == ".t") {
        found.push_back(e.path());
      }
    }
    std::sort(found.begin(), found.end());
    for (const auto& p : found) files.push_back(fs::absolute(p, ec).string());
    if (files.empty()) {
      printCliError("CLI-001", "目录下无 .t 文件：" + target);
      return 2;
    }
  } else {
    printCliError("CLI-001", "文件或目录不存在：" + target);
    return 2;
  }

  // 与 build 同口径：先编标准库。导入 结绳.安卓 的程序须有 活动/
  // 文本框的定义，否则基类落到内置桩、事件查不到（D-INT-11）；只编
  // 目标文件时问候程序会在 diagnose 下误报 TD-F-301。
  std::string stdlib_dir = Compilation::findStdlibDir("");
  if (!stdlib_dir.empty()) {
    std::vector<fs::path> libs;
    std::error_code ec2;
    for (const auto& e : fs::directory_iterator(stdlib_dir, ec2)) {
      if (e.is_regular_file() && e.path().extension() == ".t")
        libs.push_back(e.path());
    }
    std::sort(libs.begin(), libs.end());
    std::vector<std::string> all;
    for (const auto& p : libs) all.push_back(fs::absolute(p, ec2).string());
    for (const auto& f : files) all.push_back(f);
    files = std::move(all);
  }

  DriverOptions opts;
  ProjectConfig cfg;
  std::string cfg_error;
  if (loadProjectConfig(project_dir, cfg, cfg_error)) {
    opts.config = cfg;
  }
  opts.stdlib_dir = stdlib_dir;
  // --language 透传给 driver：由 decide_language 按 §2.6 链判定
  // （CLI 层只做值校验，不再自行报 TD-F-505）。
  opts.build.language = language;
  opts.build.project_dir = project_dir;
  // 工程默认语言为 en 时同样报 TD-F-505（与命令行 --language en 同口径）。
  if (language.empty() && cfg.language == "en") {
    Diagnostic d;
    d.code = "TD-F-505";
    d.message = "暂不支持：英文模式（第 1 阶段只支持中文）";
    d.hint = "把工程配置 language 改为 zh";
    printDiagnostic(d, false);
    return 1;
  }
  Compilation compilation(std::move(opts));
  int rc = compilation.run_diagnose(files);
  const Diagnostics& diags = compilation.diagnostics();
  if (rc == 0) {
    std::cout << "ok\n" << std::flush;
    return 0;
  }
  if (json) {
    std::cout << diagnoseJson(diags) << "\n" << std::flush;
  } else if (verbose) {
    printAllErrors(diags, true);
  } else {
    printFirstError(diags, false);
  }
  return 1;
}

}  // namespace tiedirect
