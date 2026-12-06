// hir_printer.cpp -- HIR text dump.
#include "hir_printer.h"

namespace tiedirect {

namespace {

std::string type_str(const Type* t) {
  return t == nullptr ? std::string("?") : t->to_string();
}

std::string at(const SourceRange& r) {
  return "@" + std::to_string(r.begin.file) + ":" +
         std::to_string(r.begin.line) + ":" +
         std::to_string(r.begin.column);
}

struct Printer {
  std::string out;
  int indent = 0;
  void line(const std::string& s) {
    out += std::string(static_cast<size_t>(indent) * 2, ' ');
    out += s;
    out += "\n";
  }
  // Render one expression / statement as a single-line string (used for
  // Seq bodies and loop heads); the shared `out` buffer is save/restored.
  std::string expr_text(const HirExpr& e) {
    std::string saved = out;
    out.clear();
    print_expr(e);
    std::string text = out;
    out = saved;
    return text;
  }
  std::string stmt_text(const HirStmt& s) {
    std::string saved = out;
    out.clear();
    print_stmt(s);
    std::string text = out;
    out = saved;
    for (char& ch : text)
      if (ch == '\n') ch = ' ';
    size_t first = text.find_first_not_of(' ');
    size_t last = text.find_last_not_of(' ');
    if (first == std::string::npos) return "";
    return text.substr(first, last - first + 1);
  }
  void print_expr(const HirExpr& e) {
    switch (e.kind) {
      case HirExpr::Kind::IntLit:
        out += std::to_string(e.int_value);
        return;
      case HirExpr::Kind::FloatLit:
        out += std::to_string(e.float_value);
        return;
      case HirExpr::Kind::BoolLit:
        out += e.bool_value ? "真" : "假";
        return;
      case HirExpr::Kind::NullLit:
        out += "空";
        return;
      case HirExpr::Kind::StringLit:
        out += "\"" + e.string_value + "\"#" +
               std::to_string(e.string_id);
        return;
      case HirExpr::Kind::ArrayCtor:
        out += "数组{";
        for (size_t i = 0; i < e.elements.size(); ++i) {
          if (i != 0) out += ", ";
          print_expr(*e.elements[i]);
        }
        out += "}";
        return;
      case HirExpr::Kind::Local:
        out += e.name;
        return;
      case HirExpr::Kind::FieldRead:
        if (e.object != nullptr) print_expr(*e.object);
        out += "." + e.name;
        return;
      case HirExpr::Kind::Call: {
        if (e.is_builtin) {
          out += "builtin " + e.builtin_name + "(";
        } else if (e.is_binding) {
          out += "binding " + e.binding_id + "(";
        } else if (e.is_super_call) {
          // super.<方法>(…)：接收者是本对象（W3 生命周期体内）。
          out += "super." + e.name + "(";
        } else {
          if (e.object != nullptr) print_expr(*e.object);
          out += "." + e.name + "(";
        }
        for (size_t i = 0; i < e.args.size(); ++i) {
          if (i != 0) out += ", ";
          print_expr(*e.args[i]);
        }
        out += ")";
        return;
      }
      case HirExpr::Kind::SyntheticNew: {
        out += "合成创建 " + e.name + "(";
        for (size_t i = 0; i < e.args.size(); ++i) {
          if (i != 0) out += ", ";
          print_expr(*e.args[i]);
        }
        out += ")";
        return;
      }
      case HirExpr::Kind::Create:
        out += "创建 ";
        out += type_str(e.target_type);
        return;
      case HirExpr::Kind::Seq: {
        out += "seq{";
        for (size_t i = 0; i < e.seq_stmts.size(); ++i) {
          if (i != 0) out += "; ";
          out += stmt_text(*e.seq_stmts[i]);
        }
        out += "} => ";
        if (e.value != nullptr) print_expr(*e.value);
        return;
      }
      case HirExpr::Kind::Cast:
        out += "(";
        if (e.object != nullptr) print_expr(*e.object);
        out += " : " + type_str(e.target_type) + ")";
        return;
      case HirExpr::Kind::Belongs:
        if (e.object != nullptr) print_expr(*e.object);
        out += " 属于 " + type_str(e.target_type);
        return;
      case HirExpr::Kind::Binary:
        out += "(";
        if (e.object != nullptr) print_expr(*e.object);
        out += " " + e.name + " ";
        if (e.rhs != nullptr) print_expr(*e.rhs);
        out += ")";
        return;
      case HirExpr::Kind::Unary:
        out += e.name;
        if (e.object != nullptr) print_expr(*e.object);
        return;
      case HirExpr::Kind::IndexRead:
        if (e.object != nullptr) print_expr(*e.object);
        out += "[";
        if (e.rhs != nullptr) print_expr(*e.rhs);
        out += "]";
        return;
      case HirExpr::Kind::Tuple:
        out += "(";
        for (size_t i = 0; i < e.elements.size(); ++i) {
          if (i != 0) out += ", ";
          print_expr(*e.elements[i]);
        }
        out += ")";
        return;
      case HirExpr::Kind::CodeRefValue:
        out += "#引用";
        return;
      case HirExpr::Kind::Await: {
        std::string saved = out;
        out.clear();
        if (e.object != nullptr) print_expr(*e.object);
        std::string text = out;
        out = saved;
        out += "等待 " + text;
        return;
      }
    }
  }

