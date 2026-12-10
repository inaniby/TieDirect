#include "parser/parser.h"

#include <cstdint>
#include <cstdlib>
#include <utility>

#include "lexer/lexer.h"
#include "parser/code_a.h"

namespace tiedirect {

namespace {

// 表达式优先级表（设计 §2.7.1）。
int binary_precedence(TokenKind kind, TokenKind canonical_kind) {
  if (kind == TokenKind::Assign || kind == TokenKind::Swap) return 10;
  if (canonical_kind == TokenKind::KwOr) return 20;
  if (canonical_kind == TokenKind::KwAnd) return 30;
  if (kind == TokenKind::Pipe || kind == TokenKind::Amp || kind == TokenKind::Caret) {
    return 40;
  }
  if (kind == TokenKind::Equal || kind == TokenKind::NotEqual) return 50;
  if (kind == TokenKind::Less || kind == TokenKind::Greater ||
      kind == TokenKind::LessEq || kind == TokenKind::GreaterEq ||
      kind == TokenKind::Question) {
    return 60;
  }
  // 第 4 阶段 Q_rsqrt（S4-Q-1(a)）：移位 65，比较 60 与加法 70 之间
  //（C/Java 同款；`a << b + c` = `a << (b + c)`）。
  if (kind == TokenKind::ShiftLeft || kind == TokenKind::ShiftRight) {
    return 65;
  }
  if (kind == TokenKind::Plus || kind == TokenKind::Minus) return 70;
  if (kind == TokenKind::Star || kind == TokenKind::Slash || kind == TokenKind::Percent) {
    return 80;
  }
  if (kind == TokenKind::Colon) return 90;  // 显式转换
  if (canonical_kind == TokenKind::KwBelongs) return 90;
  return -1;
}

BinaryOp binary_op_for(TokenKind kind, TokenKind canonical_kind) {
  if (kind == TokenKind::Assign) return BinaryOp::Assign;
  if (kind == TokenKind::Swap) return BinaryOp::Swap;
  if (canonical_kind == TokenKind::KwOr) return BinaryOp::Or;
  if (canonical_kind == TokenKind::KwAnd) return BinaryOp::And;
  if (kind == TokenKind::Pipe) return BinaryOp::BitOr;
  if (kind == TokenKind::Amp) return BinaryOp::BitAnd;
  if (kind == TokenKind::Caret) return BinaryOp::BitXor;
  if (kind == TokenKind::Equal) return BinaryOp::Eq;
  if (kind == TokenKind::NotEqual) return BinaryOp::Ne;
  if (kind == TokenKind::Less) return BinaryOp::Lt;
  if (kind == TokenKind::Greater) return BinaryOp::Gt;
  if (kind == TokenKind::LessEq) return BinaryOp::Le;
  if (kind == TokenKind::GreaterEq) return BinaryOp::Ge;
  if (kind == TokenKind::ShiftLeft) return BinaryOp::Shl;
  if (kind == TokenKind::ShiftRight) return BinaryOp::Shr;
  if (kind == TokenKind::Question) return BinaryOp::Question;
  if (kind == TokenKind::Plus) return BinaryOp::Add;
  if (kind == TokenKind::Minus) return BinaryOp::Sub;
  if (kind == TokenKind::Star) return BinaryOp::Mul;
  if (kind == TokenKind::Slash) return BinaryOp::Div;
  return BinaryOp::Mod;
}

bool is_operator_name_token(TokenKind kind) {
  switch (kind) {
    case TokenKind::Assign:
    case TokenKind::Equal:
    case TokenKind::NotEqual:
    case TokenKind::Less:
    case TokenKind::Greater:
    case TokenKind::LessEq:
    case TokenKind::GreaterEq:
    case TokenKind::Question:
    case TokenKind::Plus:
    case TokenKind::Minus:
    case TokenKind::Star:
    case TokenKind::Slash:
    case TokenKind::Percent:
    case TokenKind::Caret:
      return true;
    default:
      return false;
  }
}

int64_t parse_int_value(const std::string& text, bool& is_long) {
  std::string s = text;
  is_long = false;
  if (!s.empty() && (s.back() == 'L' || s.back() == 'l')) {
    is_long = true;
    s.pop_back();
  }
  int base = 10;
  size_t i = 0;
  if (s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
    base = 16;
    i = 2;
  } else if (s.size() > 1 && s[0] == '0') {
    base = 8;
    i = 1;
  }
  uint64_t value = 0;
  bool overflow = false;
  for (; i < s.size(); ++i) {
    char c = s[i];
    int digit = -1;
    if (c >= '0' && c <= '9') digit = c - '0';
    if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
    if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
    if (digit < 0 || digit >= base) break;
    if (value > (UINT64_MAX - static_cast<uint64_t>(digit)) /
                    static_cast<uint64_t>(base)) {
      overflow = true;
    } else {
      value = value * static_cast<uint64_t>(base) + static_cast<uint64_t>(digit);
    }
  }
  if (overflow) return INT64_MAX;
  return static_cast<int64_t>(value);
}

// 在 Token 切片内找顶层（括号深度 0）的指定种；返回下标或 -1。
// 注意：先判匹配再更新深度，否则要找的种本身是括号时永远匹配不到。
int find_top_level(const std::vector<Token>& slice, TokenKind kind) {
  int depth = 0;
  for (size_t i = 0; i < slice.size(); ++i) {
    TokenKind k = slice[i].kind;
    if (depth == 0 && k == kind) {
      return static_cast<int>(i);
    }
    if (k == TokenKind::LParen || k == TokenKind::LBracket || k == TokenKind::LBrace) {
      ++depth;
    } else if (k == TokenKind::RParen || k == TokenKind::RBracket ||
               k == TokenKind::RBrace) {
      --depth;
    }
  }
  return -1;
}

// 按顶层逗号切分 Token 切片。
std::vector<std::vector<Token>> split_top_level_commas(const std::vector<Token>& slice) {
  std::vector<std::vector<Token>> parts;
  std::vector<Token> current;
  int depth = 0;
  for (const Token& token : slice) {
    TokenKind k = token.kind;
    if (k == TokenKind::LParen || k == TokenKind::LBracket || k == TokenKind::LBrace) {
      ++depth;
    } else if (k == TokenKind::RParen || k == TokenKind::RBracket ||
               k == TokenKind::RBrace) {
      --depth;
    }
    if (depth == 0 && k == TokenKind::Comma) {
      parts.push_back(current);
      current.clear();
    } else {
      current.push_back(token);
    }
  }
  parts.push_back(current);
  return parts;
}

}  // namespace

Parser::Parser(std::vector<Token> tokens, Arena& arena, Diagnostics& diags)
    : tokens_(std::move(tokens)), arena_(arena), diags_(diags) {
  if (tokens_.empty()) {
    Token eof;
    tokens_.push_back(eof);
  }
}

const Token& Parser::peek(size_t k) const {
  size_t index = pos_ + k;
  if (index >= tokens_.size()) index = tokens_.size() - 1;
  return tokens_[index];
}

bool Parser::at_eof() const { return current().kind == TokenKind::EndOfFile; }
bool Parser::check(TokenKind kind) const { return current().kind == kind; }
bool Parser::check_kw(TokenKind kw) const { return current().canonical_kind == kw; }

bool Parser::match(TokenKind kind) {
  if (!check(kind)) return false;
  advance();
  return true;
}

bool Parser::match_kw(TokenKind kw) {
  if (!check_kw(kw)) return false;
  advance();
  return true;
}

const Token& Parser::advance() {
  const Token& token = tokens_[pos_];
  if (pos_ + 1 < tokens_.size()) ++pos_;
  return token;
}

const Token& Parser::prev() const {
  return tokens_[pos_ == 0 ? 0 : pos_ - 1];
}

std::string Parser::describe_current() const {
  const Token& token = current();
  if (token.kind == TokenKind::EndOfFile) return "文件结束";
  if (token.kind == TokenKind::Keyword) {
    return "关键字“" + token.text + "”";
  }
  if (token.kind == TokenKind::Identifier) {
    return "标识符“" + token.text + "”";
  }
  return "“" + token.text + "”";
}

void Parser::fail(const std::string& code, const std::string& message,
                  const SourceRange& range, const std::string& hint) {
  diags_.report(Diagnostic::Level::Error, code, message, range, hint);
  throw ParseAbort{};
}

void Parser::fail_at_current(const std::string& code, const std::string& message,
                             const std::string& hint) {
  fail(code, message, current().range, hint);
}

const Token& Parser::expect(TokenKind kind, const std::string& what) {
  if (!check(kind)) {
    fail_at_current("TD-F-201", "期望 " + what + "，实际为 " + describe_current(),
                    "检查该位置的写法");
  }
  return advance();
}

void Parser::consume_close_angle() {
  // 嵌套泛型闭合 `>>`：词法器把两个 `>` 并成一个 ShiftRight Token；
  // 类型位置期望单个 `>` 时，消费其中一个，另一个记为待用——紧接着
  // 的外层闭合直接取待用值，不再读 Token（C++11 同款拆分）。
  // 唯一调用点是 parse_type_ref 与 parse_class_decl 的泛型闭合；
  // 闭合之间的可空 `?` / 数组 `[]` 不消费 `>`，待用值不会漏到别处。
  if (pending_greater_ > 0) {
    --pending_greater_;
    return;
  }
  if (current().kind == TokenKind::ShiftRight) {
    advance();
    pending_greater_ = 1;
    return;
  }
  expect(TokenKind::Greater, ">");
}

const Token& Parser::expect_kw(TokenKind kw, const std::string& what) {
  if (!check_kw(kw)) {
    fail_at_current("TD-F-201", "期望 " + what + "，实际为 " + describe_current(),
                    "检查该位置的写法");
  }
  return advance();
}

const Token& Parser::expect_identifier(const std::string& what) {
  if (current().kind != TokenKind::Identifier) {
    fail_at_current("TD-F-201", "期望 " + what + "，实际为 " + describe_current(),
                    "名字须为标识符，不能是关键字");
  }
  return advance();
}

SourceRange Parser::range_from(const Token& begin, const Token& end) const {
  SourceRange range;
  range.begin = begin.range.begin;
  range.end = end.range.end;
  return range;
}

SourceRange Parser::range_from(const SourceLoc& begin, const SourceLoc& end) const {
  SourceRange range;
  range.begin = begin;
  range.end = end;
  return range;
}

AstCompilationUnit* Parser::parse() {
  try {
    return parse_source_file();
  } catch (const ParseAbort&) {
    return nullptr;
  }
}

bool Parser::is_english_keyword_spelling(const std::string& text) {
  static const char* kEnglishKeywords[] = {
      "class", "interface", "if", "else", "for", "while", "do", "switch", "case",
      "return", "void", "int", "long", "float", "double", "boolean", "char", "byte",
      "short", "true", "false", "null", "new", "this", "super", "extends",
      "implements", "public", "private", "protected", "static", "final", "var",
      "function", "enum", "try", "catch", "throw", "throws", "package", "import",
  };
  for (const char* keyword : kEnglishKeywords) {
    if (text == keyword) return true;
  }
  return false;
}

void Parser::check_top_level_lookahead() {
  if (current().kind == TokenKind::Identifier && current().text == "接口") {
    fail("TD-F-501",
         "暂不支持：接口（第 1 阶段不引入，与结绳一致；若后期需要，"
         "以 Aster 接口类形态追加）",
         current().range, "把接口声明改写为类声明");
  }
  if (current().kind == TokenKind::Identifier &&
      is_english_keyword_spelling(current().text)) {
    fail("TD-F-503",
         "暂不支持：英文关键字“" + current().text +
             "”（一期中文单语；英文孪生关键字以后只加注册表行）",
         current().range, "改用对应的中文关键字");
  }
}

void Parser::check_statement_lookahead() {
  if (current().kind == TokenKind::Identifier && current().text == "接口") {
    fail("TD-F-501",
         "暂不支持：接口（第 1 阶段不引入，与结绳一致）", current().range,
         "把接口声明改写为类声明");
  }
  if (current().kind == TokenKind::Identifier &&
      is_english_keyword_spelling(current().text)) {
    fail("TD-F-503",
         "暂不支持：英文关键字“" + current().text + "”（一期中文单语）",
         current().range, "改用对应的中文关键字");
  }
}

// ---------------- 顶级 ----------------

AstCompilationUnit* Parser::parse_source_file() {
  AstCompilationUnit* unit = arena_.make<AstCompilationUnit>();
  Token begin = current();
  bool saw_package = false;
  bool saw_import = false;
  bool saw_class = false;
  bool saw_union = false;

  while (!at_eof()) {
    std::vector<Annotation*> annotations = parse_annotations();
    if (pending_code_) {
      fail("TD-F-506",
           "暂不支持：顶级语句模式（一期只接受类级源文件；"
           "顶级成员须放进类内）",
           code_token_.range, "把 @code 块放进类内或方法内");
    }
    if (at_eof()) {
      if (!annotations.empty()) {
        fail_at_current("TD-F-201", "文件结束：注解后缺少声明", "在注解后写出类声明");
      }
      break;
    }
    if (check_kw(TokenKind::KwPackage)) {
      if (!annotations.empty()) {
        fail_at_current("TD-F-201", "注解不能出现在包名声明之前", "把注解移到类声明之前");
      }
      if (saw_package || saw_import || saw_class || saw_union) {
        fail_at_current("TD-F-201", "包名声明须在文件首部、任何声明之前",
                        "把包名声明移到文件开头");
      }
      unit->package = parse_package_decl();
      saw_package = true;
      continue;
    }
    if (check_kw(TokenKind::KwImport)) {
      if (!annotations.empty()) {
        fail_at_current("TD-F-201", "注解不能出现在导入声明之前", "把注解移到类声明之前");
      }
      if (saw_class || saw_union) {
        fail_at_current("TD-F-201", "导入声明须在类/联合声明之前",
                        "把导入声明移到类/联合声明之前");
      }
      unit->imports.push_back(parse_import_decl());
      saw_import = true;
      continue;
    }
    if (check_kw(TokenKind::KwClass)) {
      unit->classes.push_back(parse_class_decl(annotations));
      saw_class = true;
      continue;
    }
    if (check_kw(TokenKind::KwUnion)) {
      unit->unions.push_back(parse_union_decl(annotations));
      saw_union = true;
      continue;
    }
    if (check_kw(TokenKind::KwVar) || check_kw(TokenKind::KwConst) ||
        check_kw(TokenKind::KwMethod) || check_kw(TokenKind::KwEvent) ||
        check_kw(TokenKind::KwDefineEvent) || check_kw(TokenKind::KwPropRead) ||
        check_kw(TokenKind::KwPropWrite)) {
      fail("TD-F-506",
           "暂不支持：顶级语句模式（一期只接受类级源文件；"
           "顶级成员须放进类内）",
           current().range, "把该成员放进类内");
    }
    check_top_level_lookahead();
    fail_at_current("TD-F-201",
                    "期望 包名 / 导入 / 类声明 / 联合声明，实际为 " +
                        describe_current(),
                    "顶级只允许包名声明、导入语句、注解、类声明、联合声明");
  }
  unit->range = range_from(begin, prev());
  return unit;
}

PackageDecl* Parser::parse_package_decl() {
  Token begin = expect_kw(TokenKind::KwPackage, "“包名”");
  PackageDecl* decl = arena_.make<PackageDecl>();
  decl->name = parse_qualified_name("包名");
  decl->range = range_from(begin, prev());
  return decl;
}

ImportDecl* Parser::parse_import_decl() {
  Token begin = expect_kw(TokenKind::KwImport, "“导入”");
  ImportDecl* decl = arena_.make<ImportDecl>();
  decl->target = parse_qualified_name("导入目标");
  // is_symbol 恒为 false：整包导入与单符号导入须查符号表才能区分，
  // 由 sema 判定（见 A1 偏差登记）。
  decl->is_symbol = false;
  decl->range = range_from(begin, prev());
  return decl;
}

std::string Parser::parse_qualified_name(const std::string& what) {
  Token first = expect_identifier(what);
  std::string name = first.text;
  while (match(TokenKind::Dot)) {
    Token part = expect_identifier(what);
    name += ".";
    name += part.text;
  }
  return name;
}

// ---------------- 注解 ----------------

std::vector<Annotation*> Parser::parse_annotations() {
  pending_code_ = false;
  std::vector<Annotation*> result;
  while (check(TokenKind::At)) {
    if (peek(1).kind == TokenKind::Identifier && peek(1).text == "code") {
      code_at_token_ = current();
      advance();  // @
      code_token_ = current();
      advance();  // code
      if (check(TokenKind::LParen)) {
        fail("TD-F-403",
             "暂不支持：@code 标记（第 3 阶段已定：不接受标记形态）",
             code_token_.range, "去掉 @code 后的标记，只写 @code");
      }
      pending_code_ = true;
      return result;
    }
    result.push_back(parse_annotation());
  }
  return result;
}

Annotation* Parser::parse_annotation() {
  Token at = expect(TokenKind::At, "@");
  std::string name = parse_qualified_name("注解名");
  Annotation* ann = arena_.make<Annotation>();
  ann->name = name;
  if (match(TokenKind::LParen)) {
    in_annotation_args_ = true;
    if (!check(TokenKind::RParen)) {
      while (true) {
        AnnotationArg arg;
        arg.range = current().range;
        if (check(TokenKind::Identifier) && peek(1).kind == TokenKind::Assign) {
          arg.name = current().text;
          advance();
          advance();  // =
        }
        arg.value = parse_expression();
        ann->args.push_back(arg);
        if (match(TokenKind::Comma)) continue;
        break;
      }
    }
    in_annotation_args_ = false;
    expect(TokenKind::RParen, ")");
  }
  ann->range = range_from(at, prev());
  // 第 1 阶段不接受的注解（设计 §2.4 #7/#8）：解析期即报首错。
  if (name == "外部Java文件") {
    fail("TD-F-507",
         "已放弃：@外部Java文件 不再支持，外部 Java 代码请以 jar/aar "
         "形态经 @外部依赖库 提供（新编译器不编译 Java 源码）",
         ann->range, "改用 @外部依赖库 引入 jar/aar");
  }
  if (name == "前缀代码" || name == "后缀代码" || name == "嵌入式代码" ||
      name == "外部JS文件" || name == "导入JS模块" || name == "附加元数据" ||
      name == "外部源文件" || name == "导入头文件") {
    fail("TD-F-508",
         "暂不支持：注解“@" + name + "”（第 1 阶段不接受）", ann->range,
         "去掉该注解，改用第 1 阶段支持的形态");
  }
  return ann;
}

AstStmt* Parser::parse_code_block_statement(bool inline_only, const Token& code_token) {
  std::vector<Token> slice;
  if (inline_only) {
    // 行内 code：收整行 Token（第 3 阶段 A 语义：同一行多条语句分号分隔即合法；
    // 第 1/2 阶段在此处遇第一个 ; 即停，只容一条语句）。
    uint32_t line = code_token.range.begin.line;
    while (!at_eof() && current().range.begin.line == line) {
      slice.push_back(current());
      advance();
    }
    if (slice.empty()) {
      fail("TD-F-201", "行内 code 后无内容", code_token.range,
           "在 code 后写出一条调用、赋值或 return 形态");
    }
  } else {
    // 块式 @code：收 Token 直到 @end；切片含 @code / @end 标记，
    // 供 CodeAParser 取整块范围。
    slice.push_back(code_at_token_);
    slice.push_back(code_token);
    bool closed = false;
    while (!at_eof()) {
      if (check(TokenKind::At) && peek(1).kind == TokenKind::Identifier &&
          peek(1).text == "end") {
        slice.push_back(current());
        advance();
        slice.push_back(current());
        advance();
        closed = true;
        break;
      }
      slice.push_back(current());
      advance();
    }
    if (!closed) {
      fail("TD-F-201", "@code 块未闭合，缺少 @end", code_token.range,
           "补上 @end 闭合 @code 块");
    }
  }
  CodeAParser code_a;
  AstStmt* stmt = code_a.parse_code_block(slice, arena_, diags_);
  if (stmt == nullptr) throw ParseAbort{};  // diags 已记 TD-F-504 / TD-F-201
  return stmt;
}

CodeExpr* Parser::parse_inline_code_expr(const Token& code_token) {
  std::vector<Token> slice;
  uint32_t line = code_token.range.begin.line;
  while (!at_eof() && current().range.begin.line == line) {
    slice.push_back(current());
    bool semi = check(TokenKind::Semicolon);
    advance();
    if (semi) break;
  }
  if (slice.empty()) {
    fail("TD-F-201", "行内 code 后无内容", code_token.range,
         "在 code 后写出一条调用或 return 形态");
  }
  CodeAParser code_a;
  CodeExpr* expr = code_a.parse_code_expr(slice, arena_, diags_);
  if (expr == nullptr) throw ParseAbort{};
  return expr;
}

// ---------------- 类与成员 ----------------

ClassDecl* Parser::parse_class_decl(const std::vector<Annotation*>& annotations) {
  Token begin = expect_kw(TokenKind::KwClass, "“类”");
  ClassDecl* decl = arena_.make<ClassDecl>();
  decl->annotations = annotations;
  decl->name = expect_identifier("类名").text;
  if (match(TokenKind::Less)) {
    while (true) {
      GenericParam param;
      param.range = current().range;
      param.name = expect_identifier("泛型参数名").text;
      if (match(TokenKind::Assign)) {
        param.default_type = parse_type_ref();
      }
      param.range = range_from(param.range.begin, prev().range.end);
      decl->generic_params.push_back(param);
      if (match(TokenKind::Comma)) continue;
      break;
    }
    consume_close_angle();  // 类头泛型闭合（嵌套泛型 `>>` 拆分，见上）
  }
  if (match(TokenKind::Colon)) {
    decl->base = parse_type_ref();  // 单继承：: 在类头位置是继承分隔符
  }
  while (true) {
    if (check_kw(TokenKind::KwEnd)) break;
    if (at_eof()) {
      fail_at_current("TD-F-201", "期望“结束 类”，实际为 文件结束",
                      "补上“结束 类”闭合类声明");
    }
    std::vector<Annotation*> member_annotations = parse_annotations();
    if (check_kw(TokenKind::KwEnd)) {
      if (!member_annotations.empty() || pending_code_) {
        fail_at_current("TD-F-201", "注解后缺少类成员", "在注解后写出类成员");
      }
      break;
    }
    if (at_eof()) {
      fail_at_current("TD-F-201", "期望类成员，实际为 文件结束", "补上类成员或“结束 类”");
    }
    decl->members.push_back(parse_class_member(member_annotations));
  }
  expect_kw(TokenKind::KwEnd, "“结束”");
  if (!check_kw(TokenKind::KwClass)) {
    fail("TD-F-202",
         "期望“结束 类”，实际为“结束 " + current().text + "”", current().range,
         "“结束”后须写出与开启关键字一致的关闭种类");
  }
  advance();  // 类
  decl->range = range_from(begin, prev());
  return decl;
}

// 联合声明（第 4 阶段 Q_rsqrt，S4-Q-3(a)）：顶级 `联合 名` + 只许
// `变量` 成员 + `结束 联合`；不许泛型、继承、基类、方法（首版）。
UnionDecl* Parser::parse_union_decl(
    const std::vector<Annotation*>& annotations) {
  Token begin = expect_kw(TokenKind::KwUnion, "“联合”");
  UnionDecl* decl = arena_.make<UnionDecl>();
  decl->annotations = annotations;
  decl->name = expect_identifier("联合名").text;
  if (check(TokenKind::Less)) {
    fail_at_current("TD-F-201", "联合 不支持泛型", "去掉泛型参数");
  }
  if (check(TokenKind::Colon)) {
    fail_at_current("TD-F-201", "联合 不支持继承", "去掉基类");
  }
  while (true) {
    if (check_kw(TokenKind::KwEnd)) break;
    if (at_eof()) {
      fail_at_current("TD-F-201", "期望“结束 联合”，实际为 文件结束",
                      "补上“结束 联合”闭合联合声明");
    }
    std::vector<Annotation*> member_annotations = parse_annotations();
    if (check_kw(TokenKind::KwEnd)) {
      if (!member_annotations.empty() || pending_code_) {
        fail_at_current("TD-F-201", "注解后缺少联合成员", "在注解后写出联合成员");
      }
      break;
    }
    if (at_eof()) {
      fail_at_current("TD-F-201", "期望联合成员，实际为 文件结束",
                      "补上联合成员或“结束 联合”");
    }
    if (!check_kw(TokenKind::KwVar)) {
      fail_at_current("TD-F-201",
                      "联合成员只允许“变量”，实际为 " + describe_current(),
                      "联合内只写 变量 名: 类型");
    }
    decl->members.push_back(parse_var_decl(true, member_annotations));
  }
  expect_kw(TokenKind::KwEnd, "“结束”");
  if (!check_kw(TokenKind::KwUnion)) {
    fail("TD-F-202",
         "期望“结束 联合”，实际为“结束 " + current().text + "”",
         current().range, "“结束”后须写出与开启关键字一致的关闭种类");
  }
  advance();  // 联合
  decl->range = range_from(begin, prev());
  return decl;
}

AstNode* Parser::parse_class_member(const std::vector<Annotation*>& annotations) {
  if (pending_code_) {
    if (!annotations.empty()) {
      fail("TD-F-201", "@code 不能与其他注解并用", code_token_.range,
           "把 @code 单独放在成员位置");
    }
    return parse_code_block_statement(false, code_token_);
  }
  if (check_kw(TokenKind::KwVar)) return parse_var_decl(true, annotations);
  if (check_kw(TokenKind::KwConst)) return parse_const_decl(true, annotations);
  if (check_kw(TokenKind::KwMethod)) return parse_method_decl(annotations);
  if (check_kw(TokenKind::KwPropRead)) return parse_property_read_decl(annotations);
  if (check_kw(TokenKind::KwPropWrite)) return parse_property_write_decl(annotations);
  if (check_kw(TokenKind::KwDefineEvent)) return parse_define_event_decl(annotations);
  if (check_kw(TokenKind::KwEvent)) return parse_event_block_decl(annotations);
  if (current().kind == TokenKind::Identifier && current().text == "接口") {
    fail("TD-F-501",
         "暂不支持：接口（第 1 阶段不引入，与结绳一致）", current().range,
         "把接口声明改写为类声明");
  }
  if (current().kind == TokenKind::Identifier &&
      is_english_keyword_spelling(current().text)) {
    fail("TD-F-503",
         "暂不支持：英文关键字“" + current().text + "”（一期中文单语）",
         current().range, "改用对应的中文关键字");
  }
  fail_at_current("TD-F-201",
                  "期望类成员（变量 / 常量 / 方法 / 属性读写器 / 定义事件 / "
                  "事件块 / @code），实际为 " +
                      describe_current(),
                  "检查类成员的写法");
}

VarDecl* Parser::parse_var_decl(bool is_field,
                                const std::vector<Annotation*>& annotations) {
  (void)annotations;  // 变量声明的注解由 sema 在 Enter 遍处理；解析期只收不判。
  Token begin = expect_kw(TokenKind::KwVar, "“变量”");
  VarDecl* decl = arena_.make<VarDecl>();
  decl->is_field = is_field;
  decl->name = expect_identifier("变量名").text;
  if (match(TokenKind::Colon)) {
    decl->type = parse_type_ref();
  }
  if (match(TokenKind::Assign)) {
    if (check(TokenKind::Identifier) && current().text == "code") {
      Token code_token = advance();
      decl->init = parse_inline_code_expr(code_token);
    } else {
      decl->init = parse_expression();
    }
  }
  decl->range = range_from(begin, prev());
  return decl;
}

ConstDecl* Parser::parse_const_decl(bool is_field,
                                    const std::vector<Annotation*>& annotations) {
  (void)annotations;
  Token begin = expect_kw(TokenKind::KwConst, "“常量”");
  ConstDecl* decl = arena_.make<ConstDecl>();
  decl->is_field = is_field;
  decl->name = expect_identifier("常量名").text;
  expect(TokenKind::Colon, ": 类型");
  decl->type = parse_type_ref();
  expect(TokenKind::Assign, "= 初始值");
  if (check(TokenKind::Identifier) && current().text == "code") {
    Token code_token = advance();
    decl->init = parse_inline_code_expr(code_token);
  } else {
    decl->init = parse_expression();
  }
  decl->range = range_from(begin, prev());
  return decl;
}

MethodDecl* Parser::parse_method_decl(const std::vector<Annotation*>& annotations) {
  Token begin = expect_kw(TokenKind::KwMethod, "“方法”");
  MethodDecl* decl = arena_.make<MethodDecl>();
  decl->annotations = annotations;
  if (check(TokenKind::LBracket)) {
    // [] / []= 重载
    advance();
    expect(TokenKind::RBracket, "]");
    if (match(TokenKind::Assign)) {
      decl->is_index_write = true;
      decl->name = "[]=";
    } else {
      decl->is_index_read = true;
      decl->name = "[]";
    }
  } else if (is_operator_name_token(current().kind)) {
    Token op = advance();
    decl->is_operator = true;
    decl->op_text = op.text;
    decl->name = op.text;
  } else if (current().kind == TokenKind::Keyword) {
    // 方法名可用关键字拼写：问候程序的 方法 创建()（设计 §8.1）
    // 要求如此；其余标识符位置仍拒绝关键字。
    Token name_token = advance();
    decl->name = name_token.text;
  } else {
    decl->name = expect_identifier("方法名").text;
  }
  expect(TokenKind::LParen, "(");
  decl->params = parse_params();
  expect(TokenKind::RParen, ")");
  if (match(TokenKind::Colon)) {
    decl->return_type = parse_type_ref();
  }
  if (match(TokenKind::Assign)) {
    if (check(TokenKind::Ellipsis)) {
      advance();  // ... 占位方法：登记为声明，不进 IR
      decl->is_placeholder = true;
    } else if (check_kw(TokenKind::KwReturn)) {
      decl->body = parse_return_stmt();
      decl->is_single_line = true;
    } else if (check(TokenKind::Identifier) && current().text == "code") {
      Token code_token = advance();
      CodeExpr* code = parse_inline_code_expr(code_token);
      ReturnStmt* ret = arena_.make<ReturnStmt>();
      ret->expr = code;
      ret->range = code->range;
      decl->body = ret;
      decl->is_single_line = true;
    } else {
      AstExpr* expr = parse_expression();
      ReturnStmt* ret = arena_.make<ReturnStmt>();
      ret->expr = expr;
      ret->range = expr->range;
      decl->body = ret;
      decl->is_single_line = true;
    }
  } else {
    decl->body = parse_block(TokenKind::KwMethod, "方法");
  }
  decl->range = range_from(begin, prev());
  return decl;
}

PropertyReadDecl* Parser::parse_property_read_decl(
    const std::vector<Annotation*>& annotations) {
  Token begin = expect_kw(TokenKind::KwPropRead, "“属性读”");
  PropertyReadDecl* decl = arena_.make<PropertyReadDecl>();
  decl->annotations = annotations;
  decl->name = expect_identifier("属性名").text;
  expect(TokenKind::LParen, "(");
  if (!check(TokenKind::RParen)) {
    fail_at_current("TD-F-201", "属性读不带参数", "去掉括号内的参数");
  }
  expect(TokenKind::RParen, ")");
  expect(TokenKind::Colon, ": 返回类型");
  decl->return_type = parse_type_ref();
  decl->body = parse_block(TokenKind::KwProperty, "属性");
  decl->range = range_from(begin, prev());
  return decl;
}

PropertyWriteDecl* Parser::parse_property_write_decl(
    const std::vector<Annotation*>& annotations) {
  Token begin = expect_kw(TokenKind::KwPropWrite, "“属性写”");
  PropertyWriteDecl* decl = arena_.make<PropertyWriteDecl>();
  decl->annotations = annotations;
  decl->name = expect_identifier("属性名").text;
  expect(TokenKind::LParen, "(");
  decl->param = parse_param();
  expect(TokenKind::RParen, ")");
  decl->body = parse_block(TokenKind::KwProperty, "属性");
  decl->range = range_from(begin, prev());
  return decl;
}

DefineEventDecl* Parser::parse_define_event_decl(
    const std::vector<Annotation*>& annotations) {
  Token begin = expect_kw(TokenKind::KwDefineEvent, "“定义事件”");
  DefineEventDecl* decl = arena_.make<DefineEventDecl>();
  decl->annotations = annotations;
  decl->name = expect_identifier("事件名").text;
  expect(TokenKind::LParen, "(");
  decl->params = parse_params();
  expect(TokenKind::RParen, ")");
  if (match(TokenKind::Colon)) {
    decl->return_type = parse_type_ref();
  }
  decl->range = range_from(begin, prev());
  return decl;
}

EventBlockDecl* Parser::parse_event_block_decl(
    const std::vector<Annotation*>& annotations) {
  Token begin = expect_kw(TokenKind::KwEvent, "“事件”");
  EventBlockDecl* decl = arena_.make<EventBlockDecl>();
  decl->annotations = annotations;
  decl->target = parse_postfix();  // 变量 / 字段访问 / 类名
  expect(TokenKind::Colon, ": 事件名");
  decl->event_name = expect_identifier("事件名").text;
  expect(TokenKind::LParen, "(");
  decl->params = parse_params();
  expect(TokenKind::RParen, ")");
  if (match(TokenKind::Colon)) {
    decl->return_type = parse_type_ref();
  }
  decl->body = parse_block(TokenKind::KwEvent, "事件");
  decl->range = range_from(begin, prev());
  return decl;
}

std::vector<Param> Parser::parse_params() {
  std::vector<Param> params;
  if (check(TokenKind::RParen)) return params;
  while (true) {
    params.push_back(parse_param());
    if (match(TokenKind::Comma)) continue;
    break;
  }
  return params;
}

Param Parser::parse_param() {
  Param param;
  param.range = current().range;
  param.name = expect_identifier("参数名").text;
  expect(TokenKind::Colon, ": 参数类型");
  param.type = parse_type_ref();
  if (match(TokenKind::Assign)) {
    if (check(TokenKind::Identifier) && current().text == "code") {
      fail("TD-F-401", "方法参数不支持使用嵌入式代码作为默认值", current().range,
           "把默认值改写为常量表达式");
    }
    param.default_expr = parse_expression();
  }
  param.range = range_from(param.range.begin, prev().range.end);
  return param;
}

TypeRef* Parser::parse_type_ref() {
  Token begin = current();
  TypeRef* type = arena_.make<TypeRef>();
  if (check_kw(TokenKind::KwEmpty)) {
    advance();  // 空 作类型即 void
    type->is_empty = true;
    type->name = "空";
  } else if (check_kw(TokenKind::KwBoolType)) {
    advance();  // 逻辑型 是关键字，同时是合法的类型名（设计 §2.1）
    type->name = "逻辑型";
  } else {
    type->name = parse_qualified_name("类型名");
  }
  if (match(TokenKind::Less)) {
    type->generic_args.push_back(parse_type_ref());
    while (match(TokenKind::Comma)) {
      type->generic_args.push_back(parse_type_ref());
    }
    consume_close_angle();  // 泛型实参闭合（嵌套泛型 `>>` 拆分，见上）
  }
  if (match(TokenKind::Question)) {
    type->nullable = true;  // 可空后缀 ?
  }
  while (check(TokenKind::LBracket)) {
    advance();
    TypeRef* array_type = arena_.make<TypeRef>();
    array_type->array_element = type;
    if (!check(TokenKind::RBracket)) {
      array_type->capacity = parse_expression();
    }
    expect(TokenKind::RBracket, "]");
    array_type->range = range_from(begin, prev());
    type = array_type;
  }
  if (match(TokenKind::Question)) {
    type->nullable = true;  // 整数[]?：数组整体可空
  }
  type->range = range_from(begin, prev());
  return type;
}

// ---------------- 语句 ----------------

std::vector<AstStmt*> Parser::parse_statements_until(
    const std::vector<TokenKind>& terminators) {
  std::vector<AstStmt*> stmts;
  while (true) {
    if (at_eof()) {
      fail_at_current("TD-F-201", "文件结束：缺少“结束”闭合块", "补上对应的“结束 <种类>”");
    }
    // 终结种均为关键字 Token（kind 为 Keyword），按规范种判定。
    bool is_terminator = false;
    for (TokenKind term : terminators) {
      if (is_keyword_kind(term) && check_kw(term)) is_terminator = true;
    }
    if (is_terminator) break;
    stmts.push_back(parse_statement());
  }
  return stmts;
}

BlockStmt* Parser::parse_block(TokenKind end_kind, const char* end_name) {
  Token begin = current();
  BlockStmt* block = arena_.make<BlockStmt>();
  block->stmts = parse_statements_until({TokenKind::KwEnd});
  expect_kw(TokenKind::KwEnd, "“结束”");
  if (!check_kw(end_kind)) {
    fail("TD-F-202",
         std::string("期望“结束 ") + end_name + "”，实际为“结束 " + current().text +
             "”",
         current().range, "“结束”后须写出与开启关键字一致的关闭种类");
  }
  advance();
  block->range = range_from(begin, prev());
  return block;
}

BlockStmt* Parser::parse_block_until(const std::vector<TokenKind>& terminators) {
  Token begin = current();
  BlockStmt* block = arena_.make<BlockStmt>();
  block->stmts = parse_statements_until(terminators);
  if (block->stmts.empty()) {
    block->range = range_from(begin, begin);
  } else {
    block->range = range_from(block->stmts.front()->range.begin,
                              block->stmts.back()->range.end);
  }
  return block;
}

AstStmt* Parser::parse_statement() {
  Token begin = current();
  if (check_kw(TokenKind::KwVar)) {
    AstStmt* decl = parse_var_decl(false, {});
    match(TokenKind::Semicolon);  // 声明末尾的 ; 可写可不写
    return decl;
  }
  if (check_kw(TokenKind::KwConst)) {
    AstStmt* decl = parse_const_decl(false, {});
    match(TokenKind::Semicolon);
    return decl;
  }
  if (check_kw(TokenKind::KwIf)) return parse_if_stmt();
  if (check_kw(TokenKind::KwLoop)) return parse_loop_stmt();
  if (check_kw(TokenKind::KwMatch)) return parse_match_stmt();
  if (check_kw(TokenKind::KwReturn)) return parse_return_stmt();
  if (check_kw(TokenKind::KwFail)) return parse_fail_stmt();
  if (check_kw(TokenKind::KwBreak)) {
    advance();
    BreakStmt* stmt = arena_.make<BreakStmt>();
    stmt->range = range_from(begin, prev());
    return stmt;
  }
  if (check_kw(TokenKind::KwContinue)) {
    advance();
    ContinueStmt* stmt = arena_.make<ContinueStmt>();
    stmt->range = range_from(begin, prev());
    return stmt;
  }
  if (check_kw(TokenKind::KwSubscribeEvent)) {
    advance();
    expect(TokenKind::LParen, "(");
    expect(TokenKind::RParen, ")");
    SubscribeEventStmt* stmt = arena_.make<SubscribeEventStmt>();
    stmt->range = range_from(begin, prev());
    return stmt;
  }
  if (check_kw(TokenKind::KwEvent)) {
    return parse_event_block_decl({});
  }
  if (check(TokenKind::At)) {
    std::vector<Annotation*> annotations = parse_annotations();
    if (pending_code_) {
      if (!annotations.empty()) {
        fail("TD-F-201", "@code 不能与其他注解并用", code_token_.range,
             "把 @code 单独放在语句位置");
      }
      return parse_code_block_statement(false, code_token_);
    }
    fail_at_current("TD-F-201", "注解只能用于声明，语句前只允许 @code",
                    "把注解移到声明之前");
  }
  if (check(TokenKind::Identifier) && current().text == "code") {
    Token code_token = advance();
    return parse_code_block_statement(true, code_token);
  }
  check_statement_lookahead();
  AstExpr* expr = parse_expression();
  match(TokenKind::Semicolon);  // 表达式语句末尾的 ; 可写可不写
  ExprStmt* stmt = arena_.make<ExprStmt>();
  stmt->expr = expr;
  stmt->range = range_from(begin, prev());
  return stmt;
}

IfStmt* Parser::parse_if_stmt() {
  Token begin = expect_kw(TokenKind::KwIf, "“如果”");
  IfStmt* stmt = arena_.make<IfStmt>();
  stmt->cond = parse_expression();
  match_kw(TokenKind::KwThen);  // 则 可选
  stmt->then_block = parse_block_until({TokenKind::KwElse, TokenKind::KwEnd});
  while (check_kw(TokenKind::KwElse)) {
    advance();  // 否则
    // 试探 else-if：解析条件表达式；成功且（后跟 则 或条件为比较/
    // 逻辑二元表达式）时当作 else-if，否则回退按 else 块处理。
    // 注：裸标识符 / 调用 / 布尔字面量作条件且无 则 时无法与 else 块
    // 首条表达式语句区分，须写 则（见 A1 偏差登记）。
    size_t save_pos = pos_;
    size_t save_diags = diags_.size();
    bool is_else_if = false;
    AstExpr* cond = nullptr;
    BlockStmt* block = nullptr;
    try {
      cond = parse_expression();
      bool cond_like = false;
      if (auto* bin = dynamic_cast<BinaryExpr*>(cond)) {
        switch (bin->op) {
          case BinaryOp::Eq:
          case BinaryOp::Ne:
          case BinaryOp::Lt:
          case BinaryOp::Gt:
          case BinaryOp::Le:
          case BinaryOp::Ge:
          case BinaryOp::And:
          case BinaryOp::Or:
          case BinaryOp::Question:
            cond_like = true;
            break;
          default:
            break;
        }
      }
      if (check_kw(TokenKind::KwThen) || cond_like) {
        match_kw(TokenKind::KwThen);
        block = parse_block_until({TokenKind::KwElse, TokenKind::KwEnd});
        is_else_if = true;
      }
    } catch (const ParseAbort&) {
      // 试探失败：回退，按 else 块处理。
    }
    if (is_else_if) {
      IfStmt::ElseIf branch;
      branch.cond = cond;
      branch.block = block;
      branch.range = range_from(cond->range.begin, block->range.end);
      stmt->else_ifs.push_back(branch);
      continue;
    }
    pos_ = save_pos;
    diags_.truncate_to(save_diags);
    stmt->else_block = parse_block_until({TokenKind::KwEnd});
    break;
  }
  expect_kw(TokenKind::KwEnd, "“结束”");
  if (!check_kw(TokenKind::KwIf)) {
    fail("TD-F-202",
         "期望“结束 如果”，实际为“结束 " + current().text + "”", current().range,
         "“结束”后须写出与开启关键字一致的关闭种类");
  }
  advance();
  stmt->range = range_from(begin, prev());
  return stmt;
}

MatchStmt* Parser::parse_match_stmt() {
  Token begin = expect_kw(TokenKind::KwMatch, "“假如”");
  MatchStmt* stmt = arena_.make<MatchStmt>();
  stmt->scrutinee = parse_expression();
  while (true) {
    if (match_kw(TokenKind::KwCase)) {
      MatchArm arm;
      arm.range = prev().range;
      arm.patterns.push_back(parse_expression());
      while (match(TokenKind::Comma)) {
        arm.patterns.push_back(parse_expression());
      }
      arm.block = parse_block_until(
          {TokenKind::KwCase, TokenKind::KwElse, TokenKind::KwEnd});
      arm.range = range_from(arm.range.begin, arm.block->range.end);
      stmt->arms.push_back(arm);
      continue;
    }
    if (check_kw(TokenKind::KwElse)) {
      advance();
      stmt->else_block = parse_block_until({TokenKind::KwEnd});
      break;
    }
    if (check_kw(TokenKind::KwEnd)) break;
    fail_at_current("TD-F-201",
                    "期望“是”/“否则”/“结束 假如”，实际为 " + describe_current(),
                    "在分支后写“是 匹配值”或“否则”");
  }
  expect_kw(TokenKind::KwEnd, "“结束”");
  if (!check_kw(TokenKind::KwMatch)) {
    fail("TD-F-202",
         "期望“结束 假如”，实际为“结束 " + current().text + "”", current().range,
         "“结束”后须写出与开启关键字一致的关闭种类");
  }
  advance();
  stmt->range = range_from(begin, prev());
  return stmt;
}

AstExpr* Parser::parse_expression_slice(const std::vector<Token>& slice) {
  std::vector<Token> tokens = slice;
  Token eof;
  eof.kind = TokenKind::EndOfFile;
  eof.canonical_kind = TokenKind::EndOfFile;
  if (!tokens.empty()) {
    eof.range = tokens.back().range;
  }
  tokens.push_back(eof);
  Parser sub_parser(tokens, arena_, diags_);
  AstExpr* expr = sub_parser.parse_expression();
  if (!sub_parser.at_eof()) {
    fail("TD-F-201",
         "期望表达式结束，实际为 " + sub_parser.describe_current(),
         sub_parser.current().range, "检查表达式的写法");
  }
  return expr;
}

LoopStmt* Parser::parse_loop_stmt() {
  Token begin = expect_kw(TokenKind::KwLoop, "“循环”");
  LoopStmt* stmt = arena_.make<LoopStmt>();
  expect(TokenKind::LParen, "(");
  // 收集括号内 Token（处理嵌套括号），再按形态分析。
  std::vector<Token> slice;
  int depth = 1;
  while (!at_eof() && depth > 0) {
    if (check(TokenKind::LParen)) {
      ++depth;
    } else if (check(TokenKind::RParen)) {
      --depth;
      if (depth == 0) break;
    }
    slice.push_back(current());
    advance();
  }
  expect(TokenKind::RParen, ")");
  if (slice.empty()) {
    fail("TD-F-201", "循环括号内缺少内容", begin.range,
         "写出计次 / 遍历 / 键值遍历 / 条件四种形态之一");
  }
  int arrow = find_top_level(slice, TokenKind::Arrow);
  if (arrow >= 0) {
    // 遍历 / 键值遍历：左为被遍历表达式，右为一项或两项名。
    std::vector<Token> left(slice.begin(), slice.begin() + arrow);
    std::vector<Token> right(slice.begin() + arrow + 1, slice.end());
    if (left.empty() || right.empty()) {
      fail("TD-F-201", "循环遍历形态不完整：须为“循环(集合 -> 项)”",
           begin.range, "补上被遍历表达式与项名");
    }
    stmt->source = parse_expression_slice(left);
    std::vector<std::vector<Token>> names = split_top_level_commas(right);
    if (names.size() == 1 && names[0].size() == 1 &&
        names[0][0].kind == TokenKind::Identifier) {
      stmt->kind = LoopKind::Iter;
      stmt->item_name = names[0][0].text;
    } else if (names.size() == 2 && names[0].size() == 1 &&
               names[0][0].kind == TokenKind::Identifier && names[1].size() == 1 &&
               names[1][0].kind == TokenKind::Identifier) {
      stmt->kind = LoopKind::KeyValue;
      stmt->key_name = names[0][0].text;
      stmt->value_name = names[1][0].text;
    } else {
      fail("TD-F-201", "循环遍历的项名须为一个或两个标识符", begin.range,
           "写成“循环(集合 -> 项)”或“循环(映射 -> 键, 值)”");
    }
  } else {
    std::vector<std::vector<Token>> parts = split_top_level_commas(slice);
    if (parts.size() == 1) {
      // 条件循环：单个表达式。
      stmt->kind = LoopKind::Cond;
      stmt->cond = parse_expression_slice(parts[0]);
    } else {
      // 计次循环：首项须为循环变量标识符，其后 1–3 个表达式
      //（结束）/（起始，结束）/（起始，结束，步长）。
      if (parts[0].size() != 1 || parts[0][0].kind != TokenKind::Identifier) {
        fail("TD-F-201", "计次循环的首项须为循环变量名", begin.range,
             "写成“循环(i, 0, 10)”");
      }
      stmt->kind = LoopKind::Count;
      stmt->var_name = parts[0][0].text;
      std::vector<AstExpr*> exprs;
      for (size_t i = 1; i < parts.size(); ++i) {
        exprs.push_back(parse_expression_slice(parts[i]));
      }
      if (exprs.size() == 1) {
        stmt->end = exprs[0];
      } else if (exprs.size() == 2) {
        stmt->start = exprs[0];
        stmt->end = exprs[1];
      } else if (exprs.size() == 3) {
        stmt->start = exprs[0];
        stmt->end = exprs[1];
        stmt->step = exprs[2];
      } else {
        fail("TD-F-201", "计次循环最多接受起始、结束、步长三个表达式",
             begin.range, "写成“循环(i, 0, 10)”或“循环(i, 0, 10, 2)”");
      }
    }
  }
  stmt->body = parse_block(TokenKind::KwLoop, "循环");
  stmt->range = range_from(begin, prev());
  return stmt;
}

ReturnStmt* Parser::parse_return_stmt() {
  Token begin = expect_kw(TokenKind::KwReturn, "“返回”");
  ReturnStmt* stmt = arena_.make<ReturnStmt>();
  if (!check_kw(TokenKind::KwEnd) && !check_kw(TokenKind::KwElse) &&
      !check_kw(TokenKind::KwCase) && !at_eof() && !check(TokenKind::Semicolon)) {
    stmt->expr = parse_expression();
  }
  stmt->range = range_from(begin, prev());
  return stmt;
}

// 第 4 阶段 C2：失败(错误码, 信息)（设计稿 §4.5）。
// 两实参必填（缺一即 TD-F-201）；语义检查（异步方法内、
// 错误码 ≥ 0、实参类型）由 sema 做（TD-F-520 / TD-F-302）。
FailStmt* Parser::parse_fail_stmt() {
  Token begin = expect_kw(TokenKind::KwFail, "“失败”");
  FailStmt* stmt = arena_.make<FailStmt>();
  expect(TokenKind::LParen, "(");
  stmt->code = parse_expression();
  expect(TokenKind::Comma, ",");
  stmt->message = parse_expression();
  expect(TokenKind::RParen, ")");
  stmt->range = range_from(begin, prev());
  return stmt;
}

// ---------------- 表达式 ----------------

AstExpr* Parser::parse_expression() { return parse_binary(10); }

AstExpr* Parser::parse_binary(int min_prec) {
  AstExpr* lhs = parse_unary();
  while (true) {
    TokenKind kind = current().kind;
    TokenKind canonical_kind = current().canonical_kind;
    int prec = binary_precedence(kind, canonical_kind);
    if (prec < 0 || prec < min_prec) break;
    bool is_cast = kind == TokenKind::Colon;
    bool is_belongs = canonical_kind == TokenKind::KwBelongs;
    bool right_assoc = kind == TokenKind::Assign || kind == TokenKind::Swap;
    Token op_token = advance();
    if (is_cast) {
      TypeRef* target = parse_type_ref();
      CastExpr* expr = arena_.make<CastExpr>();
      expr->expr = lhs;
      expr->target = target;
      expr->range = range_from(lhs->range.begin, target->range.end);
      lhs = expr;
      continue;
    }
    if (is_belongs) {
      TypeRef* target = parse_type_ref();
      BelongsExpr* expr = arena_.make<BelongsExpr>();
      expr->expr = lhs;
      expr->target = target;
      expr->range = range_from(lhs->range.begin, target->range.end);
      lhs = expr;
      continue;
    }
    BinaryOp op = binary_op_for(kind, canonical_kind);
    AstExpr* rhs = parse_binary(right_assoc ? prec : prec + 1);
    BinaryExpr* expr = arena_.make<BinaryExpr>();
    expr->op = op;
    expr->lhs = lhs;
    expr->rhs = rhs;
    expr->range = range_from(lhs->range.begin, rhs->range.end);
    (void)op_token;
    lhs = expr;
  }
  return lhs;
}

AstExpr* Parser::parse_unary() {
  Token begin = current();
  if (check(TokenKind::Plus) || check(TokenKind::Minus)) {
    Token op = advance();
    AstExpr* operand = parse_unary();
    UnaryExpr* expr = arena_.make<UnaryExpr>();
    expr->op = op.text;
    expr->operand = operand;
    expr->range = range_from(begin.range.begin, operand->range.end);
    return expr;
  }
  if (check(TokenKind::Bang)) {
    fail("TD-F-201", "不支持一元运算符 !：逻辑非请用 且 / 或 / == 等表达",
         current().range, "把 !x 改写为等价的比较或逻辑表达式");
  }
  return parse_postfix();
}

AstExpr* Parser::parse_postfix() {
  AstExpr* expr = parse_primary();
  while (true) {
    if (match(TokenKind::Dot)) {
      Token field = expect_identifier("字段名");
      FieldAccessExpr* access = arena_.make<FieldAccessExpr>();
      access->object = expr;
      access->field = field.text;
      access->range = range_from(expr->range.begin, field.range.end);
      expr = access;
      continue;
    }
    if (check(TokenKind::LParen)) {
      std::vector<AstExpr*> args = parse_call_args();
      CallExpr* call = arena_.make<CallExpr>();
      call->callee = expr;
      call->args = args;
      call->range = range_from(expr->range.begin, prev().range.end);
      expr = call;
      continue;
    }
    if (check(TokenKind::LBracket)) {
      advance();
      AstExpr* index = parse_expression();
      expect(TokenKind::RBracket, "]");
      IndexExpr* access = arena_.make<IndexExpr>();
      access->object = expr;
      access->index = index;
      access->range = range_from(expr->range.begin, prev().range.end);
      expr = access;
      continue;
    }
    break;
  }
  return expr;
}

std::vector<AstExpr*> Parser::parse_call_args() {
  expect(TokenKind::LParen, "(");
  std::vector<AstExpr*> args;
  if (check(TokenKind::RParen)) {
    advance();
    return args;
  }
  while (true) {
    if (check(TokenKind::Comma)) {
      args.push_back(nullptr);  // 空位参数：设置大小(, 300)
    } else if (check(TokenKind::RParen)) {
      break;  // 尾部逗号
    } else {
      args.push_back(parse_expression());
    }
    if (match(TokenKind::Comma)) continue;
    break;
  }
  expect(TokenKind::RParen, ")");
  return args;
}

AstExpr* Parser::parse_primary() {
  Token token = current();
  switch (token.kind) {
    case TokenKind::IntegerLiteral:
    case TokenKind::LongLiteral: {
      advance();
      bool is_long = false;
      int64_t value = parse_int_value(token.text, is_long);
      IntLiteral* lit = arena_.make<IntLiteral>();
      lit->text = token.text;
      lit->value = value;
      lit->is_long = is_long || token.kind == TokenKind::LongLiteral;
      lit->range = token.range;
      return lit;
    }
    case TokenKind::FloatLiteral:
    case TokenKind::DoubleLiteral: {
      advance();
      FloatLiteral* lit = arena_.make<FloatLiteral>();
      lit->text = token.text;
      lit->value = std::strtod(token.text.c_str(), nullptr);
      lit->is_float = token.kind == TokenKind::FloatLiteral;
      lit->range = token.range;
      return lit;
    }
    case TokenKind::CharLiteral: {
      advance();
      bool ok = false;
      char32_t value = decode_char_value(token.text, diags_, token.range, ok);
      if (!ok) throw ParseAbort{};  // diags 已记 TD-F-201
      CharLiteral* lit = arena_.make<CharLiteral>();
      lit->text = token.text;
      lit->value = value;
      lit->range = token.range;
      return lit;
    }
    case TokenKind::StringLiteral: {
      advance();
      size_t before = diags_.size();
      std::string value = decode_string_value(token.text, diags_, token.range);
      if (diags_.size() != before) throw ParseAbort{};  // 解码已记错
      StringLiteral* lit = arena_.make<StringLiteral>();
      lit->text = token.text;
      lit->value = value;
      lit->range = token.range;
      return lit;
    }
    case TokenKind::LongStringLiteral: {
      advance();
      LongStringLiteral* lit = arena_.make<LongStringLiteral>();
      lit->text = token.text;
      lit->value = decode_long_string_value(token.text);
      lit->range = token.range;
      return lit;
    }
    case TokenKind::Keyword: {
      switch (token.canonical_kind) {
        case TokenKind::KwTrue: {
          advance();
          BoolLiteral* lit = arena_.make<BoolLiteral>();
          lit->value = true;
          lit->range = token.range;
          return lit;
        }
        case TokenKind::KwFalse: {
          advance();
          BoolLiteral* lit = arena_.make<BoolLiteral>();
          lit->value = false;
          lit->range = token.range;
          return lit;
        }
        case TokenKind::KwEmpty: {
          advance();
          NullLiteral* lit = arena_.make<NullLiteral>();
          lit->range = token.range;
          return lit;
        }
        case TokenKind::KwThis: {
          advance();
          IdentifierExpr* expr = arena_.make<IdentifierExpr>();
          expr->name = "本对象";
          expr->range = token.range;
          return expr;
        }
        case TokenKind::KwSuper: {
          advance();
          IdentifierExpr* expr = arena_.make<IdentifierExpr>();
          expr->name = "父对象";
          expr->range = token.range;
          return expr;
        }
        case TokenKind::KwCreate: {
          advance();
          CreateExpr* expr = arena_.make<CreateExpr>();
          expr->type = parse_type_ref();
          if (check(TokenKind::LParen)) {
            advance();
            if (!check(TokenKind::RParen)) {
              fail("TD-F-203", "创建 类型() 的括号内不允许写构造参数",
                   current().range, "去掉括号内的参数，构造值靠 = 重载 / 多元表达式");
            }
            advance();
          }
          expr->range = range_from(token, prev());
          return expr;
        }
        case TokenKind::KwAwait: {
          advance();
          // 第 4 阶段 C2：操作数是任意表达式（S4-N2）；类型须为
          // 任务<T> 由 sema 检查（非任务报 TD-F-518），解析器
          // 不再限定方法调用形态。
          AstExpr* operand = parse_postfix();
          AwaitExpr* expr = arena_.make<AwaitExpr>();
          expr->operand = operand;
          expr->range = range_from(token, prev());
          return expr;
        }
        default:
          break;
      }
      break;
    }
    case TokenKind::Identifier: {
      advance();
      IdentifierExpr* expr = arena_.make<IdentifierExpr>();
      expr->name = token.text;
      expr->range = token.range;
      return expr;
    }
    case TokenKind::LParen: {
      advance();
      if (check(TokenKind::RParen)) {
        fail("TD-F-201", "空括号不是合法表达式", token.range,
             "在括号内写出表达式，或去掉括号");
      }
      AstExpr* first = parse_expression();
      if (!check(TokenKind::Comma)) {
        expect(TokenKind::RParen, ")");
        return first;  // 分组括号：不产生节点
      }
      TupleExpr* tuple = arena_.make<TupleExpr>();
      tuple->elements.push_back(first);
      while (match(TokenKind::Comma)) {
        tuple->elements.push_back(parse_expression());
      }
      expect(TokenKind::RParen, ")");
      tuple->range = range_from(token, prev());
      return tuple;
    }
    case TokenKind::LBrace: {
      advance();
      ArrayLiteralExpr* array = arena_.make<ArrayLiteralExpr>();
      if (!check(TokenKind::RBrace)) {
        while (true) {
          if (check(TokenKind::Comma)) {
            fail("TD-F-201", "数组字面量不允许元素为空位", current().range,
                 "补上缺失的元素");
          }
          array->elements.push_back(parse_expression());
          if (match(TokenKind::Comma)) {
            if (check(TokenKind::RBrace)) break;  // 尾部逗号
            continue;
          }
          break;
        }
      }
      expect(TokenKind::RBrace, "}");
      array->range = range_from(token, prev());
      return array;
    }
    case TokenKind::Hash: {
      advance();
      EventTriggerExpr* expr = arena_.make<EventTriggerExpr>();
      expr->name = expect_identifier("事件名").text;
      expr->args = parse_call_args();
      expr->range = range_from(token, prev());
      return expr;
    }
    case TokenKind::Dollar: {
      if (in_annotation_args_) {
        advance();
        Token name = expect_identifier("属性名");
        PropertyRefExpr* expr = arena_.make<PropertyRefExpr>();
        expr->name = name.text;
        expr->range = range_from(token, name);
        return expr;
      }
      fail("TD-F-102", "非法标识符字符 U+0024：$ 不得作标识符首字符",
           token.range, "$属性名 只在 @组件配置 的属性表内使用");
    }
    default:
      break;
  }
  fail_at_current("TD-F-201", "期望表达式，实际为 " + describe_current(),
                  "检查表达式的写法");
}

}  // namespace tiedirect
