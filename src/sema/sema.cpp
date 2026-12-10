// sema.cpp -- Semantic analysis: Enter (registration) + Attribute
// (annotation / checking), in place on the same AST.
#include "sema.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <utility>

#include "ast_util.h"
#include "binding/resource_pool.h"
#include "common/coro_diag_codes.h"
#include "common/lifecycle_table.h"

namespace tiedirect {

namespace {
// Chinese keywords that may not be used as identifiers (design §2.1/§2.2).
bool is_reserved_word(const std::string& name) {
  static const char* kWords[] = {
      "类", "方法", "变量", "常量", "如果", "否则", "假如", "循环",
      "返回", "创建", "结束", "包名", "导入", "定义事件", "事件",
      "订阅事件", "属性读", "属性写", "退出循环", "跳过循环", "本对象",
      "父对象", "真", "假", "空", "属于", "等待", "继承", "为", "属性",
      "则", "是", "代码", "接口"};
  for (const char* w : kWords)
    if (name == w) return true;
  return false;
}
// Strip one pair of surrounding double quotes.
std::string unquote(const std::string& s) {
  if (s.size() >= 2 && s.front() == '"' && s.back() == '"')
    return s.substr(1, s.size() - 2);
  return s;
}
// Dots to JVM binary-name slashes (D-INT-100: `@指代类` 用 `.` 分隔，
// 内部仍转 `/` 形态供 DEX/类查找用）。
std::string dots_to_slashes(const std::string& s) {
  std::string out = s;
  for (char& c : out)
    if (c == '.') c = '/';
  return out;
}
std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r");
  return s.substr(a, b - a + 1);
}
// Does a statement tree contain a `返回` anywhere (weak check: any
// branch counts; design §2.7.2 missing-return check)?
// 第 4 阶段 C2：失败 与 返回 同为终结形态（设计稿 §4.5）——
// 异步方法的缺返回检查（TD-F-519）把二者都算作终结。
bool stmt_has_return_or_fail(const AstStmt& s) {
  if (dynamic_cast<const ReturnStmt*>(&s) != nullptr) return true;
  if (dynamic_cast<const FailStmt*>(&s) != nullptr) return true;
  if (const auto* b = dynamic_cast<const BlockStmt*>(&s)) {
    for (const AstStmt* sub : b->stmts)
      if (sub != nullptr && stmt_has_return_or_fail(*sub)) return true;
    return false;
  }
  if (const auto* i = dynamic_cast<const IfStmt*>(&s)) {
    if (i->then_block != nullptr && stmt_has_return_or_fail(*i->then_block))
      return true;
    for (const auto& ei : i->else_ifs)
      if (ei.block != nullptr && stmt_has_return_or_fail(*ei.block))
        return true;
    if (i->else_block != nullptr && stmt_has_return_or_fail(*i->else_block))
      return true;
    return false;
  }
  if (const auto* l = dynamic_cast<const LoopStmt*>(&s)) {
    return l->body != nullptr && stmt_has_return_or_fail(*l->body);
  }
  if (const auto* m = dynamic_cast<const MatchStmt*>(&s)) {
    for (const auto& arm : m->arms)
      if (arm.block != nullptr && stmt_has_return_or_fail(*arm.block))
        return true;
    return m->else_block != nullptr && stmt_has_return_or_fail(*m->else_block);
  }
  return false;
}

// 常量整数表达式求值（只覆盖字面量形态：`42`、`-42`、`+42`；
// 变量/二元表达式等非常量形态返回 false，调用方不按常量处理）。
// 供 失败 的错误码 < 0 检查（TD-F-520）用。
bool const_int_value(const AstExpr* e, int64_t& out) {
  if (const auto* lit = dynamic_cast<const IntLiteral*>(e)) {
    out = lit->value;
    return true;
  }
  if (const auto* un = dynamic_cast<const UnaryExpr*>(e)) {
    if ((un->op == "-" || un->op == "+") && un->operand != nullptr) {
      int64_t v = 0;
      if (!const_int_value(un->operand, v)) return false;
      out = un->op == "-" ? -v : v;
      return true;
    }
  }
  return false;
}
bool stmt_has_return(const AstStmt& s) {
  if (dynamic_cast<const ReturnStmt*>(&s) != nullptr) return true;
  if (const auto* b = dynamic_cast<const BlockStmt*>(&s)) {
    for (const AstStmt* sub : b->stmts)
      if (sub != nullptr && stmt_has_return(*sub)) return true;
    return false;
  }
  if (const auto* i = dynamic_cast<const IfStmt*>(&s)) {
    if (i->then_block != nullptr && stmt_has_return(*i->then_block))
      return true;
    for (const auto& ei : i->else_ifs)
      if (ei.block != nullptr && stmt_has_return(*ei.block)) return true;
    if (i->else_block != nullptr && stmt_has_return(*i->else_block))
      return true;
    return false;
  }
  if (const auto* l = dynamic_cast<const LoopStmt*>(&s)) {
    return l->body != nullptr && stmt_has_return(*l->body);
  }
  if (const auto* m = dynamic_cast<const MatchStmt*>(&s)) {
    for (const auto& arm : m->arms)
      if (arm.block != nullptr && stmt_has_return(*arm.block)) return true;
    return m->else_block != nullptr && stmt_has_return(*m->else_block);
  }
  return false;
}
// Does a statement tree contain an explicit `订阅事件()` statement?
bool stmt_has_subscribe(const AstStmt& s) {
  if (dynamic_cast<const SubscribeEventStmt*>(&s) != nullptr) return true;
  if (const auto* b = dynamic_cast<const BlockStmt*>(&s)) {
    for (const AstStmt* sub : b->stmts)
      if (sub != nullptr && stmt_has_subscribe(*sub)) return true;
    return false;
  }
  if (const auto* i = dynamic_cast<const IfStmt*>(&s)) {
    if (i->then_block != nullptr && stmt_has_subscribe(*i->then_block))
      return true;
    for (const auto& ei : i->else_ifs)
      if (ei.block != nullptr && stmt_has_subscribe(*ei.block)) return true;
    return i->else_block != nullptr && stmt_has_subscribe(*i->else_block);
  }
  if (const auto* l = dynamic_cast<const LoopStmt*>(&s)) {
    return l->body != nullptr && stmt_has_subscribe(*l->body);
  }
  if (const auto* m = dynamic_cast<const MatchStmt*>(&s)) {
    for (const auto& arm : m->arms)
      if (arm.block != nullptr && stmt_has_subscribe(*arm.block))
        return true;
    return m->else_block != nullptr && stmt_has_subscribe(*m->else_block);
  }
  return false;
}
}  // namespace

// @code Java 匿名类/lambda 捕获跟踪器（第 3 段 W3；声明见 sema.h）。
// 方法体/生命周期体检查时由调用方在栈上创建，挂在 Ctx::java_captures
// 上；方法体检查结束时 java_capture_finish() 评 effectively-final。
struct JavaCaptureTracker {
  struct IdentCapture {
    std::string name;
    const Type* type = nullptr;
    SourceRange range;  // 首次引用位置
    uint64_t seq = 0;   // 引用顺序号（写回时与 #引用点按源序合并）
  };
  struct RefCapture {
    CodeRefKind kind = CodeRefKind::Name;
    std::string text;
    const Type* type = nullptr;
    SourceRange range;  // 首次引用位置
    uint64_t seq = 0;
    const CodeRef* ref = nullptr;
  };
  struct AnonEntry {
    AstNode* node = nullptr;  // JavaNewExpr 或 JavaLambdaExpr（非 const：
    // 体检查结束时写回捕获）
    SourceRange range;
    // 该匿名体绑参数的作用域（仅体检查期间有效；pop 时置空）。
    const Scope* body_scope = nullptr;
    std::vector<IdentCapture> captured_idents;  // 首次引用顺序
    std::vector<RefCapture> captured_refs;      // 首次引用顺序
    // 体内给捕获变量赋值的点（名 -> 首次赋值位置）。
    std::vector<std::pair<std::string, SourceRange>> assigned_inside;
  };
  std::vector<AnonEntry> anons;
  std::vector<AstNode*> stack;  // 正在检查的匿名节点（最内层在尾）
  // @code 局部变量在包围方法体内的全部赋值点：名 -> (位置，所在匿名
  // 节点或空 = 匿名体外）。声明自身的初始化器不是赋值，不记。
  std::map<std::string, std::vector<std::pair<SourceRange, AstNode*>>>
      assignments;
  uint64_t next_seq = 1;
};

void Sema::set_debug_build(bool debug_build) {
  debug_build_ = debug_build;
  defines_["调试版"] = debug_build;
  defines_["正式版"] = !debug_build;
}

namespace {
// 该语句是否为 @code Java 子集的语句（第 3 段 W4：@code 块判定用）。
// CodeStmt（B 形态）不是 Java 语句，不进合成方法。
bool is_java_stmt(const AstStmt& s) {
  return dynamic_cast<const JavaTryStmt*>(&s) != nullptr ||
         dynamic_cast<const JavaThrowStmt*>(&s) != nullptr ||
         dynamic_cast<const JavaVarDecl*>(&s) != nullptr ||
         dynamic_cast<const JavaExprStmt*>(&s) != nullptr ||
         dynamic_cast<const JavaReturnStmt*>(&s) != nullptr ||
         dynamic_cast<const JavaIfStmt*>(&s) != nullptr ||
         dynamic_cast<const JavaForStmt*>(&s) != nullptr ||
         dynamic_cast<const JavaWhileStmt*>(&s) != nullptr ||
         dynamic_cast<const JavaDoWhileStmt*>(&s) != nullptr ||
         dynamic_cast<const JavaBreakStmt*>(&s) != nullptr ||
         dynamic_cast<const JavaContinueStmt*>(&s) != nullptr ||
         dynamic_cast<const JavaLifecycleMethod*>(&s) != nullptr;
}
}  // namespace

void Sema::finish_java_synth_returns(JavaSynthReturns& col,
                                     const std::string& file_path) {
  // 多 return 分支类型须一致（TD-F-515）：取首个非 null 类型为基准，
  // 后续不同类型即报错（位置取该 return）。`return;` 记 void，参与
  // 比较；`return null;` 不记，不约束类型。
  const Type* base = nullptr;
  for (const auto& [t, r] : col.returns) {
    if (base == nullptr) {
      base = t;
      continue;
    }
    if (t == base || t->to_string() == base->to_string()) continue;
    diags_.error("TD-F-515",
                 "@code 块多 return 分支类型不一致（“" + base->to_string() +
                     "”与“" + t->to_string() + "”）",
                 r, file_path);
    return;
  }
}

Sema::SynthReturnsGuard::SynthReturnsGuard(Sema& s, Ctx& c)
    : sema(&s), ctx(&c) {
  if (c.java_synth_returns == nullptr && !c.in_lifecycle_body &&
      c.java_anon_depth == 0) {
    saved = c.java_synth_returns;
    owned = std::make_unique<JavaSynthReturns>();
    c.java_synth_returns = owned.get();
  }
}

Sema::SynthReturnsGuard::~SynthReturnsGuard() {
  if (owned != nullptr) {
    ctx->java_synth_returns = saved;
    sema->finish_java_synth_returns(*owned, ctx->file_path);
  }
}

bool Sema::run() {
  // Main package for #sys<main_pkg>: first file's package, else "".
  if (!files_.empty() && files_[0].unit != nullptr &&
      files_[0].unit->package != nullptr)
    main_package_ = files_[0].unit->package->name;
  else
    main_package_ = "";
  enter();
  if (diags_.has_errors()) return false;
  attribute();
  manifest_.validate();
  if (diags_.has_errors()) return false;
  return true;
}

// ---------------------------------------------------------------------------
// Enter pass
// ---------------------------------------------------------------------------
void Sema::enter() {
  // Pass 1: register every class in every file (so bases and cross-file
  // references resolve regardless of file order).
  for (SemaFile& file : files_) {
    if (file.unit == nullptr) continue;
    std::string package =
        file.unit->package != nullptr ? file.unit->package->name : "";
    for (ClassDecl* cls : file.unit->classes) {
      if (cls == nullptr) continue;
      bool skip = false;
      for (const Annotation* ann : cls->annotations) {
        if (ann != nullptr && ann->name == "编译条件") {
          bool result = true;
          if (!eval_compile_condition(*ann, cls->range, file.file_path,
                                      result))
            skip = true;  // error already reported
          else if (!result) {
            cls->is_compiled_out = true;
            skip = true;
          }
          break;
        }
      }
      if (skip) continue;
      std::string qualified =
          package.empty() ? cls->name : package + "." + cls->name;
      cls->qualified_name = qualified;
      if (is_keyword_name(cls->name)) {
        diags_.error("TD-F-301",
                     "关键字不可用作标识符“" + cls->name + "”", cls->range,
                     file.file_path);
        continue;
      }
      // W8：R 是资源命名空间，不可作类名。
      if (check_resource_namespace_name(cls->name, cls->range,
                                       file.file_path))
        continue;
      Symbol* sym = table_.add_class(qualified, cls->name, cls->range,
                                     diags_, file.file_path);
      if (sym == nullptr) continue;  // duplicate already reported
      set_decl_symbol(cls, sym);
      for (const GenericParam& gp : cls->generic_params)
        sym->generic_params.push_back(
            GenericParamInfo{gp.name, gp.default_type});
      sym->is_generic = !cls->generic_params.empty();
    }
    // Pass 1b: register every union in every file（第 4 阶段 Q_rsqrt；
    // 与类同款：先登记全部联合，成员类型与嵌套联合方可跨文件解析）。
    for (UnionDecl* decl : file.unit->unions) {
      if (decl == nullptr) continue;
      bool skip = false;
      for (const Annotation* ann : decl->annotations) {
        if (ann != nullptr && ann->name == "编译条件") {
          bool result = true;
          if (!eval_compile_condition(*ann, decl->range, file.file_path,
                                      result))
            skip = true;  // error already reported
          else if (!result) {
            decl->is_compiled_out = true;
            skip = true;
          }
          break;
        }
      }
      if (skip) continue;
      std::string qualified =
          package.empty() ? decl->name : package + "." + decl->name;
      decl->qualified_name = qualified;
      if (is_keyword_name(decl->name)) {
        diags_.error("TD-F-301",
                     "关键字不可用作标识符“" + decl->name + "”", decl->range,
                     file.file_path);
        continue;
      }
      if (check_resource_namespace_name(decl->name, decl->range,
                                       file.file_path))
        continue;
      Symbol* sym = table_.add_union(qualified, decl->name, decl->range,
                                     diags_, file.file_path);
      if (sym == nullptr) continue;  // duplicate already reported
      set_decl_symbol(decl, sym);
    }
  }
  table_.ensure_builtins();
  // Pass 2: members, bases, annotations.
  for (SemaFile& file : files_) enter_file(file);
  // B2-3 (S4-B2-3 (a)): DEX-form fixup. A class's @指代类 annotation
  // is processed in enter_file, but its Type may have been built
  // earlier (add_class in Pass 1; a field/base type resolved before
  // this file's annotation pass, e.g. a same-file forward reference).
  // Types are interned by structural key (the flag is not part of it),
  // so marking the shared object here fixes every reference, including
  // nullable copies (mark_dex_form scans all interned Class Types).
  for (const std::unique_ptr<Symbol>& sym : table_.all_symbols()) {
    if (sym != nullptr && sym->kind == SymbolKind::BindingClass)
      interner_.mark_dex_form(sym->qualified_name);
  }
  // Pass 3: union 布局（第 4 阶段 Q_rsqrt）——成员类型已在 Pass 2
  // 决议，算每个联合的槽位类型（最大成员，并列取先声明者）。
  enter_union_layout();
}

void Sema::enter_file(SemaFile& file) {
  if (file.unit == nullptr) return;
  for (ClassDecl* cls_ptr : file.unit->classes) {
    if (cls_ptr == nullptr) continue;
    ClassDecl& cls = *cls_ptr;
    if (cls.is_compiled_out || decl_symbol(&cls) == nullptr) continue;
    Symbol* sym = const_cast<Symbol*>(decl_symbol(&cls));  // Enter owns it
    // Class-level annotations (flags + Manifest-relevant ones are
    // collected in the Attribute pass).
    for (const Annotation* ann : cls.annotations) {
      if (ann == nullptr) continue;
      if (ann->name == "禁止创建对象") sym->no_create = true;
      if (ann->name == "指代类") {
        sym->kind = SymbolKind::BindingClass;
        // D-INT-100：第 4 阶段把类路径分隔符从 `/` 改为 `.`（用户
        // 2026-12-05 20:38 定，`/` 不适合）。`.` 形态转二进制名（`/`）
        // 供 DEX/类查找；`/` 形态不再接受，报 TD-F-313（新码，全仓
        // 无冲突，见 C-18）。
        std::string ref = unquote(annotation_string_arg(*ann, 0));
        if (ref.find('/') != std::string::npos) {
          diags_.error("TD-F-313",
                       "@指代类 类路径请用 . 分隔，如 android.webkit.WebView"
                       "（不支持 /）",
                       ann->range, file.file_path);
          // 仍按原值登记二进制名，避免级联报错；编译因 TD-F-313 失败。
          sym->binding_binary_name = ref;
        } else {
          sym->binding_binary_name = dots_to_slashes(ref);
        }
      }
    }
    dispatch_annotations(cls.annotations, sym, cls.range, file.file_path,
                         true);
    // Base class: resolve through the checker (same-file -> same-package
    // -> imports -> unique bare name, design §2.7). A hand-rolled
    // lookup_class(base_name) would hit the unqualified builtin stub
    // ("活动", ensure_builtins) before the user's or stdlib's class
    // (D-INT-4); the greeting's 主窗口 : 活动 (stdlib 结绳.安卓.活动)
    // only resolves through the checker.
    if (cls.base != nullptr) {
      NameContext nctx{file.unit, sym, nullptr, file.file_path};
      const Type* base_type = checker_.resolve_type_ref(*cls.base, nctx);
      if (base_type != nullptr && base_type->kind == TypeKind::Class) {
        const Symbol* base =
            table_.lookup_class(base_type->qualified_name);
        if (base != nullptr) {
          sym->base_class = base;
          sym->base_name = base->qualified_name;
        }
      } else if (base_type != nullptr) {
        diags_.error("TD-F-301",
                     "未找到父类“" + cls.base->name + "”（须为类类型）",
                     cls.base->range, file.file_path);
      }
      // base_type == nullptr: resolve_type_ref already reported TD-F-301.
    }
    // Members, in declaration order (so event numbering follows source
    // order when @虚拟事件 methods and 定义事件 coexist).
    for (AstNode* member : cls.members) {
      if (member == nullptr) continue;
      if (auto* f = dynamic_cast<VarDecl*>(member))
        enter_field(sym, *f, file);
      else if (auto* c = dynamic_cast<ConstDecl*>(member))
        enter_field(sym, *c, file);
      else if (auto* m = dynamic_cast<MethodDecl*>(member))
        enter_method(sym, *m, SymbolKind::Method, file);
      else if (auto* pr = dynamic_cast<PropertyReadDecl*>(member))
        enter_property_read(sym, *pr, file);
      else if (auto* pw = dynamic_cast<PropertyWriteDecl*>(member))
        enter_property_write(sym, *pw, file);
      else if (auto* e = dynamic_cast<DefineEventDecl*>(member))
        enter_event(sym, *e, file);
      // EventBlockDecl / CodeStmt: handled in the Attribute pass.
    }
  }
  // 联合（第 4 阶段 Q_rsqrt）：成员进入（enter_field 复用）。
  for (UnionDecl* decl_ptr : file.unit->unions) {
    if (decl_ptr == nullptr) continue;
    UnionDecl& decl = *decl_ptr;
    if (decl.is_compiled_out || decl_symbol(&decl) == nullptr) continue;
    enter_union(file, decl);
  }
}

void Sema::enter_union(SemaFile& file, UnionDecl& decl) {
  Symbol* sym = const_cast<Symbol*>(decl_symbol(&decl));  // Enter owns it
  for (VarDecl* m : decl.members) {
    if (m == nullptr) continue;
    // 联合成员无构造：带初始值即报 TD-F-302（仍进入字段，免级联缺失）。
    if (m->init != nullptr) {
      diags_.error("TD-F-302", "联合成员“" + m->name + "”不可带初始值",
                   m->range, file.file_path);
    }
    enter_field(sym, *m, file);
  }
}

// sema 本地：值类型的字节大小（联合布局用；只对数值/逻辑型有定义）。
size_t union_type_size_bytes(const Type* t) {
  if (t == nullptr) return 0;
  switch (t->kind) {
    case TypeKind::Bool:
    case TypeKind::Int8:
    case TypeKind::UInt8:
      return 1;
    case TypeKind::Int16:
    case TypeKind::UInt16:
      return 2;
    case TypeKind::Int32:
    case TypeKind::UInt32:
    case TypeKind::Float32:
      return 4;
    case TypeKind::Int64:
    case TypeKind::UInt64:
    case TypeKind::Float64:
      return 8;
    default:
      return 0;
  }
}

void Sema::enter_union_layout() {
  for (SemaFile& file : files_) {
    if (file.unit == nullptr) continue;
    for (UnionDecl* decl : file.unit->unions) {
      if (decl == nullptr || decl->is_compiled_out) continue;
      const Symbol* sym = decl_symbol(decl);
      if (sym == nullptr) continue;
      std::set<std::string> visiting;
      compute_union_slot(sym, visiting, file.file_path);
    }
  }
}

const Type* Sema::compute_union_slot(const Symbol* u,
                                     std::set<std::string>& visiting,
                                     const std::string& file_path) {
  const Type* ut = interner_.union_type(u->qualified_name);
  if (ut->union_slot_type != nullptr) return ut->union_slot_type;
  if (union_layout_failed_.count(u->qualified_name) != 0) return nullptr;
  if (!visiting.insert(u->qualified_name).second) {
    diags_.error("TD-F-302",
                 "联合“" + u->qualified_name + "”直接或间接包含自身",
                 u->range, file_path);
    union_layout_failed_.insert(u->qualified_name);
    return nullptr;
  }
  auto fail = [&](const std::string& msg) -> const Type* {
    diags_.error("TD-F-302", msg, u->range, file_path);
    union_layout_failed_.insert(u->qualified_name);
    visiting.erase(u->qualified_name);
    return nullptr;
  };
  if (u->members.size() < 2)
    return fail("联合“" + u->qualified_name + "”至少须有 2 个成员");
  const Type* slot = nullptr;
  size_t slot_size = 0;
  for (const Symbol* m : u->members) {
    if (m->type == nullptr) continue;  // 类型未决议：已报错，跳过
    if (m->type->nullable)
      return fail("联合成员“" + m->name + "”不可为可空类型");
    const Type* mt = m->type;
    if (mt->kind == TypeKind::Union) {
      const Symbol* inner = table_.lookup_union(mt->qualified_name);
      if (inner == nullptr) continue;  // 未找到：已报错，跳过
      mt = compute_union_slot(inner, visiting, file_path);
      if (mt == nullptr) continue;  // 内层已报错，跳过
    } else if (!mt->is_numeric() && mt->kind != TypeKind::Bool) {
      return fail("联合成员“" + m->name + "”须为值类型（数值/逻辑型/"
                  "字节），实际为 " +
                  m->type->to_string());
    }
    size_t sz = union_type_size_bytes(mt);
    if (slot == nullptr || sz > slot_size) {
      slot = mt;
      slot_size = sz;
    }
  }
  visiting.erase(u->qualified_name);
  if (slot == nullptr) {
    union_layout_failed_.insert(u->qualified_name);
    return nullptr;
  }
  // 写回：非可空与可空两个 interned 变体同写（nullable_of 派生时
  // 拷贝 *base，故先写非可空、再显式写可空变体，免漏写已 intern 者）。
  const_cast<Type*>(ut)->union_slot_type = slot;
  const Type* nut = interner_.nullable_of(ut);
  const_cast<Type*>(nut)->union_slot_type = slot;
  return slot;
}

void Sema::enter_field(Symbol* owner, AstStmt& field, SemaFile& file) {
  const std::string& file_path = file.file_path;
  std::string name;
  TypeRef* declared_type = nullptr;
  std::vector<Annotation*> anns;
  bool is_const = false;
  if (auto* v = dynamic_cast<VarDecl*>(&field)) {
    name = v->name;
    declared_type = v->type;
    anns = v->annotations;
  } else if (auto* c = dynamic_cast<ConstDecl*>(&field)) {
    name = c->name;
    declared_type = c->type;
    anns = c->annotations;
    is_const = true;
  } else {
    return;
  }
  for (const Annotation* ann : anns) {
    if (ann != nullptr && ann->name == "编译条件") {
      bool result = true;
      if (!eval_compile_condition(*ann, field.range, file_path, result))
        return;
      if (!result) {
        compiled_out_fields_.insert(&field);
        return;
      }
      break;
    }
  }
  if (is_keyword_name(name)) {
    diags_.error("TD-F-301",
                 "关键字不可用作标识符“" + name + "”", field.range,
                 file_path);
    return;
  }
  // W8：R 是资源命名空间，不可作字段名。
  if (check_resource_namespace_name(name, field.range, file_path)) return;
  SymbolKind kind = is_const ? SymbolKind::Const : SymbolKind::Field;
  Symbol* sym = table_.add_member(owner, name, kind, field.range, diags_,
                                  file_path);
  if (sym == nullptr) return;
  sym->is_const = is_const;
  // Type is resolved in the Attribute pass; the field's declared type is
  // resolved here already so property lookup can use it early.
  if (declared_type != nullptr) {
    NameContext ctx;
    ctx.unit = file.unit;
    ctx.current_class = owner;
    ctx.file_path = file_path;
    if (const Type* t = checker_.resolve_type_ref(*declared_type, ctx))
      sym->type = t;
  }
}

void Sema::enter_method(Symbol* owner, MethodDecl& m, SymbolKind kind,
                        SemaFile& file) {
  const std::string& file_path = file.file_path;
  for (const Annotation* ann : m.annotations) {
    if (ann != nullptr && ann->name == "编译条件") {
      bool result = true;
      if (!eval_compile_condition(*ann, m.range, file_path, result)) return;
      if (!result) {
        compiled_out_.insert(&m);
        return;
      }
      break;
    }
  }
  if (is_keyword_name(m.name)) {
    diags_.error("TD-F-301", "关键字不可用作标识符“" + m.name + "”",
                 m.range, file_path);
    return;
  }
  // W8：R 是资源命名空间，不可作方法名。
  if (check_resource_namespace_name(m.name, m.range, file_path)) return;
  // 第 4 阶段 C1：TD-F-305 退役——异步方法可声明返回类型（声明的是
  // 结果类型 T；省略即 T = `空`，见设计稿 §4.1 / S4-N3）。返回类型
  // 按普通方法决议（下文 signature.return_type）。
  Symbol* sym =
      table_.add_member(owner, m.name, kind, m.range, diags_, file_path);
  if (sym == nullptr) return;
  dispatch_annotations(m.annotations, sym, m.range, file_path, false);
  // 第 3 段 W5：@JavascriptInterface 只在方法上有效（类/字段上的
  // 该标注不作 JS 接口标记——dispatch_annotations 已接受该名字，
  // 此处只对方法符号置位；无标注的方法不暴露给 JS，见设计 §4.3）。
  for (const Annotation* ann : m.annotations)
    if (ann != nullptr && ann->name == "JavascriptInterface")
      sym->is_js_interface = true;
  // Signature skeleton (parameter names / type names / return type name).
  NameContext ctx;
  ctx.unit = file.unit;
  ctx.current_class = owner;
  ctx.file_path = file_path;
  sym->signature.name = m.name;
  sym->signature.qualified_name = owner->qualified_name + "." + m.name;
  sym->signature.is_static = sym->is_static;
  sym->signature.has_this = !sym->is_static;
  sym->signature.this_type = owner->type;
  for (const Param& p : m.params) {
    if (is_keyword_name(p.name)) {
      diags_.error("TD-F-301",
                   "关键字不可用作标识符“" + p.name + "”", p.range,
                   file_path);
      continue;
    }
    // W8：R 是资源命名空间，不可作参数名。
    if (check_resource_namespace_name(p.name, p.range, file_path)) continue;
    const Type* t = p.type != nullptr
                        ? checker_.resolve_type_ref(*p.type, ctx)
                        : nullptr;
    sym->signature.params.push_back(
        ParamSig{p.name, t, p.default_expr != nullptr});
  }
  if (m.return_type != nullptr) {
    sym->signature.return_type =
        checker_.resolve_type_ref(*m.return_type, ctx);
  } else {
    sym->signature.return_type = interner_.void_type();
  }
  sym->type = interner_.function_type(
      std::make_shared<FunctionSignature>(sym->signature));
  // Same-name same-shape method = duplicate (overloads differ by shape).
  for (const Symbol* other : owner->members) {
    if (other == sym || other->name != m.name) continue;
    if (!other->is_method_like()) continue;
    if (other->signature.same_shape_as(sym->signature)) {
      diags_.error("TD-F-301",
                   "重复定义方法“" + m.name + "”（与第 " +
                       std::to_string(other->range.begin.line) +
                       " 行的同名同签名方法重复）",
                   m.range, file_path);
      return;
    }
  }
  set_decl_symbol(&m, sym);
  method_decls_[sym] = &m;
  // @虚拟事件 methods are registered into the class event table too
  // (design §3.8 #11): subclasses see base @虚拟事件 events through
  // the base-chain event lookup, e.g. 主窗口 sees 活动.创建完毕.
  if (sym->is_virtual_event) {
    if (std::find(owner->event_names.begin(), owner->event_names.end(),
                  m.name) == owner->event_names.end()) {
      owner->event_names.push_back(m.name);
      int number = static_cast<int>(owner->event_names.size());
      events_.push_back(EventInfo{owner->qualified_name, m.name, number,
                                  sym->signature, m.range});
    }
  }
}

