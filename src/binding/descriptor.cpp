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
//
// W9 fixes (found by loading the real android.jar, 5,981 classes,
// 65x BND-118 before the fix):
// (1) Empty class bound (`::`): a type parameter with interface bounds
//     only (`<T::Landroid/os/Parcelable;>`) erases to its FIRST
//     interface bound, not Object (JLS §4.4 leftmost bound). The old
//     code always used Object here and rejected 38 real classes.
// (2) Class-level type variables: a method signature may use a type
//     variable declared on the class (`(TE;)V` where E is the class's
//     parameter). EraseSignatureWithOuter takes those outer bounds;
//     the plain EraseSignature keeps the old behaviour (unknown ->
//     Object) for shape checks. Callers that know the class bounds
//     (class_file.cpp, deferred until the class Signature is read)
//     must use the WithOuter form for the consistency comparison.
namespace {

// Shared erasure engine: parses a JVMS §4.7.9.1 Signature and renders
// its erasure. `bounds_` starts as the outer (class-level) type
// variable bounds; formal type parameters of the signature itself are
// added as they are parsed (shadowing outer names, per JVMS scoping).
class SignatureEraser {
 public:
  SignatureEraser(const std::string& sig,
                  const std::map<std::string, std::string>& outer)
      : sig_(sig), bounds_(outer) {}

  bool Erase(std::string* erased) {
    size_t i = 0;
    if (i < sig_.size() && sig_[i] == '<') {
      if (!ParseTypeParams(&i)) return false;
    }
    std::string out;
    if (i < sig_.size() && sig_[i] == '(') {
      out += '(';
      ++i;
      while (i < sig_.size() && sig_[i] != ')') {
        if (!EraseOne(&i, &out)) return false;
      }
      if (i >= sig_.size()) return Fail("Signature 方法缺少 ')'");
      out += ')';
      ++i;
      if (i >= sig_.size()) return Fail("Signature 缺少返回类型");
      if (sig_[i] == '^') return Fail("Signature 返回类型缺失");
      if (!EraseOne(&i, &out)) return false;
      // Trailing throws `^...` are ignored for erasure comparison.
      *erased = out;
      return true;
    }
    if (!EraseOne(&i, &out)) return false;
    if (i != sig_.size()) return Fail("Signature 有多余字符");
    *erased = out;
    return true;
  }

  // Parse a leading `<...>` formal type parameter block into `bounds`.
  // A signature without a leading '<' leaves `bounds` empty and
  // returns true. Returns false + error() on malformed input.
  bool ParseLeadingTypeParams(
      std::map<std::string, std::string>* bounds) {
    bounds->clear();
    if (sig_.empty() || sig_[0] != '<') return true;
    size_t i = 0;
    if (!ParseTypeParams(&i)) return false;
    *bounds = bounds_;
    return true;
  }

  const std::string& error() const { return error_; }

 private:
  bool Fail(const std::string& why) {
    error_ = why;
    return false;
  }

