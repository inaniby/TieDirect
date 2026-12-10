// Self-linker core, L-3: `.so` write-out (design §4).
// See so_writer.h for the contract.
#include "packaging/so_writer.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>

#include "packaging/diag_util.h"

namespace tiedirect {
namespace self_linker {
namespace {

constexpr uint16_t kEtDyn = 3;
constexpr uint16_t kEmAarch64 = 183;
constexpr uint32_t kDtNeeded = 1;
constexpr uint32_t kDtPltrelsz = 2;
constexpr uint32_t kDtPltgot = 3;
constexpr uint32_t kDtHash = 4;
constexpr uint32_t kDtStrtab = 5;
constexpr uint32_t kDtSymtab = 6;
constexpr uint32_t kDtRela = 7;
constexpr uint32_t kDtRelasz = 8;
constexpr uint32_t kDtRelaent = 9;
constexpr uint32_t kDtStrsz = 10;
constexpr uint32_t kDtSyment = 11;
constexpr uint32_t kDtInitArray = 25;
constexpr uint32_t kDtFiniArray = 26;
constexpr uint32_t kDtInitArraysz = 27;
constexpr uint32_t kDtFiniArraysz = 28;
constexpr uint32_t kDtFlags = 30;
constexpr uint32_t kDtPltrel = 20;
constexpr uint32_t kDtJmprel = 23;
constexpr uint32_t kDtRelacount = 0x6ffffff9;
constexpr uint32_t kDtFlags1 = 0x6ffffffb;
constexpr uint32_t kDtVerneed = 0x6ffffffe;
constexpr uint32_t kDtVerneednum = 0x6fffffff;
constexpr uint32_t kDtVersym = 0x6ffffff0;
constexpr uint32_t kDtGnuHash = 0x6ffffef5;
constexpr uint32_t kDtNull = 0;

constexpr uint32_t kPtNull = 0;
constexpr uint32_t kPtLoad = 1;
constexpr uint32_t kPtDynamic = 2;
constexpr uint32_t kPtPhdr = 6;
constexpr uint32_t kPtGnuEhFrame = 0x6474e550;
constexpr uint32_t kPtGnuStack = 0x6474e551;
constexpr uint32_t kPtGnuRelro = 0x6474e552;

constexpr uint32_t kPfX = 0x1;
constexpr uint32_t kPfW = 0x2;
constexpr uint32_t kPfR = 0x4;

constexpr uint32_t kShtNull = 0;
constexpr uint32_t kShtProgbits = 1;
constexpr uint32_t kShtSymtab = 2;
constexpr uint32_t kShtStrtab = 3;
constexpr uint32_t kShtRela = 4;
constexpr uint32_t kShtNobits = 8;
constexpr uint32_t kShtDynamic = 6;
constexpr uint32_t kShtDynsym = 11;
constexpr uint32_t kShtInitArray = 14;
constexpr uint32_t kShtFiniArray = 15;
constexpr uint32_t kShtGnuHash = 0x6ffffff6;

constexpr uint64_t kShfWrite = 0x1;
constexpr uint64_t kShfAlloc = 0x2;
constexpr uint64_t kShfExecinstr = 0x4;
constexpr uint64_t kShfMerge = 0x10;
constexpr uint64_t kShfStrings = 0x20;
constexpr uint64_t kShfInfoLink = 0x40;

constexpr uint32_t kRelaRelative = 1027;
constexpr uint32_t kRelaGlobDat = 1025;
constexpr uint32_t kRelaJumpSlot = 1026;

constexpr uint32_t kDfBindNow = 0x8;
constexpr uint32_t kDf1Now = 0x1;

uint64_t AlignUp(uint64_t v, uint64_t a) {
  if (a <= 1) return v;
  return (v + a - 1) / a * a;
}

void Put16(std::vector<uint8_t>& b, size_t off, uint16_t v) {
  b[off] = static_cast<uint8_t>(v);
  b[off + 1] = static_cast<uint8_t>(v >> 8);
}
void Put32(std::vector<uint8_t>& b, size_t off, uint32_t v) {
  for (int i = 0; i < 4; ++i) b[off + i] = static_cast<uint8_t>(v >> (i * 8));
}
void Put64(std::vector<uint8_t>& b, size_t off, uint64_t v) {
  for (int i = 0; i < 8; ++i) b[off + i] = static_cast<uint8_t>(v >> (i * 8));
}
uint32_t Get32(const std::vector<uint8_t>& b, size_t off) {
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(b[off + i]) << (i * 8);
  return v;
}
uint64_t Get64(const std::vector<uint8_t>& b, size_t off) {
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(b[off + i]) << (i * 8);
  return v;
}

// djb2, as in Aster's writeSharedObjectDyn and the GNU hash spec.
uint32_t GnuHashName(const std::string& s) {
  uint32_t h = 5381;
  for (char c : s) h = h * 33u + static_cast<uint8_t>(c);
  return h;
}

bool StartsWith(const std::string& s, const std::string& prefix) {
  return s.size() >= prefix.size() &&
         s.compare(0, prefix.size(), prefix) == 0;
}

// Output section: either a merged group of input sections or a synthesized
// one (.dynsym, .plt, ...). Sections are laid out in vector order.
struct OutSection {
  std::string name;
  uint32_t type = kShtProgbits;
  uint64_t flags = 0;
  uint64_t align = 1;
  uint64_t addr = 0;
  uint64_t offset = 0;
  uint64_t size = 0;
  uint32_t link = 0;
  uint32_t info = 0;
  uint64_t entsize = 0;
  bool nobits = false;
  std::vector<uint8_t> bytes;  // file content (empty for NOBITS)
};

struct DynEntry {
  std::string name;
  bool defined = false;      // false = dynamic import
  uint8_t type = 0;          // STT_FUNC / STT_OBJECT / STT_NOTYPE
  uint8_t bind = 1;          // 1 GLOBAL / 2 WEAK
  uint8_t visibility = 0;    // STV_* (L-8): written to st_other in
                             // .dynsym and .symtab; 0 for imports
  uint64_t value = 0;        // defined: final address; import: 0
  uint64_t size = 0;
  uint32_t name_off = 0;     // .dynstr offset
  uint32_t hash = 0;         // GNU hash (defined only)
};

struct RelaEntry {
  uint64_t offset = 0;
  uint64_t info = 0;  // (sym << 32) | type
  int64_t addend = 0;
};

struct PltStub {
  std::string name;
  bool import = false;  // false = defined function with a PLT stub
  uint32_t dynsym_index = 0;
  uint64_t plt_addr = 0;
  uint64_t got_plt_addr = 0;
};

struct FdeRecord {
  uint64_t initial_location = 0;  // absolute address of the covered code
  uint64_t fde_addr = 0;          // absolute address of the FDE record
};

}  // namespace

bool WriteSharedObject(const LinkResult& link, const SoWriterOptions& opts,
                       WrittenSo* out, Diagnostics* diags) {
  if (out == nullptr || diags == nullptr) return false;
  *out = WrittenSo();
  const uint64_t page = opts.page_size == 0 ? 0x4000 : opts.page_size;
  auto fail = [&](const std::string& message) {
    packaging_detail::ReportError(*diags, kErrBadReloc, message);
    return false;
  };

  // ---- 1. Dynamic symbols: null, defined (GNU-hash bucket order),
  // then imports (functions then objects, deduped by name). ----
  // L-8: only PREEMPTIBLE definitions enter .dynsym. A non-preemptible
  // (HIDDEN/INTERNAL/PROTECTED) definition binds locally: it is kept
  // for .symtab (as LOCAL, lld ground truth) but never enters .dynsym
  // and gets no GOT/PLT slot. The bind is the resolved one — a WEAK
  // definition stays WEAK (the old code promoted every defined symbol
  // to GLOBAL, e.g. __emutls_get_address).
  std::vector<DynEntry> defined;
  std::vector<DynEntry> hidden_defined;  // .symtab only, as LOCAL
  for (const auto& kv : link.symbols) {
    const ResolvedSymbol& s = kv.second;
    if (s.kind != ResolvedSymbol::Kind::Defined &&
        s.kind != ResolvedSymbol::Kind::Absolute)
      continue;
    DynEntry e;
    e.name = kv.first;
    e.defined = true;
    e.type = s.type;
    e.bind = s.bind;
    e.visibility = s.visibility;
    e.size = s.size;
    e.hash = GnuHashName(kv.first);
    if (s.preemptible()) {
      defined.push_back(std::move(e));
    } else {
      // .symtab shows a hidden definition as LOCAL (bind 0) with its
      // visibility kept (STV_HIDDEN = 2) — lld's exact form.
      e.bind = 0;
      hidden_defined.push_back(std::move(e));
    }
  }
  // D-INT-126: LOCAL defined functions for .symtab (L-2's
  // local_funcs; GC already dropped the swept ones). Written as
  // LOCAL (bind 0) with their own visibility kept; duplicates by
  // name are kept — two statics of one name are two .symtab entries.
  struct LocalFuncEntry {
    std::string name;
    uint8_t type = 2;       // STT_FUNC
    uint8_t visibility = 0;
    uint64_t size = 0;
    size_t section = 0;     // merged-section index
    uint64_t offset = 0;    // offset inside that section
  };
  std::vector<LocalFuncEntry> local_funcs;
  for (const LocalFuncSymbol& lf : link.local_funcs) {
    LocalFuncEntry e;
    e.name = lf.name;
    e.type = lf.type;
    e.visibility = lf.visibility;
    e.size = lf.size;
    e.section = lf.section;
    e.offset = lf.offset;
    local_funcs.push_back(std::move(e));
  }
  // The locals actually written to .symtab: filtered in §9 to those
  // whose output section is emitted (a FUNC in a stripped .debug_*
  // section has no section-header index).
  std::vector<LocalFuncEntry> symtab_locals;
  // Bucket count / bloom count, Aster's parameters.
  const uint32_t n_def = static_cast<uint32_t>(defined.size());
  const uint32_t n_buckets =
      std::max<uint32_t>(1, n_def / 2);
  uint32_t n_bloom = 1;
  while (n_bloom < std::max<uint32_t>(1, (n_def + 7) / 8)) n_bloom <<= 1;
  constexpr uint32_t kBloomShift = 6;
  constexpr uint32_t kGnuSymOffset = 1;
  std::stable_sort(defined.begin(), defined.end(),
                   [&](const DynEntry& a, const DynEntry& b) {
                     return (a.hash % n_buckets) < (b.hash % n_buckets);
                   });
  // Imports, deduped: a name both called and address-taken is one FUNC.
  std::vector<DynEntry> imports;
  std::set<std::string> import_seen;
  for (const std::string& name : link.import_functions) {
    if (!import_seen.insert(name).second) continue;
    DynEntry e;
    e.name = name;
    e.defined = false;
    e.type = 2;  // STT_FUNC
    imports.push_back(std::move(e));
  }
  for (const std::string& name : link.import_objects) {
    if (!import_seen.insert(name).second) continue;
    DynEntry e;
    e.name = name;
    e.defined = false;
    e.type = 1;  // STT_OBJECT
    imports.push_back(std::move(e));
  }
  // Weak imports: a strong import always carries its provider library
  // (L-2 errors PKG-435 otherwise); a weak import keeps library "".
  // The weak ones must stay STB_WEAK in .dynsym (L-0 E-7: __td_js_*).
  for (DynEntry& e : imports) {
    auto it = link.symbols.find(e.name);
    if (it != link.symbols.end() && it->second.library.empty())
      e.bind = 2;  // STB_WEAK
  }
  std::vector<DynEntry> dynsym;
  dynsym.push_back(DynEntry{});  // null entry (all fields zero)
  dynsym[0].bind = 0;
  for (DynEntry& e : defined) dynsym.push_back(e);
  for (DynEntry& e : imports) dynsym.push_back(e);
  std::map<std::string, uint32_t> dyn_index;
  for (size_t i = 0; i < dynsym.size(); ++i)
    dyn_index[dynsym[i].name] = static_cast<uint32_t>(i);

  // ---- 2. PLT stubs: import functions first, then defined functions
  // that are CALL26/JUMP26 targets (preemptible globals, §2.2 E-6). ----
  std::vector<PltStub> stubs;
  std::set<std::string> stub_seen;
  for (const std::string& name : link.import_functions) {
    if (!stub_seen.insert(name).second) continue;
    PltStub s;
    s.name = name;
    s.import = true;
    s.dynsym_index = dyn_index[name];
    stubs.push_back(std::move(s));
  }
  for (const PendingReloc& p : link.pending) {
    if (p.type != kRelocCall26 && p.type != kRelocJump26) continue;
    if (p.address_kind != PendingReloc::AddressKind::Defined) continue;
    if (p.symbol_name.empty()) continue;  // section-symbol call: direct
    auto it = link.symbols.find(p.symbol_name);
    if (it == link.symbols.end() ||
        it->second.kind != ResolvedSymbol::Kind::Defined)
      continue;
    // L-8: a non-preemptible defined function binds locally — the call
    // resolves directly, no PLT stub and no JUMP_SLOT. (It also has no
    // .dynsym entry, so dyn_index[name] below would invent index 0.)
    if (!it->second.preemptible()) continue;
    if (it->second.type != 2 && it->second.type != 0) continue;  // FUNC/NOTYPE
    if (!stub_seen.insert(p.symbol_name).second) continue;
    PltStub s;
    s.name = p.symbol_name;
    s.import = false;
    s.dynsym_index = dyn_index[p.symbol_name];
    stubs.push_back(std::move(s));
  }

  // ---- 3. GOT slots: import objects (GLOB_DAT) first, then defined
  // globals whose address is taken via ADRP+ADD (RELATIVE). ----
  struct GotSlot {
    std::string name;
    bool is_import = false;
    uint64_t addr = 0;
  };
  std::vector<GotSlot> got_slots;
  std::map<std::string, size_t> got_index;
  for (const std::string& name : link.import_objects) {
    if (got_index.count(name) != 0) continue;
    got_index[name] = got_slots.size();
    got_slots.push_back(GotSlot{name, true, 0});
  }
  for (const PendingReloc& p : link.pending) {
    if (p.address_kind != PendingReloc::AddressKind::Got) continue;
    if (p.symbol_name.empty()) continue;
    auto it = link.symbols.find(p.symbol_name);
    if (it == link.symbols.end() ||
        it->second.kind != ResolvedSymbol::Kind::Defined)
      continue;  // import objects are already in the list above
    if (got_index.count(p.symbol_name) != 0) continue;
    got_index[p.symbol_name] = got_slots.size();
    got_slots.push_back(GotSlot{p.symbol_name, false, 0});
  }

  // ---- 4. Output sections: merged input sections are grouped by
  // category (§4.1 / E-3); synthesized sections are created in
  // canonical order. ----
  std::vector<OutSection> secs;
  auto find_sec = [&](const std::string& name) -> int {
    for (size_t i = 0; i < secs.size(); ++i)
      if (secs[i].name == name) return static_cast<int>(i);
    return -1;
  };
  auto add_sec = [&](const std::string& name, uint32_t type, uint64_t flags,
                     uint64_t align) -> size_t {
    int existing = find_sec(name);
    if (existing >= 0) return static_cast<size_t>(existing);
    OutSection s;
    s.name = name;
    s.type = type;
    s.flags = flags;
    s.align = align;
    secs.push_back(std::move(s));
    return secs.size() - 1;
  };
  // Synthesized sections first, in §4.1 order (sizes filled in below).
  const size_t kDynsymSec = add_sec(".dynsym", kShtDynsym, kShfAlloc, 8);
  const size_t kGnuHashSec = add_sec(".gnu.hash", kShtGnuHash, kShfAlloc, 8);
  const size_t kDynstrSec = add_sec(".dynstr", kShtStrtab, kShfAlloc, 1);
  const size_t kRelaDynSec = add_sec(".rela.dyn", kShtRela, kShfAlloc, 8);
  const size_t kRelaPltSec =
      add_sec(".rela.plt", kShtRela, kShfAlloc | kShfInfoLink, 8);
  const size_t kEhFrameHdrSec =
      add_sec(".eh_frame_hdr", kShtProgbits, kShfAlloc, 4);
  const size_t kPltSec =
      add_sec(".plt", kShtProgbits, kShfAlloc | kShfExecinstr, 16);
  const size_t kDynamicSec = add_sec(".dynamic", kShtDynamic,
                                     kShfAlloc | kShfWrite, 8);
  const size_t kGotSec =
      add_sec(".got", kShtProgbits, kShfAlloc | kShfWrite, 8);
  const size_t kGotPltSec =
      add_sec(".got.plt", kShtProgbits, kShfAlloc | kShfWrite, 8);
  add_sec(".relro_padding", kShtNobits, kShfAlloc | kShfWrite, 1);
  // sh_link fields hold secs-vector indices + 1 (0 = no link; index 0
  // is .dynsym, so a bare 0 would be ambiguous). §16 translates them
  // to section-header indices.
  secs[kDynsymSec].link = static_cast<uint32_t>(kDynstrSec + 1);
  secs[kDynsymSec].info = 1;
  secs[kDynsymSec].entsize = 24;
  secs[kGnuHashSec].link = static_cast<uint32_t>(kDynsymSec + 1);
  secs[kRelaDynSec].link = static_cast<uint32_t>(kDynsymSec + 1);
  secs[kRelaDynSec].entsize = 24;
  secs[kRelaPltSec].link = static_cast<uint32_t>(kDynsymSec + 1);
  secs[kRelaPltSec].info = static_cast<uint32_t>(kGotPltSec + 1);
  secs[kRelaPltSec].entsize = 24;
  secs[kDynamicSec].link = static_cast<uint32_t>(kDynstrSec + 1);
  secs[kDynamicSec].entsize = 16;

  // Map each merged section to its output section; record where its
  // bytes land so relocations and symbols can be addressed.
  struct Placed {
    size_t out = 0;
    uint64_t offset = 0;
  };
  std::vector<Placed> placed(link.sections.size());
  auto out_for_merged = [&](const MergedSection& m) -> size_t {
    const bool alloc = (m.flags & 0x2) != 0;
    const bool write = (m.flags & 0x1) != 0;
    const bool exec = (m.flags & 0x4) != 0;
    if (!alloc) return add_sec(m.name, m.type, m.flags, m.align);
    if (m.name == ".eh_frame")
      return add_sec(".eh_frame", kShtProgbits, kShfAlloc, 8);
    if (exec) return add_sec(".text", kShtProgbits,
                             kShfAlloc | kShfExecinstr, 16);
    if (!write) {
      size_t idx = add_sec(".rodata", kShtProgbits, kShfAlloc, 16);
      // .rodata inherits MERGE/STRINGS from contributors (real .so: AMS).
      if ((m.flags & 0x10) != 0) secs[idx].flags |= 0x10;
      if ((m.flags & 0x20) != 0) secs[idx].flags |= 0x20;
      if (m.align > secs[idx].align) secs[idx].align = m.align;
      return idx;
    }
    if (m.name == ".init_array" || StartsWith(m.name, ".init_array."))
      return add_sec(".init_array", kShtInitArray,
                     kShfAlloc | kShfWrite, 8);
    if (m.name == ".fini_array" || StartsWith(m.name, ".fini_array."))
      return add_sec(".fini_array", kShtFiniArray,
                     kShfAlloc | kShfWrite, 8);
    if (StartsWith(m.name, ".data.rel.ro"))
      return add_sec(".data.rel.ro", kShtProgbits,
                     kShfAlloc | kShfWrite, 8);
    if (m.type == kShtNobits || StartsWith(m.name, ".bss"))
      return add_sec(".bss", kShtNobits, kShfAlloc | kShfWrite, 8);
    return add_sec(".data", kShtProgbits, kShfAlloc | kShfWrite, 8);
  };
  for (size_t i = 0; i < link.sections.size(); ++i) {
    const MergedSection& m = link.sections[i];
    size_t o = out_for_merged(m);
    OutSection& out_sec = secs[o];
    uint64_t off = AlignUp(out_sec.size, m.align == 0 ? 1 : m.align);
    placed[i] = Placed{o, off};
    if (out_sec.nobits || m.type == kShtNobits) {
      out_sec.nobits = true;
      out_sec.size = off + m.size;
    } else {
      if (out_sec.bytes.size() < off) out_sec.bytes.resize(off, 0);
      out_sec.bytes.insert(out_sec.bytes.end(), m.bytes.begin(),
                           m.bytes.end());
      out_sec.size = out_sec.bytes.size();
    }
    if (m.align > out_sec.align) out_sec.align = m.align;
  }
  // ---- 4b. __dso_handle (D-INT-127): the NDK driver link includes
  // crtbegin_so.o, which defines __dso_handle (GLOBAL HIDDEN OBJECT,
  // size 8) at the start of .data.rel.ro with a self-RELATIVE reloc.
  // Verified against real ld.lld output (crtbegin_so.o linked in):
  // .symtab shows LOCAL HIDDEN OBJECT size 8 at the .data.rel.ro
  // start, and .rela.dyn's first entry is RELATIVE there with addend
  // = the slot's own address. lld does NOT synthesize it on its own
  // (a trivial link without crtbegin has no __dso_handle at all) —
  // the self-linker takes no crtbegin input, so it synthesizes the
  // crtbegin equivalent here: prepend 8 zero bytes to .data.rel.ro
  // (creating the section when no input contributes one) and shift
  // its contributors' placed offsets by 8. The file bytes stay zero;
  // the loader fills the slot from the RELATIVE entry (§12).
  const size_t kDsoHandleSec =
      add_sec(".data.rel.ro", kShtProgbits, kShfAlloc | kShfWrite, 8);
  {
    OutSection& drr_sec = secs[kDsoHandleSec];
    const uint64_t old_size = drr_sec.size;
    drr_sec.nobits = false;
    drr_sec.bytes.insert(drr_sec.bytes.begin(), 8, 0);
    drr_sec.size = old_size + 8;
    for (Placed& pl : placed)
      if (pl.out == kDsoHandleSec) pl.offset += 8;
  }
  auto has_sec = [&](const std::string& name) {
    return find_sec(name) >= 0;
  };
  // Drop empty synthesized sections that have no content: a missing
  // .rodata/.text/.data/.bss/.init_array/.fini_array is legal.
  // (Synthesized dynamic sections are sized below; .plt/.got/.got.plt
  // are dropped when they would be empty.)
  const bool has_plt = !stubs.empty();
  const bool has_got = !got_slots.empty();

  // ---- 5. .dynstr: symbol names in .dynsym order, then NEEDED names.
  std::string dynstr(1, '\0');
  auto add_dyn_str = [&](const std::string& s) {
    uint32_t off = static_cast<uint32_t>(dynstr.size());
    dynstr += s;
    dynstr.push_back('\0');
    return off;
  };
  for (DynEntry& e : dynsym) {
    if (e.name.empty()) {
      e.name_off = 0;
      continue;
    }
    e.name_off = add_dyn_str(e.name);
  }
  std::vector<uint32_t> needed_off;
  for (const std::string& lib : link.needed)
    needed_off.push_back(add_dyn_str(lib));

  // ---- 6. .rela.dyn / .rela.plt entries (offsets filled after layout).
  // RELATIVE entries first (sorted by offset, lld's shape), then
  // GLOB_DAT + ABS64 in pending order. GOT-slot RELATIVE entries are
  // appended to the RELATIVE run.
  struct PendingRela {
    RelaEntry rela;
    bool relative = false;
  };
  std::vector<PendingRela> rela_dyn;
  for (const PendingReloc& p : link.pending) {
    if (p.dynamic_kind == PendingReloc::DynamicKind::None) continue;
    PendingRela pr;
    pr.relative =
        p.dynamic_kind == PendingReloc::DynamicKind::Relative;
    pr.rela.addend = p.addend;
    // offset + info are filled after layout (need addresses + dynsym).
    pr.rela.offset = 0;
    pr.rela.info = 0;
    rela_dyn.push_back(pr);
  }
  // .got RELATIVE slots (defined globals taken via ADRP+ADD) each need a
  // RELATIVE entry; recorded here, resolved after layout.
  std::vector<std::string> got_relative_names;
  for (const GotSlot& slot : got_slots)
    if (!slot.is_import) got_relative_names.push_back(slot.name);
  // L-5: .got GLOB_DAT slots (imports taken via ADRP+ADD or the GOT
  // pair 311/312) each need a GLOB_DAT entry — otherwise the loader
  // never fills the slot the code reads. Only slots actually read by a
  // Got-kind pending get one: a slot created as a side effect (e.g. an
  // ABS64 import also lands in import_objects) is dead and needs no
  // entry, which keeps the L-3 counts unchanged for those inputs.
  std::vector<std::string> got_import_names;
  {
    std::set<std::string> got_read;
    for (const PendingReloc& p : link.pending)
      if (p.address_kind == PendingReloc::AddressKind::Got &&
          !p.symbol_name.empty())
        got_read.insert(p.symbol_name);
    for (const GotSlot& slot : got_slots)
      if (slot.is_import && got_read.count(slot.name) != 0)
        got_import_names.push_back(slot.name);
  }
  // (D-INT-127: +1 RELATIVE for the __dso_handle slot, §12.)
  const size_t rela_dyn_count = rela_dyn.size() +
                                got_relative_names.size() +
                                got_import_names.size() + 1;
  size_t relacount = 0;
  for (const PendingRela& pr : rela_dyn)
    if (pr.relative) ++relacount;
  relacount += got_relative_names.size() + 1;  // + __dso_handle

  std::vector<RelaEntry> rela_plt(stubs.size());
  for (size_t i = 0; i < stubs.size(); ++i) {
    rela_plt[i].info =
        (static_cast<uint64_t>(stubs[i].dynsym_index) << 32) | kRelaJumpSlot;
    rela_plt[i].addend = 0;
  }

  // ---- 7. Sizes of the synthesized sections.
  const size_t dynsym_count = dynsym.size();
  secs[kDynsymSec].size = 24 * dynsym_count;
  secs[kDynsymSec].bytes.assign(secs[kDynsymSec].size, 0);
  const size_t gnu_hash_size =
      16 + 8 * static_cast<size_t>(n_bloom) +
      4 * static_cast<size_t>(n_buckets) + 4 * static_cast<size_t>(n_def);
  secs[kGnuHashSec].size = gnu_hash_size;
  secs[kGnuHashSec].bytes.assign(gnu_hash_size, 0);
  secs[kDynstrSec].size = dynstr.size();
  secs[kDynstrSec].bytes.assign(dynstr.begin(), dynstr.end());
  secs[kRelaDynSec].size = 24 * rela_dyn_count;
  secs[kRelaDynSec].bytes.assign(secs[kRelaDynSec].size, 0);
  secs[kRelaPltSec].size = 24 * stubs.size();
  secs[kRelaPltSec].bytes.assign(secs[kRelaPltSec].size, 0);
  if (has_plt) {
    secs[kPltSec].size = 32 + 16 * stubs.size();
    secs[kPltSec].bytes.assign(secs[kPltSec].size, 0);
  }
  if (has_got) {
    secs[kGotSec].size = 8 * got_slots.size();
    secs[kGotSec].bytes.assign(secs[kGotSec].size, 0);
  }
  if (has_plt) {
    secs[kGotPltSec].size = 8 * (3 + stubs.size());
    secs[kGotPltSec].bytes.assign(secs[kGotPltSec].size, 0);
  }
  const bool has_init = has_sec(".init_array") &&
                        secs[find_sec(".init_array")].size > 0;
  const bool has_fini = has_sec(".fini_array") &&
                        secs[find_sec(".fini_array")].size > 0;
  const bool has_rela_dyn = rela_dyn_count > 0;
  // .dynamic entry count: NEEDED + FLAGS + FLAGS_1 + SYMTAB group (4) +
  // GNU_HASH + NULL (the base already includes NULL) + RELA group (4,
  // only when .rela.dyn is non-empty) + JMPREL group (4, only with a
  // PLT) + INIT/FINI groups (2 each, only when the sections exist).
  size_t dynamic_count = link.needed.size() + 1 + 1 + 4 + 1 + 1;
  if (has_rela_dyn) dynamic_count += 4;
  if (has_plt) dynamic_count += 4;
  if (has_init) dynamic_count += 2;
  if (has_fini) dynamic_count += 2;
  secs[kDynamicSec].size = 16 * dynamic_count;
  secs[kDynamicSec].bytes.assign(secs[kDynamicSec].size, 0);

  // ---- 8. .eh_frame_hdr sizing: count FDEs in the merged .eh_frame
  // (walk length-prefixed CIE/FDE records; the initial_location values
  // are read back after patching, see §12).
  // D-INT-125: the walk runs per contributing input section, not over
  // the merged bytes. The merged .eh_frame concatenates its inputs
  // with alignment padding between them, and each input ends in a
  // 4-byte zero terminator (GC-rebuilt inputs have none) — so the
  // merged bytes hold zero words mid-section (greeting: offset
  // 11500, the FDE before it ends exactly there and the next input
  // starts 8-aligned at 11504). The old walk over the merged bytes
  // stopped (`len == 0 -> break`) at the first such word, so the
  // trailing FDEs (the builtins tail cluster, incl.
  // __init_cpu_features*) never reached .eh_frame_hdr: the hdr
  // fde_count came out 4 short of the real FDE count. Walking each
  // contributor's own bytes needs no guessing at the gaps: a zero
  // word ends that contributor's records, and the next contributor
  // starts at its recorded placed offset.
  std::vector<uint64_t> fde_offsets;  // offsets within .eh_frame
  const int eh_frame_idx = find_sec(".eh_frame");
  if (eh_frame_idx >= 0) {
    for (size_t i = 0; i < link.sections.size(); ++i) {
      if (placed[i].out != static_cast<size_t>(eh_frame_idx)) continue;
      const std::vector<uint8_t>& eh = link.sections[i].bytes;
      const uint64_t base = placed[i].offset;
      size_t o = 0;
      while (o + 8 <= eh.size()) {
        uint32_t len = Get32(eh, o);
        if (len == 0 || len == 0xffffffffu) break;
        if (o + 4 + len > eh.size()) break;  // malformed: stop, don't crash
        uint32_t cie_id = Get32(eh, o + 4);
        if (cie_id != 0) fde_offsets.push_back(base + o);
        o += 4 + len;
      }
    }
  }
  const size_t fde_count = fde_offsets.size();
  const bool has_eh_frame_hdr = fde_count > 0;
  if (has_eh_frame_hdr) {
    secs[kEhFrameHdrSec].size = 12 + 8 * fde_count;
    secs[kEhFrameHdrSec].bytes.assign(secs[kEhFrameHdrSec].size, 0);
  }

  // ---- 9. .symtab/.strtab/.shstrtab sizing (contents after layout).
  // .symtab: null + one section symbol per output section + defined
  // globals + LOCAL defined functions (D-INT-126) + __dso_handle
  // (D-INT-127). .strtab: their names. .shstrtab: section names.
  const bool keep_symtab = !opts.strip;
  size_t symtab_count = 0;
  std::string strtab(1, '\0');
  if (keep_symtab) {
    // Same order as §15's str_off walk: hidden (LOCAL) definitions
    // first, then the preemptible ones, then the LOCAL defined
    // functions (appended after `order` is built, below) — str_off
    // in §15 is computed over this exact sequence, so the two must
    // agree.
    for (const DynEntry& e : hidden_defined) {
      strtab += e.name;
      strtab.push_back('\0');
    }
    for (const DynEntry& e : defined) {
      strtab += e.name;
      strtab.push_back('\0');
    }
  }
  const size_t kSymtabSec =
      add_sec(".symtab", kShtSymtab, 0, 8);
  const size_t kStrtabSec = add_sec(".strtab", kShtStrtab, 0, 1);
  const size_t kShstrtabSec = add_sec(".shstrtab", kShtStrtab, 0, 1);
  secs[kSymtabSec].link = static_cast<uint32_t>(kStrtabSec + 1);
  secs[kSymtabSec].entsize = 24;
  // Sizes are fixed after `order` is built (the section-symbol count is
  // the number of emitted sections).

  // Canonical §4.1 order for layout and section headers. The secs
  // vector stays in creation order (placed[] and the k* indices address
  // it); `order` is the permutation used for layout and shdr emission.
  auto rank_of = [&](const OutSection& s) -> int {
    if (s.name == ".dynsym") return 1;
    if (s.name == ".gnu.hash") return 2;
    if (s.name == ".dynstr") return 3;
    if (s.name == ".rela.dyn") return 4;
    if (s.name == ".rela.plt") return 5;
    if (s.name == ".rodata") return 6;
    if (s.name == ".eh_frame_hdr") return 7;
    if (s.name == ".eh_frame") return 8;
    if (s.name == ".text") return 9;
    if (s.name == ".plt") return 10;
    if (s.name == ".data.rel.ro") return 11;
    if (s.name == ".init_array") return 12;
    if (s.name == ".fini_array") return 13;
    if (s.name == ".dynamic") return 14;
    if (s.name == ".got") return 15;
    if (s.name == ".got.plt") return 16;
    if (s.name == ".relro_padding") return 17;
    if (s.name == ".data") return 18;
    if (s.name == ".bss") return 19;
    if (s.name == ".symtab") return 21;
    if (s.name == ".strtab") return 22;
    if (s.name == ".shstrtab") return 23;
    return 20;  // other non-alloc sections (.comment, .debug_*, ...)
  };
  auto skip_sec = [&](const OutSection& s) -> bool {
    if (s.name == ".plt" || s.name == ".got.plt" ||
        s.name == ".rela.plt")
      return !has_plt;
    if (s.name == ".got") return !has_got;
    if (s.name == ".rela.dyn") return !has_rela_dyn;
    if (s.name == ".eh_frame_hdr") return !has_eh_frame_hdr;
    if (s.name == ".symtab" || s.name == ".strtab") return !keep_symtab;
    // Stripping drops debug info too (S4-L-8; the real stripped .so
    // keeps .comment but has no .debug_*).
    if (opts.strip && StartsWith(s.name, ".debug")) return true;
    // L-8 (V-L-1 (c)): .note.GNU-stack is the empty marker the
    // compiler emits in every .o (executable-stack note); lld drops
    // it. The merge layer already skips it (self_linker.cpp) — the
    // writer drops it too so it can never leak into a product
    // through any path.
    if (s.name == ".note.GNU-stack") return true;
    if (s.name == ".relro_padding") return false;  // sized in layout
    // Empty merged groups are dropped.
    if ((s.name == ".rodata" || s.name == ".text" ||
         s.name == ".data.rel.ro" || s.name == ".init_array" ||
         s.name == ".fini_array" || s.name == ".data" ||
         s.name == ".bss" || s.name == ".eh_frame") &&
        s.size == 0)
      return true;
    return false;
  };
  std::vector<size_t> order;
  for (size_t i = 0; i < secs.size(); ++i)
    if (!skip_sec(secs[i])) order.push_back(i);
  std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
    return rank_of(secs[a]) < rank_of(secs[b]);
  });
  // .symtab size is exact now: null + one section symbol per emitted
  // section + defined globals + LOCAL defined functions (D-INT-126)
  // + __dso_handle (D-INT-127).
  if (keep_symtab) {
    // Keep only locals whose output section is emitted (see §1).
    std::set<size_t> emitted(order.begin(), order.end());
    for (const LocalFuncEntry& e : local_funcs) {
      if (emitted.count(placed[e.section].out) != 0)
        symtab_locals.push_back(e);
    }
    // Their names join .strtab in §15's write order (hidden, defined,
    // locals, __dso_handle) — appended here, after the hidden/defined
    // names above.
    for (const LocalFuncEntry& e : symtab_locals) {
      strtab += e.name;
      strtab.push_back('\0');
    }
    strtab += "__dso_handle";
    strtab.push_back('\0');
    symtab_count = 1 + order.size() + defined.size() +
                   hidden_defined.size() + symtab_locals.size() + 1;
    secs[kSymtabSec].size = 24 * symtab_count;
    secs[kSymtabSec].bytes.assign(secs[kSymtabSec].size, 0);
    secs[kStrtabSec].size = strtab.size();
    secs[kStrtabSec].bytes.assign(strtab.begin(), strtab.end());
  }
  // .shstrtab content: names of the emitted sections in shdr order
  // (null entry first).
  std::string shstrtab(1, '\0');
  std::map<std::string, uint32_t> sh_name_off;
  for (size_t idx : order) {
    sh_name_off[secs[idx].name] =
        static_cast<uint32_t>(shstrtab.size());
    shstrtab += secs[idx].name;
    shstrtab.push_back('\0');
  }
  secs[kShstrtabSec].size = shstrtab.size();
  secs[kShstrtabSec].bytes.assign(shstrtab.begin(), shstrtab.end());