// Property read/write declarations share the method skeleton shape:
// no parameters (read) / exactly one parameter (write).
void Sema::enter_property_read(Symbol* owner, PropertyReadDecl& p,
                               SemaFile& file) {
  const std::string& file_path = file.file_path;
  for (const Annotation* ann : p.annotations) {
    if (ann != nullptr && ann->name == "编译条件") {
      bool result = true;
      if (!eval_compile_condition(*ann, p.range, file_path, result)) return;
      if (!result) {
        compiled_out_reads_.insert(&p);
        return;
      }
      break;
    }
  }
  if (is_keyword_name(p.name)) {
    diags_.error("TD-F-301", "关键字不可用作标识符“" + p.name + "”",
                 p.range, file_path);
    return;
  }
  // W8：R 是资源命名空间，不可作属性读名。
  if (check_resource_namespace_name(p.name, p.range, file_path)) return;
  Symbol* sym = table_.add_member(owner, p.name, SymbolKind::PropertyRead,
                                  p.range, diags_, file_path);
  if (sym == nullptr) return;
  dispatch_annotations(p.annotations, sym, p.range, file_path, false);
  NameContext ctx;
  ctx.unit = file.unit;
  ctx.current_class = owner;
  ctx.file_path = file_path;
  sym->signature.name = p.name;
  sym->signature.qualified_name = owner->qualified_name + "." + p.name;
  sym->signature.is_static = sym->is_static;
  sym->signature.has_this = !sym->is_static;
  sym->signature.this_type = owner->type;
  sym->signature.return_type =
      p.return_type != nullptr
          ? checker_.resolve_type_ref(*p.return_type, ctx)
          : interner_.void_type();
  sym->type = interner_.function_type(
      std::make_shared<FunctionSignature>(sym->signature));
  set_decl_symbol(&p, sym);
}

void Sema::enter_property_write(Symbol* owner, PropertyWriteDecl& p,
                                SemaFile& file) {
  const std::string& file_path = file.file_path;
  for (const Annotation* ann : p.annotations) {
    if (ann != nullptr && ann->name == "编译条件") {
      bool result = true;
      if (!eval_compile_condition(*ann, p.range, file_path, result)) return;
      if (!result) {
        compiled_out_writes_.insert(&p);
        return;
      }
      break;
    }
  }
  if (is_keyword_name(p.name)) {
    diags_.error("TD-F-301", "关键字不可用作标识符“" + p.name + "”",
                 p.range, file_path);
    return;
  }
  // W8：R 是资源命名空间，不可作属性写名。
  if (check_resource_namespace_name(p.name, p.range, file_path)) return;
  Symbol* sym = table_.add_member(owner, p.name, SymbolKind::PropertyWrite,
                                  p.range, diags_, file_path);
  if (sym == nullptr) return;
  dispatch_annotations(p.annotations, sym, p.range, file_path, false);
  NameContext ctx;
  ctx.unit = file.unit;
  ctx.current_class = owner;
  ctx.file_path = file_path;
  sym->signature.name = p.name;
  sym->signature.qualified_name = owner->qualified_name + "." + p.name;
  sym->signature.is_static = sym->is_static;
  sym->signature.has_this = !sym->is_static;
  sym->signature.this_type = owner->type;
  if (is_keyword_name(p.param.name)) {
    diags_.error("TD-F-301",
                 "关键字不可用作标识符“" + p.param.name + "”",
                 p.param.range, file_path);
  } else if (check_resource_namespace_name(p.param.name, p.param.range,
                                          file_path)) {
    // W8：R 是资源命名空间，不可作属性参数名（已报 TD-F-517）。
  } else {
    const Type* t = p.param.type != nullptr
                        ? checker_.resolve_type_ref(*p.param.type, ctx)
                        : nullptr;
    sym->signature.params.push_back(
        ParamSig{p.param.name, t, p.param.default_expr != nullptr});
  }
  sym->signature.return_type = interner_.void_type();
  sym->type = interner_.function_type(
      std::make_shared<FunctionSignature>(sym->signature));
  set_decl_symbol(&p, sym);
}

void Sema::enter_event(Symbol* owner, DefineEventDecl& e,
                       SemaFile& file) {
  const std::string& file_path = file.file_path;
  if (is_keyword_name(e.name)) {
    diags_.error("TD-F-301", "关键字不可用作标识符“" + e.name + "”",
                 e.range, file_path);
    return;
  }
  // W8：R 是资源命名空间，不可作事件名。
  if (check_resource_namespace_name(e.name, e.range, file_path)) return;
  Symbol* sym =
      table_.add_member(owner, e.name, SymbolKind::Event, e.range, diags_,
                        file_path);
  if (sym == nullptr) return;
  NameContext ctx;
  ctx.unit = file.unit;
  ctx.current_class = owner;
  ctx.file_path = file_path;
  sym->signature.name = e.name;
  sym->signature.qualified_name = owner->qualified_name + "." + e.name;
  sym->signature.is_event = true;
  sym->signature.has_this = true;
  sym->signature.this_type = owner->type;
  for (const Param& p : e.params) {
    const Type* t = p.type != nullptr
                        ? checker_.resolve_type_ref(*p.type, ctx)
                        : nullptr;
    sym->signature.params.push_back(
        ParamSig{p.name, t, p.default_expr != nullptr});
  }
  sym->signature.return_type =
      e.return_type != nullptr
          ? checker_.resolve_type_ref(*e.return_type, ctx)
          : interner_.void_type();
  sym->type = interner_.function_type(
      std::make_shared<FunctionSignature>(sym->signature));
  owner->event_names.push_back(e.name);
  e.number = static_cast<int>(owner->event_names.size());
  set_decl_symbol(&e, sym);
  events_.push_back(EventInfo{owner->qualified_name, e.name, e.number,
                              sym->signature, e.range});
}

bool Sema::is_known_annotation(const std::string& name) const {
  static const char* kKnown[] = {
      "静态", "隐藏", "禁止创建对象", "输出名", "强制输出", "禁止输出",
      "虚拟方法", "虚拟事件", "属性读", "属性写", "运算符重载",
      "隐式操作", "异步方法", "编译条件", "组件配置", "布局属性",
      "指代类", "导入Java", "外部依赖库", "外部动态库", "附加权限",
      "附加清单", "附加能力", "废弃使用", "禁止继承", "属性需求",
      "JavascriptInterface"};  // 第 3 段 W5：JS 接口方法标注
  for (const char* k : kKnown)
    if (name == k) return true;
  return false;
}

bool Sema::dispatch_annotations(const std::vector<Annotation*>& anns,
                                Symbol* sym, SourceRange range,
                                const std::string& file_path,
                                bool is_class_level) {
  bool ok = true;
  for (const Annotation* ann_ptr : anns) {
    if (ann_ptr == nullptr) continue;
    const Annotation& ann = *ann_ptr;
    if (ann.name == "编译条件") continue;  // evaluated by the caller
    if (ann.name == "外部Java文件") {
      diags_.error("TD-F-507",
                   "已放弃：@外部Java文件 不再支持，外部 Java 代码请以 "
                   "jar/aar 形态经 @外部依赖库 提供（新编译器不编译 Java "
                   "源码）",
                   range, file_path);
      ok = false;
      continue;
    }
    static const char* kUnsupported[] = {
        "前缀代码", "后缀代码", "嵌入式代码", "外部JS文件", "导入JS模块",
        "附加元数据", "外部源文件", "导入头文件"};
    bool unsupported = false;
    for (const char* u : kUnsupported)
      if (ann.name == u) unsupported = true;
    if (unsupported) {
      diags_.error("TD-F-508",
                   "暂不支持：注解“@" + ann.name +
                       "”（第 1 阶段不接受；@前缀代码/@后缀代码 为透传类"
                       "注解，无转译目标故不接受；HTML/C++ 平台注解不在 "
                       "Android 目标内；@嵌入式代码 随第 3 阶段方案 A 再议）",
                   range, file_path);
      ok = false;
      continue;
    }
    if (!is_known_annotation(ann.name)) {
      diags_.error("TD-F-303", "未知注解“@" + ann.name + "”", range,
                   file_path);
      ok = false;
      continue;
    }
    if (ann.name == "静态") sym->is_static = true;
    if (ann.name == "隐藏") sym->is_hidden = true;
    if (ann.name == "禁止创建对象") sym->no_create = true;
    if (ann.name == "虚拟方法") sym->is_virtual = true;
    if (ann.name == "虚拟事件") sym->is_virtual_event = true;
    if (ann.name == "属性读") sym->is_property_read = true;
    if (ann.name == "属性写") sym->is_property_write = true;
    if (ann.name == "运算符重载") sym->is_operator = true;
    if (ann.name == "异步方法") {
      sym->is_async = true;
      // 第 4 阶段 C1：解析 `@异步方法(独立线程=真/假)`（设计稿 §4.1）：
      // 默认 `假`；`真`/`假` 以外的值、未知参数名、位置参数、重复参数
      // 均报 TD-F-522。置位记在符号上，供 C6 独立线程调度用。
      bool seen_dedicated = false;
      for (const AnnotationArg& arg : ann.args) {
        if (arg.name != "独立线程") {
          std::string what = arg.name.empty()
                                 ? "位置参数"
                                 : "参数“" + arg.name + "”";
          diags_.error(kCoroDiagAsyncAnnotationArg,
                       "@异步方法 不支持" + what + "（只支持 独立线程）",
                       arg.range, file_path);
          ok = false;
          continue;
        }
        if (seen_dedicated) {
          diags_.error(kCoroDiagAsyncAnnotationArg,
                       "@异步方法 的 独立线程 参数重复", arg.range,
                       file_path);
          ok = false;
          continue;
        }
        seen_dedicated = true;
        // 值须是逻辑字面量本身（`真`/`假`），不是拼写相同的字符串：
        // annotation_arg_text 会把字符串 "真" 也展成 "真"，须按节点
        // 类型判别，否则 "真" 会被误接受。
        const auto* bool_lit = dynamic_cast<const BoolLiteral*>(arg.value);
        if (bool_lit == nullptr) {
          diags_.error(kCoroDiagAsyncAnnotationArg,
                       "@异步方法 的 独立线程 参数须为 真 或 假",
                       arg.range, file_path);
          ok = false;
        } else {
          sym->is_async_dedicated_thread = bool_lit->value;
        }
      }
    }
    if (ann.name == "隐式操作") {
      sym->annotations.push_back("隐式操作(\"cast\")");
    }
    if (ann.name == "输出名") {
      sym->annotations.push_back("输出名");
    }
    (void)is_class_level;
  }
  return ok;
}

bool Sema::is_keyword_name(const std::string& name) const {
  return is_reserved_word(name);
}

bool Sema::eval_condition_text(const std::string& text, bool& result) {
  std::string t = trim(text);
  // Left-associative chains of 且 / 或 over single terms.
  auto eval_term = [this](const std::string& term, bool& out) {
    std::string s = trim(term);
    if (s == "真") {
      out = true;
      return true;
    }
    if (s == "假") {
      out = false;
      return true;
    }
    if (s.rfind("已定义(", 0) == 0 && s.back() == ')') {
      std::string name = trim(s.substr(5, s.size() - 6));
      auto it = defines_.find(name);
      out = it != defines_.end() && it->second;
      return true;
    }
    if (s.rfind("未定义(", 0) == 0 && s.back() == ')') {
      std::string name = trim(s.substr(5, s.size() - 6));
      auto it = defines_.find(name);
      out = !(it != defines_.end() && it->second);
      return true;
    }
    return false;  // not a constant expression
  };
  // Split on top-level 且 / 或 (no parentheses in stage 1).
  std::vector<std::string> terms;
  std::vector<std::string> ops;
  std::string rest = t;
  while (true) {
    size_t and_pos = rest.find("且");
    size_t or_pos = rest.find("或");
    size_t pos = std::string::npos;
    std::string op;
    if (and_pos != std::string::npos &&
        (or_pos == std::string::npos || and_pos < or_pos)) {
      pos = and_pos;
      op = "且";
    } else if (or_pos != std::string::npos) {
      pos = or_pos;
      op = "或";
    }
    if (pos == std::string::npos) {
      terms.push_back(rest);
      break;
    }
    terms.push_back(rest.substr(0, pos));
    ops.push_back(op);
    rest = rest.substr(pos + op.size());
  }
  bool acc = false;
  if (!eval_term(terms[0], acc)) return false;
  for (size_t i = 0; i < ops.size(); ++i) {
    bool v = false;
    if (!eval_term(terms[i + 1], v)) return false;
    acc = ops[i] == "且" ? (acc && v) : (acc || v);
  }
  result = acc;
  return true;
}

