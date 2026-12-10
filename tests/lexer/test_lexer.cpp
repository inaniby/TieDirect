// tests/lexer：common + lexer 单元测试。
// 用法：无参数 → 跑全部断言；--dump-tokens <文件> → 打印 Token 流
// 与诊断（供 run_tests.py 做黄金文件比对）。
// 断言覆盖：关键字归一、UTF-8/全角标点、字符串转义、数字、注释、
// 运算符、注解/@code 词法、crypto/leb128/arena/diagnostics。

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "common/arena.h"
#include "common/crypto.h"
#include "common/diagnostics.h"
#include "common/leb128.h"
#include "common/source_table.h"
#include "common/utf8.h"
#include "common/version.h"
#include "lexer/keywords.h"
#include "lexer/lexer.h"
#include "lexer/token.h"

namespace {

int g_passed = 0;
int g_total = 0;

void check(bool cond, const std::string& name) {
  ++g_total;
  if (cond) {
    ++g_passed;
  } else {
    std::cout << "FAIL: " << name << "\n";
  }
}

struct LexResult {
  std::vector<tiedirect::Token> tokens;
  tiedirect::Diagnostics diags;
};

LexResult lex(const std::string& src) {
  LexResult result;
  result.diags.set_file_path(0, "test.t");
  tiedirect::Lexer lexer(src, 0, result.diags);
  result.tokens = lexer.tokenize();
  return result;
}

// 去掉末尾 EOF，返回其余 Token。
std::vector<tiedirect::Token> body_tokens(const LexResult& result) {
  std::vector<tiedirect::Token> body;
  for (const auto& token : result.tokens) {
    if (token.kind == tiedirect::TokenKind::EndOfFile) break;
    body.push_back(token);
  }
  return body;
}

std::string quoted(const std::string& value) {
  std::string out = "\"";
  for (char c : value) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\t': out += "\\t"; break;
      case '\r': out += "\\r"; break;
      default: out.push_back(c); break;
    }
  }
  out.push_back('"');
  return out;
}