  // ---- 10. Layout: file offsets and vaddrs, lld's rule (one page of
  // bias per segment: vaddr = align_up(prev_vaddr_end, page) +
  // (file_offset % page); the first LOAD starts at 0).
  const uint64_t kEhSize = 64;
  const uint64_t kPhdrSize = 56;
  // Program headers: PHDR, LOAD x4, DYNAMIC, GNU_RELRO, GNU_EH_FRAME,
  // GNU_STACK (9; no NOTE first round).
  const uint64_t kPhdrCount = 9;
  const uint64_t phdr_table_size = kPhdrCount * kPhdrSize;
  uint64_t file_off = kEhSize + phdr_table_size;
  uint64_t vaddr_end = 0;  // end of the previous LOAD in vaddr space
  // Group the ordered sections into LOADs by rank.
  auto load_of = [&](const OutSection& s) -> int {
    int r = rank_of(s);
    if (r <= 8) return 0;   // LOAD R
    if (r <= 10) return 1;  // LOAD R E
    if (r <= 17) return 2;  // LOAD RW (RELRO)
    if (r <= 19) return 3;  // LOAD RW (.data/.bss)
    return 4;               // non-alloc tail
  };
  struct LoadSpan {
    uint64_t file_off = 0;
    uint64_t vaddr = 0;
    uint64_t filesz = 0;
    uint64_t memsz = 0;
    uint32_t flags = 0;
  };
  std::vector<LoadSpan> loads(4);
  std::vector<bool> load_present(4, false);
  int cur_load = -1;
  for (size_t idx : order) {
    OutSection& s = secs[idx];
    int load = load_of(s);
    if (load == 4) {
      // Non-alloc tail: address 0, file offset after the last LOAD.
      s.addr = 0;
      file_off = AlignUp(file_off, s.align == 0 ? 1 : s.align);
      s.offset = file_off;
      file_off += s.nobits ? 0 : s.size;
      continue;
    }
    if (load != cur_load) {
      // The previous LOAD is complete: its vaddr end anchors the next.
      if (cur_load >= 0)
        vaddr_end = loads[cur_load].vaddr + loads[cur_load].memsz;
      load_present[load] = true;
      if (load == 0) {
        // LOAD R starts at file offset 0 / vaddr 0; the ELF header and
        // phdr table already occupy [0, file_off).
        loads[0].file_off = 0;
        loads[0].vaddr = 0;
        loads[0].flags = kPfR;
      } else {
        // LOAD boundaries are 16-aligned in the file (the real .so has
        // every LOAD file offset 16-aligned); this keeps each segment's
        // first section aligned without an in-segment gap.
        file_off = AlignUp(file_off, 16);
        // New LOAD: vaddr advances to the next page boundary plus the
        // file offset's position within its page.
        uint64_t seg_vaddr =
            AlignUp(vaddr_end, page) + (file_off % page);
        loads[load].file_off = file_off;
        loads[load].vaddr = seg_vaddr;
        loads[load].flags = load == 1 ? (kPfR | kPfX) : (kPfR | kPfW);
      }
      cur_load = load;
    }
    LoadSpan& span = loads[load];
    uint64_t at = span.vaddr + (file_off - span.file_off);
    at = AlignUp(at, s.align == 0 ? 1 : s.align);
    // Alignment padding inside a segment is file padding too (the
    // segment is contiguous in the file).
    file_off += at - (span.vaddr + (file_off - span.file_off));
    s.addr = at;
    s.offset = file_off;
    if (s.name == ".relro_padding") {
      // NOBITS: fills the segment to the next page boundary; sized below.
      s.offset = file_off;
      s.size = 0;
      continue;
    }
    file_off += s.nobits ? 0 : s.size;
    span.filesz = file_off - span.file_off;
    uint64_t mem_end = s.addr + s.size;
    span.memsz = mem_end - span.vaddr;
  }
  // .relro_padding fills LOAD RW (index 2) to the next page boundary.
  if (find_sec(".relro_padding") >= 0 &&
      !skip_sec(secs[find_sec(".relro_padding")])) {
    OutSection& pad = secs[find_sec(".relro_padding")];
    const LoadSpan& rw = loads[2];
    uint64_t end = AlignUp(rw.vaddr + rw.memsz, page);
    pad.size = end - (rw.vaddr + rw.memsz);
    pad.addr = rw.vaddr + rw.memsz;
    pad.offset = loads[2].file_off + loads[2].filesz;
    // The segment's memsz now extends through the padding.
    loads[2].memsz = end - rw.vaddr;
    vaddr_end = rw.vaddr + loads[2].memsz;
  } else {
    vaddr_end = loads[2].vaddr + loads[2].memsz;
  }
  // Section headers follow the non-alloc tail.
  file_off = AlignUp(file_off, 8);
  const uint64_t shoff = file_off;
  const size_t shnum = order.size() + 1;  // + null section
  const uint64_t file_size = shoff + 64 * shnum;
  // The .bss LOAD's vaddr end (for completeness; nothing follows it in
  // vaddr space).
  (void)vaddr_end;

