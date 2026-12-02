// JVMS ch. 4 class file parser (design §5.3 steps 1-7).
#include "binding/diag_util.h"
#include "binding/class_file.h"

#include <cstring>
#include <map>
#include <vector>

#include "binding/hash_util.h"
#include "common/crypto.h"

namespace tiedirect {

namespace {

struct Reader {
  const uint8_t* data;
  size_t len;
  size_t pos = 0;
  bool Eof(size_t n) const { return pos + n > len; }
  bool U8(uint8_t* v) {
    if (Eof(1)) return false;
    *v = data[pos++];
    return true;
  }
  bool U16(uint16_t* v) {
    if (Eof(2)) return false;
    *v = static_cast<uint16_t>((data[pos] << 8) | data[pos + 1]);
    pos += 2;
    return true;
  }
  bool U32(uint32_t* v) {
    if (Eof(4)) return false;
    *v = (static_cast<uint32_t>(data[pos]) << 24) |
         (static_cast<uint32_t>(data[pos + 1]) << 16) |
         (static_cast<uint32_t>(data[pos + 2]) << 8) |
         static_cast<uint32_t>(data[pos + 3]);
    pos += 4;
    return true;
  }
  bool Bytes(size_t n, const uint8_t** out) {
    if (Eof(n)) return false;
    *out = data + pos;
    pos += n;
    return true;
  }
  bool Skip(size_t n) {
    if (Eof(n)) return false;
    pos += n;
    return true;
  }
};

// MUTF-8 (JVMS §4.4.7) → UTF-8. `\u0000` is encoded as 0xC0 0x80;
// surrogate pairs are combined into one code point.
bool Mutf8ToUtf8(const uint8_t* in, size_t len, std::string* out) {
  out->clear();
  size_t i = 0;
  auto push_utf8 = [&](uint32_t cp) {
    if (cp < 0x80) {
      out->push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
      out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
      out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  };
  auto decode3 = [&](size_t at, uint32_t* cp) {
    if (at + 2 >= len) return false;
    if ((in[at + 1] & 0xC0) != 0x80 || (in[at + 2] & 0xC0) != 0x80)
      return false;
    *cp = ((in[at] & 0x0F) << 12) | ((in[at + 1] & 0x3F) << 6) |
          (in[at + 2] & 0x3F);
    return true;
  };
  while (i < len) {
    uint8_t b = in[i];
    if (b == 0) return false;  // NUL must be 0xC0 0x80 in MUTF-8
    if ((b & 0x80) == 0) {
      push_utf8(b);
      ++i;
    } else if ((b & 0xE0) == 0xC0) {
      if (i + 1 >= len) return false;
      uint8_t b2 = in[i + 1];
      if ((b2 & 0xC0) != 0x80) return false;
      uint32_t cp = ((b & 0x1F) << 6) | (b2 & 0x3F);
      // Surrogate pair: high surrogate (2-byte seq) followed by a
      // 3-byte low surrogate (0xED 0xB0..0xBF 0x80..0xBF).
      if (cp >= 0xD800 && cp <= 0xDBFF) {
        uint32_t low = 0;
        if (i + 4 < len && in[i + 2] == 0xED && decode3(i + 2, &low) &&
            low >= 0xDC00 && low <= 0xDFFF) {
          push_utf8(0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00));
          i += 5;
          continue;
        }
        // Lone high surrogate: keep it as-is (U+D800) rather than failing;
        // the class file is structurally valid, the name is just unusual.
        push_utf8(cp);
        i += 2;
      } else {
        push_utf8(cp);
        i += 2;
      }
    } else if ((b & 0xF0) == 0xE0) {
      uint32_t cp = 0;
      if (!decode3(i, &cp)) return false;
      push_utf8(cp);
      i += 3;
    } else {
      return false;
    }
  }
  return true;
}

bool ValidBinaryName(const std::string& name) {
  if (name.empty()) return false;
  if (name.front() == '/' || name.back() == '/') return false;
  if (name.find(".class") != std::string::npos) return false;
  size_t pos = 0;
  while (pos < name.size()) {
    size_t slash = name.find('/', pos);
    size_t end = slash == std::string::npos ? name.size() : slash;
    if (end == pos) return false;  // empty segment
    pos = end + 1;
  }
  return true;
}

struct CpEntry {
  uint8_t tag = 0;
  std::string utf8;           // tag 1
  uint16_t index1 = 0;        // Class/String/Module/Package name_index
  uint16_t index2 = 0;        // ref types: name_and_type_index
  uint32_t u32 = 0;           // Integer/Float bits
  uint64_t u64 = 0;           // Long/Double bits
  uint8_t ref_kind = 0;       // MethodHandle
};

}  // namespace

bool ParseClassFile(const std::vector<uint8_t>& bytes,
                    const std::string& origin, ParsedClass* out,
                    Diagnostics& diags) {
  auto fail = [&](const std::string& code, const std::string& msg) {
    binding_detail::ReportError(diags, code, msg + " [" + origin + "]", origin);
    return false;
  };
  // Deferred Signature consistency checks (W9): a field/method
  // Signature may use a type variable declared on the class, whose
  // bounds only become known once the class Signature attribute (read
  // last, after fields/methods) is parsed. The shape check runs inline;
  // the erasure-vs-descriptor comparison runs after the class
  // attributes, with the class bounds as outer bounds.
  struct DeferredSigCheck {
    std::string kind;  // "字段" / "方法"
    std::string name;
    std::string generic_signature;
    std::string descriptor;
    bool is_enum_ctor = false;
  };
  std::vector<DeferredSigCheck> deferred;
  Reader r{bytes.data(), bytes.size(), 0};
  uint32_t magic = 0;
  if (!r.U32(&magic)) return fail("BND-115", "class 文件截断（魔数缺失）");
  if (magic != 0xCAFEBABEu)
    return fail("BND-101", "class 魔数非法（不是 0xCAFEBABE）");
  uint16_t minor = 0, major = 0;
  if (!r.U16(&minor) || !r.U16(&major))
    return fail("BND-115", "class 文件截断（版本缺失）");
  // Major is checked BEFORE the constant pool (design §5.3 step 1).
  if (major > 52)
    return fail("BND-121", "class major " + std::to_string(major) +
                                " 超过上限 52（Java 8）");
  if (major < 45)
    return fail("BND-122", "class major " + std::to_string(major) +
                                " 低于下限 45");
  out->major = major;
  out->minor = minor;
  out->sha256 = sha256_hex(bytes.data(), bytes.size());

  uint16_t cp_count = 0;
  if (!r.U16(&cp_count))
    return fail("BND-115", "class 文件截断（常量池计数缺失）");
  if (cp_count == 0)
    return fail("BND-111", "常量池计数为 0");
  std::vector<CpEntry> cp(cp_count);  // index 0 unused
  std::vector<bool> cp_reserved(cp_count, false);
  for (uint16_t idx = 1; idx < cp_count; ++idx) {
    uint8_t tag = 0;
    if (!r.U8(&tag))
      return fail("BND-115", "class 文件截断（常量池 tag）");
    CpEntry& e = cp[idx];
    e.tag = tag;
    auto need_u16 = [&](uint16_t* v) {
      if (!r.U16(v)) {
        fail("BND-115", "class 文件截断（常量池）");
        return false;
      }
      return true;
    };
    switch (tag) {
      case 1: {
        uint16_t len = 0;
        if (!need_u16(&len)) return false;
        const uint8_t* p = nullptr;
        if (!r.Bytes(len, &p))
          return fail("BND-115", "class 文件截断（Utf8）");
        if (!Mutf8ToUtf8(p, len, &e.utf8))
          return fail("BND-112", "常量池 Utf8 非法 MUTF-8 序列，索引 " +
                                      std::to_string(idx));
        break;
      }
      case 3:
      case 4: {
        if (!r.U32(&e.u32))
          return fail("BND-115", "class 文件截断（常量池 u4）");
        break;
      }
      case 5:
      case 6: {
        uint32_t hi = 0, lo = 0;
        if (!r.U32(&hi) || !r.U32(&lo))
          return fail("BND-115", "class 文件截断（Long/Double）");
        e.u64 = (static_cast<uint64_t>(hi) << 32) | lo;
        if (idx + 1 < cp_count) cp_reserved[idx + 1] = true;
        ++idx;  // long/double occupy two slots
        break;
      }
      case 7:
      case 8:
      case 19:
      case 20:
        if (!need_u16(&e.index1)) return false;
        break;
      case 9:
      case 10:
      case 11:
      case 12:
      case 17:
      case 18:
        if (!need_u16(&e.index1) || !need_u16(&e.index2)) return false;
        break;
      case 15: {
        if (!r.U8(&e.ref_kind) || !need_u16(&e.index1)) return false;
        if (e.ref_kind < 1 || e.ref_kind > 9)
          return fail("BND-111",
                      "MethodHandle reference_kind 非法，索引 " +
                          std::to_string(idx));
        break;
      }
      case 16:
        if (!need_u16(&e.index1)) return false;
        break;
      default:
        return fail("BND-111", "未知常量池 tag " + std::to_string(tag) +
                                    "，索引 " + std::to_string(idx));
    }
  }
  auto utf8_at = [&](uint16_t index, std::string* out_str) -> bool {
    if (index == 0 || index >= cp_count || cp_reserved[index] ||
        cp[index].tag != 1)
      return false;
    *out_str = cp[index].utf8;
    return true;
  };
  auto class_name_at = [&](uint16_t index, std::string* out_str) -> bool {
    if (index == 0 || index >= cp_count || cp_reserved[index] ||
        cp[index].tag != 7)
      return false;
    return utf8_at(cp[index].index1, out_str);
  };
  // Validate cross-references (BND-111 / BND-113).
  for (uint16_t idx = 1; idx < cp_count; ++idx) {
    if (cp_reserved[idx]) continue;
    const CpEntry& e = cp[idx];
    auto check_utf8_ref = [&](uint16_t ref) {
      return ref != 0 && ref < cp_count && !cp_reserved[ref] &&
             cp[ref].tag == 1;
    };
    auto check_class_ref = [&](uint16_t ref) {
      return ref != 0 && ref < cp_count && !cp_reserved[ref] &&
             cp[ref].tag == 7;
    };
    switch (e.tag) {
      case 7: case 8: case 19: case 20:
        if (!check_utf8_ref(e.index1))
          return fail("BND-111", "常量池索引指向非 Utf8 项，索引 " +
                                      std::to_string(idx));
        break;
      case 9: case 10: case 11:
        if (!check_class_ref(e.index1))
          return fail("BND-111", "常量池 Field/Methodref 类索引非法，索引 " +
                                      std::to_string(idx));
        if (e.index2 == 0 || e.index2 >= cp_count ||
            cp_reserved[e.index2] || cp[e.index2].tag != 12)
          return fail("BND-111",
                      "常量池 Field/Methodref 名字类型索引非法，索引 " +
                          std::to_string(idx));
        break;
      case 12:
        if (!check_utf8_ref(e.index1) || !check_utf8_ref(e.index2))
          return fail("BND-111", "NameAndType 索引指向非 Utf8 项，索引 " +
                                     std::to_string(idx));
        break;
      case 15:
        if (e.index1 == 0 || e.index1 >= cp_count || cp_reserved[e.index1])
          return fail("BND-111", "MethodHandle 引用索引非法，索引 " +
                                      std::to_string(idx));
        break;
      case 16: case 17: case 18:
        if (!check_utf8_ref(e.index1) && e.tag == 16)
          return fail("BND-111", "MethodType 描述符索引非法，索引 " +
                                      std::to_string(idx));
        if ((e.tag == 17 || e.tag == 18) &&
            (e.index2 == 0 || e.index2 >= cp_count ||
             cp_reserved[e.index2] || cp[e.index2].tag != 12))
          return fail("BND-111", "Dynamic/InvokeDynamic 索引非法，索引 " +
                                     std::to_string(idx));
        break;
      default:
        break;
    }
  }

  uint16_t access = 0, this_class = 0, super_class = 0;
  if (!r.U16(&access) || !r.U16(&this_class) || !r.U16(&super_class))
    return fail("BND-115", "class 文件截断（类级信息）");
  out->access_flags = access;
  if (!class_name_at(this_class, &out->binary_name))
    return fail("BND-111", "this_class 索引非法");
  if (!ValidBinaryName(out->binary_name))
    return fail("BND-114", "类名非法: " + out->binary_name);
  if (super_class != 0) {
    if (!class_name_at(super_class, &out->super_name))
      return fail("BND-111", "super_class 索引非法");
  }
  uint16_t iface_count = 0;
  if (!r.U16(&iface_count))
    return fail("BND-115", "class 文件截断（接口计数）");
  for (uint16_t i = 0; i < iface_count; ++i) {
    uint16_t idx = 0;
    if (!r.U16(&idx))
      return fail("BND-115", "class 文件截断（接口）");
    std::string name;
    if (!class_name_at(idx, &name))
      return fail("BND-111", "接口索引非法");
    out->interfaces.push_back(name);
  }

  auto read_attributes = [&](auto&& on_attr) -> bool {
    uint16_t attr_count = 0;
    if (!r.U16(&attr_count))
      return fail("BND-115", "class 文件截断（属性计数）");
    for (uint16_t i = 0; i < attr_count; ++i) {
      uint16_t name_idx = 0;
      uint32_t attr_len = 0;
      if (!r.U16(&name_idx) || !r.U32(&attr_len))
        return fail("BND-115", "class 文件截断（属性头）");
      std::string attr_name;
      if (!utf8_at(name_idx, &attr_name))
        return fail("BND-111", "属性名索引非法");
      if (attr_len > r.len - r.pos)
        return fail("BND-119", "属性长度越界: " + attr_name);
      const uint8_t* body = r.data + r.pos;
      size_t body_len = attr_len;
      if (!on_attr(attr_name, body, body_len)) return false;
      r.pos += attr_len;
    }
    return true;
  };

  // Fields.
  uint16_t field_count = 0;
  if (!r.U16(&field_count))
    return fail("BND-115", "class 文件截断（字段计数）");
  for (uint16_t i = 0; i < field_count; ++i) {
    ParsedField f;
    uint16_t name_idx = 0, desc_idx = 0;
    if (!r.U16(&f.access_flags) || !r.U16(&name_idx) || !r.U16(&desc_idx))
      return fail("BND-115", "class 文件截断（字段）");
    if (!utf8_at(name_idx, &f.name) || !utf8_at(desc_idx, &f.descriptor))
      return fail("BND-111", "字段名/描述符索引非法");
    std::string derr;
    if (!ParseFieldDescriptor(f.descriptor, &f.type, &derr))
      return fail("BND-116", "字段描述符非法 '" + f.descriptor + "': " + derr +
                                 "（字段 " + f.name + "）");
    if (!read_attributes([&](const std::string& aname, const uint8_t* body,
                             size_t blen) {
          if (aname == "ConstantValue") {
            if (blen != 2)
              return fail("BND-119", "ConstantValue 属性长度非法");
            uint16_t cv_idx =
                static_cast<uint16_t>((body[0] << 8) | body[1]);
            if (cv_idx == 0 || cv_idx >= cp_count || cp_reserved[cv_idx])
              return fail("BND-111", "ConstantValue 索引非法");
            const CpEntry& cv = cp[cv_idx];
            f.has_constant_value = true;
            switch (f.type.kind) {
              case JvmTypeRef::Kind::Long:
                if (cv.tag != 5) return fail("BND-111", "ConstantValue 类型不符");
                f.constant_value.kind = ConstantValue::Kind::Long;
                f.constant_value.int_value =
                    static_cast<int64_t>(cv.u64);
                break;
              case JvmTypeRef::Kind::Float:
                if (cv.tag != 4) return fail("BND-111", "ConstantValue 类型不符");
                f.constant_value.kind = ConstantValue::Kind::Float;
                {
                  float fv;
                  uint32_t bits = cv.u32;
                  memcpy(&fv, &bits, 4);
                  f.constant_value.double_value = fv;
                }
                break;
              case JvmTypeRef::Kind::Double:
                if (cv.tag != 6) return fail("BND-111", "ConstantValue 类型不符");
                f.constant_value.kind = ConstantValue::Kind::Double;
                {
                  double dv;
                  uint64_t bits = cv.u64;
                  memcpy(&dv, &bits, 8);
                  f.constant_value.double_value = dv;
                }
                break;
              case JvmTypeRef::Kind::Object:
                if (cv.tag != 8) return fail("BND-111", "ConstantValue 类型不符");
                f.constant_value.kind = ConstantValue::Kind::String;
                if (!utf8_at(cp[cv_idx].index1,
                             &f.constant_value.string_value))
                  return fail("BND-111", "ConstantValue 字符串索引非法");
                break;
              default:
                if (cv.tag != 3) return fail("BND-111", "ConstantValue 类型不符");
                f.constant_value.kind = ConstantValue::Kind::Int;
                f.constant_value.int_value =
                    static_cast<int32_t>(cv.u32);
                break;
            }
          } else if (aname == "Signature") {
            if (blen != 2)
              return fail("BND-119", "Signature 属性长度非法");
            uint16_t s_idx =
                static_cast<uint16_t>((body[0] << 8) | body[1]);
            if (!utf8_at(s_idx, &f.generic_signature))
              return fail("BND-111", "Signature 索引非法");
            std::string erased, eerr;
            if (!EraseSignature(f.generic_signature, &erased, &eerr))
              return fail("BND-118", "字段 Signature 形态非法 '" +
                                          f.generic_signature +
                                          "': " + eerr);
            deferred.push_back(DeferredSigCheck{"字段", f.name,
                                                f.generic_signature,
                                                f.descriptor, false});
          }
          return true;
        }))
      return false;
    out->fields.push_back(std::move(f));
  }
  // Duplicate field (name, descriptor) check (BND-117).
  for (size_t i = 0; i < out->fields.size(); ++i)
    for (size_t j = i + 1; j < out->fields.size(); ++j)
      if (out->fields[i].name == out->fields[j].name &&
          out->fields[i].descriptor == out->fields[j].descriptor)
        return fail("BND-117", "类内字段重复: " + out->fields[i].name + " " +
                                    out->fields[i].descriptor);

  // Methods.
  uint16_t method_count = 0;
  if (!r.U16(&method_count))
    return fail("BND-115", "class 文件截断（方法计数）");
  for (uint16_t i = 0; i < method_count; ++i) {
    ParsedMethod m;
    uint16_t name_idx = 0, desc_idx = 0;
    if (!r.U16(&m.access_flags) || !r.U16(&name_idx) || !r.U16(&desc_idx))
      return fail("BND-115", "class 文件截断（方法）");
    if (!utf8_at(name_idx, &m.name) || !utf8_at(desc_idx, &m.descriptor))
      return fail("BND-111", "方法名/描述符索引非法");
    std::string derr;
    if (!ParseMethodDescriptor(m.descriptor, &m.param_types, &m.return_type,
                               &derr))
      return fail("BND-116", "方法描述符非法 '" + m.descriptor + "': " +
                                 derr + "（方法 " + m.name + "）");
    if (!read_attributes([&](const std::string& aname, const uint8_t* body,
                             size_t blen) {
          if (aname == "Signature") {
            if (blen != 2)
              return fail("BND-119", "Signature 属性长度非法");
            uint16_t s_idx =
                static_cast<uint16_t>((body[0] << 8) | body[1]);
            if (!utf8_at(s_idx, &m.generic_signature))
              return fail("BND-111", "Signature 索引非法");
            std::string erased, eerr;
            if (!EraseSignature(m.generic_signature, &erased, &eerr))
              return fail("BND-118", "方法 Signature 形态非法 '" +
                                          m.generic_signature +
                                          "': " + eerr);
            // javac quirk (JVMS §4.7.9.1, enum constructors): an enum
            // constructor's Signature is `()V` even though its
            // descriptor is `(Ljava/lang/String;I)V` — the two synthetic
            // parameters (name, ordinal) are not in the generic
            // signature. Skip the consistency check for enum
            // constructors (found by the binding tests on the real
            // annotation jar: InspectableProperty$ValueType).
            bool is_enum_ctor =
                m.name == "<init>" && (out->access_flags & 0x4000) != 0;
            deferred.push_back(DeferredSigCheck{"方法", m.name,
                                                m.generic_signature,
                                                m.descriptor, is_enum_ctor});
          } else if (aname == "Exceptions") {
            if (blen < 2)
              return fail("BND-119", "Exceptions 属性长度非法");
            uint16_t n = static_cast<uint16_t>((body[0] << 8) | body[1]);
            if (blen != 2u + 2u * n)
              return fail("BND-119", "Exceptions 属性长度与计数不符");
            for (uint16_t k = 0; k < n; ++k) {
              uint16_t c_idx = static_cast<uint16_t>(
                  (body[2 + 2 * k] << 8) | body[3 + 2 * k]);
              std::string ex;
              if (!class_name_at(c_idx, &ex))
                return fail("BND-111", "Exceptions 类索引非法");
              m.exceptions.push_back(ex);
            }
          }
          return true;  // Code and all other attributes: skip by length.
        }))
      return false;
    out->methods.push_back(std::move(m));
  }
  for (size_t i = 0; i < out->methods.size(); ++i)
    for (size_t j = i + 1; j < out->methods.size(); ++j)
      if (out->methods[i].name == out->methods[j].name &&
          out->methods[i].descriptor == out->methods[j].descriptor)
        return fail("BND-117", "类内方法重复: " + out->methods[i].name + " " +
                                    out->methods[i].descriptor);

  // Class-level attributes.
  if (!read_attributes([&](const std::string& aname, const uint8_t* body,
                           size_t blen) {
        if (aname == "Signature") {
          if (blen != 2) return fail("BND-119", "Signature 属性长度非法");
          uint16_t s_idx = static_cast<uint16_t>((body[0] << 8) | body[1]);
          if (!utf8_at(s_idx, &out->generic_signature))
            return fail("BND-111", "Signature 索引非法");
        } else if (aname == "SourceFile") {
          if (blen != 2) return fail("BND-119", "SourceFile 属性长度非法");
          uint16_t s_idx = static_cast<uint16_t>((body[0] << 8) | body[1]);
          if (!utf8_at(s_idx, &out->source_file))
            return fail("BND-111", "SourceFile 索引非法");
        } else if (aname == "InnerClasses") {
          if (blen < 2) return fail("BND-119", "InnerClasses 属性长度非法");
          uint16_t n = static_cast<uint16_t>((body[0] << 8) | body[1]);
          if (blen != 2u + 8u * n)
            return fail("BND-119", "InnerClasses 属性长度与计数不符");
          for (uint16_t k = 0; k < n; ++k) {
            const uint8_t* e = body + 2 + 8 * k;
            auto rd = [&](int o) {
              return static_cast<uint16_t>((e[o] << 8) | e[o + 1]);
            };
            ParsedInnerClass ic;
            uint16_t inner_idx = rd(0), outer_idx = rd(2),
                     name_idx = rd(4);
            ic.access_flags = rd(6);
            if (inner_idx == 0 ||
                !class_name_at(inner_idx, &ic.inner_name))
              return fail("BND-111", "InnerClasses 内类索引非法");
            if (outer_idx != 0 && !class_name_at(outer_idx, &ic.outer_name))
              return fail("BND-111", "InnerClasses 外类索引非法");
            if (name_idx != 0 && !utf8_at(name_idx, &ic.simple_name))
              return fail("BND-111", "InnerClasses 简单名索引非法");
            out->inner_classes.push_back(std::move(ic));
          }
        }
        return true;
      }))
    return false;

  // Deferred Signature consistency checks (W9): run after the class
  // Signature is known, with the class type-variable bounds as outer
  // bounds for erasure. A method/field signature that references a
  // class-level type variable erases to that variable's bound here,
  // not to Object.
  {
    std::map<std::string, std::string> class_bounds;
    if (!out->generic_signature.empty()) {
      std::string perr;
      if (!ParseTypeVarBounds(out->generic_signature, &class_bounds, &perr))
        return fail("BND-118", "类 Signature 形态非法 '" +
                                   out->generic_signature + "': " + perr);
    }
    for (const auto& d : deferred) {
      if (d.is_enum_ctor) continue;
      std::string erased, eerr;
      if (!EraseSignatureWithOuter(d.generic_signature, class_bounds,
                                   &erased, &eerr))
        return fail("BND-118", d.kind + " Signature 形态非法 '" +
                                   d.generic_signature + "': " + eerr);
      if (erased != d.descriptor)
        return fail("BND-118", d.kind + " Signature 擦除后与描述符不一致: " +
                                   d.generic_signature + " vs " + d.descriptor);
    }
  }

  if (r.pos != r.len)
    return fail("BND-115", "class 文件尾部有多余字节（" +
                               std::to_string(r.len - r.pos) + " 字节）");
  return true;
}

}  // namespace tiedirect
