// symbol_table.h -- Symbol table: class/package/member registration,
// member lookup (incl. base-chain), lexical scopes.
//
// Design refs: STAGE1-DESIGN.md §2.7.2 (Symbol/Scope sketch), §1.5
// (global registry: vector + name index; cross-TU sharing is stage 4,
// only the interface shape is reserved here).
#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "common/diagnostics.h"
#include "common/source_table.h"
#include "parser/ast.h"
#include "types.h"

namespace tiedirect {

enum class SymbolKind : uint8_t {
  Package,
  Class,
  Union,  // 联合（第 4 阶段 Q_rsqrt）：值类型声明，无方法/继承
  Method,
  Field,
  LocalVar,
  Const,
  Event,
  Param,
  PropertyRead,
  PropertyWrite,
  GenericParam,
  BindingClass  // @指代类: no source body, binding record only
};

// Generic parameter (sema-local view of parser GenericParam:
// default_type kept as the source TypeRef* for lazy resolution).
struct GenericParamInfo {
  std::string name;
  const TypeRef* default_type = nullptr;
};

struct Symbol {
  std::string name;            // source name
  std::string qualified_name;  // e.g. "示例.应用.主窗口.设置大小"
  SymbolKind kind = SymbolKind::Class;
  const Type* type = nullptr;  // static type (Attribute writes it back)
  FunctionSignature signature;  // methods / events: params + return, carried
  SourceRange range;
  bool is_hidden = false;       // @隐藏
  bool is_static = false;       // @静态
  bool is_virtual = false;      // @虚拟方法
  bool is_const = false;        // 常量
  bool is_property_read = false;
  bool is_property_write = false;
  bool is_virtual_event = false;  // @虚拟事件
  bool is_async = false;          // @异步方法 (annotation only)
  bool is_async_dedicated_thread = false;  // @异步方法(独立线程=真)，第 4 阶段 C1；供 C6 独立线程调度用
  bool is_operator = false;       // @运算符重载
  bool is_js_interface = false;   // @JavascriptInterface（第 3 段 W5）
  bool no_create = false;         // @禁止创建对象
  bool is_builtin = false;        // compiler-provided (文本/活动/文本框)
  bool is_generic = false;        // generic class / generic instance
  bool is_compiled_out = false;   // @编译条件 false: registered then cut

  const Symbol* owner_class = nullptr;  // members only
  const Symbol* base_class = nullptr;   // classes only (resolved in Enter)
  std::string base_name;                // classes only, as written
  // Generic parameters (sema-local view of parser GenericParam:
  // default_type kept as the source TypeRef* for lazy resolution).
  std::vector<GenericParamInfo> generic_params;
  // Generic instance: definition symbol + concrete type arguments.
  const Symbol* generic_def = nullptr;
  std::vector<const Type*> generic_args;

  // Class members (owned by the table, kept in declaration order).
  std::vector<const Symbol*> members;
  // Define-event names in declaration order (event numbers start at 1).
  std::vector<std::string> event_names;

  // Binding side (@指代类): JVM binary name, e.g. "android/app/Activity".
  std::string binding_binary_name;

  // Annotation names seen on this symbol (for @隐式操作("cast") etc.).
  std::vector<std::string> annotations;

  bool is_method_like() const {
    return kind == SymbolKind::Method ||
           kind == SymbolKind::PropertyRead ||
           kind == SymbolKind::PropertyWrite || kind == SymbolKind::Event;
  }
};

// Lexical scope chain: method -> block. Class members are NOT in Scope;
// they are found through SymbolTable member lookup (design §2.7.2).
struct Scope {
  Scope* parent = nullptr;
  std::unordered_map<std::string, const Symbol*> vars;
  const Symbol* find_local(const std::string& name) const {
    for (const Scope* s = this; s != nullptr; s = s->parent) {
      auto it = s->vars.find(name);
      if (it != s->vars.end()) return it->second;
    }
    return nullptr;
  }
  // The scope that defines `name` (innermost), or nullptr.
  const Scope* find_local_scope(const std::string& name) const {
    for (const Scope* s = this; s != nullptr; s = s->parent) {
      if (s->vars.find(name) != s->vars.end()) return s;
    }
    return nullptr;
  }
  // True when this scope is `boundary` or a descendant of it (walking
  // up from here reaches `boundary`); a null boundary means "anywhere".
  bool within(const Scope* boundary) const {
    if (boundary == nullptr) return true;
    for (const Scope* s = this; s != nullptr; s = s->parent) {
      if (s == boundary) return true;
    }
    return false;
  }
};

class SymbolTable {
 public:
  explicit SymbolTable(TypeInterner& interner) : interner_(interner) {}

  TypeInterner& interner() { return interner_; }