bool Sema::eval_compile_condition(const Annotation& ann, SourceRange range,
                                  const std::string& file_path,
                                  bool& result) {
  std::string arg = annotation_string_arg(ann, 0);
  if (arg.empty()) {
    diags_.error("TD-F-307", "编译条件表达式必须为常量", range, file_path);
    return false;
  }
  if (!eval_condition_text(arg, result)) {
    diags_.error("TD-F-307", "编译条件表达式必须为常量", range, file_path);
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// Attribute pass
// ---------------------------------------------------------------------------
void Sema::attribute() {
  for (SemaFile& file : files_) attribute_file(file);
}

void Sema::attribute_file(SemaFile& file) {
  if (file.unit == nullptr) return;
  for (ClassDecl* cls_ptr : file.unit->classes) {
    if (cls_ptr == nullptr) continue;
    ClassDecl& cls = *cls_ptr;
    if (cls.is_compiled_out || decl_symbol(&cls) == nullptr) continue;
    attribute_class(file, cls);
    manifest_.collect_from_class(cls, file.file_path);
  }
}

void Sema::check_base_cycles(const Symbol* cls,
                             const std::string& file_path) {
  std::set<const Symbol*> seen;
  for (const Symbol* c = cls; c != nullptr; c = c->base_class) {
    if (!seen.insert(c).second) {
      diags_.error("TD-F-301",
                   "循环继承（类“" + cls->qualified_name + "”的继承链成环）",
                   cls->range, file_path);
      return;
    }
  }
}

bool Sema::class_auto_subscribes(const Symbol* cls) const {
  // Stage-1 rule (§11 #20 proposal + DECISIONS.md #11): window,
  // component container and custom component classes auto-subscribe.
  // 活动 is the window base class of the greeting stdlib, so it counts
  // as a window here (see DEVIATIONS.md D-11).
  static const char* kAuto[] = {"窗口", "活动", "组件容器", "自定义组件"};
  for (const Symbol* c = cls; c != nullptr; c = c->base_class) {
    for (const char* a : kAuto)
      if (c->qualified_name == a || c->name == a) return true;
  }
  return false;
}

void Sema::attribute_class(SemaFile& file, ClassDecl& cls) {
  const Symbol* cls_sym = decl_symbol(&cls);
  check_base_cycles(cls_sym, file.file_path);
  // Members, in declaration order.
  for (AstNode* member : cls.members) {
    if (member == nullptr) continue;
    if (auto* f = dynamic_cast<VarDecl*>(member)) {
      if (compiled_out_fields_.count(f) != 0) continue;
      attribute_field_init(file, cls, *f);
    } else if (auto* c = dynamic_cast<ConstDecl*>(member)) {
      if (compiled_out_fields_.count(c) != 0) continue;
      attribute_field_init(file, cls, *c);
    } else if (auto* m = dynamic_cast<MethodDecl*>(member)) {
      attribute_method(file, cls, *m);
    } else if (auto* pr = dynamic_cast<PropertyReadDecl*>(member)) {
      attribute_property_read(file, cls, *pr);
    } else if (auto* pw = dynamic_cast<PropertyWriteDecl*>(member)) {
      attribute_property_write(file, cls, *pw);
    } else if (auto* eb = dynamic_cast<EventBlockDecl*>(member)) {
      attribute_event_block(file, cls, *eb);
    } else if (auto* lm = dynamic_cast<JavaLifecycleMethod*>(member)) {
      // 类体 @code 块只含一个生命周期方法声明时，parse_statements_top
      // 直接返回该方法节点（非 BlockStmt）。
      Ctx ctx;
      ctx.unit = file.unit;
      ctx.cls = cls_sym;
      ctx.file_path = file.file_path;
      check_java_lifecycle(*lm, ctx);
    } else if (auto* b = dynamic_cast<BlockStmt*>(member)) {
      // 类体 @code 块：只许含生命周期覆写方法声明；其余 Java 语句在
      // 类体无处可挂，报 TD-F-504（A 子集外形态）。
      Ctx ctx;
      ctx.unit = file.unit;
      ctx.cls = cls_sym;
      ctx.file_path = file.file_path;
      for (AstStmt* s : b->stmts) {
        if (s == nullptr) continue;
        if (auto* lm = dynamic_cast<JavaLifecycleMethod*>(s)) {
          check_java_lifecycle(*lm, ctx);
        } else if (dynamic_cast<JavaTryStmt*>(s) != nullptr ||
                   dynamic_cast<JavaThrowStmt*>(s) != nullptr ||
                   dynamic_cast<JavaVarDecl*>(s) != nullptr ||
                   dynamic_cast<JavaExprStmt*>(s) != nullptr ||
                   dynamic_cast<JavaReturnStmt*>(s) != nullptr ||
                   dynamic_cast<JavaIfStmt*>(s) != nullptr ||
                   dynamic_cast<JavaForStmt*>(s) != nullptr ||
                   dynamic_cast<JavaWhileStmt*>(s) != nullptr ||
                   dynamic_cast<JavaDoWhileStmt*>(s) != nullptr ||
                   dynamic_cast<JavaBreakStmt*>(s) != nullptr ||
                   dynamic_cast<JavaContinueStmt*>(s) != nullptr) {
          diags_.error("TD-F-504",
                       "类体 @code 块内只许写生命周期覆写方法声明",
                       s->range, file.file_path);
        }
        // 其余形态（B 的 CodeStmt 等）沿用既有处理：不由本分支检查。
      }
    }
    // CodeStmt members: resolved in check paths that contain them.
  }
  validate_component_config(file, cls);
  collect_subscriptions(file, cls);
}

void Sema::validate_component_config(SemaFile& file, ClassDecl& cls) {
  for (AstNode* member : cls.members) {
    auto* f = dynamic_cast<VarDecl*>(member);
    if (f == nullptr) continue;
    const Annotation* cfg = find_annotation(f->annotations, "组件配置");
    if (cfg == nullptr) continue;
    if (f->type == nullptr) continue;
    const Type* comp_type = checker_.resolve_type_ref(
        *f->type,
        NameContext{file.unit, decl_symbol(&cls), nullptr, file.file_path});
    if (comp_type == nullptr) continue;
    const Type* base = comp_type->nullable
                           ? comp_type->non_nullable(interner_)
                           : comp_type;
    const Symbol* comp_cls =
        base->kind == TypeKind::Class
            ? table_.lookup_class(base->qualified_name)
            : nullptr;
    if (comp_cls == nullptr) {
      diags_.error("TD-F-302",
                   "@组件配置只能用于组件类型字段（字段“" + f->name +
                       "”的类型 " + comp_type->to_string() + " 不是类）",
                   f->range, file.file_path);
      continue;
    }
    // Parent layout class, when a 父布局=<field> entry names one.
    const Symbol* parent_cls = nullptr;
    for (const std::string& arg : annotation_args_texts(*cfg)) {
      size_t eq = arg.find('=');
      std::string key = trim(eq == std::string::npos ? arg
                                                      : arg.substr(0, eq));
      if (key != "父布局") continue;
      std::string parent_field =
          eq == std::string::npos ? "" : trim(arg.substr(eq + 1));
      for (AstNode* pm : cls.members) {
        auto* pf = dynamic_cast<VarDecl*>(pm);
        if (pf == nullptr || pf->name != parent_field ||
            pf->type == nullptr)
          continue;
        const Type* pt = checker_.resolve_type_ref(
            *pf->type,
            NameContext{file.unit, decl_symbol(&cls), nullptr,
                        file.file_path});
        if (pt != nullptr && pt->kind == TypeKind::Class)
          parent_cls = table_.lookup_class(pt->qualified_name);
      }
      if (parent_cls == nullptr) {
        diags_.error("TD-F-301",
                     "@组件配置的父布局字段“" + parent_field + "”未找到",
                     f->range, file.file_path);
      }
    }
    for (const std::string& arg : annotation_args_texts(*cfg)) {
      size_t eq = arg.find('=');
      std::string key = trim(eq == std::string::npos ? arg
                                                      : arg.substr(0, eq));
      if (key.empty() || key == "父布局") continue;
      if (key.front() == '$') {
        std::string attr = key.substr(1);
        if (parent_cls != nullptr &&
            table_.lookup_field(parent_cls, attr) == nullptr &&
            table_.lookup_member(parent_cls, "置" + attr).empty()) {
          diags_.error("TD-F-301",
                       "@组件配置的父布局属性“" + key +
                           "”不在父布局类上",
                       f->range, file.file_path);
        }
        continue;
      }
      if (table_.lookup_field(comp_cls, key) == nullptr &&
          table_.lookup_member(comp_cls, "置" + key).empty() &&
          table_.lookup_member(comp_cls, key).empty()) {
        diags_.error("TD-F-301",
                     "@组件配置的属性“" + key + "”不在组件类“" +
                         comp_cls->qualified_name + "”上",
                     f->range, file.file_path);
      }
    }
  }
}

void Sema::attribute_field_init(SemaFile& file, ClassDecl& cls,
                                AstStmt& field) {
  AstExpr* init = nullptr;
  TypeRef* declared_ref = nullptr;
  std::string name;
  if (auto* v = dynamic_cast<VarDecl*>(&field)) {
    init = v->init;
    declared_ref = v->type;
    name = v->name;
  } else if (auto* c = dynamic_cast<ConstDecl*>(&field)) {
    init = c->init;
    declared_ref = c->type;
    name = c->name;
  } else {
    return;
  }
  if (init == nullptr) return;
  Ctx ctx;
  ctx.unit = file.unit;
  ctx.cls = decl_symbol(&cls);
  ctx.file_path = file.file_path;
  Scope scope;
  ctx.scope = &scope;
  // @code 匿名类/lambda 捕获跟踪（第 3 段 W4，遗留 6）：字段初始器
  // 内出现匿名类/lambda 时，#引用捕获须有跟踪器，否则 HIR 段静默丢
  // 捕获（合成类无捕获字段，体引用无槽位）。与方法体同口径挂跟踪器
  // 并评 effectively-final（字段初始器无包围局部，捕获只来自 #引用）。
  JavaCaptureTracker captures;
  ctx.java_captures = &captures;
  const Type* init_type = check_expr(init, ctx);
  java_capture_finish(ctx);
  ctx.java_captures = nullptr;
  if (init_type == nullptr) return;
  if (declared_ref == nullptr) {
    // Field type inference from the initialiser (design §2.3 #25).
    if (auto* v = dynamic_cast<VarDecl*>(&field))
      set_decl_type(v, init_type);
    else if (auto* c = dynamic_cast<ConstDecl*>(&field))
      set_decl_type(c, init_type);
    for (const Symbol* m : decl_symbol(&cls)->members) {
      if (m->name == name &&
          (m->kind == SymbolKind::Field || m->kind == SymbolKind::Const))
        const_cast<Symbol*>(m)->type = init_type;
    }
    return;
  }
  const Type* declared =
      checker_.resolve_type_ref(*declared_ref, NameContext{file.unit,
                                                          decl_symbol(&cls),
                                                          nullptr,
                                                          file.file_path});
  if (declared == nullptr) return;
  checker_.check_assignable(init_type, declared, init->range,
                            file.file_path,
                            dynamic_cast<const NullLiteral*>(init) !=
                                nullptr);
}

void Sema::attribute_callable_body(SemaFile& file, const Symbol* sym,
                                   const std::vector<Param>& params,
                                   TypeRef* return_type, AstStmt* body,
                                   bool is_single_line,
                                   const std::string& name, SourceRange range,
                                   Ctx& ctx) {
  // return_type is informational here: the resolved return type lives on
  // ctx.return_type (set by the caller from the symbol signature).
  (void)return_type;
  // Parameters enter the method scope.
  for (size_t i = 0; i < params.size(); ++i) {
    const Param& p = params[i];
    const Type* t = i < sym->signature.params.size()
                        ? sym->signature.params[i].type
                        : nullptr;
    Symbol* psym = table_.add_local(p.name, SymbolKind::Param, t, p.range);
    if (ctx.scope != nullptr) ctx.scope->vars[p.name] = psym;
  }
  if (is_single_line && body != nullptr) {
    auto* ret = dynamic_cast<ReturnStmt*>(body);
    AstExpr* e = ret != nullptr ? ret->expr : nullptr;
    if (e != nullptr) {
      const Type* t = check_expr(e, ctx);
      if (t != nullptr && ctx.return_type != nullptr &&
          ctx.return_type != interner_.void_type()) {
        checker_.check_assignable(t, ctx.return_type, e->range,
                                  file.file_path,
                                  dynamic_cast<const NullLiteral*>(e) !=
                                      nullptr);
      } else if (t != nullptr && t != interner_.void_type() &&
                 (ctx.return_type == nullptr ||
                  ctx.return_type == interner_.void_type())) {
        // 第 4 阶段 V-C2：单行方法在 void 返回类型下写了带值表达式
        // （`方法 取数() = 42` / `方法 取数(): 空 = 42`），此前静默
        // 丢值；与块内 `返回 值` 同报 TD-F-308（同码同文案）。
        // void 表达式（如 `文本.输出(...)`）不丢值，不报错。
        diags_.error("TD-F-308", "无返回类型的方法内出现带值“返回”",
                     e->range, file.file_path);
      }
    }
    return;
  }
  if (body == nullptr) return;
  // @code 匿名类/lambda 捕获跟踪（第 3 段 W3）：体检查期间挂在 ctx 上，
  // 结束时评 effectively-final（TD-F-510）。
  JavaCaptureTracker captures;
  JavaCaptureTracker* saved_captures = ctx.java_captures;
  ctx.java_captures = &captures;
  check_stmt(*body, ctx);
  java_capture_finish(ctx);
  ctx.java_captures = saved_captures;
  // Missing-return check (design §2.7.2): a method with a return type
  // whose body contains no `返回` at all may fall off the end.
  // 第 4 阶段 C2 / S4-C11 (a)：异步方法 T≠`空` 且可能走完无 `返回`
  // 报 TD-F-519（与普通方法 TD-F-308 同位置；`失败` 与 `返回`
  // 同为终结形态，体含任一即不算缺返回）。
  if (ctx.return_type != nullptr &&
      ctx.return_type != interner_.void_type()) {
    if (ctx.in_async) {
      if (!stmt_has_return_or_fail(*body)) {
        diags_.error(kCoroDiagAsyncMissingReturn,
                     "异步方法“" + name + "”可能无返回值（返回类型 " +
                         ctx.return_type->to_string() + "）",
                     range, file.file_path);
      }
    } else if (!stmt_has_return(*body)) {
      diags_.error("TD-F-308",
                   "方法“" + name + "”可能无返回值", range, file.file_path);
    }
  }
}

void Sema::attribute_method(SemaFile& file, ClassDecl& cls, MethodDecl& m) {
  if (compiled_out_.count(&m) != 0) return;
  if (decl_symbol(&m) == nullptr) return;  // Enter already reported
  if (m.is_placeholder) return;            // `= ...`: no body, no IR
  // 第 3 段 W6：@虚拟事件是声明（空体仅为声明形态），不是实现——
  // 其“体”不做 TD-F-308 缺返回值检查；实现是用户的事件块，在
  // attribute_event_block_ctx 里按事件返回类型检查。否则带返回
  // 类型的事件（如 #网页脚本弹窗 返回 逻辑型）在 stdlib 声明处
  // 即报 TD-F-308，任何程序都编不过。
  for (const Annotation* a : m.annotations)
    if (a != nullptr && a->name == "虚拟事件") return;
  const Symbol* sym = decl_symbol(&m);
  Ctx ctx;
  ctx.unit = file.unit;
  ctx.cls = decl_symbol(&cls);
  ctx.method = sym;
  ctx.method_decl = &m;
  ctx.in_async = sym->is_async;
  ctx.return_type = sym->signature.return_type;
  ctx.file_path = file.file_path;
  Scope method_scope;
  ctx.scope = &method_scope;
  attribute_callable_body(file, sym, m.params, m.return_type, m.body,
                          m.is_single_line, m.name, m.range, ctx);
}

void Sema::attribute_property_read(SemaFile& file, ClassDecl& cls,
                                   PropertyReadDecl& p) {
  if (compiled_out_reads_.count(&p) != 0) return;
  if (decl_symbol(&p) == nullptr) return;
  const Symbol* sym = decl_symbol(&p);
  Ctx ctx;
  ctx.unit = file.unit;
  ctx.cls = decl_symbol(&cls);
  ctx.method = sym;
  ctx.method_decl = &p;
  ctx.in_async = sym->is_async;
  ctx.return_type = sym->signature.return_type;
  ctx.file_path = file.file_path;
  Scope method_scope;
  ctx.scope = &method_scope;
  attribute_callable_body(file, sym, {}, p.return_type, p.body, false,
                          p.name, p.range, ctx);
}

void Sema::attribute_property_write(SemaFile& file, ClassDecl& cls,
                                    PropertyWriteDecl& p) {
  if (compiled_out_writes_.count(&p) != 0) return;
  if (decl_symbol(&p) == nullptr) return;
  const Symbol* sym = decl_symbol(&p);
  Ctx ctx;
  ctx.unit = file.unit;
  ctx.cls = decl_symbol(&cls);
  ctx.method = sym;
  ctx.method_decl = &p;
  ctx.in_async = sym->is_async;
  ctx.return_type = interner_.void_type();
  ctx.file_path = file.file_path;
  Scope method_scope;
  ctx.scope = &method_scope;
  attribute_callable_body(file, sym, {p.param}, nullptr, p.body, false,
                          p.name, p.range, ctx);
}

void Sema::attribute_event_block(SemaFile& file, ClassDecl& cls,
                                 EventBlockDecl& eb) {
  Ctx ctx;
  ctx.unit = file.unit;
  ctx.cls = decl_symbol(&cls);
  ctx.file_path = file.file_path;
  attribute_event_block_ctx(ctx, cls.qualified_name, eb);
}

void Sema::attribute_event_block_ctx(
    Ctx& ctx, const std::string& class_qualified_name, EventBlockDecl& eb) {
  Scope scope;
  scope.parent = ctx.scope;
  Scope* saved = ctx.scope;
  ctx.scope = &scope;
  // Single exit: the lambda's early returns only leave the lambda,
  // so the caller's scope is always restored below.
  auto run = [&]() {
    if (eb.target == nullptr) {
    diags_.error("TD-F-301", "事件块须写出事件对象", eb.range,
                 ctx.file_path);
    return;
  }
  const Type* target_type = check_expr(eb.target, ctx);
  if (target_type == nullptr) return;
  const Type* base = target_type->nullable
                         ? target_type->non_nullable(interner_)
                         : target_type;
  const Symbol* target_cls =
      base->kind == TypeKind::Class
          ? table_.lookup_class(base->qualified_name)
          : nullptr;
  if (target_cls == nullptr) {
    diags_.error("TD-F-301",
                 "事件对象类型“" + target_type->to_string() +
                     "”上未找到事件“" + eb.event_name + "”",
                 eb.range, ctx.file_path);
    return;
  }
  // Base-chain lookup: the event may be declared on a base class
  // (@虚拟事件 on 活动, event block on 主窗口).
  int number = table_.event_number_in_chain(target_cls, eb.event_name);
  if (number == 0) {
    diags_.error("TD-F-301",
                 "类“" + target_cls->qualified_name + "”上未定义事件“" +
                     eb.event_name + "”",
                 eb.range, ctx.file_path);
    return;
  }
  eb.resolved_event_number = number;
  // Handler name: 类.对象.事件 (design §3.8 #2).
  std::string target_name = "对象";
  if (const auto* id = dynamic_cast<const IdentifierExpr*>(eb.target)) {
    target_name = id->name == "本对象" ? "对象" : id->name;
  } else if (const auto* fa =
                 dynamic_cast<const FieldAccessExpr*>(eb.target)) {
    target_name = fa->field;
  }
  eb.handler_qualified_name =
      class_qualified_name + "." + target_name + "." + eb.event_name;
  // Parameter / return compatibility with the definition event.
  std::vector<const Symbol*> defs =
      table_.lookup_member(target_cls, eb.event_name);
  const Symbol* def = nullptr;
  for (const Symbol* d : defs)
    // 第 3 段 W6：@虚拟事件的方法符号同样是定义事件（此前只认
    // DefineEventDecl 的 Event 符号，导致 @虚拟事件块的参数/返回
    // 兼容检查全跳过、ctx.return_type 为空——带返回值的事件块
    // （如 #网页脚本弹窗）写了返回也报 TD-F-308，事件不可用）。
    if (d->kind == SymbolKind::Event || d->is_virtual_event) def = d;
  if (def != nullptr) {
    if (eb.params.size() != def->signature.params.size()) {
      diags_.error("TD-F-302",
                   "事件块“" + eb.event_name + "”参数个数与定义事件不兼容",
                   eb.range, ctx.file_path);
      return;
    }
    const Type* def_ret = def->signature.return_type;
    const Type* eb_ret = nullptr;
    if (eb.return_type != nullptr) {
      eb_ret = checker_.resolve_type_ref(
          *eb.return_type,
          NameContext{ctx.unit, ctx.cls, nullptr, ctx.file_path});
    } else {
      eb_ret = interner_.void_type();
    }
    if (eb_ret != def_ret) {
      diags_.error("TD-F-302",
                   "事件块返回类型与定义事件不兼容（定义事件返回 " +
                       (def_ret != nullptr ? def_ret->to_string()
                                           : std::string("空")) +
                       "）",
                   eb.range, ctx.file_path);
      return;
    }
    ctx.return_type = eb_ret;
  }
  for (const Param& p : eb.params) {
    const Type* t =
        p.type != nullptr
            ? checker_.resolve_type_ref(
                  *p.type,
                  NameContext{ctx.unit, ctx.cls, nullptr, ctx.file_path})
            : nullptr;
    Symbol* psym = table_.add_local(p.name, SymbolKind::Param, t, p.range);
    scope.vars[p.name] = psym;
  }
  if (eb.body != nullptr) check_stmt(*eb.body, ctx);
  // 第 3 段 W6：带返回类型的事件（如 #网页脚本弹窗 返回 逻辑型）
  // 其事件块须有返回——运行时读处理块的返回值作判定（JsResult
  // 是否 confirm），缺返回会读到未定义值。TD-F-308（与方法同码）。
  // ctx.return_type 即上文的 eb_ret（定义事件存在时）；定义事件不
  // 存在时为 null，不检查（该错已另报）。
  if (eb.body != nullptr && ctx.return_type != nullptr &&
      ctx.return_type != interner_.void_type() &&
      !stmt_has_return(*eb.body)) {
    diags_.error("TD-F-308",
                 "事件块“" + eb.event_name + "”可能无返回值", eb.range,
                 ctx.file_path);
  }
  event_blocks_.push_back(EventBlockInfo{
      class_qualified_name, target_name, eb.event_name, number,
      eb.handler_qualified_name, eb.range});
  };
  // @code 匿名类/lambda 捕获跟踪（第 3 段 W3，与方法体同例）。
  JavaCaptureTracker captures;
  JavaCaptureTracker* saved_captures = ctx.java_captures;
  ctx.java_captures = &captures;
  run();
  java_capture_finish(ctx);
  ctx.java_captures = saved_captures;
  ctx.scope = saved;
}

void Sema::collect_subscriptions(SemaFile& file, ClassDecl& cls) {
  bool explicit_sub = false;
  SourceRange sub_range;
  // Find the range of the first explicit 订阅事件() statement.
  std::function<void(const AstStmt&)> find_range = [&](const AstStmt& s) {
    if (explicit_sub) return;
    if (dynamic_cast<const SubscribeEventStmt*>(&s) != nullptr) {
      explicit_sub = true;
      sub_range = s.range;
      return;
    }
    if (const auto* b = dynamic_cast<const BlockStmt*>(&s)) {
      for (const AstStmt* sub : b->stmts)
        if (sub != nullptr) find_range(*sub);
      return;
    }
    if (const auto* i = dynamic_cast<const IfStmt*>(&s)) {
      if (i->then_block != nullptr) find_range(*i->then_block);
      for (const auto& ei : i->else_ifs)
        if (ei.block != nullptr) find_range(*ei.block);
      if (i->else_block != nullptr) find_range(*i->else_block);
      return;
    }
    if (const auto* l = dynamic_cast<const LoopStmt*>(&s)) {
      if (l->body != nullptr) find_range(*l->body);
      return;
    }
    if (const auto* m = dynamic_cast<const MatchStmt*>(&s)) {
      for (const auto& arm : m->arms)
        if (arm.block != nullptr) find_range(*arm.block);
      if (m->else_block != nullptr) find_range(*m->else_block);
      return;
    }
  };
  for (AstNode* member : cls.members) {
    auto* m = dynamic_cast<MethodDecl*>(member);
    if (m == nullptr || m->body == nullptr) continue;
    if (stmt_has_subscribe(*m->body)) {
      find_range(*m->body);
      break;
    }
  }
  if (explicit_sub) {
    subscriptions_.push_back(
        SubscriptionInfo{cls.qualified_name, sub_range, false});
    return;
  }
  const EventBlockDecl* first_eb = nullptr;
  for (AstNode* member : cls.members) {
    if (auto* eb = dynamic_cast<EventBlockDecl*>(member)) {
      first_eb = eb;
      break;
    }
  }
  if (first_eb == nullptr) return;
  if (class_auto_subscribes(decl_symbol(&cls))) {
    subscriptions_.push_back(
        SubscriptionInfo{cls.qualified_name, cls.range, true});
    return;
  }
  diags_.error("TD-F-311",
               "事件块未订阅（该基础类不自动订阅，请显式写“订阅事件()”）",
               first_eb->range, file.file_path);
}

// ---------------------------------------------------------------------------
// Statements
// ---------------------------------------------------------------------------
void Sema::check_block(BlockStmt& block, Ctx& ctx) {
  Scope child;
  child.parent = ctx.scope;
  Scope* saved = ctx.scope;
  ctx.scope = &child;
  // @code 块（第 3 段 W4）：全为 Java 语句的块即一个 @code 块，其
  // return 归属同一合成方法；守卫在块内入栈收集器、出块时核对多
  // return 分支类型（TD-F-515）。嵌套的 Java 块（if/try 体）复用
  // 外层收集器（守卫见已有收集器即不入栈）；生命周期/匿名类体不
  // 进此分支（各自另行收集）。
  bool is_code_block = !block.stmts.empty();
  for (AstStmt* s : block.stmts) {
    if (s == nullptr || !is_java_stmt(*s)) {
      is_code_block = false;
      break;
    }
  }
  std::unique_ptr<SynthReturnsGuard> guard;
  if (is_code_block) guard = std::make_unique<SynthReturnsGuard>(*this, ctx);
  for (AstStmt* s : block.stmts)
    if (s != nullptr) check_stmt(*s, ctx);
  ctx.scope = saved;
}

void Sema::check_stmt(AstStmt& s, Ctx& ctx) {
  if (auto* b = dynamic_cast<BlockStmt*>(&s)) {
    check_block(*b, ctx);
    return;
  }
  if (auto* vd = dynamic_cast<VarDecl*>(&s)) {
    check_var_decl(*vd, ctx, false);
    return;
  }
  if (auto* cd = dynamic_cast<ConstDecl*>(&s)) {
    check_var_decl(*cd, ctx, true);
    return;
  }
  if (auto* es = dynamic_cast<ExprStmt*>(&s)) {
    if (es->expr != nullptr) check_expr(es->expr, ctx);
    return;
  }
  if (auto* rs = dynamic_cast<ReturnStmt*>(&s)) {
    if (rs->expr == nullptr) {
      // 无值 返回 只许在 T = `空` 时（设计稿 §4.4；否则 TD-F-308）。
      if (ctx.return_type != nullptr &&
          ctx.return_type != interner_.void_type()) {
        diags_.error("TD-F-308",
                     "方法须返回一个值（返回类型 " +
                         ctx.return_type->to_string() + "）",
                     s.range, ctx.file_path);
      }
      return;
    }
    // 第 4 阶段 C2：TD-F-306“异步方法返回值”用点退役——异步方法
    // 的 返回 值 使任务以值完成（设计稿 §4.4 / S4-N4），沿用
    // 普通方法同路检查（值类型不符报 TD-F-302，见
    // test_async_return_wrong_type_302 的偏离说明）。
    // 第 4 阶段 C9 (D-68)：方法返回类型即返回表达式的期望类型
    // （如 返回 请求权限(...) 按返回类型决议重载）。
    const Type* saved_expected = ctx.expected_type;
    bool saved_expected_task = ctx.expected_task;
    ctx.expected_type = ctx.return_type;
    ctx.expected_task = false;
    const Type* t = check_expr(rs->expr, ctx);
    ctx.expected_type = saved_expected;
    ctx.expected_task = saved_expected_task;
    if (t == nullptr) return;
    if (ctx.return_type == nullptr ||
        ctx.return_type == interner_.void_type()) {
      diags_.error("TD-F-308", "无返回类型的方法内出现带值“返回”",
                   s.range, ctx.file_path);
      return;
    }
    std::optional<Conversion> conv = checker_.check_assignable(
        t, ctx.return_type, rs->expr->range, ctx.file_path,
        dynamic_cast<const NullLiteral*>(rs->expr) != nullptr);
    if (conv.has_value()) {
      rs->expr->conversion_step = static_cast<int>(conv->step);
      set_expr_converter(rs->expr, conv->converter);
    }
    return;
  }
  if (auto* fs = dynamic_cast<FailStmt*>(&s)) {
    // 第 4 阶段 C2：失败(错误码, 信息)（设计稿 §4.5 / S4-N5）。
    // 只许在异步方法内，否则 TD-F-520；错误码 < 0 同样 TD-F-520；
    // 实参类型不符复用 TD-F-302（与调用实参同口径）。
    if (!ctx.in_async) {
      diags_.error(kCoroDiagFailMisuse, "“失败”只能出现在异步方法内",
                   s.range, ctx.file_path);
      return;
    }
    if (fs->code != nullptr) {
      const Type* ct = check_expr(fs->code, ctx);
      if (ct != nullptr) {
        checker_.check_assignable(ct, interner_.int32_type(),
                                  fs->code->range, ctx.file_path);
        int64_t code_value = 0;
        if (const_int_value(fs->code, code_value) && code_value < 0) {
          diags_.error(kCoroDiagFailMisuse,
                       "“失败”的错误码须为非负整数（实际 " +
                           std::to_string(code_value) + "）",
                       fs->code->range, ctx.file_path);
        }
      }
    }
    if (fs->message != nullptr) {
      const Type* mt = check_expr(fs->message, ctx);
      if (mt != nullptr) {
        checker_.check_assignable(mt, interner_.text_type(),
                                  fs->message->range, ctx.file_path);
      }
    }
    return;
  }
  if (auto* is = dynamic_cast<IfStmt*>(&s)) {
    auto check_bool = [&](AstExpr* cond, const char* what) {
      if (cond == nullptr) return;
      // 第 4 阶段 C9 (D-68)：条件期望 逻辑型（如 如果 请求权限(...) 则
      // 取事件形态）。
      const Type* saved_expected = ctx.expected_type;
      bool saved_expected_task = ctx.expected_task;
      ctx.expected_type = interner_.bool_type();
      ctx.expected_task = false;
      const Type* t = check_expr(cond, ctx);
      ctx.expected_type = saved_expected;
      ctx.expected_task = saved_expected_task;
      if (t != nullptr) {
        const Type* base = t->nullable ? t->non_nullable(interner_) : t;
        if (base->kind != TypeKind::Bool) {
          diags_.error("TD-F-302", std::string(what) + "须为逻辑型",
                       cond->range, ctx.file_path);
        }
      }
    };
    check_bool(is->cond, "如果条件");
    if (is->then_block != nullptr) check_stmt(*is->then_block, ctx);
    for (auto& ei : is->else_ifs) {
      check_bool(ei.cond, "否则条件");
      if (ei.block != nullptr) check_stmt(*ei.block, ctx);
    }
    if (is->else_block != nullptr) check_stmt(*is->else_block, ctx);
    return;
  }
  if (auto* ms = dynamic_cast<MatchStmt*>(&s)) {
    const Type* scrut = nullptr;
    if (ms->scrutinee != nullptr) scrut = check_expr(ms->scrutinee, ctx);
    for (auto& arm : ms->arms) {
      for (AstExpr* pat : arm.patterns) {
        if (pat == nullptr) continue;
        const Type* pt = check_expr(pat, ctx);
        if (scrut != nullptr && pt != nullptr) {
          checker_.binary_result("==", scrut, pt, pat->range,
                                 ctx.file_path);
        }
      }
      if (arm.block != nullptr) check_stmt(*arm.block, ctx);
    }
    if (ms->else_block != nullptr) check_stmt(*ms->else_block, ctx);
    return;
  }
  if (auto* ls = dynamic_cast<LoopStmt*>(&s)) {
    Scope loop_scope;
    loop_scope.parent = ctx.scope;
    Scope* saved = ctx.scope;
    ctx.scope = &loop_scope;
    ctx.loop_depth += 1;
    switch (ls->kind) {
      case LoopKind::Count: {
        Symbol* vsym = table_.add_local(ls->var_name, SymbolKind::LocalVar,
                                        interner_.int32_type(), s.range);
        loop_scope.vars[ls->var_name] = vsym;
        auto check_num = [&](AstExpr* e) {
          if (e == nullptr) return;
          const Type* t = check_expr(e, ctx);
          if (t != nullptr)
            checker_.check_assignable(t, interner_.int32_type(), e->range,
                                      ctx.file_path);
        };
        check_num(ls->start);
        check_num(ls->end);
        check_num(ls->step);
        break;
      }
      case LoopKind::Iter: {
        const Type* src = nullptr;
        if (ls->source != nullptr) src = check_expr(ls->source, ctx);
        const Type* item = interner_.object_type();
        if (src != nullptr) {
          const Type* base =
              src->nullable ? src->non_nullable(interner_) : src;
          if (base->kind == TypeKind::Array) {
            item = base->element;
          } else if (base->kind == TypeKind::Class) {
            // Collection class: item type from its `[]` read overload.
            const Symbol* cls = table_.lookup_class(base->qualified_name);
            if (cls != nullptr) {
              for (const Symbol* m : table_.lookup_member(cls, "[]")) {
                if (!m->signature.params.empty() &&
                    m->signature.return_type != nullptr)
                  item = m->signature.return_type;
              }
            }
            if (item == interner_.object_type()) {
              // Fall back: generic single-arg collection, e.g. 集合<T>.
              if (!base->generic_args.empty())
                item = base->generic_args[0];
            }
          } else {
            diags_.error("TD-F-302",
                         "循环遍历源须为数组或集合（实际 " +
                             src->to_string() + "）",
                         ls->source->range, ctx.file_path);
          }
        }
        Symbol* vsym = table_.add_local(ls->item_name, SymbolKind::LocalVar,
                                        item, s.range);
        loop_scope.vars[ls->item_name] = vsym;
        break;
      }
      case LoopKind::KeyValue: {
        const Type* src = nullptr;
        if (ls->source != nullptr) src = check_expr(ls->source, ctx);
        const Type* key = interner_.object_type();
        const Type* value = interner_.object_type();
        if (src != nullptr) {
          const Type* base =
              src->nullable ? src->non_nullable(interner_) : src;
          if (base->kind == TypeKind::Class &&
              base->generic_args.size() >= 2) {
            key = base->generic_args[0];
            value = base->generic_args[1];
          }
        }
        Symbol* ksym = table_.add_local(ls->key_name, SymbolKind::LocalVar,
                                        key, s.range);
        Symbol* vsym = table_.add_local(ls->value_name, SymbolKind::LocalVar,
                                        value, s.range);
        loop_scope.vars[ls->key_name] = ksym;
        loop_scope.vars[ls->value_name] = vsym;
        break;
      }
      case LoopKind::Cond: {
        if (ls->cond != nullptr) {
          // 第 4 阶段 C9 (D-68)：循环条件期望 逻辑型（同 如果条件）。
          const Type* saved_expected = ctx.expected_type;
          bool saved_expected_task = ctx.expected_task;
          ctx.expected_type = interner_.bool_type();
          ctx.expected_task = false;
          const Type* t = check_expr(ls->cond, ctx);
          ctx.expected_type = saved_expected;
          ctx.expected_task = saved_expected_task;
          if (t != nullptr) {
            const Type* base =
                t->nullable ? t->non_nullable(interner_) : t;
            if (base->kind != TypeKind::Bool) {
              diags_.error("TD-F-302", "循环条件须为逻辑型",
                           ls->cond->range, ctx.file_path);
            }
          }
        }
        break;
      }
    }
    if (ls->body != nullptr) check_stmt(*ls->body, ctx);
    ctx.loop_depth -= 1;
    ctx.scope = saved;
    return;
  }
  if (dynamic_cast<BreakStmt*>(&s) != nullptr ||
      dynamic_cast<ContinueStmt*>(&s) != nullptr) {
    if (ctx.loop_depth == 0) {
      diags_.error("TD-F-309",
                   dynamic_cast<BreakStmt*>(&s) != nullptr
                       ? "“退出循环”只能在循环内使用"
                       : "“跳过循环”只能在循环内使用",
                   s.range, ctx.file_path);
    }
    return;
  }
  if (dynamic_cast<SubscribeEventStmt*>(&s) != nullptr) {
    return;  // arity is a parser concern; collection in collect_subscriptions
  }
  if (auto* cs = dynamic_cast<CodeStmt*>(&s)) {
    CodeBContext cctx;
    cctx.current_class = ctx.cls;
    cctx.current_method = ctx.method;
    cctx.in_static_method =
        ctx.method != nullptr && ctx.method->is_static;
    cctx.file_path = ctx.file_path;
    cctx.main_package = main_package_;
    cctx.source_path = ctx.file_path;
    cctx.compile_time = compile_time_;
    code_resolver_.resolve(*cs, cctx);
    return;
  }
  // ---- @code Java 子集（第 3 段 W2/W3）----
  // Java 语句在解析期已由 code_a 产出对应节点；sema 在此做结构与
  // 类型检查（W2：try/throw/局部变量；W3：匿名类/lambda/生命周期）。
  if (auto* jt = dynamic_cast<JavaTryStmt*>(&s)) {
    SynthReturnsGuard guard(*this, ctx);
    check_java_try(*jt, ctx);
    return;
  }
  if (auto* jth = dynamic_cast<JavaThrowStmt*>(&s)) {
    check_java_throw(*jth, ctx);
    return;
  }
  if (auto* jvd = dynamic_cast<JavaVarDecl*>(&s)) {
    check_java_var_decl(*jvd, ctx);
    return;
  }
  if (auto* jes = dynamic_cast<JavaExprStmt*>(&s)) {
    if (jes->expr != nullptr) check_java_expr(jes->expr, ctx);
    return;
  }
  if (auto* jrs = dynamic_cast<JavaReturnStmt*>(&s)) {
    // @code 块的返回类型是合成方法的返回类型（W4），与外层结绳方法
    // 的返回类型无关，故不做 TD-F-308 检查；只检查返回表达式。
    // 孤立的 return（单条 @code 块）由守卫入栈收集器；块内 return
    // 复用外层收集器。生命周期体内带值 return 报 TD-F-511。
    SynthReturnsGuard guard(*this, ctx);
    if (ctx.in_lifecycle_body && jrs->expr != nullptr) {
      diags_.error("TD-F-511",
                   "生命周期方法返回类型须为 void，体内不得带值返回",
                   s.range, ctx.file_path);
      return;
    }
    if (jrs->expr == nullptr) {
      // `return;` 记 void，参与 TD-F-515 比较。
      if (ctx.java_synth_returns != nullptr) {
        ctx.java_synth_returns->saw_bare_return = true;
        ctx.java_synth_returns->returns.push_back(
            {interner_.void_type(), s.range});
      }
      return;
    }
    const Type* t = check_java_expr(jrs->expr, ctx);
    if (t == nullptr) return;
    if (ctx.java_synth_returns != nullptr) {
      // null 字面量不约束返回类型（可赋给任意引用类型）。
      if (dynamic_cast<const NullLiteral*>(jrs->expr) != nullptr) {
        ctx.java_synth_returns->saw_null_return = true;
      } else {
        ctx.java_synth_returns->returns.push_back({t, s.range});
      }
    }
    return;
  }
  if (auto* jis = dynamic_cast<JavaIfStmt*>(&s)) {
    SynthReturnsGuard guard(*this, ctx);
    auto check_bool = [&](AstExpr* cond, const char* what) {
      if (cond == nullptr) return;
      const Type* t = check_java_expr(cond, ctx);
      if (t != nullptr) {
        const Type* base = t->nullable ? t->non_nullable(interner_) : t;
        if (base->kind != TypeKind::Bool) {
          diags_.error("TD-F-302", std::string(what) + "须为逻辑型",
                       cond->range, ctx.file_path);
        }
      }
    };
    check_bool(jis->cond, "如果条件");
    if (jis->then_block != nullptr) check_stmt(*jis->then_block, ctx);
    for (auto& ei : jis->else_ifs) {
      check_bool(ei.cond, "否则条件");
      if (ei.block != nullptr) check_stmt(*ei.block, ctx);
    }
    if (jis->else_block != nullptr) check_stmt(*jis->else_block, ctx);
    return;
  }
  if (auto* jfs = dynamic_cast<JavaForStmt*>(&s)) {
    SynthReturnsGuard guard(*this, ctx);
    Scope loop_scope;
    loop_scope.parent = ctx.scope;
    Scope* saved = ctx.scope;
    ctx.scope = &loop_scope;
    ctx.loop_depth += 1;
    if (jfs->is_enhanced) {
      if (jfs->enhanced_var != nullptr)
        check_java_var_decl(*jfs->enhanced_var, ctx);
      if (jfs->iterable != nullptr) check_java_expr(jfs->iterable, ctx);
    } else {
      for (AstStmt* init : jfs->inits)
        if (init != nullptr) check_stmt(*init, ctx);
      if (jfs->cond != nullptr) {
        const Type* t = check_java_expr(jfs->cond, ctx);
        if (t != nullptr) {
          const Type* base = t->nullable ? t->non_nullable(interner_) : t;
          if (base->kind != TypeKind::Bool) {
            diags_.error("TD-F-302", "循环条件须为逻辑型", jfs->cond->range,
                         ctx.file_path);
          }
        }
      }
      for (AstStmt* upd : jfs->updates)
        if (upd != nullptr) check_stmt(*upd, ctx);
    }
    if (jfs->body != nullptr) check_stmt(*jfs->body, ctx);
    ctx.loop_depth -= 1;
    ctx.scope = saved;
    return;
  }
  if (auto* jws = dynamic_cast<JavaWhileStmt*>(&s)) {
    SynthReturnsGuard guard(*this, ctx);
    if (jws->cond != nullptr) {
      const Type* t = check_java_expr(jws->cond, ctx);
      if (t != nullptr) {
        const Type* base = t->nullable ? t->non_nullable(interner_) : t;
        if (base->kind != TypeKind::Bool) {
          diags_.error("TD-F-302", "循环条件须为逻辑型", jws->cond->range,
                       ctx.file_path);
        }
      }
    }
    ctx.loop_depth += 1;
    if (jws->body != nullptr) check_stmt(*jws->body, ctx);
    ctx.loop_depth -= 1;
    return;
  }
  if (auto* jdws = dynamic_cast<JavaDoWhileStmt*>(&s)) {
    SynthReturnsGuard guard(*this, ctx);
    ctx.loop_depth += 1;
    if (jdws->body != nullptr) check_stmt(*jdws->body, ctx);
    ctx.loop_depth -= 1;
    if (jdws->cond != nullptr) {
      const Type* t = check_java_expr(jdws->cond, ctx);
      if (t != nullptr) {
        const Type* base = t->nullable ? t->non_nullable(interner_) : t;
        if (base->kind != TypeKind::Bool) {
          diags_.error("TD-F-302", "循环条件须为逻辑型", jdws->cond->range,
                       ctx.file_path);
        }
      }
    }
    return;
  }
  if (dynamic_cast<JavaBreakStmt*>(&s) != nullptr ||
      dynamic_cast<JavaContinueStmt*>(&s) != nullptr) {
    // 循环内外由解析期按 loop_depth_ 判定（TD-F-201），sema 不重查。
    return;
  }
  if (auto* lm = dynamic_cast<JavaLifecycleMethod*>(&s)) {
    // 方法体 @code 块内的生命周期方法（第 3 段 W3）：归属看类不看位置
    // （parser 金例即此形态）；类体 @code 块由 attribute_class 处理。
    check_java_lifecycle(*lm, ctx);
    return;
  }
  if (dynamic_cast<EventBlockDecl*>(&s) != nullptr) {
    // Event block inside a method body (stage-2 §4 item 2, S2-N25):
    // a compile-time error, not a silent drop. A method returns and
    // unregisters, so an asynchronously delivered event could never
    // reach a local subscription; the block belongs in the class
    // body. The HIR silent-drop branch is deleted with this.
    diags_.error("TD-F-312",
                 "事件块只许出现在类体，请把事件块移到类体",
                 s.range, ctx.file_path);
    return;
  }
}

// Local variable / constant declaration statement.
void Sema::check_var_decl(AstStmt& s, Ctx& ctx, bool is_const) {
  std::string name;
  TypeRef* declared_ref = nullptr;
  AstExpr* init = nullptr;
  if (auto* v = dynamic_cast<VarDecl*>(&s)) {
    name = v->name;
    declared_ref = v->type;
    init = v->init;
  } else if (auto* c = dynamic_cast<ConstDecl*>(&s)) {
    name = c->name;
    declared_ref = c->type;
    init = c->init;
  } else {
    return;
  }
  if (is_keyword_name(name)) {
    diags_.error("TD-F-301",
                 "关键字不可用作标识符“" + name + "”", s.range,
                 ctx.file_path);
    return;
  }
  // W8：R 是资源命名空间，不可作变量名。
  if (check_resource_namespace_name(name, s.range, ctx.file_path)) return;
  const Type* declared = nullptr;
  if (declared_ref != nullptr) {
    NameContext nctx{ctx.unit, ctx.cls, ctx.scope, ctx.file_path};
    declared = checker_.resolve_type_ref(*declared_ref, nctx);
    if (declared == nullptr) return;
  }
  const Type* init_type = nullptr;
  if (init != nullptr) {
    // 第 4 阶段 C9 (D-68)：声明类型即初值表达式的期望类型（同名同参
    // 不同返回的重载据此决议，如 变量 b: 逻辑型 = 请求权限(...) 取
    // 事件形态）；无声明类型时不置位（由初值类型推断）。
    const Type* saved_expected = ctx.expected_type;
    bool saved_expected_task = ctx.expected_task;
    ctx.expected_type = declared;
    ctx.expected_task = false;
    init_type = check_expr(init, ctx);
    ctx.expected_type = saved_expected;
    ctx.expected_task = saved_expected_task;
  }
  const Type* var_type = declared;
  if (var_type == nullptr) {
    if (init_type == nullptr) {
      diags_.error("TD-F-302",
                   "变量“" + name +
                       "”无显式类型又无初始化表达式，无法推断类型",
                   s.range, ctx.file_path);
      return;
    }
    var_type = init_type;
    if (auto* v = dynamic_cast<VarDecl*>(&s)) set_decl_type(v, var_type);
    else if (auto* c = dynamic_cast<ConstDecl*>(&s))
      set_decl_type(c, var_type);
  } else if (init_type != nullptr) {
    if (dynamic_cast<const TupleExpr*>(init) != nullptr &&
        var_type->kind == TypeKind::Class) {
      // Step 6: tuple construction.
      const auto* tup = dynamic_cast<const TupleExpr*>(init);
      const Symbol* conv = checker_.conversions().find_tuple_construct(
          init_type, var_type, tup->elements.size());
      if (conv != nullptr) {
        init->conversion_step =
            static_cast<int>(ConversionStep::TupleConstruct);
        set_expr_converter(init, conv);
      } else {
        checker_.check_assignable(init_type, var_type, init->range,
                                  ctx.file_path);
      }
    } else {
      std::optional<Conversion> conv = checker_.check_assignable(
          init_type, var_type, init->range, ctx.file_path,
          dynamic_cast<const NullLiteral*>(init) != nullptr);
      if (conv.has_value()) {
        init->conversion_step = static_cast<int>(conv->step);
        set_expr_converter(init, conv->converter);
      }
    }
  }
  if (ctx.scope != nullptr) {
    if (ctx.scope->vars.count(name) != 0) {
      diags_.error("TD-F-301",
                   "重复定义“" + name + "”", s.range, ctx.file_path);
      return;
    }
    Symbol* vsym = table_.add_local(
        name, is_const ? SymbolKind::Const : SymbolKind::LocalVar,
        var_type, s.range);
    vsym->is_const = is_const;
    ctx.scope->vars[name] = vsym;
  }
}

// ---------------------------------------------------------------------------
// @code Java 子集检查（第 3 段 W2：try/throw/局部变量；W3：匿名类/lambda/
// 生命周期覆写）
// ---------------------------------------------------------------------------

CodeBContext Sema::code_ctx_for(Ctx& ctx) {
  CodeBContext cctx;
  cctx.current_class = ctx.cls;
  cctx.current_method = ctx.method;
  cctx.in_static_method =
      ctx.method != nullptr && ctx.method->is_static;
  cctx.file_path = ctx.file_path;
  cctx.main_package = main_package_;
  cctx.source_path = ctx.file_path;
  cctx.compile_time = compile_time_;
  cctx.catch_exception_binary = ctx.java_catch_exception;
  cctx.catch_var_name = ctx.java_catch_var;
  cctx.catch_is_multi = ctx.java_catch_multi;
  // A 形态 Java 上下文（第 3 段 W4）：#名称 可解析到包围方法的局部
  // 变量/参数（Java 遮挡规则）；生命周期体内包围局部不可引用。
  cctx.java_context = true;
  cctx.scope = ctx.scope;
  cctx.lifecycle_scope = ctx.java_lifecycle_scope;
  cctx.in_anon_body = ctx.java_anon_depth > 0;
  return cctx;
}

namespace {
// Java primitive type name -> Tiecode type (design §3.2 数值提升：
// Java byte/short/char 在 Tiecode 类型系里无独立形态，分别取最接近
// 的 u8 / i32 / i32；String 取文本型）。
const Type* java_primitive_type(const std::string& name,
                                TypeInterner& interner) {
  if (name == "boolean") return interner.bool_type();
  if (name == "byte") return interner.uint8_type();
  if (name == "short" || name == "char" || name == "int")
    return interner.int32_type();
  if (name == "long") return interner.int64_type();
  if (name == "float") return interner.float32_type();
  if (name == "double") return interner.float64_type();
  if (name == "void") return interner.void_type();
  if (name == "String") return interner.text_type();
  return nullptr;
}
bool is_java_primitive_name(const std::string& name) {
  return name == "boolean" || name == "byte" || name == "short" ||
         name == "char" || name == "int" || name == "long" ||
         name == "float" || name == "double" || name == "void" ||
         name == "String";
}
// JVM descriptor (field type, or the return type of a method descriptor)
// -> Tiecode type. Only the shapes the binding table carries.
const Type* descriptor_type(const std::string& desc,
                            TypeInterner& interner) {
  if (desc.empty()) return nullptr;
  switch (desc[0]) {
    case 'V': return interner.void_type();
    case 'Z': return interner.bool_type();
    case 'B': return interner.uint8_type();
    case 'S': case 'C': case 'I': return interner.int32_type();
    case 'J': return interner.int64_type();
    case 'F': return interner.float32_type();
    case 'D': return interner.float64_type();
    case 'L': {
      size_t semi = desc.find(';');
      if (semi == std::string::npos) return nullptr;
      std::string binary = desc.substr(1, semi - 1);
      if (binary == "java/lang/String") return interner.text_type();
      std::string dotted = binary;
      std::replace(dotted.begin(), dotted.end(), '/', '.');
      return interner.class_type(dotted);
    }
    case '[': {
      const Type* elem = descriptor_type(desc.substr(1), interner);
      return elem != nullptr ? interner.array_of(elem) : nullptr;
    }
    default: return nullptr;
  }
}
const Type* descriptor_return_type(const std::string& descriptor,
                                   TypeInterner& interner) {
  size_t close = descriptor.rfind(')');
  if (close == std::string::npos || close + 1 >= descriptor.size())
    return nullptr;
  return descriptor_type(descriptor.substr(close + 1), interner);
}
}  // namespace

const ClassRecord* Sema::resolve_java_type_name(const std::string& name,
                                                bool* ambiguous) {
  if (ambiguous != nullptr) *ambiguous = false;
  // Binary ("a/b/C") or dotted ("a.b.C") name first; find_class also
  // covers .d.t Chinese names through the reverse index.
  std::string slashed = name;
  std::replace(slashed.begin(), slashed.end(), '.', '/');
  if (const ClassRecord* rec = bindings_.find_class(slashed)) return rec;
  // D-INT-94：嵌套类点号拼写（`android.view.WindowInsets.Type` →
  // `android/view/WindowInsets$Type`）。逐段试 `$`：末段、末两段……
  // 首个命中的即取。须在短名扫描之前，否则短名 `Type` 会在重名时
  // 误取（如 java.lang.reflect.Type）或报歧义。
  std::vector<size_t> dots;
  for (size_t i = 0; i < name.size(); ++i)
    if (name[i] == '.') dots.push_back(i);
  for (size_t k = 1; k <= dots.size(); ++k) {
    std::string cand = name;
    for (size_t j = 0; j < dots.size(); ++j)
      cand[dots[j]] = (j >= dots.size() - k) ? '$' : '/';
    if (const ClassRecord* rec = bindings_.find_class(cand)) return rec;
  }
  // Simple name: scan by last segment. java/lang/* wins on ties
  // (Java's implicit java.lang import); other ties are ambiguous.
  std::string simple = name;
  size_t slash = simple.rfind('/');
  if (slash != std::string::npos) simple = simple.substr(slash + 1);
  size_t dot = simple.rfind('.');
  if (dot != std::string::npos) simple = simple.substr(dot + 1);
  const ClassRecord* found = nullptr;
  bool found_java_lang = false;
  int count = 0;
  for (const ClassRecord& rec : bindings_.classes()) {
    std::string last = rec.binary_name;
    size_t s = last.rfind('/');
    if (s != std::string::npos) last = last.substr(s + 1);
    // Inner classes: the binary last segment is "Outer$Inner" but the
    // simple name is "Inner" (the binding table strips the '$' prefix);
    // both spellings must match, so `new View.OnClickListener()` (the
    // corpus's dominant anon-class form) resolves (第 3 段 W3).
    if (last != simple && rec.simple_name != simple) continue;
    ++count;
    bool is_java_lang = rec.binary_name.rfind("java/lang/", 0) == 0;
    if (found == nullptr || (is_java_lang && !found_java_lang)) {
      found = &rec;
      found_java_lang = is_java_lang;
    }
  }
  if (count == 0) return nullptr;
  if (count > 1 && !found_java_lang) {
    if (ambiguous != nullptr) *ambiguous = true;
    return nullptr;
  }
  return found;
}

const Type* Sema::java_type_from_name(const std::string& name) {
  if (const Type* prim = java_primitive_type(name, interner_))
    return prim;
  if (const ClassRecord* rec = resolve_java_type_name(name, nullptr)) {
    std::string dotted = rec->binary_name;
    std::replace(dotted.begin(), dotted.end(), '/', '.');
    return interner_.class_type(dotted);
  }
  if (const Symbol* cls = table_.lookup_class(name)) return cls->type;
  return nullptr;
}

// D-INT-94：把一条字段访问链按 Java 类名试解。
// `android.view.WindowInsets.Type.statusBars()` 的接收者链
// `android.view.WindowInsets.Type` 须解析为嵌套类
// android/view/WindowInsets$Type。既有路径只认裸类名（Math），
// 点号链会一路递归到最左 `android`，按结绳标识符报 TD-F-301，
// 故在此先把整条链按类名试解。逐段试 `$`：`A.B.Outer.Inner` →
// `A/B/Outer/Inner`（顶级）、`A/B/Outer$Inner`（一层嵌套）、
// `A/B$Outer$Inner`（两层）……首个命中的即取。首段若是作用域内
// 局部/参数或当前类成员，是字段访问不是类名，不试（避免把同名
// 变量误认成类）。未命中返回 nullptr，不报诊断。
const Type* Sema::try_resolve_java_class_chain(const FieldAccessExpr& e,
                                               Ctx& ctx) {
  std::vector<std::string> parts;
  const AstExpr* cur = &e;
  while (true) {
    if (auto* f = dynamic_cast<const FieldAccessExpr*>(cur)) {
      parts.push_back(f->field);
      cur = f->object;
    } else if (auto* id = dynamic_cast<const IdentifierExpr*>(cur)) {
      parts.push_back(id->name);
      break;
    } else {
      return nullptr;
    }
  }
  std::reverse(parts.begin(), parts.end());
  if (parts.size() < 2) return nullptr;  // 裸名走既有路径
  const std::string& first = parts[0];
  if (ctx.scope != nullptr && ctx.scope->find_local(first) != nullptr)
    return nullptr;
  if (ctx.cls != nullptr &&
      !table_.lookup_member(ctx.cls, first).empty())
    return nullptr;
  std::string dotted;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i != 0) dotted += ".";
    dotted += parts[i];
  }
  std::vector<size_t> dots;
  for (size_t i = 0; i < dotted.size(); ++i)
    if (dotted[i] == '.') dots.push_back(i);
  for (size_t k = 0; k <= dots.size(); ++k) {
    std::string cand = dotted;
    for (size_t j = 0; j < dots.size(); ++j)
      cand[dots[j]] = (j >= dots.size() - k) ? '$' : '/';
    if (const ClassRecord* rec = bindings_.find_class(cand)) {
      std::string d = rec->binary_name;
      std::replace(d.begin(), d.end(), '/', '.');
      return interner_.class_type(d);
    }
  }
  return nullptr;
}