void test_common() {
  using namespace tiedirect;
  // version
  check(std::string(kTieccVersion) == "0.0.1-dev", "version: tiecc 0.0.1-dev");
  check(kIrVersion == 1, "version: kIrVersion == 1");
  // arena
  {
    Arena arena;
    int* a = arena.make<int>(42);
    std::string* s = arena.make<std::string>("你好");
    check(*a == 42, "arena: int value");
    check(*s == "你好", "arena: string value");
    check(arena.block_count() == 1, "arena: one block");
    arena.reset();
    check(arena.block_count() == 0, "arena: reset clears blocks");
  }
  // source table
  {
    SourceTable table;
    uint32_t id0 = table.add_file("a.t", "类 A");
    uint32_t id1 = table.add_file("b.t", "类 B");
    check(id0 == 0 && id1 == 1, "source_table: ids");
    check(table.file_path(0) == "a.t", "source_table: path");
    check(table.find(9) == nullptr, "source_table: unknown id");
  }
  // utf8
  {
    char32_t cp = 0;
    size_t len = 0;
    check(decode_utf8("你", 0, cp, len) && cp == 0x4F60 && len == 3,
          "utf8: decode 你");
    check(encode_utf8(0x4F60) == "你", "utf8: encode 你");
    check(count_codepoints("a你b") == 3, "utf8: count codepoints");
    check(codepoint_column("ab你", 4) == 3, "utf8: byte offset to column");
    check(!decode_utf8("\xC0\x80", 0, cp, len), "utf8: reject overlong");
    check(!decode_utf8("\xED\xA0\x80", 0, cp, len), "utf8: reject surrogate");
    check(normalize_fullwidth_punct(0xFF0C).value_or('?') == ',',
          "utf8: normalize ，");
    check(normalize_fullwidth_punct(0x3001).value_or('?') == ',',
          "utf8: normalize 、");
    check(normalize_fullwidth_punct(0xFF1A).value_or('?') == ':',
          "utf8: normalize ：");
    check(!normalize_fullwidth_punct(0xFF08).has_value(),
          "utf8: no normalize （");
    check(is_fullwidth_punct(0xFF1B), "utf8: ； is fullwidth punct");
    check(is_fullwidth_alnum(0xFF11), "utf8: １ is fullwidth alnum");
    check(is_ident_start(0x53D8), "utf8: 变 is ident start");
    check(!is_ident_start('1'), "utf8: digit not ident start");
    check(!is_ident_start(0xFF21), "utf8: fullwidth A not ident start");
    check(is_ident_continue('$'), "utf8: $ is ident continue");
    check(is_ident_continue(0x4E2D), "utf8: 中 is ident continue");
    check(!is_ident_continue(0xFF11), "utf8: fullwidth digit not ident continue");
  }
  // crypto
  {
    check(sha256_hex("") ==
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "crypto: sha256 empty");
    check(sha256_hex("abc") ==
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "crypto: sha256 abc");
    check(sha1_hex("abc") == "a9993e364706816aba3e25717850c26c9cd0d89d",
          "crypto: sha1 abc");
    check(sha1_hex("") == "da39a3ee5e6b4b0d3255bfef95601890afd80709",
          "crypto: sha1 empty");
    check(adler32("abc") == 0x024D0127u, "crypto: adler32 abc");
    check(adler32("") == 1u, "crypto: adler32 empty");
  }
  // leb128
  {
    std::vector<uint8_t> out;
    append_uleb128(out, 300);
    check(out.size() == 2 && out[0] == 0xAC && out[1] == 0x02,
          "leb128: uleb128 300");
    uint64_t value = 0;
    size_t read = 0;
    check(decode_uleb128(out.data(), out.size(), value, read) && value == 300 &&
              read == 2,
          "leb128: decode uleb128 300");
    out.clear();
    append_sleb128(out, -123456);
    int64_t svalue = 0;
    check(decode_sleb128(out.data(), out.size(), svalue, read) &&
              svalue == -123456,
          "leb128: sleb128 roundtrip");
    out.clear();
    append_uleb128p1(out, -1);
    check(out.size() == 1 && out[0] == 0x00, "leb128: uleb128p1 -1");
    check(decode_uleb128p1(out.data(), out.size(), svalue, read) && svalue == -1,
          "leb128: decode uleb128p1 -1");
    uint8_t truncated[1] = {0x80};
    check(!decode_uleb128(truncated, 1, value, read), "leb128: truncated fails");
  }
  // diagnostics
  {
    Diagnostics diags;
    diags.set_file_path(0, "x.t");
    SourceRange range;
    range.begin.file = 0;
    range.begin.line = 3;
    range.begin.column = 5;
    range.end = range.begin;
    diags.report(Diagnostic::Level::Error, "TD-F-101", "测试错误", range, "提示");
    check(diags.has_errors(), "diagnostics: has_errors");
    check(diags.error_count() == 1, "diagnostics: error_count");
    check(diags.first_error().code == "TD-F-101", "diagnostics: first_error code");
    check(diags.first_error().file_path == "x.t", "diagnostics: file_path filled");
    std::string json = diags.to_json();
    check(json.find("\"code\":\"TD-F-101\"") != std::string::npos,
          "diagnostics: to_json code");
    check(json.find("\"line\":3") != std::string::npos, "diagnostics: to_json line");
    check(json.find("\"column\":5") != std::string::npos,
          "diagnostics: to_json column");
    diags.truncate_to(0);
    check(!diags.has_errors() && diags.first_error().code.empty(),
          "diagnostics: truncate + empty first_error");
  }
}

