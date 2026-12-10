#pragma once

// 递归下降解析器：Token 流 → AST；解析失败即停，报首错位置
//（设计 §1.2.3 / §2.7）。顶级只允许包名 / 导入 / 注解 / 类声明，
//其余报 TD-F-506。

#include <string>
#include <vector>

#include "common/arena.h"
#include "common/diagnostics.h"
#include "lexer/token.h"
#include "parser/ast.h"

namespace tiedirect {

class Parser {
 public:
  Parser(std::vector<Token> tokens, Arena& arena, Diagnostics& diags);
  // 失败返回 nullptr 且 diags 已记首错。
  AstCompilationUnit* parse();

  // 对一段 Token 解析单个表达式（供循环头等子片段复用；
  // 调用方须在 tokens 末尾补 EOF Token）。
  AstExpr* parse_expression();

  // 游标读取（供 parse_expression_slice 对子解析器做尾部检查）。
  const Token& current() const { return peek(0); }
  std::string describe_current() const;

 private:
  struct ParseAbort {};

  // ---- Token 游标 ----
  const Token& peek(size_t k = 0) const;
  const Token& prev() const;
  bool at_eof() const;
  bool check(TokenKind kind) const;
  bool check_kw(TokenKind kw) const;
  bool match(TokenKind kind);
  bool match_kw(TokenKind kw);
  const Token& advance();
  const Token& expect(TokenKind kind, const std::string& what);
  const Token& expect_kw(TokenKind kw, const std::string& what);
  const Token& expect_identifier(const std::string& what);
  // 泛型闭合 `>`：嵌套泛型 `A<B<C>>` 的 `>>` 由词法器并成一个
  // ShiftRight Token；类型位置期望单个 `>` 时消费其中一个，另一个
  // 记为待用（C++11 同款拆分，见 consume_close_angle 实现）。
  void consume_close_angle();

  [[noreturn]] void fail(const std::string& code, const std::string& message,
                         const SourceRange& range, const std::string& hint = "");
  [[noreturn]] void fail_at_current(const std::string& code, const std::string& message,
                                    const std::string& hint = "");

  SourceRange range_from(const Token& begin, const Token& end) const;
  SourceRange range_from(const SourceLoc& begin, const SourceLoc& end) const;

  // ---- 顶级与类 ----
  AstCompilationUnit* parse_source_file();
  PackageDecl* parse_package_decl();
  ImportDecl* parse_import_decl();
  ClassDecl* parse_class_decl(const std::vector<Annotation*>& annotations);
  // 联合声明（第 4 阶段 Q_rsqrt）：顶级 `联合 名 … 结束 联合`。
  UnionDecl* parse_union_decl(const std::vector<Annotation*>& annotations);
  AstNode* parse_class_member(const std::vector<Annotation*>& annotations);

  // ---- 注解 ----
  // 解析连续的 @注解；遇 @code 时停住（不消费 @），置 pending_code_ 为真。
  std::vector<Annotation*> parse_annotations();
  Annotation* parse_annotation();
  // @code 块：从当前位置收集 Token 直到 @end，交 CodeBParser。
  // inline_only 为真时只收同一行的 Token（行内 code）。
  AstStmt* parse_code_block_statement(bool inline_only, const Token& code_token);
  // 行内 code：= code … 值位置。
  CodeExpr* parse_inline_code_expr(const Token& code_token);

  // ---- 声明 ----
  VarDecl* parse_var_decl(bool is_field, const std::vector<Annotation*>& annotations);
  ConstDecl* parse_const_decl(bool is_field,
                              const std::vector<Annotation*>& annotations);
  MethodDecl* parse_method_decl(const std::vector<Annotation*>& annotations);
  PropertyReadDecl* parse_property_read_decl(
      const std::vector<Annotation*>& annotations);
  PropertyWriteDecl* parse_property_write_decl(
      const std::vector<Annotation*>& annotations);
  DefineEventDecl* parse_define_event_decl(
      const std::vector<Annotation*>& annotations);
  EventBlockDecl* parse_event_block_decl(
      const std::vector<Annotation*>& annotations);

  std::vector<Param> parse_params();
  Param parse_param();
  TypeRef* parse_type_ref();
  std::string parse_qualified_name(const std::string& what);

  // ---- 语句 ----
  // 解析语句序列，直到终结种之一（EndKw / ElseKw / CaseKw 等）。
  std::vector<AstStmt*> parse_statements_until(
      const std::vector<TokenKind>& terminators);
  BlockStmt* parse_block(TokenKind end_kind, const char* end_name);
  // 解析语句序列直到终结种之一，包成 BlockStmt（不消费终结符；
  // 供 如果/假如 的分支体使用）。
  BlockStmt* parse_block_until(const std::vector<TokenKind>& terminators);
  AstStmt* parse_statement();
  IfStmt* parse_if_stmt();
  MatchStmt* parse_match_stmt();
  LoopStmt* parse_loop_stmt();
  ReturnStmt* parse_return_stmt();
  FailStmt* parse_fail_stmt();  // 第 4 阶段 C2：失败(错误码, 信息)

  // ---- 表达式 ----
  AstExpr* parse_binary(int min_prec);
  AstExpr* parse_unary();
  AstExpr* parse_postfix();
  AstExpr* parse_primary();
  std::vector<AstExpr*> parse_call_args();
  // 循环头子片段：对 Token 切片解析表达式。
  AstExpr* parse_expression_slice(const std::vector<Token>& slice);

  // 前瞻特判（设计 §2.4）：英文关键字拼写 / 接口。
  static bool is_english_keyword_spelling(const std::string& text);
  void check_top_level_lookahead();
  void check_statement_lookahead();

  std::vector<Token> tokens_;
  size_t pos_ = 0;
  // 嵌套泛型闭合待用 `>` 个数（consume_close_angle 维护；见 parser.cpp）。
  int pending_greater_ = 0;
  Arena& arena_;
  Diagnostics& diags_;
  bool pending_code_ = false;       // parse_annotations 遇 @code 时置真
  Token code_at_token_;             // @code 的 @ Token
  Token code_token_;                // @code 的 code Token
  bool in_annotation_args_ = false;  // 注解参数内：$属性名 合法
};

}  // namespace tiedirect
