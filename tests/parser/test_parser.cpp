// tests/parser：parser + @code 方案 A 单元测试。
// 用法：无参数 → 跑全部断言；--dump-ast <文件> → 打印 AST 或诊断
//（供 run_tests.py 做黄金文件比对）。
// 断言覆盖：导入/包名、类/方法/事件/属性解析、循环四形态、
// @code A 子集（表达式/语句/声明）与 TD-F-504/TD-F-510/TD-F-512/TD-F-201、首错模式。

#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "common/arena.h"
#include "common/diagnostics.h"
#include "lexer/lexer.h"
#include "parser/ast.h"
#include "parser/ast_printer.h"
#include "parser/parser.h"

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

struct ParseResult {
  tiedirect::Arena arena;
  tiedirect::Diagnostics diags;
  tiedirect::AstCompilationUnit* unit = nullptr;
  std::vector<tiedirect::Token> tokens;
};

ParseResult parse_source(const std::string& src) {
  ParseResult result;
  result.diags.set_file_path(0, "test.t");
  tiedirect::Lexer lexer(src, 0, result.diags);
  result.tokens = lexer.tokenize();
  if (result.diags.has_errors()) return result;
  tiedirect::Parser parser(result.tokens, result.arena, result.diags);
  result.unit = parser.parse();
  return result;
}

// 期望解析成功，返回 unit。
tiedirect::AstCompilationUnit* expect_ok(ParseResult& result, const std::string& name) {
  check(result.unit != nullptr && !result.diags.has_errors(), name + " parses");
  return result.unit;
}

// 期望解析失败且首错码为 code。
void expect_error(ParseResult& result, const std::string& code, const std::string& name) {
  check(result.unit == nullptr, name + ": null unit");
  check(result.diags.has_errors(), name + ": has errors");
  check(result.diags.first_error().code == code,
        name + ": first error is " + code + " (got " +
            result.diags.first_error().code + ")");
  check(result.diags.size() == 1, name + ": exactly one error (first-error mode)");
}

const tiedirect::ClassDecl* first_class(tiedirect::AstCompilationUnit* unit) {
  if (unit == nullptr || unit->classes.empty()) return nullptr;
  return unit->classes[0];
}

// 空安全取方法体：方法查找失败时返回空，不崩溃（断言会报 FAIL）。
// 空安全取语句：body 为空或下标越界时返回空，不崩溃（断言会报 FAIL）。
size_t stmt_count(const tiedirect::BlockStmt* body) {
  return body == nullptr ? 0 : body->stmts.size();
}
const tiedirect::AstStmt* stmt_at(const tiedirect::BlockStmt* body, size_t i) {
  return body == nullptr || i >= stmt_count(body) ? nullptr
                                                  : body->stmts[i];
}

const tiedirect::BlockStmt* method_body(const tiedirect::MethodDecl* m) {
  return m == nullptr
             ? nullptr
             : dynamic_cast<const tiedirect::BlockStmt*>(m->body);
}

const tiedirect::AstNode* find_member(const tiedirect::ClassDecl* cls,
                                      const std::string& name) {
  if (cls == nullptr) return nullptr;
  for (const auto* member : cls->members) {
    if (auto* m = dynamic_cast<const tiedirect::MethodDecl*>(member)) {
      if (m->name == name) return member;
    }
    if (auto* v = dynamic_cast<const tiedirect::VarDecl*>(member)) {
      if (v->name == name) return member;
    }
    if (auto* c = dynamic_cast<const tiedirect::ConstDecl*>(member)) {
      if (c->name == name) return member;
    }
  }
  return nullptr;
}

// 取首个类首个方法体内首条 @code 的语句表：多条时解开 BlockStmt，
// 单条时包一层（parse_statements_top 单条直接返回，与 B 一致）。
// W1 的 @code 测试均以“类 T / 方法 M / @code … @end”形态写出，空安全。
std::vector<const tiedirect::AstStmt*> code_stmts(
    tiedirect::AstCompilationUnit* unit) {
  const tiedirect::ClassDecl* cls = first_class(unit);
  if (cls == nullptr) return {};
  const tiedirect::MethodDecl* m =
      dynamic_cast<const tiedirect::MethodDecl*>(find_member(cls, "M"));
  const tiedirect::BlockStmt* body = method_body(m);
  if (body == nullptr || body->stmts.empty()) return {};
  const tiedirect::AstStmt* first = body->stmts[0];
  if (auto* block = dynamic_cast<const tiedirect::BlockStmt*>(first)) {
    return std::vector<const tiedirect::AstStmt*>(block->stmts.begin(),
                                                  block->stmts.end());
  }
  return {first};
}