  // Final addresses of the synthesized sections (0 when skipped).
  auto sec_addr = [&](const std::string& name) -> uint64_t {
    int i = find_sec(name);
    if (i < 0 || skip_sec(secs[i])) return 0;
    return secs[i].addr;
  };
  auto sec_off = [&](const std::string& name) -> uint64_t {
    int i = find_sec(name);
    if (i < 0 || skip_sec(secs[i])) return 0;
    return secs[i].offset;
  };
  out->plt_addr = sec_addr(".plt");
  out->got_addr = sec_addr(".got");
  out->got_plt_addr = sec_addr(".got.plt");
  out->dynamic_addr = sec_addr(".dynamic");
  out->eh_frame_hdr_addr = sec_addr(".eh_frame_hdr");
  out->plt_stubs = has_plt ? stubs.size() : 0;
  out->got_slots = has_got ? got_slots.size() : 0;
  out->rela_dyn_count = rela_dyn_count;
  out->rela_plt_count = has_plt ? stubs.size() : 0;
  out->relacount = relacount;
  out->dynsym_count = dynsym_count;
  out->fde_count = fde_count;
  for (size_t idx : order) {
    out->section_addrs[secs[idx].name] = secs[idx].addr;
    out->section_offsets[secs[idx].name] = secs[idx].offset;
  }