  void print_stmt(const HirStmt& s) {
    switch (s.kind) {
      case HirStmt::Kind::Block:
        line("{");
        indent += 1;
        for (const auto& sub : s.stmts) print_stmt(*sub);
        indent -= 1;
        line("}");
        return;
      case HirStmt::Kind::VarDecl: {
        std::string init_text;
        if (s.init != nullptr) {
          std::string saved = out;
          out.clear();
          print_expr(*s.init);
          init_text = out;
          out = saved;
        }
        line("变量 " + s.name +
             (s.declared_type != nullptr
                  ? ": " + type_str(s.declared_type)
                  : std::string("")) +
             (s.auto_created ? " [自动创建]" : "") +
             (s.init != nullptr ? " = " + init_text : "") + " ; " +
             at(s.range));
        return;
      }
      case HirStmt::Kind::Assign: {
        std::string buf;
        std::string saved = out;
        out.clear();
        if (s.target != nullptr) print_expr(*s.target);
        buf = out;
        out = saved;
        std::string rhs;
        saved = out;
        out.clear();
        if (s.expr != nullptr) print_expr(*s.expr);
        rhs = out;
        out = saved;
        line(buf + " = " + rhs + " ; " + at(s.range));
        return;
      }
      case HirStmt::Kind::ExprStmt: {
        std::string saved = out;
        out.clear();
        if (s.expr != nullptr) print_expr(*s.expr);
        std::string text = out;
        out = saved;
        line(text + " ; " + at(s.range));
        return;
      }
      case HirStmt::Kind::Return: {
        std::string saved = out;
        out.clear();
        if (s.expr != nullptr) print_expr(*s.expr);
        std::string text = out;
        out = saved;
        line("返回" + (s.expr != nullptr ? " " + text : "") + " ; " +
             at(s.range));
        return;
      }
      case HirStmt::Kind::If: {
        std::string saved = out;
        out.clear();
        if (s.cond != nullptr) print_expr(*s.cond);
        std::string cond = out;
        out = saved;
        line("如果 " + cond + " ; " + at(s.range));
        indent += 1;
        if (s.then_block != nullptr) print_stmt(*s.then_block);
        indent -= 1;
        for (const auto& ei : s.else_ifs) {
          saved = out;
          out.clear();
          if (ei.cond != nullptr) print_expr(*ei.cond);
          cond = out;
          out = saved;
          line("否则 条件 " + cond);
          indent += 1;
          if (ei.block != nullptr) print_stmt(*ei.block);
          indent -= 1;
        }
        if (s.else_block != nullptr) {
          line("否则");
          indent += 1;
          print_stmt(*s.else_block);
          indent -= 1;
        }
        line("结束 如果");
        return;
      }
      case HirStmt::Kind::Match: {
        std::string saved = out;
        out.clear();
        if (s.scrutinee != nullptr) print_expr(*s.scrutinee);
        std::string scr = out;
        out = saved;
        line("假如 " + scr + " ; " + at(s.range));
        indent += 1;
        for (const auto& arm : s.arms) {
          saved = out;
          out.clear();
          out += "是 ";
          for (size_t i = 0; i < arm.patterns.size(); ++i) {
            if (i != 0) out += ", ";
            print_expr(*arm.patterns[i]);
          }
          std::string pats = out;
          out = saved;
          line(pats);
          indent += 1;
          if (arm.block != nullptr) print_stmt(*arm.block);
          indent -= 1;
        }
        indent -= 1;
        line("结束 假如");
        return;
      }
      case HirStmt::Kind::Loop: {
        std::string head;
        switch (s.loop_kind) {
          case HirStmt::LoopKind::Count:
            head = "循环(" + s.loop_var + ", " +
                   (s.loop_start != nullptr ? expr_text(*s.loop_start)
                                            : std::string("?")) +
                   ".." +
                   (s.loop_end != nullptr ? expr_text(*s.loop_end)
                                          : std::string("?")) +
                   ", 步长 " +
                   (s.loop_step != nullptr ? expr_text(*s.loop_step)
                                           : std::string("?")) +
                   ")";
            break;
          case HirStmt::LoopKind::Iter:
            head = s.loop_is_key_value
                       ? "循环(映射 -> " + s.loop_key + ", " + s.loop_value +
                             ")"
                       : "循环(列表 -> " + s.loop_item + ")";
            break;
          case HirStmt::LoopKind::Cond:
            head = "循环(条件)";
            break;
        }
        line(head + " ; " + at(s.range));
        indent += 1;
        if (s.loop_body != nullptr) print_stmt(*s.loop_body);
        indent -= 1;
        line("结束 循环");
        return;
      }
      case HirStmt::Kind::Break:
        line("退出循环 ; " + at(s.range));
        return;
      case HirStmt::Kind::Continue:
        line("跳过循环 ; " + at(s.range));
        return;
      case HirStmt::Kind::Subscribe:
        line("订阅事件() ; " + at(s.range));
        return;
      case HirStmt::Kind::RegisterEvent: {
        std::string saved = out;
        out.clear();
        if (s.event_target != nullptr) print_expr(*s.event_target);
        std::string tgt = out;
        out = saved;
        line("注册事件(" + tgt + ", #" + std::to_string(s.event_number) +
             ", " + s.handler_name + ") ; " + at(s.range));
        return;
      }
      case HirStmt::Kind::TriggerEvent: {
        std::string saved = out;
        out.clear();
        out += "触发事件(" + s.event_name;
        for (const auto& a : s.event_args) {
          out += ", ";
          print_expr(*a);
        }
        out += ")";
        std::string text = out;
        out = saved;
        line(text + " ; " + at(s.range));
        return;
      }
      case HirStmt::Kind::CodeCall: {
        std::string text = "code ";
        if (s.code_call != nullptr) {
          text += s.code_call->receiver_text + "." +
                  s.code_call->method_name + "(";
          for (size_t i = 0; i < s.code_call->args.size(); ++i) {
            if (i != 0) text += ", ";
            std::string saved = out;
            out.clear();
            print_expr(*s.code_call->args[i]);
            text += out;
            out = saved;
          }
          text += ")";
          if (!s.code_call->binding_id.empty())
            text += " [" + s.code_call->binding_id + "]";
          if (!s.code_call->assign_target.empty())
            text = s.code_call->assign_target + " = " + text;
        }
        line(text + " ; " + at(s.range));
        return;
      }
      case HirStmt::Kind::CodeMethodCall: {
        std::string text = "code ";
        if (s.code_method_call != nullptr) {
          text += s.code_method_call->holder_name + "." +
                  s.code_method_call->method_name + "(";
          for (size_t i = 0; i < s.code_method_call->args.size(); ++i) {
            if (i != 0) text += ", ";
            std::string saved = out;
            out.clear();
            print_expr(*s.code_method_call->args[i]);
            text += out;
            out = saved;
          }
          text += ")";
        }
        line(text + " ; " + at(s.range));
        return;
      }
      case HirStmt::Kind::StoreField: {
        std::string saved = out;
        out.clear();
        if (s.target != nullptr) print_expr(*s.target);
        std::string tgt = out;
        out.clear();
        if (s.expr != nullptr) print_expr(*s.expr);
        std::string val = out;
        out = saved;
        line(tgt + "." + s.name + " = " + val + " ; " + at(s.range));
        return;
      }
      case HirStmt::Kind::StoreElem: {
        std::string saved = out;
        out.clear();
        if (s.target != nullptr) print_expr(*s.target);
        std::string tgt = out;
        out.clear();
        if (s.index != nullptr) print_expr(*s.index);
        std::string idx = out;
        out.clear();
        if (s.expr != nullptr) print_expr(*s.expr);
        std::string val = out;
        out = saved;
        line(tgt + "[" + idx + "] = " + val + " ; " + at(s.range));
        return;
      }
      case HirStmt::Kind::CallStmt: {
        std::string saved = out;
        out.clear();
        if (s.expr != nullptr) print_expr(*s.expr);
        std::string text = out;
        out = saved;
        line(text + " ; " + at(s.range));
        return;
      }
      case HirStmt::Kind::Try: {
        line("try ; " + at(s.range));
        if (s.try_block != nullptr) print_stmt(*s.try_block);
        for (const auto& c : s.catches) {
          std::string types;
          for (size_t i = 0; i < c.type_descs.size(); ++i) {
            if (i != 0) types += " | ";
            types += c.type_descs[i];
          }
          line("catch (" + types + " " + c.var_name + ")");
          if (c.block != nullptr) print_stmt(*c.block);
        }
        if (s.finally_block != nullptr) {
          line("finally");
          print_stmt(*s.finally_block);
        }
        return;
      }
      case HirStmt::Kind::Throw: {
        std::string saved = out;
        out.clear();
        if (s.expr != nullptr) print_expr(*s.expr);
        std::string text = out;
        out = saved;
        line("throw " + text + " ; " + at(s.range));
        return;
      }
      case HirStmt::Kind::FailTask: {
        std::string saved = out;
        out.clear();
        if (s.expr != nullptr) print_expr(*s.expr);
        std::string code = out;
        out.clear();
        if (s.fail_message != nullptr) print_expr(*s.fail_message);
        std::string msg = out;
        out = saved;
        line("失败(" + code + ", " + msg + ") ; " + at(s.range));
        return;
      }
    }
  }
};

}  // namespace

std::string print_hir(const HirModule& module) {
  Printer p;
  p.line("; module " + module.module_name);
  for (size_t i = 0; i < module.files.size(); ++i)
    p.line("; file " + std::to_string(i) + " = " + module.files[i]);
  for (size_t i = 0; i < module.string_table.size(); ++i)
    p.line("; string " + std::to_string(i) + " = \"" +
           module.string_table[i] + "\"");
  for (const auto& cls : module.classes) {
    p.line("class " + cls->qualified_name +
           (cls->base_name.empty() ? "" : " : " + cls->base_name) + " {");
    p.indent += 1;
    for (const HirField& f : cls->fields) {
      p.line("field " + f.name + ": " + type_str(f.type) +
             (f.is_static ? " [静态]" : ""));
    }
    for (const HirEvent& e : cls->events) {
      p.line("event " + e.name + " #" + std::to_string(e.number) + " " +
             e.signature.to_string());
    }
    if (cls->init_function != nullptr) {
      p.line("func " + cls->init_function->qualified_name + "() -> 空 ; " +
             at(cls->init_function->range));
      p.indent += 1;
      for (const auto& st : cls->init_function->body) p.print_stmt(*st);
      p.indent -= 1;
    }
    for (const auto& fn : cls->methods) {
      std::string sig = "func " + fn->qualified_name + "(";
      for (size_t i = 0; i < fn->param_names.size(); ++i) {
        if (i != 0) sig += ", ";
        sig += fn->param_names[i];
        if (i < fn->signature.params.size() &&
            fn->signature.params[i].type != nullptr) {
          sig += ": ";
          sig += type_str(fn->signature.params[i].type);
        }
      }
      sig += ") -> ";
      sig += type_str(fn->signature.return_type);
      if (fn->is_event_handler) sig += " [事件处理]";
      if (fn->is_lifecycle_override) sig += " [生命周期覆写]";
      if (fn->is_js_interface) sig += " [JS 接口]";
      if (fn->is_static) sig += " [静态]";
      sig += " ; " + at(fn->range);
      p.line(sig);
      p.indent += 1;
      for (const auto& st : fn->body) p.print_stmt(*st);
      p.indent -= 1;
    }
    p.indent -= 1;
    p.line("}");
  }
  // 合成内部类（第 3 段 W3：匿名类/lambda 降法产物）。
  for (const auto& sc_ptr : module.synthetic_classes) {
    const HirSyntheticClass& sc = *sc_ptr;
    std::string header = "synthetic class " + sc.name;
    if (!sc.super_name.empty()) header += " : " + sc.super_name;
    for (const auto& iface : sc.interfaces) header += " implements " + iface;
    p.line(header + " {");
    p.indent += 1;
    for (const HirSyntheticClass::CapturedField& f : sc.captured_fields) {
      p.line("field " + f.name + ": " + type_str(f.type) + " [final]");
    }
    for (const auto& fn : sc.methods) {
      std::string sig = "func " + fn->qualified_name + "(";
      for (size_t i = 0; i < fn->param_names.size(); ++i) {
        if (i != 0) sig += ", ";
        sig += fn->param_names[i];
        if (i < fn->signature.params.size() &&
            fn->signature.params[i].type != nullptr) {
          sig += ": ";
          sig += type_str(fn->signature.params[i].type);
        }
      }
      sig += ") -> ";
      sig += type_str(fn->signature.return_type);
      sig += " ; " + at(fn->range);
      p.line(sig);
      p.indent += 1;
      for (const auto& st : fn->body) p.print_stmt(*st);
      p.indent -= 1;
    }
    p.indent -= 1;
    p.line("}");
  }
  // @code 合成方法持有类（第 3 段 W4）：每持有类一个 "code holder" 节，
  // 方法为 static 的 $code$<N>。
  for (const auto& holder_ptr : module.code_holders) {
    const HirCodeHolder& holder = *holder_ptr;
    p.line("code holder " + holder.name + " {");
    p.indent += 1;
    for (const auto& fn : holder.methods) {
      std::string sig = "func " + fn->qualified_name + "(";
      for (size_t i = 0; i < fn->param_names.size(); ++i) {
        if (i != 0) sig += ", ";
        sig += fn->param_names[i];
        if (i < fn->signature.params.size() &&
            fn->signature.params[i].type != nullptr) {
          sig += ": ";
          sig += type_str(fn->signature.params[i].type);
        }
      }
      sig += ") -> ";
      sig += type_str(fn->signature.return_type);
      if (fn->is_static) sig += " [静态]";
      sig += " ; " + at(fn->range);
      p.line(sig);
      p.indent += 1;
      for (const auto& st : fn->body) p.print_stmt(*st);
      p.indent -= 1;
    }
    p.indent -= 1;
    p.line("}");
  }
  return p.out;
}

}  // namespace tiedirect