void test_greeting_and_decls() {
  using namespace tiedirect;
  {
    ParseResult r = parse_source(
        "包名 示例\n"
        "导入 结绳.安卓\n"
        "\n"
        "类 问候 : 活动\n"
        "    方法 创建()\n"
        "        文本.输出(\"你好 TieDirect\")\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "greeting");
    check(unit != nullptr && unit->package != nullptr &&
              unit->package->name == "示例",
          "greeting: package");
    check(unit != nullptr && unit->imports.size() == 1 &&
              unit->imports[0]->target == "结绳.安卓",
          "greeting: import");
    const ClassDecl* cls = first_class(unit);
    check(cls != nullptr && cls->name == "问候", "greeting: class name");
    check(cls != nullptr && cls->base != nullptr && cls->base->name == "活动",
          "greeting: base class via :");
    const AstNode* member = find_member(cls, "创建");
    const MethodDecl* method = dynamic_cast<const MethodDecl*>(member);
    check(method != nullptr && method->params.empty() &&
              method->return_type == nullptr,
          "greeting: method 创建");
    const BlockStmt* body = method_body(method);
    check(body != nullptr && stmt_count(body) == 1, "greeting: body one stmt");
    const ExprStmt* stmt =
        body != nullptr ? dynamic_cast<const ExprStmt*>(stmt_at(body, 0)) : nullptr;
    const CallExpr* call =
        stmt != nullptr ? dynamic_cast<const CallExpr*>(stmt->expr) : nullptr;
    check(call != nullptr, "greeting: call expr");
    const FieldAccessExpr* callee =
        call != nullptr ? dynamic_cast<const FieldAccessExpr*>(call->callee)
                        : nullptr;
    check(callee != nullptr && callee->field == "输出", "greeting: callee 输出");
    const IdentifierExpr* object =
        callee != nullptr ? dynamic_cast<const IdentifierExpr*>(callee->object)
                          : nullptr;
    check(object != nullptr && object->name == "文本", "greeting: receiver 文本");
    const StringLiteral* arg = call != nullptr && call->args.size() == 1
                                   ? dynamic_cast<const StringLiteral*>(call->args[0])
                                   : nullptr;
    check(arg != nullptr && arg->value == "你好 TieDirect",
          "greeting: string arg decoded");
  }
  // 泛型 + 继承 + 默认泛型参数
  {
    ParseResult r = parse_source(
        "类 容器<T, U = 文本> : 集合<文本>\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "generics");
    const ClassDecl* cls = first_class(unit);
    check(cls != nullptr && cls->generic_params.size() == 2, "generics: 2 params");
    check(cls != nullptr && cls->generic_params[0].name == "T",
          "generics: first param T");
    check(cls != nullptr && cls->generic_params[1].default_type != nullptr &&
              cls->generic_params[1].default_type->name == "文本",
          "generics: default type 文本");
    check(cls != nullptr && cls->base != nullptr && cls->base->name == "集合" &&
              cls->base->generic_args.size() == 1 &&
              cls->base->generic_args[0]->name == "文本",
          "generics: base 集合<文本>");
  }
  // 方法形态：默认参数 / 单行 / 占位 / 运算符 / [] / 属性 / 事件
  {
    ParseResult r = parse_source(
        "@静态\n"
        "类 容器\n"
        "    变量 数量: 整数 = 10\n"
        "    常量 名字: 文本 = \"容器\"\n"
        "    属性读 标题(): 文本\n"
        "        返回 名字\n"
        "    结束 属性\n"
        "    属性写 标题(值: 文本)\n"
        "        名字 = 值\n"
        "    结束 属性\n"
        "    定义事件 点击(来源: 对象): 逻辑型\n"
        "    事件 按钮:点击(来源: 对象)\n"
        "        文本.输出(\"点击\")\n"
        "    结束 事件\n"
        "    方法 取数量(): 整数 = 数量\n"
        "    方法 外部方法(): 整数 = ...\n"
        "    方法 ==(其他: 容器): 逻辑型 = 真\n"
        "    方法 [](索引: 整数): 文本 = \"x\"\n"
        "    方法 设置(宽: 整数 = 100, 高: 整数)\n"
        "        宽度 = 宽\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "decls");
    const ClassDecl* cls = first_class(unit);
    check(cls != nullptr && cls->annotations.size() == 1 &&
              cls->annotations[0]->name == "静态",
          "decls: class annotation @静态");
    const VarDecl* field =
        dynamic_cast<const VarDecl*>(find_member(cls, "数量"));
    check(field != nullptr && field->is_field && field->type != nullptr &&
              field->type->name == "整数",
          "decls: field 数量: 整数");
    const IntLiteral* init =
        field != nullptr ? dynamic_cast<const IntLiteral*>(field->init) : nullptr;
    check(init != nullptr && init->value == 10, "decls: field init 10");
    const ConstDecl* con = dynamic_cast<const ConstDecl*>(find_member(cls, "名字"));
    check(con != nullptr && con->type->name == "文本", "decls: const 名字");
    // 属性读 / 属性写
    const PropertyReadDecl* prop_read = nullptr;
    const PropertyWriteDecl* prop_write = nullptr;
    const DefineEventDecl* define_event = nullptr;
    const EventBlockDecl* event_block = nullptr;
    if (cls != nullptr) {
      for (const auto* member : cls->members) {
        if (auto* p = dynamic_cast<const PropertyReadDecl*>(member)) prop_read = p;
        if (auto* p = dynamic_cast<const PropertyWriteDecl*>(member)) prop_write = p;
        if (auto* e = dynamic_cast<const DefineEventDecl*>(member)) define_event = e;
        if (auto* e = dynamic_cast<const EventBlockDecl*>(member)) event_block = e;
      }
    }
    check(prop_read != nullptr && prop_read->name == "标题" &&
              prop_read->return_type->name == "文本",
          "decls: 属性读 标题(): 文本");
    check(prop_write != nullptr && prop_write->name == "标题" &&
              prop_write->param.name == "值",
          "decls: 属性写 标题(值: 文本)");
    check(define_event != nullptr && define_event->name == "点击" &&
              define_event->params.size() == 1 &&
              define_event->return_type->name == "逻辑型",
          "decls: 定义事件 点击(来源: 对象): 逻辑型");
    check(event_block != nullptr && event_block->event_name == "点击",
          "decls: 事件块 点击");
    const IdentifierExpr* target = event_block != nullptr
                                       ? dynamic_cast<const IdentifierExpr*>(
                                             event_block->target)
                                       : nullptr;
    check(target != nullptr && target->name == "按钮", "decls: 事件对象 按钮");
    // 单行 / 占位 / 运算符 / []
    const MethodDecl* single =
        dynamic_cast<const MethodDecl*>(find_member(cls, "取数量"));
    check(single != nullptr && single->is_single_line, "decls: single-line method");
    const ReturnStmt* single_body =
        single != nullptr ? dynamic_cast<const ReturnStmt*>(single->body) : nullptr;
    check(single_body != nullptr &&
              dynamic_cast<const IdentifierExpr*>(single_body->expr) != nullptr,
          "decls: single-line body is return");
    const MethodDecl* placeholder =
        dynamic_cast<const MethodDecl*>(find_member(cls, "外部方法"));
    check(placeholder != nullptr && placeholder->is_placeholder &&
              placeholder->body == nullptr,
          "decls: placeholder method = ...");
    const MethodDecl* op = dynamic_cast<const MethodDecl*>(find_member(cls, "=="));
    check(op != nullptr && op->is_operator && op->op_text == "==",
          "decls: operator ==");
    const MethodDecl* index = dynamic_cast<const MethodDecl*>(find_member(cls, "[]"));
    check(index != nullptr && index->is_index_read, "decls: [] read overload");
    const MethodDecl* setter =
        dynamic_cast<const MethodDecl*>(find_member(cls, "设置"));
    check(setter != nullptr && setter->params.size() == 2, "decls: 设置 2 params");
    const IntLiteral* def = setter != nullptr
                                ? dynamic_cast<const IntLiteral*>(
                                      setter->params[0].default_expr)
                                : nullptr;
    check(def != nullptr && def->value == 100, "decls: default param 100");
    check(setter != nullptr && setter->params[1].default_expr == nullptr,
          "decls: second param no default");
  }
  // 类型形态：可空 / 数组 / 空作类型 / 逻辑型
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    变量 a: 整数?\n"
        "    变量 b: 整数[]\n"
        "    变量 c: 整数[10]\n"
        "    变量 d: 逻辑型\n"
        "    方法 M(): 空\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "types");
    const ClassDecl* cls = first_class(unit);
    const VarDecl* a = dynamic_cast<const VarDecl*>(find_member(cls, "a"));
    check(a != nullptr && a->type->nullable, "types: 整数? nullable");
    const VarDecl* b = dynamic_cast<const VarDecl*>(find_member(cls, "b"));
    check(b != nullptr && b->type->array_element != nullptr &&
              b->type->array_element->name == "整数",
          "types: 整数[] array");
    const VarDecl* c = dynamic_cast<const VarDecl*>(find_member(cls, "c"));
    check(c != nullptr && c->type->array_element != nullptr &&
              c->type->capacity != nullptr,
          "types: 整数[10] capacity");
    const VarDecl* d = dynamic_cast<const VarDecl*>(find_member(cls, "d"));
    check(d != nullptr && d->type->name == "逻辑型", "types: 逻辑型");
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    check(m != nullptr && m->return_type != nullptr && m->return_type->is_empty,
          "types: 空 as return type (void)");
  }
  // 变量无类型无初始化 / 注释 / 全角标点归一化进解析
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    // 注释不影响解析\n"
        "    方法 M()\n"
        "        变量 x\n"
        "        变量 a：整数 = 1\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "misc decls");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body =
        m != nullptr ? method_body(m) : nullptr;
    check(body != nullptr && stmt_count(body) == 2, "misc: two var stmts");
    const VarDecl* x =
        body != nullptr ? dynamic_cast<const VarDecl*>(stmt_at(body, 0)) : nullptr;
    check(x != nullptr && x->type == nullptr && x->init == nullptr,
          "misc: 变量 x no type no init");
  }
}

void test_expressions() {
  using namespace tiedirect;
  // 优先级：1 + 2 * 3 = Add(1, Mul(2, 3))
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        变量 x = 1 + 2 * 3\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "precedence");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    const VarDecl* var = dynamic_cast<const VarDecl*>(stmt_at(body, 0));
    const BinaryExpr* add = dynamic_cast<const BinaryExpr*>(var->init);
    check(add != nullptr && add->op == BinaryOp::Add, "expr: + at top");
    const BinaryExpr* mul = dynamic_cast<const BinaryExpr*>(add->rhs);
    check(mul != nullptr && mul->op == BinaryOp::Mul, "expr: * binds tighter");
    const IntLiteral* one = dynamic_cast<const IntLiteral*>(add->lhs);
    check(one != nullptr && one->value == 1, "expr: lhs 1");
  }
  // 移位优先级 65（第 4 阶段 Q_rsqrt，S4-Q-1(a)）：比较 60 < 移位 65 < 加法 70
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M(a: 整数, b: 整数, c: 整数)\n"
        "        变量 x = a << b + c\n"
        "        变量 y = a < b << c\n"
        "        变量 z = a << b << c\n"
        "        变量 w = a >> 1\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "shift precedence");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    const VarDecl* vx = dynamic_cast<const VarDecl*>(stmt_at(body, 0));
    const BinaryExpr* shl = dynamic_cast<const BinaryExpr*>(vx->init);
    check(shl != nullptr && shl->op == BinaryOp::Shl,
          "expr: a << b + c top is Shl");
    const BinaryExpr* add2 = dynamic_cast<const BinaryExpr*>(shl->rhs);
    check(add2 != nullptr && add2->op == BinaryOp::Add,
          "expr: a << b + c is a << (b + c)");
    const VarDecl* vy = dynamic_cast<const VarDecl*>(stmt_at(body, 1));
    const BinaryExpr* lt = dynamic_cast<const BinaryExpr*>(vy->init);
    check(lt != nullptr && lt->op == BinaryOp::Lt,
          "expr: a < b << c top is Lt");
    const BinaryExpr* shl2 = dynamic_cast<const BinaryExpr*>(lt->rhs);
    check(shl2 != nullptr && shl2->op == BinaryOp::Shl,
          "expr: a < b << c is a < (b << c)");
    const VarDecl* vz = dynamic_cast<const VarDecl*>(stmt_at(body, 2));
    const BinaryExpr* shl3 = dynamic_cast<const BinaryExpr*>(vz->init);
    check(shl3 != nullptr && shl3->op == BinaryOp::Shl,
          "expr: a << b << c top is Shl");
    check(dynamic_cast<const BinaryExpr*>(shl3->lhs) != nullptr &&
              dynamic_cast<const BinaryExpr*>(shl3->lhs)->op == BinaryOp::Shl,
          "expr: a << b << c left assoc");
    const VarDecl* vw = dynamic_cast<const VarDecl*>(stmt_at(body, 3));
    const BinaryExpr* shr = dynamic_cast<const BinaryExpr*>(vw->init);
    check(shr != nullptr && shr->op == BinaryOp::Shr, "expr: a >> 1 is Shr");
  }
  // 0x 字面量取值（S4-Q-8）：0x5f3759df = 1597463007
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        变量 x = 0x5f3759df\n"
        "        变量 y = 0XFF\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "hex literal value");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    const VarDecl* vx = dynamic_cast<const VarDecl*>(stmt_at(body, 0));
    const IntLiteral* lit = dynamic_cast<const IntLiteral*>(vx->init);
    check(lit != nullptr && lit->value == 1597463007,
          "expr: 0x5f3759df == 1597463007");
    const VarDecl* vy = dynamic_cast<const VarDecl*>(stmt_at(body, 1));
    const IntLiteral* lit2 = dynamic_cast<const IntLiteral*>(vy->init);
    check(lit2 != nullptr && lit2->value == 255, "expr: 0XFF == 255");
  }
  // 嵌套泛型闭合 `>>` 仍解析（C++11 同款拆分）：任务<集合<整数>>
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    变量 x: 任务<集合<整数>>\n"
        "    变量 y: 任务<任务<整数>>\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "nested generics >>");
    const ClassDecl* cls = first_class(unit);
    const VarDecl* vx =
        dynamic_cast<const VarDecl*>(find_member(cls, "x"));
    check(vx != nullptr && vx->type != nullptr && vx->type->name == "任务",
          "expr: nested generic outer is 任务");
    check(vx != nullptr && vx->type != nullptr &&
              vx->type->generic_args.size() == 1 &&
              vx->type->generic_args[0]->name == "集合" &&
              vx->type->generic_args[0]->generic_args.size() == 1 &&
              vx->type->generic_args[0]->generic_args[0]->name == "整数",
          "expr: nested generic inner is 集合<整数>");
    const VarDecl* vy =
        dynamic_cast<const VarDecl*>(find_member(cls, "y"));
    check(vy != nullptr && vy->type != nullptr &&
              vy->type->generic_args.size() == 1 &&
              vy->type->generic_args[0]->name == "任务",
          "expr: double nested generic 任务<任务<整数>>");
  }
  // 赋值右结合：a = b = 1
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        a = b = 1\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "assign right assoc");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    const ExprStmt* stmt = dynamic_cast<const ExprStmt*>(stmt_at(body, 0));
    const BinaryExpr* outer = dynamic_cast<const BinaryExpr*>(stmt->expr);
    check(outer != nullptr && outer->op == BinaryOp::Assign,
          "expr: outer assign");
    check(dynamic_cast<const BinaryExpr*>(outer->rhs) != nullptr &&
              dynamic_cast<const BinaryExpr*>(outer->rhs)->op == BinaryOp::Assign,
          "expr: inner assign (right assoc)");
  }
  // 显式转换 : 与 定义 : 的区分
  {
    ParseResult r = parse_source(
        "类 T : 基类\n"
        "    方法 M(值: 整数)\n"
        "        变量 x = 值: 整数\n"
        "        变量 y = 值: 文本\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "colon def vs cast");
    const ClassDecl* cls = first_class(unit);
    check(cls->base != nullptr && cls->base->name == "基类",
          "expr: : in class header is inheritance");
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    const VarDecl* x = dynamic_cast<const VarDecl*>(stmt_at(body, 0));
    const CastExpr* cast = dynamic_cast<const CastExpr*>(x->init);
    check(cast != nullptr && cast->target->name == "整数",
          "expr: : in expr is cast");
  }
  // 属于 / 交换 / 元组 / 数组字面量 / 创建
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M(对象: 对象)\n"
        "        变量 a = 对象 属于 窗口\n"
        "        变量 b = (宽度, 高度)\n"
        "        变量 c = {1, 2, 3}\n"
        "        变量 d = 创建 窗口\n"
        "        变量 e = 创建 窗口()\n"
        "        x <=> y\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "expr forms");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    check(stmt_count(body) == 6, "expr: six stmts");
    const VarDecl* a = dynamic_cast<const VarDecl*>(stmt_at(body, 0));
    const BelongsExpr* belongs = dynamic_cast<const BelongsExpr*>(a->init);
    check(belongs != nullptr && belongs->target->name == "窗口", "expr: 属于");
    const VarDecl* b = dynamic_cast<const VarDecl*>(stmt_at(body, 1));
    const TupleExpr* tuple = dynamic_cast<const TupleExpr*>(b->init);
    check(tuple != nullptr && tuple->elements.size() == 2, "expr: tuple (a, b)");
    const VarDecl* c = dynamic_cast<const VarDecl*>(stmt_at(body, 2));
    const ArrayLiteralExpr* array = dynamic_cast<const ArrayLiteralExpr*>(c->init);
    check(array != nullptr && array->elements.size() == 3, "expr: array {1,2,3}");
    const VarDecl* d = dynamic_cast<const VarDecl*>(stmt_at(body, 3));
    check(dynamic_cast<const CreateExpr*>(d->init) != nullptr,
          "expr: 创建 类型");
    const VarDecl* e = dynamic_cast<const VarDecl*>(stmt_at(body, 4));
    check(dynamic_cast<const CreateExpr*>(e->init) != nullptr,
          "expr: 创建 类型()");
    const ExprStmt* swap_stmt = dynamic_cast<const ExprStmt*>(stmt_at(body, 5));
    const BinaryExpr* swap = dynamic_cast<const BinaryExpr*>(swap_stmt->expr);
    check(swap != nullptr && swap->op == BinaryOp::Swap, "expr: <=> swap");
  }
  // 空位参数 / 事件触发 / 等待 / 字符串转义 / 长文本
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        设置大小(, 300)\n"
        "        #点击(1)\n"
        "        等待 加载()\n"
        "        变量 s = \"a\\n\\u4F60\"\n"
        "        变量 t = [[原样 \\n 文本]]\n"
        "        变量 n = 0xFF\n"
        "        变量 o = 077\n"
        "        变量 ch = 'A'\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "expr misc");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    check(stmt_count(body) == 8, "expr misc: eight stmts");
    const ExprStmt* call_stmt = dynamic_cast<const ExprStmt*>(stmt_at(body, 0));
    const CallExpr* call = dynamic_cast<const CallExpr*>(call_stmt->expr);
    check(call != nullptr && call->args.size() == 2 && call->args[0] == nullptr,
          "expr misc: empty arg slot");
    const IntLiteral* second =
        call != nullptr ? dynamic_cast<const IntLiteral*>(call->args[1]) : nullptr;
    check(second != nullptr && second->value == 300, "expr misc: second arg 300");
    const ExprStmt* trigger_stmt = dynamic_cast<const ExprStmt*>(stmt_at(body, 1));
    const EventTriggerExpr* trigger =
        dynamic_cast<const EventTriggerExpr*>(trigger_stmt->expr);
    check(trigger != nullptr && trigger->name == "点击", "expr misc: #点击 trigger");
    const ExprStmt* await_stmt = dynamic_cast<const ExprStmt*>(stmt_at(body, 2));
    const AwaitExpr* await = dynamic_cast<const AwaitExpr*>(await_stmt->expr);
    check(await != nullptr && dynamic_cast<const CallExpr*>(await->operand) != nullptr,
          "expr misc: 等待 调用()");
    const VarDecl* s = dynamic_cast<const VarDecl*>(stmt_at(body, 3));
    const StringLiteral* str = dynamic_cast<const StringLiteral*>(s->init);
    check(str != nullptr && str->value == "a\n你", "expr misc: string escapes");
    const VarDecl* t = dynamic_cast<const VarDecl*>(stmt_at(body, 4));
    const LongStringLiteral* long_str =
        dynamic_cast<const LongStringLiteral*>(t->init);
    check(long_str != nullptr && long_str->value == "原样 \\n 文本",
          "expr misc: long string raw");
    const VarDecl* n = dynamic_cast<const VarDecl*>(stmt_at(body, 5));
    const IntLiteral* hex = dynamic_cast<const IntLiteral*>(n->init);
    check(hex != nullptr && hex->value == 255, "expr misc: 0xFF = 255");
    const VarDecl* o = dynamic_cast<const VarDecl*>(stmt_at(body, 6));
    const IntLiteral* oct = dynamic_cast<const IntLiteral*>(o->init);
    check(oct != nullptr && oct->value == 63, "expr misc: 077 = 63");
    const VarDecl* ch = dynamic_cast<const VarDecl*>(stmt_at(body, 7));
    const CharLiteral* chr = dynamic_cast<const CharLiteral*>(ch->init);
    check(chr != nullptr && chr->value == 'A', "expr misc: char 'A'");
  }
}

