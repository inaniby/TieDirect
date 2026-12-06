#include "parser/ast_printer.h"

namespace tiedirect {

namespace {

const char* code_form_name(CodeForm form) {
  switch (form) {
    case CodeForm::CallExpr: return "call";
    case CodeForm::Assign: return "assign";
    case CodeForm::ReturnCall: return "return";
    case CodeForm::JavaExpr: return "java";
  }
  return "?";
}

const char* code_ref_kind_name(CodeRefKind kind) {
  switch (kind) {
    case CodeRefKind::This: return "this";
    case CodeRefKind::Name: return "name";
    case CodeRefKind::Class: return "cls";
    case CodeRefKind::NativeClass: return "ncls";
    case CodeRefKind::Member: return "mem";
    case CodeRefKind::Expr: return "expr";
    case CodeRefKind::Get: return "get";
    case CodeRefKind::Set: return "set";
    case CodeRefKind::Sys: return "sys";
    case CodeRefKind::Error: return "error";
  }
  return "?";
}

const char* loop_kind_name(LoopKind kind) {
  switch (kind) {
    case LoopKind::Count: return "count";
    case LoopKind::Iter: return "iter";
    case LoopKind::KeyValue: return "keyvalue";
    case LoopKind::Cond: return "cond";
  }
  return "?";
}

const char* binary_op_name(BinaryOp op) {
  switch (op) {
    case BinaryOp::Assign: return "=";
    case BinaryOp::Swap: return "<=>";
    case BinaryOp::Or: return "或";
    case BinaryOp::And: return "且";
    case BinaryOp::BitOr: return "|";
    case BinaryOp::BitAnd: return "&";
    case BinaryOp::BitXor: return "^";
    case BinaryOp::Eq: return "==";
    case BinaryOp::Ne: return "!=";
    case BinaryOp::Lt: return "<";
    case BinaryOp::Gt: return ">";
    case BinaryOp::Le: return "<=";
    case BinaryOp::Ge: return ">=";
    case BinaryOp::Question: return "?";
    case BinaryOp::Add: return "+";
    case BinaryOp::Sub: return "-";
    case BinaryOp::Mul: return "*";
    case BinaryOp::Div: return "/";
    case BinaryOp::Mod: return "%";
    case BinaryOp::Shl: return "<<";
    case BinaryOp::Shr: return ">>";
    case BinaryOp::ShrU: return ">>>";
    case BinaryOp::AddAssign: return "+=";
    case BinaryOp::SubAssign: return "-=";
    case BinaryOp::MulAssign: return "*=";
    case BinaryOp::DivAssign: return "/=";
    case BinaryOp::ModAssign: return "%=";
    case BinaryOp::BitAndAssign: return "&=";
    case BinaryOp::BitOrAssign: return "|=";
    case BinaryOp::BitXorAssign: return "^=";
  }
  return "?";
}

std::string quoted(const std::string& value) {
  std::string out = "\"";
  for (char c : value) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\t': out += "\\t"; break;
      default: out.push_back(c); break;
    }
  }
  out.push_back('"');
  return out;
}

class Printer {
 public:
  explicit Printer(std::string& out) : out_(out) {}

  void line(const std::string& text) {
    out_.append(static_cast<size_t>(indent_) * 2, ' ');
    out_ += text;
    out_.push_back('\n');
  }

  void print_unit(const AstCompilationUnit* unit) {
    line("CompilationUnit");
    ++indent_;
    if (unit->package != nullptr) line("Package: " + unit->package->name);
    for (const ImportDecl* import : unit->imports) {
      line("Import: " + import->target);
    }
    for (const ClassDecl* cls : unit->classes) print_class(cls);
    --indent_;
  }

