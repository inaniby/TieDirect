#pragma once

// 源文件表与源码位置（设计 §1.2.1 / §2.1）。
// 行列均 1-based；列按 Unicode 码点计（一个汉字 1 列、一个 ASCII 字符
// 1 列）；SourceRange 为闭区间（begin 含首码点，end 含末码点）。
// byte_offset 只供内部使用，永不出现在诊断文本里。

#include <cstdint>
#include <string>
#include <vector>

namespace tiedirect {

struct SourceLoc {
  uint32_t file = 0;         // 源文件在本次编译中的编号（0-based，内部用）
  uint32_t line = 1;         // 1-based 行号
  uint32_t column = 1;       // 1-based 列号，按 Unicode 码点计
  uint32_t byte_offset = 0;  // 0-based 字节偏移；仅内部用

  bool operator==(const SourceLoc& other) const {
    return file == other.file && line == other.line && column == other.column &&
           byte_offset == other.byte_offset;
  }
  bool operator!=(const SourceLoc& other) const { return !(*this == other); }
};

struct SourceRange {
  SourceLoc begin;  // 含
  SourceLoc end;    // 含最后一个码点（闭区间）

  bool operator==(const SourceRange& other) const {
    return begin == other.begin && end == other.end;
  }
  bool operator!=(const SourceRange& other) const { return !(*this == other); }
};

// 构造一个单行位置区间（sema/manifest 沿用临时头的 make_range 形态）。
inline SourceRange make_range(uint32_t file, uint32_t line, uint32_t col,
                              uint32_t end_col = 0) {
  SourceRange r;
  r.begin = SourceLoc{file, line, col, 0};
  r.end = SourceLoc{file, line, end_col == 0 ? col : end_col, 0};
  return r;
}

struct SourceFile {
  uint32_t id = 0;
  std::string path;  // 工程相对路径（诊断与 #sys<source> 用此串）
  std::string text;  // UTF-8 原文（归一化不改原文）
};

// 文件 id → 路径/内容。词法器与解析器只用 id；诊断输出时由
// Diagnostics 按 id 查路径填进 Diagnostic::file_path。
class SourceTable {
 public:
  uint32_t add_file(std::string path, std::string text);
  const SourceFile* find(uint32_t id) const;
  std::string file_path(uint32_t id) const;
  size_t size() const { return files_.size(); }

 private:
  std::vector<SourceFile> files_;
};

}  // namespace tiedirect
