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
  enum class Kind { String, IntDec, Bool, Reference };
  std::string ns_uri;  // "" = no namespace; kAndroidNamespace for android:
  std::string name;
  std::string value;  // string form (for IntDec/Bool: canonical rendering;
                      // for Reference: canonical "@android:style/<Name>"
                      // or "@0x........" when the id has no known name)
  Kind kind = Kind::String;
  int32_t int_value = 0;  // IntDec / Bool payload
  int32_t ref_value = 0;  // Reference payload (resource id, e.g. 0x01030007)

  static AxmlAttribute String(const std::string& ns, const std::string& name,
                              const std::string& value) {
    AxmlAttribute a;
    a.ns_uri = ns;
    a.name = name;
    a.value = value;
    a.kind = Kind::String;
    return a;
  }
  // D-INT-88: a resource reference (TYPE_REFERENCE, 0x01). The system
  // only resolves resource-typed manifest attributes (theme, icon) when
  // they are references; a TYPE_STRING "@android:style/..." is ignored
  // (PackageParser's getResourceId returns 0), so the declared
  // NoTitleBar.Fullscreen theme never applied and the default theme's
  // title bar covered the WebView content. `canonical` is the
  // "@android:style/<Name>" form kept for string consumers (attr_value).
  static AxmlAttribute Reference(const std::string& ns, const std::string& name,
                                 const std::string& canonical,
                                 int32_t res_id) {
    AxmlAttribute a;
    a.ns_uri = ns;
    a.name = name;
    a.value = canonical;
    a.kind = Kind::Reference;
    a.ref_value = res_id;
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

// D-INT-88: framework style resource ids (android.R.style, API 35
// android.jar; Theme.NoTitleBar.Fullscreen cross-checked against aapt2:
// 0x01030007). Forward lookup maps a "@android:style/<Name>" name to its
// id (for emitting a TYPE_REFERENCE theme); reverse lookup recovers the
// canonical name from an id read back from a binary manifest. Unknown
// names/ids return false (callers fall back to the string form).
bool FrameworkStyleId(const std::string& style_name, int32_t* out_id);
bool FrameworkStyleName(int32_t res_id, std::string* out_canonical);

// D-INT-121: framework mipmap/drawable resource ids (android.R.mipmap /
// android.R.drawable, API 35 android.jar; sym_def_app_icon cross-checked:
// mipmap 0x010D0000, drawable 0x01080093). Forward lookup maps a
// "@android:mipmap/<Name>" / "@android:drawable/<Name>" name to its id
// (for emitting a TYPE_REFERENCE icon); reverse lookup recovers the
// canonical name from an id. Unknown names/ids return false (callers fall
// back to the string form / report MFT-351).
bool FrameworkMipmapId(const std::string& name, int32_t* out_id);
bool FrameworkMipmapName(int32_t res_id, std::string* out_canonical);
bool FrameworkDrawableId(const std::string& name, int32_t* out_id);
bool FrameworkDrawableName(int32_t res_id, std::string* out_canonical);

}  // namespace tiedirect