  // Recursive erasure of one JavaTypeSignature starting at *p.
  bool EraseOne(size_t* p, std::string* dst) {
    if (*p >= sig_.size()) return Fail("Signature 意外结束");
    char ch = sig_[*p];
    if (ch == 'L' || ch == 'T') {
      size_t start = *p;
      ++(*p);
      if (ch == 'T') {
        // TypeVariableSignature: `TName;` (no type arguments).
        // Erasure is the variable's leftmost bound.
        while (*p < sig_.size() && sig_[*p] != ';') ++(*p);
        if (*p >= sig_.size()) return Fail("Signature 缺少 ';'");
        std::string var_name = sig_.substr(start + 1, *p - (start + 1));
        auto it = bounds_.find(var_name);
        *dst += (it != bounds_.end()) ? it->second : "Ljava/lang/Object;";
        ++(*p);
        return true;
      }
      // ClassTypeSignature: `L` name [`<` args `>`]
      // (`.` inner [`<` args `>`])* `;`. Inner classes are written
      // with '.' in signatures and erase to '$' in descriptors
      // (e.g. `Outer<TK;TV;>.Inner;` -> `Outer$Inner;`).
      auto skip_args = [&]() -> bool {
        if (*p >= sig_.size() || sig_[*p] != '<') return true;
        int depth = 0;
        while (*p < sig_.size()) {
          char c = sig_[*p];
          if (c == '<') ++depth;
          if (c == '>') {
            if (--depth == 0) {
              ++(*p);
              return true;
            }
          }
          ++(*p);
        }
        return Fail("Signature 尖括号不配对");
      };
      std::string name;
      while (*p < sig_.size() && sig_[*p] != '<' && sig_[*p] != ';' &&
             sig_[*p] != '.') {
        name += sig_[*p];
        ++(*p);
      }
      if (!skip_args()) return false;
      while (*p < sig_.size() && sig_[*p] == '.') {
        ++(*p);  // consume '.'
        name += '$';
        while (*p < sig_.size() && sig_[*p] != '<' && sig_[*p] != ';' &&
               sig_[*p] != '.') {
          name += sig_[*p];
          ++(*p);
        }
        if (!skip_args()) return false;
      }
      if (*p >= sig_.size() || sig_[*p] != ';')
        return Fail("Signature 缺少 ';'");
      ++(*p);
      *dst += "L" + name + ";";
      return true;
    }
    if (ch == '[') {
      *dst += '[';
      ++(*p);
      return EraseOne(p, dst);
    }
    if (ch == '+' || ch == '-') {
      ++(*p);
      return EraseOne(p, dst);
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
    return Fail(std::string("Signature 含非法字符 '") + ch + "'");
  }

  // Raw span of one JavaTypeSignature starting at *p (no erasure).
  bool RawSpan(size_t* p) {
    if (*p >= sig_.size()) return Fail("Signature 意外结束");
    char ch = sig_[*p];
    if (ch == '[' || ch == '+' || ch == '-') {
      ++(*p);
      return RawSpan(p);
    }
    if (ch == '*') {
      ++(*p);
      return true;
    }
    if (ch == 'L' || ch == 'T') {
      ++(*p);
      int depth = 0;
      while (*p < sig_.size()) {
        char c = sig_[*p];
        if (c == '<') ++depth;
        if (c == '>') --depth;
        if (c == ';' && depth == 0) break;
        ++(*p);
      }
      if (*p >= sig_.size()) return Fail("Signature 缺少 ';'");
      ++(*p);
      return true;
    }
    if (std::string("BCDFIJSZV").find(ch) != std::string::npos) {
      ++(*p);
      return true;
    }
    return Fail(std::string("Signature 含非法字符 '") + ch + "'");
  }

  // Parse '<' FormalTypeParameter* '>' at *p, recording each type
  // variable's leftmost bound into bounds_. The leftmost bound is the
  // class bound when present, else the first interface bound, else
  // Object (JLS §4.4). A lone ':' (empty class bound, `::`) means the
  // class bound is absent, so the first interface bound wins.
  bool ParseTypeParams(size_t* p) {
    ++(*p);  // consume '<'
    while (*p < sig_.size() && sig_[*p] != '>') {
      // FormalTypeParameter: Identifier ':' ClassBound (':' InterfaceBound)*.
      size_t name_start = *p;
      while (*p < sig_.size() && sig_[*p] != ':') ++(*p);
      if (*p >= sig_.size()) return Fail("Signature 形式类型参数缺少 ':'");
      std::string name = sig_.substr(name_start, *p - name_start);
      if (name.empty()) return Fail("Signature 形式类型参数名为空");
      ++(*p);  // consume ':'
      std::string bound_erased;
      bool have_bound = false;
      if (*p < sig_.size() && sig_[*p] != ':') {
        if (!EraseOne(p, &bound_erased)) return false;
        have_bound = true;
      }
      while (*p < sig_.size() && sig_[*p] == ':') {
        ++(*p);
        if (!have_bound) {
          if (!EraseOne(p, &bound_erased)) return false;
          have_bound = true;
        } else if (!RawSpan(p)) {
          return false;
        }
      }
      if (!have_bound) bound_erased = "Ljava/lang/Object;";
      bounds_[name] = bound_erased;
    }
    if (*p >= sig_.size()) return Fail("Signature 尖括号不配对");
    ++(*p);  // consume '>'
    return true;
  }

  const std::string& sig_;
  std::map<std::string, std::string> bounds_;
  std::string error_;
};

}  // namespace

bool EraseSignature(const std::string& sig, std::string* erased,
                    std::string* error) {
  return EraseSignatureWithOuter(sig, {}, erased, error);
}

bool EraseSignatureWithOuter(
    const std::string& sig,
    const std::map<std::string, std::string>& outer_bounds,
    std::string* erased, std::string* error) {
  SignatureEraser eraser(sig, outer_bounds);
  if (!eraser.Erase(erased)) {
    *error = eraser.error();
    return false;
  }
  return true;
}

bool ParseTypeVarBounds(const std::string& sig,
                        std::map<std::string, std::string>* bounds,
                        std::string* error) {
  SignatureEraser eraser(sig, {});
  if (!eraser.ParseLeadingTypeParams(bounds)) {
    *error = eraser.error();
    return false;
  }
  return true;
}

}  // namespace tiedirect
