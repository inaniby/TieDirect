// L-4: section GC (mark/sweep, design §6, S4-L-6 option (a)).
// Runs on a LinkResult from L-2, before L-3 writes it out.
//
// Roots (§6.3, lld --gc-sections rule): the entry symbol, every
// gc_keep symbol (the driver collects obj.exported_symbols into
// gc_keep, incl. all Java_* forwarders), the targets of
// .init_array/.fini_array entries, and every preemptible defined
// symbol (GLOBAL/WEAK with DEFAULT visibility — the definitions that
// enter .dynsym). .eh_frame never roots anything: an FDE follows its
// function, not the other way round. (The old wording here —
// ".eh_frame-covered functions are roots" — was wrong, refuted by a
// controlled NDK ld.lld experiment, 2026-12-10; see design §6.3.) A
// root whose definition does not exist is a build error (PKG-432, same
// message as the existing post-link check in linker.cpp:601:
// "链接产物缺少根符号: <name>"), matching today's `-u` semantics.
//
// Mark: from the roots, follow relocation edges (a section keeps alive
// every section its relocations target). .eh_frame is special: its
// FDEs' functions do NOT keep the functions alive (the edge runs the
// other way — the function keeps its FDE). An .eh_frame section is
// kept iff at least one of its FDEs covers a live function, and FDEs
// of dead functions are rewritten out of it (their PREL64 pendings
// dropped, later FDEs' CIE_pointer and patch offsets adjusted).
// .comment is always kept (E-13); other non-alloc sections are kept
// iff they have a relocation edge to a live section, or have no
// relocations at all (pure metadata such as .debug_str).
//
// Sweep: dead sections, their defined symbols, and pendings that
// originate in (or target) dead sections are removed; section indices
// are remapped; import lists and DT_NEEDED are recomputed from the
// surviving references (an import referenced only by dead code leaves
// no PLT stub, no JUMP_SLOT, no NEEDED entry).
//
// CheckRootSymbolPresent is the PKG-432 post-check in self-linker
// form: after WriteSharedObject, verify the root symbol is in the
// output .so's .dynsym (the L-7 driver seam calls it).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/diagnostics.h"
#include "packaging/self_linker.h"

namespace tiedirect {
namespace self_linker {

struct GcOptions {
  std::string entry_symbol = "ANativeActivity_onCreate";
  std::vector<std::string> gc_keep;  // -u roots (Java_* forwarders, ...)
  bool gc_sections = true;           // false = keep everything
};

// Produces a filtered copy of `in` with dead sections removed. When
// gc_sections is false, `out` is a copy of `in` (roots are still
// validated). Returns false with a diagnostic (PKG-432 on a missing
// root) on failure.
bool GarbageCollectSections(const LinkResult& in, const GcOptions& opts,
                            LinkResult* out, Diagnostics* diags);

// PKG-432 post-check: does the written .so's .dynsym contain `root`?
// Returns false with PKG-432 ("链接产物缺少根符号: <root>") when it
// does not (or when the bytes are not a parseable ET_DYN).
bool CheckRootSymbolPresent(const std::vector<uint8_t>& so_bytes,
                            const std::string& root, Diagnostics* diags);

}  // namespace self_linker
}  // namespace tiedirect