void test_keywords() {
  using namespace tiedirect;
  check(keyword_table_size() == 37, "keywords: 37 rows");
  // 拼写列唯一
  bool unique = true;
  for (size_t i = 0; i < keyword_table_size(); ++i) {
    for (size_t j = i + 1; j < keyword_table_size(); ++j) {
      if (keyword_table_data()[i].spelling == keyword_table_data()[j].spelling) {
        unique = false;
      }
    }
  }
  check(unique, "keywords: spelling unique");
  // 正向归一
  check(lookup_keyword("类") == TokenKind::KwClass, "keywords: 类");
  check(lookup_keyword("方法") == TokenKind::KwMethod, "keywords: 方法");
  check(lookup_keyword("联合") == TokenKind::KwUnion,
        "keywords: 联合 (Q_rsqrt)");
  check(lookup_keyword("定义事件") == TokenKind::KwDefineEvent,
        "keywords: 定义事件 multi-char");
  check(lookup_keyword("退出循环") == TokenKind::KwBreak, "keywords: 退出循环");
  check(lookup_keyword("跳过循环") == TokenKind::KwContinue,
        "keywords: 跳过循环");
  check(lookup_keyword("逻辑型") == TokenKind::KwBoolType, "keywords: 逻辑型");
  check(lookup_keyword("导入") == TokenKind::KwImport, "keywords: 导入");
  // C2：`失败` 为 失败 内置语句的关键字。
  check(lookup_keyword("失败") == TokenKind::KwFail, "keywords: 失败");
  check(keyword_spelling(TokenKind::KwFail) == "失败",
        "keywords: reverse 失败");
  check(lookup_keyword("包名") == TokenKind::KwPackage, "keywords: 包名");
  check(lookup_keyword("属性读") == TokenKind::KwPropRead, "keywords: 属性读");
  check(lookup_keyword("订阅事件") == TokenKind::KwSubscribeEvent,
        "keywords: 订阅事件");
  // 反向导出
  check(keyword_spelling(TokenKind::KwClass) == "类", "keywords: reverse 类");
  check(keyword_spelling(TokenKind::KwBoolType) == "逻辑型",
        "keywords: reverse 逻辑型");
  // 类型名与布尔不进表（设计 §2.1）
  check(!lookup_keyword("整数").has_value(), "keywords: 整数 not keyword");
  check(!lookup_keyword("文本").has_value(), "keywords: 文本 not keyword");
  check(!lookup_keyword("布尔").has_value(), "keywords: 布尔 not keyword");
  check(!lookup_keyword("接口").has_value(), "keywords: 接口 not keyword");
  check(!lookup_keyword("不存在的词").has_value(), "keywords: unknown word");
  // 多字关键字按最长标识符整词查表：中间有空格不是关键字
  //（“定义” 是普通标识符，“事件” 是关键字）。
  LexResult spaced = lex("定义 事件");
  std::vector<Token> body = body_tokens(spaced);
  check(body.size() == 2 && body[0].kind == TokenKind::Identifier &&
            body[0].text == "定义" && body[1].kind == TokenKind::Keyword &&
            body[1].canonical_kind == TokenKind::KwEvent,
        "keywords: 定义 事件 with space is ident + keyword");
}

