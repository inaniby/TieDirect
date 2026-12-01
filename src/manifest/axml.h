// Binary XML (AXML) writer + reader (design §6.3). Self-written, no
// aapt/aapt2. The writer emits the §6.3 node skeleton; the reader is
// used for the write-then-reread self-check (MFT-312), for AAR manifest
// parsing, and for APK self-verification (V-S5).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/diagnostics.h"

namespace tiedirect {

inline const char* kAndroidNamespace =
    "http://schemas.android.com/apk/res/android";

struct AxmlAttribute {
  enum class Kind { String, IntDec, Bool };
  std::string ns_uri;  // "" = no namespace; kAndroidNamespace for android:
  std::string name;
  std::string value;  // string form (for IntDec/Bool: canonical rendering)
  Kind kind = Kind::String;
  int32_t int_value = 0;  // IntDec / Bool payload

  static AxmlAttribute String(const std::string& ns, const std::string& name,
                              const std::string& value) {
    AxmlAttribute a;
    a.ns_uri = ns;
    a.name = name;
    a.value = value;
    a.kind = Kind::String;
    return a;
  }
  static AxmlAttribute Int(const std::string& ns, const std::string& name,
                           int32_t value) {
    AxmlAttribute a;
    a.ns_uri = ns;
    a.name = name;
    a.value = std::to_string(value);
    a.kind = Kind::IntDec;
    a.int_value = value;
    return a;
  }
  static AxmlAttribute Boolean(const std::string& ns, const std::string& name,
                               bool value) {
    AxmlAttribute a;
    a.ns_uri = ns;
    a.name = name;
    a.value = value ? "true" : "false";
    a.kind = Kind::Bool;
    a.int_value = value ? 1 : 0;
    return a;
  }
};

struct AxmlElement {
  std::string name;
  std::vector<AxmlAttribute> attrs;
  std::vector<AxmlElement> children;

  const AxmlAttribute* find_attr(const std::string& name) const;
  const AxmlAttribute* find_attr(const std::string& ns,
                                 const std::string& name) const;
  std::string attr_value(const std::string& ns, const std::string& name,
                         const std::string& fallback = "") const;
};

// Serialize one element tree to AXML bytes. False + diagnostic on
// internal errors (empty element name, oversized strings).
bool write_axml(const AxmlElement& root, std::vector<uint8_t>* out,
                Diagnostics& diags);

// Parse AXML bytes back into an element tree. False + MFT-312-ish
// diagnostic on malformed input.
bool read_axml(const std::vector<uint8_t>& bytes, AxmlElement* root,
               Diagnostics& diags);

// UTF-8 <-> UTF-16LE helpers (string pool encoding). Exposed for tests.
bool utf8_to_utf16(const std::string& utf8, std::vector<uint16_t>* out);
std::string utf16_to_utf8(const uint16_t* units, size_t count);

}  // namespace tiedirect
