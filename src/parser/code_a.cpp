#include "parser/code_a.h"

#include <cstdint>
#include <cstdlib>
#include <utility>

#include "lexer/lexer.h"

namespace tiedirect {

namespace {

// TD-F-504 新文案（A 子集外口径，设计 §3.8）：须含“第 3 阶段仍不支持该形态”字样。
const char* kUnsupportedMessage =
    "暂不支持：@code 的该 Java 形态不在方案 A 子集内，"
    "第 3 阶段仍不支持该形态，请改用绑定声明 + 结绳代码";

// Java 关键字表（独立于结绳关键字注册表，不混用；@code 内容是 Java，
// 标识符 Token 的文本落在此表即按关键字处理）。
bool is_java_keyword(const std::string& text) {
  static const char* kWords[] = {
      "void",    "boolean", "byte",   "char",     "short",   "int",
      "long",    "float",   "double", "public",   "private", "protected",
      "static",  "final",   "abstract", "synchronized", "native",
      "transient", "volatile", "strictfp", "if",  "else",    "for",
      "while",   "do",      "switch", "case",     "default", "try",
      "catch",   "finally", "throw",  "throws",   "return",  "break",
      "continue", "new",    "this",   "super",    "instanceof", "class",
      "interface", "enum",  "extends", "implements", "import", "package",
      "assert",  "var",     "true",   "false",    "null",
  };
  for (const char* word : kWords) {
    if (text == word) return true;
  }
  return false;
}

bool is_java_modifier(const std::string& text) {
  static const char* kWords[] = {
      "public", "private", "protected", "static", "final",
      "abstract", "synchronized", "native", "transient",
      "volatile", "strictfp",
  };
  for (const char* word : kWords) {
    if (text == word) return true;
  }
  return false;
}

bool is_primitive_or_void(const std::string& text) {
  return text == "void" || text == "boolean" || text == "byte" ||
         text == "char" || text == "short" || text == "int" ||
         text == "long" || text == "float" || text == "double";
}

// 生命周期方法清单（设计 §3.7；以 android.jar 的 Activity 方法表为准，W3 核实后定稿）。
bool is_lifecycle_name(const std::string& name) {
  static const char* kNames[] = {
      "onCreate", "onStart", "onResume", "onPause", "onStop", "onDestroy",
      "onRestart", "onSaveInstanceState", "onRestoreInstanceState",
      "onNewIntent", "onConfigurationChanged", "onLowMemory", "onBackPressed",
  };
  for (const char* n : kNames) {
    if (name == n) return true;
  }
  return false;
}

// B 的超子集关键词表（code_b.cpp 同款，只用于 B 形态判定）。
bool is_b_control_or_decl(const std::string& text) {
  static const char* kWords[] = {
      "if", "else", "for", "while", "do", "switch", "try", "catch", "finally",
      "throw", "throws", "new", "class", "interface", "void", "int", "long",
      "float", "double", "boolean", "char", "byte", "short", "public",
      "private", "protected", "static", "final", "abstract", "return",
  };
  for (const char* word : kWords) {
    if (text == word) return true;
  }
  return false;
}

// 花括号是否平衡（不平衡即第 0 阶段实测的跨结绳语句 Java 片段，整块 TD-F-504）。
bool braces_balanced(const std::vector<Token>& tokens) {
  int depth = 0;
  for (const Token& token : tokens) {
    if (token.kind == TokenKind::LBrace) ++depth;
    if (token.kind == TokenKind::RBrace) {
      --depth;
      if (depth < 0) return false;
    }
  }
  return depth == 0;
}

// 顶层（圆括号深度 0）找指定种；返回下标或 -1。
int find_top_level(const std::vector<Token>& tokens, TokenKind kind) {
  int depth = 0;
  for (size_t i = 0; i < tokens.size(); ++i) {
    TokenKind k = tokens[i].kind;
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

SourceRange range_of(const std::vector<Token>& tokens) {
  SourceRange range;
  if (tokens.empty()) return range;
  range.begin = tokens.front().range.begin;
  range.end = tokens.back().range.end;
  return range;
}

std::string join_token_text(const std::vector<Token>& tokens) {
  std::string out;
  for (size_t i = 0; i < tokens.size(); ++i) {
    if (i > 0) out.push_back(' ');
    out += tokens[i].text;
  }
  return out;
}

// ---------------- # 引用点（沿用 B 的 extract_refs 语义与 TD-F-402 口径）----------------

// 解析 tokens[pos] 处的一个 # 引用点（pos 须指在 Hash 上）。
// 成功返回 true 并推进 pos 到引用点之后；失败报 TD-F-402 并返回 false。
bool parse_hash_ref(const std::vector<Token>& tokens, size_t& pos,
                    Diagnostics& diags, CodeRef& out) {
  Token hash = tokens[pos];
  SourceRange ref_range;
  ref_range.begin = hash.range.begin;
  ref_range.end = hash.range.end;
  if (pos + 1 >= tokens.size() || tokens[pos + 1].kind != TokenKind::Identifier) {
    diags.report(Diagnostic::Level::Error, "TD-F-402", "# 后须跟引用名",
                 ref_range, "写成 #名称、#this 或 #cls<类型> 等形态");
    return false;
  }
  std::string name = tokens[pos + 1].text;
  out = CodeRef();
  out.range.begin = hash.range.begin;
  if (name == "this") {
    out.kind = CodeRefKind::This;
    out.text = "this";
    out.range.end = tokens[pos + 1].range.end;
    pos += 2;
    return true;
  }
  if (name == "cls" || name == "ncls" || name == "mem" || name == "expr" ||
      name == "get" || name == "set" || name == "sys" || name == "错误") {
    if (pos + 2 >= tokens.size() || tokens[pos + 2].kind != TokenKind::Less) {
      out.range.end = tokens[pos + 1].range.end;
      diags.report(Diagnostic::Level::Error, "TD-F-402",
                   "#" + name + " 后须跟 <…>", out.range,
                   "写成 #" + name + "<…> 形态");
      return false;
    }
    int depth = 0;
    size_t j = pos + 2;
    bool found = false;
    for (; j < tokens.size(); ++j) {
      if (tokens[j].kind == TokenKind::Less) ++depth;
      if (tokens[j].kind == TokenKind::Greater) {
        --depth;
        if (depth == 0) {
          found = true;
          break;
        }
      }
      // `>>` 并成一个 ShiftRight Token：当两个 `>` 计深度。
      if (tokens[j].kind == TokenKind::ShiftRight) {
        --depth;
        if (depth == 0) {
          found = true;
          break;
        }
        --depth;
        if (depth == 0) {
          found = true;
          break;
        }
      }
    }
    if (!found) {
      out.range.end = tokens.back().range.end;
      diags.report(Diagnostic::Level::Error, "TD-F-402",
                   "#" + name + "<…> 的尖括号未闭合", out.range, "补上 > 闭合");
      return false;
    }
    std::vector<Token> inner(tokens.begin() + static_cast<long>(pos) + 3,
                             tokens.begin() + static_cast<long>(j));
    std::string inner_text = join_token_text(inner);
    out.range.end = tokens[j].range.end;
    out.text = inner_text;
    if (name == "cls") {
      out.kind = CodeRefKind::Class;
    } else if (name == "ncls") {
      out.kind = CodeRefKind::NativeClass;
    } else if (name == "mem") {
      out.kind = CodeRefKind::Member;
      for (size_t k = 0; k + 1 < inner.size(); ++k) {
        if (inner[k].kind == TokenKind::Hash &&
            inner[k + 1].kind == TokenKind::Identifier &&
            inner[k + 1].text == "mem") {
          diags.report(Diagnostic::Level::Error, "TD-F-402",
                       "#mem 只允许一层嵌套", out.range, "去掉内层的 #mem");
          return false;
        }
      }
    } else if (name == "expr") {
      out.kind = CodeRefKind::Expr;
      // 复杂表达式须用括号包起来：未整体包在括号内又含顶层二元运算符即报 TD-F-402。
      bool wrapped = false;
      if (inner.size() >= 2 && inner.front().kind == TokenKind::LParen) {
        int d = 0;
        for (size_t k = 0; k < inner.size(); ++k) {
          if (inner[k].kind == TokenKind::LParen) ++d;
          if (inner[k].kind == TokenKind::RParen) {
            --d;
            if (d == 0 && k == inner.size() - 1) wrapped = true;
          }
        }
      }
      if (!wrapped) {
        for (const Token& token : inner) {
          TokenKind k = token.kind;
          if (k == TokenKind::Plus || k == TokenKind::Minus ||
              k == TokenKind::Star || k == TokenKind::Slash ||
              k == TokenKind::Percent || k == TokenKind::Equal ||
              k == TokenKind::NotEqual || k == TokenKind::Less ||
              k == TokenKind::Greater || k == TokenKind::LessEq ||
              k == TokenKind::GreaterEq || k == TokenKind::ShiftLeft ||
              k == TokenKind::ShiftRight || k == TokenKind::Amp ||
              k == TokenKind::Pipe || k == TokenKind::Caret ||
              token.canonical_kind == TokenKind::KwAnd ||
              token.canonical_kind == TokenKind::KwOr) {
            diags.report(Diagnostic::Level::Error, "TD-F-402",
                         "#expr 的复杂表达式须用括号包起来", out.range,
                         "写成 #expr<(表达式)>");
            return false;
          }
        }
      }
    } else if (name == "get" || name == "set") {
      out.kind = name == "get" ? CodeRefKind::Get : CodeRefKind::Set;
      // 尖括号内只能是属性名或字段访问：标识符 (. 标识符)*。
      bool ok = !inner.empty() && inner[0].kind == TokenKind::Identifier;
      for (size_t k = 1; ok && k < inner.size(); ++k) {
        if (k % 2 == 1) {
          ok = inner[k].kind == TokenKind::Dot;
        } else {
          ok = inner[k].kind == TokenKind::Identifier;
        }
      }
      if (!ok) {
        diags.report(Diagnostic::Level::Error, "TD-F-402",
                     "#" + name + "<…> 内只能写属性名或字段访问", out.range,
                     "写成 #" + name + "<属性名>");
        return false;
      }
    } else if (name == "错误") {
      // #错误<码> / #错误<信息>（第 3 段 W2，设计 §3.5）：只许在 catch
      // 块内（语义期由 resolve_error 检查上下文）；其他形态报 TD-F-402。
      out.kind = CodeRefKind::Error;
      if (inner_text != "码" && inner_text != "信息") {
        diags.report(Diagnostic::Level::Error, "TD-F-402",
                     "未知的 #错误<" + inner_text + ">", out.range,
                     "#错误 只支持 码 / 信息");
        return false;
      }
    } else {  // sys
      out.kind = CodeRefKind::Sys;
      if (inner_text != "line" && inner_text != "source" &&
          inner_text != "main_pkg" && inner_text != "time") {
        diags.report(Diagnostic::Level::Error, "TD-F-402",
                     "未知的 #sys<" + inner_text + ">", out.range,
                     "#sys 只支持 line / source / main_pkg / time");
        return false;
      }
    }
    pos = j + 1;
    return true;
  }
  // #名称
  out.kind = CodeRefKind::Name;
  out.text = name;
  out.range.end = tokens[pos + 1].range.end;
  pos += 2;
  return true;
}

// 抽出 Token 序列内的全部 # 引用点；形态错误报 TD-F-402。
// 调用方须在调用后检查 diags.has_errors()。
std::vector<CodeRef> extract_refs(const std::vector<Token>& tokens, Diagnostics& diags) {
  std::vector<CodeRef> refs;
  size_t i = 0;
  while (i < tokens.size()) {
    if (tokens[i].kind != TokenKind::Hash) {
      ++i;
      continue;
    }
    CodeRef ref;
    if (!parse_hash_ref(tokens, i, diags, ref)) return refs;
    refs.push_back(ref);
  }
  return refs;
}

}  // namespace

namespace {

// ---------------- B 形态判定（B 的三类形态由 A 全覆盖：B 接受的语句
// 仍产 CodeStmt，与 B 的 AST 一字不差；判定本身不报 TD-F-504/201，
// 只返回“是 / 否”；extract_refs 的 TD-F-402 错误照常上报）----------------

enum class BShapeResult { kB, kNotB, kError };

// 该行是否含括号不平衡（B 按行报 TD-F-201；此处只作判定，不上报）。
bool parens_balanced(const std::vector<Token>& tokens) {
  int paren = 0;
  int bracket = 0;
  for (const Token& token : tokens) {
    if (token.kind == TokenKind::LParen) ++paren;
    if (token.kind == TokenKind::RParen) --paren;
    if (token.kind == TokenKind::LBracket) ++bracket;
    if (token.kind == TokenKind::RBracket) --bracket;
    if (paren < 0 || bracket < 0) return false;
  }
  return paren == 0 && bracket == 0;
}

// 链式调用尾巴校验（B 同款）：调用之后只许继续 .方法(...)。
bool call_tail_ok(const std::vector<Token>& line, size_t lparen) {
  int depth = 0;
  size_t i = lparen;
  for (; i < line.size(); ++i) {
    if (line[i].kind == TokenKind::LParen) ++depth;
    if (line[i].kind == TokenKind::RParen) {
      --depth;
      if (depth == 0) break;
    }
  }
  size_t rest = i + 1;
  while (rest < line.size()) {
    if (line[rest].kind != TokenKind::Dot) return false;
    if (rest + 2 >= line.size() || line[rest + 1].kind != TokenKind::Identifier ||
        line[rest + 2].kind != TokenKind::LParen) {
      return false;
    }
    int d = 0;
    size_t j = rest + 2;
    for (; j < line.size(); ++j) {
      if (line[j].kind == TokenKind::LParen) ++d;
      if (line[j].kind == TokenKind::RParen) {
        --d;
        if (d == 0) break;
      }
    }
    rest = j + 1;
  }
  return true;
}

// 判定一条语句切片是否为 B 形态；是则填 out（CodeStmt，fragment 与
// refs 与 B 一致），返回 kB；否则返回 kNotB；TD-F-402 错误返回 kError。
BShapeResult try_b_shape(const std::vector<Token>& line, Arena& arena,
                         Diagnostics& diags, CodeStmt*& out) {
  out = nullptr;
  if (line.empty()) return BShapeResult::kNotB;
  if (!parens_balanced(line)) return BShapeResult::kNotB;
  SourceRange line_range = range_of(line);

  // (c) return 调用/表达式：须在关键词扫描之前判定。
  if (line[0].kind == TokenKind::Identifier && line[0].text == "return") {
    std::vector<Token> rest(line.begin() + 1, line.end());
    if (rest.empty()) return BShapeResult::kNotB;  // 裸 return 是 A 形态
    bool has_call = find_top_level(rest, TokenKind::LParen) >= 0;
    bool has_ref = false;
    for (const Token& token : rest) {
      if (token.kind == TokenKind::Hash) has_ref = true;
    }
    if (!has_call && !has_ref) return BShapeResult::kNotB;
    CodeStmt* stmt = arena.make<CodeStmt>();
    stmt->range = line_range;
    stmt->form = CodeForm::ReturnCall;
    stmt->fragment.text = join_token_text(rest);
    stmt->fragment.refs = extract_refs(rest, diags);
    if (diags.has_errors()) return BShapeResult::kError;
    out = stmt;
    return BShapeResult::kB;
  }

  // 超子集形态（B 的关键词/花括号/箭头扫描）：命中即不是 B 形态，交 Java 解析。
  for (const Token& token : line) {
    if (token.kind == TokenKind::LBrace || token.kind == TokenKind::RBrace) {
      return BShapeResult::kNotB;
    }
    if (token.kind == TokenKind::Arrow) return BShapeResult::kNotB;
    if (token.kind == TokenKind::Identifier && is_b_control_or_decl(token.text)) {
      return BShapeResult::kNotB;
    }
  }

  // (b) 赋值：lhs / rhs 至少一侧含 # 引用或调用。
  int assign_at = find_top_level(line, TokenKind::Assign);
  if (assign_at >= 0) {
    // 复合赋值（x += …）不是 B 形态：B 的 find('=') 会把 lhs 错切为
    // “x +”，脱糖必败；交 Java 解析作复合赋值（W1 与 B 唯一一处判定偏差，
    // B 接受该形态只在解析层、脱糖层 TD-I-102，从未成功编译过）。
    if (assign_at >= 1) {
      TokenKind before = line[static_cast<size_t>(assign_at) - 1].kind;
      if (before == TokenKind::Plus || before == TokenKind::Minus ||
          before == TokenKind::Star || before == TokenKind::Slash ||
          before == TokenKind::Percent || before == TokenKind::Amp ||
          before == TokenKind::Pipe || before == TokenKind::Caret ||
          before == TokenKind::Less || before == TokenKind::Greater ||
          before == TokenKind::ShiftLeft || before == TokenKind::ShiftRight) {
        return BShapeResult::kNotB;
      }
    }
    std::vector<Token> lhs(line.begin(), line.begin() + assign_at);
    std::vector<Token> rhs(line.begin() + assign_at + 1, line.end());
    if (lhs.empty() || rhs.empty()) return BShapeResult::kNotB;
    // 第 3 段 W4：B 赋值要求 RHS 为单个调用（脱糖 parse_call_fragment
    // 须见括号）；RHS 无调用时是 A 形态 Java 赋值（如 #计数 = -1、
    // #x = #y），交 Java 解析。旧判定“LHS 有 # 即 B”会把这类赋值
    // 误判为 B，脱糖 TD-I-102（RHS 非调用）。
    if (find_top_level(rhs, TokenKind::LParen) < 0)
      return BShapeResult::kNotB;
    bool lhs_ok = false;
    bool rhs_ok = false;
    for (const Token& token : lhs) {
      if (token.kind == TokenKind::Hash) lhs_ok = true;
    }
    for (const Token& token : rhs) {
      if (token.kind == TokenKind::Hash) rhs_ok = true;
    }
    if (find_top_level(rhs, TokenKind::LParen) >= 0) rhs_ok = true;
    if (!lhs_ok && !rhs_ok) return BShapeResult::kNotB;
    CodeStmt* stmt = arena.make<CodeStmt>();
    stmt->range = line_range;
    stmt->form = CodeForm::Assign;
    stmt->fragment.text = join_token_text(line);
    std::vector<CodeRef> refs = extract_refs(lhs, diags);
    if (diags.has_errors()) return BShapeResult::kError;
    std::vector<CodeRef> rhs_refs = extract_refs(rhs, diags);
    if (diags.has_errors()) return BShapeResult::kError;
    refs.insert(refs.end(), rhs_refs.begin(), rhs_refs.end());
    stmt->fragment.refs = refs;
    out = stmt;
    return BShapeResult::kB;
  }

  // (a) 单个调用表达式：须含一次顶层调用，调用名须为标识符或 >。
  int lparen = find_top_level(line, TokenKind::LParen);
  if (lparen < 1) return BShapeResult::kNotB;
  TokenKind before = line[static_cast<size_t>(lparen) - 1].kind;
  if (before != TokenKind::Identifier && before != TokenKind::Greater &&
      before != TokenKind::ShiftRight) {
    return BShapeResult::kNotB;
  }
  if (!call_tail_ok(line, static_cast<size_t>(lparen))) {
    return BShapeResult::kNotB;
  }
  // 第 3 段 W4：接收者为普通 Java 标识符/表达式（如 r.run()，r 是
  // Java 局部）时是 A 形态 Java 调用（B 的脱糖/IR 不认普通局部作
  // 接收者）；只许 #引用接收者（#this/#名称）或裸调用（foo()）为 B。
  // 接收者 = 首个顶层 '.' 之前的部分；无 '.' 即裸调用。
  {
    int dot = find_top_level(line, TokenKind::Dot);
    if (dot >= 0 && dot < lparen) {
      bool recv_has_hash = false;
      for (int i = 0; i < dot; ++i) {
        if (line[static_cast<size_t>(i)].kind == TokenKind::Hash) {
          recv_has_hash = true;
          break;
        }
      }
      if (!recv_has_hash) return BShapeResult::kNotB;
    }
  }
  CodeStmt* stmt = arena.make<CodeStmt>();
  stmt->range = line_range;
  stmt->form = CodeForm::CallExpr;
  stmt->fragment.text = join_token_text(line);
  stmt->fragment.refs = extract_refs(line, diags);
  if (diags.has_errors()) return BShapeResult::kError;
  out = stmt;
  return BShapeResult::kB;
}

// 整数字面量取值（主解析器 parse_int_value 同款：0x 十六进制、前导 0 八进制、L 后缀）。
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
  for (; i < s.size(); ++i) {
    char c = s[i];
    int digit = -1;
    if (c >= '0' && c <= '9') digit = c - '0';
    if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
    if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
    if (digit < 0 || digit >= base) break;
    value = value * static_cast<uint64_t>(base) + static_cast<uint64_t>(digit);
  }
  return static_cast<int64_t>(value);
}

}  // namespace


namespace {

struct CodeAAbort {};

// 前瞻扫描（只读下标，不消费、不报错）。
bool is_ident_token(const Token& t, const char* text) {
  return t.kind == TokenKind::Identifier && t.text == text;
}

// 扫描类型参数 <…>（含嵌套）；成功推进 j 到 > 之后。
bool scan_type_args(const std::vector<Token>& toks, size_t& j) {
  if (j >= toks.size() || toks[j].kind != TokenKind::Less) return false;
  int depth = 0;
  for (; j < toks.size(); ++j) {
    if (toks[j].kind == TokenKind::Less) ++depth;
    if (toks[j].kind == TokenKind::Greater) {
      --depth;
      if (depth == 0) {
        ++j;
        return true;
      }
    }
    // `>>` 并成一个 ShiftRight Token：当两个 `>` 计深度。
    if (toks[j].kind == TokenKind::ShiftRight) {
      --depth;
      if (depth == 0) {
        ++j;
        return true;
      }
      --depth;
      if (depth == 0) {
        ++j;
        return true;
      }
    }
  }
  return false;
}

// 扫描一个类型：[限定名 | 基本类型名] [类型参数] [数组后缀]。
bool scan_type(const std::vector<Token>& toks, size_t& j) {
  if (j >= toks.size()) return false;
  const Token& t = toks[j];
  if (t.kind != TokenKind::Identifier) return false;
  ++j;  // 类型名首段（基本类型名与限定名首段同形）
  while (j + 1 < toks.size() && toks[j].kind == TokenKind::Dot &&
         toks[j + 1].kind == TokenKind::Identifier) {
    j += 2;
  }
  if (j < toks.size() && toks[j].kind == TokenKind::Less) {
    if (!scan_type_args(toks, j)) return false;
  }
  while (j + 1 < toks.size() && toks[j].kind == TokenKind::LBracket &&
         toks[j + 1].kind == TokenKind::RBracket) {
    j += 2;
  }
  return true;
}

// 找 open 处括号的配对闭括号下标；找不到返回 npos。
size_t find_matching(const std::vector<Token>& toks, size_t open, TokenKind open_kind,
                     TokenKind close_kind) {
  static const size_t npos = static_cast<size_t>(-1);
  int depth = 0;
  for (size_t i = open; i < toks.size(); ++i) {
    if (toks[i].kind == open_kind) ++depth;
    if (toks[i].kind == close_kind) {
      --depth;
      if (depth == 0) return i;
    }
  }
  return npos;
}

// 跳过 throws 类型表（j 须指在 throws 上或其后）；成功返回 true。
bool skip_throws(const std::vector<Token>& toks, size_t& j) {
  if (j < toks.size() && is_ident_token(toks[j], "throws")) {
    ++j;
    if (!scan_type(toks, j)) return false;
    while (j < toks.size() && toks[j].kind == TokenKind::Comma) {
      ++j;
      if (!scan_type(toks, j)) return false;
    }
  }
  return true;
}

class CodeAParserImpl {
 public:
  CodeAParserImpl(const std::vector<Token>& body, Arena& arena, Diagnostics& diags,
                  const SourceRange& whole_range)
      : toks_(body), arena_(arena), diags_(diags), whole_range_(whole_range) {}