  // ---- 11. Fill the file buffer.
  std::vector<uint8_t> file(file_size, 0);
  auto symbol_addr = [&](const std::string& name, uint64_t* addr) -> bool {
    auto it = link.symbols.find(name);
    if (it == link.symbols.end()) return false;
    const ResolvedSymbol& s = it->second;
    if (s.kind == ResolvedSymbol::Kind::Defined) {
      const Placed& pl = placed[s.section];
      *addr = secs[pl.out].addr + pl.offset + s.offset;
      return true;
    }
    if (s.kind == ResolvedSymbol::Kind::Absolute) {
      *addr = s.value;
      return true;
    }
    return false;
  };
  auto merged_addr = [&](size_t merged_idx, uint64_t off) -> uint64_t {
    const Placed& pl = placed[merged_idx];
    return secs[pl.out].addr + pl.offset + off;
  };
  // Section-header index of an output section (position in `order` + 1).
  std::map<size_t, uint32_t> sh_index;
  for (size_t i = 0; i < order.size(); ++i) sh_index[order[i]] = static_cast<uint32_t>(i + 1);

  // ELF header.
  file[0] = 0x7f; file[1] = 'E'; file[2] = 'L'; file[3] = 'F';
  file[4] = 2; file[5] = 1; file[6] = 1; file[7] = 0;
  Put16(file, 16, kEtDyn);
  Put16(file, 18, kEmAarch64);
  Put32(file, 20, 1);                 // version
  Put64(file, 24, 0);                 // entry
  Put64(file, 32, kEhSize);           // phoff
  Put64(file, 40, shoff);             // shoff
  Put32(file, 48, 0);                 // flags
  Put16(file, 52, kEhSize);           // ehsize
  Put16(file, 54, kPhdrSize);         // phentsize
  Put16(file, 56, static_cast<uint16_t>(kPhdrCount));  // phnum
  Put16(file, 58, 64);                // shentsize
  Put16(file, 60, static_cast<uint16_t>(shnum));       // shnum
  Put16(file, 62, static_cast<uint16_t>(sh_index[kShstrtabSec]));  // shstrndx