// Resolve a Java TypeRef (possibly an array: `T[]` / `T[N]`) to a
// Tiecode type; nullptr when unresolvable (no diagnostic here).
const Type* java_type_from_ref(Sema& sema, TypeInterner& interner,
                               const TypeRef* ref) {
  if (ref == nullptr) return nullptr;
  if (ref->array_element != nullptr) {
    const Type* elem = java_type_from_ref(sema, interner, ref->array_element);
    if (elem == nullptr) return nullptr;
    return interner.array_of(elem);
  }
  if (ref->is_empty) return interner.void_type();
  return sema.java_type_from_name(ref->name);
}

void Sema::check_java_var_decl(JavaVarDecl& d, Ctx& ctx) {
  // W8：R 是资源命名空间，不可作 @code 局部变量名。
  if (check_resource_namespace_name(d.name, d.range, ctx.file_path)) return;
  // The declared type is resolved first: a lambda initializer needs it
  // as its target interface (第 3 段 W3).
  const Type* var_type = nullptr;
  if (!d.is_var && d.type != nullptr) {
    var_type = java_type_from_ref(*this, interner_, d.type);
    if (var_type == nullptr) {
      // Fall back to the Tiecode type resolver (a @code local may be
      // declared with a Tiecode type name).
      NameContext nctx{ctx.unit, ctx.cls, ctx.scope, ctx.file_path};
      var_type = checker_.resolve_type_ref(*d.type, nctx);
    }
    if (var_type == nullptr) {
      diags_.error("TD-F-301", "未找到类型“" + d.type->name + "”", d.range,
                   ctx.file_path);
      // Still check the init (for #ref resolution) with no lambda target.
      if (d.init != nullptr) (void)check_java_expr(d.init, ctx);
      return;
    }
  }
  const Type* init_type = nullptr;
  if (d.init != nullptr) {
    if (auto* lam = dynamic_cast<JavaLambdaExpr*>(d.init)) {
      init_type = check_java_lambda(*lam, ctx, var_type);
    } else {
      init_type = check_java_expr(d.init, ctx);
    }
  }
  if (d.is_var) {
    if (d.init == nullptr) {
      // 解析期已报 TD-F-512；sema 不再重复报。
      return;
    }
    if (init_type == nullptr) {
      // A lambda init already reported TD-F-510 (no target to infer
      // from); do not add a second error (TD-F-512) for the same failure.
      if (dynamic_cast<JavaLambdaExpr*>(d.init) == nullptr) {
        diags_.error("TD-F-512",
                     "var 声明“" + d.name +
                         "”无法从初始化表达式推断类型",
                     d.range, ctx.file_path);
      }
      return;
    }
    var_type = init_type;
  } else if (d.type != nullptr) {
    if (init_type != nullptr) {
      checker_.check_assignable(init_type, var_type, d.init->range,
                                ctx.file_path);
    }
  } else {
    return;  // no type and not var: the parser rejects this shape.
  }
  if (ctx.scope != nullptr) {
    if (ctx.scope->vars.count(d.name) != 0) {
      diags_.error("TD-F-301", "重复定义“" + d.name + "”", d.range,
                   ctx.file_path);
      return;
    }
    Symbol* vsym = table_.add_local(d.name, SymbolKind::LocalVar, var_type,
                                    d.range);
    ctx.scope->vars[d.name] = vsym;
  }
}

// Resolve one catch type name to its binary name; reports TD-F-514 on
// failure (unresolvable / ambiguous / not an exception type).
bool resolve_catch_type(Sema& sema, const BindingTable& bindings,
                        const std::string& name, const SourceRange& range,
                        const std::string& file_path, Diagnostics& diags,
                        std::string* binary_out) {
  bool ambiguous = false;
  const ClassRecord* rec = sema.resolve_java_type_name(name, &ambiguous);
  if (rec == nullptr) {
    if (ambiguous) {
      diags.error("TD-F-514",
                  "catch 类型“" + name + "”歧义（多个类同名，请写全限定名）",
                  range, file_path);
    } else {
      diags.error("TD-F-514",
                  "catch 类型“" + name + "”未在绑定表登记", range, file_path);
    }
    return false;
  }
  if (!bindings.is_exception_type(rec->binary_name)) {
    diags.error("TD-F-514",
                "catch 类型“" + name + "”不是异常类型（须为 "
                "java/lang/Throwable 的子类）",
                range, file_path);
    return false;
  }
  if (binary_out != nullptr) *binary_out = rec->binary_name;
  return true;
}

void Sema::check_java_try(JavaTryStmt& t, Ctx& ctx) {
  if (t.try_block != nullptr) check_stmt(*t.try_block, ctx);
  // Earlier catch types, in source order (for the TD-F-513 check).
  std::vector<std::string> earlier;
  for (auto& clause : t.catches) {
    std::vector<std::string> clause_binaries;
    bool clause_ok = true;
    for (TypeRef* type_ref : clause.types) {
      if (type_ref == nullptr) continue;
      std::string binary;
      if (!resolve_catch_type(*this, bindings_, type_ref->name,
                              type_ref->range, ctx.file_path, diags_,
                              &binary)) {
        clause_ok = false;
        // Keep the parallel list aligned with clause.types (empty =
        // unresolved; sema already reported, HIR never runs on error).
        clause_binaries.push_back("");
        continue;
      }
      clause_binaries.push_back(binary);
    }
    // Record the resolved binary names for HIR (parallel to
    // clause.types); failed entries stay empty.
    clause.type_binaries = clause_binaries;
    if (clause_ok) {
      // Duplicate type inside one multi-catch `A | A e` is an error in
      // Java as well (a type cannot appear twice).
      for (size_t i = 0; i < clause_binaries.size(); ++i) {
        for (size_t j = i + 1; j < clause_binaries.size(); ++j) {
          if (clause_binaries[i] == clause_binaries[j]) {
            diags_.error("TD-F-513",
                         "多类型 catch 中类型“" + clause_binaries[i] +
                             "”重复出现",
                         clause.range, ctx.file_path);
          }
        }
      }
      // Unreachable catch (TD-F-513): a catch type that is the same as,
      // or a subtype of, an earlier catch type can never match (Java
      // semantics: the first matching catch wins).
      for (const std::string& binary : clause_binaries) {
        for (const std::string& prev : earlier) {
          if (binary == prev || bindings_.is_subtype_of(binary, prev)) {
            diags_.error("TD-F-513",
                         "不可达的 catch：类型“" + binary +
                             "”是前面 catch 类型“" + prev +
                             "”的子类型（首个匹配的 catch 胜出）",
                         clause.range, ctx.file_path);
            break;
          }
        }
        // Within one multi-catch (A | B e): A subtype of B is equally
        // unreachable in Java.
        for (const std::string& other : clause_binaries) {
          if (other != binary &&
              bindings_.is_subtype_of(binary, other)) {
            diags_.error("TD-F-513",
                         "不可达的 catch 类型：多类型 catch 中“" + binary +
                             "”是“" + other + "”的子类型",
                         clause.range, ctx.file_path);
            break;
          }
        }
      }
      for (const std::string& binary : clause_binaries)
        earlier.push_back(binary);
    }
    // Check the catch block with the catch variable in scope and the
    // #错误 context set. Multi-catch: #错误<码> cannot fold to one
    // constant (each type may map to a different code); #错误<信息>
    // still works (runtime getMessage).
    if (clause.block != nullptr) {
      Scope catch_scope;
      catch_scope.parent = ctx.scope;
      Scope* saved_scope = ctx.scope;
      ctx.scope = &catch_scope;
      std::string saved_exc = ctx.java_catch_exception;
      std::string saved_var = ctx.java_catch_var;
      bool saved_multi = ctx.java_catch_multi;
      if (!clause_binaries.empty()) {
        ctx.java_catch_exception = clause_binaries[0];
        ctx.java_catch_multi = clause_binaries.size() > 1;
      }
      ctx.java_catch_var = clause.var_name;
      if (!clause.var_name.empty()) {
        if (ctx.scope->vars.count(clause.var_name) == 0 &&
            saved_scope != nullptr &&
            saved_scope->find_local(clause.var_name) == nullptr) {
          const Type* var_type = nullptr;
          if (!clause_binaries.empty()) {
            std::string dotted = clause_binaries[0];
            std::replace(dotted.begin(), dotted.end(), '/', '.');
            var_type = interner_.class_type(dotted);
          } else {
            var_type = interner_.object_type();
          }
          Symbol* vsym = table_.add_local(clause.var_name,
                                          SymbolKind::LocalVar, var_type,
                                          clause.range);
          catch_scope.vars[clause.var_name] = vsym;
        } else {
          diags_.error("TD-F-301",
                       "catch 变量“" + clause.var_name +
                           "”与外层同名变量冲突",
                       clause.range, ctx.file_path);
        }
      }
      for (AstStmt* s : clause.block->stmts)
        if (s != nullptr) check_stmt(*s, ctx);
      ctx.scope = saved_scope;
      ctx.java_catch_exception = saved_exc;
      ctx.java_catch_var = saved_var;
      ctx.java_catch_multi = saved_multi;
    }
  }
  if (t.finally_block != nullptr) {
    // No caught exception in scope inside finally: #错误 is TD-F-402
    // there (the catch context is empty by construction).
    check_stmt(*t.finally_block, ctx);
  }
}

void Sema::check_java_throw(JavaThrowStmt& t, Ctx& ctx) {
  if (t.expr == nullptr) return;
  // `throw null` is legal Java (throws NullPointerException at runtime).
  if (dynamic_cast<NullLiteral*>(t.expr) != nullptr) return;
  auto* nw = dynamic_cast<JavaNewExpr*>(t.expr);
  if (nw == nullptr || nw->is_anonymous || nw->is_array ||
      nw->type == nullptr) {
    diags_.error("TD-F-514",
                 "throw 的表达式须为已绑定异常类型的实例（写成 "
                 "throw new <异常>(…)）",
                 t.range, ctx.file_path);
    return;
  }
  const Type* thrown = check_java_expr(t.expr, ctx);
  if (thrown == nullptr) return;  // check_java_expr already reported
  // The new-expression's type must be an exception type.
  std::string name = nw->type->name;
  bool ambiguous = false;
  const ClassRecord* rec = resolve_java_type_name(name, &ambiguous);
  if (rec == nullptr) {
    diags_.error("TD-F-514",
                 "throw 的异常类型“" + name + "”未在绑定表登记", t.range,
                 ctx.file_path);
    return;
  }
  if (!bindings_.is_exception_type(rec->binary_name)) {
    diags_.error("TD-F-514",
                 "throw 的类型“" + name + "”不是异常类型（须为 "
                 "java/lang/Throwable 的子类）",
                 t.range, ctx.file_path);
    return;
  }
}

// ---------------------------------------------------------------------------
// @code Java 匿名类/lambda/生命周期覆写（第 3 段 W3）
// ---------------------------------------------------------------------------

// Java TypeRef -> JVM 描述符（泛型擦除；失败时返回空串，不报诊断）。
std::string java_type_ref_descriptor(Sema& sema, const TypeRef* ref) {
  if (ref == nullptr) return "";
  if (ref->array_element != nullptr) {
    std::string elem = java_type_ref_descriptor(sema, ref->array_element);
    if (elem.empty()) return "";
    return "[" + elem;
  }
  if (ref->is_empty) return "V";
  static const std::pair<const char*, const char*> kPrim[] = {
      {"void", "V"}, {"boolean", "Z"}, {"byte", "B"}, {"short", "S"},
      {"char", "C"}, {"int", "I"}, {"long", "J"}, {"float", "F"},
      {"double", "D"}, {"String", "Ljava/lang/String;"}};
  for (const auto& kv : kPrim)
    if (ref->name == kv.first) return kv.second;
  const ClassRecord* rec = sema.resolve_java_type_name(ref->name, nullptr);
  if (rec == nullptr) return "";
  return "L" + rec->binary_name + ";";
}

// 方法描述符的参数个数（扫描 '(' 与 ')' 之间：对象以 ';' 结尾，数组
// 以 '[' 开头，基本类型各占 1 字符）。
size_t count_descriptor_params(const std::string& descriptor) {
  size_t open = descriptor.find('(');
  size_t close = descriptor.find(')', open);
  if (open == std::string::npos || close == std::string::npos) return 0;
  size_t count = 0;
  for (size_t i = open + 1; i < close;) {
    char c = descriptor[i];
    if (c == 'L') {
      size_t semi = descriptor.find(';', i);
      if (semi == std::string::npos) return count;
      i = semi + 1;
    } else if (c == '[') {
      ++i;  // 数组维数：继续扫元素类型
    } else {
      ++i;
    }
    ++count;
  }
  return count;
}

// 收集接口的全部抽象方法（含继承的接口；同名同描述符去重）。
void collect_abstract_methods(const BindingTable& bindings,
                              const ClassRecord& iface,
                              std::vector<const MethodInfo*>* out,
                              std::set<std::string>* seen) {
  for (const MethodInfo& m : iface.methods) {
    if (!m.is_abstract) continue;
    if (seen->insert(m.name + m.descriptor).second) out->push_back(&m);
  }
  for (const std::string& parent : iface.interfaces) {
    if (const ClassRecord* rec = bindings.find_class(parent))
      collect_abstract_methods(bindings, *rec, out, seen);
  }
}

// 收集接口的全部可覆写方法（抽象 + 默认；不含静态；含继承的接口；
// 同名同描述符去重）。P3-3 拓宽：多方法匿名类可覆写默认方法。
void collect_interface_methods(const BindingTable& bindings,
                               const ClassRecord& iface,
                               std::vector<const MethodInfo*>* out,
                               std::set<std::string>* seen) {
  for (const MethodInfo& m : iface.methods) {
    if (m.is_static) continue;
    if (seen->insert(m.name + m.descriptor).second) out->push_back(&m);
  }
  for (const std::string& parent : iface.interfaces) {
    if (const ClassRecord* rec = bindings.find_class(parent))
      collect_interface_methods(bindings, *rec, out, seen);
  }
}

