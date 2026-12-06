// `.d.t` validation, rules R1-R10 (design §5.6).
#include "binding/diag_util.h"
#include "binding/dt_validator.h"

#include <algorithm>
#include <set>
#include <unordered_map>

namespace tiedirect {

namespace {

std::string DotsToSlashes(const std::string& s) {
  std::string out = s;
  for (char& c : out)
    if (c == '.') c = '/';
  return out;
}

std::string Trim(const std::string& s) {
  size_t b = s.find_first_not_of(" \t\r");
  if (b == std::string::npos) return "";
  size_t e = s.find_last_not_of(" \t\r");
  return s.substr(b, e - b + 1);
}

void Report(Diagnostics& diags, const std::string& code,
            const std::string& message, const std::string& path,
            uint32_t line) {
  Diagnostic d;
  d.level = Diagnostic::Level::Error;
  d.code = code;
  d.message = message;
  d.range.begin.line = line == 0 ? 1 : line;
  d.range.begin.column = 1;
  d.range.end = d.range.begin;
  d.file_path = path;
  diags.report(d);
}

void Warn(Diagnostics& diags, const std::string& code,
          const std::string& message, const std::string& path,
          uint32_t line) {
  Diagnostic d;
  d.level = Diagnostic::Level::Warning;
  d.code = code;
  d.message = message;
  d.range.begin.line = line == 0 ? 1 : line;
  d.range.begin.column = 1;
  d.range.end = d.range.begin;
  d.file_path = path;
  diags.report(d);
}

// Java name of a member: @输出名 wins, else the Chinese name itself is
// NOT a Java name — without @输出名/@TiecodeMethod the member is
// matched by its Chinese name against nothing; the .d.t must give the
// Java name. Stage-1 rule (documented): a method/field without
// @输出名 and without @TiecodeMethod is matched by using its Chinese
// name as the Java name verbatim (covers .d.t files that declare the
// Java name directly). See DEVIATIONS.md D-C2.
std::string JavaMemberName(const DtAnnotation* output_name,
                           const std::string& chinese_name) {
  if (output_name != nullptr && !output_name->value.empty())
    return output_name->value;
  return chinese_name;
}

}  // namespace

bool DtTypeToDescriptor(const std::string& type_name, std::string* descriptor,
                        std::string* error) {
  std::string t = Trim(type_name);
  if (t.empty()) {
    *error = "类型名为空";
    return false;
  }
  // Array suffixes: `T[]`, `T[][]`.
  int dims = 0;
  while (t.size() >= 2 && t.substr(t.size() - 2) == "[]") {
    ++dims;
    t = t.substr(0, t.size() - 2);
  }
  std::string base;
  if (t == "文本") base = "Ljava/lang/String;";
  else if (t == "整数") base = "I";
  else if (t == "长整数") base = "J";
  else if (t == "小数") base = "F";
  else if (t == "双精度小数" || t == "双精度") base = "D";
  else if (t == "逻辑型" || t == "逻辑") base = "Z";
  else if (t == "字节") base = "B";
  else if (t == "字符") base = "C";
  else if (t == "短整数") base = "S";
  else if (t == "空" || t == "无") base = "V";
  else if (t == "对象") base = "Ljava/lang/Object;";
  else if (t.size() == 1 &&
           std::string("BCDFIJSZV").find(t) != std::string::npos) {
    if (t == "V" && dims > 0) {
      *error = "数组元素不能是 void";
      return false;
    }
    base = t;
  } else if (t.find('/') != std::string::npos ||
             t.find('.') != std::string::npos) {
    // Java binary name, '/' or '.' separated.
    base = "L" + DotsToSlashes(t) + ";";
  } else {
    *error = "未知类型名: " + type_name;
    return false;
  }
  if (dims > 0) {
    if (base == "V") {
      *error = "数组元素不能是 void";
      return false;
    }
    *descriptor = std::string(dims, '[') + base;
  } else {
    *descriptor = base;
  }
  return true;
}

bool ParseTiecodeMethodSignature(const std::string& sig, std::string* name,
                                 std::string* descriptor, Diagnostics& diags,
                                 const std::string& dt_path, uint32_t line) {
  auto fail = [&]() {
    Report(diags, "DT-225",
           "@TiecodeMethod 签名串格式非法: \"" + sig +
               "\"（应为 方法名(参数类型, …): 返回类型）",
           dt_path, line);
    return false;
  };
  size_t lparen = sig.find('(');
  size_t rparen = sig.rfind(')');
  size_t colon = sig.rfind(':');
  if (lparen == std::string::npos || rparen == std::string::npos ||
      colon == std::string::npos || rparen < lparen || colon < rparen)
    return fail();
  *name = Trim(sig.substr(0, lparen));
  if (name->empty()) return fail();
  std::string params_text = sig.substr(lparen + 1, rparen - lparen - 1);
  std::string ret_text = Trim(sig.substr(colon + 1));
  if (ret_text.empty()) return fail();
  std::string ret_desc;
  {
    std::string err;
    if (!DtTypeToDescriptor(ret_text, &ret_desc, &err)) return fail();
  }
  std::string desc = "(";
  if (!Trim(params_text).empty()) {
    size_t p = 0;
    while (p < params_text.size()) {
      size_t comma = params_text.find(',', p);
      std::string item = Trim(params_text.substr(
          p, comma == std::string::npos ? std::string::npos : comma - p));
      std::string d;
      std::string err;
      if (!DtTypeToDescriptor(item, &d, &err)) return fail();
      if (d == "V") return fail();  // V only as return type
      desc += d;
      if (comma == std::string::npos) break;
      p = comma + 1;
    }
  }
  desc += ")";
  desc += ret_desc;
  *descriptor = desc;
  return true;
}

bool validate_dt_text(const std::string& text, const std::string& path,
                    BindingTable& bindings, Diagnostics& diags) {
  DtFile file;
  if (!ParseDtFile(text, path, &file, diags)) return false;
  size_t errors_before = diags.error_count();

  // @导入Java (R1-adjacent, DT-224).
  for (const auto& imp : file.imports_java) {
    std::string binary = DotsToSlashes(imp.value);
    if (bindings.find_class(binary) == nullptr)
      Report(diags, "DT-224",
             "@导入Java 引入的类型不在绑定表里: " + imp.value, path,
             imp.line);
  }

  // @异常映射 (stage-3 W2, design §3.5, DT-226): exception binary name
  // -> error code. Rules: the exception class must be in the binding
  // table and be a Throwable (super-chain walk; an incomplete chain is
  // allowed, only a complete non-Throwable chain fails); no duplicate
  // exception within this file (cross-file duplicates are checked at
  // commit time, below).
  {
    std::set<std::string> seen_in_file;
    for (const auto& m : file.exception_mappings) {
      std::string binary = DotsToSlashes(m.exception_binary_name);
      auto is_valid_binary_name = [](const std::string& s) {
        if (s.empty()) return false;
        for (char c : s) {
          bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '_' || c == '$' ||
                    c == '/' || c == '.';
          if (!ok) return false;
        }
        return true;
      };
      if (!is_valid_binary_name(binary)) {
        Report(diags, "DT-226",
               "@异常映射 的异常类型名非法: " + m.exception_binary_name,
               path, m.line);
        continue;
      }
      if (!seen_in_file.insert(binary).second) {
        Report(diags, "DT-226",
               "@异常映射 重复映射同一异常: " + binary, path, m.line);
        continue;
      }
      const ClassRecord* rec = bindings.find_class(binary);
      if (rec == nullptr) {
        Report(diags, "DT-226",
               "@异常映射 的异常类型不在绑定表里: " + binary, path, m.line);
        continue;
      }
      // Throwable check (super-chain walk in the binding table). The
      // chain must be complete in the table: a class whose ancestry
      // cannot be verified is rejected (in practice android.jar is
      // complete, so this only bites partial test tables).
      if (!bindings.is_exception_type(binary)) {
        Report(diags, "DT-226",
               "@异常映射 的类型不是异常类型（须为 java/lang/Throwable "
               "的子类）: " + binary,
               path, m.line);
        continue;
      }
    }
  }

  // Per-file pending index entries: only committed on full success.
  std::vector<std::pair<std::string, size_t>> pending_class_names;
  std::vector<std::pair<std::string, std::pair<size_t, size_t>>>
      pending_member_names;

  for (const auto& cls : file.classes) {
    // R7: Chinese class name shape.
    if (!IsValidChineseIdentifier(cls.chinese_name))
      Report(diags, "DT-216",
             "中文类名形态非法: " + cls.chinese_name, path, cls.line);
    const DtAnnotation* ref_class = DtFindAnnotation(cls.annotations, "指代类");
    const DtAnnotation* tiecode_class =
        DtFindAnnotation(cls.annotations, "TiecodeClass");
    const DtAnnotation* alias = DtFindAnnotation(cls.annotations, "TiecodeAlias");
    const DtAnnotation* output_name =
        DtFindAnnotation(cls.annotations, "输出名");
    if (ref_class != nullptr && tiecode_class != nullptr) {
      Report(diags, "DT-221",
             "@指代类 与 @TiecodeClass 不可同现（类 " + cls.chinese_name + ")",
             path, cls.line);
      continue;
    }
    if (DtHasAnnotation(cls.annotations, "禁止输出") &&
        DtHasAnnotation(cls.annotations, "强制输出")) {
      Report(diags, "DT-229",
             "@禁止输出 与 @强制输出 不可同现（类 " + cls.chinese_name + ")",
             path, cls.line);
    }
    std::string binary_name;
    if (ref_class != nullptr) {
      // D-INT-100：`@指代类` 类路径分隔符从 `/` 改为 `.`（用户
      // 2026-12-05 20:38 定）。`/` 形态不再接受，报 DT-233（新码，
      // 全仓无冲突）；仍转二进制名，避免级联报错。
      if (ref_class->value.find('/') != std::string::npos) {
        Report(diags, "DT-233",
               "@指代类 类路径请用 . 分隔，如 android.webkit.WebView"
               "（不支持 /）",
               path, cls.line);
      }
      binary_name = DotsToSlashes(ref_class->value);
    } else if (tiecode_class != nullptr) {
      if (output_name == nullptr && alias == nullptr) {
        Report(diags, "DT-222",
               "@TiecodeClass 须同时有 @输出名 或 @TiecodeAlias 给出原生类名（类 " +
                   cls.chinese_name + ")",
               path, cls.line);
        continue;
      }
      if (alias != nullptr)
        binary_name = DotsToSlashes(alias->value);
      else
        binary_name = DotsToSlashes(output_name->value);
    } else if (alias != nullptr) {
      binary_name = DotsToSlashes(alias->value);
    } else {
      Report(diags, "DT-201",
             "类声明缺少 @指代类/@TiecodeClass（类 " + cls.chinese_name +
                 ")，无法定位 Java 类",
             path, cls.line);
      continue;
    }
    if (alias != nullptr && ref_class != nullptr &&
        DotsToSlashes(alias->value) != DotsToSlashes(ref_class->value)) {
      Report(diags, "DT-223",
             "@TiecodeAlias 与 @指代类 指向不同类（类 " + cls.chinese_name +
                 ")",
             path, cls.line);
      continue;
    }
    // R1: class must exist.
    const ClassRecord* record = bindings.find_class(binary_name);
    if (record == nullptr) {
      Report(diags, "DT-201",
             ".d.t 类声明的 Java 类不在绑定表里: " + binary_name, path,
             cls.line);
      continue;
    }
    // @输出名 on a class must match the binary name's last segment.
    if (output_name != nullptr && tiecode_class == nullptr) {
      size_t slash = binary_name.rfind('/');
      std::string last = slash == std::string::npos
                             ? binary_name
                             : binary_name.substr(slash + 1);
      if (output_name->value != last)
        Report(diags, "DT-228",
               "@输出名 与绑定表类名不一致: " + output_name->value + " vs " +
                   last,
               path, cls.line);
    }
    // R6 (class): Chinese class name unique within the package.
    std::string package = record->package_name;
    {
      auto it = bindings.by_chinese_class_name.find(cls.chinese_name);
      if (it != bindings.by_chinese_class_name.end() &&
          bindings.classes()[it->second].binary_name != binary_name) {
        // Only a conflict when the other class is in the same package.
        const ClassRecord& other = bindings.classes()[it->second];
        if (other.package_name == package)
          Report(diags, "DT-215",
                 "中文类名冲突: " + cls.chinese_name + " 已指 " +
                     other.binary_name,
                 path, cls.line);
      }
    }
    size_t class_index = 0;
    for (size_t i = 0; i < bindings.classes().size(); ++i)
      if (bindings.classes()[i].binary_name == binary_name) class_index = i;
    pending_class_names.emplace_back(cls.chinese_name, class_index);

    // R8 bookkeeping for this file: (member key -> first declaration).
    std::unordered_map<std::string, std::string> seen_members;

    for (const auto& m : cls.methods) {
      if (!IsValidChineseIdentifier(m.chinese_name)) {
        Report(diags, "DT-216",
               "中文方法名形态非法: " + m.chinese_name, path, m.line);
        continue;
      }
      // R5: no constructors.
      if (m.chinese_name == "创建" || m.chinese_name == "<init>") {
        Report(diags, "DT-214",
               ".d.t 不得声明构造器（方法 " + m.chinese_name + ")",
               path, m.line);
        continue;
      }
      const DtAnnotation* tm =
          DtFindAnnotation(m.annotations, "TiecodeMethod");
      const DtAnnotation* out_name =
          DtFindAnnotation(m.annotations, "输出名");
      std::string java_name;
      std::string descriptor;
      if (tm != nullptr) {
        if (!ParseTiecodeMethodSignature(tm->value, &java_name, &descriptor,
                                         diags, path, m.line))
          continue;
        if (out_name != nullptr && out_name->value != java_name)
          Report(diags, "DT-228",
                 "@输出名 与 @TiecodeMethod 的方法名不一致: " +
                     out_name->value + " vs " + java_name,
                 path, m.line);
      } else {
        java_name = JavaMemberName(out_name, m.chinese_name);
        // Build the expected descriptor from declared types.
        std::string ret_desc = "V";
        if (!m.return_type_name.empty()) {
          std::string err;
          if (!DtTypeToDescriptor(m.return_type_name, &ret_desc, &err)) {
            Report(diags, "DT-211",
                   "方法 " + m.chinese_name + " 的返回类型未知: " + err, path,
                   m.line);
            continue;
          }
        }
        descriptor = "(";
        bool bad = false;
        for (const auto& p : m.params) {
          std::string d;
          std::string err;
          if (!DtTypeToDescriptor(p.type_name, &d, &err)) {
            Report(diags, "DT-211",
                   "方法 " + m.chinese_name + " 的参数类型未知: " + err,
                   path, m.line);
            bad = true;
            break;
          }
          if (d == "V") {
            Report(diags, "DT-211",
                   "方法参数不能是 void: " + m.chinese_name, path, m.line);
            bad = true;
            break;
          }
          descriptor += d;
        }
        if (bad) continue;
        descriptor += ")";
        descriptor += ret_desc;
      }
      // R8: duplicate declaration of the same (class, name, descriptor).
      std::string member_key = binary_name + "\n" + java_name + "\n" + descriptor;
      auto seen = seen_members.find(member_key);
      if (seen != seen_members.end()) {
        Warn(diags, "DT-291",
             "同一成员重复声明（内容一致，去重）: " + java_name + descriptor,
             path, m.line);
        continue;
      }
      seen_members[member_key] = m.chinese_name;
      // R2: method signature must match the binding table exactly
      // (descriptor comparison, generics erased).
      const MethodInfo* found =
          bindings.find_method(binary_name, java_name, descriptor);
      if (found == nullptr) {
        std::string hint = "该类无此名方法";
        auto cands = bindings.find_methods_by_name(binary_name, java_name);
        if (!cands.empty()) {
          // "Closest" = same-name method with the same parameter count.
          size_t want_params = 0;
          {
            size_t lp = descriptor.find('('), rp = descriptor.find(')');
            (void)lp; (void)rp;
            // Count parameters by re-parsing is overkill; count top-level
            // descriptor letters between the parens.
            std::string inner = descriptor.substr(1, descriptor.find(')') - 1);
            for (size_t i = 0; i < inner.size();) {
              ++want_params;
              if (inner[i] == 'L') {
                i = inner.find(';', i) + 1;
              } else if (inner[i] == '[') {
                while (i < inner.size() && inner[i] == '[') ++i;
                if (i < inner.size() && inner[i] == 'L')
                  i = inner.find(';', i) + 1;
                else
                  ++i;
              } else {
                ++i;
              }
            }
          }
          for (const auto* c : cands) {
            if (c->param_types.size() == want_params) {
              hint = "最接近的候选: " + c->name + c->descriptor;
              break;
            }
          }
          if (hint == "该类无此名方法") hint = "同名候选: ";
          if (hint.rfind("同名候选", 0) == 0) {
            for (size_t i = 0; i < cands.size(); ++i) {
              if (i) hint += ", ";
              hint += cands[i]->name + cands[i]->descriptor;
            }
          }
        }
        Report(diags, "DT-211",
               "方法签名与绑定表不符: 期望 " + java_name + descriptor + "；" +
                   hint,
               path, m.line);
        continue;
      }
      // R4: static-ness must agree.
      bool declared_static = DtHasAnnotation(m.annotations, "静态");
      if (declared_static != found->is_static) {
        Report(diags, "DT-213",
               "方法静态性不一致: " + java_name + descriptor + "（声明 " +
                   (declared_static ? "@静态" : "非静态") + "，绑定表 " +
                   (found->is_static ? "static" : "非 static") + ")",
               path, m.line);
        continue;
      }
      // R10: private members validate the same as public ones (R2 above).
      // @输出名 on a member must equal the Java name (checked above for
      // the TiecodeMethod path; for the plain path it IS the Java name).
      size_t method_index = 0;
      for (size_t i = 0; i < record->methods.size(); ++i)
        if (&record->methods[i] == found) method_index = i;
      pending_member_names.emplace_back(
          m.chinese_name,
          std::make_pair(class_index, method_index));
    }

    for (const auto& f : cls.fields) {
      if (!IsValidChineseIdentifier(f.chinese_name)) {
        Report(diags, "DT-216",
               "中文成员名形态非法: " + f.chinese_name, path, f.line);
        continue;
      }
      const DtAnnotation* out_name =
          DtFindAnnotation(f.annotations, "输出名");
      std::string java_name = JavaMemberName(out_name, f.chinese_name);
      std::string desc;
      {
        std::string err;
        if (!DtTypeToDescriptor(f.type_name, &desc, &err)) {
          Report(diags, "DT-212",
                 "字段 " + f.chinese_name + " 的类型未知: " + err, path,
                 f.line);
          continue;
        }
      }
      std::string member_key = binary_name + "\n" + java_name + "\n" + desc;
      auto seen = seen_members.find(member_key);
      if (seen != seen_members.end()) {
        Warn(diags, "DT-291",
             "同一成员重复声明（内容一致，去重）: " + java_name + " " + desc,
             path, f.line);
        continue;
      }
      seen_members[member_key] = f.chinese_name;
      const FieldInfo* found = bindings.find_field(binary_name, java_name);
      JvmTypeRef expected_type;
      {
        std::string e;
        ParseFieldDescriptor(desc, &expected_type, &e);
      }
      if (found == nullptr || !found->type.Equals(expected_type)) {
        std::string actual = found == nullptr ? "（无此字段）"
                                              : found->descriptor;
        Report(diags, "DT-212",
               "字段签名与绑定表不符: 期望 " + java_name + " " + desc +
                   "；实际 " + actual,
               path, f.line);
        continue;
      }
      bool declared_static = DtHasAnnotation(f.annotations, "静态");
      if (declared_static != found->is_static) {
        Report(diags, "DT-213",
               "字段静态性不一致: " + java_name + "（声明 " +
                   (declared_static ? "@静态" : "非静态") + "，绑定表 " +
                   (found->is_static ? "static" : "非 static") + ")",
               path, f.line);
        continue;
      }
      size_t field_index = 0;
      for (size_t i = 0; i < record->fields.size(); ++i)
        if (&record->fields[i] == found) field_index = i;
      pending_member_names.emplace_back(
          f.chinese_name, std::make_pair(class_index, field_index));
    }
  }

  if (diags.error_count() != errors_before) return false;  // per-file isolation
  // Commit with R6/R8 cross-file checks: a Chinese name already bound to
  // a different (class, member) is DT-215 (class: same package only).
  for (const auto& p : pending_class_names) {
    auto it = bindings.by_chinese_class_name.find(p.first);
    if (it != bindings.by_chinese_class_name.end() &&
        it->second != p.second) {
      const ClassRecord& other = bindings.classes()[it->second];
      const ClassRecord& mine = bindings.classes()[p.second];
      if (other.package_name == mine.package_name) {
        Report(diags, "DT-215",
               "中文类名冲突: " + p.first + " 已指 " + other.binary_name,
               path, 0);
        return false;
      }
    }
  }
  for (const auto& p : pending_member_names) {
    auto it = bindings.by_chinese_member_name.find(p.first);
    if (it != bindings.by_chinese_member_name.end() &&
        it->second != p.second) {
      Report(diags, "DT-215",
             "中文成员名冲突: " + p.first + " 已指另一成员", path, 0);
      return false;
    }
  }
  for (const auto& p : pending_class_names)
    bindings.by_chinese_class_name[p.first] = p.second;
  for (const auto& p : pending_member_names)
    bindings.by_chinese_member_name[p.first] = p.second;
  // @异常映射 commit (stage-3 W2): cross-file duplicates are DT-226.
  {
    std::vector<BindingTable::ExceptionMapping> to_add;
    for (const auto& m : file.exception_mappings) {
      std::string binary = DotsToSlashes(m.exception_binary_name);
      if (bindings.has_exception_mapping(binary)) {
        Report(diags, "DT-226",
               "@异常映射 与另一文件重复映射同一异常: " + binary, path,
               m.line);
        return false;
      }
      to_add.push_back({binary, m.error_code});
    }
    bindings.add_exception_mappings(to_add);
  }
  return true;
}

bool validate_dt_file(const std::string& dt_path, BindingTable& bindings,
                    Diagnostics& diags) {
  FILE* f = fopen(dt_path.c_str(), "rb");
  if (f == nullptr) {
    binding_detail::ReportError(diags, "BND-142", ".d.t 文件不存在或不可读: " + dt_path, dt_path);
    return false;
  }
  std::string text;
  char buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
  fclose(f);
  return validate_dt_text(text, dt_path, bindings, diags);
}

}  // namespace tiedirect