  // Program headers (9, no NOTE first round).
  auto put_phdr = [&](size_t i, uint32_t type, uint32_t flags,
                      uint64_t off, uint64_t vaddr, uint64_t filesz,
                      uint64_t memsz, uint64_t align) {
    size_t o = kEhSize + i * kPhdrSize;
    Put32(file, o + 0, type);
    Put32(file, o + 4, flags);
    Put64(file, o + 8, off);
    Put64(file, o + 16, vaddr);
    Put64(file, o + 24, vaddr);
    Put64(file, o + 32, filesz);
    Put64(file, o + 40, memsz);
    Put64(file, o + 48, align);
  };
  put_phdr(0, kPtPhdr, kPfR, kEhSize, kEhSize, phdr_table_size,
           phdr_table_size, 8);
  auto put_load = [&](size_t i, int load) {
    if (!load_present[load]) {
      put_phdr(i, kPtNull, 0, 0, 0, 0, 0, 0);
      return;
    }
    put_phdr(i, kPtLoad, loads[load].flags, loads[load].file_off,
             loads[load].vaddr, loads[load].filesz, loads[load].memsz,
             page);
  };
  put_load(1, 0);
  put_load(2, 1);
  put_load(3, 2);
  put_load(4, 3);
  put_phdr(5, kPtDynamic, kPfR | kPfW, sec_off(".dynamic"),
           sec_addr(".dynamic"), secs[kDynamicSec].size,
           secs[kDynamicSec].size, 8);
  put_phdr(6, kPtGnuRelro, kPfR, loads[2].file_off, loads[2].vaddr,
           loads[2].filesz, loads[2].memsz, 1);
  if (has_eh_frame_hdr) {
    put_phdr(7, kPtGnuEhFrame, kPfR, sec_off(".eh_frame_hdr"),
             sec_addr(".eh_frame_hdr"), secs[kEhFrameHdrSec].size,
             secs[kEhFrameHdrSec].size, 4);
  } else {
    put_phdr(7, kPtNull, 0, 0, 0, 0, 0, 0);
  }
  put_phdr(8, kPtGnuStack, kPfR | kPfW, 0, 0, 0, 0, 0);

  // Copy merged section bytes. A merged section whose output section
  // was skipped from the layout (a stripped .debug_* section) has no
  // file offset: copying it would land at offset 0 and clobber the
  // ELF header (L-7: the greeting build with strip=true wrote debug
  // bytes over the header, so the post-check read no .dynsym and
  // reported PKG-432). Same guard as the relocation patch loop below.
  for (size_t i = 0; i < link.sections.size(); ++i) {
    const MergedSection& m = link.sections[i];
    if (m.type == kShtNobits) continue;
    const Placed& pl = placed[i];
    if (sh_index.count(pl.out) == 0) continue;
    uint64_t off = secs[pl.out].offset + pl.offset;
    if (!m.bytes.empty())
      std::memcpy(file.data() + off, m.bytes.data(), m.bytes.size());
  }

  // .dynsym / .dynstr / .gnu.hash.
  {
    std::vector<uint8_t>& ds = secs[kDynsymSec].bytes;
    for (size_t i = 0; i < dynsym.size(); ++i) {
      const DynEntry& e = dynsym[i];
      size_t o = i * 24;
      Put32(ds, o + 0, e.name_off);
      uint8_t info = static_cast<uint8_t>((e.bind << 4) | (e.type & 0xf));
      ds[o + 4] = info;
      ds[o + 5] = e.visibility;
      uint16_t shndx = 0;
      uint64_t value = 0;
      if (e.defined) {
        auto it = link.symbols.find(e.name);
        if (it != link.symbols.end() &&
            it->second.kind == ResolvedSymbol::Kind::Absolute) {
          shndx = 0xfff1;  // SHN_ABS
          value = it->second.value;
        } else if (it != link.symbols.end() &&
                   it->second.kind == ResolvedSymbol::Kind::Defined) {
          const Placed& pl = placed[it->second.section];
          shndx = static_cast<uint16_t>(sh_index[pl.out]);
          value = secs[pl.out].addr + pl.offset + it->second.offset;
        }
      }
      Put16(ds, o + 6, shndx);
      Put64(ds, o + 8, value);
      Put64(ds, o + 16, e.defined ? e.size : 0);
    }
    std::memcpy(file.data() + secs[kDynsymSec].offset, ds.data(),
                ds.size());
    std::memcpy(file.data() + secs[kDynstrSec].offset, dynstr.data(),
                dynstr.size());
    // GNU hash (Aster's parameters; only defined symbols are hashed).
    std::vector<uint8_t>& gh = secs[kGnuHashSec].bytes;
    Put32(gh, 0, n_buckets);
    Put32(gh, 4, kGnuSymOffset);
    Put32(gh, 8, n_bloom);
    Put32(gh, 12, kBloomShift);
    std::vector<uint64_t> bloom(n_bloom, 0);
    std::vector<uint32_t> buckets(n_buckets, 0);
    std::vector<uint32_t> chains(n_def, 0);
    for (size_t j = 0; j < defined.size(); ++j) {
      const DynEntry& def = defined[j];
      uint32_t sym_index = kGnuSymOffset + static_cast<uint32_t>(j);
      uint32_t h = def.hash;
      uint32_t word = (h / 64) % n_bloom;
      bloom[word] |= uint64_t(1) << (h % 64);
      bloom[word] |= uint64_t(1) << ((h >> kBloomShift) % 64);
      uint32_t bucket = h % n_buckets;
      if (buckets[bucket] == 0) buckets[bucket] = sym_index;
      chains[j] = h & ~1u;
      if (j + 1 == defined.size() ||
          (defined[j + 1].hash % n_buckets) != bucket)
        chains[j] |= 1u;
    }
    size_t go = 16;
    for (uint32_t i = 0; i < n_bloom; ++i, go += 8)
      Put64(gh, go, bloom[i]);
    for (uint32_t i = 0; i < n_buckets; ++i, go += 4)
      Put32(gh, go, buckets[i]);
    for (size_t i = 0; i < chains.size(); ++i, go += 4)
      Put32(gh, go, chains[i]);
    std::memcpy(file.data() + secs[kGnuHashSec].offset, gh.data(),
                gh.size());
  }