void test_control_flow() {
  using namespace tiedirect;
  // 循环四形态
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M(列表: 整数[], 映射: 对象, 继续运行: 逻辑型)\n"
        "        循环(i, 0, 10)\n"
        "            退出循环\n"
        "        结束 循环\n"
        "        循环(i, 10)\n"
        "            跳过循环\n"
        "        结束 循环\n"
        "        循环(i, 0, 10, 2)\n"
        "        结束 循环\n"
        "        循环(列表 -> 项)\n"
        "        结束 循环\n"
        "        循环(映射 -> 键, 值)\n"
        "        结束 循环\n"
        "        循环(继续运行)\n"
        "        结束 循环\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "loops");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    check(stmt_count(body) == 6, "loops: six loops");
    const LoopStmt* count1 = dynamic_cast<const LoopStmt*>(stmt_at(body, 0));
    check(count1 != nullptr && count1->kind == LoopKind::Count &&
              count1->var_name == "i" && count1->start != nullptr &&
              count1->end != nullptr && count1->step == nullptr,
          "loops: count (i, 0, 10)");
    const LoopStmt* count2 = dynamic_cast<const LoopStmt*>(stmt_at(body, 1));
    check(count2 != nullptr && count2->kind == LoopKind::Count &&
              count2->start == nullptr && count2->end != nullptr,
          "loops: count (i, 10) default start");
    const LoopStmt* count3 = dynamic_cast<const LoopStmt*>(stmt_at(body, 2));
    check(count3 != nullptr && count3->step != nullptr,
          "loops: count with step");
    const LoopStmt* iter = dynamic_cast<const LoopStmt*>(stmt_at(body, 3));
    check(iter != nullptr && iter->kind == LoopKind::Iter &&
              iter->item_name == "项",
          "loops: iter (列表 -> 项)");
    const LoopStmt* kv = dynamic_cast<const LoopStmt*>(stmt_at(body, 4));
    check(kv != nullptr && kv->kind == LoopKind::KeyValue &&
              kv->key_name == "键" && kv->value_name == "值",
          "loops: keyvalue (映射 -> 键, 值)");
    const LoopStmt* cond = dynamic_cast<const LoopStmt*>(stmt_at(body, 5));
    check(cond != nullptr && cond->kind == LoopKind::Cond &&
              cond->cond != nullptr,
          "loops: cond (继续运行)");
    const BlockStmt* loop_body = dynamic_cast<const BlockStmt*>(count1->body);
    check(loop_body != nullptr &&
              dynamic_cast<const BreakStmt*>(stmt_at(loop_body, 0)) != nullptr,
          "loops: 退出循环 in body");
  }
  // 如果 / 否则-if / 否则 / 假如
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M(值: 整数)\n"
        "        如果 值 > 0 则\n"
        "            文本.输出(\"正\")\n"
        "        否则 值 < 0 则\n"
        "            文本.输出(\"负\")\n"
        "        否则\n"
        "            文本.输出(\"零\")\n"
        "        结束 如果\n"
        "        假如 值\n"
        "            是 1, 2\n"
        "                文本.输出(\"一二\")\n"
        "            是 3\n"
        "                文本.输出(\"三\")\n"
        "            否则\n"
        "                文本.输出(\"其他\")\n"
        "        结束 假如\n"
        "        订阅事件()\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "control");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    check(stmt_count(body) == 3, "control: three stmts");
    const IfStmt* if_stmt = dynamic_cast<const IfStmt*>(stmt_at(body, 0));
    check(if_stmt != nullptr && if_stmt->else_ifs.size() == 1 &&
              if_stmt->else_block != nullptr,
          "control: if + else-if + else");
    const BinaryExpr* else_if_cond =
        dynamic_cast<const BinaryExpr*>(if_stmt->else_ifs[0].cond);
    check(else_if_cond != nullptr && else_if_cond->op == BinaryOp::Lt,
          "control: else-if cond 值 < 0");
    const MatchStmt* match = dynamic_cast<const MatchStmt*>(stmt_at(body, 1));
    check(match != nullptr && match->arms.size() == 2 &&
              match->else_block != nullptr,
          "control: match 2 arms + else");
    check(match->arms[0].patterns.size() == 2, "control: arm patterns 1, 2");
    check(dynamic_cast<const SubscribeEventStmt*>(stmt_at(body, 2)) != nullptr,
          "control: 订阅事件()");
  }
  // 如果无 则；否则后裸标识符无 则时按 else 块处理（已登记的歧义消解）
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M(继续运行: 逻辑型)\n"
        "        如果 真\n"
        "            变量 a = 1\n"
        "        否则 继续运行\n"
        "        结束 如果\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "if no 则");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    const IfStmt* if_stmt = dynamic_cast<const IfStmt*>(stmt_at(body, 0));
    check(if_stmt != nullptr && if_stmt->else_ifs.empty() &&
              if_stmt->else_block != nullptr,
          "control: 否则 bare ident without 则 is else block");
  }
}