  void print_annotations(const std::vector<Annotation*>& annotations) {
    for (const Annotation* ann : annotations) {
      std::string text = "Annotation: @" + ann->name;
      if (!ann->args.empty()) {
        text += "(";
        bool first = true;
        for (const AnnotationArg& arg : ann->args) {
          if (!first) text += ", ";
          first = false;
          if (!arg.name.empty()) {
            text += arg.name;
            text += "=";
          }
          text += "<expr>";
        }
        text += ")";
      }
      line(text);
    }
  }

  // 类型全称渲染：名 + 泛型实参 + 数组后缀 + 可空。所有内联类型
  // 位置共用，避免只取 ->name 丢掉泛型/数组。
  std::string type_string(const TypeRef* type) {
    if (type == nullptr) return "?";
    if (type->array_element != nullptr) {
      std::string text = type_string(type->array_element);
      text += type->capacity != nullptr ? "[N]" : "[]";
      if (type->nullable) text += "?";
      return text;
    }
    std::string text = type->name;
    if (!type->generic_args.empty()) {
      text += "<";
      bool first = true;
      for (const TypeRef* arg : type->generic_args) {
        if (!first) text += ", ";
        first = false;
        text += type_string(arg);
      }
      text += ">";
    }
    if (type->nullable) text += "?";
    return text;
  }

  void print_type(const TypeRef* type) {
    std::string text = type_string(type);
    if (type->is_empty) text += " (empty)";
    line("Type: " + text);
  }

  void print_params(const std::vector<Param>& params) {
    for (const Param& param : params) {
      std::string text = "Param: " + param.name + ": " + type_string(param.type);
      if (param.default_expr != nullptr) text += " = <expr>";
      line(text);
    }
  }

  void print_class(const ClassDecl* cls) {
    std::string text = "Class: " + cls->name;
    if (!cls->generic_params.empty()) {
      text += "<";
      bool first = true;
      for (const GenericParam& param : cls->generic_params) {
        if (!first) text += ", ";
        first = false;
        text += param.name;
        if (param.default_type != nullptr) {
          text += " = ";
          text += type_string(param.default_type);
        }
      }
      text += ">";
    }
    if (cls->base != nullptr) {
      text += " : ";
      text += type_string(cls->base);
    }
    line(text);
    ++indent_;
    print_annotations(cls->annotations);
    for (const AstNode* member : cls->members) print_member(member);
    --indent_;
  }