  // .got / .got.plt / .plt (addresses first, then bytes).
  std::map<std::string, uint64_t> got_addr_by_name;
  if (has_got) {
    for (size_t i = 0; i < got_slots.size(); ++i) {
      uint64_t addr = secs[kGotSec].addr + 8 * i;
      got_slots[i].addr = addr;
      got_addr_by_name[got_slots[i].name] = addr;
    }
    // File content stays 0: the loader fills every slot (GLOB_DAT /
    // RELATIVE). Nothing to copy (the buffer is already zero there).
  }
  if (has_plt) {
    const uint64_t plt = secs[kPltSec].addr;
    const uint64_t got_plt = secs[kGotPltSec].addr;
    // .got.plt: GOT[0] = .dynamic, GOT[1]/GOT[2] = 0 (loader-filled),
    // stub slots = PLT0.
    Put64(file, secs[kGotPltSec].offset + 0, secs[kDynamicSec].addr);
    for (size_t i = 0; i < stubs.size(); ++i) {
      uint64_t slot = got_plt + 24 + 8 * i;
      Put64(file, secs[kGotPltSec].offset + 24 + 8 * i, plt);
      stubs[i].plt_addr = plt + 32 + 16 * i;
      stubs[i].got_plt_addr = slot;
    }
    auto encode_adrp = [](uint32_t rd, int64_t page_delta) -> uint32_t {
      uint32_t immlo = static_cast<uint32_t>(page_delta) & 0x3;
      uint32_t immhi =
          (static_cast<uint32_t>(page_delta) >> 2) & 0x7ffff;
      return 0x90000000u | (immlo << 29) | (immhi << 5) | rd;
    };
    auto encode_ldr_imm = [](uint32_t rt, uint32_t rn,
                             uint32_t byte_off) -> uint32_t {
      return 0xf9400000u | ((byte_off / 8) << 10) | (rn << 5) | rt;
    };
    auto encode_add_imm = [](uint32_t rd, uint32_t rn,
                             uint32_t imm12) -> uint32_t {
      return 0x91000000u | ((imm12 & 0xfff) << 10) | (rn << 5) | rd;
    };
    std::vector<uint8_t>& plt_bytes = secs[kPltSec].bytes;
    // PLT0: stp / adrp x16, .got.plt page / ldr x17, [x16, GOT[2]] /
    // add x16, x16, GOT[2] / br x17 / nop x3.
    Put32(plt_bytes, 0, 0xa9bf7bf0);
    int64_t plt0_delta =
        (static_cast<int64_t>(got_plt & ~0xfffULL) -
         static_cast<int64_t>(plt & ~0xfffULL)) >>
        12;
    Put32(plt_bytes, 4, encode_adrp(16, plt0_delta));
    uint32_t got2_lo12 = static_cast<uint32_t>((got_plt + 16) & 0xfff);
    Put32(plt_bytes, 8, encode_ldr_imm(17, 16, got2_lo12));
    Put32(plt_bytes, 12, encode_add_imm(16, 16, got2_lo12));
    Put32(plt_bytes, 16, 0xd61f0220);
    Put32(plt_bytes, 20, 0xd503201f);
    Put32(plt_bytes, 24, 0xd503201f);
    Put32(plt_bytes, 28, 0xd503201f);
    for (size_t i = 0; i < stubs.size(); ++i) {
      uint64_t stub = stubs[i].plt_addr;
      uint64_t slot = stubs[i].got_plt_addr;
      size_t o = 32 + 16 * i;
      int64_t delta =
          (static_cast<int64_t>(slot & ~0xfffULL) -
           static_cast<int64_t>(stub & ~0xfffULL)) >>
          12;
      uint32_t lo12 = static_cast<uint32_t>(slot & 0xfff);
      Put32(plt_bytes, o + 0, encode_adrp(16, delta));
      Put32(plt_bytes, o + 4, encode_ldr_imm(17, 16, lo12));
      Put32(plt_bytes, o + 8, encode_add_imm(16, 16, lo12));
      Put32(plt_bytes, o + 12, 0xd61f0220);
    }
    std::memcpy(file.data() + secs[kPltSec].offset, plt_bytes.data(),
                plt_bytes.size());
  }
  std::map<std::string, uint64_t> plt_addr_by_name;
  for (const PltStub& s : stubs) plt_addr_by_name[s.name] = s.plt_addr;

