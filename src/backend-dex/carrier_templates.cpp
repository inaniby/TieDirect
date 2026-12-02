// 回调载体类模板（设计 §2.2）：两个类、五个方法、字段 mNativeHandle。
#include "backend-dex/carrier_templates.h"

#include <algorithm>
#include <map>
#include <set>

#include "backend-dex/dex_debug.h"
#include "backend-dex/synth_classes.h"
#include "common/utf8.h"

namespace tiedirect {
namespace {

// ---- Dalvik opcode 表（本文件独立拼写，对照 Dalvik 字节码规范） ----
// D-INT-30 教训：发射器与校验器不得共用同一张 opcode 表；此处是
// 第三份独立拼写（模板建码用）。三份表各自对照规范写，测试断言每种
// 返回形态的精确 opcode 字节（0x0e/0x0f/0x10/0x11）。
// 注意：0x0e 是 return-void，0x11 才是 return-object——第 0 段探针
// 文档（MIN-DEX.md §1）曾把 return-object 误写作 0x0e，W0 真机
// VerifyError 已证实那是错的；此处三份表均以规范为准。
constexpr uint16_t kOpReturnVoid = 0x0e;
constexpr uint16_t kOpMoveResultObject = 0x0c;
constexpr uint16_t kOpIgetWide = 0x53;       // iget-wide，格式 22c
constexpr uint16_t kOpInvokeVirtual = 0x6e;  // 格式 35c
constexpr uint16_t kOpInvokeSuper = 0x6f;    // 格式 35c
constexpr uint16_t kOpInvokeDirect = 0x70;   // 格式 35c
constexpr uint16_t kOpInvokeStatic = 0x71;   // 格式 35c

constexpr uint32_t kAccPublic = 0x1;
constexpr uint32_t kAccPrivate = 0x2;
constexpr uint32_t kAccStatic = 0x8;
constexpr uint32_t kAccNative = 0x100;
constexpr uint32_t kAccConstructor = 0x10000;

constexpr const char* kActivitySuper = "android/app/NativeActivity";
constexpr const char* kActivityResultSuper = "android/app/Activity";
constexpr const char* kReceiverSuper = "android/content/BroadcastReceiver";
constexpr const char* kIntentClass = "android/content/Intent";

// 35c 格式（invoke-*）：3 个码元。对照 Dalvik 字节码规范：
//   unit0 = opcode | (G << 8) | (A << 12)，A = 参数寄存器数（0–5，
//   bits 12–15），G = 第 5 个参数寄存器（bits 8–11）；unit1 = 方法
//   引用索引；unit2 = C | D<<4 | E<<8 | F<<12（第 1–4 个参数寄存器）。
// D-INT-38：此处曾把 A 与 G 写反（A << 8 | G << 12），A 永远是 0，
// 参数个数被写进了 G，真机报 invalid arg count (0) in invoke-*。
uint16_t invoke_unit0(uint16_t opcode, int arg_count, int reg_g) {
  return static_cast<uint16_t>(opcode | (reg_g << 8) | (arg_count << 12));
}
uint16_t invoke_unit2(int c, int d, int e, int f) {
  return static_cast<uint16_t>(c | (d << 4) | (e << 8) | (f << 12));
}
// 22c 格式（iget-wide 等）：2 个码元。
//   unit0 = opcode | (A << 8) | (B << 12)，A = 目标寄存器，B = 对象寄存器。
uint16_t field22c_unit0(uint16_t opcode, int reg_a, int reg_b) {
  return static_cast<uint16_t>(opcode | (reg_a << 8) | (reg_b << 12));
}
// 11x 格式（move-result-* / return）：1 个码元，opcode | (A << 8)。
uint16_t reg11x(uint16_t opcode, int reg_a) {
  return static_cast<uint16_t>(opcode | (reg_a << 8));
}

// ---- 描述符解析 ----
// 解析单个类型描述符（s[pos..]），成功时 out 为完整描述符、pos 移到
// 下一个描述符起点。dims 统计数组维数（>255 即非法）。
bool parse_one_type(const std::string& s, size_t& pos, std::string& out,
                    bool allow_void) {
  size_t start = pos;
  int dims = 0;
  while (pos < s.size() && s[pos] == '[') {
    ++pos;
    ++dims;
    if (dims > 255) return false;
  }
  if (pos >= s.size()) return false;
  char c = s[pos];
  if (c == 'L') {
    size_t semi = s.find(';', pos);
    if (semi == std::string::npos) return false;
    pos = semi + 1;
  } else if (c == 'V' || c == 'Z' || c == 'B' || c == 'S' || c == 'C' ||
             c == 'I' || c == 'J' || c == 'F' || c == 'D') {
    if (c == 'V' && (dims > 0 || !allow_void)) return false;
    ++pos;
  } else {
    return false;
  }
  out = s.substr(start, pos - start);
  return true;
}

bool parse_method_descriptor(const std::string& d,
                             std::vector<std::string>& params, std::string& ret) {
  params.clear();
  if (d.empty() || d[0] != '(') return false;
  size_t pos = 1;
  while (pos < d.size() && d[pos] != ')') {
    std::string t;
    if (!parse_one_type(d, pos, t, /*allow_void=*/false)) return false;
    params.push_back(t);
    if (params.size() > 255) return false;
  }
  if (pos >= d.size() || d[pos] != ')') return false;
  ++pos;
  if (!parse_one_type(d, pos, ret, /*allow_void=*/true)) return false;
  return pos == d.size();
}

// shorty 字符：引用/数组坍缩为 'L'，其余取首字符。
char shorty_char(const std::string& type) {
  char c = type.empty() ? '?' : type[0];
  return (c == 'L' || c == '[') ? 'L' : c;
}

std::string make_shorty(const std::string& ret,
                        const std::vector<std::string>& params) {
  std::string s;
  s.push_back(shorty_char(ret));
  for (const std::string& p : params) s.push_back(shorty_char(p));
  return s;
}

// UTF-16 码元序列（字符串排序键）：按码点解码，> U+FFFF 编为代理对。
bool utf16_key(const std::string& s, std::vector<uint16_t>& key) {
  key.clear();
  size_t pos = 0;
  while (pos < s.size()) {
    char32_t cp = 0;
    size_t len = 0;
    if (!decode_utf8(s, pos, cp, len)) return false;
    pos += len;
    if (cp < 0x10000) {
      key.push_back(static_cast<uint16_t>(cp));
    } else {
      cp -= 0x10000;
      key.push_back(static_cast<uint16_t>(0xD800 + (cp >> 10)));
      key.push_back(static_cast<uint16_t>(0xDC00 + (cp & 0x3FF)));
    }
  }
  return true;
}

std::string class_descriptor(const std::string& binary_name) {
  return "L" + binary_name + ";";
}

std::string binary_to_package_prefix(const std::string& package_name) {
  std::string out = package_name;
  for (char& c : out) {
    if (c == '.') c = '/';
  }
  return out;
}

// 事件名 → 处理函数源码位置（行号与文件路径）。找不到返回 line 0。
struct HandlerLoc {
  uint32_t line = 0;
  std::string file;
  bool found = false;
};
HandlerLoc find_handler_loc(const IrModule& ir, const std::string& event_name) {
  HandlerLoc loc;
  for (const IrClass& cls : ir.classes) {
    for (const IrEventInfo& e : cls.events) {
      if (e.name != event_name || e.handler_name.empty()) continue;
      for (const IrFunction& fn : ir.functions) {
        if (fn.qualified_name != e.handler_name) continue;
        loc.line = fn.range.begin.line;
        uint32_t fid = fn.range.begin.file;
        if (fid < ir.files.size()) loc.file = ir.files[fid];
        loc.found = true;
        return loc;
      }
    }
  }
  return loc;
}

CarrierMethod make_native(const std::string& name, const std::string& desc) {
  CarrierMethod m;
  m.name = name;
  m.descriptor = desc;
  m.access_flags = kAccPublic | kAccStatic | kAccNative;  // 0x109
  m.debug_line = 0;  // native 方法无 code、无 debug_info
  return m;
}

CarrierMethod make_init(int super_init_idx) {
  CarrierMethod m;
  m.name = "<init>";
  m.descriptor = "()V";
  m.access_flags = kAccPublic | kAccConstructor;  // 0x10001
  m.registers_size = 1;
  m.ins_size = 1;
  m.outs_size = 1;
  m.debug_line = 1;  // 模板自带行（设计 §2.7）
  // invoke-direct {v0}, super.<init>()V；return-void。
  m.code = {invoke_unit0(kOpInvokeDirect, 1, 0),
            static_cast<uint16_t>(super_init_idx), 0x0000, kOpReturnVoid};
  return m;
}

}  // namespace

// ---- DexRefTables ----

int DexRefTables::string_index(const std::string& s) const {
  auto it = std::lower_bound(strings.begin(), strings.end(), s,
                             [](const std::string& a, const std::string& b) {
                               std::vector<uint16_t> ka, kb;
                               utf16_key(a, ka);
                               utf16_key(b, kb);
                               return ka < kb;
                             });
  if (it != strings.end() && *it == s) {
    return static_cast<int>(it - strings.begin());
  }
  return -1;
}
int DexRefTables::type_index(const std::string& t) const {
  for (size_t i = 0; i < types.size(); ++i) {
    if (types[i] == t) return static_cast<int>(i);
  }
  return -1;
}
int DexRefTables::proto_index(const std::string& return_type,
                              const std::vector<std::string>& params) const {
  for (size_t i = 0; i < protos.size(); ++i) {
    if (protos[i].return_type == return_type && protos[i].params == params) {
      return static_cast<int>(i);
    }
  }
  return -1;
}
int DexRefTables::proto_index_for_descriptor(const std::string& descriptor) const {
  std::vector<std::string> params;
  std::string ret;
  if (!parse_method_descriptor(descriptor, params, ret)) return -1;
  return proto_index(ret, params);
}
int DexRefTables::method_index(const std::string& class_desc,
                               const std::string& name,
                               const std::string& proto) const {
  for (size_t i = 0; i < methods.size(); ++i) {
    if (methods[i].class_desc == class_desc && methods[i].name == name &&
        methods[i].proto == proto) {
      return static_cast<int>(i);
    }
  }
  return -1;
}
int DexRefTables::field_index(const std::string& class_desc,
                              const std::string& name,
                              const std::string& type) const {
  for (size_t i = 0; i < fields.size(); ++i) {
    if (fields[i].class_desc == class_desc && fields[i].name == name &&
        fields[i].type == type) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

// 回填编译器产物（功能方法、生命周期覆写、$code 方法）的引用索
// 引（第 3 段 W4）。<init> 方法跳过：其 ref_fixups 里的父类 <init>
// 引用仅供 build_ref_tables 收集（体由 fill_synthetic_methods 手
// 写，不经 patch_compiled_refs；code_offset 无用）。
bool patch_carrier_refs(CarrierSet& skeleton, const DexRefTables& tables,
                        Diagnostics& diags) {
  for (CarrierClass& cls : skeleton.classes) {
    for (CarrierMethod& m : cls.methods) {
      if (m.name == "<init>" || m.ref_fixups.empty()) continue;
      CompiledMethod compiled;
      compiled.code = m.code;
      compiled.ref_fixups = m.ref_fixups;
      SourceRange range;
      range.begin.line = m.debug_line;
      range.end.line = m.debug_line;
      if (!patch_compiled_refs(compiled, tables, diags, range)) return false;
      m.code = compiled.code;
    }
  }
  return true;
}

DexRefTables build_ref_tables(const CarrierSet& carriers, Diagnostics& diags) {
  DexRefTables tables;
  std::set<std::string> string_set;
  std::set<std::string> type_set;
  std::map<std::pair<std::string, std::vector<std::string>>, DexRefTables::Proto>
      proto_map;

  auto add_type = [&](const std::string& t) { type_set.insert(t); };
  auto add_string = [&](const std::string& s) { string_set.insert(s); };

  // 收集全部方法/字段引用（含隐含引用）与类型。
  std::vector<DexRefTables::MethodRef> all_methods;
  std::vector<DexRefTables::FieldRef> all_fields;
  auto add_method = [&](const std::string& cls, const std::string& name,
                        const std::string& proto) {
    DexRefTables::MethodRef r{cls, name, proto};
    for (const auto& e : all_methods) {
      if (e.class_desc == cls && e.name == name && e.proto == proto) return;
    }
    all_methods.push_back(r);
    std::vector<std::string> params;
    std::string ret;
    if (!parse_method_descriptor(proto, params, ret)) {
      diags.error("TD-D-105", "方法描述符非法：" + cls + "." + name + proto,
                  SourceRange{});
      return;
    }
    add_type(cls);
    add_string(name);
    add_type(ret);
    for (const std::string& p : params) add_type(p);
    auto key = std::make_pair(ret, params);
    if (proto_map.find(key) == proto_map.end()) {
      DexRefTables::Proto pr;
      pr.return_type = ret;
      pr.params = params;
      pr.shorty = make_shorty(ret, params);
      proto_map[key] = pr;
      add_string(pr.shorty);
    }
  };
  auto add_field = [&](const std::string& cls, const std::string& name,
                       const std::string& type) {
    DexRefTables::FieldRef r{cls, name, type};
    for (const auto& e : all_fields) {
      if (e.class_desc == cls && e.name == name && e.type == type) return;
    }
    all_fields.push_back(r);
    add_type(cls);
    add_string(name);
    add_type(type);
  };

  for (const CarrierClass& cls : carriers.classes) {
    std::string desc = class_descriptor(cls.binary_name);
    std::string super_desc = class_descriptor(cls.super_name);
    add_type(desc);
    add_type(super_desc);
    add_string(desc);
    add_string(super_desc);
    for (const std::string& iface : cls.interfaces) {
      add_type(class_descriptor(iface));
      add_string(class_descriptor(iface));
    }
    for (const CarrierField& f : cls.fields) {
      if (f.type.empty()) {
        diags.error("TD-D-107", "类型描述符非法：字段 " + cls.binary_name + "." +
                                    f.name + " 类型为空",
                    SourceRange{});
        continue;
      }
      add_field(desc, f.name, f.type);
    }
    for (const CarrierMethod& m : cls.methods) {
      add_method(desc, m.name, m.descriptor);
      // try 的 catch 类型须进类型表（第 3 段 W2）。
      for (const DexTryItem& t : m.tries)
        for (const DexTryHandler& h : t.handlers)
          if (!h.type_desc.empty()) add_type(h.type_desc);
      // IR→Dalvik 编译器（第 3 段 W4）的引用占位：方法体内尚未回
      // 填的引用须进表，否则 patch_compiled_refs 找不到索引。
      for (const DexRefFixup& f : m.ref_fixups) {
        switch (f.kind) {
          case DexRefFixup::Kind::Method:
            add_method(f.class_desc, f.name, f.proto);
            break;
          case DexRefFixup::Kind::Field:
            add_field(f.class_desc, f.name, f.proto);
            break;
          case DexRefFixup::Kind::Type: add_type(f.value); break;
          case DexRefFixup::Kind::String: add_string(f.value); break;
        }
      }
    }
    // 隐含引用（模板代码用，见头文件注释）。
    for (const CarrierMethod& m : cls.methods) {
      if (m.name == "<init>") {
        // 合成类 <init> 的父类构造描述符由 attach 记在 ref_fixups
        // 里（带参时非 "()V"）；已从 fixup 收集，跳过默认 "()V"。
        bool has_super_fixup = false;
        for (const DexRefFixup& f : m.ref_fixups)
          if (f.kind == DexRefFixup::Kind::Method && f.name == "<init>")
            has_super_fixup = true;
        if (!has_super_fixup) add_method(super_desc, "<init>", "()V");
      } else if (m.name == "onRequestPermissionsResult") {
        add_method(super_desc, m.name, m.descriptor);
      } else if (m.name == "onActivityResult") {
        add_method(class_descriptor(kActivityResultSuper), m.name, m.descriptor);
      } else if (m.name == "onReceive") {
        add_method(class_descriptor(kIntentClass), "getAction",
                   "()Ljava/lang/String;");
      }
    }
  }
  if (diags.has_errors()) return DexRefTables{};

  // 字符串：按 UTF-16 码元排序。类型描述符本身也是字符串。
  for (const std::string& t : type_set) string_set.insert(t);
  std::vector<std::string> strings(string_set.begin(), string_set.end());
  {
    std::map<std::string, std::vector<uint16_t>> keys;
    for (const std::string& s : strings) {
      std::vector<uint16_t> k;
      if (!utf16_key(s, k)) {
        diags.error("TD-D-106", "字符串非法（UTF-8 解码失败）", SourceRange{});
        return DexRefTables{};
      }
      keys[s] = k;
    }
    std::sort(strings.begin(), strings.end(), [&](const std::string& a,
                                                  const std::string& b) {
      return keys[a] < keys[b];
    });
  }
  tables.strings = strings;

  // 类型：按字符串索引排序。
  std::vector<std::string> types(type_set.begin(), type_set.end());
  std::sort(types.begin(), types.end(), [&](const std::string& a,
                                           const std::string& b) {
    return tables.string_index(a) < tables.string_index(b);
  });
  tables.types = types;

  // proto：先按返回类型、再按参数表字典序（均按类型索引比较）。
  std::vector<DexRefTables::Proto> protos;
  for (const auto& kv : proto_map) protos.push_back(kv.second);
  std::sort(protos.begin(), protos.end(),
            [&](const DexRefTables::Proto& a, const DexRefTables::Proto& b) {
              int ra = tables.type_index(a.return_type);
              int rb = tables.type_index(b.return_type);
              if (ra != rb) return ra < rb;
              size_t n = std::min(a.params.size(), b.params.size());
              for (size_t i = 0; i < n; ++i) {
                int pa = tables.type_index(a.params[i]);
                int pb = tables.type_index(b.params[i]);
                if (pa != pb) return pa < pb;
              }
              return a.params.size() < b.params.size();
            });
  tables.protos = protos;

  // 方法：按（定义类、方法名、proto）排序。
  std::sort(all_methods.begin(), all_methods.end(),
            [&](const DexRefTables::MethodRef& a,
                const DexRefTables::MethodRef& b) {
              int ca = tables.type_index(a.class_desc);
              int cb = tables.type_index(b.class_desc);
              if (ca != cb) return ca < cb;
              int na = tables.string_index(a.name);
              int nb = tables.string_index(b.name);
              if (na != nb) return na < nb;
              return tables.proto_index_for_descriptor(a.proto) <
                     tables.proto_index_for_descriptor(b.proto);
            });
  tables.methods = all_methods;

  // 字段：按（定义类、字段名、类型）排序。
  std::sort(all_fields.begin(), all_fields.end(),
            [&](const DexRefTables::FieldRef& a, const DexRefTables::FieldRef& b) {
              int ca = tables.type_index(a.class_desc);
              int cb = tables.type_index(b.class_desc);
              if (ca != cb) return ca < cb;
              int na = tables.string_index(a.name);
              int nb = tables.string_index(b.name);
              if (na != nb) return na < nb;
              return tables.type_index(a.type) < tables.type_index(b.type);
            });
  tables.fields = all_fields;
  return tables;
}

// ---- 载体类构造 ----

namespace {

// 寄存器布局（设计 §2.2.2/§2.2.3；ins 含 this 在末尾寄存器）：
//   onRequestPermissionsResult / onActivityResult：
//     v0-v1 = mNativeHandle (J)，p0=this=v2，p1=v3，p2=v4，p3=v5；
//     registers=6，ins=4，outs=5。
//   onReceive：
//     v0-v1 = handle (J)，v2 = action，p0=this=v3，p1=v4，p2=v5；
//     registers=6，ins=3，outs=3。
CarrierMethod build_perm_method(const DexRefTables& t,
                                const std::string& activity_desc,
                                const std::string& super_desc,
                                const std::string& native_desc,
                                uint32_t debug_line) {
  CarrierMethod m;
  m.name = "onRequestPermissionsResult";
  m.descriptor = "(I[Ljava/lang/String;[I)V";
  m.access_flags = kAccPublic;
  m.registers_size = 6;
  m.ins_size = 4;
  m.outs_size = 5;
  m.debug_line = debug_line;
  int super_idx = t.method_index(super_desc, m.name, m.descriptor);
  int field_idx = t.field_index(activity_desc, "mNativeHandle", "J");
  int native_idx = t.method_index(native_desc, "nativeOnPermissionResult",
                                  "(JI[Ljava/lang/String;[I)V");
  // invoke-super {v2,v3,v4,v5}；iget-wide v0, v2；invoke-static
  // {v0,v1,v3,v4,v5}；return-void。
  m.code = {invoke_unit0(kOpInvokeSuper, 4, 0),
            static_cast<uint16_t>(super_idx), invoke_unit2(2, 3, 4, 5),
            field22c_unit0(kOpIgetWide, 0, 2),
            static_cast<uint16_t>(field_idx),
            // D-INT-38：F=v4（String[]）、G=v5（int[]），须与描述符
            // "(JI[Ljava/lang/String;[I)V" 的顺序一致；此处曾写反。
            invoke_unit0(kOpInvokeStatic, 5, 5),
            static_cast<uint16_t>(native_idx), invoke_unit2(0, 1, 3, 4),
            kOpReturnVoid};
  return m;
}

CarrierMethod build_activity_result_method(const DexRefTables& t,
                                           const std::string& activity_desc,
                                           uint32_t debug_line) {
  CarrierMethod m;
  m.name = "onActivityResult";
  m.descriptor = "(IILandroid/content/Intent;)V";
  m.access_flags = kAccPublic;
  m.registers_size = 6;
  m.ins_size = 4;
  m.outs_size = 5;
  m.debug_line = debug_line;
  std::string super_desc = class_descriptor(kActivityResultSuper);
  int super_idx = t.method_index(super_desc, m.name, m.descriptor);
  int field_idx = t.field_index(activity_desc, "mNativeHandle", "J");
  int native_idx = t.method_index(activity_desc, "nativeOnActivityResult",
                                  "(JIILandroid/content/Intent;)V");
  m.code = {invoke_unit0(kOpInvokeSuper, 4, 0),
            static_cast<uint16_t>(super_idx), invoke_unit2(2, 3, 4, 5),
            field22c_unit0(kOpIgetWide, 0, 2),
            static_cast<uint16_t>(field_idx),
            // D-INT-38：F=v4（int）、G=v5（Intent），须与描述符
            // "(JIILandroid/content/Intent;)V" 的顺序一致；此处曾写反。
            invoke_unit0(kOpInvokeStatic, 5, 5),
            static_cast<uint16_t>(native_idx), invoke_unit2(0, 1, 3, 4),
            kOpReturnVoid};
  return m;
}

CarrierMethod build_on_receive_method(const DexRefTables& t,
                                      const std::string& receiver_desc,
                                      uint32_t debug_line) {
  CarrierMethod m;
  m.name = "onReceive";
  m.descriptor = "(Landroid/content/Context;Landroid/content/Intent;)V";
  m.access_flags = kAccPublic;
  m.registers_size = 6;
  m.ins_size = 3;
  m.outs_size = 3;
  m.debug_line = debug_line;
  int field_idx = t.field_index(receiver_desc, "mNativeHandle", "J");
  int get_action_idx = t.method_index(class_descriptor(kIntentClass), "getAction",
                                      "()Ljava/lang/String;");
  int native_idx = t.method_index(receiver_desc, "nativeOnBroadcast",
                                  "(JLjava/lang/String;)V");
  // iget-wide v0, v3；invoke-virtual {v5} getAction；
  // move-result-object v2；invoke-static {v0,v1,v2}；return-void。
  // 注意：不调 super（BroadcastReceiver.onReceive 是抽象方法，设计 §2.2.3）。
  m.code = {field22c_unit0(kOpIgetWide, 0, 3),
            static_cast<uint16_t>(field_idx),
            invoke_unit0(kOpInvokeVirtual, 1, 0),
            static_cast<uint16_t>(get_action_idx), 0x0005,
            reg11x(kOpMoveResultObject, 2),
            invoke_unit0(kOpInvokeStatic, 3, 0),
            static_cast<uint16_t>(native_idx), invoke_unit2(0, 1, 2, 0),
            kOpReturnVoid};
  return m;
}

bool needs_activity(const IrModule& ir) {
  for (const IrClass& cls : ir.classes) {
    for (const IrEventInfo& e : cls.events) {
      if (e.name == "申请权限完毕" || e.name == "获得返回数据") return true;
    }
  }
  for (const std::string& b : ir.binding_refs) {
    if (b.find("request_permission") != std::string::npos ||
        b.find("check_permission") != std::string::npos ||
        b.find("should_show_rationale") != std::string::npos) {
      return true;
    }
  }
  // Stage-3 W3: synthetic classes / lifecycle overrides imply the
  // Activity (the app entry and the class-loader host); without it a
  // program using only anon classes / lifecycle overrides would get
  // no DEX at all.
  if (!ir.synthetic_classes.empty()) return true;
  for (const IrFunction& fn : ir.functions)
    if (fn.is_lifecycle_override) return true;
  return false;
}

bool needs_receiver(const IrModule& ir) {
  for (const IrClass& cls : ir.classes) {
    for (const IrEventInfo& e : cls.events) {
      if (e.name == "获得广播") return true;
    }
  }
  for (const std::string& b : ir.binding_refs) {
    if (b.find("register_receiver") != std::string::npos) return true;
  }
  return false;
}

}  // namespace

CarrierSet build_carriers(const IrModule& ir, const std::string& package_name,
                          const BindingTable* bindings, Diagnostics& diags) {
  // 第 3 段 W3：bindings 供 attach_synthetic_classes 作 TD-D-121 类名
  // 冲突核对；第 3 段父类核对（TD-D-111）仍待 W4。
  CarrierSet set;
  bool want_activity = needs_activity(ir);
  bool want_receiver = needs_receiver(ir);
  if (!want_activity && !want_receiver) return set;  // 无载体类 → 无 DEX
  if (package_name.empty()) {
    diags.error("TD-D-101", "DEX 发射输入非法：需要载体类但包名为空",
                SourceRange{});
    return CarrierSet{};
  }

  std::string prefix = binary_to_package_prefix(package_name);
  HandlerLoc perm_loc = find_handler_loc(ir, "申请权限完毕");
  HandlerLoc result_loc = find_handler_loc(ir, "获得返回数据");
  HandlerLoc broadcast_loc = find_handler_loc(ir, "获得广播");

  // 先搭类骨架（方法体稍后填索引——索引须等排表完成）。
  CarrierSet skeleton;
  skeleton.dex_version = 38;
  if (want_activity) {
    CarrierClass cls;
    cls.binary_name = prefix + "/TieDirectActivity";
    cls.super_name = kActivitySuper;
    cls.fields = {{"mNativeHandle", "J", kAccPrivate}};
    cls.methods = {make_init(0),
                   CarrierMethod{}, CarrierMethod{},
                   make_native("nativeOnPermissionResult",
                               "(JI[Ljava/lang/String;[I)V"),
                   make_native("nativeOnActivityResult",
                               "(JIILandroid/content/Intent;)V")};
    cls.methods[1].name = "onRequestPermissionsResult";
    cls.methods[1].descriptor = "(I[Ljava/lang/String;[I)V";
    cls.methods[1].access_flags = kAccPublic;
    cls.methods[1].registers_size = 6;
    cls.methods[1].ins_size = 4;
    cls.methods[1].outs_size = 5;
    cls.methods[1].debug_line =
        perm_loc.found ? perm_loc.line : 1;
    cls.methods[2].name = "onActivityResult";
    cls.methods[2].descriptor = "(IILandroid/content/Intent;)V";
    cls.methods[2].access_flags = kAccPublic;
    cls.methods[2].registers_size = 6;
    cls.methods[2].ins_size = 4;
    cls.methods[2].outs_size = 5;
    cls.methods[2].debug_line =
        result_loc.found ? result_loc.line : 1;
    skeleton.classes.push_back(cls);
  }
  if (want_receiver) {
    CarrierClass cls;
    cls.binary_name = prefix + "/TieDirectReceiver";
    cls.super_name = kReceiverSuper;
    cls.fields = {{"mNativeHandle", "J", kAccPrivate}};
    cls.methods = {make_init(0), CarrierMethod{},
                   make_native("nativeOnBroadcast", "(JLjava/lang/String;)V")};
    cls.methods[1].name = "onReceive";
    cls.methods[1].descriptor =
        "(Landroid/content/Context;Landroid/content/Intent;)V";
    cls.methods[1].access_flags = kAccPublic;
    cls.methods[1].registers_size = 6;
    cls.methods[1].ins_size = 3;
    cls.methods[1].outs_size = 3;
    cls.methods[1].debug_line =
        broadcast_loc.found ? broadcast_loc.line : 1;
    skeleton.classes.push_back(cls);
  }

  // 第 3 段 W3：合成内部类与生命周期覆写进骨架（<init> 体留空，待排
  // 表后由 fill_synthetic_methods 填索引；其余方法在 attach 时已完整）。
  if (!attach_synthetic_classes(ir, skeleton, bindings, diags))
    return CarrierSet{};

  DexRefTables tables = build_ref_tables(skeleton, diags);
  if (diags.has_errors()) return CarrierSet{};
  // 第 3 段 W4：回填编译器产物（功能方法、生命周期覆写、$code 方法）
  // 的引用索引（<init> 体由 fill_synthetic_methods 手写，跳过）。
  if (!patch_carrier_refs(skeleton, tables, diags)) return CarrierSet{};
  auto check_idx = [&diags](int idx, const std::string& what) {
    if (idx < 0) {
      diags.error("TD-D-109", "载体类模板生成失败：找不到引用 " + what,
                  SourceRange{});
    }
  };

  // 填方法体（索引此时已确定）。合成类由 fill_synthetic_methods 填
  // <init>（其余方法在 attach 时已完整），现有循环跳过合成类。
  auto is_synthetic_class = [&ir](const std::string& binary_name) {
    for (const IrSyntheticClass& sc : ir.synthetic_classes)
      if (synthetic_binary_name(sc.qualified_name) == binary_name)
        return true;
    return false;
  };
  if (!fill_synthetic_methods(skeleton, ir, tables, diags))
    return CarrierSet{};
  for (CarrierClass& cls : skeleton.classes) {
    if (is_synthetic_class(cls.binary_name)) continue;
    std::string desc = class_descriptor(cls.binary_name);
    std::string super_desc = class_descriptor(cls.super_name);
    for (CarrierMethod& m : cls.methods) {
      if (m.name == "<init>") {
        int idx = tables.method_index(super_desc, "<init>", "()V");
        check_idx(idx, super_desc + ".<init>()V");
        m = make_init(idx);
      } else if (m.name == "onRequestPermissionsResult") {
        m = build_perm_method(tables, desc, super_desc, desc, m.debug_line);
      } else if (m.name == "onActivityResult") {
        m = build_activity_result_method(tables, desc, m.debug_line);
      } else if (m.name == "onReceive") {
        m = build_on_receive_method(tables, desc, m.debug_line);
      }
    }
  }
  if (diags.has_errors()) return CarrierSet{};
  set = skeleton;
  return set;
}

CarrierSet build_carriers(const IrModule& ir, const ManifestDecl& decl,
                          const BindingTable* bindings, Diagnostics& diags) {
  return build_carriers(ir, decl.package_name, bindings, diags);
}

std::string jni_export_name(const std::string& package_name,
                            const std::string& class_simple_name,
                            const std::string& method_name) {
  std::string out = "Java_";
  auto append_mangled = [&out](const std::string& s) {
    for (char c : s) {
      if (c == '_') out += "_1";
      else if (c == '.' || c == '/') out += '_';
      else out += c;
    }
  };
  append_mangled(package_name);
  out += '_';
  append_mangled(class_simple_name);
  out += '_';
  append_mangled(method_name);
  return out;
}

std::vector<LineMapEntry> carrier_line_map(const IrModule& ir,
                                           const CarrierSet& carriers) {
  std::vector<LineMapEntry> entries;
  auto event_for_method = [](const std::string& method) {
    if (method == "onRequestPermissionsResult") return "申请权限完毕";
    if (method == "onActivityResult") return "获得返回数据";
    if (method == "onReceive") return "获得广播";
    return "";
  };
  for (const CarrierClass& cls : carriers.classes) {
    for (const CarrierMethod& m : cls.methods) {
      if (m.debug_line == 0 || m.code.empty()) continue;  // native 方法跳过
      LineMapEntry e;
      e.dex_name = cls.binary_name + "." + m.name;
      e.dex_line = m.debug_line;
      const char* event = event_for_method(m.name);
      if (m.name == "<init>" || event[0] == '\0') {
        e.source = "template";
        entries.push_back(e);
        continue;
      }
      HandlerLoc loc = find_handler_loc(ir, event);
      if (loc.found) {
        e.file = loc.file;
        e.line = loc.line;
        e.source = "event";
      } else {
        e.source = "template";
      }
      entries.push_back(e);
    }
  }
  return entries;
}

}  // namespace tiedirect