  AstStmt* parse_statements_top() {
    std::vector<AstStmt*> stmts = parse_statement_list_until_end();
    if (stmts.empty()) {
      fail("TD-F-201", "@code 块为空", whole_range_, "在 @code 内写出 Java 语句");
    }
    if (stmts.size() == 1) return stmts[0];
    BlockStmt* block = arena_.make<BlockStmt>();
    block->stmts = stmts;
    block->range = whole_range_;
    return block;
  }

  CodeExpr* parse_value_expr() {
    std::vector<Token> slice(toks_.begin(), toks_.end());
    CodeStmt* b_stmt = nullptr;
    BShapeResult r = try_b_shape(slice, arena_, diags_, b_stmt);
    if (r == BShapeResult::kError) throw CodeAAbort{};
    if (r == BShapeResult::kB) {
      CodeExpr* expr = arena_.make<CodeExpr>();
      expr->form = b_stmt->form;
      expr->fragment = b_stmt->fragment;
      expr->range = b_stmt->range;
      return expr;
    }
    // 其余 Java 表达式：解析一次作语法校验，CodeExpr 只保留文本片段与 # 引用
    //（与 B 的文本形态一致；降法待 W2/W3）。
    parse_expression();
    if (!at_end()) {
      fail_at_current("TD-F-201", "行内 code 后有多余内容", "值位置只写一个 Java 表达式");
    }
    CodeExpr* expr = arena_.make<CodeExpr>();
    expr->form = CodeForm::JavaExpr;
    expr->fragment.text = join_token_text(slice);
    expr->fragment.refs = extract_refs(slice, diags_);
    if (diags_.has_errors()) throw CodeAAbort{};
    expr->range = range_of(slice);
    return expr;
  }

