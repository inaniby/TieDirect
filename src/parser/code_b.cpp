#include "parser/code_b.h"

#include <utility>

namespace tiedirect {

namespace {

// 超出 B 子集的 Java 形态关键词：作语句起始或行内出现即报 TD-F-504。
bool is_java_control_or_decl(const std::string& text) {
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

// 花括号是否平衡（不平衡即第 0 阶段实测的跨结绳语句 Java 片段）。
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

// 该行是否含括号/花括号不平衡。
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

// 顶层（圆括号深度 0）找指定种；返回下标或 -1。
// 注意：先判匹配再更新深度，否则要找的种本身是括号时永远匹配不到。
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

void report_unsupported(Diagnostics& diags, const SourceRange& range,
                        const std::string& hint) {
  diags.report(Diagnostic::Level::Error, "TD-F-504",
               "暂不支持：@code 的该 Java 形态须走方案 A（第 3 阶段），"
               "第 1 阶段只接受调用表达式子集",
               range, hint);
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
    Token hash = tokens[i];
    SourceRange ref_range;
    ref_range.begin = hash.range.begin;
    ref_range.end = hash.range.end;
    if (i + 1 >= tokens.size() || tokens[i + 1].kind != TokenKind::Identifier) {
      diags.report(Diagnostic::Level::Error, "TD-F-402", "# 后须跟引用名",
                   ref_range, "写成 #名称、#this 或 #cls<类型> 等形态");
      return refs;
    }
    std::string name = tokens[i + 1].text;
    CodeRef ref;
    ref.range.begin = hash.range.begin;
    if (name == "this") {
      ref.kind = CodeRefKind::This;
      ref.text = "this";
      ref.range.end = tokens[i + 1].range.end;
      i += 2;
      refs.push_back(ref);
      continue;
    }
    if (name == "cls" || name == "ncls" || name == "mem" || name == "expr" ||
        name == "get" || name == "set" || name == "sys") {
      if (i + 2 >= tokens.size() || tokens[i + 2].kind != TokenKind::Less) {
        ref.range.end = tokens[i + 1].range.end;
        diags.report(Diagnostic::Level::Error, "TD-F-402",
                     "#" + name + " 后须跟 <…>", ref.range,
                     "写成 #" + name + "<…> 形态");
        return refs;
      }
      int depth = 0;
      size_t j = i + 2;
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
      }
      if (!found) {
        ref.range.end = tokens.back().range.end;
        diags.report(Diagnostic::Level::Error, "TD-F-402",
                     "#" + name + "<…> 的尖括号未闭合", ref.range, "补上 > 闭合");
        return refs;
      }
      std::vector<Token> inner(tokens.begin() + static_cast<long>(i) + 3,
                               tokens.begin() + static_cast<long>(j));
      std::string inner_text = join_token_text(inner);
      ref.range.end = tokens[j].range.end;
      ref.text = inner_text;
      if (name == "cls") {
        ref.kind = CodeRefKind::Class;
      } else if (name == "ncls") {
        ref.kind = CodeRefKind::NativeClass;
      } else if (name == "mem") {
        ref.kind = CodeRefKind::Member;
        for (size_t k = 0; k + 1 < inner.size(); ++k) {
          if (inner[k].kind == TokenKind::Hash &&
              inner[k + 1].kind == TokenKind::Identifier &&
              inner[k + 1].text == "mem") {
            diags.report(Diagnostic::Level::Error, "TD-F-402",
                         "#mem 只允许一层嵌套", ref.range, "去掉内层的 #mem");
            return refs;
          }
        }
      } else if (name == "expr") {
        ref.kind = CodeRefKind::Expr;
        // 复杂表达式须用括号包起来：未整体包在括号内又含顶层
        // 二元运算符即报 TD-F-402。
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
                k == TokenKind::GreaterEq || k == TokenKind::Amp ||
                k == TokenKind::Pipe || k == TokenKind::Caret ||
                token.canonical_kind == TokenKind::KwAnd ||
                token.canonical_kind == TokenKind::KwOr) {
              diags.report(Diagnostic::Level::Error, "TD-F-402",
                           "#expr 的复杂表达式须用括号包起来", ref.range,
                           "写成 #expr<(表达式)>");
              return refs;
            }
          }
        }
      } else if (name == "get" || name == "set") {
        ref.kind = name == "get" ? CodeRefKind::Get : CodeRefKind::Set;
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
                       "#" + name + "<…> 内只能写属性名或字段访问", ref.range,
                       "写成 #" + name + "<属性名>");
          return refs;
        }
      } else {  // sys
        ref.kind = CodeRefKind::Sys;
        if (inner_text != "line" && inner_text != "source" &&
            inner_text != "main_pkg" && inner_text != "time") {
          diags.report(Diagnostic::Level::Error, "TD-F-402",
                       "未知的 #sys<" + inner_text + ">", ref.range,
                       "#sys 只支持 line / source / main_pkg / time");
          return refs;
        }
      }
      refs.push_back(ref);
      i = j + 1;
      continue;
    }
    // #名称
    ref.kind = CodeRefKind::Name;
    ref.text = name;
    ref.range.end = tokens[i + 1].range.end;
    refs.push_back(ref);
    i += 2;
  }
  return refs;
}

}  // namespace