  // ---- 12. Patch relocations; collect dynamic relocs.
  struct FilledRela {
    RelaEntry rela;
    bool relative = false;
  };
  std::vector<FilledRela> filled_dyn;
  auto patch_file_off = [&](const PendingReloc& p, uint64_t* addr,
                            uint64_t* file_off, bool* nobits) {
    const Placed& pl = placed[p.section];
    const OutSection& sec = secs[pl.out];
    *addr = sec.addr + pl.offset + p.offset;
    *file_off = sec.offset + pl.offset + p.offset;
    *nobits = sec.nobits;
  };
  for (const PendingReloc& p : link.pending) {
    uint64_t patch_addr = 0, patch_off = 0;
    bool patch_nobits = false;
    patch_file_off(p, &patch_addr, &patch_off, &patch_nobits);
    // A reloc in a skipped output section (a stripped .debug_* section)
    // has nowhere to go: drop it. Debug relocs never carry a dynamic
    // kind, so the .rela.dyn count is unaffected.
    if (sh_index.count(placed[p.section].out) == 0) continue;
    // Resolve the patch target address.
    uint64_t target = 0;
    bool have_target = false;
    switch (p.address_kind) {
      case PendingReloc::AddressKind::Defined:
        target = merged_addr(p.target_section, p.target_offset);
        have_target = true;
        break;
      case PendingReloc::AddressKind::Absolute:
        target = p.absolute_value;
        have_target = true;
        break;
      case PendingReloc::AddressKind::Plt: {
        auto it = plt_addr_by_name.find(p.symbol_name);
        if (it == plt_addr_by_name.end()) return fail(
            "internal error: no PLT stub for '" + p.symbol_name + "'");
        target = it->second;
        have_target = true;
        break;
      }
      case PendingReloc::AddressKind::Got: {
        auto it = got_addr_by_name.find(p.symbol_name);
        if (it == got_addr_by_name.end()) return fail(
            "internal error: no GOT slot for '" + p.symbol_name + "'");
        target = it->second;
        have_target = true;
        break;
      }
      case PendingReloc::AddressKind::Zero:
        target = 0;
        have_target = true;
        break;
    }
    if (!have_target) return fail("internal error: unresolvable reloc");
    // Calls to a function with a PLT stub go through the stub, even
    // when the function is defined in this .so (preemptible globals,
    // §2.2 E-6: 85 of the real .so's 160 JUMP_SLOTs are defined
    // functions). The stub map holds imports and defined call-targets.
    if ((p.type == kRelocCall26 || p.type == kRelocJump26) &&
        p.address_kind == PendingReloc::AddressKind::Defined &&
        !p.symbol_name.empty()) {
      auto pit = plt_addr_by_name.find(p.symbol_name);
      if (pit != plt_addr_by_name.end()) target = pit->second;
    }
    // Dynamic reloc for this patch (file content stays 0).
    if (p.dynamic_kind != PendingReloc::DynamicKind::None) {
      FilledRela fr;
      fr.relative =
          p.dynamic_kind == PendingReloc::DynamicKind::Relative;
      fr.rela.offset = patch_addr;
      fr.rela.addend = p.addend;
      if (p.dynamic_kind == PendingReloc::DynamicKind::Abs64) {
        fr.rela.info =
            (static_cast<uint64_t>(dyn_index[p.symbol_name]) << 32) |
            kRelocAbs64;
      } else if (p.dynamic_kind ==
                 PendingReloc::DynamicKind::Relative) {
        fr.rela.info = kRelaRelative;
        // RELATIVE's addend is the target address itself (the file
        // slot is 0; the loader writes addend + load bias). The
        // target comes from the pending's section/offset, not from
        // the (Zero) address kind.
        uint64_t rel_target =
            merged_addr(p.target_section, p.target_offset);
        fr.rela.addend = static_cast<int64_t>(rel_target) + p.addend;
      } else {  // GlobDat
        fr.rela.info =
            (static_cast<uint64_t>(dyn_index[p.symbol_name]) << 32) |
            kRelaGlobDat;
      }
      filled_dyn.push_back(fr);
    }
    if (patch_nobits) continue;  // no file bytes to patch (.bss)
    // Apply the patch to the file bytes.
    auto need = [&](size_t n) {
      return patch_off + n <= file.size();
    };
    switch (p.type) {
      case kRelocCall26:
      case kRelocJump26: {
        if (!need(4)) return fail("relocation patch out of bounds");
        uint32_t insn = Get32(file, patch_off);
        uint32_t expect = p.type == kRelocCall26 ? 0x94000000u
                                                 : 0x14000000u;
        if ((insn & 0xfc000000u) != expect)
          return fail(std::string(p.type == kRelocCall26 ? "CALL26"
                                                         : "JUMP26") +
                      " relocation does not point at a branch instruction");
        int64_t delta = static_cast<int64_t>(target) -
                        static_cast<int64_t>(patch_addr);
        if (delta % 4 != 0 || delta < -(1LL << 27) ||
            delta >= (1LL << 27))
          return fail("branch relocation target out of range");
        uint32_t patched = (insn & 0xfc000000u) |
                           ((static_cast<uint32_t>(delta >> 2)) &
                            0x3ffffffu);
        Put32(file, patch_off, patched);
        break;
      }
      case kRelocAdrPrelPgHi21:
      case kRelocAdrGotPage: {
        // L-5: ADR_GOT_PAGE (311) is the same ADRP encoding as
        // ADR_PREL_PG_HI21 (275) — verified against the NDK object
        // (sites are 0x90000000 ADRP); only the target differs (the
        // GOT slot's page, via address_kind Got, vs the symbol's page).
        if (!need(4)) return fail("relocation patch out of bounds");
        uint32_t insn = Get32(file, patch_off);
        if ((insn & 0x9f000000u) != 0x90000000u)
          return fail(std::string(p.type == kRelocAdrGotPage
                                      ? "ADR_GOT_PAGE"
                                      : "ADR_PREL_PG_HI21") +
                      " relocation does not point at "
                      "an ADRP instruction");
        int64_t page_delta =
            (static_cast<int64_t>(target & ~0xfffULL) -
             static_cast<int64_t>(patch_addr & ~0xfffULL)) >>
            12;
        if (page_delta < -(1LL << 20) || page_delta >= (1LL << 20))
          return fail("ADRP relocation target out of range");
        uint32_t immlo = static_cast<uint32_t>(page_delta) & 0x3;
        uint32_t immhi =
            (static_cast<uint32_t>(page_delta) >> 2) & 0x7ffff;
        uint32_t patched = (insn & 0x9f00001fu) | (immlo << 29) |
                           (immhi << 5);
        Put32(file, patch_off, patched);
        break;
      }
      case kRelocAddAbsLo12Nc: {
        if (!need(4)) return fail("relocation patch out of bounds");
        uint32_t insn = Get32(file, patch_off);
        if ((insn & 0xff800000u) != 0x91000000u)
          return fail("ADD_ABS_LO12_NC relocation does not point at "
                      "an ADD immediate instruction");
        uint32_t imm12 = static_cast<uint32_t>(target) & 0xfff;
        uint32_t patched = (insn & 0xffc003ffu) | (imm12 << 10);
        Put32(file, patch_off, patched);
        break;
      }
      // L-5: ADRP-pair load/store lower halves + the GOT pair's LDR.
      // All are unsigned-offset LDR/STR: the immediate is bits
      // [21:10], scaled by the access size (8/32/64/128 bit). The
      // instruction class is bits [29:27] == 111 with bit [24] == 1;
      // size is bits [31:30] (00=8, 10=32, 11=64) with V (bit 26)
      // distinguishing the 128-bit SIMD form (size 00, V=1) from the
      // 8-bit GPR form (size 00, V=0). The same relocation type covers
      // both the GPR form (V=0) and the SIMD&FP form (V=1) for a given
      // size: LDST32 is LDR/STR W or LDR/STR s, LDST64 is LDR/STR X or
      // LDR/STR d (the NDK object has `ldr d0, [x8]`, 0xFD400100).
      // LDST8 has no FP form and LDST128 has no GPR form. Masks
      // verified against the NDK object (LDRB 0x39400000 / STRB
      // 0x39000000, LDR W 0xB9400000, LDR X 0xF9400000 / STR X
      // 0xF9000000, LDR Q 0x3DC00100, LDR d 0xFD400100).
      case kRelocLdst8AbsLo12Nc:
      case kRelocLdst32AbsLo12Nc:
      case kRelocLdst64AbsLo12Nc:
      case kRelocLdst128AbsLo12Nc:
      case kRelocLd64GotLo12Nc: {
        if (!need(4)) return fail("relocation patch out of bounds");
        uint32_t insn = Get32(file, patch_off);
        uint32_t expect = 0;
        uint32_t expect_alt = 0;  // SIMD&FP form, 0 when none exists
        uint32_t shift = 0;
        const char* rel_name = "";
        switch (p.type) {
          case kRelocLdst8AbsLo12Nc:
            expect = 0x39000000u;
            shift = 0;
            rel_name = "LDST8_ABS_LO12_NC";
            break;
          case kRelocLdst32AbsLo12Nc:
            expect = 0xb9000000u;
            expect_alt = 0xbd000000u;  // LDR/STR s
            shift = 2;
            rel_name = "LDST32_ABS_LO12_NC";
            break;
          case kRelocLdst64AbsLo12Nc:
            expect = 0xf9000000u;
            expect_alt = 0xfd000000u;  // LDR/STR d
            shift = 3;
            rel_name = "LDST64_ABS_LO12_NC";
            break;
          case kRelocLdst128AbsLo12Nc:
            expect = 0x3d000000u;
            shift = 4;
            rel_name = "LDST128_ABS_LO12_NC";
            break;
          default:  // kRelocLd64GotLo12Nc
            expect = 0xf9000000u;
            shift = 3;
            rel_name = "LD64_GOT_LO12_NC";
            break;
        }
        uint32_t masked = insn & 0xfd000000u;
        if (masked != expect && (expect_alt == 0 || masked != expect_alt))
          return fail(std::string(rel_name) +
                      " relocation does not point at a load/store "
                      "unsigned-offset instruction");
        uint32_t lo12 = static_cast<uint32_t>(target) & 0xfff;
        if ((lo12 & ((1u << shift) - 1u)) != 0)
          return fail(std::string(rel_name) +
                      " relocation target is not aligned for its access "
                      "size");
        uint32_t imm12 = lo12 >> shift;
        uint32_t patched = (insn & 0xffc003ffu) | (imm12 << 10);
        Put32(file, patch_off, patched);
        break;
      }
      case kRelocAbs64: {
        if (!need(8)) return fail("relocation patch out of bounds");
        Put64(file, patch_off, target);
        break;
      }
      case kRelocPrel64: {
        if (!need(8)) return fail("relocation patch out of bounds");
        int64_t delta = static_cast<int64_t>(target) -
                        static_cast<int64_t>(patch_addr);
        Put64(file, patch_off, static_cast<uint64_t>(delta));
        break;
      }
      case kRelocPrel32: {
        if (!need(4)) return fail("relocation patch out of bounds");
        int64_t delta = static_cast<int64_t>(target) -
                        static_cast<int64_t>(patch_addr);
        if (delta < INT32_MIN || delta > INT32_MAX)
          return fail("PREL32 relocation target out of range");
        Put32(file, patch_off, static_cast<uint32_t>(delta));
        break;
      }
      default:
        return fail("unsupported relocation type in patch phase");
    }
  }
  // GOT-slot RELATIVE entries (defined globals taken via ADRP+ADD).
  for (const std::string& name : got_relative_names) {
    uint64_t sym_addr = 0;
    if (!symbol_addr(name, &sym_addr))
      return fail("internal error: GOT slot symbol has no address");
    FilledRela fr;
    fr.relative = true;
    fr.rela.offset = got_addr_by_name[name];
    fr.rela.info = kRelaRelative;
    fr.rela.addend = static_cast<int64_t>(sym_addr);
    filled_dyn.push_back(fr);
  }
  // __dso_handle slot (D-INT-127): RELATIVE, addend = its own
  // address. Sorted with the other RELATIVE entries by offset below;
  // the slot is the first word of .data.rel.ro, so it sorts first.
  {
    FilledRela fr;
    fr.relative = true;
    fr.rela.offset = secs[kDsoHandleSec].addr;
    fr.rela.info = kRelaRelative;
    fr.rela.addend = static_cast<int64_t>(secs[kDsoHandleSec].addr);
    filled_dyn.push_back(fr);
  }
  // L-5: GOT-slot GLOB_DAT entries (imports taken via ADRP+ADD or the
  // GOT pair 311/312). The loader writes the import's address into the
  // slot; without this entry the slot stays 0 and the load reads 0.
  for (const std::string& name : got_import_names) {
    auto dit = dyn_index.find(name);
    if (dit == dyn_index.end())
      return fail("internal error: GOT import '" + name +
                  "' has no dynamic symbol");
    FilledRela fr;
    fr.relative = false;
    fr.rela.offset = got_addr_by_name[name];
    fr.rela.info =
        (static_cast<uint64_t>(dit->second) << 32) | kRelaGlobDat;
    fr.rela.addend = 0;
    filled_dyn.push_back(fr);
  }
  // .rela.dyn: RELATIVE first (sorted by offset), then the rest in
  // pending order (GLOB_DAT/ABS64 interleaved, lld's shape).
  std::stable_sort(filled_dyn.begin(), filled_dyn.end(),
                   [](const FilledRela& a, const FilledRela& b) {
                     if (a.relative != b.relative) return a.relative;
                     if (a.relative) return a.rela.offset < b.rela.offset;
                     return false;
                   });
  if (filled_dyn.size() != rela_dyn_count)
    return fail("internal error: .rela.dyn count mismatch");
  {
    std::vector<uint8_t>& rd = secs[kRelaDynSec].bytes;
    for (size_t i = 0; i < filled_dyn.size(); ++i) {
      size_t o = i * 24;
      Put64(rd, o + 0, filled_dyn[i].rela.offset);
      Put64(rd, o + 8, filled_dyn[i].rela.info);
      Put64(rd, o + 16,
            static_cast<uint64_t>(filled_dyn[i].rela.addend));
    }
    std::memcpy(file.data() + secs[kRelaDynSec].offset, rd.data(),
                rd.size());
  }
  // .rela.plt: one JUMP_SLOT per stub, in stub order.
  if (has_plt) {
    std::vector<uint8_t>& rp = secs[kRelaPltSec].bytes;
    for (size_t i = 0; i < stubs.size(); ++i) {
      size_t o = i * 24;
      Put64(rp, o + 0, stubs[i].got_plt_addr);
      Put64(rp, o + 8, rela_plt[i].info);
      Put64(rp, o + 16, 0);
    }
    std::memcpy(file.data() + secs[kRelaPltSec].offset, rp.data(),
                rp.size());
  }

  // ---- 13. .dynamic.
  {
    std::vector<uint8_t>& dyn = secs[kDynamicSec].bytes;
    size_t o = 0;
    auto put_dyn = [&](uint64_t tag, uint64_t val) {
      Put64(dyn, o + 0, tag);
      Put64(dyn, o + 8, val);
      o += 16;
    };
    for (size_t i = 0; i < link.needed.size(); ++i)
      put_dyn(kDtNeeded, needed_off[i]);
    put_dyn(kDtFlags, kDfBindNow);
    put_dyn(kDtFlags1, kDf1Now);
    if (has_rela_dyn) {
      put_dyn(kDtRela, sec_addr(".rela.dyn"));
      put_dyn(kDtRelasz, 24 * rela_dyn_count);
      put_dyn(kDtRelaent, 24);
      put_dyn(kDtRelacount, relacount);
    }
    if (has_plt) {
      put_dyn(kDtJmprel, sec_addr(".rela.plt"));
      put_dyn(kDtPltrelsz, 24 * stubs.size());
      put_dyn(kDtPltgot, sec_addr(".got.plt"));
      put_dyn(kDtPltrel, kDtRela);
    }
    put_dyn(kDtSymtab, sec_addr(".dynsym"));
    put_dyn(kDtSyment, 24);
    put_dyn(kDtStrtab, sec_addr(".dynstr"));
    put_dyn(kDtStrsz, secs[kDynstrSec].size);
    put_dyn(kDtGnuHash, sec_addr(".gnu.hash"));
    if (has_init) {
      put_dyn(kDtInitArray, sec_addr(".init_array"));
      put_dyn(kDtInitArraysz, secs[find_sec(".init_array")].size);
    }
    if (has_fini) {
      put_dyn(kDtFiniArray, sec_addr(".fini_array"));
      put_dyn(kDtFiniArraysz, secs[find_sec(".fini_array")].size);
    }
    put_dyn(kDtNull, 0);
    if (o != dyn.size()) return fail("internal error: .dynamic size");
    std::memcpy(file.data() + secs[kDynamicSec].offset, dyn.data(),
                dyn.size());
  }