// 收集某类（含超类链）的接口闭包方法：基类及超类实现的全部接口
// （含接口的超接口）上声明的非静态方法，同名同描述符去重。
// P3-3 拓宽：具体类基的多方法匿名类只许覆写这些回调接口方法
// （如 SimpleOnGestureListener 的 onScroll 等）。
void collect_interface_closure_methods(const BindingTable& bindings,
                                       const ClassRecord& base,
                                       std::vector<const MethodInfo*>* out,
                                       std::set<std::string>* seen) {
  const ClassRecord* cur = &base;
  while (cur != nullptr) {
    for (const std::string& iface_name : cur->interfaces) {
      if (const ClassRecord* rec = bindings.find_class(iface_name))
        collect_interface_methods(bindings, *rec, out, seen);
    }
    if (cur->super_name.empty()) break;
    cur = bindings.find_class(cur->super_name);
  }
}

// 收集某抽象类链上尚未实现的抽象方法（匿名子类必须实现的集合）。
// 走基类→超类：子类的具体实现遮蔽超类的抽象声明；类实现的接口的
// 抽象方法未被链上具体实现时同样计入。返回“名+描述符”集合。
void collect_required_abstract_methods(const BindingTable& bindings,
                                       const ClassRecord& base,
                                       std::set<std::string>* required) {
  std::set<std::string> implemented;
  const ClassRecord* cur = &base;
  while (cur != nullptr) {
    for (const MethodInfo& m : cur->methods) {
      const std::string sig = m.name + m.descriptor;
      if (m.is_abstract) {
        if (implemented.count(sig) == 0) required->insert(sig);
      } else if (!m.is_static) {
        implemented.insert(sig);
      }
    }
    for (const std::string& iface_name : cur->interfaces) {
      if (const ClassRecord* rec = bindings.find_class(iface_name)) {
        std::vector<const MethodInfo*> abstracts;
        std::set<std::string> seen;
        collect_abstract_methods(bindings, *rec, &abstracts, &seen);
        for (const MethodInfo* m : abstracts) {
          const std::string sig = m->name + m->descriptor;
          if (implemented.count(sig) == 0) required->insert(sig);
        }
      }
    }
    if (cur->super_name.empty()) break;
    cur = bindings.find_class(cur->super_name);
  }
}

// Tiecode 类类型 -> 绑定表记录；非类类型/未绑定时返回空。
const ClassRecord* java_class_record_of(const Type* type,
                                        const BindingTable& bindings) {
  if (type == nullptr || type->kind != TypeKind::Class) return nullptr;
  std::string binary = type->qualified_name;
  std::replace(binary.begin(), binary.end(), '.', '/');
  return bindings.find_class(binary);
}

// 沿超类链找指定签名的方法（含本类；接口默认方法不在链上）。
const MethodInfo* find_method_on_chain(const BindingTable& bindings,
                                       const ClassRecord& start,
                                       const std::string& name,
                                       const std::string& descriptor) {
  const ClassRecord* cur = &start;
  while (cur != nullptr) {
    for (const MethodInfo& m : cur->methods)
      if (m.name == name && m.descriptor == descriptor) return &m;
    if (cur->super_name.empty()) return nullptr;
    cur = bindings.find_class(cur->super_name);
  }
  return nullptr;
}

// 匿名类名字白名单（用户 2026-12-03 定）：结构规则无法区分的回调类，
// 按简单名放行。仅含 ItemClickListener 一个条目；新增条目须用户定。
// 按简单名（binary_name 最后一个 '/' 后的段）匹配：ItemClickListener
// 是结绳基本库自定义类（高级列表框.t:63），真实二进制名取决于 .t
// 包名、未在 TieDirect 记录中定稿，夹具用 com/example/ItemClickListener
// 作替身；按简单名匹配可覆盖真实名。代价：同名类在任意包下都会被放
// 行——但白名单只取消“须属回调接口”这一条，方法仍须是链上真实可覆
// 写方法（非静态、非 final），故不会放行凭空捏造的方法。
bool is_anon_class_name_whitelisted(const std::string& binary_name) {
  static const std::set<std::string> kWhitelistedAnonClassNames = {
      "ItemClickListener",
  };
  const size_t slash = binary_name.rfind('/');
  const std::string simple =
      slash == std::string::npos
          ? binary_name
          : binary_name.substr(slash + 1);
  return kWhitelistedAnonClassNames.count(simple) != 0;
}

// 捕获跟踪：按节点找登记项（线性查找；方法体内匿名节点数极少）。
JavaCaptureTracker::AnonEntry* find_capture_entry(JavaCaptureTracker* tr,
                                                  AstNode* node) {
  if (tr == nullptr) return nullptr;
  for (auto& entry : tr->anons)
    if (entry.node == node) return &entry;
  return nullptr;
}

// 登记项的捕获按首次引用源码顺序合并（标识符捕获与 #引用点捕获交错）。
// #引用点字段名取 "__capref_<N>"（第 6 字符为 'r'，与标识符捕获的
// "__cap_<名>"（第 6 字符为 '_'）永不重合——ast.h 原注的 "__cap_ref<N>"
// 与名为 ref0/ref1…… 的局部变量重合，已改；见 W3 报告偏差 7）。
std::vector<JavaCapture> capture_list_of(
    const JavaCaptureTracker::AnonEntry& entry) {
  std::vector<std::pair<uint64_t, JavaCapture>> all;
  for (const auto& c : entry.captured_idents) {
    JavaCapture jc;
    jc.name = c.name;
    jc.type = c.type;
    jc.is_ref = false;
    jc.ref = nullptr;
    jc.field_name = "__cap_" + c.name;
    all.push_back({c.seq, jc});
  }
  for (size_t i = 0; i < entry.captured_refs.size(); ++i) {
    const auto& c = entry.captured_refs[i];
    JavaCapture jc;
    jc.name = "";
    jc.type = c.type;
    jc.is_ref = true;
    jc.ref = c.ref;
    jc.field_name = "__capref_" + std::to_string(i);
    all.push_back({c.seq, jc});
  }
  std::sort(all.begin(), all.end(),
            [](const auto& a, const auto& b) { return a.first < b.first; });
  std::vector<JavaCapture> out;
  out.reserve(all.size());
  for (auto& p : all) out.push_back(p.second);
  return out;
}

void Sema::java_capture_record_ident(AstExpr* node, const std::string& name,
                                     const Type* type, SourceRange range,
                                     Ctx& ctx) {
  JavaCaptureTracker* tr = ctx.java_captures;
  if (tr == nullptr || tr->stack.empty()) return;
  // 找定义作用域：沿作用域链向上。
  const Scope* def_scope = nullptr;
  for (const Scope* s = ctx.scope; s != nullptr; s = s->parent) {
    if (s->vars.count(name) != 0) {
      def_scope = s;
      break;
    }
  }
  if (def_scope == nullptr) return;  // 不是 @code 局部（结绳名等）
  // 由内向外登记：每层匿名体（定义在其体作用域外的）都记一笔；节点
  // 标注取最内层（首个命中）的合成字段（"__cap_<名>"）。
  bool annotated = false;
  for (size_t i = tr->stack.size(); i-- > 0;) {
    JavaCaptureTracker::AnonEntry* entry =
        find_capture_entry(tr, tr->stack[i]);
    if (entry == nullptr || entry->body_scope == nullptr) continue;
    // 定义在该匿名体作用域内（参数/体局部）即不是该体的捕获：沿作用
    // 域链向上，先遇到定义作用域还是体作用域定胜负（定义作用域与体
    // 作用域为同一作用域时是参数，也不是捕获）。
    bool defined_inside = false;
    for (const Scope* s = ctx.scope; s != nullptr; s = s->parent) {
      if (s == def_scope) {
        defined_inside = true;
        break;
      }
      if (s == entry->body_scope) {
        defined_inside = false;
        break;
      }
    }
    if (defined_inside) continue;
    bool seen = false;
    for (const auto& c : entry->captured_idents)
      if (c.name == name) {
        seen = true;
        break;
      }
    if (!seen) {
      entry->captured_idents.push_back(JavaCaptureTracker::IdentCapture{
          name, type, range, tr->next_seq++});
    }
    if (!annotated && node != nullptr) {
      node->is_java_capture = true;
      node->java_capture_field = "__cap_" + name;
      node->java_capture_type = type;
      annotated = true;
    }
  }
}

void Sema::java_capture_record_ref(AstExpr* node, const CodeRef& ref,
                                   const Type* type, Ctx& ctx) {
  JavaCaptureTracker* tr = ctx.java_captures;
  if (tr == nullptr || tr->stack.empty()) return;
  // D-INT-65 (Direction B): #引用点捕获改为捕获包围实例（按引用），
  // 而非拷贝字段值。合成字段的类型取字段所属类（包围类），体内对该
  // 字段的读/写都经捕获的实例直达原始字段（写通）。`type` 形参是字段
  // 本身的类型；此处改存包围类类型——字段所属类由引用解析到的符号
  // 的 owner_class 给出（#引用点必解析到包围类成员）；解析不到时
  // 回退到字段类型（旧行为，防卫）。标识符捕获
  // （java_capture_record_ident）不受影响，仍拷贝 + effectively-final。
  const Type* capture_type = type;
  if (const Symbol* sym = code_ref_symbol(ref)) {
    if (sym->owner_class != nullptr && sym->owner_class->type != nullptr) {
      capture_type = sym->owner_class->type;
    }
  }
  // 由内向外登记：每层匿名体都记一笔；节点标注取最内层（首个命中）
  // 的合成字段（"__capref_<N>"，N 为该体捕获 #引用点的序号）。
  bool annotated = false;
  for (size_t i = tr->stack.size(); i-- > 0;) {
    JavaCaptureTracker::AnonEntry* entry =
        find_capture_entry(tr, tr->stack[i]);
    if (entry == nullptr) continue;
    size_t index = entry->captured_refs.size();
    bool seen = false;
    for (size_t j = 0; j < entry->captured_refs.size(); ++j) {
      if (entry->captured_refs[j].kind == ref.kind &&
          entry->captured_refs[j].text == ref.text) {
        seen = true;
        index = j;
        break;
      }
    }
    if (!seen) {
      entry->captured_refs.push_back(JavaCaptureTracker::RefCapture{
          ref.kind, ref.text, capture_type, ref.range, tr->next_seq++,
          &ref});
    }
    if (!annotated && node != nullptr) {
      node->is_java_capture = true;
      node->java_capture_field = "__capref_" + std::to_string(index);
      node->java_capture_type = capture_type;
      annotated = true;
    }
  }
}

void Sema::java_capture_record_assign(const std::string& name,
                                      SourceRange range, Ctx& ctx) {
  JavaCaptureTracker* tr = ctx.java_captures;
  if (tr == nullptr) return;
  AstNode* inside = tr->stack.empty() ? nullptr : tr->stack.back();
  tr->assignments[name].push_back({range, inside});
  if (inside == nullptr) return;
  JavaCaptureTracker::AnonEntry* entry = find_capture_entry(tr, inside);
  if (entry == nullptr) return;
  for (const auto& a : entry->assigned_inside)
    if (a.first == name) return;
  entry->assigned_inside.push_back({name, range});
}

void Sema::java_capture_pop_anon(AstNode* node, Ctx& ctx) {
  JavaCaptureTracker* tr = ctx.java_captures;
  if (tr != nullptr && !tr->stack.empty() && tr->stack.back() == node)
    tr->stack.pop_back();
  if (tr == nullptr) return;
  JavaCaptureTracker::AnonEntry* entry = find_capture_entry(tr, node);
  if (entry == nullptr) return;
  // 体内给捕获变量赋值（TD-F-510，Java effectively-final 规则）。
  for (const auto& cap : entry->captured_idents) {
    for (const auto& as : entry->assigned_inside) {
      if (as.first == cap.name) {
        diags_.error("TD-F-510",
                     "匿名类/lambda 内给捕获变量“" + cap.name +
                         "”赋值（Java effectively-final 规则）",
                     as.second, ctx.file_path);
      }
    }
  }
  // 写回捕获（首次引用顺序；HIR 建合成字段与构造参数用）。
  if (auto* nw = dynamic_cast<JavaNewExpr*>(node)) {
    nw->anon_captures = capture_list_of(*entry);
  } else if (auto* lam = dynamic_cast<JavaLambdaExpr*>(node)) {
    lam->lambda_captures = capture_list_of(*entry);
  }
  entry->body_scope = nullptr;  // 体检查结束：指针失效，不再用
}

void Sema::java_capture_finish(Ctx& ctx) {
  JavaCaptureTracker* tr = ctx.java_captures;
  if (tr == nullptr) return;
  // effectively-final：捕获变量在包围方法体内（匿名体外）被再次赋值。
  for (const auto& entry : tr->anons) {
    for (const auto& cap : entry.captured_idents) {
      auto it = tr->assignments.find(cap.name);
      if (it == tr->assignments.end()) continue;
      for (const auto& site : it->second) {
        if (site.second == entry.node) continue;  // 体内：已作写回检查
        diags_.error("TD-F-510",
                     "捕获变量“" + cap.name +
                         "”在方法内被再次赋值，不满足 effectively-final"
                         "（Java 规则）",
                     site.first, ctx.file_path);
      }
    }
  }
}

const Type* Sema::check_java_super_call(CallExpr& call,
                                        const std::string& method_name,
                                        Ctx& ctx) {
  if (!ctx.in_lifecycle_body) {
    diags_.error("TD-F-511",
                 "super.<方法>(…) 只许在生命周期覆写方法体内使用",
                 call.range, ctx.file_path);
    return nullptr;
  }
  const LifecycleMethodInfo* lc = find_lifecycle_method(method_name);
  if (lc == nullptr) {
    diags_.error("TD-F-511",
                 "super 调用只许调父类生命周期方法（“" + method_name +
                     "”不在 13 个生命周期方法清单内）",
                 call.range, ctx.file_path);
    return nullptr;
  }
  for (AstExpr* arg : call.args)
    if (arg != nullptr) check_java_expr(arg, ctx);
  if (call.args.size() != count_descriptor_params(lc->descriptor)) {
    diags_.error("TD-F-511",
                 "super." + method_name + " 参数个数须为 " +
                     std::to_string(
                         count_descriptor_params(lc->descriptor)) +
                     "（1 参形态）",
                 call.range, ctx.file_path);
    return nullptr;
  }
  set_expr_type(&call, interner_.void_type());
  return expr_type(&call);
}

void Sema::check_java_lifecycle(JavaLifecycleMethod& m, Ctx& ctx) {
  const LifecycleMethodInfo* lc = find_lifecycle_method(m.name);
  if (lc == nullptr) {
    // 解析期只接受 13 个名；直接构造的 AST 才到得了这里。
    diags_.error("TD-F-511",
                 "生命周期覆写只许用 13 个生命周期方法名（“" + m.name +
                     "”不在清单内）",
                 m.range, ctx.file_path);
    return;
  }
  // 归属：只许在应用主 Activity 类内。主 Activity 类 = 派生自
  // 结绳.安卓.活动（回退名“活动”）的类；位置不限（方法体 @code 块内
  // 的声明同样归属其类，parser 金例即此形态）。
  bool in_activity = false;
  if (ctx.cls != nullptr) {
    const Symbol* activity = table_.lookup_class("结绳.安卓.活动");
    if (activity == nullptr) activity = table_.lookup_class("活动");
    if (activity != nullptr) {
      if (ctx.cls == activity || table_.is_derived_from(ctx.cls, activity))
        in_activity = true;
    }
  }
  if (!in_activity) {
    diags_.error("TD-F-511",
                 "生命周期覆写“" + m.name +
                     "”只许出现在应用主 Activity 类的 @code 块内",
                 m.range, ctx.file_path);
    return;
  }
  // 重复覆写（同一类内各 @code 块累计）。
  if (!lifecycle_seen_[ctx.cls].insert(m.name).second) {
    diags_.error("TD-F-511",
                 "生命周期方法“" + m.name + "”在同一类内重复覆写",
                 m.range, ctx.file_path);
    return;
  }
  // 修饰符：static/abstract 不许（final 允许）。
  for (const std::string& mod : m.modifiers) {
    if (mod == "static" || mod == "abstract") {
      diags_.error("TD-F-511",
                   "生命周期覆写方法“" + m.name + "”不得为 " + mod,
                   m.range, ctx.file_path);
      return;
    }
  }
  // 签名：返回须为 void（缺失返回类型亦为签名不一致）。
  if (m.return_type == nullptr) {
    diags_.error("TD-F-511",
                 "生命周期方法“" + m.name + "”缺少返回类型（须为 void）",
                 m.range, ctx.file_path);
    return;
  }
  if (java_type_ref_descriptor(*this, m.return_type) != "V") {
    diags_.error("TD-F-511",
                 "生命周期方法“" + m.name + "”返回类型须为 void",
                 m.range, ctx.file_path);
    return;
  }
  std::string param_descs;
  bool params_ok = true;
  for (const Param& p : m.params) {
    std::string d =
        p.type != nullptr ? java_type_ref_descriptor(*this, p.type) : "";
    if (d.empty()) {
      params_ok = false;
      break;
    }
    param_descs += d;
  }
  if (!params_ok || "(" + param_descs + ")V" != lc->descriptor) {
    diags_.error("TD-F-511",
                 "生命周期方法“" + m.name + "”签名与父类不一致（须为 " +
                     std::string(lc->descriptor) + "）",
                 m.range, ctx.file_path);
    return;
  }
  // 可见性：不得缩小（private 0 < 包内 1 < protected 2 < public 3；
  // 缺省修饰符按包内可见计）。
  int rank = 1;
  for (const std::string& mod : m.modifiers) {
    if (mod == "private") rank = 0;
    if (mod == "protected") rank = 2;
    if (mod == "public") rank = 3;
  }
  int parent_rank = lc->access == LifecycleAccess::kPublic ? 3 : 2;
  if (rank < parent_rank) {
    diags_.error("TD-F-511",
                 "生命周期方法“" + m.name +
                     "”可见性不得比父类窄（父类为 " +
                     (lc->access == LifecycleAccess::kPublic ? "public"
                                                             : "protected") +
                     "）",
                 m.range, ctx.file_path);
    return;
  }
  // 体检查：参数绑入子作用域（作用域链沿用包围上下文——@code 块在词法
  // 上位于包围方法内）；返回类型按 void；super 调用只许在体内。
  Scope body_scope;
  body_scope.parent = ctx.scope;
  Scope* saved_scope = ctx.scope;
  ctx.scope = &body_scope;
  for (const Param& p : m.params) {
    const Type* t = nullptr;
    if (p.type != nullptr) t = java_type_from_ref(*this, interner_, p.type);
    Symbol* psym = table_.add_local(p.name, SymbolKind::Param, t, p.range);
    body_scope.vars[p.name] = psym;
  }
  const Type* saved_return = ctx.return_type;
  ctx.return_type = interner_.void_type();
  bool saved_in_lifecycle = ctx.in_lifecycle_body;
  ctx.in_lifecycle_body = true;
  JavaCaptureTracker captures;
  JavaCaptureTracker* saved_captures = ctx.java_captures;
  ctx.java_captures = &captures;
  // 生命周期体 return 不归属外层 @code 块（W4）：收集器另行隔离；
  // java_lifecycle_scope 供 TD-F-511 的包围局部引用判定用。
  const Scope* saved_lifecycle_scope = ctx.java_lifecycle_scope;
  ctx.java_lifecycle_scope = &body_scope;
  JavaSynthReturns* saved_returns = ctx.java_synth_returns;
  ctx.java_synth_returns = nullptr;
  if (m.body != nullptr) check_stmt(*m.body, ctx);
  java_capture_finish(ctx);
  ctx.java_synth_returns = saved_returns;
  ctx.java_lifecycle_scope = saved_lifecycle_scope;
  ctx.java_captures = saved_captures;
  ctx.in_lifecycle_body = saved_in_lifecycle;
  ctx.return_type = saved_return;
  ctx.scope = saved_scope;
}

void Sema::check_java_anon(JavaNewExpr& nw, Ctx& ctx,
                           const ClassRecord* base) {
  if (ctx.java_anon_depth >= 2) {
    diags_.error("TD-F-510", "匿名类/lambda 嵌套超过一层（最深 2 层）",
                 nw.range, ctx.file_path);
    return;
  }
  if (nw.anon_methods.empty()) {
    // 空体在解析期已报 TD-F-510；此处防御。
    diags_.error("TD-F-510", "匿名类须含一个覆写方法", nw.range,
                 ctx.file_path);
    return;
  }
  if (base == nullptr) {
    diags_.error("TD-F-510",
                 "匿名类基类型“" +
                     (nw.type != nullptr ? nw.type->name : std::string("")) +
                     "”未在绑定表登记（须为已绑定 Java 接口或类）",
                 nw.range, ctx.file_path);
    return;
  }
  if (base->is_final) {
    diags_.error("TD-F-510",
                 "匿名类基类型“" + base->binary_name +
                     "”为 final 类，不可继承",
                 nw.range, ctx.file_path);
    return;
  }
  if (base->is_enum || base->is_annotation) {
    diags_.error("TD-F-510",
                 "匿名类基类型“" + base->binary_name +
                     "”为枚举/注解，不可作匿名类基类型",
                 nw.range, ctx.file_path);
    return;
  }
  for (JavaAnonMethod* method : nw.anon_methods) {
    for (const std::string& mod : method->modifiers) {
      if (mod == "static" || mod == "abstract") {
        diags_.error("TD-F-510",
                     "匿名类方法“" + method->name + "”不得为 " + mod,
                     method->range, ctx.file_path);
        return;
      }
    }
  }
  // 逐方法算描述符（名 + 参数/返回描述符）；描述符非法即 TD-F-510。
  std::vector<std::pair<std::string, std::string>> targets;
  for (JavaAnonMethod* method : nw.anon_methods) {
    std::string param_descs;
    bool params_ok = true;
    for (const Param& p : method->params) {
      std::string d =
          p.type != nullptr ? java_type_ref_descriptor(*this, p.type) : "";
      if (d.empty()) {
        params_ok = false;
        break;
      }
      param_descs += d;
    }
    std::string ret_desc =
        method->return_type != nullptr
            ? java_type_ref_descriptor(*this, method->return_type)
            : "";
    if (!params_ok || ret_desc.empty()) {
      diags_.error("TD-F-510",
                   "匿名类方法“" + method->name +
                       "”的参数或返回类型未在绑定表登记",
                   method->range, ctx.file_path);
      return;
    }
    targets.push_back({method->name, "(" + param_descs + ")" + ret_desc});
  }
  // P3-3 拓宽（用户 2026-12-03 定）：多方法匿名类只许是回调接口/
  // 回调抽象类的匿名实现。判定按基类型种类：
  //   接口基：方法与接口的抽象/默认方法一一对应，且覆盖全部抽象方法；
  //   抽象类基：方法与链上未实现的抽象方法一一对应（可另覆写基类所
  //     实现的回调接口方法），且覆盖全部未实现抽象方法；
  //   具体类基：单方法沿用旧规则（链上找同签名方法）；多方法时每个
  //     方法须是基类所实现的回调接口的方法。
  // 单方法接口的旧规则是接口规则在方法数为 1 时的特例（接口单方法
  // 须为唯一抽象方法；类基单方法须在链上有同签名可覆写方法）。
  if (base->is_interface) {
    // 接口基：方法与接口的抽象/默认方法一一对应，且覆盖全部抽象方法
    // （默认方法可覆可不覆；抽象方法缺一不可，否则合成类仍是抽象类）。
    std::vector<const MethodInfo*> abstracts;
    std::set<std::string> seen_abs;
    collect_abstract_methods(bindings_, *base, &abstracts, &seen_abs);
    std::vector<const MethodInfo*> all_methods;
    std::set<std::string> seen_all;
    collect_interface_methods(bindings_, *base, &all_methods, &seen_all);
    std::set<std::string> abstract_sigs;
    for (const MethodInfo* m : abstracts)
      abstract_sigs.insert(m->name + m->descriptor);
    std::set<std::string> matched;
    for (size_t i = 0; i < targets.size(); ++i) {
      const std::string sig = targets[i].first + targets[i].second;
      bool found = false;
      for (const MethodInfo* m : all_methods) {
        if (m->name + m->descriptor == sig) {
          found = true;
          break;
        }
      }
      if (!found) {
        diags_.error("TD-F-510",
                     "匿名类方法“" + targets[i].first + targets[i].second +
                         "”不是接口“" + base->binary_name +
                         "”的抽象方法或默认方法",
                     nw.anon_methods[i]->range, ctx.file_path);
        return;
      }
      if (!matched.insert(sig).second) {
        diags_.error("TD-F-510",
                     "匿名类方法“" + targets[i].first + targets[i].second +
                         "”重复实现",
                     nw.anon_methods[i]->range, ctx.file_path);
        return;
      }
    }
    for (const std::string& sig : abstract_sigs) {
      if (matched.count(sig) == 0) {
        diags_.error("TD-F-510",
                     "匿名类未实现接口“" + base->binary_name +
                         "”的全部抽象方法（缺：" + sig + "）",
                     nw.range, ctx.file_path);
        return;
      }
    }
  } else if (nw.anon_methods.size() == 1) {
    // 具体类基单方法：沿用旧规则（链上找同签名可覆写方法）。
    const std::string& method_name = targets[0].first;
    const std::string& method_descriptor = targets[0].second;
    const MethodInfo* target = find_method_on_chain(bindings_, *base,
                                                    method_name,
                                                    method_descriptor);
    if (target == nullptr) {
      diags_.error("TD-F-510",
                   "匿名类方法“" + method_name + method_descriptor +
                       "”在基类“" + base->binary_name +
                       "”及其超类中无同签名方法",
                   nw.anon_methods[0]->range, ctx.file_path);
      return;
    }
    if (target->is_static) {
      diags_.error("TD-F-510",
                   "匿名类方法“" + method_name +
                       "”覆写的是静态方法，不可覆写",
                   nw.anon_methods[0]->range, ctx.file_path);
      return;
    }
    if ((target->access_flags & 0x0010) != 0) {  // ACC_FINAL
      diags_.error("TD-F-510",
                   "匿名类方法“" + method_name + "”覆写的是 final 方法",
                   nw.anon_methods[0]->range, ctx.file_path);
      return;
    }
  } else if (base->is_abstract) {
    // 抽象类基多方法：覆盖链上全部未实现抽象方法；每个方法须是未实现
    // 抽象方法或基类所实现的回调接口方法。
    std::set<std::string> required;
    collect_required_abstract_methods(bindings_, *base, &required);
    std::vector<const MethodInfo*> closure_methods;
    std::set<std::string> closure_seen;
    collect_interface_closure_methods(bindings_, *base, &closure_methods,
                                      &closure_seen);
    std::set<std::string> allowed = required;
    for (const MethodInfo* m : closure_methods)
      allowed.insert(m->name + m->descriptor);
    std::set<std::string> matched;
    for (size_t i = 0; i < targets.size(); ++i) {
      const std::string sig = targets[i].first + targets[i].second;
      if (allowed.count(sig) == 0) {
        diags_.error("TD-F-510",
                     "匿名类方法“" + targets[i].first + targets[i].second +
                         "”不是基类“" + base->binary_name +
                         "”的抽象方法或回调接口方法",
                     nw.anon_methods[i]->range, ctx.file_path);
        return;
      }
      if (!matched.insert(sig).second) {
        diags_.error("TD-F-510",
                     "匿名类方法“" + targets[i].first + targets[i].second +
                         "”重复实现",
                     nw.anon_methods[i]->range, ctx.file_path);
        return;
      }
    }
    for (const std::string& sig : required) {
      if (matched.count(sig) == 0) {
        diags_.error("TD-F-510",
                     "匿名类未实现基类“" + base->binary_name +
                         "”的全部抽象方法（缺：" + sig + "）",
                     nw.range, ctx.file_path);
        return;
      }
    }
  } else {
    // 具体类基多方法：每个方法须是基类所实现的回调接口的方法
    // （如 SimpleOnGestureListener 的 onScroll 等）；基类自身方法的
    // 多方法覆写（View.onDraw 等）仍报 TD-F-510。基类已实现全部接口
    // 方法，匿名类只覆写关心的部分，不要求覆盖全部接口方法。
    // 名字白名单（用户 2026-12-03 定）：白名单内的类按名放行——方法
    // 只须是链上真实可覆写方法（非静态、非 final），不要求属于回调
    // 接口；白名单外的类仍按接口闭包判定。
    const bool whitelisted =
        is_anon_class_name_whitelisted(base->binary_name);
    std::vector<const MethodInfo*> closure_methods;
    std::set<std::string> closure_seen;
    std::set<std::string> allowed;
    if (!whitelisted) {
      collect_interface_closure_methods(bindings_, *base, &closure_methods,
                                        &closure_seen);
      for (const MethodInfo* m : closure_methods)
        allowed.insert(m->name + m->descriptor);
    }
    std::set<std::string> matched;
    for (size_t i = 0; i < targets.size(); ++i) {
      const std::string sig = targets[i].first + targets[i].second;
      if (whitelisted) {
        const MethodInfo* target = find_method_on_chain(
            bindings_, *base, targets[i].first, targets[i].second);
        if (target == nullptr) {
          diags_.error("TD-F-510",
                       "匿名类方法“" + targets[i].first + targets[i].second +
                           "”在基类“" + base->binary_name +
                           "”及其超类中无同签名方法",
                       nw.anon_methods[i]->range, ctx.file_path);
          return;
        }
        if (target->is_static) {
          diags_.error("TD-F-510",
                       "匿名类方法“" + targets[i].first +
                           "”覆写的是静态方法，不可覆写",
                       nw.anon_methods[i]->range, ctx.file_path);
          return;
        }
        if ((target->access_flags & 0x0010) != 0) {  // ACC_FINAL
          diags_.error("TD-F-510",
                       "匿名类方法“" + targets[i].first + "”覆写的是 final 方法",
                       nw.anon_methods[i]->range, ctx.file_path);
          return;
        }
      } else if (allowed.count(sig) == 0) {
        diags_.error("TD-F-510",
                     "匿名类方法“" + targets[i].first + targets[i].second +
                         "”不是基类“" + base->binary_name +
                         "”实现的回调接口方法（多方法匿名类只许覆写"
                         "回调接口方法）",
                     nw.anon_methods[i]->range, ctx.file_path);
        return;
      }
      if (!matched.insert(sig).second) {
        diags_.error("TD-F-510",
                     "匿名类方法“" + targets[i].first + targets[i].second +
                         "”重复实现",
                     nw.anon_methods[i]->range, ctx.file_path);
        return;
      }
    }
  }
  // 写回：基类型 + 逐方法覆写目标（HIR 建合成内部类用；单数字段保留
  // 首个方法，供既有测试与单方法路径使用）。
  nw.anon_base_binary = base->binary_name;
  nw.anon_method_targets = targets;
  nw.anon_method_name = targets[0].first;
  nw.anon_method_descriptor = targets[0].second;
  // 体检查：逐方法参数绑入子作用域（参数类型取目标方法描述符的解析
  // 结果，与匿名方法声明的类型一致时等价；不一致时上一步已报错返回）。
  // 捕获跟踪器按匿名类登记一次（各方法体共享捕获字段）；逐方法体更新
  // entry.body_scope（体作用域按方法走，捕获判定逐方法生效）。
  JavaCaptureTracker* tr = ctx.java_captures;
  if (tr != nullptr) {
    JavaCaptureTracker::AnonEntry entry;
    entry.node = &nw;
    entry.range = nw.range;
    entry.body_scope = nullptr;
    tr->anons.push_back(entry);
    tr->stack.push_back(&nw);
  }
  ++ctx.java_anon_depth;
  // 匿名类体 return 归属匿名方法，不污染外层 @code 块的收集器（W4）。
  JavaSynthReturns* saved_returns = ctx.java_synth_returns;
  ctx.java_synth_returns = nullptr;
  for (size_t mi = 0; mi < nw.anon_methods.size(); ++mi) {
    JavaAnonMethod* method = nw.anon_methods[mi];
    const std::string& method_descriptor = targets[mi].second;
    Scope body_scope;
    body_scope.parent = ctx.scope;
    Scope* saved_scope = ctx.scope;
    ctx.scope = &body_scope;
    {
      std::vector<JvmTypeRef> param_types;
      JvmTypeRef ret;
      std::string err;
      if (ParseMethodDescriptor(method_descriptor, &param_types, &ret,
                                &err)) {
        for (size_t i = 0; i < method->params.size() &&
                           i < param_types.size();
             ++i) {
          const Type* t =
              descriptor_type(param_types[i].ToDescriptor(), interner_);
          Symbol* psym = table_.add_local(method->params[i].name,
                                          SymbolKind::Param, t,
                                          method->params[i].range);
          body_scope.vars[method->params[i].name] = psym;
        }
      } else {
        for (const Param& p : method->params) {
          const Type* t =
              p.type != nullptr
                  ? java_type_from_ref(*this, interner_, p.type)
                  : nullptr;
          Symbol* psym =
              table_.add_local(p.name, SymbolKind::Param, t, p.range);
          body_scope.vars[p.name] = psym;
        }
      }
    }
    // 逐方法更新登记项的体作用域（不可跨体检查持有指针：嵌套匿名类
    // 会向 tr->anons 追加登记项，vector 重分配会使旧指针失效）。
    if (tr != nullptr) {
      if (JavaCaptureTracker::AnonEntry* e = find_capture_entry(tr, &nw))
        e->body_scope = &body_scope;
    }
    if (method->body != nullptr) check_stmt(*method->body, ctx);
    ctx.scope = saved_scope;
  }
  ctx.java_synth_returns = saved_returns;
  --ctx.java_anon_depth;
  if (tr != nullptr) java_capture_pop_anon(&nw, ctx);
}

