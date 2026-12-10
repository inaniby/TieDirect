// Self-linker core, L-2: symbol resolution + relocation resolution
// (STAGE4-SELF-LINKER-DESIGN.md §3.3, §5).
//
// The split with L-3 follows Aster's `linkObjects` /
// `writeSharedObjectDyn`: this module resolves every input relocation
// to its link-time target and records it as a `PendingReloc`
// (Aster's `LinkPending`); L-3 assigns final addresses, creates
// PLT/GOT, applies the patches and writes the `.so`. So "resolution"
// here means: which definition, which import, which dynamic relocation
// — the byte patching itself is L-3.
//
// Rules (design §5.1/§5.2, Aster `linkObjects`):
// - Definition table keyed by name; two strong definitions of one
//   symbol -> PKG-434 (`duplicate global symbol 'X' across input
//   objects`, Aster's wording verbatim). Weak loses to strong; two
//   weaks take the first. SHN_COMMON merges (strong > weak > common;
//   common + common takes the larger size / max alignment).
// - Undefined strong symbol with no provider -> PKG-435
//   (`undefined reference to 'X'`, lld-style). Resolution order:
//   this `.so` -> prebuilt `.so` `.dynsym` -> system-symbol list.
//   Weak undefined -> dynamic import with no provider library
//   (resolves to 0 at load; the real `.so` carries GLOB_DAT for the
//   weak `__td_js_*` data symbols, see L-0 ① E-6).
// - Archive members are pulled on demand only (standard rule: only a
//   member defining a currently-undefined STRONG symbol), to a fixpoint.
// - Relocation types outside the thirteen (283/282/275/277/257/260/261
//   + L-5's 278/285/286/299/311/312) -> PKG-436. CALL26/JUMP26 to a
//   non-function, PREL64/PREL32 to an import, or a branch to a non-code
//   section -> PKG-437. ADR_GOT_PAGE / LD64_GOT_LO12_NC always resolve
//   through a GOT slot (named target only; a section-symbol target is
//   PKG-437 — the GOT map is keyed by name). LDST*_ABS_LO12_NC patches
//   directly against a defined target (section or named); against an
//   import it is PKG-437 (the compiler uses the GOT pair there).
// - ADRP+ADD against a named defined global goes through a GOT slot
//   (design §4.3; lld rejects the shape outright per D-BE-6, the
//   self-linker routes it instead — the shape never occurs in current
//   inputs, the backend uses section symbols). Exception (L-8): a
//   NON-preemptible named target (HIDDEN/INTERNAL/PROTECTED) resolves
//   directly for both halves of the pair, so the ADRP page and the
//   ADD/LDST immediate agree on the final address; routing only one
//   half through GOT would corrupt the pair. ADRP+ADD against a
//   preemptible named target still goes through GOT (unverified shape,
//   left alone).
// - ADRP+LDST or LDST against a named PREEMPTIBLE defined global is
//   PKG-437 (fail-closed; GNU ld and lld both reject it — the load
//   would read the GOT slot's address, not the symbol's). The same
//   shape against a non-preemptible target resolves directly.
// - CALL26/JUMP26 to a non-preemptible defined function resolves
//   directly (no PLT stub); ABS64 against one becomes R_AARCH64_RELATIVE
//   (it has no .dynsym entry for a symbolic ABS64).
// - Relocations in non-alloc (debug) sections resolve statically:
//   an undefined target there is 0 (debug info is not loaded).
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>

#include "backend-aarch64/elf_writer.h"  // kReloc* numbers (shared with L-1)
#include "common/diagnostics.h"
#include "packaging/elf_reader.h"