void test_code_a() {
  using namespace tiedirect;
  // ---- B 迁移：B 接受的形态 A 必须全接受（W1-MIGRATION.md 逐例对照）----
  // 块式三行：调用 / 赋值 / return（B 用例 1，原样保留）
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            #this.setTitle(#标题);\n"
        "            #x = #getCount();\n"
        "            return #getTitle();\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a block");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    check(stmt_count(body) == 1, "code_a: one block stmt");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    check(stmts.size() == 3, "code_a: three code stmts");
    const CodeStmt* call = dynamic_cast<const CodeStmt*>(stmts[0]);
    check(call != nullptr && call->form == CodeForm::CallExpr,
          "code_a: call form");
    check(call != nullptr && call->fragment.refs.size() == 2,
          "code_a: call has 2 refs");
    check(call != nullptr && call->fragment.refs[0].kind == CodeRefKind::This,
          "code_a: ref #this");
    check(call != nullptr && call->fragment.refs[1].kind == CodeRefKind::Name &&
              call->fragment.refs[1].text == "标题",
          "code_a: ref #标题");
    const CodeStmt* assign = dynamic_cast<const CodeStmt*>(stmts[1]);
    check(assign != nullptr && assign->form == CodeForm::Assign,
          "code_a: assign form");
    const CodeStmt* ret = dynamic_cast<const CodeStmt*>(stmts[2]);
    check(ret != nullptr && ret->form == CodeForm::ReturnCall,
          "code_a: return form");
  }
  // 行内 code：变量初始化与单行方法（B 用例 2，原样保留）
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        变量 v: 整数 = code nativeValue()\n"
        "        code #this.setTitle(#标题);\n"
        "    结束 方法\n"
        "    方法 原生(): 整数 = code nativeCall()\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a inline");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    check(stmt_count(body) == 2, "code_a inline: two stmts");
    const VarDecl* v = dynamic_cast<const VarDecl*>(stmt_at(body, 0));
    const CodeExpr* init = v != nullptr ? dynamic_cast<const CodeExpr*>(v->init)
                                        : nullptr;
    check(init != nullptr && init->form == CodeForm::CallExpr,
          "code_a inline: var init is CodeExpr call");
    const CodeStmt* stmt = dynamic_cast<const CodeStmt*>(stmt_at(body, 1));
    check(stmt != nullptr && stmt->form == CodeForm::CallExpr,
          "code_a inline: code statement call");
    const MethodDecl* native =
        dynamic_cast<const MethodDecl*>(find_member(cls, "原生"));
    check(native != nullptr && native->is_single_line,
          "code_a inline: single-line method");
    const ReturnStmt* ret =
        native != nullptr ? dynamic_cast<const ReturnStmt*>(native->body) : nullptr;
    check(ret != nullptr && dynamic_cast<const CodeExpr*>(ret->expr) != nullptr,
          "code_a inline: single-line body is CodeExpr");
  }
  // # 引用点形态：cls / mem / get / set / sys / expr（B 用例 3，原样保留）
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            #cls<安卓窗口>.取实例();\n"
        "            #mem<应用.取应用>().启动();\n"
        "            #get<标题>();\n"
        "            #set<标题>(#值);\n"
        "            记录(#sys<line>);\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a refs");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    (void)m;
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    check(stmts.size() == 5, "code_a refs: five stmts");
    auto ref_kind = [&](size_t stmt_index) {
      const CodeStmt* s = dynamic_cast<const CodeStmt*>(stmts[stmt_index]);
      if (s == nullptr || s->fragment.refs.empty()) return CodeRefKind::Name;
      return s->fragment.refs[0].kind;
    };
    check(ref_kind(0) == CodeRefKind::Class, "code_a refs: #cls");
    check(ref_kind(1) == CodeRefKind::Member, "code_a refs: #mem");
    check(ref_kind(2) == CodeRefKind::Get, "code_a refs: #get");
    check(ref_kind(3) == CodeRefKind::Set, "code_a refs: #set");
    check(ref_kind(4) == CodeRefKind::Sys, "code_a refs: #sys");
  }
  // ---- B 的 5 个旧 TD-F-504 拒绝用例：A 全部接受（B 限制取消）----
  // try-catch（B 用例 4）→ JavaTryStmt
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            try { foo(); } catch (Exception e) { }\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a try-catch accepted");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    const JavaTryStmt* try_stmt =
        dynamic_cast<const JavaTryStmt*>(stmts[0]);
    check(try_stmt != nullptr && try_stmt->catches.size() == 1,
          "code_a try: one catch");
    check(try_stmt != nullptr && try_stmt->catches[0].var_name == "e",
          "code_a try: catch var e");
    check(try_stmt != nullptr && try_stmt->catches[0].types.size() == 1 &&
              try_stmt->catches[0].types[0]->name == "Exception",
          "code_a try: catch type Exception");
    check(try_stmt != nullptr && try_stmt->finally_block == nullptr,
          "code_a try: no finally");
  }
  // if（B 用例 5）→ JavaIfStmt
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            if (x) { foo(); }\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a if accepted");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    check(dynamic_cast<const JavaIfStmt*>(stmts[0]) != nullptr,
          "code_a if: JavaIfStmt");
  }
  // 局部变量（B 用例 6）→ JavaVarDecl
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            int x = 5;\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a local var accepted");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    const JavaVarDecl* var = dynamic_cast<const JavaVarDecl*>(stmts[0]);
    check(var != nullptr && var->name == "x" && var->type->name == "int",
          "code_a local var: int x");
    check(var != nullptr &&
              dynamic_cast<const IntLiteral*>(var->init) != nullptr,
          "code_a local var: init 5");
  }
  // 一行多语句（B 用例 7）→ 2 条 CodeStmt
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            foo(); bar();\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a multi-stmt one line accepted");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    check(stmts.size() == 2, "code_a multi-stmt: two stmts");
    check(dynamic_cast<const CodeStmt*>(stmts[0]) != nullptr &&
              dynamic_cast<const CodeStmt*>(stmts[1]) != nullptr,
          "code_a multi-stmt: both CodeStmt");
  }
  // 纯 Java 赋值（B 用例 8）→ JavaExprStmt / BinaryExpr Assign
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            x = 5;\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a plain assign accepted");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    const JavaExprStmt* es =
        dynamic_cast<const JavaExprStmt*>(stmts[0]);
    const BinaryExpr* assign =
        es != nullptr ? dynamic_cast<const BinaryExpr*>(es->expr) : nullptr;
    check(assign != nullptr && assign->op == BinaryOp::Assign,
          "code_a plain assign: BinaryExpr Assign");
  }
  // ---- A 新形态：表达式 ----
  // 三元 / instanceof / 类型转换 / 移位 / ~ / ! / ++ -- 前后缀 / 复合赋值
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            int a = x > 0 ? 1 : 2;\n"
        "            boolean b = obj instanceof String;\n"
        "            String s = (String) obj;\n"
        "            int c = (x << 2) | (y >> 1);\n"
        "            int d = ~x + -y;\n"
        "            int e = !flag ? 0 : 1;\n"
        "            i++;\n"
        "            ++j;\n"
        "            k--;\n"
        "            --m;\n"
        "            n += 3;\n"
        "            p *= 2;\n"
        "            String t = \"a\" + \"b\";\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a expr forms");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    check(stmts.size() == 13, "code_a expr: 13 stmts");
    auto var_init = [&](size_t i) -> const AstExpr* {
      const JavaVarDecl* v = dynamic_cast<const JavaVarDecl*>(stmts[i]);
      return v != nullptr ? v->init : nullptr;
    };
    check(dynamic_cast<const JavaTernaryExpr*>(var_init(0)) != nullptr,
          "code_a expr: ternary");
    const BelongsExpr* belongs =
        dynamic_cast<const BelongsExpr*>(var_init(1));
    check(belongs != nullptr && belongs->target->name == "String",
          "code_a expr: instanceof String");
    check(dynamic_cast<const CastExpr*>(var_init(2)) != nullptr,
          "code_a expr: cast");
    const BinaryExpr* shift = dynamic_cast<const BinaryExpr*>(var_init(3));
    check(shift != nullptr && shift->op == BinaryOp::BitOr,
          "code_a expr: shift |");
    const BinaryExpr* shl =
        shift != nullptr ? dynamic_cast<const BinaryExpr*>(shift->lhs)
                         : nullptr;
    check(shl != nullptr && shl->op == BinaryOp::Shl,
          "code_a expr: (x << 2) Shl");
    const BinaryExpr* shr =
        shift != nullptr ? dynamic_cast<const BinaryExpr*>(shift->rhs)
                         : nullptr;
    check(shr != nullptr && shr->op == BinaryOp::Shr,
          "code_a expr: (y >> 1) Shr");
    const BinaryExpr* tilde = dynamic_cast<const BinaryExpr*>(var_init(4));
    check(tilde != nullptr && tilde->op == BinaryOp::Add &&
              dynamic_cast<const UnaryExpr*>(tilde->lhs) != nullptr &&
              dynamic_cast<const UnaryExpr*>(tilde->lhs)->op == "~",
          "code_a expr: ~x + -y");
    check(dynamic_cast<const JavaTernaryExpr*>(var_init(5)) != nullptr,
          "code_a expr: !flag ternary");
    auto expr_stmt_expr = [&](size_t i) -> const AstExpr* {
      const JavaExprStmt* es =
          dynamic_cast<const JavaExprStmt*>(stmts[i]);
      return es != nullptr ? es->expr : nullptr;
    };
    const UnaryExpr* post = dynamic_cast<const UnaryExpr*>(expr_stmt_expr(6));
    check(post != nullptr && post->is_postfix && post->op == "++",
          "code_a expr: i++ postfix");
    const UnaryExpr* pre = dynamic_cast<const UnaryExpr*>(expr_stmt_expr(7));
    check(pre != nullptr && !pre->is_postfix && pre->op == "++",
          "code_a expr: ++j prefix");
    const UnaryExpr* post_dec = dynamic_cast<const UnaryExpr*>(expr_stmt_expr(8));
    check(post_dec != nullptr && post_dec->is_postfix && post_dec->op == "--",
          "code_a expr: k-- postfix");
    const UnaryExpr* pre_dec = dynamic_cast<const UnaryExpr*>(expr_stmt_expr(9));
    check(pre_dec != nullptr && !pre_dec->is_postfix && pre_dec->op == "--",
          "code_a expr: --m prefix");
    const BinaryExpr* compound =
        dynamic_cast<const BinaryExpr*>(expr_stmt_expr(10));
    check(compound != nullptr && compound->op == BinaryOp::AddAssign,
          "code_a expr: n += 3");
    const BinaryExpr* compound2 =
        dynamic_cast<const BinaryExpr*>(expr_stmt_expr(11));
    check(compound2 != nullptr && compound2->op == BinaryOp::MulAssign,
          "code_a expr: p *= 2");
    const BinaryExpr* concat = dynamic_cast<const BinaryExpr*>(var_init(12));
    check(concat != nullptr && concat->op == BinaryOp::Add &&
              dynamic_cast<const StringLiteral*>(concat->lhs) != nullptr,
          "code_a expr: string + concat");
  }
  // @code 无符号右移 >>> 与嵌套泛型类型（第 4 阶段 Q_rsqrt：`>>` 单 Token 后
  // 的 `>>>` 与泛型闭合仍须正确解析）
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            int u = x >>> 1;\n"
        "            Map<String, List<Integer>> m = null;\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a ushr and nested generics");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    check(stmts.size() == 2, "code_a ushr: 2 stmts");
    auto var_init = [&](size_t i) -> const AstExpr* {
      const JavaVarDecl* v = dynamic_cast<const JavaVarDecl*>(stmts[i]);
      return v != nullptr ? v->init : nullptr;
    };
    const BinaryExpr* ushr = dynamic_cast<const BinaryExpr*>(var_init(0));
    check(ushr != nullptr && ushr->op == BinaryOp::ShrU,
          "code_a expr: x >>> 1 is ShrU");
    const JavaVarDecl* mvar = dynamic_cast<const JavaVarDecl*>(stmts[1]);
    check(mvar != nullptr && mvar->type != nullptr &&
              mvar->type->name == "Map" &&
              mvar->type->generic_args.size() == 2 &&
              mvar->type->generic_args[1]->name == "List" &&
              mvar->type->generic_args[1]->generic_args.size() == 1 &&
              mvar->type->generic_args[1]->generic_args[0]->name == "Integer",
          "code_a type: Map<String, List<Integer>> nested generics");
  }
  // new 对象 / 数组 / 数组初始化器 / 链式调用 / 数组访问 / 长度
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            Object o = new Object();\n"
        "            int[] arr = new int[3];\n"
        "            int[] lit = new int[] {1, 2, 3};\n"
        "            int len = arr.length;\n"
        "            int v = arr[0] + foo().bar(1);\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a new and access");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    check(stmts.size() == 5, "code_a new: 5 stmts");
    auto var_init = [&](size_t i) -> const AstExpr* {
      const JavaVarDecl* v = dynamic_cast<const JavaVarDecl*>(stmts[i]);
      return v != nullptr ? v->init : nullptr;
    };
    const JavaNewExpr* obj = dynamic_cast<const JavaNewExpr*>(var_init(0));
    check(obj != nullptr && !obj->is_array && obj->type->name == "Object",
          "code_a new: new Object()");
    const JavaNewExpr* arr = dynamic_cast<const JavaNewExpr*>(var_init(1));
    check(arr != nullptr && arr->is_array && arr->array_sizes.size() == 1 &&
              arr->array_sizes[0] != nullptr,
          "code_a new: new int[3]");
    const JavaNewExpr* lit = dynamic_cast<const JavaNewExpr*>(var_init(2));
    check(lit != nullptr && lit->is_array && lit->array_init != nullptr,
          "code_a new: new int[] {…}");
    const FieldAccessExpr* len =
        dynamic_cast<const FieldAccessExpr*>(var_init(3));
    check(len != nullptr && len->field == "length", "code_a new: arr.length");
    const BinaryExpr* mixed = dynamic_cast<const BinaryExpr*>(var_init(4));
    check(mixed != nullptr && mixed->op == BinaryOp::Add &&
              dynamic_cast<const IndexExpr*>(mixed->lhs) != nullptr &&
              dynamic_cast<const CallExpr*>(mixed->rhs) != nullptr,
          "code_a new: arr[0] + foo().bar(1)");
  }
  // ---- A 新形态：语句 ----
  // var / final / 多声明项 / for 传统三段式与增强 for / while / do-while /
  // break / continue / try-catch-finally / 多 catch / throw new / return
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            var x = 5;\n"
        "            final int y = 6;\n"
        "            int a = 1, b = 2;\n"
        "            for (int i = 0; i < 3; i++) { break; }\n"
        "            for (String s : 列表) { continue; }\n"
        "            while (x > 0) { x--; }\n"
        "            do { x++; } while (x < 10);\n"
        "            try { foo(); } catch (IOException | RuntimeException e) { }\n"
        "                finally { bar(); }\n"
        "            throw new RuntimeException(\"错\");\n"
        "            return;\n"
        "            return 1 + 2;\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a stmt forms");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    check(stmts.size() == 11, "code_a stmt: 11 stmts");
    const JavaVarDecl* var = dynamic_cast<const JavaVarDecl*>(stmts[0]);
    check(var != nullptr && var->is_var && var->name == "x",
          "code_a stmt: var x = 5");
    const JavaVarDecl* fin = dynamic_cast<const JavaVarDecl*>(stmts[1]);
    check(fin != nullptr && fin->is_final && fin->name == "y",
          "code_a stmt: final int y");
    const BlockStmt* multi =
        dynamic_cast<const BlockStmt*>(stmts[2]);
    check(multi != nullptr && multi->stmts.size() == 2,
          "code_a stmt: int a = 1, b = 2");
    const JavaForStmt* classic =
        dynamic_cast<const JavaForStmt*>(stmts[3]);
    check(classic != nullptr && !classic->is_enhanced &&
              classic->inits.size() == 1 && classic->updates.size() == 1,
          "code_a stmt: classic for");
    const JavaForStmt* enhanced =
        dynamic_cast<const JavaForStmt*>(stmts[4]);
    check(enhanced != nullptr && enhanced->is_enhanced &&
              enhanced->enhanced_var != nullptr &&
              enhanced->enhanced_var->name == "s",
          "code_a stmt: enhanced for");
    check(dynamic_cast<const JavaWhileStmt*>(stmts[5]) != nullptr,
          "code_a stmt: while");
    check(dynamic_cast<const JavaDoWhileStmt*>(stmts[6]) != nullptr,
          "code_a stmt: do-while");
    const JavaTryStmt* try2 =
        dynamic_cast<const JavaTryStmt*>(stmts[7]);
    check(try2 != nullptr && try2->catches.size() == 1 &&
              try2->catches[0].types.size() == 2 &&
              try2->finally_block != nullptr,
          "code_a stmt: multi-catch + finally");
    const JavaThrowStmt* throw_stmt =
        dynamic_cast<const JavaThrowStmt*>(stmts[8]);
    check(throw_stmt != nullptr &&
              dynamic_cast<const JavaNewExpr*>(throw_stmt->expr) != nullptr,
          "code_a stmt: throw new");
    const JavaReturnStmt* ret_bare =
        dynamic_cast<const JavaReturnStmt*>(stmts[9]);
    check(ret_bare != nullptr && ret_bare->expr == nullptr,
          "code_a stmt: bare return");
    const JavaReturnStmt* ret_expr =
        dynamic_cast<const JavaReturnStmt*>(stmts[10]);
    check(ret_expr != nullptr && ret_expr->expr != nullptr,
          "code_a stmt: return 1 + 2");
    check(try2 != nullptr && try2->try_block != nullptr,
          "code_a stmt: try block present");
  }
  // if / else-if / else
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            if (a) { foo(); } else if (b) { bar(); } else { baz(); }\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a if-else chain");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    const JavaIfStmt* if_stmt =
        dynamic_cast<const JavaIfStmt*>(stmts[0]);
    check(if_stmt != nullptr && if_stmt->else_ifs.size() == 1 &&
              if_stmt->else_block != nullptr,
          "code_a if: else-if + else");
  }
  // 语句末尾缺分号（行尾宽容）与多行调用
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            int x = 5\n"
        "            foo(\n"
        "                1,\n"
        "                2);\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a missing semi at line end");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    check(stmts.size() == 2, "code_a missing semi: two stmts");
  }
  // ---- A 新形态：声明 ----
  // 匿名类（单方法监听器）与 lambda（表达式体 / 块体）
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            按钮.setOnClickListener(new View.OnClickListener() {\n"
        "                public void onClick(View v) {\n"
        "                    #this.setTitle(#标题);\n"
        "                }\n"
        "            });\n"
        "            按钮.setOnClickListener(v -> #this.setTitle(#标题));\n"
        "            按钮.setOnClickListener(v -> { #this.setTitle(#标题); });\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a anon class and lambda");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    check(stmts.size() == 3, "code_a anon/lambda: three stmts");
    auto call_arg = [&](size_t i) -> const AstExpr* {
      const JavaExprStmt* es =
          dynamic_cast<const JavaExprStmt*>(stmts[i]);
      const CallExpr* call =
          es != nullptr ? dynamic_cast<const CallExpr*>(es->expr) : nullptr;
      return call != nullptr && !call->args.empty() ? call->args[0] : nullptr;
    };
    const JavaNewExpr* anon = dynamic_cast<const JavaNewExpr*>(call_arg(0));
    check(anon != nullptr && anon->is_anonymous &&
              anon->anon_methods.size() == 1 &&
              anon->anon_methods[0]->name == "onClick",
          "code_a anon: single onClick method");
    const JavaLambdaExpr* lambda_expr =
        dynamic_cast<const JavaLambdaExpr*>(call_arg(1));
    check(lambda_expr != nullptr && lambda_expr->body_expr != nullptr &&
              lambda_expr->params.size() == 1,
          "code_a lambda: expr body");
    const JavaLambdaExpr* lambda_block =
        dynamic_cast<const JavaLambdaExpr*>(call_arg(2));
    check(lambda_block != nullptr && lambda_block->body_block != nullptr,
          "code_a lambda: block body");
  }
  // 生命周期覆写 onCreate（解析层只做形态接受）
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            protected void onCreate(Bundle savedInstanceState) {\n"
        "                #this.setTitle(#标题);\n"
        "            }\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a lifecycle onCreate");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    const JavaLifecycleMethod* method =
        dynamic_cast<const JavaLifecycleMethod*>(stmts[0]);
    check(method != nullptr && method->name == "onCreate" &&
              method->params.size() == 1,
          "code_a lifecycle: onCreate with one param");
  }
  // # 引用点在 Java 表达式内
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            int n = #getCount() + 1;\n"
        "            String s = #cls<安卓窗口>.取实例().getTitle();\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a refs in java exprs");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    const JavaVarDecl* v0 = dynamic_cast<const JavaVarDecl*>(stmts[0]);
    const BinaryExpr* add =
        v0 != nullptr ? dynamic_cast<const BinaryExpr*>(v0->init) : nullptr;
    const CallExpr* ref_call =
        add != nullptr ? dynamic_cast<const CallExpr*>(add->lhs) : nullptr;
    check(ref_call != nullptr &&
              dynamic_cast<const JavaRefExpr*>(ref_call->callee) != nullptr,
          "code_a refs: #getCount() + 1");
    const JavaVarDecl* v1 = dynamic_cast<const JavaVarDecl*>(stmts[1]);
    const CallExpr* chain =
        v1 != nullptr ? dynamic_cast<const CallExpr*>(v1->init) : nullptr;
    check(chain != nullptr, "code_a refs: #cls<…>.取实例().getTitle()");
  }
  // ---- 行内 code 新形态 ----
  // 行内多条语句（同一行分号分隔）与值位置 Java 表达式
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        code foo(); bar();\n"
        "        变量 w: 整数 = code a + b\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a inline multi-stmt and expr");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    check(stmt_count(body) == 2, "code_a inline multi: two stmts");
    const BlockStmt* inline_block =
        dynamic_cast<const BlockStmt*>(stmt_at(body, 0));
    check(inline_block != nullptr && inline_block->stmts.size() == 2,
          "code_a inline multi: two CodeStmts");
    const VarDecl* w = dynamic_cast<const VarDecl*>(stmt_at(body, 1));
    const CodeExpr* init = w != nullptr ? dynamic_cast<const CodeExpr*>(w->init)
                                        : nullptr;
    check(init != nullptr && init->form == CodeForm::JavaExpr,
          "code_a inline: value expr is CodeExpr java");
  }
  // TD-F-201：@code 未闭合 / 行内 code 无内容（B 用例 9/10，原样保留）
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            foo();\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-201", "code_a TD-F-201 unclosed block");
  }
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        code\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-201", "code_a TD-F-201 inline empty");
  }
  // TD-F-402：#mem 两层嵌套 / 未知 #sys（B 用例 11/12，原样保留）
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            #mem<#mem<应用>>.启动();\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-402", "code_a TD-F-402 nested mem");
  }
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            记录(#sys<bad>);\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-402", "code_a TD-F-402 unknown sys");
  }
  // TD-F-403：@code 标记（B 用例 13，原样保留）
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code(header)\n"
        "            foo();\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-403", "code_a TD-F-403 marker");
  }
  // ---- TD-F-504：A 子集外形态（整块报，文案含“第 3 阶段仍不支持该形态”）----
  {
    const char* cases[][2] = {
        {"switch", "switch (x) { case 1: foo(); }"},
        {"generic-new", "new ArrayList<String>();"},
        {"diamond", "new ArrayList<>();"},
        {"throws", "void foo() throws Exception { }"},
        {"field-decl", "private int x;"},
        {"method-decl", "void foo() { }"},
        {"class-decl", "class Foo { }"},
        {"annotation", "@Override\n            foo();"},
        {"synchronized", "synchronized (x) { foo(); }"},
        {"assert", "assert x > 0;"},
        {"native-method", "native void foo();"},
        {"bare-block", "{ foo(); }"},
        {"try-with-resources", "try (InputStream in = open()) { foo(); }"},
        {"shift-assign", "x <<= 2;"},
    };
    for (const auto& c : cases) {
      std::string src = std::string("类 T\n    方法 M()\n        @code\n            ") +
                        c[1] + "\n        @end\n    结束 方法\n结束 类\n";
      ParseResult r = parse_source(src);
      expect_error(r, "TD-F-504", std::string("code_a TD-F-504 ") + c[0]);
    }
  }
  // TD-F-504：花括号不平衡的块（P3-2 (a)，不缝合）
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            if (x) {\n"
        "                foo();\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-504", "code_a TD-F-504 unbalanced braces");
  }
  // TD-F-504：throw 非 new 形态
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            throw e;\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-504", "code_a TD-F-504 throw non-new");
  }
  // P3-3 拓宽：匿名类多方法在解析期接受（个数边界移到 sema，按基类型
  // 判定）；此处只断言解析通过且方法数为 2。OnClickListener 只有 1 个
  // 抽象方法，sema 仍报 TD-F-510（见 sema 套件）。
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            按钮.setOnClickListener(new View.OnClickListener() {\n"
        "                public void onClick(View v) { }\n"
        "                public void onLongClick(View v) { }\n"
        "            });\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit =
        expect_ok(r, "code_a anon two methods parses");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    check(stmts.size() == 1, "code_a anon two methods: one stmt");
    const JavaExprStmt* es =
        !stmts.empty() ? dynamic_cast<const JavaExprStmt*>(stmts[0])
                       : nullptr;
    const CallExpr* call =
        es != nullptr ? dynamic_cast<const CallExpr*>(es->expr) : nullptr;
    const JavaNewExpr* anon =
        call != nullptr && !call->args.empty()
            ? dynamic_cast<const JavaNewExpr*>(call->args[0])
            : nullptr;
    check(anon != nullptr && anon->is_anonymous &&
              anon->anon_methods.size() == 2 &&
              anon->anon_methods[0]->name == "onClick" &&
              anon->anon_methods[1]->name == "onLongClick",
          "code_a anon: two methods kept");
  }
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            按钮.setOnClickListener(v -> {\n"
        "                按钮.setOnClickListener(w -> {\n"
        "                    按钮.setOnClickListener(u -> { foo(); });\n"
        "                });\n"
        "            });\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    // 外层 lambda 内再套两层 lambda：最深 3 层，超一层嵌套 → TD-F-510。
    expect_error(r, "TD-F-510", "code_a TD-F-510 nested lambda");
  }
  // TD-F-512：var 无初始化器
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            var x;\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-512", "code_a TD-F-512 var no init");
  }
  // TD-F-201：循环外 break
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            break;\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-201", "code_a TD-F-201 break outside loop");
  }
  // ---- 第 3 段 W11：@code 限制（解析层）----
  // 多字符字面量 'ab' → TD-F-201“字符字面量只能含一个字符”。
  // W10 报告称“单引号当字符字面量”报 TD-F-201，实测须多字符才触发
  // （单字符 'x' 合法；见 W11 报告 P6/P13）。
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            char c = 'ab';\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-201", "code_a TD-F-201 multi-char literal");
  }
  // 链式 #引用调用在解析层即被归为 B 形态 CodeStmt（call_tail_ok 允
  // 许链式尾巴，try_b_shape 以接收者含 # 为据接纳）——错切发生在
  // desugar，不在解析器；此处只钉解析形态。
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            #标题.getContext().getSystemService(\"window\");\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_a chained hash call");
    std::vector<const AstStmt*> stmts = code_stmts(unit);
    check(stmts.size() == 1, "code_a chained: one code stmt");
    const CodeStmt* call = stmts.empty()
                               ? nullptr
                               : dynamic_cast<const CodeStmt*>(stmts[0]);
    check(call != nullptr && call->form == CodeForm::CallExpr,
          "code_a chained: B form CallExpr");
    check(call != nullptr &&
              call->fragment.text.find("getSystemService") !=
                  std::string::npos,
          "code_a chained: fragment keeps getSystemService");
  }
  // 双引号字符串内的单引号合法（P6c 正向）。
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            String s = \"it's\";\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_ok(r, "code_a single quote in string");
  }
  // 空字符字面量 '' → TD-F-201（与 'ab' 同码，字符数须恰为一）。
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            char c = '';\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-201", "code_a TD-F-201 empty char literal");
  }
  // 单字符字面量 'x' 解析通过（P6b 正向，解析层）。
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            char c = 'x';\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_ok(r, "code_a single char literal ok");
  }
  // 字符串串联解析通过（P2 正向，解析层）。
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            String s = \"a\" + \"b\";\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_ok(r, "code_a string concat ok");
  }
  // 字符串 + 变量解析通过（P2b 正向，解析层）。
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            String a = \"你好\";\n"
        "            String s = \"问候：\" + a;\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_ok(r, "code_a string concat with var ok");
  }
}

