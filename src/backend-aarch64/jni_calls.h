// JNI call sequences (STAGE1-DESIGN.md §4.5, C-N34/C-N39/C-N40).
//
// Stage-1 scope: framework only. The IR has no `call_binding` instruction
// yet, so nothing in the compiler drives this emitter; it exists so the
// stage-2 call_binding lowering has a tested sequence to call. The one
// runtime call the stage-1 backend emits (CallBuiltin "td_print") goes
// straight to the runtime and never touches this module.
//
// Sequence per call_binding site (all `A`-suffixed array forms, never
// varargs -- C-N34):
//   1. Build the jvalue[] argument array on the stack (arguments are
//      preserved across the lazy-init calls because they live in stack
//      slots, not registers).
//   2. Load the cached method ID from its .bss slot; if zero, run the
//      lazy init: FindClass -> NewGlobalRef (cached class slot) ->
//      GetMethodID / GetStaticMethodID (cached method slot).
//   3. Call<Type>MethodA(env, obj, methodID, jvalue[]) (or
//      CallStatic<Type>MethodA / NewObjectA for constructors).
//   4. ExceptionOccurred after every call; on an exception,
//      ExceptionClear, set the thread-local last_jni_error to the generic
//      code via td_set_last_jni_error, and return the type's zero value
//      (C-N40: never silently swallowed, never a crash).
//
// JNIEnv* function-table offsets are ABI constants from jni.h (verified
// against /usr/lib/jvm/java-17-openjdk-amd64/include/jni.h): FindClass
// 48, GetMethodID 264, GetStaticMethodID 904, NewGlobalRef 168,
// ExceptionOccurred 120, ExceptionClear 136, NewObjectA 240,
// CallObjectMethodA 288, CallBooleanMethodA 312, CallByteMethodA 336,
// CallCharMethodA 360, CallShortMethodA 384, CallIntMethodA 408,
// CallLongMethodA 432, CallFloatMethodA 456, CallDoubleMethodA 480,
// CallVoidMethodA 504, CallStaticObjectMethodA 928,
// CallStaticIntMethodA 1048, CallStaticVoidMethodA 1144.
//
// Cache slots are .bss symbols named __td_jni_class_<id> and
// __td_jni_method_<id> (one pair per call site, C-N39); the backend
// emits them. Class/method/descriptor name strings live in .rodata.str
// and are addressed by (section, offset) like any other string literal.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "ir/ir.h"
#include "backend-aarch64/isel.h"

namespace tiedirect {

// One platform method reference (a binding table record, §5.4).
struct JniMethodRef {
  std::string class_binary_name;  // e.g. "android/widget/TextView"
  std::string method_name;        // e.g. "setText"; "<init>" for ctors
  std::string descriptor;         // JVMS descriptor, e.g. "(Ljava/lang/String;)V"
  bool is_static = false;
  bool is_constructor = false;  // NewObjectA instead of a Call*MethodA
  IrType return_type;           // drives the Call<Type>MethodA dispatch
};

// One call_binding call site: its cache slots plus the method reference.
// `id` numbers the site within the module (slot symbols derive from it).
struct JniCallSite {
  uint32_t id = 0;
  JniMethodRef method;
  // Stage-3 W4: the class is an app (DEX) class ($code holder), not a
  // framework class: lazy init calls td_jni_load_app_class (Activity
  // class loader, C-2) instead of FindClass, and a NULL load skips the
  // call and returns the type's zero value.
  bool use_app_class_loader = false;
};

// One argument, already materialized into a register by the caller.
// Registers must be temporaries (x9-x15 integer, v16-v23 float); the
// emitter stores them to the stack before using any scratch register.
struct JniArg {
  unsigned reg = 0;
  bool is_float = false;
  bool is_64bit = false;  // i64 / f64 / pointer / object
};

// .bss cache slot symbol names for a call site.
std::string jni_class_slot_symbol(uint32_t site_id);
std::string jni_method_slot_symbol(uint32_t site_id);

// CallCode ($code synthetic method) cache-slot base (stage-3 W4):
// a CallCode's symbol is "code<N>:$code$<M>" and its slot id is
// kJniCodeSiteBase + N — distinct from CallBinding's
// TD_JNI_CACHE_COUNT + N, so the two never share a .bss slot.
constexpr uint32_t kJniCodeSiteBase = 10000;

// D-INT-60: merged JNI cache section. All cache slots (fixed framework
// ids 0..TD_JNI_CACHE_COUNT-1 plus collected call-site ids) live in
// ONE .bss section; a slot's offset is a function of its id alone
// (class slot id*16, method slot id*16+8), so the call sequence can
// address it with adrp_add(section, offset) -- a reloc against the
// (local) section symbol, which -fPIC shared-library linking accepts.
// (adrp_add_symbol against the global slot symbol is rejected by lld:
// an ADRP against a preemptible global needs the GOT.) The section is
// sized 16 * (max_id + 1); the id space is sparse (CallCode ids start
// at 10000), so the .bss is larger than a packed layout, but .bss is
// NOBITS (no file bytes) and the waste is bounded by the largest id.
inline constexpr const char* kJniCacheSection = ".bss.__td_jni_cache";
inline uint64_t jni_cache_class_offset(uint32_t site_id) {
  return static_cast<uint64_t>(site_id) * 16;
}
inline uint64_t jni_cache_method_offset(uint32_t site_id) {
  return static_cast<uint64_t>(site_id) * 16 + 8;
}

// Collect the JNI cache slot ids for the IR's CallBinding sites
// (D-BE-12, §1.2.3(a)). A CallBinding's symbol is its binding id,
// "bind<N>:<member>" (binding_table.h); its slot ids are
// TD_JNI_CACHE_COUNT + N (class slot) and the same id's method slot —
// the fixed framework table (ids below TD_JNI_CACHE_COUNT) is never
// reused by call sites. Malformed symbols are skipped (isel reports
// the CallBinding itself as TD-N-201). The result is sorted and
// deduplicated. Note: isel still rejects CallBinding today, so these
// ids only materialise as .bss slots once CallBinding lowering lands;
// the fixed framework slots are emitted unconditionally by the
// backend instead (see aarch64_backend.cpp).
std::vector<uint32_t> collect_jni_cache_site_ids(const IrModule& ir);

// JNIEnv* function-table byte offsets (jni.h, see header comment).
uint32_t jni_function_offset(const std::string& function_name);

// Emit the full JNI call sequence into `buf`.
//   env_reg: register holding JNIEnv* on entry (preserved on the stack).
//   obj_reg: register holding the receiver (instance calls) or ignored
//     for static calls and constructors (the cached class ref is used).
//   args:    argument registers, in declaration order.
//   class_name_offset / method_name_offset / descriptor_offset: byte
//     offsets of the three name strings in .rodata.str (lazy init only).
// On return the result is in x0 (integer/object) or d0 (float/double),
// or nothing for void. The stack is balanced on every path.
void emit_jni_call(CodeBuffer& buf, const JniCallSite& site, unsigned env_reg,
                   unsigned obj_reg, const std::vector<JniArg>& args,
                   uint32_t class_name_offset, uint32_t method_name_offset,
                   uint32_t descriptor_offset);

}  // namespace tiedirect
