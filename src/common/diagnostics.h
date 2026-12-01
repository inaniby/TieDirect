#pragma once

// 诊断收集器：错误/警告的统一形态、首错模式、JSON 序列化
//（供 diagnose 与 IDE 复用；设计 §1.2.1 / §0.5）。
//
// 终端格式：<文件>:<行>:<列>: <错误码> <文案>，下一行缩进
// `hint: <提示>`（有 hint 时）；行列 1-based、码点列。
// 级别只有 Error 与 Warning 两种（前端一期只产 Error）。
// 解析失败只报首错；语义分析收集全部错误清单并单独标出首错。

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "common/source_table.h"

namespace tiedirect {

struct Diagnostic {
  enum class Level { Error, Warning };
  Level level = Level::Error;
  std::string code;     // 如 TD-F-101
  std::string message;  // 文案：只报一个问题，含“应如何改”的提示
  SourceRange range;
  std::string file_path;  // 工程相对路径
  std::string hint;       // 补充提示（可空）；设计 §0.5 要求输出 hint 行
};

class Diagnostics {
 public:
  // 按值上报一条已填好的诊断；file_path 为空时按 range.begin.file
  // 查已登记的路径自动补齐。
  void report(Diagnostic d);
  // 便捷上报：file_path 同样自动补齐。
  void report(Diagnostic::Level level, std::string code, std::string message,
              SourceRange range, std::string hint = "");

  // 集成便利方法：sema/hir/ir 内部沿用 error(code,msg,range[,file]) /
  // warning(...) 形态（与临时头一致的调用面）；file_path 为空时按
  // range.begin.file 查登记表自动补齐（同 report(Diagnostic)）。
  void error(const std::string& code, const std::string& message,
             const SourceRange& range, const std::string& file_path = "") {
    Diagnostic d;
    d.level = Diagnostic::Level::Error;
    d.code = code;
    d.message = message;
    d.range = range;
    d.file_path = file_path;
    report(d);
  }
  void warning(const std::string& code, const std::string& message,
               const SourceRange& range, const std::string& file_path = "") {
    Diagnostic d;
    d.level = Diagnostic::Level::Warning;
    d.code = code;
    d.message = message;
    d.range = range;
    d.file_path = file_path;
    report(d);
  }
  // 全部诊断的别名（与 items() 同义）。
  const std::vector<Diagnostic>& all() const { return items(); }

  // 登记文件 id → 路径，供 report() 自动补 file_path。
  void set_file_path(uint32_t file_id, std::string path);
  std::string file_path_for(uint32_t file_id) const;

  bool has_errors() const;
  size_t error_count() const;
  // 首错模式：返回首条 Error；无错误时返回 code 为空的静态诊断。
  const Diagnostic& first_error() const;
  // 全部错误清单 JSON（数组，含 level/code/message/file/line/column/hint）。
  std::string to_json() const;

  const std::vector<Diagnostic>& items() const { return items_; }
  size_t size() const { return items_.size(); }
  // 回退到指定条数（供解析器试探性解析失败后撤销已记诊断）。
  void truncate_to(size_t n);

 private:
  std::vector<Diagnostic> items_;
  std::vector<std::pair<uint32_t, std::string>> file_paths_;
  static const Diagnostic kNoError;
};

}  // namespace tiedirect