 private:
  // ---- 游标 ----
  static const Token& eof_token() {
    static const Token kEof = [] {
      Token t;
      t.kind = TokenKind::EndOfFile;
      t.canonical_kind = TokenKind::EndOfFile;
      return t;
    }();
    return kEof;
  }
  const Token& current() const {
    return pos_ < toks_.size() ? toks_[pos_] : eof_token();
  }
  const Token& peek(size_t k) const {
    size_t i = pos_ + k;
    return i < toks_.size() ? toks_[i] : eof_token();
  }
  const Token& prev() const {
    return pos_ > 0 ? toks_[pos_ - 1] : eof_token();
  }
  bool at_end() const { return pos_ >= toks_.size(); }
  bool check(TokenKind kind) const { return !at_end() && toks_[pos_].kind == kind; }
  bool is_ident(const char* text) const {
    return !at_end() && toks_[pos_].kind == TokenKind::Identifier &&
           toks_[pos_].text == text;
  }
  const Token& advance() {
    const Token& t = current();
    if (!at_end()) ++pos_;
    return t;
  }
  bool match(TokenKind kind) {
    if (!check(kind)) return false;
    advance();
    return true;
  }
  Token expect(TokenKind kind, const char* what) {
    if (check(kind)) return advance();
    fail_at_current("TD-F-201",
                    std::string("期望 ") + what + "，实际为 " + describe_current(),
                    "检查该位置的写法");
  }
  // 泛型闭合 `>`：嵌套泛型 `>>` 由词法器并成一个 ShiftRight Token；
  // 类型位置期望单个 `>` 时消费其中一个，另一个记为待用（与原生
  // Parser::consume_close_angle 同款）。
  void consume_close_angle() {
    if (pending_greater_ > 0) {
      --pending_greater_;
      return;
    }
    if (check(TokenKind::ShiftRight)) {
      advance();
      pending_greater_ = 1;
      return;
    }
    expect(TokenKind::Greater, ">");
  }
  Token expect_identifier(const char* what) {
    if (!at_end() && current().kind == TokenKind::Identifier) return advance();
    fail_at_current("TD-F-201",
                    std::string("期望") + what + "，实际为 " + describe_current(),
                    "写出一个标识符");
  }

  // ---- 诊断 ----
  [[noreturn]] void fail(const std::string& code, const std::string& message,
                         const SourceRange& range, const std::string& hint = "") {
    diags_.report(Diagnostic::Level::Error, code, message, range, hint);
    throw CodeAAbort{};
  }
  [[noreturn]] void fail_at_current(const std::string& code,
                                    const std::string& message,
                                    const std::string& hint = "") {
    fail(code, message, current().range, hint);
  }
  [[noreturn]] void fail_unsupported(const std::string& hint) {
    fail("TD-F-504", kUnsupportedMessage, whole_range_, hint);
  }
  std::string describe_current() const {
    const Token& t = current();
    if (t.kind == TokenKind::EndOfFile) return "文件结束";
    if (t.kind == TokenKind::Identifier) return "标识符 " + t.text;
    if (t.kind == TokenKind::Keyword) {
      return std::string("关键字 ") + token_kind_name(t.canonical_kind);
    }
    return std::string("“") + t.text + "”";
  }
  static SourceRange range_from(const Token& begin, const Token& end) {
    SourceRange r;
    r.begin = begin.range.begin;
    r.end = end.range.end;
    return r;
  }
  static SourceRange range_from(const SourceLoc& begin, const SourceLoc& end) {
    SourceRange r;
    r.begin = begin;
    r.end = end;
    return r;
  }

  // ---- B 形态兼容 ----
  // 语句切片是 B 形态时返回 CodeStmt（与 B 的 AST 一致），否则返回原 Java 节点。
  // 切片去掉末尾分号（B 的切片不含分号）。
  AstStmt* maybe_b_shape(size_t start, AstStmt* java_stmt) {
    size_t end = pos_;
    if (end > start && toks_[end - 1].kind == TokenKind::Semicolon) --end;
    if (end <= start) return java_stmt;
    std::vector<Token> slice(toks_.begin() + static_cast<long>(start),
                             toks_.begin() + static_cast<long>(end));
    CodeStmt* b_stmt = nullptr;
    BShapeResult r = try_b_shape(slice, arena_, diags_, b_stmt);
    if (r == BShapeResult::kError) throw CodeAAbort{};
    if (r == BShapeResult::kB) return b_stmt;
    return java_stmt;
  }