namespace tiedirect {
namespace self_linker {

// Diagnostic codes owned by the self-linker (PKG-43x, all free at L-2).
inline constexpr char kErrDuplicateSymbol[] = "PKG-434";
inline constexpr char kErrUndefinedSymbol[] = "PKG-435";
inline constexpr char kErrUnsupportedReloc[] = "PKG-436";
inline constexpr char kErrBadReloc[] = "PKG-437";

// Relocation numbers live in elf_writer.h (shared with the backend);
// this header does not duplicate them, so `using namespace self_linker`
// never makes them ambiguous.


// A system library's exported symbols (L-6's shipped list; L-2's tests
// build it by hand). Maps a symbol name to its providing library.
struct SystemSymbolProvider {
  std::map<std::string, std::string> symbols;  // name -> "libc.so" etc.
  const std::string* Lookup(const std::string& name) const {
    auto it = symbols.find(name);
    return it == symbols.end() ? nullptr : &it->second;
  }
};

// The shipped system library symbol list, both views (L-6, S4-L-5 (a)).
// `provider` maps each symbol name to its single providing library —
// the shipped list has no symbol in more than one library (verified
// at generation time); should a future list overlap, the provider
// takes the first library in canonical order (libc, liblog,
// libandroid, libdl). `by_library` keeps every (library, symbol) pair
// and is what verify-apk V-S10 checks against (a symbol provided by
// any of the .so's DT_NEEDED libraries resolves).
struct SystemSymbolList {
  SystemSymbolProvider provider;
  std::map<std::string, std::unordered_set<std::string>> by_library;
};

// A prebuilt `.so` (cxx §5.3): its DT_NEEDED name + its `.dynsym`
// exports. Empty `exports` means stripped/unknown: its symbols are
// treated as plain dynamic imports, never resolved from it.
struct PrebuiltSharedLib {
  std::string needed_name;           // SONAME, or the file name
  std::vector<std::string> exports;  // `.dynsym` defined symbols
};

// One `ar` archive member (see ParseArchive).
struct ArchiveMember {
  std::string name;
  std::vector<uint8_t> bytes;  // ET_REL object bytes
};

// Split a Unix `ar` archive into members. The global header must be
// `!<arch>\n`; members named `/` (symbol table) and `//` (string table)
// are kept as members — the caller skips them. BSD `#1/` long names
// are rejected (PKG-431). On failure returns false and sets `*error`
// to "PKG-431: <detail>".
bool ParseArchive(const std::vector<uint8_t>& bytes,
                  std::vector<ArchiveMember>* members, std::string* error);

struct LinkInput {
  std::vector<std::vector<uint8_t>> objects;   // ET_REL inputs
  std::vector<std::vector<uint8_t>> archives;  // `ar` archives
  std::vector<PrebuiltSharedLib> prebuilt_sos;
  SystemSymbolProvider sys_syms;
};

// One merged output section: one input section, kept 1:1 (GC
// granularity, design §6). `bytes` are the input bytes (relocations
// NOT yet applied — see PendingReloc). The merged order is the link
// order: read-only alloc, exec alloc, writable alloc (NOBITS last),
// then non-alloc (debug/comment), input order inside each group.
struct MergedSection {
  size_t input_index = 0;  // index into the (possibly archive-extended)
                           // object list
  uint16_t section_index = 0;  // index inside that object
  std::string name;
  uint32_t type = 0;
  uint64_t flags = 0;
  uint64_t align = 0;
  std::vector<uint8_t> bytes;  // file bytes (empty for NOBITS)
  uint64_t size = 0;           // virtual size
  bool synthetic = false;      // true for the `.bss.common` section
};

// Symbol visibility (STV_* = low 2 bits of st_other) and preemptibility.
// A defined symbol is preemptible when another definition (e.g. from the
// main executable or a LD_PRELOAD) may interpose at load time: GLOBAL or
// WEAK or GNU_UNIQUE (bind != LOCAL) with DEFAULT visibility. HIDDEN,
// INTERNAL and PROTECTED definitions bind locally (L-8, standard ELF
// semantics, GNU ld / NDK ld.lld ground truth): they resolve directly,
// never go through GOT/PLT, and never enter .dynsym.
inline bool IsPreemptible(uint8_t bind, uint8_t visibility) {
  return bind != 0 && visibility == 0;  // STB_LOCAL = 0, STV_DEFAULT = 0
}

// A resolved symbol (design §5.1/§5.2).
struct ResolvedSymbol {
  enum class Kind { Defined, Absolute, DynamicImport };
  Kind kind = Kind::Defined;
  std::string name;
  uint8_t type = 0;  // STT_FUNC / STT_OBJECT / STT_NOTYPE
  uint8_t bind = 0;  // STB_LOCAL / STB_GLOBAL / STB_WEAK / STB_GNU_UNIQUE
  uint8_t visibility = 0;  // STV_DEFAULT / STV_INTERNAL / STV_HIDDEN /
                           // STV_PROTECTED (st_other & 0x3 of the definition)
  bool preemptible() const { return IsPreemptible(bind, visibility); }
  uint64_t size = 0;
  size_t section = 0;    // Defined: index into LinkResult::sections
  uint64_t offset = 0;   // Defined: offset inside that section
  uint64_t value = 0;    // Absolute: the link-time constant
  std::string library;   // DynamicImport: provider ("" = weak, no lib)
};

// One input relocation, resolved to its link-time target (Aster's
// `LinkPending`). L-3 applies it once addresses are assigned.
struct PendingReloc {
  size_t section = 0;  // section to patch (index into LinkResult::sections)
  uint64_t offset = 0;  // byte offset inside that section
  uint32_t type = 0;    // R_AARCH64_* number
  int64_t addend = 0;   // input RELA addend

