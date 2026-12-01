// tests/parser：parser + @code 方案 B 单元测试。
// 用法：无参数 → 跑全部断言；--dump-ast <文件> → 打印 AST 或诊断
//（供 run_tests.py 做黄金文件比对）。
// 断言覆盖：导入/包名、类/方法/事件/属性解析、循环四形态、
// @code B 三类形态与 TD-F-504/TD-F-201、首错模式。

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
    check(await != nullptr && dynamic_cast<const CallExpr*>(await->call) != nullptr,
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

void test_code_b() {
  using namespace tiedirect;
  // 块式三行：调用 / 赋值 / return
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
    AstCompilationUnit* unit = expect_ok(r, "code_b block");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    check(stmt_count(body) == 1, "code_b: one block stmt");
    const BlockStmt* code_block = dynamic_cast<const BlockStmt*>(stmt_at(body, 0));
    check(code_block != nullptr && code_block->stmts.size() == 3,
          "code_b: three code stmts");
    const CodeStmt* call = dynamic_cast<const CodeStmt*>(code_block->stmts[0]);
    check(call != nullptr && call->form == CodeForm::CallExpr,
          "code_b: call form");
    check(call != nullptr && call->fragment.refs.size() == 2,
          "code_b: call has 2 refs");
    check(call != nullptr && call->fragment.refs[0].kind == CodeRefKind::This,
          "code_b: ref #this");
    check(call != nullptr && call->fragment.refs[1].kind == CodeRefKind::Name &&
              call->fragment.refs[1].text == "标题",
          "code_b: ref #标题");
    const CodeStmt* assign = dynamic_cast<const CodeStmt*>(code_block->stmts[1]);
    check(assign != nullptr && assign->form == CodeForm::Assign,
          "code_b: assign form");
    const CodeStmt* ret = dynamic_cast<const CodeStmt*>(code_block->stmts[2]);
    check(ret != nullptr && ret->form == CodeForm::ReturnCall,
          "code_b: return form");
  }
  // 行内 code：变量初始化与单行方法
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        变量 v: 整数 = code nativeValue()\n"
        "        code #this.setTitle(#标题);\n"
        "    结束 方法\n"
        "    方法 原生(): 整数 = code nativeCall()\n"
        "结束 类\n");
    AstCompilationUnit* unit = expect_ok(r, "code_b inline");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    check(stmt_count(body) == 2, "code_b inline: two stmts");
    const VarDecl* v = dynamic_cast<const VarDecl*>(stmt_at(body, 0));
    const CodeExpr* init = v != nullptr ? dynamic_cast<const CodeExpr*>(v->init)
                                        : nullptr;
    check(init != nullptr && init->form == CodeForm::CallExpr,
          "code_b inline: var init is CodeExpr call");
    const CodeStmt* stmt = dynamic_cast<const CodeStmt*>(stmt_at(body, 1));
    check(stmt != nullptr && stmt->form == CodeForm::CallExpr,
          "code_b inline: code statement call");
    const MethodDecl* native =
        dynamic_cast<const MethodDecl*>(find_member(cls, "原生"));
    check(native != nullptr && native->is_single_line,
          "code_b inline: single-line method");
    const ReturnStmt* ret =
        native != nullptr ? dynamic_cast<const ReturnStmt*>(native->body) : nullptr;
    check(ret != nullptr && dynamic_cast<const CodeExpr*>(ret->expr) != nullptr,
          "code_b inline: single-line body is CodeExpr");
  }
  // # 引用点形态：cls / mem / get / set / sys / expr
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
    AstCompilationUnit* unit = expect_ok(r, "code_b refs");
    const ClassDecl* cls = first_class(unit);
    const MethodDecl* m = dynamic_cast<const MethodDecl*>(find_member(cls, "M"));
    const BlockStmt* body = method_body(m);
    const BlockStmt* code_block = dynamic_cast<const BlockStmt*>(stmt_at(body, 0));
    check(code_block != nullptr && code_block->stmts.size() == 5,
          "code_b refs: five stmts");
    auto ref_kind = [&](size_t stmt_index) {
      const CodeStmt* s = dynamic_cast<const CodeStmt*>(code_block->stmts[stmt_index]);
      if (s == nullptr || s->fragment.refs.empty()) return CodeRefKind::Name;
      return s->fragment.refs[0].kind;
    };
    check(ref_kind(0) == CodeRefKind::Class, "code_b refs: #cls");
    check(ref_kind(1) == CodeRefKind::Member, "code_b refs: #mem");
    check(ref_kind(2) == CodeRefKind::Get, "code_b refs: #get");
    check(ref_kind(3) == CodeRefKind::Set, "code_b refs: #set");
    check(ref_kind(4) == CodeRefKind::Sys, "code_b refs: #sys");
  }
  // TD-F-504：try-catch / if / 局部变量 / 一行多语句
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            try { foo(); } catch (Exception e) { }\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-504", "code_b TD-F-504 try-catch");
  }
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            if (x) { foo(); }\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-504", "code_b TD-F-504 if");
  }
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            int x = 5;\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-504", "code_b TD-F-504 local var");
  }
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            foo(); bar();\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-504", "code_b TD-F-504 multi-stmt one line");
  }
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            x = 5;\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-504", "code_b TD-F-504 plain assign no ref");
  }
  // TD-F-201：@code 未闭合 / 行内 code 无内容
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            foo();\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-201", "code_b TD-F-201 unclosed block");
  }
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        code\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-201", "code_b TD-F-201 inline empty");
  }
  // TD-F-402：#mem 两层嵌套 / 未知 #sys
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code\n"
        "            #mem<#mem<应用>>.启动();\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-402", "code_b TD-F-402 nested mem");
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
    expect_error(r, "TD-F-402", "code_b TD-F-402 unknown sys");
  }
  // TD-F-403：@code 标记
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        @code(header)\n"
        "            foo();\n"
        "        @end\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-403", "code_b TD-F-403 marker");
  }
}

void test_errors() {
  using namespace tiedirect;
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
  // TD-F-304：等待后不是调用
  {
    ParseResult r = parse_source(
        "类 T\n"
        "    方法 M()\n"
        "        等待 x\n"
        "    结束 方法\n"
        "结束 类\n");
    expect_error(r, "TD-F-304", "err TD-F-304 await non-call");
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

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 3 && std::string(argv[1]) == "--dump-ast") {
    return dump_ast(argv[2]);
  }
  test_greeting_and_decls();
  test_expressions();
  test_control_flow();
  test_code_b();
  test_errors();
  std::cout << "PASS " << g_passed << "/" << g_total << " assertions\n";
  return g_passed == g_total ? 0 : 1;
}
