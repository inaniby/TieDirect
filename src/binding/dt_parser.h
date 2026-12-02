// `.d.t` declaration-subset parser (design §5.6, A-N23/S-9: this
// parser lives in binding/ and never reuses src/parser/).
//
// S1 `.d.t` concrete syntax (defined here; the design fixes the
// semantics and the R1-R10 rules, not the line syntax):
//
//   // comment (whole line, or trailing after a declaration)
//   @导入Java("android/app/Activity")        // file top level
//   @异常映射("java/io/IOException", 2)       // file top level (stage-3 W2)
//   @指代类("android/app/Activity")          // class header
//   @TiecodeClass("活动")                    // class header (alt. form)
//   @TiecodeAlias("android/app/Activity")    // class header
//   @输出名("Activity")                      // class / member header
//   @禁止输出 / @强制输出 / @禁止创建对象     // class header
//   类 活动                                  // class declaration
//       @静态 / @私有 / @隐藏                // member header
//       @TiecodeMethod("setTitle(java/lang/CharSequence): void")
//       方法 设置标题(标题: 文本)            // no return type => void
//       方法 取标题(): 文本
//       字段 标题: 文本
//       @静态 字段 计数: 整数
//
// Annotations attach to the following declaration. A class body runs
// until the next `类` declaration or EOF. Member type names are kept
// as written; mapping to descriptors happens in dt_validator.cpp
// (the mapping table is sema's in the full design; stage 1 carries a
// minimal built-in copy, see dt_validator.h).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/diagnostics.h"

namespace tiedirect {

struct DtAnnotation {
  std::string name;   // e.g. "指代类", "TiecodeMethod", "静态"
  std::string value;  // string argument, or empty
  // Optional second argument: only @异常映射 uses it (an integer error
  // code, kept as written; validated in dt_validator.cpp). Other
  // annotations ignore it.
  std::string value2;
  bool has_value2 = false;
  uint32_t line = 0;
};

struct DtParam {
  std::string name;       // Chinese parameter name
  std::string type_name;  // as written, e.g. "文本", "整数[]"
};

struct DtMethod {
  std::string chinese_name;
  std::string return_type_name;  // empty => void
  std::vector<DtParam> params;
  std::vector<DtAnnotation> annotations;
  uint32_t line = 0;
};

struct DtField {
  std::string chinese_name;
  std::string type_name;
  std::vector<DtAnnotation> annotations;
  uint32_t line = 0;
};

struct DtClass {
  std::string chinese_name;
  std::vector<DtAnnotation> annotations;  // class-header annotations
  std::vector<DtMethod> methods;
  std::vector<DtField> fields;
  uint32_t line = 0;
};

// One @异常映射("java/io/IOException", 2) declaration (stage-3 W2,
// design §3.5): exception binary name -> error code.
struct DtExceptionMapping {
  std::string exception_binary_name;  // e.g. "java/io/IOException"
  int32_t error_code = 0;
  uint32_t line = 0;
};

struct DtFile {
  std::string path;
  std::vector<DtAnnotation> imports_java;  // @导入Java at file top level
  std::vector<DtClass> classes;
  // @异常映射 at file top level (stage-3 W2, design §3.5): exception
  // binary name -> error code. Merged into BindingTable by the
  // validator; unmapped exceptions use the generic code (1, see
  // BindingTable::kGenericExceptionErrorCode).
  std::vector<DtExceptionMapping> exception_mappings;
};

// Parse a .d.t file from its text. Syntax errors are DT-2xx
// diagnostics (DT-220 series for malformed declarations).
bool ParseDtFile(const std::string& text, const std::string& path,
                 DtFile* out, Diagnostics& diags);
bool ParseDtFileFromDisk(const std::string& path, DtFile* out,
                         Diagnostics& diags);

// Helpers shared with the validator.
bool DtHasAnnotation(const std::vector<DtAnnotation>& anns,
                     const std::string& name);
const DtAnnotation* DtFindAnnotation(const std::vector<DtAnnotation>& anns,
                                     const std::string& name);
// Valid Chinese identifier (R7): CJK letter / '_' / ASCII letter first,
// then CJK / digit / '_' / ASCII letter.
bool IsValidChineseIdentifier(const std::string& name);

}  // namespace tiedirect
