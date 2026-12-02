// `.d.t` declaration-subset parser (line-oriented, declarations only).
#include "binding/diag_util.h"
#include "binding/dt_parser.h"

#include <cstdio>

namespace tiedirect {

namespace {
// UTF-8 decode one code point; returns false on bad encoding.
bool NextCp(const std::string& s, size_t* pos, uint32_t* cp) {
  if (*pos >= s.size()) return false;
  uint8_t b = static_cast<uint8_t>(s[*pos]);
  if (b < 0x80) {
    *cp = b;
    ++(*pos);
    return true;
  }
  int n = (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : (b & 0xF8) == 0xF0 ? 4 : 0;
  if (n == 0 || *pos + n > s.size()) return false;
  uint32_t v = b & (n == 2 ? 0x1F : n == 3 ? 0x0F : 0x07);
  for (int i = 1; i < n; ++i) {
    uint8_t c = static_cast<uint8_t>(s[*pos + i]);
    if ((c & 0xC0) != 0x80) return false;
    v = (v << 6) | (c & 0x3F);
  }
  *cp = v;
  *pos += n;
  return true;
}

bool IsCjk(uint32_t cp) {
  return (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF) ||
         (cp >= 0x20000 && cp <= 0x2A6DF) || (cp >= 0xF900 && cp <= 0xFAFF) ||
         (cp >= 0x3040 && cp <= 0x30FF) || (cp >= 0xAC00 && cp <= 0xD7AF);
}

std::string Trim(const std::string& s) {
  size_t b = s.find_first_not_of(" \t\r");
  if (b == std::string::npos) return "";
  size_t e = s.find_last_not_of(" \t\r");
  return s.substr(b, e - b + 1);
}

// Strip a trailing `//` comment (no string-aware handling needed: .d.t
// string literals never contain `//` in stage 1 positions we scan).
std::string StripComment(const std::string& line) {
  size_t pos = line.find("//");
  if (pos == std::string::npos) return line;
  return line.substr(0, pos);
}

bool StartsWith(const std::string& s, const std::string& prefix) {
  return s.size() >= prefix.size() &&
         s.compare(0, prefix.size(), prefix) == 0;
}

// Parse `@Name` or `@Name("...")`. `rest` is updated past the annotation.
bool ParseAnnotation(const std::string& line, size_t* pos, DtAnnotation* out,
                     std::string* error) {
  // line[*pos] == '@'
  size_t p = *pos + 1;
  size_t name_start = p;
  while (p < line.size()) {
    uint32_t cp = 0;
    size_t save = p;
    if (!NextCp(line, &p, &cp)) break;
    if (!(IsCjk(cp) || (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') ||
          (cp >= '0' && cp <= '9') || cp == '_')) {
      p = save;
      break;
    }
  }
  if (p == name_start) {
    *error = "注解名缺失";
    return false;
  }
  out->name = line.substr(name_start, p - name_start);
  while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
  out->value.clear();
  if (p < line.size() && line[p] == '(') {
    ++p;
    while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
    if (p >= line.size() || line[p] != '"') {
      *error = "注解参数须为字符串字面量";
      return false;
    }
    ++p;
    std::string val;
    while (p < line.size() && line[p] != '"') {
      if (line[p] == '\\' && p + 1 < line.size()) {
        ++p;
        val += line[p];
      } else {
        val += line[p];
      }
      ++p;
    }
    if (p >= line.size()) {
      *error = "注解字符串未闭合";
      return false;
    }
    ++p;  // closing quote
    out->value = val;
    while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
    // Optional second argument `, <integer>` (only @异常映射 uses it:
    // the error code). Other annotations never write a comma form, so
    // accepting it here changes no existing behaviour.
    out->has_value2 = false;
    out->value2.clear();
    if (p < line.size() && line[p] == ',') {
      ++p;
      while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
      size_t num_start = p;
      if (p < line.size() && (line[p] == '-' || line[p] == '+')) ++p;
      while (p < line.size() && line[p] >= '0' && line[p] <= '9') ++p;
      if (p == num_start ||
          (p == num_start + 1 &&
           (line[num_start] == '-' || line[num_start] == '+'))) {
        *error = "注解第二个参数须为整数";
        return false;
      }
      out->value2 = line.substr(num_start, p - num_start);
      out->has_value2 = true;
      while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
    }
    if (p >= line.size() || line[p] != ')') {
      *error = "注解缺少 ')'";
      return false;
    }
    ++p;
  }
  *pos = p;
  return true;
}

// Split a `名: 类型` or bare `名` fragment.
bool SplitTypedName(const std::string& frag, std::string* name,
                    std::string* type, std::string* error) {
  size_t colon = frag.rfind(':');
  // A ':' inside a Java binary name cannot occur; rfind is safe.
  if (colon == std::string::npos) {
    *name = Trim(frag);
    type->clear();
    if (name->empty()) {
      *error = "缺少名字";
      return false;
    }
    return true;
  }
  *name = Trim(frag.substr(0, colon));
  *type = Trim(frag.substr(colon + 1));
  if (name->empty() || type->empty()) {
    *error = "名字或类型缺失";
    return false;
  }
  return true;
}

// Parse an @异常映射 annotation into a mapping record. The exception
// name is the string argument (dotted or slash-separated binary name);
// the error code is the second (integer) argument. Returns false with
// `error` set when the form is wrong.
bool ExceptionMappingFromAnnotation(const DtAnnotation& ann,
                                    DtExceptionMapping* out,
                                    std::string* error) {
  if (ann.value.empty()) {
    *error = "异常类型名缺失";
    return false;
  }
  if (!ann.has_value2) {
    *error = "缺少错误码（写成 @异常映射(\"异常类型\", 错误码)）";
    return false;
  }
  int64_t code = 0;
  try {
    size_t used = 0;
    code = std::stoll(ann.value2, &used);
    if (used != ann.value2.size()) {
      *error = "错误码不是整数: " + ann.value2;
      return false;
    }
  } catch (...) {
    *error = "错误码超出范围: " + ann.value2;
    return false;
  }
  if (code < 0 || code > 2147483647LL) {
    *error = "错误码须在 0..2147483647 内: " + ann.value2;
    return false;
  }
  out->exception_binary_name = ann.value;
  out->error_code = static_cast<int32_t>(code);
  out->line = ann.line;
  return true;
}

}  // namespace

bool DtHasAnnotation(const std::vector<DtAnnotation>& anns,
                     const std::string& name) {
  for (const auto& a : anns)
    if (a.name == name) return true;
  return false;
}

const DtAnnotation* DtFindAnnotation(const std::vector<DtAnnotation>& anns,
                                     const std::string& name) {
  for (const auto& a : anns)
    if (a.name == name) return &a;
  return nullptr;
}

bool IsValidChineseIdentifier(const std::string& name) {
  if (name.empty()) return false;
  size_t pos = 0;
  uint32_t cp = 0;
  if (!NextCp(name, &pos, &cp)) return false;
  if (!(IsCjk(cp) || cp == '_' || (cp >= 'a' && cp <= 'z') ||
        (cp >= 'A' && cp <= 'Z')))
    return false;
  while (pos < name.size()) {
    if (!NextCp(name, &pos, &cp)) return false;
    if (!(IsCjk(cp) || cp == '_' || (cp >= 'a' && cp <= 'z') ||
          (cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9')))
      return false;
  }
  return true;
}

bool ParseDtFile(const std::string& text, const std::string& path,
                 DtFile* out, Diagnostics& diags) {
  out->path = path;
  out->imports_java.clear();
  out->classes.clear();
  out->exception_mappings.clear();
  std::vector<DtAnnotation> pending;  // annotations awaiting a declaration
  DtClass* current = nullptr;
  size_t line_no = 0;
  size_t pos = 0;
  auto fail = [&](const std::string& code, const std::string& msg,
                  uint32_t line) {
    Diagnostic d;
    d.level = Diagnostic::Level::Error;
    d.code = code;
    d.message = msg;
    d.range.begin.line = line;
    d.range.begin.column = 1;
    d.range.end = d.range.begin;
    d.file_path = path;
    diags.report(d);
    return false;
  };
  while (pos <= text.size()) {
    size_t eol = text.find('\n', pos);
    std::string raw = (eol == std::string::npos)
                          ? text.substr(pos)
                          : text.substr(pos, eol - pos);
    pos = (eol == std::string::npos) ? text.size() + 1 : eol + 1;
    ++line_no;
    std::string line = Trim(StripComment(raw));
    if (line.empty()) continue;
    // Leading annotations on the same line as a declaration.
    size_t p = 0;
    while (p < line.size() && line[p] == '@') {
      DtAnnotation ann;
      ann.line = static_cast<uint32_t>(line_no);
      std::string err;
      if (!ParseAnnotation(line, &p, &ann, &err))
        return fail("DT-220", "注解解析失败: " + err,
                    static_cast<uint32_t>(line_no));
      pending.push_back(ann);
      while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
    }
    std::string rest = Trim(line.substr(p));
    if (rest.empty()) continue;  // annotation-only line
    if (StartsWith(rest, "类 ") || rest == "类") {
      // "类" is one 3-byte UTF-8 character.
      std::string name = Trim(rest.substr(3));
      if (name.empty() || name.find(' ') != std::string::npos)
        return fail("DT-220", "类声明须为 `类 <中文名>`",
                    static_cast<uint32_t>(line_no));
      // @导入Java / @异常映射 seen before any class are file-level;
      // anything else pending here belongs to the class.
      DtClass cls;
      cls.chinese_name = name;
      cls.line = static_cast<uint32_t>(line_no);
      for (const auto& a : pending) {
        if (a.name == "导入Java") {
          out->imports_java.push_back(a);
        } else if (a.name == "异常映射") {
          DtExceptionMapping m;
          std::string err;
          if (!ExceptionMappingFromAnnotation(a, &m, &err))
            return fail("DT-220", "@异常映射 形态错误: " + err, a.line);
          out->exception_mappings.push_back(m);
        } else {
          cls.annotations.push_back(a);
        }
      }
      pending.clear();
      out->classes.push_back(std::move(cls));
      current = &out->classes.back();
      continue;
    }
    if (current == nullptr) {
      // Top-level: only @导入Java / @异常映射 are allowed before the
      // first class.
      for (const auto& a : pending) {
        if (a.name == "导入Java") {
          out->imports_java.push_back(a);
        } else if (a.name == "异常映射") {
          DtExceptionMapping m;
          std::string err;
          if (!ExceptionMappingFromAnnotation(a, &m, &err))
            return fail("DT-220", "@异常映射 形态错误: " + err, a.line);
          out->exception_mappings.push_back(m);
        } else {
          return fail("DT-220",
                      "类外只允许 @导入Java / @异常映射，出现 @" + a.name,
                      static_cast<uint32_t>(line_no));
        }
      }
      pending.clear();
      if (!rest.empty())
        return fail("DT-220", "类外不允许声明: " + rest,
                    static_cast<uint32_t>(line_no));
      continue;
    }
    if (StartsWith(rest, "方法 ")) {
      std::string body = Trim(rest.substr(6));  // "方法" is 6 bytes
      DtMethod m;
      m.line = static_cast<uint32_t>(line_no);
      for (const auto& a : pending) {
        if (a.name == "异常映射")
          return fail("DT-220", "@异常映射 只许写在文件顶层，不许写在类内",
                      a.line);
      }
      m.annotations = pending;
      pending.clear();
      size_t lparen = body.find('(');
      size_t rparen = body.rfind(')');
      if (lparen == std::string::npos || rparen == std::string::npos ||
          rparen < lparen)
        return fail("DT-220", "方法声明缺少括号: " + body, m.line);
      m.chinese_name = Trim(body.substr(0, lparen));
      std::string params_text = body.substr(lparen + 1, rparen - lparen - 1);
      std::string after = Trim(body.substr(rparen + 1));
      if (!after.empty()) {
        if (after[0] != ':')
          return fail("DT-220", "方法返回类型须写 `: 类型`: " + body, m.line);
        m.return_type_name = Trim(after.substr(1));
      }
      if (m.chinese_name.empty())
        return fail("DT-220", "方法名缺失", m.line);
      if (!Trim(params_text).empty()) {
        size_t pp = 0;
        while (pp < params_text.size()) {
          size_t comma = params_text.find(',', pp);
          std::string frag = Trim(params_text.substr(
              pp, comma == std::string::npos ? std::string::npos
                                             : comma - pp));
          DtParam param;
          std::string err;
          if (!SplitTypedName(frag, &param.name, &param.type_name, &err))
            return fail("DT-220", "方法参数解析失败: " + err, m.line);
          if (param.type_name.empty())
            return fail("DT-220", "方法参数须带类型: " + frag, m.line);
          m.params.push_back(param);
          if (comma == std::string::npos) break;
          pp = comma + 1;
        }
      }
      current->methods.push_back(std::move(m));
      continue;
    }
    if (StartsWith(rest, "字段 ")) {
      std::string body = Trim(rest.substr(6));  // "字段" is 6 bytes
      DtField f;
      f.line = static_cast<uint32_t>(line_no);
      for (const auto& a : pending) {
        if (a.name == "异常映射")
          return fail("DT-220", "@异常映射 只许写在文件顶层，不许写在类内",
                      a.line);
      }
      f.annotations = pending;
      pending.clear();
      // Optional `= <value>` initializer is accepted and ignored.
      size_t eq = body.find('=');
      if (eq != std::string::npos) body = Trim(body.substr(0, eq));
      std::string err;
      if (!SplitTypedName(body, &f.chinese_name, &f.type_name, &err))
        return fail("DT-220", "字段声明解析失败: " + err, f.line);
      if (f.type_name.empty())
        return fail("DT-220", "字段须带类型: " + body, f.line);
      current->fields.push_back(std::move(f));
      continue;
    }
    return fail("DT-220", "无法解析的声明行: " + rest,
                static_cast<uint32_t>(line_no));
  }
  // EOF: flush annotation-only lines. Without this, a file ending in
  // bare @异常映射 lines silently drops the mappings (stage-3 W2):
  // the annotation-only `continue` above skips the file-level branch,
  // which only runs when `rest` is non-empty — so a mapping-only file
  // parsed to zero mappings with no error.
  if (!pending.empty()) {
    if (current == nullptr) {
      for (const auto& a : pending) {
        if (a.name == "导入Java") {
          out->imports_java.push_back(a);
        } else if (a.name == "异常映射") {
          DtExceptionMapping m;
          std::string err;
          if (!ExceptionMappingFromAnnotation(a, &m, &err))
            return fail("DT-220", "@异常映射 形态错误: " + err, a.line);
          out->exception_mappings.push_back(m);
        } else {
          return fail("DT-220",
                      "类外只允许 @导入Java / @异常映射，出现 @" + a.name,
                      a.line);
        }
      }
    } else {
      for (const auto& a : pending) {
        if (a.name == "异常映射")
          return fail("DT-220", "@异常映射 只许写在文件顶层，不许写在类内",
                      a.line);
      }
      // Other dangling annotations are dropped (pre-existing behaviour
      // for annotation-only lines at EOF).
    }
    pending.clear();
  }
  return true;
}

bool ParseDtFileFromDisk(const std::string& path, DtFile* out,
                         Diagnostics& diags) {
  FILE* f = fopen(path.c_str(), "rb");
  if (f == nullptr) {
    binding_detail::ReportError(diags, "BND-142", ".d.t 文件不存在或不可读: " + path, path);
    return false;
  }
  std::string text;
  char buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
  fclose(f);
  return ParseDtFile(text, path, out, diags);
}

}  // namespace tiedirect