  // ---- 语句 ----
  std::vector<AstStmt*> parse_statement_list_until_end() {
    std::vector<AstStmt*> out;
    while (!at_end()) {
      if (check(TokenKind::Semicolon)) {
        advance();
        continue;
      }
      AstStmt* stmt = parse_statement();
      if (stmt != nullptr) out.push_back(stmt);
    }
    return out;
  }

  std::vector<AstStmt*> parse_statement_list_until_rbrace() {
    std::vector<AstStmt*> out;
    while (!at_end() && !check(TokenKind::RBrace)) {
      if (check(TokenKind::Semicolon)) {
        advance();
        continue;
      }
      AstStmt* stmt = parse_statement();
      if (stmt != nullptr) out.push_back(stmt);
    }
    return out;
  }

  BlockStmt* parse_block() {
    Token begin = expect(TokenKind::LBrace, "{");
    std::vector<AstStmt*> stmts = parse_statement_list_until_rbrace();
    if (at_end()) {
      fail("TD-F-201", "语句块未闭合，缺少 }", begin.range, "补上 } 闭合语句块");
    }
    Token end = advance();  // }
    BlockStmt* block = arena_.make<BlockStmt>();
    block->stmts = stmts;
    block->range = range_from(begin, end);
    return block;
  }

  BlockStmt* parse_block_or_single() {
    if (check(TokenKind::LBrace)) return parse_block();
    AstStmt* single = parse_statement();
    BlockStmt* block = arena_.make<BlockStmt>();
    if (single != nullptr) block->stmts.push_back(single);
    block->range = single != nullptr ? single->range : current().range;
    return block;
  }

  // 语句末尾：; 优先；缺分号时，下一 Token 已换行、或为 }、或流已尽，
  // 视为该语句结束（B 的按行语义延续）；同一行内缺分号报 TD-F-201。
  void expect_stmt_end() {
    if (check(TokenKind::Semicolon)) {
      advance();
      return;
    }
    if (at_end()) return;
    if (check(TokenKind::RBrace)) return;
    if (current().range.begin.line > prev().range.begin.line) return;
    fail_at_current("TD-F-201", "语句后缺少 ;", "在语句末尾加上 ;");
  }

  AstStmt* parse_statement() {
    size_t start = pos_;
    if (check(TokenKind::Semicolon)) {
      advance();
      return nullptr;  // 空语句
    }
    if (check(TokenKind::LBrace)) {
      fail_unsupported("裸块 { … } 只可作 if/循环/try 的体，不能作独立语句");
    }
    if (check(TokenKind::At)) {
      fail_unsupported("注解不在方案 A 子集内");
    }
    if (is_ident("switch")) {
      fail_unsupported("switch 请改用 假如");
    }
    if (is_ident("synchronized")) {
      fail_unsupported("synchronized 不在方案 A 子集内");
    }
    if (is_ident("assert")) {
      fail_unsupported("assert 不在方案 A 子集内");
    }
    if (is_ident("class") || is_ident("interface") || is_ident("enum")) {
      fail_unsupported("类/接口/枚举声明不在方案 A 子集内");
    }
    if (is_ident("package") || is_ident("import")) {
      fail_unsupported("包/导入声明不在方案 A 子集内");
    }
    if (is_ident("case") || is_ident("default")) {
      fail_unsupported("case/default 只在 switch 内出现，switch 不在方案 A 子集内");
    }
    if (is_ident("extends") || is_ident("implements")) {
      fail_unsupported("继承/实现声明不在方案 A 子集内");
    }
    if (is_ident("if")) return parse_if();
    if (is_ident("for")) return parse_for();
    if (is_ident("while")) return parse_while();
    if (is_ident("do")) return parse_do_while();
    if (is_ident("try")) return parse_try();
    if (is_ident("return")) return parse_return(start);
    if (is_ident("throw")) return parse_throw();
    if (is_ident("break") || is_ident("continue")) return parse_break_continue();
    if (looks_like_method_decl()) return parse_method_decl_stmt();
    if (looks_like_field_decl()) {
      fail_unsupported("字段声明不在方案 A 子集内");
    }
    if (looks_like_var_decl()) {
      std::vector<JavaVarDecl*> decls = parse_var_decl_list();
      if (decls.size() == 1) return decls[0];
      BlockStmt* block = arena_.make<BlockStmt>();
      for (JavaVarDecl* d : decls) block->stmts.push_back(d);
      block->range = range_from(toks_[start], prev());
      return block;
    }
    // 表达式语句（含赋值）
    AstExpr* expr = parse_expression();
    expect_stmt_end();
    JavaExprStmt* stmt = arena_.make<JavaExprStmt>();
    stmt->expr = expr;
    stmt->range = range_from(toks_[start], prev());
    return maybe_b_shape(start, stmt);
  }

  JavaIfStmt* parse_if() {
    Token begin = advance();  // if
    expect(TokenKind::LParen, "(");
    AstExpr* cond = parse_expression();
    expect(TokenKind::RParen, ")");
    JavaIfStmt* stmt = arena_.make<JavaIfStmt>();
    stmt->cond = cond;
    stmt->then_block = parse_block_or_single();
    while (is_ident("else")) {
      advance();  // else
      if (is_ident("if")) {
        Token else_if_begin = advance();  // if
        expect(TokenKind::LParen, "(");
        AstExpr* elif_cond = parse_expression();
        expect(TokenKind::RParen, ")");
        BlockStmt* elif_block = parse_block_or_single();
        JavaIfStmt::ElseIf branch;
        branch.cond = elif_cond;
        branch.block = elif_block;
        branch.range = range_from(else_if_begin, prev());
        stmt->else_ifs.push_back(branch);
        continue;
      }
      stmt->else_block = parse_block_or_single();
      break;
    }
    stmt->range = range_from(begin, prev());
    return stmt;
  }

  JavaWhileStmt* parse_while() {
    Token begin = advance();  // while
    expect(TokenKind::LParen, "(");
    AstExpr* cond = parse_expression();
    expect(TokenKind::RParen, ")");
    ++loop_depth_;
    BlockStmt* body = parse_block_or_single();
    --loop_depth_;
    JavaWhileStmt* stmt = arena_.make<JavaWhileStmt>();
    stmt->cond = cond;
    stmt->body = body;
    stmt->range = range_from(begin, prev());
    return stmt;
  }

  JavaDoWhileStmt* parse_do_while() {
    Token begin = advance();  // do
    ++loop_depth_;
    BlockStmt* body = parse_block_or_single();
    --loop_depth_;
    if (!is_ident("while")) {
      fail_at_current("TD-F-201", "do 后缺少 while", "写成“do { … } while (条件);”");
    }
    advance();  // while
    expect(TokenKind::LParen, "(");
    AstExpr* cond = parse_expression();
    expect(TokenKind::RParen, ")");
    expect_stmt_end();
    JavaDoWhileStmt* stmt = arena_.make<JavaDoWhileStmt>();
    stmt->body = body;
    stmt->cond = cond;
    stmt->range = range_from(begin, prev());
    return stmt;
  }

  bool looks_like_enhanced_for() {
    size_t j = pos_;
    if (j < toks_.size() && is_ident_token(toks_[j], "final")) ++j;
    if (!scan_type(toks_, j)) return false;
    if (j >= toks_.size() || toks_[j].kind != TokenKind::Identifier) return false;
    ++j;
    return j < toks_.size() && toks_[j].kind == TokenKind::Colon;
  }

  JavaForStmt* parse_for() {
    Token begin = advance();  // for
    expect(TokenKind::LParen, "(");
    JavaForStmt* stmt = arena_.make<JavaForStmt>();
    if (looks_like_enhanced_for()) {
      stmt->is_enhanced = true;
      std::vector<JavaVarDecl*> vars = parse_var_declarators();
      if (vars.size() != 1) {
        fail("TD-F-201", "增强 for 只许声明一个循环变量", begin.range,
             "写成“for (类型 变量 : 集合)”");
      }
      stmt->enhanced_var = vars[0];
      if (!check(TokenKind::Colon)) {
        fail_at_current("TD-F-201", "增强 for 缺少 :",
                        "写成“for (类型 变量 : 集合)”");
      }
      advance();  // :
      stmt->iterable = parse_expression();
      expect(TokenKind::RParen, ")");
      ++loop_depth_;
      stmt->body = parse_block_or_single();
      --loop_depth_;
      stmt->range = range_from(begin, prev());
      return stmt;
    }
    // 传统三段式
    if (!check(TokenKind::Semicolon)) {
      if (looks_like_var_decl()) {
        std::vector<JavaVarDecl*> vars = parse_var_declarators();
        for (JavaVarDecl* v : vars) stmt->inits.push_back(v);
      } else {
        while (true) {
          AstExpr* e = parse_expression();
          JavaExprStmt* es = arena_.make<JavaExprStmt>();
          es->expr = e;
          es->range = e->range;
          stmt->inits.push_back(es);
          if (!check(TokenKind::Comma)) break;
          advance();
        }
        if (check(TokenKind::Colon)) {
          fail_at_current("TD-F-201", "增强 for 须声明循环变量",
                          "写成“for (类型 变量 : 集合)”");
        }
      }
    }
    expect(TokenKind::Semicolon, ";");
    if (!check(TokenKind::Semicolon)) {
      stmt->cond = parse_expression();
    }
    expect(TokenKind::Semicolon, ";");
    if (!check(TokenKind::RParen)) {
      while (true) {
        AstExpr* e = parse_expression();
        JavaExprStmt* es = arena_.make<JavaExprStmt>();
        es->expr = e;
        es->range = e->range;
        stmt->updates.push_back(es);
        if (!check(TokenKind::Comma)) break;
        advance();
      }
    }
    expect(TokenKind::RParen, ")");
    ++loop_depth_;
    stmt->body = parse_block_or_single();
    --loop_depth_;
    stmt->range = range_from(begin, prev());
    return stmt;
  }