  // How L-3 obtains the target address for a direct patch
  // (CALL26/JUMP26/ADRP/ADD/PREL).
  enum class AddressKind { Defined, Absolute, Plt, Got, Zero };
  AddressKind address_kind = AddressKind::Defined;
  size_t target_section = 0;   // Defined: index into LinkResult::sections
  uint64_t target_offset = 0;  // Defined: offset inside that section
  uint64_t absolute_value = 0;  // Absolute
  std::string symbol_name;      // defined/imported symbol name (empty
                                // for section-symbol targets)

  // What dynamic relocation L-3 emits for this slot (ABS64 in an
  // alloc section only; everything else is None).
  enum class DynamicKind { None, Abs64, Relative, GlobDat };
  DynamicKind dynamic_kind = DynamicKind::None;
};

// A LOCAL defined function carried for .symtab (D-INT-126): the
// self-linker keeps globals in `symbols`; locals never enter that
// map, so they are listed separately. Only STT_FUNC definitions in
// kept sections (GC drops the rest, see gc.cpp §5). Same-named
// statics from different objects are separate entries — .symtab
// holds duplicates with different addresses, so no dedup by name.
struct LocalFuncSymbol {
  std::string name;
  uint8_t type = 2;       // STT_FUNC
  uint8_t visibility = 0; // STV_* of the definition
  uint64_t size = 0;
  size_t section = 0;     // index into LinkResult::sections
  uint64_t offset = 0;    // offset inside that section
};

struct LinkResult {
  std::vector<MergedSection> sections;  // merged, in link order
  std::map<std::string, ResolvedSymbol> symbols;  // every global name seen
  std::vector<LocalFuncSymbol> local_funcs;  // LOCAL defined FUNCs (.symtab)
  std::vector<PendingReloc> pending;     // all relocations, resolved
  std::vector<std::string> import_functions;  // dynamic-import functions
                                              // (PLT order, first use)
  std::vector<std::string> import_objects;    // dynamic-import objects
                                              // (GOT order, first use)
  std::vector<std::string> needed;  // DT_NEEDED names, in order
  std::vector<std::string> pulled_archive_members;  // names, for logs
};

// Resolve + merge. Returns false with a Diagnostics error on:
//   PKG-431 bad input (via elf_reader / ParseArchive),
//   PKG-434 duplicate strong definition,
//   PKG-435 undefined strong symbol with no provider,
//   PKG-436 unsupported relocation type,
//   PKG-437 relocation that cannot be applied (wrong target kind).
bool LinkObjects(const LinkInput& in, LinkResult* out, Diagnostics* diags);

}  // namespace self_linker
}  // namespace tiedirect