  // ---- 14. .eh_frame_hdr: rebuild from the patched .eh_frame.
  if (has_eh_frame_hdr) {
    const OutSection& eh = secs[eh_frame_idx];
    std::vector<FdeRecord> fdes;
    for (uint64_t rec_off : fde_offsets) {
      // initial_location is the PREL field at record + 8. Its size is
      // set by the relocation that patches it: PREL32 (sdata4, the NDK
      // object's FDE encoding 0x1b) or PREL64 (sdata8, the backend's
      // 0x1c). Reading the wrong size silently writes garbage into
      // .eh_frame_hdr, so the pending relocation decides, and a record
      // with no matching PREL pending fails closed instead of guessing.
      const PendingReloc* prel = nullptr;
      for (const PendingReloc& p : link.pending) {
        if (p.type != kRelocPrel32 && p.type != kRelocPrel64) continue;
        const Placed& pl = placed[p.section];
        if (pl.out == static_cast<size_t>(eh_frame_idx) &&
            pl.offset + p.offset == rec_off + 8) {
          prel = &p;
          break;
        }
      }
      if (prel == nullptr)
        return fail("eh_frame FDE at offset " + std::to_string(rec_off) +
                    " has no PREL32/PREL64 relocation for its "
                    "initial_location field");
      uint64_t field_off = eh.offset + rec_off + 8;
      int64_t delta = 0;
      if (prel->type == kRelocPrel32)
        delta = static_cast<int32_t>(Get32(file, field_off));
      else
        delta = static_cast<int64_t>(Get64(file, field_off));
      uint64_t field_addr = eh.addr + rec_off + 8;
      uint64_t initial = field_addr + static_cast<uint64_t>(delta);
      fdes.push_back(FdeRecord{initial, eh.addr + rec_off});
    }
    std::sort(fdes.begin(), fdes.end(),
              [](const FdeRecord& a, const FdeRecord& b) {
                return a.initial_location < b.initial_location;
              });
    std::vector<uint8_t>& hdr = secs[kEhFrameHdrSec].bytes;
    hdr[0] = 1;       // version
    hdr[1] = 0x1b;    // eh_frame_ptr_enc: pcrel + sdata4
    hdr[2] = 0x03;    // fde_count_enc: udata4
    hdr[3] = 0x3b;    // table_enc: datarel + sdata4
    uint64_t hdr_addr = secs[kEhFrameHdrSec].addr;
    int64_t eh_ptr = static_cast<int64_t>(eh.addr) -
                     static_cast<int64_t>(hdr_addr + 4);
    Put32(hdr, 4, static_cast<uint32_t>(eh_ptr));
    Put32(hdr, 8, static_cast<uint32_t>(fdes.size()));
    for (size_t i = 0; i < fdes.size(); ++i) {
      size_t off = 12 + 8 * i;
      int64_t loc = static_cast<int64_t>(fdes[i].initial_location) -
                    static_cast<int64_t>(hdr_addr);
      int64_t fde = static_cast<int64_t>(fdes[i].fde_addr) -
                    static_cast<int64_t>(hdr_addr);
      Put32(hdr, off + 0, static_cast<uint32_t>(loc));
      Put32(hdr, off + 4, static_cast<uint32_t>(fde));
    }
    std::memcpy(file.data() + secs[kEhFrameHdrSec].offset, hdr.data(),
                hdr.size());
  }

  // ---- 15. .symtab/.strtab (kept unless stripped).
  if (keep_symtab) {
    std::vector<uint8_t>& st = secs[kSymtabSec].bytes;
    // Section symbols first (locals), then defined globals, with the
    // LOCAL defined functions (D-INT-126) between the hidden
    // definitions and the globals, and __dso_handle (D-INT-127) last
    // among the locals — all locals precede globals, so sh_info
    // below points at the first global.
    size_t idx = 1;  // entry 0 is null
    std::map<std::string, uint32_t> str_off;
    uint32_t str_pos = 1;
    // .symtab holds every defined symbol: hidden (LOCAL) definitions
    // first — locals precede globals, so sh_info below points at the
    // first global — then the preemptible (.dynsym) ones. L-8: lld
    // writes a HIDDEN definition as LOCAL with STV_HIDDEN kept.
    std::vector<const DynEntry*> symtab_entries;
    for (const DynEntry& e : hidden_defined) symtab_entries.push_back(&e);
    for (const DynEntry& e : defined) symtab_entries.push_back(&e);
    // Walk the exact §9 strtab order (hidden, defined, locals,
    // __dso_handle): a repeated name reuses its first offset, but
    // the position still advances past every appended copy, or later
    // names land wrong.
    auto note_name = [&](const std::string& name) {
      if (str_off.count(name) == 0) str_off[name] = str_pos;
      str_pos += static_cast<uint32_t>(name.size()) + 1;
    };
    for (const DynEntry* e : symtab_entries) note_name(e->name);
    for (const LocalFuncEntry& e : symtab_locals) note_name(e.name);
    note_name("__dso_handle");
    for (size_t oi = 0; oi < order.size(); ++oi) {
      size_t o = idx * 24;
      Put32(st, o + 0, 0);
      st[o + 4] = 0x03;  // STB_LOCAL | STT_SECTION
      st[o + 5] = 0;
      Put16(st, o + 6, static_cast<uint16_t>(oi + 1));
      Put64(st, o + 8, secs[order[oi]].addr);
      Put64(st, o + 16, 0);
      ++idx;
    }
    // Write order: section symbols, hidden definitions (LOCAL), LOCAL
    // defined functions (D-INT-126), then the preemptible globals —
    // all locals precede globals, so sh_info (§16) points at the
    // first global.
    auto write_dyn = [&](const DynEntry& e) {
      size_t o = idx * 24;
      Put32(st, o + 0, str_off[e.name]);
      st[o + 4] = static_cast<uint8_t>((e.bind << 4) | (e.type & 0xf));
      st[o + 5] = e.visibility;
      auto it = link.symbols.find(e.name);
      uint16_t shndx = 0;
      uint64_t value = 0;
      if (it != link.symbols.end() &&
          it->second.kind == ResolvedSymbol::Kind::Absolute) {
        shndx = 0xfff1;
        value = it->second.value;
      } else if (it != link.symbols.end() &&
                 it->second.kind == ResolvedSymbol::Kind::Defined) {
        const Placed& pl = placed[it->second.section];
        shndx = static_cast<uint16_t>(sh_index[pl.out]);
        value = secs[pl.out].addr + pl.offset + it->second.offset;
      }
      Put16(st, o + 6, shndx);
      Put64(st, o + 8, value);
      Put64(st, o + 16, e.size);
      ++idx;
    };
    for (const DynEntry& e : hidden_defined) write_dyn(e);
    for (const LocalFuncEntry& e : symtab_locals) {
      size_t o = idx * 24;
      Put32(st, o + 0, str_off[e.name]);
      st[o + 4] = static_cast<uint8_t>((0 << 4) | (e.type & 0xf));  // LOCAL
      st[o + 5] = e.visibility;
      const Placed& pl = placed[e.section];
      auto shit = sh_index.find(pl.out);
      if (shit == sh_index.end())
        return fail("internal error: local function has no section");
      Put16(st, o + 6, static_cast<uint16_t>(shit->second));
      Put64(st, o + 8, secs[pl.out].addr + pl.offset + e.offset);
      Put64(st, o + 16, e.size);
      ++idx;
    }
    {
      // __dso_handle (D-INT-127): LOCAL HIDDEN OBJECT, size 8, at
      // the start of .data.rel.ro — lld's form for crtbegin's
      // definition (GLOBAL HIDDEN in the input, LOCAL in .symtab).
      // Written before the globals: all locals precede globals, so
      // sh_info (§16) points at the first global.
      size_t o = idx * 24;
      Put32(st, o + 0, str_off["__dso_handle"]);
      st[o + 4] = static_cast<uint8_t>((0 << 4) | 1);  // LOCAL OBJECT
      st[o + 5] = 2;                                   // STV_HIDDEN
      auto shit = sh_index.find(kDsoHandleSec);
      if (shit == sh_index.end())
        return fail("internal error: .data.rel.ro has no section");
      Put16(st, o + 6, static_cast<uint16_t>(shit->second));
      Put64(st, o + 8, secs[kDsoHandleSec].addr);
      Put64(st, o + 16, 8);
      ++idx;
    }
    for (const DynEntry& e : defined) write_dyn(e);
    if (idx != symtab_count)
      return fail("internal error: .symtab count mismatch");
    std::memcpy(file.data() + secs[kSymtabSec].offset, st.data(),
                st.size());
    std::memcpy(file.data() + secs[kStrtabSec].offset, strtab.data(),
                strtab.size());
  }

  // ---- 16. Section headers.
  {
    // Null section.
    Put64(file, shoff + 0 * 64 + 0, 0);
    for (size_t i = 0; i < order.size(); ++i) {
      const OutSection& s = secs[order[i]];
      size_t o = shoff + (i + 1) * 64;
      // sh_link / sh_info hold secs-vector indices + 1 in OutSection
      // (0 = no link); translate them to section-header indices here.
      // (.symtab's sh_info is a symbol index, fixed below;
      // .rela.plt's sh_info is the .got.plt header index.)
      uint32_t link = 0;
      if (s.link != 0) {
        auto it = sh_index.find(s.link - 1);
        link = it == sh_index.end() ? 0 : it->second;
      }
      uint32_t info = static_cast<uint32_t>(s.info);
      if (s.name == ".rela.plt") {
        auto it = sh_index.find(s.info - 1);
        info = it == sh_index.end() ? 0 : it->second;
      }
      Put32(file, o + 0, sh_name_off[s.name]);
      Put32(file, o + 4, s.type);
      Put64(file, o + 8, s.flags);
      Put64(file, o + 16, s.addr);
      Put64(file, o + 24, s.offset);
      Put64(file, o + 32, s.size);
      Put32(file, o + 40, link);
      Put32(file, o + 44, info);
      Put64(file, o + 48, s.align);
      Put64(file, o + 56, s.entsize);
    }
    // .symtab sh_info = index of the first global symbol: null +
    // section symbols (locals) + hidden definitions (locals) +
    // LOCAL defined functions (locals, D-INT-126) + __dso_handle
    // (local, D-INT-127).
    if (keep_symtab) {
      size_t o = shoff + sh_index[kSymtabSec] * 64;
      Put32(file, o + 44,
            static_cast<uint32_t>(1 + order.size() +
                                  hidden_defined.size() +
                                  symtab_locals.size() + 1));
    }
  }
  // .shstrtab content was sized before layout; copy it now.
  std::memcpy(file.data() + secs[kShstrtabSec].offset, shstrtab.data(),
              shstrtab.size());

  out->bytes = std::move(file);
  return true;
}

}  // namespace self_linker
}  // namespace tiedirect
