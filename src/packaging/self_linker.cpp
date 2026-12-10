// Self-linker core, L-2: symbol resolution + relocation resolution.
// See self_linker.h for the contract.
#include "packaging/self_linker.h"

#include <algorithm>
#include <cstring>
#include <set>

#include "packaging/diag_util.h"
#include "packaging/elf_reader.h"

namespace tiedirect {
namespace self_linker {
namespace {

using elf_reader::ObjSection;
using elf_reader::ObjSymbol;
using elf_reader::ParsedObject;

// Section types that are link-time metadata, not output content.
bool IsMetadataSection(const ObjSection& s) {
  switch (s.type) {
    case 0:   // SHT_NULL
    case 2:   // SHT_SYMTAB
    case 3:   // SHT_STRTAB
    case 4:   // SHT_RELA
    case 17:  // SHT_GROUP
    case 18:  // SHT_SYMTAB_SHNDX
      return true;
    default:
      return false;
  }
}

bool IsAlloc(const ObjSection& s) { return (s.flags & 0x2) != 0; }  // SHF_ALLOC
bool IsWrite(const ObjSection& s) { return (s.flags & 0x1) != 0; }  // SHF_WRITE
bool IsExec(const ObjSection& s) { return (s.flags & 0x4) != 0; }  // SHF_EXECINSTR
bool IsNobits(const ObjSection& s) { return s.type == 8; }          // SHT_NOBITS

bool StartsWith(const std::string& s, const std::string& prefix) {
  return s.size() >= prefix.size() &&
         s.compare(0, prefix.size(), prefix) == 0;
}

bool IsSupportedReloc(uint32_t type) {  switch (type) {
    case kRelocAbs64:
    case kRelocPrel64:
    case kRelocPrel32:
    case kRelocAdrPrelPgHi21:
    case kRelocAddAbsLo12Nc:
    case kRelocJump26:
    case kRelocCall26:
    // L-5 (S4-L-3 扩展)：ADRP 配对下半段，NDK td_runtime.o 用。
    // TLSDESC 族（562–569）有意不在此列，仍报 PKG-436。
    case kRelocLdst8AbsLo12Nc:
    case kRelocLdst32AbsLo12Nc:
    case kRelocLdst64AbsLo12Nc:
    case kRelocLdst128AbsLo12Nc:
    case kRelocAdrGotPage:
    case kRelocLd64GotLo12Nc:
      return true;
    default:
      return false;
  }
}

std::string StripCodePrefix(const std::string& err) {
  const std::string prefix = "PKG-431: ";
  if (err.rfind(prefix, 0) == 0) return err.substr(prefix.size());
  return err;
}

void ReportParseError(Diagnostics* diags, const std::string& err) {
  packaging_detail::ReportError(*diags, "PKG-431", StripCodePrefix(err));
}

// One `ar` member header (60 bytes): name[16] mtime[12] uid[6] gid[6]
// mode[8] size[10] magic[2] ("\x60\n").
bool ParseArHeader(const uint8_t* p, std::string* name, uint64_t* size) {
  if (p[58] != 0x60 || p[59] != 0x0A) return false;
  std::string raw(reinterpret_cast<const char*>(p), 16);
  size_t end = raw.find_last_not_of(" ");
  *name = end == std::string::npos ? "" : raw.substr(0, end + 1);
  std::string size_raw(reinterpret_cast<const char*>(p + 48), 10);
  try {
    *size = std::stoull(size_raw);
  } catch (...) {
    return false;
  }
  return true;
}

uint64_t ReadDecimal(const std::string& s, bool* ok) {
  *ok = false;
  if (s.empty()) return 0;
  uint64_t v = 0;
  for (char c : s) {
    if (c < '0' || c > '9') return 0;
    v = v * 10 + static_cast<uint64_t>(c - '0');
  }
  *ok = true;
  return v;
}

struct Definition {
  enum class Kind { Section, Absolute, Common };
  Kind kind = Kind::Section;
  size_t obj = 0;        // Section: input object index
  uint16_t sec_idx = 0;  // Section: section index inside that object
  uint64_t value = 0;    // Section: st_value; Absolute: the constant;
                         // Common: alignment
  uint64_t size = 0;
  uint8_t type = 0;  // STT_FUNC / STT_OBJECT / STT_NOTYPE
  uint8_t bind = 0;  // 1 GLOBAL (or GNU_UNIQUE) / 2 WEAK
  uint8_t visibility = 0;  // STV_* (st_other & 0x3): 0 DEFAULT / 1 INTERNAL /
                           // 2 HIDDEN / 3 PROTECTED; L-8: read from the
                           // defining symbol, never assumed DEFAULT.
};

}  // namespace

bool ParseArchive(const std::vector<uint8_t>& bytes,
                  std::vector<ArchiveMember>* members, std::string* error) {
  auto fail = [&](const std::string& detail) {
    if (error != nullptr) *error = "PKG-431: " + detail;
    return false;
  };
  if (bytes.size() < 8 ||
      std::memcmp(bytes.data(), "!<arch>\n", 8) != 0)
    return fail("input is not an ar archive");
  members->clear();
  size_t off = 8;
  std::string long_names;  // the `//` member's content, for `/N` names
  while (off < bytes.size()) {
    if (off + 60 > bytes.size())
      return fail("truncated ar member header");
    std::string name;
    uint64_t size = 0;
    if (!ParseArHeader(bytes.data() + off, &name, &size))
      return fail("malformed ar member header");
    off += 60;
    if (size > bytes.size() - off)
      return fail("truncated ar member: " + name);
    if (name == "//") {
      long_names.assign(
          reinterpret_cast<const char*>(bytes.data() + off),
          static_cast<size_t>(size));
    } else if (name.size() > 1 && name[0] == '/' &&
               name[1] >= '0' && name[1] <= '9') {
      // GNU long name: `/<offset>` into the `//` table.
      bool ok = false;
      uint64_t at = ReadDecimal(name.substr(1), &ok);
      if (!ok || at >= long_names.size())
        return fail("bad ar long-name offset in member " + name);
      size_t eol = long_names.find('\n', static_cast<size_t>(at));
      std::string real = long_names.substr(
          static_cast<size_t>(at),
          eol == std::string::npos
              ? std::string::npos
              : eol - static_cast<size_t>(at));
      if (!real.empty() && real.back() == '/') real.pop_back();
      ArchiveMember m;
      m.name = real;
      m.bytes.assign(bytes.begin() + static_cast<long>(off),
                     bytes.begin() + static_cast<long>(off + size));
      members->push_back(std::move(m));
    } else if (name.size() > 1 && name[0] == '#' && name[1] == '1') {
      return fail("BSD-style ar long names (#1/) are unsupported");
    } else {
      // GNU short name: trailing `/` stripped; `/` and `//` kept as-is
      // (the caller skips the symbol/string tables).
      if (name != "/" && name != "//" && !name.empty() &&
          name.back() == '/')
        name.pop_back();
      ArchiveMember m;
      m.name = name;
      m.bytes.assign(bytes.begin() + static_cast<long>(off),
                     bytes.begin() + static_cast<long>(off + size));
      members->push_back(std::move(m));
    }
    off += static_cast<size_t>(size);
    if (off % 2 == 1) ++off;  // members are 2-byte aligned
  }
  return true;
}

bool LinkObjects(const LinkInput& in, LinkResult* out, Diagnostics* diags) {
  if (out == nullptr || diags == nullptr) return false;
  *out = LinkResult();

  // ---- 1. Parse the regular inputs. ----
  std::vector<ParsedObject> objects;
  for (const std::vector<uint8_t>& bytes : in.objects) {
    ParsedObject obj;
    std::string err;
    if (!elf_reader::ParseObject(bytes, &obj, &err)) {
      ReportParseError(diags, err);
      return false;
    }
    objects.push_back(std::move(obj));
  }

  // ---- 2. Parse archive members; pull on demand to a fixpoint. ----
  struct ArchiveParsed {
    std::vector<ParsedObject> members;  // parallel to `names`
    std::vector<std::string> names;
    std::vector<bool> pulled;
  };
  std::vector<ArchiveParsed> archives;
  for (const std::vector<uint8_t>& bytes : in.archives) {
    std::vector<ArchiveMember> members;
    std::string err;
    if (!ParseArchive(bytes, &members, &err)) {
      ReportParseError(diags, err);
      return false;
    }
    ArchiveParsed ap;
    for (const ArchiveMember& m : members) {
      if (m.name == "/" || m.name == "//") continue;  // ar tables
      ParsedObject obj;
      if (!elf_reader::ParseObject(m.bytes, &obj, &err)) {
        ReportParseError(diags, err);
        return false;
      }
      ap.members.push_back(std::move(obj));
      ap.names.push_back(m.name);
      ap.pulled.push_back(false);
    }
    archives.push_back(std::move(ap));
  }
  auto defined_names = [&](const ParsedObject& obj) {
    std::set<std::string> names;
    for (const ObjSymbol& s : obj.symbols) {
      if (s.bind == 0 || s.name.empty()) continue;  // LOCAL / empty
      if (s.shndx != 0) names.insert(s.name);       // defined (incl. COMMON)
    }
    return names;
  };
  auto strong_undef_names = [&](const ParsedObject& obj) {
    std::set<std::string> names;
    for (const ObjSymbol& s : obj.symbols) {
      if (s.bind == 2 || s.name.empty()) continue;  // WEAK / empty
      if (s.bind != 0 && s.shndx == 0) names.insert(s.name);
    }
    return names;
  };
  std::set<std::string> undef_strong;
  std::set<std::string> defined_all;
  for (const ParsedObject& obj : objects) {
    for (const std::string& n : strong_undef_names(obj))
      undef_strong.insert(n);
    for (const std::string& n : defined_names(obj)) defined_all.insert(n);
  }
  for (const std::string& n : defined_all) undef_strong.erase(n);
  bool progress = true;
  while (progress) {
    progress = false;
    for (ArchiveParsed& ap : archives) {
      for (size_t i = 0; i < ap.members.size(); ++i) {
        if (ap.pulled[i]) continue;
        bool needed = false;
        for (const std::string& n : defined_names(ap.members[i])) {
          if (undef_strong.count(n) != 0) {
            needed = true;
            break;
          }
        }
        if (!needed) continue;
        ap.pulled[i] = true;
        progress = true;
        out->pulled_archive_members.push_back(ap.names[i]);
        for (const std::string& n : defined_names(ap.members[i])) {
          defined_all.insert(n);
          undef_strong.erase(n);
        }
        for (const std::string& n : strong_undef_names(ap.members[i])) {
          if (defined_all.count(n) == 0) undef_strong.insert(n);
        }
        objects.push_back(ap.members[i]);
      }
    }
  }

  // ---- 3. Definition table (design §5.1). ----
  std::map<std::string, Definition> defs;
  for (size_t oi = 0; oi < objects.size(); ++oi) {
    const ParsedObject& obj = objects[oi];
    for (const ObjSymbol& s : obj.symbols) {
      if (s.bind == 0 || s.name.empty()) continue;  // LOCAL / empty
      if (s.shndx == 0) continue;                   // undefined
      Definition d;
      d.type = s.type;
      d.bind = s.bind;
      d.visibility = static_cast<uint8_t>(s.other & 0x3);
      d.size = s.size;
      if (s.shndx == 0xfff1) {  // SHN_ABS
        d.kind = Definition::Kind::Absolute;
        d.value = s.value;
      } else if (s.shndx == 0xfff2) {  // SHN_COMMON
        d.kind = Definition::Kind::Common;
        d.value = s.value;  // alignment
      } else {
        d.kind = Definition::Kind::Section;
        d.obj = oi;
        d.sec_idx = s.shndx;
        d.value = s.value;
      }
      auto it = defs.find(s.name);
      if (it == defs.end()) {
        defs[s.name] = d;
        continue;
      }
      Definition& old = it->second;
      bool old_strong = old.bind != 2;
      bool new_strong = d.bind != 2;
      if (old.kind == Definition::Kind::Common &&
          d.kind != Definition::Kind::Common) {
        old = d;  // a real definition beats a tentative one
      } else if (d.kind == Definition::Kind::Common &&
                 old.kind != Definition::Kind::Common) {
        // keep the real definition; COMMON loses
      } else if (old.kind == Definition::Kind::Common &&
                 d.kind == Definition::Kind::Common) {
        old.size = std::max(old.size, d.size);
        old.value = std::max(old.value, d.value);  // max alignment
      } else if (old_strong && new_strong) {
        packaging_detail::ReportError(
            *diags, kErrDuplicateSymbol,
            "duplicate global symbol '" + s.name +
                "' across input objects");
        return false;
      } else if (!old_strong && new_strong) {
        old = d;  // strong beats weak
      }
      // weak + weak: keep the first; strong + weak: keep the strong.
    }
  }

  // ---- 4. Merged sections (link order). ----
  // (object, section) -> merged index, for target lookup.
  std::map<std::pair<size_t, uint16_t>, size_t> merged_index;
  auto group_of = [&](const ObjSection& s) {
    if (!IsAlloc(s)) return 3;  // non-alloc last
    if (IsExec(s)) return 1;
    if (IsWrite(s)) return 2;
    return 0;
  };
  for (int group = 0; group < 4; ++group) {
    for (size_t oi = 0; oi < objects.size(); ++oi) {
      const ParsedObject& obj = objects[oi];
      // NOBITS last inside the writable group (they carry no file bytes);
      // other groups take a single pass.
      for (int nobits_pass = 0; nobits_pass < (group == 2 ? 2 : 1);
           ++nobits_pass) {
        for (const ObjSection& s : obj.sections) {
          if (s.index == 0 || IsMetadataSection(s)) continue;
          if (s.name == ".note.GNU-stack") continue;
          if (group_of(s) != group) continue;
          if (group == 2 && (IsNobits(s) ? 1 : 0) != nobits_pass) continue;
          MergedSection m;
          m.input_index = oi;
          m.section_index = s.index;
          m.name = s.name;
          m.type = s.type;
          m.flags = s.flags;
          m.align = s.align;
          m.size = s.size;
          if (!IsNobits(s)) {
            uint64_t sz = 0;
            const uint8_t* data = obj.SectionData(s, &sz);
            if (data != nullptr)
              m.bytes.assign(data, data + sz);
          }
          merged_index[{oi, s.index}] = out->sections.size();
          out->sections.push_back(std::move(m));
        }
      }
    }
  }

  // COMMON symbols share one synthetic NOBITS section (`.bss.common`).
  std::map<std::string, std::pair<size_t, uint64_t>> common_slots;
  {
    uint64_t offset = 0;
    uint64_t max_align = 1;
    for (const auto& kv : defs) {
      if (kv.second.kind != Definition::Kind::Common) continue;
      const Definition& d = kv.second;
      uint64_t align = d.value == 0 ? 1 : d.value;
      max_align = std::max(max_align, align);
      offset = (offset + align - 1) / align * align;
      common_slots[kv.first] = {0, offset};  // section index fixed below
      offset += d.size;
    }
    if (!common_slots.empty()) {
      MergedSection m;
      m.name = ".bss.common";
      m.type = 8;  // SHT_NOBITS
      m.flags = 0x3;  // SHF_WRITE | SHF_ALLOC
      m.align = max_align;
      m.size = offset;
      m.synthetic = true;
      size_t idx = out->sections.size();
      out->sections.push_back(std::move(m));
      for (auto& kv : common_slots) kv.second.first = idx;
    }
  }

  // ---- 4b. LOCAL defined functions for .symtab (D-INT-126). ----
  // Only STT_FUNC, defined in a kept (non-metadata) section; OBJECT /
  // NOTYPE / FILE locals stay unwritten (see DEVIATIONS D-INT-126).
  // Collected after the merge so each local records its merged
  // section index; GC remaps/drops them with their section (gc.cpp §5).
  for (size_t oi = 0; oi < objects.size(); ++oi) {
    const ParsedObject& obj = objects[oi];
    for (const ObjSymbol& s : obj.symbols) {
      if (s.bind != 0 || s.type != 2) continue;  // LOCAL FUNC only
      if (s.name.empty() || s.shndx == 0) continue;  // undefined
      if (s.shndx == 0xfff1 || s.shndx == 0xfff2) continue;  // ABS/COMMON
      auto it = merged_index.find({oi, s.shndx});
      if (it == merged_index.end()) continue;  // section skipped
      LocalFuncSymbol lf;
      lf.name = s.name;
      lf.type = s.type;
      lf.visibility = static_cast<uint8_t>(s.other & 0x3);
      lf.size = s.size;
      lf.section = it->second;
      lf.offset = s.value;
      out->local_funcs.push_back(std::move(lf));
    }
  }

  // Resolved symbol table (every global name seen).
  for (const auto& kv : defs) {
    const Definition& d = kv.second;
    ResolvedSymbol r;
    r.name = kv.first;
    r.type = d.type;
    r.bind = d.bind;
    r.visibility = d.visibility;
    r.size = d.size;
    if (d.kind == Definition::Kind::Section) {
      auto it = merged_index.find({d.obj, d.sec_idx});
      if (it == merged_index.end()) continue;  // defined in a skipped section
      r.kind = ResolvedSymbol::Kind::Defined;
      r.section = it->second;
      r.offset = d.value;
    } else if (d.kind == Definition::Kind::Absolute) {
      r.kind = ResolvedSymbol::Kind::Absolute;
      r.value = d.value;
    } else {  // Common
      auto it = common_slots.find(kv.first);
      if (it == common_slots.end()) continue;
      r.kind = ResolvedSymbol::Kind::Defined;
      r.section = it->second.first;
      r.offset = it->second.second;
    }
    out->symbols[kv.first] = r;
  }

  // ---- 5. Relocation resolution -> pending list + imports. ----
  std::set<std::string> import_fn_set, import_obj_set;
  std::vector<std::string> import_fn_order, import_obj_order;
  auto note_import_fn = [&](const std::string& name) {
    if (import_fn_set.insert(name).second) import_fn_order.push_back(name);
  };
  auto note_import_obj = [&](const std::string& name) {
    if (import_obj_set.insert(name).second) import_obj_order.push_back(name);
  };
  // Provider lookup for an undefined strong/weak symbol: prebuilt `.so`
  // exports first, then the system list. Returns "" when unprovided.
  auto find_provider = [&](const std::string& name) {
    for (const PrebuiltSharedLib& lib : in.prebuilt_sos) {
      for (const std::string& e : lib.exports)
        if (e == name) return lib.needed_name;
    }
    const std::string* lib = in.sys_syms.Lookup(name);
    return lib == nullptr ? std::string() : *lib;
  };
  // The merged index of a section, or SIZE_MAX when it was skipped.
  auto merged_of = [&](size_t oi, uint16_t si) {
    auto it = merged_index.find({oi, si});
    return it == merged_index.end() ? SIZE_MAX : it->second;
  };

  for (size_t oi = 0; oi < objects.size(); ++oi) {
    const ParsedObject& obj = objects[oi];
    // L-8: ADRP+LDST pairing. An ADRP (275) against a preemptible named
    // symbol is only routable when its lower half is an ADD (277, the
    // GOT route of design §4.3); when the lower half is an LDST*
    // against the same symbol the pair cannot be linked at all
    // (PKG-437, like GNU ld / lld). A pair lives in one section, so
    // key by (target section, symbol index).
    std::set<std::pair<uint16_t, uint32_t>> ldst_pairs;
    for (const auto& kv : obj.relas) {
      for (const elf_reader::ObjReloc& rel : kv.second) {
        if (rel.type == kRelocLdst8AbsLo12Nc ||
            rel.type == kRelocLdst32AbsLo12Nc ||
            rel.type == kRelocLdst64AbsLo12Nc ||
            rel.type == kRelocLdst128AbsLo12Nc)
          ldst_pairs.insert(
              {static_cast<uint16_t>(kv.first), rel.sym});
      }
    }
    for (const auto& kv : obj.relas) {
      uint16_t target_sec = static_cast<uint16_t>(kv.first);
      size_t patch_section = merged_of(oi, target_sec);
      if (patch_section == SIZE_MAX) continue;  // rela for a skipped section
      const ObjSection& patch_sec = obj.sections[target_sec];
      bool patch_alloc = IsAlloc(patch_sec);
      for (const elf_reader::ObjReloc& rel : kv.second) {
        if (!IsSupportedReloc(rel.type)) {
          std::string sym_name;
          if (rel.sym < obj.symbols.size())
            sym_name = obj.symbols[rel.sym].name;
          packaging_detail::ReportError(
              *diags, kErrUnsupportedReloc,
              "unsupported relocation type " + std::to_string(rel.type) +
                  " for '" + sym_name + "'");
          return false;
        }
        if (rel.sym >= obj.symbols.size()) continue;  // parser guarantees
        const ObjSymbol& sym = obj.symbols[rel.sym];
        PendingReloc p;
        p.section = patch_section;
        p.offset = rel.offset;
        p.type = rel.type;
        p.addend = rel.addend;

        // Resolve the reloc's symbol to a target.
        enum class Target { Defined, Absolute, Import, WeakImport, Zero };
        Target target = Target::Defined;
        size_t tgt_section = 0;
        uint64_t tgt_offset = 0;
        uint64_t abs_value = 0;
        std::string tgt_name;
        bool tgt_is_function = false;
        if (sym.type == 3) {  // STT_SECTION: the section itself
          if (sym.shndx >= obj.sections.size()) {
            packaging_detail::ReportError(*diags, kErrBadReloc,
                                          "section symbol out of range");
            return false;
          }
          tgt_section = merged_of(oi, sym.shndx);
          if (tgt_section == SIZE_MAX) {
            // Reloc against a skipped section: nothing to patch.
            continue;
          }
          tgt_offset = static_cast<uint64_t>(sym.value) +
                       static_cast<uint64_t>(rel.addend);
          tgt_name = "";
        } else if (sym.bind == 0) {  // LOCAL: defined in this object
          if (sym.shndx == 0) {
            packaging_detail::ReportError(
                *diags, kErrBadReloc,
                "relocation references an undefined local symbol");
            return false;
          }
          if (sym.shndx == 0xfff1) {  // SHN_ABS
            target = Target::Absolute;
            abs_value = sym.value + static_cast<uint64_t>(rel.addend);
          } else {
            tgt_section = merged_of(oi, sym.shndx);
            if (tgt_section == SIZE_MAX) continue;
            tgt_offset = sym.value + static_cast<uint64_t>(rel.addend);
          }
          tgt_name = "";
        } else {  // GLOBAL / WEAK / GNU_UNIQUE: by name
          tgt_name = sym.name;
          auto dit = defs.find(sym.name);
          if (dit != defs.end()) {
            const Definition& d = dit->second;
            if (d.kind == Definition::Kind::Section) {
              tgt_section = merged_of(d.obj, d.sec_idx);
              if (tgt_section == SIZE_MAX) continue;
              tgt_offset = d.value + static_cast<uint64_t>(rel.addend);
              tgt_is_function = d.type == 2;  // STT_FUNC
            } else if (d.kind == Definition::Kind::Absolute) {
              target = Target::Absolute;
              abs_value = d.value + static_cast<uint64_t>(rel.addend);
            } else {  // Common: the synthetic section
              auto cit = common_slots.find(sym.name);
              if (cit == common_slots.end()) continue;
              tgt_section = cit->second.first;
              tgt_offset = cit->second.second +
                           static_cast<uint64_t>(rel.addend);
            }
          } else {
            target = sym.bind == 2 ? Target::WeakImport : Target::Import;
          }
        }

        // Per-type handling.
        bool is_call = p.type == kRelocCall26 || p.type == kRelocJump26;
        bool is_adrp = p.type == kRelocAdrPrelPgHi21 ||
                       p.type == kRelocAddAbsLo12Nc;
        bool is_abs64 = p.type == kRelocAbs64;
        bool is_prel = p.type == kRelocPrel64 || p.type == kRelocPrel32;
        // L-5: GOT pair (311/312) and ADRP-pair load/store lower halves
        // (278/285/286/299). 311/312 always resolve through a GOT slot;
        // LDST patches the target address directly (see below).
        bool is_adr_got = p.type == kRelocAdrGotPage ||
                          p.type == kRelocLd64GotLo12Nc;
        bool is_ldst = p.type == kRelocLdst8AbsLo12Nc ||
                       p.type == kRelocLdst32AbsLo12Nc ||
                       p.type == kRelocLdst64AbsLo12Nc ||
                       p.type == kRelocLdst128AbsLo12Nc;
        if (target == Target::Import || target == Target::WeakImport) {
          std::string library;
          if (target == Target::Import) {
            library = find_provider(tgt_name);
            if (library.empty()) {
              packaging_detail::ReportError(
                  *diags, kErrUndefinedSymbol,
                  "undefined reference to '" + tgt_name + "'");
              return false;
            }
          }
          // Weak imports keep library "" (no provider needed; resolves
          // to 0 at load when unprovided).
          if (!patch_alloc &&
              (is_abs64 || is_adrp || is_prel || is_adr_got || is_ldst)) {
            p.address_kind = PendingReloc::AddressKind::Zero;
            p.symbol_name = tgt_name;
          } else if (is_call) {
            p.address_kind = PendingReloc::AddressKind::Plt;
            p.symbol_name = tgt_name;
            note_import_fn(tgt_name);
          } else if (is_adrp || is_adr_got) {
            p.address_kind = PendingReloc::AddressKind::Got;
            p.symbol_name = tgt_name;
            note_import_obj(tgt_name);
          } else if (is_abs64) {
            p.address_kind = PendingReloc::AddressKind::Zero;
            p.dynamic_kind = PendingReloc::DynamicKind::GlobDat;
            p.symbol_name = tgt_name;
            note_import_obj(tgt_name);
          } else if (is_ldst) {
            // A load/store against an import cannot patch directly: the
            // storage lives in another .so, and the compiler reaches it
            // through the GOT pair (311/312). Fail closed, do not
            // silently write a wrong immediate.
            packaging_detail::ReportError(
                *diags, kErrBadReloc,
                "load/store relocation against imported symbol '" +
                    tgt_name + "' can not be used when making a shared "
                               "object");
            return false;
          } else if (is_prel) {
            if (!patch_alloc) {
              p.address_kind = PendingReloc::AddressKind::Zero;
              p.symbol_name = tgt_name;
            } else {
              packaging_detail::ReportError(
                  *diags, kErrBadReloc,
                  std::string("relocation ") +
                      (p.type == kRelocPrel64 ? "R_AARCH64_PREL64"
                                              : "R_AARCH64_PREL32") +
                      " against symbol '" + tgt_name +
                      "' can not be used when making a shared object");
              return false;
            }
          }
          ResolvedSymbol r;
          r.name = tgt_name;
          r.kind = ResolvedSymbol::Kind::DynamicImport;
          r.type = 0;
          // Imports are preemptible by nature (defined elsewhere);
          // the bind records weak vs strong for the .dynsym entry.
          r.bind = target == Target::WeakImport ? 2 : 1;
          r.library = library;
          // A strong provider, once recorded, is not overwritten by a
          // later weak reference to the same name (L-3 marks weak imports
          // by the empty library; a name any strong reference needs must
          // keep its provider).
          auto existing = out->symbols.find(tgt_name);
          if (existing == out->symbols.end() ||
              existing->second.library.empty())
            out->symbols[tgt_name] = r;
        } else if (target == Target::Absolute) {
          p.address_kind = PendingReloc::AddressKind::Absolute;
          p.absolute_value = abs_value;
          p.symbol_name = tgt_name;
        } else {  // Defined (section or named)
          if (is_call) {
            // The target must be code: a FUNC/NOTYPE named symbol, or a
            // section symbol of an exec section.
            const MergedSection& tsec = out->sections[tgt_section];
            bool named_object = !tgt_name.empty() && !tgt_is_function &&
                                [&] {
                                  auto dit = defs.find(tgt_name);
                                  return dit != defs.end() &&
                                         dit->second.type == 1;  // OBJECT
                                }();
            if (named_object || (tsec.flags & 0x4) == 0) {
              packaging_detail::ReportError(
                  *diags, kErrBadReloc,
                  std::string(p.type == kRelocCall26
                                  ? "CALL26"
                                  : "JUMP26") +
                      " relocation references a non-function symbol '" +
                      tgt_name + "'");
              return false;
            }
            p.address_kind = PendingReloc::AddressKind::Defined;
            p.target_section = tgt_section;
            p.target_offset = tgt_offset;
            p.symbol_name = tgt_name;
          } else if (is_adrp) {
            if (!tgt_name.empty()) {
              auto dit = defs.find(tgt_name);
              bool non_preempt =
                  dit != defs.end() &&
                  !IsPreemptible(dit->second.bind, dit->second.visibility);
              if (non_preempt) {
                // L-8: a non-preemptible (HIDDEN/INTERNAL/PROTECTED)
                // named target resolves directly — both halves of the
                // pair (275 + 277/278/285/286/299) must agree on the
                // final address, so routing the ADRP through a GOT
                // slot while the LDST patches the symbol address
                // directly would compute a garbage address (the
                // __init_cpu_features failure: GOT-slot page +
                // symbol lo12).
                p.address_kind = PendingReloc::AddressKind::Defined;
                p.target_section = tgt_section;
                p.target_offset = tgt_offset;
                p.symbol_name = tgt_name;
              } else if (p.type == kRelocAdrPrelPgHi21 &&
                         ldst_pairs.count({target_sec, rel.sym}) != 0) {
                // ADRP whose paired lower half is an LDST against a
                // preemptible symbol: un-linkable (the load would read
                // the GOT slot's address, not the symbol's). GNU ld
                // and lld both reject this; fail closed (PKG-437)
                // instead of emitting a wrong address.
                packaging_detail::ReportError(
                    *diags, kErrBadReloc,
                    "ADRP+LDST relocation against preemptible symbol '" +
                        tgt_name +
                        "' can not be used when making a shared object");
                return false;
              } else {
                // Named defined global: through a GOT slot
                // (design §4.3). Unchanged for preemptible targets;
                // the 277-vs-DEFAULT shape stays on this route.
                p.address_kind = PendingReloc::AddressKind::Got;
                p.target_section = tgt_section;
                p.target_offset = tgt_offset;
                p.symbol_name = tgt_name;
              }
            } else {
              p.address_kind = PendingReloc::AddressKind::Defined;
              p.target_section = tgt_section;
              p.target_offset = tgt_offset;
            }
          } else if (is_adr_got) {
            // L-5: the GOT pair always resolves through a GOT slot —
            // the paired LD64 reads the slot, so patching the page
            // delta to the symbol itself would corrupt the load.
            // The GOT map is keyed by name, so a section-symbol target
            // has no slot to use: fail closed (the NDK input only ever
            // uses named targets here, App. C.6).
            if (tgt_name.empty()) {
              packaging_detail::ReportError(
                  *diags, kErrBadReloc,
                  "GOT relocation against a section symbol can not be "
                  "used when making a shared object");
              return false;
            }
            p.address_kind = PendingReloc::AddressKind::Got;
            p.target_section = tgt_section;
            p.target_offset = tgt_offset;
            p.symbol_name = tgt_name;
          } else if (is_abs64) {
            if (!patch_alloc) {
              // Debug sections resolve statically (no dynamic reloc).
              p.address_kind = PendingReloc::AddressKind::Defined;
              p.target_section = tgt_section;
              p.target_offset = tgt_offset;
              p.symbol_name = tgt_name;
            } else if (!tgt_name.empty()) {
              // L-3 correction (lld ground truth, §2.2 E-11): entries in
              // .init_array/.fini_array are filled by R_AARCH64_RELATIVE,
              // even when the target is a named defined global; the
              // symbolic ABS64 form is only for .data.rel.ro tables.
              const std::string& patch_name =
                  out->sections[patch_section].name;
              bool is_init_fini =
                  patch_name == ".init_array" ||
                  patch_name == ".fini_array" ||
                  StartsWith(patch_name, ".init_array.") ||
                  StartsWith(patch_name, ".fini_array.");
              p.address_kind = PendingReloc::AddressKind::Zero;
              auto dit = defs.find(tgt_name);
              bool non_preempt =
                  dit != defs.end() &&
                  !IsPreemptible(dit->second.bind, dit->second.visibility);
              if (non_preempt) {
                // L-8: a non-preemptible definition has no .dynsym
                // entry, so no symbolic ABS64 can name it — same
                // R_AARCH64_RELATIVE form as a section-symbol target
                // (this is the .init_array -> __init_cpu_features
                // slot: it must resolve to the local address, not to
                // a dynamic symbol index that no longer exists).
                p.dynamic_kind = PendingReloc::DynamicKind::Relative;
                p.target_section = tgt_section;
                p.target_offset = tgt_offset;
              } else if (is_init_fini) {
                p.dynamic_kind = PendingReloc::DynamicKind::Relative;
                p.target_section = tgt_section;
                p.target_offset = tgt_offset;
              } else {
                p.dynamic_kind = PendingReloc::DynamicKind::Abs64;
              }
              p.symbol_name = tgt_name;
            } else {
              p.address_kind = PendingReloc::AddressKind::Zero;
              p.dynamic_kind = PendingReloc::DynamicKind::Relative;
              p.target_section = tgt_section;
              p.target_offset = tgt_offset;
            }
          } else if (is_prel || is_ldst) {
            // L-5: LDST*_ABS_LO12_NC patches the target address
            // directly (section or named defined target — the storage
            // lives in this .so; the import case is PKG-437 above).
            // L-8: but only for a non-preemptible named target. An
            // LDST against a PREEMPTIBLE defined global cannot patch
            // directly: the definition may be interposed at load time,
            // so the compiler must reach it through the GOT pair
            // (311/312) — a bare LDST has no such indirection, and
            // GNU ld / lld reject it. Fail closed (PKG-437).
            if (is_ldst && !tgt_name.empty()) {
              auto dit = defs.find(tgt_name);
              if (dit != defs.end() &&
                  IsPreemptible(dit->second.bind, dit->second.visibility)) {
                packaging_detail::ReportError(
                    *diags, kErrBadReloc,
                    "load/store relocation against preemptible symbol '" +
                        tgt_name +
                        "' can not be used when making a shared object");
                return false;
              }
            }
            p.address_kind = PendingReloc::AddressKind::Defined;
            p.target_section = tgt_section;
            p.target_offset = tgt_offset;
            p.symbol_name = tgt_name;
          }
        }
        out->pending.push_back(std::move(p));
      }
    }
  }

  out->import_functions = import_fn_order;
  out->import_objects = import_obj_order;

  // Dynamic-import symbols get their final type from usage (a name both
  // called and address-taken is a function — Aster ELF-P2-2).
  for (const std::string& name : import_fn_order) {
    auto it = out->symbols.find(name);
    if (it != out->symbols.end()) it->second.type = 2;  // STT_FUNC
  }
  for (const std::string& name : import_obj_order) {
    auto it = out->symbols.find(name);
    if (it != out->symbols.end() && it->second.type == 0)
      it->second.type = 1;  // STT_OBJECT
  }

  // DT_NEEDED, in canonical order (liblog, libandroid, libdl, libc —
  // the order lld emits), then prebuilt `.so` names in first use.
  static const char* kCanonicalNeeded[] = {"liblog.so", "libandroid.so",
                                           "libdl.so", "libc.so"};
  std::set<std::string> needed_libs;
  for (const auto& kv : out->symbols) {
    if (kv.second.kind == ResolvedSymbol::Kind::DynamicImport &&
        !kv.second.library.empty())
      needed_libs.insert(kv.second.library);
  }
  for (const char* lib : kCanonicalNeeded) {
    if (needed_libs.count(lib) != 0) out->needed.push_back(lib);
  }
  // Any other provider (prebuilt `.so` names) in first-reference order.
  for (const std::string& name : import_fn_order) {
    auto it = out->symbols.find(name);
    if (it != out->symbols.end() && !it->second.library.empty() &&
        needed_libs.count(it->second.library) != 0 &&
        std::find(out->needed.begin(), out->needed.end(),
                  it->second.library) == out->needed.end())
      out->needed.push_back(it->second.library);
  }
  for (const std::string& name : import_obj_order) {
    auto it = out->symbols.find(name);
    if (it != out->symbols.end() && !it->second.library.empty() &&
        needed_libs.count(it->second.library) != 0 &&
        std::find(out->needed.begin(), out->needed.end(),
                  it->second.library) == out->needed.end())
      out->needed.push_back(it->second.library);
  }
  return true;
}

}  // namespace self_linker
}  // namespace tiedirect
