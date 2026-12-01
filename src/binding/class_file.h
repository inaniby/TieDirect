// class file parsing (JVMS ch. 4, design §5.3). Reads only what the
// binding table needs: constant pool (17 tags), class info, fields,
// methods, and the Signature / InnerClasses / ConstantValue /
// Exceptions / SourceFile attributes. Method bodies (Code) are skipped
// by length, never executed or decoded.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "binding/descriptor.h"
#include "common/diagnostics.h"

namespace tiedirect {

struct ConstantValue {
  enum class Kind { Int, Long, Float, Double, String };
  Kind kind = Kind::Int;
  int64_t int_value = 0;     // Int/Long (sign-extended)
  double double_value = 0;   // Float/Double
  std::string string_value;  // String
};

struct ParsedField {
  std::string name;
  std::string descriptor;
  JvmTypeRef type;
  uint16_t access_flags = 0;
  bool has_constant_value = false;
  ConstantValue constant_value;
  std::string generic_signature;
};

struct ParsedMethod {
  std::string name;
  std::string descriptor;
  std::vector<JvmTypeRef> param_types;
  JvmTypeRef return_type;
  uint16_t access_flags = 0;
  std::string generic_signature;
  std::vector<std::string> exceptions;
};

struct ParsedInnerClass {
  std::string inner_name;  // binary name of the inner class
  std::string outer_name;  // empty when anonymous / top-level context
  std::string simple_name;  // empty for anonymous classes
  uint16_t access_flags = 0;
};

struct ParsedClass {
  std::string binary_name;
  std::string super_name;  // empty for java/lang/Object itself
  std::vector<std::string> interfaces;
  uint16_t access_flags = 0;
  uint16_t major = 0;
  uint16_t minor = 0;
  std::vector<ParsedField> fields;
  std::vector<ParsedMethod> methods;
  std::vector<ParsedInnerClass> inner_classes;
  std::string source_file;
  std::string generic_signature;
  std::string sha256;  // of the raw class bytes (duplicate-class dedup)
};

// Parse one class file. `origin` is used in diagnostics
// ("<archive>!<entry>"). Returns false + BND-11x on any structural error.
bool ParseClassFile(const std::vector<uint8_t>& bytes,
                    const std::string& origin, ParsedClass* out,
                    Diagnostics& diags);

}  // namespace tiedirect