const Type* Sema::check_java_lambda(JavaLambdaExpr& lam, Ctx& ctx,
                                    const Type* target_type) {
  if (ctx.java_anon_depth >= 2) {
    diags_.error("TD-F-510", "匿名类/lambda 嵌套超过一层（最深 2 层）",
                 lam.range, ctx.file_path);
    return nullptr;
  }
  if (target_type == nullptr) {
    diags_.error("TD-F-510",
                 "lambda 目标接口未知（须出现在变量声明、方法/构造参数"
                 "等可推断目标类型的位置）",
                 lam.range, ctx.file_path);
    return nullptr;
  }
  const ClassRecord* rec = java_class_record_of(target_type, bindings_);
  if (rec == nullptr || !rec->is_interface) {
    diags_.error("TD-F-510",
                 "lambda 目标类型不是已绑定接口（须为单方法接口）",
                 lam.range, ctx.file_path);
    return nullptr;
  }
  std::vector<const MethodInfo*> abstracts;
  std::set<std::string> seen;
  collect_abstract_methods(bindings_, *rec, &abstracts, &seen);
  if (abstracts.size() != 1) {
    diags_.error("TD-F-510",
                 "lambda 目标接口“" + rec->binary_name + "”含 " +
                     std::to_string(abstracts.size()) +
                     " 个抽象方法，不是单方法接口",
                 lam.range, ctx.file_path);
    return nullptr;
  }
  const MethodInfo* method = abstracts[0];
  if (lam.params.size() != method->param_types.size()) {
    diags_.error("TD-F-510",
                 "lambda 参数个数（" +
                     std::to_string(lam.params.size()) + "）与目标接口方法“" +
                     method->name + method->descriptor + "”的参数个数（" +
                     std::to_string(method->param_types.size()) +
                     "）不一致",
                 lam.range, ctx.file_path);
    return nullptr;
  }
  for (size_t i = 0; i < lam.params.size(); ++i) {
    if (lam.params[i].type == nullptr) continue;  // 无标注：取接口参数类型
    std::string want = method->param_types[i].ToDescriptor();
    std::string got = java_type_ref_descriptor(*this, lam.params[i].type);
    if (got != want) {
      diags_.error("TD-F-510",
                   "lambda 参数“" + lam.params[i].name + "”类型与目标接口"
                   "方法不一致（须为 " +
                       want + "）",
                   lam.params[i].range, ctx.file_path);
      return nullptr;
    }
  }
  // 写回：目标接口 + 接口唯一抽象方法（HIR 建合成内部类用）。
  lam.lambda_target_binary = rec->binary_name;
  lam.lambda_method_name = method->name;
  lam.lambda_method_descriptor = method->descriptor;
  set_expr_type(&lam, target_type);
  // 体检查：参数绑入子作用域（类型取接口方法参数；有标注的已核对过）。
  Scope body_scope;
  body_scope.parent = ctx.scope;
  Scope* saved_scope = ctx.scope;
  ctx.scope = &body_scope;
  for (size_t i = 0; i < lam.params.size(); ++i) {
    const Type* t =
        descriptor_type(method->param_types[i].ToDescriptor(), interner_);
    Symbol* psym = table_.add_local(lam.params[i].name, SymbolKind::Param, t,
                                    lam.params[i].range);
    body_scope.vars[lam.params[i].name] = psym;
  }
  JavaCaptureTracker* tr = ctx.java_captures;
  if (tr != nullptr) {
    JavaCaptureTracker::AnonEntry entry;
    entry.node = &lam;
    entry.range = lam.range;
    entry.body_scope = &body_scope;
    tr->anons.push_back(entry);
    tr->stack.push_back(&lam);
  }
  ++ctx.java_anon_depth;
  // lambda 体 return 归属 lambda 方法，不污染外层 @code 块的收集器（W4）。
  JavaSynthReturns* saved_returns = ctx.java_synth_returns;
  ctx.java_synth_returns = nullptr;
  if (lam.body_expr != nullptr) check_java_expr(lam.body_expr, ctx);
  if (lam.body_block != nullptr) check_stmt(*lam.body_block, ctx);
  ctx.java_synth_returns = saved_returns;
  --ctx.java_anon_depth;
  if (tr != nullptr) java_capture_pop_anon(&lam, ctx);
  ctx.scope = saved_scope;
  return target_type;
}

const Type* Sema::check_java_expr(AstExpr* e, Ctx& ctx) {
  if (e == nullptr) return nullptr;
  // # 引用点：按 B 的语义求解（含 #错误，须在 catch 上下文内）。
  if (auto* jr = dynamic_cast<JavaRefExpr*>(e)) {
    CodeBContext cctx = code_ctx_for(ctx);
    if (!code_resolver_.resolve_ref(jr->ref, cctx)) return nullptr;
    set_expr_type(e, code_ref_type(jr->ref));
    // 捕获跟踪（W3）：#引用点被匿名类/lambda 体引用时记为捕获（节点
    // 标注取最内层匿名体的合成字段，HIR 改写用）。
    java_capture_record_ref(e, jr->ref, expr_type(e), ctx);
    return expr_type(e);
  }
  if (auto* tern = dynamic_cast<JavaTernaryExpr*>(e)) {
    const Type* cond = check_java_expr(tern->cond, ctx);
    if (cond != nullptr) {
      const Type* base = cond->nullable ? cond->non_nullable(interner_) : cond;
      if (base->kind != TypeKind::Bool) {
        diags_.error("TD-F-302", "三元条件须为逻辑型", tern->cond->range,
                     ctx.file_path);
      }
    }
    const Type* then_t = check_java_expr(tern->then_expr, ctx);
    const Type* else_t = check_java_expr(tern->else_expr, ctx);
    // 两分支类型不一致：W4 合成方法返回类型检查时再定；此处只取
    // then 分支的类型，不报错（W2 边界）。类型已 intern，指针比较
    // 即结构比较。
    set_expr_type(e, then_t);
    (void)else_t;
    return then_t;
  }
  // Java new：对象创建 / 数组创建 / 匿名类（W3 检查匿名类边界与捕获）。
  if (auto* nw = dynamic_cast<JavaNewExpr*>(e)) {
    if (nw->is_array) {
      for (AstExpr* size : nw->array_sizes)
        if (size != nullptr) check_java_expr(size, ctx);
      if (nw->array_init != nullptr) check_java_expr(nw->array_init, ctx);
      const Type* elem = nullptr;
      if (nw->type != nullptr) elem = java_type_from_name(nw->type->name);
      set_expr_type(e, elem != nullptr ? interner_.array_of(elem)
                                       : interner_.array_of(
                                             interner_.object_type()));
      return expr_type(e);
    }
    if (nw->type == nullptr) return nullptr;
    if (is_java_primitive_name(nw->type->name)) {
      diags_.error("TD-F-301",
                   "基本类型“" + nw->type->name + "”不可作 new 的目标",
                   e->range, ctx.file_path);
      return nullptr;
    }
    const Type* t = java_type_from_name(nw->type->name);
    if (t == nullptr) {
      diags_.error("TD-F-301", "未找到类型“" + nw->type->name + "”",
                   e->range, ctx.file_path);
      return nullptr;
    }
    // 绑定表记录（结绳类无记录：匿名类基须为已绑定 Java 类型，见
    // check_java_anon；普通 new 沿用 W2 的接受口径）。
    const ClassRecord* rec = resolve_java_type_name(nw->type->name, nullptr);
    // 构造器参数类型（唯一候选）：lambda 实参的目标接口。
    const MethodInfo* ctor = nullptr;
    if (rec != nullptr) {
      auto ctors = bindings_.find_methods_by_name(rec->binary_name, "<init>");
      for (const MethodInfo* m : ctors) {
        if (m->param_types.size() != nw->args.size()) continue;
        if (ctor != nullptr) {
          ctor = nullptr;  // 歧义：无唯一目标
          break;
        }
        ctor = m;
      }
    }
    for (size_t i = 0; i < nw->args.size(); ++i) {
      AstExpr* arg = nw->args[i];
      if (arg == nullptr) continue;
      if (auto* lam = dynamic_cast<JavaLambdaExpr*>(arg)) {
        const Type* target = nullptr;
        if (ctor != nullptr && i < ctor->param_types.size())
          target =
              descriptor_type(ctor->param_types[i].ToDescriptor(), interner_);
        (void)check_java_lambda(*lam, ctx, target);
      } else {
        check_java_expr(arg, ctx);
      }
    }
    set_expr_type(e, t);
    if (nw->is_anonymous) check_java_anon(*nw, ctx, rec);
    return expr_type(e);
  }
  // lambda：目标接口由调用方传入（无目标时报 TD-F-510）；无目标的
  // 独立 lambda（返回位/三元分支等）不在接受边界内。
  if (auto* lam = dynamic_cast<JavaLambdaExpr*>(e)) {
    (void)check_java_lambda(*lam, ctx, nullptr);
    return nullptr;
  }
  // 共享表达式节点：标识符先查 @code 局部（遮挡规则 S3-N9），再走
  // 结绳的 check_expr。`this` 解析为包围类类型；`super` 不能作值。
  if (auto* id = dynamic_cast<IdentifierExpr*>(e)) {
    if (id->name == "this") {
      if (ctx.cls == nullptr) {
        diags_.error("TD-F-301", "this 只能在类方法内使用", e->range,
                     ctx.file_path);
        return nullptr;
      }
      set_expr_type(e, ctx.cls->type);
      return expr_type(e);
    }
    if (id->name == "super") {
      diags_.error("TD-F-301", "super 不能作值（只许 super.<方法>(…) 调用）",
                   e->range, ctx.file_path);
      return nullptr;
    }
    if (ctx.scope != nullptr) {
      if (const Symbol* local = ctx.scope->find_local(id->name)) {
        // 生命周期体（第 3 段 W4，TD-F-511）：生命周期方法在载体
        // Activity 上另行执行，包围方法的局部变量/参数无槽位，不可
        // 引用（只许用字段 #引用与自身参数/局部变量）。匿名类/lambda
        // 体内引用走捕获（java_anon_depth > 0 时不触发）。
        if (ctx.in_lifecycle_body && ctx.java_anon_depth == 0 &&
            ctx.java_lifecycle_scope != nullptr) {
          const Scope* def =
              ctx.scope->find_local_scope(id->name);
          if (def != nullptr &&
              !def->within(ctx.java_lifecycle_scope)) {
            diags_.error("TD-F-511",
                         "生命周期方法体内不得引用包围方法的局部变量或"
                         "参数“" +
                             id->name +
                             "”（只许用字段 #引用与自身参数）",
                         e->range, ctx.file_path);
            return nullptr;
          }
        }
        set_expr_symbol(e, local);
        set_expr_type(e, local->type);
        // 捕获跟踪（W3）：@code 局部在匿名体内的引用记为捕获（节点标
        // 注取最内层匿名体的合成字段，HIR 改写用）。
        java_capture_record_ident(e, id->name, local->type, e->range, ctx);
        return expr_type(e);
      }
    }
    return check_expr(e, ctx);
  }
  if (auto* bin = dynamic_cast<BinaryExpr*>(e)) {
    // 赋值（含复合赋值）：左值须为局部变量/字段/数组元素。
    if (bin->op == BinaryOp::Assign || bin->op == BinaryOp::AddAssign ||
        bin->op == BinaryOp::SubAssign || bin->op == BinaryOp::MulAssign ||
        bin->op == BinaryOp::DivAssign || bin->op == BinaryOp::ModAssign ||
        bin->op == BinaryOp::BitAndAssign ||
        bin->op == BinaryOp::BitOrAssign ||
        bin->op == BinaryOp::BitXorAssign) {
      if (bin->lhs != nullptr) {
        if (auto* lid = dynamic_cast<IdentifierExpr*>(bin->lhs)) {
          // 赋值目标：@code 局部优先，否则走结绳名解析。
          if (ctx.scope != nullptr &&
              ctx.scope->find_local(lid->name) != nullptr) {
            check_java_expr(bin->lhs, ctx);
            // 捕获跟踪（W3）：@code 局部被赋值记为赋值点（effectively-
            // final 检查用；声明自身的初始化器不是赋值，不记）。
            java_capture_record_assign(lid->name, bin->lhs->range, ctx);
          } else {
            check_expr(bin->lhs, ctx);
          }
        } else {
          check_java_expr(bin->lhs, ctx);
        }
      }
      const Type* rhs = nullptr;
      if (bin->rhs != nullptr) rhs = check_java_expr(bin->rhs, ctx);
      set_expr_type(e, rhs);
      return rhs;
    }
    const Type* lhs = nullptr;
    const Type* rhs = nullptr;
    if (bin->lhs != nullptr) lhs = check_java_expr(bin->lhs, ctx);
    if (bin->rhs != nullptr) rhs = check_java_expr(bin->rhs, ctx);
    if (bin->op == BinaryOp::Eq || bin->op == BinaryOp::Ne ||
        bin->op == BinaryOp::Lt || bin->op == BinaryOp::Le ||
        bin->op == BinaryOp::Gt || bin->op == BinaryOp::Ge ||
        bin->op == BinaryOp::And || bin->op == BinaryOp::Or) {
      set_expr_type(e, interner_.bool_type());
      return expr_type(e);
    }
    if (bin->op == BinaryOp::Add && rhs != nullptr &&
        rhs->kind == TypeKind::Text) {
      set_expr_type(e, interner_.text_type());
      return expr_type(e);
    }
    // 位运算（D-INT-94）：@code 的二元式不走 check_binary，须在此处
    // 校验——两侧须为整数型，否则报 TD-F-302；结果取较宽的整数型。
    if (bin->op == BinaryOp::BitOr || bin->op == BinaryOp::BitAnd ||
        bin->op == BinaryOp::BitXor) {
      const char* op_name = bin->op == BinaryOp::BitOr   ? "|"
                            : bin->op == BinaryOp::BitAnd ? "&"
                                                          : "^";
      const Type* result =
          checker_.binary_result(op_name, lhs, rhs, e->range, ctx.file_path);
      set_expr_type(e, result);
      return result;
    }
    set_expr_type(e, lhs);
    return lhs;
  }
  if (auto* un = dynamic_cast<UnaryExpr*>(e)) {
    const Type* operand = nullptr;
    if (un->operand != nullptr) operand = check_java_expr(un->operand, ctx);
    if (un->op == "!") {
      set_expr_type(e, interner_.bool_type());
      return expr_type(e);
    }
    // ++/-- 是对操作数的赋值（W3：effectively-final 检查用）。
    if ((un->op == "++" || un->op == "--") && un->operand != nullptr) {
      if (auto* oid = dynamic_cast<IdentifierExpr*>(un->operand)) {
        if (ctx.scope != nullptr &&
            ctx.scope->find_local(oid->name) != nullptr) {
          java_capture_record_assign(oid->name, un->operand->range, ctx);
        }
      }
    }
    set_expr_type(e, operand);
    return operand;
  }
  if (auto* cast = dynamic_cast<CastExpr*>(e)) {
    if (cast->expr != nullptr) check_java_expr(cast->expr, ctx);
    const Type* target = nullptr;
    if (cast->target != nullptr) {
      target = java_type_from_ref(*this, interner_, cast->target);
      if (target == nullptr) {
        NameContext nctx{ctx.unit, ctx.cls, ctx.scope, ctx.file_path};
        target = checker_.resolve_type_ref(*cast->target, nctx);
      }
    }
    set_expr_type(e, target);
    return target;
  }
  if (auto* bel = dynamic_cast<BelongsExpr*>(e)) {
    if (bel->expr != nullptr) check_java_expr(bel->expr, ctx);
    set_expr_type(e, interner_.bool_type());
    return expr_type(e);
  }
  if (auto* idx = dynamic_cast<IndexExpr*>(e)) {
    const Type* obj = nullptr;
    if (idx->object != nullptr) obj = check_java_expr(idx->object, ctx);
    if (idx->index != nullptr) check_java_expr(idx->index, ctx);
    // W8：资源数组 R.<类型>.<名>[下标]——下标须为常量且在范围内。
    if (auto* fa = dynamic_cast<FieldAccessExpr*>(idx->object)) {
      if (fa->is_resource_array) {
        uint32_t index_value = 0;
        if (!check_resource_index(*idx, *fa, ctx, &index_value))
          return nullptr;
        set_expr_type(e, interner_.int32_type());
        return expr_type(e);
      }
    }
    if (obj != nullptr && obj->kind == TypeKind::Array &&
        obj->element != nullptr) {
      set_expr_type(e, obj->element);
      return expr_type(e);
    }
    return nullptr;
  }
  if (auto* fa = dynamic_cast<FieldAccessExpr*>(e)) {
    // W8 资源引用：R.<类型>.<名> 在此拦截（不先递归求值 object，
    // 否则内层 R.<类型> 会先报不完整）。
    const Type* res_type = nullptr;
    if (try_check_resource_ref(*fa, ctx, &res_type)) return res_type;
    std::string rfield;
    if (is_bare_r_ref(*fa, &rfield)) {
      if (IsResourceType(rfield)) {
        diags_.error("TD-F-517",
                     "资源引用不完整：R." + rfield + " 须写全为 R." + rfield +
                         ".<名>",
                     e->range, ctx.file_path);
      } else {
        diags_.error("TD-F-517",
                     "资源类型“" + rfield +
                         "”不在可用类型内（可用：anim、animator、attr、"
                         "bool、color、dimen、drawable、id、integer、"
                         "interpolator、layout、plurals、string、style、"
                         "styleable、xml）",
                     e->range, ctx.file_path);
      }
      return nullptr;
    }
    // D-INT-94：整条链先按 Java 类名试解（静态调用接收者，如
    // `android.view.WindowInsets.Type` → 嵌套类 WindowInsets$Type）。
    // 命中即为类类型；未命中走既有字段访问路径。
    if (const Type* cls_type = try_resolve_java_class_chain(*fa, ctx)) {
      set_expr_type(e, cls_type);
      return cls_type;
    }
    const Type* obj = nullptr;
    if (fa->object != nullptr) obj = check_java_expr(fa->object, ctx);
    // Java 数组的 .length 是 int32（W2 边界：不走结绳字段决议）。
    if (obj != nullptr && obj->kind == TypeKind::Array &&
        fa->field == "length") {
      set_expr_type(e, interner_.int32_type());
      return expr_type(e);
    }
    if (obj != nullptr && obj->kind == TypeKind::Class) {
      std::string binary = obj->qualified_name;
      std::replace(binary.begin(), binary.end(), '.', '/');
      if (const ClassRecord* rec = bindings_.find_class(binary)) {
        if (const FieldInfo* f = bindings_.find_field(*rec, fa->field)) {
          const Type* ft = descriptor_type(f->descriptor, interner_);
          set_expr_type(e, ft);
          return ft;
        }
      }
      // 未知 Java 字段：W4 决议；W2 不报错。
      return nullptr;
    }
    return check_field_access(*fa, ctx);
  }
  if (auto* call = dynamic_cast<CallExpr*>(e)) {
    // `super.<方法>(...)`：只许在生命周期体内（TD-F-511），不走通用
    // 调用路径（`super` 不能作值）。
    if (call->callee != nullptr) {
      if (auto* fa2 = dynamic_cast<FieldAccessExpr*>(call->callee)) {
        if (auto* id2 = dynamic_cast<IdentifierExpr*>(fa2->object)) {
          if (id2->name == "super") {
            return check_java_super_call(*call, fa2->field, ctx);
          }
        }
      }
    }
    // Java 调用：先解析接收者 + 方法候选（实参 lambda 须据此定目标），
    // 再检查实参；方法决议是 W4 合成方法降法的事（须按绑定表做重载
    // 决议），W2/W3 只在接收者类型为已绑定 Java 类且方法存在时回填
    // 返回类型，其余返回未知类型、不报错。
    const Type* recv_type = nullptr;
    std::string method_name;
    if (call->callee != nullptr) {
      if (auto* fa2 = dynamic_cast<FieldAccessExpr*>(call->callee)) {
        method_name = fa2->field;
        if (fa2->object != nullptr)
          recv_type = check_java_expr(fa2->object, ctx);
      } else if (auto* id2 = dynamic_cast<IdentifierExpr*>(call->callee)) {
        method_name = id2->name;
        check_java_expr(call->callee, ctx);
      } else {
        check_java_expr(call->callee, ctx);
      }
    }
    // 唯一的参数个数匹配候选：lambda 实参的目标接口来源。
    const MethodInfo* unique_method = nullptr;
    const ClassRecord* recv_rec = nullptr;
    if (recv_type != nullptr && recv_type->kind == TypeKind::Class &&
        !method_name.empty()) {
      std::string binary = recv_type->qualified_name;
      std::replace(binary.begin(), binary.end(), '.', '/');
      recv_rec = bindings_.find_class(binary);
      if (recv_rec != nullptr) {
        auto cands = bindings_.find_methods_by_name(binary, method_name);
        for (const MethodInfo* m : cands) {
          if (m->param_types.size() != call->args.size()) continue;
          if (unique_method != nullptr) {
            unique_method = nullptr;  // 歧义：无唯一目标
            break;
          }
          unique_method = m;
        }
      }
    }
    for (size_t i = 0; i < call->args.size(); ++i) {
      AstExpr* arg = call->args[i];
      if (arg == nullptr) continue;
      if (auto* lam = dynamic_cast<JavaLambdaExpr*>(arg)) {
        const Type* target = nullptr;
        if (unique_method != nullptr && i < unique_method->param_types.size())
          target = descriptor_type(
              unique_method->param_types[i].ToDescriptor(), interner_);
        (void)check_java_lambda(*lam, ctx, target);
      } else {
        check_java_expr(arg, ctx);
      }
    }
    if (unique_method != nullptr) {
      const Type* ret =
          descriptor_return_type(unique_method->descriptor, interner_);
      set_expr_type(e, ret);
      return ret;
    }
    if (recv_rec != nullptr && !method_name.empty()) {
      if (const MethodInfo* m =
              bindings_.find_method(*recv_rec, method_name)) {
        const Type* ret = descriptor_return_type(m->descriptor, interner_);
        set_expr_type(e, ret);
        return ret;
      }
    }
    return nullptr;
  }
  // 其余共享节点（字面量、数组字面量等）走结绳检查。
  return check_expr(e, ctx);
}