  JavaTryStmt* parse_try() {
    Token begin = advance();  // try
    if (check(TokenKind::LParen)) {
      fail_unsupported("try-with-resources 不在方案 A 子集内");
    }
    JavaTryStmt* stmt = arena_.make<JavaTryStmt>();
    stmt->try_block = parse_block();  // try 体须为块
    bool any_catch = false;
    while (is_ident("catch")) {
      Token catch_begin = advance();
      expect(TokenKind::LParen, "(");
      if (is_ident("final")) advance();
      JavaTryStmt::CatchClause clause;
      clause.types.push_back(parse_type());
      while (check(TokenKind::Pipe)) {
        advance();
        clause.types.push_back(parse_type());
      }
      Token var = expect_identifier("catch 参数名");
      clause.var_name = var.text;
      expect(TokenKind::RParen, ")");
      clause.block = parse_block();
      clause.range = range_from(catch_begin, prev());
      stmt->catches.push_back(clause);
      any_catch = true;
    }
    if (is_ident("finally")) {
      advance();
      stmt->finally_block = parse_block();
    }
    if (!any_catch && stmt->finally_block == nullptr) {
      fail("TD-F-201", "try 后须跟 catch 或 finally", begin.range,
           "补上 catch 或 finally");
    }
    stmt->range = range_from(begin, prev());
    return stmt;
  }

  AstStmt* parse_return(size_t start) {
    Token begin = advance();  // return
    JavaReturnStmt* stmt = arena_.make<JavaReturnStmt>();
    if (!check(TokenKind::Semicolon) && !check(TokenKind::RBrace) && !at_end()) {
      stmt->expr = parse_expression();
    }
    expect_stmt_end();
    stmt->range = range_from(begin, prev());
    return maybe_b_shape(start, stmt);
  }

  JavaThrowStmt* parse_throw() {
    Token begin = advance();  // throw
    AstExpr* expr = parse_expression();
    if (dynamic_cast<JavaNewExpr*>(expr) == nullptr) {
      fail_unsupported("throw 只许 throw new <已绑定异常>(…)");
    }
    expect_stmt_end();
    JavaThrowStmt* stmt = arena_.make<JavaThrowStmt>();
    stmt->expr = expr;
    stmt->range = range_from(begin, prev());
    return stmt;
  }

  AstStmt* parse_break_continue() {
    Token kw = advance();  // break / continue
    bool is_break = kw.text == "break";
    if (loop_depth_ == 0) {
      fail("TD-F-201", is_break ? "break 只许在循环内" : "continue 只许在循环内",
           kw.range, "把 break/continue 移到循环体内");
    }
    expect_stmt_end();
    AstStmt* stmt = is_break ? static_cast<AstStmt*>(arena_.make<JavaBreakStmt>())
                             : static_cast<AstStmt*>(arena_.make<JavaContinueStmt>());
    stmt->range = range_from(kw, prev());
    return stmt;
  }

  // ---- 声明前瞻 ----
  bool looks_like_method_decl() {
    size_t j = pos_;
    while (j < toks_.size() && toks_[j].kind == TokenKind::Identifier &&
           is_java_modifier(toks_[j].text)) {
      ++j;
    }
    // 有返回类型：Type Ident (
    {
      size_t k = j;
      if (scan_type(toks_, k) && k < toks_.size() &&
          toks_[k].kind == TokenKind::Identifier) {
        ++k;  // 方法名
        if (k < toks_.size() && toks_[k].kind == TokenKind::LParen) {
          size_t close =
              find_matching(toks_, k, TokenKind::LParen, TokenKind::RParen);
          if (close != static_cast<size_t>(-1)) {
            size_t after = close + 1;
            if (skip_throws(toks_, after) && after < toks_.size() &&
                (toks_[after].kind == TokenKind::LBrace ||
                 toks_[after].kind == TokenKind::Semicolon)) {
              return true;
            }
          }
        }
      }
    }
    // 无返回类型：Ident (（只认 {；普通调用 foo(); 以 ; 结尾，不得误判）
    if (j < toks_.size() && toks_[j].kind == TokenKind::Identifier) {
      ++j;
      if (j < toks_.size() && toks_[j].kind == TokenKind::LParen) {
        size_t close =
            find_matching(toks_, j, TokenKind::LParen, TokenKind::RParen);
        if (close != static_cast<size_t>(-1)) {
          size_t after = close + 1;
          if (skip_throws(toks_, after) && after < toks_.size() &&
              toks_[after].kind == TokenKind::LBrace) {
            return true;
          }
        }
      }
    }
    return false;
  }

  bool looks_like_field_decl() {
    size_t j = pos_;
    bool saw_modifier = false;
    bool only_final = true;
    while (j < toks_.size() && toks_[j].kind == TokenKind::Identifier &&
           is_java_modifier(toks_[j].text)) {
      saw_modifier = true;
      if (toks_[j].text != "final") only_final = false;
      ++j;
    }
    if (!saw_modifier || only_final) return false;
    // static 初始化块：static { … }
    if (j < toks_.size() && toks_[j].kind == TokenKind::LBrace) return true;
    if (!scan_type(toks_, j)) return false;
    if (j >= toks_.size() || toks_[j].kind != TokenKind::Identifier) return false;
    ++j;  // 字段名
    while (j + 1 < toks_.size() && toks_[j].kind == TokenKind::LBracket &&
           toks_[j + 1].kind == TokenKind::RBracket) {
      j += 2;
    }
    if (j >= toks_.size()) return false;
    return toks_[j].kind == TokenKind::Semicolon ||
           toks_[j].kind == TokenKind::Assign ||
           toks_[j].kind == TokenKind::Comma;
  }

  bool looks_like_var_decl() {
    size_t j = pos_;
    if (j < toks_.size() && is_ident_token(toks_[j], "final")) ++j;
    if (!scan_type(toks_, j)) return false;
    if (j >= toks_.size() || toks_[j].kind != TokenKind::Identifier) return false;
    ++j;  // 变量名
    while (j + 1 < toks_.size() && toks_[j].kind == TokenKind::LBracket &&
           toks_[j + 1].kind == TokenKind::RBracket) {
      j += 2;
    }
    if (j >= toks_.size()) return false;
    return toks_[j].kind == TokenKind::Semicolon ||
           toks_[j].kind == TokenKind::Assign ||
           toks_[j].kind == TokenKind::Comma;
  }

  AstStmt* parse_method_decl_stmt() {
    Token begin = current();
    std::vector<std::string> modifiers;
    while (current().kind == TokenKind::Identifier &&
           is_java_modifier(current().text)) {
      modifiers.push_back(current().text);
      advance();
    }
    // 返回类型（可缺省；缺失时 W2 按签名不一致报 TD-F-511）。
    TypeRef* return_type = nullptr;
    {
      size_t j = pos_;
      if (scan_type(toks_, j) && j < toks_.size() &&
          toks_[j].kind == TokenKind::Identifier) {
        return_type = parse_type();
      }
    }
    Token name_tok = expect_identifier("方法名");
    std::string name = name_tok.text;
    expect(TokenKind::LParen, "(");
    std::vector<Param> params = parse_params();
    expect(TokenKind::RParen, ")");
    if (check(TokenKind::Semicolon)) {
      fail_unsupported("无方法体的方法声明（native/abstract 方法）不在方案 A 子集内");
    }
    if (is_ident("throws")) {
      fail_unsupported("throws 声明不在方案 A 子集内");
    }
    BlockStmt* body = parse_block();
    if (!is_lifecycle_name(name)) {
      fail_unsupported("方法声明不在方案 A 子集内（除生命周期覆写外）");
    }
    JavaLifecycleMethod* method = arena_.make<JavaLifecycleMethod>();
    method->modifiers = modifiers;
    method->return_type = return_type;
    method->name = name;
    method->params = params;
    method->body = body;
    method->range = range_from(begin, prev());
    return method;
  }

  std::vector<Param> parse_params() {
    std::vector<Param> params;
    if (check(TokenKind::RParen)) return params;
    while (true) {
      if (is_ident("final")) advance();
      TypeRef* type = parse_type();
      if (check(TokenKind::Ellipsis)) {
        advance();
        TypeRef* arr = arena_.make<TypeRef>();
        arr->array_element = type;
        arr->range = type->range;
        type = arr;
      }
      Token name_tok = expect_identifier("参数名");
      Param p;
      p.name = name_tok.text;
      p.type = type;
      p.range.begin = type->range.begin;
      p.range.end = name_tok.range.end;
      params.push_back(p);
      if (!check(TokenKind::Comma)) break;
      advance();
    }
    return params;
  }

  // 变量声明项（不含末尾分号；for-init 与增强 for 共用）。
  std::vector<JavaVarDecl*> parse_var_declarators() {
    bool is_final = false;
    if (is_ident("final")) {
      advance();
      is_final = true;
    }
    Token type_begin = current();
    TypeRef* type = parse_type();
    bool is_var = type_begin.kind == TokenKind::Identifier &&
                  type_begin.text == "var" && type->name == "var" &&
                  type->generic_args.empty() && type->array_element == nullptr;
    std::vector<JavaVarDecl*> out;
    while (true) {
      Token name_tok = expect_identifier("变量名");
      TypeRef* decl_type = type;
      int array_dims = 0;
      while (check(TokenKind::LBracket)) {
        advance();
        expect(TokenKind::RBracket, "]");
        ++array_dims;
      }
      if (is_var && array_dims > 0) {
        fail("TD-F-201", "var 声明的变量名后不能写 []", name_tok.range,
             "去掉 [] 或写明数组类型");
      }
      for (int i = 0; i < array_dims; ++i) {
        TypeRef* arr = arena_.make<TypeRef>();
        arr->array_element = decl_type;
        arr->range = decl_type->range;
        decl_type = arr;
      }
      JavaVarDecl* decl = arena_.make<JavaVarDecl>();
      decl->is_final = is_final;
      decl->is_var = is_var;
      decl->type = is_var ? nullptr : decl_type;
      decl->name = name_tok.text;
      if (check(TokenKind::Assign)) {
        advance();
        decl->init = parse_expression();
      } else if (is_var) {
        fail("TD-F-512", "var 声明须带初始化器（var 的类型由初始化表达式推断）",
             name_tok.range, "写成“var 变量名 = 表达式”");
      }
      decl->range = range_from(type_begin, prev());
      out.push_back(decl);
      if (!check(TokenKind::Comma)) break;
      advance();
    }
    return out;
  }

