// JVMS descriptor parsing (design §5.3 step 6).
#include "binding/descriptor.h"

#include <functional>
#include <map>

namespace tiedirect {

bool JvmTypeRef::Equals(const JvmTypeRef& other) const {
  if (kind != other.kind) return false;
  if (kind == Kind::Object) return binary_name == other.binary_name;
  if (kind == Kind::Array) {
    if (array_dims != other.array_dims) return false;
    if (!element || !other.element) return element == other.element;
    return element->Equals(*other.element);
  }
  return true;
}

std::string JvmTypeRef::ToDescriptor() const {
  switch (kind) {
    case Kind::Void: return "V";
    case Kind::Boolean: return "Z";
    case Kind::Byte: return "B";
    case Kind::Char: return "C";
    case Kind::Short: return "S";
    case Kind::Int: return "I";
    case Kind::Long: return "J";
    case Kind::Float: return "F";
    case Kind::Double: return "D";
    case Kind::Object: return "L" + binary_name + ";";
    case Kind::Array: {
      std::string out(array_dims, '[');
      out += element ? element->ToDescriptor() : "?";
      return out;
    }
  }
  return "?";
}

namespace {
struct Cursor {
  const std::string& s;
  size_t pos = 0;
  explicit Cursor(const std::string& text) : s(text) {}
  bool AtEnd() const { return pos >= s.size(); }
  char Peek() const { return AtEnd() ? '\0' : s[pos]; }
};

bool ParseOne(Cursor* c, JvmTypeRef* out, std::string* error) {
  if (c->AtEnd()) {
    *error = "描述符意外结束";
    return false;
  }
  char ch = c->s[c->pos++];
  switch (ch) {
    case 'V': out->kind = JvmTypeRef::Kind::Void; return true;
    case 'Z': out->kind = JvmTypeRef::Kind::Boolean; return true;
    case 'B': out->kind = JvmTypeRef::Kind::Byte; return true;
    case 'C': out->kind = JvmTypeRef::Kind::Char; return true;
    case 'S': out->kind = JvmTypeRef::Kind::Short; return true;
    case 'I': out->kind = JvmTypeRef::Kind::Int; return true;
    case 'J': out->kind = JvmTypeRef::Kind::Long; return true;
    case 'F': out->kind = JvmTypeRef::Kind::Float; return true;
    case 'D': out->kind = JvmTypeRef::Kind::Double; return true;
    case 'L': {
      size_t semi = c->s.find(';', c->pos);
      if (semi == std::string::npos) {
        *error = "对象类型缺少 ';'";
        return false;
      }
      std::string name = c->s.substr(c->pos, semi - c->pos);
      if (name.empty() || name.find("..") != std::string::npos ||
          name.front() == '/' || name.back() == '/') {
        *error = "对象类型名非法: " + name;
        return false;
      }
      out->kind = JvmTypeRef::Kind::Object;
      out->binary_name = name;
      c->pos = semi + 1;
      return true;
    }
    case '[': {
      int dims = 1;
      while (!c->AtEnd() && c->Peek() == '[') {
        ++dims;
        ++c->pos;
      }
      if (dims > 255) {
        *error = "数组维度超过 255";
        return false;
      }
      JvmTypeRef elem;
      if (!ParseOne(c, &elem, error)) return false;
      if (elem.kind == JvmTypeRef::Kind::Void) {
        *error = "数组元素不能是 void";
        return false;
      }
      out->kind = JvmTypeRef::Kind::Array;
      out->array_dims = dims;
      out->element = std::make_shared<JvmTypeRef>(std::move(elem));
      return true;
    }
    default:
      *error = std::string("未知类型字母 '") + ch + "'";
      return false;
  }
}
}  // namespace

bool ParseFieldDescriptor(const std::string& text, JvmTypeRef* out,
                          std::string* error) {
  Cursor c(text);
  if (!ParseOne(&c, out, error)) return false;
  if (out->kind == JvmTypeRef::Kind::Void) {
    *error = "字段类型不能是 void";
    return false;
  }
  if (!c.AtEnd()) {
    *error = "字段描述符有多余字符";
    return false;
  }
  return true;
}

bool ParseMethodDescriptor(const std::string& text,
                           std::vector<JvmTypeRef>* params, JvmTypeRef* ret,
                           std::string* error) {
  params->clear();
  Cursor c(text);
  if (c.Peek() != '(') {
    *error = "方法描述符须以 '(' 开头";
    return false;
  }
  ++c.pos;
  while (!c.AtEnd() && c.Peek() != ')') {
    JvmTypeRef t;
    if (!ParseOne(&c, &t, error)) return false;
    if (t.kind == JvmTypeRef::Kind::Void) {
      *error = "方法参数不能是 void";
      return false;
    }
    params->push_back(std::move(t));
  }
  if (c.AtEnd()) {
    *error = "方法描述符缺少 ')'";
    return false;
  }
  ++c.pos;  // consume ')'
  if (!ParseOne(&c, ret, error)) return false;
  if (!c.AtEnd()) {
    *error = "方法描述符有多余字符";
    return false;
  }
  return true;
}

// Erase a generic Signature to its plain descriptor. Handles class
// signatures (`<T...>L...;`), method signatures (`<T...>(...)R`), type
// variables (`TName;` -> erasure of the variable's leftmost bound,
// `Ljava/lang/Object;` when unbound/unknown), wildcards and bounds.
// This is a shape check + erasure, not a full generic model.
bool EraseSignature(const std::string& sig, std::string* erased,
                    std::string* error) {
  std::string out;
  size_t i = 0;
  auto fail = [&](const std::string& why) {
    *error = why;
    return false;
  };
  // Leading formal type parameters `<...>` (JVMS 4.7.9.1): record
// each type variable's LEFTMOST bound — erasure of `TName;` is the
// erasure of that bound, not always Object (e.g.
// `<T:Landroid/view/View;>(I)TT;` erases to `(I)Landroid/view/View;`).
// (Found by the binding tests against the real appcompat AAR.)
std::map<std::string, std::string> type_var_bounds;
  // Recursive erasure of one JavaTypeSignature starting at i.
  // Implemented iteratively with an explicit helper lambda via std::function.
  std::function<bool(size_t*, std::string*)> erase_one =
      [&](size_t* p, std::string* dst) -> bool {
    if (*p >= sig.size()) return fail("Signature 意外结束");
    char ch = sig[*p];
    if (ch == 'L' || ch == 'T') {
      size_t start = *p;
      ++(*p);
      if (ch == 'T') {
        // TypeVariableSignature: `TName;` (no type arguments).
        // Erasure is the variable's leftmost bound.
        while (*p < sig.size() && sig[*p] != ';') ++(*p);
        if (*p >= sig.size()) return fail("Signature 缺少 ';'");
        std::string var_name = sig.substr(start + 1, *p - (start + 1));
        auto it = type_var_bounds.find(var_name);
        *dst += (it != type_var_bounds.end()) ? it->second
                                               : "Ljava/lang/Object;";
        ++(*p);
        return true;
      }
      // ClassTypeSignature: `L` name [`<` args `>`]
      // (`.` inner [`<` args `>`])* `;`. Inner classes are written
      // with '.' in signatures and erase to '$' in descriptors
      // (e.g. `Outer<TK;TV;>.Inner;` -> `Outer$Inner;`).
      auto skip_args = [&]() -> bool {
        if (*p >= sig.size() || sig[*p] != '<') return true;
        int depth = 0;
        while (*p < sig.size()) {
          char c = sig[*p];
          if (c == '<') ++depth;
          if (c == '>') {
            if (--depth == 0) {
              ++(*p);
              return true;
            }
          }
          ++(*p);
        }
        return fail("Signature 尖括号不配对");
      };
      std::string name;
      while (*p < sig.size() && sig[*p] != '<' && sig[*p] != ';' &&
             sig[*p] != '.') {
        name += sig[*p];
        ++(*p);
      }
      if (!skip_args()) return false;
      while (*p < sig.size() && sig[*p] == '.') {
        ++(*p);  // consume '.'
        name += '$';
        while (*p < sig.size() && sig[*p] != '<' && sig[*p] != ';' &&
               sig[*p] != '.') {
          name += sig[*p];
          ++(*p);
        }
        if (!skip_args()) return false;
      }
      if (*p >= sig.size() || sig[*p] != ';')
        return fail("Signature 缺少 ';'");
      ++(*p);
      *dst += "L" + name + ";";
      return true;
    }
    if (ch == '[') {
      *dst += '[';
      ++(*p);
      return erase_one(p, dst);
    }
    if (ch == '+' || ch == '-') {
      ++(*p);
      return erase_one(p, dst);
    }
    if (ch == '*') {
      ++(*p);
      *dst += "Ljava/lang/Object;";
      return true;
    }
    if (std::string("BCDFIJSZV").find(ch) != std::string::npos) {
      *dst += ch;
      ++(*p);
      return true;
    }
    return fail(std::string("Signature 含非法字符 '") + ch + "'");
  };
if (i < sig.size() && sig[i] == '<') {
  ++i;  // consume '<'
  // Raw span of one JavaTypeSignature starting at *p (no erasure).
  std::function<bool(size_t*)> raw_span = [&](size_t* p) -> bool {
    if (*p >= sig.size()) return fail("Signature 意外结束");
    char ch = sig[*p];
    if (ch == '[' || ch == '+' || ch == '-') {
      ++(*p);
      return raw_span(p);
    }
    if (ch == '*') {
      ++(*p);
      return true;
    }
    if (ch == 'L' || ch == 'T') {
      ++(*p);
      int depth = 0;
      while (*p < sig.size()) {
        char c = sig[*p];
        if (c == '<') ++depth;
        if (c == '>') --depth;
        if (c == ';' && depth == 0) break;
        ++(*p);
      }
      if (*p >= sig.size()) return fail("Signature 缺少 ';'");
      ++(*p);
      return true;
    }
    if (std::string("BCDFIJSZV").find(ch) != std::string::npos) {
      ++(*p);
      return true;
    }
    return fail(std::string("Signature 含非法字符 '") + ch + "'");
  };
  while (i < sig.size() && sig[i] != '>') {
    // FormalTypeParameter: Identifier ':' ClassBound (':' InterfaceBound)*.
    size_t name_start = i;
    while (i < sig.size() && sig[i] != ':') ++i;
    if (i >= sig.size()) return fail("Signature 形式类型参数缺少 ':'");
    std::string name = sig.substr(name_start, i - name_start);
    if (name.empty()) return fail("Signature 形式类型参数名为空");
    ++i;  // consume ':'
    // Class bound: one type signature (may be empty? no — always present
    // in class files; a lone ':' means the bound is java/lang/Object).
    std::string bound_erased = "Ljava/lang/Object;";
    if (i < sig.size() && sig[i] != ':') {
      std::string erased_bound;
      if (!erase_one(&i, &erased_bound)) return false;
      bound_erased = erased_bound;
    }
    type_var_bounds[name] = bound_erased;
    // Skip additional interface bounds.
    while (i < sig.size() && sig[i] == ':') {
      ++i;
      if (!raw_span(&i)) return false;
    }
  }
  if (i >= sig.size()) return fail("Signature 尖括号不配对");
  ++i;  // consume '>'
}
  // Method signature: '(' params ')' return ['^' throws ...].
  if (i < sig.size() && sig[i] == '(') {
    out += '(';
    ++i;
    while (i < sig.size() && sig[i] != ')') {
      if (!erase_one(&i, &out)) return false;
    }
    if (i >= sig.size()) return fail("Signature 方法缺少 ')'");
    out += ')';
    ++i;
    if (i >= sig.size()) return fail("Signature 缺少返回类型");
    if (sig[i] == '^') {  // throws without return is malformed; treat as error
      return fail("Signature 返回类型缺失");
    }
    if (!erase_one(&i, &out)) return false;
    // Trailing throws `^...` are ignored for erasure comparison.
    *erased = out;
    return true;
  }
  // Class/field signature: single type.
  if (!erase_one(&i, &out)) return false;
  if (i != sig.size()) return fail("Signature 有多余字符");
  *erased = out;
  return true;
}

}  // namespace tiedirect