void test_errors() {
  using namespace tiedirect;
  // N-5（第 4 阶段 V-C3 (a) 不扩）：属性读省略返回类型仍报 TD-F-201
  //（parser 强制 `:`，`parser.cpp:748`；方法可省、属性读不可省）。
  {
    ParseResult r = parse_source(
        "类 容器\n"
        "    属性读 标题()\n"
        "        返回 \"x\"\n"
        "    结束 属性\n"
        "结束 类\n");
    expect_error(r, "TD-F-201", "err TD-F-201 property read needs type");
  }
  // TD-F-506：顶级变量
  {
    ParseResult r = parse_source("变量 x = 1\n");
    expect_error(r, "TD-F-506", "err TD-F-506 top-level var");
  }
  // TD-F-506：顶级方法
  {
    ParseResult r = parse_source("方法 M()\n结束 方法\n");
    expect_error(r, "TD-F-506", "err TD-F-506 top-level method");
  }
  // TD-F-202：结束种类不匹配
  {
    ParseResult r = parse_source(
        "类 A\n"
        "    方法 M()\n"
        "    结束 类\n"
        "结束 类\n");
    expect_error(r, "TD-F-202", "err TD-F-202 end mismatch");
  }
  // TD-F-202：裸 结束
  {
    ParseResult r = parse_source(
        "类 A\n"
        "    方法 M()\n"
        "    结束\n"
        "结束 类\n");
    expect_error(r, "TD-F-202", "err TD-F-202 bare end");
  }
  // TD-F-203：创建带参数
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        变量 x = 创建 窗口(100)\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-203", "err TD-F-203 create with args");
  }
  // TD-F-201：一元 !
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        变量 x = !真\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-201", "err TD-F-201 unary bang");
  }
  // TD-F-501：接口
  {
    ParseResult r = parse_source("接口 I\n结束 接口\n");
    expect_error(r, "TD-F-501", "err TD-F-501 interface");
  }
  // TD-F-503：英文关键字
  {
    ParseResult r = parse_source("class A\n");
    expect_error(r, "TD-F-503", "err TD-F-503 class keyword");
  }
  // TD-F-507：@外部Java文件
  {
    ParseResult r = parse_source(
        "@外部Java文件\n"
        "类 A\n"
        "结束 类\n");
    expect_error(r, "TD-F-507", "err TD-F-507 external java file");
  }
  // TD-F-508：@前缀代码
  {
    ParseResult r = parse_source(
        "@前缀代码\n"
        "类 A\n"
        "结束 类\n");
    expect_error(r, "TD-F-508", "err TD-F-508 prefix code");
  }
  // TD-F-401：参数默认值用 code
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M(值: 整数 = code nativeValue())\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-401", "err TD-F-401 param default code");
  }
  // C2：`等待` 后不再限定方法调用（TD-F-304 该分支退役，改报
  // TD-F-518 的是 sema，见 tests/sema 的 await_not_task）——
  // 解析器接受任意操作数：`等待 x` 解析通过。
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        等待 x\n"
        "    结束 方法\n"
        "结束 类\n");
    check(r.unit != nullptr && !r.diags.has_errors(),
          "ok: C2 await non-call parses (sema reports TD-F-518)");
  }
  // C2：`失败(错误码, 信息)` 解析为 FailStmt。
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        失败(42, \"演示错误\")\n"
        "    结束 方法\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "fail stmt parses");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    check(stmt_count(body) == 1, "fail stmt: one stmt");
    const FailStmt* fail = dynamic_cast<const FailStmt*>(stmt_at(body, 0));
    check(fail != nullptr && fail->code != nullptr &&
              fail->message != nullptr,
          "fail stmt: FailStmt with code + message");
    const IntLiteral* code =
        fail != nullptr ? dynamic_cast<const IntLiteral*>(fail->code) : nullptr;
    check(code != nullptr && code->value == 42, "fail stmt: code 42");
  }
  // 首错模式：两处错误只报首错
  {
    ParseResult r = parse_source(
        "变量 x = 1\n"
        "变量 y = 2\n");
    check(r.unit == nullptr && r.diags.size() == 1 &&
              r.diags.first_error().code == "TD-F-506",
          "err: first-error mode reports one error");
  }
  // 未知注解解析期不报错（Enter 遍报 TD-F-303，属 sema）
  {
    ParseResult r = parse_source(
        "@未知注解\n"
        "类 A\n"
        "结束 类\n");
    check(r.unit != nullptr && !r.diags.has_errors(),
          "err: unknown annotation parses (sema reports TD-F-303)");
  }
  // 包名不在首部
  {
    ParseResult r = parse_source(
        "类 A\n"
        "结束 类\n"
        "包名 示例\n");
    expect_error(r, "TD-F-201", "err: package not first");
  }
  // 导入在类之后
  {
    ParseResult r = parse_source(
        "类 A\n"
        "结束 类\n"
        "导入 结绳.安卓\n");
    expect_error(r, "TD-F-201", "err: import after class");
  }
}

