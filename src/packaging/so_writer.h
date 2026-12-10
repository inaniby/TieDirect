// L-3: `.so` write-out (design §4). Takes a LinkResult from L-2 and emits
// a complete ET_DYN AArch64 shared object: lld-shaped layout (16KB pages
// first round), dynamic segment, PLT/GOT, .rela.dyn/.rela.plt, GNU hash
// only, RELRO + .relro_padding, rebuilt .eh_frame_hdr, section headers,
// strip handling per S4-L-8.
//
// The PLT form is lld's, verified byte-for-byte against the real
// bridge2-demo `.so` (see L0-PROBE-REPORT.md / §2.2): PLT0 is 32 bytes
// (stp / adrp / ldr / add / br / nop x3), each stub 16 bytes
// (adrp / ldr / add / br); both LDR and ADD immediates are the GOT slot
// address's low 12 bits (LDR imm12 scaled by 8). GOT[0] is the address
// of .dynamic; stub slots initially point at PLT0. The GNU hash follows
// Aster's writeSharedObjectDyn parameters (djb2, bucket count
// max(1, nDef/2), bloom power-of-two, shift 6, symoffset 1).
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "common/diagnostics.h"
#include "packaging/self_linker.h"

namespace tiedirect {
namespace self_linker {

struct SoWriterOptions {
  uint64_t page_size = 0x4000;  // 16KB first round (L-0 C.5 / §4.5)
  bool strip = false;           // omit .symtab/.strtab/.debug_* when true
};

struct WrittenSo {
  std::vector<uint8_t> bytes;
  // Inspection points for tests / V-L-1对照.
  uint64_t plt_addr = 0;         // 0 when no PLT is emitted
  uint64_t got_addr = 0;         // 0 when no .got is emitted
  uint64_t got_plt_addr = 0;     // 0 when no .got.plt is emitted
  uint64_t dynamic_addr = 0;
  uint64_t eh_frame_hdr_addr = 0;  // 0 when no .eh_frame_hdr is emitted
  size_t plt_stubs = 0;          // PLT stubs excluding PLT0
  size_t got_slots = 0;          // .got slots (GLOB_DAT + RELATIVE)
  size_t rela_dyn_count = 0;
  size_t rela_plt_count = 0;
  size_t relacount = 0;          // leading RELATIVE run in .rela.dyn
  size_t dynsym_count = 0;
  size_t fde_count = 0;
  // Output section addresses / file offsets by name (for tests / V-L-1).
  std::map<std::string, uint64_t> section_addrs;
  std::map<std::string, uint64_t> section_offsets;
};

// Emits the shared object. Returns false with a diagnostic (PKG-437 on a
// relocation that cannot be applied) on failure.
bool WriteSharedObject(const LinkResult& link, const SoWriterOptions& opts,
                       WrittenSo* out, Diagnostics* diags);

}  // namespace self_linker
}  // namespace tiedirect