void test_lexer_basic() {
  using namespace tiedirect;
  // 码点列：变量 数量 = 10
  {
    LexResult r = lex("变量 数量 = 10");
    std::vector<Token> body = body_tokens(r);
    check(body.size() == 4, "lexer: token count");
    check(body[0].canonical_kind == TokenKind::KwVar, "lexer: 变量 is VarKw");
    check(body[0].range.begin.line == 1 && body[0].range.begin.column == 1,
          "lexer: 变量 at 1:1");
    check(body[0].range.end.column == 2, "lexer: 变量 ends 1:2");
    check(body[1].text == "数量" && body[1].range.begin.column == 4,
          "lexer: 数量 at 1:4 (codepoint column)");
    check(body[2].kind == TokenKind::Assign, "lexer: = token");
    check(body[3].kind == TokenKind::IntegerLiteral && body[3].text == "10",
          "lexer: 10 int literal");
    check(!r.diags.has_errors(), "lexer: no errors on basic line");
  }
  // 全角标点归一化：，/、→ ,，：→ :
  {
    LexResult r = lex("变量 a，b、c：整数");
    std::vector<Token> body = body_tokens(r);
    check(body.size() == 8, "lexer: fullwidth token count");
    check(body[2].kind == TokenKind::Comma && body[2].text == ",",
          "lexer: ， normalized to ,");
    check(body[4].kind == TokenKind::Comma && body[4].text == ",",
          "lexer: 、 normalized to ,");
    check(body[6].kind == TokenKind::Colon && body[6].text == ":",
          "lexer: ： normalized to :");
    check(!r.diags.has_errors(), "lexer: fullwidth normalize no errors");
  }
  // 字符串内全角标点不归一化
  {
    LexResult r = lex("\"你好，世界：\"");
    std::vector<Token> body = body_tokens(r);
    check(body.size() == 1 && body[0].text == "\"你好，世界：\"",
          "lexer: fullwidth inside string kept");
  }
  // TD-F-101：全角分号（变1 量2 空3 x4 空5 =6 空7 1:8 ；:9）
  {
    LexResult r = lex("变量 x = 1；");
    check(r.diags.has_errors() && r.diags.first_error().code == "TD-F-101",
          "lexer: TD-F-101 fullwidth semicolon");
    check(r.diags.first_error().range.begin.column == 9,
          "lexer: TD-F-101 column is codepoint column");
  }
  // TD-F-101：全角括号
  {
    LexResult r = lex("（x）");
    check(r.diags.first_error().code == "TD-F-101", "lexer: TD-F-101 fullwidth paren");
  }
  // TD-F-102：标识符内全角数字
  {
    LexResult r = lex("变量 x１ = 1");
    check(r.diags.first_error().code == "TD-F-102",
          "lexer: TD-F-102 fullwidth digit in ident");
  }
  // TD-F-102：独立全角字母
  {
    LexResult r = lex("ａ = 1");
    check(r.diags.first_error().code == "TD-F-102",
          "lexer: TD-F-102 standalone fullwidth letter");
  }
  // TD-F-103：孤立 \r
  {
    LexResult r = lex("变量 x = 1\r变量 y = 2");
    check(r.diags.first_error().code == "TD-F-103", "lexer: TD-F-103 lone CR");
  }
  // \r\n 不报错，且行号正确
  {
    LexResult r = lex("变量 x = 1\r\n变量 y = 2");
    std::vector<Token> body = body_tokens(r);
    check(!r.diags.has_errors(), "lexer: CRLF ok");
    check(body.size() == 8 && body[4].range.begin.line == 2,
          "lexer: CRLF line 2");
  }
  // TD-F-104：0 开头后跟 8/9
  {
    LexResult r = lex("变量 x = 08");
    check(r.diags.first_error().code == "TD-F-104", "lexer: TD-F-104 08");
    LexResult r2 = lex("变量 x = 09");
    check(r2.diags.first_error().code == "TD-F-104", "lexer: TD-F-104 09");
    LexResult r3 = lex("变量 x = 077");
    check(!r3.diags.has_errors(), "lexer: 077 octal ok");
  }
  // 数字形态
  {
    LexResult r = lex("123 123L 0xFF 1.0F 1.0 1e5");
    std::vector<Token> body = body_tokens(r);
    check(body.size() == 6, "lexer: number token count");
    check(body[0].kind == TokenKind::IntegerLiteral, "lexer: 123 int");
    check(body[1].kind == TokenKind::LongLiteral, "lexer: 123L long");
    check(body[2].kind == TokenKind::IntegerLiteral && body[2].text == "0xFF",
          "lexer: 0xFF hex");
    check(body[3].kind == TokenKind::FloatLiteral, "lexer: 1.0F float");
    check(body[4].kind == TokenKind::DoubleLiteral, "lexer: 1.0 double");
    check(body[5].kind == TokenKind::DoubleLiteral, "lexer: 1e5 double");
  }
  // 注释剥离
  {
    LexResult r = lex("变量 x = 1 // 注释\n/* 块\n注释 */ 变量 y = 2");
    std::vector<Token> body = body_tokens(r);
    check(body.size() == 8, "lexer: comments stripped");
    check(body[4].range.begin.line == 3, "lexer: block comment spans lines");
    LexResult bad = lex("/* 未闭合");
    check(bad.diags.first_error().code == "TD-F-201",
          "lexer: unterminated block comment");
  }
  // 运算符
  {
    LexResult r = lex("a <=> b == c != d <= e >= f -> g ... h && i || j ! k");
    std::vector<Token> body = body_tokens(r);
    check(body[1].kind == TokenKind::Swap, "lexer: <=> swap");
    check(body[3].kind == TokenKind::Equal, "lexer: ==");
    check(body[5].kind == TokenKind::NotEqual, "lexer: !=");
    check(body[7].kind == TokenKind::LessEq, "lexer: <=");
    check(body[9].kind == TokenKind::GreaterEq, "lexer: >=");
    check(body[11].kind == TokenKind::Arrow, "lexer: ->");
    check(body[13].kind == TokenKind::Ellipsis, "lexer: ...");
    check(body[15].kind == TokenKind::Keyword &&
              body[15].canonical_kind == TokenKind::KwAnd,
          "lexer: && is AndKw");
    check(body[17].kind == TokenKind::Keyword &&
              body[17].canonical_kind == TokenKind::KwOr,
          "lexer: || is OrKw");
    check(body[19].kind == TokenKind::Bang, "lexer: ! is Bang");
  }
  // 移位 Token（第 4 阶段 Q_rsqrt）：`<<` / `>>` 为单 Token；
  // `<<=` 仍分词为 < + <=，`>>=` 仍为 > + >=，`>>>` 为 >> + >。
  {
    LexResult r = lex("a << b >> c");
    std::vector<Token> body = body_tokens(r);
    check(body.size() == 5, "lexer: shift token count");
    check(body[1].kind == TokenKind::ShiftLeft && body[1].text == "<<",
          "lexer: << is ShiftLeft");
    check(body[3].kind == TokenKind::ShiftRight && body[3].text == ">>",
          "lexer: >> is ShiftRight");
    LexResult r2 = lex("a <<= b >>= c");
    std::vector<Token> body2 = body_tokens(r2);
    check(body2.size() == 7, "lexer: <<= >>= token count");
    check(body2[1].kind == TokenKind::Less &&
              body2[2].kind == TokenKind::LessEq,
          "lexer: <<= is < + <=");
    check(body2[4].kind == TokenKind::Greater &&
              body2[5].kind == TokenKind::GreaterEq,
          "lexer: >>= is > + >=");
    LexResult r3 = lex("a >>> b");
    std::vector<Token> body3 = body_tokens(r3);
    check(body3.size() == 4, "lexer: >>> token count");
    check(body3[1].kind == TokenKind::ShiftRight &&
              body3[2].kind == TokenKind::Greater,
          "lexer: >>> is >> + >");
  }
  // 0x 字面量（S4-Q-8）：大写 0X、L 后缀、缺数字报 TD-F-201。
  {
    LexResult r = lex("0x5f3759df 0XFF 0xFFL 0x");
    std::vector<Token> body = body_tokens(r);
    check(body.size() == 4, "lexer: hex token count");
    check(body[0].kind == TokenKind::IntegerLiteral &&
              body[0].text == "0x5f3759df",
          "lexer: 0x5f3759df hex");
    check(body[1].kind == TokenKind::IntegerLiteral &&
              body[1].text == "0XFF",
          "lexer: 0XFF hex");
    check(body[2].kind == TokenKind::LongLiteral && body[2].text == "0xFFL",
          "lexer: 0xFFL hex long");
    check(r.diags.first_error().code == "TD-F-201",
          "lexer: 0x without digits TD-F-201");
  }
  // 注解与 # 引用词法
  {
    LexResult r = lex("@静态 @code #标题 #this.setTitle(#标题)");
    std::vector<Token> body = body_tokens(r);
    check(body[0].kind == TokenKind::At && body[1].text == "静态",
          "lexer: @静态");
    check(body[2].kind == TokenKind::At && body[3].text == "code",
          "lexer: @code");
    check(body[4].kind == TokenKind::Hash && body[5].text == "标题",
          "lexer: #标题");
    check(body[6].kind == TokenKind::Hash && body[7].text == "this",
          "lexer: #this");
  }
  // 标识符规则：$ 仅后续位置
  {
    LexResult r = lex("变量 a$b = 1");
    check(!r.diags.has_errors(), "lexer: $ inside ident ok");
    LexResult r2 = lex("$权重");
    std::vector<Token> body2 = body_tokens(r2);
    check(body2[0].kind == TokenKind::Dollar, "lexer: leading $ is Dollar token");
  }
  // CJK 标识符与 ASCII 标识符
  {
    LexResult r = lex("窗口标题 foo_bar Foo123 _x");
    std::vector<Token> body = body_tokens(r);
    check(body.size() == 4 && body[0].text == "窗口标题" &&
              body[1].text == "foo_bar" && body[2].text == "Foo123" &&
              body[3].text == "_x",
          "lexer: CJK and ASCII idents");
  }
  // 字符串未闭合
  {
    LexResult r = lex("\"未闭合");
    check(r.diags.first_error().code == "TD-F-201",
          "lexer: unterminated string TD-F-201");
  }
  // 非法 UTF-8 字节（在字符串外）
  {
    std::string src = "变量 x = 1 ";
    src.push_back(static_cast<char>(0xFF));
    LexResult r = lex(src);
    check(r.diags.first_error().code == "TD-F-101",
          "lexer: invalid UTF-8 byte TD-F-101");
  }
  // BOM 跳过
  {
    std::string src = "\xEF\xBB\xBF变量 x = 1";
    LexResult r = lex(src);
    std::vector<Token> body = body_tokens(r);
    check(!r.diags.has_errors() && body[0].range.begin.column == 1,
          "lexer: BOM skipped");
  }
}