AstStmt* CodeBParser::parse_code_block(const std::vector<Token>& tokens, Arena& arena,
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
                 "在 @code 内写出一条调用、赋值或 return 形态");
    return nullptr;
  }
  // 花括号不平衡 → 整块 TD-F-504（跨结绳语句的 Java 片段，不缝合）。
  if (!braces_balanced(body)) {
    report_unsupported(diags, whole_range,
                       "该 @code 块花括号不平衡，请改写为绑定声明 + 结绳代码");
    return nullptr;
  }
  // 按行拆分：每行须是三类形态之一。
  std::vector<std::vector<Token>> lines;
  std::vector<Token> current_line;
  uint32_t current_no = body.front().range.begin.line;
  for (const Token& token : body) {
    if (token.range.begin.line != current_no) {
      lines.push_back(current_line);
      current_line.clear();
      current_no = token.range.begin.line;
    }
    current_line.push_back(token);
  }
  if (!current_line.empty()) lines.push_back(current_line);

  std::vector<CodeStmt*> stmts;
  for (const std::vector<Token>& raw_line : lines) {
    // 行内按顶层分号切分；一行多条语句 → TD-F-504。
    std::vector<std::vector<Token>> segments;
    std::vector<Token> segment;
    int depth = 0;
    for (const Token& token : raw_line) {
      if (token.kind == TokenKind::LParen || token.kind == TokenKind::LBracket ||
          token.kind == TokenKind::LBrace) {
        ++depth;
      } else if (token.kind == TokenKind::RParen || token.kind == TokenKind::RBracket ||
                 token.kind == TokenKind::RBrace) {
        --depth;
      }
      if (depth == 0 && token.kind == TokenKind::Semicolon) {
        segments.push_back(segment);
        segment.clear();
      } else {
        segment.push_back(token);
      }
    }
    if (!segment.empty()) segments.push_back(segment);
    // 去掉空段（如行尾分号产生的空段）。
    std::vector<std::vector<Token>> non_empty;
    for (const auto& seg : segments) {
      if (!seg.empty()) non_empty.push_back(seg);
    }
    if (non_empty.empty()) continue;  // 空行
    if (non_empty.size() > 1) {
      report_unsupported(diags, whole_range, "一行只写一条语句，多条语句请分行写");
      return nullptr;
    }
    std::vector<Token> line = non_empty[0];
    SourceRange line_range = range_of(line);

    if (!parens_balanced(line)) {
      diags.report(Diagnostic::Level::Error, "TD-F-201", "括号不匹配",
                   line_range, "检查括号是否成对闭合");
      return nullptr;
    }

    CodeStmt* stmt = arena.make<CodeStmt>();
    stmt->range = line_range;
    // (c) return 调用/表达式：须在 Java 关键词扫描之前判定，
    // 否则 return 本身会被当作超子集关键词拦截。
    if (!line.empty() && line[0].kind == TokenKind::Identifier &&
        line[0].text == "return") {
      std::vector<Token> rest(line.begin() + 1, line.end());
      if (rest.empty()) {
        diags.report(Diagnostic::Level::Error, "TD-F-201", "return 后缺少表达式",
                     line_range, "写出 return 的调用或表达式");
        return nullptr;
      }
      stmt->form = CodeForm::ReturnCall;
      stmt->fragment.text = join_token_text(rest);
      // return 须为调用或含 # 引用（纯字面量 return 不在子集内）。
      bool has_call = find_top_level(rest, TokenKind::LParen) >= 0;
      bool has_ref = false;
      for (const Token& token : rest) {
        if (token.kind == TokenKind::Hash) has_ref = true;
      }
      if (!has_call && !has_ref) {
        report_unsupported(diags, whole_range, "return 后请写调用或含 # 引用的表达式");
        return nullptr;
      }
      stmt->fragment.refs = extract_refs(rest, diags);
      if (diags.has_errors()) return nullptr;
      stmts.push_back(stmt);
      continue;
    }

    // 超子集形态的整行判定（报 TD-F-504，整块不抢救）。
    for (const Token& token : line) {
      if (token.kind == TokenKind::LBrace || token.kind == TokenKind::RBrace) {
        report_unsupported(diags, whole_range, "语句块 { … } 请改写为绑定声明 + 结绳代码");
        return nullptr;
      }
      if (token.kind == TokenKind::Arrow) {
        report_unsupported(diags, whole_range, "lambda 请改写为事件模型");
        return nullptr;
      }
      if (token.kind == TokenKind::Identifier && is_java_control_or_decl(token.text)) {
        report_unsupported(diags, whole_range,
                           "该 Java 形态（" + token.text +
                               "）请改写为绑定声明 + 结绳代码");
        return nullptr;
      }
    }

    int assign_at = find_top_level(line, TokenKind::Assign);
    if (assign_at >= 0) {
      // (b) 赋值：lhs / rhs 至少一侧含 # 引用或调用。
      std::vector<Token> lhs(line.begin(), line.begin() + assign_at);
      std::vector<Token> rhs(line.begin() + assign_at + 1, line.end());
      if (lhs.empty() || rhs.empty()) {
        diags.report(Diagnostic::Level::Error, "TD-F-201", "赋值缺少左值或右值",
                     line_range, "写成“左值 = 右值”");
        return nullptr;
      }
      bool lhs_ok = false;
      bool rhs_ok = false;
      for (const Token& token : lhs) {
        if (token.kind == TokenKind::Hash) lhs_ok = true;
      }
      for (const Token& token : rhs) {
        if (token.kind == TokenKind::Hash) rhs_ok = true;
      }
      if (find_top_level(rhs, TokenKind::LParen) >= 0) rhs_ok = true;
      if (!lhs_ok && !rhs_ok) {
        report_unsupported(diags, whole_range, "赋值至少一侧须含 # 引用或调用");
        return nullptr;
      }
      stmt->form = CodeForm::Assign;
      stmt->fragment.text = join_token_text(line);
      std::vector<CodeRef> refs = extract_refs(lhs, diags);
      if (diags.has_errors()) return nullptr;
      std::vector<CodeRef> rhs_refs = extract_refs(rhs, diags);
      if (diags.has_errors()) return nullptr;
      refs.insert(refs.end(), rhs_refs.begin(), rhs_refs.end());
      stmt->fragment.refs = refs;
      stmts.push_back(stmt);
      continue;
    }

    // (a) 单个调用表达式：须含一次顶层调用，调用名须为标识符或 >。
    int lparen = find_top_level(line, TokenKind::LParen);
    if (lparen < 1) {
      diags.report(Diagnostic::Level::Error, "TD-F-201",
                   "该行不是合法的 @code 形态：期望调用表达式、赋值或 return",
                   line_range, "写成“接收者.方法(参数)”");
      return nullptr;
    }
    TokenKind before = line[static_cast<size_t>(lparen) - 1].kind;
    if (before != TokenKind::Identifier && before != TokenKind::Greater) {
      diags.report(Diagnostic::Level::Error, "TD-F-201",
                   "调用的方法名须为标识符", line_range, "写成“方法名(参数)”");
      return nullptr;
    }
    // 调用之后只许继续链式调用（.方法(...)）；其余尾巴报 TD-F-201。
    {
      int depth2 = 0;
      size_t i = static_cast<size_t>(lparen);
      for (; i < line.size(); ++i) {
        if (line[i].kind == TokenKind::LParen) ++depth2;
        if (line[i].kind == TokenKind::RParen) {
          --depth2;
          if (depth2 == 0) break;
        }
      }
      size_t rest = i + 1;
      while (rest < line.size()) {
        if (line[rest].kind != TokenKind::Dot) {
          diags.report(Diagnostic::Level::Error, "TD-F-201",
                       "调用表达式后有多余内容", line_range,
                       "一行只写一条调用表达式");
          return nullptr;
        }
        if (rest + 2 >= line.size() || line[rest + 1].kind != TokenKind::Identifier ||
            line[rest + 2].kind != TokenKind::LParen) {
          diags.report(Diagnostic::Level::Error, "TD-F-201",
                       "链式调用形态错误：期望 .方法(参数)", line_range,
                       "写成“对象.方法(参数)”");
          return nullptr;
        }
        // 跳过 .方法( ... ) 这一节。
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
    }
    stmt->form = CodeForm::CallExpr;
    stmt->fragment.text = join_token_text(line);
    stmt->fragment.refs = extract_refs(line, diags);
    if (diags.has_errors()) return nullptr;
    stmts.push_back(stmt);
  }

  if (stmts.empty()) {
    diags.report(Diagnostic::Level::Error, "TD-F-201", "@code 块为空", whole_range,
                 "在 @code 内写出一条调用、赋值或 return 形态");
    return nullptr;
  }
  if (stmts.size() == 1) return stmts[0];
  BlockStmt* block = arena.make<BlockStmt>();
  for (CodeStmt* stmt : stmts) block->stmts.push_back(stmt);
  block->range = whole_range;
  return block;
}

}  // namespace tiedirect
