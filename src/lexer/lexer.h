#pragma once

// 词法器：.t 文本 → Token 流（设计 §1.2.2 / §2.1）。
// 注解 @名(参数) 的词法形态：'@' + 标识符（可含 '.' 的完整名称由
// 解析器拼接）；@code 块内容按同一套 Token 切分，由解析器收进
// CodeBParser。非法字符 / 非法全角标点报错（TD-F-101 / TD-F-102 /
// TD-F-103 / TD-F-104），记入 diags 后继续分词，返回已产部分。

#include <cstdint>
#include <string>
#include <vector>

#include "common/diagnostics.h"
#include "lexer/token.h"

namespace tiedirect {

class Lexer {
 public:
  Lexer(const std::string& source_text, uint32_t file_id, Diagnostics& diags);
  // 全量产出 Token 流（含末尾 EOF）；失败时 diags 记错并返回已产部分。
  std::vector<Token> tokenize();

 private:
  SourceLoc current_loc() const;
  // 前进一个码点，更新行列；返回该码点（非法 UTF-8 字节返回 0xFFFD
  // 占位并只前进 1 字节）。
  char32_t advance_codepoint();
  char32_t peek_codepoint(size_t byte_offset = 0) const;
  bool starts_with(const char* text) const;
  void skip_whitespace_and_comments();
  void report_lex_error(const std::string& code, const std::string& message,
                        const SourceRange& range, const std::string& hint = "");

  Token make_token(TokenKind kind, const std::string& text, const SourceLoc& begin,
                   const SourceLoc& end) const;
  Token lex_identifier_or_keyword(const SourceLoc& begin);
  Token lex_number(const SourceLoc& begin);
  Token lex_string(const SourceLoc& begin);
  Token lex_char(const SourceLoc& begin);
  Token lex_long_string(const SourceLoc& begin);
  Token lex_punct_or_operator(const SourceLoc& begin);

  const std::string& source_;
  uint32_t file_id_;
  Diagnostics& diags_;
  size_t pos_ = 0;          // 字节偏移
  uint32_t line_ = 1;       // 1-based
  uint32_t column_ = 1;     // 1-based，码点列
  SourceLoc prev_loc_;      // 最近消费的码点的起始位置（供闭区间 end 用）
};

// 字符串字面量解码：raw 含首尾双引号；支持 \" \\ \n \t \uXXXX
//（DECISIONS.md 第 19/35 条）。非法转义报 TD-F-201（设计未给
// 未闭合字符串 / 非法转义单列诊断码，复用解析错误码，见偏差登记）。
// 解码失败返回空串并已在 diags 记错。
std::string decode_string_value(const std::string& raw, Diagnostics& diags,
                                const SourceRange& range);
// 字符字面量解码：raw 含首尾单引号；支持 \' \\ \n \t。
// 成功时 ok 为真并返回码点；失败时 ok 为假并已在 diags 记错。
char32_t decode_char_value(const std::string& raw, Diagnostics& diags,
                           const SourceRange& range, bool& ok);
// 长文本 [[...]] 解码：原样保留，不转义。raw 含首尾 [[ ]]。
std::string decode_long_string_value(const std::string& raw);

}  // namespace tiedirect