void test_string_escapes() {
  using namespace tiedirect;
  auto decode = [](const std::string& raw) {
    Diagnostics diags;
    SourceRange range;
    return decode_string_value(raw, diags, range);
  };
  check(decode("\"a\\n\\t\\\"\\\\\"") == "a\n\t\"\\", "escapes: basic");
  check(decode("\"\\u4F60\\u597D\"") == "你好", "escapes: \\uXXXX");
  check(decode("\"\\uD83D\\uDE00\"") == "\xF0\x9F\x98\x80",
        "escapes: surrogate pair");
  check(decode("\"\"") == "", "escapes: empty string");
  // 长文本不转义：原样保留
  check(decode_long_string_value("[[a\\nb]]") == "a\\nb",
        "long string: no escape processing");
  check(decode_long_string_value("[[多行\n文本]]") == "多行\n文本",
        "long string: multiline raw");
  // 非法转义
  {
    Diagnostics diags;
    SourceRange range;
    decode_string_value("\"\\x\"", diags, range);
    check(diags.first_error().code == "TD-F-201", "escapes: invalid \\x");
  }
  {
    Diagnostics diags;
    SourceRange range;
    decode_string_value("\"\\u12\"", diags, range);
    check(diags.first_error().code == "TD-F-201", "escapes: short \\u");
  }
  {
    Diagnostics diags;
    SourceRange range;
    decode_string_value("\"\\uD83D\"", diags, range);
    check(diags.first_error().code == "TD-F-201", "escapes: lone high surrogate");
  }
  // 字符字面量
  {
    Diagnostics diags;
    SourceRange range;
    bool ok = false;
    check(decode_char_value("'A'", diags, range, ok) == 'A' && ok,
          "char: 'A'");
    check(decode_char_value("'\\n'", diags, range, ok) == '\n' && ok,
          "char: '\\n'");
    check(decode_char_value("'你'", diags, range, ok) == 0x4F60 && ok,
          "char: CJK char");
    decode_char_value("'AB'", diags, range, ok);
    check(!ok && diags.first_error().code == "TD-F-201",
          "char: multi-char rejected");
  }
}