// ---------------------------------------------------------------------------
// Expressions
// ---------------------------------------------------------------------------
const Type* Sema::check_expr(AstExpr* e, Ctx& ctx) {
  if (e == nullptr) return nullptr;
  if (auto* lit = dynamic_cast<IntLiteral*>(e)) {
    set_expr_type(e, lit->is_long ? interner_.int64_type()
                                  : interner_.int32_type());
    return expr_type(e);
  }
  if (auto* lit = dynamic_cast<FloatLiteral*>(e)) {
    set_expr_type(e, lit->is_float ? interner_.float32_type()
                                   : interner_.float64_type());
    return expr_type(e);
  }
  if (dynamic_cast<CharLiteral*>(e) != nullptr) {
    set_expr_type(e, interner_.int32_type());
    return expr_type(e);
  }
  if (dynamic_cast<StringLiteral*>(e) != nullptr ||
      dynamic_cast<LongStringLiteral*>(e) != nullptr) {
    set_expr_type(e, interner_.text_type());
    return expr_type(e);
  }
  if (dynamic_cast<BoolLiteral*>(e) != nullptr) {
    set_expr_type(e, interner_.bool_type());
    return expr_type(e);
  }
  if (dynamic_cast<NullLiteral*>(e) != nullptr) {
    set_expr_type(e, interner_.nullable_of(interner_.object_type()));
    return expr_type(e);
  }
  if (auto* id = dynamic_cast<IdentifierExpr*>(e)) {
    if (id->name == "本对象") {
      if (ctx.cls == nullptr) {
        diags_.error("TD-F-301", "本对象只能出现在类方法内", e->range,
                     ctx.file_path);
        return nullptr;
      }
      set_expr_symbol(e, ctx.cls);
      set_expr_type(e, ctx.cls->type);
      return expr_type(e);
    }
    // W8：裸 R 是资源命名空间，不能作值（TD-F-517）。
    if (id->name == "R") {
      diags_.error("TD-F-517",
                   "R 是资源命名空间，不能作值（资源引用须写全为 "
                   "R.<类型>.<名>）",
                   e->range, ctx.file_path);
      return nullptr;
    }
    NameContext nctx{ctx.unit, ctx.cls, ctx.scope, ctx.file_path};
    const Symbol* sym = checker_.resolve_name(id->name, nctx, e->range);
    if (sym == nullptr) return nullptr;
    set_expr_symbol(e, sym);
    if (sym->kind == SymbolKind::Class) {
      set_expr_type(e, sym->type);
      return expr_type(e);
    }
    if (sym->is_method_like()) {
      diags_.error("TD-F-301",
                   "方法“" + id->name + "”须调用，不能作值", e->range,
                   ctx.file_path);
      return nullptr;
    }
    set_expr_type(e, sym->type);
    return expr_type(e);
  }
  if (auto* fa = dynamic_cast<FieldAccessExpr*>(e)) {
    return check_field_access(*fa, ctx);
  }
  if (auto* call = dynamic_cast<CallExpr*>(e)) {
    return check_call(*call, ctx);
  }
  if (auto* ce = dynamic_cast<CreateExpr*>(e)) {
    if (ce->type == nullptr) return nullptr;
    NameContext nctx{ctx.unit, ctx.cls, ctx.scope, ctx.file_path};
    const Type* t = checker_.resolve_type_ref(*ce->type, nctx);
    if (t == nullptr) return nullptr;
    const Type* base = t->nullable ? t->non_nullable(interner_) : t;
    // 第 4 阶段 C3（设计稿 §3.1 / S4-N1）：任务<T> 无公开构造器，只由
    // 异步方法调用与平台 API 产生；用户直接创建报 TD-F-521。
    if (base->kind == TypeKind::Task) {
      diags_.error(kCoroDiagTaskMisuse,
                   "任务<T> 不能由用户代码直接创建（无公开构造器；只由"
                   "异步方法调用与平台 API 产生）",
                   e->range, ctx.file_path);
      return nullptr;
    }
    if (base->kind != TypeKind::Class) {
      diags_.error("TD-F-302",
                   "创建 的目标须为类类型（实际 " + t->to_string() + "）",
                   e->range, ctx.file_path);
      return nullptr;
    }
    const Symbol* cls = table_.lookup_class(base->qualified_name);
    if (cls != nullptr && cls->no_create) {
      diags_.error("TD-F-302",
                   "类“" + base->qualified_name +
                       "”标有 @禁止创建对象，不能创建",
                   e->range, ctx.file_path);
      return nullptr;
    }
    set_expr_type(e, t);
    return expr_type(e);
  }
  if (auto* ix = dynamic_cast<IndexExpr*>(e)) {
    if (ix->object == nullptr || ix->index == nullptr) return nullptr;
    const Type* obj = check_expr(ix->object, ctx);
    const Type* idx = check_expr(ix->index, ctx);
    if (obj == nullptr || idx == nullptr) return nullptr;
    // W8：资源数组 R.<类型>.<名>[下标]——下标须为常量且在范围内。
    if (auto* fa = dynamic_cast<FieldAccessExpr*>(ix->object)) {
      if (fa->is_resource_array) {
        uint32_t index_value = 0;
        if (!check_resource_index(*ix, *fa, ctx, &index_value))
          return nullptr;
        set_expr_type(e, interner_.int32_type());
        return expr_type(e);
      }
    }
    checker_.check_assignable(idx, interner_.int32_type(), ix->index->range,
                              ctx.file_path);
    const Type* base = obj->nullable ? obj->non_nullable(interner_) : obj;
    if (base->kind == TypeKind::Array) {
      set_expr_type(e, base->element);
      return expr_type(e);
    }
    if (base->kind == TypeKind::Class) {
      const Symbol* cls = table_.lookup_class(base->qualified_name);
      if (cls != nullptr) {
        std::vector<const Symbol*> cands =
            table_.lookup_member(cls, "[]");
        const Symbol* m = checker_.resolve_overload(
            cands, {interner_.int32_type()}, e->range, "[]");
        if (m != nullptr) {
          set_expr_callee(e, m);
          FunctionSignature sig = table_.substituted_signature(m, base);
          set_expr_type(e, sig.return_type);
          return expr_type(e);
        }
        return nullptr;
      }
    }
    diags_.error("TD-F-302",
                 "类型“" + obj->to_string() + "”不支持索引访问", e->range,
                 ctx.file_path);
    return nullptr;
  }
  if (auto* cast = dynamic_cast<CastExpr*>(e)) {
    if (cast->expr == nullptr || cast->target == nullptr) return nullptr;
    const Type* from = check_expr(cast->expr, ctx);
    NameContext nctx{ctx.unit, ctx.cls, ctx.scope, ctx.file_path};
    const Type* to = checker_.resolve_type_ref(*cast->target, nctx);
    if (from == nullptr || to == nullptr) return nullptr;
    std::optional<Conversion> conv =
        checker_.conversions().try_convert(from, to);
    if (!conv.has_value() ||
        (conv->step != ConversionStep::Exact &&
         conv->step != ConversionStep::Inherit &&
         conv->step != ConversionStep::Numeric &&
         conv->step != ConversionStep::UserDefined)) {
      diags_.error("TD-F-302",
                   "显式转换不成立（" + from->to_string() + " -> " +
                       to->to_string() + "）",
                   e->range, ctx.file_path);
      return nullptr;
    }
    e->conversion_step = static_cast<int>(conv->step);
    set_expr_type(e, to);
    return expr_type(e);
  }
  if (auto* be = dynamic_cast<BelongsExpr*>(e)) {
    if (be->expr == nullptr || be->target == nullptr) return nullptr;
    const Type* lhs = check_expr(be->expr, ctx);
    NameContext nctx{ctx.unit, ctx.cls, ctx.scope, ctx.file_path};
    const Type* rhs = checker_.resolve_type_ref(*be->target, nctx);
    if (lhs == nullptr || rhs == nullptr) return nullptr;
    if (!checker_.check_belongs(lhs, rhs, e->range, ctx.file_path))
      return nullptr;
    set_expr_type(e, interner_.bool_type());
    return expr_type(e);
  }
  if (auto* bin = dynamic_cast<BinaryExpr*>(e)) {
    if (bin->op == BinaryOp::Assign) return check_assign(*bin, ctx);
    if (bin->op == BinaryOp::Swap) {
      if (bin->lhs == nullptr || bin->rhs == nullptr) return nullptr;
      const Type* lt = check_expr(bin->lhs, ctx);
      const Type* rt = check_expr(bin->rhs, ctx);
      if (lt == nullptr || rt == nullptr) return nullptr;
      if (lt != rt) {
        diags_.error("TD-F-302",
                     "交换两侧类型须一致（" + lt->to_string() + " 与 " +
                         rt->to_string() + "）",
                     e->range, ctx.file_path);
        return nullptr;
      }
      set_expr_type(e, interner_.void_type());
      return expr_type(e);
    }
    return check_binary(*bin, ctx);
  }
  if (auto* un = dynamic_cast<UnaryExpr*>(e)) {
    if (un->operand == nullptr) return nullptr;
    const Type* t = check_expr(un->operand, ctx);
    if (t == nullptr) return nullptr;
    if ((un->op == "+" || un->op == "-") && t->is_numeric()) {
      set_expr_type(e, t);
      return expr_type(e);
    }
    diags_.error("TD-F-302",
                 "一元运算符“" + un->op + "”不适用于类型 " +
                     t->to_string(),
                 e->range, ctx.file_path);
    return nullptr;
  }
  if (auto* tup = dynamic_cast<TupleExpr*>(e)) {
    std::vector<const Type*> elems;
    for (AstExpr* el : tup->elements) {
      const Type* t = check_expr(el, ctx);
      if (t == nullptr) return nullptr;
      elems.push_back(t);
    }
    set_expr_type(e, interner_.tuple_of(elems));
    return expr_type(e);
  }
  if (auto* arr = dynamic_cast<ArrayLiteralExpr*>(e)) {
    const Type* elem = nullptr;
    for (AstExpr* el : arr->elements) {
      if (el == nullptr) continue;
      const Type* t = check_expr(el, ctx);
      if (t == nullptr) return nullptr;
      if (elem == nullptr) {
        elem = t;
      } else if (t != elem) {
        std::optional<Conversion> conv =
            checker_.conversions().try_convert(t, elem);
        if (!conv.has_value() ||
            conv->step == ConversionStep::UserDefined) {
          diags_.error("TD-F-302",
                       "数组字面量元素类型须一致（" + elem->to_string() +
                           " 与 " + t->to_string() + "）",
                       el->range, ctx.file_path);
          return nullptr;
        }
      }
    }
    if (elem == nullptr) elem = interner_.object_type();
    set_expr_type(e, interner_.array_of(elem));
    return expr_type(e);
  }
  if (auto* aw = dynamic_cast<AwaitExpr*>(e)) {
    if (!ctx.in_async) {
      diags_.error("TD-F-304", "“等待”只能出现在异步方法内", e->range,
                   ctx.file_path);
      return nullptr;
    }
    // 第 4 阶段 C2（S4-N2）：操作数是任意表达式，只限定类型为
    // 任务<T>；不是任务类型报 TD-F-518（取代 TD-F-304 的
    // “后必须是方法调用”分支，parser.cpp 同改）。
    // 第 4 阶段 C9 (D-68)：操作数检查时置位 expected_task——操作数
    // 是同名同参不同返回的重载调用时，取返回 任务<T> 的形态
    // （如 等待 请求权限(...) 取任务形态）。
    if (aw->operand == nullptr) return nullptr;
    const Type* saved_expected = ctx.expected_type;
    bool saved_expected_task = ctx.expected_task;
    ctx.expected_type = nullptr;
    ctx.expected_task = true;
    const Type* operand_type = check_expr(aw->operand, ctx);
    ctx.expected_type = saved_expected;
    ctx.expected_task = saved_expected_task;
    if (operand_type == nullptr) return nullptr;
    const Type* base = operand_type->nullable
                           ? operand_type->non_nullable(interner_)
                           : operand_type;
    if (base->kind != TypeKind::Task) {
      diags_.error(kCoroDiagAwaitNotTask,
                   "“等待”的操作数须为 任务<T>（实际 " +
                       operand_type->to_string() + "）",
                   e->range, ctx.file_path);
      return nullptr;
    }
    if (ctx.method_decl != nullptr) {
      if (auto* md = dynamic_cast<MethodDecl*>(ctx.method_decl))
        md->has_await = true;
      else if (auto* pr =
                   dynamic_cast<PropertyReadDecl*>(ctx.method_decl))
        pr->has_await = true;
      else if (auto* pw =
                   dynamic_cast<PropertyWriteDecl*>(ctx.method_decl))
        pw->has_await = true;
    }
    // 等待 产出被等任务的元素类型 T（可参与表达式求值；T = `空`
    // 时为 void，即纯语句形态）。
    const Type* elem = base->element;
    set_expr_type(e, elem != nullptr ? elem : interner_.void_type());
    return expr_type(e);
  }
  if (auto* et = dynamic_cast<EventTriggerExpr*>(e)) {
    if (ctx.cls == nullptr) {
      diags_.error("TD-F-301", "事件触发只能出现在类方法内", e->range,
                   ctx.file_path);
      return nullptr;
    }
    int number = table_.event_number_in_chain(ctx.cls, et->name);
    if (number == 0) {
      diags_.error("TD-F-301",
                   "类“" + ctx.cls->qualified_name + "”上未定义事件“" +
                       et->name + "”",
                   e->range, ctx.file_path);
      return nullptr;
    }
    std::vector<const Symbol*> defs =
        table_.lookup_member(ctx.cls, et->name);
    const Symbol* def = nullptr;
    for (const Symbol* d : defs)
      if (d->kind == SymbolKind::Event) def = d;
    std::vector<const Type*> arg_types;
    for (AstExpr* a : et->args) {
      if (a == nullptr) {
        arg_types.push_back(nullptr);
        continue;
      }
      const Type* t = check_expr(a, ctx);
      if (t == nullptr) return nullptr;
      arg_types.push_back(t);
    }
    if (def != nullptr) {
      const Symbol* m = checker_.resolve_overload({def}, arg_types,
                                                  e->range, et->name);
      if (m == nullptr) return nullptr;
      set_expr_symbol(e, m);
      set_expr_type(e, m->signature.return_type);
    } else {
      set_expr_type(e, interner_.void_type());
    }
    return expr_type(e);
  }
  if (dynamic_cast<CodeExpr*>(e) != nullptr) {
    diags_.error("TD-F-504",
                 "暂不支持：行内 code 表达式（第 1 阶段只接受语句形态的 "
                 "code）",
                 e->range, ctx.file_path);
    return nullptr;
  }
  return nullptr;
}

const Type* Sema::check_binary(BinaryExpr& e, Ctx& ctx) {
  if (e.lhs == nullptr || e.rhs == nullptr) return nullptr;
  // 第 4 阶段 C9 (D-68)：二元运算的操作数不继承外层期望类型（操作数
  // 之间的类型约束由运算符定，外层期望只属于整个二元表达式）。
  const Type* saved_expected = ctx.expected_type;
  bool saved_expected_task = ctx.expected_task;
  ctx.expected_type = nullptr;
  ctx.expected_task = false;
  const Type* lhs = check_expr(e.lhs, ctx);
  const Type* rhs = check_expr(e.rhs, ctx);
  ctx.expected_type = saved_expected;
  ctx.expected_task = saved_expected_task;
  if (lhs == nullptr || rhs == nullptr) return nullptr;
  std::string op_name = binary_op_name(e.op);
  // `空` only takes part in == / !=.
  if (dynamic_cast<const NullLiteral*>(e.lhs) != nullptr ||
      dynamic_cast<const NullLiteral*>(e.rhs) != nullptr) {
    if (op_name == "==" || op_name == "!=") {
      set_expr_type(&e, interner_.bool_type());
      return expr_type(&e);
    }
    diags_.error("TD-F-302", "“空”只参与 == / != 比较", e.range,
                 ctx.file_path);
    return nullptr;
  }
  // Operator overload on a class receiver (e.g. `+`, `?`).
  const Type* lbase =
      lhs->nullable ? lhs->non_nullable(interner_) : lhs;
  if (lbase->kind == TypeKind::Class) {
    const Symbol* cls = table_.lookup_class(lbase->qualified_name);
    if (cls != nullptr) {
      std::vector<const Symbol*> cands =
          table_.lookup_member(cls, op_name);
      if (!cands.empty()) {
        const Symbol* m = checker_.resolve_overload(cands, {rhs}, e.range,
                                                    op_name);
        if (m != nullptr) {
          set_expr_callee(&e, m);
          FunctionSignature sig =
              table_.substituted_signature(m, lbase);
          set_expr_type(&e, sig.return_type);
          return expr_type(&e);
        }
        return nullptr;
      }
    }
  }
  const Type* result =
      checker_.binary_result(op_name, lhs, rhs, e.range, ctx.file_path);
  set_expr_type(&e, result);
  return result;
}

// ---- 资源引用（第 3 段 W8，设计 §6.2）：R.<类型>.<名> ----

bool Sema::is_resource_ref_shape(const FieldAccessExpr& e, std::string* type,
                                 std::string* name) {
  const auto* inner = dynamic_cast<const FieldAccessExpr*>(e.object);
  if (inner == nullptr) return false;
  const auto* root = dynamic_cast<const IdentifierExpr*>(inner->object);
  if (root == nullptr || root->name != "R") return false;
  *type = inner->field;
  *name = e.field;
  return true;
}

bool Sema::is_bare_r_ref(const FieldAccessExpr& e, std::string* field) {
  const auto* root = dynamic_cast<const IdentifierExpr*>(e.object);
  if (root == nullptr || root->name != "R") return false;
  *field = e.field;
  return true;
}

bool Sema::check_resource_namespace_name(const std::string& name,
                                         const SourceRange& range,
                                         const std::string& file_path) {
  if (name != "R") return false;
  diags_.error("TD-F-517",
               "R 是资源命名空间，不可作普通标识符定义（资源引用须写为 "
               "R.<类型>.<名>）",
               range, file_path);
  return true;
}

bool Sema::try_check_resource_ref(FieldAccessExpr& e, Ctx& ctx,
                                  const Type** out_type) {
  std::string type, name;
  if (!is_resource_ref_shape(e, &type, &name)) return false;
  auto fail = [&](const std::string& msg) -> bool {
    diags_.error("TD-F-517", msg, e.range, ctx.file_path);
    *out_type = nullptr;
    return true;
  };
  if (!IsResourceType(type)) {
    return fail("资源类型“" + type +
                "”不在可用类型内（可用：anim、animator、attr、bool、"
                "color、dimen、drawable、id、integer、interpolator、"
                "layout、plurals、string、style、styleable、xml）");
  }
  const ResourcePool* pool = bindings_.resource_pool();
  if (pool == nullptr) {
    return fail("资源引用 R." + type + "." + name +
                " 不存在：未加载任何含资源的依赖（须先经 @外部依赖库 "
                "声明含 R.txt 的 AAR）");
  }
  const FinalResource* f = pool->Find(type, name);
  if (f == nullptr) {
    return fail("资源引用 R." + type + "." + name + " 不存在");
  }
  if (!pool->libraries()[f->winner_library].packaged) {
    return fail("资源引用 R." + type + "." + name +
                " 不存在：所属依赖声明了 不打包=真（资源不打包，"
                "引用须改为打包的依赖）");
  }
  if (f->is_array) {
    e.is_resource_ref = true;
    e.is_resource_array = true;
    e.resource_array_values = f->array_values;
    const Type* t = interner_.array_of(interner_.int32_type());
    set_expr_type(&e, t);
    *out_type = expr_type(&e);
    return true;
  }
  // 标量与 styleable int 行（值为小十进制索引）均作 int32 常量。
  e.is_resource_ref = true;
  e.resource_id = f->final_id;
  set_expr_type(&e, interner_.int32_type());
  *out_type = expr_type(&e);
  return true;
}

bool Sema::check_resource_index(IndexExpr& e, const FieldAccessExpr& base,
                                Ctx& ctx, uint32_t* out_index) {
  std::string type, name;
  is_resource_ref_shape(base, &type, &name);
  const AstExpr* idx_expr = e.index;
  const auto* lit =
      idx_expr == nullptr ? nullptr : dynamic_cast<const IntLiteral*>(idx_expr);
  if (lit == nullptr || lit->value < 0) {
    diags_.error("TD-F-517",
                 "资源数组下标须为常量：R." + type + "." + name +
                     "[下标] 的下标须为非负整数字面量",
                 idx_expr != nullptr ? idx_expr->range : e.range,
                 ctx.file_path);
    return false;
  }
  if (static_cast<uint64_t>(lit->value) >=
      base.resource_array_values.size()) {
    diags_.error("TD-F-517",
                 "资源数组下标越界：R." + type + "." + name + " 只有 " +
                     std::to_string(base.resource_array_values.size()) +
                     " 个成员，下标为 " + std::to_string(lit->value),
                 idx_expr->range, ctx.file_path);
    return false;
  }
  *out_index = static_cast<uint32_t>(lit->value);
  return true;
}

const Type* Sema::check_field_access(FieldAccessExpr& e, Ctx& ctx) {
  // W8 资源引用：R.<类型>.<名> 在此拦截（不走普通字段决议）。
  const Type* res_type = nullptr;
  if (try_check_resource_ref(e, ctx, &res_type)) return res_type;
  // 不完整引用 R.<类型>（无 .<名>）：报 TD-F-517。
  std::string field;
  if (is_bare_r_ref(e, &field)) {
    if (IsResourceType(field)) {
      diags_.error("TD-F-517",
                   "资源引用不完整：R." + field + " 须写全为 R." + field +
                       ".<名>",
                   e.range, ctx.file_path);
    } else {
      diags_.error("TD-F-517",
                   "资源类型“" + field +
                       "”不在可用类型内（可用：anim、animator、attr、"
                       "bool、color、dimen、drawable、id、integer、"
                       "interpolator、layout、plurals、string、style、"
                       "styleable、xml）",
                   e.range, ctx.file_path);
    }
    return nullptr;
  }
  if (e.object == nullptr) return nullptr;
  // 第 4 阶段 C9 (D-68)：字段访问的对象不继承外层期望类型（期望类型
  // 只属于整个字段访问表达式的值，如 许可.已授予 的 逻辑型不约束 许可
  // 本身的求值——许可若是重载调用结果，由其自身位置决议）。
  const Type* saved_expected = ctx.expected_type;
  bool saved_expected_task = ctx.expected_task;
  ctx.expected_type = nullptr;
  ctx.expected_task = false;
  const Type* obj = check_expr(e.object, ctx);
  ctx.expected_type = saved_expected;
  ctx.expected_task = saved_expected_task;
  if (obj == nullptr) return nullptr;
  // Static access through a class name: `类名.字段`. 本对象 is an
  // instance receiver, not a class name (it resolves to the class
  // symbol too, so it needs the explicit exclusion).
  const Symbol* recv_sym = expr_symbol(e.object);
  if (recv_sym != nullptr && recv_sym->kind == SymbolKind::Class &&
      !is_this_expr(e.object)) {
    const Symbol* cls = recv_sym;
    std::vector<const Symbol*> members =
        table_.lookup_member_local(cls, e.field);
    for (const Symbol* m : members) {
      if (m->kind == SymbolKind::Field && m->is_static) {
        set_expr_symbol(&e, m);
        set_expr_type(&e, m->type);
        return expr_type(&e);
      }
    }
    diags_.error("TD-F-301",
                 "类“" + cls->qualified_name + "”上未找到静态字段“" +
                     e.field + "”",
                 e.range, ctx.file_path);
    return nullptr;
  }
  PropertyResolution pr =
      checker_.resolve_property(obj, e.field, false, e.range);
  if (pr.kind == PropertyResolution::Kind::NotFound) return nullptr;
  if (pr.kind == PropertyResolution::Kind::Field) {
    set_expr_symbol(&e, pr.symbol);
    set_expr_type(&e, pr.type);
  } else {
    e.is_property_access = true;
    set_field_accessor(&e, pr.symbol);
    set_expr_type(&e, pr.type);
  }
  return expr_type(&e);
}

// B2-E10：从表达式读整数字面量值——声明里的默认 -1 解析为
// UnaryExpr("-", IntLiteral(1))，不是 IntLiteral(-1)；请求码
// 校验（TD-F-516）只认 IntLiteral 时，省略请求码的调用（默认 -1）
// 会误报。显式 -1 与变量/表达式仍按原规则处理：只有字面量 -1
// 或 0–65535 的字面量才通过。
static std::optional<long long> int_literal_value(const AstExpr* e) {
  if (e == nullptr) return std::nullopt;
  if (const auto* lit = dynamic_cast<const IntLiteral*>(e)) {
    return lit->value;
  }
  if (const auto* un = dynamic_cast<const UnaryExpr*>(e)) {
    if (!un->is_postfix && un->op == "-") {
      if (const auto* inner =
              dynamic_cast<const IntLiteral*>(un->operand)) {
        return -inner->value;
      }
    }
  }
  return std::nullopt;
}