  void print_member(const AstNode* member) {
    if (auto* var = dynamic_cast<const VarDecl*>(member)) {
      std::string text = "Field: " + var->name;
      if (var->type != nullptr) {
        text += ": ";
        text += type_string(var->type);
      }
      if (var->init != nullptr) text += " = <expr>";
      line(text);
      if (var->init != nullptr) {
        ++indent_;
        print_expr(var->init);
        --indent_;
      }
      return;
    }
    if (auto* con = dynamic_cast<const ConstDecl*>(member)) {
      std::string text = "Const: " + con->name + ": " + type_string(con->type);
      if (con->init != nullptr) text += " = <expr>";
      line(text);
      if (con->init != nullptr) {
        ++indent_;
        print_expr(con->init);
        --indent_;
      }
      return;
    }
    if (auto* method = dynamic_cast<const MethodDecl*>(member)) {
      std::string text = "Method: ";
      if (method->is_operator) {
        text += "operator " + method->op_text;
      } else if (method->is_index_read) {
        text += "[]";
      } else if (method->is_index_write) {
        text += "[]=";
      } else {
        text += method->name;
      }
      text += "(";
      bool first = true;
      for (const Param& param : method->params) {
        if (!first) text += ", ";
        first = false;
        text += param.name;
        text += ": ";
        text += type_string(param.type);
        if (param.default_expr != nullptr) text += " = <default>";
      }
      text += ")";
      if (method->return_type != nullptr) {
        text += ": ";
        text += type_string(method->return_type);
      }
      if (method->is_placeholder) text += " = ...";
      if (method->is_single_line) text += " [single-line]";
      line(text);
      ++indent_;
      print_annotations(method->annotations);
      if (method->body != nullptr) print_stmt(method->body);
      --indent_;
      return;
    }
    if (auto* prop = dynamic_cast<const PropertyReadDecl*>(member)) {
      line("PropertyRead: " + prop->name + ": " +
           type_string(prop->return_type));
      ++indent_;
      if (prop->body != nullptr) print_stmt(prop->body);
      --indent_;
      return;
    }
    if (auto* prop = dynamic_cast<const PropertyWriteDecl*>(member)) {
      line("PropertyWrite: " + prop->name + "(" + prop->param.name + ": " +
           type_string(prop->param.type) + ")");
      ++indent_;
      if (prop->body != nullptr) print_stmt(prop->body);
      --indent_;
      return;
    }
    if (auto* event = dynamic_cast<const DefineEventDecl*>(member)) {
      std::string text = "DefineEvent: " + event->name + "(";
      bool first = true;
      for (const Param& param : event->params) {
        if (!first) text += ", ";
        first = false;
        text += param.name;
        text += ": ";
        text += type_string(param.type);
      }
      text += ")";
      if (event->return_type != nullptr) {
        text += ": ";
        text += type_string(event->return_type);
      }
      line(text);
      return;
    }
    if (auto* event = dynamic_cast<const EventBlockDecl*>(member)) {
      std::string target_name = "<target>";
      if (auto* target = dynamic_cast<const IdentifierExpr*>(event->target)) {
        target_name = target->name;
      }
      line("EventBlock: " + target_name + ":" + event->event_name);
      ++indent_;
      print_expr(event->target);
      print_params(event->params);
      if (event->body != nullptr) print_stmt(event->body);
      --indent_;
      return;
    }
    if (auto* code = dynamic_cast<const CodeStmt*>(member)) {
      print_code_stmt(code);
      return;
    }
    line("<unknown member>");
  }

  void print_code_stmt(const CodeStmt* code) {
    line(std::string("Code: ") + code_form_name(code->form) + " " +
         code->fragment.text);
    ++indent_;
    for (const CodeRef& ref : code->fragment.refs) {
      line(std::string("Ref: #") + code_ref_kind_name(ref.kind) + "<" + ref.text +
           ">");
    }
    --indent_;
  }

