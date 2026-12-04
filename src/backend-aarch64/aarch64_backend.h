// AArch64 native backend driver (STAGE1-DESIGN.md §1.2.7, §4).
// IR -> ELF relocatable object (.o), one object per module.
//
// Pipeline inside emit_object():
//   1. Class layouts (§4.4): field offsets and object sizes from the
//      class hierarchy (base fields first, natural alignment, 8-byte
//      vtable pointer header). Vtables are emitted as
//      .data.rel.ro.<class>.vtable sections, derived from
//      IrClass.methods (instance methods ordered by vtable_slot; an
//      override keeps the base slot, §3.3 / ir_builder build_class).
//   2. String layout: module string table -> .rodata.str (UTF-8 + NUL),
//      plus the runtime string table __td_string_table in
//      .data.rel.ro.tdstrtab (array of {data ptr, len} per id, with
//      __td_string_table_count) for td_string_from_utf8(table_id).
//   3. Per function: linear-scan regalloc -> frame layout -> isel.
//      Each function gets its own .text.<mangled> section (for
//      --gc-sections, §4.3). Every IR function is a global symbol:
//      the real IrFunction carries no is_exported flag.
//   4. ANativeActivity_onCreate wrapper: allocates the first class's
//      instance and calls its 创建完毕 event handler (see below).
//   5. Globals -> .bss.<name> (the real IrGlobal carries no constant
//      initializer, so there are no .data globals in stage 1); static
//      class fields are emitted as .bss globals named "<class>.<field>".
//   6. DWARF (.debug_line / .debug_info / .eh_frame) + .comment.
//   7. ELF assembly via ElfWriter.
//
// Entry wrapper contract (parent task): the backend synthesizes an
// exported ANativeActivity_onCreate(activity: ptr, saved: ptr,
// savedSize: i64) -> void. The handler is found through the class
// events table first (the event named "创建完毕" -> handler_name),
// falling back to the first IR function whose name contains
// "创建完毕". The wrapper allocates an instance of the owning class
// (the event's class, else the longest class name that prefixes the
// handler name, else the module's first class) and calls the handler
// with the instance as `this` (or with no arguments when the handler
// is static). If no 创建完毕 function exists, the backend reports
// TD-N-301 and emits nothing -- there is no silent fallback. The
// activity/saved/savedSize arguments are received per AAPCS64 and not
// forwarded into IR in stage 1 (no IR parameter exists for them).
//
// Integration note (cross-lane, closed): src/ir/ir.h used to pull in
// the provisional src/sema/ast.h, which defined SourceLoc/SourceRange/
// Diagnostic/Diagnostics a second time (duplicating src/common/*);
// any TU including both ir.h and common/diagnostics.h failed to
// compile. The provisional headers were deleted in stage-1
// integration (D-BE-5 closed): ir.h now includes
// common/source_table.h and sema/types.h. The BindingTable is still
// held as a forward-declared pointer (stage 1 performs no binding
// queries) and Diagnostics is the one that arrives with ir.h.
// See DEVIATIONS.md D-BE-5.
#pragma once

#include <string>
#include <vector>

#include "common/carrier_kind.h"  // D-INT-80：CarrierKind
#include "common/diagnostics.h"  // Diagnostics (was transitively via provisional sema/ast.h; D-INT-6)
#include "ir/ir.h"
#include "packaging/artifact.h"  // canonical ObjectFile (see its header note)

namespace tiedirect {

class BindingTable;  // forward-declared: see the note above (D-BE-5)

class AArch64Backend {
 public:
  // The binding table is held read-only (stage 1 performs no binding
  // queries: CallBinding is a TD-N-201 diagnostic; JNI resolution is
  // driven by jni_calls when that instruction lands). May be null.
  AArch64Backend(const IrModule& ir, const BindingTable* bindings,
                 Diagnostics& diags);
  // App package for the Java_* forwarder symbols (stage 2, §2.3):
  // the APK package (e.g. "com.example.permissiondemo"), dotted.
  // Empty (the default) means no forwarders are emitted — the
  // backend cannot invent a package. The driver passes
  // ManifestDecl.package_name; see stage2/w3-w4-NOTES.md.
  void set_app_package(const std::string& package) {
    app_package_ = package;
  }
  // D-INT-80：载体种类（驱动层设定；默认 native）。Activity 模式下
  // 不发 ANativeActivity_onCreate 包装器，改发新 JNI 入口
  // nativeOnActivityCreate（见 aarch64_backend.cpp）。
  void set_carrier_kind(CarrierKind kind) { carrier_kind_ = kind; }
  // IR -> ELF .o. On any diagnostic error the returned ObjectFile is
  // empty (fail-closed; the caller must check diags.has_errors()).
  ObjectFile emit_object();

 private:
  const IrModule& ir_;
  const BindingTable* bindings_;
  Diagnostics& diags_;
  std::string app_package_;
  CarrierKind carrier_kind_ = CarrierKind::kNative;  // D-INT-80
};

// D-INT-80: the Activity-carrier JNI entry symbol for an app package:
// Java_<escaped pkg>_TieDirectActivity_nativeOnActivityCreate. The
// driver uses it as the link GC root (LinkOptions.entry_symbol) in
// Activity mode; the backend emits a function under exactly this
// symbol. Empty package -> empty string (no valid JNI name exists).
std::string activity_carrier_entry_symbol(const std::string& package);

}  // namespace tiedirect
