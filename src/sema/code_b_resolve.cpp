// code_b_resolve.cpp -- @code scheme B '#' reference resolution.
#include "code_b_resolve.h"

#include <algorithm>
#include <cctype>

#include "ast_util.h"

namespace {
// JVM binary name ("android/app/Activity") -> dotted qualified name.
std::string dotted_name(const std::string& binary_name) {
  std::string out = binary_name;
  std::replace(out.begin(), out.end(), '/', '.');
  return out;
}
}  // namespace

namespace tiedirect {

// Map a JVM method descriptor's return part to a TieDirect type.
// "V"->void, "I"->i32, "J"->i64, "Z"->bool, "F"->f32, "D"->f64,
// "Ljava/lang/String;"->text, "L<binary>;"->class (object when unknown),
// "[..."->array. Anything unparsable -> object.
static const Type* descriptor_return_type(const std::string& descriptor,
                                          TypeInterner& interner) {
  size_t close = descriptor.rfind(')');
  if (close == std::string::npos || close + 1 >= descriptor.size())
    return interner.object_type();
  std::string ret = descriptor.substr(close + 1);
  if (ret == "V") return interner.void_type();
  if (ret == "I") return interner.int32_type();
  if (ret == "J") return interner.int64_type();
  if (ret == "Z") return interner.bool_type();
  if (ret == "F") return interner.float32_type();
  if (ret == "D") return interner.float64_type();
  if (ret == "B") return interner.uint8_type();
  if (ret == "Ljava/lang/String;") return interner.text_type();
  if (ret.size() >= 2 && ret.front() == 'L' && ret.back() == ';')
    // B2-3: a class named by a Java method descriptor is a real DEX
    // class (the descriptor came from a Java signature).
    return interner.class_type(ret.substr(1, ret.size() - 2), true);
  if (!ret.empty() && ret.front() == '[')
    return interner.array_of(interner.object_type());
  return interner.object_type();
}

namespace {
// Does `text` contain `word` as a whole word (ASCII word boundaries)?
bool contains_word(const std::string& text, const std::string& word) {
  size_t pos = 0;
  while ((pos = text.find(word, pos)) != std::string::npos) {
    bool left_ok = pos == 0 ||
                   !(std::isalnum(static_cast<unsigned char>(text[pos - 1])) ||
                     text[pos - 1] == '_');
    size_t end = pos + word.size();
    bool right_ok =
        end >= text.size() ||
        !(std::isalnum(static_cast<unsigned char>(text[end])) ||
          text[end] == '_');
    if (left_ok && right_ok) return true;
    pos = end;
  }
  return false;
}
}  // namespace

bool CodeBResolver::fragment_is_subset(const std::string& text,
                                       SourceRange range,
                                       const std::string& file_path) {
  // Beyond-subset shapes (design §3.8 rules) -> TD-F-504, whole block.
  static const char* kForbiddenWords[] = {
      "if", "else", "for", "while", "switch", "try", "catch", "finally",
      "throw", "new", "class", "void", "int", "long", "float", "double",
      "boolean", "String", "return", "lambda", "->"};
  for (const char* w : kForbiddenWords) {
    // `return` is allowed ONLY as the statement form itself (CodeForm::
    // ReturnCall); the fragment text of a return-form statement starts
    // with "return", which the caller strips before this check. Here any
    // occurrence is beyond-subset.
    if (contains_word(text, w)) {
      diags_.error("TD-F-504",
                   "暂不支持：@code 的该 Java 形态不在方案 A 子集内，"
                   "第 3 阶段仍不支持该形态，请改用绑定声明 + 结绳代码"
                   "（出现“" +
                       std::string(w) + "”）",
                   range, file_path);
      return false;
    }
  }
  // Unbalanced braces: a fragment spanning Tiecode statements (stage-0
  // found 49 such places) is rejected, never heuristically paired.
  int depth = 0;
  for (char c : text) {
    if (c == '{') ++depth;
    if (c == '}') --depth;
    if (depth < 0) break;
  }
  if (depth != 0) {
    diags_.error("TD-F-504",
                 "暂不支持：@code 块花括号不平衡，"
                 "第 3 阶段仍不支持该形态，请改用绑定声明 + 结绳代码",
                 range, file_path);
    return false;
  }
  return true;
}

bool CodeBResolver::resolve(CodeStmt& stmt, const CodeBContext& ctx) {
  if (stmt.has_marker) {
    diags_.error("TD-F-403",
                 "暂不支持：@code 标记（第 3 阶段随方案 A 再议）",
                 stmt.range, ctx.file_path);
    return false;
  }
  // A ReturnCall fragment starts with the `return` keyword; strip it
  // before the subset check (the check itself forbids `return` anywhere
  // else -- a bare `return` inside a call fragment is beyond-subset).
  std::string check_text = stmt.fragment.text;
  if (stmt.form == CodeForm::ReturnCall) {
    size_t pos = check_text.find_first_not_of(" \t");
    if (pos != std::string::npos &&
        check_text.compare(pos, 6, "return") == 0)
      check_text = check_text.substr(pos + 6);
  }
  if (!fragment_is_subset(check_text, stmt.range, ctx.file_path))
    return false;
  bool ok = true;
  for (CodeRef& ref : stmt.fragment.refs) {
    if (!resolve_ref(ref, ctx)) ok = false;
  }
  return ok;
}

bool CodeBResolver::resolve_ref(CodeRef& ref, const CodeBContext& ctx) {
  switch (ref.kind) {
    case CodeRefKind::This: return resolve_this(ref, ctx);
    case CodeRefKind::Name: return resolve_name(ref, ctx);
    case CodeRefKind::Class:
    case CodeRefKind::NativeClass: return resolve_class(ref, ctx);
    case CodeRefKind::Member: return resolve_member(ref, ctx);
    case CodeRefKind::Expr: return resolve_expr(ref, ctx);
    case CodeRefKind::Get:
    case CodeRefKind::Set: return resolve_get_set(ref, ctx);
    case CodeRefKind::Sys: return resolve_sys(ref, ctx);
    case CodeRefKind::Error: return resolve_error(ref, ctx);
  }
  return false;
}

bool CodeBResolver::resolve_this(CodeRef& ref, const CodeBContext& ctx) {
  if (ctx.in_static_method) {
    diags_.error("TD-F-402", "静态方法无 #this", ref.range, ctx.file_path);
    return false;
  }
  if (ctx.current_class == nullptr) {
    diags_.error("TD-F-402", "#this 只能出现在类方法内", ref.range,
                 ctx.file_path);
    return false;
  }
  set_code_ref_symbol(ref, ctx.current_class);
  set_code_ref_type(ref,
                    interner_.class_type(ctx.current_class->qualified_name));
  return true;
}

bool CodeBResolver::resolve_name(CodeRef& ref, const CodeBContext& ctx) {
  // A 形态（第 3 段 W4）：Java 遮挡规则——词法作用域优先于成员。
  // #名称 可解析到包围方法的局部变量/参数（合成方法的参数来源）。
  // B 形态沿用成员优先的既有顺序（scope 为空）。
  if (ctx.java_context && ctx.scope != nullptr) {
    if (const Symbol* local = ctx.scope->find_local(ref.text)) {
      // 生命周期体内（W4，TD-F-511）：包围方法的局部变量/参数无
      // 槽位，不可引用（只许自身参数/局部变量与字段 #引用）。匿名
      // 类/lambda 体内引用走捕获，不触发。
      if (ctx.lifecycle_scope != nullptr && !ctx.in_anon_body) {
        const Scope* def = ctx.scope->find_local_scope(ref.text);
        if (def != nullptr && !def->within(ctx.lifecycle_scope)) {
          diags_.error("TD-F-511",
                       "生命周期方法体内不得引用包围方法的局部变量或"
                       "参数“" +
                           ref.text + "”（只许用字段 #引用与自身参数）",
                       ref.range, ctx.file_path);
          return false;
        }
      }
      set_code_ref_symbol(ref, local);
      set_code_ref_type(ref, local->type);
      return true;
    }
  }
  // Name resolution order (§2.7.2): lexical scope is not available here
  // (the @code text has no scope of its own); resolve against the
  // enclosing class members first, then the file/package/import steps via
  // the symbol table's class registries.
  if (ctx.current_class != nullptr) {
    std::vector<const Symbol*> members =
        table_.lookup_member(ctx.current_class, ref.text);
    if (!members.empty()) {
      set_code_ref_symbol(ref, members[0]);
      set_code_ref_type(ref, members[0]->type);
      return true;
    }
  }
  if (const Symbol* cls = table_.lookup_class(ref.text)) {
    set_code_ref_symbol(ref, cls);
    set_code_ref_type(ref, cls->type);
    return true;
  }
  std::vector<const Symbol*> by_short =
      table_.lookup_class_by_short_name(ref.text);
  if (by_short.size() == 1) {
    set_code_ref_symbol(ref, by_short[0]);
    set_code_ref_type(ref, by_short[0]->type);
    return true;
  }
  if (by_short.size() > 1) {
    diags_.error("TD-F-301",
                 "名字“" + ref.text + "”歧义（候选：" +
                     by_short[0]->qualified_name + "、" +
                     by_short[1]->qualified_name + "）",
                 ref.range, ctx.file_path);
    return false;
  }
  diags_.error("TD-F-301", "未找到符号“" + ref.text + "”", ref.range,
               ctx.file_path);
  return false;
}

bool CodeBResolver::resolve_class(CodeRef& ref, const CodeBContext& ctx) {
  const ClassRecord* rec = bindings_.find_class(ref.text);
  if (rec == nullptr) {
    diags_.error("TD-F-402",
                 "类型“" + ref.text + "”未在绑定表登记", ref.range,
                 ctx.file_path);
    return false;
  }
  ref.binding_id = bindings_.binding_id(*rec, ref.text);
  // B2-3: a class resolved through the binding table is a @指代类
  // binding class — a real Java class with a DEX class_def.
  set_code_ref_type(ref, interner_.class_type(dotted_name(rec->binary_name),
                                              true));
  return true;
}

bool CodeBResolver::resolve_member(CodeRef& ref, const CodeBContext& ctx) {
  // #mem<expr>: exactly one level of nesting. The text is "Class.member"
  // or "receiver.member"; a second '<' inside means nesting >= 2.
  if (ref.mem_nesting >= 2) {
    diags_.error("TD-F-402", "#mem 只允许一层嵌套", ref.range, ctx.file_path);
    return false;
  }
  size_t dot = ref.text.rfind('.');
  if (dot == std::string::npos) {
    diags_.error("TD-F-402",
                 "#mem<...> 内须写“类.成员”形态", ref.range, ctx.file_path);
    return false;
  }
  std::string class_part = ref.text.substr(0, dot);
  std::string member_part = ref.text.substr(dot + 1);
  // Binding side first (Java member), then the Tiecode class table.
  if (const ClassRecord* rec = bindings_.find_class(class_part)) {
    if (const MethodInfo* m = bindings_.find_method(*rec, member_part)) {
      ref.binding_id = bindings_.binding_id(*rec, member_part);
      set_code_ref_type(ref, descriptor_return_type(m->descriptor, interner_));
      return true;
    }
    if (const FieldInfo* f = bindings_.find_field(*rec, member_part)) {
      ref.binding_id = bindings_.binding_id(*rec, member_part);
      set_code_ref_type(ref,
                        descriptor_return_type("()" + f->descriptor, interner_));
      return true;
    }
    diags_.error("TD-F-402",
                 "绑定类“" + class_part + "”上未找到成员“" + member_part +
                     "”",
                 ref.range, ctx.file_path);
    return false;
  }
  if (const Symbol* cls = table_.lookup_class(class_part)) {
    std::vector<const Symbol*> members =
        table_.lookup_member(cls, member_part);
    if (!members.empty()) {
      set_code_ref_symbol(ref, members[0]);
      set_code_ref_type(ref, members[0]->type);
      return true;
    }
    diags_.error("TD-F-402",
                 "类“" + class_part + "”上未找到成员“" + member_part + "”",
                 ref.range, ctx.file_path);
    return false;
  }
  diags_.error("TD-F-402",
               "#mem<...> 的类“" + class_part +
                   "”既不在绑定表也不在符号表",
               ref.range, ctx.file_path);
  return false;
}

bool CodeBResolver::resolve_expr(CodeRef& ref, const CodeBContext& ctx) {
  // #expr<...>: complex expressions must be parenthesised (TD-F-402,
  // not a warning). Heuristic: an expression containing a binary
  // operator outside its first '(' ... ')' pair, or a call, needs parens.
  std::string t = ref.text;
  auto trim = [](const std::string& s) {
    size_t a = s.find_first_not_of(" \t");
    size_t b = s.find_last_not_of(" \t");
    return a == std::string::npos ? std::string("") : s.substr(a, b - a + 1);
  };
  t = trim(t);
  bool parenthesised = t.size() >= 2 && t.front() == '(' && t.back() == ')';
  bool complex = t.find(" + ") != std::string::npos ||
                 t.find(" - ") != std::string::npos ||
                 t.find(" * ") != std::string::npos ||
                 t.find(" / ") != std::string::npos ||
                 t.find("==") != std::string::npos ||
                 t.find('(') != std::string::npos;
  if (complex && !parenthesised) {
    diags_.error("TD-F-402",
                 "#expr<...> 的复杂表达式须用括号包起来", ref.range,
                 ctx.file_path);
    return false;
  }
  // The expression itself is resolved as an ordinary Tiecode name when
  // it is a bare identifier; anything else is kept as an opaque typed
  // expression node (its type is checked by the caller from context).
  if (!complex) {
    CodeRef inner = ref;
    inner.kind = CodeRefKind::Name;
    if (!resolve_name(inner, ctx)) return false;
    set_code_ref_symbol(ref, code_ref_symbol(inner));
    set_code_ref_type(ref, code_ref_type(inner));
    return true;
  }
  set_code_ref_type(ref, interner_.object_type());
  return true;
}

bool CodeBResolver::resolve_get_set(CodeRef& ref, const CodeBContext& ctx) {
  // #get<prop> / #set<prop>: angle brackets hold only a property name or
  // a field access. Resolve to the property read/write method symbol.
  std::string prop = ref.text;
  size_t dot = prop.rfind('.');
  std::string class_part;
  if (dot != std::string::npos) {
    class_part = prop.substr(0, dot);
    prop = prop.substr(dot + 1);
  }
  const Symbol* cls = nullptr;
  if (!class_part.empty()) {
    cls = table_.lookup_class(class_part);
    if (cls == nullptr) {
      diags_.error("TD-F-402",
                   "#get/#set 的类“" + class_part + "”未找到", ref.range,
                   ctx.file_path);
      return false;
    }
  } else {
    cls = ctx.current_class;
  }
  if (cls == nullptr) {
    diags_.error("TD-F-402", "#get/#set 只能出现在类方法内", ref.range,
                 ctx.file_path);
    return false;
  }
  std::string accessor = (ref.kind == CodeRefKind::Get ? "取" : "置") + prop;
  std::vector<const Symbol*> cands = table_.lookup_member(cls, accessor);
  if (cands.empty()) cands = table_.lookup_member(cls, prop);
  if (cands.empty()) {
    diags_.error("TD-F-402",
                 "无同名属性" +
                     std::string(ref.kind == CodeRefKind::Get ? "读" : "写") +
                     "“" + prop + "”",
                 ref.range, ctx.file_path);
    return false;
  }
  set_code_ref_symbol(ref, cands[0]);
  set_code_ref_type(ref, ref.kind == CodeRefKind::Get
                             ? cands[0]->signature.return_type
                             : (cands[0]->signature.params.empty()
                                    ? interner_.void_type()
                                    : cands[0]->signature.params[0].type));
  return true;
}

bool CodeBResolver::resolve_sys(CodeRef& ref, const CodeBContext& ctx) {
  const std::string& key = ref.text;
  if (key == "line") {
    ref.const_value = std::to_string(ref.range.begin.line);
    set_code_ref_type(ref, interner_.int32_type());
    return true;
  }
  if (key == "source") {
    ref.const_value = ctx.source_path;
    set_code_ref_type(ref, interner_.text_type());
    return true;
  }
  if (key == "main_pkg") {
    if (ctx.main_package.empty()) {
      diags_.error("TD-F-402",
                   "#sys<main_pkg> 要求工程已声明主包名", ref.range,
                   ctx.file_path);
      return false;
    }
    ref.const_value = ctx.main_package;
    set_code_ref_type(ref, interner_.text_type());
    return true;
  }
  if (key == "time") {
    ref.const_value = ctx.compile_time;
    set_code_ref_type(ref, interner_.text_type());
    return true;
  }
  diags_.error("TD-F-402", "未知的 #sys<" + key + ">", ref.range,
               ctx.file_path);
  return false;
}

bool CodeBResolver::resolve_error(CodeRef& ref, const CodeBContext& ctx) {
  // #错误 only makes sense inside a catch block: there is no caught
  // exception (and no error code) anywhere else.
  if (ctx.catch_exception_binary.empty()) {
    diags_.error("TD-F-402", "#错误 只许在 catch 块内使用", ref.range,
                 ctx.file_path);
    return false;
  }
  if (ref.text == "码") {
    // Multi-catch `A | B e`: each type may map to a different code, so
    // #错误<码> cannot fold to one constant (TD-F-402).
    if (ctx.catch_is_multi) {
      diags_.error("TD-F-402",
                   "#错误<码> 在多类型 catch 中无法静态确定（各异常类型"
                   "的错误码可能不同）",
                   ref.range, ctx.file_path);
      return false;
    }
    // The mapped code for the caught exception type (generic 1 when
    // unmapped, BindingTable::kGenericExceptionErrorCode). Folded to a
    // constant: the catch type is statically known.
    int32_t code =
        bindings_.exception_error_code(ctx.catch_exception_binary);
    ref.const_value = std::to_string(code);
    set_code_ref_type(ref, interner_.int32_type());
    return true;
  }
  // ref.text == "信息": the caught exception's message, read at runtime
  // via java/lang/Throwable.getMessage().
  const ClassRecord* throwable =
      bindings_.find_class("java/lang/Throwable");
  if (throwable == nullptr) {
    diags_.error("TD-F-402",
                 "#错误<信息> 需要绑定表里的 java/lang/Throwable（绑定表"
                 "未加载该类）",
                 ref.range, ctx.file_path);
    return false;
  }
  const MethodInfo* get_message = bindings_.find_method(
      *throwable, "getMessage", "()Ljava/lang/String;");
  if (get_message == nullptr) {
    diags_.error("TD-F-402",
                 "#错误<信息> 需要绑定表里的 "
                 "java/lang/Throwable.getMessage()（绑定表无此方法）",
                 ref.range, ctx.file_path);
    return false;
  }
  ref.binding_id = bindings_.binding_id(*throwable, "getMessage");
  set_code_ref_type(ref, interner_.text_type());
  return true;
}

}  // namespace tiedirect