  void print_stmt(const AstStmt* stmt) {
    if (auto* block = dynamic_cast<const BlockStmt*>(stmt)) {
      line("Block");
      ++indent_;
      for (const AstStmt* child : block->stmts) print_stmt(child);
      --indent_;
      return;
    }
    if (auto* var = dynamic_cast<const VarDecl*>(stmt)) {
      std::string text = "Var: " + var->name;
      if (var->type != nullptr) {
        text += ": ";
        text += type_string(var->type);
      }
      line(text);
      if (var->init != nullptr) {
        ++indent_;
        print_expr(var->init);
        --indent_;
      }
      return;
    }
    if (auto* con = dynamic_cast<const ConstDecl*>(stmt)) {
      line("Const: " + con->name + ": " + type_string(con->type));
      if (con->init != nullptr) {
        ++indent_;
        print_expr(con->init);
        --indent_;
      }
      return;
    }
    if (auto* if_stmt = dynamic_cast<const IfStmt*>(stmt)) {
      line("If");
      ++indent_;
      line("Cond:");
      ++indent_;
      print_expr(if_stmt->cond);
      --indent_;
      line("Then:");
      ++indent_;
      print_stmt(if_stmt->then_block);
      --indent_;
      for (const IfStmt::ElseIf& branch : if_stmt->else_ifs) {
        line("ElseIf:");
        ++indent_;
        print_expr(branch.cond);
        print_stmt(branch.block);
        --indent_;
      }
      if (if_stmt->else_block != nullptr) {
        line("Else:");
        ++indent_;
        print_stmt(if_stmt->else_block);
        --indent_;
      }
      --indent_;
      return;
    }
    if (auto* match = dynamic_cast<const MatchStmt*>(stmt)) {
      line("Match");
      ++indent_;
      line("Scrutinee:");
      ++indent_;
      print_expr(match->scrutinee);
      --indent_;
      for (const MatchArm& arm : match->arms) {
        line("Arm:");
        ++indent_;
        for (const AstExpr* pattern : arm.patterns) print_expr(pattern);
        print_stmt(arm.block);
        --indent_;
      }
      if (match->else_block != nullptr) {
        line("Else:");
        ++indent_;
        print_stmt(match->else_block);
        --indent_;
      }
      --indent_;
      return;
    }
    if (auto* loop = dynamic_cast<const LoopStmt*>(stmt)) {
      std::string text = "Loop: ";
      text += loop_kind_name(loop->kind);
      if (loop->kind == LoopKind::Count) {
        text += " var=" + loop->var_name;
        if (loop->start != nullptr) text += " start=<expr>";
        text += " end=<expr>";
        if (loop->step != nullptr) text += " step=<expr>";
      } else if (loop->kind == LoopKind::Iter) {
        text += " item=" + loop->item_name;
      } else if (loop->kind == LoopKind::KeyValue) {
        text += " key=" + loop->key_name + " value=" + loop->value_name;
      }
      line(text);
      ++indent_;
      if (loop->source != nullptr) print_expr(loop->source);
      if (loop->start != nullptr) print_expr(loop->start);
      if (loop->end != nullptr) print_expr(loop->end);
      if (loop->step != nullptr) print_expr(loop->step);
      if (loop->cond != nullptr) print_expr(loop->cond);
      if (loop->body != nullptr) print_stmt(loop->body);
      --indent_;
      return;
    }
    if (auto* ret = dynamic_cast<const ReturnStmt*>(stmt)) {
      line("Return");
      if (ret->expr != nullptr) {
        ++indent_;
        print_expr(ret->expr);
        --indent_;
      }
      return;
    }
    if (auto* fail = dynamic_cast<const FailStmt*>(stmt)) {
      // 第 4 阶段 C2：失败(错误码, 信息)。
      line("Fail");
      ++indent_;
      print_expr(fail->code);
      print_expr(fail->message);
      --indent_;
      return;
    }
    if (dynamic_cast<const BreakStmt*>(stmt) != nullptr) {
      line("Break");
      return;
    }
    if (dynamic_cast<const ContinueStmt*>(stmt) != nullptr) {
      line("Continue");
      return;
    }
    if (dynamic_cast<const SubscribeEventStmt*>(stmt) != nullptr) {
      line("SubscribeEvent");
      return;
    }
    if (auto* expr_stmt = dynamic_cast<const ExprStmt*>(stmt)) {
      line("ExprStmt");
      ++indent_;
      print_expr(expr_stmt->expr);
      --indent_;
      return;
    }
    if (auto* event = dynamic_cast<const EventBlockDecl*>(stmt)) {
      std::string target_name = "<target>";
      if (auto* target = dynamic_cast<const IdentifierExpr*>(event->target)) {
        target_name = target->name;
      }
      line("EventBlock: " + target_name + ":" + event->event_name);
      ++indent_;
      print_expr(event->target);
      print_params(event->params);
      if (event->body != nullptr) print_stmt(event->body);
      --indent_;
      return;
    }
    if (auto* code = dynamic_cast<const CodeStmt*>(stmt)) {
      print_code_stmt(code);
      return;
    }
    // ---- Java 子集（方案 A）----
    if (auto* var = dynamic_cast<const JavaVarDecl*>(stmt)) {
      std::string text = "JavaVar: ";
      if (var->is_final) text += "final ";
      text += var->name;
      text += ": ";
      text += var->is_var ? "var" : type_string(var->type);
      line(text);
      if (var->init != nullptr) {
        ++indent_;
        print_expr(var->init);
        --indent_;
      }
      return;
    }
    if (auto* expr_stmt = dynamic_cast<const JavaExprStmt*>(stmt)) {
      line("JavaExprStmt");
      ++indent_;
      print_expr(expr_stmt->expr);
      --indent_;
      return;
    }
    if (auto* ret = dynamic_cast<const JavaReturnStmt*>(stmt)) {
      line("JavaReturn");
      if (ret->expr != nullptr) {
        ++indent_;
        print_expr(ret->expr);
        --indent_;
      }
      return;
    }
    if (auto* if_stmt = dynamic_cast<const JavaIfStmt*>(stmt)) {
      line("JavaIf");
      ++indent_;
      line("Cond:");
      ++indent_;
      print_expr(if_stmt->cond);
      --indent_;
      line("Then:");
      ++indent_;
      print_stmt(if_stmt->then_block);
      --indent_;
      for (const JavaIfStmt::ElseIf& branch : if_stmt->else_ifs) {
        line("ElseIf:");
        ++indent_;
        print_expr(branch.cond);
        print_stmt(branch.block);
        --indent_;
      }
      if (if_stmt->else_block != nullptr) {
        line("Else:");
        ++indent_;
        print_stmt(if_stmt->else_block);
        --indent_;
      }
      --indent_;
      return;
    }
    if (auto* for_stmt = dynamic_cast<const JavaForStmt*>(stmt)) {
      line(for_stmt->is_enhanced ? "JavaFor: enhanced" : "JavaFor: classic");
      ++indent_;
      if (for_stmt->is_enhanced) {
        if (for_stmt->enhanced_var != nullptr) print_stmt(for_stmt->enhanced_var);
        if (for_stmt->iterable != nullptr) print_expr(for_stmt->iterable);
      } else {
        for (const AstStmt* init : for_stmt->inits) print_stmt(init);
        if (for_stmt->cond != nullptr) print_expr(for_stmt->cond);
        for (const AstStmt* update : for_stmt->updates) print_stmt(update);
      }
      if (for_stmt->body != nullptr) print_stmt(for_stmt->body);
      --indent_;
      return;
    }
    if (auto* while_stmt = dynamic_cast<const JavaWhileStmt*>(stmt)) {
      line("JavaWhile");
      ++indent_;
      print_expr(while_stmt->cond);
      if (while_stmt->body != nullptr) print_stmt(while_stmt->body);
      --indent_;
      return;
    }
    if (auto* do_stmt = dynamic_cast<const JavaDoWhileStmt*>(stmt)) {
      line("JavaDoWhile");
      ++indent_;
      if (do_stmt->body != nullptr) print_stmt(do_stmt->body);
      print_expr(do_stmt->cond);
      --indent_;
      return;
    }
    if (dynamic_cast<const JavaBreakStmt*>(stmt) != nullptr) {
      line("JavaBreak");
      return;
    }
    if (dynamic_cast<const JavaContinueStmt*>(stmt) != nullptr) {
      line("JavaContinue");
      return;
    }
    if (auto* try_stmt = dynamic_cast<const JavaTryStmt*>(stmt)) {
      line("JavaTry");
      ++indent_;
      if (try_stmt->try_block != nullptr) print_stmt(try_stmt->try_block);
      for (const JavaTryStmt::CatchClause& clause : try_stmt->catches) {
        std::string text = "Catch: ";
        bool first = true;
        for (const TypeRef* type : clause.types) {
          if (!first) text += " | ";
          first = false;
          text += type_string(type);
        }
        text += " ";
        text += clause.var_name;
        line(text);
        ++indent_;
        if (clause.block != nullptr) print_stmt(clause.block);
        --indent_;
      }
      if (try_stmt->finally_block != nullptr) {
        line("Finally:");
        ++indent_;
        print_stmt(try_stmt->finally_block);
        --indent_;
      }
      --indent_;
      return;
    }
    if (auto* throw_stmt = dynamic_cast<const JavaThrowStmt*>(stmt)) {
      line("JavaThrow");
      ++indent_;
      print_expr(throw_stmt->expr);
      --indent_;
      return;
    }
    if (auto* method = dynamic_cast<const JavaLifecycleMethod*>(stmt)) {
      std::string text = "JavaLifecycle: ";
      for (const std::string& mod : method->modifiers) {
        text += mod;
        text += " ";
      }
      text += method->return_type != nullptr ? type_string(method->return_type)
                                             : "void";
      text += " ";
      text += method->name;
      line(text);
      ++indent_;
      print_params(method->params);
      if (method->body != nullptr) print_stmt(method->body);
      --indent_;
      return;
    }
    line("<unknown stmt>");
  }

