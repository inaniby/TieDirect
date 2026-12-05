// JNI call sequences (§4.5, C-N34/C-N39/C-N40).
#include "backend-aarch64/jni_calls.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

#include "runtime/td_jni_cache.h"

namespace tiedirect {

std::string jni_class_slot_symbol(uint32_t site_id) {
  return "__td_jni_class_" + std::to_string(site_id);
}

std::string jni_method_slot_symbol(uint32_t site_id) {
  return "__td_jni_method_" + std::to_string(site_id);
}

std::vector<uint32_t> collect_jni_cache_site_ids(const IrModule& ir) {
  std::unordered_set<uint32_t> ids;
  // A call site's symbol carries its site number: CallBinding
  // "bind<N>:<member>" -> TD_JNI_CACHE_COUNT + N; CallCode (stage-3
  // W4) "code<N>:$code$<M>" -> kJniCodeSiteBase + N. CallCode sites
  // only occur in native functions, but scan every method list so a
  // future extraction change cannot silently drop a slot.
  auto scan = [&ids](const IrFunction& fn) {
    for (const IrBasicBlock& block : fn.blocks) {
      for (const IrInstruction& inst : block.instructions) {
        const std::string& sym = inst.symbol;
        if (inst.op == IrOp::CallBinding) {
          // Symbol form: "bind<N>:<member>" (binding_table.h).
          if (sym.compare(0, 5, "bind<") != 0) continue;
          size_t pos = 5;
          uint32_t n = 0;
          bool any_digit = false;
          while (pos < sym.size() && sym[pos] >= '0' && sym[pos] <= '9') {
            n = n * 10 + static_cast<uint32_t>(sym[pos] - '0');
            ++pos;
            any_digit = true;
          }
          if (!any_digit || pos + 1 >= sym.size() || sym[pos] != '>' ||
              sym[pos + 1] != ':') {
            continue;
          }
          ids.insert(static_cast<uint32_t>(TD_JNI_CACHE_COUNT) + n);
        } else if (inst.op == IrOp::CallCode) {
          // Symbol form: "code<N>:$code$<M>" (ir_builder.cpp).
          if (sym.compare(0, 5, "code<") != 0) continue;
          size_t pos = 5;
          uint32_t n = 0;
          bool any_digit = false;
          while (pos < sym.size() && sym[pos] >= '0' && sym[pos] <= '9') {
            n = n * 10 + static_cast<uint32_t>(sym[pos] - '0');
            ++pos;
            any_digit = true;
          }
          if (!any_digit || pos + 1 >= sym.size() || sym[pos] != '>' ||
              sym[pos + 1] != ':') {
            continue;
          }
          ids.insert(kJniCodeSiteBase + n);
        }
      }
    }
  };
  for (const IrFunction& fn : ir.functions) scan(fn);
  for (const IrSyntheticClass& sc : ir.synthetic_classes)
    for (const IrFunction& fn : sc.methods) scan(fn);
  for (const IrCodeHolder& holder : ir.code_holders)
    for (const IrFunction& fn : holder.methods) scan(fn);
  std::vector<uint32_t> out(ids.begin(), ids.end());
  std::sort(out.begin(), out.end());
  return out;
}

uint32_t jni_function_offset(const std::string& function_name) {
  // JNIEnv* function-table byte offsets, from jni.h (JNINativeInterface_
  // field order x 8). ABI-stable across JVM implementations.
  static const std::unordered_map<std::string, uint32_t> kOffsets = {
      {"GetVersion", 32},
      {"DefineClass", 40},
      {"FindClass", 48},
      {"GetSuperclass", 80},
      {"IsAssignableFrom", 88},
      {"ExceptionOccurred", 120},
      {"ExceptionDescribe", 128},
      {"ExceptionClear", 136},
      {"PushLocalFrame", 152},
      {"PopLocalFrame", 160},
      {"NewGlobalRef", 168},
      {"DeleteGlobalRef", 176},
      {"DeleteLocalRef", 184},
      {"IsSameObject", 192},
      {"NewLocalRef", 200},
      {"EnsureLocalCapacity", 208},
      {"AllocObject", 216},
      {"NewObjectA", 240},
      {"GetObjectClass", 248},
      {"GetMethodID", 264},
      {"CallObjectMethodA", 288},
      {"CallBooleanMethodA", 312},
      {"CallByteMethodA", 336},
      {"CallCharMethodA", 360},
      {"CallShortMethodA", 384},
      {"CallIntMethodA", 408},
      {"CallLongMethodA", 432},
      {"CallFloatMethodA", 456},
      {"CallDoubleMethodA", 480},
      {"CallVoidMethodA", 504},
      {"GetStaticMethodID", 904},
      {"CallStaticObjectMethodA", 928},
      {"CallStaticBooleanMethodA", 952},
      {"CallStaticByteMethodA", 976},
      {"CallStaticCharMethodA", 1000},
      {"CallStaticShortMethodA", 1024},
      {"CallStaticIntMethodA", 1048},
      {"CallStaticLongMethodA", 1072},
      {"CallStaticFloatMethodA", 1096},
      {"CallStaticDoubleMethodA", 1120},
      {"CallStaticVoidMethodA", 1144},
  };
  auto it = kOffsets.find(function_name);
  return it == kOffsets.end() ? 0 : it->second;
}

namespace {

// Call<Type>MethodA table offset for a return type (instance calls).
// Stage-3 W4: the static branch now covers every return type (the
// stage-1 fallback sent bool/byte/short/long/float/double static
// returns through the object form, which reads the wrong register).
uint32_t call_offset_for(const IrType& ret, bool is_static) {
  if (is_static) {
    switch (ret.kind) {
      case IrTypeKind::Void:
        return jni_function_offset("CallStaticVoidMethodA");
      case IrTypeKind::Bool:
        return jni_function_offset("CallStaticBooleanMethodA");
      case IrTypeKind::I8:
      case IrTypeKind::U8:
        return jni_function_offset("CallStaticByteMethodA");
      case IrTypeKind::I16:
      case IrTypeKind::U16:
        return jni_function_offset("CallStaticShortMethodA");
      case IrTypeKind::I32:
      case IrTypeKind::U32:
        return jni_function_offset("CallStaticIntMethodA");
      case IrTypeKind::I64:
      case IrTypeKind::U64:
        return jni_function_offset("CallStaticLongMethodA");
      case IrTypeKind::F32:
        return jni_function_offset("CallStaticFloatMethodA");
      case IrTypeKind::F64:
        return jni_function_offset("CallStaticDoubleMethodA");
      default:  // Text / Array / Class / Ptr / Object
        return jni_function_offset("CallStaticObjectMethodA");
    }
  }
  switch (ret.kind) {
    case IrTypeKind::Void:
      return jni_function_offset("CallVoidMethodA");
    case IrTypeKind::Bool:
      return jni_function_offset("CallBooleanMethodA");
    case IrTypeKind::I8:
    case IrTypeKind::U8:
      return jni_function_offset("CallByteMethodA");
    case IrTypeKind::I16:
    case IrTypeKind::U16:
      return jni_function_offset("CallShortMethodA");
    case IrTypeKind::I32:
    case IrTypeKind::U32:
      return jni_function_offset("CallIntMethodA");
    case IrTypeKind::I64:
    case IrTypeKind::U64:
      return jni_function_offset("CallLongMethodA");
    case IrTypeKind::F32:
      return jni_function_offset("CallFloatMethodA");
    case IrTypeKind::F64:
      return jni_function_offset("CallDoubleMethodA");
    default:  // Text / Array / Class / Ptr / Object
      return jni_function_offset("CallObjectMethodA");
  }
}

// Load a JNIEnv* function pointer into x17: ldr x16,[env]; ldr x17,[x16,#off].
void load_jni_function(CodeBuffer& buf, unsigned env_reg, uint32_t offset) {
  buf.ldr_imm(kScratchReg0, env_reg, 0, ir_type(IrTypeKind::Ptr));
  buf.ldr_imm(kScratchReg1, kScratchReg0, offset, ir_type(IrTypeKind::Ptr));
}

}  // namespace

void emit_jni_call(CodeBuffer& buf, const JniCallSite& site, unsigned env_reg,
                   unsigned obj_reg, const std::vector<JniArg>& args,
                   uint32_t class_name_offset, uint32_t method_name_offset,
                   uint32_t descriptor_offset) {
  const JniMethodRef& method = site.method;
  const IrType& ret = method.return_type;
  const bool is_void = ret.kind == IrTypeKind::Void;
  const bool is_double = ret.kind == IrTypeKind::F64;
  const bool is_float = ret.kind == IrTypeKind::F32;

  // Stack frame for this sequence: [sp,#0] env, [sp,#8] obj/class,
  // [sp,#16 + 8*i] jvalue array, [sp,#16 + 8*n] result slot.
  const uint32_t num_args = static_cast<uint32_t>(args.size());
  const uint32_t result_off = 16 + 8 * num_args;
  const uint32_t frame_size = (result_off + 8 + 15) / 16 * 16;

  const std::string class_slot = jni_class_slot_symbol(site.id);
  const std::string method_slot = jni_method_slot_symbol(site.id);

  buf.sub_imm(kStackPointerReg, kStackPointerReg, frame_size, true);
  // Save env and the receiver first: everything below may clobber
  // caller-saved registers, and the arguments live in stack slots.
  buf.str_imm(env_reg, kStackPointerReg, 0, ir_type(IrTypeKind::Ptr));
  buf.str_imm(obj_reg, kStackPointerReg, 8, ir_type(IrTypeKind::Ptr));
  for (uint32_t i = 0; i < num_args; ++i) {
    const JniArg& arg = args[i];
    const uint32_t off = 16 + 8 * i;
    IrType slot_ty;
    if (arg.is_float) {
      slot_ty = ir_type(arg.is_64bit ? IrTypeKind::F64 : IrTypeKind::F32);
    } else {
      slot_ty = ir_type(arg.is_64bit ? IrTypeKind::I64 : IrTypeKind::I32);
    }
    buf.str_imm(arg.reg, kStackPointerReg, off, slot_ty);
  }

  // --- cache check: method_id == 0 means "needs init" ---
  const uint32_t call_label = buf.alloc_label();
  const uint32_t noexc_label = buf.alloc_label();
  // Stage-3 W4: when the app-class load returns NULL, skip the init +
  // call and return the type's zero value (the helper already
  // described + cleared the exception and set the last error).
  const uint32_t load_fail_label = buf.alloc_label();
  // D-INT-49: the method probe (GetStaticMethodID / GetMethodID) may
  // return NULL, and NewGlobalRef may return NULL too. Either NULL
  // used to be cached and called through, and ART aborts the process
  // (mid == null in CallStaticVoidMethodA -- tts/overlay-demo, the
  // $code$0 probe). A NULL probe jumps here instead: describe the
  // pending exception, clear it, set the last error, and take the
  // same fail path as a class-load failure.
  const uint32_t mid_fail_label = buf.alloc_label();
  buf.adrp_add(kScratchReg0, kJniCacheSection, static_cast<int64_t>(jni_cache_method_offset(site.id)));
  buf.ldr_imm(kScratchReg0, kScratchReg0, 0, ir_type(IrTypeKind::Ptr));
  buf.cbnz_label(kScratchReg0, call_label, true);

  // --- lazy init: FindClass -> NewGlobalRef -> GetMethodID ---
  // App-class variant (stage-3 W4): td_jni_load_app_class (Activity
  // class loader, C-2) -> NewGlobalRef -> GetStaticMethodID. The class
  // name string is the DOTTED holder name (loadClass takes the binary
  // name, not the slash form).
  if (site.use_app_class_loader) {
    buf.adrp_add(0, ".rodata.str", class_name_offset);
    buf.bl_symbol("td_jni_load_app_class");
    buf.cbz_label(0, load_fail_label, true);
  } else {
    // FindClass(env, class_name)
    buf.ldr_imm(0, kStackPointerReg, 0, ir_type(IrTypeKind::Ptr));  // env
    load_jni_function(buf, 0, jni_function_offset("FindClass"));
    buf.adrp_add(1, ".rodata.str", class_name_offset);
    buf.blr(kScratchReg1);
  }
  // NewGlobalRef(env, clazz)
  buf.mov_reg(1, 0, true);  // clazz -> x1
  buf.ldr_imm(0, kStackPointerReg, 0, ir_type(IrTypeKind::Ptr));  // env
  load_jni_function(buf, 0, jni_function_offset("NewGlobalRef"));
  buf.blr(kScratchReg1);
  // D-INT-49: NewGlobalRef returns NULL on failure (OOM, or a NULL
  // clazz from the FindClass branch). Never cache a NULL class ref
  // and never let it reach GetStaticMethodID.
  buf.cbz_label(0, mid_fail_label, true);
  // Cache the global class ref (x0).
  buf.adrp_add(kScratchReg0, kJniCacheSection, static_cast<int64_t>(jni_cache_class_offset(site.id)));
  buf.str_imm(0, kScratchReg0, 0, ir_type(IrTypeKind::Ptr));
  // GetMethodID(env, clazz, name, sig) / GetStaticMethodID.
  buf.mov_reg(1, 0, true);  // clazz -> x1
  buf.ldr_imm(0, kStackPointerReg, 0, ir_type(IrTypeKind::Ptr));  // env
  buf.adrp_add(2, ".rodata.str", method_name_offset);
  buf.adrp_add(3, ".rodata.str", descriptor_offset);
  load_jni_function(
      buf, 0,
      jni_function_offset(method.is_static ? "GetStaticMethodID"
                                          : "GetMethodID"));
  buf.blr(kScratchReg1);
  // Cache the method ID (x0).
  buf.adrp_add(kScratchReg0, kJniCacheSection, static_cast<int64_t>(jni_cache_method_offset(site.id)));
  buf.str_imm(0, kScratchReg0, 0, ir_type(IrTypeKind::Ptr));
  // D-INT-49: GetStaticMethodID / GetMethodID returns NULL when the
  // method is not found (NoSuchMethodError pending). The old code
  // cached the NULL and fell through to the call, and ART aborted
  // the process (mid == null in CallStaticVoidMethodA). A NULL probe
  // takes the probe-failure path instead; the slot stays 0, so the
  // next call retries the probe.
  buf.cbz_label(0, mid_fail_label, true);

  // --- the call ---
  buf.bind_label(call_label);
  buf.ldr_imm(0, kStackPointerReg, 0, ir_type(IrTypeKind::Ptr));  // env
  if (method.is_static || method.is_constructor) {
    // x1 = cached global class ref.
    buf.adrp_add(kScratchReg0, kJniCacheSection, static_cast<int64_t>(jni_cache_class_offset(site.id)));
    buf.ldr_imm(1, kScratchReg0, 0, ir_type(IrTypeKind::Ptr));
  } else {
    buf.ldr_imm(1, kStackPointerReg, 8, ir_type(IrTypeKind::Ptr));  // obj
  }
  buf.adrp_add(kScratchReg0, kJniCacheSection, static_cast<int64_t>(jni_cache_method_offset(site.id)));
  buf.ldr_imm(2, kScratchReg0, 0, ir_type(IrTypeKind::Ptr));  // methodID
  buf.add_imm(3, kStackPointerReg, 16, true);                // jvalue*
  const uint32_t call_offset =
      method.is_constructor
          ? jni_function_offset("NewObjectA")
          : call_offset_for(ret, method.is_static);
  load_jni_function(buf, 0, call_offset);
  buf.blr(kScratchReg1);

  // --- result + exception check (C-N40) ---
  if (!is_void) {
    if (is_double) {
      buf.str_imm(0, kStackPointerReg, result_off,
                  ir_type(IrTypeKind::F64));
    } else if (is_float) {
      buf.str_imm(0, kStackPointerReg, result_off,
                  ir_type(IrTypeKind::F32));
    } else {
      buf.str_imm(0, kStackPointerReg, result_off,
                  ir_type(IrTypeKind::Ptr));
    }
  }
  buf.ldr_imm(0, kStackPointerReg, 0, ir_type(IrTypeKind::Ptr));  // env
  load_jni_function(buf, 0, jni_function_offset("ExceptionOccurred"));
  buf.blr(kScratchReg1);
  buf.cbz_label(0, noexc_label, true);
  // D-INT-59: describe the pending exception BEFORE clearing it
  // (same as the D-INT-49 mid_fail block below). Previously this
  // block only cleared, so a JNI call that threw (e.g. the
  // NullPointerException from a $code setWebViewClient on a null
  // field) left no trace in logcat at all — the app failed silently
  // (webview-demo black screen, no 网页加载完毕/失败, no log). Now
  // the ART exception text is printed, then cleared.
  //
  // D-INT-91: for a $code (CallCode) call that threw, capture the
  // pending exception's class + message with the TieDirect tag
  // instead of only the ART tag (which is invisible in a
  // TieDirect-filtered logcat). td_log_code_call_exception
  // describes, clears, extracts, and logs, so the inline
  // Describe+Clear below are skipped for CallCode sites; framework
  // binding calls keep the old inline path.
  if (site.use_app_class_loader) {
    buf.adrp_add(0, ".rodata.str", method_name_offset);
    buf.adrp_add(1, ".rodata.str", descriptor_offset);
    buf.bl_symbol("td_log_code_call_exception");
  } else {
    buf.ldr_imm(0, kStackPointerReg, 0, ir_type(IrTypeKind::Ptr));  // env
    load_jni_function(buf, 0, jni_function_offset("ExceptionDescribe"));
    buf.blr(kScratchReg1);
    // ExceptionClear(env).
    buf.ldr_imm(0, kStackPointerReg, 0, ir_type(IrTypeKind::Ptr));  // env
    load_jni_function(buf, 0, jni_function_offset("ExceptionClear"));
    buf.blr(kScratchReg1);
  }
  // D-INT-90: a $code call that threw prints its ART text above, but
  // that goes to a non-TieDirect tag and is invisible in a
  // TieDirect-filtered logcat. Log the failure with the TieDirect
  // tag too, so a silent $code (markers 0, no progress) can be told
  // apart from a $code that never ran at all. Only for CallCode
  // sites (use_app_class_loader); framework binding calls keep the
  // old silent path.
  if (site.use_app_class_loader) {
    buf.adrp_add(0, ".rodata.str", method_name_offset);
    buf.movz(1, 2, 0, false);  // reason 2 = call threw
    buf.bl_symbol("td_log_code_call_fail");
  }
  // td_set_last_jni_error(1): generic code (no mapping table in S1).
  buf.movz(0, 1, 0, false);
  buf.bl_symbol("td_set_last_jni_error");
  // Skip over the probe-failure block below (it is only reached by
  // the cbz jumps in the init sequence).
  buf.b_label(load_fail_label);
  // D-INT-49: probe-failure block (NULL global ref or NULL method ID).
  // Describe the pending exception first (this prints the ART
  // NoSuchMethodError with class + name + signature, i.e. the exact
  // probe that failed), then clear it, set the last error, and take
  // the same fail path as a class-load failure (zero result, return).
  //
  // D-INT-91: for a $code (CallCode) probe failure, capture the
  // pending exception's class + message with the TieDirect tag
  // (same reason as the call-threw block above — the ART tag is
  // invisible in a TieDirect-filtered logcat, and the D-INT-90 device
  // log proved GetStaticMethodID returns NULL for an existing
  // $code$0 without saying why). td_log_code_call_exception
  // describes, clears, extracts, and logs; the inline
  // Describe+Clear are skipped for CallCode sites.
  buf.bind_label(mid_fail_label);
  if (site.use_app_class_loader) {
    buf.adrp_add(0, ".rodata.str", method_name_offset);
    buf.adrp_add(1, ".rodata.str", descriptor_offset);
    buf.bl_symbol("td_log_code_call_exception");
  } else {
    buf.ldr_imm(0, kStackPointerReg, 0, ir_type(IrTypeKind::Ptr));  // env
    load_jni_function(buf, 0, jni_function_offset("ExceptionDescribe"));
    buf.blr(kScratchReg1);
    // ExceptionClear(env).
    buf.ldr_imm(0, kStackPointerReg, 0, ir_type(IrTypeKind::Ptr));  // env
    load_jni_function(buf, 0, jni_function_offset("ExceptionClear"));
    buf.blr(kScratchReg1);
  }
  // D-INT-90: same TieDirect-tagged log as the call-threw block
  // above (reason 1 = method lookup failed). A NULL GetStaticMethodID
  // for an existing $code method is otherwise invisible.
  if (site.use_app_class_loader) {
    buf.adrp_add(0, ".rodata.str", method_name_offset);
    buf.movz(1, 1, 0, false);  // reason 1 = method lookup failed
    buf.bl_symbol("td_log_code_call_fail");
  }
  // td_set_last_jni_error(1).
  buf.movz(0, 1, 0, false);
  buf.bl_symbol("td_set_last_jni_error");
  buf.b_label(load_fail_label);
  // Stage-3 W4: an app-class load failure jumps here directly (the
  // helper already set the last error); both paths zero the result
  // and fall through to noexc_label, which loads it.
  buf.bind_label(load_fail_label);
  if (!is_void) {
    // Zero the saved result. IEEE 0.0 is all-zero bits, so an integer
    // store of x0/w0 == 0 writes the right pattern for int, float and
    // double alike (no fmov needed).
    buf.movz(0, 0, 0, true);
    if (is_double) {
      buf.str_imm(0, kStackPointerReg, result_off,
                  ir_type(IrTypeKind::I64));
    } else if (is_float) {
      buf.str_imm(0, kStackPointerReg, result_off,
                  ir_type(IrTypeKind::I32));
    } else {
      buf.str_imm(0, kStackPointerReg, result_off,
                  ir_type(IrTypeKind::Ptr));
    }
  }
  buf.bind_label(noexc_label);
  if (!is_void) {
    if (is_double) {
      buf.ldr_imm(0, kStackPointerReg, result_off,
                  ir_type(IrTypeKind::F64));
    } else if (is_float) {
      buf.ldr_imm(0, kStackPointerReg, result_off,
                  ir_type(IrTypeKind::F32));
    } else {
      buf.ldr_imm(0, kStackPointerReg, result_off,
                  ir_type(IrTypeKind::Ptr));
    }
  }
  buf.add_imm(kStackPointerReg, kStackPointerReg, frame_size, true);
}

}  // namespace tiedirect