int dump_ast(const std::string& path) {
  std::ifstream in(path);
  if (!in) {
    std::cerr << "cannot open " << path << "\n";
    return 1;
  }
  std::stringstream buffer;
  buffer << in.rdbuf();
  std::string src = buffer.str();
  std::string display_path = path;
  size_t slash = display_path.find_last_of("/\\");
  if (slash != std::string::npos) display_path = display_path.substr(slash + 1);
  tiedirect::Diagnostics diags;
  diags.set_file_path(0, display_path);
  tiedirect::Lexer lexer(src, 0, diags);
  std::vector<tiedirect::Token> tokens = lexer.tokenize();
  if (diags.has_errors()) {
    for (const auto& diag : diags.items()) {
      std::cout << "ERROR " << diag.code << " " << diag.file_path << ":"
                << diag.range.begin.line << ":" << diag.range.begin.column << " "
                << diag.message << "\n";
    }
    return 0;
  }
  tiedirect::Arena arena;
  tiedirect::Parser parser(tokens, arena, diags);
  tiedirect::AstCompilationUnit* unit = parser.parse();
  if (unit == nullptr) {
    for (const auto& diag : diags.items()) {
      std::cout << "ERROR " << diag.code << " " << diag.file_path << ":"
                << diag.range.begin.line << ":" << diag.range.begin.column << " "
                << diag.message << "\n";
    }
    return 0;
  }
  std::cout << tiedirect::print_ast(unit);
  return 0;
}