  std::vector<JavaVarDecl*> parse_var_decl_list() {
    std::vector<JavaVarDecl*> decls = parse_var_declarators();
    expect_stmt_end();
    return decls;
  }

  // ---- 类型 ----
  TypeRef* parse_type() {
    Token begin = current();
    TypeRef* type = arena_.make<TypeRef>();
    if (current().kind == TokenKind::Identifier) {
      std::string name = current().text;
      if (is_primitive_or_void(name)) {
        advance();
        type->name = name;
      } else {
        std::string qualified = expect_identifier("类型名").text;
        while (check(TokenKind::Dot)) {
          advance();
          qualified += ".";
          qualified += expect_identifier("类型名").text;
        }
        type->name = qualified;
      }
    } else {
      fail_at_current("TD-F-201", "期望类型名", "写出 Java 类型名");
    }
    // 类型参数 <T, …>；? 通配符（含 extends/super 界）只作形态接受。
    if (check(TokenKind::Less)) {
      advance();
      if (check(TokenKind::Greater)) {
        fail_at_current("TD-F-201", "类型参数不能为空", "写出类型参数，或去掉 <>");
      }
      while (true) {
        if (check(TokenKind::Question)) {
          advance();
          if (is_ident("extends") || is_ident("super")) {
            advance();
            parse_type();
          }
        } else {
          type->generic_args.push_back(parse_type());
        }
        if (check(TokenKind::Comma)) {
          advance();
          continue;
        }
        break;
      }
      consume_close_angle();  // 泛型闭合（嵌套泛型 `>>` 拆分，见上）
    }
    // 数组后缀 []
    while (check(TokenKind::LBracket) && peek(1).kind == TokenKind::RBracket) {
      advance();
      advance();
      TypeRef* arr = arena_.make<TypeRef>();
      arr->array_element = type;
      arr->range = type->range;
      type = arr;
    }
    type->range = range_from(begin, prev());
    return type;
  }

  // ---- new / 匿名类 / lambda ----
  AstExpr* parse_array_init() {
    Token begin = expect(TokenKind::LBrace, "{");
    ArrayLiteralExpr* array = arena_.make<ArrayLiteralExpr>();
    if (!check(TokenKind::RBrace)) {
      while (true) {
        array->elements.push_back(parse_expression());
        if (check(TokenKind::Comma)) {
          advance();
          if (check(TokenKind::RBrace)) break;  // 尾部逗号
          continue;
        }
        break;
      }
    }
    expect(TokenKind::RBrace, "}");
    array->range = range_from(begin, prev());
    return array;
  }

  std::vector<AstExpr*> parse_call_args() {
    std::vector<AstExpr*> args;
    if (check(TokenKind::RParen)) return args;
    while (true) {
      args.push_back(parse_expression());
      if (check(TokenKind::Comma)) {
        advance();
        continue;
      }
      break;
    }
    return args;
  }

  AstExpr* parse_new() {
    Token begin = advance();  // new
    if (current().kind != TokenKind::Identifier) {
      fail_at_current("TD-F-201", "new 后须跟类型名",
                      "写成“new 类型(…)”或“new 类型[长度]”");
    }
    TypeRef* type = arena_.make<TypeRef>();
    {
      std::string qualified;
      if (is_primitive_or_void(current().text)) {
        qualified = current().text;
        advance();
      } else {
        qualified = expect_identifier("类型名").text;
        while (check(TokenKind::Dot)) {
          advance();
          qualified += ".";
          qualified += expect_identifier("类型名").text;
        }
      }
      type->name = qualified;
      type->range = range_from(begin, prev());
    }
    // 泛型实例化 / 菱形：不在 A 子集内。
    if (check(TokenKind::Less)) {
      fail_unsupported("泛型实例化（new 类型<…>(…) / 菱形 <>）不在方案 A 子集内");
    }
    JavaNewExpr* expr = arena_.make<JavaNewExpr>();
    expr->type = type;
    if (check(TokenKind::LBracket)) {
      // 数组创建：new T[n][m] / new T[] {…}
      expr->is_array = true;
      while (check(TokenKind::LBracket)) {
        advance();
        if (check(TokenKind::RBracket)) {
          advance();
          expr->array_sizes.push_back(nullptr);
        } else {
          expr->array_sizes.push_back(parse_expression());
          expect(TokenKind::RBracket, "]");
        }
      }
      if (check(TokenKind::LBrace)) {
        expr->array_init = parse_array_init();
      }
      expr->range = range_from(begin, prev());
      return expr;
    }
    // 对象创建：new T(参数) [匿名类体]
    expect(TokenKind::LParen, "(");
    expr->args = parse_call_args();
    expect(TokenKind::RParen, ")");
    if (check(TokenKind::LBrace)) {
      expr->is_anonymous = true;
      expr->anon_methods = parse_anon_body();
    }
    expr->range = range_from(begin, prev());
    return expr;
  }

  std::vector<JavaAnonMethod*> parse_anon_body() {
    Token begin = expect(TokenKind::LBrace, "{");
    if (anon_depth_ >= 2) {
      fail("TD-F-510", "匿名类/lambda 嵌套只许一层", begin.range,
           "把内层匿名类/lambda 抽成具名方法或独立语句");
    }
    ++anon_depth_;
    int saved_loop = loop_depth_;
    loop_depth_ = 0;  // 匿名类方法体内的 break/continue 不属于外层循环
    std::vector<JavaAnonMethod*> methods;
    while (!at_end() && !check(TokenKind::RBrace)) {
      if (check(TokenKind::Semicolon)) {
        advance();
        continue;
      }
      if (check(TokenKind::LBrace)) {
        fail_unsupported("匿名类内的实例初始化块不在方案 A 子集内");
      }
      // 匿名类体内只许方法声明（签名一致性由 W2 的 TD-F-510 检查）。
      if (!looks_like_method_decl()) {
        if (looks_like_field_decl()) {
          fail_unsupported("匿名类内的字段声明不在方案 A 子集内");
        }
        fail_at_current("TD-F-201", "匿名类体内只许写方法声明",
                        "写出“修饰符 返回类型 方法名(参数) { … }”");
      }
      methods.push_back(parse_anon_method());
    }
    if (at_end()) {
      fail("TD-F-201", "匿名类体未闭合，缺少 }", begin.range,
           "补上 } 闭合匿名类体");
    }
    advance();  // }
    loop_depth_ = saved_loop;
    --anon_depth_;
    // 多方法匿名类在解析期只要求非空；方法数边界由 sema 按基类型判定
    // （P3-3 拓宽：回调接口/回调抽象类的匿名实现允许多方法；非回调的
    // 多方法匿名类在 sema 报 TD-F-510）。
    if (methods.empty()) {
      fail("TD-F-510", "匿名类须含一个覆写方法",
           range_from(begin, prev()), "写出一个覆写方法");
    }
    return methods;
  }

  JavaAnonMethod* parse_anon_method() {
    Token begin = current();
    JavaAnonMethod* method = arena_.make<JavaAnonMethod>();
    while (current().kind == TokenKind::Identifier &&
           is_java_modifier(current().text)) {
      method->modifiers.push_back(current().text);
      advance();
    }
    {
      size_t j = pos_;
      if (scan_type(toks_, j) && j < toks_.size() &&
          toks_[j].kind == TokenKind::Identifier) {
        method->return_type = parse_type();
      } else {
        fail_at_current("TD-F-201", "匿名类方法须声明返回类型",
                        "写成“返回类型 方法名(参数) { … }”");
      }
    }
    Token name_tok = expect_identifier("方法名");
    method->name = name_tok.text;
    expect(TokenKind::LParen, "(");
    method->params = parse_params();
    expect(TokenKind::RParen, ")");
    if (is_ident("throws")) {
      fail_unsupported("throws 声明不在方案 A 子集内");
    }
    method->body = parse_block();
    method->range = range_from(begin, prev());
    return method;
  }

  bool looks_like_lambda() {
    if (current().kind == TokenKind::Identifier &&
        peek(1).kind == TokenKind::Arrow) {
      // 单个无括号参数：x -> …（Java 关键字不能作参数名，var 除外）。
      return !is_java_keyword(current().text) || current().text == "var";
    }
    if (current().kind == TokenKind::LParen) {
      size_t close =
          find_matching(toks_, pos_, TokenKind::LParen, TokenKind::RParen);
      return close != static_cast<size_t>(-1) && close + 1 < toks_.size() &&
             toks_[close + 1].kind == TokenKind::Arrow;
    }
    return false;
  }

  std::vector<JavaLambdaExpr::LambdaParam> parse_lambda_params() {
    std::vector<JavaLambdaExpr::LambdaParam> params;
    if (current().kind == TokenKind::Identifier) {
      JavaLambdaExpr::LambdaParam p;
      p.name = current().text;
      p.range = current().range;
      advance();
      params.push_back(p);
      return params;
    }
    expect(TokenKind::LParen, "(");
    if (check(TokenKind::RParen)) {
      advance();
      return params;
    }
    while (true) {
      JavaLambdaExpr::LambdaParam p;
      // 前瞻：[final] Type name → 带类型；否则只有名字。
      size_t j = pos_;
      bool typed = false;
      if (j < toks_.size() && is_ident_token(toks_[j], "final")) ++j;
      if (scan_type(toks_, j) && j < toks_.size() &&
          toks_[j].kind == TokenKind::Identifier) {
        typed = true;
      }
      if (typed) {
        if (is_ident("final")) advance();
        p.type = parse_type();
        if (check(TokenKind::Ellipsis)) {
          advance();
          TypeRef* arr = arena_.make<TypeRef>();
          arr->array_element = p.type;
          arr->range = p.type->range;
          p.type = arr;
        }
      }
      Token name_tok = expect_identifier("lambda 参数名");
      p.name = name_tok.text;
      p.range = name_tok.range;
      params.push_back(p);
      if (!check(TokenKind::Comma)) break;
      advance();
    }
    expect(TokenKind::RParen, ")");
    return params;
  }

