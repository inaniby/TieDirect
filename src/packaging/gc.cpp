// Self-linker core, L-4: section GC (mark/sweep, design §6).
// See gc.h for the contract.
#include "packaging/gc.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>

#include "packaging/diag_util.h"

namespace tiedirect {
namespace self_linker {
namespace {

uint32_t Rd32(const uint8_t* p) {
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(p[i]) << (i * 8);
  return v;
}
uint64_t Rd64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(p[i]) << (i * 8);
  return v;
}
void Put32(std::vector<uint8_t>* b, size_t off, uint32_t v) {
  for (int i = 0; i < 4; ++i) (*b)[off + i] = static_cast<uint8_t>(v >> (i * 8));
}

bool IsInitFiniName(const std::string& name) {
  return name == ".init_array" || name == ".fini_array" ||
         (name.size() > 12 && name.compare(0, 12, ".init_array.") == 0) ||
         (name.size() > 12 && name.compare(0, 12, ".fini_array.") == 0);
}

// One .eh_frame record (CIE or FDE), parsed from the merged bytes.
struct EhRecord {
  uint64_t offset = 0;   // start within the .eh_frame section
  uint64_t size = 0;     // total record size (4 + length)
  bool is_fde = false;
  uint32_t cie_pointer = 0;  // FDE only: offset back to its CIE
};

// The defined section a pending reloc keeps alive (SIZE_MAX when the
// pending has no section target: an import, an absolute, or a Zero
// patch whose dynamic kind carries no target). Named targets resolve
// by name; section-symbol targets use the recorded target section
// (meaningful for Defined kind and RELATIVE dynamics).
size_t DefinedTargetSection(const LinkResult& in,
                            const PendingReloc& p) {
  if (!p.symbol_name.empty()) {
    auto it = in.symbols.find(p.symbol_name);
    if (it != in.symbols.end() &&
        it->second.kind == ResolvedSymbol::Kind::Defined)
      return it->second.section;
    return SIZE_MAX;
  }
  if (p.address_kind == PendingReloc::AddressKind::Defined ||
      p.dynamic_kind == PendingReloc::DynamicKind::Relative)
    return p.target_section;
  return SIZE_MAX;
}

// Does L-3 read this pending's target_section? Only Defined kind and
// RELATIVE dynamics use it (merged_addr); GOT slots resolve by name.
bool UsesTargetSection(const PendingReloc& p) {
  return p.address_kind == PendingReloc::AddressKind::Defined ||
         p.dynamic_kind == PendingReloc::DynamicKind::Relative;
}

}  // namespace

bool GarbageCollectSections(const LinkResult& in, const GcOptions& opts,
                            LinkResult* out, Diagnostics* diags) {
  if (out == nullptr || diags == nullptr) return false;
  *out = LinkResult();
  auto fail_root = [&](const std::string& name) {
    packaging_detail::ReportError(*diags, "PKG-432",
                                  "链接产物缺少根符号: " + name);
    return false;
  };
  // ---- 0. Validate roots (even when GC is off). ----
  auto root_defined = [&](const std::string& name) {
    auto it = in.symbols.find(name);
    return it != in.symbols.end() &&
           (it->second.kind == ResolvedSymbol::Kind::Defined ||
            it->second.kind == ResolvedSymbol::Kind::Absolute);
  };
  std::vector<std::string> roots;
  if (!opts.entry_symbol.empty()) {
    if (!root_defined(opts.entry_symbol))
      return fail_root(opts.entry_symbol);
    roots.push_back(opts.entry_symbol);
  }
  for (const std::string& name : opts.gc_keep) {
    if (!root_defined(name)) return fail_root(name);
    roots.push_back(name);
  }
  if (!opts.gc_sections) {
    *out = in;  // keep everything; roots already validated
    return true;
  }

  const size_t n_sec = in.sections.size();
  std::vector<bool> live(n_sec, false);
  std::vector<size_t> stack;
  auto mark = [&](size_t s) {
    if (s < n_sec && !live[s]) {
      live[s] = true;
      stack.push_back(s);
    }
  };
  // Outgoing relocation edges per section (for the no-reloc root rule
  // and the companion rules).
  std::vector<bool> has_outgoing(n_sec, false);
  for (const PendingReloc& p : in.pending)
    if (p.section < n_sec) has_outgoing[p.section] = true;
  auto is_alloc = [&](size_t s) {
    return (in.sections[s].flags & 0x2) != 0;
  };
  // The section a defined symbol lives in (SIZE_MAX when none).
  auto section_of_defined = [&](const std::string& name) -> size_t {
    auto it = in.symbols.find(name);
    if (it == in.symbols.end() ||
        it->second.kind != ResolvedSymbol::Kind::Defined)
      return SIZE_MAX;
    return it->second.section;
  };

  // ---- 1. Mark roots. ----
  for (const std::string& name : roots) {
    size_t s = section_of_defined(name);
    if (s != SIZE_MAX) mark(s);
  }
  // .init_array/.fini_array targets.
  for (const PendingReloc& p : in.pending) {
    if (p.section >= n_sec) continue;
    if (!IsInitFiniName(in.sections[p.section].name)) continue;
    size_t t = DefinedTargetSection(in, p);
    if (t != SIZE_MAX) mark(t);
  }
  // Exported globals are roots (design §6.3, lld --gc-sections rule):
  // every preemptible defined symbol (GLOBAL/WEAK with DEFAULT
  // visibility — i.e. every definition that enters .dynsym) keeps its
  // section alive whether or not anything references it. HIDDEN /
  // INTERNAL / PROTECTED definitions and locals are not roots: they
  // bind locally and die with their section, FDE included.
  for (const auto& kv : in.symbols) {
    const ResolvedSymbol& sym = kv.second;
    if (sym.kind == ResolvedSymbol::Kind::Defined && sym.preemptible())
      mark(sym.section);
  }
  // .comment and non-alloc sections with no relocations (pure metadata).
  for (size_t s = 0; s < n_sec; ++s) {
    if (in.sections[s].name == ".comment") mark(s);
    if (!is_alloc(s) && !has_outgoing[s]) mark(s);
  }

  // ---- 2. Mark traversal: follow relocation edges from live sections.
  // (A section keeps alive every section its relocations target.)
  while (!stack.empty()) {
    size_t s = stack.back();
    stack.pop_back();
    for (const PendingReloc& p : in.pending) {
      if (p.section != s) continue;
      size_t t = DefinedTargetSection(in, p);
      if (t != SIZE_MAX) mark(t);
    }
  }
  // NOTE: the loop above is O(live x pending); inputs are small
  // (tens of sections, hundreds of pendings). No index is built.

  // ---- 3. Companion rules (one-way: liveness derives from targets,
  // never the reverse, so dead code is not resurrected).
  // (a) .eh_frame: kept iff at least one FDE covers a live function.
  // FDEs of dead functions are rewritten out (see §4). The edge runs
  // one way only — a live function keeps its FDE; an FDE never keeps
  // its function — so .eh_frame is not a root source (see §6.3).
  std::set<size_t> eh_sections;
  for (size_t s = 0; s < n_sec; ++s)
    if (in.sections[s].name == ".eh_frame") eh_sections.insert(s);
  std::set<size_t> live_eh;
  for (size_t s : eh_sections) {
    bool any_live = false;
    for (const PendingReloc& p : in.pending) {
      // FDE initial_location is PREL32 in the real inputs (both the
      // backend object and the NDK-compiled runtime use sdata4;
      // design §4 says PREL64, which no input actually emits).
      // PREL64 stays accepted for forward compatibility.
      if (p.section != s ||
          (p.type != kRelocPrel64 && p.type != kRelocPrel32))
        continue;
      if (p.address_kind != PendingReloc::AddressKind::Defined) continue;
      if (p.target_section < n_sec && live[p.target_section]) {
        any_live = true;
        break;
      }
    }
    if (any_live) live_eh.insert(s);
  }
  // (b) Non-alloc sections with relocations (debug info): kept iff at
  // least one relocation target is a live section.
  for (size_t s = 0; s < n_sec; ++s) {
    if (is_alloc(s) || !has_outgoing[s] || live[s]) continue;
    for (const PendingReloc& p : in.pending) {
      if (p.section != s) continue;
      size_t t = DefinedTargetSection(in, p);
      if (t != SIZE_MAX && live[t]) {
        mark(s);
        break;
      }
    }
  }
  for (size_t s : live_eh) mark(s);

  // ---- 4. Rewrite live .eh_frame sections: drop FDEs of dead
  // functions (adjust CIE_pointer and pending offsets); a section
  // whose FDEs all die is swept.
  // new_bytes / new_pending_offsets are computed per live .eh_frame.
  std::map<size_t, std::vector<uint8_t>> eh_new_bytes;
  std::map<std::pair<size_t, uint64_t>, uint64_t> eh_offset_remap;
  std::set<std::pair<size_t, uint64_t>> eh_dropped_pendings;
  for (size_t s : live_eh) {
    const MergedSection& sec = in.sections[s];
    const std::vector<uint8_t>& bytes = sec.bytes;
    // Parse records.
    std::vector<EhRecord> records;
    bool parse_ok = true;
    size_t o = 0;
    while (o + 8 <= bytes.size()) {
      uint32_t len = Rd32(bytes.data() + o);
      if (len == 0 || len == 0xffffffffu) break;
      if (o + 4 + len > bytes.size()) {
        parse_ok = false;
        break;
      }
      EhRecord r;
      r.offset = o;
      r.size = 4 + len;
      uint32_t cie_id = Rd32(bytes.data() + o + 4);
      r.is_fde = cie_id != 0;
      if (r.is_fde) r.cie_pointer = cie_id;
      records.push_back(r);
      o += 4 + len;
    }
    if (!parse_ok) continue;  // keep the section verbatim on bad input
    // Decide each FDE's fate by its PREL target (PREL32 in the real
    // inputs, PREL64 accepted too — see rule (a) above).
    std::map<uint64_t, uint64_t> new_offset;  // old record offset -> new
    std::vector<uint8_t> rebuilt;
    bool any_kept_fde = false;
    for (const EhRecord& r : records) {
      bool keep = true;
      if (r.is_fde) {
        // The FDE's initial_location patch sits at record + 8.
        uint64_t patch_off = r.offset + 8;
        const PendingReloc* prel = nullptr;
        for (const PendingReloc& p : in.pending) {
          if (p.section == s && p.offset == patch_off &&
              (p.type == kRelocPrel64 || p.type == kRelocPrel32)) {
            prel = &p;
            break;
          }
        }
        if (prel != nullptr &&
            prel->address_kind == PendingReloc::AddressKind::Defined) {
          if (prel->target_section >= n_sec ||
              !live[prel->target_section]) {
            keep = false;
            eh_dropped_pendings.insert({s, patch_off});
          }
        }
      }
      new_offset[r.offset] = rebuilt.size();
      if (!keep) continue;
      if (r.is_fde) any_kept_fde = true;
      size_t at = rebuilt.size();
      rebuilt.insert(rebuilt.end(), bytes.begin() + (long)r.offset,
                     bytes.begin() + (long)(r.offset + r.size));
      // CIE_pointer is relative to the field itself (the word 4 bytes
      // after the record start): CIE address = field address - value.
      // The old code used the record start (off by 4), so the CIE was
      // never found in real inputs and the pointer was left stale —
      // readelf reported cie=invalid on the surviving FDEs.
      if (r.is_fde) {
        uint64_t old_cie = r.offset + 4 - r.cie_pointer;
        auto it = new_offset.find(old_cie);
        if (it != new_offset.end()) {
          uint32_t new_ptr =
              static_cast<uint32_t>((at + 4 - it->second));
          Put32(&rebuilt, at + 4, new_ptr);
        }
      }
      // Remap pendings inside this record.
      for (const PendingReloc& p : in.pending) {
        if (p.section != s) continue;
        if (p.offset >= r.offset && p.offset < r.offset + r.size)
          eh_offset_remap[{s, p.offset}] =
              new_offset[r.offset] + (p.offset - r.offset);
      }
    }
    if (!any_kept_fde) {
      // No live FDE: sweep the whole section.
      live[s] = false;
      live_eh.erase(s);
      continue;
    }
    eh_new_bytes[s] = std::move(rebuilt);
  }

  // ---- 5. Sweep: build the filtered LinkResult with remapped indices.
  std::vector<size_t> remap(n_sec, SIZE_MAX);
  for (size_t s = 0; s < n_sec; ++s) {
    if (!live[s]) continue;
    remap[s] = out->sections.size();
    MergedSection m = in.sections[s];
    auto it = eh_new_bytes.find(s);
    if (it != eh_new_bytes.end()) {
      m.bytes = it->second;
      m.size = it->second.size();
    }
    out->sections.push_back(std::move(m));
  }
  for (const auto& kv : in.symbols) {
    const ResolvedSymbol& sym = kv.second;
    if (sym.kind == ResolvedSymbol::Kind::Defined) {
      if (sym.section >= n_sec || remap[sym.section] == SIZE_MAX)
        continue;  // defined in a swept section
      ResolvedSymbol r = sym;
      r.section = remap[sym.section];
      out->symbols[kv.first] = r;
    } else {
      out->symbols[kv.first] = sym;  // Absolute / DynamicImport kept
    }
  }
  // LOCAL defined functions (D-INT-126): same rule as defined globals
  // — remap the section, drop the ones whose section was swept (a
  // dead static function dies with its section, FDE included).
  for (const LocalFuncSymbol& lf : in.local_funcs) {
    if (lf.section >= n_sec || remap[lf.section] == SIZE_MAX) continue;
    LocalFuncSymbol r = lf;
    r.section = remap[lf.section];
    out->local_funcs.push_back(std::move(r));
  }
  // Pendings: keep those whose patch section survived and whose
  // defined target survived (or has no section target). A pending
  // from a kept debug section to a swept section is dropped (its
  // field keeps the input's zero bytes; debug info is not loaded).
  std::set<std::string> referenced_imports;
  for (const PendingReloc& p : in.pending) {
    if (p.section >= n_sec || remap[p.section] == SIZE_MAX) continue;
    if (eh_dropped_pendings.count({p.section, p.offset}) != 0) continue;
    size_t target = DefinedTargetSection(in, p);
    if (target != SIZE_MAX && remap[target] == SIZE_MAX) continue;
    PendingReloc q = p;
    q.section = remap[p.section];
    if (UsesTargetSection(q) && q.target_section < n_sec)
      q.target_section = remap[q.target_section];
    // .eh_frame rewrite: adjust patch offsets inside rebuilt sections.
    auto rit = eh_offset_remap.find({p.section, p.offset});
    if (rit != eh_offset_remap.end()) q.offset = rit->second;
    if (!q.symbol_name.empty()) {
      auto it = in.symbols.find(q.symbol_name);
      if (it != in.symbols.end() &&
          it->second.kind == ResolvedSymbol::Kind::DynamicImport)
        referenced_imports.insert(q.symbol_name);
    }
    out->pending.push_back(std::move(q));
  }
  // Drop DynamicImport symbols no longer referenced by any surviving
  // pending.
  for (auto it = out->symbols.begin(); it != out->symbols.end();) {
    if (it->second.kind == ResolvedSymbol::Kind::DynamicImport &&
        referenced_imports.count(it->first) == 0)
      it = out->symbols.erase(it);
    else
      ++it;
  }
  // Recompute import lists + NEEDED from the surviving references.
  {
    std::set<std::string> fn_seen, obj_seen;
    for (const PendingReloc& p : out->pending) {
      if (p.address_kind == PendingReloc::AddressKind::Plt &&
          fn_seen.insert(p.symbol_name).second)
        out->import_functions.push_back(p.symbol_name);
      if ((p.address_kind == PendingReloc::AddressKind::Got ||
           p.dynamic_kind == PendingReloc::DynamicKind::GlobDat) &&
          obj_seen.insert(p.symbol_name).second)
        out->import_objects.push_back(p.symbol_name);
    }
    std::set<std::string> needed_libs;
    for (const auto& kv : out->symbols) {
      if (kv.second.kind == ResolvedSymbol::Kind::DynamicImport &&
          !kv.second.library.empty())
        needed_libs.insert(kv.second.library);
    }
    static const char* kCanonicalNeeded[] = {"liblog.so", "libandroid.so",
                                             "libdl.so", "libc.so"};
    for (const char* lib : kCanonicalNeeded) {
      if (needed_libs.count(lib) != 0) out->needed.push_back(lib);
    }
    auto add_needed_from = [&](const std::vector<std::string>& names) {
      for (const std::string& name : names) {
        auto it = out->symbols.find(name);
        if (it == out->symbols.end() || it->second.library.empty())
          continue;
        if (std::find(out->needed.begin(), out->needed.end(),
                      it->second.library) == out->needed.end())
          out->needed.push_back(it->second.library);
      }
    };
    add_needed_from(out->import_functions);
    add_needed_from(out->import_objects);
  }
  out->pulled_archive_members = in.pulled_archive_members;
  return true;
}

bool CheckRootSymbolPresent(const std::vector<uint8_t>& so_bytes,
                            const std::string& root, Diagnostics* diags) {
  auto fail = [&]() {
    if (diags != nullptr)
      packaging_detail::ReportError(*diags, "PKG-432",
                                    "链接产物缺少根符号: " + root);
    return false;
  };
  if (so_bytes.size() < 64) return fail();
  const uint8_t* b = so_bytes.data();
  if (b[0] != 0x7f || b[1] != 'E' || b[2] != 'L' || b[3] != 'F')
    return fail();
  uint16_t e_type = static_cast<uint16_t>(b[16] | (b[17] << 8));
  if (e_type != 3) return fail();  // ET_DYN
  uint64_t shoff = Rd64(b + 40);
  uint16_t shentsize = static_cast<uint16_t>(b[58] | (b[59] << 8));
  uint16_t shnum = static_cast<uint16_t>(b[60] | (b[61] << 8));
  uint16_t shstrndx = static_cast<uint16_t>(b[62] | (b[63] << 8));
  if (shentsize < 64 || shnum == 0 || shoff == 0 ||
      shoff + static_cast<uint64_t>(shentsize) * shnum > so_bytes.size())
    return fail();
  auto sh = [&](size_t i, uint32_t field) -> uint64_t {
    size_t o = static_cast<size_t>(shoff) + i * shentsize + field;
    return field == 0 || field == 4 ? Rd32(b + o) : Rd64(b + o);
  };
  // Find .dynsym and .dynstr by name via .shstrtab.
  if (shstrndx >= shnum) return fail();
  uint64_t strtab_off = sh(shstrndx, 24);
  uint64_t strtab_size = sh(shstrndx, 32);
  if (strtab_off + strtab_size > so_bytes.size()) return fail();
  auto section_name = [&](size_t i) -> std::string {
    uint32_t name_off = static_cast<uint32_t>(sh(i, 0));
    if (name_off >= strtab_size) return "";
    const char* s = reinterpret_cast<const char*>(b + strtab_off + name_off);
    size_t max_len = static_cast<size_t>(strtab_size - name_off);
    size_t len = 0;
    while (len < max_len && s[len] != '\0') ++len;
    return std::string(s, len);
  };
  size_t dynsym_idx = SIZE_MAX, dynstr_idx = SIZE_MAX;
  for (size_t i = 1; i < shnum; ++i) {
    std::string name = section_name(i);
    if (name == ".dynsym") dynsym_idx = i;
    if (name == ".dynstr") dynstr_idx = i;
  }
  if (dynsym_idx == SIZE_MAX || dynstr_idx == SIZE_MAX) return fail();
  uint64_t sym_off = sh(dynsym_idx, 24);
  uint64_t sym_size = sh(dynsym_idx, 32);
  uint64_t str_off = sh(dynstr_idx, 24);
  uint64_t str_size = sh(dynstr_idx, 32);
  if (sym_off + sym_size > so_bytes.size() ||
      str_off + str_size > so_bytes.size())
    return fail();
  size_t count = static_cast<size_t>(sym_size / 24);
  for (size_t i = 0; i < count; ++i) {
    size_t o = static_cast<size_t>(sym_off) + i * 24;
    uint32_t name_off = Rd32(b + o);
    if (name_off >= str_size) continue;
    const char* s = reinterpret_cast<const char*>(b + str_off + name_off);
    size_t max_len = static_cast<size_t>(str_size - name_off);
    size_t len = 0;
    while (len < max_len && s[len] != '\0') ++len;
    if (std::string(s, len) == root) return true;
  }
  return fail();
}

}  // namespace self_linker
}  // namespace tiedirect