void test_union_decl() {
  using namespace tiedirect;
  // 联合声明（第 4 阶段 Q_rsqrt）：顶级 `联合 F32位` + 变量成员 +
  // `结束 联合`；成员类型与顺序保留。
  {
    ParseResult r = parse_source(
        "联合 F32位\n"
        "    变量 f: 单精度\n"
        "    变量 i: 整数\n"
        "结束 联合\n");
    AstCompilationUnit* unit = expect_ok(r, "union decl");
    check(unit->unions.size() == 1, "union: one union");
    const UnionDecl* u = unit->unions[0];
    check(u != nullptr && u->name == "F32位", "union: name F32位");
    check(u != nullptr && u->members.size() == 2, "union: two members");
    check(u != nullptr && u->members[0]->name == "f" &&
              u->members[0]->type != nullptr &&
              u->members[0]->type->name == "单精度",
          "union: member f 单精度");
    check(u != nullptr && u->members[1]->name == "i" &&
              u->members[1]->type != nullptr &&
              u->members[1]->type->name == "整数",
          "union: member i 整数");
  }
  // 联合与类共存：联合在类前、类后皆可；导入须在二者之前（另测）。
  {
    ParseResult r = parse_source(
        "类 T\n"
        "结束 类\n"
        "联合 U\n"
        "    变量 a: 整数\n"
        "    变量 b: 长整数\n"
        "结束 联合\n");
    AstCompilationUnit* unit = expect_ok(r, "union after class");
    check(unit->classes.size() == 1 && unit->unions.size() == 1,
          "union: class + union coexist");
  }
  // 结束种类不匹配：`结束 类` 闭合联合报 TD-F-202。
  {
    ParseResult r = parse_source(
        "联合 U\n"
        "    变量 a: 整数\n"
        "    变量 b: 整数\n"
        "结束 类\n");
    expect_error(r, "TD-F-202", "union end mismatch");
  }
  // 非变量成员：方法报 TD-F-201。
  {
    ParseResult r = parse_source(
        "联合 U\n"
        "    方法 M()\n"
        "    结束 方法\n"
        "结束 联合\n");
    expect_error(r, "TD-F-201", "union method member rejected");
  }
  // 泛型 / 继承：报 TD-F-201。
  {
    ParseResult r = parse_source(
        "联合 U<整数>\n"
        "    变量 a: 整数\n"
        "    变量 b: 整数\n"
        "结束 联合\n");
    expect_error(r, "TD-F-201", "union generics rejected");
    ParseResult r2 = parse_source(
        "联合 U : 基类\n"
        "    变量 a: 整数\n"
        "    变量 b: 整数\n"
        "结束 联合\n");
    expect_error(r2, "TD-F-201", "union base rejected");
  }
  // 顶级 `联合` 关键字：词法归一为 KwUnion。
  {
    ParseResult r = parse_source(
        "联合 F32位\n"
        "    变量 f: 单精度\n"
        "    变量 i: 整数\n"
        "结束 联合\n");
    check(!r.tokens.empty() && r.tokens[0].kind == TokenKind::Keyword &&
              r.tokens[0].canonical_kind == TokenKind::KwUnion,
          "union: 联合 is KwUnion");
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 3 && std::string(argv[1]) == "--dump-ast") {
    return dump_ast(argv[2]);
  }
  test_greeting_and_decls();
  test_expressions();
  test_union_decl();
  test_control_flow();
  test_code_a();
  test_errors();
  std::cout << "PASS " << g_passed << "/" << g_total << " assertions\n";
  return g_passed == g_total ? 0 : 1;
}