const Type* Sema::check_call(CallExpr& e, Ctx& ctx) {
  if (e.callee == nullptr) return nullptr;
  // 第 4 阶段 C9 (D-68)：取走外层期望类型（供本次重载决议用）并清掉——
  // 接收者与实参不继承外层期望类型（它们的期望类型由各自位置定，
  // 解析前未知）；决议完成前外层期望类型不复位（中途返回即丢弃）。
  const Type* outer_expected = ctx.expected_type;
  bool outer_expected_task = ctx.expected_task;
  ctx.expected_type = nullptr;
  ctx.expected_task = false;
  // Callee shapes: bare Ident (method of the current class) or
  // FieldAccess (receiver.method).
  std::string method_name;
  const Type* receiver_type = nullptr;
  const Symbol* receiver_class_sym = nullptr;
  bool receiver_is_class = false;
  bool receiver_is_this = false;
  if (auto* id = dynamic_cast<IdentifierExpr*>(e.callee)) {
    method_name = id->name;
    if (ctx.cls == nullptr) {
      diags_.error("TD-F-301",
                   "方法调用“" + method_name + "”只能出现在类方法内",
                   e.range, ctx.file_path);
      return nullptr;
    }
    receiver_type = ctx.cls->type;
    receiver_class_sym = ctx.cls;
    receiver_is_this = true;
  } else if (auto* fa = dynamic_cast<FieldAccessExpr*>(e.callee)) {
    method_name = fa->field;
    AstExpr* recv = fa->object;
    if (recv == nullptr) return nullptr;
    receiver_type = check_expr(recv, ctx);
    if (receiver_type == nullptr) return nullptr;
    const Symbol* recv_sym = expr_symbol(recv);
    if (recv_sym != nullptr && recv_sym->kind == SymbolKind::Class &&
        !is_this_expr(recv)) {
      receiver_is_class = true;
      receiver_class_sym = recv_sym;
    }
  } else {
    diags_.error("TD-F-301", "调用目标须为方法名或“对象.方法”形态",
                 e.range, ctx.file_path);
    return nullptr;
  }

  const Type* recv_base =
      receiver_type->nullable ? receiver_type->non_nullable(interner_)
                              : receiver_type;
  const Symbol* recv_cls = receiver_class_sym;
  if (recv_cls == nullptr && recv_base->kind == TypeKind::Class)
    recv_cls = table_.lookup_class(recv_base->qualified_name);
  if (recv_cls == nullptr && recv_base->kind == TypeKind::Text)
    recv_cls = table_.lookup_class("文本");  // built-in class 文本
  // 第 4 阶段 C3：任务<T> 的成员（取消/是否完成/错误码等）在 stdlib
  // 任务.t 的泛型类 任务<T> 上声明；Task 类型本身无类符号可查，映射
  // 到该泛型类声明上决议（成员类型不涉 T，无须代入）。无声明时
  // （sema 单元测试）recv_cls 仍为空，按原路报 TD-F-301。
  if (recv_cls == nullptr && recv_base->kind == TypeKind::Task)
    recv_cls = table_.lookup_task_class();
  if (recv_cls == nullptr) {
    diags_.error("TD-F-301",
                 "类型“" + receiver_type->to_string() + "”上未找到方法“" +
                     method_name + "”",
                 e.range, ctx.file_path);
    return nullptr;
  }

  // `标题()` form: the name resolves to a property, not a method.
  // (Field first, then 取/置 accessor -- same order as reads.)
  if (table_.lookup_field(recv_cls, method_name) == nullptr) {
    std::vector<const Symbol*> acc =
        table_.lookup_member(recv_cls, "取" + method_name);
    if (acc.empty())
      acc = table_.lookup_member(recv_cls, "置" + method_name);
    if (acc.empty())
      acc = table_.lookup_member(recv_cls, method_name);
    for (const Symbol* a : acc) {
      if (a->kind == SymbolKind::PropertyRead ||
          a->kind == SymbolKind::PropertyWrite) {
        e.is_property_call = true;
        diags_.error("TD-F-204",
                     "属性访问器不可作普通方法调用（读请用“对象." +
                         method_name + "”，写请用赋值）",
                     e.range, ctx.file_path);
        return nullptr;
      }
    }
  }

  // Built-in: 文本.输出 -> CallBuiltin td_print. (Text is a TypeKind,
  // not a class name, so test the kind, not qualified_name.)
  bool is_text_output = recv_base->kind == TypeKind::Text &&
                        method_name == "输出";

  std::vector<const Symbol*> candidates =
      table_.lookup_member(recv_cls, method_name);
  std::vector<const Symbol*> method_cands;
  for (const Symbol* c : candidates)
    if (c->is_method_like() && c->kind != SymbolKind::Event)
      method_cands.push_back(c);
  if (method_cands.empty()) {
    diags_.error("TD-F-301",
                 "类型“" + receiver_type->to_string() + "”上未找到方法“" +
                     method_name + "”",
                 e.range, ctx.file_path);
    return nullptr;
  }
  // Instance method through a class name (not an object) is an error.
  if (receiver_is_class) {
    bool any_static = false;
    for (const Symbol* c : method_cands)
      if (c->is_static) any_static = true;
    if (!any_static) {
      diags_.error("TD-F-301",
                   "实例方法“" + method_name + "”须经对象调用", e.range,
                   ctx.file_path);
      return nullptr;
    }
  }
  // Argument types (holes -> nullptr; overload resolution treats a hole
  // as "must have a default" -- see TypeChecker::resolve_overload).
  std::vector<const Type*> arg_types;
  for (AstExpr* a : e.args) {
    if (a == nullptr) {
      arg_types.push_back(nullptr);
      continue;
    }
    const Type* t = check_expr(a, ctx);
    if (t == nullptr) return nullptr;
    arg_types.push_back(t);
  }
  // 第 4 阶段 C3：任务组.启动 只许异步方法调用（设计稿 §3.3 /
  // S4-C12 (b1)；操作数不是异步方法调用报 TD-F-521）。启动的形参在
  // stdlib 任务.t 里写作 对象 是占位——声明处无法写出“异步调用”这
  // 一形态，故此处不走普通重载/实参检查，改做形态检查：实参须恰为
  // 一个 CallExpr，且其决议目标为 @异步方法。参数个数不对时落回
  // 普通流程（TD-F-301，无匹配重载）。（C4：异步调用在调用点已
  // 返回 任务<T>，此处只查形态，不按形参类型检查实参。）
  if (method_name == "启动" && recv_cls != nullptr &&
      recv_cls->name == "任务组" && !method_cands.empty() &&
      e.args.size() == 1) {
    const Symbol* start_callee = nullptr;
    for (const Symbol* c : method_cands)
      if (c->is_method_like()) {
        start_callee = c;
        break;
      }
    if (start_callee != nullptr) {
      bool operand_is_async_call = false;
      if (auto* arg_call = dynamic_cast<CallExpr*>(e.args[0])) {
        const Symbol* inner = expr_callee(arg_call);
        operand_is_async_call = inner != nullptr && inner->is_async;
      }
      if (!operand_is_async_call) {
        diags_.error(kCoroDiagTaskMisuse,
                     "任务组.启动 的操作数须为异步方法调用（已存在的"
                     "任务不能事后加入组）",
                     e.range, ctx.file_path);
        return nullptr;
      }
      e.filled_args = e.args;
      set_expr_callee(&e, start_callee);
      set_expr_type(&e, interner_.void_type());
      return expr_type(&e);
    }
  }
  const Symbol* callee = checker_.resolve_overload(method_cands, arg_types,
                                                    e.range, method_name,
                                                    outer_expected,
                                                    outer_expected_task);
  if (callee == nullptr) return nullptr;
  if (receiver_is_class && !callee->is_static) {
    diags_.error("TD-F-301",
                 "实例方法“" + method_name + "”须经对象调用", e.range,
                 ctx.file_path);
    return nullptr;
  }
  // Default-parameter filling (design §2.7.2): moves explicit args into
  // filled_args; default/hole slots are cloned from the declaration.
  std::vector<AstExpr*> filled;
  if (!checker_.fill_defaults(callee, e.args, filled, e.range,
                              ctx.file_path))
    return nullptr;
  const MethodDecl* decl = find_method_decl(callee);
  for (size_t i = 0; i < filled.size(); ++i) {
    if (filled[i] != nullptr) {
      // Explicit argument: type-check against its parameter.
      const Type* param_type = callee->signature.params[i].type;
      const Type* arg_type = expr_type(filled[i]);
      if (arg_type != nullptr && param_type != nullptr) {
        std::optional<Conversion> conv = checker_.check_assignable(
            arg_type, param_type, e.range, ctx.file_path,
            dynamic_cast<const NullLiteral*>(filled[i]) != nullptr);
        if (conv.has_value()) {
          filled[i]->conversion_step = static_cast<int>(conv->step);
          set_expr_converter(filled[i], conv->converter);
        }
      }
      continue;
    }
    if (decl == nullptr || i >= decl->params.size() ||
        decl->params[i].default_expr == nullptr) {
      diags_.error("TD-F-303",
                   "默认参数缺失：参数“" + callee->signature.params[i].name +
                       "”无默认值",
                   e.range, ctx.file_path);
      return nullptr;
    }
    filled[i] = clone_expr(decl->params[i].default_expr);
    const Type* dt = check_expr(filled[i], ctx);
    if (dt != nullptr) {
      std::optional<Conversion> conv = checker_.check_assignable(
          dt, callee->signature.params[i].type, e.range, ctx.file_path);
      if (conv.has_value()) {
        filled[i]->conversion_step = static_cast<int>(conv->step);
        set_expr_converter(filled[i], conv->converter);
      }
    }
  }
  e.filled_args = filled;
  set_expr_callee(&e, callee);
  // Built-in 文本.输出 -> td_print, in BOTH receiver shapes: a 文本 value
  // (`s.输出(...)`, is_text_output) and the static form (`文本.输出(...)`,
  // whose callee is the builtin method symbol registered by
  // SymbolTable::ensure_builtins). The integration contract with the B/D
  // routes requires the static form to resolve to CallBuiltin too.
  // D-INT-16: once the real class 文本 exists (stdlib, package 结绳.安卓),
  // the static form resolves to its declared (placeholder) method
  // (qualified_name "结绳.安卓.文本.输出", is_builtin false), not the
  // builtin stub -- so neither of the two tests above fires and the call
  // used to fall through to the placeholder method, whose mangled name
  // is never emitted (placeholder methods don't enter IR): the greeting
  // .so referenced an undefined `td_结绳.安卓.文本.输出.输出`. The receiver
  // class being 文本 is what makes it the builtin, whichever declaration
  // won overload resolution.
  bool recv_is_text_class =
      recv_cls != nullptr && recv_cls->name == "文本";
  if (is_text_output ||
      (receiver_is_class && recv_is_text_class &&
       method_name == "输出") ||
      (callee->is_builtin && callee->qualified_name == "文本.输出")) {
    e.is_builtin_call = true;
    e.builtin_name = "td_print";
  }
  // 第 4 阶段 C9：返回类型须在内置映射前算出——请求权限 的内置名按
  // 决议到的重载返回类型选（逻辑型 → td_request_permission 事件形态；
  // 任务<权限结果> → td_request_permission_task 任务形态）。异步包装
  // （is_async → 任务<T>）仍在块后做（请求权限不是异步方法，不影响）。
  FunctionSignature sig = table_.substituted_signature(callee, recv_base);
  const Type* ret = sig.return_type != nullptr ? sig.return_type
                                               : interner_.void_type();
  // Built-in: 活动权限/广播方法 -> CallBuiltin td_request_permission 等
  // （设计 §3.1/§1.2.8，W5/W6）。接收者须派生自 活动；不是活动时按
  // 普通方法调用走（前面已按 TD-F-301 报错或决议到声明方法）。
  // 请求权限 / 注册广播接收器须把事件号传进运行时（W5 契约：运行时
  // 推不出事件号），请求码按调用点确定性分配（S2-N22）。
  if (!e.is_builtin_call) {
    static const std::pair<const char*, const char*> kPermissionBuiltins[] = {
        {"权限已授予", "td_check_permission"},
        {"应显示权限说明", "td_should_show_rationale"},
        {"注册广播接收器", "td_register_receiver"},
        // 第 4 阶段 B1-1：通知任务形态（设计稿 §3；D-81）——
        // 活动.发送通知(标题, 正文): 任务<空> → td_notify_post_task
        // （操作数 [接收者, 标题, 正文]；无事件号/请求码，与
        // td_tts_speak_task / td_broadcast_send 同款）。
        {"发送通知", "td_notify_post_task"},
        // 第 3 件：发送广播（无事件号/请求码，操作数只 [接收者, 动作]；
        // 见下方“注销广播接收器不带事件号/请求码”的注释）。
        {"发送广播", "td_broadcast_send"},
        // 第 3 段 W6：启动活动并等待返回 / 注销广播接收器。
        {"启动活动并等待返回", "td_start_activity_for_result"},
        {"注销广播接收器", "td_unregister_receiver_action"},
    };
    const char* builtin = nullptr;
    for (const auto& kv : kPermissionBuiltins)
      if (method_name == kv.first) builtin = kv.second;
    // 第 4 阶段 E2（设计稿 §3.3）：桥方法 → CallBuiltin td_bridge_next_*
    // （每桥方法一个 C 入口，入口即知事件号与结果构造器，不用再传事件号
    // 参数）。与 td_request_permission_task / td_tts_speak_task 同款：
    // 只在接收者派生自 活动 时映射（下方 is_derived_from 检查），
    // 否则按普通占位方法走（非活动对象上调在决议时已报 TD-F-301）。
    if (builtin == nullptr) {
      static const std::pair<const char*, const char*> kBridgeBuiltins[] = {
          {"下一次按键按下", "td_bridge_next_key_down"},
          {"下一次按键抬起", "td_bridge_next_key_up"},
          {"下一次触摸按下", "td_bridge_next_touch_down"},
          {"下一次触摸抬起", "td_bridge_next_touch_up"},
          {"下一次广播", "td_bridge_next_broadcast"},
          {"下一次网页加载完毕", "td_bridge_next_page_finished"},
          // 第 4 阶段 B1-3：语音朗读停止的桥方法（设计稿 §4；D-83）
          // → td_bridge_next_tts_stop（事件 19 号，结果即话语编号文本）。
          {"下一次语音朗读停止", "td_bridge_next_tts_stop"},
          // 桥第二批（设计稿 stage4/STAGE4-BRIDGE-BATCH2-DESIGN.md
          // §3.1；S4-E10/E12/E13/E14）：4 个新桥方法。超时重载与无超时
          // 形态同名同入口，IR 段按签名里的“超时”形参拆 deadline
          // （见 src/ir/ir_builder.cpp 的桥分支）。
          {"下一次获得返回数据", "td_bridge_next_activity_result"},
          {"下一次悬浮窗触摸", "td_bridge_next_overlay_touch"},
          {"下一次语音合成就绪", "td_bridge_next_tts_ready"},
          {"下一次网页加载进度", "td_bridge_next_page_progress"},
      };
      for (const auto& kv : kBridgeBuiltins)
        if (method_name == kv.first) builtin = kv.second;
    }
    // 第 4 阶段 C9：请求权限 不进上表——两形态同名，内置名按返回类型选。
    if (builtin == nullptr && method_name == "请求权限") {
      const Type* ret_base =
          ret->nullable ? ret->non_nullable(interner_) : ret;
      builtin = (ret_base->kind == TypeKind::Task)
                    ? "td_request_permission_task"
                    : "td_request_permission";
    }
    if (builtin != nullptr) {
      const Symbol* activity_sym =
          table_.lookup_class("结绳.安卓.活动");
      if (activity_sym == nullptr)
        activity_sym = table_.lookup_class("活动");
      if (activity_sym != nullptr &&
          table_.is_derived_from(recv_cls, activity_sym)) {
        e.is_builtin_call = true;
        e.builtin_name = builtin;
        if (method_name == "请求权限") {
          e.builtin_event_no =
              table_.event_number_in_chain(recv_cls, "申请权限完毕");
          e.builtin_request_code = next_permission_request_code_++;
          if (next_permission_request_code_ > 65535)
            next_permission_request_code_ = 1;
        } else if (method_name == "注册广播接收器") {
          e.builtin_event_no =
              table_.event_number_in_chain(recv_cls, "获得广播");
        } else if (method_name == "启动活动并等待返回") {
          e.builtin_event_no =
              table_.event_number_in_chain(recv_cls, "获得返回数据");
          // 请求码：filled_args[1]（省略时类型检查器已填入默认 -1）。
          // -1 = 编译器按调用点确定性分配（S2-N22 同款规则）；显式码
          // 须为 0–65535 的整数字面量，否则 TD-F-516（C-18：全仓核对
          // TD-F-516 空闲，见 stage3/STAGE3-REPORT.md 的 W6 一节）。
          // 变量/表达式不能作请求码：运行时按 (kind, code) 查表，码须
          // 在编译期确定，否则结果事件无法路由。
          int code = -1;
          bool code_ok = false;
          if (e.filled_args.size() > 1 && e.filled_args[1] != nullptr) {
            // B2-E10：默认 -1 是 UnaryExpr("-", 1)，须经
            // int_literal_value 读值（只认 IntLiteral 时省略调用误报）。
            std::optional<long long> v =
                int_literal_value(e.filled_args[1]);
            if (v.has_value()) {
              if (*v == -1) {
                code = next_activity_request_code_++;
                if (next_activity_request_code_ > 65535)
                  next_activity_request_code_ = 1;
                code_ok = true;
              } else if (*v >= 0 && *v <= 65535) {
                code = static_cast<int>(*v);
                code_ok = true;
              }
            }
          }
          if (!code_ok) {
            diags_.error(
                "TD-F-516",
                "启动活动并等待返回的请求码须为 0–65535 的整数字面量"
                "（-1 表示由编译器分配）",
                e.range, ctx.file_path);
            return nullptr;
          }
          e.builtin_request_code = code;
          // 请求码已由 builtin_request_code 承载：IR 的内置分支按
          // [接收者, 显式实参..., 事件号, 请求码] 拼操作数，filled_args
          // 里的用户实参须去掉，否则 IR 会把它当成第二个显式实参。
          e.filled_args.pop_back();
        } else if (method_name == "下一次获得返回数据") {
          e.builtin_event_no =
              table_.event_number_in_chain(recv_cls, "获得返回数据");
          // 请求码规则与 启动活动并等待返回 相同（桥第二批设计 §5；
          // TD-F-516）：filled_args[1]（省略时已填默认 -1）须为 -1 或
          // 0–65535 的整数字面量。不同点：不 pop——IR 的桥分支按
          // [接收者, 显式实参..., deadline_ms] 拼操作数，请求码须留在
          // filled_args 里作显式实参（C 签名
          // td_bridge_next_activity_result(handle, intent, request_code,
          // deadline_ms)，事件号不传、入口即知事件 3 号）；-1 分配出的
          // 确定码写回一个合成 IntLiteral（仿默认填充的写法：建字面量
          // → check_expr → check_assignable）。
          int code = -1;
          bool code_ok = false;
          if (e.filled_args.size() > 1 && e.filled_args[1] != nullptr) {
            // B2-E10：默认 -1 是 UnaryExpr("-", 1)，须经
            // int_literal_value 读值（只认 IntLiteral 时省略调用误报）。
            std::optional<long long> v =
                int_literal_value(e.filled_args[1]);
            if (v.has_value()) {
              if (*v == -1) {
                code = next_activity_request_code_++;
                if (next_activity_request_code_ > 65535)
                  next_activity_request_code_ = 1;
                code_ok = true;
              } else if (*v >= 0 && *v <= 65535) {
                code = static_cast<int>(*v);
                code_ok = true;
              }
            }
          }
          if (!code_ok) {
            diags_.error(
                "TD-F-516",
                "下一次获得返回数据的请求码须为 0–65535 的整数字面量"
                "（-1 表示由编译器分配）",
                e.range, ctx.file_path);
            return nullptr;
          }
          e.builtin_request_code = code;
          auto* code_lit = arena_.make<IntLiteral>();
          code_lit->text = std::to_string(code);
          code_lit->value = code;
          code_lit->is_long = false;
          code_lit->range = e.range;
          const Type* code_type = check_expr(code_lit, ctx);
          if (code_type != nullptr) {
            std::optional<Conversion> conv = checker_.check_assignable(
                code_type, callee->signature.params[1].type, e.range,
                ctx.file_path);
            if (conv.has_value()) {
              code_lit->conversion_step = static_cast<int>(conv->step);
              set_expr_converter(code_lit, conv->converter);
            }
          }
          e.filled_args[1] = code_lit;
        }
        // 注销广播接收器与发送广播不带事件号/请求码：前者运行时按
        // 动作名查表，后者无事件可等、动作随显式实参走。
      }
    }
    // 第 4 阶段 C10（D-72）：TextToSpeech.朗读(话语): 任务<空> → 内置
    // td_tts_speak_task（操作数 [接收者, 话语]；无事件号/请求码——
    // 事件号固定 14–17，句柄由运行时按朗读序号分配）。只在接收者
    // 是 TextToSpeech 且决议到的返回类型为任务形态时映射；其它
    // 同名方法（如别的类上的 朗读）按普通方法调用走。
    if (!e.is_builtin_call && method_name == "朗读" &&
        recv_cls != nullptr &&
        recv_cls->qualified_name == "android.speech.tts.TextToSpeech") {
      const Type* ret_base =
          ret->nullable ? ret->non_nullable(interner_) : ret;
      if (ret_base->kind == TypeKind::Task) {
        e.is_builtin_call = true;
        e.builtin_name = "td_tts_speak_task";
      }
    }
  }
  // 第 4 阶段 C4（设计稿 §4.2）：调用异步方法得 `任务<T>`（热启动；
  // 任务对象在调用点创建，IR 段降法见 IrBuilder）。C2 之前此处返回
  // 结果类型 T，`等待 异步调用()` 因操作数非任务而报 TD-F-518；
  // C4 起调用点类型即任务，等待编过（test_await_async_call_reports_518
  // 改向，见 tests/sema/test_sema.cpp）。（sig/ret 已在内置映射前算出，见上。）
  if (callee->is_async) ret = interner_.task_of(ret);
  set_expr_type(&e, ret);
  (void)receiver_is_this;
  return expr_type(&e);
}

const Type* Sema::check_assign(BinaryExpr& e, Ctx& ctx) {
  if (e.lhs == nullptr || e.rhs == nullptr) return nullptr;
  // Right-hand side first (evaluation order: object, then value -- for
  // field writes the object is checked inside the lhs handling below;
  // plain Ident/Index lhs has no object to evaluate first).
  const Type* rhs_type = check_expr(e.rhs, ctx);
  if (rhs_type == nullptr) return nullptr;

  // W8：资源引用是常量，不可作赋值目标（TD-F-517）。
  if (auto* fa = dynamic_cast<FieldAccessExpr*>(e.lhs)) {
    std::string type, name;
    if (is_resource_ref_shape(*fa, &type, &name) ||
        is_bare_r_ref(*fa, &type)) {
      diags_.error("TD-F-517", "资源引用是常量，不可赋值", e.lhs->range,
                   ctx.file_path);
      return nullptr;
    }
  }
  if (auto* ix = dynamic_cast<IndexExpr*>(e.lhs)) {
    if (auto* fa = dynamic_cast<FieldAccessExpr*>(ix->object)) {
      std::string type, name;
      if (is_resource_ref_shape(*fa, &type, &name)) {
        diags_.error("TD-F-517", "资源引用是常量，不可赋值", e.lhs->range,
                     ctx.file_path);
        return nullptr;
      }
    }
  }
  if (auto* id_lhs = dynamic_cast<IdentifierExpr*>(e.lhs)) {
    if (id_lhs->name == "R") {
      diags_.error("TD-F-517",
                   "R 是资源命名空间，不能作值（资源引用须写全为 "
                   "R.<类型>.<名>）",
                   e.lhs->range, ctx.file_path);
      return nullptr;
    }
  }

  const Type* lhs_type = nullptr;
  bool is_null_assign = dynamic_cast<const NullLiteral*>(e.rhs) != nullptr;
  if (auto* id = dynamic_cast<IdentifierExpr*>(e.lhs)) {
    NameContext nctx{ctx.unit, ctx.cls, ctx.scope, ctx.file_path};
    const Symbol* sym = checker_.resolve_name(id->name, nctx, e.lhs->range);
    if (sym == nullptr) return nullptr;
    if (sym->is_const) {
      diags_.error("TD-F-310",
                   "不可给常量“" + id->name + "”赋值", e.lhs->range,
                   ctx.file_path);
      return nullptr;
    }
    if (sym->kind == SymbolKind::Class || sym->is_method_like()) {
      diags_.error("TD-F-301",
                   "“" + id->name + "”不是可赋值的左值", e.lhs->range,
                   ctx.file_path);
      return nullptr;
    }
    set_expr_symbol(e.lhs, sym);
    lhs_type = sym->type;
  } else if (auto* fa = dynamic_cast<FieldAccessExpr*>(e.lhs)) {
    if (fa->object == nullptr) return nullptr;
    const Type* obj = check_expr(fa->object, ctx);
    if (obj == nullptr) return nullptr;
    PropertyResolution pr =
        checker_.resolve_property(obj, fa->field, true, fa->range);
    if (pr.kind == PropertyResolution::Kind::NotFound) return nullptr;
    if (pr.kind == PropertyResolution::Kind::Field) {
      set_expr_symbol(e.lhs, pr.symbol);
      lhs_type = pr.type;
      if (pr.symbol != nullptr && pr.symbol->is_const) {
        diags_.error("TD-F-310",
                     "不可给常量“" + fa->field + "”赋值", e.lhs->range,
                     ctx.file_path);
        return nullptr;
      }
    } else {
      fa->is_property_access = true;
      set_field_accessor(fa, pr.symbol);
      lhs_type = pr.type;
    }
  } else if (auto* ix = dynamic_cast<IndexExpr*>(e.lhs)) {
    if (ix->object == nullptr || ix->index == nullptr) return nullptr;
    const Type* obj = check_expr(ix->object, ctx);
    const Type* idx = check_expr(ix->index, ctx);
    if (obj == nullptr || idx == nullptr) return nullptr;
    checker_.check_assignable(idx, interner_.int32_type(),
                              ix->index->range, ctx.file_path);
    const Type* base = obj->nullable ? obj->non_nullable(interner_) : obj;
    if (base->kind == TypeKind::Array) {
      lhs_type = base->element;
    } else if (base->kind == TypeKind::Class) {
      const Symbol* cls = table_.lookup_class(base->qualified_name);
      if (cls == nullptr) return nullptr;
      std::vector<const Symbol*> cands =
          table_.lookup_member(cls, "[]=");
      const Symbol* m = checker_.resolve_overload(
          cands, {interner_.int32_type(), rhs_type}, e.range, "[]=");
      if (m == nullptr) return nullptr;
      set_expr_callee(e.lhs, m);
      lhs_type = m->signature.params.size() >= 2
                     ? m->signature.params[1].type
                     : nullptr;
    } else {
      diags_.error("TD-F-302",
                   "类型“" + obj->to_string() + "”不支持索引赋值", e.range,
                   ctx.file_path);
      return nullptr;
    }
  } else {
    diags_.error("TD-F-301", "赋值目标不是左值", e.lhs->range,
                 ctx.file_path);
    return nullptr;
  }
  if (lhs_type == nullptr) return nullptr;
  // `空` assigns only to nullable types (and takes part in no step).
  if (is_null_assign) {
    if (!lhs_type->nullable) {
      diags_.error("TD-F-302",
                   "类型不匹配（期望 " + lhs_type->to_string() +
                       "，实际 空；空只能赋给可空类型）",
                   e.rhs->range, ctx.file_path);
      return nullptr;
    }
    e.conversion_step = static_cast<int>(ConversionStep::Inherit);
    set_expr_type(&e, lhs_type);
    return expr_type(&e);
  }
  // Step 6: tuple construction into a class type.
  if (dynamic_cast<const TupleExpr*>(e.rhs) != nullptr &&
      lhs_type->kind == TypeKind::Class) {
    const auto* tup = dynamic_cast<const TupleExpr*>(e.rhs);
    const Symbol* conv = checker_.conversions().find_tuple_construct(
        rhs_type, lhs_type, tup->elements.size());
    if (conv != nullptr) {
      e.conversion_step = static_cast<int>(ConversionStep::TupleConstruct);
      set_expr_type(&e, lhs_type);
      return expr_type(&e);
    }
  }
  std::optional<Conversion> conv = checker_.check_assignable(
      rhs_type, lhs_type, e.rhs->range, ctx.file_path, false);
  if (!conv.has_value()) return nullptr;
  e.conversion_step = static_cast<int>(conv->step);
  set_expr_converter(&e, conv->converter);
  set_expr_type(&e, lhs_type);
  return expr_type(&e);
}

const MethodDecl* Sema::find_method_decl(const Symbol* sym) {
  auto it = method_decls_.find(sym);
  return it == method_decls_.end() ? nullptr : it->second;
}

// Deep-copy an expression subtree into the arena (default-argument
// cloning). TypeRefs are shared (source nodes, immutable); resolved_*
// write-backs are NOT copied (the clone is re-checked).
AstExpr* Sema::clone_expr(const AstExpr* e) {
  if (e == nullptr) return nullptr;
  auto copy_range = [](AstExpr* out, const AstExpr* src) {
    out->range = src->range;
    return out;
  };
  if (const auto* n = dynamic_cast<const IntLiteral*>(e)) {
    auto* out = arena_.make<IntLiteral>();
    out->text = n->text;
    out->value = n->value;
    out->is_long = n->is_long;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const FloatLiteral*>(e)) {
    auto* out = arena_.make<FloatLiteral>();
    out->text = n->text;
    out->value = n->value;
    out->is_float = n->is_float;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const CharLiteral*>(e)) {
    auto* out = arena_.make<CharLiteral>();
    out->text = n->text;
    out->value = n->value;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const StringLiteral*>(e)) {
    auto* out = arena_.make<StringLiteral>();
    out->text = n->text;
    out->value = n->value;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const LongStringLiteral*>(e)) {
    auto* out = arena_.make<LongStringLiteral>();
    out->text = n->text;
    out->value = n->value;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const BoolLiteral*>(e)) {
    auto* out = arena_.make<BoolLiteral>();
    out->value = n->value;
    return copy_range(out, e);
  }
  if (dynamic_cast<const NullLiteral*>(e) != nullptr) {
    return copy_range(arena_.make<NullLiteral>(), e);
  }
  if (const auto* n = dynamic_cast<const IdentifierExpr*>(e)) {
    auto* out = arena_.make<IdentifierExpr>();
    out->name = n->name;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const PropertyRefExpr*>(e)) {
    auto* out = arena_.make<PropertyRefExpr>();
    out->name = n->name;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const FieldAccessExpr*>(e)) {
    auto* out = arena_.make<FieldAccessExpr>();
    out->object = clone_expr(n->object);
    out->field = n->field;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const CallExpr*>(e)) {
    auto* out = arena_.make<CallExpr>();
    out->callee = clone_expr(n->callee);
    for (AstExpr* a : n->args) out->args.push_back(clone_expr(a));
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const IndexExpr*>(e)) {
    auto* out = arena_.make<IndexExpr>();
    out->object = clone_expr(n->object);
    out->index = clone_expr(n->index);
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const CreateExpr*>(e)) {
    auto* out = arena_.make<CreateExpr>();
    out->type = n->type;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const CastExpr*>(e)) {
    auto* out = arena_.make<CastExpr>();
    out->expr = clone_expr(n->expr);
    out->target = n->target;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const BelongsExpr*>(e)) {
    auto* out = arena_.make<BelongsExpr>();
    out->expr = clone_expr(n->expr);
    out->target = n->target;
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const BinaryExpr*>(e)) {
    auto* out = arena_.make<BinaryExpr>();
    out->op = n->op;
    out->lhs = clone_expr(n->lhs);
    out->rhs = clone_expr(n->rhs);
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const UnaryExpr*>(e)) {
    auto* out = arena_.make<UnaryExpr>();
    out->op = n->op;
    out->operand = clone_expr(n->operand);
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const TupleExpr*>(e)) {
    auto* out = arena_.make<TupleExpr>();
    for (AstExpr* el : n->elements) out->elements.push_back(clone_expr(el));
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const ArrayLiteralExpr*>(e)) {
    auto* out = arena_.make<ArrayLiteralExpr>();
    for (AstExpr* el : n->elements) out->elements.push_back(clone_expr(el));
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const AwaitExpr*>(e)) {
    auto* out = arena_.make<AwaitExpr>();
    out->operand = clone_expr(n->operand);
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const EventTriggerExpr*>(e)) {
    auto* out = arena_.make<EventTriggerExpr>();
    out->name = n->name;
    for (AstExpr* a : n->args) out->args.push_back(clone_expr(a));
    return copy_range(out, e);
  }
  if (const auto* n = dynamic_cast<const CodeExpr*>(e)) {
    auto* out = arena_.make<CodeExpr>();
    out->form = n->form;
    out->fragment = n->fragment;
    return copy_range(out, e);
  }
  return nullptr;
}

}  // namespace tiedirect