  AstExpr* parse_lambda() {
    Token begin = current();
    if (anon_depth_ >= 2) {
      fail("TD-F-510", "匿名类/lambda 嵌套只许一层", begin.range,
           "把内层匿名类/lambda 抽成具名方法或独立语句");
    }
    JavaLambdaExpr* lambda = arena_.make<JavaLambdaExpr>();
    lambda->params = parse_lambda_params();
    expect(TokenKind::Arrow, "->");
    ++anon_depth_;
    int saved_loop = loop_depth_;
    loop_depth_ = 0;
    if (check(TokenKind::LBrace)) {
      lambda->body_block = parse_block();
    } else {
      lambda->body_expr = parse_expression();
    }
    loop_depth_ = saved_loop;
    --anon_depth_;
    lambda->range = range_from(begin, prev());
    return lambda;
  }

  // ---- 表达式 ----
  AstExpr* parse_expression() { return parse_assignment(); }

  bool is_assignable_target(AstExpr* e) {
    return dynamic_cast<IdentifierExpr*>(e) != nullptr ||
           dynamic_cast<FieldAccessExpr*>(e) != nullptr ||
           dynamic_cast<IndexExpr*>(e) != nullptr ||
           dynamic_cast<JavaRefExpr*>(e) != nullptr;
  }

  AstExpr* parse_assignment() {
    AstExpr* lhs = parse_ternary();
    BinaryOp op = BinaryOp::Assign;
    bool is_assign = false;
    bool is_compound = false;
    if (check(TokenKind::Assign)) {
      op = BinaryOp::Assign;
      is_assign = true;
    } else if (check(TokenKind::Plus) && peek(1).kind == TokenKind::Assign) {
      op = BinaryOp::AddAssign;
      is_assign = true;
      is_compound = true;
    } else if (check(TokenKind::Minus) && peek(1).kind == TokenKind::Assign) {
      op = BinaryOp::SubAssign;
      is_assign = true;
      is_compound = true;
    } else if (check(TokenKind::Star) && peek(1).kind == TokenKind::Assign) {
      op = BinaryOp::MulAssign;
      is_assign = true;
      is_compound = true;
    } else if (check(TokenKind::Slash) && peek(1).kind == TokenKind::Assign) {
      op = BinaryOp::DivAssign;
      is_assign = true;
      is_compound = true;
    } else if (check(TokenKind::Percent) && peek(1).kind == TokenKind::Assign) {
      op = BinaryOp::ModAssign;
      is_assign = true;
      is_compound = true;
    } else if (check(TokenKind::Amp) && peek(1).kind == TokenKind::Assign) {
      op = BinaryOp::BitAndAssign;
      is_assign = true;
      is_compound = true;
    } else if (check(TokenKind::Pipe) && peek(1).kind == TokenKind::Assign) {
      op = BinaryOp::BitOrAssign;
      is_assign = true;
      is_compound = true;
    } else if (check(TokenKind::Caret) && peek(1).kind == TokenKind::Assign) {
      op = BinaryOp::BitXorAssign;
      is_assign = true;
      is_compound = true;
    }
    if (!is_assign) return lhs;
    if (!is_assignable_target(lhs)) {
      fail("TD-F-201", "赋值左值须为变量、字段或数组元素", lhs->range,
           "把赋值目标改成变量、字段或数组元素");
    }
    if (is_compound) {
      advance();
      advance();
    } else {
      advance();
    }
    AstExpr* rhs = parse_assignment();  // 右结合
    BinaryExpr* expr = arena_.make<BinaryExpr>();
    expr->op = op;
    expr->lhs = lhs;
    expr->rhs = rhs;
    expr->range = range_from(lhs->range.begin, rhs->range.end);
    return expr;
  }

  AstExpr* parse_ternary() {
    AstExpr* cond = parse_binary(1);
    if (!check(TokenKind::Question)) return cond;
    advance();  // ?
    AstExpr* then_expr = parse_expression();
    expect(TokenKind::Colon, ":");
    AstExpr* else_expr = parse_ternary();  // 右结合
    JavaTernaryExpr* expr = arena_.make<JavaTernaryExpr>();
    expr->cond = cond;
    expr->then_expr = then_expr;
    expr->else_expr = else_expr;
    expr->range = range_from(cond->range.begin, else_expr->range.end);
    return expr;
  }

  // 二元运算符优先级（Java）：|| 1、&& 2、| 3、^ 4、& 5、== != 6、
  // 关系/instanceof 7、移位 8、加减 9、乘除取模 10。
  AstExpr* parse_binary(int min_prec) {
    AstExpr* lhs = parse_unary();
    while (true) {
      int prec = -1;
      BinaryOp op = BinaryOp::Add;
      bool is_instanceof = false;
      // 移位算子来自单个 ShiftLeft/ShiftRight Token（词法器已合并），
      // 消费时只进一个位置；来自两个 < / > 时（带空格写法）进两个/三个。
      bool shift_single_token = false;
      if (current().kind == TokenKind::Keyword &&
          current().canonical_kind == TokenKind::KwOr) {
        prec = 1;
        op = BinaryOp::Or;
      } else if (current().kind == TokenKind::Keyword &&
                 current().canonical_kind == TokenKind::KwAnd) {
        prec = 2;
        op = BinaryOp::And;
      } else if (check(TokenKind::Pipe) && peek(1).kind != TokenKind::Assign) {
        prec = 3;
        op = BinaryOp::BitOr;
      } else if (check(TokenKind::Caret) && peek(1).kind != TokenKind::Assign) {
        prec = 4;
        op = BinaryOp::BitXor;
      } else if (check(TokenKind::Amp) && peek(1).kind != TokenKind::Assign) {
        prec = 5;
        op = BinaryOp::BitAnd;
      } else if (check(TokenKind::Equal)) {
        prec = 6;
        op = BinaryOp::Eq;
      } else if (check(TokenKind::NotEqual)) {
        prec = 6;
        op = BinaryOp::Ne;
      } else if (check(TokenKind::Less)) {
        if (peek(1).kind == TokenKind::LessEq) {
          // <<=：词法器把第二个 < 与 = 并成 LessEq。
          fail_unsupported("复合赋值 <<= 不在方案 A 子集内");
        }
        if (peek(1).kind == TokenKind::Less) {
          // <<= 不在 A 子集内（§3.2 只列 8 种复合赋值）。
          if (peek(2).kind == TokenKind::Assign) {
            fail_unsupported("复合赋值 <<= 不在方案 A 子集内");
          }
          prec = 8;
          op = BinaryOp::Shl;
        } else {
          prec = 7;
          op = BinaryOp::Lt;
        }
      } else if (check(TokenKind::ShiftLeft)) {
        // `<<`（词法器已并成单个 Token；`<< =` 仍拒为复合赋值）。
        if (peek(1).kind == TokenKind::Assign) {
          fail_unsupported("复合赋值 <<= 不在方案 A 子集内");
        }
        prec = 8;
        op = BinaryOp::Shl;
        shift_single_token = true;
      } else if (check(TokenKind::LessEq)) {
        prec = 7;
        op = BinaryOp::Le;
      } else if (check(TokenKind::Greater)) {
        if (peek(1).kind == TokenKind::GreaterEq) {
          // >>=：词法器把第二个 > 与 = 并成 GreaterEq。
          fail_unsupported("复合赋值 >>= 不在方案 A 子集内");
        }
        if (peek(1).kind == TokenKind::Greater &&
            peek(2).kind == TokenKind::GreaterEq) {
          // >>>=：词法器把第三个 > 与 = 并成 GreaterEq。
          fail_unsupported("复合赋值 >>>= 不在方案 A 子集内");
        }
        if (peek(1).kind == TokenKind::Greater) {
          // >>= / >>>= 不在 A 子集内。
          if (peek(2).kind == TokenKind::Assign ||
              (peek(2).kind == TokenKind::Greater &&
               peek(3).kind == TokenKind::Assign)) {
            fail_unsupported("复合赋值 >>= >>>= 不在方案 A 子集内");
          }
          if (peek(2).kind == TokenKind::Greater) {
            prec = 8;
            op = BinaryOp::ShrU;
          } else {
            prec = 8;
            op = BinaryOp::Shr;
          }
        } else {
          prec = 7;
          op = BinaryOp::Gt;
        }
      } else if (check(TokenKind::ShiftRight)) {
        // `>>` / `>>>`（词法器已并成 ShiftRight + 可选的 >；
        // `>> =` 与 `>>>=` 仍拒为复合赋值）。
        if (peek(1).kind == TokenKind::Assign) {
          fail_unsupported("复合赋值 >>= 不在方案 A 子集内");
        }
        if (peek(1).kind == TokenKind::GreaterEq) {
          fail_unsupported("复合赋值 >>>= 不在方案 A 子集内");
        }
        if (peek(1).kind == TokenKind::Greater) {
          prec = 8;
          op = BinaryOp::ShrU;
        } else {
          prec = 8;
          op = BinaryOp::Shr;
        }
        shift_single_token = true;
      } else if (check(TokenKind::GreaterEq)) {
        prec = 7;
        op = BinaryOp::Ge;
      } else if (is_ident("instanceof")) {
        prec = 7;
        is_instanceof = true;
      } else if (check(TokenKind::Plus) && peek(1).kind != TokenKind::Assign) {
        prec = 9;
        op = BinaryOp::Add;
      } else if (check(TokenKind::Minus) && peek(1).kind != TokenKind::Assign) {
        prec = 9;
        op = BinaryOp::Sub;
      } else if (check(TokenKind::Star) && peek(1).kind != TokenKind::Assign) {
        prec = 10;
        op = BinaryOp::Mul;
      } else if (check(TokenKind::Slash) && peek(1).kind != TokenKind::Assign) {
        prec = 10;
        op = BinaryOp::Div;
      } else if (check(TokenKind::Percent) && peek(1).kind != TokenKind::Assign) {
        prec = 10;
        op = BinaryOp::Mod;
      } else {
        break;
      }
      if (prec < min_prec) break;
      if (is_instanceof) {
        advance();  // instanceof
        TypeRef* target = parse_type();
        BelongsExpr* expr = arena_.make<BelongsExpr>();
        expr->expr = lhs;
        expr->target = target;
        expr->range = range_from(lhs->range.begin, target->range.end);
        lhs = expr;
        continue;
      }
      // 消费运算符 Token（<< 占两个 <，>>> 占三个 >；单个 ShiftLeft /
      // ShiftRight Token 只占一个位置，ShrU 再加一个 >）。
      if (op == BinaryOp::Shl) {
        advance();
        if (!shift_single_token) advance();
      } else if (op == BinaryOp::Shr) {
        advance();
        if (!shift_single_token) advance();
      } else if (op == BinaryOp::ShrU) {
        advance();
        advance();
        if (!shift_single_token) advance();
      } else {
        advance();
      }
      AstExpr* rhs = parse_binary(prec + 1);
      BinaryExpr* expr = arena_.make<BinaryExpr>();
      expr->op = op;
      expr->lhs = lhs;
      expr->rhs = rhs;
      expr->range = range_from(lhs->range.begin, rhs->range.end);
      lhs = expr;
    }
    return lhs;
  }