int dump_tokens(const std::string& path) {
  std::ifstream in(path);
  if (!in) {
    std::cerr << "cannot open " << path << "\n";
    return 1;
  }
  std::stringstream buffer;
  buffer << in.rdbuf();
  std::string src = buffer.str();
  tiedirect::Diagnostics diags;
  // 诊断路径只用文件名，与调用时的目录无关，保证黄金文件可复现。
  std::string display_path = path;
  size_t slash = display_path.find_last_of("/\\");
  if (slash != std::string::npos) display_path = display_path.substr(slash + 1);
  diags.set_file_path(0, display_path);
  tiedirect::Lexer lexer(src, 0, diags);
  std::vector<tiedirect::Token> tokens = lexer.tokenize();
  for (const auto& token : tokens) {
    std::cout << token.range.begin.line << ":" << token.range.begin.column << "-"
              << token.range.end.line << ":" << token.range.end.column << " "
              << tiedirect::token_kind_name(token.kind) << " "
              << tiedirect::token_kind_name(token.canonical_kind) << " "
              << quoted(token.text) << "\n";
  }
  for (const auto& diag : diags.items()) {
    std::cout << "DIAG " << diag.code << " " << diag.file_path << ":"
              << diag.range.begin.line << ":" << diag.range.begin.column << " "
              << diag.message << "\n";
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 3 && std::string(argv[1]) == "--dump-tokens") {
    return dump_tokens(argv[2]);
  }
  test_common();
  test_keywords();
  test_lexer_basic();
  test_string_escapes();
  std::cout << "PASS " << g_passed << "/" << g_total << " assertions\n";
  return g_passed == g_total ? 0 : 1;
}