  void print_expr(const AstExpr* expr) {
    if (expr == nullptr) {
      line("<empty arg>");
      return;
    }
    if (auto* lit = dynamic_cast<const IntLiteral*>(expr)) {
      line("Int: " + lit->text);
      return;
    }
    if (auto* lit = dynamic_cast<const FloatLiteral*>(expr)) {
      line("Float: " + lit->text);
      return;
    }
    if (auto* lit = dynamic_cast<const CharLiteral*>(expr)) {
      line("Char: " + lit->text);
      return;
    }
    if (auto* lit = dynamic_cast<const StringLiteral*>(expr)) {
      line("String: " + quoted(lit->value));
      return;
    }
    if (auto* lit = dynamic_cast<const LongStringLiteral*>(expr)) {
      line("LongString: " + quoted(lit->value));
      return;
    }
    if (auto* lit = dynamic_cast<const BoolLiteral*>(expr)) {
      line(std::string("Bool: ") + (lit->value ? "真" : "假"));
      return;
    }
    if (dynamic_cast<const NullLiteral*>(expr) != nullptr) {
      line("Null: 空");
      return;
    }
    if (auto* ident = dynamic_cast<const IdentifierExpr*>(expr)) {
      line("Ident: " + ident->name);
      return;
    }
    if (auto* ref = dynamic_cast<const PropertyRefExpr*>(expr)) {
      line("PropRef: $" + ref->name);
      return;
    }
    if (auto* field = dynamic_cast<const FieldAccessExpr*>(expr)) {
      line("Field: ." + field->field);
      ++indent_;
      print_expr(field->object);
      --indent_;
      return;
    }
    if (auto* call = dynamic_cast<const CallExpr*>(expr)) {
      line("Call");
      ++indent_;
      print_expr(call->callee);
      for (const AstExpr* arg : call->args) print_expr(arg);
      --indent_;
      return;
    }
    if (auto* index = dynamic_cast<const IndexExpr*>(expr)) {
      line("Index");
      ++indent_;
      print_expr(index->object);
      print_expr(index->index);
      --indent_;
      return;
    }
    if (auto* create = dynamic_cast<const CreateExpr*>(expr)) {
      line("Create: " + create->type->name);
      return;
    }
    if (auto* cast = dynamic_cast<const CastExpr*>(expr)) {
      line("Cast: :" + cast->target->name);
      ++indent_;
      print_expr(cast->expr);
      --indent_;
      return;
    }
    if (auto* belongs = dynamic_cast<const BelongsExpr*>(expr)) {
      line("Belongs: 属于 " + belongs->target->name);
      ++indent_;
      print_expr(belongs->expr);
      --indent_;
      return;
    }
    if (auto* bin = dynamic_cast<const BinaryExpr*>(expr)) {
      line(std::string("Binary: ") + binary_op_name(bin->op));
      ++indent_;
      print_expr(bin->lhs);
      print_expr(bin->rhs);
      --indent_;
      return;
    }
    if (auto* unary = dynamic_cast<const UnaryExpr*>(expr)) {
      line(std::string(unary->is_postfix ? "Postfix: " : "Unary: ") + unary->op);
      ++indent_;
      print_expr(unary->operand);
      --indent_;
      return;
    }
    if (auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
      line("Tuple");
      ++indent_;
      for (const AstExpr* element : tuple->elements) print_expr(element);
      --indent_;
      return;
    }
    if (auto* array = dynamic_cast<const ArrayLiteralExpr*>(expr)) {
      line("ArrayLiteral");
      ++indent_;
      for (const AstExpr* element : array->elements) print_expr(element);
      --indent_;
      return;
    }
    if (auto* await = dynamic_cast<const AwaitExpr*>(expr)) {
      line("Await");
      ++indent_;
      print_expr(await->operand);
      --indent_;
      return;
    }
    if (auto* trigger = dynamic_cast<const EventTriggerExpr*>(expr)) {
      line("EventTrigger: #" + trigger->name);
      ++indent_;
      for (const AstExpr* arg : trigger->args) print_expr(arg);
      --indent_;
      return;
    }
    if (auto* code = dynamic_cast<const CodeExpr*>(expr)) {
      line(std::string("CodeExpr: ") + code_form_name(code->form) + " " +
           code->fragment.text);
      ++indent_;
      for (const CodeRef& ref : code->fragment.refs) {
        line(std::string("Ref: #") + code_ref_kind_name(ref.kind) + "<" + ref.text +
             ">");
      }
      --indent_;
      return;
    }
    // ---- Java 子集（方案 A）----
    if (auto* ref = dynamic_cast<const JavaRefExpr*>(expr)) {
      line(std::string("JavaRef: #") + code_ref_kind_name(ref->ref.kind) + "<" +
           ref->ref.text + ">");
      return;
    }
    if (auto* ternary = dynamic_cast<const JavaTernaryExpr*>(expr)) {
      line("JavaTernary");
      ++indent_;
      print_expr(ternary->cond);
      print_expr(ternary->then_expr);
      print_expr(ternary->else_expr);
      --indent_;
      return;
    }
    if (auto* nw = dynamic_cast<const JavaNewExpr*>(expr)) {
      line(std::string("JavaNew: ") + type_string(nw->type) +
           (nw->is_array ? "[]" : "") + (nw->is_anonymous ? " (anonymous)" : ""));
      ++indent_;
      for (const AstExpr* arg : nw->args) print_expr(arg);
      for (const AstExpr* size : nw->array_sizes) print_expr(size);
      if (nw->array_init != nullptr) print_expr(nw->array_init);
      for (const JavaAnonMethod* method : nw->anon_methods) {
        std::string text = "AnonMethod: ";
        for (const std::string& mod : method->modifiers) {
          text += mod;
          text += " ";
        }
        text += method->return_type != nullptr ? type_string(method->return_type)
                                               : "void";
        text += " ";
        text += method->name;
        line(text);
        ++indent_;
        print_params(method->params);
        if (method->body != nullptr) print_stmt(method->body);
        --indent_;
      }
      --indent_;
      return;
    }
    if (auto* lambda = dynamic_cast<const JavaLambdaExpr*>(expr)) {
      line("JavaLambda");
      ++indent_;
      for (const JavaLambdaExpr::LambdaParam& param : lambda->params) {
        line("LambdaParam: " + param.name +
             (param.type != nullptr ? ": " + type_string(param.type) : ""));
      }
      if (lambda->body_expr != nullptr) print_expr(lambda->body_expr);
      if (lambda->body_block != nullptr) print_stmt(lambda->body_block);
      --indent_;
      return;
    }
    line("<unknown expr>");
  }

 private:
  std::string& out_;
  int indent_ = 0;
};

}  // namespace

std::string print_ast(const AstCompilationUnit* unit) {
  std::string out;
  print_ast(unit, out);
  return out;
}

void print_ast(const AstCompilationUnit* unit, std::string& out) {
  Printer printer(out);
  printer.print_unit(unit);
}

}  // namespace tiedirect