  // -- registration (Enter pass) -------------------------------------------
  // Returns nullptr + reports TD-F-301 (duplicate) on collision, except
  // methods: same-name methods with different signatures coexist
  // (overloads, DECISIONS.md #4); same-name same-shape is a duplicate.
  Symbol* add_class(const std::string& qualified_name,
                    const std::string& short_name, SourceRange range,
                    Diagnostics& diags, const std::string& file_path);
  // Union registration (第 4 阶段 Q_rsqrt): same duplicate rule as
  // classes (TD-F-301); a union colliding with a class of the same
  // qualified name is also a duplicate.
  Symbol* add_union(const std::string& qualified_name,
                    const std::string& short_name, SourceRange range,
                    Diagnostics& diags, const std::string& file_path);
  Symbol* add_member(Symbol* owner, std::string name, SymbolKind kind,
                     SourceRange range, Diagnostics& diags,
                     const std::string& file_path);
  // Create a concrete generic-instance class symbol (no body copied;
  // member types are substituted on lookup, design §2.7.2).
  Symbol* add_generic_instance(const Symbol* generic_def,
                               const std::vector<const Type*>& args,
                               const std::string& concrete_name,
                               SourceRange range);
  // Local symbol (parameter / local variable): owned by the table but not
  // attached to any class. Scopes hold pointers to these.
  Symbol* add_local(const std::string& name, SymbolKind kind,
                    const Type* type, SourceRange range);
  // Built-in classes (DECISIONS.md #11 minimal stdlib): 文本 (with the
  // built-in method 输出 -> CallBuiltin td_print), 活动, 文本框 as
  // ordinary classes. Registered only when the user did not define them.
  void ensure_builtins();

  // -- lookup ---------------------------------------------------------------
  const Symbol* lookup_class(const std::string& qualified_name) const;
  // Union lookup (第 4 阶段 Q_rsqrt): by qualified name / short name /
  // package. Unions live in a separate registry from classes.
  const Symbol* lookup_union(const std::string& qualified_name) const;
  std::vector<const Symbol*> lookup_union_by_short_name(
      const std::string& short_name) const;
  std::vector<const Symbol*> unions_in_package(
      const std::string& package) const;
  // The 任务<T> generic class declaration (stdlib/任务.t, package
  // 结绳.安卓; 第 4 阶段 C3): prefers the stdlib declaration, falls back
  // to a unique short-name match (sema unit tests declare 任务 in their
  // own package). nullptr when absent (no stdlib / no declaration) --
  // callers fall back to the bare Task type without member resolution.
  const Symbol* lookup_task_class() const;
  // All classes whose short name matches (for same-file / same-package
  // resolution steps).
  std::vector<const Symbol*> lookup_class_by_short_name(
      const std::string& short_name) const;
  std::vector<const Symbol*> classes_in_package(
      const std::string& package) const;
  // Members declared directly on this class (no base chain).
  std::vector<const Symbol*> lookup_member_local(
      const Symbol* cls, const std::string& name) const;
  // Members on this class or any base class (nearest first).
  std::vector<const Symbol*> lookup_member(const Symbol* cls,
                                           const std::string& name) const;
  const Symbol* lookup_field(const Symbol* cls,
                             const std::string& name) const;
  // Event number (1-based) for a define-event on this class, 0 if absent.
  int event_number(const Symbol* cls, const std::string& name) const;
  // Event number walking the base chain: the number the event has on
  // the class where it is defined (0 if absent anywhere). @虚拟事件
  // methods are registered into event_names, so subclasses see base
  // events through this walk (greeting: 主窗口 sees 活动.创建完毕).
  int event_number_in_chain(const Symbol* cls, const std::string& name) const;
  // Base-chain walk: is `sub` the same class as, or derived from, `super`?
  bool is_derived_from(const Symbol* sub, const Symbol* super) const;
  bool is_derived_from(const Type* sub, const Type* super) const;

  // Substitute generic parameters in a type using (def, args).
  const Type* substitute(const Type* t, const Symbol* generic_def,
                         const std::vector<const Type*>& args);
  // Member signature with generic parameters substituted for an instance.
  // `instance_type` is the generic-instance type (generic_name set).
  FunctionSignature substituted_signature(const Symbol* member,
                                          const Type* instance_type);

  const std::vector<std::unique_ptr<Symbol>>& all_symbols() const {
    return owned_;
  }
  size_t class_count() const { return classes_.size(); }
  size_t union_count() const { return unions_.size(); }

 private:
  Symbol* make_symbol();
  TypeInterner& interner_;
  std::vector<std::unique_ptr<Symbol>> owned_;
  std::unordered_map<std::string, Symbol*> classes_;
  std::unordered_map<std::string, std::vector<Symbol*>> by_short_name_;
  std::unordered_map<std::string, std::vector<Symbol*>> by_package_;
  // Unions: separate registry (第 4 阶段 Q_rsqrt).
  std::unordered_map<std::string, Symbol*> unions_;
  std::unordered_map<std::string, std::vector<Symbol*>> unions_by_short_name_;
  std::unordered_map<std::string, std::vector<Symbol*>> unions_by_package_;
  bool builtins_done_ = false;
};

}  // namespace tiedirect
