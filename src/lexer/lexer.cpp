#include "lexer/lexer.h"

#include <cstdlib>

#include "common/utf8.h"
#include "lexer/keywords.h"

namespace tiedirect {

namespace {

std::string hex4(char32_t cp) {
  static const char kHex[] = "0123456789ABCDEF";
  std::string digits;
  char32_t v = cp;
  do {
    digits.push_back(kHex[v & 0xF]);
    v >>= 4;
  } while (v != 0);
  while (digits.size() < 4) digits.push_back('0');
  std::string out = "U+";
  for (auto it = digits.rbegin(); it != digits.rend(); ++it) out.push_back(*it);
  return out;
}

bool is_ascii_digit(char32_t cp) { return cp >= '0' && cp <= '9'; }
int hex_value(char32_t cp) {
  if (cp >= '0' && cp <= '9') return static_cast<int>(cp - '0');
  if (cp >= 'a' && cp <= 'f') return static_cast<int>(cp - 'a') + 10;
  if (cp >= 'A' && cp <= 'F') return static_cast<int>(cp - 'A') + 10;
  return -1;
}

}  // namespace

Lexer::Lexer(const std::string& source_text, uint32_t file_id, Diagnostics& diags)
    : source_(source_text), file_id_(file_id), diags_(diags) {
  prev_loc_.file = file_id_;
  prev_loc_.line = 1;
  prev_loc_.column = 1;
  prev_loc_.byte_offset = 0;
}

SourceLoc Lexer::current_loc() const {
  SourceLoc loc;
  loc.file = file_id_;
  loc.line = line_;
  loc.column = column_;
  loc.byte_offset = static_cast<uint32_t>(pos_);
  return loc;
}

char32_t Lexer::advance_codepoint() {
  prev_loc_ = current_loc();
  if (pos_ >= source_.size()) return 0;
  char32_t cp = 0;
  size_t len = 0;
  if (!decode_utf8(source_, pos_, cp, len)) {
    pos_ += 1;
    column_ += 1;
    return 0xFFFD;
  }
  pos_ += len;
  if (cp == '\n') {
    line_ += 1;
    column_ = 1;
  } else {
    column_ += 1;
  }
  return cp;
}

char32_t Lexer::peek_codepoint(size_t byte_offset) const {
  size_t pos = pos_ + byte_offset;
  if (pos >= source_.size()) return 0;
  char32_t cp = 0;
  size_t len = 0;
  if (!decode_utf8(source_, pos, cp, len)) return 0xFFFD;
  return cp;
}

bool Lexer::starts_with(const char* text) const {
  size_t len = std::string(text).size();
  if (pos_ + len > source_.size()) return false;
  return source_.compare(pos_, len, text) == 0;
}

void Lexer::report_lex_error(const std::string& code, const std::string& message,
                             const SourceRange& range, const std::string& hint) {
  diags_.report(Diagnostic::Level::Error, code, message, range, hint);
}

Token Lexer::make_token(TokenKind kind, const std::string& text, const SourceLoc& begin,
                        const SourceLoc& end) const {
  Token token;
  token.kind = kind;
  token.text = text;
  token.canonical_kind = kind;
  token.range.begin = begin;
  token.range.end = end;
  return token;
}

void Lexer::skip_whitespace_and_comments() {
  while (pos_ < source_.size()) {
    char32_t cp = peek_codepoint();
    if (cp == ' ' || cp == '\t' || cp == '\n') {
      advance_codepoint();
      continue;
    }
    if (cp == '\r') {
      // \r\n 统一把 \r 剥离为行尾空白（不计入列）；孤立 \r 报 TD-F-103。
      SourceLoc begin = current_loc();
      if (pos_ + 1 < source_.size() && source_[pos_ + 1] == '\n') {
        pos_ += 1;  // 跳过 \r，\n 由下一轮处理
        continue;
      }
      SourceRange range;
      range.begin = begin;
      range.end = begin;
      report_lex_error("TD-F-103", "非法换行符：孤立的回车符，请用换行符 \\n",
                       range, "把行尾改为 \\n");
      pos_ += 1;
      line_ += 1;
      column_ = 1;
      continue;
    }
    if (cp == '/' && pos_ + 1 < source_.size() &&
        (source_[pos_ + 1] == '/' || source_[pos_ + 1] == '*')) {
      if (source_[pos_ + 1] == '/') {
        // 单行注释：跳到行尾（不消费 \n）。
        while (pos_ < source_.size() && source_[pos_] != '\n') {
          advance_codepoint();
        }
        continue;
      }
      // 块注释：不嵌套；未闭合报 TD-F-201。
      SourceLoc begin = current_loc();
      advance_codepoint();  // /
      advance_codepoint();  // *
      bool closed = false;
      while (pos_ < source_.size()) {
        if (source_[pos_] == '*' && pos_ + 1 < source_.size() && source_[pos_ + 1] == '/') {
          advance_codepoint();
          advance_codepoint();
          closed = true;
          break;
        }
        advance_codepoint();
      }
      if (!closed) {
        SourceRange range;
        range.begin = begin;
        range.end = prev_loc_;
        report_lex_error("TD-F-201", "块注释未闭合，缺少 */", range,
                         "补上 */ 闭合注释");
      }
      continue;
    }
    break;
  }
}

Token Lexer::lex_identifier_or_keyword(const SourceLoc& begin) {
  size_t start_pos = pos_;
  // 首字符已确认是标识符首字符；继续消费后续字符。
  advance_codepoint();
  while (pos_ < source_.size()) {
    char32_t cp = peek_codepoint();
    if (is_ident_continue(cp)) {
      advance_codepoint();
      continue;
    }
    if (is_fullwidth_alnum(cp)) {
      // 全角字符不得进入标识符：报 TD-F-102，不静默转半角。
      SourceLoc at = current_loc();
      SourceRange range;
      range.begin = at;
      range.end = at;
      report_lex_error("TD-F-102",
                       "非法标识符字符 " + hex4(cp) + "：全角字符不得进入标识符",
                       range, "请用半角字母、数字或下划线");
      advance_codepoint();  // 跳过该字符，继续切分标识符
      continue;
    }
    break;
  }
  std::string text = source_.substr(start_pos, pos_ - start_pos);
  Token token = make_token(TokenKind::Identifier, text, begin, prev_loc_);
  std::optional<TokenKind> kind = lookup_keyword(text, LanguageTag::Zh);
  if (kind.has_value()) {
    token.kind = TokenKind::Keyword;
    token.canonical_kind = kind.value();
  }
  return token;
}

Token Lexer::lex_number(const SourceLoc& begin) {
  size_t start_pos = pos_;
  TokenKind kind = TokenKind::IntegerLiteral;
  bool is_float = false;

  if (peek_codepoint() == '0' && pos_ + 1 < source_.size() &&
      (source_[pos_ + 1] == 'x' || source_[pos_ + 1] == 'X')) {
    // 十六进制 0xFF
    advance_codepoint();  // 0
    advance_codepoint();  // x
    size_t digits_start = pos_;
    while (pos_ < source_.size() && hex_value(peek_codepoint()) >= 0) {
      advance_codepoint();
    }
    if (pos_ == digits_start) {
      SourceRange range;
      range.begin = begin;
      range.end = prev_loc_;
      report_lex_error("TD-F-201", "十六进制字面量缺少数字", range,
                       "在 0x 后写出十六进制数字，如 0xFF");
    }
  } else {
    // 十进制 / 八进制
    bool leading_zero = peek_codepoint() == '0';
    bool is_octal = false;
    size_t first_digit_pos = pos_;
    while (pos_ < source_.size() && is_ascii_digit(peek_codepoint())) {
      advance_codepoint();
    }
    if (leading_zero && pos_ > first_digit_pos + 1) {
      // 0 开头且多于一位：检查 8/9（TD-F-104）与八进制。
      std::string digits = source_.substr(first_digit_pos, pos_ - first_digit_pos);
      bool bad_octal = false;
      bool all_octal = true;
      for (char c : digits) {
        if (c == '8' || c == '9') bad_octal = true;
        if (c < '0' || c > '7') all_octal = false;
      }
      if (bad_octal) {
        SourceRange range;
        range.begin = begin;
        range.end = prev_loc_;
        report_lex_error("TD-F-104",
                         "0 开头的数字后出现 8 或 9：八进制字面量不能含 8/9", range,
                         "去掉前导 0 写十进制，或改写为合法八进制");
      } else if (all_octal) {
        is_octal = true;
      }
      (void)is_octal;
    }
    // 小数部分：'.' 后须跟数字，否则 '.' 留给字段访问。
    if (pos_ < source_.size() && source_[pos_] == '.' && pos_ + 1 < source_.size() &&
        is_ascii_digit(static_cast<unsigned char>(source_[pos_ + 1]))) {
      is_float = true;
      advance_codepoint();  // .
      while (pos_ < source_.size() && is_ascii_digit(peek_codepoint())) {
        advance_codepoint();
      }
    }
    // 指数部分
    if (pos_ < source_.size() && (source_[pos_] == 'e' || source_[pos_] == 'E')) {
      size_t save_pos = pos_;
      uint32_t save_line = line_;
      uint32_t save_col = column_;
      SourceLoc save_prev = prev_loc_;
      advance_codepoint();  // e
      if (pos_ < source_.size() && (source_[pos_] == '+' || source_[pos_] == '-')) {
        advance_codepoint();
      }
      if (pos_ < source_.size() && is_ascii_digit(peek_codepoint())) {
        is_float = true;
        while (pos_ < source_.size() && is_ascii_digit(peek_codepoint())) {
          advance_codepoint();
        }
      } else {
        // 不是合法指数：回退，e 留给后续分词。
        pos_ = save_pos;
        line_ = save_line;
        column_ = save_col;
        prev_loc_ = save_prev;
      }
    }
  }
  // 后缀：L 长整数 / F 单精度
  if (pos_ < source_.size() && (source_[pos_] == 'L' || source_[pos_] == 'l')) {
    kind = TokenKind::LongLiteral;
    advance_codepoint();
  } else if (pos_ < source_.size() && (source_[pos_] == 'F' || source_[pos_] == 'f')) {
    kind = TokenKind::FloatLiteral;
    advance_codepoint();
  } else if (is_float) {
    kind = TokenKind::DoubleLiteral;
  }
  std::string text = source_.substr(start_pos, pos_ - start_pos);
  return make_token(kind, text, begin, prev_loc_);
}

Token Lexer::lex_string(const SourceLoc& begin) {
  size_t start_pos = pos_;
  advance_codepoint();  // 开 "
  bool closed = false;
  while (pos_ < source_.size()) {
    char32_t cp = peek_codepoint();
    if (cp == '"') {
      advance_codepoint();
      closed = true;
      break;
    }
    if (cp == '\n' || cp == '\r') break;  // 行内未闭合
    if (cp == '\\') {
      // 转义：跳过反斜杠与下一码点（合法性由 decode_string_value 校验；
      // @code 内的 Java 字符串允许 \" \\ \n \t \r \' 等更多转义，
      // 词法器不拦截）。
      advance_codepoint();
      if (pos_ < source_.size()) advance_codepoint();
      continue;
    }
    advance_codepoint();
  }
  std::string text = source_.substr(start_pos, pos_ - start_pos);
  Token token = make_token(TokenKind::StringLiteral, text, begin, prev_loc_);
  if (!closed) {
    SourceRange range;
    range.begin = begin;
    range.end = prev_loc_;
    report_lex_error("TD-F-201", "字符串未闭合，缺少 \"", range, "补上 \" 闭合字符串");
  }
  return token;
}

Token Lexer::lex_char(const SourceLoc& begin) {
  size_t start_pos = pos_;
  advance_codepoint();  // 开 '
  bool closed = false;
  while (pos_ < source_.size()) {
    char32_t cp = peek_codepoint();
    if (cp == '\'') {
      advance_codepoint();
      closed = true;
      break;
    }
    if (cp == '\n' || cp == '\r') break;
    if (cp == '\\') {
      advance_codepoint();
      if (pos_ < source_.size()) advance_codepoint();
      continue;
    }
    advance_codepoint();
  }
  std::string text = source_.substr(start_pos, pos_ - start_pos);
  Token token = make_token(TokenKind::CharLiteral, text, begin, prev_loc_);
  if (!closed) {
    SourceRange range;
    range.begin = begin;
    range.end = prev_loc_;
    report_lex_error("TD-F-201", "字符字面量未闭合，缺少 '", range, "补上 ' 闭合字符");
  }
  return token;
}

Token Lexer::lex_long_string(const SourceLoc& begin) {
  size_t start_pos = pos_;
  advance_codepoint();  // [
  advance_codepoint();  // [
  bool closed = false;
  while (pos_ < source_.size()) {
    if (source_[pos_] == ']' && pos_ + 1 < source_.size() && source_[pos_ + 1] == ']') {
      advance_codepoint();
      advance_codepoint();
      closed = true;
      break;
    }
    advance_codepoint();  // 长文本可跨行，不转义
  }
  std::string text = source_.substr(start_pos, pos_ - start_pos);
  Token token = make_token(TokenKind::LongStringLiteral, text, begin, prev_loc_);
  if (!closed) {
    SourceRange range;
    range.begin = begin;
    range.end = prev_loc_;
    report_lex_error("TD-F-201", "长文本未闭合，缺少 ]]", range, "补上 ]] 闭合长文本");
  }
  return token;
}

Token Lexer::lex_punct_or_operator(const SourceLoc& begin) {
  auto single = [&](TokenKind kind, const char* text, size_t bytes) {
    advance_codepoint();
    (void)bytes;
    return make_token(kind, text, begin, prev_loc_);
  };
  char c = source_[pos_];
  char next = pos_ + 1 < source_.size() ? source_[pos_ + 1] : '\0';
  char next2 = pos_ + 2 < source_.size() ? source_[pos_ + 2] : '\0';
  switch (c) {
    case '@': return single(TokenKind::At, "@", 1);
    case '#': return single(TokenKind::Hash, "#", 1);
    case '$': return single(TokenKind::Dollar, "$", 1);
    case '.':
      if (next == '.' && next2 == '.') {
        advance_codepoint();
        advance_codepoint();
        advance_codepoint();
        return make_token(TokenKind::Ellipsis, "...", begin, prev_loc_);
      }
      return single(TokenKind::Dot, ".", 1);
    case ',': return single(TokenKind::Comma, ",", 1);
    case ':': return single(TokenKind::Colon, ":", 1);
    case ';': return single(TokenKind::Semicolon, ";", 1);
    case '(': return single(TokenKind::LParen, "(", 1);
    case ')': return single(TokenKind::RParen, ")", 1);
    case '[': return single(TokenKind::LBracket, "[", 1);
    case ']': return single(TokenKind::RBracket, "]", 1);
    case '{': return single(TokenKind::LBrace, "{", 1);
    case '}': return single(TokenKind::RBrace, "}", 1);
    case '=':
      if (next == '=') {
        advance_codepoint();
        advance_codepoint();
        return make_token(TokenKind::Equal, "==", begin, prev_loc_);
      }
      return single(TokenKind::Assign, "=", 1);
    case '!':
      if (next == '=') {
        advance_codepoint();
        advance_codepoint();
        return make_token(TokenKind::NotEqual, "!=", begin, prev_loc_);
      }
      return single(TokenKind::Bang, "!", 1);
    case '<':
      if (next == '=' && next2 == '>') {
        advance_codepoint();
        advance_codepoint();
        advance_codepoint();
        return make_token(TokenKind::Swap, "<=>", begin, prev_loc_);
      }
      if (next == '<' && next2 != '=') {
        // `<<` 移位（第 4 阶段 Q_rsqrt）；`<<=` 仍分词为 < + <=
        //（不引入复合赋值，解析按比较报错，与现状一致）。
        advance_codepoint();
        advance_codepoint();
        return make_token(TokenKind::ShiftLeft, "<<", begin, prev_loc_);
      }
      if (next == '=') {
        advance_codepoint();
        advance_codepoint();
        return make_token(TokenKind::LessEq, "<=", begin, prev_loc_);
      }
      return single(TokenKind::Less, "<", 1);
    case '>':
      if (next == '>' && next2 != '=') {
        // `>>` 移位（第 4 阶段 Q_rsqrt）；`>>=` 仍分词为 > + >=；
        // `>>>` 分词为 >> + >，供 @code 的 peek 逻辑认 ShrU。
        advance_codepoint();
        advance_codepoint();
        return make_token(TokenKind::ShiftRight, ">>", begin, prev_loc_);
      }
      if (next == '=') {
        advance_codepoint();
        advance_codepoint();
        return make_token(TokenKind::GreaterEq, ">=", begin, prev_loc_);
      }
      return single(TokenKind::Greater, ">", 1);
    case '+': return single(TokenKind::Plus, "+", 1);
    case '-':
      if (next == '>') {
        advance_codepoint();
        advance_codepoint();
        return make_token(TokenKind::Arrow, "->", begin, prev_loc_);
      }
      return single(TokenKind::Minus, "-", 1);
    case '*': return single(TokenKind::Star, "*", 1);
    case '/': return single(TokenKind::Slash, "/", 1);
    case '%': return single(TokenKind::Percent, "%", 1);
    case '^': return single(TokenKind::Caret, "^", 1);
    case '&':
      if (next == '&') {
        advance_codepoint();
        advance_codepoint();
        Token token = make_token(TokenKind::Keyword, "&&", begin, prev_loc_);
        token.canonical_kind = TokenKind::KwAnd;
        return token;
      }
      return single(TokenKind::Amp, "&", 1);
    case '|':
      if (next == '|') {
        advance_codepoint();
        advance_codepoint();
        Token token = make_token(TokenKind::Keyword, "||", begin, prev_loc_);
        token.canonical_kind = TokenKind::KwOr;
        return token;
      }
      return single(TokenKind::Pipe, "|", 1);
    case '?': return single(TokenKind::Question, "?", 1);
    case '~': return single(TokenKind::Tilde, "~", 1);
    default: break;
  }
  // 不应到达：调用方已排除其他分支。
  return single(TokenKind::Bang, "!", 1);
}

std::vector<Token> Lexer::tokenize() {
  std::vector<Token> tokens;
  // 跳过 UTF-8 BOM（EF BB BF）。
  if (source_.size() >= 3 && static_cast<unsigned char>(source_[0]) == 0xEF &&
      static_cast<unsigned char>(source_[1]) == 0xBB &&
      static_cast<unsigned char>(source_[2]) == 0xBF) {
    pos_ = 3;
  }
  while (true) {
    skip_whitespace_and_comments();
    if (pos_ >= source_.size()) break;
    SourceLoc begin = current_loc();
    char32_t cp = peek_codepoint();
    if (cp == '"') {
      tokens.push_back(lex_string(begin));
      continue;
    }
    if (cp == '\'') {
      tokens.push_back(lex_char(begin));
      continue;
    }
    if (cp == '[' && pos_ + 1 < source_.size() && source_[pos_ + 1] == '[') {
      tokens.push_back(lex_long_string(begin));
      continue;
    }
    if (is_ascii_digit(cp)) {
      tokens.push_back(lex_number(begin));
      continue;
    }
    if (is_ident_start(cp)) {
      tokens.push_back(lex_identifier_or_keyword(begin));
      continue;
    }
    if (is_fullwidth_alnum(cp)) {
      // 独立出现的全角字母/数字：非法标识符字符 TD-F-102。
      SourceRange range;
      range.begin = begin;
      range.end = begin;
      report_lex_error("TD-F-102",
                       "非法标识符字符 " + hex4(cp) + "：全角字符不得进入标识符",
                       range, "请用半角字母、数字或下划线");
      advance_codepoint();
      continue;
    }
    if (std::optional<char> normalized = normalize_fullwidth_punct(cp)) {
      // 全角标点归一化：只发生在标点分词位置。
      advance_codepoint();
      TokenKind kind = *normalized == ',' ? TokenKind::Comma : TokenKind::Colon;
      Token token = make_token(kind, std::string(1, *normalized), begin, prev_loc_);
      tokens.push_back(token);
      continue;
    }
    if (cp < 0x80) {
      tokens.push_back(lex_punct_or_operator(begin));
      continue;
    }
    // 其余非 ASCII 字符：不支持的源码字符 TD-F-101。
    {
      SourceRange range;
      range.begin = begin;
      range.end = begin;
      report_lex_error("TD-F-101",
                       "不支持的源码字符 " + hex4(cp) +
                           "：全角标点只允许 ，/、/： 三处归一化，其余请用半角标点",
                       range, "把该字符改为对应的半角标点");
      advance_codepoint();
      continue;
    }
  }
  Token eof;
  eof.kind = TokenKind::EndOfFile;
  eof.canonical_kind = TokenKind::EndOfFile;
  eof.text = "";
  eof.range.begin = current_loc();
  eof.range.end = current_loc();
  tokens.push_back(eof);
  return tokens;
}

namespace {

// 解码一个 \uXXXX 转义；pos 指向 'u' 之后的首个十六进制位。
// 成功返回码点并把 pos 移到 4 位之后；失败返回 false。
bool decode_unicode_escape(const std::string& raw, size_t& pos, char32_t& cp) {
  if (pos + 4 > raw.size()) return false;
  uint32_t value = 0;
  for (int i = 0; i < 4; ++i) {
    int digit = hex_value(static_cast<unsigned char>(raw[pos + static_cast<size_t>(i)]));
    if (digit < 0) return false;
    value = (value << 4) | static_cast<uint32_t>(digit);
  }
  pos += 4;
  cp = static_cast<char32_t>(value);
  return true;
}

}  // namespace

std::string decode_string_value(const std::string& raw, Diagnostics& diags,
                                const SourceRange& range) {
  std::string out;
  if (raw.size() < 2 || raw.front() != '"' || raw.back() != '"') {
    diags.report(Diagnostic::Level::Error, "TD-F-201", "字符串字面量形态错误", range,
                 "字符串须以双引号包裹");
    return out;
  }
  size_t i = 1;
  size_t end = raw.size() - 1;
  while (i < end) {
    char c = raw[i];
    if (c != '\\') {
      out.push_back(c);
      ++i;
      continue;
    }
    ++i;  // 跳过反斜杠
    if (i >= end) break;
    char esc = raw[i];
    ++i;
    switch (esc) {
      case '"': out.push_back('"'); break;
      case '\\': out.push_back('\\'); break;
      case 'n': out.push_back('\n'); break;
      case 't': out.push_back('\t'); break;
      case 'u': {
        char32_t cp = 0;
        if (!decode_unicode_escape(raw, i, cp)) {
          diags.report(Diagnostic::Level::Error, "TD-F-201",
                       "字符串转义无效：\\u 后须跟 4 位十六进制数字", range,
                       "写成 \\uXXXX，如 \\u4F60");
          return std::string();
        }
        if (cp >= 0xD800 && cp <= 0xDBFF) {
          // 高代理：须紧跟 \uDC00–\uDFFF 低代理。
          if (i + 6 <= end && raw[i] == '\\' && raw[i + 1] == 'u') {
            size_t save = i;
            i += 2;
            char32_t low = 0;
            if (decode_unicode_escape(raw, i, low) && low >= 0xDC00 && low <= 0xDFFF) {
              char32_t combined =
                  0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
              out += encode_utf8(combined);
              break;
            }
            i = save;
          }
          diags.report(Diagnostic::Level::Error, "TD-F-201",
                       "字符串转义无效：孤立的高代理 \\u" +
                           std::string(raw.substr(i - 4, 4)),
                       range, "高代理须配对低代理 \\uDC00–\\uDFFF");
          return std::string();
        }
        if (cp >= 0xDC00 && cp <= 0xDFFF) {
          diags.report(Diagnostic::Level::Error, "TD-F-201",
                       "字符串转义无效：孤立的低代理", range,
                       "低代理须跟在高代理之后");
          return std::string();
        }
        out += encode_utf8(cp);
        break;
      }
      default: {
        diags.report(Diagnostic::Level::Error, "TD-F-201",
                     std::string("字符串转义无效：\\") + esc, range,
                     "双引号字符串只支持 \\\" \\\\ \\n \\t \\uXXXX");
        return std::string();
      }
    }
  }
  return out;
}

char32_t decode_char_value(const std::string& raw, Diagnostics& diags,
                           const SourceRange& range, bool& ok) {
  ok = false;
  if (raw.size() < 2 || raw.front() != '\'' || raw.back() != '\'') {
    diags.report(Diagnostic::Level::Error, "TD-F-201", "字符字面量形态错误", range,
                 "字符须以单引号包裹");
    return 0;
  }
  std::string inner = raw.substr(1, raw.size() - 2);
  char32_t cp = 0;
  if (inner.size() >= 2 && inner[0] == '\\') {
    char esc = inner[1];
    switch (esc) {
      case '\'': cp = '\''; break;
      case '\\': cp = '\\'; break;
      case 'n': cp = '\n'; break;
      case 't': cp = '\t'; break;
      default:
        diags.report(Diagnostic::Level::Error, "TD-F-201",
                     std::string("字符转义无效：\\") + esc, range,
                     "字符字面量只支持 \\' \\\\ \\n \\t");
        return 0;
    }
    if (inner.size() != 2) {
      diags.report(Diagnostic::Level::Error, "TD-F-201",
                   "字符字面量只能含一个字符", range, "只写一个字符，如 'A'");
      return 0;
    }
  } else {
    size_t len = 0;
    if (!decode_utf8(inner, 0, cp, len) || len != inner.size()) {
      diags.report(Diagnostic::Level::Error, "TD-F-201",
                   "字符字面量只能含一个字符", range, "只写一个字符，如 'A'");
      return 0;
    }
  }
  ok = true;
  return cp;
}

std::string decode_long_string_value(const std::string& raw) {
  // 长文本 [[...]] 不支持转义，原样保留。
  if (raw.size() >= 4 && raw[0] == '[' && raw[1] == '[' && raw[raw.size() - 2] == ']' &&
      raw[raw.size() - 1] == ']') {
    return raw.substr(2, raw.size() - 4);
  }
  return raw;
}

}  // namespace tiedirect