  AstExpr* parse_unary() {
    Token begin = current();
    if (check(TokenKind::Bang)) {
      advance();
      AstExpr* operand = parse_unary();
      UnaryExpr* expr = arena_.make<UnaryExpr>();
      expr->op = "!";
      expr->operand = operand;
      expr->range = range_from(begin.range.begin, operand->range.end);
      return expr;
    }
    if (check(TokenKind::Tilde)) {
      advance();
      AstExpr* operand = parse_unary();
      UnaryExpr* expr = arena_.make<UnaryExpr>();
      expr->op = "~";
      expr->operand = operand;
      expr->range = range_from(begin.range.begin, operand->range.end);
      return expr;
    }
    if (check(TokenKind::Plus) || check(TokenKind::Minus)) {
      bool is_plus = check(TokenKind::Plus);
      if (peek(1).kind == (is_plus ? TokenKind::Plus : TokenKind::Minus)) {
        // 前缀 ++ / --
        advance();
        advance();
        AstExpr* operand = parse_unary();
        UnaryExpr* expr = arena_.make<UnaryExpr>();
        expr->op = is_plus ? "++" : "--";
        expr->operand = operand;
        expr->range = range_from(begin.range.begin, operand->range.end);
        return expr;
      }
      Token op = advance();
      AstExpr* operand = parse_unary();
      UnaryExpr* expr = arena_.make<UnaryExpr>();
      expr->op = op.text;
      expr->operand = operand;
      expr->range = range_from(begin.range.begin, operand->range.end);
      return expr;
    }
    // 类型转换：(Type) expr（前瞻：( 后是类型且其后紧跟 )）。
    if (check(TokenKind::LParen)) {
      size_t j = pos_ + 1;
      if (scan_type(toks_, j) && j < toks_.size() &&
          toks_[j].kind == TokenKind::RParen) {
        advance();  // (
        TypeRef* target = parse_type();
        expect(TokenKind::RParen, ")");
        AstExpr* operand = parse_unary();
        CastExpr* expr = arena_.make<CastExpr>();
        expr->expr = operand;
        expr->target = target;
        expr->range = range_from(begin.range.begin, operand->range.end);
        return expr;
      }
    }
    return parse_postfix();
  }

  AstExpr* parse_postfix() {
    AstExpr* expr = parse_primary();
    while (true) {
      if (check(TokenKind::Dot)) {
        advance();
        Token field = expect_identifier("字段名或方法名");
        FieldAccessExpr* access = arena_.make<FieldAccessExpr>();
        access->object = expr;
        access->field = field.text;
        access->range = range_from(expr->range.begin, field.range.end);
        expr = access;
        continue;
      }
      if (check(TokenKind::LParen)) {
        advance();
        CallExpr* call = arena_.make<CallExpr>();
        call->callee = expr;
        call->args = parse_call_args();
        expect(TokenKind::RParen, ")");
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
      if ((check(TokenKind::Plus) && peek(1).kind == TokenKind::Plus) ||
          (check(TokenKind::Minus) && peek(1).kind == TokenKind::Minus)) {
        // 后缀 ++ / --：消费后即停（其后的 + 只可能是二元加法，交上层处理；
        // 否则 a++ ++b 会被误读为两次后缀自增）。
        Token op = advance();
        advance();
        UnaryExpr* postfix = arena_.make<UnaryExpr>();
        postfix->op = op.text + op.text;  // "++" 或 "--"
        postfix->operand = expr;
        postfix->is_postfix = true;
        postfix->range = range_from(expr->range.begin, prev().range.end);
        return postfix;
      }
      break;
    }
    return expr;
  }

  AstExpr* parse_primary() {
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
        if (!ok) throw CodeAAbort{};  // diags 已记 TD-F-201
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
        if (diags_.size() != before) throw CodeAAbort{};  // 解码已记错
        StringLiteral* lit = arena_.make<StringLiteral>();
        lit->text = token.text;
        lit->value = value;
        lit->range = token.range;
        return lit;
      }
      case TokenKind::Hash: {
        CodeRef ref;
        size_t p = pos_;
        if (!parse_hash_ref(toks_, p, diags_, ref)) throw CodeAAbort{};
        pos_ = p;
        JavaRefExpr* expr = arena_.make<JavaRefExpr>();
        expr->ref = ref;
        expr->range = ref.range;
        return expr;
      }
      case TokenKind::LBrace: {
        return parse_array_init();
      }
      case TokenKind::LParen: {
        if (looks_like_lambda()) return parse_lambda();
        advance();
        AstExpr* inner = parse_expression();
        expect(TokenKind::RParen, ")");
        inner->range = range_from(token, prev());
        return inner;
      }
      case TokenKind::Identifier: {
        const std::string& text = token.text;
        if (text == "true" || text == "false") {
          advance();
          BoolLiteral* lit = arena_.make<BoolLiteral>();
          lit->value = text == "true";
          lit->range = token.range;
          return lit;
        }
        if (text == "null") {
          advance();
          NullLiteral* lit = arena_.make<NullLiteral>();
          lit->range = token.range;
          return lit;
        }
        if (text == "new") return parse_new();
        if (text == "this" || text == "super") {
          advance();
          IdentifierExpr* expr = arena_.make<IdentifierExpr>();
          expr->name = text;
          expr->range = token.range;
          return expr;
        }
        if (looks_like_lambda()) return parse_lambda();
        if (is_java_keyword(text)) {
          fail_at_current("TD-F-201", "关键字 " + text + " 不能作表达式",
                          "把 " + text + " 改成合法的表达式");
        }
        advance();
        IdentifierExpr* expr = arena_.make<IdentifierExpr>();
        expr->name = text;
        expr->range = token.range;
        return expr;
      }
      default:
        break;
    }
    fail_at_current("TD-F-201", "期望表达式，实际为 " + describe_current(),
                    "检查表达式的写法");
  }

  const std::vector<Token>& toks_;
  Arena& arena_;
  Diagnostics& diags_;
  SourceRange whole_range_;
  size_t pos_ = 0;
  // 嵌套泛型闭合待用 `>` 个数（consume_close_angle 维护；与原生 Parser 同款）。
  int pending_greater_ = 0;
  int loop_depth_ = 0;
  int anon_depth_ = 0;
};

}  // namespace

AstStmt* CodeAParser::parse_code_block(const std::vector<Token>& tokens, Arena& arena,
                                       Diagnostics& diags) {
  if (tokens.empty()) {
    SourceRange empty_range;
    diags.report(Diagnostic::Level::Error, "TD-F-201", "行内 code 后无内容",
                 empty_range, "写出一条调用、赋值或 return 形态");
    return nullptr;
  }
  // 剥离首尾的 @code / @end 标记（块式调用方传入；行内无标记）。
  size_t begin = 0;
  size_t end = tokens.size();
  if (end - begin >= 2 && tokens[begin].kind == TokenKind::At &&
      tokens[begin + 1].kind == TokenKind::Identifier &&
      tokens[begin + 1].text == "code") {
    begin += 2;
  }
  if (end - begin >= 2 && tokens[end - 2].kind == TokenKind::At &&
      tokens[end - 1].kind == TokenKind::Identifier && tokens[end - 1].text == "end") {
    end -= 2;
  }
  std::vector<Token> body(tokens.begin() + static_cast<long>(begin),
                          tokens.begin() + static_cast<long>(end));
  SourceRange whole_range = range_of(tokens);
  if (body.empty()) {
    diags.report(Diagnostic::Level::Error, "TD-F-201", "@code 块为空", whole_range,
                 "在 @code 内写出 Java 语句");
    return nullptr;
  }
  // 花括号不平衡 → 整块 TD-F-504（P3-2 (a)，不缝合）。
  if (!braces_balanced(body)) {
    diags.report(Diagnostic::Level::Error, "TD-F-504", kUnsupportedMessage,
                 whole_range, "该 @code 块花括号不平衡，请改写为绑定声明 + 结绳代码");
    return nullptr;
  }
  CodeAParserImpl impl(body, arena, diags, whole_range);
  try {
    return impl.parse_statements_top();
  } catch (const CodeAAbort&) {
    return nullptr;
  }
}

CodeExpr* CodeAParser::parse_code_expr(const std::vector<Token>& tokens, Arena& arena,
                                       Diagnostics& diags) {
  std::vector<Token> slice = tokens;
  // 值位置收集含行尾分号时去掉（分号属于外层结绳语句）。
  if (!slice.empty() && slice.back().kind == TokenKind::Semicolon) slice.pop_back();
  if (slice.empty()) {
    SourceRange empty_range;
    diags.report(Diagnostic::Level::Error, "TD-F-201", "行内 code 后无内容",
                 empty_range, "写出一条调用或 Java 表达式");
    return nullptr;
  }
  SourceRange whole_range = range_of(slice);
  CodeAParserImpl impl(slice, arena, diags, whole_range);
  try {
    return impl.parse_value_expr();
  } catch (const CodeAAbort&) {
    return nullptr;
  }
}

}  // namespace tiedirect
